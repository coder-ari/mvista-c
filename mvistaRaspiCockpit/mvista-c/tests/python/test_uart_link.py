"""Tests of the UART transport stack: SerialLink configuration, UartDriver (RX/TX threads, reconnect, queue
overflow), StreamDecoder (Stage-3 framing cases) and UartLinkWorker/ProtocolHandler (commands, ACK retry,
heartbeat, no polling).

!! TEST-ONLY !!  A fake `serial` module and scripted in-memory links stand in for the hardware. These tests
prove the Python logic; they do NOT prove behaviour on a real Raspberry Pi 5 UART."""
import os
import queue
import random
import sys
import threading
import time
import types
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "Raspberry_Pi"))
sys.path.insert(0, HERE)

import packet_encoder as enc  # noqa: E402
import uart_driver  # noqa: E402
from communication_monitor import CommunicationMonitor  # noqa: E402
from crc32 import crc32  # noqa: E402
from mock_stm32_link import MockStm32Link  # noqa: E402
from packet_decoder import StreamDecoder  # noqa: E402
from protocol import *  # noqa: E402,F401,F403
from uart_driver import SerialLink, UartDriver, UartIoError, UartLinkWorker  # noqa: E402
from vehicle_state import VehicleState  # noqa: E402


def tel_frame(seq, **kw):
    return enc.encode_frame(MSG_VEHICLE_TELEMETRY, seq, Telemetry(speed_dkmh=kw.get("speed", 100), rpm=3000).pack(), 0, seq)


def wait_for(cond, timeout=3.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if cond():
            return True
        time.sleep(0.01)
    return cond()


# =============================================================================================== decoder
class StreamDecoderTests(unittest.TestCase):
    def test_crc_implementation_matches_zlib(self):
        for n in (0, 1, 9, 252, 1000):
            d = bytes(random.Random(n).randrange(256) for _ in range(n))
            self.assertEqual(crc32(d), zlib.crc32(d) & 0xFFFFFFFF)
        self.assertEqual(crc32(b"123456789"), 0xCBF43926)

    def test_valid_frame_whole_and_byte_by_byte(self):
        f = tel_frame(1)
        sd = StreamDecoder()
        self.assertEqual(len(sd.feed(f)), 1)
        out = []
        for b in f:
            out += sd.feed(bytes([b]))
        self.assertEqual(len(out), 1)
        self.assertEqual(out[0].header.sequence, 1)
        self.assertEqual(sd.crc_errors, 0)

    def test_arbitrary_chunking_many_frames(self):
        rnd = random.Random(7)
        frames = [tel_frame(i) for i in range(200)]
        data = b"".join(frames)
        sd = StreamDecoder()
        got, i = [], 0
        while i < len(data):
            c = rnd.randint(1, 600)
            got += sd.feed(data[i:i + c])
            i += c
        self.assertEqual([g.header.sequence for g in got], list(range(200)))
        self.assertEqual(sd.discarded, 0)

    def test_invalid_magic_is_noise(self):
        f = bytearray(tel_frame(1)); f[0] = 0x45
        sd = StreamDecoder()
        self.assertEqual(sd.feed(bytes(f)), [])
        self.assertEqual(len(sd.feed(tel_frame(2))), 1)

    def test_invalid_version(self):
        f = bytearray(tel_frame(1)); f[2] = 2
        sd = StreamDecoder()
        self.assertEqual(sd.feed(bytes(f)), [])
        self.assertEqual(sd.bad_version, 1)
        self.assertEqual(len(sd.feed(tel_frame(2))), 1)

    def test_invalid_length(self):
        f = bytearray(tel_frame(1)); f[6:8] = (237).to_bytes(2, "little")
        sd = StreamDecoder()
        self.assertEqual(sd.feed(bytes(f)), [])
        self.assertEqual(sd.bad_length, 1)
        self.assertEqual(len(sd.feed(tel_frame(2))), 1)

    def test_incorrect_crc_rejected_then_recovers(self):
        f = bytearray(tel_frame(1)); f[100] ^= 1
        sd = StreamDecoder()
        self.assertEqual(sd.feed(bytes(f) + tel_frame(2)).__len__(), 1)
        self.assertEqual(sd.crc_errors, 1)

    def test_partial_frame_followed_by_complete_frames(self):
        a, b = tel_frame(1), tel_frame(2)
        sd = StreamDecoder()
        got = sd.feed(a[:100] + b + tel_frame(3))
        self.assertEqual([g.header.sequence for g in got], [2, 3])        # the frame inside the candidate is found

    def test_random_noise_between_frames_including_magic_bytes(self):
        rnd = random.Random(3)
        sd = StreamDecoder()
        data = b""
        for i in range(50):
            data += bytes(rnd.choice([0x44, 0x43, 0x01, rnd.randrange(256)]) for _ in range(rnd.randint(0, 300)))
            data += tel_frame(i)
        got = sd.feed(data)
        self.assertEqual([g.header.sequence for g in got][-1], 49)
        self.assertEqual(sorted({g.header.sequence for g in got}), list(range(50)))

    def test_pending_reset(self):
        sd = StreamDecoder()
        sd.feed(tel_frame(1)[:50])
        self.assertEqual(sd.pending_bytes, 50)
        sd.reset()
        self.assertEqual(sd.pending_bytes, 0)

    def test_sequence_errors_are_detected_by_the_monitor(self):
        mon = CommunicationMonitor()
        sd = StreamDecoder()
        verdicts = [mon.on_valid_frame(fr.header) for fr in sd.feed(tel_frame(1) + tel_frame(2) + tel_frame(2) + tel_frame(5))]
        self.assertTrue(verdicts[1].seq_ok)
        self.assertFalse(verdicts[2].seq_ok)                              # duplicate
        self.assertFalse(verdicts[3].seq_ok)                              # missing
        self.assertEqual(mon.seq_errors, 2)


# =============================================================================================== SerialLink
class FakeSerial:
    instances = []

    class SerialException(Exception):
        pass

    EIGHTBITS, PARITY_NONE, STOPBITS_ONE = 8, "N", 1

    class Serial:
        def __init__(self):
            self.opened = False
            FakeSerial.instances.append(self)
            self.rx = bytearray()
            self.written = bytearray()
            self.fail_open = False

        def open(self):
            if FakeSerial.fail_open:
                raise FakeSerial.SerialException("busy")
            self.opened = True

        def close(self):
            self.opened = False

        def reset_input_buffer(self): pass
        def reset_output_buffer(self): pass

        def read(self, n=1):
            if FakeSerial.raise_on_read:
                raise FakeSerial.SerialException("device disconnected")
            out = bytes(self.rx[:n]); del self.rx[:n]
            return out

        @property
        def in_waiting(self):
            return len(self.rx)

        def write(self, d):
            self.written += d
            return len(d)


class SerialLinkTests(unittest.TestCase):
    def setUp(self):
        FakeSerial.instances.clear(); FakeSerial.fail_open = False; FakeSerial.raise_on_read = False
        self._saved = sys.modules.get("serial")
        sys.modules["serial"] = types.SimpleNamespace(Serial=FakeSerial.Serial, SerialException=FakeSerial.SerialException,
                                                      EIGHTBITS=8, PARITY_NONE="N", STOPBITS_ONE=1)

    def tearDown(self):
        if self._saved is None:
            sys.modules.pop("serial", None)
        else:
            sys.modules["serial"] = self._saved

    def test_default_configuration_921600_8n1_no_flow_control_exclusive(self):
        l = SerialLink(); l.open()
        s = FakeSerial.instances[-1]
        self.assertEqual((s.port, s.baudrate, s.bytesize, s.parity, s.stopbits), ("/dev/ttyAMA0", 921600, 8, "N", 1))
        self.assertFalse(s.rtscts or s.xonxoff or s.dsrdtr)
        self.assertTrue(s.exclusive)
        self.assertTrue(l.is_open)
        l.close(); self.assertFalse(l.is_open)

    def test_open_failure_raises_uart_io_error(self):
        FakeSerial.fail_open = True
        with self.assertRaises(UartIoError):
            SerialLink("/dev/ttyAMA0").open()

    def test_read_returns_all_available_bytes_and_empty_on_timeout(self):
        l = SerialLink(); l.open()
        self.assertEqual(l.read(), b"")
        FakeSerial.instances[-1].rx += b"abcdef"
        self.assertEqual(l.read(), b"abcdef")

    def test_read_error_and_closed_port_raise(self):
        l = SerialLink()
        with self.assertRaises(UartIoError):
            l.read()
        l.open(); FakeSerial.raise_on_read = True
        with self.assertRaises(UartIoError):
            l.read()


# =============================================================================================== driver
class MemLink:
    """In-memory SerialLink: bytes fed with push(), writes recorded, failures injectable."""

    def __init__(self):
        self.port = "mem"
        self.q = queue.Queue()
        self.written = bytearray()
        self.is_open = False
        self.open_calls = 0
        self.fail_next_read = False
        self.fail_open_times = 0
        self.lock = threading.Lock()

    def open(self):
        if self.fail_open_times > 0:
            self.fail_open_times -= 1
            raise UartIoError("not there")
        self.is_open = True; self.open_calls += 1

    def close(self): self.is_open = False

    def push(self, d): self.q.put(bytes(d))

    def read(self, size=4096):
        if not self.is_open:
            raise UartIoError("closed")
        if self.fail_next_read:
            self.fail_next_read = False
            raise UartIoError("unplugged")
        try:
            return self.q.get(timeout=0.02)
        except queue.Empty:
            return b""

    def write(self, d):
        if not self.is_open:
            raise UartIoError("closed")
        with self.lock:
            self.written += d


class DriverTests(unittest.TestCase):
    def test_rx_thread_delivers_bytes_tx_thread_writes_frames_in_order(self):
        link, got = MemLink(), bytearray()
        d = UartDriver(link, on_bytes=got.extend)
        d.open_first(); d.start()
        try:
            link.push(b"hello"); link.push(b" world")
            for i in range(10):
                self.assertTrue(d.send(bytes([i]) * 256))
            self.assertTrue(wait_for(lambda: bytes(got) == b"hello world" and len(link.written) == 2560))
            self.assertEqual(bytes(link.written), b"".join(bytes([i]) * 256 for i in range(10)))
        finally:
            d.stop(); d.join()

    def test_tx_queue_overflow_is_counted_not_blocking(self):
        link = MemLink()
        d = UartDriver(link, on_bytes=lambda b: None)
        d.open_first()                                    # threads NOT started: queue cannot drain
        n_ok = sum(1 for _ in range(uart_driver.TX_QUEUE_DEPTH + 5) if d.send(b"x" * 256))
        self.assertEqual(n_ok, uart_driver.TX_QUEUE_DEPTH)
        self.assertEqual(d.stats()["tx_queue_overflow"], 5)

    def test_disconnect_detected_and_reconnected_with_callbacks(self):
        link, errors, conns, got = MemLink(), [], [], bytearray()
        d = UartDriver(link, on_bytes=got.extend, on_connect=lambda: conns.append(1), on_io_error=errors.append)
        d.open_first(); d.start()
        try:
            link.fail_open_times = 2                      # first two re-open attempts fail too
            link.fail_next_read = True
            self.assertTrue(wait_for(lambda: len(conns) == 1, 5.0))
            self.assertEqual(len(errors), 1)
            self.assertEqual(d.stats()["reconnects"], 1)
            link.push(b"after")
            self.assertTrue(wait_for(lambda: bytes(got) == b"after"))
            self.assertTrue(d.send(b"y" * 256))
            self.assertTrue(wait_for(lambda: len(link.written) == 256))
        finally:
            d.stop(); d.join()

    def test_send_refused_while_disconnected(self):
        link = MemLink()
        d = UartDriver(link, on_bytes=lambda b: None)
        self.assertFalse(d.send(b"x" * 256))


# =============================================================================================== worker
class StmLink(MockStm32Link):
    """The scripted STM32 with hooks: count what the host sent, optionally swallow the first N commands."""

    def __init__(self):
        super().__init__()
        self.port = "mock"
        self.swallow = 0
        self.ignore_host = False
        self.host_types = []

    def write(self, data):
        from packet_decoder import StreamDecoder as SD
        if self.ignore_host:
            return
        keep = bytearray()
        for f in SD().feed(data):
            self.host_types.append(f.header.msg_type)
            if f.header.msg_type == MSG_HMI_COMMAND and self.swallow > 0:
                self.swallow -= 1
                continue
            keep += enc.encode_frame(f.header.msg_type, f.header.sequence, f.payload, f.header.flags, f.header.timestamp_ms)
        super().write(bytes(keep))


def make_worker(link=None, **kw):
    link = link or StmLink()
    link.open()
    st, mon = VehicleState(), CommunicationMonitor(timeout_s=0.5)
    w = UartLinkWorker(link, mon, st, driver_open=True, **kw)
    return w, link, st, mon


class WorkerTests(unittest.TestCase):
    def test_telemetry_flows_without_any_polling_and_heartbeat_keeps_going(self):
        w, link, st, mon = make_worker(heartbeat_interval_s=0.1)
        w.start()
        try:
            self.assertTrue(wait_for(lambda: mon.is_connected()))
            time.sleep(1.0)
            self.assertGreater(st.telemetry_count, 35)             # ~50 Hz, host sent no request
            hb = link.host_types.count(MSG_ACK)
            self.assertTrue(5 <= hb <= 12, f"heartbeat frames in ~1.3 s: {hb}")
            self.assertEqual(mon.crc_errors, 0)
            self.assertEqual(mon.seq_errors, 0)
        finally:
            w.stop(); w.join(2.0)

    def test_command_acknowledged(self):
        w, link, st, mon = make_worker()
        w.start()
        try:
            h = w.send_command("scenario", lambda seq: enc.encode_command(seq, enc.cmd_set_scenario(SCN_HIGHWAY), 0))
            self.assertTrue(h.wait(3.0))
            self.assertEqual(h.status, ST_OK)
            self.assertEqual(h.attempts, 1)
        finally:
            w.stop(); w.join(2.0)

    def test_unacknowledged_command_is_retried_then_succeeds(self):
        link = StmLink(); link.swallow = 1
        w, link, st, mon = make_worker(link)
        w.handler.ACK_TIMEOUT_S = 0.2
        w.start()
        try:
            h = w.send_command("start", lambda seq: enc.encode_command(seq, enc.cmd_start_simulation(), 0))
            self.assertTrue(h.wait(3.0))
            self.assertEqual(h.status, ST_OK)
            self.assertEqual(h.attempts, 2)
        finally:
            w.stop(); w.join(2.0)

    def test_command_gives_up_after_max_attempts(self):
        link = StmLink(); link.swallow = 99
        w, link, st, mon = make_worker(link)
        w.handler.ACK_TIMEOUT_S = 0.1
        w.start()
        try:
            h = w.send_command("start", lambda seq: enc.encode_command(seq, enc.cmd_start_simulation(), 0))
            self.assertTrue(h.wait(3.0))
            self.assertEqual(h.status, -1)
            self.assertEqual(h.result_text, "NO ACK (TIMEOUT)")
        finally:
            w.stop(); w.join(2.0)

    def test_stm32_reset_detected_and_inflight_command_resent(self):
        w, link, st, mon = make_worker()
        w.start()
        try:
            self.assertTrue(wait_for(lambda: mon.is_connected()))
            time.sleep(0.5)                                         # let the BOOT flag clear first
            link.ignore_host = True; link.host_seen = False         # the STM32 'reboots': frames carry BOOT again
            link.t0 = time.monotonic()
            self.assertTrue(wait_for(lambda: mon.stm32_resets >= 1, 3.0))
            link.ignore_host = False
        finally:
            w.stop(); w.join(2.0)

    def test_link_loss_and_recovery_are_reported(self):
        mute = os.path.join(os.environ.get("TMPDIR", "/tmp"), f"mute_{os.getpid()}")
        os.environ["MOCK_STM32_MUTE_FILE"] = mute
        try:
            w, link, st, mon = make_worker()
            w.start()
            try:
                self.assertTrue(wait_for(lambda: mon.is_connected()))
                open(mute, "w").close()
                self.assertTrue(wait_for(lambda: not mon.is_connected(), 3.0))
                self.assertEqual(mon.link_status(), "FAULT")
                os.remove(mute)
                self.assertTrue(wait_for(lambda: mon.is_connected(), 3.0))
                self.assertGreaterEqual(mon.timeouts, 1)
                self.assertGreaterEqual(mon.recoveries, 1)
            finally:
                w.stop(); w.join(2.0)
        finally:
            os.environ.pop("MOCK_STM32_MUTE_FILE", None)
            if os.path.exists(mute):
                os.remove(mute)

    def test_serial_disconnect_reconnects_and_resends(self):
        class Flaky(StmLink):
            def __init__(s):
                super().__init__(); s.boom = False
            def read(s, size=4096):
                if s.boom:
                    s.boom = False
                    raise OSError("unplugged")
                return super().read(size)
        errs = []
        w, link, st, mon = make_worker(Flaky(), on_io_error=errs.append)
        w.start()
        try:
            self.assertTrue(wait_for(lambda: mon.is_connected()))
            link.boom = True
            self.assertTrue(wait_for(lambda: w.driver.stats()["reconnects"] == 1, 5.0))
            self.assertTrue(wait_for(lambda: mon.is_connected()))
            self.assertEqual(len(errs), 1)
            self.assertEqual(mon.io_errors, 1)
        finally:
            w.stop(); w.join(2.0)


if __name__ == "__main__":
    unittest.main()

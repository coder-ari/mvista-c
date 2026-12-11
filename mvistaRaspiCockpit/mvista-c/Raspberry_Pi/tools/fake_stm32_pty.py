#!/usr/bin/env python3
"""Software stand-in for the STM32 firmware on a pseudo-terminal, for running the Pi test scripts WITHOUT hardware.

    python3 fake_stm32_pty.py            # prints the slave device, e.g. /dev/pts/5; Ctrl-C to stop
    python3 uart_stress_test.py --port /dev/pts/5 --frames 1000

It mirrors the firmware at protocol level (streams telemetry at 50 Hz, ACKs commands, ERROR on bad CRC,
duplicate/missing sequence counting, DIAGNOSTIC on REQUEST_FULL_STATE, text HELLO). It is NOT the firmware."""
import os
import pty
import select
import sys
import threading
import time
import tty

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import packet_encoder as enc  # noqa: E402
from packet_decoder import StreamDecoder  # noqa: E402
from protocol import (ERR_BAD_CRC, MSG_ACK, MSG_DIAGNOSTIC_STATUS, MSG_ERROR, MSG_HMI_COMMAND, MSG_REQUEST_FULL_STATE,  # noqa: E402
                      MSG_VEHICLE_TELEMETRY, Ack, DiagStatus, ErrorMsg, ST_OK, Telemetry)


class FakeStm32:
    def __init__(self):
        self.master, slave = pty.openpty()
        tty.setraw(self.master); tty.setraw(slave)
        self.slave_name = os.ttyname(slave)
        self._slave = slave                       # keep open
        self.dec = StreamDecoder(on_reject=self._reject)
        self.seq = 0; self.t0 = time.monotonic()
        self.last_host = None; self.seq_errors = 0; self.rx_valid = 0; self.crc = 0
        self.text = b""
        self.stop = threading.Event()
        self.lock = threading.Lock()

    def _send(self, b):
        try:
            os.write(self.master, b)
        except OSError:
            pass

    def _frame(self, t, payload, flags=0):
        self.seq = (self.seq + 1) & 0xFFFF
        return enc.encode_frame(t, self.seq, payload, flags, int((time.monotonic() - self.t0) * 1000))

    def _reject(self, kind, head):
        if kind == "crc" and len(head) >= 6:
            self.crc += 1
            self._send(self._frame(MSG_ERROR, ErrorMsg(ERR_BAD_CRC, head[3], int.from_bytes(head[4:6], "little"), 4).pack(), 4))

    def _handle(self, f):
        h = f.header
        self.rx_valid += 1
        if self.last_host is not None:
            d = (h.sequence - self.last_host) & 0xFFFF
            if d == 0:
                self.seq_errors += 1
                return
            if d != 1:
                self.seq_errors += 1
        self.last_host = h.sequence
        if h.msg_type == MSG_HMI_COMMAND:
            self._send(self._frame(MSG_ACK, Ack(h.msg_type, ST_OK, h.sequence, f.payload[0]).pack(), 4))
        elif h.msg_type == MSG_REQUEST_FULL_STATE:
            self._send(self._frame(MSG_ACK, Ack(h.msg_type, ST_OK, h.sequence, 0).pack(), 4))
            d = DiagStatus(uptime_ms=int((time.monotonic() - self.t0) * 1000), frames_tx=self.seq, rx_valid=self.rx_valid,
                           crc_errors=self.crc, seq_errors=self.seq_errors, free_heap=20000, min_stack_words=100, diag_flags=1)
            self._send(self._frame(MSG_DIAGNOSTIC_STATUS, d.pack(), 4 | 16))

    def run(self):
        nxt = time.monotonic()
        while not self.stop.is_set():
            r, _, _ = select.select([self.master], [], [], 0.005)
            if r:
                try:
                    data = os.read(self.master, 65536)
                except OSError:
                    break
                self.text = (self.text + data)[-64:]
                while b"HELLO STM32\n" in self.text:
                    self.text = self.text.replace(b"HELLO STM32\n", b"", 1)
                    self._send(b"HELLO PI\n")
                for f in self.dec.feed(data):
                    self._handle(f)
            if time.monotonic() >= nxt:
                self._send(self._frame(MSG_VEHICLE_TELEMETRY, Telemetry(speed_dkmh=500, rpm=3000, battery_mv=13800).pack(), 2))
                nxt += 0.02


if __name__ == "__main__":
    f = FakeStm32()
    print(f.slave_name, flush=True)
    try:
        f.run()
    except KeyboardInterrupt:
        pass

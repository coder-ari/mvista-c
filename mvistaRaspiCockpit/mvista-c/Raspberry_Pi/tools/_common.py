"""Shared helpers for the hardware test scripts (basic / protocol / stress). Not used by the application."""
import os
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

import packet_encoder as enc  # noqa: E402
from packet_decoder import StreamDecoder  # noqa: E402
from protocol import (MSG_ACK, MSG_DIAGNOSTIC_STATUS, MSG_ERROR, MSG_VEHICLE_TELEMETRY, Ack, DiagStatus,  # noqa: E402,F401
                      ErrorMsg)
from uart_driver import DEFAULT_BAUD, DEFAULT_PORT, SerialLink, UartDriver  # noqa: E402,F401


def add_port_args(p):
    p.add_argument("--port", default=os.environ.get("MVISTA_UART_PORT", DEFAULT_PORT))
    p.add_argument("--baud", type=int, default=int(os.environ.get("MVISTA_UART_BAUD", DEFAULT_BAUD)))


class Session:
    """Owns the serial port, decodes everything the STM32 sends and lets the test send arbitrary bytes."""

    def __init__(self, port, baud):
        self.decoder = StreamDecoder()
        self.lock = threading.Lock()
        self.frames = []                      # (t, Frame)
        self.raw = bytearray()
        self.driver = UartDriver(SerialLink(port, baud), on_bytes=self._rx)
        self.driver.open_first()
        self.driver.start()
        self.seq = 0

    def _rx(self, data):
        fr = self.decoder.feed(data)
        with self.lock:
            self.raw += data
            t = time.monotonic()
            self.frames += [(t, f) for f in fr]

    def close(self):
        self.driver.stop()
        self.driver.join()

    def next_seq(self):
        s = self.seq
        self.seq = (self.seq + 1) & 0xFFFF
        return s

    def send(self, frame):
        return self.driver.send(frame)

    def write_raw(self, data):
        """Write bytes exactly as given (bypasses the frame queue; used for malformed / partial data)."""
        self.driver.link.write(bytes(data))

    def count(self):
        with self.lock:
            return len(self.frames)

    def since(self, idx):
        with self.lock:
            return list(self.frames[idx:])

    def wait(self, pred, timeout=1.0, start=0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for t, f in self.since(start):
                r = pred(f)
                if r:
                    return f
            time.sleep(0.002)
        return None

    def diag(self, timeout=1.5):
        """Ask for the full state and return the DiagStatus (STM32 counters)."""
        i = self.count()
        self.send(enc.encode_request_full_state(self.next_seq(), 0))
        f = self.wait(lambda f: f.header.msg_type == MSG_DIAGNOSTIC_STATUS, timeout, i)
        return f.decode() if f else None


def acks(frames, seq=None):
    out = []
    for _, f in frames:
        if f.header.msg_type == MSG_ACK:
            a = f.decode()
            if seq is None or a.acked_seq == seq:
                out.append(a)
    return out

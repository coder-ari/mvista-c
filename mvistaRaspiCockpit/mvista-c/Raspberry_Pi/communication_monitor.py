"""Link health supervision: sequence checking, timeouts, STM32 reset detection, rate."""
from __future__ import annotations

import collections
import threading
import time
from dataclasses import dataclass
from typing import Optional

from protocol import FLAG_BOOT, Header


@dataclass
class FrameVerdict:
    reset_detected: bool = False
    seq_ok: bool = True
    lost_frames: int = 0


class CommunicationMonitor:
    """Thread-safe counters. All time arguments are monotonic seconds (injectable for tests)."""

    RATE_WINDOW_S = 1.0
    ERROR_WINDOW_S = 5.0
    RESET_BANNER_S = 3.0

    def __init__(self, timeout_s: float = 0.5, clock=time.monotonic) -> None:
        self._lock = threading.Lock()
        self._clock = clock
        self.timeout_s = timeout_s
        self.frames_ok = 0
        self.crc_errors = 0
        self.invalid_frames = 0
        self.seq_errors = 0
        self.lost_frames = 0
        self.timeouts = 0
        self.io_errors = 0
        self.stm32_resets = 0
        self.recoveries = 0
        self.consecutive_timeouts = 0
        self.protocol_version = 0
        self.last_seq: Optional[int] = None
        self._last_ts: Optional[int] = None
        self._last_boot_flag = False
        self.last_rx_time: Optional[float] = None
        self.last_reset_time: Optional[float] = None
        self._rx_times = collections.deque()
        self._err_times = collections.deque()
        self._was_timed_out = False

    # ---- events ---------------------------------------------------------------------
    def on_valid_frame(self, hdr: Header) -> FrameVerdict:
        now = self._clock()
        v = FrameVerdict()
        with self._lock:
            boot = bool(hdr.flags & FLAG_BOOT)
            ts = hdr.timestamp_ms
            reset = False
            if self.last_seq is not None:
                if boot and not self._last_boot_flag:
                    reset = True                                  # BOOT flag newly set
                elif self._last_ts is not None and ts + 1000 < self._last_ts:
                    reset = True                                  # uptime went backwards
            if reset:
                self.stm32_resets += 1
                self.last_reset_time = now
                v.reset_detected = True
            elif self.last_seq is not None:
                delta = (hdr.sequence - ((self.last_seq + 1) & 0xFFFF)) & 0xFFFF
                if delta != 0:
                    v.seq_ok = False
                    self.seq_errors += 1
                    self._err_times.append(now)
                    if delta < 0x8000:
                        v.lost_frames = delta
                        self.lost_frames += delta
            self.last_seq = hdr.sequence
            self._last_ts = ts
            self._last_boot_flag = boot
            self.protocol_version = hdr.version
            self.frames_ok += 1
            self.last_rx_time = now
            self.consecutive_timeouts = 0
            if self._was_timed_out:
                self.recoveries += 1
                self._was_timed_out = False
            self._rx_times.append(now)
        return v

    def on_crc_error(self) -> None:
        with self._lock:
            self.crc_errors += 1
            self._err_times.append(self._clock())

    def on_invalid_frame(self) -> None:
        with self._lock:
            self.invalid_frames += 1
            self._err_times.append(self._clock())

    def on_io_error(self) -> None:
        """The serial device itself failed (open / read / write error, disconnect), not the STM32 link."""
        with self._lock:
            self.io_errors += 1
            self._err_times.append(self._clock())

    def seconds_since_valid(self) -> Optional[float]:
        """Age of the last valid frame (None if none has been received yet)."""
        with self._lock:
            return None if self.last_rx_time is None else self._clock() - self.last_rx_time

    def on_timeout(self) -> None:
        with self._lock:
            self.timeouts += 1
            self.consecutive_timeouts += 1
            self._was_timed_out = True
            self._err_times.append(self._clock())

    # ---- queries ---------------------------------------------------------------------------
    def _trim(self, now: float) -> None:
        while self._rx_times and now - self._rx_times[0] > self.RATE_WINDOW_S:
            self._rx_times.popleft()
        while self._err_times and now - self._err_times[0] > self.ERROR_WINDOW_S:
            self._err_times.popleft()

    def rate_hz(self) -> float:
        with self._lock:
            now = self._clock()
            self._trim(now)
            return float(len(self._rx_times)) / self.RATE_WINDOW_S

    def is_connected(self) -> bool:
        with self._lock:
            return (self.last_rx_time is not None
                    and self._clock() - self.last_rx_time <= self.timeout_s)

    def stm32_status(self) -> str:
        with self._lock:
            now = self._clock()
            if self.last_rx_time is None:
                return "WAITING FOR STM32"
            if now - self.last_rx_time > self.timeout_s:
                return "NO RESPONSE (TIMEOUT)"
            if self.last_reset_time is not None and now - self.last_reset_time < self.RESET_BANNER_S:
                return "CONNECTED (RESET DETECTED)"
            return "CONNECTED"

    def link_status(self) -> str:
        with self._lock:
            now = self._clock()
            self._trim(now)
            if self.last_rx_time is None or now - self.last_rx_time > self.timeout_s:
                return "FAULT"
            return "DEGRADED" if self._err_times else "HEALTHY"

    def snapshot(self) -> dict:
        rate = self.rate_hz()
        status = self.stm32_status()
        spi = self.link_status()
        with self._lock:
            return dict(
                stm32_status=status, link_status=spi, spi_status=spi, protocol_version=self.protocol_version,
                last_sequence=self.last_seq, rate_hz=rate, frames_ok=self.frames_ok,
                crc_errors=self.crc_errors, invalid_frames=self.invalid_frames,
                seq_errors=self.seq_errors, lost_frames=self.lost_frames, timeouts=self.timeouts,
                io_errors=self.io_errors, stm32_resets=self.stm32_resets, recoveries=self.recoveries)

    # Transport-neutral name is link_status(); spi_status() is kept as an alias for old callers / tests.
    spi_status = link_status

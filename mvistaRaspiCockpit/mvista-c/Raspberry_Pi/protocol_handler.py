"""Protocol layer: dispatch of decoded frames, command / ACK tracking and the host heartbeat.

Transport independent. It talks to a transport only through two things:
  * ``send_frame(frame: bytes) -> bool``      (queue one complete 256-byte frame for transmission)
  * ``on_bytes(data: bytes)``                 (called with whatever the transport received)

The logical protocol is exactly the one of the SPI version (message types, ACK/ERROR semantics, sequence
numbers, retry rules). What changed with UART:
  * The STM32 now transmits telemetry on its own - nothing here polls it.
  * The host still sends a frame every HEARTBEAT_INTERVAL_S when it has nothing else to say (the protocol's
    host-ACK frame): the firmware uses valid host frames for host-presence / BOOT-flag handling.
  * Frames are located in the byte stream by :class:`packet_decoder.StreamDecoder`.
"""
from __future__ import annotations

import collections
import logging
import threading
import time
from typing import Callable, Optional

import packet_encoder as enc
from communication_monitor import CommunicationMonitor
from packet_decoder import Frame, StreamDecoder
from protocol import (MSG_NAMES, STATUS_NAMES, Ack, DiagStatus, ErrorMsg, Telemetry, TelltaleStatus)
from vehicle_state import VehicleState

log = logging.getLogger("cockpit.protocol")

HEARTBEAT_INTERVAL_S = 0.2          # host frame when idle (STM32 host timeout is 1 s)
TICK_INTERVAL_S = 0.01


class CommandHandle:
    """Tracks one HMI command until the STM32 acknowledges it."""

    def __init__(self, name: str, builder: Callable[[int], bytes], expect_type: int) -> None:
        self.name = name
        self.builder = builder
        self.expect_type = expect_type
        self.event = threading.Event()
        self.status: Optional[int] = None   # STM32 ACK status, or -1 timeout
        self.attempts = 0
        self.sent_seq: Optional[int] = None
        self.sent_at = 0.0

    def wait(self, timeout: float = 2.0) -> bool:
        return self.event.wait(timeout)

    @property
    def result_text(self) -> str:
        if self.status is None:
            return "PENDING"
        if self.status == -1:
            return "NO ACK (TIMEOUT)"
        return "ACK " + STATUS_NAMES.get(self.status, f"0x{self.status:02X}")


class ProtocolHandler:
    ACK_TIMEOUT_S = 0.5
    MAX_ATTEMPTS = 3

    def __init__(self, monitor: CommunicationMonitor, state: VehicleState,
                 send_frame: Callable[[bytes], bool],
                 heartbeat_interval_s: float = HEARTBEAT_INTERVAL_S) -> None:
        self.monitor, self.state, self._send_frame = monitor, state, send_frame
        self.heartbeat_interval_s = heartbeat_interval_s
        self.decoder = StreamDecoder(on_reject=self._on_reject)
        self._lock = threading.Lock()
        self._outbox: collections.deque = collections.deque()
        self._inflight: dict = {}
        self._tx_seq = 0
        self._last_rx_type = 0
        self._last_rx_seq = 0
        self._t0 = time.monotonic()
        self._last_tx = 0.0
        self._last_silence_mark = 0.0
        self._counted = dict(crc=0, invalid=0)
        self.frames_rx = 0
        self.frames_tx = 0
        self.last_error_msg: Optional[ErrorMsg] = None

    # ---- public API -------------------------------------------------------------------------------
    def send_command(self, name: str, builder: Callable[[int], bytes]) -> CommandHandle:
        """Queue a command. *builder(seq)* must return the 256-byte frame for that sequence."""
        h = CommandHandle(name, builder, 0)
        with self._lock:
            self._outbox.append(h)
        return h

    def now_ms(self) -> int:
        return int((time.monotonic() - self._t0) * 1000) & 0xFFFFFFFF

    def on_link_reset(self) -> None:
        """The transport (re)connected: drop partial data, resend un-ACKed commands."""
        self.decoder.reset()
        with self._lock:
            for h in self._inflight.values():
                self._outbox.append(h)
            self._inflight.clear()

    # ---- RX ----------------------------------------------------------------------------------------------
    def _on_reject(self, kind: str, head: bytes) -> None:
        log.debug("stream decoder rejected a candidate: %s", kind)

    def on_bytes(self, data: bytes) -> None:
        c0, v0 = self.decoder.crc_errors, self.decoder.bad_version + self.decoder.bad_length
        frames = self.decoder.feed(data)
        for _ in range(self.decoder.crc_errors - c0):
            self.monitor.on_crc_error()
        for _ in range(self.decoder.bad_version + self.decoder.bad_length - v0):
            self.monitor.on_invalid_frame()
        for fr in frames:
            try:
                self._dispatch(fr)
            except Exception:  # noqa: BLE001
                log.exception("frame dispatch failed")

    def _dispatch(self, frame: Frame) -> None:
        hdr = frame.header
        self.frames_rx += 1
        verdict = self.monitor.on_valid_frame(hdr)
        if verdict.reset_detected:
            log.warning("STM32 RESET detected (seq=%d, ts=%d ms)", hdr.sequence, hdr.timestamp_ms)
            with self._lock:                              # forget stale in-flight commands
                for h in self._inflight.values():
                    self._outbox.append(h)
                self._inflight.clear()
        elif not verdict.seq_ok:
            log.warning("sequence gap: %d frame(s) lost (seq=%d)", verdict.lost_frames, hdr.sequence)
        self._last_rx_type, self._last_rx_seq = hdr.msg_type, hdr.sequence

        try:
            payload = frame.decode()
        except ValueError as e:
            self.monitor.on_invalid_frame()
            log.warning("payload decode failed for %s: %s", MSG_NAMES.get(hdr.msg_type), e)
            return
        if isinstance(payload, Telemetry):
            self.state.update_telemetry(payload, hdr.flags)
        elif isinstance(payload, TelltaleStatus):
            self.state.update_telltale(payload)
        elif isinstance(payload, DiagStatus):
            self.state.update_diag(payload)
        elif isinstance(payload, Ack):
            with self._lock:
                h = self._inflight.pop(payload.acked_seq, None)
            if h is not None:
                h.status = payload.status
                h.event.set()
                log.info("RX ACK for %s seq=%d status=%s", h.name, payload.acked_seq,
                         STATUS_NAMES.get(payload.status, payload.status))
        elif isinstance(payload, ErrorMsg):
            self.last_error_msg = payload
            log.warning("STM32 reported ERROR code=%s for msg=0x%02X seq=%d",
                        STATUS_NAMES.get(payload.error_code, payload.error_code),
                        payload.offending_msg_type, payload.offending_seq)
            with self._lock:
                h = self._inflight.pop(payload.offending_seq, None)
                if h is not None:                          # STM32 saw a corrupt copy: retry
                    self._outbox.append(h)
        else:
            log.debug("unhandled message type 0x%02X", hdr.msg_type)

    # ---- TX / periodic work ------------------------------------------------------------------------------
    def _next_seq(self) -> int:
        seq = self._tx_seq
        self._tx_seq = (self._tx_seq + 1) & 0xFFFF
        return seq

    def _transmit(self, frame: bytes) -> bool:
        ok = self._send_frame(frame)
        if ok:
            self.frames_tx += 1
            self._last_tx = time.monotonic()
        return ok

    def _expire_inflight(self) -> None:
        now = time.monotonic()
        with self._lock:
            for seq, h in list(self._inflight.items()):
                if now - h.sent_at > self.ACK_TIMEOUT_S:
                    del self._inflight[seq]
                    if h.attempts < self.MAX_ATTEMPTS:
                        log.warning("no ACK for %s, retry %d", h.name, h.attempts + 1)
                        self._outbox.append(h)
                    else:
                        h.status = -1
                        h.event.set()
                        log.error("command %s not acknowledged", h.name)

    def check_silence(self) -> None:
        """Count a link timeout once per monitor timeout window while no valid frame arrives."""
        age = self.monitor.seconds_since_valid()
        now = time.monotonic()
        if age is None:
            age = now - self._t0
        if age > self.monitor.timeout_s and now - self._last_silence_mark >= self.monitor.timeout_s:
            self._last_silence_mark = now
            self.monitor.on_timeout()
            n = self.monitor.consecutive_timeouts
            if n in (1, 5) or n % 20 == 0:
                log.warning("no valid frame from STM32 for %.2f s (%d consecutive timeouts)", age, n)

    def tick(self) -> None:
        """Send queued commands, the idle heartbeat, expire ACK timeouts, supervise silence."""
        sent_any = False
        while True:
            with self._lock:
                h = self._outbox.popleft() if self._outbox else None
                if h is None:
                    break
                seq = self._next_seq()
                h.attempts += 1
                h.sent_seq = seq
                h.sent_at = time.monotonic()
                self._inflight[seq] = h
            frame = h.builder(seq)
            if self._transmit(frame):
                log.info("TX %s seq=%d attempt=%d", h.name, seq, h.attempts)
                sent_any = True
            else:                                          # transport queue full / down: retry next tick
                with self._lock:
                    self._inflight.pop(seq, None)
                    h.attempts = max(0, h.attempts - 1)
                    self._outbox.appendleft(h)
                break
        if not sent_any and time.monotonic() - self._last_tx >= self.heartbeat_interval_s:
            seq = self._next_seq()
            if not self._transmit(enc.encode_host_ack(seq, self._last_rx_type, self._last_rx_seq, self.now_ms())):
                self._tx_seq = seq                         # not sent: do not burn a sequence number
        self._expire_inflight()
        self.check_silence()

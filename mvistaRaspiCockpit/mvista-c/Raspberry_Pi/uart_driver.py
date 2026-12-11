"""Raspberry Pi 5 UART transport for the STM32F446RE link (replaces spi_driver.py).

Layering (the HMI / backend never sees the physical layer):

    SerialLink        pyserial wrapper: open / close / read / write (the only code that touches hardware)
    UartDriver        one RX thread (continuous read -> callback) + one TX thread (thread-safe frame queue),
                      disconnect detection and automatic reconnect, statistics
    UartLinkWorker    UartDriver + ProtocolHandler glued together; same public surface the backend used with
                      the SPI worker (send_command / start / stop / join / is_alive)

Exactly ONE UartDriver owns the serial port (opened exclusive). Full duplex: the STM32 transmits telemetry
on its own; nothing polls it.

Device selection: the default is /dev/ttyAMA0, which is UART0 on GPIO14/15 on a Raspberry Pi 5 once
``dtparam=uart0=on`` is set. /dev/serial0 is NOT assumed - run ``ls -l /dev/serial*`` and ``pinctrl get 14-15``
(see docs/UART_SETUP.md). Override with --port.
"""
from __future__ import annotations

import logging
import queue
import threading
import time
from typing import Callable, Optional

from communication_monitor import CommunicationMonitor
from protocol import FRAME_SIZE
from protocol_handler import (TICK_INTERVAL_S, CommandHandle, ProtocolHandler)  # noqa: F401  (CommandHandle re-exported)
from vehicle_state import VehicleState

log = logging.getLogger("cockpit.uart")

DEFAULT_PORT = "/dev/ttyAMA0"
DEFAULT_BAUD = 921600
SUPPORTED_BAUDS = (115200, 230400, 460800, 921600)
TX_QUEUE_DEPTH = 64                    # frames
READ_SIZE = 4096
READ_TIMEOUT_S = 0.02
REOPEN_BACKOFF_MIN_S = 0.25
REOPEN_BACKOFF_MAX_S = 2.0


class UartIoError(OSError):
    """The serial device itself failed (open error, disconnect, write failure)."""


class SerialLink:
    """Thin hardware layer over pyserial (8N1, no flow control). Imports serial lazily so the protocol code
    runs on machines without pyserial."""

    def __init__(self, port: str = DEFAULT_PORT, baud: int = DEFAULT_BAUD) -> None:
        self.port, self.baud = port, baud
        self._ser = None

    def open(self) -> None:
        import serial                                              # type: ignore  (python3-serial)

        ser = serial.Serial()
        ser.port = self.port
        ser.baudrate = self.baud
        ser.bytesize = serial.EIGHTBITS
        ser.parity = serial.PARITY_NONE
        ser.stopbits = serial.STOPBITS_ONE
        ser.xonxoff = False
        ser.rtscts = False
        ser.dsrdtr = False
        ser.timeout = READ_TIMEOUT_S
        ser.write_timeout = 1.0
        try:
            ser.exclusive = True                                   # fail if another process owns the port
        except Exception:  # pragma: no cover - old pyserial / non-POSIX
            pass
        try:
            ser.open()
        except (OSError, serial.SerialException) as exc:
            raise UartIoError(f"cannot open {self.port}: {exc}") from exc
        self._ser = ser
        try:
            ser.reset_input_buffer()
            ser.reset_output_buffer()
        except Exception:  # noqa: BLE001
            pass
        log.info("%s opened @ %d baud, 8N1, no flow control (exclusive)", self.port, self.baud)

    def close(self) -> None:
        ser, self._ser = self._ser, None
        try:
            if ser is not None:
                ser.close()
        except Exception:  # pragma: no cover
            log.exception("closing serial port")

    @property
    def is_open(self) -> bool:
        return self._ser is not None

    def read(self, size: int = READ_SIZE) -> bytes:
        """Block up to READ_TIMEOUT_S; return b'' on timeout. Raises UartIoError on device failure."""
        ser = self._ser
        if ser is None:
            raise UartIoError("serial port is not open")
        try:
            first = ser.read(1)
            if not first:
                return b""
            n = ser.in_waiting
            return first + (ser.read(min(n, size - 1)) if n else b"")
        except Exception as exc:  # noqa: BLE001  (SerialException, OSError: device unplugged / reset)
            raise UartIoError(f"read failed: {exc}") from exc

    def write(self, data: bytes) -> None:
        ser = self._ser
        if ser is None:
            raise UartIoError("serial port is not open")
        try:
            n = ser.write(data)
            if n != len(data):
                raise UartIoError(f"short write {n}/{len(data)}")
        except UartIoError:
            raise
        except Exception as exc:  # noqa: BLE001
            raise UartIoError(f"write failed: {exc}") from exc


class UartDriver:
    """Owns one link. RX thread -> *on_bytes*; TX thread drains a bounded frame queue."""

    def __init__(self, link, on_bytes: Callable[[bytes], None],
                 on_connect: Optional[Callable[[], None]] = None,
                 on_io_error: Optional[Callable[[Exception], None]] = None) -> None:
        self.link = link
        self._on_bytes, self._on_connect, self._on_io_error = on_bytes, on_connect, on_io_error
        self._txq: "queue.Queue[bytes]" = queue.Queue(maxsize=TX_QUEUE_DEPTH)
        self._stop = threading.Event()
        self._connected = threading.Event()
        self._rx_thread = threading.Thread(target=self._rx_loop, name="uart-rx", daemon=True)
        self._tx_thread = threading.Thread(target=self._tx_loop, name="uart-tx", daemon=True)
        self._lock = threading.Lock()
        self.bytes_rx = 0
        self.bytes_tx = 0
        self.frames_tx = 0
        self.tx_queue_overflow = 0
        self.tx_errors = 0
        self.rx_errors = 0
        self.reconnects = 0
        self.opens = 0
        self.last_open_error: Optional[str] = None

    # ---- lifecycle -------------------------------------------------------------------------------------
    def open_first(self) -> None:
        """Open the port once (raises UartIoError). Used by the backend so it can report 'unavailable'."""
        self.link.open()
        self.opens += 1
        self._connected.set()

    def start(self) -> None:
        self._rx_thread.start()
        self._tx_thread.start()

    def stop(self) -> None:
        self._stop.set()

    def join(self, timeout: float = 2.0) -> None:
        for t in (self._rx_thread, self._tx_thread):
            if t.is_alive():
                t.join(timeout)
        self.link.close()

    def is_alive(self) -> bool:
        return self._rx_thread.is_alive() and self._tx_thread.is_alive()

    @property
    def connected(self) -> bool:
        return self._connected.is_set()

    # ---- TX API (thread safe) ---------------------------------------------------------------------------------
    def send(self, frame: bytes) -> bool:
        """Queue one complete frame. False (and counted) if the queue is full or the link is down."""
        if not self._connected.is_set():
            return False
        try:
            self._txq.put_nowait(bytes(frame))
            return True
        except queue.Full:
            with self._lock:
                self.tx_queue_overflow += 1
            return False

    def stats(self) -> dict:
        with self._lock:
            return dict(bytes_rx=self.bytes_rx, bytes_tx=self.bytes_tx, frames_tx=self.frames_tx,
                        tx_queue_overflow=self.tx_queue_overflow, tx_errors=self.tx_errors,
                        rx_errors=self.rx_errors, reconnects=self.reconnects, tx_queue_len=self._txq.qsize(),
                        connected=self._connected.is_set())

    # ---- internals ----------------------------------------------------------------------------------------------
    def _report(self, exc: Exception) -> None:
        log.error("UART failure: %s", exc)
        if self._on_io_error is not None:
            try:
                self._on_io_error(exc)
            except Exception:  # pragma: no cover
                log.exception("on_io_error callback")

    def _disconnect(self, exc: Exception) -> None:
        if self._connected.is_set():
            self._connected.clear()
            self._report(exc)
            self.link.close()
            with self._lock:
                try:                                        # frames queued for a dead link are stale
                    while True:
                        self._txq.get_nowait()
                except queue.Empty:
                    pass

    def _reconnect(self) -> None:
        backoff = REOPEN_BACKOFF_MIN_S
        while not self._stop.is_set():
            try:
                self.link.open()
            except Exception as exc:  # noqa: BLE001
                self.last_open_error = str(exc)
                log.warning("re-open failed (%s); retry in %.2f s", exc, backoff)
                if self._stop.wait(backoff):
                    return
                backoff = min(backoff * 2, REOPEN_BACKOFF_MAX_S)
                continue
            with self._lock:
                self.reconnects += 1
                self.opens += 1
            self._connected.set()
            log.warning("UART re-connected (reconnect #%d)", self.reconnects)
            if self._on_connect is not None:
                try:
                    self._on_connect()
                except Exception:  # pragma: no cover
                    log.exception("on_connect callback")
            return

    def _rx_loop(self) -> None:
        while not self._stop.is_set():
            if not self._connected.is_set():
                self._reconnect()
                continue
            try:
                data = self.link.read(READ_SIZE)
            except Exception as exc:  # noqa: BLE001
                with self._lock:
                    self.rx_errors += 1
                self._disconnect(exc)
                continue
            if not data:
                continue
            with self._lock:
                self.bytes_rx += len(data)
            try:
                self._on_bytes(data)
            except Exception:  # noqa: BLE001
                log.exception("rx callback")

    def _tx_loop(self) -> None:
        while not self._stop.is_set():
            try:
                frame = self._txq.get(timeout=0.05)
            except queue.Empty:
                continue
            if not self._connected.is_set():
                continue
            try:
                self.link.write(frame)
            except Exception as exc:  # noqa: BLE001
                with self._lock:
                    self.tx_errors += 1
                self._disconnect(exc)
                continue
            with self._lock:
                self.bytes_tx += len(frame)
                self.frames_tx += 1


class UartLinkWorker(threading.Thread):
    """Runs the protocol tick loop on top of a UartDriver. Public API matches the old SpiLinkWorker."""

    def __init__(self, link, monitor: CommunicationMonitor, state: VehicleState,
                 on_io_error: Optional[Callable[[Exception], None]] = None,
                 heartbeat_interval_s: Optional[float] = None, driver_open: bool = False) -> None:
        super().__init__(name="uart-link", daemon=True)
        self.monitor, self.state = monitor, state
        kw = {} if heartbeat_interval_s is None else {"heartbeat_interval_s": heartbeat_interval_s}
        self.driver = UartDriver(link, on_bytes=lambda d: self.handler.on_bytes(d),
                                 on_connect=self._on_connect, on_io_error=self._io_error)
        self.handler = ProtocolHandler(monitor, state, self.driver.send, **kw)
        self._user_io_error = on_io_error
        self._stop_evt = threading.Event()
        if driver_open:                            # the caller already opened the port
            self.driver._connected.set()
            self.driver.opens = 1

    # ---- callbacks ----------------------------------------------------------------------------------------------
    def _io_error(self, exc: Exception) -> None:
        self.monitor.on_io_error()
        if self._user_io_error is not None:
            self._user_io_error(exc)

    def _on_connect(self) -> None:
        self.handler.on_link_reset()

    # ---- API -------------------------------------------------------------------------------------------------------
    def send_command(self, name: str, builder: Callable[[int], bytes]) -> CommandHandle:
        return self.handler.send_command(name, builder)

    @property
    def transactions(self) -> int:                 # compatibility: frames exchanged
        return self.handler.frames_rx + self.handler.frames_tx

    def stats(self) -> dict:
        d = self.driver.stats()
        d.update({f"decoder_{k}": v for k, v in self.handler.decoder.stats().items()})
        d.update(frames_rx=self.handler.frames_rx, frames_tx_protocol=self.handler.frames_tx)
        return d

    def stop(self) -> None:
        self._stop_evt.set()
        self.driver.stop()

    def run(self) -> None:
        log.info("UART link worker started (%s)", getattr(self.driver.link, "port", "link"))
        if not self.driver.connected:
            try:
                self.driver.open_first()
            except Exception as exc:  # noqa: BLE001
                self._io_error(exc)
        self.driver.start()
        while not self._stop_evt.wait(TICK_INTERVAL_S):
            try:
                self.handler.tick()
            except Exception:  # noqa: BLE001
                log.exception("link worker error")
        log.info("UART link worker stopped")

    def join(self, timeout: Optional[float] = None) -> None:
        super().join(timeout)
        self.driver.join(timeout or 2.0)

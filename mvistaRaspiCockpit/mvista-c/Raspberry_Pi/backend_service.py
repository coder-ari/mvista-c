#!/usr/bin/env python3
"""Headless UART backend service for the MVISTA-C Qt HMI.

Reuses the existing Cockpit Domain Controller stack unchanged:
    SerialLink / UartDriver / UartLinkWorker (uart_driver.py) - the ONLY owner of the serial port, RX/TX threads, reconnect
    ProtocolHandler (protocol_handler.py)      - dispatch, ACK/retry, host heartbeat
    packet_decoder / packet_encoder / protocol - stream framing, CRC32, payload codecs
    VehicleState, CommunicationMonitor          - thread-safe latest state, link health
    CommandInterface (main.py)                  - text command parser (scenario, speed, hazard, ...)

BLE (ble_gatt_server.py, own thread + GLib loop, BlueZ over D-Bus): the phone is a GATT *client* of the "MVistaPi" peripheral.
    Android -> Pi : navigation JSON written to the Navigation characteristic -> validated -> IPC "navigation" message
    Pi -> Android : decoded STM32 telemetry (fuel %, battery V, speed) -> Vehicle characteristic notifications
    BLE never replaces UART: the STM32 stays the only source of vehicle data. The BLE thread talks to this class only through
    a queue.Queue (events in) and publish_vehicle() (values out); neither can block the UART RX/TX threads.

IPC (QProcess <-> this process): newline-delimited JSON.
    stdout : ONLY JSON objects, one per line (telemetry, status, diagnostics, command_status, error, hello, shutdown,
             ble_status, navigation)
    stderr : all human readable logs (also --log-file)
    stdin  : JSON objects, one per line:
             {"type":"command","id":7,"command":"scenario warnings"}
             {"type":"ping","id":1}   {"type":"shutdown"}

All telemetry values come from decoded UART frames; this module never generates vehicle data.
Exit codes: 0 clean shutdown, 2 start-up/configuration error.
"""
from __future__ import annotations

import argparse
import importlib
import json
import logging
import os
import queue
import signal
import sys
import threading
import time
from typing import Callable, Optional

from ble_protocol import build_vehicle_payload
from communication_monitor import CommunicationMonitor
from main import CommandInterface
from protocol import (TT_ABS, TT_COOLANT_LEVEL, TT_HAZARD, TT_HIGH_BEAM, TT_LEFT, TT_LOW_FUEL, TT_OIL,
                      TT_OVERHEAT, TT_RIGHT, TT_SEATBELT, TT_BATTERY, WARN_ABS, WARN_BATTERY,
                      WARN_COOLANT_LEVEL, WARN_LOW_FUEL, WARN_OIL, WARN_OVERHEAT, WARN_SEATBELT,
                      gear_name, SCENARIO_NAMES)
from uart_driver import DEFAULT_BAUD, DEFAULT_PORT, CommandHandle, SerialLink, UartLinkWorker
from vehicle_state import VehicleSnapshot, VehicleState

log = logging.getLogger("cockpit.backend")

IPC_VERSION = 1
STATUS_INTERVAL_S = 1.0
OPEN_RETRY_MIN_S = 1.0
OPEN_RETRY_MAX_S = 10.0
ERROR_REPEAT_S = 30.0


# ------------------------------------------------------------------------------------------------
# Pure message builders (unit-tested)
# ------------------------------------------------------------------------------------------------
def build_telemetry_message(snap: VehicleSnapshot, mon: dict, connected: bool) -> Optional[dict]:
    """Convert the latest decoded state into the JSON telemetry message (None if nothing decoded yet)."""
    t = snap.tel
    if t is None:
        return None
    tt = snap.telltale_bitmap          # telemetry bitmap is primary, TELLTALE_STATUS the fallback
    wb = snap.warning_bitmap
    return {
        "type": "telemetry",
        "connected": bool(connected),
        "speed_kph": round(t.speed_dkmh / 10.0, 1),
        "rpm": int(t.rpm),
        "fuel_percent": round(t.fuel_pm / 10.0, 1),
        "coolant_temp_c": round(t.coolant_dc / 10.0, 1),
        "coolant_level_percent": int(t.coolant_level),
        "battery_voltage": round(t.battery_mv / 1000.0, 3),
        "gear_protocol_code": int(t.gear),
        "gear_label": gear_name(t.gear),
        "ignition": int(t.ignition),
        "simulation_running": bool(t.sim_running),
        "scenario": int(t.scenario),
        "scenario_name": SCENARIO_NAMES.get(t.scenario, "?"),
        "sim_time_ms": int(t.sim_time_ms),
        "left_indicator": bool(tt & TT_LEFT),
        "right_indicator": bool(tt & TT_RIGHT),
        "hazard": bool(tt & TT_HAZARD),
        "high_beam": bool(tt & TT_HIGH_BEAM),
        "low_fuel_warning": bool(wb & WARN_LOW_FUEL),
        "overheat_warning": bool(wb & WARN_OVERHEAT),
        "abs_warning": bool(wb & WARN_ABS),
        "battery_warning": bool(wb & WARN_BATTERY),
        "oil_warning": bool(wb & WARN_OIL),
        "seatbelt_warning": bool(wb & WARN_SEATBELT),
        "coolant_level_warning": bool(wb & WARN_COOLANT_LEVEL),
        "engine_warning": bool(wb & (WARN_OVERHEAT | WARN_OIL | WARN_COOLANT_LEVEL)),
        "telltale_bitmap": int(tt),
        "warning_bitmap": int(wb),
        "sequence": mon.get("last_sequence"),
        "communication_rate_hz": int(round(mon.get("rate_hz", 0.0))),
        "crc_errors": mon.get("crc_errors", 0),
        "invalid_frames": mon.get("invalid_frames", 0),
        "sequence_errors": mon.get("seq_errors", 0),
    }


def build_status_message(mon: dict, connected: bool, backend_state: str, detail: str = "") -> dict:
    return {
        "type": "status",
        "backend_state": backend_state,
        "connected": bool(connected),
        "stm32_status": mon["stm32_status"],
        "link_status": mon["link_status"],
        "spi_status": mon["link_status"],            # deprecated alias (pre-UART IPC name)
        "protocol_version": mon["protocol_version"],
        "sequence": mon["last_sequence"],
        "communication_rate_hz": int(round(mon["rate_hz"])),
        "frames_ok": mon["frames_ok"],
        "crc_errors": mon["crc_errors"],
        "invalid_frames": mon["invalid_frames"],
        "sequence_errors": mon["seq_errors"],
        "lost_frames": mon["lost_frames"],
        "timeouts": mon["timeouts"],
        "stm32_resets": mon["stm32_resets"],
        "recoveries": mon["recoveries"],
        "detail": detail,
    }


def build_ble_status_message(status: dict) -> dict:
    """IPC `ble_status` from a BleGattServer status dict. `state` is one of
    disabled | starting | unavailable | advertising | connected | ready | disconnected | stopped.
    `ready` (= phone connected AND vehicle notifications subscribed) is what lets the HMI leave the pairing screen."""
    return {
        "type": "ble_status",
        "state": str(status.get("state", "unavailable")),
        "advertising": bool(status.get("advertising", False)),
        "connected": bool(status.get("connected", False)),
        "subscribed": bool(status.get("subscribed", False)),
        "ready": bool(status.get("ready", False)),
        "device_name": str(status.get("device_name", "")),
        "phone_name": str(status.get("phone_name", "")),
        "phone_address": str(status.get("phone_address", "")),
        "mtu": int(status.get("mtu", 0) or 0),
        "detail": str(status.get("detail", "")),
    }


def build_diag_message(snap: VehicleSnapshot) -> Optional[dict]:
    d = snap.diag
    if d is None:
        return None
    return {
        "type": "diagnostics",
        "stm32_uptime_ms": d.uptime_ms, "stm32_frames_tx": d.frames_tx, "stm32_rx_valid": d.rx_valid,
        "stm32_crc_errors": d.crc_errors, "stm32_invalid_frames": d.invalid_frames,
        "stm32_seq_errors": d.seq_errors, "stm32_dma_errors": d.dma_errors,
        "stm32_incomplete_txn": d.incomplete_txn, "stm32_spi_errors": d.spi_errors,
        "stm32_host_timeouts": d.host_timeouts, "stm32_free_heap": d.free_heap,
        "stm32_min_stack_words": d.min_stack_words, "stm32_host_connected": bool(d.diag_flags & 1),
    }


# ------------------------------------------------------------------------------------------------
class JsonEmitter:
    """Thread-safe writer of newline-delimited JSON to the REAL stdout pipe."""

    def __init__(self, stream) -> None:
        self._stream = stream
        self._lock = threading.Lock()
        self.broken = False

    def emit(self, obj: dict) -> bool:
        try:
            line = json.dumps(obj, separators=(",", ":"), allow_nan=False)
        except (TypeError, ValueError):
            log.exception("cannot serialise message %r", obj.get("type"))
            return False
        with self._lock:
            if self.broken:
                return False
            try:
                self._stream.write(line + "\n")
                self._stream.flush()
                return True
            except (BrokenPipeError, ValueError, OSError):
                self.broken = True
                return False


class JsonCommandInterface(CommandInterface):
    """Reuses CommandInterface.execute() (the text command parser and command builders) and
    reports results as JSON instead of terminal status text."""

    def __init__(self, worker: UartLinkWorker, emitter: JsonEmitter, on_quit: Callable[[], None]) -> None:
        super().__init__(worker, self._info, on_quit)
        self._emitter = emitter
        self.current_id = None
        self.current_text = ""

    def _info(self, msg: str) -> None:
        # CommandInterface only calls on_status for rejections / help (parse errors, bad arguments)
        self._emitter.emit({"type": "command_status", "id": self.current_id, "command": self.current_text,
                            "state": "rejected", "message": msg})

    def _track(self, h: CommandHandle) -> None:
        cmd_id, text, emitter = self.current_id, self.current_text, self._emitter
        emitter.emit({"type": "command_status", "id": cmd_id, "command": text, "state": "sent", "name": h.name})

        def waiter() -> None:
            h.wait(3.0)
            state = "timeout" if h.status == -1 or h.status is None else ("ack" if h.status == 0 else "nack")
            emitter.emit({"type": "command_status", "id": cmd_id, "command": text, "state": state,
                          "name": h.name, "result": h.result_text})
        threading.Thread(target=waiter, name="cmd-wait", daemon=True).start()

    def run(self, cmd_id, text: str) -> None:
        self.current_id, self.current_text = cmd_id, text
        self.execute(text)


# ------------------------------------------------------------------------------------------------
class BackendService:
    def __init__(self, link_factory: Callable[[], object], emitter: JsonEmitter, timeout_s: float = 0.5,
                 heartbeat_interval_s: float = 0.2,
                 ble_factory: Optional[Callable[["queue.Queue[dict]"], object]] = None) -> None:
        self.heartbeat_interval_s = heartbeat_interval_s
        # BLE GATT peripheral (None = BLE not used). It reports through this queue; see _ble_pump().
        self.ble_events: "queue.Queue[dict]" = queue.Queue()
        self.ble = ble_factory(self.ble_events) if ble_factory is not None else None
        self._ble_thread: Optional[threading.Thread] = None
        self._ble_done = threading.Event()              # set once ble.stop() returned: pump may exit when drained
        self._link_factory = link_factory
        self.emitter = emitter
        self.state = VehicleState()
        self.monitor = CommunicationMonitor(timeout_s=timeout_s)
        self.link = None
        self.worker: Optional[UartLinkWorker] = None
        self.ci: Optional[JsonCommandInterface] = None
        self.backend_state = "starting"
        self.detail = ""
        self._stop = threading.Event()
        self._wake = threading.Event()
        self.state.add_listener(lambda kind: self._wake.set())
        self._last_error_time = {}

    # ---- lifecycle -----------------------------------------------------------------------------
    def request_stop(self) -> None:
        self._stop.set()
        self._wake.set()

    def _emit_error(self, code: str, message: str, fatal: bool = False) -> None:
        now = time.monotonic()
        if not fatal and now - self._last_error_time.get(code, -1e9) < ERROR_REPEAT_S:
            return
        self._last_error_time[code] = now
        log.error("%s: %s", code, message)
        self.emitter.emit({"type": "error", "code": code, "message": message, "fatal": fatal})

    def _open_link(self) -> bool:
        link = None
        try:
            link = self._link_factory()
            link.open()
        except Exception as exc:  # noqa: BLE001  (pyserial missing, device busy, permission ...)
            if link is not None:
                try:
                    link.close()
                except Exception:  # noqa: BLE001
                    pass
            self.backend_state = "link_unavailable"
            self.detail = f"{type(exc).__name__}: {exc}"
            self._emit_error("link_open_failed", self.detail)
            return False
        self.link = link
        return True

    def run(self) -> int:
        self.emitter.emit({"type": "hello", "ipc_version": IPC_VERSION, "pid": os.getpid()})
        threading.Thread(target=self._publisher, name="publisher", daemon=True).start()
        self._start_ble()                               # phone pairing does not depend on the STM32 link

        backoff = OPEN_RETRY_MIN_S
        while not self._stop.is_set() and not self._open_link():
            self._stop.wait(backoff)                    # keep the process alive; no restart loop needed
            backoff = min(backoff * 2, OPEN_RETRY_MAX_S)
        if self._stop.is_set():
            return self._shutdown()

        self.worker = UartLinkWorker(self.link, self.monitor, self.state,
                                     heartbeat_interval_s=self.heartbeat_interval_s, driver_open=True,
                                     on_io_error=lambda exc: self._emit_error("link_io_error",
                                                                              f"{type(exc).__name__}: {exc}"))
        self.ci = JsonCommandInterface(self.worker, self.emitter, self.request_stop)
        self.worker.start()
        self.backend_state = "running"
        self.detail = ""
        log.info("UART link worker started")
        self._wake.set()
        while not self._stop.wait(0.2):
            if not self.worker.is_alive():
                self._emit_error("worker_died", "UART link worker thread stopped unexpectedly", fatal=True)
                self.backend_state = "failed"
                break
        return self._shutdown()

    def _shutdown(self) -> int:
        self.backend_state = "stopping"
        self._stop.set()
        self._wake.set()
        if self.worker is not None:
            self.worker.stop()
            self.worker.join(timeout=2.0)
        if self.link is not None:
            try:
                self.link.close()
            except Exception:  # noqa: BLE001
                log.exception("closing link")
        self._stop_ble()
        self.emitter.emit({"type": "shutdown"})
        log.info("backend stopped")
        return 0

    # ---- BLE -----------------------------------------------------------------------------------------------
    def _start_ble(self) -> None:
        if self.ble is None:
            return
        self._ble_thread = threading.Thread(target=self._ble_pump, name="ble-events", daemon=True)
        self._ble_thread.start()
        try:
            self.ble.start()
        except Exception as exc:  # noqa: BLE001  - BLE must never take the UART backend down
            log.exception("BLE start failed")
            self.ble_events.put({"kind": "status", "status": {"state": "unavailable", "detail": f"{type(exc).__name__}: {exc}"}})

    def _stop_ble(self) -> None:
        if self.ble is None:
            return
        try:
            self.ble.stop()                             # unregisters the advertisement + GATT application with BlueZ
        except Exception:  # noqa: BLE001
            log.exception("BLE stop failed")
        self._ble_done.set()
        if self._ble_thread is not None:
            self._ble_thread.join(timeout=2.0)

    def _ble_pump(self) -> None:
        """Dedicated thread: BLE events (queue) -> IPC messages. Exits only after ble.stop() returned AND the queue is
        drained, so the final 'stopped' status still reaches Qt."""
        while True:
            try:
                ev = self.ble_events.get(timeout=0.2)
            except queue.Empty:
                if self._ble_done.is_set():
                    return
                continue
            try:
                kind = ev.get("kind")
                if kind == "status":
                    self.emitter.emit(build_ble_status_message(ev["status"]))
                elif kind == "navigation":
                    self.emitter.emit(ev["message"])
                elif kind == "error":
                    self._emit_error(str(ev.get("code", "ble_error")), str(ev.get("message", "")))
            except Exception:  # noqa: BLE001
                log.exception("bad BLE event %r", ev)

    def _publish_vehicle_ble(self, snap: VehicleSnapshot, mon: dict, connected: bool) -> None:
        """Newest STM32-derived values -> BLE notification scheduler (rate limited inside the BLE module).
        When the STM32 link is down the payload is a *stale* marker, never the last values."""
        try:
            msg = build_telemetry_message(snap, mon, connected)
            self.ble.publish_vehicle(build_vehicle_payload(msg, connected))
        except Exception:  # noqa: BLE001
            log.exception("publishing vehicle data to BLE")

    # ---- publishing ---------------------------------------------------------------------------------
    def _publisher(self) -> None:
        last_tel = last_diag = -1
        last_ble_key = None
        last_conn: Optional[bool] = None
        last_status_text = ""
        last_status_time = 0.0
        while not self._stop.is_set():
            self._wake.wait(0.05)
            self._wake.clear()
            if self._stop.is_set():
                break
            snap = self.state.snapshot()
            mon = self.monitor.snapshot()
            connected = self.monitor.is_connected()
            if self.ble is not None:
                key = (self.state.telemetry_count, connected)
                if key != last_ble_key:
                    last_ble_key = key
                    self._publish_vehicle_ble(snap, mon, connected)
            if self.state.telemetry_count != last_tel:
                last_tel = self.state.telemetry_count
                msg = build_telemetry_message(snap, mon, connected)
                if msg is not None:
                    self.emitter.emit(msg)
            if self.state.diag_count != last_diag:
                last_diag = self.state.diag_count
                dmsg = build_diag_message(snap)
                if dmsg is not None:
                    self.emitter.emit(dmsg)
            now = time.monotonic()
            status_text = f"{connected}|{mon['stm32_status']}|{mon['link_status']}|{self.backend_state}"
            if connected != last_conn or status_text != last_status_text or now - last_status_time >= STATUS_INTERVAL_S:
                if last_conn is not None and connected != last_conn:
                    log.warning("STM32 link %s", "CONNECTED" if connected else "LOST")
                last_conn, last_status_text, last_status_time = connected, status_text, now
                self.emitter.emit(build_status_message(mon, connected, self.backend_state, self.detail))

    # ---- stdin -------------------------------------------------------------------------------------------
    def handle_input_line(self, line: str) -> None:
        line = line.strip()
        if not line:
            return
        try:
            msg = json.loads(line)
            if not isinstance(msg, dict):
                raise ValueError("message must be a JSON object")
        except ValueError as exc:
            self._emit_error_now("invalid_json", f"{exc}: {line[:80]!r}")
            return
        mtype = msg.get("type")
        if mtype == "command":
            text = msg.get("command")
            if not isinstance(text, str) or not text.strip():
                self.emitter.emit({"type": "command_status", "id": msg.get("id"), "command": text,
                                   "state": "rejected", "message": "field 'command' must be a non-empty string"})
            elif self.ci is None:
                self.emitter.emit({"type": "command_status", "id": msg.get("id"), "command": text,
                                   "state": "rejected", "message": "serial link not available"})
            else:
                self.ci.run(msg.get("id"), text.strip())
        elif mtype == "ping":
            self.emitter.emit({"type": "pong", "id": msg.get("id")})
        elif mtype == "shutdown":
            self.request_stop()
        else:
            self._emit_error_now("unknown_message", f"unknown message type {mtype!r}")

    def _emit_error_now(self, code: str, message: str) -> None:
        log.warning("%s: %s", code, message)
        self.emitter.emit({"type": "error", "code": code, "message": message, "fatal": False})

    def stdin_loop(self, stream) -> None:
        """Dedicated thread: never blocks UART traffic. EOF (parent died/closed pipe) => clean shutdown."""
        try:
            for line in stream:
                self.handle_input_line(line)
                if self._stop.is_set():
                    return
        except Exception:  # noqa: BLE001
            log.exception("stdin loop")
        log.info("stdin closed - shutting down")
        self.request_stop()


# ------------------------------------------------------------------------------------------------
def make_link_factory(args) -> Callable[[], object]:
    if args.link_factory:                      # TEST HOOK ONLY: "module:function" returning a SerialLink-compatible object
        mod_name, _, fn_name = args.link_factory.partition(":")
        fn = getattr(importlib.import_module(mod_name), fn_name or "create")
        log.warning("USING TEST LINK FACTORY %s - NOT REAL HARDWARE", args.link_factory)
        return lambda: fn(args)
    return lambda: SerialLink(args.port, args.baud)


def make_ble_factory(args) -> Optional[Callable[["queue.Queue[dict]"], object]]:
    if args.no_ble:
        from ble_gatt_server import NullBleServer      # reports state "disabled"; no D-Bus involved
        return lambda events: NullBleServer(events)
    if args.ble_factory:                       # TEST HOOK ONLY: "module:function(events_queue, args)" -> BLE server stand-in
        mod_name, _, fn_name = args.ble_factory.partition(":")
        fn = getattr(importlib.import_module(mod_name), fn_name or "create")
        log.warning("USING TEST BLE FACTORY %s - NOT REAL BLE", args.ble_factory)
        return lambda events: fn(events, args)
    from ble_gatt_server import BleGattServer
    return lambda events: BleGattServer(events, name=args.ble_name, adapter=args.ble_adapter)


def parse_args(argv=None):
    p = argparse.ArgumentParser(description="Headless UART backend for the MVISTA-C HMI (JSON over stdin/stdout)")
    p.add_argument("--port", default=os.environ.get("MVISTA_UART_PORT", DEFAULT_PORT),
                   help="serial device (UART0 on GPIO14/15; env MVISTA_UART_PORT)")
    p.add_argument("--baud", type=int, default=int(os.environ.get("MVISTA_UART_BAUD", DEFAULT_BAUD)),
                   help="baud rate, must match firmware CDC_UART_BAUD (env MVISTA_UART_BAUD)")
    p.add_argument("--heartbeat-ms", type=float, default=200.0, help="host heartbeat interval when idle")
    p.add_argument("--timeout", type=float, default=0.5, help="seconds without a valid frame -> disconnected")
    p.add_argument("--log-file", default=None, help="additionally log to this file (stderr is always used)")
    p.add_argument("--verbose", action="store_true")
    p.add_argument("--no-ble", action="store_true", help="do not start the BLE GATT server (UART/STM32 only)")
    p.add_argument("--ble-name", default=os.environ.get("MVISTA_BLE_NAME", "MVistaPi"),
                   help="advertised BLE device name (env MVISTA_BLE_NAME); the Android app looks for the service UUID")
    p.add_argument("--ble-adapter", default=os.environ.get("MVISTA_BLE_ADAPTER"),
                   help="BlueZ adapter, e.g. hci0 (default: first adapter with GATT + LE advertising)")
    p.add_argument("--ble-factory", default=None, help=argparse.SUPPRESS)
    p.add_argument("--link-factory", default=None, help=argparse.SUPPRESS)
    return p.parse_args(argv)


def main(argv=None) -> int:
    args = parse_args(argv)

    # Keep the real stdout pipe exclusively for JSON; anything else that writes to fd 1 goes to stderr.
    json_out = os.fdopen(os.dup(1), "w", buffering=1, encoding="utf-8")
    os.dup2(2, 1)
    sys.stdout = sys.stderr

    handlers = [logging.StreamHandler(sys.stderr)]
    if args.log_file:
        handlers.append(logging.FileHandler(args.log_file))
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO, handlers=handlers,
                        format="%(asctime)s %(levelname)s %(name)s: %(message)s")

    emitter = JsonEmitter(json_out)
    try:
        service = BackendService(make_link_factory(args), emitter, timeout_s=args.timeout,
                                 heartbeat_interval_s=args.heartbeat_ms / 1000.0,
                                 ble_factory=make_ble_factory(args))
    except Exception as exc:  # noqa: BLE001
        log.exception("cannot create backend")
        emitter.emit({"type": "error", "code": "startup_failed", "message": str(exc), "fatal": True})
        return 2
    signal.signal(signal.SIGTERM, lambda *_: service.request_stop())
    signal.signal(signal.SIGINT, lambda *_: service.request_stop())
    threading.Thread(target=service.stdin_loop, args=(sys.stdin,), name="stdin", daemon=True).start()
    rc = service.run()
    return rc


if __name__ == "__main__":
    sys.exit(main())

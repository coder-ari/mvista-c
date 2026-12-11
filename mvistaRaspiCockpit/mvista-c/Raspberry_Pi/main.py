#!/usr/bin/env python3
"""Cockpit Domain Controller - Raspberry Pi 5 UART host, decoder and terminal dashboard.

Talks to a real STM32F446RE over a 3.3 V TTL UART (GPIO14/15 = UART0, 8N1, default 921600 baud), full duplex:
the STM32 streams telemetry by itself, the host sends commands and a periodic heartbeat. Frames are the
unchanged 256-byte CDC frames, located in the byte stream by the stream decoder.
Every number on the screen is decoded from frames received from the STM32.

Interactive commands (type + Enter while the dashboard is running):
  start | stop | scenario <idle|city|highway|warnings|manual|0-4> | speed <0-220>
  indicator <off|left|right|auto> | hazard <on|off|auto> | full | period <10-1000> | help | quit
"""
from __future__ import annotations

import argparse
import logging
import os
import select
import shlex
import signal
import sys
import threading
import time

import packet_encoder as enc
from communication_monitor import CommunicationMonitor
from protocol import (SCENARIO_NAMES, TT_ABS, TT_COOLANT_LEVEL, TT_HAZARD, TT_HIGH_BEAM, TT_LEFT,
                      TT_LOW_FUEL, TT_OIL, TT_RIGHT, TT_SEATBELT, TT_BATTERY, gear_name)
from uart_driver import (DEFAULT_BAUD, DEFAULT_PORT, CommandHandle, SerialLink, UartLinkWorker)
from vehicle_state import VehicleSnapshot, VehicleState

log = logging.getLogger("cockpit")

IGNITION_NAMES = {0: "OFF", 1: "ACC", 2: "ON", 3: "START"}
SCENARIO_BY_NAME = {v.lower(): k for k, v in SCENARIO_NAMES.items()}
HELP_TEXT = ("start | stop | scenario <idle|city|highway|warnings|manual|0-4> | speed <0-220> | "
             "indicator <off|left|right|auto> | hazard <on|off|auto> | full | period <ms> | quit")


# ---------------------------------------------------------------------------------------------
# Dashboard
# ---------------------------------------------------------------------------------------------
def _onoff(flag: bool) -> str:
    return "ON" if flag else "OFF"


def format_dashboard(snap: VehicleSnapshot, mon: dict, status_line: str = "", prompt: str = "") -> str:
    """Pure function: build the dashboard text from decoded data (unit-testable)."""
    t = snap.tel
    d = snap.diag
    bar = "=" * 48
    sub = "-" * 47
    seq = "-" if mon["last_sequence"] is None else str(mon["last_sequence"])
    L = [bar, "       COCKPIT DOMAIN CONTROLLER", bar, ""]
    L.append(f" STM32 STATUS       : {mon['stm32_status']}")
    L.append(f" LINK STATUS        : {mon['link_status']}")
    L.append(f" PROTOCOL VERSION   : {mon['protocol_version'] or '-'}")
    L.append(f" LAST SEQUENCE      : {seq}")
    L.append(f" COMMUNICATION RATE : {mon['rate_hz']:.0f} Hz")
    L += ["", " VEHICLE TELEMETRY", " " + sub]
    if t is None:
        L += [" (no telemetry received yet)"] + [""] * 6
    else:
        L.append(f" SPEED              : {t.speed_dkmh / 10:.0f} km/h")
        L.append(f" ENGINE RPM         : {t.rpm} RPM")
        L.append(f" GEAR               : {gear_name(t.gear)}")
        L.append(f" FUEL               : {t.fuel_pm / 10:.0f} %")
        L.append(f" COOLANT            : {t.coolant_dc / 10:.0f} C")
        L.append(f" COOLANT LEVEL      : {t.coolant_level} %")
        L.append(f" BATTERY VOLTAGE    : {t.battery_mv / 1000:.1f} V")
    if t is not None:
        L.append(f" IGNITION           : {IGNITION_NAMES.get(t.ignition, '?')}")
        L.append(f" SIMULATION         : {'RUNNING' if t.sim_running else 'STOPPED'}"
                 f" ({SCENARIO_NAMES.get(t.scenario, '?')}, t={t.sim_time_ms / 1000:.1f} s)")
    L += ["", " TELLTALES", " " + sub]
    for label, bit in (("LEFT INDICATOR", TT_LEFT), ("RIGHT INDICATOR", TT_RIGHT),
                       ("HAZARD", TT_HAZARD), ("HIGH BEAM", TT_HIGH_BEAM), ("LOW FUEL", TT_LOW_FUEL),
                       ("ABS", TT_ABS), ("BATTERY", TT_BATTERY), ("OIL PRESSURE", TT_OIL),
                       ("SEATBELT", TT_SEATBELT), ("COOLANT LEVEL", TT_COOLANT_LEVEL)):
        L.append(f" {label:<18} : {_onoff(snap.telltale_on(bit))}")
    L.append(f" {'ENGINE WARNING':<18} : {_onoff(snap.engine_warning)}")
    L += ["", " DIAGNOSTICS   (host counters  [STM32 counters])", " " + sub]

    def pair(host, stm):
        return f"{host}" + (f"   [STM32: {stm}]" if d is not None else "")
    L.append(f" CRC ERRORS         : {pair(mon['crc_errors'], d.crc_errors if d else 0)}")
    L.append(f" DMA ERRORS         : {'n/a   [STM32: ' + str(d.dma_errors) + ']' if d else 'n/a'}")
    L.append(f" SEQUENCE ERRORS    : {pair(mon['seq_errors'], d.seq_errors if d else 0)}"
             f"  (lost frames: {mon['lost_frames']})")
    L.append(f" INVALID FRAMES     : {pair(mon['invalid_frames'], d.invalid_frames if d else 0)}")
    L.append(f" TIMEOUTS           : {mon['timeouts']}   STM32 RESETS: {mon['stm32_resets']}"
             f"   RECOVERIES: {mon['recoveries']}")
    if d is not None:
        L.append(f" STM32 UPTIME       : {d.uptime_ms / 1000:.1f} s   INCOMPLETE TXN: {d.incomplete_txn}"
                 f"   FREE HEAP: {d.free_heap} B")
    L += ["", bar, f" {status_line}", f" cmd> {prompt}"]
    return "\n".join(L)


class Terminal:
    """ANSI full-screen refresh + cbreak line editor (works on a real TTY)."""

    def __init__(self) -> None:
        self.buf = ""
        self.status = "type 'help' for commands"
        self._old = None

    def enter(self) -> None:
        sys.stdout.write("\x1b[2J\x1b[?25l")
        if sys.stdin.isatty():
            import termios
            import tty
            self._old = termios.tcgetattr(sys.stdin)
            tty.setcbreak(sys.stdin.fileno())

    def leave(self) -> None:
        if self._old is not None:
            import termios
            termios.tcsetattr(sys.stdin, termios.TCSADRAIN, self._old)
        sys.stdout.write("\x1b[?25h\n")
        sys.stdout.flush()

    def draw(self, text: str) -> None:
        out = "\x1b[H" + "\n".join(line + "\x1b[K" for line in text.split("\n")) + "\x1b[J"
        sys.stdout.write(out)
        sys.stdout.flush()


# ---------------------------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------------------------
class CommandInterface:
    def __init__(self, worker: UartLinkWorker, on_status, on_quit) -> None:
        self.worker, self.on_status, self.on_quit = worker, on_status, on_quit

    def _track(self, h: CommandHandle) -> None:
        def waiter() -> None:
            h.wait(3.0)
            self.on_status(f"{h.name}: {h.result_text}")
        threading.Thread(target=waiter, daemon=True).start()
        self.on_status(f"{h.name}: sent, waiting for ACK ...")

    def _cmd(self, name, cmd) -> None:
        self._track(self.worker.send_command(name, lambda seq, c=cmd: enc.encode_command(seq, c, 0)))

    def execute(self, line: str) -> None:
        try:
            parts = shlex.split(line)
        except ValueError as e:
            self.on_status(f"parse error: {e}")
            return
        if not parts:
            return
        c, args = parts[0].lower(), [a.lower() for a in parts[1:]]
        try:
            if c in ("start", "start_simulation"):
                self._cmd("START_SIMULATION", enc.cmd_start_simulation())
            elif c in ("stop", "stop_simulation"):
                self._cmd("STOP_SIMULATION", enc.cmd_stop_simulation())
            elif c in ("scenario", "set_scenario"):
                v = args[0]
                sid = SCENARIO_BY_NAME[v] if v in SCENARIO_BY_NAME else int(v)
                if not 0 <= sid < len(SCENARIO_NAMES):
                    raise ValueError("scenario must be 0..4")
                self._cmd(f"SET_SCENARIO({SCENARIO_NAMES[sid]})", enc.cmd_set_scenario(sid))
            elif c in ("speed", "set_speed_target"):
                kmh = int(args[0])
                if not 0 <= kmh <= 220:
                    raise ValueError("speed must be 0..220")
                self._cmd(f"SET_SPEED_TARGET({kmh})", enc.cmd_set_speed_target(kmh))
            elif c in ("indicator", "set_indicator_mode"):
                m = {"off": 0, "left": 1, "right": 2, "auto": 3}[args[0]]
                self._cmd(f"SET_INDICATOR_MODE({args[0]})", enc.cmd_set_indicator_mode(m))
            elif c in ("hazard", "set_hazard_mode"):
                m = {"off": 0, "on": 1, "auto": 2}[args[0]]
                self._cmd(f"SET_HAZARD_MODE({args[0]})", enc.cmd_set_hazard_mode(m))
            elif c in ("full", "request_full_state"):
                self._track(self.worker.send_command("REQUEST_FULL_STATE",
                                                     lambda seq: enc.encode_request_full_state(seq, 0)))
            elif c == "period":
                ms = int(args[0])
                key, val = enc.config_telemetry_period(ms)
                self._track(self.worker.send_command(f"CONFIG_UPDATE(period={ms})",
                                                     lambda seq: enc.encode_config(seq, key, val, 0)))
            elif c in ("quit", "exit", "q"):
                self.on_quit()
            elif c in ("help", "?"):
                self.on_status(HELP_TEXT)
            else:
                self.on_status(f"unknown command '{c}' - {HELP_TEXT}")
        except (IndexError, KeyError, ValueError) as e:
            self.on_status(f"bad arguments: {e}. {HELP_TEXT}")


def keyboard_loop(term: Terminal, ci: CommandInterface, stop: threading.Event) -> None:
    """Reads keys (TTY, cbreak) or lines (pipe). Runs in a daemon thread."""
    if not sys.stdin.isatty():
        for line in sys.stdin:
            if stop.is_set():
                return
            ci.execute(line.strip())
        return
    fd = sys.stdin.fileno()
    while not stop.is_set():
        r, _, _ = select.select([fd], [], [], 0.2)
        if not r:
            continue
        ch = os.read(fd, 1).decode(errors="ignore")
        if ch in ("\n", "\r"):
            line, term.buf = term.buf, ""
            ci.execute(line.strip())
        elif ch in ("\x7f", "\b"):
            term.buf = term.buf[:-1]
        elif ch == "\x03":
            stop.set()
        elif ch.isprintable():
            term.buf += ch


# ---------------------------------------------------------------------------------------------
def parse_args(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", default=DEFAULT_PORT, help="serial device (UART0 on GPIO14/15; see docs/UART_SETUP.md)")
    p.add_argument("--baud", type=int, default=DEFAULT_BAUD, help="baud rate (must match the firmware CDC_UART_BAUD)")
    p.add_argument("--timeout", type=float, default=0.5, help="seconds without a valid frame -> NO RESPONSE")
    p.add_argument("--no-dashboard", action="store_true", help="log to stdout instead of the dashboard")
    p.add_argument("--log-file", default="cockpit_rx.log")
    p.add_argument("--verbose", action="store_true")
    p.add_argument("--exec", dest="commands", action="append", default=[],
                   help="command to send once the STM32 is connected (repeatable)")
    p.add_argument("--duration", type=float, default=0.0, help="exit after N seconds (0 = run until quit)")
    return p.parse_args(argv)


def main(argv=None) -> int:
    args = parse_args(argv)
    level = logging.DEBUG if args.verbose else logging.INFO
    if args.no_dashboard:
        logging.basicConfig(level=level, format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    else:
        logging.basicConfig(level=level, filename=args.log_file,
                            format="%(asctime)s %(levelname)s %(name)s: %(message)s")

    state = VehicleState()
    mon = CommunicationMonitor(timeout_s=args.timeout)
    link = SerialLink(args.port, args.baud)
    try:
        link.open()
    except Exception as e:  # noqa: BLE001
        print(f"Cannot open {args.port}: {e}\nIs UART0 enabled, the serial console disabled, python3-serial "
              f"installed and the port free? (docs/UART_SETUP.md)", file=sys.stderr)
        return 2

    worker = UartLinkWorker(link, mon, state, driver_open=True)
    stop = threading.Event()
    term = Terminal()

    def set_status(msg: str) -> None:
        term.status = msg
        log.info("status: %s", msg)
        if args.no_dashboard:
            print(msg, flush=True)

    ci = CommandInterface(worker, set_status, stop.set)
    signal.signal(signal.SIGINT, lambda *_: stop.set())
    signal.signal(signal.SIGTERM, lambda *_: stop.set())
    worker.start()

    kb = None
    if not args.no_dashboard or not sys.stdin.isatty():
        kb = threading.Thread(target=keyboard_loop, args=(term, ci, stop), daemon=True)
    start = time.monotonic()
    pending_cmds = list(args.commands)
    try:
        if not args.no_dashboard:
            term.enter()
        if kb:
            kb.start()
        while not stop.is_set():
            if pending_cmds and mon.is_connected():
                ci.execute(pending_cmds.pop(0))
            if not args.no_dashboard:
                term.draw(format_dashboard(state.snapshot(), mon.snapshot(), term.status, term.buf))
            if args.duration and time.monotonic() - start >= args.duration:
                break
            stop.wait(0.1)
    finally:
        stop.set()
        worker.stop()
        worker.join(timeout=2.0)
        if not args.no_dashboard:
            term.leave()
        link.close()
    snap = mon.snapshot()
    print(f"frames={snap['frames_ok']} crc={snap['crc_errors']} invalid={snap['invalid_frames']} "
          f"seq_err={snap['seq_errors']} timeouts={snap['timeouts']} resets={snap['stm32_resets']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

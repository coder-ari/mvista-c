"""TEST-ONLY scripted STM32 UART link for hardware-independent tests of backend_service.py and the Qt app.

!! This is NOT real STM32 data and is never used unless backend_service.py is started with
!! --link-factory mock_stm32_link:create (a hidden test hook). The production path always uses SerialLink.

It implements the SerialLink interface (open/close/read/write) like the firmware would at protocol level:
it STREAMS a valid 256-byte frame every 20 ms by itself (no polling - real packet_encoder/CRC), parses the
host's byte stream with the real StreamDecoder, and answers HMI commands with ACK frames.
Test controls (environment variables):
    MOCK_STM32_MUTE_FILE   while this file exists the STM32 is silent and ignores the host ("unplugged")
    MOCK_STM32_OPEN_FAIL   if set, open() raises (serial device unavailable)
"""
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "Raspberry_Pi"))

import packet_encoder as enc  # noqa: E402
from packet_decoder import StreamDecoder  # noqa: E402
from protocol import *  # noqa: E402,F401,F403


class MockStm32Link:
    def __init__(self, args=None):
        self.mute_file = os.environ.get("MOCK_STM32_MUTE_FILE")
        self.seq = 0
        self.frames = 0
        self.t0 = time.monotonic()
        self.host_seen = False
        self.acks = []
        self.scenario = SCN_CITY
        self.running = 1
        self.speed_dkmh = None
        self.ind_override = 3
        self.haz_override = 2
        self.opened = False
        self.rx_host_frames = 0

    # ---- SerialLink interface -------------------------------------------------------------------
    PERIOD_S = 0.02

    def open(self):
        if os.environ.get("MOCK_STM32_OPEN_FAIL"):
            raise OSError("mock: serial device unavailable")
        self.opened = True
        self.port = "mock"
        self._decoder = StreamDecoder()
        self._next_t = time.monotonic()

    def close(self):
        self.opened = False

    def reopen(self):
        self.close()
        self.open()

    def _muted(self):
        return bool(self.mute_file) and os.path.exists(self.mute_file)

    def write(self, data):
        if not self.opened:
            raise OSError("mock: not open")
        if self._muted():
            return
        for f in self._decoder.feed(data):
            self.rx_host_frames += 1
            self.host_seen = True
            if f.header.msg_type == MSG_HMI_COMMAND:
                self._handle_command(f.header.sequence, f.decode())
            elif f.header.msg_type == MSG_REQUEST_FULL_STATE:
                self.acks.append(Ack(MSG_REQUEST_FULL_STATE, ST_OK, f.header.sequence, 0))

    def read(self, size=4096):
        """Streams frames at their own pace (blocks <= 20 ms like a serial read with timeout)."""
        if not self.opened:
            raise OSError("mock: not open")
        out = b""
        end = time.monotonic() + 0.02
        while time.monotonic() < end and not out:
            if self._muted():
                time.sleep(0.005)
                continue
            now = time.monotonic()
            if self.acks:
                out += self._next_frame()
            elif now >= self._next_t:
                out += self._next_frame()
                self._next_t += self.PERIOD_S
                if now - self._next_t > 0.1:
                    self._next_t = now
            else:
                time.sleep(0.002)
        return out

    # ---- behaviour -------------------------------------------------------------------------------
    def _handle_command(self, seq, c):
        status = ST_OK
        if c.cmd == CMD_START_SIMULATION:
            self.running = 1
        elif c.cmd == CMD_STOP_SIMULATION:
            self.running = 0
        elif c.cmd == CMD_SET_SCENARIO:
            if c.arg0 >= 5:
                status = ERR_BAD_PARAM
            else:
                self.scenario, self.speed_dkmh = c.arg0, None
                self.ind_override, self.haz_override = 3, 2
        elif c.cmd == CMD_SET_SPEED_TARGET:
            self.scenario, self.speed_dkmh = SCN_MANUAL, c.arg1 * 10
        elif c.cmd == CMD_SET_INDICATOR_MODE:
            self.ind_override = c.arg0
        elif c.cmd == CMD_SET_HAZARD_MODE:
            self.haz_override = c.arg0
        else:
            status = ERR_BAD_PARAM
        self.acks.append(Ack(MSG_HMI_COMMAND, status, seq, c.cmd))

    def _profile(self):
        """Fixed, easily asserted values per scenario (test fixture, not a vehicle model)."""
        blink_on = (self.frames // 25) % 2 == 0
        tel = Telemetry(speed_dkmh=510, rpm=3800, fuel_pm=800, coolant_dc=890, coolant_level=95,
                        gear=GEAR_1 + 1, ignition=2, sim_running=self.running, battery_mv=13800,
                        scenario=self.scenario, sim_time_ms=int((time.monotonic() - self.t0) * 1000))
        tt = 0
        warn = 0
        left = right = False
        if self.scenario == SCN_IDLE:
            tel.speed_dkmh, tel.rpm, tel.gear = 0, 800, GEAR_P
        elif self.scenario == SCN_HIGHWAY:
            tel.speed_dkmh, tel.rpm, tel.gear = 1800, 5280, GEAR_1 + 5
            tt |= TT_HIGH_BEAM
        elif self.scenario == SCN_WARNINGS:
            tel.speed_dkmh, tel.rpm, tel.gear, tel.fuel_pm, tel.coolant_dc = 800, 3000, GEAR_1 + 3, 120, 1120
            tel.battery_mv = 10900
            warn = (WARN_LOW_FUEL | WARN_OVERHEAT | WARN_ABS | WARN_BATTERY | WARN_OIL | WARN_SEATBELT |
                    WARN_COOLANT_LEVEL)
            tt |= (TT_LOW_FUEL | TT_OVERHEAT | TT_ABS | TT_BATTERY | TT_OIL | TT_SEATBELT | TT_COOLANT_LEVEL |
                   TT_HIGH_BEAM)
        elif self.scenario == SCN_MANUAL and self.speed_dkmh is not None:
            tel.speed_dkmh = self.speed_dkmh
            tel.rpm = 800 + self.speed_dkmh // 10 * 30
        ind = {0: 0, 1: 1, 2: 2}.get(self.ind_override, 0)
        if self.haz_override == 1:
            tt |= TT_HAZARD
            left = right = blink_on
        elif ind:
            left, right = (blink_on and ind == 1), (blink_on and ind == 2)
        if left:
            tt |= TT_LEFT
        if right:
            tt |= TT_RIGHT
        tel.telltale_bitmap, tel.warning_bitmap = tt, warn
        return tel

    def _next_frame(self):
        self.frames += 1
        self.seq = (self.seq + 1) & 0xFFFF
        ts = int((time.monotonic() - self.t0) * 1000)
        flags = (FLAG_BOOT if not self.host_seen else FLAG_HOST_OK) | (FLAG_SIM_RUNNING if self.running else 0)
        if self.acks:
            return enc.encode_frame(MSG_ACK, self.seq, self.acks.pop(0).pack(), flags | FLAG_RESPONSE, ts)
        tel = self._profile()
        if self.frames % 50 == 0:
            d = DiagStatus(uptime_ms=ts, frames_tx=self.frames, rx_valid=self.rx_host_frames,
                           free_heap=20000, min_stack_words=100, diag_flags=1)
            return enc.encode_frame(MSG_DIAGNOSTIC_STATUS, self.seq, d.pack(), flags, ts)
        if self.frames % 25 == 0:
            t = TelltaleStatus(tel.telltale_bitmap, tel.warning_bitmap, self.frames, 1)
            return enc.encode_frame(MSG_TELLTALE_STATUS, self.seq, t.pack(), flags, ts)
        return enc.encode_frame(MSG_VEHICLE_TELEMETRY, self.seq, tel.pack(), flags, ts)


def create(args=None):
    return MockStm32Link(args)

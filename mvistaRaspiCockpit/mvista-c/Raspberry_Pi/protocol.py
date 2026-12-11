"""Cockpit Domain Controller SPI protocol v1 - constants and payload definitions.

Must stay byte-identical with STM32_Firmware/.../App/Inc/cdc_protocol.h.
All fields are little-endian and serialised explicitly with struct (no C struct dumps).
"""
from __future__ import annotations

import struct
from dataclasses import dataclass

FRAME_SIZE = 256
HEADER_SIZE = 16
PAYLOAD_MAX = 236
CRC_SIZE = 4
CRC_OFFSET = FRAME_SIZE - CRC_SIZE  # 252
MAGIC = 0x4344
VERSION = 0x01

# header: magic u16, version u8, msg_type u8, sequence u16, payload_len u16,
#         flags u16, timestamp_ms u32, reserved u16
HEADER_STRUCT = struct.Struct("<HBBHHHIH")
assert HEADER_STRUCT.size == HEADER_SIZE

# ---- message ids -----------------------------------------------------------------
MSG_VEHICLE_TELEMETRY = 0x01
MSG_TELLTALE_STATUS = 0x02
MSG_DIAGNOSTIC_STATUS = 0x03
MSG_HMI_COMMAND = 0x10
MSG_CONFIG_UPDATE = 0x11
MSG_REQUEST_FULL_STATE = 0x12
MSG_ACK = 0x20
MSG_ERROR = 0xFF

MSG_NAMES = {
    MSG_VEHICLE_TELEMETRY: "VEHICLE_TELEMETRY",
    MSG_TELLTALE_STATUS: "TELLTALE_STATUS",
    MSG_DIAGNOSTIC_STATUS: "DIAGNOSTIC_STATUS",
    MSG_HMI_COMMAND: "HMI_COMMAND",
    MSG_CONFIG_UPDATE: "CONFIG_UPDATE",
    MSG_REQUEST_FULL_STATE: "REQUEST_FULL_STATE",
    MSG_ACK: "ACK",
    MSG_ERROR: "ERROR",
}

# ---- header flags ----------------------------------------------------------------
FLAG_BOOT = 1 << 0
FLAG_SIM_RUNNING = 1 << 1
FLAG_RESPONSE = 1 << 2
FLAG_HOST_OK = 1 << 3
FLAG_FULL_STATE = 1 << 4

# ---- status / error codes -------------------------------------------------------------
ST_OK = 0x00
ERR_BAD_MAGIC = 0x01
ERR_BAD_VERSION = 0x02
ERR_BAD_LENGTH = 0x03
ERR_BAD_CRC = 0x04
ERR_BAD_SEQUENCE = 0x05
ERR_UNKNOWN_MSG = 0x06
ERR_BAD_PARAM = 0x07
ERR_BUSY = 0x08

STATUS_NAMES = {
    ST_OK: "OK", ERR_BAD_MAGIC: "BAD_MAGIC", ERR_BAD_VERSION: "BAD_VERSION",
    ERR_BAD_LENGTH: "BAD_LENGTH", ERR_BAD_CRC: "BAD_CRC", ERR_BAD_SEQUENCE: "BAD_SEQUENCE",
    ERR_UNKNOWN_MSG: "UNKNOWN_MSG", ERR_BAD_PARAM: "BAD_PARAM", ERR_BUSY: "BUSY",
}

# ---- HMI commands -----------------------------------------------------------------------
CMD_START_SIMULATION = 0x01
CMD_STOP_SIMULATION = 0x02
CMD_SET_SCENARIO = 0x03
CMD_SET_SPEED_TARGET = 0x05
CMD_SET_INDICATOR_MODE = 0x06
CMD_SET_HAZARD_MODE = 0x07

CFG_TELEMETRY_PERIOD_MS = 0x01

# ---- scenarios ----------------------------------------------------------------------------
SCN_IDLE, SCN_CITY, SCN_HIGHWAY, SCN_WARNINGS, SCN_MANUAL = range(5)
SCENARIO_NAMES = {SCN_IDLE: "IDLE", SCN_CITY: "CITY", SCN_HIGHWAY: "HIGHWAY",
                  SCN_WARNINGS: "WARNINGS", SCN_MANUAL: "MANUAL"}

# ---- gears ---------------------------------------------------------------------------------
GEAR_P, GEAR_R, GEAR_N, GEAR_1 = 0, 1, 2, 3


def gear_name(code: int) -> str:
    if code == GEAR_P:
        return "P"
    if code == GEAR_R:
        return "R"
    if code == GEAR_N:
        return "N"
    if GEAR_1 <= code <= GEAR_1 + 5:
        return str(code - GEAR_1 + 1)
    return "?"


# ---- telltale / warning bitmaps ----------------------------------------------------------------
TT_LEFT = 1 << 0
TT_RIGHT = 1 << 1
TT_HAZARD = 1 << 2
TT_HIGH_BEAM = 1 << 3
TT_LOW_FUEL = 1 << 4
TT_OVERHEAT = 1 << 5
TT_ABS = 1 << 6
TT_BATTERY = 1 << 7
TT_OIL = 1 << 8
TT_SEATBELT = 1 << 9
TT_COOLANT_LEVEL = 1 << 10

TELLTALE_NAMES = {
    TT_LEFT: "LEFT_INDICATOR", TT_RIGHT: "RIGHT_INDICATOR", TT_HAZARD: "HAZARD",
    TT_HIGH_BEAM: "HIGH_BEAM", TT_LOW_FUEL: "LOW_FUEL", TT_OVERHEAT: "ENGINE_OVERHEAT",
    TT_ABS: "ABS", TT_BATTERY: "BATTERY", TT_OIL: "OIL_PRESSURE", TT_SEATBELT: "SEATBELT",
    TT_COOLANT_LEVEL: "COOLANT_LEVEL",
}

WARN_LOW_FUEL = 1 << 0
WARN_OVERHEAT = 1 << 1
WARN_ABS = 1 << 2
WARN_BATTERY = 1 << 3
WARN_OIL = 1 << 4
WARN_SEATBELT = 1 << 5
WARN_COOLANT_LEVEL = 1 << 6

WARNING_NAMES = {
    WARN_LOW_FUEL: "LOW_FUEL", WARN_OVERHEAT: "ENGINE_OVERHEAT", WARN_ABS: "ABS",
    WARN_BATTERY: "BATTERY", WARN_OIL: "OIL_PRESSURE", WARN_SEATBELT: "SEATBELT",
    WARN_COOLANT_LEVEL: "COOLANT_LEVEL_LOW",
}


def decode_bitmap(value: int, names: dict) -> list:
    """Return the names of all bits set in *value* (ascending bit order)."""
    return [n for bit, n in sorted(names.items()) if value & bit]


# ---- payload layouts -------------------------------------------------------------------------------
TELEMETRY_STRUCT = struct.Struct("<HHHhBBBBIIHBBI")   # 28 bytes
TELLTALE_STRUCT = struct.Struct("<IIHBx")             # 12
DIAG_STRUCT = struct.Struct("<IIIIIIIIIIIHH")         # 48
ACK_STRUCT = struct.Struct("<BBHI")                   # 8
ERROR_STRUCT = struct.Struct("<BBHI")                 # 8
COMMAND_STRUCT = struct.Struct("<BBHI")               # 8
CONFIG_STRUCT = struct.Struct("<B3xI")                # 8
assert (TELEMETRY_STRUCT.size, TELLTALE_STRUCT.size, DIAG_STRUCT.size) == (28, 12, 48)
assert ACK_STRUCT.size == ERROR_STRUCT.size == COMMAND_STRUCT.size == CONFIG_STRUCT.size == 8


@dataclass
class Header:
    magic: int
    version: int
    msg_type: int
    sequence: int
    payload_len: int
    flags: int
    timestamp_ms: int
    reserved: int = 0


@dataclass
class Telemetry:
    speed_dkmh: int = 0        # 0.1 km/h
    rpm: int = 0
    fuel_pm: int = 0           # 0.1 %
    coolant_dc: int = 0        # 0.1 degC
    coolant_level: int = 0     # %
    gear: int = 0
    ignition: int = 0
    sim_running: int = 0
    telltale_bitmap: int = 0
    warning_bitmap: int = 0
    battery_mv: int = 0
    scenario: int = 0
    sim_time_ms: int = 0

    def pack(self) -> bytes:
        return TELEMETRY_STRUCT.pack(
            self.speed_dkmh, self.rpm, self.fuel_pm, self.coolant_dc, self.coolant_level,
            self.gear, self.ignition, self.sim_running, self.telltale_bitmap,
            self.warning_bitmap, self.battery_mv, self.scenario, 0, self.sim_time_ms)

    @classmethod
    def unpack(cls, p: bytes) -> "Telemetry":
        if len(p) < TELEMETRY_STRUCT.size:
            raise ValueError("telemetry payload too short")
        (spd, rpm, fuel, cool, lvl, gear, ign, sim, tt, warn, bat, scn, _r, st) = \
            TELEMETRY_STRUCT.unpack_from(p)
        return cls(spd, rpm, fuel, cool, lvl, gear, ign, sim, tt, warn, bat, scn, st)


@dataclass
class TelltaleStatus:
    telltale_bitmap: int = 0
    warning_bitmap: int = 0
    change_count: int = 0
    blink_phase: int = 0

    def pack(self) -> bytes:
        return TELLTALE_STRUCT.pack(self.telltale_bitmap, self.warning_bitmap,
                                    self.change_count, self.blink_phase)

    @classmethod
    def unpack(cls, p: bytes) -> "TelltaleStatus":
        if len(p) < TELLTALE_STRUCT.size:
            raise ValueError("telltale payload too short")
        return cls(*TELLTALE_STRUCT.unpack_from(p))


@dataclass
class DiagStatus:
    uptime_ms: int = 0
    frames_tx: int = 0
    rx_valid: int = 0
    crc_errors: int = 0
    invalid_frames: int = 0
    seq_errors: int = 0
    dma_errors: int = 0
    incomplete_txn: int = 0
    spi_errors: int = 0
    host_timeouts: int = 0
    free_heap: int = 0
    min_stack_words: int = 0
    diag_flags: int = 0

    def pack(self) -> bytes:
        return DIAG_STRUCT.pack(*(getattr(self, f) for f in self.__dataclass_fields__))

    @classmethod
    def unpack(cls, p: bytes) -> "DiagStatus":
        if len(p) < DIAG_STRUCT.size:
            raise ValueError("diagnostic payload too short")
        return cls(*DIAG_STRUCT.unpack_from(p))


@dataclass
class Ack:
    acked_msg_type: int = 0
    status: int = 0
    acked_seq: int = 0
    detail: int = 0

    def pack(self) -> bytes:
        return ACK_STRUCT.pack(self.acked_msg_type, self.status, self.acked_seq, self.detail)

    @classmethod
    def unpack(cls, p: bytes) -> "Ack":
        if len(p) < ACK_STRUCT.size:
            raise ValueError("ack payload too short")
        return cls(*ACK_STRUCT.unpack_from(p))


@dataclass
class ErrorMsg:
    error_code: int = 0
    offending_msg_type: int = 0
    offending_seq: int = 0
    detail: int = 0

    def pack(self) -> bytes:
        return ERROR_STRUCT.pack(self.error_code, self.offending_msg_type,
                                 self.offending_seq, self.detail)

    @classmethod
    def unpack(cls, p: bytes) -> "ErrorMsg":
        if len(p) < ERROR_STRUCT.size:
            raise ValueError("error payload too short")
        return cls(*ERROR_STRUCT.unpack_from(p))


@dataclass
class Command:
    cmd: int = 0
    arg0: int = 0
    arg1: int = 0
    arg2: int = 0

    def pack(self) -> bytes:
        return COMMAND_STRUCT.pack(self.cmd, self.arg0, self.arg1, self.arg2)

    @classmethod
    def unpack(cls, p: bytes) -> "Command":
        if len(p) < COMMAND_STRUCT.size:
            raise ValueError("command payload too short")
        return cls(*COMMAND_STRUCT.unpack_from(p))


@dataclass
class Config:
    key: int = 0
    value: int = 0

    def pack(self) -> bytes:
        return CONFIG_STRUCT.pack(self.key, self.value)

    @classmethod
    def unpack(cls, p: bytes) -> "Config":
        if len(p) < CONFIG_STRUCT.size:
            raise ValueError("config payload too short")
        return cls(*CONFIG_STRUCT.unpack_from(p))


PAYLOAD_CLASSES = {
    MSG_VEHICLE_TELEMETRY: Telemetry,
    MSG_TELLTALE_STATUS: TelltaleStatus,
    MSG_DIAGNOSTIC_STATUS: DiagStatus,
    MSG_HMI_COMMAND: Command,
    MSG_CONFIG_UPDATE: Config,
    MSG_ACK: Ack,
    MSG_ERROR: ErrorMsg,
}

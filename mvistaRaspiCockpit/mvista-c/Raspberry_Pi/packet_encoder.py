"""Frame serialisation (host -> STM32 and for tests)."""
from __future__ import annotations

import struct

from crc32 import crc32
from protocol import (CMD_SET_HAZARD_MODE, CMD_SET_INDICATOR_MODE, CMD_SET_SCENARIO,
                      CMD_SET_SPEED_TARGET, CMD_START_SIMULATION, CMD_STOP_SIMULATION,
                      CFG_TELEMETRY_PERIOD_MS, CRC_OFFSET, FRAME_SIZE, HEADER_SIZE,
                      HEADER_STRUCT, MAGIC, MSG_ACK, MSG_CONFIG_UPDATE, MSG_HMI_COMMAND,
                      MSG_REQUEST_FULL_STATE, PAYLOAD_MAX, VERSION, Ack, Command, Config)


def encode_frame(msg_type: int, sequence: int, payload: bytes = b"", flags: int = 0,
                 timestamp_ms: int = 0) -> bytes:
    """Build a complete 256-byte frame (header + zero padded payload + CRC32)."""
    if len(payload) > PAYLOAD_MAX:
        raise ValueError(f"payload too long ({len(payload)} > {PAYLOAD_MAX})")
    buf = bytearray(FRAME_SIZE)
    HEADER_STRUCT.pack_into(buf, 0, MAGIC, VERSION, msg_type, sequence & 0xFFFF,
                            len(payload), flags & 0xFFFF, timestamp_ms & 0xFFFFFFFF, 0)
    buf[HEADER_SIZE:HEADER_SIZE + len(payload)] = payload
    struct.pack_into("<I", buf, CRC_OFFSET, crc32(bytes(buf[:CRC_OFFSET])))
    return bytes(buf)


def encode_command(sequence: int, cmd: Command, timestamp_ms: int = 0) -> bytes:
    return encode_frame(MSG_HMI_COMMAND, sequence, cmd.pack(), timestamp_ms=timestamp_ms)


def encode_host_ack(sequence: int, last_rx_type: int, last_rx_seq: int, timestamp_ms: int = 0) -> bytes:
    """Idle/poll frame sent by the Pi when it has no command (ACK of the last STM32 frame)."""
    return encode_frame(MSG_ACK, sequence, Ack(last_rx_type, 0, last_rx_seq, 0).pack(),
                        timestamp_ms=timestamp_ms)


def encode_request_full_state(sequence: int, timestamp_ms: int = 0) -> bytes:
    return encode_frame(MSG_REQUEST_FULL_STATE, sequence, b"", timestamp_ms=timestamp_ms)


def encode_config(sequence: int, key: int, value: int, timestamp_ms: int = 0) -> bytes:
    return encode_frame(MSG_CONFIG_UPDATE, sequence, Config(key, value).pack(), timestamp_ms=timestamp_ms)


# ---- convenience builders for the HMI commands ------------------------------------------------
def cmd_start_simulation() -> Command:
    return Command(CMD_START_SIMULATION)


def cmd_stop_simulation() -> Command:
    return Command(CMD_STOP_SIMULATION)


def cmd_set_scenario(scenario: int) -> Command:
    return Command(CMD_SET_SCENARIO, arg0=scenario)


def cmd_set_speed_target(kmh: int) -> Command:
    return Command(CMD_SET_SPEED_TARGET, arg1=kmh)


def cmd_set_indicator_mode(mode: int) -> Command:
    """0 off, 1 left, 2 right, 3 auto (follow scenario)."""
    return Command(CMD_SET_INDICATOR_MODE, arg0=mode)


def cmd_set_hazard_mode(mode: int) -> Command:
    """0 off, 1 on, 2 auto (follow scenario)."""
    return Command(CMD_SET_HAZARD_MODE, arg0=mode)


def config_telemetry_period(ms: int) -> tuple:
    return CFG_TELEMETRY_PERIOD_MS, ms

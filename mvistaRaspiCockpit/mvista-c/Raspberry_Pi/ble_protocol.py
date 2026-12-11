"""MVISTA BLE application protocol (pure Python - no D-Bus / BlueZ / Qt dependency).

This module is the single definition, on the Raspberry Pi side, of everything that crosses the BLE link:

    GATT service   12345678-1234-5678-1234-56789abcdef0
    Navigation     12345678-1234-5678-1234-56789abcdef1   Android -> Pi   Write / Write Without Response
    Vehicle data   12345678-1234-5678-1234-56789abcdef2   Pi -> Android   Read / Notify

The Android client (app/src/main/java/com/mvista/bluetooth/MvistaProtocol.kt) implements the same schema and the same
manoeuvre -> icon table. Keep both in sync (docs: INTEGRATION_GUIDE.md section "BLE protocol").

Payloads are UTF-8 JSON objects with no insignificant whitespace.

Navigation (Android -> Pi), schema v1.  Required: type, instruction, distance_to_maneuver_m.   Everything else optional.
    {"type":"navigation", "status":"active"|"arrived"|"idle", "instruction":"Turn left",
     "maneuver_type":"turn", "modifier":"left", "icon":"left", "road_name":"Park Street",
     "distance_to_maneuver_m":250, "remaining_distance_m":4800, "eta_minutes":12,
     "step_index":2, "total_steps":8, "destination":"Park Street"}
    status "idle" (or {"type":"navigation","status":"idle"}) = navigation ended / cancelled -> dashboard standby.

Vehicle data (Pi -> Android):
    {"type":"vehicle_data","speed_kmh":65.0,"fuel_percent":72.0,"battery_voltage":13.8,"stm32_connected":true,"stale":false}
    When STM32 telemetry is not live the values are OMITTED and the payload says so - old values are never replayed as live:
    {"type":"vehicle_data","stm32_connected":false,"stale":true}
"""
from __future__ import annotations

import json
import math
import threading
import time
from typing import Callable, Optional, Tuple

SERVICE_UUID = "12345678-1234-5678-1234-56789abcdef0"
NAVIGATION_CHAR_UUID = "12345678-1234-5678-1234-56789abcdef1"
VEHICLE_CHAR_UUID = "12345678-1234-5678-1234-56789abcdef2"
DEVICE_NAME = "MVistaPi"

SCHEMA_VERSION = 1

ICONS = ("left", "right", "straight", "slight-left", "slight-right", "uturn", "none")
STATUSES = ("active", "arrived", "idle")

MAX_NAV_BYTES = 512          # a GATT attribute value can never exceed 512 bytes
MAX_TEXT_CHARS = 60          # instruction / road / destination (display strings)
MAX_DISTANCE_M = 40_000_000  # > circumference of the earth: anything larger is garbage
MAX_ETA_MIN = 60 * 24 * 30


# ---------------------------------------------------------------------------------------------------------------
# manoeuvre -> icon vocabulary (mirrors MvistaProtocol.kt `iconFor`)
# ---------------------------------------------------------------------------------------------------------------
_MODIFIER_ICON = {
    "left": "left", "sharp left": "left",
    "slight left": "slight-left",
    "right": "right", "sharp right": "right",
    "slight right": "slight-right",
    "straight": "straight",
    "uturn": "uturn",
}


def icon_for(maneuver_type: str = "", modifier: str = "") -> str:
    """Map an OSRM manoeuvre type/modifier to the dashboard icon vocabulary."""
    t = (maneuver_type or "").strip().lower()
    m = (modifier or "").strip().lower()
    if t == "arrive":
        return "none"
    if t == "depart":
        return "straight"
    return _MODIFIER_ICON.get(m, "straight")


# ---------------------------------------------------------------------------------------------------------------
# navigation message validation
# ---------------------------------------------------------------------------------------------------------------
class ProtocolError(ValueError):
    """Raised for a payload that must be rejected."""


def _clean_text(value, field: str, limit: int = MAX_TEXT_CHARS, required: bool = False) -> str:
    if value is None:
        if required:
            raise ProtocolError(f"missing field '{field}'")
        return ""
    if not isinstance(value, str):
        raise ProtocolError(f"field '{field}' must be a string")
    # control characters would end up in QML text / logs
    text = "".join(ch for ch in value if ch >= " " and ch != "\x7f").strip()
    if required and not text:
        raise ProtocolError(f"field '{field}' is empty")
    return text[:limit]


def _clean_int(value, field: str, lo: int, hi: int, required: bool = False, default: int = 0) -> int:
    if value is None:
        if required:
            raise ProtocolError(f"missing field '{field}'")
        return default
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise ProtocolError(f"field '{field}' must be a number")
    if isinstance(value, float) and not math.isfinite(value):
        raise ProtocolError(f"field '{field}' is not finite")
    n = int(round(value))
    if n < lo or n > hi:
        raise ProtocolError(f"field '{field}' out of range ({lo}..{hi})")
    return n


def parse_navigation(raw: bytes) -> dict:
    """Validate one Navigation characteristic write and return the normalised navigation dict used on the IPC stream.

    Raises ProtocolError for anything that is not a well-formed navigation message. Never trusts the sender:
    sizes, types, ranges and the icon vocabulary are all checked / clamped here, before anything reaches Qt."""
    if len(raw) == 0:
        raise ProtocolError("empty write")
    if len(raw) > MAX_NAV_BYTES:
        raise ProtocolError(f"payload too long ({len(raw)} bytes)")
    try:
        obj = json.loads(bytes(raw).decode("utf-8"))
    except (UnicodeDecodeError, ValueError) as exc:
        raise ProtocolError(f"invalid JSON: {exc}") from None
    if not isinstance(obj, dict):
        raise ProtocolError("payload must be a JSON object")
    if obj.get("type") != "navigation":
        raise ProtocolError(f"unexpected message type {obj.get('type')!r}")

    status = obj.get("status", "active")
    if status not in STATUSES:
        raise ProtocolError(f"invalid status {status!r}")

    if status == "idle":
        return {"type": "navigation", "status": "idle", "active": False, "instruction": "", "icon": "none",
                "maneuver_type": "", "modifier": "", "road_name": "", "distance_to_maneuver_m": 0,
                "remaining_distance_m": 0, "eta_minutes": 0, "step_index": 0, "total_steps": 0, "destination": ""}

    maneuver_type = _clean_text(obj.get("maneuver_type"), "maneuver_type", 24)
    modifier = _clean_text(obj.get("modifier"), "modifier", 24)
    icon = obj.get("icon")
    if icon is None:
        icon = icon_for(maneuver_type, modifier)
    elif icon not in ICONS:
        raise ProtocolError(f"invalid icon {icon!r}")
    if status == "arrived" and "icon" not in obj:
        icon = "none"

    instruction = _clean_text(obj.get("instruction"), "instruction", required=True)
    return {
        "type": "navigation",
        "status": status,
        "active": True,
        "instruction": instruction,
        "icon": icon,
        "maneuver_type": maneuver_type,
        "modifier": modifier,
        "road_name": _clean_text(obj.get("road_name"), "road_name"),
        "distance_to_maneuver_m": _clean_int(obj.get("distance_to_maneuver_m"), "distance_to_maneuver_m",
                                             0, MAX_DISTANCE_M, required=True),
        "remaining_distance_m": _clean_int(obj.get("remaining_distance_m"), "remaining_distance_m", 0, MAX_DISTANCE_M),
        "eta_minutes": _clean_int(obj.get("eta_minutes"), "eta_minutes", 0, MAX_ETA_MIN),
        "step_index": _clean_int(obj.get("step_index"), "step_index", 0, 100_000),
        "total_steps": _clean_int(obj.get("total_steps"), "total_steps", 0, 100_000),
        "destination": _clean_text(obj.get("destination"), "destination"),
    }


# ---------------------------------------------------------------------------------------------------------------
# vehicle data
# ---------------------------------------------------------------------------------------------------------------
def build_vehicle_payload(telemetry_msg: Optional[dict], stm32_connected: bool) -> dict:
    """Vehicle-characteristic payload from the backend's `telemetry` IPC dict (which comes from decoded STM32 frames).

    Live  -> speed_kmh / fuel_percent / battery_voltage present, stale=false.
    Not live (no frame yet, or the link timed out) -> values omitted, stale=true: stale data is never presented as live."""
    if telemetry_msg is None or not stm32_connected:
        return {"type": "vehicle_data", "stm32_connected": False, "stale": True}
    return {
        "type": "vehicle_data",
        "speed_kmh": round(float(telemetry_msg["speed_kph"]), 1),
        "fuel_percent": round(float(telemetry_msg["fuel_percent"]), 1),
        "battery_voltage": round(float(telemetry_msg["battery_voltage"]), 1),
        "stm32_connected": True,
        "stale": False,
    }


def encode_vehicle_payload(payload: dict) -> bytes:
    return json.dumps(payload, separators=(",", ":"), allow_nan=False).encode("utf-8")


class VehicleNotifier:
    """Coalesces the 50 Hz telemetry stream into a sensible BLE notification rate.

    * only the newest payload is kept (older ones are superseded, never queued up),
    * a notification is due when the payload changed AND `min_interval_s` has passed since the last one,
    * an unchanged payload is repeated every `keepalive_s` so the phone can detect a dead link / stale data.
    Thread-safe: offer() is called by the backend publisher thread, poll() by the BLE main-loop thread."""

    def __init__(self, min_interval_s: float = 0.5, keepalive_s: float = 2.0,
                 clock: Callable[[], float] = time.monotonic) -> None:
        self.min_interval_s = min_interval_s
        self.keepalive_s = keepalive_s
        self._clock = clock
        self._lock = threading.Lock()
        self._latest: Optional[bytes] = None
        self._last_sent: Optional[bytes] = None
        self._last_sent_time = -1e9
        self.sent = 0

    def offer(self, payload: dict) -> None:
        data = encode_vehicle_payload(payload)
        with self._lock:
            self._latest = data

    def latest(self) -> Optional[bytes]:
        with self._lock:
            return self._latest

    def poll(self) -> Optional[bytes]:
        """Return the bytes to notify now, or None."""
        now = self._clock()
        with self._lock:
            if self._latest is None:
                return None
            elapsed = now - self._last_sent_time
            changed = self._latest != self._last_sent
            if (changed and elapsed >= self.min_interval_s) or elapsed >= self.keepalive_s:
                self._last_sent = self._latest
                self._last_sent_time = now
                self.sent += 1
                return self._latest
            return None

    def reset(self) -> None:
        """Force the next poll() to send (a new subscriber must receive the current state immediately)."""
        with self._lock:
            self._last_sent = None
            self._last_sent_time = -1e9


def worst_case_vehicle_payload_len() -> int:
    """Longest vehicle payload we can produce (used to check the negotiated ATT MTU)."""
    return len(encode_vehicle_payload({"type": "vehicle_data", "speed_kmh": 300.0, "fuel_percent": 100.0,
                                       "battery_voltage": 20.0, "stm32_connected": True, "stale": False}))


def navigation_summary(nav: dict) -> str:
    return (f"{nav.get('status')} {nav.get('icon')} '{nav.get('instruction')}' on '{nav.get('road_name')}' "
            f"in {nav.get('distance_to_maneuver_m')} m, remaining {nav.get('remaining_distance_m')} m, "
            f"eta {nav.get('eta_minutes')} min")


__all__: Tuple[str, ...] = (
    "SERVICE_UUID", "NAVIGATION_CHAR_UUID", "VEHICLE_CHAR_UUID", "DEVICE_NAME", "ICONS", "ProtocolError",
    "icon_for", "parse_navigation", "build_vehicle_payload", "encode_vehicle_payload", "VehicleNotifier",
    "worst_case_vehicle_payload_len", "navigation_summary")

"""Host-side model of the vehicle, updated ONLY from decoded STM32 frames."""
from __future__ import annotations

import copy
import threading
import time
from typing import Optional

from protocol import (TELLTALE_NAMES, TT_ABS, TT_HAZARD, TT_HIGH_BEAM, TT_LEFT, TT_LOW_FUEL,
                      TT_OVERHEAT, TT_OIL, TT_COOLANT_LEVEL, TT_RIGHT, WARN_COOLANT_LEVEL,
                      WARN_OIL, WARN_OVERHEAT, SCENARIO_NAMES, DiagStatus, Telemetry,
                      TelltaleStatus, decode_bitmap, gear_name)


class VehicleState:
    """Thread-safe container. Nothing here is generated locally."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self.telemetry: Optional[Telemetry] = None
        self.telltale: Optional[TelltaleStatus] = None
        self.diag: Optional[DiagStatus] = None
        self.telemetry_time = 0.0
        self.diag_time = 0.0
        self.last_flags = 0
        # --- additive in the MVISTA-C integration: update counters + change listeners ---
        self.telemetry_count = 0
        self.telltale_count = 0
        self.diag_count = 0
        self._listeners = []

    def add_listener(self, callback) -> None:
        """Register callback(kind) invoked (outside the lock) after every update.
        kind is 'telemetry', 'telltale' or 'diag'. Must be fast and non-blocking."""
        self._listeners.append(callback)

    def _notify(self, kind: str) -> None:
        for cb in list(self._listeners):
            try:
                cb(kind)
            except Exception:  # a faulty listener must never break the SPI worker
                pass

    def update_telemetry(self, t: Telemetry, flags: int = 0) -> None:
        with self._lock:
            self.telemetry = t
            self.telemetry_time = time.monotonic()
            self.last_flags = flags
            self.telemetry_count += 1
        self._notify("telemetry")

    def update_telltale(self, t: TelltaleStatus) -> None:
        with self._lock:
            self.telltale = t
            self.telltale_count += 1
        self._notify("telltale")

    def update_diag(self, d: DiagStatus) -> None:
        with self._lock:
            self.diag = d
            self.diag_time = time.monotonic()
            self.diag_count += 1
        self._notify("diag")

    def snapshot(self) -> "VehicleSnapshot":
        with self._lock:
            return VehicleSnapshot(copy.copy(self.telemetry), copy.copy(self.telltale),
                                   copy.copy(self.diag))


class VehicleSnapshot:
    """Immutable-ish view with presentation helpers."""

    def __init__(self, tel: Optional[Telemetry], tt: Optional[TelltaleStatus],
                 diag: Optional[DiagStatus]) -> None:
        self.tel, self.tt, self.diag = tel, tt, diag

    @property
    def has_telemetry(self) -> bool:
        return self.tel is not None

    @property
    def telltale_bitmap(self) -> int:
        # telemetry frames (50 Hz) are the primary source, TELLTALE_STATUS is event driven
        return self.tel.telltale_bitmap if self.tel else (self.tt.telltale_bitmap if self.tt else 0)

    @property
    def warning_bitmap(self) -> int:
        return self.tel.warning_bitmap if self.tel else (self.tt.warning_bitmap if self.tt else 0)

    def telltale_on(self, bit: int) -> bool:
        return bool(self.telltale_bitmap & bit)

    @property
    def engine_warning(self) -> bool:
        """Dashboard 'ENGINE WARNING' = overheat, oil pressure or low coolant level."""
        return bool(self.warning_bitmap & (WARN_OVERHEAT | WARN_OIL | WARN_COOLANT_LEVEL))

    @property
    def active_telltales(self) -> list:
        return decode_bitmap(self.telltale_bitmap, TELLTALE_NAMES)

    @property
    def gear_text(self) -> str:
        return gear_name(self.tel.gear) if self.tel else "-"

    @property
    def scenario_text(self) -> str:
        return SCENARIO_NAMES.get(self.tel.scenario, "?") if self.tel else "-"

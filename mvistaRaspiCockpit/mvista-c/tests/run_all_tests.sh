#!/usr/bin/env bash
# Runs the Python, BLE and Qt test suites (no STM32 / Pi / phone hardware required).
# Needs python3, cmake, ninja, Qt 6 dev packages. BLE tests additionally need an interpreter with dbus-python + PyGObject
# and `dbus-daemon` (auto-detected; they are skipped otherwise). The BLE tests talk to tests/python/fake_bluez.py -
# a SIMULATED BlueZ + phone, NOT a real Bluetooth radio.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD_DIR:-$ROOT/build}"
OUT="$ROOT/tests/Test_Results"; mkdir -p "$OUT"
LOG="$OUT/test_results.txt"
DBUS_PY=""
for c in python3 /usr/bin/python3 /usr/bin/python3.12 /usr/bin/python3.11; do
  if command -v "$c" >/dev/null && "$c" -c "import dbus, gi; from gi.repository import GLib" 2>/dev/null; then DBUS_PY="$c"; break; fi
done
{ echo "MVISTA-C integration - test run $(date -u +%FT%TZ)"; echo "Host: $(uname -srm)  Python: $(python3 --version 2>&1)  Qt: $(qmake6 --version 2>/dev/null | tail -1)"
  echo "BLE interpreter (dbus-python+PyGObject): ${DBUS_PY:-NONE - BLE python tests skipped}"
  echo "NOTE: no STM32 / UART / Bluetooth hardware used. STM32 = TEST-ONLY mock (tests/python/mock_stm32_link.py); BlueZ + phone = TEST-ONLY fake (tests/python/fake_bluez.py)."; echo; } > "$LOG"
echo "== Python tests (protocol, UART, backend) ==" | tee -a "$LOG"
(cd "$ROOT/tests/python" && python3 -W ignore -m unittest -v test_protocol test_uart_link test_backend_service 2>&1) | tee -a "$LOG"; RC1=${PIPESTATUS[0]}
echo | tee -a "$LOG"; echo "== BLE python tests (simulated BlueZ) ==" | tee -a "$LOG"
RC3=0
if [ -n "$DBUS_PY" ]; then
  (cd "$ROOT/tests/python" && timeout 600 "$DBUS_PY" -W ignore -m unittest -v test_ble_protocol test_ble_server test_ble_backend 2>&1) | tee -a "$LOG"; RC3=${PIPESTATUS[0]}
else
  (cd "$ROOT/tests/python" && python3 -W ignore -m unittest -v test_ble_protocol 2>&1) | tee -a "$LOG"; RC3=${PIPESTATUS[0]}
fi
echo | tee -a "$LOG"; echo "== Qt tests (ctest) ==" | tee -a "$LOG"
cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null && cmake --build "$BUILD" -j"$(nproc)" >/dev/null || { echo "BUILD FAILED" | tee -a "$LOG"; exit 1; }
(cd "$BUILD" && QT_QPA_PLATFORM=offscreen ctest --output-on-failure 2>&1) | tee -a "$LOG"; RC2=${PIPESTATUS[0]}
for t in tst_model_mapping tst_json_parser tst_source_exclusivity tst_backend_process tst_ble_navigation; do
  echo "-- $t" >> "$LOG"; (cd "$BUILD/tests/cpp" && QT_QPA_PLATFORM=offscreen ./$t 2>&1 | grep -E "^(PASS|FAIL|Totals)") >> "$LOG"; done
RC4=0
if [ -n "$DBUS_PY" ] && [ "${RUN_E2E:-1}" = 1 ]; then
  echo | tee -a "$LOG"; echo "== End-to-end: real Qt app + backend + BLE server + fake BlueZ (screenshots in $OUT/e2e) ==" | tee -a "$LOG"
  QT_QPA_PLATFORM=offscreen timeout 300 "$DBUS_PY" "$ROOT/tests/integration/e2e_ble_pipeline.py" "$BUILD" "$OUT/e2e" "$DBUS_PY" 2>&1 | tee -a "$LOG"; RC4=${PIPESTATUS[0]}
fi
if [ $RC1 -eq 0 ] && [ $RC2 -eq 0 ] && [ $RC3 -eq 0 ] && [ $RC4 -eq 0 ]; then echo "OVERALL: PASS" | tee -a "$LOG"; else echo "OVERALL: FAIL" | tee -a "$LOG"; exit 1; fi

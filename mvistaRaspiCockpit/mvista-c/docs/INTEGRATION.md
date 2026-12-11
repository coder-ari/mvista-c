# STM32 -> Raspberry Pi -> Qt HMI integration

```
STM32F446RE --USART1 <-> UART0 (3.3 V TTL, full duplex)--> UartDriver (RX/TX threads) -> StreamDecoder -> ProtocolHandler -> VehicleState + CommunicationMonitor
   -> backend_service.py --newline-delimited JSON (stdout)--> QProcess -> SpiBackend (C++, historical class name; transport-neutral) -> MotorcycleDataModel -> QML
   <- commands: SpiBackend::sendCommand -> JSON line (stdin) -> CommandInterface (main.py) -> HMI_COMMAND frame -> STM32 ACK
```
No protocol rewrite: `backend_service.py` imports `SerialLink`, `UartLinkWorker` (`uart_driver.py`), `ProtocolHandler`, `VehicleState`,
`CommunicationMonitor`, `CommandInterface` and the packet encoder/decoder. The serial port is owned by ONE `UartDriver` (opened exclusive).
The terminal dashboard (`main.py`) still works as a stand-alone diagnostic tool (only one of the two may own the serial port at a time).
See `docs/UART_MIGRATION.md` and `docs/UART_SETUP.md`.

## IPC messages (one JSON object per line; stdout = JSON only, logs on stderr)
Python -> Qt: `hello`, `telemetry`, `status`, `diagnostics`, `command_status`, `error`, `pong`, `shutdown`.
Qt -> Python: `{"type":"command","id":N,"command":"scenario warnings"}`, `{"type":"ping","id":N}`, `{"type":"shutdown"}`.
`telemetry` is published once per newly decoded telemetry frame (event driven, ~50 Hz, no duplicates); `status` on change and at 1 Hz;
`diagnostics` once per STM32 DIAGNOSTIC_STATUS frame. Fields of `telemetry`: speed_kph, rpm, fuel_percent, coolant_temp_c, coolant_level_percent,
battery_voltage, gear_protocol_code, gear_label, ignition, simulation_running, scenario, scenario_name, sim_time_ms, left_indicator,
right_indicator, hazard, high_beam, low_fuel_warning, overheat_warning, abs_warning, battery_warning, oil_warning, seatbelt_warning,
coolant_level_warning, engine_warning, telltale_bitmap, warning_bitmap, sequence (sequence of the most recent valid frame of any type),
communication_rate_hz, crc_errors, invalid_frames, sequence_errors, connected.
`command_status.state`: `sent`, `ack`, `nack`, `timeout`, `rejected`. `error.code`: link_open_failed, link_io_error, invalid_json, unknown_message, worker_died, startup_failed.
Telltale bitmap from the telemetry frame is the primary source; the event-driven TELLTALE_STATUS frame is used only while no telemetry has arrived.

## Field mapping (frame -> MotorcycleDataModel)
| Frame / JSON | Model | Notes |
|---|---|---|
| speed_dkmh / 10 | setSpeed | |
| rpm | setRpm | |
| fuel_pm / 10 | setFuel | |
| coolant_dc / 10 | setTemp (engineTempC) | |
| battery_mv / 1000 | setBattery | |
| gear (0 P, 1 R, 2 N, 3..8 = 1..6) | setProtocolGear -> P / R / N / 1..6 | HMI numbering (0 = N) untouched; `gearLabel` P/R/N/1..6, `neutral` true only for N, "-" when unknown/disconnected |
| LEFT / RIGHT telltale bits | leftIndicator / rightIndicator | LIT state incl. blink phase; hazard = both bits |
| (n/a) | demoBlinkPhase held `true` | QML `leftIndicator && demoBlinkPhase` therefore equals the received lit state: no second blink cycle |
| HIGH_BEAM | highBeam | |
| warning ABS / OIL | absWarning / oilPressureWarning | |
| warning OVERHEAT / OIL / COOLANT_LEVEL | engineFault | engine warning |
| warning LOW_FUEL | lowFuelWarning (explicit override) | STM32 hysteresis (15 % set / 18 % clear) replaces the local `<= 15 %` rule while in hardware mode |
| warning BATTERY, SEATBELT, OVERHEAT, COOLANT_LEVEL, HAZARD | new properties batteryWarning, seatbeltWarning, overheatWarning, coolantLevelWarning, hazardActive | not displayed by the frozen QML |
| sim_running | simulationRunning | |
| ignition, scenario, coolant level, rate, crc/invalid/sequence errors, sequence | ignitionState, scenarioId, coolantLevelPercent, communicationRateHz, crcErrors, invalidFrames, sequenceErrors, lastSequence | |
| (not provided) | sideStandDown, brakeActive, range, trip, odometer, road name, ETA, remaining km, ambient temp, traction control | untouched placeholders; **range shows the model default (210 km) in hardware mode** |

Riding mode (SPORT/ROAD/RAIN) is a local HMI theme (`MotorcycleDataModel::setMode`); STM32 scenarios (IDLE/CITY/HIGHWAY/WARNINGS/MANUAL) are unrelated and are not mapped to it.

## Source exclusivity
`--source hardware` (default): `activateTelemetrySource()` locks the simulator (`MotorcycleSimulator::setLocked(true)`: timer stopped, all
Q_INVOKABLEs except `setRideMode` are no-ops) and starts `SpiBackend`. `--source demo`: the backend object is never created; the simulator runs exactly as before.
There is no automatic fallback to the simulator when the backend or STM32 fails; the model shows "no data" (speed/RPM 0, gear "-", telltales off,
`backendConnected = false`, `backendStatus = reason`). `--demo-reference` is a demo-only design aid and is ignored in hardware mode.

## Failure handling
| Situation | Behaviour |
|---|---|
| Python missing / script missing | logged, `backendStatus` set, bounded restarts (3, back-off 1/2/4 s) for a missing interpreter; missing script = Failed immediately |
| Serial device unavailable | backend stays alive, reports `link_open_failed`, retries with back-off 1..10 s (no process restart loop); model: "Serial link unavailable: ..." |
| STM32 not responding / unplugged | status `connected:false` within ~0.5 s -> model cleared; the stream keeps being decoded and recovers by itself; a serial disconnect is detected and the port re-opened with back-off; NO process restart; recovery is automatic |
| STM32 reset | detected by BOOT flag / uptime regression, counted in `stm32_resets`, sequence resynchronised, commands re-queued |
| CRC / invalid frames / sequence gaps | handled and counted by the existing stack, shown in the model counters |
| Invalid JSON / invalid fields from the backend | line ignored, counted (`invalidMessageCount`), log rate-limited, parser continues |
| Backend crash / exit | detected, model cleared, restart with back-off, max 3 consecutive unstable runs (counter reset after 10 s of stable operation); exit code 2 (configuration error) is not retried |
| Backend hang (no output for 4 s; status is sent every 1 s) | killed by watchdog, then restarted as above |
| HMI exit | `{"type":"shutdown"}` + stdin close, wait 2.5 s, terminate, kill; stdin EOF also shuts the backend down |

## Modified and new files
Modified (relative to the supplied MVISTA-C project): `CMakeLists.txt`, `README.md`, `src/main.cpp`, `src/models/MotorcycleDataModel.{h,cpp}`,
`src/simulation/MotorcycleSimulator.{h,cpp}` (lock flag only), and in the SPI stack `Raspberry_Pi/vehicle_state.py` (additive: update counters + listeners).
Unmodified: all of `qml/`, `config/`, and `Raspberry_Pi/{protocol.py, packet_decoder.py, packet_encoder.py, communication_monitor.py, crc32.py}`.
New: `Raspberry_Pi/backend_service.py`; `src/backend/{SpiBackend,TelemetrySource,ConsoleCommandReader}.{h,cpp}`;
`tests/cpp/{CMakeLists.txt,TestSupport.h,tst_model_mapping.cpp,tst_json_parser.cpp,tst_source_exclusivity.cpp,tst_backend_process.cpp}`;
`tests/python/{mock_stm32_link.py,test_backend_service.py,garbage_backend.py,hung_backend.py,crash_backend.py,test_protocol.py,test_uart_link.py,canonical_cases.py,golden_frames.txt}`;
`tests/run_all_tests.sh`, `tests/Test_Results/{test_results.txt,hardware_E.md}`; `docs/INTEGRATION.md`; `firmware/` (binaries + protocol docs, firmware unchanged).

## UART link: full duplex, STM32-initiated telemetry
`uart_driver.py`: `SerialLink` (pyserial, 8N1, no flow control, exclusive) -> `UartDriver` (RX thread -> `ProtocolHandler.on_bytes`; TX thread
drains a 64-frame thread-safe queue; read/write errors -> disconnect, queue flushed, re-open with back-off 0.25..2 s, `reconnects` counted).
`packet_decoder.StreamDecoder` extracts the unchanged 256-byte frames from the byte stream (resync, CRC32). `protocol_handler.py` dispatches
frames, tracks command ACKs (0.5 s timeout, 3 attempts, retry on STM32 ERROR), and sends the host-ACK heartbeat every 200 ms when idle.
Nothing polls the STM32; telemetry (50 Hz) arrives on its own. `STATUS`/`communication_rate_hz` count valid received frames.

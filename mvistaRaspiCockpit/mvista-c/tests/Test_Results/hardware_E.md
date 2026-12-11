# Test E - full integration on Raspberry Pi 5 + STM32F446RE

**Status: PENDING - not executed (no hardware available when the UART migration was produced).**

| # | Step | Result |
|---|---|---|
| E1 | Launch `./build/motorcycle_cockpit --source hardware` | PENDING |
| E2 | Python backend starts automatically (`backend ready` in log) | PENDING |
| E3 | UART frames arrive (communication rate ~50 Hz in model/log) | PENDING |
| E4 | JSON telemetry parsed, MotorcycleDataModel updates | PENDING |
| E5 | QML shows live STM32 speed/RPM/gear/fuel/coolant/battery | PENDING |
| E6 | `scenario warnings` typed in the terminal -> ACK OK | PENDING |
| E7 | Warning telltales appear on the HMI | PENDING |
| E8 | STM32 communication stopped -> disconnection handled (zeros, gear "-") | PENDING |
| E9 | STM32 restarted -> automatic recovery | PENDING |
| E10 | HMI closed -> backend process gone | PENDING |

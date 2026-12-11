# Onboard ADC integration (battery voltage + fuel level)

Status: **implemented, builds with 0 warnings, host-tested; NOT validated on hardware** (no board available). Section 6 lists what was and was not run.

## 1. Pin check (before implementation)
`.ioc` / code before this change used only PA9, PA10 (USART1) and PB7 (heartbeat); DMA2 S2/S7 (USART1). **PA0 and PA1 were free, no conflict.**
ADC1 runs **without DMA and without interrupts**, so DMA2 S2/S7 and the USART1 DMA configuration are untouched.
(PA0 is not the Nucleo user button - that is PC13.)

## 2. Wiring
| Signal | STM32 pin | ADC | Nucleo header |
|---|---|---|---|
| Battery pot wiper | PA0 | ADC1_IN0 | Arduino A0 (CN8) |
| Fuel pot wiper | PA1 | ADC1_IN1 | Arduino A1 (CN8) |

Each 10 kOhm pot: one outer leg **3V3**, other outer leg **GND**, wiper -> ADC pin. Use the board 3V3 pin and the same GND as the STM32.
**Never connect 5 V or a real 12 V battery to an ADC pin.** Optional: 100 nF from each wiper to GND (extra noise reduction).
Source impedance of a 10 k pot is at most 2.5 kOhm (wiper at mid-travel); the 480-cycle sampling time (23 us at 21 MHz ADCCLK) is chosen for that. *(verify on hardware)*

## 3. ADC configuration (`MX_ADC1_Init`, `HAL_ADC_MspInit`)
ADC1, ADCCLK = PCLK2/4 = 21 MHz, 12 bit, right aligned, single ended, scan off, single conversion, software trigger, EOC per conversion, no DMA, no IRQ. PA0/PA1 analog, no pull. Channel and 480-cycle sampling time are selected per channel in `vehicle_adc.c`.
HAL ADC driver files (`stm32f4xx_hal_adc*.c/.h`, `stm32f4xx_ll_adc.h`, HAL v1.8.3 = Cube FW_F4 V1.28.3) were added and `HAL_ADC_MODULE_ENABLED` enabled.

## 4. Conversion, calibration, filtering (all in `App/Inc/app_config.h`)
| Item | Value |
|---|---|
| Vadc | raw / 4095 * 3.3 V (3V3 reference, no calibration offset applied) |
| `ADC_BATTERY_FULLSCALE_MV` | 16000: `battery_mv = raw * 16000 / 4095` (uint32, max 65.5e6, no overflow, clamped) |
| `ADC_FUEL_FULLSCALE_PM` | 1000: `fuel_pm = raw * 1000 / 4095`, clamped 0..1000 |
| Oversampling | `ADC_OVERSAMPLE` = 4 conversions per channel per cycle |
| Moving average | `ADC_MA_LEN` = 4 cycles (raw domain, no start-up lag); full step settles in 4 x 20 ms = 80 ms |
| Period | `ADC_TASK_PERIOD_MS` = 20 |
To fit a real divider later, change only `ADC_BATTERY_FULLSCALE_MV` (e.g. a 12 V divider that gives 3.3 V at 16 V).
Resolution is 1 LSB = 3.9 mV battery / 0.24 % fuel. Warning thresholds in raw counts: fuel set <15.0 % (raw <= 614), clear >18.0 % (raw >= 742); battery set <11.8 V (raw <= 3019), clear >12.2 V (raw >= 3123).

## 5. Firmware structure
* `vehicle_adc_task` (`App/Src/vehicle_adc.c`): priority **4** (below UART comm 6, sim 6, state 5, telltale 5; above diag 3), stack 256 words (HAL ADC path is ~50 bytes of locals). No critical sections, polling conversions of ~25 us each with a 2 ms timeout, so it cannot block or delay the UART task/ISRs.
* `cdc_adc.c`: hardware-independent conversion/filter/fault logic (host-testable).
* `vs_set_adc_measurements(battery_mv, fuel_pm)` (mutex protected) is the **only** writer of those two fields. `vehicle_state_task` no longer copies them from the simulation and `vs_init` no longer seeds them from it; the simulation still computes them internally but they are unused. Speed, RPM, coolant temp/level, gear, ignition, indicators, faults, scenario and sim time are unchanged.
* `vehicle_adc_init()` runs in `main()` before the scheduler (after `vs_init`, `MX_ADC1_Init`), and takes the first sample, so the state never holds a made-up value and no spurious boot warning occurs.
* Telltale thresholds / hysteresis / bitmaps, protocol, comm task, UART transport, parser, CRC, payload layout: **byte-identical to before** (verified with `cmp`).

### Error handling (documented fallback)
| Event | Behaviour |
|---|---|
| `HAL_ADC_Init` fails at boot | **Not fatal** (`Error_Handler` would also kill UART). Fail-safe values are published at once, init is retried every 1 s. |
| Conversion error / timeout / value > 4095 | The cycle is discarded. Isolated failures: last good value is held. |
| `ADC_FAIL_LIMIT` (3) consecutive failed cycles (60 ms) | **Fail-safe 0 mV / 0 %** is published -> LOW_FUEL and BATTERY warnings light on the HMI. Simulated values are never substituted. |
| While faulted | Peripheral de-init/re-init every 1 s. The first good cycle clears the fault and resets the filters. |
No HAL call can wait forever; the telemetry format is unchanged in every case. Status counters: `vehicle_adc_get_status()` (debugger/watch window).
Note: a disconnected (floating) pin is not detectable in software; it reads an undefined value. Wire both pots before testing.

## 6. Test results
Run: `sh Tools/build_cli.sh` (Debug and Release: **0 warnings**, Debug flash 48.2 kB / RAM 39.6 kB), `sh Tests/host_uart/run.sh`, `sh Tests/host_adc/run.sh`.
| # | Test | Result |
|---|---|---|
| Build | arm-none-eabi-gcc 13.2.1 Debug + Release | **PASS**, 0 warnings |
| 7 | Existing UART host tests (10 scenarios x 3 seeds) | **PASS** (unchanged) |
| 7 | Protocol/transport/sim sources identical to baseline | **PASS** (`cmp`) |
| - | Conversion maths exhaustively for raw 0..4095, clamping, filter, fault tracking (`test_adc_conv`) | **PASS** |
| 1, 2 | Min / max -> 0 / 0 % + both warnings; 16000 mV / 100 % + none (`test_state_coexist`, real `vehicle_state.c`) | **PASS** (host model) |
| 3, 4 | Fuel <15 % on / >18 % off; battery <11.8 V on / >12.2 V off, hysteresis band holds | **PASS** (host model) |
| 6 | CITY / HIGHWAY / WARNINGS switched live: ADC values never overwritten (0 mismatches over 800 samples), speed/RPM still run | **PASS** (host model) |
| 1-4 | Real potentiometers, HMI telltales lit | **NOT RUN - needs hardware** |
| 5 | Dynamic response, no framing/CRC/sequence errors, no resets on the real link | **NOT RUN - needs hardware** (suggested: sweep both pots for 10 min with the Pi stats view open; check `crc_errors`, `seq_errors`, `dma_errors`, `rx_overflow` stay 0 and `vehicle_adc_get_status().cycles_failed` stays 0) |
| 3,4,6,7 | Raspberry Pi HMI / backend tests | **NOT RUN** - Pi code was not part of the supplied archive and is deliberately untouched |
The host tests use a FreeRTOS stub and real-time threads; they prove logic, not timing on the MCU. ADC accuracy (reference tolerance, ~+-2..3 LSB noise) is not characterised.

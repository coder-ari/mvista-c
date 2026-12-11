# MVISTA-C: SPI -> UART migration (Raspberry Pi 5  <->  STM32F446RE)

Status: **implemented and software-tested; NOT validated on hardware** (no hardware was available). Section 9 lists what
is verified and what is not. Everything marked *(verify)* is an assumption that must be checked on the real boards.

## 1. Wiring (3.3 V TTL, cross TX/RX, common ground)

```
 Raspberry Pi 5 (40-pin header)                 NUCLEO-F446RE
 ------------------------------                 ---------------------------
 pin 8  GPIO14  TXD0  ----------------------->  PA10 USART1_RX  (Arduino D2, CN10 pin 33 *verify*)
 pin 10 GPIO15  RXD0  <-----------------------  PA9  USART1_TX  (Arduino D8, CN10 pin 21 *verify*)
 pin 6  (or 9, 14 ...) GND  ------------------  GND  (any GND pin)
 No 5 V, no RS-232 levels, no flow-control lines.   Keep wires short (< 30 cm) at 921600 baud.
```
**ST-LINK:** PA9/PA10 are *not* connected to the ST-LINK virtual COM port (that is USART2 on PA2/PA3), so no solder-bridge
change is needed and the VCP stays usable for other purposes *(verify against UM1724 for your board revision; also check
nothing else on your board - shield, USB OTG VBUS sense on PA9 - loads these pins)*.

## 2. STM32 configuration (all in code; `CockpitDomainController.ioc` was edited by hand to match)
| Item | Value |
|---|---|
| USART1 | APB2 (84 MHz), 8N1, no flow control, TX+RX, 16x oversampling, PA9/PA10 AF7, PA10 pull-up |
| Baud | `CDC_UART_BAUD` in `App/Inc/app_config.h` (default **921600**) |
| RX DMA | **DMA2 Stream2** Channel4, periph->mem, **circular**, byte, MINC on, PINC off, 2048-byte ring, `HAL_UARTEx_ReceiveToIdle_DMA` |
| TX DMA | **DMA2 Stream7** Channel4, mem->periph, **normal**, byte, MINC on, PINC off, 4 x 256-byte slot FIFO |
| Interrupts | USART1, DMA2_Stream2, DMA2_Stream7, all NVIC priority 6 (>= `configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY` = 5; a `_Static_assert` enforces it) |
| Clock | HSI -> PLL 168 MHz, APB2 = 84 MHz (unchanged) |

**Baud-rate divisor (OVER8 = 0, BRR = round(84 MHz / baud)):**
| Baud | BRR | Actual | Error |
|---|---|---|---|
| 115200 | 729 | 115226 | **+0.02 %** |
| 460800 | 182 | 461538 | **+0.16 %** |
| 921600 | 91 | 923077 | **+0.16 %** |

`uart_transport.c::program_baud()` writes BRR itself (round to nearest, from the live `HAL_RCC_GetPCLK2Freq()`) and refuses to
start above 2 % error. Moving from USART2 (APB1, 42 MHz, -0.93 % at 921600) to USART1 (APB2, 84 MHz) improved the nominal
divisor error to +0.16 %. The system clock is still the **HSI** (no HSE), only ~1 % accurate, so the real error also includes
HSI drift. **Recommendation: bring up at 115200, then 460800, and only then 921600.** 115200 cannot carry 50 Hz telemetry
(256 B = 22.2 ms/frame); 460800 = 5.6 ms/frame (28 % load at 50 Hz); 921600 = 2.8 ms/frame.

## 3. Raspberry Pi 5 configuration -> see `docs/UART_SETUP.md`

## 4. Build, flash, install
STM32: open the folder in STM32CubeIDE (File > Import > Existing Projects) and build **Debug**; or from a shell
`sh Tools/build_cli.sh Debug` (arm-none-eabi-gcc; produces `build_cli/Debug/CockpitDomainController.elf`).
The old `Debug/` folder (generated makefiles listing the SPI-era sources) was removed: CubeIDE regenerates it, so the
build always uses the current sources. Flash with CubeIDE Run/Debug or
`openocd -f interface/stlink.cfg -f target/stm32f4x.cfg -c "program build_cli/Debug/CockpitDomainController.elf verify reset exit"`.
Bring-up variants: `-DCDC_UART_BAUD=115200` and/or `-DCDC_UART_BRINGUP_TEXT=1` (Project > Properties > C/C++ Build > Symbols).

Pi: `sudo apt install -y python3-serial`, then `cmake -S . -B build -G Ninja && cmake --build build` (the stale `build/`
folder shipped in the old archive was removed; it contained a copy of the old `spi_driver.py`). Run
`./build/motorcycle_cockpit --source hardware` (the backend uses `/dev/ttyAMA0` @ 921600; override with
`MVISTA_UART_PORT` / `MVISTA_UART_BAUD`).

## 5. Test scripts (`Raspberry_Pi/tools/`) and expected output
```
python3 tools/uart_basic_test.py   --mode text  --baud 115200   # needs firmware -DCDC_UART_BRINGUP_TEXT=1
python3 tools/uart_basic_test.py   --mode frame                  # production firmware
python3 tools/protocol_validation.py
python3 tools/uart_stress_test.py  --frames 1000   --rate 100
python3 tools/uart_stress_test.py  --frames 10000  --rate 100
python3 tools/uart_stress_test.py  --frames 100000 --rate 100    # 17 min at 100 frames/s
```
Expected on a healthy link: `exchange 100/100: ok ... RESULT: PASS`; `15/15 checks passed`; stress: `missing: 0`,
`CRC failures 0`, `sequence errors 0`, `STM32 (delta): ... UART errors=0 DMA/overflow=0`, `RESULT: PASS (no loss measured)`.
(These scripts were run against `tools/fake_stm32_pty.py`, a software stand-in, not against the firmware: 100/100,
15/15, and 1000 / 10000 / 70000 frames with no loss.) **Zero loss on hardware must be demonstrated by running them.**
Software suites: `bash tests/run_all_tests.sh` (Python + Qt) and `sh Tests/host_uart/run.sh` in the STM32 project.

## 6. Design decisions and root causes
* **Protocol unchanged.** `cdc_protocol.[ch]`, `protocol.py`, `crc32.py`, `packet_encoder.py` (existing functions) are untouched:
  256-byte frames, magic 44 43, version 1, CRC32, message types, ACK/ERROR, sequence numbers, diagnostic layout.
* **Framing (UART has no NSS):** `cdc_stream_parser.c` / `StreamDecoder` find `44 43`, validate version and payload_len as the
  bytes arrive, collect 256 bytes, verify CRC32 with the existing function. On *any* failure only the first byte of the
  candidate is dropped and scanning restarts, so a real frame that started inside a corrupted/partial candidate is not lost.
* **RX accounting:** HT, TC and IDLE events all reach `HAL_UARTEx_RxEventCallback`, possibly late or out of order, and the
  `Size` argument can be stale. The firmware ignores it, reads the live DMA counter, and adds the modulo-ring delta to a 32-bit
  byte total, so stale/duplicate events add 0 bytes (never double-counted, never skipped). The consumer is a task; ISRs only
  update the position and notify. Consumer lag > one ring is detected (`rx_overflow`), the newest half ring is kept.
* **TX:** one DMA transfer at a time from a 4-slot FIFO; the completion interrupt frees the slot and starts the next one;
  the writer only fills the slot behind the one in flight; full queue = counted refusal. Responses wait (back-pressure);
  periodic telemetry is generated when sent (never stale) and skipped + counted if >= 2 frames are pending.
* **Error recovery:** the HAL aborts the RX DMA on *any* USART error while DMAR is set (ORE/FE/NE/PE) and on DMA errors.
  The callback records the final position; the comm task restarts the stream after the ring is drained (the restart moves the
  DMA index back to 0), escalating to abort+retry and finally full USART/DMA re-init. TX DMA errors drop the damaged buffer and continue.
  STM32 reset is detected on the Pi (BOOT flag / uptime regression) as before; Pi restart is handled by the STM32 sequence resync.
* **Full duplex, no polling:** the STM32 transmits telemetry at `TELEMETRY_PERIOD_MS` (20 ms = 50 Hz; `CONFIG_UPDATE` 10..1000 ms
  already existed, so 100 Hz works if the link allows). The Pi sends commands plus a heartbeat (the existing host-ACK frame) every
  200 ms so the firmware's host-presence logic (1 s timeout, BOOT flag) behaves as before.
* **Wire fields reused:** DIAGNOSTIC_STATUS keeps its layout; `spi_errors` now carries USART errors, `incomplete_txn` carries
  stream resyncs, `dma_errors` carries DMA errors + RX ring overruns + TX queue overflows. IPC JSON keys `stm32_spi_errors`,
  `stm32_incomplete_txn` keep their names for the same reason (contract stability).
* **IPC rename (Python <-> C++ adapter only):** `spi_open_failed`/`spi_unavailable` -> `link_open_failed`/`link_unavailable`
  (C++ accepts both), `link_status` added next to the deprecated `spi_status`. No QML/HMI file was touched.
* **Other root causes found:** HAL UART driver missing from the archive and module disabled; `.dma_buffers` section did not exist in the
  linker script (SPI buffers relied on orphan placement; the UART buffers are plain aligned SRAM, DMA2 reaches all SRAM, no D-cache on F446);
  stale `Debug/` and `build/` copies (removed); HAL `BRR` rounding (above).

## 7. Modified files
See `MODIFIED_FILES.txt` in each archive root.

## 8. Remaining limitations / unverified hardware assumptions
* **No hardware test was run.** Not verified: Pi 5 UART0 device mapping, the PA9/PA10 connector pin numbers and absence of board loading on them, signal integrity at 921600,
  HSI-based baud tolerance across temperature, actual CPU load/latency, ISR/task pre-emption races (the host simulation is lock-step,
  it cannot reproduce true concurrency), 100 Hz telemetry.
* The firmware was compiled with arm-none-eabi-gcc 13.2 (no warnings with -Wall -Wextra) but never flashed.
* `.ioc` UART/DMA entries are hand-edited; do not regenerate from CubeMX without re-applying the `Core/` + `App/` user code.
* Under command overload the STM32 prioritises ACK/ERROR frames over periodic telemetry (telemetry ticks are skipped and counted).
* TX queue overflow is not a separate wire field (folded into `dma_errors`); read it with the debugger / `cdc_comm_get_stats()`.
* The Qt HMI was only exercised through the scripted mock backend (QtTest + offscreen); SPORT/ROAD/RAIN and warning rendering are
  unchanged because no QML changed, but Stage 5 on the real cockpit remains to be run (`tests/Test_Results/hardware_E.md`).

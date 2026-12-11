/**
 * @file    app_config.h
 * @brief   Application-wide configuration: task priorities, stacks, timing.
 */
#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* ---- FreeRTOS task priorities (higher number = higher priority) ---------- */
#define PRIO_UART_COMM       6u
#define PRIO_VEHICLE_SIM     6u
#define PRIO_VEHICLE_STATE   5u
#define PRIO_VEHICLE_ADC     4u   /* below UART/sim/state/telltale: ADC work can never delay the comm task */
#define PRIO_TELLTALE        5u
#define PRIO_DIAGNOSTICS     3u
#define PRIO_HEARTBEAT       1u

/* ---- stack sizes (words) --------------------------------------------------- */
#define STACK_UART_COMM      512u
#define STACK_VEHICLE_SIM    256u
#define STACK_VEHICLE_STATE  256u
#define STACK_VEHICLE_ADC    256u
#define STACK_TELLTALE       256u
#define STACK_DIAGNOSTICS    256u
#define STACK_HEARTBEAT      128u

/* ---- timing (ms) ------------------------------------------------------------ */
#define SIM_PERIOD_MS            10u    /* simulation step (CDC_SIM_STEP_MS)           */
#define TELLTALE_PERIOD_MS       10u
#define ADC_TASK_PERIOD_MS       20u    /* vehicle_adc_task period (50 Hz)                                     */
#define DIAG_PERIOD_MS           1000u
#define BLINK_HALF_PERIOD_MS     500u   /* 500 ms ON / 500 ms OFF                      */
#define TELEMETRY_PERIOD_MS      20u    /* periodic telemetry transmit period = 50 Hz (CONFIG_UPDATE 10..1000) */
#define COMM_POLL_MS             5u     /* UART task watch-dog period (host timeout, recovery) */
#define HOST_TIMEOUT_MS          1000u  /* no valid host frame -> host disconnected     */
#define ERROR_REPLY_MIN_GAP_MS   50u    /* rate limit of ERROR frames sent for corrupt RX data */

/* ---- warning thresholds (with hysteresis) ------------------------------------ */
#define LOW_FUEL_SET_PM          150u   /* 15.0 % */
#define LOW_FUEL_CLR_PM          180u
#define OVERHEAT_SET_DC          1050   /* 105.0 degC */
#define OVERHEAT_CLR_DC          1030
#define BATTERY_LOW_SET_MV       11800u
#define BATTERY_LOW_CLR_MV       12200u
#define COOLANT_LVL_SET_PCT      20u
#define COOLANT_LVL_CLR_PCT      25u

/* ---- onboard ADC sensors (ADC1, PA0 = battery, PA1 = fuel) -------------------------------------------- */
#define ADC_VREF_MV                 3300u    /* analog reference = board 3V3 (informational, used by docs/tests)  */
#define ADC_FULL_SCALE_RAW          4095u    /* 12-bit right-aligned                                              */
/* Engineering-unit mapping. A potentiometer between 0 V and 3V3 stands in for the real sensors:
 *   0 V  -> 0 mV battery          3V3 -> ADC_BATTERY_FULLSCALE_MV
 * When a real divider (e.g. 12 V battery -> 0..3.3 V) is fitted, only this constant changes.            */
#define ADC_BATTERY_FULLSCALE_MV    16000u
#define ADC_FUEL_FULLSCALE_PM       1000u    /* 100.0 % in tenths of a percent (protocol unit fuel_pm)            */

#define ADC_OVERSAMPLE              4u       /* back-to-back conversions averaged per task cycle (1..16)          */
#define ADC_MA_LEN                  4u       /* moving-average length in task cycles (1..16): ~80 ms settling     */
#define ADC_CONV_TIMEOUT_MS         2u       /* one conversion takes ~25 us; polling gives up after this          */
#define ADC_FAIL_LIMIT              3u       /* consecutive failed cycles (60 ms) before the fail-safe is applied */
#define ADC_REINIT_PERIOD_MS        1000u    /* peripheral re-initialisation attempts while in fault              */
/* Fail-safe values published while the ADC is faulted: 0 mV / 0 % -> LOW_FUEL and BATTERY warnings light up,
 * i.e. the fault is visible on the HMI. The simulated battery/fuel values are NEVER used as a substitute. */
#define ADC_FAILSAFE_BATTERY_MV     0u
#define ADC_FAILSAFE_FUEL_PM        0u

/* ---- UART transport (USART1 on PA9/PA10, DMA2 S2 RX circular / S7 TX normal) ------------------------ */
/* Baud rate. Bring-up ladder: 115200 -> 460800 -> 921600 (see UART_MIGRATION.md for the divisor
 * error analysis: 921600 has +0.16 % nominal error from the 84 MHz APB2 clock). 115200 cannot carry
 * 50 Hz telemetry (256 B = 22.2 ms per frame): use it for bring-up only.                           */
#ifndef CDC_UART_BAUD
#define CDC_UART_BAUD            921600u
#endif
#define CDC_PCLK2_NOMINAL_HZ     84000000u   /* APB2 peripheral clock (main.c: HCLK 168 MHz / 2)        */
#define CDC_UART_MAX_BAUD_ERR_PPM 20000u     /* refuse to start if |baud error| > 2.0 %                   */

#define CDC_UART_RX_BUF_SIZE     2048u       /* circular DMA ring, MUST be a power of two (8 frames)       */
#define CDC_UART_TX_SLOTS        4u          /* queued frames (1 in DMA + 3 waiting)                      */
#define CDC_UART_TX_SLOT_BYTES   256u        /* >= CDC_FRAME_SIZE                                         */
#define CDC_UART_NVIC_PRIO       6u          /* >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY (5)       */

/* Bring-up only: answer the raw ASCII line "HELLO STM32\n" with "HELLO PI\n" (Stage 1 test). */
#ifndef CDC_UART_BRINGUP_TEXT
#define CDC_UART_BRINGUP_TEXT    0
#endif

#endif /* APP_CONFIG_H */

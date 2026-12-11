/**
 * @file    vehicle_adc.c
 * @brief   vehicle_adc_task: sequential single-channel ADC1 conversions (software trigger, polling, no DMA).
 *
 * Per cycle (ADC_TASK_PERIOD_MS):
 *   1. for each channel: select channel, take ADC_OVERSAMPLE conversions, average them
 *   2. moving average over ADC_MA_LEN cycles (raw domain)
 *   3. raw -> battery_mv / fuel_pm (cdc_adc.c)
 *   4. vs_set_adc_measurements() (mutex protected)
 *
 * Failure policy (documented in ADC_INTEGRATION.md): a conversion error, timeout or out-of-range value fails the
 * whole cycle. After ADC_FAIL_LIMIT consecutive failed cycles the fail-safe values (0 mV / 0 %) are published, which
 * makes the LOW_FUEL and BATTERY warnings visible. The simulated battery/fuel are never used as a substitute.
 * While in fault the peripheral is re-initialised every ADC_REINIT_PERIOD_MS. The first good cycle clears the fault.
 * Nothing in this file can block forever: every HAL call has a bounded timeout.
 */
#include "vehicle_adc.h"
#include "vehicle_state.h"
#include "cdc_adc.h"
#include "app_config.h"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"

#define CH_BATTERY   ADC_CHANNEL_0     /* PA0 */
#define CH_FUEL      ADC_CHANNEL_1     /* PA1 */

static cdc_adc_ma_t     s_ma_bat, s_ma_fuel;
static cdc_adc_health_t s_health;
static vehicle_adc_status_t s_status;

/** Average ADC_OVERSAMPLE conversions of one channel. */
static bool read_channel(uint32_t channel, uint16_t *raw_avg)
{
    ADC_ChannelConfTypeDef c = {0};
    uint32_t sum = 0;

    c.Channel      = channel;
    c.Rank         = 1;
    c.SamplingTime = ADC_SAMPLETIME_480CYCLES;   /* (480+12)/21 MHz = 23 us: safe for a 10 k pot (<= 2.5 k wiper impedance) */
    if (HAL_ADC_ConfigChannel(&hadc1, &c) != HAL_OK) { return false; }

    for (uint32_t i = 0; i < ADC_OVERSAMPLE; i++) {
        uint32_t v;
        bool ok;
        if (HAL_ADC_Start(&hadc1) != HAL_OK) { return false; }
        ok = (HAL_ADC_PollForConversion(&hadc1, ADC_CONV_TIMEOUT_MS) == HAL_OK);
        v  = ok ? HAL_ADC_GetValue(&hadc1) : 0u;
        (void)HAL_ADC_Stop(&hadc1);
        if (!ok || !cdc_adc_raw_valid(v)) { return false; }
        sum += v;
    }
    *raw_avg = (uint16_t)((sum + (ADC_OVERSAMPLE / 2u)) / ADC_OVERSAMPLE);
    return true;
}

static void publish_failsafe(void)
{
    vs_set_adc_measurements(ADC_FAILSAFE_BATTERY_MV, ADC_FAILSAFE_FUEL_PM);
}

/** One complete acquisition cycle. Returns true if a fresh filtered measurement was published. */
static bool adc_cycle(void)
{
    uint16_t rb = 0, rf = 0;
    bool ok = s_status.peripheral_ok && read_channel(CH_BATTERY, &rb) && read_channel(CH_FUEL, &rf);
    bool fault_changed = cdc_adc_health_report(&s_health, ok);

    if (ok) {
        if (fault_changed) {                       /* recovered: do not average stale pre-fault samples */
            cdc_adc_ma_reset(&s_ma_bat);
            cdc_adc_ma_reset(&s_ma_fuel);
        }
        rb = cdc_adc_ma_push(&s_ma_bat, rb);
        rf = cdc_adc_ma_push(&s_ma_fuel, rf);
        s_status.battery_raw = rb;
        s_status.fuel_raw    = rf;
        s_status.cycles_ok++;
        vs_set_adc_measurements(cdc_adc_raw_to_battery_mv(rb), cdc_adc_raw_to_fuel_pm(rf));
    } else {
        s_status.cycles_failed++;
        if (s_health.fault) { publish_failsafe(); }   /* below ADC_FAIL_LIMIT the last good value is held */
    }
    s_status.fault = s_health.fault;
    return ok;
}

void vehicle_adc_init(bool peripheral_ok)
{
    cdc_adc_ma_reset(&s_ma_bat);
    cdc_adc_ma_reset(&s_ma_fuel);
    cdc_adc_health_init(&s_health);
    s_status.peripheral_ok = peripheral_ok;

    if (!adc_cycle()) {
        /* No valid first sample: do not wait for ADC_FAIL_LIMIT cycles, start in the fail-safe state. */
        s_health.fault = true;
        s_status.fault = true;
        publish_failsafe();
    }
}

void vehicle_adc_get_status(vehicle_adc_status_t *out)
{
    taskENTER_CRITICAL();
    *out = s_status;
    taskEXIT_CRITICAL();
}

void vehicle_adc_task(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    TickType_t last_reinit = last;
    (void)arg;

    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(ADC_TASK_PERIOD_MS));

        (void)adc_cycle();   /* fully preemptible: no critical section, so UART/DMA ISRs and higher tasks are never delayed */

        if (s_health.fault && (TickType_t)(xTaskGetTickCount() - last_reinit) >= pdMS_TO_TICKS(ADC_REINIT_PERIOD_MS)) {
            last_reinit = xTaskGetTickCount();
            s_status.reinit_attempts++;
            (void)HAL_ADC_DeInit(&hadc1);
            s_status.peripheral_ok = (MX_ADC1_Init() == HAL_OK);
        }
    }
}

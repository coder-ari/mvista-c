/**
 * @file    cdc_adc.c
 * @brief   ADC conversion, filtering and fault tracking (no hardware access, see cdc_adc.h).
 */
#include "cdc_adc.h"
#include <string.h>

bool cdc_adc_raw_valid(uint32_t raw)
{
    return raw <= ADC_FULL_SCALE_RAW;
}

uint16_t cdc_adc_raw_to_battery_mv(uint16_t raw)
{
    uint32_t r = (raw > ADC_FULL_SCALE_RAW) ? ADC_FULL_SCALE_RAW : raw;
    uint32_t mv = (r * ADC_BATTERY_FULLSCALE_MV) / ADC_FULL_SCALE_RAW;   /* <= 4095*16000 = 65.5e6: fits uint32_t */
    if (mv > ADC_BATTERY_FULLSCALE_MV) { mv = ADC_BATTERY_FULLSCALE_MV; }
    return (uint16_t)mv;
}

uint16_t cdc_adc_raw_to_fuel_pm(uint16_t raw)
{
    uint32_t r = (raw > ADC_FULL_SCALE_RAW) ? ADC_FULL_SCALE_RAW : raw;
    uint32_t pm = (r * ADC_FUEL_FULLSCALE_PM) / ADC_FULL_SCALE_RAW;
    if (pm > ADC_FUEL_FULLSCALE_PM) { pm = ADC_FUEL_FULLSCALE_PM; }
    return (uint16_t)pm;
}

void cdc_adc_ma_reset(cdc_adc_ma_t *f)
{
    memset(f, 0, sizeof(*f));
}

uint16_t cdc_adc_ma_push(cdc_adc_ma_t *f, uint16_t raw)
{
    if (f->count == ADC_MA_LEN) {
        f->sum -= f->buf[f->idx];
    } else {
        f->count++;
    }
    f->buf[f->idx] = raw;
    f->sum += raw;
    f->idx = (uint8_t)((f->idx + 1u) % ADC_MA_LEN);
    return (uint16_t)((f->sum + (f->count / 2u)) / f->count);
}

void cdc_adc_health_init(cdc_adc_health_t *h)
{
    memset(h, 0, sizeof(*h));
}

bool cdc_adc_health_report(cdc_adc_health_t *h, bool ok)
{
    bool was = h->fault;
    if (ok) {
        h->total_ok++;
        h->consecutive_fail = 0;
        h->fault = false;
    } else {
        h->total_fail++;
        if (h->consecutive_fail < 0xFFu) { h->consecutive_fail++; }
        if (h->consecutive_fail >= ADC_FAIL_LIMIT) { h->fault = true; }
    }
    return was != h->fault;
}

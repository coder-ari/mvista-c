/**
 * @file    cdc_adc.h
 * @brief   Hardware independent ADC helpers: raw -> engineering units, moving-average filter, fault tracking.
 *          Compiled on the host as well (Tests/host_adc) so the maths can be verified without hardware.
 */
#ifndef CDC_ADC_H
#define CDC_ADC_H

#include <stdint.h>
#include <stdbool.h>
#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

_Static_assert(ADC_MA_LEN >= 1u && ADC_MA_LEN <= 16u, "ADC_MA_LEN must be 1..16");
_Static_assert(ADC_OVERSAMPLE >= 1u && ADC_OVERSAMPLE <= 16u, "ADC_OVERSAMPLE must be 1..16");
/* raw * full-scale must fit in uint32_t */
_Static_assert((uint64_t)ADC_FULL_SCALE_RAW * ADC_BATTERY_FULLSCALE_MV <= 0xFFFFFFFFull, "battery mapping overflows uint32_t");
_Static_assert((uint64_t)ADC_FULL_SCALE_RAW * ADC_FUEL_FULLSCALE_PM    <= 0xFFFFFFFFull, "fuel mapping overflows uint32_t");

/** A 12-bit result is valid when it is <= 4095. */
bool     cdc_adc_raw_valid(uint32_t raw);
/** battery_mv = raw * ADC_BATTERY_FULLSCALE_MV / 4095 (integer, truncating, clamped to full scale). */
uint16_t cdc_adc_raw_to_battery_mv(uint16_t raw);
/** fuel_pm = raw * 1000 / 4095 (integer, truncating, clamped to 0..1000). */
uint16_t cdc_adc_raw_to_fuel_pm(uint16_t raw);

/** Moving average over the last ADC_MA_LEN samples. Before the buffer is full it averages what it has,
 *  so the first sample is reported without start-up lag. */
typedef struct {
    uint16_t buf[ADC_MA_LEN];
    uint32_t sum;
    uint8_t  idx;
    uint8_t  count;
} cdc_adc_ma_t;

void     cdc_adc_ma_reset(cdc_adc_ma_t *f);
/** Push one raw sample, return the rounded average. */
uint16_t cdc_adc_ma_push(cdc_adc_ma_t *f, uint16_t raw);

/** Consecutive-failure tracker. */
typedef struct {
    uint8_t  consecutive_fail;
    bool     fault;              /* true once ADC_FAIL_LIMIT consecutive cycles have failed */
    uint32_t total_fail;
    uint32_t total_ok;
} cdc_adc_health_t;

void cdc_adc_health_init(cdc_adc_health_t *h);
/** Report the outcome of one acquisition cycle. Returns true when the fault state changed. */
bool cdc_adc_health_report(cdc_adc_health_t *h, bool ok);

#ifdef __cplusplus
}
#endif
#endif /* CDC_ADC_H */

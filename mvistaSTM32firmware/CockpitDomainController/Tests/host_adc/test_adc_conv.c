/* Host unit test of App/Src/cdc_adc.c: conversion, filter, fault tracking. Not a hardware test. */
#include <stdio.h>
#include <stdlib.h>
#include "cdc_adc.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
    /* Test 1 / 2: end points */
    CHECK(cdc_adc_raw_to_battery_mv(0) == 0);
    CHECK(cdc_adc_raw_to_battery_mv(4095) == ADC_BATTERY_FULLSCALE_MV);
    CHECK(cdc_adc_raw_to_fuel_pm(0) == 0);
    CHECK(cdc_adc_raw_to_fuel_pm(4095) == 1000);
    /* handout formulas, exhaustively, and monotonicity */
    uint32_t pb = 0, pf = 0;
    for (uint32_t r = 0; r <= 4095; r++) {
        uint32_t b = cdc_adc_raw_to_battery_mv((uint16_t)r), f = cdc_adc_raw_to_fuel_pm((uint16_t)r);
        CHECK(b == (r * 16000u) / 4095u);
        CHECK(f == (r * 1000u) / 4095u);
        CHECK(b >= pb && f >= pf); CHECK(f <= 1000u && b <= 16000u);
        pb = b; pf = f;
    }
    /* out of range input is clamped, never overflows */
    CHECK(cdc_adc_raw_to_battery_mv(0xFFFF) == 16000);
    CHECK(cdc_adc_raw_to_fuel_pm(0xFFFF) == 1000);
    CHECK(cdc_adc_raw_valid(4095) && !cdc_adc_raw_valid(4096) && !cdc_adc_raw_valid(0xFFFFFFFFu));

    /* warning thresholds expressed in raw counts (expected behaviour table, section 7 of the handout) */
    CHECK(cdc_adc_raw_to_fuel_pm(614) < 150);   /* ~15.0 % */
    CHECK(cdc_adc_raw_to_fuel_pm(745) > 180);   /* ~18.2 % */
    CHECK(cdc_adc_raw_to_battery_mv(3019) < 11800);  /* 11.8 V */
    CHECK(cdc_adc_raw_to_battery_mv(3125) > 12200);  /* 12.2 V */

    /* moving average */
    cdc_adc_ma_t m; cdc_adc_ma_reset(&m);
    CHECK(cdc_adc_ma_push(&m, 1000) == 1000);                 /* no start-up lag */
    CHECK(cdc_adc_ma_push(&m, 2000) == 1500);
    for (int i = 0; i < 20; i++) cdc_adc_ma_push(&m, 3000);
    CHECK(cdc_adc_ma_push(&m, 3000) == 3000);                 /* old samples fully flushed after ADC_MA_LEN */
    /* noise rejection: +-20 LSB noise around 2000 must shrink */
    cdc_adc_ma_reset(&m); srand(7);
    int worst_raw = 0, worst_f = 0;
    for (int i = 0; i < 2000; i++) {
        int n = (rand() % 41) - 20, raw = 2000 + n;
        int f = cdc_adc_ma_push(&m, (uint16_t)raw);
        if (i > (int)ADC_MA_LEN) { if (abs(n) > worst_raw) worst_raw = abs(n); if (abs(f - 2000) > worst_f) worst_f = abs(f - 2000); }
    }
    printf("  noise: raw worst %d LSB -> filtered worst %d LSB\n", worst_raw, worst_f);
    CHECK(worst_f < worst_raw);
    /* settling: a step is fully reflected after ADC_MA_LEN cycles */
    cdc_adc_ma_reset(&m); for (int i = 0; i < 10; i++) cdc_adc_ma_push(&m, 0);
    uint16_t o = 0; for (unsigned i = 0; i < ADC_MA_LEN; i++) o = cdc_adc_ma_push(&m, 4095);
    CHECK(o == 4095);

    /* fault tracking: fail-safe only after ADC_FAIL_LIMIT consecutive failures, auto recovery */
    cdc_adc_health_t h; cdc_adc_health_init(&h);
    for (unsigned i = 1; i < ADC_FAIL_LIMIT; i++) { CHECK(!cdc_adc_health_report(&h, false)); CHECK(!h.fault); }
    CHECK(cdc_adc_health_report(&h, false)); CHECK(h.fault);
    CHECK(!cdc_adc_health_report(&h, false)); CHECK(h.fault);
    CHECK(cdc_adc_health_report(&h, true)); CHECK(!h.fault);
    cdc_adc_health_report(&h, false); cdc_adc_health_report(&h, true); cdc_adc_health_report(&h, false);
    CHECK(!h.fault);                                           /* isolated failures never trip the fault */

    printf(fails ? "RESULT: FAIL (%d)\n" : "RESULT: PASS\n", fails);
    return fails != 0;
}

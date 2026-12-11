/**
 * @file    vehicle_adc.h
 * @brief   Onboard ADC acquisition of battery voltage (PA0 / ADC1_IN0) and fuel level (PA1 / ADC1_IN1).
 */
#ifndef VEHICLE_ADC_H
#define VEHICLE_ADC_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    bool     peripheral_ok;     /* ADC1 initialised                                                  */
    bool     fault;             /* fail-safe values are being published                              */
    uint16_t battery_raw;       /* last filtered raw values (0..4095)                                */
    uint16_t fuel_raw;
    uint32_t cycles_ok;
    uint32_t cycles_failed;
    uint32_t reinit_attempts;
} vehicle_adc_status_t;

/** Call once after vs_init() and MX_ADC1_Init(), before the scheduler starts. Takes a first sample so the
 *  state never holds a made-up value. A failed first sample is not fatal: the fail-safe values are published. */
void vehicle_adc_init(bool peripheral_ok);
/** FreeRTOS task: 20 ms period, reads, filters, converts and calls vs_set_adc_measurements(). */
void vehicle_adc_task(void *arg);
/** Snapshot of the acquisition status (debugger / future diagnostics). */
void vehicle_adc_get_status(vehicle_adc_status_t *out);

#endif /* VEHICLE_ADC_H */

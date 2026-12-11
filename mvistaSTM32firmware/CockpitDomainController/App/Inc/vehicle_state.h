/**
 * @file    vehicle_state.h
 * @brief   Shared vehicle state (mutex protected) + simulation / state / telltale tasks.
 */
#ifndef VEHICLE_STATE_H
#define VEHICLE_STATE_H

#include <stdint.h>
#include <stdbool.h>
#include "cdc_protocol.h"
#include "cdc_sim.h"

typedef struct {
    uint16_t speed_dkmh;
    uint16_t rpm;
    uint16_t fuel_pm;
    int16_t  coolant_dc;
    uint8_t  coolant_level;
    uint8_t  gear;
    uint8_t  ignition;
    uint16_t battery_mv;
    uint8_t  sim_running;
    uint8_t  scenario;
    uint32_t sim_time_ms;
    uint8_t  indicator;        /* effective request after overrides: 0/1/2 */
    uint8_t  hazard;           /* effective hazard request                  */
    uint8_t  high_beam;
    uint8_t  abs_fault;
    uint8_t  oil_fault;
    uint8_t  seatbelt_fault;
    uint32_t telltale_bitmap;  /* lit state incl. blink phase               */
    uint32_t warning_bitmap;
    uint16_t telltale_changes;
    uint8_t  blink_phase;      /* 1 = ON phase                              */
} cdc_vehicle_state_t;

/** Create mutex and queues. Call once before the scheduler starts. */
void vs_init(void);
/** Copy a consistent snapshot of the vehicle state. */
void vs_get(cdc_vehicle_state_t *out);
/** Called by the SPI task after validating an HMI command. Non blocking. */
bool vs_post_command(const cdc_command_t *cmd);
/** Called by vehicle_adc: the ONLY writer of battery_mv and fuel_pm (the simulation values are not used). */
void vs_set_adc_measurements(uint16_t battery_mv, uint16_t fuel_pm);
/** Called by the telltale manager. Returns true if bitmaps changed. */
bool vs_set_telltales(uint32_t telltales, uint32_t warnings, uint8_t blink_phase);

/* FreeRTOS task entry points (created in main.c) */
void vehicle_sim_task(void *arg);
void vehicle_state_task(void *arg);
void telltale_task(void *arg);

#endif /* VEHICLE_STATE_H */

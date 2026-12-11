/**
 * @file    cdc_sim.h
 * @brief   Deterministic vehicle simulation model (hardware independent).
 *
 * Integer-only, fixed 10 ms step, no rand(), no wall-clock: the same scenario
 * and the same number of steps always produce bit-identical output.
 * Compiled on the host as well (Tests/c_host) to verify determinism.
 */
#ifndef CDC_SIM_H
#define CDC_SIM_H

#include <stdint.h>
#include <stdbool.h>
#include "cdc_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CDC_SIM_STEP_MS 10u

/** Output of one simulation step (what a "driver + vehicle" would present). */
typedef struct {
    uint16_t speed_dkmh;      /* 0.1 km/h   0..2200 */
    uint16_t rpm;             /* 800..8000          */
    uint16_t fuel_pm;         /* 0.1 %      0..1000 */
    int16_t  coolant_dc;      /* 0.1 degC   700..1200 */
    uint8_t  coolant_level;   /* % 0..100           */
    uint8_t  gear;            /* CDC_GEAR_x         */
    uint8_t  ignition;
    uint16_t battery_mv;
    uint8_t  indicator_req;   /* 0 off, 1 left, 2 right */
    uint8_t  hazard_req;
    uint8_t  high_beam;
    uint8_t  abs_fault;
    uint8_t  oil_fault;
    uint8_t  seatbelt_fault;
    uint8_t  running;
    uint8_t  scenario;
    uint32_t sim_time_ms;     /* total simulated running time */
} cdc_sim_out_t;

typedef struct {
    uint8_t  scenario;
    uint8_t  running;
    uint32_t t_ms;            /* total running time since scenario start  */
    uint32_t scn_t_ms;        /* time inside the (looping) scenario       */
    uint32_t prev_scn_t_ms;
    int32_t  speed_x100;      /* 0.01 km/h */
    int32_t  rpm_x100;
    int32_t  fuel_u;          /* micro-percent, 100 % = 100 000 000 */
    int32_t  coolant_u;       /* micro-degC */
    int32_t  level_x100;      /* 0.01 % */
    int32_t  manual_target_x100;
    uint8_t  gear;
    cdc_sim_out_t out;
} cdc_sim_t;

void cdc_sim_init(cdc_sim_t *s);                       /* scenario CITY, running */
bool cdc_sim_set_scenario(cdc_sim_t *s, uint8_t id);   /* resets state; false if id invalid */
void cdc_sim_start(cdc_sim_t *s);
void cdc_sim_stop(cdc_sim_t *s);                       /* freezes time and outputs */
bool cdc_sim_set_speed_target(cdc_sim_t *s, uint16_t kmh); /* MANUAL scenario target */
void cdc_sim_step(cdc_sim_t *s);                       /* advance by CDC_SIM_STEP_MS */
const cdc_sim_out_t *cdc_sim_get_out(const cdc_sim_t *s);

#ifdef __cplusplus
}
#endif
#endif /* CDC_SIM_H */

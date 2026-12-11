/**
 * @file    cdc_sim.c
 * @brief   Deterministic vehicle simulation model.
 */
#include "cdc_sim.h"
#include <string.h>

#define SPEED_MAX_X100   22000
#define FUEL_FULL_U      100000000
#define COOLANT_MIN_U    70000000
#define COOLANT_MAX_U    120000000

typedef struct {
    int32_t  target_x100;
    uint8_t  indicator;
    uint8_t  hazard;
    uint8_t  high_beam;
    uint8_t  abs_fault;
    uint8_t  oil_fault;
    uint8_t  seatbelt;
    uint8_t  batt_fault;
    uint8_t  reverse;
    int32_t  coolant_force_c;   /* 0 = none, else target degC            */
    int32_t  level_target_pct;  /* target coolant level %                */
    uint32_t loop_ms;           /* scenario loop length, 0 = no looping  */
} scn_in_t;

static bool in_win(uint32_t t, uint32_t a, uint32_t b) { return (t >= a) && (t < b); }
static bool crossed(uint32_t prev, uint32_t cur, uint32_t at) { return (prev < at) && (cur >= at); }

/* Scenario scripts: pure functions of scenario time. */
static void scenario_inputs(const cdc_sim_t *s, scn_in_t *c)
{
    const uint32_t t = s->scn_t_ms;
    memset(c, 0, sizeof(*c));
    c->level_target_pct = 95;
    switch (s->scenario) {
    case CDC_SCN_IDLE:
        c->loop_ms = 0;
        break;
    case CDC_SCN_CITY:
        c->loop_ms = 60000u;
        if (in_win(t, 0, 3000))            { c->target_x100 = 400;  c->reverse = 1; }
        else if (in_win(t, 3000, 5000))    { c->target_x100 = 0;    }
        else if (in_win(t, 5000, 16000))   { c->target_x100 = 5000; }
        else if (in_win(t, 16000, 24000))  { c->target_x100 = 3000; }
        else if (in_win(t, 24000, 30000))  { c->target_x100 = 4500; }
        else if (in_win(t, 30000, 46000))  { c->target_x100 = 0;    }
        else if (in_win(t, 46000, 56000))  { c->target_x100 = 4000; }
        else                               { c->target_x100 = 0;    }
        if (in_win(t, 12000, 15000)) { c->indicator = 1; }
        if (in_win(t, 26000, 29000)) { c->indicator = 2; }
        c->seatbelt = in_win(t, 0, 5000);
        break;
    case CDC_SCN_HIGHWAY:
        c->loop_ms = 90000u;
        if (in_win(t, 0, 20000))           { c->target_x100 = 12000; }
        else if (in_win(t, 20000, 60000))  { c->target_x100 = 18000; }
        else if (in_win(t, 60000, 80000))  { c->target_x100 = 10000; }
        else                               { c->target_x100 = 0;     }
        c->high_beam = in_win(t, 45000, 55000);
        if (in_win(t, 30000, 33000)) { c->indicator = 2; }
        if (in_win(t, 70000, 73000)) { c->indicator = 1; }
        break;
    case CDC_SCN_WARNINGS:
        c->loop_ms = 60000u;
        c->target_x100 = 8000;
        c->high_beam   = in_win(t, 45000, 50000);
        c->coolant_force_c = in_win(t, 10000, 25000) ? 112 : 0;
        c->level_target_pct = in_win(t, 12000, 22000) ? 15 : 95;
        c->abs_fault   = in_win(t, 15000, 20000);
        c->batt_fault  = in_win(t, 20000, 30000);
        c->oil_fault   = in_win(t, 25000, 35000);
        c->seatbelt    = in_win(t, 30000, 40000);
        c->hazard      = in_win(t, 40000, 50000);
        if (in_win(t, 50000, 55000)) { c->indicator = 1; }
        break;
    case CDC_SCN_MANUAL:
    default:
        c->loop_ms = 0;
        c->target_x100 = s->manual_target_x100;
        break;
    }
}

static int32_t slew(int32_t cur, int32_t target, int32_t div, int32_t lim_up, int32_t lim_dn)
{
    int32_t diff = target - cur;
    int32_t d = diff / div;
    if (d == 0 && diff != 0) { d = (diff > 0) ? 1 : -1; }
    if (d > lim_up) { d = lim_up; }
    if (d < -lim_dn) { d = -lim_dn; }
    return cur + d;
}

static uint8_t pick_gear(const cdc_sim_t *s, const scn_in_t *c)
{
    static const int32_t up[5] = { 2000, 4000, 6500, 9500, 13000 };
    const int32_t v = s->speed_x100;
    uint8_t cur = s->gear;
    int g;

    if (s->scenario == CDC_SCN_IDLE) { return CDC_GEAR_P; }
    if (c->reverse && v < 1000)      { return CDC_GEAR_R; }
    if (v < 50 && c->target_x100 < 50) {
        /* keep R until fully stopped, then neutral */
        return CDC_GEAR_N;
    }
    if (cur < CDC_GEAR_1 || cur > CDC_GEAR_6) { cur = CDC_GEAR_1; }
    g = (int)(cur - CDC_GEAR_1) + 1;
    while (g < 6 && v >= up[g - 1])        { g++; }
    while (g > 1 && v < up[g - 2] - 300)   { g--; }
    return (uint8_t)(CDC_GEAR_1 + (g - 1));
}

static int32_t gear_ratio(uint8_t gear)
{
    switch (gear) {
    case CDC_GEAR_R: return 90;
    case 3: return 120; case 4: return 75; case 5: return 50;
    case 6: return 38;  case 7: return 30; case 8: return 24;
    default: return 0;
    }
}

static void reset_state(cdc_sim_t *s)
{
    s->t_ms = 0; s->scn_t_ms = 0; s->prev_scn_t_ms = 0;
    s->speed_x100 = 0;
    s->rpm_x100 = 80000;
    s->fuel_u = FUEL_FULL_U;
    s->coolant_u = COOLANT_MIN_U;
    s->level_x100 = 9500;
    s->gear = (s->scenario == CDC_SCN_IDLE) ? CDC_GEAR_P : CDC_GEAR_N;
}

static void fill_out(cdc_sim_t *s, const scn_in_t *c)
{
    cdc_sim_out_t *o = &s->out;
    int32_t ripple;
    uint32_t ph;

    o->speed_dkmh = (uint16_t)(s->speed_x100 / 10);
    o->rpm = (uint16_t)(s->rpm_x100 / 100);
    if (o->rpm < 800u)  { o->rpm = 800u; }
    if (o->rpm > 8000u) { o->rpm = 8000u; }
    o->fuel_pm = (uint16_t)(s->fuel_u / 100000);
    o->coolant_dc = (int16_t)(s->coolant_u / 100000);
    o->coolant_level = (uint8_t)(s->level_x100 / 100);
    o->gear = s->gear;
    o->ignition = CDC_IGN_ON;
    ph = s->t_ms % 7000u;                         /* triangle wave +-100 mV, 7 s period */
    ripple = (ph < 3500u) ? (int32_t)ph * 200 / 3500 - 100 : 100 - (int32_t)(ph - 3500u) * 200 / 3500;
    o->battery_mv = (uint16_t)(c->batt_fault ? 10900 + ripple : 13800 + ripple);
    o->indicator_req = c->indicator;
    o->hazard_req = c->hazard;
    o->high_beam = c->high_beam;
    o->abs_fault = c->abs_fault;
    o->oil_fault = c->oil_fault;
    o->seatbelt_fault = c->seatbelt;
    o->running = s->running;
    o->scenario = s->scenario;
    o->sim_time_ms = s->t_ms;
}

void cdc_sim_init(cdc_sim_t *s)
{
    memset(s, 0, sizeof(*s));
    s->scenario = CDC_SCN_CITY;
    s->running = 1u;
    reset_state(s);
    {
        scn_in_t c;
        scenario_inputs(s, &c);
        fill_out(s, &c);
    }
}

bool cdc_sim_set_scenario(cdc_sim_t *s, uint8_t id)
{
    scn_in_t c;
    if (id >= CDC_SCN_COUNT) { return false; }
    s->scenario = id;
    s->manual_target_x100 = 0;
    reset_state(s);
    scenario_inputs(s, &c);
    fill_out(s, &c);
    return true;
}

void cdc_sim_start(cdc_sim_t *s) { s->running = 1u; s->out.running = 1u; }
void cdc_sim_stop(cdc_sim_t *s)  { s->running = 0u; s->out.running = 0u; }

bool cdc_sim_set_speed_target(cdc_sim_t *s, uint16_t kmh)
{
    if (kmh > 220u) { return false; }
    if (s->scenario != CDC_SCN_MANUAL) {   /* switch to MANUAL, keep current physical state */
        s->scenario = CDC_SCN_MANUAL;
        s->scn_t_ms = 0;
        s->prev_scn_t_ms = 0;
    }
    s->manual_target_x100 = (int32_t)kmh * 100;
    return true;
}

const cdc_sim_out_t *cdc_sim_get_out(const cdc_sim_t *s) { return &s->out; }

void cdc_sim_step(cdc_sim_t *s)
{
    scn_in_t c;
    int32_t target, acc_step, rpm_t, coolant_t, speed_kmh, rpm_now, fuel_rate_u_s;
    int32_t ratio;
    bool accelerating;

    if (!s->running) { return; }

    s->prev_scn_t_ms = s->scn_t_ms;
    s->t_ms += CDC_SIM_STEP_MS;
    s->scn_t_ms += CDC_SIM_STEP_MS;
    scenario_inputs(s, &c);
    if (c.loop_ms != 0u && s->scn_t_ms >= c.loop_ms) {
        s->scn_t_ms -= c.loop_ms;          /* loop; physical state continues */
        s->prev_scn_t_ms = 0;
        scenario_inputs(s, &c);
    }

    /* ---- speed: first order approach, rate limited ---------------------- */
    target = c.target_x100;
    if (target > SPEED_MAX_X100) { target = SPEED_MAX_X100; }
    if (s->speed_x100 < 6000)       { acc_step = 12; }
    else if (s->speed_x100 < 12000) { acc_step = 8;  }
    else                            { acc_step = 4;  }
    accelerating = target > s->speed_x100;
    s->speed_x100 = slew(s->speed_x100, target, 200, acc_step, 15);
    if (s->speed_x100 < 0) { s->speed_x100 = 0; }
    if (s->speed_x100 > SPEED_MAX_X100) { s->speed_x100 = SPEED_MAX_X100; }

    /* ---- gear and rpm ---------------------------------------------------- */
    s->gear = pick_gear(s, &c);
    speed_kmh = s->speed_x100 / 100;
    ratio = gear_ratio(s->gear);
    rpm_t = 800 + speed_kmh * ratio;
    if (ratio != 0 && accelerating) { rpm_t += 300; }
    if (rpm_t > 8000) { rpm_t = 8000; }
    s->rpm_x100 = slew(s->rpm_x100, rpm_t * 100, 20, 100000, 100000);
    rpm_now = s->rpm_x100 / 100;

    /* ---- fuel: slow, speed dependent consumption -------------------------- */
    fuel_rate_u_s = 5000 + speed_kmh * 500;              /* micro-% per second */
    s->fuel_u -= fuel_rate_u_s / 100;                    /* 10 ms step          */
    if (s->scenario == CDC_SCN_WARNINGS) {
        if (crossed(s->prev_scn_t_ms, s->scn_t_ms, 5000u))  { s->fuel_u = 12000000; }   /* 12 % */
        if (crossed(s->prev_scn_t_ms, s->scn_t_ms, 55000u)) { s->fuel_u = 60000000; }   /* refuel */
    }
    if (s->fuel_u < 0) { s->fuel_u = 0; }
    if (s->fuel_u > FUEL_FULL_U) { s->fuel_u = FUEL_FULL_U; }

    /* ---- coolant temperature ------------------------------------------------ */
    if (c.coolant_force_c != 0) {
        coolant_t = c.coolant_force_c * 1000000;
    } else {
        int32_t rpm_term = ((rpm_now - 800) * 1000) / 700;     /* milli-degC */
        coolant_t = 85000000 + s->speed_x100 * 500 + rpm_term * 1000;
        if (coolant_t > 105000000) { coolant_t = 105000000; }
    }
    s->coolant_u = slew(s->coolant_u, coolant_t, (s->scenario == CDC_SCN_WARNINGS) ? 500 : 3000, 1000000, 1000000);
    if (s->coolant_u < COOLANT_MIN_U) { s->coolant_u = COOLANT_MIN_U; }
    if (s->coolant_u > COOLANT_MAX_U) { s->coolant_u = COOLANT_MAX_U; }

    /* ---- coolant level: 5 %/s slew ------------------------------------------ */
    s->level_x100 = slew(s->level_x100, c.level_target_pct * 100, 1, 5, 5);

    fill_out(s, &c);
}

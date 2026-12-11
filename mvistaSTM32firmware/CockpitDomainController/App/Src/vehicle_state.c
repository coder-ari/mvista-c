/**
 * @file    vehicle_state.c
 * @brief   Vehicle simulation task, vehicle state task, telltale manager task.
 *
 * Data flow:
 *   comm task --(veh_cmd_q)--> vehicle state task --(sim_cmd_q)--> simulation task
 *   simulation task --(sim_out_q, overwrite)--> vehicle state task
 *   vehicle state task --> shared state (mutex) <-- telltale manager / comm task
 *   vehicle_adc task --(vs_set_adc_measurements, mutex)--> battery_mv, fuel_pm in the shared state
 */
#include "vehicle_state.h"
#include "app_config.h"
#include "cdc_comm.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include <string.h>

static SemaphoreHandle_t s_mutex;
static QueueHandle_t     s_sim_out_q;   /* length 1, xQueueOverwrite */
static QueueHandle_t     s_sim_cmd_q;
static QueueHandle_t     s_veh_cmd_q;
static cdc_vehicle_state_t s_state;
static uint8_t s_ind_override = 3u;     /* 0 off,1 left,2 right,3 auto */
static uint8_t s_haz_override = 2u;     /* 0 off,1 on,2 auto            */

void vs_init(void)
{
    cdc_sim_t tmp;
    s_mutex     = xSemaphoreCreateMutex();
    s_sim_out_q = xQueueCreate(1, sizeof(cdc_sim_out_t));
    s_sim_cmd_q = xQueueCreate(8, sizeof(cdc_command_t));
    s_veh_cmd_q = xQueueCreate(8, sizeof(cdc_command_t));
    configASSERT(s_mutex && s_sim_out_q && s_sim_cmd_q && s_veh_cmd_q);

    memset(&s_state, 0, sizeof(s_state));
    cdc_sim_init(&tmp);
    s_state.speed_dkmh   = tmp.out.speed_dkmh;
    s_state.rpm          = tmp.out.rpm;
    s_state.coolant_dc   = tmp.out.coolant_dc;
    s_state.coolant_level = tmp.out.coolant_level;
    s_state.gear         = tmp.out.gear;
    s_state.ignition     = tmp.out.ignition;
    /* fuel_pm / battery_mv stay 0 (memset above) until vehicle_adc_init() publishes the first measurement:
     * ADC is the only source of these two values, the simulated ones are never copied into the state. */
    s_state.sim_running  = tmp.out.running;
    s_state.scenario     = tmp.out.scenario;
}

void vs_get(cdc_vehicle_state_t *out)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *out = s_state;
    xSemaphoreGive(s_mutex);
}

bool vs_post_command(const cdc_command_t *cmd)
{
    return xQueueSend(s_veh_cmd_q, cmd, 0) == pdTRUE;
}

void vs_set_adc_measurements(uint16_t battery_mv, uint16_t fuel_pm)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_state.battery_mv = battery_mv;
    s_state.fuel_pm    = fuel_pm;
    xSemaphoreGive(s_mutex);
}

bool vs_set_telltales(uint32_t telltales, uint32_t warnings, uint8_t blink_phase)
{
    bool changed;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    changed = (s_state.telltale_bitmap != telltales) || (s_state.warning_bitmap != warnings);
    if (changed) { s_state.telltale_changes++; }
    s_state.telltale_bitmap = telltales;
    s_state.warning_bitmap  = warnings;
    s_state.blink_phase     = blink_phase;
    xSemaphoreGive(s_mutex);
    return changed;
}

/* ------------------------------------------------------------------------- */
/* Simulation task (priority 6): fixed 10 ms step, owns the cdc_sim_t object  */
/* ------------------------------------------------------------------------- */
void vehicle_sim_task(void *arg)
{
    cdc_sim_t sim;
    cdc_command_t cmd;
    TickType_t last = xTaskGetTickCount();
    (void)arg;

    cdc_sim_init(&sim);
    for (;;) {
        while (xQueueReceive(s_sim_cmd_q, &cmd, 0) == pdTRUE) {
            switch (cmd.cmd) {
            case CDC_CMD_START_SIMULATION: cdc_sim_start(&sim); break;
            case CDC_CMD_STOP_SIMULATION:  cdc_sim_stop(&sim);  break;
            case CDC_CMD_SET_SCENARIO:     (void)cdc_sim_set_scenario(&sim, cmd.arg0); break;
            case CDC_CMD_SET_SPEED_TARGET: (void)cdc_sim_set_speed_target(&sim, cmd.arg1); break;
            default: break;
            }
        }
        cdc_sim_step(&sim);
        (void)xQueueOverwrite(s_sim_out_q, cdc_sim_get_out(&sim));
        vTaskDelayUntil(&last, pdMS_TO_TICKS(SIM_PERIOD_MS));
    }
}

/* ------------------------------------------------------------------------- */
/* Vehicle state task (priority 5): merges simulation output + HMI overrides  */
/* ------------------------------------------------------------------------- */
static void handle_veh_command(const cdc_command_t *cmd)
{
    switch (cmd->cmd) {
    case CDC_CMD_START_SIMULATION:
    case CDC_CMD_STOP_SIMULATION:
    case CDC_CMD_SET_SCENARIO:
    case CDC_CMD_SET_SPEED_TARGET:
        if (xQueueSend(s_sim_cmd_q, cmd, 0) != pdTRUE) { /* queue full: command dropped, counted by comm via BUSY next time */ }
        if (cmd->cmd == CDC_CMD_SET_SCENARIO) { s_ind_override = 3u; s_haz_override = 2u; }
        break;
    case CDC_CMD_SET_INDICATOR_MODE: s_ind_override = cmd->arg0; break;
    case CDC_CMD_SET_HAZARD_MODE:    s_haz_override = cmd->arg0; break;
    default: break;
    }
}

void vehicle_state_task(void *arg)
{
    cdc_sim_out_t o;
    cdc_command_t cmd;
    (void)arg;

    for (;;) {
        bool have = (xQueueReceive(s_sim_out_q, &o, pdMS_TO_TICKS(20)) == pdTRUE);
        while (xQueueReceive(s_veh_cmd_q, &cmd, 0) == pdTRUE) {
            handle_veh_command(&cmd);
        }
        if (!have) { continue; }

        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_state.speed_dkmh    = o.speed_dkmh;
        s_state.rpm           = o.rpm;
        s_state.coolant_dc    = o.coolant_dc;
        s_state.coolant_level = o.coolant_level;
        s_state.gear          = o.gear;
        s_state.ignition      = o.ignition;
        /* fuel_pm and battery_mv are intentionally NOT copied from the simulation: they come only from
         * vs_set_adc_measurements() (onboard ADC). The simulation keeps computing them internally. */
        s_state.sim_running   = o.running;
        s_state.scenario      = o.scenario;
        s_state.sim_time_ms   = o.sim_time_ms;
        s_state.indicator     = (s_ind_override == 3u) ? o.indicator_req : s_ind_override;
        s_state.hazard        = (s_haz_override == 2u) ? o.hazard_req    : s_haz_override;
        s_state.high_beam     = o.high_beam;
        s_state.abs_fault     = o.abs_fault;
        s_state.oil_fault     = o.oil_fault;
        s_state.seatbelt_fault = o.seatbelt_fault;
        xSemaphoreGive(s_mutex);
    }
}

/* ------------------------------------------------------------------------- */
/* Telltale manager (priority 5): blinking (500 ms ON / 500 ms OFF), warnings */
/* ------------------------------------------------------------------------- */
void telltale_task(void *arg)
{
    cdc_vehicle_state_t st;
    uint32_t warn = 0;
    bool flasher_was_active = false;
    TickType_t epoch = 0;
    TickType_t last = xTaskGetTickCount();
    (void)arg;

    for (;;) {
        TickType_t now = xTaskGetTickCount();
        bool flasher_active, on;
        uint32_t tt;

        vs_get(&st);

        /* warning conditions with hysteresis */
        if (st.fuel_pm < LOW_FUEL_SET_PM)            { warn |= CDC_WARN_LOW_FUEL; }
        else if (st.fuel_pm > LOW_FUEL_CLR_PM)       { warn &= ~CDC_WARN_LOW_FUEL; }
        if (st.coolant_dc > OVERHEAT_SET_DC)         { warn |= CDC_WARN_OVERHEAT; }
        else if (st.coolant_dc < OVERHEAT_CLR_DC)    { warn &= ~CDC_WARN_OVERHEAT; }
        if (st.battery_mv < BATTERY_LOW_SET_MV)      { warn |= CDC_WARN_BATTERY; }
        else if (st.battery_mv > BATTERY_LOW_CLR_MV) { warn &= ~CDC_WARN_BATTERY; }
        if (st.coolant_level < COOLANT_LVL_SET_PCT)  { warn |= CDC_WARN_COOLANT_LEVEL; }
        else if (st.coolant_level > COOLANT_LVL_CLR_PCT) { warn &= ~CDC_WARN_COOLANT_LEVEL; }
        if (st.abs_fault)      { warn |= CDC_WARN_ABS; }      else { warn &= ~CDC_WARN_ABS; }
        if (st.oil_fault)      { warn |= CDC_WARN_OIL; }      else { warn &= ~CDC_WARN_OIL; }
        if (st.seatbelt_fault) { warn |= CDC_WARN_SEATBELT; } else { warn &= ~CDC_WARN_SEATBELT; }

        /* flasher: phase restarts (ON first) whenever the flasher becomes active */
        flasher_active = (st.hazard != 0u) || (st.indicator != 0u);
        if (flasher_active && !flasher_was_active) { epoch = now; }
        flasher_was_active = flasher_active;
        on = flasher_active && ((((uint32_t)(now - epoch)) / BLINK_HALF_PERIOD_MS) % 2u == 0u);

        tt = 0;
        if (on && (st.hazard || st.indicator == 1u)) { tt |= CDC_TT_LEFT; }
        if (on && (st.hazard || st.indicator == 2u)) { tt |= CDC_TT_RIGHT; }
        if (st.hazard)    { tt |= CDC_TT_HAZARD; }
        if (st.high_beam) { tt |= CDC_TT_HIGH_BEAM; }
        if (warn & CDC_WARN_LOW_FUEL)      { tt |= CDC_TT_LOW_FUEL; }
        if (warn & CDC_WARN_OVERHEAT)      { tt |= CDC_TT_OVERHEAT; }
        if (warn & CDC_WARN_ABS)           { tt |= CDC_TT_ABS; }
        if (warn & CDC_WARN_BATTERY)       { tt |= CDC_TT_BATTERY; }
        if (warn & CDC_WARN_OIL)           { tt |= CDC_TT_OIL; }
        if (warn & CDC_WARN_SEATBELT)      { tt |= CDC_TT_SEATBELT; }
        if (warn & CDC_WARN_COOLANT_LEVEL) { tt |= CDC_TT_COOLANT_LEVEL; }

        if (vs_set_telltales(tt, warn, on ? 1u : 0u)) {
            cdc_comm_request_extra(CDC_MSG_TELLTALE_STATUS);
        }
        vTaskDelayUntil(&last, pdMS_TO_TICKS(TELLTALE_PERIOD_MS));
    }
}

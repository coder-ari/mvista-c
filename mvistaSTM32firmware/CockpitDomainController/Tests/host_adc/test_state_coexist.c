/* Host integration test: the REAL App/Src/vehicle_state.c + cdc_sim.c (sim task, state task, telltale task) running in
 * threads against a tiny FreeRTOS stub (real-time ms ticks). ADC values are injected through the REAL
 * vs_set_adc_measurements(). Verifies the handout's "simulation coexistence" and warning/hysteresis requirements.
 * NOT a hardware test. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "vehicle_state.h"
#include "cdc_comm.h"

/* ---------- FreeRTOS stub ---------- */
struct hq { pthread_mutex_t m; pthread_cond_t c; unsigned n, size, head, count; uint8_t *buf; };
struct hm { pthread_mutex_t m; };
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + t.tv_nsec / 1000000u; }
TickType_t xTaskGetTickCount(void) { return (TickType_t)now_ms(); }
void vTaskDelayUntil(TickType_t *prev, TickType_t inc)
{
    *prev += inc; int64_t d = (int64_t)(int32_t)(*prev - xTaskGetTickCount());
    if (d > 0) usleep((useconds_t)d * 1000u);
}
QueueHandle_t xQueueCreate(unsigned n, unsigned size)
{
    QueueHandle_t q = calloc(1, sizeof *q); q->n = n; q->size = size; q->buf = calloc(n, size);
    pthread_mutex_init(&q->m, NULL); pthread_cond_init(&q->c, NULL); return q;
}
BaseType_t xQueueReceive(QueueHandle_t q, void *b, TickType_t ticks)
{
    struct timespec dl; clock_gettime(CLOCK_REALTIME, &dl);
    dl.tv_nsec += (long)(ticks % 1000u) * 1000000L; dl.tv_sec += ticks / 1000u + dl.tv_nsec / 1000000000L; dl.tv_nsec %= 1000000000L;
    pthread_mutex_lock(&q->m);
    while (q->count == 0) { if (ticks == 0 || pthread_cond_timedwait(&q->c, &q->m, &dl) != 0) { if (q->count == 0) { pthread_mutex_unlock(&q->m); return pdFALSE; } } }
    memcpy(b, q->buf + (size_t)q->head * q->size, q->size); q->head = (q->head + 1) % q->n; q->count--;
    pthread_mutex_unlock(&q->m); return pdTRUE;
}
static BaseType_t qput(QueueHandle_t q, const void *it, int ow)
{
    pthread_mutex_lock(&q->m);
    if (q->count == q->n) { if (!ow) { pthread_mutex_unlock(&q->m); return pdFALSE; } q->head = (q->head + 1) % q->n; q->count--; }
    memcpy(q->buf + (size_t)((q->head + q->count) % q->n) * q->size, it, q->size); q->count++;
    pthread_cond_signal(&q->c); pthread_mutex_unlock(&q->m); return pdTRUE;
}
BaseType_t xQueueSend(QueueHandle_t q, const void *it, TickType_t t) { (void)t; return qput(q, it, 0); }
BaseType_t xQueueOverwrite(QueueHandle_t q, const void *it) { return qput(q, it, 1); }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { SemaphoreHandle_t s = calloc(1, sizeof *s); pthread_mutex_init(&s->m, NULL); return s; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t) { (void)t; pthread_mutex_lock(&s->m); return pdTRUE; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { pthread_mutex_unlock(&s->m); return pdTRUE; }
void cdc_comm_request_extra(uint8_t t) { (void)t; }

/* ---------- test ---------- */
static int fails;
#define CHECK(c) do { if (!(c)) { printf("  FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static void *run(void *a) { ((void (*)(void *))a)(NULL); return NULL; }
static void settle(unsigned ms) { usleep(ms * 1000u); }

static void phase_scenario(uint8_t scn, const char *name)
{
    cdc_command_t c = { CDC_CMD_SET_SCENARIO, scn, 0, 0 };
    uint16_t spd_min = 0xFFFF, spd_max = 0, rpm_max = 0; int mismatches = 0, samples = 0;
    uint16_t inj_b = 0, inj_f = 0;
    CHECK(vs_post_command(&c));
    for (int i = 0; i < 160; i++) {                 /* 160 x 5 ms = 0.8 s */
        cdc_vehicle_state_t st;
        if (i % 4 == 0) {                           /* new ADC value every 20 ms, like the real task */
            inj_b = (uint16_t)((i * 997u) % 16001u); inj_f = (uint16_t)((i * 313u) % 1001u);
            vs_set_adc_measurements(inj_b, inj_f);
        }
        vs_get(&st); samples++;
        if (st.battery_mv != inj_b || st.fuel_pm != inj_f) mismatches++;
        if (st.speed_dkmh < spd_min) spd_min = st.speed_dkmh;
        if (st.speed_dkmh > spd_max) spd_max = st.speed_dkmh;
        if (st.rpm > rpm_max) rpm_max = st.rpm;
        if (i >= 20) { CHECK(st.scenario == scn); }   /* command needs sim step + state task to propagate */
        usleep(5000);
    }
    printf("  %-9s: %d samples, ADC mismatches=%d, speed %u..%u dkmh, rpm max %u\n", name, samples, mismatches, spd_min, spd_max, rpm_max);
    CHECK(mismatches == 0);
    CHECK(spd_max > spd_min || scn == CDC_SCN_WARNINGS);   /* simulation still moves */
    CHECK(rpm_max >= 800);
}

static uint32_t warn_after(uint16_t b, uint16_t f)
{
    cdc_vehicle_state_t st; vs_set_adc_measurements(b, f); settle(40); vs_get(&st); return st.warning_bitmap;
}

int main(void)
{
    pthread_t t[3]; cdc_vehicle_state_t st;
    vs_init();
    vs_get(&st);
    CHECK(st.battery_mv == 0 && st.fuel_pm == 0);          /* not seeded from the simulation */
    pthread_create(&t[0], NULL, run, (void *)vehicle_sim_task);
    pthread_create(&t[1], NULL, run, (void *)vehicle_state_task);
    pthread_create(&t[2], NULL, run, (void *)telltale_task);

    settle(300);                                           /* sim + state task have run ~30 steps with NO adc data yet */
    vs_get(&st);
    CHECK(st.battery_mv == 0 && st.fuel_pm == 0);          /* sim values never leak into the state */
    CHECK(st.speed_dkmh != 0 || st.rpm >= 800);            /* ... while the rest of the sim is alive */

    printf("Test 6 - simulation coexistence (ADC value changes every 20 ms, scenarios switched live)\n");
    phase_scenario(CDC_SCN_CITY,     "CITY");
    phase_scenario(CDC_SCN_HIGHWAY,  "HIGHWAY");
    phase_scenario(CDC_SCN_WARNINGS, "WARNINGS");
    phase_scenario(CDC_SCN_CITY,     "CITY(2)");

    printf("Tests 1-4 - warnings follow the ADC values (hysteresis preserved)\n");
    phase_scenario(CDC_SCN_CITY, "CITY(3)");
    {   const uint32_t LF = CDC_WARN_LOW_FUEL, BT = CDC_WARN_BATTERY;
        CHECK((warn_after(0, 0)         & (LF | BT)) == (LF | BT));   /* Test 1: minimum  */
        CHECK((warn_after(16000, 1000)  & (LF | BT)) == 0);            /* Test 2: maximum  */
        CHECK((warn_after(16000, 149)   & LF) != 0);                   /* Test 3: < 15 %   */
        CHECK((warn_after(16000, 170)   & LF) != 0);                   /*   inside hysteresis band: stays on */
        CHECK((warn_after(16000, 181)   & LF) == 0);                   /*   > 18 %: clears */
        CHECK((warn_after(11799, 1000)  & BT) != 0);                   /* Test 4: < 11.8 V */
        CHECK((warn_after(12100, 1000)  & BT) != 0);                   /*   inside band: stays on */
        CHECK((warn_after(12201, 1000)  & BT) == 0);                   /*   > 12.2 V: clears */
    }
    printf(fails ? "RESULT: FAIL (%d)\n" : "RESULT: PASS\n", fails);
    return fails != 0;
}

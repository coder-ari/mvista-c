/**
 * @file    cdc_diag.c
 * @brief   Diagnostics task (priority 3) and heartbeat task (priority 1).
 */
#include "cdc_diag.h"
#include "cdc_comm.h"
#include "cdc_protocol.h"
#include "app_config.h"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"

#define MAX_MONITORED 8u

static TaskHandle_t s_tasks[MAX_MONITORED];
static uint8_t      s_ntasks;
static uint32_t     s_free_heap;
static uint16_t     s_min_stack = 0xFFFFu;
static uint16_t     s_flags;

#define DIAG_FLAG_LOW_STACK (1u << 1)   /* < 64 words left on some task */
#define DIAG_FLAG_LOW_HEAP  (1u << 2)   /* < 2 KB FreeRTOS heap left    */

void diag_register_task(void *handle)
{
    if (s_ntasks < MAX_MONITORED) { s_tasks[s_ntasks++] = (TaskHandle_t)handle; }
}

void diag_get_cached(uint32_t *free_heap, uint16_t *min_stack_words, uint16_t *flags)
{
    taskENTER_CRITICAL();
    *free_heap = s_free_heap;
    *min_stack_words = s_min_stack;
    *flags = s_flags;
    taskEXIT_CRITICAL();
}

void diagnostics_task(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    (void)arg;
    for (;;) {
        uint16_t min_stack = 0xFFFFu;
        uint16_t flags = 0;
        uint32_t heap = (uint32_t)xPortGetFreeHeapSize();
        for (uint8_t i = 0; i < s_ntasks; i++) {
            UBaseType_t hw = uxTaskGetStackHighWaterMark(s_tasks[i]);
            if (hw < min_stack) { min_stack = (uint16_t)hw; }
        }
        if (min_stack < 64u)  { flags |= DIAG_FLAG_LOW_STACK; }
        if (heap < 2048u)     { flags |= DIAG_FLAG_LOW_HEAP; }
        taskENTER_CRITICAL();
        s_free_heap = heap; s_min_stack = min_stack; s_flags = flags;
        taskEXIT_CRITICAL();

        cdc_comm_request_extra(CDC_MSG_DIAGNOSTIC_STATUS);   /* 1 Hz DIAGNOSTIC_STATUS frame */
        vTaskDelayUntil(&last, pdMS_TO_TICKS(DIAG_PERIOD_MS));
    }
}

/* LED: 1 Hz when the host is connected, 5 Hz while no host is polling. */
void heartbeat_task(void *arg)
{
    (void)arg;
    for (;;) {
        cdc_comm_stats_t st;
        cdc_comm_get_stats(&st);
        HAL_GPIO_TogglePin(HEARTBEAT_GPIO_Port, HEARTBEAT_Pin);
        vTaskDelay(pdMS_TO_TICKS(st.host_connected ? 500u : 100u));
    }
}

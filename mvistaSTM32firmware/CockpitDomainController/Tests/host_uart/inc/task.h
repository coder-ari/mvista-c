#pragma once   /* host-simulation stub, NOT FreeRTOS */
#include "FreeRTOS.h"
typedef enum { eSetBits = 2 } eNotifyAction;
TickType_t xTaskGetTickCount(void);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
BaseType_t xTaskNotifyFromISR(TaskHandle_t t, uint32_t v, eNotifyAction a, BaseType_t *w);
BaseType_t xTaskNotify(TaskHandle_t t, uint32_t v, eNotifyAction a);
BaseType_t xTaskNotifyWait(uint32_t en, uint32_t ex, uint32_t *v, TickType_t to);
#define portYIELD_FROM_ISR(x) ((void)(x))
extern int sim_crit_depth;
#define taskENTER_CRITICAL() (sim_crit_depth++)
#define taskEXIT_CRITICAL() (sim_crit_depth--)
#define taskENTER_CRITICAL_FROM_ISR() ((UBaseType_t)(sim_crit_depth++))
#define taskEXIT_CRITICAL_FROM_ISR(x) do { (void)(x); sim_crit_depth--; } while (0)

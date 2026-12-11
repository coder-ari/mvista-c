#pragma once   /* host-test stub, NOT FreeRTOS: just enough for App/Src/vehicle_state.c */
#include <stdint.h>
#include <stddef.h>
#include <assert.h>
typedef long BaseType_t; typedef unsigned long UBaseType_t; typedef uint32_t TickType_t; typedef void *TaskHandle_t;
#define pdFALSE 0
#define pdTRUE 1
#define pdPASS 1
#define pdMS_TO_TICKS(x) ((TickType_t)(x))
#define portMAX_DELAY 0xFFFFFFFFu
#define configASSERT(x) assert(x)

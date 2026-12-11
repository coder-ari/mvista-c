#pragma once   /* host-simulation stub, NOT FreeRTOS */
#include <stdint.h>
#include <stddef.h>
typedef long BaseType_t; typedef unsigned long UBaseType_t; typedef uint32_t TickType_t; typedef void *TaskHandle_t;
#define pdFALSE 0
#define pdTRUE 1
#define pdPASS 1
#define pdMS_TO_TICKS(x) ((TickType_t)(x))
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY 5

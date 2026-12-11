#pragma once
#include "FreeRTOS.h"
typedef struct hq *QueueHandle_t;
QueueHandle_t xQueueCreate(unsigned n, unsigned size);
BaseType_t xQueueReceive(QueueHandle_t q, void *buf, TickType_t ticks);
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t ticks);
BaseType_t xQueueOverwrite(QueueHandle_t q, const void *item);

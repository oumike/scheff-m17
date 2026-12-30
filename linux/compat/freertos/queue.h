#pragma once

#include "FreeRTOS.h"

typedef struct m17_queue *QueueHandle_t;

#ifdef __cplusplus
extern "C" {
#endif
// A fixed-size FIFO of `item_size`-byte items, copied in and out.
QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size);
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
void vQueueDelete(QueueHandle_t q);
#ifdef __cplusplus
}
#endif

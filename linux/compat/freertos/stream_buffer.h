#pragma once

#include "FreeRTOS.h"

typedef struct m17_stream *StreamBufferHandle_t;

#ifdef __cplusplus
extern "C" {
#endif
// A byte ring: sends copy what fits, receives return once at least
// `trigger` bytes (or anything, at the timeout) are there.
StreamBufferHandle_t xStreamBufferCreate(size_t size, size_t trigger);
size_t xStreamBufferSend(StreamBufferHandle_t s, const void *data, size_t len, TickType_t wait);
size_t xStreamBufferReceive(StreamBufferHandle_t s, void *out, size_t len, TickType_t wait);
size_t xStreamBufferBytesAvailable(StreamBufferHandle_t s);
void vStreamBufferDelete(StreamBufferHandle_t s);
#ifdef __cplusplus
}
#endif

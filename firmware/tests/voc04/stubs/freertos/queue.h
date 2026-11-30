#pragma once
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
typedef struct {size_t length, size, count; unsigned char data[4096];} *QueueHandle_t;
static inline QueueHandle_t xQueueCreate(size_t length, size_t size) {
    QueueHandle_t q = calloc(1, sizeof(*q));
    if (q) {q->length = length; q->size = size;}
    return q;
}
static inline int xQueueSend(QueueHandle_t q, const void *data, TickType_t wait) {
    (void)wait;
    if (!q || q->count == q->length) return 0;
    memcpy(q->data + q->size * q->count++, data, q->size);
    return pdTRUE;
}
static inline int xQueueReceive(QueueHandle_t q, void *out, TickType_t wait) {
    (void)wait;
    if (!q || !q->count) return 0;
    memcpy(out, q->data, q->size);
    memmove(q->data, q->data + q->size, --q->count * q->size);
    return pdTRUE;
}
static inline int xQueueOverwrite(QueueHandle_t q, const void *data) {
    q->count = 0; return xQueueSend(q, data, 0);
}
static inline void vQueueDelete(QueueHandle_t q) {free(q);}

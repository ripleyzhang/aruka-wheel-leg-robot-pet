#pragma once
#include "FreeRTOS.h"
typedef void *TaskHandle_t;
static inline TickType_t xTaskGetTickCount(void) {return test_ticks;}
static inline void vTaskDelay(TickType_t delay) {test_ticks += delay;}
static inline void vTaskDelete(void *task) {(void)task;}
static inline int xTaskCreate(void (*fn)(void *), const char *name, int stack,
                               void *arg, int priority, void *handle) {
    (void)fn; (void)name; (void)stack; (void)arg; (void)priority; (void)handle;
    return pdPASS;
}

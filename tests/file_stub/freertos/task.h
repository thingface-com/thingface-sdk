/* Stub for tests/test_file_send.c: the tick count is the test's clock, in ms. */
#ifndef TEST_STUB_TASK_H
#define TEST_STUB_TASK_H
#include "freertos/FreeRTOS.h"
TickType_t xTaskGetTickCount(void);
void vTaskDelay(TickType_t ticks);
#endif

/* Stub for tests/test_file_send.c: a semaphore is a flag; taking one that is not given fails at once, after moving the
 * clock by the wait (a request the test's cloud never answers). */
#ifndef TEST_STUB_SEMPHR_H
#define TEST_STUB_SEMPHR_H
#include "freertos/FreeRTOS.h"
typedef struct test_sem *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
void vSemaphoreDelete(SemaphoreHandle_t s);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
#endif

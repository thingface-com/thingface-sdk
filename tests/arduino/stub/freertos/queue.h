/* Stub of the FreeRTOS queues of the Arduino core (tests/arduino, F2 T12.1): only declared, for compiling the
 * examples' sketches on the PC. */
#ifndef FREERTOS_QUEUE_H_STUB
#define FREERTOS_QUEUE_H_STUB
#include "freertos/FreeRTOS.h"
typedef struct QueueStub *QueueHandle_t;
QueueHandle_t xQueueCreate(uint32_t length, uint32_t item_size);
BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait);
#endif

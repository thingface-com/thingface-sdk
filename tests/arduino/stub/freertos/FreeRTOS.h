/* Stub of the FreeRTOS of the Arduino core (tests/arduino, F2 T12.1): only declared, for compiling the examples'
 * sketches on the PC (arduino/examples/Ola, Formulario, Painel); nothing calls it. */
#ifndef FREERTOS_H_STUB
#define FREERTOS_H_STUB
#include <stdint.h>
typedef uint32_t TickType_t;
typedef long BaseType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS pdTRUE
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#endif

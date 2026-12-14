/* Stub of the Arduino core's Arduino.h for running the Arduino layer on the PC (tests/arduino, F2 T11.1): the serial,
 * which test_arduino.cpp defines and reads back, and what DevUI.cpp takes from the ESP-IDF through it. */
#ifndef ARDUINO_H
#define ARDUINO_H
#include <stdint.h>
#include <string>

#include "esp_err.h"

#if defined(__GNUC__)
#define STUB_PRINTF(f, a) __attribute__((format(printf, f, a)))
#else
#define STUB_PRINTF(f, a)
#endif

class SerialStub {
public:
    void begin(unsigned long baud);
    operator bool() const; /* as HardwareSerial: whether begin installed the driver */
    int printf(const char *fmt, ...) STUB_PRINTF(2, 3);
    std::string out;
    unsigned long baud = 0;
    int begins = 0;
};
extern SerialStub Serial;

const char *esp_err_to_name(esp_err_t code);

/* Only declared, for compiling the examples' sketches on the PC (arduino/examples/Ola, Formulario, Painel; F2
 * T12.1): the core 3.3's signatures. */
unsigned long millis();
float temperatureRead();
class EspStub {
public:
    uint32_t getFreeHeap();
    uint32_t getMinFreeHeap();
};
extern EspStub ESP;
#endif

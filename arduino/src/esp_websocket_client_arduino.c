/* esp_websocket_client 1.8.0 (arduino/third_party, unmodified, NOTICE), the transport of the ESP-IDF port, compiled
 * only where that port is: tools/pack_arduino.py copies it as esp_websocket_client/esp_websocket_client.c.inc, so the
 * Arduino builder, which compiles every source under src/, never builds it for the ESP8266, whose core has no ESP-IDF
 * (its port, devui_esp8266.cpp, has a WebSocket of its own). */

#if !defined(ARDUINO_ARCH_ESP8266)
#include "esp_websocket_client/esp_websocket_client.c.inc"
#else
typedef int devui_esp_websocket_client_not_here; /* a translation unit may not be empty (C99) */
#endif

#ifndef DEVUI_COMPAT_ESP_ERR_H
#define DEVUI_COMPAT_ESP_ERR_H

/* devui.h names its errors by the ESP-IDF's esp_err_t (devui.h, the frozen v1 API). The ESP8266's Arduino core has no
 * esp_err.h: there, this file gives the type, the codes devui.h uses (the ESP-IDF's values, so a sketch reads the same
 * numbers on both chips) and esp_err_to_name. On every other target it is only the ESP-IDF's own header.
 * tools/pack_arduino.py puts it in src/devui/, beside devui.h, which includes it as "esp_err.h": that is where the
 * compiler looks first, so the core's esp_err.h of the ESP32 is reached through the #include <> below, never shadowed. */

#if defined(ARDUINO_ARCH_ESP8266)
#include <stdint.h>

typedef int esp_err_t;

#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_INVALID_RESPONSE 0x108
#define ESP_ERR_INVALID_CRC 0x109

#ifdef __cplusplus
extern "C" {
#endif
/* The code's name, as the ESP-IDF's ("ESP_ERR_NO_MEM"), or "UNKNOWN ERROR"; the SDK's own (DEVUI_ERR_*) too. The text
 * lives in a buffer of the SDK until the next call (the names are kept in the flash). */
const char *esp_err_to_name(esp_err_t code);
#ifdef __cplusplus
}
#endif
#else
#include <esp_err.h>
#endif

#endif /* DEVUI_COMPAT_ESP_ERR_H */

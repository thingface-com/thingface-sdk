/* devui_wifi on the Arduino-ESP32 (proposal 2026-12-17-wifi-pelo-celular of the hub): the ESP-IDF component's three
 * sources (ports/esp-idf/devui_wifi: devui_wifi.c, wifi_setup_core.c and the page, wifi_setup_page.c), compiled
 * unchanged inside the core 3.3, whose libraries are the ESP-IDF 5.5's (esp_wifi, esp_netif with the DHCP option 114,
 * esp_http_server, lwIP's sockets). tools/pack_arduino.py copies them into devui/, each one as .c.inc, as
 * devui_file_arduino.c does with the upload; this wrapper gives what the component's Kconfig gives on ESP-IDF.
 *
 * The core links these objects only when a sketch calls devui_wifi_setup_start (DevUIWifi.begin): a sketch without
 * DevUIWifi is as it was, to the byte (docs/wifi-pelo-celular.md, measured). */

#if !defined(ARDUINO_ARCH_ESP8266) /* the ESP8266 has no memory for the access point and the page beside the SDK */
#include "soc/soc_caps.h"
#endif

/* only where the chip has its own Wi-Fi: a P4 (Wi-Fi through a companion chip) builds every sketch without it */
#if !defined(ARDUINO_ARCH_ESP8266) && SOC_WIFI_SUPPORTED

#include "devui_arduino.h"
/* the module's lines (the board's network opened, the network tested, the heap once it gave an IP) only with
 * -DDEVUI_ARDUINO_LOG_LEVEL=3 and esp_log_level_set("devui_wifi", ESP_LOG_INFO): the core's level is ERROR */
#ifdef DEVUI_ARDUINO_LOG_LEVEL
#define LOG_LOCAL_LEVEL DEVUI_ARDUINO_LOG_LEVEL
#endif
#include "sdkconfig.h"

#ifndef CONFIG_DEVUI_WIFI_TASK_STACK
#define CONFIG_DEVUI_WIFI_TASK_STACK 4096
#endif
#ifndef CONFIG_DEVUI_WIFI_HTTP_STACK
#define CONFIG_DEVUI_WIFI_HTTP_STACK 4096
#endif

#include "devui/devui_wifi.c.inc"
#include "devui/wifi_setup_core.c.inc"
#include "devui/wifi_setup_page.c.inc"

#endif /* !ARDUINO_ARCH_ESP8266 && SOC_WIFI_SUPPORTED */

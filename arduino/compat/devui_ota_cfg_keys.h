/* The Arduino library's stand-in for the header the ESP-IDF component's CMakeLists.txt writes from
 * CONFIG_DEVUI_OTA_KEY_1..4 (ports/esp-idf/devui_ota): the core 3.3 brings no sdkconfig of the sketch, so no ring comes
 * from the configuration, and devui_ota_begin needs keys (DevUIOta.begin takes the portal's hex). tools/pack_arduino.py
 * puts it in src/devui/, beside devui_ota_esp.c.inc. */
#include <stdint.h>
#define DEVUI_OTA_CFG_N_KEYS 0u
static const uint8_t devui_ota_cfg_keys[1][32] = {{0}};

/* Stub of the ESP-IDF's nvs_flash.h (tests/arduino): DevUI.cpp initializes the partition `devui` before it looks for
 * the key there, as the port does in devui_start. */
#ifndef NVS_FLASH_H
#define NVS_FLASH_H

#include "nvs.h"

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t nvs_flash_init_partition(const char *partition_label);
#ifdef __cplusplus
}
#endif
#endif

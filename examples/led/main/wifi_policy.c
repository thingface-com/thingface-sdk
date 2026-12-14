/* The example's Wi-Fi decisions (wifi_policy.h): no ESP-IDF here, the PC tests them. */

#include "wifi_policy.h"

#include <stddef.h>

wifi_src_t wifi_policy_source(const char *menuconfig_ssid, const uint8_t *stored_ssid)
{
    if (menuconfig_ssid != NULL && menuconfig_ssid[0] != '\0') {
        return WIFI_SRC_MENUCONFIG;
    }
    if (stored_ssid != NULL && stored_ssid[0] != 0u) {
        return WIFI_SRC_STORED;
    }
    return WIFI_SRC_NONE;
}

uint32_t wifi_policy_retry_ms(uint32_t failures, uint32_t rnd)
{
    uint32_t top = WIFI_RETRY_MAX_MS;
    uint32_t half;
    if (failures < 15u) { /* 1000 << 15 is past the ceiling already; the guard keeps the shift defined */
        uint32_t t = WIFI_RETRY_FIRST_MS << failures;
        top = t < WIFI_RETRY_MAX_MS ? t : WIFI_RETRY_MAX_MS;
    }
    half = top / 2u;
    return half + rnd % (top - half + 1u);
}

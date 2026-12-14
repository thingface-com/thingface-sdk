/* The example's Wi-Fi decisions, with no ESP-IDF header, so the PC tests them (tests/test_wifi_policy.c): which
 * network to join at boot, and how long to wait before joining again after the network drops. wifi.c applies them. */
#ifndef WIFI_POLICY_H
#define WIFI_POLICY_H

#include <stdint.h>

typedef enum {
    WIFI_SRC_NONE,       /* neither: the radio starts (the key needs it) and waits for Improv */
    WIFI_SRC_MENUCONFIG, /* the SSID of the menuconfig (sdkconfig.local), written over what the NVS had */
    WIFI_SRC_STORED,     /* the one the Wi-Fi driver kept in the NVS (Improv's), left as it is */
} wifi_src_t;

/* The menuconfig wins when it has an SSID; with none, the one stored in the NVS (stored_ssid: its first byte is enough,
 * an SSID is not a C string). An empty menuconfig must never erase what Improv stored. */
wifi_src_t wifi_policy_source(const char *menuconfig_ssid, const uint8_t *stored_ssid);

#define WIFI_RETRY_FIRST_MS 1000u /* the top of the first wait */
#define WIFI_RETRY_MAX_MS 30000u  /* the top of every later wait */

/* The wait before the attempt that follows `failures` failed ones in a row (0 after a drop from a working connection):
 * a top that doubles from WIFI_RETRY_FIRST_MS to WIFI_RETRY_MAX_MS, and a value drawn from its upper half by `rnd`, so
 * the boards of a house that lost its router do not all join again at the same instant. */
uint32_t wifi_policy_retry_ms(uint32_t failures, uint32_t rnd);

#endif /* WIFI_POLICY_H */

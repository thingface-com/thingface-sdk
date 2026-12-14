/* The core of Improv shared by the serial (improv_serial.c, F1 T2.17) and an app's BLE (the LED example's
 * improv_ble.c, F2 T12.2), in the SDK's devui_improv component since 25/11/2026: the Wi-Fi it is
 * given, the redirect URL (the pairing base of the HELLO_ACK plus the code) and the current pairing code. Each
 * transport frames the packets its own way and calls these. improv_core.c. */
#ifndef IMPROV_CORE_H
#define IMPROV_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui.h"
#include "freertos/FreeRTOS.h"
#include "improv_proto.h"

/* The longest redirect URL kept: PAIR_BASE_URL (up to 128 B, spec §4.1) plus "&c=" and the 8 characters. */
#define DEVUI_IMPROV_URL_MAX 160

/* The error codes both transports share (improv-wifi.com/serial and /ble). */
#define IMPROV_ERR_NONE 0x00
#define IMPROV_ERR_INVALID 0x01
#define IMPROV_ERR_UNKNOWN_CMD 0x02
#define IMPROV_ERR_NO_CONNECT 0x03
#define IMPROV_ERR_NOT_AUTHORIZED 0x04 /* BLE only */

/* One transport's results that wait for the URL. Only the transport's own task touches it. */
typedef struct {
    void (*result)(uint8_t cmd, const char *const *s, int n); /* sends an RPC result: the command and its strings */
    uint8_t pending;          /* bit 1 << command (commands 0 to 7) */
    TickType_t pending_since; /* since when */
    bool asked_here;          /* a code was asked for here (the offline fallback of improv_core_url_poll) */
} improv_link_t;

/* Once, before any transport starts (both call it; the second call does nothing). */
void improv_core_start(void);
/* From the app's event callback: the code, its URL and its time left (PAIR_CODE), dropped once paired. */
void improv_core_on_event(const devui_event_t *ev);
/* From the app: devui_pair_begin answered DEVUI_ERR_HAS_OWNER (the owner of the last HELLO_ACK, kept by the SDK
 * across boots, which DEVUI_EV_PAIRED does not repeat). */
void improv_core_set_owned(bool owned);
/* The owner as the example knows it now (unknown from the boot until the SDK tells). */
improv_owner_t improv_core_owner(void);
/* From improv_ble.c: the window after the boot in which the BLE takes a Wi-Fi with an owner too (decision 28 of
 * 25/10: 2 min, EXAMPLE_IMPROV_BLE_OWNER_WINDOW_S); false without the BLE in the build. */
bool improv_ble_in_window(void);
/* The Wi-Fi has an IP. */
bool improv_core_connected(void);
/* The data of "send Wi-Fi settings" (SSID length, SSID, password length, password): joins that network and waits for
 * an IP up to 20 s. IMPROV_ERR_INVALID (nothing changed), IMPROV_ERR_NOT_AUTHORIZED (ble: past the window after the
 * boot with an owner, or with the owner unknown and the SDK saying it has one; nothing changed), IMPROV_ERR_NO_CONNECT
 * or IMPROV_ERR_NONE (connected). The caller tells its client "provisioning" before, through on_provisioning, once the
 * data is valid and authorized. */
uint8_t improv_core_join(const uint8_t *d, uint8_t len, bool ble, void (*on_provisioning)(void));
/* A result that needs the URL: right away when a code is known, else from improv_core_url_poll. */
void improv_core_url_wait(improv_link_t *l, uint8_t cmd);
/* From the transport's loop (every 20 ms or so): sends the results waiting once they have their URL, or none. */
void improv_core_url_poll(improv_link_t *l);
/* The current pairing code (8 characters of Crockford base32, no hyphen, and a NUL) while the device has no owner,
 * is online, the SDK said the cloud has it (DEVUI_EV_PAIR_CODE_ACCEPTED, on this connection) and it has time left; else
 * "" (an owner, offline, no code yet, a code the cloud does not have yet, or expired). Returns its length, 8 or 0. */
size_t improv_core_code(char out[9]);

#endif /* IMPROV_CORE_H */

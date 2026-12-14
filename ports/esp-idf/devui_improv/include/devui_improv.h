/* devui_improv: Improv Serial (improv-wifi.com/serial, version 1) on the console's serial, an optional component beside
 * devui (25/11/2026; D-C18 of the hub's proposal 2026-11-25-dispositivos-da-comunidade). The board takes the Wi-Fi it is
 * given over the cable and answers with the redirect URL of its pairing code (the base the cloud sent plus the code):
 * what the portal's install of a community project and its "Ler pela USB" ask for, and what ESP Web Tools speaks. An
 * app without it builds and runs as before.
 *
 * Use, after esp_netif_init, the default event loop and esp_wifi_init/esp_wifi_start (station mode):
 *
 *     devui_improv_start(NULL);              // or a callback for the serial's other lines
 *     ...
 *     static void on_event(const devui_event_t *ev, void *arg) { devui_improv_on_event(ev); ... }
 *
 * The Wi-Fi it is given goes to esp_wifi_set_config (the IDF keeps it in its NVS, as any station config); the app's own
 * Wi-Fi code goes on reconnecting as before. The password never reaches the log. */
#ifndef DEVUI_IMPROV_H
#define DEVUI_IMPROV_H

#include <stdbool.h>

#include "devui.h"
#include "improv_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The serial's lines that are not Improv packets (an app's commands on the console), each without its newline. */
typedef void (*devui_improv_line_cb)(const char *line);

/* Takes the console's serial (its driver, with the log through it: a packet never cuts a log line) and starts the task
 * that reads it. Once; a second call does nothing. `lines` may be NULL. */
void devui_improv_start(devui_improv_line_cb lines);

/* From the app's event callback (devui_config_t.on_event): the pairing code and its URL, online and offline, the owner. */
void devui_improv_on_event(const devui_event_t *ev);

/* From the app: devui_pair_begin answered DEVUI_ERR_HAS_OWNER (true), or a code is coming (false). */
void devui_improv_set_owned(bool owned);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_IMPROV_H */

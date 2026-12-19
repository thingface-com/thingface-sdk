#ifndef DEVUI_ESP_NET_H
#define DEVUI_ESP_NET_H

/* The seam between the port and the optional component devui_wifi (the Wi-Fi set up from a phone): with too little
 * memory for the cloud's TLS beside the board's own network, devui_wifi holds the attempts to the cloud while that
 * network closes, and lets them go once it is down (WS_STATE_HANDOFF, docs/wifi-pelo-celular.md). Not the app's API;
 * outside of devui.h, so the frozen v1 API does not change (api/devui-v1.txt). */

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* true: no new attempt to the cloud starts (one already running goes on), for DEVUI_ESP_NET_HOLD_MAX_MS at most;
 * false: the next attempt comes in U[0, 2 s], not before DEVUI_ESP_NET_SETTLE_MS. Any task. */
#define DEVUI_ESP_NET_HOLD_MAX_MS 15000u
#define DEVUI_ESP_NET_SETTLE_MS 1500u /* released: the next attempt not before this, the radio out of AP mode */
void devui_esp_net_hold(bool hold);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_ESP_NET_H */

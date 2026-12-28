#ifndef DEVUI_ESP_FW_H
#define DEVUI_ESP_FW_H

/* The seam between the port and the optional component devui_ota (P87, the firmware update): devui_ota_begin gives the
 * connection its hooks here, before devui_start, which passes them in devui_conn_config_t.fw. Not the app's API (that is
 * devui_ota.h); outside of devui.h, so the frozen v1 API does not change (api/devui-v1.txt). */

#include "devui/devui_conn.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The hooks of the next devui_start (NULL: none, no OTA). They must live while the SDK runs. */
void devui_esp_fw_hooks(const devui_conn_fw_t *fw);

/* The restart of an update, with the samples of a contract's history still to go (P95): true, and `restart` is called by
 * the SDK's task once the cloud answered for them, 5 s later at most; false: nothing to wait for (always with no contract),
 * and the caller restarts now. From another task than the SDK's it waits here for the same 5 s, and answers false. */
bool devui_esp_restart_later(void (*restart)(void));

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_ESP_FW_H */

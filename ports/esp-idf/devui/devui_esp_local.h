#ifndef DEVUI_ESP_LOCAL_H
#define DEVUI_ESP_LOCAL_H

/* The local mode on ESP-IDF (F3 T9.1, T9.2; spec §13g, P77): the core's devui_local.c over esp_http_server, with its
 * WebSocket. Only with CONFIG_DEVUI_LOCAL. The port's own header, between devui_esp.c and devui_esp_local.c.
 *
 * Threads: the HTTP server's task answers the requests (the login's tables under the module's lock) and hands every
 * event of a tab (opened, a frame, closed, a logout) to the SDK's task, which runs the tabs in devui_esp_local_turn: the
 * app's callbacks (a tab's message, its session's events) run in the SDK's task, as devui.h promises. What goes to a
 * tab's socket goes through httpd_queue_work, in the server's task, in order. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui/devui_hal.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const devui_hal_t *hal; /* storage, crypto, clock: the SDK's own (the password goes to its NVS namespace) */
    const uint8_t *bundle;  /* the DVU1 container; NULL: no UI */
    size_t bundle_size;
    const uint8_t *bundle_hash; /* 32 B or NULL */
    uint8_t tabs;               /* CONFIG_DEVUI_LOCAL_TABS */
    uint16_t max_rx_frame;
    uint32_t max_rx_msg;
    uint32_t max_tx_msg;
} devui_esp_local_cfg_t;

/* In the SDK's task: the password (made under the entropy guard the first time) and the server on port 80.
 * ESP_OK (also when it already runs); ESP_ERR_INVALID_STATE with no entropy or with the app's AP open; ESP_FAIL when the
 * server does not start. */
esp_err_t devui_esp_local_start(const devui_esp_local_cfg_t *cfg);
/* In the SDK's task: every tab closed (its session event told), the server stopped. */
void devui_esp_local_stop(void);
/* In the SDK's task, at each turn: the events of the tabs, and the tick. */
void devui_esp_local_turn(void);
bool devui_esp_local_running(void);
/* In the SDK's task: the core's calls (devui_local.h's return codes). */
int devui_esp_local_send(uint16_t session, uint8_t flags, const uint8_t *data, size_t len);
int devui_esp_local_reply(uint16_t session, uint32_t conn, uint32_t id, uint8_t flags, const uint8_t *data, size_t len);
int devui_esp_local_close(uint16_t session, uint16_t reason);
/* From any task. */
bool devui_esp_local_session(uint16_t session, uint32_t *conn);
size_t devui_esp_local_tabs(void);
esp_err_t devui_esp_local_secret(char *out, size_t size);
esp_err_t devui_esp_local_renew(void);

/* The files of the lib that only some pages import: /_devui/contract.js, of a contract (P95), given by devui_publish and by
 * devui_thing_begin; thing.js and bind.js, of a schema of format 2, given by this one. So a firmware without it does not
 * carry them (404). which: DEVUI_LOCAL_R_LIB_CONTRACT, _THING or _BIND (devui_local.h). Constants of the flash; sha256 in
 * hex. */
void devui_esp_local_lib(int which, const uint8_t *gz, size_t len, const char *sha256);

/* Given by devui_esp.c, called in the SDK's task: a local session opened or closed, a tab's whole message, and a tab's
 * WANT_STATE (the whole state of the contract, P95). */
void devui_esp_local_on_want(void);
/* What came from a tab, len bytes, goes back to the heap: zeroed first with a schema of format 2, for a parameter may be a
 * password. From any task. */
void devui_esp_msg_free(uint8_t *buf, size_t len);
void devui_esp_local_on_session(uint16_t session, bool open, const uint8_t *user);
void devui_esp_local_on_data(uint16_t session, uint32_t id, uint8_t flags, uint32_t conn, const uint8_t *data,
                             size_t len);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_ESP_LOCAL_H */

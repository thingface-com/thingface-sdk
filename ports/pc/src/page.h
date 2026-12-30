#ifndef DEVUI_PC_PAGE_H
#define DEVUI_PC_PAGE_H

/* The local page (devui_local; spec §13g): an HTTP server with the WebSocket of devui-web.1 around the core's devui_local.c.
 * Everything here runs in the SDK's thread and never waits: what a browser does not take yet stays in its own buffer, and
 * one that takes nothing leaves. */

#include "devui/devui_local.h"
#include "os.h"

#define PAGE_WAITS 26u /* the sockets page_waits may add: 2 that listen and the connections */

typedef struct {
    const devui_hal_t *hal;
    const char *address; /* NULL: every interface */
    uint16_t port;
    devui_local_config_t cfg;
    void (*session)(void *ctx, uint16_t session, bool open, const uint8_t *user);
    void (*data)(void *ctx, uint16_t session, uint32_t id, uint8_t flags, uint32_t conn, const uint8_t *data, size_t len);
    void (*want)(void *ctx); /* a tab asks for the whole state of the contract */
    bool (*prefs)(devui_prefs_frame_t *out); /* the account's, for /_devui/env */
    void (*log)(int level, const char *msg);
} page_config_t;

#define PAGE_OK 0
#define PAGE_ERR (-1)     /* the port is taken or not allowed, no memory, or the password was not kept */
#define PAGE_ADDRESS (-2) /* not an address of this machine */
int page_start(const page_config_t *cfg);
void page_stop(void); /* every tab closed with 1001, its event told */
bool page_running(void);
/* A file of the lib that only the page of some programs imports (devui_local.h's DEVUI_LOCAL_R_LIB_THING, _BIND), from now on:
 * 404 without it. Constants; sha256 in hex. Before page_start, or in the SDK's thread. */
void page_lib(int which, const uint8_t *gz, size_t len, const char *sha256);
/* Inside `data`: what came from the tab is zeroed too once it returns, as wire_wipe. */
void page_wipe(void);
size_t page_tabs(void);
size_t page_waits(os_wait_t *w); /* what to wait for: up to PAGE_WAITS */
void page_step(const os_wait_t *w, size_t n);
int page_send(uint16_t session, uint8_t flags, const uint8_t *data, size_t len);
int page_reply(uint16_t session, uint32_t conn, uint32_t id, uint8_t flags, const uint8_t *data, size_t len);
bool page_close(uint16_t session, uint16_t reason); /* true: it was open; no event comes for it */
bool page_session(uint16_t session, uint32_t *conn);
bool page_secret(char *out, size_t size);
bool page_renew(void);

#endif /* DEVUI_PC_PAGE_H */

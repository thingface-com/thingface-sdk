#ifndef DEVUI_LOCAL_H
#define DEVUI_LOCAL_H

/* The local mode (F3 T9.1, T9.2; scope §6.16, §10.2 item 12; spec §13g, P77): the board serves its own UI on the LAN or
 * on the app's AP, at http://<its IP>/, with no cloud. This module is the platform-free part, the same in every port:
 *
 *   - the local password: 80 bits born on the board under the key's entropy guard, 16 characters of Crockford base32,
 *     kept in the SDK's storage (the factory reset erases it); the cloud never sees it;
 *   - the login: a challenge (a nonce of the board) and an answer, HMAC-SHA256 of the password over
 *     "devui.1/local\0" || the board's nonce || the browser's nonce, never the password itself; 5 wrong answers in a row
 *     lock the login for 30 s, doubling up to 15 min;
 *   - the browser's session: a cookie of 128 random bits, kept in RAM only (a reboot asks for the login again);
 *   - the decision of each HTTP request (devui_local_route): Host (an IP literal or a .local name, against DNS
 *     rebinding), Origin on the login, the logout and the upgrade, the cookie;
 *   - the files of the DVU1 container the firmware embeds, served as they are (gzip);
 *   - the tabs: each WebSocket of devui-web.1 gets a local session, 0x8000 to 0xFFFE (spec §3.2), and the board plays
 *     the relay's part of §12 of the spec: WELCOME, ACK, PONG, ERROR, the reassembly of the pieces.
 *
 * The port owns the HTTP server and the sockets: it calls these functions from one task at a time (the ESP-IDF port:
 * the SDK's task for the tabs, under a lock for the login's tables) and gets the frames to send and the events through
 * devui_local_events_t. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui/devui_hal.h"
#include "devui/devui_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef DEVUI_LOCAL_TABS_MAX
#define DEVUI_LOCAL_TABS_MAX 4u /* local tabs at once, at most (the port's own may be lower) */
#endif
#define DEVUI_LOCAL_LOGINS 4u            /* browsers logged in at once; the oldest leaves for a new one */
#define DEVUI_LOCAL_NONCES 4u            /* challenges open at once; the oldest leaves for a new one */
#define DEVUI_LOCAL_NONCE_TTL_MS 60000u  /* a challenge lives a minute, and is used once */
#define DEVUI_LOCAL_LOGIN_TTL_S 2592000u /* a login lives 30 days, or until the board restarts */
#define DEVUI_LOCAL_FAILS 5u             /* wrong answers in a row before the lock */
#define DEVUI_LOCAL_LOCK_MS 30000u       /* the first lock; it doubles at each new one */
#define DEVUI_LOCAL_LOCK_MAX_MS 900000u  /* up to 15 min */
#define DEVUI_LOCAL_REUSE_MS 10000u      /* a local session number closed this recently is not given again (as P74) */
#define DEVUI_LOCAL_SILENT_MS 75000u     /* a tab with no frame this long is closed (the lib pings every 30 s) */
#define DEVUI_LOCAL_PING_S 30u           /* PING_INTERVAL_S of the local WELCOME */
#define DEVUI_LOCAL_PONG_S 75u           /* PONG_TIMEOUT_S of the local WELCOME */
#define DEVUI_LOCAL_ROLE 2u              /* the local session's role: operator (D19; P77 decision 6) */
#define DEVUI_LOCAL_CONN_BIT 0x80000000u /* the connection number of a tab has bit 31 set: never a cloud one */
#define DEVUI_LOCAL_SECRET_CHARS 16u     /* the password, without hyphens */
#define DEVUI_LOCAL_SECRET_TEXT 20u      /* "XXXX-XXXX-XXXX-XXXX" and the NUL */
#define DEVUI_LOCAL_TOKEN_HEX 32u        /* the cookie's value, and a nonce: 16 B in hex */
#define DEVUI_LOCAL_COOKIE "devui_l"
#define DEVUI_STORE_LOCAL_SECRET_KEY "devui.lsec" /* the password, 16 ASCII bytes; the factory reset erases it */

/* The frame types and TLVs of the browser leg that the board sends or reads as the relay (spec §5, §4.1, §12.1). They
 * are not in devui_proto.h: the cloud's receiver of the board must keep ignoring them (P7). */
#define DEVUI_LOCAL_T_WELCOME 0x70u
#define DEVUI_LOCAL_T_EVENT 0x71u
#define DEVUI_LOCAL_T_TOKEN 0x72u
#define DEVUI_LOCAL_T_PING 0x73u
#define DEVUI_LOCAL_T_PONG 0x74u
#define DEVUI_LOCAL_T_WANT_STATE 0x76u /* a reader that lost a message of the contract (contrato-1.md §6) */
#define DEVUI_LOCAL_TLV_CAN_SEND 0x77u
#define DEVUI_LOCAL_TLV_PRESENCE 0x78u

/* Results of the functions below (the HAL's DEVUI_OK and DEVUI_ERR, and these). */
#define DEVUI_LOCAL_ERR_RANGE -40   /* a session number outside 0x8000..0xFFFE: never a local one (the control of T9.2) */
#define DEVUI_LOCAL_ERR_FULL -41    /* every tab is taken */
#define DEVUI_LOCAL_ERR_DENIED -42  /* the login's answer is wrong, or its challenge unknown, used or past */
#define DEVUI_LOCAL_ERR_LOCKED -43  /* the login is locked for a while (*retry_ms says how long) */
#define DEVUI_LOCAL_ERR_NOT_OPEN -44 /* no such local session */
#define DEVUI_LOCAL_ERR_STALE -45   /* devui_local_reply: the request's tab is gone (its conn) */
#define DEVUI_LOCAL_ERR_SIZE -46    /* a message above MAX_TX_MSG */
#define DEVUI_LOCAL_ERR_NO_SECRET -47 /* no password: devui_local_secret_init did not run, or failed */

typedef struct {
    /* One whole binary WebSocket message to the tab `handle` (the port's socket). */
    void (*send)(void *ctx, int handle, const uint8_t *frame, size_t len);
    /* Close the tab's WebSocket with this code; the port then calls devui_local_closed, which tells nothing more. */
    void (*close)(void *ctx, int handle, uint16_t code);
    /* A local session opened (user: its pseudonym, 8 B) or closed (user NULL). Never for a devui_local_session_close
     * (the app asked). */
    void (*session)(void *ctx, uint16_t session, bool open, const uint8_t *user);
    /* A whole DATA message of a tab: flags TEXT, ACK_REQ, REQUEST; conn is the tab's connection, which
     * devui_local_reply takes. The ACK goes out when this returns. */
    void (*data)(void *ctx, uint16_t session, uint32_t id, uint8_t flags, uint32_t conn, const uint8_t *data,
                 size_t len);
    void *ctx;
} devui_local_events_t;

typedef struct {
    uint8_t max_tabs;      /* 1..DEVUI_LOCAL_TABS_MAX */
    uint16_t max_rx_frame; /* the largest frame the board takes from a tab (MAX_RX_FRAME of the WELCOME) */
    uint32_t max_rx_msg;   /* the largest message, reassembled (MAX_RX_MSG) */
    uint32_t max_tx_msg;   /* the largest message the board sends (MAX_TX_MSG) */
    const uint8_t *bundle; /* the DVU1 container (spec §13a); NULL: no UI, every file is 404 */
    size_t bundle_size;
    const uint8_t *bundle_hash; /* its SHA-256 (32 B), in the WELCOME and as the files' ETag; NULL: none */
} devui_local_config_t;

typedef struct {
    bool used;
    int handle;
    uint16_t session;
    uint32_t conn;
    uint32_t rx_id;   /* the last origin id the tab sent */
    uint32_t tx_id;   /* the last origin id sent to it */
    uint64_t last_rx; /* when its last frame came */
    uint8_t user[8];
    uint8_t login[16]; /* the cookie it came with: a logout of that login closes it */
    uint8_t *msg;      /* a message in pieces (MORE), until its last one */
    size_t msg_len;
    uint32_t msg_id;
    uint8_t msg_flags;
    bool msg_open;
    bool msg_drop; /* the rest of a message refused with 4413: dropped with no other ERROR */
} devui_local_tab_t;

typedef struct {
    const devui_hal_t *hal; /* storage, crypto (random, sha256), clock */
    devui_local_events_t ev;
    devui_local_config_t cfg;
    bool has_secret;
    uint8_t secret[DEVUI_LOCAL_SECRET_CHARS]; /* ASCII, Crockford base32, upper case */
    struct {
        bool used;
        uint8_t tok[16];
        uint64_t until;
    } logins[DEVUI_LOCAL_LOGINS];
    struct {
        bool used;
        uint8_t n[16];
        uint64_t until;
    } nonces[DEVUI_LOCAL_NONCES];
    uint8_t fails;
    uint8_t locks;
    uint64_t locked_until;
    devui_local_tab_t tabs[DEVUI_LOCAL_TABS_MAX];
    struct {
        uint16_t session;
        uint64_t at;
    } closed[2u * DEVUI_LOCAL_TABS_MAX];
    uint8_t closed_next;
    uint16_t last_session;
    uint32_t conn_seq;
    void (*want)(void *ctx); /* devui_local_on_want */
} devui_local_t;

/* Sets the module up; nothing is sent. cfg is copied (the bundle it points to must outlive the module). */
void devui_local_init(devui_local_t *l, const devui_hal_t *hal, const devui_local_events_t *ev,
                      const devui_local_config_t *cfg);
/* A tab that lost a message of the contract asks for the whole state (WANT_STATE): cb, with the events' ctx. The port hands it
 * to the connection as a DATA of the one byte DEVUI_CONTRACT_WANT (devui_conn_contract_local_data), never to the app. Set
 * after devui_local_init; without it the frame is ignored, as with no contract. */
void devui_local_on_want(devui_local_t *l, void (*cb)(void *ctx));
/* Loads the password from the storage, or makes one (crypto.random, under the entropy guard) and stores it. DEVUI_OK;
 * DEVUI_ERR_NO_ENTROPY; DEVUI_ERR when it cannot be stored. */
int devui_local_secret_init(devui_local_t *l);
/* A new password, stored; every login and every tab dropped (closed with 4401). */
int devui_local_secret_new(devui_local_t *l);
/* The password as people read it, "XXXX-XXXX-XXXX-XXXX" (out: DEVUI_LOCAL_SECRET_TEXT bytes, NUL included). */
int devui_local_secret_text(const devui_local_t *l, char *out, size_t size);

/* The answer of the login page to a challenge, as the page computes it (the module's test and the POSIX test use it):
 * HMAC-SHA256(password, "devui.1/local\0" || nonce || cnonce). password: 16 characters of the normalized password. */
int devui_local_proof(const devui_hal_t *hal, const uint8_t *password, size_t password_len, const uint8_t nonce[16],
                      const uint8_t cnonce[16], uint8_t out[32]);

/* A new challenge: its 16 B in hex (out: 33 B with the NUL). DEVUI_OK; DEVUI_LOCAL_ERR_LOCKED (*retry_ms);
 * DEVUI_ERR_NO_ENTROPY. */
int devui_local_nonce(devui_local_t *l, char *out, size_t size, uint32_t *retry_ms);
/* The login's POST body, "n=<32 hex>&c=<32 hex>&p=<64 hex>" in any order: DEVUI_OK with the cookie's value in cookie
 * (33 B with the NUL); DEVUI_LOCAL_ERR_DENIED (a wrong answer counts toward the lock; an unknown or past challenge
 * does not, nor a body out of shape); DEVUI_LOCAL_ERR_LOCKED (*retry_ms). */
int devui_local_login(devui_local_t *l, const char *body, size_t len, char *cookie, size_t size, uint32_t *retry_ms);
/* Is there a live login in this Cookie header? (the value of devui_l, by its 16 B) */
bool devui_local_cookie_ok(devui_local_t *l, const char *cookie_header);
/* Ends the login of this Cookie header at once, with no event (the HTTP server's task may call it, under the port's
 * lock); its tabs close with 4401 at the next devui_local_tick, as the tabs of a login that left for a new one or
 * expired. */
void devui_local_logout(devui_local_t *l, const char *cookie_header);

/* What a request gets (devui_local_route). */
typedef enum {
    DEVUI_LOCAL_R_LOGIN_PAGE = 0, /* the login page, 200 */
    DEVUI_LOCAL_R_LOGIN_401,      /* the login page as the answer to a page asked for without login: 401 */
    DEVUI_LOCAL_R_NONCE,          /* GET /_devui/nonce */
    DEVUI_LOCAL_R_LOGIN,          /* POST /_devui/login: the port reads the body and calls devui_local_login */
    DEVUI_LOCAL_R_LOGOUT,         /* POST /_devui/logout */
    DEVUI_LOCAL_R_ENV,            /* GET /_devui/env: DEVUI_LOCAL_ENV */
    DEVUI_LOCAL_R_LIB,            /* GET /_devui/v1.js: the lib the firmware carries (devui_local_lib.h) */
    DEVUI_LOCAL_R_LIB_CONTRACT,   /* GET /_devui/contract.js: its second file, which a page with a contract imports */
    DEVUI_LOCAL_R_LIB_THING,      /* GET /_devui/thing.js and bind.js, which one with a schema of format 2 imports: 404 in a */
    DEVUI_LOCAL_R_LIB_BIND,       /* firmware without one, which does not carry them */
    DEVUI_LOCAL_R_FILE,           /* a file of the bundle: *file says where */
    DEVUI_LOCAL_R_WS,             /* the upgrade to devui-web.1: the port accepts it and calls devui_local_open */
    DEVUI_LOCAL_R_401,            /* no login */
    DEVUI_LOCAL_R_403,            /* another Origin, or the app's AP is open (§10.2 item 12) */
    DEVUI_LOCAL_R_404,
    DEVUI_LOCAL_R_405,
    DEVUI_LOCAL_R_421 /* a Host that is not an IP nor a .local name: DNS rebinding */
} devui_local_route_t;

typedef struct {
    const char *method; /* "GET", "HEAD", "POST" ... */
    const char *path;   /* without the query */
    const char *host;   /* the Host header; NULL when absent */
    const char *origin; /* the Origin header; NULL when absent */
    const char *cookie; /* the Cookie header; NULL when absent */
    const char *subprotocol; /* Sec-WebSocket-Protocol; NULL when absent */
    bool upgrade;  /* Upgrade: websocket */
    bool open_ap;  /* the request came through the app's AP, and that AP is open (WIFI_AUTH_OPEN) */
} devui_local_req_t;

/* A file of the bundle: where its gzip is in the container, and its type. */
typedef struct {
    size_t offset; /* from the container's start */
    size_t len;    /* bytes of the gzip */
    const char *type; /* the Content-Type, from the extension (spec §13a's closed list) */
} devui_local_file_t;

devui_local_route_t devui_local_route(devui_local_t *l, const devui_local_req_t *r, devui_local_file_t *file);
/* The HTTP status of a route. */
uint16_t devui_local_status(devui_local_route_t r);

/* The pieces of each answer the port writes (headers as "Name: value" lines with CRLF). */
/* The env of a board that never accepted a PREFS (§13l.4, P83): the account's locale and time zone null. With them,
 * devui_local_env writes it. */
#define DEVUI_LOCAL_ENV "{\"mode\":\"local\",\"portalOrigins\":[],\"locale\":null,\"time_zone\":null}"
/* The answer of GET /_devui/env (§13g, §13l.4): the mode, no portal, and the LOCALE and the TIME_ZONE of the last PREFS
 * accepted (prefs; NULL, or a text out of its rule: null). The length written, NUL not counted; 0 (and out "") when cap
 * is short of it. DEVUI_LOCAL_ENV_MAX always holds it. */
#define DEVUI_LOCAL_ENV_MAX 192u
size_t devui_local_env(char *out, size_t cap, const devui_prefs_frame_t *prefs);
#define DEVUI_LOCAL_CSP                                                                                               \
    "default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; " \
    "connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'"
#define DEVUI_LOCAL_SUBPROTOCOL "devui-web.1"
/* The login page (HTML with its script: SHA-256 and HMAC of its own, since an http:// page of a private IP is no secure
 * context and has no crypto.subtle), in pt-BR and English by the browser's language. */
extern const char devui_local_login_html[];
extern const size_t devui_local_login_html_len;

/* Is this Host header an IP literal (v4, or v6 in brackets) or a .local name, with an optional port? */
bool devui_local_host_ok(const char *host);
/* Is this Origin exactly "http://" + host (the host without regard to case)? */
bool devui_local_origin_ok(const char *origin, const char *host);
/* The file of path (no leading '/'; "" and a trailing '/' mean index.html) in the DVU1 container. */
bool devui_local_find(const uint8_t *bundle, size_t size, const char *path, devui_local_file_t *out);

/* The tabs (the WebSocket of devui-web.1, after the port accepted the upgrade of a DEVUI_LOCAL_R_WS). */
/* Opens a tab: a local session number (0x8000..0xFFFE, in a cycle, skipping the open ones and the ones closed less than
 * 10 s ago), the WELCOME to it, then the session event. DEVUI_OK with *session; DEVUI_LOCAL_ERR_FULL (the port refuses
 * the tab: 503 or a close with 1013); DEVUI_LOCAL_ERR_DENIED with no live login in the cookie. */
int devui_local_open(devui_local_t *l, int handle, const char *cookie_header, uint16_t *session);
/* The same with the session number given: DEVUI_LOCAL_ERR_RANGE for a number outside 0x8000..0xFFFE (a number of the
 * cloud's range never names a local session; the control of T9.2), DEVUI_LOCAL_ERR_FULL, or DEVUI_ERR for a number
 * already open. login: the cookie's 16 B. */
int devui_local_attach(devui_local_t *l, int handle, uint16_t session, const uint8_t login[16]);
/* A WebSocket message of a tab, in memory of the port's own: a request of a schema is zeroed there (devui_conn_on_message). */
void devui_local_feed(devui_local_t *l, int handle, const uint8_t *frame, size_t len);
/* The tab's socket is gone (closed by the browser, by the network, or by a close the module asked for). */
void devui_local_closed(devui_local_t *l, int handle);
/* Closes the tabs whose login ended (4401) and the ones silent for DEVUI_LOCAL_SILENT_MS. */
void devui_local_tick(devui_local_t *l);
/* DATA to a local session, or to every tab (session 0); flags TEXT, STATE. DEVUI_OK; DEVUI_LOCAL_ERR_NOT_OPEN;
 * DEVUI_LOCAL_ERR_RANGE for a number of the cloud's range; DEVUI_LOCAL_ERR_SIZE; DEVUI_ERR (no memory). */
int devui_local_send(devui_local_t *l, uint16_t session, uint8_t flags, const uint8_t *data, size_t len);
/* The answer to a tab's request (its session, conn and id). DEVUI_LOCAL_ERR_STALE when that tab is gone. */
int devui_local_reply(devui_local_t *l, uint16_t session, uint32_t conn, uint32_t id, uint8_t flags,
                      const uint8_t *data, size_t len);
/* The app closes a local session: the tab's WebSocket closes with reason (1000 when 0), and no event comes. */
int devui_local_session_close(devui_local_t *l, uint16_t session, uint16_t reason);
/* Is this local session open? Its conn, when asked. */
bool devui_local_session_open(const devui_local_t *l, uint16_t session, uint32_t *conn);
/* How many tabs are open. */
size_t devui_local_tabs(const devui_local_t *l);
/* Drops every tab (devui_stop): each closed with 1001, its session event told. */
void devui_local_drop_all(devui_local_t *l);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_LOCAL_H */

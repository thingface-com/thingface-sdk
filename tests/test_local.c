/* The local mode's core (core/src/devui_local.c; F3 T9.1, T9.2; spec §13g, P77): the password, the login and its lock,
 * the decision of each request, the DVU1 files, the local sessions and the relay's part of devui-web.1 on the board.
 * Each refusal here was seen failing with its check taken out of devui_local.c (the controls in the report of the
 * task). */

#include "devui/devui_local.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui_test.h"
#include "sha256.h"

/* --- a HAL of the test ----------------------------------------------------------------------------------------------- */

static uint64_t clock_ms = 1000;
static uint8_t store_val[64];
static size_t store_len;
static bool store_has;
static bool no_entropy;
static uint8_t rnd_next = 1;

static uint64_t k_now(void *ctx)
{
    (void)ctx;
    return clock_ms;
}

static int s_load(void *ctx, const char *key, void *buf, size_t *len)
{
    (void)ctx;
    if (strcmp(key, DEVUI_STORE_LOCAL_SECRET_KEY) != 0 || !store_has) {
        return DEVUI_ERR_NOT_FOUND;
    }
    if (*len < store_len) {
        return DEVUI_ERR;
    }
    memcpy(buf, store_val, store_len);
    *len = store_len;
    return DEVUI_OK;
}

static int s_store(void *ctx, const char *key, const void *buf, size_t len)
{
    (void)ctx;
    CHECK(strcmp(key, DEVUI_STORE_LOCAL_SECRET_KEY) == 0);
    memcpy(store_val, buf, len);
    store_len = len;
    store_has = true;
    return DEVUI_OK;
}

static int c_random(void *ctx, uint8_t *out, size_t n)
{
    size_t i;
    (void)ctx;
    if (no_entropy) {
        return DEVUI_ERR_NO_ENTROPY;
    }
    for (i = 0; i < n; i++) {
        out[i] = rnd_next;
        rnd_next = (uint8_t)(rnd_next * 37u + 11u);
    }
    return DEVUI_OK;
}

static int c_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    (void)ctx;
    test_sha256(data, n, out);
    return DEVUI_OK;
}

static devui_hal_t hal;

/* --- what the module sends and tells --------------------------------------------------------------------------------- */

typedef struct {
    int handle;
    uint8_t f[512];
    size_t len;
} sent_t;

static sent_t sent[64];
static size_t n_sent;
static struct {
    int handle;
    uint16_t code;
} closes[16];
static size_t n_closes;
static struct {
    uint16_t session;
    bool open;
    uint8_t user[8];
} sess_ev[16];
static size_t n_sess;
static struct {
    uint16_t session;
    uint32_t id, conn;
    uint8_t flags;
    uint8_t data[8192];
    size_t len;
} data_ev[16];
static size_t n_data;
static size_t n_want;
static size_t acks_at_callback; /* frames sent before the data callback returned */
static devui_local_t L;
static bool close_in_callback;

static void e_send(void *ctx, int handle, const uint8_t *frame, size_t len)
{
    (void)ctx;
    if (n_sent < 64) {
        sent[n_sent].handle = handle;
        sent[n_sent].len = len;
        memcpy(sent[n_sent].f, frame, len < sizeof sent[0].f ? len : sizeof sent[0].f);
        n_sent++;
    }
}

static void e_close(void *ctx, int handle, uint16_t code)
{
    (void)ctx;
    if (n_closes < 16) {
        closes[n_closes].handle = handle;
        closes[n_closes].code = code;
        n_closes++;
    }
}

static void e_session(void *ctx, uint16_t session, bool open, const uint8_t *user)
{
    (void)ctx;
    if (n_sess < 16) {
        sess_ev[n_sess].session = session;
        sess_ev[n_sess].open = open;
        if (user != NULL) {
            memcpy(sess_ev[n_sess].user, user, 8);
        }
        n_sess++;
    }
}

static void e_data(void *ctx, uint16_t session, uint32_t id, uint8_t flags, uint32_t conn, const uint8_t *data,
                   size_t len)
{
    (void)ctx;
    acks_at_callback = n_sent;
    if (n_data < 16) {
        data_ev[n_data].session = session;
        data_ev[n_data].id = id;
        data_ev[n_data].conn = conn;
        data_ev[n_data].flags = flags;
        data_ev[n_data].len = len;
        memcpy(data_ev[n_data].data, data, len < sizeof data_ev[0].data ? len : sizeof data_ev[0].data);
        n_data++;
    }
    if (close_in_callback) {
        (void)devui_local_session_close(&L, session, 4405);
    }
}

static void e_want(void *ctx)
{
    (void)ctx;
    n_want++;
}

static void reset_events(void)
{
    n_sent = n_closes = n_sess = n_data = n_want = 0;
}

/* --- a DVU1 container of the test: index.html and js/app.js (the gzips are fake bytes: never inflated here) -------- */

static uint8_t bundle[256];
static size_t bundle_len;
static uint8_t bundle_hash[32];

static void put_entry(size_t *at, const char *path, uint32_t off, uint32_t gz)
{
    size_t pl = strlen(path);
    bundle[(*at)++] = (uint8_t)pl;
    memcpy(bundle + *at, path, pl);
    *at += pl;
    devui_put_u32(bundle + *at, off);
    devui_put_u32(bundle + *at + 4, gz);
    devui_put_u32(bundle + *at + 8, gz * 2u);
    *at += 12;
}

static void make_bundle(void)
{
    size_t at = 8;
    memcpy(bundle, "DVU1", 4);
    devui_put_u16(bundle + 4, 2);
    devui_put_u16(bundle + 6, 0);
    put_entry(&at, "index.html", 0, 5);
    put_entry(&at, "js/app.js", 5, 3);
    memcpy(bundle + at, "HTMLZJSX", 8);
    bundle_len = at + 8;
    test_sha256(bundle, bundle_len, bundle_hash);
}

static void setup(uint8_t max_tabs)
{
    devui_local_events_t ev = {e_send, e_close, e_session, e_data, NULL};
    devui_local_config_t cfg = {max_tabs, 64, 200, 4096, bundle, bundle_len, bundle_hash};
    memset(&hal, 0, sizeof hal);
    hal.storage.load = s_load;
    hal.storage.store = s_store;
    hal.crypto.random = c_random;
    hal.crypto.sha256 = c_sha256;
    hal.clock.now_ms = k_now;
    devui_local_init(&L, &hal, &ev, &cfg);
    CHECK(devui_local_secret_init(&L) == DEVUI_OK);
    reset_events();
    close_in_callback = false;
}

static void hex(const uint8_t *in, size_t n, char *out)
{
    static const char H[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < n; i++) {
        out[2 * i] = H[in[i] >> 4];
        out[2 * i + 1] = H[in[i] & 15];
    }
    out[2 * n] = '\0';
}

static void unhex(const char *s, uint8_t *out, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned v;
        sscanf(s + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

/* a login as the page does it, with password pw (16 normalized characters); the cookie header in cookie */
static int login_with(const char *pw, char *cookie_header, uint32_t *retry)
{
    char n[40], body[200], cn[40], ph[80], cookie[40];
    uint8_t nb[16], c[16], p[32];
    int rc = devui_local_nonce(&L, n, sizeof n, retry);
    if (rc != DEVUI_OK) {
        return rc;
    }
    unhex(n, nb, 16);
    memset(c, 0xC5, sizeof c);
    CHECK(devui_local_proof(&hal, (const uint8_t *)pw, strlen(pw), nb, c, p) == DEVUI_OK);
    hex(c, 16, cn);
    hex(p, 32, ph);
    snprintf(body, sizeof body, "p=%s&n=%s&c=%s", ph, n, cn);
    rc = devui_local_login(&L, body, strlen(body), cookie, sizeof cookie, retry);
    if (rc == DEVUI_OK && cookie_header != NULL) {
        sprintf(cookie_header, "theme=dark; " DEVUI_LOCAL_COOKIE "=%s; x=1", cookie);
    }
    return rc;
}

static void password(char out[17])
{
    char t[DEVUI_LOCAL_SECRET_TEXT];
    size_t i, k = 0;
    CHECK(devui_local_secret_text(&L, t, sizeof t) == DEVUI_OK);
    for (i = 0; t[i] != '\0'; i++) {
        if (t[i] != '-') {
            out[k++] = t[i];
        }
    }
    out[k] = '\0';
}

/* --- the password ---------------------------------------------------------------------------------------------------- */

static void test_secret(void)
{
    char t[DEVUI_LOCAL_SECRET_TEXT], t2[DEVUI_LOCAL_SECRET_TEXT];
    size_t i;
    store_has = false;
    setup(2);
    CHECK(store_has && store_len == DEVUI_LOCAL_SECRET_CHARS);
    CHECK(devui_local_secret_text(&L, t, sizeof t) == DEVUI_OK);
    CHECK(strlen(t) == 19 && t[4] == '-' && t[9] == '-' && t[14] == '-');
    for (i = 0; i < 19; i++) {
        CHECK(t[i] == '-' || strchr("0123456789ABCDEFGHJKMNPQRSTVWXYZ", t[i]) != NULL);
    }
    CHECK(devui_local_secret_text(&L, t2, 19) == DEVUI_ERR); /* no room for the NUL */
    /* a second boot loads the same one */
    setup(2);
    CHECK(devui_local_secret_text(&L, t2, sizeof t2) == DEVUI_OK);
    CHECK_STREQ(t, t2);
    /* without entropy, no password is ever born weak */
    {
        devui_local_t l2;
        devui_local_events_t ev = {e_send, e_close, e_session, e_data, NULL};
        devui_local_config_t cfg = {2, 64, 200, 4096, NULL, 0, NULL};
        store_has = false;
        no_entropy = true;
        devui_local_init(&l2, &hal, &ev, &cfg);
        CHECK(devui_local_secret_init(&l2) == DEVUI_ERR_NO_ENTROPY);
        CHECK(devui_local_secret_text(&l2, t2, sizeof t2) == DEVUI_LOCAL_ERR_NO_SECRET);
        no_entropy = false;
    }
}

/* --- the login --------------------------------------------------------------------------------------------------------- */

static void test_login(void)
{
    char pw[17], ck[120], bad[17], body[200], cookie[40];
    uint32_t retry = 0;
    int i;
    clock_ms = 1000;
    setup(2);
    password(pw);
    CHECK(login_with(pw, ck, &retry) == DEVUI_OK);
    CHECK(devui_local_cookie_ok(&L, ck));
    CHECK(!devui_local_cookie_ok(&L, NULL));
    CHECK(!devui_local_cookie_ok(&L, "devui_l=00112233445566778899aabbccddeeff"));
    CHECK(!devui_local_cookie_ok(&L, "xdevui_l=zz"));
    /* a wrong password: refused */
    strcpy(bad, pw);
    bad[0] = bad[0] == 'A' ? 'B' : 'A';
    CHECK(login_with(bad, NULL, &retry) == DEVUI_LOCAL_ERR_DENIED);
    /* a challenge is used once, and lives a minute */
    {
        char n[40], cn[40], ph[80];
        uint8_t nb[16], c[16] = {1}, p[32];
        CHECK(devui_local_nonce(&L, n, sizeof n, &retry) == DEVUI_OK);
        unhex(n, nb, 16);
        CHECK(devui_local_proof(&hal, (const uint8_t *)pw, 16, nb, c, p) == DEVUI_OK);
        hex(c, 16, cn);
        hex(p, 32, ph);
        snprintf(body, sizeof body, "n=%s&c=%s&p=%s", n, cn, ph);
        CHECK(devui_local_login(&L, body, strlen(body), cookie, sizeof cookie, &retry) == DEVUI_OK);
        CHECK(devui_local_login(&L, body, strlen(body), cookie, sizeof cookie, &retry) == DEVUI_LOCAL_ERR_DENIED);
        CHECK(devui_local_nonce(&L, n, sizeof n, &retry) == DEVUI_OK);
        unhex(n, nb, 16);
        CHECK(devui_local_proof(&hal, (const uint8_t *)pw, 16, nb, c, p) == DEVUI_OK);
        hex(p, 32, ph);
        snprintf(body, sizeof body, "n=%s&c=%s&p=%s", n, cn, ph);
        clock_ms += DEVUI_LOCAL_NONCE_TTL_MS;
        CHECK(devui_local_login(&L, body, strlen(body), cookie, sizeof cookie, &retry) == DEVUI_LOCAL_ERR_DENIED);
        /* a body out of shape */
        CHECK(devui_local_login(&L, "n=1&c=2&p=3", 11, cookie, sizeof cookie, &retry) == DEVUI_LOCAL_ERR_DENIED);
    }
    /* 5 wrong answers in a row (the right login above cleared the one before it): locked for 30 s, then 60 s */
    for (i = 0; i < 4; i++) {
        CHECK(login_with(bad, NULL, &retry) == DEVUI_LOCAL_ERR_DENIED);
    }
    CHECK(login_with(bad, NULL, &retry) == DEVUI_LOCAL_ERR_DENIED); /* the 5th */
    retry = 0;
    CHECK(login_with(pw, NULL, &retry) == DEVUI_LOCAL_ERR_LOCKED); /* even the right one, while locked */
    CHECK(retry == DEVUI_LOCAL_LOCK_MS);
    clock_ms += DEVUI_LOCAL_LOCK_MS;
    for (i = 0; i < 5; i++) {
        CHECK(login_with(bad, NULL, &retry) == DEVUI_LOCAL_ERR_DENIED);
    }
    CHECK(login_with(pw, NULL, &retry) == DEVUI_LOCAL_ERR_LOCKED);
    CHECK(retry == 2u * DEVUI_LOCAL_LOCK_MS);
    clock_ms += 2u * DEVUI_LOCAL_LOCK_MS;
    CHECK(login_with(pw, ck, &retry) == DEVUI_OK); /* and a right one clears it */
    CHECK(devui_local_cookie_ok(&L, ck));
    /* a challenge taken before the lock does not get through it, even with the right answer */
    {
        char n[40], cn[40], ph[80];
        uint8_t nb[16], c[16] = {2}, p[32];
        CHECK(devui_local_nonce(&L, n, sizeof n, &retry) == DEVUI_OK);
        for (i = 0; i < 5; i++) {
            CHECK(login_with(bad, NULL, &retry) == DEVUI_LOCAL_ERR_DENIED);
        }
        unhex(n, nb, 16);
        CHECK(devui_local_proof(&hal, (const uint8_t *)pw, 16, nb, c, p) == DEVUI_OK);
        hex(c, 16, cn);
        hex(p, 32, ph);
        snprintf(body, sizeof body, "n=%s&c=%s&p=%s", n, cn, ph);
        CHECK(devui_local_login(&L, body, strlen(body), cookie, sizeof cookie, &retry) == DEVUI_LOCAL_ERR_LOCKED);
        clock_ms = L.locked_until;
        CHECK(devui_local_login(&L, body, strlen(body), cookie, sizeof cookie, &retry) == DEVUI_OK);
    }
    /* the lock never passes 15 min */
    for (i = 0; i < 60; i++) {
        (void)login_with(bad, NULL, &retry);
        if (L.locked_until > clock_ms) {
            CHECK(L.locked_until - clock_ms <= DEVUI_LOCAL_LOCK_MAX_MS);
            clock_ms = L.locked_until;
        }
    }
    /* a login lives 30 days */
    setup(2);
    CHECK(login_with(pw, ck, &retry) == DEVUI_OK);
    clock_ms += (uint64_t)DEVUI_LOCAL_LOGIN_TTL_S * 1000u;
    CHECK(!devui_local_cookie_ok(&L, ck));
    /* a new password drops every login */
    CHECK(login_with(pw, ck, &retry) == DEVUI_OK);
    CHECK(devui_local_secret_new(&L) == DEVUI_OK);
    CHECK(!devui_local_cookie_ok(&L, ck));
    CHECK(login_with(pw, NULL, &retry) == DEVUI_LOCAL_ERR_DENIED); /* the old password is gone */
    password(pw);
    CHECK(login_with(pw, ck, &retry) == DEVUI_OK);
    devui_local_logout(&L, ck);
    CHECK(!devui_local_cookie_ok(&L, ck));
}

/* The answer of the login against HMAC-SHA256 of another implementation (Python's hmac, RFC 2104), not the module's own
 * devui_local_proof on both sides: password "0123456789ABCDEF", nonce 00..0f, cnonce 10..1f. */
static void test_proof_vector(void)
{
    static const uint8_t want[32] = {0xe8, 0xee, 0x7f, 0xe4, 0x10, 0x0d, 0x02, 0xd0, 0x5a, 0xef, 0x9d,
                                     0x9e, 0xb7, 0xb2, 0x75, 0xde, 0x0f, 0xd9, 0x23, 0x7f, 0x53, 0xc3,
                                     0xeb, 0xd4, 0x4f, 0xcb, 0xb8, 0x0d, 0xd0, 0xe5, 0x88, 0xd1};
    uint8_t n[16], c[16], p[32];
    size_t i;
    setup(2);
    for (i = 0; i < 16; i++) {
        n[i] = (uint8_t)i;
        c[i] = (uint8_t)(16u + i);
    }
    CHECK(devui_local_proof(&hal, (const uint8_t *)"0123456789ABCDEF", 16, n, c, p) == DEVUI_OK);
    CHECK(memcmp(p, want, 32) == 0);
}

/* --- requests ---------------------------------------------------------------------------------------------------------- */

static devui_local_route_t route(const char *method, const char *path, const char *host, const char *origin,
                                 const char *cookie, const char *proto, bool upgrade, bool open_ap)
{
    devui_local_req_t r = {method, path, host, origin, cookie, proto, upgrade, open_ap};
    devui_local_file_t f;
    return devui_local_route(&L, &r, &f);
}

static void test_route(void)
{
    char pw[17], ck[120];
    uint32_t retry;
    devui_local_req_t r = {"GET", "/js/app.js", "192.168.0.7", NULL, NULL, NULL, false, false};
    devui_local_file_t f;
    setup(2);
    password(pw);
    /* the control of T9.1: without the credential, the server refuses (the page gets the login, the rest 401) */
    CHECK(route("GET", "/", "192.168.0.7", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_LOGIN_401);
    CHECK(route("GET", "/index.html", "192.168.0.7", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_LOGIN_401);
    CHECK(route("GET", "/js/app.js", "192.168.0.7", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_401);
    CHECK(route("GET", "/_devui/env", "192.168.0.7", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_401);
    CHECK(route("GET", "/_devui/v1.js", "192.168.0.7", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_401);
    CHECK(route("GET", "/_devui/contract.js", "192.168.0.7", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_401);
    CHECK(route("GET", "/_devui/thing.js", "192.168.0.7", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_401);
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://192.168.0.7", NULL, "devui-web.1", true, false) ==
          DEVUI_LOCAL_R_401);
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://192.168.0.7", "devui_l=00112233445566778899aabbccddeeff",
                "devui-web.1", true, false) == DEVUI_LOCAL_R_401);
    CHECK(devui_local_status(DEVUI_LOCAL_R_LOGIN_401) == 401 && devui_local_status(DEVUI_LOCAL_R_401) == 401);
    /* the login's own paths, open */
    CHECK(route("GET", "/_devui/login", "192.168.0.7", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_LOGIN_PAGE);
    CHECK(route("GET", "/_devui/nonce", "192.168.0.7", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_NONCE);
    CHECK(route("POST", "/_devui/login", "192.168.0.7", "http://192.168.0.7", NULL, NULL, false, false) ==
          DEVUI_LOCAL_R_LOGIN);
    /* CSRF: the login, the logout and the upgrade only from the board's own origin */
    CHECK(route("POST", "/_devui/login", "192.168.0.7", "http://evil.example", NULL, NULL, false, false) ==
          DEVUI_LOCAL_R_403);
    CHECK(route("POST", "/_devui/login", "192.168.0.7", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_403);
    CHECK(route("POST", "/_devui/logout", "192.168.0.7", "null", NULL, NULL, false, false) == DEVUI_LOCAL_R_403);
    /* DNS rebinding: another name that resolved to the board */
    CHECK(route("GET", "/", "evil.example", NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_421);
    CHECK(route("GET", "/", NULL, NULL, NULL, NULL, false, false) == DEVUI_LOCAL_R_421);
    CHECK(devui_local_host_ok("192.168.0.7") && devui_local_host_ok("10.0.0.1:8080"));
    CHECK(devui_local_host_ok("[fe80::1]") && devui_local_host_ok("[fe80::1]:80"));
    CHECK(devui_local_host_ok("placa-led.local") && devui_local_host_ok("Placa.LOCAL:80"));
    CHECK(!devui_local_host_ok("192.168.0.256") && !devui_local_host_ok("192.168.0") &&
          !devui_local_host_ok("1.2.3.4.5") && !devui_local_host_ok("192.168.0.7:") &&
          !devui_local_host_ok("local") && !devui_local_host_ok("a.local.evil.example") &&
          !devui_local_host_ok("192.168.0.7.nip.io") && !devui_local_host_ok("[zz::1]"));
    CHECK(devui_local_origin_ok("http://192.168.0.7", "192.168.0.7"));
    CHECK(devui_local_origin_ok("http://placa.local:80", "Placa.local:80"));
    CHECK(!devui_local_origin_ok("https://192.168.0.7", "192.168.0.7"));
    CHECK(!devui_local_origin_ok("http://192.168.0.70", "192.168.0.7"));
    CHECK(!devui_local_origin_ok("http://192.168.0.7", "192.168.0.70"));
    /* never through the app's open AP (§10.2 item 12) */
    CHECK(route("GET", "/_devui/login", "192.168.4.1", NULL, NULL, NULL, false, true) == DEVUI_LOCAL_R_403);
    /* with the login */
    CHECK(login_with(pw, ck, &retry) == DEVUI_OK);
    CHECK(route("GET", "/_devui/env", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_ENV);
    CHECK(route("GET", "/_devui/v1.js", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_LIB);
    CHECK(route("GET", "/_devui/contract.js", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_LIB_CONTRACT);
    CHECK(route("POST", "/_devui/contract.js", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_405);
    CHECK(route("GET", "/_devui/thing.js", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_LIB_THING);
    CHECK(route("GET", "/_devui/bind.js", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_LIB_BIND);
    CHECK(route("GET", "/_devui/schema.js", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_404);
    CHECK(route("GET", "/_devui/direct.js", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_404);
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://192.168.0.7", ck, "devui-web.1", true, false) ==
          DEVUI_LOCAL_R_WS);
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://192.168.0.7", ck, "devui.1", true, false) ==
          DEVUI_LOCAL_R_403);
    /* the subprotocol is a token of the list, never a piece of another one */
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://192.168.0.7", ck, "x, devui-web.1", true, false) ==
          DEVUI_LOCAL_R_WS);
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://192.168.0.7", ck, "devui-web.1 ,x", true, false) ==
          DEVUI_LOCAL_R_WS);
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://192.168.0.7", ck, "xdevui-web.1", true, false) ==
          DEVUI_LOCAL_R_403);
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://192.168.0.7", ck, "devui-web.10", true, false) ==
          DEVUI_LOCAL_R_403);
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://192.168.0.7", ck, "devui-web.1x, y", true, false) ==
          DEVUI_LOCAL_R_403);
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://evil.example", ck, "devui-web.1", true, false) ==
          DEVUI_LOCAL_R_403);
    CHECK(route("GET", "/_devui/ws", "192.168.0.7", "http://192.168.0.7", ck, "devui-web.1", false, false) ==
          DEVUI_LOCAL_R_404);
    CHECK(route("GET", "/_devui/ticket", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_404);
    CHECK(route("GET", "/.well-known/x", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_404);
    CHECK(route("GET", "/../index.html", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_404);
    CHECK(route("POST", "/index.html", "192.168.0.7", "http://192.168.0.7", ck, NULL, false, false) ==
          DEVUI_LOCAL_R_405);
    CHECK(route("GET", "/nada.html", "192.168.0.7", NULL, ck, NULL, false, false) == DEVUI_LOCAL_R_404);
    r.cookie = ck;
    CHECK(devui_local_route(&L, &r, &f) == DEVUI_LOCAL_R_FILE);
    CHECK(f.len == 3 && memcmp(bundle + f.offset, "JSX", 3) == 0);
    CHECK_STREQ(f.type, "text/javascript; charset=utf-8");
    r.path = "/";
    CHECK(devui_local_route(&L, &r, &f) == DEVUI_LOCAL_R_FILE);
    CHECK(f.len == 5 && memcmp(bundle + f.offset, "HTMLZ", 5) == 0);
    CHECK_STREQ(f.type, "text/html; charset=utf-8");
    /* a container cut short, or none */
    CHECK(!devui_local_find(bundle, 20, "index.html", &f));
    CHECK(!devui_local_find(NULL, 0, "index.html", &f));
    CHECK(devui_local_find(bundle, bundle_len, "js/app.js", &f));
    CHECK(!devui_local_find(bundle, bundle_len - 1, "js/app.js", &f));
}

/* --- the tabs ------------------------------------------------------------------------------------------------------------ */

static void frame(uint8_t *f, uint8_t type, uint8_t flags, uint16_t dev, uint32_t id)
{
    devui_hdr_t h = {type, flags, dev, id};
    devui_hdr_encode(&h, f);
}

static void feed(int handle, uint8_t type, uint8_t flags, uint16_t dev, uint32_t id, const char *payload)
{
    uint8_t f[600];
    size_t n = payload != NULL ? strlen(payload) : 0;
    frame(f, type, flags, dev, id);
    if (n > 0) { /* memcpy with NULL is undefined even for 0 bytes (UBSan, the frames with no payload) */
        memcpy(f + 8, payload, n);
    }
    devui_local_feed(&L, handle, f, 8 + n);
}

/* the TLV of type t in a sent frame; NULL when absent */
static const uint8_t *tlv(const sent_t *s, uint8_t t, uint16_t *len)
{
    devui_tlv_iter_t it;
    devui_tlv_t v;
    devui_tlv_iter_init(&it, s->f + 8, s->len - 8);
    while (devui_tlv_next(&it, &v) == DEVUI_TLV_OK) {
        if (v.type == t) {
            *len = v.len;
            return v.value;
        }
    }
    return NULL;
}

static bool is_error(const sent_t *s, uint16_t code, uint32_t id)
{
    devui_hdr_t h;
    uint16_t len = 0;
    const uint8_t *v;
    if (!devui_hdr_decode(s->f, s->len, &h) || h.type != DEVUI_T_ERROR || h.id != id) {
        return false;
    }
    v = tlv(s, DEVUI_TLV_ERROR_CODE, &len);
    return v != NULL && len == 2 && devui_get_u16(v) == code;
}

static bool is_ack(const sent_t *s, uint32_t id, uint8_t level)
{
    devui_hdr_t h;
    uint16_t len = 0;
    const uint8_t *v;
    if (!devui_hdr_decode(s->f, s->len, &h) || h.type != DEVUI_T_ACK || h.id != id) {
        return false;
    }
    v = tlv(s, DEVUI_TLV_ACK_LEVEL, &len);
    return v != NULL && len == 1 && v[0] == level;
}

static void test_tabs(void)
{
    char pw[17], ck[120], ck2[120];
    uint32_t retry;
    uint16_t s1 = 0, s2 = 0, s3 = 0;
    uint8_t login[16] = {0};
    devui_hdr_t h;
    uint16_t len = 0;
    const uint8_t *v;
    clock_ms = 500000;
    setup(2);
    password(pw);
    CHECK(login_with(pw, ck, &retry) == DEVUI_OK);
    CHECK(login_with(pw, ck2, &retry) == DEVUI_OK);
    CHECK(devui_local_open(&L, 7, "devui_l=00112233445566778899aabbccddeeff", &s1) == DEVUI_LOCAL_ERR_DENIED);
    /* the first tab: session 0x8000, its WELCOME, then the event */
    CHECK(devui_local_open(&L, 7, ck, &s1) == DEVUI_OK);
    CHECK(s1 == 0x8000u);
    CHECK(n_sent == 1 && sent[0].handle == 7 && devui_hdr_decode(sent[0].f, sent[0].len, &h));
    CHECK(h.type == DEVUI_LOCAL_T_WELCOME && h.id == 1 && h.session == 0);
    v = tlv(&sent[0], DEVUI_TLV_ROLE, &len);
    CHECK(v != NULL && len == 1 && v[0] == DEVUI_LOCAL_ROLE);
    v = tlv(&sent[0], DEVUI_LOCAL_TLV_CAN_SEND, &len);
    CHECK(v != NULL && len == 1 && v[0] == 1);
    v = tlv(&sent[0], DEVUI_LOCAL_TLV_PRESENCE, &len);
    CHECK(v != NULL && len == 1 && v[0] == 1);
    v = tlv(&sent[0], DEVUI_TLV_USER_PSEUDONYM, &len);
    CHECK(v != NULL && len == 8);
    v = tlv(&sent[0], DEVUI_TLV_BUNDLE_HASH, &len);
    CHECK(v != NULL && len == 32 && memcmp(v, bundle_hash, 32) == 0);
    v = tlv(&sent[0], DEVUI_TLV_MAX_RX_FRAME, &len);
    CHECK(v != NULL && len == 2 && devui_get_u16(v) == 64);
    v = tlv(&sent[0], DEVUI_TLV_MAX_RX_MSG, &len);
    CHECK(v != NULL && len == 4 && devui_get_u32(v) == 200);
    CHECK(n_sess == 1 && sess_ev[0].session == 0x8000u && sess_ev[0].open);
    CHECK(devui_local_session_open(&L, 0x8000u, NULL));
    /* the second, of another login: the next number, another pseudonym; the third does not fit */
    CHECK(devui_local_open(&L, 8, ck2, &s2) == DEVUI_OK);
    CHECK(s2 == 0x8001u);
    CHECK(n_sess == 2 && memcmp(sess_ev[0].user, sess_ev[1].user, 8) != 0);
    CHECK(devui_local_open(&L, 9, ck, &s3) == DEVUI_LOCAL_ERR_FULL);
    CHECK(devui_local_tabs(&L) == 2);

    /* the control of T9.2: a local session with a number of the cloud's range is refused */
    CHECK(devui_local_session_close(&L, 0x8001u, 0) == DEVUI_OK);
    reset_events();
    CHECK(devui_local_attach(&L, 9, 0x0005u, login) == DEVUI_LOCAL_ERR_RANGE);
    CHECK(devui_local_attach(&L, 9, 0x7FFFu, login) == DEVUI_LOCAL_ERR_RANGE);
    CHECK(devui_local_attach(&L, 9, 0x0000u, login) == DEVUI_LOCAL_ERR_RANGE);
    CHECK(devui_local_attach(&L, 9, 0xFFFFu, login) == DEVUI_LOCAL_ERR_RANGE);
    CHECK(n_sent == 0 && n_sess == 0 && devui_local_tabs(&L) == 1);
    CHECK(devui_local_send(&L, 0x0005u, DEVUI_F_TEXT, (const uint8_t *)"x", 1) == DEVUI_LOCAL_ERR_RANGE);
    CHECK(devui_local_send(&L, 0x8001u, DEVUI_F_TEXT, (const uint8_t *)"x", 1) == DEVUI_LOCAL_ERR_NOT_OPEN);
    CHECK(!devui_local_session_open(&L, 0x0005u, NULL));
    CHECK(devui_local_attach(&L, 9, 0x8000u, login) == DEVUI_ERR); /* already open */
    /* a number closed less than 10 s ago is skipped; 0xFFFE wraps to 0x8000 (taken) and on */
    CHECK(devui_local_open(&L, 9, ck, &s3) == DEVUI_OK);
    CHECK(s3 == 0x8002u);
    devui_local_closed(&L, 9);
    CHECK(n_sess == 2 && sess_ev[1].session == 0x8002u && !sess_ev[1].open);
    L.last_session = 0x8001u; /* the next candidate is 0x8002, closed just now: skipped */
    CHECK(devui_local_open(&L, 9, ck, &s3) == DEVUI_OK);
    CHECK(s3 == 0x8003u);
    devui_local_closed(&L, 9);
    clock_ms += DEVUI_LOCAL_REUSE_MS; /* 10 s later it may be given again */
    L.last_session = 0x8001u;
    CHECK(devui_local_open(&L, 9, ck, &s3) == DEVUI_OK);
    CHECK(s3 == 0x8002u);
    devui_local_closed(&L, 9);
    /* after 0xFFFE comes 0x8000 (open: skipped), then 0x8001 */
    clock_ms += DEVUI_LOCAL_REUSE_MS;
    L.last_session = 0xFFFEu;
    CHECK(devui_local_open(&L, 9, ck, &s3) == DEVUI_OK);
    CHECK(s3 == 0x8001u);
    devui_local_closed(&L, 9);
    reset_events();

    /* DATA from the tab: delivered with its session and the tab's conn, then ACK level 1 */
    feed(7, DEVUI_T_DATA, DEVUI_F_TEXT, 0, 1, "{\"led\":true}");
    CHECK(n_data == 1 && data_ev[0].session == 0x8000u && data_ev[0].id == 1 && data_ev[0].flags == DEVUI_F_TEXT);
    CHECK((data_ev[0].conn & DEVUI_LOCAL_CONN_BIT) != 0 && data_ev[0].len == 12);
    CHECK(n_sent == 1 && is_ack(&sent[0], 1, 1));
    /* ACK_REQ: level 2, after the callback */
    feed(7, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 0, 2, "a");
    CHECK(n_data == 2 && acks_at_callback == 1 && n_sent == 2 && is_ack(&sent[1], 2, 2));
    /* REQUEST: no ACK; the reply goes with REPLY and the request's id */
    feed(7, DEVUI_T_DATA, DEVUI_F_REQUEST | DEVUI_F_TEXT, 0, 3, "q");
    CHECK(n_data == 3 && data_ev[2].flags == (DEVUI_F_REQUEST | DEVUI_F_TEXT) && n_sent == 2);
    CHECK(devui_local_reply(&L, 0x8000u, data_ev[2].conn, 3, DEVUI_F_TEXT, (const uint8_t *)"r", 1) == DEVUI_OK);
    CHECK(n_sent == 3 && devui_hdr_decode(sent[2].f, sent[2].len, &h) && h.type == DEVUI_T_DATA && h.id == 3 &&
          h.flags == (DEVUI_F_REPLY | DEVUI_F_TEXT) && sent[2].len == 9 && sent[2].f[8] == 'r');
    /* the answer that only read (P91): a local tab gets it as any other */
    CHECK(devui_local_reply(&L, 0x8000u, data_ev[2].conn, 3, DEVUI_F_TEXT | DEVUI_F_READ_ONLY, (const uint8_t *)"s", 1) ==
          DEVUI_OK);
    CHECK(n_sent == 4 && devui_hdr_decode(sent[3].f, sent[3].len, &h) && h.flags == (DEVUI_F_REPLY | DEVUI_F_TEXT));
    CHECK(devui_local_reply(&L, 0x8000u, data_ev[2].conn + 1u, 3, 0, (const uint8_t *)"r", 1) ==
          DEVUI_LOCAL_ERR_STALE);
    /* pieces (MORE), joined */
    reset_events();
    feed(7, DEVUI_T_DATA, DEVUI_F_MORE | DEVUI_F_TEXT, 0, 4, "abc");
    feed(7, DEVUI_T_DATA, DEVUI_F_MORE | DEVUI_F_TEXT, 0, 4, "def");
    CHECK(n_data == 0);
    feed(7, DEVUI_T_DATA, DEVUI_F_TEXT, 0, 4, "g");
    CHECK(n_data == 1 && data_ev[0].len == 7 && memcmp(data_ev[0].data, "abcdefg", 7) == 0 &&
          data_ev[0].flags == DEVUI_F_TEXT && data_ev[0].id == 4);
    CHECK(n_sent == 1 && is_ack(&sent[0], 4, 1));
    /* past MAX_RX_MSG (200): 4413 once, the rest dropped with no other ERROR */
    reset_events();
    {
        char big[51]; /* 8 + 50 B: inside MAX_RX_FRAME (64); five of them pass MAX_RX_MSG (200) */
        int i;
        memset(big, 'x', sizeof big - 1);
        big[sizeof big - 1] = '\0';
        for (i = 0; i < 5; i++) {
            feed(7, DEVUI_T_DATA, DEVUI_F_MORE, 0, 5, big);
        }
        feed(7, DEVUI_T_DATA, 0, 0, 5, "end");
        CHECK(n_data == 0 && n_sent == 1 && is_error(&sent[0], DEVUI_CODE_TOO_LARGE, 5));
    }
    /* a frame above MAX_RX_FRAME (64): 4413 */
    reset_events();
    {
        char big[70];
        memset(big, 'y', sizeof big - 1);
        big[sizeof big - 1] = '\0';
        feed(7, DEVUI_T_DATA, 0, 0, 6, big);
        CHECK(n_data == 0 && n_sent == 1 && is_error(&sent[0], DEVUI_CODE_TOO_LARGE, 6));
    }
    /* what the tab may not send: 4400 */
    reset_events();
    feed(7, DEVUI_T_DATA, 0, 1, 7, "d"); /* device field not 0 */
    feed(7, DEVUI_T_DATA, 0, 0, 7, "d"); /* fine: id 7 */
    feed(7, DEVUI_T_DATA, 0, 0, 7, "d"); /* the same id again */
    feed(7, DEVUI_T_DATA, DEVUI_F_REPLY, 0, 8, "d");
    feed(7, DEVUI_T_DATA, DEVUI_F_STATE, 0, 9, "d");
    feed(7, DEVUI_T_DATA, DEVUI_F_E2E, 0, 10, "d");
    feed(7, DEVUI_LOCAL_T_WELCOME, 0, 0, 11, NULL);
    feed(7, DEVUI_T_ACK, 0, 0, 12, NULL);
    CHECK(n_data == 1);
    CHECK(n_sent == 8);
    CHECK(is_error(&sent[0], DEVUI_CODE_BAD_FRAME, 7));
    CHECK(is_ack(&sent[1], 7, 1));
    CHECK(is_error(&sent[2], DEVUI_CODE_BAD_FRAME, 7));
    CHECK(is_error(&sent[3], DEVUI_CODE_BAD_FRAME, 8));
    CHECK(is_error(&sent[4], DEVUI_CODE_BAD_FRAME, 9));
    CHECK(is_error(&sent[5], DEVUI_CODE_BAD_FRAME, 10));
    CHECK(is_error(&sent[6], DEVUI_CODE_BAD_FRAME, 11));
    CHECK(is_error(&sent[7], DEVUI_CODE_BAD_FRAME, 12));
    /* too short: 4400 with id 0; an unknown type: ignored; PING: PONG; TOKEN: ignored */
    reset_events();
    {
        uint8_t shortf[3] = {0x20, 0, 0};
        devui_local_feed(&L, 7, shortf, sizeof shortf);
    }
    feed(7, 0x45, 0, 0, 20, NULL);
    feed(7, DEVUI_LOCAL_T_PING, 0, 0, 0, NULL);
    feed(7, DEVUI_LOCAL_T_TOKEN, 0, 0, 21, "x.y.z");
    CHECK(n_sent == 2 && is_error(&sent[0], DEVUI_CODE_BAD_FRAME, 0));
    CHECK(devui_hdr_decode(sent[1].f, sent[1].len, &h) && h.type == DEVUI_LOCAL_T_PONG && h.id == 0);
    CHECK(n_data == 0);
    /* WANT_STATE, id 0, whatever the ids before it: ignored where nobody listens for it; else told to the port, never to the
     * app, with no answer of its own; refused for another device */
    reset_events();
    feed(7, DEVUI_LOCAL_T_WANT_STATE, 0, 0, 0, NULL);
    CHECK(n_want == 0 && n_data == 0 && n_sent == 0);
    devui_local_on_want(&L, e_want);
    feed(7, DEVUI_LOCAL_T_WANT_STATE, 0, 0, 0, NULL);
    CHECK(n_want == 1 && n_data == 0 && n_sent == 0);
    feed(7, DEVUI_LOCAL_T_WANT_STATE, 0, 1, 0, NULL);
    CHECK(n_want == 1 && n_sent == 1 && is_error(&sent[0], DEVUI_CODE_BAD_FRAME, 0));

    /* the board's DATA: to one tab, to all (session 0), STATE kept, ids rising per tab */
    CHECK(devui_local_open(&L, 8, ck2, &s2) == DEVUI_OK);
    reset_events();
    CHECK(devui_local_send(&L, s1, DEVUI_F_TEXT | DEVUI_F_STATE | DEVUI_F_REQUEST, (const uint8_t *)"s", 1) ==
          DEVUI_OK);
    CHECK(n_sent == 1 && sent[0].handle == 7 && devui_hdr_decode(sent[0].f, sent[0].len, &h) &&
          h.type == DEVUI_T_DATA && h.flags == (DEVUI_F_TEXT | DEVUI_F_STATE) && h.session == 0 && h.id == 2);
    CHECK(devui_local_send(&L, 0, 0, (const uint8_t *)"b", 1) == DEVUI_OK);
    CHECK(n_sent == 3 && sent[1].handle != sent[2].handle);
    {
        uint8_t big[4097] = {0};
        CHECK(devui_local_send(&L, s1, 0, big, sizeof big) == DEVUI_LOCAL_ERR_SIZE);
    }
    /* the app closes a session: the socket closes with its reason, and no event */
    reset_events();
    CHECK(devui_local_session_close(&L, s2, 4405) == DEVUI_OK);
    CHECK(n_closes == 1 && closes[0].handle == 8 && closes[0].code == 4405 && n_sess == 0);
    devui_local_closed(&L, 8); /* the port's close that follows: nothing more */
    CHECK(n_sess == 0);
    CHECK(devui_local_session_close(&L, s2, 0) == DEVUI_LOCAL_ERR_NOT_OPEN);
    CHECK(devui_local_session_close(&L, 3, 0) == DEVUI_LOCAL_ERR_RANGE);
    /* closed from inside the data callback: no ACK to a tab that is gone */
    reset_events();
    close_in_callback = true;
    feed(7, DEVUI_T_DATA, 0, 0, 30, "z");
    close_in_callback = false;
    CHECK(n_data == 1 && n_sent == 0 && n_closes == 1 && closes[0].code == 4405);
    CHECK(devui_local_tabs(&L) == 0);
    /* a silent tab is closed by the tick, with its event */
    CHECK(devui_local_open(&L, 11, ck, &s1) == DEVUI_OK);
    reset_events();
    clock_ms += DEVUI_LOCAL_SILENT_MS - 1u;
    devui_local_tick(&L);
    CHECK(n_closes == 0);
    feed(11, DEVUI_LOCAL_T_PING, 0, 0, 0, NULL);
    clock_ms += DEVUI_LOCAL_SILENT_MS - 1u;
    devui_local_tick(&L);
    CHECK(n_closes == 0);
    clock_ms += 1u;
    devui_local_tick(&L);
    CHECK(n_closes == 1 && n_sess == 1 && !sess_ev[0].open);
    /* a logout ends the login at once, with no event (the HTTP server's task may call it); its tabs close with 4401 at
     * the next tick, in the task of the tabs */
    CHECK(devui_local_open(&L, 12, ck, &s1) == DEVUI_OK);
    CHECK(devui_local_open(&L, 13, ck2, &s2) == DEVUI_OK);
    reset_events();
    devui_local_logout(&L, ck);
    CHECK(!devui_local_cookie_ok(&L, ck));
    CHECK(n_closes == 0 && n_sess == 0 && n_sent == 0);
    devui_local_tick(&L);
    CHECK(n_closes == 1 && closes[0].handle == 12 && closes[0].code == DEVUI_CODE_UNAUTHENTICATED);
    CHECK(n_sess == 1 && sess_ev[0].session == s1 && !sess_ev[0].open);
    CHECK(devui_local_tabs(&L) == 1);
    /* a login that left for a new one (the 5th) or expired takes its tabs with it, at the tick */
    {
        char ck3[120];
        int i;
        clock_ms += 1u;
        CHECK(login_with(pw, ck, &retry) == DEVUI_OK);
        CHECK(devui_local_cookie_ok(&L, ck2));
        reset_events();
        for (i = 0; i < (int)DEVUI_LOCAL_LOGINS - 1; i++) {
            clock_ms += 1u;
            CHECK(login_with(pw, ck3, &retry) == DEVUI_OK);
        }
        CHECK(!devui_local_cookie_ok(&L, ck2)); /* the oldest, ck2's, left */
        devui_local_tick(&L);
        CHECK(n_closes == 1 && closes[0].handle == 13 && closes[0].code == DEVUI_CODE_UNAUTHENTICATED);
        CHECK(devui_local_tabs(&L) == 0);
        CHECK(devui_local_open(&L, 13, ck3, &s2) == DEVUI_OK);
        reset_events();
        clock_ms += (uint64_t)DEVUI_LOCAL_LOGIN_TTL_S * 1000u;
        feed(13, DEVUI_LOCAL_T_PING, 0, 0, 0, NULL); /* alive, but its login is past */
        devui_local_tick(&L);
        CHECK(n_closes == 1 && closes[0].handle == 13 && closes[0].code == DEVUI_CODE_UNAUTHENTICATED);
        CHECK(devui_local_tabs(&L) == 0);
        clock_ms += 1u;
        CHECK(login_with(pw, ck2, &retry) == DEVUI_OK);
        CHECK(devui_local_open(&L, 13, ck2, &s2) == DEVUI_OK);
        reset_events();
    }
    /* a new password closes every tab with 4401; devui_stop drops the rest with 1001 */
    reset_events();
    CHECK(devui_local_secret_new(&L) == DEVUI_OK);
    CHECK(n_closes == 1 && closes[0].handle == 13 && closes[0].code == DEVUI_CODE_UNAUTHENTICATED);
    CHECK(devui_local_tabs(&L) == 0);
}

/* GET /_devui/env with the account's preferences (§13l.4, P83): null with none, the two texts of the last PREFS with
 * them, null for a text out of its rule (never a byte JSON would need to escape), and nothing when the buffer is short. */
static void test_env(void)
{
    char out[DEVUI_LOCAL_ENV_MAX];
    devui_prefs_frame_t p;
    size_t n;
    n = devui_local_env(out, sizeof out, NULL);
    CHECK(n == strlen(DEVUI_LOCAL_ENV) && strcmp(out, DEVUI_LOCAL_ENV) == 0);
    CHECK(strcmp(out, "{\"mode\":\"local\",\"portalOrigins\":[],\"locale\":null,\"time_zone\":null}") == 0);
    memset(&p, 0, sizeof p);
    memcpy(p.time_zone, "America/Sao_Paulo", sizeof "America/Sao_Paulo");
    memcpy(p.posix_tz, "<-03>3", sizeof "<-03>3");
    memcpy(p.locale, "pt-BR", sizeof "pt-BR");
    n = devui_local_env(out, sizeof out, &p);
    CHECK(strcmp(out, "{\"mode\":\"local\",\"portalOrigins\":[],\"locale\":\"pt-BR\",\"time_zone\":"
                      "\"America/Sao_Paulo\"}") == 0 &&
          n == strlen(out));
    /* the longest texts fit in DEVUI_LOCAL_ENV_MAX */
    memset(p.time_zone, 'A', DEVUI_TIME_ZONE_MAX);
    p.time_zone[DEVUI_TIME_ZONE_MAX] = '\0';
    memcpy(p.locale, "pt-BR-abcdefgh-ijklmnop-qrstuvwx-yz", sizeof "pt-BR-abcdefgh-ijklmnop-qrstuvwx-yz");
    CHECK(strlen(p.locale) == DEVUI_LOCALE_MAX);
    n = devui_local_env(out, sizeof out, &p);
    CHECK(n > 0 && n < sizeof out && strstr(out, "\"pt-BR-abcdefgh-ijklmnop-qrstuvwx-yz\"") != NULL);
    /* a text out of its rule is null: a quote never reaches the JSON */
    memcpy(p.time_zone, "A\"B", sizeof "A\"B");
    memcpy(p.locale, "pt-BR", sizeof "pt-BR");
    n = devui_local_env(out, sizeof out, &p);
    CHECK(strcmp(out, "{\"mode\":\"local\",\"portalOrigins\":[],\"locale\":\"pt-BR\",\"time_zone\":null}") == 0);
    /* short: nothing, and an empty text */
    CHECK(devui_local_env(out, 20, &p) == 0 && out[0] == '\0');
    CHECK(devui_local_env(out, n, &p) == 0 && devui_local_env(out, n + 1u, &p) == n);
}

int main(void)
{
    make_bundle();
    test_secret();
    test_login();
    test_proof_vector();
    test_route();
    test_tabs();
    test_env();
    return TEST_RESULT();
}

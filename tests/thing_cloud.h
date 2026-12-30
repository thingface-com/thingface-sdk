#ifndef THING_CLOUD_H
#define THING_CLOUD_H

/* A cloud, a transport and the port of a board with a schema of format 2, in one thread and with a clock of the test's, for the
 * tests of the engine (test_conn_thing.c, arduino/test_thing8266.cpp, thing/real.h) and test_thing_threads.c, of two threads:
 * what they include, and only they. What one thread keeps and the other looks at goes by SHARED, which that one makes atomic.
 * `inline`: each uses some of them. C, and C++ too. */

#include <stdlib.h>

#include "devui/devui_conn_thing.h"
#include "devui_test.h"
#ifdef __cplusplus
extern "C" {
#endif
#include "sha256.h"
#ifdef __cplusplus
}
#endif

#ifndef SHARED
#define SHARED(type) type
#endif

#ifdef DEVUI_PGM
void *memcpy_P(void *dst, const void *src, size_t n)
{
    return memcpy(dst, src, n);
}
#endif

#define SENT 128
typedef struct {
    uint8_t type, flags;
    uint16_t session;
    uint32_t id;
    size_t n;
    uint8_t p[1200];
} frame_t;

static struct {
    SHARED(uint64_t) now;
    uint32_t rng;
    frame_t sent[SENT];
    int n;
    int closes, app_data, wakes_sdk, wakes_program;
    char log[8000];
    int refuse_take; /* the port has no room for this many messages of the screen */
    int replies_full; /* nor for this many answers */
    /* the pages of the board itself */
    frame_t local[SENT];
    int locals;
    uint16_t msgs; /* the cloud's quota of messages and of bytes a second, in a DATA and an answer; 0: none */
    uint32_t bytes;
    void (*on_send)(void); /* once: the program's task runs while a message is on its way out */
    size_t left; /* bytes other than 0 where the last DATA came, once the connection was done with it */
} f;
static devui_conn_t *c;
static devui_hal_t hal;
static devui_conn_config_t cfg;
static devui_conn_events_t ev;
static uint32_t cloud_id;
static struct {
    uint8_t b[400];
    size_t n;
} tl;

static inline int t_connect(void *x, const char *host, const char *id)
{
    (void)x, (void)host, (void)id;
    return DEVUI_OK;
}

static inline int t_send(void *x, const uint8_t *b, size_t n)
{
    devui_hdr_t h;
    (void)x;
    CHECK(devui_hdr_decode(b, n, &h) && n - DEVUI_HDR_SIZE <= sizeof f.sent[0].p);
    if (f.n < SENT && h.type != DEVUI_T_CREDIT) { /* what the connection gives back is not looked at */
        frame_t *s = &f.sent[f.n++];
        s->type = h.type;
        s->flags = h.flags;
        s->session = h.session;
        s->id = h.id;
        s->n = n - DEVUI_HDR_SIZE;
        memcpy(s->p, b + DEVUI_HDR_SIZE, s->n);
    }
    if (f.on_send != NULL) {
        void (*const run)(void) = f.on_send;
        f.on_send = NULL;
        run();
    }
    return DEVUI_OK;
}

static inline void t_close(void *x, uint16_t code)
{
    (void)x, (void)code;
    f.closes++;
}

static inline int s_load(void *x, const char *key, void *buf, size_t *n)
{
    (void)x;
    if (strcmp(key, DEVUI_STORE_OWNER_GEN_KEY) == 0 && *n >= 4) {
        devui_put_u32((uint8_t *)buf, 7);
        *n = 4;
        return DEVUI_OK;
    }
    return DEVUI_ERR_NOT_FOUND;
}

static inline int s_store(void *x, const char *key, const void *buf, size_t n)
{
    (void)x, (void)key, (void)buf, (void)n;
    return DEVUI_OK;
}

static inline int c_random(void *x, uint8_t *out, size_t n)
{
    (void)x;
    while (n-- > 0) {
        f.rng = f.rng * 1103515245u + 12345u;
        *out++ = (uint8_t)(f.rng >> 16);
    }
    return DEVUI_OK;
}

static inline int c_sha256(void *x, const uint8_t *d, size_t n, uint8_t out[32])
{
    (void)x;
    test_sha256(d, n, out);
    return DEVUI_OK;
}

static inline int c_pubkey(void *x, uint8_t out[65])
{
    (void)x;
    memset(out, 7, 65);
    out[0] = 4;
    return DEVUI_OK;
}

static inline int c_sign(void *x, const uint8_t h[32], uint8_t sig[64])
{
    (void)x;
    memcpy(sig, h, 32);
    memcpy(sig + 32, h, 32);
    return DEVUI_OK;
}

static inline uint64_t k_now(void *x)
{
    (void)x;
    return f.now;
}

static inline void l_write(void *x, devui_log_level_t level, const char *m)
{
    (void)x, (void)level;
    if (strlen(f.log) + strlen(m) + 2 < sizeof f.log) {
        strcat(strcat(f.log, m), "\n");
    }
}

static inline void e_data(void *x, uint16_t s, uint32_t id, uint8_t flags, const uint8_t *d, size_t n)
{
    (void)x, (void)s, (void)id, (void)flags, (void)d, (void)n;
    f.app_data++;
}

#ifndef THING_CLOUD_OWN_SECONDS
uint32_t devui_thing_now_s(void)
{
    return (uint32_t)(f.now / 1000u);
}
#endif

/* ---- the port ----------------------------------------------------------------------------------------------------------- */

static inline void to_local(uint8_t flags, uint16_t session, uint32_t id, const uint8_t *m, size_t n)
{
    if (f.locals < SENT) {
        frame_t *l = &f.local[f.locals++];
        l->flags = flags;
        l->session = session;
        l->id = id;
        l->n = n;
        memcpy(l->p, m, n);
    }
}

static inline size_t p_pending(void *x)
{
    (void)x;
    return 0;
}

static inline bool p_take(void *x, size_t need)
{
    (void)x, (void)need;
    if (f.refuse_take > 0) {
        f.refuse_take--;
        return false;
    }
    return true;
}

static inline void p_done(void *x, size_t need)
{
    (void)x, (void)need;
}

static inline bool p_local(void *x, const uint8_t *m, size_t n, bool state)
{
    (void)x;
    to_local(state ? DEVUI_F_STATE : 0u, 0, 0, m, n);
    return true;
}

static inline int p_reply(void *x, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *d, size_t n)
{
    (void)x;
    if (session >= DEVUI_SESSION_LOCAL_MIN) {
        to_local((uint8_t)(flags | DEVUI_F_REPLY), session, id, d, n);
        return DEVUI_OK;
    }
    if (f.replies_full > 0) {
        f.replies_full--;
        return DEVUI_ERR_QUEUE_FULL;
    }
    return devui_conn_reply(c, conn, session, id, flags, d, n);
}

/* ---- the cloud ------------------------------------------------------------------------------------------------------------ */

static inline void put(uint8_t type, uint64_t v, uint16_t len)
{
    uint8_t x[8];
    devui_put_u64(x, v);
    CHECK(devui_tlv_put(tl.b, sizeof tl.b, &tl.n, type, x, len));
}

static inline void feed(uint8_t type, uint8_t flags, uint16_t session, uint32_t id, const uint8_t *p, size_t n)
{
    uint8_t *b = (uint8_t *)malloc(n + DEVUI_HDR_SIZE); /* the exact size, for AddressSanitizer */
    devui_hdr_t h;
    h.type = type;
    h.flags = flags;
    h.session = session;
    h.id = id;
    if (b == NULL) {
        exit(2);
    }
    devui_hdr_encode(&h, b);
    if (n > 0) {
        memcpy(b + DEVUI_HDR_SIZE, p, n);
    }
    devui_conn_on_message(c, b, n + DEVUI_HDR_SIZE);
    if (type == DEVUI_T_DATA) {
        size_t i;
        f.left = 0;
        for (i = 0; i < n; i++) {
            f.left += b[DEVUI_HDR_SIZE + i] != 0;
        }
    }
    free(b);
}

static inline void say(uint8_t type)
{
    feed(type, 0, 0, cloud_id++, tl.b, tl.n);
    tl.n = 0;
}

/* The connection's configuration, for a test to change before board() */
static inline void configure(void)
{
    memset(&f, 0, sizeof f);
    memset(&hal, 0, sizeof hal);
    memset(&cfg, 0, sizeof cfg);
    memset(&ev, 0, sizeof ev);
    tl.n = 0;
    f.now = 100000;
    f.rng = 42;
    hal.transport.connect = t_connect;
    hal.transport.send = t_send;
    hal.transport.close = t_close;
    hal.storage.load = s_load;
    hal.storage.store = s_store;
    hal.crypto.random = c_random;
    hal.crypto.sha256 = c_sha256;
    hal.crypto.public_key = c_pubkey;
    hal.crypto.sign = c_sign;
    hal.clock.now_ms = k_now;
    hal.log.write = l_write;
    cfg.host = "gw.thingface.com";
    cfg.sdk_version = "0";
    cfg.chip = "x";
    cfg.max_rx_frame = 1024;
    cfg.max_rx_msg = 1024;
    cfg.session_window = 4096;
    cfg.max_tx_msg = 1014;
    cfg.max_sessions = 4;
    cfg.boot_id = 0xB0071D00u;
    ev.data = e_data;
}

static inline void hello(void)
{
    static const uint8_t nonce[32] = {1};
    int i;
    if (c->state == DEVUI_CONN_STOPPED) {
        devui_conn_start(c, DEVUI_START_DELIBERATE);
    }
    for (i = 0; i < 20000 && c->state != DEVUI_CONN_CONNECTING; i++) {
        f.now += 100;
        devui_conn_tick(c);
    }
    f.n = 0;
    devui_conn_on_open(c);
    CHECK(devui_tlv_put(tl.b, sizeof tl.b, &tl.n, DEVUI_TLV_NONCE, nonce, 32));
    put(DEVUI_TLV_CONN_ID, 5, 8);
    put(DEVUI_TLV_SERVER_TIME_MS, 1791900000000u + f.now, 8);
    cloud_id = 1;
    say(DEVUI_T_CHALLENGE);
    CHECK(f.n == 1 && f.sent[0].type == DEVUI_T_HELLO);
}

/* per_s 0: a cloud that takes no PUBLISH */
static inline void hello_ack(uint16_t per_s)
{
    put(DEVUI_TLV_OWNED, 1, 1);
    put(DEVUI_TLV_MAX_TX_FRAME, 1024, 2);
    put(DEVUI_TLV_UPLINK_WINDOW, 16384, 4);
    put(DEVUI_TLV_OWNER_GEN, 7, 4);
    if (f.msgs != 0) {
        put(DEVUI_TLV_QUOTA_MSGS_PER_S, f.msgs, 2);
    }
    if (f.bytes != 0) {
        put(DEVUI_TLV_QUOTA_BYTES_PER_S, f.bytes, 4);
    }
    if (per_s != 0) {
        put(DEVUI_TLV_PUBLISH_QUOTA, per_s | (uint32_t)1000 << 16, 4);
    }
    say(DEVUI_T_HELLO_ACK);
    CHECK(c->state == DEVUI_CONN_READY);
    f.n = 0;
}

/* want 2: this cloud does not know WANT_ACTIONS */
static inline void contract_down(uint8_t result, uint8_t watch, uint8_t want)
{
    put(DEVUI_TLV_CONTRACT_RESULT, result, 1);
    put(DEVUI_TLV_WATCH, watch, 1);
    if (want != 2) {
        put(DEVUI_TLV_WANT_ACTIONS, want, 1);
    }
    say(DEVUI_T_CONTRACT);
}

static const uint8_t USER[8] = {0x0A, 0x1B, 0x2C, 0x3D, 0x4E, 0x5F, 0x60, 0x71};

static inline void session(uint16_t s, uint8_t role, uint8_t kind)
{
    if (role != 0) {
        put(DEVUI_TLV_ROLE, role, 1);
    }
    put(DEVUI_TLV_SESSION_KIND, kind, 1);
    CHECK(devui_tlv_put(tl.b, sizeof tl.b, &tl.n, DEVUI_TLV_USER_PSEUDONYM, USER, 8));
    feed(DEVUI_T_SESSION_OPEN, 0, s, cloud_id++, tl.b, tl.n);
    tl.n = 0;
}

static inline void session_end(uint16_t s)
{
    feed(DEVUI_T_SESSION_CLOSE, 0, s, cloud_id++, NULL, 0);
}

/* A DATA with REQUEST; its id. */
static inline uint32_t ask(uint16_t s, const uint8_t *m, size_t n)
{
    feed(DEVUI_T_DATA, DEVUI_F_REQUEST, s, cloud_id, m, n);
    return cloud_id++;
}

static inline void credit(uint16_t s)
{
    if (c->uplink_in_flight != 0) {
        put(DEVUI_TLV_CREDIT_BYTES, c->uplink_in_flight, 4);
        feed(DEVUI_T_CREDIT, 0, s, cloud_id++, tl.b, tl.n);
        tl.n = 0;
    }
}

#endif /* THING_CLOUD_H */

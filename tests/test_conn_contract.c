/* The binary contract on the device's connection (contrato-1.md, P95): devui_conn_contract.c and what devui_conn.c does
 * for it, against a fake cloud, with the generated contract of tests/contract. The rules of the engine itself (what is in
 * a message, and when) are test_contract.c's; that a device with no contract changes in nothing, test_conn_frames.c's. */
#include "devui/devui_conn_contract.h"
#include "devui_test.h"
#include "sha256.h"
#include "thermostat_contract.h"

#include <stdlib.h>

#ifdef DEVUI_PGM
/* the "8266" profile's build: the core's constants are read through memcpy_P (tests/pgm/pgmspace.h) */
void *memcpy_P(void *dst, const void *src, size_t n)
{
    return memcpy(dst, src, n);
}
#endif

#define S DEVUI_CF_SCREEN
#define H DEVUI_CF_HISTORY

/* ---- a fake HAL and port ---------------------------------------------------------------------------------------------- */

#define SENT 64
typedef struct {
    uint8_t type, flags;
    uint16_t session;
    uint32_t id;
    size_t n;
    uint8_t p[4096];
} frame_t;

static struct {
    uint64_t now;
    uint32_t rng;
    frame_t sent[SENT];
    int n;
    int again, closes, connects, app_data, errors, states;
    char log[6000];
    uint8_t gen[4];
    bool has_gen;
    /* the port */
    int depth, locks;
    size_t promised;
    int takes, refuse_take;
    int locals, local_fail;
    uint8_t local[4096];
    size_t local_n;
    bool local_state;
    uint8_t records[64][DEVUI_CONTRACT_RECORD_HEADER + 80];
    uint32_t record_len[64], n_records;
    devui_contract_ask_t ask;
    int asks, storeds;
    uint32_t stored_series, stored_last;
    bool stored_ok;
} f;
static devui_conn_t *c;
static devui_conn_contract_t k;
static devui_hal_t hal;
static devui_conn_config_t cfg;
static devui_conn_events_t ev;

static int t_connect(void *x, const char *host, const char *id)
{
    (void)x, (void)host, (void)id;
    f.connects++;
    return DEVUI_OK;
}
static int t_send(void *x, const uint8_t *b, size_t n)
{
    devui_hdr_t h;
    (void)x;
    CHECK(f.depth == 0); /* never with the lock: a transport may wait */
    if (f.again > 0) {
        f.again--;
        return DEVUI_ERR_AGAIN;
    }
    CHECK(devui_hdr_decode(b, n, &h) && f.n < SENT && n <= DEVUI_CONN_TXBUF);
    if (f.n < SENT) {
        frame_t *s = &f.sent[f.n++];
        s->type = h.type;
        s->flags = h.flags;
        s->session = h.session;
        s->id = h.id;
        s->n = n - DEVUI_HDR_SIZE;
        memcpy(s->p, b + DEVUI_HDR_SIZE, s->n);
    }
    return DEVUI_OK;
}
static void t_close(void *x, uint16_t code)
{
    (void)x, (void)code;
    CHECK(f.depth == 0);
    f.closes++;
}
static int s_load(void *x, const char *key, void *buf, size_t *n)
{
    (void)x;
    if (strcmp(key, DEVUI_STORE_OWNER_GEN_KEY) == 0 && f.has_gen && *n >= 4) {
        memcpy(buf, f.gen, 4);
        *n = 4;
        return DEVUI_OK;
    }
    return DEVUI_ERR_NOT_FOUND;
}
static int s_store(void *x, const char *key, const void *buf, size_t n)
{
    (void)x;
    if (strcmp(key, DEVUI_STORE_OWNER_GEN_KEY) == 0 && n == 4) {
        memcpy(f.gen, buf, 4);
        f.has_gen = true;
    }
    return DEVUI_OK;
}
static int c_random(void *x, uint8_t *out, size_t n)
{
    (void)x;
    while (n-- > 0) {
        f.rng = f.rng * 1103515245u + 12345u;
        *out++ = (uint8_t)(f.rng >> 16);
    }
    return DEVUI_OK;
}
static int c_sha256(void *x, const uint8_t *d, size_t n, uint8_t out[32])
{
    (void)x;
    test_sha256(d, n, out);
    return DEVUI_OK;
}
static int c_pubkey(void *x, uint8_t out[65])
{
    (void)x;
    memset(out, 7, 65);
    out[0] = 4;
    return DEVUI_OK;
}
static int c_sign(void *x, const uint8_t h[32], uint8_t sig[64])
{
    (void)x;
    memcpy(sig, h, 32);
    memcpy(sig + 32, h, 32);
    return DEVUI_OK;
}
static uint64_t k_now(void *x)
{
    (void)x;
    return f.now;
}
static void l_write(void *x, devui_log_level_t level, const char *m)
{
    (void)x, (void)level;
    if (strlen(f.log) + strlen(m) + 2 < sizeof f.log) {
        strcat(strcat(f.log, m), "\n");
    }
}
static void e_data(void *x, uint16_t s, uint32_t id, uint8_t flags, const uint8_t *d, size_t n)
{
    (void)x, (void)s, (void)id, (void)flags, (void)d, (void)n;
    f.app_data++;
}
static void e_error(void *x, uint16_t code, uint16_t s, uint32_t id, uint32_t retry)
{
    (void)x, (void)code, (void)s, (void)id, (void)retry;
    f.errors++;
}

static uint64_t p_now(void *x)
{
    (void)x;
    CHECK(f.depth == 1); /* the clock with the lock taken: it never goes back */
    return f.now;
}
static void p_lock(void *x)
{
    (void)x;
    CHECK(f.depth == 0); /* a mutex that is not recursive */
    f.depth++;
    f.locks++;
}
static void p_unlock(void *x)
{
    (void)x;
    f.depth--;
}
static size_t p_pending(void *x)
{
    (void)x;
    return f.promised;
}
static bool p_take(void *x, size_t need)
{
    (void)x;
    CHECK(f.depth == 0);
    if (f.refuse_take > 0) {
        f.refuse_take--;
        return false;
    }
    CHECK(f.promised + c->txq_len + need <= DEVUI_CONN_TXQ); /* what the core measured holds */
    f.promised += need;
    f.takes++;
    return true;
}
static void p_done(void *x, size_t need)
{
    (void)x;
    f.promised -= need;
}
static bool p_local(void *x, const uint8_t *m, size_t n, bool state)
{
    (void)x;
    CHECK(f.depth == 0);
    if (f.local_fail > 0) {
        f.local_fail--;
        return false;
    }
    memcpy(f.local, m, n);
    f.local_n = n;
    f.local_state = state;
    f.locals++;
    return true;
}
static void p_record(void *x, const uint8_t *r, uint32_t n)
{
    (void)x;
    CHECK(f.depth == 1 && f.n_records < 64 && n <= sizeof f.records[0]);
    memcpy(f.records[f.n_records], r, n);
    f.record_len[f.n_records++] = n;
}
static void p_want(void *x, const devui_contract_ask_t *a)
{
    (void)x;
    CHECK(f.depth == 0);
    f.ask = *a;
    f.asks++;
}
static void p_stored(void *x, uint32_t series, uint32_t last, bool stored)
{
    (void)x;
    CHECK(f.depth == 0);
    f.storeds++;
    f.stored_series = series;
    f.stored_last = last;
    f.stored_ok = stored;
}
static const devui_conn_contract_port_t PORT = {NULL,   p_now,  p_lock,   p_unlock, p_pending, p_take,
                                                p_done, p_local, p_record, p_want,   p_stored};

/* ---- the cloud ------------------------------------------------------------------------------------------------------- */

static uint32_t cloud_id;
typedef struct {
    uint8_t b[400];
    size_t n;
} tlvs_t;
static tlvs_t tl;

static void put(uint8_t type, uint64_t v, uint16_t len)
{
    uint8_t x[8];
    devui_put_u64(x, v);
    CHECK(devui_tlv_put(tl.b, sizeof tl.b, &tl.n, type, x, len));
}

static void feed(uint8_t type, uint8_t flags, uint16_t session, uint32_t id, const uint8_t *p, size_t n)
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
    free(b);
}

static void say(uint8_t type)
{
    feed(type, 0, 0, cloud_id++, tl.b, tl.n);
    tl.n = 0;
}

static void start(void)
{
    memset(&f, 0, sizeof f);
    memset(&hal, 0, sizeof hal);
    memset(&cfg, 0, sizeof cfg);
    memset(&ev, 0, sizeof ev);
    tl.n = 0;
    f.now = 1000;
    f.rng = 42;
    devui_put_u32(f.gen, 7);
    f.has_gen = true;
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
    cfg.max_rx_msg = 4096;
    cfg.session_window = 4096;
    cfg.max_tx_msg = 4096;
    cfg.max_sessions = 4;
    ev.data = e_data;
    ev.error = e_error;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
}

/* From the wait to the HELLO sent; the time that passes is in f.now. */
static void hello(void)
{
    static const uint8_t nonce[32] = {1};
    int i;
    if (c->state == DEVUI_CONN_STOPPED) {
        devui_conn_start(c, DEVUI_START_DELIBERATE);
    }
    for (i = 0; i < 200 && c->state != DEVUI_CONN_CONNECTING; i++) {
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

static uint32_t options_sent(void)
{
    devui_tlv_iter_t it;
    devui_tlv_t t;
    devui_tlv_iter_init(&it, f.sent[0].p, f.sent[0].n);
    while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
        if (t.type == DEVUI_TLV_OPTIONS) {
            return devui_get_u32(t.value);
        }
    }
    return 0;
}

/* per_s 0: a cloud that takes no PUBLISH */
static void hello_ack(uint32_t gen, uint16_t per_s, uint16_t largest)
{
    put(DEVUI_TLV_OWNED, gen != 0, 1);
    put(DEVUI_TLV_MAX_TX_FRAME, 4096, 2);
    put(DEVUI_TLV_UPLINK_WINDOW, 16384, 4);
    if (gen != 0) {
        put(DEVUI_TLV_OWNER_GEN, gen, 4);
    }
    if (per_s != 0) {
        put(DEVUI_TLV_PUBLISH_QUOTA, per_s | (uint32_t)largest << 16, 4);
    }
    say(DEVUI_T_HELLO_ACK);
    CHECK(c->state == DEVUI_CONN_READY);
    f.n = 0;
}

static void result(uint8_t r, uint8_t watch)
{
    put(DEVUI_TLV_CONTRACT_RESULT, r, 1);
    put(DEVUI_TLV_WATCH, watch, 1);
    say(DEVUI_T_CONTRACT);
}

static void session(uint16_t s, uint8_t kind)
{
    put(DEVUI_TLV_ROLE, 1, 1);
    put(DEVUI_TLV_SESSION_KIND, kind, 1);
    feed(DEVUI_T_SESSION_OPEN, 0, s, cloud_id++, tl.b, tl.n);
    tl.n = 0;
}

static void ack(uint8_t r, uint32_t series, uint32_t first, uint32_t last, uint32_t retry)
{
    uint8_t v[13];
    v[0] = r;
    devui_put_u32(v + 1, series);
    devui_put_u32(v + 5, first);
    devui_put_u32(v + 9, last);
    CHECK(devui_tlv_put(tl.b, sizeof tl.b, &tl.n, DEVUI_TLV_HISTORY_ACK, v, 13));
    if (retry != 0) {
        put(DEVUI_TLV_RETRY_AFTER_MS, retry, 4);
    }
    say(DEVUI_T_PUBLISH_ACK);
}

static void refuse(uint32_t id, uint8_t kind, uint32_t retry)
{
    put(DEVUI_TLV_ERROR_CODE, DEVUI_CODE_QUOTA, 2);
    put(DEVUI_TLV_QUOTA_KIND, kind, 1);
    put(DEVUI_TLV_RETRY_AFTER_MS, retry, 4);
    feed(DEVUI_T_ERROR, 0, 0, id, tl.b, tl.n);
    tl.n = 0;
}

static void tick(uint32_t ms)
{
    f.now += ms;
    devui_conn_tick(c);
}

static devui_contract_status_t st(void)
{
    devui_contract_status_t s;
    memset(&s, 0, sizeof s);
    CHECK(devui_conn_contract_status(c, &s));
    return s;
}

/* The one frame sent since the last look: its first byte, and the list is empty again. */
static uint8_t only(uint8_t type)
{
    const uint8_t mark = f.n == 1 && f.sent[0].n > 0 ? f.sent[0].p[0] : 0;
    CHECK(f.n == 1 && f.sent[0].type == type);
    if (f.n != 1) {
        int i;
        for (i = 0; i < f.n; i++) {
            fprintf(stderr, "  %02x %02x %u B, %02x\n", f.sent[i].type, f.sent[i].flags, (unsigned)f.sent[i].n, f.sent[i].p[0]);
        }
    }
    f.n = 0;
    return mark;
}

static ThermostatState state;
static void publish(void)
{
    state.uptime_s = (uint32_t)(f.now / 1000);
    CHECK(devui_conn_contract_publish(&k, &thermostat_contract, &state) == DEVUI_OK);
}

/* A board that publishes from its start, connected to a cloud that takes everything */
static void online(uint8_t watch)
{
    start();
    memset(&state, 0, sizeof state);
    state.temperature = 21.5f;
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, &PORT, 9, 100, c->owner_gen) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    hello();
    hello_ack(7, 20, 4086);
    tick(20);
    CHECK(only(DEVUI_T_CONTRACT) == 0x85);
    result(DEVUI_CONTRACT_OK, watch);
}

/* ---- tests ------------------------------------------------------------------------------------------------------------ */

static void introduction(void)
{
    const frame_t *s = &f.sent[0];
    start();
    CHECK(devui_conn_time_ms(c) == 0);
    CHECK(!devui_conn_contract_flush(c) && !devui_conn_contract_status(c, &(devui_contract_status_t){0}));
    memset(&state, 0, sizeof state);
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, &PORT, 9, 100, c->owner_gen) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    hello();
    CHECK(options_sent() == (0x400u | 0x9Cu));
    hello_ack(7, 20, 4086);
    CHECK(devui_conn_time_ms(c) == 1791900000000u + f.now);
    publish(); /* a sample, before the cloud knows the contract */
    tick(20);
    CHECK(f.n == 1 && s->type == DEVUI_T_CONTRACT && s->flags == 0 && s->session == 0 && s->id == 2);
    CHECK(s->n == 47 + 23 + 11 && devui_get_u16(s->p + 3) == 2 && memcmp(s->p + 5, thermostat_contract.hash, 32) == 0 &&
          memcmp(s->p + 37, "thermostat", 10) == 0);
    CHECK(s->p[47] == 0x86 && devui_get_u32(s->p + 50) == 9 && devui_get_u32(s->p + 54) == 2 && devui_get_u32(s->p + 58) == 7 &&
          devui_get_u64(s->p + 62) == 1791900000000u + f.now);
    CHECK(s->p[70] == 0x87 && devui_get_u16(s->p + 73) == 3 && devui_get_u32(s->p + 75) == 2048 &&
          devui_get_u16(s->p + 79) == DEVUI_CONN_TXQ / 2 - 10);
    f.n = 0;
    tick(20);
    CHECK(f.n == 0); /* nobody watches, and the samples wait for the answer */
    result(DEVUI_CONTRACT_OK, 1);
    tick(20);
    CHECK(f.n == 2 && s->type == DEVUI_T_PUBLISH && s->flags == 0 && s->p[0] == 0xD5 && s->id == 3);
    CHECK(f.sent[1].type == DEVUI_T_PUBLISH && f.sent[1].p[0] == 0xDB && f.sent[1].n == 27 + 3);
    CHECK(c->uplink_in_flight == 0); /* no credit, and none is asked for */
    ack(DEVUI_HISTORY_STORED, 9, 1, 1, 0);
    CHECK(st().first == 2 && !st().pending && f.storeds == 0);
    CHECK(f.locks > 0 && f.depth == 0 && f.promised == 0);
    CHECK(devui_conn_contract_publish(&k, NULL, &state) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, NULL, 9, 100, 7) == DEVUI_ERR_INVALID);
}

/* An older cloud, and one that turned it off: the screen in DATA, only to who has a page open. */
static void in_data(void)
{
    start();
    memset(&state, 0, sizeof state);
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, &PORT, 9, 100, 7) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    hello();
    hello_ack(7, 0, 0);
    publish();
    tick(20);
    session(5, DEVUI_SESSION_KIND_API);
    session(6, DEVUI_SESSION_KIND_DEVICE);
    tick(20);
    CHECK(f.n == 0); /* neither is a page */
    session(1, DEVUI_SESSION_KIND_BROWSER);
    tick(20);
    CHECK(f.n == 1 && f.sent[0].flags == DEVUI_F_STATE && f.sent[0].session == 0 && c->uplink_in_flight == f.sent[0].n);
    CHECK(only(DEVUI_T_DATA) == 0xD5);
    state.wifi_rssi = -40;
    publish();
    tick(2000);
    CHECK(f.sent[0].flags == 0 && only(DEVUI_T_DATA) == 0xD1); /* a change is no state */
    feed(DEVUI_T_SESSION_CLOSE, 0, 5, cloud_id++, NULL, 0); /* not the page */
    state.wifi_rssi = -60;
    publish();
    tick(2000);
    CHECK(only(DEVUI_T_DATA) == 0xD1);
    CHECK(devui_conn_session_close(c, 1, 0) == DEVUI_OK);
    f.n = 0;
    state.wifi_rssi = -20;
    publish();
    tick(2000);
    CHECK(f.n == 0);
    CHECK(st().next == 2 && st().unsent == 1); /* the sample waits */
    session(2, 0);
    k.ops->page(&k, 2, true, 0, DEVUI_SESSION_KIND_BROWSER, NULL); /* one page, however many times it is told */
    feed(DEVUI_T_SESSION_CLOSE, 0, 2, cloud_id++, NULL, 0); /* closed by the cloud */
    state.wifi_rssi = -90;
    publish();
    tick(2000);
    CHECK(f.n == 0);

    online(1);
    publish();
    result(DEVUI_CONTRACT_OFF, 1); /* the cloud turned it off, and nobody has a page */
    f.n = 0;
    tick(20);
    CHECK(f.n == 0);
    session(1, 0);
    tick(400);
    CHECK(only(DEVUI_T_DATA) == 0xD5);
    CHECK(strstr(f.log, "the history is off") != NULL);
}

/* 0xDF is the SDK's, and only that one. */
static void want_whole(void)
{
    uint8_t b = 0xDF, two[2] = {0xDF, 0xDF}, other = 0xDE;
    online(1);
    session(1, 0);
    publish();
    tick(20);
    f.n = 0;
    tick(1500);
    f.n = 0;
    feed(DEVUI_T_DATA, 0, 1, cloud_id++, &b, 1);
    CHECK(f.app_data == 0);
    publish();
    tick(20);
    CHECK(only(DEVUI_T_PUBLISH) == 0xD5);
    feed(DEVUI_T_DATA, DEVUI_F_TEXT, 1, cloud_id++, &b, 1);
    feed(DEVUI_T_DATA, DEVUI_F_REQUEST, 1, cloud_id++, &b, 1);
    feed(DEVUI_T_DATA, 0, 1, cloud_id++, two, 2);
    feed(DEVUI_T_DATA, 0, 1, cloud_id++, &other, 1);
    feed(DEVUI_T_DATA, 0, 1, cloud_id++, &b, 0);
    CHECK(f.app_data == 5);
    feed(DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, cloud_id++, &b, 1); /* its ACK goes all the same */
    CHECK(f.app_data == 5 && f.n == 1 && f.sent[0].type == DEVUI_T_ACK);
    f.n = 0;
    tick(1100);
    f.n = 0;
    put(DEVUI_TLV_WANT_WHOLE, 0, 0); /* and the cloud's own */
    say(DEVUI_T_CONTRACT);
    tick(1000);
    CHECK(only(DEVUI_T_PUBLISH) == 0xD5);
}

/* What the receiver refuses, and what the engine does not take */
static void frames(void)
{
    uint8_t zeros[120] = {0};
    size_t i;
    online(1);
    for (i = 0; i <= 118; i++) { /* the HISTORY_ACK's size: 1 to 8 of 13 B */
        const bool good = i != 0 && i % 13 == 0 && i <= 104;
        f.n = 0;
        zeros[0] = 1;
        CHECK(devui_tlv_put(tl.b, sizeof tl.b, &tl.n, DEVUI_TLV_HISTORY_ACK, zeros, (uint16_t)i));
        say(DEVUI_T_PUBLISH_ACK);
        CHECK(good ? f.n == 0 : f.n == 1 && f.sent[0].type == DEVUI_T_ERROR && devui_get_u16(f.sent[0].p + 3) == 4400);
    }
    f.n = 0;
    say(DEVUI_T_PUBLISH_ACK); /* with nothing in it */
    put(DEVUI_TLV_CONTRACT_RATES, 0, 8); /* of another size */
    say(DEVUI_T_CONTRACT);
    put(DEVUI_TLV_WANT_WHOLE, 0, 1);
    say(DEVUI_T_CONTRACT);
    tl.b[0] = 0xD1;
    feed(DEVUI_T_PUBLISH, 0, 0, cloud_id++, tl.b, 1); /* it only goes up */
    feed(DEVUI_T_CONTRACT, 0, 1, cloud_id++, tl.b, 0); /* of session 0 only */
    CHECK(f.n == 5);
    for (i = 0; i < 5; i++) {
        CHECK(f.sent[i].type == DEVUI_T_ERROR && devui_get_u16(f.sent[i].p + 3) == 4400);
    }
    f.n = 0;
    say(DEVUI_T_CONTRACT); /* empty: nothing changed */
    CHECK(f.n == 0);

    {
        /* the rates: the ones in force, and a set that breaks the rules */
        uint8_t v[33];
        devui_put_u32(v, 4000);
        devui_put_u32(v + 4, 20000);
        devui_put_u32(v + 8, 50000);
        devui_put_u32(v + 12, 600000);
        devui_put_u32(v + 16, 60000);
        devui_put_u32(v + 20, 120000);
        devui_put_u32(v + 24, 5);
        devui_put_u32(v + 28, 500);
        v[32] = 0;
        CHECK(devui_tlv_put(tl.b, sizeof tl.b, &tl.n, DEVUI_TLV_CONTRACT_RATES, v, 33));
        say(DEVUI_T_CONTRACT);
        CHECK(k.e.rates.screen_every == 4000 && k.e.rates.screen_alive == 20000 && k.e.rates.screen_whole == 50000 &&
              k.e.rates.screen_idle == 600000 && k.e.rates.history_every == 60000 && k.e.rates.send_time == 120000 &&
              k.e.rates.send_samples == 5 && k.e.rates.send_bytes == 500 && k.e.rates.history_live == 0);
        CHECK(strstr(f.log, "do not fit") == NULL);
        devui_put_u32(v, 7000); /* no multiple of 60 s */
        CHECK(devui_tlv_put(tl.b, sizeof tl.b, &tl.n, DEVUI_TLV_CONTRACT_RATES, v, 33));
        say(DEVUI_T_CONTRACT);
        CHECK(k.e.rates.screen_every == 4000 && strstr(f.log, "do not fit") != NULL);
    }
}

/* The other end's receiver: the server has its own, but the rules are one table. */
static void receiver(void)
{
    static const struct {
        uint8_t type, session, n, b[70];
        bool ok;
    } t[] = {
        {DEVUI_T_PUBLISH, 0, 1, {0xD1}, true},     {DEVUI_T_PUBLISH, 0, 0, {0}, false},
        {DEVUI_T_PUBLISH, 0, 1, {0xC1}, false},    {DEVUI_T_PUBLISH, 1, 1, {0xD1}, false},
        {DEVUI_T_PUBLISH_ACK, 0, 0, {0}, false},   {DEVUI_T_CONTRACT, 0, 0, {0}, false},
        {DEVUI_T_CONTRACT, 0, 38, {0x85, 35}, true}, {DEVUI_T_CONTRACT, 0, 37, {0x85, 34}, false},
        {DEVUI_T_CONTRACT, 0, 69, {0x85, 66}, true}, {DEVUI_T_CONTRACT, 0, 70, {0x85, 67}, false},
    };
    size_t i;
    int with;
    for (with = 0; with < 2; with++) {
        devui_rx_config_t rc;
        devui_rx_out_t o;
        devui_rx_t rx;
        uint8_t b[80];
        devui_rx_config_default(&rc, DEVUI_ROLE_CLOUD);
        rc.contract = with != 0;
        devui_rx_init(&rx, &rc);
        CHECK(devui_rx_open_session(&rx, 1));
        for (i = 0; i < sizeof t / sizeof t[0]; i++) {
            devui_hdr_t h = {0, 0, 0, 0};
            h.type = t[i].type;
            h.session = t[i].session;
            h.id = (uint32_t)i + 1;
            devui_hdr_encode(&h, b);
            memcpy(b + 8, t[i].b, t[i].n);
            devui_rx_feed(&rx, b, 8u + t[i].n, &o);
            CHECK(o.kind == (!with ? DEVUI_RX_IGNORE : t[i].ok ? DEVUI_RX_CONTROL : DEVUI_RX_ERROR));
        }
        devui_rx_deinit(&rx);
        /* the board's: a PUBLISH_QUOTA of another size is a defect only to who asked for it */
        devui_rx_config_default(&rc, DEVUI_ROLE_DEVICE);
        rc.contract = with != 0;
        devui_rx_init(&rx, &rc);
        devui_rx_set_phase(&rx, DEVUI_PHASE_HANDSHAKE);
        put(DEVUI_TLV_OWNED, 1, 1);
        put(DEVUI_TLV_PUBLISH_QUOTA, 1, 3);
        {
            const devui_hdr_t h = {DEVUI_T_HELLO_ACK, 0, 0, 1};
            devui_hdr_encode(&h, b);
        }
        memcpy(b + 8, tl.b, tl.n);
        devui_rx_feed(&rx, b, 8u + tl.n, &o);
        CHECK(o.kind == (with ? DEVUI_RX_ERROR : DEVUI_RX_CONTROL));
        tl.n = 0;
        devui_rx_deinit(&rx);
    }
}

/* The samples made with no connection: in blocks after it, one a turn, only with the queue empty, the live screen first,
 * and never past the cloud's quota. */
static void backlog(void)
{
    const uint32_t each = (DEVUI_CONN_TXQ / 2 - 10 - 27) / 3; /* samples of 3 B in a block */
    uint32_t i, turns = 0, sent = 1;
    online(0);
    devui_conn_on_closed(c, 1006);
    f.n = 0;
    for (i = 0; i < 600; i++) {
        f.now += 120000;
        publish();
    }
    CHECK(st().unsent == 1 && st().next == 601);
    hello();
    hello_ack(7, 2, 4086); /* two messages a second */
    tick(20);
    CHECK(only(DEVUI_T_CONTRACT) == 0x85);
    f.now += 1000;
    result(DEVUI_CONTRACT_OK, 1);
    publish();
    tick(20);
    /* the screen first; one message of the second is left, and that one is not for a block */
    CHECK(only(DEVUI_T_PUBLISH) == 0xD5);
    tick(20);
    CHECK(f.n == 0);
    while (st().unsent < 601 && turns++ < 200) {
        tick(100);
        CHECK(f.n <= 1);
        if (f.n == 1) {
            const uint8_t *p = f.sent[0].p;
            const uint32_t n = devui_get_u16(p + 25);
            CHECK(f.sent[0].type == DEVUI_T_PUBLISH && (p[0] == (sent == 1 ? 0xDB : 0xDA) || (p[0] & 8) == 0));
            if ((p[0] & 8) != 0) {
                CHECK(devui_get_u32(p + 5) == sent && n <= each && f.sent[0].n == 27 + 3 * n);
                sent += n;
            }
        }
        f.n = 0;
    }
    CHECK(sent == 601 && turns >= 600 / each);

    /* with quota to spare, still one a turn; and no larger than this cloud takes */
    online(0);
    devui_conn_on_closed(c, 1006);
    for (i = 0; i < 300; i++) {
        f.now += 120000;
        publish();
    }
    hello();
    hello_ack(7, 1000, 57);
    tick(20);
    CHECK(f.n == 1 && devui_get_u16(f.sent[0].p + 79) == 57);
    f.n = 0;
    result(DEVUI_CONTRACT_OK, 0);
    for (i = 0; i < 5; i++) {
        tick(20);
        CHECK(f.n == (int)i + 1 && f.sent[i].n == 57 && devui_get_u16(f.sent[i].p + 25) == 10);
    }

    /* the quota is the live screen's too: one message a second, whatever is urgent */
    online(1);
    k.per_s = 1;
    k.tokens = 1000;
    k.tokens_at = (uint32_t)f.now;
    publish();
    for (i = 0; i < 100; i++) {
        state.heat.relay = !state.heat.relay;
        publish();
        tick(100);
    }
    CHECK(f.n >= 9 && f.n <= 11);

    /* something of the app waits in the queue: no block goes over it */
    online(0);
    publish();
    f.now += 120000;
    publish();
    f.again = 3; /* the send, and the two times a turn tries again */
    CHECK(devui_conn_send(c, 0, 0, (const uint8_t *)"abc", 3) == DEVUI_OK && c->txq_len == 13);
    tick(20);
    CHECK(f.n == 0 && st().unsent == 1);
    tick(20);
    CHECK(f.n == 2 && f.sent[0].type == DEVUI_T_DATA && f.sent[1].p[0] == 0xDB && st().unsent == 3);
}

/* A transport with no room: one message of the contract waits, and a newer state takes the place of the next ones. */
static void slow_transport(void)
{
    size_t item;
    online(1);
    publish();
    tick(20);
    f.n = 0;
    state.wifi_rssi = -30;
    publish();
    f.again = 1000;
    tick(2000);
    item = c->txq_len;
    CHECK(item == 10 + 1 + 4 + 1 + 1 && f.promised == 0);
    state.wifi_rssi = -50;
    publish();
    tick(2000);
    state.wifi_rssi = -70;
    publish();
    tick(2000);
    CHECK(c->txq_len == item);
    f.again = 0;
    c->params.uplink_window = 0; /* it takes no credit */
    tick(20);
    c->params.uplink_window = 16384;
    CHECK(f.n == 2 && (int8_t)f.sent[0].p[6] == -30 && (int8_t)f.sent[1].p[6] == -70);
    CHECK(devui_get_u16(f.sent[1].p + 3) == devui_get_u16(f.sent[0].p + 3) + 1);

    /* the port's own admission says no at the last moment: at the next turn */
    f.n = 0;
    state.wifi_rssi = -30;
    publish();
    f.refuse_take = 1;
    tick(2000);
    CHECK(f.n == 0);
    tick(20);
    CHECK(only(DEVUI_T_PUBLISH) == 0xD1);
    /* what the port promised the app is not the contract's */
    state.wifi_rssi = -50;
    publish();
    f.promised = DEVUI_CONN_TXQ - 12;
    tick(2000);
    CHECK(f.n == 0);
    f.promised = 0;
    tick(20);
    CHECK(only(DEVUI_T_PUBLISH) == 0xD1);
}

/* Never in pieces, and never above what this cloud takes */
static void largest(void)
{
    online(1);
    k.largest = 42; /* the whole state is of 31 B, and of 43 with this note */
    memcpy(state.note, "123456789012", 13);
    publish();
    tick(20);
    CHECK(f.n == 0);
    k.largest = 43;
    tick(1000);
    CHECK(f.n >= 1 && f.sent[0].n == 43 && f.sent[0].p[0] == 0xD5 && f.sent[0].flags == 0);
    online(1);
    c->params.max_tx_frame = 8 + 42;
    memcpy(state.note, "123456789012", 13);
    publish();
    tick(20);
    CHECK(f.n == 0);
    c->params.max_tx_frame = 8 + 43;
    tick(20);
    CHECK(f.n >= 1 && f.sent[0].n == 43 && f.sent[0].p[0] == 0xD5 && f.sent[0].flags == 0);
}

static void answers(void)
{
    uint32_t id, i, ids[34];
    online(1);
    publish();
    tick(20);
    f.n = 0;
    ack(DEVUI_HISTORY_STORED, 9, 1, 1, 0);
    f.now += 120000;
    publish();
    tick(20);
    CHECK(f.n >= 1 && (f.sent[f.n - 1].p[0] & 2) != 0); /* a loose sample */
    id = f.sent[f.n - 1].id;
    f.n = 0;
    refuse(id + 1, 1, 3000); /* of nothing sent */
    refuse(id, 2, 3000);     /* the month's allowance is the screen's alone */
    CHECK(st().unsent == 3 && f.errors == 2);
    refuse(id, 1, 3000);
    CHECK(st().unsent == 2 && f.errors == 3); /* the app hears of every one */
    tick(900);
    CHECK(f.n == 0);
    tick(200);
    CHECK(only(DEVUI_T_PUBLISH) == 0xD5); /* the pages lost one */
    tick(1700);
    f.n = 0;
    tick(300);
    CHECK(f.n >= 1 && f.sent[0].p[0] == 0xDB && devui_get_u32(f.sent[0].p + 5) == 2); /* restart, after the 3 s */

    /* an id is the contract's however many of the app's own came after it */
    id = f.sent[0].id;
    for (i = 0; i < 100; i++) {
        f.n = 0;
        CHECK(devui_conn_send(c, 0, 0, (const uint8_t *)"x", 1) == DEVUI_OK);
    }
    f.n = 0;
    refuse(c->tx_id, 1, 1000);
    CHECK(st().unsent == 3);
    refuse(id, 1, 1000);
    CHECK(st().unsent == 2);

    /* the last 32 messages of the contract, and not the one before them */
    online(1);
    k.per_s = 0; /* no quota here: one at each turn */
    publish();
    for (i = 0; i < 34; i++) {
        state.wifi_rssi = (int8_t)(i % 2 != 0 ? -30 : -80);
        publish();
        f.n = 0;
        tick(2000);
        CHECK(f.n == 1 && f.sent[0].type == DEVUI_T_PUBLISH);
        ids[i] = f.sent[0].id;
        CHECK(devui_conn_send(c, 0, 0, (const uint8_t *)"x", 1) == DEVUI_OK);
        CHECK(devui_conn_send(c, 0, 0, (const uint8_t *)"x", 1) == DEVUI_OK);
    }
    k.e.unsent = k.e.next; /* as if it went */
    refuse(ids[1], 1, 1000);
    refuse(ids[2] + 1, 1, 1000);
    refuse(0, 1, 1000); /* of none in particular */
    CHECK(st().unsent == st().next);
    refuse(ids[2], 1, 1000);
    CHECK(st().unsent != st().next);
    /* another connection: the ids start again */
    devui_conn_on_closed(c, 1006);
    hello();
    hello_ack(7, 20, 4086);
    refuse(0, 1, 1000);
    refuse(ids[33], 1, 1000);
    CHECK(k.e.failed == 0);

    online(0);
    publish();
    tick(20);
    f.n = 0;
    ack(DEVUI_HISTORY_RETRY, 9, 1, 1, 0xFFFFFFFFu); /* a hostile wait: a day at most */
    f.now += 86300000u;
    tick(20);
    CHECK(f.n == 0);
    f.now += 100000u;
    tick(20);
    CHECK(f.n == 2 && f.sent[0].type == DEVUI_T_CONTRACT && f.sent[1].p[0] == 0xDB); /* and a day is a new CONTRACT */
}

static void owners(void)
{
    online(0);
    publish();
    CHECK(st().pending);
    put(DEVUI_TLV_OWNER_GEN, 8, 4);
    say(DEVUI_T_OWNER_CHANGED);
    CHECK(!st().pending && st().series != 9 && st().series != 0);
    tick(20);
    CHECK(f.n == 1 && devui_get_u32(f.sent[0].p + 58) == 8 && devui_get_u32(f.sent[0].p + 50) == st().series);
    CHECK(only(DEVUI_T_CONTRACT) == 0x85);
    f.now += 120000;
    publish();
    CHECK(st().pending);
    /* unlinked: the limbo keeps nothing, and gets nothing */
    devui_conn_on_closed(c, 4410);
    hello();
    hello_ack(0, 0, 0);
    CHECK(!st().pending);
    f.now += 120000;
    publish();
    tick(1000);
    CHECK(f.n == 0 && st().mode == DEVUI_CONTRACT_MODE_OFFLINE);
    devui_conn_on_closed(c, 1006);
    hello();
    hello_ack(9, 20, 4086);
    CHECK(!st().pending); /* what was made in the limbo is not the new owner's */
    tick(20);
    CHECK(f.n == 1 && devui_get_u32(f.sent[0].p + 58) == 9);
    result(DEVUI_CONTRACT_OK, 0);
    f.now += 120000;
    publish();
    CHECK(st().pending);
    CHECK(devui_conn_unpair(c) == DEVUI_OK); /* a factory reset */
    CHECK(!st().pending && st().mode == DEVUI_CONTRACT_MODE_OFFLINE);

    /* published before there was a connection: the owner is the one the storage has, and the samples stay */
    start();
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, &PORT, 9, 100, 0) == DEVUI_OK);
    publish();
    devui_conn_contract_attach(c, &k);
    CHECK(st().pending && k.e.generation == 7 && st().series == 9);
    /* the SDK stopped and started again, with the same owner */
    devui_conn_stop(c);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    CHECK(st().pending && st().series == 9);
    /* or with an owner it did not have: the samples were of nobody */
    start();
    f.has_gen = false;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, &PORT, 9, 100, 0) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    publish();
    devui_conn_stop(c);
    f.has_gen = true;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    CHECK(!st().pending && k.e.generation == 7);
}

/* The first publish() after the HELLO: one more connection, and only one. */
static void late(void)
{
    static const devui_db_req_t q = {DEVUI_DB_DEVICE, "find", "log", NULL, NULL, NULL, NULL};
    start();
    memset(&state, 0, sizeof state);
    hello();
    CHECK((options_sent() & 0x400u) == 0);
    hello_ack(7, 0, 0);
    session(1, 0);
    CHECK(devui_conn_db(c, &q, NULL, NULL) == DEVUI_OK); /* its answer first */
    f.n = 0;
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, &PORT, 9, 100, c->owner_gen) == DEVUI_OK);
    publish();
    devui_conn_contract_attach(c, &k);
    devui_conn_contract_attach(c, &k); /* the same: nothing */
    tick(20);
    CHECK(f.closes == 0 && f.n == 0);
    tick(DEVUI_DB_WAIT_MS);
    tick(20);
    CHECK(f.closes == 1);
    tick(20);
    CHECK(f.closes == 1);
    devui_conn_on_closed(c, 1000);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY && c->deadline - f.now <= 2000 && !k.renewing);
    hello();
    CHECK((options_sent() & 0x400u) != 0);
    hello_ack(7, 20, 4086);
    tick(20);
    CHECK(only(DEVUI_T_CONTRACT) == 0x85);
    tick(20);
    CHECK(f.closes == 1);
    /* in the limbo there is nothing to announce */
    start();
    hello();
    hello_ack(0, 0, 0);
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, &PORT, 9, 100, c->owner_gen) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    tick(20);
    CHECK(f.closes == 0);
}

/* The pages the board serves: with no cloud, with a cloud whose way out is stuck, and never the field that is only of the
 * history. */
typedef struct {
    uint8_t seen, hidden;
    uint8_t raw_len[2];
    uint8_t raw[40];
} mixed_t;
static const devui_contract_field_t mixed_fields[] = {
    {offsetof(mixed_t, seen), 0, 1, 0, DEVUI_CT_UINT8, S | H},
    {offsetof(mixed_t, hidden), 0, 1, 0, DEVUI_CT_UINT8, H},
};
static uint32_t mixed_work[(DEVUI_CONTRACT_WORK(1u, 2u, 2u) + 3u) / 4u], mixed_ring[256];
static const devui_contract_t mixed = {"mixed", mixed_fields, 2, 1, {1, 2, 3, 4}, {2000, 30000, 60000, 0, 2000, 0, 0, 0, 1},
                                       sizeof(mixed_t), 2, false, true, false, mixed_work, sizeof mixed_work, mixed_ring, 1024};

static void local_pages(void)
{
    static uint8_t filler[DEVUI_CONN_TXQ];
    uint8_t b = 0xDF;
    mixed_t x;
    start();
    memset(&state, 0, sizeof state);
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, &PORT, 9, 100, 7) == DEVUI_OK);
    devui_conn_contract_local(c, true); /* before the contract: nothing */
    devui_conn_contract_attach(c, &k);
    devui_conn_contract_local(c, true);
    publish();
    tick(20); /* no cloud at all */
    CHECK(f.locals == 1 && f.local[0] == 0xD5 && f.local_state);
    CHECK(devui_conn_contract_local_data(c, 0, &b, 1) && !devui_conn_contract_local_data(c, DEVUI_F_TEXT, &b, 1));
    tick(1000);
    CHECK(f.locals == 2 && f.local[0] == 0xD5);

    /* a cloud whose queue is full to the last byte */
    hello();
    hello_ack(7, 20, 4086);
    tick(20);
    result(DEVUI_CONTRACT_OK, 0);
    f.again = 100000;
    c->cfg.max_tx_msg = DEVUI_CONN_TXQ;
    CHECK(devui_conn_send(c, 0, 0, filler, DEVUI_CONN_TXQ - DEVUI_CONN_TXQ_HDR) == DEVUI_OK && c->txq_len == DEVUI_CONN_TXQ);
    f.locals = 0;
    state.wifi_rssi = -40;
    publish();
    tick(2000);
    CHECK(f.locals == 1 && f.local[0] == 0xD1 && !f.local_state);
    devui_conn_contract_local(c, false);
    state.wifi_rssi = -80;
    publish();
    tick(2000);
    CHECK(f.locals == 1);

    /* one message for both: the cloud's has the sample, the board's page never */
    start();
    memset(&x, 0, sizeof x);
    CHECK(devui_conn_contract_init(&k, &mixed, &PORT, 9, 100, 7) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    hello();
    hello_ack(7, 20, 4086);
    tick(20);
    f.n = 0;
    result(DEVUI_CONTRACT_OK, 1);
    devui_conn_contract_local(c, true);
    x.seen = 3;
    x.hidden = 0xAA;
    CHECK(devui_conn_contract_publish(&k, &mixed, &x) == DEVUI_OK);
    tick(20);
    CHECK(f.n == 1 && f.sent[0].p[0] == 0xD7 && f.sent[0].p[12] == 0xAA && f.sent[0].n == 1 + 12 + 15);
    CHECK(f.locals == 1 && f.local[0] == 0xD5 && f.local_n == 1 + 15 && memcmp(f.local + 1, f.sent[0].p + 13, 15) == 0);
    /* the same with the cloud's copy still in the queue: that one stays as it is */
    f.n = 0;
    x.seen = 4;
    f.now += 1980;
    CHECK(devui_conn_contract_publish(&k, &mixed, &x) == DEVUI_OK);
    f.again = 2;
    devui_conn_tick(c);
    CHECK(f.n == 0 && c->txq_len > 0 && f.locals == 2 && f.local[0] == 0xD1 && memchr(f.local, 0xAA, f.local_n) == NULL);
    tick(20);
    CHECK(f.n == 1 && f.sent[0].p[0] == 0xD3 && f.sent[0].p[12] == 0xAA &&
          memcmp(f.local + 1, f.sent[0].p + 13, f.local_n - 1) == 0);
    /* a local mode that could not send: a whole state later */
    f.local_fail = 1;
    x.seen = 5;
    f.now += 1980;
    CHECK(devui_conn_contract_publish(&k, &mixed, &x) == DEVUI_OK);
    devui_conn_tick(c);
    CHECK(f.locals == 2);
    tick(1000);
    CHECK(f.locals == 3 && f.local[0] == 0xD5);
}

/* Buffer "app" */
typedef struct {
    struct {
        uint16_t len;
        uint8_t data[40];
    } raw;
} kept_t;
static const devui_contract_field_t kept_fields[] = {{offsetof(kept_t, raw), 0, 1, 40, DEVUI_CT_BYTES, H}};
static uint32_t kept_work[(DEVUI_CONTRACT_WORK(0u, 42u, 1u) + 3u) / 4u];
static const devui_contract_t kept = {"kept", kept_fields, 1, 3, {1, 2, 3, 4}, {0, 0, 0, 0, 1000, 0, 0, 0, 0},
                                      sizeof(kept_t), 42, true, true, true, kept_work, sizeof kept_work, NULL, 0};

static void app_buffer(void)
{
    static uint8_t all[64 * 128];
    uint32_t i, n = 0, used = 0;
    kept_t x;
    start();
    memset(&x, 0, sizeof x);
    CHECK(devui_conn_contract_init(&k, &kept, &PORT, 9, 100, c->owner_gen) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    for (i = 0; i < 5; i++) {
        x.raw.len = (uint16_t)(30 + i);
        memset(x.raw.data, (int)i, 40);
        CHECK(devui_conn_contract_publish(&k, &kept, &x) == DEVUI_OK);
        f.now += 1000;
    }
    CHECK(f.n_records == 5 && devui_get_u32(f.records[4] + 8) == 5 && devui_get_u32(f.records[0] + 12) == 7);
    CHECK(devui_conn_contract_give(c, 1, f.records[0], f.record_len[0], &used) == DEVUI_CONTRACT_GIVE_LATER);
    hello();
    hello_ack(7, 20, 4086);
    tick(20);
    CHECK(only(DEVUI_T_CONTRACT) == 0x85 && f.asks == 0);
    result(DEVUI_CONTRACT_OK, 0);
    f.again = 3; /* the app's own message waits: no block, so no question */
    CHECK(devui_conn_send(c, 0, 0, (const uint8_t *)"abc", 3) == DEVUI_OK);
    tick(20);
    CHECK(f.asks == 0);
    tick(20);
    f.n = 0;
    CHECK(f.asks == 1 && f.ask.series == 0 && f.ask.bytes == DEVUI_CONN_TXQ / 2 - 10 - 27);
    for (i = 0; i < 5; i++) {
        memcpy(all + n, f.records[i], f.record_len[i]);
        n += f.record_len[i];
    }
    f.again = 1;
    CHECK(devui_conn_send(c, 0, 0, (const uint8_t *)"abc", 3) == DEVUI_OK);
    CHECK(devui_conn_contract_give(c, f.ask.id, all, n, &used) == DEVUI_CONTRACT_GIVE_LATER && used == 0);
    tick(20);
    f.n = 0;
    f.again = 1; /* the block waits in the queue */
    CHECK(devui_conn_contract_give(c, f.ask.id, all, n, &used) == DEVUI_CONTRACT_GIVE_BUILT && used == n);
    CHECK(devui_conn_contract_give(c, f.ask.id, all, n, &used) == DEVUI_CONTRACT_GIVE_LATER && used == 0);
    tick(20);
    CHECK(f.n == 1 && f.sent[0].p[0] == 0xDB && devui_get_u16(f.sent[0].p + 25) == 5 && devui_get_u32(f.sent[0].p + 5) == 1);
    CHECK(f.sent[0].n == 27 + 5 * 4 + 30 + 31 + 32 + 33 + 34);
    f.n = 0;
    ack(DEVUI_HISTORY_STORED, 9, 1, 3, 0);
    CHECK(f.storeds == 1 && f.stored_series == 9 && f.stored_last == 3 && f.stored_ok);
    ack(DEVUI_HISTORY_REFUSED, 9, 4, 5, 0);
    CHECK(f.storeds == 2 && f.stored_last == 5 && !f.stored_ok && !st().pending);
    CHECK(strstr(f.log, "before devui_start") == NULL);

    /* made before the SDK knew the owner: the records say another one, and the log tells who has to publish later */
    start();
    CHECK(devui_conn_contract_init(&k, &kept, &PORT, 9, 100, 0) == DEVUI_OK);
    CHECK(devui_conn_contract_publish(&k, &kept, &x) == DEVUI_OK && devui_get_u32(f.records[0] + 12) == 0);
    devui_conn_contract_attach(c, &k);
    CHECK(strstr(f.log, "before devui_start") != NULL);
    /* with none made there is nothing to tell */
    start();
    CHECK(devui_conn_contract_init(&k, &kept, &PORT, 9, 100, 0) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    CHECK(strstr(f.log, "before devui_start") == NULL && k.e.generation == 7);
    /* nor with no owner to miss */
    start();
    f.has_gen = false;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_contract_init(&k, &kept, &PORT, 9, 100, 0) == DEVUI_OK);
    CHECK(devui_conn_contract_publish(&k, &kept, &x) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    CHECK(strstr(f.log, "before devui_start") == NULL);
}

static void flush(void)
{
    online(0);
    CHECK(!devui_conn_contract_flush(c)); /* nothing to send */
    publish();
    ack(DEVUI_HISTORY_STORED, 9, 1, 1, 0);
    CHECK(st().pending); /* it did not go yet */
    CHECK(devui_conn_contract_flush(c));
    tick(20);
    CHECK((only(DEVUI_T_PUBLISH) & 0x0C) == 0x0C); /* confirm now */
    CHECK(devui_conn_contract_flush(c));
    tick(20);
    CHECK(f.n == 0); /* asked once */
    ack(DEVUI_HISTORY_STORED, 9, 1, 1, 0);
    CHECK(!devui_conn_contract_flush(c));
    f.now += 120000;
    publish();
    devui_conn_on_closed(c, 1006);
    CHECK(st().pending && !devui_conn_contract_flush(c)); /* no cloud to wait for */
}

#if DEVUI_VAULT
static int fake_x25519(void *x, const uint8_t s[32], const uint8_t *p, uint8_t out[32])
{
    (void)x, (void)p;
    memcpy(out, s, 32);
    return DEVUI_OK;
}
static int fake_aead(void *x, bool seal, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad, size_t ad_len,
                     const uint8_t *in, size_t len, uint8_t *out)
{
    (void)x, (void)key, (void)nonce, (void)ad, (void)ad_len;
    if (!seal) {
        memmove(out, in, len - 16);
        return DEVUI_OK;
    }
    memmove(out, in, len);
    memset(out + len, 0xEE, 16);
    return DEVUI_OK;
}

/* The vault mode's room is the queue's, shared by a copy for each page: a state that fits one page and not two waits, and
 * the log says so, once. */
typedef struct {
    struct {
        uint16_t len;
        uint8_t data[1600];
    } raw;
} wide_t;
static const devui_contract_field_t wide_fields[] = {{offsetof(wide_t, raw), 0, 1, 1600, DEVUI_CT_BYTES, S}};
static uint32_t wide_work[(DEVUI_CONTRACT_WORK(1602u, 0u, 1u) + 3u) / 4u];
static const devui_contract_t wide = {"wide", wide_fields, 1, 1, {1, 2, 3, 4}, {2000, 30000, 60000, 0, 0, 0, 0, 0, 0},
                                      sizeof(wide_t), 0, false, false, false, wide_work, sizeof wide_work, NULL, 0};

static void vault_pages(uint16_t from, uint16_t to)
{
    uint16_t i;
    for (i = from; i <= to; i++) {
        session(i, 0);
        c->vault.sess[i - 1].state = DEVUI_VAULT_READY;
        k.ops->page(&k, i, true, 0, DEVUI_SESSION_KIND_BROWSER, NULL);
    }
}

static void vault_wide(void)
{
    static wide_t x;
    const char *said;
    uint16_t i;
    start();
    hal.crypto.x25519 = fake_x25519;
    hal.crypto.aead = fake_aead;
    cfg.vault = true;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_contract_init(&k, &wide, &PORT, 9, 100, 7) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    hello();
    hello_ack(7, 0, 0);
    x.raw.len = 1600;
    CHECK(devui_conn_contract_publish(&k, &wide, &x) == DEVUI_OK);
    vault_pages(1, 1);
    tick(1000);
    CHECK(f.n == 1 && f.sent[0].n == 26 + 15 + 1602 && strstr(f.log, "does not fit") == NULL);
    f.n = 0;
    vault_pages(2, 2);
    f.again = 1000; /* the queue is not empty: that says nothing of the size */
    CHECK(devui_conn_send(c, 0, 0, (const uint8_t *)"x", 1) == DEVUI_OK);
    tick(1000);
    CHECK(strstr(f.log, "does not fit") == NULL);
    f.again = 0;
    tick(1000);
    f.n = 0;
    for (i = 0; i < 20; i++) {
        tick(1000);
    }
    CHECK(f.n == 0);
    said = strstr(f.log, "does not fit");
    CHECK(said != NULL && strstr(said + 1, "does not fit") == NULL);
    /* it fits again when the second one leaves, or with a smaller state */
    feed(DEVUI_T_SESSION_CLOSE, 0, 2, cloud_id++, NULL, 0);
    k.ops->want(&k, DEVUI_CONTRACT_CLOUD);
    tick(1000);
    CHECK(f.n == 1 && f.sent[0].n == 26 + 15 + 1602);
    f.n = 0;
    vault_pages(2, 4);
    for (i = 4; i >= 1; i--) { /* the table of format 1 */
        uint32_t size, room;
        bool blocks;
        (void)devui_conn_contract_room(c, false, 0, &size, &room, &blocks);
        printf("vault, %u pages: a message of %u B, %u B of values\n", (unsigned)i, (unsigned)room, (unsigned)room - 15u);
        CHECK(DEVUI_CONN_TXQ != 4096u || DEVUI_CONN_CTLBUF != 1536u || room == (i == 4 ? 988u : i == 3 ? 1329u : i == 2 ? 1536u : 2012u));
        feed(DEVUI_T_SESSION_CLOSE, 0, i, cloud_id++, NULL, 0);
    }
}

/* The vault mode: the screen sealed to each page, no bit 10, no PUBLISH, no samples. */
static void vault(void)
{
    uint8_t env[1 + 8 + 1 + 1 + 16];
    int i;
    start();
    memset(&state, 0, sizeof state);
    hal.crypto.x25519 = fake_x25519;
    hal.crypto.aead = fake_aead;
    cfg.vault = true;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, &PORT, 9, 100, 7) == DEVUI_OK);
    devui_conn_contract_attach(c, &k);
    hello();
    CHECK((options_sent() & 0x440u) == 0x40u);
    hello_ack(7, 20, 4086); /* even if a cloud sends the quota */
    session(1, 0);
    session(2, 0);
    publish();
    tick(20);
    CHECK(f.n == 0 && st().next == 1); /* no session went through its handshake; no sample */
    for (i = 0; i < 2; i++) { /* the handshake's end, by hand: test_vault has the real one */
        c->vault.sess[i].state = DEVUI_VAULT_READY;
    }
    k.ops->page(&k, 1, true, 0, DEVUI_SESSION_KIND_BROWSER, NULL);
    k.ops->page(&k, 2, true, 0, DEVUI_SESSION_KIND_BROWSER, NULL);
    tick(20);
    CHECK(f.n == 2);
    for (i = 0; i < 2; i++) {
        const frame_t *s = &f.sent[i];
        CHECK(s->type == DEVUI_T_DATA && s->flags == DEVUI_F_E2E && s->session == i + 1);
        CHECK(s->p[9] == DEVUI_F_STATE && s->p[10] == 0xD5 && s->n == 26 + 31);
        CHECK(memcmp(s->p + 15, thermostat_contract.hash, 4) == 0);
    }
    /* the request, inside the envelope */
    memset(env, 0, sizeof env);
    env[0] = DEVUI_VAULT_MSG;
    env[1] = 1;
    env[10] = 0xDF;
    f.n = 0;
    tick(1000);
    feed(DEVUI_T_DATA, DEVUI_F_E2E, 1, cloud_id++, env, sizeof env);
    CHECK(f.app_data == 0);
    tick(1000);
    CHECK(f.n == 3 && f.sent[0].p[10] == 0xD5 && f.sent[1].p[10] == 0xD5 && f.sent[2].type == DEVUI_T_CREDIT);
    f.n = 0;
    feed(DEVUI_T_SESSION_CLOSE, 0, 1, cloud_id++, NULL, 0);
    feed(DEVUI_T_SESSION_CLOSE, 0, 2, cloud_id++, NULL, 0);
    state.wifi_rssi = -44;
    publish();
    tick(2000);
    CHECK(f.n == 0 && f.closes == 0);

    /* the first publish() with the connection up: nothing to announce, so nothing to connect again for */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    hello();
    hello_ack(7, 0, 0);
    session(1, 0);
    session(2, 0);
    c->vault.sess[0].state = DEVUI_VAULT_READY;
    CHECK(devui_conn_contract_init(&k, &thermostat_contract, &PORT, 9, 100, 7) == DEVUI_OK);
    publish();
    devui_conn_contract_attach(c, &k);
    tick(20);
    CHECK(f.n == 1 && f.sent[0].session == 1 && f.closes == 0);
}
#endif

int main(void)
{
    c = (devui_conn_t *)malloc(sizeof *c);
    if (c == NULL) {
        return 2;
    }
    introduction();
    in_data();
    want_whole();
    frames();
    receiver();
    backlog();
    slow_transport();
    largest();
    answers();
    owners();
    late();
    local_pages();
    app_buffer();
    flush();
#if DEVUI_VAULT
    vault();
    vault_wide();
#endif
    devui_conn_deinit(c);
    free(c);
    printf("devui_conn_contract_t: %u B\n", (unsigned)sizeof k);
    return TEST_RESULT();
}

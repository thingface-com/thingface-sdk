/* The requests through the cloud on the device (spec devui-1 §13o; the hub's proposal 2026-12-19): the FETCH with its
 * TLVs, the FETCH_QUOTA that turns it on and its bucket, the FETCH_REPLY and the body by the credit (the FETCH_WANT at its
 * half, the repeat after silence with no REWIND, the REWIND after a gap), the waits and the drop. */
#include "devui/devui_conn.h"
#include "devui/devui_rx.h"
#include "devui_test.h"
#include "sha256.h"

#include <stdlib.h>

#if DEVUI_PGM
/* the "8266" profile's build (test_db_8266): the core's constants are read through memcpy_P (tests/pgm/pgmspace.h) */
void *memcpy_P(void *dst, const void *src, size_t n)
{
    return memcpy(dst, src, n);
}
#endif


/* --- fake HAL --------------------------------------------------------------------------------------------------- */

#define MAX_SENT 64

typedef struct {
    uint8_t buf[DEVUI_CONN_TXBUF];
    size_t len;
} sent_t;

static struct {
    uint64_t now;
    sent_t sent[MAX_SENT];
    int n_sent;
    int closes;
    uint32_t rng;
    char log[4096];
    /* the queue kept in the storage (devui.dbq) */
    uint8_t dbq[2048];
    size_t dbq_len;
    int dbq_stores;
    int dbq_store_fail;
} f;

static int t_connect(void *ctx, const char *host, const char *id)
{
    (void)ctx;
    (void)host;
    (void)id;
    return DEVUI_OK;
}

static int t_send(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    if (f.n_sent < MAX_SENT && len <= DEVUI_CONN_TXBUF) {
        memcpy(f.sent[f.n_sent].buf, frame, len);
        f.sent[f.n_sent].len = len;
        f.n_sent++;
    }
    return DEVUI_OK;
}

static void t_close(void *ctx, uint16_t code)
{
    (void)ctx;
    (void)code;
    f.closes++;
}

static int s_load(void *ctx, const char *key, void *buf, size_t *len)
{
    (void)ctx;
    if (strcmp(key, DEVUI_STORE_DB_QUEUE_KEY) != 0 || f.dbq_len == 0) {
        return DEVUI_ERR_NOT_FOUND;
    }
    if (*len < f.dbq_len) {
        return DEVUI_ERR; /* as nvs_get_blob's ESP_ERR_NVS_INVALID_LENGTH */
    }
    memcpy(buf, f.dbq, f.dbq_len);
    *len = f.dbq_len;
    return DEVUI_OK;
}

static int s_store(void *ctx, const char *key, const void *buf, size_t len)
{
    (void)ctx;
    if (strcmp(key, DEVUI_STORE_DB_QUEUE_KEY) == 0) {
        if (f.dbq_store_fail || len > sizeof f.dbq) {
            return DEVUI_ERR;
        }
        memcpy(f.dbq, buf, len);
        f.dbq_len = len;
        f.dbq_stores++;
    }
    return DEVUI_OK;
}

static void l_write(void *ctx, devui_log_level_t level, const char *msg)
{
    size_t used = strlen(f.log), n = strlen(msg);
    (void)ctx;
    (void)level;
    if (used + n + 2 < sizeof f.log) {
        memcpy(f.log + used, msg, n);
        f.log[used + n] = '\n';
        f.log[used + n + 1] = '\0';
    }
}

static int c_random(void *ctx, uint8_t *out, size_t n)
{
    size_t i;
    (void)ctx;
    for (i = 0; i < n; i++) {
        f.rng = f.rng * 1103515245u + 12345u;
        out[i] = (uint8_t)(f.rng >> 16);
    }
    return DEVUI_OK;
}

static int c_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    (void)ctx;
    test_sha256(data, n, out);
    return DEVUI_OK;
}

static int c_pubkey(void *ctx, uint8_t out[65])
{
    int i;
    (void)ctx;
    out[0] = 0x04;
    for (i = 1; i < 65; i++) {
        out[i] = (uint8_t)i;
    }
    return DEVUI_OK;
}

static int c_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    (void)ctx;
    memcpy(sig, hash, 32);
    memcpy(sig + 32, hash, 32);
    return DEVUI_OK;
}

static uint64_t k_now(void *ctx)
{
    (void)ctx;
    return f.now;
}

static devui_hal_t hal;
static devui_conn_config_t cfg;

static void setup(void)
{
    memset(&f, 0, sizeof f);
    f.now = 1000;
    f.rng = 42;
    memset(&hal, 0, sizeof hal);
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
    memset(&cfg, 0, sizeof cfg);
    cfg.host = "gw.thingface.com";
    cfg.sdk_version = "0.0.0";
    cfg.chip = "esp32s3";
    cfg.max_rx_frame = 2048;
    cfg.max_rx_msg = 4096;
    cfg.session_window = 4096;
    cfg.max_tx_msg = 4096;
    cfg.max_sessions = 4;
    cfg.boot_id = 1;
}

/* --- frames ---------------------------------------------------------------------------------------------------- */

static uint32_t down_id; /* the cloud's next id on the connection (spec §3.3) */

static void feed(devui_conn_t *c, uint8_t type, const uint8_t *p, size_t n)
{
    uint8_t *b = (uint8_t *)malloc(DEVUI_HDR_SIZE + n + 1);
    devui_hdr_t h;
    if (b == NULL) {
        return;
    }
    h.type = type;
    h.flags = 0;
    h.session = 0;
    h.id = ++down_id;
    devui_hdr_encode(&h, b);
    if (n > 0) {
        memcpy(b + DEVUI_HDR_SIZE, p, n);
    }
    devui_conn_on_message(c, b, DEVUI_HDR_SIZE + n);
    free(b);
}

static bool with_quota = true;

static void to_ready(devui_conn_t *c)
{
    static const uint8_t nonce[32] = {1, 2, 3};
    static const uint8_t conn[8] = {0xC0, 0xC1};
    uint8_t p[96], t8[8], one = 1, b2[2], b4[4];
    size_t u = 0;
    if (c->state == DEVUI_CONN_STOPPED) {
        devui_conn_start(c, DEVUI_START_DELIBERATE);
    }
    f.now += 700000; /* past any backoff */
    devui_conn_tick(c);
    devui_conn_on_open(c);
    down_id = 0;
    devui_put_u64(t8, 1791900000000ull);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_NONCE, nonce, 32);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CONN_ID, conn, 8);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_SERVER_TIME_MS, t8, 8);
    feed(c, DEVUI_T_CHALLENGE, p, u);
    u = 0;
    devui_put_u16(b2, 4096);
    devui_put_u32(b4, 65536);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_MAX_TX_FRAME, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UPLINK_WINDOW, b4, 4);
    if (with_quota) {
        uint8_t q[4];
        devui_put_u16(q, 5);
        devui_put_u16(q + 2, 10);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_FETCH_QUOTA, q, 4);
    }
    feed(c, DEVUI_T_HELLO_ACK, p, u);
}

static void drop(devui_conn_t *c)
{
    devui_conn_on_closed(c, 1006);
}


static devui_conn_t *new_conn(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    if (c != NULL) {
        CHECK(devui_conn_init(c, &hal, &cfg, NULL) == DEVUI_OK);
    }
    return c;
}

static void free_conn(devui_conn_t *c)
{
    devui_conn_deinit(c);
    free(c);
}

/* The frames of a type sent from index from on. */
static int frames_of(int from, uint8_t type, int *idx, int max)
{
    int i, n = 0;
    for (i = from; i < f.n_sent && n < max; i++) {
        devui_hdr_t h;
        if (devui_hdr_decode(f.sent[i].buf, f.sent[i].len, &h) && h.type == type) {
            idx[n++] = i;
        }
    }
    return n;
}

static bool tlv_of(int i, uint8_t type, devui_tlv_t *out)
{
    devui_tlv_iter_t it;
    devui_tlv_iter_init(&it, f.sent[i].buf + DEVUI_HDR_SIZE, f.sent[i].len - DEVUI_HDR_SIZE);
    while (devui_tlv_next(&it, out) == DEVUI_TLV_OK) {
        if (out->type == type) {
            return true;
        }
    }
    return false;
}

static uint32_t id_of(int i)
{
    devui_hdr_t h;
    (void)devui_hdr_decode(f.sent[i].buf, f.sent[i].len, &h);
    return h.id;
}

/* --- what the callback saw --------------------------------------------------------------------------------------- */

static struct {
    int heads, datas, ends;
    uint8_t head_result, end_result;
    uint16_t status, error_code;
    uint32_t size, retry;
    char type[80];
    uint8_t body[32768];
    size_t body_len;
    uint32_t last_offset;
    bool order_ok;
} seen;

static void cb(void *ctx, const devui_conn_fetch_ev_t *e)
{
    (void)ctx;
    if (e->kind == DEVUI_FETCH_EV_HEAD) {
        seen.heads++;
        seen.head_result = e->result;
        seen.status = e->status;
        seen.size = e->size;
        seen.retry = e->retry_after_ms;
        if (e->type != NULL && e->type_len < sizeof seen.type) {
            memcpy(seen.type, e->type, e->type_len);
            seen.type[e->type_len] = '\0';
        }
    } else if (e->kind == DEVUI_FETCH_EV_DATA) {
        seen.datas++;
        if (e->offset != seen.body_len) {
            seen.order_ok = false;
        }
        if (seen.body_len + e->len <= sizeof seen.body) {
            memcpy(seen.body + seen.body_len, e->data, e->len);
        }
        seen.body_len += e->len;
    } else {
        seen.ends++;
        seen.end_result = e->result;
        seen.error_code = e->error_code;
        if (e->retry_after_ms != 0) {
            seen.retry = e->retry_after_ms;
        }
    }
}

static void reset_seen(void)
{
    memset(&seen, 0, sizeof seen);
    seen.order_ok = true;
}

static void feed_reply(devui_conn_t *c, uint32_t id, uint8_t result, uint32_t size, uint32_t retry)
{
    uint8_t p[256], b4[4], s2[2];
    size_t u = 0;
    devui_put_u32(b4, id);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_FETCH_ID, b4, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_FETCH_RESULT, &result, 1);
    if (result == DEVUI_FETCH_RESULT_OK) {
        devui_put_u16(s2, 200);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_FETCH_STATUS, s2, 2);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_FETCH_TYPE, "text/calendar", 13);
        devui_put_u32(b4, size);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_FETCH_SIZE, b4, 4);
    }
    if (retry != 0) {
        devui_put_u32(b4, retry);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_RETRY_AFTER_MS, b4, 4);
    }
    feed(c, DEVUI_T_FETCH_REPLY, p, u);
}

static uint8_t body_byte(uint32_t i)
{
    return (uint8_t)(i * 7u + 3u);
}

static void feed_chunk(devui_conn_t *c, uint32_t id, uint32_t off, size_t n)
{
    uint8_t p[2048];
    size_t i;
    devui_put_u32(p, id);
    devui_put_u32(p + 4, off);
    for (i = 0; i < n; i++) {
        p[8 + i] = body_byte((uint32_t)(off + i));
    }
    feed(c, DEVUI_T_FETCH_CHUNK, p, 8 + n);
}

static const char *URL = "https://outlook.office365.com/owa/calendar/abc/calendar.ics";

static int ask(devui_conn_t *c)
{
    devui_conn_fetch_req_t q;
    memset(&q, 0, sizeof q);
    q.url = URL;
    return devui_conn_fetch(c, &q, cb, NULL);
}

/* --- tests ------------------------------------------------------------------------------------------------------- */

/* With no FETCH_QUOTA in the HELLO_ACK, nothing goes: the cloud of this connection takes no FETCH (§13o.1). */
static void test_needs_the_quota(void)
{
    devui_conn_t *c;
    setup();
    with_quota = false;
    c = new_conn();
    to_ready(c);
    CHECK(ask(c) == DEVUI_ERR_UNSUPPORTED);
    CHECK(f.n_sent == 0 || frames_of(0, DEVUI_T_FETCH, (int[1]){0}, 1) == 0);
    free_conn(c);
    /* control: with it, the same request goes */
    setup();
    with_quota = true;
    c = new_conn();
    to_ready(c);
    CHECK(ask(c) == DEVUI_OK);
    {
        int idx[2];
        CHECK(frames_of(0, DEVUI_T_FETCH, idx, 2) == 1);
    }
    free_conn(c);
}

/* The FETCH's TLVs: the URL, the method only in a POST, the headers in their form, the body, the tag, the FETCH_MAX
 * and the body's credit (§13o.2). */
static void test_the_fetch_frame(void)
{
    devui_conn_t *c;
    devui_conn_fetch_req_t q;
    devui_conn_fetch_header_t h[2] = {{"Content-Type", "application/json"}, {"Authorization", "Bearer t"}};
    uint8_t tag[32];
    int idx[2];
    devui_tlv_t t;
    setup();
    c = new_conn();
    to_ready(c);
    memset(tag, 0xAB, sizeof tag);
    memset(&q, 0, sizeof q);
    q.url = "https://api.exemplo.com.br/v1/leituras";
    q.method = DEVUI_FETCH_METHOD_POST;
    q.headers = h;
    q.n_headers = 2;
    q.body = (const uint8_t *)"{\"t\":21.5}";
    q.body_len = 10;
    q.tag = tag;
    q.max = 4096;
    CHECK(devui_conn_fetch(c, &q, cb, NULL) == DEVUI_OK);
    CHECK(frames_of(0, DEVUI_T_FETCH, idx, 2) == 1);
    CHECK(tlv_of(idx[0], DEVUI_TLV_FETCH_URL, &t) && t.len == strlen(q.url) && memcmp(t.value, q.url, t.len) == 0);
    CHECK(tlv_of(idx[0], DEVUI_TLV_FETCH_METHOD, &t) && t.value[0] == DEVUI_FETCH_METHOD_POST);
    CHECK(tlv_of(idx[0], DEVUI_TLV_FETCH_HEADERS, &t) && devui_fetch_headers_ok(t.value, t.len) && t.value[0] == 2);
    CHECK(tlv_of(idx[0], DEVUI_TLV_FETCH_BODY, &t) && t.len == 10);
    CHECK(tlv_of(idx[0], DEVUI_TLV_FETCH_TAG, &t) && t.len == 32 && t.value[0] == 0xAB);
    CHECK(tlv_of(idx[0], DEVUI_TLV_FETCH_MAX, &t) && devui_get_u32(t.value) == 4096);
    CHECK(tlv_of(idx[0], DEVUI_TLV_CREDIT_BYTES, &t) && devui_get_u32(t.value) == 4u * (2048u - 16u));
    /* the cloud's receiver takes it as it is (the same rule, §13o.2) */
    {
        devui_rx_config_t rc;
        devui_rx_t rx;
        devui_rx_out_t o;
        memset(&rc, 0, sizeof rc);
        rc.role = DEVUI_ROLE_CLOUD;
        rc.max_rx_frame = 4096;
        rc.max_rx_msg = 65536;
        rc.max_sessions = 4;
        devui_rx_init(&rx, &rc);
        devui_rx_set_phase(&rx, DEVUI_PHASE_READY);
        devui_rx_feed(&rx, f.sent[idx[0]].buf, f.sent[idx[0]].len, &o);
        CHECK(o.kind == DEVUI_RX_CONTROL);
    }
    free_conn(c);
}

/* What the app gets wrong is refused here, with nothing sent: a URL not https or with a space, a body in a GET, a
 * header with CR/LF or a bad name, more than 4 headers, a method of its own. */
static void test_refused_before_sending(void)
{
    devui_conn_t *c;
    devui_conn_fetch_req_t q;
    devui_conn_fetch_header_t crlf = {"Accept", "a\r\nHost: evil"}, bad = {"Bad Name", "v"}, five[5];
    int idx[2], i;
    setup();
    c = new_conn();
    to_ready(c);
    memset(&q, 0, sizeof q);
    q.url = "http://exemplo.com/x";
    CHECK(devui_conn_fetch(c, &q, cb, NULL) == DEVUI_ERR_INVALID);
    q.url = "https://exemplo.com/a b";
    CHECK(devui_conn_fetch(c, &q, cb, NULL) == DEVUI_ERR_INVALID);
    q.url = URL;
    q.body = (const uint8_t *)"x";
    q.body_len = 1;
    CHECK(devui_conn_fetch(c, &q, cb, NULL) == DEVUI_ERR_INVALID); /* a body in a GET */
    q.body = NULL;
    q.body_len = 0;
    q.headers = &crlf;
    q.n_headers = 1;
    CHECK(devui_conn_fetch(c, &q, cb, NULL) == DEVUI_ERR_INVALID);
    q.headers = &bad;
    CHECK(devui_conn_fetch(c, &q, cb, NULL) == DEVUI_ERR_INVALID);
    for (i = 0; i < 5; i++) {
        five[i].name = "X";
        five[i].value = "v";
    }
    q.headers = five;
    q.n_headers = 5;
    CHECK(devui_conn_fetch(c, &q, cb, NULL) == DEVUI_ERR_INVALID);
    q.headers = NULL;
    q.n_headers = 0;
    q.method = 3;
    CHECK(devui_conn_fetch(c, &q, cb, NULL) == DEVUI_ERR_INVALID);
    CHECK(frames_of(0, DEVUI_T_FETCH, idx, 2) == 0);
    free_conn(c);
}

/* The FETCH_REPLY and the body: HEAD, the bytes in order by the credit (a FETCH_WANT at the half), END at the last
 * byte; a piece before the next byte (a repeat) is dropped. */
static void test_reply_and_body(void)
{
    devui_conn_t *c;
    int idx[8], n0, i;
    uint32_t id;
    const uint32_t size = 20000, piece = 2032;
    devui_tlv_t t;
    bool body_ok = true;
    setup();
    reset_seen();
    c = new_conn();
    to_ready(c);
    CHECK(ask(c) == DEVUI_OK);
    CHECK(frames_of(0, DEVUI_T_FETCH, idx, 2) == 1);
    id = id_of(idx[0]);
    feed_reply(c, id, DEVUI_FETCH_RESULT_OK, size, 0);
    CHECK(seen.heads == 1 && seen.head_result == DEVUI_FETCH_RESULT_OK && seen.status == 200 && seen.size == size);
    CHECK_STREQ(seen.type, "text/calendar");
    n0 = f.n_sent;
    /* two pieces (half the window of 4 × 2,032): a FETCH_WANT from the next byte, with no REWIND */
    feed_chunk(c, id, 0, piece);
    feed_chunk(c, id, piece, piece);
    CHECK(frames_of(n0, DEVUI_T_FETCH_WANT, idx, 8) == 1);
    CHECK(tlv_of(idx[0], DEVUI_TLV_OFFSET, &t) && devui_get_u32(t.value) == 2 * piece);
    CHECK(!tlv_of(idx[0], DEVUI_TLV_FETCH_FLAGS, &t));
    /* a repeat of a piece already taken is dropped */
    feed_chunk(c, id, 0, piece);
    CHECK(seen.body_len == 2 * piece);
    for (i = 2; (uint32_t)i * piece < size; i++) {
        uint32_t off = (uint32_t)i * piece;
        feed_chunk(c, id, off, off + piece > size ? size - off : piece);
    }
    CHECK(seen.ends == 1 && seen.end_result == DEVUI_FETCH_RESULT_OK);
    CHECK(seen.body_len == size && seen.order_ok);
    for (i = 0; (uint32_t)i < size; i++) {
        if (seen.body[i] != body_byte((uint32_t)i)) {
            body_ok = false;
        }
    }
    CHECK(body_ok);
    /* the slot is free again */
    CHECK(ask(c) == DEVUI_OK);
    free_conn(c);
}

/* An answer with no body: HEAD and END at once (igual, a refusal with its wait). */
static void test_reply_with_no_body(void)
{
    devui_conn_t *c;
    int idx[2];
    setup();
    reset_seen();
    c = new_conn();
    to_ready(c);
    CHECK(ask(c) == DEVUI_OK);
    CHECK(frames_of(0, DEVUI_T_FETCH, idx, 2) == 1);
    feed_reply(c, id_of(idx[0]), DEVUI_FETCH_RESULT_SAME, 0, 0);
    CHECK(seen.heads == 1 && seen.ends == 1 && seen.end_result == DEVUI_FETCH_RESULT_SAME && seen.datas == 0);
    reset_seen();
    f.now += 10000; /* the bucket */
    CHECK(ask(c) == DEVUI_OK);
    CHECK(frames_of(idx[0] + 1, DEVUI_T_FETCH, idx, 2) == 1);
    feed_reply(c, id_of(idx[0]), DEVUI_FETCH_RESULT_LIMIT, 0, 5000);
    CHECK(seen.ends == 1 && seen.end_result == DEVUI_FETCH_RESULT_LIMIT && seen.retry == 5000);
    /* a FETCH_REPLY of nothing waited is dropped, with no callback */
    reset_seen();
    feed_reply(c, 999, DEVUI_FETCH_RESULT_OK, 10, 0);
    CHECK(seen.heads == 0 && seen.ends == 0);
    free_conn(c);
}

/* Silence with credit open: the FETCH_WANT again after DEVUI_FETCH_REPEAT_MS, with no REWIND (the TCP delivers what is
 * on its way; spec §13o.4); a piece past the next byte marks a gap, and the next one goes with REWIND; the body that
 * stops for DEVUI_FETCH_GIVEUP_MS ends with indisponivel and a FETCH_WANT of credit 0. */
static void test_silence_gap_and_give_up(void)
{
    devui_conn_t *c;
    int idx[8], n0;
    uint32_t id;
    devui_tlv_t t;
    setup();
    reset_seen();
    c = new_conn();
    to_ready(c);
    CHECK(ask(c) == DEVUI_OK);
    CHECK(frames_of(0, DEVUI_T_FETCH, idx, 2) == 1);
    id = id_of(idx[0]);
    feed_reply(c, id, DEVUI_FETCH_RESULT_OK, 50000, 0);
    feed_chunk(c, id, 0, 1000);
    n0 = f.n_sent;
    f.now += DEVUI_FETCH_REPEAT_MS - 1;
    devui_conn_tick(c);
    CHECK(frames_of(n0, DEVUI_T_FETCH_WANT, idx, 8) == 0);
    f.now += 1;
    devui_conn_tick(c);
    CHECK(frames_of(n0, DEVUI_T_FETCH_WANT, idx, 8) == 1);
    CHECK(tlv_of(idx[0], DEVUI_TLV_OFFSET, &t) && devui_get_u32(t.value) == 1000);
    CHECK(!tlv_of(idx[0], DEVUI_TLV_FETCH_FLAGS, &t));
    /* a gap: the piece past the next byte is dropped, and the next FETCH_WANT asks again with REWIND */
    feed_chunk(c, id, 3000, 1000);
    CHECK(seen.body_len == 1000);
    n0 = f.n_sent;
    f.now += DEVUI_FETCH_REPEAT_MS;
    devui_conn_tick(c);
    CHECK(frames_of(n0, DEVUI_T_FETCH_WANT, idx, 8) == 1);
    CHECK(tlv_of(idx[0], DEVUI_TLV_FETCH_FLAGS, &t) && (t.value[0] & DEVUI_FETCH_FLAG_REWIND) != 0);
    CHECK(seen.ends == 0);
    /* the give-up */
    n0 = f.n_sent;
    f.now += DEVUI_FETCH_GIVEUP_MS;
    devui_conn_tick(c);
    CHECK(seen.ends == 1 && seen.end_result == DEVUI_FETCH_RESULT_UNAVAILABLE);
    CHECK(frames_of(n0, DEVUI_T_FETCH_WANT, idx, 8) == 1 && tlv_of(idx[0], DEVUI_TLV_CREDIT_BYTES, &t) &&
          devui_get_u32(t.value) == 0);
    free_conn(c);
}

/* No FETCH_REPLY in time, the drop, the ERROR of the cloud: END once with indisponivel (and the ERROR's code). */
static void test_waits_drop_and_error(void)
{
    devui_conn_t *c;
    int idx[2];
    uint8_t p[16], e2[2];
    size_t u = 0;
    devui_hdr_t h;
    setup();
    reset_seen();
    c = new_conn();
    to_ready(c);
    CHECK(ask(c) == DEVUI_OK);
    f.now += DEVUI_FETCH_REPLY_WAIT_MS;
    devui_conn_tick(c);
    CHECK(seen.ends == 1 && seen.end_result == DEVUI_FETCH_RESULT_UNAVAILABLE);
    reset_seen();
    f.now += 10000;
    CHECK(ask(c) == DEVUI_OK);
    drop(c);
    CHECK(seen.ends == 1 && seen.end_result == DEVUI_FETCH_RESULT_UNAVAILABLE);
    free_conn(c);
    /* the ERROR to the FETCH */
    setup();
    reset_seen();
    c = new_conn();
    to_ready(c);
    CHECK(ask(c) == DEVUI_OK);
    CHECK(frames_of(0, DEVUI_T_FETCH, idx, 2) == 1);
    devui_put_u16(e2, 4400);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ERROR_CODE, e2, 2);
    {
        uint8_t b[64];
        h.type = DEVUI_T_ERROR;
        h.flags = 0;
        h.session = 0;
        h.id = id_of(idx[0]);
        devui_hdr_encode(&h, b);
        memcpy(b + DEVUI_HDR_SIZE, p, u);
        devui_conn_on_message(c, b, DEVUI_HDR_SIZE + u);
    }
    CHECK(seen.ends == 1 && seen.error_code == 4400);
    free_conn(c);
}

/* Two in flight at most, and the bucket of FETCH_QUOTA (a burst of 5, 10 a minute): the sixth in a row is refused
 * here, with nothing sent, and one goes again 6 s later. */
static void test_slots_and_bucket(void)
{
    devui_conn_t *c;
    int idx[8], i;
    setup();
    reset_seen();
    c = new_conn();
    to_ready(c);
    CHECK(ask(c) == DEVUI_OK);
    CHECK(ask(c) == DEVUI_OK);
    CHECK(ask(c) == DEVUI_ERR_FETCH_SLOTS);
    CHECK(frames_of(0, DEVUI_T_FETCH, idx, 8) == 2);
    for (i = 0; i < 2; i++) {
        feed_reply(c, id_of(idx[i]), DEVUI_FETCH_RESULT_SAME, 0, 0);
    }
    for (i = 0; i < 3; i++) {
        CHECK(ask(c) == DEVUI_OK);
        CHECK(frames_of(0, DEVUI_T_FETCH, idx, 8) == 3 + i);
        feed_reply(c, id_of(idx[2 + i]), DEVUI_FETCH_RESULT_SAME, 0, 0);
    }
    CHECK(ask(c) == DEVUI_ERR_FETCH_BUCKET);
    f.now += 6000;
    CHECK(ask(c) == DEVUI_OK);
    free_conn(c);
}

int main(void)
{
    test_needs_the_quota();
    test_the_fetch_frame();
    test_refused_before_sending();
    test_reply_and_body();
    test_reply_with_no_body();
    test_silence_gap_and_give_up();
    test_waits_drop_and_error();
    test_slots_and_bucket();
    return TEST_RESULT();
}

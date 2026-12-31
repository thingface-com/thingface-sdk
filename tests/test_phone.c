/* The phone's resources on the device (recursos-1.md, P96): devui_conn_notify, the list of alarms (devui_alarms.h) and the
 * PHONE_EVENT against a fake HAL and a fake cloud that reads what went and answers it. */

#include "devui/devui_alarms.h"
#include "devui/devui_conn.h"
#include "devui_test.h"
#include "sha256.h"

#include <stdlib.h>

#if DEVUI_PGM
/* the "8266" profile's build (test_phone_8266): the core's constants are read through memcpy_P (tests/pgm/pgmspace.h) */
void *memcpy_P(void *dst, const void *src, size_t n)
{
    return memcpy(dst, src, n);
}
#endif

/* --- fake HAL --------------------------------------------------------------------------------------------------- */

#define MAX_SENT 128

typedef struct {
    uint8_t buf[DEVUI_CONN_TXBUF];
    size_t len;
} sent_t;

static struct {
    uint64_t now;
    sent_t sent[MAX_SENT];
    int n_sent;
    int closes;
    int again; /* the transport has no room: DEVUI_ERR_AGAIN */
    uint32_t rng;
    char log[4096];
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
    if (f.again) {
        return DEVUI_ERR_AGAIN;
    }
    CHECK(f.n_sent < MAX_SENT && len <= DEVUI_CONN_TXBUF);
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
    (void)key;
    (void)buf;
    (void)len;
    return DEVUI_ERR_NOT_FOUND;
}

static int s_store(void *ctx, const char *key, const void *buf, size_t len)
{
    (void)ctx;
    (void)key;
    (void)buf;
    (void)len;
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
static devui_conn_events_t ev;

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
    memset(&ev, 0, sizeof ev);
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

/* The quota the HELLO_ACK brings (NOTIFY_QUOTA, five u16); NULL: a cloud with no such resource. */
static const uint16_t FULL[5] = {5, 10, 50, 3, 10};

static uint32_t hello_options; /* the OPTIONS of the last HELLO */

static void hello_read(void)
{
    devui_tlv_iter_t it;
    devui_tlv_t t;
    hello_options = 0;
    CHECK(f.n_sent > 0 && f.sent[f.n_sent - 1].buf[0] == DEVUI_T_HELLO);
    devui_tlv_iter_init(&it, f.sent[f.n_sent - 1].buf + DEVUI_HDR_SIZE, f.sent[f.n_sent - 1].len - DEVUI_HDR_SIZE);
    while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
        if (t.type == DEVUI_TLV_OPTIONS) {
            hello_options = devui_get_u32(t.value);
        }
    }
}

static void to_ready(devui_conn_t *c, bool owned, const uint16_t *quota)
{
    static const uint8_t nonce[32] = {1, 2, 3};
    static const uint8_t conn[8] = {0xC0, 0xC1};
    uint8_t p[128], t8[8], one = owned ? 1u : 0u, b2[2], b4[4], q[10];
    int i;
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
    hello_read();
    u = 0;
    devui_put_u16(b2, 4096);
    devui_put_u32(b4, 65536);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_MAX_TX_FRAME, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UPLINK_WINDOW, b4, 4);
    if (quota != NULL) {
        for (i = 0; i < 5; i++) {
            devui_put_u16(q + 2 * i, quota[i]);
        }
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_NOTIFY_QUOTA, q, 10);
    }
    feed(c, DEVUI_T_HELLO_ACK, p, u);
    CHECK(c->state == DEVUI_CONN_READY);
    f.n_sent = 0;
}

static void drop(devui_conn_t *c)
{
    devui_conn_on_closed(c, 1006);
}

static devui_conn_t *new_conn(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    if (c != NULL) {
        CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    }
    return c;
}

static void free_conn(devui_conn_t *c)
{
    devui_conn_deinit(c);
    free(c);
}

/* --- the notices and the alerts (§2) ------------------------------------------------------------------------------- */

static int notify(devui_conn_t *c, const char *text, uint8_t kind, uint8_t level, const char *route)
{
    return devui_conn_notify(c, text, text != NULL ? strlen(text) : 0u, kind, level, route,
                             route != NULL ? strlen(route) : 0u);
}

/* The TLV type of the last frame sent, or NULL; its length in *len. */
static const uint8_t *last_tlv(uint8_t type, size_t *len)
{
    devui_tlv_iter_t it;
    devui_tlv_t t;
    if (f.n_sent == 0) {
        return NULL;
    }
    devui_tlv_iter_init(&it, f.sent[f.n_sent - 1].buf + DEVUI_HDR_SIZE, f.sent[f.n_sent - 1].len - DEVUI_HDR_SIZE);
    while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
        if (t.type == type) {
            *len = t.len;
            return t.value;
        }
    }
    return NULL;
}

static bool last_is(uint8_t type, const char *value)
{
    size_t n = 0;
    const uint8_t *v = last_tlv(type, &n);
    return v != NULL && n == strlen(value) && memcmp(v, value, n) == 0;
}

static uint32_t last_id(void)
{
    devui_hdr_t h;
    return f.n_sent > 0 && devui_hdr_decode(f.sent[f.n_sent - 1].buf, f.sent[f.n_sent - 1].len, &h) ? h.id : 0u;
}

/* An ERROR of the cloud to the frame id; retry 0: no RETRY_AFTER_MS. */
static void feed_error(devui_conn_t *c, uint32_t id, uint16_t code, uint32_t retry)
{
    uint8_t p[32], b[DEVUI_HDR_SIZE + 32], v[4];
    size_t u = 0;
    devui_hdr_t h;
    devui_put_u16(v, code);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ERROR_CODE, v, 2);
    if (retry != 0) {
        devui_put_u32(v, retry);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_RETRY_AFTER_MS, v, 4);
    }
    h.type = DEVUI_T_ERROR;
    h.flags = 0;
    h.session = 0;
    h.id = id;
    devui_hdr_encode(&h, b);
    memcpy(b + DEVUI_HDR_SIZE, p, u);
    devui_conn_on_message(c, b, DEVUI_HDR_SIZE + u);
}

/* The route's grammar (§13q.2 of the devui-1): the wire's spelling. */
static void test_route_rule(void)
{
    static const char *const good[] = {"/", "/cameras/3", "/a%20b", "/a%C3%A3", "/x/", "/a//b", "/a:b@c,;=+$!*()[]{}|^~"};
    static const char *const bad[] = {"", "a", "//x", "/a b", "/a\"", "/a'", "/a`", "/a#b", "/a&b", "/a<", "/a>", "/a?b",
                                      "/a\\b", "/a%", "/a%2", "/a%2g", "/a%g2", "/\xc3\xa3", "/a\x7f", "/a\n"};
    char big[258];
    size_t i;
    for (i = 0; i < sizeof good / sizeof good[0]; i++) {
        CHECK(devui_route_ok((const uint8_t *)good[i], strlen(good[i])));
    }
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(!devui_route_ok((const uint8_t *)bad[i], strlen(bad[i])));
    }
    memset(big, 'a', sizeof big);
    big[0] = '/';
    CHECK(devui_route_ok((const uint8_t *)big, 256) && !devui_route_ok((const uint8_t *)big, 257));
    CHECK(!devui_route_ok(NULL, 1));
    CHECK(!devui_route_ok((const uint8_t *)"/\0a", 3)); /* a NUL inside */
}

/* As the app writes it: the '/' may be missing, and the rest of the rule is the same. */
static void test_route_app(void)
{
    static const char *const bad[] = {"", "//x", "a b", "a?b", "#a", "a%2", "\xc3\xa3"};
    char big[257];
    bool slash = true;
    size_t i;
    CHECK(devui_route_app_ok((const uint8_t *)"/", 1, &slash) && !slash);
    CHECK(devui_route_app_ok((const uint8_t *)"/cameras/3", 10, &slash) && !slash);
    CHECK(devui_route_app_ok((const uint8_t *)"cameras/3", 9, &slash) && slash);
    CHECK(devui_route_app_ok((const uint8_t *)"a//b", 4, &slash) && slash);
    CHECK(devui_route_app_ok((const uint8_t *)"%20", 3, &slash) && slash);
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(!devui_route_app_ok((const uint8_t *)bad[i], strlen(bad[i]), &slash));
    }
    memset(big, 'a', sizeof big); /* the '/' put in front counts in the 256 */
    CHECK(devui_route_app_ok((const uint8_t *)big, 255, &slash) && slash);
    CHECK(!devui_route_app_ok((const uint8_t *)big, 256, &slash));
    CHECK(!devui_route_app_ok(NULL, 1, &slash));
}

static void test_notify_frame(void)
{
    devui_conn_t *c;
    size_t n = 0;
    char big[122], route[258];
    setup();
    c = new_conn();
    CHECK(notify(c, "o port\xc3\xa3o abriu", 0, 0, NULL) == DEVUI_ERR_STATE); /* offline */
    to_ready(c, true, FULL);
    CHECK(notify(c, "o port\xc3\xa3o abriu", 0, 0, NULL) == DEVUI_OK && f.n_sent == 1);
    CHECK(f.sent[0].buf[0] == DEVUI_T_NOTIFY && f.sent[0].buf[1] == 0 && devui_get_u16(f.sent[0].buf + 2) == 0);
    CHECK(last_is(DEVUI_TLV_NOTIFY_TEXT, "o port\xc3\xa3o abriu"));
    CHECK(last_tlv(DEVUI_TLV_NOTIFY_LEVEL, &n) == NULL && last_tlv(DEVUI_TLV_NOTIFY_ROUTE, &n) == NULL);
    CHECK(notify(c, "alagou", 2, 1, "/cameras/3") == DEVUI_OK && f.n_sent == 2);
    CHECK(last_is(DEVUI_TLV_NOTIFY_TEXT, "alagou") && last_is(DEVUI_TLV_NOTIFY_KIND, "\x02") &&
          last_is(DEVUI_TLV_NOTIFY_LEVEL, "\x01") && last_is(DEVUI_TLV_NOTIFY_ROUTE, "/cameras/3"));
    /* refused here, and nothing goes */
    memset(big, 'a', sizeof big);
    big[121] = '\0';
    memset(route, 'a', sizeof route);
    route[0] = '/';
    route[257] = '\0';
    CHECK(notify(c, big, 0, 0, NULL) == DEVUI_ERR_INVALID);
    CHECK(notify(c, NULL, 0, 0, NULL) == DEVUI_ERR_INVALID && notify(c, "", 0, 0, NULL) == DEVUI_ERR_INVALID);
    CHECK(notify(c, "a\nb", 0, 0, NULL) == DEVUI_ERR_INVALID && notify(c, "a", 0, 2, NULL) == DEVUI_ERR_INVALID);
    CHECK(notify(c, "a", 0, 0, "as cameras") == DEVUI_ERR_INVALID && notify(c, "a", 0, 0, route) == DEVUI_ERR_INVALID);
    CHECK(f.n_sent == 2);
    /* the largest one, whole */
    big[120] = '\0';
    route[256] = '\0';
    CHECK(notify(c, big, 255, 1, route) == DEVUI_OK && f.n_sent == 3 && last_is(DEVUI_TLV_NOTIFY_ROUTE, route));
    /* the '/' the app did not write is put here, up to the same largest one */
    CHECK(notify(c, "a", 0, 0, "cameras/3") == DEVUI_OK && f.n_sent == 4 && last_is(DEVUI_TLV_NOTIFY_ROUTE, "/cameras/3") &&
          last_is(DEVUI_TLV_NOTIFY_TEXT, "a"));
    CHECK(notify(c, big, 255, 1, route + 1) == DEVUI_OK && f.n_sent == 5 && last_is(DEVUI_TLV_NOTIFY_ROUTE, route) &&
          last_is(DEVUI_TLV_NOTIFY_TEXT, big));
    route[0] = 'a'; /* 256 without it */
    CHECK(notify(c, "a", 0, 0, route) == DEVUI_ERR_INVALID && f.n_sent == 5);
    free_conn(c);
}

/* Who takes it: the NOTIFY_QUOTA is the announcement, and a 0 is a resource the product does not declare. */
static void test_notify_announced(void)
{
    static const uint16_t no_alert[5] = {5, 10, 50, 0, 0}, no_notice[5] = {0, 0, 0, 3, 10};
    devui_conn_t *c;
    setup();
    c = new_conn();
    to_ready(c, true, NULL);
    CHECK(notify(c, "a", 0, 0, NULL) == DEVUI_ERR_UNSUPPORTED && notify(c, "a", 0, 1, NULL) == DEVUI_ERR_UNSUPPORTED);
    drop(c);
    to_ready(c, true, no_alert);
    CHECK(notify(c, "a", 0, 1, NULL) == DEVUI_ERR_UNSUPPORTED && f.n_sent == 0 && notify(c, "a", 0, 0, NULL) == DEVUI_OK);
    drop(c);
    to_ready(c, true, no_notice);
    CHECK(notify(c, "a", 0, 0, NULL) == DEVUI_ERR_UNSUPPORTED && f.n_sent == 0 && notify(c, "a", 0, 1, NULL) == DEVUI_OK);
    drop(c); /* the announcement is of its connection only */
    CHECK(notify(c, "a", 0, 1, NULL) == DEVUI_ERR_STATE);
    to_ready(c, true, NULL);
    CHECK(notify(c, "a", 0, 1, NULL) == DEVUI_ERR_UNSUPPORTED);
    drop(c);
    to_ready(c, false, FULL); /* the limbo */
    CHECK(notify(c, "a", 0, 0, NULL) == DEVUI_ERR_STATE);
    free_conn(c);
}

/* The 4429: its level waits what the cloud says, across a reconnection too; the other level never waits for it. */
static void test_notify_wait(void)
{
    devui_conn_t *c;
    uint32_t first;
    setup();
    c = new_conn();
    to_ready(c, true, FULL);
    CHECK(notify(c, "a", 0, 0, NULL) == DEVUI_OK);
    first = last_id();
    feed_error(c, first, DEVUI_CODE_BAD_FRAME, 60000); /* another code makes nothing wait */
    CHECK(notify(c, "b", 0, 0, NULL) == DEVUI_OK);
    feed_error(c, first + 50u, DEVUI_CODE_QUOTA, 60000); /* nor another frame's */
    CHECK(notify(c, "b", 0, 0, NULL) == DEVUI_OK);
    feed_error(c, last_id(), DEVUI_CODE_QUOTA, 3600000); /* above the 10 min of §6.9: a limit of the hour or of the day */
    f.n_sent = 0;
    CHECK(notify(c, "c", 0, 0, NULL) == DEVUI_ERR_QUOTA && f.n_sent == 0);
    CHECK(notify(c, "c", 0, 1, NULL) == DEVUI_OK); /* the alert goes */
    f.now += 3599000;
    CHECK(notify(c, "c", 0, 0, NULL) == DEVUI_ERR_QUOTA);
    f.now += 2000;
    CHECK(notify(c, "c", 0, 0, NULL) == DEVUI_OK);
    /* across a reconnection, as the cloud counts by device */
    feed_error(c, last_id(), DEVUI_CODE_QUOTA, 7200000);
    drop(c);
    to_ready(c, true, FULL);
    CHECK(notify(c, "c", 0, 0, NULL) == DEVUI_ERR_QUOTA);
    f.now += 7200000;
    CHECK(notify(c, "c", 0, 0, NULL) == DEVUI_OK);
    /* a cloud that says no wait: a minute; one that says 49 days: a day at most */
    feed_error(c, last_id(), DEVUI_CODE_QUOTA, 0);
    CHECK(notify(c, "c", 0, 0, NULL) == DEVUI_ERR_QUOTA);
    f.now += 61000;
    CHECK(notify(c, "c", 0, 0, NULL) == DEVUI_OK);
    feed_error(c, last_id(), DEVUI_CODE_QUOTA, 0xFFFFFFFFu);
    f.now += 86401000;
    CHECK(notify(c, "c", 0, 0, NULL) == DEVUI_OK);
    /* an id of the connection before never names a notice of this one */
    first = last_id();
    drop(c);
    to_ready(c, true, FULL);
    feed_error(c, first, DEVUI_CODE_QUOTA, 60000);
    CHECK(notify(c, "c", 0, 0, NULL) == DEVUI_OK);
    /* a 4429 that arrives after two others went still makes the level wait, and only that one */
    first = last_id();
    CHECK(notify(c, "d", 0, 1, NULL) == DEVUI_OK);
    CHECK(notify(c, "d", 0, 0, NULL) == DEVUI_OK && notify(c, "d", 0, 0, NULL) == DEVUI_OK);
    feed_error(c, first, DEVUI_CODE_QUOTA, 60000);
    CHECK(notify(c, "e", 0, 0, NULL) == DEVUI_ERR_QUOTA && notify(c, "e", 0, 1, NULL) == DEVUI_OK);
    free_conn(c);
}

/* A transport with no room: the notice is refused and nothing is kept, the connection stays, and the ids go on. */
static void test_notify_no_room(void)
{
    devui_conn_t *c;
    char text[121], route[257];
    uint32_t id;
    setup();
    c = new_conn();
    to_ready(c, true, FULL);
    memset(text, 'a', sizeof text);
    text[120] = '\0';
    memset(route, 'b', sizeof route);
    route[0] = '/';
    route[256] = '\0';
    CHECK(notify(c, "a", 0, 0, NULL) == DEVUI_OK);
    id = last_id();
    f.again = 1;
    CHECK(notify(c, text, 0, 1, route) == DEVUI_ERR_QUEUE_FULL && c->ctlq_len == 0 && f.closes == 0);
    CHECK(devui_conn_send(c, 0, DEVUI_F_TEXT, (const uint8_t *)"{}", 2) == DEVUI_OK); /* waits in the queue */
    f.again = 0;
    f.now += 1000;
    devui_conn_tick(c);
    CHECK(notify(c, text, 0, 1, route) == DEVUI_OK && last_id() == id + 2u && f.closes == 0);
    free_conn(c);
}

/* --- the list of alarms (§3) --------------------------------------------------------------------------------------- */

/* The text and the id of the last DB sent. */
static char json[4200];
static uint32_t db_id;

static const char *last_db(void)
{
    devui_hdr_t h;
    devui_tlv_iter_t it;
    devui_tlv_t t;
    int i, first = f.n_sent;
    size_t n = 0;
    static uint8_t whole[4300];
    json[0] = '\0';
    db_id = 0;
    /* its pieces, from the last frame back */
    for (i = f.n_sent - 1; i >= 0 && devui_hdr_decode(f.sent[i].buf, f.sent[i].len, &h) && h.type == DEVUI_T_DB &&
                           (db_id == 0 || h.id == db_id); i--) {
        db_id = h.id;
        first = i;
    }
    for (i = first; i < f.n_sent; i++) {
        memcpy(whole + n, f.sent[i].buf + DEVUI_HDR_SIZE, f.sent[i].len - DEVUI_HDR_SIZE);
        n += f.sent[i].len - DEVUI_HDR_SIZE;
    }
    devui_tlv_iter_init(&it, whole, n);
    if (devui_tlv_next(&it, &t) == DEVUI_TLV_OK && t.type == DEVUI_TLV_DB_QUERY) {
        memcpy(json, t.value, t.len);
        json[t.len] = '\0';
    }
    return json;
}

static void reply(devui_conn_t *c, uint8_t result, const char *answer, uint32_t retry)
{
    uint8_t p[512], b4[4];
    size_t u = 0;
    devui_put_u32(b4, db_id);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_DB_ID, b4, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_DB_RESULT, &result, 1);
    if (answer != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_DB_ANSWER, answer, (uint16_t)strlen(answer));
    }
    if (retry != 0) {
        devui_put_u32(b4, retry);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_RETRY_AFTER_MS, b4, 4);
    }
    f.n_sent = 0;
    feed(c, DEVUI_T_DB_REPLY, p, u);
}

#define LIST "65a1b2c3d4e5f60718293a4b"
#define HEAD(op) "{\"op\":\"" op "\",\"table\":\"alarms\",\"scope\":\"device\""

static struct {
    int n;
    devui_conn_alarms_result_t r;
    char tag[40], answer[128];
    int asked[70];     /* how many times each alarm was asked for */
    int give_up_at;    /* alarm() says false for this one, from 1; 0: never */
    int big;           /* every alarm the largest there is */
    int chars;         /* every text with this many characters; 0: the usual one */
    int calls_sdk;     /* alarm() breaks its rule and calls the core */
    int no_room;       /* the port's room says no */
    size_t need;
    const devui_conn_alarm_t *only; /* one alarm, this */
    devui_conn_t *c;
} al;

static void al_done(void *ctx, const devui_conn_alarms_result_t *r)
{
    CHECK(ctx == &al);
    al.n++;
    al.r = *r;
    snprintf(al.tag, sizeof al.tag, "%s", r->tag);
    al.answer[0] = '\0';
    if (r->answer != NULL && r->len < sizeof al.answer) {
        memcpy(al.answer, r->answer, r->len);
        al.answer[r->len] = '\0';
    }
}

static bool al_alarm(void *ctx, uint16_t i, devui_conn_alarm_t *out)
{
    static char id[17], text[241], note[241], route[257];
    int k;
    CHECK(ctx == &al && i < 64 && out->id == NULL && out->at == 0);
    al.asked[i]++;
    if (al.give_up_at == i + 1) {
        return false;
    }
    if (al.calls_sdk) {
        (void)devui_conn_notify(al.c, "x", 1, 0, 0, NULL, 0);
    }
    if (al.only != NULL) {
        *out = *al.only;
        return true;
    }
    snprintf(id, sizeof id, "a-%u", (unsigned)i);
    out->id = id;
    if (al.big) {
        memcpy(id, "abcdefghijklmn", 14);
        id[14] = (char)('0' + i / 10u);
        id[15] = (char)('0' + i % 10u);
        id[16] = '\0';
        for (k = 0; k < 60; k++) {
            memcpy(text + 4 * k, "\xf0\x9f\x9a\xaa", 4); /* 4 bytes, one character */
        }
        text[240] = '\0';
        memcpy(note, text, sizeof note);
        memset(route, 'r', 256);
        route[0] = '/';
        route[256] = '\0';
        out->text = text;
        out->note = note;
        out->route = route;
        out->hour = 23;
        out->minute = 59;
        out->days = 0x7F;
        return true;
    }
    out->text = "Rem\xc3\xa9" "dio \"A\\B\"";
    if (al.chars > 0) {
        memset(text, 't', sizeof text);
        text[al.chars] = '\0';
        out->text = text;
    }
    if (i % 2u == 0u) {
        out->at = 1798507800 + i;
    } else {
        out->hour = 7;
        out->minute = 5;
        out->days = 0x15; /* Monday, Wednesday, Friday */
        out->note = "2 comprimidos";
        out->route = "/remedios";
    }
    return true;
}

static bool al_room(void *ctx, size_t need)
{
    CHECK(ctx == &al);
    al.need = need;
    return !al.no_room;
}

static devui_conn_alarms_t A;

static devui_conn_t *al_start(void)
{
    setup();
    memset(&al, 0, sizeof al);
    memset(&A, 0xA5, sizeof A); /* the port's memory comes as it comes */
    A.alarm = al_alarm;
    A.done = al_done;
    A.room = al_room;
    A.ctx = &al;
    al.c = new_conn();
    to_ready(al.c, true, FULL);
    return al.c;
}

static int count(const char *in, const char *what)
{
    int n = 0;
    for (in = strstr(in, what); in != NULL; in = strstr(in + 1, what)) {
        n++;
    }
    return n;
}

/* The whole way of a list: begin, the pieces, commit; each alarm once and in order, the JSON as §3 writes it. */
static void test_alarms_list(void)
{
    devui_conn_t *c = al_start();
    char have[32];
    int sent = 0, k, requests = 0;
    CHECK(devui_conn_alarms_set(c, &A, 3, NULL) == DEVUI_OK);
    CHECK(strcmp(last_db(), HEAD("alarms_begin") ",\"n\":3}") == 0);
    reply(c, 0, "{\"list\":\"" LIST "\"}", 0);
    CHECK(strcmp(last_db(), HEAD("alarms_add") ",\"list\":\"" LIST "\",\"alarms\":["
                 "{\"id\":\"a-0\",\"text\":\"Rem\xc3\xa9" "dio \\\"A\\\\B\\\"\",\"at\":1798507800},"
                 "{\"id\":\"a-1\",\"text\":\"Rem\xc3\xa9" "dio \\\"A\\\\B\\\"\",\"note\":\"2 comprimidos\",\"time\":\"07:05\","
                 "\"days\":[1,3,5],\"route\":\"/remedios\"},"
                 "{\"id\":\"a-2\",\"text\":\"Rem\xc3\xa9" "dio \\\"A\\\\B\\\"\",\"at\":1798507802}]}") == 0);
    CHECK(al.need == strlen(json) + 13u && al.n == 0);
    reply(c, 0, "{\"have\":3}", 0);
    CHECK(strcmp(last_db(), HEAD("alarms_commit") ",\"list\":\"" LIST "\"}") == 0 && al.n == 0);
    reply(c, 0, "{\"version\":8,\"phones\":2}", 0);
    CHECK(al.n == 1 && al.r.status == 0 && al.r.sent && al.r.version == 8 && al.r.phones == 2 && al.r.n == 3 &&
          al.r.bad == DEVUI_ALARMS_NONE && f.n_sent == 0);
    free_conn(c);

    /* 64 of them, the usual ones, the largest, and with each length of the text, so the requests end at every distance of the
     * room's end: never above 16 in a request, nor above what the connection takes, and each one whole */
    for (k = 0; k <= 61; k++) {
        c = al_start();
        al.big = k == 1;
        al.chars = k > 1 ? k - 1 : 0;
        sent = 0;
        requests = 0;
        CHECK(devui_conn_alarms_set(c, &A, 64, "v-1") == DEVUI_OK);
        CHECK(strcmp(last_db(), HEAD("alarms_get") "}") == 0);
        reply(c, 0, "{\"version\":0,\"n\":0,\"tag\":null}", 0);
        (void)last_db();
        reply(c, 0, "{\"list\":\"" LIST "\"}", 0);
        while (al.n == 0 && strstr(last_db(), "alarms_add") != NULL && requests < 70) {
            int here = count(json, "{\"id\":");
            CHECK(here >= 1 && here <= 16 && strlen(json) <= DEVUI_CONN_TXQ - 13u);
            CHECK(strcmp(json + strlen(json) - 3u, "}]}") == 0);
            sent += here;
            requests++;
            snprintf(have, sizeof have, "{\"have\":%d}", sent);
            reply(c, 0, have, 0);
        }
        CHECK(sent == 64 && strcmp(json, HEAD("alarms_commit") ",\"list\":\"" LIST "\",\"tag\":\"v-1\"}") == 0);
        CHECK(k == 1 || requests <= 14);
        reply(c, 0, "{\"version\":1,\"phones\":0}", 0);
        CHECK(al.n == 1 && al.r.status == 0 && al.r.sent && strcmp(al.tag, "v-1") == 0);
        free_conn(c);
    }

    /* none: begin and commit */
    c = al_start();
    CHECK(devui_conn_alarms_set(c, &A, 0, "") == DEVUI_OK && strstr(last_db(), "\"n\":0}") != NULL);
    reply(c, 0, "{\"list\":\"" LIST "\"}", 0);
    CHECK(strstr(last_db(), "alarms_commit") != NULL);
    free_conn(c);
}

/* The tag: a board that restarted asks, and sends nothing when the list in force is the one it has. */
static void test_alarms_tag(void)
{
    static const char *const other[] = {
        "{\"version\":4,\"n\":3,\"tag\":\"v-2\"}",  "{\"version\":4,\"n\":2,\"tag\":\"v-1\"}",
        "{\"version\":0,\"n\":3,\"tag\":\"v-1\"}",  "{\"version\":4,\"n\":3,\"tag\":null}",
        "{\"version\":4,\"n\":3}",                    "{\"version\":4,\"n\":3,\"tag\":\"v-1",
        "{\"x\":{\"tag\":\"v-1\"},\"version\":4,\"n\":3}", "[]", "", "{\"version\":4,\"n\":3,\"tag\":\"v-1\\",
    };
    devui_conn_t *c = al_start();
    size_t i;
    CHECK(devui_conn_alarms_set(c, &A, 3, "v-1") == DEVUI_OK && strstr(last_db(), "alarms_get") != NULL);
    reply(c, 0, " { \"version\" : 4 , \"n\" : 3 , \"tag\" : \"v-1\" } ", 0);
    CHECK(al.n == 1 && al.r.status == 0 && !al.r.sent && al.r.version == 4 && al.r.n == 3 && f.n_sent == 0 &&
          al.asked[0] == 0);
    free_conn(c);
    for (i = 0; i < sizeof other / sizeof other[0]; i++) {
        c = al_start();
        CHECK(devui_conn_alarms_set(c, &A, 3, "v-1") == DEVUI_OK);
        (void)last_db();
        reply(c, 0, other[i], 0);
        CHECK(al.n == 0 && strstr(last_db(), "alarms_begin") != NULL);
        free_conn(c);
    }
    /* asked alone */
    c = al_start();
    CHECK(devui_conn_alarms_get(c, &A) == DEVUI_OK && strcmp(last_db(), HEAD("alarms_get") "}") == 0);
    reply(c, 0, "{\"version\":4,\"n\":3,\"tag\":\"v-1\"}", 0);
    CHECK(al.n == 1 && al.r.version == 4 && al.r.n == 3 && strcmp(al.tag, "v-1") == 0 && !al.r.sent);
    CHECK(devui_conn_alarms_get(c, &A) == DEVUI_OK);
    (void)last_db();
    reply(c, 0, "{\"version\":0,\"n\":0,\"tag\":null}", 0);
    CHECK(al.n == 2 && al.r.status == 0 && al.r.version == 0 && al.tag[0] == '\0');
    free_conn(c);
}

/* An alarm's screen with the '/' and without it goes the same; the '/' counts in the 256. */
static void test_alarms_route(void)
{
    char route[257], want[300];
    devui_conn_alarm_t one = {"a", "a", NULL, NULL, 5, 0, 0, 0};
    int k;
    memset(route, 'r', sizeof route);
    route[256] = '\0';
    for (k = 0; k < 4; k++) {
        devui_conn_t *c = al_start();
        one.route = k == 0 ? "/remedios" : k == 1 ? "remedios" : k == 2 ? route + 1 : route;
        al.only = &one;
        CHECK(devui_conn_alarms_set(c, &A, 1, NULL) == DEVUI_OK);
        (void)last_db();
        reply(c, 0, "{\"list\":\"" LIST "\"}", 0);
        if (k == 3) {
            CHECK(al.n == 1 && al.r.status == DEVUI_DB_RESULT_INVALID && al.r.bad == 0);
        } else {
            snprintf(want, sizeof want, "\"at\":5,\"route\":\"/%s\"}]}", k == 2 ? route + 1 : "remedios");
            CHECK(al.n == 0 && strstr(last_db(), want) != NULL);
        }
        free_conn(c);
    }
}

/* What the SDK refuses here: the alarm is named, and the list in force stays. */
static void test_alarms_bad(void)
{
    static const char sixty_one[] = "0123456789012345678901234567890123456789012345678901234567890";
    static const devui_conn_alarm_t bad[] = {
        {NULL, "a", NULL, NULL, 5, 0, 0, 0},          {"", "a", NULL, NULL, 5, 0, 0, 0},
        {"Ab", "a", NULL, NULL, 5, 0, 0, 0},          {"a_b", "a", NULL, NULL, 5, 0, 0, 0},
        {"a234567890123456x", "a", NULL, NULL, 5, 0, 0, 0},
        {"a", NULL, NULL, NULL, 5, 0, 0, 0},          {"a", "", NULL, NULL, 5, 0, 0, 0},
        {"a", "x\ny", NULL, NULL, 5, 0, 0, 0},        {"a", "x\xc3", NULL, NULL, 5, 0, 0, 0},
        {"a", sixty_one, NULL, NULL, 5, 0, 0, 0},     {"a", "a", sixty_one, NULL, 5, 0, 0, 0},
        {"a", "a", "x\x01", NULL, 5, 0, 0, 0},        {"a", "a", NULL, "a tela", 5, 0, 0, 0},
        {"a", "a", NULL, NULL, 0, 7, 0, 0},           {"a", "a", NULL, NULL, 5, 7, 0, 1},
        {"a", "a", NULL, NULL, -5, 0, 0, 0},          {"a", "a", NULL, NULL, 0, 24, 0, 1},
        {"a", "a", NULL, NULL, 0, 7, 60, 1},          {"a", "a", NULL, NULL, 0, 7, 0, 0x80},
    };
    devui_conn_t *c;
    size_t i;
    for (i = 0; i <= sizeof bad / sizeof bad[0] + 1u; i++) {
        c = al_start();
        if (i < sizeof bad / sizeof bad[0]) {
            al.only = &bad[i];
        } else if (i == sizeof bad / sizeof bad[0]) {
            al.give_up_at = 1;
        } else {
            al.calls_sdk = 1; /* the frame it sent is in the buffer: the request is not sent broken */
        }
        CHECK(devui_conn_alarms_set(c, &A, 1, NULL) == DEVUI_OK);
        (void)last_db();
        reply(c, 0, "{\"list\":\"" LIST "\"}", 0);
        CHECK(al.n == 1 && al.r.status == DEVUI_DB_RESULT_INVALID && al.r.bad == 0 && !al.r.sent);
        CHECK(last_db()[0] == '\0');
        free_conn(c);
    }
    c = al_start();
    al.give_up_at = 3;
    CHECK(devui_conn_alarms_set(c, &A, 5, NULL) == DEVUI_OK);
    (void)last_db();
    reply(c, 0, "{\"list\":\"" LIST "\"}", 0);
    CHECK(al.n == 1 && al.r.bad == 2);
    /* the call's own rules */
    CHECK(devui_conn_alarms_set(c, &A, 65, NULL) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_alarms_set(c, &A, 1, "a b") == DEVUI_ERR_INVALID);
    CHECK(devui_conn_alarms_set(c, &A, 1, "a\"b") == DEVUI_ERR_INVALID);
    CHECK(devui_conn_alarms_set(c, &A, 1, "012345678901234567890123456789012") == DEVUI_ERR_INVALID); /* 33 */
    CHECK(devui_conn_alarms_set(c, &A, 64, "01234567890123456789012345678_-A") == DEVUI_OK);
    CHECK(al.n == 1);
    drop(c);
    CHECK(al.n == 2 && al.r.status == DEVUI_DB_RESULT_UNAVAILABLE);
    CHECK(devui_conn_alarms_set(c, &A, 1, NULL) == DEVUI_ERR_STATE && al.n == 2);
    free_conn(c);
}

/* What the cloud says no to, and what it answers off the contract. */
static void test_alarms_refused(void)
{
    static const char *const no_list[] = {"{}", "", "{\"list\":5}", "{\"list\":\"65a1\"}", "{\"list\":\"" LIST "00\"}",
                                          "{\"list\":\"65a1b2c3d4e5f60718293a\\\"\"}"};
    devui_conn_t *c = al_start();
    size_t i;
    CHECK(devui_conn_alarms_set(c, &A, 1, "v") == DEVUI_OK);
    (void)last_db();
    reply(c, DEVUI_DB_RESULT_INVALID, "{\"field\":\"op\"}", 0); /* a cloud before the P96 */
    CHECK(al.n == 1 && al.r.status == DEVUI_DB_RESULT_INVALID && al.r.bad == DEVUI_ALARMS_NONE &&
          strcmp(al.answer, "{\"field\":\"op\"}") == 0);
    CHECK(devui_conn_alarms_set(c, &A, 1, NULL) == DEVUI_OK);
    (void)last_db();
    reply(c, DEVUI_DB_RESULT_FORBIDDEN, NULL, 0);
    CHECK(al.n == 2 && al.r.status == DEVUI_DB_RESULT_FORBIDDEN && f.n_sent == 0);
    for (i = 0; i < sizeof no_list / sizeof no_list[0]; i++) {
        CHECK(devui_conn_alarms_set(c, &A, 1, NULL) == DEVUI_OK);
        (void)last_db();
        reply(c, 0, no_list[i], 0);
        CHECK(al.n == 3 + (int)i && al.r.status == DEVUI_DB_STATUS_ERROR && f.n_sent == 0);
        CHECK(A.tag[0] == '\0'); /* a longer one never runs over what comes after it */
    }
    /* another list took its place: the count says so */
    al.n = 0;
    CHECK(devui_conn_alarms_set(c, &A, 2, NULL) == DEVUI_OK);
    (void)last_db();
    reply(c, 0, "{\"list\":\"" LIST "\"}", 0);
    (void)last_db();
    reply(c, 0, "{\"have\":1}", 0);
    CHECK(al.n == 1 && al.r.status == DEVUI_DB_RESULT_UNAVAILABLE && f.n_sent == 0);
    /* an ERROR of the cloud to it */
    CHECK(devui_conn_alarms_set(c, &A, 2, NULL) == DEVUI_OK);
    (void)last_db();
    feed_error(c, db_id, DEVUI_CODE_BAD_FRAME, 0);
    CHECK(al.n == 2 && al.r.status == DEVUI_DB_STATUS_ERROR && al.r.error_code == DEVUI_CODE_BAD_FRAME);
    free_conn(c);
}

/* A limite waits and the same request goes again; a long one, and one too many, end the list. */
static void test_alarms_wait(void)
{
    devui_conn_t *c = al_start();
    char first[4200];
    int i;
    CHECK(devui_conn_alarms_set(c, &A, 2, NULL) == DEVUI_OK);
    (void)last_db();
    reply(c, 0, "{\"list\":\"" LIST "\"}", 0);
    snprintf(first, sizeof first, "%s", last_db());
    reply(c, DEVUI_DB_RESULT_LIMIT, NULL, 3000);
    CHECK(al.n == 0 && f.n_sent == 0);
    f.log[0] = '\0';
    feed_error(c, 0, DEVUI_CODE_BAD_FRAME, 0); /* the id 0 names no wait */
    CHECK(f.n_sent == 0);
    f.now += 2000;
    devui_conn_tick(c);
    CHECK(f.n_sent == 0);
    f.now += 1000;
    devui_conn_tick(c);
    CHECK(strcmp(last_db(), first) == 0 && al.n == 0 && strstr(f.log, "no DB_REPLY") == NULL);
    /* the send queue has no room for the port: it waits too */
    al.no_room = 1;
    reply(c, 0, "{\"have\":2}", 0);
    CHECK(al.n == 0 && f.n_sent == 0);
    f.now += 300;
    devui_conn_tick(c);
    CHECK(al.n == 0 && f.n_sent == 0);
    al.no_room = 0;
    f.now += 300;
    devui_conn_tick(c);
    CHECK(strstr(last_db(), "alarms_commit") != NULL);
    /* the limit of the hour: the app is told, with the wait */
    reply(c, DEVUI_DB_RESULT_LIMIT, NULL, 1800000);
    CHECK(al.n == 1 && al.r.status == DEVUI_DB_RESULT_LIMIT && al.r.retry_after_ms == 1800000u);
    /* a cloud that never lets it go on */
    CHECK(devui_conn_alarms_set(c, &A, 2, NULL) == DEVUI_OK);
    for (i = 0; i < 100 && al.n == 1; i++) {
        if (last_db()[0] != '\0') {
            reply(c, DEVUI_DB_RESULT_LIMIT, NULL, 0);
        }
        f.now += 5000;
        devui_conn_tick(c);
    }
    CHECK(al.n == 2 && i > 20 && i < 26 && al.r.status == DEVUI_DB_RESULT_LIMIT);
    /* the connection drops in a wait: told once, and nothing is left in the requests' places */
    CHECK(devui_conn_alarms_set(c, &A, 2, NULL) == DEVUI_OK);
    (void)last_db();
    reply(c, DEVUI_DB_RESULT_LIMIT, NULL, 3000);
    drop(c);
    CHECK(al.n == 3 && al.r.status == DEVUI_DB_RESULT_UNAVAILABLE);
    for (i = 0; i < (int)DEVUI_DB_MAX; i++) {
        CHECK(!c->db[i].used);
    }
    /* and in the middle of a request, by the core's stop */
    to_ready(c, true, FULL);
    CHECK(devui_conn_alarms_set(c, &A, 2, NULL) == DEVUI_OK);
    devui_conn_stop(c);
    CHECK(al.n == 4 && al.r.status == DEVUI_DB_RESULT_UNAVAILABLE);
    free_conn(c);
}

/* --- what happened on a phone (§4) ----------------------------------------------------------------------------------- */

static struct {
    int n;
    devui_conn_phone_t e;
    uint8_t user[8];
} ph;

static void on_phone(void *ctx, const devui_conn_phone_t *e)
{
    CHECK(ctx == &ph);
    ph.n++;
    ph.e = *e;
    if (e->user != NULL) {
        memcpy(ph.user, e->user, 8);
    }
}

static devui_conn_t *ph_start(uint32_t options, bool owned)
{
    devui_conn_t *c;
    setup();
    memset(&ph, 0, sizeof ph);
    cfg.options = options;
    ev.phone = on_phone;
    ev.ctx = &ph;
    c = new_conn();
    to_ready(c, owned, NULL);
    return c;
}

static void test_phone_event(void)
{
    static const uint8_t all[] = {0xCF, 1, 0, 2, 0xD0, 6, 0, 'r', '-', '1', '4', '0', '0',
                                  0xD1, 8, 0, 0x00, 0xC0, 0x18, 0xBF, 0xA2, 0x01, 0, 0,
                                  0x61, 8, 0, 1, 2, 3, 4, 5, 6, 7, 8};
    static const uint8_t longest[] = {0xCF, 1, 0, 3, 0xD0, 16, 0, 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h',
                                      'i', 'j', 'k', 'l', 'm', 'n', 'o', 'p'};
    static const uint8_t unknown[] = {0xCF, 1, 0, 99};
    /* off the contract: no event, and a 4400 with no close */
    static const uint8_t bad[][12] = {
        {0xD0, 1, 0, 'a', 0x9A, 0, 0},             /* no kind (0x9A: a TLV of nobody) */
        {0xCF, 2, 0, 1, 0, 0x9A, 0, 0},            /* a kind of 2 B */
        {0xCF, 1, 0, 1, 0xD0, 0, 0},               /* an empty reference */
        {0xCF, 1, 0, 1, 0xD0, 2, 0, 'a', 0},       /* a NUL in it */
        {0xCF, 1, 0, 1, 0xD0, 2, 0, 'a', ' '},     /* a blank */
        {0xCF, 1, 0, 1, 0xD0, 2, 0, 0xC3, 0xA3},   /* not ASCII */
        {0xCF, 1, 0, 1, 0xD1, 4, 0, 1, 2, 3, 4},   /* an instant of 4 B */
        {0xCF, 1, 0, 1, 0x61, 1, 0, 1},            /* a pseudonym of 1 B */
    };
    static const size_t bad_len[] = {7, 8, 7, 9, 9, 9, 11, 8};
    devui_conn_t *c = ph_start(DEVUI_OPT_PHONE, true);
    size_t i;
    CHECK((hello_options & DEVUI_OPT_PHONE) != 0u);
    feed(c, DEVUI_T_PHONE_EVENT, all, sizeof all);
    CHECK(ph.n == 1 && ph.e.kind == 2 && strcmp(ph.e.ref, "r-1400") == 0 && ph.e.at_ms == 0x1A2BF18C000ull);
    CHECK(ph.e.user != NULL && ph.user[0] == 1 && ph.user[7] == 8 && f.n_sent == 0);
    feed(c, DEVUI_T_PHONE_EVENT, longest, sizeof longest);
    CHECK(ph.n == 2 && strcmp(ph.e.ref, "abcdefghijklmnop") == 0 && ph.e.user == NULL && ph.e.at_ms == 0u);
    feed(c, DEVUI_T_PHONE_EVENT, unknown, sizeof unknown); /* the app gets the number, and ignores it */
    CHECK(ph.n == 3 && ph.e.kind == 99 && ph.e.ref[0] == '\0' && f.n_sent == 0);
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        f.n_sent = 0;
        feed(c, DEVUI_T_PHONE_EVENT, bad[i], bad_len[i]);
        CHECK(ph.n == 3 && f.n_sent == 1 && f.sent[0].buf[0] == DEVUI_T_ERROR && f.closes == 0);
    }
    free_conn(c);
    /* an app that did not ask: the bit is not in the HELLO, and a cloud that sends it anyway is not heard */
    c = ph_start(0, true);
    CHECK((hello_options & DEVUI_OPT_PHONE) == 0u && hello_options != 0u);
    feed(c, DEVUI_T_PHONE_EVENT, all, sizeof all);
    CHECK(ph.n == 0 && f.n_sent == 0 && f.closes == 0);
    free_conn(c);
    c = ph_start(DEVUI_OPT_PHONE, false); /* the limbo: nobody's phones */
    feed(c, DEVUI_T_PHONE_EVENT, all, sizeof all);
    CHECK(ph.n == 0 && f.closes == 0);
    free_conn(c);
    /* a port with no callback, and the 1.0 mode */
    setup();
    cfg.options = DEVUI_OPT_PHONE;
    c = new_conn();
    to_ready(c, true, NULL);
    feed(c, DEVUI_T_PHONE_EVENT, all, sizeof all);
    CHECK(f.closes == 0);
    free_conn(c);
    setup();
    cfg.options = DEVUI_OPT_PHONE;
    cfg.proto_1_0 = true;
    c = new_conn();
    to_ready(c, true, NULL);
    CHECK((hello_options & DEVUI_OPT_PHONE) == 0u);
    free_conn(c);
}

#if DEVUI_VAULT
static int v_x25519(void *ctx, const uint8_t scalar[32], const uint8_t *point, uint8_t out[32])
{
    (void)ctx;
    (void)point;
    memcpy(out, scalar, 32);
    return DEVUI_OK;
}

static int v_aead(void *ctx, bool seal, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad, size_t ad_len,
                  const uint8_t *in, size_t len, uint8_t *out)
{
    (void)ctx, (void)seal, (void)key, (void)nonce, (void)ad, (void)ad_len, (void)in, (void)len, (void)out;
    return DEVUI_ERR; /* no session here */
}

/* The vault mode: the kind and the level only; the text and the route never leave the device. */
static void test_notify_vault(void)
{
    devui_conn_t *c;
    size_t n = 0;
    setup();
    hal.crypto.x25519 = v_x25519;
    hal.crypto.aead = v_aead;
    cfg.vault = true;
    c = new_conn();
    to_ready(c, true, FULL);
    CHECK(notify(c, "o port\xc3\xa3o abriu", 0, 1, "/cameras/3") == DEVUI_OK && f.n_sent == 1);
    CHECK(last_tlv(DEVUI_TLV_NOTIFY_TEXT, &n) == NULL && last_tlv(DEVUI_TLV_NOTIFY_ROUTE, &n) == NULL);
    CHECK(last_tlv(DEVUI_TLV_NOTIFY_KIND, &n) != NULL && n == 1u && last_is(DEVUI_TLV_NOTIFY_LEVEL, "\x01"));
    CHECK(notify(c, NULL, 3, 0, NULL) == DEVUI_OK && last_is(DEVUI_TLV_NOTIFY_KIND, "\x03"));
    /* the cloud would read the alarms: nothing goes */
    f.n_sent = 0;
    memset(&A, 0, sizeof A);
    A.alarm = al_alarm;
    A.done = al_done;
    CHECK(devui_conn_alarms_set(c, &A, 1, NULL) == DEVUI_ERR_UNSUPPORTED && f.n_sent == 0);
    CHECK(devui_conn_alarms_get(c, &A) == DEVUI_ERR_UNSUPPORTED && f.n_sent == 0);
    free_conn(c);
}
#endif

int main(void)
{
    test_route_rule();
    test_route_app();
    test_notify_frame();
    test_notify_announced();
    test_notify_wait();
    test_notify_no_room();
    test_alarms_list();
    test_alarms_tag();
    test_alarms_route();
    test_alarms_bad();
    test_alarms_refused();
    test_alarms_wait();
    test_phone_event();
#if DEVUI_VAULT
    test_notify_vault();
#endif
    return TEST_RESULT();
}

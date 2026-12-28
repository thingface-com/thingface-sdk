/* A device with no binary contract sends today what it sent in the SDK 1.31.0, byte for byte (P95: "no byte changes for
 * who does not turn bit 10 on"). The transcript of the scenarios below, every frame sent, every close and every log
 * line, is compared with frames-1.31.0.txt, recorded with the core of 1.31.0:
 *
 *   test_conn_frames <frames-1.31.0.txt>          compares
 *   test_conn_frames <file> --write               records: only with the core of a released version, whose sources this
 *                                                 file compiles with (it uses nothing newer than the 1.31.0) */
#include "devui/devui_conn.h"
#include "devui_test.h"
#include "sha256.h"

#include <stdarg.h>
#include <stdlib.h>

static char *text;
static size_t used, room_;

static void say(const char *fmt, ...)
{
    va_list a;
    if (room_ - used < 20000) {
        room_ += 200000;
        text = (char *)realloc(text, room_);
        if (text == NULL) {
            exit(2);
        }
    }
    va_start(a, fmt);
    used += (size_t)vsnprintf(text + used, room_ - used, fmt, a);
    va_end(a);
}

/* ---- a fake HAL --------------------------------------------------------------------------------------------------- */

static uint64_t now;
static uint32_t rng;
static int again; /* the transport refuses this many frames with DEVUI_ERR_AGAIN */
static struct {
    char key[24];
    uint8_t v[600];
    size_t n;
} store[16];

static int t_connect(void *x, const char *host, const char *id)
{
    (void)x;
    say("connect %s %s\n", host, id);
    return DEVUI_OK;
}
static int t_send(void *x, const uint8_t *f, size_t n)
{
    size_t i;
    (void)x;
    if (again > 0) {
        again--;
        say("  refused\n");
        return DEVUI_ERR_AGAIN;
    }
    say("  > ");
    for (i = 0; i < n; i++) {
        say("%02x", f[i]);
        if (i == 1 || i == 3 || i == 7) {
            say(" ");
        }
    }
    say("\n");
    return DEVUI_OK;
}
static void t_close(void *x, uint16_t code)
{
    (void)x;
    say("  close %u\n", code);
}
static int s_load(void *x, const char *key, void *buf, size_t *n)
{
    size_t i;
    (void)x;
    for (i = 0; i < 16; i++) {
        if (strcmp(store[i].key, key) == 0) {
            if (*n < store[i].n) {
                return DEVUI_ERR;
            }
            memcpy(buf, store[i].v, store[i].n);
            *n = store[i].n;
            return DEVUI_OK;
        }
    }
    return DEVUI_ERR_NOT_FOUND;
}
static int s_store(void *x, const char *key, const void *buf, size_t n)
{
    size_t i;
    (void)x;
    for (i = 0; i < 16; i++) {
        if (store[i].key[0] == 0 || strcmp(store[i].key, key) == 0) {
            snprintf(store[i].key, sizeof store[i].key, "%s", key);
            memcpy(store[i].v, buf, n);
            store[i].n = n;
            return DEVUI_OK;
        }
    }
    return DEVUI_ERR;
}
static int c_random(void *x, uint8_t *out, size_t n)
{
    (void)x;
    while (n-- > 0) {
        rng = rng * 1103515245u + 12345u;
        *out++ = (uint8_t)(rng >> 16);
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
    int i;
    (void)x;
    for (i = 0; i < 65; i++) {
        out[i] = (uint8_t)(i == 0 ? 4 : i);
    }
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
    return now;
}
static void l_write(void *x, devui_log_level_t level, const char *m)
{
    (void)x;
    say("  log%d %s\n", (int)level, m);
}

/* ---- the app -------------------------------------------------------------------------------------------------------- */

static devui_conn_t c;

static void e_data(void *x, uint16_t s, uint32_t id, uint8_t flags, const uint8_t *d, size_t n)
{
    (void)x;
    say("  data s%u id%u f%02x n%u %02x\n", s, (unsigned)id, flags, (unsigned)n, n > 0 ? d[0] : 0);
    if (flags & DEVUI_F_REQUEST) {
        (void)devui_conn_reply(&c, c.conn_seq, s, id, DEVUI_F_TEXT, (const uint8_t *)"yes", 3);
    }
}
static void e_session(void *x, uint16_t s, bool open, uint8_t role, bool again_, const uint8_t *user, uint8_t kind)
{
    (void)x;
    (void)user;
    say("  session %u %d role%u %d kind%u\n", s, open, role, again_, kind);
}
static void e_state(void *x, devui_conn_state_t st)
{
    (void)x;
    say("  state %d\n", (int)st);
}
static void e_error(void *x, uint16_t code, uint16_t s, uint32_t id, uint32_t retry)
{
    (void)x;
    say("  error %u s%u id%u %u\n", code, s, (unsigned)id, (unsigned)retry);
}
static void e_ready(void *x)
{
    (void)x;
    say("  tx_ready\n");
}
static uint32_t h_value(void *x)
{
    (void)x;
    return 54321;
}
static void on_call(void *x, const devui_conn_call_result_t *r)
{
    (void)x;
    say("  call %u %u\n", r->status, (unsigned)r->len);
}
static void on_db(void *x, const devui_conn_db_result_t *r)
{
    (void)x;
    say("  db %u %u\n", r->status, (unsigned)r->len);
}

/* ---- the cloud ------------------------------------------------------------------------------------------------------- */

static uint32_t cloud_id;

static void feed(uint8_t type, uint8_t flags, uint16_t session, uint32_t id, const uint8_t *p, size_t n)
{
    uint8_t *b = (uint8_t *)malloc(n + DEVUI_HDR_SIZE);
    devui_hdr_t h;
    if (b == NULL) {
        exit(2);
    }
    h.type = type;
    h.flags = flags;
    h.session = session;
    h.id = id;
    devui_hdr_encode(&h, b);
    if (n > 0) {
        memcpy(b + DEVUI_HDR_SIZE, p, n);
    }
    say("< %02x %02x s%u id%u n%u\n", type, flags, session, (unsigned)id, (unsigned)n);
    devui_conn_on_message(&c, b, n + DEVUI_HDR_SIZE);
    free(b);
}

typedef struct {
    uint8_t b[400];
    size_t n;
} tlvs_t;

static void put(tlvs_t *t, uint8_t type, uint64_t v, uint16_t len)
{
    uint8_t x[8];
    devui_put_u64(x, v);
    CHECK(devui_tlv_put(t->b, sizeof t->b, &t->n, type, x, len));
}

static void tick(uint32_t ms)
{
    now += ms;
    say("tick +%u\n", (unsigned)ms);
    devui_conn_tick(&c);
}

static void connect_(uint32_t window, uint8_t owned)
{
    static const uint8_t nonce[32] = {9, 8, 7, 6, 5};
    tlvs_t t = {{0}, 0};
    int i;
    for (i = 0; i < 100 && c.state != DEVUI_CONN_CONNECTING; i++) {
        now += 5000;
        devui_conn_tick(&c);
    }
    devui_conn_on_open(&c);
    CHECK(devui_tlv_put(t.b, sizeof t.b, &t.n, DEVUI_TLV_NONCE, nonce, 32));
    put(&t, DEVUI_TLV_CONN_ID, 0x1122334455667788u, 8);
    put(&t, DEVUI_TLV_SERVER_TIME_MS, 1791900000000u + now, 8);
    cloud_id = 1;
    feed(DEVUI_T_CHALLENGE, 0, 0, cloud_id++, t.b, t.n);
    t.n = 0;
    put(&t, DEVUI_TLV_OWNED, owned, 1);
    if (owned) {
        put(&t, DEVUI_TLV_OWNER_GEN, 7, 4);
        put(&t, 0x84, 0x0FF6000Au, 4); /* PUBLISH_QUOTA: an unknown TLV to who has no contract */
    }
    put(&t, DEVUI_TLV_UPLINK_WINDOW, window, 4);
    put(&t, DEVUI_TLV_MAX_TX_FRAME, 1024, 2);
    put(&t, DEVUI_TLV_AUDIT_QUOTA, 0x000A000Au, 4);
    feed(DEVUI_T_HELLO_ACK, 0, 0, cloud_id++, t.b, t.n);
}

static void session(uint16_t s, uint8_t kind)
{
    tlvs_t t = {{0}, 0};
    put(&t, DEVUI_TLV_ROLE, 1, 1);
    if (kind != 0) {
        put(&t, DEVUI_TLV_SESSION_KIND, kind, 1);
    }
    feed(DEVUI_T_SESSION_OPEN, 0, s, cloud_id++, t.b, t.n);
}

static void credit(uint32_t n)
{
    tlvs_t t = {{0}, 0};
    put(&t, DEVUI_TLV_CREDIT_BYTES, n, 4);
    feed(DEVUI_T_CREDIT, 0, 0, 0, t.b, t.n);
}

static void scenario(uint32_t options)
{
    static const uint8_t bundle[3000] = {'D', 'V', 'U', '1'};
    static uint8_t big[2500];
    static const uint8_t want = 0xDF;
    static const devui_db_req_t q = {DEVUI_DB_DEVICE, "find", "log", NULL, NULL, NULL, "{\"limit\":1}"};
    devui_hal_t hal;
    devui_conn_config_t cfg;
    devui_conn_events_t ev;
    uint8_t ack[26];
    tlvs_t t = {{0}, 0};
    size_t i;
    say("== options %u ==\n", (unsigned)options);
    memset(store, 0, sizeof store);
    memset(&hal, 0, sizeof hal);
    memset(&cfg, 0, sizeof cfg);
    memset(&ev, 0, sizeof ev);
    now = 1000;
    rng = 42;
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
    cfg.sdk_version = "1.31.0";
    cfg.fw_version = "2.0.1";
    cfg.platform_version = "v5.5.1";
    cfg.project_key = "pk_test";
    cfg.chip = "esp32c3";
    cfg.chip_rev = 4;
    cfg.max_rx_frame = 1024;
    cfg.max_rx_msg = 4096;
    cfg.session_window = 4096;
    cfg.max_tx_msg = 4096;
    cfg.max_sessions = 4;
    cfg.options = options;
    cfg.boot_id = 0xA1B2C3D4u;
    cfg.heap_min = h_value;
    cfg.stack_slack = h_value;
    if (options != 0) {
        cfg.bundle = bundle;
        cfg.bundle_size = sizeof bundle;
    }
    ev.data = e_data;
    ev.session = e_session;
    ev.state = e_state;
    ev.error = e_error;
    ev.tx_ready = e_ready;
    for (i = 0; i < sizeof big; i++) {
        big[i] = (uint8_t)i;
    }
    CHECK(devui_conn_init(&c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(&c, DEVUI_START_DELIBERATE);

    connect_(16384, 0); /* the limbo, with a pairing code */
    (void)devui_conn_pair_begin(&c);
    tick(100);
    devui_conn_on_closed(&c, 1006);

    connect_(4000, 1);
    session(1, 0);
    session(2, DEVUI_SESSION_KIND_API);
    session(3, DEVUI_SESSION_KIND_DEVICE);
    say("send %d\n", devui_conn_send(&c, 0, DEVUI_F_TEXT | DEVUI_F_STATE, (const uint8_t *)"{\"a\":1}", 7));
    say("send %d\n", devui_conn_send(&c, 1, 0, big, sizeof big)); /* three pieces */
    say("send %d\n", devui_conn_send(&c, 1, 0, big, 1200));       /* two */
    say("send %d\n", devui_conn_send(&c, 1, 0, big, 1000));       /* it waits for credit */
    say("send %d\n", devui_conn_send(&c, 1, 0, big, sizeof big));
    say("send %d\n", devui_conn_send(&c, 1, 0, big, 1000)); /* the queue is full */
    say("call %d\n", devui_conn_call(&c, "pump", 4, (const uint8_t *)"on", 2, 1000, on_call, NULL));
    tick(100);
    credit(3000);
    credit(700);
    tick(100);
    credit(3000);
    tick(100);
    say("db %d\n", devui_conn_db(&c, &q, on_db, NULL));
    say("call %d\n", devui_conn_call(&c, "pump", 4, (const uint8_t *)"on", 2, 1000, on_call, NULL));
    say("audit %d\n", devui_conn_audit(&c, "started", 7, 0));
    feed(DEVUI_T_DATA, DEVUI_F_REQUEST, 1, cloud_id++, (const uint8_t *)"?", 1);
    feed(DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, cloud_id++, (const uint8_t *)"x", 1);
    feed(DEVUI_T_DATA, 0, 1, cloud_id++, &want, 1); /* 0xDF: the app's, with no contract */
    /* the frames of the contract are unknown types: ignored, well formed or not, and no id is spent on them */
    memset(ack, 0, sizeof ack);
    CHECK(devui_tlv_put(t.b, sizeof t.b, &t.n, 0x8C, ack, 13));
    feed(0x2E, 0, 0, cloud_id, t.b, t.n);
    feed(0x2E, 0, 0, 1, ack, 5);
    feed(0x2F, 0, 0, cloud_id, ack, 0);
    feed(0x2F, 0, 9, cloud_id, ack, 26);
    feed(0x2D, 0, 0, cloud_id, ack, 1);
    feed(DEVUI_T_DATA, DEVUI_F_TEXT, 2, cloud_id++, (const uint8_t *)"y", 1);
    tick(100);
    again = 2; /* a transport with no room */
    say("send %d\n", devui_conn_send(&c, 0, 0, big, 300));
    say("send %d\n", devui_conn_send(&c, 0, DEVUI_F_STATE, big, 20));
    tick(100);
    tick(100);
    t.n = 0;
    put(&t, DEVUI_TLV_ERROR_CODE, DEVUI_CODE_QUOTA, 2);
    put(&t, DEVUI_TLV_RETRY_AFTER_MS, 1500, 4);
    feed(DEVUI_T_ERROR, 0, 0, c.tx_id, t.b, t.n);
    feed(DEVUI_T_SESSION_CLOSE, 0, 1, cloud_id++, NULL, 0);
    say("close %d\n", devui_conn_session_close(&c, 2, 4405));
    t.n = 0;
    put(&t, DEVUI_TLV_OWNER_GEN, 8, 4);
    feed(DEVUI_T_OWNER_CHANGED, 0, 0, cloud_id++, t.b, t.n);
    for (i = 0; i < 4; i++) {
        tick(5000); /* the call and the request run out */
    }
    t.n = 0;
    put(&t, DEVUI_TLV_RECONNECT_WITHIN_MS, 3000, 4);
    feed(DEVUI_T_GOAWAY, 0, 0, cloud_id++, t.b, t.n);
    tick(3000);
    devui_conn_on_closed(&c, 1001);
    connect_(16384, 1);
    say("send %d\n", devui_conn_send(&c, 0, 0, big, 50));
    say("unpair %d\n", devui_conn_unpair(&c));
    devui_conn_on_closed(&c, 1000);
    devui_conn_deinit(&c);
}

int main(int argc, char **argv)
{
    FILE *f;
    char *want;
    long n;
    size_t line = 1, at = 0, i;
    if (argc < 2) {
        return 2;
    }
    scenario(0);
    scenario(DEVUI_OPT_DIRECT | 1u);
    if (argc > 2 && strcmp(argv[2], "--write") == 0) {
        f = fopen(argv[1], "wb");
        if (f == NULL || fwrite(text, 1, used, f) != used || fclose(f) != 0) {
            return 2;
        }
        return devui_test_failures == 0 ? 0 : 1;
    }
    f = fopen(argv[1], "rb");
    if (f == NULL) {
        perror(argv[1]);
        return 2;
    }
    (void)fseek(f, 0, SEEK_END);
    n = ftell(f);
    rewind(f);
    want = (char *)malloc((size_t)n + 1u);
    if (want == NULL || fread(want, 1, (size_t)n, f) != (size_t)n) {
        return 2;
    }
    want[n] = '\0';
    fclose(f);
    CHECK(strstr(text, "unknown frame type 0x2e ignored") != NULL && strstr(text, "data s1") != NULL); /* it did run */
    for (i = 0, at = 0; i < (size_t)n; i++) { /* a checkout of Windows may have CRLF */
        if (want[i] != '\r') {
            want[at++] = want[i];
        }
    }
    want[at] = '\0';
    n = (long)at;
    at = 0;
    for (i = 0; i < used && i < (size_t)n && want[i] == text[i]; i++) {
        if (text[i] == '\n') {
            line++;
            at = i + 1;
        }
    }
    if (i != used || i != (size_t)n) {
        fprintf(stderr, "%s:%u: the frames are not the ones of 1.31.0\n  was  %.*s\n  is   %.*s\n", argv[1], (unsigned)line,
                (int)strcspn(want + at, "\n"), want + at, (int)strcspn(text + at, "\n"), text + at);
        devui_test_failures++;
    }
    free(want);
    free(text);
    return TEST_RESULT();
}

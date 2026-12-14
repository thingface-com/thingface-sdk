/* The simple database on the device (P82, spec §13k; T17.3 of the database's list): devui_db_compose, devui_conn_db
 * and the queue of inserts with no cloud (decision 5), against a fake HAL and a fake cloud that answers DB_REPLY and
 * keeps the inserts it took, once per op_id (§13k.3, "Reenvio"). The controls of the list: with the queue off, an
 * insert with no cloud is an error at once; with the op_id off (devui_db_queue_t.test_no_op_id), the record the cloud
 * took before the drop is written twice. */

#include "devui/devui_conn.h"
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

#ifndef DEVUI_DB_QUEUE_HEAD
#define DEVUI_DB_QUEUE_HEAD 1u /* before the review of 10/11: the version byte only */
#endif
#ifndef DEVUI_DB_PERSIST_MAX
#define DEVUI_DB_PERSIST_MAX 2048u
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

static int c_random_zero(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    memset(out, 0, n); /* the common RNG, with no guard: the same bytes after every boot */
    return DEVUI_OK;
}

static int rng_fail;
static int c_random_guarded(void *ctx, uint8_t *out, size_t n)
{
    if (rng_fail) {
        return DEVUI_ERR_NO_ENTROPY;
    }
    return c_random(ctx, out, n);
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
    feed(c, DEVUI_T_HELLO_ACK, p, u);
}

static void drop(devui_conn_t *c)
{
    devui_conn_on_closed(c, 1006);
}

/* The DB frames sent from index from on: their ids and their JSON (NUL-terminated). */
typedef struct {
    uint32_t id;
    uint8_t flags;
    uint16_t session;
    char json[4200];
} db_frame_t;

static int db_frames(int from, db_frame_t *out, int max)
{
    int i, n = 0;
    for (i = from; i < f.n_sent && n < max; i++) {
        devui_hdr_t h;
        devui_tlv_iter_t it;
        devui_tlv_t t;
        if (!devui_hdr_decode(f.sent[i].buf, f.sent[i].len, &h) || h.type != DEVUI_T_DB) {
            continue;
        }
        out[n].id = h.id;
        out[n].flags = h.flags;
        out[n].session = h.session;
        out[n].json[0] = '\0';
        devui_tlv_iter_init(&it, f.sent[i].buf + DEVUI_HDR_SIZE, f.sent[i].len - DEVUI_HDR_SIZE);
        while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
            if (t.type == DEVUI_TLV_DB_QUERY && t.len < sizeof out[n].json) {
                memcpy(out[n].json, t.value, t.len);
                out[n].json[t.len] = '\0';
            }
        }
        n++;
    }
    return n;
}

static void feed_db_reply(devui_conn_t *c, uint32_t db_id, uint8_t result, const char *answer, uint32_t retry)
{
    uint8_t p[512], b4[4], r4[4];
    size_t u = 0;
    devui_put_u32(b4, db_id);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_DB_ID, b4, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_DB_RESULT, &result, 1);
    if (answer != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_DB_ANSWER, answer, (uint16_t)strlen(answer));
    }
    if (retry != 0) {
        devui_put_u32(r4, retry);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_RETRY_AFTER_MS, r4, 4);
    }
    feed(c, DEVUI_T_DB_REPLY, p, u);
}

/* --- the fake cloud: it keeps each insert it takes, once per op_id (§13k.3, "Reenvio") ------------------------- */

static struct {
    int records;
    char op_ids[16][DEVUI_DB_OP_ID_LEN + 1];
    int n_op_ids;
} cloud;

/* Takes one DB's JSON as the cloud would: an insert with an op_id it already has is not written again. */
static void cloud_take(const char *json)
{
    const char *k = strstr(json, "\"op_id\":\"");
    int i;
    if (strstr(json, "\"op\":\"insert\"") == NULL) {
        return;
    }
    if (k != NULL) {
        k += 9;
        for (i = 0; i < cloud.n_op_ids; i++) {
            if (strncmp(cloud.op_ids[i], k, DEVUI_DB_OP_ID_LEN) == 0) {
                return; /* a resend: the record of before */
            }
        }
        if (cloud.n_op_ids < 16) {
            memcpy(cloud.op_ids[cloud.n_op_ids], k, DEVUI_DB_OP_ID_LEN);
            cloud.op_ids[cloud.n_op_ids][DEVUI_DB_OP_ID_LEN] = '\0';
            cloud.n_op_ids++;
        }
    }
    cloud.records++;
}

/* --- what the callbacks saw ------------------------------------------------------------------------------------- */

static struct {
    int n;
    uint8_t status;
    uint8_t result;
    char answer[256];
    size_t len;
    bool answer_null;
    uint32_t retry;
    uint16_t error_code;
    bool queued;
    char op_id[DEVUI_DB_OP_ID_LEN + 1];
    void *ctx;
    int order[16]; /* the ctx of each callback, as an int, in order */
    devui_conn_t *again_c; /* the callback asks again on this connection, once */
    devui_conn_t *requeue_c; /* the callback turns the queue on again on this connection, once */
    int requeue_rc;
    int again_rc;
} got;

static void db_cb(void *ctx, const devui_conn_db_result_t *r)
{
    if (got.n < 16) {
        got.order[got.n] = ctx == NULL ? 0 : *(int *)ctx;
    }
    got.n++;
    got.status = r->status;
    got.result = r->result;
    got.answer_null = r->answer == NULL;
    got.len = r->len < sizeof got.answer - 1 ? r->len : sizeof got.answer - 1;
    if (r->answer != NULL) {
        memcpy(got.answer, r->answer, got.len);
    }
    got.answer[got.len] = '\0';
    got.retry = r->retry_after_ms;
    got.error_code = r->error_code;
    got.queued = r->queued;
    memcpy(got.op_id, r->op_id, sizeof got.op_id);
    got.ctx = ctx;
    if (got.requeue_c != NULL) {
        static uint8_t other[256];
        devui_db_queue_t q2;
        devui_conn_t *c = got.requeue_c;
        got.requeue_c = NULL;
        memset(&q2, 0, sizeof q2);
        q2.buf = other;
        q2.size = sizeof other;
        q2.max_records = 4;
        got.requeue_rc = devui_conn_db_queue(c, &q2);
    }
    if (got.again_c != NULL) {
        devui_db_req_t q = {DEVUI_DB_DEVICE, "find", "creditos", NULL, NULL, NULL, NULL};
        devui_conn_t *c = got.again_c;
        got.again_c = NULL;
        got.again_rc = devui_conn_db(c, &q, db_cb, NULL);
    }
}

static int ctx_tags[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

static int insert(devui_conn_t *c, const char *record, int tag)
{
    devui_db_req_t q = {DEVUI_DB_DEVICE, "insert", "creditos", NULL, "record", NULL, NULL};
    q.value = record;
    return devui_conn_db(c, &q, db_cb, &ctx_tags[tag - 1]);
}

static int find(devui_conn_t *c, int tag)
{
    devui_db_req_t q = {DEVUI_DB_DEVICE, "find", "creditos", NULL, NULL, NULL, "{\"limit\":10}"};
    return devui_conn_db(c, &q, db_cb, &ctx_tags[tag - 1]);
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

/* --- tests ------------------------------------------------------------------------------------------------------- */

/* The JSON from its parts (§13k.4): the scope always in it, the id, the record or the set, the members of more; the
 * names and the id checked here, the rest left to the cloud. */
static void test_compose(void)
{
    char out[512];
    int n;
    devui_db_req_t q = {DEVUI_DB_DEVICE, "insert", "creditos", NULL, "record", " {\"valor\":550} ", NULL};
    n = devui_db_compose(out, sizeof out, &q);
    CHECK(n > 0);
    out[n > 0 ? n : 0] = '\0';
    CHECK_STREQ(out, "{\"op\":\"insert\",\"table\":\"creditos\",\"scope\":\"device\",\"record\":{\"valor\":550}}");
    CHECK(devui_db_compose(NULL, 0, &q) == n); /* the measure is the length */
    CHECK(devui_db_compose(out, (size_t)n - 1u, &q) == DEVUI_ERR_TOO_LARGE);

    q.scope = DEVUI_DB_ACCOUNT;
    q.op = "update";
    q.id = "0123456789abcdef01234567";
    q.key = "set";
    q.value = "{\"valor\":null}";
    n = devui_db_compose(out, sizeof out, &q);
    out[n > 0 ? n : 0] = '\0';
    CHECK_STREQ(out, "{\"op\":\"update\",\"table\":\"creditos\",\"scope\":\"account\",\"id\":\"0123456789abcdef01234567\","
                     "\"set\":{\"valor\":null}}");

    {
        devui_db_req_t a = {DEVUI_DB_DEVICE, "aggregate", "creditos", NULL, NULL, NULL,
                            "{ \"filter\":{\"ts\":{\"gte\":\"2026-11-01\"}},\"calc\":{\"total\":{\"sum\":\"valor\"}} }"};
        n = devui_db_compose(out, sizeof out, &a);
        out[n > 0 ? n : 0] = '\0';
        CHECK_STREQ(out, "{\"op\":\"aggregate\",\"table\":\"creditos\",\"scope\":\"device\",\"filter\":{\"ts\":{\"gte\":"
                         "\"2026-11-01\"}},\"calc\":{\"total\":{\"sum\":\"valor\"}}}");
        a.more = "{ }"; /* no member: nothing added */
        n = devui_db_compose(out, sizeof out, &a);
        out[n > 0 ? n : 0] = '\0';
        CHECK_STREQ(out, "{\"op\":\"aggregate\",\"table\":\"creditos\",\"scope\":\"device\"}");
    }
    {
        devui_db_req_t d = {DEVUI_DB_DEVICE, "delete", "creditos", "0123456789ABCDEF01234567", NULL, NULL, NULL};
        n = devui_db_compose(out, sizeof out, &d);
        out[n > 0 ? n : 0] = '\0';
        CHECK_STREQ(out, "{\"op\":\"delete\",\"table\":\"creditos\",\"scope\":\"device\",\"id\":\"0123456789ABCDEF01234567\"}");
    }
    /* what the SDK refuses: the scope, the op, the table, the id, the key, a value or a more that is no object */
    {
        devui_db_req_t b = {DEVUI_DB_DEVICE, "insert", "creditos", NULL, "record", "{}", NULL};
        CHECK(devui_db_compose(out, sizeof out, &b) > 0);
        b.scope = 2;
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        b.scope = DEVUI_DB_DEVICE;
        b.op = "Insert";
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        b.op = "insert\",\"x";
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        b.op = "insert";
        b.table = "1creditos";
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        b.table = "creditos_do_mes_de_novembro_2026x"; /* 33 */
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        b.table = "creditos_do_mes_de_novembro_2026"; /* 32 */
        CHECK(devui_db_compose(out, sizeof out, &b) > 0);
        b.table = "creditos";
        b.id = "0123456789abcdef0123456"; /* 23 */
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        b.id = "0123456789abcdef0123456g";
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        b.id = NULL;
        b.key = "filter";
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        b.key = "record";
        b.value = "[1]";
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        b.value = NULL; /* a key without its value */
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        b.key = NULL;
        b.more = "\"limit\":1";
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_INVALID);
        CHECK(devui_db_compose(out, sizeof out, NULL) == DEVUI_ERR_INVALID);
    }
    /* exactly DEVUI_DB_QUERY_MAX passes; one byte more is too large, measured or not */
    {
        static char big[DEVUI_DB_QUERY_MAX + 16];
        devui_db_req_t b = {DEVUI_DB_DEVICE, "insert", "creditos", NULL, "record", big, NULL};
        int base;
        size_t k;
        memcpy(big, "{\"\":1}", 7); /* {"":1} */
        base = devui_db_compose(NULL, 0, &b);
        CHECK(base > 0);
        k = DEVUI_DB_QUERY_MAX - (size_t)base;
        big[0] = '{';
        big[1] = '"';
        memset(big + 2, 'x', k);
        memcpy(big + 2 + k, "\":1}", 5);
        CHECK(devui_db_compose(NULL, 0, &b) == (int)DEVUI_DB_QUERY_MAX);
        big[2 + k] = 'x';
        memcpy(big + 3 + k, "\":1}", 5);
        CHECK(devui_db_compose(NULL, 0, &b) == DEVUI_ERR_TOO_LARGE);
        CHECK(devui_db_compose(out, sizeof out, &b) == DEVUI_ERR_TOO_LARGE);
    }
}

/* A request: the DB as §13k.1 has it (session 0, an origin id, flags 0, DB_QUERY with the JSON, no op_id outside the
 * queue) and its DB_REPLY to the callback, once, with the answer; a second one is logged and dropped. */
static void test_request_and_reply(void)
{
    devui_conn_t *c;
    db_frame_t d[2];
    int sent;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    to_ready(c);
    CHECK(find(c, 1) == DEVUI_OK);
    CHECK(db_frames(0, d, 2) == 1);
    CHECK(d[0].session == 0 && d[0].flags == 0 && d[0].id != 0);
    CHECK_STREQ(d[0].json, "{\"op\":\"find\",\"table\":\"creditos\",\"scope\":\"device\",\"limit\":10}");
    CHECK(c->uplink_in_flight == 0); /* no uplink credit taken */
    CHECK(got.n == 0);
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_OK, "{\"records\":[],\"cursor\":null}", 0);
    CHECK(got.n == 1 && got.status == DEVUI_DB_RESULT_OK && got.result == 0 && !got.queued && got.op_id[0] == '\0');
    CHECK_STREQ(got.answer, "{\"records\":[],\"cursor\":null}");
    CHECK(got.ctx == &ctx_tags[0]);
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_OK, "{}", 0);
    CHECK(got.n == 1 && strstr(f.log, "DB_REPLY of a request not waited for") != NULL);

    /* a refusal with its wait; a result this version does not know; an ERROR of the cloud to the DB */
    sent = f.n_sent;
    CHECK(find(c, 2) == DEVUI_OK);
    CHECK(db_frames(sent, d, 2) == 1);
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_LIMIT, "{\"error\":\"limite\"}", 1500);
    CHECK(got.n == 2 && got.status == DEVUI_DB_RESULT_LIMIT && got.retry == 1500u);
    sent = f.n_sent;
    CHECK(find(c, 3) == DEVUI_OK);
    CHECK(db_frames(sent, d, 2) == 1);
    feed_db_reply(c, d[0].id, 200, NULL, 0);
    CHECK(got.n == 3 && got.status == DEVUI_DB_STATUS_ERROR && got.result == 200 && got.answer_null);
    sent = f.n_sent;
    CHECK(find(c, 4) == DEVUI_OK);
    CHECK(db_frames(sent, d, 2) == 1);
    {
        uint8_t p[16], b2[2];
        size_t u = 0;
        devui_hdr_t h;
        uint8_t b[DEVUI_HDR_SIZE + 16];
        devui_put_u16(b2, 4400);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ERROR_CODE, b2, 2);
        h.type = DEVUI_T_ERROR;
        h.flags = 0;
        h.session = 0;
        h.id = d[0].id; /* an ERROR names the frame it refuses */
        devui_hdr_encode(&h, b);
        memcpy(b + DEVUI_HDR_SIZE, p, u);
        devui_conn_on_message(c, b, DEVUI_HDR_SIZE + u);
    }
    CHECK(got.n == 4 && got.status == DEVUI_DB_STATUS_ERROR && got.error_code == 4400);
    free_conn(c);
}

/* No DB_REPLY in DEVUI_DB_WAIT_MS (10 s): indisponivel, from the SDK (result 0); the late answer is dropped. */
static void test_wait(void)
{
    devui_conn_t *c;
    db_frame_t d[1];
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    to_ready(c);
    CHECK(find(c, 1) == DEVUI_OK);
    CHECK(db_frames(0, d, 1) == 1);
    f.now += DEVUI_DB_WAIT_MS - 1u;
    devui_conn_tick(c);
    CHECK(got.n == 0);
    f.now += 1u;
    devui_conn_tick(c);
    CHECK(got.n == 1 && got.status == DEVUI_DB_RESULT_UNAVAILABLE && got.result == 0);
    CHECK(strstr(f.log, "no DB_REPLY in time") != NULL);
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_OK, "{}", 0);
    CHECK(got.n == 1);
    free_conn(c);
}

/* At most DEVUI_DB_MAX (4) waiting: the fifth is the limite at once, with nothing on the wire; an answer frees one. */
static void test_four_at_most(void)
{
    devui_conn_t *c;
    db_frame_t d[8];
    int sent;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    to_ready(c);
    CHECK(find(c, 1) == DEVUI_OK && find(c, 2) == DEVUI_OK && find(c, 3) == DEVUI_OK && find(c, 4) == DEVUI_OK);
    sent = f.n_sent;
    CHECK(find(c, 5) == DEVUI_ERR_DB_SLOTS);
    CHECK(insert(c, "{\"valor\":1}", 5) == DEVUI_ERR_DB_SLOTS); /* an insert too, with the queue off */
    CHECK(f.n_sent == sent && got.n == 0);
    CHECK(db_frames(0, d, 8) == 4);
    feed_db_reply(c, d[2].id, DEVUI_DB_RESULT_OK, "{}", 0);
    CHECK(got.n == 1 && got.ctx == &ctx_tags[2]);
    CHECK(find(c, 5) == DEVUI_OK);
    CHECK(f.n_sent == sent + 1);
    free_conn(c);
}

/* The drop: every request waiting gets indisponivel (sent or not), once; a callback that asks again is refused (the
 * transport closed); nothing goes again on the next connection with the queue off. */
static void test_drop(void)
{
    devui_conn_t *c;
    db_frame_t d[4];
    int sent;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    to_ready(c);
    CHECK(find(c, 1) == DEVUI_OK && insert(c, "{\"valor\":2}", 2) == DEVUI_OK);
    CHECK(db_frames(0, d, 4) == 2);
    got.again_c = c;
    drop(c);
    CHECK(got.n == 2 && got.status == DEVUI_DB_RESULT_UNAVAILABLE && got.result == 0);
    CHECK(got.order[0] == 1 && got.order[1] == 2);
    CHECK(got.again_rc == DEVUI_ERR_STATE);
    sent = f.n_sent;
    to_ready(c);
    devui_conn_tick(c);
    CHECK(db_frames(sent, d, 4) == 0 && got.n == 2);
    feed_db_reply(c, 3, DEVUI_DB_RESULT_OK, "{}", 0); /* a DB_ID of no request on this connection */
    CHECK(got.n == 2);
    free_conn(c);
}

/* The control of the list (decision 5): with the queue off, a request with no cloud is an error at once, never sent
 * later: before the first connection, in the handshake, and between connections (the local mode is no cloud either). */
static void test_no_cloud_queue_off(void)
{
    devui_conn_t *c;
    db_frame_t d[4];
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_ERR_STATE); /* stopped */
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_ERR_STATE); /* waiting to connect */
    f.now += 700000;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_ERR_STATE); /* in the handshake */
    CHECK(find(c, 1) == DEVUI_ERR_STATE);
    drop(c);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_ERR_STATE); /* between connections */
    to_ready(c);
    devui_conn_tick(c);
    CHECK(db_frames(0, d, 4) == 0 && got.n == 0); /* nothing of them goes */
    free_conn(c);
}

static uint8_t qbuf[2048];

static void queue_on(devui_conn_t *c, uint16_t max, bool persist, bool no_op_id)
{
    devui_db_queue_t q;
    memset(&q, 0, sizeof q);
    q.buf = qbuf;
    q.size = sizeof qbuf;
    q.max_records = max;
    q.persist = persist;
    q.test_no_op_id = no_op_id;
    CHECK(devui_conn_db_queue(c, &q) == DEVUI_OK);
}

/* The queue (decision 5) and the controls of the list: an insert with no cloud waits with an op_id; the cloud takes
 * it, the connection drops before its DB_REPLY, and the next connection sends it again with the same op_id: the
 * cloud keeps it once, and the callback comes once. With the op_id off, the same steps write it twice. */
static int resend_after_drop(bool no_op_id)
{
    devui_conn_t *c;
    db_frame_t d[4];
    char first[4200];
    int sent;
    setup();
    memset(&got, 0, sizeof got);
    memset(&cloud, 0, sizeof cloud);
    c = new_conn();
    queue_on(c, 8, false, no_op_id);
    CHECK(insert(c, "{\"valor\":550}", 1) == DEVUI_OK); /* no cloud: it waits */
    CHECK(c->dbq_n == 1 && f.n_sent == 0 && got.n == 0);
    to_ready(c);
    devui_conn_tick(c);
    CHECK(db_frames(0, d, 4) == 1);
    memcpy(first, d[0].json, sizeof first);
    CHECK((strstr(first, "\"op_id\":\"") != NULL) == !no_op_id);
    cloud_take(first); /* the cloud wrote it... */
    drop(c);           /* ...and the connection fell before its DB_REPLY */
    CHECK(got.n == 0 && c->dbq_n == 1);
    sent = f.n_sent;
    to_ready(c);
    devui_conn_tick(c);
    CHECK(db_frames(sent, d, 4) == 1);
    CHECK_STREQ(d[0].json, first); /* the same JSON, the same op_id */
    cloud_take(d[0].json);
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_OK, "{\"id\":\"0123456789abcdef01234567\"}", 0);
    CHECK(got.n == 1 && got.status == DEVUI_DB_RESULT_OK && got.queued && got.ctx == &ctx_tags[0]);
    CHECK(c->dbq_n == 0);
    if (!no_op_id) {
        CHECK(strlen(got.op_id) == DEVUI_DB_OP_ID_LEN && strstr(first, got.op_id) != NULL);
    }
    free_conn(c);
    return cloud.records;
}

static void test_queue_resend_same_op_id(void)
{
    CHECK(resend_after_drop(false) == 1); /* once */
    CHECK(resend_after_drop(true) == 2);  /* the control: with no op_id, twice */
}

/* The format of a queued insert: the JSON of the request, the op_id (16 lowercase hex digits) before its last '}'. */
static void test_queue_json(void)
{
    devui_conn_t *c;
    db_frame_t d[2];
    const char *k;
    size_t i;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    to_ready(c);
    queue_on(c, 8, false, false);
    CHECK(insert(c, "{\"valor\":550}", 1) == DEVUI_OK); /* online: it goes at once, through the queue */
    CHECK(db_frames(0, d, 2) == 1);
    {
        static const char pre[] =
            "{\"op\":\"insert\",\"table\":\"creditos\",\"scope\":\"device\",\"record\":{\"valor\":550},\"op_id\":\"";
        CHECK(strncmp(d[0].json, pre, sizeof pre - 1u) == 0);
        k = d[0].json + sizeof pre - 1u;
    }
    for (i = 0; i < DEVUI_DB_OP_ID_LEN; i++) {
        CHECK((k[i] >= '0' && k[i] <= '9') || (k[i] >= 'a' && k[i] <= 'f'));
    }
    CHECK_STREQ(k + DEVUI_DB_OP_ID_LEN, "\"}");
    /* only the insert is queued: a find with no cloud is still an error at once */
    drop(c);
    CHECK(find(c, 2) == DEVUI_ERR_STATE);
    free_conn(c);
}

/* limite with RETRY_AFTER_MS: the queue waits that long and sends it again, the same op_id, with no callback until an
 * answer that ends it; indisponivel with no wait said, and no DB_REPLY at all, wait DEVUI_DB_RETRY_MS. */
static void test_queue_limit_waits(void)
{
    devui_conn_t *c;
    db_frame_t d[4];
    char first[4200];
    int sent;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    to_ready(c);
    queue_on(c, 8, false, false);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_OK);
    CHECK(db_frames(0, d, 4) == 1);
    memcpy(first, d[0].json, sizeof first);
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_LIMIT, "{\"error\":\"limite\"}", 1500);
    CHECK(got.n == 0 && c->dbq_n == 1);
    sent = f.n_sent;
    f.now += 1499;
    devui_conn_tick(c);
    CHECK(f.n_sent == sent);
    f.now += 1;
    devui_conn_tick(c);
    CHECK(db_frames(sent, d, 4) == 1);
    CHECK_STREQ(d[0].json, first);
    /* indisponivel, no wait said: DEVUI_DB_RETRY_MS */
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_UNAVAILABLE, NULL, 0);
    sent = f.n_sent;
    f.now += DEVUI_DB_RETRY_MS - 1u;
    devui_conn_tick(c);
    CHECK(f.n_sent == sent && got.n == 0);
    f.now += 1;
    devui_conn_tick(c);
    CHECK(db_frames(sent, d, 4) == 1);
    CHECK_STREQ(d[0].json, first);
    /* no DB_REPLY in the wait: DEVUI_DB_RETRY_MS more, and again */
    sent = f.n_sent;
    f.now += DEVUI_DB_WAIT_MS;
    devui_conn_tick(c);
    CHECK(f.n_sent == sent && got.n == 0);
    f.now += DEVUI_DB_RETRY_MS;
    devui_conn_tick(c);
    CHECK(db_frames(sent, d, 4) == 1);
    CHECK_STREQ(d[0].json, first);
    /* a wait above the cap is the cap */
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_LIMIT, NULL, 0xFFFFFFFFu);
    CHECK(c->dbq_at == f.now + DEVUI_DB_RETRY_MAX_MS);
    f.now += DEVUI_DB_RETRY_MAX_MS;
    sent = f.n_sent;
    devui_conn_tick(c);
    CHECK(db_frames(sent, d, 4) == 1);
    /* another refusal ends it: the callback, with what came */
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_QUOTA, "{\"error\":\"cota\"}", 0);
    CHECK(got.n == 1 && got.status == DEVUI_DB_RESULT_QUOTA && got.queued && c->dbq_n == 0);
    free_conn(c);
}

/* In order, one at a time: the second goes only after the first's answer; each its own op_id. The queue's teto: a
 * record beyond max_records is refused (the oldest stay). */
static void test_queue_order_and_full(void)
{
    devui_conn_t *c;
    db_frame_t d[4];
    char ids[3][DEVUI_DB_OP_ID_LEN + 1];
    int i, sent;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    queue_on(c, 3, false, false);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_OK);
    CHECK(insert(c, "{\"valor\":2}", 2) == DEVUI_OK);
    CHECK(insert(c, "{\"valor\":3}", 3) == DEVUI_OK);
    CHECK(insert(c, "{\"valor\":4}", 4) == DEVUI_ERR_QUEUE_FULL);
    CHECK(c->dbq_n == 3 && strstr(f.log, "db queue: full") != NULL);
    to_ready(c);
    sent = f.n_sent;
    devui_conn_tick(c);
    for (i = 0; i < 3; i++) {
        char want[32];
        const char *k;
        /* the one insert sent since the last answer (the finds aside) */
        int j, n = db_frames(sent, d, 4), ins = -1;
        for (j = 0; j < n; j++) {
            if (strstr(d[j].json, "\"op\":\"insert\"") != NULL) {
                CHECK(ins < 0);
                ins = j;
            }
        }
        CHECK(ins >= 0);
        if (ins < 0) {
            break;
        }
        d[0] = d[ins];
        (void)snprintf(want, sizeof want, "{\"valor\":%d}", i + 1);
        CHECK(strstr(d[0].json, want) != NULL);
        k = strstr(d[0].json, "\"op_id\":\"");
        CHECK(k != NULL);
        if (k != NULL) {
            memcpy(ids[i], k + 9, DEVUI_DB_OP_ID_LEN);
            ids[i][DEVUI_DB_OP_ID_LEN] = '\0';
        }
        CHECK(find(c, 9) == DEVUI_OK); /* the other slots stay for the ordinary requests */
        sent = f.n_sent;
        feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_OK, "{}", 0); /* and the next record goes */
    }
    CHECK(strcmp(ids[0], ids[1]) != 0 && strcmp(ids[1], ids[2]) != 0 && strcmp(ids[0], ids[2]) != 0);
    CHECK(got.n == 3 && got.order[0] == 1 && got.order[1] == 2 && got.order[2] == 3);
    free_conn(c);
}

/* Persisted (the flash, through the storage HAL): the records survive a reboot, with their op_ids, and go with no
 * callback; each change rewrites the copy; a copy that does not hold together is dropped. Off: the records end with
 * indisponivel, in order, and the copy is emptied. */
static void test_queue_persist_and_off(void)
{
    devui_conn_t *c;
    db_frame_t d[4];
    char first[4200];
    int sent;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    queue_on(c, 8, true, false);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_OK && insert(c, "{\"valor\":2}", 2) == DEVUI_OK);
    CHECK(f.dbq_stores >= 2 && f.dbq_len > 1);
    to_ready(c);
    devui_conn_tick(c);
    CHECK(db_frames(0, d, 4) == 1);
    memcpy(first, d[0].json, sizeof first);
    free_conn(c); /* the reboot, with the first in flight */

    memset(qbuf, 0xAA, sizeof qbuf);
    c = new_conn();
    queue_on(c, 8, true, false);
    CHECK(c->dbq_n == 2);
    sent = f.n_sent;
    to_ready(c);
    devui_conn_tick(c);
    CHECK(db_frames(sent, d, 4) == 1);
    CHECK_STREQ(d[0].json, first); /* the same op_id after the reboot */
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_OK, "{}", 0);
    CHECK(got.n == 0 && c->dbq_n == 1); /* no callback: of the earlier boot */
    devui_conn_tick(c);
    CHECK(db_frames(sent, d, 4) == 2 && strstr(d[1].json, "{\"valor\":2}") != NULL);
    feed_db_reply(c, d[1].id, DEVUI_DB_RESULT_OK, "{}", 0);
    CHECK(c->dbq_n == 0 && f.dbq_len == DEVUI_DB_QUEUE_HEAD); /* the copy: the version only */

    /* off with records waiting: indisponivel to each, in order; the head in flight keeps its answer */
    drop(c);
    CHECK(insert(c, "{\"valor\":3}", 3) == DEVUI_OK && insert(c, "{\"valor\":4}", 4) == DEVUI_OK);
    sent = f.n_sent;
    to_ready(c);
    devui_conn_tick(c);
    CHECK(db_frames(sent, d, 4) == 1 && strstr(d[0].json, "{\"valor\":3}") != NULL);
    CHECK(devui_conn_db_queue(c, NULL) == DEVUI_OK);
    CHECK(got.n == 1 && got.order[0] == 4 && got.status == DEVUI_DB_RESULT_UNAVAILABLE && got.queued);
    CHECK(f.dbq_len == DEVUI_DB_QUEUE_HEAD && !c->dbq_on);
    feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_OK, "{}", 0);
    CHECK(got.n == 2 && got.order[1] == 3 && got.status == DEVUI_DB_RESULT_OK);
    drop(c);
    CHECK(insert(c, "{\"valor\":5}", 5) == DEVUI_ERR_STATE); /* off: an error again */

    /* a stored copy that does not hold together: dropped whole */
    f.dbq_len = 40;
    memset(f.dbq, 0, sizeof f.dbq);
    f.dbq[0] = DEVUI_DB_QUEUE_HEAD == 1u ? 1u : 2u; /* this format's version, the generation 0 */
    f.dbq[DEVUI_DB_QUEUE_HEAD + 1u] = 200;          /* a JSON longer than the copy */
    queue_on(c, 8, true, false);
    CHECK(c->dbq_n == 0 && f.dbq_len == DEVUI_DB_QUEUE_HEAD && strstr(f.log, "does not hold together") != NULL);
    CHECK(devui_conn_db_queue(c, NULL) == DEVUI_OK);
    free_conn(c);
}


static int queue_on_buf(devui_conn_t *c, uint8_t *buf, size_t size, uint16_t max, bool persist)
{
    devui_db_queue_t q;
    memset(&q, 0, sizeof q);
    q.buf = buf;
    q.size = size;
    q.max_records = max;
    q.persist = persist;
    return devui_conn_db_queue(c, &q);
}

/* Review of 10/11, item 1: the app's JSON never leaves its object. A value or a query that closes its object early
 * and adds members of the request (op, table, scope...) is refused; braces and quotes inside strings are text; a
 * query never names a member the SDK writes. */
static void test_compose_no_breakout(void)
{
    char out[512];
    int n;
    devui_db_req_t q = {DEVUI_DB_DEVICE, "insert", "creditos", NULL, "record", NULL, NULL};
    static const char *const bad_values[] = {
        "{\"x\":1},\"op\":\"delete_where\",\"filter\":{}", /* closes the record and rewrites the op */
        "{\"x\":1}}",                                      /* one '}' too many */
        "{\"x\":1} x",                                     /* text after the object */
        "{\"x\":\"}",                                      /* a string never closed */
        "{\"x\":{\"y\":1}",                                /* an object never closed */
        "{\"x\":\"a\\\"},\"op\":\"delete\"}x",             /* an escaped quote does not close the string */
    };
    static const char *const bad_more[] = {
        "{\"op\":\"delete_where\"}", "{\"filter\":{},\"table\":\"outra\"}", "{\"scope\":\"account\"}",
        "{\"id\":\"0123456789abcdef01234567\"}", "{\"record\":{}}", "{\"set\":{}}", "{\"op_id\":\"0000000000000000\"}",
        "{\"\\u006fp\":\"delete\"}", /* an escaped key could be any of them */
        "{\"limit\":1},\"op\":\"delete_where\",\"x\":{}",
    };
    size_t i;
    for (i = 0; i < sizeof bad_values / sizeof bad_values[0]; i++) {
        q.value = bad_values[i];
        n = devui_db_compose(out, sizeof out, &q);
        if (n != DEVUI_ERR_INVALID) {
            fprintf(stderr, "value aceito: %s\n", bad_values[i]);
        }
        CHECK(n == DEVUI_ERR_INVALID);
    }
    q.op = "find";
    q.key = NULL;
    q.value = NULL;
    for (i = 0; i < sizeof bad_more / sizeof bad_more[0]; i++) {
        q.more = bad_more[i];
        n = devui_db_compose(out, sizeof out, &q);
        if (n != DEVUI_ERR_INVALID) {
            fprintf(stderr, "query aceita: %s\n", bad_more[i]);
        }
        CHECK(n == DEVUI_ERR_INVALID);
    }
    /* braces, quotes and the names of the request inside strings, or deeper, are the app's text */
    q.more = "{\"filter\":{\"nome\":\"a}b{\\\"c\",\"op\":{\"eq\":1}},\"limit\":5}";
    n = devui_db_compose(out, sizeof out, &q);
    CHECK(n > 0);
    out[n > 0 ? n : 0] = '\0';
    CHECK_STREQ(out, "{\"op\":\"find\",\"table\":\"creditos\",\"scope\":\"device\",\"filter\":{\"nome\":\"a}b{\\\"c\","
                     "\"op\":{\"eq\":1}},\"limit\":5}");
    q.op = "insert";
    q.more = NULL;
    q.key = "record";
    q.value = "{\"op\":\"x\",\"texto\":\"}{\\\\\",\"lista\":[{\"a\":[1,2]}]}";
    n = devui_db_compose(out, sizeof out, &q);
    CHECK(n > 0);
}

/* Review item 2: the op_id comes from the RNG with the entropy guard, never from the common one (the same bytes after
 * a boot with no network would repeat an op_id the cloud already keeps, and the record would be lost as a resend);
 * with the guard refusing, the insert is refused. */
static void test_op_id_guarded_rng(void)
{
    devui_conn_t *c;
    db_frame_t d[4];
    char ids[2][DEVUI_DB_OP_ID_LEN + 1];
    int i, sent;
    setup();
    memset(&got, 0, sizeof got);
    hal.crypto.random = c_random_guarded;
    hal.crypto.random_common = c_random_zero;
    rng_fail = 0;
    c = new_conn();
    to_ready(c);
    queue_on(c, 8, false, false);
    for (i = 0; i < 2; i++) {
        const char *k;
        sent = f.n_sent;
        CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_OK);
        CHECK(db_frames(sent, d, 4) == 1);
        k = strstr(d[0].json, "\"op_id\":\"");
        CHECK(k != NULL);
        ids[i][0] = '\0';
        if (k != NULL) {
            memcpy(ids[i], k + 9, DEVUI_DB_OP_ID_LEN);
            ids[i][DEVUI_DB_OP_ID_LEN] = '\0';
        }
        feed_db_reply(c, d[0].id, DEVUI_DB_RESULT_OK, "{}", 0);
    }
    CHECK(strcmp(ids[0], ids[1]) != 0 && strcmp(ids[0], "0000000000000000") != 0);
    rng_fail = 1;
    CHECK(insert(c, "{\"valor\":2}", 2) == DEVUI_ERR_NO_ENTROPY);
    CHECK(c->dbq_n == 0);
    rng_fail = 0;
    free_conn(c);
}

/* Review item 3: a queue kept in the storage has a ceiling (the NVS of the identity is small), and an insert the
 * storage does not keep is refused to the app, not only logged: it would be lost at the next restart. */
static void test_persist_ceiling_and_store_failure(void)
{
    static uint8_t big[DEVUI_DB_PERSIST_MAX + 64];
    devui_conn_t *c;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    CHECK(queue_on_buf(c, big, sizeof big, 8, true) == DEVUI_ERR_INVALID);
    CHECK(!c->dbq_on);
    CHECK(queue_on_buf(c, big, sizeof big, 8, false) == DEVUI_OK); /* in the RAM, no ceiling of its own */
    CHECK(devui_conn_db_queue(c, NULL) == DEVUI_OK);
    CHECK(queue_on_buf(c, big, DEVUI_DB_PERSIST_MAX, 8, true) == DEVUI_OK);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_OK && c->dbq_n == 1);
    f.dbq_store_fail = 1;
    CHECK(insert(c, "{\"valor\":2}", 2) == DEVUI_ERR);
    CHECK(c->dbq_n == 1); /* not in the RAM either: the app knows it was not kept */
    f.dbq_store_fail = 0;
    CHECK(insert(c, "{\"valor\":3}", 3) == DEVUI_OK && c->dbq_n == 2);
    free_conn(c);
}

/* Review item 4: a smaller queue at the next boot never drops the stored copy. Fewer max_records: every record comes
 * back, and new inserts are refused until the queue is below the new ceiling; a room too small for the copy: the
 * queue refuses to start (DEVUI_ERR_TOO_LARGE), with the numbers in the log, and the copy stays as it was. */
static void test_persist_smaller_queue_keeps_records(void)
{
    static uint8_t small[96];
    devui_conn_t *c;
    size_t stored;
    uint8_t copy[2048];
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    queue_on(c, 8, true, false);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_OK && insert(c, "{\"valor\":2}", 2) == DEVUI_OK &&
          insert(c, "{\"valor\":3}", 3) == DEVUI_OK);
    stored = f.dbq_len;
    memcpy(copy, f.dbq, stored);
    free_conn(c); /* the reboot */

    c = new_conn();
    CHECK(queue_on_buf(c, small, sizeof small, 8, true) == DEVUI_ERR_TOO_LARGE);
    CHECK(!c->dbq_on && f.dbq_len == stored && memcmp(f.dbq, copy, stored) == 0);
    CHECK(strstr(f.log, "db queue:") != NULL);
    memset(qbuf, 0, sizeof qbuf);
    queue_on(c, 2, true, false); /* the room holds it, the ceiling is lower */
    CHECK(c->dbq_n == 3);
    CHECK(f.dbq_len == stored && memcmp(f.dbq, copy, stored) == 0);
    CHECK(insert(c, "{\"valor\":4}", 4) == DEVUI_ERR_QUEUE_FULL && c->dbq_n == 3);
    free_conn(c);
}

/* Review item 5: the queue going off calls the records' callbacks; one that turns the queue on again meanwhile is
 * refused (the room being emptied is the old one). */
static void test_queue_off_from_its_callbacks(void)
{
    devui_conn_t *c;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    queue_on(c, 8, false, false);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_OK && insert(c, "{\"valor\":2}", 2) == DEVUI_OK);
    got.requeue_c = c;
    got.requeue_rc = 99;
    CHECK(devui_conn_db_queue(c, NULL) == DEVUI_OK);
    CHECK(got.n == 2 && got.requeue_rc == DEVUI_ERR_STATE);
    CHECK(!c->dbq_on && c->dbq_n == 0);
    free_conn(c);
}

/* Review item 7: off with the storage, the emptied copy is written once, not once per record. */
static void test_queue_off_writes_once(void)
{
    devui_conn_t *c;
    int stores;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    queue_on(c, 8, true, false);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_OK && insert(c, "{\"valor\":2}", 2) == DEVUI_OK &&
          insert(c, "{\"valor\":3}", 3) == DEVUI_OK);
    stores = f.dbq_stores;
    CHECK(devui_conn_db_queue(c, NULL) == DEVUI_OK);
    CHECK(got.n == 3 && f.dbq_stores == stores + 1 && f.dbq_len == DEVUI_DB_QUEUE_HEAD);
    free_conn(c);
}

/* Review item 8 (decision 8 of P82: the device's records go with a change of owner): the queue belongs to the owner's
 * generation it was filled in. A new generation empties it (each record's callback with proibido, nothing sent), at
 * once and in the stored copy; a copy kept in another generation is dropped at the boot. */
static void test_owner_change_empties_queue(void)
{
    devui_conn_t *c;
    db_frame_t d[4];
    int sent;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    c->owner_gen = 5;
    queue_on(c, 8, true, false);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_OK && insert(c, "{\"valor\":2}", 2) == DEVUI_OK);
    free_conn(c); /* a reboot in the same generation keeps them */
    c = new_conn();
    c->owner_gen = 5;
    queue_on(c, 8, true, false);
    CHECK(c->dbq_n == 2);
    CHECK(insert(c, "{\"valor\":9}", 9) == DEVUI_OK && c->dbq_n == 3); /* this boot's: with its callback */
    c->owner_gen = 6; /* OWNER_CHANGED, or a HELLO_ACK of another owner */
    devui_conn_tick(c);
    /* the two of the last boot have no callback; this boot's is told proibido */
    CHECK(c->dbq_n == 0 && got.n == 1 && got.order[0] == 9 && got.status == DEVUI_DB_RESULT_FORBIDDEN &&
          got.result == 0 && got.queued);
    CHECK(f.dbq_len == DEVUI_DB_QUEUE_HEAD);
    sent = f.n_sent;
    to_ready(c);
    devui_conn_tick(c);
    CHECK(db_frames(sent, d, 4) == 0);
    CHECK(insert(c, "{\"valor\":3}", 3) == DEVUI_OK); /* the new owner's */
    free_conn(c);
    /* a copy of generation 6 read in a boot of generation 7 */
    c = new_conn();
    c->owner_gen = 7;
    queue_on(c, 8, true, false);
    CHECK(c->dbq_n == 0 && f.dbq_len == DEVUI_DB_QUEUE_HEAD);
    free_conn(c);
}

#if DEVUI_CONN_TXQ < DEVUI_DB_PERSIST_MAX
/* Review item 6 (the "8266" profile, whose send queue is 1 KB): a stored record the send queue could never take is
 * dropped at the load, with a log, and the others go; before, it stayed at the head for good. */
static void test_load_drops_record_too_large(void)
{
    static char rec[DEVUI_CONN_TXQ + 64];
    devui_conn_t *c;
    db_frame_t d[4];
    size_t n;
    setup();
    memset(&got, 0, sizeof got);
    c = new_conn();
    /* written by a firmware whose send queue was larger: built here with a bigger room and the limits of the build */
    queue_on(c, 8, true, false);
    CHECK(insert(c, "{\"valor\":1}", 1) == DEVUI_OK);
    free_conn(c);
    /* the second record by hand, after the first, as an earlier build would have written it */
    n = DEVUI_CONN_TXQ;
    memset(rec, 'x', sizeof rec);
    rec[0] = '{';
    rec[1] = '"';
    memcpy(rec + n - 5, "\":1}", 4);
    rec[n - 1] = '\0';
    {
        size_t json = strlen(rec), at = f.dbq_len;
        uint8_t *r = f.dbq + at;
        size_t hdr = DEVUI_DB_REC_HDR;
        memset(r, 0, hdr);
        devui_put_u16(r, (uint16_t)json);
        memcpy(r + 2, "0123456789abcdef", 16);
        memcpy(r + hdr, rec, json);
        f.dbq_len = at + hdr + json;
    }
    c = new_conn();
    queue_on(c, 8, true, false);
    CHECK(c->dbq_n == 1 && strstr(f.log, "too large") != NULL);
    to_ready(c);
    devui_conn_tick(c);
    CHECK(db_frames(0, d, 4) == 1 && strstr(d[0].json, "{\"valor\":1}") != NULL);
    free_conn(c);
}
#endif

int main(void)
{
    test_compose_no_breakout();
    test_op_id_guarded_rng();
    test_persist_ceiling_and_store_failure();
    test_persist_smaller_queue_keeps_records();
    test_queue_off_from_its_callbacks();
    test_queue_off_writes_once();
    test_owner_change_empties_queue();
#if DEVUI_CONN_TXQ < DEVUI_DB_PERSIST_MAX
    test_load_drops_record_too_large();
#endif
    test_compose();
    test_request_and_reply();
    test_wait();
    test_four_at_most();
    test_drop();
    test_no_cloud_queue_off();
    test_queue_resend_same_op_id();
    test_queue_json();
    test_queue_limit_waits();
    test_queue_order_and_full();
    test_queue_persist_and_off();
    return TEST_RESULT();
}

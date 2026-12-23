/* The trust orders on the device (F2 T10.3; spec §13b.2, §13b.6; scope §10.5): what devui_trust keeps and applies
 * (the sequence, the order that waits, the 7 and 90 days counted in operation, the A/B area, the return rule, the keys
 * an order brings), across a reboot and a factory reset, and the handler inside the connection (the ORDER_SEQ of the
 * HELLO, the TRUST_ORDER in pieces, one per connection, the destination tried and confirmed by its HELLO_ACK, or the
 * return). The orders are made here and signed with the vectors' disposable keys (tests/p256.c, OpenSSL); the decision
 * of each order alone is the vectors' (test_vectors, role order). */

#include "devui/devui_backoff.h"
#include "devui/devui_conn.h"
#include "devui/devui_order.h"
#include "devui/devui_trust.h"
#include "devui_test.h"
#include "p256.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/* --- the HAL: storage in memory, a clock by hand, a transport that records ----------------------------------------- */

#define MAX_KEYS 32
#define MAX_VAL 4400

typedef struct {
    char key[16];
    uint8_t val[MAX_VAL];
    size_t len;
    bool used;
} kv_t;

static struct {
    kv_t kv[MAX_KEYS];
    int store_fail; /* the next stores fail */
    const char *fail_key; /* the stores of this key fail */
    uint64_t now;
    int connects;
    char host[260];
    char hosts[64][32]; /* the host of each connect */
    int ev_connects[32]; /* h.connects when each event came */
    int closes;
    uint16_t last_close;
    uint8_t sent[64][4200];
    size_t sent_len[64];
    int n_sent;
    devui_trust_event_t ev[32];
    int n_ev;
    char log[8192];
} h;

static kv_t *kv_find(const char *key)
{
    int i;
    for (i = 0; i < MAX_KEYS; i++) {
        if (h.kv[i].used && strcmp(h.kv[i].key, key) == 0) {
            return &h.kv[i];
        }
    }
    return NULL;
}

static int s_load(void *ctx, const char *key, void *buf, size_t *len)
{
    kv_t *e = kv_find(key);
    (void)ctx;
    if (e == NULL) {
        return DEVUI_ERR_NOT_FOUND;
    }
    if (*len < e->len) {
        return DEVUI_ERR;
    }
    memcpy(buf, e->val, e->len);
    *len = e->len;
    return DEVUI_OK;
}

static int s_store(void *ctx, const char *key, const void *buf, size_t len)
{
    kv_t *e = kv_find(key);
    int i;
    (void)ctx;
    /* the NVS's 15 characters */
    if (h.store_fail || (h.fail_key != NULL && strcmp(key, h.fail_key) == 0) || len > MAX_VAL || strlen(key) > 15) {
        return DEVUI_ERR;
    }
    for (i = 0; e == NULL && i < MAX_KEYS; i++) {
        if (!h.kv[i].used) {
            e = &h.kv[i];
            e->used = true;
            snprintf(e->key, sizeof e->key, "%s", key);
        }
    }
    if (e == NULL) {
        return DEVUI_ERR;
    }
    memcpy(e->val, buf, len);
    e->len = len;
    return DEVUI_OK;
}

static void kv_erase(const char *key)
{
    kv_t *e = kv_find(key);
    if (e != NULL) {
        e->used = false;
    }
}

static uint64_t k_now(void *ctx)
{
    (void)ctx;
    return h.now;
}

static void l_write(void *ctx, devui_log_level_t level, const char *msg)
{
    size_t n = strlen(h.log);
    (void)ctx;
    (void)level;
    if (n + strlen(msg) + 2 < sizeof h.log) {
        strcat(h.log, msg);
        strcat(h.log, "\n");
    }
}

static int t_connect(void *ctx, const char *host, const char *id)
{
    (void)ctx;
    (void)id;
    if (h.connects < 64) {
        snprintf(h.hosts[h.connects], sizeof h.hosts[0], "%s", host);
    }
    h.connects++;
    snprintf(h.host, sizeof h.host, "%s", host);
    return DEVUI_OK;
}

static int t_send(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    if (h.n_sent < 64 && len <= sizeof h.sent[0]) {
        memcpy(h.sent[h.n_sent], frame, len);
        h.sent_len[h.n_sent++] = len;
    }
    return DEVUI_OK;
}

static void t_close(void *ctx, uint16_t code)
{
    (void)ctx;
    h.closes++;
    h.last_close = code;
}

static int c_random(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    memset(out, 0x5A, n);
    return DEVUI_OK;
}

static uint8_t DEV_PUB[65];

static int c_pubkey(void *ctx, uint8_t out[65])
{
    (void)ctx;
    memcpy(out, DEV_PUB, 65);
    return DEVUI_OK;
}

static int c_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    (void)ctx;
    memcpy(sig, hash, 32); /* the cloud is not here: the HELLO's signature is not checked */
    memcpy(sig + 32, hash, 32);
    return DEVUI_OK;
}

static void e_trust(void *ctx, const devui_trust_event_t *e)
{
    (void)ctx;
    if (h.n_ev < 32) {
        h.ev_connects[h.n_ev] = h.connects;
        h.ev[h.n_ev++] = *e;
    }
}

static devui_hal_t hal;

static void hal_reset(void)
{
    memset(&h, 0, sizeof h);
    h.now = 1000;
    memset(&hal, 0, sizeof hal);
    hal.transport.connect = t_connect;
    hal.transport.send = t_send;
    hal.transport.close = t_close;
    hal.storage.load = s_load;
    hal.storage.store = s_store;
    hal.crypto.random = c_random;
    hal.crypto.sha256 = test_p256_sha256;
    hal.crypto.public_key = c_pubkey;
    hal.crypto.sign = c_sign;
    hal.crypto.verify = test_p256_verify;
    hal.clock.now_ms = k_now;
    hal.log.write = l_write;
}

/* --- the keys, the roots and the orders ------------------------------------------------------------------------------ */

static uint8_t D[7][32], PUB[7][65]; /* active, backup, continuity, outsider, new active, new backup, new continuity */
enum { K_ACT, K_BAK, K_CONT, K_OUT, K_NEW };
static uint8_t BUILD_KEYS[3][65], NEW_KEYS[3][65];
static uint8_t ROOT_A[300], ROOT_B[310], ROOT_C[320], ROOT_D[330];
static uint8_t HA[32], HB[32], HC[32], HD[32];
static uint8_t DEV_ID[16];
#define HOST "gw.thingface.com"
#define DEST "gw.exemplo.net"
#define ISSUED 1792108800ull
#define NOT_AFTER (ISSUED + 180ull * 86400ull)

static void fake_root(uint8_t *out, size_t size, char tag)
{
    size_t i;
    out[0] = 0x30;
    out[1] = 0x82;
    out[2] = (uint8_t)((size - 4) >> 8);
    out[3] = (uint8_t)((size - 4) & 0xFF);
    for (i = 4; i < size; i++) {
        out[i] = (uint8_t)((size_t)(unsigned char)tag + i % 7);
    }
}

static void setup_keys(void)
{
    static const char *labels[] = {"ativa", "reserva", "continuidade", "de fora", "nova ativa", "nova reserva",
                                   "nova continuidade"};
    uint8_t hash[32];
    int i;
    for (i = 0; i < 7; i++) {
        CHECK(test_p256_vector_key(labels[i], D[i], PUB[i]) == 0);
    }
    memcpy(BUILD_KEYS[0], PUB[K_ACT], 65);
    memcpy(BUILD_KEYS[1], PUB[K_BAK], 65);
    memcpy(BUILD_KEYS[2], PUB[K_CONT], 65);
    memcpy(NEW_KEYS[0], PUB[4], 65);
    memcpy(NEW_KEYS[1], PUB[5], 65);
    memcpy(NEW_KEYS[2], PUB[6], 65);
    fake_root(ROOT_A, sizeof ROOT_A, 'A');
    fake_root(ROOT_B, sizeof ROOT_B, 'B');
    fake_root(ROOT_C, sizeof ROOT_C, 'C');
    fake_root(ROOT_D, sizeof ROOT_D, 'D');
    (void)test_p256_sha256(NULL, ROOT_A, sizeof ROOT_A, HA);
    (void)test_p256_sha256(NULL, ROOT_B, sizeof ROOT_B, HB);
    (void)test_p256_sha256(NULL, ROOT_C, sizeof ROOT_C, HC);
    (void)test_p256_sha256(NULL, ROOT_D, sizeof ROOT_D, HD);
    memset(DEV_PUB, 0x11, sizeof DEV_PUB);
    DEV_PUB[0] = 0x04;
    (void)test_p256_sha256(NULL, DEV_PUB, sizeof DEV_PUB, hash);
    memcpy(DEV_ID, hash, 16); /* the device_id the connection derives (D7) */
}

static const devui_crypto_t *crypto(void)
{
    return &hal.crypto;
}

/* the state hash of a host and roots */
static void state_of(const char *host, const uint8_t *const *hashes, size_t n, uint8_t out[32])
{
    uint8_t r[4][32];
    size_t i;
    for (i = 0; i < n; i++) {
        memcpy(r[i], hashes[i], 32);
    }
    CHECK(devui_order_state_hash(crypto(), (const uint8_t *)host, strlen(host), (const uint8_t(*)[32])r, n, out) ==
          DEVUI_OK);
}

typedef struct {
    uint8_t kind;
    uint32_t seq;
    const uint8_t *origin; /* NULL: the build's state */
    const char *dest;      /* MOVE */
    const uint8_t *roots[4];
    size_t root_len[4];
    int n_roots;
    uint16_t ret;
    const uint8_t *new_keys; /* 195 B */
    const uint8_t *cancels;
    int signer[2]; /* indexes of D (the slot is the index, but K_OUT signs in slot 0) */
    int n_signers;
    const char *project; /* scope by project_key */
    int key_base; /* the signer of slot i is D[key_base + i] (4: the keys an order brought) */
} spec_t;

static void put_field(uint8_t *b, size_t *n, uint8_t code, const void *v, size_t len)
{
    b[*n] = code;
    devui_put_u16(b + *n + 1, (uint16_t)len);
    if (len > 0) {
        memcpy(b + *n + 3, v, len);
    }
    *n += 3 + len;
}

static uint8_t BUILD_STATE[32];

/* the object of a spec: its fields in code order, the signatures over its id */
static size_t make_order(const spec_t *s, uint8_t *out)
{
    uint8_t body[4096], v[8], id[32], mask = 0;
    size_t n = 0, total;
    int i;
    devui_put_u32(v, s->seq);
    put_field(body, &n, 0x01, v, 4);
    put_field(body, &n, 0x02, &s->kind, 1);
    devui_put_u64(v, ISSUED);
    put_field(body, &n, 0x03, v, 8);
    devui_put_u64(v, NOT_AFTER);
    put_field(body, &n, 0x04, v, 8);
    if (s->project != NULL) {
        put_field(body, &n, 0x06, s->project, strlen(s->project));
    } else {
        put_field(body, &n, 0x05, DEV_ID, 16);
    }
    put_field(body, &n, 0x07, s->origin != NULL ? s->origin : BUILD_STATE, 32);
    if (s->kind == DEVUI_ORDER_MOVE) {
        put_field(body, &n, 0x08, s->dest, strlen(s->dest));
    }
    if (s->kind == DEVUI_ORDER_MOVE || s->kind == DEVUI_ORDER_ROOTS) {
        uint8_t r[2048];
        size_t rn = 1;
        r[0] = (uint8_t)s->n_roots;
        for (i = 0; i < s->n_roots; i++) {
            devui_put_u16(r + rn, (uint16_t)s->root_len[i]);
            memcpy(r + rn + 2, s->roots[i], s->root_len[i]);
            rn += 2 + s->root_len[i];
        }
        put_field(body, &n, 0x09, r, rn);
        devui_put_u16(v, s->ret);
        put_field(body, &n, 0x0A, v, 2);
    }
    if (s->new_keys != NULL) {
        put_field(body, &n, 0x0B, s->new_keys, 195);
    }
    if (s->cancels != NULL) {
        put_field(body, &n, 0x0C, s->cancels, 32);
    }
    for (i = 0; i < s->n_signers; i++) {
        mask |= (uint8_t)(1u << (s->signer[i] == K_OUT ? 0 : s->signer[i]));
    }
    put_field(body, &n, 0x0D, &mask, 1);
    memcpy(out, "DVO\x01", 4);
    devui_put_u16(out + 4, (uint16_t)n);
    memcpy(out + 6, body, n);
    total = 6 + n;
    (void)test_p256_sha256(NULL, out, total, id);
    out[total++] = (uint8_t)s->n_signers;
    for (i = 0; i < s->n_signers; i++) {
        out[total++] = (uint8_t)(s->signer[i] == K_OUT ? 0 : s->signer[i]);
        CHECK(test_p256_sign(D[s->signer[i] == K_OUT ? K_OUT : s->key_base + s->signer[i]], id, out + total) == 0);
        total += 64;
    }
    return total;
}

static void order_id(const uint8_t *obj, size_t len, uint8_t id[32])
{
    devui_order_t o;
    CHECK(devui_order_parse(crypto(), obj, len, &o));
    (void)test_p256_sha256(NULL, obj, o.signed_len, id);
}

static spec_t life(uint32_t seq)
{
    spec_t s;
    memset(&s, 0, sizeof s);
    s.kind = DEVUI_ORDER_LIFE;
    s.seq = seq;
    s.signer[0] = K_ACT;
    s.n_signers = 1;
    return s;
}

static spec_t move(uint32_t seq, int signer)
{
    spec_t s;
    memset(&s, 0, sizeof s);
    s.kind = DEVUI_ORDER_MOVE;
    s.seq = seq;
    s.dest = DEST;
    s.roots[0] = ROOT_C;
    s.root_len[0] = sizeof ROOT_C;
    s.n_roots = 1;
    s.ret = 10;
    s.signer[0] = signer;
    s.n_signers = 1;
    return s;
}

static devui_trust_t t;
static const uint8_t (*build_roots(void))[32]
{
    static uint8_t r[2][32];
    memcpy(r[0], HA, 32);
    memcpy(r[1], HB, 32);
    return (const uint8_t(*)[32])r;
}

static void trust_boot(void)
{
    CHECK(devui_trust_init(&t, &hal, (const uint8_t(*)[65])BUILD_KEYS, HOST, build_roots(), 2, DEV_ID, "prod-x") ==
          DEVUI_OK);
    t.wait_s = 100;         /* the 7 days, short (as CONFIG_DEVUI_TEST_HOOKS does on the board) */
    t.continuity_s = 1000;  /* the 90 days, short */
    CHECK(!devui_trust_tick(&t, &hal, h.now, NULL)); /* the count starts at the first tick */
}

static devui_order_reason_t give(const spec_t *s, devui_trust_event_t *e)
{
    uint8_t obj[4096];
    size_t n = make_order(s, obj);
    return devui_trust_order(&t, &hal, obj, n, ISSUED, e);
}

/* the count of operation, second by second */
static int run_s(uint32_t secs, devui_trust_event_t *last)
{
    int events = 0;
    uint32_t i;
    for (i = 0; i < secs; i++) {
        devui_trust_event_t e;
        h.now += 1000;
        if (devui_trust_tick(&t, &hal, h.now, &e)) {
            events++;
            if (last != NULL) {
                *last = e;
            }
        }
    }
    return events;
}

/* --- the store ------------------------------------------------------------------------------------------------------ */

/* LIFE at once; the SEQ kept and reported, the same order again refused by the sequence, also after a reboot. */
static void test_life_and_sequence(void)
{
    devui_trust_event_t e;
    spec_t s = life(5);
    hal_reset();
    trust_boot();
    CHECK(t.seq == 0);
    CHECK(give(&s, &e) == DEVUI_ORDER_OK);
    CHECK(e.what == DEVUI_TRUST_EV_APPLIED && e.kind == DEVUI_ORDER_LIFE && e.seq == 5);
    CHECK(t.seq == 5 && !t.pending);
    CHECK(give(&s, &e) == DEVUI_ORDER_R_SEQ && e.what == DEVUI_TRUST_EV_REFUSED && e.reason == DEVUI_ORDER_R_SEQ);
    trust_boot(); /* a reboot */
    CHECK(t.seq == 5);
    CHECK(give(&s, &e) == DEVUI_ORDER_R_SEQ);
    s = life(6);
    s.signer[0] = K_OUT; /* a key outside the three, in the active's slot */
    CHECK(give(&s, &e) == DEVUI_ORDER_R_SIGNATURE && t.seq == 5);
}

/* A MOVE waits; its SEQ is kept at once, so the same order again does not start the wait over; another order is
 * refused while it waits, but LIFE passes; the wait ends in operation, never by the wall clock. */
static void test_move_waits(void)
{
    devui_trust_event_t e;
    spec_t s = move(5, K_ACT);
    hal_reset();
    trust_boot();
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_PENDING && e.kind == DEVUI_ORDER_MOVE);
    CHECK(t.pending && !t.trial && t.seq == 5 && t.pending_area == DEVUI_TRUST_AREA_A);
    CHECK(strcmp(t.host, HOST) == 0); /* still the build's */
    CHECK(kv_find(DEVUI_STORE_TRUST_META_A) != NULL && kv_find(DEVUI_STORE_TRUST_ROOTS_A) != NULL);
    CHECK(run_s(50, NULL) == 0);
    CHECK(give(&s, &e) == DEVUI_ORDER_R_SEQ);
    CHECK(t.pending_s == 50); /* not started over */
    s = move(6, K_ACT);
    CHECK(give(&s, &e) == DEVUI_ORDER_R_PENDING);
    s = life(7);
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_APPLIED && t.pending);
    CHECK(run_s(49, NULL) == 0 && t.pending && !t.trial);
    CHECK(run_s(1, &e) == 1 && e.what == DEVUI_TRUST_EV_DUE && e.kind == DEVUI_ORDER_MOVE && e.seq == 5);
    CHECK(t.trial);
    CHECK(strcmp(devui_trust_connecting(&t, &hal), DEST) == 0 && devui_trust_conn_area(&t) == DEVUI_TRUST_AREA_A);
}

/* The destination's HELLO_ACK confirms: the area is the one in use, and the next order's origin is the destination's;
 * a HELLO_ACK of a connection to the old endpoint confirms nothing. */
static void test_move_confirmed(void)
{
    devui_trust_event_t e;
    spec_t s = move(5, K_BAK);
    uint8_t dest_state[32];
    const uint8_t *hc[1] = {HC};
    hal_reset();
    trust_boot();
    CHECK(give(&s, &e) == DEVUI_ORDER_OK);
    CHECK(strcmp(devui_trust_connecting(&t, &hal), HOST) == 0); /* a connection before the wait ended */
    (void)run_s(100, &e);
    CHECK(e.what == DEVUI_TRUST_EV_DUE && t.trial);
    CHECK(!devui_trust_hello_ack(&t, &hal, &e)); /* that old connection's HELLO_ACK */
    CHECK(strcmp(devui_trust_connecting(&t, &hal), DEST) == 0);
    CHECK(devui_trust_hello_ack(&t, &hal, &e) && e.what == DEVUI_TRUST_EV_CONFIRMED && e.seq == 5);
    CHECK(!t.trial && !t.pending && t.active == DEVUI_TRUST_AREA_A);
    CHECK(strcmp(t.host, DEST) == 0 && t.n_roots == 1 && memcmp(t.roots[0], HC, 32) == 0);
    state_of(DEST, hc, 1, dest_state);
    s = life(6); /* origin: the build's, no longer the state */
    CHECK(give(&s, &e) == DEVUI_ORDER_R_ORIGIN);
    s.origin = dest_state;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK);
    trust_boot(); /* a reboot keeps the endpoint */
    CHECK(t.active == DEVUI_TRUST_AREA_A && strcmp(devui_trust_connecting(&t, &hal), DEST) == 0);
    /* the next MOVE goes to the other area, never the one in use */
    s = move(7, K_ACT);
    s.origin = dest_state;
    s.dest = HOST;
    s.roots[0] = ROOT_A;
    s.root_len[0] = sizeof ROOT_A;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && t.pending_area == DEVUI_TRUST_AREA_B);
}

/* A MOVE that brings new order keys (the self-host, F4): they hold with its endpoint, at the confirmation, never
 * before. */
static void test_move_with_keys(void)
{
    devui_trust_event_t e;
    spec_t s = move(5, K_ACT);
    hal_reset();
    trust_boot();
    s.new_keys = &NEW_KEYS[0][0];
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && t.pending_keys);
    (void)run_s(100, &e);
    CHECK(t.trial && memcmp(t.keys[0], PUB[K_ACT], 65) == 0); /* tried, not yet confirmed */
    (void)devui_trust_connecting(&t, &hal);
    CHECK(devui_trust_hello_ack(&t, &hal, &e) && e.what == DEVUI_TRUST_EV_CONFIRMED);
    CHECK(t.keys_replaced && memcmp(t.keys[0], PUB[4], 65) == 0 && memcmp(t.keys[1], PUB[5], 65) == 0);
    trust_boot();
    CHECK(t.keys_replaced && memcmp(t.keys[2], PUB[6], 65) == 0);
}

/* Without the destination's HELLO_ACK in RETURN_AFTER_MIN minutes of trying, back to what it had; the order is spent
 * (its SEQ stays): the same order again is refused. A reboot in the middle of the trial keeps its count. */
static void test_move_returns(void)
{
    devui_trust_event_t e;
    spec_t s = move(5, K_ACT);
    hal_reset();
    trust_boot();
    s.ret = 2;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK);
    (void)run_s(100, &e);
    CHECK(t.trial && strcmp(devui_trust_connecting(&t, &hal), DEST) == 0);
    CHECK(run_s(90, NULL) == 0 && t.trial);
    trust_boot(); /* a reboot while trying: the count is saved every minute of the trial */
    CHECK(t.trial && t.trial_s >= 60 && strcmp(devui_trust_connecting(&t, &hal), DEST) == 0);
    CHECK(run_s(60, &e) == 1 && e.what == DEVUI_TRUST_EV_RETURNED && e.seq == 5);
    CHECK(!t.trial && !t.pending && t.active == DEVUI_TRUST_BUILD && t.seq == 5);
    CHECK(strcmp(devui_trust_connecting(&t, &hal), HOST) == 0);
    CHECK(give(&s, &e) == DEVUI_ORDER_R_SEQ);
    s = move(6, K_ACT); /* going again asks for another order */
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_PENDING);
}

/* CANCEL by the other key ends the wait; by the key that signed it, refused; the pending one signed by the two cannot
 * be cancelled by one of them. */
static void test_cancel(void)
{
    devui_trust_event_t e;
    uint8_t obj[4096], id[32];
    spec_t s = move(5, K_ACT), c;
    size_t n;
    hal_reset();
    trust_boot();
    n = make_order(&s, obj);
    order_id(obj, n, id);
    CHECK(devui_trust_order(&t, &hal, obj, n, ISSUED, &e) == DEVUI_ORDER_OK && t.pending);
    memset(&c, 0, sizeof c);
    c.kind = DEVUI_ORDER_CANCEL;
    c.seq = 6;
    c.cancels = id;
    c.signer[0] = K_ACT;
    c.n_signers = 1;
    CHECK(give(&c, &e) == DEVUI_ORDER_R_CANCEL && t.pending); /* the key that signed it */
    c.signer[0] = K_BAK;
    CHECK(give(&c, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_APPLIED && e.kind == DEVUI_ORDER_CANCEL);
    CHECK(!t.pending && t.seq == 6 && t.active == DEVUI_TRUST_BUILD);
    CHECK(run_s(200, NULL) == 0); /* nothing comes due */
    /* by the two: no CANCEL by one of them */
    s = move(7, K_ACT);
    s.signer[1] = K_BAK;
    s.n_signers = 2;
    n = make_order(&s, obj);
    order_id(obj, n, id);
    CHECK(devui_trust_order(&t, &hal, obj, n, ISSUED, &e) == DEVUI_ORDER_OK && t.pending);
    c.seq = 8;
    c.cancels = id;
    CHECK(give(&c, &e) == DEVUI_ORDER_R_CANCEL);
}

/* ROOTS that removes holds at once (the area with the root left is the one in use); one that adds waits; the last root
 * is never removed. */
static void test_roots(void)
{
    devui_trust_event_t e;
    spec_t s;
    uint8_t st[32];
    const uint8_t *ha[1] = {HA};
    hal_reset();
    trust_boot();
    memset(&s, 0, sizeof s);
    s.kind = DEVUI_ORDER_ROOTS;
    s.seq = 5;
    s.roots[0] = ROOT_A;
    s.root_len[0] = sizeof ROOT_A;
    s.n_roots = 1;
    s.ret = 10;
    s.signer[0] = K_ACT;
    s.n_signers = 1;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_APPLIED && e.kind == DEVUI_ORDER_ROOTS);
    CHECK(!t.pending && t.active == DEVUI_TRUST_AREA_A && strcmp(t.host, HOST) == 0 && t.n_roots == 1 &&
          memcmp(t.roots[0], HA, 32) == 0);
    state_of(HOST, ha, 1, st);
    s.seq = 6;
    s.origin = st;
    s.n_roots = 0; /* the last one */
    CHECK(give(&s, &e) == DEVUI_ORDER_R_LAST_ROOT);
    s.n_roots = 2; /* adds D: waits, into the other area */
    s.roots[1] = ROOT_D;
    s.root_len[1] = sizeof ROOT_D;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_PENDING && t.pending_area == DEVUI_TRUST_AREA_B);
}

/* KEYS by the two holds at once: an order of the old active is refused, the new one's passes; by one, it waits. */
static void test_keys(void)
{
    devui_trust_event_t e;
    spec_t s;
    hal_reset();
    trust_boot();
    memset(&s, 0, sizeof s);
    s.kind = DEVUI_ORDER_KEYS;
    s.seq = 5;
    s.new_keys = &NEW_KEYS[0][0];
    s.signer[0] = K_ACT;
    s.n_signers = 1; /* one: waits */
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_PENDING && t.pending && t.pending_keys);
    CHECK(memcmp(t.keys[0], PUB[K_ACT], 65) == 0);
    CHECK(run_s(100, &e) == 1 && e.what == DEVUI_TRUST_EV_DUE && e.kind == DEVUI_ORDER_KEYS);
    CHECK(!t.pending && t.keys_replaced && memcmp(t.keys[0], PUB[4], 65) == 0);
    trust_boot(); /* kept */
    CHECK(t.keys_replaced && memcmp(t.keys[2], PUB[6], 65) == 0);
    s = life(6);
    CHECK(give(&s, &e) == DEVUI_ORDER_R_SIGNATURE); /* the old active */
    {
        uint8_t obj[4096];
        size_t n;
        s.signer[0] = K_ACT;
        n = make_order(&s, obj);
        /* sign again with the new active: the slot stays 0 */
        {
            devui_order_t o;
            uint8_t id[32];
            CHECK(devui_order_parse(crypto(), obj, n, &o));
            (void)test_p256_sha256(NULL, obj, o.signed_len, id);
            CHECK(test_p256_sign(D[4], id, obj + o.signed_len + 2) == 0);
        }
        CHECK(devui_trust_order(&t, &hal, obj, n, ISSUED, &e) == DEVUI_ORDER_OK);
    }
    /* by the two, at once */
    hal_reset();
    trust_boot();
    memset(&s, 0, sizeof s);
    s.kind = DEVUI_ORDER_KEYS;
    s.seq = 5;
    s.new_keys = &NEW_KEYS[0][0];
    s.signer[0] = K_ACT;
    s.signer[1] = K_BAK;
    s.n_signers = 2;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_APPLIED && !t.pending && t.keys_replaced);
    CHECK(memcmp(t.keys[1], PUB[5], 65) == 0);
}

/* The continuity key holds only after its days of operation without a LIFE; a LIFE starts the count over. */
static void test_continuity(void)
{
    devui_trust_event_t e;
    spec_t s = move(5, K_CONT);
    hal_reset();
    trust_boot();
    CHECK(give(&s, &e) == DEVUI_ORDER_R_SIGNER);
    (void)run_s(999, NULL);
    CHECK(give(&s, &e) == DEVUI_ORDER_R_SIGNER);
    (void)run_s(1, NULL);
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_PENDING);
    /* the count is kept across a reboot (saved at the order) */
    hal_reset();
    trust_boot();
    (void)run_s(600, NULL); /* saved at 600 s */
    trust_boot();
    CHECK(t.life_s >= 600);
    (void)run_s(400, NULL);
    s = life(5);
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && t.life_s == 0); /* LIFE by the active */
    s = move(6, K_CONT);
    CHECK(give(&s, &e) == DEVUI_ORDER_R_SIGNER);
}

/* The scope: another project_key is refused; the one kept passes. */
static void test_scope(void)
{
    devui_trust_event_t e;
    spec_t s = life(5);
    hal_reset();
    trust_boot();
    s.project = "prod-y";
    CHECK(give(&s, &e) == DEVUI_ORDER_R_SCOPE);
    s.project = "prod-x";
    CHECK(give(&s, &e) == DEVUI_ORDER_OK);
}

/* The factory reset keeps what the device keeps of the orders, as the clock floor. */
static void test_reset_keeps(void)
{
    CHECK(devui_reset_keeps_key(DEVUI_STORE_TRUST_KEY));
    CHECK(devui_reset_keeps_key(DEVUI_STORE_TRUST_META_B));
    CHECK(devui_reset_keeps_key(DEVUI_STORE_TRUST_NKEYS_KEY));
    CHECK(devui_reset_keeps_key(DEVUI_STORE_FLOOR_KEY));
    CHECK(!devui_reset_keeps_key(DEVUI_STORE_OWNER_KEY));
    CHECK(!devui_reset_keeps_key("trust"));
}

/* A lost area falls back to the build's endpoint, logged; a tried one is spent. */
static void test_lost_area(void)
{
    devui_trust_event_t e;
    spec_t s = move(5, K_ACT);
    hal_reset();
    trust_boot();
    CHECK(give(&s, &e) == DEVUI_ORDER_OK);
    (void)run_s(100, &e);
    CHECK(t.trial);
    kv_erase(DEVUI_STORE_TRUST_META_A);
    trust_boot();
    CHECK(!t.trial && !t.pending && t.seq == 5 && strcmp(devui_trust_connecting(&t, &hal), HOST) == 0);
    CHECK(strstr(h.log, "area being tried is not in the storage") != NULL);
}

/* A storage that fails while an accepted order is kept never brings back what an earlier order left there (the area
 * and the keys of a MOVE that was cancelled): the order is spent (its SEQ kept), and nothing changes. */
static void test_storage_fails(void)
{
    devui_trust_event_t e;
    uint8_t obj[4096], id[32], other_keys[3][65];
    spec_t s, c;
    size_t n;
    hal_reset();
    trust_boot();
    /* a MOVE to DEST with new keys, cancelled: its area A and its keys stay in the storage */
    s = move(5, K_ACT);
    s.new_keys = &NEW_KEYS[0][0];
    n = make_order(&s, obj);
    order_id(obj, n, id);
    CHECK(devui_trust_order(&t, &hal, obj, n, ISSUED, &e) == DEVUI_ORDER_OK && t.pending);
    memset(&c, 0, sizeof c);
    c.kind = DEVUI_ORDER_CANCEL;
    c.seq = 6;
    c.cancels = id;
    c.signer[0] = K_BAK;
    c.n_signers = 1;
    CHECK(give(&c, &e) == DEVUI_ORDER_OK && !t.pending);
    /* a MOVE elsewhere whose roots do not reach the storage: never the cancelled destination */
    s = move(7, K_ACT);
    s.dest = "gw.outro.net";
    s.roots[0] = ROOT_D;
    s.root_len[0] = sizeof ROOT_D;
    h.fail_key = DEVUI_STORE_TRUST_ROOTS_A;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_RETURNED && e.seq == 7);
    CHECK(!t.pending && t.seq == 7);
    CHECK(run_s(200, NULL) == 0 && !t.trial);
    CHECK(strcmp(devui_trust_connecting(&t, &hal), HOST) == 0);
    /* a ROOTS that removes, the same: the area in use stays */
    memset(&s, 0, sizeof s);
    s.kind = DEVUI_ORDER_ROOTS;
    s.seq = 8;
    s.roots[0] = ROOT_A;
    s.root_len[0] = sizeof ROOT_A;
    s.n_roots = 1;
    s.ret = 10;
    s.signer[0] = K_ACT;
    s.n_signers = 1;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_RETURNED);
    CHECK(t.active == DEVUI_TRUST_BUILD && strcmp(t.host, HOST) == 0 && t.n_roots == 2);
    /* a KEYS by one whose keys do not reach the storage: the cancelled MOVE's keys never hold */
    memcpy(other_keys[0], PUB[K_OUT], 65);
    memcpy(other_keys[1], PUB[4], 65);
    memcpy(other_keys[2], PUB[5], 65);
    memset(&s, 0, sizeof s);
    s.kind = DEVUI_ORDER_KEYS;
    s.seq = 9;
    s.new_keys = &other_keys[0][0];
    s.signer[0] = K_ACT;
    s.n_signers = 1;
    h.fail_key = DEVUI_STORE_TRUST_NKEYS_KEY;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_RETURNED && !t.pending);
    CHECK(run_s(200, NULL) == 0);
    CHECK(!t.keys_replaced && memcmp(t.keys[0], PUB[K_ACT], 65) == 0);
    /* a KEYS by the two whose keys do not reach the storage: the keys in use stay */
    s.seq = 10;
    s.signer[1] = K_BAK;
    s.n_signers = 2;
    h.fail_key = DEVUI_STORE_TRUST_KEYS_KEY;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_RETURNED);
    CHECK(!t.keys_replaced && memcmp(t.keys[0], PUB[K_ACT], 65) == 0);
    h.fail_key = NULL;
    trust_boot(); /* the SEQ was kept: the spent orders do not come back */
    CHECK(t.seq == 10 && !t.pending && t.active == DEVUI_TRUST_BUILD && !t.keys_replaced);
}

/* New order keys reach the storage apart from the ones in use, and only the state's commit names them: a power cut
 * between the two (the state does not get written) leaves the keys in use and the SEQ as they were, never the new keys
 * without their SEQ. */
static void test_keys_atomic(void)
{
    devui_trust_event_t e;
    uint8_t third[3][65];
    spec_t s;
    hal_reset();
    trust_boot();
    memset(&s, 0, sizeof s);
    s.kind = DEVUI_ORDER_KEYS;
    s.seq = 5;
    s.new_keys = &NEW_KEYS[0][0];
    s.signer[0] = K_ACT;
    s.signer[1] = K_BAK;
    s.n_signers = 2;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_APPLIED && t.keys_replaced);
    /* the next KEYS, by the new active and backup, and the power goes before the state is written */
    memcpy(third[0], PUB[K_OUT], 65);
    memcpy(third[1], PUB[K_ACT], 65);
    memcpy(third[2], PUB[K_BAK], 65);
    s.seq = 6;
    s.new_keys = &third[0][0];
    s.key_base = 4;
    h.fail_key = DEVUI_STORE_TRUST_KEY;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && memcmp(t.keys[0], PUB[K_OUT], 65) == 0); /* in memory, applied */
    h.fail_key = NULL;
    trust_boot(); /* the reboot: what the storage kept */
    CHECK(t.seq == 5 && t.keys_replaced && memcmp(t.keys[0], PUB[4], 65) == 0 && memcmp(t.keys[2], PUB[6], 65) == 0);
    /* the same order again holds now, and after a reboot */
    CHECK(give(&s, &e) == DEVUI_ORDER_OK && e.what == DEVUI_TRUST_EV_APPLIED);
    trust_boot();
    CHECK(t.seq == 6 && memcmp(t.keys[0], PUB[K_OUT], 65) == 0 && memcmp(t.keys[2], PUB[K_BAK], 65) == 0);
}

/* A device that reboots while it tries, each time sooner than the trial's count reaches the storage, still returns:
 * each boot in a trial counts as the most the count may have lost. */
static void test_trial_reboots(void)
{
    devui_trust_event_t e;
    spec_t s = move(5, K_ACT);
    int i;
    hal_reset();
    trust_boot();
    s.ret = 2;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK);
    (void)run_s(100, &e);
    CHECK(t.trial);
    memset(&e, 0, sizeof e);
    for (i = 0; i < 10 && t.trial; i++) {
        trust_boot(); /* 30 s of operation each time, below the minute of the trial's saves */
        (void)devui_trust_connecting(&t, &hal); /* the connection to the destination begins, and makes it fall */
        (void)run_s(30, &e);
    }
    CHECK(!t.trial && !t.pending && e.what == DEVUI_TRUST_EV_RETURNED && e.seq == 5);
    CHECK(i <= 3);
    CHECK(strcmp(devui_trust_connecting(&t, &hal), HOST) == 0);
}

/* The minutes of the return count from the first connection to the destination, not from the end of the wait
 * (decision of 23/10, T10.5): a device that has not tried yet (offline, say) does not return without trying. */
static void test_trial_counts_from_first_try(void)
{
    devui_trust_event_t e;
    spec_t s = move(5, K_ACT);
    hal_reset();
    trust_boot();
    s.ret = 1;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK);
    CHECK(run_s(100, &e) == 1 && e.what == DEVUI_TRUST_EV_DUE && t.trial);
    CHECK(run_s(300, NULL) == 0 && t.trial && t.trial_s == 0); /* no attempt yet: the count waits */
    CHECK(strcmp(devui_trust_connecting(&t, &hal), DEST) == 0);      /* the first attempt */
    CHECK(run_s(59, NULL) == 0 && t.trial);
    CHECK(run_s(1, &e) == 1 && e.what == DEVUI_TRUST_EV_RETURNED && e.seq == 5);
    CHECK(!t.trial && !t.pending && strcmp(devui_trust_connecting(&t, &hal), HOST) == 0);
}

/* A reboot before the first connection to the destination begins (in the U[0, 2 s] the end of the wait draws) counts
 * nothing: the trial starts over from zero, as many times as it happens (decision 12 of 24/10, T10.5). Once that
 * connection began, the mark is in the storage at once: a reboot right after it goes on with the count. */
static void test_trial_reboot_before_first_try(void)
{
    devui_trust_event_t e;
    spec_t s = move(5, K_ACT);
    int i;
    hal_reset();
    trust_boot();
    s.ret = 2;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK);
    CHECK(run_s(100, &e) == 1 && e.what == DEVUI_TRUST_EV_DUE && t.trial && !t.trial_tried);
    for (i = 0; i < 5; i++) {
        trust_boot(); /* a reboot in the wait before the first attempt */
        CHECK(t.trial && !t.trial_tried && t.trial_s == 0);
        CHECK(run_s(1, NULL) == 0 && t.trial_s == 0);
    }
    CHECK(run_s(600, NULL) == 0 && t.trial && t.trial_s == 0); /* still no attempt: no return without trying */
    CHECK(strcmp(devui_trust_connecting(&t, &hal), DEST) == 0); /* the first attempt begins */
    trust_boot(); /* a reboot right after it: the mark was written then, not at the next save */
    CHECK(t.trial && t.trial_tried && t.trial_s == 60);
    CHECK(run_s(59, NULL) == 0 && t.trial);
    CHECK(run_s(1, &e) == 1 && e.what == DEVUI_TRUST_EV_RETURNED && e.seq == 5);
    CHECK(!t.trial && !t.pending && !t.trial_tried);
    /* the state of a firmware before the mark (d59fb2f), in a trial whose count started: it goes on */
    s = move(6, K_ACT);
    s.ret = 2;
    CHECK(give(&s, &e) == DEVUI_ORDER_OK);
    CHECK(run_s(100, &e) == 1 && e.what == DEVUI_TRUST_EV_DUE && t.trial);
    (void)devui_trust_connecting(&t, &hal);
    CHECK(run_s(30, NULL) == 0 && devui_trust_save(&t, &hal) == DEVUI_OK);
    CHECK(kv_find(DEVUI_STORE_TRUST_KEY) != NULL && (kv_find(DEVUI_STORE_TRUST_KEY)->val[1] & 0x20u) != 0);
    kv_find(DEVUI_STORE_TRUST_KEY)->val[1] &= (uint8_t)~0x20u; /* no mark */
    trust_boot();
    CHECK(t.trial && t.trial_tried && t.trial_s == 90);
}

/* --- inside the connection ------------------------------------------------------------------------------------------ */

static devui_conn_t *conn;
static bool conn_live;
static devui_conn_config_t cfg;
static devui_conn_events_t evs;
static int64_t FLOOR = (int64_t)ISSUED;

static int64_t c_floor(void *ctx)
{
    (void)ctx;
    return FLOOR;
}

static void feed(uint8_t type, uint8_t flags, uint16_t session, uint32_t id, const uint8_t *p, size_t n)
{
    uint8_t *b = (uint8_t *)malloc(DEVUI_HDR_SIZE + n);
    devui_hdr_t hd;
    hd.type = type;
    hd.flags = flags;
    hd.session = session;
    hd.id = id;
    devui_hdr_encode(&hd, b);
    if (n > 0) {
        memcpy(b + DEVUI_HDR_SIZE, p, n);
    }
    devui_conn_on_message(conn, b, DEVUI_HDR_SIZE + n);
    free(b);
}

/* the device boots again, its storage kept (conn_boot: a new one) */
static void conn_reboot(void)
{
    memset(&cfg, 0, sizeof cfg);
    cfg.host = HOST;
    cfg.sdk_version = "0.0.0";
    cfg.chip = "esp32s3";
    cfg.max_rx_frame = 1024;
    cfg.max_rx_msg = 4096;
    cfg.session_window = 4096;
    cfg.max_tx_msg = 4096;
    cfg.max_sessions = 4;
    cfg.order_keys = (const uint8_t(*)[65])BUILD_KEYS;
    cfg.root_hashes = build_roots();
    cfg.n_root_hashes = 2;
    cfg.clock_floor = c_floor;
    cfg.order_wait_s = 100;
    memset(&evs, 0, sizeof evs);
    evs.trust_order = e_trust;
    if (conn == NULL) {
        conn = (devui_conn_t *)malloc(sizeof *conn);
    }
    if (conn_live) {
        devui_conn_deinit(conn);
    }
    CHECK(devui_conn_init(conn, &hal, &cfg, &evs) == DEVUI_OK);
    conn_live = true;
}

static void conn_boot(void)
{
    hal_reset();
    conn_reboot();
}

/* the HELLO's ORDER_SEQ, or -1 when absent */
static long hello_order_seq(void)
{
    int i;
    for (i = h.n_sent - 1; i >= 0; i--) {
        if (h.sent[i][0] == DEVUI_T_HELLO) {
            devui_tlv_iter_t it;
            devui_tlv_t tv;
            devui_tlv_iter_init(&it, h.sent[i] + DEVUI_HDR_SIZE, h.sent_len[i] - DEVUI_HDR_SIZE);
            while (devui_tlv_next(&it, &tv) == DEVUI_TLV_OK) {
                if (tv.type == DEVUI_TLV_ORDER_SEQ && tv.len == 4) {
                    return (long)devui_get_u32(tv.value);
                }
            }
            return -1;
        }
    }
    return -2;
}

/* ticks of 100 ms until the transport is asked to connect again */
static bool until_connect(uint32_t max_s)
{
    int before = h.connects;
    uint32_t i;
    for (i = 0; i < max_s * 10u && h.connects == before; i++) {
        h.now += 100;
        devui_conn_tick(conn);
    }
    return h.connects != before;
}

static void handshake(void)
{
    uint8_t p[64], tm[8], one = 1;
    size_t u = 0;
    static const uint8_t nonce[32] = {1, 2, 3};
    static const uint8_t cid[8] = {9, 9, 9};
    devui_conn_on_open(conn);
    devui_put_u64(tm, 1792108800000ull);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_NONCE, nonce, 32);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CONN_ID, cid, 8);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_SERVER_TIME_MS, tm, 8);
    feed(DEVUI_T_CHALLENGE, 0, 0, 1, p, u);
    u = 0;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    feed(DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
}

/* the order as the cloud sends it: ORDER_OBJECT in pieces of at most 1,024 B (header included) */
static void feed_order(const uint8_t *obj, size_t n, uint32_t id)
{
    uint8_t pay[4200];
    size_t used = 0, off = 0;
    (void)devui_tlv_put(pay, sizeof pay, &used, DEVUI_TLV_ORDER_OBJECT, obj, (uint16_t)n);
    while (off < used) {
        size_t k = used - off > 1016 ? 1016 : used - off;
        feed(DEVUI_T_TRUST_ORDER, off + k < used ? DEVUI_F_MORE : 0, 0, id, pay + off, k);
        off += k;
    }
}

/* ORDER_SEQ in the HELLO, the order in pieces to the handler, one per connection; the next HELLO says the new SEQ. */
static void test_conn_order(void)
{
    uint8_t obj[4096];
    spec_t s = move(5, K_ACT);
    size_t n;
    conn_boot();
    conn->trust.wait_s = 1000000; /* nothing comes due here */
    s.roots[1] = ROOT_D;          /* three roots: past one frame */
    s.root_len[1] = sizeof ROOT_D;
    s.roots[2] = ROOT_A;
    s.root_len[2] = sizeof ROOT_A;
    s.n_roots = 3;
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10) && strcmp(h.host, HOST) == 0);
    handshake();
    CHECK(conn->state == DEVUI_CONN_READY);
    CHECK(hello_order_seq() == 0);
    n = make_order(&s, obj);
    CHECK(n > 1016); /* in pieces */
    feed_order(obj, n, 3);
    CHECK(h.n_ev == 1 && h.ev[0].what == DEVUI_TRUST_EV_PENDING && h.ev[0].seq == 5);
    s = life(6);
    n = make_order(&s, obj);
    feed_order(obj, n, 4); /* a second one on this connection: ignored */
    CHECK(h.n_ev == 1 && conn->trust.seq == 5);
    CHECK(strstr(h.log, "second TRUST_ORDER") != NULL);
    devui_conn_on_closed(conn, 1001);
    CHECK(until_connect(200));
    handshake();
    CHECK(hello_order_seq() == 5);
    feed_order(obj, n, 3);
    CHECK(h.n_ev == 2 && h.ev[1].what == DEVUI_TRUST_EV_APPLIED && conn->trust.seq == 6);
}

/* A CLOCK between the pieces drops the order: its next piece is 4400, and nothing reaches the handler. */
static void test_conn_clock_between(void)
{
    uint8_t obj[4096], pay[4200], cl[8];
    spec_t s = move(5, K_ACT);
    size_t n, used = 0, cu = 0;
    conn_boot();
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10));
    handshake();
    n = make_order(&s, obj);
    (void)devui_tlv_put(pay, sizeof pay, &used, DEVUI_TLV_ORDER_OBJECT, obj, (uint16_t)n);
    feed(DEVUI_T_TRUST_ORDER, DEVUI_F_MORE, 0, 3, pay, used / 2);
    devui_put_u32(cl + 3, 5);
    cl[0] = DEVUI_TLV_GW_CLOCK_MS;
    devui_put_u16(cl + 1, 4);
    cu = 7;
    h.n_sent = 0;
    feed(DEVUI_T_CLOCK, 0, 0, 0, cl, cu);
    feed(DEVUI_T_TRUST_ORDER, 0, 0, 3, pay + used / 2, used - used / 2);
    CHECK(h.n_ev == 0 && conn->trust.seq == 0);
    CHECK(h.n_sent == 1 && h.sent[0][0] == DEVUI_T_ERROR);
}

/* A due MOVE ends the connection to the old endpoint, the next goes to the destination with its host in the HELLO's
 * transcript, and its HELLO_ACK confirms it; without the HELLO_ACK in time, the attempts go back. */
static void test_conn_move(void)
{
    uint8_t obj[4096];
    spec_t s = move(5, K_ACT);
    size_t n;
    int closes;
    conn_boot();
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10));
    handshake();
    n = make_order(&s, obj);
    feed_order(obj, n, 3);
    closes = h.closes;
    CHECK(!until_connect(98) && h.closes == closes); /* the wait, connected */
    CHECK(!until_connect(3) && h.closes == closes + 1 && h.last_close == DEVUI_CODE_NORMAL);
    CHECK(h.n_ev == 2 && h.ev[1].what == DEVUI_TRUST_EV_DUE);
    devui_conn_on_closed(conn, 0);
    CHECK(until_connect(200) && strcmp(h.host, DEST) == 0);
    CHECK(devui_conn_trust_area(conn) == DEVUI_TRUST_AREA_A);
    handshake();
    CHECK(h.n_ev == 3 && h.ev[2].what == DEVUI_TRUST_EV_CONFIRMED && conn->trust.active == DEVUI_TRUST_AREA_A);
    CHECK(strcmp(conn->conn_host, DEST) == 0);

    /* the return: no HELLO_ACK of the destination within its 10 minutes */
    conn_boot();
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10));
    handshake();
    s = move(5, K_ACT);
    s.ret = 1;
    n = make_order(&s, obj);
    feed_order(obj, n, 3);
    (void)until_connect(101);
    devui_conn_on_closed(conn, 0);
    CHECK(until_connect(200) && strcmp(h.host, DEST) == 0);
    {
        int i;
        for (i = 0; i < 40 && h.n_ev < 3; i++) { /* the destination does not answer */
            devui_conn_on_closed(conn, 0);
            (void)until_connect(200);
        }
        CHECK(h.n_ev == 3 && h.ev[2].what == DEVUI_TRUST_EV_RETURNED);
        if (h.connects == h.ev_connects[2]) { /* it came while waiting to try again */
            devui_conn_on_closed(conn, 0);
            CHECK(until_connect(200));
        }
        /* the first attempt after the return goes back to the build's endpoint */
        CHECK(h.ev_connects[2] < 64 && strcmp(h.hosts[h.ev_connects[2]], HOST) == 0);
    }
}

/* Ticks of 100 ms until the transport is asked to connect again, the connection failing each time (code 0): n
 * failures in a row, so the backoff grows. */
static void fail_connects(int n)
{
    int i;
    for (i = 0; i < n; i++) {
        devui_conn_on_closed(conn, 0);
        CHECK(until_connect(200));
    }
}

/* The T10.5 case (decision of 23/10): the wait ends on a connection younger than the 60 s that reset the backoff, after
 * failures; the destination is tried at once (at most 2 s), not after the backoff (79.8 s on the board, past a
 * RETURN_AFTER_MIN of 1), and the return counts its minute from that attempt. Then the same with the device offline,
 * waiting a long backoff when the wait ends: the attempt comes at once too. */
static void test_conn_due_tries_at_once(void)
{
    uint8_t obj[4096];
    spec_t s = move(5, K_ACT);
    size_t n;
    int closes, i;
    conn_boot();
    conn->trust.wait_s = 30;
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10));
    fail_connects(6); /* the backoff at 2 s + U[0, 118 s] */
    handshake();
    CHECK(conn->state == DEVUI_CONN_READY);
    s.ret = 1;
    n = make_order(&s, obj);
    feed_order(obj, n, 3);
    CHECK(h.n_ev == 1 && h.ev[0].what == DEVUI_TRUST_EV_PENDING);
    closes = h.closes;
    CHECK(!until_connect(31) && h.closes == closes + 1 && h.ev[1].what == DEVUI_TRUST_EV_DUE);
    devui_conn_on_closed(conn, DEVUI_CODE_NORMAL); /* the port reports the close it was asked for */
    /* the close was the order's: the next attempt within U[0, 2 s], not the backoff, and no failure counted */
    CHECK(conn->state == DEVUI_CONN_WAIT_RETRY && conn->deadline - h.now <= DEVUI_BACKOFF_QUICK_MS);
    CHECK(conn->backoff.failures == 0);
    CHECK(until_connect(3) && strcmp(h.host, DEST) == 0);
    CHECK(h.n_ev == 2);
    /* the destination does not answer: tries again with the backoff started over, and returns a minute after the
     * first attempt, not before */
    for (i = 0; i < 20 && h.n_ev == 2; i++) {
        devui_conn_on_closed(conn, 0);
        (void)until_connect(200);
    }
    CHECK(h.n_ev == 3 && h.ev[2].what == DEVUI_TRUST_EV_RETURNED);
    CHECK(h.ev_connects[2] - h.ev_connects[1] >= 3); /* tried more than once within the minute */

    /* offline when the wait ends */
    conn_boot();
    conn->trust.wait_s = 100000; /* until the device is down, below */
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10));
    handshake();
    s = move(5, K_ACT);
    s.ret = 1;
    n = make_order(&s, obj);
    feed_order(obj, n, 3);
    CHECK(h.n_ev == 1 && h.ev[0].what == DEVUI_TRUST_EV_PENDING);
    fail_connects(7); /* down, waiting 2 s + U[0, 118 s] */
    devui_conn_on_closed(conn, 0);
    CHECK(conn->state == DEVUI_CONN_WAIT_RETRY && conn->deadline > h.now + 30000u);
    conn->trust.wait_s = conn->trust.pending_s + 2; /* the wait ends in about 2 s, in the middle of that */
    for (i = 0; i < 400 && h.n_ev == 1; i++) {
        h.now += 100;
        devui_conn_tick(conn);
    }
    CHECK(h.n_ev == 2 && h.ev[1].what == DEVUI_TRUST_EV_DUE);
    CHECK(until_connect(3) && strcmp(h.host, DEST) == 0);
}

/* Ticks of 100 ms until the handler reports an event (h.n_ev passes n), at most max_s seconds. */
static bool until_event(int n, uint32_t max_s)
{
    uint32_t i;
    for (i = 0; i < max_s * 10u && h.n_ev == n; i++) {
        h.now += 100;
        devui_conn_tick(conn);
    }
    return h.n_ev != n;
}

/* The device up with a MOVE of RETURN_AFTER_MIN 1 come due, and its first attempt to the destination asked of the
 * transport (CONNECTING to DEST). */
static void due_and_first_try(void)
{
    uint8_t obj[4096];
    spec_t s = move(5, K_ACT);
    size_t n;
    conn_boot();
    conn->trust.wait_s = 30;
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10));
    handshake();
    s.ret = 1;
    n = make_order(&s, obj);
    feed_order(obj, n, 3);
    CHECK(h.n_ev == 1 && h.ev[0].what == DEVUI_TRUST_EV_PENDING);
    CHECK(until_event(1, 31) && h.ev[1].what == DEVUI_TRUST_EV_DUE);
    devui_conn_on_closed(conn, DEVUI_CODE_NORMAL);
    CHECK(until_connect(3) && strcmp(h.host, DEST) == 0);
}

/* The return is at once too (decision of 23/10, the same rule as the way there): when the minute of trying runs out,
 * the endpoint in use gets its first attempt within 2 s, not after the backoff the destination's failures grew, and a
 * handshake with the destination still going ends (its HELLO_ACK would confirm nothing any more). */
static void test_conn_return_at_once(void)
{
    int closes;
    /* waiting a long backoff when the minute runs out */
    due_and_first_try();
    devui_conn_on_closed(conn, 0);
    CHECK(conn->state == DEVUI_CONN_WAIT_RETRY);
    conn->deadline = h.now + 300000u; /* as after many failures: past the minute */
    CHECK(until_event(2, 61) && h.ev[2].what == DEVUI_TRUST_EV_RETURNED && h.ev[2].seq == 5);
    CHECK(until_connect(3) && strcmp(h.host, HOST) == 0);
    CHECK(conn->backoff.failures == 0);

    /* in a handshake with the destination (slow) when the minute runs out */
    due_and_first_try();
    devui_conn_on_open(conn);
    conn->deadline = h.now + 300000u; /* no handshake timeout within the minute */
    closes = h.closes;
    CHECK(until_event(2, 61) && h.ev[2].what == DEVUI_TRUST_EV_RETURNED);
    CHECK(h.closes == closes + 1);
    devui_conn_on_closed(conn, DEVUI_CODE_NORMAL); /* the port reports the close it was asked for */
    CHECK(until_connect(3) && strcmp(h.host, HOST) == 0);
}

/* Decision 12 of 24/10 (T10.5): the device reboots in the U[0, 2 s] between the end of the wait and the first
 * connection to the destination: that is not an attempt, so the trial starts over from zero (no minute counted, none
 * added at the boot), and the count begins when the connection to the destination does. */
static void test_conn_reboot_before_first_try(void)
{
    uint8_t obj[4096];
    spec_t s = move(5, K_ACT);
    size_t n;
    int connects;
    conn_boot();
    conn->trust.wait_s = 30;
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10));
    handshake();
    s.ret = 1;
    n = make_order(&s, obj);
    feed_order(obj, n, 3);
    CHECK(until_event(1, 31) && h.ev[1].what == DEVUI_TRUST_EV_DUE);
    connects = h.connects;
    devui_conn_on_closed(conn, DEVUI_CODE_NORMAL); /* the destination's attempt waits its U[0, 2 s] */
    CHECK(conn->state == DEVUI_CONN_WAIT_RETRY && h.connects == connects);
    conn_reboot(); /* and the device reboots in it */
    CHECK(conn->trust.trial && !conn->trust.trial_tried && conn->trust.trial_s == 0);
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10) && strcmp(h.host, DEST) == 0);
    CHECK(conn->trust.trial && conn->trust.trial_tried && conn->trust.trial_s <= 10);
    conn_reboot(); /* a reboot now, after the attempt began: the count goes on */
    CHECK(conn->trust.trial && conn->trust.trial_tried && conn->trust.trial_s >= 60);
}

/* A close the device asked for on one connection (a GOAWAY, a full backlog) does not keep the next one from being
 * closed before its on_open: the wait ending while it connects to the old endpoint still drops it for the destination
 * (the flag of that close was left up until the next on_open, and the device stayed on the old endpoint, the trial
 * not even counting). */
static void test_conn_due_while_connecting(void)
{
    uint8_t obj[4096];
    spec_t s = move(5, K_ACT);
    size_t n;
    int closes;
    conn_boot();
    conn->trust.wait_s = 1000000;
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10));
    handshake();
    n = make_order(&s, obj);
    feed_order(obj, n, 3);
    CHECK(h.n_ev == 1 && h.ev[0].what == DEVUI_TRUST_EV_PENDING);
    conn->closing = true; /* the device closed this one itself (GOAWAY) */
    devui_conn_on_closed(conn, DEVUI_CODE_GOING_AWAY);
    CHECK(until_connect(200) && strcmp(h.host, HOST) == 0 && conn->state == DEVUI_CONN_CONNECTING);
    conn->trust.wait_s = conn->trust.pending_s + 1;
    closes = h.closes;
    CHECK(until_event(1, 3) && h.ev[1].what == DEVUI_TRUST_EV_DUE);
    CHECK(h.closes == closes + 1);
    devui_conn_on_closed(conn, DEVUI_CODE_NORMAL);
    CHECK(until_connect(3) && strcmp(h.host, DEST) == 0);
}

/* Without order keys there is no handler: no ORDER_SEQ, and a TRUST_ORDER is dropped, logged. */
static void test_conn_no_handler(void)
{
    uint8_t obj[4096];
    spec_t s = life(5);
    size_t n;
    conn_boot();
    cfg.order_keys = NULL;
    devui_conn_deinit(conn);
    CHECK(devui_conn_init(conn, &hal, &cfg, &evs) == DEVUI_OK);
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10));
    handshake();
    CHECK(hello_order_seq() == -1);
    n = make_order(&s, obj);
    feed_order(obj, n, 3);
    CHECK(h.n_ev == 0 && strstr(h.log, "no handler") != NULL);
    CHECK(devui_conn_trust_order(conn, obj, n) == DEVUI_ERR_STATE);
}

/* The 1.0 mode (the control of F1 T1.4): TRUST_ORDER is an unknown type there, ignored and logged, and the HELLO says
 * no ORDER_SEQ (P7). */
static void test_conn_proto10(void)
{
    uint8_t obj[4096];
    spec_t s = life(5);
    size_t n;
    conn_boot();
    cfg.proto_1_0 = true;
    devui_conn_deinit(conn);
    CHECK(devui_conn_init(conn, &hal, &cfg, &evs) == DEVUI_OK);
    devui_conn_start(conn, DEVUI_START_DELIBERATE);
    CHECK(until_connect(10));
    handshake();
    CHECK(hello_order_seq() == -1);
    n = make_order(&s, obj);
    feed_order(obj, n, 3);
    CHECK(h.n_ev == 0 && conn->trust.seq == 0 && strstr(h.log, "unknown frame type 0x64") != NULL);
}

int main(void)
{
    hal_reset();
    setup_keys();
    {
        const uint8_t *hb[2] = {HA, HB};
        state_of(HOST, hb, 2, BUILD_STATE);
    }
    test_life_and_sequence();
    test_move_waits();
    test_move_confirmed();
    test_move_with_keys();
    test_move_returns();
    test_cancel();
    test_roots();
    test_keys();
    test_continuity();
    test_scope();
    test_reset_keeps();
    test_lost_area();
    test_storage_fails();
    test_trial_reboots();
    test_trial_counts_from_first_try();
    test_trial_reboot_before_first_try();
    test_keys_atomic();
    test_conn_order();
    test_conn_clock_between();
    test_conn_move();
    test_conn_due_tries_at_once();
    test_conn_return_at_once();
    test_conn_due_while_connecting();
    test_conn_reboot_before_first_try();
    test_conn_no_handler();
    test_conn_proto10();
    if (conn != NULL) {
        devui_conn_deinit(conn);
        free(conn);
    }
    return TEST_RESULT();
}

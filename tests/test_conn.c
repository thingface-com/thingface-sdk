/* Connection state machine against a fake HAL: handshake with the signed transcript, errors sent for invalid frames,
 * ACK and credit, pieces and uplink credit, GOAWAY, handshake timeout and retries. */

#include "devui/devui_conn.h"
#include "devui_test.h"
#include "sha256.h"

#include <stdlib.h>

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
    int connects;
    int closes;
    uint16_t last_close;
    uint8_t signed_hash[32];
    int sign_fail; /* the HAL's sign fails (P75: the UNPAIR goes without its SIGNATURE) */
    uint32_t rng;
    uint8_t store_win[4];
    int has_store;
    char store_base[256];
    size_t store_base_len;
    int has_base;
    int base_stores;
    int rng_fail;    /* the entropy guard refuses */
    const devui_conn_t *watch; /* a connection whose send queue the transport looks at from inside its send */
    size_t watch_len;          /* the queue's length it saw at the last send */
    int guard_draws; /* calls to the guarded RNG (random) */
    uint32_t rng2;   /* the common RNG (random_common) */
    int common_draws;
    uint8_t store_owner; /* devui.owner */
    int has_owner;
    int owner_stores;
    uint32_t store_gen; /* devui.ogen (F2 T6.2) */
    int has_gen;
    int gen_stores;
    int gen_store_fail; /* the store of devui.ogen fails, as a power cut before it */
    int owner_store_fail; /* the store of devui.owner fails (P88) */
    uint8_t store_okeys[DEVUI_OWNER_KEYS_STORE_MAX]; /* devui.okeys (P72 A1) */
    size_t okeys_len;                                 /* 0: none */
    int okey_changed_level;                           /* the level of the last "owner key changed", + 1 (0: none) */
    int okeys_stores;
    int okeys_store_fail; /* the store of devui.okeys fails (a full or failing flash) */
    uint8_t store_code[16]; /* devui.paircode (F2 T12.8): the code and its end in the cloud's ms */
    int has_code;
    int code_stores;
    /* OWNER_CHANGED events (F2 T6.2): how many, the last generation, and, at the callback, the generation stored, the
     * last state reported and the sessions open */
    int owner_events;
    uint32_t owner_ev_gen;
    uint32_t owner_ev_stored;
    int owner_ev_n_states;
    int owner_ev_sessions;
    /* the account's preferences (P83): devui.prefs as stored, and the prefs events with the last one told */
    uint8_t store_prefs[DEVUI_PREFS_STORE_MAX];
    size_t prefs_len; /* 0: none */
    int prefs_stores;
    int prefs_store_fail;
    int prefs_events;
    int prefs_drops; /* the prefs event with NULL: erased by the limbo */
    uint8_t store_rst[DEVUI_RESET_STORE_LEN]; /* devui.rst: the reset the cloud has not confirmed */
    int has_rst;
    int rst_stores;
    int rst_store_fail;
    devui_prefs_frame_t prefs_ev;
    int close_after; /* f.n_sent when the last close came */
    char log[4096];
    /* pairing events */
    int pair_counts[8];
    int pair_forget_wifi; /* UNPAIRED events with forget_wifi (P88) */
    int pair_kind;
    char pair_code[16];
    char pair_url[256];
    int pair_has_url;
    uint16_t pair_ttl;
    /* events */
    int states[32];
    int n_states;
    int replaced;            /* ev.replaced calls (4409) */
    int replaced_n_states;   /* f.n_states at the last one */
    uint16_t data_session;
    uint32_t data_id;
    uint8_t data_flags;
    uint8_t data[256];
    size_t data_len;
    int n_data;
    uint16_t err_code;
    uint32_t err_retry;
    int session_opened;
    bool session_user_set;
    uint8_t session_kind; /* the kind the last session event told (F3 B18) */
    uint8_t session_user[8];
    uint64_t challenge_ms; /* the SERVER_TIME_MS feed_challenge sends */
    uint64_t server_ms;    /* the last one the server_time event told */
    int server_times;
    int sent_at_server_time; /* f.n_sent then: the HELLO had not gone yet */
    int state_at_server_time;
    /* the "try again" (decision of 18/10, item 6): with again_on, the transport takes frames while they fit in room
     * (bytes) and answers DEVUI_ERR_AGAIN, taking nothing, to one that does not; fail_next answers DEVUI_ERR that many
     * times */
    int again_on;
    size_t room;
    int again_n;
    int fail_next;
} f;

static int t_connect(void *ctx, const char *host, const char *id)
{
    (void)ctx;
    (void)host;
    (void)id;
    f.connects++;
    return DEVUI_OK;
}

static int t_send(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    if (f.watch != NULL) {
        f.watch_len = f.watch->txq_len;
    }
    if (f.fail_next > 0) {
        f.fail_next--;
        return DEVUI_ERR;
    }
    if (f.again_on) {
        if (len > f.room) {
            f.again_n++;
            return DEVUI_ERR_AGAIN;
        }
        f.room -= len;
    }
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
    f.closes++;
    f.last_close = code;
    f.close_after = f.n_sent;
}

/* Five keys: the server's window, the pairing base (PAIR_BASE_URL), the owner and its generation, the pairing code. */
static int s_load(void *ctx, const char *key, void *buf, size_t *len)
{
    (void)ctx;
    if (strcmp(key, DEVUI_STORE_PAIR_CODE_KEY) == 0) {
        if (!f.has_code || *len < sizeof f.store_code) {
            return DEVUI_ERR_NOT_FOUND;
        }
        memcpy(buf, f.store_code, sizeof f.store_code);
        *len = sizeof f.store_code;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_PREFS_KEY) == 0) {
        if (f.prefs_len == 0 || *len < f.prefs_len) {
            return DEVUI_ERR_NOT_FOUND;
        }
        memcpy(buf, f.store_prefs, f.prefs_len);
        *len = f.prefs_len;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_RESET_KEY) == 0) {
        if (!f.has_rst || *len < sizeof f.store_rst) {
            return DEVUI_ERR_NOT_FOUND;
        }
        memcpy(buf, f.store_rst, sizeof f.store_rst);
        *len = sizeof f.store_rst;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_KEYS_KEY) == 0) {
        if (f.okeys_len == 0 || *len < f.okeys_len) {
            return DEVUI_ERR_NOT_FOUND;
        }
        memcpy(buf, f.store_okeys, f.okeys_len);
        *len = f.okeys_len;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_GEN_KEY) == 0) {
        if (!f.has_gen || *len < 4) {
            return DEVUI_ERR_NOT_FOUND;
        }
        devui_put_u32((uint8_t *)buf, f.store_gen);
        *len = 4;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_KEY) == 0) {
        if (!f.has_owner || *len < 1) {
            return DEVUI_ERR_NOT_FOUND;
        }
        *(uint8_t *)buf = f.store_owner;
        *len = 1;
        return DEVUI_OK;
    }
    if (strcmp(key, "devui.pairbase") == 0) {
        if (!f.has_base || *len < f.store_base_len) {
            return DEVUI_ERR_NOT_FOUND;
        }
        memcpy(buf, f.store_base, f.store_base_len);
        *len = f.store_base_len;
        return DEVUI_OK;
    }
    if (strcmp(key, "devui.win") != 0 || !f.has_store || *len < 4) {
        return DEVUI_ERR_NOT_FOUND;
    }
    memcpy(buf, f.store_win, 4);
    *len = 4;
    return DEVUI_OK;
}

static int s_store(void *ctx, const char *key, const void *buf, size_t len)
{
    (void)ctx;
    if (strcmp(key, DEVUI_STORE_PAIR_CODE_KEY) == 0) {
        if (len != sizeof f.store_code) {
            return DEVUI_ERR;
        }
        memcpy(f.store_code, buf, len);
        f.has_code = 1;
        f.code_stores++;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_PREFS_KEY) == 0) {
        if (f.prefs_store_fail || len == 0 || len > sizeof f.store_prefs) {
            return DEVUI_ERR;
        }
        memcpy(f.store_prefs, buf, len);
        f.prefs_len = len;
        f.prefs_stores++;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_RESET_KEY) == 0) {
        if (f.rst_store_fail || len != sizeof f.store_rst) {
            return DEVUI_ERR;
        }
        memcpy(f.store_rst, buf, len);
        f.has_rst = 1;
        f.rst_stores++;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_KEYS_KEY) == 0) {
        if (f.okeys_store_fail || len == 0 || len > sizeof f.store_okeys) {
            return DEVUI_ERR;
        }
        memcpy(f.store_okeys, buf, len);
        f.okeys_len = len;
        f.okeys_stores++;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_GEN_KEY) == 0) {
        if (f.gen_store_fail || len != 4) {
            return DEVUI_ERR;
        }
        f.store_gen = devui_get_u32((const uint8_t *)buf);
        f.has_gen = 1;
        f.gen_stores++;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_KEY) == 0 && f.owner_store_fail) {
        return DEVUI_ERR;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_KEY) == 0 && len == 1) {
        f.store_owner = *(const uint8_t *)buf;
        f.has_owner = 1;
        f.owner_stores++;
    } else if (strcmp(key, "devui.pairbase") == 0 && len <= sizeof f.store_base) {
        memcpy(f.store_base, buf, len);
        f.store_base_len = len;
        f.has_base = 1;
        f.base_stores++;
    } else if (strcmp(key, "devui.win") == 0 && len == 4) {
        memcpy(f.store_win, buf, 4);
        f.has_store = 1;
    }
    return DEVUI_OK;
}

static void l_write(void *ctx, devui_log_level_t level, const char *msg)
{
    size_t used = strlen(f.log), n = strlen(msg);
    (void)ctx;
    if (strncmp(msg, "owner key changed", 17) == 0) {
        f.okey_changed_level = (int)level + 1;
    }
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
    f.guard_draws++;
    if (f.rng_fail) {
        return DEVUI_ERR_NO_ENTROPY;
    }
    for (i = 0; i < n; i++) {
        f.rng = f.rng * 1103515245u + 12345u;
        out[i] = (uint8_t)(f.rng >> 16);
    }
    return DEVUI_OK;
}

/* The common RNG, with no guard (decision of 14/10): another generator, so its draws are told apart. */
static int c_random_common(void *ctx, uint8_t *out, size_t n)
{
    size_t i;
    (void)ctx;
    f.common_draws++;
    for (i = 0; i < n; i++) {
        f.rng2 = f.rng2 * 22695477u + 1u;
        out[i] = (uint8_t)(f.rng2 >> 16);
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

/* Fake signature: hash || hash, and the hash is kept so the test can check what was signed. */
static int c_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    (void)ctx;
    if (f.sign_fail) {
        return DEVUI_ERR;
    }
    memcpy(f.signed_hash, hash, 32);
    memcpy(sig, hash, 32);
    memcpy(sig + 32, hash, 32);
    return DEVUI_OK;
}

static uint64_t k_now(void *ctx)
{
    (void)ctx;
    return f.now;
}

static void e_state(void *ctx, devui_conn_state_t st)
{
    (void)ctx;
    if (f.n_states < 32) {
        f.states[f.n_states++] = (int)st;
    }
}

static void e_data(void *ctx, uint16_t s, uint32_t id, uint8_t flags, const uint8_t *d, size_t n)
{
    (void)ctx;
    f.data_session = s;
    f.data_id = id;
    f.data_flags = flags;
    f.data_len = n < sizeof f.data ? n : sizeof f.data;
    memcpy(f.data, d, f.data_len);
    f.n_data++;
}

static void e_error(void *ctx, uint16_t code, uint16_t s, uint32_t id, uint32_t retry)
{
    (void)ctx;
    (void)s;
    (void)id;
    f.err_code = code;
    f.err_retry = retry;
}

static void e_session(void *ctx, uint16_t s, bool open, uint8_t role, bool reopened, const uint8_t *user,
                      uint8_t kind)
{
    (void)ctx;
    (void)s;
    (void)role;
    (void)reopened;
    f.session_opened += open ? 1 : -1;
    f.session_kind = kind;
    f.session_user_set = user != NULL;
    if (user != NULL) {
        memcpy(f.session_user, user, 8);
    }
}

static void e_pair(void *ctx, const devui_pair_event_t *e)
{
    (void)ctx;
    f.pair_kind = (int)e->kind;
    f.pair_counts[(int)e->kind & 7]++;
    if (e->forget_wifi) {
        f.pair_forget_wifi++;
    }
    f.pair_ttl = e->ttl_s;
    f.pair_code[0] = '\0';
    if (e->code != NULL && strlen(e->code) < sizeof f.pair_code) {
        memcpy(f.pair_code, e->code, strlen(e->code) + 1);
    }
    f.pair_has_url = e->url != NULL;
    f.pair_url[0] = '\0';
    if (e->url != NULL && strlen(e->url) < sizeof f.pair_url) {
        memcpy(f.pair_url, e->url, strlen(e->url) + 1);
    }
}

static void e_owner_changed(void *ctx, uint32_t gen)
{
    (void)ctx;
    f.owner_events++;
    f.owner_ev_gen = gen;
    f.owner_ev_stored = f.has_gen ? f.store_gen : 0u;
    f.owner_ev_n_states = f.n_states;
    f.owner_ev_sessions = f.session_opened;
}

static void e_prefs(void *ctx, const devui_prefs_frame_t *p)
{
    (void)ctx;
    if (p == NULL) {
        f.prefs_drops++;
        return;
    }
    f.prefs_events++;
    f.prefs_ev = *p;
}

static void e_replaced(void *ctx)
{
    (void)ctx;
    f.replaced++;
    f.replaced_n_states = f.n_states;
}

static devui_hal_t hal;
static devui_conn_config_t cfg;
static devui_conn_events_t ev;

static uint32_t health_heap = 123456u, health_stack = 2345u;
static uint32_t h_heap(void *ctx)
{
    (void)ctx;
    return health_heap;
}
static uint32_t h_stack(void *ctx)
{
    (void)ctx;
    return health_stack;
}

/* The diagnosis of a drop (spec §6.2.1, P61): what the port's callbacks answer; known = false leaves the TLV out */
static bool diag_drop_known, diag_rssi_known;
static uint8_t diag_reason;
static uint16_t diag_code;
static int8_t diag_rssi;
static bool h_last_drop(void *ctx, uint8_t *reason, uint16_t *code)
{
    (void)ctx;
    *reason = diag_reason;
    *code = diag_code;
    return diag_drop_known;
}
static bool h_wifi_rssi(void *ctx, int8_t *dbm)
{
    (void)ctx;
    *dbm = diag_rssi;
    return diag_rssi_known;
}

static void setup(void)
{
    memset(&f, 0, sizeof f);
    f.challenge_ms = 1791900000000ull;
    f.now = 1000;
    f.rng = 42;
    f.rng2 = 7;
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
    cfg.chip = "esp32c3";
    cfg.chip_rev = 4;
    cfg.max_rx_frame = 1024;
    cfg.max_rx_msg = 4096;
    cfg.session_window = 4096;
    cfg.max_tx_msg = 4096;
    cfg.max_sessions = 4;
    cfg.boot_id = 0xA1B2C3D4u;
    memset(&ev, 0, sizeof ev);
    ev.state = e_state;
    ev.data = e_data;
    ev.error = e_error;
    ev.session = e_session;
    ev.pair = e_pair;
    ev.owner_changed = e_owner_changed;
    ev.replaced = e_replaced;
    ev.prefs = e_prefs;
}

/* --- frame building ------------------------------------------------------------------------------------------------ */

static size_t frame(uint8_t *out, uint8_t type, uint8_t flags, uint16_t session, uint32_t id, const uint8_t *p,
                    size_t n)
{
    devui_hdr_t h;
    h.type = type;
    h.flags = flags;
    h.session = session;
    h.id = id;
    devui_hdr_encode(&h, out);
    if (n > 0) {
        memcpy(out + DEVUI_HDR_SIZE, p, n);
    }
    return DEVUI_HDR_SIZE + n;
}

static void feed(devui_conn_t *c, uint8_t type, uint8_t flags, uint16_t session, uint32_t id, const uint8_t *p,
                 size_t n)
{
    uint8_t b[2048];
    size_t len = frame(b, type, flags, session, id, p, n);
    /* an exact-size heap copy, so AddressSanitizer sees a read past the end of the frame */
    uint8_t *h = (uint8_t *)malloc(len);
    if (h == NULL) {
        return;
    }
    memcpy(h, b, len);
    devui_conn_on_message(c, h, len);
    free(h);
}

static bool find_tlv(const uint8_t *p, size_t n, uint8_t type, devui_tlv_t *out)
{
    devui_tlv_iter_t it;
    devui_tlv_iter_init(&it, p, n);
    while (devui_tlv_next(&it, out) == DEVUI_TLV_OK) {
        if (out->type == type) {
            return true;
        }
    }
    return false;
}

static const uint8_t NONCE[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                                  17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
static const uint8_t CONN[8] = {0xC0, 0xC1, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7};

static void feed_challenge(devui_conn_t *c, uint32_t id)
{
    uint8_t p[64];
    size_t u = 0;
    uint8_t t[8];
    devui_put_u64(t, f.challenge_ms);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_NONCE, NONCE, 32);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CONN_ID, CONN, 8);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_SERVER_TIME_MS, t, 8);
    feed(c, DEVUI_T_CHALLENGE, 0, 0, id, p, u);
}

static void feed_hello_ack(devui_conn_t *c, uint32_t id, uint16_t max_tx_frame, uint32_t uplink)
{
    uint8_t p[64];
    size_t u = 0;
    uint8_t one = 1, b2[2], b4[4], w[4];
    devui_put_u16(b2, max_tx_frame);
    devui_put_u32(b4, uplink);
    devui_put_u32(w, 30000);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_MAX_TX_FRAME, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UPLINK_WINDOW, b4, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_RECONNECT_WINDOW_MS, w, 4);
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, id, p, u);
}

/* Starts and drives the connection to READY. */
static void to_ready(devui_conn_t *c, uint16_t max_tx_frame, uint32_t uplink)
{
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    feed_hello_ack(c, 2, max_tx_frame, uplink);
}

static void open_session(devui_conn_t *c, uint16_t s, uint32_t id)
{
    uint8_t p[8];
    size_t u = 0;
    uint8_t role = 1;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ROLE, &role, 1);
    feed(c, DEVUI_T_SESSION_OPEN, 0, s, id, p, u);
}

/* The SESSION_OPEN event carries the user's pseudonym (scope §6.3: role, pseudonymous user, reopened; F1 T2.9). */
static void test_session_open_user(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static const uint8_t user[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t p[32], role = 3;
    size_t u = 0;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ROLE, &role, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_USER_PSEUDONYM, user, 8);
    feed(c, DEVUI_T_SESSION_OPEN, 0, 1, 3, p, u);
    CHECK(f.session_opened == 1 && f.session_user_set && memcmp(f.session_user, user, 8) == 0);
    open_session(c, 2, 4); /* without the TLV: no pseudonym */
    CHECK(f.session_opened == 2 && !f.session_user_set);
    devui_conn_deinit(c);
    free(c);
}

static devui_hdr_t sent_hdr(int i)
{
    devui_hdr_t h;
    memset(&h, 0, sizeof h);
    (void)devui_hdr_decode(f.sent[i].buf, f.sent[i].len, &h);
    return h;
}

/* --- tests ------------------------------------------------------------------------------------------------------------ */

static void test_sha256_known(void)
{
    static const uint8_t abc[32] = {0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40,
                                    0xde, 0x5d, 0xae, 0x22, 0x23, 0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17,
                                    0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad};
    static const uint8_t empty[32] = {0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14, 0x9a, 0xfb, 0xf4,
                                      0xc8, 0x99, 0x6f, 0xb9, 0x24, 0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b,
                                      0x93, 0x4c, 0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55};
    static const uint8_t a200[32] = {0xc2, 0xa9, 0x08, 0xd9, 0x8f, 0x5d, 0xf9, 0x87, 0xad, 0xe4, 0x1b, 0x5f, 0xce, 0x21, 0x30, 0x67, 0xef, 0xbc, 0xc2, 0x1e, 0xf2, 0x24, 0x02, 0x12, 0xa4, 0x1e, 0x54, 0xb5, 0xe7, 0xc2, 0x8a, 0xe5};
    uint8_t out[32];
    uint8_t big[200];
    test_sha256((const uint8_t *)"abc", 3, out);
    CHECK(memcmp(out, abc, 32) == 0);
    test_sha256((const uint8_t *)"", 0, out);
    CHECK(memcmp(out, empty, 32) == 0);
    memset(big, 'a', sizeof big);
    test_sha256(big, sizeof big, out); /* crosses the two-block padding path */
    CHECK(memcmp(out, a200, 32) == 0);
}

static void test_b32(void)
{
    static const uint8_t zero[16] = {0};
    static const uint8_t ff[16] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                   0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    static const uint8_t foo[16] = {'f', 'o', 'o', 'b', 'a', 'r', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    char out[27];
    devui_b32_device_id(zero, out);
    CHECK_STREQ(out, "aaaaaaaaaaaaaaaaaaaaaaaaaa");
    devui_b32_device_id(ff, out);
    CHECK_STREQ(out, "77777777777777777777777774");
    devui_b32_device_id(foo, out); /* RFC 4648 test vector "foobar" = MZXW6YTBOI, lowercase, then zeros */
    CHECK(strncmp(out, "mzxw6ytboi", 10) == 0);
    CHECK(strlen(out) == 26);
}

static void test_handshake(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t expect_hash[32], pub[65], idhash[32];
    uint8_t transcript[1024];
    const uint8_t *payload;
    size_t plen, tlen, sig_off;
    devui_tlv_t t;
    devui_hdr_t h;

    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    c_pubkey(NULL, pub);
    test_sha256(pub, 65, idhash);
    CHECK(memcmp(c->device_id, idhash, 16) == 0);

    devui_conn_start(c, DEVUI_START_DELIBERATE); /* U[0, 2 s] */
    f.now += 2001;
    devui_conn_tick(c);
    CHECK(f.connects == 1);
    CHECK(c->state == DEVUI_CONN_CONNECTING);
    devui_conn_on_open(c);
    CHECK(c->state == DEVUI_CONN_WAIT_CHALLENGE);
    feed_challenge(c, 1);
    CHECK(c->state == DEVUI_CONN_WAIT_HELLO_ACK);
    CHECK(f.n_sent == 1);

    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_HELLO && h.session == 0 && h.id == 1);
    payload = f.sent[0].buf + DEVUI_HDR_SIZE;
    plen = f.sent[0].len - DEVUI_HDR_SIZE;
    CHECK(find_tlv(payload, plen, DEVUI_TLV_PUBKEY, &t) && t.len == 65 && memcmp(t.value, pub, 65) == 0);
    CHECK(find_tlv(payload, plen, DEVUI_TLV_CHIP, &t) && t.len == 7 && memcmp(t.value, "esp32c3", 7) == 0);
    CHECK(find_tlv(payload, plen, DEVUI_TLV_BOOT_ID, &t) && devui_get_u32(t.value) == 0xA1B2C3D4u);
    CHECK(!find_tlv(payload, plen, DEVUI_TLV_PREV_CONN_ID, &t)); /* first connection of the boot */
    /* no health callbacks: no HEAP_MIN nor STACK_SLACK (never a 0 that was not measured, scope §17) */
    CHECK(!find_tlv(payload, plen, DEVUI_TLV_HEAP_MIN, &t));
    CHECK(!find_tlv(payload, plen, DEVUI_TLV_STACK_SLACK, &t));
    /* no diagnosis callbacks: no LAST_DROP nor WIFI_RSSI (spec §6.2.1) */
    CHECK(!find_tlv(payload, plen, DEVUI_TLV_LAST_DROP, &t));
    CHECK(!find_tlv(payload, plen, DEVUI_TLV_WIFI_RSSI, &t));
    /* 1.2: the SDK handles OWNER_CHANGED and the OWNER_GEN of the HELLO_ACK (spec §13b.5, F2 T6.2) */
    CHECK(find_tlv(payload, plen, DEVUI_TLV_PROTO_VERSION, &t) && t.len == 2 && t.value[0] == 1 && t.value[1] == 2);
    /* no option of the app: OPTIONS has only the SDK's own bits, the API sessions and another device's (F3 B18, A12
     * and D2: always), the signed UNPAIR (bit 4, F3 T4.13, P75: always) and the account's preferences (bit 7, P83:
     * always) */
    CHECK(find_tlv(payload, plen, DEVUI_TLV_OPTIONS, &t) &&
          devui_get_u32(t.value) == (DEVUI_OPT_API_SESSIONS | DEVUI_OPT_DEVICE_SESSIONS | DEVUI_OPT_UNPAIR_SIGNED |
                                     DEVUI_OPT_PREFS));
    CHECK(DEVUI_OPT_UNPAIR_SIGNED == 0x10u && DEVUI_OPT_PREFS == 0x80u);
    /* SIGNATURE is the last TLV: the 67 last bytes */
    sig_off = plen - (3 + 64);
    CHECK(payload[sig_off] == DEVUI_TLV_SIGNATURE && devui_get_u16(payload + sig_off + 1) == 64);

    /* Independent transcript: context, nonce, device_id, hostname, conn_id, HELLO up to SIGNATURE (spec §6.2). */
    tlen = 0;
    memcpy(transcript, "devui.1/hello", 13);
    transcript[13] = 0;
    tlen = 14;
    memcpy(transcript + tlen, NONCE, 32);
    tlen += 32;
    memcpy(transcript + tlen, idhash, 16);
    tlen += 16;
    transcript[tlen++] = 16;
    memcpy(transcript + tlen, "gw.thingface.com", 16);
    tlen += 16;
    memcpy(transcript + tlen, CONN, 8);
    tlen += 8;
    memcpy(transcript + tlen, payload, sig_off);
    tlen += sig_off;
    test_sha256(transcript, tlen, expect_hash);
    CHECK(memcmp(f.signed_hash, expect_hash, 32) == 0);
    CHECK(memcmp(payload + sig_off + 3, expect_hash, 32) == 0);

    feed_hello_ack(c, 2, 4096, 16384);
    CHECK(c->state == DEVUI_CONN_READY);
    CHECK(c->params.owned && c->params.uplink_window == 16384);
    CHECK(f.has_store && devui_get_u32(f.store_win) == 30000); /* the server window goes to storage */

    /* the next connection cites this one in PREV_CONN_ID */
    devui_conn_on_closed(c, 0);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY);
    f.now = c->deadline;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    f.n_sent = 0;
    feed_challenge(c, 1);
    CHECK(find_tlv(f.sent[0].buf + DEVUI_HDR_SIZE, f.sent[0].len - DEVUI_HDR_SIZE, DEVUI_TLV_PREV_CONN_ID, &t) &&
          memcmp(t.value, CONN, 8) == 0);
    CHECK(find_tlv(f.sent[0].buf + DEVUI_HDR_SIZE, f.sent[0].len - DEVUI_HDR_SIZE, DEVUI_TLV_RECONNECTS, &t) &&
          devui_get_u32(t.value) == 1);
    devui_conn_deinit(c);
    free(c);
}

static void test_invalid_frame_gets_error(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    devui_hdr_t h;
    uint8_t hi[2] = {'h', 'i'};
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    f.n_sent = 0;
    feed(c, DEVUI_T_DATA, 0, 9, 3, hi, 2); /* session 9 not open */
    CHECK(f.n_sent == 1);
    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_ERROR && h.session == 9 && h.id == 3);
    CHECK(find_tlv(f.sent[0].buf + 8, f.sent[0].len - 8, DEVUI_TLV_ERROR_CODE, &t) &&
          devui_get_u16(t.value) == DEVUI_CODE_UNKNOWN_SESSION);
    CHECK(f.n_data == 0);

    /* a frame shorter than the header */
    f.n_sent = 0;
    devui_conn_on_message(c, hi, 2);
    h = sent_hdr(0);
    CHECK(f.n_sent == 1 && h.type == DEVUI_T_ERROR && h.session == 0 && h.id == 0);
    CHECK(find_tlv(f.sent[0].buf + 8, f.sent[0].len - 8, DEVUI_TLV_ERROR_CODE, &t) &&
          devui_get_u16(t.value) == DEVUI_CODE_BAD_FRAME);

    /* CHALLENGE after READY closes the connection with 4400 */
    feed_challenge(c, 10);
    CHECK(f.closes == 1 && f.last_close == DEVUI_CODE_BAD_FRAME);
    devui_conn_deinit(c);
    free(c);
}

static void test_data_ack_and_credit(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t big[1000];
    devui_tlv_t t;
    devui_hdr_t h;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 5, 3);
    CHECK(f.session_opened == 1);
    f.n_sent = 0;
    memset(big, 0x5A, sizeof big);
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 5, 4, big, 1000);
    CHECK(f.n_data == 1 && f.data_session == 5 && f.data_id == 4 && f.data_len == 256);
    CHECK(f.n_sent == 1);
    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_ACK && h.session == 5 && h.id == 4);
    /* 1000 B pending, below half the window: no CREDIT until the tick after 50 ms */
    devui_conn_tick(c);
    CHECK(f.n_sent == 1);
    f.now += DEVUI_CREDIT_FLUSH_MS;
    devui_conn_tick(c);
    CHECK(f.n_sent == 2);
    h = sent_hdr(1);
    CHECK(h.type == DEVUI_T_CREDIT && h.session == 5 && h.id == 0);
    CHECK(find_tlv(f.sent[1].buf + 8, f.sent[1].len - 8, DEVUI_TLV_CREDIT_BYTES, &t) &&
          devui_get_u32(t.value) == 1000);
    /* half the window (2048 B) at once: CREDIT right away, on the third 1000 B message */
    feed(c, DEVUI_T_DATA, 0, 5, 5, big, 1000);
    feed(c, DEVUI_T_DATA, 0, 5, 6, big, 1000);
    CHECK(f.n_sent == 2);
    feed(c, DEVUI_T_DATA, 0, 5, 7, big, 1000);
    CHECK(f.n_sent == 3);
    CHECK(find_tlv(f.sent[2].buf + 8, f.sent[2].len - 8, DEVUI_TLV_CREDIT_BYTES, &t) &&
          devui_get_u32(t.value) == 3000);
    devui_conn_deinit(c);
    free(c);
}

/* The room of every DATA frame comes back, whatever becomes of it: a piece kept for reassembly, and a frame refused
 * for its session (4404), are credited too, or the cloud's window for the session would shrink for good (spec §8). */
static void feed_clock(devui_conn_t *c, uint32_t gw)
{
    uint8_t p[8], v[4];
    size_t u = 0;
    devui_put_u32(v, gw);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_GW_CLOCK_MS, v, 4);
    feed(c, DEVUI_T_CLOCK, 0, 0, 0, p, u);
}

static int count_errors(uint16_t code, uint16_t session, uint32_t id)
{
    int i, n = 0;
    devui_tlv_t t;
    for (i = 0; i < f.n_sent; i++) {
        devui_hdr_t h = sent_hdr(i);
        if (h.type == DEVUI_T_ERROR && h.session == session && h.id == id &&
            find_tlv(f.sent[i].buf + 8, f.sent[i].len - 8, DEVUI_TLV_ERROR_CODE, &t) && devui_get_u16(t.value) == code) {
            n++;
        }
    }
    return n;
}

static void test_too_old_dropped_with_4408(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t m[4] = {1, 2, 3, 4};
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 5, 3);
    f.n_sent = 0;
    feed(c, DEVUI_T_DATA, 0, 5, 4, m, 4); /* no mark yet: delivered as before */
    CHECK(f.n_data == 1);
    feed_clock(c, 50000); /* the gateway's 50 s, read now: the smallest offset so far */
    f.now += 3000;
    feed_clock(c, 50500); /* read 2.5 s late (a stall): the offset must not move up */
    feed(c, DEVUI_T_DATA, 0, 5, 5, m, 4); /* left after 50.5 s; gateway now ~53 s: 2.5 s old */
    CHECK(f.n_data == 2);
    f.now += (uint64_t)DEVUI_TTL_MS; /* no new mark: whatever comes now waited more than the TTL */
    feed(c, DEVUI_T_DATA, DEVUI_F_MORE, 5, 6, m, 4);
    feed(c, DEVUI_T_DATA, DEVUI_F_MORE, 5, 6, m, 4);
    feed(c, DEVUI_T_DATA, 0, 5, 6, m, 4);
    CHECK(f.n_data == 2);
    CHECK(count_errors(DEVUI_CODE_EXPIRED, 5, 6) == 1); /* once per message, never for each piece */
    /* control: a fresh mark, and the next message is delivered */
    feed_clock(c, 50500 + 3000 + DEVUI_TTL_MS);
    feed(c, DEVUI_T_DATA, 0, 5, 7, m, 4);
    CHECK(f.n_data == 3);
    CHECK(count_errors(DEVUI_CODE_EXPIRED, 5, 7) == 0);
    devui_conn_deinit(c);
    free(c);
}

static void test_window_must_fit_a_frame(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    cfg.session_window = cfg.max_rx_frame - DEVUI_HDR_SIZE - 1; /* a frame it accepts would never fit */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_ERR);
    cfg.session_window = DEVUI_MIN_FRAME_COST - 1;
    cfg.max_rx_frame = 16;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_ERR);
    setup(); /* control: the usual config is accepted */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_deinit(c);
    free(c);
}

/* A message the app may send has to fit in the send queue with its header: 4096 B never would (F1 T2.1). */
static void test_largest_message_fits_the_queue(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t msg[DEVUI_CONN_TXQ];
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(c->cfg.max_tx_msg == DEVUI_CONN_TXQ - DEVUI_CONN_TXQ_HDR);
    to_ready(c, 4096, 16384);
    open_session(c, 1, 3);
    CHECK(devui_conn_send(c, 1, 0, msg, DEVUI_CONN_TXQ - DEVUI_CONN_TXQ_HDR + 1) == DEVUI_ERR_TOO_LARGE);
    CHECK(devui_conn_send(c, 1, 0, msg, DEVUI_CONN_TXQ - DEVUI_CONN_TXQ_HDR) == DEVUI_OK);
    devui_conn_deinit(c);
    free(c);
}

static bool hello_tlv(uint8_t type, devui_tlv_t *t)
{
    return find_tlv(f.sent[0].buf + DEVUI_HDR_SIZE, f.sent[0].len - DEVUI_HDR_SIZE, type, t);
}

/* F1 T2.8: HEAP_MIN and STACK_SLACK in every HELLO, read at that moment; an unmeasured value is left out. */
static void test_hello_health(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    setup();
    cfg.heap_min = h_heap;
    cfg.stack_slack = h_stack;
    health_heap = 123456u;
    health_stack = 2345u;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    CHECK(f.n_sent == 1);
    CHECK(hello_tlv(DEVUI_TLV_HEAP_MIN, &t) && t.len == 4 && devui_get_u32(t.value) == 123456u);
    CHECK(hello_tlv(DEVUI_TLV_STACK_SLACK, &t) && t.len == 4 && devui_get_u32(t.value) == 2345u);
    /* the next HELLO reads them again: 16 KB less heap shows there (the control of T2.8 on the board) */
    feed_hello_ack(c, 2, 4096, 16384);
    devui_conn_on_closed(c, 0);
    health_heap = 123456u - 16384u;
    health_stack = DEVUI_HEALTH_UNKNOWN;
    f.now = c->deadline;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    f.n_sent = 0;
    feed_challenge(c, 1);
    CHECK(f.n_sent == 1);
    CHECK(hello_tlv(DEVUI_TLV_HEAP_MIN, &t) && devui_get_u32(t.value) == 123456u - 16384u);
    CHECK(!hello_tlv(DEVUI_TLV_STACK_SLACK, &t)); /* not measured: absent */
    /* and the other way round */
    feed_hello_ack(c, 2, 4096, 16384);
    devui_conn_on_closed(c, 0);
    health_heap = DEVUI_HEALTH_UNKNOWN;
    health_stack = 2000u;
    f.now = c->deadline;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    f.n_sent = 0;
    feed_challenge(c, 1);
    CHECK(f.n_sent == 1);
    CHECK(!hello_tlv(DEVUI_TLV_HEAP_MIN, &t));
    CHECK(hello_tlv(DEVUI_TLV_STACK_SLACK, &t) && devui_get_u32(t.value) == 2000u);
    devui_conn_deinit(c);
    free(c);
}

/* The diagnosis of 21/10 (spec §6.2.1, P61): the port's last drop and RSSI in every HELLO, read at that moment, before
 * the SIGNATURE (so signed); none for the first connection of the boot is reason 0; a value the port does not know is
 * left out. */
static void test_hello_diagnosis(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    size_t plen;
    setup();
    cfg.last_drop = h_last_drop;
    cfg.wifi_rssi = h_wifi_rssi;
    diag_drop_known = true, diag_reason = 0, diag_code = 0; /* the first of the boot: none */
    diag_rssi_known = true, diag_rssi = -71;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    CHECK(f.n_sent == 1);
    CHECK(hello_tlv(DEVUI_TLV_LAST_DROP, &t) && t.len == 3 && t.value[0] == 0 && devui_get_u16(t.value + 1) == 0);
    CHECK(hello_tlv(DEVUI_TLV_WIFI_RSSI, &t) && t.len == 1 && (int8_t)t.value[0] == -71 && t.value[0] == 0xB9u);
    /* both come before the SIGNATURE, the last 67 bytes, so the transcript covers them */
    plen = f.sent[0].len - DEVUI_HDR_SIZE;
    CHECK(hello_tlv(DEVUI_TLV_WIFI_RSSI, &t) &&
          (size_t)(t.value - (f.sent[0].buf + DEVUI_HDR_SIZE)) + t.len <= plen - (3 + 64));
    /* the next HELLO reads them again: the cloud closed with 1012 (reason 2), and the signal moved */
    feed_hello_ack(c, 2, 4096, 16384);
    devui_conn_on_closed(c, 0);
    diag_reason = 2, diag_code = 1012;
    diag_rssi = -90;
    f.now = c->deadline;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    f.n_sent = 0;
    feed_challenge(c, 1);
    CHECK(f.n_sent == 1);
    CHECK(hello_tlv(DEVUI_TLV_LAST_DROP, &t) && t.value[0] == 2 && devui_get_u16(t.value + 1) == 1012u);
    /* the code little-endian on the wire, as the cloud reads it (1012 = 0x03F4), not just as the core's own reader */
    CHECK(hello_tlv(DEVUI_TLV_LAST_DROP, &t) && t.value[1] == 0xF4u && t.value[2] == 0x03u);
    CHECK(hello_tlv(DEVUI_TLV_WIFI_RSSI, &t) && (int8_t)t.value[0] == -90);
    /* what the port does not know is absent, never a 0 */
    feed_hello_ack(c, 2, 4096, 16384);
    devui_conn_on_closed(c, 0);
    diag_drop_known = false;
    diag_rssi_known = false;
    f.now = c->deadline;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    f.n_sent = 0;
    feed_challenge(c, 1);
    CHECK(f.n_sent == 1);
    CHECK(!hello_tlv(DEVUI_TLV_LAST_DROP, &t));
    CHECK(!hello_tlv(DEVUI_TLV_WIFI_RSSI, &t));
    devui_conn_deinit(c);
    free(c);
}

static void feed_u32_tlv(devui_conn_t *c, uint8_t type, uint32_t id, uint8_t tlv, uint32_t v)
{
    uint8_t p[16], b4[4];
    size_t u = 0;
    devui_put_u32(b4, v);
    (void)devui_tlv_put(p, sizeof p, &u, tlv, b4, 4);
    feed(c, type, 0, 0, id, p, u);
}

static void test_credit_above_in_flight_and_caps(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t msg[1000];
    memset(msg, 7, sizeof msg);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 1000);
    open_session(c, 1, 3);
    f.n_sent = 0;
    CHECK(devui_conn_send(c, 1, 0, msg, 100) == DEVUI_OK); /* 100 in flight */
    feed_u32_tlv(c, DEVUI_T_CREDIT, 0, DEVUI_TLV_CREDIT_BYTES, 60);
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 0) == 0); /* 40 left in flight */
    feed_u32_tlv(c, DEVUI_T_CREDIT, 0, DEVUI_TLV_CREDIT_BYTES, 60);
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 0) == 1); /* more than is in flight: 4400, and ignored */
    f.n_sent = 0;
    CHECK(devui_conn_send(c, 1, 0, msg, 961) == DEVUI_OK); /* the window did not grow: 40 + 961 waits */
    CHECK(f.n_sent == 0);
    /* the waits a server asks for are capped at 10 min (scope §6.9) */
    {
        uint8_t p[16], b2[2], b4[4];
        size_t u = 0;
        devui_put_u16(b2, DEVUI_CODE_QUOTA);
        devui_put_u32(b4, 3600000u);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ERROR_CODE, b2, 2);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_RETRY_AFTER_MS, b4, 4);
        feed(c, DEVUI_T_ERROR, 0, 0, 0, p, u);
        CHECK(c->retry_after_ms == DEVUI_BACKOFF_CEIL_MAX_MS);
    }
    feed_u32_tlv(c, DEVUI_T_GOAWAY, 9, DEVUI_TLV_RECONNECT_WITHIN_MS, 3600000u); /* the cloud's next id */
    CHECK(c->goaway_at != 0 && c->goaway_at <= f.now + DEVUI_BACKOFF_CEIL_MAX_MS);
    devui_conn_deinit(c);
    free(c);
}

static int tx_ready_calls;
static void e_tx_ready(void *ctx)
{
    (void)ctx;
    tx_ready_calls++;
}

static void test_send_queue_and_quota(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t msg[1000];
    int i, n_ok = 0, full = 0;
    uint32_t last_id = 0;
    memset(msg, 9, sizeof msg);
    setup();
    ev.tx_ready = e_tx_ready;
    tx_ready_calls = 0;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 1000); /* 1000 B of uplink window */
    open_session(c, 1, 3);
    f.n_sent = 0;
    /* 1000 B go at once, then the queue (4096 B, 10 B of header each) takes the rest until it is full */
    for (i = 0; i < 12; i++) {
        int rc = devui_conn_send(c, 1, 0, msg, 500);
        n_ok += rc == DEVUI_OK;
        full += rc == DEVUI_ERR_QUEUE_FULL;
    }
    CHECK(f.n_sent == 2 && n_ok == 10 && full == 2); /* 2 out, 8 waiting (8 x 510 B of 4096), 2 refused */
    CHECK(tx_ready_calls == 0);
    /* a control frame goes out while they wait: the waiting DATA still take higher ids when they leave (§3.3) */
    feed_u32_tlv(c, DEVUI_T_CREDIT, 0, DEVUI_TLV_CREDIT_BYTES, 1000);
    for (i = 0; i < f.n_sent; i++) {
        devui_hdr_t h = sent_hdr(i);
        if (h.type == DEVUI_T_DATA) {
            CHECK(h.id > last_id);
            last_id = h.id;
        }
    }
    CHECK(f.n_sent == 4 && tx_ready_calls == 0); /* 6 waiting, more than half of the queue */
    feed_u32_tlv(c, DEVUI_T_CREDIT, 0, DEVUI_TLV_CREDIT_BYTES, 1000);
    CHECK(f.n_sent == 6);
    CHECK(tx_ready_calls == 1); /* 4 waiting: room again, and the app is told once */
    feed_u32_tlv(c, DEVUI_T_CREDIT, 0, DEVUI_TLV_CREDIT_BYTES, 1000);
    feed_u32_tlv(c, DEVUI_T_CREDIT, 0, DEVUI_TLV_CREDIT_BYTES, 1000);
    CHECK(f.n_sent == 10 && c->txq_len == 0 && tx_ready_calls == 1);
    /* in order: a small message never jumps ahead of a big one that waits, even when it alone would fit */
    feed_u32_tlv(c, DEVUI_T_CREDIT, 0, DEVUI_TLV_CREDIT_BYTES, 1000); /* the last two of the burst come back */
    f.n_sent = 0;
    CHECK(devui_conn_send(c, 1, 0, msg, 900) == DEVUI_OK && f.n_sent == 1); /* 900 in flight */
    CHECK(devui_conn_send(c, 1, 0, msg, 500) == DEVUI_OK && f.n_sent == 1); /* waits: 900 + 500 > 1000 */
    CHECK(devui_conn_send(c, 1, 0, msg, 50) == DEVUI_OK && f.n_sent == 1);  /* 900 + 50 would fit: it waits too */
    feed_u32_tlv(c, DEVUI_T_CREDIT, 0, DEVUI_TLV_CREDIT_BYTES, 900);
    CHECK(f.n_sent == 3 && f.sent[1].len == 8 + 500 && f.sent[2].len == 8 + 50);
    feed_u32_tlv(c, DEVUI_T_CREDIT, 0, DEVUI_TLV_CREDIT_BYTES, 550);
    /* quota of 3 messages per second (PARAMS): the 4th in the same second is refused here, and passes a second later */
    {
        uint8_t p[8], b2[2];
        size_t u = 0;
        devui_put_u16(b2, 3);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_QUOTA_MSGS_PER_S, b2, 2);
        feed(c, DEVUI_T_PARAMS, 0, 0, 9, p, u);
    }
    for (i = 0; i < 3; i++) {
        CHECK(devui_conn_send(c, 1, 0, msg, 10) == DEVUI_OK);
    }
    CHECK(devui_conn_send(c, 1, 0, msg, 10) == DEVUI_ERR_QUOTA);
    f.now += 1000;
    CHECK(devui_conn_send(c, 1, 0, msg, 10) == DEVUI_OK);
    /* control: with the quota in the port, the core does not count it */
    c->cfg.quota_in_port = true;
    for (i = 0; i < 5; i++) {
        CHECK(devui_conn_send(c, 1, 0, msg, 10) == DEVUI_OK);
    }
    devui_conn_deinit(c);
    free(c);
}

static void test_quota_bucket(void)
{
    devui_quota_t q;
    int i, ok = 0;
    devui_quota_init(&q);
    CHECK(devui_quota_take(&q, 0, 100000)); /* no quota: anything */
    devui_quota_set(&q, 0, 1000);           /* 1000 B/s */
    CHECK(devui_quota_take(&q, 1000, 600));
    CHECK(!devui_quota_take(&q, 1000, 600)); /* 400 left */
    CHECK(devui_quota_take(&q, 1200, 600));  /* 200 ms gave 200 more */
    CHECK(!devui_quota_take(&q, 1200, 1001)); /* above a whole second: never */
    devui_quota_set(&q, 10, 0);
    for (i = 0; i < 20; i++) {
        ok += devui_quota_take(&q, 5000, 1);
    }
    CHECK(ok == 10); /* a burst of one second, then the rate */
}

static void test_credit_for_every_data_frame(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t big[1000];
    devui_tlv_t t;
    devui_hdr_t h;
    uint32_t to5 = 0;
    int i;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 5, 3);
    f.n_sent = 0;
    memset(big, 0x5A, sizeof big);
    feed(c, DEVUI_T_DATA, DEVUI_F_MORE, 5, 4, big, 600); /* a piece: kept, nothing delivered */
    CHECK(f.n_data == 0);
    feed(c, DEVUI_T_DATA, 0, 5, 7, big, 400); /* another id in the middle of it: replaces the partial (P31) */
    CHECK(f.n_data == 1);
    feed(c, DEVUI_T_DATA, 0, 5, 8, big, 5); /* a small frame gives back the minimum cost (P29) */
    f.now += DEVUI_CREDIT_FLUSH_MS;
    devui_conn_tick(c);
    for (i = 0; i < f.n_sent; i++) {
        h = sent_hdr(i);
        if (h.type == DEVUI_T_CREDIT && h.session == 5 &&
            find_tlv(f.sent[i].buf + 8, f.sent[i].len - 8, DEVUI_TLV_CREDIT_BYTES, &t)) {
            to5 += devui_get_u32(t.value);
        }
    }
    CHECK(to5 == 1000 + DEVUI_MIN_FRAME_COST); /* every frame, delivered or not; 5 B cost 64 */
    devui_conn_deinit(c);
    free(c);
}

static void test_send_pieces_and_uplink_credit(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t msg[20];
    uint8_t cr[8];
    size_t u = 0;
    int i;
    devui_hdr_t h;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_send(c, 0, 0, msg, 1) == DEVUI_ERR_STATE); /* not READY */
    to_ready(c, 16, 30); /* 8 B of payload per frame; 30 B of uplink window */
    open_session(c, 1, 3);
    for (i = 0; i < 20; i++) {
        msg[i] = (uint8_t)i;
    }
    f.n_sent = 0;
    CHECK(devui_conn_send(c, 0, DEVUI_F_TEXT | DEVUI_F_REQUEST, msg, 20) == DEVUI_OK);
    CHECK(f.n_sent == 3);
    for (i = 0; i < 3; i++) {
        h = sent_hdr(i);
        CHECK(h.type == DEVUI_T_DATA && h.session == 0 && h.id == 2); /* HELLO took id 1 */
        CHECK(h.flags == (uint8_t)(DEVUI_F_TEXT | (i < 2 ? DEVUI_F_MORE : 0))); /* REQUEST is not for the device */
    }
    CHECK(f.sent[2].len == 8 + 4 && f.sent[2].buf[8] == 16);
    f.n_sent = 0;
    CHECK(devui_conn_send(c, 1, 0, msg, 20) == DEVUI_OK); /* 20 + 20 > 30: it waits in the queue (F1 T2.1) */
    CHECK(f.n_sent == 0);
    CHECK(devui_conn_send(c, 7, 0, msg, 1) == DEVUI_ERR_STATE);      /* session 7 not open */
    CHECK(devui_conn_send(c, 1, 0, msg, 31) == DEVUI_ERR_TOO_LARGE); /* bigger than the whole window */
    {
        uint8_t b4[4];
        devui_put_u32(b4, 20);
        (void)devui_tlv_put(cr, sizeof cr, &u, DEVUI_TLV_CREDIT_BYTES, b4, 4);
    }
    feed(c, DEVUI_T_CREDIT, 0, 0, 0, cr, u); /* the waiting message goes out, with the next id */
    h = sent_hdr(0);
    CHECK(f.n_sent == 3 && h.id == 3 && h.session == 1);
    /* reply: the request's id, REPLY flag, no new id */
    f.n_sent = 0;
    feed(c, DEVUI_T_CREDIT, 0, 0, 0, cr, u);
    CHECK(devui_conn_reply(c, c->conn_seq, 1, 77, 0, msg, 2) == DEVUI_OK);
    h = sent_hdr(0);
    CHECK(h.id == 77 && h.flags == DEVUI_F_REPLY && h.session == 1);
    CHECK(devui_conn_reply(c, c->conn_seq, 0, 77, 0, msg, 2) == DEVUI_ERR_STATE);
    f.n_sent = 0;
    CHECK(devui_conn_send(c, 1, 0, msg, 1) == DEVUI_OK);
    CHECK(sent_hdr(0).id == 4);
    devui_conn_deinit(c);
    free(c);
}

/* The answer that only read (P91, spec §3.1): READ_ONLY goes in every piece of a reply, whole, in pieces and held for
 * the credit, never in the reply that did not ask for it, and never in a send, whatever its flags. */
static void test_reply_read_only(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static const uint8_t msg[20] = {0};
    uint8_t cr[8], b4[4];
    size_t u = 0;
    int i;
    setup();
    CHECK(DEVUI_F_READ_ONLY == 0x80);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 16, 30); /* 8 B of payload per frame; 30 B of uplink window */
    open_session(c, 1, 3);
    f.n_sent = 0;
    CHECK(devui_conn_reply(c, c->conn_seq, 1, 77, DEVUI_F_TEXT | DEVUI_F_READ_ONLY, msg, 2) == DEVUI_OK);
    CHECK(f.n_sent == 1 && sent_hdr(0).id == 77 && sent_hdr(0).flags == 0xC4);
    f.n_sent = 0;
    CHECK(devui_conn_reply(c, c->conn_seq, 1, 78, DEVUI_F_READ_ONLY, msg, 20) == DEVUI_OK);
    CHECK(f.n_sent == 3);
    for (i = 0; i < 3; i++) {
        CHECK(sent_hdr(i).id == 78 && sent_hdr(i).flags == (uint8_t)(0xC0 | (i < 2 ? DEVUI_F_MORE : 0)));
    }
    /* no credit for these: they wait, and each goes out with its own flags */
    f.n_sent = 0;
    CHECK(devui_conn_reply(c, c->conn_seq, 1, 79, DEVUI_F_READ_ONLY, msg, 12) == DEVUI_OK);
    CHECK(devui_conn_reply(c, c->conn_seq, 1, 80, 0, msg, 2) == DEVUI_OK && f.n_sent == 0);
    devui_put_u32(b4, 22);
    (void)devui_tlv_put(cr, sizeof cr, &u, DEVUI_TLV_CREDIT_BYTES, b4, 4);
    feed(c, DEVUI_T_CREDIT, 0, 0, 0, cr, u);
    CHECK(f.n_sent == 3 && sent_hdr(0).flags == 0xC1 && sent_hdr(1).flags == 0xC0 && sent_hdr(1).id == 79);
    CHECK(sent_hdr(2).id == 80 && sent_hdr(2).flags == DEVUI_F_REPLY);
    u = 0;
    devui_put_u32(b4, 14);
    (void)devui_tlv_put(cr, sizeof cr, &u, DEVUI_TLV_CREDIT_BYTES, b4, 4);
    feed(c, DEVUI_T_CREDIT, 0, 0, 0, cr, u);
    /* refused by the transport in the middle: the rest goes out later with the mark too */
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 16; /* one frame */
    CHECK(devui_conn_reply(c, c->conn_seq, 1, 82, DEVUI_F_READ_ONLY, msg, 20) == DEVUI_OK && f.n_sent == 1);
    f.room = 1000;
    devui_conn_tick(c);
    CHECK(f.n_sent == 3);
    for (i = 0; i < 3; i++) {
        CHECK(sent_hdr(i).id == 82 && sent_hdr(i).flags == (uint8_t)(0xC0 | (i < 2 ? DEVUI_F_MORE : 0)));
    }
    f.again_on = 0;
    /* only TEXT and READ_ONLY pass in a reply, and in a send READ_ONLY never does, to one session nor to all */
    u = 0;
    devui_put_u32(b4, 20);
    (void)devui_tlv_put(cr, sizeof cr, &u, DEVUI_TLV_CREDIT_BYTES, b4, 4);
    feed(c, DEVUI_T_CREDIT, 0, 0, 0, cr, u);
    f.n_sent = 0;
    CHECK(devui_conn_reply(c, c->conn_seq, 1, 81, 0xFF, msg, 2) == DEVUI_OK && sent_hdr(0).flags == 0xC4);
    CHECK(devui_conn_send(c, 1, DEVUI_F_TEXT | DEVUI_F_READ_ONLY, msg, 2) == DEVUI_OK);
    CHECK(devui_conn_send(c, 0, DEVUI_F_STATE | DEVUI_F_READ_ONLY, msg, 2) == DEVUI_OK);
    CHECK(f.n_sent == 3 && sent_hdr(1).flags == DEVUI_F_TEXT && sent_hdr(2).flags == DEVUI_F_STATE);
    devui_conn_deinit(c);
    free(c);
}

/* A request is answered only on the connection it came on (decision of 16/10, F1 T3.5): the cloud's ids are per
 * connection, so the reply of a request of the connection that ended, sent on the next one, would answer another
 * request there. The data callback reads the connection's number, the reply carries it, and the core refuses (nothing
 * on the wire) a number that is not the connection up now. */
static devui_conn_t *data_c;
static uint32_t data_conn;
static void e_data_conn(void *ctx, uint16_t s, uint32_t id, uint8_t flags, const uint8_t *d, size_t n)
{
    e_data(ctx, s, id, flags, d, n);
    data_conn = data_c->conn_seq;
}

static void reconnect_ready(devui_conn_t *c)
{
    if (f.now < c->deadline) {
        f.now = c->deadline;
    }
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    feed_hello_ack(c, 2, 4096, 16384);
}

static void test_reply_only_on_its_connection(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static const uint8_t msg[2] = {'o', 'k'};
    uint32_t first;
    devui_hdr_t h;
    setup();
    ev.data = e_data_conn;
    data_c = c;
    data_conn = 0;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(c->conn_seq == 0);
    to_ready(c, 4096, 16384);
    open_session(c, 1, 3);
    feed(c, DEVUI_T_DATA, DEVUI_F_REQUEST, 1, 5, msg, 2);
    CHECK(f.n_data == 1 && f.data_id == 5 && data_conn == 1);
    first = data_conn;
    /* the connection it came on: the reply goes, with the request's id */
    f.n_sent = 0;
    CHECK(devui_conn_reply(c, first, 1, 5, 0, msg, 2) == DEVUI_OK);
    h = sent_hdr(0);
    CHECK(f.n_sent == 1 && h.type == DEVUI_T_DATA && h.id == 5 && h.flags == DEVUI_F_REPLY && h.session == 1);
    /* the connection ended: its requests are over, also before the next one opens */
    devui_conn_on_closed(c, 0);
    f.n_sent = 0;
    CHECK(devui_conn_reply(c, first, 1, 5, 0, msg, 2) == DEVUI_ERR_STALE);
    /* the next connection: the same tab, and a request of the same id, which the old reply would answer */
    reconnect_ready(c);
    CHECK(c->state == DEVUI_CONN_READY && c->conn_seq == 2);
    open_session(c, 1, 3);
    feed(c, DEVUI_T_DATA, DEVUI_F_REQUEST, 1, 5, msg, 2);
    CHECK(f.n_data == 2 && data_conn == 2);
    f.n_sent = 0;
    CHECK(devui_conn_reply(c, first, 1, 5, 0, msg, 2) == DEVUI_ERR_STALE);
    CHECK(devui_conn_reply(c, 0, 1, 5, 0, msg, 2) == DEVUI_ERR_STALE); /* 0 is never a connection */
    CHECK(f.n_sent == 0); /* nothing on the wire */
    CHECK(devui_conn_reply(c, data_conn, 1, 5, 0, msg, 2) == DEVUI_OK && f.n_sent == 1);
    /* a new init (devui_stop and devui_start) numbers on from the last connection, so the request of before never
     * matches the first connection after it */
    devui_conn_deinit(c);
    cfg.conn_seq_base = c->conn_seq;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(c->conn_seq == 2);
    devui_conn_start(c, DEVUI_START_DELIBERATE); /* the stored window may set the first attempt anywhere in it */
    reconnect_ready(c);
    CHECK(c->state == DEVUI_CONN_READY && c->conn_seq == 3);
    open_session(c, 1, 3);
    f.n_sent = 0;
    CHECK(devui_conn_reply(c, 2, 1, 5, 0, msg, 2) == DEVUI_ERR_STALE && f.n_sent == 0);
    /* the count skips 0 when it wraps */
    devui_conn_deinit(c);
    cfg.conn_seq_base = 0xFFFFFFFFu;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    reconnect_ready(c);
    CHECK(c->state == DEVUI_CONN_READY && c->conn_seq == 1);
    devui_conn_deinit(c);
    free(c);
}

static void test_goaway_and_timeout(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t p[8];
    size_t u = 0;
    uint8_t w[4];
    uint64_t at;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    devui_put_u32(w, 10000);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_RECONNECT_WITHIN_MS, w, 4);
    feed(c, DEVUI_T_GOAWAY, 0, 0, 3, p, u);
    at = c->goaway_at;
    CHECK(at >= f.now && at <= f.now + 10000);
    /* the server closes with 1012 before the drawn instant: reconnect at that instant anyway (P15) */
    devui_conn_on_closed(c, DEVUI_CODE_RESTARTING);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY && c->deadline == at);

    /* handshake timeout: CHALLENGE never comes */
    f.now = c->deadline;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    f.closes = 0;
    f.now += DEVUI_HANDSHAKE_TIMEOUT_MS - 1;
    devui_conn_tick(c);
    CHECK(f.closes == 0);
    f.now += 1;
    devui_conn_tick(c);
    devui_conn_tick(c);
    CHECK(f.closes == 1); /* once */
    devui_conn_on_closed(c, 0);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY);
    CHECK(c->deadline >= f.now + DEVUI_BACKOFF_FLOOR_MS); /* a failure: at least the floor */

    /* clone: 4409 waits 10 min, and only it tells the port (DEVUI_EV_DUPLICATE, decision 29 of 25/10): the closes
     * above (a GOAWAY's 1012, a handshake timeout) told nothing */
    CHECK(f.replaced == 0);
    f.now = c->deadline;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    feed_hello_ack(c, 2, 4096, 16384);
    CHECK(c->state == DEVUI_CONN_READY);
    devui_conn_on_closed(c, DEVUI_CODE_REPLACED);
    CHECK(c->deadline == f.now + 600000u);
    CHECK(f.replaced == 1);
    /* after the state(WAIT_RETRY) of that close, so the port's OFFLINE (told on that state) comes first */
    CHECK(f.replaced_n_states >= 1 && f.states[f.replaced_n_states - 1] == DEVUI_CONN_WAIT_RETRY);
    CHECK(f.replaced_n_states == f.n_states);
    /* a 4409 in the handshake (before READY: no OFFLINE in the ports) waits and tells the same */
    f.now = c->deadline;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    devui_conn_on_closed(c, DEVUI_CODE_REPLACED);
    CHECK(c->deadline == f.now + 600000u);
    CHECK(f.replaced == 2);
    /* any other close of the cloud tells nothing */
    f.now = c->deadline;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    feed_hello_ack(c, 2, 4096, 16384);
    devui_conn_on_closed(c, DEVUI_CODE_RESTARTING);
    CHECK(f.replaced == 2);

    /* stop: no more retries */
    devui_conn_stop(c);
    f.now += 1000000;
    f.connects = 0;
    devui_conn_tick(c);
    CHECK(f.connects == 0);
    devui_conn_deinit(c);
    free(c);
}

static void test_limbo(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t p[8];
    size_t u = 0;
    uint8_t zero = 0;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &zero, 1);
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    CHECK(c->state == DEVUI_CONN_READY && !c->params.owned && c->params.effective_sessions == 0);
    f.n_sent = 0;
    open_session(c, 1, 3); /* no session in the limbo: SESSION_CLOSE 4429 */
    CHECK(f.session_opened == 0 && f.n_sent == 1 && sent_hdr(0).type == DEVUI_T_SESSION_CLOSE);
    devui_conn_deinit(c);
    free(c);
}

/* Found by the fuzzer (T1.6): a PARAMS ending in a zero-length OWNED, a TLV that PARAMS does not allow, so the receiver
 * never checked its size; reading it went one byte past the frame. Under ASan this test aborted before the fix. */
static void test_regression_params_foreign_tlv(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t p[16];
    size_t u = 0;
    uint8_t b2[2];
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    devui_put_u16(b2, 60);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_PING_INTERVAL_S, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, NULL, 0);
    /* an unknown TLV of type 0 right after it: reading the empty OWNED would read this 0, so the test sees the read
     * without AddressSanitizer too (on MSVC the byte past the frame is the debug heap's 0xFD, which reads as owned) */
    (void)devui_tlv_put(p, sizeof p, &u, 0x00, NULL, 0);
    feed(c, DEVUI_T_PARAMS, 0, 0, 3, p, u);
    CHECK(c->params.ping_interval_s == 60);
    CHECK(c->params.owned); /* the foreign OWNED is ignored, not read */
    devui_conn_deinit(c);
    free(c);
}

/* F1 T1.2 (P7): frames of the reserved types (0x61-0x62: STATE and NOTIFY, D21; OWNER_CHANGED, 0x63, and TRUST_ORDER,
 * 0x64, are the 1.2's since F2 T6.2 and T10.3, and AUDIT, 0x60, goes only up since F3 T2.1) reach a connected device in
 * the middle of the traffic: each is ignored, with no ERROR and no close, and the session goes on. A device in the
 * field must survive the types a later version adds. */
static void test_reserved_types_ignored(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t hi[2] = {'h', 'i'};
    uint32_t id = 4;
    unsigned t;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 1, 3);
    f.n_sent = 0;
    for (t = 0x61u; t <= 0x62u; t++) {
        feed(c, (uint8_t)t, 0, (uint16_t)(t == 0x61u ? 1u : 0u), id++, hi, 2);
    }
    CHECK(f.n_sent == 0); /* no ERROR */
    CHECK(f.closes == 0);
    CHECK(c->state == DEVUI_CONN_READY);
    feed(c, DEVUI_T_DATA, 0, 1, id, hi, 2);
    CHECK(f.n_data == 1 && f.data_session == 1 && f.data_id == id);
    devui_conn_deinit(c);
    free(c);
}

/* --- business events (F3 T2.1, spec §13c, P64) ------------------------------------------------------------------- */

/* A HELLO_ACK with an owner (or not) and, when burst is not 0, the AUDIT_QUOTA of a cloud that takes AUDIT. */
static void connect_audit(devui_conn_t *c, bool owned, uint16_t burst, uint16_t per_h)
{
    uint8_t p[32], q[4];
    size_t u = 0;
    uint8_t o = (uint8_t)(owned ? 1u : 0u);
    if (c->state == DEVUI_CONN_STOPPED) {
        devui_conn_start(c, DEVUI_START_DELIBERATE);
    }
    if (f.now < c->deadline) {
        f.now = c->deadline;
    }
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &o, 1);
    if (burst != 0u) {
        devui_put_u16(q, burst);
        devui_put_u16(q + 2, per_h);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_AUDIT_QUOTA, q, 4);
    }
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
}

static int audit_str(devui_conn_t *c, const char *s, uint64_t device_ms)
{
    return devui_conn_audit(c, s, strlen(s), device_ms);
}

/* The text rule shared by the receiver and devui_conn_audit (§13c): 1 to 128 B of UTF-8 with no control character. */
static void test_audit_text_rule(void)
{
    uint8_t big[129];
    memset(big, 'a', sizeof big);
    CHECK(devui_audit_text_ok((const uint8_t *)"abriu o port\xc3\xa3o", 15));
    CHECK(devui_audit_text_ok((const uint8_t *)"porta \xf0\x9f\x9a\xaa", 10)); /* U+1F6AA, 4 bytes */
    CHECK(devui_audit_text_ok(big, 128));
    CHECK(!devui_audit_text_ok(big, 129));
    CHECK(!devui_audit_text_ok(big, 0));
    CHECK(!devui_audit_text_ok(NULL, 1));
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\nb", 3));
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\tb", 3));
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\x7f", 2));
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xc2\x85", 3));     /* U+0085, a C1 control */
    CHECK(devui_audit_text_ok((const uint8_t *)"a\xc2\xa0", 3));      /* U+00A0, the first after C1 */
    CHECK(!devui_audit_text_ok((const uint8_t *)"port\xc3", 5));       /* cut in the middle */
    CHECK(!devui_audit_text_ok((const uint8_t *)"\xc0\xaf", 2));      /* overlong '/' */
    CHECK(!devui_audit_text_ok((const uint8_t *)"\xe0\x80\xaf", 3));  /* overlong in 3 bytes */
    CHECK(!devui_audit_text_ok((const uint8_t *)"\xed\xa0\x80", 3));  /* a surrogate */
    CHECK(!devui_audit_text_ok((const uint8_t *)"\xf4\x90\x80\x80", 4)); /* above U+10FFFF */
    CHECK(!devui_audit_text_ok((const uint8_t *)"\x80", 1));          /* a continuation first */
    CHECK(!devui_audit_text_ok((const uint8_t *)"\xc3(", 2));         /* a lead with no continuation */
    /* answer 14 of 26/10: the separators, the bidirectional controls and the BOM, at both ends of each range */
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xe2\x80\xa8" "b", 5)); /* U+2028 */
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xe2\x80\xa9" "b", 5)); /* U+2029 */
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xd8\x9c" "b", 4));     /* U+061C */
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xe2\x80\x8e" "b", 5)); /* U+200E */
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xe2\x80\x8f" "b", 5)); /* U+200F */
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xe2\x80\xaa" "b", 5)); /* U+202A */
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xe2\x80\xae" "b", 5)); /* U+202E */
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xe2\x81\xa6" "b", 5)); /* U+2066 */
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xe2\x81\xa9" "b", 5)); /* U+2069 */
    CHECK(!devui_audit_text_ok((const uint8_t *)"a\xef\xbb\xbf" "b", 5)); /* U+FEFF */
    /* their neighbours are text */
    CHECK(devui_audit_text_ok((const uint8_t *)"a\xe2\x80\xa7" "b", 5)); /* U+2027 */
    CHECK(devui_audit_text_ok((const uint8_t *)"a\xd8\x9b" "b", 4));     /* U+061B */
    CHECK(devui_audit_text_ok((const uint8_t *)"a\xd8\x9d" "b", 4));     /* U+061D */
    CHECK(devui_audit_text_ok((const uint8_t *)"a\xe2\x80\x8d" "b", 5)); /* U+200D, the ZWJ of the emoji */
    CHECK(devui_audit_text_ok((const uint8_t *)"a\xe2\x80\xaf" "b", 5)); /* U+202F */
    CHECK(devui_audit_text_ok((const uint8_t *)"a\xe2\x81\xa5" "b", 5)); /* U+2065 */
    CHECK(devui_audit_text_ok((const uint8_t *)"a\xe2\x81\xaa" "b", 5)); /* U+206A */
    CHECK(devui_audit_text_ok((const uint8_t *)"a\xef\xbb\xbe" "b", 5)); /* U+FEFE */
}

/* devui_conn_audit (F3 T2.1, spec §13c): offline, in the limbo and to a cloud with no AUDIT_QUOTA nothing goes; with
 * it, the AUDIT goes as a control frame of the connection (session 0, the next id, the text and the device's time only
 * when known); the local bucket (the burst, refilled at the rate per hour) refuses before the cloud's 4429 and is kept
 * across a reconnection; an AUDIT from the cloud is refused with 4400 (it only goes up). */
static void test_audit(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_hdr_t h;
    devui_tlv_t t;
    int i;
    uint8_t big[129], hi[2] = {'h', 'i'};
    memset(big, 'a', sizeof big);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_STATE); /* offline */

    /* a cloud before P64: no AUDIT_QUOTA, nothing goes */
    connect_audit(c, true, 0, 0);
    CHECK(c->state == DEVUI_CONN_READY && c->params.audit_burst == 0u);
    f.n_sent = 0;
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_UNSUPPORTED && f.n_sent == 0);
    devui_conn_on_closed(c, DEVUI_CODE_GOING_AWAY);

    /* in the limbo the cloud sends no AUDIT_QUOTA; and even if one came, an event in the limbo has no page */
    connect_audit(c, false, 3, 360);
    f.n_sent = 0;
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_STATE && f.n_sent == 0);
    devui_conn_on_closed(c, DEVUI_CODE_GOING_AWAY);

    /* with an owner and the quota: burst 3, 360 an hour (one each 10 s) */
    connect_audit(c, true, 3, 360);
    CHECK(c->params.audit_burst == 3u && c->params.audit_per_h == 360u);
    f.n_sent = 0;
    CHECK(audit_str(c, "", 0) == DEVUI_ERR_INVALID);
    CHECK(audit_str(c, "abriu\nfechou", 0) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_audit(c, (const char *)big, 129, 0) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_audit(c, NULL, 1, 0) == DEVUI_ERR_INVALID);
    CHECK(audit_str(c, "port\xc3", 0) == DEVUI_ERR_INVALID);
    CHECK(f.n_sent == 0); /* and none of them spent the bucket: three go below */
    CHECK(audit_str(c, "abriu o port\xc3\xa3o", 978307200000ull) == DEVUI_OK);
    CHECK(f.n_sent == 1);
    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_AUDIT && h.flags == 0 && h.session == 0 && h.id == c->tx_id);
    CHECK(find_tlv(f.sent[0].buf + 8, f.sent[0].len - 8, DEVUI_TLV_AUDIT_TEXT, &t) && t.len == 15 &&
          memcmp(t.value, "abriu o port\xc3\xa3o", 15) == 0);
    CHECK(find_tlv(f.sent[0].buf + 8, f.sent[0].len - 8, DEVUI_TLV_AUDIT_DEVICE_MS, &t) && t.len == 8 &&
          devui_get_u64(t.value) == 978307200000ull);
    /* what the core sends, the cloud's receiver takes: the frame against the receiver of the vectors' cloud role */
    {
        devui_rx_t rx;
        devui_rx_config_t rc;
        devui_rx_out_t o;
        devui_rx_config_default(&rc, DEVUI_ROLE_CLOUD);
        devui_rx_init(&rx, &rc);
        devui_rx_set_phase(&rx, DEVUI_PHASE_READY);
        devui_rx_feed(&rx, f.sent[0].buf, f.sent[0].len, &o);
        CHECK(o.kind == DEVUI_RX_CONTROL && o.hdr.type == DEVUI_T_AUDIT);
        devui_rx_deinit(&rx);
    }
    /* no clock: no AUDIT_DEVICE_MS */
    CHECK(audit_str(c, "fechou", 0) == DEVUI_OK && f.n_sent == 2);
    CHECK(!find_tlv(f.sent[1].buf + 8, f.sent[1].len - 8, DEVUI_TLV_AUDIT_DEVICE_MS, &t));
    CHECK(sent_hdr(1).id == sent_hdr(0).id + 1u);
    CHECK(audit_str(c, "abriu", 0) == DEVUI_OK && f.n_sent == 3);
    /* the burst is spent: refused here, nothing sent */
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_QUOTA && f.n_sent == 3);
    f.now += 9999;
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_QUOTA && f.n_sent == 3);
    f.now += 1; /* 10 s: one event back */
    CHECK(audit_str(c, "abriu", 0) == DEVUI_OK && f.n_sent == 4);
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_QUOTA);
    /* a new quota fills it at once: burst 2, one an hour */
    devui_conn_on_closed(c, DEVUI_CODE_GOING_AWAY);
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_STATE);
    connect_audit(c, true, 2, 1);
    for (i = 0; i < 2; i++) {
        CHECK(audit_str(c, "abriu", 0) == DEVUI_OK);
    }
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_QUOTA);
    /* a reconnection to the same cloud (the same quota) does not fill it: the wait to reconnect is far below an hour */
    devui_conn_on_closed(c, DEVUI_CODE_GOING_AWAY);
    connect_audit(c, true, 2, 1);
    i = f.n_sent;
    CHECK(f.now - c->audit_last < 3600000u);
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_QUOTA && f.n_sent == i);
    /* an hour later, one back; never more than the burst */
    f.now += 3600000u;
    CHECK(audit_str(c, "abriu", 0) == DEVUI_OK);
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_QUOTA);
    f.now += 10u * 3600000u;
    CHECK(audit_str(c, "abriu", 0) == DEVUI_OK);
    CHECK(audit_str(c, "abriu", 0) == DEVUI_OK);
    CHECK(audit_str(c, "abriu", 0) == DEVUI_ERR_QUOTA);
    /* the cloud's 4429 for an AUDIT: the connection goes on */
    f.n_sent = 0;
    {
        uint8_t p[16], code[2], retry[4];
        size_t u = 0;
        devui_put_u16(code, DEVUI_CODE_QUOTA);
        devui_put_u32(retry, 10000);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ERROR_CODE, code, 2);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_RETRY_AFTER_MS, retry, 4);
        feed(c, DEVUI_T_ERROR, 0, 0, c->tx_id, p, u);
    }
    CHECK(f.err_code == DEVUI_CODE_QUOTA && f.n_sent == 0 && c->state == DEVUI_CONN_READY);
    /* an AUDIT from the cloud: it only goes up, 4400 */
    feed(c, DEVUI_T_AUDIT, 0, 0, 3, hi, 2);
    CHECK(f.n_sent == 1 && sent_hdr(0).type == DEVUI_T_ERROR && c->state == DEVUI_CONN_READY);
    CHECK(find_tlv(f.sent[0].buf + 8, f.sent[0].len - 8, DEVUI_TLV_ERROR_CODE, &t) &&
          devui_get_u16(t.value) == DEVUI_CODE_BAD_FRAME);
    /* AUDIT_QUOTA in a PARAMS is not a parameter (only the HELLO_ACK's) */
    {
        uint8_t p[16], q[4];
        size_t u = 0;
        devui_put_u16(q, 0);
        devui_put_u16(q + 2, 0);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_AUDIT_QUOTA, q, 4);
        feed(c, DEVUI_T_PARAMS, 0, 0, 4, p, u);
        CHECK(c->params.audit_burst == 2u && c->params.audit_per_h == 1u);
    }
    devui_conn_deinit(c);
    free(c);
}

static int done_result = -1;

static void e_bundle_done(void *ctx, uint8_t result)
{
    (void)ctx;
    done_result = result;
}

/* A manifest for the container: before + the container's SHA-256 in lower-case hex + after. Its length. */
static size_t manifest_for(uint8_t *out, size_t cap, const uint8_t *bundle, size_t n, const char *before,
                           const char *after)
{
    static const char hex[] = "0123456789abcdef";
    uint8_t h[32];
    size_t nb = strlen(before), na = strlen(after), i;
    if (nb + 64 + na > cap) {
        return 0;
    }
    test_sha256(bundle, n, h);
    memcpy(out, before, nb);
    for (i = 0; i < 32; i++) {
        out[nb + 2 * i] = (uint8_t)hex[h[i] >> 4];
        out[nb + 2 * i + 1] = (uint8_t)hex[h[i] & 15u];
    }
    memcpy(out + nb + 64, after, na);
    return nb + 64 + na;
}

/* F2 T11.2: the manifest names the container it goes with, and init refuses one that names another (a hash edited by
 * hand in devui_bundle.h, or a container swapped under its manifest), with a log; the SHA-256 is the one init already
 * computes for the HELLO. */
static void test_manifest_names_the_container(void)
{
    static uint8_t bundle[300];
    uint8_t m[256], h[32];
    size_t n, i;
    int rc;
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    const char *pre = "{\"container_sha256\":\"", *post = "\",\"format\":\"DVU1\",\"product\":\"x\"}";

    for (i = 0; i < sizeof bundle; i++) {
        bundle[i] = (uint8_t)(i * 13u + 1u);
    }
    test_sha256(bundle, sizeof bundle, h);
    n = manifest_for(m, sizeof m, bundle, sizeof bundle, pre, post);
    CHECK(n > 0 && devui_manifest_names(m, n, h));

    /* init with the right manifest: accepted, nothing logged but the identity's line (one line, 24/11/2026) */
    setup();
    cfg.bundle = bundle, cfg.bundle_size = sizeof bundle, cfg.manifest = m, cfg.manifest_size = n;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(strncmp(f.log, "identity ", 9) == 0 && strchr(f.log, '\n') == f.log + strlen(f.log) - 1u);
    devui_conn_deinit(c);

    /* one digit of the hash edited: refused at init, with the reason in the log */
    m[strlen(pre) + 10] = m[strlen(pre) + 10] == '0' ? '1' : '0';
    CHECK(!devui_manifest_names(m, n, h));
    setup();
    cfg.bundle = bundle, cfg.bundle_size = sizeof bundle, cfg.manifest = m, cfg.manifest_size = n;
    rc = devui_conn_init(c, &hal, &cfg, &ev);
    CHECK(rc == DEVUI_ERR_MANIFEST);
    CHECK(strstr(f.log, "container_sha256") != NULL && strstr(f.log, "pack the web folder again") != NULL);

    /* the container edited under its manifest: refused too */
    n = manifest_for(m, sizeof m, bundle, sizeof bundle, pre, post);
    bundle[100] ^= 1u;
    setup();
    cfg.bundle = bundle, cfg.bundle_size = sizeof bundle, cfg.manifest = m, cfg.manifest_size = n;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_ERR_MANIFEST);
    bundle[100] ^= 1u;

    /* the hash in upper case is the same hash */
    for (i = strlen(pre); i < strlen(pre) + 64; i++) {
        if (m[i] >= 'a' && m[i] <= 'f') {
            m[i] = (uint8_t)(m[i] - 'a' + 'A');
        }
    }
    CHECK(devui_manifest_names(m, n, h));

    /* no field, a field twice, a hash cut short or one digit longer, a manifest that ends in the middle: refused */
    n = manifest_for(m, sizeof m, bundle, sizeof bundle, "{\"format\":\"DVU1\",\"sha256\":\"", "\"}");
    CHECK(!devui_manifest_names(m, n, h));
    n = manifest_for(m, sizeof m, bundle, sizeof bundle, "{\"container_sha256\":\"0\",\"container_sha256\":\"", "\"}");
    CHECK(!devui_manifest_names(m, n, h));
    n = manifest_for(m, sizeof m, bundle, sizeof bundle, pre, "\",\"container_sha256\":\"0\"}");
    CHECK(!devui_manifest_names(m, n, h)); /* the right hash first, then another: still two */
    n = manifest_for(m, sizeof m, bundle, sizeof bundle, pre, "0\"}");
    CHECK(!devui_manifest_names(m, n, h));
    n = manifest_for(m, sizeof m, bundle, sizeof bundle, pre, "\"}");
    CHECK(devui_manifest_names(m, n, h));
    CHECK(!devui_manifest_names(m, n - 2, h));
    CHECK(!devui_manifest_names(m, n - 3, h));
    CHECK(!devui_manifest_names(NULL, 0, h));

    /* a bundle with no manifest: nothing to compare, accepted as before */
    setup();
    cfg.bundle = bundle, cfg.bundle_size = sizeof bundle;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_deinit(c);
    free(c);
}

/* T5.3: the hashes come from the SDK, the upload resumes from the cloud's offset, goes in chunks that fit the frame
 * and the uplink window (keeping the reserve for DATA), waits for CREDIT, and stops at BUNDLE_DONE. */
static void test_bundle_upload(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t bundle[200];
    static uint8_t manifest[128];
    uint8_t want[32], mwant[32];
    uint8_t p[32];
    size_t u = 0, i, sent = 0;
    uint8_t one = 1, st = 2, b2[2], b4[4], off[4];
    devui_tlv_t t;
    devui_hdr_t h;

    size_t mlen;
    for (i = 0; i < sizeof bundle; i++) {
        bundle[i] = (uint8_t)(i * 7u + 3u);
    }
    mlen = manifest_for(manifest, sizeof manifest, bundle, sizeof bundle, "{\"container_sha256\":\"", "\"}");
    setup();
    cfg.bundle = bundle;
    cfg.bundle_size = sizeof bundle;
    cfg.manifest = manifest;
    cfg.manifest_size = mlen;
    ev.bundle_done = e_bundle_done;
    done_result = -1;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    /* the HELLO announces the SHA-256 the SDK computed, not one the app handed it */
    test_sha256(bundle, sizeof bundle, want);
    test_sha256(manifest, mlen, mwant);
    CHECK(find_tlv(f.sent[0].buf + 8, f.sent[0].len - 8, DEVUI_TLV_BUNDLE_HASH, &t) && memcmp(t.value, want, 32) == 0);
    CHECK(find_tlv(f.sent[0].buf + 8, f.sent[0].len - 8, DEVUI_TLV_MANIFEST_HASH, &t) && memcmp(t.value, mwant, 32) == 0);
    CHECK(find_tlv(f.sent[0].buf + 8, f.sent[0].len - 8, DEVUI_TLV_BUNDLE_SIZE, &t) && devui_get_u32(t.value) == 200);

    /* HELLO_ACK: WANT from byte 4; frames of 40 B (32 of payload); uplink window of 1024 + 70 B: 70 of room */
    devui_put_u16(b2, 40);
    devui_put_u32(b4, DEVUI_UPLOAD_RESERVE + 70u);
    devui_put_u32(off, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_MAX_TX_FRAME, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UPLINK_WINDOW, b4, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &st, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OFFSET, off, 4);
    f.n_sent = 0;
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    devui_conn_tick(c);
    /* 70 B of room: chunks of 32, 32 and 6, from byte 4 */
    CHECK(f.n_sent == 3);
    for (i = 0; i < (size_t)f.n_sent; i++) {
        h = sent_hdr((int)i);
        CHECK(h.type == DEVUI_T_BUNDLE_CHUNK && h.session == 0);
        CHECK(memcmp(f.sent[i].buf + 8, bundle + 4 + sent, f.sent[i].len - 8) == 0);
        sent += f.sent[i].len - 8;
    }
    CHECK(sent == 70);
    devui_conn_tick(c);
    CHECK(f.n_sent == 3); /* no room: it waits for CREDIT */
    {
        uint8_t cr[8], v[4];
        size_t cu = 0;
        devui_put_u32(v, 64);
        (void)devui_tlv_put(cr, sizeof cr, &cu, DEVUI_TLV_CREDIT_BYTES, v, 4);
        feed(c, DEVUI_T_CREDIT, 0, 0, 0, cr, cu);
    }
    devui_conn_tick(c);
    CHECK(f.n_sent == 5); /* 64 B more: two chunks of 32 */
    /* the app's DATA still gets the reserve while the upload waits */
    CHECK(devui_conn_send(c, 0, 0, bundle, 100) == DEVUI_OK);
    /* BUNDLE_DONE stops the upload and tells the app */
    {
        uint8_t d[4];
        size_t du = 0;
        uint8_t r0 = 0;
        (void)devui_tlv_put(d, sizeof d, &du, DEVUI_TLV_RESULT, &r0, 1);
        feed(c, DEVUI_T_BUNDLE_DONE, 0, 0, 3, d, du);
    }
    CHECK(done_result == 0);
    CHECK(!c->uploading);
    /* BUNDLE_WANT from byte 10 (after a WAIT, or to resume): the chunks restart from there */
    {
        uint8_t w[8], o10[4];
        size_t wu = 0;
        devui_put_u32(o10, 10);
        (void)devui_tlv_put(w, sizeof w, &wu, DEVUI_TLV_OFFSET, o10, 4);
        feed(c, DEVUI_T_BUNDLE_WANT, 0, 0, 4, w, wu);
    }
    CHECK(c->uploading);
    {
        uint8_t cr[8], v[4];
        size_t cu = 0;
        devui_put_u32(v, c->uplink_in_flight); /* all of it back: more would be a 4400 */
        (void)devui_tlv_put(cr, sizeof cr, &cu, DEVUI_TLV_CREDIT_BYTES, v, 4);
        feed(c, DEVUI_T_CREDIT, 0, 0, 0, cr, cu);
    }
    f.n_sent = 0;
    devui_conn_tick(c);
    CHECK(f.n_sent >= 1 && sent_hdr(0).type == DEVUI_T_BUNDLE_CHUNK);
    CHECK(memcmp(f.sent[0].buf + 8, bundle + 10, f.sent[0].len - 8) == 0);
    devui_conn_deinit(c);
    free(c);
}

/* F2 DP46: a REJECT in the HELLO_ACK and a BUNDLE_DONE with a RESULT other than 0 are said on the serial (the reason is
 * not on the wire); HAVE and RESULT 0 say nothing. */
static void test_bundle_refused_logged(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t bundle[64];
    static uint8_t manifest[128];
    uint8_t p[16], d[4];
    size_t u = 0, du = 0, mlen;
    uint8_t one = 1, have = 1, reject = 4, r0 = 0, r2 = 2;

    memset(bundle, 0x5A, sizeof bundle);
    mlen = manifest_for(manifest, sizeof manifest, bundle, sizeof bundle, "{\"container_sha256\":\"", "\"}");
    setup();
    cfg.bundle = bundle;
    cfg.bundle_size = sizeof bundle;
    cfg.manifest = manifest;
    cfg.manifest_size = mlen;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    /* control: HAVE and RESULT 0 leave the serial quiet */
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &have, 1);
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    (void)devui_tlv_put(d, sizeof d, &du, DEVUI_TLV_RESULT, &r0, 1);
    feed(c, DEVUI_T_BUNDLE_DONE, 0, 0, 3, d, du);
    CHECK(strstr(f.log, "REJECT") == NULL && strstr(f.log, "refused") == NULL);
    /* REJECT in the next HELLO_ACK: no upload, and the warning */
    devui_conn_deinit(c);
    setup();
    cfg.bundle = bundle;
    cfg.bundle_size = sizeof bundle;
    cfg.manifest = manifest;
    cfg.manifest_size = mlen;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    u = 0;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &reject, 1);
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    CHECK(!c->uploading && strstr(f.log, "bundle REJECT") != NULL);
    /* a BUNDLE_DONE with RESULT 2 (too large): the warning names it */
    du = 0;
    (void)devui_tlv_put(d, sizeof d, &du, DEVUI_TLV_RESULT, &r2, 1);
    feed(c, DEVUI_T_BUNDLE_DONE, 0, 0, 3, d, du);
    CHECK(strstr(f.log, "bundle upload refused: RESULT 0x02") != NULL);
    CHECK(c->goaway_at == 0); /* a refusal is not a try later (§13j): nothing scheduled */
    devui_conn_deinit(c);
    free(c);
}

/* A BUNDLE_DONE with RESULT 5 and its RETRY_AFTER_MS. */
static void feed_retry_later(devui_conn_t *c, uint32_t id, int with_retry, uint32_t retry)
{
    uint8_t d[16], r5 = DEVUI_BUNDLE_RESULT_RETRY, b4[4];
    size_t du = 0;
    (void)devui_tlv_put(d, sizeof d, &du, DEVUI_TLV_RESULT, &r5, 1);
    if (with_retry) {
        devui_put_u32(b4, retry);
        (void)devui_tlv_put(d, sizeof d, &du, DEVUI_TLV_RETRY_AFTER_MS, b4, 4);
    }
    feed(c, DEVUI_T_BUNDLE_DONE, 0, 0, id, d, du);
}

/* T0.11 of the migration (spec §13j.2, P81; decision of 04/11): a BUNDLE_DONE with RESULT 5 (the cloud's store failed)
 * ends the upload, tells the app and says it on the serial, and nothing else: the connection stays (no close, no
 * GOAWAY of its own, however long it waits), and the BUNDLE_WANT from 0 the cloud sends after its RETRY_AFTER_MS uploads
 * the bundle again from the first byte, on the same connection. */
static void test_bundle_retry_later(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t bundle[64];
    static uint8_t manifest[128];
    uint8_t p[32];
    size_t u = 0, mlen;
    uint8_t one = 1, st = 2, off[4];
    uint32_t seq;

    memset(bundle, 0x3C, sizeof bundle);
    mlen = manifest_for(manifest, sizeof manifest, bundle, sizeof bundle, "{\"container_sha256\":\"", "\"}");
    setup();
    cfg.bundle = bundle;
    cfg.bundle_size = sizeof bundle;
    cfg.manifest = manifest;
    cfg.manifest_size = mlen;
    ev.bundle_done = e_bundle_done;
    done_result = -1;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    devui_put_u32(off, 0);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &st, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OFFSET, off, 4);
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    f.n_sent = 0;
    devui_conn_tick(c);
    CHECK(f.n_sent >= 1 && sent_hdr(0).type == DEVUI_T_BUNDLE_CHUNK);
    seq = c->conn_seq;

    /* RESULT 5 with 90 s: the app hears it, the upload ends, the serial says it, and nothing is scheduled */
    feed_retry_later(c, 3, 1, 90000u);
    CHECK(done_result == (int)DEVUI_BUNDLE_RESULT_RETRY);
    CHECK(!c->uploading);
    CHECK(strstr(f.log, "RESULT 5, try later") != NULL);
    CHECK(c->goaway_at == 0);
    f.closes = 0;
    f.n_sent = 0;
    f.now += 600001u; /* past any wait, the ceiling of P51 included: the connection stays */
    devui_conn_tick(c);
    devui_conn_tick(c);
    CHECK(f.closes == 0 && c->state == DEVUI_CONN_READY && c->conn_seq == seq);
    CHECK(f.n_sent == 0 || sent_hdr(0).type != DEVUI_T_BUNDLE_CHUNK); /* and nothing goes up without a WANT */

    /* the cloud asks again on the same connection: BUNDLE_WANT from 0, and the chunks start over from the first byte */
    {
        uint8_t w[8];
        size_t wu = 0;
        (void)devui_tlv_put(w, sizeof w, &wu, DEVUI_TLV_OFFSET, off, 4);
        feed(c, DEVUI_T_BUNDLE_WANT, 0, 0, 4, w, wu);
    }
    CHECK(c->uploading);
    f.n_sent = 0;
    devui_conn_tick(c);
    CHECK(f.n_sent >= 1 && sent_hdr(0).type == DEVUI_T_BUNDLE_CHUNK);
    CHECK(memcmp(f.sent[0].buf + 8, bundle, f.sent[0].len - 8) == 0);
    CHECK(strstr(f.log, "not on this connection") == NULL);
    /* a RESULT 5 without RETRY_AFTER_MS (the cloud's ceiling of retries, spec §13j.3) is the same, but the serial says
     * the cloud will not ask again on this connection */
    feed_retry_later(c, 5, 0, 0u);
    CHECK(!c->uploading && c->goaway_at == 0 && f.closes == 0);
    CHECK(strstr(f.log, "not on this connection") != NULL);
    devui_conn_deinit(c);
    free(c);
}

/* F3 T5.3 (spec §13c.6, P67): the account's provisioning token goes in the HELLO of a 1.1 or above, as it is, before
 * the SIGNATURE (the transcript covers it); not in a 1.0's, nor without one; one longer than 128 B refuses the init
 * (never cut). In the limbo the serial says the token went, never the token itself. */
static void test_provision_token_in_hello(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static const char tok[] = "bwp_aaaaaaaaaaaaaaaaaaaaaaaaaa_BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB";
    static char longer[DEVUI_PROVISION_TOKEN_MAX + 2];
    uint8_t p[8];
    size_t u = 0, off = 0, at_tok = 0, at_signature = 0;
    uint8_t zero = 0;
    devui_tlv_t t;
    int pass;

    for (pass = 0; pass < 3; pass++) {
        setup();
        cfg.project_key = "pk-frota";
        cfg.provision_token = pass == 2 ? NULL : tok;
        cfg.proto_1_0 = pass == 1;
        CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
        devui_conn_start(c, DEVUI_START_DELIBERATE);
        f.now += 2001;
        devui_conn_tick(c);
        devui_conn_on_open(c);
        feed_challenge(c, 1);
        {
            const uint8_t *pl = f.sent[0].buf + DEVUI_HDR_SIZE;
            size_t n = f.sent[0].len - DEVUI_HDR_SIZE;
            if (pass == 0) {
                CHECK(find_tlv(pl, n, DEVUI_TLV_PROVISION_TOKEN, &t) && t.len == sizeof tok - 1 &&
                      memcmp(t.value, tok, sizeof tok - 1) == 0);
                off = 0;
                while (off + 3 <= n) {
                    uint16_t l = devui_get_u16(pl + off + 1);
                    if (pl[off] == DEVUI_TLV_PROVISION_TOKEN) {
                        at_tok = off + 1;
                    } else if (pl[off] == DEVUI_TLV_SIGNATURE) {
                        at_signature = off + 1;
                    }
                    off += 3u + l;
                }
                CHECK(at_tok != 0 && at_tok < at_signature);
            } else {
                CHECK(!find_tlv(pl, n, DEVUI_TLV_PROVISION_TOKEN, &t));
            }
        }
        if (pass == 0) {
            u = 0;
            (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &zero, 1);
            feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
            CHECK(c->state == DEVUI_CONN_READY && !c->params.owned);
            CHECK(strstr(f.log, "in the limbo with a provisioning token") != NULL);
            CHECK(strstr(f.log, "bwp_") == NULL && strstr(f.log, "BBBBBBBB") == NULL);
        }
        devui_conn_deinit(c);
    }
    /* 128 B go; 129 B refuse the init */
    memset(longer, 'x', DEVUI_PROVISION_TOKEN_MAX);
    longer[DEVUI_PROVISION_TOKEN_MAX] = '\0';
    setup();
    cfg.provision_token = longer;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_deinit(c);
    longer[DEVUI_PROVISION_TOKEN_MAX] = 'x';
    longer[DEVUI_PROVISION_TOKEN_MAX + 1] = '\0';
    setup();
    cfg.provision_token = longer;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_ERR);
    free(c);
}

/* F3 T4.2 (spec §13c.4, P65): the HELLO carries the 72 bytes of the bundle's signature the build wrote, as they are,
 * after the MANIFEST_HASH and before the SIGNATURE (so the transcript covers them); with no signature, or with no
 * manifest (it is what the signature signs), no BUNDLE_SIG. A REJECT with REFUSAL 2 says on the serial that the
 * signature does not verify; the device stays connected, with no upload. */
static void test_bundle_sig_in_hello(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t bundle[64];
    static uint8_t manifest[128];
    static uint8_t sig[DEVUI_BUNDLE_SIG_LEN];
    uint8_t p[16];
    size_t u = 0, mlen, i, at_man = 0, at_sig = 0, at_signature = 0, off = 0;
    uint8_t one = 1, reject = 4, two = 2, nine = 9;
    devui_tlv_t t;
    int pass;

    memset(bundle, 0x5A, sizeof bundle);
    for (i = 0; i < sizeof sig; i++) {
        sig[i] = (uint8_t)(0xA0u + i);
    }
    mlen = manifest_for(manifest, sizeof manifest, bundle, sizeof bundle, "{\"container_sha256\":\"", "\"}");
    for (pass = 0; pass < 3; pass++) {
        setup();
        cfg.bundle = bundle;
        cfg.bundle_size = sizeof bundle;
        cfg.manifest = pass == 2 ? NULL : manifest;
        cfg.manifest_size = pass == 2 ? 0 : mlen;
        cfg.bundle_sig = pass == 1 ? NULL : sig;
        CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
        devui_conn_start(c, DEVUI_START_DELIBERATE);
        f.now += 2001;
        devui_conn_tick(c);
        devui_conn_on_open(c);
        feed_challenge(c, 1);
        if (pass == 0) {
            const uint8_t *pl = f.sent[0].buf + DEVUI_HDR_SIZE;
            size_t n = f.sent[0].len - DEVUI_HDR_SIZE;
            CHECK(find_tlv(pl, n, DEVUI_TLV_BUNDLE_SIG, &t) && t.len == DEVUI_BUNDLE_SIG_LEN &&
                  memcmp(t.value, sig, sizeof sig) == 0);
            /* its place: after the MANIFEST_HASH, before the SIGNATURE */
            while (off + 3 <= n) {
                uint16_t l = devui_get_u16(pl + off + 1);
                if (pl[off] == DEVUI_TLV_MANIFEST_HASH) {
                    at_man = off + 1;
                } else if (pl[off] == DEVUI_TLV_BUNDLE_SIG) {
                    at_sig = off + 1;
                } else if (pl[off] == DEVUI_TLV_SIGNATURE) {
                    at_signature = off + 1;
                }
                off += 3u + l;
            }
            CHECK(at_man != 0 && at_man < at_sig && at_sig < at_signature);
        } else {
            CHECK(!find_tlv(f.sent[0].buf + DEVUI_HDR_SIZE, f.sent[0].len - DEVUI_HDR_SIZE, DEVUI_TLV_BUNDLE_SIG, &t));
        }
        devui_conn_deinit(c);
    }
    /* REJECT with REFUSAL 2: the reason on the serial, no upload, still READY; REFUSAL 9 (unknown): logged as a number */
    setup();
    cfg.bundle = bundle;
    cfg.bundle_size = sizeof bundle;
    cfg.manifest = manifest;
    cfg.manifest_size = mlen;
    cfg.bundle_sig = sig;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &reject, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_REFUSAL, &two, 1);
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    CHECK(!c->uploading && c->state == DEVUI_CONN_READY);
    CHECK(strstr(f.log, "REFUSAL 2: the bundle's signature does not verify") != NULL);
    devui_conn_deinit(c);
    setup();
    cfg.bundle = bundle;
    cfg.bundle_size = sizeof bundle;
    cfg.manifest = manifest;
    cfg.manifest_size = mlen;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    u = 0;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &reject, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_REFUSAL, &nine, 1);
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    CHECK(c->state == DEVUI_CONN_READY && strstr(f.log, "bundle REJECT, REFUSAL 0x09") != NULL);
    devui_conn_deinit(c);
    /* F3 T4.3, T4.4 (spec §13c.5): REFUSAL 1 (the product locked) and 3 (an old security version), and, since the P84,
       4 (the product's interface in the cloud), each with its reason on the serial, no upload, still READY */
    static const struct {
        uint8_t code;
        const char *says;
    } why[] = {{DEVUI_REFUSAL_LOCKED, "REFUSAL 1: the product is locked"},
               {DEVUI_REFUSAL_ROLLBACK, "REFUSAL 3: this bundle's security version is below"},
               /* P84 (spec §13c.5): the product's interface is in the cloud */
               {DEVUI_REFUSAL_CLOUD_UI, "bundle REJECT, REFUSAL 4: the product serves its interface from the cloud, "
                                        "so this firmware's UI is not used"}};
    for (size_t w = 0; w < sizeof why / sizeof why[0]; w++) {
        setup();
        cfg.bundle = bundle;
        cfg.bundle_size = sizeof bundle;
        cfg.manifest = manifest;
        cfg.manifest_size = mlen;
        CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
        devui_conn_start(c, DEVUI_START_DELIBERATE);
        f.now += 2001;
        devui_conn_tick(c);
        devui_conn_on_open(c);
        feed_challenge(c, 1);
        u = 0;
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &reject, 1);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_REFUSAL, &why[w].code, 1);
        feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
        CHECK(!c->uploading && c->state == DEVUI_CONN_READY);
        CHECK(strstr(f.log, why[w].says) != NULL && strstr(f.log, "does not know") == NULL);
        devui_conn_deinit(c);
    }
    free(c);
}

/* P84 (spec §13c.5, §3.7 of the proposal): the firmware built without an interface, for a product whose interface is in
 * the cloud. With no bundle, the HELLO carries none of the bundle's TLVs (BUNDLE_HASH, BUNDLE_SIZE, MANIFEST_HASH,
 * BUNDLE_SIG), even with a manifest and a signature in the config; the HELLO_ACK takes the device to READY with no
 * upload, and a BUNDLE_STATUS a cloud should not send it (a REJECT with REFUSAL 4) is ignored, with nothing on the
 * serial about a bundle. */
static void test_hello_without_bundle(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t manifest[] = "{}";
    static uint8_t sig[DEVUI_BUNDLE_SIG_LEN];
    static const uint8_t bundle_tlvs[] = {DEVUI_TLV_BUNDLE_HASH, DEVUI_TLV_BUNDLE_SIZE, DEVUI_TLV_MANIFEST_HASH,
                                          DEVUI_TLV_BUNDLE_SIG};
    uint8_t p[16];
    size_t u = 0, i;
    uint8_t one = 1, reject = 4, four = DEVUI_REFUSAL_CLOUD_UI;
    devui_tlv_t t;
    int pass;

    memset(sig, 0xA5, sizeof sig);
    for (pass = 0; pass < 2; pass++) {
        setup();
        /* pass 1: a manifest and a signature left in the config, with no bundle: still none of them on the wire */
        cfg.manifest = pass == 1 ? manifest : NULL;
        cfg.manifest_size = pass == 1 ? sizeof manifest - 1 : 0;
        cfg.bundle_sig = pass == 1 ? sig : NULL;
        CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
        devui_conn_start(c, DEVUI_START_DELIBERATE);
        f.now += 2001;
        devui_conn_tick(c);
        devui_conn_on_open(c);
        feed_challenge(c, 1);
        CHECK(f.n_sent >= 1 && sent_hdr(0).type == DEVUI_T_HELLO);
        for (i = 0; i < sizeof bundle_tlvs; i++) {
            CHECK(!find_tlv(f.sent[0].buf + DEVUI_HDR_SIZE, f.sent[0].len - DEVUI_HDR_SIZE, bundle_tlvs[i], &t));
        }
        /* the HELLO is still signed: its SIGNATURE is there */
        CHECK(find_tlv(f.sent[0].buf + DEVUI_HDR_SIZE, f.sent[0].len - DEVUI_HDR_SIZE, DEVUI_TLV_SIGNATURE, &t));
        u = 0;
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
        if (pass == 1) {
            (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &reject, 1);
            (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_REFUSAL, &four, 1);
        }
        feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
        CHECK(!c->uploading && c->state == DEVUI_CONN_READY);
        CHECK(strstr(f.log, "bundle REJECT") == NULL);
        devui_conn_deinit(c);
    }
    free(c);
}

/* --- pairing (spec §6.4, F1 T2.6) ------------------------------------------------------------------------------------ */

static const char BASE[] = "https://app.thingface.com/parear";

static void feed_hello_ack_pair(devui_conn_t *c, uint32_t id, bool owned, const char *base)
{
    uint8_t p[200];
    size_t u = 0;
    uint8_t o = (uint8_t)(owned ? 1u : 0u);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &o, 1);
    if (base != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_PAIR_BASE_URL, base, (uint16_t)strlen(base));
    }
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, id, p, u);
}

/* Starts (or, after a close, waits for the next attempt) and goes up to READY with this HELLO_ACK. */
static void connect_with(devui_conn_t *c, bool owned, const char *base)
{
    if (c->state == DEVUI_CONN_STOPPED) {
        devui_conn_start(c, DEVUI_START_DELIBERATE);
    }
    if (f.now < c->deadline) {
        f.now = c->deadline;
    }
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    feed_hello_ack_pair(c, 2, owned, base);
}

static void feed_pair(devui_conn_t *c, uint32_t id, uint8_t op, uint8_t tlv, const uint8_t *v, uint16_t n)
{
    uint8_t p[32];
    size_t u = 0;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_PAIR_OP, &op, 1);
    if (n > 0) {
        (void)devui_tlv_put(p, sizeof p, &u, tlv, v, n);
    }
    feed(c, DEVUI_T_PAIR, 0, 0, id, p, u);
}

static void feed_pair_button(devui_conn_t *c, uint32_t id, uint16_t ttl)
{
    uint8_t b[2];
    devui_put_u16(b, ttl);
    feed_pair(c, id, DEVUI_PAIR_OP_BUTTON, DEVUI_TLV_PAIR_TTL_S, b, 2);
}

static void feed_pair_result(devui_conn_t *c, uint32_t id, uint8_t r)
{
    feed_pair(c, id, DEVUI_PAIR_OP_RESULT, DEVUI_TLV_PAIR_RESULT, &r, 1);
}

static bool sent_tlv(int i, uint8_t type, devui_tlv_t *t)
{
    return find_tlv(f.sent[i].buf + DEVUI_HDR_SIZE, f.sent[i].len - DEVUI_HDR_SIZE, type, t);
}

/* The PAIR frames sent with this operation; *last gets the index of the last one. */
static int count_pair(uint8_t op, int *last)
{
    int i, n = 0;
    devui_tlv_t t;
    for (i = 0; i < f.n_sent; i++) {
        if (sent_hdr(i).type == DEVUI_T_PAIR && sent_tlv(i, DEVUI_TLV_PAIR_OP, &t) && t.value[0] == op) {
            n++;
            if (last != NULL) {
                *last = i;
            }
        }
    }
    return n;
}

static int fixed_random(void *ctx, uint8_t *out, size_t n)
{
    memcpy(out, ctx, n);
    return DEVUI_OK;
}

/* 40 bits to 8 characters of Crockford base32, the most significant first (spec §6.4), and the guard's refusal. */
static void test_pair_code_encoding(void)
{
    static struct {
        uint8_t r[5];
        const char *code;
    } v[] = {
        {{0x00, 0x00, 0x00, 0x00, 0x00}, "00000000"},
        {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, "ZZZZZZZZ"},
        {{0x08, 0x42, 0x10, 0x84, 0x21}, "11111111"},
        {{0x99, 0xEE, 0x2A, 0x27, 0xAD}, "K7Q2M9XD"}, /* the spec's example */
    };
    devui_crypto_t k;
    char out[9];
    size_t i;
    memset(&k, 0, sizeof k);
    k.random = fixed_random;
    for (i = 0; i < sizeof v / sizeof v[0]; i++) {
        k.ctx = v[i].r;
        CHECK(devui_pair_code(&k, out) == DEVUI_OK);
        CHECK_STREQ(out, v[i].code);
    }
    setup();
    f.rng_fail = 1; /* the entropy guard refuses: no code, and its error comes back */
    CHECK(devui_pair_code(&hal.crypto, out) == DEVUI_ERR_NO_ENTROPY && out[0] == '\0');
}

typedef struct {
    uint64_t s;
    int constant;
} prng_t;

/* splitmix64, one byte per step; or a constant, for the control */
static int prng_random(void *ctx, uint8_t *out, size_t n)
{
    prng_t *g = (prng_t *)ctx;
    size_t i;
    for (i = 0; i < n; i++) {
        uint64_t z = (g->s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        out[i] = (uint8_t)(g->constant ? 0x5Au : (z ^ (z >> 31)) >> 56);
    }
    return DEVUI_OK;
}

#define N_CODES 10000
static char codes[N_CODES][9];

static int cmp_code(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

/* 10 000 codes: distinct, all from the alphabet, every character seen at every position, and each position uniform by
 * the chi-squared test. 31 degrees of freedom; 61.10 is the 0.1 % tail, so a fair RNG fails a position once in a
 * thousand seeds (the seed is fixed: the answer never changes between runs). */
#define CHI2_LIMIT 61.10
static bool codes_look_random(const devui_crypto_t *k, double *worst)
{
    static const char alphabet[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    static unsigned count[8][32];
    const double expect = N_CODES / 32.0;
    int i, pos, sym;
    bool ok = true;
    memset(count, 0, sizeof count);
    *worst = 0.0;
    for (i = 0; i < N_CODES; i++) {
        if (devui_pair_code(k, codes[i]) != DEVUI_OK || strlen(codes[i]) != 8) {
            return false;
        }
        for (pos = 0; pos < 8; pos++) {
            const char *at = strchr(alphabet, codes[i][pos]);
            if (at == NULL) {
                return false;
            }
            count[pos][at - alphabet]++;
        }
    }
    qsort(codes, N_CODES, sizeof codes[0], cmp_code);
    for (i = 1; i < N_CODES; i++) {
        if (strcmp(codes[i - 1], codes[i]) == 0) {
            ok = false; /* a repeated code */
        }
    }
    for (pos = 0; pos < 8; pos++) {
        double chi = 0.0;
        for (sym = 0; sym < 32; sym++) {
            double d = (double)count[pos][sym] - expect;
            chi += d * d / expect;
            if (count[pos][sym] == 0) {
                ok = false; /* a character never seen */
            }
        }
        *worst = chi > *worst ? chi : *worst;
        if (chi > CHI2_LIMIT) {
            ok = false;
        }
    }
    return ok;
}

/* The control of T2.6: 10 000 codes are distinct and cover the alphabet; with the RNG replaced by a constant, the same
 * check fails. */
static void test_pair_codes_statistics(void)
{
    prng_t g;
    devui_crypto_t k;
    double worst = 0.0, worst_const = 0.0;
    g.s = 7;
    g.constant = 0;
    memset(&k, 0, sizeof k);
    k.random = prng_random;
    k.ctx = &g;
    CHECK(codes_look_random(&k, &worst));
    g.constant = 1;
    CHECK(!codes_look_random(&k, &worst_const));
    printf("pair codes: %d distinct, worst chi2 per position %.2f (limit %.2f); constant RNG: %.0f\n", N_CODES, worst,
           CHI2_LIMIT, worst_const);
}

/* In the limbo: PAIR CODE with the code and 600 s, the event with the URL of the stored base; the base is stored only
 * when it changes, and only an https:// one. */
static void test_pair_code_in_limbo(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    devui_hdr_t h;
    char want[256];
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(c->state == DEVUI_CONN_READY);
    CHECK(f.base_stores == 1 && f.store_base_len == strlen(BASE) && memcmp(f.store_base, BASE, strlen(BASE)) == 0);
    f.n_sent = 0;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    CHECK(f.n_sent == 1 && count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1);
    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_PAIR && h.session == 0 && h.id == 2 && h.flags == 0); /* HELLO took id 1 */
    CHECK(sent_tlv(0, DEVUI_TLV_PAIR_CODE, &t) && t.len == 8 && memcmp(t.value, f.pair_code, 8) == 0);
    CHECK(sent_tlv(0, DEVUI_TLV_PAIR_TTL_S, &t) && devui_get_u16(t.value) == 600);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 1 && f.pair_ttl == 600 && strlen(f.pair_code) == 8);
    snprintf(want, sizeof want, "%s?c=%s", BASE, f.pair_code);
    CHECK(f.pair_has_url && strcmp(f.pair_url, want) == 0);
    /* the same base again: not written again; another one is */
    devui_conn_on_closed(c, 0);
    connect_with(c, false, BASE);
    CHECK(f.base_stores == 1);
    devui_conn_on_closed(c, 0);
    connect_with(c, false, "https://app.thingface.com/pair");
    CHECK(f.base_stores == 2 && f.store_base_len == strlen("https://app.thingface.com/pair"));
    /* not https://, or with a space: ignored, never stored */
    devui_conn_on_closed(c, 0);
    connect_with(c, false, "http://app.thingface.com/pair");
    devui_conn_on_closed(c, 0);
    connect_with(c, false, "https://app.thingface.com/pa ir");
    CHECK(f.base_stores == 2 && strcmp(c->pair_base, "https://app.thingface.com/pair") == 0);
    devui_conn_deinit(c);
    free(c);
}

/* Offline: the code is born at once, with the URL of the base stored before (the Improv of T2.17), and goes out only
 * to the limbo; with an owner, pairing is refused locally. Without a base, no URL; without entropy, no code. */
static void test_pair_offline_owner_and_guard(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    f.has_base = 1;
    memcpy(f.store_base, BASE, strlen(BASE));
    f.store_base_len = strlen(BASE);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK); /* before any connection */
    CHECK(f.n_sent == 0 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 1 && f.pair_has_url);
    CHECK(strncmp(f.pair_url, BASE, strlen(BASE)) == 0);
    connect_with(c, true, NULL); /* it has an owner */
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0);
    CHECK(!c->pair_active && strstr(f.log, "pairing dropped") != NULL);
    f.n_sent = 0;
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_OWNED);
    CHECK(f.n_sent == 0 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 1);
    feed_pair_button(c, 3, 60); /* BUTTON is for the limbo: ignored with an owner */
    CHECK(f.pair_counts[DEVUI_PAIR_EV_BUTTON] == 0 && devui_conn_pair_confirm(c) == DEVUI_ERR_STATE);
    devui_conn_deinit(c);

    setup(); /* no base ever received: a code, no URL (control of T2.17) */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && f.pair_counts[DEVUI_PAIR_EV_CODE] == 1 && !f.pair_has_url);
    f.rng_fail = 1; /* the guard refuses: no code is born, and pairing stops */
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_NO_ENTROPY && !c->pair_active && c->pair_code[0] == '\0');
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 1);
    devui_conn_deinit(c);
    free(c);
}

/* Renewed 10 s before it ends; on a reconnection, sent again with what it has left if more than 60 s, else a new one. */
static void test_pair_renewal_and_reconnection(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    char first[9], second[9];
    uint64_t t0, t1;
    int last = -1;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(first, f.pair_code, 9);
    f.n_sent = 0;
    f.now = t0 + 590000u - 1u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0);
    f.now = t0 + 590000u; /* 10 s before the end */
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 2);
    CHECK(strcmp(f.pair_code, first) != 0);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_CODE, &t) && memcmp(t.value, f.pair_code, 8) == 0);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_TTL_S, &t) && devui_get_u16(t.value) == 600);
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1);

    t1 = f.now;
    memcpy(second, f.pair_code, 9);
    devui_conn_on_closed(c, 0);
    f.now = t1 + 100000u; /* 500 s left: the same code again, with them, and no new event */
    f.n_sent = 0;
    connect_with(c, false, BASE);
    last = -1;
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 2);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_CODE, &t) && memcmp(t.value, second, 8) == 0);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_TTL_S, &t) && devui_get_u16(t.value) == 500);
    devui_conn_on_closed(c, 0);
    f.now = t1 + 540000u; /* exactly 60 s left: not more than 60, so a new code */
    f.n_sent = 0;
    connect_with(c, false, BASE);
    last = -1;
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 3);
    CHECK(strcmp(f.pair_code, second) != 0);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_CODE, &t) && memcmp(t.value, f.pair_code, 8) == 0);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_TTL_S, &t) && devui_get_u16(t.value) == 600);
    /* the guard refuses at a renewal: no code goes, and pairing stops instead of trying at every tick */
    f.rng_fail = 1;
    f.n_sent = 0;
    f.log[0] = '\0';
    f.now = c->pair_expires;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0 && !c->pair_active);
    CHECK(strstr(f.log, "pairing code not born") != NULL);
    devui_conn_deinit(c);
    free(c);
}

/* The ERROR the gateway sends for a CODE above one a minute: 4429, its session (0) and id, RETRY_AFTER_MS. */
static void feed_error(devui_conn_t *c, uint16_t session, uint32_t id, uint16_t code, uint32_t retry)
{
    uint8_t p[16], b2[2], b4[4];
    size_t u = 0;
    devui_put_u16(b2, code);
    devui_put_u32(b4, retry);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ERROR_CODE, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_RETRY_AFTER_MS, b4, 4);
    feed(c, DEVUI_T_ERROR, 0, session, id, p, u);
}

/* The 4429 of a CODE (spec §6.4, one a minute; F2 T12.8): the code is not dropped, it goes again, the same one with
 * what it has left, once RETRY_AFTER_MS passed; a 4429 of another frame or session, or of the last connection, sends
 * nothing again. Before the fix, the code the serial showed was never sent again until its renewal 590 s later. */
static void test_pair_code_4429_sent_again(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    char code[9];
    uint64_t t0;
    uint32_t id;
    int last = -1;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    f.n_sent = 0;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    memcpy(code, f.pair_code, 9);
    id = sent_hdr(last).id;
    t0 = f.now;
    feed_error(c, 0, id + 1u, DEVUI_CODE_QUOTA, 30000); /* another id: not this CODE's */
    feed_error(c, 1, id, DEVUI_CODE_QUOTA, 30000);      /* a session's DATA, not the CODE */
    f.now = t0 + 60000u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1);
    feed_error(c, 0, id, DEVUI_CODE_QUOTA, 30000); /* this CODE's: again after 30 s */
    CHECK(strstr(f.log, "refused with 4429") != NULL && f.err_code == DEVUI_CODE_QUOTA);
    f.now = t0 + 60000u + 29999u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1);
    f.now += 1u;
    devui_conn_tick(c);
    last = -1;
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 2 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 1);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_CODE, &t) && memcmp(t.value, code, 8) == 0);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_TTL_S, &t) && devui_get_u16(t.value) == 510);
    f.now += 100000u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 2); /* once */
    /* no RETRY_AFTER_MS: a minute; and a 4429 of the last connection waits for nothing after a reconnection */
    id = sent_hdr(last).id;
    feed_error(c, 0, id, DEVUI_CODE_QUOTA, 0);
    f.now += 59999u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 2);
    f.now += 1u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 3);
    devui_conn_on_closed(c, 0);
    f.n_sent = 0;
    connect_with(c, false, BASE); /* the HELLO_ACK sends it again by itself */
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    feed_error(c, 0, id, DEVUI_CODE_QUOTA, 1000); /* the id of a frame of the last connection */
    f.now += 2000u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1);
    devui_conn_deinit(c);
    free(c);
}

/* A new boot of the same device: the storage stays, the monotonic clock starts again, the cloud's clock goes on. */
static void reboot_later(devui_conn_t *c, uint64_t later_ms)
{
    devui_conn_deinit(c);
    f.now = 1000;
    f.challenge_ms += later_ms;
    f.n_sent = 0;
    memset(f.pair_counts, 0, sizeof f.pair_counts);
    f.log[0] = '\0';
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
}

/* The code across a reboot (F2 T12.8): stored with its end in the cloud's time (SERVER_TIME_MS of the CHALLENGE), it
 * comes back after a reboot when it has more than 60 s left, as on a reconnection: the same CODE with the TTL it has
 * left, no new code, so the link given out before the reboot still pairs and no 4429 comes. Asked offline before the
 * new boot's CHALLENGE, it is the code handed out (F2 ble-pos: until then a new code was born and gave way to it at the
 * CHALLENGE, and the link handed out offline died), and the CHALLENGE keeps it, or puts a new one in its place when it
 * has 60 s or less left. Never with an owner, never once used, never 60 s or less left. */
static void test_pair_code_across_reboot(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    char code[9];
    uint64_t srv0;
    int last = -1;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    srv0 = f.challenge_ms;
    f.now += 5000u; /* the code is born 5 s after the CHALLENGE */
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    CHECK(f.has_code && f.code_stores == 1 && memcmp(f.store_code, code, 8) == 0);
    CHECK(devui_get_u64(f.store_code + 8) == srv0 + 5000u + 600000u);

    /* the app asks when online (the LED example): the same code, 600 - 5 - 25 = 570 s left, and no new one */
    reboot_later(c, 30000u); /* the CHALLENGE of the new boot comes 30 s (cloud's) after the first */
    connect_with(c, false, BASE);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 0);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    CHECK(strcmp(f.pair_code, code) == 0 && f.pair_ttl == 575 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 1);
    CHECK(f.pair_has_url && strstr(f.pair_url, code) != NULL);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_CODE, &t) && memcmp(t.value, code, 8) == 0);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_TTL_S, &t) && devui_get_u16(t.value) == 575);
    CHECK(f.code_stores == 1 && strstr(f.log, "taken back") != NULL); /* not written again */

    /* the app asks before connecting (offline): the kept code itself is handed out, with the most it can have, and
     * its URL; the CHALLENGE keeps it and tells what it has left (the same code), and it goes as a resend */
    reboot_later(c, 10000u);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) == 0 && f.pair_ttl == 600);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 1 && f.pair_has_url && strstr(f.pair_url, code) != NULL);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0 && f.code_stores == 1); /* offline: nothing sent nor written */
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) == 0); /* asked again: the same */
    connect_with(c, false, BASE);
    CHECK(strcmp(f.pair_code, code) == 0 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 3 && f.pair_ttl == 565);
    last = -1;
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_CODE, &t) && memcmp(t.value, code, 8) == 0);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_TTL_S, &t) && devui_get_u16(t.value) == 565);
    CHECK(f.code_stores == 1 && memcmp(f.store_code, code, 8) == 0);
    CHECK(strstr(f.log, "still valid") != NULL);

    /* 61 s left still comes back; 60 s left does not (DEVUI_PAIR_RESEND_MIN_MS), and the new code is stored */
    reboot_later(c, 504000u); /* end - cloud's now at the CHALLENGE = 605 000 - 30 000 - 10 000 - 504 000 = 61 000 */
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) == 0 && f.pair_ttl == 61);
    reboot_later(c, 1000u); /* 60 s left */
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) != 0 && f.pair_ttl == 600);
    CHECK(f.code_stores == 2 && memcmp(f.store_code, f.pair_code, 8) == 0);
    memcpy(code, f.pair_code, 9);

    /* used (PAIR RESULT 0): zeros stored, so the next boot has none */
    feed_pair_result(c, 3, 0);
    CHECK(f.code_stores == 3 && f.store_code[0] == 0u);
    reboot_later(c, 1000u);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) != 0 && f.pair_ttl == 600);
    memcpy(code, f.pair_code, 9);

    /* paired while it was off: the HELLO_ACK with an owner drops the stored code, and nothing comes back */
    reboot_later(c, 1000u);
    connect_with(c, true, BASE);
    CHECK(f.store_code[0] == 0u && c->kept_code[0] == '\0');
    reboot_later(c, 1000u);
    CHECK(c->kept_code[0] == '\0' && !c->store_has_code);

    /* a stored end further ahead than a new code's TTL (another clock): not taken back */
    memcpy(f.store_code, code, 8);
    devui_put_u64(f.store_code + 8, f.challenge_ms + 1000u + 601000u);
    f.has_code = 1;
    reboot_later(c, 1000u);
    f.has_owner = 0; /* back in the limbo */
    c->owner = 0;
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) != 0 && f.pair_ttl == 600);
    devui_conn_deinit(c);
    free(c);
}

/* The stored code leaves the flash (the review of F2 T12.8): at the factory reset (devui_conn_unpair), when the earlier
 * boot's code runs out unused, and when a renewal fails at the entropy guard; a 4429 with a RETRY_AFTER_MS of 1 ms
 * sends the code again only after DEVUI_PAIR_RETRY_MIN_MS. */
static void test_pair_code_off_the_flash(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    char code[9];
    uint32_t id;
    int last = -1;

    /* the factory reset: the stored code goes with the identity */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && f.store_code[0] != 0u);
    memcpy(code, f.pair_code, 9);
    CHECK(devui_conn_unpair(c) == DEVUI_OK);
    CHECK(f.store_code[0] == 0u && !c->store_has_code);
    reboot_later(c, 20000u);
    CHECK(c->kept_code[0] == '\0');
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) != 0 && f.pair_ttl == 600);
    devui_conn_deinit(c);

    /* the earlier boot's code, never asked for again: it stays while it could come back, then leaves the flash */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    reboot_later(c, 30000u);
    connect_with(c, false, BASE); /* 570 s left at this CHALLENGE */
    f.now += 509000u;             /* 61 s left */
    devui_conn_tick(c);
    CHECK(c->store_has_code && memcmp(f.store_code, code, 8) == 0);
    f.now += 1000u; /* 60 s left: it never comes back, and leaves the flash */
    devui_conn_tick(c);
    CHECK(!c->store_has_code && f.store_code[0] == 0u && c->kept_code[0] == '\0');
    devui_conn_deinit(c);

    /* the renewal refused by the entropy guard: pairing stops, and the code it renewed leaves the flash */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && f.store_code[0] != 0u);
    f.rng_fail = 1;
    f.now = c->pair_expires;
    devui_conn_tick(c);
    CHECK(!c->pair_active && f.store_code[0] == 0u && !c->store_has_code);
    devui_conn_deinit(c);

    /* a 4429 with RETRY_AFTER_MS = 1: the code goes again after 1 s, not after 1 ms */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    f.n_sent = 0;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    id = sent_hdr(last).id;
    feed_error(c, 0, id, DEVUI_CODE_QUOTA, 1);
    f.now += DEVUI_PAIR_RETRY_MIN_MS - 1u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1);
    f.now += 1u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 2);
    devui_conn_deinit(c);
    free(c);
}

/* A SERVER_TIME_MS past INT64_MAX (a hostile or broken cloud): the cloud's time of the stored code is kept modulo 2^64,
 * so no signed sum overflows (UBSan aborts on one), and pairing goes on. */
static void test_pair_code_hostile_server_time(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    f.challenge_ms = 0x8000000000000000ull;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && c->store_has_code);
    reboot_later(c, 1000u);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && c->pair_active);
    devui_conn_deinit(c);
    free(c);
}

static devui_conn_t *begin_on_ready;
static int begin_rc;

static void e_state_begin(void *ctx, devui_conn_state_t st)
{
    e_state(ctx, st);
    if (st == DEVUI_CONN_READY && begin_on_ready != NULL) {
        begin_rc = devui_conn_pair_begin(begin_on_ready);
    }
}

/* The app asks for a code in the state event of READY: the base and the owner of that HELLO_ACK already count, and
 * the code goes once, not again for the HELLO_ACK (two CODE in a minute would be a 4429). */
static void test_pair_begin_on_ready(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    ev.state = e_state_begin;
    begin_on_ready = c;
    begin_rc = 1;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(begin_rc == DEVUI_OK && count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 1 && f.pair_has_url);
    devui_conn_on_closed(c, 0);
    f.n_sent = 0;
    connect_with(c, true, BASE);
    CHECK(begin_rc == DEVUI_ERR_OWNED && count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0);
    begin_on_ready = NULL;
    devui_conn_deinit(c);
    free(c);
}

/* BUTTON: the presses counted, CONFIRM 5 s after the last one or at the window's end, one per BUTTON. */
static void test_pair_button(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    uint64_t start;
    int i, last = -1;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_confirm(c) == DEVUI_ERR_STATE); /* no BUTTON open */
    feed_pair_button(c, 3, 60);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_BUTTON] == 1 && f.pair_ttl == 60);
    f.n_sent = 0;
    CHECK(devui_conn_pair_confirm(c) == 1);
    f.now += 1000;
    CHECK(devui_conn_pair_confirm(c) == 2);
    f.now += 1000;
    CHECK(devui_conn_pair_confirm(c) == 3);
    f.now += DEVUI_PAIR_CONFIRM_AFTER_MS - 1u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CONFIRM, NULL) == 0);
    f.now += 1;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CONFIRM, &last) == 1);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_PRESSES, &t) && t.value[0] == 3);
    CHECK(last >= 0 && sent_hdr(last).id == 2 && sent_hdr(last).session == 0);
    f.now += 10000;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CONFIRM, NULL) == 1); /* one per BUTTON */
    CHECK(devui_conn_pair_confirm(c) == DEVUI_ERR_STATE);

    /* pressing every 4 s until the window ends: CONFIRM at the end, every press counted */
    feed_pair_button(c, 4, 60);
    start = f.now;
    f.n_sent = 0;
    for (i = 0; i < 15; i++) {
        CHECK(devui_conn_pair_confirm(c) == i + 1);
        f.now += 4000;
        devui_conn_tick(c);
        CHECK(count_pair(DEVUI_PAIR_OP_CONFIRM, NULL) == (i == 14 ? 1 : 0));
    }
    CHECK(f.now == start + 60000u);
    last = -1;
    CHECK(count_pair(DEVUI_PAIR_OP_CONFIRM, &last) == 1);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_PRESSES, &t) && t.value[0] == 15);

    /* no press in a window of 30 s: it closes at its end, with no CONFIRM */
    feed_pair_button(c, 5, 30);
    CHECK(f.pair_ttl == 30);
    f.n_sent = 0;
    f.now += 29999;
    devui_conn_tick(c);
    CHECK(c->button_open);
    f.now += 1;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CONFIRM, NULL) == 0 && !c->button_open);

    /* the connection falls with presses counted: no CONFIRM on the next one */
    feed_pair_button(c, 6, 60);
    CHECK(devui_conn_pair_confirm(c) == 1);
    devui_conn_on_closed(c, 0);
    f.n_sent = 0;
    connect_with(c, false, BASE);
    f.now += 6000;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CONFIRM, NULL) == 0);
    devui_conn_deinit(c);
    free(c);
}

/* F3 T5.5 (spec §13c.10, P76): the HELLO carries KEY_STORE, the port's scheme then its signals, before the SIGNATURE;
 * a scheme the port never set goes as NVS with no signal; the 1.0 mode, as a 1.0 device, sends none. PAIR_RESULT 4
 * (below the product's minimum) leaves the device in the limbo with its code, logged by name. */
static void test_key_store_and_result_4(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static const struct {
        uint8_t scheme, signals, proto10;
        uint8_t want[2];
    } passes[] = {
        {DEVUI_KEY_STORE_FACTORY_HMAC, DEVUI_KEY_SIG_FLASH_ENC | DEVUI_KEY_SIG_SECURE_BOOT, 0, {4, 3}},
        {DEVUI_KEY_STORE_FACTORY_ECDSA, DEVUI_KEY_SIG_EFUSE_VIRTUAL, 0, {5, 4}},
        {0, 0x07, 0, {1, 0}}, /* never set by the port */
        {DEVUI_KEY_STORE_NVS_ENC, DEVUI_KEY_SIG_FLASH_ENC, 1, {0, 0}},
    };
    size_t i;
    CHECK(DEVUI_TLV_KEY_STORE == 0x16u && DEVUI_PAIR_RESULT_KEY_LEVEL == 4u);
    for (i = 0; i < sizeof passes / sizeof passes[0]; i++) {
        const uint8_t *pl;
        size_t n, off = 0, at_rev = 0, at_ks = 0, at_sig = 0;
        devui_tlv_t t;
        setup();
        cfg.key_scheme = passes[i].scheme;
        cfg.key_signals = passes[i].signals;
        cfg.proto_1_0 = passes[i].proto10 != 0;
        CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
        devui_conn_start(c, DEVUI_START_DELIBERATE);
        f.now += 2001;
        devui_conn_tick(c);
        devui_conn_on_open(c);
        feed_challenge(c, 1);
        pl = f.sent[0].buf + DEVUI_HDR_SIZE;
        n = f.sent[0].len - DEVUI_HDR_SIZE;
        if (passes[i].proto10) {
            CHECK(!find_tlv(pl, n, DEVUI_TLV_KEY_STORE, &t));
        } else {
            CHECK(find_tlv(pl, n, DEVUI_TLV_KEY_STORE, &t) && t.len == 2 && memcmp(t.value, passes[i].want, 2) == 0);
            while (off + 3 <= n) {
                uint16_t l = devui_get_u16(pl + off + 1);
                if (pl[off] == DEVUI_TLV_CHIP_REV) {
                    at_rev = off + 1;
                } else if (pl[off] == DEVUI_TLV_KEY_STORE) {
                    at_ks = off + 1;
                } else if (pl[off] == DEVUI_TLV_SIGNATURE) {
                    at_sig = off + 1;
                }
                off += 3u + l;
            }
            CHECK(at_rev != 0 && at_rev < at_ks && at_ks < at_sig); /* signed with the rest of the HELLO */
        }
        devui_conn_deinit(c);
    }
    /* PAIR_RESULT 4: still in the limbo, the code kept and renewed as with 1 to 3 */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    feed_pair_result(c, 3, DEVUI_PAIR_RESULT_KEY_LEVEL);
    CHECK(c->pair_active && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0);
    CHECK(strstr(f.log, "pairing refused: the key protection is below the product minimum (PAIR_RESULT 4)") != NULL);
    CHECK(c->state == DEVUI_CONN_READY && f.last_close == 0);
    devui_conn_deinit(c);
    free(c);
}

/* RESULT 1 changes nothing; RESULT 0 ends the code, and PAIRED comes with the HELLO_ACK of the owner after the GOAWAY
 * (P35); 4410, or a HELLO_ACK of the limbo after one of an owner, gives UNPAIRED once. */
static void test_pair_result_paired_unpaired(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    feed_pair_result(c, 3, 1);
    CHECK(c->pair_active && strstr(f.log, "PAIR_RESULT 0x01") != NULL);
    feed_pair_result(c, 4, 0);
    CHECK(!c->pair_active && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0);
    f.n_sent = 0;
    f.now += 600000; /* the code was used: never renewed, even if the GOAWAY is late */
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0);
    feed_u32_tlv(c, DEVUI_T_GOAWAY, 5, DEVUI_TLV_RECONNECT_WITHIN_MS, 0);
    devui_conn_tick(c);
    CHECK(f.last_close == DEVUI_CODE_GOING_AWAY);
    devui_conn_on_closed(c, DEVUI_CODE_GOING_AWAY);
    CHECK(c->deadline == f.now); /* at once */
    f.n_sent = 0;
    connect_with(c, true, BASE);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0);
    f.now += 600000; /* no renewal after the pairing */
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0);
    /* unlinked by the cloud: UNPAIRED once, not again at the HELLO_ACK of the limbo */
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1);
    connect_with(c, false, BASE);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1);
    /* owner, then the limbo in a HELLO_ACK */
    devui_conn_on_closed(c, 0);
    connect_with(c, true, BASE);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 2);
    devui_conn_on_closed(c, 0);
    connect_with(c, false, BASE);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 2);
    devui_conn_deinit(c);
    /* the first HELLO_ACK of the boot tells nothing new */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0 && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0);
    devui_conn_deinit(c);
    free(c);
}

/* The reset (spec §6.4): UNPAIR with its SIGNATURE (F3 T4.13, P75), then the close with 1000, and no more attempts;
 * offline, nothing. */
static void test_unpair(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_hdr_t h;
    devui_tlv_t t;
    uint8_t msg[15 + 16], expect_hash[32];
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, BASE);
    f.n_sent = 0;
    memset(f.signed_hash, 0, sizeof f.signed_hash);
    CHECK(devui_conn_unpair(c) == DEVUI_OK);
    CHECK(f.n_sent == 1);
    h = sent_hdr(0);
    /* one TLV, the SIGNATURE (64 B): the fake sign's hash || hash, over SHA-256("devui.1/unpair\0" || device_id) */
    CHECK(h.type == DEVUI_T_UNPAIR && h.session == 0 && h.id == 2 && h.flags == 0 &&
          f.sent[0].len == DEVUI_HDR_SIZE + 3u + 64u);
    memcpy(msg, "devui.1/unpair", 15); /* with its NUL */
    memcpy(msg + 15, c->device_id, 16);
    test_sha256(msg, sizeof msg, expect_hash);
    CHECK(DEVUI_UNPAIR_MSG_LEN == sizeof msg);
    CHECK(sent_tlv(0, DEVUI_TLV_SIGNATURE, &t) && t.len == 64 && memcmp(t.value, expect_hash, 32) == 0 &&
          memcmp(t.value + 32, expect_hash, 32) == 0 && memcmp(f.signed_hash, expect_hash, 32) == 0);
    CHECK(f.closes == 1 && f.last_close == DEVUI_CODE_NORMAL && f.close_after == 1); /* closed after the UNPAIR */
    CHECK(c->state == DEVUI_CONN_STOPPED);
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    f.connects = 0;
    f.now += 7200000u;
    devui_conn_tick(c);
    CHECK(f.connects == 0);
    devui_conn_deinit(c);
    setup(); /* offline: nothing to send, nothing to close */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_unpair(c) == DEVUI_ERR_STATE && f.n_sent == 0 && f.closes == 0);
    devui_conn_deinit(c);
    /* the signature fails: logged, and the UNPAIR still goes, without it, and the close with 1000 (the reset never
     * stays undone) */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, BASE);
    f.n_sent = 0;
    f.log[0] = '\0';
    f.sign_fail = 1;
    CHECK(devui_conn_unpair(c) == DEVUI_OK && f.n_sent == 1);
    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_UNPAIR && h.id == 2 && f.sent[0].len == DEVUI_HDR_SIZE);
    CHECK(strstr(f.log, "UNPAIR signature failed") != NULL);
    CHECK(f.closes == 1 && f.last_close == DEVUI_CODE_NORMAL && f.close_after == 1 && c->state == DEVUI_CONN_STOPPED);
    devui_conn_deinit(c);
    free(c);
}

/* The signed UNPAIR behind a message the transport refused in part (F3 T4.13, P75): the rest of the message goes first,
 * built in txbuf, and the UNPAIR's SIGNATURE, put there only after it, goes whole. */
static void test_unpair_after_held(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t msg[20], umsg[DEVUI_UNPAIR_MSG_LEN], expect_hash[32];
    devui_hdr_t h;
    devui_tlv_t t;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 16, 1000); /* 8 B of payload per frame */
    open_session(c, 1, 3);
    memset(msg, 0x5A, sizeof msg);
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 32; /* two pieces of 16 B; the third is held */
    CHECK(devui_conn_send(c, 1, 0, msg, sizeof msg) == DEVUI_OK);
    CHECK(f.n_sent == 2 && devui_conn_tx_waiting(c));
    f.room = 1000;
    f.n_sent = 0;
    CHECK(devui_conn_unpair(c) == DEVUI_OK && f.n_sent == 2);
    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_DATA && h.session == 1 && h.id == 2 && f.sent[0].len == DEVUI_HDR_SIZE + 4u);
    h = sent_hdr(1);
    CHECK(h.type == DEVUI_T_UNPAIR && h.session == 0 && h.id == 3 && f.sent[1].len == DEVUI_HDR_SIZE + 3u + 64u);
    devui_unpair_message(umsg, c->device_id);
    test_sha256(umsg, sizeof umsg, expect_hash);
    CHECK(sent_tlv(1, DEVUI_TLV_SIGNATURE, &t) && t.len == 64 && memcmp(t.value, expect_hash, 32) == 0 &&
          memcmp(t.value + 32, expect_hash, 32) == 0);
    CHECK(f.closes == 1 && f.last_close == DEVUI_CODE_NORMAL && f.close_after == 2);
    devui_conn_deinit(c);
    free(c);
}

static void connect_gen(devui_conn_t *c, bool owned, uint32_t gen); /* below, with the change of owner */

/* The UNPAIR of a device that keeps its ownership generation (P78, F3 T5.4): the SIGNATURE is over
 * "devui.1/unpair\0" || device_id || OWNER_GEN (u32 LE), so with a factory identity (the same device_id after the reset)
 * the signature of one ownership's reset never resets the next; with none kept, over the P75's message (the control). */
static void test_unpair_with_generation(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t gmsg[DEVUI_UNPAIR_GEN_MSG_LEN], umsg[DEVUI_UNPAIR_MSG_LEN], gen_hash[32], plain_hash[32];
    devui_tlv_t t;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, BASE);
    c->owner_gen = 0x01020304u;
    f.n_sent = 0;
    CHECK(devui_conn_unpair(c) == DEVUI_OK && f.n_sent == 1);
    memcpy(gmsg, "devui.1/unpair", 15); /* with its NUL */
    memcpy(gmsg + 15, c->device_id, 16);
    gmsg[31] = 0x04; /* the generation, little-endian */
    gmsg[32] = 0x03;
    gmsg[33] = 0x02;
    gmsg[34] = 0x01;
    test_sha256(gmsg, sizeof gmsg, gen_hash);
    devui_unpair_message(umsg, c->device_id);
    test_sha256(umsg, sizeof umsg, plain_hash);
    CHECK(memcmp(gen_hash, plain_hash, 32) != 0);
    CHECK(sent_tlv(0, DEVUI_TLV_SIGNATURE, &t) && t.len == 64 && memcmp(t.value, gen_hash, 32) == 0);
    devui_conn_deinit(c);
    /* the control: no generation kept, the P75's message */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, BASE);
    c->owner_gen = 0u;
    f.n_sent = 0;
    CHECK(devui_conn_unpair(c) == DEVUI_OK && f.n_sent == 1);
    CHECK(sent_tlv(0, DEVUI_TLV_SIGNATURE, &t) && t.len == 64 && memcmp(t.value, plain_hash, 32) == 0);
    devui_conn_deinit(c);
    /* a firmware with no owner key (cfg.n_owner_keys 0) keeps the generation of its HELLO_ACK too, unsigned (the F2's
     * rule), and signs over it: such a device with a factory identity is not left on the message with no generation,
     * which the api takes only from a device_id never reset (review of the P78) */
    setup();
    CHECK(cfg.n_owner_keys == 0u);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 0x01020304u);
    CHECK(c->state == DEVUI_CONN_READY && c->owner_gen == 0x01020304u);
    f.n_sent = 0;
    CHECK(devui_conn_unpair(c) == DEVUI_OK && f.n_sent == 1);
    CHECK(sent_tlv(0, DEVUI_TLV_SIGNATURE, &t) && t.len == 64 && memcmp(t.value, gen_hash, 32) == 0);
    devui_conn_deinit(c);
    free(c);
}

/* What is ignored goes to the log (P7): a reserved type, and a PAIR operation this version does not know. The 1.0 mode
 * (control of F1 T1.4) announces 1.0 and ignores PAIR as an unknown type, logging it. */
static void test_unknown_logged_and_1_0_mode(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    f.log[0] = '\0';
    f.n_sent = 0;
    feed(c, 0x62, 0, 0, 3, NULL, 0); /* NOTIFY, still reserved (0x60, AUDIT, goes only up since F3 T2.1) */
    CHECK(strstr(f.log, "unknown frame type 0x62 ignored") != NULL && f.n_sent == 0);
    feed_pair(c, 4, 9, 0, NULL, 0);
    CHECK(strstr(f.log, "unknown PAIR operation 0x09 ignored") != NULL && f.n_sent == 0);
    feed_pair_button(c, 5, 60); /* control: in 1.1 the same PAIR is handled */
    CHECK(f.pair_counts[DEVUI_PAIR_EV_BUTTON] == 1);
    devui_conn_deinit(c);

    setup();
    cfg.proto_1_0 = true;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now = c->deadline;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    CHECK(f.n_sent == 1 && sent_tlv(0, DEVUI_TLV_PROTO_VERSION, &t) && t.value[0] == 1 && t.value[1] == 0);
    feed_hello_ack_pair(c, 2, false, BASE);
    f.log[0] = '\0';
    f.n_sent = 0;
    feed_pair_button(c, 3, 60);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_BUTTON] == 0 && f.n_sent == 0);
    CHECK(strstr(f.log, "unknown frame type 0x40 ignored") != NULL);
    {
        static uint8_t big[1100]; /* above MAX_RX_FRAME (1024): 4413 before the type, as for any frame (§3.4) */
        memset(big, 0, sizeof big);
        feed(c, DEVUI_T_PAIR, 0, 0, 4, big, sizeof big);
        CHECK(count_errors(DEVUI_CODE_TOO_LARGE, 0, 4) == 1);
    }
    f.n_sent = 0;
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_STATE && f.n_sent == 0);
    CHECK(devui_conn_unpair(c) == DEVUI_ERR_STATE && f.n_sent == 0);
    devui_conn_deinit(c);
    free(c);
}

/* --- decisions of 14/10 ------------------------------------------------------------------------------------------- */

/* The distinct first-attempt delays after a power-on (U[0, 5 s]) in n draws. */
static int start_spread(devui_conn_t *c, int n)
{
    uint64_t seen[64];
    int i, j, distinct = 0;
    for (i = 0; i < n && i < 64; i++) {
        uint64_t d;
        devui_conn_start(c, DEVUI_START_POWER_ON);
        d = c->deadline - f.now;
        for (j = 0; j < distinct && seen[j] != d; j++) {
        }
        if (j == distinct) {
            seen[distinct++] = d;
        }
    }
    return distinct;
}

/* The distinct delays after a close with 4403 (U[0.5, 1.5] h) in n connections. */
static int revoked_spread(devui_conn_t *c, int n)
{
    uint64_t seen[64];
    int i, j, distinct = 0;
    for (i = 0; i < n && i < 64; i++) {
        uint64_t d;
        connect_with(c, false, NULL); /* the limbo, so pairing is not refused for an owner */
        devui_conn_on_closed(c, DEVUI_CODE_REVOKED);
        d = c->deadline - f.now;
        for (j = 0; j < distinct && seen[j] != d; j++) {
        }
        if (j == distinct) {
            seen[distinct++] = d;
        }
    }
    return distinct;
}

/* Decision 1 of 14/10: the entropy guard is for the code (and, in the port, the key), not for the jitter. With the
 * guard refusing (the P4 without adc_hold) the jitter still varies, from the common RNG, and no code is born; the
 * control: without the common RNG, the jitter falls back on the guarded one and is the middle of the range every
 * time, the fleet coming back all at once. */
static void test_jitter_without_guard(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    char code[9];
    int start_n, revoked_n;
    setup();
    hal.crypto.random_common = c_random_common;
    f.rng_fail = 1;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    start_n = start_spread(c, 20);
    revoked_n = revoked_spread(c, 20);
    CHECK(start_n >= 18 && revoked_n >= 18 && f.common_draws >= 40);
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_NO_ENTROPY && c->pair_code[0] == '\0' && !c->pair_active);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 0);
    CHECK(devui_pair_code(&hal.crypto, code) == DEVUI_ERR_NO_ENTROPY && code[0] == '\0');
    printf("jitter without the guard: %d and %d distinct delays in 20 draws each\n", start_n, revoked_n);
    devui_conn_deinit(c);

    setup(); /* control: no common RNG, the guard refusing */
    f.rng_fail = 1;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    start_n = start_spread(c, 20);
    revoked_n = revoked_spread(c, 20);
    CHECK(start_n == 1 && revoked_n == 1);
    CHECK(c->deadline - f.now == 3600000u); /* U[0.5, 1.5] h at the middle */
    printf("control, the guarded RNG refusing: %d and %d distinct delays\n", start_n, revoked_n);
    devui_conn_deinit(c);

    setup(); /* the guard met: the code is born from the guarded RNG, and the jitter never draws from it */
    hal.crypto.random_common = c_random_common;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(start_spread(c, 10) >= 9 && revoked_spread(c, 10) >= 9 && f.guard_draws == 0);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && f.guard_draws == 1 && strlen(c->pair_code) == 8);
    devui_conn_deinit(c);
    free(c);
}

/* Decision 2 of 14/10: the factory reset keeps the clock floor and erases the rest. */
static void test_reset_keeps_floor(void)
{
    CHECK(devui_reset_keeps_key(DEVUI_STORE_FLOOR_KEY));
    CHECK(devui_reset_keeps_key("floor")); /* the name the ESP-IDF port has used since T4.2 */
    CHECK(!devui_reset_keeps_key("key"));
    CHECK(!devui_reset_keeps_key(DEVUI_STORE_WINDOW_KEY));
    CHECK(!devui_reset_keeps_key(DEVUI_STORE_PAIR_BASE_KEY));
    CHECK(!devui_reset_keeps_key(DEVUI_STORE_OWNER_KEY));
    CHECK(devui_reset_keeps_key(DEVUI_STORE_OWNER_KEYS_KEY)); /* P72 A1: never back to a key the cloud retired */
    CHECK(!devui_reset_keeps_key(DEVUI_STORE_OWNER_GEN_KEY));
    CHECK(devui_reset_keeps_key(DEVUI_STORE_RESET_KEY)); /* the reset the cloud has not confirmed yet */
    CHECK(!devui_reset_keeps_key("floor2") && !devui_reset_keeps_key("flo") && !devui_reset_keeps_key(""));
}

/* F1 T2.12 (Q24): the floor rises at most 397 days per leaf; a leaf further ahead is accepted but leaves it. */
static void test_floor_next(void)
{
    const int64_t day = 86400;
    const int64_t floor = 1792022400;          /* 2026-10-15 00:00:00 UTC, a build date */
    const int64_t int_a = 1949609449;          /* notAfter of the F0's test intermediate (2031-10-12) */
    const int64_t leaf_2099 = 4070908800;      /* the F0's leaf with notBefore 2099-01-01 (T4.2) */
    const int64_t edge = floor + 397 * day;    /* exactly 397 days above the floor */
    CHECK(DEVUI_FLOOR_MAX_RISE_S == 397 * day);
    CHECK(devui_floor_next(floor, edge, 0) == edge);          /* the edge itself rises */
    CHECK(devui_floor_next(floor, edge + 1, 0) == floor);     /* one second more: the floor stays */
    CHECK(devui_floor_next(floor, edge, int_a) == edge);      /* the edge is below the intermediate's notAfter */
    CHECK(devui_floor_next(floor, edge + 1, int_a) == floor);
    CHECK(devui_floor_next(floor, floor + 1, int_a) == floor + 1);
    CHECK(devui_floor_next(floor, floor, int_a) == floor);    /* never down, nor to the same */
    CHECK(devui_floor_next(floor, floor - day, int_a) == floor);
    CHECK(devui_floor_next(floor, 0, 0) == floor);
    /* the control of the F0: the leaf of 2099 took the floor to the intermediate's notAfter; now it leaves it */
    CHECK(devui_floor_next(floor, leaf_2099, int_a) == floor);
    CHECK(devui_floor_next(int_a - 100 * day, leaf_2099, int_a) == int_a - 100 * day);
    /* the intermediate's cap still holds within the 397 days */
    CHECK(devui_floor_next(floor, floor + 200 * day, floor + 100 * day) == floor + 100 * day);
    CHECK(devui_floor_next(floor, floor + 200 * day, 0) == floor + 200 * day);
    /* the same far leaf at every connection never walks the floor up */
    {
        int64_t f2 = floor;
        int i;
        for (i = 0; i < 20; i++) {
            f2 = devui_floor_next(f2, leaf_2099, int_a);
        }
        CHECK(f2 == floor);
    }
    /* renewed leaves, each within 397 days of the last floor, move it along */
    CHECK(devui_floor_next(devui_floor_next(floor, edge, 0), edge + 397 * day, 0) == edge + 397 * day);
    /* a floor near the end of int64_t (a stored value the port never wrote): no overflow in the 397-day bound */
    CHECK(devui_floor_next(INT64_MAX, 0, 0) == INT64_MAX);
    CHECK(devui_floor_next(INT64_MAX - 5, INT64_MAX, 0) == INT64_MAX);
    CHECK(devui_floor_next(INT64_MAX - DEVUI_FLOOR_MAX_RISE_S, INT64_MAX, 0) == INT64_MAX);
}

/* Review of T2.12 (scope §6.5): a leaf is refused only when it ended before the floor; the edge passes. */
static void test_leaf_expired(void)
{
    const int64_t floor = 1792022400;
    CHECK(devui_leaf_expired(floor - 1, floor));
    CHECK(!devui_leaf_expired(floor, floor)); /* valid up to the floor itself */
    CHECK(!devui_leaf_expired(floor + 1, floor));
    CHECK(!devui_leaf_expired(1826323200, floor)); /* the gateway's leaf of the test setup, 2027-11-16 */
}

/* Decision of 16/10 (DEVUI_EV_CLOCK_SET, scope §6.5): the wall clock is invalid below the floor, and only a server time
 * at or above the floor, and at most DEVUI_FLOOR_MAX_RISE_S above it (decision of 16/10, afternoon), sets it; a valid
 * clock is left alone. */
static void test_clock_needs_set(void)
{
    const int64_t floor = 1792022400; /* 2026-10-16 */
    const uint64_t at = (uint64_t)floor * 1000u;
    CHECK(devui_clock_needs_set(0, floor, at + 5000u));        /* a board just booted, in 1970 */
    CHECK(devui_clock_needs_set(floor - 1, floor, at));        /* below the floor by 1 s; the server at it */
    CHECK(!devui_clock_needs_set(floor, floor, at + 99000u));  /* at the floor: valid */
    CHECK(!devui_clock_needs_set(4070908800, floor, at));      /* years ahead (an SNTP's): left alone */
    CHECK(!devui_clock_needs_set(0, floor, at - 1u));          /* a server time below the floor sets nothing */
    CHECK(devui_clock_needs_set(0, floor, at + 999u));         /* ms below the next second still reach it */
    CHECK(!devui_clock_needs_set(0, floor, 0));
    /* the cap: floor + 397 days, the same as the floor's own rise (devui_floor_next) */
    const uint64_t cap = (uint64_t)(floor + DEVUI_FLOOR_MAX_RISE_S) * 1000u;
    CHECK(devui_clock_needs_set(0, floor, cap));                /* at the cap: set */
    CHECK(devui_clock_needs_set(0, floor, cap + 999u));         /* still the cap's second */
    CHECK(!devui_clock_needs_set(0, floor, cap + 1000u));       /* one second above the cap: not set */
    CHECK(!devui_clock_needs_set(floor - 1, floor, cap + 1000u));
    CHECK(!devui_clock_needs_set(0, floor, UINT64_MAX));        /* far ahead: not set, and no overflow */
    CHECK(devui_clock_needs_set(-1, 0, 1000ull * DEVUI_FLOOR_MAX_RISE_S));   /* a floor of 0: the cap is 397 days */
    CHECK(!devui_clock_needs_set(-1, 0, 1000ull * (DEVUI_FLOOR_MAX_RISE_S + 1)));
}

static void e_server_time(void *ctx, uint64_t ms)
{
    (void)ctx;
    f.server_ms = ms;
    f.server_times++;
    f.sent_at_server_time = f.n_sent;
    f.state_at_server_time = f.n_states > 0 ? f.states[f.n_states - 1] : -1;
}

/* Decision of 16/10: the CHALLENGE's SERVER_TIME_MS goes to the port at each connection, before the HELLO (the port
 * sets the clock with it, devui_esp.c); without the event, the handshake is the same. */
static void test_server_time_at_challenge(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    ev.server_time = e_server_time;
    f.challenge_ms = 1792022400123ull;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    CHECK(c->state == DEVUI_CONN_READY);
    CHECK(f.server_times == 1 && f.server_ms == 1792022400123ull);
    CHECK(f.sent_at_server_time == 0 && f.state_at_server_time == DEVUI_CONN_WAIT_CHALLENGE);
    /* each connection tells its own */
    devui_conn_on_closed(c, 0);
    f.challenge_ms = 1792022460000ull;
    f.n_sent = 0;
    reconnect_ready(c);
    CHECK(c->state == DEVUI_CONN_READY);
    CHECK(f.server_times == 2 && f.server_ms == 1792022460000ull && f.sent_at_server_time == 0);
    /* a CHALLENGE out of its state is a protocol error: no time from it */
    feed_challenge(c, 3);
    CHECK(f.server_times == 2);
    devui_conn_deinit(c);
    /* no event: the same handshake */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    CHECK(c->state == DEVUI_CONN_READY && f.server_times == 0);
    devui_conn_deinit(c);
    free(c);
}

/* A reboot: the same storage, a new connection. */
static void reboot(devui_conn_t *c)
{
    devui_conn_deinit(c);
    memset(f.pair_counts, 0, sizeof f.pair_counts);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
}

/* Decision 3 of 14/10: PAIRED and UNPAIRED from the last owner stored, not only the one in RAM. */
static void test_owner_stored_across_boots(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE); /* a first connection: nothing to tell, the limbo stored */
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0 && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0);
    CHECK(f.has_owner && f.store_owner == 1 && f.owner_stores == 1);
    devui_conn_on_closed(c, 0);
    connect_with(c, false, BASE);
    CHECK(f.owner_stores == 1); /* stored only when it changes */
    /* paired while off, or rebooted before the HELLO_ACK of the owner: told at the first one after the boot */
    reboot(c);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK); /* the limbo stored: a code offline, for the Improv */
    connect_with(c, true, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && f.store_owner == 2 && f.owner_stores == 2);
    /* the same owner after a reboot tells nothing; and pairing is refused before connecting */
    reboot(c);
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_OWNED);
    connect_with(c, true, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0 && f.owner_stores == 2);
    /* unlinked while off: UNPAIRED at the first HELLO_ACK of the limbo after the boot */
    reboot(c);
    connect_with(c, false, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.store_owner == 1 && f.owner_stores == 3);
    /* 4410 stores the limbo: the next boot does not tell it again */
    devui_conn_on_closed(c, 0);
    connect_with(c, true, NULL);
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 2);
    CHECK(f.store_owner == 1 && f.owner_stores == 5);
    reboot(c);
    connect_with(c, false, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0);
    devui_conn_deinit(c);

    setup(); /* control: nothing stored (a new device, or the owner in RAM only, as before 14/10): no PAIRED */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0);
    devui_conn_deinit(c);
    setup(); /* a value the SDK never stores counts as nothing stored */
    f.has_owner = 1;
    f.store_owner = 7;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK && devui_conn_pair_begin(c) == DEVUI_OK);
    connect_with(c, true, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0 && f.store_owner == 2);
    devui_conn_deinit(c);
    free(c);
}

/* Decision 4 of 14/10: a base with a query already gets "&c=", one without gets "?c=". */
static void test_pair_url_with_query(void)
{
    static const char qbase[] = "https://app.thingface.com/pair?lang=pt";
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    char want[256];
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, qbase);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    snprintf(want, sizeof want, "%s&c=%s", qbase, f.pair_code);
    CHECK(f.pair_has_url && strcmp(f.pair_url, want) == 0);
    devui_conn_on_closed(c, 0); /* control: the same path without the query */
    connect_with(c, false, "https://app.thingface.com/pair");
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    snprintf(want, sizeof want, "https://app.thingface.com/pair?c=%s", f.pair_code);
    CHECK(f.pair_has_url && strcmp(f.pair_url, want) == 0);
    devui_conn_deinit(c);
    free(c);
}

/* Decision of 15/10: closed with 4410 (unlinked by the cloud), the device reconnects with the normal backoff (2 s +
 * U[0, 2 s] after a healthy connection), not in about an hour, and lands in the limbo ready to pair again: the
 * HELLO_ACK says OWNED = 0 and a new code goes out. Control: 4403 on the same path still waits U[0.5, 1.5] h. */
static void test_unlinked_reconnects_to_limbo(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint64_t d;
    int connects;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, BASE);
    CHECK(c->state == DEVUI_CONN_READY && devui_conn_pair_begin(c) == DEVUI_ERR_OWNED);
    f.now += 3600000u; /* an hour online: a healthy connection */
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1);
    d = c->deadline - f.now;
    printf("4410: next attempt in %u ms\n", (unsigned)d);
    CHECK(d >= DEVUI_BACKOFF_FLOOR_MS && d <= 2u * DEVUI_BACKOFF_FLOOR_MS);
    connects = f.connects;
    f.now += d - 1u; /* not a millisecond early */
    devui_conn_tick(c);
    CHECK(f.connects == connects && c->state == DEVUI_CONN_WAIT_RETRY);
    f.now += 1u;
    devui_conn_tick(c);
    CHECK(f.connects == connects + 1);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    feed_hello_ack_pair(c, 2, false, BASE); /* the limbo, with the same key */
    CHECK(c->state == DEVUI_CONN_READY);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1); /* told once, at the 4410 */
    f.n_sent = 0;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK); /* what the app does at UNPAIRED: ready to pair again */
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 1);
    devui_conn_deinit(c);

    setup(); /* control: revoked, the same path, about an hour */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, BASE);
    f.now += 3600000u;
    devui_conn_on_closed(c, DEVUI_CODE_REVOKED);
    d = c->deadline - f.now;
    printf("4403 (control): next attempt in %u ms\n", (unsigned)d);
    CHECK(d >= DEVUI_BACKOFF_HOURLY_MS / 2u && d <= DEVUI_BACKOFF_HOURLY_MS / 2u * 3u);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0);
    devui_conn_deinit(c);
    free(c);
}

static void feed_session_open_kind(devui_conn_t *c, uint16_t s, uint32_t id, uint8_t kind)
{
    uint8_t p[16];
    size_t u = 0;
    uint8_t role = 1;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ROLE, &role, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_SESSION_KIND, &kind, 1);
    feed(c, DEVUI_T_SESSION_OPEN, 0, s, id, p, u);
}

/* The SESSION_CLOSE frames sent for this session with this REASON. */
static int count_session_close(uint16_t session, uint16_t reason)
{
    int i, n = 0;
    devui_tlv_t t;
    for (i = 0; i < f.n_sent; i++) {
        if (sent_hdr(i).type == DEVUI_T_SESSION_CLOSE && sent_hdr(i).session == session &&
            sent_tlv(i, DEVUI_TLV_REASON, &t) && devui_get_u16(t.value) == reason) {
            n++;
        }
    }
    return n;
}

/* F3 B18 (decision A4 of 26/10): an API session (SESSION_KIND 2, a call of the HTTP API with a device key) opens as a
 * browser's does, takes a slot, gets its DATA, and its kind reaches the port's event; a SESSION_OPEN with no
 * SESSION_KIND is a browser's (0). The tunnel (1) stays refused: test_tunnel_session_refused. */
static void test_api_session_opens(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t ask[2] = {'o', 'k'};
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, NULL);
    f.n_sent = 0;
    f.session_kind = 0xFFu;
    feed_session_open_kind(c, 3, 3, DEVUI_SESSION_KIND_API);
    CHECK(f.n_sent == 0 && count_session_close(3, DEVUI_CODE_BAD_FRAME) == 0); /* no SESSION_CLOSE: it opened */
    CHECK(f.session_opened == 1 && devui_rx_session_is_open(&c->rx, 3) && f.session_kind == DEVUI_SESSION_KIND_API);
    feed(c, DEVUI_T_DATA, DEVUI_F_REQUEST, 3, 4, ask, 2); /* the caller's payload, as a REQUEST */
    CHECK(f.n_data == 1 && f.data_session == 3 && (f.data_flags & DEVUI_F_REQUEST) != 0);
    CHECK(devui_conn_reply(c, c->conn_seq, 3, 4, 0, ask, 2) == DEVUI_OK);
    feed(c, DEVUI_T_SESSION_CLOSE, 0, 3, 5, NULL, 0);
    CHECK(f.session_opened == 0 && !devui_rx_session_is_open(&c->rx, 3) && f.session_kind == 0);
    open_session(c, 4, 6); /* no SESSION_KIND: a browser's */
    CHECK(f.session_opened == 1 && f.session_kind == DEVUI_SESSION_KIND_BROWSER);
    feed_session_open_kind(c, 5, 7, DEVUI_SESSION_KIND_BROWSER);
    CHECK(f.session_opened == 2 && f.session_kind == DEVUI_SESSION_KIND_BROWSER);
    devui_conn_deinit(c);
    free(c);
}

/* F3 B18, decision B9 of 27/10: the firmware closes a session (devui_conn_session_close). SESSION_CLOSE with its REASON
 * (none for 0), the session ends here at once with no session event (the app asked), its DATA that still comes is 4404,
 * and so is the cloud's close that crosses it (no event either), what of it waits in the queue is dropped; the cloud's receiver
 * takes the frame. Refused: offline, session 0 or above the cloud's, a reason outside the registry, a session not open,
 * and a backlog with no room for it (the session stays open). */
static void test_session_close_by_firmware(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_hdr_t h;
    devui_tlv_t t;
    uint8_t hi[2] = {'h', 'i'}, msg[20];
    uint32_t id;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_session_close(c, 3, DEVUI_CODE_FORBIDDEN) == DEVUI_ERR_STATE); /* offline */
    connect_with(c, true, NULL);
    feed_session_open_kind(c, 3, 3, DEVUI_SESSION_KIND_API); /* a stream of events, or a call */
    CHECK(f.session_opened == 1 && devui_rx_session_is_open(&c->rx, 3));
    f.n_sent = 0;
    CHECK(devui_conn_session_close(c, 0, DEVUI_CODE_FORBIDDEN) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_session_close(c, DEVUI_SESSION_CLOUD_MAX + 1u, DEVUI_CODE_FORBIDDEN) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_session_close(c, 3, 999) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_session_close(c, 3, 5000) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_session_close(c, 9, DEVUI_CODE_FORBIDDEN) == DEVUI_ERR_NOT_OPEN);
    CHECK(f.n_sent == 0 && devui_rx_session_is_open(&c->rx, 3));
    /* the firmware's refusal: 4405 */
    CHECK(devui_conn_session_close(c, 3, DEVUI_CODE_FORBIDDEN) == DEVUI_OK);
    CHECK(f.n_sent == 1 && count_session_close(3, DEVUI_CODE_FORBIDDEN) == 1);
    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_SESSION_CLOSE && h.flags == 0 && h.session == 3 && h.id == c->tx_id);
    CHECK(!devui_rx_session_is_open(&c->rx, 3) && f.session_opened == 1); /* closed, and no event: the app asked */
    {
        /* what the core sends, the cloud's receiver takes, and it closes the session there */
        devui_rx_t rx;
        devui_rx_config_t rc;
        devui_rx_out_t o;
        devui_rx_config_default(&rc, DEVUI_ROLE_CLOUD);
        devui_rx_init(&rx, &rc);
        devui_rx_set_phase(&rx, DEVUI_PHASE_READY);
        CHECK(devui_rx_open_session(&rx, 3));
        devui_rx_feed(&rx, f.sent[0].buf, f.sent[0].len, &o);
        CHECK(o.kind == DEVUI_RX_CONTROL && o.hdr.type == DEVUI_T_SESSION_CLOSE && !devui_rx_session_is_open(&rx, 3));
        devui_rx_deinit(&rx);
    }
    CHECK(devui_conn_session_close(c, 3, DEVUI_CODE_FORBIDDEN) == DEVUI_ERR_NOT_OPEN && f.n_sent == 1);
    /* the cloud's DATA still in flight: 4404, never the app's */
    feed(c, DEVUI_T_DATA, 0, 3, 4, hi, 2);
    CHECK(count_errors(DEVUI_CODE_UNKNOWN_SESSION, 3, 4) == 1 && f.n_data == 0);
    /* the cloud's own close, crossing it: the receiver's 4404, and no event for a session the app no longer has */
    feed(c, DEVUI_T_SESSION_CLOSE, 0, 3, 5, NULL, 0);
    CHECK(count_errors(DEVUI_CODE_UNKNOWN_SESSION, 3, 5) == 1 && f.session_opened == 1);
    /* control: the cloud's close of a session open is the event, as always */
    open_session(c, 4, 6);
    CHECK(f.session_opened == 2);
    feed(c, DEVUI_T_SESSION_CLOSE, 0, 4, 7, NULL, 0);
    CHECK(f.session_opened == 1);
    /* no reason: no REASON (the cloud reads 1000) */
    open_session(c, 5, 8);
    f.n_sent = 0;
    CHECK(devui_conn_session_close(c, 5, 0) == DEVUI_OK && f.n_sent == 1);
    CHECK(sent_hdr(0).type == DEVUI_T_SESSION_CLOSE && sent_hdr(0).session == 5 && !sent_tlv(0, DEVUI_TLV_REASON, &t));
    devui_conn_deinit(c);

    /* a message of the session in the middle (the transport took a piece): the close waits behind it, and the rest of
     * the message is dropped, as for the cloud's close (test_again_session_closed_mid_message) */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 16, 1000);
    open_session(c, 1, 3);
    memset(msg, 4, sizeof msg);
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 16;
    CHECK(devui_conn_send(c, 1, 0, msg, sizeof msg) == DEVUI_OK && f.n_sent == 1);
    CHECK(devui_conn_session_close(c, 1, DEVUI_CODE_FORBIDDEN) == DEVUI_OK && f.n_sent == 1); /* held */
    f.room = 1000;
    devui_conn_tick(c);
    CHECK(f.n_sent == 2 && sent_hdr(1).type == DEVUI_T_SESSION_CLOSE && count_session_close(1, DEVUI_CODE_FORBIDDEN) == 1);
    CHECK(!devui_conn_tx_waiting(c) && c->txq_len == 0);
    devui_conn_deinit(c);

    /* the backlog with no room for the close: refused, the session stays open and the connection with it */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 1, 3);
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 0;
    for (id = 4; id < 4u + DEVUI_CONN_CTLQ / 10u; id++) { /* each ACK takes 2 + 8 B of the backlog */
        feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, id, hi, 2);
    }
    CHECK(f.closes == 0 && c->ctlq_len + 10u > DEVUI_CONN_CTLQ);
    CHECK(devui_conn_session_close(c, 1, DEVUI_CODE_FORBIDDEN) == DEVUI_ERR_QUEUE_FULL);
    CHECK(f.closes == 0 && devui_rx_session_is_open(&c->rx, 1) && f.session_opened == 1);
    devui_conn_deinit(c);
    free(c);
}

/* Review of B18 (devui_conn_session_close): the close from inside the core's own callbacks, as the doc allows (the
 * SESSION_OPEN event and a message's), and the cloud's frames still in flight for the session the device closed. A
 * DATA that comes after the close gives no credit back for it (the cloud dropped the session's window with the
 * SESSION_CLOSE): before, each one took a credit slot that nothing gave back, until the slots of the new sessions ran
 * out and their windows shrank for good. A message whose callback closed its session is not ACKed after the close. */
static devui_conn_t *close_cb_c;
static uint16_t close_cb_on_open; /* the session the SESSION_OPEN callback closes */
static int close_cb_rc;
static void e_session_closing(void *ctx, uint16_t s, bool open, uint8_t role, bool reopened, const uint8_t *user,
                              uint8_t kind)
{
    e_session(ctx, s, open, role, reopened, user, kind);
    if (open && s == close_cb_on_open) {
        close_cb_rc = devui_conn_session_close(close_cb_c, s, DEVUI_CODE_FORBIDDEN);
    }
}
static void e_data_closing(void *ctx, uint16_t s, uint32_t id, uint8_t flags, const uint8_t *d, size_t n)
{
    e_data(ctx, s, id, flags, d, n);
    close_cb_rc = devui_conn_session_close(close_cb_c, s, DEVUI_CODE_FORBIDDEN);
}

static int count_sent(uint8_t type, uint16_t session)
{
    int i, n = 0;
    for (i = 0; i < f.n_sent; i++) {
        if (sent_hdr(i).type == type && sent_hdr(i).session == session) {
            n++;
        }
    }
    return n;
}

static bool has_credit_slot(const devui_conn_t *c, uint16_t session)
{
    size_t i;
    for (i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
        if (c->credit[i].session == session) {
            return true;
        }
    }
    return false;
}

static void test_session_close_in_callbacks_and_late_frames(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t big[1000];
    uint16_t s;
    uint32_t id = 3;
    memset(big, 7, sizeof big);
    setup();
    ev.session = e_session_closing;
    ev.data = e_data_closing;
    close_cb_c = c;
    close_cb_on_open = 5;
    close_cb_rc = 1;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    /* closed inside the SESSION_OPEN event: the frame goes, the session ends, and its DATA is 4404 */
    f.n_sent = 0;
    feed_session_open_kind(c, 5, id++, DEVUI_SESSION_KIND_API);
    CHECK(close_cb_rc == DEVUI_OK && count_session_close(5, DEVUI_CODE_FORBIDDEN) == 1);
    CHECK(!devui_rx_session_is_open(&c->rx, 5) && !has_credit_slot(c, 5));
    feed(c, DEVUI_T_DATA, 0, 5, id, big, sizeof big);
    CHECK(count_errors(DEVUI_CODE_UNKNOWN_SESSION, 5, id) == 1 && f.n_data == 0);
    id++;
    /* the cloud's DATA in flight after the device's close: no credit slot, and no CREDIT, for a session gone; many
     * sessions closed so leave every slot to the sessions that open after them */
    for (s = 10; s < 10u + 2u * DEVUI_RX_MAX_SESSIONS; s++) {
        close_cb_on_open = s;
        feed_session_open_kind(c, s, id++, DEVUI_SESSION_KIND_API);
        CHECK(close_cb_rc == DEVUI_OK && !devui_rx_session_is_open(&c->rx, s));
        feed(c, DEVUI_T_DATA, 0, s, id++, big, sizeof big);
        feed(c, DEVUI_T_DATA, 0, s, id++, big, sizeof big);
        feed(c, DEVUI_T_DATA, 0, s, id++, big, sizeof big); /* above half the window (4096): a CREDIT would go now */
        CHECK(!has_credit_slot(c, s) && count_sent(DEVUI_T_CREDIT, s) == 0);
    }
    f.now += DEVUI_CREDIT_FLUSH_MS + 1u;
    devui_conn_tick(c);
    for (s = 10; s < 10u + 2u * DEVUI_RX_MAX_SESSIONS; s++) {
        CHECK(count_sent(DEVUI_T_CREDIT, s) == 0);
    }
    /* control: a session open still gets its credit back, a slot of its own included */
    close_cb_on_open = 0;
    ev.data = e_data;
    c->ev.data = e_data;
    feed_session_open_kind(c, 40, id++, DEVUI_SESSION_KIND_API);
    CHECK(devui_rx_session_is_open(&c->rx, 40) && has_credit_slot(c, 40));
    f.n_sent = 0;
    feed(c, DEVUI_T_DATA, 0, 40, id++, big, sizeof big);
    feed(c, DEVUI_T_DATA, 0, 40, id++, big, sizeof big);
    feed(c, DEVUI_T_DATA, 0, 40, id++, big, sizeof big);
    CHECK(f.n_data == 3 && count_sent(DEVUI_T_CREDIT, 40) == 1);
    /* closed inside a message's callback: SESSION_CLOSE, and no ACK of the message after it */
    c->ev.data = e_data_closing;
    f.n_sent = 0;
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 40, id, big, 4);
    CHECK(f.n_data == 4 && close_cb_rc == DEVUI_OK && count_session_close(40, DEVUI_CODE_FORBIDDEN) == 1);
    CHECK(count_sent(DEVUI_T_ACK, 40) == 0 && !devui_rx_session_is_open(&c->rx, 40));
    /* control: the ACK of a message whose session stays open goes, as always */
    c->ev.data = e_data;
    open_session(c, 41, ++id);
    f.n_sent = 0;
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 41, ++id, big, 4);
    CHECK(count_sent(DEVUI_T_ACK, 41) == 1);
    devui_conn_deinit(c);
    free(c);
}

/* Decision 5 of 14/10: a tunnel session (SESSION_KIND 1) is refused at once with SESSION_CLOSE, REASON 4400 (§7.1,
 * P45). It never opens, takes no slot, and its DATA is 4404. Widened on 14/10 to every kind but 0 (a browser's). */
static void test_tunnel_session_refused(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_hdr_t h;
    uint8_t hi[2] = {'h', 'i'};
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, NULL); /* an owner: 4 sessions */
    f.n_sent = 0;
    f.log[0] = '\0';
    feed_session_open_kind(c, 3, 3, 1);
    CHECK(f.n_sent == 1 && count_session_close(3, DEVUI_CODE_BAD_FRAME) == 1);
    h = sent_hdr(0);
    CHECK(h.id == 2 && h.flags == 0); /* an origin frame of the device: HELLO took id 1 */
    CHECK(f.session_opened == 0 && !devui_rx_session_is_open(&c->rx, 3));
    CHECK(strstr(f.log, "only browser, API and device sessions") != NULL);
    feed(c, DEVUI_T_DATA, 0, 3, 4, hi, 2);
    CHECK(count_errors(DEVUI_CODE_UNKNOWN_SESSION, 3, 4) == 1 && f.n_data == 0);
    /* a kind this version does not know (4, past another device's 3) is refused the same way */
    f.n_sent = 0;
    feed_session_open_kind(c, 4, 11, 4);
    CHECK(f.n_sent == 1 && count_session_close(4, DEVUI_CODE_BAD_FRAME) == 1);
    CHECK(f.session_opened == 0 && !devui_rx_session_is_open(&c->rx, 4));
    /* control: the same frame with SESSION_KIND 0, a browser's, opens */
    feed_session_open_kind(c, 5, 12, 0);
    CHECK(f.session_opened == 1 && devui_rx_session_is_open(&c->rx, 5));
    /* the sessions full: a tunnel is still 4400; a browser's one too many is 4429 (P11) */
    open_session(c, 6, 13);
    open_session(c, 7, 14);
    open_session(c, 8, 15);
    CHECK(f.session_opened == 4);
    f.n_sent = 0;
    feed_session_open_kind(c, 9, 16, 1);
    feed_session_open_kind(c, 10, 17, 0);
    CHECK(count_session_close(9, DEVUI_CODE_BAD_FRAME) == 1 && count_session_close(10, DEVUI_CODE_QUOTA) == 1);
    CHECK(f.n_sent == 2 && f.session_opened == 4);
    devui_conn_deinit(c);
    free(c);
}

/* Decision 6 of 14/10: an unknown PAIR_OP is ignored by the receiver, as an unknown type (P7), on both sides, after
 * taking its id; the device logs it. Known operations keep their rules. */
static void test_unknown_pair_op_ignored(void)
{
    devui_rx_t rx;
    devui_rx_config_t rc;
    devui_rx_out_t o;
    uint8_t b[64], p[16], op = 9, bad[1] = {DEVUI_PAIR_OP_CODE};
    size_t n, u = 0;
    int side;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_PAIR_OP, &op, 1);
    for (side = 0; side < 2; side++) {
        devui_rx_config_default(&rc, side == 0 ? DEVUI_ROLE_DEVICE : DEVUI_ROLE_CLOUD);
        devui_rx_init(&rx, &rc);
        n = frame(b, DEVUI_T_PAIR, 0, 0, 5, p, u);
        devui_rx_feed(&rx, b, n, &o);
        CHECK(o.kind == DEVUI_RX_IGNORE && o.code == 0 && o.len == u && o.data != NULL);
        devui_rx_feed(&rx, b, n, &o); /* it took id 5: the same id again is 4400 */
        CHECK(o.kind == DEVUI_RX_ERROR && o.code == DEVUI_CODE_BAD_FRAME && o.hdr.id == 5);
        devui_rx_deinit(&rx);
    }
    /* control: a known operation from the wrong side is still 4400 (CODE only goes up) */
    devui_rx_config_default(&rc, DEVUI_ROLE_DEVICE);
    devui_rx_init(&rx, &rc);
    u = 0;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_PAIR_OP, bad, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_PAIR_CODE, "K7Q2M9XD", 8);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_PAIR_TTL_S, "\x58\x02", 2);
    n = frame(b, DEVUI_T_PAIR, 0, 0, 1, p, u);
    devui_rx_feed(&rx, b, n, &o);
    CHECK(o.kind == DEVUI_RX_ERROR && o.code == DEVUI_CODE_BAD_FRAME);
    devui_rx_deinit(&rx);
}

/* --- the change of owner (F2 T6.2, spec §13b.1) ----------------------------------------------------------------- */

/* A HELLO_ACK with OWNED and, when gen is not NULL, an OWNER_GEN of n bytes. */
static void feed_hello_ack_gen(devui_conn_t *c, uint32_t id, bool owned, const uint8_t *gen, uint16_t n)
{
    uint8_t p[32];
    size_t u = 0;
    uint8_t o = (uint8_t)(owned ? 1u : 0u);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &o, 1);
    if (gen != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_GEN, gen, n);
    }
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, id, p, u);
}

/* Up to WAIT_HELLO_ACK (after a close: at the next attempt). */
static void connect_to_ack(devui_conn_t *c)
{
    if (c->state == DEVUI_CONN_STOPPED) {
        devui_conn_start(c, DEVUI_START_DELIBERATE);
    }
    if (f.now < c->deadline) {
        f.now = c->deadline;
    }
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
}

/* Up to READY with this HELLO_ACK; gen 0 = no OWNER_GEN, as a 1.1 cloud. */
static void connect_gen(devui_conn_t *c, bool owned, uint32_t gen)
{
    uint8_t g[4];
    connect_to_ack(c);
    devui_put_u32(g, gen);
    feed_hello_ack_gen(c, 2, owned, gen != 0u ? g : NULL, 4);
}

static void feed_owner_changed(devui_conn_t *c, uint16_t session, uint32_t id, uint32_t gen)
{
    uint8_t p[8], g[4];
    size_t u = 0;
    devui_put_u32(g, gen);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_GEN, g, 4);
    feed(c, DEVUI_T_OWNER_CHANGED, 0, session, id, p, u);
}

/* The generation of the HELLO_ACK: the first one only stored, no event; the same one nothing, also after a reboot; a
 * different one, lower too (a restored backup), the event, before READY, with the new one stored only after the
 * callback returned; without OWNER_GEN (a 1.1 cloud) or with 0, the one stored stays. */
static void test_owner_gen_hello_ack(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t zero[4] = {0, 0, 0, 0};
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u); /* the first owner: stored, no event */
    CHECK(c->state == DEVUI_CONN_READY && f.owner_events == 0 && f.has_gen && f.store_gen == 100u &&
          f.gen_stores == 1);
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, 100u); /* the same: nothing, nor a store */
    CHECK(f.owner_events == 0 && f.gen_stores == 1);
    reboot(c);
    CHECK(c->owner_gen == 100u); /* from the storage */
    connect_gen(c, true, 100u);
    CHECK(f.owner_events == 0 && f.gen_stores == 1);
    /* a change made while off, to a lower generation (a backup restored): the event, by equality, not by order */
    reboot(c);
    f.n_states = 0;
    connect_gen(c, true, 50u);
    CHECK(f.owner_events == 1 && f.owner_ev_gen == 50u);
    CHECK(f.owner_ev_stored == 100u);    /* during the callback the old one is still stored */
    CHECK(f.store_gen == 50u && f.gen_stores == 2); /* and the new one after it */
    /* before READY (the app erases before ONLINE): the last state told at the callback is WAIT_HELLO_ACK */
    CHECK(f.owner_ev_n_states > 0 && f.states[f.owner_ev_n_states - 1] == DEVUI_CONN_WAIT_HELLO_ACK);
    CHECK(f.n_states == f.owner_ev_n_states + 1 && f.states[f.n_states - 1] == DEVUI_CONN_READY);
    /* a 1.1 cloud (no OWNER_GEN), and an OWNER_GEN of 0: as absent, the one stored stays */
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, 0u);
    CHECK(c->state == DEVUI_CONN_READY && f.owner_events == 1 && f.store_gen == 50u && f.gen_stores == 2);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    feed_hello_ack_gen(c, 2, true, zero, 4);
    CHECK(c->state == DEVUI_CONN_READY && f.owner_events == 1 && f.store_gen == 50u && f.gen_stores == 2);
    /* a fall before the store (here: the store fails): the event again at the next HELLO_ACK of the same change */
    devui_conn_on_closed(c, 0);
    f.gen_store_fail = 1;
    connect_gen(c, true, 77u);
    CHECK(f.owner_events == 2 && f.store_gen == 50u);
    f.gen_store_fail = 0;
    reboot(c);
    connect_gen(c, true, 77u);
    CHECK(f.owner_events == 3 && f.owner_ev_gen == 77u && f.store_gen == 77u);
    devui_conn_deinit(c);

    setup(); /* an OWNER_GEN of another size than 4 in the HELLO_ACK: 4400, as any known TLV (§4) */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    f.n_sent = 0;
    feed_hello_ack_gen(c, 2, true, zero, 2);
    CHECK(c->state == DEVUI_CONN_WAIT_HELLO_ACK && count_errors(DEVUI_CODE_BAD_FRAME, 0, 2) == 1 && !f.has_gen);
    devui_conn_deinit(c);
    free(c);
}

/* The frame (connected at the change): the event at a new generation, also with none stored (it only goes on a change
 * made effective); the same generation again, nothing (no event, no ERROR); 4400 with no event for a session other
 * than 0, no OWNER_GEN, one of 2 bytes, one of 0, and in the limbo; before the HELLO_ACK, the close with 4400. */
static void test_owner_changed_frame(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t p[8], g2[2] = {1, 0};
    size_t u = 0;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    open_session(c, 1, 3); /* a tab of the old owner */
    {
        uint8_t r[8], b2[2];
        size_t ru = 0;
        devui_put_u16(b2, DEVUI_CODE_UNLINKED); /* the old owner's tab closes with 4410 (§13b.1, step 1) */
        (void)devui_tlv_put(r, sizeof r, &ru, DEVUI_TLV_REASON, b2, 2);
        feed(c, DEVUI_T_SESSION_CLOSE, 0, 1, 4, r, ru);
    }
    CHECK(f.session_opened == 0 && f.has_gen && f.store_gen == 100u); /* the session's 4410 erases nothing */
    f.n_sent = 0;
    feed_owner_changed(c, 0, 5, 200u);
    CHECK(f.owner_events == 1 && f.owner_ev_gen == 200u && f.owner_ev_stored == 100u && f.store_gen == 200u);
    CHECK(f.n_sent == 0 && f.closes == 0 && c->state == DEVUI_CONN_READY);
    open_session(c, 2, 6); /* the new owner's tab, after the event */
    CHECK(f.session_opened == 1 && f.owner_ev_sessions == 0);
    feed_owner_changed(c, 0, 7, 200u); /* the same generation: nothing */
    CHECK(f.owner_events == 1 && f.n_sent == 0 && f.gen_stores == 2);
    /* the defects of the frame: 4400, no event, the generation stored unchanged, the connection goes on */
    feed_owner_changed(c, 2, 8, 300u); /* session 2 (open): OWNER_CHANGED is of the connection */
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 2, 8) == 1);
    feed(c, DEVUI_T_OWNER_CHANGED, 0, 0, 9, NULL, 0); /* no OWNER_GEN */
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 9) == 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_GEN, g2, 2);
    feed(c, DEVUI_T_OWNER_CHANGED, 0, 0, 10, p, u); /* 2 bytes */
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 10) == 1);
    feed_owner_changed(c, 0, 11, 0u); /* a generation of 0 */
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 11) == 1);
    feed_owner_changed(c, 0, 11, 300u); /* an origin frame: it took its id, and a repeated id is 4400 */
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 11) == 2);
    CHECK(f.owner_events == 1 && f.store_gen == 200u && f.closes == 0 && c->state == DEVUI_CONN_READY);
    feed_owner_changed(c, 0, 12, 300u); /* control: the same path with a good frame */
    CHECK(f.owner_events == 2 && f.store_gen == 300u);
    devui_conn_deinit(c);

    setup(); /* none stored (a 1.1 cloud's HELLO_ACK, or the first connection): the frame still tells it */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 0u);
    CHECK(!f.has_gen);
    feed_owner_changed(c, 0, 3, 9u);
    CHECK(f.owner_events == 1 && f.owner_ev_gen == 9u && f.store_gen == 9u);
    devui_conn_deinit(c);

    setup(); /* in the limbo: out of sequence, 4400 and no event */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, false, 0u);
    f.n_sent = 0;
    feed_owner_changed(c, 0, 3, 9u);
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 3) == 1 && f.owner_events == 0 && !(f.has_gen && f.store_gen != 0u));
    devui_conn_deinit(c);

    setup(); /* before the HELLO_ACK: the close with 4400, as any frame of the ready phase */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    feed_owner_changed(c, 0, 2, 9u);
    CHECK(f.closes == 1 && f.last_close == DEVUI_CODE_BAD_FRAME && f.owner_events == 0);
    devui_conn_deinit(c);
    free(c);
}

/* --- the signed change of owner (F3 T4.6, spec §13c.7) ----------------------------------------------------------- */

/* A stand-in for the P-256 of the HAL (the real one runs in the vectors of the role owner, with OpenSSL): a signature
 * "verifies" when it is the hash followed by the key's X, so a signature of another message or another key does not. */
static int c_verify_fake(void *ctx, const uint8_t key[65], const uint8_t hash[32], const uint8_t *sig)
{
    (void)ctx;
    if (sig == NULL) {
        return key[1] == 0xBAu ? DEVUI_ERR : DEVUI_OK; /* the point check: 0xBA after the 04 is "off the curve" */
    }
    return memcmp(sig, hash, 32) == 0 && memcmp(sig + 32, key + 1, 32) == 0 ? DEVUI_OK : DEVUI_ERR_NOT_FOUND;
}

static const uint8_t owner_keys_t[2][65] = {{0x04, 0x11, 0x12, 0x13}, {0x04, 0x21, 0x22, 0x23}};

/* The 72 bytes of OWNER_SIG of `key` for this device and generation, in the fake's terms. */
static void owner_sig_of(const devui_conn_t *c, const uint8_t key[65], uint32_t gen, uint8_t out[72])
{
    static const uint8_t ctx_s[14] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'o', 'w', 'n', 'e', 'r', 0};
    uint8_t m[34], h[32];
    test_sha256(key, 65, h);
    memcpy(out, h, 8);
    memcpy(m, ctx_s, 14);
    memcpy(m + 14, c->device_id, 16);
    devui_put_u32(m + 30, gen);
    test_sha256(m, sizeof m, h);
    memcpy(out + 8, h, 32);
    memcpy(out + 40, key + 1, 32);
}

static void feed_owner_changed_sig(devui_conn_t *c, uint32_t id, uint32_t gen, const uint8_t *sig)
{
    uint8_t p[96], g[4];
    size_t u = 0;
    devui_put_u32(g, gen);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_GEN, g, 4);
    if (sig != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_SIG, sig, 72);
    }
    feed(c, DEVUI_T_OWNER_CHANGED, 0, 0, id, p, u);
}

static void feed_hello_ack_sig(devui_conn_t *c, uint32_t gen, const uint8_t *sig)
{
    uint8_t p[96], g[4], o = 1;
    size_t u = 0;
    devui_put_u32(g, gen);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &o, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_GEN, g, 4);
    if (sig != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_SIG, sig, 72);
    }
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
}

/* With the build's owner keys: the signed generation is the event, by the frame and by the HELLO_ACK (also by the next
 * key); the control of the task: the signature with a byte swapped, of another generation, of an unknown key, or none
 * at all, is ignored and logged: no event, nothing stored, no ERROR, the connection goes on. The same generation is
 * nothing even unsigned. Without owner keys, as in the F2. */
static void test_owner_signed(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t sig[72], other[65] = {0x04, 0x31};
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    /* the first owner by an unsigned HELLO_ACK: not even stored */
    connect_to_ack(c);
    feed_hello_ack_sig(c, 100u, NULL);
    CHECK(c->state == DEVUI_CONN_READY && f.owner_events == 0 && !f.has_gen);
    CHECK(strstr(f.log, "owner change ignored (unsigned: no OWNER_SIG): generation 100") != NULL);
    /* signed: stored, no event (the first one by the HELLO_ACK) */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 100u, sig);
    feed_hello_ack_sig(c, 100u, sig);
    CHECK(f.owner_events == 0 && f.has_gen && f.store_gen == 100u);
    /* the frame with a byte of the signature swapped: ignored and logged, no ERROR */
    f.n_sent = 0;
    owner_sig_of(c, owner_keys_t[0], 200u, sig);
    sig[71] ^= 1u;
    feed_owner_changed_sig(c, 3, 200u, sig);
    CHECK(f.owner_events == 0 && f.store_gen == 100u && f.n_sent == 0 && c->state == DEVUI_CONN_READY);
    CHECK(strstr(f.log, "owner change ignored (signature: OWNER_SIG does not verify): generation 200") != NULL);
    /* the signature of another generation */
    owner_sig_of(c, owner_keys_t[0], 201u, sig);
    feed_owner_changed_sig(c, 4, 200u, sig);
    CHECK(f.owner_events == 0 && f.store_gen == 100u);
    /* a key the firmware does not have */
    owner_sig_of(c, other, 200u, sig);
    feed_owner_changed_sig(c, 5, 200u, sig);
    CHECK(f.owner_events == 0 && strstr(f.log, "owner change ignored (key:") != NULL);
    /* unsigned frame */
    feed_owner_changed_sig(c, 6, 200u, NULL);
    CHECK(f.owner_events == 0 && f.store_gen == 100u);
    /* the same generation, unsigned: nothing (no check) */
    f.log[0] = '\0';
    feed_owner_changed_sig(c, 7, 100u, NULL);
    CHECK(f.owner_events == 0 && strstr(f.log, "ignored") == NULL);
    /* control: the good signature, by the next key, is the event */
    owner_sig_of(c, owner_keys_t[1], 200u, sig);
    feed_owner_changed_sig(c, 8, 200u, sig);
    CHECK(f.owner_events == 1 && f.owner_ev_gen == 200u && f.store_gen == 200u && f.n_sent == 0);
    /* by the HELLO_ACK of a later connection: a bad one ignored, the good one the event */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 300u, sig);
    sig[20] ^= 0x80u;
    feed_hello_ack_sig(c, 300u, sig);
    CHECK(c->state == DEVUI_CONN_READY && f.owner_events == 1 && f.store_gen == 200u);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 300u, sig);
    feed_hello_ack_sig(c, 300u, sig);
    CHECK(f.owner_events == 2 && f.owner_ev_gen == 300u && f.store_gen == 300u);
    devui_conn_deinit(c);

    setup(); /* owner keys with a HAL that cannot verify: never taken as verified, even a good signature (fail closed) */
    hal.crypto.verify = NULL;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 100u, sig);
    feed_hello_ack_sig(c, 100u, sig);
    CHECK(c->state == DEVUI_CONN_READY && f.owner_events == 0 && !f.has_gen);
    CHECK(strstr(f.log, "owner change ignored (signature: OWNER_SIG does not verify): generation 100") != NULL);
    devui_conn_deinit(c);

    setup(); /* without owner keys (the F2's rule): the unsigned frame is the event, a bad signature is not read */
    hal.crypto.verify = c_verify_fake;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    memset(sig, 0xEE, sizeof sig);
    feed_owner_changed_sig(c, 3, 200u, sig);
    CHECK(f.owner_events == 1 && f.store_gen == 200u);
    devui_conn_deinit(c);
    free(c);
}

/* --- the second phase of the signed ownership (F3 T4.9 and T4.10, spec §13c.8, P72) ----------------------------- */

/* The 72 bytes of a signature of `key` over SHA-256(msg), in the fake's terms (c_verify_fake). */
static void sig_of(const uint8_t key[65], const uint8_t *msg, size_t len, uint8_t out[72])
{
    uint8_t h[32];
    test_sha256(key, 65, h);
    memcpy(out, h, 8);
    test_sha256(msg, len, h);
    memcpy(out + 8, h, 32);
    memcpy(out + 40, key + 1, 32);
}

/* UNOWN_SIG, 76 B: gen || the signature of "devui.1/unown\0" || device_id || gen */
static void unown_sig_of(const devui_conn_t *c, const uint8_t key[65], uint32_t gen, uint8_t out[76])
{
    static const uint8_t ctx_u[14] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'u', 'n', 'o', 'w', 'n', 0};
    uint8_t m[34];
    memcpy(m, ctx_u, 14);
    memcpy(m + 14, c->device_id, 16);
    devui_put_u32(m + 30, gen);
    devui_put_u32(out, gen);
    sig_of(key, m, sizeof m, out + 4);
}

/* OWNER_KEY's OWNER_SIG: "devui.1/owner-key\0" || device_id || seq || point */
static void okey_sig_of(const devui_conn_t *c, const uint8_t key[65], uint32_t seq, const uint8_t point[65],
                        uint8_t out[72])
{
    static const uint8_t ctx_k[18] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'o',
                                      'w', 'n', 'e', 'r', '-', 'k', 'e', 'y', 0};
    uint8_t m[103];
    memcpy(m, ctx_k, 18);
    memcpy(m + 18, c->device_id, 16);
    devui_put_u32(m + 34, seq);
    memcpy(m + 38, point, 65);
    sig_of(key, m, sizeof m, out);
}

/* The HELLO_ACK with OWNED = 0, and the UNOWN_SIG when sig is not NULL */
static void feed_hello_ack_unown(devui_conn_t *c, const uint8_t *sig)
{
    uint8_t p[96], o = 0;
    size_t u = 0;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &o, 1);
    if (sig != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UNOWN_SIG, sig, 76);
    }
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
}

/* OWNER_KEY, with what is given (NULL: absent) */
static void feed_owner_key(devui_conn_t *c, uint32_t id, const uint8_t *point, size_t plen, const uint8_t *seq,
                           const uint8_t *sig)
{
    uint8_t p[256];
    size_t u = 0;
    if (point != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_KEY_POINT, point, (uint16_t)plen);
    }
    if (seq != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_KEY_SEQ, seq, 4);
    }
    if (sig != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_SIG, sig, 72);
    }
    feed(c, DEVUI_T_OWNER_KEY, 0, 0, id, p, u);
}

/* A signed OWNER_KEY: point, seq, signed by key */
static void send_owner_key(devui_conn_t *c, uint32_t id, const uint8_t key[65], uint32_t seq, const uint8_t point[65])
{
    uint8_t sig[72], s4[4];
    okey_sig_of(c, key, seq, point, sig);
    devui_put_u32(s4, seq);
    feed_owner_key(c, id, point, 65, s4, sig);
}

/* P72 B (answer 2 of 27/10, spec §13c.8), with the build's owner keys and a generation kept: the 4410 is only a notice
 * (no UNPAIRED, the owner and its generation stay, the normal backoff); the HELLO_ACK with OWNED = 0 leads to the limbo
 * only with an UNOWN_SIG over the generation kept that verifies (by either key): UNPAIRED, the limbo, the generation
 * erased. Without it, with a byte swapped, of an unknown key, over another generation (an old one replayed after a new
 * pairing) or the OWNER_SIG of that generation (another context): "unown ignored (<reason>)", no ERROR, the owner and
 * its generation stay, and the connection goes on with the owner kept (no code, no BUTTON) until it drops or the cloud
 * closes it with 4410. With no generation kept (never paired, an owner of before the keys, or the limbo), OWNED = 0 is
 * the limbo with no check. The control: without owner keys, the F2 (the unsigned OWNED = 0 and the 4410 UNPAIRED). */
static void test_unown_signed(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t sig[76], other[65] = {0x04, 0x31};
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    /* never paired: OWNED = 0 unsigned is the limbo (nothing to end) */
    connect_to_ack(c);
    feed_hello_ack_unown(c, NULL);
    CHECK(c->state == DEVUI_CONN_READY && f.store_owner == 1 && f.closes == 0 && !c->unown_kept);
    /* paired, signed: generation 100 */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 100u, sig);
    feed_hello_ack_sig(c, 100u, sig);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && f.store_owner == 2 && f.store_gen == 100u);
    /* the 4410: a notice, with the normal backoff */
    f.log[0] = '\0';
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0);
    CHECK(f.store_owner == 2 && f.store_gen == 100u && c->owner_gen == 100u);
    CHECK(strstr(f.log, "closed with 4410 (unlinked): a notice") != NULL);
    /* OWNED = 0 without UNOWN_SIG: the owner stays, the connection goes on with no ERROR, and no code */
    connect_to_ack(c);
    f.n_sent = 0;
    f.closes = 0;
    feed_hello_ack_unown(c, NULL);
    CHECK(c->state == DEVUI_CONN_READY && f.closes == 0 && f.n_sent == 0 && c->unown_kept);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0 && f.store_owner == 2 && f.store_gen == 100u);
    CHECK(strstr(f.log, "unown ignored (unsigned: no UNOWN_SIG): the owner stays; generation 100") != NULL);
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_OWNED);
    feed_pair_button(c, 3, 60);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_BUTTON] == 0);
    /* the cloud closes with 4410 once it signed: a notice again */
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY && f.store_owner == 2 && f.store_gen == 100u);
    /* a byte swapped */
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 100u, sig);
    sig[50] ^= 1u;
    feed_hello_ack_unown(c, sig);
    CHECK(c->unown_kept && f.store_owner == 2 && f.store_gen == 100u);
    CHECK(strstr(f.log, "unown ignored (signature: UNOWN_SIG does not verify)") != NULL);
    devui_conn_on_closed(c, 0);
    /* a key the firmware does not have */
    connect_to_ack(c);
    unown_sig_of(c, other, 100u, sig);
    feed_hello_ack_unown(c, sig);
    CHECK(c->unown_kept && f.store_owner == 2);
    CHECK(strstr(f.log, "unown ignored (key: UNOWN_SIG of no owner key of this firmware)") != NULL);
    devui_conn_on_closed(c, 0);
    /* the OWNER_SIG of the same generation is no UNOWN_SIG (another context) */
    connect_to_ack(c);
    devui_put_u32(sig, 100u);
    owner_sig_of(c, owner_keys_t[0], 100u, sig + 4);
    feed_hello_ack_unown(c, sig);
    CHECK(c->unown_kept && f.store_owner == 2 && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0);
    devui_conn_on_closed(c, 0);
    /* the generation in the TLV must be the one signed: 101 with the signature of 100 does not verify */
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 100u, sig);
    devui_put_u32(sig, 101u);
    feed_hello_ack_unown(c, sig);
    CHECK(c->unown_kept && f.store_owner == 2 && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0);
    devui_conn_on_closed(c, 0);
    /* signed by the next key, over the generation kept: the limbo */
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[1], 100u, sig);
    feed_hello_ack_unown(c, sig);
    CHECK(c->state == DEVUI_CONN_READY && !c->unown_kept && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1);
    CHECK(f.store_owner == 1 && f.store_gen == 0u && c->owner_gen == 0u);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK); /* the limbo's code */
    /* paired again (generation 200); the unown of 100 replayed is "stale", before any P-256 (a swapped byte too) */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 200u, sig);
    feed_hello_ack_sig(c, 200u, sig);
    CHECK(f.store_owner == 2 && f.store_gen == 200u);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[1], 100u, sig);
    sig[60] ^= 1u;
    f.log[0] = '\0';
    feed_hello_ack_unown(c, sig);
    CHECK(c->unown_kept && f.store_owner == 2 && f.store_gen == 200u);
    CHECK(strstr(f.log, "unown ignored (stale: UNOWN_SIG of an earlier generation): the owner stays; generation 200") !=
          NULL);
    devui_conn_on_closed(c, 0);
    /* after a reboot, the same rule */
    reboot(c);
    connect_to_ack(c);
    feed_hello_ack_unown(c, NULL);
    CHECK(c->unown_kept && f.store_owner == 2 && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 250u, sig); /* a later generation (a change of owner it missed, then the end) */
    feed_hello_ack_unown(c, sig);
    CHECK(c->state == DEVUI_CONN_READY && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.store_owner == 1);
    /* in the limbo: OWNED = 0 unsigned again is nothing */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    feed_hello_ack_unown(c, NULL);
    CHECK(c->state == DEVUI_CONN_READY && !c->unown_kept && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1);
    /* an owner of before the keys, with no generation: the unsigned OWNED = 0, and the 4410, are the limbo (§13b.1) */
    f.store_owner = 2;
    f.has_gen = 0;
    reboot(c);
    connect_to_ack(c);
    feed_hello_ack_unown(c, NULL);
    CHECK(!c->unown_kept && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.store_owner == 1);
    f.store_owner = 2;
    reboot(c);
    connect_to_ack(c);
    feed_hello_ack_gen(c, 2, true, NULL, 0);
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.store_owner == 1);
    devui_conn_deinit(c);

    setup(); /* control: without owner keys, the F2: the unsigned OWNED = 0 is UNPAIRED, and so is the 4410 */
    hal.crypto.verify = c_verify_fake;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    feed_hello_ack_unown(c, NULL);
    CHECK(c->state == DEVUI_CONN_READY && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.store_owner == 1);
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, 200u);
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 2 && f.store_owner == 1 && f.store_gen == 0u);
    devui_conn_deinit(c);
    free(c);
}

/* UNOWN_WIFI, 76 B: gen || the signature of "devui.1/unown-wifi\0" || device_id || gen (P88) */
static void unown_wifi_of(const devui_conn_t *c, const uint8_t key[65], uint32_t gen, uint8_t out[76])
{
    static const uint8_t ctx_w[19] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'u', 'n',
                                      'o', 'w', 'n', '-', 'w', 'i', 'f', 'i', 0};
    uint8_t m[39];
    memcpy(m, ctx_w, 19);
    memcpy(m + 19, c->device_id, 16);
    devui_put_u32(m + 35, gen);
    devui_put_u32(out, gen);
    sig_of(key, m, sizeof m, out + 4);
}

/* The HELLO_ACK with OWNED = 0, the UNOWN_SIG and the UNOWN_WIFI when given */
static void feed_hello_ack_unown_wifi(devui_conn_t *c, const uint8_t *sig, const uint8_t *wifi)
{
    uint8_t p[192], o = 0;
    size_t u = 0;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &o, 1);
    if (sig != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UNOWN_SIG, sig, 76);
    }
    if (wifi != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UNOWN_WIFI, wifi, 76);
    }
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
}

/* P88 (spec §13c.8, B2): FORGET_WIFI (bit 8 of OPTIONS) goes in the HELLO as the port sets it. With owner keys and a
 * generation kept, the UNOWN_WIFI that verifies, on the HELLO_ACK that takes the device to the limbo, gives the
 * UNPAIRED with forget_wifi; a swapped byte, a key the firmware lacks, an earlier generation or the UNOWN_SIG in its
 * place (another label) give the UNPAIRED without it and a log; the HELLO_ACKs of the limbo after it, which bring it
 * again, never give it (once). Without owner keys, with the bit, the 4410 is only a notice and the next HELLO_ACK gives
 * the UNPAIRED with the request as it came. The controls: without the bit, the request is ignored, and the 4410 of a
 * device with no owner keys is the limbo at once, as before. */
static void test_unown_wifi(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t sig[76], wifi[76], other[65] = {0x04, 0x31};
    devui_tlv_t t;
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    cfg.options = DEVUI_OPT_FORGET_WIFI;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    /* the bit in the HELLO */
    connect_to_ack(c);
    CHECK(sent_tlv(0, DEVUI_TLV_OPTIONS, &t) && (devui_get_u32(t.value) & DEVUI_OPT_FORGET_WIFI) != 0u);
    devui_conn_on_closed(c, 0);
    /* paired (generation 100), unlinked with the request: the limbo and the request, once */
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 100u, sig);
    feed_hello_ack_sig(c, 100u, sig);
    CHECK(f.store_owner == 2 && f.store_gen == 100u);
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 100u, sig);
    unown_wifi_of(c, owner_keys_t[0], 100u, wifi);
    feed_hello_ack_unown_wifi(c, sig, wifi);
    CHECK(c->state == DEVUI_CONN_READY && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.pair_forget_wifi == 1);
    CHECK(f.store_owner == 1 && f.store_gen == 0u && !c->forget_wifi);
    /* the next HELLO_ACK of the limbo brings it again: nothing (the network a person just gave stays) */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    feed_hello_ack_unown_wifi(c, sig, wifi);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.pair_forget_wifi == 1);
    /* and after a reboot, too (reboot() zeroes the counts) */
    devui_conn_on_closed(c, 0);
    reboot(c);
    f.pair_forget_wifi = 0;
    connect_to_ack(c);
    feed_hello_ack_unown_wifi(c, sig, wifi);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0 && f.pair_forget_wifi == 0);
    devui_conn_on_closed(c, 0);
    /* paired again (200): the unlink without the request keeps the network */
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 200u, sig);
    feed_hello_ack_sig(c, 200u, sig);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 200u, sig);
    feed_hello_ack_unown_wifi(c, sig, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.pair_forget_wifi == 0);
    devui_conn_on_closed(c, 0);
    /* a swapped byte: the limbo, the network kept, logged (the control of the check) */
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 300u, sig);
    feed_hello_ack_sig(c, 300u, sig);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 300u, sig);
    unown_wifi_of(c, owner_keys_t[0], 300u, wifi);
    wifi[50] ^= 1u;
    f.log[0] = '\0';
    feed_hello_ack_unown_wifi(c, sig, wifi);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 2 && f.pair_forget_wifi == 0 && f.store_owner == 1);
    CHECK(strstr(f.log, "forget_wifi ignored (signature): the network stays; generation 300") != NULL);
    devui_conn_on_closed(c, 0);
    /* a key the firmware does not have */
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 400u, sig);
    feed_hello_ack_sig(c, 400u, sig);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 400u, sig);
    unown_wifi_of(c, other, 400u, wifi);
    feed_hello_ack_unown_wifi(c, sig, wifi);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 3 && f.pair_forget_wifi == 0);
    CHECK(strstr(f.log, "forget_wifi ignored (key)") != NULL);
    devui_conn_on_closed(c, 0);
    /* an earlier generation (an old request replayed): stale */
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 500u, sig);
    feed_hello_ack_sig(c, 500u, sig);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 500u, sig);
    unown_wifi_of(c, owner_keys_t[0], 400u, wifi);
    feed_hello_ack_unown_wifi(c, sig, wifi);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 4 && f.pair_forget_wifi == 0);
    CHECK(strstr(f.log, "forget_wifi ignored (stale)") != NULL);
    devui_conn_on_closed(c, 0);
    /* the UNOWN_SIG in its place: another label, the network kept */
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 600u, sig);
    feed_hello_ack_sig(c, 600u, sig);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 600u, sig);
    feed_hello_ack_unown_wifi(c, sig, sig);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 5 && f.pair_forget_wifi == 0);
    devui_conn_on_closed(c, 0);
    /* the request signed by the second key, with an UNOWN_SIG that does not verify: the owner stays, no request */
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 700u, sig);
    feed_hello_ack_sig(c, 700u, sig);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 700u, sig);
    sig[60] ^= 1u;
    unown_wifi_of(c, owner_keys_t[1], 700u, wifi);
    feed_hello_ack_unown_wifi(c, sig, wifi);
    CHECK(c->unown_kept && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 5 && f.pair_forget_wifi == 0 &&
          f.store_owner == 2);
    devui_conn_deinit(c);

    /* without owner keys, with the bit: the 4410 is a notice, the HELLO_ACK of the reconnection the limbo with it */
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.options = DEVUI_OPT_FORGET_WIFI;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    f.log[0] = '\0';
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY && f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0 && f.store_owner == 2);
    CHECK(strstr(f.log, "closed with 4410 (unlinked): a notice; the limbo comes with the next HELLO_ACK") != NULL);
    connect_to_ack(c);
    memset(wifi, 0xA5, sizeof wifi); /* unchecked without keys: as it came */
    feed_hello_ack_unown_wifi(c, NULL, wifi);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.pair_forget_wifi == 1 && f.store_owner == 1);
    /* the limbo that does not reach the storage: the UNPAIRED without the request (a reboot would see the owner and
     * the next HELLO_ACK of the limbo would forget the network given meanwhile) */
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, 200u);
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    f.owner_store_fail = 1;
    f.log[0] = '\0';
    connect_to_ack(c);
    feed_hello_ack_unown_wifi(c, NULL, wifi);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 2 && f.pair_forget_wifi == 1);
    CHECK(strstr(f.log, "forget_wifi ignored: the limbo was not stored") != NULL);
    f.owner_store_fail = 0;
    devui_conn_deinit(c);

    /* the 1.0 mode: no FORGET_WIFI in the HELLO, and the 4410 the limbo at once, as a 1.0 device */
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.options = DEVUI_OPT_FORGET_WIFI;
    cfg.proto_1_0 = true;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    CHECK(!sent_tlv(0, DEVUI_TLV_OPTIONS, &t));
    devui_conn_deinit(c);

    /* control: the same, without the bit (an app without devui_wifi): the 4410 is the limbo at once, and the request
     * that a cloud would send anyway is never given */
    setup();
    hal.crypto.verify = c_verify_fake;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    CHECK(sent_tlv(0, DEVUI_TLV_OPTIONS, &t) && (devui_get_u32(t.value) & DEVUI_OPT_FORGET_WIFI) == 0u);
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, 100u);
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.pair_forget_wifi == 0 && f.store_owner == 1);
    connect_gen(c, true, 200u);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    feed_hello_ack_unown_wifi(c, NULL, wifi);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 2 && f.pair_forget_wifi == 0);
    devui_conn_deinit(c);
    free(c);
}

/* P72 A1: OWNER_KEY. The HELLO carries OWNER_KEY_SEQ (0 before any) only with owner keys. A frame signed by a key the
 * device has, with a sequence above the kept one: the new key is the current one and the one that signed it the
 * second; both, with the sequence, stored (and kept by the factory reset), taking the place of the build's, also after
 * a reboot (the HELLO says the new sequence). The control: a sequence not above (a replay, 0), a key retired by it, a
 * byte swapped, no key in the build: ignored and logged, nothing stored, no ERROR; malformed (a TLV missing, a point of
 * 64 B, one repeated): 4400. In the limbo it counts too; in the 1.0 mode it is an unknown type. */
static void test_owner_key_frame(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static const uint8_t n1[65] = {0x04, 0x41, 0x42}, n2[65] = {0x04, 0x51, 0x52};
    uint8_t sig[76], s4[4];
    devui_tlv_t t;
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    f.n_sent = 0;
    connect_to_ack(c);
    CHECK(hello_tlv(DEVUI_TLV_OWNER_KEY_SEQ, &t) && t.len == 4 && devui_get_u32(t.value) == 0u);
    owner_sig_of(c, owner_keys_t[0], 100u, sig);
    feed_hello_ack_sig(c, 100u, sig);
    CHECK(c->state == DEVUI_CONN_READY && f.store_gen == 100u);
    /* sequence 1, the key n1, signed by the build's second key */
    f.n_sent = 0;
    send_owner_key(c, 3, owner_keys_t[1], 1u, n1);
    CHECK(c->okey_seq == 1u && c->n_okeys == 2 && f.okeys_len == 134u && f.okeys_stores == 1 && f.n_sent == 0);
    CHECK(devui_get_u32(f.store_okeys) == 1u && memcmp(f.store_okeys + 4, n1, 65) == 0 &&
          memcmp(f.store_okeys + 69, owner_keys_t[1], 65) == 0);
    CHECK(strstr(f.log, "owner key changed: sequence 1") != NULL);
    CHECK(f.okey_changed_level == (int)DEVUI_LOG_INFO + 1); /* a change done is no warning */
    /* a generation of the retired key (the build's first) is ignored; of the new key or of the one that signed it,
     * taken */
    owner_sig_of(c, owner_keys_t[0], 200u, sig);
    feed_owner_changed_sig(c, 4, 200u, sig);
    CHECK(f.owner_events == 0 && f.store_gen == 100u && strstr(f.log, "owner change ignored (key:") != NULL);
    owner_sig_of(c, n1, 200u, sig);
    feed_owner_changed_sig(c, 5, 200u, sig);
    CHECK(f.owner_events == 1 && f.store_gen == 200u);
    owner_sig_of(c, owner_keys_t[1], 201u, sig);
    feed_owner_changed_sig(c, 6, 201u, sig);
    CHECK(f.owner_events == 2 && f.store_gen == 201u);
    /* the same sequence again, and 0: stale, before any P-256; the retired key; a byte swapped */
    f.log[0] = '\0';
    send_owner_key(c, 7, n1, 1u, n2);
    CHECK(c->okey_seq == 1u && f.okeys_stores == 1);
    CHECK(strstr(f.log, "owner key ignored (stale: not above the sequence kept): sequence 1") != NULL);
    send_owner_key(c, 8, n1, 0u, n2); /* 0 is never a sequence: 4400 by the receiver (§13c.8) */
    CHECK(c->okey_seq == 1u && f.okeys_stores == 1 && count_errors(DEVUI_CODE_BAD_FRAME, 0, 8) == 1);
    f.n_sent = 0;
    send_owner_key(c, 9, owner_keys_t[0], 2u, n2);
    CHECK(c->okey_seq == 1u && f.okeys_stores == 1 &&
          strstr(f.log, "owner key ignored (key: OWNER_SIG of no owner key of this firmware): sequence 2") != NULL);
    okey_sig_of(c, n1, 2u, n2, sig);
    sig[9] ^= 1u;
    devui_put_u32(s4, 2u);
    feed_owner_key(c, 10, n2, 65, s4, sig);
    CHECK(c->okey_seq == 1u && f.okeys_stores == 1 &&
          strstr(f.log, "owner key ignored (signature: OWNER_SIG does not verify): sequence 2") != NULL);
    /* the signature over another point is no signature of this one */
    okey_sig_of(c, n1, 2u, n1, sig);
    feed_owner_key(c, 11, n2, 65, s4, sig);
    CHECK(c->okey_seq == 1u && f.okeys_stores == 1);
    CHECK(f.n_sent == 0 && c->state == DEVUI_CONN_READY); /* never an ERROR */
    /* malformed: 4400 */
    feed_owner_key(c, 12, n2, 65, s4, NULL);
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 12) == 1);
    okey_sig_of(c, n1, 2u, n2, sig);
    feed_owner_key(c, 13, n2, 64, s4, sig);
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 13) == 1);
    feed_owner_key(c, 14, NULL, 0, s4, sig);
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 14) == 1 && c->okey_seq == 1u);
    {
        uint8_t p[256];
        size_t u = 0;
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_KEY_POINT, n2, 65);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_KEY_SEQ, s4, 4);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_KEY_SEQ, s4, 4);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_SIG, sig, 72);
        feed(c, DEVUI_T_OWNER_KEY, 0, 0, 15, p, u);
        CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 15) == 1 && c->okey_seq == 1u);
    }
    /* well signed, but a point off the curve (the fake's 0xBA) or compressed: ignored, "point" */
    {
        uint8_t bad[65] = {0x04, 0xBA}, cmp[65] = {0x02, 0x41};
        send_owner_key(c, 16, n1, 2u, bad);
        CHECK(c->okey_seq == 1u && f.okeys_stores == 1 &&
              strstr(f.log, "owner key ignored (point: not a point of P-256): sequence 2") != NULL);
        f.log[0] = '\0';
        send_owner_key(c, 17, n1, 2u, cmp);
        CHECK(c->okey_seq == 1u && strstr(f.log, "owner key ignored (point:") != NULL);
    }
    /* a change the storage refused does not count (the review of 27/10): the HELLO would say a sequence a reboot
     * takes back, and the cloud could retire the key the device goes back to; ignored, so the cloud sends it again */
    f.okeys_store_fail = 1;
    f.log[0] = '\0';
    send_owner_key(c, 18, n1, 2u, n2);
    f.okeys_store_fail = 0;
    CHECK(c->okey_seq == 1u && c->n_okeys == 2 && memcmp(c->okeys[0], n1, 65) == 0 && f.okeys_stores == 1);
    CHECK(strstr(f.log, "owner key ignored (not stored): sequence 2") != NULL);
    /* rebooted: the stored keys count, and the HELLO says sequence 1 */
    reboot(c);
    CHECK(c->okey_seq == 1u && c->n_okeys == 2);
    f.n_sent = 0;
    connect_to_ack(c);
    CHECK(hello_tlv(DEVUI_TLV_OWNER_KEY_SEQ, &t) && devui_get_u32(t.value) == 1u);
    owner_sig_of(c, owner_keys_t[0], 300u, sig);
    feed_hello_ack_sig(c, 300u, sig); /* the retired key, after the reboot too */
    CHECK(f.store_gen == 201u && strstr(f.log, "owner change ignored (key:") != NULL);
    /* sequence 3 (a gap is fine), signed by n1: {n2, n1}; the build's second key is out now */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    owner_sig_of(c, n1, 201u, sig);
    feed_hello_ack_sig(c, 201u, sig);
    send_owner_key(c, 3, n1, 3u, n2);
    CHECK(c->okey_seq == 3u && f.okeys_stores == 2 && memcmp(f.store_okeys + 4, n2, 65) == 0 &&
          memcmp(f.store_okeys + 69, n1, 65) == 0);
    owner_sig_of(c, owner_keys_t[1], 400u, sig);
    feed_owner_changed_sig(c, 4, 400u, sig);
    CHECK(f.store_gen == 201u);
    /* the unown by the new key */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    unown_sig_of(c, n2, 201u, sig);
    feed_hello_ack_unown(c, sig);
    CHECK(c->state == DEVUI_CONN_READY && f.store_owner == 1 && f.store_gen == 0u);
    /* in the limbo an OWNER_KEY counts too; a key that renews itself is one key */
    send_owner_key(c, 3, n2, 4u, n2);
    CHECK(c->okey_seq == 4u && c->n_okeys == 1 && f.okeys_len == 69u);
    reboot(c);
    CHECK(c->okey_seq == 4u && c->n_okeys == 1);
    devui_conn_deinit(c);

    setup(); /* a stored value of another size is none: the build's keys */
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    f.okeys_len = 100;
    devui_put_u32(f.store_okeys, 9u);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(c->okey_seq == 0u && c->n_okeys == 0);
    devui_conn_deinit(c);

    setup(); /* control: without owner keys, no OWNER_KEY_SEQ, and the frame ignored (logged, nothing stored) */
    hal.crypto.verify = c_verify_fake;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    f.n_sent = 0;
    connect_to_ack(c);
    CHECK(!hello_tlv(DEVUI_TLV_OWNER_KEY_SEQ, &t));
    feed_hello_ack(c, 2, 4096, 16384);
    f.n_sent = 0;
    send_owner_key(c, 3, owner_keys_t[0], 1u, n1);
    CHECK(c->okey_seq == 0u && f.okeys_stores == 0 && f.n_sent == 0);
    CHECK(strstr(f.log, "OWNER_KEY ignored: this firmware has no owner key") != NULL);
    devui_conn_deinit(c);

    setup(); /* the 1.0 mode: an unknown type, ignored; no OWNER_KEY_SEQ either */
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    cfg.proto_1_0 = true;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    f.n_sent = 0;
    connect_to_ack(c);
    CHECK(!hello_tlv(DEVUI_TLV_OWNER_KEY_SEQ, &t));
    feed_hello_ack(c, 2, 4096, 16384);
    f.n_sent = 0;
    send_owner_key(c, 3, owner_keys_t[0], 1u, n1);
    CHECK(c->okey_seq == 0u && f.okeys_stores == 0 && f.n_sent == 0);
    CHECK(strstr(f.log, "unknown frame type 0x65") != NULL);
    devui_conn_deinit(c);

    setup(); /* before the HELLO_ACK: the close with 4400, as any frame of the ready phase */
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    send_owner_key(c, 2, owner_keys_t[0], 1u, n1);
    CHECK(f.closes == 1 && f.last_close == DEVUI_CODE_BAD_FRAME && c->okey_seq == 0u);
    devui_conn_deinit(c);
    free(c);
}

/* The change of owner through the limbo (F3 T4.6, answer 25 of 26/10): with the build's owner keys, a HELLO_ACK that
 * takes the device out of the limbo is PAIRED only when its OWNER_GEN comes with an OWNER_SIG that verifies. Unsigned,
 * with a byte swapped, of an unknown key or with no OWNER_GEN at all: no PAIRED, the limbo stays stored (so the signed
 * one, on a later connection or after a reboot, still gives it), and meanwhile the device acts as owned (no code, no
 * BUTTON). Its 4410 is no UNPAIRED (none was told); a signed OWNER_CHANGED on that connection takes the owner. The
 * control: without owner keys, the unsigned one is PAIRED, as in the F2. With the P72 (§13c.8), the owner's end comes
 * by the HELLO_ACK with the UNOWN_SIG, and the 4410 of an owned device is only a notice (test_unown_signed). */
static void test_owner_signed_limbo(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t sig[76], other[65] = {0x04, 0x31};
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, false, 0u); /* the limbo, stored */
    CHECK(f.has_owner && f.store_owner == 1);
    /* the pairing by an unsigned HELLO_ACK (a gateway that forged it, or a cloud without the owner key) */
    devui_conn_on_closed(c, 0);
    f.log[0] = '\0';
    connect_to_ack(c);
    feed_hello_ack_sig(c, 100u, NULL);
    CHECK(c->state == DEVUI_CONN_READY && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0);
    CHECK(f.store_owner == 1 && !f.has_gen && c->owner_unsigned);
    CHECK(strstr(f.log, "pairing not taken (no OWNER_GEN with an OWNER_SIG that verifies)") != NULL);
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_OWNED); /* owned for what the device does */
    feed_pair_button(c, 3, 60);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_BUTTON] == 0);
    /* a byte of the signature swapped, a key the firmware does not have, no OWNER_GEN at all: the same */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 100u, sig);
    sig[40] ^= 1u;
    feed_hello_ack_sig(c, 100u, sig);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0 && f.store_owner == 1 && !f.has_gen);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    owner_sig_of(c, other, 100u, sig);
    feed_hello_ack_sig(c, 100u, sig);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0 && f.store_owner == 1 && !f.has_gen);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    feed_hello_ack_gen(c, 2, true, NULL, 0);
    CHECK(c->state == DEVUI_CONN_READY && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0 && f.store_owner == 1);
    /* rebooted: the limbo stored, and the signed one is PAIRED, once */
    reboot(c);
    CHECK(!c->owner_unsigned && devui_conn_pair_begin(c) == DEVUI_OK);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[1], 100u, sig);
    feed_hello_ack_sig(c, 100u, sig);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && f.store_owner == 2 && f.store_gen == 100u && !c->owner_unsigned);
    CHECK(f.owner_events == 0); /* the first generation by the HELLO_ACK: stored, no OWNER_CHANGED */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 100u, NULL); /* the same generation: nothing, even unsigned */
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && f.store_owner == 2);
    /* unlinked: the 4410 only a notice (P72 B), the limbo by the HELLO_ACK with the UNOWN_SIG of generation 100; then
     * an unsigned pairing ended by a 4410 tells nothing */
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 0 && f.store_owner == 2 && f.store_gen == 100u);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 100u, sig);
    feed_hello_ack_unown(c, sig);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.store_owner == 1 && f.store_gen == 0u);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 200u, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && c->owner_unsigned);
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.store_owner == 1 && !c->owner_unsigned);
    /* an unsigned pairing, then a signed OWNER_CHANGED on that connection: the owner is taken there, PAIRED */
    connect_to_ack(c);
    feed_hello_ack_sig(c, 300u, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && c->owner_unsigned);
    owner_sig_of(c, owner_keys_t[0], 301u, sig);
    feed_owner_changed_sig(c, 3, 301u, sig);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 2 && f.store_owner == 2 && f.store_gen == 301u && !c->owner_unsigned);
    CHECK(f.owner_events == 1 && f.owner_ev_gen == 301u); /* the frame: OWNER_CHANGED, then PAIRED */
    /* a write cut in the unown (the limbo stored first, its generation not yet erased: P72 B): after the reboot, a
     * HELLO_ACK out of the limbo with that generation and no OWNER_SIG is still no PAIRED (not "the same generation");
     * signed, it is */
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 301u, sig);
    f.gen_store_fail = 1;
    feed_hello_ack_unown(c, sig);
    f.gen_store_fail = 0;
    CHECK(f.store_owner == 1 && f.store_gen == 301u);
    reboot(c);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 301u, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0 && f.store_owner == 1 && c->owner_unsigned);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 301u, sig);
    feed_hello_ack_sig(c, 301u, sig);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && f.store_owner == 2 && f.store_gen == 301u && f.owner_events == 1);
    devui_conn_deinit(c);

    setup(); /* control: without owner keys (the F2's rule), the unsigned pairing out of the limbo is PAIRED */
    hal.crypto.verify = c_verify_fake;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, false, 0u);
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 100u, NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && f.store_owner == 2 && f.store_gen == 100u && !c->owner_unsigned);
    devui_conn_deinit(c);
    free(c);
}

/* The limbo erases the generation (a HELLO_ACK with OWNED = 0, or the close with 4410), and so does the factory reset:
 * the next pairing is PAIRED, never OWNER_CHANGED. */
static void test_owner_gen_erased_in_limbo(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    devui_conn_on_closed(c, 0);
    connect_gen(c, false, 0u); /* unlinked while off */
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 1 && f.has_gen && f.store_gen == 0u && c->owner_gen == 0u);
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, 200u); /* paired again, by any account: PAIRED, not a change */
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && f.owner_events == 0 && f.store_gen == 200u);
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED); /* unlinked online: the 4410 of the connection */
    CHECK(f.pair_counts[DEVUI_PAIR_EV_UNPAIRED] == 2 && f.store_gen == 0u);
    reboot(c);
    CHECK(c->owner_gen == 0u);
    connect_gen(c, false, 0u);
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, 300u);
    CHECK(f.owner_events == 0 && f.store_gen == 300u);
    devui_conn_on_closed(c, 0); /* control: the same path without the limbo is a change */
    connect_gen(c, true, 400u);
    CHECK(f.owner_events == 1 && f.owner_ev_gen == 400u);
    devui_conn_deinit(c);
    /* the factory reset erases it with the rest (the port erases every key but the clock floor) */
    CHECK(!devui_reset_keeps_key(DEVUI_STORE_OWNER_GEN_KEY));
    free(c);
}

/* OWNER_EVENT (bit 1 of OPTIONS, DP22) goes in the HELLO as the app sets it; the 1.0 mode ignores OWNER_CHANGED and the
 * OWNER_GEN of the HELLO_ACK, as a 1.0 device (P7). */
static void test_owner_event_option_and_1_0(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    setup();
    cfg.options = 0x02u;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    CHECK(f.n_sent == 1 && sent_tlv(0, DEVUI_TLV_OPTIONS, &t) &&
          devui_get_u32(t.value) == (0x02u | DEVUI_OPT_API_SESSIONS | DEVUI_OPT_DEVICE_SESSIONS |
                                      DEVUI_OPT_UNPAIR_SIGNED | DEVUI_OPT_PREFS)); /* the app's bit, and the SDK's */
    devui_conn_deinit(c);

    setup();
    cfg.proto_1_0 = true;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    CHECK(c->state == DEVUI_CONN_READY && !f.has_gen);
    /* a 1.0 device serves no API session: no OPTIONS at all with no option of the app */
    CHECK(sent_hdr(0).type == DEVUI_T_HELLO && !sent_tlv(0, DEVUI_TLV_OPTIONS, &t));
    f.log[0] = '\0';
    f.n_sent = 0;
    feed_owner_changed(c, 0, 3, 200u);
    CHECK(f.owner_events == 0 && f.n_sent == 0 && strstr(f.log, "unknown frame type 0x63 ignored") != NULL);
    devui_conn_deinit(c);
    free(c);
}

/* --- "try again" (decision of 18/10, item 6) ------------------------------------------------------------------------
 * The transport may answer DEVUI_ERR_AGAIN (devui_hal.h): it took nothing, and the core keeps the frame and sends it
 * again later, in order, never losing, repeating or reordering one, with the ids still rising (spec §3.3). */

/* A message in three pieces whose third is refused: the app's send is taken (DEVUI_OK), the rest of it goes before
 * anything else at the tick, with its id; an ACK and a second message made meanwhile wait behind it, in order; the
 * window counts only what left. */
static void test_again_message_in_pieces(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t msg[20], two[5] = {9, 8, 7, 6, 5}, got[20], hi[2] = {'h', 'i'};
    size_t got_len = 0;
    int i;
    devui_hdr_t h;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 16, 1000); /* 8 B of payload per frame */
    open_session(c, 1, 3);
    for (i = 0; i < 20; i++) {
        msg[i] = (uint8_t)(i + 100);
    }
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 32; /* two frames of 16 B */
    CHECK(devui_conn_send(c, 1, 0, msg, 20) == DEVUI_OK);
    CHECK(f.n_sent == 2 && f.again_n == 1 && devui_conn_tx_waiting(c));
    CHECK(c->uplink_in_flight == 16); /* what left, never what waits */
    CHECK(devui_conn_send(c, 1, 0, two, 5) == DEVUI_OK); /* behind it, in the queue */
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, 4, hi, 2); /* its ACK is kept, behind the rest of the message */
    CHECK(f.n_data == 1 && f.n_sent == 2);
    devui_conn_tick(c); /* still no room: nothing goes, nothing is lost */
    CHECK(f.n_sent == 2 && devui_conn_tx_waiting(c));
    f.room = 1000;
    devui_conn_tick(c);
    CHECK(f.n_sent == 5 && !devui_conn_tx_waiting(c));
    for (i = 0; i < 3 && i < f.n_sent; i++) { /* the message, whole, once, in order, one id */
        h = sent_hdr(i);
        CHECK(h.type == DEVUI_T_DATA && h.session == 1 && h.id == 2);
        CHECK(h.flags == (uint8_t)(i < 2 ? DEVUI_F_MORE : 0u));
        if (got_len + f.sent[i].len - 8 <= sizeof got) {
            memcpy(got + got_len, f.sent[i].buf + 8, f.sent[i].len - 8);
            got_len += f.sent[i].len - 8;
        }
    }
    CHECK(got_len == 20 && memcmp(got, msg, 20) == 0);
    h = sent_hdr(3);
    CHECK(h.type == DEVUI_T_ACK && h.session == 1 && h.id == 4);
    h = sent_hdr(4);
    CHECK(h.type == DEVUI_T_DATA && h.id == 3 && h.flags == 0 && f.sent[4].len == 13 &&
          memcmp(f.sent[4].buf + 8, two, 5) == 0);
    CHECK(c->uplink_in_flight == 25);
    f.now += DEVUI_CREDIT_FLUSH_MS; /* the CREDIT of the DATA received, which waited too */
    devui_conn_tick(c);
    CHECK(f.n_sent == 6 && sent_hdr(5).type == DEVUI_T_CREDIT && sent_hdr(5).session == 1);
    devui_conn_deinit(c);
    free(c);
}

/* --- the frame of a message built in the send queue (the memory's review of 27/11/2026) -----------------------------
 * A message of the queue goes out of the queue itself: the header is written in the 8 bytes before each piece, which
 * are put back when the transport answers. So the frame buffer (txbuf, DEVUI_CONN_CTLBUF) no longer holds a DATA
 * frame, and what the transport refuses stays in the queue as it was. */

/* A message bigger than txbuf goes in one frame, as before; refused at its first piece, the item waits in the queue
 * with its header and its bytes untouched, and goes whole later. */
static void test_tx_in_place_whole(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t msg[3000];
    size_t i;
    devui_hdr_t h;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 100000);
    open_session(c, 1, 3);
    for (i = 0; i < sizeof msg; i++) {
        msg[i] = (uint8_t)(i * 31u + 7u);
    }
    CHECK(sizeof msg + DEVUI_HDR_SIZE > DEVUI_CONN_CTLBUF); /* the point: it would not fit the frame buffer */
    f.n_sent = 0;
    CHECK(devui_conn_send(c, 1, DEVUI_F_TEXT, msg, sizeof msg) == DEVUI_OK);
    CHECK(f.n_sent == 1 && f.sent[0].len == DEVUI_HDR_SIZE + sizeof msg && c->txq_len == 0);
    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_DATA && h.session == 1 && h.id == 2 && h.flags == DEVUI_F_TEXT);
    CHECK(memcmp(f.sent[0].buf + DEVUI_HDR_SIZE, msg, sizeof msg) == 0);
    CHECK(c->uplink_in_flight == sizeof msg);

    /* the transport takes nothing: the send is taken, and the item is in the queue exactly as tx_enqueue wrote it */
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 0;
    CHECK(devui_conn_send(c, 1, DEVUI_F_TEXT, msg, 100) == DEVUI_OK);
    CHECK(f.n_sent == 0 && f.again_n == 1 && c->txq_len == DEVUI_CONN_TXQ_HDR + 100u && c->txq_sent == 0);
    CHECK(c->txq[0] == DEVUI_F_TEXT && c->txq[1] == 0 && devui_get_u16(c->txq + 2) == 1 &&
          devui_get_u32(c->txq + 4) == 0 && devui_get_u16(c->txq + 8) == 100);
    CHECK(memcmp(c->txq + DEVUI_CONN_TXQ_HDR, msg, 100) == 0);
    CHECK(c->uplink_in_flight == sizeof msg); /* nothing of it left */
    devui_conn_tick(c); /* still no room */
    CHECK(f.n_sent == 0 && c->txq[0] == DEVUI_F_TEXT && devui_get_u16(c->txq + 8) == 100);
    f.room = 100000;
    devui_conn_tick(c);
    CHECK(f.n_sent == 1 && c->txq_len == 0 && f.sent[0].len == DEVUI_HDR_SIZE + 100u);
    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_DATA && h.session == 1 && h.id == 3 && h.flags == DEVUI_F_TEXT);
    CHECK(memcmp(f.sent[0].buf + DEVUI_HDR_SIZE, msg, 100) == 0);
    devui_conn_deinit(c);
    free(c);
}

/* A message in pieces: the header of each piece is written over the end of the piece before it, and those bytes are
 * back in the queue after every send, also after the one the transport refused; a second message behind it is not
 * touched, and both go whole, in order. */
static void test_tx_in_place_pieces(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t msg[40], two[12], got[40];
    size_t got_len = 0;
    int i;
    devui_hdr_t h;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 16, 1000); /* 8 B of payload per frame */
    open_session(c, 1, 3);
    for (i = 0; i < 40; i++) {
        msg[i] = (uint8_t)(i + 1);
    }
    for (i = 0; i < 12; i++) {
        two[i] = (uint8_t)(0xA0 + i);
    }
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 48; /* three frames of 16 B; the fourth is refused */
    CHECK(devui_conn_send(c, 1, 0, msg, 40) == DEVUI_OK);
    CHECK(f.n_sent == 3 && f.again_n == 1 && c->txq_sent == 24 && devui_conn_tx_waiting(c));
    /* the item as it was written: its header, and every byte of the message (the 8 before the piece refused too) */
    CHECK(c->txq[0] == 0 && c->txq[1] == 0 && devui_get_u16(c->txq + 2) == 1 && devui_get_u16(c->txq + 8) == 40);
    CHECK(memcmp(c->txq + DEVUI_CONN_TXQ_HDR, msg, 40) == 0);
    CHECK(devui_conn_send(c, 1, 0, two, 12) == DEVUI_OK); /* behind it */
    CHECK(c->txq_len == 2u * DEVUI_CONN_TXQ_HDR + 40u + 12u);
    CHECK(memcmp(c->txq + 2u * DEVUI_CONN_TXQ_HDR + 40u, two, 12) == 0);
    f.room = 16; /* one more piece goes, the fifth is refused */
    devui_conn_tick(c);
    CHECK(f.n_sent == 4 && c->txq_sent == 32 && memcmp(c->txq + DEVUI_CONN_TXQ_HDR, msg, 40) == 0);
    CHECK(memcmp(c->txq + 2u * DEVUI_CONN_TXQ_HDR + 40u, two, 12) == 0);
    f.room = 1000;
    devui_conn_tick(c);
    CHECK(f.n_sent == 7 && !devui_conn_tx_waiting(c) && c->txq_len == 0);
    for (i = 0; i < 5 && i < f.n_sent; i++) { /* the first message: five pieces of 8 B, one id */
        h = sent_hdr(i);
        CHECK(h.type == DEVUI_T_DATA && h.session == 1 && h.id == 2 && f.sent[i].len == 16);
        CHECK(h.flags == (uint8_t)(i < 4 ? DEVUI_F_MORE : 0u));
        memcpy(got + got_len, f.sent[i].buf + 8, 8);
        got_len += 8;
    }
    CHECK(got_len == 40 && memcmp(got, msg, 40) == 0);
    h = sent_hdr(5); /* the second: 8 B and 4 B, the next id */
    CHECK(h.type == DEVUI_T_DATA && h.id == 3 && h.flags == DEVUI_F_MORE && f.sent[5].len == 16 &&
          memcmp(f.sent[5].buf + 8, two, 8) == 0);
    h = sent_hdr(6);
    CHECK(h.type == DEVUI_T_DATA && h.id == 3 && h.flags == 0 && f.sent[6].len == 12 &&
          memcmp(f.sent[6].buf + 8, two + 8, 4) == 0);
    CHECK(c->uplink_in_flight == 52);
    devui_conn_deinit(c);
    free(c);
}

/* Pieces smaller than a frame's header (a cloud that takes frames of 9 or 12 B): the header of a piece then lands on
 * the item's own header and on bytes of the pieces before it, and all of it is back after every send. */
static void test_tx_in_place_tiny_pieces(void)
{
    static const uint16_t frames[2] = {9, 12}; /* 1 B and 4 B of payload per frame */
    size_t k;
    for (k = 0; k < 2; k++) {
        devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
        uint8_t msg[20], got[20];
        size_t chunk = (size_t)frames[k] - DEVUI_HDR_SIZE, n_frames = (sizeof msg + chunk - 1u) / chunk, got_len = 0;
        int i;
        setup();
        CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
        to_ready(c, frames[k], 1000);
        open_session(c, 1, 3);
        for (i = 0; i < 20; i++) {
            msg[i] = (uint8_t)(0x40 + i);
        }
        f.n_sent = 0;
        f.again_on = 1;
        f.room = 3u * frames[k]; /* three frames go, the fourth is refused */
        CHECK(devui_conn_send(c, 1, DEVUI_F_TEXT, msg, sizeof msg) == DEVUI_OK);
        CHECK(f.n_sent == 3 && c->txq_sent == 3u * chunk && c->txq_len == DEVUI_CONN_TXQ_HDR + sizeof msg);
        CHECK(c->txq[0] == DEVUI_F_TEXT && c->txq[1] == 0 && devui_get_u16(c->txq + 2) == 1 &&
              devui_get_u32(c->txq + 4) == 0 && devui_get_u16(c->txq + 8) == sizeof msg);
        CHECK(memcmp(c->txq + DEVUI_CONN_TXQ_HDR, msg, sizeof msg) == 0);
        f.room = 1000;
        devui_conn_tick(c);
        CHECK(f.n_sent == (int)n_frames && c->txq_len == 0 && !devui_conn_tx_waiting(c));
        for (i = 0; i < f.n_sent; i++) {
            devui_hdr_t h = sent_hdr(i);
            size_t n = f.sent[i].len - DEVUI_HDR_SIZE;
            CHECK(h.type == DEVUI_T_DATA && h.session == 1 && h.id == 2 && n <= chunk);
            CHECK(h.flags == (uint8_t)(DEVUI_F_TEXT | (i + 1 < f.n_sent ? DEVUI_F_MORE : 0u)));
            if (got_len + n <= sizeof got) {
                memcpy(got + got_len, f.sent[i].buf + DEVUI_HDR_SIZE, n);
                got_len += n;
            }
        }
        CHECK(got_len == sizeof msg && memcmp(got, msg, sizeof msg) == 0);
        devui_conn_deinit(c);
        free(c);
    }
}

/* The queue's length while a message goes out: one that leaves at once never counts in the queue (the ESP-IDF port
 * reads the length from the app's task to admit the next send, and its own count still holds that message); one that
 * waited there counts until it left. */
static void test_tx_queue_length_while_sending(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t msg[100];
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 150); /* a window of 150 B: one message of 100 B, the next waits for CREDIT */
    open_session(c, 1, 3);
    memset(msg, 0x33, sizeof msg);
    f.n_sent = 0;
    f.watch = c;
    f.watch_len = 12345;
    CHECK(devui_conn_send(c, 1, 0, msg, sizeof msg) == DEVUI_OK);
    CHECK(f.n_sent == 1 && f.watch_len == 0 && c->txq_len == 0); /* out at once: the queue stayed empty */
    CHECK(devui_conn_send(c, 1, 0, msg, sizeof msg) == DEVUI_OK); /* no room in the window: it waits */
    CHECK(f.n_sent == 1 && c->txq_len == DEVUI_CONN_TXQ_HDR + sizeof msg);
    {
        uint8_t cr[8], v[4];
        size_t cu = 0;
        devui_put_u32(v, 100);
        (void)devui_tlv_put(cr, sizeof cr, &cu, DEVUI_TLV_CREDIT_BYTES, v, 4);
        f.watch_len = 12345;
        feed(c, DEVUI_T_CREDIT, 0, 0, 0, cr, cu);
        devui_conn_tick(c);
    }
    CHECK(f.n_sent == 2 && f.watch_len == DEVUI_CONN_TXQ_HDR + sizeof msg && c->txq_len == 0);
    f.watch = NULL;
    devui_conn_deinit(c);
    free(c);
}

/* A chunk of the bundle is built in txbuf: with a cloud that takes frames bigger than it, each chunk fits it, and the
 * bundle still goes whole and in order. */
static void test_bundle_chunk_fits_txbuf(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t bundle[3000];
    static uint8_t manifest[128];
    uint8_t p[32];
    size_t u = 0, i, sent = 0, mlen;
    uint8_t one = 1, st = 2, b2[2], b4[4], off[4];
    for (i = 0; i < sizeof bundle; i++) {
        bundle[i] = (uint8_t)(i * 13u + 5u);
    }
    mlen = manifest_for(manifest, sizeof manifest, bundle, sizeof bundle, "{\"container_sha256\":\"", "\"}");
    setup();
    cfg.bundle = bundle;
    cfg.bundle_size = sizeof bundle;
    cfg.manifest = manifest;
    cfg.manifest_size = mlen;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    /* HELLO_ACK: WANT from byte 0; frames of up to 4,096 B; a window that takes the bundle and the reserve */
    devui_put_u16(b2, 4096);
    devui_put_u32(b4, DEVUI_UPLOAD_RESERVE + 4000u);
    devui_put_u32(off, 0);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_MAX_TX_FRAME, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UPLINK_WINDOW, b4, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &st, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OFFSET, off, 4);
    f.n_sent = 0;
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    devui_conn_tick(c);
    CHECK(f.n_sent == (int)((sizeof bundle + DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE - 1u) / (DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE)));
    for (i = 0; i < (size_t)f.n_sent; i++) {
        devui_hdr_t h = sent_hdr((int)i);
        CHECK(h.type == DEVUI_T_BUNDLE_CHUNK && h.session == 0 && f.sent[i].len <= DEVUI_CONN_CTLBUF);
        CHECK(sent + f.sent[i].len - 8 <= sizeof bundle &&
              memcmp(f.sent[i].buf + 8, bundle + sent, f.sent[i].len - 8) == 0);
        sent += f.sent[i].len - 8;
    }
    CHECK(sent == sizeof bundle);
    devui_conn_deinit(c);
    free(c);
}

/* A message refused at its first piece is taken and waits whole, its id not spent; a frame with an id of its own built
 * meanwhile (the SESSION_CLOSE of a session too many) goes first, and the messages take the next ids: on the wire the
 * ids rise. */
static void test_again_ids_rise(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t a[10], b[3] = {1, 2, 3};
    int i;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    for (i = 0; i < 4; i++) {
        open_session(c, (uint16_t)(1 + i), (uint32_t)(3 + i));
    }
    memset(a, 0xA5, sizeof a);
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 0;
    CHECK(devui_conn_send(c, 0, 0, a, sizeof a) == DEVUI_OK);
    CHECK(f.n_sent == 0 && !devui_conn_tx_waiting(c)); /* waiting in the queue, as for credit: nothing held */
    feed_session_open_kind(c, 9, 7, 0);                 /* the 5th: SESSION_CLOSE 4429, refused too, and kept */
    CHECK(f.n_sent == 0 && devui_conn_tx_waiting(c));
    CHECK(devui_conn_send(c, 0, 0, b, sizeof b) == DEVUI_OK);
    f.room = 4096;
    devui_conn_tick(c);
    CHECK(f.n_sent == 3 && !devui_conn_tx_waiting(c));
    CHECK(sent_hdr(0).type == DEVUI_T_SESSION_CLOSE && sent_hdr(0).session == 9 && sent_hdr(0).id == 2);
    CHECK(sent_hdr(1).type == DEVUI_T_DATA && sent_hdr(1).id == 3 && f.sent[1].len == 8 + sizeof a);
    CHECK(sent_hdr(2).type == DEVUI_T_DATA && sent_hdr(2).id == 4 && f.sent[2].len == 8 + sizeof b);
    CHECK(count_session_close(9, DEVUI_CODE_QUOTA) == 1);
    /* a message sent while a control frame is held, with the queue empty and the transport taking again: it does not
     * pass the frame, nor take an id before it */
    f.n_sent = 0;
    f.room = 0;
    feed_session_open_kind(c, 10, 8, 0); /* SESSION_CLOSE, id 5, kept */
    f.room = 4096;
    CHECK(devui_conn_send(c, 0, 0, b, sizeof b) == DEVUI_OK);
    devui_conn_tick(c);
    CHECK(f.n_sent == 2 && sent_hdr(0).type == DEVUI_T_SESSION_CLOSE && sent_hdr(0).id == 5);
    CHECK(sent_hdr(1).type == DEVUI_T_DATA && sent_hdr(1).id == 6);
    devui_conn_deinit(c);
    free(c);
}

/* DATA before the bundle (§6.10) with the transport refusing: a message refused at its first piece is not passed by a
 * smaller chunk the transport would take. */
static void test_again_data_before_bundle(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t bundle[40], manifest[128];
    uint8_t p[32], one = 1, st = 2, b2[2], b4[4], off[4], m[32];
    size_t u = 0, i, mlen;
    for (i = 0; i < sizeof bundle; i++) {
        bundle[i] = (uint8_t)(i + 1u);
    }
    mlen = manifest_for(manifest, sizeof manifest, bundle, sizeof bundle, "{\"container_sha256\":\"", "\"}");
    setup();
    cfg.bundle = bundle;
    cfg.bundle_size = sizeof bundle;
    cfg.manifest = manifest;
    cfg.manifest_size = mlen;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    devui_put_u16(b2, 40);
    devui_put_u32(b4, DEVUI_UPLOAD_RESERVE + 4096u);
    devui_put_u32(off, 30); /* 10 B left: a chunk of 18 B on the wire */
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_MAX_TX_FRAME, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UPLINK_WINDOW, b4, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &st, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OFFSET, off, 4);
    f.again_on = 1;
    f.room = 0;
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    memset(m, 0x42, sizeof m);
    f.n_sent = 0;
    CHECK(devui_conn_send(c, 0, 0, m, sizeof m) == DEVUI_OK); /* 40 B on the wire: refused, it waits whole */
    f.room = 20;                                               /* the chunk would fit, the message not */
    devui_conn_tick(c);
    CHECK(f.n_sent == 0 && c->upload_offset == 30);
    f.room = 4096;
    devui_conn_tick(c);
    CHECK(f.n_sent == 2 && sent_hdr(0).type == DEVUI_T_DATA && sent_hdr(1).type == DEVUI_T_BUNDLE_CHUNK);
    CHECK(c->upload_offset == sizeof bundle);
    devui_conn_deinit(c);
    free(c);
}

/* The bundle refused mid-way: the same offset again, with the same id (no gap, no repeat); the bytes on the wire are
 * the container's, each once; and a DATA waiting for room goes before the next chunk (§6.10). */
static void test_again_bundle(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t bundle[200], manifest[128], up[200];
    uint8_t p[32], one = 1, st = 2, b2[2], b4[4], off[4], m[10];
    size_t u = 0, i, n_up = 0, mlen;
    uint32_t next_id = 2;
    for (i = 0; i < sizeof bundle; i++) {
        bundle[i] = (uint8_t)(i * 13u + 1u);
    }
    mlen = manifest_for(manifest, sizeof manifest, bundle, sizeof bundle, "{\"container_sha256\":\"", "\"}");
    setup();
    cfg.bundle = bundle;
    cfg.bundle_size = sizeof bundle;
    cfg.manifest = manifest;
    cfg.manifest_size = mlen;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    feed_challenge(c, 1);
    devui_put_u16(b2, 40); /* 32 B of payload per chunk */
    devui_put_u32(b4, DEVUI_UPLOAD_RESERVE + 4096u);
    devui_put_u32(off, 0);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_MAX_TX_FRAME, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UPLINK_WINDOW, b4, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_BUNDLE_STATUS, &st, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OFFSET, off, 4);
    feed(c, DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 80; /* two chunks */
    devui_conn_tick(c);
    CHECK(f.n_sent == 2 && c->upload_offset == 64 && c->uplink_in_flight == 64);
    devui_conn_tick(c); /* no room: the offset stays */
    CHECK(f.n_sent == 2 && c->upload_offset == 64);
    memset(m, 0x77, sizeof m);
    CHECK(devui_conn_send(c, 0, 0, m, sizeof m) == DEVUI_OK); /* refused too: it waits whole */
    f.room = 40; /* the DATA (18 B) fits, a chunk (40 B) does not after it */
    devui_conn_tick(c);
    CHECK(f.n_sent == 3 && sent_hdr(2).type == DEVUI_T_DATA && c->upload_offset == 64);
    f.room = 100000;
    devui_conn_tick(c);
    CHECK(c->upload_offset == sizeof bundle && !devui_conn_tx_waiting(c));
    for (i = 0; i < (size_t)f.n_sent; i++) {
        devui_hdr_t h = sent_hdr((int)i);
        CHECK(h.id == next_id); /* consecutive: no id spent on a chunk refused; the DATA took the next when it left */
        next_id++;
        if (h.type == DEVUI_T_BUNDLE_CHUNK) {
            CHECK(n_up + f.sent[i].len - 8 <= sizeof up);
            if (n_up + f.sent[i].len - 8 <= sizeof up) {
                memcpy(up + n_up, f.sent[i].buf + 8, f.sent[i].len - 8);
                n_up += f.sent[i].len - 8;
            }
        } else {
            CHECK(h.type == DEVUI_T_DATA);
        }
    }
    CHECK(n_up == sizeof bundle && memcmp(up, bundle, sizeof bundle) == 0);
    CHECK(c->uplink_in_flight == sizeof bundle + sizeof m);
    devui_conn_deinit(c);
    free(c);
}

/* devui_conn_tx_room: the port says it has room, and what is held goes at once, before the next tick; in the handshake
 * too (the HELLO). */
static void test_again_tx_room(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t hi[2] = {'h', 'i'};
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    f.again_on = 1;
    f.room = 0;
    feed_challenge(c, 1);
    devui_conn_tx_room(c); /* still no room */
    CHECK(f.n_sent == 0 && devui_conn_tx_waiting(c));
    f.room = 4096;
    devui_conn_tx_room(c);
    CHECK(f.n_sent == 1 && sent_hdr(0).type == DEVUI_T_HELLO && !devui_conn_tx_waiting(c));
    feed_hello_ack(c, 2, 4096, 16384);
    open_session(c, 1, 3);
    f.n_sent = 0;
    f.room = 0;
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, 4, hi, 2);
    CHECK(f.n_sent == 0 && devui_conn_tx_waiting(c));
    f.room = 4096;
    devui_conn_tx_room(c);
    CHECK(f.n_sent == 1 && sent_hdr(0).type == DEVUI_T_ACK && !devui_conn_tx_waiting(c));
    devui_conn_deinit(c);
    free(c);
}

/* A CREDIT refused stays pending and goes at the next tick, with what came in the meantime. */
static void test_again_credit(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t d[100];
    devui_tlv_t t;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 1, 3);
    memset(d, 1, sizeof d);
    f.n_sent = 0;
    feed(c, DEVUI_T_DATA, 0, 1, 4, d, sizeof d);
    f.again_on = 1;
    f.room = 0;
    f.now += DEVUI_CREDIT_FLUSH_MS;
    devui_conn_tick(c);
    CHECK(f.n_sent == 0 && f.again_n == 1);
    feed(c, DEVUI_T_DATA, 0, 1, 5, d, sizeof d);
    f.room = 4096;
    devui_conn_tick(c); /* the same instant: no 50 ms more */
    CHECK(f.n_sent == 1 && sent_hdr(0).type == DEVUI_T_CREDIT);
    CHECK(sent_tlv(0, DEVUI_TLV_CREDIT_BYTES, &t) && devui_get_u32(t.value) == 200);
    devui_conn_deinit(c);
    free(c);
}

/* Control frames refused past the backlog end the connection once, logged: never one lost in silence. */
static void test_again_backlog_full(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t hi[2] = {'h', 'i'};
    uint32_t id;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 1, 3);
    f.n_sent = 0;
    f.log[0] = '\0';
    f.again_on = 1;
    f.room = 0;
    for (id = 4; id < 4u + DEVUI_CONN_CTLQ / 10u; id++) { /* each ACK takes 2 + 8 B of the backlog */
        feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, id, hi, 2);
    }
    CHECK(f.closes == 0 && devui_conn_tx_waiting(c));
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, id, hi, 2);
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, id + 1u, hi, 2);
    CHECK(f.closes == 1 && f.last_close == DEVUI_CODE_NORMAL);
    CHECK(strstr(f.log, "fill the backlog") != NULL);
    /* the transport takes again: what was kept goes, in order, each once */
    f.room = 100000;
    devui_conn_tick(c);
    CHECK(f.n_sent == (int)(DEVUI_CONN_CTLQ / 10u) && sent_hdr(0).id == 4 && sent_hdr(f.n_sent - 1).id == id - 1u);
    devui_conn_on_closed(c, 0); /* the port reports the close: nothing is held for the next connection */
    CHECK(!devui_conn_tx_waiting(c));
    devui_conn_deinit(c);
    free(c);
}

/* The HELLO refused is kept and goes at the tick; one too long for the backlog ends that attempt, logged, once. */
static void test_again_hello(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static const char fw[] = "fw-0123456789abcdef0123456789abc";
    static const char key[] = "pk_0123456789abcdef0123456789abcdef0123456789abcdef0123456789ab";
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    f.again_on = 1;
    f.room = 0;
    feed_challenge(c, 1);
    CHECK(f.n_sent == 0 && f.closes == 0 && c->state == DEVUI_CONN_WAIT_HELLO_ACK && devui_conn_tx_waiting(c));
    f.room = 4096;
    devui_conn_tick(c);
    CHECK(f.n_sent == 1 && sent_hdr(0).type == DEVUI_T_HELLO && sent_hdr(0).id == 1 && !devui_conn_tx_waiting(c));
    feed_hello_ack(c, 2, 4096, 16384);
    CHECK(c->state == DEVUI_CONN_READY);
    devui_conn_deinit(c);
    setup(); /* a HELLO longer than the backlog */
    cfg.fw_version = fw;
    cfg.project_key = key;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    f.now += 2001;
    devui_conn_tick(c);
    devui_conn_on_open(c);
    f.again_on = 1;
    f.room = 0;
    f.log[0] = '\0';
    feed_challenge(c, 1);
    CHECK(f.n_sent == 0 && f.closes == 1 && strstr(f.log, "fill the backlog") != NULL);
    devui_conn_deinit(c);
    free(c);
}

/* What is held belongs to its connection (D8, at most once): a close drops it, and the next connection sends none of
 * it, nor half of a message. */
static void test_again_dropped_at_close(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t msg[20], hi[2] = {'h', 'i'};
    int i;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 16, 1000);
    open_session(c, 1, 3);
    memset(msg, 3, sizeof msg);
    f.again_on = 1;
    f.room = 16;
    CHECK(devui_conn_send(c, 1, 0, msg, sizeof msg) == DEVUI_OK);
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, 4, hi, 2);
    CHECK(devui_conn_tx_waiting(c));
    devui_conn_on_closed(c, 0);
    CHECK(!devui_conn_tx_waiting(c));
    f.again_on = 0;
    f.n_sent = 0;
    reconnect_ready(c);
    devui_conn_tick(c);
    CHECK(f.n_sent == 1 && sent_hdr(0).type == DEVUI_T_HELLO);
    for (i = 0; i < f.n_sent; i++) {
        CHECK(sent_hdr(i).type != DEVUI_T_DATA && sent_hdr(i).type != DEVUI_T_ACK);
    }
    CHECK(c->txq_len == 0);
    devui_conn_deinit(c);
    free(c);
}

/* A transport that fails (DEVUI_ERR) is not one that asks to try again: nothing is kept, as before the "try again". */
static void test_err_is_not_again(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t hi[2] = {'h', 'i'}, m[4] = {1, 2, 3, 4};
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 1, 3);
    f.n_sent = 0;
    f.fail_next = 1;
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, 4, hi, 2);
    CHECK(f.n_sent == 0 && !devui_conn_tx_waiting(c));
    f.fail_next = 1;
    CHECK(devui_conn_send(c, 1, 0, m, sizeof m) == DEVUI_ERR && c->txq_len == 0);
    devui_conn_tick(c);
    CHECK(f.n_sent == 0); /* neither the ACK nor the message comes back */
    CHECK(devui_conn_send(c, 1, 0, m, sizeof m) == DEVUI_OK && f.n_sent == 1 && sent_hdr(0).id == 3);
    devui_conn_deinit(c);
    free(c);
}

/* The factory reset's UNPAIR goes after what was held (one try: the core never waits); kept, it is not sent, and says
 * so (DEVUI_ERR). */
static void test_again_unpair(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t hi[2] = {'h', 'i'};
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 1, 3);
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 0;
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, 4, hi, 2);
    CHECK(devui_conn_unpair(c) == DEVUI_ERR && f.n_sent == 0 && f.closes == 1);
    devui_conn_deinit(c);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 1, 3);
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 0;
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, 4, hi, 2);
    f.room = 4096;
    CHECK(devui_conn_unpair(c) == DEVUI_OK && f.n_sent == 2);
    CHECK(sent_hdr(0).type == DEVUI_T_ACK && sent_hdr(1).type == DEVUI_T_UNPAIR && f.close_after == 2);
    devui_conn_deinit(c);
    free(c);
}

/* The rest of a message whose session closed meanwhile is dropped; the window keeps nothing of it that never left. */
static void test_again_session_closed_mid_message(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t msg[20];
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 16, 1000);
    open_session(c, 1, 3);
    memset(msg, 4, sizeof msg);
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 16;
    CHECK(devui_conn_send(c, 1, 0, msg, sizeof msg) == DEVUI_OK && f.n_sent == 1);
    feed(c, DEVUI_T_SESSION_CLOSE, 0, 1, 4, NULL, 0);
    f.room = 1000;
    devui_conn_tick(c);
    CHECK(f.n_sent == 1 && !devui_conn_tx_waiting(c) && c->txq_len == 0 && c->uplink_in_flight == 8);
    devui_conn_deinit(c);
    free(c);
}

/* How many times needle is in the log. */
static int log_count(const char *needle)
{
    int n = 0;
    const char *p = f.log;
    while ((p = strstr(p, needle)) != NULL) {
        n++;
        p += strlen(needle);
    }
    return n;
}

/* The portal's expression, `pair code ([0-9A-Z]{4})-([0-9A-Z]{4}) ttl=(\d+)`, on the whole line: the code's two groups
 * glued into code9 and the TTL into ttl; false when the line does not match it. */
static bool portal_match(const char *line, char code9[9], unsigned long *ttl)
{
    static const char head[] = "pair code ";
    size_t i, n = strlen(head);
    const char *d;
    if (strncmp(line, head, n) != 0) {
        return false;
    }
    for (i = 0; i < 9; i++) {
        char ch = line[n + i];
        if (i == 4 ? ch != '-' : !((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z'))) {
            return false;
        }
    }
    memcpy(code9, line + n, 4);
    memcpy(code9 + 4, line + n + 5, 4);
    code9[8] = '\0';
    if (strncmp(line + n + 9, " ttl=", 5) != 0) {
        return false;
    }
    d = line + n + 14;
    if (*d < '0' || *d > '9') {
        return false;
    }
    *ttl = 0;
    for (; *d >= '0' && *d <= '9'; d++) {
        *ttl = *ttl * 10u + (unsigned long)(*d - '0');
    }
    return *d == '\0';
}

/* The pairing code's contract line (F2 T12.9e): "pair code XXXX-XXXX ttl=NNN", which the portal reads from the USB.
 * The format is exact and matches the portal's expression; none without a valid code. In the core's log (INFO), only
 * for a code valid in the cloud (decision of 23/10): once per code, here with a cloud that sends no CODE_ACK (the line
 * at its CODE_ACK: test_pair_line_ack), DEVUI_PAIR_NO_ACK_WAIT_MS after its CODE went on a ready connection with no
 * 4429 for it: the new code, the renewed one, the earlier boot's code taken back, a code born offline once it went;
 * none for a code born offline that gave way to the kept one, none while a 4429 waits for the resend, none for a
 * connection that dropped before it; not on a reconnection's resend of a code that had its line, never with an owner,
 * never when the RNG refused (no code). DEVUI_PAIR_EV_CODE does not wait for it. */
/* The kept code handed out offline (F2 ble-pos, the dead link): with 60 s or less left at the CHALLENGE, a new code
 * takes its place (told, stored, sent as a new CODE); a renewal of it while still offline drops it for good; with no
 * kept code, the code born offline is the one that goes (nothing gives way). */
static void test_pair_kept_offline(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    char code[9];
    int last = -1;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    /* the new boot's CHALLENGE comes when the kept code has 60 s left (600 - 540): handed out offline, then replaced */
    reboot_later(c, 540000u);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) == 0 && f.pair_ttl == 600);
    connect_with(c, false, BASE);
    CHECK(strcmp(f.pair_code, code) != 0 && f.pair_ttl == 600 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 2);
    CHECK(strstr(f.log, "ended while offline") != NULL);
    CHECK(f.code_stores == 2 && memcmp(f.store_code, f.pair_code, 8) == 0);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_CODE, &t) && memcmp(t.value, f.pair_code, 8) == 0);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_TTL_S, &t) && devui_get_u16(t.value) == 600);
    memcpy(code, f.pair_code, 9);
    /* handed out offline and renewed while still offline (590 s): the renewal is a new code, and the kept one is gone
     * (the CHALLENGE does not bring it back over the renewal) */
    reboot_later(c, 5000u);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) == 0);
    devui_conn_start(c, DEVUI_START_DELIBERATE); /* trying, never connected: the renewal runs offline */
    f.now += 590000u;
    devui_conn_tick(c);
    CHECK(strcmp(f.pair_code, code) != 0 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 2 && c->kept_code[0] == '\0');
    memcpy(code, f.pair_code, 9);
    connect_with(c, false, BASE);
    CHECK(strcmp(f.pair_code, code) == 0 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 2);
    devui_conn_deinit(c);
    /* no kept code: born offline, it stays at the CHALLENGE and goes */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    connect_with(c, false, BASE);
    last = -1;
    CHECK(strcmp(f.pair_code, code) == 0 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 1);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    CHECK(last >= 0 && sent_tlv(last, DEVUI_TLV_PAIR_CODE, &t) && memcmp(t.value, code, 8) == 0);
    devui_conn_deinit(c);
    /* handed out offline, but used while the board was off (review of ble-pos): the HELLO_ACK says OWNED, and the
     * code never goes again (no CODE, no acceptance), nor survives the next boot */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    reboot_later(c, 10000u);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) == 0 && c->pair_provisional);
    connect_with(c, true, BASE);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0 && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1);
    CHECK(!c->pair_active && !c->store_has_code && c->kept_code[0] == '\0');
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS + 1000u;
    devui_conn_tick(c);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 0 && count_pair(DEVUI_PAIR_OP_CODE, NULL) == 0);
    reboot_later(c, 20000u);
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_OWNED && c->kept_code[0] == '\0');
    devui_conn_deinit(c);
    free(c);
}

static void feed_code_ack(devui_conn_t *c, uint32_t id, const char *code)
{
    feed_pair(c, id, DEVUI_PAIR_OP_CODE_ACK, DEVUI_TLV_PAIR_CODE, (const uint8_t *)code, 8);
}

/* DEVUI_PAIR_EV_ACCEPTED (F2, answer 41 of 25/10; spec §6.4, P63): the cloud's PAIR CODE_ACK with the active code, on
 * a connection ready in the limbo where that code went, with the code, its URL and what it has left; at each CODE_ACK
 * (a reconnection's resend gets its own). Controls: a cloud that sends no CODE_ACK (before P63) never gives the event,
 * however long it is silent (until 25/10 the SDK took 2 s of silence for it); a CODE_ACK of another code, of the code
 * before a renewal, with no code sent on this connection or with an owner is ignored, with no ERROR. The contract line
 * with a CODE_ACK: test_pair_line_ack. */
static void test_pair_code_accepted(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint64_t t0, born;
    char code[9], other[9];
    int last = -1;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    /* offline: born, none */
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    f.now += 5000u;
    devui_conn_tick(c);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 0);
    /* sent at the HELLO_ACK; a cloud with no CODE_ACK: the line after DEVUI_PAIR_NO_ACK_WAIT_MS, but never the event */
    connect_with(c, false, BASE);
    born = t0;
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 1);
    f.now += 60000u;
    devui_conn_tick(c);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 0);
    /* a CODE_ACK of another code: ignored, logged, no ERROR */
    memcpy(other, code, 9);
    other[0] = other[0] == 'A' ? 'B' : 'A';
    feed_code_ack(c, 3, other);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 0 && strstr(f.log, "CODE_ACK ignored: not the active code") != NULL);
    CHECK(strstr(f.log, other) == NULL); /* never the code in the log */
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 3) == 0);
    /* the CODE_ACK of the active code: the event, with the code, its URL and what it has left */
    feed_code_ack(c, 4, code);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 1 && f.pair_kind == (int)DEVUI_PAIR_EV_ACCEPTED);
    CHECK(strcmp(f.pair_code, code) == 0 && f.pair_has_url && strstr(f.pair_url, code) != NULL);
    CHECK(f.pair_ttl == (uint16_t)((born + DEVUI_PAIR_TTL_S * 1000u - f.now) / 1000u));
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 4) == 0);
    /* a reconnection's resend: its own CODE_ACK, its own event (the line does not repeat); the backoff's draw cut
     * short, so the code still has more than 60 s left at the HELLO_ACK whatever the RNG drew */
    devui_conn_on_closed(c, 0);
    f.now += 1000u;
    c->deadline = f.now;
    connect_with(c, false, BASE);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 1 && log_count("pair code ") == 1);
    feed_code_ack(c, 3, code);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 2);
    feed_code_ack(c, 4, code); /* a CODE_ACK repeated: the event again, the same code */
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 3 && strcmp(f.pair_code, code) == 0);
    /* renewed on the way (10 s before the end): the late CODE_ACK of the code before is ignored, the new one's counts */
    f.now = born + DEVUI_PAIR_TTL_S * 1000u - DEVUI_PAIR_RENEW_BEFORE_MS;
    devui_conn_tick(c);
    CHECK(c->state == DEVUI_CONN_READY && strcmp(f.pair_code, code) != 0);
    memcpy(other, code, 9);
    memcpy(code, f.pair_code, 9);
    feed_code_ack(c, 5, other);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 3 && log_count("CODE_ACK ignored: not the active code") == 2);
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 5) == 0);
    feed_code_ack(c, 6, code);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 4 && strcmp(f.pair_code, code) == 0);
    devui_conn_deinit(c);
    /* a 4429 for the CODE: the cloud sends no CODE_ACK; the event comes with the resend's */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    f.now += 100u;
    feed_error(c, 0, sent_hdr(last).id, DEVUI_CODE_QUOTA, 30000);
    f.now = t0 + DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 0);
    f.now = t0 + 100u + 30000u; /* the resend */
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 2);
    feed_code_ack(c, 3, code);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 1);
    devui_conn_deinit(c);
    /* an owner: no code, and a CODE_ACK is ignored */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_OWNED);
    feed_code_ack(c, 3, "K7Q2M9XD");
    f.now += 10000u;
    devui_conn_tick(c);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 0 && strstr(f.log, "CODE_ACK ignored: no code sent") != NULL);
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 3) == 0);
    devui_conn_deinit(c);
    free(c);
}

/* The contract line waits for the CODE_ACK (F2, answers 47 to 49 of 25/10): with the cloud's CODE_ACK of the active
 * code it goes at once (long before the 2 s of the rule before), with what the code has left; with a cloud that sent
 * no CODE_ACK in this boot (one before P63), DEVUI_PAIR_NO_ACK_WAIT_MS (5 s) after the CODE with no 4429; with a 4429,
 * none (not even at a stray CODE_ACK while the resend waits); a CODE_ACK of another code releases nothing. Once a
 * CODE_ACK came in this boot, a code with none never gets the line by the wait (the cloud did not keep it), only by its
 * own late CODE_ACK; a new boot starts with the wait again. devui_pair_code_trusted is the rule, the LED example's
 * too. */
static void test_pair_line_ack(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    char want[64], code[9], other[9];
    uint64_t t0;
    int last = -1;

    /* the rule itself */
    CHECK(devui_pair_code_trusted(true, false, 0) && devui_pair_code_trusted(true, true, 0));
    CHECK(!devui_pair_code_trusted(false, false, 0));
    CHECK(!devui_pair_code_trusted(false, false, DEVUI_PAIR_NO_ACK_WAIT_MS - 1u));
    CHECK(devui_pair_code_trusted(false, false, DEVUI_PAIR_NO_ACK_WAIT_MS)); /* the cloud before P63 */
    CHECK(!devui_pair_code_trusted(false, true, DEVUI_PAIR_NO_ACK_WAIT_MS)); /* a cloud with CODE_ACK did not confirm */
    CHECK(!devui_pair_code_trusted(false, true, 600000u));
    CHECK(DEVUI_PAIR_NO_ACK_WAIT_MS == 5000u); /* answer 49 of 25/10 */

    /* the CODE_ACK 300 ms after the CODE: the line at once, with what the code has left then, before the event */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    f.now = t0 + 300u;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 0);
    feed_code_ack(c, 3, code);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=599\n", code, code + 4);
    CHECK(log_count("pair code ") == 1 && strstr(f.log, want) != NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 1);
    feed_code_ack(c, 4, code); /* repeated: the event again, the line once per code */
    f.now = t0 + 60000u;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 1 && f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 2);
    /* the renewal with no CODE_ACK, in a boot whose cloud sends them: no line by the wait, however long */
    f.now = t0 + DEVUI_PAIR_TTL_S * 1000u - DEVUI_PAIR_RENEW_BEFORE_MS;
    devui_conn_tick(c);
    CHECK(strcmp(f.pair_code, code) != 0 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 2);
    memcpy(other, code, 9);
    memcpy(code, f.pair_code, 9);
    t0 = f.now;
    f.now = t0 + DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 1);
    feed_code_ack(c, 5, other); /* the code before's: nothing */
    f.now = t0 + 9000u;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 1);
    /* its own CODE_ACK, late (7 s after the CODE): its line then */
    f.now = t0 + 7000u + 2000u;
    feed_code_ack(c, 6, code);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=591\n", code, code + 4);
    CHECK(log_count("pair code ") == 2 && strstr(f.log, want) != NULL);
    /* a new boot: the wait again (the cloud may be another one) */
    reboot_later(c, 0u);
    CHECK(!c->pair_cloud_acks);
    devui_conn_deinit(c);

    /* a cloud with no CODE_ACK: none at 2 s (the rule before) nor at 5 s - 1 ms; the line at 5 s */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    f.now = t0 + 2000u;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 0);
    f.now = t0 + DEVUI_PAIR_NO_ACK_WAIT_MS - 1u;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 0);
    f.now = t0 + DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=595\n", code, code + 4);
    CHECK(log_count("pair code ") == 1 && strstr(f.log, want) != NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 0);
    devui_conn_deinit(c);

    /* a CODE_ACK of another code before the wait: no line then; the wait still gives it (no CODE_ACK of this code) */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    memcpy(other, code, 9);
    other[0] = other[0] == 'A' ? 'B' : 'A';
    f.now = t0 + 300u;
    feed_code_ack(c, 3, other);
    CHECK(log_count("pair code ") == 0 && f.pair_counts[DEVUI_PAIR_EV_ACCEPTED] == 0 && !c->pair_cloud_acks);
    f.now = t0 + DEVUI_PAIR_NO_ACK_WAIT_MS - 1u;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 0);
    f.now = t0 + DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 1 && strstr(f.log, other) == NULL);
    devui_conn_deinit(c);

    /* a 4429: no line by the wait, none at a stray CODE_ACK while the resend waits; the resend's CODE_ACK gives it */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    f.now = t0 + 100u;
    feed_error(c, 0, sent_hdr(last).id, DEVUI_CODE_QUOTA, 30000);
    f.now = t0 + 20000u;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 0);
    feed_code_ack(c, 4, code);
    CHECK(log_count("pair code ") == 0);
    f.now = t0 + 100u + 30000u; /* the resend */
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 2 && log_count("pair code ") == 0);
    f.now += 200u;
    feed_code_ack(c, 5, code);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=569\n", code, code + 4); /* 600 - 30.3 */
    CHECK(log_count("pair code ") == 1 && strstr(f.log, want) != NULL);
    devui_conn_deinit(c);
    free(c);
}

static void test_identity_contract_line(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    char line[DEVUI_IDENTITY_LINE_MAX], want[DEVUI_IDENTITY_LINE_MAX + 8];
    uint8_t pub[65];
    size_t i;

    /* the format: the id, then the public key in hex, lower case */
    for (i = 0; i < sizeof pub; i++) {
        pub[i] = (uint8_t)(i == 0 ? 0x04u : i * 7u);
    }
    memset(line, 'x', sizeof line);
    CHECK(devui_identity_line(line, "dvvwiyo3j5oblrmmwe5sftedzi", pub, NULL) == 169u);
    CHECK(strncmp(line, "identity dvvwiyo3j5oblrmmwe5sftedzi pk=04070e15", 47) == 0 && strlen(line) == 169u);
    /* the product's mark after all of it: what a reader of before looks for is the same */
    CHECK(devui_identity_line(line, "dvvwiyo3j5oblrmmwe5sftedzi", pub, (const uint8_t *)"\x01\x23\x45\x67\x89\xab\xcd\xef") ==
          DEVUI_IDENTITY_LINE_MAX - 1u);
    CHECK(strcmp(line + 169, " product=0123456789abcdef") == 0);
    /* no line with an id out of the alphabet, short, long, or a key that is not uncompressed */
    CHECK(devui_identity_line(line, "DVVWIYO3J5OBLRMMWE5SFTEDZI", pub, NULL) == 0 && line[0] == '\0');
    CHECK(devui_identity_line(line, "dvvwiyo3j5oblrmmwe5sftedz", pub, NULL) == 0);
    CHECK(devui_identity_line(line, "dvvwiyo3j5oblrmmwe5sftedzia", pub, NULL) == 0);
    CHECK(devui_identity_line(line, "dvvwiyo3j5oblrmmwe5sftedz1", pub, NULL) == 0);
    pub[0] = 0x02u;
    CHECK(devui_identity_line(line, "dvvwiyo3j5oblrmmwe5sftedzi", pub, NULL) == 0);
    CHECK(devui_identity_line(line, NULL, pub, NULL) == 0 && devui_identity_line(line, "dvvwiyo3j5oblrmmwe5sftedzi", NULL, NULL) == 0);

    /* the core writes it once, in devui_conn_init, with this board's id and key */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(log_count("identity ") == 1);
    snprintf(want, sizeof want, "identity %s pk=", c->device_id_b32);
    CHECK(strstr(f.log, want) != NULL && strstr(f.log, " product=") == NULL); /* no project_key in this firmware */
    devui_conn_deinit(c);
    setup();
    cfg.project_key = "abc";
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(strstr(f.log, " product=ba7816bf8f01cfea\n") != NULL); /* the first 8 bytes of SHA-256("abc") */
    devui_conn_deinit(c);
    free(c);
}

static void test_pair_contract_line(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    char line[DEVUI_PAIR_LINE_MAX], want[64], got[9], code[9];
    unsigned long ttl = 0;
    uint64_t t0;
    int last = -1;

    /* the format */
    memset(line, 'x', sizeof line);
    CHECK(devui_pair_line(line, "K7Q2M9XD", 600) == 27 && strcmp(line, "pair code K7Q2-M9XD ttl=600") == 0);
    CHECK(portal_match(line, got, &ttl) && strcmp(got, "K7Q2M9XD") == 0 && ttl == 600);
    CHECK(devui_pair_line(line, "0123ZZZZ", 0) == 25 && strcmp(line, "pair code 0123-ZZZZ ttl=0") == 0);
    CHECK(devui_pair_line(line, "ABCDEFGH", 65535) == DEVUI_PAIR_LINE_MAX - 1u);
    CHECK(strcmp(line, "pair code ABCD-EFGH ttl=65535") == 0 && portal_match(line, got, &ttl) && ttl == 65535);
    /* no line without a code of 8 characters of Crockford base32 */
    memset(line, 'x', sizeof line);
    CHECK(devui_pair_line(line, NULL, 600) == 0 && line[0] == '\0');
    memset(line, 'x', sizeof line);
    CHECK(devui_pair_line(line, "", 600) == 0 && line[0] == '\0');
    CHECK(devui_pair_line(line, "K7Q2M9X", 600) == 0 && line[0] == '\0');   /* 7 */
    CHECK(devui_pair_line(line, "K7Q2M9XDA", 600) == 0 && line[0] == '\0'); /* 9 */
    CHECK(devui_pair_line(line, "k7q2m9xd", 600) == 0);                     /* lower case */
    CHECK(devui_pair_line(line, "K7Q2M9XI", 600) == 0);                     /* I is not in Crockford's */
    CHECK(devui_pair_line(line, "K7Q2-M9X", 600) == 0);

    /* a new code, online in the limbo: the app hears of it at once, and the line goes DEVUI_PAIR_NO_ACK_WAIT_MS after
     * the CODE, with no 4429 for it: once, with the code the app was told and what it has left then */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(log_count("pair code ") == 0); /* nothing before a code */
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 1 && count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1);
    CHECK(log_count("pair code ") == 0); /* sent, not yet known to be kept */
    f.now = t0 + DEVUI_PAIR_NO_ACK_WAIT_MS - 1u;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 0);
    f.now = t0 + DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=595\n", f.pair_code, f.pair_code + 4);
    CHECK(log_count("pair code ") == 1 && strstr(f.log, want) != NULL);
    f.now += 60000u; /* once per code */
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 1);
    /* the renewal, 10 s before the end: one more line, the new code's */
    memcpy(code, f.pair_code, 9);
    f.now = t0 + 590000u;
    devui_conn_tick(c);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 2 && strcmp(f.pair_code, code) != 0);
    CHECK(log_count("pair code ") == 1);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=595\n", f.pair_code, f.pair_code + 4);
    CHECK(log_count("pair code ") == 2 && strstr(f.log, want) != NULL);
    /* a reconnection with ~500 s left: the same code goes to the cloud again, and no line (no event either); the log
     * starts empty, so a full log cannot hide a line */
    memcpy(code, f.pair_code, 9);
    devui_conn_on_closed(c, 0);
    f.now += 100000u;
    f.n_sent = 0;
    f.log[0] = '\0';
    connect_with(c, false, BASE);
    last = -1;
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1 && strcmp(f.pair_code, code) == 0);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 2 && log_count("pair code ") == 0);
    devui_conn_deinit(c);

    /* a 4429 for a new code: no line while the cloud does not have it, none at the resend itself, and the line once
     * the resend went through (DEVUI_PAIR_NO_ACK_WAIT_MS with no other 4429), with what the code has left then */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    last = -1;
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    memcpy(code, f.pair_code, 9);
    f.now += 100u;
    feed_error(c, 0, sent_hdr(last).id, DEVUI_CODE_QUOTA, 30000);
    CHECK(strstr(f.log, "refused with 4429") != NULL);
    f.now = t0 + DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 0);
    f.now = t0 + 100u + 30000u; /* the resend */
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 2 && strcmp(f.pair_code, code) == 0);
    CHECK(log_count("pair code ") == 0);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=564\n", code, code + 4); /* 600 - 0.1 - 30 - 5 */
    CHECK(log_count("pair code ") == 1 && strstr(f.log, want) != NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 1); /* the app was told once, at once */
    devui_conn_deinit(c);

    /* a 4429 slower than DEVUI_PAIR_NO_ACK_WAIT_MS: the line already went, and it goes again once the resend went
     * through, with what the code has left then (the newest line wins) */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    last = -1;
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, &last) == 1);
    memcpy(code, f.pair_code, 9);
    f.now = t0 + DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 1);
    f.now = t0 + 6000u;
    feed_error(c, 0, sent_hdr(last).id, DEVUI_CODE_QUOTA, 30000);
    f.now = t0 + 36000u - 1u;
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1 && log_count("pair code ") == 1);
    f.now = t0 + 36000u; /* the resend */
    devui_conn_tick(c);
    CHECK(count_pair(DEVUI_PAIR_OP_CODE, NULL) == 2 && log_count("pair code ") == 1);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=559\n", code, code + 4); /* 600 - 36 - 5 */
    CHECK(log_count("pair code ") == 2 && strstr(f.log, want) != NULL);
    devui_conn_deinit(c);

    /* the code used (PAIR_RESULT 0) before its line: none for a code the cloud has already taken */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    f.now += 500u;
    feed_pair_result(c, 3, 0);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    CHECK(strstr(f.log, "paired: the owner comes") != NULL && log_count("pair code ") == 0);
    devui_conn_deinit(c);

    /* a connection that drops before the line: none for it; the next connection's resend gives the line */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    f.now += 1000u;
    devui_conn_on_closed(c, 0);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 0);
    connect_with(c, false, BASE);
    CHECK(strcmp(f.pair_code, code) == 0 && log_count("pair code ") == 0);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=", code, code + 4);
    CHECK(log_count("pair code ") == 1 && strstr(f.log, want) != NULL);
    devui_conn_deinit(c);

    /* a code born offline that is itself the one sent: no line offline, one after the send, with what it has left */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    t0 = f.now;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && f.pair_counts[DEVUI_PAIR_EV_CODE] == 1);
    memcpy(code, f.pair_code, 9);
    f.now += 5000u;
    devui_conn_tick(c);
    CHECK(log_count("pair code ") == 0); /* offline: the cloud does not have it */
    connect_with(c, false, BASE);
    CHECK(strcmp(f.pair_code, code) == 0 && count_pair(DEVUI_PAIR_OP_CODE, NULL) == 1);
    CHECK(log_count("pair code ") == 0);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=%u\n", code, code + 4,
             (unsigned)((t0 + DEVUI_PAIR_TTL_S * 1000u - f.now) / 1000u));
    CHECK(log_count("pair code ") == 1 && strstr(f.log, want) != NULL);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 1);
    devui_conn_deinit(c);

    /* the earlier boot's code taken back (T12.8): its line once it went in this boot, with what it has left */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, false, BASE);
    f.now += 5000u;
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK);
    memcpy(code, f.pair_code, 9);
    reboot_later(c, 30000u); /* clears the log */
    connect_with(c, false, BASE);
    CHECK(log_count("pair code ") == 0); /* the app did not ask yet */
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) == 0 && f.pair_ttl == 575);
    CHECK(log_count("pair code ") == 0);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=570\n", code, code + 4);
    CHECK(log_count("pair code ") == 1 && strstr(f.log, want) != NULL);
    /* the app asks before connecting: the kept code is handed out offline (F2 ble-pos), with no line until it went;
     * the CHALLENGE keeps it, and its line comes once it went, with what it has left */
    reboot_later(c, 10000u);
    CHECK(devui_conn_pair_begin(c) == DEVUI_OK && strcmp(f.pair_code, code) == 0);
    CHECK(log_count("pair code ") == 0);
    connect_with(c, false, BASE);
    CHECK(strcmp(f.pair_code, code) == 0 && f.pair_ttl == 565 && f.pair_counts[DEVUI_PAIR_EV_CODE] == 2);
    CHECK(log_count("pair code ") == 0);
    f.now += DEVUI_PAIR_NO_ACK_WAIT_MS;
    devui_conn_tick(c);
    snprintf(want, sizeof want, "pair code %.4s-%.4s ttl=560\n", code, code + 4);
    CHECK(log_count("pair code ") == 1 && strstr(f.log, want) != NULL);
    devui_conn_deinit(c);
    /* an owner: refused, and no line; the RNG refused: no code, and no line */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, BASE);
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_OWNED && log_count("pair code ") == 0);
    devui_conn_deinit(c);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    f.rng_fail = 1;
    CHECK(devui_conn_pair_begin(c) == DEVUI_ERR_NO_ENTROPY && log_count("pair code ") == 0);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_CODE] == 0);
    devui_conn_deinit(c);
    free(c);
}

/* --- the call of another device (F3 B18 stage 4, spec §13f, P73) --------------------------------------------------- */

/* What the calls' callbacks saw. */
static struct {
    int n;
    uint8_t status, result;
    uint8_t data[4200];
    size_t len;
    bool text;
    uint32_t retry;
    uint16_t error_code;
    void *ctx;
    devui_conn_t *again_c; /* the callback calls again on this connection, once */
    int again_rc;
    devui_conn_t *stop_c; /* the callback stops this connection, once */
} calls;

static void call_cb(void *ctx, const devui_conn_call_result_t *r)
{
    calls.n++;
    calls.status = r->status;
    calls.result = r->result;
    calls.len = r->len < sizeof calls.data ? r->len : sizeof calls.data;
    if (calls.len > 0) {
        memcpy(calls.data, r->data, calls.len);
    }
    calls.text = r->text;
    calls.retry = r->retry_after_ms;
    calls.error_code = r->error_code;
    calls.ctx = ctx;
    if (calls.again_c != NULL) {
        devui_conn_t *c = calls.again_c;
        calls.again_c = NULL;
        calls.again_rc = devui_conn_call(c, "portao", 6, NULL, 0, 0, call_cb, NULL);
    }
    if (calls.stop_c != NULL) {
        devui_conn_t *c = calls.stop_c;
        calls.stop_c = NULL;
        devui_conn_stop(c);
    }
}

static int call_str(devui_conn_t *c, const char *alias, const char *data, uint32_t timeout_ms)
{
    return devui_conn_call(c, alias, strlen(alias), (const uint8_t *)data, data == NULL ? 0 : strlen(data), timeout_ms,
                           call_cb, &calls);
}

static void feed_call_reply(devui_conn_t *c, uint32_t id, uint32_t call_id, uint8_t result, uint8_t flags,
                            const uint8_t *d, uint16_t n, uint32_t retry)
{
    uint8_t p[1100], b4[4], r4[4];
    size_t u = 0;
    devui_put_u32(b4, call_id);
    devui_put_u32(r4, retry);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CALL_ID, b4, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CALL_RESULT, &result, 1);
    if (flags != 0) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CALL_FLAGS, &flags, 1);
    }
    if (d != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CALL_DATA, d, n);
    }
    if (retry != 0) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_RETRY_AFTER_MS, r4, 4);
    }
    feed(c, DEVUI_T_CALL_REPLY, 0, 0, id, p, u);
}

static int count_type(uint8_t type)
{
    int i, n = 0;
    for (i = 0; i < f.n_sent; i++) {
        n += sent_hdr(i).type == type;
    }
    return n;
}

/* The bit 3 of OPTIONS and the session of another device (SESSION_KIND 3, decision D2 of 27/10): it opens as a
 * browser's does, its kind reaches the event, and its REQUEST is answered. */
static void test_device_session_opens(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t ask[2] = {'o', 'k'};
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_with(c, true, NULL);
    f.n_sent = 0;
    f.session_kind = 0xFFu;
    feed_session_open_kind(c, 3, 3, DEVUI_SESSION_KIND_DEVICE);
    CHECK(f.n_sent == 0 && count_session_close(3, DEVUI_CODE_BAD_FRAME) == 0); /* no SESSION_CLOSE: it opened */
    CHECK(f.session_opened == 1 && devui_rx_session_is_open(&c->rx, 3) &&
          f.session_kind == DEVUI_SESSION_KIND_DEVICE);
    feed(c, DEVUI_T_DATA, DEVUI_F_REQUEST, 3, 4, ask, 2);
    CHECK(f.n_data == 1 && f.data_session == 3 && (f.data_flags & DEVUI_F_REQUEST) != 0);
    CHECK(devui_conn_reply(c, c->conn_seq, 3, 4, 0, ask, 2) == DEVUI_OK);
    CHECK(f.n_sent == 1 && sent_hdr(0).type == DEVUI_T_DATA && sent_hdr(0).id == 4 &&
          (sent_hdr(0).flags & DEVUI_F_REPLY) != 0);
    devui_conn_deinit(c);
    free(c);
}

/* A call: the CALL as spec §13f.1 has it (session 0, an origin id, flags 0, the alias, the timeout and the data, no
 * uplink credit taken) and the CALL_REPLY to the callback, once: the answer with its TEXT, a refusal with its wait, a
 * result this version does not know. */
static void test_call_basic(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    devui_hdr_t h;
    static const uint8_t ans[] = "{\"ok\":true}";
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    memset(&calls, 0, sizeof calls);
    f.n_sent = 0;
    CHECK(call_str(c, "portao", "{\"acao\":\"abrir\"}", 0) == DEVUI_OK);
    CHECK(f.n_sent == 1 && calls.n == 0);
    h = sent_hdr(0);
    CHECK(h.type == DEVUI_T_CALL && h.session == 0 && h.flags == 0 && h.id == 2); /* the HELLO took 1 */
    CHECK(sent_tlv(0, DEVUI_TLV_CALL_ALIAS, &t) && t.len == 6 && memcmp(t.value, "portao", 6) == 0);
    CHECK(sent_tlv(0, DEVUI_TLV_CALL_TIMEOUT_MS, &t) && devui_get_u32(t.value) == DEVUI_CALL_TIMEOUT_MAX_MS);
    CHECK(sent_tlv(0, DEVUI_TLV_CALL_DATA, &t) && t.len == 16 && memcmp(t.value, "{\"acao\":\"abrir\"}", 16) == 0);
    CHECK(!sent_tlv(0, DEVUI_TLV_CALL_FLAGS, &t)); /* bytes: the call has no TEXT */
    CHECK(c->uplink_in_flight == 0); /* no credit taken (§13f.1) */
    feed_call_reply(c, 3, 2, DEVUI_CALL_RESULT_OK, DEVUI_F_TEXT, ans, 11, 0);
    CHECK(calls.n == 1 && calls.status == DEVUI_CALL_RESULT_OK && calls.text && calls.len == 11 &&
          memcmp(calls.data, ans, 11) == 0 && calls.ctx == &calls);
    feed_call_reply(c, 4, 2, DEVUI_CALL_RESULT_OK, 0, ans, 11, 0); /* again: not waited for any more */
    CHECK(calls.n == 1 && strstr(f.log, "CALL_REPLY of a call not waited for") != NULL);

    /* a refusal: limite with the cloud's wait; no data even if one came */
    f.n_sent = 0;
    CHECK(call_str(c, "portao", "x", 3000) == DEVUI_OK);
    CHECK(f.n_sent == 1 && sent_hdr(0).id == 3 && sent_tlv(0, DEVUI_TLV_CALL_TIMEOUT_MS, &t) &&
          devui_get_u32(t.value) == 3000u);
    feed_call_reply(c, 5, 3, DEVUI_CALL_RESULT_LIMIT, DEVUI_F_TEXT, ans, 11, 1500);
    CHECK(calls.n == 2 && calls.status == DEVUI_CALL_RESULT_LIMIT && calls.result == DEVUI_CALL_RESULT_LIMIT &&
          calls.retry == 1500u && calls.len == 0 && !calls.text);
    /* a result this version does not know: an error with no name, the value kept */
    CHECK(call_str(c, "portao", "x", 60000) == DEVUI_OK);
    CHECK(sent_tlv(f.n_sent - 1, DEVUI_TLV_CALL_TIMEOUT_MS, &t) && devui_get_u32(t.value) == 10000u);
    feed_call_reply(c, 6, 4, 200, 0, NULL, 0, 0);
    CHECK(calls.n == 3 && calls.status == DEVUI_CALL_STATUS_ERROR && calls.result == 200);
    /* each result of the table keeps its value */
    CHECK(call_str(c, "portao", NULL, 0) == DEVUI_OK);
    CHECK(sent_tlv(f.n_sent - 1, DEVUI_TLV_CALL_DATA, &t) && t.len == 0);
    feed_call_reply(c, 7, 5, DEVUI_CALL_RESULT_UNSUPPORTED, 0, NULL, 0, 0);
    CHECK(calls.n == 4 && calls.status == DEVUI_CALL_RESULT_UNSUPPORTED);
    /* an ERROR of the cloud with the id of a CALL ends it */
    CHECK(call_str(c, "portao", "x", 0) == DEVUI_OK);
    {
        uint8_t p[16], code[2];
        size_t u = 0;
        devui_put_u16(code, DEVUI_CODE_BAD_FRAME);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ERROR_CODE, code, 2);
        feed(c, DEVUI_T_ERROR, 0, 0, 6, p, u);
    }
    CHECK(calls.n == 5 && calls.status == DEVUI_CALL_STATUS_ERROR && calls.error_code == DEVUI_CODE_BAD_FRAME);
    /* the callback may call again: its slot is free by then */
    CHECK(call_str(c, "portao", "x", 0) == DEVUI_OK);
    calls.again_c = c;
    feed_call_reply(c, 8, 7, DEVUI_CALL_RESULT_OK, 0, NULL, 0, 0);
    CHECK(calls.n == 6 && calls.again_rc == DEVUI_OK && sent_hdr(f.n_sent - 1).type == DEVUI_T_CALL &&
          sent_hdr(f.n_sent - 1).id == 8);
    devui_conn_deinit(c);
    free(c);
}

/* What devui_conn_call refuses, with nothing sent: the alias, the size, the state, the fifth call waiting. */
static void test_call_refused(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t big[DEVUI_CALL_DATA_MAX + 1];
    int i;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    memset(&calls, 0, sizeof calls);
    CHECK(call_str(c, "portao", "x", 0) == DEVUI_ERR_STATE); /* not ready */
    to_ready(c, 4096, 16384);
    f.n_sent = 0;
    CHECK(call_str(c, "Portao", "x", 0) == DEVUI_ERR_INVALID);
    CHECK(call_str(c, "porta_1", "x", 0) == DEVUI_ERR_INVALID);
    CHECK(call_str(c, "", "x", 0) == DEVUI_ERR_INVALID);
    CHECK(call_str(c, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "x", 0) == DEVUI_ERR_INVALID); /* 33 */
    CHECK(call_str(c, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-9", "x", 0) == DEVUI_OK);         /* 32, the most */
    CHECK(devui_conn_call(c, "portao", 6, NULL, 3, 0, call_cb, NULL) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_call(c, NULL, 0, big, 1, 0, call_cb, NULL) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_call(c, "portao", 6, big, sizeof big, 0, call_cb, NULL) == DEVUI_ERR_TOO_LARGE);
    CHECK(devui_conn_call(c, "portao", 6, big, DEVUI_CONN_TXQ, 0, call_cb, NULL) == DEVUI_ERR_TOO_LARGE); /* never
                                                                                                         * fits */
    CHECK(f.n_sent == 1);
    for (i = 0; i < (int)DEVUI_CALL_MAX - 1; i++) {
        CHECK(call_str(c, "portao", "x", 0) == DEVUI_OK);
    }
    CHECK(call_str(c, "portao", "x", 0) == DEVUI_ERR_CALLS); /* DEVUI_CALL_MAX wait */
    CHECK(f.n_sent == (int)DEVUI_CALL_MAX && calls.n == 0);
    devui_conn_deinit(c);
    free(c);
}

/* The wait: no CALL_REPLY in the timeout and the grace gives sem_resposta, once; a CALL_REPLY after it is dropped. The
 * connection's end: a call that left gets sem_resposta, one still in the queue was never sent. */
static void test_call_timeout_and_close(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t msg[100];
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    memset(&calls, 0, sizeof calls);
    memset(msg, 7, sizeof msg);
    CHECK(call_str(c, "portao", "x", 2000) == DEVUI_OK);
    f.now += 2000 + DEVUI_CALL_GRACE_MS - 1;
    devui_conn_tick(c);
    CHECK(calls.n == 0);
    f.now += 1;
    devui_conn_tick(c);
    CHECK(calls.n == 1 && calls.status == DEVUI_CALL_RESULT_NO_REPLY);
    devui_conn_tick(c);
    CHECK(calls.n == 1);
    feed_call_reply(c, 3, 2, DEVUI_CALL_RESULT_OK, 0, NULL, 0, 0); /* late */
    CHECK(calls.n == 1);
    devui_conn_deinit(c);

    /* the end of the connection: one sent, one behind a DATA that waits for credit */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 150);
    memset(&calls, 0, sizeof calls);
    CHECK(call_str(c, "portao", "a", 0) == DEVUI_OK); /* out at once */
    CHECK(devui_conn_send(c, 0, 0, msg, 100) == DEVUI_OK);
    CHECK(devui_conn_send(c, 0, 0, msg, 100) == DEVUI_OK); /* no credit for it: it waits */
    f.n_sent = 0;
    CHECK(call_str(c, "portao", "b", 0) == DEVUI_OK); /* behind it, in order */
    CHECK(f.n_sent == 0);
    devui_conn_on_closed(c, 1006);
    CHECK(calls.n == 2 && calls.status == DEVUI_CALL_STATUS_NOT_SENT); /* the second, after the first's sem_resposta
                                                                        * (test_call_close_sent) */
    connect_with(c, true, NULL); /* nothing of them on the next connection */
    f.n_sent = 0;
    devui_conn_tick(c);
    CHECK(count_type(DEVUI_T_CALL) == 0 && calls.n == 2);
    devui_conn_deinit(c);
    free(c);
}

/* A callback of the connection's end that calls again (devui_conn_on_closed, devui_conn_stop): refused with
 * DEVUI_ERR_STATE, never sent on the transport that closed nor left waiting for the next connection, whose ids start
 * again (a CALL_REPLY of it would name the stale call). */
static void test_call_again_at_close(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    size_t i;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    memset(&calls, 0, sizeof calls);
    CHECK(call_str(c, "portao", "a", 0) == DEVUI_OK);
    calls.again_c = c;
    calls.again_rc = 99;
    f.n_sent = 0;
    devui_conn_on_closed(c, 1006);
    CHECK(calls.n == 1 && calls.status == DEVUI_CALL_RESULT_NO_REPLY && calls.again_rc == DEVUI_ERR_STATE);
    CHECK(count_type(DEVUI_T_CALL) == 0);
    for (i = 0; i < DEVUI_CALL_MAX; i++) {
        CHECK(!c->calls[i].used);
    }
    /* the next connection: its CALL_REPLY with the same id finds nothing */
    connect_with(c, true, NULL);
    feed_call_reply(c, 3, 2, DEVUI_CALL_RESULT_OK, 0, NULL, 0, 0);
    CHECK(calls.n == 1);
    /* the stop: the same */
    CHECK(call_str(c, "portao", "a", 0) == DEVUI_OK);
    calls.again_c = c;
    calls.again_rc = 99;
    devui_conn_stop(c);
    CHECK(calls.n == 2 && calls.again_rc == DEVUI_ERR_STATE);
    for (i = 0; i < DEVUI_CALL_MAX; i++) {
        CHECK(!c->calls[i].used);
    }
    devui_conn_deinit(c);
    free(c);
}

/* The callback of a call's timeout stops the SDK (devui_conn_tick): nothing more goes from that tick, not even the
 * CREDIT that was due in it, to the transport it closed. */
static void test_call_stop_in_timeout(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t big[100];
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    open_session(c, 5, 3);
    memset(&calls, 0, sizeof calls);
    memset(big, 1, sizeof big);
    CHECK(call_str(c, "portao", "a", 1000) == DEVUI_OK);
    feed(c, DEVUI_T_DATA, 0, 5, 4, big, sizeof big); /* its CREDIT waits for the tick */
    f.n_sent = 0;
    f.now += 1000 + DEVUI_CALL_GRACE_MS;
    calls.stop_c = c;
    devui_conn_tick(c);
    CHECK(calls.n == 1 && calls.status == DEVUI_CALL_RESULT_NO_REPLY && c->state == DEVUI_CONN_STOPPED);
    CHECK(count_type(DEVUI_T_CREDIT) == 0);
    devui_conn_deinit(c);
    free(c);
}

/* Each end's status, apart: the call sent gets sem_resposta at the close. */
static void test_call_close_sent(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    memset(&calls, 0, sizeof calls);
    CHECK(call_str(c, "portao", "a", 0) == DEVUI_OK);
    devui_conn_on_closed(c, 1006);
    CHECK(calls.n == 1 && calls.status == DEVUI_CALL_RESULT_NO_REPLY);
    devui_conn_deinit(c);
    free(c);
}

/* A CALL bigger than a frame: pieces of MAX_TX_FRAME with MORE, one id, in a row, no credit taken; behind a DATA that
 * waits for credit it waits too, and goes right after it. */
static void test_call_pieces_and_order(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t data[4000], got[4200];
    uint8_t msg[300];
    size_t got_len = 0;
    int i, n;
    devui_tlv_t t;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 1024, 400);
    memset(&calls, 0, sizeof calls);
    for (i = 0; i < (int)sizeof data; i++) {
        data[i] = (uint8_t)(i * 7);
    }
    f.n_sent = 0;
    CHECK(devui_conn_call(c, "portao", 6, data, sizeof data, 0, call_cb, NULL) == DEVUI_OK);
    n = f.n_sent;
    CHECK(n == 4); /* 4,000 + 19 B of TLVs in pieces of 1,016 */
    for (i = 0; i < n; i++) {
        devui_hdr_t h = sent_hdr(i);
        CHECK(h.type == DEVUI_T_CALL && h.id == 2 && h.session == 0 &&
              h.flags == (uint8_t)(i < n - 1 ? DEVUI_F_MORE : 0u));
        CHECK(f.sent[i].len <= 1024);
        memcpy(got + got_len, f.sent[i].buf + 8, f.sent[i].len - 8);
        got_len += f.sent[i].len - 8;
    }
    CHECK(find_tlv(got, got_len, DEVUI_TLV_CALL_DATA, &t) && t.len == sizeof data &&
          memcmp(t.value, data, sizeof data) == 0);
    CHECK(c->uplink_in_flight == 0);
    /* behind a DATA that waits for credit */
    memset(msg, 1, sizeof msg);
    CHECK(devui_conn_send(c, 0, 0, msg, 300) == DEVUI_OK);
    CHECK(devui_conn_send(c, 0, 0, msg, 300) == DEVUI_OK); /* 600 > 400: waits */
    f.n_sent = 0;
    CHECK(devui_conn_call(c, "portao", 6, data, 200, 0, call_cb, NULL) == DEVUI_OK); /* 200 B: above the room left */
    CHECK(f.n_sent == 0);
    feed_u32_tlv(c, DEVUI_T_CREDIT, 0, DEVUI_TLV_CREDIT_BYTES, 300); /* 300 in flight after the DATA: the CALL goes
                                                                       * all the same */
    CHECK(f.n_sent == 2 && sent_hdr(0).type == DEVUI_T_DATA && sent_hdr(0).id == 4 &&
          sent_hdr(1).type == DEVUI_T_CALL && sent_hdr(1).id == 5);
    devui_conn_deinit(c);
    free(c);
}

/* The way out with no room in the middle of a CALL (DEVUI_ERR_AGAIN): the rest of it goes before anything else, the
 * ACK of a DATA received meanwhile only after it, so nothing comes between its pieces (§13f.1). */
static void test_call_again_in_a_row(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t data[40];
    uint8_t hi[2] = {'h', 'i'};
    int i;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 24, 1000); /* 16 B of payload per frame */
    open_session(c, 1, 3);
    memset(&calls, 0, sizeof calls);
    memset(data, 5, sizeof data);
    f.n_sent = 0;
    f.again_on = 1;
    f.room = 48; /* two frames of 24 B */
    CHECK(devui_conn_call(c, "portao", 6, data, sizeof data, 0, call_cb, NULL) == DEVUI_OK);
    CHECK(f.n_sent == 2 && devui_conn_tx_waiting(c));
    feed(c, DEVUI_T_DATA, DEVUI_F_ACK_REQ, 1, 4, hi, 2); /* its ACK waits behind the CALL */
    CHECK(f.n_sent == 2);
    f.room = 1000;
    devui_conn_tick(c);
    CHECK(!devui_conn_tx_waiting(c));
    for (i = 0; i < f.n_sent - 1; i++) {
        devui_hdr_t h = sent_hdr(i);
        CHECK(h.type == DEVUI_T_CALL && h.id == 2 && h.flags == (uint8_t)(i < f.n_sent - 2 ? DEVUI_F_MORE : 0u));
    }
    CHECK(sent_hdr(f.n_sent - 1).type == DEVUI_T_ACK);
    /* the CALL_REPLY names it: its first piece gave it the id */
    feed_call_reply(c, 5, 2, DEVUI_CALL_RESULT_BUSY, 0, NULL, 0, 0);
    CHECK(calls.n == 1 && calls.status == DEVUI_CALL_RESULT_BUSY);
    devui_conn_deinit(c);
    free(c);
}

/* A CALL_REPLY in pieces (§13f.1): reassembled up to MAX_RX_MSG + 64 B, to the callback whole. */
static void test_call_reply_in_pieces(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    static uint8_t ans[3000], p[3100];
    size_t u = 0, off = 0;
    uint8_t b4[4], ok = 0;
    int i;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(c, 4096, 16384);
    memset(&calls, 0, sizeof calls);
    for (i = 0; i < (int)sizeof ans; i++) {
        ans[i] = (uint8_t)(i * 3);
    }
    CHECK(call_str(c, "portao", "x", 0) == DEVUI_OK);
    devui_put_u32(b4, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CALL_ID, b4, 4);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CALL_RESULT, &ok, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CALL_DATA, ans, sizeof ans);
    while (off < u) {
        size_t n = u - off < 1016 ? u - off : 1016;
        feed(c, DEVUI_T_CALL_REPLY, (uint8_t)(off + n < u ? DEVUI_F_MORE : 0u), 0, 3, p + off, n);
        off += n;
        CHECK(calls.n == (off < u ? 0 : 1));
    }
    CHECK(calls.status == DEVUI_CALL_RESULT_OK && calls.len == sizeof ans && memcmp(calls.data, ans, sizeof ans) == 0);
    devui_conn_deinit(c);
    free(c);
}

/* --- the account's preferences (T20.1 of the time zone, spec §13l, P83) ------------------------------------------ */

/* A boot in the middle of a connection, back to READY with the same owner. */
static void reboot_keep(devui_conn_t *c)
{
    reboot(c);
    connect_gen(c, true, 100u);
}

/* A PREFS with the three texts (NULL leaves one out). */
static void feed_prefs(devui_conn_t *c, uint16_t session, uint32_t id, const char *tz, const char *px, const char *lc)
{
    uint8_t p[256];
    size_t u = 0;
    if (tz != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_TIME_ZONE, tz, (uint16_t)strlen(tz));
    }
    if (px != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_POSIX_TZ, px, (uint16_t)strlen(px));
    }
    if (lc != NULL) {
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_LOCALE, lc, (uint16_t)strlen(lc));
    }
    feed(c, DEVUI_T_PREFS, 0, session, id, p, u);
}

static bool prefs_are(const devui_prefs_frame_t *p, const char *tz, const char *px, const char *lc)
{
    return strcmp(p->time_zone, tz) == 0 && strcmp(p->posix_tz, px) == 0 && strcmp(p->locale, lc) == 0;
}

static bool kept_are(const devui_conn_t *c, const char *tz, const char *px, const char *lc)
{
    devui_prefs_frame_t p;
    return devui_conn_get_prefs(c, &p) && prefs_are(&p, tz, px, lc);
}

/* --- the reset the cloud has not confirmed (spec §6.4) ------------------------------------------------------------- */

/* What a port erases at a factory reset, but the key and what devui_reset_keeps_key keeps. */
static void erase_as_port(void)
{
    f.has_store = f.has_base = f.has_owner = f.has_gen = f.has_code = 0;
    f.prefs_len = 0;
}

/* The factory reset as a port does it, the key kept, then the next boot. */
static devui_reset_t reset_offline(devui_conn_t *c)
{
    devui_reset_t r = devui_reset_begin(&hal.storage, 0);
    (void)devui_conn_unpair(c);
    erase_as_port();
    CHECK(devui_reset_end(&hal.storage) == DEVUI_OK);
    reboot(c);
    return r;
}

/* The UNPAIR at sent[i] is signed over generation gen */
static bool unpair_of(const devui_conn_t *c, int i, uint32_t gen)
{
    uint8_t m[DEVUI_UNPAIR_GEN_MSG_LEN], h[32];
    devui_tlv_t t;
    devui_unpair_message_gen(m, c->device_id, gen);
    test_sha256(m, sizeof m, h);
    return sent_hdr(i).type == DEVUI_T_UNPAIR && sent_tlv(i, DEVUI_TLV_SIGNATURE, &t) && t.len == 64 &&
           memcmp(t.value, h, 32) == 0;
}

/* The reset with no internet: the next connection's first frame after the HELLO_ACK is the UNPAIR signed with the
 * generation that ended; no READY, no session, no PAIRED while the cloud says that owner; again at each connection (the
 * notice lost, the power cut), until a HELLO_ACK says there is none. Then the limbo, ready to pair, and the next owner
 * is one as any other. */
static void test_reset_owed(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    int i;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    devui_conn_on_closed(c, 0); /* the network goes */
    CHECK(reset_offline(c) == DEVUI_RESET_OWED);
    CHECK(c->reset_owed && c->reset_gen == 100u && c->owner == 0 && c->owner_gen == 0u);
    for (i = 0; i < 3; i++) {
        f.n_sent = 0;
        f.closes = 0;
        f.n_states = 0;
        connect_to_ack(c);
        /* the HELLO asks for no session: the cloud opens none meanwhile */
        CHECK(f.n_sent == 1 && sent_tlv(0, DEVUI_TLV_MAX_SESSIONS, &t) && t.value[0] == 0);
        f.n_sent = 0;
        {
            uint8_t g[4];
            devui_put_u32(g, 100u);
            feed_hello_ack_gen(c, 2, true, i == 1 ? NULL : g, 4); /* the second with no OWNER_GEN: the same */
        }
        CHECK(c->state == DEVUI_CONN_WAIT_HELLO_ACK && f.n_sent == 1 && unpair_of(c, 0, 100u));
        CHECK(f.closes == 1 && f.last_close == DEVUI_CODE_NORMAL && f.close_after == 1);
        open_session(c, 1, 3); /* what the cloud had on the way: nothing */
        CHECK(f.n_sent == 1 && f.closes == 1 && c->state == DEVUI_CONN_WAIT_HELLO_ACK);
        CHECK(!f.has_owner && !f.has_gen && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0);
        if (i == 0) {
            devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
            CHECK(c->state == DEVUI_CONN_WAIT_RETRY && c->deadline - f.now <= 4000u); /* soon: it only asks again */
        } else {
            reboot(c); /* the power cut at once: the next boot repeats */
            CHECK(c->reset_owed);
        }
    }
    /* the cloud took it: no owner */
    connect_gen(c, false, 0u);
    CHECK(c->state == DEVUI_CONN_READY && !c->reset_owed && c->owner == 1);
    reboot(c);
    CHECK(!c->reset_owed);
    f.n_sent = 0;
    connect_to_ack(c);
    CHECK(sent_tlv(0, DEVUI_TLV_MAX_SESSIONS, &t) && t.value[0] == 4); /* as any device */
    feed_hello_ack_gen(c, 2, false, NULL, 0);
    devui_conn_on_closed(c, 0);
    f.n_sent = 0;
    connect_gen(c, true, 200u);
    CHECK(c->state == DEVUI_CONN_READY && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1 && f.store_gen == 200u);
    CHECK(f.n_sent == 1); /* the HELLO alone: the next owner is never reset */
    devui_conn_deinit(c);
    free(c);
}

/* Another ownership in the cloud (the owner changed with the device off): the one that ended is over, and the new one
 * is not reset. The connection that announced no session ends, and the next one is the new owner's. */
static void test_reset_owed_other_owner(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    devui_conn_on_closed(c, 0);
    CHECK(reset_offline(c) == DEVUI_RESET_OWED);
    f.n_sent = f.closes = 0;
    connect_gen(c, true, 200u);
    CHECK(f.n_sent == 1 && f.closes == 1 && !c->reset_owed); /* the HELLO, no UNPAIR */
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    f.closes = 0;
    connect_gen(c, true, 200u);
    CHECK(c->state == DEVUI_CONN_READY && f.closes == 0 && c->owner == 2 && f.store_gen == 200u);
    reboot(c);
    CHECK(!c->reset_owed);
    devui_conn_deinit(c);
    free(c);
}

/* With the build's owner keys, only a signed word ends the wait: a gateway that forges OWNED = 0, or another
 * generation, never brings the old owner back. The limbo unsigned is the limbo (it pairs), and the notice stays kept. */
static void test_reset_owed_signed(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    uint8_t sig[76];
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 100u, sig);
    feed_hello_ack_sig(c, 100u, sig);
    CHECK(c->owner_gen == 100u);
    devui_conn_on_closed(c, 0);
    CHECK(reset_offline(c) == DEVUI_RESET_OWED);
    /* another generation, unsigned: the notice again */
    connect_to_ack(c);
    f.n_sent = 0;
    feed_hello_ack_sig(c, 200u, NULL);
    CHECK(c->state != DEVUI_CONN_READY && f.n_sent == 1 && unpair_of(c, 0, 100u) && c->reset_owed);
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    /* OWNED = 0 unsigned: the limbo, with a code; the notice stays */
    connect_to_ack(c);
    feed_hello_ack_unown(c, NULL);
    CHECK(c->state == DEVUI_CONN_READY && c->reset_owed && devui_conn_pair_begin(c) == DEVUI_OK);
    devui_conn_on_closed(c, 0);
    /* and the old owner's own signature, replayed after it: never taken */
    connect_to_ack(c);
    f.n_sent = 0;
    owner_sig_of(c, owner_keys_t[0], 100u, sig);
    feed_hello_ack_sig(c, 100u, sig);
    CHECK(c->state != DEVUI_CONN_READY && f.n_sent == 1 && unpair_of(c, 0, 100u));
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0);
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    /* the cloud has the old owner again: the next HELLO asks for no session, as before that limbo */
    f.n_sent = 0;
    connect_to_ack(c);
    CHECK(sent_tlv(0, DEVUI_TLV_MAX_SESSIONS, &t) && t.value[0] == 0);
    feed_hello_ack_unown(c, NULL);
    devui_conn_on_closed(c, 0);
    /* a new owner, signed, after the limbo: taken on this very connection */
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 200u, sig);
    feed_hello_ack_sig(c, 200u, sig);
    CHECK(c->state == DEVUI_CONN_READY && !c->reset_owed && c->owner_gen == 200u);
    CHECK(f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1);
    /* reset again, and the end signed: confirmed at once */
    devui_conn_on_closed(c, 0);
    CHECK(reset_offline(c) == DEVUI_RESET_OWED && c->reset_gen == 200u);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 200u, sig);
    feed_hello_ack_unown(c, sig);
    CHECK(c->state == DEVUI_CONN_READY && !c->reset_owed);
    devui_conn_deinit(c);
    free(c);
}

/* This HELLO_ACK is of an ownership a reset ended: the UNPAIR signed with it, the close, no READY, nothing taken. */
static bool told_again(const devui_conn_t *c, uint32_t gen)
{
    return c->state != DEVUI_CONN_READY && f.n_sent == 1 && unpair_of(c, 0, gen) &&
           f.last_close == DEVUI_CODE_NORMAL && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 0;
}

/* The generation a reset ended stays ended after the cloud confirmed it, across boots and other owners: a cloud that
 * says it again (its memory of the limbo was wrong, or a restored backup) hears the UNPAIR again. Only a generation
 * above it is an owner, and an owner with none (its generation was not written) is one too: nobody new is kept out. */
static void test_reset_floor(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_tlv_t t;
    int stores;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    devui_conn_on_closed(c, 0);
    CHECK(reset_offline(c) == DEVUI_RESET_OWED);
    connect_gen(c, false, 0u); /* no owner: confirmed, and wrong */
    CHECK(c->state == DEVUI_CONN_READY);
    devui_conn_on_closed(c, 0);
    reboot(c);
    stores = f.rst_stores;
    connect_to_ack(c);
    f.n_sent = 0;
    {
        uint8_t g[4];
        devui_put_u32(g, 100u);
        feed_hello_ack_gen(c, 2, true, g, 4);
    }
    CHECK(told_again(c, 100u));
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    connect_to_ack(c);
    f.n_sent = 0;
    {
        uint8_t g[4];
        devui_put_u32(g, 60u); /* an earlier one: signed with the one the cloud has, or it would refuse the UNPAIR */
        feed_hello_ack_gen(c, 2, true, g, 4);
    }
    CHECK(told_again(c, 60u));
    CHECK(f.rst_stores == stores); /* nothing written: it says so at each connection */
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    /* the next owner, and the ended ones again on its connection: ignored */
    connect_gen(c, true, 200u);
    CHECK(c->state == DEVUI_CONN_READY && c->owner_gen == 200u && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1);
    f.owner_events = 0;
    feed_owner_changed(c, 0, 3, 100u);
    feed_owner_changed(c, 0, 4, 60u);
    CHECK(c->owner_gen == 200u && f.owner_events == 0);
    feed_owner_changed(c, 0, 5, 150u); /* above the floor, below this one (a restored backup): a change, as always */
    CHECK(c->owner_gen == 150u && f.owner_events == 1);
    devui_conn_on_closed(c, 0);
    /* unlinked by the cloud, and paired again: the floor is the reset's only */
    connect_gen(c, false, 0u);
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, 201u);
    CHECK(c->state == DEVUI_CONN_READY && c->owner_gen == 201u);
    devui_conn_on_closed(c, 0);
    /* another reset, and the first owner of all: still ended, also while this one waits */
    CHECK(reset_offline(c) == DEVUI_RESET_OWED);
    connect_to_ack(c);
    f.n_sent = 0;
    {
        uint8_t g[4];
        devui_put_u32(g, 100u);
        feed_hello_ack_gen(c, 2, true, g, 4);
    }
    CHECK(told_again(c, 100u) && c->reset_owed);
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    connect_gen(c, false, 0u);
    CHECK(!c->reset_owed);
    devui_conn_on_closed(c, 0);
    /* a reset in the limbo keeps the floor */
    CHECK(reset_offline(c) == DEVUI_RESET_CLEAN);
    connect_to_ack(c);
    CHECK(sent_tlv(f.n_sent - 1, DEVUI_TLV_MAX_SESSIONS, &t) && t.value[0] == 4);
    f.n_sent = 0;
    {
        uint8_t g[4];
        devui_put_u32(g, 201u);
        feed_hello_ack_gen(c, 2, true, g, 4);
    }
    CHECK(told_again(c, 201u));
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    /* an owner the cloud has with no generation */
    connect_gen(c, true, 0u);
    CHECK(c->state == DEVUI_CONN_READY && c->owner == 2);
    devui_conn_deinit(c);
    free(c);
}

/* With the build's owner keys: the old owner's own signature, replayed after the reset of another one, or after the
 * signed end of its own. */
static void test_reset_floor_signed(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t a[76], b[76], sig[76];
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    owner_sig_of(c, owner_keys_t[0], 100u, a);
    owner_sig_of(c, owner_keys_t[0], 200u, b);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 100u, a);
    devui_conn_on_closed(c, 0);
    CHECK(reset_offline(c) == DEVUI_RESET_OWED);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 200u, b); /* another owner: taken on the next connection */
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 200u, b);
    CHECK(c->state == DEVUI_CONN_READY && c->owner_gen == 200u);
    devui_conn_on_closed(c, 0);
    CHECK(reset_offline(c) == DEVUI_RESET_OWED && c->reset_gen == 200u);
    connect_to_ack(c);
    f.n_sent = 0;
    feed_hello_ack_sig(c, 100u, a); /* the first owner's, replayed: not "another owner" */
    CHECK(told_again(c, 100u) && c->reset_owed);
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[0], 200u, sig);
    feed_hello_ack_unown(c, sig); /* the end signed: confirmed */
    CHECK(c->state == DEVUI_CONN_READY && !c->reset_owed);
    devui_conn_on_closed(c, 0);
    reboot(c);
    connect_to_ack(c);
    f.n_sent = 0;
    feed_hello_ack_sig(c, 200u, b);
    CHECK(told_again(c, 200u));
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    owner_sig_of(c, owner_keys_t[0], 201u, sig);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 201u, sig);
    CHECK(c->state == DEVUI_CONN_READY && c->owner_gen == 201u && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1);
    devui_conn_deinit(c);
    free(c);
}

/* A floor no honest cloud gave (far ahead of its clock): only that very generation is ended, or no owner would ever
 * pass again. With owner keys it cannot be one: only a signed generation is taken. */
static void test_reset_floor_ahead_of_the_clock(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    const uint32_t legit = (uint32_t)(1791900000000ull / 1000u);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 0xFFFFFFFFu);
    devui_conn_on_closed(c, 0);
    CHECK(reset_offline(c) == DEVUI_RESET_OWED);
    connect_gen(c, false, 0u);
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, legit);
    CHECK(c->state == DEVUI_CONN_READY && c->owner_gen == legit);
    devui_conn_on_closed(c, 0);
    CHECK(reset_offline(c) == DEVUI_RESET_OWED && c->reset_gen == legit); /* and the next reset puts the floor right */
    devui_conn_deinit(c);
    free(c);
}

/* An owner the device was told of, whose generation it never got: the flash knows it before the HELLO_ACK that would
 * bring it, so a reset after a reboot, or with the network down, still changes the identity instead of leaving that
 * owner in the cloud. Written once, and gone once the generation comes or the cloud has no owner. */
static void test_reset_unknown_owner(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t sig[76];
    int stores, i;
    /* the pairing told (PAIR RESULT 0), and the network goes before the next HELLO_ACK */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, false, 0u);
    feed_pair_result(c, 3, 0);
    devui_conn_on_closed(c, 0);
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_NEW_KEY); /* offline, in the same boot */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, false, 0u);
    feed_pair_result(c, 3, 0);
    devui_conn_on_closed(c, 0);
    reboot(c);
    connect_gen(c, true, 100u); /* its generation came: known from here on */
    CHECK(c->state == DEVUI_CONN_READY && f.pair_counts[DEVUI_PAIR_EV_PAIRED] == 1);
    stores = f.rst_stores;
    for (i = 0; i < 3; i++) { /* no write at a connection that changed nothing */
        devui_conn_on_closed(c, 0);
        connect_gen(c, true, 100u);
    }
    CHECK(f.rst_stores == stores);
    devui_conn_on_closed(c, 0);
    CHECK(reset_offline(c) == DEVUI_RESET_OWED);
    devui_conn_deinit(c);
    /* the pairing undone before the HELLO_ACK: no owner */
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, false, 0u);
    feed_pair_result(c, 3, 1); /* one that was not done marks nothing */
    CHECK(!f.has_rst);
    feed_pair_result(c, 4, 0);
    devui_conn_on_closed(c, 0);
    connect_gen(c, false, 0u);
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_CLEAN);
    devui_conn_deinit(c);
    /* with owner keys, OWNED = 1 with no signature that verifies: the RAM alone knew it */
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 100u, NULL);
    CHECK(c->state == DEVUI_CONN_READY && c->owner_unsigned);
    stores = f.rst_stores;
    devui_conn_on_closed(c, 0);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 100u, NULL);
    CHECK(f.rst_stores == stores);
    devui_conn_on_closed(c, 0);
    reboot(c);
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_NEW_KEY); /* before any HELLO_ACK, or never started */
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    feed_hello_ack_sig(c, 100u, NULL);
    owner_sig_of(c, owner_keys_t[0], 100u, sig);
    feed_owner_changed_sig(c, 3, 100u, sig); /* the signature on the same connection */
    CHECK(c->owner == 2 && c->owner_gen == 100u);
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_OWED);
    devui_conn_deinit(c);
    /* a write cut between the generation and the owner: the generation names it */
    setup();
    f.has_owner = 1;
    f.store_owner = 1;
    f.has_gen = 1;
    f.store_gen = 9u;
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_OWED);
    free(c);
}

/* What devui_reset_begin decides, and the power cut in the middle of the erase. */
static void test_reset_begin(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup(); /* new, or in the limbo: nothing to tell, and the key stays */
    CHECK(devui_reset_unfinished(&hal.storage) == DEVUI_RESET_NONE);
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_CLEAN);
    CHECK(devui_reset_unfinished(&hal.storage) == DEVUI_RESET_CLEAN);
    CHECK(devui_reset_end(&hal.storage) == DEVUI_OK && devui_reset_unfinished(&hal.storage) == DEVUI_RESET_NONE);
    f.has_owner = 1;
    f.store_owner = 1;
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_CLEAN);
    CHECK(devui_reset_end(&hal.storage) == DEVUI_OK);
    /* an owner with a generation: owed; cut in the middle of the erase (the owner gone), the next boot knows it */
    f.store_owner = 2;
    f.has_gen = 1;
    f.store_gen = 7u;
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_OWED);
    f.has_owner = 0;
    CHECK(devui_reset_unfinished(&hal.storage) == DEVUI_RESET_OWED);
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_OWED); /* a second reset meanwhile: the same notice */
    erase_as_port();
    CHECK(devui_reset_end(&hal.storage) == DEVUI_OK && devui_reset_unfinished(&hal.storage) == DEVUI_RESET_NONE);
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_OWED); /* and one before the cloud confirmed */
    CHECK(devui_reset_end(&hal.storage) == DEVUI_OK);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK && c->reset_owed && c->reset_gen == 7u);
    devui_conn_deinit(c);
    /* cut before the erase began: the owner still in the storage is not one */
    f.has_owner = 1;
    f.store_owner = 2;
    f.has_gen = 1;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK && c->owner == 0 && c->owner_gen == 0u);
    devui_conn_deinit(c);
    /* another product's firmware: owed first (the key signs the notice), then, with no owner, a new key */
    CHECK(devui_reset_begin(&hal.storage, DEVUI_RESET_PRODUCT) == DEVUI_RESET_OWED);
    erase_as_port();
    CHECK(devui_reset_end(&hal.storage) == DEVUI_OK);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, false, 0u);
    devui_conn_deinit(c);
    CHECK(devui_reset_begin(&hal.storage, DEVUI_RESET_PRODUCT) == DEVUI_RESET_NEW_KEY);
    CHECK(devui_reset_unfinished(&hal.storage) == DEVUI_RESET_NEW_KEY);
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_NEW_KEY); /* cut there, a plain reset ends it the same */
    CHECK(devui_reset_end(&hal.storage) == DEVUI_OK);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK && !c->reset_owed);
    devui_conn_deinit(c);
    /* an owner the notice cannot name (no generation kept, or a pairing never signed), or a storage that does not keep
     * the notice: the key goes, as before, so that owner never comes back */
    setup();
    f.has_owner = 1;
    f.store_owner = 2;
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_NEW_KEY);
    setup();
    CHECK(devui_reset_begin(&hal.storage, DEVUI_RESET_UNKNOWN) == DEVUI_RESET_NEW_KEY);
    setup();
    f.has_owner = 1;
    f.store_owner = 2;
    f.has_gen = 1;
    f.store_gen = 7u;
    f.rst_store_fail = 1;
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_NEW_KEY);
    free(c);
}

/* The UNPAIR of a reset online, and its reconnection before the cloud marked it: the notice again, then the limbo. */
/* A reset asked inside OWNER_CHANGED: the port writes what it is there (devui_reset_begin) and runs it once the callback
 * returned, when the core has stored the new generation: that ownership ends, not the one before it. */
static void ask_in_callback(void *ctx, uint32_t gen)
{
    (void)ctx;
    (void)gen;
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_OWED);
}

static void test_reset_asked_in_owner_changed(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    ev.owner_changed = ask_in_callback;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, 200u); /* the new owner: the callback asks */
    CHECK(c->owner_gen == 200u && devui_reset_unfinished(&hal.storage) == DEVUI_RESET_OWED);
    CHECK(devui_reset_begin(&hal.storage, 0) == DEVUI_RESET_OWED); /* the port's turn, the callback returned */
    CHECK(devui_get_u32(f.store_rst + 1) == 200u);
    f.n_sent = 0;
    CHECK(devui_conn_unpair(c) == DEVUI_OK && unpair_of(c, 0, 200u));
    erase_as_port();
    CHECK(devui_reset_end(&hal.storage) == DEVUI_OK);
    reboot(c);
    CHECK(c->reset_owed && c->reset_gen == 200u && c->owner == 0 && c->owner_gen == 0u);
    free(c);
}

static void test_reset_owed_online(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    f.n_sent = 0;
    CHECK(reset_offline(c) == DEVUI_RESET_OWED);
    CHECK(f.n_sent == 1 && unpair_of(c, 0, 100u));
    connect_to_ack(c);
    f.n_sent = 0;
    f.sign_fail = 1; /* a signature that fails: nothing unsigned goes, and the next connection tries again */
    {
        uint8_t g[4];
        devui_put_u32(g, 100u);
        feed_hello_ack_gen(c, 2, true, g, 4);
    }
    CHECK(f.n_sent == 0 && c->state != DEVUI_CONN_READY && c->reset_owed);
    f.sign_fail = 0;
    devui_conn_on_closed(c, DEVUI_CODE_NORMAL);
    connect_gen(c, false, 0u);
    CHECK(c->state == DEVUI_CONN_READY && !c->reset_owed);
    devui_conn_deinit(c);
    free(c);
}

/* The PREFS frame (§13l.2): accepted, kept in the RAM and in the storage and told; the same three again, nothing;
 * refused with 4400 (a POSIX_TZ out of the grammar, a TIME_ZONE or a LOCALE out of their rules, one missing, on a
 * session other than 0, in the limbo), nothing kept, nothing told, and the earlier ones stay; a store that fails holds
 * in the RAM until the boot; a boot reads them back; the factory reset forgets them; the 1.0 mode ignores the frame.
 * The control of the scope's "posix_tz malformado mantém o fuso anterior": the case EST5EDT (summer time with no
 * dates) below. */
static void test_prefs_frame(void)
{
    static const uint8_t bad_blob[] = {3, 'U', 'T', 'C', 4, 'U', 'T', 'C', '0', 2, 'E', 'N'};
    static const uint8_t good_blob[] = {3, 'U', 'T', 'C', 4, 'U', 'T', 'C', '0', 2, 'e', 'n'};
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_prefs_frame_t p;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(!devui_conn_get_prefs(c, &p)); /* none yet */
    connect_gen(c, true, 100u);
    f.n_sent = 0;
    feed_prefs(c, 0, 5, "America/Sao_Paulo", "<-03>3", "pt-BR");
    CHECK(f.n_sent == 0 && f.prefs_events == 1 && prefs_are(&f.prefs_ev, "America/Sao_Paulo", "<-03>3", "pt-BR"));
    CHECK(kept_are(c, "America/Sao_Paulo", "<-03>3", "pt-BR") && f.prefs_stores == 1);
    CHECK(f.prefs_len == 3u + 17u + 6u + 5u && f.store_prefs[0] == 17u && memcmp(f.store_prefs + 1, "America/", 8) == 0);
    feed_prefs(c, 0, 6, "America/Sao_Paulo", "<-03>3", "pt-BR"); /* the same three: nothing */
    CHECK(f.n_sent == 0 && f.prefs_events == 1 && f.prefs_stores == 1);
    /* refused: 4400 with the frame's session and id, and the zone kept stays (the scope's control), in the RAM and
     * byte for byte in the storage */
    {
        uint8_t before[DEVUI_PREFS_STORE_MAX];
        size_t before_len = f.prefs_len;
        memcpy(before, f.store_prefs, sizeof before);
        feed_prefs(c, 0, 7, "America/New_York", "EST5EDT", "en");
        CHECK(f.prefs_len == before_len && memcmp(before, f.store_prefs, before_len) == 0);
        reboot_keep(c);
        CHECK(kept_are(c, "America/Sao_Paulo", "<-03>3", "pt-BR"));
    }
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 7) == 1);
    CHECK(f.prefs_events == 1 && f.prefs_stores == 1 && kept_are(c, "America/Sao_Paulo", "<-03>3", "pt-BR"));
    feed_prefs(c, 0, 8, "America//New_York", "EST5EDT,M3.2.0,M11.1.0", "en"); /* the TIME_ZONE */
    feed_prefs(c, 0, 9, "America/New_York", "EST5EDT,M3.2.0,M11.1.0", "EN");  /* the LOCALE */
    feed_prefs(c, 0, 10, "America/New_York", NULL, "en");                     /* the POSIX_TZ missing */
    feed_prefs(c, 0, 11, "America/New_York", "EST5EDT,M3.2.0,M11.1.0,", "en"); /* text after the rule */
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 8) == 1 && count_errors(DEVUI_CODE_BAD_FRAME, 0, 9) == 1 &&
          count_errors(DEVUI_CODE_BAD_FRAME, 0, 10) == 1 && count_errors(DEVUI_CODE_BAD_FRAME, 0, 11) == 1);
    open_session(c, 1, 12);
    feed_prefs(c, 1, 13, "America/New_York", "EST5EDT,M3.2.0,M11.1.0", "en"); /* of the connection only */
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 1, 13) == 1);
    CHECK(f.prefs_events == 1 && f.prefs_stores == 1 && kept_are(c, "America/Sao_Paulo", "<-03>3", "pt-BR"));
    CHECK(c->state == DEVUI_CONN_READY && f.closes == 0);
    /* control: the same path with a good frame changes them */
    feed_prefs(c, 0, 14, "America/New_York", "EST5EDT,M3.2.0,M11.1.0", "en");
    CHECK(f.prefs_events == 2 && prefs_are(&f.prefs_ev, "America/New_York", "EST5EDT,M3.2.0,M11.1.0", "en"));
    CHECK(kept_are(c, "America/New_York", "EST5EDT,M3.2.0,M11.1.0", "en") && f.prefs_stores == 2);
    /* only the locale changes: a change too */
    feed_prefs(c, 0, 15, "America/New_York", "EST5EDT,M3.2.0,M11.1.0", "pt-BR");
    CHECK(f.prefs_events == 3 && f.prefs_stores == 3);
    /* a store that fails: told and kept in the RAM, logged; the boot reads back the last one stored */
    f.prefs_store_fail = 1;
    f.log[0] = '\0';
    feed_prefs(c, 0, 16, "Europe/Lisbon", "WET0WEST,M3.5.0/1,M10.5.0", "pt-BR");
    CHECK(f.prefs_events == 4 && kept_are(c, "Europe/Lisbon", "WET0WEST,M3.5.0/1,M10.5.0", "pt-BR"));
    CHECK(strstr(f.log, "did not keep the preferences") != NULL);
    f.prefs_store_fail = 0;
    reboot(c);
    CHECK(kept_are(c, "America/New_York", "EST5EDT,M3.2.0,M11.1.0", "pt-BR") && f.prefs_events == 4);
    /* the factory reset forgets them (and the port erases the key) */
    connect_gen(c, true, 100u);
    CHECK(devui_conn_unpair(c) == DEVUI_OK && !devui_conn_get_prefs(c, &p));
    devui_conn_deinit(c);

    setup(); /* in the limbo: 4400, nothing kept nor told */
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, false, 0u);
    f.n_sent = 0;
    feed_prefs(c, 0, 3, "America/Sao_Paulo", "<-03>3", "pt-BR");
    CHECK(count_errors(DEVUI_CODE_BAD_FRAME, 0, 3) == 1 && f.prefs_events == 0 && f.prefs_stores == 0);
    CHECK(!devui_conn_get_prefs(c, &p) && strstr(f.log, "PREFS refused in the limbo") != NULL);
    devui_conn_deinit(c);

    setup(); /* the 1.0 mode: an unknown type, ignored and logged (P7), no ERROR */
    cfg.proto_1_0 = true;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    f.n_sent = 0;
    feed_prefs(c, 0, 3, "America/Sao_Paulo", "<-03>3", "pt-BR");
    CHECK(f.n_sent == 0 && f.prefs_events == 0 && !devui_conn_get_prefs(c, &p));
    devui_conn_deinit(c);

    setup(); /* a value in the storage that does not read back by the rules: none, and a warning */
    memcpy(f.store_prefs, bad_blob, sizeof bad_blob);
    f.prefs_len = sizeof bad_blob;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(!devui_conn_get_prefs(c, &p) && strstr(f.log, "do not read back") != NULL);
    devui_conn_deinit(c);
    setup(); /* control: the same blob with a good LOCALE reads back */
    memcpy(f.store_prefs, good_blob, sizeof good_blob);
    f.prefs_len = sizeof good_blob;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(kept_are(c, "UTC", "UTC0", "en"));
    devui_conn_deinit(c);
    free(c);
}

/* The rules of the three texts (§13l.2, §13l.3), beside the vectors' cases: the edges of each. */
static bool tz_ok(const char *s)
{
    return devui_posix_tz_ok((const uint8_t *)s, strlen(s));
}

static bool zone_ok(const char *s)
{
    return devui_time_zone_ok((const uint8_t *)s, strlen(s));
}

static bool loc_ok(const char *s)
{
    return devui_locale_ok((const uint8_t *)s, strlen(s));
}

/* The limbo (decision of 10/11): with the OWNER_GEN, the old owner's preferences go, from the RAM and the storage, and
 * the app is told (NULL); a boot then has none; the next owner's PREFS is kept again. By a HELLO_ACK with OWNED = 0 and
 * by the 4410 of the unlink. Without preferences, the limbo tells nothing. */
static void test_prefs_limbo(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_prefs_frame_t p;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    feed_prefs(c, 0, 5, "America/Sao_Paulo", "<-03>3", "pt-BR");
    CHECK(f.prefs_events == 1 && f.prefs_len > 1u);
    devui_conn_on_closed(c, 0);
    connect_gen(c, false, 0u); /* unlinked while off: the HELLO_ACK says the limbo */
    CHECK(!devui_conn_get_prefs(c, &p) && f.prefs_drops == 1 && f.prefs_len == 1u && f.store_prefs[0] == 0u);
    reboot(c);
    CHECK(!devui_conn_get_prefs(c, &p) && strstr(f.log, "do not read back") == NULL);
    connect_gen(c, false, 0u); /* in the limbo again, with none: nothing told */
    CHECK(f.prefs_drops == 1);
    devui_conn_on_closed(c, 0);
    connect_gen(c, true, 200u); /* the next owner */
    feed_prefs(c, 0, 5, "Europe/Lisbon", "WET0WEST,M3.5.0/1,M10.5.0", "pt-BR");
    CHECK(kept_are(c, "Europe/Lisbon", "WET0WEST,M3.5.0/1,M10.5.0", "pt-BR") && f.prefs_events == 2);
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED); /* the unlink while connected: the 4410 */
    CHECK(!devui_conn_get_prefs(c, &p) && f.prefs_drops == 2 && f.prefs_len == 1u);
    devui_conn_deinit(c);
    free(c);
}

/* A boot whose storage has the limbo and still the preferences (the 4410 stores the limbo before it erases them, and a
 * power cut in between, or an erase the storage refused, leaves both): none in the RAM, and the storage erased, so the
 * old owner's zone and language never reach the local mode nor a later owner's boot. With an owner stored, they read
 * back (the control). */
static void test_prefs_limbo_at_boot(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    devui_prefs_frame_t p;
    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_gen(c, true, 100u);
    feed_prefs(c, 0, 5, "America/Sao_Paulo", "<-03>3", "pt-BR");
    CHECK(f.prefs_events == 1 && f.prefs_len > 1u);
    devui_conn_on_closed(c, 0);
    reboot(c); /* the control: with an owner stored, they read back */
    CHECK(kept_are(c, "America/Sao_Paulo", "<-03>3", "pt-BR"));
    f.prefs_store_fail = 1; /* the erase of the limbo does not reach the storage */
    connect_gen(c, false, 0u);
    CHECK(!devui_conn_get_prefs(c, &p) && f.store_owner == 1 && f.prefs_len > 1u);
    f.prefs_store_fail = 0;
    devui_conn_on_closed(c, 0);
    reboot(c);
    CHECK(!devui_conn_get_prefs(c, &p) && f.prefs_len == 1u && f.store_prefs[0] == 0u);
    f.prefs_stores = 0;
    reboot(c); /* erased already: no write again at each boot */
    CHECK(!devui_conn_get_prefs(c, &p) && f.prefs_stores == 0);
    devui_conn_deinit(c);
    free(c);
}

/* With the build's owner keys (§13c.8): the 4410 is only a notice and an unsigned unown keeps the owner, so the
 * preferences stay too; the unown that verifies is the limbo, and they go. */
static void test_prefs_limbo_owner_keys(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    uint8_t sig[76];
    devui_prefs_frame_t p;
    setup();
    hal.crypto.verify = c_verify_fake;
    cfg.owner_keys = owner_keys_t;
    cfg.n_owner_keys = 2;
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    connect_to_ack(c);
    owner_sig_of(c, owner_keys_t[0], 100u, sig);
    feed_hello_ack_sig(c, 100u, sig);
    feed_prefs(c, 0, 5, "America/Sao_Paulo", "<-03>3", "pt-BR");
    CHECK(f.prefs_events == 1 && kept_are(c, "America/Sao_Paulo", "<-03>3", "pt-BR"));
    devui_conn_on_closed(c, DEVUI_CODE_UNLINKED); /* a notice */
    CHECK(f.prefs_drops == 0 && kept_are(c, "America/Sao_Paulo", "<-03>3", "pt-BR"));
    connect_to_ack(c);
    feed_hello_ack_unown(c, NULL); /* unsigned: the owner stays */
    CHECK(c->unown_kept && f.prefs_drops == 0 && kept_are(c, "America/Sao_Paulo", "<-03>3", "pt-BR"));
    devui_conn_on_closed(c, 0);
    reboot(c);
    CHECK(kept_are(c, "America/Sao_Paulo", "<-03>3", "pt-BR"));
    connect_to_ack(c);
    unown_sig_of(c, owner_keys_t[1], 100u, sig);
    feed_hello_ack_unown(c, sig); /* the limbo */
    CHECK(!c->unown_kept && f.prefs_drops == 1 && !devui_conn_get_prefs(c, &p) && f.prefs_len == 1u);
    devui_conn_deinit(c);
    free(c);
}

/* devui_prefs_parse alone (the test hook's path, with no receiver before it): the sizes at and past each ceiling, an
 * empty TLV, a repeated one, a truncated one; a refused payload leaves out untouched. */
static void test_prefs_parse_edges(void)
{
    uint8_t b[300];
    char long_tz[66];
    size_t u;
    devui_prefs_frame_t out;
    memset(long_tz, 'A', sizeof long_tz);
    long_tz[65] = '\0';
#define PUT(t, s) (void)devui_tlv_put(b, sizeof b, &u, (t), (s), (uint16_t)strlen(s))
    u = 0; /* TIME_ZONE of 64: taken, NUL-terminated */
    long_tz[64] = '\0';
    PUT(DEVUI_TLV_TIME_ZONE, long_tz);
    PUT(DEVUI_TLV_POSIX_TZ, "UTC0");
    PUT(DEVUI_TLV_LOCALE, "en");
    memset(&out, 0x55, sizeof out);
    CHECK(devui_prefs_parse(b, u, &out) && strlen(out.time_zone) == 64u && strcmp(out.locale, "en") == 0);
    u = 0; /* of 65: refused, out untouched */
    long_tz[64] = 'A';
    PUT(DEVUI_TLV_TIME_ZONE, long_tz);
    PUT(DEVUI_TLV_POSIX_TZ, "UTC0");
    PUT(DEVUI_TLV_LOCALE, "en");
    memset(&out, 0x55, sizeof out);
    CHECK(!devui_prefs_parse(b, u, &out) && out.time_zone[0] == 0x55 && out.locale[35] == 0x55);
    u = 0; /* an empty LOCALE */
    PUT(DEVUI_TLV_TIME_ZONE, "UTC");
    PUT(DEVUI_TLV_POSIX_TZ, "UTC0");
    (void)devui_tlv_put(b, sizeof b, &u, DEVUI_TLV_LOCALE, "", 0);
    CHECK(!devui_prefs_parse(b, u, NULL));
    u = 0; /* a LOCALE of 36 */
    PUT(DEVUI_TLV_TIME_ZONE, "UTC");
    PUT(DEVUI_TLV_POSIX_TZ, "UTC0");
    PUT(DEVUI_TLV_LOCALE, "en-AAAAAAAA-BBBBBBBB-CCCCCCCC-DDDDDD");
    CHECK(strlen("en-AAAAAAAA-BBBBBBBB-CCCCCCCC-DDDDDD") == 36u && !devui_prefs_parse(b, u, NULL));
    u = 0; /* repeated, with the same value */
    PUT(DEVUI_TLV_TIME_ZONE, "UTC");
    PUT(DEVUI_TLV_POSIX_TZ, "UTC0");
    PUT(DEVUI_TLV_LOCALE, "en");
    PUT(DEVUI_TLV_LOCALE, "en");
    CHECK(!devui_prefs_parse(b, u, NULL));
    CHECK(devui_prefs_parse(b, u - 5u, NULL)); /* the control: without the repeat */
    CHECK(!devui_prefs_parse(b, u - 6u, NULL)); /* truncated: a TLV whose value runs past the end */
    CHECK(!devui_prefs_parse(b, u - 5u - 4u, NULL)); /* a TLV cut in its header */
#undef PUT
}

static void test_prefs_rules(void)
{
    static const uint8_t non_ascii[] = {'E', 'S', 'T', '5', 0xC3, 0xA9};
    CHECK(tz_ok("<-03>3") && tz_ok("EST5EDT,M3.2.0,M11.1.0") && tz_ok("WET0WEST,M3.5.0/1,M10.5.0"));
    CHECK(tz_ok("IST-1GMT0,M10.5.0,M3.5.0/1") && tz_ok("IST-5:30") && tz_ok("UTC0"));
    CHECK(tz_ok("<+1030>-10:30<+11>-11,M10.1.0,M4.1.0") && tz_ok("<-02>2<-01>,M3.5.0/-1,M10.5.0/0"));
    CHECK(tz_ok("EST5EDT4,J60/2,300/3") && tz_ok("AAA+24:59:59") && tz_ok("AAA0BBB,0/167:59:59,365/-167"));
    CHECK(!tz_ok("EST5EDT") && !tz_ok("<-03>") && !tz_ok("BR3") && !tz_ok("EST25") && !tz_ok("EST5:60"));
    CHECK(!tz_ok("EST5:3") && !tz_ok("EST005") && !tz_ok("EST5EDT,M13.2.0,M11.1.0"));
    CHECK(!tz_ok("EST5EDT,M3.6.0,M11.1.0") && !tz_ok("EST5EDT,M3.2.7,M11.1.0") && !tz_ok("EST5EDT,J0,M11.1.0"));
    CHECK(!tz_ok("EST5EDT,366,M11.1.0") && !tz_ok("EST5EDT,M3.2.0/168,M11.1.0") && !tz_ok(":America/Sao_Paulo"));
    CHECK(!tz_ok("America/Sao_Paulo") && !tz_ok("EST5EDT,M3.2.0") && !tz_ok("EST 5") && !tz_ok("<-0_3>3"));
    CHECK(!tz_ok("<-033") && !tz_ok("") && !tz_ok("EST5EDT,M3.2.0,M11.1.0x") && !devui_posix_tz_ok(NULL, 0));
    CHECK(!devui_posix_tz_ok(non_ascii, sizeof non_ascii));
    /* 64 B: the ceiling; the same rule with one more digit, 65 B */
    CHECK(tz_ok("<+0630>-6:30:00<+0730>-7:30:00,M10.5.0/167:59:59,J060/-167:59:59"));
    CHECK(!tz_ok("<+0630>-06:30:00<+0730>-7:30:00,M10.5.0/167:59:59,J060/-167:59:59"));
    /* the names: 3 to 6 characters, quoted or not ({_POSIX_TZNAME_MAX}) */
    CHECK(tz_ok("ABCDEF3") && tz_ok("<+12345>-12") && tz_ok("AAA3BBBBBB,M3.2.0,M11.1.0"));
    CHECK(!tz_ok("ABCDEFG3") && !tz_ok("<+123456>-12") && !tz_ok("AAA3BBBBBBB,M3.2.0,M11.1.0"));
    CHECK(zone_ok("America/Sao_Paulo") && zone_ok("Etc/GMT+5") && zone_ok("UTC") && zone_ok("America/Argentina/Salta"));
    CHECK(!zone_ok("") && !zone_ok("/UTC") && !zone_ok("UTC/") && !zone_ok("A//B") && !zone_ok("A/../B"));
    CHECK(!zone_ok("1UTC") && !zone_ok("A/1B") && !zone_ok("Sao Paulo") && !zone_ok("A.B"));
    CHECK(loc_ok("pt-BR") && loc_ok("en") && loc_ok("ast") && loc_ok("zh-Hant-TW") && loc_ok("de-1901"));
    CHECK(!loc_ok("p") && !loc_ok("PT-BR") && !loc_ok("pt_BR") && !loc_ok("pt-") && !loc_ok("pt-B") &&
          !loc_ok("abcd") && !loc_ok("pt-ABCDEFGHI"));
}

/* The network comes after attempts that failed without it (a board set up from a phone: minutes with no network): the
 * count of failures goes back to what it was, so the first failure on the new network waits 2 to 4 s, not up to a
 * backoff grown by the attempts with no network (tools/placa-com-tela, 18/12/2026). */
static void test_network_back(void)
{
    devui_conn_t *c = (devui_conn_t *)malloc(sizeof *c);
    int i;

    setup();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_start(c, DEVUI_START_DELIBERATE);
    for (i = 0; i < 6; i++) { /* six attempts with no network: DNS fails, never reaching the server */
        f.now = c->deadline + 1;
        devui_conn_tick(c);
        CHECK(c->state == DEVUI_CONN_CONNECTING);
        devui_conn_on_closed(c, 0);
        CHECK(c->state == DEVUI_CONN_WAIT_RETRY);
    }
    CHECK(devui_conn_failures(c) == 6);
    /* the IP: the count goes back to 0 (noted by the port when the network went), the wait to U[0, 2 s] */
    devui_conn_network_back(c, DEVUI_START_WIFI_BACK, 0);
    CHECK(devui_conn_failures(c) == 0);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY && c->deadline <= f.now + DEVUI_BACKOFF_QUICK_MS);
    /* the first attempt on the new network fails (a handshake timeout): 2 s + U[0, 2 s], not up to 2 + 64 s */
    f.now = c->deadline + 1;
    devui_conn_tick(c);
    CHECK(c->state == DEVUI_CONN_CONNECTING);
    devui_conn_on_closed(c, 0);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY && c->deadline <= f.now + 2 * DEVUI_BACKOFF_FLOOR_MS);
    CHECK(devui_conn_failures(c) == 1);
    /* a count noted higher than now never raises it */
    devui_conn_network_back(c, DEVUI_START_WIFI_BACK, 5);
    CHECK(devui_conn_failures(c) == 1);
    /* an attempt in flight is not cut: only its count goes back */
    f.now = c->deadline + 1;
    devui_conn_tick(c);
    CHECK(c->state == DEVUI_CONN_CONNECTING);
    devui_conn_network_back(c, DEVUI_START_WIFI_BACK, 0);
    CHECK(c->state == DEVUI_CONN_CONNECTING && devui_conn_failures(c) == 0);
    /* postponed (devui_wifi's hold): only a wait moves, and only later */
    devui_conn_postpone(c, f.now + 60000);
    CHECK(c->state == DEVUI_CONN_CONNECTING); /* an attempt running goes on */
    devui_conn_on_closed(c, 0);
    CHECK(c->state == DEVUI_CONN_WAIT_RETRY);
    {
        uint64_t was = c->deadline;
        devui_conn_postpone(c, was - 1); /* never earlier */
        CHECK(c->deadline == was);
        devui_conn_postpone(c, was + 5000);
        CHECK(c->deadline == was + 5000);
        f.now = was + 1;
        devui_conn_tick(c);
        CHECK(c->state == DEVUI_CONN_WAIT_RETRY); /* held */
        f.now = was + 5001;
        devui_conn_tick(c);
        CHECK(c->state == DEVUI_CONN_CONNECTING);
    }
    devui_conn_deinit(c);
    free(c);
}

int main(void)
{
    test_sha256_known();
    test_b32();
    test_handshake();
    test_network_back();
    test_hello_health();
    test_hello_diagnosis();
    test_session_open_user();
    test_invalid_frame_gets_error();
    test_data_ack_and_credit();
    test_send_pieces_and_uplink_credit();
    test_reply_read_only();
    test_reply_only_on_its_connection();
    test_goaway_and_timeout();
    test_limbo();
    test_regression_params_foreign_tlv();
    test_bundle_upload();
    test_bundle_refused_logged();
    test_bundle_retry_later();
    test_bundle_sig_in_hello();
    test_hello_without_bundle();
    test_key_store_and_result_4();
    test_provision_token_in_hello();
    test_manifest_names_the_container();
    test_credit_for_every_data_frame();
    test_window_must_fit_a_frame();
    test_largest_message_fits_the_queue();
    test_too_old_dropped_with_4408();
    test_credit_above_in_flight_and_caps();
    test_send_queue_and_quota();
    test_quota_bucket();
    test_reserved_types_ignored();
    test_audit_text_rule();
    test_audit();
    test_pair_code_encoding();
    test_pair_codes_statistics();
    test_pair_code_in_limbo();
    test_pair_offline_owner_and_guard();
    test_pair_renewal_and_reconnection();
    test_pair_begin_on_ready();
    test_pair_code_4429_sent_again();
    test_pair_code_across_reboot();
    test_pair_contract_line();
    test_pair_kept_offline();
    test_pair_code_accepted();
    test_pair_line_ack();
    test_identity_contract_line();
    test_pair_code_off_the_flash();
    test_pair_code_hostile_server_time();
    test_pair_button();
    test_pair_result_paired_unpaired();
    test_unpair();
    test_unpair_after_held();
    test_unpair_with_generation();
    test_unknown_logged_and_1_0_mode();
    test_jitter_without_guard();
    test_reset_keeps_floor();
    test_reset_owed();
    test_reset_owed_other_owner();
    test_reset_owed_signed();
    test_reset_floor();
    test_reset_floor_signed();
    test_reset_floor_ahead_of_the_clock();
    test_reset_unknown_owner();
    test_reset_begin();
    test_reset_asked_in_owner_changed();
    test_reset_owed_online();
    test_floor_next();
    test_leaf_expired();
    test_clock_needs_set();
    test_server_time_at_challenge();
    test_owner_stored_across_boots();
    test_pair_url_with_query();
    test_unlinked_reconnects_to_limbo();
    test_tunnel_session_refused();
    test_api_session_opens();
    test_session_close_by_firmware();
    test_session_close_in_callbacks_and_late_frames();
    test_unknown_pair_op_ignored();
    test_owner_gen_hello_ack();
    test_owner_changed_frame();
    test_prefs_frame();
    test_prefs_limbo();
    test_prefs_limbo_at_boot();
    test_prefs_limbo_owner_keys();
    test_prefs_parse_edges();
    test_prefs_rules();
    test_owner_signed();
    test_owner_signed_limbo();
    test_unown_signed();
    test_unown_wifi();
    test_owner_key_frame();
    test_owner_gen_erased_in_limbo();
    test_owner_event_option_and_1_0();
    test_again_message_in_pieces();
    test_tx_in_place_whole();
    test_tx_in_place_pieces();
    test_tx_in_place_tiny_pieces();
    test_tx_queue_length_while_sending();
    test_bundle_chunk_fits_txbuf();
    test_again_ids_rise();
    test_again_bundle();
    test_again_data_before_bundle();
    test_again_tx_room();
    test_again_credit();
    test_again_backlog_full();
    test_again_hello();
    test_again_dropped_at_close();
    test_err_is_not_again();
    test_again_unpair();
    test_again_session_closed_mid_message();
    test_device_session_opens();
    test_call_basic();
    test_call_refused();
    test_call_timeout_and_close();
    test_call_close_sent();
    test_call_pieces_and_order();
    test_call_again_in_a_row();
    test_call_reply_in_pieces();
    test_call_again_at_close();
    test_call_stop_in_timeout();
    return TEST_RESULT();
}

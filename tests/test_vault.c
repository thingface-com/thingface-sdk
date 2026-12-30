/* The vault mode through the whole connection (F3 T8.2, P79, spec §13i): devui_conn against a fake HAL whose keys are
 * the vectors' (vault-1.vec, handshake/...: the PSK and the static key in the storage, the ephemeral keys from the RNG,
 * the P-256 identity key of gen_vault.py with the deterministic ECDSA of RFC 6979), x25519 and aead by the POSIX port
 * (OpenSSL 3). HS1 -> HS2 equal to the vector byte for byte (the attestation included), HS3 -> READY and the session
 * event with the effective role, MSG both ways with k_i2r and k_r2i, the reply; and the refusals: the wrong PSK and the
 * PSK of the pairing code (ALERT 1, nothing told), DATA without E2E dropped, a replay and a forged AD dropped, MSG out of
 * READY (ALERT 3), the access list (owner only the first, the effective role, the reader without READER_DATA, the closed
 * enrolment: ALERT 2), the HELLO's bits, the API session refused, the init without x25519; and from the review of 31/10:
 * a point of small order with an X25519 that does not refuse it, a storage that fails to read the PSK, a new PSK
 * with half the entropy or half the stores, the keys wiped. And a schema of format 2 in that mode (contrato-2.md).
 * Usage: test_vault <path to vault-1.vec> */

#include "casa_thing.h" /* devui schema gen, of casa_thing.json */
#include "devui/devui_conn.h"
#include "devui/devui_conn_thing.h"
#include "devui/devui_posix_vault.h"
#include "devui_test.h"
#include "p256.h"

#include <stdio.h>
#include <stdlib.h>

/* --- the vectors ------------------------------------------------------------------------------------------------- */

typedef struct {
    uint8_t psk_r[32], resp_static[32], resp_ephemeral[32], init_static_pub[32];
    uint8_t msg1[64], msg2[256], msg3[128], k_i2r[32], k_r2i[32];
    size_t msg1_len, msg2_len, msg3_len;
    int found;
} hs_vec_t;

static hs_vec_t V_OK, V_WRONG, V_CODE, V_SECOND;
static char PSK_TEXT[80]; /* psk/encode's expect: the text of handshake/ok's PSK */

static size_t unhex(const char *s, uint8_t *out, size_t cap)
{
    size_t n = 0;
    unsigned v;
    while (s[0] != '\0' && s[1] != '\0' && n < cap && sscanf(s, "%2x", &v) == 1) {
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static void load_vectors(const char *path)
{
    static char line[32768];
    FILE *fp = fopen(path, "r");
    hs_vec_t *cur = NULL;
    int psk_case = 0;
    if (fp == NULL) {
        perror(path);
        exit(2);
    }
    while (fgets(line, sizeof line, fp) != NULL) {
        char *l = line, *e, *sp;
        while (*l == ' ') {
            l++;
        }
        e = l + strlen(l);
        while (e > l && (e[-1] == '\n' || e[-1] == '\r')) {
            *--e = '\0';
        }
        if (strncmp(l, "case ", 5) == 0) {
            const char *n = l + 5;
            cur = strcmp(n, "handshake/ok") == 0            ? &V_OK
                  : strcmp(n, "handshake/wrong-psk") == 0   ? &V_WRONG
                  : strcmp(n, "handshake/pair-code-psk") == 0 ? &V_CODE
                  : strcmp(n, "handshake/second-user") == 0 ? &V_SECOND
                                                            : NULL;
            psk_case = strcmp(n, "psk/encode") == 0;
            if (cur != NULL) {
                cur->found = 1;
            }
            continue;
        }
        sp = strchr(l, ' ');
        if (sp == NULL) {
            continue;
        }
        *sp++ = '\0';
        if (psk_case && strcmp(l, "expect") == 0) {
            snprintf(PSK_TEXT, sizeof PSK_TEXT, "%s", sp);
        }
        if (cur == NULL) {
            continue;
        }
        if (strcmp(l, "psk_r") == 0) {
            (void)unhex(sp, cur->psk_r, 32);
        } else if (strcmp(l, "resp_static") == 0) {
            (void)unhex(sp, cur->resp_static, 32);
        } else if (strcmp(l, "resp_ephemeral") == 0) {
            (void)unhex(sp, cur->resp_ephemeral, 32);
        } else if (strcmp(l, "init_static_pub") == 0) {
            (void)unhex(sp, cur->init_static_pub, 32);
        } else if (strcmp(l, "msg1") == 0) {
            cur->msg1_len = unhex(sp, cur->msg1, sizeof cur->msg1);
        } else if (strcmp(l, "msg2") == 0) {
            cur->msg2_len = unhex(sp, cur->msg2, sizeof cur->msg2);
        } else if (strcmp(l, "msg3") == 0) {
            cur->msg3_len = unhex(sp, cur->msg3, sizeof cur->msg3);
        } else if (strcmp(l, "k_i2r") == 0) {
            (void)unhex(sp, cur->k_i2r, 32);
        } else if (strcmp(l, "k_r2i") == 0) {
            (void)unhex(sp, cur->k_r2i, 32);
        }
    }
    fclose(fp);
}

/* --- fake HAL ---------------------------------------------------------------------------------------------------- */

#define MAX_SENT 64
#define MAX_KEYS 16

typedef struct {
    uint8_t buf[DEVUI_CONN_TXBUF];
    size_t len;
} sent_t;

static struct {
    uint64_t now;
    sent_t sent[MAX_SENT];
    int n_sent;
    struct {
        char key[32];
        uint8_t val[512];
        size_t len;
    } store[MAX_KEYS];
    int n_store;
    uint8_t rq[2048]; /* what the RNG gives, in order (the ephemeral keys); empty: it fails */
    size_t rq_len, rq_off;
    uint8_t id_d[32], id_pub[65];
    /* events */
    int opens, closes;
    uint16_t open_session;
    uint8_t open_role;
    int n_data;
    uint16_t data_session;
    uint32_t data_id;
    uint8_t data_flags;
    uint8_t data[512];
    size_t data_len;
    uint32_t data_conn;
    char log[8192];
    const char *load_err;  /* a key whose load fails with DEVUI_ERR (a storage that could not read it) */
    const char *store_err; /* a key whose store fails */
} f;

static devui_hal_t hal;
static devui_conn_config_t cfg;
static devui_conn_events_t ev;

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
}

static int s_find(const char *key)
{
    int i;
    for (i = 0; i < f.n_store; i++) {
        if (strcmp(f.store[i].key, key) == 0) {
            return i;
        }
    }
    return -1;
}

static int s_load(void *ctx, const char *key, void *buf, size_t *len)
{
    int i = s_find(key);
    (void)ctx;
    if (f.load_err != NULL && strcmp(key, f.load_err) == 0) {
        return DEVUI_ERR;
    }
    if (i < 0) {
        return DEVUI_ERR_NOT_FOUND;
    }
    if (f.store[i].len > *len) {
        return DEVUI_ERR;
    }
    memcpy(buf, f.store[i].val, f.store[i].len);
    *len = f.store[i].len;
    return DEVUI_OK;
}

static int s_store(void *ctx, const char *key, const void *buf, size_t len)
{
    int i = s_find(key);
    (void)ctx;
    if (f.store_err != NULL && strcmp(key, f.store_err) == 0) {
        return DEVUI_ERR;
    }
    if (i < 0) {
        if (f.n_store >= MAX_KEYS) {
            return DEVUI_ERR;
        }
        i = f.n_store++;
        snprintf(f.store[i].key, sizeof f.store[i].key, "%s", key);
    }
    if (len > sizeof f.store[i].val) {
        return DEVUI_ERR;
    }
    memcpy(f.store[i].val, buf, len);
    f.store[i].len = len;
    return DEVUI_OK;
}

static int c_random(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    if (f.rq_off + n > f.rq_len) {
        return DEVUI_ERR_NO_ENTROPY;
    }
    memcpy(out, f.rq + f.rq_off, n);
    f.rq_off += n;
    return DEVUI_OK;
}

static void rng_give(const uint8_t *b, size_t n)
{
    memcpy(f.rq + f.rq_len, b, n);
    f.rq_len += n;
}

static int c_pubkey(void *ctx, uint8_t out[65])
{
    (void)ctx;
    memcpy(out, f.id_pub, 65);
    return DEVUI_OK;
}

static int c_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    (void)ctx;
    return test_p256_sign_det(f.id_d, hash, sig) == 0 ? DEVUI_OK : DEVUI_ERR; /* RFC 6979, as the ports */
}

static uint64_t k_now(void *ctx)
{
    (void)ctx;
    return f.now;
}

static void l_write(void *ctx, devui_log_level_t level, const char *msg)
{
    size_t n = strlen(f.log);
    (void)ctx;
    (void)level;
    if (n + strlen(msg) + 2 < sizeof f.log) {
        strcat(f.log, msg);
        strcat(f.log, "\n");
    }
}

static void e_session(void *ctx, uint16_t session, bool open, uint8_t role, bool reopened, const uint8_t *user,
                      uint8_t kind)
{
    (void)ctx;
    (void)reopened;
    (void)user;
    (void)kind;
    if (open) {
        f.opens++;
        f.open_session = session;
        f.open_role = role;
    } else {
        f.closes++;
    }
}

static devui_conn_t C;

static void e_data(void *ctx, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    (void)ctx;
    f.n_data++;
    f.data_session = session;
    f.data_id = id;
    f.data_flags = flags;
    f.data_len = len < sizeof f.data ? len : sizeof f.data;
    memcpy(f.data, data, f.data_len);
    f.data_conn = C.conn_seq;
}

static void setup(void)
{
    uint8_t h[32];
    static const char label[] = "devui.1/vault vetor: identidade P-256";
    memset(&f, 0, sizeof f);
    f.now = 1000;
    /* the identity key of gen_vault.py: SHA-256 of its label, mod 2^255 */
    (void)test_p256_sha256(NULL, (const uint8_t *)label, sizeof label - 1, h);
    h[0] &= 0x7Fu;
    memcpy(f.id_d, h, 32);
    (void)test_p256_pub(f.id_d, f.id_pub);
    /* the device's vault keys: handshake/ok's PSK and static key */
    (void)s_store(NULL, DEVUI_STORE_VAULT_PSK_KEY, V_OK.psk_r, 32);
    (void)s_store(NULL, DEVUI_STORE_VAULT_KEY_KEY, V_OK.resp_static, 32);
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
    hal.crypto.x25519 = devui_posix_x25519;
    hal.crypto.aead = devui_posix_aead;
    hal.clock.now_ms = k_now;
    hal.log.write = l_write;
    memset(&cfg, 0, sizeof cfg);
    cfg.host = "gw.thingface.com";
    cfg.sdk_version = "0.0.0";
    cfg.chip = "esp32s3";
    cfg.max_rx_frame = 1024;
    cfg.max_rx_msg = 4096;
    cfg.session_window = 4096;
    cfg.max_tx_msg = 4096;
    cfg.max_sessions = 4;
    cfg.vault = true;
    memset(&ev, 0, sizeof ev);
    ev.session = e_session;
    ev.data = e_data;
}

/* --- frames ------------------------------------------------------------------------------------------------------ */

static uint32_t next_id = 10;

static void feed(uint8_t type, uint8_t flags, uint16_t session, uint32_t id, const uint8_t *p, size_t n)
{
    uint8_t b[2048];
    devui_hdr_t h;
    uint8_t *x;
    h.type = type;
    h.flags = flags;
    h.session = session;
    h.id = id;
    devui_hdr_encode(&h, b);
    if (n > 0) {
        memcpy(b + DEVUI_HDR_SIZE, p, n);
    }
    x = (uint8_t *)malloc(DEVUI_HDR_SIZE + n); /* exact size: AddressSanitizer sees a read past the end */
    memcpy(x, b, DEVUI_HDR_SIZE + n);
    devui_conn_on_message(&C, x, DEVUI_HDR_SIZE + n);
    free(x);
}

static void feed_data(uint8_t flags, uint16_t session, const uint8_t *p, size_t n)
{
    feed(DEVUI_T_DATA, flags, session, ++next_id, p, n);
}

/* an envelope: kind || body */
static void feed_env(uint16_t session, uint8_t kind, const uint8_t *body, size_t n)
{
    uint8_t b[512];
    b[0] = kind;
    memcpy(b + 1, body, n);
    feed_data(DEVUI_F_E2E, session, b, n + 1);
}

static void to_ready(void)
{
    uint8_t p[96], t[8], one = 1, b2[2], b4[4];
    size_t u = 0;
    static const uint8_t nonce[32] = {1};
    static const uint8_t conn[8] = {2};
    devui_conn_start(&C, DEVUI_START_DELIBERATE);
    f.now += 3000;
    devui_conn_tick(&C);
    devui_conn_on_open(&C);
    devui_put_u64(t, 1791900000000ull);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_NONCE, nonce, 32);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CONN_ID, conn, 8);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_SERVER_TIME_MS, t, 8);
    feed(DEVUI_T_CHALLENGE, 0, 0, 1, p, u);
    u = 0;
    devui_put_u16(b2, 4096);
    devui_put_u32(b4, 65536);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_MAX_TX_FRAME, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_UPLINK_WINDOW, b4, 4);
    feed(DEVUI_T_HELLO_ACK, 0, 0, 2, p, u);
    next_id = 10;
}

static void open_session(uint16_t s, uint8_t role, int kind)
{
    uint8_t p[16], k;
    size_t u = 0;
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_ROLE, &role, 1);
    if (kind >= 0) {
        k = (uint8_t)kind;
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_SESSION_KIND, &k, 1);
    }
    feed(DEVUI_T_SESSION_OPEN, 0, s, ++next_id, p, u);
}

static void close_session(uint16_t s)
{
    feed(DEVUI_T_SESSION_CLOSE, 0, s, ++next_id, NULL, 0);
}

/* The last DATA the device sent on session (from index from on): its payload and flags; 0 when none. */
static size_t last_data(int from, uint16_t session, uint8_t *flags, const uint8_t **payload)
{
    int i;
    for (i = f.n_sent - 1; i >= from; i--) {
        devui_hdr_t h;
        if (devui_hdr_decode(f.sent[i].buf, f.sent[i].len, &h) && h.type == DEVUI_T_DATA && h.session == session) {
            *flags = h.flags;
            *payload = f.sent[i].buf + DEVUI_HDR_SIZE;
            return f.sent[i].len - DEVUI_HDR_SIZE;
        }
    }
    return 0;
}

static int count_type(int from, uint8_t type, uint16_t session)
{
    int i, n = 0;
    for (i = from; i < f.n_sent; i++) {
        devui_hdr_t h;
        if (devui_hdr_decode(f.sent[i].buf, f.sent[i].len, &h) && h.type == type && h.session == session) {
            n++;
        }
    }
    return n;
}

/* The handshake of a vector on a session: HS1, the HS2 the device answers (checked against the vector's msg2), HS3. */
static void handshake(uint16_t s, const hs_vec_t *v, int check_hs2)
{
    int from = f.n_sent;
    uint8_t fl = 0;
    const uint8_t *p = NULL;
    size_t n;
    rng_give(v->resp_ephemeral, 32);
    feed_env(s, DEVUI_VAULT_HS1, v->msg1, v->msg1_len);
    n = last_data(from, s, &fl, &p);
    if (check_hs2) {
        CHECK(n == 1u + v->msg2_len && fl == DEVUI_F_E2E && p[0] == DEVUI_VAULT_HS2 &&
              memcmp(p + 1, v->msg2, v->msg2_len) == 0); /* the vector's msg2, byte for byte: the attestation too */
    }
    feed_env(s, DEVUI_VAULT_HS3, v->msg3, v->msg3_len);
}

static bool last_alert(int from, uint16_t s, uint8_t code)
{
    uint8_t fl = 0;
    const uint8_t *p = NULL;
    size_t n = last_data(from, s, &fl, &p);
    return n == 2 && fl == DEVUI_F_E2E && p[0] == DEVUI_VAULT_ALERT && p[1] == code;
}

/* the tab's MSG to the device: sealed with k_i2r */
static void feed_bytes(uint16_t s, const uint8_t key[32], uint64_t n, uint8_t hflags, uint8_t ad_flags, uint8_t iflags,
                       const uint8_t *b, size_t len)
{
    uint8_t env[512];
    CHECK(devui_vault_seal(&hal.crypto, key, n, ad_flags, iflags, b, len, env) == DEVUI_OK);
    feed_data((uint8_t)(DEVUI_F_E2E | hflags), s, env, len + DEVUI_VAULT_OVERHEAD);
}

static void feed_msg(uint16_t s, const uint8_t key[32], uint64_t n, uint8_t hflags, uint8_t ad_flags, uint8_t iflags,
                     const char *text)
{
    feed_bytes(s, key, n, hflags, ad_flags, iflags, (const uint8_t *)text, strlen(text));
}

/* --- tests ------------------------------------------------------------------------------------------------------- */

static void test_init_refusals(void)
{
    setup();
    hal.crypto.x25519 = NULL;
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_ERR); /* no x25519: no vault */
    CHECK(strstr(f.log, "vault: refused") != NULL);
    devui_conn_deinit(&C);
    /* no keys stored and no entropy: refused, never a weak PSK */
    setup();
    f.n_store = 0;
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_ERR_NO_ENTROPY);
    devui_conn_deinit(&C);
    /* drawn and stored when absent */
    setup();
    f.n_store = 0;
    rng_give(V_OK.psk_r, 32);
    rng_give(V_OK.resp_static, 32);
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(s_find(DEVUI_STORE_VAULT_PSK_KEY) >= 0 && memcmp(f.store[s_find(DEVUI_STORE_VAULT_PSK_KEY)].val, V_OK.psk_r,
                                                            32) == 0);
    CHECK(s_find(DEVUI_STORE_VAULT_KEY_KEY) >= 0);
    devui_conn_deinit(&C);
}

static void test_hello_and_kinds(void)
{
    int i, from;
    setup();
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready();
    for (i = 0; i < f.n_sent; i++) {
        devui_hdr_t h;
        devui_tlv_iter_t it;
        devui_tlv_t t;
        if (!devui_hdr_decode(f.sent[i].buf, f.sent[i].len, &h) || h.type != DEVUI_T_HELLO) {
            continue;
        }
        devui_tlv_iter_init(&it, f.sent[i].buf + DEVUI_HDR_SIZE, f.sent[i].len - DEVUI_HDR_SIZE);
        while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
            if (t.type == DEVUI_TLV_OPTIONS) {
                uint32_t o = devui_get_u32(t.value);
                CHECK((o & DEVUI_OPT_VAULT) != 0);                                         /* bit 6 */
                CHECK((o & (DEVUI_OPT_API_SESSIONS | DEVUI_OPT_DEVICE_SESSIONS)) == 0); /* not 2 and 3 */
                CHECK((o & DEVUI_OPT_UNPAIR_SIGNED) != 0);
            }
        }
    }
    /* an API session (kind 2) is refused: SESSION_CLOSE with 4400 */
    from = f.n_sent;
    open_session(5, 1, DEVUI_SESSION_KIND_API);
    CHECK(count_type(from, DEVUI_T_SESSION_CLOSE, 5) == 1);
    CHECK(f.opens == 0);
    /* the PSK's text: the vector's */
    {
        char t[DEVUI_VAULT_PSK_TEXT];
        CHECK(devui_conn_vault_psk_text(&C, t) == DEVUI_OK);
        CHECK_STREQ(t, PSK_TEXT);
    }
    devui_conn_deinit(&C);
}

static void test_full_path(void)
{
    int from;
    uint8_t fl = 0, iflags = 0;
    const uint8_t *p = NULL;
    uint8_t out[512];
    uint64_t n = 0;
    size_t len;
    setup();
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready();
    open_session(1, DEVUI_ROLE_OWNER, -1);
    CHECK(f.opens == 0);                                     /* not before READY */
    CHECK(devui_conn_send(&C, 1, DEVUI_F_TEXT, (const uint8_t *)"x", 1) == DEVUI_ERR_STATE);
    handshake(1, &V_OK, 1);
    CHECK(f.opens == 1 && f.open_session == 1 && f.open_role == DEVUI_ROLE_OWNER); /* READY, the first key: owner */

    /* tab -> device */
    feed_msg(1, V_OK.k_i2r, 0, 0, 0, DEVUI_F_TEXT, "{\"led\":true}");
    CHECK(f.n_data == 1 && f.data_session == 1 && f.data_flags == DEVUI_F_TEXT && f.data_len == 12 &&
          memcmp(f.data, "{\"led\":true}", 12) == 0);
    /* device -> tab, with k_r2i: n 0, then 1 */
    from = f.n_sent;
    CHECK(devui_conn_send(&C, 1, DEVUI_F_TEXT | DEVUI_F_STATE, (const uint8_t *)"ok", 2) == DEVUI_OK);
    len = last_data(from, 1, &fl, &p);
    CHECK(len == 2 + DEVUI_VAULT_OVERHEAD && fl == DEVUI_F_E2E); /* TEXT and STATE inside, not in the header */
    CHECK(len > 0 && devui_vault_open(&hal.crypto, V_OK.k_r2i, false, 0, p, len, fl, &iflags, out, &n) ==
                         DEVUI_VAULT_OPEN_OK);
    CHECK(n == 0 && iflags == (DEVUI_F_TEXT | DEVUI_F_STATE) && memcmp(out + 1, "ok", 2) == 0);
    from = f.n_sent;
    CHECK(devui_conn_send(&C, 0, 0, (const uint8_t *)"all", 3) == DEVUI_OK); /* broadcast: one MSG per READY */
    len = last_data(from, 1, &fl, &p);
    CHECK(count_type(from, DEVUI_T_DATA, 0) == 0 && count_type(from, DEVUI_T_DATA, 1) == 1);
    CHECK(len > 0 && devui_vault_open(&hal.crypto, V_OK.k_r2i, true, 0, p, len, fl, &iflags, out, &n) ==
                         DEVUI_VAULT_OPEN_OK && n == 1);
    /* the largest message: MAX_TX_MSG less 26 */
    {
        static uint8_t big[4096];
        CHECK(devui_conn_send(&C, 1, 0, big, 4096 - DEVUI_VAULT_OVERHEAD + 1) == DEVUI_ERR_TOO_LARGE);
    }

    /* a request and its reply: REQUEST in the AD */
    feed_msg(1, V_OK.k_i2r, 3, DEVUI_F_REQUEST, DEVUI_F_REQUEST, DEVUI_F_TEXT, "q");
    CHECK(f.n_data == 2 && f.data_flags == (DEVUI_F_REQUEST | DEVUI_F_TEXT));
    from = f.n_sent;
    CHECK(devui_conn_reply(&C, f.data_conn, 1, f.data_id, DEVUI_F_TEXT, (const uint8_t *)"r", 1) == DEVUI_OK);
    len = last_data(from, 1, &fl, &p);
    CHECK(fl == (DEVUI_F_E2E | DEVUI_F_REPLY));
    CHECK(len > 0 && devui_vault_open(&hal.crypto, V_OK.k_r2i, true, 1, p, len, fl, &iflags, out, &n) ==
                         DEVUI_VAULT_OPEN_OK && n == 2 && iflags == DEVUI_F_TEXT);
    /* the answer that only read (P91) goes as any other: READ_ONLY neither in the header nor inside */
    from = f.n_sent;
    CHECK(devui_conn_reply(&C, f.data_conn, 1, f.data_id, DEVUI_F_TEXT | DEVUI_F_READ_ONLY, (const uint8_t *)"s", 1) ==
          DEVUI_OK);
    len = last_data(from, 1, &fl, &p);
    CHECK(fl == (DEVUI_F_E2E | DEVUI_F_REPLY));
    CHECK(len > 0 && devui_vault_open(&hal.crypto, V_OK.k_r2i, true, 2, p, len, fl, &iflags, out, &n) ==
                         DEVUI_VAULT_OPEN_OK && n == 3 && iflags == DEVUI_F_TEXT);

    /* refusals: a replay (n 3 again, and a lower one), a forged AD, DATA without E2E, an unknown kind */
    feed_msg(1, V_OK.k_i2r, 3, DEVUI_F_REQUEST, DEVUI_F_REQUEST, DEVUI_F_TEXT, "q");
    feed_msg(1, V_OK.k_i2r, 1, 0, 0, DEVUI_F_TEXT, "old");
    CHECK(f.n_data == 2);
    feed_msg(1, V_OK.k_i2r, 9, DEVUI_F_REQUEST, 0, DEVUI_F_TEXT, "forged"); /* the cloud turned REQUEST on */
    CHECK(f.n_data == 2);
    feed_data(0, 1, (const uint8_t *)"clear", 5);
    feed_data(DEVUI_F_TEXT, 1, (const uint8_t *)"{}", 2);
    CHECK(f.n_data == 2);
    CHECK(strstr(f.log, "DATA without E2E") != NULL);
    /* and the next good one still passes (gaps are fine) */
    feed_msg(1, V_OK.k_i2r, 10, 0, 0, 0, "next");
    CHECK(f.n_data == 3 && f.data_flags == 0 && f.data_len == 4);

    /* the wrong PSK: ALERT 1, nothing told; MSG then: ALERT 3 */
    open_session(2, DEVUI_ROLE_OWNER, -1);
    from = f.n_sent;
    handshake(2, &V_WRONG, 1);
    CHECK(last_alert(from, 2, DEVUI_VAULT_ALERT_HANDSHAKE));
    CHECK(f.opens == 1);
    from = f.n_sent;
    feed_msg(2, V_WRONG.k_i2r, 0, 0, 0, 0, "x");
    CHECK(last_alert(from, 2, DEVUI_VAULT_ALERT_NO_KEYS) && f.n_data == 3);
    /* the PSK of the pairing code: ALERT 1 */
    from = f.n_sent;
    handshake(2, &V_CODE, 1);
    CHECK(last_alert(from, 2, DEVUI_VAULT_ALERT_HANDSHAKE));
    CHECK(f.opens == 1);
    close_session(2);
    CHECK(f.closes == 0); /* never told open: never told closed */

    /* a second user (another static key, the same PSK): the list has an owner, so operator */
    open_session(3, DEVUI_ROLE_OWNER, -1);
    handshake(3, &V_SECOND, 0);
    CHECK(f.opens == 2 && f.open_session == 3 && f.open_role == DEVUI_ROLE_OPERATOR);
    CHECK(C.vault.n_acl == 2 && s_find(DEVUI_STORE_VAULT_ACL_KEY) >= 0 &&
          f.store[s_find(DEVUI_STORE_VAULT_ACL_KEY)].len == 67);
    /* the effective role is the larger number: the cloud says reader, the list operator -> reader; its MSG is dropped
     * without READER_DATA */
    open_session(4, DEVUI_ROLE_READER, -1);
    handshake(4, &V_SECOND, 0);
    CHECK(f.opens == 3 && f.open_role == DEVUI_ROLE_READER);
    feed_msg(4, V_SECOND.k_i2r, 0, 0, 0, 0, "r");
    CHECK(f.n_data == 3 && strstr(f.log, "reader session without READER_DATA") != NULL);
    /* the cloud cannot promote: the owner's key comes back with the cloud saying operator -> operator */
    close_session(1);
    CHECK(f.closes == 1);
    open_session(1, DEVUI_ROLE_OPERATOR, -1);
    handshake(1, &V_OK, 0);
    CHECK(f.opens == 4 && f.open_role == DEVUI_ROLE_OPERATOR);
    /* a new HS1 on a READY session: told closed, and READY again after its HS3 */
    handshake(1, &V_OK, 0);
    CHECK(f.closes == 2 && f.opens == 5);

    /* the closed enrolment: the list erased, closed, a new key gets ALERT 2 */
    CHECK(devui_conn_vault_reset(&C, false) == DEVUI_OK);
    CHECK(C.vault.n_acl == 0 && f.store[s_find(DEVUI_STORE_VAULT_ACL_KEY)].len == 1);
    CHECK(f.closes == 5); /* sessions 1, 3 and 4 were told open */
    CHECK(devui_conn_vault_enroll(&C, false) == DEVUI_OK);
    from = f.n_sent;
    handshake(1, &V_OK, 0);
    CHECK(last_alert(from, 1, DEVUI_VAULT_ALERT_ACCESS) && f.opens == 5);
    CHECK(devui_conn_vault_enroll(&C, true) == DEVUI_OK);
    handshake(1, &V_OK, 0);
    CHECK(f.opens == 6 && f.open_role == DEVUI_ROLE_OPERATOR); /* the cloud said operator for session 1 */
    devui_conn_deinit(&C);
}

/* The access list in the storage across a reboot, and erased by a change of owner and by the limbo (P79 §4). */
static void test_acl_lifecycle(void)
{
    uint8_t g[4];
    size_t u = 0;
    uint8_t p[16];
    setup();
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready();
    open_session(1, DEVUI_ROLE_OWNER, -1);
    handshake(1, &V_OK, 0);
    CHECK(f.opens == 1 && C.vault.n_acl == 1);
    devui_conn_deinit(&C);
    /* a reboot: the list comes back from the storage, and the owner's key is the owner again */
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(C.vault.n_acl == 1 && C.vault.acl_role[0] == DEVUI_ROLE_OWNER);
    to_ready();
    open_session(1, DEVUI_ROLE_OWNER, -1);
    handshake(1, &V_OK, 0);
    CHECK(f.opens == 2 && f.open_role == DEVUI_ROLE_OWNER);
    /* a new owner (OWNER_CHANGED, the F2's unsigned rule: no owner keys in this build): the list goes */
    devui_put_u32(g, 7);
    (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_GEN, g, 4);
    feed(DEVUI_T_OWNER_CHANGED, 0, 0, ++next_id, p, u);
    CHECK(C.vault.n_acl == 0 && f.store[s_find(DEVUI_STORE_VAULT_ACL_KEY)].len == 1);
    CHECK(strstr(f.log, "access list erased (owner changed)") != NULL);
    /* enrolled again, then the limbo (4410 with no owner keys): the list goes; the PSK and the static key stay */
    open_session(2, DEVUI_ROLE_OWNER, -1);
    handshake(2, &V_OK, 0);
    CHECK(C.vault.n_acl == 1);
    devui_conn_on_closed(&C, DEVUI_CODE_UNLINKED);
    CHECK(C.vault.n_acl == 0 && strstr(f.log, "access list erased (back to the limbo)") != NULL);
    CHECK(s_find(DEVUI_STORE_VAULT_PSK_KEY) >= 0 && s_find(DEVUI_STORE_VAULT_KEY_KEY) >= 0);
    /* and the factory reset keeps the PSK (it may be on a label) and the static key, not the list */
    CHECK(devui_reset_keeps_key(DEVUI_STORE_VAULT_PSK_KEY) && devui_reset_keeps_key(DEVUI_STORE_VAULT_KEY_KEY));
    CHECK(!devui_reset_keeps_key(DEVUI_STORE_VAULT_ACL_KEY));
    devui_conn_deinit(&C);
}

/* devui_conn_vault_reset(true): a new PSK and a new static key, drawn and stored; the old PSK no longer opens. */
static void test_reset_new_psk(void)
{
    uint8_t psk2[32], key2[32];
    int from;
    memset(psk2, 0x5A, sizeof psk2);
    memset(key2, 0xA5, sizeof key2);
    setup();
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready();
    rng_give(psk2, 32);
    rng_give(key2, 32);
    CHECK(devui_conn_vault_reset(&C, true) == DEVUI_OK);
    CHECK(memcmp(f.store[s_find(DEVUI_STORE_VAULT_PSK_KEY)].val, psk2, 32) == 0);
    CHECK(memcmp(f.store[s_find(DEVUI_STORE_VAULT_KEY_KEY)].val, key2, 32) == 0);
    open_session(1, DEVUI_ROLE_OWNER, -1);
    from = f.n_sent;
    handshake(1, &V_OK, 0); /* the vector's PSK is the old one: refused at HS3 */
    CHECK(last_alert(from, 1, DEVUI_VAULT_ALERT_HANDSHAKE) && f.opens == 0);
    /* with no entropy, a new PSK is refused and the keys stay */
    CHECK(devui_conn_vault_reset(&C, true) == DEVUI_ERR_NO_ENTROPY);
    CHECK(memcmp(C.vault.psk, psk2, 32) == 0);
    devui_conn_deinit(&C);
}

/* An X25519 that gives the all-zero result of a point of small order instead of refusing it, as the Everest/HACL* of
 * the ESP-IDF port does: the core refuses it by itself (review of 31/10). */
static int x25519_no_check(void *ctx, const uint8_t scalar[32], const uint8_t *point, uint8_t out[32])
{
    if (devui_posix_x25519(ctx, scalar, point, out) == DEVUI_OK) {
        return DEVUI_OK;
    }
    if (point == NULL) {
        return DEVUI_ERR;
    }
    memset(out, 0, 32); /* OpenSSL refused it: a point of small order, whose product is 0 */
    return DEVUI_OK;
}

/* HS1 with a point of small order as the tab's ephemeral key (u = 0, its tag made as an initiator would, with no
 * secret): ALERT 1 and no HS2, whatever the port's X25519 does with it. */
static void test_small_order_point(void)
{
    uint8_t m1[48], pro[DEVUI_VAULT_PROLOGUE_LEN];
    devui_noise_sym_t s;
    int from;
    uint8_t fl = 0;
    const uint8_t *p = NULL;
    setup();
    hal.crypto.x25519 = x25519_no_check;
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready();
    open_session(1, DEVUI_ROLE_OWNER, -1);
    memcpy(pro, C.vault.prologue, sizeof pro);
    memset(m1, 0, 32);
    CHECK(devui_noise_sym_init(&s, &hal.crypto, pro, sizeof pro) == DEVUI_OK &&
          devui_noise_mix_hash(&s, &hal.crypto, m1, 32) == DEVUI_OK &&
          devui_noise_mix_key(&s, &hal.crypto, m1, 32) == DEVUI_OK &&
          devui_noise_encrypt_and_hash(&s, &hal.crypto, NULL, 0, m1 + 32) == DEVUI_OK);
    rng_give(V_OK.resp_ephemeral, 32);
    from = f.n_sent;
    feed_env(1, DEVUI_VAULT_HS1, m1, sizeof m1);
    CHECK(last_alert(from, 1, DEVUI_VAULT_ALERT_HANDSHAKE));
    CHECK(last_data(from, 1, &fl, &p) == 2u); /* the ALERT only: no HS2 */
    devui_conn_deinit(&C);
}

/* A storage that fails to read the PSK (not "no such key"): the vault is refused, and the PSK stored (maybe on a label)
 * is never replaced by a new one. */
static void test_load_error_keeps_keys(void)
{
    setup();
    f.load_err = DEVUI_STORE_VAULT_PSK_KEY;
    rng_give(V_OK.resp_ephemeral, 32);
    rng_give(V_OK.resp_ephemeral, 32);
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_ERR);
    CHECK(memcmp(f.store[s_find(DEVUI_STORE_VAULT_PSK_KEY)].val, V_OK.psk_r, 32) == 0);
    CHECK(f.rq_off == 0); /* nothing drawn */
    devui_conn_deinit(&C);
    /* a stored value of another size: refused too, not replaced */
    setup();
    (void)s_store(NULL, DEVUI_STORE_VAULT_KEY_KEY, V_OK.resp_static, 31);
    rng_give(V_OK.resp_ephemeral, 32);
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_ERR);
    CHECK(f.store[s_find(DEVUI_STORE_VAULT_KEY_KEY)].len == 31 && f.rq_off == 0);
    devui_conn_deinit(&C);
}

/* devui_conn_vault_reset(true) with entropy for the PSK only: refused, and nothing stored (the storage keeps the old PSK
 * and the old static key, as the RAM does: the next boot shows the same text). */
static void test_reset_partial_entropy(void)
{
    uint8_t psk2[32];
    memset(psk2, 0x5A, sizeof psk2);
    setup();
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_OK);
    rng_give(psk2, 32);
    CHECK(devui_conn_vault_reset(&C, true) == DEVUI_ERR_NO_ENTROPY);
    CHECK(memcmp(f.store[s_find(DEVUI_STORE_VAULT_PSK_KEY)].val, V_OK.psk_r, 32) == 0);
    CHECK(memcmp(f.store[s_find(DEVUI_STORE_VAULT_KEY_KEY)].val, V_OK.resp_static, 32) == 0);
    CHECK(memcmp(C.vault.psk, V_OK.psk_r, 32) == 0);
    /* the new PSK stored, the new static key not: the old PSK is put back in the storage */
    rng_give(psk2, 32);
    rng_give(psk2, 32);
    f.store_err = DEVUI_STORE_VAULT_KEY_KEY;
    CHECK(devui_conn_vault_reset(&C, true) == DEVUI_ERR);
    f.store_err = NULL;
    CHECK(memcmp(f.store[s_find(DEVUI_STORE_VAULT_PSK_KEY)].val, V_OK.psk_r, 32) == 0);
    CHECK(memcmp(C.vault.psk, V_OK.psk_r, 32) == 0);
    devui_conn_deinit(&C);
}

static bool all_zero(const uint8_t *b, size_t n)
{
    uint8_t d = 0;
    while (n-- > 0u) {
        d |= *b++;
    }
    return d == 0;
}

/* The keys leave the RAM: a session's on its close, everything on devui_conn_deinit (the port frees the state). */
static void test_wipe(void)
{
    setup();
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready();
    open_session(1, DEVUI_ROLE_OWNER, -1);
    handshake(1, &V_OK, 0);
    CHECK(f.opens == 1 && !all_zero(C.vault.sess[0].k_i2r, 32));
    open_session(2, DEVUI_ROLE_OWNER, -1);
    rng_give(V_OK.resp_ephemeral, 32);
    feed_env(2, DEVUI_VAULT_HS1, V_OK.msg1, V_OK.msg1_len); /* a handshake left in WAIT_HS3 */
    close_session(1);
    CHECK(all_zero(C.vault.sess[0].k_i2r, 32) && all_zero(C.vault.sess[0].k_r2i, 32));
    devui_conn_deinit(&C);
    CHECK(all_zero(C.vault.psk, 32) && all_zero(C.vault.s, 32));
    CHECK(all_zero((const uint8_t *)C.vault.hs, sizeof C.vault.hs));
    CHECK(all_zero((const uint8_t *)C.vault.sess, sizeof C.vault.sess));
}

enum { CASA_PORTAO_ABRIR = 1 };

/* A schema of format 2 in the vault mode (contrato-2.md): the requests come sealed, and the state, the answers and the
 * actions go sealed, a copy for each session that is ready. Nothing of it in clear, no CONTRACT, no history. */

static devui_thing_t thing;

static int v_reply(void *x, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *d, size_t n)
{
    (void)x;
    return devui_conn_reply(&C, conn, session, id, flags, d, n);
}

static bool v_emit(void *x, bool cloud, const uint8_t *d, size_t n)
{
    (void)x;
    return cloud && devui_conn_send(&C, 0, 0, d, n) == DEVUI_OK;
}

static void v_wake(void *x)
{
    (void)x;
}

uint32_t devui_thing_now_s(void)
{
    return (uint32_t)(f.now / 1000u);
}

static uint16_t v_abrir(const CasaPortaoAbrirParams *a, const devui_thing_who_t *who)
{
    CHECK(a->tempo == 5 && who->from == DEVUI_SCHEMA_PEOPLE && who->role == DEVUI_ROLE_OWNER);
    return 0;
}

static uint16_t v_ler(CasaLerReturns *r, const devui_thing_who_t *who)
{
    CHECK(who->role == DEVUI_ROLE_READER);
    r->nota[0] = 'x';
    return 0;
}

/* What the device sent to a session from index from on: message `nth`, opened. Its length, 0 when there is none. */
static size_t opened(int from, uint16_t s, const uint8_t key[32], int nth, uint8_t *flags, uint8_t out[512])
{
    int i;
    for (i = from; i < f.n_sent; i++) {
        devui_hdr_t h;
        if (devui_hdr_decode(f.sent[i].buf, f.sent[i].len, &h) && h.type == DEVUI_T_DATA && h.session == s && nth-- == 0) {
            const size_t len = f.sent[i].len - DEVUI_HDR_SIZE;
            uint64_t n = 0;
            *flags = h.flags;
            CHECK(devui_vault_open(&hal.crypto, key, false, 0, f.sent[i].buf + DEVUI_HDR_SIZE, len, h.flags, flags + 1, out, &n) ==
                  DEVUI_VAULT_OPEN_OK);
            memmove(out, out + 1, len - DEVUI_VAULT_OVERHEAD);
            return len - DEVUI_VAULT_OVERHEAD;
        }
    }
    return 0;
}

static void test_schema(void)
{
    static const devui_thing_port_t port = {
        {NULL, k_now, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}, v_reply, v_emit, v_wake, v_wake, NULL, NULL};
    uint8_t SET[] = {0xE0, 0, 0, 0, 0, 0x01, 125}, ABRIR[] = {0xE1, 0, 0, 0, 0, 1, 5, 0}, LER[] = {0xE1, 0, 0, 0, 0, 2};
    const CasaPortaoAbrirParams nine = {9};
    uint8_t fl[2] = {0, 0}, out[512];
    int from, i;
    memcpy(SET + 1, casa_contract.contract.hash, 4);
    memcpy(ABRIR + 1, casa_contract.contract.hash, 4);
    memcpy(LER + 1, casa_contract.contract.hash, 4);
    setup();
    f.now = 100000;
    memset(&casa, 0, sizeof casa);
    casa.on.portao_abrir = v_abrir;
    casa.on.ler = v_ler;
    CHECK(devui_conn_init(&C, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_thing_init(&thing, &casa_contract, &port, 9, 100, 0) == DEVUI_OK);
    devui_conn_contract_attach(&C, &thing.k);
    to_ready();
    (void)devui_conn_thing_loop(&thing);
    CHECK(!devui_conn_thing_emit(&thing, CASA_PORTAO_ABRIR, &nine));
    from = f.n_sent;
    open_session(1, DEVUI_ROLE_OWNER, -1);
    handshake(1, &V_OK, 1);
    f.now += 400;
    devui_conn_tick(&C);
    CHECK(opened(from + 1, 1, V_OK.k_r2i, 0, fl, out) == 15 + 2 + 1 + 1 + 2 + 4 + 1 && out[0] == 0xD5); /* + 1: after the HS2 */
    CHECK(devui_get_u32(out + 9) == 9 && fl[0] == DEVUI_F_E2E && fl[1] == DEVUI_F_STATE);

    f.now += 400;
    from = f.n_sent;
    feed_bytes(1, V_OK.k_i2r, 0, DEVUI_F_REQUEST, DEVUI_F_REQUEST, 0, SET, sizeof SET);
    feed_bytes(1, V_OK.k_i2r, 1, DEVUI_F_REQUEST, DEVUI_F_REQUEST, 0, ABRIR, sizeof ABRIR);
    CHECK(count_type(from, DEVUI_T_DATA, 1) == 0 && f.n_data == 0 && thing.used > 28);
    (void)devui_conn_thing_loop(&thing);
    devui_conn_tick(&C);
    CHECK(casa.state.lampada.intensidade == 125);
    CHECK(opened(from, 1, V_OK.k_r2i, 0, fl, out) == 7 && out[0] == 0xD1 && out[6] == 125 && fl[0] == DEVUI_F_E2E); /* the state first */
    CHECK(opened(from, 1, V_OK.k_r2i, 1, fl, out) == 2 && out[0] == 0xE2 && out[1] == 0 && fl[0] == (DEVUI_F_E2E | DEVUI_F_REPLY));
    CHECK(opened(from, 1, V_OK.k_r2i, 2, fl, out) == 2 && out[1] == 0);

    /* a reader, whom only the schema lets send; two sessions, a copy of the action for each */
    open_session(4, DEVUI_ROLE_READER, -1);
    handshake(4, &V_SECOND, 0);
    f.now += 400;
    devui_conn_tick(&C);
    from = f.n_sent;
    feed_bytes(4, V_SECOND.k_i2r, 0, DEVUI_F_REQUEST, DEVUI_F_REQUEST, 0, LER, sizeof LER);
    (void)devui_conn_thing_loop(&thing);
    devui_conn_tick(&C);
    CHECK(opened(from, 4, V_SECOND.k_r2i, 0, fl, out) == 5 && out[4] == 'x' && fl[0] == (DEVUI_F_E2E | DEVUI_F_REPLY));
    feed_bytes(4, V_SECOND.k_i2r, 1, DEVUI_F_REQUEST, DEVUI_F_REQUEST, 0, SET, sizeof SET);
    CHECK(count_type(from, DEVUI_T_ERROR, 4) == 1 && thing.used == 0);
    from = f.n_sent;
    CHECK(devui_conn_thing_emit(&thing, CASA_PORTAO_ABRIR, &nine));
    CHECK(opened(from, 1, V_OK.k_r2i, 0, fl, out) == 8 && out[0] == 0xE3 && out[6] == 9);
    CHECK(opened(from, 4, V_SECOND.k_r2i, 0, fl, out) == 8 && out[0] == 0xE3);
    CHECK(count_type(0, DEVUI_T_CONTRACT, 0) == 0 && count_type(0, DEVUI_T_PUBLISH, 0) == 0 && count_type(0, DEVUI_T_DATA, 0) == 0);

    /* a new handshake, or the reset of the vault, ends the session: what waited of it is not done */
    feed_bytes(1, V_OK.k_i2r, 2, DEVUI_F_REQUEST, DEVUI_F_REQUEST, 0, ABRIR, sizeof ABRIR);
    CHECK(thing.used == 28);
    handshake(1, &V_OK, 0);
    CHECK(thing.used == 0);
    feed_bytes(1, V_OK.k_i2r, 0, DEVUI_F_REQUEST, DEVUI_F_REQUEST, 0, ABRIR, sizeof ABRIR);
    CHECK(thing.used == 28 && devui_conn_vault_reset(&C, false) == DEVUI_OK && thing.used == 0);
    for (i = 0; i < 5; i++) {
        f.now += 400;
        (void)devui_conn_thing_loop(&thing);
        devui_conn_tick(&C);
    }
    devui_conn_deinit(&C);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "uso: test_vault <vault-1.vec>\n");
        return 2;
    }
    load_vectors(argv[1]);
    if (!V_OK.found || !V_WRONG.found || !V_CODE.found || !V_SECOND.found || PSK_TEXT[0] == '\0') {
        fprintf(stderr, "vault-1.vec sem os casos handshake/ok, wrong-psk, pair-code-psk, second-user, psk/encode\n");
        return 2;
    }
    test_init_refusals();
    test_hello_and_kinds();
    test_full_path();
    test_acl_lifecycle();
    test_reset_new_psk();
    test_small_order_point();
    test_load_error_keeps_keys();
    test_reset_partial_entropy();
    test_wipe();
    test_schema();
    return TEST_RESULT();
}

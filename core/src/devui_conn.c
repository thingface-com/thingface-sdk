#include "devui/devui_conn.h"
#include "devui/devui_conn_contract.h"
#include "devui/devui_local.h" /* DEVUI_LOCAL_ROLE */
#include "devui/devui_owner.h"

#include <stdlib.h>
#include <string.h>

/* The vault's buffer of one opened MSG (devui_vault_rx): the port's allocator when the core is built with
 * DEVUI_PORT_ALLOC (devui_rx.h), the C library's otherwise. */
#ifdef DEVUI_PORT_ALLOC
#define CONN_ALLOC(n) devui_port_realloc(NULL, (n))
#define CONN_FREE(p) devui_port_free(p)
#else
#define CONN_ALLOC(n) malloc(n)
#define CONN_FREE(p) free(p)
#endif

#if DEVUI_VAULT
/* Zeros through a volatile pointer, which the compiler cannot drop as a dead store: the vault's keys leave the RAM. */
static void wipe_bytes(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n-- > 0u) {
        *v++ = 0;
    }
}
#endif

/* What the last HELLO_ACK said (devui_conn_t.owner), as stored under DEVUI_STORE_OWNER_KEY. */
#define OWNER_NONE 0u
#define OWNER_LIMBO 1u
#define OWNER_OWNED 2u

/* --- helpers ------------------------------------------------------------------------------------------------------ */

/* Owned for what the device does now (no code, no BUTTON, pairing refused): the owner stored, or a pairing the cloud
 * said whose generation was not signed (owner_take, F3 T4.6), which tells the app nothing but is no limbo either. */
static bool owned_now(const devui_conn_t *c)
{
    return c->owner == OWNER_OWNED || c->owner_unsigned || c->unown_kept;
}

/* FORGET_WIFI announced (P88, §13c.8, B2): never in the 1.0 mode, which sends only the app's bits of before. */
static bool forget_wifi_on(const devui_conn_t *c)
{
    return (c->cfg.options & DEVUI_OPT_FORGET_WIFI) != 0u && !c->cfg.proto_1_0;
}

/* The build's owner keys, in a mode that reads them (F3 T4.6): the signed ownership, and with it the P72 (§13c.8). */
static bool owner_keys_on(const devui_conn_t *c)
{
    return c->cfg.n_owner_keys > 0u && c->cfg.owner_keys != NULL && !c->cfg.proto_1_0;
}

/* The owner keys checked now (P72 A1): the ones an OWNER_KEY brought, once one was accepted; else the build's. */
static const uint8_t (*owner_keys(const devui_conn_t *c, size_t *n))[65]
{
    if (c->okey_seq > 0u && c->n_okeys > 0u) {
        *n = c->n_okeys;
        return (const uint8_t(*)[65])c->okeys;
    }
    *n = c->cfg.owner_keys != NULL ? c->cfg.n_owner_keys : 0u;
    return c->cfg.owner_keys;
}

static uint64_t now_ms(const devui_conn_t *c)
{
    return c->hal.clock.now_ms(c->hal.clock.ctx);
}

/* The jitter's draw: the common RNG, never under the entropy guard, which is only for the key and the code (decision
 * of 14/10). */
static uint32_t rnd32(devui_conn_t *c)
{
    uint8_t b[4];
    int (*draw)(void *, uint8_t *, size_t) =
        c->hal.crypto.random_common != NULL ? c->hal.crypto.random_common : c->hal.crypto.random;
    if (draw(c->hal.crypto.ctx, b, sizeof b) != DEVUI_OK) {
        return 0x80000000u; /* the middle of the range: no jitter is better than no retry */
    }
    return devui_get_u32(b);
}

static void log_msg(const devui_conn_t *c, devui_log_level_t level, const char *msg)
{
    if (c->hal.log.write != NULL) {
        c->hal.log.write(c->hal.log.ctx, level, msg);
    }
}

/* before + "0xNN" + after: the core has no printf. before and after are DEVUI_STR texts (in the flash with DEVUI_PGM,
 * devui_config.h); the line built here is in the RAM. */
static void log_hex(const devui_conn_t *c, devui_log_level_t level, const char *before, uint8_t v, const char *after)
{
    static const char hex[] = "0123456789abcdef";
    char m[96];
    size_t nb = DEVUI_STR_LEN(before), na = DEVUI_STR_LEN(after);
    if (nb + 4 + na >= sizeof m) {
        return;
    }
    DEVUI_STR_COPY(m, before, nb);
    m[nb] = '0';
    m[nb + 1] = 'x';
    m[nb + 2] = hex[v >> 4];
    m[nb + 3] = hex[v & 15u];
    DEVUI_STR_COPY(m + nb + 4, after, na + 1);
    log_msg(c, level, m);
}

static void set_state(devui_conn_t *c, devui_conn_state_t st)
{
    c->state = st;
    if (c->ev.state != NULL) {
        c->ev.state(c->ev.ctx, st);
    }
}

void devui_b32_device_id(const uint8_t id[16], char out[27])
{
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz234567";
    uint32_t acc = 0;
    unsigned bits = 0;
    size_t i, o = 0;
    for (i = 0; i < 16; i++) {
        acc = (acc << 8) | id[i];
        bits += 8;
        while (bits >= 5) {
            out[o++] = alphabet[(acc >> (bits - 5)) & 31u];
            bits -= 5;
        }
        acc &= (1u << bits) - 1u;
    }
    if (bits > 0) {
        out[o++] = alphabet[(acc << (5 - bits)) & 31u];
    }
    out[o] = '\0';
}

/* The transcript's bytes besides the host and the HELLO's TLVs: the context with its NUL, the nonce, the device_id,
 * the host's length and the conn_id (transcript_head; devui_conn_init's check of txbuf) */
#define TRANSCRIPT_FIXED (sizeof "devui.1/hello" + 32u + 16u + 1u + 8u)

/* What the transcript has before the HELLO's TLVs, TRANSCRIPT_FIXED + host_len bytes, into out; host_len at most 255. */
static size_t transcript_head(uint8_t *out, const uint8_t nonce[32], const uint8_t device_id[16], const char *hostname,
                              size_t host_len, const uint8_t conn_id[8])
{
    static const char context[] = "devui.1/hello"; /* 13 characters; the NUL after them is part of it (14 B) */
    size_t p = 0;
    memcpy(out + p, context, sizeof context);
    p += sizeof context;
    memcpy(out + p, nonce, 32);
    p += 32;
    memcpy(out + p, device_id, 16);
    p += 16;
    out[p++] = (uint8_t)host_len;
    memcpy(out + p, hostname, host_len);
    p += host_len;
    memcpy(out + p, conn_id, 8);
    p += 8;
    return p;
}

size_t devui_hello_transcript(uint8_t *out, size_t cap, const uint8_t nonce[32], const uint8_t device_id[16],
                              const char *hostname, const uint8_t conn_id[8], const uint8_t *hello_payload,
                              size_t payload_len)
{
    size_t host_len = strlen(hostname);
    size_t need = TRANSCRIPT_FIXED + host_len + payload_len;
    size_t p;
    if (host_len > 255 || need > cap) {
        return 0;
    }
    p = transcript_head(out, nonce, device_id, hostname, host_len, conn_id);
    if (payload_len > 0) {
        memcpy(out + p, hello_payload, payload_len);
    }
    return p + payload_len;
}

void devui_unpair_message(uint8_t out[DEVUI_UNPAIR_MSG_LEN], const uint8_t device_id[16])
{
    static const char context[] = "devui.1/unpair"; /* 14 characters; the NUL after them is part of it (15 B) */
    memcpy(out, context, sizeof context);
    memcpy(out + sizeof context, device_id, 16);
}

void devui_unpair_message_gen(uint8_t out[DEVUI_UNPAIR_GEN_MSG_LEN], const uint8_t device_id[16], uint32_t owner_gen)
{
    devui_unpair_message(out, device_id);
    devui_put_u32(out + DEVUI_UNPAIR_MSG_LEN, owner_gen); /* u32 LE, as the OWNER_GEN of the UNOWN_SIG (P78) */
}

size_t devui_unpair_payload(const devui_crypto_t *crypto, const uint8_t device_id[16], uint32_t owner_gen,
                            uint8_t out[DEVUI_UNPAIR_PAYLOAD_LEN])
{
    uint8_t msg[DEVUI_UNPAIR_GEN_MSG_LEN], hash[32], sig[64];
    size_t used = 0, len = DEVUI_UNPAIR_MSG_LEN;
    if (owner_gen != 0u) { /* the reset of this ownership (P78) */
        devui_unpair_message_gen(msg, device_id, owner_gen);
        len = DEVUI_UNPAIR_GEN_MSG_LEN;
    } else {
        devui_unpair_message(msg, device_id);
    }
    if (crypto->sha256(crypto->ctx, msg, len, hash) != DEVUI_OK ||
        crypto->sign(crypto->ctx, hash, sig) != DEVUI_OK) {
        return 0;
    }
    (void)devui_tlv_put(out, DEVUI_UNPAIR_PAYLOAD_LEN, &used, DEVUI_TLV_SIGNATURE, sig, 64);
    return used;
}

/* --- sending ------------------------------------------------------------------------------------------------------ */

/* Sends txbuf[0..8+plen) after writing the header; the payload is already at txbuf + 8. The transport's answer as it
 * is, DEVUI_ERR_AGAIN included: the frames that can be built again (a piece of a message of the send queue, a bundle
 * chunk, a CREDIT) go through here, and their callers keep where they stopped. */
static int send_built(devui_conn_t *c, uint8_t type, uint8_t flags, uint16_t session, uint32_t id, size_t plen)
{
    devui_hdr_t h;
    h.type = type;
    h.flags = flags;
    h.session = session;
    h.id = id;
    devui_hdr_encode(&h, c->txbuf);
    return c->hal.transport.send(c->hal.transport.ctx, c->txbuf, DEVUI_HDR_SIZE + plen);
}

/* --- "try again" (devui_hal.h, DEVUI_ERR_AGAIN; decision of 18/10, item 6) -------------------------------------------
 * A port of one thread answers DEVUI_ERR_AGAIN when its way out has no room, instead of waiting in the core's call (the
 * ESP8266's, where that wait held the sketch's loop() up to 10 s with the network stalled). Nothing is lost, repeated
 * or reordered: what was refused is held, and goes again before anything that comes after it. The rest of a message
 * of the send queue stays at the queue's head with how far it went (txq_sent) and its id; a control frame built once
 * (ACK, ERROR, PAIR, SESSION_CLOSE, UNPAIR, the HELLO) is copied to ctlq; a bundle chunk and a CREDIT are only built
 * again later (the upload's offset and the credit pending stay where they were). While anything is held, no new frame
 * goes to the transport: a control frame joins ctlq, a message waits in the queue, the bundle and the CREDIT wait. The
 * ids still rise on the wire (spec §3.3): a message that went in part already has its id, and it ends before ctlq; a
 * frame kept in ctlq got its id when it was built, and a message takes the next one only when it starts. */

/* Something the transport refused is held (devui_conn_tx_waiting). */
static bool tx_held(const devui_conn_t *c)
{
    return c->txq_sent > 0 || c->ctlq_len > 0;
}

bool devui_conn_tx_waiting(const devui_conn_t *c)
{
    return tx_held(c);
}

/* The frame in txbuf (len bytes) into ctlq, behind the ones held; DEVUI_OK. With no room there, the connection ends
 * (logged, once), and DEVUI_ERR: a frame is never dropped in silence. */
static int ctlq_keep(devui_conn_t *c, size_t len)
{
    if (len > 0xFFFFu || c->ctlq_len + 2u + len > DEVUI_CONN_CTLQ) {
        log_msg(c, DEVUI_LOG_WARN,
                DEVUI_STR("send: the transport has no room and the frames it refused fill the backlog "
                          "(DEVUI_CONN_CTLQ): connection ended"));
        if (!c->closing) {
            c->closing = true; /* close once; the port reports the close */
            c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_NORMAL);
        }
        return DEVUI_ERR;
    }
    devui_put_u16(c->ctlq + c->ctlq_len, (uint16_t)len);
    memcpy(c->ctlq + c->ctlq_len + 2u, c->txbuf, len);
    c->ctlq_len += 2u + len;
    return DEVUI_OK;
}

/* A control frame (built once, never again): sent now when nothing is held, else kept behind what is; refused with
 * DEVUI_ERR_AGAIN, kept too. DEVUI_OK when it went or was kept, or the transport's error. */
static int send_ctl(devui_conn_t *c, uint8_t type, uint8_t flags, uint16_t session, uint32_t id, size_t plen)
{
    int rc;
    if (tx_held(c)) {
        devui_hdr_t h;
        h.type = type;
        h.flags = flags;
        h.session = session;
        h.id = id;
        devui_hdr_encode(&h, c->txbuf);
        return ctlq_keep(c, DEVUI_HDR_SIZE + plen);
    }
    rc = send_built(c, type, flags, session, id, plen);
    return rc == DEVUI_ERR_AGAIN ? ctlq_keep(c, DEVUI_HDR_SIZE + plen) : rc;
}

static int send_error(devui_conn_t *c, uint16_t code, uint16_t session, uint32_t id)
{
    uint8_t v[2];
    size_t used = 0;
    devui_put_u16(v, code);
    (void)devui_tlv_put(c->txbuf + DEVUI_HDR_SIZE, DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE, &used, DEVUI_TLV_ERROR_CODE, v,
                        2);
    return send_ctl(c, DEVUI_T_ERROR, 0, session, id, used);
}

static int send_u16_tlv(devui_conn_t *c, uint8_t type, uint16_t session, uint32_t id, uint8_t tlv, uint16_t value)
{
    uint8_t v[2];
    size_t used = 0;
    devui_put_u16(v, value);
    (void)devui_tlv_put(c->txbuf + DEVUI_HDR_SIZE, DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE, &used, tlv, v, 2);
    return send_ctl(c, type, 0, session, id, used);
}

static bool put_text(uint8_t *p, size_t cap, size_t *used, uint8_t type, const char *s, size_t max)
{
    size_t n;
    if (s == NULL) {
        return true;
    }
    n = strlen(s);
    if (n > max) {
        n = max;
    }
    return devui_tlv_put(p, cap, used, type, s, (uint16_t)n);
}

static bool put_u8(uint8_t *p, size_t cap, size_t *used, uint8_t type, uint8_t v)
{
    return devui_tlv_put(p, cap, used, type, &v, 1);
}

static bool put_u16(uint8_t *p, size_t cap, size_t *used, uint8_t type, uint16_t v)
{
    uint8_t b[2];
    devui_put_u16(b, v);
    return devui_tlv_put(p, cap, used, type, b, 2);
}

static bool put_u32(uint8_t *p, size_t cap, size_t *used, uint8_t type, uint32_t v)
{
    uint8_t b[4];
    devui_put_u32(b, v);
    return devui_tlv_put(p, cap, used, type, b, 4);
}

void devui_key_store_value(uint8_t scheme, uint8_t signals, uint8_t out[2])
{
    out[0] = scheme != 0 ? scheme : (uint8_t)DEVUI_KEY_STORE_NVS;
    out[1] = scheme != 0 ? signals : 0u;
}

/* The room of the HELLO's TLVs in txbuf: what is left after the header and the SIGNATURE */
#define HELLO_CAP (DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE - (3u + 64u))

/* The HELLO's TLVs before its SIGNATURE, into p (cap bytes); false when they do not fit. With longest, the longest the
 * HELLO of this config can be (a PREV_CONN_ID and every optional health and diagnosis value present, none of them
 * read): devui_conn_init's check that its signed transcript fits txbuf. */
static bool hello_tlvs(devui_conn_t *c, uint8_t *p, size_t cap, size_t *used, bool longest)
{
    uint8_t proto_version[2]; /* 1.2: OWNER_CHANGED and OWNER_GEN (spec §13b.5); the 1.1 brought PAIR and UNPAIR */
    const devui_conn_config_t *k = &c->cfg;
    bool ok = devui_tlv_put(p, cap, used, DEVUI_TLV_PUBKEY, c->pubkey, 65);

    proto_version[0] = 1;
    proto_version[1] = (uint8_t)(k->proto_1_0 ? 0u : 2u);
    if (ok && (c->has_prev || longest)) {
        ok = devui_tlv_put(p, cap, used, DEVUI_TLV_PREV_CONN_ID, c->prev_conn_id, 8);
    }
    ok = ok && put_text(p, cap, used, DEVUI_TLV_PROJECT_KEY, k->project_key, 64);
    /* the account's token (spec §13c.6): only a 1.1 or above can be told it was taken (PAIR RESULT) */
    if (ok && k->provision_token != NULL && !k->proto_1_0) {
        ok = put_text(p, cap, used, DEVUI_TLV_PROVISION_TOKEN, k->provision_token, DEVUI_PROVISION_TOKEN_MAX);
    }
    ok = ok && devui_tlv_put(p, cap, used, DEVUI_TLV_PROTO_VERSION, proto_version, 2);
    ok = ok && put_text(p, cap, used, DEVUI_TLV_SDK_VERSION, k->sdk_version, 32);
    ok = ok && put_text(p, cap, used, DEVUI_TLV_FW_VERSION, k->fw_version, 32);
    ok = ok && put_text(p, cap, used, DEVUI_TLV_PLATFORM_VERSION, k->platform_version, 32);
    ok = ok && put_text(p, cap, used, DEVUI_TLV_CHIP, k->chip, 16);
    ok = ok && put_u16(p, cap, used, DEVUI_TLV_CHIP_REV, k->chip_rev);
    if (ok && !k->proto_1_0) { /* where the key lives (F3 T5.5, §13c.10, P76): always, but as a 1.0 device */
        uint8_t ks[2];
        devui_key_store_value(k->key_scheme, k->key_signals, ks);
        ok = devui_tlv_put(p, cap, used, DEVUI_TLV_KEY_STORE, ks, 2);
    }
    ok = ok && put_u16(p, cap, used, DEVUI_TLV_MAX_RX_FRAME,
                       (uint16_t)(k->max_rx_frame > 0xFFFFu ? 0xFFFFu : k->max_rx_frame));
    ok = ok && put_u32(p, cap, used, DEVUI_TLV_MAX_RX_MSG, k->max_rx_msg);
    ok = ok && put_u32(p, cap, used, DEVUI_TLV_SESSION_WINDOW, k->session_window);
    ok = ok && put_u32(p, cap, used, DEVUI_TLV_MAX_TX_MSG, k->max_tx_msg);
    ok = ok && put_u8(p, cap, used, DEVUI_TLV_MAX_SESSIONS,
                       /* none while the cloud may still have the owner a reset ended (reset_hello_ack) */
                       c->reset_owed && !c->reset_limbo ? 0u : k->max_sessions);
    if (ok) { /* the app's bits, and the API sessions, another device's (F3 B18, A12 and D2), the signed UNPAIR (F3
               * T4.13, P75) and the account's preferences (P83, §13l.1) always: not in the 1.0 mode, as a 1.0 device */
        uint32_t sdk = DEVUI_OPT_API_SESSIONS | DEVUI_OPT_DEVICE_SESSIONS | DEVUI_OPT_UNPAIR_SIGNED | DEVUI_OPT_PREFS;
        uint32_t options;
#if DEVUI_VAULT
        if (c->vault.on) { /* the vault mode (P79 §3.1): VAULT, and no API nor device sessions (clear by nature) */
            sdk = DEVUI_OPT_UNPAIR_SIGNED | DEVUI_OPT_VAULT | DEVUI_OPT_PREFS;
        }
#endif
        if (c->rx.cfg.contract) { /* a contract is in use (contract_speaks) */
            sdk |= DEVUI_OPT_CONTRACT;
        }
        options = k->proto_1_0 ? k->options & ~(uint32_t)(DEVUI_OPT_FORGET_WIFI | DEVUI_OPT_PHONE) /* P88, P96: not in 1.0 */
                               : k->options | sdk;
        ok = options == 0 || put_u32(p, cap, used, DEVUI_TLV_OPTIONS, options);
    }
#if DEVUI_TRUST_ORDERS
    if (ok && c->trust_on && !k->proto_1_0) { /* the SDK with the handler says what it accepted (§13b.6, P59) */
        ok = put_u32(p, cap, used, DEVUI_TLV_ORDER_SEQ, c->trust.seq);
    }
#endif
    if (ok && owner_keys_on(c)) { /* with owner keys, the OWNER_KEY sequence it accepted, 0 if none (P72, §13c.8) */
        ok = put_u32(p, cap, used, DEVUI_TLV_OWNER_KEY_SEQ, c->okey_seq);
    }
    if (ok && k->bundle != NULL) {
        ok = devui_tlv_put(p, cap, used, DEVUI_TLV_BUNDLE_HASH, c->bundle_hash, 32) &&
             put_u32(p, cap, used, DEVUI_TLV_BUNDLE_SIZE, (uint32_t)k->bundle_size) &&
             devui_tlv_put(p, cap, used, DEVUI_TLV_MANIFEST_HASH, c->manifest_hash, 32);
        /* the signature the build wrote over these two hashes (spec §13c.4): the cloud checks it, the SDK only carries
         * it; a manifest is what it signs, so with none there is nothing to send */
        if (ok && k->manifest != NULL && k->bundle_sig != NULL) {
            uint8_t sig[DEVUI_BUNDLE_SIG_LEN];
            DEVUI_CONST_READ(sig, k->bundle_sig, sizeof sig);
            ok = devui_tlv_put(p, cap, used, DEVUI_TLV_BUNDLE_SIG, sig, (uint16_t)sizeof sig);
        }
    }
    ok = ok && put_u32(p, cap, used, DEVUI_TLV_BOOT_ID, k->boot_id);
    ok = ok && put_u8(p, cap, used, DEVUI_TLV_RESET_REASON, k->reset_reason);
    ok = ok && put_u32(p, cap, used, DEVUI_TLV_RECONNECTS, c->reconnects);
    if (ok && k->heap_min != NULL) {
        uint32_t v = longest ? 0u : k->heap_min(k->heap_ctx);
        ok = v == DEVUI_HEALTH_UNKNOWN || put_u32(p, cap, used, DEVUI_TLV_HEAP_MIN, v);
    }
    if (ok && k->stack_slack != NULL) { /* P17, F1 T2.8 */
        uint32_t v = longest ? 0u : k->stack_slack(k->heap_ctx);
        ok = v == DEVUI_HEALTH_UNKNOWN || put_u32(p, cap, used, DEVUI_TLV_STACK_SLACK, v);
    }
    if (ok && k->last_drop != NULL) { /* spec §6.2.1, P61 */
        uint8_t reason = 0, b[3];
        uint16_t code = 0;
        if (longest || k->last_drop(k->heap_ctx, &reason, &code)) {
            b[0] = reason;
            devui_put_u16(b + 1, code);
            ok = devui_tlv_put(p, cap, used, DEVUI_TLV_LAST_DROP, b, 3);
        }
    }
    if (ok && k->wifi_rssi != NULL) {
        int8_t dbm = 0;
        if (longest || k->wifi_rssi(k->heap_ctx, &dbm)) {
            uint8_t b = (uint8_t)dbm; /* two's complement, as the spec's i8 */
            ok = devui_tlv_put(p, cap, used, DEVUI_TLV_WIFI_RSSI, &b, 1);
        }
    }
    if (ok && k->fw != NULL && k->fw->hello != NULL && !k->proto_1_0) { /* the OTA's capabilities (§13m.1, P87) */
        ok = k->fw->hello(k->fw->ctx, p, cap, used, longest);
    }
    return ok;
}

/* The HELLO and its signature. The signed transcript (spec §6.2) is its head and then the HELLO's TLVs as they go on
 * the wire, and it is hashed in one piece (the HAL's SHA-256 takes one buffer): the TLVs are written in txbuf where
 * the transcript wants them, right after the head, hashed there, and then moved down to their place in the frame.
 * Until the memory's review of 26/11/2026 the transcript was copied whole into a buffer of its own in devui_conn_t
 * (DEVUI_CONN_SCRATCH: 1,024 B, 512 in the "8266" profile), written once per connection. */
static int send_hello(devui_conn_t *c)
{
    size_t host_len = strlen(c->conn_host);
    size_t head = TRANSCRIPT_FIXED + host_len;
    size_t cap = HELLO_CAP, used = 0;
    uint8_t *p;
    uint8_t hash[32], sig[64];
    if (host_len > 255 || head >= DEVUI_CONN_CTLBUF) {
        log_msg(c, DEVUI_LOG_ERROR, DEVUI_STR("HELLO does not fit the TX buffer"));
        return DEVUI_ERR;
    }
    p = c->txbuf + head;
    if (cap > DEVUI_CONN_CTLBUF - head) {
        cap = DEVUI_CONN_CTLBUF - head;
    }
    if (!hello_tlvs(c, p, cap, &used, false)) {
        log_msg(c, DEVUI_LOG_ERROR, DEVUI_STR("HELLO does not fit the TX buffer"));
        return DEVUI_ERR;
    }
    (void)transcript_head(c->txbuf, c->nonce, c->device_id, c->conn_host, host_len, c->conn_id);
    if (c->hal.crypto.sha256(c->hal.crypto.ctx, c->txbuf, head + used, hash) != DEVUI_OK ||
        c->hal.crypto.sign(c->hal.crypto.ctx, hash, sig) != DEVUI_OK) {
        log_msg(c, DEVUI_LOG_ERROR, DEVUI_STR("HELLO signature failed"));
        return DEVUI_ERR;
    }
    memmove(c->txbuf + DEVUI_HDR_SIZE, p, used); /* down: the head is longer than the frame's header */
    p = c->txbuf + DEVUI_HDR_SIZE;
    (void)devui_tlv_put(p, DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE, &used, DEVUI_TLV_SIGNATURE, sig, 64);
    c->tx_id++;
    return send_ctl(c, DEVUI_T_HELLO, 0, DEVUI_SESSION_CONN, c->tx_id, used);
}

/* The pieces of a message from byte *off on, each counted in the uplink window as it is taken (spec §8): DEVUI_OK when
 * the last one went; DEVUI_ERR_AGAIN with *off at the first piece the transport did not take; or the transport's error
 * (the connection ends, and nothing of this call is counted, as before the "try again"). */
static int send_pieces(devui_conn_t *c, uint8_t type, uint8_t flags, uint16_t session, uint32_t id,
                       const uint8_t *data, size_t len, size_t *off)
{
    /* An item of the send queue (every caller's, since 27/11/2026: tx_enqueue puts the message there first) goes out
     * of the queue itself, with no copy and no frame buffer of its size: the header is written in the 8 bytes before
     * each piece (the item's own header before the first, the end of the piece that went before the others), which
     * are kept aside and put back as soon as the transport answered (it takes the frame, or refuses it, before it
     * returns: devui_hal.h). Anything else, which no caller passes today, goes through txbuf in pieces that fit it. */
    bool in_queue = (uintptr_t)data >= (uintptr_t)(c->txq + DEVUI_HDR_SIZE) &&
                    (uintptr_t)data + len <= (uintptr_t)(c->txq + DEVUI_CONN_TXQ);
    size_t chunk = (size_t)c->params.max_tx_frame - DEVUI_HDR_SIZE;
    size_t from = *off;
    int rc;
    if (!in_queue && chunk > DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE) {
        chunk = DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE;
    }
    do {
        size_t n = len - *off < chunk ? len - *off : chunk;
        uint8_t f = (uint8_t)(flags | (*off + n < len ? DEVUI_F_MORE : 0u));
        if (in_queue) {
            uint8_t *frame = c->txq + (size_t)(data - c->txq) + *off - DEVUI_HDR_SIZE;
            uint8_t kept[DEVUI_HDR_SIZE];
            devui_hdr_t h;
            h.type = type;
            h.flags = f;
            h.session = session;
            h.id = id;
            memcpy(kept, frame, DEVUI_HDR_SIZE);
            devui_hdr_encode(&h, frame);
            rc = c->hal.transport.send(c->hal.transport.ctx, frame, DEVUI_HDR_SIZE + n);
            memcpy(frame, kept, DEVUI_HDR_SIZE);
        } else {
            if (n > 0) {
                memcpy(c->txbuf + DEVUI_HDR_SIZE, data + *off, n);
            }
            rc = send_built(c, type, f, session, id, n);
        }
        if (rc != DEVUI_OK) {
            break;
        }
        *off += n;
    } while (*off < len);
    /* a CALL takes no uplink credit (spec §13f.1): only DATA counts in the window */
    if (type == DEVUI_T_DATA && (rc == DEVUI_OK || rc == DEVUI_ERR_AGAIN)) {
        c->uplink_in_flight += (uint32_t)(*off - from);
        devui_rx_note_sent(&c->rx, DEVUI_SESSION_CONN, (uint32_t)(*off - from)); /* its CREDIT is checked there */
    }
    return rc;
}

static int check_send(devui_conn_t *c, uint16_t session, size_t len)
{
    if (c->state != DEVUI_CONN_READY) {
        return DEVUI_ERR_STATE;
    }
    if (session != DEVUI_SESSION_CONN && !devui_rx_session_is_open(&c->rx, session)) {
        return DEVUI_ERR_STATE;
    }
    if (len > c->cfg.max_tx_msg || len > c->params.uplink_window || len > 0xFFFFu ||
        len + DEVUI_CONN_TXQ_HDR > DEVUI_CONN_TXQ) {
        return DEVUI_ERR_TOO_LARGE;
    }
    return DEVUI_OK;
}

/* --- the send queue (F1 T2.1) ------------------------------------------------------------------------------------ */

/* Each item: flags, kind (0 a message, 1 a reply, TXQ_CALL a CALL, TXQ_DB a DB), session u16, request id u32 (replies;
 * a CALL's slot in calls, a DB's in db), length u16, then the bytes (a CALL's or a DB's: its TLV payload). */
#define TXQ_CALL 2u
#define TXQ_DB 3u
#define TXQ_FETCH 4u /* a FETCH (§13o.2), with its slot in fetch */
/* the binary contract (P95): a PUBLISH, a CONTRACT, and the screen in a DATA (as the kind 0, with credit) */
#define TXQ_PUBLISH 5u
#define TXQ_CONTRACT 6u
#define TXQ_SCREEN 7u

/* a CALL or a DB: a frame of its own that takes no uplink credit (spec §13f.1, §13k.1); the contract's two too */
static bool txq_no_credit(uint8_t kind)
{
    return kind == TXQ_CALL || kind == TXQ_DB || kind == TXQ_FETCH || kind == TXQ_PUBLISH || kind == TXQ_CONTRACT;
}

static bool txq_is_call(const uint8_t *p)
{
    return txq_no_credit(p[1]);
}

static uint8_t txq_type(uint8_t kind)
{
    return (uint8_t)(kind == TXQ_CALL       ? DEVUI_T_CALL
                     : kind == TXQ_DB       ? DEVUI_T_DB
                     : kind == TXQ_FETCH    ? DEVUI_T_FETCH
                     : kind == TXQ_PUBLISH  ? DEVUI_T_PUBLISH
                     : kind == TXQ_CONTRACT ? DEVUI_T_CONTRACT
                                            : DEVUI_T_DATA);
}

static void call_sent(devui_conn_t *c, uint32_t slot, uint32_t id);
static void db_sent(devui_conn_t *c, uint32_t slot, uint32_t id);
#if DEVUI_FETCH_MAX > 0
static void fetch_sent(devui_conn_t *c, uint32_t slot, uint32_t id);
#endif

static void contract_sent(devui_conn_t *c, uint32_t id);

static void txq_item(const uint8_t *p, uint8_t *flags, bool *reply, uint16_t *session, uint32_t *rid, size_t *len)
{
    *flags = p[0];
    *reply = p[1] == 1u;
    *session = devui_get_u16(p + 2);
    *rid = devui_get_u32(p + 4);
    *len = devui_get_u16(p + 8);
}

/* A message from its first byte: its id is given now, when it leaves (spec §3.3), and taken only when a piece went.
 * DEVUI_OK, the transport's error, or DEVUI_ERR_AGAIN with *off at the piece refused; with *off > 0 the message has
 * begun, and its id is in txq_id for the rest. */
static int tx_now(devui_conn_t *c, uint8_t flags, uint8_t kind, uint16_t session, uint32_t rid, const uint8_t *data,
                  size_t len, size_t *off)
{
    bool reply = kind == 1u, call = txq_no_credit(kind);
    uint32_t id = reply ? rid : c->tx_id + 1u;
    int rc = send_pieces(c, txq_type(kind), (uint8_t)(call ? 0u : flags), session, id, data, len, off);
    if (rc == DEVUI_ERR_AGAIN && *off == 0) {
        return rc; /* nothing went: the id is not spent, and the message goes whole later */
    }
    if (!reply) {
        c->tx_id = id;
    }
    c->txq_id = id;
    if (kind >= TXQ_PUBLISH) {
        if (kind != TXQ_CONTRACT) {
            contract_sent(c, id); /* an ERROR that names it is the contract's */
        }
    } else if (call && (rc == DEVUI_OK || rc == DEVUI_ERR_AGAIN)) {
        if (kind == TXQ_DB) {
            db_sent(c, rid, id); /* its first piece went: the DB_REPLY names this id */
#if DEVUI_FETCH_MAX > 0
        } else if (kind == TXQ_FETCH) {
            fetch_sent(c, rid, id); /* and the FETCH_REPLY and the FETCH_CHUNK name this one */
#endif
        } else {
            call_sent(c, rid, id); /* its first piece went: the CALL_REPLY names this id */
        }
    }
    return rc;
}

static void txq_pop(devui_conn_t *c)
{
    uint8_t flags;
    bool reply;
    uint16_t session;
    uint32_t rid;
    size_t len, item;
    txq_item(c->txq, &flags, &reply, &session, &rid, &len);
    item = DEVUI_CONN_TXQ_HDR + len;
    memmove(c->txq, c->txq + item, c->txq_len - item);
    c->txq_len -= item;
    c->txq_sent = 0;
}

/* What the transport refused, again, in order: the rest of the message begun at the queue's head, then the control
 * frames kept. True when nothing is held any more. */
static bool tx_resend(devui_conn_t *c)
{
    if (c->txq_sent > 0) {
        uint8_t flags;
        bool reply;
        uint16_t session;
        uint32_t rid;
        size_t len, off = c->txq_sent;
        bool call = txq_is_call(c->txq);
        txq_item(c->txq, &flags, &reply, &session, &rid, &len);
        /* a session closed while the rest waited: dropped (the cloud drops the part it has with the session); what went
         * is already counted, so the window keeps no byte that never left. The rest of a CALL goes before anything
         * else, as its pieces come in a row (spec §13f.1) */
        if (session == DEVUI_SESSION_CONN || devui_rx_session_is_open(&c->rx, session)) {
            int rc = send_pieces(c, txq_type(c->txq[1]), (uint8_t)(call ? 0u : flags), session, c->txq_id,
                                 c->txq + DEVUI_CONN_TXQ_HDR, len, &off);
            if (rc == DEVUI_ERR_AGAIN) {
                c->txq_sent = off;
                return false;
            }
            if (rc != DEVUI_OK) {
                return false; /* the transport failed: the connection ends, and what is held with it */
            }
        }
        txq_pop(c);
    }
    while (c->ctlq_len > 0) {
        size_t n = devui_get_u16(c->ctlq), item = 2u + n;
        int rc = c->hal.transport.send(c->hal.transport.ctx, c->ctlq + 2u, n);
        if (rc != DEVUI_OK) {
            return false; /* DEVUI_ERR_AGAIN: at the next tick; another error: the connection ends */
        }
        memmove(c->ctlq, c->ctlq + item, c->ctlq_len - item);
        c->ctlq_len -= item;
    }
    return true;
}

/* What fits in the uplink window goes out, in order; the rest waits for the next CREDIT, or for room in the
 * transport. */
static void txq_flush(devui_conn_t *c)
{
    bool go = tx_resend(c);
    while (go && c->txq_len > 0 && c->state == DEVUI_CONN_READY) {
        uint8_t flags;
        bool reply;
        uint16_t session;
        uint32_t rid;
        size_t len, off = 0;
        bool call = txq_is_call(c->txq);
        txq_item(c->txq, &flags, &reply, &session, &rid, &len);
        if (!call && (uint64_t)c->uplink_in_flight + len > c->params.uplink_window) {
            break; /* a CALL or a DB takes no credit (spec §13f.1, §13k.1) */
        }
        /* a session closed while its message waited: dropped, as the cloud would refuse it */
        if (session == DEVUI_SESSION_CONN || devui_rx_session_is_open(&c->rx, session)) {
            int rc = tx_now(c, flags, c->txq[1], session, rid, c->txq + DEVUI_CONN_TXQ_HDR, len, &off);
            if (rc == DEVUI_ERR_AGAIN) {
                c->txq_sent = off; /* 0: it goes whole later; else the rest, before anything else */
                break;
            }
            if (rc != DEVUI_OK) {
                break; /* the transport failed: the connection ends, and the queue with it */
            }
        }
        txq_pop(c);
    }
    if (c->txq_refused && c->txq_len <= DEVUI_CONN_TXQ / 2u) {
        c->txq_refused = false;
        if (c->ev.tx_ready != NULL) {
            c->ev.tx_ready(c->ev.ctx);
        }
    }
}

void devui_conn_tx_room(devui_conn_t *c)
{
    if (c->state == DEVUI_CONN_READY) {
        txq_flush(c); /* what is held first, then the queue, as at the tick */
    } else if (c->state >= DEVUI_CONN_WAIT_CHALLENGE) {
        (void)tx_resend(c);
    }
}

/* An item into the queue, or out at once when nothing waits before it (kind: 0 a message, 1 a reply, TXQ_CALL a CALL,
 * which the caller checked and counted already). */
static int tx_enqueue(devui_conn_t *c, uint8_t flags, uint8_t kind, uint16_t session, uint32_t rid,
                      const uint8_t *data, size_t len)
{
    /* out at once: nothing waits before it, and the window takes it. Its item is still written at the head of the
     * queue (empty: it fits, check_send), where its frame is built (send_pieces), but it only counts in the queue
     * (txq_len) when the transport refuses it: while it is going out, the queue is as empty as before this way of
     * sending, for whoever reads its length (the ESP-IDF port's admission, from the app's task) */
    bool now = c->txq_len == 0 && c->ctlq_len == 0 &&
               (kind == TXQ_CALL || kind == TXQ_DB || kind == TXQ_PUBLISH || kind == TXQ_CONTRACT ||
                (uint64_t)c->uplink_in_flight + len <= c->params.uplink_window);
    if (c->txq_len + DEVUI_CONN_TXQ_HDR + len > DEVUI_CONN_TXQ) {
        c->txq_refused = true;
        return DEVUI_ERR_QUEUE_FULL;
    }
    {
        uint8_t *p = c->txq + c->txq_len;
        p[0] = flags;
        p[1] = kind;
        devui_put_u16(p + 2, session);
        devui_put_u32(p + 4, rid);
        devui_put_u16(p + 8, (uint16_t)len);
        if (len > 0 && p + DEVUI_CONN_TXQ_HDR != data) { /* a CALL or a DB is built in place (devui_conn_call, _db) */
            memcpy(p + DEVUI_CONN_TXQ_HDR, data, len);
        }
    }
    if (now) {
        size_t off = 0;
        int rc = tx_now(c, flags, kind, session, rid, c->txq + DEVUI_CONN_TXQ_HDR, len, &off);
        if (rc != DEVUI_ERR_AGAIN) {
            return rc; /* it went whole, or the transport failed (the connection ends): it never was in the queue */
        }
        /* the transport had no room: the message is taken all the same, and waits at the head of the queue, whole or
         * from the piece refused */
        c->txq_sent = off;
    }
    c->txq_len += DEVUI_CONN_TXQ_HDR + len;
    return DEVUI_OK;
}

#if DEVUI_VAULT
/* One MSG of the vault (P79 §3.2) into the send queue, sealed in place at its tail with the session's key and next n:
 * the n rise in the order the queue sends them. The caller checked the room. */
static int vault_enqueue(devui_conn_t *c, devui_vault_sess_t *s, uint8_t hflags, uint8_t iflags, bool reply,
                         uint32_t rid, const uint8_t *data, size_t len)
{
    uint8_t *p = c->txq + c->txq_len + DEVUI_CONN_TXQ_HDR;
    if (devui_vault_seal(&c->hal.crypto, s->k_r2i, s->tx_next, hflags, iflags, data, len, p) != DEVUI_OK) {
        return DEVUI_ERR;
    }
    s->tx_next++;
    return tx_enqueue(c, hflags, reply ? 1u : 0u, s->session, rid, p, len + DEVUI_VAULT_OVERHEAD);
}

/* devui_conn_send and devui_conn_reply in the vault mode: a session READY only; a broadcast is one MSG per session
 * READY (each has its keys), all or none (the queue's room is checked for all first; the quota counts them as one
 * message of their bytes). TEXT and STATE go inside (iflags), E2E (and REPLY) in the header; READ_ONLY goes in
 * neither (P91). */
static int vault_queue(devui_conn_t *c, uint8_t flags, bool reply, uint16_t session, uint32_t rid,
                       const uint8_t *data, size_t len)
{
    size_t wire = len + DEVUI_VAULT_OVERHEAD, n = 0, i;
    uint8_t hflags = (uint8_t)(DEVUI_F_E2E | (reply ? DEVUI_F_REPLY : 0u));
    uint8_t iflags = (uint8_t)(flags & (reply ? DEVUI_F_TEXT : (DEVUI_F_TEXT | DEVUI_F_STATE)));
    devui_vault_sess_t *one = NULL;
    int rc = DEVUI_OK;
    if (c->state != DEVUI_CONN_READY) {
        return DEVUI_ERR_STATE;
    }
    if (wire > c->cfg.max_tx_msg || wire > c->params.uplink_window || wire > 0xFFFFu ||
        wire + DEVUI_CONN_TXQ_HDR > DEVUI_CONN_TXQ) {
        return DEVUI_ERR_TOO_LARGE;
    }
    if (session != DEVUI_SESSION_CONN) {
        one = devui_vault_sess(&c->vault, session);
        if (one == NULL || one->state != DEVUI_VAULT_READY || !devui_rx_session_is_open(&c->rx, session)) {
            return DEVUI_ERR_STATE; /* the app sees a session only once READY */
        }
        n = 1;
    } else {
        for (i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
            n += c->vault.sess[i].used && c->vault.sess[i].state == DEVUI_VAULT_READY ? 1u : 0u;
        }
        if (n == 0) {
            return DEVUI_OK; /* nobody to send to, as a broadcast with no session open */
        }
    }
    if (c->txq_len + n * (DEVUI_CONN_TXQ_HDR + wire) > DEVUI_CONN_TXQ) {
        c->txq_refused = true;
        return DEVUI_ERR_QUEUE_FULL;
    }
    if (!c->cfg.quota_in_port && !devui_quota_take(&c->quota, now_ms(c), n * wire)) {
        return DEVUI_ERR_QUOTA;
    }
    if (one != NULL) {
        return vault_enqueue(c, one, hflags, iflags, reply, rid, data, len);
    }
    for (i = 0; i < DEVUI_RX_MAX_SESSIONS && rc == DEVUI_OK; i++) {
        devui_vault_sess_t *s = &c->vault.sess[i];
        if (s->used && s->state == DEVUI_VAULT_READY) {
            rc = vault_enqueue(c, s, hflags, iflags, false, 0, data, len);
        }
    }
    return rc;
}
#endif

static int tx_queue(devui_conn_t *c, uint8_t flags, bool reply, uint16_t session, uint32_t rid, const uint8_t *data,
                    size_t len)
{
    int rc;
#if DEVUI_VAULT
    if (c->vault.on) {
        return vault_queue(c, flags, reply, session, rid, data, len);
    }
#endif
    rc = check_send(c, session, len);
    if (rc != DEVUI_OK) {
        return rc;
    }
    if (!c->cfg.quota_in_port && !devui_quota_take(&c->quota, now_ms(c), len)) {
        return DEVUI_ERR_QUOTA;
    }
    return tx_enqueue(c, flags, reply ? 1u : 0u, session, rid, data, len);
}

int devui_conn_send(devui_conn_t *c, uint16_t session, uint8_t flags, const uint8_t *data, size_t len)
{
    return tx_queue(c, (uint8_t)(flags & (DEVUI_F_TEXT | DEVUI_F_STATE)), false, session, 0, data, len);
}

int devui_conn_reply(devui_conn_t *c, uint32_t conn, uint16_t session, uint32_t request_id, uint8_t flags,
                     const uint8_t *data, size_t len)
{
    if (session == DEVUI_SESSION_CONN) {
        return DEVUI_ERR_STATE; /* a reply goes only to the session that asked (spec §7.2) */
    }
    /* the id names a request of its own connection only: one answered late, after a reconnection, would answer
     * another request of the new one, and its page already failed it with OFFLINE (decision of 16/10) */
    if (conn != c->conn_seq || c->state != DEVUI_CONN_READY) {
        return DEVUI_ERR_STALE;
    }
    /* READ_ONLY stays in the queue's item with the rest, so each piece carries it (P91, spec §3.1) */
    return tx_queue(c, (uint8_t)((flags & (DEVUI_F_TEXT | DEVUI_F_READ_ONLY)) | DEVUI_F_REPLY), true, session,
                    request_id, data, len);
}

/* --- the binary contract of the screen and the history (contrato-1.md, P95; devui_conn_contract.h) ------------------ */

/* This connection's HELLO may say CONTRACT: never the vault mode, which has no PUBLISH, nor the 1.0 mode. */
static bool contract_speaks(const devui_conn_t *c)
{
    return c->contract != NULL && !c->cfg.proto_1_0 && !c->cfg.vault;
}

/* A PUBLISH, or a screen in a DATA, took this id. */
static void contract_sent(devui_conn_t *c, uint32_t id)
{
    devui_conn_contract_t *k = c->contract;
    if (k != NULL) {
        const uint32_t gap = k->sent_id != 0u ? id - k->sent_id : 0u;
        memmove(k->sent_gaps + 1, k->sent_gaps, sizeof k->sent_gaps - 1u);
        k->sent_gaps[0] = (uint8_t)(gap <= 0xFFu ? gap : 0u); /* that far apart, the ones before are old */
        k->sent_id = id;
    }
}

static bool contract_is_id(const devui_conn_t *c, uint32_t id)
{
    const devui_conn_contract_t *k = c->contract;
    uint32_t one;
    size_t i;
    if (k == NULL || id == 0u) { /* 0: of none in particular */
        return false;
    }
    one = k->sent_id;
    for (i = 0; one != id && i < sizeof k->sent_gaps && k->sent_gaps[i] != 0; i++) {
        one -= k->sent_gaps[i];
    }
    return one == id;
}

/* Any session of the cloud or of the board's own pages (devui_conn_contract_ops_t.page). */
static void contract_session(devui_conn_t *c, uint16_t session, bool opened, uint8_t role, uint8_t kind, const uint8_t *user)
{
    if (c->contract != NULL) {
        c->contract->ops->page(c->contract, session, opened, role, kind, user);
    }
}

static void contract_closed(devui_conn_t *c, uint16_t session)
{
    contract_session(c, session, false, 0, DEVUI_SESSION_KIND_BROWSER, NULL);
}

/* The request for the whole state (0xDF, §3): the SDK's, only with a contract in use. */
static bool contract_wants(devui_conn_t *c, uint8_t who, uint8_t flags, const uint8_t *data, size_t len)
{
    if (c->contract == NULL || len != 1u || data[0] != DEVUI_CONTRACT_WANT ||
        (flags & (DEVUI_F_TEXT | DEVUI_F_REQUEST)) != 0) {
        return false;
    }
    c->contract->ops->want(c->contract, who);
    return true;
}

/* A DATA of a session of the cloud: true when the contract took it, and the app never sees it. A schema of format 2 has
 * requests of its own (contrato-2.md, §4), and refuses what a reader sends when it was the schema that let readers send. */
static bool contract_takes(devui_conn_t *c, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    return devui_conn_contract_local_request(c, session, id, flags, c->conn_seq, data, len) ||
           contract_wants(c, DEVUI_CONTRACT_CLOUD, flags, data, len);
}

void devui_conn_contract_forbid(devui_conn_t *c, uint16_t session, uint32_t id)
{
    (void)send_error(c, DEVUI_CODE_FORBIDDEN, session, id);
}

/* After the HELLO_ACK with an owner: how this cloud takes the contract. */
static void contract_online(devui_conn_t *c, const uint8_t *quota)
{
    if (c->contract != NULL && c->params.owned && !c->unown_kept && c->rx.cfg.contract == contract_speaks(c)) {
        c->contract->ops->online(c->contract, c, quota);
    }
}

/* A contract that came after this connection's HELLO: the next one announces it, once nothing is left half way here. */
static void contract_renew(devui_conn_t *c)
{
    size_t i;
    if (c->state != DEVUI_CONN_READY || c->closing || !contract_speaks(c) || c->rx.cfg.contract || !c->params.owned ||
        c->unown_kept || c->uploading || c->txq_len > 0 || tx_held(c)) {
        return;
    }
    for (i = 0; i < DEVUI_CALL_MAX; i++) {
        if (c->calls[i].used) {
            return;
        }
    }
    for (i = 0; i < DEVUI_DB_MAX; i++) {
        if (c->db[i].used) {
            return;
        }
    }
#if DEVUI_FETCH_MAX > 0
    for (i = 0; i < DEVUI_FETCH_MAX; i++) {
        if (c->fetch[i].used) {
            return;
        }
    }
#endif
    log_msg(c, DEVUI_LOG_INFO,
            DEVUI_STR("contract: the first publish() came after the HELLO: connecting again to announce it"));
    c->contract->renewing = true;
    c->closing = true;
    c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_NORMAL);
}

static void contract_turn(devui_conn_t *c)
{
    if (c->contract == NULL) {
        return;
    }
    contract_renew(c);
    if (c->state == DEVUI_CONN_READY && !c->closing) {
        txq_flush(c); /* what waits goes first: the screen's room is the queue's of now */
    }
    c->contract->ops->turn(c->contract, c);
}

void devui_conn_contract_attach(devui_conn_t *c, devui_conn_contract_t *k)
{
    if (c->contract == k) {
        return;
    }
    c->contract = k;
    k->ops->attached(k, c, rnd32(c));
    if (c->state == DEVUI_CONN_READY && !contract_speaks(c)) { /* nothing to announce: the pages already open count */
        size_t i;
        contract_online(c, NULL);
        for (i = 0; i < c->rx.n_sessions; i++) {
#if DEVUI_VAULT
            const devui_vault_sess_t *s = c->vault.on ? devui_vault_sess(&c->vault, c->rx.sessions[i]) : NULL;
            if (c->vault.on && (s == NULL || s->state != DEVUI_VAULT_READY)) {
                continue;
            }
#endif
            /* no role nor user: only a schema of format 2 wants them, and it is attached before the HELLO */
            contract_session(c, c->rx.sessions[i], true, 0, DEVUI_SESSION_KIND_BROWSER, NULL);
        }
    }
}

void devui_conn_contract_local(devui_conn_t *c, bool opened)
{
    contract_session(c, DEVUI_SESSION_CONN, opened, DEVUI_LOCAL_ROLE, DEVUI_SESSION_KIND_BROWSER, NULL);
}

bool devui_conn_contract_local_data(devui_conn_t *c, uint8_t flags, const uint8_t *data, size_t len)
{
    return contract_wants(c, DEVUI_CONTRACT_LOCAL, flags, data, len);
}

void devui_conn_contract_local_session(devui_conn_t *c, uint16_t session, bool opened, const uint8_t *user)
{
    contract_session(c, session, opened, DEVUI_LOCAL_ROLE, DEVUI_SESSION_KIND_LOCAL, user);
}

bool devui_conn_contract_local_request(devui_conn_t *c, uint16_t session, uint32_t id, uint8_t flags, uint32_t conn,
                                       const uint8_t *data, size_t len)
{
    return c->contract != NULL && c->contract->ops->data != NULL &&
           c->contract->ops->data(c->contract, c, session, id, flags, conn, data, len);
}

bool devui_conn_contract_flush(devui_conn_t *c)
{
    return c->contract != NULL && c->contract->ops->flush(c->contract, true);
}

bool devui_conn_contract_status(devui_conn_t *c, devui_contract_status_t *out)
{
    if (c->contract == NULL) {
        return false;
    }
    c->contract->ops->status(c->contract, out);
    return true;
}

devui_contract_give_t devui_conn_contract_give(devui_conn_t *c, uint32_t id, const uint8_t *records, uint32_t len,
                                               uint32_t *used)
{
    *used = 0;
    return c->contract != NULL ? c->contract->ops->give(c->contract, c, id, records, len, used) : DEVUI_CONTRACT_GIVE_LATER;
}

uint64_t devui_conn_time_ms(const devui_conn_t *c)
{
    return c->server_known ? now_ms(c) + c->server_offset : 0u;
}

uint8_t *devui_conn_contract_room(devui_conn_t *c, bool publish, size_t pending, uint32_t *size, uint32_t *room,
                                  bool *blocks)
{
    const bool ready = c->state == DEVUI_CONN_READY && !c->closing;
    const size_t used = ready ? c->txq_len : 0u; /* with no connection the queue holds nothing that will ever go */
    const size_t left = DEVUI_CONN_TXQ - used, tail = left > DEVUI_CONN_TXQ_HDR ? left - DEVUI_CONN_TXQ_HDR : 0u;
    size_t fit = left > pending + DEVUI_CONN_TXQ_HDR ? left - pending - DEVUI_CONN_TXQ_HDR : 0u, cap, at;
    uint8_t *buf = c->txq + used + DEVUI_CONN_TXQ_HDR; /* at the queue's end, where it is sent from with no copy */
    bool waits = !ready;
    *size = (uint32_t)tail;
    /* one message of the contract at a time in the queue: a newer state takes the place of one that could not go */
    for (at = 0; !waits && at < used; at += DEVUI_CONN_TXQ_HDR + devui_get_u16(c->txq + at + 8)) {
        waits = c->txq[at + 1] >= TXQ_PUBLISH;
    }
#if DEVUI_VAULT
    if (ready && c->vault.on) { /* a sealed copy for each page goes in the queue, and none over the message itself */
        const size_t extra = DEVUI_CONN_TXQ_HDR + DEVUI_VAULT_OVERHEAD, have = left - (pending < left ? pending : left);
        size_t i, n = 0;
        for (i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
            n += c->vault.sess[i].used && c->vault.sess[i].state == DEVUI_VAULT_READY ? 1u : 0u;
        }
        fit = have / (n + 1u) > extra ? have / (n + 1u) - extra : 0u;
        buf = c->txq + DEVUI_CONN_TXQ - fit; /* at the very end, after all of them */
        if (fit < DEVUI_CONN_CTLBUF) {
            buf = c->txbuf;
            fit = n == 0 ? have : have / n;
            fit = fit > extra ? fit - extra : 0u;
            *size = DEVUI_CONN_CTLBUF;
        } else {
            *size = (uint32_t)fit;
        }
        waits = used > 0;
    } else
#endif
    if (used > 0 && *size < DEVUI_CONN_CTLBUF) { /* the board's own pages never wait for the cloud's queue */
        buf = c->txbuf;
        *size = DEVUI_CONN_CTLBUF;
    }
    cap = publish ? (size_t)c->params.max_tx_frame - DEVUI_HDR_SIZE /* never in pieces */
          : c->cfg.max_tx_msg < c->params.uplink_window ? c->cfg.max_tx_msg
                                                         : c->params.uplink_window;
#if DEVUI_VAULT
    cap = c->vault.on && !publish ? (cap > DEVUI_VAULT_OVERHEAD ? cap - DEVUI_VAULT_OVERHEAD : 0u) : cap;
#endif
    fit = fit < cap ? fit : cap;
    fit = fit < *size ? fit : *size;
    *room = waits ? 0u : (uint32_t)fit;
    *blocks = ready && used == 0 && !tx_held(c);
    return buf;
}

int devui_conn_contract_put(devui_conn_t *c, uint8_t frame, bool state, const uint8_t *msg, size_t len)
{
    const uint8_t flags = (uint8_t)(state ? DEVUI_F_STATE : 0u);
    int rc;
    if (c->state != DEVUI_CONN_READY || c->closing) {
        return DEVUI_ERR_STATE;
    }
    if (frame != DEVUI_CONTRACT_FRAME_DATA) {
        return tx_enqueue(c, 0, frame == DEVUI_CONTRACT_FRAME_PUBLISH ? TXQ_PUBLISH : TXQ_CONTRACT, DEVUI_SESSION_CONN, 0,
                          msg, len);
    }
    /* a DATA as the app's, in the same quota: the port's bucket when the quota is applied there */
    if (c->cfg.quota_in_port && c->cfg.quota_take != NULL && !c->cfg.quota_take(c->cfg.quota_ctx, len)) {
        return DEVUI_ERR_QUOTA;
    }
#if DEVUI_VAULT
    if (c->vault.on) {
        return vault_queue(c, flags, false, DEVUI_SESSION_CONN, 0, msg, len);
    }
#endif
    rc = check_send(c, DEVUI_SESSION_CONN, len);
    if (rc != DEVUI_OK) {
        return rc;
    }
    if (!c->cfg.quota_in_port && !devui_quota_take(&c->quota, now_ms(c), len)) {
        return DEVUI_ERR_QUOTA;
    }
    return tx_enqueue(c, flags, TXQ_SCREEN, DEVUI_SESSION_CONN, 0, msg, len);
}

/* --- downstream credit (spec §8) ---------------------------------------------------------------------------------- */

static devui_credit_t *credit_slot(devui_conn_t *c, uint16_t session, bool create)
{
    size_t i;
    devui_credit_t *free_slot = NULL;
    for (i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
        if (c->credit[i].session == session) {
            return &c->credit[i];
        }
        if (free_slot == NULL && c->credit[i].session == 0) {
            free_slot = &c->credit[i];
        }
    }
    if (create && free_slot != NULL) {
        free_slot->session = session;
        free_slot->pending = 0;
        return free_slot;
    }
    return NULL;
}

/* False when the CREDIT could not go now (something held, or DEVUI_ERR_AGAIN): it stays pending, with what more comes,
 * and goes at a later tick. */
static bool credit_flush_one(devui_conn_t *c, devui_credit_t *s)
{
    size_t used = 0;
    uint8_t v[4];
    int rc;
    if (s->pending == 0) {
        return true;
    }
    if (tx_held(c)) {
        return false;
    }
    devui_put_u32(v, s->pending);
    (void)devui_tlv_put(c->txbuf + DEVUI_HDR_SIZE, DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE, &used, DEVUI_TLV_CREDIT_BYTES,
                        v, 4);
    rc = send_built(c, DEVUI_T_CREDIT, 0, s->session, 0, used);
    if (rc == DEVUI_OK) {
        s->pending = 0;
    }
    return rc != DEVUI_ERR_AGAIN;
}

static void credit_flush_all(devui_conn_t *c)
{
    size_t i;
    bool left = false;
    for (i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
        if (c->credit[i].session != 0 && !credit_flush_one(c, &c->credit[i])) {
            left = true;
        }
    }
    if (!left) {
        c->credit_since = 0; /* else it stays: the next tick tries again */
    }
}

static void credit_add(devui_conn_t *c, uint16_t session, size_t n)
{
    /* a slot only for a session open: the DATA of one the device closed, still in flight, has no window to give back
     * to (the cloud drops it with the SESSION_CLOSE), and a slot taken for it would never be given back (B18) */
    devui_credit_t *s = credit_slot(c, session, devui_rx_session_is_open(&c->rx, session));
    if (s == NULL || n == 0) {
        return;
    }
    s->pending += (uint32_t)n;
    if (c->credit_since == 0) {
        c->credit_since = now_ms(c);
    }
    /* in batches: half the window at once, or whatever is pending after DEVUI_CREDIT_FLUSH_MS (tick) */
    if (s->pending >= c->cfg.session_window / 2u) {
        (void)credit_flush_one(c, s);
    }
}

/* --- receiving ---------------------------------------------------------------------------------------------------- */

static void params_default(devui_conn_t *c)
{
    devui_params_t *p = &c->params;
    p->owned = false;
    p->ping_interval_s = 30;
    p->pong_timeout_s = 75;
    p->backoff_ceil_ms = DEVUI_BACKOFF_CEIL_MS;
    p->reconnect_window_ms = c->backoff.window_ms;
    p->uplink_window = 16384;
    p->max_tx_frame = 4096;
    p->quota_msgs_per_s = 0;
    p->quota_bytes_per_s = 0;
    p->effective_sessions = c->cfg.max_sessions;
    p->update_advised = false;
    p->audit_burst = 0; /* no AUDIT until a HELLO_ACK says this cloud takes it (§13c) */
    p->audit_per_h = 0;
    p->notify = 0; /* nor NOTIFY (P96) */
}

/* NOTIFY_QUOTA (P96, recursos-1.md §2): burst, per hour and per day of the notices, per hour and per day of the alerts;
 * what the product does not declare comes as 0. How much of it is left is the cloud's to count (by device, across its
 * connections and restarts): the SDK only keeps whether it takes each level. */
static uint8_t notify_can(const uint8_t *quota)
{
    bool notice = devui_get_u16(quota) != 0u && devui_get_u16(quota + 2) != 0u && devui_get_u16(quota + 4) != 0u;
    bool alert = devui_get_u16(quota + 6) != 0u && devui_get_u16(quota + 8) != 0u;
    return (uint8_t)((notice ? DEVUI_NOTIFY_CAN_NOTICE : 0u) | (alert ? DEVUI_NOTIFY_CAN_ALERT : 0u));
}

/* Only the TLVs allowed in this frame type have had their sizes checked by the receiver; the others may be any size
 * and must never be read (found by the fuzzer: a PARAMS carrying a zero-length OWNED). */
static void apply_params(devui_conn_t *c, uint8_t frame_type, const uint8_t *payload, size_t len)
{
    devui_tlv_iter_t it;
    devui_tlv_t t;
    devui_params_t *p = &c->params;
    devui_tlv_iter_init(&it, payload, len);
    while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
        if (!devui_tlv_allowed(frame_type, t.type)) {
            continue;
        }
        switch (t.type) {
        case DEVUI_TLV_OWNED: p->owned = t.value[0] != 0; break;
        case DEVUI_TLV_PING_INTERVAL_S: p->ping_interval_s = devui_get_u16(t.value); break;
        case DEVUI_TLV_PONG_TIMEOUT_S: p->pong_timeout_s = devui_get_u16(t.value); break;
        case DEVUI_TLV_BACKOFF_CEIL_MS: p->backoff_ceil_ms = devui_get_u32(t.value); break;
        case DEVUI_TLV_RECONNECT_WINDOW_MS: p->reconnect_window_ms = devui_get_u32(t.value); break;
        case DEVUI_TLV_UPLINK_WINDOW: p->uplink_window = devui_get_u32(t.value); break;
        case DEVUI_TLV_MAX_TX_FRAME: p->max_tx_frame = devui_get_u16(t.value); break;
        case DEVUI_TLV_QUOTA_MSGS_PER_S: p->quota_msgs_per_s = devui_get_u16(t.value); break;
        case DEVUI_TLV_QUOTA_BYTES_PER_S: p->quota_bytes_per_s = devui_get_u32(t.value); break;
        case DEVUI_TLV_EFFECTIVE_SESSIONS: p->effective_sessions = t.value[0]; break;
        case DEVUI_TLV_UPDATE_ADVISED: p->update_advised = t.value[0] != 0; break;
        case DEVUI_TLV_AUDIT_QUOTA: /* allowed only in the HELLO_ACK (§13c) */
            p->audit_burst = devui_get_u16(t.value);
            p->audit_per_h = devui_get_u16(t.value + 2);
            break;
        case DEVUI_TLV_NOTIFY_QUOTA: p->notify = notify_can(t.value); break; /* allowed only in the HELLO_ACK (P96) */
        case DEVUI_TLV_FETCH_QUOTA: /* allowed only in the HELLO_ACK (§13o.1) */
            p->fetch_burst = devui_get_u16(t.value);
            p->fetch_per_min = devui_get_u16(t.value + 2);
            break;
        default: break; /* the receiver already checked sizes; anything else is not a parameter */
        }
    }
    if (p->max_tx_frame > DEVUI_CONN_TXBUF) {
        p->max_tx_frame = (uint16_t)DEVUI_CONN_TXBUF;
    }
    if (p->max_tx_frame < DEVUI_HDR_SIZE + 1u) {
        p->max_tx_frame = (uint16_t)(DEVUI_HDR_SIZE + 1u);
    }
    if (!p->owned) {
        p->effective_sessions = 0; /* limbo: no session (scope §6.11) */
    }
    if (p->effective_sessions > c->cfg.max_sessions) {
        p->effective_sessions = c->cfg.max_sessions;
    }
    c->rx.cfg.max_sessions = p->effective_sessions;
    devui_backoff_set_params(&c->backoff, p->backoff_ceil_ms, p->reconnect_window_ms);
    devui_quota_set(&c->quota, p->quota_msgs_per_s, p->quota_bytes_per_s);
    if (c->ev.params != NULL) {
        c->ev.params(c->ev.ctx, p);
    }
}

/* The TLV of this type, if it is allowed in the frame (so the receiver checked its size). */
static bool tlv_get_in(uint8_t frame_type, const uint8_t *payload, size_t len, uint8_t type, devui_tlv_t *out)
{
    devui_tlv_iter_t it;
    if (!devui_tlv_allowed(frame_type, type)) {
        return false;
    }
    devui_tlv_iter_init(&it, payload, len);
    while (devui_tlv_next(&it, out) == DEVUI_TLV_OK) {
        if (out->type == type) {
            return true;
        }
    }
    return false;
}

/* --- business events (F3 T2.1, spec §13c, P64) ------------------------------------------------------------------- */

#define AUDIT_UNIT 3600000u /* one event in the bucket's units: per ms, the bucket gains audit_per_h of them */

/* One event of the bucket of AUDIT_QUOTA: true, and spent, when it holds one. The bucket starts full (the burst) for
 * each new quota, and is kept across connections to the same cloud, so a reconnection does not fill it. */
static bool audit_take(devui_conn_t *c, uint64_t now)
{
    uint64_t cap = (uint64_t)c->params.audit_burst * AUDIT_UNIT;
    if (c->audit_burst != c->params.audit_burst || c->audit_per_h != c->params.audit_per_h) {
        c->audit_burst = c->params.audit_burst;
        c->audit_per_h = c->params.audit_per_h;
        c->audit_tokens = cap;
        c->audit_last = now;
    } else if (now > c->audit_last) {
        uint64_t add = (now - c->audit_last) * c->audit_per_h; /* below 2^63 for 4,000 years of uptime */
        c->audit_tokens = add >= cap - c->audit_tokens ? cap : c->audit_tokens + add;
        c->audit_last = now;
    }
    if (c->audit_tokens < AUDIT_UNIT) {
        return false;
    }
    c->audit_tokens -= AUDIT_UNIT;
    return true;
}

int devui_conn_audit(devui_conn_t *c, const char *text, size_t len, uint64_t device_ms)
{
    uint8_t *p = c->txbuf + DEVUI_HDR_SIZE;
    size_t cap = DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE, used = 0;
    uint8_t ms[8];
    if (text == NULL || !devui_audit_text_ok((const uint8_t *)text, len)) {
        return DEVUI_ERR_INVALID;
    }
    if (c->state != DEVUI_CONN_READY || c->closing || !c->params.owned) {
        return DEVUI_ERR_STATE; /* offline, closing, or in the limbo, where an event has no page (§13c) */
    }
    if (c->params.audit_burst == 0u || c->params.audit_per_h == 0u) {
        return DEVUI_ERR_UNSUPPORTED;
    }
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_AUDIT_TEXT, text, (uint16_t)len);
    if (device_ms != 0u) {
        devui_put_u64(ms, device_ms);
        (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_AUDIT_DEVICE_MS, ms, 8);
    }
    if (DEVUI_HDR_SIZE + used > c->params.max_tx_frame) {
        return DEVUI_ERR_TOO_LARGE; /* a cloud whose MAX_TX_FRAME is below the event: none does, by default 4,096 */
    }
    if (c->ctlq_len + 2u + DEVUI_HDR_SIZE + used > DEVUI_CONN_CTLQ) {
        /* the transport holds frames, and the event would not fit behind them: a control frame that does not fit
         * ends the connection (ctlq_keep), so the event waits for the app to try again instead (the ESP8266's
         * backlog is 160 B) */
        return DEVUI_ERR_QUEUE_FULL;
    }
    if (!audit_take(c, now_ms(c))) {
        return DEVUI_ERR_QUOTA;
    }
    return send_ctl(c, DEVUI_T_AUDIT, 0, DEVUI_SESSION_CONN, ++c->tx_id, used);
}

/* --- the notices and the alerts to the phones (recursos-1.md §2, P96) ------------------------------------------------- */

int devui_conn_notify(devui_conn_t *c, const char *text, size_t len, uint8_t kind, uint8_t level, const char *route,
                      size_t route_len)
{
    uint8_t *p = c->txbuf + DEVUI_HDR_SIZE;
    size_t cap = DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE, used = 0;
    bool slash = false;
    int rc;
    if (level > DEVUI_NOTIFY_LEVEL_ALERT) {
        return DEVUI_ERR_INVALID;
    }
    if (!c->cfg.vault && (!devui_line_ok((const uint8_t *)text, len, DEVUI_NOTIFY_TEXT_MAX, NULL) ||
                          (route_len != 0u && !devui_route_app_ok((const uint8_t *)route, route_len, &slash)))) {
        return DEVUI_ERR_INVALID;
    }
    if (c->state != DEVUI_CONN_READY || c->closing || !c->params.owned) {
        return DEVUI_ERR_STATE;
    }
    if ((c->params.notify & (level == DEVUI_NOTIFY_LEVEL_ALERT ? DEVUI_NOTIFY_CAN_ALERT : DEVUI_NOTIFY_CAN_NOTICE)) ==
        0u) {
        return DEVUI_ERR_UNSUPPORTED;
    }
    if (now_ms(c) / 1000u < c->notify_until[level]) {
        return DEVUI_ERR_QUOTA;
    }
    if (tx_held(c)) {
        return DEVUI_ERR_QUEUE_FULL; /* never into the backlog, where a long text and route do not fit (the ESP8266's) */
    }
    if (!c->cfg.vault) {
        (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_NOTIFY_TEXT, text, (uint16_t)len);
    }
    (void)put_u8(p, cap, &used, DEVUI_TLV_NOTIFY_KIND, kind);
    if (level != DEVUI_NOTIFY_LEVEL_NOTICE) {
        (void)put_u8(p, cap, &used, DEVUI_TLV_NOTIFY_LEVEL, level);
    }
    if (!c->cfg.vault && route_len != 0u) {
        uint8_t *t = p + used;
        if (devui_tlv_put(p, cap - 1u, &used, DEVUI_TLV_NOTIFY_ROUTE, route, (uint16_t)route_len) && slash) {
            memmove(t + 4, t + 3, route_len);
            t[3] = '/';
            devui_put_u16(t + 1, (uint16_t)(route_len + 1u));
            used++;
        }
    }
    if (DEVUI_HDR_SIZE + used > c->params.max_tx_frame) {
        return DEVUI_ERR_TOO_LARGE; /* 398 B at most: a cloud whose MAX_TX_FRAME is below it, which none is */
    }
    rc = send_built(c, DEVUI_T_NOTIFY, 0, DEVUI_SESSION_CONN, c->tx_id + 1u, used);
    if (rc == DEVUI_ERR_AGAIN) {
        return DEVUI_ERR_QUEUE_FULL; /* nothing went, and the id is not spent */
    }
    c->tx_id++;
    c->notify_ids[level][2] = c->notify_ids[level][1];
    c->notify_ids[level][1] = c->notify_ids[level][0];
    c->notify_ids[level][0] = (uint16_t)c->tx_id;
    return rc;
}

/* A PHONE_EVENT (§4): the receiver required the kind and checked the sizes and the reference's bytes. */
static void phone_on_frame(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_conn_phone_t e;
    devui_tlv_t t;
    if ((c->cfg.options & DEVUI_OPT_PHONE) == 0u || c->cfg.proto_1_0 || !c->params.owned || c->ev.phone == NULL) {
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("PHONE_EVENT dropped: not asked for, or no owner"));
        return;
    }
    memset(&e, 0, sizeof e);
    if (tlv_get_in(DEVUI_T_PHONE_EVENT, payload, len, DEVUI_TLV_PHONE_KIND, &t)) {
        e.kind = t.value[0];
    }
    if (tlv_get_in(DEVUI_T_PHONE_EVENT, payload, len, DEVUI_TLV_PHONE_REF, &t)) {
        memcpy(e.ref, t.value, t.len); /* 1 to 16 B, and the NUL of the memset */
    }
    if (tlv_get_in(DEVUI_T_PHONE_EVENT, payload, len, DEVUI_TLV_PHONE_AT_MS, &t)) {
        e.at_ms = devui_get_u64(t.value);
    }
    if (tlv_get_in(DEVUI_T_PHONE_EVENT, payload, len, DEVUI_TLV_USER_PSEUDONYM, &t)) {
        e.user = t.value;
    }
    c->ev.phone(c->ev.ctx, &e);
}

/* The 4429 of a NOTIFY: its level waits what the cloud says, and the other one goes on (an alert never waits for the
 * notices' limit). retry: RETRY_AFTER_MS as it came, for the limits of a day are longer than §6.9's ceiling. */
static void notify_refused(devui_conn_t *c, uint32_t id, uint32_t retry)
{
    uint16_t low = (uint16_t)id;
    size_t i;
    if (retry == 0u) {
        retry = DEVUI_NOTIFY_WAIT_MS;
    } else if (retry > DEVUI_NOTIFY_WAIT_MAX_MS) {
        retry = DEVUI_NOTIFY_WAIT_MAX_MS;
    }
    for (i = 0; i < 2u; i++) {
        const uint16_t *ids = c->notify_ids[i];
        if (low != 0u && (ids[0] == low || ids[1] == low || ids[2] == low)) {
            c->notify_until[i] = (uint32_t)((now_ms(c) + retry + 999u) / 1000u);
        }
    }
}

/* --- the firmware update (P87, spec §13m): what devui_ota sends ----------------------------------------------------- */

static bool fw_on(const devui_conn_t *c)
{
    return c->cfg.fw != NULL && !c->cfg.proto_1_0;
}

int devui_conn_fw_status(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    if (c->state != DEVUI_CONN_READY || c->closing) {
        return DEVUI_ERR_STATE;
    }
    if (len > DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE || DEVUI_HDR_SIZE + len > c->params.max_tx_frame) {
        return DEVUI_ERR_TOO_LARGE; /* 176 B at most (§13m.3): never */
    }
    if (c->ctlq_len + 2u + DEVUI_HDR_SIZE + len > DEVUI_CONN_CTLQ) {
        return DEVUI_ERR_QUEUE_FULL; /* as an AUDIT: a control frame that does not fit the backlog would end it */
    }
    /* one message in the quota per second (§13m.3): what the SDK sends without the app asking, in the same bucket as
     * the app's DATA (the port's, when the quota is applied there) */
    if (c->cfg.quota_in_port && c->cfg.quota_take != NULL ? !c->cfg.quota_take(c->cfg.quota_ctx, len)
                                                          : !devui_quota_take(&c->quota, now_ms(c), len)) {
        return DEVUI_ERR_QUOTA;
    }
    memcpy(c->txbuf + DEVUI_HDR_SIZE, payload, len);
    return send_ctl(c, DEVUI_T_FW_STATUS, 0, DEVUI_SESSION_CONN, ++c->tx_id, len);
}

int devui_conn_fw_want(devui_conn_t *c, uint32_t release, uint32_t offset, uint32_t credit)
{
    uint8_t *p = c->txbuf + DEVUI_HDR_SIZE;
    size_t used = 0, cap = DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE;
    if (c->state != DEVUI_CONN_READY || c->closing) {
        return DEVUI_ERR_STATE;
    }
    if (c->ctlq_len + 2u + DEVUI_HDR_SIZE + 21u > DEVUI_CONN_CTLQ) {
        return DEVUI_ERR_QUEUE_FULL;
    }
    /* the three, as devui_fw_want_payload (devui_fw.c, which only devui_ota builds) */
    (void)(put_u32(p, cap, &used, DEVUI_TLV_FW_RELEASE, release) && put_u32(p, cap, &used, DEVUI_TLV_OFFSET, offset) &&
           put_u32(p, cap, &used, DEVUI_TLV_CREDIT_BYTES, credit));
    devui_rx_fw_want(&c->rx, release, offset, credit); /* the window opens before the request leaves (§13m.4) */
    return send_ctl(c, DEVUI_T_FW_WANT, 0, DEVUI_SESSION_CONN, ++c->tx_id, used);
}

void devui_conn_fw_close(devui_conn_t *c)
{
    devui_rx_fw_close(&c->rx);
}

void devui_conn_fw_drop(devui_conn_t *c)
{
    if (c->state != DEVUI_CONN_READY || c->closing) {
        return;
    }
    c->closing = true; /* close once; the port reports the close */
    c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_NORMAL);
}

/* --- the firmware closes a session (F3 B18, decision B9 of 27/10) ----------------------------------------------- */

int devui_conn_session_close(devui_conn_t *c, uint16_t session, uint16_t reason)
{
    size_t used = 0;
    uint8_t v[2];
    devui_credit_t *s;
    int rc;
    if (session == DEVUI_SESSION_CONN || session > DEVUI_SESSION_CLOUD_MAX ||
        (reason != 0u && (reason < DEVUI_CODE_NORMAL || reason > 4999u))) {
        return DEVUI_ERR_INVALID; /* a code of the single registry (spec §11), or none */
    }
    if (c->state != DEVUI_CONN_READY || c->closing) {
        return DEVUI_ERR_STATE;
    }
    if (!devui_rx_session_is_open(&c->rx, session)) {
        return DEVUI_ERR_NOT_OPEN;
    }
    if (reason != 0u) {
        devui_put_u16(v, reason);
        (void)devui_tlv_put(c->txbuf + DEVUI_HDR_SIZE, DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE, &used, DEVUI_TLV_REASON, v,
                            2);
    }
    if (c->ctlq_len + 2u + DEVUI_HDR_SIZE + used > DEVUI_CONN_CTLQ) {
        return DEVUI_ERR_QUEUE_FULL; /* as devui_conn_audit: a control frame that does not fit ends the connection */
    }
    rc = send_ctl(c, DEVUI_T_SESSION_CLOSE, 0, session, ++c->tx_id, used);
    contract_closed(c, session);
    /* closed here whatever the transport said: a failed transport ends the connection, and every session with it */
    devui_rx_close_session(&c->rx, session);
#if DEVUI_VAULT
    (void)devui_vault_session_close(&c->vault, session); /* no event: the app asked */
#endif
    s = credit_slot(c, session, false);
    if (s != NULL) {
        s->session = 0;
        s->pending = 0;
    }
    return rc;
}

#ifdef DEVUI_DIRECT
/* --- the direct channel's negotiation (spec §13p, P90) ---------------------------------------------------------- */

int devui_conn_rtc(devui_conn_t *c, uint16_t session, const uint8_t *tlvs, size_t len)
{
    size_t chunk = (size_t)c->params.max_tx_frame - DEVUI_HDR_SIZE, off = 0;
    uint32_t id;
    int rc = DEVUI_OK;
    if (c->state != DEVUI_CONN_READY || c->closing || !devui_rx_session_is_open(&c->rx, session)) {
        return DEVUI_ERR_STATE;
    }
    if (len == 0u || len > DEVUI_RTC_PAYLOAD_MAX) {
        return DEVUI_ERR_TOO_LARGE;
    }
    chunk = chunk > DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE ? DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE : chunk;
    id = ++c->tx_id;
    while (off < len && rc == DEVUI_OK) {
        size_t n = len - off < chunk ? len - off : chunk;
        memcpy(c->txbuf + DEVUI_HDR_SIZE, tlvs + off, n);
        off += n;
        rc = send_ctl(c, DEVUI_T_RTC, off < len ? DEVUI_F_MORE : 0u, session, id, n);
    }
    return rc;
}
#endif

/* --- the call of another device (F3 B18 stage 4, spec §13f, P73) ------------------------------------------------- */

/* Ends a call: its slot is freed first, so the callback may make another. */
static void call_end(devui_call_slot_t *s, const devui_conn_call_result_t *r)
{
    devui_conn_call_cb_t cb = s->cb;
    void *ctx = s->ctx;
    memset(s, 0, sizeof *s);
    if (cb != NULL) {
        cb(ctx, r);
    }
}

static void call_end_status(devui_call_slot_t *s, uint8_t status)
{
    devui_conn_call_result_t r;
    memset(&r, 0, sizeof r);
    r.status = status;
    call_end(s, &r);
}

/* The first piece of the CALL of slot left with this id: its wait starts. */
static void call_sent(devui_conn_t *c, uint32_t slot, uint32_t id)
{
    devui_call_slot_t *s;
    if (slot >= DEVUI_CALL_MAX || !c->calls[slot].used) {
        return;
    }
    s = &c->calls[slot];
    s->sent = true;
    s->id = id;
    s->deadline = now_ms(c) + s->timeout_ms + DEVUI_CALL_GRACE_MS;
}

static devui_call_slot_t *call_by_id(devui_conn_t *c, uint32_t id)
{
    size_t i;
    for (i = 0; i < DEVUI_CALL_MAX; i++) {
        if (c->calls[i].used && c->calls[i].sent && c->calls[i].id == id) {
            return &c->calls[i];
        }
    }
    return NULL;
}

/* A CALL_REPLY the receiver let down (CALL_ID and CALL_RESULT in it, spec §13f.1): to the call it names; one of a call
 * no longer waited (it timed out here, or of nothing) is logged and dropped, never an ERROR. */
static void call_reply(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_tlv_t t;
    devui_conn_call_result_t r;
    devui_call_slot_t *s;
    uint32_t id = tlv_get_in(DEVUI_T_CALL_REPLY, payload, len, DEVUI_TLV_CALL_ID, &t) ? devui_get_u32(t.value) : 0u;
    s = call_by_id(c, id);
    if (s == NULL) {
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("CALL_REPLY of a call not waited for: dropped"));
        return;
    }
    memset(&r, 0, sizeof r);
    r.result = (uint8_t)(tlv_get_in(DEVUI_T_CALL_REPLY, payload, len, DEVUI_TLV_CALL_RESULT, &t) ? t.value[0] : 0u);
    r.status = (uint8_t)(r.result <= DEVUI_CALL_RESULT_TOO_LARGE ? r.result : DEVUI_CALL_STATUS_ERROR);
    if (tlv_get_in(DEVUI_T_CALL_REPLY, payload, len, DEVUI_TLV_CALL_FLAGS, &t)) {
        r.text = (t.value[0] & DEVUI_F_TEXT) != 0;
    }
    if (r.result == DEVUI_CALL_RESULT_OK && tlv_get_in(DEVUI_T_CALL_REPLY, payload, len, DEVUI_TLV_CALL_DATA, &t)) {
        r.data = t.value;
        r.len = t.len;
    }
    if (tlv_get_in(DEVUI_T_CALL_REPLY, payload, len, DEVUI_TLV_RETRY_AFTER_MS, &t)) {
        r.retry_after_ms = devui_get_u32(t.value);
    }
    if (r.result != DEVUI_CALL_RESULT_OK) {
        r.text = false;
    }
    call_end(s, &r);
}

/* An ERROR of the cloud with the id of a CALL (a wire defect; the cloud answers a good one only with CALL_REPLY). */
static void call_refused(devui_conn_t *c, uint32_t id, uint16_t code, uint32_t retry)
{
    devui_conn_call_result_t r;
    devui_call_slot_t *s = call_by_id(c, id);
    if (s == NULL) {
        return;
    }
    memset(&r, 0, sizeof r);
    r.status = DEVUI_CALL_STATUS_ERROR;
    r.error_code = code;
    r.retry_after_ms = retry;
    call_end(s, &r);
}

/* The calls whose CALL_REPLY did not come in their timeout and the grace: sem_resposta (the callee may have acted). */
static void calls_tick(devui_conn_t *c, uint64_t now)
{
    size_t i;
    for (i = 0; i < DEVUI_CALL_MAX; i++) {
        if (c->calls[i].used && c->calls[i].sent && now >= c->calls[i].deadline) {
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("call: no CALL_REPLY in time (sem_resposta)"));
            call_end_status(&c->calls[i], DEVUI_CALL_RESULT_NO_REPLY);
        }
    }
}

/* The connection ended: a call whose CALL left gets sem_resposta, one still in the queue was never sent. A callback
 * that calls again meanwhile is refused (devui_conn_on_closed runs this still READY): its CALL would go to the
 * transport that closed, and its slot would wait into the next connection, whose ids start again. */
static void calls_end(devui_conn_t *c)
{
    size_t i;
    bool was = c->calls_ending;
    c->calls_ending = true;
    for (i = 0; i < DEVUI_CALL_MAX; i++) {
        if (c->calls[i].used) {
            call_end_status(&c->calls[i],
                            (uint8_t)(c->calls[i].sent ? DEVUI_CALL_RESULT_NO_REPLY : DEVUI_CALL_STATUS_NOT_SENT));
        }
    }
    c->calls_ending = was;
}

int devui_conn_call(devui_conn_t *c, const char *alias, size_t alias_len, const uint8_t *data, size_t len,
                    uint32_t timeout_ms, devui_conn_call_cb_t cb, void *ctx)
{
    uint8_t head[3 + DEVUI_CALL_ALIAS_MAX + 7 + 3];
    size_t used = 0, i, slot = DEVUI_CALL_MAX, total;
    uint8_t *p;
    int rc;

    if (alias == NULL || !devui_call_alias_ok((const uint8_t *)alias, alias_len) || (data == NULL && len > 0)) {
        return DEVUI_ERR_INVALID;
    }
    if (len > DEVUI_CALL_DATA_MAX) {
        return DEVUI_ERR_TOO_LARGE;
    }
    if (c->state != DEVUI_CONN_READY || c->calls_ending) {
        return DEVUI_ERR_STATE;
    }
    if (timeout_ms == 0u || timeout_ms > DEVUI_CALL_TIMEOUT_MAX_MS) {
        timeout_ms = DEVUI_CALL_TIMEOUT_MAX_MS;
    }
    /* the TLVs before the data: the alias and the timeout; then the CALL_DATA's own header */
    (void)devui_tlv_put(head, sizeof head, &used, DEVUI_TLV_CALL_ALIAS, alias, (uint16_t)alias_len);
    (void)put_u32(head, sizeof head, &used, DEVUI_TLV_CALL_TIMEOUT_MS, timeout_ms);
    head[used] = DEVUI_TLV_CALL_DATA;
    devui_put_u16(head + used + 1, (uint16_t)len);
    used += 3;
    total = used + len;
    if (total + DEVUI_CONN_TXQ_HDR > DEVUI_CONN_TXQ) {
        return DEVUI_ERR_TOO_LARGE; /* never fits the queue, however empty */
    }
    for (i = 0; i < DEVUI_CALL_MAX; i++) {
        if (!c->calls[i].used) {
            slot = i;
            break;
        }
    }
    if (slot == DEVUI_CALL_MAX) {
        return DEVUI_ERR_CALLS;
    }
    if (c->txq_len + DEVUI_CONN_TXQ_HDR + total > DEVUI_CONN_TXQ) {
        c->txq_refused = true;
        return DEVUI_ERR_QUEUE_FULL;
    }
    if (!c->cfg.quota_in_port && !devui_quota_take(&c->quota, now_ms(c), len)) {
        return DEVUI_ERR_QUOTA;
    }
    /* built in the queue's free room, where its item would start: sent from there at once, or kept there with no copy
     * (tx_enqueue) */
    c->calls[slot].used = true;
    c->calls[slot].sent = false;
    c->calls[slot].timeout_ms = (uint16_t)timeout_ms;
    c->calls[slot].cb = cb;
    c->calls[slot].ctx = ctx;
    p = c->txq + c->txq_len + DEVUI_CONN_TXQ_HDR;
    memcpy(p, head, used);
    if (len > 0) {
        memcpy(p + used, data, len);
    }
    rc = tx_enqueue(c, 0, TXQ_CALL, DEVUI_SESSION_CONN, (uint32_t)slot, p, total);
    if (rc != DEVUI_OK) {
        memset(&c->calls[slot], 0, sizeof c->calls[slot]); /* the transport failed: the connection ends; no callback */
    }
    return rc;
}

/* --- the simple database (P82, spec §13k; T17.3 of the database's list) -------------------------------------------- */

/* The writer of devui_db_compose: out NULL measures; pos past cap marks the overflow. */
typedef struct {
    char *out;
    size_t cap;
    size_t pos;
} db_w_t;

static void db_put(db_w_t *w, const char *s, size_t n)
{
    if (w->out != NULL && n > 0 && w->pos + n <= w->cap) {
        memcpy(w->out + w->pos, s, n);
    }
    w->pos += n;
}

static void db_puts(db_w_t *w, const char *s)
{
    db_put(w, s, strlen(s));
}

/* an op ([a-z_]{1,16}) or a table ([a-z][a-z0-9_]{0,31}) */
static bool db_name_ok(const char *s, size_t max, bool table)
{
    size_t i, n;
    if (s == NULL) {
        return false;
    }
    n = strlen(s);
    if (n == 0 || n > max || (table && !(s[0] >= 'a' && s[0] <= 'z'))) {
        return false;
    }
    for (i = 0; i < n; i++) {
        char ch = s[i];
        if (!((ch >= 'a' && ch <= 'z') || ch == '_' || (table && ch >= '0' && ch <= '9'))) {
            return false;
        }
    }
    return true;
}

static bool db_hex_ok(const char *s, size_t len)
{
    size_t i;
    if (s == NULL || strlen(s) != len) {
        return false;
    }
    for (i = 0; i < len; i++) {
        char ch = s[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) {
            return false;
        }
    }
    return true;
}

static bool db_blank(char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

/* The members the SDK writes itself (§13k.4): a query that names one at its first level would take its place. */
static bool db_key_free(const char *k, size_t n)
{
    static const char *const taken[] = {"op", "table", "scope", "id", "record", "set", "op_id"};
    size_t i;
    for (i = 0; i < sizeof taken / sizeof taken[0]; i++) {
        if (strlen(taken[i]) == n && memcmp(taken[i], k, n) == 0) {
            return false;
        }
    }
    return true;
}

#define DB_DEPTH_MAX 32u /* nesting of the app's JSON the reader follows; the language of §13k.4 needs far less */

/* A JSON object's text (review of 10/11): from its '{' (blanks before it cut, *from) to the '}' that closes it (*n
 * bytes), following strings, their escapes and the nesting of objects and arrays, with only blanks after it, so the
 * app's text never closes the request's object early and adds members of its own. query: its keys of the first level
 * must not be the SDK's (db_key_free), nor have an escape (one could spell any of them). The rest of the JSON (its
 * numbers, its literals) is the cloud's to check. */
static bool db_object(const char *s, size_t *from, size_t *n, bool query)
{
    size_t i = 0, len, depth = 0, key_at = 0;
    uint32_t objects = 0; /* bit d: the level d + 1 is an object (an array otherwise) */
    bool in_str = false, esc = false, key_next = false, in_key = false;
    if (s == NULL) {
        return false;
    }
    len = strlen(s);
    while (i < len && db_blank(s[i])) {
        i++;
    }
    if (i >= len || s[i] != '{') {
        return false;
    }
    *from = i;
    for (; i < len; i++) {
        char ch = s[i];
        if (in_str) {
            if (esc) {
                esc = false;
            } else if (ch == '\\') {
                if (in_key) {
                    return false;
                }
                esc = true;
            } else if (ch == '"') {
                in_str = false;
                if (in_key && !db_key_free(s + key_at, i - key_at)) {
                    return false;
                }
                in_key = false;
            } else if ((unsigned char)ch < 0x20u) {
                return false; /* a control character is never inside a JSON string */
            }
            continue;
        }
        if (ch == '"') {
            in_str = true;
            in_key = query && key_next && depth == 1;
            key_at = i + 1;
            key_next = false;
        } else if (ch == '{' || ch == '[') {
            if (depth >= DB_DEPTH_MAX) {
                return false;
            }
            objects = ch == '{' ? objects | (1u << depth) : objects & ~(1u << depth);
            depth++;
            key_next = ch == '{';
        } else if (ch == '}' || ch == ']') {
            if (depth == 0 || ((objects >> (depth - 1)) & 1u) != (ch == '}' ? 1u : 0u)) {
                return false; /* a close of the other kind */
            }
            depth--;
            key_next = false;
            if (depth == 0) {
                break;
            }
        } else if (ch == ',') {
            key_next = depth >= 1 && ((objects >> (depth - 1)) & 1u) != 0;
        } else if (!db_blank(ch)) {
            key_next = false;
        }
    }
    if (depth != 0 || i >= len) {
        return false; /* never closed */
    }
    *n = i - *from + 1u;
    for (i++; i < len; i++) {
        if (!db_blank(s[i])) {
            return false; /* text after the object */
        }
    }
    return true;
}

int devui_db_compose(char *out, size_t cap, const devui_db_req_t *q)
{
    db_w_t w;
    size_t vfrom = 0, vn = 0, mfrom = 0, mn = 0;
    if (q == NULL || (q->scope != DEVUI_DB_DEVICE && q->scope != DEVUI_DB_ACCOUNT) ||
        !db_name_ok(q->op, DEVUI_DB_OP_MAX, false) || !db_name_ok(q->table, DEVUI_DB_TABLE_MAX, true) ||
        (q->id != NULL && !db_hex_ok(q->id, DEVUI_DB_ID_LEN)) || ((q->key == NULL) != (q->value == NULL)) ||
        (q->key != NULL && strcmp(q->key, "record") != 0 && strcmp(q->key, "set") != 0) ||
        (q->value != NULL && !db_object(q->value, &vfrom, &vn, false)) ||
        (q->more != NULL && !db_object(q->more, &mfrom, &mn, true))) {
        return DEVUI_ERR_INVALID;
    }
    w.out = out;
    w.cap = cap;
    w.pos = 0;
    db_puts(&w, "{\"op\":\"");
    db_puts(&w, q->op);
    db_puts(&w, "\",\"table\":\"");
    db_puts(&w, q->table);
    db_puts(&w, q->scope == DEVUI_DB_ACCOUNT ? "\",\"scope\":\"account\"" : "\",\"scope\":\"device\"");
    if (q->id != NULL) {
        db_puts(&w, ",\"id\":\"");
        db_puts(&w, q->id);
        db_puts(&w, "\"");
    }
    if (q->key != NULL) {
        db_puts(&w, ",\"");
        db_puts(&w, q->key);
        db_puts(&w, "\":");
        db_put(&w, q->value + vfrom, vn);
    }
    if (q->more != NULL) {
        /* its members, between its braces, with the blanks around them cut */
        const char *m = q->more + mfrom + 1;
        size_t n = mn - 2u;
        while (n > 0 && db_blank(m[0])) {
            m++;
            n--;
        }
        while (n > 0 && db_blank(m[n - 1u])) {
            n--;
        }
        if (n > 0) {
            db_puts(&w, ",");
            db_put(&w, m, n);
        }
    }
    db_puts(&w, "}");
    if (w.pos > DEVUI_DB_QUERY_MAX || (out != NULL && w.pos > cap)) {
        return DEVUI_ERR_TOO_LARGE;
    }
    return (int)w.pos;
}

/* Ends a request: its slot is freed first, so the callback may make another. */
static void db_end_one(devui_db_slot_t *s, const devui_conn_db_result_t *r)
{
    devui_conn_db_cb_t cb = s->cb;
    void *ctx = s->ctx;
    memset(s, 0, sizeof *s);
    if (cb != NULL) {
        cb(ctx, r);
    }
}

/* The first piece of the DB of slot left with this id: its wait starts. */
static void db_sent(devui_conn_t *c, uint32_t slot, uint32_t id)
{
    devui_db_slot_t *s;
    if (slot >= DEVUI_DB_MAX || !c->db[slot].used) {
        return;
    }
    s = &c->db[slot];
    s->sent = true;
    s->id = id;
    s->deadline = now_ms(c) + DEVUI_DB_WAIT_MS;
}

static devui_db_slot_t *db_by_id(devui_conn_t *c, uint32_t id)
{
    size_t i;
    for (i = 0; i < DEVUI_DB_MAX && id != 0u; i++) { /* 0: a slot that only waits (devui_conn_db_wait) */
        if (c->db[i].used && c->db[i].sent && c->db[i].id == id) {
            return &c->db[i];
        }
    }
    return NULL;
}

static int db_free_slot(const devui_conn_t *c)
{
    int i;
    for (i = 0; i < (int)DEVUI_DB_MAX; i++) {
        if (!c->db[i].used) {
            return i;
        }
    }
    return -1;
}

/* The queue's room (and its stored copy): its head, the format's version and the owner's generation the records were
 * made in (u32), then each record: its JSON's length (u16), its op_id, its callback and its context, then the JSON. */
#define DBQ_VERSION 2u
#define DBQ_RECS(c) ((c)->dbq + DEVUI_DB_QUEUE_HEAD)

static size_t dbq_rec_len(const uint8_t *r)
{
    return DEVUI_DB_REC_HDR + devui_get_u16(r);
}

/* A record's JSON the send queue takes with its op_id, as dbq_add requires (a record kept by a build of other limits
 * may not be one). */
static bool dbq_json_fits(size_t n)
{
    return n + DEVUI_DB_OP_ID_EXTRA <= DEVUI_DB_QUERY_MAX &&
           DEVUI_CONN_TXQ_HDR + 3u + n + DEVUI_DB_OP_ID_EXTRA <= DEVUI_CONN_TXQ;
}

/* The copy in the storage, the whole queue at once; DEVUI_OK also with no storage asked for. */
static int dbq_save(devui_conn_t *c)
{
    if (!c->dbq_persist || c->hal.storage.store == NULL) {
        return DEVUI_OK;
    }
    c->dbq[0] = DBQ_VERSION;
    devui_put_u32(c->dbq + 1, c->dbq_gen);
    if (c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_DB_QUEUE_KEY, c->dbq, DEVUI_DB_QUEUE_HEAD + c->dbq_len) !=
        DEVUI_OK) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("db queue: the storage did not keep it"));
        return DEVUI_ERR;
    }
    return DEVUI_OK;
}

/* The head's record leaves the queue (an answer that ends it, or the queue going off). */
static void dbq_pop(devui_conn_t *c)
{
    uint8_t *r = DBQ_RECS(c);
    size_t n = dbq_rec_len(r);
    memmove(r, r + n, c->dbq_len - n);
    c->dbq_len -= n;
    c->dbq_n--;
    c->dbq_busy = false;
    c->dbq_at = 0;
    (void)dbq_save(c); /* a copy that kept the record is sent again after a restart: the op_id keeps it once */
}

/* The head's op_id into the result, and its callback and context. */
static void dbq_head(const devui_conn_t *c, devui_conn_db_result_t *out, devui_conn_db_cb_t *cb, void **ctx)
{
    const uint8_t *r = c->dbq + DEVUI_DB_QUEUE_HEAD;
    out->queued = true;
    memcpy(out->op_id, r + 2, DEVUI_DB_OP_ID_LEN);
    out->op_id[DEVUI_DB_OP_ID_LEN] = '\0';
    memcpy(cb, r + 2 + DEVUI_DB_OP_ID_LEN, sizeof *cb);
    memcpy(ctx, r + 2 + DEVUI_DB_OP_ID_LEN + sizeof *cb, sizeof *ctx);
}

/* Empties the queue: each record's callback with status, in order, and the stored copy written once (review of 10/11).
 * head_answer: the head in flight becomes an ordinary request, whose answer still comes (the queue going off); else
 * its answer is dropped (a change of owner: it was the old owner's). Meanwhile the queue takes nothing (dbq_ending). */
static void dbq_clear(devui_conn_t *c, uint8_t status, bool head_answer)
{
    bool keep = c->dbq_persist;
    size_t i;
    c->dbq_ending = true;
    c->dbq_persist = false; /* one write, at the end */
    for (i = 0; i < DEVUI_DB_MAX; i++) {
        if (c->db[i].used && c->db[i].queued) {
            if (head_answer && c->dbq_n > 0) {
                devui_conn_db_result_t r;
                memset(&r, 0, sizeof r);
                dbq_head(c, &r, &c->db[i].cb, &c->db[i].ctx);
                c->db[i].queued = false;
                dbq_pop(c);
            } else {
                memset(&c->db[i], 0, sizeof c->db[i]); /* its answer, if it comes, is of nothing waited */
            }
        }
    }
    c->dbq_busy = false;
    while (c->dbq_n > 0) {
        devui_conn_db_result_t r;
        devui_conn_db_cb_t cb;
        void *ctx;
        memset(&r, 0, sizeof r);
        r.status = status;
        dbq_head(c, &r, &cb, &ctx);
        dbq_pop(c);
        if (cb != NULL) {
            cb(ctx, &r);
        }
    }
    c->dbq_persist = keep;
    (void)dbq_save(c);
    c->dbq_ending = false;
}

/* Decision 8 of P82: the device's records go with a change of owner. The queue belongs to the generation of the
 * ownership it was filled in (OWNER_GEN, §13b.1): a new one (a new owner, or the limbo) empties it, each record told
 * proibido, nothing sent to the new owner. */
static void dbq_owner_check(devui_conn_t *c)
{
    if (!c->dbq_on || c->dbq_ending || c->dbq_gen == c->owner_gen) {
        return;
    }
    if (c->dbq_n > 0) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("db queue: the owner changed: its records are dropped (decision 8)"));
    }
    c->dbq_gen = c->owner_gen;
    dbq_clear(c, DEVUI_DB_RESULT_FORBIDDEN, false);
}

/* The head goes when the connection is ready, a slot is free and its wait ended: one in flight at a time, so the
 * records reach the cloud in their order. Its JSON gets the op_id before its last '}'. */
static void dbq_pump(devui_conn_t *c)
{
    uint8_t *r, *p;
    size_t json, wire, total, used = 0;
    int slot;
    dbq_owner_check(c);
    if (!c->dbq_on || c->dbq_ending || c->dbq_busy || c->dbq_n == 0 || c->state != DEVUI_CONN_READY || c->db_ending ||
        c->closing || (c->dbq_at != 0 && now_ms(c) < c->dbq_at)) {
        return;
    }
    slot = db_free_slot(c);
    if (slot < 0) {
        return; /* a slot frees with an answer, and the pump runs again then */
    }
    r = DBQ_RECS(c);
    json = devui_get_u16(r);
    wire = json + (c->dbq_no_op_id ? 0u : DEVUI_DB_OP_ID_EXTRA);
    total = 3u + wire;
    if (c->txq_len + DEVUI_CONN_TXQ_HDR + total > DEVUI_CONN_TXQ) {
        return; /* the send queue is full now: at the next tick (dbq_add and dbq_load made sure it ever fits) */
    }
    p = c->txq + c->txq_len + DEVUI_CONN_TXQ_HDR;
    p[used] = DEVUI_TLV_DB_QUERY;
    devui_put_u16(p + used + 1, (uint16_t)wire);
    used += 3;
    memcpy(p + used, r + DEVUI_DB_REC_HDR, json - 1u); /* all but its last '}' */
    used += json - 1u;
    if (!c->dbq_no_op_id) {
        static const char k[] = ",\"op_id\":\"";
        memcpy(p + used, k, sizeof k - 1u);
        used += sizeof k - 1u;
        memcpy(p + used, r + 2, DEVUI_DB_OP_ID_LEN);
        used += DEVUI_DB_OP_ID_LEN;
        p[used++] = '"';
    }
    p[used] = '}';
    c->db[slot].used = true;
    c->db[slot].queued = true;
    c->dbq_busy = true;
    if (tx_enqueue(c, 0, TXQ_DB, DEVUI_SESSION_CONN, (uint32_t)slot, p, total) != DEVUI_OK) {
        memset(&c->db[slot], 0, sizeof c->db[slot]); /* the transport failed: the connection ends; the record stays */
        c->dbq_busy = false;
    }
}

/* The answer of the queue's head (its slot s). limite and indisponivel keep it, sent again after the wait (decision 23:
 * "tente depois"; the op_id keeps the cloud from writing it twice); anything else ends it, with its callback. */
static void dbq_answer(devui_conn_t *c, devui_db_slot_t *s, devui_conn_db_result_t *r)
{
    devui_conn_db_cb_t cb;
    void *ctx;
    memset(s, 0, sizeof *s);
    c->dbq_busy = false;
    if (r->result == DEVUI_DB_RESULT_LIMIT || r->result == DEVUI_DB_RESULT_UNAVAILABLE) {
        uint32_t wait = r->retry_after_ms != 0u ? r->retry_after_ms : DEVUI_DB_RETRY_MS;
        c->dbq_at = now_ms(c) + (wait > DEVUI_DB_RETRY_MAX_MS ? DEVUI_DB_RETRY_MAX_MS : wait);
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("db queue: the insert waits and goes again (limite or indisponivel)"));
        return;
    }
    dbq_head(c, r, &cb, &ctx);
    dbq_pop(c);
    if (cb != NULL) {
        cb(ctx, r);
    }
}

/* A DB_REPLY the receiver let down (DB_ID and DB_RESULT in it, spec §13k.1): to the request it names; one no longer
 * waited (it timed out here, or of nothing) is logged and dropped, never an ERROR. */
static void db_reply(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_tlv_t t;
    devui_conn_db_result_t r;
    devui_db_slot_t *s;
    uint32_t id = tlv_get_in(DEVUI_T_DB_REPLY, payload, len, DEVUI_TLV_DB_ID, &t) ? devui_get_u32(t.value) : 0u;
    s = db_by_id(c, id);
    if (s == NULL) {
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("DB_REPLY of a request not waited for: dropped"));
        return;
    }
    memset(&r, 0, sizeof r);
    r.result = (uint8_t)(tlv_get_in(DEVUI_T_DB_REPLY, payload, len, DEVUI_TLV_DB_RESULT, &t) ? t.value[0] : 0u);
    r.status = (uint8_t)(r.result <= DEVUI_DB_RESULT_TOO_LARGE ? r.result : DEVUI_DB_STATUS_ERROR);
    if (tlv_get_in(DEVUI_T_DB_REPLY, payload, len, DEVUI_TLV_DB_ANSWER, &t) && t.len > 0) {
        r.answer = (const char *)t.value;
        r.len = t.len;
    }
    if (tlv_get_in(DEVUI_T_DB_REPLY, payload, len, DEVUI_TLV_RETRY_AFTER_MS, &t)) {
        r.retry_after_ms = devui_get_u32(t.value);
    }
    if (s->queued) {
        dbq_answer(c, s, &r);
    } else {
        db_end_one(s, &r);
    }
    dbq_pump(c);
}

/* An ERROR of the cloud with the id of a DB (a defect of the wire: the cloud answers a good one only with DB_REPLY).
 * Never repeated, from the queue either: it would come again. */
static void db_refused(devui_conn_t *c, uint32_t id, uint16_t code, uint32_t retry)
{
    devui_conn_db_result_t r;
    devui_db_slot_t *s = db_by_id(c, id);
    if (s == NULL) {
        return;
    }
    memset(&r, 0, sizeof r);
    r.status = DEVUI_DB_STATUS_ERROR;
    r.error_code = code;
    r.retry_after_ms = retry;
    if (s->queued) {
        devui_conn_db_cb_t cb;
        void *ctx;
        memset(s, 0, sizeof *s);
        dbq_head(c, &r, &cb, &ctx);
        dbq_pop(c);
        if (cb != NULL) {
            cb(ctx, &r);
        }
    } else {
        db_end_one(s, &r);
    }
    dbq_pump(c);
}

/* The indisponivel the SDK says: no DB_REPLY in time, or the connection ended. The queue's head stays in the queue (no
 * callback): at once with the next connection after a drop, DEVUI_DB_RETRY_MS later after a wait that ran out. */
static void db_unavailable(devui_conn_t *c, devui_db_slot_t *s, bool drop)
{
    devui_conn_db_result_t r;
    if (s->queued) {
        memset(s, 0, sizeof *s);
        c->dbq_busy = false;
        c->dbq_at = drop ? 0u : now_ms(c) + DEVUI_DB_RETRY_MS;
        return;
    }
    memset(&r, 0, sizeof r);
    r.status = DEVUI_DB_RESULT_UNAVAILABLE;
    db_end_one(s, &r);
}

static void db_tick(devui_conn_t *c, uint64_t now)
{
    size_t i;
    for (i = 0; i < DEVUI_DB_MAX; i++) {
        if (c->db[i].used && c->db[i].sent && now >= c->db[i].deadline) {
            if (c->db[i].id != 0u) {
                log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("db: no DB_REPLY in time (indisponivel)"));
            }
            db_unavailable(c, &c->db[i], false);
        }
    }
    dbq_pump(c);
}

/* The connection ended: every request waiting gets indisponivel (sent or still in the send queue: the cloud may have
 * done it, and the reconnection never brings its answer, §13k.1); the queue's head goes back to wait for the next
 * connection. A callback that asks again meanwhile is refused (devui_conn_on_closed runs this still READY), but a
 * queued insert, which waits in the queue. */
static void db_end(devui_conn_t *c)
{
    size_t i;
    bool was = c->db_ending;
    c->db_ending = true;
    for (i = 0; i < DEVUI_DB_MAX; i++) {
        if (c->db[i].used) {
            db_unavailable(c, &c->db[i], true);
        }
    }
    c->db_ending = was;
}

/* An insert into the queue (n: its JSON's length, from devui_db_compose), cloud or not (decision 5 of P82): in order
 * behind the records waiting, with its op_id; with the storage, only once the storage kept it. */
static int dbq_add(devui_conn_t *c, const devui_db_req_t *q, size_t n, devui_conn_db_cb_t cb, void *ctx)
{
    static const char hex[] = "0123456789abcdef";
    size_t need = DEVUI_DB_REC_HDR + n, i;
    uint8_t raw[DEVUI_DB_OP_ID_LEN / 2u];
    uint8_t *r;
    int rc;
    dbq_owner_check(c);
    if (c->dbq_ending) {
        return DEVUI_ERR_STATE; /* the queue is being emptied (inside one of its callbacks) */
    }
    if (!dbq_json_fits(n) || DEVUI_DB_QUEUE_HEAD + need > c->dbq_size) {
        return DEVUI_ERR_TOO_LARGE; /* never fits, however empty */
    }
    if (c->dbq_n >= c->dbq_max || DEVUI_DB_QUEUE_HEAD + c->dbq_len + need > c->dbq_size) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("db queue: full, the insert refused (the oldest records stay)"));
        return DEVUI_ERR_QUEUE_FULL;
    }
    /* the guarded RNG (review of 10/11): the common one may give the same bytes after a boot with no network, and an
     * op_id the cloud already keeps would drop the record as a resend */
    rc = c->hal.crypto.random(c->hal.crypto.ctx, raw, sizeof raw);
    if (rc != DEVUI_OK) {
        return DEVUI_ERR_NO_ENTROPY;
    }
    r = DBQ_RECS(c) + c->dbq_len;
    devui_put_u16(r, (uint16_t)n);
    for (i = 0; i < sizeof raw; i++) {
        r[2u + 2u * i] = (uint8_t)hex[raw[i] >> 4];
        r[3u + 2u * i] = (uint8_t)hex[raw[i] & 15u];
    }
    memcpy(r + 2u + DEVUI_DB_OP_ID_LEN, &cb, sizeof cb);
    memcpy(r + 2u + DEVUI_DB_OP_ID_LEN + sizeof cb, &ctx, sizeof ctx);
    (void)devui_db_compose((char *)(r + DEVUI_DB_REC_HDR), n, q);
    c->dbq_len += need;
    c->dbq_n++;
    if (dbq_save(c) != DEVUI_OK) {
        c->dbq_len -= need; /* not kept: the app is told, and the RAM drops it too (it would not survive a restart) */
        c->dbq_n--;
        return DEVUI_ERR;
    }
    dbq_pump(c);
    return DEVUI_OK;
}

int devui_conn_db_wait(devui_conn_t *c, uint32_t ms, devui_conn_db_cb_t cb, void *ctx)
{
    int slot;
    if (c->state != DEVUI_CONN_READY || c->db_ending || c->closing) {
        return DEVUI_ERR_STATE;
    }
    slot = db_free_slot(c);
    if (slot < 0) {
        return DEVUI_ERR_DB_SLOTS;
    }
    c->db[slot].used = true;
    c->db[slot].sent = true; /* with the id 0, which no answer names */
    c->db[slot].id = 0;
    c->db[slot].cb = cb;
    c->db[slot].ctx = ctx;
    c->db[slot].deadline = now_ms(c) + ms;
    return DEVUI_OK;
}

int devui_conn_db(devui_conn_t *c, const devui_db_req_t *q, devui_conn_db_cb_t cb, void *ctx)
{
    int n = devui_db_compose(NULL, 0, q), slot, rc;
    size_t total;
    uint8_t *p;
    if (n < 0) {
        return n;
    }
    if (c->dbq_on && strcmp(q->op, "insert") == 0) {
        return dbq_add(c, q, (size_t)n, cb, ctx);
    }
    if (c->state != DEVUI_CONN_READY || c->db_ending || c->closing) {
        return DEVUI_ERR_STATE; /* no cloud: an error at once (decision 5 of P82) */
    }
    total = 3u + (size_t)n;
    if (total + DEVUI_CONN_TXQ_HDR > DEVUI_CONN_TXQ) {
        return DEVUI_ERR_TOO_LARGE; /* never fits the queue, however empty */
    }
    slot = db_free_slot(c);
    if (slot < 0) {
        return DEVUI_ERR_DB_SLOTS; /* the cloud's limite, said here: nothing goes (§13k.3, step 1) */
    }
    if (c->txq_len + DEVUI_CONN_TXQ_HDR + total > DEVUI_CONN_TXQ) {
        c->txq_refused = true;
        return DEVUI_ERR_QUEUE_FULL;
    }
    /* built in the queue's free room, where its item would start, as the CALL */
    p = c->txq + c->txq_len + DEVUI_CONN_TXQ_HDR;
    p[0] = DEVUI_TLV_DB_QUERY;
    devui_put_u16(p + 1, (uint16_t)n);
    (void)devui_db_compose((char *)(p + 3), (size_t)n, q);
    c->db[slot].used = true;
    c->db[slot].cb = cb;
    c->db[slot].ctx = ctx;
    rc = tx_enqueue(c, 0, TXQ_DB, DEVUI_SESSION_CONN, (uint32_t)slot, p, total);
    if (rc != DEVUI_OK) {
        memset(&c->db[slot], 0, sizeof c->db[slot]); /* the transport failed: the connection ends; no callback */
    }
    return rc;
}

/* --- the requests through the cloud (spec §13o; the hub's proposal 2026-12-19) ------------------------------------- */

#if DEVUI_FETCH_MAX > 0
#define FETCH_UNIT 60000u /* one request in the bucket's units: per ms, the bucket gains fetch_per_min of them */

/* One request of the bucket of FETCH_QUOTA: true, and spent, when it holds one; kept across connections, as the
 * AUDIT's (audit_take). */
static bool fetch_take(devui_conn_t *c, uint64_t now)
{
    uint64_t cap = (uint64_t)c->params.fetch_burst * FETCH_UNIT;
    if (c->fetch_burst != c->params.fetch_burst || c->fetch_per_min != c->params.fetch_per_min) {
        c->fetch_burst = c->params.fetch_burst;
        c->fetch_per_min = c->params.fetch_per_min;
        c->fetch_tokens = cap;
        c->fetch_last = now;
    } else if (now > c->fetch_last) {
        uint64_t add = (now - c->fetch_last) * c->fetch_per_min;
        c->fetch_tokens = add >= cap - c->fetch_tokens ? cap : c->fetch_tokens + add;
        c->fetch_last = now;
    }
    if (c->fetch_tokens < FETCH_UNIT) {
        return false;
    }
    c->fetch_tokens -= FETCH_UNIT;
    return true;
}

/* The body's credit: DEVUI_FETCH_WINDOW_FRAMES frames of the MAX_RX_FRAME, less the header and the chunk's 8 B. */
static uint32_t fetch_window(const devui_conn_t *c)
{
    uint32_t frame = c->cfg.max_rx_frame > DEVUI_HDR_SIZE + 8u + 1u ? c->cfg.max_rx_frame - DEVUI_HDR_SIZE - 8u : 1u;
    return DEVUI_FETCH_WINDOW_FRAMES * frame;
}

/* Ends a request: its slot is freed first, so the callback may make another. */
static void fetch_end_one(devui_fetch_slot_t *s, uint8_t result, uint32_t retry, uint16_t code)
{
    devui_conn_fetch_cb_t cb = s->cb;
    void *ctx = s->ctx;
    devui_conn_fetch_ev_t e;
    memset(s, 0, sizeof *s);
    memset(&e, 0, sizeof e);
    e.kind = DEVUI_FETCH_EV_END;
    e.result = result;
    e.retry_after_ms = retry;
    e.error_code = code;
    if (cb != NULL) {
        cb(ctx, &e);
    }
}

static void fetch_sent(devui_conn_t *c, uint32_t slot, uint32_t id)
{
    devui_fetch_slot_t *s;
    if (slot >= DEVUI_FETCH_MAX || !c->fetch[slot].used) {
        return;
    }
    s = &c->fetch[slot];
    s->sent = true;
    s->id = id;
    s->deadline = now_ms(c) + DEVUI_FETCH_REPLY_WAIT_MS;
}

static devui_fetch_slot_t *fetch_by_id(devui_conn_t *c, uint32_t id)
{
    size_t i;
    for (i = 0; i < DEVUI_FETCH_MAX; i++) {
        if (c->fetch[i].used && c->fetch[i].sent && c->fetch[i].id == id) {
            return &c->fetch[i];
        }
    }
    return NULL;
}

/* A FETCH_WANT for the slot (§13o.4): the next byte expected and the window; with credit 0, the end (the body no
 * longer wanted). True when it went or was kept in the backlog. */
static bool fetch_want_send(devui_conn_t *c, devui_fetch_slot_t *s, uint32_t credit)
{
    uint8_t *p = c->txbuf + DEVUI_HDR_SIZE;
    size_t used = 0, cap = DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE;
    bool rewind = s->gap && credit != 0u;
    if (c->state != DEVUI_CONN_READY || c->closing || c->ctlq_len + 2u + DEVUI_HDR_SIZE + 24u > DEVUI_CONN_CTLQ) {
        return false;
    }
    (void)(put_u32(p, cap, &used, DEVUI_TLV_FETCH_ID, s->id) && put_u32(p, cap, &used, DEVUI_TLV_OFFSET, s->next) &&
           put_u32(p, cap, &used, DEVUI_TLV_CREDIT_BYTES, credit) &&
           (!rewind || put_u8(p, cap, &used, DEVUI_TLV_FETCH_FLAGS, DEVUI_FETCH_FLAG_REWIND)));
    if (send_ctl(c, DEVUI_T_FETCH_WANT, 0, DEVUI_SESSION_CONN, ++c->tx_id, used) != DEVUI_OK) {
        return false;
    }
    s->asked = s->next;
    s->want_at = now_ms(c);
    s->gap = false;
    return true;
}

static void fetch_want(devui_conn_t *c, devui_fetch_slot_t *s)
{
    s->want_owed = !fetch_want_send(c, s, fetch_window(c));
}

/* A FETCH_REPLY the receiver let down (FETCH_ID and FETCH_RESULT in it): HEAD to the request it names, then END at once
 * when no body follows. One no longer waited is logged and dropped, never an ERROR. */
static void fetch_reply(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_tlv_t t;
    devui_conn_fetch_ev_t e;
    devui_fetch_slot_t *s;
    uint32_t id = tlv_get_in(DEVUI_T_FETCH_REPLY, payload, len, DEVUI_TLV_FETCH_ID, &t) ? devui_get_u32(t.value) : 0u;
    s = fetch_by_id(c, id);
    if (s == NULL || s->body) {
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("FETCH_REPLY of a request not waited for: dropped"));
        return;
    }
    memset(&e, 0, sizeof e);
    e.kind = DEVUI_FETCH_EV_HEAD;
    e.result = (uint8_t)(tlv_get_in(DEVUI_T_FETCH_REPLY, payload, len, DEVUI_TLV_FETCH_RESULT, &t) ? t.value[0] : 0u);
    if (tlv_get_in(DEVUI_T_FETCH_REPLY, payload, len, DEVUI_TLV_FETCH_STATUS, &t)) {
        e.status = devui_get_u16(t.value);
    }
    if (tlv_get_in(DEVUI_T_FETCH_REPLY, payload, len, DEVUI_TLV_FETCH_TYPE, &t)) {
        e.type = (const char *)t.value;
        e.type_len = t.len;
    }
    if (tlv_get_in(DEVUI_T_FETCH_REPLY, payload, len, DEVUI_TLV_FETCH_LOCATION, &t)) {
        e.location = (const char *)t.value;
        e.location_len = t.len;
    }
    if (tlv_get_in(DEVUI_T_FETCH_REPLY, payload, len, DEVUI_TLV_FETCH_SIZE, &t)) {
        e.size = devui_get_u32(t.value);
    }
    if (tlv_get_in(DEVUI_T_FETCH_REPLY, payload, len, DEVUI_TLV_FETCH_TAG, &t)) {
        e.tag = t.value;
    }
    if (tlv_get_in(DEVUI_T_FETCH_REPLY, payload, len, DEVUI_TLV_RETRY_AFTER_MS, &t)) {
        e.retry_after_ms = devui_get_u32(t.value);
    }
    if (e.result == DEVUI_FETCH_RESULT_OK && e.size > 0u) {
        s->body = true;
        s->size = e.size;
        s->next = 0;
        s->asked = 0;
        s->last_byte = now_ms(c);
        s->want_at = s->last_byte;
        if (s->cb != NULL) {
            s->cb(s->ctx, &e);
        }
        return;
    }
    if (s->cb != NULL) {
        s->cb(s->ctx, &e);
    }
    fetch_end_one(s, e.result, e.retry_after_ms, 0);
}

/* A FETCH_CHUNK (its form checked by the receiver): the next byte expected goes to the app, and the credit is renewed
 * at its half; a piece before it is a repeat (dropped), one past it a gap (dropped, and the next FETCH_WANT goes with
 * REWIND); a piece of nothing waited is dropped. The end comes with the last byte. */
static void fetch_chunk(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_conn_fetch_ev_t e;
    devui_fetch_slot_t *s = fetch_by_id(c, devui_get_u32(payload));
    uint32_t off = devui_get_u32(payload + 4);
    size_t n = len - 8u;
    if (s == NULL || !s->body) {
        return;
    }
    if (off != s->next || (uint64_t)off + n > s->size) {
        if (off > s->next) {
            s->gap = true;
        }
        return;
    }
    memset(&e, 0, sizeof e);
    e.kind = DEVUI_FETCH_EV_DATA;
    e.data = payload + 8;
    e.len = n;
    e.offset = off;
    s->next += (uint32_t)n;
    s->last_byte = now_ms(c);
    if (s->cb != NULL) {
        s->cb(s->ctx, &e);
    }
    if (!s->used || !s->body) {
        return; /* the callback ended the connection meanwhile */
    }
    if (s->next >= s->size) {
        fetch_end_one(s, DEVUI_FETCH_RESULT_OK, 0, 0);
        return;
    }
    if (s->next - s->asked >= fetch_window(c) / 2u) {
        fetch_want(c, s);
    }
}

static void fetch_refused(devui_conn_t *c, uint32_t id, uint16_t code, uint32_t retry)
{
    devui_fetch_slot_t *s = fetch_by_id(c, id);
    if (s != NULL && !s->body) {
        fetch_end_one(s, DEVUI_FETCH_RESULT_UNAVAILABLE, retry, code);
    }
}

static void fetch_tick(devui_conn_t *c, uint64_t now)
{
    size_t i;
    for (i = 0; i < DEVUI_FETCH_MAX; i++) {
        devui_fetch_slot_t *s = &c->fetch[i];
        if (!s->used || !s->sent) {
            continue;
        }
        if (!s->body) {
            if (now >= s->deadline) {
                log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("fetch: no FETCH_REPLY in time (indisponivel)"));
                fetch_end_one(s, DEVUI_FETCH_RESULT_UNAVAILABLE, 0, 0);
            }
            continue;
        }
        if (now - s->last_byte >= DEVUI_FETCH_GIVEUP_MS) {
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("fetch: the body stopped (indisponivel)"));
            (void)fetch_want_send(c, s, 0u); /* the cloud lets go of the body */
            fetch_end_one(s, DEVUI_FETCH_RESULT_UNAVAILABLE, 0, 0);
            continue;
        }
        if (s->want_owed || (now - s->want_at >= DEVUI_FETCH_REPEAT_MS && now - s->last_byte >= DEVUI_FETCH_REPEAT_MS)) {
            fetch_want(c, s);
        }
    }
}

/* The connection ended: every request gets indisponivel (the reconnection never brings its answer). */
static void fetch_end(devui_conn_t *c)
{
    size_t i;
    bool was = c->fetch_ending;
    c->fetch_ending = true;
    for (i = 0; i < DEVUI_FETCH_MAX; i++) {
        if (c->fetch[i].used) {
            fetch_end_one(&c->fetch[i], DEVUI_FETCH_RESULT_UNAVAILABLE, 0, 0);
        }
    }
    c->fetch_ending = was;
}

/* The request's form (§13o.2), with no room: DEVUI_OK, or DEVUI_ERR_INVALID; *need, the FETCH payload's size. */
static int fetch_check(const devui_conn_fetch_req_t *q, size_t *need)
{
    size_t ul, i, k, n;
    uint8_t method = q->method == 0u ? DEVUI_FETCH_METHOD_GET : q->method;
    if (q->url == NULL) {
        return DEVUI_ERR_INVALID;
    }
    ul = strlen(q->url);
    if (ul < DEVUI_FETCH_URL_MIN || ul > DEVUI_FETCH_URL_MAX || memcmp(q->url, "https://", 8) != 0) {
        return DEVUI_ERR_INVALID;
    }
    for (i = 0; i < ul; i++) {
        if ((uint8_t)q->url[i] <= 0x20u || (uint8_t)q->url[i] >= 0x7Fu) {
            return DEVUI_ERR_INVALID;
        }
    }
    if (method != DEVUI_FETCH_METHOD_GET && method != DEVUI_FETCH_METHOD_POST) {
        return DEVUI_ERR_INVALID;
    }
    if ((q->body != NULL) != (q->body_len > 0u) || q->body_len > DEVUI_FETCH_BODY_MAX ||
        (q->body_len > 0u && method != DEVUI_FETCH_METHOD_POST)) {
        return DEVUI_ERR_INVALID;
    }
    if (q->n_headers > DEVUI_FETCH_HEADERS_N || (q->n_headers > 0u && q->headers == NULL)) {
        return DEVUI_ERR_INVALID;
    }
    n = 3u + ul + (method != DEVUI_FETCH_METHOD_GET ? 4u : 0u) + (q->body_len > 0u ? 3u + q->body_len : 0u) +
        (q->tag != NULL ? 35u : 0u) + 7u + 7u;
    if (q->n_headers > 0u) {
        n += 3u + 1u;
        for (k = 0; k < q->n_headers; k++) {
            const char *nm = q->headers[k].name, *v = q->headers[k].value;
            size_t nl = nm != NULL ? strlen(nm) : 0u, vl = v != NULL ? strlen(v) : 0u;
            if (nl < 1u || nl > DEVUI_FETCH_HEADER_NAME_MAX || vl > DEVUI_FETCH_HEADER_VALUE_MAX) {
                return DEVUI_ERR_INVALID;
            }
            for (i = 0; i < nl; i++) {
                char ch = nm[i];
                if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-')) {
                    return DEVUI_ERR_INVALID;
                }
            }
            for (i = 0; i < vl; i++) {
                uint8_t ch = (uint8_t)v[i];
                if (!(ch == 0x09u || (ch >= 0x20u && ch <= 0x7Eu))) {
                    return DEVUI_ERR_INVALID; /* never CR nor LF: the header injection */
                }
            }
            n += 1u + nl + 2u + vl;
        }
    }
    *need = n;
    return DEVUI_OK;
}

/* The request's TLVs (§13o.2) at p, as fetch_check measured them (the room is there). */
static void fetch_compose(uint8_t *p, size_t cap, const devui_conn_fetch_req_t *q, uint32_t credit)
{
    size_t used = 0, k;
    uint8_t method = q->method == 0u ? DEVUI_FETCH_METHOD_GET : q->method;
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FETCH_URL, q->url, (uint16_t)strlen(q->url));
    if (method != DEVUI_FETCH_METHOD_GET) {
        (void)put_u8(p, cap, &used, DEVUI_TLV_FETCH_METHOD, method);
    }
    if (q->n_headers > 0u) {
        size_t start = used;
        used += 3u;
        p[used++] = q->n_headers;
        for (k = 0; k < q->n_headers; k++) {
            size_t nl = strlen(q->headers[k].name), vl = q->headers[k].value != NULL ? strlen(q->headers[k].value) : 0u;
            p[used++] = (uint8_t)nl;
            memcpy(p + used, q->headers[k].name, nl);
            used += nl;
            devui_put_u16(p + used, (uint16_t)vl);
            used += 2u;
            if (vl > 0u) {
                memcpy(p + used, q->headers[k].value, vl);
            }
            used += vl;
        }
        p[start] = DEVUI_TLV_FETCH_HEADERS;
        devui_put_u16(p + start + 1u, (uint16_t)(used - start - 3u));
    }
    if (q->body_len > 0u) {
        (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FETCH_BODY, q->body, (uint16_t)q->body_len);
    }
    if (q->tag != NULL) {
        (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_FETCH_TAG, q->tag, 32);
    }
    (void)put_u32(p, cap, &used, DEVUI_TLV_FETCH_MAX, q->max != 0u ? q->max : DEVUI_FETCH_DEFAULT_MAX);
    (void)put_u32(p, cap, &used, DEVUI_TLV_CREDIT_BYTES, credit);
}

int devui_conn_fetch(devui_conn_t *c, const devui_conn_fetch_req_t *q, devui_conn_fetch_cb_t cb, void *ctx)
{
    size_t need = 0, i;
    int slot = -1, rc;
    uint8_t *p;
    if (q == NULL) {
        return DEVUI_ERR_INVALID;
    }
    rc = fetch_check(q, &need);
    if (rc != DEVUI_OK) {
        return rc;
    }
    if (need + DEVUI_CONN_TXQ_HDR > DEVUI_CONN_TXQ || need > DEVUI_FETCH_PAYLOAD_MAX) {
        return DEVUI_ERR_TOO_LARGE; /* never fits the queue, however empty */
    }
    if (c->state != DEVUI_CONN_READY || c->fetch_ending || c->closing || !c->params.owned) {
        return DEVUI_ERR_STATE;
    }
    if (c->params.fetch_burst == 0u || c->params.fetch_per_min == 0u) {
        return DEVUI_ERR_UNSUPPORTED; /* the cloud of this connection announced no FETCH_QUOTA (§13o.1) */
    }
    for (i = 0; i < DEVUI_FETCH_MAX; i++) {
        if (!c->fetch[i].used) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) {
        return DEVUI_ERR_FETCH_SLOTS;
    }
    if (c->txq_len + DEVUI_CONN_TXQ_HDR + need > DEVUI_CONN_TXQ) {
        c->txq_refused = true;
        return DEVUI_ERR_QUEUE_FULL;
    }
    if (!fetch_take(c, now_ms(c))) {
        return DEVUI_ERR_FETCH_BUCKET;
    }
    p = c->txq + c->txq_len + DEVUI_CONN_TXQ_HDR;
    fetch_compose(p, need, q, fetch_window(c));
    c->fetch[slot].used = true;
    c->fetch[slot].cb = cb;
    c->fetch[slot].ctx = ctx;
    rc = tx_enqueue(c, 0, TXQ_FETCH, DEVUI_SESSION_CONN, (uint32_t)slot, p, need);
    if (rc != DEVUI_OK) {
        memset(&c->fetch[slot], 0, sizeof c->fetch[slot]); /* the transport failed: the connection ends; no callback */
    }
    return rc;
}
#else
int devui_conn_fetch(devui_conn_t *c, const devui_conn_fetch_req_t *q, devui_conn_fetch_cb_t cb, void *ctx)
{
    (void)c;
    (void)q;
    (void)cb;
    (void)ctx;
    return DEVUI_ERR_UNSUPPORTED;
}
#endif

/* A log line with numbers: before, then a decimal, then after (the core has no printf; texts in the flash maybe). */
static void dbq_log_num(const devui_conn_t *c, const char *before, size_t v, const char *after)
{
    char line[160], digits[24];
    size_t a = DEVUI_STR_LEN(before), b = DEVUI_STR_LEN(after), n = 0, i;
    do {
        digits[n++] = (char)('0' + (int)(v % 10u));
        v /= 10u;
    } while (v != 0 && n < sizeof digits);
    if (a + n + b + 1u > sizeof line) {
        log_msg(c, DEVUI_LOG_WARN, before);
        return;
    }
    DEVUI_STR_COPY(line, before, a);
    for (i = 0; i < n; i++) {
        line[a + i] = digits[n - 1u - i];
    }
    DEVUI_STR_COPY(line + a + n, after, b);
    line[a + n + b] = '\0';
    log_msg(c, DEVUI_LOG_WARN, line);
}

/* The records a boot kept (persist), read into the room. Each record is checked (its length, its op_id, its braces)
 * and so is its size, with dbq_add's limits: one the send queue could never take is dropped, logged, and the others
 * stay (review of 10/11). A copy of another format, of another owner's generation (decision 8), or that does not hold
 * together is dropped whole, logged. More records than max_records all stay (the new inserts are refused until the
 * queue is below it). A copy the room cannot hold: DEVUI_ERR_TOO_LARGE, logged with its size, and the copy as it is. */
static int dbq_load(devui_conn_t *c)
{
    size_t len = c->dbq_size, off = DEVUI_DB_QUEUE_HEAD;
    uint16_t n = 0;
    bool changed = false;
    int rc = c->hal.storage.load == NULL ? DEVUI_ERR_NOT_FOUND
                                         : c->hal.storage.load(c->hal.storage.ctx, DEVUI_STORE_DB_QUEUE_KEY, c->dbq, &len);
    c->dbq_len = 0;
    c->dbq_n = 0;
    if (rc == DEVUI_ERR_NOT_FOUND) {
        return DEVUI_OK;
    }
    if (rc != DEVUI_OK) {
        dbq_log_num(c, DEVUI_STR("db queue: the stored copy did not load into the room of "), c->dbq_size,
                    DEVUI_STR(" B (too small, or the storage failed): the queue stays off, the copy as it is"));
        return DEVUI_ERR_TOO_LARGE;
    }
    if (len < DEVUI_DB_QUEUE_HEAD || c->dbq[0] != DBQ_VERSION) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("db queue: the stored copy is of another format: dropped"));
        (void)dbq_save(c);
        return DEVUI_OK;
    }
    if (devui_get_u32(c->dbq + 1) != c->owner_gen) {
        log_msg(c, DEVUI_LOG_WARN,
                DEVUI_STR("db queue: the stored copy is of another owner's generation: dropped (decision 8)"));
        (void)dbq_save(c);
        return DEVUI_OK;
    }
    while (off < len) {
        uint8_t *r = c->dbq + off;
        size_t i, json;
        if (len - off < DEVUI_DB_REC_HDR) {
            break;
        }
        json = devui_get_u16(r);
        if (json < 2u || len - off - DEVUI_DB_REC_HDR < json || r[DEVUI_DB_REC_HDR] != '{' ||
            r[DEVUI_DB_REC_HDR + json - 1u] != '}') {
            break;
        }
        for (i = 0; i < DEVUI_DB_OP_ID_LEN; i++) {
            uint8_t ch = r[2u + i];
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) {
                break;
            }
        }
        if (i < DEVUI_DB_OP_ID_LEN) {
            break;
        }
        if (!dbq_json_fits(json)) {
            size_t rec = DEVUI_DB_REC_HDR + json;
            dbq_log_num(c, DEVUI_STR("db queue: a stored record too large for this build ("), json,
                        DEVUI_STR(" B of JSON): dropped"));
            memmove(r, r + rec, len - off - rec);
            len -= rec;
            changed = true;
            continue;
        }
        memset(r + 2u + DEVUI_DB_OP_ID_LEN, 0, sizeof(devui_conn_db_cb_t) + sizeof(void *)); /* no callback */
        off += DEVUI_DB_REC_HDR + json;
        n++;
    }
    if (off != len) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("db queue: the stored copy does not hold together: dropped"));
        (void)dbq_save(c);
        return DEVUI_OK;
    }
    c->dbq_len = len - DEVUI_DB_QUEUE_HEAD;
    c->dbq_n = n;
    if (n > c->dbq_max) {
        dbq_log_num(c, DEVUI_STR("db queue: records kept above max_records, all stay (new inserts refused): "), n,
                    DEVUI_STR(""));
    }
    if (changed) {
        (void)dbq_save(c);
    }
    return DEVUI_OK;
}

int devui_conn_db_queue(devui_conn_t *c, const devui_db_queue_t *q)
{
    int rc;
    if (c->dbq_ending) {
        return DEVUI_ERR_STATE; /* from a callback of the queue being emptied (review of 10/11) */
    }
    if (q != NULL && (q->buf == NULL || q->size < DEVUI_DB_QUEUE_HEAD + DEVUI_DB_REC_HDR + 3u || q->max_records == 0 ||
                      (q->persist && q->size > DEVUI_DB_PERSIST_MAX))) {
        return DEVUI_ERR_INVALID;
    }
    if (c->dbq_on) {
        /* off first: the head in flight keeps its answer; the rest end with indisponivel, in order; off before the
         * callbacks, so one that inserts again goes as an ordinary request (an error with no cloud) */
        c->dbq_on = false;
        dbq_clear(c, DEVUI_DB_RESULT_UNAVAILABLE, true);
        c->dbq = NULL;
        c->dbq_size = 0;
    }
    if (q == NULL) {
        return DEVUI_OK;
    }
    c->dbq = q->buf;
    c->dbq_size = q->size;
    c->dbq_max = q->max_records;
    c->dbq_persist = q->persist;
    c->dbq_no_op_id = q->test_no_op_id;
    c->dbq_gen = c->owner_gen;
    c->dbq_len = 0;
    c->dbq_n = 0;
    c->dbq_at = 0;
    c->dbq_busy = false;
    c->dbq[0] = DBQ_VERSION;
    if (c->dbq_persist) {
        rc = dbq_load(c);
        if (rc != DEVUI_OK) {
            c->dbq = NULL;
            c->dbq_size = 0;
            c->dbq_persist = false;
            return rc;
        }
    }
    c->dbq_on = true;
    dbq_pump(c);
    return DEVUI_OK;
}

void devui_conn_db_queue_release(devui_conn_t *c)
{
    size_t i;
    for (i = 0; i < DEVUI_DB_MAX; i++) {
        if (c->db[i].used && c->db[i].queued) {
            memset(&c->db[i], 0, sizeof c->db[i]); /* its answer, if it comes, is of nothing waited */
        }
    }
    c->dbq_on = false;
    c->dbq_busy = false;
    c->dbq_ending = false;
    c->dbq = NULL;
    c->dbq_size = 0;
    c->dbq_len = 0;
    c->dbq_n = 0;
    c->dbq_at = 0;
}

/* --- pairing (spec §6.4, F1 T2.6) --------------------------------------------------------------------------------- */

int devui_pair_code(const devui_crypto_t *crypto, char out[9])
{
    static const char crockford[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"; /* no I, L, O, U */
    uint8_t r[5];
    uint64_t v = 0;
    size_t i;
    int rc;
    out[0] = '\0';
    rc = crypto->random(crypto->ctx, r, sizeof r);
    if (rc != DEVUI_OK) {
        return rc; /* the entropy guard refused: no code is born weak */
    }
    for (i = 0; i < sizeof r; i++) {
        v = (v << 8) | r[i];
    }
    for (i = 8; i > 0; i--) { /* 40 bits, 5 per character, the most significant first */
        out[i - 1] = crockford[v & 31u];
        v >>= 5;
    }
    out[8] = '\0';
    return DEVUI_OK;
}

static bool pair_code_ok(const uint8_t *s)
{
    static const char crockford[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    size_t i;
    for (i = 0; i < 8; i++) {
        if (s[i] == 0u || strchr(crockford, (int)s[i]) == NULL) {
            return false;
        }
    }
    return true;
}

size_t devui_identity_line(char out[DEVUI_IDENTITY_LINE_MAX], const char *device_id_b32, const uint8_t pubkey[65],
                           const uint8_t product[8])
{
    static const char head[] = "identity ", mid[] = " pk=", tail[] = " product=", hex[] = "0123456789abcdef";
    size_t n = 0, i;
    out[0] = '\0';
    if (device_id_b32 == NULL || pubkey == NULL || pubkey[0] != 0x04u) {
        return 0;
    }
    for (i = 0; i < 26u; i++) {
        char ch = device_id_b32[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '2' && ch <= '7'))) {
            return 0; /* also the NUL of a shorter id */
        }
    }
    if (device_id_b32[26] != '\0') {
        return 0;
    }
    memcpy(out, head, sizeof head - 1u);
    n = sizeof head - 1u;
    memcpy(out + n, device_id_b32, 26u);
    n += 26u;
    memcpy(out + n, mid, sizeof mid - 1u);
    n += sizeof mid - 1u;
    for (i = 0; i < 65u; i++) {
        out[n++] = hex[pubkey[i] >> 4];
        out[n++] = hex[pubkey[i] & 15u];
    }
    if (product != NULL) {
        memcpy(out + n, tail, sizeof tail - 1u);
        n += sizeof tail - 1u;
        for (i = 0; i < 8u; i++) {
            out[n++] = hex[product[i] >> 4];
            out[n++] = hex[product[i] & 15u];
        }
    }
    out[n] = '\0';
    return n;
}

size_t devui_pair_line(char out[DEVUI_PAIR_LINE_MAX], const char *code, uint16_t ttl_s)
{
    static const char head[] = "pair code ";
    char digits[5];
    size_t n = sizeof head - 1u, k = 0;
    out[0] = '\0';
    if (code == NULL || !pair_code_ok((const uint8_t *)code) || code[8] != '\0') {
        return 0; /* no code, or not one: never a line */
    }
    memcpy(out, head, n);
    memcpy(out + n, code, 4);
    out[n + 4] = '-';
    memcpy(out + n + 5, code + 4, 4);
    n += 9;
    memcpy(out + n, " ttl=", 5);
    n += 5;
    do { /* the core has no printf */
        digits[k++] = (char)('0' + ttl_s % 10u);
        ttl_s = (uint16_t)(ttl_s / 10u);
    } while (ttl_s != 0u);
    while (k > 0) {
        out[n++] = digits[--k];
    }
    out[n] = '\0';
    return n;
}

static void pair_emit(devui_conn_t *c, devui_pair_ev_kind_t kind, uint16_t ttl_s)
{
    devui_pair_event_t e;
    char url[DEVUI_PAIR_BASE_MAX + 3 + 9];
    if (c->ev.pair == NULL) {
        return;
    }
    memset(&e, 0, sizeof e);
    e.kind = kind;
    e.ttl_s = ttl_s;
    e.forget_wifi = kind == DEVUI_PAIR_EV_UNPAIRED && c->forget_wifi;
    if (kind == DEVUI_PAIR_EV_CODE || kind == DEVUI_PAIR_EV_ACCEPTED) {
        size_t n = strlen(c->pair_base);
        e.code = c->pair_code;
        if (n > 0) { /* never a host of the firmware: only the base the cloud sent (Q16) */
            memcpy(url, c->pair_base, n);
            /* a base with a query already takes the code as one more parameter (decision of 14/10) */
            memcpy(url + n, strchr(c->pair_base, '?') != NULL ? "&c=" : "?c=", 3);
            memcpy(url + n + 3, c->pair_code, 9);
            e.url = url;
        }
    }
    c->ev.pair(c->ev.ctx, &e);
}

/* PAIR CODE, only on a connection ready in the limbo; PAIR_TTL_S is what the code has left (600 when it is new). */
static void pair_send_code(devui_conn_t *c, uint64_t now)
{
    uint8_t *p = c->txbuf + DEVUI_HDR_SIZE;
    size_t cap = DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE, used = 0;
    uint16_t left = now >= c->pair_expires ? 0u : (uint16_t)((c->pair_expires - now) / 1000u);
    if (c->state != DEVUI_CONN_READY) {
        return; /* offline: it goes with the next HELLO_ACK of the limbo */
    }
    (void)put_u8(p, cap, &used, DEVUI_TLV_PAIR_OP, DEVUI_PAIR_OP_CODE);
    (void)devui_tlv_put(p, cap, &used, DEVUI_TLV_PAIR_CODE, c->pair_code, 8);
    (void)put_u16(p, cap, &used, DEVUI_TLV_PAIR_TTL_S, left);
    (void)send_ctl(c, DEVUI_T_PAIR, 0, DEVUI_SESSION_CONN, ++c->tx_id, used);
    c->pair_code_id = c->tx_id; /* a 4429 for it comes back with this id */
    c->pair_retry_at = 0;
    c->pair_sent = true;
    c->pair_seen = true;
    /* its contract line waits for its CODE_ACK, or with a cloud that sends none, for the wait with no 4429 (pair_line);
     * every send, on every connection */
    c->pair_line_wait = true;
    c->pair_line_from = now;
}

bool devui_pair_code_trusted(bool acked, bool cloud_acks, uint64_t since_ms)
{
    return acked || (!cloud_acks && since_ms >= DEVUI_PAIR_NO_ACK_WAIT_MS);
}

/* The contract line (F2 T12.9e, decision of 23/10), once per code, with what it has left now, for the CODE that went
 * on this connection, ready in the limbo, with no 4429 for it (pair_refused drops the wait): called at its CODE_ACK
 * (pair_code_ack), and at the wait of a cloud that sent no CODE_ACK in this boot (pair_tick, devui_pair_code_trusted;
 * F2, answer 47 of 25/10). A code born offline has none until it went. */
static void pair_line(devui_conn_t *c, uint64_t now)
{
    char line[DEVUI_PAIR_LINE_MAX];
    uint16_t left = now >= c->pair_expires ? 0u : (uint16_t)((c->pair_expires - now) / 1000u);
    c->pair_line_wait = false;
    if (c->state != DEVUI_CONN_READY || !c->pair_active || !c->pair_sent || owned_now(c)) {
        return;
    }
    if (!c->pair_lined && devui_pair_line(line, c->pair_code, left) > 0u) {
        log_msg(c, DEVUI_LOG_INFO, line);
        c->pair_lined = true;
    }
}

/* --- the code across a reboot (F2 T12.8) ---------------------------------------------------------------------------
 * A board that reboots while its code is valid (the USB serial that resets it when the browser lets the port go, a
 * reset right after flashing) keeps that code: the link already handed out (Improv's "Visit Device", the serial) still
 * pairs, and no second CODE goes within the minute the cloud allows (spec §6.4: that one gets 4429, and before this
 * the board showed for up to 10 min a code the cloud never kept). The monotonic clock starts again at each boot, so
 * the code is stored with its end in the cloud's time, the SERVER_TIME_MS of the CHALLENGE; it comes back only once a
 * CHALLENGE of this boot says what it has left, and only with more than DEVUI_PAIR_RESEND_MIN_MS, as on a
 * reconnection (spec §6.4). On the wire it is that reconnection's resend: the same CODE, with the TTL it has left. */
#define PAIR_STORE_LEN 16u /* the 8 characters, then the end (u64, ms since 1970) */

/* The code and its end, or zeros (none). */
static bool pair_store_write(devui_conn_t *c, const char *code, uint64_t end)
{
    uint8_t b[PAIR_STORE_LEN];
    memset(b, 0, sizeof b);
    if (code != NULL) {
        memcpy(b, code, 8);
        devui_put_u64(b + 8, end);
    }
    if (c->hal.storage.store == NULL ||
        c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_PAIR_CODE_KEY, b, sizeof b) != DEVUI_OK) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("pairing code storage not written: a reboot may make a new one"));
        return false;
    }
    c->store_has_code = code != NULL;
    return true;
}

/* The active code into the storage, with its end in the cloud's time; nothing until a CHALLENGE gave that time. */
static void pair_keep(devui_conn_t *c)
{
    if (!c->server_known || c->pair_code[0] == '\0') {
        return;
    }
    c->pair_stored =
        pair_store_write(c, c->pair_code, c->pair_expires + c->server_offset);
}

/* No code survives the next boot: with an owner, or once the code was used. */
static void pair_forget(devui_conn_t *c)
{
    c->kept_code[0] = '\0';
    c->pair_stored = false;
    if (c->store_has_code) {
        (void)pair_store_write(c, NULL, 0);
    }
}

/* What the earlier boot's code has left now, in ms; 0 when there is none, it does not come back (60 s or less left),
 * or its end does not add up (more than a new code's TTL ahead: a store of another cloud's clock). */
static uint64_t pair_kept_left(devui_conn_t *c, uint64_t now)
{
    uint64_t srv, left;
    if (c->kept_code[0] == '\0' || !c->server_known) {
        return 0;
    }
    srv = now + c->server_offset;
    left = c->kept_end > srv ? c->kept_end - srv : 0u;
    if (left <= DEVUI_PAIR_RESEND_MIN_MS || left > DEVUI_PAIR_TTL_S * 1000u) {
        c->kept_code[0] = '\0'; /* never again in this boot: the next code is a new one */
        return 0;
    }
    return left;
}

/* The earlier boot's code becomes the active one: told to the app with what it has left, and sent like a reconnection's
 * resend (now if ready, else with the next HELLO_ACK of the limbo). */
static void pair_take_kept(devui_conn_t *c, uint64_t now, uint64_t left)
{
    memcpy(c->pair_code, c->kept_code, sizeof c->pair_code);
    c->kept_code[0] = '\0';
    c->pair_expires = now + left;
    c->pair_active = true;
    c->pair_stored = true; /* the storage has it, with this end */
    c->pair_seen = false;
    c->pair_lined = false; /* its line goes once it was sent in this boot (pair_line) */
    c->pair_line_wait = false;
    log_msg(c, DEVUI_LOG_INFO,
            DEVUI_STR("pairing code of the last boot taken back: the link already given still pairs"));
    pair_send_code(c, now);
    pair_emit(c, DEVUI_PAIR_EV_CODE, (uint16_t)(left / 1000u));
}

static int pair_new_code(devui_conn_t *c, uint64_t now);

/* Offline, before any CHALLENGE of this boot (the app asked before the first connection: Improv's fallback, a display),
 * the earlier boot's code is the one handed out, not a new one: what it has left is not known yet (the monotonic clock
 * started again), so the event says DEVUI_PAIR_TTL_S, the most it can have, and the CHALLENGE settles it
 * (pair_server_time). Until 25/10 a new code was born here and gave way to the earlier boot's at the CHALLENGE, and the
 * link handed out offline died at the connection (F2 ble-pos, decision 28 of 25/10). */
static void pair_take_kept_offline(devui_conn_t *c, uint64_t now)
{
    const uint16_t most = (uint16_t)DEVUI_PAIR_TTL_S;
    memcpy(c->pair_code, c->kept_code, sizeof c->pair_code);
    c->pair_expires = now + (uint64_t)most * 1000u;
    c->pair_active = true;
    c->pair_provisional = true; /* kept_code stays, with its end, for the CHALLENGE */
    c->pair_stored = true;      /* the storage has it */
    c->pair_seen = false;
    c->pair_lined = false;
    c->pair_line_wait = false;
    log_msg(c, DEVUI_LOG_INFO,
            DEVUI_STR("pairing code of the last boot handed out offline: the next CHALLENGE says what it has left"));
    pair_emit(c, DEVUI_PAIR_EV_CODE, most);
}

/* SERVER_TIME_MS of a CHALLENGE: the cloud's time for the stored code. The earlier boot's code handed out offline
 * (pair_take_kept_offline) stays when it has more than DEVUI_PAIR_RESEND_MIN_MS left, told again with what it has left
 * (the same code), and goes to the cloud as a reconnection's resend; with less, a new code takes its place (the link
 * handed out would have ended within the minute anyway). A code born offline with no earlier boot's code is the only
 * one: it stays. The active code not stored yet (born before the cloud's time was known) is stored now. */
static void pair_server_time(devui_conn_t *c, uint64_t server_ms)
{
    uint64_t now = now_ms(c), left;
    c->server_offset = server_ms - now; /* modulo 2^64 */
    c->server_known = true;
    left = pair_kept_left(c, now); /* drops a kept code that does not come back */
    if (c->pair_active && c->pair_provisional) {
        c->pair_provisional = false;
        if (left > 0u) {
            c->kept_code[0] = '\0';
            c->pair_expires = now + left;
            log_msg(c, DEVUI_LOG_INFO,
                    DEVUI_STR("pairing code of the last boot still valid: the link handed out offline still pairs"));
            pair_emit(c, DEVUI_PAIR_EV_CODE, (uint16_t)(left / 1000u));
        } else {
            log_msg(c, DEVUI_LOG_WARN,
                    DEVUI_STR("pairing code of the last boot ended while offline: a new one takes its place"));
            c->pair_active = pair_new_code(c, now) == DEVUI_OK;
        }
    } else if (c->pair_active) {
        c->kept_code[0] = '\0'; /* the code the app was told last is the one that goes */
    }
    if (c->pair_active && !c->pair_stored) {
        pair_keep(c);
    }
}

/* A new code: sent if the connection is ready in the limbo, stored, and told to the app. On failure pairing stops. */
static int pair_new_code(devui_conn_t *c, uint64_t now)
{
    int rc = devui_pair_code(&c->hal.crypto, c->pair_code);
    if (rc != DEVUI_OK) {
        c->pair_active = false; /* pairing stops: no code is better than a weak one */
        log_msg(c, DEVUI_LOG_ERROR, DEVUI_STR("pairing code not born: the RNG refused (entropy guard)"));
        if (c->pair_stored) { /* the code it renewed ends now: off the flash too */
            c->pair_stored = false;
            (void)pair_store_write(c, NULL, 0);
        }
        return rc;
    }
    c->pair_expires = now + DEVUI_PAIR_TTL_S * 1000u;
    if (c->server_known || c->pair_provisional) { /* the earlier boot's is over (a renewal of it offline, too) */
        c->kept_code[0] = '\0';
    }
    c->pair_provisional = false;
    c->pair_seen = false;
    c->pair_stored = false;
    c->pair_lined = false; /* the line is the new code's, once it was sent (pair_line) */
    c->pair_line_wait = false;
    pair_keep(c);
    pair_send_code(c, now);
    pair_emit(c, DEVUI_PAIR_EV_CODE, (uint16_t)DEVUI_PAIR_TTL_S);
    return DEVUI_OK;
}

int devui_conn_pair_begin(devui_conn_t *c)
{
    int rc;
    uint64_t now = now_ms(c), left;
    if (c->cfg.proto_1_0) { /* no pairing in 1.0 */
        return DEVUI_ERR_STATE;
    }
    if (owned_now(c)) { /* refused locally (spec §6.4) */
        return DEVUI_ERR_OWNED;
    }
    left = pair_kept_left(c, now);
    if (left > 0u) {
        pair_take_kept(c, now, left);
        return DEVUI_OK;
    }
    if (!c->server_known && c->kept_code[0] != '\0') { /* offline before any CHALLENGE: the earlier boot's code */
        pair_take_kept_offline(c, now);
        return DEVUI_OK;
    }
    rc = pair_new_code(c, now);
    c->pair_active = rc == DEVUI_OK;
    return rc;
}

/* An ERROR 4429 for the last CODE (session 0, its id): more than one CODE a minute (spec §6.4), as after a reboot
 * whose earlier code could not be kept. The code is not dropped: it goes again after RETRY_AFTER_MS (a minute when
 * the cloud gave none, and never sooner than DEVUI_PAIR_RETRY_MIN_MS), so the code on the serial becomes valid instead
 * of waiting for its renewal. */
static void pair_refused(devui_conn_t *c, uint32_t retry_after_ms)
{
    uint32_t wait = retry_after_ms == 0u ? 60000u : retry_after_ms;
    if (!c->pair_active) {
        return;
    }
    wait = wait < DEVUI_PAIR_RETRY_MIN_MS ? DEVUI_PAIR_RETRY_MIN_MS : wait;
    c->pair_retry_at = now_ms(c) + wait;
    c->pair_line_wait = false; /* the cloud does not have it: no line until the resend goes through */
    c->pair_lined = false;  /* and a line already out (a 4429 slower than the wait) goes again then */
    log_msg(c, DEVUI_LOG_WARN,
            DEVUI_STR("pairing code refused with 4429 (one CODE a minute): sent again after RETRY_AFTER_MS"));
}

int devui_conn_pair_confirm(devui_conn_t *c)
{
    if (!c->button_open) {
        return DEVUI_ERR_STATE;
    }
    if (c->presses < 255u) {
        c->presses++;
    }
    c->last_press = now_ms(c);
    return c->presses;
}

/* The contract line of the code sent (a cloud with no CODE_ACK), renewal 10 s before the code ends, the earlier boot's
 * code off the flash once it ran out unused, the code again after a 4429, and the CONFIRM 5 s after the last press or
 * at the window's end. */
static void pair_tick(devui_conn_t *c, uint64_t now)
{
    if (c->pair_line_wait && devui_pair_code_trusted(false, c->pair_cloud_acks, now - c->pair_line_from)) {
        pair_line(c, now);
    }
    if (c->pair_active && now + DEVUI_PAIR_RENEW_BEFORE_MS >= c->pair_expires) {
        (void)pair_new_code(c, now);
    }
    if (c->kept_code[0] != '\0' && c->server_known && !c->pair_active && pair_kept_left(c, now) == 0u &&
        c->store_has_code) {
        (void)pair_store_write(c, NULL, 0); /* the earlier boot's code ran out unused: off the flash */
    }
    if (c->pair_retry_at != 0u && now >= c->pair_retry_at) { /* after a 4429 (pair_refused) */
        c->pair_retry_at = 0;
        if (c->pair_active) {
            pair_send_code(c, now);
        }
    }
    if (c->button_open &&
        ((c->presses > 0 && now - c->last_press >= DEVUI_PAIR_CONFIRM_AFTER_MS) || now >= c->button_end)) {
        c->button_open = false; /* one CONFIRM per BUTTON */
        if (c->presses > 0 && c->state == DEVUI_CONN_READY) {
            uint8_t *p = c->txbuf + DEVUI_HDR_SIZE;
            size_t cap = DEVUI_CONN_CTLBUF - DEVUI_HDR_SIZE, used = 0;
            (void)put_u8(p, cap, &used, DEVUI_TLV_PAIR_OP, DEVUI_PAIR_OP_CONFIRM);
            (void)put_u8(p, cap, &used, DEVUI_TLV_PAIR_PRESSES, c->presses);
            (void)send_ctl(c, DEVUI_T_PAIR, 0, DEVUI_SESSION_CONN, ++c->tx_id, used);
        }
    }
}

/* PAIR_BASE_URL: kept, and stored only when it changes (spec §6.3). Only an https:// URL of printable ASCII. */
static void pair_store_base(devui_conn_t *c, const uint8_t *v, uint16_t n)
{
    uint16_t i;
    if (n < 8 || memcmp(v, "https://", 8) != 0) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("PAIR_BASE_URL ignored: not an https:// URL"));
        return;
    }
    for (i = 0; i < n; i++) {
        if (v[i] < 0x21u || v[i] > 0x7Eu) {
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("PAIR_BASE_URL ignored: a byte outside printable ASCII"));
            return;
        }
    }
    if (strlen(c->pair_base) == n && memcmp(c->pair_base, v, n) == 0) {
        return; /* unchanged: the storage is not written again */
    }
    memcpy(c->pair_base, v, n);
    c->pair_base[n] = '\0';
    if (c->hal.storage.store == NULL ||
        c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_PAIR_BASE_KEY, v, n) != DEVUI_OK) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("PAIR_BASE_URL not stored"));
    }
}

/* The owner a HELLO_ACK (or the 4410) said, stored only when it changes: the next boot compares against it, so PAIRED
 * and UNPAIRED reach a device that rebooted in between (decision of 14/10). */
static void owner_set(devui_conn_t *c, uint8_t owner)
{
    if (c->owner == owner) {
        return;
    }
    c->owner = owner;
    c->owner_stored = c->hal.storage.store != NULL &&
                      c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_OWNER_KEY, &owner, 1) == DEVUI_OK;
    if (!c->owner_stored) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("owner not stored"));
    }
#if DEVUI_VAULT
    if (owner == OWNER_LIMBO && c->vault.on && c->vault.n_acl > 0u) {
        /* back to the limbo: the access list goes (P79 §4); the PSK and the static key stay (it may be on a label) */
        devui_vault_acl_clear(&c->vault, &c->hal);
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("vault: access list erased (back to the limbo)"));
    }
#endif
}

/* The generation of the ownership (spec §13b.1, F2 T6.2), stored only when it changes; 0 erases it (a generation is
 * never 0, so a 0 stored is none). */
static void prefs_drop(devui_conn_t *c);

static void owner_gen_store(devui_conn_t *c, uint32_t gen)
{
    uint8_t b[4];
    if (c->owner_gen == gen) {
        return;
    }
    c->owner_gen = gen;
    devui_put_u32(b, gen);
    if (c->hal.storage.store == NULL ||
        c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_OWNER_GEN_KEY, b, sizeof b) != DEVUI_OK) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("owner generation not stored"));
    }
    dbq_owner_check(c); /* the queue was the old owner's (decision 8 of P82) */
    if (c->contract != NULL) {
        c->contract->ops->owner(c->contract, gen, rnd32(c)); /* and so were the samples (contrato-1.md §5) */
    }
}

/* A log of the signed ownership (F3 T4.6, spec §13c.7): the text (maybe in the flash) and a number in decimal (the
 * generation, or the sequence of an owner key). */
static void log_owner_num(const devui_conn_t *c, devui_log_level_t level, const char *why, uint32_t gen)
{
    char m[112], d[10];
    size_t n = DEVUI_STR_LEN(why), k = 0;
    if (n + sizeof d + 1u > sizeof m) {
        return;
    }
    DEVUI_STR_COPY(m, why, n);
    do {
        d[k++] = (char)('0' + gen % 10u);
        gen /= 10u;
    } while (gen != 0u);
    while (k > 0u) {
        m[n++] = d[--k];
    }
    m[n] = '\0';
    log_msg(c, level, m);
}

/* What the device ignores: a warning. */
static void log_owner_ignored(const devui_conn_t *c, const char *why, uint32_t gen)
{
    log_owner_num(c, DEVUI_LOG_WARN, why, gen);
}

/* How far ahead of the cloud's clock a generation may be and still be one an honest cloud gave (gen_ended), s */
#define RESET_GEN_AHEAD_S 86400u

/* Whether gen is of an ownership a factory reset ended (spec §6.4): up to the one it kept, since the cloud's only rise
 * (max(the last one + 1, its seconds since 1970)). Not only the very one: a reset of B's ownership is also the end of
 * A's, before it, whose OWNER_SIG a gateway may still have. Without owner keys anyone who is the gateway can say any
 * generation, and one no honest cloud gives (more than a day ahead of the clock of this connection's CHALLENGE), kept by
 * a reset, would shut every later owner out: then only that very one is ended. With them, only a signed one is ever
 * kept, and the clock, which is not signed, says nothing. */
static bool gen_ended(const devui_conn_t *c, uint32_t gen)
{
    uint64_t s;
    if (gen == 0u || gen >= c->reset_gen || owner_keys_on(c) || !c->server_known) {
        return gen != 0u && gen <= c->reset_gen;
    }
    s = (now_ms(c) + c->server_offset) / 1000u;
    return s < 1700000000u || c->reset_gen <= s + RESET_GEN_AHEAD_S; /* before 2023: no clock at all */
}

/* A generation from the cloud, with an owner: the event when it differs from the one stored (by equality, never by
 * order: one that comes back with a restored backup is a real change, back to the old owner), and the new one stored
 * only after the event's callback returned, so a device that goes down inside it hears of it again at the next
 * HELLO_ACK. With none stored, the HELLO_ACK only stores it (the first owner, or the first connection of a 1.2); the
 * frame tells it still, since it only goes out on a change made effective. */
static bool owner_gen_seen(devui_conn_t *c, uint32_t gen, bool frame, const uint8_t *sig)
{
    devui_owner_verdict_t v;
    const uint8_t (*keys)[65];
    size_t n;
    if (gen == c->owner_gen) {
        return true; /* the same generation: nothing, neither event nor ERROR */
    }
    if (gen_ended(c, gen)) {
        log_owner_ignored(c, DEVUI_STR("owner ignored (a factory reset ended it): generation "), gen);
        return false; /* the owner a reset ended, told again (a copy): never back */
    }
    /* with the build's owner keys, only a generation signed by the cloud's api counts (F3 T4.6, spec §13c.7) */
    keys = owner_keys(c, &n);
    v = devui_owner_check(&c->hal.crypto, keys, n, c->device_id, c->owner_gen, frame, gen, sig);
    if (v == DEVUI_OWNER_UNSIGNED || v == DEVUI_OWNER_KEY || v == DEVUI_OWNER_SIGNATURE) {
        log_owner_ignored(c,
                          v == DEVUI_OWNER_UNSIGNED ? DEVUI_STR("owner change ignored (unsigned: no OWNER_SIG): generation ")
                          : v == DEVUI_OWNER_KEY
                              ? DEVUI_STR("owner change ignored (key: OWNER_SIG of no owner key of this firmware): "
                                          "generation ")
                              : DEVUI_STR("owner change ignored (signature: OWNER_SIG does not verify): generation "),
                          gen);
        return false; /* no event, nothing stored, no ERROR: the next connection brings the record's again */
    }
    if (c->owner_gen != 0u || frame) {
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("owner changed: OWNER_CHANGED event"));
#if DEVUI_VAULT
        if (c->vault.on) { /* a new owner: the access list goes (P79 §4), before the new owner's sessions */
            devui_vault_acl_clear(&c->vault, &c->hal);
            log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("vault: access list erased (owner changed)"));
        }
#endif
        if (c->ev.owner_changed != NULL) {
            c->ev.owner_changed(c->ev.ctx, gen);
        }
    }
    owner_gen_store(c, gen);
    return true;
}

/* The HELLO_ACK's generation, checked before any frame after it (spec §13b.1). The limbo erases it, so the next pairing
 * is PAIRED, not a change of owner; with an owner, a HELLO_ACK without one (a 1.1 cloud), or with 0, keeps it. True
 * when this HELLO_ACK, with an owner, brought a generation that counts (the one stored, or one that passed
 * devui_owner_check): with the build's owner keys, only a signed one (owner_take). */
static bool owner_gen_hello_ack(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_tlv_t t;
    if (c->cfg.proto_1_0) {
        return false; /* a 1.0 device does not know the TLV */
    }
    if (!c->params.owned) {
        owner_gen_store(c, 0u); /* the limbo */
        prefs_drop(c);          /* and the old owner's preferences with it (P83) */
        return false;
    }
    if (tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_OWNER_GEN, &t) && devui_get_u32(t.value) != 0u) {
        devui_tlv_t s;
        bool signed_ = tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_OWNER_SIG, &s);
        return owner_gen_seen(c, devui_get_u32(t.value), false, signed_ ? s.value : NULL);
    }
    return false;
}

static void owner_unknown_set(devui_conn_t *c, bool unknown); /* below, with the factory reset */

/* The owner this HELLO_ACK says, after its generation (owner_gen_hello_ack, whose result is gen_ok). The limbo, or an
 * owner the device already has, as the cloud says. Out of the limbo (or with none stored), with the build's owner keys
 * (F3 T4.6, answer 25 of 26/10: the change of owner through the limbo needs the OWNER_SIG too), only by a generation
 * that verifies: one unsigned, of an unknown key, that does not verify, or none at all (a cloud without the owner key,
 * or a gateway that forged OWNED) leaves `owner` where it was, in RAM and in the storage, so no PAIRED comes, and the
 * next HELLO_ACK with a signed one gives it; meanwhile the device acts as owned (owned_now). */
static void owner_take(devui_conn_t *c, bool gen_ok)
{
    if (!c->params.owned) {
        c->owner_unsigned = false;
        owner_set(c, OWNER_LIMBO);
        return;
    }
    if (c->owner != OWNER_OWNED && owner_keys_on(c) && !gen_ok) {
        if (!c->owner_unsigned) {
            log_msg(c, DEVUI_LOG_WARN,
                    DEVUI_STR("pairing not taken (no OWNER_GEN with an OWNER_SIG that verifies): no PAIRED until a "
                              "signed generation"));
        }
        c->owner_unsigned = true;
        owner_unknown_set(c, true); /* for a reset after a reboot, before the next HELLO_ACK */
        return;
    }
    c->owner_unsigned = false;
    owner_set(c, OWNER_OWNED);
}

/* The end of the ownership by the HELLO_ACK (F3 T4.9, spec §13c.8, P72 B; answer 2 of 27/10), before anything of it is
 * taken: with the build's owner keys and a generation kept, OWNED = 0 leads to the limbo only with an UNOWN_SIG of that
 * generation or a later one (answer 2 of 27/10: generations only rise; an earlier one is "stale") that verifies. Then
 * the limbo is stored here, before its generation is erased (a write cut in between leaves the limbo, whose generation
 * devui_conn_init drops), and the rest of the HELLO_ACK goes as without the keys (UNPAIRED after READY). Without it, of
 * an unknown key, or one that does not verify: the owner and its generation stay, in RAM and in the storage, and the
 * device logs "unown ignored (<reason>)" and sends no ERROR. The connection goes on with the owner kept (no code, no
 * BUTTON) and no session from the cloud, which has no owner for it, until it drops or the cloud closes it with 4410
 * once it signed the end (§13c.8, C); then the normal backoff. With no generation kept (never a signed one, or in the
 * limbo already), OWNED = 0 ends no signed ownership: no check (answer 25 of 26/10). True when the owner is kept
 * (devui_conn_t.unown_kept). */
static bool unown_kept(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_tlv_t t, s;
    devui_owner_verdict_t v;
    const uint8_t (*keys)[65];
    size_t n;
    if (!owner_keys_on(c) || c->owner_gen == 0u ||
        !tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_OWNED, &t) || t.value[0] != 0u) {
        return false;
    }
    keys = owner_keys(c, &n);
    v = devui_owner_unown_check(&c->hal.crypto, keys, n, c->device_id, c->owner_gen,
                                tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_UNOWN_SIG, &s) ? s.value : NULL);
    if (v == DEVUI_OWNER_OK) {
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("unown verified: back to the limbo"));
        owner_set(c, OWNER_LIMBO); /* first the limbo, then its generation erased (owner_gen_hello_ack) */
        return false;
    }
    log_owner_ignored(c,
                      v == DEVUI_OWNER_UNSIGNED
                          ? DEVUI_STR("unown ignored (unsigned: no UNOWN_SIG): the owner stays; generation ")
                      : v == DEVUI_OWNER_STALE
                          ? DEVUI_STR("unown ignored (stale: UNOWN_SIG of an earlier generation): the owner stays; "
                                      "generation ")
                      : v == DEVUI_OWNER_KEY
                          ? DEVUI_STR("unown ignored (key: UNOWN_SIG of no owner key of this firmware): the owner "
                                      "stays; generation ")
                          : DEVUI_STR("unown ignored (signature: UNOWN_SIG does not verify): the owner stays; "
                                      "generation "),
                      c->owner_gen);
    return true;
}

/* The request to forget the stored network (P88, spec §13c.8, B2), read on the HELLO_ACK before its generation is
 * erased: only on a device that announced FORGET_WIFI, only when this HELLO_ACK takes it from its owner to the limbo
 * (OWNED = 0, the owner it had, and not kept by unown_kept), so the HELLO_ACKs that follow in the limbo, which carry it
 * again, never forget the network a person has just given. With owner keys and a generation kept, only one that
 * verifies (the rules of UNOWN_SIG, devui_owner_unown_wifi_check); without them, as it came. A refused one is logged,
 * never an ERROR, and the limbo goes on with the network kept. */
static bool forget_wifi_taken(devui_conn_t *c, uint8_t was, const uint8_t *payload, size_t len)
{
    devui_tlv_t t, s;
    devui_owner_verdict_t v;
    const uint8_t (*keys)[65] = NULL;
    size_t n = 0;
    if (!forget_wifi_on(c) || was != OWNER_OWNED || c->unown_kept ||
        !tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_OWNED, &t) || t.value[0] != 0u ||
        !tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_UNOWN_WIFI, &s)) {
        return false;
    }
    if (owner_keys_on(c)) {
        keys = owner_keys(c, &n);
    }
    v = devui_owner_unown_wifi_check(&c->hal.crypto, keys, n, c->device_id, c->owner_gen, s.value);
    if (v == DEVUI_OWNER_OK) {
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("unlink asks to forget the stored network (UNOWN_WIFI)"));
        return true;
    }
    log_owner_ignored(c,
                      v == DEVUI_OWNER_STALE   ? DEVUI_STR("forget_wifi ignored (stale): the network stays; generation ")
                      : v == DEVUI_OWNER_KEY   ? DEVUI_STR("forget_wifi ignored (key): the network stays; generation ")
                                               : DEVUI_STR("forget_wifi ignored (signature): the network stays; "
                                                           "generation "),
                      c->owner_gen);
    return false;
}

/* OWNER_KEY (F3 T4.10, spec §13c.8, P72 A1): the cloud's next owner key, signed by one the device has. Its sequence
 * only rises (one not above the kept one is "stale", checked before the P-256). Accepted, the new key is the current
 * one and the one that signed it the second, until the next change; both, with the sequence, go to the storage before
 * they count (a store refused: ignored, "not stored"), and take the place of the build's from then on (also after a
 * reboot). Without owner keys in the build: ignored, as an OWNER_SIG (§4). Any reason to ignore it is logged, never an
 * ERROR (the receiver already refused a malformed one with 4400). It counts in the limbo too: a key is the cloud's, not
 * the owner's. */
static void owner_key_on_frame(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_tlv_t pt, sq, sg;
    devui_owner_verdict_t v;
    const uint8_t (*keys)[65];
    size_t n, signer = 0;
    uint32_t seq;
    uint8_t b[DEVUI_OWNER_KEYS_STORE_MAX], nk = 1;
    if (!owner_keys_on(c)) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("OWNER_KEY ignored: this firmware has no owner key"));
        return;
    }
    /* the receiver required the three, with their sizes */
    if (!tlv_get_in(DEVUI_T_OWNER_KEY, payload, len, DEVUI_TLV_OWNER_KEY_POINT, &pt) ||
        !tlv_get_in(DEVUI_T_OWNER_KEY, payload, len, DEVUI_TLV_OWNER_KEY_SEQ, &sq) ||
        !tlv_get_in(DEVUI_T_OWNER_KEY, payload, len, DEVUI_TLV_OWNER_SIG, &sg)) {
        return;
    }
    seq = devui_get_u32(sq.value);
    keys = owner_keys(c, &n);
    v = devui_owner_key_check(&c->hal.crypto, keys, n, c->device_id, c->okey_seq, seq, pt.value, sg.value, &signer);
    if (v != DEVUI_OWNER_OK) {
        log_owner_ignored(c,
                          v == DEVUI_OWNER_STALE ? DEVUI_STR("owner key ignored (stale: not above the sequence kept): "
                                                             "sequence ")
                          : v == DEVUI_OWNER_KEY
                              ? DEVUI_STR("owner key ignored (key: OWNER_SIG of no owner key of this firmware): "
                                          "sequence ")
                          : v == DEVUI_OWNER_POINT
                              ? DEVUI_STR("owner key ignored (point: not a point of P-256): sequence ")
                              : DEVUI_STR("owner key ignored (signature: OWNER_SIG does not verify): sequence "),
                          seq);
        return;
    }
    devui_put_u32(b, seq);
    memcpy(b + 4, pt.value, 65);
    DEVUI_CONST_READ(b + 69, keys[signer], 65); /* the build's may be in the flash */
    if (memcmp(b + 4, b + 69, 65) != 0) {
        nk = 2; /* the new key, and the one that signed it as the second (a key that renews itself is one) */
    }
    /* not stored, it does not count (the review of 27/10): the next HELLO would say a sequence a reboot takes back,
     * and the cloud, taking it as confirmed, could retire the key the device goes back to; ignored, the cloud sends
     * it again */
    if (c->hal.storage.store == NULL ||
        c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_OWNER_KEYS_KEY, b, 4u + 65u * nk) != DEVUI_OK) {
        log_owner_ignored(c, DEVUI_STR("owner key ignored (not stored): sequence "), seq);
        return;
    }
    memcpy(c->okeys, b + 4, 65u * nk);
    c->n_okeys = nk;
    c->okey_seq = seq;
    log_owner_num(c, DEVUI_LOG_INFO, DEVUI_STR("owner key changed: sequence "), seq);
}

/* The HELLO_ACK's base, taken before READY (and its owner by owner_take, after its generation): the app may ask for a
 * code in the state event. */
static void pair_take_hello_ack(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_tlv_t t;
    if (tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_PAIR_BASE_URL, &t)) {
        pair_store_base(c, t.value, t.len);
    }
    if (!c->params.owned && !c->unown_kept && c->cfg.provision_token != NULL && !c->cfg.proto_1_0) {
        /* the token itself never goes to the log (spec §13c.6) */
        log_msg(c, DEVUI_LOG_INFO,
                DEVUI_STR("in the limbo with a provisioning token: the cloud pairs it if it takes the token (PAIR "
                          "RESULT 0); if not, pair it by the code"));
    }
}

/* After READY: PAIRED or UNPAIRED when this HELLO_ACK's owner differs from the one stored before it (none stored: a
 * first connection, nothing to tell), and the active code on this connection. */
static void pair_after_hello_ack(devui_conn_t *c, uint8_t was)
{
    uint64_t now = now_ms(c);
    if (was == OWNER_LIMBO && c->owner == OWNER_OWNED) {
        pair_emit(c, DEVUI_PAIR_EV_PAIRED, 0);
    } else if (was == OWNER_OWNED && c->owner == OWNER_LIMBO) {
        if (c->forget_wifi && !c->owner_stored) {
            /* P88: the limbo not stored would come back as an owner at the next boot, and the HELLO_ACKs of the limbo
             * (which bring the request again) would forget the network a person gives meanwhile: the network stays */
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("forget_wifi ignored: the limbo was not stored; the network stays"));
            c->forget_wifi = false;
        }
        pair_emit(c, DEVUI_PAIR_EV_UNPAIRED, 0); /* with the request to forget the network, if it came (P88) */
    }
    c->forget_wifi = false; /* only the UNPAIRED of this HELLO_ACK carries it */
    if (owned_now(c) && (c->store_has_code || c->kept_code[0] != '\0')) {
        pair_forget(c); /* paired (here, or while it was off): no code comes back at the next boot */
    }
    if (!c->pair_active) {
        return;
    }
    if (owned_now(c)) { /* a code never goes to an owner */
        c->pair_active = false; /* nor is it renewed for one */
        c->pair_code[0] = '\0';
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("pairing dropped: the device has an owner"));
    } else if (c->pair_sent) {
        return; /* the app asked for a code in the state event: it already went */
    } else if (c->pair_expires > now + DEVUI_PAIR_RESEND_MIN_MS) {
        pair_send_code(c, now); /* the active code, again: more than 60 s left */
    } else {
        (void)pair_new_code(c, now);
    }
}

/* PAIR CODE_ACK (spec §6.4, P63; F2, answer 41 of 25/10): the cloud registered the code in its PAIR_CODE. Only for
 * the active code, sent on this connection, in the limbo: then its contract line at once, if it waits (answer 47; once
 * per code, and not while a 4429 waits for the resend), DEVUI_PAIR_EV_ACCEPTED, with what the code has left, and from
 * here on, in this boot, no line without a CODE_ACK (devui_pair_code_trusted). A
 * CODE_ACK of another code (an earlier one, renewed on the way), with no code sent here or with an owner is ignored and
 * logged, never with the code itself; no ERROR (spec §6.4). */
static void pair_code_ack(devui_conn_t *c, const uint8_t *code)
{
    uint64_t now = now_ms(c);
    if (!c->pair_active || !c->pair_sent) { /* with an owner there is no active code (pair_after_hello_ack) */
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("CODE_ACK ignored: no code sent on this connection"));
        return;
    }
    if (memcmp(code, c->pair_code, 8) != 0) {
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("CODE_ACK ignored: not the active code"));
        return;
    }
    c->pair_cloud_acks = true;
    if (c->pair_line_wait) {
        pair_line(c, now);
    }
    pair_emit(c, DEVUI_PAIR_EV_ACCEPTED,
              now >= c->pair_expires ? 0u : (uint16_t)((c->pair_expires - now) / 1000u));
}

/* PAIR from the cloud: the receiver already checked the side and the TLVs of the operation, and let down only BUTTON,
 * RESULT and CODE_ACK (an unknown PAIR_OP is ignored there, pair_check). */
static void pair_on_frame(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_tlv_t t;
    uint8_t op = tlv_get_in(DEVUI_T_PAIR, payload, len, DEVUI_TLV_PAIR_OP, &t) ? t.value[0] : 0u;
    if (op == DEVUI_PAIR_OP_CODE_ACK) {
        if (tlv_get_in(DEVUI_T_PAIR, payload, len, DEVUI_TLV_PAIR_CODE, &t)) { /* 8 bytes: the receiver checked it */
            pair_code_ack(c, t.value);
        }
    } else if (op == DEVUI_PAIR_OP_BUTTON) {
        uint16_t ttl = tlv_get_in(DEVUI_T_PAIR, payload, len, DEVUI_TLV_PAIR_TTL_S, &t) ? devui_get_u16(t.value) : 0u;
        if (owned_now(c)) { /* BUTTON is for the limbo */
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("BUTTON ignored: the device has an owner"));
            return;
        }
        c->button_open = true;
        c->presses = 0;
        c->last_press = 0;
        c->button_end = now_ms(c) + (uint64_t)ttl * 1000u;
        pair_emit(c, DEVUI_PAIR_EV_BUTTON, ttl);
    } else { /* RESULT */
        uint8_t r = tlv_get_in(DEVUI_T_PAIR, payload, len, DEVUI_TLV_PAIR_RESULT, &t) ? t.value[0] : 0xFFu;
        if (r == 0) {
            /* the owner comes with the HELLO_ACK after the GOAWAY (P35); a reset before it already has one to leave */
            owner_unknown_set(c, true);
            c->pair_active = false; /* paired: the code was used */
            c->pair_code[0] = '\0';
            pair_forget(c);
            log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("paired: the owner comes with the next HELLO_ACK"));
        } else if (r == DEVUI_PAIR_RESULT_KEY_LEVEL) {
            /* F3 T5.5 (§13c.10, P76): the product asks a better-kept key than this build's; the limbo goes on, and so
             * do the codes, as with 1-3 (the same board pairs in a product with no minimum) */
            log_msg(c, DEVUI_LOG_WARN,
                    DEVUI_STR("pairing refused: the key protection is below the product minimum (PAIR_RESULT 4)"));
        } else {
            /* 1-3 change nothing */
            log_hex(c, DEVUI_LOG_WARN, DEVUI_STR("pairing not done: PAIR_RESULT "), r, DEVUI_STR(""));
        }
    }
}

/* --- trust orders (F2 T10.3, spec §13b.6) ------------------------------------------------------------------------ */

#if !DEVUI_TRUST_ORDERS
/* compiled out (DEVUI_TRUST_ORDERS 0): as a firmware without order keys */
int devui_conn_trust_order(devui_conn_t *c, const uint8_t *obj, size_t len)
{
    (void)c, (void)obj, (void)len;
    return DEVUI_ERR_STATE;
}

uint8_t devui_conn_trust_area(const devui_conn_t *c)
{
    (void)c;
    return DEVUI_TRUST_BUILD;
}
#else
static void trust_log(const devui_conn_t *c, const devui_trust_event_t *e)
{
    static const char *const what[] = {"", "applied", "pending (the wait starts)", "refused", "due",
                                       "confirmed by the destination", "returned to the endpoint in use"};
    char m[96];
    size_t n;
    const char *w = (unsigned)e->what < sizeof what / sizeof what[0] ? what[e->what] : "?";
    memcpy(m, "trust order ", 12);
    n = 12;
    m[n++] = (char)('0' + (e->kind <= 9u ? e->kind : 0u));
    m[n++] = ' ';
    while (*w != '\0' && n < sizeof m - 24) {
        m[n++] = *w++;
    }
    if (e->what == DEVUI_TRUST_EV_REFUSED) {
        const char *r = devui_order_reason_name((devui_order_reason_t)e->reason);
        m[n++] = ':';
        m[n++] = ' ';
        while (*r != '\0' && n < sizeof m - 1) {
            m[n++] = *r++;
        }
    }
    m[n] = '\0';
    log_msg(c, e->what == DEVUI_TRUST_EV_REFUSED ? DEVUI_LOG_WARN : DEVUI_LOG_INFO, m);
}

static void trust_emit(devui_conn_t *c, const devui_trust_event_t *e)
{
    trust_log(c, e);
    if (c->ev.trust_order != NULL) {
        c->ev.trust_order(c->ev.ctx, e);
    }
}

static uint64_t trust_floor(const devui_conn_t *c)
{
    int64_t f = c->cfg.clock_floor != NULL ? c->cfg.clock_floor(c->cfg.trust_ctx) : 0;
    return f > 0 ? (uint64_t)f : 0u;
}

int devui_conn_trust_order(devui_conn_t *c, const uint8_t *obj, size_t len)
{
    devui_trust_event_t e;
    devui_order_reason_t r;
    if (!c->trust_on) {
        return DEVUI_ERR_STATE;
    }
    r = devui_trust_order(&c->trust, &c->hal, obj, len, trust_floor(c), &e);
    trust_emit(c, &e);
    return (int)r;
}

uint8_t devui_conn_trust_area(const devui_conn_t *c)
{
    return c->trust_on ? devui_trust_conn_area(&c->trust) : DEVUI_TRUST_BUILD;
}
#endif

/* --- the account's preferences (T20.1 of the time zone, spec §13l, P83) ------------------------------------------ */

static bool prefs_same(const devui_prefs_frame_t *a, const devui_prefs_frame_t *b)
{
    return strcmp(a->time_zone, b->time_zone) == 0 && strcmp(a->posix_tz, b->posix_tz) == 0 &&
           strcmp(a->locale, b->locale) == 0;
}

/* the blob of DEVUI_STORE_PREFS_KEY: each text as u8 length and its bytes */
static size_t prefs_put(uint8_t *b, size_t at, const char *text)
{
    size_t n = strlen(text);
    b[at] = (uint8_t)n;
    memcpy(b + at + 1u, text, n);
    return at + 1u + n;
}

static bool prefs_get(const uint8_t *b, size_t len, size_t *at, char *out, size_t cap)
{
    size_t n;
    if (*at >= len) {
        return false;
    }
    n = b[*at];
    if (n >= cap || len - *at - 1u < n) {
        return false;
    }
    memcpy(out, b + *at + 1u, n);
    out[n] = '\0';
    *at += 1u + n;
    return true;
}

static void prefs_load(devui_conn_t *c)
{
    uint8_t b[DEVUI_PREFS_STORE_MAX];
    size_t len = sizeof b, at = 0;
    devui_prefs_frame_t p;
    if (c->hal.storage.load == NULL ||
        c->hal.storage.load(c->hal.storage.ctx, DEVUI_STORE_PREFS_KEY, b, &len) != DEVUI_OK ||
        (len == 1u && b[0] == 0u)) {
        return; /* none, or erased by the limbo (one byte 0) */
    }
    /* the limbo stored with preferences still there: the 4410 stores the limbo before it erases them, and a power cut
     * in between, or an erase the storage refused, leaves both. They are the old owner's: erased now (once: the next
     * boot finds the byte 0), never loaded, never told (no app is listening yet) */
    if (c->owner == OWNER_LIMBO) {
        static const uint8_t none = 0;
        if (c->hal.storage.store == NULL ||
            c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_PREFS_KEY, &none, 1) != DEVUI_OK) {
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("prefs: the storage did not erase the old owner's preferences"));
        }
        return;
    }
    /* read back by the same rules as the wire's (§13l.2): a value cut or changed in the flash is none, never half */
    if (prefs_get(b, len, &at, p.time_zone, sizeof p.time_zone) &&
        prefs_get(b, len, &at, p.posix_tz, sizeof p.posix_tz) && prefs_get(b, len, &at, p.locale, sizeof p.locale) &&
        at == len && devui_time_zone_ok((const uint8_t *)p.time_zone, strlen(p.time_zone)) &&
        devui_posix_tz_ok((const uint8_t *)p.posix_tz, strlen(p.posix_tz)) &&
        devui_locale_ok((const uint8_t *)p.locale, strlen(p.locale))) {
        c->prefs = p;
        c->has_prefs = true;
    } else {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("prefs: the stored preferences do not read back: none"));
    }
}

bool devui_conn_get_prefs(const devui_conn_t *c, devui_prefs_frame_t *out)
{
    if (!c->has_prefs) {
        return false;
    }
    if (out != NULL) {
        *out = c->prefs;
    }
    return true;
}

int devui_conn_prefs_take(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_prefs_frame_t p;
    uint8_t b[DEVUI_PREFS_STORE_MAX];
    size_t n;
    /* the whole frame or nothing (§13l.2): refused, nothing is kept, applied nor told */
    if (!devui_prefs_parse(payload, len, &p)) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("PREFS refused (4400): the preferences kept stay"));
        return DEVUI_ERR_INVALID;
    }
    if (c->has_prefs && prefs_same(&c->prefs, &p)) {
        return DEVUI_OK; /* the same three: nothing changes, nobody is told */
    }
    c->prefs = p;
    c->has_prefs = true;
    n = prefs_put(b, 0, p.time_zone);
    n = prefs_put(b, n, p.posix_tz);
    n = prefs_put(b, n, p.locale);
    if (c->hal.storage.store == NULL ||
        c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_PREFS_KEY, b, n) != DEVUI_OK) {
        log_msg(c, DEVUI_LOG_WARN,
                DEVUI_STR("prefs: the storage did not keep the preferences (they hold until the next boot)"));
    }
    if (c->ev.prefs != NULL) {
        c->ev.prefs(c->ev.ctx, &c->prefs);
    }
    return DEVUI_OK;
}

static void prefs_forget(devui_conn_t *c)
{
    c->has_prefs = false;
    memset(&c->prefs, 0, sizeof c->prefs);
}

/* The limbo (decision of the coordinator of T23.2, 10/11): with the OWNER_GEN, the old owner's preferences go, from
 * the RAM and the storage (one byte 0: the HAL has no erase), so whoever takes the board next never sees the old
 * owner's zone and language; told with a NULL. Nothing when there are none. */
static void prefs_drop(devui_conn_t *c)
{
    static const uint8_t none = 0;
    if (!c->has_prefs) {
        return;
    }
    prefs_forget(c);
    if (c->hal.storage.store == NULL ||
        c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_PREFS_KEY, &none, 1) != DEVUI_OK) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("prefs: the storage did not erase the old owner's preferences"));
    }
    log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("prefs: the limbo erased the old owner's preferences"));
    if (c->ev.prefs != NULL) {
        c->ev.prefs(c->ev.ctx, NULL);
    }
}

/* DEVUI_STORE_RESET_KEY's flags */
#define RESET_ERASING 0x01u /* the erase began, and its end was not written */
#define RESET_OWED 0x02u    /* the cloud has not confirmed the end of the generation beside it */
#define RESET_NEW_KEY 0x04u /* with RESET_ERASING: the identity key goes with the rest */
#define RESET_UNKNOWN 0x08u /* there is an owner, of a generation the device does not have (owner_unknown) */
#define RESET_FIXED_ID 0x10u /* with RESET_NEW_KEY: the device_id stays all the same (DEVUI_RESET_FIXED_ID) */

static uint8_t reset_load(const devui_storage_t *st, uint32_t *gen)
{
    uint8_t b[DEVUI_RESET_STORE_LEN];
    size_t len = sizeof b;
    *gen = 0u;
    if (st->load == NULL || st->load(st->ctx, DEVUI_STORE_RESET_KEY, b, &len) != DEVUI_OK || len != sizeof b) {
        return 0u;
    }
    *gen = devui_get_u32(b + 1);
    return *gen != 0u ? b[0] : (uint8_t)(b[0] & (0xFFu ^ RESET_OWED));
}

static int reset_store(const devui_storage_t *st, uint8_t flags, uint32_t gen)
{
    uint8_t b[DEVUI_RESET_STORE_LEN];
    b[0] = flags;
    devui_put_u32(b + 1, gen);
    return st->store != NULL ? st->store(st->ctx, DEVUI_STORE_RESET_KEY, b, sizeof b) : DEVUI_ERR;
}

/* What the RAM says of it, to the storage, when it changed. */
static bool reset_keep(devui_conn_t *c)
{
    return reset_store(&c->hal.storage,
                       (uint8_t)((c->reset_owed ? RESET_OWED : 0u) | (c->owner_unknown ? RESET_UNKNOWN : 0u)),
                       c->reset_gen) == DEVUI_OK;
}

/* The cloud told of an owner whose generation the device does not have (PAIR RESULT 0, a pairing unsigned), or brought
 * it, or has no owner. Written once each: a connection that changes nothing writes nothing. */
static void owner_unknown_set(devui_conn_t *c, bool unknown)
{
    if (c->owner_unknown == unknown || c->cfg.proto_1_0) {
        return;
    }
    c->owner_unknown = unknown;
    if (!reset_keep(c) && unknown) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("the new owner was not noted (a factory reset after a reboot, before the "
                                             "next connection, would miss it)"));
    }
}

/* The cloud confirmed the reset, or has another owner: nothing is owed, and the generation that ended stays. Not stored,
 * the next boot asks again. */
static void reset_settled(devui_conn_t *c)
{
    c->reset_owed = false;
    c->reset_limbo = false;
    if (!reset_keep(c)) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("factory reset: its end was not stored (told again after a reboot)"));
    }
}

/* The HELLO_ACK of a device whose factory reset ended an ownership (spec §6.4), before anything of it is taken. While
 * the cloud has not confirmed it:
 *   - OWNED = 0: confirmed, and the limbo goes on as any other. With the build's owner keys, a word not signed
 *     (UNOWN_SIG over the generation that ended, or a later one) gives the limbo too, but the notice stays: a gateway
 *     that forges it never brings the old owner back at the next HELLO_ACK;
 *   - OWNED = 1 with a later generation (signed, with the owner keys): the ownership that ended is over there, and the
 *     new owner is not reset (its generation is not one this device may sign). The connection whose HELLO announced
 *     no session ends, and the next one is this owner's;
 *   - OWNED = 1 with that generation or an earlier one (gen_ended), none, or one that does not verify: the UNPAIR, and
 *     the close with 1000. No READY, no session: nobody opens the device until the cloud says it has no owner. The next
 *     attempt comes with the normal backoff.
 * Once confirmed, only a generation that ended does the same (the confirmation was wrong, a backup restored, a signature
 * replayed); one later, or none, is an owner as any other. The UNPAIR is signed with the generation the cloud has, when
 * it is one that ended (the api checks it against the record's: with a later one it would refuse the notice for ever),
 * and never with one that did not end: a copy of it would reset that owner.
 * True: the connection is closing, and nothing else of this HELLO_ACK counts. */
static bool reset_hello_ack(devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_tlv_t t, s;
    const uint8_t (*keys)[65] = NULL;
    size_t n = 0, used;
    uint32_t gen = 0u, ended = c->reset_gen;
    if (ended == 0u) {
        return false; /* no reset ever ended an ownership here */
    }
    if (owner_keys_on(c)) {
        keys = owner_keys(c, &n);
    }
    if (!tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_OWNED, &t) || t.value[0] == 0u) {
        if (!c->reset_owed) {
            return false; /* the limbo, as any other */
        }
        if (keys != NULL &&
            devui_owner_unown_check(&c->hal.crypto, keys, n, c->device_id, c->reset_gen,
                                    tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_UNOWN_SIG, &s)
                                        ? s.value
                                        : NULL) != DEVUI_OWNER_OK) {
            c->reset_limbo = true;
            log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("factory reset: the cloud has no owner for this device (not signed)"));
            return false;
        }
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("factory reset confirmed: the cloud has no owner for this device"));
        reset_settled(c);
        return false;
    }
    if (tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_OWNER_GEN, &t)) {
        gen = devui_get_u32(t.value);
    }
    if (gen_ended(c, gen)) {
        ended = gen;
    } else if (!c->reset_owed) {
        return false; /* another owner, whose generation goes through the checks of any other */
    } else if (gen != 0u) {
        devui_owner_verdict_t v = DEVUI_OWNER_OK;
        if (keys != NULL) {
            v = devui_owner_check(&c->hal.crypto, keys, n, c->device_id, 0u, false, gen,
                                  tlv_get_in(DEVUI_T_HELLO_ACK, payload, len, DEVUI_TLV_OWNER_SIG, &s) ? s.value : NULL);
        }
        if (v != DEVUI_OWNER_UNSIGNED && v != DEVUI_OWNER_KEY && v != DEVUI_OWNER_SIGNATURE) {
            bool again = !c->reset_limbo; /* this connection's HELLO announced no session */
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("factory reset: the device has another owner in the cloud, not reset"));
            reset_settled(c);
            if (again) {
                c->closing = true;
                c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_NORMAL);
            }
            return again;
        }
    }
    c->reset_limbo = false; /* the cloud has the owner that ended (again): the next HELLO asks for no session */
    used = devui_unpair_payload(&c->hal.crypto, c->device_id, ended, c->txbuf + DEVUI_HDR_SIZE);
    if (used == 0u) {
        log_msg(c, DEVUI_LOG_ERROR, DEVUI_STR("factory reset: the notice was not signed; tried again"));
    } else {
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("factory reset: the cloud is told (signed UNPAIR); nobody opens this "
                                             "device until it confirms"));
        c->unpair_sent = send_ctl(c, DEVUI_T_UNPAIR, 0, DEVUI_SESSION_CONN, ++c->tx_id, used) == DEVUI_OK &&
                         !tx_held(c); /* one the transport refused goes with the close: told at the next connection */
    }
    if (!c->closing) { /* send_ctl may have closed it, with no room */
        c->closing = true;
        c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_NORMAL);
    }
    return true;
}

static void on_control(devui_conn_t *c, const devui_rx_out_t *o)
{
    devui_tlv_t t;
    const devui_hdr_t *h = &o->hdr;
    switch (h->type) {
    case DEVUI_T_CHALLENGE:
        if (c->state != DEVUI_CONN_WAIT_CHALLENGE) {
            c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_BAD_FRAME);
            return;
        }
        (void)tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_NONCE, &t);
        memcpy(c->nonce, t.value, 32);
        (void)tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_CONN_ID, &t);
        memcpy(c->conn_id, t.value, 8);
        /* the receiver let it down only with the three TLVs of the CHALLENGE (spec §4.1) */
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_SERVER_TIME_MS, &t)) {
            pair_server_time(c, devui_get_u64(t.value)); /* the stored code's clock (F2 T12.8) */
        }
        if (c->ev.server_time != NULL && tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_SERVER_TIME_MS, &t)) {
            c->ev.server_time(c->ev.ctx, devui_get_u64(t.value));
        }
        c->rx.cfg.contract = contract_speaks(c); /* this HELLO says it, and its connection's receiver knows the frames */
        if (send_hello(c) != DEVUI_OK) {
            if (!c->closing) { /* a HELLO refused that the backlog cannot hold closed it already */
                c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_NORMAL);
            }
            return;
        }
        c->deadline = now_ms(c) + DEVUI_HANDSHAKE_TIMEOUT_MS;
        set_state(c, DEVUI_CONN_WAIT_HELLO_ACK);
        return;
    case DEVUI_T_HELLO_ACK: {
        uint8_t w[4];
        uint8_t was = c->owner;
        if (c->state != DEVUI_CONN_WAIT_HELLO_ACK) {
            c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_BAD_FRAME);
            return;
        }
        if (reset_hello_ack(c, o->data, o->len)) {
            return; /* a reset the cloud still has to take: told, and closing */
        }
        c->unown_kept = unown_kept(c, o->data, o->len); /* before anything of it is taken (P72 B) */
        c->forget_wifi = forget_wifi_taken(c, was, o->data, o->len); /* before its generation is erased (P88) */
        params_default(c);
        apply_params(c, h->type, o->data, o->len);
        devui_backoff_connected(&c->backoff, now_ms(c));
        c->uploading = false;
        if (c->cfg.bundle != NULL && tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_BUNDLE_STATUS, &t)) {
            if (t.value[0] == 2u /* WANT */) {
                uint32_t off = 0;
                if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_OFFSET, &t)) {
                    off = devui_get_u32(t.value);
                }
                c->uploading = off < c->cfg.bundle_size;
                c->upload_offset = off; /* from the HELLO_ACK */
            } else if (t.value[0] == 4u /* REJECT */) {
                devui_tlv_t r;
                bool why = tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_REFUSAL, &r);
                if (why && r.value[0] == DEVUI_REFUSAL_BAD_SIGNATURE) {
                    /* F3 T4.2 (spec §13c.4): the cloud checked the BUNDLE_SIG and it does not verify */
                    log_msg(c, DEVUI_LOG_WARN,
                            DEVUI_STR("bundle REJECT, REFUSAL 2: the bundle's signature does not verify with an active "
                                      "key of the product (unknown or revoked key, or the bundle changed after it was "
                                      "signed): sign and pack it again"));
                } else if (why && r.value[0] == DEVUI_REFUSAL_LOCKED) {
                    /* F3 T4.3 (spec §13c.5): the product is locked, and this bundle is not one the CLI published signed */
                    log_msg(c, DEVUI_LOG_WARN,
                            DEVUI_STR("bundle REJECT, REFUSAL 1: the product is locked and takes only the bundles its "
                                      "CLI published signed; the cloud serves the product's publication: publish this "
                                      "one signed (devui publish --sign-key) or flash the published one"));
                } else if (why && r.value[0] == DEVUI_REFUSAL_ROLLBACK) {
                    /* F3 T4.4 (spec §13c.5): a signed publication below the product's security version */
                    log_msg(c, DEVUI_LOG_WARN,
                            DEVUI_STR("bundle REJECT, REFUSAL 3: this bundle's security version is below the "
                                      "product's (an old version taken back): flash a newer firmware"));
                } else if (why && r.value[0] == DEVUI_REFUSAL_CLOUD_UI) {
                    /* P84 (spec §13c.5): the product's interface is in the cloud; any bundle of the board is refused,
                     * signed or not, and the connection goes on */
                    log_msg(c, DEVUI_LOG_WARN,
                            DEVUI_STR("bundle REJECT, REFUSAL 4: the product serves its interface from the cloud, so "
                                      "this firmware's UI is not used (the tabs get the product's publication): build "
                                      "it without web/ to save flash"));
                } else if (why) {
                    log_hex(c, DEVUI_LOG_WARN, DEVUI_STR("bundle REJECT, REFUSAL "), r.value[0],
                            DEVUI_STR(" (a reason this SDK does not know)"));
                } else {
                    /* the reason is not on the wire (spec §9): said on the serial so who develops sees it (F2 DP46) */
                    log_msg(c, DEVUI_LOG_WARN,
                            DEVUI_STR("bundle REJECT: the cloud does not take this UI on this connection (a blocked "
                                      "hash or the uploads of the day over; the device page says which)"));
                }
            }
        }
        devui_put_u32(w, c->backoff.window_ms);
        if (c->hal.storage.store != NULL) {
            (void)c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_WINDOW_KEY, w, sizeof w);
        }
        memcpy(c->prev_conn_id, c->conn_id, 8); /* cited by the next connection's HELLO (spec §6.2) */
        c->has_prev = true;
        pair_take_hello_ack(c, o->data, o->len);
        /* before READY: the app erases the old owner's data before ONLINE; the owner after its generation. An
         * OWNED = 0 with no UNOWN_SIG that verifies takes nothing: the owner and its generation stay (P72 B) */
        if (!c->unown_kept) {
            bool gen_ok = owner_gen_hello_ack(c, o->data, o->len);
            owner_take(c, gen_ok);
            if (gen_ok || !c->params.owned) {
                owner_unknown_set(c, false); /* after both are stored: a cut in between leaves it */
            }
        }
#if DEVUI_TRUST_ORDERS
        if (c->trust_on) {
            devui_trust_event_t e;
            if (devui_trust_hello_ack(&c->trust, &c->hal, &e)) { /* the destination tried answered (§13b.6) */
                trust_emit(c, &e);
            }
        }
#endif
        set_state(c, DEVUI_CONN_READY);
        pair_after_hello_ack(c, was);
        if (c->state == DEVUI_CONN_READY) {
            const uint8_t *quota = NULL;
            if (c->rx.cfg.contract && tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_PUBLISH_QUOTA, &t)) {
                quota = t.value;
            }
            contract_online(c, quota);
        }
        if (c->state == DEVUI_CONN_READY && fw_on(c) && c->cfg.fw->link != NULL) {
            c->cfg.fw->link(c->cfg.fw->ctx, c, true); /* the OTA's resume and its confirmation start here (§13m) */
        }
        return;
    }
    case DEVUI_T_PARAMS:
        apply_params(c, h->type, o->data, o->len);
        return;
    case DEVUI_T_SESSION_OPEN: {
        uint8_t role = 0, kind = DEVUI_SESSION_KIND_BROWSER;
        bool reopened = false;
        const uint8_t *user = NULL;
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_ROLE, &t)) {
            role = t.value[0];
        }
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_SESSION_KIND, &t)) {
            kind = t.value[0]; /* 0, 2 or 3: the receiver refused the others (4400) */
        }
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_REOPENED, &t)) {
            reopened = t.value[0] != 0;
        }
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_USER_PSEUDONYM, &t)) {
            user = t.value; /* 8 bytes: the receiver checked the size (§4.1) */
        }
        (void)credit_slot(c, h->session, true);
#if DEVUI_VAULT
        if (c->vault.on) { /* the app sees it once its handshake ends (P79 §3.3) */
            devui_vault_session_open(&c->vault, h->session, role, reopened, user);
            return;
        }
#endif
        contract_session(c, h->session, true, role, kind, user);
        if (c->ev.session != NULL) {
            c->ev.session(c->ev.ctx, h->session, true, role, reopened, user, kind);
        }
        return;
    }
    case DEVUI_T_SESSION_CLOSE: {
        devui_credit_t *s = credit_slot(c, h->session, false);
        if (s != NULL) {
            s->session = 0;
            s->pending = 0;
        }
        contract_closed(c, h->session);
#if DEVUI_VAULT
        if (c->vault.on && !devui_vault_session_close(&c->vault, h->session)) {
            return; /* never told open: never told closed */
        }
#endif
        if (c->ev.session != NULL) {
            c->ev.session(c->ev.ctx, h->session, false, 0, false, NULL, DEVUI_SESSION_KIND_BROWSER);
        }
        return;
    }
    case DEVUI_T_CREDIT:
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_CREDIT_BYTES, &t)) {
            /* never more than is in flight: the receiver refuses that with 4400 (spec §8, F1 T2.3) */
            uint32_t n = devui_get_u32(t.value);
            c->uplink_in_flight -= n;
            txq_flush(c); /* DATA first, before the bundle (§6.10) */
        }
        return;
    case DEVUI_T_GOAWAY:
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_RECONNECT_WITHIN_MS, &t)) {
            uint32_t within = devui_get_u32(t.value);
            within = within > DEVUI_BACKOFF_CEIL_MAX_MS ? DEVUI_BACKOFF_CEIL_MAX_MS : within; /* §6.9 */
            c->goaway_at = now_ms(c) + devui_backoff_uniform(0, within, rnd32(c));
        }
        return;
    case DEVUI_T_ERROR: {
        uint16_t code = 0;
        uint32_t retry = 0;
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_ERROR_CODE, &t)) {
            code = devui_get_u16(t.value);
        }
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_RETRY_AFTER_MS, &t)) {
            retry = devui_get_u32(t.value);
            retry = retry > DEVUI_BACKOFF_CEIL_MAX_MS ? DEVUI_BACKOFF_CEIL_MAX_MS : retry; /* §6.9 */
        }
        c->retry_after_ms = retry;
        if (code == DEVUI_CODE_QUOTA && h->session == DEVUI_SESSION_CONN && c->pair_code_id != 0u &&
            h->id == c->pair_code_id) {
            pair_refused(c, retry); /* the 4429 of the CODE: sent again after the wait (F2 T12.8) */
        }
        if (h->session == DEVUI_SESSION_CONN) {
            call_refused(c, h->id, code, retry); /* the ERROR of a CALL ends it (spec §13f.1) */
            db_refused(c, h->id, code, retry);   /* and a DB's (§13k.1) */
#if DEVUI_FETCH_MAX > 0
            fetch_refused(c, h->id, code, retry); /* and a FETCH's (§13o.2) */
#endif
            if (code == DEVUI_CODE_QUOTA) {
                notify_refused(c, h->id,
                               tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_RETRY_AFTER_MS, &t) ? devui_get_u32(t.value)
                                                                                                  : 0u);
            }
            /* one of the contract above the quota per second (contrato-1.md §7). The month's allowance (QUOTA_KIND 2) is
             * the screen's alone: the samples have a quota of their own, and sending again would only be refused */
            if (code == DEVUI_CODE_QUOTA && contract_is_id(c, h->id) &&
                !(tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_QUOTA_KIND, &t) && t.value[0] == 2u)) {
                c->contract->ops->refused(c->contract, retry);
            }
        }
        if (c->ev.error != NULL) {
            c->ev.error(c->ev.ctx, code, h->session, h->id, retry);
        }
        return;
    }
    case DEVUI_T_BUNDLE_WANT:
        /* the cloud asks for the bundle (after a WAIT, or to resume): from the offset it names (spec §9) */
        if (c->cfg.bundle != NULL && tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_OFFSET, &t)) {
            uint32_t off = devui_get_u32(t.value);
            c->uploading = off < c->cfg.bundle_size;
            c->upload_offset = off; /* from the BUNDLE_WANT */
        }
        return;
    case DEVUI_T_BUNDLE_DONE: {
        uint8_t result = 3;
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_RESULT, &t)) {
            result = t.value[0];
        }
        c->uploading = false;
        if (result == DEVUI_BUNDLE_RESULT_RETRY) {
            /* the cloud's store failed (spec §13j, P81): nothing to do here; after its RETRY_AFTER_MS the cloud asks
             * this connection again with a BUNDLE_WANT from 0 (decision of 04/11), and a drop before that is resumed
             * by the next HELLO. Without RETRY_AFTER_MS (the cloud's ceiling of retries, §13j.3), nobody asks again on
             * this connection, and the next one announces the bundle as always. The connection stays: never closed
             * for it. */
            if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_RETRY_AFTER_MS, &t)) {
                log_msg(c, DEVUI_LOG_WARN,
                        DEVUI_STR("bundle upload: the cloud could not store it (RESULT 5, try later): it asks for "
                                  "it again"));
            } else {
                log_msg(c, DEVUI_LOG_WARN,
                        DEVUI_STR("bundle upload: the cloud could not store it (RESULT 5, try later): not on this "
                                  "connection; the next one announces it again"));
            }
        } else if (result != 0u) { /* F2 DP46: the refusal on the serial, besides the app's event */
            log_hex(c, DEVUI_LOG_WARN, DEVUI_STR("bundle upload refused: RESULT "), result,
                    DEVUI_STR(" (1 hash, 2 too large, 3 invalid, 4 REJECT)"));
        }
        if (c->ev.bundle_done != NULL) {
            c->ev.bundle_done(c->ev.ctx, result);
        }
        return;
    }
    case DEVUI_T_PAIR:
        pair_on_frame(c, o->data, o->len);
        return;
    case DEVUI_T_OWNER_CHANGED:
        if (!c->params.owned) { /* the limbo: out of sequence, as a CONFIRM without BUTTON (spec §13b.1) */
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("OWNER_CHANGED refused in the limbo (4400)"));
            (void)send_error(c, DEVUI_CODE_BAD_FRAME, h->session, h->id);
            return;
        }
        /* the receiver required OWNER_GEN, of 4 bytes and never 0 */
        if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_OWNER_GEN, &t)) {
            devui_tlv_t s;
            bool signed_ = tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_OWNER_SIG, &s);
            bool seen = owner_gen_seen(c, devui_get_u32(t.value), true, signed_ ? s.value : NULL);
            if (seen && c->owner_unsigned) {
                /* an unsigned pairing (owner_take) that now has a generation that verifies: the owner is taken here,
                 * as the next HELLO_ACK would (F3 T4.6, answer 25 of 26/10). Being a frame, OWNER_CHANGED came first
                 * (owner_gen_seen): the owner changed while the device served the unsigned one, whose data goes */
                uint8_t was = c->owner;
                c->owner_unsigned = false;
                owner_set(c, OWNER_OWNED);
                if (was == OWNER_LIMBO) {
                    pair_emit(c, DEVUI_PAIR_EV_PAIRED, 0);
                }
            }
            if (seen) {
                owner_unknown_set(c, false);
            }
        }
        return;
    case DEVUI_T_CALL_REPLY:
        call_reply(c, o->data, o->len);
        return;
    case DEVUI_T_DB_REPLY:
        db_reply(c, o->data, o->len);
        return;
#if DEVUI_FETCH_MAX > 0
    case DEVUI_T_FETCH_REPLY:
        fetch_reply(c, o->data, o->len);
        return;
    case DEVUI_T_FETCH_CHUNK:
        fetch_chunk(c, o->data, o->len);
        return;
#endif
#ifdef DEVUI_DIRECT
    case DEVUI_T_RTC:
        if (c->ev.rtc != NULL) {
            c->ev.rtc(c->ev.ctx, o->hdr.session, o->data, o->len);
        }
        return;
#endif
    case DEVUI_T_OWNER_KEY:
        owner_key_on_frame(c, o->data, o->len);
        return;
    case DEVUI_T_CONTRACT:
    case DEVUI_T_PUBLISH_ACK:
        if (c->contract != NULL) { /* the receiver knows them only with one in use */
            c->contract->ops->frame(c->contract, c, h->type, o->data, o->len);
        }
        return;
    case DEVUI_T_PREFS:
        /* the receiver checked the three (§13l.2); in the limbo the cloud never sends it, and a device that gets one
         * there refuses it and changes nothing, as an OWNER_CHANGED (§13b.1) */
        if (!c->params.owned) {
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("PREFS refused in the limbo (4400)"));
            (void)send_error(c, DEVUI_CODE_BAD_FRAME, h->session, h->id);
            return;
        }
        (void)devui_conn_prefs_take(c, o->data, o->len);
        return;
    case DEVUI_T_PHONE_EVENT:
        phone_on_frame(c, o->data, o->len);
        return;
    case DEVUI_T_FW_OFFER:
    case DEVUI_T_FW_CHUNK:
        /* the firmware update (§13m, P87): the receiver checked the offer's rules and the chunk's window */
        if (fw_on(c) && c->cfg.fw->frame != NULL) {
            c->cfg.fw->frame(c->cfg.fw->ctx, c, h->type, o->data, o->len);
        } else {
            log_hex(c, DEVUI_LOG_INFO, DEVUI_STR("firmware update frame "), h->type,
                    DEVUI_STR(" ignored: this firmware has no devui_ota"));
        }
        return;
    case DEVUI_T_TRUST_ORDER:
        /* the receiver required one ORDER_OBJECT; a refused order is ignored and logged, never an ERROR (§13b.2) */
        if (!c->trust_on) {
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("TRUST_ORDER dropped: this firmware has no order keys (no handler)"));
        }
#if DEVUI_TRUST_ORDERS
        else if (tlv_get_in(h->type, o->data, o->len, DEVUI_TLV_ORDER_OBJECT, &t)) {
            (void)devui_conn_trust_order(c, t.value, t.len);
        }
#endif
        return;
    default:
        return; /* ACK: nothing to do on the device in the F0 */
    }
}

/* CLOCK (P30): the gateway's ms, in the stream between DATA frames. */
static void on_clock(devui_conn_t *c, const uint8_t *buf, size_t len)
{
    devui_tlv_iter_t it;
    devui_tlv_t t;
    devui_tlv_iter_init(&it, buf + DEVUI_HDR_SIZE, len - DEVUI_HDR_SIZE);
    while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
        if (t.type == DEVUI_TLV_GW_CLOCK_MS && t.len == 4) {
            uint32_t gw = devui_get_u32(t.value);
            int64_t off = (int64_t)now_ms(c) - (int64_t)gw;
            if (!c->clock_seen || off < c->clock_offset) {
                c->clock_offset = off; /* a mark read late (a stalled device) never moves it up */
            }
            c->clock_seen = true;
            c->clock_mark = gw;
            return;
        }
    }
}

/* A DATA too old to act on (P30): it left after the last mark, so its age is at most the gateway's time now (as
 * estimated by the smallest offset) minus that mark. Dropped without the callback, with 4408 once per message; its
 * credit was already given back. */
static bool too_old(devui_conn_t *c, const uint8_t *buf)
{
    uint16_t session = devui_get_u16(buf + 2);
    uint32_t id = devui_get_u32(buf + 4);
    bool more = (buf[1] & DEVUI_F_MORE) != 0;
    devui_credit_t *s = credit_slot(c, session, false);
    int64_t age;
    if (s == NULL) {
        return false; /* not an open session: the receiver answers it */
    }
    if (s->dropping && s->drop_id == id) {
        s->dropping = more;
        return true;
    }
    if (!c->clock_seen) {
        return false;
    }
    age = (int64_t)now_ms(c) - c->clock_offset - (int64_t)c->clock_mark;
    if (age <= (int64_t)DEVUI_TTL_MS) {
        return false;
    }
    log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("message too old dropped (4408)"));
    (void)send_error(c, DEVUI_CODE_EXPIRED, session, id);
    s->dropping = more;
    s->drop_id = id;
    return true;
}

#if DEVUI_VAULT
/* A whole DATA of a browser's session in the vault mode (P79 §3.1, §3.3): without E2E, dropped and logged, never to the
 * app; with it, the vault's envelope: the handshake answered (HS2, or an ALERT, as DATA with E2E on the session, through
 * the send queue), the session told open (READY) or closed (a new HS1), an MSG opened and delivered with TEXT from its
 * iflags. The ACK of an ACK_REQ goes for what the vault took (a handshake frame, an MSG delivered), never for a drop. */
static void vault_deliver(devui_conn_t *c, const devui_rx_out_t *o)
{
    devui_vault_rx_t r;
    devui_vault_sess_t *s;
    uint16_t session = o->hdr.session;
    uint8_t *plain, *reply = c->txq + c->txq_len + DEVUI_CONN_TXQ_HDR;
    size_t cap = c->txq_len + DEVUI_CONN_TXQ_HDR < DEVUI_CONN_TXQ ? DEVUI_CONN_TXQ - c->txq_len - DEVUI_CONN_TXQ_HDR : 0u;
    if ((o->hdr.flags & DEVUI_F_E2E) == 0) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("vault: DATA without E2E of a browser's session dropped (never to the app)"));
        return;
    }
    plain = (uint8_t *)CONN_ALLOC(o->len > DEVUI_VAULT_OVERHEAD ? o->len - (DEVUI_VAULT_OVERHEAD - 1u) : 1u);
    if (plain == NULL) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("vault: no memory to open a message: dropped"));
        return;
    }
    if (cap == 0u) {
        reply = plain; /* no room in the queue: the vault can answer nothing (an HS1 gets no HS2, and no ALERT) */
    }
    devui_vault_rx(&c->vault, &c->hal, session, o->hdr.flags, c->cfg.options, o->data, o->len, reply, cap, plain, &r);
    s = devui_vault_sess(&c->vault, session);
    /* the answer first: it was written at the queue's tail, which an app's send from the events below would take */
    if (r.reply_len > 0u && tx_enqueue(c, DEVUI_F_E2E, 0, session, 0, reply, r.reply_len) != DEVUI_OK) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("vault: handshake answer not sent"));
    } else if (r.reply_len == 0u && cap == 0u && r.consumed) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("vault: send queue full: handshake answer dropped"));
    }
    if (r.closed) {
        contract_closed(c, session);
    }
    if (r.closed && c->ev.session != NULL) {
        c->ev.session(c->ev.ctx, session, false, 0, false, NULL, DEVUI_SESSION_KIND_BROWSER);
    }
    if (r.alert == DEVUI_VAULT_ALERT_HANDSHAKE) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("vault: handshake refused (ALERT 1: the PSK, or a MAC)"));
    } else if (r.alert == DEVUI_VAULT_ALERT_ACCESS) {
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("vault: access refused by the access list (ALERT 2)"));
    } else if (r.alert == DEVUI_VAULT_ALERT_NO_KEYS) {
        log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("vault: no keys in this session (ALERT 3)"));
    }
    if (r.drop != NULL) {
        char m[96];
        size_t n = strlen(r.drop);
        memcpy(m, "vault: dropped: ", 16);
        n = n > sizeof m - 17u ? sizeof m - 17u : n;
        memcpy(m + 16, r.drop, n);
        m[16 + n] = '\0';
        log_msg(c, DEVUI_LOG_WARN, m);
    }
    if (r.opened && s != NULL) {
        contract_session(c, session, true, s->role, DEVUI_SESSION_KIND_BROWSER, s->has_user ? s->user : NULL);
    }
    if (r.opened && s != NULL && c->ev.session != NULL) {
        c->ev.session(c->ev.ctx, session, true, s->role, s->reopened, s->has_user ? s->user : NULL,
                      DEVUI_SESSION_KIND_BROWSER);
    }
    if (r.deliver) {
        uint8_t f = (uint8_t)((o->hdr.flags & (DEVUI_F_ACK_REQ | DEVUI_F_REQUEST)) | (r.iflags & DEVUI_F_TEXT));
        if (!contract_takes(c, session, o->hdr.id, f, plain + 1, r.len) && c->ev.data != NULL) {
            c->ev.data(c->ev.ctx, session, o->hdr.id, f, plain + 1, r.len);
        }
    }
    CONN_FREE(plain);
    if ((r.deliver || r.consumed) && (o->hdr.flags & DEVUI_F_ACK_REQ) != 0 &&
        devui_rx_session_is_open(&c->rx, session)) {
        (void)send_ctl(c, DEVUI_T_ACK, 0, session, o->hdr.id, 0);
    }
}

int devui_conn_vault_psk_text(const devui_conn_t *c, char out[DEVUI_VAULT_PSK_TEXT])
{
    if (!c->vault.on) {
        out[0] = '\0';
        return DEVUI_ERR_STATE;
    }
    return devui_vault_psk_encode(&c->hal.crypto, c->vault.psk, out);
}

int devui_conn_vault_enroll(devui_conn_t *c, bool open)
{
    if (!c->vault.on) {
        return DEVUI_ERR_STATE;
    }
    c->vault.enroll = open;
    return DEVUI_OK;
}

int devui_conn_vault_reset(devui_conn_t *c, bool new_psk)
{
    size_t i;
    int rc = DEVUI_OK;
    if (!c->vault.on) {
        return DEVUI_ERR_STATE;
    }
    for (i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
        devui_vault_sess_t *s = &c->vault.sess[i];
        if (s->used) {
            uint16_t session = s->session;
            uint8_t role = s->cloud_role, user[8];
            bool reopened = s->reopened, has_user = s->has_user;
            memcpy(user, s->user, 8);
            /* not a page that closed: its keys ended, and it stays counted (the kind, any but a page's) */
            contract_session(c, session, false, 0, DEVUI_SESSION_KIND_DEVICE, NULL);
            if (devui_vault_session_close(&c->vault, session) && c->ev.session != NULL) {
                c->ev.session(c->ev.ctx, session, false, 0, false, NULL, DEVUI_SESSION_KIND_BROWSER);
            }
            devui_vault_session_open(&c->vault, session, role, reopened, has_user ? user : NULL); /* NONE again */
        }
    }
    devui_vault_acl_clear(&c->vault, &c->hal);
    if (new_psk) {
        uint8_t psk[32], key[32], pub[32], sig[64];
        memcpy(psk, c->vault.psk, 32);
        memcpy(key, c->vault.s, 32);
        memcpy(pub, c->vault.s_pub, 32);
        memcpy(sig, c->vault.sig, 64);
        rc = devui_vault_init(&c->vault, &c->hal, c->device_id, true);
        if (rc != DEVUI_OK) {
            /* the old keys stay: no entropy stores nothing; a store that failed after the PSK's is put back, so the
             * next boot shows the text this one shows */
            memcpy(c->vault.psk, psk, 32);
            memcpy(c->vault.s, key, 32);
            memcpy(c->vault.s_pub, pub, 32);
            memcpy(c->vault.sig, sig, 64);
            if (rc != DEVUI_ERR_NO_ENTROPY && c->hal.storage.store != NULL) {
                (void)c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_VAULT_PSK_KEY, psk, 32);
                (void)c->hal.storage.store(c->hal.storage.ctx, DEVUI_STORE_VAULT_KEY_KEY, key, 32);
            }
        }
        wipe_bytes(psk, sizeof psk);
        wipe_bytes(key, sizeof key);
    }
    log_msg(c, DEVUI_LOG_INFO,
            new_psk ? DEVUI_STR("vault: reset, new PSK and static key") : DEVUI_STR("vault: reset, access list erased"));
    return rc;
}
#endif

void devui_conn_on_message(devui_conn_t *c, const uint8_t *buf, size_t len)
{
    devui_rx_out_t o;
    if (c->state < DEVUI_CONN_WAIT_CHALLENGE || (c->closing && c->state == DEVUI_CONN_WAIT_HELLO_ACK)) {
        return; /* closing before READY (reset_hello_ack): what was on the way is nobody's */
    }
    /* every DATA frame of the cloud gives its room back, whatever becomes of it: a piece kept for reassembly, or a
     * frame refused (4404, 4413, 4400), would otherwise shrink the session's window for good (spec §8) */
    if (c->state == DEVUI_CONN_READY && len >= DEVUI_HDR_SIZE && buf[0] == DEVUI_T_DATA) {
        size_t cost = len - DEVUI_HDR_SIZE; /* at least DEVUI_MIN_FRAME_COST (P29) */
        credit_add(c, devui_get_u16(buf + 2), cost < DEVUI_MIN_FRAME_COST ? DEVUI_MIN_FRAME_COST : cost);
        if (too_old(c, buf)) {
            devui_rx_drop_order(&c->rx); /* nothing comes between an order's pieces (§13b.2) */
            return;
        }
    }
    if (c->state == DEVUI_CONN_READY && len >= DEVUI_HDR_SIZE && buf[0] == DEVUI_T_CLOCK) {
        devui_rx_drop_order(&c->rx); /* not even a CLOCK (§13b.2) */
        on_clock(c, buf, len);
        return;
    }
    /* the 1.0 mode (control of F1 T1.4): PAIR, UNPAIR, OWNER_CHANGED, TRUST_ORDER, OWNER_KEY and PREFS are unknown
     * types there, ignored and logged (P7) */
    if (c->cfg.proto_1_0 && len >= DEVUI_HDR_SIZE && len <= c->rx.cfg.max_rx_frame &&
        (buf[0] == DEVUI_T_PAIR || buf[0] == DEVUI_T_UNPAIR || buf[0] == DEVUI_T_OWNER_CHANGED ||
         buf[0] == DEVUI_T_TRUST_ORDER || buf[0] == DEVUI_T_OWNER_KEY || buf[0] == DEVUI_T_PREFS)) {
        log_hex(c, DEVUI_LOG_INFO, DEVUI_STR("unknown frame type "), buf[0], DEVUI_STR(" ignored (P7)"));
        return;
    }
    devui_rx_feed(&c->rx, buf, len, &o);
    switch (o.kind) {
    case DEVUI_RX_IGNORE:
        if (o.hdr.type == DEVUI_T_PAIR) { /* an operation this version does not know (decision of 14/10) */
            devui_tlv_t t;
            uint8_t op = tlv_get_in(DEVUI_T_PAIR, o.data, o.len, DEVUI_TLV_PAIR_OP, &t) ? t.value[0] : 0u;
            log_hex(c, DEVUI_LOG_INFO, DEVUI_STR("unknown PAIR operation "), op, DEVUI_STR(" ignored (P7)"));
            return;
        }
        if (o.hdr.type == DEVUI_T_TRUST_ORDER) {
            log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("a second TRUST_ORDER on this connection: ignored (DP27 (4))"));
            return;
        }
        if (o.hdr.type == DEVUI_T_FW_CHUNK) {
            log_msg(c, DEVUI_LOG_INFO,
                    DEVUI_STR("FW_CHUNK of another release, or after the window closed: ignored (spec §13m.4)"));
            return;
        }
        log_hex(c, DEVUI_LOG_INFO, DEVUI_STR("unknown frame type "), o.hdr.type, DEVUI_STR(" ignored (P7)"));
        return;
    case DEVUI_RX_PENDING:
        return;
    case DEVUI_RX_ERROR:
        (void)send_error(c, o.code, o.hdr.session, o.hdr.id);
        if (o.hdr.type == DEVUI_T_FW_CHUNK && devui_rx_fw_take_broken(&c->rx) && fw_on(c) &&
            c->cfg.fw->frame != NULL) {
            c->cfg.fw->frame(c->cfg.fw->ctx, c, DEVUI_T_FW_CHUNK, NULL, 0); /* out of the window: it closed (§13m.4) */
        }
        return;
    case DEVUI_RX_CLOSE:
        c->hal.transport.close(c->hal.transport.ctx, o.code);
        return;
    case DEVUI_RX_EMIT: /* SESSION_CLOSE to a SESSION_OPEN refused: not a browser's (4400) or one too many (4429) */
        log_msg(c, DEVUI_LOG_WARN,
                o.code == DEVUI_CODE_QUOTA ? DEVUI_STR("session refused: above EFFECTIVE_SESSIONS (4429)")
                : c->rx.cfg.vault
                    ? DEVUI_STR("session refused: the vault mode serves browser sessions only (SESSION_KIND 0) (4400)")
                    : DEVUI_STR("session refused: only browser, API and device sessions (SESSION_KIND 0, 2, 3) are "
                                "served (4400)"));
        (void)send_u16_tlv(c, o.emit_type, o.hdr.session, ++c->tx_id, DEVUI_TLV_REASON, o.code);
        return;
    case DEVUI_RX_DELIVER:
#if DEVUI_VAULT
        if (c->vault.on) {
            vault_deliver(c, &o);
            return;
        }
#endif
        if (!contract_takes(c, o.hdr.session, o.hdr.id, o.hdr.flags, o.data, o.len) && c->ev.data != NULL) {
            c->ev.data(c->ev.ctx, o.hdr.session, o.hdr.id, o.hdr.flags, o.data, o.len);
        }
        /* not after a SESSION_CLOSE the app sent from the callback (devui_conn_session_close, B18) */
        if ((o.hdr.flags & DEVUI_F_ACK_REQ) != 0 && devui_rx_session_is_open(&c->rx, o.hdr.session)) {
            (void)send_ctl(c, DEVUI_T_ACK, 0, o.hdr.session, o.hdr.id, 0);
        }
        return;
    case DEVUI_RX_CONTROL:
        on_control(c, &o);
        return;
    }
}

/* --- lifecycle ---------------------------------------------------------------------------------------------------- */

static int hex_digit(uint8_t ch)
{
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

bool devui_manifest_names(const uint8_t *manifest, size_t len, const uint8_t hash32[32])
{
    static const char key[] = "\"container_sha256\":\"";
    const size_t kl = sizeof key - 1;
    /* the manifest is read only through DEVUI_CONST_READ, a window at a time: on the ESP8266 it is in the flash
     * (PROGMEM), which a byte read faults (Exception 3, the measurement of 17/10) */
    uint8_t w[65]; /* the key, or the 64 hex digits and the quote after them */
    size_t i, at = 0;
    bool found = false;
    if (manifest == NULL) {
        return false;
    }
    for (i = 0; i + kl <= len; i++) {
        DEVUI_CONST_READ(w, manifest + i, kl);
        if (memcmp(w, key, kl) == 0) {
            if (found) {
                return false; /* twice: which one would the cloud read? */
            }
            found = true;
            at = i + kl;
        }
    }
    if (!found || len - at < 65) {
        return false;
    }
    DEVUI_CONST_READ(w, manifest + at, 65);
    if (w[64] != '"') {
        return false;
    }
    for (i = 0; i < 32; i++) {
        int hi = hex_digit(w[2 * i]), lo = hex_digit(w[2 * i + 1]);
        if (hi < 0 || lo < 0 || (uint8_t)(hi << 4 | lo) != hash32[i]) {
            return false;
        }
    }
    return true;
}

int devui_conn_init(devui_conn_t *c, const devui_hal_t *hal, const devui_conn_config_t *cfg,
                    const devui_conn_events_t *ev)
{
    uint8_t hash[32];
    uint8_t w[4], g[4], pc[PAIR_STORE_LEN], stored = OWNER_NONE;
    size_t wl = sizeof w, bl = DEVUI_PAIR_BASE_MAX, ol = sizeof stored, gl = sizeof g, pcl = sizeof pc;
    int rc;

    memset(c, 0, sizeof *c);
    c->hal = *hal;
    c->cfg = *cfg;
    c->conn_seq = cfg->conn_seq_base; /* the next connection takes the next number */
    if (ev != NULL) {
        c->ev = *ev;
    }
    if (c->cfg.max_sessions > DEVUI_RX_MAX_SESSIONS) {
        c->cfg.max_sessions = (uint8_t)DEVUI_RX_MAX_SESSIONS;
    }
    if (c->cfg.max_tx_msg > DEVUI_CONN_TXQ - DEVUI_CONN_TXQ_HDR) { /* a message must fit in the send queue */
        c->cfg.max_tx_msg = DEVUI_CONN_TXQ - DEVUI_CONN_TXQ_HDR;
    }
    /* a frame the device accepts must fit in its window, or it waits in the cloud until the TTL (seen on 13/10) */
    if (c->cfg.session_window < DEVUI_MIN_FRAME_COST ||
        (c->cfg.max_rx_frame > DEVUI_HDR_SIZE && c->cfg.session_window < c->cfg.max_rx_frame - DEVUI_HDR_SIZE)) {
        return DEVUI_ERR;
    }
    rc = hal->crypto.public_key(hal->crypto.ctx, c->pubkey);
    if (rc != DEVUI_OK) {
        return rc;
    }
    rc = hal->crypto.sha256(hal->crypto.ctx, c->pubkey, sizeof c->pubkey, hash);
    if (rc != DEVUI_OK) {
        return rc;
    }
    memcpy(c->device_id, hash, 16); /* the first 128 bits (D7) */
    devui_b32_device_id(c->device_id, c->device_id_b32);
    {
        /* the identity's contract line, at each start (devui_identity_line): the portal reads it from the USB */
        char line[DEVUI_IDENTITY_LINE_MAX];
        uint8_t ph[32];
        const char *pk = cfg->project_key;
        bool product = pk != NULL && pk[0] != '\0' &&
                       hal->crypto.sha256(hal->crypto.ctx, (const uint8_t *)pk, strlen(pk), ph) == DEVUI_OK;
        if (devui_identity_line(line, c->device_id_b32, c->pubkey, product ? ph : NULL) > 0u) {
            log_msg(c, DEVUI_LOG_INFO, line);
        }
    }
    if (cfg->bundle != NULL) {
        if (cfg->bundle_size > 0xFFFFFFFFu ||
            hal->crypto.sha256(hal->crypto.ctx, cfg->bundle, cfg->bundle_size, c->bundle_hash) != DEVUI_OK ||
            (cfg->manifest != NULL &&
             hal->crypto.sha256(hal->crypto.ctx, cfg->manifest, cfg->manifest_size, c->manifest_hash) != DEVUI_OK)) {
            return DEVUI_ERR;
        }
        /* the hash the manifest names is the container's (F2 T11.2): the SHA-256 is the one above, nothing more */
        if (cfg->manifest != NULL && !devui_manifest_names(cfg->manifest, cfg->manifest_size, c->bundle_hash)) {
            log_msg(c, DEVUI_LOG_ERROR,
                    DEVUI_STR("bundle refused: the manifest's container_sha256 is not the container's SHA-256 "
                              "(devui_bundle.h or the manifest edited by hand, or the two from different packs): pack "
                              "the web folder again"));
            return DEVUI_ERR_MANIFEST;
        }
    }
    devui_backoff_init(&c->backoff);
    if (hal->storage.load != NULL && hal->storage.load(hal->storage.ctx, DEVUI_STORE_WINDOW_KEY, w, &wl) == DEVUI_OK &&
        wl == sizeof w) {
        devui_backoff_set_params(&c->backoff, 0, devui_get_u32(w)); /* the server's window survives reboots */
    }
    if (hal->storage.load != NULL &&
        hal->storage.load(hal->storage.ctx, DEVUI_STORE_PAIR_BASE_KEY, c->pair_base, &bl) == DEVUI_OK &&
        bl <= DEVUI_PAIR_BASE_MAX) {
        c->pair_base[bl] = '\0'; /* the base of the last HELLO_ACK, so a code has its URL before connecting */
    } else {
        c->pair_base[0] = '\0';
    }
    /* the code of an earlier boot (F2 T12.8): taken back only when a CHALLENGE says it is still valid */
    if (hal->storage.load != NULL &&
        hal->storage.load(hal->storage.ctx, DEVUI_STORE_PAIR_CODE_KEY, pc, &pcl) == DEVUI_OK &&
        pcl == sizeof pc && pair_code_ok(pc)) {
        memcpy(c->kept_code, pc, 8);
        c->kept_code[8] = '\0';
        c->kept_end = devui_get_u64(pc + 8);
        c->store_has_code = true;
    }
    /* the owner of the last HELLO_ACK, of this boot or an earlier one (decision of 14/10); a value the SDK never
     * stores is neither the limbo nor an owner, and tells nothing, as none stored */
    if (hal->storage.load != NULL &&
        hal->storage.load(hal->storage.ctx, DEVUI_STORE_OWNER_KEY, &stored, &ol) == DEVUI_OK) {
        c->owner = stored;
    }
    /* the generation of the ownership (spec §13b.1): of the last HELLO_ACK or OWNER_CHANGED with an owner */
    if (hal->storage.load != NULL &&
        hal->storage.load(hal->storage.ctx, DEVUI_STORE_OWNER_GEN_KEY, g, &gl) == DEVUI_OK && gl == sizeof g) {
        c->owner_gen = devui_get_u32(g);
    }
    /* the limbo has no generation (the HELLO_ACK with OWNED = 0 and the 4410 erase it): one stored with the limbo is
     * a write cut in between (power lost after the owner, before its generation), and kept it would be "the same
     * generation" for a forged HELLO_ACK out of the limbo, taken with no OWNER_SIG (F3 T4.6, answer 25 of 26/10) */
    if (c->owner == OWNER_LIMBO) {
        c->owner_gen = 0u;
    }
    /* a factory reset the cloud has not confirmed: what the storage may still have of the owner that ended (a write cut
     * in between) is none */
    if (!cfg->proto_1_0) {
        uint8_t r = reset_load(&hal->storage, &c->reset_gen);
        c->owner_unknown = (r & RESET_UNKNOWN) != 0u;
        if ((r & RESET_OWED) != 0u) {
            c->reset_owed = true;
            c->owner = OWNER_NONE;
            c->owner_gen = 0u;
            log_msg(c, DEVUI_LOG_INFO, DEVUI_STR("factory reset: the cloud has not confirmed it yet"));
        }
    }
    /* the owner keys an OWNER_KEY brought (P72 A1): with a sequence above 0, in place of the build's; a value of
     * another size is none (never half a key) */
    if (hal->storage.load != NULL && cfg->n_owner_keys > 0u && cfg->owner_keys != NULL) {
        uint8_t kb[DEVUI_OWNER_KEYS_STORE_MAX];
        size_t kl = sizeof kb;
        if (hal->storage.load(hal->storage.ctx, DEVUI_STORE_OWNER_KEYS_KEY, kb, &kl) == DEVUI_OK &&
            (kl == 4u + 65u || kl == 4u + 130u) && devui_get_u32(kb) > 0u) {
            c->okey_seq = devui_get_u32(kb);
            c->n_okeys = (uint8_t)((kl - 4u) / 65u);
            memcpy(c->okeys, kb + 4, kl - 4u);
        }
    }
    prefs_load(c); /* the account's preferences of an earlier PREFS (P83): for the local mode and a boot offline */
    if (cfg->host == NULL || strlen(cfg->host) > DEVUI_ORDER_HOST_MAX) {
        return DEVUI_ERR;
    }
    if (cfg->provision_token != NULL && strlen(cfg->provision_token) > DEVUI_PROVISION_TOKEN_MAX) {
        log_msg(c, DEVUI_LOG_ERROR, DEVUI_STR("provisioning token longer than 128 bytes"));
        return DEVUI_ERR; /* never cut: a cut token is no token */
    }
#if DEVUI_TRUST_ORDERS
    memcpy(c->conn_host, cfg->host, strlen(cfg->host) + 1);
#else
    c->conn_host = c->cfg.host; /* the build's endpoint for the program's life: no copy (devui_conn.h) */
#endif
#if !DEVUI_TRUST_ORDERS
    if (cfg->order_keys != NULL) {
        log_msg(c, DEVUI_LOG_WARN,
                DEVUI_STR("trust: order keys given, but the handler is compiled out (DEVUI_TRUST_ORDERS 0)"));
    }
#else
    if (cfg->order_keys != NULL && hal->crypto.verify != NULL) {
        if (devui_trust_init(&c->trust, hal, cfg->order_keys, cfg->host, cfg->root_hashes, cfg->n_root_hashes,
                             c->device_id, cfg->project_key) != DEVUI_OK) {
            log_msg(c, DEVUI_LOG_ERROR,
                    DEVUI_STR("trust: the build's host or roots are out of their bounds (1 to 4 roots)"));
            return DEVUI_ERR;
        }
        if (cfg->order_wait_s != 0) {
            c->trust.wait_s = cfg->order_wait_s;
        }
        if (cfg->order_continuity_s != 0) {
            c->trust.continuity_s = cfg->order_continuity_s;
        }
        c->trust_on = true;
    }
#endif
    /* The HELLO this config makes, at its longest, and its signed transcript with the longest host a connection can
     * have (an order's, with the handler): both must fit txbuf, the frame and the transcript (send_hello), or no
     * connection would ever pass the CHALLENGE (DEVUI_CONN_CTLBUF, 1,024 B: devui_conn.h). Said
     * here, at the start. */
    {
        size_t used = 0;
        size_t host = c->trust_on ? (size_t)DEVUI_ORDER_HOST_MAX : strlen(cfg->host);
        if (!hello_tlvs(c, c->txbuf + DEVUI_HDR_SIZE, HELLO_CAP, &used, true) ||
            TRANSCRIPT_FIXED + host + used > DEVUI_CONN_CTLBUF) {
            log_msg(c, DEVUI_LOG_ERROR,
                    DEVUI_STR("HELLO too long for this build's buffer (DEVUI_CONN_CTLBUF): shorten fw_version or "
                              "project_key, pack the UI without its signature (72 B more) or leave out the "
                              "provisioning token (77 B more)"));
            return DEVUI_ERR;
        }
    }
    if (cfg->vault) {
#if DEVUI_VAULT
        c->vault.enroll = true; /* open by default (P79 §5) */
        rc = devui_vault_init(&c->vault, hal, c->device_id, false);
        if (rc != DEVUI_OK) {
            log_msg(c, DEVUI_LOG_ERROR,
                    rc == DEVUI_ERR_NO_ENTROPY
                        ? DEVUI_STR("vault: no entropy to draw the PSK and the static key (scope §6.12)")
                        : DEVUI_STR("vault: refused (a HAL without x25519 or aead, or the keys could not be stored)"));
            return rc;
        }
#else
        log_msg(c, DEVUI_LOG_ERROR, DEVUI_STR("vault: this build has no vault mode (DEVUI_VAULT 0)"));
        return DEVUI_ERR;
#endif
    }
    params_default(c);
    c->state = DEVUI_CONN_STOPPED;
    return DEVUI_OK;
}

void devui_conn_deinit(devui_conn_t *c)
{
    devui_rx_deinit(&c->rx);
#if DEVUI_VAULT
    wipe_bytes(&c->vault, sizeof c->vault); /* the PSK, the static key and the sessions' keys: the port frees the state */
#endif
}

static void schedule_retry(devui_conn_t *c, uint32_t delay)
{
    c->deadline = now_ms(c) + delay;
    set_state(c, DEVUI_CONN_WAIT_RETRY);
}

void devui_conn_start(devui_conn_t *c, devui_start_reason_t why)
{
    schedule_retry(c, devui_backoff_first(&c->backoff, why, rnd32(c)));
}

void devui_conn_network_back(devui_conn_t *c, devui_start_reason_t why, uint32_t failures_before)
{
    if (c->backoff.failures > failures_before) {
        c->backoff.failures = failures_before;
    }
    if (c->state == DEVUI_CONN_WAIT_RETRY) {
        devui_conn_start(c, why);
    }
}

uint32_t devui_conn_failures(const devui_conn_t *c)
{
    return c->backoff.failures;
}

void devui_conn_postpone(devui_conn_t *c, uint64_t until_ms)
{
    if (c->state == DEVUI_CONN_WAIT_RETRY && c->deadline < until_ms) {
        c->deadline = until_ms;
    }
}

void devui_conn_stop(devui_conn_t *c)
{
    bool connected = c->state >= DEVUI_CONN_CONNECTING;
#if DEVUI_TRUST_ORDERS
    c->trust_quick = false; /* its close is this one's (devui_conn_on_closed returns at once), not the order's */
#endif
    set_state(c, DEVUI_CONN_STOPPED);
    if (connected) {
        c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_NORMAL);
    }
    if (c->contract != NULL) {
        c->contract->ops->offline(c->contract);
    }
    calls_end(c); /* a port may never report this close (devui_conn_on_closed): the calls end here */
    db_end(c);    /* and the requests to the database (the queue's records stay) */
#if DEVUI_FETCH_MAX > 0
    fetch_end(c); /* and the requests through the cloud */
#endif
}

int devui_conn_unpair(devui_conn_t *c)
{
    int rc = DEVUI_ERR_STATE;
    if (c->state == DEVUI_CONN_READY && !c->cfg.proto_1_0) {
        /* signed with the identity key, still here (the caller erases it only after this returns; F3 T4.13, P75) */
        uint8_t payload[DEVUI_UNPAIR_PAYLOAD_LEN];
        /* over the generation kept, when there is one (P78): with a factory identity the same device_id comes back */
        size_t used = devui_unpair_payload(&c->hal.crypto, c->device_id, c->owner_gen, payload);
        if (used == 0) { /* the reset never stays undone: the UNPAIR goes without it, which the cloud may refuse */
            log_msg(c, DEVUI_LOG_ERROR,
                    DEVUI_STR("UNPAIR signature failed: sent without SIGNATURE, the reset goes on"));
        }
        (void)tx_resend(c); /* what the transport refused before goes first, as far as it takes it now */
        memcpy(c->txbuf + DEVUI_HDR_SIZE, payload, used); /* after tx_resend, which builds in txbuf too */
        rc = send_ctl(c, DEVUI_T_UNPAIR, 0, DEVUI_SESSION_CONN, ++c->tx_id, used); /* no answer (§6.4) */
        if (rc == DEVUI_OK && tx_held(c)) {
            rc = DEVUI_ERR; /* kept, not on the wire: the close below drops it (a port that waits never gets here) */
        }
        c->unpair_sent = rc == DEVUI_OK;
    }
    c->pair_active = false;
    c->pair_code[0] = '\0';
    pair_forget(c); /* the factory reset: no code of this identity comes back with the next one */
    prefs_forget(c); /* nor the owner's preferences (§13l.2): the port erases their key with the others */
    c->owner_unsigned = false;
    c->owner_unknown = false; /* devui_reset_begin, before this, had it */
    c->button_open = false;
    if (c->contract != NULL) {
        c->contract->ops->owner(c->contract, 0u, rnd32(c)); /* the samples were the owner's who leaves */
    }
    devui_conn_stop(c); /* then the close with 1000 */
    c->unpair_sent = false;
    return rc;
}

bool devui_reset_keeps_key(const char *key)
{
    /* and the vault's PSK (on a label, maybe) and static key (P79 §4); its access list goes */
    return strcmp(key, DEVUI_STORE_FLOOR_KEY) == 0 || strcmp(key, DEVUI_STORE_OWNER_KEYS_KEY) == 0 ||
           strncmp(key, DEVUI_STORE_TRUST_PREFIX, sizeof DEVUI_STORE_TRUST_PREFIX - 1) == 0 ||
           strcmp(key, DEVUI_STORE_RESET_KEY) == 0 || /* the reset the cloud has not confirmed */
           strcmp(key, "devui.vpsk") == 0 || strcmp(key, "devui.vkey") == 0 ||
           strncmp(key, DEVUI_STORE_FW_PREFIX, sizeof DEVUI_STORE_FW_PREFIX - 1) == 0; /* the OTA's (P87) */
}

static devui_reset_t reset_kind(uint8_t flags)
{
    return (flags & RESET_NEW_KEY) != 0u ? DEVUI_RESET_NEW_KEY
           : (flags & RESET_OWED) != 0u  ? DEVUI_RESET_OWED
                                         : DEVUI_RESET_CLEAN;
}

/* The generation beside the flags is the one the notice is signed with, and what is left of it afterwards: the highest
 * that ended. Only a new identity forgets it: nothing that ended is of that device_id. */
devui_reset_t devui_reset_begin(const devui_storage_t *st, uint8_t how)
{
    uint8_t owner = OWNER_NONE, g[4], kept, flags = RESET_ERASING;
    uint32_t gen, owner_gen = 0u;
    size_t ol = sizeof owner, gl = sizeof g;
    kept = reset_load(st, &gen);
    if (st->load != NULL && st->load(st->ctx, DEVUI_STORE_OWNER_KEY, &owner, &ol) != DEVUI_OK) {
        owner = OWNER_NONE;
    }
    if (st->load != NULL && st->load(st->ctx, DEVUI_STORE_OWNER_GEN_KEY, g, &gl) == DEVUI_OK && gl == sizeof g) {
        owner_gen = devui_get_u32(g);
    }
    if (owner_gen != 0u) {
        gen = owner_gen; /* above the one kept: no other is ever taken (gen_ended) */
    }
    if ((kept & RESET_ERASING) != 0u) {
        flags |= kept & (RESET_NEW_KEY | RESET_OWED); /* cut in the middle: it ends as it began */
        if (owner_gen != 0u && (kept & RESET_NEW_KEY) == 0u) {
            flags |= RESET_OWED; /* asked inside OWNER_CHANGED: the core stored the new owner after it, and that one ends */
        }
    } else if ((kept & RESET_UNKNOWN) != 0u || (how & DEVUI_RESET_UNKNOWN) != 0u ||
               (owner == OWNER_OWNED && owner_gen == 0u)) {
        flags |= RESET_NEW_KEY; /* no generation to sign: that owner stays with the old identity */
    } else if (owner_gen != 0u) { /* and with the limbo beside it, a write cut in between: the cloud knows */
        flags |= RESET_OWED;
    } else if ((how & DEVUI_RESET_PRODUCT) != 0u) {
        flags |= RESET_NEW_KEY; /* no owner left to tell */
    } else if ((kept & RESET_OWED) != 0u) {
        flags |= RESET_OWED; /* a second reset before the cloud confirmed the first: the same notice */
    }
    if ((flags & RESET_NEW_KEY) != 0u && (how & DEVUI_RESET_FIXED_ID) != 0u) {
        flags |= RESET_FIXED_ID;
    }
    if (reset_store(st, flags, gen) != DEVUI_OK && (flags & RESET_OWED) != 0u) {
        return DEVUI_RESET_NEW_KEY; /* the notice would be lost, and the old owner back: another identity instead */
    }
    return reset_kind(flags);
}

devui_reset_t devui_reset_unfinished(const devui_storage_t *st)
{
    uint32_t gen;
    uint8_t flags = reset_load(st, &gen);
    return (flags & RESET_ERASING) != 0u ? reset_kind(flags) : DEVUI_RESET_NONE;
}

int devui_reset_end(const devui_storage_t *st)
{
    uint32_t gen;
    uint8_t flags = reset_load(st, &gen);
    if ((flags & RESET_ERASING) == 0u) {
        return DEVUI_OK;
    }
    if ((flags & RESET_NEW_KEY) != 0u) {
        return reset_store(st, 0u, (flags & RESET_FIXED_ID) != 0u ? gen : 0u);
    }
    return reset_store(st, flags & RESET_OWED, gen);
}

int64_t devui_floor_next(int64_t floor, int64_t not_before, int64_t int_not_after)
{
    int64_t cand = int_not_after != 0 && not_before > int_not_after ? int_not_after : not_before;
    /* floor + 397 days, unless that passes the end of int64_t (no leaf can be beyond it then) */
    if (floor <= INT64_MAX - DEVUI_FLOOR_MAX_RISE_S && not_before > floor + DEVUI_FLOOR_MAX_RISE_S) {
        return floor; /* too far ahead to be vouched for: the leaf is accepted, the floor stays (Q24) */
    }
    return cand > floor ? cand : floor;
}

bool devui_leaf_expired(int64_t not_after, int64_t floor)
{
    return not_after < floor; /* a leaf valid up to the floor itself still passes */
}

bool devui_clock_needs_set(int64_t now_s, int64_t floor_s, uint64_t server_ms)
{
    /* server_ms / 1000 is below 2^54: an int64_t holds it */
    int64_t server_s = (int64_t)(server_ms / 1000u);
    /* the same cap as the floor's (devui_floor_next): floor + 397 days, unless that passes the end of int64_t */
    bool capped = floor_s <= INT64_MAX - DEVUI_FLOOR_MAX_RISE_S && server_s > floor_s + DEVUI_FLOOR_MAX_RISE_S;
    return now_s < floor_s && server_s >= floor_s && !capped;
}

void devui_conn_on_open(devui_conn_t *c)
{
    devui_rx_config_t rc;
    if (c->state != DEVUI_CONN_CONNECTING) {
        return;
    }
    devui_rx_deinit(&c->rx);
    devui_rx_config_default(&rc, DEVUI_ROLE_DEVICE);
    rc.max_rx_frame = c->cfg.max_rx_frame;
    rc.max_rx_msg = c->cfg.max_rx_msg;
    rc.max_sessions = c->cfg.max_sessions;
#if DEVUI_VAULT
    rc.vault = c->vault.on;
    devui_vault_sessions_clear(&c->vault); /* the sessions were the last connection's */
#endif
    devui_rx_init(&c->rx, &rc);
    devui_rx_set_phase(&c->rx, DEVUI_PHASE_HANDSHAKE);
    if (++c->conn_seq == 0) {
        c->conn_seq = 1; /* 0 is no connection: a request copied without its number never matches */
    }
    c->tx_id = 0;
    c->uplink_in_flight = 0;
    c->goaway_at = 0;
    c->closing = false;
    c->unpair_sent = false;
#if DEVUI_TRUST_ORDERS
    c->trust_quick = false;
#endif
    c->uploading = false;
    c->retry_after_ms = 0;
    c->credit_since = 0;
    memset(c->credit, 0, sizeof c->credit);
    c->clock_seen = false; /* each connection has its own gateway clock */
    c->pair_sent = false;  /* the active code goes again with this connection's HELLO_ACK */
    c->pair_code_id = 0;   /* the ids start again: an ERROR of this connection never names a CODE of the last one */
    memset(c->notify_ids, 0, sizeof c->notify_ids); /* nor a NOTIFY; what its 4429 made wait still does */
    c->pair_retry_at = 0;  /* a 4429 waiting: the HELLO_ACK's resend takes its place */
    c->pair_line_wait = false; /* a line waiting for a CODE of the last connection: this one's resend sets it again */
    c->txq_len = 0; /* what waited for the old connection is gone with it (D8: at most once) */
    c->txq_refused = false;
    c->txq_sent = 0; /* and what its transport refused (DEVUI_ERR_AGAIN) */
    c->ctlq_len = 0;
    params_default(c);
    c->deadline = now_ms(c) + DEVUI_HANDSHAKE_TIMEOUT_MS;
    set_state(c, DEVUI_CONN_WAIT_CHALLENGE);
}

void devui_conn_on_closed(devui_conn_t *c, uint16_t code)
{
    uint64_t now = now_ms(c);
    uint32_t delay;
    bool replaced = false;
    devui_rx_deinit(&c->rx);
#if DEVUI_VAULT
    devui_vault_sessions_clear(&c->vault); /* their keys go with the connection */
#endif
    if (c->contract != NULL) {
        c->contract->ops->offline(c->contract); /* the samples with no answer go again on the next one */
    }
    calls_end(c); /* the calls of this connection end: sem_resposta, or not sent (spec §13f.4) */
    db_end(c);    /* and its requests to the database: indisponivel (§13k.1); the queue's head waits for the next one */
#if DEVUI_FETCH_MAX > 0
    fetch_end(c); /* and its requests through the cloud: indisponivel (§13o.2) */
#endif
    c->ctlq_len = 0; /* the frames held for the transport that closed never go (D8: at most once) */
    if (c->txq_sent > 0) {
        txq_pop(c); /* the rest of a message begun on it: the next connection never sends half of one */
    }
    c->closing = false; /* the close it guarded is done: the next connection may be closed again before its on_open */
    if (fw_on(c) && c->cfg.fw->link != NULL) {
        c->cfg.fw->link(c->cfg.fw->ctx, c, false); /* the OTA's confirmation clock stops; the channel mode waits */
    }
    if (c->state == DEVUI_CONN_STOPPED || c->state == DEVUI_CONN_WAIT_RETRY) {
        return;
    }
    c->button_open = false; /* a CONFIRM only goes on the connection its BUTTON came on */
    c->forget_wifi = false; /* P88: the request is of a HELLO_ACK of this connection, never of a 4410's UNPAIRED */
    if (code == DEVUI_CODE_UNLINKED && c->owner == OWNER_OWNED && owner_keys_on(c) && c->owner_gen != 0u) {
        /* P72 B (answer 2 of 27/10): with owner keys and a generation kept, the 4410 is only a notice; the limbo comes
         * by the next HELLO_ACK, with OWNED = 0 and an UNOWN_SIG that verifies (unown_kept). The normal backoff. */
        log_msg(c, DEVUI_LOG_INFO,
                DEVUI_STR("closed with 4410 (unlinked): a notice; the owner stays until a HELLO_ACK with a signed "
                          "unown (UNOWN_SIG)"));
    } else if (code == DEVUI_CODE_UNLINKED && c->owner == OWNER_OWNED && forget_wifi_on(c)) {
        /* P88 (§13c.8, B2): the 4410 says nothing of the network; the HELLO_ACK of the reconnection takes the device to
         * the limbo, with the request to forget it if the owner asked. The normal backoff. */
        log_msg(c, DEVUI_LOG_INFO,
                DEVUI_STR("closed with 4410 (unlinked): a notice; the limbo comes with the next HELLO_ACK"));
    } else if (code == DEVUI_CODE_UNLINKED && c->owner == OWNER_OWNED) {
        owner_set(c, OWNER_LIMBO); /* unlinked by the cloud: back to the limbo with the same key (spec §6.4) */
        owner_gen_store(c, 0u);    /* the next pairing is PAIRED, not a change of owner (§13b.1) */
        prefs_drop(c);             /* the old owner's zone and language go too (P83) */
        /* the retry below is the normal backoff (devui_backoff_closed), so the device can pair again at once */
        pair_emit(c, DEVUI_PAIR_EV_UNPAIRED, 0);
    } else if (code == DEVUI_CODE_UNLINKED && c->owner_unsigned) {
        c->owner_unsigned = false; /* an unsigned pairing (owner_take): never told, so its end is not either */
        owner_set(c, OWNER_LIMBO);
        owner_gen_store(c, 0u);
        prefs_drop(c);
    }
#if DEVUI_TRUST_ORDERS
    if (c->trust_quick) {
        /* a due order, or its return, closed it: the next endpoint at once (trust_try_now), not after the backoff */
        c->trust_quick = false;
        c->goaway_at = 0;
        c->backoff.connected_at = 0;
        delay = devui_backoff_uniform(0, DEVUI_BACKOFF_QUICK_MS, rnd32(c));
    } else
#endif
    if (c->goaway_at != 0) {
        /* GOAWAY: reconnect at the instant drawn inside the window, even if 1012 came first (P15) */
        delay = c->goaway_at > now ? (uint32_t)(c->goaway_at - now) : 0u;
        c->backoff.connected_at = 0;
        c->goaway_at = 0;
    } else if (c->contract != NULL && c->contract->renewing && code != DEVUI_CODE_REPLACED) {
        c->backoff.connected_at = 0;
        delay = devui_backoff_uniform(0, DEVUI_BACKOFF_QUICK_MS, rnd32(c)); /* contract_renew: at once */
    } else if (code == DEVUI_CODE_REPLACED) {
        delay = 600000u; /* clone: wait 10 min (scope §6.6) */
        log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("DUPLICATE: connection replaced by another device with the same identity"));
        replaced = true;
    } else {
        delay = devui_backoff_closed(&c->backoff, now, code, c->retry_after_ms, rnd32(c));
    }
    if (c->contract != NULL) {
        c->contract->renewing = false;
    }
    c->retry_after_ms = 0;
    c->reconnects++;
    schedule_retry(c, delay);
    if (replaced && c->ev.replaced != NULL) {
        c->ev.replaced(c->ev.ctx); /* after the state(WAIT_RETRY): the port's OFFLINE comes first (decision 29) */
    }
}

#if DEVUI_TRUST_ORDERS
/* The wait ended, or the trial did (the return): the next endpoint, area, is tried at once (decisions of 23/10, after
 * the T10.5 rehearsal, where the first attempt waited the backoff, 79.8 s, and a MOVE with RETURN_AFTER_MIN 1 returned
 * without trying; the return the same, by the same rule). A connection up now to another area (the endpoint in use at
 * the end of the wait; a handshake with the destination at the return, whose HELLO_ACK no longer confirms anything)
 * ends, and the next one skips the backoff: U[0, 2 s], the least that keeps the devices of a project from arriving at
 * the same instant. The count of failures starts over (it is another server), and the minutes of the return count
 * from the first attempt to the destination, when its connection begins (devui_trust_connecting): a reboot in the
 * U[0, 2 s] before it counts nothing (decision 12 of 24/10). */
static void trust_try_now(devui_conn_t *c, uint64_t now, uint8_t area)
{
    c->backoff.failures = 0;
    if (c->state == DEVUI_CONN_WAIT_RETRY) {
        uint64_t at = now + devui_backoff_uniform(0, DEVUI_BACKOFF_QUICK_MS, rnd32(c));
        if (c->deadline > at) {
            c->deadline = at;
        }
    } else if (c->state >= DEVUI_CONN_CONNECTING && devui_trust_conn_area(&c->trust) != area) {
        c->trust_quick = true; /* devui_conn_on_closed */
        if (!c->closing) {
            c->closing = true;
            c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_NORMAL);
        }
    }
}
#endif

/* Sends bundle chunks while the uplink window has room, keeping DEVUI_UPLOAD_RESERVE for the app's DATA, which
 * goes first (spec §9). Each chunk is only bytes of the container, its offset implicit (P14). */
static void upload_some(devui_conn_t *c)
{
    /* a chunk is built in txbuf (the bundle may live in the flash, read through DEVUI_CONST_READ): it fits there */
    size_t chunk_max = (c->params.max_tx_frame < DEVUI_CONN_CTLBUF ? (size_t)c->params.max_tx_frame : DEVUI_CONN_CTLBUF) -
                       DEVUI_HDR_SIZE;
    int rc;
    if (c->txq_len > 0) {
        uint8_t flags;
        bool reply;
        uint16_t session;
        uint32_t rid;
        size_t len;
        txq_item(c->txq, &flags, &reply, &session, &rid, &len);
        if (txq_is_call(c->txq) || (uint64_t)c->uplink_in_flight + len <= c->params.uplink_window) {
            return; /* a message the window takes, or a CALL, is still waiting: the transport refused it, and it goes
                     * first */
        }
    }
    while (c->uploading && c->upload_offset < c->cfg.bundle_size && !tx_held(c)) {
        uint64_t room = c->params.uplink_window > c->uplink_in_flight + DEVUI_UPLOAD_RESERVE
                            ? (uint64_t)c->params.uplink_window - c->uplink_in_flight - DEVUI_UPLOAD_RESERVE
                            : 0u;
        size_t n = c->cfg.bundle_size - c->upload_offset;
        if (n > chunk_max) {
            n = chunk_max;
        }
        if (n > room) {
            n = (size_t)room;
        }
        if (n == 0) {
            return; /* wait for CREDIT */
        }
        DEVUI_CONST_READ(c->txbuf + DEVUI_HDR_SIZE, c->cfg.bundle + c->upload_offset, n); /* in the flash, maybe */
        rc = send_built(c, DEVUI_T_BUNDLE_CHUNK, 0, DEVUI_SESSION_CONN, c->tx_id + 1u, n);
        if (rc == DEVUI_ERR_AGAIN) {
            return; /* nothing went: the same bytes, with the same id, at the next tick */
        }
        c->tx_id++;
        if (rc != DEVUI_OK) {
            return;
        }
        c->upload_offset += (uint32_t)n;
        c->uplink_in_flight += (uint32_t)n;
        devui_rx_note_sent(&c->rx, DEVUI_SESSION_CONN, (uint32_t)n);
    }
}

void devui_conn_tick(devui_conn_t *c)
{
    uint64_t now = now_ms(c);
    dbq_owner_check(c); /* a generation the storage brought, or one set while offline */
    contract_turn(c);
    if (c->state != DEVUI_CONN_STOPPED) {
        pair_tick(c, now);
    }
    if (c->state != DEVUI_CONN_STOPPED && fw_on(c) && c->cfg.fw->tick != NULL) {
        c->cfg.fw->tick(c->cfg.fw->ctx, c, now); /* the OTA's states, progress and confirmation (§13m) */
    }
#if DEVUI_TRUST_ORDERS
    if (c->state != DEVUI_CONN_STOPPED && c->trust_on) {
        devui_trust_event_t e;
        if (devui_trust_tick(&c->trust, &c->hal, now, &e)) {
            trust_emit(c, &e);
            if (e.what == DEVUI_TRUST_EV_DUE && c->trust.trial) {
                trust_try_now(c, now, c->trust.pending_area);
            } else if (e.what == DEVUI_TRUST_EV_RETURNED) { /* the trial's minutes ran out: back at once */
                trust_try_now(c, now, c->trust.active);
            }
        }
    }
#endif
    switch (c->state) {
    case DEVUI_CONN_WAIT_RETRY:
        if (now >= c->deadline) {
            c->deadline = now + DEVUI_HANDSHAKE_TIMEOUT_MS;
            set_state(c, DEVUI_CONN_CONNECTING);
            {
#if DEVUI_TRUST_ORDERS
                const char *host = c->trust_on ? devui_trust_connecting(&c->trust, &c->hal) : c->cfg.host;
#else
                const char *host = c->cfg.host;
#endif
#if DEVUI_TRUST_ORDERS
                memcpy(c->conn_host, host, strlen(host) + 1); /* both at most DEVUI_ORDER_HOST_MAX (init) */
#else
                c->conn_host = host;
#endif
            }
            if (c->hal.transport.connect(c->hal.transport.ctx, c->conn_host, c->device_id_b32) != DEVUI_OK) {
                devui_conn_on_closed(c, 0);
            }
        }
        return;
    case DEVUI_CONN_CONNECTING:
    case DEVUI_CONN_WAIT_CHALLENGE:
    case DEVUI_CONN_WAIT_HELLO_ACK:
        (void)tx_resend(c); /* an ERROR the transport refused in the handshake */
        if (now >= c->deadline) {
            c->deadline = UINT64_MAX; /* close once; the port reports the close */
            c->closing = true;        /* and nothing else closes it again (trust_try_now, ctlq_keep) */
            log_msg(c, DEVUI_LOG_WARN, DEVUI_STR("handshake timeout"));
            c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_NORMAL);
        }
        return;
    case DEVUI_CONN_READY:
        calls_tick(c, now);
        if (c->state != DEVUI_CONN_READY) {
            return; /* a call's callback stopped it: nothing more to the transport it closed */
        }
        db_tick(c, now);
#if DEVUI_FETCH_MAX > 0
        fetch_tick(c, now);
#endif
        if (c->state != DEVUI_CONN_READY) {
            return; /* a request's callback stopped it */
        }
        txq_flush(c);
        upload_some(c);
        if (c->credit_since != 0 && now - c->credit_since >= DEVUI_CREDIT_FLUSH_MS) {
            credit_flush_all(c);
        }
        if (c->goaway_at != 0 && now >= c->goaway_at && !c->closing) {
            c->closing = true; /* close once; the port reports the close */
            c->hal.transport.close(c->hal.transport.ctx, DEVUI_CODE_GOING_AWAY);
        }
        return;
    case DEVUI_CONN_STOPPED:
    default:
        return;
    }
}

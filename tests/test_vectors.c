/* Runs the devui.1 conformance vectors (thingface-hub/docs/protocol/vectors) against the C core.
 * Usage: test_vectors <path to devui-1.vec>
 * Every reaction of the engine is printed in the vector syntax and compared as text with the expect lines.
 * The `browser` cases are the JS lib's receiver (P19): skipped here. The `order` cases are the handler of the trust
 * orders (devui_order_check, F2 T10.3), with the P-256 of OpenSSL (tests/p256.c); a build without OpenSSL skips them,
 * and says so. The `owner` cases are the rule of the signed ownership generation (devui_owner_check, F3 T4.6), and
 * since the P72 (F3 T4.9, T4.10, spec §13c.8) the steps unown (devui_owner_unown_check), wifi (P88,
 * devui_owner_unown_wifi_check) and key
 * (devui_owner_key_check), with the same P-256; without OpenSSL they are skipped too. The `unpair` cases (F3 T4.13,
 * spec §13c.9, P75) are the signed UNPAIR: sign and send by devui_unpair_payload with the vectors' identity key and the
 * deterministic ECDSA of RFC 6979 (as the ports' sign), so the signature comes out byte for byte; and unpair, the api's
 * rule, against the message of devui_unpair_message (the device's side of what the api checks). Without OpenSSL they
 * are skipped too. The `user` cases (T20.1 of the time zone, spec §13l.4, P83) are what the JS lib does with the
 * preferences of the portal's port and of the local mode's env, with no frame: skipped here, as the server skips them;
 * the role must still be known, so that a vectors file with a role nobody knows fails. */

#include "devui/devui_conn.h"
#include "devui/devui_order.h"
#include "devui/devui_owner.h"
#include "devui/devui_proto.h"
#include "devui/devui_rx.h"
#if DEVUI_VEC_OPENSSL
#include "p256.h"
#endif

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINE 20000
#define MAX_SESSIONS 16

typedef struct {
    char name[128];
    char role[16];
    devui_rx_config_t cfg;
    devui_phase_t phase;
    uint16_t sessions[MAX_SESSIONS];
    int n_sessions;
    /* "sent <session> <bytes>": what this side already sent, not yet credited (cloud: to a session; device: on the
     * connection, session 0) */
    uint16_t sent_session[MAX_SESSIONS];
    uint32_t sent_bytes[MAX_SESSIONS];
    int n_sent;
    devui_rx_t rx;
    int rx_ready;
    int n_recv;
    char actual[MAX_LINE];
    int actual_pending; /* the reaction of the last recv still waits for its expect */
    int failed;
    /* the role `order`: the device's state of the directives (vectors/README.md) */
    uint8_t okeys[3][65];
    uint8_t odevice[16];
    char oproject[80];
    int ohas_project;
    char ohost[260];
    uint8_t oroots[4][32];
    size_t on_roots;
    uint32_t oseq;
    uint64_t ofloor;
    int ocontinuity;
    int opending;
    uint8_t opending_id[32];
    uint8_t opending_signers;
    /* the role `owner` (F3 T4.6): the owner keys, the device_id (odevice) and the stored generation */
    uint8_t wkeys[DEVUI_OWNER_KEYS_MAX][65];
    size_t wn_keys;
    uint32_t wstored;
    uint32_t wkeyseq; /* P72: the OWNER_KEY sequence kept (keyseq) */
    /* the role `unpair` (F3 T4.13, P75): the identity key (secret, pubkey or none), the device_id (odevice), the lock */
    uint8_t usecret[32];
    uint8_t upub[65];
    int uhas_pub;
    int ulocked;
    uint32_t ugen;      /* P78: the ownership generation (gen): the one the device keeps and signs, the record's */
    int ureset_before;  /* P78: a reset of this device_id was taken before (reset-before) */
    /* the role device (P87, spec §13m.4): the last FW_WANT the board sent on this connection (fwwant), if any */
    int fw_want;
    uint32_t fw_release, fw_offset, fw_credit;
} vcase_t;

static int total, passed, skipped, skipped_order, skipped_cloud, skipped_user;

static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    e = s + strlen(s);
    while (e > s && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ')) {
        *--e = '\0';
    }
    return s;
}

static size_t unhex(const char *s, uint8_t *out, size_t cap, int *ok)
{
    size_t n = 0;
    int hi = -1;
    *ok = 1;
    if (strcmp(s, "-") == 0) {
        return 0;
    }
    for (; *s != '\0'; s++) {
        int v;
        if (*s == ' ') {
            continue;
        }
        if (!isxdigit((unsigned char)*s)) {
            *ok = 0;
            return 0;
        }
        v = isdigit((unsigned char)*s) ? *s - '0' : (tolower((unsigned char)*s) - 'a' + 10);
        if (hi < 0) {
            hi = v;
        } else {
            if (n >= cap) {
                *ok = 0;
                return 0;
            }
            out[n++] = (uint8_t)(hi * 16 + v);
            hi = -1;
        }
    }
    if (hi >= 0) {
        *ok = 0;
    }
    return n;
}

static void append_hex(char *dst, size_t cap, const uint8_t *p, size_t n)
{
    size_t used = strlen(dst), i;
    if (n == 0) {
        if (used + 1 < cap) {
            strcat(dst, "-");
        }
        return;
    }
    for (i = 0; i < n && used + 2 < cap; i++) {
        sprintf(dst + used, "%02x", p[i]);
        used += 2;
    }
}

static void fail(vcase_t *c, const char *expected, const char *actual)
{
    if (!c->failed) {
        fprintf(stderr, "FAIL %s\n", c->name);
    }
    fprintf(stderr, "  expected: %s\n  actual:   %s\n", expected, actual);
    c->failed = 1;
}

static void describe(vcase_t *c, const devui_rx_out_t *o)
{
    char *a = c->actual;
    unsigned long id = (unsigned long)o->hdr.id;
    unsigned s = o->hdr.session;
    a[0] = '\0';
    switch (o->kind) {
    case DEVUI_RX_IGNORE:
        strcpy(a, "ignore");
        break;
    case DEVUI_RX_PENDING:
        strcpy(a, "pending");
        break;
    case DEVUI_RX_DELIVER:
        sprintf(a, "deliver session=%u id=%lu flags=%02x data=", s, id, o->hdr.flags);
        append_hex(a, MAX_LINE, o->data, o->len);
        break;
    case DEVUI_RX_CONTROL: {
        devui_tlv_iter_t it;
        devui_tlv_t t;
        if (o->hdr.type == DEVUI_T_FW_CHUNK) { /* the window's rule took it (§13m.4): its bytes go to devui_ota */
            sprintf(a, "fwchunk release=%lu offset=%lu data=", (unsigned long)devui_get_u32(o->data),
                    (unsigned long)devui_get_u32(o->data + 4));
            append_hex(a, MAX_LINE, o->data + 8, o->len - 8);
            break;
        }
        if (o->hdr.type == DEVUI_T_FETCH_CHUNK) { /* the form took it (§13o.4): its window is the module's */
            sprintf(a, "fetchchunk id=%lu offset=%lu data=", (unsigned long)devui_get_u32(o->data),
                    (unsigned long)devui_get_u32(o->data + 4));
            append_hex(a, MAX_LINE, o->data + 8, o->len - 8);
            break;
        }
        sprintf(a, "control type=%02x session=%u id=%lu", o->hdr.type, s, id);
        devui_tlv_iter_init(&it, o->data, o->len);
        while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
            if (devui_tlv_allowed(o->hdr.type, t.type)) {
                sprintf(a + strlen(a), " tlv=%02x:", t.type);
                append_hex(a, MAX_LINE, t.value, t.len);
            }
        }
        break;
    }
    case DEVUI_RX_EMIT: {
        uint8_t le[2];
        devui_put_u16(le, o->code);
        sprintf(a, "emit type=%02x session=%u tlv=%02x:", o->emit_type, s, DEVUI_TLV_REASON);
        append_hex(a, MAX_LINE, le, 2);
        break;
    }
    case DEVUI_RX_ERROR:
        sprintf(a, "error code=%u session=%u id=%lu", o->code, s, id);
        break;
    case DEVUI_RX_CLOSE:
        sprintf(a, "close code=%u", o->code);
        break;
    }
}

static void finish_recv(vcase_t *c)
{
    if (c->actual_pending) {
        fail(c, "(nenhum expect)", c->actual);
        c->actual_pending = 0;
    }
}

static void end_case(vcase_t *c)
{
    finish_recv(c);
    if (c->n_recv == 0) {
        fail(c, "(pelo menos um recv)", "(nenhum)");
    }
    if (c->rx_ready) {
        devui_rx_deinit(&c->rx);
    }
    total++;
    passed += !c->failed;
}

static void start_rx(vcase_t *c)
{
    int i;
    devui_rx_init(&c->rx, &c->cfg);
    devui_rx_set_phase(&c->rx, c->phase);
    for (i = 0; i < c->n_sessions; i++) {
        if (!devui_rx_open_session(&c->rx, c->sessions[i])) {
            fail(c, "(sessão aberta)", "devui_rx_open_session falhou");
        }
    }
    for (i = 0; i < c->n_sent; i++) {
        devui_rx_note_sent(&c->rx, c->sent_session[i], c->sent_bytes[i]);
    }
    if (c->fw_want) {
        devui_rx_fw_want(&c->rx, c->fw_release, c->fw_offset, c->fw_credit);
    }
    c->rx_ready = 1;
}

static void do_recv(vcase_t *c, const char *hex)
{
    static uint8_t tmp[70000];
    uint8_t *buf;
    int ok;
    size_t n = unhex(hex, tmp, sizeof tmp, &ok);
    finish_recv(c);
    c->n_recv++;
    if (!ok) {
        fail(c, "(hex válido)", hex);
        return;
    }
    /* Exactly n bytes on the heap, so AddressSanitizer catches a read one byte past the frame. */
    buf = (uint8_t *)malloc(n > 0 ? n : 1);
    if (buf == NULL) {
        fail(c, "(memória)", "malloc falhou");
        return;
    }
    memcpy(buf, tmp, n);
    if (strcmp(c->role, "codec") == 0) {
        devui_hdr_t h;
        if (!devui_hdr_decode(buf, n, &h)) {
            strcpy(c->actual, "error code=4400 session=0 id=0");
        } else {
            sprintf(c->actual, "frame type=%02x flags=%02x session=%u id=%lu payload=", h.type, h.flags,
                    (unsigned)h.session, (unsigned long)h.id);
            append_hex(c->actual, MAX_LINE, buf + DEVUI_HDR_SIZE, n - DEVUI_HDR_SIZE);
        }
    } else {
        devui_rx_out_t o;
        if (!c->rx_ready) {
            start_rx(c);
        }
        devui_rx_feed(&c->rx, buf, n, &o);
        describe(c, &o);
    }
    free(buf);
    c->actual_pending = 1;
}

/* codec: walks a TLV payload and lists every TLV, unknown ones included. */
static void do_parse(vcase_t *c, const char *hex)
{
    static uint8_t tmp[70000];
    uint8_t *buf;
    int ok, any = 0;
    size_t n = unhex(hex, tmp, sizeof tmp, &ok);
    devui_tlv_iter_t it;
    devui_tlv_t t;
    devui_tlv_status_t st;

    finish_recv(c);
    c->n_recv++;
    if (!ok) {
        fail(c, "(hex válido)", hex);
        return;
    }
    buf = (uint8_t *)malloc(n > 0 ? n : 1);
    if (buf == NULL) {
        fail(c, "(memória)", "malloc falhou");
        return;
    }
    memcpy(buf, tmp, n);
    strcpy(c->actual, "tlvs");
    devui_tlv_iter_init(&it, buf, n);
    while ((st = devui_tlv_next(&it, &t)) == DEVUI_TLV_OK) {
        sprintf(c->actual + strlen(c->actual), " tlv=%02x:", t.type);
        append_hex(c->actual, MAX_LINE, t.value, t.len);
        any = 1;
    }
    if (st == DEVUI_TLV_TRUNCATED) {
        strcpy(c->actual, "truncated");
    } else if (!any) {
        strcpy(c->actual, "tlvs -");
    }
    free(buf);
    c->actual_pending = 1;
}

/* order: the object against the state of the directives, as `accept ...` or `refuse <reason>` */
static void do_order(vcase_t *c, const char *hex)
{
#if DEVUI_VEC_OPENSSL
    static uint8_t tmp[70000];
    uint8_t *buf;
    int ok;
    size_t n = unhex(hex, tmp, sizeof tmp, &ok);
    devui_crypto_t crypto;
    devui_order_state_t st;
    devui_order_result_t res;

    finish_recv(c);
    c->n_recv++;
    if (!ok) {
        fail(c, "(hex válido)", hex);
        return;
    }
    buf = (uint8_t *)malloc(n > 0 ? n : 1); /* exactly n bytes: AddressSanitizer catches a read past the object */
    if (buf == NULL) {
        fail(c, "(memória)", "malloc falhou");
        return;
    }
    memcpy(buf, tmp, n);
    memset(&crypto, 0, sizeof crypto);
    crypto.sha256 = test_p256_sha256;
    crypto.verify = test_p256_verify;
    memset(&st, 0, sizeof st);
    st.keys = (const uint8_t(*)[65])c->okeys;
    st.device_id = c->odevice;
    st.project = c->ohas_project ? (const uint8_t *)c->oproject : NULL;
    st.project_len = c->ohas_project ? strlen(c->oproject) : 0;
    st.host = c->ohost;
    st.roots = (const uint8_t(*)[32])c->oroots;
    st.n_roots = c->on_roots;
    st.seq = c->oseq;
    st.floor = c->ofloor;
    st.continuity = c->ocontinuity != 0;
    st.pending = c->opending != 0;
    memcpy(st.pending_id, c->opending_id, 32);
    st.pending_signers = c->opending_signers;
    if (devui_order_check(&crypto, &st, buf, n, &res) == DEVUI_ORDER_OK) {
        sprintf(c->actual, "accept id=");
        append_hex(c->actual, MAX_LINE, res.id, 32);
        sprintf(c->actual + strlen(c->actual), " kind=%u seq=%lu now=%d state=", (unsigned)res.order.kind,
                (unsigned long)res.order.seq, res.now ? 1 : 0);
        append_hex(c->actual, MAX_LINE, res.state, 32);
    } else {
        sprintf(c->actual, "refuse %s", devui_order_reason_name(res.reason));
    }
    free(buf);
    c->actual_pending = 1;
#else
    (void)c;
    (void)hex;
#endif
}

/* owner: `<frame|ack> <generation> <OWNER_SIG hex or ->` against the state of the directives (spec §13c.7) */
static void do_owner(vcase_t *c, const char *rest)
{
#if DEVUI_VEC_OPENSSL
    char via[8], g[16], sighex[200];
    uint8_t sig[DEVUI_OWNER_SIG_LEN];
    int ok = 1;
    devui_crypto_t crypto;
    devui_owner_verdict_t v;
    finish_recv(c);
    c->n_recv++;
    if (sscanf(rest, "%7s %15s %199s", via, g, sighex) != 3 ||
        (strcmp(sighex, "-") != 0 && (unhex(sighex, sig, sizeof sig, &ok) != sizeof sig || !ok))) {
        fail(c, "(owner válido)", rest);
        return;
    }
    memset(&crypto, 0, sizeof crypto);
    crypto.sha256 = test_p256_sha256;
    crypto.verify = test_p256_verify;
    v = devui_owner_check(&crypto, (const uint8_t(*)[65])c->wkeys, c->wn_keys, c->odevice, c->wstored,
                          strcmp(via, "frame") == 0, (uint32_t)strtoul(g, NULL, 10),
                          strcmp(sighex, "-") == 0 ? NULL : sig);
    switch (v) {
    case DEVUI_OWNER_SAME:
        strcpy(c->actual, "same");
        break;
    case DEVUI_OWNER_EVENT:
        sprintf(c->actual, "event gen=%s", g);
        break;
    case DEVUI_OWNER_STORE:
        sprintf(c->actual, "store gen=%s", g);
        break;
    default:
        sprintf(c->actual, "ignore %s", devui_owner_reason_name(v));
        break;
    }
    c->actual_pending = 1;
#else
    (void)c;
    (void)rest;
#endif
}

#if DEVUI_VEC_OPENSSL
/* the crypto of the role owner: the HAL's sha256 and verify, on OpenSSL */
static devui_crypto_t owner_crypto(void)
{
    devui_crypto_t crypto;
    memset(&crypto, 0, sizeof crypto);
    crypto.sha256 = test_p256_sha256;
    crypto.verify = test_p256_verify;
    return crypto;
}
#endif

/* unown (P72, §13c.8 B): `<UNOWN_SIG hex (76 B) or ->`, the HELLO_ACK with OWNED = 0, against the state of the
 * directives: `limbo`, or `ignore <reason>` (the owner kept) */
static void do_unown(vcase_t *c, const char *rest)
{
#if DEVUI_VEC_OPENSSL
    char sighex[200];
    uint8_t sig[DEVUI_UNOWN_SIG_LEN];
    int ok = 1;
    devui_crypto_t crypto = owner_crypto();
    devui_owner_verdict_t v;
    finish_recv(c);
    c->n_recv++;
    if (sscanf(rest, "%199s", sighex) != 1 ||
        (strcmp(sighex, "-") != 0 && (unhex(sighex, sig, sizeof sig, &ok) != sizeof sig || !ok))) {
        fail(c, "(unown válido)", rest);
        return;
    }
    v = devui_owner_unown_check(&crypto, (const uint8_t(*)[65])c->wkeys, c->wn_keys, c->odevice, c->wstored,
                                strcmp(sighex, "-") == 0 ? NULL : sig);
    if (v == DEVUI_OWNER_OK) {
        strcpy(c->actual, "limbo");
        c->wstored = 0;
    } else {
        sprintf(c->actual, "ignore %s", devui_owner_reason_name(v));
    }
    c->actual_pending = 1;
#else
    (void)c;
    (void)rest;
#endif
}

/* wifi (P88, §13c.8 B2): `<UNOWN_WIFI hex (76 B) or ->`, the request of the HELLO_ACK that takes the device to the
 * limbo, against the state of the directives: `forget`, `keep` (none came) or `keep <reason>` */
static void do_wifi(vcase_t *c, const char *rest)
{
#if DEVUI_VEC_OPENSSL
    char sighex[200];
    uint8_t sig[DEVUI_UNOWN_SIG_LEN];
    int ok = 1;
    devui_crypto_t crypto = owner_crypto();
    devui_owner_verdict_t v;
    finish_recv(c);
    c->n_recv++;
    if (sscanf(rest, "%199s", sighex) != 1 ||
        (strcmp(sighex, "-") != 0 && (unhex(sighex, sig, sizeof sig, &ok) != sizeof sig || !ok))) {
        fail(c, "(wifi válido)", rest);
        return;
    }
    v = devui_owner_unown_wifi_check(&crypto, (const uint8_t(*)[65])c->wkeys, c->wn_keys, c->odevice, c->wstored,
                                     strcmp(sighex, "-") == 0 ? NULL : sig);
    if (v == DEVUI_OWNER_OK) {
        strcpy(c->actual, "forget");
    } else if (v == DEVUI_OWNER_UNSIGNED) {
        strcpy(c->actual, "keep");
    } else {
        sprintf(c->actual, "keep %s", devui_owner_reason_name(v));
    }
    c->actual_pending = 1;
#else
    (void)c;
    (void)rest;
#endif
}

/* key (P72, §13c.8 A1): `<seq> <point hex> <OWNER_SIG hex>`, an OWNER_KEY the receiver took: `keys seq=<n>
 * keys=<fingerprint>,<fingerprint>` (the new key, then the one that signed it) or `ignore <reason>` */
static void do_key(vcase_t *c, const char *rest)
{
#if DEVUI_VEC_OPENSSL
    char sq[16], pthex[200], sighex[200];
    uint8_t point[65], sig[DEVUI_OWNER_SIG_LEN], fp[32];
    int ok = 1;
    size_t signer = 0, i;
    uint32_t seq;
    devui_crypto_t crypto = owner_crypto();
    devui_owner_verdict_t v;
    finish_recv(c);
    c->n_recv++;
    if (sscanf(rest, "%15s %199s %199s", sq, pthex, sighex) != 3 || unhex(pthex, point, sizeof point, &ok) != 65 ||
        !ok || unhex(sighex, sig, sizeof sig, &ok) != sizeof sig || !ok) {
        fail(c, "(key válido)", rest);
        return;
    }
    seq = (uint32_t)strtoul(sq, NULL, 10);
    v = devui_owner_key_check(&crypto, (const uint8_t(*)[65])c->wkeys, c->wn_keys, c->odevice, c->wkeyseq, seq, point,
                              sig, &signer);
    if (v == DEVUI_OWNER_OK) {
        /* the device's keys now: the new one, then the one that signed it */
        memcpy(c->wkeys[1], c->wkeys[signer], 65);
        memcpy(c->wkeys[0], point, 65);
        c->wn_keys = memcmp(c->wkeys[0], c->wkeys[1], 65) == 0 ? 1u : 2u;
        c->wkeyseq = seq;
        sprintf(c->actual, "keys seq=%lu keys=", (unsigned long)seq);
        for (i = 0; i < c->wn_keys; i++) {
            (void)test_p256_sha256(NULL, c->wkeys[i], 65, fp);
            if (i > 0) {
                strcat(c->actual, ",");
            }
            append_hex(c->actual, MAX_LINE, fp, 8);
        }
    } else {
        sprintf(c->actual, "ignore %s", devui_owner_reason_name(v));
    }
    c->actual_pending = 1;
#else
    (void)c;
    (void)rest;
#endif
}

#if DEVUI_VEC_OPENSSL
/* the role unpair's sign: the vectors' identity key, RFC 6979; the hash it signed is kept */
typedef struct {
    const uint8_t *secret;
    uint8_t hash[32];
} unpair_signer_t;

static int unpair_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    unpair_signer_t *s = (unpair_signer_t *)ctx;
    memcpy(s->hash, hash, 32);
    return test_p256_sign_det(s->secret, hash, sig) == 0 ? DEVUI_OK : DEVUI_ERR;
}
#endif

/* sign (P75, §13c.9): `sig digest=<what was signed> signature=<the SIGNATURE>`, the SDK's devui_unpair_payload with the
 * identity key; send `<id>`: the UNPAIR frame it makes, `frame type= flags= session= id= payload=` */
static void do_unpair_send(vcase_t *c, const char *rest, int frame)
{
#if DEVUI_VEC_OPENSSL
    uint8_t payload[DEVUI_UNPAIR_PAYLOAD_LEN], hdr[DEVUI_HDR_SIZE];
    unpair_signer_t signer;
    devui_crypto_t crypto = owner_crypto();
    devui_hdr_t h;
    size_t n;
    finish_recv(c);
    c->n_recv++;
    memset(&signer, 0, sizeof signer);
    signer.secret = c->usecret;
    crypto.ctx = &signer;
    crypto.sign = unpair_sign;
    n = devui_unpair_payload(&crypto, c->odevice, c->ugen, payload);
    if (!frame) {
        strcpy(c->actual, "sig digest=");
        append_hex(c->actual, MAX_LINE, signer.hash, 32);
        strcat(c->actual, " signature=");
        append_hex(c->actual, MAX_LINE, payload + 3, n > 3 ? n - 3 : 0);
    } else {
        memset(&h, 0, sizeof h);
        h.type = DEVUI_T_UNPAIR;
        h.id = (uint32_t)strtoul(rest, NULL, 10);
        devui_hdr_encode(&h, hdr);
        if (!devui_hdr_decode(hdr, sizeof hdr, &h)) { /* the header as the wire has it */
            fail(c, "(cabeçalho)", rest);
            return;
        }
        sprintf(c->actual, "frame type=%02x flags=%02x session=%u id=%lu payload=", h.type, h.flags, (unsigned)h.session,
                (unsigned long)h.id);
        append_hex(c->actual, MAX_LINE, payload, n);
    }
    c->actual_pending = 1;
#else
    (void)c;
    (void)rest;
    (void)frame;
#endif
}

/* unpair (P75, §13c.9; P78): `<SIGNATURE hex or ->`, the gateway's notice of an UNPAIR, by the api's rule against the
 * state of the directives: `reset`, or `refuse <unknown_device|unsigned|signature|replayed>`. The signature over the
 * record's generation resets; the one with none resets only a device_id never reset before. */
static void do_unpair(vcase_t *c, const char *rest)
{
#if DEVUI_VEC_OPENSSL
    char sighex[200];
    uint8_t sig[64], msg[DEVUI_UNPAIR_MSG_LEN], gmsg[DEVUI_UNPAIR_GEN_MSG_LEN], hash[32], ghash[32];
    int ok = 1;
    finish_recv(c);
    c->n_recv++;
    if (sscanf(rest, "%199s", sighex) != 1 ||
        (strcmp(sighex, "-") != 0 && (unhex(sighex, sig, sizeof sig, &ok) != sizeof sig || !ok))) {
        fail(c, "(unpair válido)", rest);
        return;
    }
    devui_unpair_message(msg, c->odevice);
    (void)test_p256_sha256(NULL, msg, sizeof msg, hash);
    devui_unpair_message_gen(gmsg, c->odevice, c->ugen);
    (void)test_p256_sha256(NULL, gmsg, sizeof gmsg, ghash);
    if (!c->uhas_pub) {
        strcpy(c->actual, "refuse unknown_device");
    } else if (strcmp(sighex, "-") == 0) {
        strcpy(c->actual, c->ulocked ? "refuse unsigned" : "reset");
    } else if (c->ugen != 0u && test_p256_verify(NULL, c->upub, ghash, sig) == DEVUI_OK) {
        strcpy(c->actual, "reset");
    } else if (test_p256_verify(NULL, c->upub, hash, sig) == DEVUI_OK) {
        strcpy(c->actual, c->ureset_before ? "refuse replayed" : "reset");
    } else {
        strcpy(c->actual, "refuse signature");
    }
    c->actual_pending = 1;
#else
    (void)c;
    (void)rest;
#endif
}

/* encode (P76, §13c.10): `<scheme> <signals>`, the KEY_STORE the HELLO carries, by the function the HELLO's builder
 * uses (test_conn.c checks the HELLO itself): `tlv=16:<hex>` */
static void do_key_encode(vcase_t *c, const char *rest)
{
    unsigned scheme, signals;
    uint8_t v[2];
    finish_recv(c);
    c->n_recv++;
    if (sscanf(rest, "%u %u", &scheme, &signals) != 2 || scheme > 255u || signals > 255u) {
        fail(c, "(encode válido)", rest);
        return;
    }
    devui_key_store_value((uint8_t)scheme, (uint8_t)signals, v);
    sprintf(c->actual, "tlv=%02x:", DEVUI_TLV_KEY_STORE);
    append_hex(c->actual, MAX_LINE, v, 2);
    c->actual_pending = 1;
}

/* the role keystore's cases of the cloud's rule (level, pair, seen): the server runs them, not the SDK */
static int is_keystore_cloud(const vcase_t *c)
{
    return strcmp(c->role, "keystore") == 0 && strncmp(c->name, "device/", 7) != 0;
}

/* the state directives of the role `unpair`; 0 when the line is not one of them, -1 when it is malformed */
static int unpair_directive(vcase_t *c, const char *l)
{
    int ok = 1;
    if (strncmp(l, "secret ", 7) == 0) {
        if (unhex(l + 7, c->usecret, 32, &ok) != 32 || !ok) {
            return -1;
        }
    } else if (strncmp(l, "pubkey ", 7) == 0) {
        c->uhas_pub = strcmp(l + 7, "-") != 0;
        if (c->uhas_pub && (unhex(l + 7, c->upub, 65, &ok) != 65 || !ok)) {
            return -1;
        }
    } else if (strncmp(l, "device ", 7) == 0) {
        if (unhex(l + 7, c->odevice, 16, &ok) != 16 || !ok) {
            return -1;
        }
    } else if (strncmp(l, "locked ", 7) == 0) {
        c->ulocked = atoi(l + 7);
    } else if (strncmp(l, "gen ", 4) == 0) {
        c->ugen = (uint32_t)strtoul(l + 4, NULL, 10);
    } else if (strncmp(l, "reset-before ", 13) == 0) {
        c->ureset_before = atoi(l + 13);
    } else {
        return 0;
    }
    return 1;
}

/* the state directives of the role `owner`; 0 when the line is not one of them, -1 when it is malformed */
static int owner_directive(vcase_t *c, const char *l)
{
    int ok = 1;
    if (strncmp(l, "keys ", 5) == 0) {
        const char *p = l + 5;
        c->wn_keys = 0;
        if (strcmp(p, "-") == 0) {
            return 1;
        }
        while (*p != '\0') {
            char h[140];
            size_t k = strcspn(p, " ");
            if (k >= sizeof h || c->wn_keys >= DEVUI_OWNER_KEYS_MAX) {
                return -1;
            }
            memcpy(h, p, k);
            h[k] = '\0';
            if (unhex(h, c->wkeys[c->wn_keys], 65, &ok) != 65 || !ok) {
                return -1;
            }
            c->wn_keys++;
            p += k + (p[k] == ' ');
        }
    } else if (strncmp(l, "device ", 7) == 0) {
        if (unhex(l + 7, c->odevice, 16, &ok) != 16 || !ok) {
            return -1;
        }
    } else if (strncmp(l, "stored ", 7) == 0) {
        c->wstored = (uint32_t)strtoul(l + 7, NULL, 10);
    } else if (strncmp(l, "keyseq ", 7) == 0) {
        c->wkeyseq = (uint32_t)strtoul(l + 7, NULL, 10);
    } else {
        return 0;
    }
    return 1;
}

/* the state directives of the role `order`; 0 when the line is not one of them, -1 when it is malformed */
static int order_directive(vcase_t *c, const char *l)
{
    int ok = 1;
    if (strncmp(l, "keys ", 5) == 0) {
        char a[200], b[200], d[200];
        if (sscanf(l + 5, "%199s %199s %199s", a, b, d) != 3 || unhex(a, c->okeys[0], 65, &ok) != 65 || !ok ||
            unhex(b, c->okeys[1], 65, &ok) != 65 || !ok || unhex(d, c->okeys[2], 65, &ok) != 65 || !ok) {
            return -1;
        }
    } else if (strncmp(l, "device ", 7) == 0) {
        if (unhex(l + 7, c->odevice, 16, &ok) != 16 || !ok) {
            return -1;
        }
    } else if (strncmp(l, "project ", 8) == 0) {
        snprintf(c->oproject, sizeof c->oproject, "%s", l + 8);
        c->ohas_project = 1;
    } else if (strncmp(l, "host ", 5) == 0) {
        snprintf(c->ohost, sizeof c->ohost, "%s", l + 5);
    } else if (strncmp(l, "roots ", 6) == 0) {
        const char *p = l + 6;
        c->on_roots = 0;
        while (*p != '\0') {
            char h[70];
            size_t k = strcspn(p, ",");
            if (k >= sizeof h || c->on_roots >= 4) {
                return -1;
            }
            memcpy(h, p, k);
            h[k] = '\0';
            if (unhex(h, c->oroots[c->on_roots], 32, &ok) != 32 || !ok) {
                return -1;
            }
            c->on_roots++;
            p += k + (p[k] == ',');
        }
    } else if (strncmp(l, "seq ", 4) == 0) {
        c->oseq = (uint32_t)strtoul(l + 4, NULL, 10);
    } else if (strncmp(l, "floor ", 6) == 0) {
        c->ofloor = (uint64_t)strtoull(l + 6, NULL, 10);
    } else if (strncmp(l, "continuity ", 11) == 0) {
        c->ocontinuity = atoi(l + 11);
    } else if (strncmp(l, "pending ", 8) == 0) {
        char id[80], who[16];
        const char *p;
        if (sscanf(l + 8, "%79s %15s", id, who) != 2 || unhex(id, c->opending_id, 32, &ok) != 32 || !ok) {
            return -1;
        }
        c->opending = 1;
        c->opending_signers = 0;
        for (p = who; *p != '\0'; p++) {
            if (*p >= '0' && *p <= '2') {
                c->opending_signers |= (uint8_t)(1u << (*p - '0'));
            } else if (*p != ',') {
                return -1;
            }
        }
    } else {
        return 0;
    }
    return 1;
}

static int is_browser(const vcase_t *c)
{
    return strcmp(c->role, "browser") == 0;
}

/* the lib's preferences (P83): no frame, nothing of the SDK */
static int is_user(const vcase_t *c)
{
    return strcmp(c->role, "user") == 0;
}

/* the cases this build does not run: the lib's (P19), and the handler's without OpenSSL */
static int is_skipped(const vcase_t *c)
{
#if DEVUI_VEC_OPENSSL
    return is_browser(c) || is_user(c) || is_keystore_cloud(c);
#else
    return is_browser(c) || is_user(c) || is_keystore_cloud(c) || strcmp(c->role, "order") == 0 ||
           strcmp(c->role, "owner") == 0 || strcmp(c->role, "unpair") == 0;
#endif
}

static int set_role(vcase_t *c, const char *role)
{
    snprintf(c->role, sizeof c->role, "%s", role);
    if (strcmp(role, "device") == 0) {
        devui_rx_config_default(&c->cfg, DEVUI_ROLE_DEVICE);
    } else if (strcmp(role, "cloud") == 0) {
        devui_rx_config_default(&c->cfg, DEVUI_ROLE_CLOUD);
    } else if (strcmp(role, "codec") != 0 && strcmp(role, "browser") != 0 && strcmp(role, "order") != 0 &&
               strcmp(role, "owner") != 0 && strcmp(role, "unpair") != 0 && strcmp(role, "keystore") != 0 &&
               strcmp(role, "user") != 0) {
        return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    static char line[MAX_LINE];
    vcase_t c;
    FILE *f;
    int in_case = 0, lineno = 0, bad_file = 0;

    if (argc != 2) {
        fprintf(stderr, "uso: %s devui-1.vec\n", argv[0]);
        return 2;
    }
    f = fopen(argv[1], "rb");
    if (f == NULL) {
        perror(argv[1]);
        return 2;
    }
    memset(&c, 0, sizeof c);
    while (fgets(line, sizeof line, f) != NULL) {
        char *l = trim(line);
        lineno++;
        if (*l == '\0' || *l == '#') {
            continue;
        }
        if (strncmp(l, "case ", 5) == 0) {
            if (in_case) {
                fprintf(stderr, "linha %d: case sem end\n", lineno);
                bad_file = 1;
            }
            memset(&c, 0, sizeof c);
            snprintf(c.name, sizeof c.name, "%s", l + 5);
            c.phase = DEVUI_PHASE_READY;
            in_case = 1;
        } else if (!in_case) {
            fprintf(stderr, "linha %d: fora de um case: %s\n", lineno, l);
            bad_file = 1;
        } else if (strcmp(l, "end") == 0) {
            if (is_browser(&c)) {
                skipped++;
            } else if (is_user(&c)) {
                skipped_user++;
            } else if (is_keystore_cloud(&c)) {
                skipped_cloud++;
            } else if (is_skipped(&c)) {
                skipped_order++;
            } else {
                end_case(&c);
            }
            in_case = 0;
        } else if (is_skipped(&c) || strncmp(l, "doc ", 4) == 0) {
            continue;
        } else if (strncmp(l, "role ", 5) == 0) {
            if (!set_role(&c, l + 5)) {
                fprintf(stderr, "linha %d: papel desconhecido %s\n", lineno, l + 5);
                bad_file = 1;
            }
        } else if (strncmp(l, "phase ", 6) == 0) {
            c.phase = strcmp(l + 6, "handshake") == 0 ? DEVUI_PHASE_HANDSHAKE : DEVUI_PHASE_READY;
        } else if (strncmp(l, "limit ", 6) == 0) {
            char key[32];
            unsigned long v;
            if (sscanf(l + 6, "%31[^=]=%lu", key, &v) != 2) {
                bad_file = 1;
            } else if (strcmp(key, "max_rx_frame") == 0) {
                c.cfg.max_rx_frame = (uint32_t)v;
            } else if (strcmp(key, "max_rx_msg") == 0) {
                c.cfg.max_rx_msg = (uint32_t)v;
            } else if (strcmp(key, "sessions") == 0) {
                c.cfg.max_sessions = (uint8_t)v;
            } else if (strcmp(key, "vault") == 0 && v <= 1) {
                c.cfg.vault = v == 1; /* the HELLO announced VAULT (F3 T8.2, P79) */
            } else {
                fprintf(stderr, "linha %d: limite desconhecido %s\n", lineno, key);
                bad_file = 1;
            }
        } else if (strncmp(l, "session ", 8) == 0) {
            if (c.n_sessions < MAX_SESSIONS) {
                c.sessions[c.n_sessions++] = (uint16_t)strtoul(l + 8, NULL, 10);
            }
        } else if (strncmp(l, "sent ", 5) == 0) {
            unsigned long ss, nb;
            if (sscanf(l + 5, "%lu %lu", &ss, &nb) != 2 || c.n_sent >= MAX_SESSIONS) {
                fprintf(stderr, "linha %d: sent inválido: %s\n", lineno, l);
                bad_file = 1;
            } else {
                c.sent_session[c.n_sent] = (uint16_t)ss;
                c.sent_bytes[c.n_sent++] = (uint32_t)nb;
            }
        } else if (strcmp(c.role, "device") == 0 && strncmp(l, "fwwant ", 7) == 0) {
            /* a FW_WANT the board already sent on this connection; with more than one, the last counts (P87) */
            unsigned long r, o, n;
            if (sscanf(l + 7, "%lu %lu %lu", &r, &o, &n) != 3 || c.rx_ready) {
                fprintf(stderr, "linha %d: fwwant inválido: %s\n", lineno, l);
                bad_file = 1;
            } else {
                c.fw_want = 1;
                c.fw_release = (uint32_t)r;
                c.fw_offset = (uint32_t)o;
                c.fw_credit = (uint32_t)n;
            }
        } else if (strncmp(l, "recv ", 5) == 0 || strcmp(l, "recv") == 0) {
            do_recv(&c, l[4] == '\0' ? "-" : l + 5);
        } else if (strncmp(l, "parse ", 6) == 0) {
            do_parse(&c, l + 6);
        } else if (strcmp(c.role, "order") == 0 && strncmp(l, "order ", 6) == 0) {
            do_order(&c, l + 6);
        } else if (strcmp(c.role, "owner") == 0 && strncmp(l, "owner ", 6) == 0) {
            do_owner(&c, l + 6);
        } else if (strcmp(c.role, "owner") == 0 && strncmp(l, "unown ", 6) == 0) {
            do_unown(&c, l + 6);
        } else if (strcmp(c.role, "owner") == 0 && strncmp(l, "wifi ", 5) == 0) {
            do_wifi(&c, l + 5);
        } else if (strcmp(c.role, "owner") == 0 && strncmp(l, "key ", 4) == 0) {
            do_key(&c, l + 4);
        } else if (strcmp(c.role, "owner") == 0 && owner_directive(&c, l) != 0) {
            if (owner_directive(&c, l) < 0) {
                fprintf(stderr, "linha %d: diretiva de estado inválida: %s\n", lineno, l);
                bad_file = 1;
            }
        } else if (strcmp(c.role, "unpair") == 0 && strcmp(l, "sign") == 0) {
            do_unpair_send(&c, "", 0);
        } else if (strcmp(c.role, "unpair") == 0 && strncmp(l, "send ", 5) == 0) {
            do_unpair_send(&c, l + 5, 1);
        } else if (strcmp(c.role, "unpair") == 0 && strncmp(l, "unpair ", 7) == 0) {
            do_unpair(&c, l + 7);
        } else if (strcmp(c.role, "unpair") == 0 && unpair_directive(&c, l) != 0) {
            if (unpair_directive(&c, l) < 0) {
                fprintf(stderr, "linha %d: diretiva de estado inválida: %s\n", lineno, l);
                bad_file = 1;
            }
        } else if (strcmp(c.role, "keystore") == 0 && strncmp(l, "encode ", 7) == 0) {
            do_key_encode(&c, l + 7);
        } else if (strcmp(c.role, "keystore") == 0 && strncmp(l, "store ", 6) == 0) {
            continue; /* the KEY_STORE as the cloud got it: the cloud's rule only */
        } else if (strcmp(c.role, "order") == 0 && order_directive(&c, l) != 0) {
            if (order_directive(&c, l) < 0) {
                fprintf(stderr, "linha %d: diretiva de estado inválida: %s\n", lineno, l);
                bad_file = 1;
            }
        } else if (strncmp(l, "expect ", 7) == 0) {
            if (!c.actual_pending) {
                fail(&c, l + 7, "(nada: mais expects que reações)");
            } else if (strcmp(l + 7, c.actual) != 0) {
                fail(&c, l + 7, c.actual);
            }
            c.actual_pending = 0;
        } else {
            fprintf(stderr, "linha %d: diretiva desconhecida: %s\n", lineno, l);
            bad_file = 1;
        }
    }
    fclose(f);
    if (in_case) {
        fprintf(stderr, "arquivo terminou dentro de um case\n");
        bad_file = 1;
    }
    printf("%d de %d vetores ok; %d do papel browser pulados (P19); %d da regra da nuvem no papel keystore pulados "
           "(P76); %d do papel user pulados (P83)\n",
           passed, total, skipped, skipped_cloud, skipped_user);
    if (skipped_order > 0) {
        printf("ATENÇÃO: %d dos papéis order, owner e unpair PULADOS: este build não tem o OpenSSL (o tratador fica sem conferência)\n",
               skipped_order);
    }
    return (passed == total && total > 0 && !bad_file) ? 0 : 1;
}

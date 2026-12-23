#include "devui/devui_order.h"

#include "devui/devui_proto.h"

#include <string.h>

/* The fields of the object (§13b.6): code u8 ‖ size u16 LE ‖ value, in strictly increasing code order. */
#define F_SEQ 0x01u
#define F_KIND 0x02u
#define F_ISSUED_AT 0x03u
#define F_NOT_AFTER 0x04u
#define F_SCOPE_DEVICES 0x05u
#define F_SCOPE_PROJECT 0x06u
#define F_ORIGIN 0x07u
#define F_DEST_HOST 0x08u
#define F_DEST_ROOTS 0x09u
#define F_RETURN_AFTER_MIN 0x0Au
#define F_NEW_KEYS 0x0Bu
#define F_CANCELS 0x0Cu
#define F_SIGNERS 0x0Du
#define F_LAST F_SIGNERS

#undef BIT /* the ESP8266 core's headers (pgmspace.h, through devui_config.h) define one of their own */
#define BIT(code) (1u << (code))
#define COMMON (BIT(F_SEQ) | BIT(F_KIND) | BIT(F_ISSUED_AT) | BIT(F_NOT_AFTER) | BIT(F_ORIGIN) | BIT(F_SIGNERS))
#define SCOPES (BIT(F_SCOPE_DEVICES) | BIT(F_SCOPE_PROJECT))

const char *devui_order_reason_name(devui_order_reason_t r)
{
    static const char *const names[] = {"ok",     "format",    "signer",  "scope",  "seq",      "expired",
                                        "origin", "signature", "pending", "cancel", "last-root"};
    return (unsigned)r < sizeof names / sizeof names[0] ? names[r] : "?";
}

/* The fields each kind requires beyond the common ones and a scope, and the ones it may carry. */
static void kind_fields(uint8_t kind, uint32_t *req, uint32_t *opt)
{
    *opt = 0;
    switch (kind) {
    case DEVUI_ORDER_MOVE:
        *req = BIT(F_DEST_HOST) | BIT(F_DEST_ROOTS) | BIT(F_RETURN_AFTER_MIN);
        *opt = BIT(F_NEW_KEYS);
        return;
    case DEVUI_ORDER_ROOTS:
        *req = BIT(F_DEST_ROOTS) | BIT(F_RETURN_AFTER_MIN);
        return;
    case DEVUI_ORDER_KEYS:
        *req = BIT(F_NEW_KEYS);
        return;
    case DEVUI_ORDER_CANCEL:
        *req = BIT(F_CANCELS);
        return;
    default: /* LIFE */
        *req = 0;
        return;
    }
}

/* The DER envelope of a certificate: a SEQUENCE (0x30) with its length in the shortest form, up to 65,535 B, ending at
 * the end. The X.509 itself is read when the order is applied, on the connection to the destination. */
static bool der_ok(const uint8_t *b, size_t n)
{
    size_t hdr, body;
    if (n < 2 || b[0] != 0x30u) {
        return false;
    }
    if (b[1] < 0x80u) {
        hdr = 2;
        body = b[1];
    } else if (b[1] == 0x81u && n >= 3 && b[2] >= 0x80u) {
        hdr = 3;
        body = b[2];
    } else if (b[1] == 0x82u && n >= 4 && (((size_t)b[2] << 8) | b[3]) >= 0x100u) {
        hdr = 4;
        body = ((size_t)b[2] << 8) | b[3];
    } else {
        return false;
    }
    return hdr + body == n;
}

/* A hostname in lower case: letters, digits, hyphen and dot; labels of 1 to 63 B, no hyphen at their ends. */
static bool host_ok(const uint8_t *h, size_t n)
{
    size_t i, start = 0;
    if (n < 1 || n > DEVUI_ORDER_HOST_MAX) {
        return false;
    }
    for (i = 0; i <= n; i++) {
        if (i == n || h[i] == '.') {
            size_t len = i - start;
            if (len < 1 || len > 63 || h[start] == '-' || h[i - 1] == '-') {
                return false;
            }
            start = i + 1;
        } else if (!((h[i] >= 'a' && h[i] <= 'z') || (h[i] >= '0' && h[i] <= '9') || h[i] == '-')) {
            return false;
        }
    }
    return true;
}

/* DEST_ROOTS: u8 n (0 to 4) ‖ n × (u16 LE size ‖ DER), each a DER envelope, none repeated. */
static bool roots_parse(const uint8_t *v, size_t n, devui_order_t *o)
{
    size_t p = 1, i, j;
    if (n < 1 || v[0] > DEVUI_ORDER_MAX_ROOTS) {
        return false;
    }
    o->n_roots = v[0];
    for (i = 0; i < o->n_roots; i++) {
        size_t len;
        if (n - p < 2) {
            return false;
        }
        len = devui_get_u16(v + p);
        if (len > n - p - 2) {
            return false;
        }
        o->root_der[i] = v + p + 2;
        o->root_len[i] = (uint16_t)len;
        p += 2 + len;
        if (!der_ok(o->root_der[i], len)) {
            return false;
        }
        for (j = 0; j < i; j++) {
            if (o->root_len[j] == len && memcmp(o->root_der[j], o->root_der[i], len) == 0) {
                return false; /* the same certificate twice */
            }
        }
    }
    return p == n;
}

bool devui_order_parse(const devui_crypto_t *crypto, const uint8_t *obj, size_t len, devui_order_t *o)
{
    const uint8_t *val[F_LAST + 1];
    size_t vlen[F_LAST + 1];
    const uint8_t *body, *tail;
    size_t blen, tlen, p = 0, i;
    uint32_t seen = 0, req, opt;
    uint8_t last = 0, mask = 0;

    memset(o, 0, sizeof *o);
    memset((void *)val, 0, sizeof val); /* the cast: MSVC takes an array of pointers to const as const (C4090) */
    memset(vlen, 0, sizeof vlen);
    if (len < 7 || len > DEVUI_ORDER_MAX || memcmp(obj, "DVO", 3) != 0 || obj[3] != 1u) {
        return false;
    }
    blen = devui_get_u16(obj + 4);
    if (6 + blen + 1 > len) {
        return false;
    }
    body = obj + 6;
    tail = obj + 6 + blen;
    tlen = len - 6 - blen;
    o->signed_len = 6 + blen;
    /* the signatures: n (1 or 2) ‖ n × (index ‖ r ‖ s), the indexes strictly increasing, nothing after them */
    o->n_sigs = tail[0];
    if ((o->n_sigs != 1 && o->n_sigs != 2) || tlen != 1u + 65u * o->n_sigs) {
        return false;
    }
    for (i = 0; i < o->n_sigs; i++) {
        o->sig_key[i] = tail[1 + 65 * i];
        o->sig[i] = tail + 2 + 65 * i;
        if (o->sig_key[i] >= DEVUI_ORDER_N_KEYS || (i > 0 && o->sig_key[i] <= o->sig_key[i - 1])) {
            return false;
        }
        mask |= (uint8_t)(1u << o->sig_key[i]);
    }
    /* the body: known codes only, strictly increasing (none repeated) */
    while (p < blen) {
        uint8_t c;
        size_t n;
        if (blen - p < 3) {
            return false;
        }
        c = body[p];
        n = devui_get_u16(body + p + 1);
        if (n > blen - p - 3 || c <= last || c > F_LAST) {
            return false;
        }
        val[c] = body + p + 3;
        vlen[c] = n;
        seen |= BIT(c);
        last = c;
        p += 3 + n;
    }
    if ((seen & COMMON) != COMMON || (seen & SCOPES) == 0 || (seen & SCOPES) == SCOPES) {
        return false;
    }
    if (vlen[F_SEQ] != 4 || vlen[F_KIND] != 1 || vlen[F_ISSUED_AT] != 8 || vlen[F_NOT_AFTER] != 8) {
        return false;
    }
    o->seq = devui_get_u32(val[F_SEQ]);
    o->kind = val[F_KIND][0];
    o->issued_at = devui_get_u64(val[F_ISSUED_AT]);
    o->not_after = devui_get_u64(val[F_NOT_AFTER]);
    if (o->seq == 0 || o->kind < DEVUI_ORDER_MOVE || o->kind > DEVUI_ORDER_LIFE || o->not_after <= o->issued_at ||
        o->not_after - o->issued_at > DEVUI_ORDER_MAX_VALIDITY_S) {
        return false;
    }
    /* SIGNERS is exactly the mask of the signatures: the id covers who signs (§13b.6) */
    if (vlen[F_SIGNERS] != 1 || val[F_SIGNERS][0] != mask) {
        return false;
    }
    o->signers = mask;
    kind_fields(o->kind, &req, &opt);
    if ((seen & req) != req || (seen & ~(COMMON | SCOPES | req | opt)) != 0) {
        return false; /* a field the kind does not carry */
    }
    if ((seen & BIT(F_SCOPE_DEVICES)) != 0) {
        size_t n = vlen[F_SCOPE_DEVICES];
        if (n == 0 || n % 16 != 0) {
            return false;
        }
        for (i = 16; i < n; i += 16) {
            if (memcmp(val[F_SCOPE_DEVICES] + i - 16, val[F_SCOPE_DEVICES] + i, 16) >= 0) {
                return false; /* strictly increasing */
            }
        }
        o->devices = val[F_SCOPE_DEVICES];
        o->n_devices = n / 16;
    } else {
        if (vlen[F_SCOPE_PROJECT] < 1 || vlen[F_SCOPE_PROJECT] > DEVUI_ORDER_PROJECT_MAX) {
            return false;
        }
        o->project = val[F_SCOPE_PROJECT];
        o->project_len = vlen[F_SCOPE_PROJECT];
    }
    if (vlen[F_ORIGIN] != 32) {
        return false;
    }
    o->origin = val[F_ORIGIN];
    if ((seen & BIT(F_DEST_HOST)) != 0) {
        if (!host_ok(val[F_DEST_HOST], vlen[F_DEST_HOST])) {
            return false;
        }
        o->dest_host = val[F_DEST_HOST];
        o->dest_host_len = vlen[F_DEST_HOST];
    }
    if ((seen & BIT(F_DEST_ROOTS)) != 0) {
        if (!roots_parse(val[F_DEST_ROOTS], vlen[F_DEST_ROOTS], o)) {
            return false;
        }
        o->has_roots = true;
        o->dest_roots = val[F_DEST_ROOTS];
        o->dest_roots_len = vlen[F_DEST_ROOTS];
    }
    if ((seen & BIT(F_RETURN_AFTER_MIN)) != 0) {
        uint16_t m;
        if (vlen[F_RETURN_AFTER_MIN] != 2) {
            return false;
        }
        m = devui_get_u16(val[F_RETURN_AFTER_MIN]);
        if (m < 1 || m > DEVUI_ORDER_MAX_RETURN_MIN) {
            return false;
        }
        o->return_after_min = m;
    }
    if ((seen & BIT(F_NEW_KEYS)) != 0) {
        const uint8_t *k = val[F_NEW_KEYS];
        if (vlen[F_NEW_KEYS] != 65u * DEVUI_ORDER_N_KEYS || crypto->verify == NULL) {
            return false;
        }
        for (i = 0; i < DEVUI_ORDER_N_KEYS; i++) {
            if (k[65 * i] != 0x04u || crypto->verify(crypto->ctx, k + 65 * i, NULL, NULL) != DEVUI_OK) {
                return false; /* uncompressed, on the curve */
            }
        }
        if (memcmp(k, k + 65, 65) == 0 || memcmp(k, k + 130, 65) == 0 || memcmp(k + 65, k + 130, 65) == 0) {
            return false; /* three distinct keys */
        }
        o->new_keys = k;
    }
    if ((seen & BIT(F_CANCELS)) != 0) {
        if (vlen[F_CANCELS] != 32) {
            return false;
        }
        o->cancels = val[F_CANCELS];
    }
    return true;
}

static void sort_hashes(uint8_t (*h)[32], size_t n)
{
    size_t i, j;
    for (i = 1; i < n; i++) {
        for (j = i; j > 0 && memcmp(h[j - 1], h[j], 32) > 0; j--) {
            uint8_t t[32];
            memcpy(t, h[j - 1], 32);
            memcpy(h[j - 1], h[j], 32);
            memcpy(h[j], t, 32);
        }
    }
}

int devui_order_state_hash(const devui_crypto_t *crypto, const uint8_t *host, size_t host_len,
                           const uint8_t (*roots)[32], size_t n_roots, uint8_t out[32])
{
    uint8_t buf[4 + 1 + DEVUI_ORDER_HOST_MAX + 1 + 32 * DEVUI_ORDER_MAX_ROOTS];
    uint8_t sorted[DEVUI_ORDER_MAX_ROOTS][32];
    size_t used = 0;
    if (host_len > DEVUI_ORDER_HOST_MAX || n_roots > DEVUI_ORDER_MAX_ROOTS) {
        return DEVUI_ERR;
    }
    memcpy(buf, "DVS\x01", 4);
    used = 4;
    buf[used++] = (uint8_t)host_len;
    memcpy(buf + used, host, host_len);
    used += host_len;
    buf[used++] = (uint8_t)n_roots;
    if (n_roots > 0) {
        memcpy(sorted, roots, 32 * n_roots);
        sort_hashes(sorted, n_roots);
        memcpy(buf + used, sorted, 32 * n_roots);
        used += 32 * n_roots;
    }
    return crypto->sha256(crypto->ctx, buf, used, out);
}

static bool hash_in(const uint8_t h[32], const uint8_t (*set)[32], size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (memcmp(set[i], h, 32) == 0) {
            return true;
        }
    }
    return false;
}

static devui_order_reason_t refuse(devui_order_result_t *res, devui_order_reason_t r)
{
    res->reason = r;
    return r;
}

devui_order_reason_t devui_order_check(const devui_crypto_t *crypto, const devui_order_state_t *st,
                                       const uint8_t *obj, size_t len, devui_order_result_t *res)
{
    devui_order_t *o = &res->order;
    uint8_t current[32];
    uint8_t who;
    size_t i;

    memset(res, 0, sizeof *res);
    /* 1. the form */
    if (!devui_order_parse(crypto, obj, len, o)) {
        return refuse(res, DEVUI_ORDER_R_FORMAT);
    }
    who = o->signers;
    /* 2. who signs: one or two, two only the active with the backup; the continuity alone and after its 90 days; LIFE
     * only the active; CANCEL one key, never the continuity */
    if (((who & 4u) != 0 && !st->continuity) || (o->n_sigs == 2 && who != 3u) ||
        (o->kind == DEVUI_ORDER_LIFE && who != 1u) ||
        (o->kind == DEVUI_ORDER_CANCEL && (o->n_sigs != 1 || (who & 4u) != 0))) {
        return refuse(res, DEVUI_ORDER_R_SIGNER);
    }
    /* 3. the scope: this device_id in the list, or the project_key it keeps */
    if (o->devices != NULL) {
        bool in = false;
        for (i = 0; i < o->n_devices && !in; i++) {
            in = memcmp(o->devices + 16 * i, st->device_id, 16) == 0;
        }
        if (!in) {
            return refuse(res, DEVUI_ORDER_R_SCOPE);
        }
    } else if (st->project == NULL || st->project_len != o->project_len ||
               memcmp(st->project, o->project, o->project_len) != 0) {
        return refuse(res, DEVUI_ORDER_R_SCOPE);
    }
    /* 4. the sequence above the NVS's */
    if (o->seq <= st->seq) {
        return refuse(res, DEVUI_ORDER_R_SEQ);
    }
    /* 5. the validity against the clock floor, never the cloud's time; equal to the floor passes */
    if (o->not_after < st->floor) {
        return refuse(res, DEVUI_ORDER_R_EXPIRED);
    }
    /* 6. the state of origin */
    if (devui_order_state_hash(crypto, (const uint8_t *)st->host, strlen(st->host), st->roots, st->n_roots,
                               current) != DEVUI_OK ||
        memcmp(o->origin, current, 32) != 0) {
        return refuse(res, DEVUI_ORDER_R_ORIGIN);
    }
    /* 7. the signatures, each with the key of its index, over the id */
    if (crypto->sha256(crypto->ctx, obj, o->signed_len, res->id) != DEVUI_OK || crypto->verify == NULL) {
        return refuse(res, DEVUI_ORDER_R_SIGNATURE);
    }
    for (i = 0; i < o->n_sigs; i++) {
        if (crypto->verify(crypto->ctx, st->keys[o->sig_key[i]], res->id, o->sig[i]) != DEVUI_OK) {
            return refuse(res, DEVUI_ORDER_R_SIGNATURE);
        }
    }
    /* 8. one wait at a time: with one pending, only LIFE and CANCEL */
    if (st->pending && o->kind != DEVUI_ORDER_LIFE && o->kind != DEVUI_ORDER_CANCEL) {
        return refuse(res, DEVUI_ORDER_R_PENDING);
    }
    /* 9. CANCEL: the pending one, by the key that did not sign it */
    if (o->kind == DEVUI_ORDER_CANCEL &&
        (!st->pending || memcmp(o->cancels, st->pending_id, 32) != 0 || (who & st->pending_signers) != 0)) {
        return refuse(res, DEVUI_ORDER_R_CANCEL);
    }
    /* 10. never the last root */
    if ((o->kind == DEVUI_ORDER_MOVE || o->kind == DEVUI_ORDER_ROOTS) && o->n_roots == 0) {
        return refuse(res, DEVUI_ORDER_R_LAST_ROOT);
    }
    /* accepted: what it holds, and the state it leads to */
    res->now = true;
    memcpy(res->state, current, 32);
    if (o->kind == DEVUI_ORDER_MOVE || o->kind == DEVUI_ORDER_ROOTS) {
        uint8_t h[DEVUI_ORDER_MAX_ROOTS][32];
        bool subset = o->n_roots < st->n_roots;
        for (i = 0; i < o->n_roots; i++) {
            if (crypto->sha256(crypto->ctx, o->root_der[i], o->root_len[i], h[i]) != DEVUI_OK) {
                return refuse(res, DEVUI_ORDER_R_FORMAT);
            }
            subset = subset && hash_in(h[i], st->roots, st->n_roots);
        }
        if (o->kind == DEVUI_ORDER_MOVE) {
            if (devui_order_state_hash(crypto, o->dest_host, o->dest_host_len, (const uint8_t(*)[32])h, o->n_roots,
                                       res->state) != DEVUI_OK) {
                return refuse(res, DEVUI_ORDER_R_FORMAT);
            }
        } else if (devui_order_state_hash(crypto, (const uint8_t *)st->host, strlen(st->host),
                                          (const uint8_t(*)[32])h, o->n_roots, res->state) != DEVUI_OK) {
            return refuse(res, DEVUI_ORDER_R_FORMAT);
        }
        /* removing roots (a strict subset of the ones in use) is at once; adding or swapping waits; MOVE waits */
        res->now = o->kind == DEVUI_ORDER_ROOTS && subset;
    } else if (o->kind == DEVUI_ORDER_KEYS) {
        res->now = who == 3u; /* the active with the backup */
    }
    res->reason = DEVUI_ORDER_OK;
    return DEVUI_ORDER_OK;
}

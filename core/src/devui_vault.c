#include "devui/devui_vault.h"

#include <string.h>

#if DEVUI_VAULT

#define NONCE_MAX 0xFFFFFFFFFFFFFFFFull

static const uint8_t PROLOGUE_MAGIC[14] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'v', 'a', 'u', 'l', 't', 0};
static const char ATTEST_MAGIC[] = "devui.1/vault-key"; /* with its NUL: 18 B */
static const char CROCKFORD[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n-- > 0u) {
        *v++ = 0;
    }
}

/* --- MSG (§3.2: the explicit nonce, the AD, the iflags) --------------------------------------------------------- */

static void nonce_of(uint64_t n, uint8_t out[12])
{
    int i;
    memset(out, 0, 4);
    for (i = 0; i < 8; i++) {
        out[11 - i] = (uint8_t)(n >> (8 * i));
    }
}

int devui_vault_seal(const devui_crypto_t *k, const uint8_t key[32], uint64_t n, uint8_t flags, uint8_t iflags,
                     const uint8_t *data, size_t len, uint8_t *out)
{
    uint8_t nonce[12], ad = (uint8_t)(flags & DEVUI_VAULT_AD_MASK);
    int i;
    if (n == NONCE_MAX || k->aead == NULL) {
        return DEVUI_ERR;
    }
    out[0] = DEVUI_VAULT_MSG;
    for (i = 0; i < 8; i++) {
        out[1 + i] = (uint8_t)(n >> (8 * i));
    }
    out[9] = iflags; /* as given (the connection gives only TEXT and STATE); who opens reads only those two */
    if (len > 0u) {
        memcpy(out + 10, data, len);
    }
    nonce_of(n, nonce);
    return k->aead(k->ctx, true, key, nonce, &ad, 1, out + 9, len + 1u, out + 9) == DEVUI_OK ? DEVUI_OK : DEVUI_ERR;
}

devui_vault_open_t devui_vault_open(const devui_crypto_t *k, const uint8_t key[32], bool has_last, uint64_t last,
                                    const uint8_t *env, size_t len, uint8_t flags, uint8_t *iflags, uint8_t *out,
                                    uint64_t *n)
{
    uint8_t nonce[12], ad = (uint8_t)(flags & DEVUI_VAULT_AD_MASK);
    uint64_t v = 0;
    int i;
    if (len < DEVUI_VAULT_OVERHEAD) {
        return DEVUI_VAULT_OPEN_SHORT;
    }
    if (env[0] != DEVUI_VAULT_MSG) {
        return DEVUI_VAULT_OPEN_KIND;
    }
    for (i = 7; i >= 0; i--) {
        v = (v << 8) | env[1 + i];
    }
    if (v == NONCE_MAX) {
        return DEVUI_VAULT_OPEN_NONCE;
    }
    if (has_last && v <= last) { /* strictly above the last accepted: gaps are fine, a repeat or a reorder is not */
        return DEVUI_VAULT_OPEN_REPLAY;
    }
    nonce_of(v, nonce);
    if (k->aead(k->ctx, false, key, nonce, &ad, 1, env + 9, len - 9u, out) != DEVUI_OK) {
        return DEVUI_VAULT_OPEN_MAC;
    }
    *iflags = (uint8_t)(out[0] & DEVUI_VAULT_IFLAGS);
    *n = v;
    return DEVUI_VAULT_OPEN_OK;
}

/* --- the PSK's text (§4) ------------------------------------------------------------------------------------------ */

int devui_vault_psk_encode(const devui_crypto_t *k, const uint8_t psk[32], char out[DEVUI_VAULT_PSK_TEXT])
{
    uint8_t b[34], h[32];
    uint32_t acc = 0;
    unsigned bits = 0, chars = 0;
    size_t i, o = 0;
    memcpy(b, psk, 32);
    if (k->sha256(k->ctx, psk, 32, h) != DEVUI_OK) {
        out[0] = '\0';
        return DEVUI_ERR;
    }
    b[32] = h[0];
    b[33] = h[1];
    for (i = 0; i <= sizeof b; i++) {
        if (i < sizeof b) {
            acc = (acc << 8) | b[i];
            bits += 8;
        } else {
            acc <<= 3; /* 272 bits and 3 of padding: 55 x 5 */
            bits += 3;
        }
        while (bits >= 5) {
            bits -= 5;
            if (chars > 0 && chars % 5u == 0) {
                out[o++] = '-';
            }
            out[o++] = CROCKFORD[(acc >> bits) & 31u];
            chars++;
        }
        acc &= (1u << bits) - 1u;
    }
    out[o] = '\0';
    wipe(b, sizeof b);
    wipe(h, sizeof h);
    return DEVUI_OK;
}

static int crockford_value(char ch)
{
    const char *p;
    if (ch >= 'a' && ch <= 'z') {
        ch = (char)(ch - 'a' + 'A');
    }
    if (ch == 'O') {
        ch = '0';
    } else if (ch == 'I' || ch == 'L') {
        ch = '1';
    }
    for (p = CROCKFORD; *p != '\0'; p++) {
        if (*p == ch) {
            return (int)(p - CROCKFORD);
        }
    }
    return -1;
}

bool devui_vault_psk_decode(const devui_crypto_t *k, const char *text, uint8_t psk[32])
{
    uint8_t b[34], h[32];
    uint32_t acc = 0;
    unsigned bits = 0, chars = 0;
    size_t o = 0;
    bool ok;
    for (; *text != '\0'; text++) {
        int v;
        if (*text == '-' || *text == ' ') {
            continue;
        }
        v = crockford_value(*text);
        if (v < 0 || chars >= 55u) {
            return false;
        }
        chars++;
        acc = (acc << 5) | (uint32_t)v;
        bits += 5;
        if (bits >= 8 && o < sizeof b) {
            bits -= 8;
            b[o++] = (uint8_t)(acc >> bits);
            acc &= (1u << bits) - 1u;
        }
    }
    /* 55 characters: 34 bytes and 3 bits of padding left, which must be 0 */
    if (chars != 55u || o != sizeof b || bits != 3 || acc != 0) {
        return false;
    }
    ok = k->sha256(k->ctx, b, 32, h) == DEVUI_OK && h[0] == b[32] && h[1] == b[33];
    if (ok) {
        memcpy(psk, b, 32);
    }
    wipe(b, sizeof b);
    wipe(h, sizeof h);
    return ok;
}

int devui_vault_attest_digest(const devui_crypto_t *k, const uint8_t device_id[16], const uint8_t static_pub[32],
                              uint8_t out[32])
{
    uint8_t m[sizeof ATTEST_MAGIC + 16 + 32];
    memcpy(m, ATTEST_MAGIC, sizeof ATTEST_MAGIC);
    memcpy(m + sizeof ATTEST_MAGIC, device_id, 16);
    memcpy(m + sizeof ATTEST_MAGIC + 16, static_pub, 32);
    return k->sha256(k->ctx, m, sizeof m, out) == DEVUI_OK ? DEVUI_OK : DEVUI_ERR;
}

/* --- the keys and the access list (§4, §5) ------------------------------------------------------------------------ */

/* A key of 32 B from the storage: DEVUI_OK; DEVUI_ERR_NOT_FOUND when it was never stored (the only case that draws a
 * new one); DEVUI_ERR when the storage failed to read it or holds another size: never replaced then, since the PSK may
 * be on a label (review of 31/10). */
static int load32(const devui_hal_t *hal, const char *key, uint8_t out[32])
{
    size_t len = 32;
    int rc = hal->storage.load != NULL ? hal->storage.load(hal->storage.ctx, key, out, &len) : DEVUI_ERR_NOT_FOUND;
    if (rc == DEVUI_ERR_NOT_FOUND) {
        return rc;
    }
    return rc == DEVUI_OK && len == 32u ? DEVUI_OK : DEVUI_ERR;
}

static int draw(const devui_hal_t *hal, uint8_t out[32])
{
    int rc = hal->crypto.random(hal->crypto.ctx, out, 32); /* under the entropy guard of the key (scope §6.12) */
    return rc == DEVUI_OK ? DEVUI_OK : rc == DEVUI_ERR_NO_ENTROPY ? rc : DEVUI_ERR;
}

static int store32(const devui_hal_t *hal, const char *key, const uint8_t v[32])
{
    return hal->storage.store != NULL && hal->storage.store(hal->storage.ctx, key, v, 32) == DEVUI_OK ? DEVUI_OK
                                                                                                         : DEVUI_ERR;
}

/* the list in the storage: n (u8), then n x (key || role); never empty, so a storage that keeps no empty value (an NVS
 * blob of 0 B) holds it too */
static int acl_store(const devui_vault_t *v, const devui_hal_t *hal)
{
    uint8_t b[1u + DEVUI_VAULT_ACL_MAX * 33u];
    size_t i;
    b[0] = v->n_acl;
    for (i = 0; i < v->n_acl; i++) {
        memcpy(b + 1u + 33u * i, v->acl_key[i], 32);
        b[1u + 33u * i + 32u] = v->acl_role[i];
    }
    if (hal->storage.store == NULL) {
        return DEVUI_ERR;
    }
    return hal->storage.store(hal->storage.ctx, DEVUI_STORE_VAULT_ACL_KEY, b, 1u + 33u * v->n_acl);
}

void devui_vault_acl_clear(devui_vault_t *v, const devui_hal_t *hal)
{
    wipe(v->acl_key, sizeof v->acl_key);
    memset(v->acl_role, 0, sizeof v->acl_role);
    v->n_acl = 0;
    (void)acl_store(v, hal);
}

int devui_vault_init(devui_vault_t *v, const devui_hal_t *hal, const uint8_t device_id[16], bool fresh)
{
    uint8_t digest[32], b[1u + DEVUI_VAULT_ACL_MAX * 33u], psk[32], key[32];
    size_t len = sizeof b, i;
    int rc, rc_psk, rc_key;
    if (hal->crypto.x25519 == NULL || hal->crypto.aead == NULL || hal->crypto.random == NULL ||
        hal->crypto.sign == NULL || hal->crypto.public_key == NULL) {
        return DEVUI_ERR;
    }
    /* both read (or drawn) before anything is stored: no entropy, or an unreadable key, leaves the storage as it was */
    rc_psk = fresh ? DEVUI_ERR_NOT_FOUND : load32(hal, DEVUI_STORE_VAULT_PSK_KEY, psk);
    rc_key = fresh ? DEVUI_ERR_NOT_FOUND : load32(hal, DEVUI_STORE_VAULT_KEY_KEY, key);
    rc = rc_psk == DEVUI_ERR || rc_key == DEVUI_ERR ? DEVUI_ERR : DEVUI_OK;
    if (rc == DEVUI_OK && rc_psk == DEVUI_ERR_NOT_FOUND) {
        rc = draw(hal, psk);
    }
    if (rc == DEVUI_OK && rc_key == DEVUI_ERR_NOT_FOUND) {
        rc = draw(hal, key);
    }
    if (rc == DEVUI_OK && rc_psk == DEVUI_ERR_NOT_FOUND) {
        rc = store32(hal, DEVUI_STORE_VAULT_PSK_KEY, psk);
    }
    if (rc == DEVUI_OK && rc_key == DEVUI_ERR_NOT_FOUND) {
        rc = store32(hal, DEVUI_STORE_VAULT_KEY_KEY, key);
    }
    if (rc == DEVUI_OK) {
        memcpy(v->psk, psk, 32);
        memcpy(v->s, key, 32);
    }
    wipe(psk, sizeof psk);
    wipe(key, sizeof key);
    if (rc != DEVUI_OK) {
        return rc;
    }
    if (hal->crypto.x25519(hal->crypto.ctx, v->s, NULL, v->s_pub) != DEVUI_OK ||
        hal->crypto.public_key(hal->crypto.ctx, v->id_pub) != DEVUI_OK ||
        devui_vault_attest_digest(&hal->crypto, device_id, v->s_pub, digest) != DEVUI_OK ||
        hal->crypto.sign(hal->crypto.ctx, digest, v->sig) != DEVUI_OK) { /* deterministic (RFC 6979): once per key */
        return DEVUI_ERR;
    }
    memcpy(v->prologue, PROLOGUE_MAGIC, sizeof PROLOGUE_MAGIC);
    memcpy(v->prologue + sizeof PROLOGUE_MAGIC, device_id, 16);
    v->n_acl = 0;
    if (hal->storage.load != NULL &&
        hal->storage.load(hal->storage.ctx, DEVUI_STORE_VAULT_ACL_KEY, b, &len) == DEVUI_OK && len >= 1u &&
        len == 1u + 33u * (size_t)b[0] && b[0] <= DEVUI_VAULT_ACL_MAX) {
        for (i = 0; i < b[0]; i++) {
            uint8_t role = b[1u + 33u * i + 32u];
            if (role < DEVUI_ROLE_OWNER || role > DEVUI_ROLE_READER) {
                continue; /* a role the SDK never stores: not an entry */
            }
            memcpy(v->acl_key[v->n_acl], b + 1u + 33u * i, 32);
            v->acl_role[v->n_acl++] = role;
        }
    }
    v->on = true;
    return DEVUI_OK;
}

/* --- sessions ----------------------------------------------------------------------------------------------------- */

devui_vault_sess_t *devui_vault_sess(devui_vault_t *v, uint16_t session)
{
    size_t i;
    for (i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
        if (v->sess[i].used && v->sess[i].session == session) {
            return &v->sess[i];
        }
    }
    return NULL;
}

static void hs_release(devui_vault_t *v, devui_vault_sess_t *s)
{
    if (s->hs != 0u) {
        devui_vault_hs_t *h = &v->hs[s->hs - 1u];
        wipe(h, sizeof *h);
        s->hs = 0;
    }
}

/* back to NONE: keys and the handshake wiped */
static void sess_reset(devui_vault_t *v, devui_vault_sess_t *s)
{
    hs_release(v, s);
    wipe(s->k_i2r, sizeof s->k_i2r);
    wipe(s->k_r2i, sizeof s->k_r2i);
    s->state = DEVUI_VAULT_NONE;
    s->rx_any = false;
    s->rx_last = 0;
    s->tx_next = 0;
    s->role = 0;
}

void devui_vault_session_open(devui_vault_t *v, uint16_t session, uint8_t role, bool reopened, const uint8_t *user)
{
    devui_vault_sess_t *s = devui_vault_sess(v, session);
    size_t i;
    for (i = 0; s == NULL && i < DEVUI_RX_MAX_SESSIONS; i++) {
        if (!v->sess[i].used) {
            s = &v->sess[i];
        }
    }
    if (s == NULL) {
        return; /* never: the receiver opens at most DEVUI_RX_MAX_SESSIONS */
    }
    sess_reset(v, s);
    memset(s, 0, sizeof *s);
    s->used = true;
    s->session = session;
    s->cloud_role = role;
    s->reopened = reopened;
    if (user != NULL) {
        memcpy(s->user, user, 8);
        s->has_user = true;
    }
}

bool devui_vault_session_close(devui_vault_t *v, uint16_t session)
{
    devui_vault_sess_t *s = devui_vault_sess(v, session);
    bool told;
    if (s == NULL) {
        return false;
    }
    told = s->told;
    sess_reset(v, s);
    memset(s, 0, sizeof *s);
    return told;
}

void devui_vault_sessions_clear(devui_vault_t *v)
{
    wipe(v->sess, sizeof v->sess);
    wipe(v->hs, sizeof v->hs);
}

/* A handshake slot: a free one, or the oldest one's, whose session goes back to NONE. */
static uint8_t hs_take(devui_vault_t *v)
{
    size_t i, best = 0;
    for (i = 0; i < DEVUI_VAULT_HS_SLOTS; i++) {
        if (!v->hs[i].used) {
            best = i;
            break;
        }
        if (v->hs[i].age < v->hs[best].age) {
            best = i;
        }
    }
    if (v->hs[best].used) {
        for (i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
            if (v->sess[i].used && v->sess[i].hs == best + 1u) {
                sess_reset(v, &v->sess[i]);
            }
        }
    }
    memset(&v->hs[best], 0, sizeof v->hs[best]);
    v->hs[best].used = true;
    v->hs[best].age = ++v->hs_clock;
    return (uint8_t)(best + 1u);
}

/* The role the cloud said, as the list keeps it: 1 to 3, anything else the least (reader). */
static uint8_t cloud_role(const devui_vault_sess_t *s)
{
    return s->cloud_role >= DEVUI_ROLE_OWNER && s->cloud_role <= DEVUI_ROLE_READER ? s->cloud_role
                                                                                   : (uint8_t)DEVUI_ROLE_READER;
}

static void alert(devui_vault_t *v, devui_vault_sess_t *s, uint8_t code, uint8_t *reply, size_t cap,
                  devui_vault_rx_t *out)
{
    sess_reset(v, s);
    out->alert = code;
    if (cap >= 2u) {
        reply[0] = DEVUI_VAULT_ALERT;
        reply[1] = code;
        out->reply_len = 2;
    }
}

/* HS3 passed: the access list says whether the key enters, and with which role (§5). False: ALERT 2. */
static bool acl_admit(devui_vault_t *v, const devui_hal_t *hal, devui_vault_sess_t *s, const uint8_t rs[32])
{
    uint8_t cloud = cloud_role(s), stored;
    size_t i;
    for (i = 0; i < v->n_acl; i++) {
        if (memcmp(v->acl_key[i], rs, 32) == 0) {
            /* the less privileged of the two: the cloud demotes, never promotes beyond what the device keeps */
            s->role = v->acl_role[i] > cloud ? v->acl_role[i] : cloud;
            return true;
        }
    }
    if (!v->enroll || v->n_acl >= DEVUI_VAULT_ACL_MAX) {
        return false;
    }
    stored = cloud;
    if (stored == DEVUI_ROLE_OWNER) {
        for (i = 0; i < v->n_acl; i++) {
            if (v->acl_role[i] == DEVUI_ROLE_OWNER) {
                stored = DEVUI_ROLE_OPERATOR; /* owner only while the list has none */
                break;
            }
        }
    }
    memcpy(v->acl_key[v->n_acl], rs, 32);
    v->acl_role[v->n_acl++] = stored;
    (void)acl_store(v, hal); /* a store that failed keeps it in the RAM for this boot only */
    s->role = stored;
    return true;
}

void devui_vault_rx(devui_vault_t *v, const devui_hal_t *hal, uint16_t session, uint8_t hflags, uint32_t options,
                    const uint8_t *env, size_t len, uint8_t *reply, size_t reply_cap, uint8_t *plain,
                    devui_vault_rx_t *out)
{
    devui_vault_sess_t *s = devui_vault_sess(v, session);
    const devui_crypto_t *k = &hal->crypto;
    memset(out, 0, sizeof *out);
    if (s == NULL || len == 0u) {
        out->drop = len == 0u ? "empty envelope" : "no session";
        return;
    }
    switch (env[0]) {
    case DEVUI_VAULT_HS1: {
        uint8_t e[32], payload[DEVUI_VAULT_ATTEST_LEN], none[1];
        size_t n = 0;
        devui_vault_hs_t *h;
        /* an HS1 in any state starts the session's handshake again */
        if (s->state == DEVUI_VAULT_READY && s->told) {
            out->closed = true;
            s->told = false;
        }
        sess_reset(v, s);
        out->consumed = true;
        if (len != DEVUI_VAULT_HS1_LEN || reply_cap < DEVUI_VAULT_HS2_LEN) {
            alert(v, s, DEVUI_VAULT_ALERT_HANDSHAKE, reply, reply_cap, out);
            return;
        }
        s->hs = hs_take(v);
        h = &v->hs[s->hs - 1u];
        if (devui_noise_resp_read1(&h->hs, k, v->prologue, sizeof v->prologue, env + 1, len - 1u, none) != DEVUI_OK) {
            alert(v, s, DEVUI_VAULT_ALERT_HANDSHAKE, reply, reply_cap, out); /* another device_id's prologue */
            return;
        }
        if (k->random(k->ctx, e, sizeof e) != DEVUI_OK) { /* the ephemeral key, under the entropy guard */
            wipe(e, sizeof e);
            out->drop = "no entropy for the ephemeral key";
            alert(v, s, DEVUI_VAULT_ALERT_HANDSHAKE, reply, reply_cap, out);
            return;
        }
        memcpy(payload, v->id_pub, 65);
        memcpy(payload + 65, v->sig, 64);
        reply[0] = DEVUI_VAULT_HS2;
        if (devui_noise_resp_write2(&h->hs, k, e, v->s, v->s_pub, payload, sizeof payload, reply + 1, &n) !=
            DEVUI_OK) {
            wipe(e, sizeof e);
            alert(v, s, DEVUI_VAULT_ALERT_HANDSHAKE, reply, reply_cap, out);
            return;
        }
        wipe(e, sizeof e);
        out->reply_len = 1u + n;
        s->state = DEVUI_VAULT_WAIT_HS3;
        return;
    }
    case DEVUI_VAULT_HS3: {
        uint8_t rs[32], none[1];
        if (s->state == DEVUI_VAULT_READY) {
            out->drop = "HS3 out of a handshake";
            return;
        }
        out->consumed = true;
        if (s->state != DEVUI_VAULT_WAIT_HS3) {
            alert(v, s, DEVUI_VAULT_ALERT_NO_KEYS, reply, reply_cap, out);
            return;
        }
        if (len != DEVUI_VAULT_HS3_LEN ||
            devui_noise_resp_read3(&v->hs[s->hs - 1u].hs, k, v->psk, env + 1, len - 1u, rs, none, s->k_i2r,
                                   s->k_r2i) != DEVUI_OK) {
            alert(v, s, DEVUI_VAULT_ALERT_HANDSHAKE, reply, reply_cap, out); /* the PSK (or the MAC) */
            return;
        }
        hs_release(v, s);
        if (!acl_admit(v, hal, s, rs)) {
            alert(v, s, DEVUI_VAULT_ALERT_ACCESS, reply, reply_cap, out);
            return;
        }
        s->state = DEVUI_VAULT_READY;
        s->rx_any = false;
        s->tx_next = 0;
        s->told = true;
        out->opened = true;
        return;
    }
    case DEVUI_VAULT_MSG: {
        uint8_t iflags = 0;
        uint64_t n = 0;
        devui_vault_open_t r;
        if (s->state != DEVUI_VAULT_READY) {
            alert(v, s, DEVUI_VAULT_ALERT_NO_KEYS, reply, reply_cap, out);
            return;
        }
        if (s->role == DEVUI_ROLE_READER && (options & DEVUI_VAULT_OPT_READER) == 0u) {
            out->drop = "reader session without READER_DATA"; /* as the cloud's 4405, by the device's word */
            return;
        }
        r = devui_vault_open(k, s->k_i2r, s->rx_any, s->rx_last, env, len, hflags, &iflags, plain, &n);
        if (r != DEVUI_VAULT_OPEN_OK) {
            out->drop = r == DEVUI_VAULT_OPEN_SHORT    ? "MSG short"
                        : r == DEVUI_VAULT_OPEN_NONCE  ? "MSG nonce 2^64-1"
                        : r == DEVUI_VAULT_OPEN_REPLAY ? "MSG replayed or reordered"
                                                       : "MSG tag (or AD) does not verify";
            return;
        }
        s->rx_any = true;
        s->rx_last = n;
        out->deliver = true;
        out->iflags = iflags;
        out->len = len - DEVUI_VAULT_OVERHEAD;
        return;
    }
    default:
        out->drop = "envelope of an unknown kind";
        return;
    }
}

#else
typedef int devui_vault_off_t; /* ISO C: no empty translation unit */
#endif /* DEVUI_VAULT */

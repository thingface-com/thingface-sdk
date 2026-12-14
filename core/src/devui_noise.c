#include "devui/devui_noise.h"

#include "devui/devui_config.h"

#include <string.h>

#if DEVUI_VAULT

/* 32 characters: the initial h is the name itself (no hash), Noise §5.2. */
static const char NOISE_NAME[] = "Noise_XXpsk3_25519_AESGCM_SHA256";

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n-- > 0u) {
        *v++ = 0;
    }
}

int devui_noise_hmac(const devui_crypto_t *k, const uint8_t *key, size_t key_len, const uint8_t *data, size_t len,
                     uint8_t out[32])
{
    uint8_t buf[64 + 64];
    uint8_t inner[32];
    size_t i;
    int rc;
    if (key_len > 64u || len > 64u) {
        return DEVUI_ERR;
    }
    memset(buf, 0, 64);
    memcpy(buf, key, key_len);
    for (i = 0; i < 64u; i++) {
        buf[i] ^= 0x36u;
    }
    if (len > 0u) {
        memcpy(buf + 64, data, len);
    }
    rc = k->sha256(k->ctx, buf, 64u + len, inner);
    for (i = 0; i < 64u; i++) {
        buf[i] ^= (uint8_t)(0x36u ^ 0x5Cu);
    }
    memcpy(buf + 64, inner, 32);
    if (rc == DEVUI_OK) {
        rc = k->sha256(k->ctx, buf, 96u, out);
    }
    wipe(buf, sizeof buf);
    wipe(inner, sizeof inner);
    return rc == DEVUI_OK ? DEVUI_OK : DEVUI_ERR;
}

int devui_noise_hkdf(const devui_crypto_t *k, const uint8_t ck[32], const uint8_t *ikm, size_t ikm_len, uint8_t out1[32],
                     uint8_t out2[32], uint8_t *out3)
{
    uint8_t tk[32], b[33];
    int rc;
    if (ikm_len > 32u) {
        return DEVUI_ERR;
    }
    rc = devui_noise_hmac(k, ck, 32, ikm, ikm_len, tk);
    b[0] = 1;
    rc = rc == DEVUI_OK ? devui_noise_hmac(k, tk, 32, b, 1, out1) : rc;
    memcpy(b, out1, 32);
    b[32] = 2;
    rc = rc == DEVUI_OK ? devui_noise_hmac(k, tk, 32, b, 33, out2) : rc;
    if (rc == DEVUI_OK && out3 != NULL) {
        memcpy(b, out2, 32);
        b[32] = 3;
        rc = devui_noise_hmac(k, tk, 32, b, 33, out3);
    }
    wipe(tk, sizeof tk);
    wipe(b, sizeof b);
    return rc;
}

int devui_noise_sym_init(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *prologue, size_t len)
{
    memset(s, 0, sizeof *s);
    memcpy(s->h, NOISE_NAME, 32);
    memcpy(s->ck, s->h, 32);
    return devui_noise_mix_hash(s, k, prologue, len);
}

int devui_noise_mix_hash(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *data, size_t len)
{
    uint8_t buf[32 + DEVUI_NOISE_MIX_MAX];
    if (len > DEVUI_NOISE_MIX_MAX) {
        return DEVUI_ERR;
    }
    memcpy(buf, s->h, 32);
    if (len > 0u) {
        memcpy(buf + 32, data, len);
    }
    return k->sha256(k->ctx, buf, 32u + len, s->h) == DEVUI_OK ? DEVUI_OK : DEVUI_ERR;
}

int devui_noise_mix_key(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *ikm, size_t len)
{
    uint8_t ck[32];
    int rc = devui_noise_hkdf(k, s->ck, ikm, len, ck, s->k, NULL);
    memcpy(s->ck, ck, 32);
    wipe(ck, sizeof ck);
    s->n = 0;
    s->has_k = rc == DEVUI_OK;
    return rc;
}

int devui_noise_mix_key_and_hash(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *ikm, size_t len)
{
    uint8_t ck[32], th[32];
    int rc = devui_noise_hkdf(k, s->ck, ikm, len, ck, th, s->k);
    memcpy(s->ck, ck, 32);
    rc = rc == DEVUI_OK ? devui_noise_mix_hash(s, k, th, 32) : rc;
    wipe(ck, sizeof ck);
    wipe(th, sizeof th);
    s->n = 0;
    s->has_k = rc == DEVUI_OK;
    return rc;
}

/* The DH of the handshake (ee, es, se): the HAL's x25519, and an all-zero result (the peer's key is a point of small
 * order, Noise §12.1) refused here, whatever the port's X25519 does with it (OpenSSL refuses it, the Everest/HACL* of
 * the ESP-IDF port gives the zeros). Read without a branch on the secret bytes. */
static int dh(const devui_crypto_t *k, const uint8_t priv[32], const uint8_t pub[32], uint8_t out[32])
{
    uint8_t acc = 0;
    size_t i;
    if (k->x25519(k->ctx, priv, pub, out) != DEVUI_OK) {
        return DEVUI_ERR;
    }
    for (i = 0; i < 32u; i++) {
        acc |= out[i];
    }
    return acc != 0u ? DEVUI_OK : DEVUI_ERR;
}

/* The nonce of the AESGCM cipher of Noise (§12.4): 32 bits of zeros, then the counter in big-endian. */
static void nonce_of(uint64_t n, uint8_t out[12])
{
    int i;
    memset(out, 0, 4);
    for (i = 0; i < 8; i++) {
        out[11 - i] = (uint8_t)(n >> (8 * i));
    }
}

int devui_noise_encrypt_and_hash(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *in, size_t len,
                                 uint8_t *out)
{
    size_t olen = len;
    if (s->has_k) {
        uint8_t nonce[12];
        nonce_of(s->n, nonce);
        if (k->aead(k->ctx, true, s->k, nonce, s->h, 32, in, len, out) != DEVUI_OK) {
            return DEVUI_ERR;
        }
        s->n++;
        olen += DEVUI_NOISE_TAG;
    } else if (out != in && len > 0u) {
        memmove(out, in, len);
    }
    return devui_noise_mix_hash(s, k, out, olen);
}

int devui_noise_decrypt_and_hash(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *in, size_t len,
                                 uint8_t *out)
{
    uint8_t h[32];
    memcpy(h, s->h, 32);
    /* the hash takes the cipher as it came, before it is opened (out may be in) */
    if (devui_noise_mix_hash(s, k, in, len) != DEVUI_OK) {
        return DEVUI_ERR;
    }
    if (s->has_k) {
        uint8_t nonce[12];
        if (len < DEVUI_NOISE_TAG) {
            return DEVUI_ERR;
        }
        nonce_of(s->n, nonce);
        if (k->aead(k->ctx, false, s->k, nonce, h, 32, in, len, out) != DEVUI_OK) {
            return DEVUI_ERR;
        }
        s->n++;
    } else if (out != in && len > 0u) {
        memmove(out, in, len);
    }
    return DEVUI_OK;
}

int devui_noise_split(const devui_noise_sym_t *s, const devui_crypto_t *k, uint8_t k_i2r[32], uint8_t k_r2i[32])
{
    return devui_noise_hkdf(k, s->ck, NULL, 0, k_i2r, k_r2i, NULL);
}

int devui_noise_resp_read1(devui_noise_resp_t *hs, const devui_crypto_t *k, const uint8_t *prologue,
                           size_t prologue_len, const uint8_t *msg, size_t len, uint8_t *payload)
{
    if (len < DEVUI_NOISE_DH + DEVUI_NOISE_TAG) {
        return DEVUI_ERR;
    }
    memset(hs, 0, sizeof *hs);
    memcpy(hs->re, msg, 32);
    if (devui_noise_sym_init(&hs->sym, k, prologue, prologue_len) != DEVUI_OK ||
        devui_noise_mix_hash(&hs->sym, k, hs->re, 32) != DEVUI_OK ||
        devui_noise_mix_key(&hs->sym, k, hs->re, 32) != DEVUI_OK) { /* psk: the e is a MixKey too (Noise §9.2) */
        return DEVUI_ERR;
    }
    return devui_noise_decrypt_and_hash(&hs->sym, k, msg + 32, len - 32u, payload);
}

int devui_noise_resp_write2(devui_noise_resp_t *hs, const devui_crypto_t *k, const uint8_t e[32], const uint8_t s[32],
                            const uint8_t s_pub[32], const uint8_t *payload, size_t plen, uint8_t *out, size_t *out_len)
{
    uint8_t shared[32];
    int rc;
    memcpy(hs->e, e, 32);
    rc = k->x25519(k->ctx, hs->e, NULL, out); /* e */
    rc = rc == DEVUI_OK ? devui_noise_mix_hash(&hs->sym, k, out, 32) : DEVUI_ERR;
    rc = rc == DEVUI_OK ? devui_noise_mix_key(&hs->sym, k, out, 32) : rc;
    rc = rc == DEVUI_OK ? dh(k, hs->e, hs->re, shared) : rc; /* ee */
    rc = rc == DEVUI_OK ? devui_noise_mix_key(&hs->sym, k, shared, 32) : DEVUI_ERR;
    rc = rc == DEVUI_OK ? devui_noise_encrypt_and_hash(&hs->sym, k, s_pub, 32, out + 32) : rc; /* s */
    rc = rc == DEVUI_OK ? dh(k, s, hs->re, shared) : rc;                                      /* es */
    rc = rc == DEVUI_OK ? devui_noise_mix_key(&hs->sym, k, shared, 32) : DEVUI_ERR;
    rc = rc == DEVUI_OK ? devui_noise_encrypt_and_hash(&hs->sym, k, payload, plen, out + 80) : rc;
    wipe(shared, sizeof shared);
    *out_len = 80u + plen + DEVUI_NOISE_TAG;
    return rc;
}

int devui_noise_resp_read3(devui_noise_resp_t *hs, const devui_crypto_t *k, const uint8_t psk[32], const uint8_t *msg,
                           size_t len, uint8_t rs[32], uint8_t *payload, uint8_t k_i2r[32], uint8_t k_r2i[32])
{
    uint8_t shared[32];
    int rc;
    if (len < 48u + DEVUI_NOISE_TAG) {
        return DEVUI_ERR;
    }
    rc = devui_noise_decrypt_and_hash(&hs->sym, k, msg, 48, rs); /* s */
    rc = rc == DEVUI_OK ? dh(k, hs->e, rs, shared) : rc;            /* se */
    rc = rc == DEVUI_OK ? devui_noise_mix_key(&hs->sym, k, shared, 32) : DEVUI_ERR;
    rc = rc == DEVUI_OK ? devui_noise_mix_key_and_hash(&hs->sym, k, psk, 32) : rc; /* psk */
    rc = rc == DEVUI_OK ? devui_noise_decrypt_and_hash(&hs->sym, k, msg + 48, len - 48u, payload) : rc;
    rc = rc == DEVUI_OK ? devui_noise_split(&hs->sym, k, k_i2r, k_r2i) : rc;
    wipe(shared, sizeof shared);
    wipe(hs->e, sizeof hs->e);
    return rc;
}

#else
typedef int devui_noise_off_t; /* ISO C: no empty translation unit */
#endif /* DEVUI_VAULT */

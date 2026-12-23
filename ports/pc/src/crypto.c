#include "crypto.h"

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/param_build.h>
#include <openssl/rand.h>

#include <string.h>

bool crypto_sha256(const void *p, size_t n, uint8_t out[32])
{
    unsigned int l = 0;
    return EVP_Digest(p, n, out, &l, EVP_sha256(), NULL) == 1 && l == 32u;
}

bool crypto_random(void *out, size_t n)
{
    return n <= 0x7FFFFFFFu && RAND_bytes((unsigned char *)out, (int)n) == 1;
}

/* An EVP_PKEY of P-256 from its uncompressed point and, when there is one, its private scalar. */
static EVP_PKEY *make_key(const uint8_t pub[65], const BIGNUM *priv)
{
    EVP_PKEY *key = NULL;
    OSSL_PARAM_BLD *b = OSSL_PARAM_BLD_new();
    OSSL_PARAM *p = NULL;
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    if (b != NULL && c != NULL && OSSL_PARAM_BLD_push_utf8_string(b, OSSL_PKEY_PARAM_GROUP_NAME, "P-256", 0) == 1 &&
        OSSL_PARAM_BLD_push_octet_string(b, OSSL_PKEY_PARAM_PUB_KEY, pub, 65) == 1 &&
        (priv == NULL || OSSL_PARAM_BLD_push_BN(b, OSSL_PKEY_PARAM_PRIV_KEY, priv) == 1) &&
        (p = OSSL_PARAM_BLD_to_param(b)) != NULL && EVP_PKEY_fromdata_init(c) == 1 &&
        EVP_PKEY_fromdata(c, &key, priv != NULL ? EVP_PKEY_KEYPAIR : EVP_PKEY_PUBLIC_KEY, p) != 1) {
        key = NULL;
    }
    OSSL_PARAM_free(p);
    OSSL_PARAM_BLD_free(b);
    EVP_PKEY_CTX_free(c);
    ERR_clear_error();
    return key;
}

bool identity_load(identity_t *id, const uint8_t secret[32])
{
    EC_GROUP *g = EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
    EC_POINT *q = g != NULL ? EC_POINT_new(g) : NULL;
    BIGNUM *d = BN_secure_new();
    bool ok = false;
    memset(id, 0, sizeof *id);
    if (q != NULL && d != NULL && BN_bin2bn(secret, 32, d) != NULL) {
        BN_set_flags(d, BN_FLG_CONSTTIME);
        if (!BN_is_zero(d) && BN_cmp(d, EC_GROUP_get0_order(g)) < 0 && EC_POINT_mul(g, q, d, NULL, NULL, NULL) == 1 &&
            EC_POINT_point2oct(g, q, POINT_CONVERSION_UNCOMPRESSED, id->pub, sizeof id->pub, NULL) == sizeof id->pub) {
            id->key = make_key(id->pub, d);
            ok = id->key != NULL;
        }
    }
    BN_clear_free(d);
    EC_POINT_free(q);
    EC_GROUP_free(g);
    ERR_clear_error();
    return ok;
}

bool identity_new(identity_t *id, uint8_t secret[32])
{
    int i;
    for (i = 0; i < 100; i++) { /* a draw out of the curve's order (2^-32 of them) is drawn again */
        if (RAND_priv_bytes(secret, 32) != 1) {
            return false;
        }
        if (identity_load(id, secret)) {
            return true;
        }
    }
    return false;
}

void identity_free(identity_t *id)
{
    EVP_PKEY_free(id->key);
    memset(id, 0, sizeof *id);
}

static int c_random(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    return RAND_priv_bytes(out, (int)n) == 1 ? DEVUI_OK : DEVUI_ERR_NO_ENTROPY;
}

static int c_random_common(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    return crypto_random(out, n) ? DEVUI_OK : DEVUI_ERR;
}

static int c_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    (void)ctx;
    return crypto_sha256(data, n, out) ? DEVUI_OK : DEVUI_ERR;
}

static int c_pubkey(void *ctx, uint8_t out[65])
{
    memcpy(out, ((identity_t *)ctx)->pub, 65);
    return DEVUI_OK;
}

/* The nonce is OpenSSL's: drawn with the key and the hash mixed in, so a weak RNG alone does not give the key away. */
static int c_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(((identity_t *)ctx)->key, NULL);
    uint8_t der[80];
    size_t n = sizeof der;
    const unsigned char *p = der;
    ECDSA_SIG *e = NULL;
    const BIGNUM *r, *s;
    int rc = DEVUI_ERR;
    if (c != NULL && EVP_PKEY_sign_init(c) == 1 && EVP_PKEY_CTX_set_signature_md(c, EVP_sha256()) == 1 &&
        EVP_PKEY_sign(c, der, &n, hash, 32) == 1 && (e = d2i_ECDSA_SIG(NULL, &p, (long)n)) != NULL) {
        ECDSA_SIG_get0(e, &r, &s);
        rc = BN_bn2binpad(r, sig, 32) == 32 && BN_bn2binpad(s, sig + 32, 32) == 32 ? DEVUI_OK : DEVUI_ERR;
    }
    ECDSA_SIG_free(e);
    EVP_PKEY_CTX_free(c);
    ERR_clear_error();
    return rc;
}

static int c_verify(void *ctx, const uint8_t key[65], const uint8_t hash[32], const uint8_t *sig)
{
    EVP_PKEY *k = key[0] == 4 ? make_key(key, NULL) : NULL; /* a point off the curve is refused here */
    EVP_PKEY_CTX *c = NULL;
    ECDSA_SIG *e = NULL;
    BIGNUM *r = NULL, *s = NULL;
    unsigned char *der = NULL;
    int n, rc = DEVUI_ERR;
    (void)ctx;
    if (k == NULL) {
        return DEVUI_ERR;
    }
    if (sig == NULL) {
        rc = DEVUI_OK;
    } else if ((e = ECDSA_SIG_new()) != NULL && (r = BN_bin2bn(sig, 32, NULL)) != NULL &&
               (s = BN_bin2bn(sig + 32, 32, NULL)) != NULL && ECDSA_SIG_set0(e, r, s) == 1) {
        r = s = NULL; /* e's */
        n = i2d_ECDSA_SIG(e, &der);
        c = EVP_PKEY_CTX_new(k, NULL);
        if (n > 0 && c != NULL && EVP_PKEY_verify_init(c) == 1 && EVP_PKEY_CTX_set_signature_md(c, EVP_sha256()) == 1 &&
            EVP_PKEY_verify(c, der, (size_t)n, hash, 32) == 1) {
            rc = DEVUI_OK;
        }
    }
    OPENSSL_free(der);
    BN_free(r);
    BN_free(s);
    ECDSA_SIG_free(e);
    EVP_PKEY_CTX_free(c);
    EVP_PKEY_free(k);
    ERR_clear_error();
    return rc;
}

static int c_x25519(void *ctx, const uint8_t scalar[32], const uint8_t *point, uint8_t out[32])
{
    EVP_PKEY *priv = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, scalar, 32); /* clamped by OpenSSL */
    EVP_PKEY *peer = NULL;
    EVP_PKEY_CTX *c = NULL;
    size_t n = 32;
    int rc = DEVUI_ERR;
    (void)ctx;
    if (priv != NULL && point == NULL) {
        rc = EVP_PKEY_get_raw_public_key(priv, out, &n) == 1 && n == 32 ? DEVUI_OK : DEVUI_ERR;
    } else if (priv != NULL) {
        peer = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, point, 32);
        c = peer != NULL ? EVP_PKEY_CTX_new(priv, NULL) : NULL;
        /* an all-zero result (a point of small order) is refused by OpenSSL, as devui_hal.h allows */
        if (c != NULL && EVP_PKEY_derive_init(c) == 1 && EVP_PKEY_derive_set_peer(c, peer) == 1 &&
            EVP_PKEY_derive(c, out, &n) == 1 && n == 32) {
            rc = DEVUI_OK;
        }
    }
    EVP_PKEY_CTX_free(c);
    EVP_PKEY_free(peer);
    EVP_PKEY_free(priv);
    ERR_clear_error();
    return rc;
}

static int c_aead(void *ctx, bool seal, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad, size_t ad_len,
                  const uint8_t *in, size_t len, uint8_t *out)
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    size_t body = seal ? len : len - 16u;
    uint8_t tag[16], end[16];
    int n = 0;
    bool ok;
    (void)ctx;
    if (c == NULL || len > 0x7FFFFFFFu || ad_len > 0x7FFFFFFFu || (!seal && len < 16u)) {
        EVP_CIPHER_CTX_free(c);
        return DEVUI_ERR;
    }
    if (!seal) {
        memcpy(tag, in + body, 16); /* before out, which may be in, is written */
    }
    ok = EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, key, nonce, seal ? 1 : 0) == 1; /* 12 B: GCM's own nonce size */
    ok = ok && (ad_len == 0 || EVP_CipherUpdate(c, NULL, &n, ad, (int)ad_len) == 1);
    ok = ok && (body == 0 || (EVP_CipherUpdate(c, out, &n, in, (int)body) == 1 && (size_t)n == body));
    ok = ok && (seal || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, 16, tag) == 1);
    ok = ok && EVP_CipherFinal_ex(c, end, &n) == 1 && n == 0;
    ok = ok && (!seal || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, 16, out + body) == 1);
    EVP_CIPHER_CTX_free(c);
    ERR_clear_error();
    return ok ? DEVUI_OK : DEVUI_ERR;
}

void crypto_hal(devui_crypto_t *c, identity_t *id)
{
    memset(c, 0, sizeof *c);
    c->random = c_random;
    c->random_common = c_random_common;
    c->sha256 = c_sha256;
    c->public_key = c_pubkey;
    c->sign = c_sign;
    c->verify = c_verify;
    c->x25519 = c_x25519;
    c->aead = c_aead;
    c->ctx = id;
}

/* P-256 for the tests of the trust orders, by OpenSSL 3 (p256.h). */

#include "p256.h"

#include "devui/devui_hal.h"

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <string.h>

int test_p256_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    unsigned int len = 0;
    (void)ctx;
    return EVP_Digest(data, n, out, &len, EVP_sha256(), NULL) == 1 && len == 32 ? DEVUI_OK : DEVUI_ERR;
}

static EVP_PKEY *from_point(const uint8_t key[65], const uint8_t *d)
{
    EVP_PKEY_CTX *pc = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
    EVP_PKEY *k = NULL;
    OSSL_PARAM params[4];
    uint8_t priv[32];
    int n = 0;
    params[n++] = OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, (char *)"P-256", 0);
    params[n++] = OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, (void *)key, 65);
    if (d != NULL) {
        BIGNUM *b = BN_bin2bn(d, 32, NULL);
        if (b == NULL || BN_bn2nativepad(b, priv, 32) != 32) {
            BN_free(b);
            EVP_PKEY_CTX_free(pc);
            return NULL;
        }
        BN_free(b);
        params[n++] = OSSL_PARAM_construct_BN(OSSL_PKEY_PARAM_PRIV_KEY, priv, sizeof priv);
    }
    params[n] = OSSL_PARAM_construct_end();
    if (pc == NULL || EVP_PKEY_fromdata_init(pc) != 1 ||
        EVP_PKEY_fromdata(pc, &k, d != NULL ? EVP_PKEY_KEYPAIR : EVP_PKEY_PUBLIC_KEY, params) != 1) {
        k = NULL;
    }
    EVP_PKEY_CTX_free(pc);
    ERR_clear_error();
    return k;
}

int test_p256_verify(void *ctx, const uint8_t key[65], const uint8_t hash[32], const uint8_t *sig)
{
    EVP_PKEY *k;
    EVP_PKEY_CTX *vc = NULL;
    ECDSA_SIG *es = NULL;
    unsigned char *der = NULL;
    int der_len, rc = DEVUI_ERR;
    (void)ctx;
    if (key[0] != 0x04u || (k = from_point(key, NULL)) == NULL) {
        return DEVUI_ERR;
    }
    vc = EVP_PKEY_CTX_new(k, NULL);
    if (sig == NULL) {
        rc = vc != NULL && EVP_PKEY_public_check(vc) == 1 ? DEVUI_OK : DEVUI_ERR;
    } else if (vc != NULL && (es = ECDSA_SIG_new()) != NULL) {
        BIGNUM *r = BN_bin2bn(sig, 32, NULL), *s = BN_bin2bn(sig + 32, 32, NULL);
        if (r != NULL && s != NULL && ECDSA_SIG_set0(es, r, s) == 1) {
            der_len = i2d_ECDSA_SIG(es, &der);
            if (der_len > 0 && EVP_PKEY_verify_init(vc) == 1 && EVP_PKEY_CTX_set_signature_md(vc, EVP_sha256()) == 1 &&
                EVP_PKEY_verify(vc, der, (size_t)der_len, hash, 32) == 1) {
                rc = DEVUI_OK;
            }
        } else {
            BN_free(r);
            BN_free(s);
        }
    }
    OPENSSL_free(der);
    ECDSA_SIG_free(es);
    EVP_PKEY_CTX_free(vc);
    EVP_PKEY_free(k);
    ERR_clear_error();
    return rc;
}

int test_p256_vector_key(const char *label, uint8_t d[32], uint8_t pub[65])
{
    static const char pre[] = "devui.1 vetores: chave descartavel ";
    uint8_t text[160], h[32];
    size_t lp = sizeof pre - 1, ll = strlen(label);
    EC_GROUP *g = EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
    EC_POINT *pt = g != NULL ? EC_POINT_new(g) : NULL;
    BIGNUM *b = NULL, *m = BN_new();
    BN_CTX *bc = BN_CTX_new();
    int rc = -1;
    if (lp + ll <= sizeof text && pt != NULL && m != NULL && bc != NULL) {
        memcpy(text, pre, lp);
        memcpy(text + lp, label, ll);
        (void)test_p256_sha256(NULL, text, lp + ll, h);
        b = BN_bin2bn(h, 32, NULL);
        if (b != NULL && BN_mod(m, b, EC_GROUP_get0_order(g), bc) == 1 && BN_bn2binpad(m, d, 32) == 32 &&
            EC_POINT_mul(g, pt, m, NULL, NULL, bc) == 1 &&
            EC_POINT_point2oct(g, pt, POINT_CONVERSION_UNCOMPRESSED, pub, 65, bc) == 65) {
            rc = 0;
        }
    }
    BN_free(b);
    BN_free(m);
    BN_CTX_free(bc);
    EC_POINT_free(pt);
    EC_GROUP_free(g);
    return rc;
}

int test_p256_sign(const uint8_t d[32], const uint8_t hash[32], uint8_t sig[64])
{
    EC_GROUP *g = EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
    EC_POINT *pt = g != NULL ? EC_POINT_new(g) : NULL;
    BIGNUM *b = BN_bin2bn(d, 32, NULL);
    uint8_t pub[65], der[80];
    size_t der_len = sizeof der;
    const unsigned char *p = der;
    EVP_PKEY *k = NULL;
    EVP_PKEY_CTX *sc = NULL;
    ECDSA_SIG *es = NULL;
    const BIGNUM *r, *s;
    int rc = -1;
    if (pt != NULL && b != NULL && EC_POINT_mul(g, pt, b, NULL, NULL, NULL) == 1 &&
        EC_POINT_point2oct(g, pt, POINT_CONVERSION_UNCOMPRESSED, pub, sizeof pub, NULL) == 65 &&
        (k = from_point(pub, d)) != NULL && (sc = EVP_PKEY_CTX_new(k, NULL)) != NULL && EVP_PKEY_sign_init(sc) == 1 &&
        EVP_PKEY_CTX_set_signature_md(sc, EVP_sha256()) == 1 && EVP_PKEY_sign(sc, der, &der_len, hash, 32) == 1 &&
        (es = d2i_ECDSA_SIG(NULL, &p, (long)der_len)) != NULL) {
        ECDSA_SIG_get0(es, &r, &s);
        if (BN_bn2binpad(r, sig, 32) == 32 && BN_bn2binpad(s, sig + 32, 32) == 32) {
            rc = 0;
        }
    }
    ECDSA_SIG_free(es);
    EVP_PKEY_CTX_free(sc);
    EVP_PKEY_free(k);
    BN_free(b);
    EC_POINT_free(pt);
    EC_GROUP_free(g);
    return rc;
}

/* K = HMAC_K(V || sep || rest), then V = HMAC_K(V): RFC 6979 3.2 d to g, and the retry of h (rest empty) */
static int det_step(uint8_t K[32], uint8_t V[32], uint8_t sep, const uint8_t *rest, size_t rest_len)
{
    uint8_t buf[32 + 1 + 64], out[32];
    unsigned int len = 0;
    size_t n = 32;
    memcpy(buf, V, 32);
    buf[n++] = sep;
    if (rest_len > 0) {
        memcpy(buf + n, rest, rest_len);
        n += rest_len;
    }
    if (HMAC(EVP_sha256(), K, 32, buf, n, out, &len) == NULL || len != 32) {
        return -1;
    }
    memcpy(K, out, 32);
    if (HMAC(EVP_sha256(), K, 32, V, 32, out, &len) == NULL || len != 32) {
        return -1;
    }
    memcpy(V, out, 32);
    return 0;
}

int test_p256_sign_det(const uint8_t d[32], const uint8_t hash[32], uint8_t sig[64])
{
    EC_GROUP *g = EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
    const BIGNUM *n = g != NULL ? EC_GROUP_get0_order(g) : NULL;
    EC_POINT *pt = g != NULL ? EC_POINT_new(g) : NULL;
    BN_CTX *bc = BN_CTX_new();
    BIGNUM *x = BN_bin2bn(d, 32, NULL), *z = BN_bin2bn(hash, 32, NULL), *k = BN_new(), *r = BN_new(), *s = BN_new(),
           *t = BN_new();
    uint8_t K[32], V[32], seed[64], out[32];
    unsigned int len = 0;
    int rc = -1, i;
    if (n == NULL || pt == NULL || bc == NULL || x == NULL || z == NULL || k == NULL || r == NULL || s == NULL ||
        t == NULL || BN_nnmod(t, z, n, bc) != 1) {
        goto done;
    }
    /* the seed: int2octets(x) || bits2octets(h1), h1 mod n (qlen = hlen = 256) */
    memcpy(seed, d, 32);
    if (BN_bn2binpad(t, seed + 32, 32) != 32) {
        goto done;
    }
    memset(V, 0x01, sizeof V);
    memset(K, 0x00, sizeof K);
    if (det_step(K, V, 0, seed, 64) != 0 || det_step(K, V, 1, seed, 64) != 0) {
        goto done;
    }
    for (i = 0; i < 64; i++) { /* a k out of [1, n) has odds of ~2^-32 a try */
        if (HMAC(EVP_sha256(), K, 32, V, 32, out, &len) == NULL || len != 32) {
            goto done;
        }
        memcpy(V, out, 32);
        if (BN_bin2bn(V, 32, k) == NULL) {
            goto done;
        }
        if (!BN_is_zero(k) && BN_cmp(k, n) < 0) {
            break;
        }
        if (det_step(K, V, 0, NULL, 0) != 0) {
            goto done;
        }
    }
    /* r = x(kG) mod n; s = k^-1 (z + r x) mod n, the s as it comes (no low-s) */
    if (i < 64 && EC_POINT_mul(g, pt, k, NULL, NULL, bc) == 1 &&
        EC_POINT_get_affine_coordinates(g, pt, t, NULL, bc) == 1 && BN_nnmod(r, t, n, bc) == 1 &&
        BN_mod_mul(t, r, x, n, bc) == 1 && BN_mod_add(t, t, z, n, bc) == 1 && BN_mod_inverse(s, k, n, bc) != NULL &&
        BN_mod_mul(s, s, t, n, bc) == 1 && !BN_is_zero(r) && !BN_is_zero(s) && BN_bn2binpad(r, sig, 32) == 32 &&
        BN_bn2binpad(s, sig + 32, 32) == 32) {
        rc = 0;
    }
done:
    BN_free(x);
    BN_free(z);
    BN_free(k);
    BN_free(r);
    BN_free(s);
    BN_free(t);
    BN_CTX_free(bc);
    EC_POINT_free(pt);
    EC_GROUP_free(g);
    return rc;
}

int test_p256_pub(const uint8_t d[32], uint8_t pub[65])
{
    EC_GROUP *g = EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
    EC_POINT *pt = g != NULL ? EC_POINT_new(g) : NULL;
    BIGNUM *b = BN_bin2bn(d, 32, NULL);
    int rc = -1;
    if (pt != NULL && b != NULL && EC_POINT_mul(g, pt, b, NULL, NULL, NULL) == 1 &&
        EC_POINT_point2oct(g, pt, POINT_CONVERSION_UNCOMPRESSED, pub, 65, NULL) == 65) {
        rc = 0;
    }
    BN_free(b);
    EC_POINT_free(pt);
    EC_GROUP_free(g);
    return rc;
}

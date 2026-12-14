/* The crypto HAL's x25519 and aead by OpenSSL 3 (devui_posix_vault.h). */

#include "devui/devui_posix_vault.h"

#include "devui/devui_hal.h"

#include <openssl/err.h>
#include <openssl/evp.h>

#include <string.h>

int devui_posix_x25519(void *ctx, const uint8_t scalar[32], const uint8_t *point, uint8_t out[32])
{
    EVP_PKEY *priv = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, scalar, 32); /* clamped by OpenSSL */
    EVP_PKEY *peer = NULL;
    EVP_PKEY_CTX *dc = NULL;
    size_t len = 32;
    int rc = DEVUI_ERR;
    (void)ctx;
    if (priv == NULL) {
        goto done;
    }
    if (point == NULL) {
        rc = EVP_PKEY_get_raw_public_key(priv, out, &len) == 1 && len == 32 ? DEVUI_OK : DEVUI_ERR;
        goto done;
    }
    peer = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, point, 32);
    dc = peer != NULL ? EVP_PKEY_CTX_new(priv, NULL) : NULL;
    /* OpenSSL refuses an all-zero result (a point of small order): DEVUI_ERR, as devui_hal.h allows */
    if (dc != NULL && EVP_PKEY_derive_init(dc) == 1 && EVP_PKEY_derive_set_peer(dc, peer) == 1 &&
        EVP_PKEY_derive(dc, out, &len) == 1 && len == 32) {
        rc = DEVUI_OK;
    }
done:
    EVP_PKEY_CTX_free(dc);
    EVP_PKEY_free(peer);
    EVP_PKEY_free(priv);
    ERR_clear_error();
    return rc;
}

int devui_posix_aead(void *ctx, bool seal, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad,
                     size_t ad_len, const uint8_t *in, size_t len, uint8_t *out)
{
    EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
    size_t body;
    int n = 0, ok;
    uint8_t tag[16];
    (void)ctx;
    if (c == NULL || len > 0x7FFFFFFFu || ad_len > 0x7FFFFFFFu || (!seal && len < 16u)) {
        EVP_CIPHER_CTX_free(c);
        return DEVUI_ERR;
    }
    body = seal ? len : len - 16u;
    if (!seal) {
        memcpy(tag, in + body, 16); /* before out (maybe in) is written */
    }
    ok = EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, NULL, NULL, seal ? 1 : 0) == 1 &&
         EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) == 1 &&
         EVP_CipherInit_ex(c, NULL, NULL, key, nonce, seal ? 1 : 0) == 1;
    if (ok && ad_len > 0u) {
        ok = EVP_CipherUpdate(c, NULL, &n, ad, (int)ad_len) == 1;
    }
    if (ok && body > 0u) {
        ok = EVP_CipherUpdate(c, out, &n, in, (int)body) == 1 && (size_t)n == body;
    }
    if (ok && !seal) {
        ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, 16, tag) == 1;
    }
    if (ok) {
        uint8_t fin[16];
        ok = EVP_CipherFinal_ex(c, fin, &n) == 1 && n == 0; /* open: the tag is checked here */
    }
    if (ok && seal) {
        ok = EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, 16, out + body) == 1;
    }
    EVP_CIPHER_CTX_free(c);
    ERR_clear_error();
    return ok ? DEVUI_OK : DEVUI_ERR;
}

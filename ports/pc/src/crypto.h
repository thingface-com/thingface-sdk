#ifndef DEVUI_PC_CRYPTO_H
#define DEVUI_PC_CRYPTO_H

/* The core's crypto (devui_hal.h) by OpenSSL 3, and the device's identity: a P-256 key. */

#include "devui/devui_hal.h"

#include <openssl/evp.h>

typedef struct {
    EVP_PKEY *key;
    uint8_t pub[65];
} identity_t;

bool identity_new(identity_t *id, uint8_t secret[32]);        /* a new key, and its private scalar, to be kept */
bool identity_load(identity_t *id, const uint8_t secret[32]); /* false: not a key of the curve */
void identity_free(identity_t *id);
/* Fills the HAL's crypto; ctx is the identity. */
void crypto_hal(devui_crypto_t *c, identity_t *id);
bool crypto_sha256(const void *p, size_t n, uint8_t out[32]);
bool crypto_random(void *out, size_t n);

#endif /* DEVUI_PC_CRYPTO_H */

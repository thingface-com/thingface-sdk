#ifndef DEVUI_POSIX_VAULT_H
#define DEVUI_POSIX_VAULT_H

/* The crypto HAL's x25519 and aead (devui_hal.h; the vault mode, F3 T8.2, P79) by OpenSSL 3: X25519 (RFC 7748) and
 * AES-256-GCM. The POSIX port sets them in its HAL; the tests and the host measurement use the same functions. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int devui_posix_x25519(void *ctx, const uint8_t scalar[32], const uint8_t *point, uint8_t out[32]);
int devui_posix_aead(void *ctx, bool seal, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad,
                     size_t ad_len, const uint8_t *in, size_t len, uint8_t *out);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_POSIX_VAULT_H */

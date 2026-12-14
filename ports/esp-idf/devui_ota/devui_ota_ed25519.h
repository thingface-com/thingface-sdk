#ifndef DEVUI_OTA_ED25519_H
#define DEVUI_OTA_ED25519_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* devui_crypto_t.ed25519_verify on Monocypher (devui_ota_ed25519.c): DEVUI_OK or DEVUI_ERR. */
int devui_ota_ed25519_verify(void *ctx, const uint8_t pub[32], const uint8_t *msg, size_t len, const uint8_t sig[64]);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_OTA_ED25519_H */

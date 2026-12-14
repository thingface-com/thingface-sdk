/* The crypto HAL's x25519 of the ESP-IDF port (the vault mode, CONFIG_DEVUI_VAULT; F3 T8.2, P79): the Everest/HACL*
 * Curve25519 that ships inside the IDF's mbedTLS (3rdparty/everest), formally verified and constant time, 2.2 times
 * faster than mbedTLS's ECP on the ESP32 (scope §10.3: the handshake in 135 ms against 300). The IDF builds that library
 * without MBEDTLS_ECDH_VARIANT_EVEREST_ENABLED, so its sources compile to nothing there; this unit compiles the same
 * file with the variant on (as tools/medicao/medicao-cofre measured it), with its one public function renamed, so it
 * never collides with an mbedTLS configured with the variant. No library new to the SDK. */

#include "sdkconfig.h"

#if CONFIG_DEVUI_VAULT

#include <stdint.h>
#include <string.h>

#include "mbedtls/platform_util.h"

#define MBEDTLS_ECDH_VARIANT_EVEREST_ENABLED
#define Hacl_Curve25519_crypto_scalarmult devui_hacl_curve25519
#include "Hacl_Curve25519_joined.c"

int devui_esp_x25519(void *ctx, const uint8_t scalar[32], const uint8_t *point, uint8_t out[32]);

int devui_esp_x25519(void *ctx, const uint8_t scalar[32], const uint8_t *point, uint8_t out[32])
{
    static const uint8_t base[32] = {9};
    uint8_t k[32], u[32];
    (void)ctx;
    memcpy(k, scalar, 32); /* HACL* clamps its copy (RFC 7748 §5); its arguments are not const */
    memcpy(u, point != NULL ? point : base, 32);
    devui_hacl_curve25519(out, k, u);
    mbedtls_platform_zeroize(k, sizeof k); /* a memset of a buffer not read again may be dropped by the compiler */
    return 0; /* an all-zero result (a point of small order) is refused by the core (devui_noise.c) */
}

#endif /* CONFIG_DEVUI_VAULT */

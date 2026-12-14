/* The HAL's Ed25519 (devui_crypto_t.ed25519_verify; P87, firmware-1.md §4) on Monocypher 4.0.2 (monocypher/, BSD-2-Clause
 * or CC0-1.0, NOTICE): crypto_ed25519_check, the Ed25519 of RFC 8032 with SHA-512 (Monocypher's optional file; its
 * crypto_eddsa_* are with BLAKE2b, another algorithm). Isolated in this file so the library chosen by the T37.4's
 * measurement replaces it without touching anything else: the core already refused what the spec refuses by form
 * (devui_fw_ed25519_verify), and only the equation is left here. Pure C, no ESP-IDF header: the host tests build it
 * too (tests/test_fw_vec.c, tests/test_ota.c). */

#include "devui_ota_ed25519.h"

#include "devui/devui_hal.h"
#include "monocypher-ed25519.h"

int devui_ota_ed25519_verify(void *ctx, const uint8_t pub[32], const uint8_t *msg, size_t len, const uint8_t sig[64])
{
    (void)ctx;
    return crypto_ed25519_check(sig, pub, msg, len) == 0 ? DEVUI_OK : DEVUI_ERR;
}

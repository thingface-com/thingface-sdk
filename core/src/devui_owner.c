#include "devui/devui_owner.h"

#include "devui/devui_config.h"
#include "devui/devui_proto.h"

#include <string.h>

/* "devui.1/owner" and its NUL: the context at the head of the signed message (spec §13c.7) */
static const uint8_t context[14] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'o', 'w', 'n', 'e', 'r', 0};
/* "devui.1/unown" and "devui.1/owner-key", with their NUL (spec §13c.8, P72) */
static const uint8_t context_unown[14] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'u', 'n', 'o', 'w', 'n', 0};
/* "devui.1/unown-wifi", with its NUL (spec §13c.8, B2, P88) */
static const uint8_t context_unown_wifi[19] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'u', 'n',
                                               'o', 'w', 'n', '-', 'w', 'i', 'f', 'i', 0};
static const uint8_t context_key[18] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'o',
                                        'w', 'n', 'e', 'r', '-', 'k', 'e', 'y', 0};

const char *devui_owner_reason_name(devui_owner_verdict_t v)
{
    switch (v) {
    case DEVUI_OWNER_UNSIGNED:
        return "unsigned";
    case DEVUI_OWNER_KEY:
        return "key";
    case DEVUI_OWNER_SIGNATURE:
        return "signature";
    case DEVUI_OWNER_STALE:
        return "stale";
    case DEVUI_OWNER_POINT:
        return "point";
    default:
        return "";
    }
}

/* sig (72 B: fingerprint || r || s; NULL: absent) over SHA-256(msg) by one of keys (n_keys > 0): DEVUI_OWNER_OK with
 * *signer its index, or UNSIGNED, KEY or SIGNATURE. */
static devui_owner_verdict_t verify(const devui_crypto_t *crypto, const uint8_t (*keys)[65], size_t n_keys,
                                    const uint8_t *msg, size_t len, const uint8_t *sig, size_t *signer)
{
    uint8_t key[65], fp[32], digest[32];
    size_t i;
    bool found = false;
    if (sig == NULL) {
        return DEVUI_OWNER_UNSIGNED;
    }
    if (crypto == NULL || crypto->sha256 == NULL || crypto->verify == NULL) {
        return DEVUI_OWNER_SIGNATURE; /* no way to check it: never taken as checked */
    }
    for (i = 0; i < n_keys && i < DEVUI_OWNER_KEYS_MAX && !found; i++) {
        DEVUI_CONST_READ(key, keys[i], sizeof key); /* in the flash on the ESP8266 (or in the RAM: P72) */
        if (crypto->sha256(crypto->ctx, key, sizeof key, fp) != DEVUI_OK) {
            return DEVUI_OWNER_SIGNATURE;
        }
        found = memcmp(fp, sig, 8) == 0;
    }
    if (!found) {
        return DEVUI_OWNER_KEY;
    }
    if (crypto->sha256(crypto->ctx, msg, len, digest) != DEVUI_OK ||
        crypto->verify(crypto->ctx, key, digest, sig + 8) != DEVUI_OK) {
        return DEVUI_OWNER_SIGNATURE;
    }
    if (signer != NULL) {
        *signer = i - 1u;
    }
    return DEVUI_OWNER_OK;
}

devui_owner_verdict_t devui_owner_check(const devui_crypto_t *crypto, const uint8_t (*keys)[65], size_t n_keys,
                                        const uint8_t device_id[16], uint32_t stored, bool frame, uint32_t gen,
                                        const uint8_t *sig)
{
    uint8_t msg[sizeof context + 16u + 4u];
    if (gen == stored) {
        return DEVUI_OWNER_SAME; /* nothing, not even the check (§13c.7, step 1) */
    }
    if (n_keys > 0u && keys != NULL) {
        devui_owner_verdict_t v;
        memcpy(msg, context, sizeof context);
        memcpy(msg + sizeof context, device_id, 16);
        devui_put_u32(msg + sizeof context + 16u, gen);
        v = verify(crypto, keys, n_keys, msg, sizeof msg, sig, NULL);
        if (v != DEVUI_OWNER_OK) {
            return v;
        }
    }
    return (stored != 0u || frame) ? DEVUI_OWNER_EVENT : DEVUI_OWNER_STORE;
}

devui_owner_verdict_t devui_owner_unown_check(const devui_crypto_t *crypto, const uint8_t (*keys)[65], size_t n_keys,
                                              const uint8_t device_id[16], uint32_t gen, const uint8_t *sig)
{
    uint8_t msg[sizeof context_unown + 16u + 4u];
    if (n_keys == 0u || keys == NULL || gen == 0u) {
        return DEVUI_OWNER_OK; /* the F2's rule, or no signed ownership to end: the limbo unsigned */
    }
    if (sig == NULL) {
        return DEVUI_OWNER_UNSIGNED;
    }
    if (devui_get_u32(sig) < gen) {
        return DEVUI_OWNER_STALE; /* the end of an earlier ownership (one replayed after a new pairing) */
    }
    memcpy(msg, context_unown, sizeof context_unown);
    memcpy(msg + sizeof context_unown, device_id, 16);
    memcpy(msg + sizeof context_unown + 16u, sig, 4); /* the generation in the TLV, as it came (u32 LE) */
    return verify(crypto, keys, n_keys, msg, sizeof msg, sig + 4, NULL);
}

devui_owner_verdict_t devui_owner_unown_wifi_check(const devui_crypto_t *crypto, const uint8_t (*keys)[65],
                                                   size_t n_keys, const uint8_t device_id[16], uint32_t gen,
                                                   const uint8_t *sig)
{
    uint8_t msg[sizeof context_unown_wifi + 16u + 4u];
    if (sig == NULL) {
        return DEVUI_OWNER_UNSIGNED; /* no request: the network stays */
    }
    if (n_keys == 0u || keys == NULL || gen == 0u) {
        return DEVUI_OWNER_OK; /* as the unlink itself: no signed ownership, the request as it came */
    }
    if (devui_get_u32(sig) < gen) {
        return DEVUI_OWNER_STALE;
    }
    memcpy(msg, context_unown_wifi, sizeof context_unown_wifi);
    memcpy(msg + sizeof context_unown_wifi, device_id, 16);
    memcpy(msg + sizeof context_unown_wifi + 16u, sig, 4);
    return verify(crypto, keys, n_keys, msg, sizeof msg, sig + 4, NULL);
}

devui_owner_verdict_t devui_owner_key_check(const devui_crypto_t *crypto, const uint8_t (*keys)[65], size_t n_keys,
                                            const uint8_t device_id[16], uint32_t stored, uint32_t seq,
                                            const uint8_t point[65], const uint8_t *sig, size_t *signer)
{
    uint8_t msg[sizeof context_key + 16u + 4u + 65u];
    devui_owner_verdict_t v;
    if (seq <= stored) {
        return DEVUI_OWNER_STALE; /* a replay of a change already taken, or an older one: before any P-256 */
    }
    if (n_keys == 0u || keys == NULL) {
        return DEVUI_OWNER_SIGNATURE;
    }
    memcpy(msg, context_key, sizeof context_key);
    memcpy(msg + sizeof context_key, device_id, 16);
    devui_put_u32(msg + sizeof context_key + 16u, seq);
    memcpy(msg + sizeof context_key + 20u, point, 65);
    v = verify(crypto, keys, n_keys, msg, sizeof msg, sig, signer);
    if (v == DEVUI_OWNER_OK && (point[0] != 0x04u || crypto->verify(crypto->ctx, point, NULL, NULL) != DEVUI_OK)) {
        return DEVUI_OWNER_POINT; /* uncompressed, on the curve: never a key no signature could verify with */
    }
    return v;
}

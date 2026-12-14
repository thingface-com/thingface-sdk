#ifndef DEVUI_NOISE_H
#define DEVUI_NOISE_H

/* The Noise Protocol Framework, revision 34, as the vault mode needs it (F3 T8.2, P79, spec §13i):
 * Noise_XXpsk3_25519_AESGCM_SHA256, the device being the responder (the initiator is the portal's frame). The symmetric
 * state (MixHash, MixKey, MixKeyAndHash, EncryptAndHash, DecryptAndHash, Split) with HMAC-SHA-256 and HKDF over the
 * crypto HAL's sha256, and the three messages of the responder with their payloads, so the public cacophony vector of
 * the same pattern runs on it too. The DH and the cipher are the HAL's x25519 and aead (devui_hal.h). Pure: no state of
 * its own, no allocation; a few hundred bytes of stack. */

#include "devui/devui_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DEVUI_NOISE_KEY 32u
#define DEVUI_NOISE_TAG 16u
#define DEVUI_NOISE_DH 32u
/* The longest data MixHash takes in one call (a payload's cipher, a prologue): the vault's are at most 145 B (the
 * attestation, 129 B, and its tag); the cacophony vector's, 48 B. Its buffer is on the stack (32 B more). */
#ifndef DEVUI_NOISE_MIX_MAX
#define DEVUI_NOISE_MIX_MAX 160u
#endif

typedef struct {
    uint8_t ck[32];
    uint8_t h[32];
    uint8_t k[32];
    uint64_t n;
    bool has_k;
} devui_noise_sym_t;

/* The responder's handshake state (~170 B): kept from the first message to the third only. */
typedef struct {
    devui_noise_sym_t sym;
    uint8_t e[32];  /* the responder's ephemeral private key */
    uint8_t re[32]; /* the initiator's ephemeral public key */
} devui_noise_resp_t;

/* HMAC-SHA-256 (RFC 2104) over the HAL's sha256: key of at most 64 B, data of at most 64 B. DEVUI_OK or DEVUI_ERR. */
int devui_noise_hmac(const devui_crypto_t *k, const uint8_t *key, size_t key_len, const uint8_t *data, size_t len,
                     uint8_t out[32]);
/* The Noise HKDF: two (out3 NULL) or three outputs of 32 B from the chaining key and ikm (at most 32 B). */
int devui_noise_hkdf(const devui_crypto_t *k, const uint8_t ck[32], const uint8_t *ikm, size_t ikm_len, uint8_t out1[32],
                     uint8_t out2[32], uint8_t *out3);

/* InitializeSymmetric with the protocol name and MixHash(prologue). */
int devui_noise_sym_init(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *prologue, size_t len);
int devui_noise_mix_hash(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *data, size_t len);
int devui_noise_mix_key(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *ikm, size_t len);
int devui_noise_mix_key_and_hash(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *ikm, size_t len);
/* EncryptAndHash: out gets len (no key yet) or len + 16 bytes; out may be in. */
int devui_noise_encrypt_and_hash(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *in, size_t len,
                                 uint8_t *out);
/* DecryptAndHash: out gets len (no key) or len - 16 bytes; DEVUI_ERR when the tag does not verify or len < 16. */
int devui_noise_decrypt_and_hash(devui_noise_sym_t *s, const devui_crypto_t *k, const uint8_t *in, size_t len,
                                 uint8_t *out);
/* Split: the initiator-to-responder key, then the responder-to-initiator one. */
int devui_noise_split(const devui_noise_sym_t *s, const devui_crypto_t *k, uint8_t k_i2r[32], uint8_t k_r2i[32]);

/* XXpsk3, the responder. Message 1 (-> e; with the PSK the e is also MixKey): msg of len >= 48; its payload (len - 48
 * bytes) into payload. DEVUI_ERR: short, or the tag (another prologue). */
int devui_noise_resp_read1(devui_noise_resp_t *hs, const devui_crypto_t *k, const uint8_t *prologue,
                           size_t prologue_len, const uint8_t *msg, size_t len, uint8_t *payload);
/* Message 2 (<- e, ee, s, es): e is the ephemeral private key (from the HAL's RNG, or a vector's), s and s_pub the
 * static pair; out gets 32 + 48 + plen + 16 bytes (*out_len). */
int devui_noise_resp_write2(devui_noise_resp_t *hs, const devui_crypto_t *k, const uint8_t e[32], const uint8_t s[32],
                            const uint8_t s_pub[32], const uint8_t *payload, size_t plen, uint8_t *out, size_t *out_len);
/* Message 3 (-> s, se, psk): msg of len >= 64; rs gets the initiator's static key, payload its payload (len - 64
 * bytes), and the two transport keys come from the Split. DEVUI_ERR: short, or a tag (the PSK, or the static key's). */
int devui_noise_resp_read3(devui_noise_resp_t *hs, const devui_crypto_t *k, const uint8_t psk[32], const uint8_t *msg,
                           size_t len, uint8_t rs[32], uint8_t *payload, uint8_t k_i2r[32], uint8_t k_r2i[32]);
/* The handshake hash after message 3 (the Noise GetHandshakeHash): hs->sym.h. */

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_NOISE_H */

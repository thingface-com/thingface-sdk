#ifndef DEVUI_OWNER_H
#define DEVUI_OWNER_H

/* The signed change of owner (F3 T4.6, spec §13c.7, P68; DP27 (1) of the F2).
 *
 * The cloud's owner key (an ECDSA P-256 key that only its api holds) signs each ownership generation:
 *     SHA-256("devui.1/owner\0" || device_id (16 B) || OWNER_GEN (u32 LE))
 * and the signature travels as OWNER_SIG (0x5F), 72 B: the key's fingerprint (the first 8 bytes of the SHA-256 of its
 * 65-byte point) || r || s, next to the OWNER_GEN of the HELLO_ACK and of OWNER_CHANGED. The firmware carries the public
 * keys (up to two: the current and the next one), next to its roots and order keys. With them, a generation that
 * differs from the stored one counts only when its signature verifies; without them (n_keys 0), as in the F2.
 *
 * The second phase (F3 T4.9 and T4.10, spec §13c.8, P72), with the same 72 B and the same keys:
 *   - the end of an ownership: UNOWN_SIG (0x66, 76 B: the OWNER_GEN that ends || fingerprint || r || s) in the
 *     HELLO_ACK with OWNED = 0, over SHA-256("devui.1/unown\0" || device_id (16 B) || that OWNER_GEN (u32 LE)); a
 *     device with owner keys and a generation kept leaves for the limbo only with one of that generation or a later
 *     one (answer 2 of 27/10: generations only rise) that verifies (devui_owner_unown_check);
 *   - the change of the owner key itself: the frame OWNER_KEY (0x65) with the new point, a sequence that only rises
 *     and the OWNER_SIG of a key the device has, over
 *         SHA-256("devui.1/owner-key\0" || device_id || seq (u32 LE) || point (65 B)) (devui_owner_key_check).
 *   The keys an OWNER_KEY brought (the new one and the one that signed it) take the place of the firmware's while their
 *   sequence is above 0, kept in the storage under DEVUI_STORE_OWNER_KEYS_KEY (devui_conn.h). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui/devui_hal.h"

#define DEVUI_OWNER_SIG_LEN 72u
#define DEVUI_OWNER_KEYS_MAX 2u

typedef enum {
    DEVUI_OWNER_SAME = 0,      /* the generation it has: nothing, not even the check */
    DEVUI_OWNER_EVENT = 1,     /* the event to the app, and the generation stored after it */
    DEVUI_OWNER_STORE = 2,     /* stored with no event: the first one, by the HELLO_ACK */
    DEVUI_OWNER_UNSIGNED = 3,  /* ignored and logged: no OWNER_SIG */
    DEVUI_OWNER_KEY = 4,       /* ignored and logged: the fingerprint is of no key of the firmware */
    DEVUI_OWNER_SIGNATURE = 5, /* ignored and logged: the signature does not verify (or no way to verify it) */
    DEVUI_OWNER_STALE = 6,     /* ignored and logged (P72): an OWNER_KEY whose sequence is not above the one kept, or
                                * an UNOWN_SIG of a generation below the one kept */
    DEVUI_OWNER_OK = 7,        /* UNOWN_SIG or OWNER_KEY: it verifies (P72) */
    DEVUI_OWNER_POINT = 8,     /* OWNER_KEY ignored and logged: well signed, but its point is not one of P-256 (P72) */
} devui_owner_verdict_t;

/* What the device does with a generation `gen` (never 0) it gets with an owner, by OWNER_CHANGED (frame true) or by the
 * HELLO_ACK, with `stored` the one it keeps (0: none) and `sig` the 72 bytes of OWNER_SIG (NULL: absent). keys: the
 * firmware's owner keys, uncompressed P-256 points (they may be in the flash: read with DEVUI_CONST_READ); n_keys 0:
 * no check, the F2's rule. crypto->sha256 and crypto->verify do the hashing and the P-256 (a high s too). */
devui_owner_verdict_t devui_owner_check(const devui_crypto_t *crypto, const uint8_t (*keys)[65], size_t n_keys,
                                        const uint8_t device_id[16], uint32_t stored, bool frame, uint32_t gen,
                                        const uint8_t *sig);

/* The end of the ownership by the HELLO_ACK with OWNED = 0, with `gen` the generation the device keeps and `sig` the
 * 76 bytes of UNOWN_SIG (NULL: absent), in the order of the spec (§13c.8, B): UNSIGNED; STALE when the generation in
 * it is below gen (no P-256 for an old one); KEY; SIGNATURE (over the generation in it); else DEVUI_OWNER_OK. With no
 * generation kept (gen 0: never a signed one, or in the limbo already) or n_keys 0, DEVUI_OWNER_OK with no check: no
 * signed ownership to protect. */
devui_owner_verdict_t devui_owner_unown_check(const devui_crypto_t *crypto, const uint8_t (*keys)[65], size_t n_keys,
                                              const uint8_t device_id[16], uint32_t gen, const uint8_t *sig);

/* The request to forget the stored network that comes with the end of the ownership (spec §13c.8, B2, P88): `sig` the
 * 76 bytes of UNOWN_WIFI (NULL: absent), read only on the HELLO_ACK that takes the device from its owner to the limbo.
 * DEVUI_OWNER_OK when the network goes: with no owner keys or no generation kept (gen 0), as it came (the trust of the
 * unlink itself); with them, the rules of UNOWN_SIG over the label "devui.1/unown-wifi" (STALE, KEY, SIGNATURE).
 * UNSIGNED when it is absent: the network stays. */
devui_owner_verdict_t devui_owner_unown_wifi_check(const devui_crypto_t *crypto, const uint8_t (*keys)[65],
                                                   size_t n_keys, const uint8_t device_id[16], uint32_t gen,
                                                   const uint8_t *sig);

/* An OWNER_KEY with the sequence seq and the new point (65 B), against the sequence the device keeps (stored, 0:
 * none), in the order of the spec (§13c.8, A1): STALE when seq is not above it (no P-256 for a replay); KEY, SIGNATURE;
 * POINT when the point is not an uncompressed point of P-256 (crypto->verify with no signature); else DEVUI_OWNER_OK
 * with *signer the index in keys of the key that signed it. n_keys 0 is SIGNATURE: with no owner key there is nothing
 * to change (the caller ignores the frame before). */
devui_owner_verdict_t devui_owner_key_check(const devui_crypto_t *crypto, const uint8_t (*keys)[65], size_t n_keys,
                                            const uint8_t device_id[16], uint32_t stored, uint32_t seq,
                                            const uint8_t point[65], const uint8_t *sig, size_t *signer);

/* "unsigned", "key", "signature", "stale" or "point" for the verdicts that ignore; "" for the others. */
const char *devui_owner_reason_name(devui_owner_verdict_t v);

#endif /* DEVUI_OWNER_H */

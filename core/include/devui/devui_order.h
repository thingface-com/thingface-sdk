#ifndef DEVUI_ORDER_H
#define DEVUI_ORDER_H

/* The trust order (spec §13b.6, P58; scope §10.5, D25): the binary canonical object "DVO" 1 and its check against the
 * device's state, in the ten steps of the spec, the first defect being the reason. Pure: it reads the object where it
 * lies (no copy, no allocation) and asks the crypto HAL for SHA-256 and the P-256 verification only. Applying an
 * accepted order, its waits and the A/B area are devui_trust.h's. */

#include "devui/devui_hal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DEVUI_ORDER_MAX 4093u          /* the object, at most (§13b.2: the TRUST_ORDER's 4,096 B less its TLV header) */
#define DEVUI_ORDER_MAX_ROOTS 4u       /* DEST_ROOTS: 0 to 4 certificates */
#define DEVUI_ORDER_HOST_MAX 253u      /* DEST_HOST */
#define DEVUI_ORDER_PROJECT_MAX 64u    /* SCOPE_PROJECT */
#define DEVUI_ORDER_MAX_VALIDITY_S (366u * 86400u)
#define DEVUI_ORDER_MAX_RETURN_MIN 10080u
#define DEVUI_ORDER_N_KEYS 3u          /* the order keys: 0 active, 1 backup, 2 continuity */

/* KIND (§13b.6) */
typedef enum {
    DEVUI_ORDER_MOVE = 1,   /* another endpoint, with its roots and, optional, new order keys: waits */
    DEVUI_ORDER_ROOTS = 2,  /* the roots after the order, on the same endpoint: removing only is at once */
    DEVUI_ORDER_KEYS = 3,   /* three new order keys: at once with the active and the backup, else waits */
    DEVUI_ORDER_CANCEL = 4, /* cancels the pending order, by the key that did not sign it: at once */
    DEVUI_ORDER_LIFE = 5    /* the active's sign of life: at once, and the 90 days of the continuity start over */
} devui_order_kind_t;

/* The reasons of a refusal, in the order the handler checks them (§13b.6); 0 is accepted. */
typedef enum {
    DEVUI_ORDER_OK = 0,
    DEVUI_ORDER_R_FORMAT,    /* the canonical form */
    DEVUI_ORDER_R_SIGNER,    /* who signs is not valid for the kind, or the continuity before its 90 days */
    DEVUI_ORDER_R_SCOPE,     /* this device_id not in the list, or another project_key, or none */
    DEVUI_ORDER_R_SEQ,       /* SEQ not above the one kept */
    DEVUI_ORDER_R_EXPIRED,   /* NOT_AFTER before the clock floor */
    DEVUI_ORDER_R_ORIGIN,    /* ORIGIN is not the state in use */
    DEVUI_ORDER_R_SIGNATURE, /* a signature does not verify with the key of its index */
    DEVUI_ORDER_R_PENDING,   /* an order waits, and this one is neither LIFE nor CANCEL */
    DEVUI_ORDER_R_CANCEL,    /* CANCEL with nothing pending, of another id, or by the key that signed the pending */
    DEVUI_ORDER_R_LAST_ROOT  /* MOVE or ROOTS with no root */
} devui_order_reason_t;

/* The reason's name, as the vectors write it ("format", "last-root", ...). */
const char *devui_order_reason_name(devui_order_reason_t r);

/* An object read in its form: pointers into it, valid while it is. */
typedef struct {
    size_t signed_len; /* "DVO" ‖ version ‖ body_len ‖ body: what the id hashes */
    uint32_t seq;
    uint8_t kind;
    uint64_t issued_at;
    uint64_t not_after;
    const uint8_t *devices; /* SCOPE_DEVICES: n_devices × 16 B, NULL with SCOPE_PROJECT */
    size_t n_devices;
    const uint8_t *project; /* SCOPE_PROJECT, NULL with SCOPE_DEVICES */
    size_t project_len;
    const uint8_t *origin; /* 32 B */
    const uint8_t *dest_host; /* MOVE; NULL otherwise */
    size_t dest_host_len;
    bool has_roots;              /* DEST_ROOTS present (MOVE, ROOTS) */
    uint8_t n_roots;             /* 0 to 4 */
    const uint8_t *root_der[DEVUI_ORDER_MAX_ROOTS];
    uint16_t root_len[DEVUI_ORDER_MAX_ROOTS];
    const uint8_t *dest_roots;   /* the whole value of DEST_ROOTS (u8 n ‖ n × (u16 LE ‖ DER)), as the A/B area keeps it */
    size_t dest_roots_len;
    uint16_t return_after_min;   /* 0 when absent */
    const uint8_t *new_keys;     /* 195 B, NULL when absent */
    const uint8_t *cancels;      /* 32 B, NULL when absent */
    uint8_t signers;             /* the mask of the signing keys' indexes (SIGNERS = the signatures') */
    uint8_t n_sigs;              /* 1 or 2 */
    uint8_t sig_key[2];
    const uint8_t *sig[2];       /* r ‖ s, 64 B each */
} devui_order_t;

/* The state the handler checks an order against (the directives of the vectors' role `order`). */
typedef struct {
    const uint8_t (*keys)[65];  /* the three order keys in use: the build's, or the ones an order brought */
    const uint8_t *device_id;   /* 16 B */
    const uint8_t *project;     /* the project_key kept; NULL: none */
    size_t project_len;
    const char *host;           /* the endpoint in use */
    const uint8_t (*roots)[32]; /* the SHA-256 of the DER of each root in use, distinct */
    size_t n_roots;
    uint32_t seq;      /* the highest SEQ accepted (the NVS) */
    uint64_t floor;    /* the clock floor, seconds since 1970 */
    bool continuity;   /* the 90 days without a LIFE passed */
    bool pending;      /* an order waits */
    uint8_t pending_id[32];
    uint8_t pending_signers; /* the mask of the keys that signed it */
} devui_order_state_t;

/* The outcome of a check: accepted (reason DEVUI_ORDER_OK) or the first defect. */
typedef struct {
    devui_order_reason_t reason;
    devui_order_t order; /* read in its form unless reason is FORMAT */
    uint8_t id[32];      /* SHA-256 of the signed part, from the step of the signatures on */
    bool now;            /* accepted: it holds at once (else it waits the 7 days) */
    uint8_t state[32];   /* accepted: the state hash the device will be in (the destination's, for MOVE and ROOTS) */
} devui_order_result_t;

/* The state hash (§13b.6): SHA-256("DVS" ‖ 1 ‖ u8 len ‖ host ‖ u8 n ‖ the roots' SHA-256 in increasing order); the
 * order of roots does not matter. DEVUI_OK or the HAL's error (also a host above 253 B or more than 4 roots). */
int devui_order_state_hash(const devui_crypto_t *crypto, const uint8_t *host, size_t host_len,
                           const uint8_t (*roots)[32], size_t n_roots, uint8_t out[32]);

/* Reads obj in its form (step 1). crypto->verify checks the points of NEW_KEYS (sig NULL). false: FORMAT. */
bool devui_order_parse(const devui_crypto_t *crypto, const uint8_t *obj, size_t len, devui_order_t *o);

/* The ten steps of §13b.6 against st. Cheap steps before the P-256 verification (DP27 (4)); nothing is changed.
 * Returns res->reason. A failing HAL (SHA-256) refuses at the step that needed it. */
devui_order_reason_t devui_order_check(const devui_crypto_t *crypto, const devui_order_state_t *st,
                                       const uint8_t *obj, size_t len, devui_order_result_t *res);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_ORDER_H */

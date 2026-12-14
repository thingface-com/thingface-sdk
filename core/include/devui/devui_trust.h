#ifndef DEVUI_TRUST_H
#define DEVUI_TRUST_H

/* What the device keeps of the trust orders (spec §13b.6, scope §10.5, F2 T10.3): the highest SEQ accepted, the order
 * that waits its 7 days, the 90 days of the continuity, the keys and the endpoint in use (the build's, or an A/B area
 * an order wrote) and the return rule, all through the storage HAL, counted in seconds of operation (the monotonic
 * clock while the SDK runs), never by the wall clock, which the device does not authenticate (§6.5).
 *
 * The life of an order:
 *  - checked (devui_order_check) against the state in use; accepted, its SEQ is kept at once, also one that waits;
 *  - at once: LIFE (the continuity's count starts over), CANCEL (the pending one goes), ROOTS that only removes (the
 *    area with the roots left becomes the one in use), KEYS by the active and the backup (the keys in use);
 *  - waiting (MOVE, ROOTS that adds or swaps, KEYS by one key): the destination is written to the area not in use and
 *    the new keys apart, and it waits DEVUI_TRUST_WAIT_S of operation, cancellable by the other key;
 *  - due: a KEYS takes effect; a MOVE or ROOTS is tried (the trial): the next connections go to the area, the first
 *    of them at once (the connection drops the one up and skips the backoff, devui_conn), and the destination's
 *    HELLO_ACK confirms it (the area becomes the one in use, with the MOVE's keys); without it within
 *    RETURN_AFTER_MIN minutes of operation trying, counted from when that first connection begins (a reboot before
 *    it, in the U[0, 2 s] it waits, starts the trial over from zero), the device returns to what it had, also at once
 *    (devui_conn), and the order is spent (its SEQ does not go back). While it is tried, it still counts as pending:
 *    only LIFE and CANCEL pass, and a CANCEL ends the trial (a decision of this front; the spec does not say).
 *
 * Everything here survives the factory reset (devui_reset_keeps_key): a reset must not undo the sequence (an old order
 * would apply again), nor move the device back to an endpoint an order left. */

#include "devui/devui_hal.h"
#include "devui/devui_order.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DEVUI_TRUST_WAIT_S (7u * 86400u)        /* destination, roots and keys wait 7 days of operation (§10.5) */
#define DEVUI_TRUST_CONTINUITY_S (90u * 86400u) /* the continuity key holds after 90 days without a LIFE */
#define DEVUI_TRUST_SAVE_EVERY_S 600u           /* the counters reach the storage at most this late (a reboot loses
                                                 * less: the waits only get longer) */
/* The keys of the storage HAL (all kept by the factory reset: devui_reset_keeps_key) */
#define DEVUI_STORE_TRUST_PREFIX "trust."
#define DEVUI_STORE_TRUST_KEY "trust.state"    /* the state below, fixed layout (DEVUI_TRUST_BLOB) */
#define DEVUI_STORE_TRUST_KEYS_KEY "trust.keys"   /* the 3 order keys an order brought, in two places (A/B): the */
#define DEVUI_STORE_TRUST_KEYS1_KEY "trust.keys1" /* state names the one in use, so new keys never hold before it */
#define DEVUI_STORE_TRUST_NKEYS_KEY "trust.nkeys" /* the 3 keys of the order that waits or is tried */
#define DEVUI_STORE_TRUST_META_A "trust.ma"       /* area A: u8 host len ‖ host ‖ u8 n ‖ n × SHA-256 of the roots */
#define DEVUI_STORE_TRUST_META_B "trust.mb"
#define DEVUI_STORE_TRUST_ROOTS_A "trust.ra"      /* area A: the order's DEST_ROOTS as it came (u8 n ‖ (u16 ‖ DER)) */
#define DEVUI_STORE_TRUST_ROOTS_B "trust.rb"
#define DEVUI_TRUST_BLOB 64u

/* The areas (A/B) */
#define DEVUI_TRUST_BUILD 0u /* the build's endpoint and roots */
#define DEVUI_TRUST_AREA_A 1u
#define DEVUI_TRUST_AREA_B 2u

/* What happened to an order, for the app (devui_trust_event_t.what) */
typedef enum {
    DEVUI_TRUST_EV_APPLIED = 1, /* accepted, and it holds at once (LIFE, CANCEL, ROOTS that removes, KEYS by two) */
    DEVUI_TRUST_EV_PENDING,     /* accepted, and it waits DEVUI_TRUST_WAIT_S (MOVE, ROOTS that adds, KEYS by one) */
    DEVUI_TRUST_EV_REFUSED,     /* refused: reason (devui_order_reason_t); nothing changed */
    DEVUI_TRUST_EV_DUE,         /* the wait ended: a KEYS holds now; a MOVE or ROOTS is tried */
    DEVUI_TRUST_EV_CONFIRMED,   /* the destination's HELLO_ACK: its area is the one in use */
    DEVUI_TRUST_EV_RETURNED     /* no HELLO_ACK of the destination in time: back to the one before; or an accepted
                                 * order whose area or keys did not reach the storage: spent, nothing changed */
} devui_trust_ev_kind_t;

typedef struct {
    devui_trust_ev_kind_t what;
    uint8_t kind;   /* the order's KIND (devui_order_kind_t); 0 when a refused one did not get through its form */
    uint8_t reason; /* REFUSED: devui_order_reason_t; else 0 */
    uint32_t seq;   /* the order's SEQ; 0 when it did not get through its form */
} devui_trust_event_t;

typedef struct {
    /* the build's trust: the three order keys (active, backup, continuity), its endpoint and the SHA-256 of the DER of
     * its roots */
    uint8_t build_keys[DEVUI_ORDER_N_KEYS][65];
    char build_host[DEVUI_ORDER_HOST_MAX + 1];
    uint8_t build_n;
    uint8_t build_roots[DEVUI_ORDER_MAX_ROOTS][32];
    /* the device (the scope) */
    uint8_t device_id[16];
    bool has_project;
    uint8_t project_len;
    uint8_t project[DEVUI_ORDER_PROJECT_MAX];
    /* the waits, in seconds of operation: DEVUI_TRUST_WAIT_S and DEVUI_TRUST_CONTINUITY_S, shorter only in a test */
    uint32_t wait_s;
    uint32_t continuity_s;
    /* kept (DEVUI_STORE_TRUST_KEY) */
    uint32_t seq;           /* the highest SEQ accepted: applied, pending, cancelled or spent */
    uint32_t life_s;        /* operation since the last LIFE (or since the handler first ran) */
    bool pending;           /* an order waits (or is tried: trial) */
    uint8_t pending_kind;
    uint8_t pending_id[32];
    uint8_t pending_signers;
    uint32_t pending_seq;
    uint32_t pending_s;     /* its wait so far */
    uint8_t pending_area;   /* MOVE, ROOTS: the area its destination is written in */
    bool pending_keys;      /* its keys are in DEVUI_STORE_TRUST_NKEYS_KEY (KEYS, or a MOVE with NEW_KEYS) */
    uint16_t return_after_min;
    bool trial;             /* the wait ended, and the area pending_area is being tried */
    bool trial_tried;       /* the first connection to it began (devui_trust_connecting; kept in the storage): trial_s
                             * counts only from then (the return is RETURN_AFTER_MIN minutes of trying), and a boot
                             * before it counts nothing */
    uint32_t trial_s;       /* operation trying it; each boot in a trial adds the minute its saves may lose */
    uint8_t active;         /* the area in use: DEVUI_TRUST_BUILD, _AREA_A or _AREA_B */
    bool keys_replaced;     /* the keys in use are an order's: DEVUI_STORE_TRUST_KEYS_KEY's, or _KEYS1_KEY's */
    uint8_t keys_slot;      /* which of the two (0, 1) */
    /* in use (from the area and the keys above) */
    uint8_t keys[DEVUI_ORDER_N_KEYS][65];
    char host[DEVUI_ORDER_HOST_MAX + 1];
    uint8_t n_roots;
    uint8_t roots[DEVUI_ORDER_MAX_ROOTS][32];
    char trial_host[DEVUI_ORDER_HOST_MAX + 1]; /* the area tried */
    uint8_t conn_area;      /* the area the current connection went to (devui_trust_connecting) */
    /* the count of operation */
    uint64_t last_ms;
    bool clock_started;
    uint32_t unsaved_s;
    bool dirty;
} devui_trust_t;

/* Sets t up for the build's trust and loads what the storage keeps. keys: the build's three order keys (all zero: no
 * key, and no order verifies); host: the build's endpoint; roots: the SHA-256 of the DER of its roots (1 to 4);
 * project NULL: none. An area or keys the storage lost (a blob missing or unreadable) fall back to the build's, logged.
 * DEVUI_OK, or DEVUI_ERR for a host or roots out of their bounds. */
int devui_trust_init(devui_trust_t *t, const devui_hal_t *hal, const uint8_t keys[DEVUI_ORDER_N_KEYS][65],
                     const char *host, const uint8_t (*roots)[32], size_t n_roots, const uint8_t device_id[16],
                     const char *project);

/* The state an order is checked against now. */
void devui_trust_view(const devui_trust_t *t, uint64_t floor, devui_order_state_t *st);

/* An order that came (the cloud's TRUST_ORDER, or a local path): checked, and, accepted, kept and applied as above.
 * ev (may be NULL) tells what happened. Returns the reason (DEVUI_ORDER_OK when accepted). What an accepted order
 * brings (an area, keys) goes to the storage before the state names it: when it does not get there, the order is
 * spent (its SEQ kept, nothing else changes, DEVUI_TRUST_EV_RETURNED), so the state never points at what an earlier
 * order left in the storage. A state that does not reach the storage is written again at the next tick. */
devui_order_reason_t devui_trust_order(devui_trust_t *t, const devui_hal_t *hal, const uint8_t *obj, size_t len,
                                       uint64_t floor, devui_trust_event_t *ev);

/* The count of operation (call it at each tick of the SDK, with the HAL's monotonic ms): the waits advance, a due
 * order takes effect or starts its trial, a trial past its RETURN_AFTER_MIN returns. true and ev set when something
 * happened. */
bool devui_trust_tick(devui_trust_t *t, const devui_hal_t *hal, uint64_t now_ms, devui_trust_event_t *ev);

/* The endpoint of the next connection, called when it begins: the area tried, else the one in use, else the build's.
 * Notes the area for devui_trust_hello_ack; the first call in a trial starts its count (trial_tried, written to the
 * storage at once). */
const char *devui_trust_connecting(devui_trust_t *t, const devui_hal_t *hal);
/* The area the current connection went to (DEVUI_TRUST_BUILD or an area): the port takes its roots from
 * DEVUI_STORE_TRUST_ROOTS_A/_B for an area. */
uint8_t devui_trust_conn_area(const devui_trust_t *t);
/* A HELLO_ACK: when the connection went to the area tried, it is confirmed (true, ev set). */
bool devui_trust_hello_ack(devui_trust_t *t, const devui_hal_t *hal, devui_trust_event_t *ev);

/* Writes the state now (the counters too). DEVUI_OK or the storage's error. */
int devui_trust_save(devui_trust_t *t, const devui_hal_t *hal);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_TRUST_H */

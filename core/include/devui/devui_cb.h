/* The app's callbacks, each one a pair (function, context) that the app swaps from any task while the SDK's task calls
 * it (the race found by F1 T3.1: the pair was two plain stores and two plain loads, so the SDK's task could call the
 * new function with the old context, or with NULL). Here:
 *   - the pair is written and read under the lock of devui_sync_t: a callback always gets the context put with it;
 *   - the call itself runs with the lock released (a callback may put another, or call the SDK);
 *   - devui_cb_put returns only once no call of an earlier pair is running in another thread, and no call of it
 *     starts afterwards: then the earlier context can be freed. Called from inside a callback (of any slot of the
 *     group), it does not wait: it would wait for itself, or for a thread that waits for it; only the calls that
 *     start after it see the new pair. Since it waits, the thread that puts must hold nothing the callback may wait
 *     for (a mutex the callback takes): each would wait for the other for ever;
 *   - a callback returns: a longjmp out of it would leave its call on the list, on a stack that is gone.
 * One group per SDK (its lock and its calls in progress); one slot per callback. Zeroed, a slot holds no callback.
 * A group whose devui_sync_t is all NULL has no threads: the pair is a plain store and load, and nothing waits. One
 * with some of the four set and some NULL is refused (devui_sync_valid): devui_cb_put stores nothing and returns
 * false, devui_cb_begin calls nothing; never a lock by halves. */
#ifndef DEVUI_CB_H
#define DEVUI_CB_H

#include <stdbool.h>
#include <stdint.h>

#include "devui/devui_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Any callback, stored as this type and cast back to its own before the call (C99 6.3.2.3: a round trip between
 * function pointer types keeps the pointer). */
typedef void (*devui_cb_fn_t)(void);

typedef struct {
    devui_cb_fn_t fn; /* NULL: none */
    void *ctx;
    uint32_t gen; /* one more at each devui_cb_put; a call records the one it started with */
} devui_cb_slot_t;

/* A call in progress: the caller's own, on its stack, from devui_cb_begin to devui_cb_end. */
typedef struct devui_cb_call {
    struct devui_cb_call *next;
    const devui_cb_slot_t *slot;
    uint32_t gen;
    void *who; /* devui_sync_t.self of the calling thread */
} devui_cb_call_t;

typedef struct {
    devui_sync_t sync;      /* every function set, or all NULL for a port of one thread (devui_sync_valid) */
    devui_cb_call_t *calls; /* the calls in progress, of every slot of the group; under the lock */
} devui_cb_group_t;

/* The four functions of devui_sync_t all set (a port with threads) or all NULL (a port of one thread only): a port
 * checks its own with it before the first put; any mix is a mistake (devui_hal.h). */
bool devui_sync_valid(const devui_sync_t *s);
/* Puts the pair (fn NULL removes the callback) and waits, pausing with the lock released, until no call of an
 * earlier pair of this slot runs in another thread; from inside a callback of the group, returns at once. false,
 * with nothing stored, when the group's devui_sync_t is not valid (devui_sync_valid). */
bool devui_cb_put(devui_cb_group_t *g, devui_cb_slot_t *slot, devui_cb_fn_t fn, void *ctx);
/* Takes the slot's pair as one: false when there is no callback (or the group's devui_sync_t is not valid); true,
 * and then the caller calls *fn with *ctx, with no lock held, and calls devui_cb_end with the same call right
 * after. */
bool devui_cb_begin(devui_cb_group_t *g, devui_cb_slot_t *slot, devui_cb_call_t *call, devui_cb_fn_t *fn,
                    void **ctx);
void devui_cb_end(devui_cb_group_t *g, devui_cb_call_t *call);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_CB_H */

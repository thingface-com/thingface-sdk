#include "devui/devui_cb.h"

#include <stddef.h>

/* gen a started before gen b (serial arithmetic: a wrap of the counter changes nothing) */
static bool older(uint32_t a, uint32_t b)
{
    return (uint32_t)(a - b) > 0x7FFFFFFFu;
}

/* How many of the four functions of devui_sync_t are set: 4, the port has threads; 0, a port of one thread only, with
 * nothing to lock and nobody to wait for (no call can run in another thread), so the pair is a plain store and a
 * plain load; any other count is a mistake of the port, refused (never a lock by halves). */
static int sync_set(const devui_sync_t *s)
{
    return (s->lock != NULL) + (s->unlock != NULL) + (s->self != NULL) + (s->pause != NULL);
}

bool devui_sync_valid(const devui_sync_t *s)
{
    int n = sync_set(s);
    return n == 0 || n == 4;
}

/* Under the lock. */
static bool inside_a_call(const devui_cb_group_t *g, const void *me)
{
    const devui_cb_call_t *c;
    for (c = g->calls; c != NULL; c = c->next) {
        if (c->who == me) {
            return true;
        }
    }
    return false;
}

/* Under the lock: a call of a pair put before gen still runs (the caller is in none, so it is another thread's). */
static bool earlier_running(const devui_cb_group_t *g, const devui_cb_slot_t *slot, uint32_t gen)
{
    const devui_cb_call_t *c;
    for (c = g->calls; c != NULL; c = c->next) {
        if (c->slot == slot && older(c->gen, gen)) {
            return true;
        }
    }
    return false;
}

bool devui_cb_put(devui_cb_group_t *g, devui_cb_slot_t *slot, devui_cb_fn_t fn, void *ctx)
{
    void *me;
    uint32_t gen;
    bool inside, busy;
    int n = sync_set(&g->sync);
    if (n == 0) {
        slot->fn = fn;
        slot->ctx = ctx;
        slot->gen++;
        return true;
    }
    if (n != 4) { /* a devui_sync_t half set: refused, nothing stored */
        return false;
    }
    me = g->sync.self(g->sync.ctx);
    g->sync.lock(g->sync.ctx);
    slot->fn = fn;
    slot->ctx = ctx;
    gen = ++slot->gen;
    inside = inside_a_call(g, me);
    busy = !inside && earlier_running(g, slot, gen);
    g->sync.unlock(g->sync.ctx);
    while (busy) {
        g->sync.pause(g->sync.ctx);
        g->sync.lock(g->sync.ctx);
        busy = earlier_running(g, slot, gen);
        g->sync.unlock(g->sync.ctx);
    }
    return true;
}

bool devui_cb_begin(devui_cb_group_t *g, devui_cb_slot_t *slot, devui_cb_call_t *call, devui_cb_fn_t *fn,
                    void **ctx)
{
    void *me;
    int n = sync_set(&g->sync);
    if (n == 0) {
        *ctx = slot->ctx;
        return (*fn = slot->fn) != NULL; /* no call list: nobody waits for a call */
    }
    if (n != 4) { /* a devui_sync_t half set: no callback is ever called through it */
        *fn = NULL;
        *ctx = NULL;
        return false;
    }
    me = g->sync.self(g->sync.ctx);
    g->sync.lock(g->sync.ctx);
    *fn = slot->fn;
    *ctx = slot->ctx;
    if (*fn != NULL) {
        call->slot = slot;
        call->gen = slot->gen;
        call->who = me;
        call->next = g->calls;
        g->calls = call;
    }
    g->sync.unlock(g->sync.ctx);
    return *fn != NULL;
}

void devui_cb_end(devui_cb_group_t *g, devui_cb_call_t *call)
{
    devui_cb_call_t **p;
    if (sync_set(&g->sync) != 4) {
        return; /* no call list (devui_cb_begin returned false for a devui_sync_t half set) */
    }
    g->sync.lock(g->sync.ctx);
    for (p = &g->calls; *p != NULL; p = &(*p)->next) {
        if (*p == call) {
            *p = call->next;
            break;
        }
    }
    g->sync.unlock(g->sync.ctx);
}

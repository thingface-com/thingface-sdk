#include "devui/devui_trust.h"

#include "devui/devui_proto.h"

#include <string.h>

#define BLOB_VERSION 1u
#define FL_PENDING 0x01u
#define FL_TRIAL 0x02u
#define FL_KEYS_REPLACED 0x04u
#define FL_PENDING_KEYS 0x08u
#define FL_KEYS_SLOT1 0x10u
#define FL_TRIAL_TRIED 0x20u /* the first connection to the area tried began (devui_trust_connecting) */
#define TRIAL_SAVE_EVERY_S 60u /* a trial's count reaches the storage sooner: a device that reboots trying still returns */
#define META_MAX (1u + DEVUI_ORDER_HOST_MAX + 1u + 32u * DEVUI_ORDER_MAX_ROOTS)

static uint32_t add_sat(uint32_t a, uint32_t b)
{
    return a > UINT32_MAX - b ? UINT32_MAX : a + b;
}

static void log_msg(const devui_hal_t *hal, devui_log_level_t level, const char *msg)
{
    if (hal->log.write != NULL) {
        hal->log.write(hal->log.ctx, level, msg);
    }
}

static int store(const devui_hal_t *hal, const char *key, const void *buf, size_t len)
{
    if (hal->storage.store == NULL) {
        return DEVUI_ERR;
    }
    return hal->storage.store(hal->storage.ctx, key, buf, len);
}

/* true with exactly want bytes (want 0: any size up to cap, in *got) */
static bool load(const devui_hal_t *hal, const char *key, void *buf, size_t cap, size_t want, size_t *got)
{
    size_t n = cap;
    if (hal->storage.load == NULL || hal->storage.load(hal->storage.ctx, key, buf, &n) != DEVUI_OK || n > cap ||
        (want != 0 && n != want)) {
        return false;
    }
    if (got != NULL) {
        *got = n;
    }
    return true;
}

static const char *meta_key(uint8_t area)
{
    return area == DEVUI_TRUST_AREA_A ? DEVUI_STORE_TRUST_META_A : DEVUI_STORE_TRUST_META_B;
}

static const char *keys_key(uint8_t slot)
{
    return slot == 0 ? DEVUI_STORE_TRUST_KEYS_KEY : DEVUI_STORE_TRUST_KEYS1_KEY;
}

/* New order keys go to the place not in use, and hold (in memory) at once; the storage names them only at the state's
 * commit (devui_trust_save), so a power cut before it leaves the keys in use, never the new ones without their SEQ. */
static bool keys_install(devui_trust_t *t, const devui_hal_t *hal, const uint8_t *keys)
{
    uint8_t slot = t->keys_replaced ? (uint8_t)(t->keys_slot ^ 1u) : 0u;
    if (store(hal, keys_key(slot), keys, 65u * DEVUI_ORDER_N_KEYS) != DEVUI_OK) {
        return false;
    }
    t->keys_replaced = true;
    t->keys_slot = slot;
    return true;
}

static const char *roots_key(uint8_t area)
{
    return area == DEVUI_TRUST_AREA_A ? DEVUI_STORE_TRUST_ROOTS_A : DEVUI_STORE_TRUST_ROOTS_B;
}

/* An area: its endpoint and the SHA-256 of its roots (the meta), and the roots themselves as the order brought them,
 * for the port's TLS. The roots first: the meta names an area that is whole. */
static int area_write(const devui_hal_t *hal, uint8_t area, const uint8_t *host, size_t host_len,
                      const uint8_t (*roots)[32], uint8_t n, const uint8_t *ders, size_t ders_len)
{
    uint8_t m[META_MAX];
    size_t used = 0;
    m[used++] = (uint8_t)host_len;
    memcpy(m + used, host, host_len);
    used += host_len;
    m[used++] = n;
    memcpy(m + used, roots, 32u * n);
    used += 32u * n;
    if (store(hal, roots_key(area), ders, ders_len) != DEVUI_OK) {
        return DEVUI_ERR;
    }
    return store(hal, meta_key(area), m, used);
}

static bool area_read(const devui_hal_t *hal, uint8_t area, char host[DEVUI_ORDER_HOST_MAX + 1], uint8_t *n,
                      uint8_t roots[DEVUI_ORDER_MAX_ROOTS][32])
{
    uint8_t m[META_MAX];
    size_t got, hl;
    if (!load(hal, meta_key(area), m, sizeof m, 0, &got) || got < 2) {
        return false;
    }
    hl = m[0];
    if (hl < 1 || hl > DEVUI_ORDER_HOST_MAX || got < 2 + hl || m[1 + hl] < 1 || m[1 + hl] > DEVUI_ORDER_MAX_ROOTS ||
        got != 2 + hl + 32u * m[1 + hl]) {
        return false;
    }
    memcpy(host, m + 1, hl);
    host[hl] = '\0';
    *n = m[1 + hl];
    memcpy(roots, m + 2 + hl, 32u * *n);
    return true;
}

/* The keys and the endpoint in use, from what is kept; what the storage lost falls back to the build's. */
static void refresh(devui_trust_t *t, const devui_hal_t *hal)
{
    memcpy(t->keys, t->build_keys, sizeof t->keys);
    if (t->keys_replaced &&
        !load(hal, keys_key(t->keys_slot), t->keys, sizeof t->keys, sizeof t->keys, NULL)) {
        memcpy(t->keys, t->build_keys, sizeof t->keys);
        log_msg(hal, DEVUI_LOG_ERROR, "trust: the order keys an order brought are not in the storage: the build's");
    }
    memcpy(t->host, t->build_host, sizeof t->host);
    t->n_roots = t->build_n;
    memcpy(t->roots, t->build_roots, sizeof t->roots);
    if (t->active != DEVUI_TRUST_BUILD && !area_read(hal, t->active, t->host, &t->n_roots, t->roots)) {
        memcpy(t->host, t->build_host, sizeof t->host);
        t->n_roots = t->build_n;
        memcpy(t->roots, t->build_roots, sizeof t->roots);
        t->active = DEVUI_TRUST_BUILD;
        log_msg(hal, DEVUI_LOG_ERROR, "trust: the area in use is not in the storage: the build's endpoint");
    }
}

static void end_pending(devui_trust_t *t)
{
    t->pending = false;
    t->trial = false;
    t->trial_tried = false;
    t->pending_kind = 0;
    t->pending_s = 0;
    t->trial_s = 0;
    t->pending_keys = false;
    t->return_after_min = 0;
    t->trial_host[0] = '\0';
}

int devui_trust_save(devui_trust_t *t, const devui_hal_t *hal)
{
    uint8_t b[DEVUI_TRUST_BLOB];
    int rc;
    memset(b, 0, sizeof b);
    b[0] = BLOB_VERSION;
    b[1] = (uint8_t)((t->pending ? FL_PENDING : 0u) | (t->trial ? FL_TRIAL : 0u) |
                     (t->keys_replaced ? FL_KEYS_REPLACED : 0u) | (t->pending_keys ? FL_PENDING_KEYS : 0u) |
                     (t->keys_slot != 0 ? FL_KEYS_SLOT1 : 0u) | (t->trial_tried ? FL_TRIAL_TRIED : 0u));
    b[2] = t->active;
    b[3] = t->pending_kind;
    devui_put_u32(b + 4, t->seq);
    devui_put_u32(b + 8, t->life_s);
    devui_put_u32(b + 12, t->pending_s);
    devui_put_u32(b + 16, t->trial_s);
    devui_put_u16(b + 20, t->return_after_min);
    b[22] = t->pending_signers;
    b[23] = t->pending_area;
    devui_put_u32(b + 24, t->pending_seq);
    memcpy(b + 28, t->pending_id, 32);
    rc = store(hal, DEVUI_STORE_TRUST_KEY, b, sizeof b);
    if (rc == DEVUI_OK) {
        t->unsaved_s = 0;
        t->dirty = false;
    } else {
        t->dirty = true;
        log_msg(hal, DEVUI_LOG_ERROR, "trust: the state did not reach the storage (tried again at the next tick)");
    }
    return rc;
}

int devui_trust_init(devui_trust_t *t, const devui_hal_t *hal, const uint8_t keys[DEVUI_ORDER_N_KEYS][65],
                     const char *host, const uint8_t (*roots)[32], size_t n_roots, const uint8_t device_id[16],
                     const char *project)
{
    uint8_t b[DEVUI_TRUST_BLOB];
    size_t hl = host != NULL ? strlen(host) : 0, pl = project != NULL ? strlen(project) : 0;

    memset(t, 0, sizeof *t);
    if (hl < 1 || hl > DEVUI_ORDER_HOST_MAX || n_roots < 1 || n_roots > DEVUI_ORDER_MAX_ROOTS ||
        pl > DEVUI_ORDER_PROJECT_MAX) {
        return DEVUI_ERR;
    }
    memcpy(t->build_keys, keys, sizeof t->build_keys);
    memcpy(t->build_host, host, hl + 1);
    t->build_n = (uint8_t)n_roots;
    memcpy(t->build_roots, roots, 32u * n_roots);
    memcpy(t->device_id, device_id, 16);
    t->has_project = pl > 0; /* the HELLO leaves out an empty project_key: none */
    t->project_len = (uint8_t)pl;
    memcpy(t->project, project != NULL ? project : "", pl);
    t->wait_s = DEVUI_TRUST_WAIT_S;
    t->continuity_s = DEVUI_TRUST_CONTINUITY_S;
    if (load(hal, DEVUI_STORE_TRUST_KEY, b, sizeof b, sizeof b, NULL) && b[0] == BLOB_VERSION) {
        t->pending = (b[1] & FL_PENDING) != 0;
        t->trial = t->pending && (b[1] & FL_TRIAL) != 0;
        t->keys_replaced = (b[1] & FL_KEYS_REPLACED) != 0;
        t->keys_slot = (b[1] & FL_KEYS_SLOT1) != 0 ? 1u : 0u;
        t->pending_keys = t->pending && (b[1] & FL_PENDING_KEYS) != 0;
        t->active = b[2] <= DEVUI_TRUST_AREA_B ? b[2] : DEVUI_TRUST_BUILD;
        t->pending_kind = b[3];
        t->seq = devui_get_u32(b + 4);
        t->life_s = devui_get_u32(b + 8);
        t->pending_s = devui_get_u32(b + 12);
        t->trial_s = devui_get_u32(b + 16);
        t->return_after_min = devui_get_u16(b + 20);
        t->pending_signers = b[22];
        t->pending_area = b[23];
        t->pending_seq = devui_get_u32(b + 24);
        memcpy(t->pending_id, b + 28, 32);
        /* a count already started is a trial tried too: a blob of a firmware before FL_TRIAL_TRIED (d59fb2f) */
        t->trial_tried = t->trial && ((b[1] & FL_TRIAL_TRIED) != 0 || t->trial_s > 0);
    }
    refresh(t, hal);
    if (t->trial) {
        uint8_t n, r[DEVUI_ORDER_MAX_ROOTS][32];
        if (!area_read(hal, t->pending_area, t->trial_host, &n, r)) {
            end_pending(t); /* the area tried is gone: back to the one in use, the order spent */
            log_msg(hal, DEVUI_LOG_ERROR, "trust: the area being tried is not in the storage: the order is spent");
        } else if (t->trial_tried) {
            /* a boot in a trial tried counts as the most the count may have lost (it reaches the storage every minute):
             * a device that reboots sooner than that, over and over (one the destination makes fall, say), still
             * returns. Never for the 7 days, which only get longer with a reboot. A boot before the first connection to
             * the destination began (in the U[0, 2 s] the wait's end draws, devui_conn) counts nothing: the trial starts
             * over from zero (decision 12 of 24/10, T10.5). */
            t->trial_s = add_sat(t->trial_s, TRIAL_SAVE_EVERY_S);
        }
        (void)devui_trust_save(t, hal);
    }
    return DEVUI_OK;
}

void devui_trust_view(const devui_trust_t *t, uint64_t floor, devui_order_state_t *st)
{
    memset(st, 0, sizeof *st);
    st->keys = (const uint8_t(*)[65])t->keys;
    st->device_id = t->device_id;
    st->project = t->has_project ? t->project : NULL;
    st->project_len = t->project_len;
    st->host = t->host;
    st->roots = (const uint8_t(*)[32])t->roots;
    st->n_roots = t->n_roots;
    st->seq = t->seq;
    st->floor = floor;
    st->continuity = t->life_s >= t->continuity_s;
    st->pending = t->pending;
    memcpy(st->pending_id, t->pending_id, 32);
    st->pending_signers = t->pending_signers;
}

static void set_ev(devui_trust_event_t *ev, devui_trust_ev_kind_t what, uint8_t kind, uint8_t reason, uint32_t seq)
{
    if (ev != NULL) {
        ev->what = what;
        ev->kind = kind;
        ev->reason = reason;
        ev->seq = seq;
    }
}

/* The area a new destination goes to: never the one in use. */
static uint8_t other_area(const devui_trust_t *t)
{
    return t->active == DEVUI_TRUST_AREA_A ? DEVUI_TRUST_AREA_B : DEVUI_TRUST_AREA_A;
}

devui_order_reason_t devui_trust_order(devui_trust_t *t, const devui_hal_t *hal, const uint8_t *obj, size_t len,
                                       uint64_t floor, devui_trust_event_t *ev)
{
    devui_order_state_t st;
    devui_order_result_t res;
    const devui_order_t *o = &res.order;
    uint8_t h[DEVUI_ORDER_MAX_ROOTS][32];
    size_t i;
    bool ok = true;

    devui_trust_view(t, floor, &st);
    if (devui_order_check(&hal->crypto, &st, obj, len, &res) != DEVUI_ORDER_OK) {
        bool formed = res.reason != DEVUI_ORDER_R_FORMAT;
        set_ev(ev, DEVUI_TRUST_EV_REFUSED, formed ? o->kind : 0u, (uint8_t)res.reason, formed ? o->seq : 0u);
        return res.reason;
    }
    for (i = 0; i < o->n_roots; i++) {
        ok = ok && hal->crypto.sha256(hal->crypto.ctx, o->root_der[i], o->root_len[i], h[i]) == DEVUI_OK;
    }
    t->seq = o->seq; /* kept with the state below: the same order again falls at the step of the sequence */
    /* What the order brings goes to the storage first (the blobs), and the state names it only when it got there: an
     * area or keys that did not reach the storage would leave there what an earlier order wrote (the destination and
     * the keys of a MOVE that was cancelled), and the state must never point at that. Such an order is spent: its SEQ
     * is kept, nothing else changes (DEVUI_TRUST_EV_RETURNED). */
    switch (o->kind) {
    case DEVUI_ORDER_LIFE:
        t->life_s = 0;
        break;
    case DEVUI_ORDER_CANCEL:
        end_pending(t); /* a trial too: the next connection goes to the area in use */
        break;
    case DEVUI_ORDER_KEYS:
        ok = res.now ? keys_install(t, hal, o->new_keys)
                     : store(hal, DEVUI_STORE_TRUST_NKEYS_KEY, o->new_keys, 65u * DEVUI_ORDER_N_KEYS) == DEVUI_OK;
        t->pending_keys = ok && !res.now;
        break;
    default: { /* MOVE, ROOTS */
        uint8_t area = other_area(t);
        const uint8_t *host = o->kind == DEVUI_ORDER_MOVE ? o->dest_host : (const uint8_t *)t->host;
        size_t hl = o->kind == DEVUI_ORDER_MOVE ? o->dest_host_len : strlen(t->host);
        ok = ok && area_write(hal, area, host, hl, (const uint8_t(*)[32])h, o->n_roots, o->dest_roots,
                              o->dest_roots_len) == DEVUI_OK;
        if (ok && !res.now && o->new_keys != NULL) {
            ok = store(hal, DEVUI_STORE_TRUST_NKEYS_KEY, o->new_keys, 65u * DEVUI_ORDER_N_KEYS) == DEVUI_OK;
        }
        if (ok && res.now) {
            t->active = area; /* removing roots: the area with the ones left is the one in use */
        } else if (ok) {
            t->pending_area = area;
            t->return_after_min = o->return_after_min;
            t->pending_keys = o->new_keys != NULL;
        }
        break;
    }
    }
    if (ok && !res.now) {
        t->pending = true;
        t->trial = false;
        t->trial_tried = false;
        t->pending_kind = o->kind;
        memcpy(t->pending_id, res.id, 32);
        t->pending_signers = o->signers;
        t->pending_seq = o->seq;
        t->pending_s = 0;
        t->trial_s = 0;
    }
    if (!ok) {
        log_msg(hal, DEVUI_LOG_ERROR, "trust: an accepted order did not reach the storage: spent, nothing changed");
    }
    refresh(t, hal);
    (void)devui_trust_save(t, hal); /* the commit: the blobs above first */
    set_ev(ev, !ok ? DEVUI_TRUST_EV_RETURNED : res.now ? DEVUI_TRUST_EV_APPLIED : DEVUI_TRUST_EV_PENDING, o->kind, 0,
           o->seq);
    return DEVUI_ORDER_OK;
}

bool devui_trust_tick(devui_trust_t *t, const devui_hal_t *hal, uint64_t now_ms, devui_trust_event_t *ev)
{
    uint32_t secs;
    if (!t->clock_started || now_ms < t->last_ms) {
        t->clock_started = true;
        t->last_ms = now_ms;
        return false;
    }
    if (now_ms - t->last_ms < 1000u) {
        return false;
    }
    secs = now_ms - t->last_ms >= (uint64_t)UINT32_MAX * 1000u ? UINT32_MAX : (uint32_t)((now_ms - t->last_ms) / 1000u);
    t->last_ms += (uint64_t)secs * 1000u;
    t->life_s = add_sat(t->life_s, secs);
    t->unsaved_s = add_sat(t->unsaved_s, secs);
    if (t->trial) {
        if (t->trial_tried) { /* the minutes of trying start with the first connection to the destination */
            t->trial_s = add_sat(t->trial_s, secs);
        }
        if (t->trial_s >= 60u * (uint32_t)t->return_after_min) {
            /* no HELLO_ACK of the destination in time: back to the one in use, the order spent */
            uint8_t kind = t->pending_kind;
            uint32_t seq = t->pending_seq;
            end_pending(t);
            (void)devui_trust_save(t, hal);
            log_msg(hal, DEVUI_LOG_WARN, "trust: the destination did not answer in time: back to the endpoint in use");
            set_ev(ev, DEVUI_TRUST_EV_RETURNED, kind, 0, seq);
            return true;
        }
    } else if (t->pending) {
        t->pending_s = add_sat(t->pending_s, secs);
        if (t->pending_s >= t->wait_s) {
            uint8_t kind = t->pending_kind;
            uint32_t seq = t->pending_seq;
            if (kind == DEVUI_ORDER_KEYS) {
                uint8_t k[DEVUI_ORDER_N_KEYS][65];
                if (!load(hal, DEVUI_STORE_TRUST_NKEYS_KEY, k, sizeof k, sizeof k, NULL) ||
                    !keys_install(t, hal, &k[0][0])) {
                    log_msg(hal, DEVUI_LOG_ERROR, "trust: the new order keys are not in the storage: the order is spent");
                }
                end_pending(t);
                refresh(t, hal);
            } else {
                uint8_t n, r[DEVUI_ORDER_MAX_ROOTS][32];
                if (area_read(hal, t->pending_area, t->trial_host, &n, r)) {
                    t->trial = true; /* the next connections go to the destination */
                    t->trial_tried = false;
                    t->trial_s = 0;
                } else {
                    end_pending(t);
                    log_msg(hal, DEVUI_LOG_ERROR, "trust: the destination is not in the storage: the order is spent");
                }
            }
            (void)devui_trust_save(t, hal);
            set_ev(ev, DEVUI_TRUST_EV_DUE, kind, 0, seq);
            return true;
        }
    }
    if (t->dirty || t->unsaved_s >= (t->trial ? TRIAL_SAVE_EVERY_S : DEVUI_TRUST_SAVE_EVERY_S)) {
        (void)devui_trust_save(t, hal);
    }
    return false;
}

const char *devui_trust_connecting(devui_trust_t *t, const devui_hal_t *hal)
{
    if (t->trial) {
        t->conn_area = t->pending_area;
        if (!t->trial_tried) {
            /* the connection to the destination begins now: the trial counts from here, and a reboot from now on goes
             * on with the count (devui_trust_init), so the mark reaches the storage at once */
            t->trial_tried = true;
            (void)devui_trust_save(t, hal);
        }
        return t->trial_host;
    }
    t->conn_area = t->active;
    return t->host;
}

uint8_t devui_trust_conn_area(const devui_trust_t *t)
{
    return t->conn_area;
}

bool devui_trust_hello_ack(devui_trust_t *t, const devui_hal_t *hal, devui_trust_event_t *ev)
{
    uint8_t kind;
    uint32_t seq;
    if (!t->trial || t->conn_area != t->pending_area) {
        return false;
    }
    kind = t->pending_kind;
    seq = t->pending_seq;
    if (t->pending_keys) {
        uint8_t k[DEVUI_ORDER_N_KEYS][65];
        /* the MOVE's keys come with its endpoint (the self-host, F4), in the same commit */
        if (!load(hal, DEVUI_STORE_TRUST_NKEYS_KEY, k, sizeof k, sizeof k, NULL) || !keys_install(t, hal, &k[0][0])) {
            log_msg(hal, DEVUI_LOG_ERROR, "trust: the MOVE's order keys are not in the storage: the keys stay");
        }
    }
    t->active = t->pending_area;
    end_pending(t);
    refresh(t, hal);
    (void)devui_trust_save(t, hal);
    set_ev(ev, DEVUI_TRUST_EV_CONFIRMED, kind, 0, seq);
    return true;
}

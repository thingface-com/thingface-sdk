#include "devui/devui_conn_contract.h"

#include <string.h>

/* The binary contract on the device's connection (contrato-1.md, P95): who calls what is in the header. The only file of
 * the core that names the engine (devui_contract.c). */

#define CLOUD DEVUI_CONTRACT_CLOUD
#define BOARD DEVUI_CONTRACT_LOCAL /* not "LOCAL", which the ESP8266's c_types.h has */
#define TURN_MESSAGES 8u          /* at most, in one turn: the rest at the next one */
#define RETRY_MAX_MS 86400000u    /* a hostile RETRY_AFTER_MS never holds the samples longer than a day */
#define BLOCK_MOST (DEVUI_CONN_TXQ / 2u - DEVUI_CONN_TXQ_HDR) /* half the queue (§7), the item's header in it */

static uint64_t take(const devui_conn_contract_t *k)
{
    if (k->port->lock != NULL) {
        k->port->lock(k->port->ctx);
    }
    return k->port->now_ms(k->port->ctx); /* with the lock: the engine's clock never goes back */
}

static void release(const devui_conn_contract_t *k)
{
    if (k->port->unlock != NULL) {
        k->port->unlock(k->port->ctx);
    }
}

static void log_info(const devui_conn_t *c, devui_log_level_t level, const char *text)
{
    if (c->hal.log.write != NULL) {
        c->hal.log.write(c->hal.log.ctx, level, text);
    }
}

/* ---- the port's publish() ------------------------------------------------------------------------------------------- */

int devui_conn_contract_publish(devui_conn_contract_t *k, const devui_contract_t *contract, const void *state)
{
    const uint8_t *r;
    uint32_t n = 0;
    uint64_t now;
    if (contract != k->e.c || state == NULL) {
        return DEVUI_ERR_INVALID;
    }
    now = take(k);
    if (devui_contract_publish(&k->e, state, now) && k->port->record != NULL &&
        (r = devui_contract_record(&k->e, &n)) != NULL) {
        k->port->record(k->port->ctx, r, n); /* before the lock goes: the next sample is written over it */
    }
    release(k);
    return DEVUI_OK;
}

/* ---- the connection's events ------------------------------------------------------------------------------------------ */

void devui_conn_contract_attached(devui_conn_contract_t *k, devui_conn_t *c, uint32_t series)
{
    bool nobodys = false;
    (void)take(k);
    devui_contract_offline(&k->e);
    while (k->e.pages[1] != 0) {
        devui_contract_page(&k->e, BOARD, false);
    }
    memset(k->pages, 0, sizeof k->pages);
    if (c->cfg.vault) {
        devui_contract_no_history(&k->e);
    }
    if (!k->seen && k->e.generation == 0u) {
        nobodys = k->e.c->history_app && k->e.next != 1u && c->owner_gen != 0u;
        devui_contract_adopt(&k->e, c->owner_gen, series); /* published before there was a connection to ask */
    } else {
        devui_contract_owner(&k->e, c->owner_gen, series);
    }
    k->seen = true;
    k->renewing = false;
    release(k);
    if (nobodys) { /* their records say no owner, and are with the app already */
        log_info(c, DEVUI_LOG_WARN,
                 DEVUI_STR("contract: the samples made before devui_start do not say whose they are, and the cloud will refuse "
                           "them: with \"buffer\": \"app\", publish after it"));
    }
}

void devui_conn_contract_online(devui_conn_contract_t *k, devui_conn_t *c, const uint8_t *quota)
{
    uint64_t now = take(k);
    devui_contract_online(&k->e, quota != NULL, devui_conn_time_ms(c), now);
    release(k);
    k->per_s = quota != NULL ? devui_get_u16(quota) : 0u;
    k->largest = quota != NULL ? devui_get_u16(quota + 2) : 0u;
    k->tokens = (uint32_t)k->per_s * 1000u;
    k->tokens_at = (uint32_t)now;
    k->sent_id = 0;
    k->result = 0;
}

void devui_conn_contract_offline(devui_conn_contract_t *k)
{
    (void)take(k);
    devui_contract_offline(&k->e);
    release(k);
    memset(k->pages, 0, sizeof k->pages);
    k->sent_id = 0;
}

void devui_conn_contract_owner(devui_conn_contract_t *k, uint32_t generation, uint32_t series)
{
    (void)take(k);
    devui_contract_owner(&k->e, generation, series);
    release(k);
}

/* session 0: a page of the board itself */
void devui_conn_contract_page(devui_conn_contract_t *k, uint16_t session, bool opened, uint8_t role, uint8_t kind,
                              const uint8_t *user)
{
    (void)role, (void)user;
    if (kind != DEVUI_SESSION_KIND_BROWSER) {
        return; /* of the API, of a webhook or of another device; or the board's own, which session 0 told of */
    }
    if (session != DEVUI_SESSION_CONN) {
        const uint16_t find = opened ? 0u : session;
        size_t i, at = DEVUI_RX_MAX_SESSIONS;
        for (i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
            if (opened && k->pages[i] == session) {
                return; /* counted already */
            }
            if (at == DEVUI_RX_MAX_SESSIONS && k->pages[i] == find) {
                at = i;
            }
        }
        if (at == DEVUI_RX_MAX_SESSIONS) {
            return; /* the close of one that was never a page */
        }
        k->pages[at] = opened ? session : 0u;
    }
    (void)take(k);
    devui_contract_page(&k->e, session != DEVUI_SESSION_CONN ? CLOUD : BOARD, opened);
    release(k);
}

void devui_conn_contract_want(devui_conn_contract_t *k, uint8_t who)
{
    (void)take(k);
    devui_contract_want(&k->e, who);
    release(k);
}

/* An ERROR 4429 of one of the last messages: the samples as a `retry` (§7), and the pages one behind. */
void devui_conn_contract_refused(devui_conn_contract_t *k, uint32_t retry_after_ms)
{
    const uint64_t now = take(k);
    (void)devui_contract_ack(&k->e, DEVUI_HISTORY_RETRY, 0, 0, 0, retry_after_ms, now);
    devui_contract_lost(&k->e, now);
    release(k);
}

static void read_rates(const uint8_t *v, devui_contract_rates_t *r)
{
    r->screen_every = devui_get_u32(v);
    r->screen_alive = devui_get_u32(v + 4);
    r->screen_whole = devui_get_u32(v + 8);
    r->screen_idle = devui_get_u32(v + 12);
    r->history_every = devui_get_u32(v + 16);
    r->send_time = devui_get_u32(v + 20);
    r->send_samples = devui_get_u32(v + 24);
    r->send_bytes = devui_get_u32(v + 28);
    r->history_live = v[32];
}

static void contract_down(devui_conn_contract_t *k, devui_conn_t *c, const uint8_t *payload, size_t len)
{
    devui_contract_down_t d;
    devui_tlv_iter_t it;
    devui_tlv_t t;
    uint64_t now;
    bool ok;
    memset(&d, 0, sizeof d);
    devui_tlv_iter_init(&it, payload, len); /* the receiver checked the sizes */
    while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
        if (t.type == DEVUI_TLV_CONTRACT_RESULT) {
            d.has_result = true;
            d.result = t.value[0];
        } else if (t.type == DEVUI_TLV_CONTRACT_RATES) {
            d.has_rates = true;
            read_rates(t.value, &d.rates);
        } else if (t.type == DEVUI_TLV_WATCH) {
            d.has_watch = true;
            d.watch = t.value[0];
        } else if (t.type == DEVUI_TLV_WANT_WHOLE) {
            d.want_whole = true;
        }
    }
    now = take(k);
    if (d.has_rates && k->e.screen_fields == 0 && k->e.schema) { /* no field there: the cloud has no rate of the screen to say */
        d.rates.screen_every = k->e.rates.screen_every;
        d.rates.screen_alive = k->e.rates.screen_alive;
        d.rates.screen_whole = k->e.rates.screen_whole;
        d.rates.screen_idle = k->e.rates.screen_idle;
    }
    ok = devui_contract_received(&k->e, &d, now);
    release(k);
    if (!ok) {
        log_info(c, DEVUI_LOG_WARN, DEVUI_STR("contract: the rates from the cloud do not fit this firmware: ignored"));
    }
    if (d.has_result && k->result != (uint8_t)(d.result + 1u)) {
        k->result = (uint8_t)(d.result + 1u);
        if (k->e.schema) {
            return; /* devui_conn_thing.c says it, with the commands of a schema */
        }
        if (d.result == DEVUI_CONTRACT_UNKNOWN) {
            log_info(c, DEVUI_LOG_WARN,
                     DEVUI_STR("contract: the product does not have this version (devui contract push): the screen goes, the "
                               "history waits"));
        } else if (d.result == DEVUI_CONTRACT_MISMATCH) {
            log_info(c, DEVUI_LOG_WARN,
                     DEVUI_STR("contract: the product has this version with other content: raise its number; the screen "
                               "goes, the history waits"));
        } else if (d.result == DEVUI_CONTRACT_NO_PRODUCT) {
            log_info(c, DEVUI_LOG_WARN, DEVUI_STR("contract: the device has no product: no history"));
        } else if (d.result != DEVUI_CONTRACT_OK) {
            log_info(c, DEVUI_LOG_INFO, DEVUI_STR("contract: the history is off in the cloud"));
        }
    }
}

static void publish_ack(devui_conn_contract_t *k, const uint8_t *payload, size_t len)
{
    devui_tlv_iter_t it;
    devui_tlv_t t;
    const uint8_t *v = NULL;
    uint32_t retry = 0, i, n = 0;
    devui_tlv_iter_init(&it, payload, len);
    while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
        if (t.type == DEVUI_TLV_HISTORY_ACK) {
            v = t.value;
            n = (uint32_t)t.len / DEVUI_HISTORY_ACK_LEN;
        } else if (t.type == DEVUI_TLV_RETRY_AFTER_MS) {
            retry = devui_get_u32(t.value);
            retry = retry > RETRY_MAX_MS ? RETRY_MAX_MS : retry;
        }
    }
    for (i = 0; i < n; i++, v += DEVUI_HISTORY_ACK_LEN) {
        const uint32_t series = devui_get_u32(v + 1), first = devui_get_u32(v + 5), last = devui_get_u32(v + 9);
        const uint64_t now = take(k);
        const bool gone = devui_contract_ack(&k->e, v[0], series, first, last, retry, now);
        release(k);
        if (gone && k->port->stored != NULL) {
            k->port->stored(k->port->ctx, series, last, v[0] == DEVUI_HISTORY_STORED);
        }
    }
}

void devui_conn_contract_frame(devui_conn_contract_t *k, devui_conn_t *c, uint8_t type, const uint8_t *payload, size_t len)
{
    if (type == DEVUI_T_CONTRACT) {
        contract_down(k, c, payload, len);
    } else {
        publish_ack(k, payload, len);
    }
}

/* ---- sending ---------------------------------------------------------------------------------------------------------- */

typedef struct {
    uint8_t *buf;
    uint32_t size, room, block;
    bool blocks;
} space_t;

/* The queue's room of now, and the cloud's quota over it. With the lock: it reads the engine's mode. */
static void space(devui_conn_contract_t *k, devui_conn_t *c, size_t pending, uint64_t now, space_t *s)
{
    const bool publish = k->e.mode != DEVUI_CONTRACT_MODE_DATA;
    s->buf = devui_conn_contract_room(c, publish, pending, &s->size, &s->room, &s->blocks);
    s->block = BLOCK_MOST;
    if (!publish || k->e.mode == DEVUI_CONTRACT_MODE_OFFLINE) {
        s->room = publish ? 0u : s->room;
        s->blocks = false;
        return;
    }
    s->block = s->block > k->largest ? k->largest : s->block;
    if (k->e.announce) {
        return; /* the next one is the CONTRACT, which the quota does not count */
    }
    s->room = s->room > k->largest ? k->largest : s->room;
    if (k->per_s != 0) {
        const uint32_t top = (uint32_t)k->per_s * 1000u, gone = (uint32_t)now - k->tokens_at;
        k->tokens = gone >= 1000u || k->tokens + gone * k->per_s > top ? top : k->tokens + gone * k->per_s;
        k->tokens_at = (uint32_t)now;
        if (k->tokens < 1000u) {
            s->room = 0;
        }
        if (k->per_s > 1u && k->tokens < 2000u) {
            s->blocks = false; /* the last one of the second is the live screen's */
        }
    }
}

/* The message to the cloud: CLOUD when it went or is in the queue. *again: the port had no room after all, for now. */
static uint8_t to_cloud(devui_conn_contract_t *k, devui_conn_t *c, const uint8_t *buf, const devui_contract_msg_t *m,
                        bool *again)
{
    const devui_conn_contract_port_t *p = k->port;
    const size_t need = m->len + DEVUI_CONN_TXQ_HDR;
    int rc;
    if (p->tx_take != NULL && !p->tx_take(p->ctx, need)) {
        *again = true;
        return 0;
    }
    rc = devui_conn_contract_put(c, m->frame, m->state, buf, m->len);
    if (p->tx_done != NULL) {
        p->tx_done(p->ctx, need);
    }
    if (rc != DEVUI_OK) {
        return 0;
    }
    if (m->frame == DEVUI_CONTRACT_FRAME_PUBLISH && k->per_s != 0) {
        k->tokens -= k->tokens < 1000u ? k->tokens : 1000u;
    }
    return CLOUD;
}

/* The same message to the board's own pages. queued: the cloud's copy, in buf, still waits in the send queue. */
static uint8_t to_local(devui_conn_contract_t *k, devui_conn_t *c, uint8_t *buf, const devui_contract_msg_t *m, bool queued)
{
    uint32_t len = m->len;
    if (k->port->local == NULL) {
        return BOARD; /* the port told of pages it cannot send to: nobody to wait for */
    }
    if (queued && k->e.c->history_only && (buf[0] & DEVUI_CONTRACT_M_SAMPLE) != 0) { /* the sample goes out of a copy */
        const uint32_t gone = 10u + devui_get_u16(buf + 9);
        if (len - gone > sizeof c->txbuf) {
            return 0;
        }
        c->txbuf[0] = (uint8_t)(buf[0] & ~DEVUI_CONTRACT_M_SAMPLE);
        memcpy(c->txbuf + 1, buf + 1 + gone, len - gone - 1u);
        buf = c->txbuf;
        len -= gone;
    } else {
        len = devui_contract_for_screens(k->e.c, buf, len);
    }
    return k->port->local(k->port->ctx, buf, len, m->state) ? BOARD : 0u;
}

static size_t pending(const devui_conn_contract_t *k)
{
    return k->port->tx_pending != NULL ? k->port->tx_pending(k->port->ctx) : 0u;
}

void devui_conn_contract_turn(devui_conn_contract_t *k, devui_conn_t *c)
{
    devui_contract_ask_t ask;
    devui_contract_msg_t m;
    bool block_went = false, asks;
    space_t s;
    uint64_t now;
    uint8_t n;
    for (n = 0; n < TURN_MESSAGES; n++) {
        const size_t p = pending(k);
        uint8_t went = 0;
        bool any, again = false;
        size_t queue;
        now = take(k);
        space(k, c, p, now, &s);
        any = devui_contract_next(&k->e, s.buf, s.size, s.room, s.block, s.blocks && !block_went, now, &m);
        release(k);
        if (m.full && !k->too_large && s.room != 0 && c->txq_len == 0 && p == 0) {
            k->too_large = true;
            log_info(c, DEVUI_LOG_WARN,
                     DEVUI_STR("contract: a message of the screen does not fit the send queue, which the vault mode shares by "
                               "the open pages: the screen waits"));
        }
        if (!any) {
            break;
        }
        queue = c->txq_len;
        if ((m.to & CLOUD) != 0) {
            went = to_cloud(k, c, s.buf, &m, &again);
        }
        if ((m.to & BOARD) != 0) {
            went |= to_local(k, c, s.buf, &m, s.buf != c->txbuf && c->txq_len != queue);
        }
        block_went = block_went || m.block;
        now = take(k);
        devui_contract_sent(&k->e, went, now);
        if (again) {
            devui_contract_ready(&k->e, CLOUD); /* at the next turn, not in a second */
        }
        release(k);
        if (again) {
            break;
        }
    }
    if (k->port->want != NULL && k->e.c->history_app && !block_went) {
        const size_t p = pending(k);
        now = take(k);
        space(k, c, p, now, &s);
        asks = devui_contract_ask(&k->e, s.blocks ? s.room : 0u, s.block, now, &ask);
        release(k);
        if (asks) {
            k->port->want(k->port->ctx, &ask);
        }
    }
}

devui_contract_give_t devui_conn_contract_given(devui_conn_contract_t *k, devui_conn_t *c, uint32_t id, const uint8_t *records,
                                                uint32_t len, uint32_t *used)
{
    const size_t p = pending(k);
    devui_contract_give_t r;
    devui_contract_msg_t m;
    bool again = false;
    uint8_t went;
    space_t s;
    uint64_t now = take(k);
    space(k, c, p, now, &s);
    r = devui_contract_give(&k->e, id, records, len, s.buf, s.size, s.blocks ? s.room : 0u, s.block, now, &m, used);
    release(k);
    if (r != DEVUI_CONTRACT_GIVE_BUILT) {
        return r;
    }
    went = to_cloud(k, c, s.buf, &m, &again);
    now = take(k);
    devui_contract_sent(&k->e, went, now);
    if (again) {
        devui_contract_ready(&k->e, CLOUD);
    }
    release(k);
    if (went == 0) {
        *used = 0;
        return DEVUI_CONTRACT_GIVE_LATER;
    }
    return r;
}

void devui_conn_contract_numbers(devui_conn_contract_t *k, devui_contract_status_t *out)
{
    (void)take(k);
    devui_contract_status(&k->e, out);
    release(k);
}

bool devui_conn_contract_flushing(devui_conn_contract_t *k, bool ask)
{
    devui_contract_status_t st;
    (void)take(k);
    devui_contract_status(&k->e, &st);
    if (ask && st.pending && !st.flushing) {
        (void)devui_contract_flush(&k->e);
    }
    release(k);
    return st.pending && st.mode == DEVUI_CONTRACT_MODE_ALL;
}

static const devui_conn_contract_ops_t OPS DEVUI_RODATA = {
    devui_conn_contract_attached, devui_conn_contract_online,  devui_conn_contract_offline,  devui_conn_contract_owner,
    devui_conn_contract_page,     devui_conn_contract_want,    devui_conn_contract_frame,    devui_conn_contract_refused,
    devui_conn_contract_turn,     devui_conn_contract_flushing, devui_conn_contract_numbers, devui_conn_contract_given,
    NULL};

int devui_conn_contract_init(devui_conn_contract_t *k, const devui_contract_t *contract,
                             const devui_conn_contract_port_t *port, uint32_t series, uint16_t number, uint32_t generation)
{
    memset(k, 0, sizeof *k);
    if (contract == NULL || port == NULL || port->now_ms == NULL ||
        !devui_contract_init(&k->e, contract, series, number, generation)) {
        return DEVUI_ERR_INVALID;
    }
    k->port = port;
    k->ops = &OPS;
    return DEVUI_OK;
}

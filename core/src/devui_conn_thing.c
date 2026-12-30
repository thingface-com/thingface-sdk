#include "devui/devui_conn_thing.h"

#include <stdlib.h>
#include <string.h>

#include "devui/devui_proto.h"
#include "devui/devui_rx.h"

/* A schema of format 2 on the device's connection (contrato-2.md, §4 and §5): who calls what is in the header.
 *
 * The queue is the program's own memory (`def->queue`), of entries in the order they came, one after the other: a head of
 * 20 bytes and the request. An entry is found again after each time the lock was free, and never kept by its address: in
 * between, the ones before it may have gone. What leaves it is zeroed, for a parameter may be a password.
 *
 *   WAITING    the request, for the program's loop
 *   RUNNING    one at most: the program has it
 *   ANSWERED   only the head, and where its returns are: what it changed was not published yet
 *   READY      and now it was: the answer goes as soon as the pages have that
 *   GOING      one at most: the port has it, with the lock free */

#ifdef DEVUI_PORT_ALLOC
#define THING_ALLOC(n) devui_port_realloc(NULL, (n))
#define THING_FREE(p) devui_port_free(p)
#else
#define THING_ALLOC(n) malloc(n)
#define THING_FREE(p) free(p)
#endif

#define SERVE 8u          /* requests in one loop */
#define HOLD_MS 1500u     /* an answer waits this long for the state, or for room in the send queue */
#define SET_MS 10000u     /* the deadline of a change; an action's is in the schema */
#define WANT_UNKNOWN 2u   /* a cloud that says no WANT_ACTIONS */
#define HAS_USER 0x80u    /* in devui_thing_session_t.from */
#define OPT_READER_DATA 0x01u /* devui.h's DEVUI_OPT_READER_DATA */
#define LATER_NUMBER 0xFFu /* once: it did not answer "later" yet */
#define EMIT_STACK 64u
/* The pace of the actions to the front (devui_conn_thing.h), in ms: what each one costs, and how far ahead of now what went may
 * be paid for. */
#define EMIT_ONE_MS 200u
#define EMIT_ONE_AHEAD_MS 1800u
#define EMIT_ALL_MS 200u
#define EMIT_ALL_AHEAD_MS 1800u
#define EMIT_FEW_AHEAD_MS 1200u /* of all, where the cloud takes fewer than EMIT_FEW messages a second: they are not all for this */
#define EMIT_FEW 20u
#define EMIT_QUIET_MS 800u      /* and more than that, for one that was quiet */
#define EMIT_COST_MAX_MS 8000u
#define EMIT_TELL_MS 1000u        /* the first line of the log about it, and then one in a minute */
#define EMIT_TELL_AGAIN_MS 60000u

/* Off the way to the deepest calls, the judge's and the program's: on the ESP8266 this is all on the sketch's stack of 4 KB,
 * and on top of whatever yielded. */
#if defined(__GNUC__)
#define APART __attribute__((noinline))
#else
#define APART
#endif

enum { WAITING = 0, RUNNING, ANSWERED, READY, GOING };
enum {
    F_REQUEST = 0x01, /* it wants an answer */
    F_READS = 0x02,
    F_ONCE = 0x04,
    F_API = 0x08,
    F_GONE = 0x10,    /* RUNNING, and its connection or its session ended */
    F_RETURNS = 0x20, /* ANSWERED: a block of returns_of comes after the head */
    F_ROLE = 0x40     /* the role, from this bit up */
};
/* devui_thing_later_t.state: one of these, with F_REQUEST and F_READS */
enum { FREE = 0, HELD = 0x40, DONE = 0x80 };

typedef struct {
    uint32_t id, conn;
    uint32_t at;     /* when it came; READY: when it was published */
    uint16_t len;    /* of the request */
    uint16_t session;
    uint8_t action;  /* answered: the detail */
    uint8_t result;
    uint8_t state, flags;
} entry_t;
#define HEAD 20u
typedef char head_is_20_bytes[sizeof(entry_t) == HEAD ? 1 : -1];

/* ---- what it is made of ------------------------------------------------------------------------------------------------- */

static devui_thing_t *of(devui_conn_contract_t *k)
{
    return (devui_thing_t *)(void *)k; /* its first member */
}

static const devui_thing_port_t *port(const devui_thing_t *t)
{
    return (const devui_thing_port_t *)(const void *)t->k.port; /* the same */
}

static uint64_t take_ms(const devui_thing_t *t)
{
    if (t->k.port->lock != NULL) {
        t->k.port->lock(t->k.port->ctx);
    }
    return t->k.port->now_ms(t->k.port->ctx);
}

static uint32_t take(const devui_thing_t *t)
{
    return (uint32_t)take_ms(t);
}

static void release(const devui_thing_t *t)
{
    if (t->k.port->unlock != NULL) {
        t->k.port->unlock(t->k.port->ctx);
    }
}

/* The generated constant may be in the flash of the ESP8266, which reads only whole words: the pointers as they are, the
 * rest by these. */
static bool flag_of(const bool *p)
{
    uint8_t b;
    DEVUI_CONST_READ(&b, p, 1u);
    return b != 0;
}

static uint16_t size_of(const uint16_t *p)
{
    uint16_t v;
    DEVUI_CONST_READ(&v, p, sizeof v);
    return v;
}

static uint8_t to_of(const devui_thing_t *t, uint8_t action)
{
    uint8_t b;
    DEVUI_CONST_READ(&b, &t->def->schema.actions[action].to, 1u);
    return b;
}

static uint8_t actions_of(const devui_thing_t *t)
{
    uint8_t b;
    DEVUI_CONST_READ(&b, &t->def->schema.action_count, 1u);
    return b;
}

/* The place of an action that answers later: one for each that comes to the board, in their order. NULL: it does not. */
static devui_thing_later_t *later_of(const devui_thing_t *t, uint8_t action)
{
    uint8_t i, n = 0;
    if (action >= actions_of(t) || (to_of(t, action) & DEVUI_SCHEMA_TO_BOARD) == 0) {
        return NULL;
    }
    for (i = 0; i < action; i++) {
        n = (uint8_t)(n + ((to_of(t, i) & DEVUI_SCHEMA_TO_BOARD) != 0 ? 1u : 0u));
    }
    return t->def->later + n;
}

static const devui_thing_session_t *session_of(const devui_thing_t *t, uint16_t session)
{
    size_t i;
    for (i = 0; i < DEVUI_THING_SESSIONS; i++) {
        if (session != 0 && t->sessions[i].session == session) {
            return &t->sessions[i];
        }
    }
    return NULL;
}

/* ---- the queue: with the lock ----------------------------------------------------------------------------------------- */

/* What an entry takes. A request has at least the room of a pointer, which takes its place if there are returns. */
static uint32_t stride(const entry_t *e)
{
    if (e->state >= ANSWERED) {
        return HEAD + ((e->flags & F_RETURNS) != 0 ? sizeof(uint8_t *) : 0u);
    }
    return HEAD + (e->len > sizeof(uint8_t *) ? e->len : sizeof(uint8_t *));
}

static void entry_get(const devui_thing_t *t, uint32_t at, entry_t *e)
{
    memcpy(e, t->def->queue + at, HEAD);
}

static void entry_put(const devui_thing_t *t, uint32_t at, const entry_t *e)
{
    memcpy(t->def->queue + at, e, HEAD);
}

/* n bytes out of the queue, zeros where they end up. */
static void cut(devui_thing_t *t, uint32_t at, uint32_t n)
{
    uint8_t *q = t->def->queue;
    memmove(q + at, q + at + n, t->used - at - n);
    t->used = (uint16_t)(t->used - n);
    memset(q + t->used, 0, n);
}

/* The first entry in that state, from *at on. */
static bool find(const devui_thing_t *t, uint8_t state, uint32_t *at, entry_t *e)
{
    while (*at < t->used) {
        entry_get(t, *at, e);
        if (e->state == state) {
            return true;
        }
        *at += stride(e);
    }
    return false;
}

/* What a function said, in a byte: 0, or 1 and the position of the reason; 255, a refusal without one. */
static uint8_t detail_of(uint8_t said)
{
    return said == 0u ? 0u : said == 0xFFu ? DEVUI_SCHEMA_NO_DETAIL : (uint8_t)(said - 1u);
}

static uint8_t *id_of(const devui_thing_t *t, uint32_t at)
{
    return t->def->queue + at + HEAD + 6u; /* after the first byte, the schema's mark and the action's number */
}

/* It never got to a function of the program: to repeat it may work. */
static void forget(const devui_thing_t *t, uint32_t at, const entry_t *e)
{
    if ((e->flags & F_ONCE) != 0) {
        devui_schema_once_forget(t->def->once, id_of(t, at));
    }
}

/* The request in its place gives way to the answer, or to nothing if there is nobody to have it. `returns`, a block of
 * returns_of or NULL, is the entry's from here on. */
static void answer(devui_thing_t *t, uint32_t at, entry_t *e, uint8_t result, uint8_t detail, uint8_t *returns)
{
    const uint32_t before = stride(e);
    if ((e->flags & (F_REQUEST | F_GONE)) != F_REQUEST) {
        THING_FREE(returns);
        cut(t, at, before);
        return;
    }
    e->state = ANSWERED;
    e->result = result;
    e->action = detail;
    if (returns != NULL) {
        e->flags |= F_RETURNS;
        memcpy(t->def->queue + at + HEAD, &returns, sizeof returns);
    }
    entry_put(t, at, e);
    cut(t, at + stride(e), before - stride(e));
}

/* The request that the program has, to be read with the lock still taken; NULL: its connection or its session ended. */
static APART const uint8_t *running(const devui_thing_t *t, uint32_t *len)
{
    uint32_t at = 0;
    entry_t e;
    if (!find(t, RUNNING, &at, &e) || (e.flags & F_GONE) != 0) {
        return NULL;
    }
    *len = e.len;
    return t->def->queue + at + HEAD;
}

/* The connection with the cloud ended (session 0), or one session did: what waits is neither run nor answered (§4.1). */
static void cancel(devui_thing_t *t, uint16_t session)
{
    uint32_t at = 0;
    entry_t e;
    while (at < t->used) {
        entry_get(t, at, &e);
        if ((session != 0 ? e.session == session && (e.flags & F_API) == 0 : e.session <= DEVUI_SESSION_CLOUD_MAX) &&
            e.state <= RUNNING) {
            if (e.state == WAITING) {
                forget(t, at, &e);
                cut(t, at, stride(&e));
                continue;
            }
            e.flags |= F_GONE;
            entry_put(t, at, &e);
        }
        at += stride(&e);
    }
}

/* ---- the SDK's task: a request comes ----------------------------------------------------------------------------------- */

/* §4.1, 6: is there room, and is the action free? Then it is the program's. The answer's result, DEVUI_SCHEMA_OK: none yet. */
static APART uint8_t admit(devui_thing_t *t, const devui_schema_request_t *r, entry_t *e, const uint8_t *data)
{
    const uint32_t at = t->used;
    if (at + stride(e) > size_of(&t->def->queue_size)) {
        return DEVUI_SCHEMA_BUSY;
    }
    if (e->action != DEVUI_THING_SET) {
        if (later_of(t, e->action)->state != FREE) {
            return DEVUI_SCHEMA_BUSY;
        }
        if ((r->flags & DEVUI_SCHEMA_ONCE) != 0) {
            if (!devui_schema_once_start(t->def->once, r->id)) {
                return DEVUI_SCHEMA_BUSY;
            }
            devui_schema_once_end(t->def->once, r->id, DEVUI_SCHEMA_PENDING, LATER_NUMBER);
        }
    }
    entry_put(t, at, e);
    memcpy(t->def->queue + at + HEAD, data, e->len);
    t->used = (uint16_t)(at + stride(e));
    return DEVUI_SCHEMA_OK;
}

/* Is it an action that a reader may call? One of another schema counts: its answer says which one this board has. */
static APART bool for_readers(const devui_thing_t *t, uint8_t flags, const uint8_t *data, size_t len)
{
    uint8_t mark[4], role = 0;
    if ((flags & DEVUI_F_TEXT) != 0 || len < 6u || data[0] != DEVUI_SCHEMA_M_ACTION) {
        return false;
    }
    DEVUI_CONST_READ(mark, t->def->schema.hash, sizeof mark);
    if (memcmp(mark, data + 1, sizeof mark) != 0) {
        return true;
    }
    if (data[5] < actions_of(t)) {
        DEVUI_CONST_READ(&role, &t->def->schema.actions[data[5]].role, 1u);
    }
    return role == DEVUI_SCHEMA_READER;
}

/* TAKEN: with an answer in r, or none, and it is in the queue. */
enum { OTHER = 0, FORBIDDEN, TAKEN };
static uint8_t received(devui_thing_t *t, const devui_conn_t *c, entry_t *e, const uint8_t *data, size_t len,
                        devui_schema_request_t *r)
{
    const devui_thing_session_t *s = session_of(t, e->session);
    devui_schema_who_t who;
    devui_schema_is_t is;
    who.boot = t->k.e.series;
    who.boot_id = c->cfg.boot_id;
    who.role = s != NULL ? s->role : 0u;
    who.from = s != NULL ? (uint8_t)(s->from & (DEVUI_SCHEMA_PEOPLE | DEVUI_SCHEMA_API)) : 0u;
    if (t->gate && who.role == DEVUI_SCHEMA_READER && !for_readers(t, e->flags, data, len)) {
        return FORBIDDEN;
    }
    if ((e->flags & DEVUI_F_TEXT) != 0) {
        return OTHER;
    }
    is = devui_schema_judge(&t->def->schema, data, (uint32_t)len, &who, t->def->once, r);
    if (is == DEVUI_SCHEMA_IS_OTHER) {
        return OTHER;
    }
    if (is != DEVUI_SCHEMA_IS_REPLY) {
        uint8_t result = DEVUI_SCHEMA_BUSY; /* longer than what any queue has */
        e->flags = (uint8_t)(((e->flags & DEVUI_F_REQUEST) != 0 ? F_REQUEST : 0) |
                             ((r->flags & DEVUI_SCHEMA_READS) != 0 ? F_READS : 0) |
                             ((r->flags & DEVUI_SCHEMA_ONCE) != 0 ? F_ONCE : 0) |
                             (who.from == DEVUI_SCHEMA_API ? F_API : 0) | who.role * F_ROLE);
        if (len <= 0xFFFFu) {
            e->action = is == DEVUI_SCHEMA_IS_SET ? DEVUI_THING_SET : r->action;
            e->len = (uint16_t)len;
            result = admit(t, r, e, data);
        }
        if (result != DEVUI_SCHEMA_OK) {
            r->reply_len = devui_schema_reply(&t->def->schema, result, 0, r->reply);
        }
    }
    return TAKEN;
}

/* What held a request, which is the port's or the connection's own memory, and never a constant (devui_conn.h). */
void devui_conn_thing_wipe(const uint8_t *data, size_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)(uintptr_t)data; /* some of it is freed next: a memset would not be done */
    while (len-- > 0) {
        *p++ = 0;
    }
}

#if DEVUI_RX_SECRETS
/* devui_rx.h: of a message that comes in pieces */
static bool secret(uint8_t flags, const uint8_t *msg, size_t len, const uint8_t *p, size_t n)
{
    if (len == 0 || (msg[0] != DEVUI_SCHEMA_M_SET && msg[0] != DEVUI_SCHEMA_M_ACTION) || (flags & DEVUI_F_TEXT) != 0) {
        return false;
    }
    devui_conn_thing_wipe(p, n);
    return true;
}
#endif

static bool data_in(devui_conn_contract_t *k, devui_conn_t *c, uint16_t session, uint32_t id, uint8_t flags, uint32_t conn,
                    const uint8_t *data, size_t len)
{
    devui_thing_t *t = of(k);
    devui_schema_request_t r;
    entry_t e;
    uint8_t what;
    e.id = id;
    e.conn = conn;
    e.session = session;
    e.action = e.result = 0;
    e.state = WAITING;
    e.flags = flags; /* the message's, until it is one of the schema */
    e.at = take(t);
    what = received(t, c, &e, data, len, &r);
    release(t);
    if (what == OTHER) {
        return false;
    }
    devui_conn_thing_wipe(data, len);
    if (port(t)->wipe != NULL) {
        port(t)->wipe(k->port->ctx);
    }
    if (what == FORBIDDEN) {
        devui_conn_contract_forbid(c, e.session, e.id);
        return true;
    }
    if (r.reply_len != 0) {
        if ((flags & DEVUI_F_REQUEST) != 0) { /* one that finds no room is lost, and who asked hears of a timeout */
            (void)port(t)->reply(k->port->ctx, e.conn, e.session, e.id,
                                 (r.flags & DEVUI_SCHEMA_READS) != 0 ? DEVUI_F_READ_ONLY : 0u, r.reply, r.reply_len);
        }
    } else if (port(t)->wake_program != NULL) {
        port(t)->wake_program(k->port->ctx);
    }
    return true;
}

/* ---- the SDK's task: the connection's events ------------------------------------------------------------------------------ */

static void attached(devui_conn_contract_t *k, devui_conn_t *c, uint32_t series)
{
    devui_thing_t *t = of(k);
    devui_conn_contract_attached(k, c, series);
    t->gate = false;
    if (flag_of(&t->def->reader)) { /* on this connection's configuration, a copy: the program's own stays as it is */
        t->gate = (c->cfg.options & OPT_READER_DATA) == 0;
        c->cfg.options |= OPT_READER_DATA;
    }
}

static void want_actions(devui_thing_t *t, uint8_t want)
{
    (void)take(t);
    t->want = want;
    release(t);
}

static void online(devui_conn_contract_t *k, devui_conn_t *c, const uint8_t *quota)
{
    want_actions(of(k), WANT_UNKNOWN);
    devui_conn_contract_online(k, c, quota);
}

static void offline(devui_conn_contract_t *k)
{
    devui_thing_t *t = of(k);
    size_t i;
    devui_conn_contract_offline(k);
    (void)take(t);
    for (i = 0; i < DEVUI_THING_SESSIONS; i++) {
        if (t->sessions[i].session <= DEVUI_SESSION_CLOUD_MAX) {
            t->sessions[i].session = 0;
        }
    }
    cancel(t, 0);
    release(t);
}

static void say(const devui_conn_t *c, devui_log_level_t level, const char *text)
{
    if (c->hal.log.write != NULL) {
        c->hal.log.write(c->hal.log.ctx, level, text);
    }
}

/* What the cloud knows of this schema, when it is not the one of before. */
static APART void tell_result(const devui_conn_t *c, uint8_t result)
{
    if (result == DEVUI_CONTRACT_UNKNOWN) {
        say(c, DEVUI_LOG_WARN,
            DEVUI_STR("esquema: o produto ainda não tem esta versão. A tela funciona; o histórico, a API e os webhooks esperam o "
                      "registro. Registre pelo portal (o produto, aba Esquema, botão Publicar) ou com: devui schema push "
                      "<esquema>.json --project-key pk_..."));
    } else if (result == DEVUI_CONTRACT_MISMATCH) {
        say(c, DEVUI_LOG_WARN,
            DEVUI_STR("esquema: o produto tem esta versão com outro conteúdo. A tela funciona; o histórico, a API e os webhooks "
                      "esperam. Faça uma versão nova, pelo portal (o produto, aba Esquema) ou com devui schema next "
                      "<esquema>.json, registre e grave a placa de novo"));
    } else if (result == DEVUI_CONTRACT_NO_PRODUCT) {
        say(c, DEVUI_LOG_WARN, DEVUI_STR("esquema: o dispositivo está sem produto, e fica sem histórico"));
    } else if (result != DEVUI_CONTRACT_OK) {
        say(c, DEVUI_LOG_INFO, DEVUI_STR("esquema: o histórico está desligado na nuvem"));
    }
}

static void frame(devui_conn_contract_t *k, devui_conn_t *c, uint8_t type, const uint8_t *payload, size_t len)
{
    devui_tlv_iter_t it;
    devui_tlv_t v;
    uint8_t result;
    devui_tlv_iter_init(&it, payload, len); /* the receiver checked the sizes */
    while (type == DEVUI_T_CONTRACT && devui_tlv_next(&it, &v) == DEVUI_TLV_OK) {
        if (v.type == DEVUI_TLV_WANT_ACTIONS) {
            want_actions(of(k), v.value[0] != 0 ? 1u : 0u);
        }
    }
    result = k->result;
    devui_conn_contract_frame(k, c, type, payload, len);
    if (k->result != result) {
        tell_result(c, (uint8_t)(k->result - 1u));
    }
}

static void page(devui_conn_contract_t *k, uint16_t session, bool open, uint8_t role, uint8_t kind, const uint8_t *user)
{
    devui_thing_t *t = of(k);
    size_t i;
    devui_conn_contract_page(k, session, open, role, kind, user);
    if (session == 0) {
        return; /* only the count of the board's own pages */
    }
    (void)take(t);
    for (i = 0; i < DEVUI_THING_SESSIONS; i++) {
        if (t->sessions[i].session == (open ? 0u : session)) {
            devui_thing_session_t *s = &t->sessions[i];
            memset(s, 0, sizeof *s);
            if (open) {
                s->session = session;
                s->role = role;
                s->from = (uint8_t)((kind == DEVUI_SESSION_KIND_API      ? DEVUI_SCHEMA_API
                                     : kind == DEVUI_SESSION_KIND_DEVICE ? 0u
                                                                         : DEVUI_SCHEMA_PEOPLE) |
                                    (user != NULL ? HAS_USER : 0u));
                if (user != NULL) {
                    memcpy(s->user, user, sizeof s->user);
                }
            }
            break;
        }
    }
    if (!open) {
        cancel(t, session);
    }
    release(t);
}

/* The bytes of a block of returns_of, and how many. */
static const uint8_t *bytes_of(uint8_t *returns, uint32_t *len)
{
    memcpy(len, returns, sizeof *len);
    return returns + sizeof *len;
}

/* Hands one READY answer to the port. False: there is none, or it waits. */
static APART bool answer_goes(devui_thing_t *t)
{
    uint8_t plain[DEVUI_SCHEMA_REPLY_MAX], *returns = NULL;
    const uint8_t *bytes = plain;
    uint32_t at = 0, len;
    bool any, late;
    entry_t e;
    int rc;
    const uint64_t now = take_ms(t);
    any = find(t, READY, &at, &e);
    late = any && (uint32_t)now - e.at >= HOLD_MS;
    any = any && (late || !devui_contract_urging(&t->k.e, now));
    if (any && (e.flags & F_RETURNS) != 0) {
        memcpy(&returns, t->def->queue + at + HEAD, sizeof returns);
    }
    if (any) { /* by this it is found again: one before it in the queue may be READY by then */
        e.state = GOING;
        entry_put(t, at, &e);
    }
    release(t);
    if (!any) {
        return false;
    }
    if (returns != NULL) {
        bytes = bytes_of(returns, &len);
    } else {
        len = devui_schema_reply(&t->def->schema, e.result, e.action, plain);
    }
    rc = port(t)->reply(t->k.port->ctx, e.conn, e.session, e.id, (e.flags & F_READS) != 0 ? DEVUI_F_READ_ONLY : 0u, bytes, len);
    late = late || (rc != DEVUI_ERR_QUEUE_FULL && rc != DEVUI_ERR_QUOTA);
    (void)take(t);
    at = 0;
    if (find(t, GOING, &at, &e)) { /* always: only here does one of them leave */
        if (late) {
            cut(t, at, stride(&e));
        } else {
            e.state = READY; /* at the next turn */
            entry_put(t, at, &e);
        }
    }
    release(t);
    if (late) {
        THING_FREE(returns);
    }
    return late;
}

/* The number, for the schema's names are not in the firmware. */
static APART void tell_lost(const devui_conn_t *c, uint8_t action)
{
    static const char HEAD_[] DEVUI_RODATA = "thing.ui: avisos demais para as telas, e parte não saiu. Na lista actions do esquema, é a de número ";
    char line[sizeof HEAD_ + 2u]; /* up to 64 of them (devui_schema.h) */
    size_t n = sizeof HEAD_ - 1u;
    action = (uint8_t)(action % 100u + 1u);
    DEVUI_CONST_READ(line, HEAD_, n);
    if (action >= 10u) {
        line[n++] = (char)('0' + action / 10u);
    }
    line[n++] = (char)('0' + action % 10u);
    line[n] = '\0';
    say(c, DEVUI_LOG_WARN, line);
    say(c, DEVUI_LOG_WARN,
        DEVUI_STR("thing.ui: o loop() roda milhares de vezes por segundo. Avise só quando algo acontecer, e ponha num campo do "
                  "estado o que muda sempre. Os avisos saem até 5 por segundo, ou 10 seguidos depois de uma pausa"));
}

static void turn(devui_conn_contract_t *k, devui_conn_t *c)
{
    devui_thing_t *t = of(k);
    const uint64_t now = take_ms(t);
    const bool lost = t->lost && (uint32_t)now - t->tell_at < 0x80000000u;
    const uint8_t action = t->lost_action;
    if (lost) {
        t->lost = false;
        t->tell_at = (uint32_t)now + EMIT_TELL_AGAIN_MS;
    }
    t->msgs_per_s = c->params.quota_msgs_per_s;
    t->bytes_per_s = c->params.quota_bytes_per_s;
    (void)devui_contract_urging(&k->e, now); /* what it says ends there, before the messages of now */
    release(t);
    if (lost) {
        tell_lost(c, action);
    }
    devui_conn_contract_turn(k, c);
    while (answer_goes(of(k))) {
    }
}

static const devui_conn_contract_ops_t OPS DEVUI_RODATA = {
    attached, online,                       offline,                     devui_conn_contract_owner,
    page,     devui_conn_contract_want,     frame,                       devui_conn_contract_refused,
    turn,     devui_conn_contract_flushing, devui_conn_contract_numbers, devui_conn_contract_given,
    data_in};

/* ---- the program's task ----------------------------------------------------------------------------------------------------- */

/* The counters keep an instant, and the engine reads the number: here it is brought up to date. */
static void count(const devui_thing_t *t)
{
    const uint32_t now = devui_thing_now_s();
    uint8_t *state = (uint8_t *)t->def->object;
    uint16_t i;
    for (i = 0; i < t->k.e.c->field_count; i++) {
        devui_contract_field_t f;
        DEVUI_CONTRACT_READ(&f, t->k.e.c->fields + i);
        if (f.type == DEVUI_CT_COUNTDOWN) {
            devui_countdown_t *v = (devui_countdown_t *)(void *)(state + f.offset);
            const uint32_t left = v->end - now;
            if (v->end == 0 || left == 0 || left >= 0x80000000u) {
                v->end = 0; /* over: a clock that goes round never starts it again */
                v->left = 0;
            } else {
                v->left = (uint16_t)(left < 0xFFFFu ? left : 0xFFFFu);
            }
        } else if (f.type == DEVUI_CT_COUNTUP) {
            devui_countup_t *v = (devui_countup_t *)(void *)(state + f.offset);
            v->past = now - v->since;
        }
    }
}

static APART void publish(devui_thing_t *t)
{
    if (flag_of(&t->def->counts)) {
        count(t);
    }
    (void)devui_conn_contract_publish(&t->k, t->k.e.c, t->def->object);
    if (port(t)->published != NULL) {
        port(t)->published(t->k.port->ctx);
    }
}

enum { NOTHING = 0, REFUSED, RUN };

/* The next request, for the program's function: RUN. REFUSED: it was answered here, without it. */
static APART uint8_t pick(devui_thing_t *t, devui_thing_call_t *call)
{
    uint32_t at = 0, timeout = SET_MS;
    uint8_t result = DEVUI_SCHEMA_OK, did = NOTHING;
    entry_t e;
    const uint32_t now = take(t);
    if (find(t, WAITING, &at, &e)) {
        if (e.action != DEVUI_THING_SET) {
            timeout = t->def->schema.actions[e.action].timeout; /* a whole word, in the flash too */
            result = later_of(t, e.action)->state != FREE ? DEVUI_SCHEMA_BUSY : DEVUI_SCHEMA_OK;
        }
        if (now - e.at >= timeout) {
            result = DEVUI_SCHEMA_EXPIRED;
        }
        if (result != DEVUI_SCHEMA_OK) {
            forget(t, at, &e);
            answer(t, at, &e, result, 0, NULL);
            did = REFUSED;
        } else {
            e.state = RUNNING;
            entry_put(t, at, &e);
            memset(call, 0, sizeof *call);
            call->t = t;
            call->len = e.len;
            call->session = e.session;
            call->action = e.action;
            did = RUN;
        }
    }
    release(t);
    return did;
}

/* What the function said, or that there is none (§4.1, 7). True: a change of the state was applied. */
static APART bool finish(devui_thing_t *t, const devui_thing_call_t *call, uint16_t said)
{
    const bool set = call->action == DEVUI_THING_SET;
    uint8_t result = DEVUI_SCHEMA_OK, detail = 0, *returns = call->reply;
    uint32_t at = 0;
    bool applied = false, stays = true;
    entry_t e;
    (void)take(t);
    if (!find(t, RUNNING, &at, &e)) {
        release(t); /* never: only this task ends it */
        return false;
    }
    if (said == DEVUI_THING_LOST && call->reply_len != 0) {
        e.flags |= F_GONE; /* it ran, and there was no memory for what it returned: no answer, and `once` knows */
    } else if (said == DEVUI_THING_LOST || (said == DEVUI_THING_NONE && set && (e.flags & F_GONE) != 0)) {
        e.flags |= F_GONE; /* and nothing was done */
        stays = false;
    } else if (said == DEVUI_THING_NONE && !set) {
        result = DEVUI_SCHEMA_NO_HANDLER;
        stays = false;
    } else if (said == DEVUI_THING_BUSY) {
        result = DEVUI_SCHEMA_BUSY;
        stays = false;
    } else if (said == DEVUI_THING_LATER && !set) {
        devui_thing_later_t *l = later_of(t, e.action);
        l->reply = NULL;
        l->id = e.id;
        l->conn = e.conn;
        l->session = e.session;
        l->result = 0;
        l->state = (uint8_t)(HELD | (e.flags & (F_REQUEST | F_READS)));
        result = DEVUI_SCHEMA_PENDING;
        detail = e.action;
        e.flags |= F_GONE; /* its place in the queue is free: devui_conn_thing_done answers */
    } else if (said >= DEVUI_THING_INVALID) {
        result = DEVUI_SCHEMA_INVALID;
        detail = (uint8_t)(said - DEVUI_THING_INVALID);
    } else if (said != 0 && said != DEVUI_THING_NONE) {
        result = DEVUI_SCHEMA_REFUSED;
        detail = detail_of(said < 0xFFu ? (uint8_t)said : 0xFFu);
    } else if (set) {
        applied = devui_schema_read_set(&t->def->schema, t->def->queue + at + HEAD, e.len, t->def->object);
    }
    if (!stays) {
        forget(t, at, &e);
    } else if ((e.flags & F_ONCE) != 0) {
        devui_schema_once_end(t->def->once, id_of(t, at), result, detail);
    }
    if (result != DEVUI_SCHEMA_OK) {
        THING_FREE(returns);
        returns = NULL;
    }
    answer(t, at, &e, result, detail, returns);
    release(t);
    return applied;
}

static APART uint8_t serve(devui_thing_t *t)
{
    devui_thing_call_t call;
    const uint8_t did = pick(t, &call);
    if (did == RUN && finish(t, &call, t->def->call(&call))) {
        call.action = DEVUI_THING_CHANGED;
        call.reply = NULL;
        call.reply_len = 0;
        (void)t->def->call(&call);
    }
    return did;
}

/* The answer that devui_conn_thing_done left, to the queue: its action is free for the next one. False: no room yet. */
static bool later_out(devui_thing_t *t, devui_thing_later_t *l)
{
    entry_t e;
    if ((l->state & F_REQUEST) != 0) {
        e.id = l->id;
        e.conn = l->conn;
        e.at = 0;
        e.len = 0;
        e.session = l->session;
        e.result = (uint8_t)(l->result == 0 ? DEVUI_SCHEMA_OK : DEVUI_SCHEMA_REFUSED);
        e.action = detail_of(l->result);
        e.state = ANSWERED;
        e.flags = (uint8_t)((l->state & (F_REQUEST | F_READS)) | (l->reply != NULL ? F_RETURNS : 0));
        if (t->used + stride(&e) > size_of(&t->def->queue_size)) {
            return false;
        }
        entry_put(t, t->used, &e);
        if (l->reply != NULL) {
            memcpy(t->def->queue + t->used + HEAD, &l->reply, sizeof l->reply);
        }
        t->used = (uint16_t)(t->used + stride(&e));
    }
    memset(l, 0, sizeof *l);
    return true;
}

/* What was published goes to the pages now, and then the answers. ran: a function of the program may have changed something. */
static APART void settle(devui_thing_t *t, bool ran)
{
    uint32_t at = 0;
    entry_t e;
    uint8_t i;
    const uint32_t now = take(t);
    if (t->done_due) {
        t->done_due = false;
        ran = true;
        for (i = 0; i < actions_of(t); i++) {
            devui_thing_later_t *l = later_of(t, i);
            if (l != NULL && (l->state & DONE) != 0 && !later_out(t, l)) {
                t->done_due = true;
            }
        }
    }
    if (ran) {
        devui_contract_urge(&t->k.e);
    }
    while (find(t, ANSWERED, &at, &e)) {
        e.state = READY;
        e.at = now;
        entry_put(t, at, &e);
    }
    release(t);
}

bool devui_conn_thing_loop(devui_thing_t *t)
{
    uint8_t n, did = NOTHING;
    if (t->looping) {
        return false;
    }
    t->looping = true;
    publish(t);
    for (n = 0; n < SERVE; n++) {
        const uint8_t one = serve(t);
        if (one == NOTHING) {
            break;
        }
        did = one > did ? one : did;
    }
    if (did == RUN) {
        publish(t);
    }
    if (did != NOTHING || t->done_due) {
        settle(t, did == RUN);
        port(t)->wake_sdk(t->k.port->ctx);
    }
    t->looping = false;
    return did != NOTHING;
}

bool devui_conn_thing_waiting(devui_thing_t *t)
{
    uint32_t at = 0;
    entry_t e;
    bool any;
    (void)take(t);
    any = find(t, WAITING, &at, &e);
    release(t);
    return any;
}

/* How far ahead of now `paid` is. A time of long ago is 0, though the clock went round since. */
static uint32_t ahead(uint32_t paid, uint32_t now)
{
    return paid - now <= EMIT_ALL_AHEAD_MS + EMIT_QUIET_MS + EMIT_COST_MAX_MS ? paid - now : 0u;
}

/* What a message of n bytes costs of the pace of all: by the half of the cloud's quota, when that is less. */
static uint32_t cost_of(uint32_t n, uint32_t msgs_per_s, uint32_t bytes_per_s)
{
    uint32_t ms = EMIT_ALL_MS;
    if (msgs_per_s != 0 && 2000u / msgs_per_s > ms) {
        ms = 2000u / msgs_per_s;
    }
    if (bytes_per_s != 0 && n < 0x10000u && 2000u * n / bytes_per_s > ms) {
        ms = 2000u * n / bytes_per_s;
    }
    return ms < EMIT_COST_MAX_MS ? ms : EMIT_COST_MAX_MS;
}

/* One did not go: turn() tells, a second after the first at the earliest. With the lock. */
static void lose(devui_thing_t *t, uint8_t action, uint32_t now)
{
    if (!t->lost && t->tell_at - now - EMIT_TELL_MS > EMIT_TELL_AGAIN_MS) {
        t->tell_at = now + EMIT_TELL_MS;
    }
    t->lost = true;
    t->lost_action = action;
}

bool devui_conn_thing_emit(devui_thing_t *t, uint8_t action, const void *params)
{
    const devui_schema_t *s = &t->def->schema;
    uint8_t few[EMIT_STACK], *msg = few;
    uint32_t *const paid = &t->paid[action % DEVUI_THING_EMITS];
    const uint32_t now = take(t), one = ahead(*paid, now), all = ahead(t->paid_all, now);
    bool cloud, local, went;
    uint32_t n, most, msgs_per_s, bytes_per_s;
    cloud = t->k.e.mode != DEVUI_CONTRACT_MODE_OFFLINE && (t->want == WANT_UNKNOWN ? t->k.e.pages[0] != 0 : t->want != 0);
    local = t->k.e.pages[1] != 0;
    msgs_per_s = cloud ? t->msgs_per_s : 0u;
    bytes_per_s = cloud ? t->bytes_per_s : 0u;
    most = (msgs_per_s != 0 && msgs_per_s < EMIT_FEW ? EMIT_FEW_AHEAD_MS : EMIT_ALL_AHEAD_MS) + (one == 0 ? EMIT_QUIET_MS : 0u);
    went = one <= EMIT_ONE_AHEAD_MS && all <= most;
    if (!went && (cloud || local)) {
        lose(t, action, now);
        if (one < EMIT_ONE_MS) {
            *paid = now + EMIT_ONE_MS; /* who insists is not quiet, however long the others hold it */
        }
    }
    release(t);
    if (!went || (!cloud && !local)) {
        return false;
    }
    n = devui_schema_emit(s, action, params, few, sizeof few);
    if (n == 0) { /* longer than that, or no action for the pages */
        n = devui_schema_emit(s, action, params, NULL, UINT32_MAX);
        msg = n != 0 ? (uint8_t *)THING_ALLOC(n) : NULL;
        if (msg == NULL || devui_schema_emit(s, action, params, msg, n) == 0) {
            THING_FREE(msg);
            return false;
        }
    }
    went = port(t)->emit(t->k.port->ctx, cloud, msg, n);
    if (msg != few) {
        THING_FREE(msg);
    }
    if (went) {
        *paid = now + one + EMIT_ONE_MS;
        t->paid_all = now + all + cost_of(n, msgs_per_s, bytes_per_s);
    } else {
        lose(t, action, take(t));
        release(t);
    }
    return went;
}

/* The answer `ok` with its values, in a block of its own that begins with its length; NULL: no memory. */
static uint8_t *returns_of(const devui_thing_t *t, uint8_t action, const void *returns)
{
    const uint32_t n = devui_schema_reply_ok(&t->def->schema, action, returns, NULL, UINT32_MAX);
    uint8_t *b = n != 0 ? (uint8_t *)THING_ALLOC(sizeof n + n) : NULL;
    if (b != NULL) {
        memcpy(b, &n, sizeof n);
        (void)devui_schema_reply_ok(&t->def->schema, action, returns, b + sizeof n, n);
    }
    return b;
}

bool devui_conn_thing_done(devui_thing_t *t, uint8_t action, uint16_t answer_, const void *returns)
{
    devui_thing_later_t *l = later_of(t, action);
    devui_schema_once_t *o = t->def->once;
    uint8_t *block = NULL, i;
    const uint8_t result = answer_ < 0xFFu ? (uint8_t)answer_ : 0xFFu;
    bool held;
    (void)take(t);
    held = l != NULL && (l->state & HELD) != 0;
    release(t);
    if (!held) {
        return false;
    }
    if (result == 0 && returns != NULL && (l->state & F_REQUEST) != 0) { /* only this task writes it */
        block = returns_of(t, action, returns);
    }
    (void)take(t);
    for (i = 0; o != NULL && i < o->count; i++) {
        if (o->seen[i].result == DEVUI_SCHEMA_PENDING && o->seen[i].detail == action) {
            o->seen[i].result = (uint8_t)(result == 0 ? DEVUI_SCHEMA_OK : DEVUI_SCHEMA_REFUSED);
            o->seen[i].detail = detail_of(result);
        }
    }
    l->reply = block;
    l->result = result;
    l->state = (uint8_t)(DONE | (l->state & (F_REQUEST | F_READS)));
    if (block == NULL && result == 0 && returns != NULL) {
        l->state = DONE; /* no memory for what it returns: no answer */
    }
    t->done_due = true;
    release(t);
    return true;
}

/* ---- for the generated `call` ---------------------------------------------------------------------------------------------- */

bool devui_thing_read(devui_thing_call_t *c, void *to)
{
    const devui_thing_t *t = c->t;
    const bool set = c->action == DEVUI_THING_SET;
    const uint8_t *msg;
    uint32_t len;
    bool ok;
    if (set) {
        memcpy(to, t->def->object, size_of(&t->def->state_size));
    }
    (void)take(t);
    msg = running(t, &len);
    ok = msg != NULL && (set ? devui_schema_read_set : devui_schema_read_params)(&t->def->schema, msg, len, to);
    release(t);
    return ok;
}

bool devui_thing_returns(devui_thing_call_t *c, const void *returns)
{
    THING_FREE(c->reply);
    c->reply = returns_of(c->t, c->action, returns);
    c->reply_len = 1; /* it ran, whether or not there was memory */
    return c->reply != NULL;
}

void devui_thing_asker(const devui_thing_call_t *c, devui_thing_who_t *w)
{
    const devui_thing_session_t *s;
    uint32_t at = 0;
    entry_t e;
    size_t i;
    memset(w, 0, sizeof *w);
    (void)take(c->t);
    if (find(c->t, RUNNING, &at, &e)) { /* the API's session may have closed */
        w->from = (e.flags & F_API) != 0 ? DEVUI_SCHEMA_API : DEVUI_SCHEMA_PEOPLE;
        w->role = (uint8_t)(e.flags / F_ROLE);
    }
    s = session_of(c->t, c->session);
    if (s != NULL && (s->from & HAS_USER) != 0) {
        for (i = 0; i < 2u * sizeof s->user; i++) {
            const uint8_t digit = (uint8_t)(i % 2u == 0 ? s->user[i / 2u] >> 4 : s->user[i / 2u] & 15u);
            w->who[i] = (char)(digit < 10u ? '0' + digit : 'a' + digit - 10); /* a table of them would be in the RAM of the ESP8266 */
        }
    }
    release(c->t);
}

void *devui_thing_borrow(size_t n)
{
    void *p = THING_ALLOC(n);
    if (p != NULL) {
        memset(p, 0, n);
    }
    return p;
}

void devui_thing_give_back(void *p, size_t n)
{
    devui_conn_thing_wipe((const uint8_t *)p, n); /* a parameter may be a password */
    THING_FREE(p);
}

int devui_conn_thing_init(devui_thing_t *t, const devui_thing_contract_t *c, const devui_thing_port_t *p, uint32_t series,
                          uint16_t number, uint32_t generation)
{
    memset(t, 0, sizeof *t);
    if (c == NULL || c->def == NULL || p == NULL || p->contract.now_ms == NULL || p->reply == NULL || p->emit == NULL ||
        p->wake_sdk == NULL || !devui_contract_init_schema(&t->k.e, &c->contract, series, number, generation)) {
        return DEVUI_ERR_INVALID;
    }
    t->def = c->def;
    t->want = WANT_UNKNOWN;
    t->k.port = &p->contract;
    t->k.ops = &OPS;
#if DEVUI_RX_SECRETS
    devui_rx_secret = secret;
#endif
    return DEVUI_OK;
}

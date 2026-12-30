#include "fake.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct devui_thing {
    const devui_schema_t *s;
    uint8_t role, from;
    uint32_t state_size;
};
uint32_t fake_now;
static const volatile uint8_t *read_at; /* the struct of the last devui_thing_read, in the stack of who called it */
static uint32_t read_size;
struct fake_seen fake_seen;

static void hex(char *to, size_t cap, const uint8_t *b, uint32_t n)
{
    to[0] = 0;
    for (uint32_t i = 0; i < n && 2 * i + 2 < cap; i++) {
        snprintf(to + 2 * i, 3, "%02x", b[i]);
    }
}

uint32_t devui_thing_now_s(void)
{
    return fake_now;
}

int devui_thing_begin(const devui_thing_contract_t *c, const struct devui_thing_options *o)
{
    (void)c;
    snprintf(fake_seen.key, sizeof fake_seen.key, "%s", o->key != NULL ? o->key : "(none)");
    snprintf(fake_seen.version, sizeof fake_seen.version, "%s", o->fw_version != NULL ? o->fw_version : o->built);
    if (o->abi != DEVUI_THING_ABI) {
        return -1;
    }
    fake_seen.config = o->config;
    fake_seen.begins++;
    return 0;
}

void devui_thing_loop(const devui_thing_contract_t *c)
{
    (void)c;
    fake_seen.loops++;
}

void devui_thing_wait(const devui_thing_contract_t *c, uint32_t wait_ms)
{
    fake_seen.waited = wait_ms;
    devui_thing_loop(c);
}

bool devui_thing_emit(const devui_thing_contract_t *c, uint8_t action, const void *params)
{
    uint8_t b[600];
    const uint32_t n = devui_schema_emit(&c->def->schema, action, params, b, sizeof b);
    hex(fake_seen.sent, sizeof fake_seen.sent, b + (n != 0 ? 5 : 0), n != 0 ? n - 5 : 0); /* without the kind and the mark */
    return n != 0;
}

bool devui_thing_done(const devui_thing_contract_t *c, uint8_t action, uint16_t answer, const void *returns)
{
    uint8_t b[600];
    fake_seen.done = action;
    fake_seen.answer = answer;
    hex(fake_seen.returned, sizeof fake_seen.returned, b, returns != NULL ? devui_schema_reply_ok(&c->def->schema, action, returns, b, sizeof b) : 0);
    return true;
}

bool devui_thing_read(devui_thing_call_t *c, void *to)
{
    read_at = (const volatile uint8_t *)to;
    read_size = c->action == DEVUI_THING_SET ? c->t->state_size : c->t->s->actions[c->action].params_size;
    return c->action == DEVUI_THING_SET ? devui_schema_read_set(c->t->s, c->msg, c->len, to)
                                        : devui_schema_read_params(c->t->s, c->msg, c->len, to);
}

bool devui_thing_returns(devui_thing_call_t *c, const void *returns)
{
    c->reply_len = devui_schema_reply_ok(c->t->s, c->action, returns, c->reply, 600);
    return c->reply_len != 0;
}

void *devui_thing_borrow(size_t n)
{
    fake_seen.borrowed++;
    return fake_seen.no_memory ? NULL : calloc(1, n);
}

void devui_thing_give_back(void *p, size_t n)
{
    memset(p, 0, n);
    free(p);
    read_size = 0; /* what was read was there, and not in the stack */
}

void devui_thing_asker(const devui_thing_call_t *c, devui_thing_who_t *w)
{
    w->from = c->t->from;
    w->role = c->t->role;
    snprintf(w->who, sizeof w->who, "%s", FAKE_WHO);
}

/* The stack below the caller, still as the generated code left it: only looked at, and before anything else is called. */
#if defined(__GNUC__)
__attribute__((noinline, no_sanitize("address")))
#endif
static uint16_t call_and_look(const devui_thing_def_t *d, devui_thing_call_t *c)
{
    uint16_t answer;
    uint32_t i;
    read_size = 0;
    answer = d->call(c);
    for (i = 0; i < read_size; i++) {
        fake_seen.left = fake_seen.left || read_at[i] != 0;
    }
    return answer;
}

const char *fake_ask(const devui_thing_contract_t *k, uint8_t kind, const char *body, uint8_t role, uint8_t from)
{
    static char out[1200];
    static uint8_t reply[600];
    uint8_t msg[600];
    uint32_t n = 5;
    const devui_thing_def_t *d = k->def;
    struct devui_thing t = {&d->schema, role, from, d->state_size};
    const devui_schema_who_t who = {0x09090909u, 0, role, from};
    devui_schema_request_t r;
    devui_thing_call_t c;
    uint16_t answer;
    unsigned v;
    msg[0] = kind;
    memcpy(msg + 1, d->schema.hash, 4);
    for (; sscanf(body, "%2x", &v) == 1; body += 2) {
        msg[n++] = (uint8_t)v;
    }
    memset(&c, 0, sizeof c);
    c.t = &t;
    c.msg = msg;
    c.len = n;
    c.reply = reply;
    out[0] = 0;
    switch (devui_schema_judge(&d->schema, msg, n, &who, NULL, &r)) {
    case DEVUI_SCHEMA_IS_REPLY:
        hex(out, sizeof out, r.reply, r.reply_len);
        return out;
    case DEVUI_SCHEMA_IS_ACTION:
        c.action = r.action;
        break;
    case DEVUI_SCHEMA_IS_SET:
        c.action = DEVUI_THING_SET;
        break;
    default:
        return "?";
    }
    {
        void *before = malloc(d->state_size);
        memcpy(before, d->object, d->state_size);
        answer = call_and_look(d, &c);
        if (memcmp(before, d->object, d->state_size) != 0 && c.action == DEVUI_THING_SET) {
            answer = DEVUI_THING_LOST; /* the function sees a copy */
        }
        free(before);
    }
    if (answer == DEVUI_THING_NONE) {
        if (c.action != DEVUI_THING_SET) {
            return "e208";
        }
        answer = 0;
    }
    if (answer == 0 && c.action == DEVUI_THING_SET) {
        if (!devui_schema_read_set(&d->schema, msg, n, d->object)) {
            return "?";
        }
        c.action = DEVUI_THING_CHANGED;
        d->call(&c);
    }
    if (answer == 0) {
        c.reply[0] = c.reply_len != 0 ? c.reply[0] : DEVUI_SCHEMA_M_REPLY;
        c.reply[1] = 0;
        hex(out, sizeof out, c.reply, c.reply_len != 0 ? c.reply_len : 2);
    } else if (answer == DEVUI_THING_BUSY) {
        return "e205";
    } else if (answer < DEVUI_THING_LATER) {
        snprintf(out, sizeof out, "e201%02x", answer - 1u);
    } else if (answer >= DEVUI_THING_INVALID) {
        snprintf(out, sizeof out, "e202%02x", answer - DEVUI_THING_INVALID);
    }
    return out;
}

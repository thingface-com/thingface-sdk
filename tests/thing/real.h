/* fake.h over the real engine: what real.c, one thread and nothing else, and real8266.cpp, the ESP8266's port, have in common.
 * Each has begin_(), which starts the connection with the version it came to, and LOOP, WAIT, EMIT and DONE. */
#ifndef DEVUI_TEST_THING_REAL_H
#define DEVUI_TEST_THING_REAL_H

uint32_t fake_now;
struct fake_seen fake_seen;
static const devui_thing_contract_t *began;
static bool up;
static uint16_t asked_by; /* the last session */

static int begin_(const devui_thing_contract_t *k, const struct devui_thing_options *o);

static void hex(char *to, size_t cap, const uint8_t *b, size_t n)
{
    size_t i;
    to[0] = 0;
    for (i = 0; i < n && 2 * i + 2 < cap; i++) {
        snprintf(to + 2 * i, 3, "%02x", b[i]);
    }
}

/* Time passes, and the connection has its turn: the cloud confirms what it got. */
static void turn(uint32_t ms)
{
    f.now += ms;
    devui_conn_tick(c);
    credit(0);
}

static void online(const devui_thing_contract_t *k)
{
    int i;
    if (began == NULL) { /* a request before the program's begin, which the test looks at apart */
        const struct devui_thing_options o = {DEVUI_THING_ABI, "pk", "1", NULL, NULL};
        CHECK(begin_(k, &o) == 0);
    }
    if (up) {
        return;
    }
    up = true;
    hello();
    hello_ack(20);
    LOOP(k);
    contract_down(DEVUI_CONTRACT_OK, 1, 1);
    for (i = 0; i < 5; i++) {
        turn(400);
    }
}

#ifdef __cplusplus
extern "C" {
#endif

uint32_t devui_thing_now_s(void)
{
    return fake_now;
}

int devui_thing_begin(const devui_thing_contract_t *k, const struct devui_thing_options *o)
{
    up = false;
    fake_seen.config = o->config;
    fake_seen.begins++;
    return begin_(k, o);
}

void devui_thing_loop(const devui_thing_contract_t *k)
{
    fake_seen.loops++;
    LOOP(k);
}

void devui_thing_wait(const devui_thing_contract_t *k, uint32_t wait_ms)
{
    fake_seen.loops++;
    fake_seen.waited = wait_ms;
    WAIT(k, wait_ms);
}

bool devui_thing_emit(const devui_thing_contract_t *k, uint8_t action, const void *params)
{
    bool went;
    online(k);
    turn(400);
    f.n = 0;
    went = EMIT(k, action, params);
    turn(1);
    CHECK(!went || (f.n > 0 && f.sent[0].type == DEVUI_T_DATA && f.sent[0].session == 0 && f.sent[0].p[0] == DEVUI_SCHEMA_M_EMIT));
    CHECK(!went || memcmp(f.sent[0].p + 1, k->contract.hash, 4) == 0);
    hex(fake_seen.sent, sizeof fake_seen.sent, f.sent[0].p + 5, went ? f.sent[0].n - 5u : 0u);
    return went;
}

bool devui_thing_done(const devui_thing_contract_t *k, uint8_t action, uint16_t answer, const void *returns)
{
    uint8_t b[600];
    fake_seen.done = action;
    fake_seen.answer = answer;
    hex(fake_seen.returned, sizeof fake_seen.returned, b,
        returns != NULL ? devui_schema_reply_ok(&k->def->schema, action, returns, b, sizeof b) : 0u);
    return DONE(k, action, answer, returns);
}

const char *fake_ask(const devui_thing_contract_t *k, uint8_t kind, const char *body, uint8_t role, uint8_t from)
{
    static char out[1200];
    uint8_t msg[600];
    size_t n = 5;
    uint32_t id;
    unsigned v;
    int round, i;
    online(k);
    asked_by = (uint16_t)(asked_by % 1000u + 1u);
    session(asked_by, role, from == DEVUI_SCHEMA_API ? DEVUI_SESSION_KIND_API : DEVUI_SESSION_KIND_BROWSER);
    msg[0] = kind;
    memcpy(msg + 1, k->contract.hash, 4);
    for (; sscanf(body, "%2x", &v) == 1; body += 2) {
        msg[n++] = (uint8_t)v;
    }
    out[0] = 0;
    f.n = 0;
    f.log[0] = 0;
    id = ask(asked_by, msg, n);
    CHECK(f.left == 0); /* nothing of it stays where it came */
    for (round = 0; round < 6; round++) {
        LOOP(k);
        turn(400);
    }
    for (i = 0; i < f.n; i++) {
        if (f.sent[i].type == DEVUI_T_DATA && (f.sent[i].flags & DEVUI_F_REPLY) != 0 && f.sent[i].id == id) {
            CHECK(out[0] == 0 && f.sent[i].session == asked_by); /* once */
            hex(out, sizeof out, f.sent[i].p, f.sent[i].n);
        }
    }
    session_end(asked_by);
    return out;
}

#ifdef __cplusplus
}
#endif

/* The connection's room, and what the program gave to the begin, as the port has it. */
static int started(const char *key, const char *version)
{
    if (c == NULL) {
        c = (devui_conn_t *)calloc(1, sizeof *c);
        if (c == NULL) {
            exit(2);
        }
        configure();
    }
    snprintf(fake_seen.key, sizeof fake_seen.key, "%s", key != NULL ? key : "(none)");
    snprintf(fake_seen.version, sizeof fake_seen.version, "%s", version != NULL ? version : "(none)");
    return 0;
}

#endif

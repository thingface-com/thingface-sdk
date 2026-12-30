/* A cloud and a board in one thread for the tests of Rust: the real engine (core/src/devui_conn_thing.c) on a connection of the
 * core, with the cloud of tests/thing_cloud.h. A request is only served inside the program's loop, as in a board. */
#define THING_CLOUD_OWN_SECONDS
#include "thing_cloud.h"

uint32_t cloud_now;
int cloud_begin_error;
char cloud_version[40];
const void *cloud_config;
uint32_t cloud_waited;
const devui_thing_contract_t *cloud_contract; /* of the last begin */
int cloud_borrowed;                           /* how many times the heap was asked for a request or an answer too big for the stack */
bool cloud_no_memory;                         /* and it has none */

static devui_thing_t t;
static bool up;
static uint16_t asker; /* the session of the last request */
static uint32_t asked; /* and its id */
static uint8_t reply[1200], sent[1200], state[1200];
static size_t reply_len, sent_len, state_len;

static bool emit_(void *x, bool cloud, const uint8_t *d, size_t n)
{
    (void)x;
    return cloud && devui_conn_send(c, 0, 0, d, n) == DEVUI_OK;
}

static void wake(void *x)
{
    (void)x;
}

static const devui_thing_port_t PORT = {
    {NULL, k_now, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}, p_reply, emit_, wake, NULL, NULL, NULL};

/* What came since the last look: the answer to the last request, the action to the front and the state. */
static void look(void)
{
    int i;
    for (i = 0; i < f.n; i++) {
        const frame_t *m = &f.sent[i];
        if (m->type == DEVUI_T_DATA && (m->flags & DEVUI_F_REPLY) != 0 && m->id == asked) {
            CHECK(reply_len == 0 && m->session == asker); /* once */
            memcpy(reply, m->p, reply_len = m->n);
        } else if (m->type == DEVUI_T_DATA && m->p[0] == DEVUI_SCHEMA_M_EMIT) {
            CHECK(m->session == 0 && memcmp(m->p + 1, cloud_contract->contract.hash, 4) == 0);
            memcpy(sent, m->p, sent_len = m->n);
        } else if (m->type == DEVUI_T_PUBLISH) {
            memcpy(state, m->p, state_len = m->n);
        }
    }
    f.n = 0;
}

/* Time passes, and the connection has its turn: the cloud confirms what it got. */
static void turn(uint32_t ms)
{
    f.now += ms;
    devui_conn_tick(c);
    look();
    credit(0);
}

static void online(void)
{
    int i;
    if (up) {
        return;
    }
    up = true;
    hello();
    hello_ack(20);
    (void)devui_conn_thing_loop(&t);
    contract_down(DEVUI_CONTRACT_OK, 1, 1);
    for (i = 0; i < 5; i++) {
        turn(400);
    }
}

uint32_t devui_thing_now_s(void)
{
    return cloud_now;
}

int devui_thing_begin(const devui_thing_contract_t *k, const struct devui_thing_options *o)
{
    if (!devui_thing_abi_ok(o) || o->key != NULL) {
        return -2;
    }
    if (cloud_begin_error != 0) {
        return cloud_begin_error;
    }
    if (c == NULL && (c = (devui_conn_t *)malloc(sizeof *c)) == NULL) {
        return -3;
    }
    memset(c, 0, sizeof *c);
    memset(&t, 0, sizeof t);
    configure();
    up = false;
    asker = 0;
    reply_len = sent_len = state_len = 0;
    cloud_borrowed = 0;
    cloud_no_memory = false;
    snprintf(cloud_version, sizeof cloud_version, "%s", devui_thing_version(NULL, o, NULL));
    cloud_config = o->config;
    cloud_contract = k;
    if (devui_conn_init(c, &hal, &cfg, &ev) != DEVUI_OK ||
        devui_conn_thing_init(&t, k, &PORT, 0x09090909u, 1, c->owner_gen) != DEVUI_OK) {
        return -4;
    }
    devui_conn_contract_attach(c, &t.k);
    return 0;
}

/* The request goes to the board, for the next loop. `body` comes after the kind and the schema's mark. */
void cloud_ask(uint8_t kind, const uint8_t *body, uint32_t len, uint8_t role, uint8_t from)
{
    uint8_t msg[1000];
    online();
    if (asker != 0) {
        session_end(asker);
    }
    asker = (uint16_t)(asker % 1000u + 1u);
    session(asker, role, from == DEVUI_SCHEMA_API ? DEVUI_SESSION_KIND_API : DEVUI_SESSION_KIND_BROWSER);
    msg[0] = kind;
    memcpy(msg + 1, cloud_contract->contract.hash, 4);
    memcpy(msg + 5, body, len);
    reply_len = 0;
    asked = ask(asker, msg, 5u + len);
    CHECK(f.left == 0); /* nothing of it stays where it came */
}

void devui_thing_loop(const devui_thing_contract_t *k)
{
    int i;
    CHECK(k == cloud_contract);
    online();
    for (i = 0; i < 8; i++) { /* more than the `every` of the screens */
        (void)devui_conn_thing_loop(&t);
        turn(400);
    }
}

void devui_thing_wait(const devui_thing_contract_t *k, uint32_t wait_ms)
{
    cloud_waited = wait_ms;
    devui_thing_loop(k);
}

bool devui_thing_emit(const devui_thing_contract_t *k, uint8_t action, const void *params)
{
    bool went;
    CHECK(k == cloud_contract);
    online();
    sent_len = 0;
    went = devui_conn_thing_emit(&t, action, params);
    look();
    return went;
}

bool devui_thing_done(const devui_thing_contract_t *k, uint8_t action, uint16_t answer, const void *returns)
{
    const bool waited = devui_conn_thing_done(&t, action, answer, returns);
    CHECK(k == cloud_contract);
    if (!t.looping) {
        devui_thing_loop(k);
    }
    return waited;
}

/* The core's, counted and made to fail. The build gives the core's another name. */
void *core_borrow(size_t n);
void *devui_thing_borrow(size_t n)
{
    cloud_borrowed++;
    return cloud_no_memory ? NULL : core_borrow(n);
}

/* The last of each, and forgotten: 0, the answer; 1, the action to the front; 2, the message of the state. */
const uint8_t *cloud_last(int what, uint32_t *len)
{
    size_t *const n = what == 0 ? &reply_len : what == 1 ? &sent_len : &state_len;
    *len = (uint32_t)*n;
    *n = 0;
    return what == 0 ? reply : what == 1 ? sent : state;
}

int cloud_failures(void)
{
    return devui_test_failures;
}

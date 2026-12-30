/* A schema of format 2 on the device's connection (core/src/devui_conn_thing.c; contrato-2.md, §4 and §5): the queue, the
 * deadlines, the program's functions, the answers and the actions to the front, against a cloud of the test and the program
 * of tests/contract/casa_thing.h, which the generator wrote. The bytes of each message are test_schema.c's, and the rules of the screen
 * test_contract.c's; that format 1 has nothing of this, test_conn_contract.c's and test_contract_link.py's. */
#include "casa_asks.h"

/* Only actions, and no field: the vector "só actions" of esquema-2.vec (tests/contract/more_things.c). */
extern const devui_thing_contract_t botao_contract;
/* And one to which nothing comes, with no queue and no place for later */
extern const devui_thing_contract_t letreiro_contract;
void botao_ready(void); /* the program has its function */
#define CASA_QUEUE ((uint32_t)sizeof casa_queue)

static devui_thing_t t;

/* ---- the port of one thread, and the program ------------------------------------------------------------------------------ */

static int depth;

static uint64_t p_now(void *x)
{
    (void)x;
    CHECK(depth == 1); /* the clock with the lock taken: it never goes back */
    return f.now;
}

static void p_lock(void *x)
{
    (void)x;
    CHECK(depth == 0); /* a mutex that is not recursive */
    depth++;
}

static void p_unlock(void *x)
{
    (void)x;
    depth--;
}

static int answer_rc = -99; /* of the last one */
static uint32_t at_reply; /* the request at whose answer the program's task has a loop: with no lock, it may be anywhere */
static int reply_(void *x, uint32_t conn, uint16_t s, uint32_t id, uint8_t flags, const uint8_t *d, size_t n)
{
    CHECK(depth == 0); /* never with the lock: a port may wait */
    if (at_reply == id || at_reply == UINT32_MAX) {
        (void)devui_conn_thing_loop(&t);
    }
    answer_rc = p_reply(x, conn, s, id, flags, d, n);
    return answer_rc;
}

static bool emit_(void *x, bool cloud, const uint8_t *d, size_t n)
{
    (void)x;
    CHECK(depth == 0);
    if (t.k.e.pages[1] != 0) {
        to_local(0, 0, 0, d, n);
    }
    return !cloud || devui_conn_send(c, 0, 0, d, n) == DEVUI_OK;
}

static void wake_sdk(void *x)
{
    (void)x;
    CHECK(depth == 0);
    f.wakes_sdk++;
}

static void wake_program(void *x)
{
    (void)x;
    CHECK(depth == 0);
    f.wakes_program++;
}

static int wipes; /* one a request, and none for what is not one */
static void wipe_(void *x)
{
    (void)x;
    CHECK(depth == 0);
    wipes++;
}

static const devui_thing_port_t PORT = {
    {NULL, p_now, p_lock, p_unlock, p_pending, p_take, p_done, p_local, NULL, NULL, NULL}, reply_, emit_, wake_sdk, wake_program, NULL, wipe_};

static struct {
    int abrir, ler, formatar, rede, set, changed;
    uint16_t says; /* what the next functions answer */
    uint16_t tempo;
    char senha[21];
    devui_thing_who_t who;
    CasaState novo;
    void (*inside)(void); /* run in the middle of a function */
} p;

static void middle(void)
{
    void (*inside)(void) = p.inside;
    CHECK(depth == 0);
    p.inside = NULL;
    if (inside != NULL) {
        inside();
    }
}

static uint16_t on_abrir(const CasaPortaoAbrirParams *a, const devui_thing_who_t *who)
{
    p.abrir++;
    p.tempo = a->tempo;
    p.who = *who;
    middle();
    return p.says;
}

static uint16_t on_ler(CasaLerReturns *r, const devui_thing_who_t *who)
{
    p.ler++;
    p.who = *who;
    strcpy(r->nota, "tudo certo");
    middle();
    return p.says;
}

static uint16_t on_formatar(CasaCartaoFormatarReturns *r, const devui_thing_who_t *who)
{
    p.formatar++;
    p.who = *who;
    r->livre = 0x01020304;
    middle();
    return p.says;
}

static uint16_t on_rede(const CasaRedeParams *a, const devui_thing_who_t *who)
{
    p.rede++;
    p.who = *who;
    strcpy(p.senha, a->senha);
    middle();
    return p.says;
}

static uint16_t on_set(const CasaState *novo, const devui_thing_who_t *who)
{
    p.set++;
    p.novo = *novo;
    p.who = *who;
    middle();
    return p.says;
}

static void on_changed(const CasaState *s)
{
    CHECK(s == &casa.state && depth == 0);
    p.changed++;
}

/* ---- the board ------------------------------------------------------------------------------------------------------------- */

static void program(void)
{
    memset(&casa, 0, sizeof casa);
    memset(&p, 0, sizeof p);
    memset(casa_queue, 0, sizeof casa_queue);
    memset(casa_later, 0, sizeof casa_later);
    memset(&casa_once, 0, sizeof casa_once);
    casa.state.temperatura = 23.5f;
    casa.on.portao_abrir = on_abrir;
    casa.on.ler = on_ler;
    casa.on.cartao_formatar = on_formatar;
    casa.on.rede = on_rede;
    CHECK(devui_conn_thing_init(&t, &casa_contract, &PORT, 9, 100, c->owner_gen) == DEVUI_OK);
}

static void loop(void)
{
    (void)devui_conn_thing_loop(&t);
    CHECK(depth == 0);
}

static void tick(uint32_t ms)
{
    f.now += ms;
    devui_conn_tick(c);
    CHECK(depth == 0);
}

/* After configure(): the program and the connection, up to the CONTRACT's answer. */
static void board(uint16_t per_s, uint8_t watch, uint8_t want)
{
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    program();
    devui_conn_contract_attach(c, &t.k);
    hello();
    hello_ack(per_s);
    loop();
    tick(20);
    if (per_s != 0) {
        CHECK(f.n == 1 && f.sent[0].type == DEVUI_T_CONTRACT);
        CHECK(f.sent[0].n > 4 && memcmp(f.sent[0].p + f.sent[0].n - 4u, "\x8E\x01\x00\x02", 4) == 0); /* CONTRACT_FORMAT (§6) */
        contract_down(DEVUI_CONTRACT_OK, watch, want);
        tick(20);
    }
    f.n = 0;
}

/* One operator's page, which has the whole state already, and time enough for nothing to be held by the 300 ms. */
static void page_open(void)
{
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    loop();
    tick(20);
    tick(400);
    tick(400);
    f.n = 0;
}

static void start(void)
{
    configure();
    board(20, 1, 1);
    page_open();
}

static const frame_t *last(void)
{
    return f.n > 0 ? &f.sent[f.n - 1] : &f.sent[0];
}

/* The last frame is the answer to `id`, and it is these bytes; the list is empty again. */
static bool answered(uint32_t id, const char *hex)
{
    char s[2 * 40 + 1];
    const frame_t *a = last();
    size_t i;
    bool ok = f.n > 0 && a->type == DEVUI_T_DATA && (a->flags & DEVUI_F_REPLY) != 0 && a->id == id && a->n <= 40;
    s[0] = 0;
    for (i = 0; ok && i < a->n; i++) {
        snprintf(s + 2 * i, 3, "%02x", a->p[i]);
    }
    if (!ok || strcmp(s, hex) != 0) {
        fprintf(stderr, "  answer to %u: %s, wanted %s (%d frames)\n", (unsigned)id, s, hex, f.n);
        ok = false;
    }
    f.n = 0;
    return ok;
}

/* The answer to a request of another schema: this one's version and mark. */
static const char *scheme(void)
{
    static char s[17];
    const uint8_t *h = casa_contract.contract.hash;
    snprintf(s, sizeof s, "e2030100%02x%02x%02x%02x", h[0], h[1], h[2], h[3]);
    return s;
}

static msg_t set_nome(const char *s)
{
    msg_t m = begin(DEVUI_SCHEMA_M_SET);
    m.b[m.n++] = 0x02;
    m.b[m.n++] = (uint8_t)strlen(s);
    memcpy(m.b + m.n, s, strlen(s));
    m.n += strlen(s);
    return m;
}

static uint32_t asks(uint16_t s, msg_t m)
{
    return ask(s, m.b, m.n);
}

static bool queue_clean(void)
{
    const uint8_t *q = (const uint8_t *)casa_queue;
    size_t i;
    for (i = t.used; i < sizeof casa_queue; i++) {
        if (q[i] != 0) {
            return false;
        }
    }
    return true;
}

/* ---- tests ------------------------------------------------------------------------------------------------------------------- */

/* A change: applied, published at once and only then answered. */
static void change(void)
{
    uint32_t id;
    start();
    id = asks(1, set_lampada(125));
    CHECK(f.n == 0 && f.wakes_program == 1 && casa.state.lampada.intensidade == 0);
    tick(20);
    CHECK(f.n == 0); /* it waits for the program */
    casa.on.changed = on_changed;
    loop();
    CHECK(casa.state.lampada.intensidade == 125 && p.changed == 1 && f.wakes_sdk == 1 && queue_clean());
    tick(20);
    CHECK(f.n == 2 && f.sent[0].type == DEVUI_T_PUBLISH && f.sent[0].p[0] == 0xD1); /* only what changed */
    CHECK(f.sent[0].n == 5 + 1 + 1 && f.sent[0].p[5] == 0x02 && f.sent[0].p[6] == 125);
    CHECK(answered(id, "e200") && t.used == 0 && queue_clean());
    CHECK(f.sent[1].flags == DEVUI_F_REPLY && f.sent[1].session == 1);
    tick(2000);
    tick(20);
    CHECK(f.n == 0); /* nothing more to say of it */

    /* the program's function sees the state as it would be, and refuses it */
    casa.on.set = on_set;
    p.says = 2;
    id = asks(1, set_lampada(7));
    loop();
    tick(20);
    CHECK(p.set == 1 && p.novo.lampada.intensidade == 7 && p.novo.temperatura == 23.5f && casa.state.lampada.intensidade == 125);
    CHECK(f.n == 1 && answered(id, "e20101") && p.changed == 1);
    p.says = DEVUI_THING_INVALID + 1;
    id = asks(1, set_lampada(7));
    loop();
    tick(20);
    CHECK(f.n == 1 && answered(id, "e20201"));
    p.says = DEVUI_THING_LATER; /* a change has no later: a refusal with no reason */
    id = asks(1, set_lampada(7));
    loop();
    tick(20);
    CHECK(f.n == 1 && answered(id, "e201ff"));
    p.says = 0;
    (void)asks(1, set_lampada(7));
    loop();
    CHECK(casa.state.lampada.intensidade == 7 && p.changed == 2);
    CHECK(p.who.from == DEVUI_SCHEMA_PEOPLE && p.who.role == DEVUI_SCHEMA_OPERATOR);
    CHECK_STREQ(p.who.who, "0a1b2c3d4e5f6071");

    /* with no REQUEST it is done all the same, and nobody is answered */
    tick(400);
    tick(400);
    f.n = 0;
    {
        const msg_t m = set_lampada(9);
        feed(DEVUI_T_DATA, 0, 1, cloud_id++, m.b, m.n);
    }
    loop();
    tick(20);
    CHECK(casa.state.lampada.intensidade == 9 && f.n == 1 && f.sent[0].type == DEVUI_T_PUBLISH);
    /* and one with TEXT is the program's */
    CHECK(f.app_data == 0);
    feed(DEVUI_T_DATA, DEVUI_F_TEXT | DEVUI_F_REQUEST, 1, cloud_id++, (const uint8_t *)"\xE0ola", 4);
    feed(DEVUI_T_DATA, 0, 1, cloud_id++, (const uint8_t *)"\xE2ola", 4);
    CHECK(f.app_data == 2);
}

/* 300 ms between two publications: what changed meanwhile goes in the second one, and the answers after it. */
static void together(void)
{
    uint32_t a, b, d;
    start();
    a = asks(1, set_lampada(1));
    loop();
    tick(20);
    CHECK(f.n == 2 && answered(a, "e200"));
    b = asks(1, set_lampada(2));
    loop();
    tick(20);
    CHECK(f.n == 0);
    d = asks(1, set_lampada(3));
    loop();
    tick(250);
    CHECK(f.n == 0 && t.used == 40);
    tick(20);
    tick(20);
    CHECK(f.n == 3 && f.sent[0].type == DEVUI_T_PUBLISH && f.sent[0].p[6] == 3 && f.sent[1].id == b && answered(d, "e200"));

    /* an action that changes nothing has nothing to wait for */
    p.says = 0;
    a = asks(1, abrir(5));
    loop();
    tick(1);
    CHECK(p.abrir == 1 && p.tempo == 5 && f.n == 1 && answered(a, "e200"));

    /* two requests in the same loop, one publication */
    tick(400);
    f.n = 0;
    a = asks(1, set_lampada(10));
    b = asks(1, abrir(6));
    loop();
    tick(1);
    CHECK(f.n == 3 && f.sent[0].type == DEVUI_T_PUBLISH && f.sent[1].id == a && answered(b, "e200"));
}

static uint16_t on_medir(const CasaPortaoAbrirParams *a, const devui_thing_who_t *who)
{
    casa.state.temperatura = 10.0f + (float)a->tempo;
    return on_abrir(a, who);
}

static void stored(void) /* the cloud confirms every sample */
{
    uint8_t v[13] = {DEVUI_HISTORY_STORED};
    devui_put_u32(v + 1, 9);
    devui_put_u32(v + 5, 1);
    devui_put_u32(v + 9, t.k.e.next - 1u);
    CHECK(devui_tlv_put(tl.b, sizeof tl.b, &tl.n, DEVUI_TLV_HISTORY_ACK, v, 13));
    say(DEVUI_T_PUBLISH_ACK);
}

/* The history's sample is of the same instant: one message for both, and the answer after it. */
static void with_sample(void)
{
    uint32_t id;
    int i;
    start();
    casa.on.portao_abrir = on_medir;
    for (i = 0; i < 600 && t.k.e.sample_due > f.now + 700; i++) {
        tick(100);
    }
    stored();
    f.n = 0;
    f.now = t.k.e.sample_due;
    casa.state.temperatura = 11.0f;
    id = asks(1, set_lampada(125));
    loop(); /* takes the sample, and then the change */
    tick(0);
    CHECK(f.n == 2 && f.sent[0].type == DEVUI_T_PUBLISH && f.sent[0].p[0] == 0xD3 && f.sent[0].n == 11 + 2 + 5 + 1);
    CHECK(devui_get_u16(f.sent[0].p + 11) == 110 && f.sent[0].p[17] == 0x02 && f.sent[0].p[18] == 125 && answered(id, "e200"));

    /* what the action changed is all in the sample: the message only says that nothing else did */
    for (i = 0; i < 600 && t.k.e.sample_due > f.now; i++) {
        tick(100);
    }
    stored();
    f.n = 0;
    f.now = t.k.e.sample_due - 1;
    id = asks(1, abrir(7));
    f.now++;
    casa.state.temperatura = 17.0f;
    loop();
    tick(0);
    CHECK(f.n == 2 && f.sent[0].p[0] == 0xD3 && f.sent[0].n == 11 + 2 + 4 && answered(id, "e200"));
    CHECK(devui_get_u16(f.sent[0].p + 11) == 170);

    /* it changed after the sample was taken: the sample goes, and the value of now after it, and only then the answer */
    for (i = 0; i < 600 && t.k.e.sample_due > f.now; i++) {
        tick(100);
    }
    stored();
    f.n = 0;
    f.now = t.k.e.sample_due;
    id = asks(1, abrir(9));
    loop();
    tick(0);
    CHECK(f.n == 1 && f.sent[0].p[0] == 0xD3 && devui_get_u16(f.sent[0].p + 11) == 170);
    tick(299);
    CHECK(f.n == 1);
    tick(1);
    CHECK(f.n == 3 && f.sent[1].p[0] == 0xD1 && f.sent[1].n == 5 + 1 + 2 && devui_get_u16(f.sent[1].p + 6) == 190 && answered(id, "e200"));
}

/* Somebody without the state gets it whole. */
static void whole(void)
{
    uint32_t id;
    start();
    session(2, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    contract_down(DEVUI_CONTRACT_OK, 0, 1); /* nobody watches, and then the one that does has not the state */
    contract_down(DEVUI_CONTRACT_OK, 1, 1);
    id = asks(2, set_lampada(50));
    loop();
    tick(1);
    CHECK(f.n == 2 && f.sent[0].type == DEVUI_T_PUBLISH && (f.sent[0].p[0] & DEVUI_CONTRACT_M_WHOLE) != 0 && answered(id, "e200"));
}

/* The state does not go: the answer waits for it for 1.5 s, and for room of its own as long. */
static void held(void)
{
    uint32_t id;
    int i;
    start();
    f.refuse_take = 1000;
    id = asks(1, set_lampada(77));
    loop();
    for (i = 0; i < 14; i++) {
        tick(100);
    }
    CHECK(f.n == 0 && t.used == 20);
    tick(100);
    CHECK(f.n == 1 && answered(id, "e200") && t.used == 0);
    f.refuse_take = 0;

    start();
    p.says = 0;
    f.replies_full = 3;
    id = asks(1, abrir(5));
    loop();
    tick(20);
    tick(20);
    tick(20);
    CHECK(f.n == 0);
    tick(20);
    CHECK(f.n == 1 && answered(id, "e200"));
    f.replies_full = 1000;
    (void)asks(1, abrir(5));
    loop();
    tick(1400);
    CHECK(t.used == 20);
    tick(100);
    CHECK(f.n == 0 && t.used == 0); /* lost, as a timeout */
    f.replies_full = 0;

    /* a cloud of before the contract: the state in a DATA, and the same order */
    configure();
    board(0, 0, 2);
    page_open();
    id = asks(1, set_lampada(3));
    loop();
    tick(20);
    CHECK(f.n == 2 && f.sent[0].type == DEVUI_T_DATA && f.sent[0].p[0] == 0xD1 && f.sent[0].session == 0 && answered(id, "e200"));
}

/* What is refused before the program, in the order of §4.1. */
static void refused(void)
{
    msg_t m;
    uint32_t id;
    start();
    m = abrir(500);
    m.b[1] ^= 1;
    m.n--; /* of another schema, and too short: the first is the one said */
    id = asks(1, m);
    CHECK(f.n == 1 && answered(id, scheme()));
    m = abrir(500);
    m.n--;
    CHECK(answered(asks(1, m), "e202ff"));
    CHECK(answered(asks(1, action(CASA_AVISAR)), "e204")); /* only to the front */
    CHECK(answered(asks(1, action(99)), "e204"));
    CHECK(answered(asks(1, formatar(1, 1)), "e206")); /* the owner's, and then the boot is not looked at */
    CHECK(answered(asks(1, set_nome("ana")), "e206"));
    CHECK(answered(asks(1, abrir(500)), "e20200"));
    CHECK(answered(asks(1, set_lampada(201)), "e20200"));
    CHECK(f.wakes_program == 0 && t.used == 0);
    session(3, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_API);
    CHECK(answered(asks(3, set_nome("ana")), "e206")); /* only people */
    CHECK(answered(asks(3, rede("x")), "e206"));
    session(4, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_DEVICE);
    CHECK(answered(asks(4, abrir(5)), "e206")); /* another device's: out of this version */
    session_end(3);
    session_end(4);
    session(5, 9, DEVUI_SESSION_KIND_BROWSER);
    CHECK(answered(asks(5, abrir(5)), "e206")); /* a role that nobody knows */
    session(6, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_BROWSER);
    f.n = 0;
    (void)asks(6, set_nome("ana"));
    loop();
    CHECK(strcmp(casa.state.nome, "ana") == 0);
    tick(400);
    f.n = 0;

    /* 7: no function */
    id = asks(1, action(CASA_SEM_FUNCAO));
    CHECK(f.n == 0);
    loop();
    tick(20);
    CHECK(f.n == 1 && answered(id, "e208"));
    casa.on.cartao_formatar = NULL;
    id = asks(6, formatar(1, 9));
    loop();
    tick(20);
    CHECK(f.n == 1 && answered(id, "e208") && casa_once->count == 0); /* to repeat it may work */
    casa.on.cartao_formatar = on_formatar;
    id = asks(6, formatar(1, 9));
    loop();
    tick(20);
    CHECK(p.formatar == 1 && answered(id, "e20004030201"));
    /* of one that only reads, the refusals too leave nothing in the record of the activity */
    m = action(CASA_LER);
    m.n++;
    (void)asks(1, m);
    CHECK(f.n == 1 && f.sent[0].flags == (DEVUI_F_REPLY | DEVUI_F_READ_ONLY) && f.sent[0].p[1] == DEVUI_SCHEMA_INVALID);
    f.n = 0;
    casa.on.ler = NULL;
    (void)asks(1, action(CASA_LER));
    loop();
    tick(20);
    CHECK(f.n == 1 && f.sent[0].flags == (DEVUI_F_REPLY | DEVUI_F_READ_ONLY) && f.sent[0].p[1] == DEVUI_SCHEMA_NO_HANDLER);
    f.n = 0;
    /* the program's reasons */
    p.says = CASA_PORTAO_ABRIR_TRAVADO;
    id = asks(1, abrir(5));
    loop();
    tick(20);
    CHECK(answered(id, "e20101"));
}

/* 6: the queue is full, to the byte; and what leaves it leaves nothing behind. */
static void full(void)
{
    const msg_t m = rede("senha-de-20-caracter");
    uint32_t id;
    int i;
    start();
    CHECK(m.n == 27);
    for (i = 0; i < 5; i++) { /* 5 x 47 of 256, and 21 are left: a head and one byte */
        (void)asks(1, m);
    }
    CHECK(f.n == 0 && t.used == 235);
    id = asks(1, abrir(5));
    CHECK(f.n == 1 && answered(id, "e205") && t.used == 235);
    CHECK(memchr(casa_queue, 'h', sizeof casa_queue) != NULL);
    p.says = 0;
    loop();
    CHECK(p.rede == 5 && strcmp(p.senha, "senha-de-20-caracter") == 0);
    CHECK(t.used == 100 && queue_clean() && memchr(casa_queue, 'h', sizeof casa_queue) == NULL);
    tick(20);
    CHECK(f.n == 5 && t.used == 0 && queue_clean());

    /* more than 8 wait for the next loop */
    casa.on.rede = NULL;
    for (i = 0; i < 9; i++) {
        (void)asks(1, abrir(5));
    }
    CHECK(t.used == 9 * 28);
    p.abrir = 0;
    CHECK(devui_conn_thing_loop(&t) && p.abrir == 8 && devui_conn_thing_waiting(&t));
    CHECK(devui_conn_thing_loop(&t) && p.abrir == 9 && !devui_conn_thing_waiting(&t));
    CHECK(!devui_conn_thing_loop(&t)); /* it served none */
    tick(20);
    CHECK(t.used == 0);

    /* one that no queue would take */
    {
        uint8_t big[900];
        msg_t r = rede("");
        memset(big, 'x', sizeof big);
        memcpy(big, r.b, r.n);
        f.n = 0;
        id = ask(1, big, sizeof big);
        CHECK(answered(id, "e202ff"));
    }
}

/* A request leaves nothing where it came, whatever became of it, and the port is told; what is not one stays as it was. */
static void wiped(void)
{
    const msg_t m = rede("senha-de-20-caracter");
    msg_t bad = m;
    int before;
    start();
    before = wipes;
    (void)asks(1, m);
    CHECK(f.left == 0 && wipes == before + 1 && t.used != 0);
    bad.n--;
    (void)asks(1, bad); /* refused at once: the same */
    CHECK(f.left == 0 && wipes == before + 2);
    session(2, DEVUI_SCHEMA_READER, DEVUI_SESSION_KIND_BROWSER);
    (void)asks(2, m); /* forbidden, with an ERROR */
    CHECK(f.left == 0 && wipes == before + 3);
    feed(DEVUI_T_DATA, 0, 1, cloud_id++, (const uint8_t *)"\xE2ola", 4);
    CHECK(f.left == 4);
    feed(DEVUI_T_DATA, DEVUI_F_TEXT, 1, cloud_id++, m.b, m.n);
    CHECK(f.left > 20 && wipes == before + 3 && f.app_data == 2);
#if DEVUI_RX_SECRETS
    { /* in pieces: each one, and the whole of them */
        const uint32_t id = cloud_id++;
        size_t at;
        p.rede = 0;
        for (at = 0; at < m.n; at += 9) {
            const size_t n = m.n - at < 9 ? m.n - at : 9;
            feed(DEVUI_T_DATA, (uint8_t)(DEVUI_F_REQUEST | (at + n < m.n ? DEVUI_F_MORE : 0)), 1, id, m.b + at, n);
            CHECK(f.left == 0);
        }
        CHECK(wipes == before + 4);
        loop();
        CHECK(p.rede == 2 && strcmp(p.senha, "senha-de-20-caracter") == 0);
        feed(DEVUI_T_DATA, DEVUI_F_MORE, 1, cloud_id++, (const uint8_t *)"ola", 3);
        CHECK(f.left == 3);
        session_end(1);
    }
#endif
}

/* The deadline is counted from the arrival. */
static void expired(void)
{
    uint32_t a, b;
    start();
    p.says = 0;
    a = asks(1, rede("x")); /* 2 s */
    b = asks(1, set_lampada(4)); /* 10 s */
    f.now += 1999;
    loop();
    CHECK(p.rede == 1 && casa.state.lampada.intensidade == 4);
    tick(1);
    f.n = 0;
    a = asks(1, rede("x"));
    b = asks(1, set_lampada(5));
    f.now += 2000;
    loop();
    tick(1);
    CHECK(p.rede == 1 && casa.state.lampada.intensidade == 5 && f.sent[1].id == a && f.sent[1].p[1] == DEVUI_SCHEMA_EXPIRED);
    CHECK(answered(b, "e200"));
    b = asks(1, set_lampada(6));
    f.now += 10000;
    loop();
    CHECK(casa.state.lampada.intensidade == 5 && t.used == 20);
    f.n = 0;
    tick(1);
    CHECK(answered(b, "e207"));
    /* and the identifier of one with `once` is forgotten: it never ran */
    session(6, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_API);
    f.n = 0;
    a = asks(6, formatar(1, 9));
    CHECK(casa_once->count == 1);
    f.now += 600000;
    loop();
    CHECK(casa_once->count == 0 && p.formatar == 0);
}

static void close_1(void)
{
    session_end(1);
}

static void drop(void)
{
    devui_conn_on_closed(c, 0);
}

/* The session or the connection ends: with the request in the queue, and in the middle of the function. */
static void gone(void)
{
    uint32_t id;
    start();
    p.says = 0;
    (void)asks(1, set_lampada(9));
    session_end(1);
    CHECK(t.used == 0 && queue_clean());
    loop();
    tick(400);
    CHECK(casa.state.lampada.intensidade == 0);

    /* the API's stays: the cloud closes it as soon as an action of a long timeout is delivered */
    session(3, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_API);
    (void)asks(3, abrir(5));
    session_end(3);
    CHECK(t.used == 28);
    loop();
    CHECK(p.abrir == 1 && p.who.from == DEVUI_SCHEMA_API && p.who.role == DEVUI_SCHEMA_OWNER && p.who.who[0] == 0);
    f.n = 0;
    tick(20);
    CHECK(f.n == 0 && t.used == 0); /* and the answer has nobody to go to */

    /* the firmware closes it, which tells no event */
    session(7, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    (void)asks(7, abrir(5));
    CHECK(devui_conn_session_close(c, 7, 0) == DEVUI_OK && t.used == 0);

    /* during the function: it is done, and not answered */
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    tick(400);
    f.n = 0;
    p.inside = close_1;
    (void)asks(1, abrir(5));
    loop();
    tick(20);
    CHECK(p.abrir == 2 && f.n == 0 && t.used == 0);

    /* the connection: every session's, the API's too */
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    session(3, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_API);
    (void)asks(1, set_lampada(9));
    (void)asks(3, formatar(1, 9));
    CHECK(casa_once->count == 1);
    drop();
    CHECK(t.used == 0 && queue_clean() && casa_once->count == 0);
    hello();
    hello_ack(20);
    loop();
    CHECK(casa.state.lampada.intensidade == 0 && p.formatar == 0);

    /* and in the middle of the function: `on.set` was heard, and its yes counts; the answer would be of another connection */
    casa.on.set = on_set;
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    p.inside = drop;
    id = asks(1, set_lampada(33));
    loop();
    CHECK(casa.state.lampada.intensidade == 33 && t.used == 0);
    hello();
    hello_ack(20);
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER); /* the same number, another person */
    tick(2000);
    for (int i = 0; i < f.n; i++) {
        CHECK(f.sent[i].id != id || (f.sent[i].flags & DEVUI_F_REPLY) == 0);
    }
    /* answered, and the connection ends before the answer left */
    f.refuse_take = 1000;
    id = asks(1, set_lampada(34));
    loop();
    CHECK(t.used == 20);
    drop();
    tick(10);
    CHECK(t.used == 0);
}

static void more_come(void)
{
    /* a delay() in the function, on a chip of one thread: the SDK runs under it, and the queue moves */
    session_end(1);
    (void)asks(2, set_lampada(88));
    tick(50);
    loop(); /* thing.loop() inside a function: nothing */
    CHECK(casa.state.lampada.intensidade == 0);
}

static void yields(void)
{
    uint32_t id;
    start();
    session(2, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    tick(400);
    tick(400);
    f.n = 0;
    p.says = 0;
    casa.on.rede = on_rede;
    (void)asks(1, abrir(1)); /* before it in the queue, and gone from there when the function comes back */
    p.inside = more_come;
    id = asks(2, rede("ab"));
    CHECK(t.used == 28 + 29);
    casa.on.portao_abrir = on_abrir;
    loop();
    CHECK(p.abrir == 1 && p.rede == 1 && strcmp(p.senha, "ab") == 0 && casa.state.lampada.intensidade == 88);
    tick(20);
    CHECK(t.used == 0 && f.n >= 3);
    (void)id;
}

static void later(void)
{
    const CasaCartaoFormatarReturns r = {1200};
    uint32_t a, b;
    start();
    CHECK(!devui_conn_thing_done(&t, CASA_PORTAO_ABRIR, 0, NULL)); /* nothing waits */
    CHECK(!devui_conn_thing_done(&t, CASA_AVISAR, 0, NULL) && !devui_conn_thing_done(&t, 200, 0, NULL));
    p.says = DEVUI_THING_LATER;
    a = asks(1, abrir(5));
    b = asks(1, abrir(6)); /* came before the first one said "later" */
    loop();
    CHECK(p.abrir == 1);
    tick(20);
    CHECK(f.n == 1 && answered(b, "e205") && t.used == 0);
    CHECK(answered(asks(1, abrir(7)), "e205")); /* at once */
    p.says = 0;
    casa.state.portao.aberto = true;
    f.now += 60000; /* long after its deadline: whoever asked has given up, and only the done frees it */
    CHECK(answered(asks(1, abrir(7)), "e205"));
    CHECK(devui_conn_thing_done(&t, CASA_PORTAO_ABRIR, CASA_PORTAO_ABRIR_SEM_ENERGIA, NULL));
    CHECK(!devui_conn_thing_done(&t, CASA_PORTAO_ABRIR, 0, NULL));
    loop();
    tick(20);
    CHECK(f.n == 2 && f.sent[0].type == DEVUI_T_PUBLISH && answered(a, "e20100")); /* the state first, here too */
    a = asks(1, abrir(8));
    loop();
    tick(20);
    CHECK(p.abrir == 2 && answered(a, "e200"));

    /* with `once` and with what it returns */
    session(6, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_BROWSER);
    tick(400);
    f.n = 0;
    p.says = DEVUI_THING_LATER;
    a = asks(6, formatar(1, 9));
    CHECK(answered(asks(6, formatar(1, 9)), "e209"));
    loop();
    tick(20);
    CHECK(f.n == 0 && p.formatar == 1);
    CHECK(answered(asks(6, formatar(1, 9)), "e209"));
    CHECK(answered(asks(6, formatar(2, 9)), "e205") && casa_once->count == 1);
    CHECK(devui_conn_thing_done(&t, CASA_CARTAO_FORMATAR, 0, &r));
    CHECK(answered(asks(6, formatar(1, 9)), "e20b"));
    loop();
    tick(20);
    CHECK(answered(a, "e200b0040000"));
    /* a refusal with no reason, and one kept for who repeats it */
    a = asks(6, formatar(3, 9));
    loop();
    CHECK(devui_conn_thing_done(&t, CASA_CARTAO_FORMATAR, 0xFFFF, NULL));
    loop();
    tick(20);
    CHECK(answered(a, "e201ff") && answered(asks(6, formatar(3, 9)), "e201ff"));
    /* the connection ended meanwhile: the done has where to go, and nobody hears of it */
    a = asks(6, formatar(4, 9));
    loop();
    drop();
    hello();
    hello_ack(20);
    CHECK(devui_conn_thing_done(&t, CASA_CARTAO_FORMATAR, 0, &r) && t.used == 0);
    loop();
    tick(20);
    for (int i = 0; i < f.n; i++) {
        CHECK((f.sent[i].flags & DEVUI_F_REPLY) == 0);
    }
    CHECK(t.used == 0 && casa_later[2].state == 0);
    session(6, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_BROWSER);
    f.n = 0;
    CHECK(answered(asks(6, formatar(4, 9)), "e20b")); /* the same boot: it knows */

    /* no room in the queue for the answer: at a later loop */
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    tick(400);
    f.n = 0;
    a = asks(6, formatar(5, 9));
    loop();
    for (int i = 0; i < 5; i++) {
        (void)asks(1, rede("senha-de-20-caracter"));
    }
    f.now += 5000; /* they expire, and their heads stay */
    f.replies_full = 1000;
    CHECK(devui_conn_thing_done(&t, CASA_CARTAO_FORMATAR, 0, &r));
    f.replies_full = 0;
    loop();
    loop();
    tick(20);
    CHECK(f.sent[f.n - 1].id == a && f.sent[f.n - 1].n == 6);
}

/* One that came with no REQUEST: what it returns has nobody to go to, and nothing of it is kept. */
static void later_unasked(void)
{
    const CasaCartaoFormatarReturns r = {1200};
    const msg_t m = formatar(1, 9);
    start();
    session(6, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_BROWSER);
    tick(400);
    f.n = 0;
    p.says = DEVUI_THING_LATER;
    feed(DEVUI_T_DATA, 0, 6, cloud_id++, m.b, m.n);
    loop();
    CHECK(p.formatar == 1 && devui_conn_thing_done(&t, CASA_CARTAO_FORMATAR, 0, &r));
    CHECK(casa_later[2].reply == NULL);
    loop();
    tick(20);
    CHECK(f.n == 0 && t.used == 0 && casa_later[2].state == 0);
    CHECK(answered(asks(6, formatar(1, 9)), "e20b"));
}

/* The program's loop runs while the SDK hands an answer over, and one that is before it in the queue becomes ready there: the
 * one that leaves is the one that went, and each is answered once. */
static void overtaken(void)
{
    const CasaCartaoFormatarReturns r = {1200};
    uint32_t a, ids[9];
    int i, k, n[10] = {0};
    start();
    session(6, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_BROWSER);
    tick(400);
    f.n = 0;
    p.says = DEVUI_THING_LATER;
    a = asks(6, formatar(1, 9));
    loop();
    p.says = 1; /* with nothing to return, their answers leave room in the queue */
    for (i = 0; i < 9; i++) { /* one more than a loop takes: it waits before the answer that was left for later */
        ids[i] = asks(1, action(CASA_LER));
    }
    CHECK(devui_conn_thing_done(&t, CASA_CARTAO_FORMATAR, 0, &r));
    loop();
    CHECK(p.ler == 8 && devui_conn_thing_waiting(&t));
    at_reply = a;
    for (i = 0; i < 10; i++) { /* the quota of a second lets them go little by little */
        tick(130);
    }
    at_reply = 0;
    CHECK(p.ler == 9);
    for (i = 0; i < f.n; i++) {
        if ((f.sent[i].flags & DEVUI_F_REPLY) != 0) {
            for (k = 0; k < 9 && ids[k] != f.sent[i].id; k++) {
            }
            CHECK(k < 9 || f.sent[i].id == a);
            n[k]++;
        }
    }
    for (k = 0; k < 10; k++) {
        CHECK(n[k] == 1);
    }
    CHECK(t.used == 0 && queue_clean());
}

static void once(void)
{
    uint32_t id;
    int i;
    start();
    session(6, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_API);
    f.n = 0;
    CHECK(answered(asks(6, formatar(1, 1234)), "e20a09000000")); /* of another boot: this one is 9 */
    id = asks(6, formatar(1, 0xB0071D00u)); /* the cloud knows the BOOT_ID */
    CHECK(answered(asks(6, formatar(1, 9)), "e209"));
    loop();
    tick(20);
    CHECK(p.formatar == 1 && answered(id, "e20004030201"));
    CHECK(answered(asks(6, formatar(1, 9)), "e20b") && p.formatar == 1);
    p.says = 1;
    id = asks(6, formatar(2, 9));
    loop();
    tick(20);
    CHECK(answered(id, "e20100") && answered(asks(6, formatar(2, 9)), "e20100") && p.formatar == 2);
    p.says = 0;
    for (i = 3; i < 40; i++) {
        (void)asks(6, formatar((uint8_t)i, 9));
        loop();
        tick(20);
        f.n = 0;
    }
    CHECK(p.formatar == 39 && casa_once->count == DEVUI_SCHEMA_ONCE_MAX);
    CHECK(answered(asks(6, formatar(39, 9)), "e20b") && answered(asks(6, formatar(24, 9)), "e20b"));
    id = asks(6, formatar(1, 9)); /* forgotten: the oldest */
    CHECK(f.n == 0);
    loop();
    CHECK(p.formatar == 40);
    tick(20);
}

/* A reader sends only because the schema says so: only what the schema lets one send. */
static void reader(void)
{
    static const uint8_t WANT = DEVUI_CONTRACT_WANT;
    uint32_t id;
    msg_t m;
    configure();
    board(20, 1, 1);
    CHECK((c->cfg.options & 1u) != 0 && cfg.options == 0);
    session(2, DEVUI_SCHEMA_READER, DEVUI_SESSION_KIND_BROWSER);
    tick(20);
    f.n = 0;
    id = asks(2, action(CASA_LER));
    loop();
    tick(20);
    CHECK(p.ler == 1 && p.who.role == DEVUI_SCHEMA_READER && f.n == 1 && f.sent[0].flags == (DEVUI_F_REPLY | DEVUI_F_READ_ONLY));
    CHECK(answered(id, "e2000a007475646f20636572746f"));
#define REFUSED_4405(what)                                                                                              \
    do {                                                                                                                \
        id = what;                                                                                                      \
        CHECK(f.n == 1 && f.sent[0].type == DEVUI_T_ERROR && f.sent[0].session == 2 && f.sent[0].id == id &&              \
              f.sent[0].p[3] == (DEVUI_CODE_FORBIDDEN & 0xFFu) && f.sent[0].p[4] == DEVUI_CODE_FORBIDDEN >> 8);           \
        f.n = 0;                                                                                                        \
    } while (0)
    REFUSED_4405(asks(2, abrir(5)));
    REFUSED_4405(asks(2, set_lampada(5)));
    REFUSED_4405(asks(2, action(99)));
    REFUSED_4405(ask(2, (const uint8_t *)"ola", 3));
    REFUSED_4405(ask(2, &WANT, 1));
    id = cloud_id;
    feed(DEVUI_T_DATA, DEVUI_F_TEXT, 2, cloud_id++, (const uint8_t *)"{}", 2);
    CHECK(f.n == 1 && f.sent[0].type == DEVUI_T_ERROR && f.sent[0].id == id && f.app_data == 0);
    f.n = 0;
    m = action(CASA_LER);
    m.b[3] ^= 1; /* a page of another version: it is told which one this board has */
    CHECK(answered(asks(2, m), scheme()));
    /* the others are not looked at */
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    feed(DEVUI_T_DATA, DEVUI_F_TEXT, 1, cloud_id++, (const uint8_t *)"{}", 2);
    CHECK(f.app_data == 1);
    /* the same after another connection of the same start */
    drop();
    hello();
    hello_ack(20);
    session(2, DEVUI_SCHEMA_READER, DEVUI_SESSION_KIND_BROWSER);
    f.n = 0;
    REFUSED_4405(asks(2, abrir(5)));

    /* the program wants what the readers send: it gets it, and the schema's requests are judged as any other */
    configure();
    cfg.options = 1;
    board(20, 1, 1);
    session(2, DEVUI_SCHEMA_READER, DEVUI_SESSION_KIND_BROWSER);
    f.n = 0;
    (void)ask(2, (const uint8_t *)"ola", 3);
    CHECK(f.app_data == 1 && f.n == 0);
    CHECK(answered(asks(2, abrir(5)), "e206"));
}

/* The actions of the board to the pages. */
static void emits(void)
{
    const CasaPortaoAbrirParams five = {5};
    static CasaAvisarParams text;
    uint8_t open[] = {0xE3, 0, 0, 0, 0, 1, 5, 0};
    memcpy(open + 1, casa_contract.contract.hash, 4);
    configure();
    board(20, 0, 0);
    CHECK(!devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five) && f.n == 0); /* the cloud said nobody gets it */
    session(1, DEVUI_SCHEMA_READER, DEVUI_SESSION_KIND_BROWSER);
    f.n = 0;
    CHECK(!devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five) && f.n == 0); /* and it knows better than the pages */
    contract_down(DEVUI_CONTRACT_OK, 0, 2);
    CHECK(!devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five)); /* only what changed comes: the last one holds */
    contract_down(DEVUI_CONTRACT_OK, 0, 1);
    f.n = 0;
    CHECK(devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five));
    CHECK(f.n == 1 && f.sent[0].type == DEVUI_T_DATA && f.sent[0].flags == 0 && f.sent[0].session == 0 &&
          f.sent[0].n == sizeof open && memcmp(f.sent[0].p, open, sizeof open) == 0);
    f.n = 0;
    CHECK(!devui_conn_thing_emit(&t, CASA_REDE, &five) && !devui_conn_thing_emit(&t, 99, NULL) && f.n == 0); /* not theirs */
    memset(text.texto, 'a', 300); /* longer than what goes on the stack */
    CHECK(devui_conn_thing_emit(&t, CASA_AVISAR, &text) && f.n == 1 && f.sent[0].n == 6 + 2 + 300 && f.sent[0].p[6] == 0x2C);
    drop();
    CHECK(!devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five));
    /* a cloud that does not know of it: if there is a page open, not the API's */
    hello();
    hello_ack(20);
    session(3, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_API);
    CHECK(!devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five));
    session(1, DEVUI_SCHEMA_READER, DEVUI_SESSION_KIND_BROWSER);
    f.n = 0;
    CHECK(devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five) && f.n == 1);
}

static int lines_of(const char *what)
{
    const char *at = f.log;
    int n = 0;
    while ((at = strstr(at, what)) != NULL) {
        at++;
        n++;
    }
    return n;
}

/* What the cloud takes of the messages of a second, with its two seconds of burst (devui-1.md, §8). */
static struct {
    double tokens;
    uint64_t at;
    int over;
} gw;
static void gateway(void)
{
    int i;
    for (i = 0; i < f.n; i++) {
        if (f.msgs != 0 && f.sent[i].type == DEVUI_T_DATA) {
            gw.tokens += (double)(f.now - gw.at) * f.msgs / 1000.0;
            gw.tokens = gw.tokens < 2.0 * f.msgs ? gw.tokens : 2.0 * f.msgs;
            gw.at = f.now;
            gw.over += gw.tokens < 1.0;
            gw.tokens -= 1.0;
        }
    }
}

/* The loop of who never sleeps, a turn a millisecond for ten seconds: an action to the front at each one, or a state that is
 * never the same, or both; at each 300 ms another action, and at each 700 ms a request. None of them silences the others, nor the
 * history, whatever the quota, and with the state in a PUBLISH or in a DATA. */
static void flood(uint16_t per_s, uint16_t msgs, bool actions, bool state)
{
    static const CasaPortaoAbrirParams five = {5};
    CasaAvisarParams fire;
    int same = 0, other = 0, others = 0, states = 0, blocks = 0, answers = 0, went = 0, i, j;
    uint32_t id = 0;
    uint64_t asked = 0, worst = 0, last_state;
    memset(&fire, 0, sizeof fire);
    strcpy(fire.texto, "fogo");
    configure();
    f.msgs = msgs;
    board(per_s, 1, per_s != 0 ? 1 : 2);
    page_open();
    memset(&gw, 0, sizeof gw);
    gw.tokens = 2.0 * msgs;
    gw.at = last_state = f.now;
    t.k.e.sample_due = f.now + 5000; /* the program's own time of the history, brought near */
    for (i = 0; i < 10000; i++) {
        f.n = 0;
        if (actions) {
            went += devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five);
        }
        if (state) {
            casa.state.temperatura = (float)(i % 1000) / 10.0f;
        }
        if (i % 300 == 150) {
            others++;
            CHECK(devui_conn_thing_emit(&t, CASA_AVISAR, &fire)); /* the one that matters always goes */
        }
        if (i % 700 == 100) {
            CHECK(id == 0);
            id = asks(1, set_lampada((uint8_t)(1 + i / 700)));
            asked = f.now;
        }
        loop();
        tick(1);
        gateway();
        for (j = 0; j < f.n; j++) {
            const frame_t *s = &f.sent[j];
            if (s->type == DEVUI_T_DATA && (s->flags & DEVUI_F_REPLY) != 0) {
                CHECK(s->id == id && s->p[1] == 0);
                worst = f.now - asked > worst ? f.now - asked : worst;
                answers++;
                id = 0;
            } else if (s->type == DEVUI_T_DATA && s->p[0] == DEVUI_SCHEMA_M_EMIT) {
                same += s->p[5] == CASA_PORTAO_ABRIR;
                other += s->p[5] == CASA_AVISAR;
            } else {
                blocks += (s->p[0] & (DEVUI_CONTRACT_M_BLOCK | DEVUI_CONTRACT_M_SAMPLE)) != 0;
                states += (s->p[0] & DEVUI_CONTRACT_M_SCREEN) != 0;
                last_state = f.now;
            }
        }
        credit(0);
    }
    CHECK(gw.over == 0); /* and the gateway never refuses one (4429) */
    CHECK(other == others);
    CHECK(answers == 15 && worst <= 310); /* the 300 ms between two messages of the screen */
    CHECK(states >= 14 && f.now - last_state < 2500);
    CHECK(per_s == 0 || blocks > 0);
    CHECK(same == went && (!actions || (same >= 12 && same <= 10 + 50)));
    CHECK(lines_of("avisos demais") == (actions ? 1 : 0));
    CHECK(!actions || strstr(f.log, "a de número 2\n") != NULL);
}

/* The pace itself, and what the program is told. */
static void pace(void)
{
    static const CasaPortaoAbrirParams five = {5};
    CasaAvisarParams fire;
    int i, k, n;
    memset(&fire, 0, sizeof fire);
    start();
    for (k = 0; k < 2; k++) { /* ten at once, and after two quiet seconds ten more */
        for (i = 0; i < 10; i++) {
            CHECK(devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five));
        }
        CHECK(!devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five));
        credit(0);
        tick(2000);
    }
    CHECK(lines_of("avisos demais") == 1);
    /* five a second for as long as it is */
    for (i = 0; i < 100; i++) {
        CHECK(devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five));
        credit(0);
        tick(200);
    }
    /* a program in a loop for ten minutes: one line in each */
    n = lines_of("avisos demais");
    for (i = 0; i < 6000; i++) {
        (void)devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five);
        f.n = 0;
        credit(0);
        tick(100);
    }
    CHECK(lines_of("avisos demais") - n >= 10 && lines_of("avisos demais") - n <= 11);
    /* quiet for so long that the clock's low half is past what was paid by more than its half, and then round */
    for (i = 0; i < 3; i++) {
        f.now += 0x80000000u - 5000u;
        CHECK(devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five) || c->state != DEVUI_CONN_READY);
    }
    /* few messages, and few bytes: half of what the cloud takes */
    configure();
    f.msgs = 2;
    board(20, 1, 1);
    page_open();
    for (n = 0, i = 0; i < 200; i++) {
        n += devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five);
        credit(0);
        tick(100);
    }
    CHECK(n >= 19 && n <= 23);
    configure();
    f.bytes = 1000;
    board(20, 1, 1);
    page_open();
    memset(fire.texto, 'a', 292); /* 300 B in all */
    for (n = 0, i = 0; i < 300; i++) {
        n += devui_conn_thing_emit(&t, CASA_AVISAR, &fire);
        credit(0);
        tick(100);
    }
    CHECK(n >= 49 && n <= 54);
    /* the queue: the state has the half of it */
    CHECK(devui_conn_thing_fits(0, DEVUI_CONN_TXQ) && devui_conn_thing_fits(1, DEVUI_CONN_TXQ / 2u - 1u) &&
          !devui_conn_thing_fits(1, DEVUI_CONN_TXQ / 2u));
}

/* A program that changes the state while the message of the one before is on its way: the answer waits for that message, which
 * has what the request changed, and not for one with nothing left to change. */
static void run_meanwhile(void)
{
    casa.state.temperatura += 1.0f;
    loop();
    f.on_send = run_meanwhile;
}
static void restless(void)
{
    uint32_t id;
    start();
    id = asks(1, set_lampada(125));
    f.on_send = run_meanwhile;
    loop();
    tick(1);
    CHECK(f.n == 2 && f.sent[0].type == DEVUI_T_PUBLISH && f.sent[0].p[f.sent[0].n - 1u] == 125 && answered(id, "e200"));
    f.on_send = NULL;
}

/* What to do when the product does not have this schema, with the commands of a schema. */
static void unknown(void)
{
    configure();
    board(20, 1, 1);
    CHECK(strstr(f.log, "esquema:") == NULL);
    contract_down(DEVUI_CONTRACT_UNKNOWN, 1, 1);
    contract_down(DEVUI_CONTRACT_UNKNOWN, 1, 1);
    CHECK(lines_of("devui schema push") == 1 && lines_of("portal") == 1 && strstr(f.log, "contract push") == NULL);
    contract_down(DEVUI_CONTRACT_MISMATCH, 1, 1);
    CHECK(lines_of("devui schema next") == 1);
    contract_down(DEVUI_CONTRACT_NO_PRODUCT, 1, 1);
    CHECK(lines_of("sem produto") == 1);
}

#if !defined(DEVUI_PROFILE_8266) || !DEVUI_PROFILE_8266
/* The pages the board itself serves: operators, people, with sessions of their own, the cloud out or not. */
static void local_pages(void)
{
    const uint16_t tab = DEVUI_SESSION_LOCAL_MIN + 3u;
    const CasaPortaoAbrirParams five = {5};
    msg_t m;
    configure();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    program();
    devui_conn_contract_attach(c, &t.k);
    CHECK(!devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five));
    devui_conn_contract_local(c, true);
    devui_conn_contract_local_session(c, tab, true, USER);
    loop();
    tick(20);
    CHECK(f.locals == 1 && f.local[0].flags == DEVUI_F_STATE);
    tick(400);
    f.locals = 0;
    m = set_lampada(12);
    CHECK(devui_conn_contract_local_request(c, tab, 77, DEVUI_F_REQUEST, 0x80000005u, m.b, m.n));
    loop();
    tick(20);
    CHECK(casa.state.lampada.intensidade == 12 && f.locals == 2 && f.local[0].p[0] == 0xD1 && f.local[1].id == 77 &&
          f.local[1].session == tab && f.local[1].n == 2 && f.local[1].p[1] == 0);
    f.locals = 0;
    m = formatar(1, 9);
    CHECK(devui_conn_contract_local_request(c, tab, 78, DEVUI_F_REQUEST, 0x80000005u, m.b, m.n));
    CHECK(f.locals == 1 && f.local[0].p[1] == DEVUI_SCHEMA_FORBIDDEN); /* the owner's */
    CHECK(!devui_conn_contract_local_request(c, tab, 79, DEVUI_F_REQUEST, 0x80000005u, (const uint8_t *)"ola", 3));
    f.locals = 0;
    CHECK(devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five) && f.locals == 1 && f.local[0].p[0] == 0xE3);
    /* the cloud comes and goes, and its end is not the tab's */
    m = abrir(5);
    CHECK(devui_conn_contract_local_request(c, tab, 80, DEVUI_F_REQUEST, 0x80000005u, m.b, m.n));
    hello();
    hello_ack(20);
    contract_down(DEVUI_CONTRACT_OK, 0, 0);
    drop();
    CHECK(t.used == 28);
    f.n = f.locals = 0;
    contract_down(DEVUI_CONTRACT_OK, 0, 0);
    CHECK(devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five) && f.locals == 1 && f.n == 0); /* only here */
    p.says = 0;
    loop();
    CHECK(p.abrir == 1);
    CHECK_STREQ(p.who.who, "0a1b2c3d4e5f6071");
    tick(20);
    CHECK(f.local[f.locals - 1].id == 80 && t.used == 0);
    CHECK(m.b[0] == 0); /* zeroed there, as the cloud's */
    m = abrir(5);
    CHECK(devui_conn_contract_local_request(c, tab, 81, DEVUI_F_REQUEST, 0x80000005u, m.b, m.n) && t.used == 28);
    devui_conn_contract_local(c, false);
    devui_conn_contract_local_session(c, tab, false, NULL);
    CHECK(t.used == 0);
}
#endif

/* A schema with no field: the whole state has no values, and says the boot. */
static void only_actions(void)
{
    static const uint8_t WHOLE[] = {0xD5, 1, 0, 0, 0, 0x27, 0xfa, 0xae, 0x08, 9, 0, 0, 0, 0x1e, 0}; /* esquema-2.vec, but the numbers */
    uint8_t got[sizeof WHOLE], rates[33];
    int i;
    configure();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    botao_ready();
    CHECK(devui_conn_thing_init(&t, &botao_contract, &PORT, 9, 100, 7) == DEVUI_OK);
    devui_conn_contract_attach(c, &t.k);
    CHECK((c->cfg.options & 1u) == 0);
    hello();
    hello_ack(20);
    loop();
    tick(20);
    f.n = 0;
    memset(rates, 0, sizeof rates); /* the cloud has no rate of the screen to say */
    CHECK(devui_tlv_put(tl.b, sizeof tl.b, &tl.n, DEVUI_TLV_CONTRACT_RATES, rates, sizeof rates));
    contract_down(DEVUI_CONTRACT_OK, 1, 1);
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    tick(20);
    CHECK(f.n == 1 && f.sent[0].n == sizeof WHOLE);
    memcpy(got, f.sent[0].p, sizeof got);
    got[3] = got[4] = 0;
    CHECK(memcmp(got, WHOLE, sizeof WHOLE) == 0);
    f.n = 0;
    for (i = 0; i < 65; i++) {
        loop();
        tick(1000);
    }
    CHECK(f.n == 2 && f.sent[0].n == 5 && f.sent[1].n == sizeof WHOLE); /* alive at 30 s, whole at 60 s */
    f.n = 0;
    {
        msg_t m = action(0);
        memcpy(m.b + 1, botao_contract.contract.hash, 4);
        const uint32_t id = asks(1, m);
        loop();
        tick(1);
        CHECK(f.n == 1 && answered(id, "e200"));
    }
    CHECK(devui_conn_thing_init(&t, NULL, &PORT, 9, 100, 7) == DEVUI_ERR_INVALID);
    CHECK(devui_conn_thing_init(&t, &casa_contract, NULL, 9, 100, 7) == DEVUI_ERR_INVALID);
}

/* A schema to which nothing comes has no queue, and no place for an answer given later: every request is refused with nothing
 * kept, the program has nothing to end, and its actions go. */
static void only_says(void)
{
    const devui_thing_def_t *d = letreiro_contract.def;
    msg_t m;
    configure();
    CHECK(d->queue == NULL && d->queue_size == 0 && d->later == NULL && d->once == NULL);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_thing_init(&t, &letreiro_contract, &PORT, 9, 100, 7) == DEVUI_OK);
    devui_conn_contract_attach(c, &t.k);
    hello();
    hello_ack(20);
    loop();
    tick(20);
    contract_down(DEVUI_CONTRACT_OK, 1, 1);
    session(1, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_BROWSER);
    tick(20);
    f.n = 0;
    m = action(0);
    memcpy(m.b + 1, letreiro_contract.contract.hash, 4);
    CHECK(answered(asks(1, m), "e204"));
    m.b[0] = DEVUI_SCHEMA_M_SET;
    CHECK(answered(asks(1, m), "e202ff"));
    CHECK(t.used == 0 && !devui_conn_thing_waiting(&t) && !devui_conn_thing_done(&t, 0, 0, NULL));
    CHECK(devui_conn_thing_emit(&t, 0, NULL) && f.n == 1 && f.sent[0].n == 6 && f.sent[0].p[0] == 0xE3);
    session_end(1);
    drop();
    hello();
    hello_ack(20);
    loop();
    tick(400);
    CHECK(t.used == 0);
}

/* The firmware's version, the first there is (devui_thing.h), and the program of another SDK. */
static void begins(void)
{
    struct devui_thing_options o = {.abi = DEVUI_THING_ABI, .built = "a data"};
    CHECK(devui_thing_abi_ok(&o) && !devui_thing_abi_ok(NULL));
    CHECK(sizeof DEVUI_THING_ABI_TEXT <= 160); /* a line of the ESP8266's log, which cuts what is longer (logf_P) */
    CHECK_STREQ(devui_thing_version(NULL, &o, NULL), "a data");
    CHECK_STREQ(devui_thing_version("", &o, "2.0 do projeto"), "2.0 do projeto");
    o.fw_version = "";
    CHECK_STREQ(devui_thing_version(NULL, &o, ""), "a data");
    o.fw_version = "1.4.0";
    CHECK_STREQ(devui_thing_version(NULL, &o, "2.0 do projeto"), "1.4.0");
    CHECK_STREQ(devui_thing_version("3.1", &o, "2.0 do projeto"), "3.1");
    o.abi++;
    CHECK(!devui_thing_abi_ok(&o));
}

/* The counters keep the instant: they pass by themselves, with nothing sent, and a countdown stops at 0. */
static void counters(void)
{
    int i;
    start();
    casa.state.forno.falta.end = devui_thing_now_s() + 12u;
    casa.state.ligada.since = devui_thing_now_s() - 100u;
    loop();
    tick(2000);
    CHECK(f.n == 1 && f.sent[0].p[0] == 0xD1 && casa.state.forno.falta.left == 12 && casa.state.ligada.past == 100);
    f.n = 0;
    for (i = 0; i < 90; i++) {
        tick(100);
        loop();
    }
    CHECK(f.n == 0 && casa.state.forno.falta.left == 1 && casa.state.ligada.past == 111);
    for (i = 0; i < 20; i++) {
        tick(100);
        loop();
    }
    CHECK(casa.state.forno.falta.left == 0 && casa.state.forno.falta.end == 0);
    casa.state.forno.falta.end = devui_thing_now_s() + 100000u; /* more than the wire has */
    loop();
    CHECK(casa.state.forno.falta.left == 0xFFFF);
}

static uint32_t dice;
static uint32_t rnd(uint32_t n)
{
    dice = dice * 1664525u + 1013904223u;
    return (dice >> 16) % n;
}

/* Everything at once, for the sanitizers and for what must hold whatever the order. */
static void noise(uint32_t seed)
{
    int i, on = 1;
    dice = seed;
    start();
    casa.on.set = on_set;
    casa.on.changed = on_changed;
    session(2, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_BROWSER);
    session(3, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_API);
    for (i = 0; i < 4000; i++) {
        const uint16_t s = (uint16_t)(1u + rnd(3));
        static const uint16_t SAYS[] = {0, 0, 0, 1, 2, DEVUI_THING_LATER, DEVUI_THING_LATER, 0x201, DEVUI_THING_LOST};
        msg_t m;
        p.says = SAYS[rnd(9)];
        at_reply = rnd(4) == 0 ? UINT32_MAX : 0;
        f.n = 0;
        f.log[0] = 0;
        switch (rnd(on ? 14 : 3)) {
        case 0:
            tick(rnd(700));
            break;
        case 1:
            loop();
            break;
        case 2:
            if (!on) {
                hello();
                hello_ack((uint16_t)(rnd(2) * 20u));
                session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
                session(2, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_BROWSER);
                session(3, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_API);
                on = 1;
            } else if (rnd(10) == 0) {
                drop();
                on = 0;
            }
            break;
        case 3:
            (void)asks(s, set_lampada((uint8_t)rnd(210)));
            break;
        case 4:
            (void)asks(s, abrir((uint16_t)rnd(130)));
            break;
        case 5:
            (void)asks(s, rede("uma-senha"));
            break;
        case 6:
            (void)asks(s, formatar((uint8_t)rnd(30), 9));
            break;
        case 7:
            (void)asks(s, action(CASA_LER));
            break;
        case 8: {
            const CasaCartaoFormatarReturns r = {5};
            (void)devui_conn_thing_done(&t, CASA_CARTAO_FORMATAR, (uint16_t)rnd(2), &r);
            (void)devui_conn_thing_done(&t, (uint8_t)rnd(CASA_ACTIONS), (uint16_t)rnd(3), NULL);
            break;
        }
        case 9:
            f.replies_full = (int)rnd(3);
            f.refuse_take = (int)rnd(3);
            break;
        case 10:
            if (rnd(8) == 0) {
                session_end(s);
                session(s, s == 1 ? DEVUI_SCHEMA_OPERATOR : DEVUI_SCHEMA_OWNER, s == 3 ? DEVUI_SESSION_KIND_API : DEVUI_SESSION_KIND_BROWSER);
            }
            break;
        case 11:
            m = formatar((uint8_t)rnd(30), 9); /* with no REQUEST */
            feed(DEVUI_T_DATA, 0, s, cloud_id++, m.b, m.n);
            m = begin(DEVUI_SCHEMA_M_ACTION);
            m.n = 1u + rnd(20);
            m.b[5] = (uint8_t)rnd(7);
            (void)asks(s, m);
            break;
        case 12:
            f.now += rnd(3000);
            break;
        default:
            for (int s2 = 1; s2 <= 3; s2++) {
                credit(0);
            }
            break;
        }
        CHECK(f.left == 0 && t.used <= CASA_QUEUE && queue_clean() && depth == 0 && f.closes == 0);
        if (devui_test_failures != 0) {
            fprintf(stderr, "  noise: seed %u, step %d\n", (unsigned)seed, i);
            return;
        }
    }
    /* and it ends as it began */
    at_reply = 0;
    p.says = 0;
    f.replies_full = f.refuse_take = 0;
    for (i = 0; i < 12; i++) {
        for (int a = 0; a < CASA_ACTIONS; a++) {
            (void)devui_conn_thing_done(&t, (uint8_t)a, 1, NULL);
        }
        loop();
        tick(2000);
    }
    CHECK(t.used == 0);
    for (i = 0; i < CASA_ACTIONS - 1; i++) {
        CHECK(casa_later[i].state == 0 && casa_later[i].reply == NULL);
    }
}

int main(void)
{
    uint32_t i;
    c = (devui_conn_t *)malloc(sizeof *c);
    if (c == NULL) {
        return 2;
    }
    change();
    together();
    with_sample();
    whole();
    held();
    refused();
    full();
    wiped();
    expired();
    gone();
    yields();
    later();
    later_unasked();
    overtaken();
    once();
    reader();
    emits();
    for (i = 0; i < 9; i++) { /* the state in a PUBLISH, in one with a quota of the rest, in a DATA with that quota */
        flood(i / 3 < 2 ? 10 : 0, i / 3 == 0 ? 0 : 10, i % 3 != 1, i % 3 != 0);
    }
    pace();
    restless();
    unknown();
#if !defined(DEVUI_PROFILE_8266) || !DEVUI_PROFILE_8266
    local_pages();
#endif
    only_actions();
    only_says();
    begins();
    counters();
    for (i = 1; i <= 60 && devui_test_failures == 0; i++) {
        noise(i);
    }
    devui_conn_deinit(c);
    free(c);
    printf("devui_thing_t: %u B, of which the engine %u B\n", (unsigned)sizeof t, (unsigned)sizeof t.k);
    return TEST_RESULT();
}

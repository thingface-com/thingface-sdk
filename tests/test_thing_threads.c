/* A schema of format 2 with the SDK in one thread and the program in another (core/src/devui_conn_thing.c), as on the ESP32 and
 * on a computer: requests, loops, the end of sessions and of connections, answers given later and actions to the front, all at
 * the same time and with nothing but the port's lock between them. Built with ThreadSanitizer
 * (-DCMAKE_C_FLAGS=-fsanitize=thread) it says whether that is enough; in any build, that no request runs twice or is answered
 * twice. DEVUI_THING_STRESS_MS sets for how long (1000 ms by default). */
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

#define SHARED(type) _Atomic type
#include "casa_asks.h"

static devui_thing_t t;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER, out_mu = PTHREAD_MUTEX_INITIALIZER;
static atomic_bool over;
static atomic_int woke;

static void lock(void *x)
{
    (void)x;
    pthread_mutex_lock(&mu);
}

static void unlock(void *x)
{
    (void)x;
    pthread_mutex_unlock(&mu);
}

/* The actions to the front, on their way to the SDK's thread, as a port queues them */
static struct {
    uint8_t b[16][64];
    size_t n[16];
    uint32_t in, out;
} way;

static bool emit_(void *x, bool cloud, const uint8_t *d, size_t n)
{
    bool ok;
    (void)x, (void)cloud;
    pthread_mutex_lock(&out_mu);
    ok = way.in - way.out < 16 && n <= 64;
    if (ok) {
        memcpy(way.b[way.in % 16], d, n);
        way.n[way.in++ % 16] = n;
    }
    pthread_mutex_unlock(&out_mu);
    return ok;
}

static void wake(void *x)
{
    (void)x;
    atomic_fetch_add(&woke, 1);
}

static const devui_thing_port_t PORT = {
    {NULL, k_now, lock, unlock, p_pending, p_take, p_done, p_local, NULL, NULL, NULL}, p_reply, emit_, wake, wake, NULL, NULL};

/* ---- the program's thread -------------------------------------------------------------------------------------------------- */

static uint32_t ran_abrir[120], ran_total, later_count, changes; /* the program's; the test looks at them after the end */

static uint32_t mine = 7;
static uint32_t rnd_program(uint32_t n)
{
    mine = mine * 1664525u + 1013904223u;
    return (mine >> 16) % n;
}

static uint16_t on_abrir(const CasaPortaoAbrirParams *a, const devui_thing_who_t *who)
{
    CHECK(who->from == DEVUI_SCHEMA_PEOPLE && who->role >= DEVUI_SCHEMA_OWNER && who->role <= DEVUI_SCHEMA_OPERATOR);
    CHECK(a->tempo >= 1 && a->tempo <= 120);
    ran_abrir[a->tempo - 1u]++;
    ran_total++;
    casa.state.portao.aberto = !casa.state.portao.aberto;
    return (uint16_t)rnd_program(3);
}

static uint16_t on_formatar(CasaCartaoFormatarReturns *r, const devui_thing_who_t *who)
{
    (void)who;
    ran_total++;
    r->livre = ran_total;
    if (rnd_program(2) == 0) {
        later_count++;
        return DEVUI_THING_LATER;
    }
    return 0;
}

static uint16_t on_rede(const CasaRedeParams *a, const devui_thing_who_t *who)
{
    (void)who;
    CHECK(strcmp(a->senha, "a-senha-da-rede") == 0);
    ran_total++;
    return 0;
}

static uint16_t on_set(const CasaState *novo, const devui_thing_who_t *who)
{
    (void)who;
    CHECK(novo->lampada.intensidade <= 200);
    return rnd_program(4) == 0 ? 1u : 0u;
}

static void on_changed(const CasaState *s)
{
    CHECK(s->lampada.intensidade <= 200);
    changes++;
}

static void *program(void *x)
{
    const CasaCartaoFormatarReturns r = {77};
    const CasaPortaoAbrirParams five = {5};
    const struct timespec nap = {0, 200000};
    (void)x;
    while (!atomic_load(&over)) {
        casa.state.temperatura += 0.1f;
        (void)devui_conn_thing_loop(&t);
        if (rnd_program(4) == 0) {
            (void)devui_conn_thing_done(&t, CASA_CARTAO_FORMATAR, (uint16_t)rnd_program(2), &r);
        }
        if (rnd_program(10) == 0) {
            (void)devui_conn_thing_emit(&t, CASA_PORTAO_ABRIR, &five);
        }
        if (rnd_program(5) == 0) {
            nanosleep(&nap, NULL);
        }
    }
    return NULL;
}

/* ---- the SDK's thread ---------------------------------------------------------------------------------------------------------- */

static uint32_t dice = 1;
static uint32_t rnd(uint32_t n)
{
    dice = dice * 1664525u + 1013904223u;
    return (dice >> 16) % n;
}

static uint8_t answers[4096]; /* by the request's id on this connection */
static uint32_t answered, asked, emitted;

static void look(void) /* at what was sent since the last time */
{
    int i;
    for (i = 0; i < f.n; i++) {
        const frame_t *s = &f.sent[i];
        if (s->type == DEVUI_T_DATA && (s->flags & DEVUI_F_REPLY) != 0) {
            CHECK(s->id < sizeof answers && s->p[0] == DEVUI_SCHEMA_M_REPLY && answers[s->id % sizeof answers] == 0);
            answers[s->id % sizeof answers] = 1;
            answered++;
        } else if (s->type == DEVUI_T_DATA && s->p[0] == DEVUI_SCHEMA_M_EMIT) {
            emitted++;
        }
    }
    f.n = 0;
    f.log[0] = 0;
}

static void connect_(void)
{
    memset(answers, 0, sizeof answers);
    hello();
    hello_ack(200);
    contract_down(DEVUI_CONTRACT_OK, 1, (uint8_t)rnd(3));
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    session(2, DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_BROWSER);
    f.n = 0;
}

static void step(void)
{
    msg_t m;
    uint16_t s = (uint16_t)(1u + rnd(2));
    switch (rnd(9)) {
    case 0:
        m = set_lampada((uint8_t)rnd(201));
        break;
    case 1:
        m = abrir((uint16_t)(1u + rnd(120)));
        break;
    case 2:
        m = rede("a-senha-da-rede");
        break;
    case 3:
        m = formatar((uint8_t)rnd(200), 9);
        break;
    case 4:
        if (rnd(40) == 0) {
            session_end(s);
            session(s, s == 1 ? DEVUI_SCHEMA_OPERATOR : DEVUI_SCHEMA_OWNER, DEVUI_SESSION_KIND_BROWSER);
        }
        return;
    case 5:
        if (rnd(100) == 0) {
            devui_conn_on_closed(c, 0);
            connect_();
        }
        return;
    default:
        f.now += rnd(60);
        pthread_mutex_lock(&out_mu);
        while (way.out != way.in) {
            const uint32_t i = way.out++ % 16;
            (void)devui_conn_send(c, 0, 0, way.b[i], way.n[i]);
        }
        pthread_mutex_unlock(&out_mu);
        devui_conn_tick(c);
        credit(0);
        return;
    }
    if (cloud_id < sizeof answers) {
        (void)ask(s, m.b, m.n);
        asked++;
    } else {
        devui_conn_on_closed(c, 0);
        connect_();
    }
}

static uint64_t wall_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

int main(void)
{
    const char *ms = getenv("DEVUI_THING_STRESS_MS");
    const uint64_t end = wall_ms() + (ms != NULL ? (uint64_t)strtoul(ms, NULL, 10) : 1000u);
    const struct timespec nap = {0, 100000};
    pthread_t th;
    int i;
    c = (devui_conn_t *)malloc(sizeof *c);
    if (c == NULL) {
        return 2;
    }
    configure();
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    casa.on.portao_abrir = on_abrir;
    casa.on.cartao_formatar = on_formatar;
    casa.on.rede = on_rede;
    casa.on.set = on_set;
    casa.on.changed = on_changed;
    CHECK(devui_conn_thing_init(&t, &casa_contract, &PORT, 9, 100, c->owner_gen) == DEVUI_OK);
    devui_conn_contract_attach(c, &t.k);
    connect_();
    if (pthread_create(&th, NULL, program, NULL) != 0) {
        return 2;
    }
    while (wall_ms() < end && devui_test_failures == 0) {
        step();
        look();
        if (rnd(20) == 0) {
            nanosleep(&nap, NULL);
        }
    }
    atomic_store(&over, true);
    pthread_join(th, NULL);
    CHECK(ran_total > 50 && changes > 10 && later_count > 5 && answered > 100 && emitted > 0); /* it did look at something */
    CHECK(ran_total <= asked && answered <= asked);
    for (i = 0; i < 10; i++) { /* one thread again: it ends as it began */
        int a;
        for (a = 0; a < CASA_ACTIONS; a++) {
            (void)devui_conn_thing_done(&t, (uint8_t)a, 1, NULL);
        }
        (void)devui_conn_thing_loop(&t);
        f.now += 2000;
        devui_conn_tick(c);
        look();
    }
    CHECK(t.used == 0 && devui_get_u32((const uint8_t *)casa_queue) == 0);
    printf("%u asked, %u ran, %u changes, %u later, %u answered, %u actions to the front, %d wakes\n", (unsigned)asked,
           (unsigned)ran_total, (unsigned)changes, (unsigned)later_count, (unsigned)answered, (unsigned)emitted, atomic_load(&woke));
    devui_conn_deinit(c);
    free(c);
    return TEST_RESULT();
}

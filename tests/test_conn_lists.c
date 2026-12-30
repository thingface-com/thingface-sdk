/* The lists of a schema of format 2 in the engine of the screen (core/src/devui_contract.c, by the codec of devui_schema.c;
 * contrato-2.md, §3 and §4): what of them goes to the pages, and when all of one does, with the board of
 * tests/contract/lampadas_thing.h, which the generator wrote of the schema `lampadas` of esquema-2.vec. The bytes of each form
 * are test_schema.c's, and the requests, the queue and the answers test_conn_thing.c's. */
#include "lampadas_thing.h"

#include "thing_cloud.h"

static devui_thing_t t;

static bool emit_(void *x, bool cloud, const uint8_t *d, size_t n)
{
    (void)x;
    return !cloud || devui_conn_send(c, 0, 0, d, n) == DEVUI_OK;
}

static void wake_sdk(void *x)
{
    (void)x;
}

static const devui_thing_port_t PORT = {
    {NULL, k_now, NULL, NULL, p_pending, p_take, p_done, p_local, NULL, NULL, NULL}, p_reply, emit_, wake_sdk, NULL, NULL, NULL};

/* ---- the page: what it has, by the messages alone ------------------------------------------------------------------------- */

typedef struct {
    struct {
        uint8_t intensidade, cor[5];
    } lampadas[64];
    uint8_t count;
    struct {
        uint8_t id[2], nome[11], has, volume;
    } alarmes[4];
    uint8_t alvo[4], limite[2];
} seen_t;

static struct {
    seen_t s;
    bool has; /* a whole state, and every message since */
    uint16_t number;
    int wholes, changes;
} page;

static const uint8_t *cursor;
static uint8_t next(void)
{
    return *cursor++;
}

static void read_lampada(uint8_t i)
{
    uint8_t k;
    CHECK(i < 64);
    page.s.lampadas[i % 64].intensidade = next();
    memset(page.s.lampadas[i % 64].cor, 0, 5);
    page.s.lampadas[i % 64].cor[0] = next();
    CHECK(next() == 0 && page.s.lampadas[i % 64].cor[0] <= 3);
    for (k = 0; k < page.s.lampadas[i % 64].cor[0]; k++) {
        page.s.lampadas[i % 64].cor[2 + k] = next();
    }
}

static void read_alarme(uint8_t i)
{
    const uint8_t bits = next();
    uint8_t k;
    CHECK(i < page.s.count && bits <= 1);
    i %= 4;
    memset(&page.s.alarmes[i], 0, sizeof page.s.alarmes[i]);
    page.s.alarmes[i].id[0] = next();
    page.s.alarmes[i].id[1] = next();
    page.s.alarmes[i].nome[0] = next();
    for (k = 0; k < page.s.alarmes[i].nome[0]; k++) {
        page.s.alarmes[i].nome[1 + k] = next();
    }
    page.s.alarmes[i].has = bits;
    page.s.alarmes[i].volume = bits != 0 ? next() : 0u;
}

/* A list in a message: the items that come, by their positions. */
static void read_list(bool whole, uint8_t count, void (*item)(uint8_t))
{
    const uint8_t k = whole ? 255u : next();
    int i, last = -1;
    for (i = 0; i < (k == 255u ? count : k); i++) {
        const uint8_t at = k == 255u ? (uint8_t)i : next();
        CHECK((int)at > last);
        last = at;
        item(at);
    }
}

static void read(const frame_t *m)
{
    const uint8_t marks = m->p[0];
    const uint16_t number = devui_get_u16(m->p + 3);
    const bool whole = (marks & DEVUI_CONTRACT_M_WHOLE) != 0;
    uint8_t mask = 0x0F, before;
    CHECK((marks & 0xFAu) == 0xD0u && (marks & DEVUI_CONTRACT_M_SCREEN) != 0 && devui_get_u16(m->p + 1) == 1);
    cursor = m->p + 5;
    if (whole) {
        CHECK(memcmp(cursor, lampadas_contract.contract.hash, 4) == 0 && devui_get_u32(cursor + 4) == 7);
        cursor += 10;
        page.has = true;
        page.wholes++;
    } else if (m->n == 5) { /* nothing new */
        CHECK(!page.has || number == page.number);
        return;
    } else {
        page.has = page.has && number == (uint16_t)(page.number + 1u);
        page.changes++;
        mask = next();
    }
    page.number = number;
    if (!page.has) {
        return; /* a change over what it does not have: the board owes it a whole state */
    }
    if ((mask & 1) != 0) {
        read_list(whole, 64, read_lampada);
    }
    if ((mask & 2) != 0) {
        before = page.s.count;
        page.s.count = next();
        CHECK(page.s.count <= 4);
        for (; before < page.s.count; before++) {
            page.s.alarmes[before].nome[0] = 0xEE; /* a new one has to come */
        }
        read_list(whole, page.s.count, read_alarme);
    }
    if ((mask & 4) != 0) {
        memcpy(page.s.alvo, cursor, 4);
        cursor += 4;
    }
    if ((mask & 8) != 0) {
        memcpy(page.s.limite, cursor, 2);
        cursor += 2;
    }
    CHECK(cursor == m->p + m->n);
}

/* What the program has, as the page would. */
static seen_t want(void)
{
    const LampadasState *a = &lampadas.state;
    seen_t s;
    int i;
    memset(&s, 0, sizeof s);
    for (i = 0; i < 64; i++) {
        s.lampadas[i].intensidade = a->lampadas[i].intensidade;
        s.lampadas[i].cor[0] = (uint8_t)a->lampadas[i].cor.len;
        memcpy(s.lampadas[i].cor + 2, a->lampadas[i].cor.data, a->lampadas[i].cor.len);
    }
    s.count = a->alarmes.count;
    for (i = 0; i < s.count; i++) {
        devui_put_u16(s.alarmes[i].id, a->alarmes.items[i].id);
        s.alarmes[i].nome[0] = (uint8_t)strlen(a->alarmes.items[i].nome);
        memcpy(s.alarmes[i].nome + 1, a->alarmes.items[i].nome, s.alarmes[i].nome[0]);
        s.alarmes[i].has = a->alarmes.items[i].volume.has;
        s.alarmes[i].volume = s.alarmes[i].has != 0 ? a->alarmes.items[i].volume.value : 0u;
    }
    memcpy(s.alvo, &a->alvo, 4);
    devui_put_u16(s.limite, (uint16_t)(int16_t)(a->limite * 10));
    return s;
}

static bool page_right(void)
{
    const seen_t w = want();
    seen_t got = page.s;
    memset(&got.alarmes[got.count % 5], 0, (4u - got.count % 5) * sizeof got.alarmes[0]); /* the ones that are out */
    return page.has && memcmp(&w, &got, sizeof w) == 0;
}

/* ---- the board --------------------------------------------------------------------------------------------------------------- */

static const frame_t *shown; /* the last message of the screen */

static void turn(uint32_t ms)
{
    int i;
    f.n = 0;
    f.log[0] = 0;
    (void)devui_conn_thing_loop(&t);
    f.now += ms;
    devui_conn_tick(c);
    shown = NULL;
    for (i = 0; i < f.n; i++) {
        if (f.sent[i].type == DEVUI_T_PUBLISH) {
            shown = &f.sent[i];
            read(shown);
        }
    }
}

/* Every page has everything. */
static void quiet(void)
{
    int i;
    for (i = 0; i < 8; i++) {
        turn(500);
        credit(0);
    }
    CHECK(page_right());
    page.wholes = page.changes = 0;
}

static void start(void)
{
    int i;
    configure();
    memset(&lampadas, 0, sizeof lampadas);
    memset(lampadas_queue, 0, sizeof lampadas_queue);
    memset(lampadas_later, 0, sizeof lampadas_later);
    memset(&page, 0, sizeof page);
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    CHECK(devui_conn_thing_init(&t, &lampadas_contract, &PORT, 7, 100, c->owner_gen) == DEVUI_OK);
    devui_conn_contract_attach(c, &t.k);
    hello();
    hello_ack(20);
    turn(20);
    contract_down(DEVUI_CONTRACT_OK, 1, 1);
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    for (i = 0; i < 4 && !page.has; i++) {
        turn(400);
    }
    quiet();
}

/* The next message of the screen is a change, after its mask these bytes. */
static bool changes(uint8_t mask, const char *hex)
{
    char s[2 * 64 + 1] = "none";
    size_t k;
    int i;
    for (i = 0, shown = NULL; i < 10 && shown == NULL; i++) {
        turn(300);
    }
    for (k = 6; shown != NULL && k < shown->n && k < 70; k++) {
        snprintf(s + 2 * (k - 6), 3, "%02x", shown->p[k]);
    }
    if (shown == NULL || shown->p[0] != 0xD1 || shown->n < 6 || shown->p[5] != mask || strcmp(s, hex) != 0) {
        fprintf(stderr, "  wanted %02x %s, and it is %02x %s\n", mask, hex, shown != NULL ? shown->p[5] : 0, s);
        return false;
    }
    quiet();
    return true;
}

/* A request of the page, by what comes after the mark; its id. */
static uint32_t request(uint8_t kind, const char *hex)
{
    uint8_t m[64];
    size_t n = 5;
    unsigned v;
    m[0] = kind;
    memcpy(m + 1, lampadas_contract.contract.hash, 4);
    for (; sscanf(hex, "%2x", &v) == 1; hex += 2) {
        m[n++] = (uint8_t)v;
    }
    return ask(1, m, n);
}

static uint32_t set(const char *hex)
{
    return request(DEVUI_SCHEMA_M_SET, hex);
}

/* The answer to `id` that came by now, its result and the detail; -1 with none. */
static int answer(uint32_t id)
{
    int i;
    for (i = 0; i < f.n; i++) {
        if ((f.sent[i].flags & DEVUI_F_REPLY) != 0 && f.sent[i].id == id) {
            return f.sent[i].p[1] << 8 | (f.sent[i].n > 2 ? f.sent[i].p[2] : 0);
        }
    }
    return -1;
}

/* ---- tests --------------------------------------------------------------------------------------------------------------------- */

static LampadasLampadasItem lamp(uint8_t intensidade, uint8_t red)
{
    LampadasLampadasItem x = {0};
    x.intensidade = intensidade;
    x.cor.len = 3;
    x.cor.data[0] = red;
    return x;
}

/* The 56 of the 64 (§12 of the scope): the 14 bytes of esquema-2.vec, d101 0001 0001 0138 7d03 00ff 0000 */
static void only_one(void)
{
    start();
    lampadas.lampadas[56] = lamp(125, 0xFF);
    CHECK(changes(0x01, "01" "38" "7d" "0300ff0000"));
    lampadas.lampadas[0].intensidade = 1;
    lampadas.lampadas[63] = lamp(9, 0);
    CHECK(changes(0x01, "02" "00" "01" "0000" "3f" "09" "0300000000"));
    lampadas.lampadas[56] = lamp(126, 0xFF);
    turn(2000);
    CHECK(shown != NULL && shown->n == 14);
    lampadas.alvo = 1; /* and with nothing of a list, nothing of one */
    CHECK(changes(0x04, "0000803f"));
    CHECK(page.wholes == 0);
}

static void with_max(void)
{
    LampadasAlarmesItem *a;
    int i;
    start();
    a = lampadas_add_alarmes(&lampadas);
    a->id = 7;
    strcpy(a->nome, "um");
    CHECK(changes(0x02, "01" "ff" "00" "0700" "02756d")); /* all of it is shorter */
    for (i = 0; i < 2; i++) {
        lampadas_add_alarmes(&lampadas)->id = (uint16_t)(8 + i);
    }
    CHECK(changes(0x02, "03" "02" "01" "00" "0800" "00" "02" "00" "0900" "00")); /* the new ones, and only they */
    lampadas.alarmes.items[1].volume.has = true;
    lampadas.alarmes.items[1].volume.value = 0;
    CHECK(changes(0x02, "03" "01" "01" "01" "0800" "00" "00"));
    CHECK(lampadas_remove_alarmes(&lampadas, 2));
    CHECK(changes(0x02, "02" "00")); /* it only got shorter */
    CHECK(lampadas_remove_alarmes(&lampadas, 0));
    CHECK(changes(0x02, "01" "ff" "01" "0800" "00" "00")); /* what was the 1 is the 0 */
    lampadas.alarmes.count = 0;
    CHECK(changes(0x02, "00" "00"));
}

/* The bytes of the struct that no page sees are no change. */
static void not_seen(void)
{
    int i;
    start();
    strcpy(lampadas_add_alarmes(&lampadas)->nome, "um");
    quiet();
    strcpy(lampadas.alarmes.items[0].nome + 3, "resto");
    lampadas.alarmes.items[0].volume.value = 9; /* and it has none */
    lampadas.alarmes.items[3].id = 1234;
    lampadas.lampadas[5].cor.data[2] = 77;
    for (i = 0; i < 40; i++) {
        turn(500);
        credit(0);
    }
    CHECK(page.changes == 0 && page_right());
}

/* A message that nobody took: the base has what the pages do not, and so the list goes whole. */
static void not_taken(void)
{
    int i;
    start();
    lampadas.lampadas[5].intensidade = 50;
    f.refuse_take = 1;
    for (i = 0; i < 8 && f.refuse_take != 0; i++) {
        turn(300);
    }
    CHECK(f.refuse_take == 0 && shown == NULL);
    lampadas.lampadas[5].intensidade = 0; /* what the pages have: they would not know, but nor does the engine */
    lampadas.lampadas[6].intensidade = 60;
    for (i = 0; i < 10 && shown == NULL; i++) {
        turn(300);
    }
    CHECK(shown != NULL && shown->p[0] == 0xD1 && shown->n == 5 + 1 + 1 + 64 * 3 && shown->p[5] == 1 && shown->p[6] == 255);
    quiet();
    lampadas.lampadas[6].intensidade = 61; /* once it was taken, only the one again */
    CHECK(changes(0x01, "01" "06" "3d" "0000"));
}

/* The front changes one of them: the page has it before the answer, and nothing else goes. */
static void by_the_front(void)
{
    uint32_t id;
    start();
    lampadas.lampadas[56] = lamp(10, 0xFF);
    quiet();
    id = set("01" "01" "38" "01" "7d"); /* `request lâmpada 56, só a intensidade` */
    turn(20);
    CHECK(shown != NULL && shown->n == 14 && answer(id) == 0 && page_right());
    CHECK(f.n == 2 && f.sent[0].type == DEVUI_T_PUBLISH && lampadas.lampadas[56].intensidade == 125 && lampadas.lampadas[56].cor.len == 3);
    turn(400);
    id = set("01" "02" "38" "01" "7e" "3f" "01" "c9"); /* the 63 to 201, past its max: neither of the two */
    CHECK(answer(id) == DEVUI_SCHEMA_INVALID << 8); /* the first of the fields with `set` */
    turn(20);
    CHECK(lampadas.lampadas[56].intensidade == 125 && page_right());
}

static uint16_t says;
static uint8_t novo_56;
static uint16_t on_set(const LampadasState *novo, const devui_thing_who_t *who)
{
    CHECK(who->role == DEVUI_SCHEMA_OPERATOR && lampadas.lampadas[56].intensidade != novo->lampadas[56].intensidade);
    novo_56 = novo->lampadas[56].intensidade;
    return says;
}

static uint32_t order;
static uint16_t on_ordenar(const LampadasOrdenarParams *p, const devui_thing_who_t *who)
{
    int i;
    (void)who;
    for (i = 0, order = 0; i < p->ids.count; i++) {
        order = 100 * order + p->ids.items[i].id;
    }
    return 0;
}

static void functions(void)
{
    uint32_t id;
    start();
    CHECK(sizeof(LampadasState) > DEVUI_THING_STACK); /* on.set has it in the heap */
    lampadas.on.set = on_set;
    says = DEVUI_THING_BUSY; /* as with no memory for it */
    id = set("01" "01" "38" "01" "7d");
    turn(20);
    CHECK(answer(id) == DEVUI_SCHEMA_BUSY << 8 && novo_56 == 125 && lampadas.lampadas[56].intensidade == 0);
    says = 0;
    id = set("01" "01" "38" "01" "7c");
    turn(20);
    CHECK(answer(id) == 0 && lampadas.lampadas[56].intensidade == 124);
    lampadas.on.ordenar = on_ordenar;
    id = request(DEVUI_SCHEMA_M_ACTION, "00" "03" "030001000200");
    turn(20);
    CHECK(answer(id) == 0 && order == 30102);
}

static uint32_t dice;
static uint32_t rnd(uint32_t n)
{
    dice = dice * 1664525u + 1013904223u;
    return (dice >> 16) % n;
}

/* Whatever changes, and whatever the queue refuses, the page ends with what the program has, by the messages alone. */
static void noise(uint32_t seed)
{
    int i, k;
    dice = seed;
    start();
    for (i = 0; i < 1500; i++) {
        LampadasAlarmesItem *a;
        switch (rnd(9)) {
        case 0:
            lampadas.lampadas[rnd(64)] = lamp((uint8_t)rnd(3), (uint8_t)rnd(2));
            break;
        case 1:
            lampadas.lampadas[rnd(64)].cor.len = (uint16_t)rnd(4);
            break;
        case 2:
            a = lampadas_add_alarmes(&lampadas);
            if (a != NULL) {
                a->id = (uint16_t)rnd(5);
                snprintf(a->nome, sizeof a->nome, "%.*s", (int)rnd(11), "0123456789");
            }
            break;
        case 3:
            (void)lampadas_remove_alarmes(&lampadas, rnd(4));
            break;
        case 4:
            a = &lampadas.alarmes.items[rnd(4)];
            a->volume.has = rnd(2) != 0;
            a->volume.value = (uint8_t)rnd(3);
            break;
        case 5:
            f.refuse_take = (int)rnd(3);
            break;
        case 6:
            for (k = (int)rnd(64); k < 64; k++) {
                lampadas.lampadas[k].intensidade = (uint8_t)rnd(200);
            }
            break;
        case 7:
            lampadas.alvo = (float)rnd(4);
            (void)set(rnd(2) != 0 ? "01" "01" "00" "01" "0a" : "01" "02" "01" "01" "0b" "3f" "02" "01" "0007");
            break;
        default:
            credit(0);
            break;
        }
        turn(rnd(4) == 0 ? rnd(2500) : 50);
        if (devui_test_failures != 0) {
            fprintf(stderr, "  noise: seed %u, step %d\n", (unsigned)seed, i);
            return;
        }
    }
    CHECK(page.changes > 50);
    f.refuse_take = 0;
    quiet();
}

int main(void)
{
    uint32_t i;
    c = (devui_conn_t *)malloc(sizeof *c);
    if (c == NULL) {
        return 2;
    }
    only_one();
    with_max();
    not_seen();
    not_taken();
    by_the_front();
    functions();
    for (i = 1; i <= 40 && devui_test_failures == 0; i++) {
        noise(i);
    }
    free(c);
    return TEST_RESULT();
}

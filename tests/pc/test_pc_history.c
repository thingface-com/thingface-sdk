/* The history's events on their way to the program (buffer "app", ports/pc/src/devui.c) when their room ends: each sample
 * that did not get in is counted in `dropped`, and the cloud's answer always gets in. devui.c inside the test, with a small
 * room (HISTORY_ROOM, of tests/pc/CMakeLists.txt); the rest of the library beside it. */
#include "../../ports/pc/src/devui.c"

static int g_fails;
#define CHECK(c)                                                                                                                 \
    do {                                                                                                                         \
        if (!(c)) {                                                                                                              \
            printf("FAIL linha %d: %s\n", __LINE__, #c);                                                                         \
            g_fails++;                                                                                                           \
        }                                                                                                                        \
    } while (0)

typedef struct {
    int32_t a;
} kept_t;
static const devui_contract_field_t fields[] = {{(uint32_t)offsetof(kept_t, a), 0, 1, 0, DEVUI_CT_INT32, DEVUI_CF_HISTORY}};
static uint32_t work[(DEVUI_CONTRACT_WORK(0u, 4u, 1u) + 3u) / 4u];
static const devui_contract_t kept = {"kept", fields, 1, 1, {1, 2, 3, 4}, {0, 0, 0, 0, 1000, 0, 0, 0, 0},
                                      sizeof(kept_t), 4, false, true, true, work, sizeof work, NULL, 0};

static unsigned g_samples, g_wants, g_stored;
static uint32_t g_last;
static void on_event(const devui_event_t *ev, void *ctx)
{
    (void)ctx;
    g_samples += ev->type == DEVUI_EV_HISTORY_SAMPLE;
    g_wants += ev->type == DEVUI_EV_HISTORY_WANT;
    g_stored += ev->type == DEVUI_EV_HISTORY_STORED;
    g_last = ev->history->number;
}

static uint32_t dropped(void)
{
    devui_history_status_t h;
    memset(&h, 0, sizeof h); /* a CHECK that fails goes on */
    CHECK(j_history(&h) == DEVUI_OK);
    return h.dropped;
}

static void drain(void)
{
    node_t *n;
    while ((n = pop()) != NULL) {
        run(n);
    }
    CHECK(s.history_pending == 0);
}

int main(void)
{
    static devui_conn_contract_t k;
    uint8_t record[DEVUI_CONTRACT_RECORD_HEADER + 4] = {1};
    const size_t one = sizeof(history_t) + sizeof record;
    const uint32_t fit = (uint32_t)(HISTORY_ROOM / one);
    devui_contract_ask_t ask;
    uint32_t i;
    CHECK(ready() && fit >= 2 && fit < 50);
    s.conn = (devui_conn_t *)calloc(1, sizeof *s.conn);
    if (s.conn == NULL || devui_conn_contract_init(&k, &kept, &contract_port, 9, 0, 0) != DEVUI_OK) {
        return 2;
    }
    s.conn->contract = &k;
    devui_on_event(on_event, NULL);
    memset(&ask, 0, sizeof ask);
    CHECK(dropped() == 0);
    for (i = 1; i <= fit + 5; i++) {
        devui_put_u32(record + 8, i);
        contract_port.record(NULL, record, sizeof record);
        CHECK(dropped() == (i > fit ? i - fit : 0u));
    }
    /* the question comes again by itself, and is no sample; the answer does not */
    contract_port.want(NULL, &ask);
    contract_port.stored(NULL, 9, 77, true);
    CHECK(dropped() == 5);
    drain();
    CHECK(g_samples == fit && g_wants <= 1 && g_stored == 1 && g_last == 77);
    /* with room again they get in, and what was lost stays counted, with the engine's own */
    contract_port.record(NULL, record, sizeof record);
    k.e.dropped = 2;
    CHECK(dropped() == 7);
    drain();
    CHECK(g_samples == fit + 1);
    printf("%lu cabem: %s\n", (unsigned long)fit, g_fails == 0 ? "ok" : "FALHOU");
    s.conn->contract = NULL;
    free(s.conn);
    return g_fails != 0;
}

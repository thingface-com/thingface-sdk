/* A schema of format 2 on the ESP8266 (arduino/src/devui_8266_contract.h, Thing) on the PC: devui_thing.h's calls over a real
 * connection of the core and a port of the test, in one thread, where every turn of the SDK is a delay() of the sketch or
 * comes after its loop(). The program is the generated casa_thing.h, in C++ as a sketch has it. What the engine does with each
 * request is test_conn_thing.c's.
 *
 *   - what a loop published and answered is on its way when it returns, the state first;
 *   - a delay() inside a function of the program runs the SDK: more requests come, and the connection may end there;
 *   - a second object of the schema is refused, and so are a begin with the SDK running, one of a sketch compiled for another
 *     SDK and the system's context;
 *   - the wait serves the first request that comes, and ends there. */

#include "casa_asks.h"
#include "thing8266_host.h"

/* a schema of another file (tests/contract/more_things.c) */
extern "C" const devui_thing_contract_t botao_contract;

namespace {

const devui_thing_contract_t &casa_contract = CASA_CONTRACT;
int g_abrir, g_rede;
void on_abrir(const PortaoAbrir &p)
{
    g_abrir++;
    if (p.tempo == 100) {
        Host::turn(); /* a delay() */
        Host::turn();
    }
}

int begin_(const char *key, const char *version, const devui_config_t *whole = nullptr)
{
    const devui_thing_options o = {DEVUI_THING_ABI, key, version, "a data", whole};
    const devui_config_t standard = {};
    return Th::begin(&casa_contract, &o, start_, standard);
}

/* A board online with one page that has the state */
void board()
{
    configure();
    g_state = State{};
    g_running = g_sys = false;
    g_calls = g_turns = g_abrir = g_rede = 0;
    g_in_turn = nullptr;
    memset(static_cast<void *>(&Th::t), 0, sizeof Th::t);
    Th::c = nullptr;
    thing = CasaThing{};
    memset(casa_generated::casa_queue, 0, sizeof casa_generated::casa_queue);
    memset(static_cast<void *>(casa_generated::casa_later), 0, sizeof casa_generated::casa_later);
    thing.on.portao.abrir = on_abrir;
    thing.on.rede = [] { g_rede++; };
    CHECK(begin_("pk_casa", "2026-12-29") == ESP_OK);
    CHECK_STREQ(g_key, "pk_casa");
    CHECK_STREQ(g_version, "2026-12-29");
    hello();
    hello_ack(20);
    CHECK(!Th::loop(&casa_contract));
    f.now += 20;
    sdk_turn();
    contract_down(DEVUI_CONTRACT_OK, 1, 1);
    session(1, DEVUI_SCHEMA_OPERATOR, DEVUI_SESSION_KIND_BROWSER);
    for (int i = 0; i < 100; i++) {
        Host::turn();
    }
    f.n = 0;
}

void test_begin()
{
    configure();
    g_sys = true;
    CHECK(begin_("k", "1") == ESP_ERR_INVALID_STATE && g_state.contract == nullptr);
    g_sys = false;
    CHECK(Th::begin(nullptr, nullptr, start_, devui_config_t{}) == ESP_ERR_INVALID_ARG);
    CHECK(Th::begin(&casa_contract, nullptr, start_, devui_config_t{}) == ESP_ERR_INVALID_ARG && g_others == 0);
    const devui_thing_options other = {DEVUI_THING_ABI + 1, "k", "1", nullptr, nullptr};
    CHECK(Th::begin(&casa_contract, &other, start_, devui_config_t{}) == ESP_ERR_INVALID_ARG && g_others == 1);
    CHECK(g_state.contract == nullptr);
    CHECK(!Th::loop(&casa_contract) && !Th::send(&casa_contract, 0, nullptr) && !Th::done(&casa_contract, 0, 0, nullptr));
    /* a start that fails leaves the schema in place, for the next one */
    g_start = ESP_ERR_NOT_SUPPORTED;
    CHECK(begin_("k", "1") == ESP_ERR_NOT_SUPPORTED && g_state.contract == &Th::t.k);
    g_start = ESP_OK;
    devui_config_t whole = {};
    whole.project_key = "of the config";
    whole.fw_version = "9.9";
    CHECK(begin_(nullptr, "1", &whole) == ESP_OK);
    CHECK_STREQ(g_key, "of the config");
    CHECK_STREQ(g_version, "9.9");
    CHECK(g_late == 0 && begin_("k", "1") == ESP_ERR_INVALID_STATE && g_late == 1); /* running */
    g_running = false;
    const devui_thing_options same = {DEVUI_THING_ABI, "k", "1", nullptr, nullptr};
    CHECK(Th::begin(&botao_contract, &same, start_, devui_config_t{}) == ESP_ERR_INVALID_STATE && g_clashes == 1);
    CHECK(Ct::publish(&casa_contract.contract, static_cast<CasaState *>(&thing)) == ESP_ERR_INVALID_ARG); /* nor devui_publish beside it */
    CHECK(begin_("k", nullptr) == ESP_OK); /* the same one, again */
    CHECK_STREQ(g_version, "a data");
}

void test_same_loop()
{
    board();
    const uint32_t id = ask(1, set_lampada(125).b, set_lampada(125).n);
    CHECK(f.n == 0);
    CHECK(g_wipes > 0);
    CHECK(Th::loop(&casa_contract));
    CHECK(f.n == 2 && f.sent[0].type == DEVUI_T_PUBLISH && f.sent[0].p[6] == 125 && f.sent[1].id == id && f.sent[1].n == 2);
    f.n = 0;
    const CasaPortaoAbrirParams five = {5};
    CHECK(Th::send(&casa_contract, CASA_PORTAO_ABRIR, &five) && f.n == 1 && f.sent[0].p[0] == 0xE3);
    CHECK(!Th::send(&botao_contract, CASA_PORTAO_ABRIR, &five));
    g_sys = true;
    (void)ask(1, set_lampada(1).b, set_lampada(1).n);
    CHECK(!Th::loop(&casa_contract) && thing.lampada.intensidade == 125);
    CHECK(!Th::send(&casa_contract, CASA_PORTAO_ABRIR, &five) && !Th::done(&casa_contract, CASA_PORTAO_ABRIR, 0, nullptr));
    g_sys = false;
}

int g_step;
void more()
{
    if (g_step++ == 0) {
        (void)ask(1, set_lampada(50).b, set_lampada(50).n);
        (void)ask(1, rede("x").b, rede("x").n);
    }
}
void ends()
{
    if (g_step++ == 0) {
        devui_conn_on_closed(c, 0);
    }
}

void test_delay_inside()
{
    board();
    g_step = 0;
    g_in_turn = more;
    const uint32_t id = ask(1, abrir(100).b, abrir(100).n);
    CHECK(Th::loop(&casa_contract));
    CHECK(g_abrir == 1 && g_turns > 0 && g_rede == 1 && thing.lampada.intensidade == 50); /* in the same loop */
    CHECK(f.n == 4 && f.sent[0].type == DEVUI_T_PUBLISH && f.sent[1].id == id && Th::t.used == 0);

    board();
    g_step = 0;
    g_in_turn = ends;
    (void)ask(1, abrir(100).b, abrir(100).n);
    (void)ask(1, set_lampada(50).b, set_lampada(50).n);
    CHECK(Th::loop(&casa_contract));
    CHECK(g_abrir == 1 && thing.lampada.intensidade == 0 && f.n == 0 && Th::t.used == 0);
}

void comes()
{
    if (++g_step == 5) {
        (void)ask(1, set_lampada(77).b, set_lampada(77).n);
    }
}

void on_abrir_waits(PortaoAbrir &)
{
    g_abrir++;
    Th::wait(&casa_contract, 50); /* another request waits, but not for this one: it sleeps all the same */
}

void test_wait()
{
    board();
    thing.on.portao.abrir = on_abrir_waits;
    (void)ask(1, abrir(1).b, abrir(1).n);
    (void)ask(1, set_lampada(50).b, set_lampada(50).n);
    g_turns = 0;
    CHECK(Th::loop(&casa_contract) && g_abrir == 1 && g_turns == 5 && thing.lampada.intensidade == 50);

    board();
    g_turns = 0;
    Th::wait(&casa_contract, 100);
    CHECK(g_turns == 10);
    g_turns = g_step = 0;
    g_in_turn = comes;
    Th::wait(&casa_contract, 10000);
    CHECK(g_turns == 5 && thing.lampada.intensidade == 77);
    g_turns = 0;
    g_in_turn = nullptr;
    (void)ask(1, set_lampada(78).b, set_lampada(78).n); /* it waits already: no turn before the program goes on */
    Th::wait(&casa_contract, 10000);
    CHECK(g_turns == 0 && thing.lampada.intensidade == 78);
    Th::wait(&casa_contract, 0);
    CHECK(g_turns == 0);
    Host::Call *busy = new Host::Call; /* the event of a sample: the loop does nothing, and the wait ends all the same */
    Ct::sampling = true;
    (void)ask(1, set_lampada(79).b, set_lampada(79).n);
    Th::wait(&casa_contract, 50);
    Ct::sampling = false;
    delete busy;
    CHECK(g_turns == 5 && thing.lampada.intensidade == 78);
    g_turns = 0;
    Th::wait(&botao_contract, 50); /* not the one that began: it only waits */
    CHECK(g_turns == 5);
}

} // namespace

int main()
{
    c = static_cast<devui_conn_t *>(calloc(1, sizeof *c));
    if (c == nullptr) {
        return 2;
    }
    test_begin();
    test_same_loop();
    test_delay_inside();
    test_wait();
    CHECK(g_samples == 0); /* the SDK's own buffer tells no event */
    devui_conn_deinit(c);
    free(c);
    return TEST_RESULT();
}

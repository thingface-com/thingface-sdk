/* The binary contract on the ESP8266 (arduino/src/devui_8266_contract.h, P95) on the PC, over the real engine and a port
 * of the test: devui_publish, devui_history_status, devui_history_flush, devui_history_give, the three events of
 * "buffer": "app", and the restart of an update that waits for the samples. What the engine sends, and when, is
 * test_contract.c's and test_conn_contract.c's.
 *
 *   - publish from the system's context is refused and touches nothing; a first one too early for a connection is taken;
 *   - inside DEVUI_EV_HISTORY_SAMPLE no turn of the SDK runs and no call of the history passes, and the record given
 *     there is still whole when the event ends;
 *   - flush waits only by the SDK's turns, never inside a callback (no turn would come: it would wait for ever);
 *   - the update restarts at once with no contract, and never later than 5 s with one, the low half of millis() turning
 *     over in between included. */

#include <cstdio>
#include <cstring>
#include <vector>

/* with the core of the "8266" profile, its constants are read through memcpy_P (tests/pgm/pgmspace.h, a C header) */
#if defined(DEVUI_PGM) && DEVUI_PGM
extern "C" {
#include <pgmspace.h>
void *memcpy_P(void *dst, const void *src, size_t n)
{
    return memcpy(dst, src, n);
}
}
#endif

#include "devui_8266_contract.h"
#include "thermostat_contract.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                             \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

struct State {
    devui_conn_contract_t *contract;
    bool restart_due;
    uint16_t restart_ms;
};

struct Seen {
    devui_event_type_t type;
    devui_history_t h;
    std::vector<uint8_t> record;
};

State g_state;
devui_conn_t *g_conn;
bool g_running, g_online, g_sys, g_busy;
int g_calls, g_turns, g_draws;
uint64_t g_now;
std::vector<Seen> g_seen;
void (*g_in_event)(const devui_event_t *);
void (*g_in_turn)();

struct Host {
    struct Call {
        Call() { g_calls++; }
        ~Call() { g_calls--; }
    };
    static State &st() { return g_state; }
    static devui_conn_t *conn() { return g_conn; }
    static bool running() { return g_running; }
    static bool online() { return g_online; }
    static bool from_sys() { return g_sys; }
    static bool busy() { return g_busy; }
    static void turn()
    {
        g_turns++;
        g_now += 10;
        if (g_in_turn != nullptr) {
            g_in_turn();
        }
    }
    static uint32_t ms() { return static_cast<uint32_t>(g_now); }
    static const devui_conn_contract_port_t *port();
    static void random(uint8_t *p, size_t n)
    {
        g_draws++;
        memset(p, 0x5A, n);
    }
    static void emit(const devui_event_t *ev)
    {
        Seen s = {ev->type, {}, {}};
        CHECK(ev->history != nullptr);
        s.h = *ev->history;
        if (s.h.record != nullptr) {
            s.record.assign(s.h.record, s.h.record + s.h.len);
        }
        g_seen.push_back(s);
        if (g_in_event != nullptr) {
            g_in_event(ev);
        }
    }
};
typedef devui8266::Contract<Host> Ct;
typedef devui8266::ContractRestart<Host> Restart;

uint64_t now_ms(void *)
{
    return g_now;
}
const devui_conn_contract_port_t *Host::port()
{
    static const devui_conn_contract_port_t PORT = {nullptr, now_ms,  nullptr,       nullptr,     nullptr,      nullptr,
                                                    nullptr, nullptr, Ct::on_record, Ct::on_want, Ct::on_stored};
    return &PORT;
}

/* The generated contract with "buffer": "app": the app keeps the samples (its work has room for the record). */
devui_contract_t app_contract()
{
    devui_contract_t c = thermostat_contract;
    c.history_app = true;
    c.history = nullptr;
    c.history_size = 0;
    return c;
}
const devui_contract_t APP = app_contract();

void begin()
{
    g_state = State{};
    g_running = g_online = g_sys = g_busy = false;
    g_calls = g_turns = g_draws = 0;
    g_now = 1000;
    g_seen.clear();
    g_in_event = nullptr;
    g_in_turn = nullptr;
    memset(static_cast<void *>(g_conn), 0, sizeof *g_conn);
    memset(static_cast<void *>(&Ct::k), 0, sizeof Ct::k);
}

/* The engine's answers, chosen by the test, in the place of devui_conn_contract.c's */
bool g_missing;   /* flush: an answer is missing */
int g_asked;      /* flush calls */
devui_contract_status_t g_engine;
devui_contract_give_t g_give;
uint32_t g_give_id, g_give_len;

bool op_flush(devui_conn_contract_t *, bool ask)
{
    CHECK(ask);
    g_asked++;
    return g_missing;
}
void op_status(devui_conn_contract_t *, devui_contract_status_t *out)
{
    *out = g_engine;
}
devui_contract_give_t op_give(devui_conn_contract_t *, devui_conn_t *c, uint32_t id, const uint8_t *, uint32_t len,
                              uint32_t *used)
{
    CHECK(c == g_conn && g_calls == 1); /* no turn of the SDK under it */
    g_give_id = id;
    g_give_len = len;
    *used = len / 2u;
    return g_give;
}

devui_conn_contract_ops_t g_ops;
void fake_engine()
{
    g_ops = *Ct::k.ops;
    g_ops.flush = op_flush;
    g_ops.status = op_status;
    g_ops.give = op_give;
    Ct::k.ops = &g_ops;
    g_conn->contract = &Ct::k;
    g_missing = false;
    g_asked = 0;
    g_engine = devui_contract_status_t{};
    g_engine.series = 9;
}

ThermostatState state_of(float t)
{
    ThermostatState s = {};
    s.temperature = t;
    return s;
}

void test_publish()
{
    begin();
    const ThermostatState s = state_of(21.5f);
    devui_history_status_t h;
    CHECK(Ct::publish(nullptr, &s) == ESP_ERR_INVALID_ARG);
    CHECK(Ct::publish(&thermostat_contract, nullptr) == ESP_ERR_INVALID_ARG);
    g_sys = true;
    CHECK(Ct::publish(&thermostat_contract, &s) == ESP_ERR_INVALID_STATE);
    CHECK(g_state.contract == nullptr && g_draws == 0); /* not even begun */
    g_sys = false;
    CHECK(Ct::status(&h) == ESP_ERR_NOT_FOUND && Ct::status(nullptr) == ESP_ERR_INVALID_ARG);
    CHECK(Ct::flush(100) == ESP_OK && g_turns == 0);

    devui_conn_t *conn = g_conn; /* before devui_start: there is no connection to ask for the owner */
    g_conn = nullptr;
    CHECK(Ct::publish(&thermostat_contract, &s) == ESP_OK);
    g_conn = conn;
    CHECK(g_state.contract == &Ct::k && g_draws == 1 && Ct::k.e.generation == 0u && g_calls == 0);
    CHECK(Ct::status(&h) == ESP_OK && h.state == DEVUI_HISTORY_OFFLINE && h.pending && h.next - h.first == 1u);
    CHECK(h.series == 0x5A5A5A5Au);
    CHECK(Ct::publish(&thermostat_contract, &s) == ESP_OK && g_draws == 1); /* one series for the boot */
    CHECK(Ct::publish(&APP, &s) == ESP_ERR_INVALID_ARG);                    /* one contract per firmware */
    g_now += thermostat_contract.rates.history_every;
    CHECK(Ct::publish(&thermostat_contract, &s) == ESP_OK);
    CHECK(Ct::status(&h) == ESP_OK && h.next - h.first == 2u && h.used >= 6u);
    CHECK(g_seen.empty()); /* the SDK's own buffer tells no event */

    begin(); /* and with a connection, its owner's generation */
    g_conn->owner_gen = 7;
    CHECK(Ct::publish(&thermostat_contract, &s) == ESP_OK && Ct::k.e.generation == 7u);
}

void inside_sample(const devui_event_t *ev)
{
    const ThermostatState s = state_of(30.0f);
    devui_history_status_t h;
    size_t used = 1;
    CHECK(g_calls == 1); /* a delay() here runs no turn of the SDK */
    g_now += 10u * APP.rates.history_every;
    CHECK(Ct::publish(&APP, &s) == ESP_ERR_INVALID_STATE);
    CHECK(Ct::flush(1000) == ESP_ERR_INVALID_STATE && g_turns == 0);
    CHECK(Ct::give(1, "x", 1, &used) == ESP_ERR_INVALID_STATE && used == 0);
    CHECK(Ct::status(&h) == ESP_OK);
    CHECK(memcmp(ev->history->record, g_seen.back().record.data(), ev->history->len) == 0);
}

void test_app_events()
{
    begin();
    g_running = true;
    g_in_event = inside_sample;
    const ThermostatState s = state_of(21.5f);
    CHECK(Ct::publish(&APP, &s) == ESP_OK && g_seen.size() == 1);
    const Seen a = g_seen[0]; /* a copy: the vector grows below */
    CHECK(a.type == DEVUI_EV_HISTORY_SAMPLE && a.record.size() == DEVUI_HISTORY_RECORD_HEADER + APP.sample_max);
    CHECK(a.h.series == 0x5A5A5A5Au && a.h.series == Ct::k.e.series && a.h.number + 1u == Ct::k.e.next);
    const int16_t t = static_cast<int16_t>(a.record[28] | a.record[29] << 8);
    CHECK(t == 2150);
    CHECK(Ct::publish(&APP, &s) == ESP_OK && g_seen.size() == 2); /* the event's end freed publish(); its time came */
    CHECK(g_seen[1].h.number == a.h.number + 1u);
    CHECK(Ct::publish(&APP, &s) == ESP_OK && g_seen.size() == 3);

    g_in_event = nullptr;
    CHECK(Ct::publish(&APP, &s) == ESP_OK && g_seen.size() == 4);
    CHECK(Ct::publish(&APP, &s) == ESP_OK && g_seen.size() == 4); /* not the time yet: no event */

    devui_contract_ask_t ask = {};
    ask.series = 3;
    ask.after = 40;
    ask.bytes = 500;
    ask.id = 8;
    Ct::k.port->want(nullptr, &ask);
    CHECK(g_seen.back().type == DEVUI_EV_HISTORY_WANT && g_seen.back().h.series == 3 && g_seen.back().h.number == 40 &&
          g_seen.back().h.bytes == 500 && g_seen.back().h.id == 8 && g_seen.back().h.record == nullptr);
    Ct::k.port->stored(nullptr, 3, 44, true);
    CHECK(g_seen.back().type == DEVUI_EV_HISTORY_STORED && g_seen.back().h.series == 3 && g_seen.back().h.number == 44 &&
          g_seen.back().h.stored);
    Ct::k.port->stored(nullptr, 3, 45, false);
    CHECK(!g_seen.back().h.stored);
}

void test_give()
{
    const ThermostatState s = state_of(21.5f);
    const uint8_t rec[40] = {0};
    size_t used = 7;
    begin();
    g_running = true;
    CHECK(Ct::give(1, rec, sizeof rec, &used) == ESP_ERR_NOT_FOUND && used == 0); /* nothing published */
    CHECK(Ct::publish(&thermostat_contract, &s) == ESP_OK);
    CHECK(Ct::give(1, rec, sizeof rec, &used) == ESP_ERR_NOT_FOUND); /* the SDK's own buffer */
    begin();
    g_running = true;
    CHECK(Ct::publish(&APP, &s) == ESP_OK);
    fake_engine();
    CHECK(Ct::give(1, nullptr, 4, &used) == ESP_ERR_INVALID_ARG);
    g_give = DEVUI_CONTRACT_GIVE_BUILT;
    CHECK(Ct::give(5, rec, sizeof rec, &used) == ESP_OK && used == 20 && g_give_id == 5 && g_give_len == 40);
    CHECK(Ct::give(5, rec, sizeof rec, nullptr) == ESP_OK);
    g_give = DEVUI_CONTRACT_GIVE_END;
    CHECK(Ct::give(5, nullptr, 0, &used) == ESP_OK && used == 0);
    g_give = DEVUI_CONTRACT_GIVE_LATER;
    CHECK(Ct::give(5, rec, sizeof rec, &used) == ESP_ERR_INVALID_STATE);
    g_give = DEVUI_CONTRACT_GIVE_BAD;
    CHECK(Ct::give(5, rec, sizeof rec, &used) == ESP_ERR_INVALID_ARG && used == 20); /* what to skip */
    g_give = DEVUI_CONTRACT_GIVE_BUILT;
    g_sys = true;
    CHECK(Ct::give(5, rec, sizeof rec, &used) == ESP_ERR_INVALID_STATE);
    g_sys = false;
    g_running = false;
    CHECK(Ct::give(5, rec, sizeof rec, &used) == ESP_ERR_INVALID_STATE);
}

void answered_after_5()
{
    if (g_turns == 5) {
        g_missing = false;
        g_engine.pending = false;
    }
}

void test_flush_and_status()
{
    const ThermostatState s = state_of(21.5f);
    devui_history_status_t h;
    begin();
    CHECK(Ct::publish(&thermostat_contract, &s) == ESP_OK);
    fake_engine();
    g_engine.mode = DEVUI_CONTRACT_MODE_ALL;
    g_engine.pending = g_missing = true;
    g_engine.first = 1, g_engine.unsent = 2, g_engine.next = 3;
    g_engine.used = 4, g_engine.dropped = 5, g_engine.refused = 6;
    CHECK(Ct::status(&h) == ESP_OK && h.state == DEVUI_HISTORY_ON && h.pending && h.series == 9 && h.first == 1 &&
          h.unsent == 2 && h.next == 3 && h.used == 4 && h.dropped == 5 && h.refused == 6);
    g_in_turn = answered_after_5;
    CHECK(Ct::flush(1000) == ESP_OK && g_turns == 5);

    g_in_turn = nullptr;
    g_turns = 0;
    g_missing = g_engine.pending = true;
    CHECK(Ct::flush(100) == ESP_ERR_TIMEOUT && g_turns == 10);
    g_turns = g_asked = 0;
    g_busy = true; /* in a callback: it asks, and no more */
    CHECK(Ct::flush(100) == ESP_ERR_TIMEOUT && g_turns == 0 && g_asked == 1);
    g_busy = false;
    g_sys = true;
    CHECK(Ct::flush(100) == ESP_ERR_INVALID_STATE && g_asked == 1);
    g_sys = false;

    Ct::sampling = true; /* inside DEVUI_EV_HISTORY_SAMPLE */
    CHECK(Ct::flush(100) == ESP_ERR_INVALID_STATE && g_asked == 1);
    Ct::sampling = false;

    g_missing = false; /* offline: no answer will come, and some sample has none */
    g_engine.mode = DEVUI_CONTRACT_MODE_OFFLINE;
    CHECK(Ct::flush(100) == ESP_ERR_INVALID_STATE && g_turns == 0);
    CHECK(Ct::status(&h) == ESP_OK && h.state == DEVUI_HISTORY_OFFLINE);
    g_engine.mode = DEVUI_CONTRACT_MODE_SCREEN;
    CHECK(Ct::status(&h) == ESP_OK && h.state == DEVUI_HISTORY_WAITING);
    g_engine.mode = DEVUI_CONTRACT_MODE_DATA;
    CHECK(Ct::status(&h) == ESP_OK && h.state == DEVUI_HISTORY_WAITING);
    g_engine.series = 0; /* a contract with no history */
    CHECK(Ct::status(&h) == ESP_ERR_NOT_FOUND && Ct::flush(100) == ESP_OK);
}

void test_restart()
{
    const ThermostatState s = state_of(21.5f);
    begin();
    CHECK(!Restart::ready());
    CHECK(!Restart::waits()); /* stopped */
    g_running = g_online = true;
    CHECK(!Restart::waits() && !g_state.restart_due && !Restart::ready()); /* no contract: at once, as before */

    CHECK(Ct::publish(&thermostat_contract, &s) == ESP_OK);
    fake_engine();
    CHECK(!Restart::waits()); /* nothing to wait for */
    g_missing = true;
    g_sys = true;
    CHECK(!Restart::waits()); /* the system's context */
    g_sys = false;
    g_now = 0x1FFFF; /* the low half of millis() turns over in the wait */
    CHECK(Restart::waits() && !Restart::ready());
    g_now += 1000;
    CHECK(Restart::waits()); /* asked again: the same wait, not a new one */
    g_now += 3999;
    CHECK(!Restart::ready());
    g_missing = false; /* the cloud answered for all */
    CHECK(Restart::ready());
    g_missing = true;
    CHECK(!Restart::ready());
    g_online = false; /* or the connection fell */
    CHECK(Restart::ready());
    g_online = true;
    g_running = false; /* or the app stopped the SDK */
    CHECK(Restart::ready());
    g_running = true;
    g_now += 1; /* or the time is over */
    CHECK(Restart::ready());
}

} // namespace

int main()
{
    g_conn = new devui_conn_t();
    test_publish();
    test_app_events();
    test_give();
    test_flush_and_status();
    test_restart();
    delete g_conn;
    if (failures != 0) {
        std::fprintf(stderr, "test_contract8266: %d failure(s)\n", failures);
        return 1;
    }
    std::puts("test_contract8266: ok");
    return 0;
}

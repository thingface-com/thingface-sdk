/* The port of the ESP8266 for a schema (arduino/src/devui_8266_contract.h, Thing) on the PC: Host, over a connection of the core
 * (../thing_cloud.h) and with counters of the test's, for test_thing8266.cpp and ../thing/real8266.cpp. In one file of the
 * program. */
#ifndef THING8266_HOST_H
#define THING8266_HOST_H

#include <cstdio>
#include <cstring>

#include "../thing_cloud.h"
#include "devui_8266_contract.h"

namespace {

struct State {
    devui_conn_contract_t *contract;
    bool restart_due;
    uint16_t restart_ms;
};

State g_state;
bool g_running, g_sys;
int g_calls, g_turns, g_clashes, g_late, g_others, g_wipes, g_samples;
void (*g_in_turn)();

void sdk_turn()
{
    if (g_calls == 0 && g_running) {
        devui_conn_tick(c);
    }
}

struct Host {
    struct Call {
        Call() { g_calls++; }
        ~Call() { g_calls--; }
    };
    static State &st() { return g_state; }
    static devui_conn_t *conn() { return c; }
    static bool running() { return g_running; }
    static bool online() { return g_running; }
    static bool from_sys() { return g_sys; }
    static bool busy() { return g_calls > 0; }
    static void turn()
    {
        g_turns++;
        f.now += 10;
        if (g_in_turn != nullptr) {
            g_in_turn();
        }
        sdk_turn();
    }
    static uint32_t ms() { return static_cast<uint32_t>(f.now); }
    static const devui_conn_contract_port_t *port() { return nullptr; }
    static const devui_thing_port_t *thing_port();
    static void thing_clash() { g_clashes++; }
    static void thing_late() { g_late++; }
    static void thing_abi() { g_others++; }
    static void wipe() { g_wipes++; }
    static void random(uint8_t *p, size_t n) { memset(p, 9, n); }
    static void emit(const devui_event_t *ev)
    {
        CHECK(g_calls == 1 && ev->type == DEVUI_EV_HISTORY_SAMPLE);
        g_samples++;
    }
};
typedef devui8266::Contract<Host> Ct;
typedef devui8266::Thing<Host> Th;

const devui_thing_port_t *Host::thing_port()
{
    static const devui_thing_port_t PORT = {
        {nullptr, k_now, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, Ct::on_record, Ct::on_want, Ct::on_stored},
        Th::reply, Th::emit, Th::wake_sdk, nullptr, Th::published, Th::wipe};
    return &PORT;
}

const char *g_key, *g_version;
devui_err_t g_start = ESP_OK;
devui_err_t start_(const devui_config_t *k)
{
    g_key = k->project_key;
    g_version = k->fw_version;
    if (g_start != ESP_OK) {
        return g_start;
    }
    CHECK(devui_conn_init(c, &hal, &cfg, &ev) == DEVUI_OK);
    devui_conn_contract_attach(c, g_state.contract);
    g_running = true;
    return ESP_OK;
}

} // namespace

extern "C" devui_err_t devui_send(uint16_t s, const void *data, size_t len, uint32_t flags)
{
    Host::Call call;
    (void)call;
    return devui_conn_send(c, s, static_cast<uint8_t>(flags), static_cast<const uint8_t *>(data), len) == DEVUI_OK ? ESP_OK : ESP_FAIL;
}

#endif

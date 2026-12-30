#ifndef DEVUI_8266_CONTRACT_H
#define DEVUI_8266_CONTRACT_H

/* The binary contract of the screen and the history on the ESP8266 (contrato-1.md, P95; devui_conn_contract.h): what
 * devui.h's calls do there, apart from the chip so the PC runs it (tests/arduino/test_contract8266.cpp). One thread, so
 * no lock (devui_conn_contract.h takes NULL), and no admission to share: a send goes straight to the core's queue.
 *
 * Host is the port (devui_esp8266.cpp, CtHost), all of it static:
 *   st()            the port's state: contract (devui_conn_contract_t *), restart_due (bool), restart_ms (uint16_t)
 *   conn()          the connection; nullptr before the first devui_start
 *   running()       the SDK is started; online(): and the connection is up
 *   from_sys()      the call comes from the system's context, where the core is out of reach
 *   busy()          inside a callback or an app's call: no turn of the SDK can run under it
 *   turn()          a delay(), where the SDK's turns run
 *   ms()            millis()
 *   port()          the table for the core: no lock, the HAL's clock, and on_record, on_want, on_stored of here (in the
 *                   flash: the compiler puts no table of a template there, so it is the port's)
 *   random(p, n)    the common RNG: the series and the number are no secret
 *   emit(ev)        the app's event callback
 *   Call            as InCall: while one lives, no turn of the SDK runs
 * and for a schema of format 2 (Thing, below):
 *   thing_port()    the table for devui_conn_thing.h: the same, and Thing's own reply, emit, wake_sdk and published, in the
 *                   flash too
 *   thing_clash()   the log of a second schema in the same firmware
 *   thing_late()    the log of a begin with the SDK running already
 *   thing_abi()     the log of a sketch compiled for another SDK's schema
 *   wipe()          zeroes what the way in has past its end: a message moved up leaves a copy there
 *
 * WHO LINKS WHAT. Only publish() names the engine and its memory (k): a sketch that never publishes links neither, and
 * everything else reaches them by State::contract, which stays nullptr there. The same with Thing::begin and its t. */

#include <string.h>

#include "devui/devui.h"
#include "devui/devui_conn_contract.h"
#include "devui/devui_conn_thing.h"

namespace devui8266 {

static_assert(DEVUI_HISTORY_RECORD_HEADER == DEVUI_CONTRACT_RECORD_HEADER, "the record of devui.h and the engine's");

template <typename Host> struct Contract {
    static devui_conn_contract_t k;
    /* "buffer": "app": the sample the publish() in progress made, stable until the next one, and its bytes */
    static const uint8_t *rec;
    static uint32_t rec_len;
    static bool sampling; /* the app is in DEVUI_EV_HISTORY_SAMPLE, inside its own publish() */

    static void event(devui_event_type_t type, const devui_history_t *h)
    {
        devui_event_t ev;
        memset(&ev, 0, sizeof ev);
        ev.type = type;
        ev.history = h;
        Host::emit(&ev);
    }

    static void on_record(void *ctx, const uint8_t *record, uint32_t len)
    {
        (void)ctx;
        rec = record; /* told by publish(), once the engine is done with it */
        rec_len = len;
    }

    static void on_want(void *ctx, const devui_contract_ask_t *ask)
    {
        devui_history_t h = {};
        (void)ctx;
        h.series = ask->series;
        h.number = ask->after;
        h.bytes = ask->bytes;
        h.id = ask->id;
        event(DEVUI_EV_HISTORY_WANT, &h);
    }

    static void on_stored(void *ctx, uint32_t series, uint32_t last, bool stored)
    {
        devui_history_t h = {};
        (void)ctx;
        h.series = series;
        h.number = last;
        h.stored = stored;
        event(DEVUI_EV_HISTORY_STORED, &h);
    }

    /* After a publish(): the event of the sample it made, if it made one. The caller holds a Call. */
    static void tell()
    {
        if (rec != nullptr) {
            devui_history_t h = {};
            h.record = rec;
            h.len = rec_len;
            h.series = devui_get_u32(rec + 4); /* devui_contract.h, the record's format */
            h.number = devui_get_u32(rec + 8);
            rec = nullptr;
            sampling = true;
            event(DEVUI_EV_HISTORY_SAMPLE, &h);
            sampling = false;
        }
    }

    /* The state is copied here and leaves at the SDK's next turn, after loop() or in a delay(): nothing waits. Before
     * devui_start too, and while stopped or offline: the samples go on. */
    static devui_err_t publish(const devui_contract_t *c, const void *state)
    {
        if (c == nullptr || state == nullptr) {
            return ESP_ERR_INVALID_ARG;
        }
        if (Host::from_sys() || sampling) {
            return ESP_ERR_INVALID_STATE;
        }
        typename Host::Call call; /* a delay() in the event of a sample runs no turn of the SDK */
        (void)call;
        if (Host::st().contract == nullptr) {
            uint32_t r[2];
            Host::random(reinterpret_cast<uint8_t *>(r), sizeof r);
            if (devui_conn_contract_init(&k, c, Host::port(), r[0], static_cast<uint16_t>(r[1] & 0xFFFFu),
                                         Host::conn() != nullptr ? Host::conn()->owner_gen : 0u) != DEVUI_OK) {
                return ESP_ERR_INVALID_ARG;
            }
            Host::st().contract = &k; /* the port's turn and its devui_start hand it to the connection */
        }
        rec = nullptr;
        if (devui_conn_contract_publish(&k, c, state) != DEVUI_OK) {
            return ESP_ERR_INVALID_ARG;
        }
        tell();
        return ESP_OK;
    }

    static devui_err_t status(devui_history_status_t *out)
    {
        devui_conn_contract_t *c = Host::st().contract;
        devui_contract_status_t s;
        if (out == nullptr) {
            return ESP_ERR_INVALID_ARG;
        }
        memset(out, 0, sizeof *out);
        if (c == nullptr) {
            return ESP_ERR_NOT_FOUND;
        }
        c->ops->status(c, &s); /* straight from the engine: there may be no connection yet */
        if (s.series == 0u) {  /* never 0 with a history */
            return ESP_ERR_NOT_FOUND;
        }
        out->state = s.mode == DEVUI_CONTRACT_MODE_ALL       ? DEVUI_HISTORY_ON
                     : s.mode == DEVUI_CONTRACT_MODE_OFFLINE ? DEVUI_HISTORY_OFFLINE
                                                             : DEVUI_HISTORY_WAITING;
        out->pending = s.pending;
        out->series = s.series;
        out->first = s.first;
        out->unsent = s.unsent;
        out->next = s.next;
        out->used = s.used;
        out->dropped = s.dropped;
        out->refused = s.refused;
        return ESP_OK;
    }

    /* The wait is made of the SDK's turns; inside a callback there are none, and it only asks. */
    static devui_err_t flush(uint32_t timeout_ms)
    {
        const uint32_t t0 = Host::ms();
        devui_conn_contract_t *c = Host::st().contract;
        devui_history_status_t now;
        if (Host::from_sys() || sampling) {
            return ESP_ERR_INVALID_STATE;
        }
        if (c == nullptr) {
            return ESP_OK;
        }
        while (c->ops->flush(c, true)) { /* true while an answer is missing */
            if (Host::busy() || Host::ms() - t0 >= timeout_ms) {
                return ESP_ERR_TIMEOUT;
            }
            Host::turn();
        }
        return status(&now) == ESP_OK && now.pending ? ESP_ERR_INVALID_STATE : ESP_OK;
    }

    static devui_err_t give(uint32_t id, const void *records, size_t len, size_t *used)
    {
        devui_conn_contract_t *c = Host::st().contract;
        devui_contract_give_t g;
        uint32_t took = 0;
        if (used != nullptr) {
            *used = 0;
        }
        if (records == nullptr && len > 0) {
            return ESP_ERR_INVALID_ARG;
        }
        if (c == nullptr || !c->e.c->history_app) {
            return ESP_ERR_NOT_FOUND;
        }
        if (!Host::running() || Host::from_sys() || sampling) {
            return ESP_ERR_INVALID_STATE;
        }
        {
            typename Host::Call call;
            (void)call;
            g = devui_conn_contract_give(Host::conn(), id, static_cast<const uint8_t *>(records),
                                         static_cast<uint32_t>(len), &took);
        }
        if (used != nullptr) {
            *used = took;
        }
        return g == DEVUI_CONTRACT_GIVE_BUILT || g == DEVUI_CONTRACT_GIVE_END ? ESP_OK
               : g == DEVUI_CONTRACT_GIVE_BAD                                  ? ESP_ERR_INVALID_ARG
                                                                               : ESP_ERR_INVALID_STATE;
    }
};

template <typename Host> devui_conn_contract_t Contract<Host>::k;
template <typename Host> const uint8_t *Contract<Host>::rec;
template <typename Host> uint32_t Contract<Host>::rec_len;
template <typename Host> bool Contract<Host>::sampling;

/* A schema of format 2 (contrato-2.md): devui_thing.h's calls. The SDK's turns run between the sketch's loops and inside its
 * delays, those of its own functions included, and so a request may come while another is being served; what a loop published
 * and answered enters the way out in that same loop. */
template <typename Host> struct Thing {
    static devui_thing_t t;
    static const devui_thing_contract_t *c; /* nullptr until begin() made the engine */

    static int reply(void *ctx, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
    {
        (void)ctx;
        return devui_conn_reply(Host::conn(), conn, session, id, flags, data, len);
    }

    static bool emit(void *ctx, bool cloud, const uint8_t *data, size_t len)
    {
        (void)ctx;
        return cloud && devui_conn_thing_fits(Host::conn()->txq_len, len + DEVUI_CONN_TXQ_HDR) &&
               devui_send(DEVUI_ALL, data, len, 0) == ESP_OK; /* there are no pages but the cloud's */
    }

    static void wake_sdk(void *ctx)
    {
        (void)ctx;
        if (Host::running() && !Host::busy() && Host::conn()->contract == &t.k) {
            typename Host::Call call;
            (void)call;
            t.k.ops->turn(&t.k, Host::conn());
        }
    }

    static void published(void *ctx)
    {
        (void)ctx;
        typename Host::Call call; /* a delay() in the event of a sample runs no turn of the SDK */
        (void)call;
        Contract<Host>::tell();
    }

    static void wipe(void *ctx)
    {
        (void)ctx;
        Host::wipe();
    }

    static devui_err_t begin(const devui_thing_contract_t *contract, const struct devui_thing_options *o,
                             devui_err_t (*start)(const devui_config_t *cfg), const devui_config_t &standard)
    {
        devui_config_t cfg = standard;
        if (contract == nullptr || o == nullptr) {
            return ESP_ERR_INVALID_ARG;
        }
        if (!devui_thing_abi_ok(o)) {
            Host::thing_abi();
            return ESP_ERR_INVALID_ARG;
        }
        if (Host::from_sys()) {
            return ESP_ERR_INVALID_STATE;
        }
        if (Host::running()) { /* the HELLO that announces the schema may have gone */
            Host::thing_late();
            return ESP_ERR_INVALID_STATE;
        }
        if (c != contract && (c != nullptr || Host::st().contract != nullptr)) {
            Host::thing_clash();
            return ESP_ERR_INVALID_STATE;
        }
        if (c == nullptr) {
            uint32_t r[2];
            Host::random(reinterpret_cast<uint8_t *>(r), sizeof r);
            if (devui_conn_thing_init(&t, contract, Host::thing_port(), r[0], static_cast<uint16_t>(r[1] & 0xFFFFu),
                                      Host::conn() != nullptr ? Host::conn()->owner_gen : 0u) != DEVUI_OK) {
                return ESP_ERR_INVALID_ARG;
            }
            c = contract;
            Host::st().contract = &t.k; /* devui_start hands it to the connection, before the HELLO */
        }
        if (o->config != nullptr) {
            cfg = *static_cast<const devui_config_t *>(o->config);
        }
        cfg.project_key = o->key != nullptr ? o->key : cfg.project_key;
        cfg.fw_version = devui_thing_version(cfg.fw_version, o, nullptr);
        return start(&cfg);
    }

    /* True: it served a request. From the system's context, or inside the event of a sample: nothing. */
    static bool loop(const devui_thing_contract_t *contract)
    {
        return contract != nullptr && contract == c && !Host::from_sys() && !Contract<Host>::sampling && devui_conn_thing_loop(&t);
    }

    static void wait(const devui_thing_contract_t *contract, uint32_t wait_ms)
    {
        const uint32_t t0 = Host::ms();
        if (loop(contract)) {
            return;
        }
        /* inside a function of the program it only sleeps: what waits there is for the loop that called it */
        while (Host::ms() - t0 < wait_ms) {
            Host::turn();
            if (contract == c && c != nullptr && !t.looping && devui_conn_thing_waiting(&t) && loop(contract)) {
                return;
            }
        }
    }

    static bool send(const devui_thing_contract_t *contract, uint8_t action, const void *params)
    {
        return contract != nullptr && contract == c && !Host::from_sys() && devui_conn_thing_emit(&t, action, params);
    }

    static bool done(const devui_thing_contract_t *contract, uint8_t action, uint16_t answer, const void *returns)
    {
        return contract != nullptr && contract == c && !Host::from_sys() && devui_conn_thing_done(&t, action, answer, returns);
    }
};

template <typename Host> devui_thing_t Thing<Host>::t;
template <typename Host> const devui_thing_contract_t *Thing<Host>::c;

/* The restart the SDK chose (an update): the samples go first, for at most this long. Apart from Contract: the port's
 * loop calls it, with or without a contract. */
constexpr uint32_t HISTORY_FLUSH_MS = 5000u;

template <typename Host> struct ContractRestart {
    /* True: samples still wait for the cloud. They go now, and ready() says when to restart. */
    static bool waits()
    {
        if (Host::st().restart_due) {
            return true;
        }
        /* from the system's context the core is out of reach: the restart is at once, as before */
        if (!Host::running() || Host::from_sys() || !devui_conn_contract_flush(Host::conn())) {
            return false;
        }
        Host::st().restart_ms = static_cast<uint16_t>(Host::ms() & 0xFFFFu);
        Host::st().restart_due = true;
        return true;
    }

    /* At the end of each turn: the restart waited, and the cloud answered for all of them, the connection fell or the
     * time is over */
    static bool ready()
    {
        if (!Host::st().restart_due) {
            return false;
        }
        const uint16_t gone = static_cast<uint16_t>((Host::ms() - Host::st().restart_ms) & 0xFFFFu);
        return !Host::running() || !Host::online() || gone >= HISTORY_FLUSH_MS || !devui_conn_contract_flush(Host::conn());
    }
};

} // namespace devui8266

#endif /* DEVUI_8266_CONTRACT_H */

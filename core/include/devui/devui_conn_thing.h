#ifndef DEVUI_CONN_THING_H
#define DEVUI_CONN_THING_H

/* A schema of format 2 on the device's connection (contrato-2.md): the queue of the requests between the SDK's task and the
 * program's, their deadlines, the program's functions and the answers. The screen and the history are format 1's engine, as
 * they were: devui_thing_t begins with its devui_conn_contract_t, and the connection follows that one pointer.
 *
 * WHO LINKS WHAT. As in devui_conn_contract.h: devui_conn.c only follows the pointer that devui_conn_thing_init fills, so a
 * port names what is here ONLY from its devui_thing_*, which the generated header alone calls. A firmware in JSON or with a
 * contract of format 1 has nothing of it.
 *
 * TASKS. The program's: devui_conn_thing_loop, _emit, _done and _waiting, always the same task. The SDK's: whatever the
 * connection calls, by the table. With one thread both are it, and a delay() inside a function of the program may run the
 * SDK under it. The lock is the port's of devui_conn_contract.h, taken in here in short steps, and never held while a
 * function of the program or of the port runs. */

#include "devui/devui_conn_contract.h"
#include "devui/devui_local.h"
#include "devui/devui_thing.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Const and static, as the one it begins with; on the ESP8266 it may be PROGMEM. The ctx of each call is contract.ctx. */
typedef struct {
    devui_conn_contract_port_t contract; /* first: `k.port` is this one too */
    /* The SDK's task. The answer to the request `id` that `session` made on the connection `conn`, of the cloud or of a page
     * of the board itself, by the number. DEVUI_OK; DEVUI_ERR_QUEUE_FULL or DEVUI_ERR_QUOTA to be asked again at the next
     * turn, for up to 1.5 s; any other error is the end of it. */
    int (*reply)(void *ctx, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len);
    /* The program's task. An action to the pages, a DATA with no flags: to every page of the cloud and of the board itself,
     * or with `cloud` false only to these. True when it went, or is on its way. To the cloud only what devui_conn_thing_fits. */
    bool (*emit)(void *ctx, bool cloud, const uint8_t *data, size_t len);
    /* The program's task: there is something for the SDK's next turn. With one thread, that turn. */
    void (*wake_sdk)(void *ctx);
    /* The SDK's task: a request came, for the program's next loop. NULL: nobody sleeps. */
    void (*wake_program)(void *ctx);
    /* The program's task, after each publish(), with no lock: with buffer "app", the place to tell of the sample that
     * `record` brought. NULL: there is none to tell. */
    void (*published)(void *ctx);
    /* The SDK's task, after each request: its bytes were zeroed where the connection got them, for a parameter may be a
     * password. A port that has them in one more place, or that left them behind when it moved what came after, zeroes that
     * too, here or as soon as it is out of the message. NULL: it has none. */
    void (*wipe)(void *ctx);
} devui_thing_port_t;

/* The pages the board itself serves have sessions of their own; the ESP8266 serves none. */
#if defined(DEVUI_PROFILE_8266) && DEVUI_PROFILE_8266
#define DEVUI_THING_SESSIONS DEVUI_RX_MAX_SESSIONS
#else
#define DEVUI_THING_SESSIONS (DEVUI_RX_MAX_SESSIONS + DEVUI_LOCAL_TABS_MAX)
#endif

/* The actions to the front (devui_conn_thing_emit) have a pace of their own, for the first program of anyone calls one at each
 * turn of a loop that never sleeps. They go up to 5 a second, 10 at once: an ESP32-S3 sends some 16 messages a second in all on
 * a Wi-Fi where each one waits for the one before. Where the cloud takes fewer than 20 messages a second in a DATA it is 7 at
 * once, and never more than half of the messages and of the bytes that it takes: the rest is for the answers, and for the state
 * where it goes in one. What is above it does not go, is not kept for later, and the log says so, once a minute. A last part of
 * what goes at once is only for an action that was quiet, so that one called without end does not silence the others.
 * Places of that pace, by the action's number: two that share one share it too. */
#define DEVUI_THING_EMITS 8u

/* And of the send queue a port gives them the half, unless it is empty: the state always has the rest. used: the bytes in it and
 * on their way to it; need: the message's, with its header. */
static inline bool devui_conn_thing_fits(size_t used, size_t need)
{
    return used == 0 || used + need <= DEVUI_CONN_TXQ / 2u;
}

typedef struct {
    uint16_t session; /* 0: free */
    uint8_t role;
    uint8_t from;     /* DEVUI_SCHEMA_PEOPLE or _API, 0 of another device; and 0x80 with a user */
    uint8_t user[8];
} devui_thing_session_t;

/* All of it the core's. */
struct devui_thing {
    devui_conn_contract_t k; /* first */
    const devui_thing_def_t *def;
    devui_thing_session_t sessions[DEVUI_THING_SESSIONS];
    uint16_t used;  /* bytes of the queue */
    uint8_t want;   /* the last WANT_ACTIONS of this connection */
    bool gate;      /* the schema let the readers send, and not the program: what is no action of theirs is refused */
    bool looping;   /* the program's task is in the loop */
    bool done_due;  /* devui_conn_thing_done since the last loop */
    /* of the actions to the front; the times are the low half of the port's clock */
    bool lost;           /* one did not go since the last line of the log */
    uint8_t lost_action;
    uint16_t msgs_per_s; /* of this connection's DATA; 0: no quota */
    uint32_t bytes_per_s;
    uint32_t tell_at;    /* when the next line may go */
    uint32_t paid_all;   /* until when what went is paid for: of all of them, the program's task's alone */
    uint32_t paid[DEVUI_THING_EMITS]; /* and of each */
};

/* Once, before devui_conn_contract_attach, which has to come before the HELLO. As devui_conn_contract_init: DEVUI_OK, or
 * DEVUI_ERR_INVALID. */
int devui_conn_thing_init(devui_thing_t *t, const devui_thing_contract_t *c, const devui_thing_port_t *port, uint32_t series,
                          uint16_t number, uint32_t generation);
/* The program's turn. True: it served a request, of the up to 8 of each turn, so a wait ends here and there may be more. Inside a
 * function of the program: nothing. */
bool devui_conn_thing_loop(devui_thing_t *t);
bool devui_conn_thing_waiting(devui_thing_t *t);
bool devui_conn_thing_emit(devui_thing_t *t, uint8_t action, const void *params);
bool devui_conn_thing_done(devui_thing_t *t, uint8_t action, uint16_t answer, const void *returns);
/* For `wipe` of a port: zeroes, even what is freed next. */
void devui_conn_thing_wipe(const uint8_t *data, size_t len);

/* For devui_thing_begin of each port: was the program compiled against this SDK's devui_thing.h? The log of the ones that were
 * not, and the firmware's version, with `project` the build system's own or NULL. */
static inline bool devui_thing_abi_ok(const struct devui_thing_options *o)
{
    return o != NULL && o->abi == DEVUI_THING_ABI;
}
#define DEVUI_THING_ABI_TEXT                                                                                                  \
    "o .h do esquema foi gerado ou compilado para outra versão do SDK do ThingFace: gere de novo com o devui deste SDK "       \
    "(devui schema gen) e compile o programa todo"
static inline const char *devui_thing_version(const char *config, const struct devui_thing_options *o, const char *project)
{
    return config != NULL && config[0] != '\0'               ? config
           : o->fw_version != NULL && o->fw_version[0] != '\0' ? o->fw_version
           : project != NULL && project[0] != '\0'            ? project
                                                              : o->built;
}

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_CONN_THING_H */

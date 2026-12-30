#ifndef DEVUI_CONN_CONTRACT_H
#define DEVUI_CONN_CONTRACT_H

/* The binary contract of the screen and the history (contrato-1.md, P95) on the device's connection: the engine of
 * devui_contract.h between the app's publish() and devui_conn. A port has little left to do: a lock, the app's events,
 * and the pages the board itself serves.
 *
 * WHO LINKS WHAT. devui_conn.c never names the engine: it only follows the pointer devui_conn_contract_attach gives it.
 * devui_conn_contract_init and devui_conn_contract_publish are the only two that bring the engine (~13 KB of flash) into a
 * firmware, so a port calls them ONLY from its publish(), and keeps the devui_conn_contract_t (static, 320 bytes
 * of RAM on the 32-bit chips) in that same file: a firmware that never publishes pays for neither. Every other call here is in
 * devui_conn.c, takes the connection, and does nothing without a contract.
 *
 * TASKS. "The SDK's task" is the one that calls devui_conn_tick and devui_conn_on_message.
 *   any task:          devui_conn_contract_publish, devui_conn_contract_init (once, before anyone sees the struct)
 *   the SDK's task:    everything else, and the callbacks `want`, `stored` and `local`
 * THE LOCK. The core takes the port's lock by itself, around each short step of the engine, and never holds it while it
 * calls the transport or the app: the port takes it nowhere. It must work between tasks (a mutex, a spinlock with the
 * other core, or nothing at all, NULL, where everything runs in one thread), and need not be recursive: no call into
 * here from inside `record`, the one callback that runs with the lock taken. Not from an interrupt. */

#include "devui/devui_conn.h"
#include "devui/devui_contract.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct devui_conn_contract_s devui_conn_contract_t;

/* What the port gives: const, alive while the contract is in use (static; on the ESP8266 it may be PROGMEM, which these
 * whole words are read from as they are). NULL in an optional one: as it says. */
typedef struct {
    void *ctx;
    /* the clock of hal.clock (monotonic ms), the same one: read with the lock taken, from any task */
    uint64_t (*now_ms)(void *ctx);
    /* the lock (above); NULL both: one thread */
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    /* The admission of the app's sends, on a port that takes them from another task and promises them room in the core's
     * send queue. tx_pending: the bytes promised and not yet in the queue. tx_take(need), before a message of the
     * contract enters the queue: under the port's admission lock, true and counted as promised when it still fits with
     * the queue and what is promised, else false; tx_done(need), after: no longer promised, for it counts in
     * devui_conn_t.txq_len by then. NULL the three: the sends go straight to the core. */
    size_t (*tx_pending)(void *ctx);
    bool (*tx_take)(void *ctx, size_t need);
    void (*tx_done)(void *ctx, size_t need);
    /* A message to every page the board itself serves (DATA with no TEXT; `state`: with STATE): devui_local_send with
     * session 0. True when it went. NULL: no local mode. */
    bool (*local)(void *ctx, const uint8_t *msg, size_t len, bool state);
    /* Buffer "app" (DEVUI_EV_HISTORY_SAMPLE, _WANT, _STORED). record: the new sample's record, to copy or queue at once,
     * inside publish() and WITH THE LOCK TAKEN. want: the core asks for records, answered by devui_conn_contract_give with
     * the same id. stored: the cloud answered up to `last` of `series`; the app may delete them, stored or not. */
    void (*record)(void *ctx, const uint8_t *record, uint32_t len);
    void (*want)(void *ctx, const devui_contract_ask_t *ask);
    void (*stored)(void *ctx, uint32_t series, uint32_t last, bool stored);
} devui_conn_contract_port_t;

/* The ways from devui_conn.c into the engine; the ports never use them. */
typedef struct {
    void (*attached)(devui_conn_contract_t *k, devui_conn_t *c, uint32_t series);
    void (*online)(devui_conn_contract_t *k, devui_conn_t *c, const uint8_t *quota);
    void (*offline)(devui_conn_contract_t *k);
    void (*owner)(devui_conn_contract_t *k, uint32_t generation, uint32_t series);
    /* Any session, and not only of a page: `kind` DEVUI_SESSION_KIND_*, and with `opened` the role and the user (8 bytes or
     * NULL), which are format 2's; in the vault mode, once it is ready. Session 0: one more, or one less, of the board's own
     * pages; the one it is comes by its number too, with the kind LOCAL. */
    void (*page)(devui_conn_contract_t *k, uint16_t session, bool opened, uint8_t role, uint8_t kind, const uint8_t *user);
    void (*want)(devui_conn_contract_t *k, uint8_t who);
    void (*frame)(devui_conn_contract_t *k, devui_conn_t *c, uint8_t type, const uint8_t *payload, size_t len);
    void (*refused)(devui_conn_contract_t *k, uint32_t retry_after_ms);
    void (*turn)(devui_conn_contract_t *k, devui_conn_t *c);
    bool (*flush)(devui_conn_contract_t *k, bool ask);
    void (*status)(devui_conn_contract_t *k, devui_contract_status_t *out);
    devui_contract_give_t (*give)(devui_conn_contract_t *k, devui_conn_t *c, uint32_t id, const uint8_t *records,
                                  uint32_t len, uint32_t *used);
    /* Only with a schema of format 2 (devui_conn_thing.h), NULL in format 1: a DATA that came on the connection `conn`. True: it
     * was the schema's, answered or refused there, and zeroed in its place; the app never sees it. */
    bool (*data)(devui_conn_contract_t *k, devui_conn_t *c, uint16_t session, uint32_t id, uint8_t flags, uint32_t conn,
                 const uint8_t *data, size_t len);
} devui_conn_contract_ops_t;

/* All of it the core's. */
struct devui_conn_contract_s {
    const devui_conn_contract_ops_t *ops;
    const devui_conn_contract_port_t *port;
    devui_contract_engine_t e;
    uint32_t sent_id;               /* the last id of a message of the contract; 0: none on this connection */
    uint8_t sent_gaps[31];          /* how far the one before it is, and so on back: 0 ends it */
    bool too_large;                 /* logged once: a message that does not fit even an empty queue */
    uint32_t tokens, tokens_at;     /* PUBLISH_QUOTA: thousandths of a message, and when they were counted */
    uint16_t per_s, largest;        /* PUBLISH_QUOTA; 0: this connection's cloud takes no PUBLISH */
    uint16_t pages[DEVUI_RX_MAX_SESSIONS]; /* the sessions that are pages of the cloud; 0: free */
    uint8_t result;                 /* the last CONTRACT_RESULT logged, + 1 */
    bool seen;                      /* attached once: the generation is the engine's */
    bool renewing;                  /* the connection was closed for the next one to announce the contract */
};

/* ---- the port's publish() ------------------------------------------------------------------------------------------- */

/* Once, at the first publish() of the firmware (under the port's own guard against two tasks in it at once), before
 * devui_conn_contract_attach. contract: the generated one, `<name>_contract`. series and number: random (hal.crypto's
 * random_common is enough); generation: devui_conn_t.owner_gen when the connection already exists, 0 otherwise.
 * DEVUI_OK; DEVUI_ERR_INVALID for a contract whose memories or rates break the rules (never a generated one). */
int devui_conn_contract_init(devui_conn_contract_t *k, const devui_contract_t *contract,
                             const devui_conn_contract_port_t *port, uint32_t series, uint16_t number, uint32_t generation);
/* The state now, a struct of the contract's type: copied, and a sample made when it is the time (`record`). Any task, as
 * often as it likes, before or after the connection. What it changes leaves at the next devui_conn_tick. DEVUI_OK;
 * DEVUI_ERR_INVALID for another contract than the one of the init: a firmware has one. */
int devui_conn_contract_publish(devui_conn_contract_t *k, const devui_contract_t *contract, const void *state);

/* ---- the port's loop (devui_conn.c; the SDK's task) ------------------------------------------------------------------- */

/* The contract is in use on this connection: after each devui_conn_init (which knows none), as soon as publish() made it,
 * and best before devui_conn_start, for the HELLO to announce it. Attached after the HELLO went, the core closes that
 * connection once it has nothing to send, and the next one, within 2 s, announces it. The same pointer again: nothing.
 * The local pages already open are told again after it. */
void devui_conn_contract_attach(devui_conn_t *c, devui_conn_contract_t *k);
/* A page the board itself serves opened or closed (each devui_local_events_t.session, and a devui_local_session_close,
 * which gives no event). */
void devui_conn_contract_local(devui_conn_t *c, bool opened);
/* A DATA of a local page: true when it was the request for the whole state (0xDF), which the app never sees. The pages of
 * the cloud are the core's. */
bool devui_conn_contract_local_data(devui_conn_t *c, uint8_t flags, const uint8_t *data, size_t len);
/* The same two events with what a schema of format 2 needs of them, besides the two above; with no schema, nothing. The
 * session of a page of the board itself, `user` 8 bytes or NULL; and its DATA, with the tab's own connection number: true
 * when it was a request of the schema, answered by the port's `reply`, and the app never sees it. */
void devui_conn_contract_local_session(devui_conn_t *c, uint16_t session, bool opened, const uint8_t *user);
bool devui_conn_contract_local_request(devui_conn_t *c, uint16_t session, uint32_t id, uint8_t flags, uint32_t conn,
                                       const uint8_t *data, size_t len);
/* Before a restart the SDK chose (an update): all the samples go now, and the cloud confirms. Called again until it is
 * false, with devui_conn_tick between, for up to 5 s: true while an answer is missing. False at once with no contract, no
 * history or nothing to send. */
bool devui_conn_contract_flush(devui_conn_t *c);
/* False without a contract. */
bool devui_conn_contract_status(devui_conn_t *c, devui_contract_status_t *out);
/* Buffer "app": records in the order they were kept, one after the other, in answer to `want` (its id); len 0: there are
 * no more. A block goes out of them: DEVUI_CONTRACT_GIVE_BUILT, *used bytes were taken, and the core asks for the
 * next ones by `want`; the others as in devui_contract.h: whatever did not go is asked for again. */
devui_contract_give_t devui_conn_contract_give(devui_conn_t *c, uint32_t id, const uint8_t *records, uint32_t len,
                                               uint32_t *used);
/* The cloud's time now, ms since 1970: its clock at the last CHALLENGE of this boot plus what passed since; 0: none yet
 * (devui_time_ms). It needs no contract. */
uint64_t devui_conn_time_ms(const devui_conn_t *c);

/* ---- between devui_conn.c and devui_conn_contract.c ------------------------------------------------------------------ */

/* Where the next message is built, and what fits: *size of the buffer, *room of the cloud's queue for a message (0:
 * nothing to the cloud now), *blocks whether a block may go. publish: in PUBLISH frames, else in DATA. */
uint8_t *devui_conn_contract_room(devui_conn_t *c, bool publish, size_t pending, uint32_t *size, uint32_t *room,
                                  bool *blocks);
/* frame: devui_contract_frame_t. DEVUI_OK when it went or is in the queue. */
int devui_conn_contract_put(devui_conn_t *c, uint8_t frame, bool state, const uint8_t *msg, size_t len);
/* ERROR 4405 to the session that sent the DATA `id`. */
void devui_conn_contract_forbid(devui_conn_t *c, uint16_t session, uint32_t id);

/* ---- between devui_conn_contract.c and devui_conn_thing.c --------------------------------------------------------------
 *
 * The functions of format 1's table: format 2's has the same ones, or its own around them. */
void devui_conn_contract_attached(devui_conn_contract_t *k, devui_conn_t *c, uint32_t series);
void devui_conn_contract_online(devui_conn_contract_t *k, devui_conn_t *c, const uint8_t *quota);
void devui_conn_contract_offline(devui_conn_contract_t *k);
void devui_conn_contract_owner(devui_conn_contract_t *k, uint32_t generation, uint32_t series);
void devui_conn_contract_page(devui_conn_contract_t *k, uint16_t session, bool opened, uint8_t role, uint8_t kind,
                              const uint8_t *user);
void devui_conn_contract_want(devui_conn_contract_t *k, uint8_t who);
void devui_conn_contract_frame(devui_conn_contract_t *k, devui_conn_t *c, uint8_t type, const uint8_t *payload, size_t len);
void devui_conn_contract_refused(devui_conn_contract_t *k, uint32_t retry_after_ms);
void devui_conn_contract_turn(devui_conn_contract_t *k, devui_conn_t *c);
bool devui_conn_contract_flushing(devui_conn_contract_t *k, bool ask);
void devui_conn_contract_numbers(devui_conn_contract_t *k, devui_contract_status_t *out);
devui_contract_give_t devui_conn_contract_given(devui_conn_contract_t *k, devui_conn_t *c, uint32_t id, const uint8_t *records,
                                                uint32_t len, uint32_t *used);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_CONN_CONTRACT_H */

#ifndef DEVUI_H
#define DEVUI_H

/* The public API of the SDK on a computer (Linux and Windows): a program that is a device of ThingFace, as a board is.
 * The functions, the structs and the values are the ones of the ESP32's devui.h; tests/test_pc_api.py compares the two
 * headers. What differs is only what the machine is: the configuration (a data folder in place of the flash), the names of
 * the errors, and nothing of Wi-Fi, of eFuse nor of the update of the firmware.
 *
 * One device per process. The library keeps one connection and one identity; two devices are two programs, each with
 * a data folder of its own.
 *
 * Threads. Everything runs in the SDK's own thread, which owns the connection. The callbacks (devui_on_message,
 * devui_on_event) run in that thread too: they must be short and must not block (copy what they need and hand it to the
 * program's own threads). The functions may be called from any thread, and from inside a callback; never from a signal
 * handler, nor in the child of a fork() (exec there, or fork before devui_start). Most of them wait for the SDK's thread
 * (all but the devui_direct_ ones, devui_send, devui_reply, devui_reply_read_only, devui_call, devui_session_close, devui_session_info, devui_status, devui_get_prefs,
 * devui_publish, devui_time_ms, devui_device_id and devui_version): never call one of those holding what a callback may wait for (a mutex it takes), as
 * each would wait for the other for ever.
 *
 * What may change in a later version (the API only grows). A program compiled with this header runs with a later library:
 *   - new functions, new values at the end of an enum and new #defines come; none goes nor changes its value;
 *   - devui_config_t grows at the end: struct_size tells the library which one the program was compiled with (an older
 *     library refuses a field it does not know, when it is not zero, instead of ignoring it);
 *   - the structs the SDK hands to a callback (devui_msg_t, devui_event_t, devui_call_result_t, devui_db_result_t,
 *     devui_fetch_event_t, devui_direct_event_t) grow at the end: read them through the pointer, never keep an array of them by its size;
 *   - the structs the program allocates and the SDK fills or reads (devui_session_info_t, devui_prefs_t,
 *     devui_fetch_request_t, devui_fetch_header_t) never change: more of them comes in a new function.
 *
 * Errors (devui_err_t), the same meaning in every function; the values are the ESP-IDF's, so a log reads the same:
 *   DEVUI_OK               done (for devui_send and devui_reply: copied to the queue; the cloud has not seen it yet)
 *   DEVUI_E_INVALID_ARG    a NULL that may not be, a session out of 1..0x7FFF (or of 0x8000..0xFFFE, the local page's),
 *                          an option bit this version does not know, a bundle_sig of other than 72 bytes, or devui_reply
 *                          to a message that is not a request
 *   DEVUI_E_INVALID_STATE  not now: the SDK is stopped (or already running, for devui_start), offline (devui_send), or no
 *                          button window open (devui_pair_confirm)
 *   DEVUI_E_NO_MEM         the send queue is full: wait for DEVUI_EV_TX_READY and send again; or no memory
 *   DEVUI_E_INVALID_SIZE   a message above the largest one (the queue of the SDK, announced as MAX_TX_MSG)
 *   DEVUI_E_NOT_FOUND      devui_session_info: no such session open; devui_get_prefs: none kept
 *   DEVUI_E_TIMEOUT        the SDK's thread did not answer within the call's worst case (devui_pair_begin,
 *                          devui_pair_confirm, devui_factory_reset): it was held by the program's callbacks or by sends
 *                          queued before the call, or it is stuck (a bug, report it); the call still runs in that thread
 *   DEVUI_E_FAIL           devui_start could not set up its key, its data folder or its thread (the log says which);
 *                          devui_factory_reset did not erase the whole folder: the next devui_start ends it
 *   DEVUI_ERR_OVER_QUOTA   above the plan's quota (QUOTA_MSGS_PER_S, QUOTA_BYTES_PER_S): refused here, before the
 *                          cloud's 4429; the next send in a moment goes through
 *   DEVUI_ERR_HAS_OWNER    devui_pair_begin on a device that already has an owner (spec §6.4)
 *   DEVUI_ERR_STALE_REQUEST
 *                          devui_reply to a request of a connection that ended (offline, or reconnected since):
 *                          nothing is sent, and never will be; drop the answer (its page already failed the request
 *                          with OFFLINE)
 *   DEVUI_ERR_DATA_IN_USE  devui_start: another running program has this data folder
 *   DEVUI_ERR_OTHER_PRODUCT
 *                          devui_start: this data folder is of a device of another product (another project_key) */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui/devui_contract.h" /* devui_contract_t: what `devui contract gen` writes, for devui_publish */

#ifdef __cplusplus
extern "C" {
#endif

/* The functions of the shared library: DEVUI_SHARED in a program that links the DLL's import library (the static one, and
 * the .so on Linux, need nothing); DEVUI_BUILD_SHARED only when the library itself is built. */
#if defined(_WIN32) && defined(DEVUI_BUILD_SHARED)
#define DEVUI_API __declspec(dllexport)
#elif defined(_WIN32) && defined(DEVUI_SHARED)
#define DEVUI_API __declspec(dllimport)
#elif defined(__GNUC__) && defined(DEVUI_BUILD_SHARED)
#define DEVUI_API __attribute__((visibility("default")))
#else
#define DEVUI_API
#endif

typedef int devui_err_t;
#define DEVUI_OK 0
#define DEVUI_E_FAIL (-1)
#define DEVUI_E_NO_MEM 0x101
#define DEVUI_E_INVALID_ARG 0x102
#define DEVUI_E_INVALID_STATE 0x103
#define DEVUI_E_INVALID_SIZE 0x104
#define DEVUI_E_NOT_FOUND 0x105
#define DEVUI_E_NOT_SUPPORTED 0x106
#define DEVUI_E_TIMEOUT 0x107
#define DEVUI_E_INVALID_CRC 0x109
/* The SDK's own errors (the table above). */
#define DEVUI_ERR_BASE 0x7D00
#define DEVUI_ERR_OVER_QUOTA (DEVUI_ERR_BASE + 1) /* above QUOTA_MSGS_PER_S or QUOTA_BYTES_PER_S of the plan (F1 T2.2) */
#define DEVUI_ERR_HAS_OWNER (DEVUI_ERR_BASE + 2)  /* devui_pair_begin: the device has an owner (spec §6.4) */
#define DEVUI_ERR_STALE_REQUEST (DEVUI_ERR_BASE + 3) /* devui_reply: the request's connection ended (F1 T3.5); not
                                                      * its age, which the SDK checks only before the callback */
/* The computer's own, from 0x80 on, away from the ones a board may add. */
#define DEVUI_ERR_DATA_IN_USE (DEVUI_ERR_BASE + 0x80)
#define DEVUI_ERR_OTHER_PRODUCT (DEVUI_ERR_BASE + 0x81)

/* devui_send's session: every open session (broadcast). */
#define DEVUI_ALL 0u
/* Flags: of devui_send (TEXT, STATE) and of devui_msg_t.flags (TEXT, ACK_REQ, REQUEST); the bits of the frame (spec
 * §3.1). Other bits of devui_send's flags are ignored. */
#define DEVUI_TEXT 0x04u    /* the data is UTF-8 text (JSON, for the lib); without it, bytes */
#define DEVUI_ACK_REQ 0x02u /* in devui_msg_t.flags: the cloud wants an ACK, sent by the SDK when the callback returns */
#define DEVUI_STATE 0x10u   /* devui_send: the data is the device's whole state (D20); the page sees meta.state. The
                             * cloud keeps nothing in the F1; the product's opt-in to keep the last one is the F2's */
#define DEVUI_REQUEST 0x20u /* in devui_msg_t.flags: the page asked; answer with devui_reply */

/* devui_config_t.options (the HELLO's OPTIONS, D19). */
#define DEVUI_OPT_READER_DATA 0x01u /* the cloud delivers the DATA of reader sessions too (it drops them by default) */
/* The app handles DEVUI_EV_OWNER_CHANGED: it erases there what it keeps of the old owner. With it, the portal no
 * longer recommends a factory reset to the two owners of a transfer (F2, spec §13b.1, DP22); without it, it does. */
#define DEVUI_OPT_OWNER_EVENT 0x02u
/* The app handles DEVUI_EV_PHONE: the cloud tells this device what happened on the phones (P96, recursos-1.md §4). Without
 * it, nothing comes. */
#define DEVUI_OPT_PHONE 0x800u
/* Bit 2 of the HELLO's OPTIONS is the SDK's own, never the app's: it tells the cloud that this SDK serves API sessions
 * (DEVUI_SESSION_API), and the SDK sets it in every HELLO (F3 B18, decision A12 of 26/10). A program that wants no
 * calls of a machine refuses them by the session's kind (devui_event_t.session_kind, devui_session_info_t.kind). Bit
 * 3 too: the sessions of another device (DEVUI_SESSION_DEVICE; F3 B18 stage 4, decision D2 of 27/10). And bit 4: the
 * SDK signs the factory reset's UNPAIR with the device's key (devui_factory_reset; F3 T4.13, spec §13c.9). */

/* The kind of a session (devui_event_t.session_kind, devui_session_info_t.kind; the SESSION_KIND of the spec, §7.1).
 * Values are fixed: a later version only adds. */
#define DEVUI_SESSION_BROWSER 0u /* a person's tab, in the portal or the product's page */
/* A call of the cloud's HTTP API (POST /v1/devices/{id}/messages) with a device key the owner made (F3 B18): a
 * session that lives for one request, with the key's role and a pseudonym of the key's own, never a person's. The
 * cloud opens it only for a key the owner created; a program that serves only people answers its requests with an
 * error of its own and acts on none (docs/api-de-dispositivos.md). */
#define DEVUI_SESSION_API 2u
/* Another device, by a link its owner made in the portal ("painel -> portao"; F3 B18 stage 4, decision D2 of 27/10):
 * a session that lives for one request (devui_call on that device), with the link's role and a pseudonym of the
 * link's own. The SDK serves it always (bit 3 of the HELLO's OPTIONS, the SDK's own); a program that serves only
 * people refuses it by the kind, as an API call (docs/api-de-dispositivos.md). */
#define DEVUI_SESSION_DEVICE 3u
/* A tab of the local mode (devui_local; F3 T9.2, spec §13g, P77): a browser on the LAN that opened the
 * program's own page with the local password. Its session is numbered 0x8000..0xFFFE, never through the cloud; its role is
 * operator (2), and its user a pseudonym of that browser's login, never a person's of the cloud. */
#define DEVUI_SESSION_LOCAL 4u

/* A message from a page. Valid during the callback only: copy what is needed (to answer a request later, its
 * session, id, flags and conn). */
typedef struct {
    uint16_t session; /* the tab's session (1..0x7FFF; 0x8000..0xFFFE a local tab, F3): devui_send to it answers that tab
                       * only */
    uint32_t id;      /* per connection: valid on the connection conn only; devui_reply uses it */
    uint8_t flags;    /* DEVUI_TEXT, DEVUI_ACK_REQ, DEVUI_REQUEST */
    uint32_t conn;    /* the connection the message came on: a number the SDK counts at each connection, never 0
                       * (and never the same one again after a devui_stop and devui_start); devui_reply refuses a
                       * request of another one. A local tab's has bit 31 set: the tab's own, for as long as it lives */
    const uint8_t *data;
    size_t len;
} devui_msg_t;

/* The events (scope §6.3). Values are fixed: a later version only adds at the end. */
typedef enum {
    DEVUI_EV_ONLINE = 0,      /* the connection is up (HELLO_ACK); the owner is known */
    DEVUI_EV_OFFLINE,         /* the connection ended (result: why, close_code); the SDK reconnects by itself */
    DEVUI_EV_SESSION_OPEN,    /* a tab opened: session, role, user (pseudonym), reopened, session_kind */
    DEVUI_EV_SESSION_CLOSE,   /* session */
    DEVUI_EV_PAIR_CODE,       /* a new code: pair_code, pair_url, pair_ttl_s (show it as XXXX-XXXX) */
    DEVUI_EV_PAIR_BUTTON,     /* the portal asks for the button: devui_pair_confirm at each press, within pair_ttl_s */
    DEVUI_EV_PAIRED,          /* the device has an owner now (against the last owner kept in the data folder, across boots) */
    DEVUI_EV_UNPAIRED,        /* back to the limbo (unlinked by the cloud, also while off), or a factory reset: erase
                               * what the app keeps of the owner here too, since the next pairing, by any account,
                               * is a PAIRED, not an OWNER_CHANGED (DP27) */
    DEVUI_EV_BUNDLE_SYNCED,   /* the cloud has the embedded UI */
    DEVUI_EV_BUNDLE_REJECTED, /* result: 1 other hash, 2 too large, 3 invalid container, 4 blocked by the cloud, 5 the
                               * cloud could not store it now: it asks for it again (spec §13j) */
    DEVUI_EV_TX_READY,        /* the send queue has room again after an DEVUI_E_NO_MEM */
    DEVUI_EV_DUPLICATE,       /* the cloud closed the connection with 4409: another device with this identity took
                               * its place (a clone, or one data folder on two machines); the SDK waits 10 min. It comes right
                               * after the DEVUI_EV_OFFLINE of that close (close_code 4409), or alone when the 4409
                               * came before DEVUI_EV_ONLINE (decision 29 of 25/10; before it, only the OFFLINE) */
    DEVUI_EV_CLOCK_SET,       /* never on a computer, whose clock is the system's (the value is the board's) */
    DEVUI_EV_UPDATE_ADVISED,  /* the program is below the safe version: update it (scope §6.14) */
    /* The device went to another owner (F2, 1.2, spec §13b.1): owner_gen. Erase what the app keeps of the old owner (its
     * settings, its history, what it keeps by user pseudonym: the pseudonyms change too) before the callback returns,
     * and say so with DEVUI_OPT_OWNER_EVENT. Online, it comes after the old owner's sessions closed and before any of
     * the new owner's opens; a change made while the device was off comes with the next connection, before
     * DEVUI_EV_ONLINE. The SDK keeps the generation in the data folder only after the callback returned: a device that goes
     * down inside it gets the event again at the next connection, so erasing twice must be harmless. Never for the
     * first owner (DEVUI_EV_PAIRED), never after a factory reset or an unlink (DEVUI_EV_UNPAIRED). */
    DEVUI_EV_OWNER_CHANGED,
    /* A trust order (F2, 1.2, spec §13b.6; scope §10.5): an order signed offline by the order keys the SDK carries,
     * to move the device to another endpoint, change its roots or its order keys, cancel a waiting one, or a sign of
     * life. order_event says what happened (DEVUI_ORDER_*), with order_kind, order_reason and order_seq. The SDK
     * checks, keeps and applies it by itself; the app only tells the owner (DEVUI_ORDER_PENDING starts the 7 days of
     * operation in which the other key may cancel it) or logs it. */
    DEVUI_EV_TRUST_ORDER,
    /* The current pairing code is registered in the cloud (F2, decision 28 and answer 41 of 25/10): the cloud said so
     * with a PAIR CODE_ACK of this code on this connection (spec devui.1 §6.4, P63). pair_code, pair_url and
     * pair_ttl_s (what it has left) as in PAIR_CODE. Hand out the code or its URL from here when it must already pair
     * (a BLE characteristic, a link sent away); a display may show it at PAIR_CODE. It comes at each CODE_ACK, a
     * reconnection's resend too: forget it at OFFLINE and at a new PAIR_CODE. Never with an owner, and never with a
     * cloud that does not send CODE_ACK (one before 25/10): there the code still pairs, the SDK just cannot tell. */
    DEVUI_EV_PAIR_CODE_ACCEPTED,
    /* The owner account's preferences came, or changed (T20.1 of the time zone, spec devui.1 §13l, P83): prefs, the IANA
     * zone, its POSIX rule and the language of the account that owns the device (of the owner, never of who operates
     * it by invitation). The cloud sends them at each connection with an owner and again when the owner changes
     * them; the event comes only when one of the three differs from the ones kept, the first one too. By then the SDK
     * keeps them in the data folder (devui_get_prefs). A computer has a zone of its own, shared by the whole process: the
     * SDK never touches TZ, and the program converts its times with prefs->time_zone. A PREFS the SDK refuses changes
     * nothing and comes as no event. With prefs NULL: the device went to the limbo (unlinked, also while off, or sold) and
     * the SDK erased the old owner's preferences. */
    DEVUI_EV_PREFS,
    /* The history of a contract with "buffer": "app" (devui_publish, P95): the program keeps the samples, in a file or in a
     * database of its own, and the SDK makes them, numbers them and sends them. history has the data; no other contract
     * tells any of the three. All of them come in the SDK's thread, in the order things happened (on a board, SAMPLE comes inside
     * the devui_publish that made it).
     * SAMPLE: a sample was made: keep history->record, history->len bytes, as it is, after the ones before it. The ones made
     * before devui_start come once the SDK runs; up to 4 MB of them wait, and a new one past that is lost, with a warning, and
     * counted (devui_history_status_t.dropped).
     * WANT: the SDK can send now: answer with devui_history_give, from a thread of the program's when the storage is slow, the
     * records that come after number history->number of the series history->series, in the order they were kept; series 0:
     * from the oldest one the cloud did not answer for yet. Not answered, it comes again.
     * STORED: the cloud answered for the records of history->series up to history->number: the program may erase them, whether
     * they were kept there (history->stored) or refused (of another owner, or too old). */
    DEVUI_EV_HISTORY_SAMPLE,
    DEVUI_EV_HISTORY_WANT,
    DEVUI_EV_HISTORY_STORED,
    /* Something happened on a phone (P96), only with DEVUI_OPT_PHONE: phone says what, which alarm, when and who. At most
     * once: a device that was offline then never hears of it. */
    DEVUI_EV_PHONE
} devui_event_type_t;

/* DEVUI_EV_TRUST_ORDER's order_event. Values are fixed. */
#define DEVUI_ORDER_APPLIED 1u   /* accepted, and it holds at once (LIFE, CANCEL, a ROOTS that removes, KEYS by two) */
#define DEVUI_ORDER_PENDING 2u   /* accepted, and it waits 7 days of operation (MOVE, a ROOTS that adds, KEYS by one) */
#define DEVUI_ORDER_REFUSED 3u   /* refused (order_reason): nothing changed, the device stays where it is */
#define DEVUI_ORDER_DUE 4u       /* the wait ended: a KEYS holds now; a MOVE or ROOTS is tried at the next connection */
#define DEVUI_ORDER_CONFIRMED 5u /* the destination's HELLO_ACK: its endpoint and roots are the ones in use */
#define DEVUI_ORDER_RETURNED 6u  /* no HELLO_ACK of the destination in time: back to the endpoint before, order spent;
                                  * or an accepted order the data folder could not keep: spent, nothing changed */

/* DEVUI_EV_OFFLINE's result: why the connection ended, the first cause seen (F1 T3.4). Values are fixed: a later
 * version only adds at the end. */
typedef enum {
    DEVUI_OFFLINE_UNKNOWN = 0,
    DEVUI_OFFLINE_NETWORK,      /* the network fell, or the connection dropped with no close frame (TCP, TLS) */
    DEVUI_OFFLINE_CLOUD,        /* the cloud closed it: close_code says why (1012 a deploy, 4409 a clone, 4410...) */
    DEVUI_OFFLINE_DEVICE,       /* the SDK closed it: close_code says why (a protocol error, a GOAWAY, its queue) */
    DEVUI_OFFLINE_SILENT,       /* no sign of the connection past the ping interval plus the pong timeout */
    DEVUI_OFFLINE_SEND_STALLED, /* a send found no room in the socket for 10 s: the connection was abandoned */
    DEVUI_OFFLINE_STOPPED       /* devui_stop or devui_factory_reset */
} devui_offline_reason_t;

/* An event. Valid during the callback only, pointers included. */
typedef struct {
    devui_event_type_t type;
    uint16_t session;
    uint8_t role; /* SESSION_OPEN: 1 owner, 2 operator, 3 reader (D19) */
    bool reopened; /* SESSION_OPEN: the tab was open before a reconnection */
    uint8_t result; /* BUNDLE_REJECTED: why (above); OFFLINE: a devui_offline_reason_t */
    /* PAIR_CODE, PAIR_CODE_ACCEPTED: the 8 characters of Crockford base32, no hyphen, and the URL of the pairing page
     * (the base the cloud sent in the HELLO_ACK + "?c=" + code, or "&c=" when the base has a query; NULL until a base
     * was received, never a host of the program) */
    const char *pair_code;
    const char *pair_url;
    uint16_t pair_ttl_s; /* PAIR_CODE, PAIR_CODE_ACCEPTED: seconds the code has left; PAIR_BUTTON: the window */
    /* SESSION_OPEN: the user's pseudonym, 8 bytes (the same user on this device and in this epoch gets the same one;
     * Q5), NULL when the cloud sent none */
    const uint8_t *user;
    /* OFFLINE: the WebSocket close code that ended the connection, received (CLOUD) or sent (DEVICE); 0 when none */
    uint16_t close_code;
    /* OWNER_CHANGED: the generation of the new ownership, never 0. Only a number: it names no account nor person, and
     * a later one is not always larger (compare by equality, if at all) */
    uint32_t owner_gen;
    /* TRUST_ORDER: what happened (DEVUI_ORDER_*); the order's KIND (1 MOVE, 2 ROOTS, 3 KEYS, 4 CANCEL, 5 LIFE; 0 when a
     * refused one did not get through its form); the reason of a refusal, in the order the SDK checks them (1 format,
     * 2 signer, 3 scope, 4 seq, 5 expired, 6 origin, 7 signature, 8 pending, 9 cancel, 10 last-root; else 0); and its
     * SEQ (0 when it did not get through its form) */
    uint8_t order_event;
    uint8_t order_kind;
    uint8_t order_reason;
    uint32_t order_seq;
    /* SESSION_OPEN: who opened the session, DEVUI_SESSION_BROWSER, DEVUI_SESSION_API or DEVUI_SESSION_DEVICE (F3
     * B18); 0 in the other events. */
    uint8_t session_kind;
    /* PREFS: the owner account's preferences, as now kept (devui_prefs_t), or NULL when the limbo erased them; NULL in
     * the other events. */
    const struct devui_prefs *prefs;
    /* Always false on a computer, whose network is the system's (the field is the board's, P88). */
    bool forget_wifi;
    /* HISTORY_SAMPLE, HISTORY_WANT, HISTORY_STORED: the record or the numbers (devui_history_t); NULL in the other
     * events. */
    const struct devui_history *history;
    /* PHONE: what happened (devui_phone_t); NULL in the other events. */
    const struct devui_phone *phone;
} devui_event_t;

/* devui_phone_t.kind. A later cloud may add others: ignore the ones you do not know. */
#define DEVUI_PHONE_ALARM_RANG 1u    /* an alarm of the device's list started to ring */
#define DEVUI_PHONE_ALARM_STOPPED 2u /* the person stopped it */
#define DEVUI_PHONE_ALARM_SNOOZED 3u /* the person asked for some minutes more: at_ms is when it rings again */
#define DEVUI_PHONE_ALERT_STOPPED 4u /* the person stopped an alert of devui_notify */
#define DEVUI_PHONE_HELP_ASKED 5u    /* somebody asked for help; never where, nor the name */
#define DEVUI_PHONE_HELP_ENDED 6u    /* and that request ended */

/* The data of DEVUI_EV_PHONE (P96). Valid during the callback only. */
typedef struct devui_phone {
    uint8_t kind;        /* DEVUI_PHONE_* */
    const char *alarm;   /* the alarm's id (devui_alarm_t.id), up to 16 characters; NULL when the cloud sent none */
    uint64_t at_ms;      /* when it happened, by the phone, in ms since 1970 (SNOOZED: when it rings again); 0: not said */
    const uint8_t *user; /* who: 8 bytes, the pseudonym of SESSION_OPEN's user; NULL when the cloud sent none */
} devui_phone_t;

/* The data of the history's events (P95). Valid during the callback only. */
typedef struct devui_history {
    const uint8_t *record; /* SAMPLE: the record, for the program to keep as it is; else NULL */
    size_t len;            /* SAMPLE: its bytes: DEVUI_HISTORY_RECORD_HEADER and the values */
    uint32_t series;       /* SAMPLE: the record's; WANT, STORED: the series asked for or answered (0 in WANT: from the oldest) */
    uint32_t number;       /* SAMPLE: the record's; WANT: the records after this one; STORED: up to this one */
    uint32_t bytes;        /* WANT: how much one answer sends, counting len - DEVUI_HISTORY_RECORD_HEADER of each record (2 B
                            * more in a contract with text or bytes in the history); more than that is not used */
    uint32_t id;           /* WANT: goes back in devui_history_give */
    bool stored;           /* STORED: the cloud kept them; false: it refused them */
} devui_history_t;
/* What a record has before the sample's values. */
#define DEVUI_HISTORY_RECORD_HEADER 28u

/* The owner account's preferences (T20.1 of the time zone, spec devui.1 §13l, P83), each a NUL-terminated ASCII text
 * the SDK checked by the rules of the spec: DEVUI_EV_PREFS and devui_get_prefs. */
typedef struct devui_prefs {
    char time_zone[65]; /* the IANA name, 1 to 64 characters ("America/Sao_Paulo"); the device has no IANA database */
    char posix_tz[65];  /* the same zone as a POSIX TZ rule, 1 to 64 ("<-03>3", "EST5EDT,M3.2.0,M11.1.0") */
    char locale[36];    /* the account's language tag, 2 to 35 ("pt-BR", "en") */
} devui_prefs_t;

typedef struct {
    bool open;
    uint8_t role;
    /* DEVUI_SESSION_BROWSER, DEVUI_SESSION_API or DEVUI_SESSION_DEVICE (F3 B18); 0 when not open. */
    uint8_t kind;
} devui_session_info_t;

typedef enum {
    DEVUI_STATUS_STOPPED = 0,
    DEVUI_STATUS_CONNECTING, /* waiting for the network or the handshake, or between attempts */
    DEVUI_STATUS_ONLINE
} devui_status_t;

/* The levels of devui_config_t.log. */
#define DEVUI_LOG_LEVEL_ERROR 0
#define DEVUI_LOG_LEVEL_WARN 1
#define DEVUI_LOG_LEVEL_INFO 2
#define DEVUI_LOG_LEVEL_DEBUG 3

/* Start from DEVUI_CONFIG_DEFAULT() (or from zeros, with struct_size set) and name data_dir. */
typedef struct {
    size_t struct_size; /* sizeof(devui_config_t) of the program's header; 0: DEVUI_E_INVALID_ARG. Every field at zero is its default */
    /* Where the device lives: its key (the identity), its owner, what the SDK keeps. Required, a folder the SDK makes if
     * it is not there, UTF-8 also on Windows. There is no default on purpose: whoever loses this folder loses the device
     * (a new device_id, to be paired again), and in a container it must be a volume. One program at a time:
     * DEVUI_ERR_DATA_IN_USE. Never copy it to another machine: two programs with one identity take each other's place
     * (DEVUI_EV_DUPLICATE). The key is readable by the user who runs the program only: by the file's permission on
     * Linux, and enciphered by the user's DPAPI on Windows. */
    const char *data_dir;
    /* The UI: the container and the manifest that tools/devui_pack.py makes from the web folder, both in memory. NULL: no
     * UI in the program (the product's, published in the portal, is served as always). */
    const uint8_t *bundle;
    size_t bundle_size;
    const uint8_t *manifest;
    size_t manifest_size;
    /* The bundle's signature (F3 T4.2, D10; spec §13c.4): the 72 bytes devui_pack.py --sign-key writes next to the
     * bundle. NULL and 0: none. Another size: DEVUI_E_INVALID_ARG. */
    const uint8_t *bundle_sig;
    size_t bundle_sig_size;
    const char *project_key; /* optional: the product's public key (scope §8.2) */
    /* The program's version, required, up to 32 bytes: the portal shows it on the device's card, and a version of the UI may
     * ask for a minimum of it (compared as semver: "1.4.0"). */
    const char *fw_version;
    uint32_t options; /* DEVUI_OPT_* (D19); 0 by default */
    /* The account's provisioning token, for fleets (F3 T5.3, D15; spec §13c.6): the text bwp_... the portal shows once
     * on the product's page. Optional: with it, a device in the limbo that declares the product's project_key enters
     * the account with no code (DEVUI_EV_PAIRED, as a pairing); without it, or with a token the cloud does not take
     * (revoked, past its end, full), the limbo and the code, as before. A secret: the SDK never logs it nor stores it.
     * Up to 128 bytes (DEVUI_E_INVALID_ARG above). */
    const char *provision_token;
    /* The endpoint and its roots: DEVUI_CONFIG_DEFAULT()'s, or NULL, 0 and NULL, for the service. Another host only for a
     * test or self-hosted gateway, with its ca_pem. The certificate is always checked. */
    const char *host;   /* the gateway, as in the certificate and the signed transcript */
    const char *ca_pem; /* the roots, PEM; NULL: the service's, built into the library (scope §6.5) */
    uint16_t port;
    /* The port and the address of the local page (devui_local): 0 is 8080 (a port below 1024 needs a privilege on Linux);
     * NULL is every interface, "127.0.0.1" this machine only. */
    uint16_t local_port;
    const char *local_address;
    /* The vault mode (F3 T8.2, spec §13i): the product's browser sessions trade only messages sealed end to end with the
     * portal's frame, which the cloud relays without reading (Noise_XXpsk3_25519_AESGCM_SHA256). The first devui_start
     * draws the vault's PSK and the device's static key and keeps them in the data folder; the user types the PSK's text
     * once per browser (devui_vault_psk_text; never send it through the cloud). What changes for the program:
     * DEVUI_EV_SESSION_OPEN comes when the tab's handshake ends, with the effective role (the device's access list and
     * the cloud's: the less privileged), and SESSION_CLOSE only for a session told open; devui_send to a session not
     * open yet is DEVUI_E_INVALID_STATE, DEVUI_ALL goes to each open session, and the largest message is
     * DEVUI_VAULT_OVERHEAD (26) bytes shorter. No sessions of the device API nor of another device (DEVUI_SESSION_API,
     * DEVUI_SESSION_DEVICE): they bring clear text from the cloud. The cloud keeps no last state of the product. */
    bool vault;
    /* A data folder made with another project_key (another product, or none where there was one, or one where there was
     * none): false, the default, and devui_start refuses it (DEVUI_ERR_OTHER_PRODUCT) and changes nothing: name another
     * data_dir for the other product. (A board has one flash only, so there the SDK does a factory reset.) true: the
     * device keeps its identity and its owner under the new key (a product that changes its own key in an update); it is
     * also what lets through a folder whose mark of the product is damaged. */
    bool keep_on_product_change;
    /* The SDK's log: level is a DEVUI_LOG_LEVEL_*, msg a line of UTF-8 with no line break, valid during the call only,
     * never a secret nor a message's content. It may come from any thread that calls the SDK, one line at a time; call no
     * function of the SDK inside it. NULL: errors and warnings go to stderr. It and log_ctx are the SDK's until devui_stop
     * returned. */
    void (*log)(int level, const char *msg, void *ctx);
    void *log_ctx;
    /* The direct channel (devui_on_direct): true, and the pages may open one. False, the default: it is not offered and costs
     * nothing. Not with vault, for now: DEVUI_E_INVALID_ARG. */
    bool direct;
    /* The UDP port of every direct channel, one for all of them: for a container or a router that forwards it. 0: any one. The
     * program never listens for who it did not agree with through the cloud. It needs to reach the internet by UDP. */
    uint16_t direct_port;
    /* More addresses the program is reached by, besides the machine's own: IPs with commas between them, each with a port or
     * else direct_port ("192.168.0.10,203.0.113.5:40000,[2001:db8::1]:40000"). One with no port and direct_port 0:
     * DEVUI_E_INVALID_ARG. NULL: none. */
    const char *direct_address;
    /* The most the queues of every channel hold, added up; 0: 64 MB. What the pages send and the callback did not take yet may hold
     * as much again, the messages still on their way included: past that, the page that holds the most is closed (4413). */
    size_t direct_memory;
} devui_config_t;

/* The service's endpoint. */
#define DEVUI_RELEASE_HOST "gw-v1.thingface.com"
#define DEVUI_RELEASE_PORT 443
/* devui_config_t cfg = DEVUI_CONFIG_DEFAULT(); in C99 and in any C++. */
#define DEVUI_CONFIG_DEFAULT() DEVUI_CONFIG_DEFAULT_
#ifdef __cplusplus /* no designated initializers there before C++20 */
static inline devui_config_t devui_config_default_(void)
{
    devui_config_t c = devui_config_t();
    c.struct_size = sizeof c;
    c.host = DEVUI_RELEASE_HOST;
    c.port = DEVUI_RELEASE_PORT;
    return c;
}
#define DEVUI_CONFIG_DEFAULT_ devui_config_default_()
#else
#define DEVUI_CONFIG_DEFAULT_ \
    {.struct_size = sizeof(devui_config_t), .host = DEVUI_RELEASE_HOST, .port = DEVUI_RELEASE_PORT}
#endif

/* 1. Opens the data folder, creates or loads the key and starts connecting; returns once the SDK's thread runs. The
 * config and its strings are copied; the bundle, its manifest and its signature must outlive the SDK. No network is needed:
 * the SDK keeps trying. DEVUI_E_INVALID_ARG with no cfg, no struct_size, no data_dir or no fw_version, or an unknown option
 * bit; DEVUI_E_INVALID_STATE when already running; DEVUI_ERR_DATA_IN_USE; DEVUI_ERR_OTHER_PRODUCT; DEVUI_E_INVALID_CRC when
 * the manifest's container_sha256 is not the SHA-256 of the bundle (pack the web folder again); DEVUI_E_FAIL when the
 * folder, the key or the thread cannot be set up: a key that is there and cannot be read (another user's, a damaged file)
 * is an error, never a new identity. A relative data_dir is resolved here, once. A factory reset the last run did not end
 * ends here, and DEVUI_EV_UNPAIRED is the first event. */
DEVUI_API devui_err_t devui_start(const devui_config_t *cfg);
/* 2. Closes the connection and stops the SDK (the key stays); DEVUI_E_INVALID_STATE when stopped. From another thread, it
 * returns with the SDK stopped, its thread ended and the data folder free (up to a few seconds: the close). From inside a
 * callback it returns at once, and the stop happens after the callback. A devui_start afterwards connects again; the
 * database's queue in the data folder stays, and devui_db_queue takes it back. Call it before the program ends: without it
 * the cloud takes some time to see the device offline. */
DEVUI_API devui_err_t devui_stop(void);
/* 3. The callback of the pages' messages; NULL removes it. Set it before devui_start, or swap it at any time, from any
 * thread: the callback and its ctx go as one pair, so a callback is always called with the ctx given
 * with it; and once this returns, the earlier callback is neither running nor called again (it waits for a call in
 * progress to return), so its ctx can be freed. Since it waits, never call it holding what the callback may wait for
 * (a mutex the callback takes, a queue that only the calling thread drains): each would wait for the other for ever.
 * From inside a callback it does not wait: the calls that start after it get the new pair (the running one keeps
 * its ctx until it returns). */
DEVUI_API void devui_on_message(void (*cb)(const devui_msg_t *m, void *ctx), void *ctx);
/* 4. The callback of the events; NULL removes it. As devui_on_message. */
DEVUI_API void devui_on_event(void (*cb)(const devui_event_t *ev, void *ctx), void *ctx);
/* 5. Copies to a bounded queue and returns at once; delivery is at most once, in order (D8). session: a tab's session,
 * or DEVUI_ALL; flags: DEVUI_TEXT, DEVUI_STATE. DEVUI_E_INVALID_STATE offline, DEVUI_E_NO_MEM queue full (wait for
 * DEVUI_EV_TX_READY), DEVUI_E_INVALID_SIZE above the largest message (65,535 B, and what the cloud of this
 * connection takes at once: 16,384 B on the service today), DEVUI_ERR_OVER_QUOTA above the plan's quota. A
 * message waits in the SDK while the cloud gives no credit, in order, and goes in pieces when it is bigger than a
 * frame. Nothing is kept across a reconnection: repeating is the app's choice. */
DEVUI_API devui_err_t devui_send(uint16_t session, const void *data, size_t len, uint32_t flags);
/* 6. The answer to a request (req->flags has DEVUI_REQUEST), to the tab that asked only. Call it in the callback or
 * keep a copy of req's session, id, flags and conn. A request is answered only on the connection it came on: its id
 * is that connection's, and on a later one it would name another request (decision of 16/10, F1 T3.5).
 * DEVUI_E_INVALID_ARG when req is not a request; DEVUI_ERR_STALE_REQUEST, with nothing sent, when the request's
 * connection ended (the SDK offline or stopped, or online again on a new connection; a conn of 0, never given, too);
 * then DEVUI_E_NO_MEM, DEVUI_E_INVALID_SIZE and DEVUI_ERR_OVER_QUOTA as devui_send. A reply taken (DEVUI_OK) whose
 * connection ends before it leaves the SDK is dropped, as a send is (D8). */
DEVUI_API devui_err_t devui_reply(const devui_msg_t *req, const void *data, size_t len);
/* devui_reply, saying also that the answer only read: the device did nothing for this request (P91, spec §3.1). The
 * cloud then keeps no record of that call in the device's events, for a call of the API and for one of another device
 * (in the pages of both), so the state asked every minute does not fill them. Never for a request the device acted on,
 * not even in part: its owner would not see it there. In doubt, devui_reply. The arguments and the errors are
 * devui_reply's. To a person's tab, in the local mode and in the vault mode it is the same as devui_reply, and a cloud
 * that does not know it records the call as before. */
DEVUI_API devui_err_t devui_reply_read_only(const devui_msg_t *req, const void *data, size_t len);
/* 7. Whether a session is open, its role and its kind (a person's tab or a call of the API: F3 B18): DEVUI_OK,
 * DEVUI_E_NOT_FOUND, DEVUI_E_INVALID_ARG for session 0. */
DEVUI_API devui_err_t devui_session_info(uint16_t session, devui_session_info_t *out);
/* 8. Stopped, connecting or online. */
DEVUI_API devui_status_t devui_status(void);
/* 9. Pairing (scope §6.11, spec §6.4): a new code of 8 characters (40 bits of the system's RNG), told in
 * DEVUI_EV_PAIR_CODE with its URL, sent to the cloud once online in the limbo and kept alive by the SDK (a new one 10 s
 * before its 10 min end; the same one again on a reconnection with more than 60 s left; after a 4429, more than one a
 * minute, the same one again once the wait passed) until the device is paired. A restart keeps it too: the code is in the
 * data folder with its end in the cloud's time, and the first connection of the new run brings it back (the event with what
 * it has left) when it has more than 60 s left, so a link already handed out still pairs. Offline, a code is handed out
 * at once, so it can be shown before connecting: the last run's code when there is one (the event with 600 s, the most it
 * can have; the connection tells it again with what it has left or, with 60 s or less left, puts a new code in its
 * place), else a new one, which stays at the connection. Runs in the SDK's thread and waits for it up to 14.5 s. DEVUI_OK;
 * DEVUI_ERR_HAS_OWNER when the last HELLO_ACK (kept in the data folder, so also one of an earlier run) said the device
 * has an owner; DEVUI_E_INVALID_STATE when the SDK is stopped. */
DEVUI_API devui_err_t devui_pair_begin(void);
/* 10. One press of the button, after DEVUI_EV_PAIR_BUTTON: the SDK counts the presses and tells the cloud 5 s after the
 * last one, or at the end of the window. DEVUI_E_INVALID_STATE with no BUTTON open. */
DEVUI_API devui_err_t devui_pair_confirm(void);
/* 11. Factory reset (spec §6.4): with the SDK running and online, UNPAIR goes to the cloud (which tells the owner),
 * signed with the device's key (F3 T4.13, §13c.9: the cloud checks it before it marks the reset), the connection
 * closes with 1000, and only then the SDK's data (the owner, the preferences, the local password, the database's queue)
 * are erased and the SDK stops; offline, it erases at once. DEVUI_EV_UNPAIRED follows. The key stays, so the device comes
 * back at the next devui_start with the same device_id: to change it, stop the SDK and delete the data folder (the old one
 * stays in its account until it is unlinked in the portal). One case makes a new key: an owner the device cannot name to
 * the cloud, which only an ownership never signed gives. From inside a callback it returns at once, DEVUI_OK, and the reset
 * happens after the callback returned, as devui_stop does: DEVUI_EV_UNPAIRED tells it is done, and every other call from
 * then on answers as with the SDK stopped. It is written before it returns: a program that ends there finds it done by the next
 * devui_start. The cloud confirms the reset at the next connection: until
 * then nobody opens the device, the old owner included, and a reset with no internet, or cut half way, is told again by
 * itself. The program's own data are the program's to erase. With the SDK stopped: DEVUI_E_INVALID_STATE (there is no data
 * folder open). Runs in the SDK's thread and waits for it up to 17.5 s; with DEVUI_E_TIMEOUT the reset still ends in that
 * thread: start again only after DEVUI_EV_UNPAIRED. */
DEVUI_API devui_err_t devui_factory_reset(void);
/* 12. The local page (F3 T9.1, D21; spec §13g, P77): the program serves its own UI (the bundle of the config), the lib and
 * /_devui/env at http://<this machine>:<local_port>/, for when the cloud is out or far. Never without a password: a
 * browser opens the page only after the login, with the local password (devui_local_secret) the program shows to the owner;
 * 5 wrong tries in a row lock the login for 30 s, doubling up to 15 min; a login lives 30 days or until the program
 * restarts. Each tab is a session of 0x8000..0xFFFE, kind DEVUI_SESSION_LOCAL, role operator: devui_send, devui_reply,
 * devui_session_info and devui_session_close take it, and DEVUI_ALL reaches the local tabs too, the cloud's when online.
 * The traffic is plain HTTP (no certificate a browser takes for a private IP): what the UI sends there, anyone who listens
 * to that network sees; never open this port to the internet. Call it after devui_start, from any thread: DEVUI_OK (also
 * when it already runs); DEVUI_E_INVALID_STATE with the SDK stopped; DEVUI_E_INVALID_ARG when local_address is not an
 * address of this machine; DEVUI_E_FAIL when the port is taken or not allowed; then DEVUI_E_TIMEOUT as the other calls that
 * run in the SDK's thread. devui_stop and devui_factory_reset end it. */
DEVUI_API devui_err_t devui_local(void);

/* The room devui_local_secret needs: "XXXX-XXXX-XXXX-XXXX" and the NUL. */
#define DEVUI_LOCAL_SECRET_SIZE 20u
/* The local password, as people read it ("XXXX-XXXX-XXXX-XXXX", 16 characters of Crockford base32: 80 bits drawn at the
 * first devui_local; spec §13g). For the program to show it to the owner (a screen, or its UI in the cloud to the owner's
 * role only): the cloud never sees it, and the SDK never logs it. It stays across restarts and goes with
 * devui_factory_reset. out: DEVUI_LOCAL_SECRET_SIZE bytes or more. DEVUI_OK; DEVUI_E_INVALID_ARG (NULL, or too small);
 * DEVUI_E_INVALID_STATE before the first devui_local. */
DEVUI_API devui_err_t devui_local_secret(char *out, size_t size);
/* A new local password, kept at once: every browser logged in leaves and every local tab closes (its session event
 * comes). DEVUI_OK; DEVUI_E_INVALID_STATE with the local page off; DEVUI_E_FAIL when the data folder does not keep it (the
 * old one stays). */
DEVUI_API devui_err_t devui_local_secret_renew(void);

/* A trust order brought by a local path (a file, the maker's installer; scope §10.5, spec §13b.6, F2 T10.4): the
 * same object the cloud sends in TRUST_ORDER ("DVO", up to 4,093 B), checked and kept exactly as one from the cloud,
 * in the SDK's thread (a DEVUI_EV_TRUST_ORDER event follows, as for one from the cloud). DEVUI_OK accepted; DEVUI_E_INVALID_ARG
 * refused (the reason on the log: signature, scope, seq...) or no object; DEVUI_E_INVALID_STATE with the SDK stopped
 * or a build with no order keys. */
DEVUI_API devui_err_t devui_trust_order_local(const uint8_t *order, size_t len);

/* The longest text of devui_audit, in bytes. */
#define DEVUI_AUDIT_MAX 128u
/* A business event of the program for the device's log in the portal (F3 T2.1, spec §13c, scope §8.4): "abriu o
 * portão", in text, NUL-terminated, 1 to DEVUI_AUDIT_MAX bytes of UTF-8 with no control character (no line break) and
 * none of the invisible ones that break or reorder a line: U+2028, U+2029, the bidirectional controls (U+061C,
 * U+200E, U+200F, U+202A-U+202E, U+2066-U+2069) and the BOM (U+FEFF); the zero width joiner (U+200D) of the emoji is
 * text. The device says only what happened: the cloud writes it with its own time (never the device's, which goes
 * apart, and only when the device's clock is valid) and with who had the UI open then; with nobody, the event still
 * counts. Runs in the
 * SDK's thread and returns once the event went to the connection: delivery is at most once (D8), nothing is kept for a
 * later connection, and the cloud does not confirm the write. The owner sees it on the device's events page.
 *   DEVUI_OK                 sent
 *   DEVUI_E_INVALID_ARG    NULL, empty, longer than DEVUI_AUDIT_MAX, not UTF-8, or with a control character or one of
 *                          those invisible ones
 *   DEVUI_E_INVALID_STATE  stopped, offline, or with no owner (in the limbo an event has no page)
 *   DEVUI_E_NOT_SUPPORTED  the cloud of this connection takes no business event (one before F3 T2.1)
 *   DEVUI_ERR_OVER_QUOTA   above the cloud's bucket of events (AUDIT_QUOTA: a burst, refilled at a rate per hour; 10
 *                          and 360 by default), before the cloud's 4429
 *   DEVUI_E_NO_MEM         the way out holds frames and the event does not fit behind them: try again
 *   DEVUI_E_TIMEOUT        as the other calls that run in the SDK's thread */
DEVUI_API devui_err_t devui_audit(const char *text);

/* The levels of devui_notify. */
#define DEVUI_NOTICE 0u /* a notice: it arrives on the phone as any app's */
#define DEVUI_ALERT 1u  /* an alert: it rings until somebody stops it */
/* The longest text of devui_notify, in bytes. */
#define DEVUI_NOTIFY_MAX 120u
/* A notice or an alert on the phones of the people who allowed it, with or without the UI open (P96, recursos-1.md §2).
 * Only for a product that declares the resource in the portal.
 *   text   what the phone shows, 1 to DEVUI_NOTIFY_MAX bytes, by the rule of devui_audit's text
 *   kind   which notice it is, 0 to 255, as the product names them; a new one takes the place of the last of its kind
 *   level  DEVUI_NOTICE or DEVUI_ALERT
 *   route  the screen the touch opens, "/cameras/3" or "cameras/3" (the SDK puts the '/'), or NULL: the first screen
 * In the vault mode only kind and level leave the board, and the phone shows the sentence the product has for that kind:
 * text and route, which may be NULL there, are not read. At most once: nothing is kept for a later connection, and the
 * cloud does not confirm it. The limits are the cloud's, by device (a burst of 5, 10 an hour and 50 a day for the notices; 3
 * an hour and 10 a day for the alerts): the first one above them gets DEVUI_OK and is lost, and from the cloud's answer on
 * the next ones of that level get DEVUI_ERR_OVER_QUOTA until its wait ends. Runs in the SDK's task.
 *   DEVUI_OK               sent
 *   DEVUI_E_INVALID_ARG    a text, a level or a route out of the rules
 *   DEVUI_E_INVALID_STATE  stopped, offline, or with no owner
 *   DEVUI_E_NOT_SUPPORTED  the cloud does not take it from this device: it has no such resource yet, or the product does
 *                          not declare this one
 *   DEVUI_ERR_OVER_QUOTA   above the cloud's limit of this level: later
 *   DEVUI_E_NO_MEM         the way out has no room now: try again
 *   DEVUI_E_TIMEOUT        as the other calls that run in the SDK's task
 * Added with the P96 (the v1 API grows only by additions). */
DEVUI_API devui_err_t devui_notify(const char *text, uint8_t kind, uint8_t level, const char *route);

/* The program closes a session (F3 B18, decision B9 of 27/10): a person's tab, an API call or a stream of events of
 * the device API (devui_event_t.session_kind, devui_session_info_t.kind). The SDK sends SESSION_CLOSE with reason (a
 * code of the single registry, 1000 to 4999; 0 for none, which the cloud reads as 1000) and forgets the session at
 * once: devui_session_info answers DEVUI_E_NOT_FOUND, its messages still in the SDK's queue (devui_send, devui_reply
 * waiting for credit) are dropped, and DEVUI_EV_SESSION_CLOSE does not come for it (the app asked). To refuse a
 * machine, use 4405: the API call gets 403 forbidden, and the stream of events ends with the event closed
 * {"error":"forbidden"} (spec §13e.1). It goes after what the app queued before it, in order; callable from
 * the callbacks (DEVUI_EV_SESSION_OPEN included). A message of the cloud to it still in flight is dropped, and a
 * devui_send to it afterwards is taken and dropped, as to any session closed (D8: at most once).
 *   DEVUI_OK                 closed (queued for the SDK's thread, behind what was queued before)
 *   DEVUI_E_INVALID_ARG    session 0 (DEVUI_ALL) or above the cloud's, or a reason not 0 outside 1000..4999
 *   DEVUI_E_INVALID_STATE  stopped or offline (offline, every session is already closed)
 *   DEVUI_E_NOT_FOUND      no such session open
 *   DEVUI_E_NO_MEM         the SDK's queue is full: the session stays open, try again */
DEVUI_API devui_err_t devui_session_close(uint16_t session, uint16_t reason);

/* The call of another device (F3 B18 stage 4, decision D6 of 27/10; spec §13f). devui_call_result_t.status: what
 * came. Values are fixed: a later version only adds. The first ones are the cloud's answer, the same names as the
 * device API's errors (docs/api-de-dispositivos.md); the last two are the SDK's own. */
#define DEVUI_CALL_OK 0u           /* the callee answered: data, len, text */
#define DEVUI_CALL_OFFLINE 1u      /* offline: the callee is not connected, or dropped during the call; if it dropped
                                    * after the call reached it, it MAY have acted (as the device API's 503) */
#define DEVUI_CALL_NO_REPLY 2u     /* no_reply: no answer in time; the callee MAY have acted (do not repeat blindly) */
#define DEVUI_CALL_NOT_LINKED 3u   /* not_linked: no link with this alias on this device (or it has no owner) */
#define DEVUI_CALL_FORBIDDEN 4u    /* forbidden: blocked, the link's role refused, or the callee's program refused it */
#define DEVUI_CALL_LIMIT 5u        /* limit: 60 calls a minute per link, 4 at once, or a quota; retry_after_ms */
#define DEVUI_CALL_UNSUPPORTED 6u  /* unsupported: the callee's SDK takes no call of a device */
#define DEVUI_CALL_BUSY 7u         /* busy: the callee's sessions are full */
#define DEVUI_CALL_TOO_LARGE 8u    /* too_large: the call or the answer above what the other side takes */
#define DEVUI_CALL_NOT_SENT 0xFEu  /* the connection ended (or the SDK stopped) before the call left: nothing was done */
#define DEVUI_CALL_ERROR 0xFFu     /* an answer this version does not know (result has it), or the cloud refused the
                                    * call's frame (error_code) */
/* The longest alias of a link, and the largest call. */
#define DEVUI_CALL_ALIAS_MAX 32u
#define DEVUI_CALL_MAX_LEN 4096u

/* What a call gave. Valid during the callback only: copy what is needed. */
typedef struct {
    uint8_t status;       /* DEVUI_CALL_* */
    uint8_t result;       /* the cloud's answer as it came (status, for the cloud's; 0 for the SDK's own) */
    const uint8_t *data;  /* DEVUI_CALL_OK: the callee's answer (len 0 when it answered nothing) */
    size_t len;           /* its bytes */
    bool text;            /* the answer came as text (the callee's devui_reply of a DEVUI_TEXT message) */
    uint32_t retry_after_ms; /* DEVUI_CALL_LIMIT: the wait the cloud asks for (0: none said) */
    uint16_t error_code;  /* DEVUI_CALL_ERROR: the code of the cloud's ERROR, 0 when it was an unknown answer */
} devui_call_result_t;

/* Calls another device by the alias of a link its owner made in the portal (the device's page, "Ligar a outro
 * dispositivo"; F3 B18 stage 4, decision D6 of 27/10, spec §13f): data (len bytes, opaque: the callee gets them as a
 * request, DEVUI_REQUEST, in a session of DEVUI_SESSION_DEVICE) goes through this device's own connection, with no
 * second TLS, and cb gets what came, once, in the SDK's thread (keep it short, as the other callbacks): the callee's
 * devui_reply, a refusal of the cloud, no_reply when nothing came in timeout_ms (0 or above 10,000: 10,000) and a
 * few seconds more, or DEVUI_CALL_NOT_SENT when the connection ended before the call left. At most once (D8): the SDK
 * never repeats it; put a nonce in the data so the callee can tell a repetition, as with the device API. A call waits
 * in the SDK's queue behind what the app queued before it, but takes no credit of the cloud. Callable from any thread
 * and from the callbacks (cb included). cb may be NULL (nobody hears the result); ctx goes to it as it is.
 *   DEVUI_OK                 taken: cb comes, once
 *   DEVUI_E_INVALID_ARG    an alias that is not 1 to 32 of a-z, 0-9 and '-', or a NULL data with len
 *   DEVUI_E_INVALID_SIZE   len above DEVUI_CALL_MAX_LEN, or above what the SDK's queue holds
 *   DEVUI_E_INVALID_STATE  stopped or offline
 *   DEVUI_E_NO_MEM         4 calls wait for their result (one's cb frees one), or the SDK's queue is full (wait for
 *                          DEVUI_EV_TX_READY)
 *   DEVUI_ERR_OVER_QUOTA   above the plan's quota (a call counts as a message of len bytes) */
DEVUI_API devui_err_t devui_call(const char *alias, const void *data, size_t len, uint32_t timeout_ms,
                       void (*cb)(const devui_call_result_t *r, void *ctx), void *ctx);

/* The simple database of the owner account (P82, spec §13k; T17.3): the device reads, writes and sums records of the
 * tables its owner (or its product) declared, through its own connection, with no HTTP. The records stay in the cloud
 * in plain text, out of the vault's end-to-end encryption (decision 6 of P82); the device keeps no copy. The scope of
 * each request: */
#define DEVUI_DB_DEVICE 0u  /* this device's records (a device never sees another's) */
#define DEVUI_DB_ACCOUNT 1u /* the owner account's, with no device: only what the table lets devices do (read, by default) */
/* devui_db_result_t.status: the cloud's answer (the names of the API's errors, §13k.2), or the SDK's own. Values are
 * fixed: a later version only adds. */
#define DEVUI_DB_OK 0u          /* done: answer has the JSON ({"id","ts"} of an insert, {"records","cursor"} of a find...) */
#define DEVUI_DB_INVALID 1u     /* invalido: not the language of §13k.4, a field off the table's schema; answer says which */
#define DEVUI_DB_FORBIDDEN 2u   /* proibido: no owner, or the table does not let devices do it (DEVUI_DB_ACCOUNT) */
#define DEVUI_DB_NOT_FOUND 3u   /* nao_existe: no such table, or no such record */
#define DEVUI_DB_QUOTA 4u       /* cota: the plan's records or writes of the month */
#define DEVUI_DB_LIMIT 5u       /* limite: 60 writes a minute per device, or 4 requests at once; retry_after_ms */
#define DEVUI_DB_UNAVAILABLE 6u /* indisponivel: the service is out (retry_after_ms when known), or no answer came in 10 s,
                                 * or the connection dropped first: it MAY have been done (an insert of the queue goes
                                 * again by itself, with its op_id, and never lands twice) */
#define DEVUI_DB_TOO_LARGE 7u   /* grande_demais: a record above 2 KB or 32 fields, or an answer above what the device
                                 * takes (ask fewer records per page) */
#define DEVUI_DB_ERROR 0xFFu    /* an answer this version does not know (result has it), or the cloud refused the frame
                                 * (error_code) */
/* devui_db_* return this when DEVUI_DB_MAX requests (4) wait for their answer: the cloud's limite, said at once, with
 * nothing sent; one's callback frees one. */
#define DEVUI_ERR_DB_LIMIT (DEVUI_ERR_BASE + 4)
/* devui_db_queue: where the inserts with no cloud wait (decision 5 of P82). */
#define DEVUI_DB_QUEUE_OFF 0u   /* no queue (the default): with no cloud, every request is an error at once */
#define DEVUI_DB_QUEUE_RAM 1u   /* in the RAM: lost on a restart */
#define DEVUI_DB_QUEUE_FLASH 2u /* in the RAM and in the data folder, rewritten at each change: they survive a restart */
/* The largest max_bytes of DEVUI_DB_QUEUE_FLASH. A board's is 2,048: its flash is small. Each change writes the queue whole
 * and waits for the disk: a large one is for the machine that stays long offline, not for many inserts a second. */
#define DEVUI_DB_QUEUE_FLASH_MAX 65536u

/* What a request gave. Valid during the callback only: copy what is needed. */
typedef struct {
    uint8_t status;          /* DEVUI_DB_* */
    uint8_t result;          /* the cloud's answer as it came; 0 when the SDK says DEVUI_DB_UNAVAILABLE itself */
    const char *answer;      /* the answer in JSON, NOT NUL-terminated (len bytes); NULL when none came */
    size_t len;              /* the bytes of answer */
    uint32_t retry_after_ms; /* DEVUI_DB_LIMIT, DEVUI_DB_UNAVAILABLE: the wait the cloud asks for (0: none said) */
    uint16_t error_code;     /* DEVUI_DB_ERROR: the code of the cloud's ERROR, 0 when it was an unknown answer */
    bool queued;             /* an insert that went through the queue */
} devui_db_result_t;

/* A request to the database (spec §13k.4): {"op":op,"table":table,"scope":"device"|"account"} and the members of
 * query, a JSON object or NULL ("{\"filter\":{\"ts\":{\"gte\":\"2026-11-01\"}},\"calc\":{\"total\":{\"sum\":\"valor\"}}}"),
 * built by the SDK: the app never writes the scope. op: insert, update, update_where, delete, delete_where, find or
 * aggregate (one the cloud does not know comes back DEVUI_DB_INVALID); table: [a-z][a-z0-9_]{0,31}. The SDK checks the
 * names, and that query (and the record or set of the thin ones) is one JSON object with nothing after it, followed
 * through its strings and their escapes, so it never adds members to the request; query must not name, at its first
 * level, op, table, scope, id, record, set nor op_id (the SDK writes them). The rest is the cloud's to check
 * (DEVUI_DB_INVALID, with the field in answer). The largest request the SDK sends is 4,083 B of JSON (the room of its
 * send queue), and 4,055 B for an insert of the queue, which adds its
 * op_id (28 B). cb gets what came, once, in the SDK's thread (keep it short, as the other callbacks); cb may be NULL; ctx goes
 * to it as it is, and must live until it comes (for a queued insert, maybe until the next connection). At most once,
 * but the queue's inserts (devui_db_queue). Runs in the SDK's thread and returns once the request is in the core.
 * With no cloud (offline, connecting, the local mode only), an error at once (decision 5 of P82), unless it is an
 * insert and the queue is on: then it waits in the queue (DEVUI_OK) and goes when the connection is up, in order.
 * Where the tables come from: the owner account declares its own in the portal, and a product declares the tables of
 * all its devices (P84, spec §13k.3) on the product's page ("Banco de dados") or with `devui tables push <file>`, with
 * a version of its own; they reach the owner account on first use. Never in the program: the packer refuses a
 * tabelas.json beside web/, and the manifest has no tables. A field the product removed is dropped from an insert or
 * a set (an old device that still sends it keeps writing), and a table the product removed is gone, records and all
 * (DEVUI_DB_NOT_FOUND).
 *   DEVUI_OK                 taken: cb comes, once
 *   DEVUI_E_INVALID_ARG    a scope, op, table, id or JSON object the SDK refuses
 *   DEVUI_E_INVALID_SIZE   the request's JSON above those 4,083 B (4,055 B for the queue's inserts)
 *   DEVUI_E_INVALID_STATE  stopped, offline (with the queue off, or for anything but an insert)
 *   DEVUI_ERR_DB_LIMIT     4 requests wait for their answer (the queue's head counts): one's cb frees one
 *   DEVUI_E_NO_MEM         the SDK's send queue is full now (wait for DEVUI_EV_TX_READY), or the queue of inserts holds
 *                          its max_records or max_bytes (nothing of it is dropped: the oldest records stay)
 *   DEVUI_E_FAIL               DEVUI_DB_QUEUE_FLASH: the data folder did not keep the insert (it is not in the queue either)
 *   DEVUI_E_TIMEOUT        as the other calls that run in the SDK's thread */
DEVUI_API devui_err_t devui_db_request(uint8_t scope, const char *op, const char *table, const char *query,
                             void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx);
/* The thin ones, the same rules: an insert of record (a flat JSON object: {"valor":550,"maquina":"m3"}), the answer
 * {"id":"<24 hex>","ts":"<ISO>"}; with the queue on, it always goes through it (with no cloud too), in order. */
DEVUI_API devui_err_t devui_db_insert(uint8_t scope, const char *table, const char *record,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx);
/* The fields of set (a JSON object; null removes a field) in the record id (24 hex digits); the answer {"ok":true}. */
DEVUI_API devui_err_t devui_db_update(uint8_t scope, const char *table, const char *id, const char *set,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx);
/* Removes the record id; the answer {"ok":true}. */
DEVUI_API devui_err_t devui_db_delete(uint8_t scope, const char *table, const char *id,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx);
/* Records by query's members (filter, sort, limit 1 to 100, cursor; NULL: the first 50 by ts); the answer
 * {"records":[{"id","ts",...}],"cursor":"<the next page's>"|null}. */
DEVUI_API devui_err_t devui_db_find(uint8_t scope, const char *table, const char *query,
                          void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx);
/* Sums, averages, minimums, maximums and counts by query's members (filter, group_by: a field, day, week or month; tz,
 * the IANA zone of the days, UTC by default; calc, up to 8); the answer {"groups":[{"key":...,"<name>":<number>}]}. */
DEVUI_API devui_err_t devui_db_aggregate(uint8_t scope, const char *table, const char *query,
                               void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx);
/* The queue of inserts with no cloud (decision 5 of P82; off by default): where (DEVUI_DB_QUEUE_*), up to max_records
 * records in max_bytes of memory (each takes its JSON and under 40 B). With it on, every devui_db_insert goes through
 * it, cloud or not: it waits with an op_id drawn by the SDK (16 hex digits) and goes in order, one at a time, when the
 * connection is up; after limite or indisponivel (or no answer in 10 s, or a drop) it goes again, after the cloud's
 * wait, with the same op_id, which the cloud takes once in 24 h: a resend never writes the record twice. Its cb comes
 * once, with the answer that ended it. With DEVUI_DB_QUEUE_FLASH (max_bytes up to DEVUI_DB_QUEUE_FLASH_MAX), the
 * records a restart or a devui_stop left in the data folder come back here (with no callback: theirs was of the last boot), and
 * every change rewrites them there. A smaller queue never drops them: more records than
 * max_records all come back (new inserts refused until it is below), and a max_bytes they do not fit in is refused
 * (DEVUI_E_INVALID_SIZE, the folder's copy as it is). The queue belongs to the owner (decision 8 of P82: the device's
 * records go with a change of owner): a new owner, or the limbo, empties it, each record's cb with DEVUI_DB_FORBIDDEN
 * (and a copy kept in the data folder by the last owner is dropped). Called again, the queue goes off first; off
 * (DEVUI_DB_QUEUE_OFF), the records waiting end with DEVUI_DB_UNAVAILABLE (their callbacks, in order) and the folder's
 * copy is emptied; from one of those callbacks this is refused. Call it after devui_start; devui_stop lets it go with
 * no callback (the folder's copy stays for the next start).
 *   DEVUI_OK; DEVUI_E_INVALID_ARG (where unknown, max_records 0, max_bytes below 64, or above DEVUI_DB_QUEUE_FLASH_MAX with
 *   DEVUI_DB_QUEUE_FLASH); DEVUI_E_INVALID_SIZE (the folder's copy does not fit max_bytes); DEVUI_E_NO_MEM (no memory for
 *   it); DEVUI_E_INVALID_STATE (stopped, or from a callback of the queue going off); DEVUI_E_TIMEOUT */
DEVUI_API devui_err_t devui_db_queue(uint8_t where, uint16_t max_records, size_t max_bytes);

/* The most alarms of a list (devui_alarms_set). */
#define DEVUI_ALARMS_MAX 64u
/* devui_alarms_result_t.bad: the SDK refused no alarm. */
#define DEVUI_ALARMS_NONE 0xFFFFu

/* An alarm for the phones (devui_alarms_set). */
typedef struct {
    const char *id;    /* 1 to 16 of a-z, 0-9 and '-', its own in the list; the same id with another time is the same
                        * alarm, moved */
    const char *text;  /* what the phone shows: 1 to 60 characters, by the rule of devui_audit's text */
    const char *note;  /* the second line, the same; NULL: none */
    const char *route; /* the screen it opens, "/remedios" or "remedios"; NULL: the first one */
    int64_t at;        /* once, at this instant: seconds since 1970; 0: by hour, minute and days */
    uint8_t hour;      /* every week, in the phone's zone: 0 to 23 */
    uint8_t minute;    /* 0 to 59 */
    uint8_t days;      /* bit 0 Monday to bit 6 Sunday: 0x7F every day, 0x1F Monday to Friday */
} devui_alarm_t;

/* What came of devui_alarms_set or devui_alarms_get. Valid during the callback only. */
typedef struct {
    uint8_t status;   /* DEVUI_DB_*: DEVUI_DB_OK done; DEVUI_DB_INVALID an alarm out of the rules (bad), or a cloud that does
                       * not have the resource yet; DEVUI_DB_FORBIDDEN no owner; DEVUI_DB_NOT_FOUND another list took the
                       * place of this one on the way; DEVUI_DB_LIMIT too many lists (60 an hour): retry_after_ms;
                       * DEVUI_DB_UNAVAILABLE no answer, or the connection ended: the list in force may be either one;
                       * DEVUI_DB_ERROR an answer this version does not know (result, error_code) */
    uint8_t result;   /* the cloud's answer as it came; 0 when the SDK says it itself */
    bool sent;        /* set, OK: the list went now; false: the one in force had this tag already */
    uint16_t bad;     /* the number of the alarm the SDK refused, 0 the first; DEVUI_ALARMS_NONE */
    uint16_t n;       /* OK: how many alarms are in force */
    uint32_t version; /* OK: the version in force; it grows at each new list, not one by one, and starts from the time in
                       * seconds: only compare it; 0: none */
    uint32_t phones;  /* set, OK, sent: how many phones get it */
    const char *tag;  /* OK: the tag of the list in force, "" when it has none */
    const char *answer; /* not OK: the cloud's answer in JSON, NOT NUL-terminated (len bytes); NULL when none came */
    size_t len;          /* the bytes of answer */
    uint32_t retry_after_ms; /* the wait the cloud asks for (0: none said) */
    uint16_t error_code;     /* DEVUI_DB_ERROR: the code of the cloud's ERROR */
} devui_alarms_result_t;

/* The board's alarms on the phones (P96, recursos-1.md §3): they ring at the time even with the board off and the phone with
 * no internet, on the phones where the person turned them on. This puts a list of n alarms (0 to DEVUI_ALARMS_MAX; 0
 * leaves none) in place of the one in force, whole or not at all. The list never sits whole in the RAM: the SDK asks for one
 * alarm at a time with alarm (i from 0 to n - 1, out zeroed; false gives the list up) and sends them in a few requests,
 * so alarm runs in the SDK's task, over some round trips and maybe twice for the same i: the same answer each time until cb,
 * its texts alive until its next call, nothing of the SDK called in it, and no wait. cb (or NULL) gets what came, once, in the
 * SDK's task.
 * tag: up to 32 of A-Z, a-z, 0-9, '-' and '_', the app's name for this list (its version, or a hash of it), or NULL. With it
 * the SDK first asks for the list in force, and when it has the same tag and the same n sends nothing (sent false): the way for
 * a board that calls this at every start. A list sent while another is on its way takes its place. The SDK waits by
 * itself when the cloud asks for less haste, up to 2 min in all; nothing is kept for a later connection.
 *   DEVUI_OK               taken: cb comes, once
 *   DEVUI_E_INVALID_ARG    n above DEVUI_ALARMS_MAX, a tag out of the rules, or no alarm function
 *   DEVUI_E_INVALID_STATE  stopped or offline
 *   DEVUI_E_NOT_SUPPORTED  the vault mode: the cloud would read the texts (the open UI still can, by the phone's app)
 *   DEVUI_ERR_DB_LIMIT     4 requests to the database wait for their answer: the list takes one of the 4
 *   DEVUI_E_NO_MEM         no heap, or the SDK's send queue is full now
 *   DEVUI_E_TIMEOUT        as the other calls that run in the SDK's task
 * Added with the P96 (the v1 API grows only by additions). */
DEVUI_API devui_err_t devui_alarms_set(uint16_t n, const char *tag, bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx),
                             void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx);
/* The list in force, by its version, n and tag, never its alarms: cb once, as devui_alarms_set's; the same errors. */
DEVUI_API devui_err_t devui_alarms_get(void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx);

/* The requests through the cloud (spec devui-1 §13o; the hub's proposal 2026-12-19): the device asks the cloud to make
 * an HTTPS request, and the answer comes over the connection it already has, with no TLS of its own (no second TLS
 * context, no certificate bundle: the RAM a second TLS takes stays free). Only to the destinations the product declares
 * (the product's page, "Acesso à internet pela nuvem", or `devui fetch push <file>`): host, path, methods and the
 * headers the device may send; never from the program. The bytes count in the month's allowance, both ways.
 * The answer's body comes in order, in pieces of up to a frame (about 1 KB), straight to the app's callback: parse it
 * as it comes; the SDK keeps no copy. With tag (the SHA-256 of the body the app has), the same body comes back as
 * DEVUI_FETCH_SAME with no bytes, even from an origin with no ETag. */
#define DEVUI_FETCH_GET 1u
#define DEVUI_FETCH_POST 2u /* a body of 1 to 4,096 B (the room of the send queue);
                             * the cloud never repeats a POST nor follows its redirect (the 3xx comes back) */
/* devui_fetch_event_t.kind */
#define DEVUI_FETCH_HEAD 1u /* the answer came: result, status, type, location, size, tag, retry_after_ms */
#define DEVUI_FETCH_DATA 2u /* body bytes, in order: data, len, offset */
#define DEVUI_FETCH_END 3u  /* the end, once: result */
/* devui_fetch_event_t.result: the cloud's answer (spec §13o.3), or the SDK's own. A later version only adds. */
#define DEVUI_FETCH_OK 0u           /* the origin answered: status has its HTTP status (4xx and 5xx too) */
#define DEVUI_FETCH_SAME 1u         /* the body is the one of tag: no bytes */
#define DEVUI_FETCH_INVALID 2u      /* the URL, the method, a header or the Content-Type off the product's list entry */
#define DEVUI_FETCH_FORBIDDEN 3u    /* no owner, the host off the product's list, a redirect out of it, or turned off */
#define DEVUI_FETCH_QUOTA 4u        /* the month's allowance is over */
#define DEVUI_FETCH_LIMIT 5u        /* a ceiling (the device's, the product's, the destination's, the day's): retry_after_ms */
#define DEVUI_FETCH_UNAVAILABLE 6u  /* the origin out or slow, the cloud's egress out, no answer in 45 s, the body stopped
                                     * for 120 s, or the connection dropped: retry_after_ms when known */
#define DEVUI_FETCH_TOO_LARGE 7u    /* the body above max, or above the product's ceiling for this destination */
/* devui_fetch returns these: */
#define DEVUI_ERR_FETCH_LIMIT (DEVUI_ERR_BASE + 5) /* 2 requests in flight, or the bucket the cloud announced is empty
                                                    * (5 at once, 10 a minute): wait for an END, or a few seconds */
#define DEVUI_ERR_FETCH_OFF (DEVUI_ERR_BASE + 6)   /* the cloud of this connection takes no request through it */

/* A header the device sends (devui_fetch_request_t.headers). */
typedef struct {
    const char *name;  /* letters, digits and '-' */
    const char *value; /* up to 512 B, never CR nor LF */
} devui_fetch_header_t;

/* A request through the cloud (devui_fetch). */
typedef struct {
    const char *url;                      /* https://, up to 1,024 B, a destination of the product's list */
    uint8_t method;                       /* DEVUI_FETCH_GET (or 0) or DEVUI_FETCH_POST */
    const devui_fetch_header_t *headers;  /* up to 4, each a name the product's entry declares; NULL: none */
    uint8_t n_headers;                    /* how many in headers, 0 to 4 */
    const uint8_t *body;                  /* a POST's; NULL in a GET */
    size_t body_len;                      /* the bytes of body, 1 to 4,096 in a POST, 0 in a GET */
    const uint8_t *tag;                   /* 32 B, the SHA-256 of the body the app has; NULL: none */
    uint32_t max;                         /* the largest body the app takes; 0: 65,536 */
} devui_fetch_request_t;

/* What a request gave. The pointers are valid during the callback only: copy what is needed. */
typedef struct {
    uint8_t kind;            /* DEVUI_FETCH_HEAD, DEVUI_FETCH_DATA or DEVUI_FETCH_END */
    uint8_t result;          /* HEAD and END: DEVUI_FETCH_* */
    uint16_t status;         /* HEAD with DEVUI_FETCH_OK: the origin's HTTP status */
    const char *type;        /* HEAD: the Content-Type, NOT NUL-terminated (type_len), or NULL */
    size_t type_len;         /* the bytes of type */
    const char *location;    /* HEAD: a POST's 3xx Location, NOT NUL-terminated (location_len), or NULL */
    size_t location_len;     /* the bytes of location */
    uint32_t size;           /* HEAD with DEVUI_FETCH_OK: the body's size (0: none) */
    const uint8_t *tag;      /* HEAD with DEVUI_FETCH_OK or DEVUI_FETCH_SAME: the body's SHA-256 (32 B); keep it for
                              * the next request's tag */
    const uint8_t *data;     /* DATA: the bytes, in the body's order */
    size_t len;              /* DATA: the bytes of data (up to a frame, about 1 KB) */
    uint32_t offset;         /* DATA: where data starts in the body */
    uint32_t retry_after_ms; /* HEAD and END with DEVUI_FETCH_LIMIT or DEVUI_FETCH_UNAVAILABLE, when the cloud says */
    uint16_t error_code;     /* END: the code of an ERROR of the cloud to the request (a defect of the wire), else 0 */
} devui_fetch_event_t;

/* A request through the cloud: cb gets HEAD when the answer came, DATA with the body in order, and END, once (END
 * alone when no answer came). cb runs in the SDK's thread (keep it short) and may ask again after END; ctx goes to it as
 * it is, and must live until END. The request is copied: url, headers and body may go after this returns.
 *   DEVUI_OK                 taken: END comes, once
 *   DEVUI_E_INVALID_ARG    a URL not https:// or out of size, a method, a body in a GET, a tag, a header out of its form
 *   DEVUI_E_INVALID_SIZE   above what the SDK's send queue holds
 *   DEVUI_E_INVALID_STATE  stopped, offline, or with no owner
 *   DEVUI_ERR_FETCH_OFF    the cloud of this connection takes no request through it
 *   DEVUI_ERR_FETCH_LIMIT  2 in flight, or the bucket empty
 *   DEVUI_E_NO_MEM         the SDK's send queue is full now (wait for DEVUI_EV_TX_READY)
 *   DEVUI_E_TIMEOUT        as the other calls that run in the SDK's thread */
DEVUI_API devui_err_t devui_fetch(const devui_fetch_request_t *req, void (*cb)(const devui_fetch_event_t *e, void *ctx), void *ctx);
/* The thin one, the same rules: a GET of url, with tag (32 B, or NULL) and max (0: 65,536). */
DEVUI_API devui_err_t devui_fetch_get(const char *url, const uint8_t *tag, uint32_t max,
                            void (*cb)(const devui_fetch_event_t *e, void *ctx), void *ctx);

/* The vault mode (devui_config_t.vault; F3 T8.2, spec §13i, proposal P79). What each message adds on the wire: the
 * largest message of devui_send and devui_reply is the usual one less this. */
#define DEVUI_VAULT_OVERHEAD 26u
/* The size of devui_vault_psk_text's text with its NUL: 55 characters of Crockford base32 in 11 groups of 5 with
 * hyphens ("XXXXX-XXXXX-..."). */
#define DEVUI_VAULT_PSK_TEXT_SIZE 66u
/* The vault's PSK as the user types it in the portal, once per browser (it goes with a check: a typo is caught before
 * the handshake). Show it on the product's screen (and its QR, the same text); never send it through the cloud, nor log it where the cloud reads: who has
 * it and the portal opens the device's pages. It stays across a factory reset (it may be on a label); devui_vault_reset
 * with true draws a new one. Runs in the SDK's thread. out: at least DEVUI_VAULT_PSK_TEXT_SIZE bytes.
 *   DEVUI_OK                 out holds the text
 *   DEVUI_E_INVALID_ARG    out NULL or size below DEVUI_VAULT_PSK_TEXT_SIZE
 *   DEVUI_E_INVALID_STATE  stopped, or started without devui_config_t.vault
 *   DEVUI_E_TIMEOUT        as the other calls that run in the SDK's thread */
DEVUI_API devui_err_t devui_vault_psk_text(char *out, size_t size);
/* Erases the device's access list (the users' keys and roles that entered with the PSK) and, with new_psk, draws a new
 * PSK and a new static key: for a product with a screen, after a physical reset (a button held), so the old PSK no
 * longer opens it. Every tab does its handshake again (the open sessions are told closed). A change of owner, or the
 * device back to the limbo, erases the list by itself; the PSK stays. Runs in the SDK's thread.
 *   DEVUI_OK                 done
 *   DEVUI_E_INVALID_STATE  stopped, started without devui_config_t.vault
 *   DEVUI_E_FAIL               the new PSK could not be kept in the data folder (the old one stays)
 *   DEVUI_E_TIMEOUT        as the other calls that run in the SDK's thread */
DEVUI_API devui_err_t devui_vault_reset(bool new_psk);
/* Whether the access list takes new users (open, the default at each devui_start) or not: closed, a browser with the
 * right PSK but a key not on the list is refused ("access refused by the board"). The first key on the list is the
 * owner's; the next ones enter with the cloud's role, never as owner. Up to 8 keys. Runs in the SDK's thread.
 *   DEVUI_OK, DEVUI_E_INVALID_STATE (stopped, or without devui_config_t.vault), DEVUI_E_TIMEOUT */
DEVUI_API devui_err_t devui_vault_enroll(bool open);

/* The owner account's preferences (T20.1 of the time zone, spec devui.1 §13l, P83): the last ones the cloud sent and
 * the SDK accepted, kept in the data folder across boots (DEVUI_EV_PREFS when they change). Call it after devui_start (also
 * offline, also from a callback): a boot with no cloud reads the ones of the data folder. DEVUI_OK with out filled;
 * DEVUI_E_NOT_FOUND when the device has none (it never got them from the cloud, the factory reset erased them, or
 * devui_start was not called yet); DEVUI_E_INVALID_ARG with out NULL. */
DEVUI_API devui_err_t devui_get_prefs(devui_prefs_t *out);

/* The binary contract of the screen and the history (P95): the program fills a struct and publishes it; the SDK decides what
 * goes to the pages and to the history, and when, by the contract's file (thermostat.json), from which `devui contract gen`
 * writes the header with the struct (ThermostatState) and the contract (thermostat_contract). No JSON here, and no traffic
 * for what did not change. A program that never calls devui_publish sends what it always sent.
 * publish copies the state, makes a sample of the history when it is the time, and returns: it never waits for the network.
 * Call it as often as the values change, at least as fast as the contract's history.every and screen.alive: a program that
 * stops publishing is seen as stopped, never as unchanged. From any thread (each call is one whole state, never a mix of
 * two), before or after devui_start, and from a callback. Best before devui_start: the first connection already announces the
 * contract, and a first publish after it makes the SDK connect again, once. With "buffer": "app", right after devui_start
 * instead, which is in time too: a record says whose the sample is, and before it the SDK does not know the owner.
 * One contract per process, also across a devui_stop and a devui_start; the samples with no answer stay between them, and are
 * lost when the process ends (devui_history_flush, or "buffer": "app"). The pages of the local mode get the screen too, with the
 * cloud out as well; the program's own devui_send and callbacks work beside it as before.
 *   DEVUI_OK             copied
 *   DEVUI_E_INVALID_ARG  contract or state NULL, another contract than the first one published, or one whose memories or
 *                        rates break the rules (never a generated one)
 *   DEVUI_E_FAIL         the system gave no random number for the first one: try again */
DEVUI_API devui_err_t devui_publish(const devui_contract_t *contract, const void *state);
/* The cloud's time now, in ms since 1970 (UTC): its clock at the last connection of this process, plus what passed since on
 * the machine's own that never goes back; 0: no connection yet. It needs no contract, and does not read the system's clock. */
DEVUI_API int64_t devui_time_ms(void);

/* devui_history_status_t.state */
#define DEVUI_HISTORY_OFFLINE 0u /* no connection: the samples wait */
#define DEVUI_HISTORY_WAITING 1u /* connected, and the cloud takes no samples now: the product does not have this version of the
                                  * contract, its history is off, or the device has no owner or no product */
#define DEVUI_HISTORY_ON 2u      /* the samples go to the cloud */
/* The history on this side (devui_history_status). */
typedef struct {
    uint8_t state;    /* DEVUI_HISTORY_OFFLINE, DEVUI_HISTORY_WAITING or DEVUI_HISTORY_ON */
    bool pending;     /* some sample has no answer of the cloud yet */
    uint32_t series;  /* the series in use: a new one at each run of the program and each owner */
    uint32_t first;   /* the oldest sample with no answer yet... */
    uint32_t unsent;  /* ...the first one that did not go yet... */
    uint32_t next;    /* ...and the number of the next one: next - first samples wait for an answer */
    uint32_t used;    /* bytes of the contract's buffer in use; 0 with "buffer": "app" */
    uint32_t dropped; /* since the start: samples lost because the buffer was full; with "buffer": "app", the ones that found
                       * no room on their way to the program (DEVUI_EV_HISTORY_SAMPLE) */
    uint32_t refused; /* since the start: samples the cloud refused */
} devui_history_status_t;
/* How the history is, for a screen or a log. DEVUI_OK; DEVUI_E_INVALID_ARG with out NULL; DEVUI_E_INVALID_STATE with the SDK
 * stopped; DEVUI_E_NOT_FOUND before the first devui_publish, or with a contract that has no history. */
DEVUI_API devui_err_t devui_history_status(devui_history_status_t *out);
/* Sends every sample now and waits, up to timeout_ms, for the cloud to answer for them: before the devui_stop of a program that
 * ends. From a callback it asks and returns at once. With "buffer": "app" the records still come from the program, which
 * must be free to answer DEVUI_EV_HISTORY_WANT.
 *   DEVUI_OK               no sample waits for an answer (nor is there a history)
 *   DEVUI_E_TIMEOUT        some still do; they go on being sent
 *   DEVUI_E_INVALID_STATE  they cannot go now: stopped, offline, or DEVUI_HISTORY_WAITING */
DEVUI_API devui_err_t devui_history_flush(uint32_t timeout_ms);
/* The answer to DEVUI_EV_HISTORY_WANT, for a contract with "buffer": "app": id, the event's; records, as DEVUI_EV_HISTORY_SAMPLE
 * gave them, one right after the other, len bytes in all; len 0: there are no more. One call sends one block; what did not go in
 * it is asked for again by another WANT, so nothing is lost by giving too much. used (may be NULL): the bytes taken. From any
 * thread. records may go once this returns.
 *   DEVUI_OK               *used bytes went to the send queue (0 with len 0)
 *   DEVUI_E_INVALID_STATE  not now: offline, no room, or the id is of an older question: wait for the next WANT
 *   DEVUI_E_INVALID_ARG    records NULL with len, or the first record is not one (a torn write): skip *used bytes of it, or,
 *                          when that is 0, the rest of what was read, and give the next ones
 *   DEVUI_E_NOT_FOUND      no contract with "buffer": "app" was published */
DEVUI_API devui_err_t devui_history_give(uint32_t id, const void *records, size_t len, size_t *used);

/* The direct channel (spec devui.1 §13p): a page and this program exchange heavy data (video, files) straight between them,
 * by WebRTC, up to 4 MB a message. The cloud authorizes and carries the negotiation only; the page opens the channel
 * (dev.direct() of the lib) and this program answers. With devui_config_t.direct.
 *
 * A channel has a number of its own, never given again in this process, that stays through a reconnection with the cloud and of
 * the WebRTC itself. Everything of it comes by one callback, in the channel's own thread, never the SDK's: nothing of a channel
 * before its OPEN nor after its CLOSE. The callback may take its time (the other channels wait for it, the cloud's connection
 * does not) and may call any function of the SDK. */
#define DEVUI_DIRECT_MAX ((4u << 20) + (64u << 10)) /* the largest message, each way: 4 MB and 64 KB */
#define DEVUI_DIRECT_STREAMS 16u                    /* the live streams of a channel, 0 to 15; the 0 goes ahead of the others */
#define DEVUI_DIRECT_BULK 0x100u                    /* in place of a stream: the requests and their answers, on a connection apart */
#define DEVUI_DIRECT_REQUESTS 16u                   /* the requests of the page waiting for their answer, a channel; for a moment more, when
                                                     * the page gives up some and asks others */
/* devui_direct_close's reasons, the program's own: they reach the page. */
#define DEVUI_DIRECT_REASON_MIN 4900u
#define DEVUI_DIRECT_REASON_MAX 4999u

typedef enum {
    /* The page and the program talk from here. reopened: the connection of the live streams was made again and what was on its
     * way is lost: start over (a video, from its next keyframe). */
    DEVUI_DIRECT_OPEN = 0,
    DEVUI_DIRECT_MESSAGE, /* stream, data, len, flags; with DEVUI_REQUEST, id: answer with devui_direct_reply */
    /* There is room again in stream, after a DEVUI_E_NO_MEM: its queue is at its low mark and what was refused fits now. One
     * comes after each refusal, or one for several of the same stream. */
    DEVUI_DIRECT_ROOM,
    /* The end, once. reason: 1000 the page closed it; 1001 devui_stop; 1006 the network, with no way back in 30 s; 4403 the
     * access was taken; 4405 the role changed (the page opens another); 4408 the cloud did not renew it; 4410 the device was
     * unlinked; 4413 a message too large; 4451 blocked; 4900 to 4999, devui_direct_close's. A later one may come. */
    DEVUI_DIRECT_CLOSE
} devui_direct_type_t;

/* Valid during the callback only, data included; it grows at the end. */
typedef struct {
    devui_direct_type_t type;
    uint32_t channel;
    uint16_t session;     /* the page's session now: it changes when the page or the program reconnects */
    uint8_t role;         /* as devui_event_t.role: 1 owner, 2 operator, 3 reader */
    uint8_t session_kind; /* DEVUI_SESSION_* */
    uint16_t stream;      /* MESSAGE, ROOM: 0 to 15, or DEVUI_DIRECT_BULK */
    uint16_t reason;      /* CLOSE */
    uint8_t flags;        /* MESSAGE: DEVUI_TEXT, DEVUI_REQUEST */
    bool reopened;        /* OPEN */
    uint32_t id;          /* MESSAGE with DEVUI_REQUEST: never the same again in this channel */
    const uint8_t *data;
    size_t len;
} devui_direct_event_t;

/* The callback of the direct channels; NULL removes it. Set it before devui_start. As devui_on_message: once this returns, the
 * earlier one is neither running nor called again (but from inside a callback of the SDK, this one or another, where it does not
 * wait). */
DEVUI_API void devui_on_direct(void (*cb)(const devui_direct_event_t *e, void *ctx), void *ctx);
/* Copies to the stream's queue and returns at once. Each stream arrives in order and with no loss while the connection is the
 * same; one stream never waits for another, and those with something to send take turns. flags: DEVUI_TEXT. A reader gets what
 * the program sends; what a reader sends comes only with DEVUI_OPT_READER_DATA. With the connection of the live streams down,
 * what is sent to a stream goes nowhere, and OPEN tells when it is back.
 *   DEVUI_OK               queued
 *   DEVUI_E_NO_MEM         the stream's queue, or direct_memory, has no room: a ROOM comes
 *   DEVUI_E_INVALID_SIZE   above the queue's max, so never
 *   DEVUI_E_INVALID_ARG    a stream that is not 0 to 15, or a NULL with len
 *   DEVUI_E_NOT_FOUND      no such channel, or it closed; so in every function below */
DEVUI_API devui_err_t devui_direct_send(uint32_t channel, uint16_t stream, const void *data, size_t len, uint32_t flags);
/* The answer to a request of the page, by the transfers' connection, in the callback or later, from any thread: keep channel
 * and id. As devui_direct_send, with the ROOM of DEVUI_DIRECT_BULK; after a DEVUI_E_NO_MEM the id still holds. DEVUI_OK too,
 * and nothing sent, when the page gave up or the connection the request came by went. */
DEVUI_API devui_err_t devui_direct_reply(uint32_t channel, uint32_t id, const void *data, size_t len, uint32_t flags);
/* The most a stream's queue holds (DEVUI_DIRECT_MAX at first) and the mark a ROOM waits for (half of it). A max below what is
 * queued throws nothing away. They stay after a reopened. */
DEVUI_API devui_err_t devui_direct_limit(uint32_t channel, uint16_t stream, size_t max, size_t low);
/* Throws away what is queued and did not start to go; the message in the middle ends. dropped: how many, or NULL. */
DEVUI_API devui_err_t devui_direct_flush(uint32_t channel, uint16_t stream, uint32_t *dropped);

#define DEVUI_DIRECT_PATH_UNKNOWN 0u
#define DEVUI_DIRECT_PATH_DIRECT 1u
#define DEVUI_DIRECT_PATH_RELAY 2u /* by a TURN server: the page tells, the program cannot see it */
/* It grows at the end: size, below, says which one the program has. */
typedef struct {
    uint32_t queued;  /* the bytes the page did not confirm yet: the queue's and the ones on their way */
    uint32_t age_ms;  /* how long the oldest of them waits */
    uint32_t rate;    /* bytes a second the connection of this stream has carried lately */
    int32_t rtt_ms;   /* the round trip; -1: not measured yet */
    uint8_t path;     /* DEVUI_DIRECT_PATH_* */
    bool open;        /* the live streams' connection is up */
    uint8_t reserved[6];
} devui_direct_info_t;
DEVUI_API devui_err_t devui_direct_info(uint32_t channel, uint16_t stream, devui_direct_info_t *out, size_t size);
/* Closes a channel: reason, DEVUI_DIRECT_REASON_MIN to _MAX (0: 1000), reaches the page. CLOSE comes. */
DEVUI_API devui_err_t devui_direct_close(uint32_t channel, uint16_t reason);

/* The version of the library that runs ("1.29.0"), which may be later than the one of this header. */
DEVUI_API const char *devui_version(void);

/* F0 diagnostics, outside the twelve: the device_id in base32 (26 characters), valid after devui_start. */
DEVUI_API const char *devui_device_id(void);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_H */

#ifndef DEVUI_CONN_H
#define DEVUI_CONN_H

/* The device's connection: state machine, handshake with the signed transcript (spec §6), send path with pieces and
 * uplink credit (§7, §8), downstream credit returned in batches, GOAWAY, PARAMS and the retry policy (§10, §11).
 * Event-driven: the port calls devui_conn_on_open/on_message/on_closed from its transport and devui_conn_tick
 * periodically (every 100 ms or less). Nothing here blocks. */

#include "devui/devui_backoff.h"
#include "devui/devui_hal.h"
#include "devui/devui_proto.h"
#include "devui/devui_quota.h"
#include "devui/devui_rx.h"
#include "devui/devui_trust.h"
#if DEVUI_VAULT
#include "devui/devui_vault.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifndef DEVUI_CONN_TXBUF
#define DEVUI_CONN_TXBUF 4096u /* biggest frame the device sends (MAX_TX_FRAME is capped to this) */
#endif
/* The buffer where the core builds a frame (devui_conn_t.txbuf): the HELLO and its signed transcript, the control
 * frames and the bundle's chunks. A message of the send queue is not built here: its frame goes out of the queue
 * itself, the header written in the 8 bytes before each piece (send_pieces; the memory's review of 27/11/2026), so
 * this buffer no longer has to hold the biggest frame. 1,536 B, or DEVUI_CONN_TXBUF when that is smaller (the "8266"
 * profile's 1,024 B, as before). What sets its size is the HELLO's signed transcript: 71 B, the endpoint's name (up
 * to 253) and the HELLO's TLVs, which with everything on (a signed UI, the owner's keys, the trust orders, the health
 * values, the OTA, the longest project_key, fw_version and platform version, and a provisioning token of 128
 * characters) come to ~720 B: ~1,045 B in all, with ~490 B to spare for what the HELLO still gains. A HELLO that
 * does not fit is refused at the init, which says so. */
#ifndef DEVUI_CONN_CTLBUF
#if DEVUI_CONN_TXBUF < 1536u
#define DEVUI_CONN_CTLBUF DEVUI_CONN_TXBUF
#else
#define DEVUI_CONN_CTLBUF 1536u
#endif
#endif
#define DEVUI_HANDSHAKE_TIMEOUT_MS 15000u /* CHALLENGE or HELLO_ACK not arriving (proposal) */
#define DEVUI_CREDIT_FLUSH_MS 50u         /* downstream credit is returned at most this late */
#define DEVUI_ERR_WOULD_BLOCK -4          /* no uplink credit now; try again after the next CREDIT */
#define DEVUI_ERR_STATE -5                /* not READY, or session not open */
#define DEVUI_ERR_TOO_LARGE -6            /* above MAX_TX_MSG */
#define DEVUI_ERR_QUEUE_FULL -7           /* the send queue is full: try again after tx_ready (F1 T2.1) */
#define DEVUI_ERR_QUOTA -8                /* above QUOTA_MSGS_PER_S or QUOTA_BYTES_PER_S (F1 T2.2) */
#define DEVUI_ERR_OWNED -9                /* pairing refused locally: the device has an owner (spec §6.4) */
#define DEVUI_ERR_MANIFEST -10            /* init: the manifest's container_sha256 is not the container's (F2 T11.2) */
#define DEVUI_ERR_STALE -11               /* devui_conn_reply: the request is not of the connection that is up now */
/* -12 is DEVUI_ERR_AGAIN (devui_hal.h) */
#define DEVUI_ERR_UNSUPPORTED -13 /* devui_conn_audit: the cloud of this connection takes no AUDIT (no AUDIT_QUOTA) */
#define DEVUI_ERR_INVALID -14     /* devui_conn_audit: the text is empty, too long, not UTF-8 or has a control character */
#define DEVUI_ERR_NOT_OPEN -15    /* devui_conn_session_close: no such session open on this connection */
#define DEVUI_ERR_CALLS -16       /* devui_conn_call: DEVUI_CALL_MAX calls wait for their result; one's callback frees one */
#define DEVUI_ERR_DB_SLOTS -17    /* devui_conn_db: DEVUI_DB_MAX requests wait for their DB_REPLY (the cloud's limite,
                                   * said here with nothing sent); one's callback frees one */
#define DEVUI_ERR_FETCH_SLOTS -18 /* devui_conn_fetch: DEVUI_FETCH_MAX requests are in flight (the cloud's limite, said
                                   * here with nothing sent); one's END frees one */
#define DEVUI_ERR_FETCH_BUCKET -19 /* devui_conn_fetch: the bucket of FETCH_QUOTA is empty (the cloud's limite) */
/* Pairing (spec §6.4, F1 T2.6) */
#define DEVUI_PAIR_TTL_S 600u              /* a code lives 10 min (scope §6.11) */
#define DEVUI_PAIR_RENEW_BEFORE_MS 10000u  /* a new code goes out 10 s before the current one ends */
#define DEVUI_PAIR_RESEND_MIN_MS 60000u    /* on a reconnection, the code is sent again only with more than this left */
#define DEVUI_PAIR_RETRY_MIN_MS 1000u     /* after a 4429 of the CODE, it goes again no sooner than this (a hostile
                                           * or broken RETRY_AFTER_MS of 1 ms never makes a CODE per round trip) */
#define DEVUI_PAIR_CONFIRM_AFTER_MS 5000u  /* CONFIRM goes this long after the last press, or at the window's end */
#define DEVUI_PAIR_NO_ACK_WAIT_MS 5000u    /* a cloud that sent no CODE_ACK in this boot (one before P63): the code is
                                            * taken as kept this long after its CODE with no 4429 on the same
                                            * connection, the rule before P63 (F2, answers 47 and 49 of 25/10) */
#define DEVUI_PAIR_BASE_MAX 128u           /* PAIR_BASE_URL, in bytes (§4.1) */
/* The SDK's keys in the storage HAL, and the clock floor the ESP-IDF port keeps beside them (T4.2). */
#define DEVUI_STORE_WINDOW_KEY "devui.win"         /* RECONNECT_WINDOW_MS, u32 */
#define DEVUI_STORE_PAIR_BASE_KEY "devui.pairbase" /* PAIR_BASE_URL (spec §6.3), for a code's URL before connecting */
#define DEVUI_STORE_OWNER_KEY "devui.owner"        /* the last owner a HELLO_ACK said: 1 limbo, 2 owned (u8) */
#define DEVUI_STORE_OWNER_GEN_KEY "devui.ogen"     /* the last OWNER_GEN seen with an owner, u32; 0 = none (§13b.1) */
/* the active pairing code and its end in the cloud's time (ms since 1970, SERVER_TIME_MS), 8 + 8 B; zeros = none: a
 * reboot keeps a valid code (F2 T12.8) */
#define DEVUI_STORE_PAIR_CODE_KEY "devui.paircode"
#define DEVUI_STORE_FLOOR_KEY "floor"              /* the clock floor: it survives the factory reset */
/* The firmware update's state (P87, devui_ota_engine.c): the anti-downgrade floor, the release running, the brake, the
 * outcome of the last OTA. All of it survives the factory reset (the image does not change with it, and the floor must
 * never go back). */
#define DEVUI_STORE_FW_PREFIX "devui.fw_"
/* The owner keys an OWNER_KEY brought (F3 T4.10, spec §13c.8, P72 A1): the sequence (u32) and 1 or 2 points of 65 B
 * (the new key, then the one that signed it), 69 or 134 B. With a sequence above 0 they take the place of the build's.
 * They survive the factory reset, as the trust orders: a reset must not take the device back to a key the cloud
 * retired (devui_reset_keeps_key). */
#define DEVUI_STORE_OWNER_KEYS_KEY "devui.okeys"
/* The factory reset (spec §6.4): u8 flags (the erase begun, the notice the cloud has not confirmed, an owner whose
 * generation never came), then the highest generation of the ownerships a reset ended (u32; 0: none). It survives the
 * reset, which wrote it (devui_reset_begin), and the generation its confirmation too: that ownership never comes back. */
#define DEVUI_STORE_RESET_KEY "devui.rst"
#define DEVUI_RESET_STORE_LEN 5u
#define DEVUI_OWNER_KEYS_STORE_MAX (4u + 2u * 65u)
/* The account's preferences of the last PREFS accepted (T20.1 of the time zone, spec §13l.2, P83), for the local mode
 * and for a boot with no cloud: u8 length and the TIME_ZONE, the same for the POSIX_TZ, then for the LOCALE, 6 to
 * DEVUI_PREFS_STORE_MAX B; one byte 0: none (the limbo erased them). A value that does not read back by the rules of
 * §13l.2 is none. The factory reset erases the key, and the limbo writes the byte 0 (decision of 10/11: the old
 * owner's zone and language never reach the next one); a boot that finds the limbo stored with preferences still
 * there (a write cut between the two) writes it then and loads none. */
#define DEVUI_STORE_PREFS_KEY "devui.prefs"
#define DEVUI_PREFS_STORE_MAX (3u + DEVUI_TIME_ZONE_MAX + DEVUI_POSIX_TZ_MAX + DEVUI_LOCALE_MAX)
#ifndef DEVUI_CONN_TXQ
#define DEVUI_CONN_TXQ 4096u /* the app's messages waiting for uplink credit, with 10 B of header each */
#endif
#define DEVUI_CONN_TXQ_HDR 10u /* the header of an item of the send queue */
#ifndef DEVUI_CONN_CTLQ
/* the control frames the transport refused with DEVUI_ERR_AGAIN (devui_hal.h), kept in order with 2 B of length each:
 * ACK, ERROR, PAIR, SESSION_CLOSE (8 to 28 B each), the signed UNPAIR (75 B), the HELLO (hundreds of bytes). One that
 * does not fit ends the connection, logged, so a frame is never lost in silence: a HELLO longer than the room ends that
 * attempt (the way out is empty right after the opening, so a port refuses it only when that one is already lost). */
#define DEVUI_CONN_CTLQ 256u
#endif
/* The trust orders' handler (F2 T10.3, spec §13b.6). 0 compiles it out: the device behaves as one built without order
 * keys (cfg.order_keys NULL), a mode the spec already has (a TRUST_ORDER is logged and dropped, no ORDER_SEQ in the
 * HELLO), and devui_conn_t loses its devui_trust_t (1,592 B) and the handler its ~6.9 KB of flash. For the smallest
 * chips: the "8266" profile (devui_config.h; the ESP8266 measurement of 17/10, cut c5). */
#ifndef DEVUI_TRUST_ORDERS
#define DEVUI_TRUST_ORDERS 1
#endif
#define DEVUI_UPLOAD_RESERVE 1024u         /* uplink room kept for DATA while the bundle uploads (§6.10) */
/* The call of one device to another (F3 B18 stage 4, spec §13f, P73). */
#ifndef DEVUI_CALL_MAX
#define DEVUI_CALL_MAX 4u /* calls waiting for their result at once: the cloud takes 4 in flight per connection (§13f.4) */
#endif
#define DEVUI_CALL_GRACE_MS 5000u /* the wait for a CALL_REPLY beyond the call's timeout: the way there and back */
/* devui_conn_call_result_t.status: a CALL_RESULT (DEVUI_CALL_RESULT_* of devui_proto.h), or one of the SDK's own: */
#define DEVUI_CALL_STATUS_NOT_SENT 0xFEu /* the connection ended before the CALL left: nothing was done, nor asked */
#define DEVUI_CALL_STATUS_ERROR 0xFFu    /* a CALL_RESULT this version does not know (result has it), or an ERROR of
                                          * the cloud to the CALL (error_code has it) */

/* What a call gave (devui_conn_call). data and len: the callee's answer with DEVUI_CALL_RESULT_OK (len 0 when it
 * answered nothing), valid during the callback only; text: that answer came with TEXT. retry_after_ms: with
 * DEVUI_CALL_RESULT_LIMIT, the cloud's wait (0: none said). */
typedef struct {
    uint8_t status;
    uint8_t result; /* the CALL_RESULT as it came; 0 with an SDK status */
    const uint8_t *data;
    size_t len;
    bool text;
    uint32_t retry_after_ms;
    uint16_t error_code; /* the ERROR's code with DEVUI_CALL_STATUS_ERROR; 0 otherwise */
} devui_conn_call_result_t;

typedef void (*devui_conn_call_cb_t)(void *ctx, const devui_conn_call_result_t *r);

typedef struct {
    devui_conn_call_cb_t cb;
    void *ctx;
    uint64_t deadline;   /* sent: when it ends with no_reply (DEVUI_CALL_RESULT_NO_REPLY) */
    uint32_t id;
    uint16_t timeout_ms; /* at most DEVUI_CALL_TIMEOUT_MAX_MS */
    bool used;
    bool sent;           /* its CALL left: its id is the CALL_ID of the answer */
} devui_call_slot_t;

/* The simple database of the owner account (P82, spec §13k; T17.3 of the database's list): DB and DB_REPLY, in the
 * mould of the CALL. The SDK writes the request's JSON (§13k.4) from its parts (devui_db_compose), with the scope in it;
 * the cloud interprets it. */
#define DEVUI_DB_DEVICE 0u  /* "scope":"device": the device's own records (the default of the spec on the device) */
#define DEVUI_DB_ACCOUNT 1u /* "scope":"account": the owner account's, with no device (what the table lets devices do) */
#ifndef DEVUI_DB_MAX
#define DEVUI_DB_MAX 4u /* requests waiting for their DB_REPLY at once: the cloud takes 4 per connection (§13k.3) */
#endif
/* No DB_REPLY this long after the DB left: indisponivel (§13k.5, "the SDK's 10 s"): the cloud's own wait of 5 s
 * (§13k.3, step 7) and 5 s for the way there and back, as the CALL's grace. */
#define DEVUI_DB_WAIT_MS 10000u
/* The queue (devui_conn_db_queue, decision 5 of P82): a queued insert the cloud refused with limite or indisponivel
 * goes again after its RETRY_AFTER_MS (at most DEVUI_DB_RETRY_MAX_MS), or after DEVUI_DB_RETRY_MS when none came;
 * also when its DB_REPLY did not come in DEVUI_DB_WAIT_MS. */
#define DEVUI_DB_RETRY_MS 5000u
#define DEVUI_DB_RETRY_MAX_MS 600000u
/* devui_conn_db_result_t.status: a DB_RESULT (DEVUI_DB_RESULT_* of devui_proto.h), or the SDK's own: */
#define DEVUI_DB_STATUS_ERROR 0xFFu /* a DB_RESULT this version does not know (result has it), or an ERROR of the cloud
                                     * to the DB (error_code has it): a defect of the wire, never repeated */
#define DEVUI_DB_TABLE_MAX 32u  /* a table's name: [a-z][a-z0-9_]{0,31} */
#define DEVUI_DB_ID_LEN 24u     /* a record's id: 24 hex digits */
#define DEVUI_DB_OP_MAX 16u     /* an op: [a-z_]{1,16} (insert, update, update_where, delete, delete_where, find, aggregate) */
#define DEVUI_DB_OP_ID_LEN 16u  /* the queue's op_id: 16 hex digits drawn on the device (§13k.4) */
/* what the op_id adds to a queued insert's JSON: ,"op_id":"<16 hex>" */
#define DEVUI_DB_OP_ID_EXTRA (sizeof ",\"op_id\":\"\"" - 1u + DEVUI_DB_OP_ID_LEN)
/* the queue kept in the storage (devui_db_queue_t.persist): the records, as the RAM has them */
#define DEVUI_STORE_DB_QUEUE_KEY "devui.dbq"

/* What a request to the database gave (devui_conn_db). answer and len: the DB_ANSWER, JSON with no NUL, valid during
 * the callback only (NULL and 0 when none came). retry_after_ms: with limite and indisponivel, the cloud's wait (0: none
 * said). queued: an insert of the queue, whose op_id it carries. */
typedef struct {
    uint8_t status;
    uint8_t result; /* the DB_RESULT as it came; 0 when the SDK says indisponivel (no DB_REPLY in time, or a drop) */
    const char *answer;
    size_t len;
    uint32_t retry_after_ms;
    uint16_t error_code; /* the ERROR's code with DEVUI_DB_STATUS_ERROR; 0 otherwise */
    bool queued;
    char op_id[DEVUI_DB_OP_ID_LEN + 1u]; /* queued: its op_id, NUL-terminated; "" otherwise */
} devui_conn_db_result_t;

typedef void (*devui_conn_db_cb_t)(void *ctx, const devui_conn_db_result_t *r);

/* The parts of a request (§13k.4). The JSON is {"op":op,"table":table,"scope":"device"|"account"} and then, when not
 * NULL, "id":id, key:value (key "record" or "set", value a JSON object), and the members of more (a JSON object whose
 * members join the request: filter, sort, limit, cursor, group_by, tz, calc...). The SDK checks the names, the id and
 * that value and more look like objects (a '{' to a '}'); the rest of the JSON is the cloud's to check (invalido). */
typedef struct {
    uint8_t scope; /* DEVUI_DB_DEVICE or DEVUI_DB_ACCOUNT */
    const char *op;
    const char *table;
    const char *id;
    const char *key;
    const char *value;
    const char *more;
} devui_db_req_t;

typedef struct {
    devui_conn_db_cb_t cb;
    void *ctx;
    uint64_t deadline; /* sent: when it ends with indisponivel */
    uint32_t id;
    bool used;
    bool sent;   /* its DB left: its id is the DB_ID of the answer */
    bool queued; /* the head of the queue: its record stays there until an answer that is not limite nor indisponivel */
} devui_db_slot_t;

/* The requests through the cloud (spec §13o; the hub's proposal 2026-12-19): the device asks the cloud to make an
 * HTTPS request to a destination its product declared, and gets the answer over this connection. */
#ifndef DEVUI_FETCH_MAX
#define DEVUI_FETCH_MAX 2u /* in flight at once: the cloud takes 2 per connection (§13o.2); 0 compiles it out */
#endif
#define DEVUI_FETCH_WINDOW_FRAMES 4u   /* the body's credit: 4 frames of MAX_RX_FRAME − 16 B, renewed at its half */
#define DEVUI_FETCH_REPLY_WAIT_MS 45000u /* no FETCH_REPLY this long after the FETCH left: indisponivel (the cloud
                                          * answers within 40 s, its refusal included: spec §13o.4) */
#define DEVUI_FETCH_REPEAT_MS 10000u   /* no new body byte this long with credit open: the FETCH_WANT again, with no
                                        * REWIND (the TCP delivers what is on its way; spec §13o.4) */
#define DEVUI_FETCH_GIVEUP_MS 120000u  /* no new body byte this long with the connection up: indisponivel */
#define DEVUI_FETCH_DEFAULT_MAX 65536u /* the FETCH_MAX when the app gives none */

typedef struct {
    const char *name;  /* letters, digits and '-', 1 to 64 */
    const char *value; /* 0x20 to 0x7E and the tab, up to 512; never CR or LF */
} devui_conn_fetch_header_t;

/* A request through the cloud. url: https://, 9 to 1,024 B, a destination of the product's list (the cloud checks it:
 * proibido). method: DEVUI_FETCH_METHOD_GET or _POST (0: GET). body: a POST's, 1 to 4,096 B (and what the send queue
 * holds). tag: the SHA-256 of the body the app has (32 B, or NULL): the same body comes back as DEVUI_FETCH_RESULT_SAME
 * with no bytes. max: the largest body the app takes (0: DEVUI_FETCH_DEFAULT_MAX). */
typedef struct {
    const char *url;
    uint8_t method;
    const devui_conn_fetch_header_t *headers;
    uint8_t n_headers; /* up to DEVUI_FETCH_HEADERS_N */
    const uint8_t *body;
    size_t body_len;
    const uint8_t *tag;
    uint32_t max;
} devui_conn_fetch_req_t;

typedef enum {
    DEVUI_FETCH_EV_HEAD = 1, /* the FETCH_REPLY came: result, status, type, location, size, tag, retry_after_ms */
    DEVUI_FETCH_EV_DATA,     /* body bytes, in order: data, len, offset */
    DEVUI_FETCH_EV_END,      /* the end, once: result (DEVUI_FETCH_RESULT_*, or the SDK's indisponivel) */
} devui_fetch_ev_kind_t;

/* What a request through the cloud gives (devui_conn_fetch_cb_t). The pointers are valid during the callback only. */
typedef struct {
    devui_fetch_ev_kind_t kind;
    uint8_t result;            /* HEAD and END: the FETCH_RESULT; DEVUI_FETCH_RESULT_UNAVAILABLE for the SDK's own */
    uint16_t status;           /* HEAD with ok: the origin's HTTP status */
    const char *type;          /* HEAD: the Content-Type, not NUL-terminated (type_len), or NULL */
    size_t type_len;
    const char *location;      /* HEAD: a POST's 3xx Location, not NUL-terminated (location_len), or NULL */
    size_t location_len;
    uint32_t size;             /* HEAD with ok: the body's size (0: none) */
    const uint8_t *tag;        /* HEAD with ok or igual: the body's SHA-256 (32 B), or NULL */
    const uint8_t *data;       /* DATA */
    size_t len;
    uint32_t offset;
    uint32_t retry_after_ms;   /* HEAD and END with limite or indisponivel, when the cloud says */
    uint16_t error_code;       /* END for an ERROR of the cloud to the FETCH (a defect of the wire): its code */
} devui_conn_fetch_ev_t;

typedef void (*devui_conn_fetch_cb_t)(void *ctx, const devui_conn_fetch_ev_t *e);

typedef struct {
    devui_conn_fetch_cb_t cb;
    void *ctx;
    uint64_t deadline;  /* sent, no FETCH_REPLY yet: when it ends with indisponivel */
    uint64_t last_byte; /* the body: when the last new byte came (or the FETCH_REPLY) */
    uint64_t want_at;   /* the body: when the last FETCH_WANT left */
    uint32_t id;
    uint32_t size;      /* the body's size (FETCH_SIZE) */
    uint32_t next;      /* the next body byte expected */
    uint32_t asked;     /* the OFFSET of the last FETCH_WANT (or 0, the FETCH's credit) */
    bool used;
    bool sent;          /* its FETCH left: its id is the FETCH_ID of the answer */
    bool body;          /* the FETCH_REPLY came with a body to take */
    bool gap;           /* a piece past the next byte came (it was dropped): the next FETCH_WANT goes with REWIND */
    bool want_owed;     /* a FETCH_WANT is owed (the backlog had no room): at the next tick */
} devui_fetch_slot_t;

/* The queue of inserts with no cloud (decision 5 of P82; devui_conn_db_queue). Each record takes, in buf,
 * DEVUI_DB_REC_HDR bytes and its JSON, after a head of DEVUI_DB_QUEUE_HEAD bytes. */
typedef struct {
    uint8_t *buf;         /* the app's room, alive while the queue is on */
    size_t size;
    uint16_t max_records; /* 1 or more */
    bool persist;         /* kept in the storage HAL under DEVUI_STORE_DB_QUEUE_KEY at each change, read back here;
                           * size at most DEVUI_DB_PERSIST_MAX */
    bool test_no_op_id;   /* Test only, the control of T17.3: the queued inserts go with no op_id */
} devui_db_queue_t;
#define DEVUI_DB_REC_HDR (2u + DEVUI_DB_OP_ID_LEN + sizeof(devui_conn_db_cb_t) + sizeof(void *))
/* buf's head: the format's version and the owner's generation the records were made in (u32, OWNER_GEN): a new one
 * empties the queue (decision 8 of P82: the device's records go with a change of owner) */
#define DEVUI_DB_QUEUE_HEAD 5u
/* the largest room of a queue kept in the storage (persist): it shares the NVS of the identity, the owner and the
 * clock floor (16 KB on the ESP32's partition devui), which a full queue must never fill (review of 10/11) */
#ifndef DEVUI_DB_PERSIST_MAX
#define DEVUI_DB_PERSIST_MAX 2048u /* the port of a computer, with a disk, has its own */
#endif

typedef enum {
    DEVUI_CONN_STOPPED = 0,
    DEVUI_CONN_WAIT_RETRY,
    DEVUI_CONN_CONNECTING,
    DEVUI_CONN_WAIT_CHALLENGE,
    DEVUI_CONN_WAIT_HELLO_ACK,
    DEVUI_CONN_READY
} devui_conn_state_t;

/* devui_params_t.notify: what the product of this device declares, and this cloud takes */
#define DEVUI_NOTIFY_CAN_NOTICE 0x01u
#define DEVUI_NOTIFY_CAN_ALERT 0x02u
/* devui_conn_notify's level (NOTIFY_LEVEL) */
#define DEVUI_NOTIFY_LEVEL_NOTICE 0u
#define DEVUI_NOTIFY_LEVEL_ALERT 1u
/* After a 4429 of a NOTIFY: the longest wait the SDK takes from the cloud (the limits of a day start again within it), and
 * the one when it says none */
#define DEVUI_NOTIFY_WAIT_MAX_MS 86400000u
#define DEVUI_NOTIFY_WAIT_MS 60000u

/* Parameters from HELLO_ACK and PARAMS, with the defaults of spec §6.3. */
typedef struct {
    bool owned;
    uint8_t notify; /* NOTIFY_QUOTA of the HELLO_ACK (P96): DEVUI_NOTIFY_CAN_*; 0: this cloud takes no NOTIFY. In the room
                     * of a padding */
    uint16_t ping_interval_s;
    uint16_t pong_timeout_s;
    uint32_t backoff_ceil_ms;
    uint32_t reconnect_window_ms;
    uint32_t uplink_window;
    uint16_t max_tx_frame;
    uint16_t quota_msgs_per_s; /* 0 = no quota */
    uint32_t quota_bytes_per_s;
    uint8_t effective_sessions;
    bool update_advised;
    /* AUDIT_QUOTA of the HELLO_ACK (F3 T2.1, spec §13c): the bucket of business events; 0 and 0 when absent, and then
     * the cloud of this connection takes no AUDIT */
    uint16_t audit_burst;
    uint16_t audit_per_h;
    /* FETCH_QUOTA of the HELLO_ACK (spec §13o.1): the bucket of requests through the cloud; 0 and 0 when absent, and then
     * the cloud of this connection takes no FETCH */
    uint16_t fetch_burst;
    uint16_t fetch_per_min;
} devui_params_t;

/* Pairing events (spec §6.4). */
typedef enum {
    DEVUI_PAIR_EV_CODE = 1, /* a new code: show it (XXXX-XXXX) or hand out its URL */
    DEVUI_PAIR_EV_BUTTON,   /* the portal asks for the button: devui_conn_pair_confirm at each press, within ttl_s */
    /* PAIRED and UNPAIRED compare the HELLO_ACK with the last owner stored (DEVUI_STORE_OWNER_KEY), so a device
     * paired while it was off, or rebooted before the next connection, still hears of it (decision of 14/10). */
    DEVUI_PAIR_EV_PAIRED,   /* a HELLO_ACK says OWNED = 1, and the last one stored said 0; with the build's owner
                             * keys, only when its OWNER_GEN comes with an OWNER_SIG that verifies (F3 T4.6, answer 25
                             * of 26/10: the change of owner through the limbo is signed too) */
    DEVUI_PAIR_EV_UNPAIRED, /* back to the limbo: closed with 4410 (the next attempt comes with the normal backoff,
                             * decision of 15/10), or a HELLO_ACK says OWNED = 0 after 1 */
    /* The active code is registered in the cloud: its PAIR CODE_ACK came on this connection, ready in the limbo,
     * with the same code (spec §6.4, P63; F2, answer 41 of 25/10). A CODE_ACK of another code, with no code or with
     * an owner is ignored, and a cloud that does not send CODE_ACK (before P63) never gives this event. code, url and
     * ttl_s (what it has left) as CODE. At each CODE_ACK (the cloud sends one per CODE it kept, a reconnection's
     * resend too), so an app forgets it when the connection ends or a new code comes. */
    DEVUI_PAIR_EV_ACCEPTED
} devui_pair_ev_kind_t;

typedef struct {
    devui_pair_ev_kind_t kind;
    const char *code; /* CODE, ACCEPTED: 8 characters of Crockford base32, no hyphen, NUL-terminated */
    const char *url;  /* CODE, ACCEPTED: the stored PAIR_BASE_URL + "?c=" + code ("&c=" when the base has a "?"
                       * already); NULL when no base was ever received */
    uint16_t ttl_s;   /* CODE, ACCEPTED: seconds the code has left; BUTTON: the window */
    /* UNPAIRED: the end of the ownership asked to forget the stored network (UNOWN_WIFI, P88, spec §13c.8, B2), and the
     * request was taken (it verified, or the device has no owner keys); only on a device that set FORGET_WIFI in its
     * options, and only on the HELLO_ACK that took it to the limbo. false on a 4410 or a reset */
    bool forget_wifi;
} devui_pair_event_t;

/* A PHONE_EVENT (recursos-1.md §4, P96): kind as it came, one this version does not know too; ref the alarm's id, printable
 * ASCII, "" when none came; at_ms 0 when none; user 8 bytes, or NULL. */
typedef struct {
    uint8_t kind;
    char ref[DEVUI_PHONE_REF_MAX + 1u];
    uint64_t at_ms;
    const uint8_t *user;
} devui_conn_phone_t;

typedef struct {
    void (*state)(void *ctx, devui_conn_state_t st);
    /* user: the USER_PSEUDONYM of the SESSION_OPEN (8 bytes, Q5), NULL when absent or on a close; kind: its
     * SESSION_KIND, DEVUI_SESSION_KIND_BROWSER (also when absent, and on a close) or DEVUI_SESSION_KIND_API (F3 B18) */
    void (*session)(void *ctx, uint16_t session, bool open, uint8_t role, bool reopened, const uint8_t *user,
                    uint8_t kind);
    /* A whole DATA message. flags: TEXT, ACK_REQ, REQUEST. The ACK goes out when this returns. A REQUEST came on the
     * connection numbered conn_seq (read it here): devui_conn_reply takes that number. */
    void (*data)(void *ctx, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len);
    void (*params)(void *ctx, const devui_params_t *p);
    /* ERROR received from the cloud. */
    void (*error)(void *ctx, uint16_t code, uint16_t session, uint32_t id, uint32_t retry_after_ms);
    /* BUNDLE_DONE: 0 accepted, 1 different hash, 2 too large, 3 invalid container, 4 blocked (spec §9, P50), 5 try
     * later: the cloud's store failed, and it asks for the bundle again with a BUNDLE_WANT after its RETRY_AFTER_MS
     * (§13j, P81). */
    void (*bundle_done)(void *ctx, uint8_t result);
    /* The send queue was full and has room again (at most half used): send what was refused (F1 T2.1). */
    void (*tx_ready)(void *ctx);
    /* Pairing (F1 T2.6); the pointers of the event are valid during the call only. */
    void (*pair)(void *ctx, const devui_pair_event_t *e);
    /* The device changed owner (F2 T6.2, spec §13b.1): the generation of the ownership the cloud sent differs from the
     * one stored, by OWNER_CHANGED, or by the HELLO_ACK of a connection after a change made while it was off. The app
     * erases what it keeps of the old owner here. The new generation is stored only after this returns: a device that
     * goes down inside it hears of it again at the next HELLO_ACK. Never for the first generation a HELLO_ACK brings
     * (the first owner, or the first connection of a 1.2), never for the one already stored. From a HELLO_ACK it comes
     * before state(READY); in both cases before any SESSION_OPEN of the new owner. */
    void (*owner_changed)(void *ctx, uint32_t owner_gen);
#ifdef DEVUI_DIRECT
    void (*rtc)(void *ctx, uint16_t session, const uint8_t *tlvs, size_t len); /* an RTC of the cloud (§13p.2) */
#endif
    /* The cloud's time: SERVER_TIME_MS of the CHALLENGE (ms since 1970, UTC), at each connection, right before the
     * HELLO goes. It came over the TLS the device verified, so it is the gateway's (scope §6.5). The port sets its wall
     * clock from it when devui_clock_needs_set says so, and emits DEVUI_EV_CLOCK_SET; never the clock floor (decision
     * of 16/10). NULL: the port keeps no wall clock. */
    void (*server_time)(void *ctx, uint64_t unix_ms);
    /* A trust order (F2 T10.3, spec §13b.6): accepted at once or waiting, refused with its reason, due, confirmed by
     * the destination's HELLO_ACK, or returned (devui_trust_event_t). Logged by the core too. */
    void (*trust_order)(void *ctx, const devui_trust_event_t *e);
    /* The cloud closed the connection with 4409: another device with this identity took its place (a clone, or the
     * same key flashed on two boards), and the SDK waits 10 min before trying again (scope §6.6). It comes after the
     * state(WAIT_RETRY) of that close, so a port that tells DEVUI_EV_OFFLINE there tells it before DEVUI_EV_DUPLICATE
     * (decision 29 of 25/10). Not after a GOAWAY, whose instant wins over the 4409 (P15): no 10 min wait then.
     * NULL: nothing told. */
    void (*replaced)(void *ctx);
    /* The account's preferences (T20.1 of the time zone, spec §13l.2, P83): a PREFS was accepted and one of its three
     * texts differs from the ones kept (the first one too), and they are kept now, in RAM and in the storage (a write
     * that fails is logged; the RAM's hold). Never for a PREFS that repeats them (nor written again: the flash's wear),
     * nor for one refused (4400), nor for the ones read back from the storage at init (devui_conn_get_prefs). With p
     * NULL: the device went to the limbo (unlinked, or an OWNED = 0) and the preferences kept were erased. The pointer
     * is valid during the call only. NULL callback: nothing told. */
    void (*prefs)(void *ctx, const devui_prefs_frame_t *p);
    /* What happened on a phone (P96), only with DEVUI_OPT_PHONE in the options, and with an owner; the pointers are valid
     * during the call only. NULL: nothing told. */
    void (*phone)(void *ctx, const devui_conn_phone_t *p);
    void *ctx;
} devui_conn_events_t;

struct devui_conn_s;
/* The firmware update (P87, spec §13m): the hooks of devui_ota (devui_ota_engine.h), which the connection calls and
 * nothing else of it knows. hello appends the HELLO's OTA TLVs (§13m.1) before its SIGNATURE (with longest, the longest
 * they can be: the init's check of the transcript); false when they do not fit. frame gets each FW_OFFER (reassembled)
 * and each FW_CHUNK the receiver accepted (the window's rule, §13m.4), and a FW_CHUNK with payload NULL when one out of
 * the window closed it (the download ends with the error 15). link: up after the HELLO_ACK (READY), down when the
 * connection closed. tick: at each devui_conn_tick. */
typedef struct {
    bool (*hello)(void *ctx, uint8_t *p, size_t cap, size_t *used, bool longest);
    void (*frame)(void *ctx, struct devui_conn_s *c, uint8_t type, const uint8_t *payload, size_t len);
    void (*link)(void *ctx, struct devui_conn_s *c, bool up);
    void (*tick)(void *ctx, struct devui_conn_s *c, uint64_t now);
    void *ctx;
} devui_conn_fw_t;

/* The binary contract in use on the connection (P95; devui_conn_contract.h). */
struct devui_conn_contract_s;

/* A health value the port could not measure (devui_conn_config_t.heap_min, stack_slack). */
#define DEVUI_HEALTH_UNKNOWN 0xFFFFFFFFu

typedef struct {
    const char *host; /* e.g. "gw.thingface.com", lowercase, as in the SNI */
    const char *sdk_version;
    const char *fw_version;       /* optional */
    const char *platform_version; /* optional */
    const char *chip;
    uint16_t chip_rev;
    /* Where the identity key lives (F3 T5.5, spec §13c.10, P76): a DEVUI_KEY_STORE_* scheme and the DEVUI_KEY_SIG_*
     * signals the port read from the chip at boot, sent in every HELLO's KEY_STORE (but the 1.0 mode's). A scheme of 0
     * (a port that never set it) is sent as DEVUI_KEY_STORE_NVS with no signal: the lowest level the cloud gives a
     * declared key, never a claim the port did not make. */
    uint8_t key_scheme;
    uint8_t key_signals;
    const char *project_key; /* optional */
    /* The account's provisioning token (F3 T5.3, D15; spec §13c.6), optional: sent in every HELLO of a 1.1 or above
     * (PROVISION_TOKEN), so a device in the limbo of an account's fleet enters it with no code. A secret: the SDK never
     * logs it nor stores it; the app keeps the string alive while the SDK runs. Up to DEVUI_PROVISION_TOKEN_MAX bytes. */
    const char *provision_token;
    uint32_t max_rx_frame;
    uint32_t max_rx_msg;
    uint32_t session_window;
    uint32_t max_tx_msg;
    uint8_t max_sessions;
    uint32_t options;
    /* The DVU1 container and its manifest embedded in the firmware (devui_add_bundle); NULL = no UI. The SDK
     * computes both SHA-256 itself at init, so the hash announced never differs from what is embedded (§6.10). With
     * DEVUI_PGM (devui_config.h: the ESP8266) both may be in the flash: the core reads them only through
     * DEVUI_CONST_READ and the HAL's sha256, which must then read the flash too. */
    const uint8_t *bundle;
    size_t bundle_size;
    const uint8_t *manifest;
    size_t manifest_size;
    /* The bundle's signature, DEVUI_BUNDLE_SIG_LEN (72) bytes, that the packer wrote next to the container and the
     * manifest (devui_pack.py --sign-key; F3 T4.2, spec §13c.4): sent in the HELLO's BUNDLE_SIG, as it is, when there
     * are a bundle and a manifest. NULL: no signature. Read only through DEVUI_CONST_READ (in the flash, maybe). */
    const uint8_t *bundle_sig;
    uint32_t boot_id;
    uint8_t reset_reason;
    /* Optional health TLVs of the HELLO (spec §4.1, D21; nothing personal): the smallest free heap since boot (on a
     * P4, the DMA-capable one, scope §17) and the smallest free stack of the SDK's task, in bytes (P17). Read at each
     * HELLO; DEVUI_HEALTH_UNKNOWN, or no callback, leaves the TLV out: what was not measured is absent, never 0
     * (scope §17). */
    uint32_t (*heap_min)(void *ctx);
    uint32_t (*stack_slack)(void *ctx);
    /* The diagnosis of a drop (spec §6.2.1, P61; 21/10), read at each HELLO with heap_ctx. last_drop: why the last
     * connection that reached the HELLO_ACK since boot ended (*reason: a devui_offline_reason_t, 0 when none yet;
     * *code: its close code, 0 none); false, or no callback, leaves LAST_DROP out (a port that does not follow the
     * cause). wifi_rssi: the station's RSSI now, in dBm; false, or no callback, leaves WIFI_RSSI out (no radio of its
     * own, or not associated). */
    bool (*last_drop)(void *ctx, uint8_t *reason, uint16_t *code);
    bool (*wifi_rssi)(void *ctx, int8_t *dbm);
    void *heap_ctx;
    /* The port applies the quota itself, where the app calls it (its sends are asynchronous); the core then does not
     * count them again (F1 T2.2). */
    bool quota_in_port;
    /* With quota_in_port, the port's bucket for what the core sends by itself and counts in the quota: the FW_STATUS
     * of devui_ota (spec §13m.3), one bucket with the app's DATA, so the two together never pass the gateway's quota
     * (4429). true, and spent, when the bucket holds one message of `bytes` now (by the port's clock); false and
     * nothing spent otherwise. Called from devui_conn_fw_status (the SDK's task). NULL: the core's own bucket, apart
     * from the port's (the two may then add up above the quota). */
    bool (*quota_take)(void *ctx, size_t bytes);
    void *quota_ctx;
    /* The number of the last connection of an earlier devui_conn_init of this device (0: none): the numbers go on
     * from it (conn_seq), so a request of a connection before a new init never matches one after it. */
    uint32_t conn_seq_base;
    /* Test only, the control of F1 T1.4: announce 1.0 and ignore PAIR, UNPAIR, OWNER_CHANGED and TRUST_ORDER as
     * unknown types, as a 1.0 device would (P7), logging them, and the OWNER_GEN of the HELLO_ACK; pairing is then
     * refused. */
    bool proto_1_0;
    /* The trust orders (F2 T10.3, spec §13b.6, scope §10.5): the build's three order keys (active, backup,
     * continuity; all zero: none, and no order verifies) and the SHA-256 of the DER of each of the build's roots (1 to
     * 4), against host. order_keys NULL, or a HAL without crypto.verify: no handler (a TRUST_ORDER is logged and
     * dropped, and the HELLO carries no ORDER_SEQ). With it, each connection goes to the endpoint devui_trust gives
     * (the build's host, or an area an order wrote: devui_conn_trust_area). */
    const uint8_t (*order_keys)[65];
    const uint8_t (*root_hashes)[32];
    uint8_t n_root_hashes;
    /* the clock floor, seconds since 1970 (the port keeps it, scope §6.5): an order valid until before it is refused.
     * NULL: 0 */
    int64_t (*clock_floor)(void *ctx);
    void *trust_ctx;
    /* Test only (the port's CONFIG_DEVUI_TEST_HOOKS): the waits, in seconds of operation; 0 = the spec's 7 and 90
     * days (DEVUI_TRUST_WAIT_S, DEVUI_TRUST_CONTINUITY_S) */
    uint32_t order_wait_s;
    uint32_t order_continuity_s;
    /* The cloud's owner keys (F3 T4.6, spec §13c.7, devui_owner.h): 0 to DEVUI_OWNER_KEYS_MAX uncompressed P-256 points
     * of the build. With them, a new OWNER_GEN (by OWNER_CHANGED or by the HELLO_ACK) counts only with an OWNER_SIG
     * that verifies; one without, of an unknown key or that does not verify is ignored and logged (no event, nothing
     * stored, no ERROR). n_owner_keys 0: the F2's rule, unsigned. With them, also the P72 (F3 T4.9, T4.10, spec
     * §13c.8): the HELLO carries OWNER_KEY_SEQ; a HELLO_ACK with OWNED = 0 takes an owned device to the limbo only
     * with an UNOWN_SIG that verifies, and the 4410 is only a notice; OWNER_KEY changes the keys
     * (devui_conn_t.okeys). */
    const uint8_t (*owner_keys)[65];
    uint8_t n_owner_keys;
    /* The vault mode (F3 T8.2, P79, spec §13i; devui_vault.h): the browser sessions trade only DATA with E2E, sealed
     * end to end with the portal's frame. The HELLO announces VAULT (bit 6 of OPTIONS) and leaves bits 2 and 3 out; API
     * and device sessions are refused; DATA without E2E of a browser's session is dropped and logged; the session event
     * (open) comes when its handshake ends, with the effective role, and the close only for a session told open;
     * devui_conn_send to a session not READY is DEVUI_ERR_STATE, a broadcast is one MSG per session READY, and the
     * largest message is max_tx_msg less DEVUI_VAULT_OVERHEAD (26). Needs a build with DEVUI_VAULT and a HAL with x25519
     * and aead: devui_conn_init refuses it otherwise (logged), and also when the PSK and the static key cannot be
     * loaded or drawn (DEVUI_ERR_NO_ENTROPY: the entropy guard). */
    bool vault;
    /* The firmware update (P87, spec §13m): devui_ota's hooks (devui_ota_engine.h); NULL, no OTA: no OTA TLV in the
     * HELLO, and a FW_OFFER or a FW_CHUNK the receiver takes is only logged (the cloud sends them only to a HELLO with
     * FW_CAPS, §13m.6). Not in the 1.0 mode. */
    const devui_conn_fw_t *fw;
} devui_conn_config_t;

typedef struct {
    uint16_t session;
    uint32_t pending; /* bytes consumed by the app, not yet returned in CREDIT */
    uint32_t drop_id; /* a message found too old: its remaining pieces are dropped too (P30) */
    bool dropping;
} devui_credit_t;

typedef struct devui_conn_s {
    devui_hal_t hal;
    devui_conn_config_t cfg;
    devui_conn_events_t ev;
    uint32_t reconnects;
    devui_rx_t rx;
    devui_backoff_t backoff;
    devui_params_t params;
    devui_conn_state_t state;
    uint32_t retry_after_ms; /* from the last ERROR, for the next close; here, as reconnects, in the room of a padding */
    uint64_t deadline; /* WAIT_RETRY: when to connect; handshake states: timeout */
    uint64_t goaway_at; /* 0 = no GOAWAY pending */
    bool closing;       /* close() already called on this connection (until devui_conn_on_closed) */
    uint8_t pubkey[65];
    uint8_t device_id[16];
    char device_id_b32[27];
    uint8_t nonce[32];
    uint8_t conn_id[8];
    bool has_prev;
    uint8_t prev_conn_id[8];
    uint32_t tx_id;
    uint32_t uplink_in_flight;
    /* devui_conn_contract_attach; NULL: no contract, and nothing of it is linked. Here it takes the room of a padding on the
     * 32-bit chips: the structure has the size it had before the contract */
    struct devui_conn_contract_s *contract;
    /* the number of the connection the transport has now, or had last: one more at each devui_conn_on_open, from
     * cfg.conn_seq_base, never 0 (a request id is valid on its own connection only; decision of 16/10) */
    uint32_t conn_seq;
    uint8_t bundle_hash[32];   /* computed at init */
    uint8_t manifest_hash[32];
    bool uploading;            /* a WANT is open */
    uint32_t upload_offset;    /* next byte of the container to send */
    devui_credit_t credit[DEVUI_RX_MAX_SESSIONS];
    uint64_t credit_since; /* when the oldest pending credit started; 0 = none */
    /* the app's sends waiting for uplink credit, in order (F1 T2.1); the id of a DATA is given when it leaves, so a
     * control frame sent meanwhile never takes a higher one first (spec §3.3) */
    uint8_t txq[DEVUI_CONN_TXQ];
    size_t txq_len;
    bool txq_refused; /* a send was refused for the queue: tx_ready when it has room */
    /* what the transport refused with DEVUI_ERR_AGAIN (devui_hal.h; decision of 18/10, item 6), sent again in this
     * order before anything new: the rest of the message at the head of txq, from txq_sent (0: none begun) with its
     * id txq_id, then the control frames kept in ctlq (each: its length, u16, then the frame) */
    size_t txq_sent;
    uint32_t txq_id;
    uint8_t ctlq[DEVUI_CONN_CTLQ];
    size_t ctlq_len;
    devui_quota_t quota;
    /* the calls of other devices waiting for their result (F3 B18 stage 4, spec §13f): a CALL waits in txq as an item of
     * its own, and its slot holds the callback */
    devui_call_slot_t calls[DEVUI_CALL_MAX];
    bool calls_ending; /* calls_end runs: a call made from its callbacks is refused (the transport closed) */
    bool db_ending;    /* db_end runs: a request made from its callbacks is not sent (the transport closed) */
#if DEVUI_FETCH_MAX > 0
    bool fetch_ending;
#endif
    /* the notices to the phones (P96), by NOTIFY_LEVEL: the second of hal.clock before which no other goes, by the
     * cloud's 4429 (0: none), kept across connections, as the cloud counts by device; and the low 16 bits of the ids of
     * the last three on this connection, the newest first (0: none), for a 4429 that arrives after others went. In the
     * room of the paddings the three flags above had apart: the structure did not grow */
    uint32_t notify_until[2];
    uint16_t notify_ids[2][3];
    /* the requests to the database waiting for their DB_REPLY (P82, spec §13k), as the calls; and the queue of inserts
     * (devui_conn_db_queue): its records in the app's room, in order, the head in flight at most (dbq_busy) */
    devui_db_slot_t db[DEVUI_DB_MAX];
#if DEVUI_FETCH_MAX > 0
    /* the requests through the cloud (spec §13o) and the bucket of FETCH_QUOTA, in 1/60,000 of a request, kept across
     * connections as the AUDIT's */
    devui_fetch_slot_t fetch[DEVUI_FETCH_MAX];
    uint64_t fetch_tokens;
    uint64_t fetch_last;
    uint16_t fetch_burst;
    uint16_t fetch_per_min;
#endif
    bool dbq_on;
    bool dbq_busy;
    bool dbq_persist;
    bool dbq_no_op_id;
    uint16_t dbq_max;
    uint16_t dbq_n;
    uint8_t *dbq;
    size_t dbq_size;
    size_t dbq_len;     /* bytes of records after the version byte */
    uint64_t dbq_at;    /* the head goes no sooner than this (a limite's wait); 0: at once */
    uint32_t dbq_gen;   /* the owner's generation the records were made in (decision 8): another one empties it */
    bool dbq_ending;    /* the queue is being emptied (its callbacks run): it takes nothing, nor a new room */
    /* the bucket of business events (F3 T2.1, spec §13c), in 1/3,600,000 of an event, kept across connections: the
     * quota it was filled for (a new one fills it again) and when it was last refilled */
    uint64_t audit_tokens;
    uint64_t audit_last;
    uint16_t audit_burst;
    uint16_t audit_per_h;
    /* the gateway's clock (P30): the smallest (local ms - gateway ms) seen, the closest to the real offset, and the
     * last mark read, which every DATA read after it left after */
    int64_t clock_offset;
    uint32_t clock_mark;
    bool clock_seen;
    /* pairing (spec §6.4, F1 T2.6) */
    uint8_t owner;          /* what the last HELLO_ACK said, kept in the storage across boots: 0 none yet, 1 limbo,
                             * 2 owned */
    uint32_t owner_gen;     /* the last OWNER_GEN seen with an owner, kept in the storage (spec §13b.1); 0 = none:
                             * none seen yet, or erased in the limbo */
    bool owner_unsigned;    /* with the build's owner keys (F3 T4.6, answer 25 of 26/10): the cloud said OWNED = 1 out
                             * of the limbo (or with none stored), but its OWNER_GEN came with no OWNER_SIG that
                             * verifies. The device acts as owned on this connection (no code, no BUTTON), but `owner`
                             * stays where it was, in RAM and in the storage: no PAIRED until a signed generation */
    /* the owner keys an OWNER_KEY brought (F3 T4.10, P72 A1), kept under DEVUI_STORE_OWNER_KEYS_KEY: with okey_seq
     * above 0 they are the ones checked, in place of cfg.owner_keys */
    uint32_t okey_seq;      /* the highest OWNER_KEY sequence accepted; 0 = none (the build's keys) */
    uint8_t n_okeys;        /* 1 or 2: the new key, then the one that signed it */
    uint8_t okeys[2][65];
    bool unown_kept;        /* P72 B: the last HELLO_ACK said OWNED = 0 with no UNOWN_SIG that verifies, and the device
                             * kept its owner: owned for what it does (no code), no session from the cloud meanwhile */
    bool reset_owed;        /* a factory reset the cloud has not confirmed (DEVUI_STORE_RESET_KEY): no READY with the
                             * owner that ended */
    bool reset_limbo;       /* the cloud's last word was OWNED = 0, but not signed (owner keys): reset_owed stays */
    uint32_t reset_gen;     /* the generation of that owner, kept after the cloud confirmed (0: no reset ended one): only
                             * a generation above it is another owner (gen_ended) */
    bool owner_unknown;     /* the cloud told of an owner whose generation the device does not have yet (PAIR RESULT 0,
                             * or owner_unsigned): in DEVUI_STORE_RESET_KEY too, for a reset before it comes */
    bool unpair_sent;       /* the connection is closing right after an UNPAIR: a transport whose close may drop what it
                             * has not sent yet (the ESP8266's) waits for it to leave first */
    bool owner_stored;      /* the last change of owner (owner_set) reached the storage (P88: a limbo not stored
                             * never forgets the network) */
    bool forget_wifi;       /* P88: the HELLO_ACK being read asked to forget the network and the request was taken;
                             * given with the UNPAIRED of that HELLO_ACK only (pair_after_hello_ack) */
    bool pair_active;       /* devui_conn_pair_begin: a code is kept alive while in the limbo */
    char pair_code[9];      /* the current code, NUL-terminated; "" = none */
    uint64_t pair_expires;  /* when it ends: DEVUI_PAIR_TTL_S after it was born */
    bool pair_sent;         /* it went out on this connection */
    bool pair_seen;         /* it went out on some connection: the cloud knows it */
    uint32_t pair_code_id;  /* the id of the last PAIR CODE sent on this connection; 0 = none */
    uint64_t pair_retry_at; /* the CODE got 4429 (more than one a minute, spec §6.4): sent again then; 0 = none */
    bool pair_lined;        /* the active code's contract line went out (F2 T12.9e): not again for it */
    bool pair_line_wait;    /* the line of the CODE sent on this connection waits for its CODE_ACK (or, with a cloud
                             * that sends none, devui_pair_code_trusted's wait): no 4429 came for it */
    uint64_t pair_line_from; /* when that CODE went */
    bool pair_cloud_acks;   /* a CODE_ACK of the active code came in this boot: this cloud sends them (P63) */
    /* the code across a reboot (F2 T12.8): stored with its end in the cloud's time, since now_ms starts again at each
     * boot; the cloud's time is the SERVER_TIME_MS of this boot's last CHALLENGE */
    bool server_known;      /* a CHALLENGE of this boot gave the cloud's time */
    uint64_t server_offset; /* the cloud's ms since 1970 minus now_ms, at that CHALLENGE, modulo 2^64: a hostile
                             * SERVER_TIME_MS never overflows a signed sum (the TTL check of the kept code sorts it out) */
    bool pair_stored;       /* the active code is the one in the storage, with its end */
    bool store_has_code;    /* the storage holds a code (the active one, or an earlier boot's) */
    char kept_code[9];      /* the code an earlier boot stored, until this boot takes it back or drops it; "" = none */
    bool pair_provisional;  /* the active code is kept_code, handed out offline before a CHALLENGE of this boot gave
                             * the cloud's time: that CHALLENGE says whether it stays (pair_server_time) */
    uint64_t kept_end;      /* its end, in the cloud's ms since 1970 */
    bool button_open;       /* a BUTTON came, and its CONFIRM did not go yet */
    uint8_t presses;
    uint64_t button_end;    /* the end of the BUTTON's window */
    uint64_t last_press;    /* 0 = no press yet */
    char pair_base[DEVUI_PAIR_BASE_MAX + 1]; /* PAIR_BASE_URL as stored; "" = none */
    /* the trust orders (F2 T10.3): with a handler (cfg.order_keys), what the device keeps of them */
    bool trust_on;
#if DEVUI_TRUST_ORDERS
    devui_trust_t trust;
    bool trust_quick; /* a due order, or its return, dropped the connection: the next close skips the backoff */
#endif
#if DEVUI_TRUST_ORDERS
    char conn_host[DEVUI_ORDER_HOST_MAX + 1]; /* the endpoint of the current connection (the build's host, or a trust
                                               * area's): its own copy, which an order applied meanwhile never changes */
#else
    /* without the orders' handler the endpoint is the build's for the program's life (cfg.host, which outlives the
     * connection): a pointer, not the copy of 254 B above (the memory's review of 26/11/2026) */
    const char *conn_host;
#endif
#if DEVUI_VAULT
    devui_vault_t vault; /* the vault mode (cfg.vault): its keys, its access list, the state of each session */
#endif
    /* the account's preferences of the last PREFS accepted, or the ones of the storage (P83); has_prefs false: none */
    bool has_prefs;
    devui_prefs_frame_t prefs;
    /* a frame being built, but for a message of the send queue (built there); the HELLO's signed transcript too
     * (send_hello) */
    uint8_t txbuf[DEVUI_CONN_CTLBUF];
} devui_conn_t;

/* base32 of RFC 4648, lowercase, no padding: 16 bytes -> 26 characters + NUL. */
void devui_b32_device_id(const uint8_t id[16], char out[27]);

/* Builds the signed transcript of spec §6.2 into out. Returns its length, or 0 if it does not fit. */
size_t devui_hello_transcript(uint8_t *out, size_t cap, const uint8_t nonce[32], const uint8_t device_id[16],
                              const char *hostname, const uint8_t conn_id[8], const uint8_t *hello_payload,
                              size_t payload_len);

/* The value of the HELLO's KEY_STORE (F3 T5.5, spec §13c.10, P76), the scheme then the signals, as the HELLO carries
 * it: a scheme of 0 (never set by the port) goes as DEVUI_KEY_STORE_NVS with no signal. */
void devui_key_store_value(uint8_t scheme, uint8_t signals, uint8_t out[2]);

/* What the device signs in its UNPAIR (F3 T4.13, P75, §6.4): "devui.1/unpair" with its NUL, then the device_id's 16
 * raw bytes; the SIGNATURE is over its SHA-256. Another context than the HELLO's, so neither signature serves as the
 * other. */
#define DEVUI_UNPAIR_MSG_LEN (sizeof "devui.1/unpair" + 16u)
void devui_unpair_message(uint8_t out[DEVUI_UNPAIR_MSG_LEN], const uint8_t device_id[16]);
/* With the ownership generation kept (OWNER_GEN, §13b.1; P78, F3 T5.4): the same, then the generation as u32 LE. With a
 * factory identity the reset keeps the key and the device_id, and RFC 6979 gives the same signature for the same
 * message: bound to the generation, which changes at every pairing, the signature of one reset never resets the next
 * owner. */
#define DEVUI_UNPAIR_GEN_MSG_LEN (DEVUI_UNPAIR_MSG_LEN + 4u)
void devui_unpair_message_gen(uint8_t out[DEVUI_UNPAIR_GEN_MSG_LEN], const uint8_t device_id[16], uint32_t owner_gen);
/* The signed UNPAIR's payload (devui_conn_unpair): its one TLV, the SIGNATURE (64 B) by crypto's sign over the SHA-256
 * of devui_unpair_message_gen with owner_gen, or of devui_unpair_message when owner_gen is 0 (none kept). Its length,
 * DEVUI_UNPAIR_PAYLOAD_LEN; 0 when the hash or the signature failed. */
#define DEVUI_UNPAIR_PAYLOAD_LEN (3u + 64u)
size_t devui_unpair_payload(const devui_crypto_t *crypto, const uint8_t device_id[16], uint32_t owner_gen,
                            uint8_t out[DEVUI_UNPAIR_PAYLOAD_LEN]);

/* Whether the manifest (spec §13a: canonical JSON) names, in its one container_sha256, the SHA-256 hash32 (F2 T11.2).
 * False when the field is absent, repeated, not 64 hex digits, or another hash. */
bool devui_manifest_names(const uint8_t *manifest, size_t len, const uint8_t hash32[32]);

/* Reads the public key and derives the device_id, and hashes the bundle and the manifest. DEVUI_OK or a HAL error;
 * DEVUI_ERR_MANIFEST (logged) when the manifest does not name the container's SHA-256 (devui_manifest_names): a
 * container or a manifest edited by hand, or the two of different packs. The cloud only sees the hash the SDK computes,
 * so a hash edited in the manifest would otherwise go unnoticed. */
int devui_conn_init(devui_conn_t *c, const devui_hal_t *hal, const devui_conn_config_t *cfg,
                    const devui_conn_events_t *ev);
void devui_conn_deinit(devui_conn_t *c);

/* Schedules the first attempt (scope §6.9). */
void devui_conn_start(devui_conn_t *c, devui_start_reason_t why);

/* The network came (an IP) after attempts that never reached the server: they failed for want of a network, not
 * because of the server, so they leave the count of failures (§6.9) as it was before them, and a wait for the retry
 * starts again as `why` says (U[0, 2 s] for DEVUI_START_WIFI_BACK). `failures_before` is the count the port noted when
 * the network went (devui_conn_failures). Without it a board that waited minutes for its first network (a phone
 * setting up its Wi-Fi) met the network with a backoff of up to 2 minutes, and its first attempt that failed on the new
 * network waited that much. */
void devui_conn_network_back(devui_conn_t *c, devui_start_reason_t why, uint32_t failures_before);
/* The count of consecutive failures now (devui_conn_network_back). */
uint32_t devui_conn_failures(const devui_conn_t *c);
/* Waiting to retry: the next attempt not before `until_ms` (the connection's clock). A port that holds the network for
 * a moment (devui_wifi handing its memory over to the cloud's TLS); any other state, nothing. */
void devui_conn_postpone(devui_conn_t *c, uint64_t until_ms);
/* Closes with 1000 if connected and stops trying. The calls waiting end (devui_conn_call). */
void devui_conn_stop(devui_conn_t *c);
void devui_conn_tick(devui_conn_t *c);

void devui_conn_on_open(devui_conn_t *c);
/* buf: the port's own memory, which it may write to. A request of a schema of format 2 (devui_conn_thing.h) is zeroed there
 * once it was taken, for a parameter may be a password; any other message is only read. */
void devui_conn_on_message(devui_conn_t *c, const uint8_t *buf, size_t len);
/* code: the close code received, or 0 when the transport failed without one. */
void devui_conn_on_closed(devui_conn_t *c, uint16_t code);

/* Whether the core keeps frames the transport refused with DEVUI_ERR_AGAIN (devui_hal.h), to send them again at the
 * next tick: a port that answers DEVUI_ERR_AGAIN feeds devui_conn_on_message no frame while this is true, since each
 * may make the core answer (an ACK, an ERROR) and the answers would only pile up behind the ones kept. Always false on
 * a port that never answers it. */
bool devui_conn_tx_waiting(const devui_conn_t *c);
/* The transport has room again (optional): what is held goes now, in order, and then the send queue, as at the next
 * devui_conn_tick, which a port that answers DEVUI_ERR_AGAIN would otherwise wait for. */
void devui_conn_tx_room(devui_conn_t *c);

/* session 0 = every open session (broadcast). flags: TEXT, STATE; any other is dropped. */
int devui_conn_send(devui_conn_t *c, uint16_t session, uint8_t flags, const uint8_t *data, size_t len);
/* Answer to a REQUEST: same session, the request's id. conn: the conn_seq the request came on. DEVUI_ERR_STALE, with
 * nothing sent, when that connection is not the one up now (it ended, or another one opened): the cloud's ids are per
 * connection, so the id would name another request, or none (decision of 16/10, F1 T3.5). flags: TEXT, and READ_ONLY
 * (P91, spec §3.1), which goes in every piece: the device did nothing for this request, and the cloud keeps no record
 * of it. In the vault mode READ_ONLY is dropped, and the answer goes as any other. */
int devui_conn_reply(devui_conn_t *c, uint32_t conn, uint16_t session, uint32_t request_id, uint8_t flags,
                     const uint8_t *data, size_t len);

/* A business event of the firmware (F3 T2.1, spec §13c, P64): AUDIT with text (len bytes, no NUL needed) and, when not
 * 0, device_ms, the device's own clock in ms since 1970 (the port gives it only when its clock is valid, at or above
 * the floor). The cloud keeps it in the device's events with its own time and who is in session; the device says only
 * what happened. A control frame: no uplink credit, out at once (or after what the transport holds). DEVUI_OK when it
 * went; DEVUI_ERR_INVALID for a text devui_audit_text_ok refuses; DEVUI_ERR_STATE when not ready or in the limbo;
 * DEVUI_ERR_UNSUPPORTED when the HELLO_ACK of this connection brought no AUDIT_QUOTA (a cloud before P64, or one with
 * no AUDIT); DEVUI_ERR_QUEUE_FULL when the transport holds frames (DEVUI_ERR_AGAIN) and the event would not fit behind
 * them in the backlog (DEVUI_CONN_CTLQ): try again later, nothing spent; DEVUI_ERR_QUOTA above the bucket of
 * AUDIT_QUOTA (burst, refilled at the rate per hour, kept across connections), before the cloud's 4429. Nothing is kept
 * for a later connection (D8: at most once). */
int devui_conn_audit(devui_conn_t *c, const char *text, size_t len, uint64_t device_ms);

/* A notice (level DEVUI_NOTIFY_LEVEL_NOTICE) or an alert (_ALERT) for the phones of who allowed it (recursos-1.md §2,
 * P96): NOTIFY with text (len bytes, no NUL needed; 1 to DEVUI_NOTIFY_TEXT_MAX by the AUDIT's rule), kind (what the
 * product names; the new one takes the place of the last of its kind) and, when route_len is not 0, the screen the touch
 * opens (devui_route_app_ok: the '/' first is put here when it is not there). In the vault mode only the kind and the level go: the cloud shows the product's sentence, and
 * text and route, which may be NULL, never leave the device. A frame of its own, out at once and at most once: DEVUI_OK
 * when it went; DEVUI_ERR_INVALID for a level, a text or a route out of the rules; DEVUI_ERR_STATE when not ready or in
 * the limbo; DEVUI_ERR_UNSUPPORTED when the HELLO_ACK of this connection brought no NOTIFY_QUOTA, or a 0 for this level
 * (the product does not declare it); DEVUI_ERR_QUEUE_FULL when the transport has no room now: nothing was kept, try
 * again; DEVUI_ERR_QUOTA before the end of the wait of the cloud's last 4429 to this level. */
int devui_conn_notify(devui_conn_t *c, const char *text, size_t len, uint8_t kind, uint8_t level, const char *route,
                      size_t route_len);

/* The firmware update (P87, spec §13m), for devui_ota (devui_ota_engine.h). devui_conn_fw_status sends a FW_STATUS
 * (the payload of devui_fw_status_payload), which counts as one message in the quota per second (§13m.3), in the bucket
 * of the app's DATA (the core's; with quota_in_port, the port's quota_take when it has one): DEVUI_OK when it went,
 * DEVUI_ERR_STATE when not READY or closing, DEVUI_ERR_QUOTA when the bucket holds none now (nothing spent: the caller
 * skips a baixando and holds the others), DEVUI_ERR_QUEUE_FULL when the transport holds frames and it would not fit
 * behind them. devui_conn_fw_want opens the receiver's window first and then sends the
 * FW_WANT (§13m.4; no quota: a request, as a CREDIT); devui_conn_fw_close closes the window (the download ended). */
int devui_conn_fw_status(devui_conn_t *c, const uint8_t *payload, size_t len);
int devui_conn_fw_want(devui_conn_t *c, uint32_t release, uint32_t offset, uint32_t credit);
void devui_conn_fw_close(devui_conn_t *c);
/* The OTA's channel mode with no new byte for its stall_ms, the connection up (1.23.0): the SDK closes the connection,
 * as a GOAWAY's, and the next one resumes the download from where it stopped (spec §13m.4). Nothing when not READY or
 * already closing; the port tells the close (devui_conn_on_closed), and the reconnection follows the backoff. */
void devui_conn_fw_drop(devui_conn_t *c);

/* The firmware closes a session (F3 B18, decision B9 of 27/10; SESSION_CLOSE goes both ways, spec §5): SESSION_CLOSE
 * on it with REASON = reason (none when 0, and the cloud reads 1000), and the session ends here at once, as when the
 * cloud closes it, but with no session event (the app asked): what of it waits in the send queue, or for the rest of
 * a message in pieces, is dropped (the cloud would refuse it with 4404), its credit owed is forgotten, and its DATA
 * that still comes is 4404. A browser's session, an API call's or a stream of events (SESSION_KIND 2): the cloud tells
 * the caller (spec §13e.1; 4405 is the firmware's refusal, 403 forbidden). A control frame: out at once, or after what
 * the transport holds. DEVUI_OK when it went; DEVUI_ERR_INVALID for session 0 (DEVUI_SESSION_CONN), one above
 * DEVUI_SESSION_CLOUD_MAX, or a reason not 0 outside 1000..4999; DEVUI_ERR_STATE when not ready or closing;
 * DEVUI_ERR_NOT_OPEN when the session is not open on this connection (already closed, or of an earlier one);
 * DEVUI_ERR_QUEUE_FULL when the transport holds frames and the close would not fit behind them (DEVUI_CONN_CTLQ): the
 * session stays open, try again. */
#ifdef DEVUI_DIRECT
/* An RTC to the cloud for a session (§13p.2): tlvs, up to DEVUI_RTC_PAYLOAD_MAX, in as many pieces as it takes. DEVUI_OK, or
 * DEVUI_ERR_STATE when not ready or with the session closed. */
int devui_conn_rtc(devui_conn_t *c, uint16_t session, const uint8_t *tlvs, size_t len);
#endif
int devui_conn_session_close(devui_conn_t *c, uint16_t session, uint16_t reason);

/* A call of another device by the alias of a link its owner made (F3 B18 stage 4, decision D6 of 27/10; spec §13f,
 * P73): a CALL with alias (alias_len bytes, no NUL needed), data (len bytes, opaque) and timeout_ms (0 or above 10,000:
 * 10,000, the most), and cb with what came, once, from the core (devui_conn_on_message, devui_conn_tick or
 * devui_conn_on_closed): the callee's answer (DEVUI_CALL_RESULT_OK), a refusal of the cloud (the other CALL_RESULTs),
 * no_reply when no CALL_REPLY came in timeout_ms + DEVUI_CALL_GRACE_MS or the connection ended after the CALL
 * left (the callee may have acted), DEVUI_CALL_STATUS_NOT_SENT when it ended before. The CALL waits in the send
 * queue behind the messages queued before it, in order, but takes no uplink credit (the cloud's 4 calls in flight
 * bound it) and goes in pieces of MAX_TX_FRAME with nothing between them (§13f.1). At most once (D8): the SDK never
 * sends it again. DEVUI_OK when taken; DEVUI_ERR_INVALID for an alias that is not 1 to 32 of a-z, 0-9 and '-', or a
 * NULL data with len; DEVUI_ERR_TOO_LARGE above DEVUI_CALL_DATA_MAX or above what the send queue holds
 * (DEVUI_CONN_TXQ); DEVUI_ERR_STATE when not ready; DEVUI_ERR_CALLS with DEVUI_CALL_MAX waiting; DEVUI_ERR_QUEUE_FULL
 * when the queue has no room now (tx_ready when it has); DEVUI_ERR_QUOTA above the plan's quota (a CALL counts as a
 * message of len bytes). Nothing of it is kept for a later connection. cb may call this again. */
int devui_conn_call(devui_conn_t *c, const char *alias, size_t alias_len, const uint8_t *data, size_t len,
                    uint32_t timeout_ms, devui_conn_call_cb_t cb, void *ctx);

/* The JSON of a request (§13k.4) from its parts (devui_db_req_t), into out (cap bytes, no NUL written); out NULL only
 * measures. Its length (1 to DEVUI_DB_QUERY_MAX); DEVUI_ERR_INVALID for a scope that is not DEVUI_DB_DEVICE nor
 * DEVUI_DB_ACCOUNT, an op that is not [a-z_]{1,16}, a table that is not [a-z][a-z0-9_]{0,31}, an id that is not 24 hex
 * digits, a key that is not "record" nor "set" (or one without its value, or a value without its key), a value or a
 * more that is not a '{' to a '}' (blanks around them aside); DEVUI_ERR_TOO_LARGE above DEVUI_DB_QUERY_MAX or cap. Pure. */
int devui_db_compose(char *out, size_t cap, const devui_db_req_t *q);

/* A request to the simple database of the owner account (P82, spec §13k): a DB with the JSON of q (devui_db_compose),
 * and cb with what came, once, from the core (devui_conn_on_message, devui_conn_tick, devui_conn_on_closed or
 * devui_conn_db_queue): the DB_REPLY (its DB_RESULT, DB_ANSWER and RETRY_AFTER_MS), indisponivel when no DB_REPLY came
 * in DEVUI_DB_WAIT_MS or the connection ended before it (the cloud may have done it: the reconnection never brings the
 * answer, §13k.1), DEVUI_DB_STATUS_ERROR for an ERROR of the cloud to the DB. The DB waits in the send queue behind
 * what was queued before it, takes no uplink credit (§13k.1) and goes in pieces of MAX_TX_FRAME. At most once, but for
 * the queue's inserts. With no cloud (decision 5 of P82), the request is refused at once (DEVUI_ERR_STATE), but an insert
 * with the queue on (devui_conn_db_queue): it goes into the queue, with an op_id, and is sent, in order, one at a time,
 * when the connection is ready (at once when it is), again after limite or indisponivel, until another answer comes
 * (only then cb, with queued). The local mode (P77, §13g) is no cloud: the same. DEVUI_OK when taken; DEVUI_ERR_INVALID
 * or DEVUI_ERR_TOO_LARGE as devui_db_compose (TOO_LARGE also above what the send queue holds, DEVUI_CONN_TXQ, or, for
 * a queued insert, above DEVUI_DB_QUERY_MAX with its op_id); DEVUI_ERR_STATE not ready (or ending, inside a callback of
 * the drop); DEVUI_ERR_DB_SLOTS with DEVUI_DB_MAX waiting (the queue's head counts); DEVUI_ERR_QUEUE_FULL when the send
 * queue has no room now (tx_ready when it has), or the queue has max_records or no room for this one (nothing dropped:
 * the oldest records stay); DEVUI_ERR_NO_ENTROPY when the guarded RNG (crypto.random) gives no op_id; DEVUI_ERR when
 * the storage did not keep a queued insert (persist). An object of the app (value, more) must be one JSON object and
 * nothing after it, and more must not name op, table, scope, id, record, set nor op_id. cb may call this again. */
int devui_conn_db(devui_conn_t *c, const devui_db_req_t *q, devui_conn_db_cb_t cb, void *ctx);
/* Nothing to the cloud: cb once with indisponivel after ms, or when the connection ends, in one of the DEVUI_DB_MAX places
 * of the requests. For a sequence of them that must wait before the next one (devui_alarms.h), with no clock of its own.
 * DEVUI_OK, DEVUI_ERR_STATE or DEVUI_ERR_DB_SLOTS, as devui_conn_db. */
int devui_conn_db_wait(devui_conn_t *c, uint32_t ms, devui_conn_db_cb_t cb, void *ctx);

/* A request through the cloud (spec §13o): a FETCH, and cb with what comes, from the core (devui_conn_on_message,
 * devui_conn_tick, devui_conn_on_closed): HEAD when the FETCH_REPLY came, then DATA with the body in order, then END,
 * exactly once (END alone when there was no FETCH_REPLY: indisponivel when none came in DEVUI_FETCH_REPLY_WAIT_MS, when
 * the body stopped for DEVUI_FETCH_GIVEUP_MS or when the connection ended; an ERROR of the cloud to the FETCH with its
 * code). The body comes by the credit the core gives (DEVUI_FETCH_WINDOW_FRAMES frames), renewed at its half; with no
 * new byte for DEVUI_FETCH_REPEAT_MS, the FETCH_WANT goes again with no REWIND. The FETCH waits in the send queue,
 * takes no uplink credit and goes in pieces of MAX_TX_FRAME. Only to a cloud that announced FETCH_QUOTA. DEVUI_OK when
 * taken; DEVUI_ERR_INVALID for a URL not https:// or out of size, a method other than GET and POST, a body in a GET
 * or out of size, a tag that is not 32 B, a header out of its form or more than 4; DEVUI_ERR_TOO_LARGE above what the
 * send queue holds; DEVUI_ERR_STATE not ready, or in the limbo; DEVUI_ERR_UNSUPPORTED with no FETCH_QUOTA;
 * DEVUI_ERR_FETCH_SLOTS with DEVUI_FETCH_MAX in flight; DEVUI_ERR_FETCH_BUCKET with the bucket empty;
 * DEVUI_ERR_QUEUE_FULL when the send queue has no room now. cb may call this again (after END). */
int devui_conn_fetch(devui_conn_t *c, const devui_conn_fetch_req_t *q, devui_conn_fetch_cb_t cb, void *ctx);

/* The queue of inserts with no cloud (decision 5 of P82), on with q (copied; q->buf is the app's, alive while it is on)
 * or off with NULL. With persist (a room of at most DEVUI_DB_PERSIST_MAX), the records an earlier boot kept under
 * DEVUI_STORE_DB_QUEUE_KEY come back, with no callback, and each change is written there; an insert the storage does
 * not keep is refused (DEVUI_ERR). A copy is never dropped by a smaller queue: more records than max_records all stay
 * (new inserts refused until it is below), a record the send queue could never take is dropped with a log, and a copy
 * the room cannot hold makes this DEVUI_ERR_TOO_LARGE (logged with the room's size; the copy as it is, the queue off).
 * A copy of another owner's generation is dropped (decision 8), and so is the queue when the generation changes while
 * it is on: each record's callback with proibido, nothing sent. Off (NULL): the records waiting end with indisponivel,
 * in order, and the stored copy is emptied, in one write; the head in flight keeps its slot, and its answer still
 * comes. Called again while on, it goes off first. DEVUI_OK; DEVUI_ERR_INVALID for a buf NULL, a size below
 * DEVUI_DB_QUEUE_HEAD + DEVUI_DB_REC_HDR + 3, max_records 0, or persist with a size above DEVUI_DB_PERSIST_MAX;
 * DEVUI_ERR_STATE from a callback of the queue being emptied; DEVUI_ERR_TOO_LARGE as above. */
int devui_conn_db_queue(devui_conn_t *c, const devui_db_queue_t *q);
/* The queue lets go of the app's room as a restart would: off, with no callback for its records (an answer of the head
 * in flight is dropped) and the stored copy as it is, for the next devui_conn_db_queue with persist. For the port's
 * stop, which frees the room (and the contexts of the records' callbacks: they never come). */
void devui_conn_db_queue_release(devui_conn_t *c);

/* A pairing code (spec §6.4): 40 bits of the HAL's RNG, under its entropy guard, written as 8 characters of Crockford
 * base32 in upper case, no hyphen. DEVUI_OK, or the RNG's error (DEVUI_ERR_NO_ENTROPY): then out is "". */
int devui_pair_code(const devui_crypto_t *crypto, char out[9]);
/* Whether a code sent to the cloud is taken as one the cloud keeps (F2, answers 47 to 49 of 25/10): its PAIR CODE_ACK
 * on this connection (acked; spec §6.4, P63); or, while no CODE_ACK came in this boot (cloud_acks false: a cloud before
 * P63, which never sends one), DEVUI_PAIR_NO_ACK_WAIT_MS since its CODE with no 4429 (since_ms, the caller drops the
 * wait at a 4429). Once a CODE_ACK came, this cloud sends them, and a code it does not confirm (one it did not keep:
 * the same code on another device, no database) is never taken. The core's contract line goes by it, and so may an
 * app that hands the code out (the LED example's BLE characteristic and Improv URL). Pure. */
bool devui_pair_code_trusted(bool acked, bool cloud_acks, uint64_t since_ms);
/* The pairing code's contract line on the serial (F2 T12.9e): "pair code XXXX-XXXX ttl=NNN", the code with the hyphen
 * of the display and the seconds it has left in decimal. The core writes it to the log (DEVUI_LOG_INFO) only for a code
 * that is valid in the cloud (decision of 23/10), once per code, after its PAIR CODE went on a connection ready in the
 * limbo, by devui_pair_code_trusted (F2, answer 47 of 25/10): at once with the cloud's CODE_ACK of that code; with a
 * cloud that sent no CODE_ACK in this boot, DEVUI_PAIR_NO_ACK_WAIT_MS after the CODE when no 4429 came for it on that
 * connection. A code born offline has no line until it goes; after a 4429 the line waits for the resend. The CODE_ACK
 * also gives DEVUI_PAIR_EV_ACCEPTED (at each one), and DEVUI_PAIR_EV_CODE comes at once, for every code. A port
 * that prints the log with the tag "devui" gives "devui: pair code XXXX-XXXX ttl=NNN"; the Arduino shell, whose log
 * stops at WARN, takes that line from its port's log and prints the same text. The portal reads it from the USB (Web
 * Serial) with `pair code ([0-9A-Z]{4})-([0-9A-Z]{4}) ttl=(\d+)`: changing it breaks the boards already sold. The
 * length, or 0 and "" when code is NULL or not 8 characters of Crockford base32: no line without a code. */
#define DEVUI_PAIR_LINE_MAX 30u /* "pair code XXXX-XXXX ttl=65535" and the NUL */
size_t devui_pair_line(char out[DEVUI_PAIR_LINE_MAX], const char *code, uint16_t ttl_s);
/* The identity's contract line on the serial (the hub's proposal of 24/11/2026, recording through the portal, T48.2):
 * "identity <device_id> pk=<public key>", the device_id of 26 characters of base32 in lower case and the P-256 public
 * key of 65 bytes (uncompressed, 04 first) in 130 hex digits in lower case. The core writes it to the log
 * (DEVUI_LOG_INFO) at each start of the SDK, in devui_conn_init, after the key is read; it is no secret (the public key and its id).
 * With a project_key in the firmware, " product=" follows, and 16 hex digits: the first 8 bytes of its SHA-256 (1.28.0:
 * the CLI refuses the board of another product). Only at the end, so a reader of before finds what it looks for. A port
 * that prints the log with the tag "devui" gives "devui: identity ..."; the Arduino shell prints it like the pairing
 * code's line. The portal reads it from the USB before it writes a board (whose board it is) and after the factory wrote
 * one (the pre-registration) with `identity ([a-z2-7]{26}) pk=([0-9a-f]{130})`: changing it breaks the boards already
 * sold. The length, or 0 and "" with an id that is not 26 characters of base32 or a key that does not start with 04. */
#define DEVUI_IDENTITY_LINE_MAX 195u /* "identity " 9 + 26 + " pk=" 4 + 130 + " product=" 9 + 16 and the NUL */
size_t devui_identity_line(char out[DEVUI_IDENTITY_LINE_MAX], const char *device_id_b32, const uint8_t pubkey[65],
                           const uint8_t product[8]); /* NULL: no project_key, no " product=" */
/* A new code, with the DEVUI_PAIR_EV_CODE event, sent in PAIR CODE once the connection is ready in the limbo, and then
 * kept alive: renewed 10 s before it ends, sent again on a reconnection, and sent again after RETRY_AFTER_MS when the
 * cloud refuses it with 4429 (more than one CODE a minute). Offline it is born at once, so the app can show it (and its
 * URL) before the connection is up. The code is stored with its end in the cloud's time: after a reboot, the code of
 * the earlier boot comes back instead of a new one (the event with what it has left) when a CHALLENGE of this boot
 * says it has more than DEVUI_PAIR_RESEND_MIN_MS left, as for a reconnection (F2 T12.8). Asked offline before any
 * CHALLENGE of this boot, the earlier boot's code is handed out at once (the event with DEVUI_PAIR_TTL_S, the most it
 * can have), and the CHALLENGE keeps it (the event again, with what it has left) or, with 60 s or less left, puts a new
 * code in its place (F2 ble-pos: a link handed out offline still pairs). DEVUI_ERR_OWNED when the last HELLO_ACK (stored, so also
 * one of an earlier boot) said the device has an owner; DEVUI_ERR_STATE in the 1.0 mode; or the RNG's error. */
int devui_conn_pair_begin(devui_conn_t *c);
/* One press of the button while a BUTTON is open: the presses so far (>= 1), or DEVUI_ERR_STATE without one. */
int devui_conn_pair_confirm(devui_conn_t *c);
/* The factory reset's part of the connection (spec §6.4): UNPAIR when ready, signed with the identity key (its
 * SIGNATURE over devui_unpair_message_gen's SHA-256 with the generation kept, P78, or devui_unpair_message's with
 * none; F3 T4.13, P75; if signing fails, logged, the UNPAIR goes without it),
 * then the close with 1000, and no more attempts; the account's preferences leave the RAM (P83). DEVUI_OK when UNPAIR
 * went out; DEVUI_ERR_STATE when not ready
 * (nothing was sent). The caller erases the data only after this returns (devui_reset_begin says the order). */
int devui_conn_unpair(devui_conn_t *c);
/* The factory reset erases every key of the SDK's storage (the window, the pairing base, the owner and its generation;
 * the identity key, the port's to keep, only when devui_reset_begin says so) except the ones this says to keep: the
 * clock floor, so a reset device still refuses a certificate that ended before it (decision of 14/10), what it keeps
 * of the trust orders (DEVUI_STORE_TRUST_PREFIX), so a reset neither undoes the sequence (an old order would apply
 * again) nor moves the device back to an endpoint an order left (F2 T10.3), and the reset the cloud has not confirmed
 * (DEVUI_STORE_RESET_KEY). */
bool devui_reset_keeps_key(const char *key);
/* The factory reset keeps the identity key (so the device_id, and the maker's pre-registration of it, last the board's
 * life), and works with no internet: the cloud, which still has the old owner, is told at the next connection, by an
 * UNPAIR signed with the generation that ended, sent in place of READY at each connection until a HELLO_ACK says there
 * is no owner (or another one, of a later generation: the cloud's only rise). Meanwhile the HELLO announces no session.
 * After it too, a HELLO_ACK that brings back a generation up to that one gets the UNPAIR again. The port's order, with
 * its storage:
 *   1. devui_reset_begin: decides and writes DEVUI_STORE_RESET_KEY, before anything else;
 *   2. devui_conn_unpair, when the SDK runs (online, the cloud hears it now);
 *   3. erases every key but devui_reset_keeps_key's and its own (the identity key too, with DEVUI_RESET_NEW_KEY);
 *   4. devui_reset_end.
 * At each start, before it reads the key, devui_reset_unfinished: other than DEVUI_RESET_NONE, a power cut left 3
 * undone, and the port does 3 and 4 again with what it answers. A port asked for the reset inside a callback of the
 * core does 1 there and all of it again once the callback returned: the generation is then the one stored by then. */
typedef enum {
    DEVUI_RESET_NONE = 0,    /* devui_reset_unfinished: no reset in the middle */
    DEVUI_RESET_CLEAN = 1,   /* no owner to tell the cloud of: the key stays */
    DEVUI_RESET_OWED = 2,    /* the key stays, and signs the notice at the next connection */
    DEVUI_RESET_NEW_KEY = 3, /* the key goes too: another product's firmware, or an owner the notice cannot name */
} devui_reset_t;
/* how, bits: */
#define DEVUI_RESET_PRODUCT 0x01u  /* another product's firmware (P89): a new key once no owner is left to tell */
#define DEVUI_RESET_UNKNOWN 0x02u  /* devui_conn_t.owner_unknown: what the storage may not have kept */
#define DEVUI_RESET_FIXED_ID 0x04u /* a factory identity: DEVUI_RESET_NEW_KEY does not change it, so the ownerships that
                                    * ended are still this device_id's */
devui_reset_t devui_reset_begin(const devui_storage_t *st, uint8_t how);
devui_reset_t devui_reset_unfinished(const devui_storage_t *st);
int devui_reset_end(const devui_storage_t *st);

#if DEVUI_VAULT
/* The vault mode (cfg.vault; F3 T8.2, P79). The PSK's text for the user (§4: 55 characters of Crockford base32 in 11
 * groups of 5, with the check), to show on a screen (with its QR), print on a label or write on the serial; never sent
 * to the cloud. DEVUI_OK; DEVUI_ERR_STATE when the vault mode is off. */
int devui_conn_vault_psk_text(const devui_conn_t *c, char out[DEVUI_VAULT_PSK_TEXT]);
/* Erases the access list and, with new_psk, draws a new PSK and a new static key (a product with a screen, after a
 * physical reset). Every session of the vault goes back to NONE (the app is told the close of each it saw open): each
 * tab does its handshake again. DEVUI_OK; DEVUI_ERR_STATE when off; the RNG's error (DEVUI_ERR_NO_ENTROPY), or DEVUI_ERR,
 * with new_psk (the old keys then stay). */
int devui_conn_vault_reset(devui_conn_t *c, bool new_psk);
/* The access list takes new keys (open, the default at each init) or not (§5): closed, a key not on it gets ALERT 2.
 * DEVUI_OK; DEVUI_ERR_STATE when off. */
int devui_conn_vault_enroll(devui_conn_t *c, bool open);
#endif

/* The account's preferences (T20.1 of the time zone, spec §13l, P83): the last PREFS accepted, or the ones the storage
 * had at init. True with out filled; false when the device has none (never received, or erased by the factory reset). */
bool devui_conn_get_prefs(const devui_conn_t *c, devui_prefs_frame_t *out);
/* A PREFS's payload, as the cloud's would be handled once the receiver let it through (on_control), and the path of a
 * port's test hook with no cloud: the whole check (devui_prefs_parse), then kept and told (devui_conn_events_t.prefs)
 * when it differs from the ones kept. DEVUI_OK taken or the same; DEVUI_ERR_INVALID refused, nothing changed. The limbo's
 * refusal is the frame's (on_control), not this one's. */
int devui_conn_prefs_take(devui_conn_t *c, const uint8_t *payload, size_t len);

/* The trust area of the current connection (DEVUI_TRUST_BUILD, or DEVUI_TRUST_AREA_A or _B, whose roots the port
 * reads from DEVUI_STORE_TRUST_ROOTS_A or _B), for the port's TLS; DEVUI_TRUST_BUILD without a handler. */
uint8_t devui_conn_trust_area(const devui_conn_t *c);
/* An order that came by a local path (serial, Improv, the maker's OTA; scope §10.5), handled as the cloud's TRUST_ORDER
 * (the event included). DEVUI_ERR_STATE without a handler; else the reason (DEVUI_ORDER_OK when accepted). */
int devui_conn_trust_order(devui_conn_t *c, const uint8_t *obj, size_t len);

/* The clock floor (scope §6.5, Q24 answered on 14/10): the latest time the device can vouch for, in seconds since 1970.
 * It starts at the firmware's build date and rises only with the notBefore of a verified gateway leaf, capped by the
 * notAfter of the intermediate that signed it, and only when that notBefore is at most DEVUI_FLOOR_MAX_RISE_S above
 * the current floor: a leaf further ahead (a wrong clock where it was signed) is still accepted, but does not move the
 * floor, so it cannot take the device past every legitimate leaf. */
#define DEVUI_FLOOR_MAX_RISE_S 34300800 /* 397 days, the longest validity of a public leaf */
/* The floor after a verified chain: floor itself when this leaf does not raise it. int_not_after is 0 when unknown. */
int64_t devui_floor_next(int64_t floor, int64_t not_before, int64_t int_not_after);
/* A verified leaf whose validity ended before the floor is refused (scope §6.5). The floor only, never the system
 * clock: SNTP sets that one without authentication, and a clock years ahead must not refuse every legitimate leaf. */
bool devui_leaf_expired(int64_t not_after, int64_t floor);
/* The wall clock against the floor (scope §6.5, DEVUI_EV_CLOCK_SET, decision of 16/10): a clock below the floor is
 * invalid (a board starts in 1970, and the floor is the latest time the device can vouch for), and the server's time
 * of the CHALLENGE sets it; one at or above the floor is left alone (the app's SNTP, or an earlier CHALLENGE, set it).
 * A server time below the floor sets nothing: it would leave the clock invalid all the same. Nor does one above the
 * floor + DEVUI_FLOOR_MAX_RISE_S, the cap the floor itself has (decision of 16/10, afternoon): a gateway whose clock is
 * years ahead does not take the device's clock there (the port logs a warning instead). Seconds since 1970, and the
 * server's in ms. The clock never moves the floor: only a verified leaf does (devui_floor_next). */
bool devui_clock_needs_set(int64_t now_s, int64_t floor_s, uint64_t server_ms);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_CONN_H */

/* The binary contract of the screen and the history (contrato-1.md, P95), the board's end.
 *
 * `devui contract gen` writes, from the contract's JSON, a header with the state's struct and a const devui_contract_t:
 * the table of the fields and the static memory the engine works in. The firmware fills the struct and calls publish();
 * this engine decides what goes out and when. Nothing here allocates memory. */
#ifndef DEVUI_CONTRACT_H
#define DEVUI_CONTRACT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui/devui_config.h" /* DEVUI_CONST_READ */

#ifdef __cplusplus
extern "C" {
#endif

/* The generated header checks this against the one it was written for. */
#define DEVUI_CONTRACT_ABI 1
/* This SDK has the history (§3.2, §5): a generated header with history does not compile without it. */
#ifndef DEVUI_HAS_HISTORY
#define DEVUI_HAS_HISTORY 1
#endif

/* Wire types (contrato-1.md §1.1) and the C type of each in the state's struct. */
#define DEVUI_CT_BOOL 0u      /* bool */
#define DEVUI_CT_ENUM 1u      /* uint8_t: the position in `values`, as the generated constants; past the end goes as 0 */
#define DEVUI_CT_INT8 2u      /* int8_t */
#define DEVUI_CT_UINT8 3u     /* uint8_t */
#define DEVUI_CT_INT16 4u     /* int16_t */
#define DEVUI_CT_UINT16 5u    /* uint16_t */
#define DEVUI_CT_INT32 6u     /* int32_t */
#define DEVUI_CT_UINT32 7u    /* uint32_t */
#define DEVUI_CT_FLOAT 8u     /* float; NAN is null */
#define DEVUI_CT_DECIMAL 9u   /* float; NAN is null */
#define DEVUI_CT_DECIMAL32 10u /* double; NAN is null */
#define DEVUI_CT_IPV4 11u     /* uint8_t[4], in the written order */
#define DEVUI_CT_TEXT 12u     /* char[max + 1], NUL terminated, or full with no NUL */
#define DEVUI_CT_BYTES 13u    /* struct { uint16_t len; uint8_t data[max]; } */
#define DEVUI_CT_COUNTDOWN 14u /* uint16_t: seconds left */
#define DEVUI_CT_COUNTUP 15u  /* uint32_t: seconds gone by */

#define DEVUI_CF_SCREEN 0x01u
#define DEVUI_CF_HISTORY 0x02u
#define DEVUI_CF_URGENT 0x04u
#define DEVUI_CF_NULL 0x08u /* a decimal that may be null */

typedef struct {
    uint32_t offset;    /* in the state's struct; of a LIST (devui_schema.h), where all of it begins: with `max`, its quantity */
    uint32_t tolerance; /* in wire units; for FLOAT, the bits of the float */
    uint32_t scale;     /* DECIMAL, DECIMAL32; in a LIST, its bytes in that struct; 1 in the others */
    uint16_t max;       /* TEXT, BYTES; in an ENUM, how many values it has; 0 in the others */
    uint8_t type;       /* DEVUI_CT_* */
    uint8_t flags;      /* DEVUI_CF_* */
} devui_contract_field_t;

/* The rates of §1.2, in ms; 0: there is none (idle off, no history, no packet limit of that kind). */
typedef struct {
    uint32_t screen_every, screen_alive, screen_whole, screen_idle;
    uint32_t history_every, send_time, send_samples, send_bytes;
    uint8_t history_live;
} devui_contract_rates_t;

/* All of it const (flash; PROGMEM on the ESP8266 only for `fields`, read through DEVUI_CONTRACT_READ), but the two
 * memories, which are static arrays of the generated header. */
typedef struct {
    const char *name;        /* 1 to 32 bytes (§1); in CONTRACT_ID, where the cloud finds the product's contract by it */
    const devui_contract_field_t *fields;
    uint16_t field_count;
    uint16_t version;
    uint8_t hash[32];
    devui_contract_rates_t rates;
    uint32_t state_size;     /* sizeof the state's struct */
    uint16_t sample_max;     /* a sample at its longest (§1.3); 0 without history */
    bool sample_variable;    /* it has TEXT or BYTES */
    bool history_only;       /* some field goes only to the history (§3) */
    bool history_app;        /* buffer "app" */
    void *work;              /* the screen's memory: DEVUI_CONTRACT_WORK(...) bytes, aligned to 4 */
    uint32_t work_size;
    void *history;           /* the samples' memory, `buffer` bytes; NULL without history or with buffer "app" */
    uint32_t history_size;
} devui_contract_t;

/* Bytes of `work` for a contract whose screen fields take `screen` bytes at their longest, sample `sample` bytes and
 * `count` fields: the state as last published and as last sent, a bit per field and, with buffer "app", the record of
 * the last sample. A COUNTDOWN takes 2 bytes more in each state than on the wire. */
#define DEVUI_CONTRACT_WORK(screen, sample, count) (2u * (screen) + (sample) + ((count) + 7u) / 8u + 4u * (count) + 32u)

/* ---- The engine ----------------------------------------------------------------------------------------------------
 *
 * A pure state machine: no I/O, no memory of its own but the caller's engine and the contract's two arrays, no clock
 * (every `now` is the port's monotonic clock in ms, which never goes back). The port, in one loop of its own task:
 *
 *   publish()  from any task: copies the state, and takes a sample when it is the time
 *   next()     builds at most one message in the port's buffer; the port hands it over and says what became of it
 *   sent()     only then does the engine take it as sent
 *
 * THE LOCK. The engine has none. Every call that takes a non-const engine needs the port's lock around it, and each is
 * short: nothing in here waits. Between next() (or give()) and its sent() the lock may be released, to put the message
 * in the send queue: publish(), flush(), ack(), owner() and offline() may come in between, from any task, and sent()
 * then takes only what is still true. next(), give() and sent() themselves come from one place at a time: a next()
 * before the sent() of the last message takes that one as not sent.
 *
 * publish() may only be called where the lock may be taken: never from an interrupt.
 *
 * RAM: the engine only exists for who uses a contract. A port keeps it static in the same file as its publish(), so the
 * linker drops both from a firmware that has no contract. */

/* Who a message is for, a bit each. */
#define DEVUI_CONTRACT_CLOUD 0x01u /* the connection to the cloud, and every page behind it */
#define DEVUI_CONTRACT_LOCAL 0x02u /* the pages the board itself serves (the local mode) */

/* The marks of a message, its first byte (§3), and the one byte that asks for the whole state. */
#define DEVUI_CONTRACT_MARKS 0xD0u
#define DEVUI_CONTRACT_M_SCREEN 0x01u /* in a block: restart */
#define DEVUI_CONTRACT_M_SAMPLE 0x02u
#define DEVUI_CONTRACT_M_WHOLE 0x04u /* in a block: confirm now */
#define DEVUI_CONTRACT_M_BLOCK 0x08u
#define DEVUI_CONTRACT_WANT 0xDFu

/* CONTRACT_RESULT and the results of HISTORY_ACK (§4, §5). */
#define DEVUI_CONTRACT_OK 0u
#define DEVUI_CONTRACT_UNKNOWN 1u
#define DEVUI_CONTRACT_OFF 2u
#define DEVUI_CONTRACT_NO_PRODUCT 3u
#define DEVUI_CONTRACT_MISMATCH 4u
#define DEVUI_HISTORY_STORED 0u
#define DEVUI_HISTORY_RETRY 1u
#define DEVUI_HISTORY_QUOTA 2u
#define DEVUI_HISTORY_OWNER 3u
#define DEVUI_HISTORY_REFUSED 4u

typedef enum {
    DEVUI_CONTRACT_MODE_OFFLINE = 0,
    DEVUI_CONTRACT_MODE_DATA,   /* the screen in DATA frames; the samples wait */
    DEVUI_CONTRACT_MODE_SCREEN, /* PUBLISH with the screen only; the samples wait */
    DEVUI_CONTRACT_MODE_ALL     /* PUBLISH with the screen and the history */
} devui_contract_mode_t;

typedef enum {
    DEVUI_CONTRACT_FRAME_DATA = 0, /* a DATA frame up with no TEXT; to every page session */
    DEVUI_CONTRACT_FRAME_PUBLISH,
    DEVUI_CONTRACT_FRAME_CONTRACT /* the payload is the TLVs of CONTRACT up, ready */
} devui_contract_frame_t;

/* What next() and give() built. To the LOCAL pages the message always goes as DATA, by devui_contract_for_screens. */
typedef struct {
    uint32_t len;
    uint8_t to;    /* DEVUI_CONTRACT_CLOUD | DEVUI_CONTRACT_LOCAL */
    uint8_t frame; /* devui_contract_frame_t, for the cloud */
    bool state;    /* a whole state: the DATA carries STATE */
    bool block;    /* a block of samples: only for the cloud */
    bool full;     /* next(), true or false: the cloud's message of now does not fit `room`, and waits */
} devui_contract_msg_t;

/* CONTRACT down, already read by the caller: what was in the frame. */
typedef struct {
    bool has_result, has_rates, has_watch, want_whole;
    uint8_t result; /* a value this SDK does not know is as `off` */
    uint8_t watch;
    devui_contract_rates_t rates;
} devui_contract_down_t;

/* The request to the app, with buffer "app": the records after number `after` of `series`, in the order they were
 * kept. Series 0: from the oldest one that had no answer yet. */
typedef struct {
    uint32_t series, after;
    uint32_t bytes; /* values that fit in one block, each variable sample with 2 bytes more */
    uint32_t id;    /* goes back with the answer */
} devui_contract_ask_t;

typedef struct {
    uint32_t series, first, unsent, next; /* the ring keeps first to next - 1; unsent on are still to go */
    uint32_t dropped, refused;            /* samples lost to a full memory, and discarded by the cloud's answer */
    uint32_t used;                        /* bytes of the ring in use */
    uint16_t number;                      /* of the last screen message */
    uint8_t mode;                         /* devui_contract_mode_t */
    bool pending;                         /* some sample has no answer yet */
    bool flushing;                        /* a flush() is not over */
} devui_contract_status_t;

/* The record of a sample, with buffer "app": opaque to the app, which keeps it as it came and gives it back. Little
 * endian. A later SDK reads every format before its own, for the ones kept from an older firmware.
 *
 *   format u8 (1) | flags u8 | size u16, of the whole record | series u32 | number u32 | owner generation u32
 *   | version u16 | period u32, ms | when u48 | values
 *
 * when: UTC in ms with flag UTC; without it, the board's monotonic clock, which only this boot can turn into UTC (after
 * a restart it goes as unknown, 0). Flag VARIABLE: its contract's sample has TEXT or BYTES. */
#define DEVUI_CONTRACT_RECORD_FORMAT 1u
#define DEVUI_CONTRACT_RECORD_HEADER 28u
#define DEVUI_CONTRACT_RECORD_UTC 0x01u
#define DEVUI_CONTRACT_RECORD_VARIABLE 0x02u

/* The engine's own: nothing outside devui_contract.c reads or writes it. */
typedef struct {
    const devui_contract_t *c;
    devui_contract_rates_t rates;
    /* times, all of the port's clock */
    uint64_t sample_due, screen_due; /* the next instant of each `every`, both on one grid */
    uint64_t sample_at;              /* the newest sample's */
    uint64_t packet_at;              /* the oldest unsent sample's, with buffer "app" */
    uint64_t ref_at, ask_at;
    int64_t utc_offset;
    uint32_t screen_at, whole_at, cloud_whole_at, failed_at, hold_until; /* the low half is enough: a day at most */
    uint32_t answer_at; /* the last answer to the samples, or when the oldest one with none went after it */
    /* the samples */
    uint32_t series, generation;
    uint32_t first, unsent, next, sent_top, drain;
    uint32_t used, front, last, cur; /* the ring: bytes, and where the first, the newest and the cursor's segment are */
    uint32_t dropped, refused;
    uint32_t app_series, app_number, app_asked_next; /* the last record sent, and `next` when the app was asked */
    uint32_t app_id;                             /* of the question that may be answered */
    /* the message between next() and sent() */
    uint64_t f_screen_due, f_at;
    uint32_t f_series, f_last;
    uint16_t f_number;
    uint8_t f_to, f_kind;
    uint8_t f_flags;
    /* */
    uint16_t cur_index;
    uint16_t pages[2];
    uint16_t number;
    uint16_t image_size, screen_fields;
    uint8_t mode, watch;
    uint8_t due, want, sync, failed; /* DEVUI_CONTRACT_CLOUD | DEVUI_CONTRACT_LOCAL */
    uint8_t hold, flush;
    bool capable : 1, announce : 1, time_known : 1, ref_known : 1;
    bool started : 1, fresh : 1, scan : 1, whole_sent : 1, cloud_whole_sent : 1;
    bool restart : 1, first_block : 1, discard : 1, none : 1;
    bool app_back : 1, app_open : 1;
    bool schema : 1; /* a schema of format 2 (contrato-2.md): the whole state carries the series with no history too */
    bool urge : 1;   /* devui_contract_urge: until the pages have what changed */
    bool urge_made : 1; /* and the message on its way out was made since */
} devui_contract_engine_t;

/* The field `src` of the contract's table into *dst: the table is in the flash on the ESP8266. */
#ifndef DEVUI_CONTRACT_READ
#define DEVUI_CONTRACT_READ(dst, src) DEVUI_CONST_READ((dst), (src), sizeof(devui_contract_field_t))
#endif

/* `series` and `number` are random; `generation` is the owner's. False, and the engine is not to be used, for a
 * contract whose memories are too small or whose rates break the rules: a generated header never is. */
bool devui_contract_init(devui_contract_engine_t *e, const devui_contract_t *c, uint32_t series, uint16_t number,
                         uint32_t generation);

/* The same for the contract of a schema of format 2 (contrato-2.md, §3): one with no field for the screen has a whole state
 * all the same, with no values, which tells the pages the boot, at the default rates: its own are of nothing. */
bool devui_contract_init_schema(devui_contract_engine_t *e, const devui_contract_t *c, uint32_t series, uint16_t number,
                                uint32_t generation);
/* What the last publish() changed goes now, and not at the next instant of `every`: a request changed it, and is about to
 * be answered. Only what changed when every page is up to date, else the whole state; 300 ms after the last message.
 * devui_contract_urging: false once the pages have it, or there is nobody to have it; asked before devui_contract_next at
 * each turn too, for it ends it as well. A message made after devui_contract_urge has all that was published until then, and is
 * enough: a state that changes at each publish() would otherwise never be the one the pages have. Format 2 only: format 1 does
 * not carry any of it. */
void devui_contract_urge(devui_contract_engine_t *e);
bool devui_contract_urging(devui_contract_engine_t *e, uint64_t now);

/* The state now, a struct of the contract's type. True: it took a sample. With buffer "app" the port then hands the
 * record of devui_contract_record() to the app, before it releases the lock: the next sample goes over it. */
bool devui_contract_publish(devui_contract_engine_t *e, const void *state, uint64_t now);
/* The record of the newest sample, with buffer "app"; NULL without one. */
const uint8_t *devui_contract_record(const devui_contract_engine_t *e, uint32_t *len);

/* The HELLO_ACK: `publish`, whether it brought PUBLISH_QUOTA; `utc_ms`, the cloud's clock, 0 if unknown. With `publish`
 * the first message is the CONTRACT, and the screen goes in PUBLISH until the answer says how it is. The sessions of
 * the pages are told again after it. */
void devui_contract_online(devui_contract_engine_t *e, bool publish, uint64_t utc_ms, uint64_t now);
/* The clock of the last connection still dates the samples: only the reference of `when` is a connection's. */
void devui_contract_offline(devui_contract_engine_t *e);
/* A better clock on the same connection (CLOCK, PARAMS). */
void devui_contract_time(devui_contract_engine_t *e, uint64_t utc_ms, uint64_t now);
/* CONTRACT down. False: the rates break the rules (§1.2) on this board's memory, and the ones in force stay, all of
 * them; the rest of the frame counts. */
bool devui_contract_received(devui_contract_engine_t *e, const devui_contract_down_t *d, uint64_t now);
/* The rules of §1.2 on a set of rates, with this contract's fields and memory. */
bool devui_contract_rates_ok(const devui_contract_t *c, const devui_contract_rates_t *r);
/* Another owner: the samples kept are of the last one and are dropped. The same generation changes nothing. */
void devui_contract_owner(devui_contract_engine_t *e, uint32_t generation, uint32_t series);
/* The generation the board kept, told late: the ring's samples are of that same owner and stay. The records of a buffer
 * "app" already carry the other one, so there it is as devui_contract_owner. */
void devui_contract_adopt(devui_contract_engine_t *e, uint32_t generation, uint32_t series);
/* No samples at all, whatever the contract says: the vault mode has no history. */
void devui_contract_no_history(devui_contract_engine_t *e);
/* A page session opened or closed: only a page's, never the API's, a webhook's or another device's. */
void devui_contract_page(devui_contract_engine_t *e, uint8_t who, bool opened);
/* A page asked for the whole state (DEVUI_CONTRACT_WANT). WANT_WHOLE comes by devui_contract_received. */
void devui_contract_want(devui_contract_engine_t *e, uint8_t who);
/* The cloud refused a message that was already given for sent (an ERROR 4429): its pages are one behind, and get a whole
 * state, 1 s from now. Its samples are the caller's to tell, by devui_contract_ack. */
void devui_contract_lost(devui_contract_engine_t *e, uint64_t now);

/* At most one message, in buf: false if there is none now. `size`: of buf. `room`: the most the cloud's queue takes
 * now, never above the largest message (§7); nothing longer is built for the cloud. `block`: the largest block, half
 * the queue; one sample that does not fit it goes alone, once `room` allows. `blocks` false: no block now (the queue is
 * not empty, and the live screen goes first). Call it again after sent(), until false. */
bool devui_contract_next(devui_contract_engine_t *e, uint8_t *buf, uint32_t size, uint32_t room, uint32_t block,
                         bool blocks, uint64_t now, devui_contract_msg_t *out);
/* Who took the message, of its `to`; 0: nobody, and it is built again, with the values of then, in 1 s or after
 * devui_contract_ready. */
void devui_contract_sent(devui_contract_engine_t *e, uint8_t took, uint64_t now);
/* The queue that refused has room again. */
void devui_contract_ready(devui_contract_engine_t *e, uint8_t who);
/* The message as a page gets it from the board itself: without the sample, in a contract with a field only of the
 * history (§3), as the cloud does. In place; the new length. */
uint32_t devui_contract_for_screens(const devui_contract_t *c, uint8_t *msg, uint32_t len);

/* One HISTORY_ACK, in the frame's order; `retry_after_ms` 0: none came. An ERROR 4429 of a PUBLISH is a RETRY with its
 * RETRY_AFTER_MS. True: with buffer "app", the app may delete the records of `series` up to `last`. With no answer for
 * 3 min, next() takes it as a RETRY by itself. */
bool devui_contract_ack(devui_contract_engine_t *e, uint8_t result, uint32_t series, uint32_t first, uint32_t last,
                        uint32_t retry_after_ms, uint64_t now);

/* Before a restart: everything goes now, and the cloud is asked to confirm. True while an answer is missing. The port
 * goes on with next() and asks devui_contract_status until `pending` is false, for up to 5 s. */
bool devui_contract_flush(devui_contract_engine_t *e);
void devui_contract_status(const devui_contract_engine_t *e, devui_contract_status_t *out);

/* Buffer "app". True: ask the app for records, by an event. It answers when it can, from its own task. */
bool devui_contract_ask(devui_contract_engine_t *e, uint32_t room, uint32_t block, uint64_t now,
                        devui_contract_ask_t *out);
typedef enum {
    DEVUI_CONTRACT_GIVE_BUILT = 0, /* a block in buf, as after next(); *used bytes of the records are in it */
    DEVUI_CONTRACT_GIVE_END,       /* len 0: there are no more records */
    DEVUI_CONTRACT_GIVE_LATER,     /* no connection or no room: the app is asked again */
    DEVUI_CONTRACT_GIVE_BAD        /* the first record is not one: *used bytes of it may be skipped, 0 if unknown */
} devui_contract_give_t;
/* The records the app read, one after the other, len bytes, in answer to the question `id`: one call builds one block;
 * after its sent() the port calls again, with the same id, for what is left. An answer that comes after the engine went
 * back to the oldest record (a retry, another connection) is LATER: taken, it would skip the ones before it. What does
 * not go is asked for again. */
devui_contract_give_t devui_contract_give(devui_contract_engine_t *e, uint32_t id, const uint8_t *records, uint32_t len,
                                          uint8_t *buf, uint32_t size, uint32_t room, uint32_t block, uint64_t now,
                                          devui_contract_msg_t *out, uint32_t *used);

#ifdef __cplusplus
}
#endif

#endif

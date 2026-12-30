/* The schema, format 2 of the binary contract (contrato-2.md), the board's end: the bytes and nothing else.
 *
 * Pure functions over the caller's memory: no I/O, no clock, no allocation, no memory of its own. They write the state,
 * with its lists, the actions to the front and the replies, and they judge a request up to where the program comes in.
 * When a message goes out, the queue of the requests, the deadlines and the connection are the caller's.
 *
 * The tables are constants that a generator writes from the schema's JSON. Format 1 (devui_contract.h) is not touched by
 * any of this, and a firmware that calls nothing here has nothing of it: neither the core nor a port does. */
#ifndef DEVUI_SCHEMA_H
#define DEVUI_SCHEMA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui/devui_contract.h" /* DEVUI_CT_*, DEVUI_CF_* */

#ifdef __cplusplus
extern "C" {
#endif

/* The generated header checks this against the one it was written for. */
#define DEVUI_SCHEMA_ABI 1

/* ---- the tables ------------------------------------------------------------------------------------------------------
 *
 * One table of values for the whole schema: the fields first, in the schema's order, and then each group of parameters,
 * returns and list's items, in one piece and in order, wherever the generator puts it. What a value means depends on the
 * struct it is in: the state's, an action's params', its returns' or an item's; `offset` and `has` are in that one.
 *
 * In the struct each type is as in format 1 (DEVUI_CT_*), and:
 *   LIST with `size`    Item name[size];
 *   LIST with `max`     struct { uint8_t count; Item items[max]; } name;
 *   an optional value   its own type, and a bool beside it that says whether it is there */

#define DEVUI_CT_LIST 16u

/* besides DEVUI_CF_SCREEN, DEVUI_CF_HISTORY, DEVUI_CF_URGENT; DEVUI_CF_NULL here: a request may bring it empty */
#define DEVUI_CF_OPTIONAL 0x10u /* never with DEVUI_CF_NULL: one that comes empty is invalid */
#define DEVUI_CF_FIXED 0x20u /* a LIST with `size` */

#define DEVUI_SCHEMA_NO_LIMIT 0x7FC00000u /* min and max of a FLOAT without one */

/* Who may ask: the roles, of which a lower one may what a higher one may, and the origins, a bit each. */
#define DEVUI_SCHEMA_OWNER 1u
#define DEVUI_SCHEMA_OPERATOR 2u
#define DEVUI_SCHEMA_READER 3u
#define DEVUI_SCHEMA_PEOPLE 0x01u
#define DEVUI_SCHEMA_API 0x02u

typedef struct {
    uint32_t min, max;  /* what a request may bring, in wire units, a signed one as its 32 bits; FLOAT: its bits. In a
                         * LIST, `min` is its position in `lists`. 0 in the types with no range */
    uint32_t tolerance; /* a field's, in wire units; FLOAT: its bits. Not read here: whoever says what changed does */
    uint16_t offset;
    uint16_t has;       /* with DEVUI_CF_OPTIONAL: where its bool is */
    uint16_t size;      /* TEXT, BYTES: `max`; ENUM: how many values it has; LIST: `size` or `max` */
    uint8_t type;       /* DEVUI_CT_* */
    uint8_t flags;      /* DEVUI_CF_* */
    uint8_t decimals;   /* DECIMAL, DECIMAL32 */
    uint8_t set;        /* a field's: the role that may change it, 0 if none does */
    uint8_t from;       /* and from where: DEVUI_SCHEMA_PEOPLE | DEVUI_SCHEMA_API */
} devui_schema_value_t;

typedef struct {
    uint16_t first;    /* its item's values, in `values` */
    uint16_t stride;   /* sizeof(Item); the list's `offset` is the first one's */
    uint16_t count_at; /* without DEVUI_CF_FIXED: where the uint8_t with the quantity is */
    uint8_t items;     /* how many values an item has, 1 to 32 */
} devui_schema_list_t;

#define DEVUI_SCHEMA_TO_BOARD 0x01u
#define DEVUI_SCHEMA_TO_FRONT 0x02u
#define DEVUI_SCHEMA_ONCE 0x01u
#define DEVUI_SCHEMA_READS 0x02u

typedef struct {
    uint32_t timeout;                /* ms */
    uint16_t params, returns;        /* the first of each, in `values` */
    uint16_t params_size;            /* sizeof the params' struct; 0 without any */
    uint8_t param_count, return_count;
    uint8_t to;                      /* DEVUI_SCHEMA_TO_* */
    uint8_t role, from;              /* 0 in an action only for the front */
    uint8_t flags;                   /* DEVUI_SCHEMA_ONCE, DEVUI_SCHEMA_READS */
} devui_schema_action_t;

typedef struct devui_schema devui_schema_t;

/* The part of the codec that is only of the lists. Everything else gets to it by the schema's `codec`, so the code of the lists is
 * only in a firmware whose schema has one: the generated header names it, or puts a NULL there. */
struct devui_schema_out;
struct devui_schema_in;
typedef struct {
    /* of the messages: `f` is the list's value and `base` the struct it is in, NULL only to check a request's form */
    void (*put)(struct devui_schema_out *o, const devui_schema_t *s, const devui_schema_value_t *f, const uint8_t *base);
    bool (*read)(struct devui_schema_in *r, const devui_schema_t *s, const devui_schema_value_t *f, uint8_t *base);
    bool (*read_change)(struct devui_schema_in *r, const devui_schema_t *s, const devui_schema_value_t *f, uint8_t *base);
    /* for the engine of the screen (devui_contract.c), which keeps copies of the list alone, as it is in the state's struct: from
     * its quantity on, or from its first item with DEVUI_CF_FIXED. `field`: its position. They need no alignment. */
    bool (*same)(const devui_schema_t *s, uint32_t field, const uint8_t *before, const uint8_t *now);
    /* its bytes in a whole state, `before` NULL, or in a change: the items that are not as in `before`, or all of them, where that is
     * shorter or with `before` the same as `now`: nobody knows what the pages have. The length; 0 if it does not fit. */
    uint32_t (*write)(const devui_schema_t *s, uint32_t field, const uint8_t *before, const uint8_t *now, uint8_t *buf, uint32_t size);
} devui_schema_codec_t;
/* A function, and not the table itself: the generated constants name it, and on Windows they could not have the address of a
 * constant of the shared library (ports/pc). */
const devui_schema_codec_t *devui_schema_lists(void);

/* This and the three tables may be in the flash of the ESP8266 (PROGMEM): they are only read as it can be, the pointers as
 * the whole words they are and the rest through DEVUI_SCHEMA_READ and DEVUI_CONST_READ. */
struct devui_schema {
    const char *name;
    const devui_schema_value_t *values;
    const devui_schema_list_t *lists;     /* NULL without any */
    const devui_schema_codec_t *(*codec)(void); /* devui_schema_lists; NULL without any */
    const devui_schema_action_t *actions; /* NULL without any */
    uint8_t hash[32];
    uint16_t version;
    uint8_t field_count, action_count; /* up to 128 and 64 */
    uint8_t screen_count, set_count;   /* of the fields, how many go to the screen and how many have `set` */
    bool history_only;                 /* some field goes only to the history */
};

#ifndef DEVUI_SCHEMA_READ
#define DEVUI_SCHEMA_READ(dst, src) DEVUI_CONST_READ((dst), (src), sizeof *(dst))
#endif

/* ---- the state (§3) -------------------------------------------------------------------------------------------------- */

typedef struct {
    uint32_t series;        /* the whole state's; never 0 in format 2: it is the boot `once` is checked against */
    uint32_t sample_number; /* with `sample` */
    uint32_t sample_when;
    uint16_t number;        /* the screen's */
    uint16_t alive_s;       /* the whole state's */
    bool sample;            /* the history's values go too, as the sample */
    bool sample_only;       /* and the screen does not: a sample between two times of the screen */
} devui_schema_head_t;

/* The message that takes the pages from the struct `before` to the struct `state`; `before` NULL: the whole state. A
 * field goes if its bytes changed or, with `changed`, if its bit is on there: a bit per field of the screen, in order,
 * for who weighs the tolerance and the counters, which here go as they are in the struct. A list still goes by what
 * is different from `before`. With no field to go, the message is the one that says so.
 *
 * Returns the bytes in buf; 0 if they do not fit `size`, and buf then has nothing of use. So do the other writers. */
uint32_t devui_schema_state(const devui_schema_t *s, const void *state, const void *before, const uint8_t *changed,
                            const devui_schema_head_t *head, uint8_t *buf, uint32_t size);

/* ---- the requests (§4) ------------------------------------------------------------------------------------------------ */

#define DEVUI_SCHEMA_M_SET 0xE0u
#define DEVUI_SCHEMA_M_ACTION 0xE1u
#define DEVUI_SCHEMA_M_REPLY 0xE2u
#define DEVUI_SCHEMA_M_EMIT 0xE3u

/* the results of a reply (§4.2) */
#define DEVUI_SCHEMA_OK 0u
#define DEVUI_SCHEMA_REFUSED 1u
#define DEVUI_SCHEMA_INVALID 2u
#define DEVUI_SCHEMA_SCHEME 3u
#define DEVUI_SCHEMA_UNKNOWN 4u
#define DEVUI_SCHEMA_BUSY 5u
#define DEVUI_SCHEMA_FORBIDDEN 6u
#define DEVUI_SCHEMA_EXPIRED 7u
#define DEVUI_SCHEMA_NO_HANDLER 8u
#define DEVUI_SCHEMA_PENDING 9u
#define DEVUI_SCHEMA_RESTARTED 10u
#define DEVUI_SCHEMA_REPEATED 11u
#define DEVUI_SCHEMA_NO_DETAIL 255u /* refused with no reason; invalid by its form */

#define DEVUI_SCHEMA_REPLY_MAX 8u /* of a reply without values */

/* The last identifiers of the actions with `once` and what became of each (§4.3): 161 B, zeroed at the boot. */
#define DEVUI_SCHEMA_ONCE_MAX 16u
#define DEVUI_SCHEMA_ID 8u
typedef struct {
    uint8_t count;
    struct {
        uint8_t id[DEVUI_SCHEMA_ID];
        uint8_t result, detail; /* DEVUI_SCHEMA_PENDING until its end */
    } seen[DEVUI_SCHEMA_ONCE_MAX]; /* the oldest first */
} devui_schema_once_t;

/* Whoever asks, by its session. */
typedef struct {
    uint32_t boot;    /* the series of the whole states of this boot */
    uint32_t boot_id; /* the BOOT_ID of the HELLO, the one the cloud knows; 0: none */
    uint8_t role;     /* DEVUI_SCHEMA_OWNER, _OPERATOR or _READER; any other, not known: forbidden */
    uint8_t from;     /* DEVUI_SCHEMA_PEOPLE or _API; 0, of another device: forbidden */
} devui_schema_who_t;

typedef enum {
    DEVUI_SCHEMA_IS_OTHER = 0, /* not a request of the schema: the message is the program's, as any DATA */
    DEVUI_SCHEMA_IS_REPLY,     /* it goes no further: reply[0 .. reply_len) is the answer */
    DEVUI_SCHEMA_IS_SET,       /* good so far: the values, by devui_schema_read_set */
    DEVUI_SCHEMA_IS_ACTION     /* and by devui_schema_read_params */
} devui_schema_is_t;

typedef struct {
    uint8_t reply[DEVUI_SCHEMA_REPLY_MAX];
    uint8_t reply_len;
    uint8_t action;               /* its position in `actions` */
    uint8_t flags;                /* the action's, in a reply too when it got as far as the action */
    uint8_t id[DEVUI_SCHEMA_ID];  /* with DEVUI_SCHEMA_ONCE: for devui_schema_once_start */
    uint32_t timeout;             /* the action's, in ms; 10 s in a change */
} devui_schema_request_t;

/* §4.1, 1 to 5, in that order: the scheme, the form, the permission, the range, the repetition. `once` NULL: only the
 * boot is checked. Nothing is written but `out`: a change is worth whole or not at all. The room and the program's
 * function (6 and 7) are the caller's, and only then does it call devui_schema_once_start. */
devui_schema_is_t devui_schema_judge(const devui_schema_t *s, const uint8_t *msg, uint32_t len, const devui_schema_who_t *who,
                                     const devui_schema_once_t *once, devui_schema_request_t *out);

/* The values of a request that devui_schema_judge let through, of the same bytes. A change goes over the state's struct,
 * and what it does not bring stays: a copy of the state, for the program to see how it would be. The params' struct is
 * whole, params_size bytes, with zeros in the optional ones that did not come. False, and the struct is not to be used:
 * the message is not one that passed. */
bool devui_schema_read_set(const devui_schema_t *s, const uint8_t *msg, uint32_t len, void *state);
bool devui_schema_read_params(const devui_schema_t *s, const uint8_t *msg, uint32_t len, void *params);
/* Did that change bring the field, by its position in the schema? */
bool devui_schema_asked(const devui_schema_t *s, const uint8_t *msg, uint32_t len, uint8_t field);

/* A reply without values, and its length. `detail`: the position in REFUSED and INVALID, or DEVUI_SCHEMA_NO_DETAIL; the
 * boot in RESTARTED; not used in the others. */
uint8_t devui_schema_reply(const devui_schema_t *s, uint8_t result, uint32_t detail, uint8_t out[DEVUI_SCHEMA_REPLY_MAX]);
/* The `ok` of an action, with its returns' struct; NULL if it has none. */
uint32_t devui_schema_reply_ok(const devui_schema_t *s, uint8_t action, const void *returns, uint8_t *buf, uint32_t size);
/* The board's action to the front (§5), with its params' struct; NULL if it has none. */
uint32_t devui_schema_emit(const devui_schema_t *s, uint8_t action, const void *params, uint8_t *buf, uint32_t size);

/* ---- once (§4.3) ------------------------------------------------------------------------------------------------------- */

/* The request goes to the program: from here on it never runs again. In place of the oldest one that is over. False:
 * all of them are still running, and this one is `busy`. */
bool devui_schema_once_start(devui_schema_once_t *o, const uint8_t id[DEVUI_SCHEMA_ID]);
/* What the program said, or that its time ran out: the answer to whoever repeats it. */
void devui_schema_once_end(devui_schema_once_t *o, const uint8_t id[DEVUI_SCHEMA_ID], uint8_t result, uint8_t detail);
/* It never got to the program's function after all: to repeat it may work. */
void devui_schema_once_forget(devui_schema_once_t *o, const uint8_t id[DEVUI_SCHEMA_ID]);

#ifdef __cplusplus
}
#endif

#endif

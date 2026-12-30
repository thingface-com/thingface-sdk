/* The thing: a board by its schema (format 2 of the contract, contrato-2.md), its state and its actions both ways.
 *
 * What a program writes against is the header `devui schema gen` makes of its schema (casa.h), with the program's own
 * names; this is what that header is made of, and what the engine and the ports give it. The program's side, all of it, is
 * of ONE task, the one that calls loop: the variables only change, and the program's functions only run, inside it.
 *
 * Frozen between the generator and the engine: once released, a change here or in devui_schema.h is a new DEVUI_THING_ABI,
 * which the generated header asks for when it is compiled, and devui_thing_begin once more (`abi`, below). */
#ifndef DEVUI_THING_H
#define DEVUI_THING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui/devui_contract.h"
#include "devui/devui_schema.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DEVUI_THING_ABI 1

/* In the place of an action's number: a change of the state, and that one was applied. */
#define DEVUI_THING_SET 0xFFu
#define DEVUI_THING_CHANGED 0xFEu

/* What a function of the program answers: 0, ok; 1 + the position of a reason of the schema; or one of these. */
#define DEVUI_THING_LATER 0x100u   /* devui_thing_done will tell */
#define DEVUI_THING_NONE 0x101u    /* the program has no function for it */
#define DEVUI_THING_LOST 0x102u    /* the request is gone with its connection, or there was no memory for the returns */
#define DEVUI_THING_BUSY 0x103u    /* there was no memory for the request now, and the function did not run */
#define DEVUI_THING_INVALID 0x200u /* only of a change: + the position among the fields with `set`, or 255 */

/* A counter keeps the instant, not the number: `left` is what the screen's engine reads, brought up to date by loop. */
typedef struct {
    uint16_t left, unused;
    uint32_t end; /* the second it ends, on the boot's clock; 0: it is not counting */
} devui_countdown_t;
typedef struct {
    uint32_t past, since;
} devui_countup_t;

/* Who asked. */
typedef struct {
    uint8_t from; /* DEVUI_SCHEMA_PEOPLE or DEVUI_SCHEMA_API */
    uint8_t role; /* DEVUI_SCHEMA_OWNER, _OPERATOR or _READER */
    char who[17]; /* the person's pseudonym, 16 hexadecimal digits; "" when there is none */
} devui_thing_who_t;

/* The request of an action that waits for devui_thing_done. The engine's. */
typedef struct {
    uint8_t *reply;
    uint32_t id, conn;
    uint16_t session;
    uint8_t state, result;
} devui_thing_later_t;

/* A request in the program's hands, for the generated code to read and to answer. The engine's: only passed along. */
typedef struct devui_thing devui_thing_t;
typedef struct {
    devui_thing_t *t;
    const uint8_t *msg;
    uint32_t len;
    uint16_t session;
    uint8_t action; /* its number, DEVUI_THING_SET or DEVUI_THING_CHANGED */
    uint8_t *reply;
    uint32_t reply_len;
} devui_thing_call_t;

/* What the generator writes. The first is a constant that may be in the flash of the ESP8266 (PROGMEM). */
typedef struct {
    devui_schema_t schema;
    uint16_t (*call)(devui_thing_call_t *c); /* generated: calls the program's function for c->action */
    void *object;                            /* the state's struct, the program's variables */
    uint8_t *queue;              /* NULL, with a queue_size of 0, when nothing comes to the board: no action and no `set` */
    devui_thing_later_t *later;  /* one for each action that comes to the board, in their order: one only to the front has no
                                  * place here, and the ones after it take the place before. NULL when none comes */
    devui_schema_once_t *once;   /* NULL when no action has `once` */
    uint16_t queue_size, state_size;
    bool counts; /* there is a countdown or a countup among the fields */
    bool reader; /* some action takes a reader: the cloud is told to let their messages through */
} devui_thing_def_t;

/* In RAM: the engine of the screen and of the history reads `contract` as it does in format 1. */
typedef struct {
    devui_contract_t contract;
    const devui_thing_def_t *def;
} devui_thing_contract_t;

/* ---- the program's side, by the generated code: a single task ---------------------------------------------------------- */

/* What the generated code hands to devui_thing_begin. The firmware's version is the first there is of: the config's,
 * `fw_version`, the project's (the ESP-IDF's PROJECT_VER) and `built`. */
struct devui_thing_options {
    uint16_t abi;           /* the DEVUI_THING_ABI the program was compiled with; first, whatever comes to be after it */
    const char *key;        /* the product's (pk_...); NULL: the config's */
    const char *fw_version; /* what the program gave; NULL: nothing */
    const char *built;      /* when the file that calls the begin was compiled */
    const void *config;     /* the port's devui_config_t; NULL: the defaults */
};
/* Starts the SDK with this schema. 0, or the port's error: that of a wrong argument when `abi` is another, for then the
 * tables may be too, and nothing of them was read. */
int devui_thing_begin(const devui_thing_contract_t *c, const struct devui_thing_options *o);
/* Publishes what changed, serves the requests that came, publishes what they changed and answers them. */
void devui_thing_loop(const devui_thing_contract_t *c);
/* The same, for up to wait_ms: it returns as soon as it served a request, so that the program sees at once what it changed. */
void devui_thing_wait(const devui_thing_contract_t *c, uint32_t wait_ms);
/* An action to the open pages. False: it did not go, and will not later: nobody to get it, no room, or too many of them, of
 * which the log tells (devui_conn_thing.h has the pace). */
bool devui_thing_emit(const devui_thing_contract_t *c, uint8_t action, const void *params);
/* The end of an action that answered DEVUI_THING_LATER. False: none was waiting. */
bool devui_thing_done(const devui_thing_contract_t *c, uint8_t action, uint16_t answer, const void *returns);

/* ---- for the generated `call` ------------------------------------------------------------------------------------------- */

/* The params' struct, or, of a change, the state as it would be. False: answer DEVUI_THING_LOST. */
bool devui_thing_read(devui_thing_call_t *c, void *to);
bool devui_thing_returns(devui_thing_call_t *c, const void *returns);
void devui_thing_asker(const devui_thing_call_t *c, devui_thing_who_t *w);
/* What a function of the program receives and gives back, when it takes more than DEVUI_THING_STACK bytes (a list, a long text):
 * memory of the heap only while the function runs, and not of a stack that has 4 KB, or 3.5 in the ESP-IDF's main task. Zeroed at
 * both ends. NULL: answer DEVUI_THING_BUSY. */
#define DEVUI_THING_STACK 512u
void *devui_thing_borrow(size_t n);
void devui_thing_give_back(void *p, size_t n);

/* The boot's clock, in seconds, for the counters. */
uint32_t devui_thing_now_s(void);

#ifdef __cplusplus
}
#endif

#endif

/* What tipos.c and tipos.cpp run over, and ask of it, in three: fake.c, devui_thing_* over the core's codec, with no queue, no
 * clock and no connection; real.c, over the real engine and a connection of the core; and real8266.cpp, the same in the
 * port of the ESP8266. */
#ifndef DEVUI_TEST_THING_FAKE_H
#define DEVUI_TEST_THING_FAKE_H

#include "devui/devui_thing.h"

#ifdef __cplusplus
extern "C" {
#endif

extern uint32_t fake_now;
extern struct fake_seen {
    char key[40], version[40];
    const void *config;
    int begins, loops;
    uint32_t waited;
    char sent[1200]; /* the last action to the front, in hexadecimal */
    int done, answer; /* the last devui_thing_done */
    char returned[1200];
    int borrowed;   /* fake.c alone: how many times the heap was asked for a request too big for the stack */
    bool no_memory; /* and it has none */
    bool left; /* something of a request stayed in the stack, after the generated code was done with it: fake.c alone looks */
} fake_seen;

#define FAKE_WHO "0a1b2c3d4e5f6071" /* who asks */
#define FAKE_BOOT "09090909"        /* the board's, as `once` has it */

/* A request: `body` is what comes after the mark, in hexadecimal. The reply, in hexadecimal; "" with none (later, lost). */
const char *fake_ask(const devui_thing_contract_t *c, uint8_t kind, const char *body, uint8_t role, uint8_t from);

#ifdef __cplusplus
}
#endif

#endif

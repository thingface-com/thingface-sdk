#ifndef DEVUI_WHY_H
#define DEVUI_WHY_H

/* Why a connection ended, as DEVUI_EV_OFFLINE tells it (F1 T3.4): the first cause the port sees for each attempt
 * wins, since a close the SDK sends is followed by its transport's own event, and a fallen Wi-Fi by the socket's error.
 * Apart from the ESP-IDF (only devui.h's values), so tests/test_why.c checks it on the PC. */

#include <stdint.h>

#include "devui.h"

typedef struct {
    uint32_t gen; /* the attempt the cause belongs to; 0 = none yet (the port's attempts start at 1) */
    uint8_t reason;
    uint16_t code;
} devui_why_t;

/* A cause of the end of attempt gen; a later one of the same attempt is ignored. */
static inline void devui_why_note(devui_why_t *w, uint32_t gen, uint8_t reason, uint16_t code)
{
    if (w->gen != gen) {
        w->gen = gen;
        w->reason = reason;
        w->code = code;
    }
}

/* The cause of a close the transport reported: the cloud's close frame, or none at all (the network). */
static inline uint8_t devui_why_of_close(uint16_t code)
{
    return code != 0 ? (uint8_t)DEVUI_OFFLINE_CLOUD : (uint8_t)DEVUI_OFFLINE_NETWORK;
}

/* What the OFFLINE of attempt gen says: its first cause, or UNKNOWN (code 0) when none was noted for it. */
static inline void devui_why_of(const devui_why_t *w, uint32_t gen, uint8_t *reason, uint16_t *code)
{
    if (w->gen == gen) { /* gen 0: nothing is noted for it (devui_why_note), so its zeros read UNKNOWN */
        *reason = w->reason;
        *code = w->code;
    } else {
        *reason = (uint8_t)DEVUI_OFFLINE_UNKNOWN;
        *code = 0;
    }
}

#endif /* DEVUI_WHY_H */

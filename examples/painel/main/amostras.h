/* The samples of the "Painel ao vivo" example (F2 T12.1), the state the board sends, and the tabs still waiting for
 * their history, with no ESP-IDF header, so the PC tests it (tests/test_amostras.c). The Arduino example carries a
 * byte-for-byte copy (tools/pack_arduino.py, TWINS). */
#ifndef AMOSTRAS_H
#define AMOSTRAS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AM_HISTORY 30            /* samples a tab gets as it opens */
#define AM_NO_READING (-32768)   /* RSSI or temperature not read: null on the page */
/* The longest sample's JSON, every number at its widest (four of 10 digits, two of -32767), with no NUL. */
#define AM_SAMPLE_MAX 111
/* The longest state, the history of AM_HISTORY samples, with the NUL: the buffer it is written into. Under the SDK's
 * largest message (MAX_TX_MSG, 4096 B in the ESP-IDF port): tests/test_amostras.c checks both. */
#define AM_STATE_CAP (80 + AM_HISTORY * (AM_SAMPLE_MAX + 1) + 3)
#define AM_PENDING 8             /* tabs that can wait for their history at once (the SDK has 4 sessions) */

typedef struct {
    uint32_t seq;      /* 1, 2, ...: the page counts the gaps by it */
    uint32_t uptime_s;
    uint32_t heap;     /* free, all capabilities */
    uint32_t heap_min; /* the lowest since boot */
    int16_t rssi;      /* dBm, or AM_NO_READING */
    int16_t temp_dc;   /* tenths of °C, or AM_NO_READING */
} am_sample_t;

typedef struct {
    am_sample_t s[AM_HISTORY];
    uint32_t count; /* samples taken; the last AM_HISTORY are in s[] */
} am_history_t;

/* The settings the state carries with the samples. */
typedef struct {
    uint32_t periodo_ms;
    bool ao_vivo;
    uint32_t perdidas; /* samples the SDK refused: never queued again */
} am_settings_t;

/* s as the next sample (its seq set to count + 1). */
void am_add(am_history_t *h, am_sample_t s);
/* The state: the settings, and the last sample ("amostra", null before the first) or, with with_history, the last
 * AM_HISTORY ("historico"). Its length in buf, or -1 when it does not fit cap (AM_STATE_CAP always fits). */
int am_state_json(const am_history_t *h, const am_settings_t *st, bool with_history, char *buf, size_t cap);

/* The tabs whose history did not go (the SDK's queue full, the quota): sent again after DEVUI_EV_TX_READY, or a second
 * later. Zeroed, it is empty. */
typedef struct {
    uint16_t session[AM_PENDING];
    unsigned n;
} am_pending_t;

/* Adds session (once): false when the list is full, and the tab gets only the next samples. */
bool am_pending_add(am_pending_t *p, uint16_t session);
/* Takes session out (it got its history, or closed). */
void am_pending_remove(am_pending_t *p, uint16_t session);

#ifdef __cplusplus
}
#endif

#endif /* AMOSTRAS_H */

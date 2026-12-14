/* The "Estado da placa" example (F1 T3.5, scope §17.2). The SDK's callbacks and the Wi-Fi's events only copy what they
 * need into a queue (owner_post); one task, the owner, holds every piece of the board's state, applies the brightness,
 * answers the page and sends the portraits. A stalled owner leaves the page with an old portrait, which the page shows
 * as old with its old time (web/index.html), never as current. */
#ifndef ESTADO_H
#define ESTADO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui.h"
#include "parse.h"

/* What a callback hands to the owner task. */
typedef enum {
    ITEM_MSG,   /* a message of a page: a brightness (value 0..100) or something else (value -1) */
    ITEM_EVENT, /* an event of the SDK */
    ITEM_WIFI,  /* the Wi-Fi dropped: result is the driver's reason */
} item_kind_t;

#define ITEM_URL_MAX 160 /* PAIR_BASE_URL (up to 128 B, spec §4.1) plus "&c=" and the code */

typedef struct {
    uint8_t kind;   /* item_kind_t */
    uint8_t ev;     /* ITEM_EVENT: devui_event_type_t */
    uint8_t flags;  /* ITEM_MSG: the message's flags (DEVUI_REQUEST: answer with devui_reply) */
    uint8_t role;   /* SESSION_OPEN */
    uint8_t result; /* OFFLINE: devui_offline_reason_t; BUNDLE_REJECTED: why */
    bool reopened;
    uint16_t session;
    uint16_t close_code; /* OFFLINE */
    uint16_t ttl_s;      /* PAIR_CODE, PAIR_BUTTON */
    int16_t value;       /* ITEM_MSG: the brightness asked, or -1 */
    uint32_t id;         /* ITEM_MSG: for devui_reply (per connection) */
    uint32_t conn;       /* ITEM_MSG: the SDK's connection it came on (devui_msg_t.conn): devui_reply needs it */
    uint32_t app_conn;   /* ITEM_MSG: the example's own count of connections when it came (owner_conn) */
    uint32_t at_ms;      /* when the callback ran (ms since boot) */
    char code[9];        /* PAIR_CODE, NUL-terminated */
    char url[ITEM_URL_MAX];
} item_t;

/* owner.c */
void owner_start(void);
bool owner_post(const item_t *it); /* from any task, never blocks: false (and counted) when the queue is full */
uint32_t owner_dropped(void);
void owner_stall(uint32_t seconds); /* the test control: the owner stops for that long, at its next turn */
/* The SDK's connection, counted by the event callback at each OFFLINE (owner_conn_end), never blocking: a message of
 * an earlier connection is dropped, never applied nor answered. Its request id was of that connection (devui.h), and
 * the page that sent it already got OFFLINE: a brightness applied after that would be a command run late. */
uint32_t owner_conn(void);
void owner_conn_end(void);


/* brightness.c: the LED, by chip (Kconfig). */
void brightness_init(void);
bool brightness_set(int percent); /* false when the driver refused */
int brightness_get(void);         /* what the hardware has now (the LEDC's duty), or the value set (RGB, none) */

/* portrait.c: the SDK's counters of the T3.4 portrait (online since, reconnections, the last OFFLINE), kept by the
 * event callback itself with atomic stores that never block: they are the SDK's, not the app's, and an event the
 * owner's full queue drops must not be missing from them for good. sdk_online is true the first time. */
bool sdk_online(uint32_t at_ms);
void sdk_offline(int reason, uint16_t close_code, uint32_t at_ms);

/* portrait.c: the whole state as JSON, by the owner task only. */
typedef struct {
    uint32_t seq;
    int brightness;          /* the last one asked and applied */
    char error[96];          /* the app's last error, "" for none */
    uint32_t error_at_ms;
    int64_t error_at_unix_ms; /* 0 when the clock was not valid */
} owner_state_t;

int portrait_json(const owner_state_t *st, char *buf, size_t cap); /* bytes written, or -1 when it does not fit */
void portrait_log(const owner_state_t *st);
const char *offline_reason_name(int reason);
int64_t unix_ms_now(void); /* 0 while the clock is not valid (before the SDK set it from the server's time) */

/* wifi.c, serial.c */
void wifi_start(void);
void serial_start(void);

#endif /* ESTADO_H */

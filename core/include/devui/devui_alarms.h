#ifndef DEVUI_ALARMS_H
#define DEVUI_ALARMS_H

/* The board's list of alarms on the phones (recursos-1.md §3, P96): the operations alarms_* of the simple database, in
 * order, over devui_conn_db. The list is never whole in the RAM: the core asks the app for one alarm at a time and writes
 * it straight into the connection's own buffer, up to 16 in each request.
 *
 * WHO LINKS WHAT. Nothing else in the core names this file, so a firmware that never sends a list links none of it. The
 * devui_conn_alarms_t is the port's, from the heap, for as long as one list is on its way. */

#include "devui/devui_conn.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DEVUI_ALARMS_MAX 64u       /* alarms in a list */
#define DEVUI_ALARMS_BATCH 16u     /* in one alarms_add */
#define DEVUI_ALARMS_TAG_MAX 32u   /* the list's tag: [A-Za-z0-9_-] */
#define DEVUI_ALARM_ID_MAX 16u     /* [a-z0-9-] */
#define DEVUI_ALARM_TEXT_MAX 60u   /* characters, of the text and of the note */
#define DEVUI_ALARMS_NONE 0xFFFFu  /* devui_conn_alarms_result_t.bad: no alarm was refused here */
/* How long a list may take, its waits included; the cloud forgets an unfinished one in 5 min. */
#define DEVUI_ALARMS_GIVE_UP_MS 120000u
#define DEVUI_ALARMS_ROOM_MS 250u   /* the send queue is full: again after this */
#define DEVUI_ALARMS_LIMIT_MS 5000u /* after a limite that says no wait */

/* One alarm. The texts are read before the next call of `alarm`, and never after it. */
typedef struct {
    const char *id;   /* 1 to 16 of a-z, 0-9 and '-', its own in the list; the same id with another time is the same alarm */
    const char *text; /* 1 to 60 characters, by the rule of devui_audit_text_ok */
    const char *note; /* the second line, the same; NULL or "": none */
    const char *route; /* the screen it opens (devui_route_app_ok); NULL or "": none */
    int64_t at;       /* the instant, seconds since 1970; 0: hour, minute and days, in the phone's zone */
    uint8_t hour, minute;
    uint8_t days;     /* bit 0 Monday to bit 6 Sunday; 0 with `at` */
} devui_conn_alarm_t;

/* What came of a list, or of asking for the one in force. Valid during the callback only. */
typedef struct {
    uint8_t status;   /* DEVUI_DB_RESULT_*, or DEVUI_DB_STATUS_ERROR */
    uint8_t result;   /* the DB_RESULT as it came; 0 when the SDK says it itself */
    bool sent;        /* set: the list went now; false with ok: the one in force has this tag and this n already */
    uint16_t bad;     /* the alarm refused here, before it went (status invalido or grande_demais); DEVUI_ALARMS_NONE */
    uint32_t version; /* ok: the version in force; 0: no list */
    uint16_t n;       /* ok: its alarms */
    uint32_t phones;  /* set, sent: the phones that get it */
    const char *tag;  /* get, ok: its tag, "" when it has none */
    const char *answer; /* another status: the cloud's JSON, with the field at fault; NULL when none came */
    size_t len;
    uint32_t retry_after_ms; /* limite and indisponivel, when the cloud says */
    uint16_t error_code;     /* DEVUI_DB_STATUS_ERROR */
} devui_conn_alarms_result_t;

typedef struct {
    /* the port's, before the call */
    /* Alarm i of the list (0 to n - 1) into out, which comes zeroed; false gives the list up. Asked in order, and some
     * twice (one that did not fit a request, a request that goes again): the same answer each time, until `done`. Call
     * nothing of the SDK in it. */
    bool (*alarm)(void *ctx, uint16_t i, devui_conn_alarm_t *out);
    /* The end, once, always from a later call into the core; the struct is the port's again. */
    void (*done)(void *ctx, const devui_conn_alarms_result_t *r);
    /* Does a request of `need` bytes fit the send queue now, with what the port promised in it? NULL: the core alone says */
    bool (*room)(void *ctx, size_t need);
    void *ctx;
    /* the core's */
    devui_conn_t *c;
    uint64_t give_up;
    uint16_t n, next;
    uint8_t step, batch;
    bool waiting;
    char list[DEVUI_DB_ID_LEN + 1u];
    char tag[DEVUI_ALARMS_TAG_MAX + 1u];
} devui_conn_alarms_t;

/* Puts a list of n alarms (0 to 64; 0 leaves the phones with none) in place of the one in force: whole, or not at all.
 * tag (NULL or "": none): with it, the core first asks for the list in force, and sends nothing when it has this tag and
 * this n already, as after a restart. A limite of the cloud waits and goes on, within DEVUI_ALARMS_GIVE_UP_MS. DEVUI_OK: `done`
 * comes. Otherwise nothing went and it does not come: DEVUI_ERR_INVALID (n, tag), DEVUI_ERR_UNSUPPORTED in the vault mode
 * (the cloud would read the texts), DEVUI_ERR_STATE, _DB_SLOTS or _QUEUE_FULL as devui_conn_db. */
int devui_conn_alarms_set(devui_conn_t *c, devui_conn_alarms_t *a, uint16_t n, const char *tag);
/* The list in force: version, n and tag. `alarm` is not used. Returns as devui_conn_alarms_set. */
int devui_conn_alarms_get(devui_conn_t *c, devui_conn_alarms_t *a);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_ALARMS_H */

#ifndef DEVUI_BACKOFF_H
#define DEVUI_BACKOFF_H

/* When to try the next connection (scope §6.9, D9; spec §10 and §11). Pure logic: the caller passes the random
 * value, so tests run with a simulated clock and fixed or real randomness.
 *
 * Normal failures: delay = 2 s + U[0, min(ceil - 2 s, 2 s * 2^n)], n = consecutive failures (P20). The count resets
 * only after 60 s of healthy connection. The ceiling is 120 s, and the server may raise it to 10 min.
 * First attempt after boot or drop (§6.9, in this order):
 *   - power-on or brownout reset, or a drop without notice with the IP intact: U[0, server window], floor 5 s;
 *   - deliberate restart (software or OTA, with 1001 sent) or a Wi-Fi-only drop: U[0, 2 s].
 * Codes: 1013 and 4429 wait retry_after_ms; revoked and blocked try about once an hour; version, about once a day
 * (both U[0.5, 1.5] x the period, P21); unlinked (4410) is a normal failure: the device is back in the limbo, ready
 * to pair again (decision of 15/10); 1012 after GOAWAY reconnects inside the announced window. */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DEVUI_BACKOFF_FLOOR_MS 2000u
#define DEVUI_BACKOFF_CEIL_MS 120000u
#define DEVUI_BACKOFF_CEIL_MAX_MS 600000u
#define DEVUI_BACKOFF_HEALTHY_MS 60000u
#define DEVUI_BACKOFF_QUICK_MS 2000u
#define DEVUI_BACKOFF_WINDOW_FLOOR_MS 5000u
#define DEVUI_BACKOFF_HOURLY_MS 3600000u
#define DEVUI_BACKOFF_DAILY_MS 86400000u

typedef enum {
    DEVUI_START_POWER_ON = 0,  /* ESP_RST_POWERON or ESP_RST_BROWNOUT */
    DEVUI_START_DELIBERATE = 1, /* software restart or OTA, 1001 sent before */
    DEVUI_START_WIFI_BACK = 2,  /* only the Wi-Fi dropped; the IP came back */
    DEVUI_START_SILENT_DROP = 3 /* the connection died without notice, IP intact */
} devui_start_reason_t;

typedef struct {
    uint32_t failures;      /* consecutive failures since the last healthy connection */
    uint32_t ceil_ms;       /* from BACKOFF_CEIL_MS, 120 s by default, at most 10 min */
    uint32_t window_ms;     /* RECONNECT_WINDOW_MS from the server, floor 5 s */
    uint64_t connected_at;  /* when the current connection reached READY, 0 if none */
} devui_backoff_t;

void devui_backoff_init(devui_backoff_t *b);
/* Server parameters (HELLO_ACK, PARAMS). 0 keeps the current value. */
void devui_backoff_set_params(devui_backoff_t *b, uint32_t ceil_ms, uint32_t window_ms);

/* Delay before the first attempt. rnd is a uniform random 32-bit value. */
uint32_t devui_backoff_first(const devui_backoff_t *b, devui_start_reason_t why, uint32_t rnd);

/* The connection reached READY at now_ms. */
void devui_backoff_connected(devui_backoff_t *b, uint64_t now_ms);
/* The connection ended at now_ms with close code (0 = transport failure, no code). retry_after_ms comes from the
 * ERROR before the close, 0 if none. Returns the delay before the next attempt. */
uint32_t devui_backoff_closed(devui_backoff_t *b, uint64_t now_ms, uint16_t code, uint32_t retry_after_ms,
                              uint32_t rnd);

/* U[lo, hi] from a uniform 32-bit random value. */
uint32_t devui_backoff_uniform(uint32_t lo, uint32_t hi, uint32_t rnd);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_BACKOFF_H */

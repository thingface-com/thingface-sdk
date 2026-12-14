#include "devui/devui_backoff.h"

#include "devui/devui_proto.h"

void devui_backoff_init(devui_backoff_t *b)
{
    b->failures = 0;
    b->ceil_ms = DEVUI_BACKOFF_CEIL_MS;
    b->window_ms = DEVUI_BACKOFF_WINDOW_FLOOR_MS;
    b->connected_at = 0;
}

void devui_backoff_set_params(devui_backoff_t *b, uint32_t ceil_ms, uint32_t window_ms)
{
    if (ceil_ms != 0) {
        if (ceil_ms > DEVUI_BACKOFF_CEIL_MAX_MS) {
            ceil_ms = DEVUI_BACKOFF_CEIL_MAX_MS;
        }
        if (ceil_ms < DEVUI_BACKOFF_FLOOR_MS) {
            ceil_ms = DEVUI_BACKOFF_FLOOR_MS;
        }
        b->ceil_ms = ceil_ms;
    }
    if (window_ms != 0) {
        /* floor of 5 s, and the ceiling of the backoff by order (10 min, scope §6.9): a server, or a window kept in
         * the NVS, never parks the device for longer */
        b->window_ms = window_ms < DEVUI_BACKOFF_WINDOW_FLOOR_MS  ? DEVUI_BACKOFF_WINDOW_FLOOR_MS
                       : window_ms > DEVUI_BACKOFF_CEIL_MAX_MS ? DEVUI_BACKOFF_CEIL_MAX_MS
                                                               : window_ms;
    }
}

uint32_t devui_backoff_uniform(uint32_t lo, uint32_t hi, uint32_t rnd)
{
    uint64_t span;
    if (hi <= lo) {
        return lo;
    }
    span = (uint64_t)(hi - lo) + 1u;
    return lo + (uint32_t)(((uint64_t)rnd * span) >> 32);
}

uint32_t devui_backoff_first(const devui_backoff_t *b, devui_start_reason_t why, uint32_t rnd)
{
    switch (why) {
    case DEVUI_START_DELIBERATE:
    case DEVUI_START_WIFI_BACK:
        return devui_backoff_uniform(0, DEVUI_BACKOFF_QUICK_MS, rnd);
    case DEVUI_START_POWER_ON:
    case DEVUI_START_SILENT_DROP:
    default:
        return devui_backoff_uniform(0, b->window_ms, rnd);
    }
}

void devui_backoff_connected(devui_backoff_t *b, uint64_t now_ms)
{
    b->connected_at = now_ms;
}

static uint32_t normal_delay(devui_backoff_t *b, uint32_t rnd)
{
    uint32_t room = b->ceil_ms - DEVUI_BACKOFF_FLOOR_MS;
    uint64_t growth = (uint64_t)DEVUI_BACKOFF_FLOOR_MS << (b->failures < 20u ? b->failures : 20u);
    uint32_t top = growth < room ? (uint32_t)growth : room;
    if (b->failures < 0xFFFFFFFFu) {
        b->failures++;
    }
    return DEVUI_BACKOFF_FLOOR_MS + devui_backoff_uniform(0, top, rnd);
}

static uint32_t periodic(uint32_t period_ms, uint32_t rnd)
{
    return devui_backoff_uniform(period_ms / 2u, period_ms / 2u * 3u, rnd);
}

uint32_t devui_backoff_closed(devui_backoff_t *b, uint64_t now_ms, uint16_t code, uint32_t retry_after_ms,
                              uint32_t rnd)
{
    bool healthy = b->connected_at != 0 && now_ms >= b->connected_at &&
                   now_ms - b->connected_at >= DEVUI_BACKOFF_HEALTHY_MS;
    b->connected_at = 0;
    if (healthy) {
        b->failures = 0;
    }
    switch (code) {
    case DEVUI_CODE_REVOKED:
    case DEVUI_CODE_BLOCKED:
        return periodic(DEVUI_BACKOFF_HOURLY_MS, rnd);
    case DEVUI_CODE_UNLINKED:
        /* unlinked by the cloud: the device is back in the limbo with the same key, ready to pair again, so it comes
         * back with the normal backoff, not in about an hour (decision of 15/10) */
        return normal_delay(b, rnd); /* 4410: a normal failure */
    case DEVUI_CODE_VERSION:
        return periodic(DEVUI_BACKOFF_DAILY_MS, rnd);
    case DEVUI_CODE_TRY_LATER:
    case DEVUI_CODE_QUOTA:
        if (retry_after_ms != 0) {
            return retry_after_ms;
        }
        return normal_delay(b, rnd);
    case DEVUI_CODE_RESTARTING:
        /* drain: reconnect inside the server window, without counting a failure */
        return devui_backoff_uniform(0, b->window_ms, rnd);
    default:
        return normal_delay(b, rnd);
    }
}

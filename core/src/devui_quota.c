#include "devui/devui_quota.h"

#include <string.h>

void devui_quota_init(devui_quota_t *q)
{
    memset(q, 0, sizeof *q);
}

void devui_quota_set(devui_quota_t *q, uint32_t msgs_per_s, uint32_t bytes_per_s)
{
    if (q->msgs_per_s != msgs_per_s || q->bytes_per_s != bytes_per_s) {
        q->msgs_per_s = msgs_per_s;
        q->bytes_per_s = bytes_per_s;
        q->msg_tokens = (uint64_t)msgs_per_s * 1000u;
        q->byte_tokens = (uint64_t)bytes_per_s * 1000u;
    }
}

static void refill(uint64_t *tokens, uint32_t per_s, uint64_t elapsed_ms)
{
    uint64_t cap = (uint64_t)per_s * 1000u; /* a burst of one second */
    uint64_t add = elapsed_ms * per_s;      /* thousandths: per_s per 1000 ms */
    *tokens = *tokens + add > cap ? cap : *tokens + add;
}

bool devui_quota_take(devui_quota_t *q, uint64_t now_ms, size_t bytes)
{
    uint64_t need = (uint64_t)bytes * 1000u;
    if (q->started && now_ms > q->last_ms) {
        refill(&q->msg_tokens, q->msgs_per_s, now_ms - q->last_ms);
        refill(&q->byte_tokens, q->bytes_per_s, now_ms - q->last_ms);
    }
    q->started = true;
    q->last_ms = now_ms;
    if ((q->msgs_per_s != 0 && q->msg_tokens < 1000u) || (q->bytes_per_s != 0 && q->byte_tokens < need)) {
        return false;
    }
    if (q->msgs_per_s != 0) {
        q->msg_tokens -= 1000u;
    }
    if (q->bytes_per_s != 0) {
        q->byte_tokens -= need;
    }
    return true;
}

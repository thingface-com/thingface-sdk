/* Local quota of the device's sends (F1 T2.2, scope §6.8, D8): a token bucket for messages and one for bytes per
 * second, with the QUOTA_MSGS_PER_S and QUOTA_BYTES_PER_S of the HELLO_ACK and PARAMS. A send above them is refused
 * here, with a local error, before the gateway would answer 4429. Pure: the caller gives the time and keeps the lock. */
#ifndef DEVUI_QUOTA_H
#define DEVUI_QUOTA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t msgs_per_s;  /* 0 = no quota */
    uint32_t bytes_per_s; /* 0 = no quota */
    uint64_t msg_tokens;  /* thousandths of a message */
    uint64_t byte_tokens; /* thousandths of a byte */
    uint64_t last_ms;
    bool started;
} devui_quota_t;

void devui_quota_init(devui_quota_t *q);
/* New limits (0 = none); each bucket starts full, holding one second of its rate. */
void devui_quota_set(devui_quota_t *q, uint32_t msgs_per_s, uint32_t bytes_per_s);
/* One message of `bytes`: true, and spent, if both buckets hold it now; false and nothing spent otherwise. */
bool devui_quota_take(devui_quota_t *q, uint64_t now_ms, size_t bytes);

#endif

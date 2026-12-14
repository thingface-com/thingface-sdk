/* The samples of the "Painel ao vivo" example and the state the board sends (amostras.h). */
#include "amostras.h"

#include <stdio.h>
#include <string.h>

void am_add(am_history_t *h, am_sample_t s)
{
    s.seq = h->count + 1u;
    h->s[h->count % AM_HISTORY] = s;
    h->count++;
}

/* One sample at b (cap bytes): its length, or -1 when it does not fit. */
static int sample_json(const am_sample_t *s, char *b, size_t cap)
{
    char rssi[8] = "null", temp[8] = "null";
    int n;
    if (s->rssi != AM_NO_READING) {
        snprintf(rssi, sizeof rssi, "%d", (int)s->rssi);
    }
    if (s->temp_dc != AM_NO_READING) {
        snprintf(temp, sizeof temp, "%d", (int)s->temp_dc);
    }
    n = snprintf(b, cap, "{\"seq\":%lu,\"uptime_s\":%lu,\"heap\":%lu,\"heap_min\":%lu,\"rssi\":%s,\"temp_dc\":%s}",
                 (unsigned long)s->seq, (unsigned long)s->uptime_s, (unsigned long)s->heap,
                 (unsigned long)s->heap_min, rssi, temp);
    return n > 0 && (size_t)n < cap ? n : -1;
}

int am_state_json(const am_history_t *h, const am_settings_t *st, bool with_history, char *buf, size_t cap)
{
    uint32_t first, i;
    size_t n;
    int k = snprintf(buf, cap, "{\"periodo_ms\":%lu,\"ao_vivo\":%s,\"perdidas\":%lu,\"%s\":%s",
                     (unsigned long)st->periodo_ms, st->ao_vivo ? "true" : "false", (unsigned long)st->perdidas,
                     with_history ? "historico" : "amostra", with_history ? "[" : "");
    if (k < 0 || (size_t)k >= cap) {
        return -1;
    }
    n = (size_t)k;
    if (with_history) {
        first = h->count > AM_HISTORY ? h->count - AM_HISTORY : 0u;
    } else {
        first = h->count > 0u ? h->count - 1u : 0u;
    }
    for (i = first; i < h->count; i++) {
        if (with_history && i > first) {
            if (n + 1u >= cap) {
                return -1;
            }
            buf[n++] = ',';
        }
        k = sample_json(&h->s[i % AM_HISTORY], buf + n, cap - n);
        if (k < 0) {
            return -1;
        }
        n += (size_t)k;
    }
    k = snprintf(buf + n, cap - n, "%s}", with_history ? "]" : (h->count == 0u ? "null" : ""));
    if (k < 0 || n + (size_t)k >= cap) {
        return -1;
    }
    return (int)(n + (size_t)k);
}

bool am_pending_add(am_pending_t *p, uint16_t session)
{
    unsigned i;
    for (i = 0; i < p->n; i++) {
        if (p->session[i] == session) {
            return true;
        }
    }
    if (p->n >= AM_PENDING) {
        return false;
    }
    p->session[p->n++] = session;
    return true;
}

void am_pending_remove(am_pending_t *p, uint16_t session)
{
    unsigned i;
    for (i = 0; i < p->n; i++) {
        if (p->session[i] == session) {
            p->session[i] = p->session[--p->n];
            return;
        }
    }
}

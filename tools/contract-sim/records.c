#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "records.h"

#include "os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The record's head (docs/contrato.md): its whole size at 2, the series at 4, the number at 8; little endian. */
static uint32_t le(const uint8_t *p, unsigned n)
{
    uint32_t v = 0;
    while (n-- > 0) {
        v = v << 8 | p[n];
    }
    return v;
}

typedef struct {
    uint32_t series, number;
    long at;
    uint16_t size;
} rec_t;

static struct {
    os_mutex_t *mu;
    os_cond_t *asked;
    os_thread_t *thread;
    FILE *f;
    char pos_path[700];
    rec_t *r;
    size_t n, cap, answered; /* the records of the file, and how many of them the cloud answered for */
    uint32_t slow_ms;
    bool want, stop;
    devui_history_t w;
    records_count_t c;
} s;

static bool add(uint32_t series, uint32_t number, long at, uint16_t size)
{
    if (s.n == s.cap) {
        size_t cap = s.cap != 0 ? s.cap * 2u : 1024u;
        rec_t *r = (rec_t *)realloc(s.r, cap * sizeof *r);
        if (r == NULL) {
            return false;
        }
        s.r = r;
        s.cap = cap;
    }
    s.r[s.n].series = series;
    s.r[s.n].number = number;
    s.r[s.n].at = at;
    s.r[s.n].size = size;
    s.n++;
    return true;
}

static void keep_pos(void)
{
    char b[24];
    int n = snprintf(b, sizeof b, "%lu\n", (unsigned long)s.answered);
    (void)os_write_file(s.pos_path, b, (size_t)n);
}

/* The first record to give (§5: in the order they were kept). */
static size_t find(uint32_t series, uint32_t after)
{
    size_t i;
    if (series == 0) {
        return s.answered;
    }
    for (i = s.n; i > 0; i--) { /* the newest are the ones asked for */
        const rec_t *r = &s.r[i - 1];
        if (r->series == series && (int32_t)(r->number - after) <= 0) {
            return i;
        }
    }
    return s.answered;
}

static void give(const devui_history_t *w)
{
    static uint8_t b[65536];
    size_t i, len = 0, used = 0, values = 0;
    unsigned long count = 0;
    devui_err_t rc;
    os_mutex_lock(s.mu);
    for (i = find(w->series, w->number); i < s.n; i++, count++) {
        const rec_t *r = &s.r[i];
        values += r->size - DEVUI_HISTORY_RECORD_HEADER + 2u;
        if (len + r->size > sizeof b || (count != 0 && values > w->bytes)) {
            break;
        }
        if (fseek(s.f, r->at, SEEK_SET) != 0 || fread(b + len, 1, r->size, s.f) != r->size) {
            printf("store error: read\n");
            break;
        }
        len += r->size;
    }
    os_mutex_unlock(s.mu);
    rc = devui_history_give(w->id, b, len, &used);
    printf("store give after=%lu:%lu records=%lu bytes=%lu used=%lu rc=%x\n", (unsigned long)w->series, (unsigned long)w->number,
           count, (unsigned long)len, (unsigned long)used, (unsigned)rc);
    os_mutex_lock(s.mu);
    for (i = 0; i < used; i += le(b + i + 2, 2)) {
        s.c.given++;
    }
    os_mutex_unlock(s.mu);
}

static void answers(void *arg)
{
    (void)arg;
    os_mutex_lock(s.mu);
    while (!s.stop) {
        devui_history_t w;
        if (!s.want) {
            (void)os_cond_wait_ms(s.asked, s.mu, 1000);
            continue;
        }
        w = s.w;
        s.want = false;
        os_mutex_unlock(s.mu);
        os_sleep_ms(s.slow_ms);
        give(&w);
        os_mutex_lock(s.mu);
    }
    os_mutex_unlock(s.mu);
}

bool records_open(const char *path, uint32_t slow_ms)
{
    uint8_t head[12], *pos = NULL;
    size_t n = 0;
    long at = 0;
    snprintf(s.pos_path, sizeof s.pos_path, "%s.pos", path);
    s.f = fopen(path, "r+b");
    s.f = s.f != NULL ? s.f : fopen(path, "w+b");
    s.mu = os_mutex_new();
    s.asked = os_cond_new();
    if (s.f == NULL || s.mu == NULL || s.asked == NULL) {
        return false;
    }
    s.slow_ms = slow_ms;
    /* what earlier runs left; a record cut by a power loss is the last one, and the next is written over it */
    while (fseek(s.f, at, SEEK_SET) == 0 && fread(head, 1, sizeof head, s.f) == sizeof head) {
        const uint16_t size = (uint16_t)le(head + 2, 2);
        uint8_t last;
        if (size < DEVUI_HISTORY_RECORD_HEADER || fseek(s.f, at + size - 1, SEEK_SET) != 0 || fread(&last, 1, 1, s.f) != 1 ||
            !add(le(head + 4, 4), le(head + 8, 4), at, size)) {
            break;
        }
        at += size;
    }
    if (os_read_file(s.pos_path, &pos, &n, 100) == OS_OK && n > 0) {
        pos[n - 1] = '\0';
        s.answered = (size_t)strtoul((const char *)pos, NULL, 10);
    }
    free(pos);
    s.answered = s.answered > s.n ? s.n : s.answered;
    printf("store open records=%lu answered=%lu\n", (unsigned long)s.n, (unsigned long)s.answered);
    s.thread = os_thread_start(answers, NULL);
    return s.thread != NULL;
}

void records_event(const devui_event_t *ev)
{
    const devui_history_t *h = ev->history;
    if (s.f == NULL || h == NULL) {
        return;
    }
    os_mutex_lock(s.mu);
    if (ev->type == DEVUI_EV_HISTORY_SAMPLE) {
        const long at = s.n > 0 ? s.r[s.n - 1].at + s.r[s.n - 1].size : 0;
        if (fseek(s.f, at, SEEK_SET) != 0 || fwrite(h->record, 1, h->len, s.f) != h->len || fflush(s.f) != 0 ||
            !add(h->series, h->number, at, (uint16_t)h->len)) {
            printf("store error: write\n");
        } else {
            s.c.kept++;
        }
    } else if (ev->type == DEVUI_EV_HISTORY_WANT) {
        s.w = *h;
        s.want = true;
        os_cond_broadcast(s.asked);
    } else {
        const size_t was = s.answered, now = find(h->series, h->number);
        if (now > was) {
            s.answered = now;
            *(h->stored ? &s.c.stored : &s.c.refused) += (unsigned long)(now - was);
            keep_pos();
        }
    }
    os_mutex_unlock(s.mu);
}

void records_count(records_count_t *out)
{
    memset(out, 0, sizeof *out);
    if (s.f != NULL) {
        os_mutex_lock(s.mu);
        *out = s.c;
        out->waiting = (unsigned long)(s.n - s.answered);
        os_mutex_unlock(s.mu);
    }
}

void records_close(void)
{
    if (s.f == NULL) {
        return;
    }
    os_mutex_lock(s.mu);
    s.stop = true;
    os_cond_broadcast(s.asked);
    os_mutex_unlock(s.mu);
    os_thread_join(s.thread);
    (void)fclose(s.f);
    s.f = NULL;
}

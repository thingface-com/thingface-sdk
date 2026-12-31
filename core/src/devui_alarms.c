/* The board's list of alarms on the phones: see devui_alarms.h. */
#include "devui/devui_alarms.h"

#include <string.h>

enum { STEP_GET = 1, STEP_CHECK, STEP_BEGIN, STEP_ADD, STEP_COMMIT };

/* --- the requests' JSON, written into the connection's buffer ----------------------------------------------------- */

typedef struct {
    char *out;
    size_t cap; /* less the NUL's byte */
    size_t pos;
    bool full;
} w_t;

static void put_n(w_t *w, const char *s, size_t n)
{
    if (w->full || n > w->cap - w->pos) {
        w->full = true;
        return;
    }
    memcpy(w->out + w->pos, s, n);
    w->pos += n;
}

static void put(w_t *w, const char *s)
{
    put_n(w, s, strlen(s));
}

static void put_u64(w_t *w, uint64_t v)
{
    char b[20];
    size_t i = sizeof b;
    do {
        b[--i] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0u);
    put_n(w, b + i, sizeof b - i);
}

/* ,"key":"text": the text has no control character (devui_line_ok, devui_route_app_ok), so only the quote and the backslash
 * need an escape. slash: a '/' before it, the one a route came without */
static void put_member(w_t *w, const char *key, const char *text, size_t n, bool slash)
{
    size_t i;
    put(w, ",\"");
    put(w, key);
    put_n(w, "\":\"/", slash ? 4u : 3u);
    for (i = 0; i < n; i++) {
        if (text[i] == '"' || text[i] == '\\') {
            put_n(w, "\\", 1);
        }
        put_n(w, text + i, 1);
    }
    put_n(w, "\"", 1);
}

/* the length of s up to max + 1: a longer one is refused without being read whole */
static size_t len_to(const char *s, size_t max)
{
    size_t n = 0;
    while (s != NULL && n <= max && s[n] != '\0') {
        n++;
    }
    return n;
}

static bool line_ok(const char *s, size_t n)
{
    size_t chars = 0;
    return devui_line_ok((const uint8_t *)s, n, 4u * DEVUI_ALARM_TEXT_MAX, &chars) && chars <= DEVUI_ALARM_TEXT_MAX;
}

/* One alarm into w; false when it breaks a rule (nothing said of w). */
static bool put_alarm(w_t *w, const devui_conn_alarm_t *a)
{
    size_t id = len_to(a->id, DEVUI_ALARM_ID_MAX), text = len_to(a->text, 4u * DEVUI_ALARM_TEXT_MAX);
    size_t note = len_to(a->note, 4u * DEVUI_ALARM_TEXT_MAX), route = len_to(a->route, DEVUI_ROUTE_MAX), i;
    bool slash = false;
    if (id == 0u || id > DEVUI_ALARM_ID_MAX || !line_ok(a->text, text) || (note != 0u && !line_ok(a->note, note)) ||
        (route != 0u && !devui_route_app_ok((const uint8_t *)a->route, route, &slash))) {
        return false;
    }
    for (i = 0; i < id; i++) {
        if (!((a->id[i] >= 'a' && a->id[i] <= 'z') || (a->id[i] >= '0' && a->id[i] <= '9') || a->id[i] == '-')) {
            return false;
        }
    }
    if (a->at != 0 ? a->at < 0 || a->days != 0u : a->days == 0u || a->days > 0x7Fu || a->hour > 23u || a->minute > 59u) {
        return false; /* one instant, or a time and its days: never both, nor none */
    }
    put(w, "{\"id\":\"");
    put_n(w, a->id, id);
    put_n(w, "\"", 1);
    put_member(w, "text", a->text, text, false);
    if (note != 0u) {
        put_member(w, "note", a->note, note, false);
    }
    if (a->at != 0) {
        put(w, ",\"at\":");
        put_u64(w, (uint64_t)a->at);
    } else {
        char t[5];
        const char *sep = ",\"days\":[";
        t[0] = (char)('0' + a->hour / 10u);
        t[1] = (char)('0' + a->hour % 10u);
        t[2] = ':';
        t[3] = (char)('0' + a->minute / 10u);
        t[4] = (char)('0' + a->minute % 10u);
        put_member(w, "time", t, sizeof t, false);
        for (i = 0; i < 7u; i++) {
            if ((a->days >> i) & 1u) {
                put(w, sep);
                put_u64(w, i + 1u);
                sep = ",";
            }
        }
        put_n(w, "]", 1);
    }
    if (route != 0u) {
        put_member(w, "route", a->route, route, slash);
    }
    put_n(w, "}", 1);
    return true;
}

/* --- the answers' JSON -------------------------------------------------------------------------------------------- */

static const char *blanks(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) {
        p++;
    }
    return p;
}

/* p at a value: the byte after it, or NULL when the text ends first */
static const char *skip(const char *p, const char *end)
{
    size_t depth = 0;
    bool in_str = false;
    for (; p < end; p++) {
        if (in_str) {
            if (*p == '\\') {
                if (++p >= end) {
                    return NULL;
                }
            } else if (*p == '"') {
                in_str = false;
                if (depth == 0u) {
                    return p + 1;
                }
            }
        } else if (*p == '"') {
            in_str = true;
        } else if (*p == '{' || *p == '[') {
            depth++;
        } else if (*p == '}' || *p == ']') {
            if (depth == 0u) {
                return p; /* the end of a number, a true, a null */
            }
            if (--depth == 0u) {
                return p + 1;
            }
        } else if (depth == 0u && *p == ',') {
            return p;
        }
    }
    return NULL;
}

/* The value of the member key at the first level of the object in (n bytes, no NUL): its first byte, and *vn; or NULL. */
static const char *member(const char *in, size_t n, const char *key, size_t *vn)
{
    const char *end, *p;
    size_t kn = strlen(key);
    if (in == NULL) {
        return NULL;
    }
    end = in + n;
    p = blanks(in, end);
    if (p >= end || *p != '{') {
        return NULL;
    }
    p = blanks(p + 1, end);
    while (p < end && *p == '"') {
        const char *k = p + 1, *after = skip(p, end), *v;
        if (after == NULL) {
            return NULL;
        }
        v = blanks(after, end);
        if (v >= end || *v != ':') {
            return NULL;
        }
        v = blanks(v + 1, end);
        p = skip(v, end);
        if (p == NULL) {
            return NULL;
        }
        if ((size_t)(after - 1 - k) == kn && memcmp(k, key, kn) == 0) {
            *vn = (size_t)(p - v);
            return v;
        }
        p = blanks(p, end);
        if (p < end && *p == ',') {
            p = blanks(p + 1, end);
        }
    }
    return NULL;
}

/* A whole number up to 2^32 - 1. */
static bool number(const char *in, size_t n, const char *key, uint32_t *out)
{
    size_t vn = 0, i;
    const char *v = member(in, n, key, &vn);
    uint64_t x = 0;
    for (i = 0; v != NULL && i < vn && v[i] >= '0' && v[i] <= '9' && x <= 0xFFFFFFFFu; i++) {
        x = x * 10u + (uint64_t)(v[i] - '0');
    }
    if (v == NULL || i == 0u || x > 0xFFFFFFFFu || blanks(v + i, v + vn) != v + vn) {
        return false;
    }
    *out = (uint32_t)x;
    return true;
}

static bool tag_ok(const char *s, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        char ch = s[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) {
            return false;
        }
    }
    return n <= DEVUI_ALARMS_TAG_MAX;
}

/* A string of the answer into out (cap bytes, NUL included), only with the characters of a tag; "" for any other. */
static void word(const char *in, size_t n, const char *key, char *out, size_t cap)
{
    size_t vn = 0;
    const char *v = member(in, n, key, &vn);
    out[0] = '\0';
    if (v != NULL && vn >= 2u && v[0] == '"' && vn - 2u < cap && tag_ok(v + 1, vn - 2u)) {
        memcpy(out, v + 1, vn - 2u);
        out[vn - 2u] = '\0';
    }
}

/* --- the sequence --------------------------------------------------------------------------------------------------- */

static void on_answer(void *ctx, const devui_conn_db_result_t *r);

static void finish(devui_conn_alarms_t *a, devui_conn_alarms_result_t *r)
{
    void (*done)(void *, const devui_conn_alarms_result_t *) = a->done;
    done(a->ctx, r); /* last: the struct may be gone after it */
}

static void result_init(devui_conn_alarms_result_t *r, uint8_t status)
{
    memset(r, 0, sizeof *r);
    r->status = status;
    r->bad = DEVUI_ALARMS_NONE;
    r->tag = "";
}

/* op with the members of more (an object's text, or NULL) */
static int ask(devui_conn_alarms_t *a, const char *op, const char *more)
{
    devui_db_req_t q;
    int n;
    memset(&q, 0, sizeof q);
    q.scope = DEVUI_DB_DEVICE; /* the scope and the table are ignored (§3) */
    q.op = op;
    q.table = "alarms";
    q.more = more;
    n = devui_db_compose(NULL, 0, &q);
    if (n < 0) {
        return n;
    }
    if (a->room != NULL && !a->room(a->ctx, DEVUI_CONN_TXQ_HDR + 3u + (size_t)n)) {
        return DEVUI_ERR_QUEUE_FULL;
    }
    return devui_conn_db(a->c, &q, on_answer, a);
}

/* what devui_db_compose writes around the members: only its length, no text in the RAM of the ESP8266 */
#define AROUND (sizeof "{\"op\":\"alarms_add\",\"table\":\"alarms\",\"scope\":\"device\",}" - 1u)

/* The next alarms, as many as fit: up to 16, the connection's buffer and an empty send queue. *bad: the one refused. */
static int ask_add(devui_conn_alarms_t *a, uint16_t *bad)
{
    static const char head[] = "{\"list\":\"";
    w_t w;
    size_t most = DEVUI_CONN_TXQ - DEVUI_CONN_TXQ_HDR - 3u;
    most = (most > DEVUI_DB_QUERY_MAX ? DEVUI_DB_QUERY_MAX : most) - AROUND + 2u; /* its braces are not sent */
    w.out = (char *)a->c->txbuf;
    w.cap = most > DEVUI_CONN_CTLBUF - 1u ? DEVUI_CONN_CTLBUF - 1u : most;
    w.pos = 0;
    w.full = false;
    put(&w, head);
    put(&w, a->list);
    put(&w, "\",\"alarms\":[");
    w.cap -= 2u; /* the end's */
    a->batch = 0;
    while (a->batch < DEVUI_ALARMS_BATCH && a->next + a->batch < a->n) {
        devui_conn_alarm_t one;
        size_t before = w.pos;
        uint16_t i = (uint16_t)(a->next + a->batch);
        memset(&one, 0, sizeof one);
        *bad = i;
        if (!a->alarm(a->ctx, i, &one) ||
            memcmp(w.out, head, sizeof head - 1u) != 0) { /* the app called the SDK in it, which wrote over the buffer */
            return DEVUI_ERR_INVALID;
        }
        if (a->batch > 0u) {
            put_n(&w, ",", 1);
        }
        if (!put_alarm(&w, &one)) {
            return DEVUI_ERR_INVALID;
        }
        if (w.full) {
            if (a->batch == 0u) {
                return DEVUI_ERR_TOO_LARGE;
            }
            w.pos = before; /* in the next request */
            break;
        }
        a->batch++;
    }
    *bad = DEVUI_ALARMS_NONE;
    w.full = false;
    w.cap += 2u;
    put(&w, "]}");
    w.out[w.pos] = '\0';
    return ask(a, "alarms_add", w.out);
}

static int step(devui_conn_alarms_t *a, uint16_t *bad)
{
    char b[96];
    w_t w;
    *bad = DEVUI_ALARMS_NONE;
    w.out = b;
    w.cap = sizeof b - 1u;
    w.pos = 0;
    w.full = false;
    switch (a->step) {
    case STEP_BEGIN:
        put(&w, "{\"n\":");
        put_u64(&w, a->n);
        put(&w, "}");
        b[w.pos] = '\0';
        return ask(a, "alarms_begin", b);
    case STEP_ADD: return ask_add(a, bad);
    case STEP_COMMIT:
        put(&w, "{\"list\":\"");
        put(&w, a->list);
        put(&w, "\"");
        if (a->tag[0] != '\0') {
            put_member(&w, "tag", a->tag, strlen(a->tag), false);
        }
        put(&w, "}");
        b[w.pos] = '\0';
        return ask(a, "alarms_commit", b);
    default: return ask(a, "alarms_get", NULL);
    }
}

/* Again after ms, within the list's time. */
static bool wait_for(devui_conn_alarms_t *a, uint32_t ms)
{
    uint64_t now = a->c->hal.clock.now_ms(a->c->hal.clock.ctx);
    if (now + ms > a->give_up || devui_conn_db_wait(a->c, ms, on_answer, a) != DEVUI_OK) {
        return false;
    }
    a->waiting = true;
    return true;
}

/* The step a->step, from an answer: what stops it here ends the list. */
static void go(devui_conn_alarms_t *a)
{
    devui_conn_alarms_result_t r;
    uint16_t bad;
    int rc = step(a, &bad);
    if (rc == DEVUI_OK ||
        ((rc == DEVUI_ERR_QUEUE_FULL || rc == DEVUI_ERR_DB_SLOTS) && wait_for(a, DEVUI_ALARMS_ROOM_MS))) {
        return;
    }
    result_init(&r, (uint8_t)(rc == DEVUI_ERR_INVALID     ? DEVUI_DB_RESULT_INVALID
                              : rc == DEVUI_ERR_TOO_LARGE ? DEVUI_DB_RESULT_TOO_LARGE
                                                          : DEVUI_DB_RESULT_UNAVAILABLE));
    r.bad = bad;
    finish(a, &r);
}

static void on_answer(void *ctx, const devui_conn_db_result_t *d)
{
    devui_conn_alarms_t *a = (devui_conn_alarms_t *)ctx;
    devui_conn_alarms_result_t r;
    char tag[DEVUI_ALARMS_TAG_MAX + 1u];
    uint32_t v = 0;
    if (a->waiting) { /* the wait ended, or the connection did: then the step says so */
        a->waiting = false;
        go(a);
        return;
    }
    if (d->status == DEVUI_DB_RESULT_LIMIT && a->step != STEP_GET &&
        wait_for(a, d->retry_after_ms != 0u ? d->retry_after_ms : DEVUI_ALARMS_LIMIT_MS)) {
        return; /* nothing was done: the same step again */
    }
    result_init(&r, d->status);
    r.result = d->result;
    r.answer = d->answer;
    r.len = d->len;
    r.retry_after_ms = d->retry_after_ms;
    r.error_code = d->error_code;
    if (d->status != DEVUI_DB_RESULT_OK) {
        finish(a, &r);
        return;
    }
    switch (a->step) {
    case STEP_GET:
    case STEP_CHECK:
        word(d->answer, d->len, "tag", tag, sizeof tag);
        if (number(d->answer, d->len, "version", &r.version) && number(d->answer, d->len, "n", &v) && v <= 0xFFFFu) {
            r.n = (uint16_t)v;
        } else {
            r.version = 0;
        }
        if (a->step == STEP_GET || (r.version != 0u && r.n == a->n && strcmp(tag, a->tag) == 0)) {
            r.tag = tag;
            finish(a, &r);
            return;
        }
        a->step = STEP_BEGIN;
        break;
    case STEP_BEGIN:
        word(d->answer, d->len, "list", a->list, sizeof a->list);
        if (strlen(a->list) != DEVUI_DB_ID_LEN) {
            r.status = DEVUI_DB_STATUS_ERROR; /* not an answer of §3 */
            finish(a, &r);
            return;
        }
        a->step = (uint8_t)(a->n > 0u ? STEP_ADD : STEP_COMMIT);
        break;
    case STEP_ADD:
        a->next = (uint16_t)(a->next + a->batch);
        if (number(d->answer, d->len, "have", &v) && v != a->next) {
            r.status = DEVUI_DB_RESULT_UNAVAILABLE; /* the cloud's list is not this one any more: from the start, later */
            finish(a, &r);
            return;
        }
        if (a->next >= a->n) {
            a->step = STEP_COMMIT;
        }
        break;
    default:
        r.sent = true;
        r.n = a->n;
        r.tag = a->tag;
        (void)number(d->answer, d->len, "version", &r.version);
        (void)number(d->answer, d->len, "phones", &r.phones);
        finish(a, &r);
        return;
    }
    go(a);
}

static int start(devui_conn_t *c, devui_conn_alarms_t *a, uint8_t first)
{
    uint16_t bad;
    if (c->cfg.vault) {
        return DEVUI_ERR_UNSUPPORTED;
    }
    a->c = c;
    a->give_up = c->hal.clock.now_ms(c->hal.clock.ctx) + DEVUI_ALARMS_GIVE_UP_MS;
    a->next = 0;
    a->batch = 0;
    a->waiting = false;
    a->list[0] = '\0';
    a->step = first;
    return step(a, &bad);
}

int devui_conn_alarms_set(devui_conn_t *c, devui_conn_alarms_t *a, uint16_t n, const char *tag)
{
    size_t len = len_to(tag, DEVUI_ALARMS_TAG_MAX);
    if (n > DEVUI_ALARMS_MAX || (n > 0u && a->alarm == NULL) || a->done == NULL || !tag_ok(tag, len)) {
        return DEVUI_ERR_INVALID;
    }
    a->n = n;
    if (len > 0u) {
        memcpy(a->tag, tag, len);
    }
    a->tag[len] = '\0';
    return start(c, a, (uint8_t)(len > 0u ? STEP_CHECK : STEP_BEGIN));
}

int devui_conn_alarms_get(devui_conn_t *c, devui_conn_alarms_t *a)
{
    if (a->done == NULL) {
        return DEVUI_ERR_INVALID;
    }
    a->n = 0;
    a->tag[0] = '\0';
    return start(c, a, STEP_GET);
}

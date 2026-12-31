#include "devui/devui_contract.h"

#include <string.h>

#include "devui/devui_proto.h"
#include "devui/devui_thing.h"

/* The engine of the binary contract (contrato-1.md, P95): the rules of who calls it are in the header.
 *
 * Two copies of the screen's fields, each field in a fixed place: the image (what publish() last brought) and the base
 * (what the pages were last sent). A bit per field, `dirty`, says that the base holds a value that was built into a
 * message nobody took: it counts as changed. A list, which only a schema of format 2 has, is there as in the state's struct,
 * and what the pages are sent of it is its items that changed, by that schema's codec (devui_schema.h).
 *
 * The ring of samples is a queue of segments, one after the other in the contract's memory, round its end: a header
 * (start u48, monotonic ms | period u32 | count u16) and the samples, each in the place of the longest. The numbers run
 * on from segment to segment, and so does the time inside one. The version and the owner are not in it: a new owner
 * empties the ring, and a new version is a new boot. */

#define CLOUD DEVUI_CONTRACT_CLOUD
/* every bit but these, of a constant: a plain cast of ~x is a warning of Visual C++ (C4310), an error in its build */
#define BUT(bits) ((uint8_t)(0xFFu & ~(unsigned)(bits)))
#define BOARD DEVUI_CONTRACT_LOCAL /* not "LOCAL", which the ESP8266's c_types.h has */

#define WHOLE_GAP_MS 300u     /* between two whole states (§7) */
#define WANT_GAP_MS 1000u     /* and for one that was asked for */
#define REFUSED_MS 1000u      /* before trying again a queue that refused */
#define SAMPLE_WAIT_MS 200u   /* the screen waits this long for the publish() that brings the sample of its instant */
#define RETRY_MS 10000u       /* a `retry` with no RETRY_AFTER_MS (§5) */
#define QUOTA_MS 600000u      /* a `quota` */
#define ANNOUNCE_MS 86400000u /* CONTRACT again, before `when` goes round */
#define ASK_AGAIN_MS 10000u   /* an app that did not answer */
#define CONFIRM_MS 60000u     /* the cloud confirms at least this often (§5) */
#define UNANSWERED_MS 180000u /* with no answer at all for this long, what went goes again: three times that */
#define SEGMENT 12u
#define SEGMENT_RULE 16u /* a segment in the rule of the memory (§1.2) */
#define BLOCK_HEAD 27u
#define SAMPLE_HEAD 10u
#define RECORD DEVUI_CONTRACT_RECORD_HEADER
#define NUMBER_NEAR_END 0xFFFF0000u

/* Out of the function that calls it: its buffers are on the stack only while it runs, and not under the screen's message too, the
 * deepest there is here (the ESP8266 has 4 KB of stack). */
#if defined(__GNUC__)
#define APART __attribute__((noinline))
#else
#define APART
#endif

/* TLVs of CONTRACT up (§4) */
#define TLV_CONTRACT_ID 0x85u
#define TLV_HISTORY_BASE 0x86u
#define TLV_HISTORY_LIMITS 0x87u
#define TLV_CONTRACT_FORMAT 0x8Eu /* contrato-2.md, §6 */

enum { KIND_NONE = 0, KIND_SAME, KIND_CHANGED, KIND_WHOLE };
enum { DIFF_ANY = 1, DIFF_OWN = 2, DIFF_URGENT = 4 }; /* OWN: a field that no sample carries */
enum {
    F_ACTIVE = 0x01,
    F_ANNOUNCE = 0x02,
    F_SAMPLES = 0x04, /* up to f_last of f_series */
    F_BLOCK = 0x08,
    F_RESTART = 0x10,
    F_CONFIRM = 0x20,
    F_SLOT = 0x40,  /* it used an instant of the screen's grid */
    F_COMMON = 0x80 /* the sample carries the common fields to the pages */
};
enum { HOLD_NONE = 0, HOLD_RETRY, HOLD_QUOTA };
enum { FLUSH_NONE = 0, FLUSH_WANTED, FLUSH_SENT };

/* ---- fields -------------------------------------------------------------------------------------------------------- */

static devui_contract_field_t field_at(const devui_contract_t *c, uint16_t i)
{
    devui_contract_field_t f;
    DEVUI_CONTRACT_READ(&f, c->fields + i);
    return f;
}

/* On the wire, at its longest (§1.1). */
static uint32_t wire_max(const devui_contract_field_t *f)
{
    switch (f->type) {
    case DEVUI_CT_BOOL:
    case DEVUI_CT_ENUM:
    case DEVUI_CT_INT8:
    case DEVUI_CT_UINT8:
        return 1;
    case DEVUI_CT_INT16:
    case DEVUI_CT_UINT16:
    case DEVUI_CT_DECIMAL:
    case DEVUI_CT_COUNTDOWN:
        return 2;
    case DEVUI_CT_TEXT:
        return 1u + f->max;
    case DEVUI_CT_BYTES:
        return 2u + f->max;
    default:
        return 4;
    }
}

/* Its place in the image: as on the wire, but for the COUNTDOWN, which is an instant there, and a list. */
static uint32_t slot_size(const devui_contract_field_t *f)
{
    return f->type == DEVUI_CT_COUNTDOWN ? 4u : f->type == DEVUI_CT_LIST ? f->scale : wire_max(f);
}

/* The bytes in use of a value in its place, or in a sample. */
static uint32_t width(const devui_contract_field_t *f, const uint8_t *p)
{
    if (f->type == DEVUI_CT_TEXT) {
        return 1u + p[0];
    }
    return f->type == DEVUI_CT_BYTES ? 2u + devui_get_u16(p) : slot_size(f);
}

/* The bytes of s, up to max, that are whole characters of UTF-8: a text is cut where one starts (§1.1), and before
 * anything that is not one, as what a snprintf cut short: the page would refuse the message. */
static uint32_t text_len(const uint8_t *s, uint32_t max)
{
    uint32_t n = 0;
    while (n <= max && s[n] != 0) {
        const uint8_t b = s[n];
        uint32_t more = 0;
        uint8_t low = 0x80, high = 0xBF;
        if (b >= 0xC2 && b <= 0xDF) {
            more = 1;
        } else if (b >= 0xE0 && b <= 0xEF) {
            more = 2;
            low = b == 0xE0 ? 0xA0 : 0x80;
            high = b == 0xED ? 0x9F : 0xBF;
        } else if (b >= 0xF0 && b <= 0xF4) {
            more = 3;
            low = b == 0xF0 ? 0x90 : 0x80;
            high = b == 0xF4 ? 0x8F : 0xBF;
        } else if (b >= 0x80) {
            return n;
        }
        if (n + 1u + more > max) {
            return n;
        }
        for (uint32_t i = 1; i <= more; i++) {
            if (s[n + i] < low || s[n + i] > high) {
                return n;
            }
            low = 0x80;
            high = 0xBF;
        }
        n += 1u + more;
    }
    return n;
}

/* round(v * scale), the half away from zero, within +-top (§1.1) */
static int32_t scaled(double v, uint32_t scale, int32_t top)
{
    const double x = v * (double)scale;
    const double a = x < 0 ? -x : x;
    const int32_t w = a < (double)top ? (int32_t)(a + 0.5) : top;
    return x < 0 ? -w : w;
}

/* A value of the state: up to 4 bytes of its own, and then `len` that stay in the state. */
typedef struct {
    uint8_t head[4];
    uint8_t head_len;
    const uint8_t *data;
    uint32_t len;
} piece_t;

static void encode(const devui_contract_field_t *f, const void *state, uint32_t now_s, piece_t *out)
{
    const uint8_t *p = (const uint8_t *)state + f->offset;
    uint32_t w = 0;
    out->data = NULL;
    out->len = 0;
    out->head_len = (uint8_t)(f->type == DEVUI_CT_TEXT || f->type == DEVUI_CT_BYTES ? f->type - DEVUI_CT_TEXT + 1u : slot_size(f));
    switch (f->type) {
    case DEVUI_CT_BOOL:
        w = p[0] != 0 ? 1u : 0u;
        break;
    case DEVUI_CT_INT16:
    case DEVUI_CT_UINT16: {
        uint16_t v;
        memcpy(&v, p, sizeof v);
        w = v;
        break;
    }
    case DEVUI_CT_FLOAT: {
        float v;
        memcpy(&v, p, sizeof v);
        memcpy(&w, p, sizeof w);
        if (v != v) {
            w = 0x7FC00000u; /* one null only */
        }
        break;
    }
    case DEVUI_CT_DECIMAL: {
        float v;
        memcpy(&v, p, sizeof v);
        w = v == v ? (uint32_t)scaled((double)v, f->scale, 32767) : (f->flags & DEVUI_CF_NULL) != 0 ? 0x8000u : 0u;
        break;
    }
    case DEVUI_CT_DECIMAL32: {
        double v;
        memcpy(&v, p, sizeof v);
        w = v == v ? (uint32_t)scaled(v, f->scale, 2147483647) : (f->flags & DEVUI_CF_NULL) != 0 ? 0x80000000u : 0u;
        break;
    }
    case DEVUI_CT_IPV4:
        w = devui_get_u32(p);
        break;
    case DEVUI_CT_INT32:
    case DEVUI_CT_UINT32:
        memcpy(&w, p, sizeof w);
        break;
    case DEVUI_CT_COUNTDOWN: { /* the second it ends; 0: it is not counting */
        uint16_t v;
        memcpy(&v, p, sizeof v);
        w = v != 0 ? now_s + v : 0u;
        break;
    }
    case DEVUI_CT_COUNTUP: /* the second it started */
        memcpy(&w, p, sizeof w);
        w = now_s - w;
        break;
    case DEVUI_CT_TEXT:
        out->len = text_len(p, f->max);
        out->data = p;
        w = out->len;
        break;
    case DEVUI_CT_BYTES: {
        uint16_t v;
        memcpy(&v, p, sizeof v);
        out->len = v < f->max ? v : f->max;
        out->data = p + sizeof v;
        w = out->len;
        break;
    }
    case DEVUI_CT_ENUM: /* a value the contract does not have would make every page refuse the whole message */
        w = p[0] < f->max ? p[0] : 0u;
        break;
    case DEVUI_CT_LIST: /* to the image, and only there */
        out->head_len = 0;
        out->data = p;
        out->len = f->scale;
        break;
    default: /* one byte as it is */
        w = p[0];
        break;
    }
    for (uint8_t i = 0; i < out->head_len; i++) {
        out->head[i] = (uint8_t)(w >> (8u * i));
    }
}

/* What a COUNTDOWN in the image still has to go. */
static uint32_t seconds_left(const uint8_t *slot, uint32_t now_s)
{
    const uint32_t end = devui_get_u32(slot), left = end - now_s;
    return end != 0 && left <= 0xFFFFu ? left : 0u; /* past its end it goes round to a huge one */
}

/* Is `now` a change to who was sent `sent`? By the tolerance, from the value sent, never from the last reading. */
static bool value_changed(const devui_contract_field_t *f, const uint8_t *sent, const uint8_t *now, uint32_t now_s)
{
    const uint32_t n = width(f, now);
    int64_t a, b;
    if (width(f, sent) == n && memcmp(sent, now, n) == 0) {
        return false;
    }
    switch (f->type) {
    case DEVUI_CT_COUNTDOWN: /* it passes by itself; a second is the rounding of two clocks */
        a = seconds_left(sent, now_s);
        b = seconds_left(now, now_s);
        return a > b + 1 || b > a + 1;
    case DEVUI_CT_COUNTUP:
        return devui_get_u32(now) - devui_get_u32(sent) + 1u > 2u;
    default:
        break;
    }
    if (f->tolerance == 0) {
        return true;
    }
    switch (f->type) {
    case DEVUI_CT_INT8:
        a = (int8_t)sent[0];
        b = (int8_t)now[0];
        break;
    case DEVUI_CT_UINT8:
        a = sent[0];
        b = now[0];
        break;
    case DEVUI_CT_UINT16:
        a = devui_get_u16(sent);
        b = devui_get_u16(now);
        break;
    case DEVUI_CT_INT16:
    case DEVUI_CT_DECIMAL:
        a = (int16_t)devui_get_u16(sent);
        b = (int16_t)devui_get_u16(now);
        if (f->type == DEVUI_CT_DECIMAL && (a == -32768 || b == -32768)) {
            return true;
        }
        break;
    case DEVUI_CT_UINT32:
        a = devui_get_u32(sent);
        b = devui_get_u32(now);
        break;
    case DEVUI_CT_INT32:
    case DEVUI_CT_DECIMAL32:
        a = (int32_t)devui_get_u32(sent);
        b = (int32_t)devui_get_u32(now);
        if (f->type == DEVUI_CT_DECIMAL32 && (a == INT32_MIN || b == INT32_MIN)) {
            return true;
        }
        break;
    case DEVUI_CT_FLOAT: {
        float x, y, tolerance;
        const uint32_t xw = devui_get_u32(sent), yw = devui_get_u32(now);
        memcpy(&x, &xw, sizeof x);
        memcpy(&y, &yw, sizeof y);
        memcpy(&tolerance, &f->tolerance, sizeof tolerance);
        return !((x > y ? x - y : y - x) < tolerance); /* a null too */
    }
    default:
        return true;
    }
    return (a > b ? a - b : b - a) >= (int64_t)f->tolerance;
}

/* A value of the image to the wire. */
static uint32_t put_wire(const devui_contract_field_t *f, const uint8_t *slot, uint32_t now_s, uint8_t *out)
{
    if (f->type == DEVUI_CT_COUNTDOWN) {
        devui_put_u16(out, (uint16_t)seconds_left(slot, now_s));
        return 2;
    }
    if (f->type == DEVUI_CT_COUNTUP) {
        devui_put_u32(out, now_s - devui_get_u32(slot));
        return 4;
    }
    const uint32_t n = width(f, slot);
    memcpy(out, slot, n);
    return n;
}

/* ---- the memories -------------------------------------------------------------------------------------------------- */

static uint8_t *image(const devui_contract_engine_t *e)
{
    return (uint8_t *)e->c->work;
}

/* p + n, by its address: a schema with nothing on the screen has no memory (work NULL), and C does not define NULL + 0. */
static uint8_t *past(uint8_t *p, size_t n)
{
    return (uint8_t *)((uintptr_t)p + n);
}

static uint8_t *base(const devui_contract_engine_t *e)
{
    return past(image(e), e->image_size);
}

static uint8_t *dirty(const devui_contract_engine_t *e)
{
    return past(base(e), e->image_size);
}

static uint8_t *record(const devui_contract_engine_t *e)
{
    return past(dirty(e), (e->screen_fields + 7u) / 8u);
}

/* Of format 2: its contract is the first member of what the generator writes (devui_thing_contract_t). */
static const devui_schema_t *schema_of(const devui_contract_engine_t *e)
{
    return &((const devui_thing_contract_t *)(const void *)e->c)->def->schema;
}

/* value_changed, of the field i of the contract */
static bool field_changed(const devui_contract_engine_t *e, uint16_t i, const devui_contract_field_t *f, const uint8_t *sent,
                          const uint8_t *now, uint32_t now_s)
{
    if (f->type == DEVUI_CT_LIST) {
        const devui_schema_t *s = schema_of(e);
        return !s->codec()->same(s, i, sent, now);
    }
    return value_changed(f, sent, now, now_s);
}

static bool bit(const uint8_t *mask, uint32_t i)
{
    return (mask[i >> 3] & 1u << (i & 7u)) != 0;
}

static void put_u48(uint8_t *p, uint64_t v)
{
    devui_put_u32(p, (uint32_t)v);
    devui_put_u16(p + 4, (uint16_t)(v >> 32));
}

static uint64_t get_u48(const uint8_t *p)
{
    return devui_get_u32(p) | (uint64_t)devui_get_u16(p + 4) << 32;
}

/* ---- the ring ------------------------------------------------------------------------------------------------------ */

typedef struct {
    uint64_t start;
    uint32_t period;
    uint16_t count;
} segment_t;

static uint32_t ring_at(const devui_contract_engine_t *e, uint32_t at, uint32_t n)
{
    at += n;
    return at >= e->c->history_size ? at - e->c->history_size : at;
}

static uint32_t ring_put(const devui_contract_engine_t *e, uint32_t at, const uint8_t *src, uint32_t n)
{
    uint8_t *h = (uint8_t *)e->c->history;
    const uint32_t tail = e->c->history_size - at, a = n < tail ? n : tail;
    if (a != 0) {
        memcpy(h + at, src, a);
    }
    if (n > a) {
        memcpy(h, src + a, n - a);
    }
    return ring_at(e, at, n);
}

static void ring_get(const devui_contract_engine_t *e, uint32_t at, uint8_t *dst, uint32_t n)
{
    const uint8_t *h = (const uint8_t *)e->c->history;
    const uint32_t tail = e->c->history_size - at, a = n < tail ? n : tail;
    memcpy(dst, h + at, a);
    if (n > a) {
        memcpy(dst + a, h, n - a);
    }
}

static segment_t segment_get(const devui_contract_engine_t *e, uint32_t at)
{
    uint8_t b[SEGMENT];
    segment_t s;
    ring_get(e, at, b, SEGMENT);
    s.start = get_u48(b);
    s.period = devui_get_u32(b + 6);
    s.count = devui_get_u16(b + 10);
    return s;
}

static void segment_put(const devui_contract_engine_t *e, uint32_t at, const segment_t *s)
{
    uint8_t b[SEGMENT];
    put_u48(b, s->start);
    devui_put_u32(b + 6, s->period);
    devui_put_u16(b + 10, s->count);
    (void)ring_put(e, at, b, SEGMENT);
}

static void ring_clear(devui_contract_engine_t *e)
{
    e->first = e->unsent = e->sent_top = e->drain = e->next;
    e->used = e->front = e->last = e->cur = 0;
    e->cur_index = 0;
    e->f_flags &= BUT(F_SAMPLES);
}

/* The oldest n samples out. */
static void ring_drop(devui_contract_engine_t *e, uint32_t n)
{
    const uint32_t size = e->c->sample_max;
    while (n != 0 && e->first != e->next) {
        segment_t s = segment_get(e, e->front);
        const uint32_t k = n < s.count ? n : s.count;
        const bool here = e->cur == e->front;
        uint32_t at, gone = k * size;
        if (k == s.count) {
            gone += SEGMENT;
            at = ring_at(e, e->front, gone);
        } else { /* its header goes to just before the first that stays */
            at = ring_at(e, e->front, gone);
            s.start += (uint64_t)k * s.period;
            s.count = (uint16_t)(s.count - k);
            segment_put(e, at, &s);
            if (e->last == e->front) {
                e->last = at;
            }
        }
        if (here) {
            e->cur = at;
            e->cur_index = (uint16_t)(k == s.count || e->cur_index < k ? 0u : e->cur_index - k);
        }
        if (e->unsent - e->first < k) {
            e->unsent = e->first + k;
        }
        if (e->sent_top - e->first < k) {
            e->sent_top = e->first + k;
        }
        e->front = at;
        e->used -= gone;
        e->first += k;
        n -= k;
    }
    if (e->first == e->next) {
        const uint32_t drain = e->drain;
        const uint8_t flags = e->f_flags;
        ring_clear(e);
        e->drain = drain;
        e->f_flags = flags;
    }
}

/* The cursor past k samples, k no more than the unsent. */
static void ring_advance(devui_contract_engine_t *e, uint32_t k)
{
    e->unsent += k;
    while (k != 0) {
        const segment_t s = segment_get(e, e->cur);
        const uint32_t rest = (uint32_t)s.count - e->cur_index;
        if (k < rest || e->cur == e->last) {
            e->cur_index = (uint16_t)(e->cur_index + (k < rest ? k : rest));
            return;
        }
        k -= rest;
        e->cur = ring_at(e, e->cur, SEGMENT + s.count * (uint32_t)e->c->sample_max);
        e->cur_index = 0;
    }
}

/* Room for one more, the oldest out if need be, and its place. */
static uint32_t ring_push(devui_contract_engine_t *e, uint64_t now)
{
    const uint32_t size = e->c->sample_max, period = e->rates.history_every;
    const uint32_t slack = period / 10u > 1000u ? period / 10u : 1000u;
    segment_t s = {0, 0, 0};
    uint32_t at;
    bool fresh;
    for (;;) {
        fresh = true;
        if (e->first != e->next) {
            s = segment_get(e, e->last);
            const uint64_t due = s.start + (uint64_t)s.count * s.period;
            fresh = s.period != period || s.count == 0xFFFFu || (now > due ? now - due : due - now) > slack;
        }
        if (e->used + size + (fresh ? SEGMENT : 0u) <= e->c->history_size) {
            break;
        }
        ring_drop(e, 1);
        e->dropped++;
    }
    at = ring_at(e, e->front, e->used);
    if (fresh) {
        s.start = now;
        s.period = period;
        s.count = 0;
        e->last = at;
        e->used += SEGMENT;
        at = ring_at(e, at, SEGMENT);
    }
    if (e->unsent == e->next) {
        e->cur = e->last;
        e->cur_index = s.count;
    }
    s.count++;
    segment_put(e, e->last, &s);
    e->used += size;
    return at;
}

/* The place of the first unsent sample. */
static uint32_t ring_cursor(const devui_contract_engine_t *e)
{
    return ring_at(e, e->cur, SEGMENT + e->cur_index * (uint32_t)e->c->sample_max);
}

/* A sample's length, in the ring or (at == UINT32_MAX) in the record. */
static uint32_t sample_len(const devui_contract_engine_t *e, uint32_t at)
{
    uint32_t n = 0;
    if (at == UINT32_MAX) {
        return devui_get_u16(record(e) + 2) - RECORD;
    }
    if (!e->c->sample_variable) {
        return e->c->sample_max;
    }
    for (uint16_t i = 0; i < e->c->field_count; i++) {
        const devui_contract_field_t f = field_at(e->c, i);
        if ((f.flags & DEVUI_CF_HISTORY) != 0) {
            uint8_t b[2] = {0, 0};
            const uint32_t k = f.type == DEVUI_CT_TEXT ? 1u : f.type == DEVUI_CT_BYTES ? 2u : 0u;
            if (k != 0) {
                ring_get(e, ring_at(e, at, n), b, k);
            }
            n += k != 0 ? k + devui_get_u16(b) : wire_max(&f);
        }
    }
    return n;
}

/* ---- the history: when ---------------------------------------------------------------------------------------------- */

static uint32_t unsent(const devui_contract_engine_t *e)
{
    return e->next - e->unsent;
}

static bool has_history(const devui_contract_engine_t *e)
{
    return e->c->sample_max != 0;
}

static bool live(const devui_contract_engine_t *e)
{
    return e->rates.history_live != 0 && e->watch != 0;
}

static bool packed(const devui_contract_engine_t *e)
{
    return (e->rates.send_time | e->rates.send_samples | e->rates.send_bytes) != 0;
}

/* May samples go now? A CONTRACT that is due goes before them. */
static bool history_on(const devui_contract_engine_t *e)
{
    return has_history(e) && e->mode == DEVUI_CONTRACT_MODE_ALL && !e->announce && e->hold == HOLD_NONE;
}

/* The samples of one packet by a limit of the rates (§1.2). */
static uint32_t packet_samples(const devui_contract_rates_t *r, uint32_t sample)
{
    uint32_t n = UINT32_MAX;
    if (r->send_samples != 0) {
        n = r->send_samples;
    }
    if (r->send_time != 0 && r->send_time / r->history_every < n) {
        n = r->send_time / r->history_every;
    }
    if (r->send_bytes != 0 && r->send_bytes / sample < n) {
        n = r->send_bytes / sample;
    }
    return n != 0 ? n : 1u;
}

/* The next sample may go loose: the newest, with nothing older to go (§5), and a time that `when` holds. */
static bool loose_ready(const devui_contract_engine_t *e)
{
    return history_on(e) && unsent(e) == 1 && !e->restart && !e->app_back && e->flush != FLUSH_WANTED &&
           (!packed(e) || live(e)) && e->ref_known &&
           e->sample_at - e->ref_at <= UINT32_MAX; /* one made before the reference goes round to a huge one */
}

/* The unsent samples are to go now, in blocks. */
static bool blocks_due(devui_contract_engine_t *e, uint64_t now)
{
    const uint32_t n = unsent(e);
    bool full = false;
    uint64_t oldest = e->packet_at;
    if (n == 0) {
        return false;
    }
    if (e->restart || e->flush == FLUSH_WANTED || !packed(e) || live(e) || (int32_t)(e->drain - e->unsent) > 0) {
        return true;
    }
    if (!e->c->history_app) {
        const segment_t s = segment_get(e, e->cur);
        const uint32_t at = ring_cursor(e);
        const uint32_t before = at >= e->front ? at - e->front : at + e->c->history_size - e->front;
        /* the cursor may be at the end of a segment that is not the last: its next one is no older than that */
        oldest = s.start + (uint64_t)e->cur_index * s.period;
        full = e->used - (e->unsent == e->first ? 0u : before) >= e->c->history_size / 2u;
    }
    if (full || n >= packet_samples(&e->rates, e->c->sample_max) ||
        (e->rates.send_time != 0 && now >= oldest && now - oldest >= e->rates.send_time)) {
        e->drain = e->next; /* the whole packet, in as many blocks as it takes */
        return true;
    }
    return false;
}

/* Everything with no answer goes again, from the oldest. */
static void rewind_samples(devui_contract_engine_t *e)
{
    e->f_flags &= BUT(F_SAMPLES);
    if (e->c->history_app) {
        e->app_back = true;
        e->app_id++; /* the answer to a question of before would skip some */
        e->app_series = e->app_number = 0;
        e->ask_at = 0;
        return;
    }
    e->unsent = e->first;
    e->cur = e->front;
    e->cur_index = 0;
    e->drain = e->next;
}

/* Did some sample go, since the last order from the oldest, that has no answer? */
static bool unanswered(const devui_contract_engine_t *e)
{
    return has_history(e) && (e->c->history_app ? e->app_open && e->app_number != 0 : e->unsent != e->first);
}

static bool samples_pending(const devui_contract_engine_t *e)
{
    return has_history(e) && (e->c->history_app ? unsent(e) != 0 || e->app_open : e->first != e->next);
}

static void hold(devui_contract_engine_t *e, uint8_t why, uint32_t ms, uint64_t now)
{
    e->hold = why;
    e->hold_until = (uint32_t)now + ms;
    e->restart = true;
    if (e->flush == FLUSH_SENT) {
        e->flush = FLUSH_WANTED;
    }
    rewind_samples(e);
}

static void new_series(devui_contract_engine_t *e, uint32_t series)
{
    e->series = series != 0 ? series : 1u;
    e->next = 1;
    ring_clear(e);
    e->sync = 0; /* the pages learn the series from a whole state */
    e->announce = e->capable;
    if (e->c->history_app) { /* the records of the last series are still with the app: from the oldest, with a restart */
        rewind_samples(e);
        e->first_block = true;
    }
}

/* ---- the memory's record of a sample -------------------------------------------------------------------------------- */

static void take_sample(devui_contract_engine_t *e, const void *state, uint64_t now)
{
    const bool app = e->c->history_app;
    /* The numbers of a series end after 2^32 samples. With nothing waiting, a little before; at the very end what waits
     * is lost, for its numbers cannot be told from the new ones. */
    if (e->next == 0 || (e->next >= NUMBER_NEAR_END && !samples_pending(e))) {
        e->dropped += app ? 0u : e->next - e->first;
        new_series(e, e->series * 1664525u + 1013904223u);
    }
    uint8_t *rec = app ? record(e) : NULL;
    uint32_t at = app ? RECORD : ring_push(e, now);
    if (unsent(e) == 0) {
        e->packet_at = now;
    }
    for (uint16_t i = 0; i < e->c->field_count; i++) {
        const devui_contract_field_t f = field_at(e->c, i);
        piece_t p;
        if ((f.flags & DEVUI_CF_HISTORY) == 0) {
            continue;
        }
        encode(&f, state, 0, &p);
        if (app) {
            memcpy(rec + at, p.head, p.head_len);
            at += p.head_len;
            if (p.len != 0) {
                memcpy(rec + at, p.data, p.len);
                at += p.len;
            }
        } else {
            at = ring_put(e, at, p.head, p.head_len);
            if (p.len != 0) {
                at = ring_put(e, at, p.data, p.len);
            }
        }
    }
    if (app) {
        const int64_t utc = (int64_t)now + e->utc_offset;
        rec[0] = DEVUI_CONTRACT_RECORD_FORMAT;
        rec[1] = (uint8_t)((e->time_known ? DEVUI_CONTRACT_RECORD_UTC : 0u) |
                           (e->c->sample_variable ? DEVUI_CONTRACT_RECORD_VARIABLE : 0u));
        devui_put_u16(rec + 2, (uint16_t)at);
        devui_put_u32(rec + 4, e->series);
        devui_put_u32(rec + 8, e->next);
        devui_put_u32(rec + 12, e->generation);
        devui_put_u16(rec + 16, e->c->version);
        devui_put_u32(rec + 18, e->rates.history_every);
        put_u48(rec + 22, e->time_known ? (uint64_t)utc : now);
    }
    e->sample_at = now;
    e->next++;
}

/* ---- the screen ------------------------------------------------------------------------------------------------------ */

static bool has_screen(const devui_contract_engine_t *e)
{
    return e->screen_fields != 0 || e->schema;
}

/* What the pages do not have: DIFF_*. */
static uint8_t diff(const devui_contract_engine_t *e, uint32_t now_s)
{
    const uint8_t *img = image(e), *sent = base(e), *d = dirty(e);
    uint8_t out = 0;
    uint32_t k = 0;
    for (uint16_t i = 0; i < e->c->field_count; i++) {
        const devui_contract_field_t f = field_at(e->c, i);
        if ((f.flags & DEVUI_CF_SCREEN) == 0) {
            continue;
        }
        if (bit(d, k) || field_changed(e, i, &f, sent, img, now_s)) {
            out |= (uint8_t)(DIFF_ANY | ((f.flags & DEVUI_CF_HISTORY) == 0 ? DIFF_OWN : 0) |
                             ((f.flags & DEVUI_CF_URGENT) != 0 ? DIFF_URGENT : 0));
        }
        k++;
        img += slot_size(&f);
        sent += slot_size(&f);
    }
    return out;
}

/* The first instant of a grid after now: `due` is on it, and not after now. */
static uint64_t grid_next(uint64_t due, uint32_t every, uint64_t now)
{
    return due + ((now - due) / every + 1u) * every;
}

/* A sample's values to buf + at, its head before them: the length after it, or 0 if it does not fit. */
static uint32_t put_sample(const devui_contract_engine_t *e, uint8_t *buf, uint32_t limit)
{
    const uint32_t at = e->c->history_app ? UINT32_MAX : ring_cursor(e), n = sample_len(e, at);
    if (1u + SAMPLE_HEAD + n > limit) {
        return 0;
    }
    devui_put_u32(buf + 1, e->unsent);
    devui_put_u32(buf + 5, (uint32_t)(e->sample_at - e->ref_at));
    devui_put_u16(buf + 9, (uint16_t)n);
    if (at == UINT32_MAX) {
        memcpy(buf + 11, record(e) + RECORD, n);
    } else {
        ring_get(e, at, buf + 11, n);
    }
    return 1u + SAMPLE_HEAD + n;
}

/* The message (§3) in buf, and the base as the pages will have it: its length, or 0, with nothing changed, if it does
 * not fit. */
static uint32_t build(devui_contract_engine_t *e, uint8_t *buf, uint32_t limit, uint8_t kind, bool sample, uint64_t now)
{
    const uint32_t now_s = (uint32_t)(now / 1000u), mask_len = (e->screen_fields + 7u) / 8u;
    const bool common = sample && !e->c->history_only; /* the sample has the common fields */
    const uint8_t *img = image(e), *smp = buf + 11;
    uint8_t *sent = base(e), *mask;
    uint16_t number = e->number;
    uint32_t n = 1, k = 0;
    if (limit < 1) {
        return 0;
    }
    buf[0] = (uint8_t)(DEVUI_CONTRACT_MARKS | (sample ? DEVUI_CONTRACT_M_SAMPLE : 0u) |
                       (kind != KIND_NONE ? DEVUI_CONTRACT_M_SCREEN : 0u) | (kind == KIND_WHOLE ? DEVUI_CONTRACT_M_WHOLE : 0u));
    if (sample && (n = put_sample(e, buf, limit)) == 0) {
        return 0;
    }
    if (kind != KIND_NONE) {
        if (n + 4u + (kind == KIND_WHOLE ? 10u : kind == KIND_CHANGED ? mask_len : 0u) > limit) {
            return 0;
        }
        if (kind != KIND_SAME || common) {
            number++;
        }
        devui_put_u16(buf + n, e->c->version);
        devui_put_u16(buf + n + 2, number);
        n += 4;
        mask = buf + n;
        if (kind == KIND_WHOLE) {
            memcpy(buf + n, e->c->hash, 4);
            devui_put_u32(buf + n + 4, has_history(e) || e->schema ? e->series : 0u);
            devui_put_u16(buf + n + 8, (uint16_t)(e->rates.screen_alive / 1000u));
            n += 10;
        } else if (kind == KIND_CHANGED) {
            memset(mask, 0, mask_len);
            n += mask_len;
        }
        if (kind != KIND_SAME) {
            for (uint16_t i = 0; i < e->c->field_count; i++) {
                const devui_contract_field_t f = field_at(e->c, i);
                if ((f.flags & DEVUI_CF_SCREEN) == 0) {
                    continue;
                }
                if (!(common && (f.flags & DEVUI_CF_HISTORY) != 0) &&
                    (kind == KIND_WHOLE || bit(dirty(e), k) || field_changed(e, i, &f, sent, img, now_s))) {
                    if (f.type == DEVUI_CT_LIST) { /* all of it, if what the base has is of a message nobody took */
                        const devui_schema_t *s = schema_of(e);
                        const uint8_t *before = kind == KIND_WHOLE ? NULL : bit(dirty(e), k) ? img : sent;
                        const uint32_t w = s->codec()->write(s, i, before, img, buf + n, limit - n);
                        n = w != 0 ? n + w : limit + 1u;
                    } else if (n + (f.type == DEVUI_CT_COUNTDOWN ? 2u : width(&f, img)) <= limit) {
                        n += put_wire(&f, img, now_s, buf + n);
                    } else {
                        n = limit + 1u;
                    }
                    if (n > limit) {
                        return 0;
                    }
                    if (kind == KIND_CHANGED) {
                        mask[k >> 3] |= (uint8_t)(1u << (k & 7u));
                    }
                }
                k++;
                img += slot_size(&f);
                sent += slot_size(&f);
            }
        }
        /* it fits: the base, field by field, and the bit of each until somebody takes the message */
        img = image(e);
        sent = base(e);
        k = 0;
        for (uint16_t i = 0; i < e->c->field_count; i++) {
            const devui_contract_field_t f = field_at(e->c, i);
            const bool in_sample = common && (f.flags & DEVUI_CF_HISTORY) != 0;
            const uint32_t w = in_sample ? width(&f, smp) : 0u;
            if ((f.flags & DEVUI_CF_SCREEN) != 0) {
                if (in_sample || kind == KIND_WHOLE || (kind == KIND_CHANGED && bit(mask, k))) {
                    memcpy(sent, in_sample ? smp : img, in_sample ? w : width(&f, img));
                    dirty(e)[k >> 3] |= (uint8_t)(1u << (k & 7u));
                }
                k++;
                img += slot_size(&f);
                sent += slot_size(&f);
            }
            smp += w;
        }
        e->f_number = number;
    }
    if (sample) {
        e->f_flags |= F_SAMPLES;
        e->f_series = e->series;
        e->f_last = e->unsent;
    }
    e->f_flags = (uint8_t)(e->f_flags | F_ACTIVE | (common && kind != KIND_NONE ? F_COMMON : 0));
    e->f_kind = kind;
    return n;
}

/* The screen's message of now, if any, with the loose sample when there is one (or it alone). `cloud`, `local`: who
 * may be sent to. The length, or 0; *full: there was one, and it does not fit the room of the cloud. */
static uint32_t screen_next(devui_contract_engine_t *e, bool cloud, bool local, uint8_t *buf, uint32_t size, uint32_t room,
                            uint64_t now, bool *full)
{
    const uint8_t reach = (uint8_t)((cloud ? CLOUD : 0u) | (local ? BOARD : 0u));
    const bool seen = cloud && (e->mode == DEVUI_CONTRACT_MODE_DATA ? e->pages[0] != 0 : e->watch != 0);
    const uint8_t watching = (uint8_t)((seen ? CLOUD : 0u) | (local ? BOARD : 0u));
    const uint32_t every = e->rates.screen_every;
    const bool loose = cloud && loose_ready(e);
    uint8_t kind = KIND_NONE, to = 0;
    bool wait = false, slot = false, sample, urged = false;
    uint8_t changed = 0;
    uint32_t n;
    e->f_screen_due = e->screen_due;
    if (has_screen(e) && e->started && reach != 0) {
        const uint64_t age = e->whole_sent ? (uint32_t)now - e->whole_at : UINT64_MAX;
        const uint32_t now_s = (uint32_t)(now / 1000u);
        const uint8_t eyes = (uint8_t)(watching | (cloud && e->pages[0] != 0 ? CLOUD : 0u)); /* a hidden page too */
        uint8_t need = (uint8_t)((e->due & reach) | (watching & ~e->sync));
        if (e->urge) {
            if (e->whole_sent && (uint32_t)now - e->screen_at < WHOLE_GAP_MS) {
                return 0; /* what changes meanwhile goes in the same message */
            }
            if ((eyes & ~e->sync) != 0) {
                need |= eyes;
            } else {
                changed = diff(e, now_s);
                urged = eyes != 0 && changed != 0;
            }
        } else if (eyes != 0 && e->whole_sent && e->scan) {
            if ((diff(e, now_s) & DIFF_URGENT) != 0) {
                need |= eyes;
            } else {
                e->scan = false;
            }
        }
        if (need != 0) {
            wait = age < WHOLE_GAP_MS;
        } else if ((e->want & reach) != 0 && age >= WANT_GAP_MS) {
            need = e->want & reach;
        } else if (cloud && !seen && e->rates.screen_idle != 0 && e->fresh &&
                   (!e->cloud_whole_sent || (uint32_t)now - e->cloud_whole_at >= e->rates.screen_idle)) {
            need = CLOUD;
        }
        if (need != 0) {
            kind = KIND_WHOLE;
            to = need | watching;
        } else if (urged) {
            to = eyes;
            /* with a sample that carries all of it, the message only says so */
            kind = loose && (to & CLOUD) != 0 && !e->c->history_only && (changed & DIFF_OWN) == 0 ? KIND_SAME : KIND_CHANGED;
        } else if (watching != 0) {
            const bool with = loose && seen;
            to = watching;
            slot = now >= e->screen_due;
            /* the publish() of this instant is about to bring its sample: one message for both */
            if (slot && !with && seen && history_on(e) && unsent(e) == 0 && now >= e->sample_due &&
                now - e->screen_due < SAMPLE_WAIT_MS && (!packed(e) || live(e))) {
                return 0;
            }
            if (slot) {
                e->screen_due = grid_next(e->screen_due, every, now);
            }
            if (slot && e->fresh && age + every - every / 8u > e->rates.screen_whole) {
                kind = KIND_WHOLE;
            } else if (slot && (with || age >= every / 2u) &&
                       (diff(e, now_s) & (with && !e->c->history_only ? DIFF_OWN : DIFF_ANY)) != 0) {
                kind = KIND_CHANGED;
            } else if ((with && !e->c->history_only) ||
                       (slot && e->fresh && (uint32_t)now - e->screen_at + every - every / 8u > e->rates.screen_alive)) {
                kind = KIND_SAME;
            }
        }
    }
    if (wait) {
        return 0;
    }
    sample = loose && (kind == KIND_NONE || (to & CLOUD) != 0);
    if (kind == KIND_NONE) {
        if (!sample) {
            return 0;
        }
        to = CLOUD;
    }
    if ((to & CLOUD) == 0 || room > size) {
        room = size;
    }
    n = build(e, buf, room, kind, sample, now);
    if (n == 0 && sample && kind >= KIND_CHANGED) {
        n = build(e, buf, room, kind, false, now); /* the sample in the next one */
    }
    if (n == 0) {
        *full = true;
        e->screen_due = e->f_screen_due;
        return 0;
    }
    if (slot) {
        e->f_flags |= F_SLOT;
    }
    if (kind != KIND_NONE) {
        e->fresh = false;
        e->due &= (uint8_t)~to;
        if (kind == KIND_WHOLE) {
            e->want &= (uint8_t)~to;
        }
    }
    e->f_to = to;
    e->urge_made = e->urge && (e->f_flags & F_COMMON) == 0; /* a sample may be older than what they wait for */
    return n;
}

/* ---- the blocks ------------------------------------------------------------------------------------------------------ */

static uint64_t utc_of(const devui_contract_engine_t *e, uint64_t at)
{
    const int64_t utc = (int64_t)at + e->utc_offset;
    return e->time_known && utc > 0 ? (uint64_t)utc : 0u;
}

/* The head of a block (§3.2), and what the message is. */
static void block_head(devui_contract_engine_t *e, uint8_t *buf, uint32_t series, uint32_t first, uint32_t generation,
                       uint16_t version, uint64_t utc, uint32_t period, uint32_t count, bool confirm)
{
    const bool restart = count != 0 && (e->restart || e->first_block);
    buf[0] = (uint8_t)(DEVUI_CONTRACT_MARKS | DEVUI_CONTRACT_M_SAMPLE | DEVUI_CONTRACT_M_BLOCK |
                       (restart ? DEVUI_CONTRACT_M_SCREEN : 0u) | (confirm ? DEVUI_CONTRACT_M_WHOLE : 0u));
    devui_put_u32(buf + 1, series);
    devui_put_u32(buf + 5, first);
    devui_put_u32(buf + 9, generation);
    devui_put_u16(buf + 13, version);
    put_u48(buf + 15, utc);
    devui_put_u32(buf + 21, period);
    devui_put_u16(buf + 25, (uint16_t)count);
    e->f_flags = (uint8_t)(F_ACTIVE | F_BLOCK | (count != 0 ? F_SAMPLES : 0) | (restart ? F_RESTART : 0) |
                           (confirm ? F_CONFIRM : 0));
    e->f_kind = KIND_NONE;
    e->f_to = CLOUD;
    e->f_series = series;
    e->f_last = first + count - 1u;
}

/* A block of the ring's next samples, or of the one in the record: its length, or 0 if it does not fit now. */
static APART uint32_t block_next(devui_contract_engine_t *e, uint8_t *buf, uint32_t room, uint32_t block)
{
    const bool app = e->c->history_app, variable = e->c->sample_variable;
    const uint32_t extra = variable ? 2u : 0u;
    segment_t s = {0, 0, 0};
    uint32_t at, n = BLOCK_HEAD, count = 0, most = 1;
    if (app) {
        at = UINT32_MAX;
        s.start = e->sample_at;
        s.period = e->rates.history_every;
    } else {
        if (e->first_block) { /* it says "restart": from the oldest with no answer, the loose ones too */
            rewind_samples(e);
        }
        s = segment_get(e, e->cur);
        s.start += (uint64_t)e->cur_index * s.period;
        most = (uint32_t)s.count - e->cur_index;
        at = ring_cursor(e);
    }
    /* how many, then their bytes: nothing is cut to the room of now, a small block costs a head */
    for (uint32_t p = at; count < most; count++) {
        const uint32_t k = sample_len(e, p) + extra;
        if (count != 0 && n + k > block) {
            break;
        }
        n += k;
        if (!app) {
            p = ring_at(e, p, e->c->sample_max);
        }
    }
    if (n > room) {
        return 0;
    }
    block_head(e, buf, e->series, e->unsent, e->generation, e->c->version, utc_of(e, s.start), s.period, count,
               e->flush == FLUSH_WANTED && count == unsent(e));
    uint8_t *out = buf + BLOCK_HEAD;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t k = sample_len(e, at);
        if (variable) {
            devui_put_u16(out, (uint16_t)k);
            out += 2;
        }
        if (app) {
            memcpy(out, record(e) + RECORD, k);
        } else {
            ring_get(e, at, out, k);
            at = ring_at(e, at, e->c->sample_max);
        }
        out += k;
    }
    return n;
}

static APART uint32_t announce_next(devui_contract_engine_t *e, uint8_t *buf, uint32_t room, uint32_t block, uint64_t now)
{
    const size_t name = strlen(e->c->name);
    uint8_t v[34u + 32u];
    size_t n = 0;
    bool ok;
    devui_put_u16(v, e->c->version);
    memcpy(v + 2, e->c->hash, 32);
    memcpy(v + 34, e->c->name, name);
    ok = devui_tlv_put(buf, room, &n, TLV_CONTRACT_ID, v, (uint16_t)(34u + name));
    if (has_history(e)) {
        devui_put_u32(v, e->series);
        devui_put_u32(v + 4, e->next);
        devui_put_u32(v + 8, e->generation);
        devui_put_u64(v + 12, utc_of(e, now));
        ok = ok && devui_tlv_put(buf, room, &n, TLV_HISTORY_BASE, v, 20);
        const uint32_t one = BLOCK_HEAD + e->c->sample_max + (e->c->sample_variable ? 2u : 0u);
        block = block > one ? block : one; /* a sample that does not fit half the queue goes alone */
        devui_put_u16(v, e->c->sample_max);
        devui_put_u32(v + 2, e->c->history_app ? UINT32_MAX : e->c->history_size);
        devui_put_u16(v + 6, (uint16_t)(block < 0xFFFFu ? block : 0xFFFFu));
        ok = ok && devui_tlv_put(buf, room, &n, TLV_HISTORY_LIMITS, v, 8);
    }
    if (e->schema) { /* in format 1 it is not there: its frames stay as they were */
        v[0] = 2;
        ok = ok && devui_tlv_put(buf, room, &n, TLV_CONTRACT_FORMAT, v, 1);
    }
    if (!ok) {
        return 0;
    }
    e->f_flags = F_ACTIVE | F_ANNOUNCE;
    e->f_kind = KIND_NONE;
    e->f_to = CLOUD;
    return (uint32_t)n;
}

/* ---- the calls ------------------------------------------------------------------------------------------------------- */

bool devui_contract_rates_ok(const devui_contract_t *c, const devui_contract_rates_t *r)
{
    const uint32_t s = c->rates.screen_every != 0 ? r->screen_every : 0u;
    const uint32_t h = c->sample_max != 0 ? r->history_every : 0u;
    if (c->rates.screen_every != 0 &&
        (s < 200u || s > 3600000u || r->screen_alive < 5000u || r->screen_alive > 3600000u || r->screen_alive < s ||
         r->screen_whole < 10000u || r->screen_whole > 3600000u || r->screen_whole < s ||
         (r->screen_idle != 0 && (r->screen_idle < 10000u || r->screen_idle > 86400000u)))) {
        return false;
    }
    if (c->sample_max == 0) {
        return true;
    }
    if (h < 1000u || h > 86400000u || (r->send_time != 0 && (r->send_time < h || r->send_time > 86400000u)) ||
        (r->send_samples != 0 && (r->send_samples < 2u || r->send_samples > 10000u)) ||
        (r->send_bytes != 0 && (r->send_bytes < 32u || r->send_bytes > 4000u)) || r->history_live > 1u) {
        return false;
    }
    if (s != 0 && (s > h ? s % h : h % s) != 0) {
        return false;
    }
    if (!c->history_app) { /* two packets, and two intervals of confirmation */
        const uint32_t packet = (r->send_time | r->send_samples | r->send_bytes) != 0 ? packet_samples(r, c->sample_max) : 1u;
        const uint32_t confirm = (CONFIRM_MS + h - 1u) / h;
        const uint64_t need = 2u * (uint64_t)(packet > confirm ? packet : confirm) * c->sample_max + 4u * SEGMENT_RULE;
        return need <= c->history_size;
    }
    return true;
}

bool devui_contract_init(devui_contract_engine_t *e, const devui_contract_t *c, uint32_t series, uint16_t number,
                         uint32_t generation)
{
    const size_t name = c->name != NULL ? strlen(c->name) : 0u;
    uint32_t slots = 0, sample = 0, screen = 0;
    memset(e, 0, sizeof *e);
    for (uint16_t i = 0; i < c->field_count; i++) {
        const devui_contract_field_t f = field_at(c, i);
        if ((f.flags & DEVUI_CF_SCREEN) != 0) {
            slots += slot_size(&f);
            screen++;
        }
        if ((f.flags & DEVUI_CF_HISTORY) != 0) {
            sample += wire_max(&f);
        }
    }
    if (name == 0 || name > 32u || slots > 0xFFFFu || sample != c->sample_max || (screen != 0) != (c->rates.screen_every != 0) ||
        2u * slots + (screen + 7u) / 8u + (c->history_app ? RECORD + sample : 0u) > c->work_size ||
        !devui_contract_rates_ok(c, &c->rates)) {
        return false;
    }
    e->c = c;
    e->rates = c->rates;
    e->image_size = (uint16_t)slots;
    e->screen_fields = (uint16_t)screen;
    if (c->work_size != 0) {
        memset(c->work, 0, c->work_size);
    }
    e->series = series != 0 ? series : 1u;
    e->generation = generation;
    e->number = number;
    e->next = 1;
    ring_clear(e);
    return true;
}

bool devui_contract_init_schema(devui_contract_engine_t *e, const devui_contract_t *c, uint32_t series, uint16_t number,
                                uint32_t generation)
{
    if (!devui_contract_init(e, c, series, number, generation)) {
        return false;
    }
    e->schema = true;
    if (e->rates.screen_every == 0) { /* no field for the screen (contrato-2.md, §1.6 and §3) */
        e->rates.screen_every = 2000u;
        e->rates.screen_alive = 30000u;
        e->rates.screen_whole = 60000u;
    }
    return true;
}

void devui_contract_urge(devui_contract_engine_t *e)
{
    e->urge = true;
    e->urge_made = false;
}

/* Who waits for what a request changed: every page open, hidden or not, and whether or not it can be sent to now. */
static uint8_t open_pages(const devui_contract_engine_t *e)
{
    return (uint8_t)((e->pages[0] != 0 || (e->watch != 0 && e->mode != DEVUI_CONTRACT_MODE_DATA) ? CLOUD : 0u) |
                     (e->pages[1] != 0 ? BOARD : 0u));
}

bool devui_contract_urging(devui_contract_engine_t *e, uint64_t now)
{
    if (e->urge) {
        const uint8_t open = open_pages(e);
        e->urge = open != 0 && (!e->whole_sent || (open & ~e->sync) != 0 || diff(e, (uint32_t)(now / 1000u)) != 0);
    }
    return e->urge;
}

bool devui_contract_publish(devui_contract_engine_t *e, const void *state, uint64_t now)
{
    const uint32_t now_s = (uint32_t)(now / 1000u);
    uint8_t *img = image(e);
    if (!e->started) { /* the grid of both frequencies starts here */
        e->started = true;
        e->sample_due = e->screen_due = now;
    }
    for (uint16_t i = 0; i < e->c->field_count; i++) {
        const devui_contract_field_t f = field_at(e->c, i);
        if ((f.flags & DEVUI_CF_SCREEN) != 0) {
            piece_t p;
            encode(&f, state, now_s, &p);
            memcpy(img, p.head, p.head_len);
            if (p.len != 0) {
                memcpy(img + p.head_len, p.data, p.len);
            }
            img += slot_size(&f);
        }
    }
    e->fresh = e->scan = true;
    if (!has_history(e) || now < e->sample_due) {
        return false;
    }
    e->sample_due = grid_next(e->sample_due, e->rates.history_every, now);
    if (e->discard || e->none) {
        return false;
    }
    take_sample(e, state, now);
    return true;
}

const uint8_t *devui_contract_record(const devui_contract_engine_t *e, uint32_t *len)
{
    const uint8_t *r = has_history(e) && e->c->history_app ? record(e) : NULL;
    if (r == NULL || r[0] == 0) {
        return NULL;
    }
    *len = devui_get_u16(r + 2);
    return r;
}

void devui_contract_offline(devui_contract_engine_t *e)
{
    e->mode = DEVUI_CONTRACT_MODE_OFFLINE;
    e->capable = e->announce = e->ref_known = false;
    e->pages[0] = 0;
    e->watch = 0;
    e->due &= BUT(CLOUD);
    e->want &= BUT(CLOUD);
    e->sync &= BUT(CLOUD);
    e->failed &= BUT(CLOUD);
    e->hold = HOLD_NONE;
    if (e->flush == FLUSH_SENT) {
        e->flush = FLUSH_WANTED;
    }
    e->f_to &= BUT(CLOUD);
    if (has_history(e)) {
        rewind_samples(e);
    }
}

void devui_contract_time(devui_contract_engine_t *e, uint64_t utc_ms, uint64_t now)
{
    if (utc_ms == 0) {
        return;
    }
    e->time_known = true;
    e->utc_offset = (int64_t)utc_ms - (int64_t)now;
    if (has_history(e) && e->capable && !e->ref_known) {
        e->announce = true;
    }
}

void devui_contract_online(devui_contract_engine_t *e, bool publish, uint64_t utc_ms, uint64_t now)
{
    devui_contract_offline(e);
    e->mode = publish ? DEVUI_CONTRACT_MODE_SCREEN : DEVUI_CONTRACT_MODE_DATA;
    e->capable = e->announce = publish;
    e->cloud_whole_sent = false;
    devui_contract_time(e, utc_ms, now);
}

static void set_rates(devui_contract_engine_t *e, const devui_contract_rates_t *r, uint64_t now)
{
    if (e->started) { /* the new grid from the last instant of the old one */
        /* with no history the first instant may still be to use: the grid has none before it */
        const uint64_t last = has_history(e)       ? e->sample_due - e->rates.history_every
                              : e->screen_due <= now ? e->screen_due
                                                     : e->screen_due - e->rates.screen_every;
        if (has_history(e)) {
            e->sample_due = last + r->history_every;
        }
        if (has_screen(e)) {
            e->screen_due = last > now ? last : grid_next(last, r->screen_every, now);
        }
    }
    if (r->screen_alive != e->rates.screen_alive) {
        e->sync = 0; /* the pages learn it from a whole state */
    }
    e->rates = *r;
}

bool devui_contract_received(devui_contract_engine_t *e, const devui_contract_down_t *d, uint64_t now)
{
    bool ok = true;
    if (!e->capable) {
        return true;
    }
    if (e->hold == HOLD_QUOTA || d->has_result) {
        e->hold = HOLD_NONE; /* a new answer of the cloud: what made it wait may be over (§5) */
    }
    if (d->has_rates) {
        ok = devui_contract_rates_ok(e->c, &d->rates);
        if (ok && memcmp(&d->rates, &e->rates, sizeof e->rates) != 0) {
            set_rates(e, &d->rates, now);
        }
    }
    if (d->has_result) {
        const uint8_t before = e->mode;
        e->mode = d->result == DEVUI_CONTRACT_OK ? DEVUI_CONTRACT_MODE_ALL
                  : d->result == DEVUI_CONTRACT_UNKNOWN || d->result == DEVUI_CONTRACT_NO_PRODUCT ||
                          d->result == DEVUI_CONTRACT_MISMATCH
                      ? DEVUI_CONTRACT_MODE_SCREEN
                      : DEVUI_CONTRACT_MODE_DATA;
        e->discard = d->result == DEVUI_CONTRACT_NO_PRODUCT;
        if (e->discard) {
            ring_clear(e);
        }
        if (e->mode == DEVUI_CONTRACT_MODE_ALL && before != DEVUI_CONTRACT_MODE_ALL && has_history(e)) {
            rewind_samples(e);
            e->first_block = true;
            e->restart = !e->c->history_app && e->first != e->next;
        }
    }
    if (d->has_watch) {
        if (d->watch != 0 && e->watch == 0) {
            e->due |= CLOUD;
        }
        e->watch = d->watch != 0 ? 1u : 0u;
    }
    if (d->want_whole) {
        e->want |= CLOUD;
    }
    if (e->mode == DEVUI_CONTRACT_MODE_DATA && e->pages[0] == 0) { /* in DATA only an open page is somebody */
        e->due &= BUT(CLOUD);
        e->want &= BUT(CLOUD);
        e->sync &= BUT(CLOUD);
    }
    return ok;
}

void devui_contract_owner(devui_contract_engine_t *e, uint32_t generation, uint32_t series)
{
    if (generation != e->generation) {
        e->generation = generation;
        if (has_history(e)) {
            new_series(e, series != e->series ? series : series + 1u);
        }
    }
}

void devui_contract_adopt(devui_contract_engine_t *e, uint32_t generation, uint32_t series)
{
    if (e->c->history_app) {
        devui_contract_owner(e, generation, series);
    } else {
        e->generation = generation;
    }
}

void devui_contract_no_history(devui_contract_engine_t *e)
{
    e->none = true;
    if (has_history(e)) {
        ring_clear(e);
    }
}

void devui_contract_lost(devui_contract_engine_t *e, uint64_t now)
{
    e->sync &= BUT(CLOUD);
    e->failed |= CLOUD;
    e->failed_at = (uint32_t)now;
}

void devui_contract_page(devui_contract_engine_t *e, uint8_t who, bool opened)
{
    uint16_t *n = &e->pages[who == BOARD ? 1 : 0];
    if (opened) {
        *n = (uint16_t)(*n + (*n != 0xFFFFu ? 1u : 0u));
        e->due |= who;
    } else if (*n != 0 && --*n == 0 && (who == BOARD || e->mode == DEVUI_CONTRACT_MODE_DATA)) {
        e->due &= (uint8_t)~who;
        e->want &= (uint8_t)~who;
        e->sync &= (uint8_t)~who;
    }
}

void devui_contract_want(devui_contract_engine_t *e, uint8_t who)
{
    e->want |= who;
}

bool devui_contract_next(devui_contract_engine_t *e, uint8_t *buf, uint32_t size, uint32_t room, uint32_t block,
                         bool blocks, uint64_t now, devui_contract_msg_t *out)
{
    bool cloud, local, full = false;
    uint32_t n = 0;
    memset(out, 0, sizeof *out);
    if ((e->f_flags & F_ACTIVE) != 0) {
        devui_contract_sent(e, 0, now);
    }
    if (e->failed != 0 && (uint32_t)now - e->failed_at >= REFUSED_MS) {
        e->failed = 0;
    }
    if (history_on(e) && unanswered(e) && (uint32_t)now - e->answer_at >= UNANSWERED_MS) {
        hold(e, HOLD_RETRY, 0, now); /* a refusal that got lost: the cloud ignores all of them until a restart (§5) */
    }
    if (e->hold != HOLD_NONE && (uint32_t)now - e->hold_until < 0x80000000u) {
        e->hold = HOLD_NONE;
    }
    if (has_history(e) && e->capable && e->ref_known && now - e->ref_at >= ANNOUNCE_MS) {
        e->announce = true;
    }
    if (e->flush != FLUSH_NONE && !samples_pending(e)) {
        e->flush = FLUSH_NONE;
    }
    if (e->flush == FLUSH_SENT && unsent(e) != 0) {
        e->flush = FLUSH_WANTED; /* one more was made since */
    }
    if (room > size) {
        room = size;
    }
    if (block > size) {
        block = size;
    }
    e->f_at = now;
    e->f_flags = 0;
    cloud = e->mode != DEVUI_CONTRACT_MODE_OFFLINE && (e->failed & CLOUD) == 0;
    local = e->pages[1] != 0 && (e->failed & BOARD) == 0;
    if (cloud && e->announce) { /* nothing goes to the cloud before it */
        n = announce_next(e, buf, room, block, now);
        cloud = n != 0;
        out->frame = DEVUI_CONTRACT_FRAME_CONTRACT;
    }
    if (n == 0) {
        out->frame = e->mode == DEVUI_CONTRACT_MODE_DATA ? DEVUI_CONTRACT_FRAME_DATA : DEVUI_CONTRACT_FRAME_PUBLISH;
        n = screen_next(e, cloud, local, buf, size, room, now, &full);
        out->full = full && cloud;
        if (n == 0 && full && cloud && local) { /* a full queue to the cloud never stops the board's own pages */
            n = screen_next(e, false, true, buf, size, room, now, &full);
        }
        if (n == 0 && blocks && cloud && history_on(e) && !full && !loose_ready(e)) {
            if (e->c->history_app && e->first_block && e->app_open && !e->app_back && blocks_due(e, now)) {
                rewind_samples(e); /* the first block says "restart": the app gives the loose ones again */
            }
            if (blocks_due(e, now) && !(e->c->history_app && (e->app_back || unsent(e) != 1))) {
                n = block_next(e, buf, room, block);
            } else if (e->flush == FLUSH_WANTED && unsent(e) == 0 && !e->app_back && room >= BLOCK_HEAD) {
                /* it all went already: only the mark, "confirm now" */
                block_head(e, buf, e->series, e->next, e->generation, e->c->version, 0, e->rates.history_every, 0, true);
                n = BLOCK_HEAD;
            }
        }
    }
    if (n == 0) {
        return false;
    }
    out->len = n;
    out->to = e->f_to;
    out->state = e->f_kind == KIND_WHOLE;
    out->block = (e->f_flags & F_BLOCK) != 0;
    return true;
}

/* The samples of the message are with the cloud's queue. */
static void samples_sent(devui_contract_engine_t *e, uint64_t now)
{
    const bool same = e->f_series == e->series;
    const uint32_t k = same && e->f_last - e->unsent < 0x80000000u ? e->f_last - e->unsent + 1u : 0u;
    if (!unanswered(e)) {
        e->answer_at = (uint32_t)now;
    }
    if (!e->c->history_app) {
        ring_advance(e, k < unsent(e) ? k : unsent(e));
        if (e->unsent - e->first > e->sent_top - e->first) {
            e->sent_top = e->unsent;
        }
        return;
    }
    e->unsent += k < unsent(e) ? k : unsent(e);
    e->app_series = e->f_series;
    e->app_number = e->f_last;
    e->app_open = true;
    e->ask_at = 0;
    if (same && e->f_last + 1u == e->next) { /* the newest: after a rewind, that nothing is unsent says little */
        e->app_back = false;
    }
}

void devui_contract_sent(devui_contract_engine_t *e, uint8_t took, uint64_t now)
{
    const uint8_t flags = e->f_flags, to = e->f_to, kind = e->f_kind;
    const uint8_t missing = (uint8_t)(to & ~took);
    e->f_flags = 0;
    took &= to;
    if ((flags & F_ACTIVE) == 0) {
        return;
    }
    if (missing != 0) {
        e->failed |= missing;
        e->failed_at = (uint32_t)now;
    }
    if ((took & CLOUD) != 0) {
        if ((flags & F_ANNOUNCE) != 0) {
            e->announce = false;
            e->ref_known = e->time_known;
            e->ref_at = e->f_at;
        }
        if ((flags & F_SAMPLES) != 0) {
            samples_sent(e, now);
            if ((flags & F_BLOCK) != 0) {
                e->first_block = false;
            }
            if ((flags & F_RESTART) != 0) {
                e->restart = false;
            }
        }
        if ((flags & F_CONFIRM) != 0) {
            e->flush = FLUSH_SENT;
        }
    } else if ((flags & F_SAMPLES) != 0 && e->c->history_app) {
        e->ask_at = now + REFUSED_MS;
    }
    if (kind == KIND_NONE) {
        return;
    }
    if (took == 0) {
        if ((flags & F_SLOT) != 0) {
            e->screen_due = e->f_screen_due;
        }
        if (kind == KIND_WHOLE) { /* the base is of a state nobody has */
            e->sync = 0;
            e->due |= to;
        }
        return;
    }
    e->screen_at = (uint32_t)now;
    if (kind == KIND_WHOLE) {
        e->sync = took;
        e->due |= missing;
        e->whole_sent = true;
        e->whole_at = (uint32_t)now;
        if ((took & CLOUD) != 0) {
            e->cloud_whole_sent = true;
            e->cloud_whole_at = (uint32_t)now;
        }
    } else if (e->f_number != e->number) {
        e->sync &= took; /* who did not get it is one behind */
    }
    if (e->urge && e->urge_made && (open_pages(e) & ~(e->sync & took)) == 0) {
        e->urge = false; /* what was published meanwhile is not what they wait for */
    }
    e->number = e->f_number;
    if (kind != KIND_SAME && e->screen_fields != 0) {
        memset(dirty(e), 0, (e->screen_fields + 7u) / 8u);
    } else if ((flags & F_COMMON) != 0) {
        uint32_t k = 0;
        for (uint16_t i = 0; i < e->c->field_count; i++) {
            const devui_contract_field_t f = field_at(e->c, i);
            if ((f.flags & DEVUI_CF_SCREEN) != 0) {
                if ((f.flags & DEVUI_CF_HISTORY) != 0) {
                    dirty(e)[k >> 3] &= (uint8_t)~(1u << (k & 7u));
                }
                k++;
            }
        }
    }
}

void devui_contract_ready(devui_contract_engine_t *e, uint8_t who)
{
    e->failed &= (uint8_t)~who;
}

uint32_t devui_contract_for_screens(const devui_contract_t *c, uint8_t *msg, uint32_t len)
{
    if (!c->history_only || len < 1u + SAMPLE_HEAD || (msg[0] & DEVUI_CONTRACT_M_SAMPLE) == 0) {
        return len;
    }
    const uint32_t gone = SAMPLE_HEAD + devui_get_u16(msg + 9);
    if (gone >= len) {
        return len;
    }
    msg[0] &= BUT(DEVUI_CONTRACT_M_SAMPLE);
    memmove(msg + 1, msg + 1 + gone, len - 1u - gone);
    return len - gone;
}

bool devui_contract_ack(devui_contract_engine_t *e, uint8_t result, uint32_t series, uint32_t first, uint32_t last,
                        uint32_t retry_after_ms, uint64_t now)
{
    const bool gone = result == DEVUI_HISTORY_STORED || result == DEVUI_HISTORY_OWNER || result == DEVUI_HISTORY_REFUSED;
    if (!has_history(e) || e->mode == DEVUI_CONTRACT_MODE_OFFLINE) {
        return false;
    }
    e->answer_at = (uint32_t)now; /* slow is not lost */
    if (!gone) { /* of any series: the cloud takes nothing more until a restart. A result not known keeps them too */
        const bool quota = result == DEVUI_HISTORY_QUOTA;
        hold(e, quota ? HOLD_QUOTA : HOLD_RETRY, quota ? QUOTA_MS : retry_after_ms != 0 ? retry_after_ms : RETRY_MS, now);
        return false;
    }
    if (last - first >= 0x80000000u) {
        return false;
    }
    if (e->c->history_app) {
        if (series == e->app_series && last - e->app_number < 0x80000000u) {
            e->app_open = false;
        }
        if (result != DEVUI_HISTORY_STORED) {
            e->refused += last - first + 1u;
        }
        return true;
    }
    if (series != e->series || e->first == e->next || last - e->first >= 0x80000000u) {
        return false; /* another series, or already out */
    }
    if (first - e->first - 1u < 0x7FFFFFFFu) {
        /* it skipped some that are still here: they had no answer, and only an order from the oldest frees them */
        hold(e, HOLD_RETRY, RETRY_MS, now);
        return false;
    }
    uint32_t n = last - e->first + 1u;
    if (n > e->sent_top - e->first) {
        n = e->sent_top - e->first; /* never one that did not go */
    }
    if (result != DEVUI_HISTORY_STORED) {
        e->refused += n;
    }
    ring_drop(e, n);
    return false;
}

bool devui_contract_flush(devui_contract_engine_t *e)
{
    if (!samples_pending(e)) {
        return false;
    }
    e->flush = FLUSH_WANTED;
    return true;
}

void devui_contract_status(const devui_contract_engine_t *e, devui_contract_status_t *out)
{
    out->series = has_history(e) ? e->series : 0u;
    out->first = e->first;
    out->unsent = e->unsent;
    out->next = e->next;
    out->dropped = e->dropped;
    out->refused = e->refused;
    out->used = e->used;
    out->number = e->number;
    out->mode = e->mode;
    out->pending = samples_pending(e);
    out->flushing = e->flush != FLUSH_NONE && out->pending;
}

/* ---- buffer "app" ---------------------------------------------------------------------------------------------------- */

bool devui_contract_ask(devui_contract_engine_t *e, uint32_t room, uint32_t block, uint64_t now, devui_contract_ask_t *out)
{
    if (!e->c->history_app || !history_on(e) || (e->failed & CLOUD) != 0 || now < e->ask_at || room < block ||
        block <= BLOCK_HEAD) {
        return false;
    }
    if (!e->app_back) { /* the last one alone is still in the record */
        if (unsent(e) < 2u || !blocks_due(e, now)) {
            return false;
        }
        e->app_back = true;
    }
    if (e->first_block) { /* it will say "restart": the loose ones with no answer go again in it */
        e->app_series = e->app_number = 0;
    }
    out->series = e->app_series;
    out->after = e->app_number;
    out->bytes = block - BLOCK_HEAD;
    out->id = ++e->app_id;
    e->app_asked_next = e->next;
    e->ask_at = now + ASK_AGAIN_MS;
    return true;
}

typedef struct {
    uint32_t len, series, number, generation, period;
    uint64_t when; /* UTC; 0: unknown */
    uint16_t version;
    bool variable;
} record_t;

static bool record_get(const devui_contract_engine_t *e, const uint8_t *p, uint32_t len, record_t *r)
{
    if (len < RECORD || devui_get_u16(p + 2) < RECORD || devui_get_u16(p + 2) > len) {
        r->len = 0;
        return false;
    }
    r->len = devui_get_u16(p + 2);
    r->series = devui_get_u32(p + 4);
    r->number = devui_get_u32(p + 8);
    r->generation = devui_get_u32(p + 12);
    r->version = devui_get_u16(p + 16);
    r->period = devui_get_u32(p + 18);
    r->when = get_u48(p + 22);
    r->variable = (p[1] & DEVUI_CONTRACT_RECORD_VARIABLE) != 0;
    if ((p[1] & DEVUI_CONTRACT_RECORD_UTC) == 0) {
        r->when = r->series == e->series ? utc_of(e, r->when) : 0u; /* the clock of another boot says nothing */
    }
    return p[0] == DEVUI_CONTRACT_RECORD_FORMAT;
}

devui_contract_give_t devui_contract_give(devui_contract_engine_t *e, uint32_t id, const uint8_t *records, uint32_t len,
                                          uint8_t *buf, uint32_t size, uint32_t room, uint32_t block, uint64_t now,
                                          devui_contract_msg_t *out, uint32_t *used)
{
    record_t a, r;
    uint32_t n = BLOCK_HEAD, count = 0, taken = 0;
    memset(out, 0, sizeof *out);
    *used = 0;
    if (!e->c->history_app || !history_on(e) || (e->failed & CLOUD) != 0 || id != e->app_id) {
        return DEVUI_CONTRACT_GIVE_LATER;
    }
    if ((e->f_flags & F_ACTIVE) != 0) {
        devui_contract_sent(e, 0, now);
    }
    if (len == 0) {
        /* everything made until the question went, or is lost */
        e->app_id++;
        e->app_back = false;
        e->ask_at = 0;
        if (e->app_asked_next - e->unsent < 0x80000000u) {
            e->unsent = e->app_asked_next;
        }
        e->packet_at = e->sample_at;
        return DEVUI_CONTRACT_GIVE_END;
    }
    if (!record_get(e, records, len, &a)) {
        *used = a.len;
        return DEVUI_CONTRACT_GIVE_BAD;
    }
    if (room > size) {
        room = size;
    }
    const uint32_t slack = a.period / 10u > 1000u ? a.period / 10u : 1000u, extra = a.variable ? 2u : 0u;
    for (r = a; count < 0xFFFFu;) {
        const uint64_t due = a.when != 0 ? a.when + (uint64_t)count * a.period : 0u;
        const uint32_t k = r.len - RECORD + extra;
        if (r.series != a.series || r.number != a.number + count || r.generation != a.generation ||
            r.version != a.version || r.period != a.period || r.variable != a.variable || (r.when == 0) != (a.when == 0) ||
            (r.when > due ? r.when - due : due - r.when) > slack || (count != 0 && n + k > block)) {
            break;
        }
        if (n + k > room) {
            if (count == 0) {
                e->ask_at = now + REFUSED_MS;
                return DEVUI_CONTRACT_GIVE_LATER;
            }
            break;
        }
        if (extra != 0) {
            devui_put_u16(buf + n, (uint16_t)(r.len - RECORD));
        }
        memcpy(buf + n + extra, records + taken + RECORD, r.len - RECORD);
        n += k;
        taken += r.len;
        count++;
        if (!record_get(e, records + taken, len - taken, &r)) {
            break;
        }
    }
    block_head(e, buf, a.series, a.number, a.generation, a.version, a.when, a.period, count, false);
    e->f_at = now;
    *used = taken;
    out->len = n;
    out->to = CLOUD;
    out->frame = DEVUI_CONTRACT_FRAME_PUBLISH;
    out->block = true;
    return DEVUI_CONTRACT_GIVE_BUILT;
}

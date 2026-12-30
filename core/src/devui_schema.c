#include "devui/devui_schema.h"

#include <string.h>

#include "devui/devui_proto.h"

/* The bytes of format 2 (contrato-2.md): the rules of who calls it are in the header.
 *
 * A list never has a list inside, so nothing here calls itself: a value alone, an item of values alone, and then a group
 * of parameters or the fields, where a list may be. */

#define MARK 4u          /* of the hash, in every request and action */
#define EVERY_ITEM 255u  /* in a change: all of them, with no positions */
#define OPTIONALS 4u     /* bytes of bits: 32 values at most in an item or in a group of parameters */
#define SET_MS 10000u    /* the deadline of a change (§4.1) */
#define NAN_BITS 0x7FC00000u

/* The schema itself may be in the flash of the ESP8266, as its tables: its pointers are whole words, which are read there
 * as they are, and the rest goes by these. */
static uint8_t byte_of(const void *p)
{
    uint8_t b;
    DEVUI_CONST_READ(&b, p, 1u);
    return b;
}

static uint16_t version_of(const devui_schema_t *s)
{
    uint16_t v;
    DEVUI_CONST_READ(&v, &s->version, sizeof v);
    return v;
}

/* Out of the function that calls it, whatever the compiler would rather do: what a text needs of the stack is only taken by a
 * schema that has one. A request is judged on the SDK's stack, which on the ESP8266 is the sketch's, of 4 KB. */
#if defined(__GNUC__)
#define APART __attribute__((noinline))
#else
#define APART
#endif

static APART bool marked(const devui_schema_t *s, const uint8_t *mark)
{
    uint8_t m[MARK];
    DEVUI_CONST_READ(m, s->hash, MARK);
    return memcmp(m, mark, MARK) == 0;
}

/* Straight into the caller's: returned, it would be on the stack twice. */
static void value_to(devui_schema_value_t *v, const devui_schema_t *s, uint32_t i)
{
    DEVUI_SCHEMA_READ(v, s->values + i);
}

static devui_schema_list_t list_of(const devui_schema_t *s, const devui_schema_value_t *f)
{
    devui_schema_list_t l;
    DEVUI_SCHEMA_READ(&l, s->lists + f->min);
    return l;
}

static bool bit(const uint8_t *mask, uint32_t i)
{
    return (mask[i >> 3] & 1u << (i & 7u)) != 0;
}

static void bit_on(uint8_t *mask, uint32_t i)
{
    mask[i >> 3] = (uint8_t)(mask[i >> 3] | 1u << (i & 7u));
}

static uint32_t bytes_of(uint32_t bits)
{
    return (bits + 7u) / 8u;
}

/* On the wire; of a TEXT or BYTES, its length. */
static uint8_t width(const devui_schema_value_t *f)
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
    case DEVUI_CT_BYTES:
        return 2;
    case DEVUI_CT_TEXT:
        return f->size > 254u ? 2 : 1;
    default:
        return 4;
    }
}

/* The bytes of s, of its first n, that are whole characters of UTF-8, up to a zero, which no text has, or to anything that
 * is not one. */
static APART uint32_t utf8(const uint8_t *s, uint32_t n)
{
    uint32_t at = 0;
    while (at < n) {
        const uint8_t b = s[at];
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
        } else if (b >= 0x80 || b == 0) {
            return at;
        }
        if (more >= n - at) {
            return at;
        }
        for (uint32_t i = 1; i <= more; i++) {
            if (s[at + i] < low || s[at + i] > high) {
                return at;
            }
            low = 0x80;
            high = 0xBF;
        }
        at += 1u + more;
    }
    return at;
}

static double scale_of(const devui_schema_value_t *f)
{
    double x = 1;
    for (uint8_t i = 0; i < f->decimals; i++) {
        x *= 10;
    }
    return x;
}

/* ---- from the struct to the wire --------------------------------------------------------------------------------------- */

/* The message being written; with buf NULL, only its length. Past `size` nothing more is written, and `len` says so. */
typedef struct devui_schema_out {
    uint8_t *buf;
    uint32_t size, len;
} out_t;

static void put(out_t *o, const void *src, uint32_t n)
{
    if (o->buf != NULL && n != 0 && o->len <= o->size && n <= o->size - o->len) {
        memcpy(o->buf + o->len, src, n);
    }
    o->len += n;
}

static void put_byte(out_t *o, uint32_t v)
{
    const uint8_t b = (uint8_t)v;
    put(o, &b, 1);
}

static uint32_t done(const out_t *o)
{
    return o->len <= o->size ? o->len : 0;
}

/* round(v * scale), the half away from zero, within +-top (contrato-1.md, §1.1); a NaN is the null, -top - 1 */
static uint32_t scaled(double v, double scale, int32_t top)
{
    const double x = v * scale, a = x < 0 ? -x : x;
    if (v != v) {
        return (uint32_t)(-top - 1);
    }
    const int32_t w = a < (double)top ? (int32_t)(a + 0.5) : top;
    return (uint32_t)(x < 0 ? -w : w);
}

/* A value alone: up to 4 bytes of its own, and then `len` that stay in the struct. */
typedef struct {
    uint8_t head[4];
    uint8_t head_len;
    const uint8_t *data;
    uint32_t len;
} piece_t;

static void encode(const devui_schema_value_t *f, const uint8_t *base, piece_t *out)
{
    const uint8_t *p = base + f->offset;
    uint32_t w = 0;
    out->data = NULL;
    out->len = 0;
    out->head_len = width(f);
    switch (f->type) {
    case DEVUI_CT_BOOL:
        w = p[0] != 0 ? 1u : 0u;
        break;
    case DEVUI_CT_ENUM: /* a value the schema does not have would make every page refuse the whole message */
        w = p[0] < f->size ? p[0] : 0u;
        break;
    case DEVUI_CT_INT16:
    case DEVUI_CT_UINT16:
    case DEVUI_CT_COUNTDOWN: {
        uint16_t v;
        memcpy(&v, p, sizeof v);
        w = v;
        break;
    }
    case DEVUI_CT_INT32:
    case DEVUI_CT_UINT32:
    case DEVUI_CT_COUNTUP:
        memcpy(&w, p, sizeof w);
        break;
    case DEVUI_CT_FLOAT: {
        float v;
        memcpy(&v, p, sizeof v);
        memcpy(&w, p, sizeof w);
        if (v != v) {
            w = NAN_BITS; /* one null only */
        }
        break;
    }
    case DEVUI_CT_DECIMAL: {
        float v;
        memcpy(&v, p, sizeof v);
        w = scaled((double)v, scale_of(f), 32767);
        break;
    }
    case DEVUI_CT_DECIMAL32: {
        double v;
        memcpy(&v, p, sizeof v);
        w = scaled(v, scale_of(f), 2147483647);
        break;
    }
    case DEVUI_CT_IPV4:
        w = devui_get_u32(p);
        break;
    case DEVUI_CT_TEXT:
        out->len = utf8(p, f->size); /* cut where a character starts, and before what is not one */
        out->data = p;
        w = out->len;
        break;
    case DEVUI_CT_BYTES: {
        uint16_t v;
        memcpy(&v, p, sizeof v);
        out->len = v < f->size ? v : f->size;
        out->data = p + sizeof v;
        w = out->len;
        break;
    }
    default: /* one byte as it is */
        w = p[0];
        break;
    }
    for (uint8_t i = 0; i < out->head_len; i++) {
        out->head[i] = (uint8_t)(w >> (8u * i));
    }
}

static void put_value(out_t *o, const devui_schema_value_t *f, const uint8_t *base)
{
    piece_t p;
    encode(f, base, &p);
    put(o, p.head, p.head_len);
    put(o, p.data, p.len);
}

static bool here(const devui_schema_value_t *f, const uint8_t *base)
{
    return (f->flags & DEVUI_CF_OPTIONAL) == 0 || base[f->has] != 0;
}

/* The bits of the optional values of a group, before them (§3). */
static void put_optionals(out_t *o, const devui_schema_t *s, uint32_t first, uint32_t count, const uint8_t *base)
{
    uint8_t bits[OPTIONALS] = {0};
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; i++) {
        devui_schema_value_t f;
        value_to(&f, s, first + i);
        if ((f.flags & DEVUI_CF_OPTIONAL) != 0) {
            if (here(&f, base)) {
                bit_on(bits, n);
            }
            n++;
        }
    }
    put(o, bits, bytes_of(n));
}

/* ---- the lists, by devui_schema_lists alone (devui_schema.h): here, what writes them */

static void put_item(out_t *o, const devui_schema_t *s, const devui_schema_list_t *l, const uint8_t *item)
{
    put_optionals(o, s, l->first, l->items, item);
    for (uint32_t i = 0; i < l->items; i++) {
        devui_schema_value_t f;
        value_to(&f, s, (uint32_t)l->first + i);
        if (here(&f, item)) {
            put_value(o, &f, item);
        }
    }
}

static const uint8_t *item_at(const devui_schema_value_t *f, const devui_schema_list_t *l, const uint8_t *base, uint32_t i)
{
    return base + f->offset + i * l->stride;
}

static uint32_t quantity(const devui_schema_value_t *f, const devui_schema_list_t *l, const uint8_t *base)
{
    return (f->flags & DEVUI_CF_FIXED) != 0 || base[l->count_at] > f->size ? f->size : base[l->count_at];
}

static void put_quantity(out_t *o, const devui_schema_value_t *f, uint32_t n)
{
    if ((f->flags & DEVUI_CF_FIXED) == 0) {
        put_byte(o, n);
    }
}

/* All of it. */
static void put_list(out_t *o, const devui_schema_t *s, const devui_schema_value_t *f, const uint8_t *base)
{
    const devui_schema_list_t l = list_of(s, f);
    const uint32_t n = quantity(f, &l, base);
    put_quantity(o, f, n);
    for (uint32_t i = 0; i < n; i++) {
        put_item(o, s, &l, item_at(f, &l, base, i));
    }
}

/* A value whole, a list or not. */
static void put_whole(out_t *o, const devui_schema_t *s, const devui_schema_value_t *f, const uint8_t *base)
{
    if (f->type != DEVUI_CT_LIST) {
        put_value(o, f, base);
    } else {
        s->codec()->put(o, s, f, base);
    }
}

static void put_group(out_t *o, const devui_schema_t *s, uint32_t first, uint32_t count, const uint8_t *base)
{
    put_optionals(o, s, first, count, base);
    for (uint32_t i = 0; i < count; i++) {
        devui_schema_value_t f;
        value_to(&f, s, first + i);
        if (here(&f, base)) {
            put_whole(o, s, &f, base);
        }
    }
}

static void put_mark(out_t *o, const devui_schema_t *s, uint32_t kind)
{
    uint8_t m[1u + MARK];
    m[0] = (uint8_t)kind;
    DEVUI_CONST_READ(m + 1, s->hash, MARK);
    put(o, m, sizeof m);
}

/* ---- the state --------------------------------------------------------------------------------------------------------- */

/* The same bytes on the wire? */
static bool same_value(const devui_schema_value_t *f, const uint8_t *a, const uint8_t *b)
{
    piece_t x, y;
    encode(f, a, &x);
    encode(f, b, &y);
    return memcmp(x.head, y.head, x.head_len) == 0 && (x.len == 0 || memcmp(x.data, y.data, x.len) == 0);
}

static bool same_item(const devui_schema_t *s, const devui_schema_list_t *l, const uint8_t *a, const uint8_t *b)
{
    if (memcmp(a, b, l->stride) == 0) { /* most of them, most of the time; and one that is the same may differ, past a text's end */
        return true;
    }
    for (uint32_t i = 0; i < l->items; i++) {
        devui_schema_value_t f;
        value_to(&f, s, (uint32_t)l->first + i);
        const bool there = here(&f, a);
        if (there != here(&f, b) || (there && !same_value(&f, a, b))) {
            return false;
        }
    }
    return true;
}

/* A list out of the state's struct, alone: the places in it are from its own start, which is where that was. */
static uint32_t alone(const devui_schema_t *s, uint32_t field, devui_schema_value_t *f, devui_schema_list_t *l)
{
    value_to(f, s, field);
    *l = list_of(s, f);
    const uint16_t start = (f->flags & DEVUI_CF_FIXED) != 0 ? f->offset : l->count_at;
    f->offset = (uint16_t)(f->offset - start);
    l->count_at = 0;
    return start;
}

static bool same_list(const devui_schema_t *s, uint32_t field, const uint8_t *before, const uint8_t *now)
{
    devui_schema_value_t f;
    devui_schema_list_t l;
    (void)alone(s, field, &f, &l);
    const uint32_t n = quantity(&f, &l, now);
    if (n != quantity(&f, &l, before)) {
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (!same_item(s, &l, item_at(&f, &l, before, i), item_at(&f, &l, now, i))) {
            return false;
        }
    }
    return true;
}

/* A list in a change: the items that changed, each with its position, or all of them, whichever is smaller. */
static uint32_t write_list(const devui_schema_t *s, uint32_t field, const uint8_t *before, const uint8_t *now, uint8_t *buf,
                           uint32_t size)
{
    out_t o = {buf, size, 0}, some = {NULL, 0, 0}, every = {NULL, 0, 0};
    devui_schema_value_t f;
    devui_schema_list_t l;
    (void)alone(s, field, &f, &l);
    const uint32_t n = quantity(&f, &l, now), old = before != NULL ? quantity(&f, &l, before) : 0;
    uint32_t k = 0;
    bool all = before == NULL || before == now;
    for (uint32_t i = 0; i < n && !all; i++) {
        const uint8_t *item = item_at(&f, &l, now, i);
        const uint32_t at = every.len;
        put_item(&every, s, &l, item);
        if (i >= old || !same_item(s, &l, item_at(&f, &l, before, i), item)) {
            k++;
            some.len += 1u + every.len - at;
        }
    }
    all = all || k >= EVERY_ITEM || some.len > every.len;
    put_quantity(&o, &f, n);
    if (before != NULL) {
        put_byte(&o, all ? EVERY_ITEM : k);
    }
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *item = item_at(&f, &l, now, i);
        if (!all) {
            if (i < old && same_item(s, &l, item_at(&f, &l, before, i), item)) {
                continue;
            }
            put_byte(&o, i);
        }
        put_item(&o, s, &l, item);
    }
    return done(&o);
}

static void put_sample(out_t *o, const devui_schema_t *s, const uint8_t *now, const devui_schema_head_t *h)
{
    uint8_t b[10];
    out_t size = {NULL, 0, 0};
    const uint32_t fields = byte_of(&s->field_count);
    for (uint32_t pass = 0; pass < 2; pass++) { /* its size goes before it */
        for (uint32_t i = 0; i < fields; i++) {
            devui_schema_value_t f;
            value_to(&f, s, i);
            if ((f.flags & DEVUI_CF_HISTORY) != 0) {
                put_value(pass == 0 ? &size : o, &f, now);
            }
        }
        if (pass == 0) {
            devui_put_u32(b, h->sample_number);
            devui_put_u32(b + 4, h->sample_when);
            devui_put_u16(b + 8, (uint16_t)size.len);
            put(o, b, sizeof b);
        }
    }
}

uint32_t devui_schema_state(const devui_schema_t *s, const void *state, const void *before, const uint8_t *changed,
                            const devui_schema_head_t *head, uint8_t *buf, uint32_t size)
{
    const uint8_t *now = (const uint8_t *)state, *old = (const uint8_t *)before;
    /* the sample carries the fields of both to the pages, unless the cloud takes it out on the way (contrato-1.md, §3) */
    const bool skip = head->sample && byte_of(&s->history_only) == 0;
    const uint32_t fields = byte_of(&s->field_count);
    uint8_t mask[16] = {0}, b[6];
    uint32_t n = 0, mask_at, kept;
    out_t o = {buf, size, 0};
    if (head->sample_only) {
        put_byte(&o, DEVUI_CONTRACT_MARKS | DEVUI_CONTRACT_M_SAMPLE);
        put_sample(&o, s, now, head);
        return done(&o);
    }
    put_byte(&o, DEVUI_CONTRACT_MARKS | DEVUI_CONTRACT_M_SCREEN | (head->sample ? DEVUI_CONTRACT_M_SAMPLE : 0u) |
                     (old == NULL ? DEVUI_CONTRACT_M_WHOLE : 0u));
    if (head->sample) {
        put_sample(&o, s, now, head);
    }
    devui_put_u16(b, version_of(s));
    devui_put_u16(b + 2, head->number);
    put(&o, b, 4);
    if (old == NULL) {
        DEVUI_CONST_READ(b, s->hash, MARK);
        put(&o, b, MARK);
        devui_put_u32(b, head->series);
        devui_put_u16(b + 4, head->alive_s);
        put(&o, b, 6);
    }
    mask_at = o.len;
    if (old != NULL) {
        put(&o, mask, bytes_of(byte_of(&s->screen_count)));
    }
    kept = o.len;
    for (uint32_t i = 0; i < fields; i++) {
        devui_schema_value_t f;
        value_to(&f, s, i);
        const uint32_t at = n;
        if ((f.flags & DEVUI_CF_SCREEN) == 0) {
            continue;
        }
        n++;
        if (skip && (f.flags & DEVUI_CF_HISTORY) != 0) {
            continue;
        }
        if (old == NULL) {
            put_whole(&o, s, &f, now);
            continue;
        }
        if (f.type == DEVUI_CT_LIST) {
            devui_schema_value_t own;
            devui_schema_list_t l;
            const uint32_t start = alone(s, i, &own, &l);
            if (changed != NULL ? !bit(changed, at) : s->codec()->same(s, i, old + start, now + start)) {
                continue;
            }
            const uint32_t w = o.len < size ? s->codec()->write(s, i, old + start, now + start, buf + o.len, size - o.len) : 0;
            if (w == 0) {
                return 0;
            }
            o.len += w;
        } else if (changed != NULL ? !bit(changed, at) : same_value(&f, old, now)) {
            continue;
        } else {
            put_value(&o, &f, now);
        }
        bit_on(mask, at);
    }
    if (old != NULL) {
        if (o.len == kept) {
            o.len = mask_at; /* nothing to say: no mask either */
        } else if (o.len <= o.size) {
            memcpy(buf + mask_at, mask, kept - mask_at);
        }
    }
    return done(&o);
}

/* ---- from the wire ------------------------------------------------------------------------------------------------------ */

typedef struct devui_schema_in {
    const uint8_t *b;
    uint32_t len, at;
    bool outside; /* a value read was out of its range, or empty where it may not be */
} in_t;

/* The next n bytes; NULL if there are not as many. */
static const uint8_t *take(in_t *r, uint32_t n)
{
    const uint8_t *p = r->b + r->at;
    if (n > r->len - r->at) {
        return NULL;
    }
    r->at += n;
    return p;
}

/* The bits of n things; NULL too with one on that is of nothing. */
static const uint8_t *take_bits(in_t *r, uint32_t n)
{
    const uint8_t *p = take(r, bytes_of(n));
    return p != NULL && (n & 7u) != 0 && p[n >> 3] >> (n & 7u) != 0 ? NULL : p;
}

static float float_of(uint32_t bits)
{
    float v;
    memcpy(&v, &bits, sizeof v);
    return v;
}

static APART bool in_range(const devui_schema_value_t *f, uint32_t w)
{
    switch (f->type) {
    case DEVUI_CT_UINT8:
    case DEVUI_CT_UINT16:
    case DEVUI_CT_UINT32:
        return w >= f->min && w <= f->max;
    case DEVUI_CT_DECIMAL:
    case DEVUI_CT_DECIMAL32:
        if (w == (f->type == DEVUI_CT_DECIMAL ? 0xFFFF8000u : 0x80000000u)) {
            return (f->flags & DEVUI_CF_NULL) != 0;
        }
        break;
    case DEVUI_CT_INT8:
    case DEVUI_CT_INT16:
    case DEVUI_CT_INT32:
        break;
    case DEVUI_CT_FLOAT: {
        const float v = float_of(w);
        if ((w & 0x7F800000u) == 0x7F800000u) { /* NaN is the empty one; an infinite, never good */
            return (w & 0x007FFFFFu) != 0 && (f->flags & DEVUI_CF_NULL) != 0;
        }
        return !(v < float_of(f->min)) && !(v > float_of(f->max)); /* no limit is a NaN, and nothing is beyond it */
    }
    default:
        return true;
    }
    return (int32_t)w >= (int32_t)f->min && (int32_t)w <= (int32_t)f->max;
}

/* The value in its place, which is of its own type in the program's struct, and aligned as it. */
static APART void store(const devui_schema_value_t *f, uint32_t w, void *p)
{
    switch (f->type) {
    case DEVUI_CT_INT16:
    case DEVUI_CT_UINT16:
        *(uint16_t *)p = (uint16_t)w;
        break;
    case DEVUI_CT_INT32:
    case DEVUI_CT_UINT32:
        *(uint32_t *)p = w;
        break;
    case DEVUI_CT_FLOAT:
        *(float *)p = float_of((w & 0x7FFFFFFFu) > 0x7F800000u ? NAN_BITS : w);
        break;
    case DEVUI_CT_DECIMAL:
        *(float *)p = w == 0xFFFF8000u ? float_of(NAN_BITS) : (float)((double)(int32_t)w / scale_of(f));
        break;
    case DEVUI_CT_DECIMAL32:
        *(double *)p = w == 0x80000000u ? (double)float_of(NAN_BITS) : (double)(int32_t)w / scale_of(f);
        break;
    case DEVUI_CT_IPV4:
        devui_put_u32((uint8_t *)p, w);
        break;
    default:
        *(uint8_t *)p = (uint8_t)w;
        break;
    }
}

static bool store_text(const devui_schema_value_t *f, const uint8_t *text, uint32_t n, uint8_t *p)
{
    if (f->type == DEVUI_CT_TEXT) {
        p[n] = 0;
    } else {
        *(uint16_t *)(void *)p = (uint16_t)n;
        p += sizeof(uint16_t);
    }
    memcpy(p, text, n);
    return true;
}

/* The w bytes of a TEXT or of a BYTES. */
static APART bool read_text(in_t *r, const devui_schema_value_t *f, uint32_t w, uint8_t *base)
{
    const uint8_t *text = w <= f->size ? take(r, w) : NULL;
    if (text == NULL || (f->type == DEVUI_CT_TEXT && utf8(text, w) != w)) {
        return false;
    }
    return base == NULL || store_text(f, text, w, base + f->offset);
}

/* A value alone, into the struct `base` if there is one. False: its form is wrong. */
static bool read_value(in_t *r, const devui_schema_value_t *f, uint8_t *base)
{
    const uint8_t n = width(f);
    const uint8_t *p = take(r, n);
    uint32_t w = 0;
    if (p == NULL) {
        return false;
    }
    for (uint8_t i = 0; i < n; i++) {
        w |= (uint32_t)p[i] << (8u * i);
    }
    switch (f->type) {
    case DEVUI_CT_TEXT:
    case DEVUI_CT_BYTES:
        return read_text(r, f, w, base);
    case DEVUI_CT_BOOL:
        if (w > 1) {
            return false;
        }
        break;
    case DEVUI_CT_ENUM:
        if (w >= f->size) {
            return false;
        }
        break;
    case DEVUI_CT_INT8:
        w = (w ^ 0x80u) - 0x80u;
        break;
    case DEVUI_CT_INT16:
    case DEVUI_CT_DECIMAL:
        w = (w ^ 0x8000u) - 0x8000u;
        break;
    default:
        break;
    }
    if (!in_range(f, w)) {
        r->outside = true;
    }
    if (base != NULL) {
        store(f, w, base + f->offset);
    }
    return true;
}

/* The next bit of a group's optional ones, if the value is one; and the bool of the struct. */
static bool read_here(const devui_schema_value_t *f, const uint8_t *bits, uint32_t *n, uint8_t *base)
{
    if ((f->flags & DEVUI_CF_OPTIONAL) == 0) {
        return true;
    }
    const bool on = bit(bits, (*n)++);
    if (base != NULL) {
        base[f->has] = on ? 1 : 0;
    }
    return on;
}

static uint32_t optionals(const devui_schema_t *s, uint32_t first, uint32_t count)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; i++) {
        n += (byte_of(&s->values[first + i].flags) & DEVUI_CF_OPTIONAL) != 0 ? 1u : 0u;
    }
    return n;
}

/* A list as a parameter: whole. */
static bool read_list(in_t *r, const devui_schema_t *s, const devui_schema_value_t *f, uint8_t *base)
{
    const devui_schema_list_t l = list_of(s, f);
    const uint32_t opt = optionals(s, l.first, l.items);
    uint32_t count = f->size;
    if ((f->flags & DEVUI_CF_FIXED) == 0) {
        const uint8_t *p = take(r, 1);
        if (p == NULL || p[0] > f->size) {
            return false;
        }
        count = p[0];
        if (base != NULL) {
            base[l.count_at] = p[0];
        }
    }
    for (uint32_t i = 0; i < count; i++) {
        uint8_t *item = base != NULL ? base + f->offset + i * l.stride : NULL;
        const uint8_t *bits = take_bits(r, opt);
        uint32_t n = 0;
        if (bits == NULL) {
            return false;
        }
        for (uint32_t k = 0; k < l.items; k++) {
            devui_schema_value_t x;
            value_to(&x, s, (uint32_t)l.first + k);
            if (read_here(&x, bits, &n, item) && !read_value(r, &x, item)) {
                return false;
            }
        }
    }
    return true;
}

/* The parameters, up to the end of the message. *bad: the first one out of its range, or NO_DETAIL. */
static bool read_group(in_t *r, const devui_schema_t *s, const devui_schema_action_t *a, uint8_t *base, uint8_t *bad)
{
    const uint8_t *bits = take_bits(r, optionals(s, a->params, a->param_count));
    uint32_t n = 0;
    *bad = DEVUI_SCHEMA_NO_DETAIL;
    if (bits == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < a->param_count; i++) {
        devui_schema_value_t f;
        value_to(&f, s, (uint32_t)a->params + i);
        if (read_here(&f, bits, &n, base) && !(f.type == DEVUI_CT_LIST ? s->codec()->read(r, s, &f, base) : read_value(r, &f, base))) {
            return false;
        }
        if (r->outside && *bad == DEVUI_SCHEMA_NO_DETAIL) {
            *bad = (uint8_t)i;
        }
    }
    return r->at == r->len;
}

/* A list in a change: some of its items, and of each some of its values. */
static bool read_items(in_t *r, const devui_schema_t *s, const devui_schema_value_t *f, uint8_t *base)
{
    const devui_schema_list_t l = list_of(s, f);
    const uint8_t *p = take(r, 1);
    uint32_t k = p != NULL ? p[0] : 0, next = 0; /* the least position that may come now */
    if (k == 0 || k > f->size) {
        return false;
    }
    for (; k != 0; k--) {
        p = take(r, 1);
        if (p == NULL || p[0] < next || p[0] >= f->size) {
            return false;
        }
        next = p[0] + 1u;
        uint8_t *item = base != NULL ? base + f->offset + p[0] * (uint32_t)l.stride : NULL;
        const uint8_t *bits = take_bits(r, l.items);
        bool any = false;
        if (bits == NULL) {
            return false;
        }
        for (uint32_t i = 0; i < l.items; i++) {
            if (bit(bits, i)) {
                devui_schema_value_t x;
                value_to(&x, s, (uint32_t)l.first + i);
                any = true;
                if (!read_value(r, &x, item)) {
                    return false;
                }
            }
        }
        if (!any) {
            return false;
        }
    }
    return true;
}

const devui_schema_codec_t *devui_schema_lists(void)
{
    static const devui_schema_codec_t LISTS DEVUI_RODATA = {put_list, read_list, read_items, same_list, write_list};
    return &LISTS;
}

/* A session whose role is not known is nobody's: 0 is not above the owner (devui_conn.c opens one without a ROLE as 0),
 * and no table has a `role` above the reader. */
static bool may(const devui_schema_who_t *who, uint8_t role, uint8_t from)
{
    return who->role != 0 && who->role <= role && (who->from & from) != 0;
}

/* The fields of a change, up to the end of the message. `who` NULL: whoever. */
static bool read_fields(in_t *r, const devui_schema_t *s, const devui_schema_who_t *who, uint8_t *base, bool *allowed, uint8_t *bad)
{
    const uint8_t *bits = take_bits(r, byte_of(&s->set_count));
    const uint32_t fields = byte_of(&s->field_count);
    uint32_t n = 0;
    bool any = false;
    *allowed = true;
    *bad = DEVUI_SCHEMA_NO_DETAIL;
    if (bits == NULL) {
        return false;
    }
    for (uint32_t i = 0; i < fields; i++) {
        devui_schema_value_t f;
        value_to(&f, s, i);
        const uint32_t at = n;
        if (f.set == 0) {
            continue;
        }
        n++;
        if (!bit(bits, at)) {
            continue;
        }
        any = true;
        if (who != NULL && !may(who, f.set, f.from)) {
            *allowed = false;
        }
        if (!(f.type == DEVUI_CT_LIST ? s->codec()->read_change(r, s, &f, base) : read_value(r, &f, base))) {
            return false;
        }
        if (r->outside && *bad == DEVUI_SCHEMA_NO_DETAIL) {
            *bad = (uint8_t)at;
        }
    }
    return any && r->at == r->len;
}

/* The action by its number. False: there is none, or it does not go to `to` (DEVUI_SCHEMA_TO_*). */
static bool action_of(const devui_schema_t *s, uint8_t number, uint8_t to, devui_schema_action_t *a)
{
    if (number >= byte_of(&s->action_count)) {
        return false;
    }
    DEVUI_SCHEMA_READ(a, s->actions + number);
    return (a->to & to) != 0;
}

/* ---- the requests ------------------------------------------------------------------------------------------------------- */

uint8_t devui_schema_reply(const devui_schema_t *s, uint8_t result, uint32_t detail, uint8_t out[DEVUI_SCHEMA_REPLY_MAX])
{
    out[0] = DEVUI_SCHEMA_M_REPLY;
    out[1] = result;
    switch (result) {
    case DEVUI_SCHEMA_REFUSED:
    case DEVUI_SCHEMA_INVALID:
        out[2] = (uint8_t)detail;
        return 3;
    case DEVUI_SCHEMA_SCHEME:
        devui_put_u16(out + 2, version_of(s));
        DEVUI_CONST_READ(out + 4, s->hash, MARK);
        return 8;
    case DEVUI_SCHEMA_RESTARTED:
        devui_put_u32(out + 2, detail);
        return 6;
    default:
        return 2;
    }
}

static uint32_t once_find(const devui_schema_once_t *o, const uint8_t *id)
{
    uint32_t i = 0;
    while (i < o->count && memcmp(o->seen[i].id, id, DEVUI_SCHEMA_ID) != 0) {
        i++;
    }
    return i;
}

static devui_schema_is_t answer(const devui_schema_t *s, devui_schema_request_t *out, uint8_t result, uint32_t detail)
{
    out->reply_len = devui_schema_reply(s, result, detail, out->reply);
    return DEVUI_SCHEMA_IS_REPLY;
}

/* §4.1, 2 to 4, of a change. */
static APART devui_schema_is_t judge_set(const devui_schema_t *s, const uint8_t *msg, uint32_t len, const devui_schema_who_t *who,
                                         devui_schema_request_t *out)
{
    in_t r = {msg, len, 1u + MARK, false};
    bool allowed;
    uint8_t bad;
    if (!read_fields(&r, s, who, NULL, &allowed, &bad)) {
        return answer(s, out, DEVUI_SCHEMA_INVALID, DEVUI_SCHEMA_NO_DETAIL);
    }
    if (!allowed) {
        return answer(s, out, DEVUI_SCHEMA_FORBIDDEN, 0);
    }
    if (bad != DEVUI_SCHEMA_NO_DETAIL) {
        return answer(s, out, DEVUI_SCHEMA_INVALID, bad);
    }
    out->timeout = SET_MS;
    return DEVUI_SCHEMA_IS_SET;
}

/* §4.1, 5: another boot's, or one that this boot knows. Then it is answered. */
static APART bool repeated(const devui_schema_t *s, const uint8_t *id, const devui_schema_who_t *who,
                           const devui_schema_once_t *once, devui_schema_request_t *out)
{
    const uint32_t boot = devui_get_u32(id + DEVUI_SCHEMA_ID);
    if (boot != who->boot && (who->boot_id == 0 || boot != who->boot_id)) {
        (void)answer(s, out, DEVUI_SCHEMA_RESTARTED, who->boot);
        return true;
    }
    const uint32_t i = once != NULL ? once_find(once, id) : 0;
    if (once != NULL && i < once->count) {
        const uint8_t result = once->seen[i].result;
        (void)answer(s, out, result == DEVUI_SCHEMA_OK ? DEVUI_SCHEMA_REPEATED : result, once->seen[i].detail);
        return true;
    }
    memcpy(out->id, id, DEVUI_SCHEMA_ID);
    return false;
}

/* §4.1, 2 to 5, of an action. */
static APART devui_schema_is_t judge_action(const devui_schema_t *s, const uint8_t *msg, uint32_t len,
                                            const devui_schema_who_t *who, const devui_schema_once_t *once,
                                            devui_schema_request_t *out)
{
    in_t r = {msg, len, 2u + MARK, false};
    devui_schema_action_t a;
    uint8_t bad;
    if (len < 2u + MARK) {
        return answer(s, out, DEVUI_SCHEMA_INVALID, DEVUI_SCHEMA_NO_DETAIL);
    }
    if (!action_of(s, msg[1u + MARK], DEVUI_SCHEMA_TO_BOARD, &a)) {
        return answer(s, out, DEVUI_SCHEMA_UNKNOWN, 0);
    }
    out->flags = a.flags; /* of a refusal too: the answer of one that only reads says so (§1.4) */
    if (((a.flags & DEVUI_SCHEMA_ONCE) != 0 && take(&r, DEVUI_SCHEMA_ID + 4u) == NULL) || !read_group(&r, s, &a, NULL, &bad)) {
        return answer(s, out, DEVUI_SCHEMA_INVALID, DEVUI_SCHEMA_NO_DETAIL);
    }
    if (!may(who, a.role, a.from)) {
        return answer(s, out, DEVUI_SCHEMA_FORBIDDEN, 0);
    }
    if (bad != DEVUI_SCHEMA_NO_DETAIL) {
        return answer(s, out, DEVUI_SCHEMA_INVALID, bad);
    }
    if ((a.flags & DEVUI_SCHEMA_ONCE) != 0 && repeated(s, msg + 2u + MARK, who, once, out)) {
        return DEVUI_SCHEMA_IS_REPLY;
    }
    out->action = msg[1u + MARK];
    out->timeout = a.timeout;
    return DEVUI_SCHEMA_IS_ACTION;
}

devui_schema_is_t devui_schema_judge(const devui_schema_t *s, const uint8_t *msg, uint32_t len, const devui_schema_who_t *who,
                                     const devui_schema_once_t *once, devui_schema_request_t *out)
{
    memset(out, 0, sizeof *out);
    if (len == 0 || (msg[0] != DEVUI_SCHEMA_M_SET && msg[0] != DEVUI_SCHEMA_M_ACTION)) {
        return DEVUI_SCHEMA_IS_OTHER;
    }
    if (len < 1u + MARK) {
        return answer(s, out, DEVUI_SCHEMA_INVALID, DEVUI_SCHEMA_NO_DETAIL);
    }
    if (!marked(s, msg + 1)) {
        return answer(s, out, DEVUI_SCHEMA_SCHEME, 0);
    }
    return msg[0] == DEVUI_SCHEMA_M_SET ? judge_set(s, msg, len, who, out) : judge_action(s, msg, len, who, once, out);
}

static bool ours(const devui_schema_t *s, const uint8_t *msg, uint32_t len, uint8_t kind)
{
    return len > MARK && msg[0] == kind && marked(s, msg + 1);
}

bool devui_schema_read_set(const devui_schema_t *s, const uint8_t *msg, uint32_t len, void *state)
{
    in_t r = {msg, len, 1u + MARK, false};
    bool allowed;
    uint8_t bad;
    return ours(s, msg, len, DEVUI_SCHEMA_M_SET) && read_fields(&r, s, NULL, (uint8_t *)state, &allowed, &bad) && !r.outside;
}

bool devui_schema_read_params(const devui_schema_t *s, const uint8_t *msg, uint32_t len, void *params)
{
    in_t r = {msg, len, 2u + MARK, false};
    devui_schema_action_t a;
    uint8_t bad;
    if (len < 2u + MARK || !ours(s, msg, len, DEVUI_SCHEMA_M_ACTION) ||
        !action_of(s, msg[1u + MARK], DEVUI_SCHEMA_TO_BOARD, &a) ||
        ((a.flags & DEVUI_SCHEMA_ONCE) != 0 && take(&r, DEVUI_SCHEMA_ID + 4u) == NULL)) {
        return false;
    }
    if (a.params_size != 0) {
        memset(params, 0, a.params_size);
    }
    return read_group(&r, s, &a, (uint8_t *)params, &bad) && !r.outside;
}

bool devui_schema_asked(const devui_schema_t *s, const uint8_t *msg, uint32_t len, uint8_t field)
{
    uint32_t n = 0;
    if (field >= byte_of(&s->field_count) || !ours(s, msg, len, DEVUI_SCHEMA_M_SET) ||
        len - 1u - MARK < bytes_of(byte_of(&s->set_count))) {
        return false;
    }
    for (uint32_t i = 0; i < field; i++) {
        n += byte_of(&s->values[i].set) != 0 ? 1u : 0u;
    }
    return byte_of(&s->values[field].set) != 0 && bit(msg + 1u + MARK, n);
}

uint32_t devui_schema_reply_ok(const devui_schema_t *s, uint8_t action, const void *returns, uint8_t *buf, uint32_t size)
{
    out_t o = {buf, size, 0};
    devui_schema_action_t a;
    if (!action_of(s, action, DEVUI_SCHEMA_TO_BOARD, &a)) {
        return 0;
    }
    put_byte(&o, DEVUI_SCHEMA_M_REPLY);
    put_byte(&o, DEVUI_SCHEMA_OK);
    put_group(&o, s, a.returns, a.return_count, (const uint8_t *)returns);
    return done(&o);
}

uint32_t devui_schema_emit(const devui_schema_t *s, uint8_t action, const void *params, uint8_t *buf, uint32_t size)
{
    out_t o = {buf, size, 0};
    devui_schema_action_t a;
    if (!action_of(s, action, DEVUI_SCHEMA_TO_FRONT, &a)) {
        return 0;
    }
    put_mark(&o, s, DEVUI_SCHEMA_M_EMIT);
    put_byte(&o, action);
    put_group(&o, s, a.params, a.param_count, (const uint8_t *)params);
    return done(&o);
}

/* ---- once ---------------------------------------------------------------------------------------------------------------- */

static void once_drop(devui_schema_once_t *o, uint32_t i)
{
    o->count--;
    memmove(&o->seen[i], &o->seen[i + 1u], (o->count - i) * sizeof o->seen[0]);
}

bool devui_schema_once_start(devui_schema_once_t *o, const uint8_t id[DEVUI_SCHEMA_ID])
{
    if (o->count == DEVUI_SCHEMA_ONCE_MAX) {
        uint32_t i = 0;
        while (i < o->count && o->seen[i].result == DEVUI_SCHEMA_PENDING) {
            i++;
        }
        if (i == o->count) {
            return false; /* to forget one that still runs would let it run twice */
        }
        once_drop(o, i);
    }
    memcpy(o->seen[o->count].id, id, DEVUI_SCHEMA_ID);
    o->seen[o->count].result = DEVUI_SCHEMA_PENDING;
    o->seen[o->count].detail = 0;
    o->count++;
    return true;
}

void devui_schema_once_end(devui_schema_once_t *o, const uint8_t id[DEVUI_SCHEMA_ID], uint8_t result, uint8_t detail)
{
    const uint32_t i = once_find(o, id);
    if (i < o->count) {
        o->seen[i].result = result;
        o->seen[i].detail = detail;
    }
}

void devui_schema_once_forget(devui_schema_once_t *o, const uint8_t id[DEVUI_SCHEMA_ID])
{
    const uint32_t i = once_find(o, id);
    if (i < o->count) {
        once_drop(o, i);
    }
}

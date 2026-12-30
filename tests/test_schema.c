/* The schema, format 2 of the binary contract, the board's end (core/src/devui_schema.c; contrato-2.md): every record of
 * esquema-2.vec (a byte-for-byte copy of the hub's) that a board has a part in, and what the vectors do not say.
 *
 * The tables are built here from the `canon` of each schema, as the generator will write them: the struct of each group
 * laid out as a compiler does. LAMPS below is one written by hand, and has to be the same.
 *
 * Usage: test_schema <path to esquema-2.vec> [--tables]; with it, only prints the tables of each schema, for
 * test_devui_thing.py to compare with the generated ones. */
#include <math.h>
#include <stdlib.h>

#include "devui/devui_proto.h"
#include "devui/devui_schema.h"
#include "devui_test.h"
#include "sha256.h"
#include "thing/tables.h"

#ifdef DEVUI_PGM
/* tests/pgm/pgmspace.h: here the tables stay in the RAM, and what matters is that they are read by this */
static unsigned long flash_reads;
void *memcpy_P(void *dst, const void *src, size_t n)
{
    flash_reads++;
    return memcpy(dst, src, n);
}
#endif

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MSG_MAX 8192u
#define STRUCT_MAX 65536u

/* ---- JSON, as the vectors have it -------------------------------------------------------------------------------------- */

typedef struct json {
    char type; /* { [ " 0 t f n */
    char *name, *text;
    double number;
    struct json *child, *next;
} json_t;

static json_t nodes[60000];
static uint32_t node_count;
static char texts[1 << 20];
static uint32_t text_used;

static char *json_text(const char **p)
{
    char *out = texts + text_used;
    for ((*p)++; **p != '"' && **p != 0;) {
        unsigned v, low;
        if (**p == '\\' && sscanf(*p, "\\u%4x", &v) == 1) {
            *p += 6;
            if (v >= 0xD800 && v < 0xDC00 && sscanf(*p, "\\u%4x", &low) == 1) {
                v = 0x10000u + ((v - 0xD800u) << 10) + (low - 0xDC00u);
                *p += 6;
            }
            if (v < 0x80) {
                texts[text_used++] = (char)v;
                continue;
            }
            const uint32_t more = v < 0x800 ? 1 : v < 0x10000 ? 2 : 3;
            texts[text_used++] = (char)((0xFF00u >> (more + 1u) & 0xFFu) | v >> (6u * more));
            for (uint32_t i = more; i-- != 0;) {
                texts[text_used++] = (char)(0x80u | (v >> (6u * i) & 0x3Fu));
            }
        } else {
            *p += **p == '\\' ? 1 : 0;
            texts[text_used++] = *(*p)++;
        }
    }
    (*p)++;
    texts[text_used++] = 0;
    return out;
}

static json_t *json_read(const char **p)
{
    json_t *j = &nodes[node_count++], **tail = &j->child;
    if (node_count >= COUNT(nodes) || text_used > sizeof texts - 20000) {
        fprintf(stderr, "a JSON too big for the test\n");
        exit(2);
    }
    memset(j, 0, sizeof *j);
    j->type = **p;
    if (**p == '{' || **p == '[') {
        const char end = **p == '{' ? '}' : ']';
        for ((*p)++; **p != end;) {
            char *name = NULL;
            if (end == '}') {
                name = json_text(p);
                (*p)++;
            }
            *tail = json_read(p);
            (*tail)->name = name;
            tail = &(*tail)->next;
            *p += **p == ',' ? 1 : 0;
            if (**p == 0) {
                fprintf(stderr, "a JSON cut short\n");
                exit(2);
            }
        }
        (*p)++;
    } else if (**p == '"') {
        j->text = json_text(p);
    } else if (**p == 't' || **p == 'f' || **p == 'n') {
        j->number = **p == 't' ? 1 : 0;
        *p += **p == 'f' ? 5 : 4;
    } else {
        char *end;
        j->type = '0';
        j->number = strtod(*p, &end);
        if (end == *p) {
            fprintf(stderr, "not a JSON: %.40s\n", *p);
            exit(2);
        }
        *p = end;
    }
    return j;
}

static json_t *json_of(const char *text)
{
    return json_read(&text);
}

static json_t *get(const json_t *j, const char *name)
{
    json_t *c = j != NULL ? j->child : NULL;
    while (c != NULL && strcmp(c->name, name) != 0) {
        c = c->next;
    }
    return c;
}

static double number(const json_t *j, const char *name)
{
    const json_t *c = get(j, name);
    return c != NULL ? c->number : 0;
}

static uint32_t length(const json_t *j)
{
    uint32_t n = 0;
    for (const json_t *c = j != NULL ? j->child : NULL; c != NULL; c = c->next) {
        n++;
    }
    return n;
}

static uint32_t hex(const char *s, uint8_t *out, uint32_t cap)
{
    uint32_t n = 0;
    unsigned v;
    while (n < cap && sscanf(s, "%2x", &v) == 1) {
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static bool is(const uint8_t *a, uint32_t n, const uint8_t *want, uint32_t k)
{
    if (k == n && memcmp(a, want, n) == 0) {
        return true;
    }
    fprintf(stderr, "  want ");
    for (uint32_t i = 0; i < k && i < 200; i++) {
        fprintf(stderr, "%02x", want[i]);
    }
    fprintf(stderr, "\n  got  ");
    for (uint32_t i = 0; i < n && i < 200; i++) {
        fprintf(stderr, "%02x", a[i]);
    }
    fprintf(stderr, "\n");
    return false;
}

/* ---- the tables, from the canon ----------------------------------------------------------------------------------------- */

#define SCHEMAS_MAX 128
typedef struct {
    char name[96];
    const json_t *canon;
    devui_schema_t s;
    devui_schema_value_t values[1024];
    devui_schema_list_t lists[64];
    devui_schema_action_t actions[64];
    uint32_t state_size, returns_size[64];
} schema_t;
static schema_t *schemas[SCHEMAS_MAX];
static uint32_t schema_count;

static const char *const type_names[] = {"bool",   "enum",  "int8",    "uint8",     "int16", "uint16", "int32",     "uint32", "float",
                                         "decimal", "decimal32", "ipv4", "text", "bytes", "countdown", "countup", "list"};

static uint8_t type_of(const json_t *f)
{
    const char *t = get(f, "type")->text;
    uint8_t i = 0;
    while (i < COUNT(type_names) && strcmp(t, type_names[i]) != 0) {
        i++;
    }
    if (i == COUNT(type_names)) {
        fprintf(stderr, "an unknown type: %s\n", t);
        exit(2);
    }
    return i;
}

struct aligned_double {
    char c;
    double d;
};

/* sizeof and the alignment of a value alone, in C */
static uint32_t c_size(const devui_schema_value_t *v, uint32_t *align)
{
    switch (v->type) {
    case DEVUI_CT_INT16:
    case DEVUI_CT_UINT16:
        return *align = 2;
    case DEVUI_CT_INT32:
    case DEVUI_CT_UINT32:
    case DEVUI_CT_FLOAT:
    case DEVUI_CT_DECIMAL:
        return *align = 4;
    case DEVUI_CT_COUNTDOWN: /* devui_countdown_t and devui_countup_t, whose first member is what goes out */
    case DEVUI_CT_COUNTUP:
        *align = 4;
        return 8;
    case DEVUI_CT_DECIMAL32:
        *align = (uint32_t)offsetof(struct aligned_double, d);
        return 8;
    case DEVUI_CT_IPV4:
        *align = 1;
        return 4;
    case DEVUI_CT_TEXT:
        *align = 1;
        return v->size + 1u;
    case DEVUI_CT_BYTES:
        *align = 2;
        return (2u + v->size + 1u) & ~1u;
    default:
        return *align = 1;
    }
}

static uint32_t up(uint32_t at, uint32_t align)
{
    return (at + align - 1u) / align * align;
}

static uint32_t bits_of_float(const json_t *hexa, uint32_t none)
{
    uint8_t b[4];
    return hexa == NULL || hexa->type != '"' ? none : hex(hexa->text, b, 4) == 4 ? devui_get_u32(b) : 0;
}

static uint32_t used_values, used_lists;

/* A member of a struct: its value's place inside it, and the places of the `has` and of the count. */
typedef struct {
    const char *name;
    uint32_t size, align, value, beside, count;
    bool placed;
} member_t;

static void place(devui_schema_value_t *v, devui_schema_list_t *lists, member_t *m, uint32_t at)
{
    v->offset = (uint16_t)(at + m->value);
    if ((v->flags & DEVUI_CF_OPTIONAL) != 0) {
        v->has = (uint16_t)(at + m->beside);
    }
    if (v->type == DEVUI_CT_LIST && (v->flags & DEVUI_CF_FIXED) == 0) {
        lists[v->min].count_at = (uint16_t)(at + m->count);
    }
    m->placed = true;
}

/* The entries of a group and the size of its struct: the group in one piece, and after it the items of its lists. The
 * fields `x.a` and `x.b` are in a struct of their own, where the first one is. */
static uint32_t group(schema_t *t, const json_t *fields, uint16_t *first, uint32_t *align_out)
{
    const uint32_t from = used_values, count = length(fields);
    member_t m[128];
    uint32_t at = 0, most = 1, i = 0;
    *first = (uint16_t)from;
    used_values += count;
    if (used_values > COUNT(t->values) || count > COUNT(m)) {
        fprintf(stderr, "a schema too big for the test\n");
        exit(2);
    }
    for (const json_t *f = fields != NULL ? fields->child : NULL; f != NULL; f = f->next, i++) {
        devui_schema_value_t v;
        uint32_t size, align;
        const json_t *to = get(f, "to");
        memset(&v, 0, sizeof v);
        v.type = type_of(f);
        v.flags = (uint8_t)((to != NULL ? (uint32_t)to->number : 0u) | (number(f, "urgent") != 0 ? DEVUI_CF_URGENT : 0u) |
                            (number(f, "null") != 0 ? DEVUI_CF_NULL : 0u) | (number(f, "optional") != 0 ? DEVUI_CF_OPTIONAL : 0u) |
                            (number(f, "fixed") != 0 ? DEVUI_CF_FIXED : 0u));
        v.set = (uint8_t)number(f, "set");
        v.from = (uint8_t)number(f, "from");
        for (double x = number(f, "scale"); x > 1; x /= 10) {
            v.decimals++;
        }
        if (v.type == DEVUI_CT_FLOAT) {
            v.min = bits_of_float(get(f, "min"), DEVUI_SCHEMA_NO_LIMIT);
            v.max = bits_of_float(get(f, "max"), DEVUI_SCHEMA_NO_LIMIT);
            v.tolerance = bits_of_float(get(f, "tolerance"), 0);
        } else if (v.type == DEVUI_CT_TEXT || v.type == DEVUI_CT_BYTES) {
            v.size = (uint16_t)number(f, "max");
        } else if (v.type == DEVUI_CT_ENUM) {
            v.size = (uint16_t)length(get(f, "values"));
        } else {
            v.min = (uint32_t)(int64_t)number(f, "min");
            v.max = (uint32_t)(int64_t)number(f, "max");
            v.tolerance = (uint32_t)number(f, "tolerance");
        }
        memset(&m[i], 0, sizeof m[i]);
        if (v.type == DEVUI_CT_LIST) {
            devui_schema_list_t *l = &t->lists[used_lists];
            memset(l, 0, sizeof *l);
            v.min = used_lists++;
            v.size = (uint16_t)number(f, "count");
            l->items = (uint8_t)length(get(f, "fields"));
            size = group(t, get(f, "fields"), &l->first, &align);
            l->stride = (uint16_t)size;
            size *= v.size;
        } else {
            size = c_size(&v, &align);
        }
        if (v.type == DEVUI_CT_LIST && (v.flags & DEVUI_CF_FIXED) == 0) {
            m[i].value = align; /* struct { uint8_t count; Item items[max]; } */
            size = up(align + size, align);
        }
        if ((v.flags & DEVUI_CF_OPTIONAL) != 0) {
            m[i].value += align; /* struct { bool has; T value; } */
            m[i].count = align;
            size = up(align + size, align);
        }
        m[i].name = get(f, "name")->text;
        m[i].size = size;
        m[i].align = align;
        t->values[from + i] = v;
    }
    for (i = 0; i < count; i++) {
        const char *dot = strchr(m[i].name, '.');
        const size_t root = dot != NULL ? (size_t)(dot - m[i].name) + 1 : 0;
        uint32_t size = 0, align = 1;
        if (m[i].placed) {
            continue;
        }
        for (uint32_t j = i; j < count; j++) { /* itself, or its struct: first how big, and then each one's place */
            if (j == i || (root != 0 && strncmp(m[j].name, m[i].name, root) == 0)) {
                size = up(size, m[j].align) + m[j].size;
                align = m[j].align > align ? m[j].align : align;
            }
        }
        at = up(at, align);
        for (uint32_t j = i, in = 0; j < count; j++) {
            if (j == i || (root != 0 && strncmp(m[j].name, m[i].name, root) == 0)) {
                in = up(in, m[j].align);
                place(&t->values[from + j], t->lists, &m[j], at + in);
                in += m[j].size;
            }
        }
        at += up(size, align);
        most = align > most ? align : most;
    }
    if (up(at, most) > STRUCT_MAX) {
        fprintf(stderr, "a struct too big for the test\n");
        exit(2);
    }
    *align_out = most;
    return up(at, most);
}

/* contrato-1.md, §1.3, and the lists: the bytes of a value at its longest */
static uint32_t worst(const schema_t *t, const devui_schema_value_t *v)
{
    if (v->type == DEVUI_CT_LIST) {
        const devui_schema_list_t *l = &t->lists[v->min];
        uint32_t n = 0, opt = 0;
        for (uint32_t i = 0; i < l->items; i++) {
            n += worst(t, &t->values[l->first + i]);
            opt += (t->values[l->first + i].flags & DEVUI_CF_OPTIONAL) != 0;
        }
        return ((v->flags & DEVUI_CF_FIXED) != 0 ? 0u : 1u) + v->size * (n + (opt + 7) / 8);
    }
    switch (v->type) {
    case DEVUI_CT_TEXT:
        return v->size + (v->size > 254 ? 2u : 1u);
    case DEVUI_CT_BYTES:
        return v->size + 2u;
    case DEVUI_CT_DECIMAL:
    case DEVUI_CT_COUNTDOWN:
    case DEVUI_CT_INT16:
    case DEVUI_CT_UINT16:
        return 2;
    case DEVUI_CT_BOOL:
    case DEVUI_CT_ENUM:
    case DEVUI_CT_INT8:
    case DEVUI_CT_UINT8:
        return 1;
    default:
        return 4;
    }
}

static void schema_add(const char *name, const char *canon, const char *hash, const char *sizes)
{
    schema_t *t = calloc(1, sizeof *t);
    const json_t *c = json_of(canon);
    uint8_t want[32], got[32];
    uint16_t first;
    uint32_t align, i = 0, state = 0, sample = 0;
    char line[80];
    if (t == NULL || schema_count == SCHEMAS_MAX) {
        exit(2);
    }
    schemas[schema_count++] = t;
    snprintf(t->name, sizeof t->name, "%s", name);
    t->canon = c;
    CHECK(hex(hash, want, 32) == 32);
    test_sha256((const uint8_t *)canon, strlen(canon), got);
    CHECK(is(got, 32, want, 32));
    memcpy(t->s.hash, want, 32);
    used_values = used_lists = 0;
    t->state_size = group(t, get(c, "fields"), &first, &align);
    t->s.name = get(c, "name")->text;
    t->s.version = (uint16_t)number(c, "version");
    t->s.field_count = (uint8_t)length(get(c, "fields"));
    t->s.action_count = (uint8_t)length(get(c, "actions"));
    t->s.values = t->values;
    t->s.lists = t->lists;
    t->s.actions = t->actions;
    for (i = 0; i < t->s.field_count; i++) {
        const devui_schema_value_t *v = &t->values[i];
        t->s.set_count = (uint8_t)(t->s.set_count + (v->set != 0));
        t->s.screen_count = (uint8_t)(t->s.screen_count + ((v->flags & DEVUI_CF_SCREEN) != 0));
        t->s.history_only = t->s.history_only || (v->flags & (DEVUI_CF_SCREEN | DEVUI_CF_HISTORY)) == DEVUI_CF_HISTORY;
        state += (v->flags & DEVUI_CF_SCREEN) != 0 ? worst(t, v) : 0;
        sample += (v->flags & DEVUI_CF_HISTORY) != 0 ? worst(t, v) : 0;
    }
    i = 0;
    for (const json_t *a = get(c, "actions")->child; a != NULL; a = a->next, i++) {
        devui_schema_action_t *x = &t->actions[i];
        x->timeout = (uint32_t)number(a, "timeout");
        x->to = (uint8_t)number(a, "to");
        x->role = (uint8_t)number(a, "role");
        x->from = (uint8_t)number(a, "from");
        x->flags = (uint8_t)((number(a, "once") != 0 ? DEVUI_SCHEMA_ONCE : 0u) | (number(a, "reads") != 0 ? DEVUI_SCHEMA_READS : 0u));
        x->param_count = (uint8_t)length(get(a, "params"));
        x->return_count = (uint8_t)length(get(a, "returns"));
        x->params_size = x->param_count != 0 ? (uint16_t)group(t, get(a, "params"), &x->params, &align) : 0;
        t->returns_size[i] = x->return_count != 0 ? group(t, get(a, "returns"), &x->returns, &align) : 0;
    }
    t->s.codec = used_lists != 0 ? devui_schema_lists : NULL;
    snprintf(line, sizeof line, "state=%u sample=%u ", (unsigned)state, (unsigned)sample);
    CHECK(strncmp(sizes, line, strlen(line)) == 0);
}

static schema_t *schema(const char *name)
{
    for (uint32_t i = 0; i < schema_count; i++) {
        if (strcmp(schemas[i]->name, name) == 0) {
            return schemas[i];
        }
    }
    fprintf(stderr, "no schema %s\n", name);
    exit(2);
}

/* ---- the values, from the JSON to the struct ------------------------------------------------------------------------------ */

static void fill(const schema_t *t, uint32_t first, const json_t *names, const json_t *values, uint8_t *base, bool partial);

static void fill_value(const schema_t *t, const devui_schema_value_t *v, const json_t *f, const json_t *x, uint8_t *base, bool partial)
{
    uint8_t *p = base + v->offset;
    const uint32_t none = DEVUI_SCHEMA_NO_LIMIT;
    float nan32;
    memcpy(&nan32, &none, 4);
    if ((v->flags & DEVUI_CF_OPTIONAL) != 0) {
        base[v->has] = x->type != 'n';
        if (x->type == 'n') {
            return;
        }
    }
    switch (v->type) {
    case DEVUI_CT_ENUM: {
        uint8_t i = 0;
        for (const json_t *n = get(f, "values")->child; n != NULL && strcmp(n->text, x->text) != 0; n = n->next) {
            i++;
        }
        p[0] = i;
        break;
    }
    case DEVUI_CT_INT16:
    case DEVUI_CT_UINT16:
    case DEVUI_CT_COUNTDOWN: {
        const uint16_t w = (uint16_t)(int32_t)x->number;
        memcpy(p, &w, 2);
        break;
    }
    case DEVUI_CT_INT32:
    case DEVUI_CT_UINT32:
    case DEVUI_CT_COUNTUP: {
        const uint32_t w = (uint32_t)(int64_t)x->number;
        memcpy(p, &w, 4);
        break;
    }
    case DEVUI_CT_FLOAT:
    case DEVUI_CT_DECIMAL: {
        const float w = x->type == 'n' ? nan32 : (float)x->number;
        memcpy(p, &w, 4);
        break;
    }
    case DEVUI_CT_DECIMAL32: {
        const double w = x->type == 'n' ? (double)nan32 : x->number;
        memcpy(p, &w, 8);
        break;
    }
    case DEVUI_CT_IPV4: {
        unsigned b[4] = {0};
        CHECK(sscanf(x->text, "%u.%u.%u.%u", &b[0], &b[1], &b[2], &b[3]) == 4);
        for (int i = 0; i < 4; i++) {
            p[i] = (uint8_t)b[i];
        }
        break;
    }
    case DEVUI_CT_TEXT: /* one longer than its max fills the place, with no NUL */
        memcpy(p, x->text, strlen(x->text) < v->size ? strlen(x->text) + 1 : v->size + 1u);
        break;
    case DEVUI_CT_BYTES: {
        const uint16_t n = (uint16_t)hex(x->text, p + 2, v->size);
        memcpy(p, &n, 2);
        break;
    }
    case DEVUI_CT_LIST: {
        const devui_schema_list_t *l = &t->lists[v->min];
        uint32_t i = 0;
        for (const json_t *item = x->child; item != NULL; item = item->next, i++) {
            const uint32_t at = partial ? (uint32_t)strtoul(item->name, NULL, 10) : i;
            fill(t, l->first, get(f, "fields"), item, p + at * l->stride, partial);
        }
        if ((v->flags & DEVUI_CF_FIXED) == 0) {
            base[l->count_at] = (uint8_t)i;
        }
        break;
    }
    default:
        p[0] = (uint8_t)(int32_t)x->number;
        break;
    }
}

/* `partial`: a change, which brings only some, and of a list {position: item} */
static void fill(const schema_t *t, uint32_t first, const json_t *names, const json_t *values, uint8_t *base, bool partial)
{
    uint32_t i = first;
    for (const json_t *f = names != NULL ? names->child : NULL; f != NULL; f = f->next, i++) {
        const json_t *x = get(values, get(f, "name")->text);
        if (x == NULL) {
            CHECK(partial || (t->values[i].flags & DEVUI_CF_SCREEN) == 0); /* the state of a reader has no field only of the history */
            continue;
        }
        fill_value(t, &t->values[i], f, x, base, partial);
    }
}

static const json_t *action_json(const schema_t *t, const char *name, uint8_t *at)
{
    const json_t *a = get(t->canon, "actions")->child;
    for (*at = 0; a != NULL && strcmp(get(a, "name")->text, name) != 0; a = a->next) {
        (*at)++;
    }
    if (a == NULL) {
        fprintf(stderr, "no action %s\n", name);
        exit(2);
    }
    return a;
}

/* ---- the records ------------------------------------------------------------------------------------------------------------ */

static uint8_t now_[STRUCT_MAX + 8], old_[STRUCT_MAX + 8], out[MSG_MAX];
static struct {
    unsigned accepted, refused, written, reader_only, answered, handled, emitted, replied, compat, records;
} seen;

/* Memory of exactly n bytes: the sanitizer sees one read or written past it. */
static uint8_t *room_of(uint32_t n)
{
    uint8_t *p = malloc(n != 0 ? n : 1);
    if (p == NULL) {
        exit(2);
    }
    return p;
}

static uint8_t *exact(const uint8_t *b, uint32_t n)
{
    return memcpy(room_of(n), b, n);
}

/* A state the board writes: the message has to come out equal, and one byte less of room is no room. */
static void written(const schema_t *t, const uint8_t *msg, uint32_t len, const char *kind, const char *state)
{
    devui_schema_head_t h;
    uint32_t at = 1, n;
    const bool whole = strcmp(kind, "whole") == 0;
    memset(&h, 0, sizeof h);
    if ((msg[0] & DEVUI_CONTRACT_M_SAMPLE) != 0) {
        h.sample = true;
        h.sample_number = devui_get_u32(msg + 1);
        h.sample_when = devui_get_u32(msg + 5);
        at = 11u + devui_get_u16(msg + 9);
    }
    h.number = devui_get_u16(msg + at + 2);
    if (whole) {
        h.series = devui_get_u32(msg + at + 8);
        h.alive_s = devui_get_u16(msg + at + 12);
    }
    memcpy(old_, now_, sizeof old_);
    memset(now_, 0, sizeof now_);
    fill(t, 0, get(t->canon, "fields"), json_of(state), now_, false);
    n = devui_schema_state(&t->s, now_, whole ? NULL : old_, NULL, &h, out, sizeof out);
    CHECK(is(out, n, msg, len));
    for (uint32_t room = 0; room <= len; room++) {
        uint8_t *p = room_of(room);
        CHECK(devui_schema_state(&t->s, now_, whole ? NULL : old_, NULL, &h, p, room) == (room == len ? len : 0));
        free(p);
    }
    seen.written++;
}

static void requested(const schema_t *t, const uint8_t *bytes, uint32_t len, const char *who, const char *reply, const char *handler)
{
    devui_schema_who_t w;
    devui_schema_request_t r;
    unsigned role, from, boot;
    uint8_t *msg = exact(bytes, len);
    CHECK(sscanf(who, "role=%u from=%u boot=%u", &role, &from, &boot) == 3);
    w.role = (uint8_t)role;
    w.from = (uint8_t)from;
    w.boot = boot;
    w.boot_id = 0;
    const devui_schema_is_t is_ = devui_schema_judge(&t->s, msg, len, &w, NULL, &r);
    if (reply != NULL) {
        uint8_t want[16];
        CHECK(is_ == DEVUI_SCHEMA_IS_REPLY && is(r.reply, r.reply_len, want, hex(reply, want, sizeof want)));
        seen.answered++;
        free(msg);
        return;
    }
    const json_t *h = json_of(handler), *set = get(h, "set");
    if (set != NULL) {
        uint8_t i = 0;
        CHECK(is_ == DEVUI_SCHEMA_IS_SET && r.timeout == 10000);
        for (int pass = 0; pass < 2; pass++) { /* what the change does not bring stays, whatever it is */
            memset(now_, pass == 0 ? 0 : 0xA5, sizeof now_);
            memset(old_, pass == 0 ? 0 : 0xA5, sizeof old_);
            fill(t, 0, get(t->canon, "fields"), set, old_, true);
            CHECK(devui_schema_read_set(&t->s, msg, len, now_));
            CHECK(memcmp(now_, old_, sizeof now_) == 0);
        }
        for (const json_t *f = get(t->canon, "fields")->child; f != NULL; f = f->next, i++) {
            CHECK(devui_schema_asked(&t->s, msg, len, i) == (get(set, get(f, "name")->text) != NULL));
        }
        CHECK(!devui_schema_read_params(&t->s, msg, len, now_));
    } else {
        uint8_t n;
        const json_t *a = action_json(t, get(h, "action")->text, &n), *id = get(h, "id");
        const devui_schema_action_t *x = &t->actions[n];
        CHECK(is_ == DEVUI_SCHEMA_IS_ACTION && r.action == n && r.timeout == x->timeout && r.flags == x->flags);
        CHECK((id != NULL) == ((r.flags & DEVUI_SCHEMA_ONCE) != 0));
        if (id != NULL) {
            uint8_t want[DEVUI_SCHEMA_ID];
            CHECK(is(r.id, sizeof r.id, want, hex(id->text, want, sizeof want)));
        }
        memset(now_, 0xA5, sizeof now_);
        memset(old_, 0xA5, sizeof old_);
        memset(old_, 0, x->params_size);
        fill(t, x->params, get(a, "params"), get(h, "params"), old_, false);
        CHECK(devui_schema_read_params(&t->s, msg, len, now_));
        CHECK(memcmp(now_, old_, sizeof now_) == 0);
        CHECK(!devui_schema_read_set(&t->s, msg, len, now_));
    }
    seen.handled++;
    free(msg);
    for (uint32_t n = 0; n < len; n++) { /* cut anywhere, it is never good */
        msg = exact(bytes, n);
        const devui_schema_is_t cut = devui_schema_judge(&t->s, msg, n, &w, NULL, &r);
        CHECK(cut == (n == 0 ? DEVUI_SCHEMA_IS_OTHER : DEVUI_SCHEMA_IS_REPLY));
        CHECK(n == 0 || (r.reply_len == 3 && r.reply[1] == DEVUI_SCHEMA_INVALID && r.reply[2] == DEVUI_SCHEMA_NO_DETAIL));
        CHECK(!devui_schema_read_set(&t->s, msg, n, now_) && !devui_schema_read_params(&t->s, msg, n, now_));
        free(msg);
    }
}

/* An action to the front, or the reply of one: the same way out. */
static void sent(const schema_t *t, const char *action, const json_t *values, const char *bytes, bool reply)
{
    static uint8_t want[MSG_MAX];
    const uint32_t len = hex(bytes, want, sizeof want);
    uint8_t n;
    const json_t *a = action_json(t, action, &n);
    memset(now_, 0, sizeof now_);
    fill(t, reply ? t->actions[n].returns : t->actions[n].params, get(a, reply ? "returns" : "params"), values, now_, false);
    for (uint32_t room = 0; room <= len + 1; room++) {
        uint8_t *p = room_of(room);
        const uint32_t k = reply ? devui_schema_reply_ok(&t->s, n, now_, p, room) : devui_schema_emit(&t->s, n, now_, p, room);
        CHECK(room < len ? k == 0 : is(p, k, want, len));
        free(p);
    }
}

typedef struct {
    char key[24];
    char *value;
} line_t;

static char *value_of(line_t *l, uint32_t n, const char *key)
{
    for (uint32_t i = 0; i < n; i++) {
        if (strcmp(l[i].key, key) == 0) {
            return l[i].value;
        }
    }
    return NULL;
}

static char *must(line_t *l, uint32_t n, const char *key)
{
    char *v = value_of(l, n, key);
    if (v == NULL) {
        fprintf(stderr, "a record with no %s\n", key);
        exit(2);
    }
    return v;
}

static void record(const char *kind, const char *name, line_t *l, uint32_t n)
{
    static uint8_t msg[MSG_MAX];
    const int before = devui_test_failures;
    const uint32_t kept_nodes = node_count, kept_text = text_used;
    bool keep = false;
    seen.records++;
    if (strcmp(kind, "schema") == 0) {
        if (value_of(l, n, "canon") != NULL) {
            schema_add(name, must(l, n, "canon"), must(l, n, "hash"), must(l, n, "sizes"));
            keep = true;
            seen.accepted++;
        } else {
            must(l, n, "refuse"); /* the generator's, that reads the JSON: a board never sees one */
            seen.refused++;
        }
    } else if (strcmp(kind, "reader") == 0) {
        const schema_t *t = schema(must(l, n, "schema"));
        memset(now_, 0, sizeof now_);
        for (uint32_t i = 1; i + 1 < n; i += 2) {
            char *expect = l[i + 1].value, *state = strchr(expect, ' ');
            CHECK(strcmp(l[i].key, "read") == 0 && strcmp(l[i + 1].key, "expect") == 0);
            if (state != NULL) {
                *state++ = 0;
                written(t, msg, hex(l[i].value, msg, sizeof msg), expect, state);
            } else { /* what only a reader has: a message out of place, or a bad one */
                CHECK(strcmp(expect, "missed") == 0 || strcmp(expect, "outdated") == 0 || strcmp(expect, "refused") == 0);
                seen.reader_only++;
            }
        }
        CHECK((n & 1u) == 1);
    } else if (strcmp(kind, "request") == 0) {
        requested(schema(must(l, n, "schema")), msg, hex(must(l, n, "bytes"), msg, sizeof msg), must(l, n, "who"),
                  value_of(l, n, "reply"), value_of(l, n, "reply") == NULL ? must(l, n, "handler") : NULL);
    } else if (strcmp(kind, "emit") == 0) {
        const json_t *w = json_of(must(l, n, "write"));
        sent(schema(must(l, n, "schema")), get(w, "action")->text, get(w, "params"), must(l, n, "bytes"), false);
        seen.emitted++;
    } else if (strcmp(kind, "reply") == 0) {
        sent(schema(must(l, n, "schema")), must(l, n, "action"), json_of(must(l, n, "values")), must(l, n, "bytes"), true);
        seen.replied++;
    } else if (strcmp(kind, "compat") == 0) {
        must(l, n, "expect"); /* two versions side by side: the generator's and the cloud's */
        seen.compat++;
    } else {
        fprintf(stderr, "an unknown record: %s %s\n", kind, name);
        devui_test_failures++;
    }
    if (devui_test_failures != before) {
        fprintf(stderr, "in: %s %s\n", kind, name);
    }
    if (!keep) {
        node_count = kept_nodes;
        text_used = kept_text;
    }
}

static void vectors(const char *path)
{
    static line_t l[1024];
    char kind[16] = "", *name = NULL, *text, *next;
    uint32_t n = 0;
    long size;
    FILE *f = fopen(path, "rb");
    if (f == NULL || fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        fprintf(stderr, "cannot read %s\n", path);
        exit(2);
    }
    text = malloc((size_t)size + 1);
    if (text == NULL || fread(text, 1, (size_t)size, f) != (size_t)size) {
        exit(2);
    }
    text[size] = 0;
    fclose(f);
    for (char *p = text; *p != 0; p = next) {
        next = strchr(p, '\n');
        next = next != NULL ? next + 1 : p + strlen(p);
        if (next[-1] == '\n') {
            next[-1] = 0;
        }
        p[strcspn(p, "\r")] = 0;
        if (p[0] == ' ') {
            char *space = strchr(p + 2, ' ');
            if (kind[0] == 0 || n == COUNT(l) || space == NULL || (size_t)(space - p - 2) >= sizeof l[0].key) {
                fprintf(stderr, "a line out of place: %.60s\n", p);
                exit(2);
            }
            *space = 0;
            memcpy(l[n].key, p + 2, (size_t)(space - p - 1));
            l[n++].value = space + 1;
        } else if (strcmp(p, "end") == 0) {
            record(kind, name, l, n);
            kind[0] = 0;
            n = 0;
        } else if (p[0] != 0 && p[0] != '#') {
            char *space = strchr(p, ' ');
            if (kind[0] != 0 || space == NULL || (size_t)(space - p) >= sizeof kind) {
                fprintf(stderr, "a line out of place: %.60s\n", p);
                exit(2);
            }
            *space = 0;
            memcpy(kind, p, (size_t)(space - p + 1));
            name = space + 1;
        }
    }
    CHECK(kind[0] == 0);
    free(text);
    printf("%u records: schemas %u and %u refused (the generator's); states written %u, %u only a reader's; requests %u answered and %u "
           "handled; %u actions; %u replies; %u compat (the generator's)\n",
           seen.records, seen.accepted, seen.refused, seen.written, seen.reader_only, seen.answered, seen.handled, seen.emitted,
           seen.replied, seen.compat);
    CHECK(seen.accepted > 0 && seen.refused > 0 && seen.written > 0 && seen.reader_only > 0 && seen.answered > 0 && seen.handled > 0 &&
          seen.emitted > 0 && seen.replied > 0 && seen.compat > 0);
}

/* ---- the tables written as constants ---------------------------------------------------------------------------------------- */

/* What the generator is to write for the schema `lampadas` of the vectors. */
typedef struct {
    uint8_t intensidade;
    struct {
        uint16_t len;
        uint8_t data[3];
    } cor;
} LampadasLampada;
typedef struct {
    uint16_t id;
    char nome[11];
    bool has_volume;
    uint8_t volume;
} LampadasAlarme;
typedef struct {
    LampadasLampada lampadas[64];
    struct {
        uint8_t count;
        LampadasAlarme items[4];
    } alarmes;
    float alvo;
    float limite;
} LampadasState;
typedef struct {
    uint16_t id;
} LampadasOrdenarId;
typedef struct {
    struct {
        uint8_t count;
        LampadasOrdenarId items[8];
    } ids;
} LampadasOrdenar;
typedef struct {
    char nota[601];
} LampadasLerReply;
typedef struct {
    char texto[301];
    bool has_som;
    bool som;
} LampadasAvisar;

#define AT(type, member) (uint16_t)offsetof(type, member)
static const devui_schema_value_t lampadas_values[] DEVUI_RODATA = {
    /* min, max, tolerance, offset, has, size, type, flags, decimals, set, from */
    {0u, 0u, 0u, AT(LampadasState, lampadas), 0u, 64u, DEVUI_CT_LIST, DEVUI_CF_SCREEN | DEVUI_CF_FIXED, 0u, 2u, 3u},
    {1u, 0u, 0u, AT(LampadasState, alarmes.items), 0u, 4u, DEVUI_CT_LIST, DEVUI_CF_SCREEN, 0u, 0u, 0u},
    {0xC1200000u, 0x424A0000u, 0u, AT(LampadasState, alvo), 0u, 0u, DEVUI_CT_FLOAT, DEVUI_CF_SCREEN, 0u, 1u, 1u},
    {0xFFFF8001u, 32767u, 0u, AT(LampadasState, limite), 0u, 0u, DEVUI_CT_DECIMAL, DEVUI_CF_SCREEN | DEVUI_CF_NULL, 1u, 2u, 3u},
    /* 4: lampadas */
    {0u, 200u, 0u, AT(LampadasLampada, intensidade), 0u, 0u, DEVUI_CT_UINT8, 0u, 0u, 0u, 0u},
    {0u, 0u, 0u, AT(LampadasLampada, cor), 0u, 3u, DEVUI_CT_BYTES, 0u, 0u, 0u, 0u},
    /* 6: alarmes */
    {0u, 65535u, 0u, AT(LampadasAlarme, id), 0u, 0u, DEVUI_CT_UINT16, 0u, 0u, 0u, 0u},
    {0u, 0u, 0u, AT(LampadasAlarme, nome), 0u, 10u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u},
    {0u, 255u, 0u, AT(LampadasAlarme, volume), AT(LampadasAlarme, has_volume), 0u, DEVUI_CT_UINT8, DEVUI_CF_OPTIONAL, 0u, 0u, 0u},
    /* 9: ordenar, and its ids */
    {2u, 0u, 0u, AT(LampadasOrdenar, ids.items), 0u, 8u, DEVUI_CT_LIST, 0u, 0u, 0u, 0u},
    {1u, 65535u, 0u, AT(LampadasOrdenarId, id), 0u, 0u, DEVUI_CT_UINT16, 0u, 0u, 0u, 0u},
    /* 11: the reply of ler */
    {0u, 0u, 0u, AT(LampadasLerReply, nota), 0u, 600u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u},
    /* 12: avisar */
    {0u, 0u, 0u, AT(LampadasAvisar, texto), 0u, 300u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u},
    {0u, 0u, 0u, AT(LampadasAvisar, som), AT(LampadasAvisar, has_som), 0u, DEVUI_CT_BOOL, DEVUI_CF_OPTIONAL, 0u, 0u, 0u},
};
static const devui_schema_list_t lampadas_lists[] DEVUI_RODATA = {
    /* first, stride, count_at, items */
    {4u, (uint16_t)sizeof(LampadasLampada), 0u, 2u},
    {6u, (uint16_t)sizeof(LampadasAlarme), AT(LampadasState, alarmes.count), 3u},
    {10u, (uint16_t)sizeof(LampadasOrdenarId), AT(LampadasOrdenar, ids.count), 1u},
};
static const devui_schema_action_t lampadas_actions[] DEVUI_RODATA = {
    /* timeout, params, returns, params_size, param_count, return_count, to, role, from, flags */
    {10000u, 9u, 0u, (uint16_t)sizeof(LampadasOrdenar), 1u, 0u, 1u, 2u, 3u, 0u},
    {10000u, 0u, 11u, 0u, 0u, 1u, 1u, 3u, 3u, DEVUI_SCHEMA_READS},
    {0u, 12u, 0u, (uint16_t)sizeof(LampadasAvisar), 2u, 0u, 2u, 0u, 0u, 0u},
};
static const devui_schema_t lampadas = {
    "lampadas", lampadas_values, lampadas_lists, devui_schema_lists, lampadas_actions,
    {0x96, 0x7b, 0x62, 0x1c, 0xe6, 0xaf, 0xbe, 0x8c, 0xdf, 0x07, 0x07, 0x4f, 0x3f, 0xfc, 0xb6, 0xc9,
     0x52, 0xa5, 0xfa, 0xbb, 0x26, 0x6c, 0xda, 0x67, 0xca, 0xe6, 0x64, 0xf8, 0xf0, 0xad, 0x9b, 0xa6},
    1u, 4u, 3u, 4u, 3u, false};

static void constants(void)
{
    const schema_t *t = schema("lampadas");
    for (uint32_t i = 0; i < COUNT(lampadas_values); i++) {
        const devui_schema_value_t *a = &lampadas_values[i], *b = &t->values[i];
        CHECK(a->min == b->min && a->max == b->max && a->tolerance == b->tolerance && a->offset == b->offset && a->has == b->has);
        CHECK(a->size == b->size && a->type == b->type && a->flags == b->flags && a->decimals == b->decimals && a->set == b->set);
        CHECK(a->from == b->from);
    }
    for (uint32_t i = 0; i < COUNT(lampadas_lists); i++) {
        const devui_schema_list_t *a = &lampadas_lists[i], *b = &t->lists[i];
        CHECK(a->first == b->first && a->stride == b->stride && a->count_at == b->count_at && a->items == b->items);
    }
    for (uint32_t i = 0; i < COUNT(lampadas_actions); i++) {
        const devui_schema_action_t *a = &lampadas_actions[i], *b = &t->actions[i];
        CHECK(a->timeout == b->timeout && a->params == b->params && a->returns == b->returns && a->params_size == b->params_size);
        CHECK(a->param_count == b->param_count && a->return_count == b->return_count && a->to == b->to && a->role == b->role);
        CHECK(a->from == b->from && a->flags == b->flags);
    }
    CHECK(t->state_size == sizeof(LampadasState) && t->returns_size[1] == sizeof(LampadasLerReply));
    CHECK(memcmp(lampadas.hash, t->s.hash, 32) == 0 && lampadas.version == t->s.version);
    CHECK(lampadas.field_count == t->s.field_count && lampadas.action_count == t->s.action_count);
    CHECK(lampadas.screen_count == t->s.screen_count && lampadas.set_count == t->s.set_count && lampadas.history_only == t->s.history_only);
}

/* ---- what the vectors do not say ---------------------------------------------------------------------------------------------- */

static devui_schema_is_t ask(const uint8_t *msg, uint32_t len, uint8_t role, const devui_schema_once_t *once, devui_schema_request_t *r)
{
    const devui_schema_who_t w = {7, 99, role, DEVUI_SCHEMA_PEOPLE};
    return devui_schema_judge(&lampadas, msg, len, &w, once, r);
}

static void state(void)
{
    static LampadasState a, b;
    devui_schema_head_t h = {7, 0, 0, 3, 30, false, false};
    const uint8_t only[] = {0x05}, none[] = {0};
    uint32_t n;
    memset(&a, 0, sizeof a);
    a.alvo = 1;
    a.alarmes.count = 1;
    memcpy(a.alarmes.items[0].nome, "abcdefghi\xC3\xA7", 11); /* 11 bytes and no NUL: the character that does not fit goes whole */
    b = a;
    b.alvo = NAN;
    b.limite = 5000; /* past what the type holds */
    n = devui_schema_state(&lampadas, &b, &a, NULL, &h, out, sizeof out);
    CHECK(is(out, n, (const uint8_t *)"\xd1\x01\0\x03\0\x0c\0\0\xc0\x7f\xff\x7f", 12));
    /* only what the caller says, and a list that did not change says it has nothing */
    n = devui_schema_state(&lampadas, &b, &a, only, &h, out, sizeof out);
    CHECK(is(out, n, (const uint8_t *)"\xd1\x01\0\x03\0\x05\0\0\0\xc0\x7f", 11));
    n = devui_schema_state(&lampadas, &b, &a, none, &h, out, sizeof out);
    CHECK(is(out, n, (const uint8_t *)"\xd1\x01\0\x03\0", 5));
    /* a quantity past the end is the list full */
    b = a;
    b.alarmes.count = 200;
    n = devui_schema_state(&lampadas, &b, &a, NULL, &h, out, sizeof out);
    CHECK(n == 5 + 1 + 2 + 3 * (1 + 1 + 2 + 1) && out[5] == 2 && out[6] == 4 && out[7] == 3);
    /* the text cut, and the optional one that comes and goes */
    b = a;
    b.alarmes.items[0].has_volume = true;
    n = devui_schema_state(&lampadas, &b, &a, NULL, &h, out, sizeof out);
    CHECK(is(out, n, (const uint8_t *)"\xd1\x01\0\x03\0\x02\x01\xff\x01\0\0\x09" "abcdefghi\0", 22));
    /* no room at all, and no buffer to write in */
    CHECK(devui_schema_state(&lampadas, &b, &a, NULL, &h, NULL, 0) == 0);
}

/* A field only of the history, which the cloud takes out before the pages: the ones of both go in the screen too. The
 * bytes are gen_esquema.py's, and gen_contrato.py's for the sample alone. */
static void samples(void)
{
    typedef struct {
        uint8_t a;
        char b[10];
        bool c;
    } so_t;
    static const devui_schema_value_t values[] = {
        {0u, 255u, 0u, AT(so_t, a), 0u, 0u, DEVUI_CT_UINT8, DEVUI_CF_SCREEN | DEVUI_CF_HISTORY, 0u, 0u, 0u},
        {0u, 0u, 0u, AT(so_t, b), 0u, 9u, DEVUI_CT_TEXT, DEVUI_CF_HISTORY, 0u, 0u, 0u},
        {0u, 0u, 0u, AT(so_t, c), 0u, 0u, DEVUI_CT_BOOL, DEVUI_CF_SCREEN | DEVUI_CF_URGENT, 0u, 0u, 0u},
    };
    static const devui_schema_t so = {"so", values, NULL, NULL, NULL, {0xfa, 0xe8, 0x3c, 0x79}, 3u, 3u, 0u, 2u, 0u, true};
    const so_t now = {5, "xy", true}, before = {4, "other", true};
    devui_schema_head_t h = {7, 258, 772, 9, 30, true, false};
    uint32_t n = devui_schema_state(&so, &now, NULL, NULL, &h, out, sizeof out);
    CHECK(is(out, n, (const uint8_t *)"\xd7\x02\x01\0\0\x04\x03\0\0\x04\0\x05\x02xy\x03\0\x09\0\xfa\xe8\x3c\x79\x07\0\0\0\x1e\0\x05\x01", 31));
    n = devui_schema_state(&so, &now, &before, NULL, &h, out, sizeof out);
    CHECK(is(out, n, (const uint8_t *)"\xd3\x02\x01\0\0\x04\x03\0\0\x04\0\x05\x02xy\x03\0\x09\0\x01\x05", 21));
    n = devui_schema_state(&so, &now, &now, NULL, &h, out, sizeof out);
    CHECK(is(out, n, (const uint8_t *)"\xd3\x02\x01\0\0\x04\x03\0\0\x04\0\x05\x02xy\x03\0\x09\0", 19));
    h.sample_only = true;
    n = devui_schema_state(&so, &now, NULL, NULL, &h, out, sizeof out);
    CHECK(is(out, n, (const uint8_t *)"\xd2\x02\x01\0\0\x04\x03\0\0\x04\0\x05\x02xy", 15));
}

static void requests(void)
{
    static LampadasState s;
    devui_schema_request_t r;
    uint8_t set[] = {0xE0, 0x96, 0x7b, 0x62, 0x1c, 0x02, 0, 0, 0, 0};
    const uint8_t reply[] = {0xE2, 6};
    static uint8_t text[8];
    CHECK(ask((const uint8_t *)"\xDF", 1, 1, NULL, &r) == DEVUI_SCHEMA_IS_OTHER && ask(text, 0, 1, NULL, &r) == DEVUI_SCHEMA_IS_OTHER);
    /* the ends of a float's range are in it, and an infinite never is */
    const struct {
        float v;
        bool good;
    } floats[] = {{-10, true}, {50.5f, true}, {-10.001f, false}, {50.501f, false}, {INFINITY, false}, {-INFINITY, false}, {-0.0f, true}};
    for (uint32_t i = 0; i < COUNT(floats); i++) {
        memcpy(set + 6, &floats[i].v, 4);
        CHECK(ask(set, sizeof set, 1, NULL, &r) == (floats[i].good ? DEVUI_SCHEMA_IS_SET : DEVUI_SCHEMA_IS_REPLY));
        CHECK(floats[i].good || (r.reply[1] == DEVUI_SCHEMA_INVALID && r.reply[2] == 1));
        CHECK(devui_schema_read_set(&lampadas, set, sizeof set, &s) == floats[i].good);
    }
    /* another device's session has no origin: forbidden, before the range */
    const devui_schema_who_t device = {7, 0, DEVUI_SCHEMA_OWNER, 0};
    CHECK(devui_schema_judge(&lampadas, set, sizeof set, &device, NULL, &r) == DEVUI_SCHEMA_IS_REPLY && is(r.reply, r.reply_len, reply, 2));
    /* nor has one without a role any, whatever its origin: 0 is not above the owner */
    devui_schema_who_t nobody = {7, 0, 0, DEVUI_SCHEMA_PEOPLE};
    const uint8_t read[] = {0xE1, 0x96, 0x7b, 0x62, 0x1c, 1}; /* `ler`, that even a reader may */
    CHECK(devui_schema_judge(&lampadas, set, sizeof set, &nobody, NULL, &r) == DEVUI_SCHEMA_IS_REPLY && is(r.reply, r.reply_len, reply, 2));
    CHECK(ask(read, sizeof read, DEVUI_SCHEMA_READER, NULL, &r) == DEVUI_SCHEMA_IS_ACTION);
    CHECK(devui_schema_judge(&lampadas, read, sizeof read, &nobody, NULL, &r) == DEVUI_SCHEMA_IS_REPLY && is(r.reply, r.reply_len, reply, 2));
    for (uint32_t role = 4; role < 256; role++) { /* nor one of a role that is not known here */
        nobody.role = (uint8_t)role;
        CHECK(devui_schema_judge(&lampadas, set, sizeof set, &nobody, NULL, &r) == DEVUI_SCHEMA_IS_REPLY && is(r.reply, r.reply_len, reply, 2));
        CHECK(devui_schema_judge(&lampadas, read, sizeof read, &nobody, NULL, &r) == DEVUI_SCHEMA_IS_REPLY && is(r.reply, r.reply_len, reply, 2));
    }
    CHECK(!devui_schema_asked(&lampadas, set, 5, 2) && devui_schema_asked(&lampadas, set, 6, 2) && !devui_schema_asked(&lampadas, set, 6, 200));
    /* what goes to nobody is not written */
    CHECK(devui_schema_emit(&lampadas, 0, &s, out, sizeof out) == 0 && devui_schema_emit(&lampadas, 3, &s, out, sizeof out) == 0);
    CHECK(devui_schema_reply_ok(&lampadas, 2, &s, out, sizeof out) == 0);
    CHECK(devui_schema_reply_ok(&lampadas, 0, NULL, out, sizeof out) == 2 && out[0] == 0xE2 && out[1] == 0);
    /* every result, by its size */
    const uint8_t sizes[] = {2, 3, 3, 8, 2, 2, 2, 2, 2, 2, 6, 2};
    for (uint8_t i = 0; i < COUNT(sizes); i++) {
        CHECK(devui_schema_reply(&lampadas, i, 0x01020304u, out) == sizes[i] && out[1] == i);
    }
}

/* The longest list there is, where the number of items that changed meets the mark of all of them. */
static void longest(void)
{
    typedef struct {
        uint8_t all[255];
        uint8_t count;
        uint8_t some[255];
    } two_t;
    static const devui_schema_value_t values[] = {
        {0u, 0u, 0u, AT(two_t, all), 0u, 255u, DEVUI_CT_LIST, DEVUI_CF_SCREEN | DEVUI_CF_FIXED, 0u, 2u, 3u},
        {1u, 0u, 0u, AT(two_t, some), 0u, 255u, DEVUI_CT_LIST, DEVUI_CF_SCREEN, 0u, 0u, 0u},
        {0u, 200u, 0u, 0u, 0u, 0u, DEVUI_CT_UINT8, 0u, 0u, 0u, 0u},
    };
    static const devui_schema_list_t lists[] = {{2u, 1u, 0u, 1u}, {2u, 1u, AT(two_t, count), 1u}};
    static const devui_schema_t s = {"two", values, lists, devui_schema_lists, NULL, {1, 2, 3, 4}, 1u, 2u, 0u, 2u, 1u, false};
    static const two_t zero = {{0}, 0, {0}};
    static two_t a, b;
    static uint8_t set[7 + 3 * 255] = {0xE0, 1, 2, 3, 4, 1, 255};
    const devui_schema_who_t w = {7, 0, DEVUI_SCHEMA_OPERATOR, DEVUI_SCHEMA_API};
    const devui_schema_head_t h = {7, 0, 0, 3, 30, false, false};
    devui_schema_request_t r;
    for (uint32_t k = 0; k <= 255; k++) { /* k items that changed, of 1 byte: each with its position while it is not longer */
        a = zero;
        memset(a.all, 9, k);
        const uint32_t n = devui_schema_state(&s, &a, &zero, NULL, &h, out, sizeof out);
        CHECK(k == 0 ? n == 5 : n == 7 + (2 * k <= 255 ? 2 * k : 255) && out[5] == 1 && out[6] == (2 * k <= 255 ? k : 255));
    }
    /* of two items, one: as long either way, and it goes by its position; then the list that empties, and back */
    a = zero;
    a.count = 2;
    b = a;
    b.some[1] = 8;
    CHECK(is(out, devui_schema_state(&s, &b, &a, NULL, &h, out, sizeof out), (const uint8_t *)"\xd1\x01\0\x03\0\x02\x02\x01\x01\x08", 10));
    CHECK(is(out, devui_schema_state(&s, &zero, &a, NULL, &h, out, sizeof out), (const uint8_t *)"\xd1\x01\0\x03\0\x02\0\0", 8));
    CHECK(is(out, devui_schema_state(&s, &a, &zero, NULL, &h, out, sizeof out), (const uint8_t *)"\xd1\x01\0\x03\0\x02\x02\xff\0\0", 10));
    /* in a request 255 is how many, as any other: every position goes */
    for (uint32_t i = 0; i < 255; i++) {
        set[7 + 3 * i] = (uint8_t)i;
        set[8 + 3 * i] = 1;
        set[9 + 3 * i] = (uint8_t)(i % 200);
    }
#define JUDGE(len) devui_schema_judge(&s, set, (len), &w, NULL, &r)
#define INVALID_AT(len, at) (JUDGE(len) == DEVUI_SCHEMA_IS_REPLY && r.reply_len == 3 && r.reply[1] == DEVUI_SCHEMA_INVALID && r.reply[2] == (at))
    a = zero;
    CHECK(JUDGE(sizeof set) == DEVUI_SCHEMA_IS_SET && devui_schema_read_set(&s, set, sizeof set, &a));
    CHECK(a.all[0] == 0 && a.all[199] == 199 && a.all[254] == 54 && a.count == 0);
    set[sizeof set - 1] = 201;
    CHECK(INVALID_AT(sizeof set, 0));
    set[sizeof set - 3] = 253; /* a position twice: the form, before the range */
    CHECK(INVALID_AT(sizeof set, 255));
    set[6] = 0; /* no item at all */
    CHECK(INVALID_AT(7, 255));
    set[6] = 1;
    CHECK(JUDGE(10) == DEVUI_SCHEMA_IS_SET);
    set[8] = 0; /* an item with nothing asked, and with a value it does not have */
    CHECK(INVALID_AT(9, 255) && INVALID_AT(10, 255));
    set[8] = 3;
    CHECK(INVALID_AT(10, 255) && INVALID_AT(11, 255));
#undef INVALID_AT
#undef JUDGE
}

/* Texts that are not UTF-8, or that have a zero, are of a wrong form, as to any reader. */
static void utf8(void)
{
    static const struct {
        const char *text;
        uint8_t len;
        bool good;
    } cases[] = {{"\xC3\xA7", 2, true},      {"\xF0\x9F\x98\x80", 4, true}, {"a\0b", 3, false},  {"\xC3", 1, false},         {"\xC0\x80", 2, false},
                 {"\xE0\x80\x80", 3, false}, {"\xED\xA0\x80", 3, false},    {"\xFF", 1, false}, {"\xF4\x90\x80\x80", 4, false}, {"\x80", 1, false},
                 {"\0", 1, false},          {"ab\0", 3, false},         {"", 0, true}};
    const schema_t *t = schema("meetings");
    const devui_schema_who_t w = {7, 0, DEVUI_SCHEMA_OWNER, DEVUI_SCHEMA_PEOPLE};
    uint8_t msg[16] = {0xE1}, n;
    devui_schema_request_t r;
    action_json(t, "alarme.testar", &n);
    memcpy(msg + 1, t->s.hash, 4);
    msg[5] = n;
    for (uint32_t i = 0; i < COUNT(cases); i++) {
        msg[7] = cases[i].len;
        memcpy(msg + 8, cases[i].text, cases[i].len);
        CHECK(devui_schema_judge(&t->s, msg, 8u + cases[i].len, &w, NULL, &r) ==
              (cases[i].good ? DEVUI_SCHEMA_IS_ACTION : DEVUI_SCHEMA_IS_REPLY));
    }
}

/* What is empty: only with `null`, an optional one never, in a list too; an infinite not even with it. And a zero in a
 * text, of a field, of an item and of one with its length in 2 bytes. */
static void empty(void)
{
    typedef struct {
        bool has_o, has_f;
        float o, f, n, d;
        struct {
            uint8_t count;
            struct {
                bool has_x;
                float x;
                char t[4];
            } items[2];
        } l;
        char t[301];
    } params_t;
    typedef struct {
        char t[4];
        double d;
    } state_t;
    static const devui_schema_value_t values[] = {
        {0u, 0u, 0u, AT(state_t, t), 0u, 3u, DEVUI_CT_TEXT, DEVUI_CF_SCREEN, 0u, 2u, 3u},
        {0x80000001u, 0x7FFFFFFFu, 0u, AT(state_t, d), 0u, 0u, DEVUI_CT_DECIMAL32, DEVUI_CF_SCREEN | DEVUI_CF_NULL, 2u, 2u, 3u},
        /* 2: the params */
        {0xFFFF8001u, 32767u, 0u, AT(params_t, o), AT(params_t, has_o), 0u, DEVUI_CT_DECIMAL, DEVUI_CF_OPTIONAL, 1u, 0u, 0u},
        {DEVUI_SCHEMA_NO_LIMIT, DEVUI_SCHEMA_NO_LIMIT, 0u, AT(params_t, f), AT(params_t, has_f), 0u, DEVUI_CT_FLOAT, DEVUI_CF_OPTIONAL, 0u, 0u, 0u},
        {DEVUI_SCHEMA_NO_LIMIT, DEVUI_SCHEMA_NO_LIMIT, 0u, AT(params_t, n), 0u, 0u, DEVUI_CT_FLOAT, DEVUI_CF_NULL, 0u, 0u, 0u},
        {0xFFFF8001u, 32767u, 0u, AT(params_t, d), 0u, 0u, DEVUI_CT_DECIMAL, DEVUI_CF_NULL, 1u, 0u, 0u},
        {0u, 0u, 0u, AT(params_t, l.items), 0u, 2u, DEVUI_CT_LIST, 0u, 0u, 0u, 0u},
        {0u, 0u, 0u, AT(params_t, t), 0u, 300u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u},
        /* 8: the list's item */
        {DEVUI_SCHEMA_NO_LIMIT, DEVUI_SCHEMA_NO_LIMIT, 0u, (uint16_t)(AT(params_t, l.items[0].x) - AT(params_t, l.items)),
         (uint16_t)(AT(params_t, l.items[0].has_x) - AT(params_t, l.items)), 0u, DEVUI_CT_FLOAT, DEVUI_CF_OPTIONAL, 0u, 0u, 0u},
        {0u, 0u, 0u, (uint16_t)(AT(params_t, l.items[0].t) - AT(params_t, l.items)), 0u, 3u, DEVUI_CT_TEXT, 0u, 0u, 0u, 0u},
    };
    static const devui_schema_list_t lists[] = {{8u, (uint16_t)sizeof(((params_t *)0)->l.items[0]), AT(params_t, l.count), 2u}};
    static const devui_schema_action_t actions[] = {{10000u, 2u, 0u, (uint16_t)sizeof(params_t), 6u, 0u, 1u, 2u, 3u, 0u}};
    static const devui_schema_t s = {"empty", values, lists, devui_schema_lists, actions, {1, 2, 3, 4}, 1u, 2u, 1u, 2u, 2u, false};
    /* 0 action, 6 optionals, 7 o, 9 f, 13 n, 17 d, 19 count, 20 item's optionals, 21 x, 25 its t, 28 t */
    static const uint8_t good[] = {0xE1, 1, 2, 3, 4, 0, 3, 5, 0, 0, 0, 0x80, 0x3F, 0, 0, 0xC0, 0x7F, 0, 0x80,
                                   1, 1, 0, 0, 0x80, 0x3F, 2, 'a', 'b', 2, 0, 'c', 'd'};
    static const struct {
        uint8_t at, len, bytes[4], detail;
    } cases[] = {
        {7, 2, {0, 0x80}, 0},           {9, 4, {0, 0, 0xC0, 0x7F}, 1},  {9, 4, {0, 0, 0x80, 0x7F}, 1},  {13, 4, {0, 0, 0x80, 0x7F}, 2},
        {13, 4, {0, 0, 0x80, 0xFF}, 2}, {21, 4, {0, 0, 0xC0, 0x7F}, 4}, {21, 4, {0, 0, 0x80, 0xFF}, 4}, {27, 1, {0}, 255},
        {26, 1, {0}, 255},              {30, 1, {0}, 255},              {31, 1, {0}, 255},              {13, 4, {1, 0, 0x80, 0xFF}, 254},
    };
    const devui_schema_who_t w = {7, 0, DEVUI_SCHEMA_OPERATOR, DEVUI_SCHEMA_PEOPLE};
    devui_schema_request_t r;
    params_t p;
    state_t st;
    CHECK(devui_schema_judge(&s, good, sizeof good, &w, NULL, &r) == DEVUI_SCHEMA_IS_ACTION && devui_schema_read_params(&s, good, sizeof good, &p));
    CHECK(p.has_o && p.o == 0.5f && p.has_f && p.f == 1 && isnan(p.n) && isnan(p.d) && p.l.count == 1 && p.l.items[0].has_x);
    CHECK(strcmp(p.l.items[0].t, "ab") == 0 && strcmp(p.t, "cd") == 0);
    for (uint32_t i = 0; i < COUNT(cases); i++) {
        uint8_t msg[sizeof good];
        memcpy(msg, good, sizeof good);
        memcpy(msg + cases[i].at, cases[i].bytes, cases[i].len);
        const devui_schema_is_t is_ = devui_schema_judge(&s, msg, sizeof msg, &w, NULL, &r);
        const bool passes = cases[i].detail == 254; /* a NaN of any other bits is the same empty one */
        CHECK(passes ? is_ == DEVUI_SCHEMA_IS_ACTION
                     : is_ == DEVUI_SCHEMA_IS_REPLY && r.reply_len == 3 && r.reply[1] == DEVUI_SCHEMA_INVALID && r.reply[2] == cases[i].detail);
        CHECK(devui_schema_read_params(&s, msg, sizeof msg, &p) == passes);
    }
    static const uint8_t zero[] = {0xE0, 1, 2, 3, 4, 1, 3, 'a', 0, 'b'}, none[] = {0xE0, 1, 2, 3, 4, 2, 0, 0, 0, 0x80};
    CHECK(devui_schema_judge(&s, zero, sizeof zero, &w, NULL, &r) == DEVUI_SCHEMA_IS_REPLY);
    CHECK(r.reply[1] == DEVUI_SCHEMA_INVALID && r.reply[2] == DEVUI_SCHEMA_NO_DETAIL);
    CHECK(!devui_schema_read_set(&s, zero, sizeof zero, &st));
    CHECK(devui_schema_judge(&s, none, sizeof none, &w, NULL, &r) == DEVUI_SCHEMA_IS_SET);
    CHECK(devui_schema_read_set(&s, none, sizeof none, &st) && isnan(st.d));
}

static void once(void)
{
    const schema_t *t = schema("gatepulse");
    devui_schema_who_t w = {7, 99, DEVUI_SCHEMA_OPERATOR, DEVUI_SCHEMA_API};
    devui_schema_once_t o;
    devui_schema_request_t r;
    uint8_t msg[18] = {0xE1}, n;
    uint32_t bytes = sizeof o; /* what the header says it takes */
    CHECK(bytes == 161);
    memset(&o, 0, sizeof o);
    action_json(t, "gate.open", &n);
    memcpy(msg + 1, t->s.hash, 4);
    msg[5] = n;
    msg[6] = 1;
    devui_put_u32(msg + 14, 99); /* the BOOT_ID, as the API sends it */
#define JUDGE() devui_schema_judge(&t->s, msg, sizeof msg, &w, &o, &r)
#define ANSWERS(...)                                                                             \
    do {                                                                                         \
        const uint8_t want_[] = {0xE2, __VA_ARGS__};                                             \
        CHECK(JUDGE() == DEVUI_SCHEMA_IS_REPLY && is(r.reply, r.reply_len, want_, sizeof want_)); \
    } while (0)
    CHECK(JUDGE() == DEVUI_SCHEMA_IS_ACTION && JUDGE() == DEVUI_SCHEMA_IS_ACTION); /* to judge it is not to run it */
    CHECK(devui_schema_once_start(&o, r.id));
    ANSWERS(DEVUI_SCHEMA_PENDING);
    devui_schema_once_end(&o, r.id, DEVUI_SCHEMA_OK, 0); /* r.id is of zeros now: of nobody */
    ANSWERS(DEVUI_SCHEMA_PENDING);
    devui_schema_once_end(&o, msg + 6, DEVUI_SCHEMA_OK, 0);
    ANSWERS(DEVUI_SCHEMA_REPEATED);
    devui_schema_once_end(&o, msg + 6, DEVUI_SCHEMA_REFUSED, 4);
    ANSWERS(DEVUI_SCHEMA_REFUSED, 4);
    devui_schema_once_end(&o, msg + 6, DEVUI_SCHEMA_EXPIRED, 0);
    ANSWERS(DEVUI_SCHEMA_EXPIRED);
    w.boot_id = 0; /* none: a request with 0 is not of this boot */
    ANSWERS(DEVUI_SCHEMA_RESTARTED, 7, 0, 0, 0);
    devui_put_u32(msg + 14, 0);
    ANSWERS(DEVUI_SCHEMA_RESTARTED, 7, 0, 0, 0);
    devui_put_u32(msg + 14, 7);
    ANSWERS(DEVUI_SCHEMA_EXPIRED);
    devui_schema_once_forget(&o, msg + 6);
    CHECK(o.count == 0 && JUDGE() == DEVUI_SCHEMA_IS_ACTION);
    /* 16 are kept; the first one still runs, and it is the second that goes */
    for (uint8_t i = 1; i <= 17; i++) {
        msg[6] = i;
        CHECK(JUDGE() == DEVUI_SCHEMA_IS_ACTION && devui_schema_once_start(&o, r.id));
        if (i > 1) {
            devui_schema_once_end(&o, msg + 6, DEVUI_SCHEMA_OK, 0);
        }
    }
    CHECK(o.count == 16);
    msg[6] = 1;
    ANSWERS(DEVUI_SCHEMA_PENDING);
    msg[6] = 3;
    ANSWERS(DEVUI_SCHEMA_REPEATED);
    msg[6] = 17;
    ANSWERS(DEVUI_SCHEMA_REPEATED);
    msg[6] = 2;
    CHECK(JUDGE() == DEVUI_SCHEMA_IS_ACTION);
    for (uint32_t i = 0; i < 16; i++) {
        o.seen[i].result = DEVUI_SCHEMA_PENDING;
    }
    CHECK(!devui_schema_once_start(&o, msg + 6) && o.count == 16);
#undef ANSWERS
#undef JUDGE
}

/* Any bytes: an answer or the program, never a crash, and what is let through is always read. */
static void noise(void)
{
    static const uint8_t roles[] = {DEVUI_SCHEMA_OWNER, DEVUI_SCHEMA_OPERATOR, DEVUI_SCHEMA_READER};
    uint32_t x = 1, passed = 0;
    for (uint32_t i = 0; i < 200000; i++) {
        const schema_t *t = schemas[i % schema_count];
        uint8_t b[40];
        devui_schema_request_t r;
        const devui_schema_who_t w = {7, 0, roles[i % 3], DEVUI_SCHEMA_PEOPLE};
        for (uint32_t k = 0; k < sizeof b; k++) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            b[k] = (uint8_t)((x & 0x300u) == 0 ? x >> 24 : x & 3u);
        }
        const uint32_t len = 5u + (x >> 8) % (1u + i / 3u % 35u); /* most requests are short */
        b[0] = (uint8_t)(0xE0u | (b[0] & 1u));
        memcpy(b + 1, t->s.hash, 4);
        uint8_t *msg = exact(b, len);
        const devui_schema_is_t is_ = devui_schema_judge(&t->s, msg, len, &w, NULL, &r);
        CHECK(is_ != DEVUI_SCHEMA_IS_OTHER);
        CHECK(devui_schema_read_set(&t->s, msg, len, now_) == (is_ == DEVUI_SCHEMA_IS_SET) || r.reply[1] == DEVUI_SCHEMA_FORBIDDEN);
        CHECK(devui_schema_read_params(&t->s, msg, len, now_) == (is_ == DEVUI_SCHEMA_IS_ACTION) || r.reply[1] == DEVUI_SCHEMA_FORBIDDEN ||
              r.reply[1] == DEVUI_SCHEMA_RESTARTED);
        passed += is_ != DEVUI_SCHEMA_IS_REPLY;
        free(msg);
    }
    CHECK(passed > 100);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: test_schema <esquema-2.vec>\n");
        return 2;
    }
    vectors(argv[1]);
    if (argc > 2 && strcmp(argv[2], "--tables") == 0) {
        for (uint32_t i = 0; i < schema_count; i++) {
            printf("vector %s\n", schemas[i]->name);
            print_tables(&schemas[i]->s, schemas[i]->state_size);
        }
        return 0;
    }
    constants();
    state();
    samples();
    requests();
    longest();
    utf8();
    empty();
    once();
    noise();
#ifdef DEVUI_PGM
    CHECK(flash_reads > 0);
#endif
    for (uint32_t i = 0; i < schema_count; i++) {
        free(schemas[i]);
    }
    return TEST_RESULT();
}

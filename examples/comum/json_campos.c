/* The few JSON fields the F2 examples read (json_campos.h). The whole object is checked on every read, so a message
 * with an error after the member asked for is refused too; nothing is read past len. */
#include "json_campos.h"

#include <limits.h>
#include <string.h>

#define MAX_DEPTH 8    /* nested objects and arrays skipped inside a member's value */
#define MAX_DIGITS 9   /* jc_int: up to 999999999, so a long of 32 bits never overflows */
#define KEY_CAP 64     /* the longest key compared; a longer one is never one of the examples' */
#define TOO_LONG (-3)  /* string_at: the decoded string does not fit */

typedef struct {
    const uint8_t *p;
    const uint8_t *end;
} cur_t;

static void ws(cur_t *c)
{
    while (c->p < c->end && (*c->p == ' ' || *c->p == '\t' || *c->p == '\n' || *c->p == '\r')) {
        c->p++;
    }
}

/* One UTF-8 sequence at p: its length (1 to 4) and code point, or 0 when it is not valid (a stray continuation byte,
 * a sequence cut by the end, an overlong form, a surrogate, a code point past U+10FFFF). */
static size_t utf8_one(const uint8_t *p, const uint8_t *end, uint32_t *cp)
{
    size_t n, i;
    uint32_t v, min;
    if (p >= end) {
        return 0;
    }
    if (p[0] < 0x80u) {
        *cp = p[0];
        return 1;
    }
    if ((p[0] & 0xE0u) == 0xC0u) {
        n = 2, v = p[0] & 0x1Fu, min = 0x80u;
    } else if ((p[0] & 0xF0u) == 0xE0u) {
        n = 3, v = p[0] & 0x0Fu, min = 0x800u;
    } else if ((p[0] & 0xF8u) == 0xF0u) {
        n = 4, v = p[0] & 0x07u, min = 0x10000u;
    } else {
        return 0;
    }
    if ((size_t)(end - p) < n) {
        return 0;
    }
    for (i = 1; i < n; i++) {
        if ((p[i] & 0xC0u) != 0x80u) {
            return 0;
        }
        v = (v << 6) | (p[i] & 0x3Fu);
    }
    if (v < min || v > 0x10FFFFu || (v >= 0xD800u && v <= 0xDFFFu)) {
        return 0;
    }
    *cp = v;
    return n;
}

static size_t utf8_put(uint8_t b[4], uint32_t cp)
{
    if (cp < 0x80u) {
        b[0] = (uint8_t)cp;
        return 1;
    }
    if (cp < 0x800u) {
        b[0] = (uint8_t)(0xC0u | (cp >> 6));
        b[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        b[0] = (uint8_t)(0xE0u | (cp >> 12));
        b[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        b[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    b[0] = (uint8_t)(0xF0u | (cp >> 18));
    b[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
    b[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
    b[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
    return 4;
}

static int hex4(cur_t *c, uint32_t *v)
{
    uint32_t x = 0;
    int i;
    if (c->end - c->p < 4) {
        return -1;
    }
    for (i = 0; i < 4; i++) {
        uint8_t h = c->p[i];
        x <<= 4;
        if (h >= '0' && h <= '9') {
            x |= (uint32_t)(h - '0');
        } else if (h >= 'a' && h <= 'f') {
            x |= (uint32_t)(h - 'a' + 10);
        } else if (h >= 'A' && h <= 'F') {
            x |= (uint32_t)(h - 'A' + 10);
        } else {
            return -1;
        }
    }
    c->p += 4;
    *v = x;
    return 0;
}

/* The string at c (its opening quote), decoded into out when out is not NULL (NUL-terminated, at most cap - 1 bytes).
 * strict: a decoded control character (U+0000 to U+001F, U+007F) refuses it, as a name never holds one. The length
 * in bytes, JC_BAD (malformed: a raw control character, a bad escape, a lone surrogate, invalid UTF-8, no closing
 * quote), or TOO_LONG. */
static int string_at(cur_t *c, char *out, size_t cap, bool strict)
{
    size_t n = 0;
    bool fits = true;
    if (c->p >= c->end || *c->p != '"') {
        return JC_BAD;
    }
    c->p++;
    for (;;) {
        uint8_t b[4];
        size_t k;
        uint32_t cp;
        if (c->p >= c->end) {
            return JC_BAD;
        }
        if (*c->p == '"') {
            c->p++;
            break;
        }
        if (*c->p < 0x20u) { /* JSON allows no raw control character in a string */
            return JC_BAD;
        }
        if (*c->p == '\\') {
            uint8_t e;
            if (c->end - c->p < 2) {
                return JC_BAD;
            }
            e = c->p[1];
            c->p += 2;
            switch (e) {
            case '"':
            case '\\':
            case '/':
                cp = e;
                break;
            case 'b':
                cp = 0x08u;
                break;
            case 'f':
                cp = 0x0Cu;
                break;
            case 'n':
                cp = 0x0Au;
                break;
            case 'r':
                cp = 0x0Du;
                break;
            case 't':
                cp = 0x09u;
                break;
            case 'u':
                if (hex4(c, &cp) != 0) {
                    return JC_BAD;
                }
                if (cp >= 0xD800u && cp <= 0xDBFFu) { /* a high surrogate: its low half must follow */
                    uint32_t lo;
                    if (c->end - c->p < 2 || c->p[0] != '\\' || c->p[1] != 'u') {
                        return JC_BAD;
                    }
                    c->p += 2;
                    if (hex4(c, &lo) != 0 || lo < 0xDC00u || lo > 0xDFFFu) {
                        return JC_BAD;
                    }
                    cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                    return JC_BAD;
                }
                break;
            default:
                return JC_BAD;
            }
            k = utf8_put(b, cp);
        } else {
            k = utf8_one(c->p, c->end, &cp);
            if (k == 0) {
                return JC_BAD;
            }
            memcpy(b, c->p, k);
            c->p += k;
        }
        if (strict && (cp < 0x20u || cp == 0x7Fu)) {
            return JC_BAD;
        }
        if (out != NULL) {
            if (fits && n + k < cap) {
                memcpy(out + n, b, k);
            } else {
                fits = false; /* read on to the closing quote: the caller may still need the cursor past it */
            }
        }
        n += k;
        if (n > (size_t)INT_MAX) {
            return JC_BAD;
        }
    }
    if (out != NULL) {
        if (!fits) {
            out[0] = '\0';
            return TOO_LONG;
        }
        out[n] = '\0';
    }
    return (int)n;
}

/* A number at c, by the JSON grammar: -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)?. *integer tells whether it had no
 * fraction nor exponent and at most MAX_DIGITS digits, and then *v is its value. 0 or JC_BAD. */
static int number_at(cur_t *c, long *v, bool *integer)
{
    bool neg = false;
    long x = 0;
    int digits = 0;
    *integer = true;
    if (c->p < c->end && *c->p == '-') {
        neg = true;
        c->p++;
    }
    if (c->p >= c->end || *c->p < '0' || *c->p > '9') {
        return JC_BAD;
    }
    if (*c->p == '0') { /* no leading zeros: 0 is the only number that starts with it */
        c->p++;
        digits = 1;
    } else {
        while (c->p < c->end && *c->p >= '0' && *c->p <= '9') {
            if (++digits <= MAX_DIGITS) {
                x = x * 10 + (*c->p - '0');
            }
            c->p++;
        }
    }
    if (c->p < c->end && *c->p == '.') {
        *integer = false;
        c->p++;
        if (c->p >= c->end || *c->p < '0' || *c->p > '9') {
            return JC_BAD;
        }
        while (c->p < c->end && *c->p >= '0' && *c->p <= '9') {
            c->p++;
        }
    }
    if (c->p < c->end && (*c->p == 'e' || *c->p == 'E')) {
        *integer = false;
        c->p++;
        if (c->p < c->end && (*c->p == '+' || *c->p == '-')) {
            c->p++;
        }
        if (c->p >= c->end || *c->p < '0' || *c->p > '9') {
            return JC_BAD;
        }
        while (c->p < c->end && *c->p >= '0' && *c->p <= '9') {
            c->p++;
        }
    }
    if (digits > MAX_DIGITS) {
        *integer = false;
    }
    *v = neg ? -x : x;
    return 0;
}

static int literal_at(cur_t *c, const char *word)
{
    size_t n = strlen(word);
    if ((size_t)(c->end - c->p) < n || memcmp(c->p, word, n) != 0) {
        return JC_BAD;
    }
    c->p += n;
    return 0;
}

static int skip_value(cur_t *c, int depth);

/* An object or an array at c, skipped with its contents. */
static int skip_container(cur_t *c, int depth)
{
    bool object = *c->p == '{';
    uint8_t close = (uint8_t)(object ? '}' : ']');
    c->p++;
    ws(c);
    if (c->p < c->end && *c->p == close) {
        c->p++;
        return 0;
    }
    for (;;) {
        if (object) {
            if (string_at(c, NULL, 0, false) < 0) {
                return JC_BAD;
            }
            ws(c);
            if (c->p >= c->end || *c->p != ':') {
                return JC_BAD;
            }
            c->p++;
        }
        if (skip_value(c, depth) != 0) {
            return JC_BAD;
        }
        ws(c);
        if (c->p >= c->end) {
            return JC_BAD;
        }
        if (*c->p == ',') {
            c->p++;
            ws(c);
            continue;
        }
        if (*c->p == close) {
            c->p++;
            return 0;
        }
        return JC_BAD;
    }
}

static int skip_value(cur_t *c, int depth)
{
    long v;
    bool integer;
    ws(c);
    if (c->p >= c->end) {
        return JC_BAD;
    }
    switch (*c->p) {
    case '"':
        return string_at(c, NULL, 0, false) < 0 ? JC_BAD : 0;
    case '{':
    case '[':
        return depth >= MAX_DEPTH ? JC_BAD : skip_container(c, depth + 1);
    case 't':
        return literal_at(c, "true");
    case 'f':
        return literal_at(c, "false");
    case 'n':
        return literal_at(c, "null");
    default:
        return number_at(c, &v, &integer);
    }
}

/* Walks the whole object: 0 with *at on the value of the first member named key, JC_MISSING when none (key NULL:
 * never), or JC_BAD when the data is not one well-formed JSON object (whitespace around it allowed). */
static int find(const uint8_t *data, size_t len, const char *key, cur_t *at)
{
    char k[KEY_CAP];
    int found = JC_MISSING;
    cur_t c;
    if (data == NULL) {
        return JC_BAD;
    }
    c.p = data;
    c.end = data + len;
    ws(&c);
    if (c.p >= c.end || *c.p != '{') {
        return JC_BAD;
    }
    c.p++;
    ws(&c);
    if (c.p < c.end && *c.p == '}') {
        c.p++;
    } else {
        for (;;) {
            int kl = string_at(&c, k, sizeof k, false);
            if (kl == JC_BAD) {
                return JC_BAD;
            }
            ws(&c);
            if (c.p >= c.end || *c.p != ':') {
                return JC_BAD;
            }
            c.p++;
            ws(&c);
            if (found == JC_MISSING && key != NULL && kl >= 0 && strlen(key) == (size_t)kl &&
                memcmp(k, key, (size_t)kl) == 0) {
                found = 0;
                *at = c;
            }
            if (skip_value(&c, 0) != 0) {
                return JC_BAD;
            }
            ws(&c);
            if (c.p >= c.end) {
                return JC_BAD;
            }
            if (*c.p == ',') {
                c.p++;
                ws(&c);
                continue;
            }
            if (*c.p == '}') {
                c.p++;
                break;
            }
            return JC_BAD;
        }
    }
    ws(&c);
    return c.p == c.end ? found : JC_BAD;
}

int jc_string(const uint8_t *data, size_t len, const char *key, char *out, size_t cap)
{
    cur_t c;
    int r;
    if (out == NULL || cap == 0) {
        return JC_BAD;
    }
    out[0] = '\0';
    r = find(data, len, key, &c);
    if (r != 0) {
        return r;
    }
    r = string_at(&c, out, cap, true);
    if (r < 0) {
        out[0] = '\0';
        return JC_BAD;
    }
    return r;
}

int jc_int(const uint8_t *data, size_t len, const char *key, long *out)
{
    cur_t c;
    long v;
    bool integer;
    int r = find(data, len, key, &c);
    if (r != 0) {
        return r;
    }
    if (c.p >= c.end || (*c.p != '-' && (*c.p < '0' || *c.p > '9')) || number_at(&c, &v, &integer) != 0 ||
        !integer) {
        return JC_BAD;
    }
    *out = v;
    return 0;
}

int jc_bool(const uint8_t *data, size_t len, const char *key, bool *out)
{
    cur_t c;
    int r = find(data, len, key, &c);
    if (r != 0) {
        return r;
    }
    if (literal_at(&c, "true") == 0) {
        *out = true;
        return 0;
    }
    if (literal_at(&c, "false") == 0) {
        *out = false;
        return 0;
    }
    return JC_BAD;
}

int jc_check(const uint8_t *data, size_t len)
{
    cur_t c;
    return find(data, len, NULL, &c) == JC_BAD ? JC_BAD : 0;
}

int jc_utf8_chars(const char *s)
{
    const uint8_t *p = (const uint8_t *)s;
    const uint8_t *end = p + strlen(s);
    int n = 0;
    while (p < end) {
        uint32_t cp;
        size_t k = utf8_one(p, end, &cp);
        if (k == 0 || n == INT_MAX) {
            return -1;
        }
        p += k;
        n++;
    }
    return n;
}

size_t jc_escape(char *out, size_t cap, const char *s)
{
    static const char hex[] = "0123456789abcdef";
    size_t n = 0, i;
    for (; *s != '\0'; s++) {
        char b[6];
        size_t k;
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') {
            b[0] = '\\', b[1] = (char)ch, k = 2;
        } else if (ch < 0x20u || ch == 0x7Fu) {
            b[0] = '\\', b[1] = 'u', b[2] = '0', b[3] = '0', b[4] = hex[ch >> 4], b[5] = hex[ch & 0xFu], k = 6;
        } else {
            b[0] = (char)ch, k = 1;
        }
        for (i = 0; i < k; i++, n++) {
            if (n + 1 < cap) {
                out[n] = b[i];
            }
        }
    }
    if (cap > 0) {
        out[n < cap ? n : cap - 1] = '\0';
    }
    return n;
}

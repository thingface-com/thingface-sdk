/* devui_file's pure part: see devui_file_parse.h. */
#include "devui_file_parse.h"

#include <string.h>

uint32_t devui_file_parts(uint32_t size, uint32_t part)
{
    if (size == 0u || part == 0u) {
        return 0u;
    }
    return (uint32_t)(((uint64_t)size + part - 1u) / part);
}

uint32_t devui_file_part_len(uint32_t size, uint32_t part, uint32_t n)
{
    uint32_t count = devui_file_parts(size, part);
    if (n == 0u || n > count) {
        return 0u;
    }
    return n < count ? part : size - part * (count - 1u);
}

static const char *skip_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) {
        p++;
    }
    return p;
}

/* p at an opening quote: the byte after the closing one, or NULL when the text ends first. */
static const char *skip_string(const char *p, const char *end)
{
    for (p++; p < end; p++) {
        if (*p == '\\') {
            p++;
        } else if (*p == '"') {
            return p + 1;
        }
    }
    return NULL;
}

/* p at the first byte of a value: the byte after it, or NULL. */
static const char *skip_value(const char *p, const char *end)
{
    unsigned depth = 0;
    if (p >= end) {
        return NULL;
    }
    if (*p == '"') {
        return skip_string(p, end);
    }
    if (*p != '{' && *p != '[') {
        const char *q = p;
        while (q < end && *q != ',' && *q != '}' && *q != ']' && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r') {
            q++;
        }
        return q > p ? q : NULL;
    }
    while (p < end) {
        if (*p == '"') {
            p = skip_string(p, end);
            if (p == NULL) {
                return NULL;
            }
            continue;
        }
        if (*p == '{' || *p == '[') {
            depth++;
        } else if (*p == '}' || *p == ']') {
            depth--;
            if (depth == 0u) {
                return p + 1;
            }
        }
        p++;
    }
    return NULL;
}

const char *devui_file_json_find(const char *in, size_t len, const char *key, size_t *vlen)
{
    const char *end = in + len;
    const char *p;
    size_t klen = strlen(key);
    if (in == NULL) {
        return NULL;
    }
    p = skip_ws(in, end);
    if (p >= end || *p != '{') {
        return NULL;
    }
    {
        /* the object whole, closed, with nothing after it: an answer cut short is never read by halves */
        const char *close = skip_value(p, end);
        if (close == NULL || skip_ws(close, end) != end) {
            return NULL;
        }
    }
    p = skip_ws(p + 1, end);
    while (p < end && *p == '"') {
        const char *k = p + 1;
        const char *after = skip_string(p, end);
        const char *v;
        const char *vend;
        if (after == NULL) {
            return NULL;
        }
        v = skip_ws(after, end);
        if (v >= end || *v != ':') {
            return NULL;
        }
        v = skip_ws(v + 1, end);
        vend = skip_value(v, end);
        if (vend == NULL) {
            return NULL;
        }
        /* the keys of the cloud's answers have no escape: a plain comparison */
        if ((size_t)(after - 1 - k) == klen && memcmp(k, key, klen) == 0) {
            *vlen = (size_t)(vend - v);
            return v;
        }
        p = skip_ws(vend, end);
        if (p < end && *p == ',') {
            p = skip_ws(p + 1, end);
        }
    }
    return NULL;
}

static bool number(const char *v, size_t n, uint32_t *out)
{
    uint64_t x = 0;
    size_t i;
    if (n == 0u || n > 10u) {
        return false;
    }
    for (i = 0; i < n; i++) {
        if (v[i] < '0' || v[i] > '9') {
            return false;
        }
        x = x * 10u + (uint64_t)(v[i] - '0');
    }
    if (x > 0xFFFFFFFFull) {
        return false;
    }
    *out = (uint32_t)x;
    return true;
}

bool devui_file_json_u32(const char *in, size_t len, const char *key, uint32_t *out)
{
    size_t n = 0;
    const char *v = devui_file_json_find(in, len, key, &n);
    return v != NULL && number(v, n, out);
}

bool devui_file_json_bool(const char *in, size_t len, const char *key, bool *out)
{
    size_t n = 0;
    const char *v = devui_file_json_find(in, len, key, &n);
    if (v != NULL && n == 4u && memcmp(v, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (v != NULL && n == 5u && memcmp(v, "false", 5) == 0) {
        *out = false;
        return true;
    }
    return false;
}

static int hex(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool devui_file_json_str(const char *in, size_t len, const char *key, char *out, size_t cap)
{
    size_t n = 0;
    size_t o = 0;
    size_t i;
    const char *v = devui_file_json_find(in, len, key, &n);
    if (v == NULL || n < 2u || v[0] != '"' || v[n - 1u] != '"' || cap == 0u) {
        return false;
    }
    for (i = 1; i + 1u < n; i++) {
        uint32_t c = (uint8_t)v[i];
        if (c == '\\') {
            if (++i + 1u >= n) {
                return false;
            }
            switch (v[i]) {
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case '/': c = '/'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u': {
                int a, b, d, e;
                /* the four digits, all before the closing quote (the content ends at n - 2) */
                if (i + 4u > n - 2u) {
                    return false;
                }
                a = hex(v[i + 1u]);
                b = hex(v[i + 2u]);
                d = hex(v[i + 3u]);
                e = hex(v[i + 4u]);
                if (a < 0 || b < 0 || d < 0 || e < 0) {
                    return false;
                }
                c = (uint32_t)((a << 12) | (b << 8) | (d << 4) | e);
                i += 4u;
                /* a surrogate never comes in what the cloud writes here (an address, an id, a date): refused */
                if (c >= 0xD800u && c <= 0xDFFFu) {
                    return false;
                }
                break;
            }
            default:
                return false;
            }
            if (c >= 0x80u) {
                /* \uXXXX above ASCII, as UTF-8 (two or three bytes) */
                size_t need = c < 0x800u ? 2u : 3u;
                if (o + need >= cap) {
                    return false;
                }
                if (need == 2u) {
                    out[o++] = (char)(0xC0u | (c >> 6));
                } else {
                    out[o++] = (char)(0xE0u | (c >> 12));
                    out[o++] = (char)(0x80u | ((c >> 6) & 0x3Fu));
                }
                out[o++] = (char)(0x80u | (c & 0x3Fu));
                continue;
            }
        }
        if (o + 1u >= cap) {
            return false;
        }
        out[o++] = (char)c;
    }
    out[o] = '\0';
    return true;
}

bool devui_file_json_have(const char *in, size_t len, const char *key, uint32_t parts, uint8_t *map, size_t map_bytes)
{
    size_t n = 0;
    const char *v = devui_file_json_find(in, len, key, &n);
    const char *p;
    const char *end;
    if (v == NULL || n < 2u || v[0] != '[' || v[n - 1u] != ']' || (size_t)((parts + 7u) / 8u) > map_bytes) {
        return false;
    }
    memset(map, 0, map_bytes);
    end = v + n - 1u;
    p = skip_ws(v + 1, end);
    while (p < end) {
        const char *q = p;
        uint32_t x = 0;
        while (q < end && *q >= '0' && *q <= '9') {
            q++;
        }
        if (!number(p, (size_t)(q - p), &x) || x == 0u || x > parts) {
            return false;
        }
        map[(x - 1u) / 8u] = (uint8_t)(map[(x - 1u) / 8u] | (1u << ((x - 1u) % 8u)));
        p = skip_ws(q, end);
        if (p < end) {
            if (*p != ',') {
                return false;
            }
            p = skip_ws(p + 1, end);
            if (p >= end) {
                return false; /* a comma and nothing after it */
            }
        }
    }
    return true;
}

bool devui_file_json_escape(const char *s, char *out, size_t cap)
{
    size_t o = 0;
    if (s == NULL || cap == 0u) {
        return false;
    }
    for (; *s != '\0'; s++) {
        uint8_t c = (uint8_t)*s;
        if (c < 0x20u || c == 0x7Fu) {
            return false;
        }
        if (c == '"' || c == '\\') {
            if (o + 2u >= cap) {
                return false;
            }
            out[o++] = '\\';
        } else if (o + 1u >= cap) {
            return false;
        }
        out[o++] = (char)c;
    }
    out[o] = '\0';
    return true;
}

/* The JSON fields of the F2 examples (examples/comum/json_campos.c, copied into the Arduino examples), on the PC: the
 * members of one flat object as the page's JSON.stringify writes it; malformed or hostile data is refused, and the
 * data, which is not NUL-terminated, is never read past its length (each case runs on an exact allocation, for
 * ASan). */

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "devui_test.h"
#include "json_campos.h"

/* Each call on a copy of exactly strlen(s) bytes, no NUL after it. */
static uint8_t *exact(const char *s, size_t *n)
{
    *n = strlen(s);
    uint8_t *b = malloc(*n ? *n : 1u);
    memcpy(b, s, *n);
    return b;
}

static int str(const char *json, const char *key, char *out, size_t cap)
{
    size_t n;
    uint8_t *b = exact(json, &n);
    int r = jc_string(b, n, key, out, cap);
    free(b);
    return r;
}

static int num(const char *json, const char *key, long *out)
{
    size_t n;
    uint8_t *b = exact(json, &n);
    int r = jc_int(b, n, key, out);
    free(b);
    return r;
}

static int boolean(const char *json, const char *key, bool *out)
{
    size_t n;
    uint8_t *b = exact(json, &n);
    int r = jc_bool(b, n, key, out);
    free(b);
    return r;
}

static int check(const char *json)
{
    size_t n;
    uint8_t *b = exact(json, &n);
    int r = jc_check(b, n);
    free(b);
    return r;
}

static void test_strings(void)
{
    char out[16];
    CHECK(str("{\"nome\":\"Ana\"}", "nome", out, sizeof out) == 3);
    CHECK_STREQ(out, "Ana");
    CHECK(str(" { \"a\" : 1 , \"nome\" : \"Bia\" } ", "nome", out, sizeof out) == 3); /* whitespace anywhere */
    CHECK_STREQ(out, "Bia");
    CHECK(str("{\"nome\":\"\"}", "nome", out, sizeof out) == 0);
    CHECK_STREQ(out, "");
    /* the escapes of JSON, decoded: quote, backslash, slash, \u to UTF-8 (2, 3 and 4 bytes, a surrogate pair) */
    CHECK(str("{\"nome\":\"a\\\"b\\\\c\\/\"}", "nome", out, sizeof out) == 6);
    CHECK_STREQ(out, "a\"b\\c/");
    CHECK(str("{\"nome\":\"S\\u00e3o\"}", "nome", out, sizeof out) == 4);
    CHECK_STREQ(out, "S\xc3\xa3o");
    CHECK(str("{\"nome\":\"\\u20AC\"}", "nome", out, sizeof out) == 3);
    CHECK_STREQ(out, "\xe2\x82\xac");
    CHECK(str("{\"nome\":\"\\ud83d\\ude00\"}", "nome", out, sizeof out) == 4);
    CHECK_STREQ(out, "\xf0\x9f\x98\x80");
    CHECK(str("{\"nome\":\"S\xc3\xa3o\"}", "nome", out, sizeof out) == 4); /* raw UTF-8 as it is */
    CHECK_STREQ(out, "S\xc3\xa3o");
    /* the first member of that name decides, and only at the first level */
    CHECK(str("{\"nome\":\"um\",\"nome\":\"dois\"}", "nome", out, sizeof out) == 2);
    CHECK_STREQ(out, "um");
    CHECK(str("{\"x\":{\"nome\":\"dentro\"}}", "nome", out, sizeof out) == JC_MISSING);
    CHECK(str("{\"x\":[\"nome\",\"y\"],\"nome\":\"fora\"}", "nome", out, sizeof out) == 4);
    CHECK_STREQ(out, "fora");
    /* a key written with an escape is the same key */
    CHECK(str("{\"n\\u006fme\":\"Ana\"}", "nome", out, sizeof out) == 3);
    /* the key must be the whole key */
    CHECK(str("{\"nomes\":\"Ana\"}", "nome", out, sizeof out) == JC_MISSING);
    CHECK(str("{\"nom\":\"Ana\"}", "nome", out, sizeof out) == JC_MISSING);
    CHECK(str("{}", "nome", out, sizeof out) == JC_MISSING);
}

static void test_string_bounds(void)
{
    char out[4];
    CHECK(str("{\"nome\":\"abc\"}", "nome", out, sizeof out) == 3); /* cap - 1 bytes fit */
    CHECK_STREQ(out, "abc");
    CHECK(str("{\"nome\":\"abcd\"}", "nome", out, sizeof out) == JC_BAD); /* one more does not */
    CHECK_STREQ(out, "");
    CHECK(str("{\"nome\":\"\xc3\xa3\xc3\xa3\"}", "nome", out, sizeof out) == JC_BAD); /* bytes count, not chars */
    CHECK(str("{\"nome\":\"abc\"}", "nome", out, 0) == JC_BAD);
    CHECK(jc_string((const uint8_t *)"{}", 2, "nome", NULL, 4) == JC_BAD);
    /* a key too long to be one of the examples' is skipped, never matched nor fatal */
    CHECK(str("{\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\":1,"
              "\"nome\":\"ok\"}", "nome", out, sizeof out) == 2);
}

/* Hostile strings: what a name never holds, and malformed escapes. */
static void test_string_hostile(void)
{
    char out[16];
    CHECK(str("{\"nome\":\"a\\nb\"}", "nome", out, sizeof out) == JC_BAD);     /* a control character, escaped */
    CHECK(str("{\"nome\":\"a\\u0000b\"}", "nome", out, sizeof out) == JC_BAD); /* a NUL would cut the C string */
    CHECK(str("{\"nome\":\"a\\u007fb\"}", "nome", out, sizeof out) == JC_BAD); /* DEL */
    CHECK(str("{\"nome\":\"a\x7f\"}", "nome", out, sizeof out) == JC_BAD);
    CHECK(str("{\"nome\":\"a\tb\"}", "nome", out, sizeof out) == JC_BAD);      /* raw: not even JSON */
    CHECK(str("{\"nome\":\"\\ud83d\"}", "nome", out, sizeof out) == JC_BAD);    /* a lone high surrogate */
    CHECK(str("{\"nome\":\"\\ude00\"}", "nome", out, sizeof out) == JC_BAD);    /* a lone low one */
    CHECK(str("{\"nome\":\"\\ud83d\\u0041\"}", "nome", out, sizeof out) == JC_BAD);
    CHECK(str("{\"nome\":\"\\ud83d/ude00\"}", "nome", out, sizeof out) == JC_BAD); /* the low half without its \\ */
    CHECK(str("{\"nome\":\"\\u00g0\"}", "nome", out, sizeof out) == JC_BAD);
    CHECK(str("{\"nome\":\"\\u00e\"}", "nome", out, sizeof out) == JC_BAD);
    CHECK(str("{\"nome\":\"\\x41\"}", "nome", out, sizeof out) == JC_BAD);
    CHECK(str("{\"nome\":\"\xc3\"}", "nome", out, sizeof out) == JC_BAD);         /* a cut sequence */
    CHECK(str("{\"nome\":\"\x80\"}", "nome", out, sizeof out) == JC_BAD);         /* a stray continuation byte */
    CHECK(str("{\"nome\":\"\xc0\xaf\"}", "nome", out, sizeof out) == JC_BAD);     /* overlong '/' */
    CHECK(str("{\"nome\":\"\xed\xa0\x80\"}", "nome", out, sizeof out) == JC_BAD); /* a surrogate in UTF-8 */
    CHECK(str("{\"nome\":\"\xf4\x90\x80\x80\"}", "nome", out, sizeof out) == JC_BAD); /* past U+10FFFF */
    /* a control character escaped in another member's string is fine: only the value asked for is a name */
    CHECK(str("{\"x\":\"a\\nb\",\"nome\":\"ok\"}", "nome", out, sizeof out) == 2);
    /* but a raw one there is no JSON at all: the document is refused, though the value asked for is fine */
    CHECK(str("{\"x\":\"a\tb\",\"nome\":\"ok\"}", "nome", out, sizeof out) == JC_BAD);
    /* the value of another type */
    CHECK(str("{\"nome\":3}", "nome", out, sizeof out) == JC_BAD);
    CHECK(str("{\"nome\":null}", "nome", out, sizeof out) == JC_BAD);
    CHECK(str("{\"nome\":[\"Ana\"]}", "nome", out, sizeof out) == JC_BAD);
}

static void test_ints(void)
{
    long v = 7;
    CHECK(num("{\"n\":0}", "n", &v) == 0 && v == 0);
    CHECK(num("{\"n\":42}", "n", &v) == 0 && v == 42);
    CHECK(num("{\"n\":-40}", "n", &v) == 0 && v == -40);
    CHECK(num("{\"n\":-0}", "n", &v) == 0 && v == 0);
    CHECK(num("{\"n\":999999999}", "n", &v) == 0 && v == 999999999L);  /* nine digits */
    CHECK(num("{\"n\":-999999999}", "n", &v) == 0 && v == -999999999L);
    v = 7;
    CHECK(num("{\"n\":1000000000}", "n", &v) == JC_BAD && v == 7); /* ten: refused, never wrapped */
    CHECK(num("{\"n\":99999999999999999999999}", "n", &v) == JC_BAD && v == 7);
    CHECK(num("{\"n\":1.5}", "n", &v) == JC_BAD);
    CHECK(num("{\"n\":1.0}", "n", &v) == JC_BAD); /* a fraction, even .0 */
    CHECK(num("{\"n\":1e3}", "n", &v) == JC_BAD);
    CHECK(num("{\"n\":01}", "n", &v) == JC_BAD); /* leading zeros are not JSON */
    CHECK(num("{\"n\":+1}", "n", &v) == JC_BAD);
    CHECK(num("{\"n\":-}", "n", &v) == JC_BAD);
    CHECK(num("{\"n\":\"5\"}", "n", &v) == JC_BAD);
    CHECK(num("{\"n\":true}", "n", &v) == JC_BAD);
    CHECK(num("{\"n\":1}", "m", &v) == JC_MISSING && v == 7);
    CHECK(num("{\"x\":1.5e-3,\"n\":3}", "n", &v) == 0 && v == 3); /* another member's number in full JSON form */
}

static void test_bools(void)
{
    bool b = false;
    CHECK(boolean("{\"b\":true}", "b", &b) == 0 && b);
    CHECK(boolean("{\"b\":false}", "b", &b) == 0 && !b);
    CHECK(boolean("{\"b\":1}", "b", &b) == JC_BAD);
    CHECK(boolean("{\"b\":\"true\"}", "b", &b) == JC_BAD);
    CHECK(boolean("{\"b\":tru}", "b", &b) == JC_BAD);
    CHECK(boolean("{\"b\":truex}", "b", &b) == JC_BAD);
    CHECK(boolean("{\"b\":null}", "b", &b) == JC_BAD);
    CHECK(boolean("{\"c\":true}", "b", &b) == JC_MISSING);
}

/* The whole object is checked on every read: an error after the member asked for refuses it too. */
static void test_malformed(void)
{
    char out[16];
    long v;
    CHECK(check("{}") == 0);
    CHECK(check(" {\"a\":[1,{\"b\":[]},\"c\",null,true,false,-1.5E+2]} ") == 0);
    CHECK(check("") == JC_BAD);
    CHECK(check("[]") == JC_BAD); /* not an object */
    CHECK(check("\"nome\"") == JC_BAD);
    CHECK(check("{") == JC_BAD);
    CHECK(check("{\"a\"}") == JC_BAD);
    CHECK(check("{\"a\":}") == JC_BAD);
    CHECK(check("{\"a\":1,}") == JC_BAD); /* a trailing comma */
    CHECK(check("{,\"a\":1}") == JC_BAD);
    CHECK(check("{\"a\":1 \"b\":2}") == JC_BAD);
    CHECK(check("{a:1}") == JC_BAD); /* a key without quotes */
    CHECK(check("{\"a\":1}x") == JC_BAD); /* anything after the object */
    CHECK(check("{\"a\":1}{}") == JC_BAD);
    CHECK(check("{\"a\":[1,2}") == JC_BAD);
    CHECK(check("{\"a\":\"open}") == JC_BAD);
    CHECK(check("{\"a\":[[[[[[[[1]]]]]]]]}") == 0); /* eight levels inside the member */
    CHECK(check("{\"a\":[[[[[[[[[1]]]]]]]]]}") == JC_BAD); /* nine: refused, the stack stays bounded */
    CHECK(str("{\"nome\":\"Ana\",\"x\":}", "nome", out, sizeof out) == JC_BAD);
    CHECK(num("{\"n\":1,\"x\":[}", "n", &v) == JC_BAD);
    CHECK(jc_check(NULL, 0) == JC_BAD);
    /* a NUL inside the data is a byte like any other, outside a string it is no JSON */
    CHECK(jc_check((const uint8_t *)"{}\0", 3) == JC_BAD);
    /* every prefix of a valid object is refused, read on an exact allocation (never past its end) */
    {
        static const char full[] = "{\"nome\":\"S\\u00e3o \\ud83d\\ude00\",\"n\":-12,\"b\":true,\"x\":[{\"y\":1.5e2}]}";
        size_t i;
        CHECK(check(full) == 0);
        for (i = 0; i < sizeof full - 1u; i++) {
            uint8_t *b = malloc(i ? i : 1u);
            memcpy(b, full, i);
            CHECK(jc_check(b, i) == JC_BAD);
            CHECK(jc_string(b, i, "nome", out, sizeof out) == JC_BAD);
            free(b);
        }
    }
}

static void test_utf8_chars(void)
{
    CHECK(jc_utf8_chars("") == 0);
    CHECK(jc_utf8_chars("Ana") == 3);
    CHECK(jc_utf8_chars("S\xc3\xa3o") == 3);
    CHECK(jc_utf8_chars("\xf0\x9f\x98\x80!") == 2);
    CHECK(jc_utf8_chars("\xc3") == -1);
    CHECK(jc_utf8_chars("a\x80") == -1);
}

static void test_escape(void)
{
    char out[32];
    CHECK(jc_escape(out, sizeof out, "Ana") == 3);
    CHECK_STREQ(out, "Ana");
    CHECK(jc_escape(out, sizeof out, "a\"b\\c") == 7);
    CHECK_STREQ(out, "a\\\"b\\\\c");
    CHECK(jc_escape(out, sizeof out, "a\nb\x1f") == 14);
    CHECK_STREQ(out, "a\\u000ab\\u001f");
    CHECK(jc_escape(out, sizeof out, "S\xc3\xa3o") == 4); /* UTF-8 goes as it is */
    CHECK_STREQ(out, "S\xc3\xa3o");
    /* like snprintf: cut to cap - 1, NUL-terminated, and the length it needs returned */
    CHECK(jc_escape(out, 4, "abcdef") == 6);
    CHECK_STREQ(out, "abc");
    CHECK(jc_escape(out, 1, "abc") == 3);
    CHECK_STREQ(out, "");
    CHECK(jc_escape(NULL, 0, "abc") == 3);
    /* what it writes is read back as the same string */
    {
        char json[64], back[16];
        static const char tricky[] = "x\"\\\x01y";
        size_t n = (size_t)snprintf(json, sizeof json, "{\"nome\":\"");
        n += jc_escape(json + n, sizeof json - n, tricky);
        snprintf(json + n, sizeof json - n, "\"}");
        /* \x01 is a control character: refused */
        CHECK(jc_string((const uint8_t *)json, strlen(json), "nome", back, sizeof back) == JC_BAD);
        n = (size_t)snprintf(json, sizeof json, "{\"nome\":\"");
        n += jc_escape(json + n, sizeof json - n, "x\"\\y");
        snprintf(json + n, sizeof json - n, "\"}");
        CHECK(jc_string((const uint8_t *)json, strlen(json), "nome", back, sizeof back) == 4);
        CHECK_STREQ(back, "x\"\\y");
    }
}

int main(void)
{
    test_strings();
    test_string_bounds();
    test_string_hostile();
    test_ints();
    test_bools();
    test_malformed();
    test_utf8_chars();
    test_escape();
    return TEST_RESULT();
}

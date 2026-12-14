/* The brightness message of the "Estado da placa" example (examples/estado-da-placa/main/parse.c), on the PC: only
 * {"brilho":N} with N an integer of 0..100 in plain digits sets the LED; anything else is -1, and the data, which is
 * not NUL-terminated, is never read past its length. */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "devui_test.h"
#include "parse.h"

static int parse(const char *s)
{
    return brightness_parse((const uint8_t *)s, strlen(s));
}

static void test_values(void)
{
    CHECK(parse("{\"brilho\":0}") == 0);
    CHECK(parse("{\"brilho\":7}") == 7);
    CHECK(parse("{\"brilho\":37}") == 37);
    CHECK(parse("{\"brilho\":100}") == 100);
    CHECK(parse("{\"brilho\":099}") == 99);           /* JSON would not write it, but it is 99 */
    CHECK(parse("{\"x\":1,\"brilho\":42,\"y\":2}") == 42); /* the key anywhere, followed by a comma */
    CHECK(parse("{\"x\":1, \"brilho\":42 }") == 42);      /* a space before the key and after the number */
    CHECK(parse("{\"brilho\":50 }") == 50);
}

/* Hostile data from a page: the key must open a member, and a NUL is a byte like any other (the data has a length). */
static void test_hostile(void)
{
    CHECK(parse("{\"x\\\"brilho\":50}") == -1);              /* the key "x\"brilho": an escaped quote is not a key */
    CHECK(parse("{\"x\\\"brilho\":50,\"brilho\":7}") == -1); /* the first "brilho": decides: no second guess */
    CHECK(parse("\"brilho\":50}") == -1);                    /* no object around it */
    {
        /* the key at the very start, in an exact allocation: the byte before it is never read (ASan) */
        static const char start[] = "\"brilho\":50}";
        uint8_t *b = malloc(sizeof start - 1u);
        memcpy(b, start, sizeof start - 1u);
        CHECK(brightness_parse(b, sizeof start - 1u) == -1);
        free(b);
    }
    CHECK(parse("x\"brilho\":50}") == -1);
    CHECK(parse("{\"brilho\":101,\"brilho\":50}") == -1);    /* the first one decides */
    {
        static const uint8_t nul_in_number[] = {'{', '"', 'b', 'r', 'i', 'l', 'h', 'o', '"', ':', '5', 0, '}'};
        static const uint8_t nul_before[] = {0, '{', '"', 'b', 'r', 'i', 'l', 'h', 'o', '"', ':', '5', '}'};
        static const uint8_t nul_after[] = {'{', '"', 'b', 'r', 'i', 'l', 'h', 'o', '"', ':', '5', '}', 0, '9'};
        CHECK(brightness_parse(nul_in_number, sizeof nul_in_number) == -1);
        CHECK(brightness_parse(nul_before, sizeof nul_before) == 5); /* a NUL does not end the data */
        CHECK(brightness_parse(nul_after, sizeof nul_after) == 5);
    }
}

static void test_refused(void)
{
    CHECK(parse("{\"brilho\":101}") == -1);
    CHECK(parse("{\"brilho\":1000}") == -1);
    CHECK(parse("{\"brilho\":0050}") == -1); /* four digits are refused even when the value fits */
    CHECK(parse("{\"brilho\":99999999999999999999}") == -1); /* no overflow into a small value */
    CHECK(parse("{\"brilho\":-1}") == -1);
    CHECK(parse("{\"brilho\":4.5}") == -1);
    CHECK(parse("{\"brilho\":1e2}") == -1);
    CHECK(parse("{\"brilho\":\"50\"}") == -1);
    CHECK(parse("{\"brilho\":}") == -1);
    CHECK(parse("{\"brilho\":true}") == -1);
    CHECK(parse("{\"led\":true}") == -1);
    CHECK(parse("{\"Brilho\":50}") == -1);
    CHECK(parse("") == -1);
    CHECK(brightness_parse(NULL, 10) == -1);
}

static void test_bounds(void)
{
    /* "{"brilho":5" with no end: the number runs to the end of the data, which may continue past len in memory */
    static const char full[] = "{\"brilho\":50}";
    size_t n = strlen(full);
    for (size_t len = 0; len < n; len++) {
        uint8_t *b = malloc(len ? len : 1); /* an exact allocation: a read past len is an ASan error */
        memcpy(b, full, len);
        CHECK(brightness_parse(b, len) == -1);
        free(b);
    }
    {
        uint8_t *b = malloc(n);
        memcpy(b, full, n);
        CHECK(brightness_parse(b, n) == 50);
        free(b);
    }
}

int main(void)
{
    test_values();
    test_refused();
    test_hostile();
    test_bounds();
    return TEST_RESULT();
}

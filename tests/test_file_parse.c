/* devui_file's pure part (ports/esp-idf/devui_file/devui_file_parse.c, no ESP-IDF header), on the PC: the arithmetic
 * of the parts, the cloud's answers of spec §13n.1 as the data service writes them (System.Text.Json: no spaces, the
 * `&` of an address as \u0026) and as another writer could, and the name of the file as a JSON string. */

#include <stdint.h>
#include <stdlib.h>

#include "devui_file_parse.h"
#include "devui_test.h"

#define MIB (1024u * 1024u)

static void test_parts(void)
{
    CHECK(devui_file_parts(0, 5u * MIB) == 0 && devui_file_parts(10, 0) == 0);
    CHECK(devui_file_parts(1, 5u * MIB) == 1 && devui_file_part_len(1, 5u * MIB, 1) == 1);
    CHECK(devui_file_parts(5u * MIB, 5u * MIB) == 1 && devui_file_part_len(5u * MIB, 5u * MIB, 1) == 5u * MIB);
    CHECK(devui_file_parts(5u * MIB + 1u, 5u * MIB) == 2);
    CHECK(devui_file_part_len(5u * MIB + 1u, 5u * MIB, 1) == 5u * MIB && devui_file_part_len(5u * MIB + 1u, 5u * MIB, 2) == 1);
    /* the ceiling: 100 MiB in parts of 5 MiB */
    CHECK(devui_file_parts(100u * MIB, 5u * MIB) == 20 && devui_file_part_len(100u * MIB, 5u * MIB, 20) == 5u * MIB);
    CHECK(devui_file_part_len(100u * MIB, 5u * MIB, 0) == 0 && devui_file_part_len(100u * MIB, 5u * MIB, 21) == 0);
    /* nothing overflows at the top of the u32 */
    CHECK(devui_file_parts(0xFFFFFFFFu, 0xFFFFFFFFu) == 1 && devui_file_parts(0xFFFFFFFFu, 2) == 0x80000000u);
    CHECK(devui_file_part_len(0xFFFFFFFFu, 0x80000000u, 2) == 0x7FFFFFFFu);
}

static void test_begin_answer(void)
{
    static const char a[] = "{\"file\":\"0123456789abcdef01234567\",\"part_size\":5242880,\"parts\":20,"
                            "\"have\":[1,2,20],\"resumed\":true}";
    size_t n = sizeof a - 1;
    char id[25];
    uint32_t v = 0;
    bool b = false;
    uint8_t map[3];
    CHECK(devui_file_json_str(a, n, "file", id, sizeof id));
    CHECK_STREQ(id, "0123456789abcdef01234567");
    /* a buffer one short of the text and its NUL */
    CHECK(!devui_file_json_str(a, n, "file", id, 24));
    CHECK(devui_file_json_u32(a, n, "part_size", &v) && v == 5242880u);
    CHECK(devui_file_json_u32(a, n, "parts", &v) && v == 20u);
    CHECK(devui_file_json_bool(a, n, "resumed", &b) && b);
    CHECK(devui_file_json_have(a, n, "have", 20, map, sizeof map));
    CHECK(map[0] == 0x03 && map[1] == 0x00 && map[2] == 0x08);
    /* the wrong type, or no such member */
    CHECK(!devui_file_json_u32(a, n, "file", &v) && !devui_file_json_u32(a, n, "nada", &v));
    CHECK(!devui_file_json_bool(a, n, "parts", &b) && !devui_file_json_str(a, n, "parts", id, sizeof id));
    CHECK(!devui_file_json_have(a, n, "file", 20, map, sizeof map));
    /* a number of the list out of the parts, and a map too small for them */
    CHECK(!devui_file_json_have(a, n, "have", 19, map, sizeof map));
    CHECK(!devui_file_json_have(a, n, "have", 20, map, 2));
    /* cut anywhere, it is never read as whole */
    {
        size_t cut;
        for (cut = 0; cut < n; cut++) {
            CHECK(!devui_file_json_bool(a, cut, "resumed", &b));
        }
    }
}

static void test_have_shapes(void)
{
    uint8_t map[2];
    static const char vazio[] = "{\"have\":[]}";
    static const char espacos[] = " { \"x\" : { \"have\" : [ 9 ] , \"y\" : \"}]\\\"\" } , \"have\" : [ 3 , 1 ] } ";
    CHECK(devui_file_json_have(vazio, sizeof vazio - 1, "have", 16, map, sizeof map) && map[0] == 0 && map[1] == 0);
    /* another writer's spaces, and a `have` nested in another member, which is not this one */
    CHECK(devui_file_json_have(espacos, sizeof espacos - 1, "have", 16, map, sizeof map) && map[0] == 0x05);
    {
        static const char *const ruins[] = {
            "{\"have\":[0]}", "{\"have\":[1,]}", "{\"have\":[,1]}", "{\"have\":[1 2]}", "{\"have\":[-1]}",
            "{\"have\":[1.5]}", "{\"have\":[\"1\"]}", "{\"have\":[99999999999]}", "{\"have\":1}", "[1]", "",
        };
        size_t i;
        for (i = 0; i < sizeof ruins / sizeof ruins[0]; i++) {
            CHECK(!devui_file_json_have(ruins[i], strlen(ruins[i]), "have", 16, map, sizeof map));
        }
    }
}

static void test_part_answer(void)
{
    /* as System.Text.Json writes an address: the & as \u0026; and a writer that escapes the slash */
    static const char a[] = "{\"url\":\"https://x.r2.cloudflarestorage.com/b/t/a/d/0123?partNumber=3\\u0026uploadId=AbC-_"
                            "\\u0026X-Amz-Signature=ff\",\"size\":5242880,\"expires_s\":900}";
    static const char b[] = "{\"url\":\"https:\\/\\/h\\/p\\u00e9\\u20ac \\\"q\\\"\"}";
    char url[128];
    uint32_t v = 0;
    CHECK(devui_file_json_str(a, sizeof a - 1, "url", url, sizeof url));
    CHECK_STREQ(url, "https://x.r2.cloudflarestorage.com/b/t/a/d/0123?partNumber=3&uploadId=AbC-_&X-Amz-Signature=ff");
    CHECK(devui_file_json_u32(a, sizeof a - 1, "size", &v) && v == 5242880u);
    CHECK(devui_file_json_u32(a, sizeof a - 1, "expires_s", &v) && v == 900u);
    CHECK(devui_file_json_str(b, sizeof b - 1, "url", url, sizeof url));
    CHECK_STREQ(url, "https://h/p\xC3\xA9\xE2\x82\xAC \"q\"");
    {
        static const char *const ruins[] = {
            "{\"url\":\"a\\u00\"}", "{\"url\":\"a\\u00zz\"}", "{\"url\":\"a\\x\"}", "{\"url\":\"a\\ud83d\\ude00\"}",
            "{\"url\":\"a\\\"}", "{\"url\":\"a}", "{\"url\":5}",
        };
        size_t i;
        for (i = 0; i < sizeof ruins / sizeof ruins[0]; i++) {
            CHECK(!devui_file_json_str(ruins[i], strlen(ruins[i]), "url", url, sizeof url));
        }
    }
}

static void test_finish_answer(void)
{
    static const char feito[] = "{\"stored\":true,\"file\":\"0123456789abcdef01234567\",\"size\":104857600,"
                                "\"expires\":\"2027-01-05T10:00:05Z\"}";
    static const char falta[] = "{\"stored\":false,\"have\":[1]}";
    bool b = false;
    uint32_t v = 0;
    char quando[21];
    uint8_t map[1];
    CHECK(devui_file_json_bool(feito, sizeof feito - 1, "stored", &b) && b);
    CHECK(devui_file_json_u32(feito, sizeof feito - 1, "size", &v) && v == 104857600u);
    CHECK(devui_file_json_str(feito, sizeof feito - 1, "expires", quando, sizeof quando));
    CHECK_STREQ(quando, "2027-01-05T10:00:05Z");
    CHECK(devui_file_json_bool(falta, sizeof falta - 1, "stored", &b) && !b);
    CHECK(devui_file_json_have(falta, sizeof falta - 1, "have", 2, map, sizeof map) && map[0] == 0x01);
    /* a number above the u32 */
    CHECK(!devui_file_json_u32("{\"size\":4294967296}", 19, "size", &v));
    CHECK(devui_file_json_u32("{\"size\":4294967295}", 19, "size", &v) && v == 0xFFFFFFFFu);
}

static void test_escape(void)
{
    char out[16];
    CHECK(devui_file_json_escape("log 1.bin", out, sizeof out));
    CHECK_STREQ(out, "log 1.bin");
    CHECK(devui_file_json_escape("a\"b\\c", out, sizeof out));
    CHECK_STREQ(out, "a\\\"b\\\\c");
    /* UTF-8 goes as it is */
    CHECK(devui_file_json_escape("medi\xC3\xA7\xC3\xA3o", out, sizeof out));
    CHECK_STREQ(out, "medi\xC3\xA7\xC3\xA3o");
    /* a control character is the cloud's refusal: said here */
    CHECK(!devui_file_json_escape("a\nb", out, sizeof out) && !devui_file_json_escape("a\x7F", out, sizeof out));
    /* the room: 15 characters and the NUL fit, 16 do not; an escape needs its two */
    CHECK(devui_file_json_escape("123456789012345", out, sizeof out));
    CHECK(!devui_file_json_escape("1234567890123456", out, sizeof out));
    CHECK(!devui_file_json_escape("12345678901234\"", out, sizeof out));
    CHECK(!devui_file_json_escape(NULL, out, sizeof out) && !devui_file_json_escape("a", out, 0));
}

int main(void)
{
    test_parts();
    test_begin_answer();
    test_have_shapes();
    test_part_answer();
    test_finish_answer();
    test_escape();
    return TEST_RESULT();
}

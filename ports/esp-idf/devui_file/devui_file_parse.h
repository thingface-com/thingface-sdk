/* devui_file's pure part (no ESP-IDF header): the arithmetic of the parts, the JSON of the requests and the reading of
 * the cloud's answers (spec §13n.1). Apart from devui_file.c so the PC's tests run it (tests/test_file_parse.c). */
#ifndef DEVUI_FILE_PARSE_H
#define DEVUI_FILE_PARSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The most parts an upload may have here: 100 MiB in parts of 5 MiB are 20; the room is for a cloud that asks for
 * smaller parts one day. Above it the answer is refused (DEVUI_FILE_ERR_PROTOCOL), never a buffer overrun. */
#define DEVUI_FILE_MAX_PARTS 1024u

/* How many parts a file of size bytes has in parts of part bytes (the last one takes the rest); 0 when either is 0. */
uint32_t devui_file_parts(uint32_t size, uint32_t part);
/* The bytes of part n (1 to the count); 0 for an n out of it. */
uint32_t devui_file_part_len(uint32_t size, uint32_t part, uint32_t n);

/* The value of the member key at the first level of the JSON object in (len bytes, not NUL-terminated): a pointer to
 * its first byte and, in *vlen, its bytes (a string with its quotes, an array with its brackets). NULL when in is not
 * an object, the key is not there, or the text ends early. Strings are followed through their escapes; nesting to any
 * depth is skipped. */
const char *devui_file_json_find(const char *in, size_t len, const char *key, size_t *vlen);
/* The member key as an unsigned integer up to 2^32-1; false when absent, not a plain number, or too large. */
bool devui_file_json_u32(const char *in, size_t len, const char *key, uint32_t *out);
/* The member key as true or false; false (the return) when it is neither. */
bool devui_file_json_bool(const char *in, size_t len, const char *key, bool *out);
/* The member key, a string, unescaped into out (cap bytes, NUL-terminated; \uXXXX as UTF-8). false when absent, not a
 * string, a broken escape, or longer than cap - 1. */
bool devui_file_json_str(const char *in, size_t len, const char *key, char *out, size_t cap);
/* The member key, an array of part numbers ("have"), as bits of map (bit n-1 of part n; map_bytes zeroed first). Numbers
 * out of 1..parts make it false, as anything that is not an array of plain numbers. */
bool devui_file_json_have(const char *in, size_t len, const char *key, uint32_t parts, uint8_t *map, size_t map_bytes);

/* Writes s as the inside of a JSON string into out (no quotes; NUL-terminated): the quote and the backslash escaped,
 * the rest as it is (UTF-8 goes through). false for a control character (the cloud refuses a name with one) or no
 * room. */
bool devui_file_json_escape(const char *s, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif

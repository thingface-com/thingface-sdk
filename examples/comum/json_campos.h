/* The few JSON fields the F2 examples read (examples/ola, formulario, painel and their Arduino twins): the members of
 * one flat object, as the page's JSON.stringify writes it ({"nome":"Ana","limite_c":30}). Not a general parser: a
 * member's value is read only at the object's first level, and only as a string, an integer or a boolean; anything
 * else is skipped (a nested object or array, null, a fraction), and malformed JSON is refused. The data is not
 * NUL-terminated: nothing is read past len. C99, no ESP-IDF header, so the PC tests it (tests/test_json_campos.c).
 *
 * The Arduino examples carry a byte-for-byte copy of this file and of json_campos.c in their own folders (an Arduino
 * sketch compiles only what is in it); tests/test_examples.py checks the copies. */
#ifndef JSON_CAMPOS_H
#define JSON_CAMPOS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define JC_MISSING (-1) /* no such member at the first level */
#define JC_BAD (-2)     /* not one flat JSON object, the member of another type, or out of its bounds */

/* The string of the member key, decoded (the escapes of JSON, \u included, to UTF-8) into out, NUL-terminated: its
 * length in bytes, JC_MISSING, or JC_BAD when the data is not a JSON object, the value is not a string, it does not
 * fit cap - 1 bytes, or it holds a control character, a NUL (\u0000), a lone surrogate or invalid UTF-8. */
int jc_string(const uint8_t *data, size_t len, const char *key, char *out, size_t cap);
/* The integer of the member key: 0, JC_MISSING, or JC_BAD when it is not an integer written in plain digits (a
 * fraction or an exponent is not one) or has more than 9 digits. */
int jc_int(const uint8_t *data, size_t len, const char *key, long *out);
/* The boolean of the member key (true or false): 0, JC_MISSING or JC_BAD. */
int jc_bool(const uint8_t *data, size_t len, const char *key, bool *out);
/* Whether the data is one JSON object whose first-level members are well formed (0) or not (JC_BAD). */
int jc_check(const uint8_t *data, size_t len);

/* The characters of a valid UTF-8 string (code points), or -1 when it is not valid UTF-8. */
int jc_utf8_chars(const char *s);
/* s written as the inside of a JSON string ("Ana \"A\"" for Ana "A"): the quote, the backslash and the control
 * characters escaped, the rest as it is. Like snprintf: writes at most cap - 1 bytes and a NUL, and returns the length
 * the whole string needs (out is cut when the result is cap or more). */
size_t jc_escape(char *out, size_t cap, const char *s);

#ifdef __cplusplus
}
#endif

#endif /* JSON_CAMPOS_H */

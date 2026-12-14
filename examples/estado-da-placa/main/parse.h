/* The page's brightness message, with no ESP-IDF header, so the PC tests it (tests/test_estado_parse.c). */
#ifndef ESTADO_PARSE_H
#define ESTADO_PARSE_H

#include <stddef.h>
#include <stdint.h>

#define BRIGHTNESS_MAX 100

/* The brightness of {"brilho":N}, N an integer of 0..100 written in plain digits (the page sends what JSON.stringify
 * writes for a number). The first "brilho": of the data decides, and it must open a member (after '{', ',' or a
 * space): not a JSON parser, so a nested key counts too, but an escaped quote never makes one. -1 for anything else:
 * no such key, a sign, a fraction, an exponent, a value above 100, digits that run past the end of the data. The data
 * is not NUL-terminated: never read past len. */
int brightness_parse(const uint8_t *data, size_t len);

#endif /* ESTADO_PARSE_H */

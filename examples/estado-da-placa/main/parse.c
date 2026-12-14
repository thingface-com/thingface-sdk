#include "parse.h"

#include <string.h>

int brightness_parse(const uint8_t *data, size_t len)
{
    static const char key[] = "\"brilho\":";
    const size_t klen = sizeof key - 1u;
    size_t i, j;
    int v = 0;
    if (data == NULL || len < klen + 1u) {
        return -1;
    }
    for (i = 0; i + klen < len; i++) {
        if (memcmp(data + i, key, klen) == 0) {
            break;
        }
    }
    if (i + klen >= len) {
        return -1;
    }
    /* the key opens a member of an object: after '{', ',' or a space; never after the backslash of an escaped quote
     * (the key "x\"brilho" is not brilho), nor at the start of the data */
    if (i == 0 || (data[i - 1u] != '{' && data[i - 1u] != ',' && data[i - 1u] != ' ')) {
        return -1;
    }
    for (j = i + klen; j < len && data[j] >= '0' && data[j] <= '9'; j++) {
        if (j - (i + klen) >= 3u) { /* a fourth digit: above 100 whatever it is (and no overflow) */
            return -1;
        }
        v = v * 10 + (data[j] - '0');
    }
    if (j == i + klen || j == len || (data[j] != '}' && data[j] != ',' && data[j] != ' ')) {
        return -1; /* no digit, the data ends inside the number, or a fraction, exponent or anything after it */
    }
    return v <= BRIGHTNESS_MAX ? v : -1;
}

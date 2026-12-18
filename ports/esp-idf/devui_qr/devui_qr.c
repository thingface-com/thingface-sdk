/* devui_qr: the QR code of a text (devui_qr.h), over Project Nayuki's encoder (qrcodegen/, MIT). No static buffer and
 * no ESP-IDF header: the same file runs on the board, in the Arduino package and in tests/test_qr.c on the PC.
 *
 * The encoder is compiled here, inside this file, under the SDK's own names (devui_qrcodegen_names.h), never as an
 * object of its own: LVGL's lv_qrcode and other libraries carry the same encoder with the same global names, and a
 * firmware with both must link (tests/test_qr_names.c). */
#include "devui_qr.h"

#include <stdlib.h>
#include <string.h>

#include "devui_qrcodegen_names.h"
#include "qrcodegen/qrcodegen.h"

/* the encoder's source as it came (its own warnings: a third party's code, not the SDK's) */
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wstrict-prototypes"
#pragma GCC diagnostic ignored "-Wpedantic"
#endif
#if defined(__has_include)
#if __has_include("qrcodegen/qrcodegen.c.inc")
#include "qrcodegen/qrcodegen.c.inc" /* the Arduino package: never compiled by itself (tools/pack_arduino.py) */
#else
#include "qrcodegen/qrcodegen.c"
#endif
#else
#include "qrcodegen/qrcodegen.c"
#endif
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* the margin of devui_qr_print, in modules (the bottom one gets one more row: the side is odd, a line holds two) */
#define PRINT_MARGIN 2

int devui_qr_encode(const char *text, uint8_t *qr, uint8_t *tmp, int max_version)
{
    if (text == NULL || qr == NULL || tmp == NULL || max_version < 1 || max_version > DEVUI_QR_MAX_VERSION) {
        return 0;
    }
    if (!qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_MEDIUM, qrcodegen_VERSION_MIN, max_version,
                              qrcodegen_Mask_AUTO, true)) {
        qr[0] = 0; /* qrcodegen_getSize would read garbage otherwise */
        return 0;
    }
    return qrcodegen_getSize(qr);
}

bool devui_qr_module(const uint8_t *qr, int x, int y)
{
    if (qr == NULL || qr[0] == 0) {
        return false;
    }
    return qrcodegen_getModule(qr, x, y);
}

/* light at (x, y), the margin included: the code's light modules and everything outside it */
static bool light(const uint8_t *qr, int side, int x, int y)
{
    if (x < 0 || y < 0 || x >= side || y >= side) {
        return true;
    }
    return !qrcodegen_getModule(qr, x, y);
}

int devui_qr_print(const char *text, int max_version, void (*line)(const char *s, void *ctx), void *ctx)
{
    /* U+2588 FULL BLOCK, U+2580 UPPER HALF BLOCK, U+2584 LOWER HALF BLOCK, in UTF-8 */
    static const char FULL[] = {(char)0xE2, (char)0x96, (char)0x88, 0};
    static const char UPPER[] = {(char)0xE2, (char)0x96, (char)0x80, 0};
    static const char LOWER[] = {(char)0xE2, (char)0x96, (char)0x84, 0};
    if (text == NULL || line == NULL || max_version < 1 || max_version > DEVUI_QR_MAX_VERSION) {
        return 0;
    }
    size_t len = (size_t)DEVUI_QR_BUF_LEN(max_version);
    int width = max_version * 4 + 17 + 2 * PRINT_MARGIN;
    uint8_t *buf = malloc(2 * len + (size_t)width * 3 + 1);
    if (buf == NULL) {
        return -1;
    }
    uint8_t *qr = buf;
    uint8_t *tmp = buf + len;
    char *out = (char *)(buf + 2 * len);
    int side = devui_qr_encode(text, qr, tmp, max_version);
    if (side > 0) {
        for (int y = -PRINT_MARGIN; y < side + PRINT_MARGIN; y += 2) {
            size_t n = 0;
            for (int x = -PRINT_MARGIN; x < side + PRINT_MARGIN; x++) {
                bool top = light(qr, side, x, y);
                bool bottom = light(qr, side, x, y + 1);
                const char *c = top && bottom ? FULL : top ? UPPER : bottom ? LOWER : " ";
                size_t k = strlen(c);
                memcpy(out + n, c, k);
                n += k;
            }
            out[n] = 0;
            line(out, ctx);
        }
    }
    free(buf);
    return side;
}

/* devui_qr on the PC (proposal 2026-12-17-wifi-pelo-celular of the hub, §3.9): the side of the codes the SDK hands out
 * (the pairing link and the Wi-Fi QR of the board's network), the refusals, the three finder patterns, the margin, the
 * print in half blocks, and a fingerprint of each matrix. The fingerprints were taken from codes that OpenCV decoded
 * back to their text (tests/test_qr_decode.py, which runs this program with --pgm); a change of the encoder or of its
 * settings (correction, mask, version) changes them.
 *
 *     test_qr                      the checks
 *     test_qr --pgm TEXTFILE FILE  the code of the bytes of TEXTFILE (UTF-8; a file, since a command line on Windows
 *                                  is not) as a PGM image (8 px a module, 4 modules of margin), for the decoder */

#include <stdint.h>
#include <stdlib.h>

#include "devui_qr.h"
#include "devui_test.h"

/* the texts of the SDK: a pairing link (pair_url) and a Wi-Fi QR with every character the format escapes */
static const char PAIR[] = "https://app.thingface.com/parear?c=K7QM2XPA";
static const char WIFI[] = "WIFI:T:WPA;S:Horas-3F2A;P:AB\\;CD\\,EF;;";

static uint8_t qr[DEVUI_QR_BUF_LEN(DEVUI_QR_MAX_VERSION)];
static uint8_t tmp[DEVUI_QR_BUF_LEN(DEVUI_QR_MAX_VERSION)];

/* FNV-1a of the matrix, row by row */
static uint32_t fingerprint(int side)
{
    uint32_t h = 2166136261u;
    for (int y = 0; y < side; y++) {
        for (int x = 0; x < side; x++) {
            h = (h ^ (devui_qr_module(qr, x, y) ? 1u : 0u)) * 16777619u;
        }
    }
    return h;
}

/* the finder pattern whose top left corner is (x0, y0): a dark ring of 7, a light ring of 5, a dark square of 3 */
static int finder(int x0, int y0)
{
    for (int y = 0; y < 7; y++) {
        for (int x = 0; x < 7; x++) {
            int ring = x < y ? (x < 6 - y ? x : 6 - y) : (y < 6 - x ? y : 6 - x);
            if (devui_qr_module(qr, x0 + x, y0 + y) != (ring != 1)) {
                return 0;
            }
        }
    }
    return 1;
}

static void test_encode(void)
{
    int side = devui_qr_encode(PAIR, qr, tmp, DEVUI_QR_MAX_VERSION);
    printf("pair: side %d, fingerprint %08lx\n", side, (unsigned long)fingerprint(side));
    CHECK(side == 33); /* version 4, as the counter of hours draws it with LVGL */
    CHECK(finder(0, 0) && finder(side - 7, 0) && finder(0, side - 7));
    CHECK(!finder(side - 7, side - 7)); /* no fourth one */
    CHECK(fingerprint(side) == 0xb07a09e5u);
    /* outside the code: light */
    CHECK(!devui_qr_module(qr, -1, 0) && !devui_qr_module(qr, 0, -1) && !devui_qr_module(qr, side, 0) &&
          !devui_qr_module(qr, 0, side));

    side = devui_qr_encode(WIFI, qr, tmp, DEVUI_QR_MAX_VERSION);
    printf("wifi: side %d, fingerprint %08lx\n", side, (unsigned long)fingerprint(side));
    CHECK(side == 29); /* version 3 */
    CHECK(fingerprint(side) == 0x3fb19252u);

    /* the same text gives the same code: the buffers are all it uses */
    uint32_t first = fingerprint(side);
    memset(tmp, 0xA5, sizeof tmp);
    CHECK(devui_qr_encode(WIFI, qr, tmp, 3) == 29 && fingerprint(29) == first);
}

static void test_refusals(void)
{
    char big[300];
    memset(big, 'a', sizeof big - 1);
    big[sizeof big - 1] = 0;
    /* does not fit: 0, and the buffer holds no code */
    CHECK(devui_qr_encode(PAIR, qr, tmp, 3) == 0);
    CHECK(!devui_qr_module(qr, 0, 0));
    CHECK(devui_qr_encode(big, qr, tmp, DEVUI_QR_MAX_VERSION) == 0);
    /* the version out of its range, and NULL */
    CHECK(devui_qr_encode(PAIR, qr, tmp, 0) == 0);
    CHECK(devui_qr_encode(PAIR, qr, tmp, DEVUI_QR_MAX_VERSION + 1) == 0);
    CHECK(devui_qr_encode(NULL, qr, tmp, 4) == 0);
    CHECK(devui_qr_encode(PAIR, NULL, tmp, 4) == 0);
    CHECK(devui_qr_encode(PAIR, qr, NULL, 4) == 0);
    CHECK(!devui_qr_module(NULL, 0, 0));
    /* the buffer size of the header: 57 bytes for version 1, 408 for 10 */
    CHECK(DEVUI_QR_BUF_LEN(1) == 57 && DEVUI_QR_BUF_LEN(DEVUI_QR_MAX_VERSION) == 408);
}

/* devui_qr_print: the lines it gives */
static int lines;
static int bad_width;
static int width_expected;

/* the characters of a UTF-8 line (each half block is three bytes) */
static int glyphs(const char *s)
{
    int n = 0;
    for (; *s; s++) {
        n += ((unsigned char)*s & 0xC0) != 0x80;
    }
    return n;
}

static void take(const char *s, void *ctx)
{
    (void)ctx;
    lines++;
    if (glyphs(s) != width_expected) {
        bad_width++;
    }
}

static void test_print(void)
{
    lines = 0;
    bad_width = 0;
    width_expected = 33 + 4;
    CHECK(devui_qr_print(PAIR, DEVUI_QR_MAX_VERSION, take, NULL) == 33);
    CHECK(lines == (33 + 5) / 2); /* two rows a line, margins of 2 on top and 3 at the bottom */
    CHECK(bad_width == 0);
    lines = 0;
    CHECK(devui_qr_print(PAIR, 3, take, NULL) == 0 && lines == 0);
    CHECK(devui_qr_print(PAIR, 4, NULL, NULL) == 0);
}

static int pgm(const char *textfile, const char *path)
{
    char text[512];
    FILE *in = fopen(textfile, "rb");
    if (in == NULL) {
        return 1;
    }
    size_t got = fread(text, 1, sizeof text - 1, in);
    fclose(in);
    text[got] = 0;
    int side = devui_qr_encode(text, qr, tmp, DEVUI_QR_MAX_VERSION);
    if (side == 0) {
        fprintf(stderr, "não coube\n");
        return 1;
    }
    const int px = 8, margin = 4, n = (side + 2 * margin) * px;
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return 1;
    }
    fprintf(f, "P5\n%d %d\n255\n", n, n);
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            fputc(devui_qr_module(qr, x / px - margin, y / px - margin) ? 0 : 255, f);
        }
    }
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && strcmp(argv[1], "--pgm") == 0) {
        return pgm(argv[2], argv[3]);
    }
    test_encode();
    test_refusals();
    test_print();
    return TEST_RESULT();
}

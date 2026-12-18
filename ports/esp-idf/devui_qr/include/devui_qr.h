/* devui_qr: the QR code of a text, for the product to draw (proposal 2026-12-17-wifi-pelo-celular of the hub, §3.9).
 *
 * The SDK gives the texts (the pairing link in DEVUI_EV_PAIR_CODE's pair_url; the Wi-Fi QR of the board's own network
 * in devui_wifi's DEVUI_WIFI_SETUP_OPEN) and, with this optional component, their matrix of modules. Drawing stays
 * with the product: the SDK depends on no display library (LVGL, TFT_eSPI, an OLED, e-paper, a LED matrix all take
 * the same matrix). A product that already has an encoder (LVGL's lv_qrcode) keeps it and takes only the text.
 *
 * The encoder is Project Nayuki's QR Code generator 1.8.0 (MIT; qrcodegen/), error correction M or higher (higher
 * only when it fits in the same version), the smallest version that holds the text. It uses no static buffer: the
 * caller gives the two buffers (on the stack or allocated for the call), DEVUI_QR_BUF_LEN(max_version) bytes each.
 * Nothing here is linked into a firmware that does not call it.
 *
 *     uint8_t qr[DEVUI_QR_BUF_LEN(6)], tmp[DEVUI_QR_BUF_LEN(6)];
 *     int side = devui_qr_encode(ev->pair_url, qr, tmp, 6);   // 0: does not fit in version 6
 *     int px = 140 / (side + 2);                              // a whole number of pixels per module
 *     for (int y = 0; y < side; y++)
 *         for (int x = 0; x < side; x++)
 *             fill(x0 + (x + 1) * px, y0 + (y + 1) * px, px, px, devui_qr_module(qr, x, y) ? BLACK : WHITE);
 *
 * Two rules for a code a phone reads at once: each module a whole number of pixels (no fractional scale) and a light
 * margin around it (the standard asks four modules; one or two read well on a screen, examples/qr). */
#ifndef DEVUI_QR_H
#define DEVUI_QR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The largest version devui_qr_encode takes: 57 modules a side, up to 213 bytes at correction M. */
#define DEVUI_QR_MAX_VERSION 10
/* The bytes of each buffer for codes up to version v (1 to DEVUI_QR_MAX_VERSION): 57 for version 1, 408 for 10. */
#define DEVUI_QR_BUF_LEN(v) ((((v) * 4 + 17) * ((v) * 4 + 17) + 7) / 8 + 1)

/* The code of `text` (bytes, as UTF-8 goes; digits and upper case are packed tighter) into `qr`, with `tmp` as work
 * space, both DEVUI_QR_BUF_LEN(max_version) bytes. Returns the side in modules (21 for version 1, 4 more a version), or
 * 0 when the text does not fit in max_version, when max_version is out of 1 to DEVUI_QR_MAX_VERSION, or when a pointer
 * is NULL; then `qr` holds no code. */
int devui_qr_encode(const char *text, uint8_t *qr, uint8_t *tmp, int max_version);

/* The module at column x and row y of a code devui_qr_encode wrote: true is dark. Outside the code (the margin), false. */
bool devui_qr_module(const uint8_t *qr, int x, int y);

/* The code of `text` in characters, for a serial with no screen: two rows of modules per line, with the half blocks
 * of Unicode (U+2580, U+2584, U+2588), the light modules drawn and the dark ones blank, as a terminal with a dark
 * background shows it, and a margin of two modules. `line` gets each line (UTF-8, no newline) and `ctx`. The buffers
 * are allocated for the call and freed before it returns (about 1 KB at version 10). Returns the side in modules, or 0
 * as devui_qr_encode, or -1 with no memory. */
int devui_qr_print(const char *text, int max_version, void (*line)(const char *s, void *ctx), void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_QR_H */

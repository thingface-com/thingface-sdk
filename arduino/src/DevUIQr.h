/* DevUIQr: the QR code of a text, for the sketch to draw (proposal 2026-12-17-wifi-pelo-celular of the hub, §3.9). The
 * C API of devui/devui_qr.h (the ESP-IDF component devui_qr: Project Nayuki's encoder, MIT, NOTICE), and a print of it
 * in characters to a Serial for a product with no screen. Header only: a sketch that does not include it, or does
 * not call it, links none of it. ESP32 and ESP8266.
 *
 *     #include <DevUIQr.h>
 *     uint8_t qr[DEVUI_QR_BUF_LEN(6)], tmp[DEVUI_QR_BUF_LEN(6)];
 *     int side = devui_qr_encode(texto, qr, tmp, 6);      // the matrix: devui_qr_module(qr, x, y), true = dark
 *     DevUIQr::print(texto, Serial);                      // the same code in half blocks, on the serial
 *
 * Draw each module as a whole number of pixels (no fractional scale), with a light margin around it (examples/QrTft,
 * examples/QrLvgl). A sketch that already has an encoder (LVGL's lv_qrcode) keeps it and takes only the texts: the
 * pairing link (DEVUI_EV_PAIR_CODE's pair_url) and the Wi-Fi QR of the board's network (DevUIWifi's
 * DEVUI_WIFI_SETUP_OPEN, qr_text). */
#ifndef DEVUI_QR_ARDUINO_H
#define DEVUI_QR_ARDUINO_H

#include <Arduino.h>

#include "devui/devui_qr.h"

namespace DevUIQr {

inline void printLine(const char *s, void *ctx)
{
    Print *out = static_cast<Print *>(ctx);
    out->print("  ");
    out->println(s);
}

/* The code of `text` on `out` in half blocks (two rows of modules a line; a terminal with a dark background), a
 * margin of two modules. Returns the side in modules, 0 when it does not fit in `maxVersion`, -1 with no memory. */
inline int print(const char *text, Print &out, int maxVersion = 6)
{
    return devui_qr_print(text, maxVersion, printLine, &out);
}

} // namespace DevUIQr

#endif /* DEVUI_QR_ARDUINO_H */

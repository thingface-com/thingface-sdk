// "QR na tela" (proposal 2026-12-17-wifi-pelo-celular of the hub, §3.9): the QR of the board's network and then the
// pairing link, drawn on a TFT with the matrix of devui_qr (DevUIQr.h). Needs the TFT_eSPI library, set up for the
// board's display (its User_Setup); the CYD (ESP32-2432S028) is one such board.
//
// The two rules of a QR a phone reads at once: each module a whole number of pixels (never a fractional scale) and a
// light margin around it. A product with LVGL may use its lv_qrcode instead, with the same two texts
// (docs/wifi-pelo-celular.md).

#include <DevUI.h>
#include <DevUIQr.h>
#include <DevUIWifi.h>
#include <TFT_eSPI.h>

#include "devui_bundle.h"

static TFT_eSPI tft;
static const int QR_VERSION = 6;
static uint8_t qr[DEVUI_QR_BUF_LEN(QR_VERSION)];
static uint8_t tmp[DEVUI_QR_BUF_LEN(QR_VERSION)];

// what to draw, set by the callbacks (other tasks) and drawn in loop()
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static char wanted[200];
static char caption[64];
static bool redraw;

static void show(const char *text, const char *line) {
  portENTER_CRITICAL(&mux);
  strlcpy(wanted, text, sizeof wanted);
  strlcpy(caption, line, sizeof caption);
  redraw = true;
  portEXIT_CRITICAL(&mux);
}

// the code in a square of up to `box` pixels at (x0, y0): a whole number of pixels a module, one module of margin
static void drawQr(const char *text, int x0, int y0, int box) {
  int side = devui_qr_encode(text, qr, tmp, QR_VERSION);
  if (side == 0) {
    return;
  }
  int px = box / (side + 2);  // integer: the code is a little smaller than the box, never blurred
  int size = (side + 2) * px;
  tft.fillRect(x0, y0, size, size, TFT_WHITE);
  for (int y = 0; y < side; y++) {
    for (int x = 0; x < side; x++) {
      if (devui_qr_module(qr, x, y)) {
        tft.fillRect(x0 + (x + 1) * px, y0 + (y + 1) * px, px, px, TFT_BLACK);
      }
    }
  }
}

void onSetup(const devui_wifi_setup_event_t *ev, void *) {
  if (ev->kind == DEVUI_WIFI_SETUP_OPEN) {
    show(ev->qr_text, "Aponte a camera para entrar na rede da placa");
  }
}

void onMessage(const devui_msg_t *m, void *) { DevUI.send(DEVUI_ALL, m->data, m->len); }

void onEvent(const devui_event_t *ev, void *) {
  DevUIWifi.onEvent(ev);
  if (ev->type == DEVUI_EV_PAIR_CODE && ev->pair_url != nullptr) {
    show(ev->pair_url, "Aponte a camera para parear a placa");
  }
}

void setup() {
  Serial.begin(115200);
  tft.init();
  tft.setRotation(1);
  tft.fillScreen(TFT_BLACK);
  DevUIWifi.begin("QR na tela", "ThingFace", onSetup);
  DevUI.onMessage(onMessage);
  DevUI.onEvent(onEvent);
  DevUI.begin(DEVUI_BUNDLE, "1.0.0");
}

void loop() {
  char text[sizeof wanted], line[sizeof caption];
  bool now = false;
  portENTER_CRITICAL(&mux);
  if (redraw) {
    redraw = false;
    now = true;
    memcpy(text, wanted, sizeof text);
    memcpy(line, caption, sizeof line);
  }
  portEXIT_CRITICAL(&mux);
  if (now) {
    tft.fillScreen(TFT_BLACK);
    int box = min(tft.width(), tft.height()) - 40;
    drawQr(text, (tft.width() - box) / 2, 8, box);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setTextDatum(BC_DATUM);
    tft.drawString(line, tft.width() / 2, tft.height() - 6);
  }
  delay(50);
}

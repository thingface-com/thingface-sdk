/* DevUIWifi: the board's Wi-Fi set up from a phone, with no cable, no computer and no app (proposal
 * 2026-12-17-wifi-pelo-celular of the hub; docs/wifi-pelo-celular.md). The ESP-IDF component devui_wifi, the same C,
 * on the Arduino-ESP32 (core 3.3). A sketch that does not include this header links none of it.
 *
 *     #include <DevUI.h>
 *     #include <DevUIWifi.h>
 *     void onSetup(const devui_wifi_setup_event_t *ev, void *) {
 *       if (ev->kind == DEVUI_WIFI_SETUP_OPEN) mostrarQr(ev->qr_text);   // the board's network, as a Wi-Fi QR
 *     }
 *     void onEvent(const devui_event_t *ev, void *) { DevUIWifi.onEvent(ev); }
 *     void setup() {
 *       DevUIWifi.begin("Contador de horas", "Horas", onSetup);   // in place of WiFi.begin()
 *       DevUI.onEvent(onEvent);
 *       DevUI.begin(DEVUI_BUNDLE, "1.0.0");
 *     }
 *
 * With no network stored, or with the stored one away for 2 minutes, the board opens its own network (WPA2); a phone
 * that joins it opens the board's page by itself, picks the home network and gives the password. With DevUIWifi, the
 * station's connection is the SDK's: the sketch does not call WiFi.begin, and the core's auto-reconnect goes off.
 * ESP32 chips with their own Wi-Fi only: on the ESP8266 and on a P4 begin answers ESP_ERR_NOT_SUPPORTED. */
#ifndef DEVUI_WIFI_ARDUINO_H
#define DEVUI_WIFI_ARDUINO_H

#include <Arduino.h>

#include "devui/devui.h"

#if !defined(ARDUINO_ARCH_ESP8266)
#include "devui/devui_wifi.h"
#else
/* the ESP8266 has no devui_wifi: the types, so a sketch for both chips builds */
typedef enum {
    DEVUI_WIFI_SETUP_OPEN,
    DEVUI_WIFI_SETUP_PHONE,
    DEVUI_WIFI_SETUP_TRYING,
    DEVUI_WIFI_SETUP_WRONG_PASSWORD,
    DEVUI_WIFI_SETUP_NO_ANSWER,
    DEVUI_WIFI_SETUP_NO_INTERNET,
    DEVUI_WIFI_SETUP_JOINED,
    DEVUI_WIFI_SETUP_CLOSED,
    DEVUI_WIFI_SETUP_CONNECTED,
} devui_wifi_setup_kind_t;
typedef struct {
    devui_wifi_setup_kind_t kind;
    const char *ap_ssid;
    const char *ap_pass;
    const char *qr_text;
    const char *ssid;
    int phones;
} devui_wifi_setup_event_t;
typedef void (*devui_wifi_setup_cb_t)(const devui_wifi_setup_event_t *ev, void *ctx);
typedef enum { DEVUI_WIFI_PASS_EACH_OPEN = 0, DEVUI_WIFI_PASS_FIXED } devui_wifi_pass_mode_t;
#define DEVUI_WIFI_PASS_BUF 13
#endif

class DevUIWifiClass {
public:
    /* Starts it: `product` names the page's header, `prefix` the board's network ("Horas" gives "Horas-7K3Q",
     * drawn at each opening, or "Horas-3F2A", the end of the MAC, with a fixed password; up to 27 bytes). Both must outlive the object, as literals do. passMode: a new password each time the network opens
     * (a product with a screen), or one for the board's life (a label; credentials() gives it). */
    esp_err_t begin(const char *product, const char *prefix, devui_wifi_setup_cb_t onSetup = nullptr,
                    void *ctx = nullptr, devui_wifi_pass_mode_t passMode = DEVUI_WIFI_PASS_EACH_OPEN,
                    uint32_t openAfterMs = 0);
    /* From the sketch's DevUI.onEvent callback: the cloud's answer and the pairing link, for the page. */
    void onEvent(const devui_event_t *ev);
    /* Opens the board's network now (a button), also online; it stays up until the page's network works or close(). */
    esp_err_t open();
    /* Closes it now. */
    esp_err_t close();
    /* Forgets the stored network (and the fixed password) and opens the board's network. */
    esp_err_t forget();
    /* The network chosen by other means than the page (a serial console, a test rig), while the board's network is
     * up: the same test the page starts. ESP_ERR_INVALID_STATE with it down, ESP_ERR_INVALID_ARG otherwise refused. */
    esp_err_t join(const char *ssid, const char *pass);
    bool isOpen();
    /* With DEVUI_WIFI_PASS_FIXED: the network's name (33 bytes) and password (DEVUI_WIFI_PASS_BUF, 13), for a label. */
    esp_err_t credentials(char *ssid, char *pass);
};

extern DevUIWifiClass DevUIWifi;

#endif /* DEVUI_WIFI_ARDUINO_H */

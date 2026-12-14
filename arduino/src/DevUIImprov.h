/* DevUIImprov: Improv Serial (improv-wifi.com/serial, version 1) on the Arduino's serial (25/11/2026; D-C18 of the hub's
 * proposal 2026-11-25-dispositivos-da-comunidade): the board takes the Wi-Fi it is given over the cable and answers with
 * the redirect URL of its pairing code (the base the cloud sent plus the code), as the ESP-IDF's devui_improv does. It
 * is what the portal's install of a community project and its "Ler pela USB" speak, and ESP Web Tools too.
 *
 *     #include <DevUI.h>
 *     #include <DevUIImprov.h>
 *     void onEvent(const devui_event_t *ev, void *) { DevUIImprov.onEvent(ev); }
 *     void setup() {
 *       Serial.begin(115200);
 *       WiFi.mode(WIFI_STA);
 *       WiFi.begin();                 // the network kept from before, if any
 *       DevUIImprov.begin(Serial, "Meu relé");
 *       DevUI.onEvent(onEvent);
 *       DevUI.begin(DEVUI_BUNDLE, "1.0.0");
 *     }
 *     void loop() { DevUIImprov.loop(); }
 *
 * The Wi-Fi goes to WiFi.begin(ssid, password), which the core keeps in its flash as any station's; joining waits up to
 * 20 s inside loop(). The password is never written to the serial nor kept here. The trust order (Improv's vendor 0xF0
 * of the ESP-IDF component) is not here. */
#ifndef DEVUI_IMPROV_ARDUINO_H
#define DEVUI_IMPROV_ARDUINO_H

#include <Arduino.h>

#include "devui/devui.h"

class DevUIImprovClass {
public:
    /* Reads Improv's packets from `port` from now on (call it after Serial.begin). `deviceName` is the fourth string of
     * "device information"; it must outlive the object, as a literal does. */
    void begin(Stream &port, const char *deviceName = "ThingFace");
    /* In loop(): the bytes that came, the answers, the URL's wait. */
    void loop();
    /* From the app's DevUI.onEvent callback: the pairing code and its URL, and the owner. */
    void onEvent(const devui_event_t *ev);

private:
    void feed(uint8_t b);
    void rpc(const uint8_t *d, uint8_t len);
    void wifi(const uint8_t *d, uint8_t len);
    void packet(uint8_t type, const uint8_t *data, uint8_t len);
    void state(uint8_t st);
    void error(uint8_t e);
    void result(uint8_t cmd, const char *const *s, int n);
    void scan();
    void waitUrl(uint8_t cmd);

    Stream *port_ = nullptr;
    const char *name_ = "ThingFace";
    uint8_t p_[6 + 3 + 255 + 1];
    size_t n_ = 0;
    char url_[161] = {0};   /* the URL of the last PAIR_CODE; "" = none */
    bool owned_ = false;    /* paired: no URL to give */
    uint8_t pending_ = 0;   /* the command whose result waits for the URL, 0 = none */
    uint32_t pendingAt_ = 0;
};

extern DevUIImprovClass DevUIImprov;

#endif /* DEVUI_IMPROV_ARDUINO_H */

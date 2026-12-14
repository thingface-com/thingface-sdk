/* DevUIImprov (DevUIImprov.h): Improv Serial on the Arduino's serial, 25/11/2026. The packet is the ESP-IDF component's
 * (ports/esp-idf/devui_improv/improv_serial.c): "IMPROV" | version 1 | type | length | data | checksum (the sum of every
 * byte before it), each one starting a line of its own (ESP Web Tools takes packets only at a line's start). Types: 0x01
 * current state, 0x02 error state, 0x03 RPC command, 0x04 RPC result. Commands: 0x01 send Wi-Fi settings, 0x02 request
 * current state, 0x03 request device information, 0x04 request scanned networks (an empty list: no scan here). */
#include "DevUIImprov.h"

#include <string.h>

#if defined(ARDUINO_ARCH_ESP8266)
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif

namespace {
constexpr uint8_t kVersion = 1;
constexpr uint8_t kState = 0x01, kError = 0x02, kRpc = 0x03, kResult = 0x04;
constexpr uint8_t kCmdWifi = 0x01, kCmdState = 0x02, kCmdInfo = 0x03, kCmdScan = 0x04;
constexpr uint8_t kReady = 0x02, kProvisioning = 0x03, kProvisioned = 0x04;
constexpr uint8_t kErrNone = 0x00, kErrInvalid = 0x01, kErrUnknown = 0x02, kErrNoConnect = 0x03;
constexpr uint32_t kJoinMs = 20000;   /* the Wi-Fi given has this long to connect */
constexpr uint32_t kUrlWaitMs = 10000; /* a result that waits for the URL: past this, the URL there is, or none */
} // namespace

DevUIImprovClass DevUIImprov;

void DevUIImprovClass::begin(Stream &port, const char *deviceName)
{
    port_ = &port;
    if (deviceName != nullptr) {
        name_ = deviceName;
    }
}

void DevUIImprovClass::packet(uint8_t type, const uint8_t *data, uint8_t len)
{
    if (port_ == nullptr) {
        return;
    }
    uint8_t p[1 + 6 + 3 + 255 + 2];
    size_t n = 0;
    uint8_t sum = 0;
    p[n++] = '\n';
    memcpy(p + n, "IMPROV", 6);
    n += 6;
    p[n++] = kVersion;
    p[n++] = type;
    p[n++] = len;
    memcpy(p + n, data, len);
    n += len;
    for (size_t i = 1; i < n; i++) {
        sum = (uint8_t)(sum + p[i]);
    }
    p[n++] = sum;
    p[n++] = '\n';
    port_->write(p, n);
    port_->flush();
}

void DevUIImprovClass::state(uint8_t st)
{
    packet(kState, &st, 1);
}

void DevUIImprovClass::error(uint8_t e)
{
    packet(kError, &e, 1);
}

void DevUIImprovClass::result(uint8_t cmd, const char *const *s, int n)
{
    uint8_t d[255];
    size_t used = 2;
    d[0] = cmd;
    for (int i = 0; i < n; i++) {
        size_t l = strlen(s[i]);
        if (l > 0xFF || used + 1 + l > sizeof d) {
            break;
        }
        d[used++] = (uint8_t)l;
        memcpy(d + used, s[i], l);
        used += l;
    }
    d[1] = (uint8_t)(used - 2);
    packet(kResult, d, (uint8_t)used);
}

// The networks the board sees (1.11.0, the portal's list to pick from): one result per SSID, the strongest once, at most
// 20, hidden ones left out, then the empty result that ends the list. Blocking (about 2 s) in loop(), as the rest of
// Improv here; a scan that fails ends the list empty and the portal asks the network by name.
void DevUIImprovClass::scan()
{
    int n = WiFi.scanNetworks(false, false);
    int sent = 0;
    for (int i = 0; i < n && sent < 20; i++) {
        String ssid = WiFi.SSID(i);
        if (ssid.length() == 0) {
            continue;
        }
        bool better = false;
        for (int j = 0; j < n && !better; j++) {
            better = j != i && WiFi.SSID(j) == ssid && (WiFi.RSSI(j) > WiFi.RSSI(i) || (WiFi.RSSI(j) == WiFi.RSSI(i) && j < i));
        }
        if (better) {
            continue;
        }
        char rssi[8];
        snprintf(rssi, sizeof rssi, "%d", (int)WiFi.RSSI(i));
#if defined(ESP8266)
        const bool open = WiFi.encryptionType(i) == ENC_TYPE_NONE;
#else
        const bool open = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
#endif
        const char *row[3] = {ssid.c_str(), rssi, open ? "NO" : "YES"};
        result(kCmdScan, row, 3);
        sent++;
    }
    if (n > 0) {
        WiFi.scanDelete();
    }
    result(kCmdScan, nullptr, 0);
}

void DevUIImprovClass::waitUrl(uint8_t cmd)
{
    pending_ = cmd;
    pendingAt_ = millis();
}

void DevUIImprovClass::wifi(const uint8_t *d, uint8_t len)
{
    /* SSID length, SSID (up to 32 B), password length, password (up to 63 B) */
    if (len < 2 || d[0] > 32 || 1u + d[0] + 1u > len) {
        error(kErrInvalid);
        return;
    }
    uint8_t sl = d[0];
    uint8_t pl = d[1 + sl];
    if (pl > 63 || 2u + sl + pl != len) {
        error(kErrInvalid);
        return;
    }
    char ssid[33] = {0};
    char pass[64] = {0};
    memcpy(ssid, d + 1, sl);
    memcpy(pass, d + 2 + sl, pl);
    error(kErrNone);
    state(kProvisioning);
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    WiFi.begin(ssid, pl > 0 ? pass : nullptr);
    memset(pass, 0, sizeof pass); /* the password off the stack */
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < kJoinMs) {
        delay(100);
    }
    if (WiFi.status() != WL_CONNECTED) {
        error(kErrNoConnect);
        state(kReady);
        return;
    }
    state(kProvisioned);
    waitUrl(kCmdWifi);
}

void DevUIImprovClass::rpc(const uint8_t *d, uint8_t len)
{
    if (len < 2 || d[1] + 2u != len) {
        error(kErrInvalid);
        return;
    }
    switch (d[0]) {
    case kCmdWifi:
        wifi(d + 2, d[1]);
        break;
    case kCmdState:
        if (WiFi.status() == WL_CONNECTED) {
            state(kProvisioned);
            waitUrl(kCmdState);
        } else {
            state(kReady);
        }
        break;
    case kCmdInfo: {
#if defined(ARDUINO_ARCH_ESP8266)
        const char *chip = "ESP8266";
#else
        const char *chip = ESP.getChipModel();
#endif
        const char *info[4] = {"thingface-arduino", "1", chip, name_};
        result(kCmdInfo, info, 4);
        break;
    }
    case kCmdScan:
        scan();
        break;
    default:
        error(kErrUnknown);
        break;
    }
}

void DevUIImprovClass::feed(uint8_t b)
{
    if (n_ < 6) {
        if (b == (uint8_t) "IMPROV"[n_]) {
            p_[n_++] = b;
            return;
        }
        n_ = 0;
        if (b == 'I') {
            p_[n_++] = b;
        }
        return;
    }
    p_[n_++] = b;
    if (n_ < 9 || n_ < 9u + p_[8] + 1u) {
        return;
    }
    size_t len = 9u + p_[8];
    uint8_t sum = 0;
    for (size_t i = 0; i < len; i++) {
        sum = (uint8_t)(sum + p_[i]);
    }
    n_ = 0;
    if (p_[6] != kVersion || sum != p_[len]) {
        error(kErrInvalid);
    } else if (p_[7] == kRpc) {
        rpc(p_ + 9, p_[8]);
    }
}

void DevUIImprovClass::loop()
{
    if (port_ == nullptr) {
        return;
    }
    while (port_->available() > 0) {
        int c = port_->read();
        if (c < 0) {
            break;
        }
        feed((uint8_t)c);
    }
    if (pending_ != 0) {
        bool have = url_[0] != '\0';
        if (have || owned_ || millis() - pendingAt_ >= kUrlWaitMs) {
            const char *u[1] = {url_};
            result(pending_, u, have ? 1 : 0);
            pending_ = 0;
        }
    }
}

void DevUIImprovClass::onEvent(const devui_event_t *ev)
{
    if (ev == nullptr) {
        return;
    }
    if (ev->type == DEVUI_EV_PAIR_CODE) {
        owned_ = false;
        url_[0] = '\0';
        if (ev->pair_url != nullptr && strlen(ev->pair_url) < sizeof url_) {
            strcpy(url_, ev->pair_url);
        }
    } else if (ev->type == DEVUI_EV_PAIRED) {
        owned_ = true;
        url_[0] = '\0';
    } else if (ev->type == DEVUI_EV_UNPAIRED) {
        owned_ = false;
    }
}

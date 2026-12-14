/* DevUIOta (DevUIOta.h): the ring of the portal's hex into devui_ota_begin, on both chips. The ring lives here, for the
 * program's life (devui_ota_begin keeps the pointer). tests/arduino/test_arduino_ota.cpp runs it on the PC against a
 * devui_ota_begin of the test. */

#include "DevUIOta.h"

#include <Arduino.h>
#include <string.h>

#if !defined(ARDUINO_ARCH_ESP8266)
#include "esp_log.h"
#endif

#ifndef DEVUI_ARDUINO_SERIAL
#define DEVUI_ARDUINO_SERIAL 1
#endif

DevUIOtaClass DevUIOta;

namespace {

uint8_t s_ring[DEVUI_FW_KEYS_MAX][32];
bool s_started; /* devui_ota_begin took s_ring: it is never written again */

int nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

void say(const char *what, unsigned i)
{
#if DEVUI_ARDUINO_SERIAL
    if (!Serial) {
        Serial.begin(115200);
    }
    Serial.printf("DevUIOta: chave %u: %s\n", i + 1u, what);
#else
    (void)what;
    (void)i;
#endif
}

} // namespace

bool DevUIOtaClass::parseKey(const char *hex, uint8_t out[32])
{
    uint8_t b[32];
    uint8_t any = 0;
    if (hex == nullptr) {
        return false;
    }
    for (size_t i = 0; i < 32u; i++) {
        int hi = nibble(hex[2u * i]);
        int lo = hi < 0 ? -1 : nibble(hex[2u * i + 1u]);
        if (lo < 0) {
            return false; /* a character that is not hex, or the text ends before 64 */
        }
        b[i] = (uint8_t)(hi << 4 | lo);
        any |= b[i];
    }
    if (hex[64] != '\0' || any == 0u) {
        return false; /* longer than 64, or only zeros */
    }
    memcpy(out, b, 32);
    return true;
}

devui_err_t DevUIOtaClass::begin(const char *publicKeyHex, const devui_ota_hooks_t *hooks)
{
    devui_ota_options_t opt;
    memset(&opt, 0, sizeof opt);
    if (hooks != nullptr) {
        opt.hooks = *hooks;
    }
    return begin(&publicKeyHex, 1, &opt);
}

devui_err_t DevUIOtaClass::begin(const char *const *publicKeysHex, uint8_t n, const devui_ota_options_t *options)
{
    devui_ota_options_t opt;
    uint8_t ring[DEVUI_FW_KEYS_MAX][32];
    if (s_started) {
        return ESP_ERR_INVALID_STATE; /* the engine reads s_ring: a second begin never changes the ring under it */
    }
    if (publicKeysHex == nullptr || n == 0u || n > DEVUI_FW_KEYS_MAX) {
        say("o anel tem de 1 a 4 chaves", 0);
        return ESP_ERR_INVALID_ARG;
    }
    for (uint8_t i = 0; i < n; i++) {
        if (!parseKey(publicKeysHex[i], ring[i])) {
            say("não é uma chave pública: são 64 caracteres hex, a \"Chave pública (hex)\" do portal", i);
            return ESP_ERR_INVALID_ARG;
        }
        for (uint8_t j = 0; j < i; j++) {
            if (memcmp(ring[i], ring[j], 32) == 0) {
                say("repete uma chave anterior do anel", i);
                return ESP_ERR_INVALID_ARG;
            }
        }
    }
    if (options != nullptr) {
        opt = *options;
    } else {
        memset(&opt, 0, sizeof opt);
    }
    memcpy(s_ring, ring, sizeof ring);
    opt.keys = (const uint8_t(*)[32])s_ring;
    opt.n_keys = n;
#if !defined(ARDUINO_ARCH_ESP8266)
    esp_log_level_set("devui_ota", ESP_LOG_INFO); /* the core's default level would hide the OTA's lines */
#endif
    devui_err_t r = devui_ota_begin(&opt);
    s_started = r == ESP_OK;
    return r;
}

devui_err_t DevUIOtaClass::restartNow()
{
    return devui_ota_restart_now();
}

devui_ota_phase_t DevUIOtaClass::state()
{
    return devui_ota_state();
}

devui_ota_progress_t DevUIOtaClass::progress()
{
    devui_ota_progress_t p;
    devui_ota_progress(&p);
    return p;
}

uint8_t DevUIOtaClass::percent()
{
    return progress().percent;
}

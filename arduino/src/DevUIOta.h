#ifndef DEVUI_ARDUINO_DEVUI_OTA_H
#define DEVUI_ARDUINO_DEVUI_OTA_H

/* The remote firmware update in the Arduino library (P87; T42.2 on the ESP32, T43.2 on the ESP8266): the SDK's devui_ota
 * (devui/devui_ota.h, the same functions as the ESP-IDF component) with the ring of keys given as the portal shows it,
 * 64 hex characters (Product > Firmware > Firmware key, "Public key (hex)"). Call it once in setup(), after WiFi.begin
 * and before DevUI.begin:
 *
 *     #include <DevUI.h>
 *     #include <DevUIOta.h>
 *     DevUIOta.begin("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
 *     DevUI.begin(cfg);                      // cfg.fw_version: the version the release carries
 *
 * The board takes only releases signed by a key of the ring; nothing over the wire changes it. The hooks (on_offer,
 * on_ready, is_healthy: devui/devui_ota_engine.h) run in the SDK's task on the ESP32 and in loop() on the ESP8266.
 *
 * What each chip does (docs/ota.md):
 *   - ESP32 (the core 3.3): the bytes come by HTTPS straight from the storage, into the inactive slot of the SDK's
 *     partition table (the partitions.csv of the example's folder); the new image confirms itself after the restart
 *     (connected, 60 s, is_healthy) or goes back to the one before, by the bootloader's rollback, which the core's
 *     bootloader has. The library overrides the core's verifyRollbackLater for that (devui_ota_arduino.c). A second TLS
 *     session is open during the download (~62 KB of heap on a classic ESP32 without PSRAM); with channel_only in the
 *     options (0.5.0) the bytes come over the SDK's own connection instead, as on the ESP8266;
 *   - ESP8266 (the core 3.1.2): the bytes come over the SDK's own connection (FW_CHUNK), into the free space below the
 *     file system (the Updater), checked before Update.end(); after the restart the eboot copies the new image over the
 *     old one, and there is no way back: is_healthy is never asked, and the image has to keep the SDK up. The layout
 *     4m3m has no free space and refuses every offer ("espaco"); 4m1m (the PlatformIO's default) or 4m2m. */

#include <stddef.h>
#include <stdint.h>

#include "devui_arduino.h"
#include "devui/devui.h"
#include "devui/devui_ota.h"

class DevUIOtaClass {
public:
    /* devui_ota_begin with the ring of one key (the portal's 64 hex characters) and the hooks, if any (NULL: accept
     * every offer, restart by itself, healthy). ESP_ERR_INVALID_ARG when the text is not a key (said on the serial);
     * the rest as devui_ota_begin: ESP_ERR_INVALID_STATE called twice, ESP_ERR_NOT_FOUND with no OTA slot in the table
     * (ESP32), ESP_ERR_NOT_SUPPORTED with a flash layout without the SDK's sector (ESP8266). */
    devui_err_t begin(const char *publicKeyHex, const devui_ota_hooks_t *hooks = nullptr);
    /* the same with the whole ring (1 to 4 keys, the portal's order: after a rotation, the old one and the new one) and
     * the options (its keys ignored; NULL: the defaults) */
    devui_err_t begin(const char *const *publicKeysHex, uint8_t n, const devui_ota_options_t *options = nullptr);
    /* devui_ota_restart_now: after on_ready answered DEVUI_OTA_RESTART_LATER */
    devui_err_t restartNow();
    /* devui_ota_state: DEVUI_OTA_IDLE, _DOWNLOADING, _PROMOTED, _CONFIRMING */
    devui_ota_phase_t state();
    /* devui_ota_progress (1.2.0): the phase, the bytes taken, the artifact's size and the percentage, for a bar on the
     * screen; percent() is its percentage alone (0 to 100; 0 when no update runs) */
    devui_ota_progress_t progress();
    uint8_t percent();
    /* 64 hex characters (either case) into 32 bytes; false when it is not exactly that, or only zeros */
    static bool parseKey(const char *hex, uint8_t out[32]);
};

extern DevUIOtaClass DevUIOta;

#endif /* DEVUI_ARDUINO_DEVUI_OTA_H */

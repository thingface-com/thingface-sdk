#ifndef DEVUI_OTA_H
#define DEVUI_OTA_H

/* devui_ota: the remote firmware update of the ThingFace SDK on the ESP-IDF (P87, T39.1 to T39.4), an optional
 * component beside devui. The cloud offers a release over the SDK's connection (FW_OFFER); the board downloads the
 * signed artifact by HTTPS straight from the storage (the URL mode, esp_http_client with the CA bundle, streaming), checks
 * the envelope's header (the Ed25519 of the product's firmware key, the anti-downgrade floor kept in the NVS devui, the
 * size, the chip) before the first byte written, writes the inactive slot (esp_ota_begin with
 * OTA_WITH_SEQUENTIAL_WRITES, yielding the core every 32 KB), reads it back and checks its SHA-256 and the signature
 * again after esp_ota_end, and only then calls esp_ota_set_boot_partition. After the restart, the new image confirms
 * itself (connected, HELLO_ACK, 60 s, the app's is_healthy) with esp_ota_mark_app_valid_cancel_rollback, or goes back to
 * the image before; with no reconnection (HELLO_ACK) CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S after the boot (10 min,
 * D-OTA22) it goes back too (reconnected in time, the 60 s and is_healthy go on past it, up to 5 min more). Three failures in a row of a release, whatever failed (the network, the HTTP, a deadline, the image:
 * D-OTA23), or one reversion, suspend it on the board.
 *
 *     // sdkconfig: CONFIG_DEVUI_OTA_KEY_1="<the portal's "Public key (hex)", 64 characters>"
 *     devui_ota_options_t o = {0};                   // keys NULL: the ring of the sdkconfig
 *     ESP_ERROR_CHECK(devui_ota_begin(&o));          // after nvs_flash_init, before devui_start
 *     ESP_ERROR_CHECK(devui_start(&cfg));
 *
 * Needs a partition table with two OTA slots (the SDK's partitions.csv), the curve P-384 in the mbedTLS (the storage's
 * roots are P-384 keys; the build fails without it) and, for the reversion of an image that dies before confirming,
 * CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE in the bootloader; without it the HELLO says "no rollback" (FW_CAPS) and the
 * portal warns, and no OTA can add it later (the bootloader is not updated). Writing the flash turns its cache off:
 * every ISR that must run during a download has to be IRAM-safe. The guide: docs/ota.md.
 *
 * The same header in the Arduino library (T42.2, T43.2): on the Arduino-ESP32 this very component, compiled inside the
 * core 3.3 (arduino/src/devui_ota_arduino.c, which also overrides the core's verifyRollbackLater, so the core does not
 * confirm a new image before the SDK's check of its health); on the ESP8266 another platform under the same functions
 * (arduino/src/devui_8266_ota.cpp: the channel mode over the Updater, no way back). There the ring has no sdkconfig:
 * keys is required (DevUIOta.h takes the portal's hex). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui/devui_ota_engine.h"
#include "esp_err.h"
#if !defined(ARDUINO_ARCH_ESP8266) /* the ESP8266 has no partitions nor attachments (broken there since 1.7.0) */
#include "esp_partition.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* The product's Ed25519 firmware keys (D-OTA10; the portal shows the public one in hex), in the ring's order: 1 to
     * 4. The board takes only releases signed by one of them; nothing over the wire changes them (the key's rotation is
     * a release signed by the old key that brings the new one). They must outlive the SDK. NULL with n_keys 0: the
     * ring of the sdkconfig, CONFIG_DEVUI_OTA_KEY_1..4 (the portal's 64 hex characters, checked by the build). */
    const uint8_t (*keys)[32];
    uint8_t n_keys;
    /* The app's hooks (D-OTA4, D-OTA5): on_offer (accept, defer or refuse; NULL accepts), on_ready (restart now or
     * later, devui_ota_restart_now; NULL restarts by itself) and is_healthy (NULL: healthy), called from the SDK's task;
     * their ctx goes in hooks.ctx. */
    devui_ota_hooks_t hooks;
    /* 0: the defaults, 60 s after the HELLO_ACK, and a reconnection (HELLO_ACK) at most
     * CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S from the boot (10 min, D-OTA22) before the SDK reverts; reconnected in time,
     * the confirmation goes on past it, up to 5 min more (or confirm_ms + 1 min, when longer) */
    uint32_t confirm_ms;
    uint32_t confirm_deadline_ms;
    /* also the channel mode (the bytes over the SDK's connection, FW_WANT/FW_CHUNK); false, the E1: the URL mode only.
     * The ESP8266 (devui_8266_ota.cpp) downloads by the channel only, whatever this says. */
    bool channel;
    /* the channel mode's credit, in bytes, of each FW_WANT; 0: the SDK's (on the ESP-IDF, 4 pieces of the MAX_RX_FRAME
     * less 16; on the ESP8266 too, 4 pieces, 4,032 B: through the production, on 16/11, the window of 4 took 57 s for
     * 473 KB against 99 s with 1, with ~1.2 KB more heap at its lowest; 1,008 B, one piece, saves that heap) */
    uint32_t window;
    /* the channel mode only (0.5.0): the HELLO does not announce the URL mode (FW_CAP_URL), so the cloud offers by the
     * channel and no second TLS session is ever opened; implies channel. For a board without the heap for the
     * download's TLS session (the URL mode took ~62 KB in a classic ESP32 without PSRAM, docs/ota.md). The ESP8266
     * downloads by the channel only, whatever this says. */
    bool channel_only;
    /* the channel mode (1.23.0): how long the download waits with no new byte, connected, before it drops the
     * connection and resumes from where it stopped on the next one (spec §13m.4); after 3 drops in a row with no byte
     * between them, the next stall fails it (falhou, prazo). 0: CONFIG_DEVUI_OTA_STALL_S (30 s); the ESP8266, 30 s.
     * Give more to a network that pauses long and comes back (a Wi-Fi losing in bursts at the edge of its range) */
    uint32_t stall_ms;
} devui_ota_options_t;

/* Reads the OTA's state from the NVS devui, looks at the boot (an OTA interrupted, the new image waiting for its
 * confirmation, the image before running again after a reversion) and hands the SDK's connection its hooks. Call it
 * once, after nvs_flash_init() and before devui_start. ESP_ERR_INVALID_ARG with no keys (none passed and none in the
 * sdkconfig) or more than 4;
 * ESP_ERR_INVALID_STATE when called twice; ESP_ERR_NOT_FOUND with no OTA slot in the partition table; ESP_FAIL when
 * the NVS does not open. */
esp_err_t devui_ota_begin(const devui_ota_options_t *opt);
/* Restarts into the image verified and promoted (after on_ready answered DEVUI_OTA_RESTART_LATER).
 * ESP_ERR_INVALID_STATE when none waits. */
esp_err_t devui_ota_restart_now(void);
/* Where the update is (devui_ota_phase_t of devui/devui_ota_engine.h). */
devui_ota_phase_t devui_ota_state(void);
/* The progress for a screen (1.2.0; devui_ota_progress_t of devui/devui_ota_engine.h): the phase and, while
 * DEVUI_OTA_DOWNLOADING, the artifact's bytes taken, its size and the percentage (the same the portal sees). Any task
 * may call it, as often as the screen redraws; before devui_ota_begin, all 0.
 *
 *     devui_ota_progress_t p;
 *     devui_ota_progress(&p);
 *     if (p.phase == DEVUI_OTA_DOWNLOADING) draw_bar(p.percent);
 */
void devui_ota_progress(devui_ota_progress_t *out);

#if !defined(ARDUINO_ARCH_ESP8266)
/* An attachment of the release (1.7.0; docs/ota.md, "Anexos da release"): the image the SDK wrote and checked in a data
 * partition before the app's (the coprocessor's firmware, say), from the offset 0 of `partition`, size bytes. */
typedef struct {
    const esp_partition_t *partition;
    uint32_t size;
    uint8_t sha256[32];
    char version[DEVUI_FW_VERSION_MAX + 1]; /* the attachment's version, as published */
    uint32_t release;                       /* the release whose signed header brought it (an earlier one when the
                                             * image did not change since) */
} devui_ota_attachment_t;

/* The attachment `name` of the image running (CONFIG_DEVUI_OTA_ATTACHMENTS) kept in a partition, by the record of its
 * release: the one just promoted while it waits for its confirmation, else the one confirmed; after a reversion, the
 * image before finds its own. Update the coprocessor only after the new image confirmed itself (1.8.0: a coprocessor
 * that restarts the host, as the ESP-Hosted after its activate, would otherwise cut the confirmation and revert it). ESP_ERR_NOT_FOUND: an image flashed by cable
 * (no release), a release without it, or no partition holding it any more (the app then uses what it has, the image
 * built in, say); ESP_ERR_INVALID_STATE before devui_ota_begin; ESP_ERR_NOT_SUPPORTED with the option off. Any task.
 *
 *     devui_ota_attachment_t a;
 *     if (devui_ota_attachment("c6", &a) == ESP_OK && !c6_runs(a.sha256)) {
 *         c6_flash_from(a.partition, a.size);   // the app's, never the SDK's
 *     }
 */
esp_err_t devui_ota_attachment(const char *name, devui_ota_attachment_t *out);
#endif /* !ARDUINO_ARCH_ESP8266 */

/* The record of the attachment `name` (1.8.0; docs/ota.md, "O anexo entregue ao app"), whether a partition or the
 * app's destination (devui_ota_options_t.hooks.ax_*) took it: its name, version, size, SHA-256 (of the image as
 * published) and the release that brought it. before false: the image running (a release that did not bring it keeps
 * the one before, its release the older one); before true: the release confirmed before the image running (while the
 * new image waits for its confirmation, the confirmed one), the one to go back to (none when that image was flashed
 * by cable). In the record means the app's ax_end(true) answered 0, or its ax_have said it already holds it.
 * ESP_ERR_NOT_FOUND: an image flashed by cable, no such release, or none of that name;
 * ESP_ERR_INVALID_STATE before devui_ota_begin; ESP_ERR_NOT_SUPPORTED with the option off. Any task.
 *
 *     devui_ota_ax_info_t a;
 *     if (devui_ota_state() != DEVUI_OTA_CONFIRMING &&      // only once the new image confirmed itself
 *         devui_ota_attachment_info("c6", false, &a) == ESP_OK && !c6_runs(a.sha256)) {
 *         c6_activate(a.sha256);   // the image the app's ax_* already wrote into the coprocessor
 *     }
 */
esp_err_t devui_ota_attachment_info(const char *name, bool before, devui_ota_ax_info_t *out);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_OTA_H */

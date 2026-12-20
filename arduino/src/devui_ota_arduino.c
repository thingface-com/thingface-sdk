/* devui_ota on the Arduino-ESP32 (T42.2, D-OTA6): the ESP-IDF component's platform (ports/esp-idf/devui_ota/
 * devui_ota_esp.c), compiled unchanged inside the core 3.3, whose libraries are the ESP-IDF 5.5's: esp_ota_ops,
 * esp_partition, esp_http_client and the IDF's bundle of CAs (esp_crt_bundle, complete in the core's libraries:
 * CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL). tools/pack_arduino.py copies it as devui/devui_ota_esp.c.inc, as
 * devui_esp_arduino.c does with the SDK's port; this wrapper gives it what the component's Kconfig and CMakeLists.txt
 * give it on ESP-IDF.
 *
 * And it overrides the core's verifyRollbackLater (cores/esp32/esp32-hal-misc.c, a weak function): without it, the
 * core's initArduino marks a new image valid at the boot (esp_ota_mark_app_valid_cancel_rollback), before setup(),
 * and the SDK's check of its health (D-OTA5: connected, HELLO_ACK, 60 s, is_healthy) would decide nothing: an image
 * that dies after the boot would never go back. With it, the core leaves the image PENDING_VERIFY whenever the SDK's
 * OTA promoted it (the record devui.fw_pend of the engine, in the SDK's NVS), and the SDK confirms or reverts it. An
 * image that came by another way (an app's own Update or ArduinoOTA) has no record, and the core confirms it as before.
 * The core links this object whenever devui_ota_begin is used (an archive's member is pulled by that symbol, and its
 * strong verifyRollbackLater wins over the weak one), with the Arduino IDE as with PlatformIO since the library is
 * linked as an archive there too (dot_a_linkage, the memory's review of 26/11/2026; before it, the IDE linked every
 * object of the library, and the rule above kept a sketch without the OTA as it was). */

#if !defined(ARDUINO_ARCH_ESP8266) /* the ESP8266 has a platform of its own, devui_8266_ota.cpp */

/* the component's own log tag at INFO, before any header reaches esp_log.h (the core is built with
 * CONFIG_LOG_MAXIMUM_LEVEL at ERROR, which would compile the OTA's lines out; DevUIOta.begin lets them through at run
 * time) */
#define LOG_LOCAL_LEVEL 3 /* ESP_LOG_INFO */

#include <stdbool.h>
#include <stdint.h>

#include "devui_arduino.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

/* The Kconfig of ports/esp-idf/devui_ota, with its defaults; a build may set them with -D */
#ifndef CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S
#define CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S 600 /* D-OTA22: 10 min from the boot */
#endif
#ifndef CONFIG_DEVUI_OTA_STALL_S
#define CONFIG_DEVUI_OTA_STALL_S 30 /* 1.23.0: the channel mode's stall before the drop and the resume */
#endif
#if defined(CONFIG_DEVUI_OTA_CA_MINIMAL) && CONFIG_DEVUI_OTA_CA_MINIMAL
#error "CONFIG_DEVUI_OTA_CA_MINIMAL não existe no Arduino: o download usa o pacote de CAs completo do core (D-OTA24)"
#endif

/* What the component's build refuses (CMakeLists.txt, unfit), here at run time: the core's libraries are built once
 * for every sketch, and a custom_sdkconfig that turned these off would fail every sketch's build, OTA or not. The R2's
 * roots are P-384 keys (docs/ota.md, "O pacote de CAs"). */
#if !CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED || !CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#warning "devui_ota: o mbedTLS do core está sem a curva P-384 ou sem o pacote de CAs (custom_sdkconfig?): o download do firmware não confere a cadeia do armazenamento, e devui_ota_begin recusa (docs/ota.md)"
#define DEVUI_OTA_ARDUINO_UNFIT 1
#else
#define DEVUI_OTA_ARDUINO_UNFIT 0
#endif

#if DEVUI_OTA_ARDUINO_UNFIT
#define devui_ota_begin devui_ota_begin_unfit
#endif
#include "devui/devui_ota_esp.c.inc"
#if DEVUI_OTA_ARDUINO_UNFIT
#undef devui_ota_begin
esp_err_t devui_ota_begin(const devui_ota_options_t *opt)
{
    (void)opt;
    ESP_LOGE(TAG, "o mbedTLS do core está sem a curva P-384 (CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED) ou sem o pacote "
                  "de CAs (CONFIG_MBEDTLS_CERTIFICATE_BUNDLE): sem eles o firmware não baixa; tire-os do custom_sdkconfig");
    return ESP_ERR_NOT_SUPPORTED;
}
#endif

/* The core's hook (above): true while an image the SDK's OTA promoted waits for the SDK's confirmation. Runs in
 * initArduino, before the core's nvs_flash_init: the SDK's NVS is opened here as the component opens it (open_nvs: the
 * partition devui, or the common nvs in a table without it), read only, and left initialized for the SDK. */
bool verifyRollbackLater(void)
{
    nvs_handle_t h;
    uint8_t rec[DEVUI_OTA_LEN_PEND];
    size_t n = sizeof rec;
    bool later;
    esp_err_t r = nvs_flash_init_partition("devui");
    if (r == ESP_OK) {
        r = nvs_open_from_partition("devui", "devui", NVS_READONLY, &h);
    } else if (r == ESP_ERR_NOT_FOUND) {
        r = nvs_flash_init(); /* the core calls it again right after: ESP_OK, the partition is already up */
        if (r == ESP_OK) {
            r = nvs_open("devui", NVS_READONLY, &h);
        }
    }
    if (r != ESP_OK) {
        return false; /* no SDK's record (or a broken NVS, which the core then formats): the core's rule */
    }
    later = nvs_get_blob(h, DEVUI_OTA_KEY_PEND, rec, &n) == ESP_OK && n == sizeof rec &&
            ((uint32_t)rec[0] | (uint32_t)rec[1] << 8 | (uint32_t)rec[2] << 16 | (uint32_t)rec[3] << 24) != 0u;
    nvs_close(h);
    return later;
}

#else
typedef int devui_ota_arduino_not_here; /* a translation unit may not be empty (C99) */
#endif

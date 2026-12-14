/* devui_file on the Arduino-ESP32 (1.14.0): the ESP-IDF component's upload (ports/esp-idf/devui_file/devui_file.c),
 * compiled unchanged inside the core 3.3, whose libraries are the ESP-IDF 5.5's: esp_http_client, the mbedTLS's SHA-256
 * and the IDF's bundle of CAs (complete in the core's libraries). tools/pack_arduino.py copies it as
 * devui/devui_file.c.inc, as devui_ota_arduino.c does with the OTA's platform; this wrapper gives it what the
 * component's Kconfig and CMakeLists.txt give it on ESP-IDF. The parsing of the cloud's answers
 * (devui/devui_file_parse.c) has no ESP-IDF header and is compiled as it is.
 *
 * The core links this object only when devui_file_send is used (an archive's member is pulled by that symbol): a
 * sketch that sends no file is as it was. */

#if !defined(ARDUINO_ARCH_ESP8266) /* the ESP8266 has no memory for the second TLS session: no upload there */

/* the component's own log tag at INFO, before any header reaches esp_log.h (the core is built with
 * CONFIG_LOG_MAXIMUM_LEVEL at ERROR, which would compile the upload's lines out) */
#define LOG_LOCAL_LEVEL 3 /* ESP_LOG_INFO */

#include "devui_arduino.h"
#include "sdkconfig.h"

/* The Kconfig of ports/esp-idf/devui_file, with its default; a build may set it with -D */
#ifndef CONFIG_DEVUI_FILE_BUF
#define CONFIG_DEVUI_FILE_BUF 4096
#endif

/* What the component's build refuses (CMakeLists.txt, unfit), here at run time: the core's libraries are built once
 * for every sketch, and a custom_sdkconfig that turned these off would fail every sketch's build, upload or not. The
 * storage's roots are P-384 keys (docs/ota.md, "O pacote de CAs"). */
#if !CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED || !CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#warning "devui_file: o mbedTLS do core está sem a curva P-384 ou sem o pacote de CAs (custom_sdkconfig?): o envio de arquivos não confere a cadeia do armazenamento, e devui_file_send recusa (docs/arquivos.md)"
#define DEVUI_FILE_ARDUINO_UNFIT 1
#else
#define DEVUI_FILE_ARDUINO_UNFIT 0
#endif

#if DEVUI_FILE_ARDUINO_UNFIT
#define devui_file_send devui_file_send_unfit
#endif
#include "devui/devui_file.c.inc"
#if DEVUI_FILE_ARDUINO_UNFIT
#undef devui_file_send
devui_file_err_t devui_file_send(const devui_file_send_t *f, devui_file_result_t *result)
{
    (void)f;
    if (result != NULL) {
        memset(result, 0, sizeof *result);
    }
    ESP_LOGE(TAG, "o mbedTLS do core está sem a curva P-384 (CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED) ou sem o pacote "
                  "de CAs (CONFIG_MBEDTLS_CERTIFICATE_BUNDLE): sem eles nenhuma parte sobe; tire-os do custom_sdkconfig");
    return DEVUI_FILE_ERR_NETWORK;
}
#endif

#endif /* !ARDUINO_ARCH_ESP8266 */

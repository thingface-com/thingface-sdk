/* F2 T11.3: the hello world of scope §6.3 on the Arduino shell, with the heap report of F0 T7.1 and T7.14, for the A/B
 * of the heap on the Arduino core (one sdkconfig variable at a time, examples/arduino-heap/README.md).
 *
 * Measurement only, never published: the lines of the hello world are the ones of arduino/examples/Hello/Hello.ino
 * (WiFi.begin, onMessage, begin), and the report goes around them:
 *   - the first line "medida:" right after WiFi.begin, before DevUI.begin: the heap with only the Wi-Fi on (as the
 *     IDF example's heap=1, which logs it after wifi_start and before devui_start);
 *   - then one line every 5 s: internal heap, its minimum since boot (the handshake's peak) and the largest block, as the
 *     IDF example's, and also the byte-addressable heap (MALLOC_CAP_8BIT: free, minimum, largest block): on the ESP32
 *     the internal heap counts the free IRAM, which only takes 32-bit words and none of the TLS buffers;
 *   - 16 KB taken on purpose right after the 12th line, 55 s after the first, as heap=1 does (the control of T7.1, in
 *     every run; the IDF example's comment says "after 60 s", its count is this one), from the byte-addressable heap,
 *     so both heap_livre and livre_8bit must show it;
 *   - HEAPAB_HOLD_BOOT (the variant ctl16k): 16 KB more taken right after the first line and kept, so a binary 16 KB
 *     heavier than the base must show as such across runs, as each variant is compared to the base.
 *
 * The first line after the boot banner says which variant runs and the TLS and heap options the core was built with,
 * read from its sdkconfig.h: the log proves the binary. The build (examples/arduino-heap/build_ab.py) writes
 * heapab_variant.h; without it (arduino-cli by hand) the variant is "manual". */

#include <WiFi.h>
#include <DevUI.h>
#include "devui_bundle.h"

#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "sdkconfig.h"
#if defined(__has_include)
#if __has_include("heapab_variant.h")
#include "heapab_variant.h"
#endif
#endif
#ifndef HEAPAB_VARIANT
#define HEAPAB_VARIANT "manual"
#endif
#ifndef HEAPAB_HOLD_BOOT
#define HEAPAB_HOLD_BOOT 0
#endif
#define HEAPAB_HOLD_AT_LINE 12 /* as heap=1 of the IDF example (T7.1): the first line counts, so 55 s after it */

static int sessions;

void onMessage(const devui_msg_t *m, void *) { DevUI.send(DEVUI_ALL, m->data, m->len); }

static void onEvent(const devui_event_t *ev, void *)
{
    if (ev->type == DEVUI_EV_SESSION_OPEN) {
        sessions++;
    } else if (ev->type == DEVUI_EV_SESSION_CLOSE) {
        sessions--;
    } else if (ev->type == DEVUI_EV_OFFLINE) {
        sessions = 0;
    }
}

static void report(void *)
{
    static int n;
    static void *held;
    TaskHandle_t sdk = xTaskGetHandle("devui");
    TaskHandle_t ws = xTaskGetHandle("websocket_task");
    int rssi = 0;
    if (esp_wifi_sta_get_rssi(&rssi) != ESP_OK) {
        rssi = 0; /* not associated */
    }
    /* the fields of the IDF example's line (controls.c, report; the stacks in bytes, as the ESP-IDF FreeRTOS counts
     * them), then the time, the byte-addressable heap (on the ESP32 the internal largest block may be in the IRAM,
     * of no use to a TLS buffer) and the SDK's status */
    Serial.printf("medida: t=%lu heap_livre=%u heap_min=%u maior_bloco=%u sessoes=%d pilha_sdk_folga=%u "
                  "pilha_ws_folga=%u rssi=%d livre_8bit=%u min_8bit=%u maior_8bit=%u status=%d\n",
                  (unsigned long)(esp_timer_get_time() / 1000), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), sessions,
                  sdk != NULL ? (unsigned)uxTaskGetStackHighWaterMark(sdk) : 0u,
                  ws != NULL ? (unsigned)uxTaskGetStackHighWaterMark(ws) : 0u, rssi,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL),
                  (int)DevUI.status());
    /* the control in the byte-addressable heap, where the TLS buffers go: on the ESP32 the IRAM has
     * MALLOC_CAP_INTERNAL at the first priority (heap/port/esp32/memory_layout.c), so a block asked only INTERNAL
     * goes there first and livre_8bit would not see it; heap_livre drops by the same either way */
    if (++n == HEAPAB_HOLD_AT_LINE && held == NULL) {
        held = heap_caps_malloc(16 * 1024, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
        Serial.printf("medida: controle: 16 KB alocados de propósito depois da linha %d, %d s depois da primeira (%s)\n",
                      HEAPAB_HOLD_AT_LINE, (HEAPAB_HOLD_AT_LINE - 1) * 5, held != NULL ? "ok" : "falhou");
    }
}

static void banner()
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    Serial.printf("heapab: variante=%s chip=%s rev=%d.%d cpu=%lu MHz idf=%s core=%d.%d.%d\n", HEAPAB_VARIANT,
                  CONFIG_IDF_TARGET, chip.revision / 100, chip.revision % 100, (unsigned long)getCpuFrequencyMhz(),
                  esp_get_idf_version(), ESP_ARDUINO_VERSION_MAJOR, ESP_ARDUINO_VERSION_MINOR,
                  ESP_ARDUINO_VERSION_PATCH);
#if defined(CONFIG_MBEDTLS_ASYMMETRIC_CONTENT_LEN)
    const int asym = 1, in_len = CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN, out_len = CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN;
#else
    const int asym = 0, in_len = CONFIG_MBEDTLS_SSL_MAX_CONTENT_LEN, out_len = CONFIG_MBEDTLS_SSL_MAX_CONTENT_LEN;
#endif
#if defined(CONFIG_MBEDTLS_DYNAMIC_BUFFER)
    const int dyn = 1;
#else
    const int dyn = 0;
#endif
#if defined(CONFIG_MBEDTLS_DYNAMIC_FREE_CONFIG_DATA)
    const int free_cfg = 1;
#else
    const int free_cfg = 0;
#endif
#if defined(CONFIG_MBEDTLS_DYNAMIC_FREE_CA_CERT)
    const int free_ca = 1;
#else
    const int free_ca = 0;
#endif
#if defined(CONFIG_MBEDTLS_SSL_PROTO_DTLS)
    const int dtls = 1;
#else
    const int dtls = 0;
#endif
#if defined(CONFIG_HEAP_POISONING_LIGHT)
    const char *poison = "light";
#elif defined(CONFIG_HEAP_POISONING_COMPREHENSIVE)
    const char *poison = "comprehensive";
#else
    const char *poison = "off";
#endif
    Serial.printf("heapab: mbedtls asym=%d in=%d out=%d dyn=%d free_cfg=%d free_ca=%d dtls=%d; heap_poisoning=%s; "
                  "hold_boot=%d hold_at=%d s\n",
                  asym, in_len, out_len, dyn, free_cfg, free_ca, dtls, poison, HEAPAB_HOLD_BOOT,
                  (HEAPAB_HOLD_AT_LINE - 1) * 5);
}

static void measureBegin()
{
    Serial.begin(115200); /* before the first line; DevUI.begin would start it anyway (the hello world calls none) */
    delay(200);
    banner();
    report(NULL); /* the first line: only the Wi-Fi on, before the SDK */
#if HEAPAB_HOLD_BOOT
    static void *boot_hold = heap_caps_malloc(16 * 1024, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL); /* as report's */
    Serial.printf("medida: controle ctl16k: 16 KB alocados de propósito antes do DevUI.begin (%s)\n",
                  boot_hold != NULL ? "ok" : "falhou");
#endif
    static esp_timer_handle_t t;
    const esp_timer_create_args_t a = {.callback = report, .arg = NULL, .dispatch_method = ESP_TIMER_TASK,
                                       .name = "medida", .skip_unhandled_events = false};
    if (esp_timer_create(&a, &t) == ESP_OK) {
        esp_timer_start_periodic(t, 5 * 1000 * 1000);
    }
}

void setup() {
  WiFi.begin("rede", "senha");
  measureBegin();
  DevUI.onMessage(onMessage);
  DevUI.onEvent(onEvent);
  DevUI.begin(DEVUI_BUNDLE);   // 1º boot: gera a chave e põe o código de pareamento na serial
  Serial.printf("heapab: device_id %s\n", DevUI.deviceId());
}
void loop() {}

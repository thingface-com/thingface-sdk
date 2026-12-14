/* F2 T16.4: the heap and the flash of the ThingFace ESPUI adapter on the ESP32 with no PSRAM, against the same SDK with
 * no adapter (K1). Measurement only, never published.
 *
 * The report is HeapAB's (examples/arduino-heap/HeapAB, F2 T11.3), copied as it is from its includes to measureBegin, so
 * the lines are the same and heap_report.py reads them: the first "medida:" line right after WiFi.begin (only the
 * Wi-Fi on), one every 5 s, 16 KB taken on purpose after the 12th line (the in-run control), and HEAPAB_HOLD_BOOT (16 KB
 * more held from the start: the control across runs). The variants, by -D (adapters/espui/platformio, ESPUI_PIO_SKETCH):
 *   E1-espui    ESPUI's gui example through the adapter (adapters/espui/examples/gui: its controls, callbacks and loop)
 *   E1-ctl16k   E1-espui with HEAPAB_HOLD_BOOT=1
 *   E0-sdk      MEDIDA_SO_SDK=1: the same SDK, the same UI (the adapter's bundle) and the same echo of HeapAB, with no
 *               ESPUI (no control, no client, no ArduinoJson); ThingFaceESPUI.h is included for the bundle only, so
 *               the adapter's global object (two mutexes) is there too
 * W is taken before the controls are made: E1's cost (W - R) counts the controls, ESPUI and the adapter. */

#include <WiFi.h>
#include <ThingFaceESPUI.h>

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
#ifndef MEDIDA_SO_SDK
#define MEDIDA_SO_SDK 0
#endif
#ifndef HEAPAB_HOLD_BOOT
#define HEAPAB_HOLD_BOOT 0
#endif
#define HEAPAB_HOLD_AT_LINE 12 /* as heap=1 of the IDF example (T7.1): the first line counts, so 55 s after it */

static int sessions;

#if MEDIDA_SO_SDK
void onMessage(const devui_msg_t *m, void *) { DevUI.send(DEVUI_ALL, m->data, m->len); }
#endif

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

#if !MEDIDA_SO_SDK
int statusLabelId;
int graphId;
int millisLabelId;
int testSwitchId;

void numberCall(Control* sender, int type)
{
    Serial.println(sender->value);
}

void textCall(Control* sender, int type)
{
    Serial.print("Text: ID: ");
    Serial.print(sender->id);
    Serial.print(", Value: ");
    Serial.println(sender->value);
}

void slider(Control* sender, int type)
{
    Serial.print("Slider: ID: ");
    Serial.print(sender->id);
    Serial.print(", Value: ");
    Serial.println(sender->value);
    // Like all Control Values in ESPUI slider values are Strings. To use them as int simply do this:
    int sliderValueWithOffset = sender->value.toInt() + 100;
    Serial.print("SliderValue with offset");
    Serial.println(sliderValueWithOffset);
}

void buttonCallback(Control* sender, int type)
{
    switch (type)
    {
    case B_DOWN:
        Serial.println("Button DOWN");
        break;

    case B_UP:
        Serial.println("Button UP");
        break;
    }
}

void buttonExample(Control* sender, int type, void* param)
{
    Serial.print("param: ");
    Serial.println((long)param);
    switch (type)
    {
    case B_DOWN:
        Serial.println("Status: Start");
        ESPUI.print(statusLabelId, "Start");
        break;

    case B_UP:
        Serial.println("Status: Stop");
        ESPUI.print(statusLabelId, "Stop");
        break;
    }
}
void padExample(Control* sender, int value)
{
    switch (value)
    {
    case P_LEFT_DOWN:
        Serial.print("left down");
        break;

    case P_LEFT_UP:
        Serial.print("left up");
        break;

    case P_RIGHT_DOWN:
        Serial.print("right down");
        break;

    case P_RIGHT_UP:
        Serial.print("right up");
        break;

    case P_FOR_DOWN:
        Serial.print("for down");
        break;

    case P_FOR_UP:
        Serial.print("for up");
        break;

    case P_BACK_DOWN:
        Serial.print("back down");
        break;

    case P_BACK_UP:
        Serial.print("back up");
        break;

    case P_CENTER_DOWN:
        Serial.print("center down");
        break;

    case P_CENTER_UP:
        Serial.print("center up");
        break;
    }

    Serial.print(" ");
    Serial.println(sender->id);
}

void switchExample(Control* sender, int value)
{
    switch (value)
    {
    case S_ACTIVE:
        Serial.print("Active:");
        break;

    case S_INACTIVE:
        Serial.print("Inactive");
        break;
    }

    Serial.print(" ");
    Serial.println(sender->id);
}

void otherSwitchExample(Control* sender, int value)
{
    switch (value)
    {
    case S_ACTIVE:
        Serial.print("Active:");
        break;

    case S_INACTIVE:
        Serial.print("Inactive");
        break;
    }

    Serial.print(" ");
    Serial.println(sender->id);
}

#endif

void setup()
{
    WiFi.begin("rede", "senha");
    measureBegin();
#if MEDIDA_SO_SDK
    DevUI.onMessage(onMessage);
    DevUI.onEvent(onEvent);
    DevUI.begin(espuiDevUIBundle());
#else
    ESPUI.onEvent(onEvent);
    statusLabelId = ESPUI.label("Status:", ControlColor::Turquoise, "Stop");
    millisLabelId = ESPUI.label("Millis:", ControlColor::Emerald, "0");
    ESPUI.button("Push Button", &buttonCallback, ControlColor::Peterriver, "Press");
    ESPUI.button("Other Button", &buttonExample, ControlColor::Wetasphalt, "Press", (void*)19);
    ESPUI.padWithCenter("Pad with center", &padExample, ControlColor::Sunflower);
    ESPUI.pad("Pad without center", &padExample, ControlColor::Carrot);
    testSwitchId = ESPUI.switcher("Switch one", &switchExample, ControlColor::Alizarin, false);
    ESPUI.switcher("Switch two", &otherSwitchExample, ControlColor::None, true);
    ESPUI.slider("Slider one", &slider, ControlColor::Alizarin, 30);
    ESPUI.slider("Slider two", &slider, ControlColor::None, 100);
    ESPUI.text("Text Test:", &textCall, ControlColor::Alizarin, "a Text Field");
    ESPUI.number("Numbertest", &numberCall, ControlColor::Alizarin, 5, 0, 10);

    graphId = ESPUI.graph("Graph Test", ControlColor::Wetasphalt);

    /*
     * With the ThingFace adapter, .begin starts the device's channel: the ESPUI front is the device's UI in the
     * cloud, and the login is the portal's (no user nor password here, nothing listens on the device). The first boot
     * makes the device's key and prints the pairing code on the serial.
     */

    // Enable this option if you want sliders to be continuous (update during move) and not discrete (update on stop)
    // ESPUI.sliderContinuous = true;

    ESPUI.begin("ESPUI Control");
#endif
    Serial.printf("heapab: device_id %s\n", DevUI.deviceId());
}

void loop()
{
#if !MEDIDA_SO_SDK

    static long oldTime = 0;
    static bool testSwitchState = false;

    if (millis() - oldTime > 5000)
    {
        ESPUI.print(millisLabelId, String(millis()));

        ESPUI.addGraphPoint(graphId, random(1, 50));

        testSwitchState = !testSwitchState;
        ESPUI.updateSwitcher(testSwitchId, testSwitchState);

        oldTime = millis();
    }
#endif
}

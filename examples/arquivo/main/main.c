/* The "Arquivo" example (spec §13n; README.md): the board sends a file to the cloud with devui_file_send. The file is
 * made up here, the same bytes at every boot (byte i is a function of i), so an upload a restart or a power cut left
 * half way resumes: the cloud says which parts it already has, and only the others go. A real app reads its file from
 * an SD card or the flash in the same callback.
 *
 * One file when the board first comes online, and one at each press of the button. devui_file_send blocks until the
 * cloud has the file (or says why not), so it runs in a task of the app's, never in one of the SDK's callbacks. The
 * Wi-Fi is the app's (examples/comum/exemplo_wifi.c). The file shows in the device's page of the portal, tab
 * "Arquivos", and to the device's own UI through the lib's `s.files`. */

#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui.h"
#include "devui_file.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "exemplo_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "arquivo";

#define PAIRING_RETRY_MS 10000u

extern const char ca_pem[] asm("_binary_ca_pem_start");

static volatile bool online;
static bool pairing_asked;
static uint32_t pairing_tried_ms = 0u - PAIRING_RETRY_MS;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* The file's bytes from offset on: byte i is a mix of i, the same at every boot. A real app would fseek and fread. */
static int read_file(void *ctx, uint32_t offset, uint8_t *buf, size_t len)
{
    size_t k;
    (void)ctx;
    for (k = 0; k < len; k++) {
        uint32_t i = offset + (uint32_t)k;
        buf[k] = (uint8_t)((i * 2654435761u) >> 24);
    }
    return 0;
}

static void on_progress(void *ctx, uint32_t sent, uint32_t total)
{
    (void)ctx;
    ESP_LOGI(TAG, "%" PRIu32 " de %" PRIu32 " bytes na nuvem (%u%%), heap livre %" PRIu32, sent, total,
             (unsigned)((uint64_t)sent * 100u / total), esp_get_free_heap_size());
}

/* The bar that moves inside a part (SDK 1.16.0): the bytes handed to the storage, logged at each new 5 %. It goes
 * back to the part's start when a part goes again. */
static void on_sending(void *ctx, uint32_t sent, uint32_t total)
{
    static unsigned last = 101;
    unsigned pct = (unsigned)((uint64_t)sent * 100u / total);
    (void)ctx;
    if (pct / 5u != last / 5u) {
        last = pct;
        ESP_LOGI(TAG, "a caminho: %u%%", pct);
    }
}

static void send_file(void)
{
    const devui_file_send_t f = {
        .name = CONFIG_ARQUIVO_NOME,
        .size = CONFIG_ARQUIVO_BYTES,
        .read = read_file,
        .progress = on_progress,
        .sending = on_sending,
        /* 10 min with nothing going before giving up: the next call resumes from what the cloud has */
        .patience_s = 600,
    };
    devui_file_result_t r;
    uint32_t t0 = now_ms();
    devui_file_err_t e;
    ESP_LOGI(TAG, "enviando %s, %d bytes", CONFIG_ARQUIVO_NOME, CONFIG_ARQUIVO_BYTES);
    e = devui_file_send(&f, &r);
    switch (e) {
    case DEVUI_FILE_OK:
        ESP_LOGI(TAG, "na nuvem em %" PRIu32 " s%s: arquivo %s, guardado até %s", (now_ms() - t0) / 1000u,
                 r.resumed ? " (retomado)" : "", r.id, r.expires);
        break;
    case DEVUI_FILE_ERR_FORBIDDEN: ESP_LOGW(TAG, "a placa não tem dono: pareie e aperte o botão"); break;
    case DEVUI_FILE_ERR_QUOTA: ESP_LOGW(TAG, "a cota de arquivos do plano está cheia"); break;
    case DEVUI_FILE_ERR_LIMIT:
        ESP_LOGW(TAG, "o teto de envios do dia acabou: espere %" PRIu32 " s", r.retry_after_ms / 1000u);
        break;
    case DEVUI_FILE_ERR_OFFLINE:
    case DEVUI_FILE_ERR_NETWORK:
        ESP_LOGW(TAG, "%s (HTTP %d): aperte o botão para continuar de onde parou", devui_file_err_name(e), r.http_status);
        break;
    default: ESP_LOGW(TAG, "não foi: %s (a nuvem disse %u)", devui_file_err_name(e), (unsigned)r.cloud); break;
    }
}

static void on_event(const devui_event_t *ev, void *ctx)
{
    (void)ctx;
    switch (ev->type) {
    case DEVUI_EV_ONLINE: online = true; break;
    case DEVUI_EV_OFFLINE: online = false; break;
    case DEVUI_EV_UNPAIRED: pairing_asked = false; break;
    default: break;
    }
}

static bool button_pressed(void)
{
#if CONFIG_ARQUIVO_BUTTON_GPIO >= 0
    if (gpio_get_level((gpio_num_t)CONFIG_ARQUIVO_BUTTON_GPIO) != 0) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(30)); /* the bounce */
    if (gpio_get_level((gpio_num_t)CONFIG_ARQUIVO_BUTTON_GPIO) != 0) {
        return false;
    }
    while (gpio_get_level((gpio_num_t)CONFIG_ARQUIVO_BUTTON_GPIO) == 0) {
        vTaskDelay(pdMS_TO_TICKS(20)); /* one file per press: wait for the release */
    }
    return true;
#else
    return false;
#endif
}

static void app_task(void *arg)
{
    bool sent_once = false;
    (void)arg;
    for (;;) {
        /* online in the limbo: a pairing code once (the SDK refuses with an owner), as examples/ola */
        if (!pairing_asked && online && now_ms() - pairing_tried_ms >= PAIRING_RETRY_MS) {
            esp_err_t r;
            pairing_tried_ms = now_ms();
            r = devui_pair_begin();
            pairing_asked = r == ESP_OK || r == DEVUI_ERR_HAS_OWNER;
        }
        if ((online && !sent_once) || button_pressed()) {
            sent_once = true; /* once, when it first comes online: an upload cut by a restart resumes here */
            send_file();
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
#if CONFIG_ARQUIVO_BUTTON_GPIO >= 0
    {
        const gpio_config_t button = {.pin_bit_mask = 1ULL << CONFIG_ARQUIVO_BUTTON_GPIO,
                                      .mode = GPIO_MODE_INPUT,
                                      .pull_up_en = GPIO_PULLUP_ENABLE};
        ESP_ERROR_CHECK(gpio_config(&button));
    }
#endif
    /* 8 KB: devui_file_send keeps the request's JSON on the stack and runs the TLS of each part here */
    if (xTaskCreate(app_task, "app", 8192, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para a task do app");
        abort();
    }
    exemplo_wifi_start(); /* before devui_start: the key is born with the radio on (scope §6.12) */
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    cfg.fw_version = esp_app_get_description()->version;
    if (CONFIG_EXAMPLE_GATEWAY_HOST[0] != '\0') {
        cfg.host = CONFIG_EXAMPLE_GATEWAY_HOST, cfg.port = CONFIG_EXAMPLE_GATEWAY_PORT;
    }
    if (ca_pem[0] != '\0') {
        cfg.ca_pem = ca_pem;
    }
    if (CONFIG_EXAMPLE_PROJECT_KEY[0] != '\0') {
        cfg.project_key = CONFIG_EXAMPLE_PROJECT_KEY;
    }
    devui_on_event(on_event, NULL);
    esp_err_t r = devui_start(&cfg);
    ESP_LOGI(TAG, "devui_start: %s, device_id %s", esp_err_to_name(r), devui_device_id());
}

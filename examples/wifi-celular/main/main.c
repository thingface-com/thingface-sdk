/* The "Wi-Fi pelo celular" example (proposal 2026-12-17-wifi-pelo-celular of the hub; docs/wifi-pelo-celular.md).
 *
 * The SDK runs the Wi-Fi (devui_wifi): with no network stored, or with the stored one away for 2 minutes, the board
 * opens a network of its own and prints its Wi-Fi QR on the serial; a phone that reads it joins, opens the board's page
 * by itself, picks the home network from the list and gives the password. Online, the board asks for a pairing code
 * and prints its link as a QR too (devui_qr). A product with a screen draws the same QRs there instead (the matrix of
 * devui_qr_encode, or its own encoder with the texts the SDK gives).
 *
 * On the serial, three commands (a line each) stand for a product's buttons: "abrir" opens the board's network now
 * (devui_wifi_setup_open, also online), "fechar" closes it, "esquecer" forgets the stored network and opens it.
 *
 * No exemplo_wifi_start here: with devui_wifi the station's connection is the SDK's (decision D2 of the proposal).
 * The callbacks only copy and print: devui_wifi's runs in its task or in the esp_timer task, devui's in the SDK's task. */

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "devui.h"
#include "devui_bundle.h"
#include "devui_qr.h"
#include "devui_wifi.h"
#include "driver/uart.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

static const char *TAG = "wifi_celular";

#define QR_VERSION 6 /* a pairing link or a Wi-Fi QR fits in version 4; 6 leaves room */
#define PAIRING_RETRY_MS 10000u

extern const char ca_pem[] asm("_binary_ca_pem_start");

static atomic_bool want_pairing; /* online and with no owner known: ask for a code (in app_task) */

/* devui_qr_print's line: to the serial, as it is (the log would prefix each line) */
static void qr_line(const char *s, void *ctx)
{
    (void)ctx;
    printf("  %s\n", s);
}

static void on_setup(const devui_wifi_setup_event_t *ev, void *ctx)
{
    (void)ctx;
    switch (ev->kind) {
    case DEVUI_WIFI_SETUP_OPEN:
        /* a product with a screen shows this QR there; its text is ev->qr_text */
        printf("\nRede da placa: %s (senha na tela do produto ou no QR)\n", ev->ap_ssid);
        if (devui_qr_print(ev->qr_text, QR_VERSION, qr_line, NULL) <= 0) {
            ESP_LOGW(TAG, "o QR de Wi-Fi não coube");
        }
        printf("Aponte a câmera do celular para o QR acima: a página da placa abre sozinha.\n\n");
        break;
    case DEVUI_WIFI_SETUP_PHONE:
        ESP_LOGI(TAG, "celulares na rede da placa: %d", ev->phones);
        break;
    case DEVUI_WIFI_SETUP_TRYING:
        ESP_LOGI(TAG, "testando a rede %s", ev->ssid);
        break;
    case DEVUI_WIFI_SETUP_WRONG_PASSWORD:
        ESP_LOGW(TAG, "a rede %s recusou a senha", ev->ssid);
        break;
    case DEVUI_WIFI_SETUP_NO_ANSWER:
        ESP_LOGW(TAG, "a rede %s não respondeu", ev->ssid);
        break;
    case DEVUI_WIFI_SETUP_CONNECTED:
        ESP_LOGI(TAG, "na rede %s: conectando ao ThingFace", ev->ssid);
        break;
    case DEVUI_WIFI_SETUP_NO_INTERNET:
        ESP_LOGW(TAG, "na rede %s, mas sem internet", ev->ssid);
        break;
    case DEVUI_WIFI_SETUP_JOINED:
        ESP_LOGI(TAG, "na rede %s e na nuvem", ev->ssid);
        break;
    case DEVUI_WIFI_SETUP_CLOSED:
        ESP_LOGI(TAG, "rede da placa fechada");
        break;
    default: /* a newer SDK may add events (CONNECTED came in 1.20.0) */
        break;
    }
}

static void on_event(const devui_event_t *ev, void *ctx)
{
    (void)ctx;
    devui_wifi_setup_on_event(ev); /* the cloud's answer turns the page into "Pronto"; the link goes to it */
    switch (ev->type) {
    case DEVUI_EV_ONLINE:
        atomic_store(&want_pairing, true);
        break;
    case DEVUI_EV_PAIR_CODE:
        if (ev->pair_url != NULL) {
            printf("\nPareamento: %s\n", ev->pair_url);
            devui_qr_print(ev->pair_url, QR_VERSION, qr_line, NULL);
            printf("\n");
        }
        break;
    case DEVUI_EV_SESSION_OPEN: {
        /* the page of the example shows the network the board is on */
        wifi_ap_record_t ap;
        char json[80];
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            snprintf(json, sizeof json, "{\"rede\":\"%.32s\"}", (const char *)ap.ssid);
            devui_send(ev->session, json, strlen(json), DEVUI_TEXT | DEVUI_STATE);
        }
        break;
    }
    default:
        break;
    }
}

#if CONFIG_ESP_CONSOLE_UART
/* the serial's commands, standing for the product's buttons */
static void console_task(void *arg)
{
    (void)arg;
    const uart_port_t port = (uart_port_t)CONFIG_ESP_CONSOLE_UART_NUM;
    if (!uart_is_driver_installed(port)) {
        uart_driver_install(port, 256, 0, 0, NULL, 0);
    }
    char line[24];
    size_t n = 0;
    for (;;) {
        uint8_t c;
        if (uart_read_bytes(port, &c, 1, portMAX_DELAY) != 1) {
            continue;
        }
        if (c != '\r' && c != '\n') {
            if (n < sizeof line - 1) {
                line[n++] = (char)c;
            }
            continue;
        }
        line[n] = 0;
        n = 0;
        esp_err_t r = ESP_OK;
        if (strcmp(line, "abrir") == 0) {
            r = devui_wifi_setup_open();
        } else if (strcmp(line, "fechar") == 0) {
            r = devui_wifi_setup_close();
        } else if (strcmp(line, "esquecer") == 0) {
            r = devui_wifi_setup_forget();
        } else if (line[0] != 0) {
            ESP_LOGW(TAG, "comando desconhecido: abrir, fechar ou esquecer");
            continue;
        } else {
            continue;
        }
        ESP_LOGI(TAG, "%s: %s", line, esp_err_to_name(r));
    }
}
#endif

/* the app's task: the pairing code, asked outside the SDK's callbacks; and every 5 s the heap, for the cost of the
 * board's network (open, a phone on the page, the test, the TLS of the cloud), read on the serial */
static void app_task(void *arg)
{
    (void)arg;
    for (unsigned tick = 1;; tick++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (tick % 5 == 0) {
            ESP_LOGI(TAG, "heap livre %u, mínimo desde o boot %u, maior bloco %u, rede da placa %s",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                     devui_wifi_setup_is_open() ? "aberta" : "fechada");
        }
        if (atomic_load(&want_pairing) && devui_status() == DEVUI_STATUS_ONLINE) {
            esp_err_t r = devui_pair_begin();
            if (r == ESP_OK || r == DEVUI_ERR_HAS_OWNER) {
                atomic_store(&want_pairing, false);
                if (r == DEVUI_ERR_HAS_OWNER) {
                    ESP_LOGI(TAG, "pareamento: a placa já tem dono");
                }
            } else {
                ESP_LOGW(TAG, "devui_pair_begin: %s", esp_err_to_name(r));
                vTaskDelay(pdMS_TO_TICKS(PAIRING_RETRY_MS));
            }
        }
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wc));

    /* before devui_start: the key is born with the radio on (scope §6.12); devui_wifi starts it */
    devui_wifi_setup_config_t w = DEVUI_WIFI_SETUP_DEFAULT("Wi-Fi pelo celular", "ThingFace", on_setup, NULL);
    ESP_ERROR_CHECK(devui_wifi_setup_start(&w));

#if CONFIG_ESP_CONSOLE_UART
    if (xTaskCreate(console_task, "console", 3072, NULL, 3, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para a task da serial");
        abort();
    }
#endif
    if (xTaskCreate(app_task, "app", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para a task do app");
        abort();
    }
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    cfg.bundle = devui_bundle, cfg.bundle_size = devui_bundle_size;
    cfg.manifest = devui_manifest, cfg.manifest_size = devui_manifest_size;
    cfg.fw_version = esp_app_get_description()->version;
    if (CONFIG_EXAMPLE_GATEWAY_HOST[0] != '\0') {
        cfg.host = CONFIG_EXAMPLE_GATEWAY_HOST, cfg.port = CONFIG_EXAMPLE_GATEWAY_PORT;
    }
    if (ca_pem[0] != '\0') {
        cfg.ca_pem = ca_pem;
    }
    devui_on_event(on_event, NULL);
    esp_err_t r = devui_start(&cfg);
    ESP_LOGI(TAG, "devui_start: %s, device_id %s", esp_err_to_name(r), devui_device_id());
}

/* The "Contrato binário" example (P95; README.md): a thermostat with a simulated room and two relays. Its state goes to the
 * open pages and to the history in the cloud by the contract of contract/climate.v1.json: the app fills a struct and calls
 * devui_publish five times a second, and the SDK sends by itself what changed, when it is the time, and keeps the samples
 * until the cloud has them, with the network down too. No JSON, no history code, no timer here.
 *
 * The page's one request is the setpoints, "20.0;25.0". The callback only copies and queues; the app's task owns the
 * thermostat, answers, and reads the serial, whose commands change the simulation. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui.h"
#include "devui_bundle.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "exemplo_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "thermostat.h"
#if CONFIG_CONTRATO_PUBLICAR
#include "climate_contract.h"
#endif

static const char *TAG = "contrato";

#define TURN_MS 200u
#define PAIRING_RETRY_MS 10000u

extern const char ca_pem[] asm("_binary_ca_pem_start");

/* A page's request, copied out of the callback: what devui_reply needs, and the text. */
typedef struct {
    devui_msg_t m; /* data NULL */
    char text[24];
} request_t;

static QueueHandle_t requests;
static thermostat_t th;   /* the app's task's */
static bool stopped;      /* "parar": the app no longer publishes, as one that hung */

/* The SDK's task: copy, queue, return. */
static void on_msg(const devui_msg_t *m, void *ctx)
{
    request_t r = {.m = *m};
    (void)ctx;
    if ((m->flags & DEVUI_REQUEST) == 0) {
        return;
    }
    if (m->len < sizeof r.text) { /* a longer one goes empty, and is refused */
        memcpy(r.text, m->data, m->len);
    }
    r.m.data = NULL;
    (void)xQueueSend(requests, &r, 0); /* full: the page's request times out */
}

static void answer(const request_t *r)
{
    float heat, cool;
    const bool ok = sscanf(r->text, "%f;%f", &heat, &cool) == 2 && thermostat_setpoints(&th, heat, cool);
    const char *text = ok ? "ok" : "de 5 a 35, com 1 grau entre os dois";
    (void)devui_reply(&r->m, text, strlen(text));
}

#if CONFIG_CONTRATO_PUBLICAR
static uint16_t seconds(uint32_t ms)
{
    return (uint16_t)((ms + 999u) / 1000u);
}

static void publish(void)
{
    wifi_ap_record_t ap;
    ClimateState s = {
        .temperature = th.failed ? NAN : th.room, /* null in the page and in the history */
        .heat = {.setpoint = th.heat.setpoint, .relay = th.heat.on, .wait_s = seconds(th.heat.rest_ms)},
        .cool = {.setpoint = th.cool.setpoint, .relay = th.cool.on, .wait_s = seconds(th.cool.rest_ms)},
        .uptime_s = (uint32_t)(esp_timer_get_time() / 1000000),
    };
    s.wifi_rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
    esp_err_t r = devui_publish(&climate_contract, &s);
    if (r != ESP_OK) {
        ESP_LOGE(TAG, "devui_publish: %s", esp_err_to_name(r));
    }
}
#else
static void publish(void)
{
}
#endif

static void status(void)
{
    ESP_LOGI(TAG, "%.2f C%s, fora %.1f C; aquece %s (alvo %.1f), resfria %s (alvo %.1f); hora da nuvem %lld ms", (double)th.room,
             th.failed ? " (sensor em falha)" : "", (double)th.outside, th.heat.on ? "ligado" : "desligado",
             (double)th.heat.setpoint, th.cool.on ? "ligado" : "desligado", (double)th.cool.setpoint,
             (long long)devui_time_ms());
#if CONFIG_CONTRATO_PUBLICAR
    static const char *const names[] = {"sem conexão", "a nuvem não recebe amostras agora", "ligado"};
    devui_history_status_t h;
    if (devui_history_status(&h) == ESP_OK) {
        ESP_LOGI(TAG, "histórico %s: %lu amostras sem resposta (%lu por enviar), %lu B da memória, %lu perdidas, %lu recusadas",
                 names[h.state], (unsigned long)(h.next - h.first), (unsigned long)(h.next - h.unsent), (unsigned long)h.used,
                 (unsigned long)h.dropped, (unsigned long)h.refused);
    }
#endif
    ESP_LOGI(TAG, "memória: %u B livres, mínimo %u B", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

static void command(const char *line)
{
    float a, b;
    if (sscanf(line, "temp %f", &a) == 1) {
        th.room = a, th.fixed = true, th.failed = false;
    } else if (strcmp(line, "temp auto") == 0) {
        th.fixed = th.failed = false;
    } else if (strcmp(line, "temp falha") == 0) {
        th.failed = true;
    } else if (sscanf(line, "fora %f", &a) == 1) {
        th.outside = a;
    } else if (sscanf(line, "alvo %f %f", &a, &b) == 2) {
        if (!thermostat_setpoints(&th, a, b)) {
            ESP_LOGW(TAG, "alvo recusado: de 5 a 35, com 1 grau entre os dois");
        }
    } else if (sscanf(line, "rapido %f", &a) == 1 && a >= 1.0f && a <= 60.0f) {
        th.speed = a;
    } else if (strcmp(line, "parar") == 0 || strcmp(line, "seguir") == 0) {
        stopped = line[0] == 'p';
    } else if (strcmp(line, "reiniciar") == 0) {
        /* a restart of the app's own: the samples go first (devui_ota's restart does it by itself) */
        ESP_LOGI(TAG, "devui_history_flush: %s", esp_err_to_name(devui_history_flush(5000)));
        esp_restart();
    } else if (strcmp(line, "estado") != 0) {
        ESP_LOGW(TAG, "comandos: temp <C>|auto|falha, fora <C>, alvo <aquece> <resfria>, rapido <1 a 60>, parar, seguir, "
                      "estado, reiniciar");
        return;
    }
    status();
}

/* The serial, a line at a time, without waiting: the console's stdin gives EOF when nothing came. */
static void serial(void)
{
    static char line[40];
    static size_t n;
    int c;
    while ((c = getchar()) != EOF) {
        if (c == '\r' || c == '\n') {
            line[n] = '\0';
            if (n > 0) {
                command(line);
            }
            n = 0;
        } else if (n < sizeof line - 1u) {
            line[n++] = (char)c;
        }
    }
    clearerr(stdin);
}

/* Online in the limbo: a pairing code once (the SDK refuses with an owner), as examples/ola */
static void pairing(void)
{
    static bool asked;
    static int64_t tried_ms = -(int64_t)PAIRING_RETRY_MS;
    const int64_t now = esp_timer_get_time() / 1000;
    if (!asked && devui_status() == DEVUI_STATUS_ONLINE && now - tried_ms >= PAIRING_RETRY_MS) {
        esp_err_t r = devui_pair_begin();
        tried_ms = now;
        asked = r == ESP_OK || r == DEVUI_ERR_HAS_OWNER;
    }
}

static void app_task(void *arg)
{
    TickType_t turn = xTaskGetTickCount();
    request_t r;
    (void)arg;
    for (;;) {
        while (xQueueReceive(requests, &r, 0) == pdTRUE) {
            answer(&r);
        }
        serial();
        thermostat_step(&th, TURN_MS);
        if (!stopped) {
            publish(); /* as often as it likes: the SDK decides what goes, and when */
        }
        pairing();
        vTaskDelayUntil(&turn, pdMS_TO_TICKS(TURN_MS));
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    requests = xQueueCreate(4, sizeof(request_t));
    thermostat_init(&th, CONFIG_CONTRATO_DESCANSO_S * 1000u);
    exemplo_wifi_start(); /* before devui_start: the key is born with the radio on (scope §6.12) */
    publish();            /* before devui_start: the first connection already announces the contract */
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
    if (CONFIG_EXAMPLE_PROJECT_KEY[0] != '\0') {
        cfg.project_key = CONFIG_EXAMPLE_PROJECT_KEY;
    }
    devui_on_message(on_msg, NULL);
    esp_err_t r = devui_start(&cfg);
    ESP_LOGI(TAG, "devui_start: %s, device_id %s", esp_err_to_name(r), devui_device_id());
#if CONFIG_DEVUI_LOCAL
    /* the same page and the same live screen on the LAN, with no cloud too (examples/led has the details) */
    char password[DEVUI_LOCAL_SECRET_SIZE];
    if (devui_local() == ESP_OK && devui_local_secret(password, sizeof password) == ESP_OK) {
        ESP_LOGI(TAG, "modo local: http://<IP da placa>/, senha %s", password);
    }
#endif
    if (requests == NULL || xTaskCreate(app_task, "app", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para a fila ou a task do app");
        abort();
    }
}

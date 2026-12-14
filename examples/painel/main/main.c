/* The "Painel ao vivo" example (F2 T12.1, scope §12.4): the board's readings on a page, live (the free heap and its
 * minimum, the Wi-Fi's RSSI, the chip's temperature where it has a sensor, the uptime), one sample every periodo_ms.
 *
 *   - Each sample goes to the open tabs marked as state (D20), with the settings (periodo_ms, ao_vivo) and the count
 *     of samples that could not go: the latest wins. A sample the SDK refuses (its queue full, the plan's quota) is not
 *     queued again; it is counted, and the next one carries the news. Paused, there is no next one: the latest state
 *     goes again after DEVUI_EV_TX_READY, or a second later.
 *   - A tab that opens, or comes back after a reconnection, gets the last AM_HISTORY samples at once, so its chart
 *     starts full and it never shows an old reading as current: the page measures the age of the last sample by its
 *     own clock and calls it old after three periods without one (as examples/estado-da-placa). A history the SDK
 *     refuses goes again, to that tab, after DEVUI_EV_TX_READY or a second later.
 *   - The page pauses and resumes the samples with an absolute {"ao_vivo":false} (send with ack: 'device'), and sets
 *     the period with a request ({"periodo_ms":2000}), answered once applied.
 *
 * As in examples/ola, the callbacks only copy and queue (the open tabs are counted there, with atomics, never
 * blocking); the app's task samples, sends and applies. */

#include <stdatomic.h>
#include <stddef.h>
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
#include "amostras.h"
#include "json_campos.h"
#include "nvs_flash.h"
#include "soc/soc_caps.h"
#if SOC_TEMP_SENSOR_SUPPORTED
#include "driver/temperature_sensor.h"
#endif

static const char *TAG = "painel";

#define MSG_CAP 128           /* the page's messages are tiny; a bigger one is refused */
#define MSG_MAX_AGE_MS 10000u /* the lib's TIMEOUT: a request older than this in the queue is dropped */
#define QUEUE_LEN 8
#define PAIRING_RETRY_MS 10000u /* devui_pair_begin refused (no entropy yet, a timeout) */
#define URL_CAP 160
#define PERIODO_MIN_MS 500    /* the page's choices too (web/index.html): two samples a second at most */
#define PERIODO_MAX_MS 10000
#define RETRY_MS 1000u        /* a refused history or state again: after TX_READY, or this much later (the quota) */

extern const char ca_pem[] asm("_binary_ca_pem_start");

typedef struct {
    bool is_msg;
    uint8_t ev;
    uint8_t flags;
    uint8_t result;
    uint16_t session;
    uint16_t close_code;
    uint16_t ttl_s;
    uint16_t len;
    uint32_t id;
    uint32_t conn;
    uint32_t gen;
    uint32_t at_ms;
    char code[9];
    char url[URL_CAP];
    uint8_t data[MSG_CAP];
} item_t;

static QueueHandle_t queue;
static atomic_uint dropped;
static atomic_uint gen;
static atomic_int tabs; /* open tabs: +1 SESSION_OPEN, -1 SESSION_CLOSE, 0 at OFFLINE (the callback's) */

/* The app's task alone. */
static am_history_t hist;
static am_settings_t settings = {.periodo_ms = 1000, .ao_vivo = true}; /* perdidas: samples the SDK refused */
static am_pending_t waiting;  /* the tabs whose history the SDK refused */
static bool state_pending;    /* the last state did not go, and no sample will carry it (paused) */
static uint32_t retried_ms;
static bool pairing_asked;
/* when devui_pair_begin was last tried: the first try at once (unsigned arithmetic wraps) */
static uint32_t pairing_tried_ms = 0u - PAIRING_RETRY_MS;
static char json[AM_STATE_CAP]; /* the widest history fits (tests/test_amostras.c) */
#if SOC_TEMP_SENSOR_SUPPORTED
static temperature_sensor_handle_t tsens;
#endif

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void post(const item_t *it)
{
    if (xQueueSend(queue, it, 0) != pdTRUE) {
        atomic_fetch_add(&dropped, 1u);
    }
}

static void on_msg(const devui_msg_t *m, void *ctx)
{
    (void)ctx;
    static item_t it; /* the SDK's task only: off its stack */
    memset(&it, 0, offsetof(item_t, data));
    it.is_msg = true, it.flags = m->flags, it.session = m->session, it.id = m->id, it.conn = m->conn;
    it.gen = atomic_load(&gen), it.at_ms = now_ms();
    if (m->len <= sizeof it.data) {
        memcpy(it.data, m->data, m->len);
        it.len = (uint16_t)m->len;
    } else {
        it.len = MSG_CAP + 1u;
    }
    post(&it);
}

static void on_event(const devui_event_t *ev, void *ctx)
{
    (void)ctx;
    static item_t it;
    memset(&it, 0, offsetof(item_t, data));
    it.ev = (uint8_t)ev->type, it.session = ev->session, it.result = ev->result, it.close_code = ev->close_code;
    it.ttl_s = ev->pair_ttl_s, it.at_ms = now_ms();
    if (ev->type == DEVUI_EV_OFFLINE) {
        atomic_fetch_add(&gen, 1u);
        atomic_store(&tabs, 0); /* the tabs that stay come back as SESSION_OPEN, reopened */
    } else if (ev->type == DEVUI_EV_SESSION_OPEN) {
        atomic_fetch_add(&tabs, 1);
    } else if (ev->type == DEVUI_EV_SESSION_CLOSE) {
        if (atomic_fetch_sub(&tabs, 1) <= 0) {
            atomic_store(&tabs, 0);
        }
    } else if (ev->type == DEVUI_EV_PAIR_CODE) {
        if (ev->pair_code != NULL) {
            memcpy(it.code, ev->pair_code, 8);
        }
        if (ev->pair_url != NULL) {
            strlcpy(it.url, ev->pair_url, sizeof it.url);
        }
    }
    post(&it);
}

static void take_sample(void)
{
    am_sample_t s = {.uptime_s = (uint32_t)(esp_timer_get_time() / 1000000),
                     .heap = (uint32_t)esp_get_free_heap_size(),
                     .heap_min = (uint32_t)esp_get_minimum_free_heap_size(),
                     .rssi = AM_NO_READING,
                     .temp_dc = AM_NO_READING};
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        s.rssi = ap.rssi;
    }
#if SOC_TEMP_SENSOR_SUPPORTED
    float c;
    if (tsens != NULL && temperature_sensor_get_celsius(tsens, &c) == ESP_OK) {
        s.temp_dc = (int16_t)(c * 10.0f + (c < 0 ? -0.5f : 0.5f));
    }
#endif
    am_add(&hist, s);
}

static bool refused(esp_err_t r)
{
    return r == ESP_ERR_NO_MEM || r == DEVUI_ERR_OVER_QUOTA;
}

/* The last sample to every open tab. A refusal of the SDK is counted, never queued again: the next one carries it;
 * paused, the same state goes again later (retry). */
static void send_sample(void)
{
    int n = am_state_json(&hist, &settings, false, json, sizeof json);
    esp_err_t r = n < 0 ? ESP_ERR_INVALID_SIZE : devui_send(DEVUI_ALL, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE);
    state_pending = refused(r);
    if (refused(r)) {
        settings.perdidas++;
    } else if (r != ESP_OK && r != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "devui_send: %s", esp_err_to_name(r));
    }
}

/* The history to a tab that just opened. Refused, it goes again to that tab after TX_READY, or a second later. */
static void send_history(uint16_t session)
{
    int n = am_state_json(&hist, &settings, true, json, sizeof json);
    esp_err_t r = n < 0 ? ESP_ERR_INVALID_SIZE : devui_send(session, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE);
    if (refused(r)) {
        if (!am_pending_add(&waiting, session)) {
            ESP_LOGW(TAG, "histórico para a sessão %u recusado, e a lista de espera cheia", (unsigned)session);
        }
        return;
    }
    am_pending_remove(&waiting, session);
    if (r != ESP_OK && r != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "histórico para a sessão %u: %s", (unsigned)session, esp_err_to_name(r));
    }
}

/* What the SDK refused, again: after DEVUI_EV_TX_READY, or RETRY_MS later. */
static void retry(void)
{
    const am_pending_t snap = waiting; /* send_history takes out of the list the ones that went */
    retried_ms = now_ms();
    for (unsigned i = 0; i < snap.n; i++) {
        unsigned before = waiting.n;
        send_history(snap.session[i]);
        if (waiting.n == before) { /* refused again: the SDK's queue is still full, the rest waits too */
            break;
        }
    }
    if (state_pending && !settings.ao_vivo) {
        send_sample();
    }
}

static void answer(const item_t *it, const char *text)
{
    const devui_msg_t req = {.session = it->session, .id = it->id, .flags = it->flags, .conn = it->conn};
    esp_err_t r = devui_reply(&req, text, strlen(text));
    if (r == DEVUI_ERR_STALE_REQUEST) {
        ESP_LOGW(TAG, "resposta descartada: a conexão do pedido já caiu");
    } else if (r != ESP_OK) {
        ESP_LOGW(TAG, "devui_reply: %s", esp_err_to_name(r));
    }
}

static void on_message(const item_t *it)
{
    char b[96];
    bool request = (it->flags & DEVUI_REQUEST) != 0, v = false, changed = false;
    long p = 0;
    if (request && (it->gen != atomic_load(&gen) || now_ms() - it->at_ms > MSG_MAX_AGE_MS)) {
        ESP_LOGW(TAG, "pedido da sessão %u descartado: a página já desistiu dele", (unsigned)it->session);
        return;
    }
    if (it->len > MSG_CAP || jc_check(it->data, it->len) != 0) {
        if (request) {
            answer(it, "{\"ok\":false,\"erro\":\"mensagem inválida\"}");
        }
        return;
    }
    int rp = jc_int(it->data, it->len, "periodo_ms", &p);
    int rv = jc_bool(it->data, it->len, "ao_vivo", &v);
    if (rp == JC_BAD || (rp == 0 && (p < PERIODO_MIN_MS || p > PERIODO_MAX_MS)) || rv == JC_BAD) {
        snprintf(b, sizeof b, "{\"ok\":false,\"erro\":\"periodo_ms de %d a %d; ao_vivo true ou false\"}",
                 PERIODO_MIN_MS, PERIODO_MAX_MS);
        if (request) {
            answer(it, b);
        }
        return;
    }
    if (rp == 0 && (uint32_t)p != settings.periodo_ms) {
        settings.periodo_ms = (uint32_t)p, changed = true;
    }
    if (rv == 0 && v != settings.ao_vivo) {
        settings.ao_vivo = v, changed = true;
    }
    if (changed) {
        ESP_LOGI(TAG, "período %lu ms, %s", (unsigned long)settings.periodo_ms, settings.ao_vivo ? "ao vivo" : "pausado");
    }
    if (request) {
        snprintf(b, sizeof b, "{\"ok\":true,\"periodo_ms\":%lu,\"ao_vivo\":%s}", (unsigned long)settings.periodo_ms,
                 settings.ao_vivo ? "true" : "false");
        answer(it, b);
    }
    if (changed) { /* every tab sees the new settings at once, with the last sample */
        send_sample();
    }
}

static void on_event_item(const item_t *it)
{
    switch ((devui_event_type_t)it->ev) {
    case DEVUI_EV_ONLINE:
        ESP_LOGI(TAG, "online");
        break;
    case DEVUI_EV_OFFLINE: /* the tabs that stay come back as SESSION_OPEN, and get the history then */
        waiting.n = 0, state_pending = false;
        ESP_LOGW(TAG, "offline (motivo %u, código %u)", (unsigned)it->result, (unsigned)it->close_code);
        break;
    case DEVUI_EV_SESSION_OPEN:
        send_history(it->session);
        break;
    case DEVUI_EV_SESSION_CLOSE:
        am_pending_remove(&waiting, it->session);
        break;
    case DEVUI_EV_TX_READY: /* the SDK's queue has room again */
        retry();
        break;
    case DEVUI_EV_PAIR_CODE: /* the code itself the SDK logs: "devui: pair code XXXX-XXXX ttl=NNN" (F2 T12.9e) */
        pairing_asked = true;
        if (it->url[0] != '\0') {
            ESP_LOGI(TAG, "ou abra %s", it->url);
        }
        break;
    case DEVUI_EV_PAIR_BUTTON:
        ESP_LOGI(TAG, "pareamento pelo botão: o portal pede os apertos por %u s", (unsigned)it->ttl_s);
        break;
    case DEVUI_EV_PAIRED:
        ESP_LOGI(TAG, "pareada: a placa tem dono");
        break;
    case DEVUI_EV_UNPAIRED:
        pairing_asked = false;
        ESP_LOGI(TAG, "sem dono");
        break;
    case DEVUI_EV_BUNDLE_REJECTED:
        ESP_LOGE(TAG, "a nuvem recusou a UI embutida (motivo %u)", (unsigned)it->result);
        break;
    case DEVUI_EV_DUPLICATE:
        ESP_LOGE(TAG, "outra placa com esta identidade tomou a conexão (4409)");
        break;
    case DEVUI_EV_UPDATE_ADVISED:
        ESP_LOGW(TAG, "a nuvem pede atualizar o firmware");
        break;
    default:
        break;
    }
}

static void app_task(void *arg)
{
    (void)arg;
    item_t *it = malloc(sizeof *it);
    unsigned seen = 0;
    TickType_t next = xTaskGetTickCount();
    if (it == NULL) {
        ESP_LOGE(TAG, "sem memória para a task do app");
        abort();
    }
    for (;;) {
        TickType_t now = xTaskGetTickCount();
        TickType_t wait = (int32_t)(next - now) > 0 ? next - now : 0;
        if ((waiting.n > 0 || state_pending) && wait > pdMS_TO_TICKS(RETRY_MS)) {
            wait = pdMS_TO_TICKS(RETRY_MS); /* a long period does not hold back the retry */
        }
        if (xQueueReceive(queue, it, wait) == pdTRUE) {
            if (it->is_msg) {
                on_message(it);
            } else {
                on_event_item(it);
            }
        }
        if ((int32_t)(xTaskGetTickCount() - next) >= 0) { /* the period runs on time, items or not */
            next = xTaskGetTickCount() + pdMS_TO_TICKS(settings.periodo_ms);
            take_sample(); /* always: a tab that opens gets a full history */
            if (settings.ao_vivo && atomic_load(&tabs) > 0 && devui_status() == DEVUI_STATUS_ONLINE) {
                send_sample();
            }
        }
        if ((waiting.n > 0 || state_pending) && devui_status() == DEVUI_STATUS_ONLINE &&
            now_ms() - retried_ms >= RETRY_MS) { /* the quota sends no TX_READY */
            retry();
        }
        if (!pairing_asked && devui_status() == DEVUI_STATUS_ONLINE &&
            now_ms() - pairing_tried_ms >= PAIRING_RETRY_MS) { /* a refusal is tried again, not every second */
            pairing_tried_ms = now_ms();
            esp_err_t r = devui_pair_begin();
            pairing_asked = r == ESP_OK || r == DEVUI_ERR_HAS_OWNER;
            if (r == DEVUI_ERR_HAS_OWNER) {
                ESP_LOGI(TAG, "pareamento: a placa já tem dono");
            } else if (r != ESP_OK) {
                ESP_LOGW(TAG, "devui_pair_begin: %s", esp_err_to_name(r));
            }
        }
        if (atomic_load(&dropped) != seen) {
            seen = atomic_load(&dropped);
            ESP_LOGW(TAG, "%u itens descartados com a fila cheia até agora", seen);
        }
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
#if SOC_TEMP_SENSOR_SUPPORTED
    temperature_sensor_config_t tc = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&tc, &tsens) != ESP_OK || temperature_sensor_enable(tsens) != ESP_OK) {
        ESP_LOGW(TAG, "sensor de temperatura indisponível: a página mostra \"-\"");
        tsens = NULL;
    }
#else
    ESP_LOGI(TAG, "este chip não tem sensor de temperatura: a página mostra \"-\"");
#endif
    queue = xQueueCreate(QUEUE_LEN, sizeof(item_t));
    if (queue == NULL || xTaskCreate(app_task, "app", 6144, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para a fila ou a task do app");
        abort();
    }
    exemplo_wifi_start(); /* before devui_start: the key is born with the radio on (scope §6.12) */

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
    devui_on_event(on_event, NULL);
    esp_err_t r = devui_start(&cfg);
    ESP_LOGI(TAG, "devui_start: %s, device_id %s", esp_err_to_name(r), devui_device_id());
}

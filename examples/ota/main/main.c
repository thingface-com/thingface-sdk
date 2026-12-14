/* The OTA example (P87, T39.5): the SDK's remote firmware update (devui_ota) in an app, with its three hooks. The cloud
 * offers a release over the SDK's connection; the board downloads it from the storage by HTTPS, checks the signature
 * of the product's firmware key before the first byte written, writes the inactive slot, checks it again and promotes
 * it. After the restart the new image confirms itself (connected, 60 s, the app's is_healthy) or goes back to the one
 * before (README.md, docs/ota.md).
 *
 * The app stands for a product that must not be interrupted at any moment (a sale, a dose, a print): the page turns
 * "ocupado" (busy) on and off, and the hooks follow it:
 *
 *   on_offer    busy: defer the offer (DEVUI_OTA_DEFER, the cloud offers it again a minute later); free: accept.
 *   on_ready    busy: restart later (DEVUI_OTA_RESTART_LATER), and the app's task restarts when the page frees it
 *               (devui_ota_restart_now); free: restart now.
 *   is_healthy  the new image keeps itself only if the app's own task is alive (its heartbeat of the last 5 s).
 *
 * The hooks run in the SDK's task: they only read atomics, never block. The firmware key comes from the sdkconfig
 * (CONFIG_DEVUI_OTA_KEY_1, the portal's "Public key (hex)"); without one the example runs without OTA. */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui.h"
#include "devui_bundle.h"
#include "devui_ota.h"
#include "devui_improv.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "exemplo_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "json_campos.h"
#include "nvs_flash.h"

static const char *TAG = "ota";

#define MSG_CAP 128          /* the biggest message the example takes; a bigger one is refused */
#define QUEUE_LEN 8
#define DEFER_MS 60000u      /* busy: the cloud offers the release again after a minute */
#define HEARTBEAT_MS 5000u   /* is_healthy: the app's task ran in the last 5 s */
#define PAIRING_RETRY_MS 10000u

extern const char ca_pem[] asm("_binary_ca_pem_start");

typedef struct {
    bool is_msg;
    uint8_t ev;       /* event: devui_event_type_t */
    uint8_t flags;    /* message: DEVUI_TEXT, DEVUI_ACK_REQ, DEVUI_REQUEST */
    uint16_t session;
    uint16_t len;     /* message: its bytes in data, or MSG_CAP + 1 when it did not fit */
    uint32_t id;      /* message: devui_reply needs session, id, flags and conn */
    uint32_t conn;
    uint8_t data[MSG_CAP];
} item_t;

static QueueHandle_t queue;
static bool ota_on;                 /* devui_ota_begin took the key */
static atomic_bool busy;            /* the page's "ocupado"; read by on_offer and on_ready in the SDK's task */
static atomic_bool restart_owed;    /* on_ready said later: the app restarts when it is free */
static atomic_uint_least32_t beat;  /* the app's task's last turn, in ms: is_healthy */
static bool pairing_asked;
static uint32_t pairing_tried_ms = 0u - PAIRING_RETRY_MS;
static char json[256];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* --- the OTA's hooks, in the SDK's task ------------------------------------------------------------------------- */

static int on_offer(void *ctx, const devui_fw_offer_t *offer, uint32_t *retry_after_ms)
{
    (void)ctx;
    if (atomic_load(&busy)) {
        *retry_after_ms = DEFER_MS;
        ESP_LOGI(TAG, "oferta da versão %s (release %u) adiada: ocupado", offer->version, (unsigned)offer->release);
        return DEVUI_OTA_DEFER;
    }
    ESP_LOGI(TAG, "oferta da versão %s (release %u, %u B) aceita", offer->version, (unsigned)offer->release,
             (unsigned)offer->size);
    return DEVUI_OTA_ACCEPT;
}

static int on_ready(void *ctx, uint32_t release)
{
    (void)ctx;
    if (atomic_load(&busy)) {
        atomic_store(&restart_owed, true);
        ESP_LOGI(TAG, "release %u conferida e promovida; o reinício espera o fim do trabalho", (unsigned)release);
        return DEVUI_OTA_RESTART_LATER;
    }
    ESP_LOGI(TAG, "release %u conferida e promovida; reiniciando", (unsigned)release);
    return DEVUI_OTA_RESTART_NOW;
}

static bool is_healthy(void *ctx)
{
    (void)ctx;
    bool ok = now_ms() - atomic_load(&beat) < HEARTBEAT_MS;
    ESP_LOGI(TAG, "a imagem nova está %s", ok ? "saudável: fica" : "sem a task do app: volta à anterior");
    return ok;
}

/* --- the SDK's callbacks: copy, queue, return ------------------------------------------------------------------- */

static void post(const item_t *it)
{
    (void)xQueueSend(queue, it, 0); /* full: a request lost ends in the page's TIMEOUT, never in a false "done" */
}

static void on_msg(const devui_msg_t *m, void *ctx)
{
    static item_t it; /* the SDK's task only: off its stack */
    (void)ctx;
    memset(&it, 0, offsetof(item_t, data));
    it.is_msg = true, it.flags = m->flags, it.session = m->session, it.id = m->id, it.conn = m->conn;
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
    static item_t it;
    (void)ctx;
    devui_improv_on_event(ev); /* the pairing code and its link go to Improv */
    memset(&it, 0, offsetof(item_t, data));
    it.ev = (uint8_t)ev->type, it.session = ev->session;
    post(&it);
}

/* --- the app's task --------------------------------------------------------------------------------------------- */

static const char *phase_name(devui_ota_phase_t p)
{
    switch (p) {
    case DEVUI_OTA_DOWNLOADING: return "baixando";
    case DEVUI_OTA_PROMOTED: return "pronta";
    case DEVUI_OTA_CONFIRMING: return "confirmando";
    default: return "ociosa";
    }
}

/* The whole state as JSON (absolute, D20): what runs, where the update is, and the page's switch. */
static int state_json(bool reply_ok)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    int n = snprintf(json, sizeof json,
                     "{%s\"versao\":\"%s\",\"particao\":\"%s\",\"ota\":%s,\"fase\":\"%s\",\"ocupado\":%s,"
                     "\"reinicio_pendente\":%s}",
                     reply_ok ? "\"ok\":true," : "", esp_app_get_description()->version,
                     run != NULL ? run->label : "?", ota_on ? "true" : "false",
                     phase_name(devui_ota_state()), atomic_load(&busy) ? "true" : "false",
                     atomic_load(&restart_owed) ? "true" : "false");
    return n > 0 && (size_t)n < sizeof json ? n : -1;
}

static void tell(uint16_t session)
{
    int n = state_json(false);
    if (n > 0) {
        /* offline is no error: each tab gets the state as it opens again */
        (void)devui_send(session, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE);
    }
}

static void answer(const item_t *it, const char *text, size_t len)
{
    const devui_msg_t req = {.session = it->session, .id = it->id, .flags = it->flags, .conn = it->conn};
    esp_err_t r = devui_reply(&req, text, len);
    if (r != ESP_OK && r != DEVUI_ERR_STALE_REQUEST) {
        ESP_LOGW(TAG, "devui_reply: %s", esp_err_to_name(r));
    }
}

static void on_message(const item_t *it)
{
    bool b;
    if (it->len > MSG_CAP || jc_bool(it->data, it->len, "ocupado", &b) != 0) {
        static const char no[] = "{\"ok\":false,\"erro\":\"esperado {\\\"ocupado\\\":true|false}\"}";
        if (it->flags & DEVUI_REQUEST) {
            answer(it, no, sizeof no - 1u);
        }
        return;
    }
    atomic_store(&busy, b);
    ESP_LOGI(TAG, "%s", b ? "ocupado: as ofertas esperam, e o reinício também" : "livre");
    if (it->flags & DEVUI_REQUEST) {
        int n = state_json(true);
        if (n > 0) {
            answer(it, json, (size_t)n);
        }
    }
    tell(DEVUI_ALL);
}

static void app_task(void *arg)
{
    item_t *it = malloc(sizeof *it);
    devui_ota_phase_t told = DEVUI_OTA_IDLE;
    (void)arg;
    if (it == NULL) {
        ESP_LOGE(TAG, "sem memória para a task do app");
        abort();
    }
    for (;;) {
        atomic_store(&beat, now_ms());
        if (xQueueReceive(queue, it, pdMS_TO_TICKS(1000)) == pdTRUE) {
            if (it->is_msg) {
                on_message(it);
            } else if (it->ev == DEVUI_EV_SESSION_OPEN) {
                tell(it->session); /* a tab opened, or came back after a reconnection: the whole state at once */
            } else if (it->ev == DEVUI_EV_PAIRED || it->ev == DEVUI_EV_UNPAIRED) {
                pairing_asked = it->ev == DEVUI_EV_PAIRED;
            }
        }
        /* the restart on_ready left for later: now that the work is over */
        if (atomic_load(&restart_owed) && !atomic_load(&busy)) {
            ESP_LOGI(TAG, "livre: reiniciando na imagem nova");
            if (devui_ota_restart_now() != ESP_OK) {
                atomic_store(&restart_owed, false); /* nothing waits any more (the SDK reverted or cleared it) */
            }
        }
        if (devui_ota_state() != told) { /* the update moved: every tab sees it */
            told = devui_ota_state();
            tell(DEVUI_ALL);
        }
        /* online in the limbo: a pairing code once (as examples/ola) */
        if (!pairing_asked && devui_status() == DEVUI_STATUS_ONLINE &&
            now_ms() - pairing_tried_ms >= PAIRING_RETRY_MS) {
            pairing_tried_ms = now_ms();
            esp_err_t r = devui_pair_begin();
            pairing_asked = r == ESP_OK || r == DEVUI_ERR_HAS_OWNER;
        }
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    atomic_store(&beat, now_ms());
    queue = xQueueCreate(QUEUE_LEN, sizeof(item_t));
    if (queue == NULL || xTaskCreate(app_task, "app", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para a fila ou a task do app");
        abort();
    }
    exemplo_wifi_start(); /* before devui_start: the key is born with the radio on (scope §6.12) */
    devui_improv_start(NULL); /* the Wi-Fi over the serial: installable from the portal (docs/comunidade.md) */

    /* The OTA before devui_start: keys NULL takes the ring of the sdkconfig (CONFIG_DEVUI_OTA_KEY_1..4, the portal's
     * hex); the deadline to reconnect after the restart is CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S (10 min, D-OTA22). */
    devui_ota_options_t ota = {
        .hooks = {.on_offer = on_offer, .on_ready = on_ready, .is_healthy = is_healthy},
    };
    esp_err_t r = devui_ota_begin(&ota);
    ota_on = r == ESP_OK;
    if (!ota_on) {
        ESP_LOGW(TAG, "sem OTA (%s): o exemplo segue sem atualização remota", esp_err_to_name(r));
    }

    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    cfg.bundle = devui_bundle, cfg.bundle_size = devui_bundle_size;
    cfg.manifest = devui_manifest, cfg.manifest_size = devui_manifest_size;
    cfg.fw_version = esp_app_get_description()->version; /* the version the portal shows, and the release's */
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
    r = devui_start(&cfg);
    ESP_LOGI(TAG, "devui_start: %s, device_id %s, versão %s", esp_err_to_name(r), devui_device_id(),
             esp_app_get_description()->version);
}

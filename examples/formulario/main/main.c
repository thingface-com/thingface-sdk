/* The "Formulário" example (F2 T12.1, scope §12.4): the board's settings in a form (a name, an interval, an alarm's
 * threshold and the alarm on or off), kept in the NVS. The page sends the whole form as one request (absolute, D8:
 * never one field alone) with the revision it was filled from; the board checks every field, saves, and answers. So
 * the page says "salvo" only after the board wrote the flash (the request's answer, the third level of confirmation of
 * examples/ola), names each field that was refused, and finds out when another tab saved first (the revision).
 *
 * The state ({"config":{...},"rev":N}, marked as state, D20) goes to a tab as it opens and to all after each save, so
 * every tab shows what the board has, and a tab that comes back after a reconnection is right at once.
 *
 * As in examples/ola, the callbacks only copy and queue; the app's task applies, answers and sends the state. */

#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui.h"
#include "devui_bundle.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "exemplo_wifi.h"
#include "form.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "formulario";

#define MSG_CAP 512           /* the biggest message the example takes; a bigger one is refused, never cut */
#define MSG_MAX_AGE_MS 10000u /* the lib's TIMEOUT: a request older than this in the queue is dropped */
#define QUEUE_LEN 8
#define PAIRING_RETRY_MS 10000u /* devui_pair_begin refused (no entropy yet, a timeout) */
#define URL_CAP 160           /* PAIR_BASE_URL (up to 128 B, spec §4.1) plus "&c=" and the code */
#define NVS_NS "formulario"   /* the app's namespace in the partition nvs, never the SDK's partition devui */
#define NVS_KEY "config"
#define SAVED_VERSION 1u      /* of the blob below: another version is ignored, and the defaults come back */

extern const char ca_pem[] asm("_binary_ca_pem_start");

typedef struct {
    bool is_msg;
    uint8_t ev;
    uint8_t flags;
    uint8_t result;
    uint16_t session;
    uint16_t close_code;
    uint16_t ttl_s;
    uint16_t len;  /* message: its bytes in data, or MSG_CAP + 1 when it did not fit */
    uint32_t id;
    uint32_t conn;
    uint32_t gen;  /* message: the example's count of connections when it came */
    uint32_t at_ms;
    char code[9];
    char url[URL_CAP];
    uint8_t data[MSG_CAP];
} item_t;

/* What the flash keeps: one blob, so a save is all the fields or none. */
typedef struct {
    uint32_t version;
    uint32_t rev;
    form_config_t config;
} saved_t;

static QueueHandle_t queue;
static atomic_uint dropped;
static atomic_uint gen;

static saved_t st; /* the app's task alone */
static bool resend;
static bool pairing_asked;
/* when devui_pair_begin was last tried: the first try at once (unsigned arithmetic wraps) */
static uint32_t pairing_tried_ms = 0u - PAIRING_RETRY_MS;
static char json[512];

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

static void load(void)
{
    nvs_handle_t h;
    saved_t s;
    size_t size = sizeof s;
    esp_err_t r = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (r == ESP_OK) {
        r = nvs_get_blob(h, NVS_KEY, &s, &size);
        nvs_close(h);
    }
    if (r == ESP_OK && size == sizeof s && s.version == SAVED_VERSION && form_valid(&s.config)) {
        st = s;
        ESP_LOGI(TAG, "configuração da flash: \"%s\", revisão %u", st.config.nome, (unsigned)st.rev);
        return;
    }
    st.version = SAVED_VERSION, st.rev = 0;
    form_defaults(&st.config);
    ESP_LOGI(TAG, "configuração padrão (%s)", r == ESP_OK ? "a da flash é de outra versão" : esp_err_to_name(r));
}

static esp_err_t save(const saved_t *s)
{
    nvs_handle_t h;
    esp_err_t r = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (r != ESP_OK) {
        return r;
    }
    r = nvs_set_blob(h, NVS_KEY, s, sizeof *s);
    if (r == ESP_OK) {
        r = nvs_commit(h);
    }
    nvs_close(h);
    return r;
}

static void tell(uint16_t session)
{
    int n = form_state_json(&st.config, st.rev, json, sizeof json);
    esp_err_t r = n < 0 ? ESP_ERR_INVALID_SIZE : devui_send(session, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE);
    if (r == ESP_OK) {
        resend = resend && session != DEVUI_ALL;
    } else if (r == ESP_ERR_NO_MEM || r == DEVUI_ERR_OVER_QUOTA) {
        resend = true; /* the latest state to all after DEVUI_EV_TX_READY, or in a second (the quota) */
    } else if (r != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "devui_send: %s", esp_err_to_name(r));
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
    char b[FORM_ERROS_CAP + 32];
    char erros[FORM_ERROS_CAP];
    saved_t next;
    long rev = 0;
    if (!(it->flags & DEVUI_REQUEST)) { /* the page saves only by request: it needs the answer to say "salvo" */
        ESP_LOGW(TAG, "mensagem sem pedido ignorada (sessão %u)", (unsigned)it->session);
        return;
    }
    if (it->gen != atomic_load(&gen) || now_ms() - it->at_ms > MSG_MAX_AGE_MS) {
        /* its connection ended, or the page gave up (TIMEOUT): the page was told it failed, so saving it now would
         * be a command run late */
        ESP_LOGW(TAG, "pedido da sessão %u descartado: a página já desistiu dele", (unsigned)it->session);
        return;
    }
    if (it->len > MSG_CAP) {
        answer(it, "{\"ok\":false,\"erros\":{\"mensagem\":\"grande demais\"}}");
        return;
    }
    next = st;
    int bad = form_parse(it->data, it->len, &next.config, &rev, erros, sizeof erros);
    if (bad != 0) {
        snprintf(b, sizeof b, "{\"ok\":false,\"erros\":%s}", erros);
        ESP_LOGW(TAG, "formulário recusado: %s", erros);
        answer(it, b);
        return;
    }
    if ((uint32_t)rev != st.rev) { /* another tab saved after this one was filled: nothing changes */
        snprintf(b, sizeof b, "{\"ok\":false,\"conflito\":true,\"rev\":%u}", (unsigned)st.rev);
        ESP_LOGW(TAG, "formulário da revisão %ld recusado: a atual é a %u", rev, (unsigned)st.rev);
        answer(it, b);
        tell(it->session); /* the tab gets the current values */
        return;
    }
    next.rev = st.rev + 1u;
    esp_err_t r = save(&next);
    if (r != ESP_OK) { /* nothing applied: the flash still has the earlier blob */
        snprintf(b, sizeof b, "{\"ok\":false,\"erros\":{\"mensagem\":\"flash: %s\"}}", esp_err_to_name(r));
        ESP_LOGE(TAG, "nvs: %s", esp_err_to_name(r));
        answer(it, b);
        return;
    }
    st = next;
    ESP_LOGI(TAG, "salvo: \"%s\", %ld s, %ld °C, alarme %s (revisão %u)", st.config.nome, (long)st.config.intervalo_s,
             (long)st.config.limite_c, st.config.alarme ? "ligado" : "desligado", (unsigned)st.rev);
    snprintf(b, sizeof b, "{\"ok\":true,\"rev\":%u}", (unsigned)st.rev);
    answer(it, b);
    tell(DEVUI_ALL);
}

static void on_event_item(const item_t *it)
{
    switch ((devui_event_type_t)it->ev) {
    case DEVUI_EV_ONLINE:
        ESP_LOGI(TAG, "online");
        break;
    case DEVUI_EV_OFFLINE:
        resend = false;
        ESP_LOGW(TAG, "offline (motivo %u, código %u)", (unsigned)it->result, (unsigned)it->close_code);
        break;
    case DEVUI_EV_SESSION_OPEN:
        tell(it->session);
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
        /* back to the limbo: the settings are the app's (devui_factory_reset erases only the SDK's data) */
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
    if (it == NULL) {
        ESP_LOGE(TAG, "sem memória para a task do app");
        abort();
    }
    for (;;) {
        if (xQueueReceive(queue, it, pdMS_TO_TICKS(1000)) == pdTRUE) {
            if (it->is_msg) {
                on_message(it);
            } else {
                on_event_item(it);
            }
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
        if (resend && devui_status() == DEVUI_STATUS_ONLINE) {
            tell(DEVUI_ALL);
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
    load(); /* before the app's task: it owns st from then on */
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

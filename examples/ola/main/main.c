/* The "Olá" example (F2 T12.1, scope §12.4): the page sends a name, the board answers "Olá, <nome>!" to every tab.
 * It shows the three levels at which a page learns that a message got through (D8; devui.js send and request):
 *
 *   send(m)                    the relay took it: the board may not even be online;
 *   send(m, {ack: 'device'})   the SDK of the board got it, and on_msg returned: the app has not applied it yet;
 *   request(m)                 the app applied it and answered (devui_reply): only this one is "done".
 *
 * The state is absolute (D8, D20): the board always sends the whole of it ({"nome","saudacao","vezes"}, marked as
 * state), to a tab as it opens and to all after each change, and the page shows what the board says, never what it
 * thinks it sent. So a tab that opens late, or comes back after a reconnection, is right at once.
 *
 * The callbacks run in the SDK's task: they only copy what they need and queue it (never block, devui.h). The app's
 * own task (app_task) does the rest: it applies, answers, sends the state and asks for the pairing code. The Wi-Fi is
 * the app's (examples/comum/exemplo_wifi.c); the SDK reconnects to the cloud by itself. */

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
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "json_campos.h"
#include "nvs_flash.h"

static const char *TAG = "ola";

#define NOME_MAX_CHARS 32   /* the page's limit too (web/index.html) */
#define NOME_CAP 129        /* 32 code points of up to 4 bytes of UTF-8, and the NUL */
#define MSG_CAP 256         /* the biggest message the example takes; a bigger one is refused, never cut */
#define MSG_MAX_AGE_MS 10000u /* the lib's TIMEOUT: a message older than this in the queue is dropped (below) */
#define QUEUE_LEN 8
#define PAIRING_RETRY_MS 10000u /* devui_pair_begin refused (no entropy yet, a timeout) */
#define URL_CAP 160         /* PAIR_BASE_URL (up to 128 B, spec §4.1) plus "&c=" and the code */

extern const char ca_pem[] asm("_binary_ca_pem_start");

/* What a callback hands to the app's task: a copy, since what the SDK passes is valid during the callback only. */
typedef struct {
    bool is_msg;
    uint8_t ev;       /* event: devui_event_type_t */
    uint8_t flags;    /* message: DEVUI_TEXT, DEVUI_ACK_REQ, DEVUI_REQUEST */
    uint8_t result;   /* OFFLINE: devui_offline_reason_t; BUNDLE_REJECTED: why */
    uint16_t session;
    uint16_t close_code; /* OFFLINE */
    uint16_t ttl_s;      /* PAIR_CODE, PAIR_BUTTON */
    uint16_t len;        /* message: its bytes in data, or MSG_CAP + 1 when it did not fit */
    uint32_t id;         /* message: devui_reply needs session, id, flags and conn */
    uint32_t conn;
    uint32_t gen;        /* message: the example's count of connections when it came (on_event, OFFLINE) */
    uint32_t at_ms;      /* when the callback ran */
    char code[9];        /* PAIR_CODE */
    char url[URL_CAP];   /* PAIR_CODE */
    uint8_t data[MSG_CAP];
} item_t;

static QueueHandle_t queue;
static atomic_uint dropped; /* items lost with the queue full: counted, never waited for */
static atomic_uint gen;     /* +1 at each OFFLINE, from the event callback */

/* The state, owned by the app's task alone. */
static char nome[NOME_CAP] = "mundo";
static unsigned vezes;
static bool resend;        /* the last state did not go (queue full, quota): to every tab again, later */
static bool pairing_asked; /* devui_pair_begin once per limbo: the SDK keeps the code alive by itself */
/* when devui_pair_begin was last tried: the first try at once (unsigned arithmetic wraps) */
static uint32_t pairing_tried_ms = 0u - PAIRING_RETRY_MS;
static char json[768];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void post(const item_t *it)
{
    if (xQueueSend(queue, it, 0) != pdTRUE) {
        atomic_fetch_add(&dropped, 1u); /* a request lost here ends in the page's TIMEOUT, never in a false "done" */
    }
}

/* The SDK's task: copy, queue, return. With ack: 'device', the SDK sends the ACK when this returns. */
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
        atomic_fetch_add(&gen, 1u); /* the requests still queued were of the connection that ended */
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

/* The whole state as JSON, in json; its length, or -1 when it does not fit. */
static int state_json(bool reply_ok)
{
    char esc[2 * NOME_CAP]; /* the name has no control character: escaping at most doubles it */
    if (jc_escape(esc, sizeof esc, nome) >= sizeof esc) {
        return -1;
    }
    int n = snprintf(json, sizeof json, "{%s\"nome\":\"%s\",\"saudacao\":\"Olá, %s!\",\"vezes\":%u}",
                     reply_ok ? "\"ok\":true," : "", esc, esc, vezes);
    return n > 0 && (size_t)n < sizeof json ? n : -1;
}

/* The whole state to one tab (as it opens) or to all (DEVUI_ALL, after a change), marked as state (D20). */
static void tell(uint16_t session)
{
    int n = state_json(false);
    esp_err_t r = n < 0 ? ESP_ERR_INVALID_SIZE : devui_send(session, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE);
    if (r == ESP_OK) {
        resend = resend && session != DEVUI_ALL;
    } else if (r == ESP_ERR_NO_MEM || r == DEVUI_ERR_OVER_QUOTA) {
        resend = true; /* the latest state to all after DEVUI_EV_TX_READY, or in a second (the quota) */
    } else if (r != ESP_ERR_INVALID_STATE) { /* offline is no error: each tab gets the state as it opens again */
        ESP_LOGW(TAG, "devui_send: %s", esp_err_to_name(r));
    }
}

static void answer(const item_t *it, const char *text, size_t len)
{
    /* devui_reply needs the request's session, id, flags and conn: the copy the callback made */
    const devui_msg_t req = {.session = it->session, .id = it->id, .flags = it->flags, .conn = it->conn};
    esp_err_t r = devui_reply(&req, text, len);
    if (r == DEVUI_ERR_STALE_REQUEST) { /* its connection ended: the page already failed it with OFFLINE */
        ESP_LOGW(TAG, "resposta descartada: a conexão do pedido já caiu");
    } else if (r != ESP_OK) {
        ESP_LOGW(TAG, "devui_reply: %s", esp_err_to_name(r));
    }
}

static void refuse(const item_t *it, const char *why)
{
    char b[96];
    int n = snprintf(b, sizeof b, "{\"ok\":false,\"erro\":\"%s\"}", why);
    ESP_LOGW(TAG, "mensagem recusada: %s", why);
    if (it->flags & DEVUI_REQUEST) {
        answer(it, b, (size_t)n);
    }
}

static void on_message(const item_t *it)
{
    char novo[NOME_CAP];
    bool request = (it->flags & DEVUI_REQUEST) != 0;
    if (request && it->gen != atomic_load(&gen)) {
        /* a request of a connection that ended: the page got OFFLINE for it, so it must not be applied now (a command
         * run late); the SDK would refuse its answer too (DEVUI_ERR_STALE_REQUEST) */
        ESP_LOGW(TAG, "pedido da sessão %u descartado: a conexão dele caiu", (unsigned)it->session);
        return;
    }
    if (now_ms() - it->at_ms > MSG_MAX_AGE_MS) { /* the page gave up on it (TIMEOUT): applying it now is too late */
        ESP_LOGW(TAG, "mensagem da sessão %u descartada: esperou demais na fila", (unsigned)it->session);
        return;
    }
    if (it->len > MSG_CAP) {
        refuse(it, "mensagem grande demais");
        return;
    }
    int r = jc_string(it->data, it->len, "nome", novo, sizeof novo);
    int chars = r >= 0 ? jc_utf8_chars(novo) : -1;
    if (chars < 1 || chars > NOME_MAX_CHARS) {
        refuse(it, "o nome tem de 1 a 32 caracteres, sem controle");
        return;
    }
    strcpy(nome, novo);
    vezes++;
    ESP_LOGI(TAG, "Olá, %s! (vez %u, %s)", nome, vezes,
             request ? "pedido: a página espera a resposta" :
             (it->flags & DEVUI_ACK_REQ) ? "send com ack 'device': o SDK já confirmou" : "send: só o relay confirmou");
    if (request) {
        int n = state_json(true);
        if (n > 0) {
            answer(it, json, (size_t)n);
        }
    }
    tell(DEVUI_ALL); /* every tab sees the new state, the one that asked included */
}

static void on_event_item(const item_t *it)
{
    switch ((devui_event_type_t)it->ev) {
    case DEVUI_EV_ONLINE:
        ESP_LOGI(TAG, "online");
        break;
    case DEVUI_EV_OFFLINE: /* the SDK reconnects by itself; the tabs come back as SESSION_OPEN */
        resend = false;
        ESP_LOGW(TAG, "offline (motivo %u, código %u)", (unsigned)it->result, (unsigned)it->close_code);
        break;
    case DEVUI_EV_SESSION_OPEN: /* a tab opened, or came back after a reconnection: the whole state at once */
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
    case DEVUI_EV_UNPAIRED: /* unlinked, or a factory reset: a new code at the next connection in the limbo */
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
        /* online in the limbo: a pairing code once (the SDK refuses with an owner). By the status, not only by the
         * ONLINE event, so an event lost with the queue full does not leave the board without a code. */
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
        if (resend && devui_status() == DEVUI_STATUS_ONLINE) { /* after TX_READY, or a second later */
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
    queue = xQueueCreate(QUEUE_LEN, sizeof(item_t));
    if (queue == NULL || xTaskCreate(app_task, "app", 6144, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para a fila ou a task do app");
        abort();
    }
    exemplo_wifi_start(); /* before devui_start: the key is born with the radio on (scope §6.12) */

    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    cfg.bundle = devui_bundle, cfg.bundle_size = devui_bundle_size;
    cfg.manifest = devui_manifest, cfg.manifest_size = devui_manifest_size;
    cfg.fw_version = esp_app_get_description()->version; /* shown at pairing */
    /* the gateway of sdkconfig.local and the roots of main/ca.pem, when there are any: only in the development build
     * (sdkconfig.dev). A release build, the default, goes to the service with the production roots, and devui_start
     * refuses any other host or roots */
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

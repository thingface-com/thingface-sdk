/* The owner task (estado.h): the only one that touches the board's state. It takes what the callbacks queued, applies
 * the brightness and answers the page, keeps the SDK's portrait (T3.4: online, reconnections, the last OFFLINE with
 * its reason and code), and sends the whole state to the open tabs every CONFIG_EXAMPLE_ESTADO_PERIOD_S seconds,
 * marked as state (D20). */

#include <stdarg.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "estado.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "dona";

#define QUEUE_LEN 16
#define MAX_SESSIONS 16 /* tabs tracked to know whether a portrait has anyone to go to; more count as "some" */
#define PORTRAIT_LOG_EVERY 6 /* one portrait line in the log every 6 periods (30 s by default) */
/* A message older than this in the queue is dropped, never applied: the page gave up on it (the lib's TIMEOUT, 10 s),
 * and a brightness applied after the page said "failed" would be a command run late (D8, as the 4408 of P30). */
#define MSG_MAX_AGE_MS 10000u

static QueueHandle_t queue;
static atomic_uint dropped;
static atomic_uint stall_s;
static atomic_uint conn;
static owner_state_t st;
static uint16_t sessions[MAX_SESSIONS];
static bool sessions_overflow; /* more tabs than MAX_SESSIONS, or an event lost with the queue full: maybe some */
static bool pairing_asked;
static uint32_t dropped_seen;
static char json[1024];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

bool owner_post(const item_t *it)
{
    if (queue == NULL || xQueueSend(queue, it, 0) != pdTRUE) {
        atomic_fetch_add(&dropped, 1u); /* a stalled owner: the page sees no new portrait, never a fresh-looking one */
        return false;
    }
    return true;
}

uint32_t owner_dropped(void)
{
    return atomic_load(&dropped);
}

void owner_stall(uint32_t seconds)
{
    atomic_store(&stall_s, seconds);
}

uint32_t owner_conn(void)
{
    return atomic_load(&conn);
}

void owner_conn_end(void)
{
    atomic_fetch_add(&conn, 1u);
}

static void error_set(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void error_set(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(st.error, sizeof st.error, fmt, ap);
    va_end(ap);
    st.error_at_ms = now_ms();
    st.error_at_unix_ms = unix_ms_now();
    ESP_LOGW(TAG, "erro: %s", st.error);
}

static void session_add(uint16_t s)
{
    int free_slot = -1;
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (sessions[i] == s) {
            return;
        }
        if (sessions[i] == 0 && free_slot < 0) {
            free_slot = i;
        }
    }
    if (free_slot >= 0) {
        sessions[free_slot] = s;
    } else {
        sessions_overflow = true;
    }
}

static void session_del(uint16_t s)
{
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (sessions[i] == s) {
            sessions[i] = 0;
        }
    }
}

static bool any_session(void)
{
    if (sessions_overflow) {
        return true;
    }
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (sessions[i] != 0) {
            return true;
        }
    }
    return false;
}

/* The whole state to one tab or to all (DEVUI_ALL), marked as state (D20). */
static void send_portrait(uint16_t session)
{
    st.seq++;
    int n = portrait_json(&st, json, sizeof json);
    if (n < 0) {
        error_set("retrato maior que %d B", (int)sizeof json);
        return;
    }
    esp_err_t r = devui_send(session, json, (size_t)n, DEVUI_TEXT | DEVUI_STATE);
    if (r != ESP_OK && r != ESP_ERR_INVALID_STATE) { /* offline is not an error of the app: the SDK reconnects */
        error_set("devui_send do retrato: %s (%d)", esp_err_to_name(r), r);
    }
}

static void reply(const item_t *it, const char *text)
{
    /* devui_reply needs the request's session, id, flags and conn: the copy the callback made. Without the conn (0)
     * the SDK would refuse every answer as stale (devui.h). */
    const devui_msg_t req = {.session = it->session, .id = it->id, .flags = it->flags, .conn = it->conn};
    esp_err_t r = devui_reply(&req, text, strlen(text));
    if (r == DEVUI_ERR_STALE_REQUEST) { /* the connection ended after the check in on_message: the page already got
                                         * OFFLINE for it, so the answer is dropped, not an error of the app */
        ESP_LOGW(TAG, "resposta à sessão %u descartada: a conexão do pedido já caiu", (unsigned)it->session);
    } else if (r != ESP_OK) {
        error_set("devui_reply: %s (%d)", esp_err_to_name(r), r);
    }
}

static void on_message(const item_t *it)
{
    char b[48];
    uint32_t age = now_ms() - it->at_ms;
    if (it->app_conn != owner_conn()) { /* the example's own guard; devui_reply refuses it too (conn) */
        ESP_LOGW(TAG, "mensagem da sessão %u descartada: chegou numa conexão que já caiu", (unsigned)it->session);
        return;
    }
    if (age > MSG_MAX_AGE_MS) {
        ESP_LOGW(TAG, "mensagem da sessão %u descartada: %u ms na fila (a página já desistiu)", (unsigned)it->session,
                 (unsigned)age);
        return;
    }
    if (it->value < 0) { /* not a brightness: a request still gets an answer, so the page never waits for nothing */
        if (it->flags & DEVUI_REQUEST) {
            reply(it, "{\"erro\":\"pedido desconhecido\"}");
        }
        return;
    }
    if (!brightness_set(it->value)) {
        error_set("brilho: o driver recusou %d", it->value);
        if (it->flags & DEVUI_REQUEST) {
            snprintf(b, sizeof b, "{\"erro\":\"driver\",\"brilho\":%d}", brightness_get());
            reply(it, b);
        }
        return;
    }
    st.brightness = it->value;
    ESP_LOGI(TAG, "brilho %d%% pela página (sessão %u), %u ms depois do callback", it->value, (unsigned)it->session,
             (unsigned)(now_ms() - it->at_ms));
    if (it->flags & DEVUI_REQUEST) { /* the page's "done": the value the hardware has now */
        snprintf(b, sizeof b, "{\"brilho\":%d}", brightness_get());
        reply(it, b);
    }
    send_portrait(DEVUI_ALL); /* every tab sees the new value at once */
}

/* Online, the owner is known: with one, the SDK refuses the pairing. */
static void ask_pairing(void)
{
    esp_err_t r = devui_pair_begin();
    pairing_asked = r == ESP_OK || r == DEVUI_ERR_HAS_OWNER;
    if (r == DEVUI_ERR_HAS_OWNER) {
        ESP_LOGI(TAG, "pareamento: a placa já tem dono");
    } else if (r != ESP_OK) {
        error_set("devui_pair_begin: %s (%d)", esp_err_to_name(r), r);
    }
}

/* Items dropped with the queue full (a stalled owner) may have held events: a tab that opened, whose SESSION_OPEN
 * never came, would then get no portrait at all (any_session false), and a lost ONLINE would leave the pairing
 * unasked. So the owner assumes some tab until the next OFFLINE, and asks for the pairing if it still has to. */
static void after_drops(void)
{
    uint32_t d = owner_dropped();
    if (d == dropped_seen) {
        return;
    }
    dropped_seen = d;
    sessions_overflow = true;
    if (!pairing_asked && devui_status() == DEVUI_STATUS_ONLINE) {
        ask_pairing();
    }
}

static void on_event(const item_t *it)
{
    switch ((devui_event_type_t)it->ev) {
    case DEVUI_EV_ONLINE: /* the counters were kept by the callback (sdk_online) */
        ESP_LOGI(TAG, "online%s", it->result ? " pela primeira vez" : " de novo");
        if (!pairing_asked) {
            ask_pairing();
        }
        break;
    case DEVUI_EV_OFFLINE:
        memset(sessions, 0, sizeof sessions); /* the tabs that stay come back as SESSION_OPEN, reopened */
        sessions_overflow = false;
        ESP_LOGW(TAG, "offline: %s, código %u", offline_reason_name(it->result), (unsigned)it->close_code);
        break;
    case DEVUI_EV_SESSION_OPEN:
        session_add(it->session);
        ESP_LOGI(TAG, "aba %u aberta (papel %u%s)", (unsigned)it->session, (unsigned)it->role,
                 it->reopened ? ", reaberta" : "");
        send_portrait(it->session); /* a tab that opens late is right at once (D20) */
        break;
    case DEVUI_EV_SESSION_CLOSE:
        session_del(it->session);
        break;
    case DEVUI_EV_PAIR_CODE: /* the code itself the SDK logs: "devui: pair code XXXX-XXXX ttl=NNN" (F2 T12.9e) */
        pairing_asked = true;
        if (it->url[0] != '\0') {
            ESP_LOGI(TAG, "ou abra %s", it->url);
        }
        break;
    case DEVUI_EV_PAIRED:
        ESP_LOGI(TAG, "pareada: a placa tem dono");
        break;
    case DEVUI_EV_UNPAIRED:
        pairing_asked = false;
        ESP_LOGI(TAG, "sem dono");
        break;
    case DEVUI_EV_BUNDLE_SYNCED:
        ESP_LOGI(TAG, "a nuvem tem a UI embutida");
        break;
    case DEVUI_EV_BUNDLE_REJECTED:
        error_set("UI recusada pela nuvem (motivo %d)", it->result);
        break;
    case DEVUI_EV_DUPLICATE:
        error_set("outra placa com esta identidade tomou a conexão (4409)");
        break;
    case DEVUI_EV_UPDATE_ADVISED:
        error_set("a nuvem pede atualizar: firmware abaixo da versão segura");
        break;
    default:
        break;
    }
}

static void task(void *arg)
{
    (void)arg;
    const TickType_t period = pdMS_TO_TICKS(CONFIG_EXAMPLE_ESTADO_PERIOD_S * 1000);
    TickType_t next = xTaskGetTickCount() + period;
    unsigned turns = 0;
    item_t it;
    for (;;) {
        uint32_t s = atomic_exchange(&stall_s, 0u);
        if (s != 0u) { /* the test control (serial.c): nothing is taken, nothing is sent while it lasts */
            ESP_LOGW(TAG, "travada de propósito por %u s (controle da T3.5)", (unsigned)s);
            vTaskDelay(pdMS_TO_TICKS(s * 1000u));
            ESP_LOGW(TAG, "destravada; %u itens descartados com a fila cheia até agora", (unsigned)owner_dropped());
            next = xTaskGetTickCount(); /* a fresh portrait right away */
        }
        TickType_t now = xTaskGetTickCount();
        TickType_t wait = (int32_t)(next - now) > 0 ? next - now : 0;
        if (xQueueReceive(queue, &it, wait) == pdTRUE) {
            if (it.kind == ITEM_MSG) {
                on_message(&it);
            } else if (it.kind == ITEM_EVENT) {
                on_event(&it);
            } else if (it.kind == ITEM_WIFI) {
                error_set("wifi: sem rede (motivo %d)", it.result);
            }
        }
        if ((int32_t)(xTaskGetTickCount() - next) < 0) { /* items keep coming: the period still runs on time */
            continue;
        }
        next = xTaskGetTickCount() + period;
        after_drops();
        if (devui_status() == DEVUI_STATUS_ONLINE && any_session()) {
            send_portrait(DEVUI_ALL);
        }
        if (++turns % PORTRAIT_LOG_EVERY == 1u) {
            portrait_log(&st);
        }
    }
}

void owner_start(void)
{
    queue = xQueueCreate(QUEUE_LEN, sizeof(item_t));
    st.brightness = brightness_get();
    if (queue == NULL || xTaskCreate(task, "dona", 6144, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para a task dona");
        abort();
    }
}

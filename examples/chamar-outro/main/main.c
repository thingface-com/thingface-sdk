/* The "Chamar outro dispositivo" example (F3 B18 stage 4, TD.8; README.md): this board presses a button of another
 * device through its own connection to the cloud, with no second TLS (devui_call, decision D6 of 27/10). The owner
 * links the two in the portal, on this device's page ("Ligar a outro dispositivo"), with an alias (portao) and a role;
 * the board names only the alias. It sends {"acao":"<acao>","nonce":"<16 hex>"} once it comes online and once more at
 * each press of the button, never by itself, and prints what came: the other device's answer, or why there was none.
 *
 * After no_reply (no answer in time: the other device MAY have acted) or a call that never left, the next press
 * sends the same nonce, so the other device can tell a repetition from a new order (the gate answers "repetido"); after
 * any other result, the next press draws a new one. The cloud never repeats a call (D8).
 *
 * The board also answers the calls of the others: a session of DEVUI_SESSION_DEVICE is a call of another device, by a
 * link to this one; it answers {"ok":true,"de":"outro dispositivo"} to show the way back. A firmware that serves only
 * people refuses it by the kind (docs/api-de-dispositivos.md).
 *
 * The callbacks run in the SDK's task: they copy what they need and queue it. The app's task (app_task) prints, calls
 * and asks for the pairing code. The Wi-Fi is the app's (examples/comum/exemplo_wifi.c). */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "exemplo_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "chamar";

#define ANSWER_CAP 256 /* what of the other device's answer is printed */
#define QUEUE_LEN 8
#define PAIRING_RETRY_MS 10000u

extern const char ca_pem[] asm("_binary_ca_pem_start");

/* What a callback hands to the app's task: a copy, since what the SDK passes is valid during the callback only. */
typedef struct {
    enum { IT_RESULT, IT_ONLINE, IT_OFFLINE, IT_UNPAIRED } kind;
    uint8_t status; /* IT_RESULT: devui_call_result_t */
    uint8_t result;
    bool text;
    uint32_t retry_after_ms;
    uint16_t error_code;
    size_t len;
    char answer[ANSWER_CAP];
} item_t;

static QueueHandle_t queue;
static char nonce[17];    /* the nonce of the last call: kept for a repetition */
static bool repeat_nonce; /* the last call may have run, or never left: the next one repeats its nonce */
static bool pairing_asked;
static uint32_t pairing_tried_ms = 0u - PAIRING_RETRY_MS;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* The SDK's task: what the call gave, copied and queued. */
static void on_result(const devui_call_result_t *r, void *ctx)
{
    static item_t it; /* the SDK's task only: off its stack */
    (void)ctx;
    memset(&it, 0, sizeof it);
    it.kind = IT_RESULT;
    it.status = r->status, it.result = r->result, it.text = r->text, it.retry_after_ms = r->retry_after_ms;
    it.error_code = r->error_code, it.len = r->len;
    if (r->len > 0) {
        size_t n = r->len < sizeof it.answer - 1 ? r->len : sizeof it.answer - 1;
        memcpy(it.answer, r->data, n);
    }
    (void)xQueueSend(queue, &it, 0); /* a result lost with the queue full is only not printed */
}

/* The calls of the others: a request in a session of another device gets the way back at once (in the callback: an
 * answer is short work). A person's tab (this example has no page) and the API get nothing to act on. */
static void on_msg(const devui_msg_t *m, void *ctx)
{
    devui_session_info_t info;
    (void)ctx;
    if ((m->flags & DEVUI_REQUEST) == 0 || devui_session_info(m->session, &info) != ESP_OK) {
        return;
    }
    if (info.kind == DEVUI_SESSION_DEVICE) {
        static const char ok[] = "{\"ok\":true,\"de\":\"outro dispositivo\"}";
        ESP_LOGI(TAG, "chamada de outro dispositivo (papel %u): %.*s", (unsigned)info.role, (int)m->len,
                 (const char *)m->data);
        (void)devui_reply(m, ok, sizeof ok - 1);
    } else {
        static const char no[] = "{\"erro\":\"so_dispositivos\"}";
        (void)devui_reply(m, no, sizeof no - 1);
    }
}

static void on_event(const devui_event_t *ev, void *ctx)
{
    static item_t it; /* the SDK's task only: off its stack */
    (void)ctx;
    memset(&it, 0, sizeof it);
    switch (ev->type) {
    case DEVUI_EV_ONLINE: it.kind = IT_ONLINE; break;
    case DEVUI_EV_OFFLINE: it.kind = IT_OFFLINE; break;
    case DEVUI_EV_UNPAIRED: it.kind = IT_UNPAIRED; break;
    default: return;
    }
    (void)xQueueSend(queue, &it, 0);
}

/* One call: a new nonce, or the same one after a result that may have run (no_reply) or never left. */
static void call(void)
{
    char payload[96];
    int n;
    esp_err_t r;
    if (!repeat_nonce) {
        uint8_t b[8];
        esp_fill_random(b, sizeof b);
        for (size_t i = 0; i < sizeof b; i++) {
            snprintf(nonce + 2 * i, 3, "%02x", b[i]);
        }
    }
    n = snprintf(payload, sizeof payload, "{\"acao\":\"%s\",\"nonce\":\"%s\"}", CONFIG_CHAMAR_ACAO, nonce);
    if (n <= 0 || (size_t)n >= sizeof payload) {
        ESP_LOGE(TAG, "a ação do menuconfig é longa demais");
        return;
    }
    r = devui_call(CONFIG_CHAMAR_ALIAS, payload, (size_t)n, CONFIG_CHAMAR_TIMEOUT_MS, on_result, NULL);
    if (r != ESP_OK) {
        /* refused here, nothing left: an alias out of the rule, offline, 4 calls waiting, the queue or the quota */
        ESP_LOGW(TAG, "devui_call(%s): %s", CONFIG_CHAMAR_ALIAS, esp_err_to_name(r));
        return;
    }
    ESP_LOGI(TAG, "chamando %s: %s", CONFIG_CHAMAR_ALIAS, payload);
}

static void print_result(const item_t *it)
{
    repeat_nonce = false;
    switch (it->status) {
    case DEVUI_CALL_OK:
        ESP_LOGI(TAG, "%s respondeu (%u B%s): %s", CONFIG_CHAMAR_ALIAS, (unsigned)it->len, it->text ? ", texto" : "",
                 it->answer);
        break;
    case DEVUI_CALL_NO_REPLY:
        repeat_nonce = true;
        ESP_LOGW(TAG, "no_reply: %s pode ter feito; o próximo aperto repete o mesmo nonce", CONFIG_CHAMAR_ALIAS);
        break;
    case DEVUI_CALL_NOT_SENT:
        repeat_nonce = true;
        ESP_LOGW(TAG, "a conexão caiu antes de a chamada sair: nada foi feito");
        break;
    case DEVUI_CALL_OFFLINE:
        repeat_nonce = true; /* caiu durante a chamada: pode ter feito (D8) */
        ESP_LOGW(TAG, "offline: %s não está conectado, ou caiu durante a chamada", CONFIG_CHAMAR_ALIAS);
        break;
    case DEVUI_CALL_NOT_LINKED:
        ESP_LOGW(TAG, "not_linked: não há ligação \"%s\" nesta placa (o dono liga na página dela no portal)",
                 CONFIG_CHAMAR_ALIAS);
        break;
    case DEVUI_CALL_FORBIDDEN:
        ESP_LOGW(TAG, "forbidden: bloqueio, papel da ligação, ou o firmware de lá recusou");
        break;
    case DEVUI_CALL_LIMIT:
        ESP_LOGW(TAG, "limit: espere %lu ms antes de chamar de novo", (unsigned long)it->retry_after_ms);
        break;
    case DEVUI_CALL_UNSUPPORTED:
        ESP_LOGW(TAG, "unsupported: %s roda um SDK anterior à ligação entre dispositivos",
                 CONFIG_CHAMAR_ALIAS);
        break;
    case DEVUI_CALL_BUSY: ESP_LOGW(TAG, "busy: as sessões de %s estão cheias", CONFIG_CHAMAR_ALIAS); break;
    case DEVUI_CALL_TOO_LARGE: ESP_LOGW(TAG, "too_large: a chamada ou a resposta não cabe"); break;
    default:
        ESP_LOGW(TAG, "erro (resultado %u, código %u)", (unsigned)it->result, (unsigned)it->error_code);
        break;
    }
}

static bool button_pressed(void)
{
#if CONFIG_CHAMAR_BUTTON_GPIO >= 0
    if (gpio_get_level((gpio_num_t)CONFIG_CHAMAR_BUTTON_GPIO) != 0) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(30)); /* the bounce */
    if (gpio_get_level((gpio_num_t)CONFIG_CHAMAR_BUTTON_GPIO) != 0) {
        return false;
    }
    while (gpio_get_level((gpio_num_t)CONFIG_CHAMAR_BUTTON_GPIO) == 0) {
        vTaskDelay(pdMS_TO_TICKS(20)); /* one call per press: wait for the release */
    }
    return true;
#else
    return false;
#endif
}

static void app_task(void *arg)
{
    static item_t it;
    bool called_once = false;
    (void)arg;
    for (;;) {
        if (xQueueReceive(queue, &it, pdMS_TO_TICKS(50)) == pdTRUE) {
            if (it.kind == IT_RESULT) {
                print_result(&it);
            } else if (it.kind == IT_ONLINE) {
                ESP_LOGI(TAG, "online");
                if (!called_once) {
                    called_once = true; /* once, when it first comes online */
                    call();
                }
            } else if (it.kind == IT_OFFLINE) {
                ESP_LOGW(TAG, "offline: o SDK reconecta sozinho");
            } else {
                pairing_asked = false;
            }
        }
        if (button_pressed()) {
            call();
        }
        /* online in the limbo: a pairing code once (the SDK refuses with an owner), as examples/ola */
        if (!pairing_asked && devui_status() == DEVUI_STATUS_ONLINE &&
            now_ms() - pairing_tried_ms >= PAIRING_RETRY_MS) {
            esp_err_t r;
            pairing_tried_ms = now_ms();
            r = devui_pair_begin();
            pairing_asked = r == ESP_OK || r == DEVUI_ERR_HAS_OWNER;
        }
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
#if CONFIG_CHAMAR_BUTTON_GPIO >= 0
    {
        const gpio_config_t button = {.pin_bit_mask = 1ULL << CONFIG_CHAMAR_BUTTON_GPIO,
                                      .mode = GPIO_MODE_INPUT,
                                      .pull_up_en = GPIO_PULLUP_ENABLE};
        ESP_ERROR_CHECK(gpio_config(&button));
    }
#endif
    queue = xQueueCreate(QUEUE_LEN, sizeof(item_t));
    if (queue == NULL || xTaskCreate(app_task, "app", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para a fila ou a task do app");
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
    devui_on_message(on_msg, NULL);
    devui_on_event(on_event, NULL);
    esp_err_t r = devui_start(&cfg);
    ESP_LOGI(TAG, "devui_start: %s, device_id %s", esp_err_to_name(r), devui_device_id());
}

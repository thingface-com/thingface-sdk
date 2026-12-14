/* The "Banco de dados" example (P82, spec §13k; T17.3; README.md): the board inserts a credit ({"valor":550}) in a table
 * the owner declared in the portal (creditos, a field valor of numbers) and then sums the month's credits, through its
 * own connection to the cloud (devui_db_insert, devui_db_aggregate), with no HTTP and no key in the firmware. One
 * credit when it first comes online, and one at each press of the button, online or not.
 *
 * The queue of inserts is on (devui_db_queue, decision 5 of P82): with no cloud, the credit waits (in the NVS, by
 * default, so a restart keeps it) and goes when the connection comes back, with an op_id drawn on the board, so a resend
 * never writes it twice. Without the queue, an insert with no cloud is an error at once. The sum asks the cloud and is
 * never queued: offline, it is refused, and the next credit asks again.
 *
 * The callbacks run in the SDK's task: they copy what they need and queue it. The app's task (app_task) inserts, sums,
 * prints and asks for the pairing code. The Wi-Fi is the app's (examples/comum/exemplo_wifi.c). */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "devui.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "exemplo_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "banco";

#define ANSWER_CAP 256 /* what of an answer is printed */
#define QUEUE_LEN 8
#define PAIRING_RETRY_MS 10000u
#define FILA_REGISTROS 50u   /* the queue of inserts: up to 50 credits with no cloud... */
#define FILA_BYTES 2048u     /* ...in 2 KB of the heap (DEVUI_DB_QUEUE_FLASH_MAX: the NVS is shared with the key) */

extern const char ca_pem[] asm("_binary_ca_pem_start");

/* What a callback hands to the app's task: a copy, since what the SDK passes is valid during the callback only. */
typedef struct {
    enum { IT_INSERTED, IT_SUM, IT_ONLINE, IT_OFFLINE, IT_UNPAIRED } kind;
    uint8_t status;
    uint8_t result;
    bool queued;
    uint32_t retry_after_ms;
    char answer[ANSWER_CAP];
} item_t;

static QueueHandle_t queue;
static bool pairing_asked;
static uint32_t pairing_tried_ms = 0u - PAIRING_RETRY_MS;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void hand_over(int kind, const devui_db_result_t *r)
{
    static item_t it; /* the SDK's task only: off its stack */
    memset(&it, 0, sizeof it);
    it.kind = kind;
    it.status = r->status, it.result = r->result, it.queued = r->queued, it.retry_after_ms = r->retry_after_ms;
    if (r->answer != NULL) {
        size_t n = r->len < sizeof it.answer - 1 ? r->len : sizeof it.answer - 1;
        memcpy(it.answer, r->answer, n); /* not NUL-terminated in r */
    }
    (void)xQueueSend(queue, &it, 0); /* a result lost with the queue full is only not printed */
}

static void on_inserted(const devui_db_result_t *r, void *ctx)
{
    (void)ctx;
    hand_over(IT_INSERTED, r);
}

static void on_sum(const devui_db_result_t *r, void *ctx)
{
    (void)ctx;
    hand_over(IT_SUM, r);
}

static void on_event(const devui_event_t *ev, void *ctx)
{
    static item_t it;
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

/* One credit: through the queue, cloud or not. */
static void insert_credit(void)
{
    char record[48];
    esp_err_t r;
    (void)snprintf(record, sizeof record, "{\"valor\":%d}", CONFIG_BANCO_VALOR);
    r = devui_db_insert(DEVUI_DB_DEVICE, CONFIG_BANCO_TABELA, record, on_inserted, NULL);
    if (r != ESP_OK) {
        /* the queue full (ESP_ERR_NO_MEM), a table's name out of the rule, or the SDK stopped */
        ESP_LOGW(TAG, "devui_db_insert: %s", esp_err_to_name(r));
        return;
    }
    ESP_LOGI(TAG, "crédito de %d na fila (%s)", CONFIG_BANCO_VALOR,
             devui_status() == DEVUI_STATUS_ONLINE ? "online: vai já" : "offline: vai quando a conexão voltar");
}

/* The month's sum, in the zone of the menuconfig: from the 1st of this month to the 1st of the next (dates with no
 * hour are midnight in "tz"; the month is taken from the board's clock in UTC, which the SDK sets from the cloud's). */
static void sum_month(void)
{
    char query[256];
    time_t t = time(NULL);
    struct tm now;
    int y, m, ny, nm;
    esp_err_t r;
    gmtime_r(&t, &now);
    y = now.tm_year + 1900, m = now.tm_mon + 1;
    ny = m == 12 ? y + 1 : y, nm = m == 12 ? 1 : m + 1;
    (void)snprintf(query, sizeof query,
                   "{\"filter\":{\"ts\":{\"gte\":\"%04d-%02d-01\",\"lt\":\"%04d-%02d-01\"}},\"tz\":\"%s\","
                   "\"calc\":{\"total\":{\"sum\":\"valor\"},\"quantidade\":{\"count\":true}}}",
                   y, m, ny, nm, CONFIG_BANCO_FUSO);
    r = devui_db_aggregate(DEVUI_DB_DEVICE, CONFIG_BANCO_TABELA, query, on_sum, NULL);
    if (r != ESP_OK) {
        ESP_LOGW(TAG, "devui_db_aggregate: %s", esp_err_to_name(r)); /* offline: no queue for a read */
    }
}

static void print_result(const item_t *it)
{
    const char *what = it->kind == IT_INSERTED ? "crédito" : "soma do mês";
    switch (it->status) {
    case DEVUI_DB_OK:
        ESP_LOGI(TAG, "%s: %s%s", what, it->answer, it->queued ? " (pela fila)" : "");
        if (it->kind == IT_INSERTED) {
            sum_month(); /* after each credit the cloud took */
        }
        break;
    case DEVUI_DB_INVALID: ESP_LOGW(TAG, "%s: invalido: %s", what, it->answer); break;
    case DEVUI_DB_FORBIDDEN: ESP_LOGW(TAG, "%s: proibido (sem dono, ou a tabela não deixa)", what); break;
    case DEVUI_DB_NOT_FOUND:
        ESP_LOGW(TAG, "%s: nao_existe: declare a tabela \"%s\" no portal", what, CONFIG_BANCO_TABELA);
        break;
    case DEVUI_DB_QUOTA: ESP_LOGW(TAG, "%s: cota do plano", what); break;
    case DEVUI_DB_LIMIT: ESP_LOGW(TAG, "%s: limite: espere %lu ms", what, (unsigned long)it->retry_after_ms); break;
    case DEVUI_DB_UNAVAILABLE: ESP_LOGW(TAG, "%s: indisponivel (pode ter sido feito)", what); break;
    case DEVUI_DB_TOO_LARGE: ESP_LOGW(TAG, "%s: grande_demais", what); break;
    default: ESP_LOGW(TAG, "%s: erro (resultado %u)", what, (unsigned)it->result); break;
    }
}

static bool button_pressed(void)
{
#if CONFIG_BANCO_BUTTON_GPIO >= 0
    if (gpio_get_level((gpio_num_t)CONFIG_BANCO_BUTTON_GPIO) != 0) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(30)); /* the bounce */
    if (gpio_get_level((gpio_num_t)CONFIG_BANCO_BUTTON_GPIO) != 0) {
        return false;
    }
    while (gpio_get_level((gpio_num_t)CONFIG_BANCO_BUTTON_GPIO) == 0) {
        vTaskDelay(pdMS_TO_TICKS(20)); /* one credit per press: wait for the release */
    }
    return true;
#else
    return false;
#endif
}

static void app_task(void *arg)
{
    static item_t it;
    bool inserted_once = false;
    (void)arg;
    for (;;) {
        if (xQueueReceive(queue, &it, pdMS_TO_TICKS(50)) == pdTRUE) {
            if (it.kind == IT_INSERTED || it.kind == IT_SUM) {
                print_result(&it);
            } else if (it.kind == IT_ONLINE) {
                ESP_LOGI(TAG, "online");
                if (!inserted_once) {
                    inserted_once = true; /* once, when it first comes online */
                    insert_credit();
                }
            } else if (it.kind == IT_OFFLINE) {
                ESP_LOGW(TAG, "offline: os créditos esperam na fila, e o SDK reconecta sozinho");
            } else {
                pairing_asked = false;
            }
        }
        if (button_pressed()) {
            insert_credit();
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
#if CONFIG_BANCO_BUTTON_GPIO >= 0
    {
        const gpio_config_t button = {.pin_bit_mask = 1ULL << CONFIG_BANCO_BUTTON_GPIO,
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
    devui_on_event(on_event, NULL);
    esp_err_t r = devui_start(&cfg);
    ESP_LOGI(TAG, "devui_start: %s, device_id %s", esp_err_to_name(r), devui_device_id());
    /* the queue, after devui_start: the credits a restart left in the NVS come back here, and go when it is online */
#if CONFIG_BANCO_FILA_FLASH
    r = devui_db_queue(DEVUI_DB_QUEUE_FLASH, FILA_REGISTROS, FILA_BYTES);
#else
    r = devui_db_queue(DEVUI_DB_QUEUE_RAM, FILA_REGISTROS, FILA_BYTES);
#endif
    ESP_LOGI(TAG, "devui_db_queue: %s", esp_err_to_name(r));
}

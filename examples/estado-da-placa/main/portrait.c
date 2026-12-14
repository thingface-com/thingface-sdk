/* The portrait (estado.h): the whole state of the board as one JSON object, by the owner task, with its time. The time
 * is the board's: "hora" in ms since 1970 once the clock is valid (the SDK sets it at the first connection,
 * DEVUI_EV_CLOCK_SET; or the optional SNTP, wifi.c), else null; "uptime_ms" always. The page compares neither with its
 * own clock to call a portrait current: it uses when the portrait arrived (web/index.html). */

#include <inttypes.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "devui/devui_version.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "estado.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "retrato";

#define CLOCK_VALID_S 1700000000LL /* 2023-11: a clock below it was never set */

static const char *const OFFLINE_NAMES[] = {"?", "rede", "nuvem", "dispositivo", "silêncio", "envio_parado", "parada"};

/* The SDK's counters (estado.h): written by the event callback, read by the owner. 0 = never/offline. */
static atomic_uint online_at_ms, first_online_ms, reconnects, off_at_ms, off_code;
static atomic_int off_reason = -1;

bool sdk_online(uint32_t at_ms)
{
    unsigned none = 0, at = at_ms != 0 ? at_ms : 1u;
    atomic_store(&online_at_ms, at);
    if (atomic_compare_exchange_strong(&first_online_ms, &none, at)) {
        return true;
    }
    atomic_fetch_add(&reconnects, 1u);
    return false;
}

void sdk_offline(int reason, uint16_t close_code, uint32_t at_ms)
{
    atomic_store(&online_at_ms, 0u);
    atomic_store(&off_code, close_code);
    atomic_store(&off_at_ms, at_ms != 0 ? at_ms : 1u);
    atomic_store(&off_reason, reason);
}

const char *offline_reason_name(int reason)
{
    return reason >= 0 && reason < (int)(sizeof OFFLINE_NAMES / sizeof OFFLINE_NAMES[0]) ? OFFLINE_NAMES[reason] : "?";
}

int64_t unix_ms_now(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec >= CLOCK_VALID_S ? (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000 : 0;
}

static const char *reset_name(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON: return "ligada";
    case ESP_RST_EXT: return "pino externo";
    case ESP_RST_SW: return "esp_restart";
    case ESP_RST_PANIC: return "pânico";
    case ESP_RST_INT_WDT: return "watchdog de interrupção";
    case ESP_RST_TASK_WDT: return "watchdog de task";
    case ESP_RST_WDT: return "outro watchdog";
    case ESP_RST_DEEPSLEEP: return "volta do deep sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "SDIO";
    case ESP_RST_USB: return "USB";
    case ESP_RST_JTAG: return "JTAG";
    case ESP_RST_EFUSE: return "erro de eFuse";
    case ESP_RST_PWR_GLITCH: return "glitch de alimentação";
    case ESP_RST_CPU_LOCKUP: return "CPU travada";
    default: return "desconhecido";
    }
}

static const char *status_name(devui_status_t s)
{
    return s == DEVUI_STATUS_ONLINE ? "online" : s == DEVUI_STATUS_CONNECTING ? "conectando" : "parado";
}

static const char *ota_state_name(esp_ota_img_states_t s)
{
    switch (s) {
    case ESP_OTA_IMG_NEW: return "nova";
    case ESP_OTA_IMG_PENDING_VERIFY: return "a confirmar";
    case ESP_OTA_IMG_VALID: return "válida";
    case ESP_OTA_IMG_INVALID: return "inválida";
    case ESP_OTA_IMG_ABORTED: return "abortada";
    default: return "sem estado";
    }
}

/* A writer that never runs past cap: once full, it only counts, and portrait_json says it did not fit. */
typedef struct {
    char *b;
    size_t cap, n;
} out_t;

static void put(out_t *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(out_t *o, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(o->n < o->cap ? o->b + o->n : NULL, o->n < o->cap ? o->cap - o->n : 0, fmt, ap);
    va_end(ap);
    o->n += k > 0 ? (size_t)k : 0u;
}

/* A JSON string: the quotes, the backslash and the control characters escaped; up to max bytes of s (an SSID has no
 * terminator when it fills its 32 bytes). */
static void put_str(out_t *o, const char *s, size_t max)
{
    put(o, "\"");
    for (size_t i = 0; i < max && s[i] != '\0'; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            put(o, "\\%c", c);
        } else if (c < 0x20u) {
            put(o, "\\u%04x", c);
        } else {
            put(o, "%c", c);
        }
    }
    put(o, "\"");
}

static uint32_t stack_slack(const char *name)
{
    TaskHandle_t t = xTaskGetHandle(name);
    return t != NULL ? (uint32_t)uxTaskGetStackHighWaterMark(t) : 0u; /* bytes on the ESP-IDF */
}

int portrait_json(const owner_state_t *st, char *buf, size_t cap)
{
    out_t o = {.b = buf, .cap = cap};
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    const int64_t unix_ms = unix_ms_now();
    esp_chip_info_t chip;
    esp_chip_info(&chip);

    put(&o, "{\"retrato\":{\"seq\":%" PRIu32 ",\"periodo_s\":%d,\"uptime_ms\":%" PRIu32 ",", st->seq,
        CONFIG_EXAMPLE_ESTADO_PERIOD_S, now);
    if (unix_ms != 0) {
        put(&o, "\"hora\":%" PRId64 ",", unix_ms);
    } else {
        put(&o, "\"hora\":null,");
    }
    put(&o, "\"versao\":{\"app\":");
    put_str(&o, esp_app_get_description()->version, sizeof esp_app_get_description()->version);
    put(&o, ",\"sdk\":\"%s\",\"idf\":\"%s\",\"chip\":\"%s rev %d.%d\"},", devui_version(), esp_get_idf_version(),
        CONFIG_IDF_TARGET, chip.revision / 100, chip.revision % 100);
    put(&o, "\"reinicio\":\"%s\",", reset_name(esp_reset_reason()));

    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        esp_netif_ip_info_t ip = {0};
        esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (netif != NULL) {
            (void)esp_netif_get_ip_info(netif, &ip);
        }
        put(&o, "\"rede\":{\"ssid\":");
        put_str(&o, (const char *)ap.ssid, sizeof ap.ssid);
        put(&o, ",\"rssi\":%d,\"canal\":%u,\"ip\":\"" IPSTR "\"},", ap.rssi, (unsigned)ap.primary, IP2STR(&ip.ip));
    } else {
        put(&o, "\"rede\":null,");
    }

    put(&o,
        "\"heap\":{\"livre\":%u,\"minimo\":%u,\"maior_bloco\":%u,\"dma_livre\":%u,\"dma_minimo\":%u},",
        (unsigned)esp_get_free_heap_size(), (unsigned)esp_get_minimum_free_heap_size(),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));

    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
    if (run != NULL) {
        (void)esp_ota_get_state_partition(run, &ota_state);
    }
    put(&o, "\"ota\":{\"particao\":\"%s\",\"estado\":\"%s\"},", run != NULL ? run->label : "?",
        ota_state_name(ota_state));

    if (st->error[0] != '\0') {
        put(&o, "\"erro\":{\"texto\":");
        put_str(&o, st->error, sizeof st->error);
        put(&o, ",\"ha_s\":%" PRIu32 "},", (now - st->error_at_ms) / 1000u);
    } else {
        put(&o, "\"erro\":null,");
    }

    /* the SDK's portrait (T3.4) */
    const unsigned on_at = atomic_load(&online_at_ms);
    const int off = atomic_load(&off_reason);
    put(&o, "\"devui\":{\"estado\":\"%s\",", status_name(devui_status()));
    if (on_at != 0) {
        put(&o, "\"online_s\":%" PRIu32 ",", (now - on_at) / 1000u);
    }
    put(&o, "\"reconexoes\":%u,", atomic_load(&reconnects));
    if (off >= 0) {
        put(&o, "\"ultimo_offline\":{\"motivo\":\"%s\",\"codigo\":%u,\"ha_s\":%" PRIu32 "},",
            offline_reason_name(off), atomic_load(&off_code), (now - atomic_load(&off_at_ms)) / 1000u);
    } else {
        put(&o, "\"ultimo_offline\":null,");
    }
    put(&o, "\"folga_pilha\":%" PRIu32 ",\"folga_pilha_dona\":%" PRIu32 ",\"descartados\":%" PRIu32 "},",
        stack_slack("devui"), stack_slack("dona"), owner_dropped());

    put(&o, "\"brilho\":%d,\"brilho_hw\":%d}}", st->brightness, brightness_get());
    if (o.n >= cap) {
        return -1;
    }
    return (int)o.n;
}

void portrait_log(const owner_state_t *st)
{
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    char off[48] = "nenhum";
    const int reason = atomic_load(&off_reason);
    if (reason >= 0) {
        snprintf(off, sizeof off, "%s/%u há %us", offline_reason_name(reason), atomic_load(&off_code),
                 (unsigned)((now - atomic_load(&off_at_ms)) / 1000u));
    }
    ESP_LOGI(TAG, "devui estado=%s reconexões=%u último_offline=%s folga_pilha=%uB brilho=%d heap=%u uptime=%us",
             status_name(devui_status()), atomic_load(&reconnects), off, (unsigned)stack_slack("devui"),
             st->brightness, (unsigned)esp_get_free_heap_size(), (unsigned)(now / 1000u));
}

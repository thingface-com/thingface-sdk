/* The "Hora local" example (T23.2 of the time zone, spec devui.1 §13l, P83; README.md): the board prints the local time
 * in the zone of the account that owns it. The cloud sends the owner's preferences (DEVUI_EV_PREFS: the IANA zone, its
 * POSIX rule and the language) at each connection and again when the owner changes them in the portal; the SDK keeps
 * them in its NVS and, by default, applies the rule with setenv("TZ", ...) and tzset(), so localtime() and strftime()
 * here need nothing else. With no cloud, a boot reads the ones of the NVS (devui_get_prefs). The clock is the one the
 * SDK sets from the cloud's time (DEVUI_EV_CLOCK_SET), or the app's SNTP.
 *
 * The test build (sdkconfig.teste: CONFIG_DEVUI_TEST_HOOKS, no network) reads lines from the serial console, to
 * prove the zone on the board with no cloud (tools/hora_local_teste.py):
 *   prefs <time_zone> <posix_tz> <locale>   a PREFS handled as the cloud's (devui_test_prefs)
 *   quando <unix seconds>                   the local time of that instant, by localtime_r
 *   fuso                                    the preferences kept and the TZ in force
 *
 * The callbacks run in the SDK's task: they copy and queue. The app's task prints. */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "devui.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "exemplo_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#if CONFIG_DEVUI_TEST_HOOKS
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include "driver/usb_serial_jtag.h"
#else
#include "driver/uart.h"
#endif
#endif

static const char *TAG = "hora";

extern const char ca_pem[] asm("_binary_ca_pem_start");

typedef struct {
    enum { IT_PREFS, IT_ERASED, IT_ONLINE, IT_CLOCK } kind;
    devui_prefs_t prefs;
} item_t;

static QueueHandle_t queue;

static void on_event(const devui_event_t *ev, void *ctx)
{
    static item_t it; /* the SDK's task only: off its stack */
    (void)ctx;
    memset(&it, 0, sizeof it);
    switch (ev->type) {
    case DEVUI_EV_PREFS:
        if (ev->prefs != NULL) {
            it.kind = IT_PREFS;
            it.prefs = *ev->prefs;
        } else {
            it.kind = IT_ERASED; /* the limbo: the old owner's zone and language are gone */
        }
        break;
    case DEVUI_EV_ONLINE: it.kind = IT_ONLINE; break;
    case DEVUI_EV_CLOCK_SET: it.kind = IT_CLOCK; break;
    default: return;
    }
    (void)xQueueSend(queue, &it, 0);
}

/* Days since 1970-01-01 of a civil date (Howard Hinnant's days_from_civil). */
static long days_from_civil(long y, unsigned m, unsigned d)
{
    long era;
    unsigned yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}

/* "2026-11-10 09:00:00 -0300 (horário de verão: não)": the local time of t, and its offset from UTC computed from the
 * fields (newlib's struct tm has no tm_gmtoff). */
static void local_text(time_t t, char *out, size_t size)
{
    struct tm lt;
    long secs, off;
    localtime_r(&t, &lt);
    secs = days_from_civil(lt.tm_year + 1900L, (unsigned)lt.tm_mon + 1u, (unsigned)lt.tm_mday) * 86400L +
           lt.tm_hour * 3600L + lt.tm_min * 60L + lt.tm_sec;
    off = secs - (long)t;
    snprintf(out, size, "%04d-%02d-%02d %02d:%02d:%02d %c%02ld%02ld dst=%d", lt.tm_year + 1900, lt.tm_mon + 1,
             lt.tm_mday, lt.tm_hour, lt.tm_min, lt.tm_sec, off < 0 ? '-' : '+', labs(off) / 3600,
             (labs(off) % 3600) / 60, lt.tm_isdst > 0);
}

static void print_now(void)
{
    char text[64];
    devui_prefs_t p;
    time_t now = time(NULL);
    local_text(now, text, sizeof text);
    if (devui_get_prefs(&p) == ESP_OK) {
        ESP_LOGI(TAG, "hora local: %s (%s, idioma %s)", text, p.time_zone, p.locale);
    } else {
        ESP_LOGI(TAG, "hora local: %s (sem fuso da conta: o do firmware)", text);
    }
}

#if CONFIG_DEVUI_TEST_HOOKS
/* The test console (sdkconfig.teste). */
static size_t put_tlv(uint8_t *b, size_t at, uint8_t type, const char *v)
{
    size_t n = strlen(v);
    b[at] = type;
    b[at + 1] = (uint8_t)(n & 0xFFu);
    b[at + 2] = (uint8_t)(n >> 8);
    memcpy(b + at + 3, v, n);
    return at + 3 + n;
}

static void console_line(char *line)
{
    char *cmd = strtok(line, " \r\n");
    if (cmd == NULL) {
        return;
    }
    if (strcmp(cmd, "prefs") == 0) {
        char *tz = strtok(NULL, " \r\n"), *px = strtok(NULL, " \r\n"), *lc = strtok(NULL, " \r\n");
        uint8_t b[3 * 3 + 64 + 64 + 35];
        size_t n = 0;
        esp_err_t r;
        if (tz == NULL || px == NULL || lc == NULL || strlen(tz) > 64 || strlen(px) > 64 || strlen(lc) > 35) {
            printf("TESTE prefs uso: prefs <time_zone> <posix_tz> <locale>\n");
            return;
        }
        n = put_tlv(b, n, 0x9B, tz);
        n = put_tlv(b, n, 0x9C, px);
        n = put_tlv(b, n, 0x9D, lc);
        r = devui_test_prefs(b, n);
        printf("TESTE prefs %s %s\n", r == ESP_OK ? "aceito" : "recusado", esp_err_to_name(r));
    } else if (strcmp(cmd, "quando") == 0) {
        char *v = strtok(NULL, " \r\n");
        char text[64];
        time_t t;
        if (v == NULL) {
            return;
        }
        t = (time_t)strtoll(v, NULL, 10);
        local_text(t, text, sizeof text);
        printf("TESTE quando %lld %s\n", (long long)t, text);
    } else if (strcmp(cmd, "fuso") == 0) {
        devui_prefs_t p;
        const char *tz = getenv("TZ");
        if (devui_get_prefs(&p) == ESP_OK) {
            printf("TESTE fuso %s %s %s TZ=%s\n", p.time_zone, p.posix_tz, p.locale, tz != NULL ? tz : "-");
        } else {
            printf("TESTE fuso - - - TZ=%s\n", tz != NULL ? tz : "-");
        }
    }
    fflush(stdout);
}

static void console_task(void *arg)
{
    static char line[256];
    size_t n = 0;
    (void)arg;
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    usb_serial_jtag_driver_config_t jc = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&jc));
#else
    ESP_ERROR_CHECK(uart_driver_install(CONFIG_ESP_CONSOLE_UART_NUM, 1024, 0, 0, NULL, 0));
#endif
    printf("TESTE pronta\n");
    fflush(stdout);
    for (;;) {
        uint8_t c;
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
        int got = usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY);
#else
        int got = uart_read_bytes(CONFIG_ESP_CONSOLE_UART_NUM, &c, 1, portMAX_DELAY);
#endif
        if (got != 1) {
            continue;
        }
        if (c == '\n' || c == '\r') {
            line[n] = '\0';
            console_line(line);
            n = 0;
        } else if (n < sizeof line - 1) {
            line[n++] = (char)c;
        }
    }
}
#endif

static void app_task(void *arg)
{
    item_t it;
    (void)arg;
    for (;;) {
        if (xQueueReceive(queue, &it, pdMS_TO_TICKS(CONFIG_HORA_INTERVALO_S * 1000)) != pdTRUE) {
            print_now(); /* every CONFIG_HORA_INTERVALO_S seconds */
            continue;
        }
        switch (it.kind) {
        case IT_PREFS:
            /* the SDK applied posix_tz already (devui_config_t.manual_tz off): localtime() is in the zone */
            ESP_LOGI(TAG, "fuso da conta: %s (regra %s), idioma %s", it.prefs.time_zone, it.prefs.posix_tz,
                     it.prefs.locale);
            print_now();
            break;
        case IT_ERASED:
            ESP_LOGW(TAG, "a placa ficou sem dono: o fuso volta ao do firmware");
            print_now();
            break;
        case IT_ONLINE: ESP_LOGI(TAG, "online"); break;
        case IT_CLOCK: print_now(); break; /* the clock came from the cloud */
        }
    }
}

void app_main(void)
{
    devui_prefs_t p;
    esp_err_t r;
    ESP_ERROR_CHECK(nvs_flash_init());
    queue = xQueueCreate(4, sizeof(item_t));
    if (queue == NULL || xTaskCreate(app_task, "app", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para a fila ou a task do app");
        abort();
    }
#if CONFIG_HORA_REDE
    exemplo_wifi_start(); /* before devui_start: the key is born with the radio on (scope §6.12) */
#else
    /* no radio, but the network stack and the event loop the SDK waits on (it never gets an IP here) */
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_LOGW(TAG, "sem rede (CONFIG_HORA_REDE desligado): só as preferências guardadas e o console de teste");
#endif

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
    r = devui_start(&cfg);
    ESP_LOGI(TAG, "devui_start: %s, device_id %s", esp_err_to_name(r), devui_device_id());
    /* what the NVS kept from an earlier connection: the SDK applied it at devui_start */
    if (devui_get_prefs(&p) == ESP_OK) {
        ESP_LOGI(TAG, "fuso guardado: %s (regra %s), idioma %s", p.time_zone, p.posix_tz, p.locale);
    } else {
        ESP_LOGI(TAG, "ainda sem as preferências da conta (a placa nunca falou com a nuvem com dono)");
    }
    print_now();
#if CONFIG_DEVUI_TEST_HOOKS
    if (xTaskCreate(console_task, "teste", 4096, NULL, 3, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sem memória para o console de teste");
    }
#endif
}

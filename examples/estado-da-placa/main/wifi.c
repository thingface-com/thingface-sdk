/* The app's Wi-Fi, station mode: the menuconfig's network when it has an SSID (written over the NVS), else the one
 * the Wi-Fi driver kept in the NVS (examples/led's Improv, or an earlier firmware). When the network drops, the board
 * joins again after a wait that doubles from 1 s to 30 s, drawn from the upper half (as examples/led), and the owner
 * task keeps the reason as the last error. */

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "estado.h"

static const char *TAG = "wifi";
static esp_timer_handle_t retry_timer;
static uint32_t failures;

static void join(void *arg)
{
    (void)arg;
    (void)esp_wifi_connect();
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        join(NULL);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *e = (const wifi_event_sta_disconnected_t *)data;
        uint32_t top = failures >= 5u ? 30000u : 1000u << failures;
        uint32_t ms = top - esp_random() % (top / 2u + 1u);
        failures = failures < 100u ? failures + 1u : failures;
        ESP_LOGW(TAG, "sem rede (motivo %u): nova tentativa em %u ms", (unsigned)e->reason, (unsigned)ms);
        item_t it = {.kind = ITEM_WIFI, .result = e->reason, .at_ms = (uint32_t)(esp_timer_get_time() / 1000)};
        (void)owner_post(&it);
        (void)esp_timer_stop(retry_timer);
        (void)esp_timer_start_once(retry_timer, (uint64_t)ms * 1000u);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = (const ip_event_got_ip_t *)data;
        failures = 0;
        ESP_LOGI(TAG, "IP " IPSTR, IP2STR(&e->ip_info.ip));
    }
}

void wifi_start(void)
{
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    wifi_config_t sta = {0};
    const esp_timer_create_args_t retry = {.callback = join, .name = "wifi_retry"};
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_timer_create(&retry, &retry_timer));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    if (CONFIG_EXAMPLE_WIFI_SSID[0] != '\0') {
        strlcpy((char *)sta.sta.ssid, CONFIG_EXAMPLE_WIFI_SSID, sizeof sta.sta.ssid);
        strlcpy((char *)sta.sta.password, CONFIG_EXAMPLE_WIFI_PASSWORD, sizeof sta.sta.password);
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
        ESP_LOGI(TAG, "rede do menuconfig: %s", CONFIG_EXAMPLE_WIFI_SSID);
    } else if (esp_wifi_get_config(WIFI_IF_STA, &sta) == ESP_OK && sta.sta.ssid[0] != 0u) {
        ESP_LOGI(TAG, "rede gravada: %.*s", (int)strnlen((const char *)sta.sta.ssid, sizeof sta.sta.ssid),
                 (const char *)sta.sta.ssid);
    } else {
        ESP_LOGW(TAG, "sem rede: nem no menuconfig, nem gravada (grave uma pelo Improv do examples/led)");
    }
    ESP_ERROR_CHECK(esp_wifi_start());
    if (CONFIG_EXAMPLE_SNTP_SERVER[0] != '\0') { /* optional: the SDK sets the clock at the first connection */
        esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_EXAMPLE_SNTP_SERVER);
        esp_err_t r = esp_netif_sntp_init(&sc);
        ESP_LOGI(TAG, "SNTP %s: %s", CONFIG_EXAMPLE_SNTP_SERVER, esp_err_to_name(r));
    }
}

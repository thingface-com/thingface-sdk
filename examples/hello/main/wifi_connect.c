/* The app's Wi-Fi for the hello world (scope §6.3: "o Wi-Fi é do app"): station mode with the SSID of the
 * menuconfig, retried for good; it returns once the radio is on (the key is born with it, scope §6.12) and waits at
 * most HELLO_WIFI_WAIT_MS for the first IP. The SDK reacts to the IP by itself, so a late one is no problem. */

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#define HELLO_WIFI_WAIT_MS 15000

static const char *TAG = "hello";
static EventGroupHandle_t got_ip;

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = (const ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "IP " IPSTR, IP2STR(&e->ip_info.ip));
        xEventGroupSetBits(got_ip, 1);
    }
}

void wifi_connect(void)
{
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    wifi_config_t sta = {0};
    got_ip = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL));
    strncpy((char *)sta.sta.ssid, CONFIG_HELLO_WIFI_SSID, sizeof sta.sta.ssid);
    strncpy((char *)sta.sta.password, CONFIG_HELLO_WIFI_PASSWORD, sizeof sta.sta.password);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
    ESP_ERROR_CHECK(esp_wifi_start());
    if (xEventGroupWaitBits(got_ip, 1, pdFALSE, pdTRUE, pdMS_TO_TICKS(HELLO_WIFI_WAIT_MS)) == 0) {
        ESP_LOGW(TAG, "sem IP em %d ms: o SDK conecta quando ele vier", HELLO_WIFI_WAIT_MS);
    }
}

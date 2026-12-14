/* The app's Wi-Fi, station mode. The network is the menuconfig's (sdkconfig.local) when it has an SSID; with none, the
 * one the Wi-Fi driver kept in the NVS, which is Improv's (improv.c): an empty menuconfig must never erase it. With
 * neither, the radio still starts (the key needs it, scope §6.12) and the SDK waits for an IP until Improv gives one.
 * When the network drops, or an attempt fails, the board joins again after a wait that grows (wifi_policy.c). */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "soc/soc_caps.h"

#include "controls.h"
#include "wifi_policy.h"

static const char *TAG = "wifi";
static esp_timer_handle_t retry_timer;
static uint32_t failures; /* attempts failed in a row since the last IP; touched only by the default event loop */
static volatile bool associated; /* joined to the AP, with or without an IP yet */

static bool has_ssid(void) /* now: Improv may have given one since the boot */
{
    wifi_config_t c;
    return esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0] != 0u;
}

static void join(void *arg)
{
    (void)arg;
    /* never while joined: the driver would leave the AP to join again. While joining (Improv's own call), the driver
     * refuses ("sta is connecting"), harmless. */
    if (!associated && has_ssid()) {
        (void)esp_wifi_connect();
    }
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        join(NULL);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        associated = true;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        /* the SDK reacts to the IP, never to the Wi-Fi itself: joining again is the app's */
        const wifi_event_sta_disconnected_t *e = (const wifi_event_sta_disconnected_t *)data;
        uint32_t ms = wifi_policy_retry_ms(failures, esp_random());
        associated = false;
        failures = failures < UINT32_MAX ? failures + 1u : failures;
        ESP_LOGW(TAG, "sem rede (motivo %u): nova tentativa em %u ms", (unsigned)e->reason, (unsigned)ms);
        (void)esp_timer_stop(retry_timer); /* one pending attempt at most */
        (void)esp_timer_start_once(retry_timer, (uint64_t)ms * 1000u);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = (const ip_event_got_ip_t *)data;
        failures = 0;
        (void)esp_timer_stop(retry_timer);
        ESP_LOGI(TAG, "IP " IPSTR, IP2STR(&e->ip_info.ip));
    }
}

void wifi_start(void)
{
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    wifi_config_t sta = {0};
    const esp_timer_create_args_t retry = {.callback = join, .name = "wifi_retry"};
    wifi_src_t src;
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_timer_create(&retry, &retry_timer));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    (void)esp_wifi_get_config(WIFI_IF_STA, &sta); /* what the driver loaded from its NVS (Improv's network) */
    src = wifi_policy_source(CONFIG_EXAMPLE_WIFI_SSID, sta.sta.ssid);
    if (src == WIFI_SRC_MENUCONFIG) { /* written over the NVS: the menuconfig wins at every boot */
        memset(&sta, 0, sizeof sta);
        strncpy((char *)sta.sta.ssid, CONFIG_EXAMPLE_WIFI_SSID, sizeof sta.sta.ssid);
        strncpy((char *)sta.sta.password, CONFIG_EXAMPLE_WIFI_PASSWORD, sizeof sta.sta.password);
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
        ESP_LOGI(TAG, "rede do menuconfig: %s", CONFIG_EXAMPLE_WIFI_SSID);
    } else if (src == WIFI_SRC_STORED) {
        ESP_LOGI(TAG, "rede gravada (Improv): %.*s", (int)strnlen((const char *)sta.sta.ssid, sizeof sta.sta.ssid),
                 (const char *)sta.sta.ssid);
    } else {
        ESP_LOGW(TAG, "sem rede: nem no menuconfig, nem gravada; mande uma pelo Improv");
    }
#if CONFIG_DEVUI_TEST_HOOKS && SOC_WIFI_HE_SUPPORT
    /* F1 T2.13: no_11ax keeps the C6 off 802.11ax (HE), to tell its link apart from the rest. The Wi-Fi driver keeps
     * the protocol in its NVS, so it is written at every boot: without the key, back to the default with HE. */
    ESP_ERROR_CHECK(esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N |
                                                           (ctl.no_11ax ? 0 : WIFI_PROTOCOL_11AX)));
    if (ctl.no_11ax) {
        ESP_LOGI(TAG, "802.11ax desligado: b/g/n (F1 T2.13)");
    }
#endif
    ESP_ERROR_CHECK(esp_wifi_start());
#if CONFIG_DEVUI_TEST_HOOKS
    if (ctl.ps_none) { /* T7.11: the IDF's default is WIFI_PS_MIN_MODEM */
        ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
        ESP_LOGI(TAG, "economia do Wi-Fi desligada (T7.11)");
    }
#endif
    {
        wifi_ps_type_t ps; /* read back, so every log says which power save the run had */
        if (esp_wifi_get_ps(&ps) == ESP_OK) {
            ESP_LOGI(TAG, "economia do Wi-Fi: %s", ps == WIFI_PS_NONE        ? "WIFI_PS_NONE"
                                                   : ps == WIFI_PS_MIN_MODEM ? "WIFI_PS_MIN_MODEM"
                                                                             : "WIFI_PS_MAX_MODEM");
        }
    }
}

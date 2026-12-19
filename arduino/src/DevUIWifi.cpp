/* DevUIWifi (DevUIWifi.h) over the ESP-IDF component devui_wifi (devui_wifi_arduino.c compiles it). This object and its
 * file are linked only when a sketch names DevUIWifi. */
#include "DevUIWifi.h"

#if !defined(ARDUINO_ARCH_ESP8266)
#include "soc/soc_caps.h"
#endif

/* the chips with their own Wi-Fi (devui_wifi_arduino.c compiles the module only for them) */
#if !defined(ARDUINO_ARCH_ESP8266) && SOC_WIFI_SUPPORTED
#define DEVUI_WIFI_HERE 1
#include <WiFi.h>
#else
#define DEVUI_WIFI_HERE 0
#endif

DevUIWifiClass DevUIWifi;

#if DEVUI_WIFI_HERE

esp_err_t DevUIWifiClass::begin(const char *product, const char *prefix, devui_wifi_setup_cb_t onSetup, void *ctx,
                                devui_wifi_pass_mode_t passMode, uint32_t openAfterMs)
{
    /* the core's Wi-Fi first: its event loop, its netifs (WIFI_STA_DEF, WIFI_AP_DEF) and the driver, which keeps the
     * network in its NVS (persistent, the core's default); the reconnection is the SDK's from now on (decision D2) */
    WiFi.persistent(true);
    WiFi.setAutoReconnect(false);
    if (!WiFi.mode(WIFI_STA)) {
        return ESP_FAIL;
    }
    devui_wifi_setup_config_t c = DEVUI_WIFI_SETUP_DEFAULT(product, prefix, onSetup, ctx);
    c.pass_mode = passMode;
    c.open_after_ms = openAfterMs;
    return devui_wifi_setup_start(&c);
}

void DevUIWifiClass::onEvent(const devui_event_t *ev)
{
    devui_wifi_setup_on_event(ev);
}

esp_err_t DevUIWifiClass::open()
{
    return devui_wifi_setup_open();
}

esp_err_t DevUIWifiClass::close()
{
    return devui_wifi_setup_close();
}

esp_err_t DevUIWifiClass::forget()
{
    return devui_wifi_setup_forget();
}

esp_err_t DevUIWifiClass::join(const char *ssid, const char *pass)
{
    return devui_wifi_setup_join(ssid, pass);
}

bool DevUIWifiClass::isOpen()
{
    return devui_wifi_setup_is_open();
}

esp_err_t DevUIWifiClass::credentials(char *ssid, char *pass)
{
    return devui_wifi_setup_credentials(ssid, pass);
}

#else /* the ESP8266, a P4: no devui_wifi */

esp_err_t DevUIWifiClass::begin(const char *, const char *, devui_wifi_setup_cb_t, void *, devui_wifi_pass_mode_t,
                                uint32_t)
{
    return ESP_ERR_NOT_SUPPORTED;
}

void DevUIWifiClass::onEvent(const devui_event_t *)
{
}

esp_err_t DevUIWifiClass::open()
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t DevUIWifiClass::close()
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t DevUIWifiClass::forget()
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t DevUIWifiClass::join(const char *, const char *)
{
    return ESP_ERR_NOT_SUPPORTED;
}

bool DevUIWifiClass::isOpen()
{
    return false;
}

esp_err_t DevUIWifiClass::credentials(char *, char *)
{
    return ESP_ERR_NOT_SUPPORTED;
}

#endif

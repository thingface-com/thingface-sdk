/* The "Estado da placa" example (F1 T3.5, scope §17.2): the board's state on a page, from outside the network (version,
 * uptime, the last reset's reason, the network, the heap, the OTA slot, the last error and the SDK's portrait of
 * T3.4), each portrait with its time; and the LED's brightness by absolute value, "done" on the page only after the
 * owner task applied it and answered (D8). The callbacks below only copy and queue (estado.h); owner.c does the rest. */

#include <string.h>

#include "devui.h"
#include "devui_bundle.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "estado.h"
#include "nvs_flash.h"

extern const char ca_pem[] asm("_binary_ca_pem_start");

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* The SDK's task: copy, queue, return. The ACK of a send with ack: 'device' goes when this returns, so the page's
 * "done" waits for the answer of the owner task instead (a request), never for this ACK. */
static void on_msg(const devui_msg_t *m, void *ctx)
{
    (void)ctx;
    item_t it = {.kind = ITEM_MSG,
                 .flags = m->flags,
                 .session = m->session,
                 .id = m->id,
                 .conn = m->conn,
                 .app_conn = owner_conn(),
                 .at_ms = now_ms()};
    it.value = (int16_t)brightness_parse(m->data, m->len);
    (void)owner_post(&it);
}

static void on_event(const devui_event_t *ev, void *ctx)
{
    (void)ctx;
    item_t it = {.kind = ITEM_EVENT,
                 .ev = (uint8_t)ev->type,
                 .role = ev->role,
                 .result = ev->result,
                 .reopened = ev->reopened,
                 .session = ev->session,
                 .close_code = ev->close_code,
                 .ttl_s = ev->pair_ttl_s,
                 .at_ms = now_ms()};
    if (ev->type == DEVUI_EV_ONLINE) { /* the SDK's counters: atomic, here (estado.h) */
        it.result = sdk_online(it.at_ms) ? 1u : 0u;
    } else if (ev->type == DEVUI_EV_OFFLINE) {
        sdk_offline(ev->result, ev->close_code, it.at_ms);
        owner_conn_end(); /* the messages still queued were of the connection that ended */
    } else if (ev->type == DEVUI_EV_PAIR_CODE) { /* the pointers live only during the callback: copied */
        if (ev->pair_code != NULL) {
            memcpy(it.code, ev->pair_code, 8);
        }
        if (ev->pair_url != NULL) {
            strlcpy(it.url, ev->pair_url, sizeof it.url);
        }
    }
    (void)owner_post(&it);
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    brightness_init();
    owner_start(); /* before the Wi-Fi and the SDK, whose events it takes */
    wifi_start();  /* before devui_start: the key is born with the radio on (scope §6.12) */
    serial_start();

    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    cfg.bundle = devui_bundle, cfg.bundle_size = devui_bundle_size;
    cfg.manifest = devui_manifest, cfg.manifest_size = devui_manifest_size;
    cfg.fw_version = esp_app_get_description()->version;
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
    ESP_LOGI("estado", "devui_start: %s, device_id %s", esp_err_to_name(r), devui_device_id());
}

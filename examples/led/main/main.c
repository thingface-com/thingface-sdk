/* The LED example of the F0 (T4.4): the page sends {"led":true} or {"led":false}, the absolute state, never a toggle
 * (D8); the device sets the board's LED (led.c) and tells every tab its state. The Wi-Fi is the app's (wifi.c). In the
 * limbo, the pairing code goes to the serial (F1 T2.6). Improv gives the Wi-Fi over the serial (F1 T2.17) and, with
 * CONFIG_EXAMPLE_IMPROV_BLE, over the BLE, which also gives the pairing code while there is no owner (F2 T12.2).
 * With CONFIG_DEVUI_TEST_HOOKS, the test controls of controls.c are read from the NVS at boot. */

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "controls.h"
#include "devui.h"
#include "improv.h"

#if CONFIG_DEVUI_TEST_HOOKS && !CONFIG_EXAMPLE_IMPROV
#error "the test controls are read from the serial by improv.c: turn EXAMPLE_IMPROV on"
#endif
#include "devui_bundle.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "soc/soc_caps.h"

void wifi_start(void);

#if CONFIG_EXAMPLE_FACTORY_VIRTUAL_PROVISION
#if !CONFIG_EFUSE_VIRTUAL
#error "EXAMPLE_FACTORY_VIRTUAL_PROVISION writes an eFuse key: only with CONFIG_EFUSE_VIRTUAL, never a real one"
#endif
#include "esp_efuse.h"
#include "esp_random.h"
/* The test setup plays the manufacturer (F3 T5.1, DP7): a key in the VIRTUAL eFuse block the SDK reads, once. Never in a
 * product, and never a real eFuse: the build refuses this without CONFIG_EFUSE_VIRTUAL. */
static void factory_virtual_provision(void)
{
#if CONFIG_DEVUI_FACTORY_ID_HMAC
    const esp_efuse_block_t blk = (esp_efuse_block_t)(EFUSE_BLK_KEY0 + CONFIG_DEVUI_FACTORY_HMAC_KEY_ID);
    const esp_efuse_purpose_t purpose = ESP_EFUSE_KEY_PURPOSE_HMAC_UP;
#else
    const esp_efuse_block_t blk = (esp_efuse_block_t)(EFUSE_BLK_KEY0 + CONFIG_DEVUI_FACTORY_ECDSA_KEY_ID);
    const esp_efuse_purpose_t purpose = ESP_EFUSE_KEY_PURPOSE_ECDSA_KEY;
#endif
    uint8_t key[32];
    esp_err_t r;
    if (esp_efuse_get_key_purpose(blk) != ESP_EFUSE_KEY_PURPOSE_USER || !esp_efuse_key_block_unused(blk)) {
        ESP_LOGI("led", "eFuse virtual: KEY%d já tem propósito %d; nada gravado", (int)(blk - EFUSE_BLK_KEY0),
                 (int)esp_efuse_get_key_purpose(blk));
        return;
    }
    esp_fill_random(key, sizeof key); /* after wifi_start: the radio is on */
    key[31] &= 0x7f; /* ECDSA, little endian: below 2^255, so below the order of P-256 */
    r = esp_efuse_write_key(blk, purpose, key, sizeof key);
    memset(key, 0, sizeof key);
    ESP_LOGW("led", "eFuse VIRTUAL: chave de fábrica de teste gravada em KEY%d, propósito %d: %s",
             (int)(blk - EFUSE_BLK_KEY0), (int)purpose, esp_err_to_name(r));
}
#endif
void led_init(void);
void led_set(bool on);
extern const char ca_pem[] asm("_binary_ca_pem_start");

static bool led;
static bool pairing_asked; /* devui_pair_begin once per limbo: the SDK keeps the code alive by itself. A code born
                            * before (Improv's, improv.c) counts: a second one would kill the link Improv gave. */

#if !SOC_WIFI_SUPPORTED
/* A chip with no radio of its own (the P4, whose Wi-Fi is the C6's): the key is born from the SAR ADC with
 * bootloader_random_enable(), and the app's ADC readings must pause around it (scope §6.12). This example reads no
 * ADC, so there is nothing to pause; an app that reads one (a battery) stops and restarts it here. */
static void adc_hold(bool hold, void *ctx)
{
    (void)ctx;
    ESP_LOGI("led", "adc_hold(%s): o exemplo não lê o ADC", hold ? "true" : "false");
}
#endif

static void tell(uint16_t session) /* the whole state, so a tab that opens late is right at once (D20) */
{
    char b[16];
    int n = snprintf(b, sizeof b, "{\"led\":%s}", led ? "true" : "false");
    uint32_t state = DEVUI_STATE; /* the page sees meta.state (D20, F1 T2.7) */
#if CONFIG_DEVUI_TEST_HOOKS
    state = ctl.no_state ? 0u : state; /* the control of T2.7: the same message without the flag */
#endif
    devui_send(session, b, (size_t)n, DEVUI_TEXT | state);
}

static void on_msg(const devui_msg_t *m, void *ctx)
{
#if CONFIG_DEVUI_TEST_HOOKS
    if (m->session == 0) { /* the port's pump (cb_pump, item 13 of 15/10): no page sent it */
        return;
    }
    if (ctl.slow_cb_ms > 0) { /* a slow callback, each one shorter than the Task WDT: a burst must not trigger it */
        ESP_LOGI("led", "callback lento: %d ms (%u B)", ctl.slow_cb_ms, (unsigned)m->len);
        vTaskDelay(pdMS_TO_TICKS(ctl.slow_cb_ms));
        /* and it sends nothing: a send takes the SDK's task out of the Task WDT and back (wdt_pause), which feeds it,
         * and would hide a burst that only the feeding after each event keeps under the watchdog's time */
        return;
    }
#endif
    if (m->flags & DEVUI_REQUEST) { /* a question of the page: echoed back, so it never ends in TIMEOUT */
#if CONFIG_EXAMPLE_LOCAL
        /* the local password (F3 T9.1): to the owner's tab in the cloud only, never to a local tab nor to a machine */
        static const char ask[] = "{\"senha_local\":true}";
        if (m->len == sizeof ask - 1 && memcmp(m->data, ask, sizeof ask - 1) == 0) {
            devui_session_info_t si;
            char pw[DEVUI_LOCAL_SECRET_SIZE], b[48];
            bool owner = devui_session_info(m->session, &si) == ESP_OK && si.role == 1 && si.kind == DEVUI_SESSION_BROWSER;
            int n = owner && devui_local_secret(pw, sizeof pw) == ESP_OK
                        ? snprintf(b, sizeof b, "{\"senha_local\":\"%s\"}", pw)
                        : snprintf(b, sizeof b, "{\"erro\":\"proibido\"}");
            devui_reply(m, b, (size_t)n);
            return;
        }
#endif
        devui_reply(m, m->data, m->len);
        return;
    }
    if (m->len > 8 && memcmp(m->data, "{\"led\":", 7) == 0) { /* {"led":true} or {"led":false} */
        led = m->data[7] == 't';
    }
    led_set(led);
    ESP_LOGI("led", "LED %s pela página", led ? "aceso" : "apagado");
    tell(DEVUI_ALL);
    /* the change goes to the device's events in the portal (F3 T2.1): the cloud dates it and says who had the page
     * open; the device says only what happened. A cloud that does not take it answers ESP_ERR_NOT_SUPPORTED. */
    esp_err_t a = devui_audit(led ? "LED aceso pela página" : "LED apagado pela página");
    if (a != ESP_OK) {
        ESP_LOGI("led", "evento de negócio não registrado: %s", esp_err_to_name(a));
    }
}

static void on_event(const devui_event_t *ev, void *ctx)
{
    switch (ev->type) {
    case DEVUI_EV_SESSION_OPEN:
        tell(ev->session);
        break;
    case DEVUI_EV_ONLINE: /* the owner is known now: with one, the SDK refuses */
        if (!pairing_asked) {
            esp_err_t r = devui_pair_begin();
            pairing_asked = r == ESP_OK || r == DEVUI_ERR_HAS_OWNER;
            if (r == DEVUI_ERR_HAS_OWNER) {
                ESP_LOGI("led", "pareamento: a placa já tem dono");
#if CONFIG_EXAMPLE_IMPROV || CONFIG_EXAMPLE_IMPROV_BLE
                improv_core_set_owned(true); /* no code to give; the BLE goes off at the window's end (improv_ble.c) */
#endif
            } else if (r != ESP_OK) {
                ESP_LOGW("led", "pareamento: devui_pair_begin %s", esp_err_to_name(r));
            }
        }
        break;
    case DEVUI_EV_PAIR_CODE: /* the code itself the SDK logs: "devui: pair code XXXX-XXXX ttl=NNN" (F2 T12.9e) */
        pairing_asked = true;
        if (ev->pair_url != NULL) {
            ESP_LOGI("led", "ou abra %s", ev->pair_url);
        }
        break;
    case DEVUI_EV_PAIR_CODE_ACCEPTED: /* the cloud has the code: Improv's URL and the BLE's characteristic go now */
        ESP_LOGI("led", "a nuvem tem o código (%u s restantes)", (unsigned)ev->pair_ttl_s);
        break;
    case DEVUI_EV_PAIR_BUTTON:
        ESP_LOGI("led", "pareamento pelo botão: o portal pede os apertos por %u s", (unsigned)ev->pair_ttl_s);
        break;
    case DEVUI_EV_PAIRED:
        ESP_LOGI("led", "pareada: a placa tem dono");
        break;
    case DEVUI_EV_UNPAIRED: /* unlinked, or a reset: a new code at the next connection in the limbo */
        pairing_asked = false;
        ESP_LOGI("led", "sem dono");
#if CONFIG_EXAMPLE_IMPROV_BLE
        if (improv_ble_off_for_good()) { /* its memory is heap now: no BLE until the next boot (improv_ble.c) */
            ESP_LOGW("led", "o BLE já desligou neste boot: o pareamento pelo BLE volta ao reiniciar a placa; até lá, "
                            "pelo código que o SDK põe no log ou pelo botão do portal");
        }
#endif
        break;
    case DEVUI_EV_OWNER_CHANGED: /* F2 T6.2: the example keeps nothing of the owner (the LED is the board's) */
        ESP_LOGI("led", "troca de dono: geração %lu", (unsigned long)ev->owner_gen);
        break;
    case DEVUI_EV_CLOCK_SET: /* the clock was invalid: the SDK set it from the server's time (no SNTP needed) */
        ESP_LOGI("led", "relógio acertado pela nuvem: %lld s desde 1970", (long long)time(NULL));
        break;
    case DEVUI_EV_TRUST_ORDER: /* F2 T10.3: the SDK applies it; a product tells the owner of a PENDING one */
        ESP_LOGI("led", "ordem de confiança: evento %u, tipo %u, motivo %u, sequência %lu", (unsigned)ev->order_event,
                 (unsigned)ev->order_kind, (unsigned)ev->order_reason, (unsigned long)ev->order_seq);
        break;
    default:
        break;
    }
#if CONFIG_EXAMPLE_IMPROV || CONFIG_EXAMPLE_IMPROV_BLE
    improv_core_on_event(ev); /* the redirect URL of Improv (the code and the base of the cloud) and the code itself */
#endif
#if CONFIG_DEVUI_TEST_HOOKS
    controls_on_event(ev);
#endif
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
#if CONFIG_DEVUI_TEST_HOOKS
    controls_load();
#endif
    led_init(); /* blinks 3 times */
#if CONFIG_DEVUI_TEST_HOOKS
    if (!ctl.no_radio) { /* control of T4.3: with no key yet, the SDK must refuse to create one (scope §6.12) */
        wifi_start();
    }
#else
    wifi_start(); /* before devui_start: the key is born with the radio on (scope §6.12) */
#endif
#if CONFIG_EXAMPLE_IMPROV
    improv_start(); /* the serial: Improv, and the test controls' lines */
#endif
#if CONFIG_EXAMPLE_IMPROV_BLE
    improv_ble_start(); /* the BLE: Improv, and the pairing code while the board has no owner (F2 T12.2) */
#endif

#if CONFIG_EXAMPLE_FACTORY_VIRTUAL_PROVISION
    factory_virtual_provision();
#endif
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    cfg.bundle = devui_bundle, cfg.bundle_size = devui_bundle_size;
    cfg.manifest = devui_manifest, cfg.manifest_size = devui_manifest_size;
    cfg.fw_version = esp_app_get_description()->version; /* shown at pairing (F1 T9.3) */
    /* the gateway of sdkconfig.local and the roots of main/ca.pem, when there are any: only in the development build
     * (sdkconfig.dev). A release build, the default, goes to the service with the production roots, and devui_start
     * refuses any other host or roots */
    if (CONFIG_EXAMPLE_GATEWAY_HOST[0] != '\0') {
        cfg.host = CONFIG_EXAMPLE_GATEWAY_HOST, cfg.port = CONFIG_EXAMPLE_GATEWAY_PORT;
    }
    if (ca_pem[0] != '\0') {
        cfg.ca_pem = ca_pem;
    }
    if (CONFIG_EXAMPLE_PROJECT_KEY[0] != '\0') { /* the product's public key: the button needs it (F1 T6.3) */
        cfg.project_key = CONFIG_EXAMPLE_PROJECT_KEY;
    }
    if (CONFIG_EXAMPLE_PROVISION_TOKEN[0] != '\0') { /* the account's token, for fleets (F3 T5.3): no code */
        cfg.provision_token = CONFIG_EXAMPLE_PROVISION_TOKEN;
    }
#if !SOC_WIFI_SUPPORTED
    cfg.adc_hold = adc_hold; /* the test control no_adc_hold takes it out (controls.c) */
#endif
#if CONFIG_EXAMPLE_VAULT
    cfg.vault = true; /* the browser sessions sealed end to end (F3 T8.2): for a product with E2E on in the portal */
#endif
    devui_on_message(on_msg, NULL);
    devui_on_event(on_event, NULL);
#if CONFIG_DEVUI_TEST_HOOKS
    controls_before_start(&cfg);
#endif
    esp_err_t r = devui_start(&cfg);
    ESP_LOGI("led", "devui_start: %s, device_id %s", esp_err_to_name(r), devui_device_id());
#if CONFIG_EXAMPLE_VAULT
    {
        /* the vault's text, typed once per browser in the portal (P79 §4): to the serial, which asks for the board in
         * hand; a product shows it on its display (with the QR of the same text) or prints it on a label */
        char t[DEVUI_VAULT_PSK_TEXT_SIZE];
        esp_err_t v = devui_vault_psk_text(t, sizeof t);
        if (v == ESP_OK) {
            ESP_LOGI("led", "modo cofre: texto do cofre %s", t);
        } else {
            ESP_LOGW("led", "modo cofre: devui_vault_psk_text %s", esp_err_to_name(v));
        }
    }
#endif
#if CONFIG_EXAMPLE_LOCAL
    {
        /* the UI on the LAN too (F3 T9.1): http://<the board's IP>/, behind the board's login. The password goes to the
         * serial, which asks for the board in hand; a product shows it on its display or label instead */
        char pw[DEVUI_LOCAL_SECRET_SIZE];
        esp_err_t l = devui_local();
        ESP_LOGI("led", "modo local: %s", esp_err_to_name(l));
        if (l == ESP_OK && devui_local_secret(pw, sizeof pw) == ESP_OK) {
            ESP_LOGI("led", "modo local: abra http://<IP da placa>/ na mesma rede; senha local %s", pw);
        }
    }
#endif
#if CONFIG_DEVUI_TEST_HOOKS
    controls_after_start(&cfg);
    controls_swap_start(on_msg);
#endif
}

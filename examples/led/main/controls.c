/* The test controls of the example (controls.h). Each one forces a phenomenon for a test of the F0 or the F1; they
 * are read from the NVS at boot, and a line on the serial changes them and restarts the board. */

#include "controls.h"

#if CONFIG_DEVUI_TEST_HOOKS
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "devui.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "soc/soc_caps.h"

static const char *TAG = "teste";

controls_t ctl;

/* --- the controls in the NVS, and the serial command that changes them -------------------------------------------- */

static void apply(const char *key, const char *v)
{
    long n = strtol(v, NULL, 10);
    if (strcmp(key, "burst") == 0) {
        ctl.burst = (int)n;
    } else if (strcmp(key, "burst_size") == 0) {
        ctl.burst_size = n > 0 && n <= 4096 ? (int)n : ctl.burst_size;
    } else if (strcmp(key, "drop_wifi") == 0) {
        ctl.drop_wifi = n != 0;
    } else if (strcmp(key, "switch_ap") == 0) {
        ctl.switch_ap = n != 0;
    } else if (strcmp(key, "change_ip") == 0) {
        snprintf(ctl.change_ip, sizeof ctl.change_ip, "%s", v);
    } else if (strcmp(key, "dns_outage") == 0) {
        ctl.dns_outage = n != 0;
    } else if (strcmp(key, "heap") == 0) {
        ctl.heap = n != 0;
    } else if (strcmp(key, "fragment") == 0) {
        ctl.fragment = n != 0;
    } else if (strcmp(key, "ota") == 0) {
        snprintf(ctl.ota_url, sizeof ctl.ota_url, "%s", v);
    } else if (strcmp(key, "ota_starve") == 0) {
        ctl.ota_starve = n != 0;
    } else if (strcmp(key, "keygen_loop") == 0) {
        ctl.keygen_loop = n != 0;
    } else if (strcmp(key, "loop") == 0) {
        ctl.loop = n != 0;
    } else if (strcmp(key, "loop_cycles") == 0) {
        ctl.loop_cycles = n >= 0 ? (int)n : ctl.loop_cycles;
    } else if (strcmp(key, "loop_online_s") == 0) {
        ctl.loop_online_s = n > 0 ? (int)n : ctl.loop_online_s;
    } else if (strcmp(key, "clear_floor") == 0) {
        ctl.clear_floor = n != 0;
    } else if (strcmp(key, "clock") == 0) {
        ctl.clock_s = strtoll(v, NULL, 10); /* long is 32 bits here: 2099 needs 64 */
    } else if (strcmp(key, "clear_base") == 0) {
        ctl.clear_pair_base = n != 0;
    } else if (strcmp(key, "no_state") == 0) {
        ctl.no_state = n != 0;
    } else if (strcmp(key, "stall_ws") == 0) {
        ctl.stall_ws = n != 0;
    } else if (strcmp(key, "tamper") == 0) {
        ctl.tamper = n != 0;
    } else if (strcmp(key, "no_radio") == 0) {
        ctl.no_radio = n != 0;
    } else if (strcmp(key, "no_adc_hold") == 0) {
        ctl.no_adc_hold = n != 0;
    } else if (strcmp(key, "ps_none") == 0) {
        ctl.ps_none = n != 0;
    } else if (strcmp(key, "no_11ax") == 0) {
        ctl.no_11ax = n != 0;
    } else if (strcmp(key, "task_wdt") == 0) {
        ctl.task_wdt = n != 0;
    } else if (strcmp(key, "slow_cb") == 0) {
        ctl.slow_cb_ms = n > 0 && n <= 60000 ? (int)n : 0;
    } else if (strcmp(key, "cb_swap") == 0) {
        ctl.cb_swap = n != 0;
    } else if (strcmp(key, "ble_window") == 0) {
        ctl.ble_window_s = n > 0 && n <= 3600 ? (int)n : 0;
    } else if (strcmp(key, "ble_keep_mem") == 0) {
        ctl.ble_keep_mem = n != 0;
    } else if (strcmp(key, "ble_again") == 0) {
        ctl.ble_again = n != 0;
    }
    /* the port's hooks (no_quota, fixed_ping, ignore_net, sign_delay, measure, proto10, send_wait, tx_diag, loss,
     * send_in_lock, cb_nolock, cb_pump, cb_cost, order_wait, order_cont, ...) are read by devui_start */
}

/* A line "devui-test key=value [key=value ...]" (an empty value erases the key) or "devui-test clear": written to the
 * NVS, then the board restarts, so every control starts from the boot as it would in its own firmware. */
void controls_command(char *line)
{
    nvs_handle_t h;
    int n = 0;
    char *tok, *save = NULL;
    if (strncmp(line, "devui-test-press", 16) == 0) { /* F1 T2.6: N presses of the button, no restart */
        int presses = atoi(line + 16);
        for (int i = 0; i < presses; i++) {
            esp_err_t r = devui_pair_confirm();
            ESP_LOGW(TAG, "comando: aperto %d de %d (%s)", i + 1, presses, esp_err_to_name(r));
            vTaskDelay(pdMS_TO_TICKS(300));
        }
        return;
    }
    if (strcmp(line, "devui-test-reset") == 0) { /* F1 T2.6: factory reset, then a boot with the same key */
        int64_t t0 = esp_timer_get_time();
        esp_err_t r = devui_factory_reset();
        ESP_LOGW(TAG, "comando: reset de fábrica (%s) em %lld ms, reiniciando", esp_err_to_name(r),
                 (long long)((esp_timer_get_time() - t0) / 1000));
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();
    }
    if (strncmp(line, "devui-test", 10) != 0 || (line[10] != ' ' && line[10] != '\0')) {
        return;
    }
    if (nvs_open(CONTROLS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "comando: NVS indisponível");
        return;
    }
    for (tok = strtok_r(line + 10, " \t", &save); tok != NULL; tok = strtok_r(NULL, " \t", &save)) {
        char *eq = strchr(tok, '=');
        esp_err_t r;
        if (strcmp(tok, "clear") == 0) {
            r = nvs_erase_all(h);
            ESP_LOGW(TAG, "comando: controles apagados (%s)", esp_err_to_name(r));
            n++;
            continue;
        }
        if (eq == NULL || eq == tok || eq - tok > 15) {
            ESP_LOGE(TAG, "comando: \"%s\" não é chave=valor (chave de até 15 caracteres)", tok);
            continue;
        }
        *eq = '\0';
        r = eq[1] == '\0' ? nvs_erase_key(h, tok) : nvs_set_str(h, tok, eq + 1);
        ESP_LOGW(TAG, "comando: %s=%s (%s)", tok, eq + 1, esp_err_to_name(r));
        n += r == ESP_OK || r == ESP_ERR_NVS_NOT_FOUND;
    }
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGW(TAG, "comando: %d gravadas, reiniciando", n);
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

void controls_load(void)
{
    nvs_iterator_t it = NULL;
    char all[256] = "";
    size_t used = 0;
    ctl.burst_size = 200;
    ctl.loop_cycles = 100;
    ctl.loop_online_s = 2;
    esp_err_t r = nvs_entry_find(NVS_DEFAULT_PART_NAME, CONTROLS_NAMESPACE, NVS_TYPE_STR, &it);
    while (r == ESP_OK) {
        nvs_entry_info_t info;
        nvs_handle_t h;
        char v[112];
        size_t vlen = sizeof v;
        nvs_entry_info(it, &info);
        if (nvs_open(CONTROLS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
            if (nvs_get_str(h, info.key, v, &vlen) == ESP_OK) {
                apply(info.key, v);
                used += (size_t)snprintf(all + used, used < sizeof all ? sizeof all - used : 0, " %s=%s", info.key, v);
                used = used < sizeof all ? used : sizeof all - 1;
            }
            nvs_close(h);
        }
        r = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    /* the line tools/teste_serial.py waits for */
    ESP_LOGW(TAG, "controles:%s", used > 0 ? all : " nenhum");
}

/* --- T4.2: forget the clock floor (the key stays), so a test can start from a known floor ------------------------- */

static void clear_floor(void)
{
    nvs_handle_t h;
    if (nvs_flash_init_partition("devui") == ESP_OK &&
        nvs_open_from_partition("devui", "devui", NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t r = nvs_erase_key(h, "floor");
        nvs_commit(h);
        nvs_close(h);
        ESP_LOGW(TAG, "controle: piso de relógio apagado (%s)", esp_err_to_name(r));
    }
}

/* --- F1 T2.17: forget the pairing base the cloud sent (PAIR_BASE_URL), so no URL can be made until it comes again -- */

static void clear_pair_base(void)
{
    nvs_handle_t h;
    esp_err_t r = nvs_flash_init_partition("devui") == ESP_OK
                      ? nvs_open_from_partition("devui", "devui", NVS_READWRITE, &h)
                      : nvs_open("devui", NVS_READWRITE, &h);
    if (r == ESP_OK) {
        r = nvs_erase_key(h, DEVUI_STORE_PAIR_BASE);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGW(TAG, "controle: base de pareamento apagada da NVS (%s)", esp_err_to_name(r));
}

/* --- T6.2: 20 s after the first time online, the Wi-Fi drops; the SDK must come back by itself --------------------- */

static void drop_wifi(void *arg)
{
    (void)arg;
    ESP_LOGW(TAG, "controle: Wi-Fi derrubado");
    esp_wifi_disconnect(); /* wifi.c connects again on STA_DISCONNECTED */
}

static void drop_wifi_later(void)
{
    static esp_timer_handle_t t;
    const esp_timer_create_args_t a = {.callback = drop_wifi, .name = "drop_wifi"};
    if (t == NULL && esp_timer_create(&a, &t) == ESP_OK) {
        esp_timer_start_once(t, 20 * 1000 * 1000);
    }
}

/* --- T7.9: another AP of the same SSID, or a static IP in place of the DHCP's -------------------------------------- */

static void switch_ap(void)
{
    wifi_ap_record_t now, list[16];
    uint16_t n = 16;
    wifi_scan_config_t sc = {0};
    wifi_config_t cfg;
    if (esp_wifi_sta_get_ap_info(&now) != ESP_OK || esp_wifi_get_config(WIFI_IF_STA, &cfg) != ESP_OK) {
        return;
    }
    sc.ssid = cfg.sta.ssid;
    if (esp_wifi_scan_start(&sc, true) != ESP_OK || esp_wifi_scan_get_ap_records(&n, list) != ESP_OK) {
        ESP_LOGW(TAG, "controle: varredura falhou");
        return;
    }
    for (int i = 0; i < n; i++) { /* sorted by RSSI */
        if (memcmp(list[i].bssid, now.bssid, 6) != 0) {
            memcpy(cfg.sta.bssid, list[i].bssid, 6);
            cfg.sta.bssid_set = true;
            esp_wifi_set_config(WIFI_IF_STA, &cfg);
            ESP_LOGW(TAG, "controle: troca de AP %02x:%02x -> %02x:%02x (RSSI %d)", now.bssid[4], now.bssid[5],
                     list[i].bssid[4], list[i].bssid[5], list[i].rssi);
            esp_wifi_disconnect(); /* wifi.c connects again, now to that BSSID */
            return;
        }
    }
    ESP_LOGW(TAG, "controle: só um AP com esse SSID");
}

/* DHCP off and a static IP in its place, same mask and gateway; the old connection is left behind. */
static void change_ip(void)
{
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    if (sta == NULL || esp_netif_get_ip_info(sta, &ip) != ESP_OK) {
        return;
    }
    esp_netif_dhcpc_stop(sta);
    ip.ip.addr = esp_ip4addr_aton(ctl.change_ip);
    ESP_LOGW(TAG, "controle: troca de IP para %s (%s)", ctl.change_ip, esp_err_to_name(esp_netif_set_ip_info(sta, &ip)));
}

static void net_change_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(20000));
    if (ctl.switch_ap) { /* the scan blocks for a while: not in the esp_timer task */
        switch_ap();
    } else {
        change_ip();
    }
    vTaskDelete(NULL);
}

static void net_change_later(void)
{
    static bool once;
    if (!once) {
        once = true;
        xTaskCreate(net_change_task, "net_change", 4096, NULL, 5, NULL);
    }
}

/* --- T7.9: the first 60 s after the IP, no name resolves; then the DHCP's DNS comes back -------------------------- */

static esp_netif_dns_info_t saved[2];

static void dns_back(void *arg)
{
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    (void)arg;
    esp_netif_set_dns_info(sta, ESP_NETIF_DNS_MAIN, &saved[0]);
    if (saved[1].ip.u_addr.ip4.addr != 0) {
        esp_netif_set_dns_info(sta, ESP_NETIF_DNS_BACKUP, &saved[1]);
    }
    ESP_LOGW(TAG, "controle: DNS de volta");
}

static void dns_off(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    static bool once;
    static esp_timer_handle_t t;
    const esp_timer_create_args_t a = {.callback = dns_back, .name = "dns_back"};
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_dns_info_t hole = {.ip = {.type = ESP_IPADDR_TYPE_V4}};
    (void)arg, (void)base, (void)id, (void)data;
    if (once || sta == NULL) {
        return;
    }
    once = true;
    esp_netif_get_dns_info(sta, ESP_NETIF_DNS_MAIN, &saved[0]);
    esp_netif_get_dns_info(sta, ESP_NETIF_DNS_BACKUP, &saved[1]);
    hole.ip.u_addr.ip4.addr = esp_ip4addr_aton("192.0.2.53"); /* TEST-NET-1: nobody answers */
    esp_netif_set_dns_info(sta, ESP_NETIF_DNS_MAIN, &hole);
    if (saved[1].ip.u_addr.ip4.addr != 0) { /* most routers hand out one; 0.0.0.0 could not be put back */
        esp_netif_set_dns_info(sta, ESP_NETIF_DNS_BACKUP, &hole);
    }
    ESP_LOGW(TAG, "controle: DNS fora por 60 s");
    if (esp_timer_create(&a, &t) == ESP_OK) {
        esp_timer_start_once(t, 60 * 1000 * 1000);
    }
}

/* --- T7.10: the app updates itself over HTTPS while the SDK stays connected ---------------------------------------- */

extern const char ca_pem[] asm("_binary_ca_pem_start");

/* The lowest heap during it and its time are logged, then the device restarts into the new image (the SDK must come
 * back by itself). With ota_starve, the update with almost no heap left must fail and leave the device as it was. */
static void ota_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(30000));
    if (ctl.ota_starve) {
        size_t keep = 20 * 1024;
        while (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) > 4096 &&
               heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > keep + 4096) {
            size_t n = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 2;
            if (heap_caps_malloc(n, MALLOC_CAP_INTERNAL) == NULL) {
                break;
            }
        }
        ESP_LOGW("medida", "controle: heap preso antes do OTA, livre=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
    esp_http_client_config_t http = {.url = ctl.ota_url, .cert_pem = ca_pem, .timeout_ms = 15000};
    esp_https_ota_config_t ota = {.http_config = &http};
    size_t before = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    int64_t t0 = esp_timer_get_time();
    ESP_LOGW("medida", "OTA: começou, heap livre=%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    esp_err_t r = esp_https_ota(&ota);
    ESP_LOGW("medida", "OTA: %s em %lld ms, heap mínimo antes=%u durante=%u, SDK %s", esp_err_to_name(r),
             (long long)((esp_timer_get_time() - t0) / 1000), (unsigned)before,
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             devui_status() == DEVUI_STATUS_ONLINE ? "online" : "fora");
    if (r == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    vTaskDelete(NULL);
}

/* The image T7.10's esp_https_ota installed boots PENDING_VERIFY, since the bootloader has the rollback
 * (sdkconfig.defaults, P87): online again, it is kept; with nobody confirming it, the next restart would go back to the
 * image before. */
static void ota_confirm(void)
{
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (run != NULL && esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_err_t r = esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGW("medida", "OTA: a imagem nova voltou à nuvem e ficou (%s)", esp_err_to_name(r));
    }
}

static void ota_later(void)
{
    static bool once;
    if (!once) {
        once = true;
        xTaskCreate(ota_task, "ota", 6144, NULL, 5, NULL);
    }
}

/* --- T7.5: a new key at each boot, by the SDK's own path ----------------------------------------------------------- */

/* The key is erased before devui_start makes a new one (radio on, the entropy guard of §6.12); the device_id (the hash
 * of the public key) and the first RNG bytes go to the log, and the device restarts, 1000 times. A boot counter in the
 * NVS stops the loop. Returns true while the loop goes on. */
static bool keygen_boot(void)
{
    nvs_handle_t h;
    uint32_t n = 0;
    uint8_t r[16];
    char hex[33];
    if (nvs_open("t75", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    nvs_get_u32(h, "n", &n);
    if (n >= 1000) {
        nvs_close(h);
        ESP_LOGW("medida", "chave: fim (1000)");
        return false;
    }
    nvs_set_u32(h, "n", n + 1);
    nvs_commit(h);
    nvs_close(h);
    esp_fill_random(r, sizeof r);
    for (int i = 0; i < 16; i++) {
        snprintf(hex + 2 * i, 3, "%02x", r[i]);
    }
    ESP_LOGW("medida", "chave: boot %lu rng %s", (unsigned long)(n + 1), hex);
    devui_factory_reset();
    return true;
}

/* --- T7.1, T7.8, T7.2: the heap and the stacks every 5 s ----------------------------------------------------------- */

static int open_sessions;

static void count_session(int change)
{
    open_sessions = change == 0 ? 0 : open_sessions + change; /* 0: the connection fell, every session with it */
}

static void report(void *arg)
{
    static int n;
    static void *held;
    TaskHandle_t sdk = xTaskGetHandle("devui");
    TaskHandle_t ws = xTaskGetHandle("websocket_task");
    int rssi = 0; /* the base of a measurement (F2 T3.2); 0 = unknown (offline, or the P4's coprocessor) */
    (void)arg;
#if SOC_WIFI_SUPPORTED
    if (esp_wifi_sta_get_rssi(&rssi) != ESP_OK) {
        rssi = 0;
    }
#endif
    ESP_LOGI("medida",
             "heap_livre=%u heap_min=%u maior_bloco=%u sessoes=%d pilha_sdk_folga=%u pilha_ws_folga=%u rssi=%d",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), open_sessions,
             sdk != NULL ? (unsigned)uxTaskGetStackHighWaterMark(sdk) : 0u,
             ws != NULL ? (unsigned)uxTaskGetStackHighWaterMark(ws) : 0u, rssi);
#if CONFIG_IDF_TARGET_ESP32P4
    /* the P4 (scope §14, §17): MALLOC_CAP_INTERNAL adds the TCM and the LP-SRAM, and only the DRAM does DMA (SDIO of
     * the C6, lwIP); a task stack born late may land in the LP-SRAM (0x501...), so its address goes along */
    ESP_LOGI("medida", "dma_livre=%u dma_min=%u dma_maior_bloco=%u psram_livre=%u pilha_sdk=%p pilha_ws=%p",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             sdk != NULL ? (void *)pxTaskGetStackStart(sdk) : NULL, ws != NULL ? (void *)pxTaskGetStackStart(ws) : NULL);
#endif
    /* control of T7.2: small blocks left between freed large ones must bring the largest free block down */
    if (ctl.fragment && n == 18) {
        void *big[60];
        for (int i = 0; i < 60; i++) {
            big[i] = heap_caps_malloc(3000, MALLOC_CAP_INTERNAL);
            (void)heap_caps_malloc(300, MALLOC_CAP_INTERNAL); /* kept for good: the wall between the holes */
        }
        for (int i = 0; i < 60; i++) {
            heap_caps_free(big[i]);
        }
        ESP_LOGW("medida", "controle: heap fragmentado de propósito (60 blocos de 300 B entre buracos de 3000 B)");
    }
    /* control of T7.1: 16 KB taken on purpose, after 60 s, must show as 16 KB less */
    if (++n == 12 && held == NULL) {
#if CONFIG_IDF_TARGET_ESP32P4
        held = heap_caps_malloc(16 * 1024, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL); /* in the DRAM, where it matters */
#else
        held = heap_caps_malloc(16 * 1024, MALLOC_CAP_INTERNAL);
#endif
        ESP_LOGW("medida", "controle: 16 KB alocados de propósito (%s)", held != NULL ? "ok" : "falhou");
    }
}

/* Every 5 s, the internal heap (free, lowest since boot, largest block), the open sessions and the stack left unused
 * by the SDK's task and the WebSocket task (in bytes on the ESP32). */
static void report_heap(void)
{
    static esp_timer_handle_t t;
    const esp_timer_create_args_t a = {.callback = report, .name = "medida"};
    report(NULL);
    if (t == NULL && esp_timer_create(&a, &t) == ESP_OK) {
        esp_timer_start_periodic(t, 5 * 1000 * 1000);
    }
}

/* --- T7.4, T7.2: each time online, some seconds later the SDK stops and starts again ------------------------------- */

static devui_config_t loop_cfg;
static TaskHandle_t loop_task;

/* Each new opening (and its signature) is logged by the port, and the heap sees many connections; without a reboot. */
static void reconnect_loop(void *arg)
{
    (void)arg;
    for (int n = 1; ctl.loop_cycles == 0 || n <= ctl.loop_cycles; n++) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY); /* online */
        vTaskDelay(pdMS_TO_TICKS(ctl.loop_online_s * 1000));
        devui_stop();
        for (int i = 0; i < 50 && devui_status() != DEVUI_STATUS_STOPPED; i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        esp_err_t r = devui_start(&loop_cfg);
        for (int i = 0; i < 50 && r == ESP_ERR_INVALID_STATE; i++) { /* still stopping */
            vTaskDelay(pdMS_TO_TICKS(100));
            r = devui_start(&loop_cfg);
        }
        ESP_LOGI("medida", "laço: ciclo %d, devui_start %s", n, esp_err_to_name(r));
    }
    ESP_LOGI("medida", "laço: fim");
    vTaskDelete(NULL);
}

/* --- F1 T2.1, T2.2: 1 s after a tab opens, a burst of messages, each result counted --------------------------------- */

/* Above the plan's quota the app gets DEVUI_ERR_OVER_QUOTA (and that one is dropped); without room, ESP_ERR_NO_MEM,
 * and it waits for DEVUI_EV_TX_READY to send the same message again, as an app should. */
static TaskHandle_t burst_task_h;
static uint16_t burst_session;

static void burst_task(void *arg)
{
    char *msg = malloc((size_t)ctl.burst_size);
    int ok = 0, quota = 0, waits = 0, lost = 0, other = 0, i = 0;
    int64_t t0, w0, wmax = 0;
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1000));
    if (msg == NULL) {
        ESP_LOGE("led", "rajada: sem memória para a mensagem");
        burst_task_h = NULL;
        vTaskDelete(NULL);
        return;
    }
    memset(msg, 'x', (size_t)ctl.burst_size);
    t0 = esp_timer_get_time();
    while (i < ctl.burst) {
        esp_err_t r = devui_send(burst_session, msg, (size_t)ctl.burst_size, 0);
        if (r == ESP_ERR_NO_MEM) {
            waits++;
            w0 = esp_timer_get_time();
            if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000)) == 0) {
                lost++; /* no TX_READY in 5 s: a bug of T2.1 */
                break;
            }
            wmax = esp_timer_get_time() - w0 > wmax ? esp_timer_get_time() - w0 : wmax;
            continue; /* the same message again */
        }
        ok += r == ESP_OK;
        quota += r == DEVUI_ERR_OVER_QUOTA;
        other += r != ESP_OK && r != DEVUI_ERR_OVER_QUOTA;
        i++;
    }
    ESP_LOGI("led", "rajada: %d mensagens de %d B em %lld ms: %d aceitas, %d acima da cota, %d outros erros; "
             "%d esperas por TX_READY (a maior, %lld ms), %d sem TX_READY",
             i, ctl.burst_size, (esp_timer_get_time() - t0) / 1000, ok, quota, other, waits, wmax / 1000, lost);
    free(msg);
    burst_task_h = NULL;
    vTaskDelete(NULL);
}

/* --- the example's hooks ------------------------------------------------------------------------------------------- */

static bool keygen;
static uint8_t *tampered;

void controls_before_start(devui_config_t *cfg)
{
    if (ctl.keygen_loop) {
        keygen = keygen_boot(); /* erases the key, so devui_start makes a new one */
    }
    if (ctl.clear_floor) {
        clear_floor();
    }
    if (ctl.clock_s > 0) { /* the system clock, as an SNTP would set it: it must never refuse a leaf (scope §6.5) */
        struct timeval tv = {.tv_sec = (time_t)ctl.clock_s};
        int r = settimeofday(&tv, NULL);
        ESP_LOGW(TAG, "controle: hora do sistema em %lld (%d), como um SNTP adiantado", (long long)time(NULL), r);
    }
    if (ctl.clear_pair_base) {
        clear_pair_base();
    }
    if (ctl.no_adc_hold) { /* with no key stored yet, the SDK must refuse to create one ("sem fonte de entropia") */
        cfg->adc_hold = NULL;
        ESP_LOGW(TAG, "controle: sem adc_hold");
    }
    if (ctl.task_wdt) { /* the SDK's task in the Task WDT: a long wait for the network must not trigger it */
        cfg->task_wdt = true;
        ESP_LOGW(TAG, "controle: a task do SDK no Task WDT");
    }
    if (ctl.dns_outage) { /* after wifi_start, whose handlers run first */
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, dns_off, NULL);
    }
    if (ctl.heap) {
        report_heap(); /* the first line: the heap with the Wi-Fi on, before the SDK */
    }
    if (ctl.tamper) { /* control of T5.4: a byte changes after the SDK hashed the bundle */
        tampered = malloc(cfg->bundle_size);
        if (tampered != NULL) {
            memcpy(tampered, cfg->bundle, cfg->bundle_size);
            cfg->bundle = tampered;
        } else { /* a 512 KB bundle has no room for its copy without PSRAM: say so, never a silent control */
            ESP_LOGE(TAG, "controle: tamper sem memória para copiar o bundle de %u B (maior bloco %u B): NÃO aplicado",
                     (unsigned)cfg->bundle_size, (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
        }
    }
}

void controls_after_start(const devui_config_t *cfg)
{
    if (ctl.loop && loop_task == NULL) {
        loop_cfg = *cfg;
        xTaskCreate(reconnect_loop, "laco", 3072, NULL, 5, &loop_task);
    }
    if (tampered != NULL) {
        tampered[cfg->bundle_size / 2] ^= 1;
    }
    if (keygen) {
        ESP_LOGW("medida", "chave: id %s", devui_device_id());
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_restart();
    }
}

/* --- item 13 (c) of the decisions of 15/10 (cb_swap=1): the message callback swapped while the SDK's task calls it --
 * A task of its own swaps devui_on_message without pause between two callbacks, each with a context of its own from a
 * ring; once devui_on_message returns, the old context is poisoned at once (what a free would do), as an app that
 * frees it may. Each callback checks that its context is one of its own, alive, and still alive after a wait (the
 * window of a call): a wrong pair, or a context poisoned while its call ran, is counted. With the SDK's lock both
 * stay 0; the control is the port's hook cb_nolock=1 (the group with no threads, item 12a), where both must show.
 * Messages come from the port's pump (cb_pump=N, session 0) or from a page (session 1 and above, handed to the
 * example's own callback). */
#define SWAP_ALIVE 0x5A17C7A1u
#define SWAP_DEAD 0xDEADC7A1u
#define SWAP_RING 8

typedef struct {
    volatile uint32_t magic;
    uint32_t id; /* even: swap_even's, odd: swap_odd's */
    atomic_int running;
} swap_ctx_t;

static swap_ctx_t swap_ring[SWAP_RING];
static void (*swap_real)(const devui_msg_t *m, void *ctx);
static atomic_uint swap_calls, swap_wrong, swap_late, swap_puts;

static void swap_check(const devui_msg_t *m, swap_ctx_t *c, uint32_t parity)
{
    if (c < swap_ring || c >= swap_ring + SWAP_RING || c->magic != SWAP_ALIVE || (c->id & 1u) != parity) {
        atomic_fetch_add(&swap_wrong, 1); /* the function of one pair with the context of another, or a dead one */
        return;
    }
    atomic_fetch_add(&c->running, 1);
    esp_rom_delay_us(20); /* the call's window, where a swap that did not wait would poison the context */
    if (c->magic != SWAP_ALIVE) {
        atomic_fetch_add(&swap_late, 1);
    }
    atomic_fetch_sub(&c->running, 1);
    atomic_fetch_add(&swap_calls, 1);
    if (m->session != 0 && swap_real != NULL) {
        swap_real(m, NULL);
    }
}

static void swap_even(const devui_msg_t *m, void *ctx)
{
    swap_check(m, (swap_ctx_t *)ctx, 0);
}

static void swap_odd(const devui_msg_t *m, void *ctx)
{
    swap_check(m, (swap_ctx_t *)ctx, 1);
}

static void swap_task(void *arg)
{
    swap_ctx_t *old = NULL;
    uint32_t id = 0;
    int64_t next = esp_timer_get_time() + 5000000;
    (void)arg;
    for (;;) {
        swap_ctx_t *c = &swap_ring[id % SWAP_RING];
        c->id = id;
        atomic_store(&c->running, 0);
        c->magic = SWAP_ALIVE;
        devui_on_message(id & 1u ? swap_odd : swap_even, c);
        atomic_fetch_add(&swap_puts, 1);
        if (old != NULL) {
            if (atomic_load(&old->running) != 0) {
                atomic_fetch_add(&swap_late, 1); /* still running after the swap returned */
            }
            old->magic = SWAP_DEAD;
        }
        old = c;
        id++;
        if (id % 16u == 0) {
            vTaskDelay(1); /* the idle task's turn (its watchdog) */
        }
        if (esp_timer_get_time() >= next) {
            next += 5000000;
            ESP_LOGW(TAG, "troca concorrente: %u trocas, %u chamadas, %u com o par errado, %u com o contexto morto",
                     atomic_load(&swap_puts), atomic_load(&swap_calls), atomic_load(&swap_wrong),
                     atomic_load(&swap_late));
        }
    }
}

void controls_swap_start(void (*real)(const devui_msg_t *m, void *ctx))
{
    if (!ctl.cb_swap) {
        return;
    }
    swap_real = real;
    /* the SDK's task's priority, and no core of its own: on two cores the swaps run beside the calls */
    xTaskCreate(swap_task, "troca_cb", 3072, NULL, 5, NULL);
    ESP_LOGW(TAG, "controle: troca concorrente do callback de mensagens (cb_swap)");
}

void controls_on_event(const devui_event_t *ev)
{
    if (ctl.heap && (ev->type == DEVUI_EV_SESSION_OPEN || ev->type == DEVUI_EV_SESSION_CLOSE ||
                     ev->type == DEVUI_EV_OFFLINE)) {
        count_session(ev->type == DEVUI_EV_SESSION_OPEN ? 1 : ev->type == DEVUI_EV_SESSION_CLOSE ? -1 : 0);
    }
    if (ev->type == DEVUI_EV_ONLINE) {
        ota_confirm();
        if (ctl.drop_wifi) {
            drop_wifi_later();
        }
        if (ctl.switch_ap || ctl.change_ip[0] != '\0') {
            net_change_later();
        }
        if (ctl.ota_url[0] != '\0') {
            ota_later();
        }
        if (loop_task != NULL) {
            xTaskNotifyGive(loop_task);
        }
        if (ctl.stall_ws) {
            devui_test_stall_ws(); /* control of T4.5: the SDK must reconnect by itself, no reboot */
        }
    }
    if (ctl.burst > 0 && ev->type == DEVUI_EV_SESSION_OPEN && burst_task_h == NULL) {
        burst_session = ev->session;
        xTaskCreate(burst_task, "rajada", 4096, NULL, 5, &burst_task_h);
    }
    if (ctl.burst > 0 && ev->type == DEVUI_EV_TX_READY) {
        TaskHandle_t t = burst_task_h;
        if (t != NULL) {
            xTaskNotifyGive(t);
        }
    }
}
#endif /* CONFIG_DEVUI_TEST_HOOKS */

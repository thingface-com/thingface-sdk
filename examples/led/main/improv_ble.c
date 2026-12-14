/* Improv over BLE in the example (F2 T12.2; scope §6.11, Q16), on NimBLE, with CONFIG_EXAMPLE_IMPROV_BLE (off by
 * default: the BLE stack costs heap, measured in the README). The ESP32 family only: the ESP8266 has no BLE.
 *
 * Protocol (improv-wifi.com/ble, version 2.1): the service 00467768-6228-2272-4663-277478268000, advertised with its
 * service data (UUID 0x4677: state, capabilities, 4 bytes 0) in the same advertisement; characteristics
 * ...8001 current state (read, notify), ...8002 error state (read, notify), ...8003 RPC command (write; a packet may
 * come in several writes of 20 B: command | length | data | checksum, the sum of every byte before it), ...8004 RPC
 * result (read, notify: command | length | each string with its length | checksum), ...8005 capabilities (read).
 * Commands: 0x01 send Wi-Fi settings (the result is the redirect URL, or an empty list), 0x03 device information.
 * The Wi-Fi, the URL and its wait are the core's (improv_core.c), the same as Improv Serial's (improv.c): the base of
 * the pairing page the cloud sent in the HELLO_ACK plus the code; with no base stored, no URL.
 *
 * When the BLE is on (decision 28 of 25/10): with no owner, always; with an owner, only in the window after the boot
 * (EXAMPLE_IMPROV_BLE_OWNER_WINDOW_S, 2 min: powering the board is the physical proof), and then off for good until the
 * next boot: the NimBLE host and the controller are deinitialized and their memory (the stack's heap, and the BSS and
 * data of the BT, esp_bt_mem_release) goes back to the heap (measured in the README; on the ESP32 the BT's code in the
 * IRAM, ~33 KB of the internal heap, stays: the IDF 5.5.5 releases no IRAM of this chip's BT). One start per boot:
 * after the release a BT call would touch what is now heap, so a second improv_ble_start is refused. A board paired
 * with the BLE on turns it off as soon as it has an owner and the window is over (improv_ble_fate). With the owner
 * still unknown when the window ends (offline since the boot), the SDK is asked (devui_pair_begin knows it from the
 * NVS) every 5 s. A board unlinked after that gets the BLE back at the next boot.
 *
 * Authorization (decision 28 of 25/10): no button. In the window the Wi-Fi is taken with or without an owner; after it,
 * only with no owner (an owner's board has the BLE off by then). Until 25/10 an owner's board took a Wi-Fi whenever it
 * had none, so a deauthentication opened it to anyone in range; the window closes that, and the moments before the IP
 * (improv_core.c, ble_authorized).
 *
 * The pairing code (decision of 24/10; UUIDs and format approved on 25/10): a service of ThingFace,
 * a0fe33b6-ef9b-4a9f-87a0-c1fac386fb00, with one characteristic, ...fb01 (read, notify), whose value is the current code
 * (8 characters of Crockford base32, ASCII, no hyphen) while the board has no owner, is online, the SDK said the cloud
 * has the code (DEVUI_EV_PAIR_CODE_ACCEPTED: the cloud's CODE_ACK; a wait of 2 s until ble-pos, and 5 s with a cloud
 * that sends no CODE_ACK, devui_pair_code_trusted) and it has time left
 * (improv_core_code), and empty (0 bytes) otherwise: with an owner, offline, before the cloud has the code, after it
 * expires. A notification goes whenever the value changes (a new code, the pairing). The portal reads it by Web
 * Bluetooth. */

#include "improv.h"

#if CONFIG_EXAMPLE_IMPROV_BLE
#include <stdio.h>
#include <string.h>

#include "controls.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "improv_proto.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "esp_bt.h"

#define ST_AUTHORIZED 0x02 /* ready to take the Wi-Fi */
#define ST_PROVISIONING 0x03
#define ST_PROVISIONED 0x04
#define CMD_WIFI 0x01
#define CMD_INFO 0x03
#define CAPS 0x02             /* bit 1: device information; no identify, no scan, no hostname */
#define PACKET_MAX IMPROV_BLE_PACKET_MAX /* command, length, the data, the checksum: 258 B */
#define POLL_MS 20
#define ASK_EVERY_US (5 * 1000000LL) /* the owner unknown past the window: the SDK asked this often */

/* The 128-bit UUIDs, byte by byte from the last (NimBLE keeps them little-endian). */
#define IMPROV_UUID(x)                                                                                                 \
    BLE_UUID128_INIT(x, 0x80, 0x26, 0x78, 0x74, 0x27, 0x63, 0x46, 0x72, 0x22, 0x28, 0x62, 0x68, 0x77, 0x46, 0x00)
#define TF_UUID(x)                                                                                                     \
    BLE_UUID128_INIT(x, 0xfb, 0x86, 0xc3, 0xfa, 0xc1, 0xa0, 0x87, 0x9f, 0x4a, 0x9b, 0xef, 0xb6, 0x33, 0xfe, 0xa0)

static const char *TAG = "improv-ble";
static const ble_uuid128_t svc_improv = IMPROV_UUID(0x00);
static const ble_uuid128_t chr_state = IMPROV_UUID(0x01);
static const ble_uuid128_t chr_error = IMPROV_UUID(0x02);
static const ble_uuid128_t chr_rpc = IMPROV_UUID(0x03);
static const ble_uuid128_t chr_result = IMPROV_UUID(0x04);
static const ble_uuid128_t chr_caps = IMPROV_UUID(0x05);
static const ble_uuid128_t svc_bw = TF_UUID(0x00);
static const ble_uuid128_t chr_code = TF_UUID(0x01);

enum { A_STATE = 1, A_ERROR, A_RPC, A_RESULT, A_CAPS, A_CODE };
static uint16_t h_state, h_error, h_result, h_code;

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t state = ST_AUTHORIZED, error_st;
static uint8_t result[PACKET_MAX];
static size_t result_len;
static bool provisioning;  /* between the valid Wi-Fi command and its end */
static bool synced;        /* the host and the controller are in sync: advertising may start */
static uint8_t own_addr_type;
static char name[16];
static volatile bool stopping; /* ble_off is stopping the host: no advertising again at the client's disconnection */
static volatile bool off_for_good; /* ble_off ran: the BLE comes back only at the next boot */
static int64_t window_end_us = (int64_t)CONFIG_EXAMPLE_IMPROV_BLE_OWNER_WINDOW_S * 1000000LL; /* since the boot */

/* The RPC command's bytes, as the writes bring them (only the host's task touches it). */
static improv_ble_rx_t rx;
typedef struct {
    uint16_t n; /* up to 258: a uint8_t wrapped a packet of 253 to 255 B of data */
    uint8_t p[PACKET_MAX];
} packet_t;
static QueueHandle_t packets;

static void advertise(void);

static void notify(uint16_t h)
{
    if (h != 0) {
        ble_gatts_chr_updated(h); /* a notification to each client that subscribed; the value comes from access() */
    }
}

static void set_error(uint8_t e)
{
    taskENTER_CRITICAL(&lock);
    error_st = e;
    taskEXIT_CRITICAL(&lock);
    notify(h_error);
}

/* The state the board is in, unless a Wi-Fi is being given. */
static uint8_t state_now(void)
{
    return provisioning ? ST_PROVISIONING : improv_core_connected() ? ST_PROVISIONED : ST_AUTHORIZED;
}

/* A new state goes to the characteristic, to its subscribers and to the advertisement's service data. */
static void state_update(void)
{
    uint8_t s = state_now();
    bool changed;
    taskENTER_CRITICAL(&lock);
    changed = state != s;
    state = s;
    taskEXIT_CRITICAL(&lock);
    if (changed) {
        notify(h_state);
        if (synced && ble_gap_adv_active()) {
            advertise(); /* the same advertising, with the new service data */
        }
    }
}

/* An RPC result (the link's sender): command, length, each string with its length, checksum. */
static void send_result(uint8_t cmd, const char *const *s, int n)
{
    uint8_t d[PACKET_MAX];
    size_t used = 2;
    uint8_t sum = 0;
    d[0] = cmd;
    for (int i = 0; i < n; i++) {
        size_t l = strlen(s[i]);
        if (l > 0xFF || used + 1 + l > sizeof d - 1) {
            break;
        }
        d[used++] = (uint8_t)l;
        memcpy(d + used, s[i], l);
        used += l;
    }
    d[1] = (uint8_t)(used - 2);
    for (size_t i = 0; i < used; i++) {
        sum = (uint8_t)(sum + d[i]);
    }
    d[used++] = sum;
    taskENTER_CRITICAL(&lock);
    memcpy(result, d, used);
    result_len = used;
    taskEXIT_CRITICAL(&lock);
    notify(h_result);
}

static improv_link_t ble_link = {.result = send_result}; /* the results waiting for the URL (improv task) */

bool improv_ble_in_window(void)
{
    return esp_timer_get_time() < window_end_us;
}

static void on_provisioning(void)
{
    provisioning = true;
    set_error(IMPROV_ERR_NONE);
    state_update();
}

static void do_rpc(const uint8_t *p, size_t n)
{
    if (!improv_ble_rpc_valid(p, n)) {
        set_error(IMPROV_ERR_INVALID);
        return;
    }
    set_error(IMPROV_ERR_NONE);
    switch (p[0]) {
    case CMD_WIFI: {
        uint8_t r = improv_core_join(p + 2, p[1], true, on_provisioning);
        provisioning = false;
        state_update();
        if (r == IMPROV_ERR_NOT_AUTHORIZED) {
            ESP_LOGW(TAG, "Wi-Fi recusado: a placa tem dono e a janela depois do boot acabou");
        }
        if (r != IMPROV_ERR_NONE) {
            set_error(r);
            return;
        }
        improv_core_url_wait(&ble_link, CMD_WIFI);
        break;
    }
    case CMD_INFO: {
        const esp_app_desc_t *a = esp_app_get_description();
        const char *info[4] = {a->project_name, a->version, CONFIG_IDF_TARGET, "ThingFace LED"};
        send_result(CMD_INFO, info, 4);
        break;
    }
    default:
        set_error(IMPROV_ERR_UNKNOWN_CMD);
        break;
    }
}

/* A notification when the code given changes: a new one, the pairing, the connection lost, the end of its time. */
static void code_update(void)
{
    static char last[9];
    char c[9];
    (void)improv_core_code(c);
    if (strcmp(c, last) != 0) {
        memcpy(last, c, sizeof last);
        notify(h_code);
    }
}

/* Whether the BLE goes off now (improv_ble_fate): with an owner and the window over. With the owner still unknown past
 * the window, the SDK is asked every ASK_EVERY_US: DEVUI_ERR_HAS_OWNER turns it off, ESP_OK (no owner; the code it
 * makes is the one the app would ask for at the connection anyway) keeps it, the SDK not started yet asks again. */
static bool must_stop(void)
{
    static int64_t next_ask;
    int64_t now = esp_timer_get_time();
    esp_err_t r;
    switch (improv_ble_fate(now < window_end_us, improv_core_owner())) {
    case IMPROV_BLE_KEEP:
        return false;
    case IMPROV_BLE_OFF:
        return true;
    case IMPROV_BLE_ASK:
        break;
    }
    if (now < next_ask) {
        return false;
    }
    next_ask = now + ASK_EVERY_US;
    r = devui_pair_begin();
    if (r == DEVUI_ERR_HAS_OWNER) {
        improv_core_set_owned(true);
        return true;
    }
    if (r == ESP_OK) {
        improv_core_set_owned(false);
    }
    return false;
}

/* Off for good, from the improv task (the only one that notifies and polls): the host stops (ble_hs_stop ends the
 * advertising and a client's connection), the host and the controller are deinitialized, and the memory of the BT goes
 * back to the heap (esp_bt_mem_release: after it, the BT cannot start again until the next boot). false when the host
 * did not stop: its task still runs, and its writes still reach the queue, which must then stay (review of ble-pos:
 * deleted, the next write of a client was an xQueueSend on a deleted queue). */
static bool ble_off(void)
{
    size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL), deinit;
    int rc;
    esp_err_t r = ESP_FAIL;
    ble_link.pending = 0; /* a result waiting has no one to go to */
    stopping = true;
    off_for_good = true; /* even if the stop fails below: improv_ble_start refuses from now on */
    rc = nimble_port_stop();
    if (rc == 0) {
        vTaskDelay(pdMS_TO_TICKS(50)); /* the host's task leaves nimble_port_run and deletes itself */
        r = nimble_port_deinit();
    }
    synced = false;
    h_state = h_error = h_result = h_code = 0;
    if (rc != 0 || r != ESP_OK) {
        ESP_LOGE(TAG, "BLE não desligou (parada %d, deinit %s)", rc, esp_err_to_name(r));
        return rc == 0; /* stopped but not deinitialized: no host task any more, the queue may go */
    }
    deinit = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    /* Each target's own release of the BT's .bss and .data (the host's and the controller's) and, on the ESP32, of the
     * controller's DRAM reserved for the ROM (its exchange memory, .bss and .data): ESP_BT_MODE_BTDM on the ESP32
     * (BLE alone frees none of its BSS or data there; the Classic BT's region went at the start), ESP_BT_MODE_BLE on
     * the S3, C3 and C6 (where BLE is all there is). After it, a BT call would write over what is now heap, the
     * controller's table of regions among it: improv_ble_start refuses a second start (ble_started). */
#if CONFIG_DEVUI_TEST_HOOKS
    if (ctl.ble_keep_mem) { /* the control: the stack off and its memory kept, to see what the release gives */
        ESP_LOGW(TAG, "controle: memória do BT mantida (ble_keep_mem)");
        r = ESP_ERR_NOT_FINISHED;
    } else
#endif
    {
#if CONFIG_IDF_TARGET_ESP32
        r = esp_bt_mem_release(ESP_BT_MODE_BTDM);
#else
        r = esp_bt_mem_release(ESP_BT_MODE_BLE);
#endif
    }
    ESP_LOGI(TAG, "BLE desligado até o próximo boot (memória do BT: %s); heap livre %u -> %u (deinit) -> %u B",
             esp_err_to_name(r), (unsigned)before, (unsigned)deinit,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return true;
}

/* The Wi-Fi blocks for up to 20 s and the URL's wait polls: both here, never in the host's task. */
static void improv_task(void *arg)
{
    static packet_t pk; /* static: 259 B off the stack */
    (void)arg;
    for (;;) {
        if (xQueueReceive(packets, &pk, pdMS_TO_TICKS(POLL_MS)) == pdTRUE) {
            do_rpc(pk.p, pk.n);
        }
        improv_core_url_poll(&ble_link);
        state_update(); /* the Wi-Fi may have come or gone by itself */
        code_update();
        /* a result still waiting for its URL (a Wi-Fi given at the window's end) goes first: its wait is bounded
         * (improv_url_step), and the client hears of it instead of losing the connection without an answer */
        /* nor a command already in the queue (a write at the window's end): it gets its answer (refused, after the
         * window) instead of going with the queue */
        if (ble_link.pending == 0 && uxQueueMessagesWaiting(packets) == 0 && must_stop()) {
            break;
        }
    }
    ESP_LOGI(TAG, "a placa tem dono e a janela de %lld s depois do boot acabou: desligando o BLE",
             (long long)(window_end_us / 1000000LL));
    if (ble_off()) {
        vQueueDelete(packets);
        packets = NULL;
    }
#if CONFIG_DEVUI_TEST_HOOKS
    if (ctl.ble_again) { /* the control of the second start: refused, and the board goes on */
        ESP_LOGW(TAG, "controle: pedindo o BLE de novo (ble_again)");
        improv_ble_start();
        ESP_LOGW(TAG, "controle: improv_ble_start voltou; heap livre %u B",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
#endif
    vTaskDelete(NULL);
}

/* The bytes of one write to the RPC command: whole packets go to the improv task. */
static void rpc_bytes(const uint8_t *b, uint16_t n)
{
    static packet_t pk;
    for (uint16_t i = 0; i < n; i++) {
        size_t whole = improv_ble_rx_byte(&rx, b[i]);
        if (whole != 0) {
            pk.n = (uint16_t)whole;
            memcpy(pk.p, rx.p, whole);
            if (xQueueSend(packets, &pk, 0) != pdTRUE) {
                ESP_LOGW(TAG, "comando descartado: o anterior ainda está em andamento");
            }
        }
    }
}

static int access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    uint8_t b[PACKET_MAX];
    size_t n = 0;
    (void)conn;
    (void)attr;
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t got = 0;
        if ((uintptr_t)arg != A_RPC || OS_MBUF_PKTLEN(ctxt->om) > sizeof b) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        if (ble_hs_mbuf_to_flat(ctxt->om, b, sizeof b, &got) != 0) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        rpc_bytes(b, got);
        return 0;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    switch ((uintptr_t)arg) {
    case A_STATE:
        taskENTER_CRITICAL(&lock);
        b[n++] = state;
        taskEXIT_CRITICAL(&lock);
        break;
    case A_ERROR:
        taskENTER_CRITICAL(&lock);
        b[n++] = error_st;
        taskEXIT_CRITICAL(&lock);
        break;
    case A_RESULT:
        taskENTER_CRITICAL(&lock);
        memcpy(b, result, result_len);
        n = result_len;
        taskEXIT_CRITICAL(&lock);
        break;
    case A_CAPS:
        b[n++] = CAPS;
        break;
    case A_CODE: { /* the code without owner, or nothing (improv_core_code) */
        char c[9];
        n = improv_core_code(c);
        memcpy(b, c, n);
        break;
    }
    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
    return os_mbuf_append(ctxt->om, b, n) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_svc_def services[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &svc_improv.u,
        .characteristics =
            (struct ble_gatt_chr_def[]){
                {.uuid = &chr_state.u, .access_cb = access, .arg = (void *)A_STATE,
                 .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &h_state},
                {.uuid = &chr_error.u, .access_cb = access, .arg = (void *)A_ERROR,
                 .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &h_error},
                {.uuid = &chr_rpc.u, .access_cb = access, .arg = (void *)A_RPC, .flags = BLE_GATT_CHR_F_WRITE},
                {.uuid = &chr_result.u, .access_cb = access, .arg = (void *)A_RESULT,
                 .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &h_result},
                {.uuid = &chr_caps.u, .access_cb = access, .arg = (void *)A_CAPS, .flags = BLE_GATT_CHR_F_READ},
                {0},
            },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &svc_bw.u,
        .characteristics =
            (struct ble_gatt_chr_def[]){
                {.uuid = &chr_code.u, .access_cb = access, .arg = (void *)A_CODE,
                 .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &h_code},
                {0},
            },
    },
    {0},
};

static int gap_event(struct ble_gap_event *ev, void *arg);

/* The advertisement (31 B, all of it): the flags, the Improv service and its service data, in one, as the protocol
 * asks (no scan needed); the name goes in the scan response. */
static void advertise(void)
{
    struct ble_hs_adv_fields f = {0}, rsp = {0};
    struct ble_gap_adv_params p = {0};
    uint8_t sd[8] = {0x77, 0x46, 0, CAPS, 0, 0, 0, 0}; /* UUID 0x4677 (little-endian), state, capabilities, 4 zeros */
    int rc;
    if (stopping) {
        return;
    }
    taskENTER_CRITICAL(&lock);
    sd[2] = state;
    taskEXIT_CRITICAL(&lock);
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.uuids128 = &svc_improv;
    f.num_uuids128 = 1;
    f.uuids128_is_complete = 1;
    f.svc_data_uuid16 = sd;
    f.svc_data_uuid16_len = sizeof sd;
    rc = ble_gap_adv_set_fields(&f);
    if (rc == 0) {
        rsp.name = (uint8_t *)name;
        rsp.name_len = (uint8_t)strlen(name);
        rsp.name_is_complete = 1;
        rc = ble_gap_adv_rsp_set_fields(&rsp);
    }
    if (rc != 0) {
        ESP_LOGE(TAG, "anúncio: dados recusados (%d)", rc);
        return;
    }
    if (ble_gap_adv_active()) {
        return; /* the data changed in place */
    }
    p.conn_mode = BLE_GAP_CONN_MODE_UND;
    p.disc_mode = BLE_GAP_DISC_MODE_GEN;
    rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "anúncio: não começou (%d)", rc);
    }
}

static int gap_event(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        ESP_LOGI(TAG, "cliente %s", ev->connect.status == 0 ? "conectado" : "não conectou");
        rx.n = 0;
        if (ev->connect.status != 0) {
            advertise();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "cliente desconectado (motivo 0x%x)", ev->disconnect.reason);
        rx.n = 0;
        advertise();
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        break;
    default:
        break;
    }
    return 0;
}

static void on_sync(void)
{
    if (ble_hs_util_ensure_addr(0) != 0 || ble_hs_id_infer_auto(0, &own_addr_type) != 0) {
        ESP_LOGE(TAG, "sem endereço BLE");
        return;
    }
    synced = true;
    advertise();
    ESP_LOGI(TAG, "anunciando como %s (Improv e o código de pareamento)", name);
}

static void on_reset(int reason)
{
    synced = false;
    ESP_LOGW(TAG, "host BLE reiniciado (%d)", reason);
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run(); /* returns only at nimble_port_stop() */
    nimble_port_freertos_deinit();
}

bool improv_ble_off_for_good(void)
{
    return off_for_good;
}

void improv_ble_start(void)
{
    static bool ble_started; /* once per boot: after ble_off the BT's memory may be heap (esp_bt_mem_release) */
    uint8_t mac[6] = {0};
    esp_err_t r;
    size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (ble_started) {
        ESP_LOGW(TAG, "BLE pedido de novo neste boot: recusado, ele só volta no próximo boot");
        return;
    }
    ble_started = true;
    improv_core_start();
#if CONFIG_DEVUI_TEST_HOOKS
    if (ctl.ble_window_s > 0) { /* the test control ble_window=N: a shorter window, for the measurements */
        window_end_us = (int64_t)ctl.ble_window_s * 1000000LL;
        ESP_LOGW(TAG, "controle: janela do BLE com dono de %d s", ctl.ble_window_s);
    }
#endif
    packets = xQueueCreate(1, sizeof(packet_t));
#if CONFIG_IDF_TARGET_ESP32
    (void)esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT); /* BLE only: the Classic BT's memory to the heap */
#endif
    r = nimble_port_init();
    if (r != ESP_OK) {
        ESP_LOGE(TAG, "NimBLE não iniciou: %s", esp_err_to_name(r));
        return;
    }
    (void)esp_read_mac(mac, ESP_MAC_BT);
    snprintf(name, sizeof name, "BW-LED-%02X%02X", mac[4], mac[5]);
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (ble_gatts_count_cfg(services) != 0 || ble_gatts_add_svcs(services) != 0) {
        ESP_LOGE(TAG, "serviços GATT recusados");
        return;
    }
    (void)ble_svc_gap_device_name_set(name);
    xTaskCreate(improv_task, "improv_ble", CONFIG_EXAMPLE_IMPROV_BLE_STACK, NULL, 2, NULL);
    nimble_port_freertos_init(host_task);
    ESP_LOGI(TAG, "BLE ligado; heap livre %u -> %u B", (unsigned)before,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}
#endif /* CONFIG_EXAMPLE_IMPROV_BLE */

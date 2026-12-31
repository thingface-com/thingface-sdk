/* Improv Serial in the SDK (devui_improv; F1 T2.17 in the LED example, a component since 25/11/2026 for the community
 * projects' install: D-C18 of the hub's proposal 2026-11-25-dispositivos-da-comunidade; scope §6.11, Q16): the console's
 * serial reads the Improv packets of the CLI
 * (tools/improv_cli.py) or of ESP Web Tools, sets the Wi-Fi it is given, and answers with the redirect URL: the base of
 * the pairing page the cloud sent in the HELLO_ACK (kept by the SDK in its NVS) plus the code, as the SDK's
 * DEVUI_EV_PAIR_CODE gives it. Never a host of the firmware: with no base stored, no URL goes out (an empty list).
 *
 * Protocol (improv-wifi.com/serial, version 1): "IMPROV" | version | type | length | data | checksum (the sum of every
 * byte before it). Types: 0x01 current state, 0x02 error state, 0x03 RPC command, 0x04 RPC result. Commands: 0x01 send
 * Wi-Fi settings, 0x02 request current state, 0x03 request device information, 0x04 request scanned networks; and the
 * vendor's 0xF0 (F2 T10.4): a trust order brought locally (scope §10.5), in pieces of up to 249 B, each one
 * total (u16 LE) | offset (u16 LE) | bytes, from offset 0 in a row; at the last piece the order goes to
 * devui_trust_order_local, and the result says "aceita", "recusada" (the reason on the log) or "indisponivel" (the SDK
 * stopped, or a build with no order keys); each earlier piece answers "parte".
 *
 * The same serial carries the log and, in an app that wants them, its own lines (the LED example's test controls): this
 * task reads it, takes the Improv packets and hands every other line to the app's callback (devui_improv_start).
 *
 * The Wi-Fi, the redirect URL and its wait are the core's (improv_core.c), shared with Improv over BLE (improv_ble.c,
 * F2 T12.2); this file frames them on the serial.
 *
 * Two things the clients need (F2 T12.8: after a reinstall without erase, ESP Web Tools missed Improv 2 times in 4):
 * - ESP Web Tools takes a packet only at the start of a line: 9 bytes after a newline that do not begin with "IMPROV"
 *   make it skip to the next newline, packet and all. So each packet starts with a newline of its own, and the log
 *   never cuts into one: the console goes through the same driver as the packets (the VFS of the IDF writes straight
 *   to the FIFO otherwise, beside the driver's interrupt), and a packet goes out holding stdout's lock, between two
 *   whole log lines.
 * - The answer to a request never waits in the task that reads: a board that kept its Wi-Fi says "provisioned" at
 *   once, and the URL follows when the code comes (see url_poll). While it waited here, the requests ESP Web Tools
 *   repeats every second piled up, each one waiting again, and the device information it asks next came after its
 *   30 s. */

#include "devui_improv.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "improv_core.h"
#include "mbedtls/platform_util.h"
#include "soc/soc_caps.h"
#if CONFIG_ESP_CONSOLE_UART
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#endif
#if SOC_USB_SERIAL_JTAG_SUPPORTED && CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG_ENABLED
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "hal/usb_serial_jtag_ll.h"
#define CONSOLE_USJ 1
#else
#define CONSOLE_USJ 0
#endif

#define IMPROV_VERSION 1
#define T_STATE 0x01
#define T_ERROR 0x02
#define T_RPC 0x03
#define T_RESULT 0x04
#define CMD_WIFI 0x01
#define CMD_STATE 0x02
#define CMD_INFO 0x03
#define CMD_SCAN 0x04
#define CMD_ORDER 0xF0 /* the vendor's: a trust order brought by the serial, in pieces (F2 T10.4, scope §10.5) */
#define ORDER_MAX 4093u /* the object, at most (DEVUI_ORDER_MAX of the core, spec §13b.2) */
#define ST_READY 0x02 /* "authorized": ready to take the Wi-Fi */
#define ST_PROVISIONING 0x03
#define ST_PROVISIONED 0x04
#define ERR_NONE IMPROV_ERR_NONE
#define ERR_INVALID IMPROV_ERR_INVALID
#define ERR_UNKNOWN_CMD IMPROV_ERR_UNKNOWN_CMD
#define ERR_NO_CONNECT IMPROV_ERR_NO_CONNECT
#define PACKET_MAX (6u + 3u + 255u + 1u) /* "IMPROV", version, type, length, the data, the checksum */
/* The RX ring of the console's driver: a whole packet, with room to spare. The USB-Serial/JTAG driver's ISR reads each
 * USB packet (64 B) off the FIFO and drops it when the ring has no room (no flow control: the host never waits), and
 * this task may be asleep for 20 ms in the UART's read (the S3 and the C3 keep the console on the UART with the
 * USB-Serial/JTAG as the secondary one). With the driver's default of 256 B, a packet longer than that could lose its
 * last USB packet: the parser then waited for the bytes that never came, and the next packet completed it as "pacote
 * inválido" (the 0xF0 pieces of 249 B, 265 B on the wire, in the T10.5). Measured on the S3 on 23/10, 20 packets per
 * size: up to 256 B, 80 of 80 whole; from 257 to 265 B, 38 of 60; with this ring, 100 of 100. One packet is in flight
 * at a time: the clients wait for each answer (tools/improv_cli.py, ESP Web Tools). */
#define SERIAL_RX_BUF 1024
_Static_assert(SERIAL_RX_BUF >= 2u * PACKET_MAX, "the serial's RX ring must hold a whole Improv packet");

static const char *TAG = "improv";
static devui_improv_line_cb on_line; /* the app's lines (no Improv packet), or NULL */
/* Bytes to the console's serial, as one piece: stdout's lock keeps every log line whole before or after it, and,
 * with the console's VFS on the driver (improv_start), the log's bytes queue behind these in the same buffer. */
static void out(const uint8_t *p, size_t n)
{
    flockfile(stdout);
    fflush(stdout);
#if CONSOLE_USJ
    usb_serial_jtag_write_bytes(p, n, pdMS_TO_TICKS(100));
#endif
#if CONFIG_ESP_CONSOLE_UART
    uart_write_bytes(CONFIG_ESP_CONSOLE_UART_NUM, p, n);
#endif
    funlockfile(stdout);
}

static void send_packet(uint8_t type, const uint8_t *data, uint8_t len)
{
    uint8_t p[1 + 6 + 3 + 255 + 2];
    size_t n = 0;
    uint8_t sum = 0;
    p[n++] = '\n'; /* the packet starts a line: ESP Web Tools takes packets only there (the checksum skips it) */
    memcpy(p + n, "IMPROV", 6);
    n += 6;
    p[n++] = IMPROV_VERSION;
    p[n++] = type;
    p[n++] = len;
    memcpy(p + n, data, len);
    n += len;
    for (size_t i = 1; i < n; i++) {
        sum = (uint8_t)(sum + p[i]);
    }
    p[n++] = sum;
    p[n++] = '\n'; /* the clients skip it; it keeps the log readable */
    out(p, n);
}

static void send_state(uint8_t st)
{
    send_packet(T_STATE, &st, 1);
}

static void send_error(uint8_t e)
{
    send_packet(T_ERROR, &e, 1);
}

/* An RPC result: the command, the length of the rest, then each string with its length. */
static void send_result(uint8_t cmd, const char *const *s, int n)
{
    uint8_t d[255];
    size_t used = 2;
    d[0] = cmd;
    for (int i = 0; i < n; i++) {
        size_t l = strlen(s[i]);
        if (l > 0xFF || used + 1 + l > sizeof d) {
            break;
        }
        d[used++] = (uint8_t)l;
        memcpy(d + used, s[i], l);
        used += l;
    }
    d[1] = (uint8_t)(used - 2);
    send_packet(T_RESULT, d, (uint8_t)used);
}

/* The networks the board sees (Improv's "request scanned Wi-Fi networks", 1.11.0; the portal shows them as a list to
 * pick from, a request of 25/11): one RPC result per network, its SSID, its RSSI and whether it asks a
 * password ("YES"/"NO"), the strongest of each SSID once, at most SCAN_MAX of them, hidden ones left out; then the
 * empty result that ends the list. A scan the radio refuses (busy connecting, Wi-Fi off) ends the list empty: the
 * portal then asks the network by name, as before. Blocking (about 2 s), in this task, which only reads the serial. */
#define SCAN_MAX 20
static void send_scan(void)
{
    uint16_t n = 0;
    wifi_ap_record_t *aps = NULL;
    if (esp_wifi_scan_start(NULL, true) == ESP_OK && esp_wifi_scan_get_ap_num(&n) == ESP_OK && n > 0) {
        if (n > 40) {
            n = 40;
        }
        aps = calloc(n, sizeof *aps);
        if (aps == NULL || esp_wifi_scan_get_ap_records(&n, aps) != ESP_OK) {
            n = 0;
        }
    } else {
        n = 0;
        esp_wifi_clear_ap_list();
    }
    int sent = 0;
    /* the records come strongest first: the first of each SSID is its best */
    for (uint16_t i = 0; i < n && sent < SCAN_MAX; i++) {
        const char *ssid = (const char *)aps[i].ssid;
        if (ssid[0] == '\0') {
            continue;
        }
        bool seen = false;
        for (uint16_t j = 0; j < i && !seen; j++) {
            seen = strncmp((const char *)aps[j].ssid, ssid, sizeof aps[j].ssid) == 0;
        }
        if (seen) {
            continue;
        }
        char rssi[8];
        snprintf(rssi, sizeof rssi, "%d", aps[i].rssi);
        const char *row[3] = {ssid, rssi, aps[i].authmode == WIFI_AUTH_OPEN ? "NO" : "YES"};
        send_result(CMD_SCAN, row, 3);
        sent++;
    }
    free(aps);
    send_result(CMD_SCAN, NULL, 0);
}

static improv_link_t serial_link = {.result = send_result}; /* the results waiting for the URL (the reader only) */

static void provisioning(void)
{
    send_error(ERR_NONE);
    send_state(ST_PROVISIONING);
}

static void do_wifi(const uint8_t *d, uint8_t len)
{
    uint8_t r = improv_core_join(d, len, false, provisioning);
    if (r != ERR_NONE) {
        send_error(r);
        if (r == ERR_NO_CONNECT) {
            send_state(ST_READY);
        }
        return;
    }
    send_state(ST_PROVISIONED);
    improv_core_url_wait(&serial_link, CMD_WIFI);
}

/* One piece of a trust order (CMD_ORDER); only the reader task touches these. The object's buffer lives only while an
 * order is coming, with the size the order says (the memory's review of 27/11/2026: until then it was 4,093 B of
 * static RAM in every firmware with Improv, for an operation of the factory or of the support). It goes back when the
 * order ends, when a piece is refused and when another order begins; any other command in the middle of an order
 * leaves it as it is, as before. An order left unfinished keeps its buffer until the next one, or the restart. */
static uint8_t *order_buf;
static size_t order_have, order_total;

static void order_drop(void)
{
    free(order_buf);
    order_buf = NULL;
    order_total = order_have = 0;
}

static void do_order(const uint8_t *p, uint8_t n)
{
    const char *r[1] = {"parte"};
    size_t total, off, k;
    devui_err_t rc;
    if (n < 4) {
        send_error(ERR_INVALID);
        return;
    }
    total = (size_t)p[0] | ((size_t)p[1] << 8);
    off = (size_t)p[2] | ((size_t)p[3] << 8);
    k = n - 4u;
    if (off == 0) { /* a new order: whatever came before is dropped */
        order_drop();
        if (total == 0 || total > ORDER_MAX) {
            send_error(ERR_INVALID);
            return;
        }
        order_buf = (uint8_t *)malloc(total);
        if (order_buf == NULL) { /* no heap for it now: the order was not looked at, and may be sent again */
            r[0] = "indisponivel";
            ESP_LOGW(TAG, "ordem pela serial: sem memória para os %u B dela", (unsigned)total);
            send_result(CMD_ORDER, r, 1);
            return;
        }
        order_total = total;
    }
    if (order_buf == NULL || total == 0 || total != order_total || off != order_have || off + k > total) {
        order_drop();
        send_error(ERR_INVALID);
        return;
    }
    memcpy(order_buf + off, p + 4, k);
    order_have += k;
    if (order_have < total) {
        send_result(CMD_ORDER, r, 1);
        return;
    }
    rc = devui_trust_order_local(order_buf, total);
    order_drop();
    r[0] = rc == ESP_OK ? "aceita" : rc == ESP_ERR_INVALID_ARG ? "recusada" : "indisponivel";
    ESP_LOGI(TAG, "ordem pela serial: %s (%s)", r[0], esp_err_to_name(rc));
    send_result(CMD_ORDER, r, 1);
}

static void do_rpc(const uint8_t *d, uint8_t len)
{
    if (len < 2 || d[1] + 2u != len) {
        send_error(ERR_INVALID);
        return;
    }
    switch (d[0]) {
    case CMD_WIFI:
        do_wifi(d + 2, d[1]);
        break;
    case CMD_STATE:
        if (improv_core_connected()) {
            send_state(ST_PROVISIONED);
            improv_core_url_wait(&serial_link, CMD_STATE);
        } else {
            send_state(ST_READY);
        }
        break;
    case CMD_INFO: {
        const esp_app_desc_t *a = esp_app_get_description();
        const char *info[4] = {a->project_name, a->version, CONFIG_IDF_TARGET, CONFIG_DEVUI_IMPROV_DEVICE_NAME};
        send_result(CMD_INFO, info, 4);
        break;
    }
    case CMD_SCAN:
        send_scan();
        break;
    case CMD_ORDER:
        do_order(d + 2, d[1]);
        break;
    default:
        send_error(ERR_UNKNOWN_CMD);
        break;
    }
}

/* One byte of the serial: an Improv packet, or a line of text (the app's, devui_improv_start). */
static void feed(uint8_t b)
{
    static uint8_t p[6 + 3 + 255 + 1];
    static size_t n;
    static char line[160];
    static size_t ln;
    if (n < 6) {
        if (b == (uint8_t)"IMPROV"[n]) {
            p[n++] = b;
            return;
        }
        n = 0;
        if (b == 'I') {
            p[n++] = b;
            return;
        }
        if (on_line == NULL) {
            return;
        }
        if (b == '\r' || b == '\n') {
            line[ln] = '\0';
            if (ln > 0) {
                on_line(line);
            }
            ln = 0;
        } else if (ln < sizeof line - 1) {
            line[ln++] = (char)b;
        }
        return;
    }
    p[n++] = b;
    if (n < 9 || n < 9u + p[8] + 1u) {
        return;
    }
    {
        uint8_t sum = 0;
        size_t len = 9u + p[8];
        for (size_t i = 0; i < len; i++) {
            sum = (uint8_t)(sum + p[i]);
        }
        n = 0;
        if (p[6] != IMPROV_VERSION || sum != p[len]) {
            send_error(ERR_INVALID);
        } else if (p[7] == T_RPC) {
            do_rpc(p + 9, p[8]);
        }
        mbedtls_platform_zeroize(p, sizeof p); /* it may carry the Wi-Fi password */
    }
}

static void reader(void *arg)
{
    (void)arg;
    for (;;) {
        uint8_t b[64];
        int got = 0;
#if CONSOLE_USJ
        got = usb_serial_jtag_read_bytes(b, sizeof b, pdMS_TO_TICKS(20));
#endif
#if CONFIG_ESP_CONSOLE_UART
        if (got <= 0) {
            got = uart_read_bytes(CONFIG_ESP_CONSOLE_UART_NUM, b, sizeof b, pdMS_TO_TICKS(20));
        }
#endif
        for (int i = 0; i < got; i++) {
            feed(b[i]);
        }
        mbedtls_platform_zeroize(b, sizeof b);
        improv_core_url_poll(&serial_link);
    }
}

void devui_improv_start(devui_improv_line_cb lines)
{
    static bool started;
    if (started) {
        return;
    }
    started = true;
    on_line = lines;
    improv_core_start();
#if CONSOLE_USJ
    usb_serial_jtag_driver_config_t uc = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    uc.rx_buffer_size = SERIAL_RX_BUF; /* the default 256 B does not hold a packet of 0xF0 (see SERIAL_RX_BUF) */
    /* The boot leaves interrupts of the USB-Serial/JTAG enabled (0x206 on the C3: SOF, OUT_RECV_PKT and BUS_RESET),
     * and the driver's ISR serves only OUT_RECV_PKT and IN_EMPTY. Once the driver puts its ISR on the line, the SOF
     * the host sends every 1 ms holds that level interrupt up, and the ISR runs again and again until the IDF's tick
     * hook clears the SOF (its USB connection monitor, once a tick): on the C3, 90 to 95% of the only core went to
     * that ISR, and the TLS handshake of the SDK took longer than the gateway's 10 s (fix of 15/10). All masked here;
     * the driver enables what it serves (OUT_RECV_PKT at install, IN_EMPTY when it has something to send), and the
     * monitor reads the raw SOF, which no mask hides. */
    usb_serial_jtag_ll_disable_intr_mask(usb_serial_jtag_ll_get_intr_ena_status());
    if (usb_serial_jtag_driver_install(&uc) == ESP_OK) {
        usb_serial_jtag_vfs_use_driver(); /* the log through the driver too: behind the packets, never inside them */
    }
#endif
#if CONFIG_ESP_CONSOLE_UART
    if (uart_driver_install(CONFIG_ESP_CONSOLE_UART_NUM, 512, 0, 0, NULL, 0) == ESP_OK) {
        uart_vfs_dev_use_driver(CONFIG_ESP_CONSOLE_UART_NUM); /* the same, on the UART */
    }
#endif
    xTaskCreate(reader, "improv", CONFIG_DEVUI_IMPROV_SERIAL_STACK, NULL, 2, NULL);
}

void devui_improv_on_event(const devui_event_t *ev)
{
    improv_core_on_event(ev);
}

void devui_improv_set_owned(bool owned)
{
    improv_core_set_owned(owned);
}

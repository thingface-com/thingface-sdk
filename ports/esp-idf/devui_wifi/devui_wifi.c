/* devui_wifi (devui_wifi.h; proposal 2026-12-17-wifi-pelo-celular of the hub): the board's network, its page and its
 * DNS, the scan, the test of the network the page chose, and the station's connection while the module runs.
 *
 * Two lifetimes (the proposal's §3.8: RAM only while the board's network is up):
 *   - ctl_t, while the module runs: the config, two mutexes, a 1 s esp_timer, the home network (a copy of what the
 *     driver keeps in its NVS) and the station's state (a few hundred bytes on the heap; the only static is the
 *     pointer to it). The timer joins the home network again every 10 s while it is away, and opens the board's
 *     network when it should (wifi_setup_core.c, ws_should_open).
 *   - open_t, while the board's network is up: the access point, the DHCP option 114, the DNS socket, the page's
 *     HTTP server, the scan's JSON and one task that runs them all. Closing stops the server, closes the socket,
 *     turns the access point off, frees the task and the memory. The access point's netif stays from the first
 *     opening on (ctl_t.ap_netif): made and destroyed at each opening, it leaked.
 *
 * The driver's storage stays in RAM while the module runs: the board's network (its password included) never goes to
 * the flash, and a network the page tests reaches the flash only once it worked (keep). After a test that failed, or
 * the board's network closing in the middle of one, the home network goes back to the driver (home_restore), so the
 * board never stays on a network that was only tried. A network given to the station from outside the module (Improv
 * Serial, the app's own code), in RAM like everything else, becomes the home network once it gives an IP (adopt).
 * The driver skips the flash when a config equals the one it runs with, which a network that worked always does:
 * sta_save writes another config first (measured on the S3, 18/12: without it the flash kept nothing).
 *
 * The mutex guards the state; the driver (esp_wifi_*, the NVS) is called outside it, with decisions taken under it
 * (the event handler and the esp_timer wait on that mutex, and the driver may wait on the event loop).
 *
 * The page and its API answer only on the access point: the request's local address is the access point's and its
 * peer is on the access point's subnet (a packet sent from the home network to the access point's address, which lwIP
 * takes on any interface, is refused). A POST must carry the page's own header (X-Devui-Wifi), so no other site's page
 * can post a form to it. The passwords never reach the log, and each copy of one is zeroed after its use with
 * mbedtls_platform_zeroize: a memset of what is not read again is dropped by the compiler (seen on the ESP32-C3). */
#include "devui_wifi.h"
#include "devui_esp_net.h"

#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "wifi_setup_core.h"
#include "wifi_setup_page.h"

static const char *TAG = "devui_wifi";

#ifndef CONFIG_DEVUI_WIFI_TASK_STACK
#define CONFIG_DEVUI_WIFI_TASK_STACK 4096
#endif
#ifndef CONFIG_DEVUI_WIFI_HTTP_STACK
#define CONFIG_DEVUI_WIFI_HTTP_STACK 4096
#endif

/* the reasons wifi_setup_core.c names are ESP-IDF's */
_Static_assert(WS_REASON_MIC_FAILURE == WIFI_REASON_MIC_FAILURE, "reason");
_Static_assert(WS_REASON_4WAY_HANDSHAKE_TIMEOUT == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, "reason");
_Static_assert(WS_REASON_802_1X_AUTH_FAILED == WIFI_REASON_802_1X_AUTH_FAILED, "reason");
_Static_assert(WS_REASON_BEACON_TIMEOUT == WIFI_REASON_BEACON_TIMEOUT, "reason");
_Static_assert(WS_REASON_NO_AP_FOUND == WIFI_REASON_NO_AP_FOUND, "reason");
_Static_assert(WS_REASON_AUTH_FAIL == WIFI_REASON_AUTH_FAIL, "reason");
_Static_assert(WS_REASON_ASSOC_FAIL == WIFI_REASON_ASSOC_FAIL, "reason");
_Static_assert(WS_REASON_HANDSHAKE_TIMEOUT == WIFI_REASON_HANDSHAKE_TIMEOUT, "reason");
_Static_assert(WS_REASON_CONNECTION_FAIL == WIFI_REASON_CONNECTION_FAIL, "reason");
_Static_assert(WS_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY == WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY, "reason");
_Static_assert(WS_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD == WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD, "reason");
_Static_assert(WS_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD == WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD, "reason");
_Static_assert(DEVUI_WIFI_PASS_BUF == WS_PASS_MAX + 1, "the header's buffer is the core's longest password");

#define RECONNECT_EVERY_MS 10000u /* the home network away, the board's network closed: join again this often */
#define TICK_MS 100               /* the open task's loop (the DNS socket's wait) */
#define DISC_WAIT_MS 2000u        /* a test starts after the station's last connection is down (or this long) */
#define SCAN_RETRY_MS 2000u       /* a scan the driver refused (the station busy) is asked again this much later */
#define MAX_NETS 20               /* networks kept from a scan */
#define NETS_JSON_MAX 1600        /* their JSON: the list stops at what fits (ws_networks_json) */
/* the state's JSON at its worst: the product (64 B, up to 384 escaped), the board's network (32), a chosen name of 32
 * control characters (192), the pairing link (160) and the rest */
#define STATE_JSON_MAX 1024
#define PRODUCT_MAX 64
#define BODY_MAX 300              /* the form the page posts */
#define POST_HEADER "X-Devui-Wifi"
#define NVS_NS "devui_wifi"
#define NVS_PASS "ap_pass"
/* the page's address in the DHCP option 114 (RFC 8910): a literal, since the netif keeps the pointer; with an access
 * point on another address the option is left out and the phones' connectivity checks open the page */
#define DEFAULT_AP_IP "192.168.4.1"
#define CAPTIVE_URI "http://" DEFAULT_AP_IP "/"

typedef struct open_s open_t;

typedef enum {
    JOIN_NONE,       /* no test runs */
    JOIN_AWAIT_DISC, /* the station's last connection is going down (its late events are not the test's) */
    JOIN_RUNNING,    /* the network chosen was given to the driver: its events are the test's */
} join_phase_t;

/* while the module runs */
typedef struct {
    devui_wifi_setup_config_t cfg;
    SemaphoreHandle_t lock;
    SemaphoreHandle_t pass_lock; /* the fixed password's read-or-draw in the NVS */
    esp_timer_handle_t timer;
    esp_event_handler_instance_t wifi_h, ip_h;
    wifi_config_t home;   /* the home network (empty: none), as the driver keeps it in its NVS */
    bool sta_up;          /* the station has an IP */
    bool adopt_check;     /* an IP outside a test: maybe a network given from outside (adopt, on the timer) */
    uint32_t down_since;  /* since when it has none */
    uint32_t last_connect;
    bool hold;            /* no opening by itself before hold_until (closed by the app, or a failed opening) */
    uint32_t hold_until;
    bool reopen, reopen_manual; /* asked while the board's network was closing: open again once it is down */
    bool online;          /* DEVUI_EV_ONLINE, and not a late one of a connection before the test */
    char pair_url[161];
    /* the network chosen, for the events that come once the board's network closed before the cloud (HANDOFF) */
    char chosen[33];
    bool cloud_wait;      /* the board's network closed for the cloud's TLS: JOINED or NO_INTERNET still to come */
    bool cloud_failed;    /* the cloud did not answer: the board's network opens again in "sem_internet" */
    uint32_t cloud_since; /* the IP of the network chosen */
    open_t *open;         /* non-NULL while the board's network is up (or closing) */
    /* the access point's netif: the core's on Arduino; on ESP-IDF made at the first opening and kept, since making and
     * destroying it at each opening left ~90 B of the heap behind every time (measured on the S3, 18/12) */
    esp_netif_t *ap_netif;
} ctl_t;

/* while the board's network is up */
struct open_s {
    TaskHandle_t task;
    volatile bool stop;
    bool by_app;          /* closed by devui_wifi_setup_close */
    esp_netif_t *ap;
    httpd_handle_t http;
    int dns;
    uint8_t *dnsbuf;      /* a query, and then its answer in place */
    char ap_ssid[WS_SSID_MAX + 1];
    char ap_pass[WS_PASS_MAX + 1];
    char ap_ip[16];
    uint32_t ip, mask;    /* the AP's address and netmask, network order */
    int phones;
    bool phones_changed;
    /* the scan */
    bool scan_wanted, scanning, scan_done;
    uint32_t scan_retry_at;
    char *nets_json;
    /* the test of the network the page chose */
    bool join_wanted;
    uint8_t want_ssid[33];
    size_t want_len;
    char want_pass[65];
    join_phase_t phase;
    bool tested;          /* a test gave the driver another network: the home one goes back unless it worked */
    ws_state_t state;
    int passo;            /* the step "Conectando" shows */
    uint8_t ssid[33];
    size_t ssid_len;
    uint32_t disc_at, join_at, ip_at, done_at, retry_at;
    bool disc_seen, got_ip, failed;
    int reason;
    int key_refusals;     /* refusals of the key in this test (WS_JOIN_KEY_TRIES) */
    bool kept;            /* the network chosen gave an IP: it is the stored one (keep), never restored away */
    uint32_t handoff_at;  /* WS_STATE_HANDOFF since */
    bool handoff_read;    /* the page read "na_rede" (at handoff_read_at) */
    uint32_t handoff_read_at;
    uint32_t last_retry;  /* the home network tried again every 60 s while the board's network is up (D5) */
    bool manual;          /* opened by the app: the home network's return does not close it */
};

static ctl_t *g;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void lock(void)
{
    xSemaphoreTake(g->lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(g->lock);
}

static void fill_random(uint8_t *buf, size_t n, void *ctx)
{
    (void)ctx;
    esp_fill_random(buf, n);
}

static uint32_t open_after(void)
{
    return g->cfg.open_after_ms != 0 ? g->cfg.open_after_ms : WS_OPEN_AFTER_MS;
}

/* whether the cloud's TLS fits beside the board's network (WS_CLOUD_ROOM_*; the app's cloud_room) */
static bool cloud_fits(size_t free8, size_t largest8)
{
#if CONFIG_MBEDTLS_DYNAMIC_BUFFER
    size_t need = WS_CLOUD_ROOM_DYNAMIC, block = WS_CLOUD_BLOCK_DYNAMIC;
#else
    size_t need = WS_CLOUD_ROOM_STATIC, block = WS_CLOUD_BLOCK_STATIC;
#endif
    if (g->cfg.cloud_room == UINT32_MAX) {
        return false;
    }
    if (g->cfg.cloud_room != 0) {
        need = g->cfg.cloud_room;
    }
    return ws_cloud_fits(free8, largest8, need, block);
}

static bool due(uint32_t at, uint32_t now)
{
    return (int32_t)(now - at) >= 0;
}

/* ---- the events to the app ---- */

static void emit(devui_wifi_setup_kind_t kind, open_t *o, const char *qr)
{
    if (g->cfg.on_event == NULL) {
        return;
    }
    devui_wifi_setup_event_t ev = {.kind = kind, .phones = o != NULL ? o->phones : 0};
    char chosen[33];
    bool names = (kind >= DEVUI_WIFI_SETUP_TRYING && kind <= DEVUI_WIFI_SETUP_JOINED) ||
                 kind == DEVUI_WIFI_SETUP_CONNECTED;
    if (o != NULL) {
        ev.ap_ssid = o->ap_ssid;
        if (kind == DEVUI_WIFI_SETUP_OPEN) {
            ev.ap_pass = o->ap_pass;
            ev.qr_text = qr;
        }
        if (names) {
            memcpy(chosen, o->ssid, sizeof chosen);
            chosen[32] = 0;
            ev.ssid = chosen;
        }
    } else if (names) { /* after the board's network closed for the cloud (HANDOFF): the name kept for it */
        lock();
        memcpy(chosen, g->chosen, sizeof chosen);
        unlock();
        chosen[32] = 0;
        ev.ssid = chosen;
    }
    g->cfg.on_event(&ev, g->cfg.ctx);
}

/* ---- the driver's station ---- */

/* gives the driver a station config, in RAM (the module's storage) */
static esp_err_t sta_apply(const wifi_config_t *c)
{
    wifi_config_t copy = *c;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &copy);
    mbedtls_platform_zeroize(&copy, sizeof copy);
    return err;
}

/* a station config to the driver's NVS. The driver writes the flash only when the config differs from the one it runs
 * with, and a network kept after it worked (or given by Improv) is already that one: without the first call nothing
 * reached the flash, and the board lost its network at the next boot (S3, 18/12). listen_interval only matters in
 * power save, and the second call puts it back. */
static esp_err_t sta_save(const wifi_config_t *c)
{
    wifi_config_t other = *c;
    other.sta.listen_interval = (uint16_t)(c->sta.listen_interval + 1);
    esp_err_t err = esp_wifi_set_storage(WIFI_STORAGE_FLASH);
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_STA, &other);
    }
    if (err == ESP_OK) {
        other = *c;
        err = esp_wifi_set_config(WIFI_IF_STA, &other);
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    mbedtls_platform_zeroize(&other, sizeof other);
    return err;
}

/* the home network back to the driver, after a test that did not keep its network */
static void home_restore(void)
{
    wifi_config_t home;
    lock();
    home = g->home;
    unlock();
    esp_wifi_disconnect();
    sta_apply(&home);
    mbedtls_platform_zeroize(&home, sizeof home);
}

/* the network that worked goes to the driver's NVS: it is the home network from now on */
static void keep(void)
{
    wifi_config_t c;
    if (esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK) {
        return;
    }
    esp_err_t err = sta_save(&c);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "a rede não foi guardada na NVS (%s)", esp_err_to_name(err));
    }
    lock();
    g->home = c;
    unlock();
    mbedtls_platform_zeroize(&c, sizeof c);
}

/* ---- the fixed password (DEVUI_WIFI_PASS_FIXED) ---- */

/* read from the NVS, or drawn and kept there once; under its own lock, so the label (devui_wifi_setup_credentials)
 * and the board's network never draw two different ones */
static esp_err_t fixed_pass(char pass[WS_PASS_MAX + 1])
{
    xSemaphoreTake(g->pass_lock, portMAX_DELAY);
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        size_t len = WS_PASS_MAX + 1;
        err = nvs_get_str(h, NVS_PASS, pass, &len);
        if (err != ESP_OK || !ws_password_valid(pass, WS_PASS_FIXED_LEN)) {
            ws_password(pass, WS_PASS_FIXED_LEN, fill_random, NULL);
            err = nvs_set_str(h, NVS_PASS, pass);
            if (err == ESP_OK) {
                err = nvs_commit(h);
            }
        }
        nvs_close(h);
    }
    xSemaphoreGive(g->pass_lock);
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(pass, WS_PASS_MAX + 1);
    }
    return err;
}

static void ap_ssid_of(char ssid[WS_SSID_MAX + 1])
{
    uint8_t mac[6] = {0};
    esp_wifi_get_mac(WIFI_IF_AP, mac);
    ws_ssid(ssid, g->cfg.ssid_prefix, mac);
}

/* ---- the HTTP side ---- */

/* an IPv4 address (network order) of a socket address, also an IPv4-mapped IPv6 one; 0 for anything else */
static uint32_t ipv4_of(const struct sockaddr_storage *a)
{
    if (a->ss_family == AF_INET) {
        return ((const struct sockaddr_in *)a)->sin_addr.s_addr;
    }
#if CONFIG_LWIP_IPV6
    if (a->ss_family == AF_INET6) { /* an IPv4 client on a dual-stack socket: ::ffff:a.b.c.d */
        const uint8_t *b = (const uint8_t *)&((const struct sockaddr_in6 *)a)->sin6_addr;
        static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        uint32_t v4;
        if (memcmp(b, mapped, 12) == 0) {
            memcpy(&v4, b + 12, 4);
            return v4;
        }
    }
#endif
    return 0;
}

/* whether the request came over the access point: to its address, from its subnet (never the home network) */
static bool from_ap(httpd_req_t *req, const open_t *o)
{
    struct sockaddr_storage la, pa;
    socklen_t ln = sizeof la, pn = sizeof pa;
    int fd = httpd_req_to_sockfd(req);
    if (fd < 0 || getsockname(fd, (struct sockaddr *)&la, &ln) != 0 || getpeername(fd, (struct sockaddr *)&pa, &pn) != 0) {
        return false;
    }
    uint32_t local = ipv4_of(&la), peer = ipv4_of(&pa);
    return local != 0 && local == o->ip && peer != 0 && peer != o->ip && (peer & o->mask) == (o->ip & o->mask);
}

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *json, size_t len)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, (ssize_t)len);
}

static esp_err_t redirect(httpd_req_t *req, const open_t *o)
{
    char where[32];
    snprintf(where, sizeof where, "http://%s/", o->ap_ip);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", where);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    /* the iPhone wants a body before it calls it a captive network */
    return httpd_resp_send(req, "Redirect", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t page(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, (const char *)ws_page_gz, (ssize_t)ws_page_gz_len);
}

static esp_err_t networks(httpd_req_t *req, open_t *o)
{
    char *copy = malloc(NETS_JSON_MAX);
    if (copy == NULL) {
        return httpd_resp_send_500(req);
    }
    lock();
    if (o->nets_json != NULL && o->nets_json[0] != 0 && !o->scanning) {
        strlcpy(copy, o->nets_json, NETS_JSON_MAX);
    } else {
        strlcpy(copy, "{\"redes\":[],\"buscando\":1}", NETS_JSON_MAX);
        if (o->nets_json == NULL && !o->scanning) { /* freed for the cloud's TLS: the page asks again, a new scan */
            o->scan_wanted = true;
        }
    }
    unlock();
    esp_err_t err = send_json(req, "200 OK", copy, strlen(copy));
    free(copy);
    return err;
}

static esp_err_t state(httpd_req_t *req, open_t *o)
{
    char *json = malloc(STATE_JSON_MAX);
    if (json == NULL) {
        return httpd_resp_send_500(req);
    }
    lock();
    size_t n = ws_state_json(json, STATE_JSON_MAX, g->cfg.product, o->ap_ssid, o->state, o->ssid, o->ssid_len,
                             o->passo, o->state == WS_STATE_DONE ? g->pair_url : NULL);
    if (o->state == WS_STATE_HANDOFF && !o->handoff_read && n > 0) {
        o->handoff_read = true; /* the page has it: the board's network may close */
        o->handoff_read_at = now_ms();
    }
    unlock();
    esp_err_t err = n > 0 ? send_json(req, "200 OK", json, n) : httpd_resp_send_500(req);
    free(json);
    return err;
}

/* the page's POST: its own header, so a form of another site (a simple request, with no preflight) is refused */
static bool page_post(httpd_req_t *req)
{
    char v[4];
    return httpd_req_get_hdr_value_len(req, POST_HEADER) == 1 &&
           httpd_req_get_hdr_value_str(req, POST_HEADER, v, sizeof v) == ESP_OK && v[0] == '1';
}

/* a test asked (the page's form, or devui_wifi_setup_join), with the lock held: the open task starts it */
static void join_wanted_locked(open_t *o, const uint8_t ssid[33], size_t sl, const char pass[65])
{
    memset(o->want_ssid, 0, sizeof o->want_ssid);
    memcpy(o->want_ssid, ssid, sl);
    o->want_len = sl;
    memset(o->want_pass, 0, sizeof o->want_pass);
    memcpy(o->want_pass, pass, strnlen(pass, 64));
    o->join_wanted = true;
    memcpy(o->ssid, o->want_ssid, sizeof o->ssid); /* the page shows the name from now on */
    o->ssid_len = sl;
    o->state = WS_STATE_TRYING;
    o->passo = 1;
}

static esp_err_t join(httpd_req_t *req, open_t *o)
{
    static const char refused[] = "{\"erro\":\"formulario\"}";
    char body[BODY_MAX];
    if (req->content_len == 0 || req->content_len >= sizeof body) {
        return send_json(req, "400 Bad Request", refused, sizeof refused - 1);
    }
    size_t got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, body + got, req->content_len - got);
        if (r <= 0) {
            mbedtls_platform_zeroize(body, sizeof body);
            return ESP_FAIL;
        }
        got += (size_t)r;
    }
    uint8_t ssid[33];
    size_t sl = 0;
    char pass[65];
    bool ok = ws_parse_join(body, got, ssid, &sl, pass); /* zeroes pass when it refuses */
    mbedtls_platform_zeroize(body, sizeof body);
    if (!ok) {
        return send_json(req, "400 Bad Request", refused, sizeof refused - 1);
    }
    lock();
    join_wanted_locked(o, ssid, sl, pass);
    unlock();
    mbedtls_platform_zeroize(pass, sizeof pass);
    return send_json(req, "202 Accepted", "{\"ok\":1}", 8);
}

static esp_err_t on_request(httpd_req_t *req)
{
    open_t *o = req->user_ctx;
    if (!from_ap(req, o)) {
        httpd_resp_set_status(req, "404 Not Found");
        return httpd_resp_send(req, NULL, 0);
    }
    char host[64] = "";
    size_t hl = httpd_req_get_hdr_value_len(req, "Host");
    if (hl > 0 && hl < sizeof host) {
        httpd_req_get_hdr_value_str(req, "Host", host, sizeof host);
    } else if (hl >= sizeof host) {
        strlcpy(host, "-", sizeof host); /* too long to be the board's address: another host */
    }
    const char *method = req->method == HTTP_GET ? "GET" : req->method == HTTP_POST ? "POST" : "-";
    ws_route_t route = ws_route(method, req->uri, host, o->ap_ip);
    if ((route == WS_ROUTE_SCAN || route == WS_ROUTE_JOIN) && !page_post(req)) {
        return send_json(req, "403 Forbidden", "{\"erro\":\"origem\"}", 17);
    }
    switch (route) {
    case WS_ROUTE_PAGE:
        return page(req);
    case WS_ROUTE_NETWORKS:
        return networks(req, o);
    case WS_ROUTE_STATE:
        return state(req, o);
    case WS_ROUTE_SCAN:
        lock();
        o->scan_wanted = true;
        o->scan_retry_at = now_ms();
        unlock();
        return send_json(req, "202 Accepted", "{\"ok\":1}", 8);
    case WS_ROUTE_JOIN:
        return join(req, o);
    case WS_ROUTE_REDIRECT:
    default:
        return redirect(req, o);
    }
}

static esp_err_t http_start(open_t *o)
{
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.server_port = 80;
    hc.ctrl_port = 32770; /* away from the local mode's 32769 and an app's default 32768 */
    hc.max_open_sockets = 4;
    hc.lru_purge_enable = true;
    hc.max_uri_handlers = 2;
    hc.stack_size = CONFIG_DEVUI_WIFI_HTTP_STACK;
    hc.uri_match_fn = httpd_uri_match_wildcard;
    hc.recv_wait_timeout = 5;
    hc.send_wait_timeout = 5;
    esp_err_t err = httpd_start(&o->http, &hc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "a página não subiu (%s): a porta 80 está com outro servidor? (o modo local, devui_local)",
                 esp_err_to_name(err));
        o->http = NULL;
        return err;
    }
    const httpd_uri_t get = {.uri = "/*", .method = HTTP_GET, .handler = on_request, .user_ctx = o};
    const httpd_uri_t post = {.uri = "/*", .method = HTTP_POST, .handler = on_request, .user_ctx = o};
    httpd_register_uri_handler(o->http, &get);
    httpd_register_uri_handler(o->http, &post);
    return ESP_OK;
}

/* ---- the DNS side ---- */

static esp_err_t dns_start(open_t *o)
{
    o->dnsbuf = malloc(WS_DNS_MAX); /* the query, then its answer in place (ws_dns_answer reads before it writes) */
    o->dns = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (o->dnsbuf == NULL || o->dns < 0) {
        return ESP_ERR_NO_MEM;
    }
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = o->ip};
    if (bind(o->dns, (struct sockaddr *)&a, sizeof a) != 0) {
        ESP_LOGE(TAG, "o DNS da rede da placa não subiu (porta 53)");
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* waits up to TICK_MS for a query and answers it */
static void dns_poll(open_t *o)
{
    if (o->dns < 0) {
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
        return;
    }
    fd_set r;
    FD_ZERO(&r);
    FD_SET(o->dns, &r);
    struct timeval tv = {.tv_sec = 0, .tv_usec = TICK_MS * 1000};
    if (select(o->dns + 1, &r, NULL, NULL, &tv) <= 0) {
        return;
    }
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    int n = recvfrom(o->dns, o->dnsbuf, WS_DNS_MAX, 0, (struct sockaddr *)&from, &fl);
    if (n <= 0) {
        return;
    }
    size_t an = ws_dns_answer(o->dnsbuf, (size_t)n, o->dnsbuf, WS_DNS_MAX, (const uint8_t *)&o->ip);
    if (an > 0) {
        sendto(o->dns, o->dnsbuf, an, 0, (struct sockaddr *)&from, fl);
    }
}

/* ---- the access point ---- */

static esp_err_t ap_config(open_t *o, wifi_auth_mode_t mode)
{
    wifi_config_t ap = {0};
    size_t sl = strlen(o->ap_ssid);
    memcpy(ap.ap.ssid, o->ap_ssid, sl);
    ap.ap.ssid_len = (uint8_t)sl;
    memcpy(ap.ap.password, o->ap_pass, strlen(o->ap_pass));
    ap.ap.channel = 1;
    ap.ap.authmode = mode; /* never open (scope §10.2, item 12) */
    ap.ap.max_connection = 2;
    ap.ap.pmf_cfg.capable = true;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    mbedtls_platform_zeroize(&ap, sizeof ap);
    return err;
}

static esp_err_t ap_up(open_t *o)
{
    o->dns = -1;
    if (g->ap_netif == NULL) {
        g->ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    }
    if (g->ap_netif == NULL) {
        g->ap_netif = esp_netif_create_default_wifi_ap();
    }
    o->ap = g->ap_netif;
    if (o->ap == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (g->cfg.pass_mode == DEVUI_WIFI_PASS_FIXED) {
        ap_ssid_of(o->ap_ssid);
    } else {
        /* a new name with each new password: a phone keeps a network's password by its name (ws_ssid_drawn) */
        ws_ssid_drawn(o->ap_ssid, g->cfg.ssid_prefix, fill_random, NULL);
    }
    if (g->cfg.pass_mode == DEVUI_WIFI_PASS_FIXED) {
        esp_err_t err = fixed_pass(o->ap_pass);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "a senha fixa da rede da placa não foi lida nem guardada na NVS (%s)", esp_err_to_name(err));
            return err;
        }
    } else {
        ws_password(o->ap_pass, WS_PASS_LEN, fill_random, NULL);
    }
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        return err;
    }
    /* WPA2 and WPA3 (SAE) together where the driver takes it; WPA2 alone otherwise */
    err = ap_config(o, WIFI_AUTH_WPA2_WPA3_PSK);
    if (err != ESP_OK) {
        err = ap_config(o, WIFI_AUTH_WPA2_PSK);
    }
    if (err != ESP_OK) {
        return err;
    }
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(o->ap, &ip) != ESP_OK) {
        return ESP_FAIL;
    }
    o->ip = ip.ip.addr;
    o->mask = ip.netmask.addr;
    snprintf(o->ap_ip, sizeof o->ap_ip, IPSTR, IP2STR(&ip.ip));
    if (strcmp(o->ap_ip, DEFAULT_AP_IP) == 0) {
        /* RFC 8910: Android 11+ and iOS 14+ open the page from the DHCP offer itself */
        esp_netif_dhcps_stop(o->ap);
        esp_netif_dhcps_option(o->ap, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, (void *)CAPTIVE_URI,
                               strlen(CAPTIVE_URI));
        esp_netif_dhcps_start(o->ap);
    }
    err = dns_start(o);
    if (err != ESP_OK) {
        return err;
    }
    o->nets_json = malloc(NETS_JSON_MAX);
    if (o->nets_json == NULL) {
        return ESP_ERR_NO_MEM;
    }
    o->nets_json[0] = 0;
    http_start(o); /* without it the board's network is up and the page is not: said in the log */
    lock();
    o->scan_wanted = true;
    o->scan_retry_at = now_ms();
    o->state = WS_STATE_IDLE;
    if (g->cloud_failed) {
        /* opened again because the cloud did not answer on the network chosen (HANDOFF): the page says so, and goes
         * to "Pronto" if the cloud comes after all, as when the board's network never closed */
        g->cloud_failed = false;
        o->state = WS_STATE_NO_INTERNET;
        o->passo = 3;
        o->kept = true;
        memcpy(o->ssid, g->chosen, sizeof o->ssid);
        o->ssid_len = strnlen(g->chosen, 32);
    }
    o->last_retry = now_ms();
    unlock();
    return ESP_OK;
}

static void ap_down(open_t *o)
{
    if (o->http != NULL) {
        httpd_stop(o->http);
        o->http = NULL;
    }
    if (o->dns >= 0) {
        close(o->dns);
        o->dns = -1;
    }
    if (o->scanning) {
        esp_wifi_scan_stop();
    }
    esp_wifi_set_mode(WIFI_MODE_STA);
    /* a test that did not keep its network (closed in the middle, or failed): the home network back */
    if (o->tested && !o->kept && o->state != WS_STATE_DONE && o->state != WS_STATE_NO_INTERNET) {
        home_restore();
    }
    free(o->dnsbuf);
    free(o->nets_json);
    o->dnsbuf = NULL;
    o->nets_json = NULL;
    mbedtls_platform_zeroize(o->ap_pass, sizeof o->ap_pass);
    mbedtls_platform_zeroize(o->want_pass, sizeof o->want_pass);
}

/* ---- the open task's steps ---- */

static bool enterprise(wifi_auth_mode_t m)
{
    return m == WIFI_AUTH_WPA2_ENTERPRISE || m == WIFI_AUTH_WPA3_ENTERPRISE || m == WIFI_AUTH_WPA2_WPA3_ENTERPRISE ||
           m == WIFI_AUTH_WPA3_ENT_192;
}

static void scan_collect(open_t *o)
{
    uint16_t n = MAX_NETS;
    wifi_ap_record_t *r = malloc(sizeof *r * MAX_NETS);
    ws_net_t *nets = malloc(sizeof *nets * MAX_NETS);
    char *json = malloc(NETS_JSON_MAX);
    if (r == NULL || nets == NULL || json == NULL || esp_wifi_scan_get_ap_records(&n, r) != ESP_OK) {
        n = 0;
        esp_wifi_clear_ap_list();
    }
    size_t len = 0;
    if (nets != NULL && json != NULL) {
        for (uint16_t i = 0; i < n; i++) {
            memset(&nets[i], 0, sizeof nets[i]);
            memcpy(nets[i].ssid, r[i].ssid, 32);
            nets[i].rssi = r[i].rssi;
            nets[i].enterprise = enterprise(r[i].authmode);
            nets[i].secured = r[i].authmode != WIFI_AUTH_OPEN && r[i].authmode != WIFI_AUTH_OWE;
        }
        len = ws_networks_json(json, NETS_JSON_MAX, nets, n, MAX_NETS);
    }
    char *list = NULL;
    lock();
    bool want = o->nets_json == NULL;
    unlock();
    if (want) {
        list = malloc(NETS_JSON_MAX); /* outside the lock; NULL leaves the page on "buscando" until a scan fits */
    }
    lock();
    if (o->nets_json == NULL) {
        o->nets_json = list;
        list = NULL;
    }
    if (o->nets_json != NULL && len > 0) {
        memcpy(o->nets_json, json, len + 1);
    } else if (o->nets_json != NULL) {
        strlcpy(o->nets_json, "{\"redes\":[]}", NETS_JSON_MAX);
    }
    o->scanning = false;
    unlock();
    free(list);
    free(r);
    free(nets);
    free(json);
}

/* the network the page chose to the driver (in RAM: the module's storage), and the join */
static esp_err_t join_start(const uint8_t *ssid, size_t sl, const char *pass)
{
    wifi_config_t c = {0};
    memcpy(c.sta.ssid, ssid, sl);
    strlcpy((char *)c.sta.password, pass, sizeof c.sta.password);
    c.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    c.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    c.sta.pmf_cfg.capable = true;
    esp_err_t err = sta_apply(&c);
    mbedtls_platform_zeroize(&c, sizeof c);
    if (err == ESP_OK) {
        err = esp_wifi_connect();
    }
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "testando a rede %.*s", (int)sl, (const char *)ssid);
    } else {
        ESP_LOGE(TAG, "o driver recusou a rede escolhida (%s)", esp_err_to_name(err));
    }
    return err;
}

/* the actions one step decided under the lock, run outside it */
typedef struct {
    int fire; /* a devui_wifi_setup_kind_t to give the app, or -1 */
    bool phones_changed, collect, scan, disconnect, start_join, keep, restore, connect, retry_home;
    bool got_ip; /* the network chosen gave an IP: CONNECTED to the app, the heap to the log (the cloud's TLS next) */
    int reason;  /* a disconnection of the test, for the log (0: none) */
    uint8_t ssid[33];
    size_t sl;
    char pass[65];
} acts_t;

static void decide_join(open_t *o, uint32_t now, acts_t *a)
{
    if (o->join_wanted) {
        /* a new test: the station's connection goes down first, so its late events are not the test's */
        o->join_wanted = false;
        o->phase = JOIN_AWAIT_DISC;
        o->disc_at = now;
        o->disc_seen = false;
        o->tested = true;
        o->state = WS_STATE_TRYING;
        o->passo = 2;
        g->online = false;
        a->disconnect = true;
        a->fire = DEVUI_WIFI_SETUP_TRYING;
        return;
    }
    if (o->phase == JOIN_AWAIT_DISC) {
        if (o->disc_seen || due(o->disc_at + DISC_WAIT_MS, now)) {
            o->phase = JOIN_RUNNING;
            o->join_at = now;
            o->got_ip = false;
            o->failed = false;
            o->key_refusals = 0;
            o->retry_at = 0;
            g->online = false;
            a->start_join = true;
            memcpy(a->ssid, o->want_ssid, sizeof a->ssid);
            a->sl = o->want_len;
            memcpy(a->pass, o->want_pass, sizeof a->pass);
            mbedtls_platform_zeroize(o->want_pass, sizeof o->want_pass);
        }
        return;
    }
    if (o->phase != JOIN_RUNNING) {
        return;
    }
    if (o->got_ip && o->passo < 3) {
        o->passo = 3;
        o->ip_at = now;
        a->got_ip = true;
        /* the IP proves the password: the network chosen is the stored one from now on, whatever the cloud says */
        a->keep = !o->kept;
        o->kept = true;
        memcpy(g->chosen, o->ssid, sizeof g->chosen);
        g->chosen[32] = 0;
    }
    if (o->got_ip && g->online) {
        o->phase = JOIN_NONE;
        o->state = WS_STATE_DONE;
        o->done_at = now;
        a->fire = DEVUI_WIFI_SETUP_JOINED;
    } else if (o->got_ip && due(o->ip_at + WS_CLOUD_TIMEOUT_MS, now)) {
        o->phase = JOIN_NONE;
        o->state = WS_STATE_NO_INTERNET; /* the network is kept: the board goes on trying the cloud */
        a->fire = DEVUI_WIFI_SETUP_NO_INTERNET;
    } else if (!o->got_ip && o->failed) {
        o->failed = false;
        a->reason = o->reason;
        if (ws_join_verdict(o->reason, &o->key_refusals) == WS_STATE_WRONG_PASSWORD) {
            o->phase = JOIN_NONE;
            o->state = WS_STATE_WRONG_PASSWORD;
            a->restore = true;
            a->fire = DEVUI_WIFI_SETUP_WRONG_PASSWORD;
        } else {
            o->retry_at = now + 1000; /* the radio tries again in a second */
        }
    } else if (!o->got_ip && due(o->join_at + WS_JOIN_TIMEOUT_MS, now)) {
        /* the time is up: a network that refused the key once did answer (the second refusal may come late: the first
         * took 16 s on a CYD with the board's network on another channel, 18/12/2026) */
        bool refused = o->key_refusals > 0;
        o->phase = JOIN_NONE;
        o->state = refused ? WS_STATE_WRONG_PASSWORD : WS_STATE_NO_ANSWER;
        a->restore = true;
        a->fire = refused ? DEVUI_WIFI_SETUP_WRONG_PASSWORD : DEVUI_WIFI_SETUP_NO_ANSWER;
    } else if (o->retry_at != 0 && due(o->retry_at, now)) {
        o->retry_at = 0;
        a->connect = true;
    }
}

static void decide_rest(open_t *o, uint32_t now, acts_t *a)
{
    if (o->phase != JOIN_NONE) {
        return;
    }
    if (o->state == WS_STATE_HANDOFF) {
        if (g->online) { /* the cloud came before the board's network went: "Pronto" after all */
            o->state = WS_STATE_DONE;
            o->done_at = now;
            a->fire = DEVUI_WIFI_SETUP_JOINED;
        } else if ((o->handoff_read && due(o->handoff_read_at + WS_HANDOFF_READ_MS, now)) || o->phones <= 0 ||
                   due(o->handoff_at + WS_HANDOFF_MAX_MS, now)) {
            o->stop = true; /* the page read "na_rede": the cloud's TLS gets the memory of the board's network */
            g->cloud_wait = true;
            g->cloud_since = o->ip_at;
        }
        return;
    }
    if (o->state == WS_STATE_NO_INTERNET && g->online) {
        o->state = WS_STATE_DONE; /* the cloud came after all */
        o->done_at = now;
        a->fire = DEVUI_WIFI_SETUP_JOINED;
    } else if (o->state == WS_STATE_DONE) {
        if (due(o->done_at + WS_CLOSE_AFTER_MS, now)) {
            o->stop = true;
        }
    } else if (g->sta_up && o->state != WS_STATE_NO_INTERNET) {
        if (!o->manual) {
            o->stop = true; /* the home network is back (idle, or after a test that failed) */
        }
    } else if (g->home.sta.ssid[0] != 0 && !g->sta_up && o->state != WS_STATE_NO_INTERNET && !o->scanning &&
               ws_retry_due(o->last_retry, now, o->phones, false)) {
        o->last_retry = now;
        a->retry_home = true;
    }
}

static void step(open_t *o)
{
    uint32_t now = now_ms();
    acts_t a;
    memset(&a, 0, sizeof a);
    a.fire = -1;

    lock();
    a.phones_changed = o->phones_changed;
    o->phones_changed = false;
    if (o->scan_done) {
        o->scan_done = false;
        a.collect = true;
    }
    decide_join(o, now, &a);
    decide_rest(o, now, &a);
    a.scan = o->scan_wanted && !o->scanning && o->phase == JOIN_NONE && due(o->scan_retry_at, now);
    unlock();

    if (a.reason != 0) {
        ESP_LOGI(TAG, "a rede escolhida desconectou (motivo %d)", a.reason);
    }
    if (a.disconnect) {
        esp_wifi_disconnect();
    }
    if (a.start_join) {
        esp_err_t err = join_start(a.ssid, a.sl, a.pass);
        mbedtls_platform_zeroize(a.pass, sizeof a.pass);
        if (err != ESP_OK) {
            lock();
            o->phase = JOIN_NONE;
            o->state = WS_STATE_NO_ANSWER;
            unlock();
            a.restore = true;
            a.fire = DEVUI_WIFI_SETUP_NO_ANSWER;
        }
    }
    if (a.got_ip) {
        /* the list of networks goes: the page is on "Conectando", and the cloud's TLS wants the memory (a page that
         * goes back to the list gets a new scan) */
        char *list;
        lock();
        list = o->scanning ? NULL : o->nets_json;
        if (list != NULL) {
            o->nets_json = NULL;
        }
        unlock();
        free(list);
        size_t free8 = heap_caps_get_free_size(MALLOC_CAP_8BIT);
        size_t largest8 = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
        bool fits = cloud_fits(free8, largest8);
        lock();
        if (!fits && o->phase == JOIN_RUNNING && o->got_ip && !g->online) {
            o->phase = JOIN_NONE;
            o->state = WS_STATE_HANDOFF;
            o->handoff_at = now;
        } else {
            fits = true;
        }
        unlock();
        if (!fits) {
            /* no attempt to the cloud while the board's network is still up: it would take the memory the page needs to
             * tell the phone (seen on 18/12/2026: 300 B left, the page never read "na_rede") */
            devui_esp_net_hold(true);
            ESP_LOGI(TAG, "na rede escolhida, sem memória para a nuvem ao lado da rede da placa (%u B livres, maior "
                          "bloco %u B): a rede da placa fecha assim que a página souber (%u s no máximo)",
                     (unsigned)free8, (unsigned)largest8, (unsigned)(WS_HANDOFF_MAX_MS / 1000));
        }
        /* the TLS of the cloud starts now, with the board's network still up: on a board with little heap the first
         * handshake may fail for lack of it (a CYD with LVGL, 18/12/2026: 37 KB at the lowest), and this line says so */
        ESP_LOGI(TAG, "na rede escolhida; heap livre %u B (maior bloco %u B), o mínimo desde o boot %u B",
                 (unsigned)esp_get_free_heap_size(), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                 (unsigned)esp_get_minimum_free_heap_size());
    }
    if (a.keep) {
        keep();
    }
    if (a.restore) {
        home_restore();
    }
    if (a.connect) {
        esp_wifi_connect();
    }
    if (a.retry_home) {
        home_restore();
        esp_wifi_connect();
    }
    if (a.collect) {
        scan_collect(o);
    }
    if (a.scan) {
        wifi_scan_config_t sc = {.show_hidden = false, .scan_type = WIFI_SCAN_TYPE_ACTIVE};
        esp_err_t err = esp_wifi_scan_start(&sc, false);
        lock();
        if (err == ESP_OK) {
            o->scan_wanted = false;
            o->scanning = true;
        } else {
            o->scan_retry_at = now + SCAN_RETRY_MS; /* the station is busy: later, without filling the log */
        }
        unlock();
    }
    if (a.phones_changed) {
        emit(DEVUI_WIFI_SETUP_PHONE, o, NULL);
    }
    if (a.got_ip) {
        emit(DEVUI_WIFI_SETUP_CONNECTED, o, NULL); /* before a JOINED of the same step */
    }
    if (a.fire >= 0) {
        emit((devui_wifi_setup_kind_t)a.fire, o, NULL);
    }
}

static esp_err_t open_locked(bool manual);

static void open_task(void *arg)
{
    open_t *o = arg;
    esp_err_t err = ap_up(o);
    if (err == ESP_OK) {
        char qr[96];
        ws_wifi_qr_text(qr, sizeof qr, o->ap_ssid, o->ap_pass);
        ESP_LOGI(TAG, "rede da placa aberta: %s (a página em http://%s/)", o->ap_ssid, o->ap_ip);
        emit(DEVUI_WIFI_SETUP_OPEN, o, qr);
        mbedtls_platform_zeroize(qr, sizeof qr);
        while (!o->stop) {
            dns_poll(o);
            step(o);
        }
    } else {
        ESP_LOGE(TAG, "a rede da placa não abriu (%s)", esp_err_to_name(err));
    }
    ap_down(o);
    devui_esp_net_hold(false); /* the board's network is down: the cloud's TLS has its memory (HANDOFF) */
    ESP_LOGI(TAG, "pilha da task da rede da placa: %u B nunca usados de %u", (unsigned)uxTaskGetStackHighWaterMark(NULL),
             (unsigned)CONFIG_DEVUI_WIFI_TASK_STACK);
    uint32_t now = now_ms();
    lock();
    g->open = NULL;
    g->down_since = now; /* a fresh count before it opens again */
    if (err != ESP_OK || o->by_app) {
        /* closed by the app, or an opening that failed: not again by itself before open_after_ms */
        g->hold = true;
        g->hold_until = now + open_after();
    }
    bool again = g->reopen, manual = g->reopen_manual;
    g->reopen = g->reopen_manual = false;
    unlock();
    ESP_LOGI(TAG, "rede da placa fechada");
    emit(DEVUI_WIFI_SETUP_CLOSED, o, NULL);
    mbedtls_platform_zeroize(o, sizeof *o);
    free(o);
    if (again) {
        lock();
        g->hold = false;
        open_locked(manual);
        unlock();
    }
    vTaskDelete(NULL);
}

/* opens the board's network (with the lock held); `manual`: the app asked. While it is closing, the ask is kept and
 * the closing task opens it again once it is down. */
static esp_err_t open_locked(bool manual)
{
    if (g->open != NULL) {
        if (g->open->stop) {
            g->reopen = true;
            g->reopen_manual = g->reopen_manual || manual;
        } else {
            g->open->manual = g->open->manual || manual;
        }
        return ESP_OK;
    }
    open_t *o = calloc(1, sizeof *o);
    if (o == NULL) {
        return ESP_ERR_NO_MEM;
    }
    o->dns = -1;
    o->manual = manual;
    g->open = o;
    if (xTaskCreate(open_task, "devui_wifi", CONFIG_DEVUI_WIFI_TASK_STACK, o, 5, &o->task) != pdPASS) {
        g->open = NULL;
        free(o);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

/* ---- while the module runs ---- */

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (g == NULL) {
        return;
    }
    lock();
    open_t *o = g->open;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        g->sta_up = true;
        if (o != NULL && o->phase == JOIN_RUNNING) {
            o->got_ip = true;
        } else if (o == NULL || o->phase == JOIN_NONE) {
            g->adopt_check = true;
        }
    } else if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_DISCONNECTED: {
            const wifi_event_sta_disconnected_t *d = data;
            if (g->sta_up) {
                g->down_since = now_ms();
            }
            g->sta_up = false;
            if (o != NULL && o->phase == JOIN_AWAIT_DISC) {
                o->disc_seen = true; /* the connection before the test: not the test's failure */
            } else if (o != NULL && o->phase == JOIN_RUNNING) {
                o->failed = true;
                o->reason = d->reason;
                o->got_ip = false;
            }
            break;
        }
        case WIFI_EVENT_AP_STACONNECTED:
            if (o != NULL) {
                o->phones++;
                o->phones_changed = true;
            }
            break;
        case WIFI_EVENT_AP_STADISCONNECTED:
            if (o != NULL && o->phones > 0) {
                o->phones--;
                o->phones_changed = true;
            }
            break;
        case WIFI_EVENT_SCAN_DONE:
            if (o != NULL) {
                o->scan_done = true;
            }
            break;
        default:
            break;
        }
    }
    unlock();
}

/* on the timer: the station got an IP outside a test with a network that is not the home one, given from outside the
 * module (Improv Serial, the app): it is the home network from now on, in the flash, and the board's network, if up,
 * closes (the board was set up another way). The home network coming back, or one the page kept, changes nothing. */
static void adopt(void)
{
    lock();
    bool check = g->adopt_check && g->sta_up && (g->open == NULL || g->open->phase == JOIN_NONE);
    g->adopt_check = false;
    unlock();
    if (!check) {
        return;
    }
    wifi_config_t c;
    if (esp_wifi_get_config(WIFI_IF_STA, &c) != ESP_OK || c.sta.ssid[0] == 0) {
        mbedtls_platform_zeroize(&c, sizeof c);
        return;
    }
    lock();
    bool same = memcmp(c.sta.ssid, g->home.sta.ssid, sizeof c.sta.ssid) == 0 &&
                memcmp(c.sta.password, g->home.sta.password, sizeof c.sta.password) == 0;
    unlock();
    if (!same) {
        esp_err_t err = sta_save(&c);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "a rede passada por fora não foi guardada na NVS (%s)", esp_err_to_name(err));
        }
        ESP_LOGI(TAG, "na rede %.32s, passada por fora (Improv ou o app): é a rede guardada agora",
                 (const char *)c.sta.ssid);
        lock();
        g->home = c;
        if (g->open != NULL && g->open->phase == JOIN_NONE) {
            g->open->stop = true;
        }
        unlock();
    }
    mbedtls_platform_zeroize(&c, sizeof c);
}

static void on_tick(void *arg)
{
    (void)arg;
    adopt();
    uint32_t now = now_ms();
    bool connect = false;
    /* the board's network closed for the cloud's TLS (HANDOFF): the cloud answers, or it opens again */
    devui_wifi_setup_kind_t verdict = DEVUI_WIFI_SETUP_OPEN; /* OPEN: none yet */
    lock();
    if (g->cloud_wait && g->open == NULL) {
        if (g->online) {
            g->cloud_wait = false;
            verdict = DEVUI_WIFI_SETUP_JOINED;
        } else if (due(g->cloud_since + WS_CLOUD_TIMEOUT_MS, now)) {
            g->cloud_wait = false;
            g->cloud_failed = true;
            verdict = DEVUI_WIFI_SETUP_NO_INTERNET;
        }
    }
    unlock();
    if (verdict != DEVUI_WIFI_SETUP_OPEN) {
        ESP_LOGI(TAG, "%s", verdict == DEVUI_WIFI_SETUP_JOINED ? "na rede escolhida e na nuvem"
                                                                : "a nuvem não respondeu: a rede da placa abre de novo");
        emit(verdict, NULL, NULL);
        if (verdict == DEVUI_WIFI_SETUP_NO_INTERNET) {
            lock();
            g->hold = false;
            open_locked(false);
            unlock();
        }
        return;
    }
    lock();
    bool has_home = g->home.sta.ssid[0] != 0;
    if (g->open == NULL) {
        if (g->hold && due(g->hold_until, now)) {
            g->hold = false;
        }
        if (!g->hold && ws_should_open(has_home, g->sta_up, g->down_since, now, g->cfg.open_after_ms)) {
            if (has_home) {
                ESP_LOGI(TAG, "a rede guardada não responde há %u s: abrindo a rede da placa",
                         (unsigned)((uint32_t)(now - g->down_since) / 1000));
            } else {
                ESP_LOGI(TAG, "nenhuma rede guardada: abrindo a rede da placa");
            }
            open_locked(false);
        } else if (has_home && !g->sta_up && (uint32_t)(now - g->last_connect) >= RECONNECT_EVERY_MS) {
            g->last_connect = now;
            connect = true;
        }
    }
    unlock();
    if (connect) {
        esp_wifi_connect();
    }
}

esp_err_t devui_wifi_setup_start(const devui_wifi_setup_config_t *cfg)
{
    if (cfg == NULL || cfg->product == NULL || strlen(cfg->product) > PRODUCT_MAX ||
        (cfg->ssid_prefix != NULL && strlen(cfg->ssid_prefix) > 27)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (g != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    ctl_t *c = calloc(1, sizeof *c);
    if (c == NULL) {
        return ESP_ERR_NO_MEM;
    }
    c->cfg = *cfg;
    c->lock = xSemaphoreCreateMutex();
    c->pass_lock = xSemaphoreCreateMutex();
    if (c->lock == NULL || c->pass_lock == NULL ||
        (esp_netif_get_handle_from_ifkey("WIFI_STA_DEF") == NULL && esp_netif_create_default_wifi_sta() == NULL)) {
        if (c->lock != NULL) {
            vSemaphoreDelete(c->lock);
        }
        if (c->pass_lock != NULL) {
            vSemaphoreDelete(c->pass_lock);
        }
        free(c);
        return ESP_ERR_NO_MEM;
    }
    /* the home network, as the driver read it from its NVS at esp_wifi_init */
    esp_err_t err = esp_wifi_get_config(WIFI_IF_STA, &c->home);
    if (err != ESP_OK) {
        memset(&c->home, 0, sizeof c->home);
    }
    g = c;
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL, &c->wifi_h);
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi, NULL, &c->ip_h);
    }
    wifi_mode_t mode = WIFI_MODE_NULL;
    esp_wifi_get_mode(&mode);
    if (err == ESP_OK) {
        /* RAM from now on: the board's network and a network under test never reach the flash (keep writes there) */
        err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    }
    if (err == ESP_OK && mode != WIFI_MODE_STA) {
        err = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    const esp_timer_create_args_t ta = {.callback = on_tick, .name = "devui_wifi"};
    if (err == ESP_OK) {
        err = esp_timer_create(&ta, &c->timer);
    }
    if (err != ESP_OK) {
        if (c->wifi_h != NULL) {
            esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, c->wifi_h);
        }
        if (c->ip_h != NULL) {
            esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, c->ip_h);
        }
        g = NULL;
        mbedtls_platform_zeroize(&c->home, sizeof c->home);
        vSemaphoreDelete(c->lock);
        vSemaphoreDelete(c->pass_lock);
        free(c);
        return err;
    }
    uint32_t now = now_ms();
    lock();
    bool has_home = c->home.sta.ssid[0] != 0;
    c->down_since = now;
    c->last_connect = now;
    if (!has_home) {
        ESP_LOGI(TAG, "nenhuma rede guardada: abrindo a rede da placa");
        open_locked(false);
    }
    unlock();
    if (has_home) {
        esp_wifi_connect();
    }
    return esp_timer_start_periodic(c->timer, 1000 * 1000);
}

void devui_wifi_setup_on_event(const devui_event_t *ev)
{
    if (g == NULL || ev == NULL) {
        return;
    }
    lock();
    switch (ev->type) {
    case DEVUI_EV_ONLINE: {
        /* during a test, only after its own IP: a late ONLINE of the connection before it is not the test's */
        open_t *o = g->open;
        if (o == NULL || o->phase == JOIN_NONE || (o->phase == JOIN_RUNNING && o->got_ip)) {
            g->online = true;
        }
        break;
    }
    case DEVUI_EV_OFFLINE:
        g->online = false;
        break;
    case DEVUI_EV_PAIR_CODE:
        if (ev->pair_url != NULL && strlen(ev->pair_url) < sizeof g->pair_url) {
            strlcpy(g->pair_url, ev->pair_url, sizeof g->pair_url);
        }
        break;
    case DEVUI_EV_PAIRED:
        g->pair_url[0] = 0; /* paired: no link to offer */
        break;
    default:
        break;
    }
    unlock();
}

/* For the SDK (devui_esp.c, P88; weak there, so an app without this module links none of it): whether the module runs,
 * which devui_start reads to announce FORGET_WIFI, and the forgetting an unlink with the request does by itself. */
bool devui_wifi_port_running(void);
void devui_wifi_port_forget(void);

bool devui_wifi_port_running(void)
{
    return g != NULL;
}

void devui_wifi_port_forget(void)
{
    esp_err_t err = devui_wifi_setup_forget();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "o desvínculo pediu para apagar o Wi-Fi, e a rede da placa não abriu (%s)", esp_err_to_name(err));
    }
}

esp_err_t devui_wifi_setup_open(void)
{
    if (g == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    g->hold = false;
    esp_err_t err = open_locked(true);
    unlock();
    return err;
}

esp_err_t devui_wifi_setup_close(void)
{
    if (g == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    g->reopen = g->reopen_manual = false;
    if (g->open != NULL) {
        g->open->by_app = true;
        g->open->stop = true;
    }
    unlock();
    return ESP_OK;
}

esp_err_t devui_wifi_setup_forget(void)
{
    if (g == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    wifi_config_t empty = {0};
    esp_wifi_disconnect();
    esp_err_t err = sta_save(&empty);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "a rede guardada não foi apagada da NVS (%s)", esp_err_to_name(err));
    }
    xSemaphoreTake(g->pass_lock, portMAX_DELAY);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_key(h, NVS_PASS);
        nvs_commit(h);
        nvs_close(h);
    }
    xSemaphoreGive(g->pass_lock);
    lock();
    mbedtls_platform_zeroize(&g->home, sizeof g->home);
    g->cloud_wait = g->cloud_failed = false; /* a network kept for the cloud is forgotten too */
    g->sta_up = false;
    g->hold = false;
    err = open_locked(true);
    unlock();
    return err;
}

esp_err_t devui_wifi_setup_join(const char *ssid, const char *pass)
{
    if (ssid == NULL || pass == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t sl = strnlen(ssid, 33);
    if (!ws_join_ok((const uint8_t *)ssid, sl, pass)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (g == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t s[33] = {0};
    char p[65] = {0};
    memcpy(s, ssid, sl);
    memcpy(p, pass, strnlen(pass, 64));
    esp_err_t err = ESP_ERR_INVALID_STATE;
    lock();
    if (g->open != NULL && !g->open->stop) {
        join_wanted_locked(g->open, s, sl, p);
        err = ESP_OK;
    }
    unlock();
    mbedtls_platform_zeroize(p, sizeof p);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "rede escolhida fora da página: %.*s", (int)sl, ssid);
    }
    return err;
}

bool devui_wifi_setup_is_open(void)
{
    if (g == NULL) {
        return false;
    }
    lock();
    bool open = g->open != NULL && !g->open->stop;
    unlock();
    return open;
}

esp_err_t devui_wifi_setup_credentials(char *ssid, char *pass)
{
    if (ssid == NULL || pass == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (g == NULL || g->cfg.pass_mode != DEVUI_WIFI_PASS_FIXED) {
        return ESP_ERR_INVALID_STATE;
    }
    ap_ssid_of(ssid);
    return fixed_pass(pass);
}

size_t devui_wifi_qr_text(char *out, size_t n, const char *ssid, const char *pass)
{
    return ws_wifi_qr_text(out, n, ssid, pass);
}

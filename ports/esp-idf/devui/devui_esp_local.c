/* The local mode on ESP-IDF (devui_esp_local.h; F3 T9.1, T9.2; spec §13g, P77): the core's devui_local.c over the
 * IDF's own HTTP server (esp_http_server, with its WebSocket), on port 80 of every interface the app brought up (the
 * station on the LAN, the app's AP, the Ethernet). The Wi-Fi is the app's (scope §6.3); the SDK never serves through
 * an open AP (§10.2 item 12). */

#include "sdkconfig.h"

#if CONFIG_DEVUI_LOCAL

#include "devui_esp_local.h"

#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "devui.h"
#include "devui/devui_local.h"
#include "devui/devui_local_lib.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"

#if !CONFIG_HTTPD_WS_SUPPORT || !CONFIG_HTTPD_WS_PRE_HANDSHAKE_CB_SUPPORT || !CONFIG_HTTPD_WS_POST_HANDSHAKE_CB_SUPPORT
#error "CONFIG_DEVUI_LOCAL needs the HTTP server's WebSocket and its two handshake hooks (the Kconfig selects them)"
#endif

static const char *TAG = "devui";

#define LOCAL_INBOX 32u        /* events of the tabs on their way to the SDK's task */
#define LOCAL_FRAME_MAX 16384u /* a WebSocket frame larger than this closes the tab: the core refuses above its own */
#define LOCAL_BODY_MAX 256u    /* the login's body */

typedef enum { IN_OPEN = 1, IN_FRAME, IN_CLOSED } in_kind_t;

typedef struct {
    uint8_t kind;
    int fd;
    uint8_t *buf; /* IN_FRAME: the frame; IN_OPEN: the Cookie header, NUL-terminated */
    size_t len;
} in_t;

static struct {
    httpd_handle_t hd;
    devui_local_t l;
    SemaphoreHandle_t lock; /* recursive: an app's callback, under it in the SDK's task, may ask devui_session_info */
    QueueHandle_t inbox;
    volatile bool running;
    char etag[67]; /* the bundle's hash in hex, quoted */
    char lib_etag[67];
} k;

/* devui_esp_local_lib: len last, so the server's task sees the three or none */
static struct {
    const uint8_t *gz;
    const char *sha256;
    volatile size_t len;
} libs[3]; /* contract.js, thing.js, bind.js: the routes' order */

void devui_esp_local_lib(int which, const uint8_t *gz, size_t len, const char *sha256)
{
    const int i = which - (int)DEVUI_LOCAL_R_LIB_CONTRACT;
    libs[i].gz = gz;
    libs[i].sha256 = sha256;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    libs[i].len = len;
}

static void lock(void)
{
    (void)xSemaphoreTakeRecursive(k.lock, portMAX_DELAY);
}

static void unlock(void)
{
    (void)xSemaphoreGiveRecursive(k.lock);
}

/* --- what goes to a tab: in the server's task, in order ------------------------------------------------------------ */

typedef struct {
    int fd;
    uint16_t close; /* 0: a frame */
    size_t len;
    uint8_t data[];
} out_t;

static void out_work(void *arg)
{
    out_t *o = (out_t *)arg;
    if (o->close != 0) {
        uint8_t c[2] = {(uint8_t)(o->close >> 8), (uint8_t)(o->close & 0xFF)};
        httpd_ws_frame_t f = {.final = true, .type = HTTPD_WS_TYPE_CLOSE, .payload = c, .len = sizeof c};
        (void)httpd_ws_send_frame_async(k.hd, o->fd, &f);
        (void)httpd_sess_trigger_close(k.hd, o->fd);
    } else if (httpd_ws_get_fd_info(k.hd, o->fd) == HTTPD_WS_CLIENT_WEBSOCKET) {
        httpd_ws_frame_t f = {.final = true, .type = HTTPD_WS_TYPE_BINARY, .payload = o->data, .len = o->len};
        if (httpd_ws_send_frame_async(k.hd, o->fd, &f) != ESP_OK) {
            (void)httpd_sess_trigger_close(k.hd, o->fd); /* a frame lost would leave a hole: the tab goes (D8) */
        }
    }
    free(o);
}

static void queue_out(int fd, uint16_t close, const uint8_t *data, size_t len)
{
    out_t *o = (out_t *)malloc(sizeof *o + len);
    if (o == NULL) {
        if (close == 0) {
            queue_out(fd, 1011, NULL, 0); /* no memory for a frame: the tab goes rather than lose it in silence */
        }
        return;
    }
    o->fd = fd;
    o->close = close;
    o->len = len;
    if (len > 0) {
        memcpy(o->data, data, len);
    }
    if (httpd_queue_work(k.hd, out_work, o) != ESP_OK) {
        free(o);
    }
}

static void e_send(void *ctx, int fd, const uint8_t *frame, size_t len)
{
    (void)ctx;
    queue_out(fd, 0, frame, len);
}

static void e_close(void *ctx, int fd, uint16_t code)
{
    (void)ctx;
    queue_out(fd, code, NULL, 0);
}

static void e_session(void *ctx, uint16_t session, bool open, const uint8_t *user)
{
    (void)ctx;
    devui_esp_local_on_session(session, open, user);
}

static void e_data(void *ctx, uint16_t session, uint32_t id, uint8_t flags, uint32_t conn, const uint8_t *data,
                   size_t len)
{
    (void)ctx;
    devui_esp_local_on_data(session, id, flags, conn, data, len);
}

static void e_want(void *ctx)
{
    (void)ctx;
    devui_esp_local_on_want();
}

/* --- to the SDK's task ----------------------------------------------------------------------------------------------- */

static bool post_in(uint8_t kind, int fd, uint8_t *buf, size_t len)
{
    in_t e = {.kind = kind, .fd = fd, .buf = buf, .len = len};
    if (k.inbox == NULL || xQueueSend(k.inbox, &e, 0) != pdTRUE) {
        devui_esp_msg_free(buf, len);
        return false;
    }
    return true;
}

static uint8_t *dup_str(const char *s)
{
    size_t n = s != NULL ? strlen(s) : 0;
    uint8_t *b = (uint8_t *)malloc(n + 1);
    if (b != NULL) {
        memcpy(b, s != NULL ? s : "", n);
        b[n] = 0;
    }
    return b;
}

/* --- requests ------------------------------------------------------------------------------------------------------ */

static const char *hdr(httpd_req_t *r, const char *name, char *buf, size_t n)
{
    return httpd_req_get_hdr_value_str(r, name, buf, n) == ESP_OK ? buf : NULL;
}

/* The request came through the app's AP, and that AP is open (§10.2 item 12): refused. Fails closed when it cannot
 * tell (an IPv6 address, an unknown socket) while an open AP is up. */
static bool via_open_ap(httpd_req_t *r)
{
    wifi_mode_t mode;
    wifi_config_t c;
    struct sockaddr_storage a;
    socklen_t n = sizeof a;
    esp_netif_t *ap;
    esp_netif_ip_info_t ip;
    if (esp_wifi_get_mode(&mode) != ESP_OK || (mode != WIFI_MODE_AP && mode != WIFI_MODE_APSTA)) {
        return false;
    }
    if (esp_wifi_get_config(WIFI_IF_AP, &c) != ESP_OK || c.ap.authmode != WIFI_AUTH_OPEN) {
        return false;
    }
    if (getsockname(httpd_req_to_sockfd(r), (struct sockaddr *)&a, &n) != 0 || a.ss_family != AF_INET) {
        return true;
    }
    ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (ap == NULL || esp_netif_get_ip_info(ap, &ip) != ESP_OK) {
        return true;
    }
    return ((struct sockaddr_in *)&a)->sin_addr.s_addr == ip.ip.addr;
}

static bool ap_open_now(void)
{
    wifi_mode_t mode;
    wifi_config_t c;
    return esp_wifi_get_mode(&mode) == ESP_OK && (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) &&
           esp_wifi_get_config(WIFI_IF_AP, &c) == ESP_OK && c.ap.authmode == WIFI_AUTH_OPEN;
}

static const char *status_text(uint16_t st)
{
    switch (st) {
    case 200: return "200 OK";
    case 204: return "204 No Content";
    case 304: return "304 Not Modified";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 405: return "405 Method Not Allowed";
    case 421: return "421 Misdirected Request";
    case 429: return "429 Too Many Requests";
    case 503: return "503 Service Unavailable";
    default: return "400 Bad Request";
    }
}

/* The headers of every answer (spec §13g): no sniffing, no referrer, the local CSP, and the cache rule. */
static void common(httpd_req_t *r, uint16_t st, const char *type, const char *cache)
{
    httpd_resp_set_status(r, status_text(st));
    httpd_resp_set_type(r, type);
    httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(r, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(r, "Content-Security-Policy", DEVUI_LOCAL_CSP);
    httpd_resp_set_hdr(r, "Cache-Control", cache);
}

static esp_err_t plain(httpd_req_t *r, uint16_t st)
{
    common(r, st, "text/plain; charset=utf-8", "no-store");
    return httpd_resp_send(r, status_text(st) + 4, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t json(httpd_req_t *r, uint16_t st, const char *body)
{
    common(r, st, "application/json", "no-store");
    return httpd_resp_send(r, body, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t gz(httpd_req_t *r, const char *type, const char *etag, const uint8_t *data, size_t len)
{
    char inm[72];
    if (hdr(r, "If-None-Match", inm, sizeof inm) != NULL && strcmp(inm, etag) == 0) {
        common(r, 304, type, "no-cache");
        httpd_resp_set_hdr(r, "ETag", etag);
        return httpd_resp_send(r, NULL, 0);
    }
    common(r, 200, type, "no-cache");
    httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(r, "ETag", etag);
    return httpd_resp_send(r, r->method == HTTP_HEAD ? NULL : (const char *)data, r->method == HTTP_HEAD ? 0 : len);
}

static void hex_etag(char *out, const char *hex64)
{
    out[0] = '"';
    memcpy(out + 1, hex64, 64);
    out[65] = '"';
    out[66] = '\0';
}

static esp_err_t on_login(httpd_req_t *r)
{
    char body[LOCAL_BODY_MAX + 1], cookie[DEVUI_LOCAL_TOKEN_HEX + 1], out[128];
    size_t got = 0;
    uint32_t retry = 0;
    int rc;
    if (r->content_len > LOCAL_BODY_MAX) {
        return plain(r, 400);
    }
    while (got < r->content_len) {
        int n = httpd_req_recv(r, body + got, r->content_len - got);
        if (n <= 0) {
            return ESP_FAIL;
        }
        got += (size_t)n;
    }
    body[got] = '\0';
    lock();
    rc = devui_local_login(&k.l, body, got, cookie, sizeof cookie, &retry);
    unlock();
    if (rc == DEVUI_OK) {
        static char set[128];
        ESP_LOGI(TAG, "modo local: login aceito");
        snprintf(set, sizeof set, DEVUI_LOCAL_COOKIE "=%s; Max-Age=%u; Path=/; HttpOnly; SameSite=Strict", cookie,
                 (unsigned)DEVUI_LOCAL_LOGIN_TTL_S);
        common(r, 204, "text/plain", "no-store");
        httpd_resp_set_hdr(r, "Set-Cookie", set);
        rc = httpd_resp_send(r, NULL, 0) == ESP_OK ? DEVUI_OK : DEVUI_ERR;
        memset(set, 0, sizeof set);
        return rc == DEVUI_OK ? ESP_OK : ESP_FAIL;
    }
    if (rc == DEVUI_LOCAL_ERR_LOCKED) {
        ESP_LOGW(TAG, "modo local: login bloqueado por %lu ms", (unsigned long)retry);
        snprintf(out, sizeof out, "{\"error\":\"locked\",\"retry_after_ms\":%lu}", (unsigned long)retry);
        return json(r, 429, out);
    }
    ESP_LOGW(TAG, "modo local: login recusado");
    return json(r, 403, "{\"error\":\"denied\"}");
}

static esp_err_t answer(httpd_req_t *r, devui_local_route_t rt, const devui_local_file_t *f, const char *cookie)
{
    char out[96], n[DEVUI_LOCAL_TOKEN_HEX + 1];
    uint32_t retry = 0;
    int rc;
    switch (rt) {
    case DEVUI_LOCAL_R_LOGIN_PAGE:
    case DEVUI_LOCAL_R_LOGIN_401:
        common(r, devui_local_status(rt), "text/html; charset=utf-8", "no-store");
        return httpd_resp_send(r, devui_local_login_html, (ssize_t)devui_local_login_html_len);
    case DEVUI_LOCAL_R_NONCE:
        lock();
        rc = devui_local_nonce(&k.l, n, sizeof n, &retry);
        unlock();
        if (rc == DEVUI_LOCAL_ERR_LOCKED) {
            snprintf(out, sizeof out, "{\"error\":\"locked\",\"retry_after_ms\":%lu}", (unsigned long)retry);
            return json(r, 429, out);
        }
        if (rc != DEVUI_OK) {
            return json(r, 503, "{\"error\":\"unavailable\"}");
        }
        snprintf(out, sizeof out, "{\"n\":\"%s\"}", n);
        return json(r, 200, out);
    case DEVUI_LOCAL_R_LOGIN:
        return on_login(r);
    case DEVUI_LOCAL_R_LOGOUT:
        /* the login ends here, before the answer (never lost in a full inbox); its tabs close at the SDK task's tick */
        lock();
        devui_local_logout(&k.l, cookie);
        unlock();
        common(r, 204, "text/plain", "no-store");
        httpd_resp_set_hdr(r, "Set-Cookie", DEVUI_LOCAL_COOKIE "=; Max-Age=0; Path=/; HttpOnly; SameSite=Strict");
        return httpd_resp_send(r, NULL, 0);
    case DEVUI_LOCAL_R_ENV: {
        /* the owner account's locale and time zone of the last PREFS (§13l.4, P83), or null */
        char env[DEVUI_LOCAL_ENV_MAX];
        devui_prefs_t ap;
        devui_prefs_frame_t p;
        bool has = devui_get_prefs(&ap) == ESP_OK;
        if (has) {
            memcpy(p.time_zone, ap.time_zone, sizeof p.time_zone);
            memcpy(p.posix_tz, ap.posix_tz, sizeof p.posix_tz);
            memcpy(p.locale, ap.locale, sizeof p.locale);
        }
        if (devui_local_env(env, sizeof env, has ? &p : NULL) == 0) {
            return json(r, 200, DEVUI_LOCAL_ENV);
        }
        return json(r, 200, env);
    }
    case DEVUI_LOCAL_R_LIB:
        return gz(r, "text/javascript; charset=utf-8", k.lib_etag, devui_local_lib_gz, devui_local_lib_gz_len);
    case DEVUI_LOCAL_R_LIB_CONTRACT:
    case DEVUI_LOCAL_R_LIB_THING:
    case DEVUI_LOCAL_R_LIB_BIND: {
        char etag[67];
        const int i = (int)rt - (int)DEVUI_LOCAL_R_LIB_CONTRACT;
        size_t len = libs[i].len;
        if (len == 0) {
            return plain(r, 404); /* a firmware with no contract, or with no schema of format 2 */
        }
        hex_etag(etag, libs[i].sha256);
        return gz(r, "text/javascript; charset=utf-8", etag, libs[i].gz, len);
    }
    case DEVUI_LOCAL_R_FILE:
        return gz(r, f->type, k.etag, k.l.cfg.bundle + f->offset, f->len);
    default:
        return plain(r, devui_local_status(rt));
    }
}

/* the path of the request, without the query */
static void path_of(httpd_req_t *r, char *out, size_t n)
{
    size_t i = 0;
    while (r->uri[i] != '\0' && r->uri[i] != '?' && r->uri[i] != '#' && i + 1 < n) {
        out[i] = r->uri[i];
        i++;
    }
    out[i] = '\0';
}

static const char *method_of(httpd_req_t *r)
{
    return r->method == HTTP_GET ? "GET" : r->method == HTTP_HEAD ? "HEAD" : r->method == HTTP_POST ? "POST" : "OTHER";
}

/* The decision of a request (devui_local_route), with what came in its headers. */
static devui_local_route_t route(httpd_req_t *r, bool upgrade, char *cookie, size_t cookie_n, devui_local_file_t *f)
{
    char path[CONFIG_HTTPD_MAX_URI_LEN + 1], host[80], origin[96], proto[64];
    devui_local_req_t q = {0};
    devui_local_route_t rt;
    path_of(r, path, sizeof path);
    q.method = method_of(r);
    q.path = path;
    q.host = hdr(r, "Host", host, sizeof host);
    q.origin = hdr(r, "Origin", origin, sizeof origin);
    q.cookie = hdr(r, "Cookie", cookie, cookie_n);
    if (q.cookie == NULL) {
        cookie[0] = '\0'; /* no Cookie header: the IDF leaves the buffer as it was, and answer() reads it */
    }
    q.subprotocol = hdr(r, "Sec-WebSocket-Protocol", proto, sizeof proto);
    q.upgrade = upgrade;
    q.open_ap = via_open_ap(r);
    lock();
    rt = devui_local_route(&k.l, &q, f);
    unlock();
    return rt;
}

static esp_err_t on_request(httpd_req_t *r)
{
    char cookie[512];
    devui_local_file_t f = {0};
    devui_local_route_t rt = route(r, false, cookie, sizeof cookie, &f);
    return answer(r, rt, &f, cookie);
}

/* The upgrade: only to a DEVUI_LOCAL_R_WS (the login, the Origin, the subprotocol); the rest answered and closed. */
static esp_err_t ws_pre(httpd_req_t *r)
{
    char cookie[512];
    devui_local_file_t f;
    devui_local_route_t rt = route(r, true, cookie, sizeof cookie, &f);
    if (rt == DEVUI_LOCAL_R_WS) {
        if (devui_esp_local_tabs() >= k.l.cfg.max_tabs) {
            (void)plain(r, 503); /* every tab taken: the lib tries again with its backoff */
            return ESP_FAIL;
        }
        return ESP_OK;
    }
    (void)answer(r, rt == DEVUI_LOCAL_R_LOGIN_401 ? DEVUI_LOCAL_R_401 : rt, &f, cookie);
    return ESP_FAIL;
}

static esp_err_t ws_post(httpd_req_t *r)
{
    char cookie[512];
    if (hdr(r, "Cookie", cookie, sizeof cookie) == NULL) {
        cookie[0] = '\0';
    }
    return post_in(IN_OPEN, httpd_req_to_sockfd(r), dup_str(cookie), 0) ? ESP_OK : ESP_FAIL;
}

/* A frame of a tab: binary and whole, to the SDK's task; text closes with 1003 (spec §2). */
static esp_err_t on_ws(httpd_req_t *r)
{
    httpd_ws_frame_t f = {0};
    uint8_t *buf;
    size_t len;
    if (httpd_ws_recv_frame(r, &f, 0) != ESP_OK) {
        return ESP_FAIL;
    }
    if (f.type == HTTPD_WS_TYPE_TEXT) {
        queue_out(httpd_req_to_sockfd(r), DEVUI_CODE_UNSUPPORTED_DATA, NULL, 0);
        return ESP_OK;
    }
    if (f.type != HTTPD_WS_TYPE_BINARY || !f.final || f.len > LOCAL_FRAME_MAX) {
        return ESP_FAIL; /* a fragmented or huge frame: the tab goes */
    }
    buf = (uint8_t *)malloc(f.len > 0 ? f.len : 1);
    if (buf == NULL) {
        return ESP_FAIL;
    }
    f.payload = buf;
    len = f.len;
    if (f.len > 0 && httpd_ws_recv_frame(r, &f, f.len) != ESP_OK) {
        devui_esp_msg_free(buf, len);
        return ESP_FAIL;
    }
    if (f.len > (size_t)k.l.cfg.max_rx_frame + 1u) {
        /* above MAX_RX_FRAME the core answers 4413 from the header alone: only that much waits in the inbox, so a tab
         * cannot hold LOCAL_INBOX frames of LOCAL_FRAME_MAX in the heap. The rest is zeroed: it may have a password, and what
         * the realloc gives back is out of reach */
        uint8_t *cut;
        memset(buf + DEVUI_HDR_SIZE, 0, f.len - DEVUI_HDR_SIZE);
        cut = (uint8_t *)realloc(buf, (size_t)k.l.cfg.max_rx_frame + 1u);
        buf = cut != NULL ? cut : buf;
        f.len = (size_t)k.l.cfg.max_rx_frame + 1u;
    }
    return post_in(IN_FRAME, httpd_req_to_sockfd(r), buf, f.len) ? ESP_OK : ESP_FAIL;
}

static void on_close(httpd_handle_t hd, int fd)
{
    (void)hd;
    (void)post_in(IN_CLOSED, fd, NULL, 0);
    close(fd);
}

/* --- the SDK's task ------------------------------------------------------------------------------------------------- */

esp_err_t devui_esp_local_start(const devui_esp_local_cfg_t *cfg)
{
    devui_local_events_t ev = {e_send, e_close, e_session, e_data, NULL};
    devui_local_config_t lc = {cfg->tabs, cfg->max_rx_frame, cfg->max_rx_msg, cfg->max_tx_msg,
                               cfg->bundle, cfg->bundle_size, cfg->bundle_hash};
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    httpd_uri_t ws = {.uri = "/_devui/ws", .method = HTTP_GET, .handler = on_ws, .is_websocket = true,
                      .handle_ws_control_frames = false, .supported_subprotocol = DEVUI_LOCAL_SUBPROTOCOL,
                      .ws_pre_handshake_cb = ws_pre, .ws_post_handshake_cb = ws_post};
    httpd_uri_t get = {.uri = "/*", .method = HTTP_GET, .handler = on_request};
    httpd_uri_t head = {.uri = "/*", .method = HTTP_HEAD, .handler = on_request};
    httpd_uri_t post = {.uri = "/*", .method = HTTP_POST, .handler = on_request};
    int rc;
    if (k.running) {
        return ESP_OK;
    }
    if (ap_open_now()) {
        ESP_LOGW(TAG, "modo local recusado: o AP do app está aberto (sem senha); o SDK só serve em AP com WPA2/WPA3");
        return ESP_ERR_INVALID_STATE;
    }
    if (k.lock == NULL) {
        k.lock = xSemaphoreCreateRecursiveMutex();
        k.inbox = xQueueCreate(LOCAL_INBOX, sizeof(in_t));
        if (k.lock == NULL || k.inbox == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    lock();
    devui_local_init(&k.l, cfg->hal, &ev, &lc);
    devui_local_on_want(&k.l, e_want);
    rc = devui_local_secret_init(&k.l);
    unlock();
    if (rc != DEVUI_OK) {
        ESP_LOGW(TAG, "modo local recusado: a senha local não nasceu (%s)",
                 rc == DEVUI_ERR_NO_ENTROPY ? "sem fonte de entropia: ligue o rádio" : "a NVS não a guardou");
        return rc == DEVUI_ERR_NO_ENTROPY ? ESP_ERR_INVALID_STATE : ESP_FAIL;
    }
    if (cfg->bundle_hash != NULL) {
        char h[65];
        size_t i;
        for (i = 0; i < 32; i++) {
            snprintf(h + 2 * i, 3, "%02x", cfg->bundle_hash[i]);
        }
        hex_etag(k.etag, h);
    } else {
        strcpy(k.etag, "\"-\"");
    }
    hex_etag(k.lib_etag, devui_local_lib_sha256);
    hc.server_port = 80;
    hc.ctrl_port = 32769; /* away from another server of the app on the default 32768 */
    hc.max_uri_handlers = 4;
    hc.uri_match_fn = httpd_uri_match_wildcard;
    hc.close_fn = on_close;
    hc.stack_size = 6144;
    hc.max_resp_headers = 12;
    hc.max_open_sockets = (uint16_t)(cfg->tabs + 3u); /* the tabs and the page's own fetches */
    hc.lru_purge_enable = true;
    if (httpd_start(&k.hd, &hc) != ESP_OK || httpd_register_uri_handler(k.hd, &ws) != ESP_OK ||
        httpd_register_uri_handler(k.hd, &get) != ESP_OK || httpd_register_uri_handler(k.hd, &head) != ESP_OK ||
        httpd_register_uri_handler(k.hd, &post) != ESP_OK) {
        if (k.hd != NULL) {
            httpd_stop(k.hd);
            k.hd = NULL;
        }
        ESP_LOGE(TAG, "modo local: o servidor HTTP não subiu");
        return ESP_FAIL;
    }
    k.running = true;
    ESP_LOGI(TAG, "modo local no ar: porta 80, até %u abas", (unsigned)cfg->tabs);
    return ESP_OK;
}

static void drain(bool drop)
{
    in_t e;
    while (xQueueReceive(k.inbox, &e, 0) == pdTRUE) {
        if (!drop) {
            lock();
            switch (e.kind) {
            case IN_OPEN: {
                uint16_t session = 0;
                int rc = devui_local_open(&k.l, e.fd, (const char *)e.buf, &session);
                if (rc == DEVUI_LOCAL_ERR_FULL) {
                    queue_out(e.fd, DEVUI_CODE_TRY_LATER, NULL, 0);
                } else if (rc != DEVUI_OK) {
                    queue_out(e.fd, DEVUI_CODE_UNAUTHENTICATED, NULL, 0); /* the login ended between upgrade and here */
                }
                break;
            }
            case IN_FRAME:
                devui_local_feed(&k.l, e.fd, e.buf, e.len);
                break;
            case IN_CLOSED:
                devui_local_closed(&k.l, e.fd);
                break;
            default:
                break;
            }
            unlock();
        }
        devui_esp_msg_free(e.buf, e.len);
    }
}

void devui_esp_local_turn(void)
{
    if (!k.running) {
        return;
    }
    drain(false);
    lock();
    devui_local_tick(&k.l);
    unlock();
}

void devui_esp_local_stop(void)
{
    if (!k.running) {
        return;
    }
    lock();
    devui_local_drop_all(&k.l);
    k.running = false;
    unlock();
    httpd_stop(k.hd); /* its close_fn posts the tabs' ends: dropped below, the core already forgot them */
    k.hd = NULL;
    drain(true);
    ESP_LOGI(TAG, "modo local parado");
}

bool devui_esp_local_running(void)
{
    return k.running;
}

int devui_esp_local_send(uint16_t session, uint8_t flags, const uint8_t *data, size_t len)
{
    int rc;
    if (!k.running) {
        return DEVUI_LOCAL_ERR_NOT_OPEN;
    }
    lock();
    rc = devui_local_send(&k.l, session, flags, data, len);
    unlock();
    return rc;
}

int devui_esp_local_reply(uint16_t session, uint32_t conn, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    int rc;
    if (!k.running) {
        return DEVUI_LOCAL_ERR_STALE;
    }
    lock();
    rc = devui_local_reply(&k.l, session, conn, id, flags, data, len);
    unlock();
    return rc;
}

int devui_esp_local_close(uint16_t session, uint16_t reason)
{
    int rc;
    if (!k.running) {
        return DEVUI_LOCAL_ERR_NOT_OPEN;
    }
    lock();
    rc = devui_local_session_close(&k.l, session, reason);
    unlock();
    return rc;
}

bool devui_esp_local_session(uint16_t session, uint32_t *conn)
{
    bool open;
    if (!k.running) {
        return false;
    }
    lock();
    open = devui_local_session_open(&k.l, session, conn);
    unlock();
    return open;
}

size_t devui_esp_local_tabs(void)
{
    size_t n;
    if (!k.running) {
        return 0;
    }
    lock();
    n = devui_local_tabs(&k.l);
    unlock();
    return n;
}

esp_err_t devui_esp_local_secret(char *out, size_t size)
{
    int rc;
    if (k.lock == NULL || !k.l.has_secret) {
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    rc = devui_local_secret_text(&k.l, out, size);
    unlock();
    return rc == DEVUI_OK ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

esp_err_t devui_esp_local_renew(void)
{
    int rc;
    if (k.lock == NULL || !k.running) {
        return ESP_ERR_INVALID_STATE;
    }
    lock();
    rc = devui_local_secret_new(&k.l);
    unlock();
    if (rc == DEVUI_OK) {
        ESP_LOGW(TAG, "modo local: senha local nova; logins e abas locais derrubados");
    }
    return rc == DEVUI_OK ? ESP_OK : rc == DEVUI_ERR_NO_ENTROPY ? ESP_ERR_INVALID_STATE : ESP_FAIL;
}

#endif /* CONFIG_DEVUI_LOCAL */

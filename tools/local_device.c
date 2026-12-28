/* A board of the local mode on the PC (F3 T9.2, spec §13g, P77), for the end-to-end proof with a real browser: the core's
 * devui_local.c behind a minimal HTTP/1.1 and WebSocket server of its own (no TLS, as the board on the LAN), serving the
 * LED example's bundle (examples/led/web, the same the cloud serves) and the lib's copy the SDK carries. The app is the
 * LED example's logic: {"led":x} sets the LED and goes back to every tab as state, a request is echoed, a tab that opens
 * gets the state. No cloud: only the local mode. Not for production.
 *
 *   local_device [--port 8780] [--bind 127.0.0.1]
 *
 * It prints "senha local: XXXX-XXXX-XXXX-XXXX" and "pronto: http://<bind>:<port>/" on stdout, then one line per event. */

#define _GNU_SOURCE /* memmem */

#include "devui/devui_local.h"
#include "devui/devui_local_lib.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

extern const unsigned char devui_bundle[];
extern const unsigned long devui_bundle_size;

#define CLIENTS 16
#define RBUF 32768u

typedef struct {
    int fd;
    bool ws;
    bool gone; /* closed: dropped from the table after the turn */
    uint8_t buf[RBUF];
    size_t len;
} client_t;

static client_t clients[CLIENTS];
static devui_local_t L;
static devui_hal_t hal;
static uint8_t store_secret[32];
static size_t store_len;
static bool led;
static uint8_t bundle_hash[32];

/* --- HAL ------------------------------------------------------------------------------------------------------------- */

static uint64_t k_now(void *ctx)
{
    struct timespec ts;
    (void)ctx;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int s_load(void *ctx, const char *key, void *buf, size_t *len)
{
    (void)ctx;
    (void)key;
    if (store_len == 0 || *len < store_len) {
        return DEVUI_ERR_NOT_FOUND;
    }
    memcpy(buf, store_secret, store_len);
    *len = store_len;
    return DEVUI_OK;
}

static int s_store(void *ctx, const char *key, const void *buf, size_t len)
{
    (void)ctx;
    (void)key;
    if (len > sizeof store_secret) {
        return DEVUI_ERR;
    }
    memcpy(store_secret, buf, len);
    store_len = len;
    return DEVUI_OK;
}

static int c_random(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    return RAND_bytes(out, (int)n) == 1 ? DEVUI_OK : DEVUI_ERR;
}

static int c_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    (void)ctx;
    return EVP_Digest(data, n, out, NULL, EVP_sha256(), NULL) == 1 ? DEVUI_OK : DEVUI_ERR;
}

/* --- the sockets ------------------------------------------------------------------------------------------------------ */

static client_t *client_of(int fd)
{
    size_t i;
    for (i = 0; i < CLIENTS; i++) {
        if (clients[i].fd == fd && !clients[i].gone) {
            return &clients[i];
        }
    }
    return NULL;
}

static void write_all(int fd, const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    while (n > 0) {
        ssize_t w = write(fd, b, n);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) {
                continue;
            }
            return;
        }
        b += w;
        n -= (size_t)w;
    }
}

static void ws_frame(int fd, uint8_t opcode, const uint8_t *p, size_t n)
{
    uint8_t h[10];
    size_t hl = 2;
    h[0] = (uint8_t)(0x80u | opcode);
    if (n < 126) {
        h[1] = (uint8_t)n;
    } else if (n < 65536) {
        h[1] = 126;
        h[2] = (uint8_t)(n >> 8);
        h[3] = (uint8_t)n;
        hl = 4;
    } else {
        int i;
        h[1] = 127;
        for (i = 0; i < 8; i++) {
            h[2 + i] = (uint8_t)((uint64_t)n >> (56 - 8 * i));
        }
        hl = 10;
    }
    write_all(fd, h, hl);
    write_all(fd, p, n);
}

static void drop(client_t *c)
{
    if (c->gone) {
        return;
    }
    c->gone = true;
    close(c->fd);
    if (c->ws) {
        devui_local_closed(&L, c->fd);
    }
}

/* --- the core's events -------------------------------------------------------------------------------------------- */

static void e_send(void *ctx, int fd, const uint8_t *frame, size_t len)
{
    (void)ctx;
    ws_frame(fd, 0x2, frame, len);
}

static void e_close(void *ctx, int fd, uint16_t code)
{
    client_t *c = client_of(fd);
    uint8_t b[2] = {(uint8_t)(code >> 8), (uint8_t)code};
    (void)ctx;
    printf("aba fechada pela placa: código %u\n", code);
    ws_frame(fd, 0x8, b, 2);
    if (c != NULL) {
        drop(c);
    }
}

static void tell(uint16_t session)
{
    char b[24];
    int n = snprintf(b, sizeof b, "{\"led\":%s}", led ? "true" : "false");
    (void)devui_local_send(&L, session, DEVUI_F_TEXT | DEVUI_F_STATE, (const uint8_t *)b, (size_t)n);
}

static void e_session(void *ctx, uint16_t session, bool open, const uint8_t *user)
{
    (void)ctx;
    (void)user;
    printf("sessão local 0x%04X %s\n", session, open ? "aberta (operador)" : "fechada");
    fflush(stdout);
    if (open) {
        tell(session);
    }
}

static void e_data(void *ctx, uint16_t session, uint32_t id, uint8_t flags, uint32_t conn, const uint8_t *data,
                   size_t len)
{
    (void)ctx;
    printf("mensagem da sessão 0x%04X (id %u, %u B%s)\n", session, (unsigned)id, (unsigned)len,
           (flags & DEVUI_F_REQUEST) ? ", pedido" : "");
    fflush(stdout);
    if (flags & DEVUI_F_REQUEST) {
        (void)devui_local_reply(&L, session, conn, id, flags, data, len); /* the LED example echoes */
        return;
    }
    if (len > 8 && memcmp(data, "{\"led\":", 7) == 0) {
        led = data[7] == 't';
        printf("LED %s pela página local\n", led ? "aceso" : "apagado");
        fflush(stdout);
    }
    tell(DEVUI_SESSION_CONN);
}

/* --- HTTP ------------------------------------------------------------------------------------------------------------- */

/* the value of a header in the request head (NUL-terminated copy in out); NULL when absent */
static const char *header(const char *head, const char *name, char *out, size_t n)
{
    size_t nl = strlen(name);
    const char *p = strstr(head, "\r\n");
    while (p != NULL && p[2] != '\r') {
        const char *line = p + 2;
        const char *end = strstr(line, "\r\n");
        if (end == NULL) {
            break;
        }
        if ((size_t)(end - line) > nl && strncasecmp(line, name, nl) == 0 && line[nl] == ':') {
            const char *v = line + nl + 1;
            size_t vl;
            while (*v == ' ') {
                v++;
            }
            vl = (size_t)(end - v);
            if (vl >= n) {
                vl = n - 1;
            }
            memcpy(out, v, vl);
            out[vl] = '\0';
            return out;
        }
        p = end;
    }
    return NULL;
}

static const char *reason_of(uint16_t st)
{
    switch (st) {
    case 200: return "OK";
    case 204: return "No Content";
    case 304: return "Not Modified";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 421: return "Misdirected Request";
    case 429: return "Too Many Requests";
    case 503: return "Service Unavailable";
    default: return "Bad Request";
    }
}

static void respond(int fd, uint16_t st, const char *type, const char *cache, const char *extra, const void *body,
                    size_t n, bool head_only)
{
    char h[1024];
    int hl = snprintf(h, sizeof h,
                      "HTTP/1.1 %u %s\r\nContent-Type: %s\r\nContent-Length: %u\r\nCache-Control: %s\r\n"
                      "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
                      "Content-Security-Policy: " DEVUI_LOCAL_CSP "\r\n%sConnection: close\r\n\r\n",
                      st, reason_of(st), type, (unsigned)n, cache, extra != NULL ? extra : "");
    write_all(fd, h, (size_t)hl);
    if (!head_only && n > 0) {
        write_all(fd, body, n);
    }
}

static void plain(int fd, uint16_t st)
{
    respond(fd, st, "text/plain; charset=utf-8", "no-store", NULL, reason_of(st), strlen(reason_of(st)), false);
}

static void hex_etag(char *out, const uint8_t *h32)
{
    int i;
    out[0] = '"';
    for (i = 0; i < 32; i++) {
        sprintf(out + 1 + 2 * i, "%02x", h32[i]);
    }
    out[65] = '"';
    out[66] = '\0';
}

static void gz(int fd, const char *head, const char *type, const char *etag, const uint8_t *data, size_t n,
               bool head_only)
{
    char inm[80], extra[160];
    snprintf(extra, sizeof extra, "Content-Encoding: gzip\r\nETag: %s\r\n", etag);
    if (header(head, "If-None-Match", inm, sizeof inm) != NULL && strcmp(inm, etag) == 0) {
        snprintf(extra, sizeof extra, "ETag: %s\r\n", etag);
        respond(fd, 304, type, "no-cache", extra, NULL, 0, true);
        return;
    }
    respond(fd, 200, type, "no-cache", extra, data, n, head_only);
}

/* a whole request in c->buf: answered; true when the socket became a tab */
static bool http(client_t *c, size_t head_len)
{
    char head[8192], method[8], path[512], host[128], origin[160], cookie[1024], proto[64], upgrade[32], key[64];
    devui_local_req_t q = {0};
    devui_local_file_t f = {0};
    devui_local_route_t rt;
    const char *body;
    size_t body_len = 0;
    char cl[16];
    if (head_len + 2 >= sizeof head) {
        plain(c->fd, 400);
        return false;
    }
    memcpy(head, c->buf, head_len + 2); /* with the last header's CRLF: header() reads line by line */
    head[head_len + 2] = '\0';
    if (sscanf(head, "%7s %511s", method, path) != 2) {
        plain(c->fd, 400);
        return false;
    }
    if (strchr(path, '?') != NULL) {
        *strchr(path, '?') = '\0';
    }
    if (header(head, "Content-Length", cl, sizeof cl) != NULL) {
        body_len = (size_t)strtoul(cl, NULL, 10);
    }
    body = (const char *)c->buf + head_len + 4;
    q.method = method;
    q.path = path;
    q.host = header(head, "Host", host, sizeof host);
    q.origin = header(head, "Origin", origin, sizeof origin);
    q.cookie = header(head, "Cookie", cookie, sizeof cookie);
    q.subprotocol = header(head, "Sec-WebSocket-Protocol", proto, sizeof proto);
    q.upgrade = header(head, "Upgrade", upgrade, sizeof upgrade) != NULL && strcasecmp(upgrade, "websocket") == 0;
    rt = devui_local_route(&L, &q, &f);
    printf("%s %s -> %u\n", method, path, rt == DEVUI_LOCAL_R_WS ? 101 : devui_local_status(rt));
    fflush(stdout);
    switch (rt) {
    case DEVUI_LOCAL_R_LOGIN_PAGE:
    case DEVUI_LOCAL_R_LOGIN_401:
        respond(c->fd, devui_local_status(rt), "text/html; charset=utf-8", "no-store", NULL, devui_local_login_html,
                devui_local_login_html_len, false);
        return false;
    case DEVUI_LOCAL_R_NONCE: {
        char n[40], out[96];
        uint32_t retry = 0;
        int rc = devui_local_nonce(&L, n, sizeof n, &retry);
        if (rc == DEVUI_LOCAL_ERR_LOCKED) {
            snprintf(out, sizeof out, "{\"error\":\"locked\",\"retry_after_ms\":%u}", (unsigned)retry);
            respond(c->fd, 429, "application/json", "no-store", NULL, out, strlen(out), false);
        } else {
            snprintf(out, sizeof out, "{\"n\":\"%s\"}", n);
            respond(c->fd, 200, "application/json", "no-store", NULL, out, strlen(out), false);
        }
        return false;
    }
    case DEVUI_LOCAL_R_LOGIN: {
        char ck[40], extra[160], out[96];
        uint32_t retry = 0;
        int rc = devui_local_login(&L, body, body_len, ck, sizeof ck, &retry);
        if (rc == DEVUI_OK) {
            snprintf(extra, sizeof extra, "Set-Cookie: " DEVUI_LOCAL_COOKIE "=%s; Max-Age=%u; Path=/; HttpOnly; "
                                          "SameSite=Strict\r\n", ck, (unsigned)DEVUI_LOCAL_LOGIN_TTL_S);
            respond(c->fd, 204, "text/plain", "no-store", extra, NULL, 0, true);
            printf("login aceito\n");
        } else if (rc == DEVUI_LOCAL_ERR_LOCKED) {
            snprintf(out, sizeof out, "{\"error\":\"locked\",\"retry_after_ms\":%u}", (unsigned)retry);
            respond(c->fd, 429, "application/json", "no-store", NULL, out, strlen(out), false);
            printf("login bloqueado por %u ms\n", (unsigned)retry);
        } else {
            respond(c->fd, 403, "application/json", "no-store", NULL, "{\"error\":\"denied\"}", 18, false);
            printf("login recusado\n");
        }
        fflush(stdout);
        return false;
    }
    case DEVUI_LOCAL_R_LOGOUT:
        devui_local_logout(&L, q.cookie);
        respond(c->fd, 204, "text/plain", "no-store",
                "Set-Cookie: " DEVUI_LOCAL_COOKIE "=; Max-Age=0; Path=/; HttpOnly; SameSite=Strict\r\n", NULL, 0, true);
        return false;
    case DEVUI_LOCAL_R_ENV:
        respond(c->fd, 200, "application/json", "no-store", NULL, DEVUI_LOCAL_ENV, strlen(DEVUI_LOCAL_ENV), false);
        return false;
    case DEVUI_LOCAL_R_LIB:
    case DEVUI_LOCAL_R_LIB_CONTRACT: {
        const bool lib = rt == DEVUI_LOCAL_R_LIB;
        char etag[67];
        uint8_t h[32];
        size_t i;
        for (i = 0; i < 32; i++) {
            unsigned v;
            sscanf((lib ? devui_local_lib_sha256 : devui_local_contract_sha256) + 2 * i, "%2x", &v);
            h[i] = (uint8_t)v;
        }
        hex_etag(etag, h);
        gz(c->fd, head, "text/javascript; charset=utf-8", etag, lib ? devui_local_lib_gz : devui_local_contract_gz,
           lib ? devui_local_lib_gz_len : devui_local_contract_gz_len,
           strcmp(method, "HEAD") == 0);
        return false;
    }
    case DEVUI_LOCAL_R_FILE: {
        char etag[67];
        hex_etag(etag, bundle_hash);
        gz(c->fd, head, f.type, etag, devui_bundle + f.offset, f.len, strcmp(method, "HEAD") == 0);
        return false;
    }
    case DEVUI_LOCAL_R_WS: {
        static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        char cat[128], acc[64], resp[512];
        uint8_t sha[20];
        uint16_t session = 0;
        int rc;
        if (header(head, "Sec-WebSocket-Key", key, sizeof key) == NULL) {
            plain(c->fd, 400);
            return false;
        }
        if (devui_local_tabs(&L) >= L.cfg.max_tabs) {
            plain(c->fd, 503);
            return false;
        }
        snprintf(cat, sizeof cat, "%s%s", key, guid);
        SHA1((const unsigned char *)cat, strlen(cat), sha);
        EVP_EncodeBlock((unsigned char *)acc, sha, 20);
        snprintf(resp, sizeof resp,
                 "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Accept: %s\r\nSec-WebSocket-Protocol: " DEVUI_LOCAL_SUBPROTOCOL "\r\n\r\n", acc);
        write_all(c->fd, resp, strlen(resp));
        c->ws = true;
        rc = devui_local_open(&L, c->fd, q.cookie, &session);
        if (rc != DEVUI_OK) {
            uint8_t b[2] = {DEVUI_CODE_TRY_LATER >> 8, DEVUI_CODE_TRY_LATER & 0xFF};
            ws_frame(c->fd, 0x8, b, 2);
            c->ws = false;
            return false;
        }
        return true;
    }
    default:
        plain(c->fd, devui_local_status(rt));
        return false;
    }
}

/* the WebSocket frames of a tab in c->buf (masked, as from a browser) */
static void ws_in(client_t *c)
{
    for (;;) {
        size_t n = c->len, hl = 2, pl, i;
        uint8_t op, *mask, *p;
        if (n < 2) {
            return;
        }
        op = c->buf[0] & 0x0F;
        pl = c->buf[1] & 0x7F;
        if ((c->buf[1] & 0x80) == 0 || (c->buf[0] & 0x80) == 0) {
            drop(c); /* unmasked or fragmented: not a browser's whole message */
            return;
        }
        if (pl == 126) {
            if (n < 4) {
                return;
            }
            pl = ((size_t)c->buf[2] << 8) | c->buf[3];
            hl = 4;
        } else if (pl == 127) {
            drop(c);
            return;
        }
        if (n < hl + 4 + pl) {
            if (hl + 4 + pl > RBUF) {
                drop(c);
            }
            return;
        }
        mask = c->buf + hl;
        p = mask + 4;
        for (i = 0; i < pl; i++) {
            p[i] ^= mask[i % 4];
        }
        if (op == 0x2) {
            devui_local_feed(&L, c->fd, p, pl);
        } else if (op == 0x9) {
            ws_frame(c->fd, 0xA, p, pl);
        } else if (op == 0x8) {
            ws_frame(c->fd, 0x8, p, pl < 2 ? pl : 2);
            drop(c);
            return;
        } else if (op == 0x1) {
            uint8_t b[2] = {DEVUI_CODE_UNSUPPORTED_DATA >> 8, DEVUI_CODE_UNSUPPORTED_DATA & 0xFF};
            ws_frame(c->fd, 0x8, b, 2);
            drop(c);
            return;
        }
        if (c->gone) {
            return;
        }
        memmove(c->buf, c->buf + hl + 4 + pl, n - (hl + 4 + pl));
        c->len = n - (hl + 4 + pl);
    }
}

static void readable(client_t *c)
{
    ssize_t r = read(c->fd, c->buf + c->len, RBUF - c->len);
    if (r <= 0) {
        drop(c);
        return;
    }
    c->len += (size_t)r;
    if (c->ws) {
        ws_in(c);
        return;
    }
    {
        uint8_t *end = (uint8_t *)memmem(c->buf, c->len, "\r\n\r\n", 4);
        size_t head_len, need;
        char cl[16], tmp[8192];
        if (end == NULL) {
            if (c->len == RBUF) {
                drop(c);
            }
            return;
        }
        head_len = (size_t)(end - c->buf);
        need = head_len + 4;
        if (head_len + 2 < sizeof tmp) {
            memcpy(tmp, c->buf, head_len + 2);
            tmp[head_len + 2] = '\0';
            if (header(tmp, "Content-Length", cl, sizeof cl) != NULL) {
                need += (size_t)strtoul(cl, NULL, 10);
            }
        }
        if (c->len < need) {
            return;
        }
        if (http(c, head_len)) {
            c->len -= need;
            memmove(c->buf, c->buf + need, c->len);
            return; /* a tab now */
        }
        drop(c); /* Connection: close */
    }
}

int main(int argc, char **argv)
{
    int port = 8780, lfd, one = 1, i;
    const char *bind_to = "127.0.0.1";
    struct sockaddr_in a;
    char pw[DEVUI_LOCAL_SECRET_TEXT];
    devui_local_events_t ev = {e_send, e_close, e_session, e_data, NULL};
    devui_local_config_t cfg = {2, 1024, 4096, 4096, devui_bundle, devui_bundle_size, bundle_hash};
    for (i = 1; i + 1 < argc; i += 2) {
        if (strcmp(argv[i], "--port") == 0) {
            port = atoi(argv[i + 1]);
        } else if (strcmp(argv[i], "--bind") == 0) {
            bind_to = argv[i + 1];
        }
    }
    /* a browser that closes the tab in the middle of a write: write() says EPIPE, as lwIP does on the board, not a signal */
    signal(SIGPIPE, SIG_IGN);
    hal.storage.load = s_load;
    hal.storage.store = s_store;
    hal.crypto.random = c_random;
    hal.crypto.sha256 = c_sha256;
    hal.clock.now_ms = k_now;
    (void)c_sha256(NULL, devui_bundle, devui_bundle_size, bundle_hash);
    devui_local_init(&L, &hal, &ev, &cfg);
    if (devui_local_secret_init(&L) != DEVUI_OK || devui_local_secret_text(&L, pw, sizeof pw) != DEVUI_OK) {
        fprintf(stderr, "sem senha local\n");
        return 1;
    }
    lfd = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, bind_to, &a.sin_addr);
    if (bind(lfd, (struct sockaddr *)&a, sizeof a) != 0 || listen(lfd, 16) != 0) {
        perror("bind");
        return 1;
    }
    for (i = 0; i < CLIENTS; i++) {
        clients[i].fd = -1;
    }
    printf("senha local: %s\npronto: http://%s:%d/\n", pw, bind_to, port);
    fflush(stdout);
    for (;;) {
        struct pollfd pf[CLIENTS + 1];
        int n = 0, k;
        pf[n].fd = lfd;
        pf[n++].events = POLLIN;
        for (i = 0; i < CLIENTS; i++) {
            if (clients[i].fd >= 0 && !clients[i].gone) {
                pf[n].fd = clients[i].fd;
                pf[n++].events = POLLIN;
            }
        }
        k = poll(pf, (nfds_t)n, 1000);
        if (k > 0 && (pf[0].revents & POLLIN)) {
            int fd = accept(lfd, NULL, NULL);
            for (i = 0; fd >= 0 && i < CLIENTS; i++) {
                if (clients[i].fd < 0) {
                    clients[i].fd = fd;
                    clients[i].ws = false;
                    clients[i].gone = false;
                    clients[i].len = 0;
                    fd = -1;
                }
            }
            if (fd >= 0) {
                close(fd);
            }
        }
        for (k = 1; k < n; k++) {
            if (pf[k].revents & (POLLIN | POLLHUP | POLLERR)) {
                client_t *c = client_of(pf[k].fd);
                if (c != NULL) {
                    readable(c);
                }
            }
        }
        devui_local_tick(&L);
        for (i = 0; i < CLIENTS; i++) {
            if (clients[i].gone) {
                clients[i].fd = -1;
                clients[i].gone = false;
            }
        }
        fflush(stdout);
    }
}

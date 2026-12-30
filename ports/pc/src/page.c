#include "page.h"

#include "devui.h"
#include "devui/devui_local_lib.h"

#include <openssl/evp.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLIENTS (PAGE_WAITS - 2u) /* the tabs, and as many connections again for their files */
#define HEAD_MAX 8192u
#define BODY_MAX 256u
#define FRAME_MAX 16384u            /* a tab's frame; the core refuses above its own, lower */
#define OUT_MAX (4u << 20)          /* what waits for a browser that does not read: past it, it leaves */
#define REQUEST_MS 10000u           /* a request whole, and an answer taken, in this long */

typedef struct {
    bool used, ws, closing; /* closing: nothing more to read or to say but what is in out */
    os_sock_t sock;
    int handle;
    uint64_t since; /* the connection, or the last byte an answer moved */
    uint8_t in[HEAD_MAX + FRAME_MAX + 16u];
    size_t in_len;
    uint8_t *out;
    size_t out_at, out_len, out_cap;
} client_t;

static struct {
    bool running;
    page_config_t k;
    devui_local_t l;
    os_sock_t lis[2];
    size_t n_lis;
    client_t *c; /* CLIENTS */
    bool wipe;   /* page_wipe */
    int next_handle;
    char etag[67], lib_etag[67], contract_etag[67];
    char cookie[32];     /* the cookie's name here: a browser keeps one jar for every port of a machine */
    uint64_t deaf_until; /* no accept until then: the process has no descriptor left */
} p;

static struct {
    const uint8_t *gz;
    size_t len;
    const char *sha256;
} more[2]; /* page_lib */

void page_lib(int which, const uint8_t *gz, size_t len, const char *sha256)
{
    const int i = which - (int)DEVUI_LOCAL_R_LIB_THING;
    more[i].gz = gz;
    more[i].len = len;
    more[i].sha256 = sha256;
}

static void put(client_t *c, const void *data, size_t n)
{
    if (c->closing && c->ws) {
        return;
    }
    if (c->out_at > 0 && (c->out_at == c->out_len || (c->out_len + n > c->out_cap && c->out_at >= c->out_len / 2u))) {
        memmove(c->out, c->out + c->out_at, c->out_len - c->out_at); /* what left gives its room back */
        c->out_len -= c->out_at;
        c->out_at = 0;
    }
    if (c->out_len + n > c->out_cap) {
        size_t cap = c->out_cap == 0 ? 4096u : c->out_cap;
        uint8_t *b;
        while (cap < c->out_len + n) {
            cap *= 2u;
        }
        b = c->out_len - c->out_at + n <= OUT_MAX ? (uint8_t *)realloc(c->out, cap) : NULL;
        if (b == NULL) {
            c->closing = true;
            c->out_at = c->out_len = 0; /* a message lost would leave a hole: the tab goes (D8) */
            return;
        }
        c->out = b;
        c->out_cap = cap;
    }
    memcpy(c->out + c->out_len, data, n);
    c->out_len += n;
}

static void frame(client_t *c, uint8_t op, const uint8_t *data, size_t n)
{
    uint8_t h[10];
    size_t hl = 2;
    h[0] = (uint8_t)(0x80u | op);
    if (n < 126) {
        h[1] = (uint8_t)n;
    } else if (n <= 0xFFFFu) {
        h[1] = 126;
        h[2] = (uint8_t)(n >> 8);
        h[3] = (uint8_t)n;
        hl = 4;
    } else { /* the largest message and its head pass 16 bits */
        h[1] = 127;
        memset(h + 2, 0, 4);
        h[6] = (uint8_t)(n >> 24);
        h[7] = (uint8_t)(n >> 16);
        h[8] = (uint8_t)(n >> 8);
        h[9] = (uint8_t)n;
        hl = 10;
    }
    put(c, h, hl);
    if (n > 0) {
        put(c, data, n);
    }
}

static client_t *client(int handle)
{
    size_t i;
    for (i = 0; i < CLIENTS; i++) {
        if (p.c[i].used && p.c[i].handle == handle) {
            return &p.c[i];
        }
    }
    return NULL;
}

/* The socket goes; a tab's session with it. */
static void drop(client_t *c)
{
    bool tab = c->ws;
    int h = c->handle;
    os_sock_close(c->sock);
    free(c->out);
    c->out = NULL;
    if (p.wipe) { /* closed inside the message that had the secret */
        memset(c->in, 0, sizeof c->in);
    }
    c->out_at = c->out_len = c->out_cap = c->in_len = 0;
    c->used = c->ws = c->closing = false;
    c->sock = OS_NO_SOCK;
    if (tab) {
        devui_local_closed(&p.l, h);
    }
}

static void end(client_t *c, uint16_t code)
{
    uint8_t b[2];
    b[0] = (uint8_t)(code >> 8);
    b[1] = (uint8_t)code;
    frame(c, 0x8, b, 2);
    c->closing = true;
    c->since = os_mono_ms();
}

/* --- the core's ----------------------------------------------------------------------------------------------------- */

static void e_send(void *ctx, int handle, const uint8_t *data, size_t len)
{
    client_t *c = client(handle);
    (void)ctx;
    if (c != NULL && !c->closing) {
        frame(c, 0x2, data, len);
    }
}

static void e_close(void *ctx, int handle, uint16_t code)
{
    client_t *c = client(handle);
    (void)ctx;
    if (c != NULL && !c->closing) {
        end(c, code);
    }
}

/* --- HTTP ----------------------------------------------------------------------------------------------------------- */

static bool same(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        x = x >= 'A' && x <= 'Z' ? (char)(x + 32) : x;
        y = y >= 'A' && y <= 'Z' ? (char)(y + 32) : y;
        if (x != y) {
            return false;
        }
    }
    return true;
}

/* The value of a header of the head (which ends with its last CRLF and a NUL), into out; NULL when it is not there or does
 * not fit. */
static const char *header(const char *head, const char *name, char *out, size_t cap)
{
    size_t n = strlen(name), vl;
    const char *q = strstr(head, "\r\n"), *v, *e;
    for (; q != NULL && q[2] != '\0'; q = strstr(q + 2, "\r\n")) {
        const char *line = q + 2;
        e = strstr(line, "\r\n");
        if (e != NULL && (size_t)(e - line) > n && same(line, name, n) && line[n] == ':') {
            for (v = line + n + 1; *v == ' ' || *v == '\t'; v++) {
            }
            vl = (size_t)(e - v);
            if (vl >= cap) {
                return NULL;
            }
            memcpy(out, v, vl);
            out[vl] = '\0';
            return out;
        }
    }
    return NULL;
}

/* The login of this page in the Cookie header, however long the header, as the core reads it ("devui_l=<token>"). */
static const char *login_cookie(const char *head, char *out, size_t cap)
{
    const char *q = strstr(head, "\r\n"), *e, *v;
    size_t n = strlen(p.cookie), i;
    for (; q != NULL && q[2] != '\0'; q = strstr(q + 2, "\r\n")) {
        if (!same(q + 2, "Cookie:", 7)) {
            continue;
        }
        e = strstr(q + 2, "\r\n");
        for (v = q + 9; e != NULL && v < e; v += v < e ? 1 : 0) {
            while (v < e && (*v == ' ' || *v == ';')) {
                v++;
            }
            if ((size_t)(e - v) > n && memcmp(v, p.cookie, n) == 0 && v[n] == '=') {
                for (i = 0, v += n + 1; v + i < e && v[i] != ';' && v[i] != ' '; i++) {
                }
                if (i <= DEVUI_LOCAL_TOKEN_HEX) {
                    snprintf(out, cap, DEVUI_LOCAL_COOKIE "=%.*s", (int)i, v);
                    return out;
                }
                return NULL;
            }
            while (v < e && *v != ';') {
                v++;
            }
        }
    }
    return NULL;
}

static const char *reason(uint16_t st)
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
    case 431: return "Request Header Fields Too Large";
    case 503: return "Service Unavailable";
    default: return "Bad Request";
    }
}

static void respond(client_t *c, uint16_t st, const char *type, const char *cache, const char *extra, const void *body,
                    size_t n, bool head_only)
{
    char h[1100];
    int hl = snprintf(h, sizeof h,
                      "HTTP/1.1 %u %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\nCache-Control: %s\r\n"
                      "X-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
                      "Content-Security-Policy: " DEVUI_LOCAL_CSP "\r\n%sConnection: close\r\n\r\n",
                      (unsigned)st, reason(st), type, (unsigned long)n, cache, extra != NULL ? extra : "");
    put(c, h, (size_t)hl);
    if (!head_only && n > 0) {
        put(c, body, n);
    }
    c->closing = true;
    c->since = os_mono_ms();
}

static void plain(client_t *c, uint16_t st)
{
    respond(c, st, "text/plain; charset=utf-8", "no-store", NULL, reason(st), strlen(reason(st)), false);
}

static void json(client_t *c, uint16_t st, const char *body)
{
    respond(c, st, "application/json", "no-store", NULL, body, strlen(body), false);
}

static void locked(client_t *c, uint32_t retry_ms)
{
    char b[80];
    snprintf(b, sizeof b, "{\"error\":\"locked\",\"retry_after_ms\":%lu}", (unsigned long)retry_ms);
    json(c, 429, b);
}

static void gz(client_t *c, const char *head, const char *type, const char *etag, const uint8_t *data, size_t n,
               bool head_only)
{
    char inm[80], extra[140];
    if (header(head, "If-None-Match", inm, sizeof inm) != NULL && strcmp(inm, etag) == 0) {
        snprintf(extra, sizeof extra, "ETag: %s\r\n", etag);
        respond(c, 304, type, "no-cache", extra, NULL, 0, true);
        return;
    }
    snprintf(extra, sizeof extra, "Content-Encoding: gzip\r\nETag: %s\r\n", etag);
    respond(c, 200, type, "no-cache", extra, data, n, head_only);
}

static void login(client_t *c, const char *body, size_t len)
{
    char ck[DEVUI_LOCAL_TOKEN_HEX + 1u], extra[160];
    uint32_t retry = 0;
    int rc = devui_local_login(&p.l, body, len, ck, sizeof ck, &retry);
    if (rc == DEVUI_OK) {
        snprintf(extra, sizeof extra, "Set-Cookie: %s=%s; Max-Age=%lu; Path=/; HttpOnly; SameSite=Strict\r\n", p.cookie, ck,
                 (unsigned long)DEVUI_LOCAL_LOGIN_TTL_S);
        respond(c, 204, "text/plain", "no-store", extra, NULL, 0, true);
        p.k.log(DEVUI_LOG_LEVEL_INFO, "página local: entrada aceita");
    } else if (rc == DEVUI_LOCAL_ERR_LOCKED) {
        locked(c, retry);
        p.k.log(DEVUI_LOG_LEVEL_WARN, "página local: entrada bloqueada por tentativas erradas");
    } else {
        json(c, 403, "{\"error\":\"denied\"}");
        p.k.log(DEVUI_LOG_LEVEL_WARN, "página local: entrada recusada");
    }
}

static bool upgrade(client_t *c, const char *head, const char *cookie)
{
    static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    char key[64], both[104], accept[32], h[240];
    uint8_t sha[20];
    unsigned int sl = 0;
    uint16_t session = 0;
    int n, rc;
    if (header(head, "Sec-WebSocket-Key", key, sizeof key) == NULL || strlen(key) != 24u) {
        plain(c, 400);
        return false;
    }
    if (devui_local_tabs(&p.l) >= p.l.cfg.max_tabs) {
        plain(c, 503); /* the lib tries again with its backoff */
        return false;
    }
    snprintf(both, sizeof both, "%s%s", key, GUID);
    if (EVP_Digest(both, strlen(both), sha, &sl, EVP_sha1(), NULL) != 1) {
        plain(c, 503);
        return false;
    }
    EVP_EncodeBlock((unsigned char *)accept, sha, 20);
    n = snprintf(h, sizeof h,
                 "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n"
                 "Sec-WebSocket-Protocol: " DEVUI_LOCAL_SUBPROTOCOL "\r\n\r\n",
                 accept);
    put(c, h, (size_t)n);
    c->ws = true;
    rc = devui_local_open(&p.l, c->handle, cookie, &session);
    if (rc != DEVUI_OK) {
        end(c, rc == DEVUI_LOCAL_ERR_FULL ? DEVUI_CODE_TRY_LATER : DEVUI_CODE_UNAUTHENTICATED);
    }
    return true;
}

/* The address a browser of this very machine writes: "localhost", with its port. A page of elsewhere never has it. */
static bool is_localhost(const char *h)
{
    return h != NULL && same(h, "localhost", strlen(h) < 9 ? strlen(h) + 1 : 9) && (h[9] == '\0' || h[9] == ':');
}

/* A request, when it is whole in c->in; what follows an upgrade stays for the tab. */
static void request(client_t *c)
{
    char head[HEAD_MAX + 3u], method[8], path[600], host[128], host2[150], origin[160], origin2[170], cookie[64], proto[64],
        up[32], cl[16];
    char env[DEVUI_LOCAL_ENV_MAX], n[DEVUI_LOCAL_TOKEN_HEX + 1u], b[120];
    devui_local_req_t q;
    devui_local_file_t f;
    devui_local_route_t rt;
    devui_prefs_frame_t pf;
    size_t hl = 0, bl = 0, i, m;
    uint32_t retry = 0;
    int rc;
    for (i = 0; i + 4 <= c->in_len && hl == 0; i++) {
        hl = memcmp(c->in + i, "\r\n\r\n", 4) == 0 ? i + 4 : 0;
    }
    if (hl == 0 ? c->in_len >= HEAD_MAX : hl > HEAD_MAX) {
        plain(c, 431);
        return;
    }
    if (hl == 0) {
        return;
    }
    memcpy(head, c->in, hl - 2u);
    head[hl - 2u] = '\0';
    if (strlen(head) != hl - 2u) { /* a NUL inside */
        plain(c, 400);
        return;
    }
    i = strcspn(head, " \r\n");
    m = head[i] == ' ' ? strcspn(head + i + 1, " \r\n?#") : 0;
    if (i == 0 || i >= sizeof method || m == 0 || m >= sizeof path || head[i + 1] != '/') {
        plain(c, 400);
        return;
    }
    memcpy(method, head, i);
    method[i] = '\0';
    memcpy(path, head + i + 1, m);
    path[m] = '\0';
    if (header(head, "Transfer-Encoding", cl, sizeof cl) != NULL) {
        plain(c, 400); /* the login's body is short and says its size */
        return;
    }
    if (header(head, "Content-Length", cl, sizeof cl) != NULL) {
        bl = strlen(cl) <= 6 && strspn(cl, "0123456789") == strlen(cl) ? (size_t)strtoul(cl, NULL, 10) : BODY_MAX + 1u;
        if (bl > BODY_MAX) {
            plain(c, 400);
            return;
        }
    }
    if (c->in_len < hl + bl) {
        return;
    }
    memset(&q, 0, sizeof q);
    memset(&f, 0, sizeof f);
    q.method = method;
    q.path = path;
    q.host = header(head, "Host", host, sizeof host);
    q.origin = header(head, "Origin", origin, sizeof origin);
    q.cookie = login_cookie(head, cookie, sizeof cookie);
    q.subprotocol = header(head, "Sec-WebSocket-Protocol", proto, sizeof proto);
    q.upgrade = header(head, "Upgrade", up, sizeof up) != NULL && strlen(up) == 9 && same(up, "websocket", 9);
    if (is_localhost(q.host)) { /* the core knows addresses only: the same request, by the address of the name */
        snprintf(host2, sizeof host2, "127.0.0.1%s", host + 9);
        q.host = host2;
        if (q.origin != NULL && strncmp(origin, "http://", 7) == 0 && is_localhost(origin + 7)) {
            snprintf(origin2, sizeof origin2, "http://127.0.0.1%s", origin + 16);
            q.origin = origin2;
        }
    }
    rt = devui_local_route(&p.l, &q, &f);
    switch (rt) {
    case DEVUI_LOCAL_R_WS:
        memmove(c->in, c->in + hl + bl, c->in_len - hl - bl);
        c->in_len -= hl + bl;
        (void)upgrade(c, head, q.cookie);
        return;
    case DEVUI_LOCAL_R_LOGIN_PAGE:
    case DEVUI_LOCAL_R_LOGIN_401:
        respond(c, devui_local_status(rt), "text/html; charset=utf-8", "no-store", NULL, devui_local_login_html,
                devui_local_login_html_len, strcmp(method, "HEAD") == 0);
        return;
    case DEVUI_LOCAL_R_NONCE:
        rc = devui_local_nonce(&p.l, n, sizeof n, &retry);
        if (rc == DEVUI_LOCAL_ERR_LOCKED) {
            locked(c, retry);
        } else if (rc != DEVUI_OK) {
            json(c, 503, "{\"error\":\"unavailable\"}");
        } else {
            snprintf(b, sizeof b, "{\"n\":\"%s\"}", n);
            json(c, 200, b);
        }
        return;
    case DEVUI_LOCAL_R_LOGIN:
        login(c, (const char *)c->in + hl, bl);
        return;
    case DEVUI_LOCAL_R_LOGOUT:
        devui_local_logout(&p.l, q.cookie);
        snprintf(b, sizeof b, "Set-Cookie: %s=; Max-Age=0; Path=/; HttpOnly; SameSite=Strict\r\n", p.cookie);
        respond(c, 204, "text/plain", "no-store", b, NULL, 0, true);
        return;
    case DEVUI_LOCAL_R_ENV:
        json(c, 200, devui_local_env(env, sizeof env, p.k.prefs(&pf) ? &pf : NULL) != 0 ? env : DEVUI_LOCAL_ENV);
        return;
    case DEVUI_LOCAL_R_LIB:
        gz(c, head, "text/javascript; charset=utf-8", p.lib_etag, devui_local_lib_gz, devui_local_lib_gz_len,
           strcmp(method, "HEAD") == 0);
        return;
    case DEVUI_LOCAL_R_LIB_CONTRACT:
        gz(c, head, "text/javascript; charset=utf-8", p.contract_etag, devui_local_contract_gz, devui_local_contract_gz_len,
           strcmp(method, "HEAD") == 0);
        return;
    case DEVUI_LOCAL_R_LIB_THING:
    case DEVUI_LOCAL_R_LIB_BIND: {
        const int which = (int)rt - (int)DEVUI_LOCAL_R_LIB_THING;
        char etag[67];
        if (more[which].gz == NULL) {
            plain(c, 404); /* a program with no schema of format 2 */
            return;
        }
        snprintf(etag, sizeof etag, "\"%.64s\"", more[which].sha256);
        gz(c, head, "text/javascript; charset=utf-8", etag, more[which].gz, more[which].len, strcmp(method, "HEAD") == 0);
        return;
    }
    case DEVUI_LOCAL_R_FILE:
        gz(c, head, f.type, p.etag, p.l.cfg.bundle + f.offset, f.len, strcmp(method, "HEAD") == 0);
        return;
    default:
        plain(c, devui_local_status(rt));
        return;
    }
}

/* --- a tab's frames ------------------------------------------------------------------------------------------------- */

static void frames(client_t *c)
{
    size_t at = 0;
    int h = c->handle;
    while (!c->closing && c->in_len - at >= 2) {
        uint8_t *f = c->in + at;
        uint8_t op = f[0] & 0x0Fu;
        size_t n = f[1] & 0x7Fu, hl = 2, i;
        if ((f[0] & 0xF0u) != 0x80u || (f[1] & 0x80u) == 0 || n == 127 || (op >= 8 && n > 125)) {
            end(c, 1002); /* in pieces, not masked, or of an extension: no browser of ours sends it */
            break;
        }
        if (n == 126) {
            if (c->in_len - at < 4) {
                break;
            }
            n = (size_t)f[2] << 8 | f[3];
            hl = 4;
        }
        if (n > FRAME_MAX) {
            end(c, DEVUI_CODE_TOO_LARGE);
            break;
        }
        if (c->in_len - at < hl + 4 + n) {
            break;
        }
        for (i = 0; i < n; i++) {
            f[hl + 4 + i] ^= f[hl + (i & 3u)];
        }
        at += hl + 4 + n;
        f += hl + 4;
        if (op == 0x2) {
            devui_local_feed(&p.l, h, f, n);
            if (!c->used || c->handle != h) {
                return; /* the program's callback stopped the page */
            }
        } else if (op == 0x9) {
            frame(c, 0xA, f, n);
        } else if (op == 0x8) {
            end(c, n >= 2 ? (uint16_t)((unsigned)f[0] << 8 | f[1]) : 1000);
        } else if (op != 0xA) {
            end(c, op == 0x1 ? DEVUI_CODE_UNSUPPORTED_DATA : 1002);
        }
    }
    if (c->used && c->handle == h) {
        memmove(c->in, c->in + at, c->in_len - at);
        c->in_len -= at;
        if (p.wipe) { /* where the memmove left a copy of what comes after */
            memset(c->in + c->in_len, 0, sizeof c->in - c->in_len);
            p.wipe = false;
        }
    }
}

void page_wipe(void)
{
    p.wipe = true;
}

/* --- the sockets ---------------------------------------------------------------------------------------------------- */

static void flush(client_t *c)
{
    while (c->out_at < c->out_len) {
        int n = os_sock_send(c->sock, c->out + c->out_at, c->out_len - c->out_at);
        if (n == 0) {
            drop(c);
            return;
        }
        if (n < 0) {
            return;
        }
        c->out_at += (size_t)n;
        c->since = os_mono_ms();
    }
    c->out_at = c->out_len = 0;
}

static void readable(client_t *c)
{
    int n = os_sock_recv(c->sock, c->in + c->in_len, sizeof c->in - c->in_len);
    if (n == 0) {
        drop(c);
    } else if (n > 0) {
        c->in_len += (size_t)n;
        if (c->closing) {
            c->in_len = 0;
        } else if (!c->ws) {
            request(c);
        }
        if (c->used && c->ws && !c->closing) {
            frames(c);
        }
    }
}

static void take(os_sock_t lis)
{
    os_sock_t sock = os_accept(lis);
    size_t i, late = CLIENTS;
    if (sock == OS_NO_SOCK) {
        p.deaf_until = os_mono_ms() + 100u; /* gone already, or no descriptor for it: not again at once */
        return;
    }
    for (i = 0; i < CLIENTS && p.c[i].used; i++) { /* full: the one that says nothing for the longest leaves */
        const client_t *c = &p.c[i];
        if (!c->ws && !c->closing && (late == CLIENTS || c->since < p.c[late].since)) {
            late = i;
        }
    }
    if (i == CLIENTS && late != CLIENTS) {
        drop(&p.c[late]);
    }
    for (i = 0; i < CLIENTS; i++) {
        if (!p.c[i].used) {
            client_t *c = &p.c[i];
            c->used = true;
            c->ws = c->closing = false;
            c->sock = sock;
            c->handle = ++p.next_handle;
            c->since = os_mono_ms();
            c->in_len = c->out_at = c->out_len = 0;
            return;
        }
    }
    os_sock_close(sock); /* full of tabs and of answers on their way: the browser tries again */
}

size_t page_waits(os_wait_t *w)
{
    size_t n = 0, i;
    if (!p.running) {
        return 0;
    }
    for (i = 0; i < p.n_lis; i++, n++) {
        w[n].sock = os_mono_ms() >= p.deaf_until ? p.lis[i] : OS_NO_SOCK;
        w[n].want = OS_READ;
        w[n].got = 0;
    }
    for (i = 0; i < CLIENTS; i++, n++) {
        const client_t *c = &p.c[i];
        w[n].sock = c->used ? c->sock : OS_NO_SOCK;
        w[n].want = OS_READ | (c->out_at < c->out_len ? OS_WRITE : 0u);
        w[n].got = 0;
    }
    return n;
}

void page_step(const os_wait_t *w, size_t n)
{
    size_t i;
    uint64_t now;
    if (!p.running || n != p.n_lis + CLIENTS) {
        return;
    }
    for (i = 0; i < CLIENTS && p.running; i++) {
        client_t *c = &p.c[i];
        if (c->used && c->sock == w[p.n_lis + i].sock && (w[p.n_lis + i].got & OS_READ) != 0) {
            readable(c);
        }
    }
    for (i = 0; i < p.n_lis && p.running; i++) {
        if (w[i].got != 0) {
            take(p.lis[i]);
        }
    }
    if (p.running) {
        devui_local_tick(&p.l);
    }
    now = os_mono_ms();
    for (i = 0; i < CLIENTS && p.running; i++) {
        client_t *c = &p.c[i];
        if (c->used && c->out_at < c->out_len) {
            flush(c);
        }
        if (!c->used) {
            continue;
        }
        if (c->closing && c->out_at == c->out_len && c->out_cap != 0) {
            os_sock_shut_send(c->sock); /* the browser reads it all and ends its side */
            free(c->out);
            c->out = NULL;
            c->out_cap = 0;
            c->since = now;
        } else if (c->closing && c->out_cap == 0 && now - c->since > 1000u) {
            drop(c);
        } else if ((!c->ws || c->closing || c->out_at < c->out_len) && now > c->since && now - c->since > REQUEST_MS) {
            drop(c);
        }
    }
}

/* --- start and stop ------------------------------------------------------------------------------------------------- */

bool page_running(void)
{
    return p.running;
}

int page_start(const page_config_t *k)
{
    static uint32_t conns; /* across the starts: a request kept by the program never names another tab's */
    devui_local_events_t ev;
    size_t i;
    int rc;
    if (p.running) {
        return PAGE_OK;
    }
    conns = p.l.conn_seq > conns ? p.l.conn_seq : conns;
    p.k = *k;
    p.deaf_until = 0;
    snprintf(p.cookie, sizeof p.cookie, DEVUI_LOCAL_COOKIE "_%u", (unsigned)k->port);
    memset(&ev, 0, sizeof ev);
    ev.send = e_send;
    ev.close = e_close;
    ev.session = k->session;
    ev.data = k->data;
    devui_local_init(&p.l, k->hal, &ev, &k->cfg);
    devui_local_on_want(&p.l, k->want);
    p.l.conn_seq = conns;
    if (devui_local_secret_init(&p.l) != DEVUI_OK) {
        k->log(DEVUI_LOG_LEVEL_ERROR, "página local: a senha não foi gravada na pasta de dados");
        return PAGE_ERR;
    }
    rc = os_listen(k->address, k->port, p.lis, &p.n_lis);
    if (rc != OS_OK) {
        k->log(DEVUI_LOG_LEVEL_ERROR, rc == OS_NOT_FOUND ? "página local: local_address não é um endereço desta máquina"
                                                         : "página local: a porta está ocupada ou não é permitida");
        return rc == OS_NOT_FOUND ? PAGE_ADDRESS : PAGE_ERR;
    }
    p.c = (client_t *)calloc(CLIENTS, sizeof *p.c);
    if (p.c == NULL) {
        for (i = 0; i < p.n_lis; i++) {
            os_sock_close(p.lis[i]);
        }
        return PAGE_ERR;
    }
    snprintf(p.lib_etag, sizeof p.lib_etag, "\"%.64s\"", devui_local_lib_sha256);
    snprintf(p.contract_etag, sizeof p.contract_etag, "\"%.64s\"", devui_local_contract_sha256);
    snprintf(p.etag, sizeof p.etag, "\"-\"");
    if (k->cfg.bundle_hash != NULL) {
        for (i = 0; i < 32; i++) {
            snprintf(p.etag + 1 + 2 * i, sizeof p.etag - 1 - 2 * i, "%02x\"", k->cfg.bundle_hash[i]);
        }
    }
    p.running = true;
    return PAGE_OK;
}

void page_stop(void)
{
    uint64_t until;
    size_t i;
    bool left = true;
    if (!p.running) {
        return;
    }
    devui_local_drop_all(&p.l);
    p.running = false;
    for (until = os_mono_ms() + 300u; left && os_mono_ms() < until;) { /* the closes on their way */
        left = false;
        for (i = 0; i < CLIENTS; i++) {
            if (p.c[i].used && p.c[i].out_at < p.c[i].out_len) {
                flush(&p.c[i]);
                left = left || (p.c[i].used && p.c[i].out_at < p.c[i].out_len);
            }
        }
        if (left) {
            os_sleep_ms(5);
        }
    }
    for (i = 0; i < CLIENTS; i++) {
        if (p.c[i].used) {
            os_sock_shut_send(p.c[i].sock);
            drop(&p.c[i]);
        }
    }
    for (i = 0; i < p.n_lis; i++) {
        os_sock_close(p.lis[i]);
    }
    p.n_lis = 0;
    free(p.c);
    p.c = NULL;
}

int page_send(uint16_t session, uint8_t flags, const uint8_t *data, size_t len)
{
    return p.running ? devui_local_send(&p.l, session, flags, data, len) : DEVUI_LOCAL_ERR_NOT_OPEN;
}

int page_reply(uint16_t session, uint32_t conn, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    return p.running ? devui_local_reply(&p.l, session, conn, id, flags, data, len) : DEVUI_LOCAL_ERR_STALE;
}

bool page_close(uint16_t session, uint16_t why)
{
    return p.running && devui_local_session_close(&p.l, session, why) == DEVUI_OK;
}

size_t page_tabs(void)
{
    return p.running ? devui_local_tabs(&p.l) : 0u;
}

bool page_session(uint16_t session, uint32_t *conn)
{
    return p.running && devui_local_session_open(&p.l, session, conn);
}

bool page_secret(char *out, size_t size)
{
    return p.running && devui_local_secret_text(&p.l, out, size) == DEVUI_OK;
}

bool page_renew(void)
{
    return devui_local_secret_new(&p.l) == DEVUI_OK;
}

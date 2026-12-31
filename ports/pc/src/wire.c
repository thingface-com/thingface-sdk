#include "wire.h"

#include "crypto.h"
#include "devui/devui_conn.h"

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RBUF (WIRE_MSG_MAX + 16u)

struct wire {
    os_mutex_t *mu; /* state, told and refs: the opening's thread and the SDK's */
    wire_state_t state;
    const os_waker_t *told; /* NULL once the SDK's thread left */
    int refs;
    os_waker_t cancel_wk;
    os_flag_t cancel;
    char host[256], device_id[32];
    uint16_t port;
    STACK_OF(X509) *roots;
    int64_t floor, next_floor;
    char why[320];
    bool reached;
    SSL_CTX *ctx;
    SSL *ssl;
    os_sock_t sock;
    uint8_t *rbuf, *msg;
    size_t rlen, mlen;
    bool in_msg, text;
    bool first; /* rbuf has what came with the opening, not looked at yet */
    bool more;  /* the last read found something: there may be another record in the socket */
};

static os_count_t openings;

void wire_settle(uint32_t ms)
{
    uint64_t end = os_mono_ms() + ms;
    while (os_count_add(&openings, 0) > 0 && os_mono_ms() < end) {
        os_sleep_ms(2);
    }
}

/* What was read may have a password, in a message served, refused or never finished: it does not go back to the heap as it was. */
static void wipe_free(uint8_t *p, size_t n)
{
    if (p != NULL) {
        OPENSSL_cleanse(p, n);
    }
    free(p);
}

static void unref(wire_t *w)
{
    int left;
    os_mutex_lock(w->mu);
    left = --w->refs;
    os_mutex_unlock(w->mu);
    if (left > 0) {
        return;
    }
    SSL_free(w->ssl);
    SSL_CTX_free(w->ctx);
    os_sock_close(w->sock);
    sk_X509_pop_free(w->roots, X509_free);
    os_waker_close(&w->cancel_wk);
    os_mutex_free(w->mu);
    wipe_free(w->rbuf, RBUF);
    wipe_free(w->msg, WIRE_MSG_MAX);
    free(w);
}

static void fail(wire_t *w, const char *step)
{
    unsigned long e = ERR_peek_last_error();
    long v = w->ssl != NULL ? SSL_get_verify_result(w->ssl) : X509_V_OK;
    char why[120] = "";
    if (v != X509_V_OK) {
        snprintf(why, sizeof why, ": %s", X509_verify_cert_error_string(v));
    } else if (e != 0) {
        const char *r = ERR_reason_error_string(e);
        snprintf(why, sizeof why, ": %s", r != NULL ? r : "?");
    }
    snprintf(w->why, sizeof w->why, "%s%s", step, why);
    ERR_clear_error();
}

/* --- the certificate ------------------------------------------------------------------------------------------------ */

static int64_t unix_of(const ASN1_TIME *t)
{
    ASN1_TIME *zero = ASN1_TIME_set(NULL, 0);
    int d = 0, s = 0;
    int64_t out = 0;
    if (zero != NULL && ASN1_TIME_diff(&d, &s, zero, t) == 1) {
        out = (int64_t)d * 86400 + s;
    }
    ASN1_TIME_free(zero);
    return out;
}

/* A certificate "of the future" is taken: a computer with no clock battery (a Raspberry Pi) starts with yesterday's time,
 * and would refuse the service until its NTP answered. One that ended is refused, by the later of the clock and the floor
 * (the time the check runs with, below). */
static int on_verify(int ok, X509_STORE_CTX *c)
{
    if (!ok && X509_STORE_CTX_get_error(c) == X509_V_ERR_CERT_NOT_YET_VALID) {
        X509_STORE_CTX_set_error(c, X509_V_OK);
        return 1;
    }
    return ok;
}

static bool tls_setup(wire_t *w)
{
    int64_t now = (int64_t)(os_unix_ms() / 1000u);
    X509_VERIFY_PARAM *p;
    int i;
    w->ctx = SSL_CTX_new(TLS_client_method());
    if (w->ctx == NULL || SSL_CTX_set_min_proto_version(w->ctx, TLS1_2_VERSION) != 1) {
        return false;
    }
#ifdef SSL_OP_CLEANSE_PLAINTEXT /* OpenSSL 3.0: a message may be a password, and the TLS keeps what it opened until the next record */
    SSL_CTX_set_options(w->ctx, SSL_OP_CLEANSE_PLAINTEXT);
#endif
    for (i = 0; i < sk_X509_num(w->roots); i++) { /* only these: never the system's */
        if (X509_STORE_add_cert(SSL_CTX_get_cert_store(w->ctx), sk_X509_value(w->roots, i)) != 1) {
            return false;
        }
    }
    p = SSL_CTX_get0_param(w->ctx);
    X509_VERIFY_PARAM_set_time(p, (time_t)(now > w->floor ? now : w->floor));
    SSL_CTX_set_verify(w->ctx, SSL_VERIFY_PEER, on_verify);
    w->ssl = SSL_new(w->ctx);
    return w->ssl != NULL && SSL_set_fd(w->ssl, (int)w->sock) == 1 && SSL_set_tlsext_host_name(w->ssl, w->host) == 1 &&
           SSL_set1_host(w->ssl, w->host) == 1;
}

/* --- the opening ---------------------------------------------------------------------------------------------------- */

/* Waits for what the SSL call that returned rc wants: false when it failed for good, or the time or the patience ended. */
static bool ssl_wait(wire_t *w, int rc, uint64_t end)
{
    int e = SSL_get_error(w->ssl, rc);
    os_wait_t p[2];
    uint64_t now = os_mono_ms();
    if ((e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) || os_flag_get(&w->cancel)) {
        return false;
    }
    if (now >= end) {
        return false;
    }
    p[0].sock = w->sock;
    p[0].want = e == SSL_ERROR_WANT_READ ? OS_READ : OS_WRITE;
    p[1].sock = w->cancel_wk.rd;
    p[1].want = OS_READ;
    return os_wait(p, 2, (int)(end - now)) >= 0 && os_mono_ms() < end;
}

static bool write_all(wire_t *w, const uint8_t *p, size_t n, uint64_t end)
{
    size_t put = 0;
    while (n > 0) {
        int rc;
        ERR_clear_error(); /* SSL_get_error reads the thread's whole queue: an old error would end the connection */
        rc = SSL_write_ex(w->ssl, p, n, &put);
        if (rc == 1) {
            p += put;
            n -= put;
        } else if (!ssl_wait(w, rc, end)) {
            return false;
        }
    }
    return true;
}

/* The value of a header, whatever its case; NULL when it is not there. *len: its size. */
static const char *header(const char *head, const char *name, size_t *len)
{
    const char *p = strstr(head, "\r\n");
    size_t n = strlen(name), i;
    while (p != NULL && p[2] != '\r') {
        p += 2;
        for (i = 0; i < n && (p[i] | 0x20) == (name[i] | 0x20); i++) {
        }
        if (i == n && p[n] == ':') {
            const char *v = p + n + 1, *e = strstr(v, "\r\n");
            while (*v == ' ') {
                v++;
            }
            *len = e != NULL ? (size_t)(e - v) : 0;
            return v;
        }
        p = strstr(p, "\r\n");
    }
    return NULL;
}

static bool upgrade(wire_t *w, uint64_t end)
{
    static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    uint8_t key[16], sha[20];
    char key64[32], want[32], req[700], both[80], port[8] = "";
    unsigned int sl = 0;
    size_t got = 0, vl = 0;
    const char *v;
    char *stop = NULL, *head = (char *)w->rbuf;
    int n;
    if (!crypto_random(key, sizeof key)) {
        return false;
    }
    EVP_EncodeBlock((unsigned char *)key64, key, (int)sizeof key);
    if (w->port != 443) {
        snprintf(port, sizeof port, ":%u", (unsigned)w->port);
    }
    n = snprintf(req, sizeof req,
                 "GET / HTTP/1.1\r\nHost: %s%s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\n"
                 "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: devui.1\r\nDevui-Device: %s\r\n\r\n",
                 w->host, port, key64, w->device_id);
    if (n <= 0 || (size_t)n >= sizeof req || !write_all(w, (const uint8_t *)req, (size_t)n, end)) {
        return false;
    }
    while (stop == NULL) {
        size_t r = 0;
        int rc;
        ERR_clear_error();
        rc = got < 8191 ? SSL_read_ex(w->ssl, head + got, 8191 - got, &r) : 0;
        if (got >= 8191) {
            return false;
        }
        if (rc != 1) {
            if (!ssl_wait(w, rc, end)) {
                return false;
            }
            continue;
        }
        got += r;
        head[got] = '\0';
        stop = strstr(head, "\r\n\r\n");
    }
    if (strncmp(head, "HTTP/1.1 101", 12) != 0) {
        head[strcspn(head, "\r\n")] = '\0';
        snprintf(w->why, sizeof w->why, "o servidor recusou a conexão: %.80s", head);
        return false;
    }
    snprintf(both, sizeof both, "%s%s", key64, GUID);
    if (EVP_Digest(both, strlen(both), sha, &sl, EVP_sha1(), NULL) != 1) {
        return false;
    }
    EVP_EncodeBlock((unsigned char *)want, sha, 20);
    v = header(head, "sec-websocket-accept", &vl);
    if (v == NULL || vl != strlen(want) || memcmp(v, want, vl) != 0) {
        snprintf(w->why, sizeof w->why, "resposta de WebSocket inválida");
        return false;
    }
    /* what came with the 101 is the first frame's */
    stop += 4;
    w->rlen = got - (size_t)(stop - head);
    w->first = w->rlen > 0;
    memmove(w->rbuf, stop, w->rlen);
    return true;
}

static void opening(void *arg)
{
    wire_t *w = (wire_t *)arg;
    bool ok = false;
    uint64_t end;
    w->sock = os_tcp_connect(w->host, w->port, WIRE_TCP_MS, &w->cancel_wk, &w->cancel);
    if (w->sock == OS_NO_SOCK) {
        snprintf(w->why, sizeof w->why, "sem conexão com %.200s", w->host);
    } else if (!tls_setup(w)) {
        fail(w, "TLS não configurado");
    } else {
        int rc;
        end = os_mono_ms() + WIRE_OPEN_MS;
        ERR_clear_error();
        while ((rc = SSL_connect(w->ssl)) != 1 && ssl_wait(w, rc, end)) {
        }
        if (rc != 1) {
            w->reached = SSL_get_verify_result(w->ssl) != X509_V_OK;
            fail(w, "TLS recusado");
        } else {
            STACK_OF(X509) *chain = SSL_get0_verified_chain(w->ssl);
            w->reached = true;
            w->next_floor = w->floor;
            if (chain != NULL && sk_X509_num(chain) >= 2) {
                w->next_floor = devui_floor_next(w->floor, unix_of(X509_get0_notBefore(sk_X509_value(chain, 0))),
                                                 unix_of(X509_get0_notAfter(sk_X509_value(chain, 1))));
            }
            ok = upgrade(w, end);
            if (!ok && w->why[0] == '\0') {
                fail(w, "o servidor não completou a abertura");
            }
        }
    }
    os_mutex_lock(w->mu);
    w->state = ok ? WIRE_UP : WIRE_FAILED;
    if (w->told != NULL) {
        os_wake(w->told);
    }
    os_mutex_unlock(w->mu);
    unref(w);
    OPENSSL_thread_stop();
    (void)os_count_add(&openings, -1);
}

wire_t *wire_open(const char *host, uint16_t port, const char *device_id, STACK_OF(X509) *roots, int64_t floor,
                  const os_waker_t *told)
{
    wire_t *w = (wire_t *)calloc(1, sizeof *w);
    if (w == NULL) {
        sk_X509_pop_free(roots, X509_free);
        return NULL;
    }
    w->sock = OS_NO_SOCK;
    w->cancel_wk.rd = w->cancel_wk.wr = OS_NO_SOCK;
    w->roots = roots;
    w->refs = 1;
    w->floor = floor;
    w->port = port;
    w->told = told;
    snprintf(w->host, sizeof w->host, "%s", host);
    snprintf(w->device_id, sizeof w->device_id, "%s", device_id);
    w->mu = os_mutex_new();
    w->rbuf = (uint8_t *)malloc(RBUF);
    w->msg = (uint8_t *)malloc(WIRE_MSG_MAX);
    if (w->mu == NULL || w->rbuf == NULL || w->msg == NULL || !os_waker_open(&w->cancel_wk)) {
        if (w->mu == NULL) {
            sk_X509_pop_free(w->roots, X509_free);
            free(w->rbuf);
            free(w->msg);
            free(w);
            return NULL;
        }
        unref(w);
        return NULL;
    }
    w->refs = 2;
    (void)os_count_add(&openings, 1);
    if (!os_thread_detached(opening, w)) {
        (void)os_count_add(&openings, -1);
        w->refs = 1;
        unref(w);
        return NULL;
    }
    return w;
}

wire_state_t wire_state(wire_t *w)
{
    wire_state_t st;
    os_mutex_lock(w->mu);
    st = w->state;
    os_mutex_unlock(w->mu);
    return st;
}

const char *wire_why(const wire_t *w)
{
    return w->why;
}

bool wire_reached(const wire_t *w)
{
    return w->reached;
}

int64_t wire_floor(const wire_t *w)
{
    return w->next_floor;
}

os_sock_t wire_sock(const wire_t *w)
{
    return w->sock;
}

bool wire_ready(const wire_t *w)
{
    return w->first || w->more || SSL_pending(w->ssl) > 0; /* the start of a frame waits for its rest in the socket */
}

/* --- frames --------------------------------------------------------------------------------------------------------- */

/* A client's frame: whole, masked (RFC 6455 §5.3). */
static int frame(wire_t *w, uint8_t op, const uint8_t *p, size_t n, uint32_t ms)
{
    uint8_t *b;
    size_t h = 2, i;
    bool ok;
    if (n > 0xFFFFu || (b = (uint8_t *)malloc(n + 8)) == NULL) {
        return WIRE_ERR;
    }
    b[0] = (uint8_t)(0x80u | op);
    if (n < 126) {
        b[1] = (uint8_t)(0x80u | n);
    } else {
        b[1] = 0x80u | 126u;
        b[2] = (uint8_t)(n >> 8);
        b[3] = (uint8_t)n;
        h = 4;
    }
    if (!crypto_random(b + h, 4)) {
        free(b);
        return WIRE_ERR;
    }
    for (i = 0; i < n; i++) {
        b[h + 4 + i] = (uint8_t)(p[i] ^ b[h + (i & 3u)]);
    }
    {
        uint64_t end = os_mono_ms() + ms;
        ok = write_all(w, b, h + 4 + n, end);
        free(b);
        ERR_clear_error();
        return ok ? WIRE_OK : os_mono_ms() >= end ? WIRE_STALLED : WIRE_ERR;
    }
}

int wire_send(wire_t *w, const uint8_t *data, size_t len)
{
    return frame(w, 0x2, data, len, WIRE_SEND_MS);
}

int wire_ping(wire_t *w)
{
    return frame(w, 0x9, NULL, 0, WIRE_SEND_MS);
}

/* The frames whole in rbuf. WIRE_GONE: closed inside msg, w may not be there any more. */
#define WIRE_GONE 1000
static int take(wire_t *w, bool (*msg)(void *ctx, const uint8_t *data, size_t len), void *ctx, uint16_t *code)
{
    size_t at = 0;
    int rc = WIRE_OK;
    while (rc == WIRE_OK && w->rlen - at >= 2) {
        const uint8_t *f = w->rbuf + at;
        uint8_t op = f[0] & 0x0Fu;
        bool fin = (f[0] & 0x80u) != 0;
        size_t n = f[1] & 0x7Fu, h = 2;
        if ((f[0] & 0x70u) != 0 || (f[1] & 0x80u) != 0 || (op >= 8 && (!fin || n > 125))) {
            *code = 1002; /* no extension was asked for, and a server never masks */
            rc = WIRE_REFUSED;
            break;
        }
        if (n == 127) {
            *code = DEVUI_CODE_TOO_LARGE;
            rc = WIRE_REFUSED;
            break;
        }
        if (n == 126) {
            if (w->rlen - at < 4) {
                break;
            }
            n = (size_t)f[2] << 8 | f[3];
            h = 4;
        }
        if (w->rlen - at < h + n) {
            break;
        }
        f += h;
        at += h + n;
        switch (op) {
        case 0x0:
        case 0x1:
        case 0x2:
            if ((op == 0) != w->in_msg) {
                *code = 1002;
                rc = WIRE_REFUSED;
                break;
            }
            if (op != 0) {
                w->mlen = 0;
                w->text = op == 1;
            }
            if (w->mlen + n > WIRE_MSG_MAX) {
                *code = DEVUI_CODE_TOO_LARGE;
                rc = WIRE_REFUSED;
                break;
            }
            memcpy(w->msg + w->mlen, f, n);
            w->mlen += n;
            w->in_msg = !fin;
            if (fin && w->text) {
                *code = DEVUI_CODE_UNSUPPORTED_DATA;
                rc = WIRE_REFUSED;
            } else if (fin) {
                if (!msg(ctx, w->msg, w->mlen)) {
                    return WIRE_GONE;
                }
                memset(w->msg, 0, w->mlen);
            }
            break;
        case 0x8:
            *code = (uint16_t)(n >= 2 ? (unsigned)f[0] << 8 | f[1] : 1005u);
            rc = WIRE_CLOSED;
            break;
        case 0x9:
            rc = frame(w, 0xA, f, n, WIRE_SEND_MS);
            break;
        case 0xA:
            break;
        default:
            *code = 1002;
            rc = WIRE_REFUSED;
            break;
        }
    }
    memmove(w->rbuf, w->rbuf + at, w->rlen - at);
    w->rlen -= at;
    memset(w->rbuf + w->rlen, 0, RBUF - w->rlen); /* where the messages were, and the copy the memmove left of what comes after */
    return rc;
}

int wire_read(wire_t *w, bool (*msg)(void *ctx, const uint8_t *data, size_t len), void *ctx, uint16_t *code)
{
    size_t got = 0;
    int rc, e;
    if (w->first) { /* what came with the opening */
        w->first = false;
        rc = take(w, msg, ctx, code);
        if (rc != WIRE_OK) {
            return rc == WIRE_GONE ? WIRE_OK : rc;
        }
    }
    ERR_clear_error();
    rc = SSL_read_ex(w->ssl, w->rbuf + w->rlen, RBUF - w->rlen, &got);
    w->more = rc == 1;
    if (rc != 1) {
        e = SSL_get_error(w->ssl, rc);
        ERR_clear_error();
        return e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE ? WIRE_OK : WIRE_ERR;
    }
    w->rlen += got;
    rc = take(w, msg, ctx, code);
    return rc == WIRE_GONE ? WIRE_OK : rc;
}

void wire_close(wire_t *w, uint16_t code, uint32_t linger_ms)
{
    wire_state_t st;
    if (w == NULL) {
        return;
    }
    os_mutex_lock(w->mu);
    st = w->state;
    w->told = NULL;
    os_mutex_unlock(w->mu);
    if (st == WIRE_OPENING) { /* its thread ends by itself and frees it */
        os_flag_set(&w->cancel, true);
        os_wake(&w->cancel_wk);
    } else if (st == WIRE_UP) {
        if (code != 0) {
            uint8_t c[2];
            c[0] = (uint8_t)(code >> 8);
            c[1] = (uint8_t)code;
            if (frame(w, 0x8, c, 2, 2000) == WIRE_OK) {
                uint64_t end = os_mono_ms() + linger_ms, now;
                (void)SSL_shutdown(w->ssl);
                os_sock_shut_send(w->sock);
                while ((now = os_mono_ms()) < end) {
                    os_wait_t p = {0, OS_READ, 0};
                    p.sock = w->sock;
                    if (os_wait(&p, 1, (int)(end - now)) <= 0 || os_sock_drain(w->sock) == 0) {
                        break;
                    }
                }
            }
        }
        ERR_clear_error();
    }
    unref(w);
}

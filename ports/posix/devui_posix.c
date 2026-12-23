#define _POSIX_C_SOURCE 200809L

#include "devui/devui_posix.h"
#include "devui/devui_posix_vault.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#define RBUF 20000u   /* a whole WebSocket frame of 16 KiB plus its header */
#define MSG_MAX 16384u /* the gateway's biggest message (D8) */
#define CONNECT_TIMEOUT_MS 5000
#ifndef OPEN_TIMEOUT_S /* 0 turns the deadline off: the control of F1 T2.16 */
#define OPEN_TIMEOUT_S 15 /* the TLS handshake and the upgrade, under the gateway's opening_timeout_ms (F1 T2.16) */
#endif

struct devui_posix {
    devui_conn_t conn;
    devui_posix_config_t cfg;
    char host[256];
    char address[256];
    char roots[1024];
    SSL_CTX *ctx;
    SSL *ssl;
    int fd;
    bool open;
    bool pending_open;
    bool pending_closed;
    uint16_t close_code;
    uint8_t rbuf[RBUF];
    size_t rlen;
    uint8_t msg[MSG_MAX];
    size_t msg_len;
    EVP_PKEY *key;
    EVP_PKEY *forged; /* forge_key: the key that signs instead */
    uint8_t pub[65];
    uint8_t store_win[4];
    bool has_win;
    char store_base[DEVUI_PAIR_BASE_MAX]; /* PAIR_BASE_URL, in memory as the rest of the storage */
    size_t base_len;
    bool has_base;
    uint8_t store_owner; /* the last owner a HELLO_ACK said (DEVUI_STORE_OWNER_KEY) */
    bool has_owner;
    uint8_t store_gen[4]; /* the generation of the ownership (DEVUI_STORE_OWNER_GEN_KEY, F2 T6.2) */
    bool has_gen;
    uint8_t store_code[16]; /* the pairing code and its end (DEVUI_STORE_PAIR_CODE_KEY, F2 T12.8) */
    bool has_code;
    uint8_t store_rst[DEVUI_RESET_STORE_LEN]; /* the reset the cloud has not confirmed (DEVUI_STORE_RESET_KEY) */
    bool has_rst;
    devui_hal_t hal; /* kept for the factory reset, which starts the connection again with a new key */
    devui_conn_config_t cc;
    devui_conn_events_t ev;
    uint16_t ping_interval_s;
    uint64_t last_ping;
    devui_posix_stats_t stats;
};

/* --- clock, log, storage -------------------------------------------------------------------------------------------- */

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static uint64_t k_now(void *ctx)
{
    (void)ctx;
    return mono_ms();
}

static void l_write(void *ctx, devui_log_level_t level, const char *msg)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    if (level <= DEVUI_LOG_WARN) {
        fprintf(stderr, "[%s] %s\n", d->conn.device_id_b32, msg);
    }
}

/* The core's keys: the server's window (devui.win), the pairing base (devui.pairbase), the owner (devui.owner), its
 * generation (devui.ogen), the pairing code (devui.paircode) and the reset the cloud has not confirmed (devui.rst). */
static int s_load(void *ctx, const char *key, void *buf, size_t *len)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    if (strcmp(key, DEVUI_STORE_RESET_KEY) == 0) {
        if (!d->has_rst || *len < sizeof d->store_rst) {
            return DEVUI_ERR_NOT_FOUND;
        }
        memcpy(buf, d->store_rst, sizeof d->store_rst);
        *len = sizeof d->store_rst;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_PAIR_CODE_KEY) == 0) {
        if (!d->has_code || *len < sizeof d->store_code) {
            return DEVUI_ERR_NOT_FOUND;
        }
        memcpy(buf, d->store_code, sizeof d->store_code);
        *len = sizeof d->store_code;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_GEN_KEY) == 0) {
        if (!d->has_gen || *len < 4) {
            return DEVUI_ERR_NOT_FOUND;
        }
        memcpy(buf, d->store_gen, 4);
        *len = 4;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_KEY) == 0) {
        if (!d->has_owner || *len < 1) {
            return DEVUI_ERR_NOT_FOUND;
        }
        *(uint8_t *)buf = d->store_owner;
        *len = 1;
        return DEVUI_OK;
    }
    if (strcmp(key, "devui.pairbase") == 0) {
        if (!d->has_base || *len < d->base_len) {
            return DEVUI_ERR_NOT_FOUND;
        }
        memcpy(buf, d->store_base, d->base_len);
        *len = d->base_len;
        return DEVUI_OK;
    }
    if (strcmp(key, "devui.win") != 0 || !d->has_win || *len < 4) {
        return DEVUI_ERR_NOT_FOUND;
    }
    memcpy(buf, d->store_win, 4);
    *len = 4;
    return DEVUI_OK;
}

static int s_store(void *ctx, const char *key, const void *buf, size_t len)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    if (strcmp(key, DEVUI_STORE_RESET_KEY) == 0 && len == sizeof d->store_rst) {
        memcpy(d->store_rst, buf, len);
        d->has_rst = true;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_PAIR_CODE_KEY) == 0 && len == sizeof d->store_code) {
        memcpy(d->store_code, buf, len);
        d->has_code = true;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_GEN_KEY) == 0 && len == 4) {
        memcpy(d->store_gen, buf, 4);
        d->has_gen = true;
        return DEVUI_OK;
    }
    if (strcmp(key, DEVUI_STORE_OWNER_KEY) == 0 && len == 1) {
        d->store_owner = *(const uint8_t *)buf;
        d->has_owner = true;
        return DEVUI_OK;
    }
    if (strcmp(key, "devui.pairbase") == 0 && len <= sizeof d->store_base) {
        memcpy(d->store_base, buf, len);
        d->base_len = len;
        d->has_base = true;
        return DEVUI_OK;
    }
    if (strcmp(key, "devui.win") == 0 && len == 4) {
        memcpy(d->store_win, buf, 4);
        d->has_win = true;
        return DEVUI_OK;
    }
    return DEVUI_ERR;
}

/* --- crypto (OpenSSL) ------------------------------------------------------------------------------------------------ */

static int c_random(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    return RAND_bytes(out, (int)n) == 1 ? DEVUI_OK : DEVUI_ERR_NO_ENTROPY;
}

/* The jitter's RNG (decision of 14/10): OpenSSL's, as the guarded one; on the PC there is no guard to miss. */
static int c_random_common(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    return RAND_bytes(out, (int)n) == 1 ? DEVUI_OK : DEVUI_ERR;
}

static int c_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    unsigned int len = 0;
    (void)ctx;
    return EVP_Digest(data, n, out, &len, EVP_sha256(), NULL) == 1 && len == 32 ? DEVUI_OK : DEVUI_ERR;
}

static int c_pubkey(void *ctx, uint8_t out[65])
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    memcpy(out, d->pub, 65);
    return DEVUI_OK;
}

static int c_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    EVP_PKEY_CTX *pc = EVP_PKEY_CTX_new(d->forged != NULL ? d->forged : d->key, NULL);
    uint8_t der[80];
    size_t der_len = sizeof der;
    const unsigned char *p = der;
    ECDSA_SIG *es = NULL;
    const BIGNUM *r, *s;
    int rc = DEVUI_ERR;

    if (pc != NULL && EVP_PKEY_sign_init(pc) == 1 && EVP_PKEY_CTX_set_signature_md(pc, EVP_sha256()) == 1 &&
        EVP_PKEY_sign(pc, der, &der_len, hash, 32) == 1 && (es = d2i_ECDSA_SIG(NULL, &p, (long)der_len)) != NULL) {
        ECDSA_SIG_get0(es, &r, &s);
        if (BN_bn2binpad(r, sig, 32) == 32 && BN_bn2binpad(s, sig + 32, 32) == 32) {
            rc = DEVUI_OK;
        }
    }
    ECDSA_SIG_free(es);
    EVP_PKEY_CTX_free(pc);
    return rc;
}

/* P-256 key from 32 seed bytes (taken as the private scalar), or a random one. */
static EVP_PKEY *make_key(const uint8_t *seed)
{
    EVP_PKEY *key = NULL;
    if (seed == NULL) {
        return EVP_PKEY_Q_keygen(NULL, NULL, "EC", "P-256");
    }
    {
        BIGNUM *priv = BN_bin2bn(seed, 32, NULL);
        EC_GROUP *g = EC_GROUP_new_by_curve_name(NID_X9_62_prime256v1);
        EC_POINT *pt = g != NULL ? EC_POINT_new(g) : NULL;
        uint8_t pub[65];
        EVP_PKEY_CTX *pc = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
        OSSL_PARAM params[4];
        uint8_t privbuf[32];
        if (priv != NULL && pt != NULL && pc != NULL && EC_POINT_mul(g, pt, priv, NULL, NULL, NULL) == 1 &&
            EC_POINT_point2oct(g, pt, POINT_CONVERSION_UNCOMPRESSED, pub, sizeof pub, NULL) == 65 &&
            BN_bn2nativepad(priv, privbuf, 32) == 32) {
            params[0] = OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, (char *)"P-256", 0);
            params[1] = OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, pub, sizeof pub);
            params[2] = OSSL_PARAM_construct_BN(OSSL_PKEY_PARAM_PRIV_KEY, privbuf, sizeof privbuf);
            params[3] = OSSL_PARAM_construct_end();
            if (EVP_PKEY_fromdata_init(pc) != 1 || EVP_PKEY_fromdata(pc, &key, EVP_PKEY_KEYPAIR, params) != 1) {
                key = NULL;
            }
        }
        EVP_PKEY_CTX_free(pc);
        EC_POINT_free(pt);
        EC_GROUP_free(g);
        BN_free(priv);
    }
    return key;
}

/* --- transport: TLS and a minimal WebSocket client -------------------------------------------------------------------- */

/* DEVUI_DEBUG=1 in the environment: say which step of the connection failed, with OpenSSL's reason. */
static void fail_step(const devui_posix_t *d, const char *step)
{
    static int debug = -1;
    if (debug < 0) {
        const char *v = getenv("DEVUI_DEBUG");
        debug = v != NULL && v[0] == '1';
    }
    if (debug) {
        unsigned long e = ERR_peek_last_error();
        char why[256] = "";
        if (e != 0) {
            ERR_error_string_n(e, why, sizeof why);
        }
        fprintf(stderr, "[%s] conexão falhou em %s %s\n", d->conn.device_id_b32, step, why);
    }
    ERR_clear_error();
}

static void drop_socket(devui_posix_t *d)
{
    if (d->ssl != NULL) {
        SSL_shutdown(d->ssl);
        SSL_free(d->ssl);
        d->ssl = NULL;
    }
    if (d->fd >= 0) {
        close(d->fd);
        d->fd = -1;
    }
    d->open = false;
    d->rlen = 0;
    d->msg_len = 0;
}

static int tcp_connect(const char *host, int port)
{
    struct addrinfo hints, *res = NULL, *ai;
    char ps[16];
    int fd = -1;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0) {
        return -1;
    }
    for (ai = res; ai != NULL && fd < 0; ai = ai->ai_next) {
        struct pollfd pfd;
        int err = 0;
        socklen_t el = sizeof err;
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            continue;
        }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) != 0 && errno != EINPROGRESS) {
            close(fd);
            fd = -1;
            continue;
        }
        pfd.fd = fd;
        pfd.events = POLLOUT;
        if (poll(&pfd, 1, CONNECT_TIMEOUT_MS) != 1 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) {
            close(fd);
            fd = -1;
            continue;
        }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK); /* blocking during TLS and the upgrade */
        {
            int one = 1; /* small frames go out at once, as on the device (scope §6.4) */
            (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        }
    }
    freeaddrinfo(res);
    return fd;
}

static int ssl_write_all(devui_posix_t *d, const uint8_t *p, size_t n)
{
    while (n > 0) {
        int w = SSL_write(d->ssl, p, (int)n);
        if (w <= 0) {
            int e = SSL_get_error(d->ssl, w);
            if (e == SSL_ERROR_WANT_WRITE || e == SSL_ERROR_WANT_READ) {
                struct pollfd pfd;
                pfd.fd = d->fd;
                pfd.events = (short)(e == SSL_ERROR_WANT_WRITE ? POLLOUT : POLLIN);
                (void)poll(&pfd, 1, 100);
                continue;
            }
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

/* A client frame: FIN, the opcode, masked (RFC 6455 §5.3). */
static int ws_send(devui_posix_t *d, uint8_t opcode, const uint8_t *p, size_t n)
{
    uint8_t hdr[14];
    uint8_t *buf;
    size_t hl = 2, i;
    int rc;
    hdr[0] = (uint8_t)(0x80u | opcode);
    if (n < 126) {
        hdr[1] = (uint8_t)(0x80u | n);
    } else if (n < 65536) {
        hdr[1] = 0x80u | 126u;
        hdr[2] = (uint8_t)(n >> 8);
        hdr[3] = (uint8_t)(n & 0xFFu);
        hl = 4;
    } else {
        return -1;
    }
    if (RAND_bytes(hdr + hl, 4) != 1) {
        return -1;
    }
    buf = (uint8_t *)malloc(hl + 4 + n);
    if (buf == NULL) {
        return -1;
    }
    memcpy(buf, hdr, hl + 4);
    for (i = 0; i < n; i++) {
        buf[hl + 4 + i] = (uint8_t)(p[i] ^ hdr[hl + (i & 3u)]);
    }
    rc = ssl_write_all(d, buf, hl + 4 + n);
    free(buf);
    return rc;
}

static int t_connect(void *ctx, const char *host, const char *device_id)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    uint8_t key[16];
    char key64[32], req[1024], resp[4096];
    size_t got = 0;
    char *end = NULL;
    int n;

    drop_socket(d);
    d->stats.connects++;
    d->fd = tcp_connect(d->address, d->cfg.port);
    if (d->fd < 0) {
        fail_step(d, "tcp");
        return DEVUI_ERR;
    }
    {
        /* the socket is blocking during TLS and the upgrade: a deadline, so a server that stalls there never holds
         * this device (F1 T2.16) */
        struct timeval tv = {OPEN_TIMEOUT_S, 0};
        (void)setsockopt(d->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        (void)setsockopt(d->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    }
    d->ssl = SSL_new(d->ctx);
    if (d->ssl == NULL || SSL_set_fd(d->ssl, d->fd) != 1 || SSL_set_tlsext_host_name(d->ssl, host) != 1 ||
        SSL_set1_host(d->ssl, host) != 1 || SSL_connect(d->ssl) != 1) {
        fail_step(d, "tls");
        drop_socket(d);
        return DEVUI_ERR; /* verification failures land here: never retried without it (scope §6.4) */
    }
    if (RAND_bytes(key, sizeof key) != 1) {
        drop_socket(d);
        return DEVUI_ERR;
    }
    EVP_EncodeBlock((unsigned char *)key64, key, (int)sizeof key);
    snprintf(req, sizeof req,
             "GET / HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
             "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: devui.1\r\n"
             "Devui-Device: %s\r\n\r\n",
             host, d->cfg.port, key64, device_id);
    if (ssl_write_all(d, (const uint8_t *)req, strlen(req)) != 0) {
        drop_socket(d);
        return DEVUI_ERR;
    }
    while (end == NULL) {
        if (got + 1 >= sizeof resp) {
            drop_socket(d);
            return DEVUI_ERR;
        }
        n = SSL_read(d->ssl, resp + got, (int)(sizeof resp - 1 - got));
        if (n <= 0) {
            drop_socket(d);
            return DEVUI_ERR;
        }
        got += (size_t)n;
        resp[got] = '\0';
        end = strstr(resp, "\r\n\r\n");
    }
    if (strncmp(resp, "HTTP/1.1 101", 12) != 0) {
        fail_step(d, resp);
        drop_socket(d);
        return DEVUI_ERR;
    }
    /* Bytes after the head belong to the first frame (the CHALLENGE, if it came in the same record): keep them. The
     * IDF 5.3 and 5.4 client loses them (scope §6.6); this one must not. */
    end += 4;
    d->rlen = got - (size_t)(end - resp);
    memcpy(d->rbuf, end, d->rlen);
    fcntl(d->fd, F_SETFL, fcntl(d->fd, F_GETFL) | O_NONBLOCK);
    {
        struct timeval none = {0, 0};
        (void)setsockopt(d->fd, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof none);
        (void)setsockopt(d->fd, SOL_SOCKET, SO_SNDTIMEO, &none, sizeof none);
    }
    d->open = true;
    d->pending_open = true;
    d->last_ping = mono_ms();
    return DEVUI_OK;
}

static int t_send(void *ctx, const uint8_t *frame, size_t len)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    if (!d->open) {
        return DEVUI_ERR;
    }
    if (ws_send(d, 0x2, frame, len) != 0) {
        return DEVUI_ERR;
    }
    if (len >= DEVUI_HDR_SIZE && frame[0] == DEVUI_T_BUNDLE_CHUNK) {
        d->stats.bundle_out += (uint32_t)(len - DEVUI_HDR_SIZE); /* what a resumed upload sent (F2 T3.2) */
    }
    return DEVUI_OK;
}

/* The close right after an UNPAIR (the core's unpair_sent): close() with bytes the program did not read sends a RST,
 * which drops what the cloud's end has not read yet, the UNPAIR with it. So the end of our side first, and what comes is
 * read and thrown away until the cloud closes its own, UNPAIR_CLOSE_MS at most. */
#define UNPAIR_CLOSE_MS 2000u
static void drain_unpair(devui_posix_t *d)
{
    uint64_t until = mono_ms() + UNPAIR_CLOSE_MS, now;
    uint8_t b[256];
    SSL_shutdown(d->ssl);
    (void)shutdown(d->fd, SHUT_WR);
    while ((now = mono_ms()) < until) {
        struct pollfd p = {d->fd, POLLIN, 0};
        if (poll(&p, 1, (int)(until - now)) <= 0 || recv(d->fd, b, sizeof b, 0) <= 0) {
            break;
        }
    }
}

static void t_close(void *ctx, uint16_t code)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    char why[48];
    snprintf(why, sizeof why, "close pedido pelo núcleo (%u)", (unsigned)code);
    fail_step(d, why);
    if (d->open) {
        uint8_t c[2];
        c[0] = (uint8_t)(code >> 8);
        c[1] = (uint8_t)(code & 0xFFu);
        (void)ws_send(d, 0x8, c, 2);
        if (d->conn.unpair_sent) {
            drain_unpair(d);
        }
    }
    drop_socket(d);
    d->pending_closed = true;
    d->close_code = code;
}

/* A frame this port cannot take: the connection ends at once and the core hears of it, never a socket left open
 * that nobody reads (F1 T2.16). */
static bool ws_fail(devui_posix_t *d, uint16_t code)
{
    char why[48];
    snprintf(why, sizeof why, "quadro recusado (%u)", (unsigned)code);
    fail_step(d, why);
    if (d->open) {
        uint8_t c[2] = {(uint8_t)(code >> 8), (uint8_t)(code & 0xFFu)};
        (void)ws_send(d, 0x8, c, 2);
    }
    drop_socket(d);
    d->pending_closed = true;
    d->close_code = code;
    return false;
}

/* Parses the frames in rbuf. Returns false when the connection ended. */
static bool ws_process(devui_posix_t *d)
{
    while (d->rlen >= 2) {
        uint8_t b0 = d->rbuf[0], b1 = d->rbuf[1], op = (uint8_t)(b0 & 0x0Fu);
        bool fin = (b0 & 0x80u) != 0, masked = (b1 & 0x80u) != 0;
        size_t len = b1 & 0x7Fu, hl = 2, i;
        uint8_t *p;
        if (len == 126) {
            if (d->rlen < 4) {
                return true;
            }
            len = ((size_t)d->rbuf[2] << 8) | d->rbuf[3];
            hl = 4;
        } else if (len == 127) {
            return ws_fail(d, DEVUI_CODE_TOO_LARGE); /* bigger than the gateway's 16 KiB: never sent */
        }
        if (masked) {
            hl += 4;
        }
        if (len > MSG_MAX) {
            return ws_fail(d, DEVUI_CODE_TOO_LARGE);
        }
        if (d->rlen < hl + len) {
            return true;
        }
        p = d->rbuf + hl;
        if (masked) {
            for (i = 0; i < len; i++) {
                p[i] ^= d->rbuf[hl - 4 + (i & 3u)];
            }
        }
        switch (op) {
        case 0x0: /* continuation */
        case 0x2: /* binary */
            if (d->msg_len + len > MSG_MAX) {
                return ws_fail(d, DEVUI_CODE_TOO_LARGE);
            }
            memcpy(d->msg + d->msg_len, p, len);
            d->msg_len += len;
            if (fin) {
                size_t ml = d->msg_len;
                d->msg_len = 0;
                devui_conn_on_message(&d->conn, d->msg, ml);
                if (!d->open) {
                    return false;
                }
            }
            break;
        case 0x8: /* close */
            d->close_code = (uint16_t)(len >= 2 ? ((unsigned)p[0] << 8) | p[1] : 1005u); /* 1005: no code */
            drop_socket(d);
            d->pending_closed = true;
            return false;
        case 0x9: /* ping */
            (void)ws_send(d, 0xA, p, len);
            break;
        default: /* pong, text: nothing for the device */
            break;
        }
        memmove(d->rbuf, d->rbuf + hl + len, d->rlen - hl - len);
        d->rlen -= hl + len;
    }
    return true;
}

static void on_readable(devui_posix_t *d)
{
    for (;;) {
        int n;
        if (!d->open || d->rlen >= RBUF) {
            return;
        }
        n = SSL_read(d->ssl, d->rbuf + d->rlen, (int)(RBUF - d->rlen));
        if (n > 0) {
            d->rlen += (size_t)n;
            if (!ws_process(d)) {
                return;
            }
            continue;
        }
        {
            int e = SSL_get_error(d->ssl, n);
            char why[48];
            if (e == SSL_ERROR_WANT_READ) {
                return;
            }
            snprintf(why, sizeof why, "leitura TLS (erro %d)", e);
            fail_step(d, why);
        }
        drop_socket(d); /* the peer went away without a close frame: 1006, never on the wire */
        d->pending_closed = true;
        d->close_code = 0;
        return;
    }
}

/* --- events of the connection ----------------------------------------------------------------------------------------- */

static void e_state(void *ctx, devui_conn_state_t st)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    if (st == DEVUI_CONN_READY) {
        d->stats.ready++;
    }
}

static void e_params(void *ctx, const devui_params_t *p)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    d->ping_interval_s = p->ping_interval_s;
}

static void e_data(void *ctx, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    d->stats.data_in++;
    if (!d->cfg.echo) {
        return;
    }
    if ((flags & DEVUI_F_REQUEST) != 0) {
        if (devui_conn_reply(&d->conn, d->conn.conn_seq, session, id, (uint8_t)(flags & DEVUI_F_TEXT), data, len) ==
            DEVUI_OK) {
            d->stats.data_out++;
        }
    } else if (devui_conn_send(&d->conn, session, (uint8_t)(flags & DEVUI_F_TEXT), data, len) == DEVUI_OK) {
        d->stats.data_out++;
    }
}

static void e_pair(void *ctx, const devui_pair_event_t *e)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    if (d->cfg.on_pair != NULL) {
        d->cfg.on_pair(d, e);
    }
}

static void e_owner_changed(void *ctx, uint32_t owner_gen)
{
    devui_posix_t *d = (devui_posix_t *)ctx;
    if (d->cfg.on_owner_changed != NULL) {
        d->cfg.on_owner_changed(d, owner_gen);
    }
}

/* The public key of d->key into d->pub. */
static bool read_pub(devui_posix_t *d)
{
    size_t pl = sizeof d->pub;
    return EVP_PKEY_get_octet_string_param(d->key, OSSL_PKEY_PARAM_ENCODED_PUBLIC_KEY, d->pub, sizeof d->pub, &pl) ==
               1 &&
           pl == 65;
}

/* --- public ------------------------------------------------------------------------------------------------------------- */

devui_posix_t *devui_posix_new(const devui_posix_config_t *cfg, const uint8_t *seed_key,
                               const devui_conn_config_t *conn_cfg)
{
    devui_posix_t *d = (devui_posix_t *)calloc(1, sizeof *d);
    if (d == NULL) {
        return NULL;
    }
    d->fd = -1;
    d->cfg = *cfg;
    snprintf(d->host, sizeof d->host, "%s", cfg->host);
    snprintf(d->address, sizeof d->address, "%s", cfg->address != NULL ? cfg->address : cfg->host);
    snprintf(d->roots, sizeof d->roots, "%s", cfg->roots_pem);
    d->cfg.host = d->host;
    d->cfg.address = d->address;
    d->cfg.roots_pem = d->roots;
    d->ping_interval_s = 30;
    d->key = make_key(seed_key);
    if (cfg->forge_key) {
        d->forged = make_key(NULL);
    }
    if (d->key == NULL || !read_pub(d)) {
        devui_posix_free(d);
        return NULL;
    }
    d->ctx = SSL_CTX_new(TLS_client_method());
    if (d->ctx == NULL || SSL_CTX_set_min_proto_version(d->ctx, TLS1_2_VERSION) != 1 ||
        SSL_CTX_load_verify_locations(d->ctx, d->roots, NULL) != 1) {
        devui_posix_free(d);
        return NULL;
    }
    SSL_CTX_set_verify(d->ctx, SSL_VERIFY_PEER, NULL); /* always verified (scope §6.4) */

    d->hal.transport.connect = t_connect;
    d->hal.transport.send = t_send;
    d->hal.transport.close = t_close;
    d->hal.transport.ctx = d;
    d->hal.storage.load = s_load;
    d->hal.storage.store = s_store;
    d->hal.storage.ctx = d;
    d->hal.crypto.random = c_random;
    d->hal.crypto.random_common = c_random_common;
    d->hal.crypto.sha256 = c_sha256;
    d->hal.crypto.public_key = c_pubkey;
    d->hal.crypto.sign = c_sign;
    d->hal.crypto.ctx = d;
    d->hal.crypto.x25519 = devui_posix_x25519; /* the vault mode (F3 T8.2, P79) */
    d->hal.crypto.aead = devui_posix_aead;
    d->hal.clock.now_ms = k_now;
    d->hal.log.write = l_write;
    d->hal.log.ctx = d;
    d->ev.state = e_state;
    d->ev.params = e_params;
    d->ev.data = e_data;
    d->ev.pair = e_pair;
    d->ev.owner_changed = e_owner_changed;
    d->ev.ctx = d;
    d->cc = *conn_cfg;
    d->cc.host = d->host;
    /* the key in a plain file (F3 T5.5, §13c.10): the scheme NVS and no signal, whatever the caller said */
    d->cc.key_scheme = DEVUI_KEY_STORE_NVS;
    d->cc.key_signals = 0;
    if (devui_conn_init(&d->conn, &d->hal, &d->cc, &d->ev) != DEVUI_OK) {
        devui_posix_free(d);
        return NULL;
    }
    return d;
}

void devui_posix_free(devui_posix_t *d)
{
    if (d == NULL) {
        return;
    }
    drop_socket(d);
    devui_conn_deinit(&d->conn);
    SSL_CTX_free(d->ctx);
    EVP_PKEY_free(d->key);
    EVP_PKEY_free(d->forged);
    free(d);
}

devui_conn_t *devui_posix_conn(devui_posix_t *d)
{
    return &d->conn;
}

int devui_posix_factory_reset(devui_posix_t *d, bool *sent)
{
    devui_reset_t kind = devui_reset_begin(&d->hal.storage, d->conn.owner_unknown ? DEVUI_RESET_UNKNOWN : 0u);
    *sent = devui_conn_unpair(&d->conn) == DEVUI_OK; /* the close with 1000 went with it, synchronously (t_close) */
    if (kind == DEVUI_RESET_NEW_KEY) { /* else the same device, with the same id (spec §6.4) */
        EVP_PKEY *key = make_key(NULL);
        if (key == NULL) {
            return DEVUI_ERR;
        }
        EVP_PKEY_free(d->key);
        d->key = key;
        if (!read_pub(d)) {
            return DEVUI_ERR;
        }
    }
    d->has_win = false; /* everything but a clock floor, which the POSIX port does not keep (decision of 14/10) */
    d->has_base = false;
    d->base_len = 0;
    d->has_owner = false;
    d->has_gen = false;
    d->has_code = false;
    (void)devui_reset_end(&d->hal.storage); /* in the memory: it never fails */
    d->pending_closed = false;
    d->cc.conn_seq_base = d->conn.conn_seq; /* a request of before the reset never matches a connection after it */
    devui_conn_deinit(&d->conn);
    return devui_conn_init(&d->conn, &d->hal, &d->cc, &d->ev);
}

const char *devui_posix_device_id(devui_posix_t *d)
{
    return d->conn.device_id_b32;
}

devui_posix_stats_t devui_posix_stats(const devui_posix_t *d)
{
    return d->stats;
}

void devui_posix_poll(devui_posix_t **devs, size_t n, int wait_ms)
{
    struct pollfd *pfd = (struct pollfd *)calloc(n > 0 ? n : 1, sizeof *pfd);
    size_t i;
    uint64_t now;
    if (pfd == NULL) {
        return;
    }
    for (i = 0; i < n; i++) {
        pfd[i].fd = devs[i]->open ? devs[i]->fd : -1;
        pfd[i].events = POLLIN;
    }
    (void)poll(pfd, (nfds_t)n, wait_ms);
    now = mono_ms();
    for (i = 0; i < n; i++) {
        devui_posix_t *d = devs[i];
        if (d->open && ((pfd[i].revents & (POLLIN | POLLERR | POLLHUP)) != 0 || SSL_pending(d->ssl) > 0)) {
            on_readable(d);
        }
        if (d->pending_closed) {
            d->pending_closed = false;
            devui_conn_on_closed(&d->conn, d->close_code);
        }
        devui_conn_tick(&d->conn);
        /* The tick may have just connected: the core learns it is open before any frame of this socket is read,
         * or the CHALLENGE would reach it still CONNECTING and be dropped. */
        if (d->pending_open) {
            d->pending_open = false;
            devui_conn_on_open(&d->conn);
            if (d->rlen > 0) {
                (void)ws_process(d); /* frames that arrived with the 101 */
            }
        }
        /* the clock is read again: the tick may have connected after `now`, and now - last_ping would wrap */
        now = mono_ms();
        if (d->open && d->ping_interval_s > 0 && now >= d->last_ping &&
            now - d->last_ping >= (uint64_t)d->ping_interval_s * 1000u) {
            d->last_ping = now;
            (void)ws_send(d, 0x9, NULL, 0); /* keepalive (spec §10) */
        }
    }
    free(pfd);
}

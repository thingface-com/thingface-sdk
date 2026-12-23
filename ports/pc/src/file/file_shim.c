#include "file_shim.h"

#include "../crypto.h"
#include "../os.h"

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void devui_pc_log(int level, const char *msg); /* devui.c */

void devui_pc_file_log(int level, const char *tag, const char *fmt, ...)
{
    char b[400];
    int n = snprintf(b, sizeof b, "%s: ", tag);
    va_list a;
    va_start(a, fmt);
    vsnprintf(b + n, sizeof b - (size_t)n, fmt, a);
    va_end(a);
    devui_pc_log(level, b);
}

/* --- waits ---------------------------------------------------------------------------------------------------------- */

struct file_sem {
    os_mutex_t *m;
    os_cond_t *c;
    bool free;
};

static SemaphoreHandle_t sem_new(bool is_free)
{
    SemaphoreHandle_t s = (SemaphoreHandle_t)calloc(1, sizeof *s);
    if (s != NULL) {
        s->m = os_mutex_new();
        s->c = os_cond_new();
        s->free = is_free;
        if (s->m == NULL || s->c == NULL) {
            vSemaphoreDelete(s);
            s = NULL;
        }
    }
    return s;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return sem_new(true);
}

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    return sem_new(false);
}

void vSemaphoreDelete(SemaphoreHandle_t s)
{
    os_cond_free(s->c);
    os_mutex_free(s->m);
    free(s);
}

int xSemaphoreTake(SemaphoreHandle_t s, uint32_t ticks)
{
    uint64_t end = os_mono_ms() + ticks;
    int got;
    os_mutex_lock(s->m);
    while (!s->free) {
        uint64_t now = os_mono_ms();
        if (ticks != portMAX_DELAY && now >= end) {
            break;
        }
        (void)os_cond_wait_ms(s->c, s->m, ticks == portMAX_DELAY ? 1000u : (uint32_t)(end - now));
    }
    got = s->free ? pdTRUE : 0;
    s->free = false;
    os_mutex_unlock(s->m);
    return got;
}

int xSemaphoreGive(SemaphoreHandle_t s)
{
    os_mutex_lock(s->m);
    s->free = true;
    os_cond_broadcast(s->c);
    os_mutex_unlock(s->m);
    return pdTRUE;
}

/* A few instructions, once or twice in the life of the program. */
void taskENTER_CRITICAL(portMUX_TYPE *m)
{
    while (os_count_add((os_count_t *)m, 1) != 1) {
        (void)os_count_add((os_count_t *)m, -1);
        os_sleep_ms(1);
    }
}

void taskEXIT_CRITICAL(portMUX_TYPE *m)
{
    (void)os_count_add((os_count_t *)m, -1);
}

uint32_t xTaskGetTickCount(void)
{
    return (uint32_t)os_mono_ms();
}

void vTaskDelay(uint32_t ticks)
{
    os_sleep_ms(ticks);
}

/* --- the hash ------------------------------------------------------------------------------------------------------- */

void mbedtls_sha256_init(mbedtls_sha256_context *c)
{
    c->md = EVP_MD_CTX_new();
}

void mbedtls_sha256_free(mbedtls_sha256_context *c)
{
    EVP_MD_CTX_free((EVP_MD_CTX *)c->md);
    c->md = NULL;
}

void mbedtls_sha256_clone(mbedtls_sha256_context *dst, const mbedtls_sha256_context *src)
{
    (void)EVP_MD_CTX_copy_ex((EVP_MD_CTX *)dst->md, (const EVP_MD_CTX *)src->md);
}

int mbedtls_sha256_starts(mbedtls_sha256_context *c, int is224)
{
    (void)is224;
    return EVP_DigestInit_ex((EVP_MD_CTX *)c->md, EVP_sha256(), NULL) == 1 ? 0 : -1;
}

int mbedtls_sha256_update(mbedtls_sha256_context *c, const unsigned char *p, size_t n)
{
    return EVP_DigestUpdate((EVP_MD_CTX *)c->md, p, n) == 1 ? 0 : -1;
}

int mbedtls_sha256_finish(mbedtls_sha256_context *c, unsigned char out[32])
{
    unsigned int n = 0;
    return EVP_DigestFinal_ex((EVP_MD_CTX *)c->md, out, &n) == 1 && n == 32u ? 0 : -1;
}

/* --- one HTTPS request ---------------------------------------------------------------------------------------------- */

struct file_http {
    char host[256];
    uint16_t port;
    char *path;
    char type[100];
    uint32_t ms;
    SSL_CTX *ctx;
    SSL *ssl;
    BIO_METHOD *bio;
    os_sock_t sock;
    os_waker_t wk;
    int status;
};

esp_err_t esp_crt_bundle_attach(void *conf)
{
    (void)conf;
    return ESP_OK;
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *k)
{
    esp_http_client_handle_t c = (esp_http_client_handle_t)calloc(1, sizeof *c);
    const char *h = k->url + 8, *p; /* "https://", which the caller checked */
    size_t n;
    unsigned port = 443;
    if (c == NULL) {
        return NULL;
    }
    c->sock = OS_NO_SOCK;
    c->wk.rd = c->wk.wr = OS_NO_SOCK;
    c->ms = (uint32_t)k->timeout_ms;
    n = strcspn(h, "/?#");
    p = h + n;
    if (n == 0 || n >= sizeof c->host || *p != '/' || memchr(h, '@', n) != NULL ||
        (c->path = (char *)malloc(strlen(p) + 1)) == NULL || !os_waker_open(&c->wk)) {
        (void)esp_http_client_cleanup(c);
        return NULL;
    }
    memcpy(c->path, p, strlen(p) + 1);
    c->path[strcspn(c->path, "# \r\n")] = '\0';
    memcpy(c->host, h, n);
    if (strchr(c->host, ':') != NULL) {
        port = (unsigned)strtoul(strchr(c->host, ':') + 1, NULL, 10);
        if (port == 0 || port > 65535u) {
            (void)esp_http_client_cleanup(c);
            return NULL;
        }
        *strchr(c->host, ':') = '\0';
    }
    c->port = (uint16_t)port;
    return c;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *key, const char *value)
{
    snprintf(c->type, sizeof c->type, "%s: %s\r\n", key, value); /* the caller sets one */
    return ESP_OK;
}

/* Each wait is new time: the deadline is for no byte moving. */
static bool turn(esp_http_client_handle_t c, int rc)
{
    int e = SSL_get_error(c->ssl, rc);
    os_wait_t w;
    if (e != SSL_ERROR_WANT_READ && e != SSL_ERROR_WANT_WRITE) {
        return false;
    }
    w.sock = c->sock;
    w.want = e == SSL_ERROR_WANT_READ ? OS_READ : OS_WRITE;
    w.got = 0;
    return os_wait(&w, 1, (int)c->ms) > 0;
}

static void failed(esp_http_client_handle_t c, const char *step)
{
    long v = c->ssl != NULL ? SSL_get_verify_result(c->ssl) : X509_V_OK;
    unsigned long e = ERR_peek_last_error();
    const char *r = v != X509_V_OK ? X509_verify_cert_error_string(v) : e != 0 ? ERR_reason_error_string(e) : NULL;
    devui_pc_file_log(DEVUI_LOG_LEVEL_WARN, "devui_file", "%s: %s%s%s", c->host, step, r != NULL ? ": " : "",
                      r != NULL ? r : "");
    ERR_clear_error();
}

/* The socket under TLS by os_sock_send, which never raises SIGPIPE: this runs in the program's own thread, and the BIO of
 * OpenSSL writes with write(), which would end a program whose storage closed half way. */
static int bio_write(BIO *b, const char *p, int n)
{
    int rc = os_sock_send(((esp_http_client_handle_t)BIO_get_data(b))->sock, p, (size_t)n);
    BIO_clear_retry_flags(b);
    if (rc < 0) {
        BIO_set_retry_write(b);
    }
    return rc;
}

static int bio_read(BIO *b, char *p, int n)
{
    int rc = os_sock_recv(((esp_http_client_handle_t)BIO_get_data(b))->sock, p, (size_t)n);
    BIO_clear_retry_flags(b);
    if (rc < 0) {
        BIO_set_retry_read(b);
    }
    return rc;
}

static long bio_ctrl(BIO *b, int cmd, long num, void *ptr)
{
    (void)b;
    (void)num;
    (void)ptr;
    return cmd == BIO_CTRL_FLUSH ? 1 : 0;
}

static bool on_socket(esp_http_client_handle_t c)
{
    BIO *b;
    c->bio = BIO_meth_new(BIO_get_new_index() | BIO_TYPE_SOURCE_SINK, "devui socket");
    if (c->bio == NULL || BIO_meth_set_write(c->bio, bio_write) != 1 || BIO_meth_set_read(c->bio, bio_read) != 1 ||
        BIO_meth_set_ctrl(c->bio, bio_ctrl) != 1 || (b = BIO_new(c->bio)) == NULL) {
        return false;
    }
    BIO_set_data(b, c);
    BIO_set_init(b, 1);
    SSL_set_bio(c->ssl, b, b);
    return true;
}

esp_err_t esp_http_client_open(esp_http_client_handle_t c, int len)
{
    static const os_flag_t never = {0};
    char *req;
    size_t n;
    int rc, w;
    c->sock = os_tcp_connect(c->host, c->port, c->ms, &c->wk, &never);
    if (c->sock == OS_NO_SOCK) {
        failed(c, "sem conexão");
        return ESP_FAIL;
    }
    c->ctx = SSL_CTX_new(TLS_client_method());
    if (c->ctx == NULL || SSL_CTX_set_min_proto_version(c->ctx, TLS1_2_VERSION) != 1 || !os_system_roots(c->ctx)) {
        failed(c, "sem as raízes de confiança do sistema (no Debian, o pacote ca-certificates)");
        return ESP_FAIL;
    }
    SSL_CTX_set_verify(c->ctx, SSL_VERIFY_PEER, NULL);
    c->ssl = SSL_new(c->ctx);
    if (c->ssl == NULL || !on_socket(c) || SSL_set_tlsext_host_name(c->ssl, c->host) != 1 ||
        SSL_set1_host(c->ssl, c->host) != 1) {
        failed(c, "TLS");
        return ESP_FAIL;
    }
    ERR_clear_error();
    while ((rc = SSL_connect(c->ssl)) != 1) {
        if (!turn(c, rc)) {
            failed(c, "TLS recusado");
            return ESP_FAIL;
        }
    }
    n = strlen(c->path) + strlen(c->host) + sizeof c->type + 120u;
    req = (char *)malloc(n);
    if (req == NULL) {
        return ESP_FAIL;
    }
    if (c->port == 443) {
        rc = snprintf(req, n, "PUT %s HTTP/1.1\r\nHost: %s\r\n%sContent-Length: %d\r\nConnection: close\r\n\r\n", c->path,
                      c->host, c->type, len);
    } else {
        rc = snprintf(req, n, "PUT %s HTTP/1.1\r\nHost: %s:%u\r\n%sContent-Length: %d\r\nConnection: close\r\n\r\n", c->path,
                      c->host, (unsigned)c->port, c->type, len);
    }
    w = esp_http_client_write(c, req, rc);
    free(req);
    return w == rc ? ESP_OK : ESP_FAIL;
}

int esp_http_client_write(esp_http_client_handle_t c, const char *b, int len)
{
    int at = 0;
    while (at < len) {
        int rc = SSL_write(c->ssl, b + at, len - at);
        if (rc > 0) {
            at += rc;
        } else if (!turn(c, rc)) {
            failed(c, "o envio parou");
            return -1;
        }
    }
    return at;
}

int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c)
{
    char h[64];
    int at = 0, status = 0;
    while (at < (int)sizeof h - 1) {
        int rc = SSL_read(c->ssl, h + at, (int)sizeof h - 1 - at);
        if (rc > 0) {
            at += rc;
            h[at] = '\0';
            if (strstr(h, "\r\n") != NULL) {
                break;
            }
        } else if (!turn(c, rc)) {
            break;
        }
    }
    h[at] = '\0';
    ERR_clear_error();
    if (strncmp(h, "HTTP/1.", 7) == 0 && at > 12 && h[8] == ' ') {
        status = (int)strtol(h + 9, NULL, 10);
    }
    if (status < 100 || status > 599) {
        failed(c, "sem resposta");
        return -1;
    }
    c->status = status;
    return 0;
}

int esp_http_client_get_status_code(esp_http_client_handle_t c)
{
    return c->status;
}

esp_err_t esp_http_client_close(esp_http_client_handle_t c)
{
    (void)c;
    return ESP_OK;
}

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c)
{
    SSL_free(c->ssl);
    SSL_CTX_free(c->ctx);
    BIO_meth_free(c->bio);
    os_sock_close(c->sock);
    os_waker_close(&c->wk);
    free(c->path);
    free(c);
    ERR_clear_error();
    return ESP_OK;
}

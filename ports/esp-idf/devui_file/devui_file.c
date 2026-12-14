/* devui_file on ESP-IDF: see include/devui_file.h. The requests are the `file_*` operations of spec §13n.1, sent with
 * the SDK's public devui_db_request (the cloud ignores the `table` and the `scope` it writes); each part is one HTTP
 * PUT to the address the cloud signed, with esp_http_client and the IDF's bundle of CAs. Nothing here touches the
 * core nor the connection: the upload lives in the task that called devui_file_send. */
#include "devui_file.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui.h"
#include "devui_file_parse.h"
#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/sha256.h"
#include "sdkconfig.h"

#ifndef CONFIG_DEVUI_FILE_BUF
#define CONFIG_DEVUI_FILE_BUF 4096
#endif

static const char *TAG = "devui_file";

/* the cloud's answer to one request: an address of the storage is the longest (under 1 KB, spec §13n.1) */
#define ANSWER_MAX 1792u
#define URL_MAX 1536u
/* the request's JSON: the name escaped (each byte at most two) and the type */
#define QUERY_MAX (2u * DEVUI_FILE_NAME_MAX + 160u)
/* how long the answer of one request is waited for: the SDK says DEVUI_DB_UNAVAILABLE itself at 10 s */
#define ANSWER_WAIT_MS 15000u
/* the pause between two tries of a step that failed: 1 s, doubling to this */
#define BACKOFF_MAX_MS 15000u
#define DEFAULT_PATIENCE_S 120u
/* the storage's deadline: this long with no byte moving ends the PUT (the part goes again) */
#define HTTP_TIMEOUT_MS 30000

/* One request in flight: the callback, in the SDK's task, copies the answer here when it is still this one's. */
static struct {
    SemaphoreHandle_t busy; /* one devui_file_send at a time */
    SemaphoreHandle_t mx;   /* guards what the callback writes */
    SemaphoreHandle_t done; /* given by the callback */
    uint32_t gen;           /* the request the caller waits for; the callback of an older one is dropped */
    uint8_t status;
    uint32_t retry_ms;
    char *answer; /* ANSWER_MAX bytes of the running upload; NULL between uploads */
    size_t len;
    bool overflow;
} s;

static portMUX_TYPE s_init = portMUX_INITIALIZER_UNLOCKED;

static bool init(void)
{
    SemaphoreHandle_t a, b, c;
    if (s.busy != NULL) {
        return true;
    }
    a = xSemaphoreCreateMutex();
    b = xSemaphoreCreateMutex();
    c = xSemaphoreCreateBinary();
    if (a == NULL || b == NULL || c == NULL) {
        if (a != NULL) {
            vSemaphoreDelete(a);
        }
        if (b != NULL) {
            vSemaphoreDelete(b);
        }
        if (c != NULL) {
            vSemaphoreDelete(c);
        }
        return false;
    }
    taskENTER_CRITICAL(&s_init);
    if (s.busy == NULL) {
        s.mx = b;
        s.done = c;
        s.busy = a;
        a = NULL;
    }
    taskEXIT_CRITICAL(&s_init);
    if (a != NULL) { /* another task got there first */
        vSemaphoreDelete(a);
        vSemaphoreDelete(b);
        vSemaphoreDelete(c);
    }
    return true;
}

static void on_answer(const devui_db_result_t *r, void *ctx)
{
    xSemaphoreTake(s.mx, portMAX_DELAY);
    if ((uint32_t)(uintptr_t)ctx == s.gen && s.answer != NULL) {
        s.status = r->status;
        s.retry_ms = r->retry_after_ms;
        s.len = 0;
        s.overflow = false;
        if (r->answer != NULL && r->len > 0u) {
            if (r->len < ANSWER_MAX) {
                memcpy(s.answer, r->answer, r->len);
                s.len = r->len;
            } else {
                s.overflow = true;
            }
        }
        s.answer[s.len] = '\0';
        xSemaphoreGive(s.done);
    }
    xSemaphoreGive(s.mx);
}

/* What one request to the cloud gave. */
typedef enum {
    ASK_OK,        /* DEVUI_DB_OK: the answer is in s.answer */
    ASK_AGAIN,     /* nothing came of it now (offline, the SDK's queue full, no answer): try again after a pause */
    ASK_WAIT,      /* the cloud asks for a wait (retry_ms) */
    ASK_NOT_FOUND, /* no such upload any more */
    ASK_FATAL      /* *fatal says which */
} ask_t;

typedef struct {
    const devui_file_send_t *f;
    devui_file_result_t *out;
    uint32_t parts;
    uint32_t part_size;
    uint8_t *have; /* a bit per part the cloud has */
    uint8_t *buf;  /* CONFIG_DEVUI_FILE_BUF */
    char *url;     /* URL_MAX */
    uint32_t sent; /* bytes of the parts the cloud has */
    bool failing;           /* a step failed and nothing went since */
    uint32_t failing_since; /* the tick of the first failure of this row, for patience_s */
    uint32_t backoff_ms;
    bool offline; /* the last failure was the cloud's connection, not the storage's */
} up_t;

static ask_t ask(up_t *u, const char *op, const char *query, devui_file_err_t *fatal)
{
    devui_err_t e;
    uint8_t status;
    xSemaphoreTake(s.mx, portMAX_DELAY);
    s.gen++;
    (void)xSemaphoreTake(s.done, 0); /* a give of a request given up on */
    xSemaphoreGive(s.mx);
    /* the table's name is only what the SDK's check asks for: the cloud ignores it in a file_* (spec §13n.1) */
    e = devui_db_request(DEVUI_DB_DEVICE, op, "files", query, on_answer, (void *)(uintptr_t)s.gen);
    if (e == ESP_ERR_INVALID_ARG || e == ESP_ERR_INVALID_SIZE) {
        *fatal = DEVUI_FILE_ERR_ARG;
        return ASK_FATAL;
    }
    if (e != ESP_OK) {
        /* offline (ESP_ERR_INVALID_STATE), four requests in flight, the send queue full, the SDK's task busy */
        u->offline = true;
        return ASK_AGAIN;
    }
    if (xSemaphoreTake(s.done, pdMS_TO_TICKS(ANSWER_WAIT_MS)) != pdTRUE) {
        u->offline = true;
        return ASK_AGAIN;
    }
    xSemaphoreTake(s.mx, portMAX_DELAY);
    status = s.status;
    if (u->out != NULL) {
        u->out->cloud = status;
        u->out->retry_after_ms = s.retry_ms;
    }
    xSemaphoreGive(s.mx);
    switch (status) {
    case DEVUI_DB_OK:
        if (s.overflow) {
            *fatal = DEVUI_FILE_ERR_PROTOCOL;
            return ASK_FATAL;
        }
        return ASK_OK;
    case DEVUI_DB_UNAVAILABLE:
        u->offline = true;
        return s.retry_ms != 0u ? ASK_WAIT : ASK_AGAIN;
    case DEVUI_DB_LIMIT:
        return ASK_WAIT;
    case DEVUI_DB_NOT_FOUND:
        return ASK_NOT_FOUND;
    case DEVUI_DB_FORBIDDEN:
        *fatal = DEVUI_FILE_ERR_FORBIDDEN;
        return ASK_FATAL;
    case DEVUI_DB_QUOTA:
        *fatal = DEVUI_FILE_ERR_QUOTA;
        return ASK_FATAL;
    case DEVUI_DB_TOO_LARGE:
        *fatal = DEVUI_FILE_ERR_TOO_LARGE;
        return ASK_FATAL;
    default: /* invalido, and what this version does not know */
        *fatal = DEVUI_FILE_ERR_REFUSED;
        return ASK_FATAL;
    }
}

static bool cancelled(const up_t *u)
{
    return u->f->cancel != NULL && u->f->cancel(u->f->ctx);
}

static void progressed(up_t *u)
{
    u->failing = false;
    u->backoff_ms = 0;
    u->offline = false;
}

/* The pause after a step that failed, in pieces so a cancel is heard. DEVUI_FILE_OK to try again; else the patience
 * ran out (OFFLINE or NETWORK) or the app cancelled. want_ms: the wait the cloud asked for (0: the backoff). The
 * patience counts from the first failure of a row, never from the last part that arrived: a part that took minutes to
 * go up and failed at the end has only just started failing. */
static devui_file_err_t pause_or_give_up(up_t *u, uint32_t want_ms)
{
    uint32_t patience = u->f->patience_s == 0u ? DEFAULT_PATIENCE_S : u->f->patience_s;
    uint32_t idle_ms;
    uint32_t left;
    if (!u->failing) {
        u->failing = true;
        u->failing_since = (uint32_t)xTaskGetTickCount();
    }
    idle_ms = (uint32_t)(((uint32_t)xTaskGetTickCount() - u->failing_since) * portTICK_PERIOD_MS);
    if (u->backoff_ms == 0u) {
        u->backoff_ms = 1000u;
    } else if (u->backoff_ms < BACKOFF_MAX_MS) {
        u->backoff_ms = u->backoff_ms * 2u > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : u->backoff_ms * 2u;
    }
    left = want_ms != 0u ? want_ms : u->backoff_ms;
    if (patience != UINT32_MAX && (idle_ms / 1000u >= patience || (uint64_t)idle_ms + left > (uint64_t)patience * 1000u)) {
        return u->offline ? DEVUI_FILE_ERR_OFFLINE : DEVUI_FILE_ERR_NETWORK;
    }
    while (left > 0u) {
        uint32_t step = left > 250u ? 250u : left;
        if (cancelled(u)) {
            return DEVUI_FILE_ERR_CANCELLED;
        }
        vTaskDelay(pdMS_TO_TICKS(step));
        left -= step;
    }
    return DEVUI_FILE_OK;
}

static bool has(const up_t *u, uint32_t n)
{
    return (u->have[(n - 1u) / 8u] & (1u << ((n - 1u) % 8u))) != 0u;
}

static uint32_t bytes_had(const up_t *u)
{
    uint32_t n, sum = 0;
    for (n = 1; n <= u->parts; n++) {
        if (has(u, n)) {
            sum += devui_file_part_len(u->f->size, u->part_size, n);
        }
    }
    return sum;
}

/* file_begin: a new upload, or the one the cloud already had of this file (resumed). Fills the parts and the map. */
static devui_file_err_t begin(up_t *u)
{
    char q[QUERY_MAX];
    char name[2u * DEVUI_FILE_NAME_MAX + 1u];
    char type[2u * 127u + 1u];
    int n;
    if (!devui_file_json_escape(u->f->name, name, sizeof name) ||
        (u->f->type != NULL && !devui_file_json_escape(u->f->type, type, sizeof type))) {
        return DEVUI_FILE_ERR_ARG;
    }
    if (u->f->type != NULL) {
        n = snprintf(q, sizeof q, "{\"name\":\"%s\",\"size\":%" PRIu32 ",\"type\":\"%s\"}", name, u->f->size, type);
    } else {
        n = snprintf(q, sizeof q, "{\"name\":\"%s\",\"size\":%" PRIu32 "}", name, u->f->size);
    }
    if (n < 0 || (size_t)n >= sizeof q) {
        return DEVUI_FILE_ERR_ARG;
    }
    for (;;) {
        devui_file_err_t fatal = DEVUI_FILE_OK;
        devui_file_err_t e;
        ask_t a = ask(u, "file_begin", q, &fatal);
        uint32_t parts = 0, part_size = 0;
        bool resumed = false;
        char id[25];
        if (a == ASK_FATAL) {
            return fatal;
        }
        if (a == ASK_OK) {
            if (!devui_file_json_str(s.answer, s.len, "file", id, sizeof id) || strlen(id) != 24u ||
                !devui_file_json_u32(s.answer, s.len, "parts", &parts) ||
                !devui_file_json_u32(s.answer, s.len, "part_size", &part_size) || part_size == 0u || parts == 0u ||
                parts > DEVUI_FILE_MAX_PARTS || parts != devui_file_parts(u->f->size, part_size)) {
                return DEVUI_FILE_ERR_PROTOCOL;
            }
            if (u->have == NULL || parts != u->parts) {
                free(u->have);
                u->have = calloc(1, (parts + 7u) / 8u);
                if (u->have == NULL) {
                    return DEVUI_FILE_ERR_NO_MEM;
                }
            }
            if (!devui_file_json_have(s.answer, s.len, "have", parts, u->have, (parts + 7u) / 8u)) {
                return DEVUI_FILE_ERR_PROTOCOL;
            }
            (void)devui_file_json_bool(s.answer, s.len, "resumed", &resumed);
            u->parts = parts;
            u->part_size = part_size;
            if (u->out != NULL) {
                memcpy(u->out->id, id, sizeof id);
                u->out->resumed = u->out->resumed || resumed;
            }
            u->sent = bytes_had(u);
            progressed(u); /* the cloud answered: whatever was failing before is over */
            ESP_LOGI(TAG, "upload %s: %" PRIu32 " part(s) of %" PRIu32 " B, %" PRIu32 " B already there", id, parts,
                     part_size, u->sent);
            return DEVUI_FILE_OK;
        }
        /* the day's limit comes with a long wait: it is the answer, not a pause (the app decides) */
        if (a == ASK_WAIT && s.status == DEVUI_DB_LIMIT && s.retry_ms > 60000u) {
            return DEVUI_FILE_ERR_LIMIT;
        }
        if (a == ASK_NOT_FOUND) {
            return DEVUI_FILE_ERR_REFUSED; /* a begin has nothing to find: a cloud this version does not know */
        }
        e = pause_or_give_up(u, a == ASK_WAIT ? s.retry_ms : 0u);
        if (e != DEVUI_FILE_OK) {
            return e == DEVUI_FILE_ERR_NETWORK && s.status == DEVUI_DB_LIMIT ? DEVUI_FILE_ERR_LIMIT : e;
        }
    }
}

/* One PUT of part n to url. DEVUI_FILE_OK: the storage has it. NETWORK: it did not go (http_status says what came).
 * hash: when not NULL, the part's bytes go through it as they are read. */
static devui_file_err_t put_part(up_t *u, uint32_t n, mbedtls_sha256_context *hash, bool *hashed)
{
    uint32_t len = devui_file_part_len(u->f->size, u->part_size, n);
    uint32_t base = (n - 1u) * u->part_size;
    uint32_t off = 0;
    esp_http_client_config_t hc;
    esp_http_client_handle_t cl;
    devui_file_err_t r = DEVUI_FILE_ERR_NETWORK;
    int status = 0;
    /* the hash as it was before this part: a PUT that stops half way goes again from the part's first byte, and the
     * bytes it had already hashed must not count twice */
    mbedtls_sha256_context before;
    bool hashing = hash != NULL && !*hashed;
    bool whole = false;
    mbedtls_sha256_init(&before);
    if (hashing) {
        mbedtls_sha256_clone(&before, hash);
    }
    memset(&hc, 0, sizeof hc);
    hc.url = u->url;
    hc.method = HTTP_METHOD_PUT;
    hc.crt_bundle_attach = esp_crt_bundle_attach; /* the storage's chain by the IDF's bundle of CAs, as the OTA's */
    hc.timeout_ms = HTTP_TIMEOUT_MS;
    hc.buffer_size = 1024;
    hc.buffer_size_tx = (int)URL_MAX + 512; /* the request line carries the signed address */
    hc.keep_alive_enable = false;
    cl = esp_http_client_init(&hc);
    if (cl == NULL) {
        mbedtls_sha256_free(&before);
        return DEVUI_FILE_ERR_NO_MEM;
    }
    (void)esp_http_client_set_header(cl, "Content-Type", "application/octet-stream");
    if (esp_http_client_open(cl, (int)len) == ESP_OK) {
        bool ok = true;
        while (ok && off < len) {
            size_t want = len - off > (uint32_t)CONFIG_DEVUI_FILE_BUF ? (size_t)CONFIG_DEVUI_FILE_BUF : (size_t)(len - off);
            size_t w = 0;
            if (cancelled(u)) {
                r = DEVUI_FILE_ERR_CANCELLED;
                ok = false;
                break;
            }
            if (u->f->read(u->f->ctx, base + off, u->buf, want) != 0) {
                r = DEVUI_FILE_ERR_READ;
                ok = false;
                break;
            }
            while (w < want) {
                int x = esp_http_client_write(cl, (const char *)u->buf + w, (int)(want - w));
                if (x <= 0) {
                    ok = false;
                    break;
                }
                w += (size_t)x;
            }
            if (ok && hashing) {
                (void)mbedtls_sha256_update(hash, u->buf, want);
            }
            off += (uint32_t)want;
            if (ok && u->f->sending != NULL) {
                u->f->sending(u->f->ctx, u->sent + off, u->f->size);
            }
        }
        if (ok) {
            whole = true;
            if (hash != NULL) {
                *hashed = true; /* every byte of the part went through the hash: a second try does not hash it again */
            }
            if (esp_http_client_fetch_headers(cl) >= 0) {
                status = esp_http_client_get_status_code(cl);
                if (status == 200) {
                    r = DEVUI_FILE_OK;
                } else {
                    ESP_LOGW(TAG, "part %" PRIu32 ": the storage answered %d", n, status);
                }
            }
        }
    }
    if (hashing && !whole) {
        mbedtls_sha256_clone(hash, &before);
    }
    mbedtls_sha256_free(&before);
    u->out->http_status = status;
    (void)esp_http_client_close(cl);
    (void)esp_http_client_cleanup(cl);
    return r;
}

/* Reads part n only to hash it (the cloud already has it). */
static devui_file_err_t hash_part(up_t *u, uint32_t n, mbedtls_sha256_context *hash)
{
    uint32_t len = devui_file_part_len(u->f->size, u->part_size, n);
    uint32_t base = (n - 1u) * u->part_size;
    uint32_t off = 0;
    while (off < len) {
        size_t want = len - off > (uint32_t)CONFIG_DEVUI_FILE_BUF ? (size_t)CONFIG_DEVUI_FILE_BUF : (size_t)(len - off);
        if (cancelled(u)) {
            return DEVUI_FILE_ERR_CANCELLED;
        }
        if (u->f->read(u->f->ctx, base + off, u->buf, want) != 0) {
            return DEVUI_FILE_ERR_READ;
        }
        (void)mbedtls_sha256_update(hash, u->buf, want);
        off += (uint32_t)want;
    }
    return DEVUI_FILE_OK;
}

/* Sends part n: asks its address and PUTs it, again and again within the patience. restart: the cloud no longer has
 * this upload (it was left alone too long, or another file took its place): begin again. */
static devui_file_err_t send_part(up_t *u, uint32_t n, mbedtls_sha256_context *hash, bool *restart)
{
    char q[64];
    bool hashed = false;
    (void)snprintf(q, sizeof q, "{\"file\":\"%s\",\"n\":%" PRIu32 "}", u->out->id, n);
    for (;;) {
        devui_file_err_t fatal = DEVUI_FILE_OK;
        devui_file_err_t e;
        uint32_t wait_ms = 0;
        ask_t a = ask(u, "file_part", q, &fatal);
        if (a == ASK_FATAL) {
            return fatal;
        }
        if (a == ASK_NOT_FOUND) {
            *restart = true;
            return DEVUI_FILE_OK;
        }
        if (a == ASK_OK) {
            if (!devui_file_json_str(s.answer, s.len, "url", u->url, URL_MAX) || strncmp(u->url, "https://", 8) != 0) {
                return DEVUI_FILE_ERR_PROTOCOL;
            }
            e = put_part(u, n, hash, &hashed);
            if (e == DEVUI_FILE_OK) {
                u->have[(n - 1u) / 8u] = (uint8_t)(u->have[(n - 1u) / 8u] | (1u << ((n - 1u) % 8u)));
                u->sent += devui_file_part_len(u->f->size, u->part_size, n);
                progressed(u);
                if (u->f->progress != NULL) {
                    u->f->progress(u->f->ctx, u->sent, u->f->size);
                }
                return DEVUI_FILE_OK;
            }
            if (e != DEVUI_FILE_ERR_NETWORK) {
                return e;
            }
            u->offline = false; /* the cloud answered: it is the storage that is out of reach */
        } else if (a == ASK_WAIT) {
            wait_ms = s.retry_ms;
        }
        e = pause_or_give_up(u, wait_ms);
        if (e != DEVUI_FILE_OK) {
            return e;
        }
    }
}

/* file_finish. stored: the cloud has the file. Not stored with DEVUI_FILE_OK: the map has what is there, send the
 * rest; restart as in send_part. */
static devui_file_err_t finish(up_t *u, const char *sha_hex, bool *stored, bool *restart)
{
    char q[160];
    if (sha_hex != NULL) {
        (void)snprintf(q, sizeof q, "{\"file\":\"%s\",\"sha256\":\"%s\"}", u->out->id, sha_hex);
    } else {
        (void)snprintf(q, sizeof q, "{\"file\":\"%s\"}", u->out->id);
    }
    for (;;) {
        devui_file_err_t fatal = DEVUI_FILE_OK;
        devui_file_err_t e;
        ask_t a = ask(u, "file_finish", q, &fatal);
        if (a == ASK_FATAL) {
            return fatal;
        }
        if (a == ASK_NOT_FOUND) {
            *restart = true;
            return DEVUI_FILE_OK;
        }
        if (a == ASK_OK) {
            if (!devui_file_json_bool(s.answer, s.len, "stored", stored)) {
                return DEVUI_FILE_ERR_PROTOCOL;
            }
            if (*stored) {
                if (!devui_file_json_str(s.answer, s.len, "expires", u->out->expires, sizeof u->out->expires)) {
                    u->out->expires[0] = '\0';
                }
                return DEVUI_FILE_OK;
            }
            if (!devui_file_json_have(s.answer, s.len, "have", u->parts, u->have, (u->parts + 7u) / 8u)) {
                return DEVUI_FILE_ERR_PROTOCOL;
            }
            u->sent = bytes_had(u);
            return DEVUI_FILE_OK;
        }
        e = pause_or_give_up(u, a == ASK_WAIT ? s.retry_ms : 0u);
        if (e != DEVUI_FILE_OK) {
            return e;
        }
    }
}

static bool name_ok(const char *name)
{
    size_t n = name == NULL ? 0u : strlen(name);
    size_t i;
    if (n == 0u || n > DEVUI_FILE_NAME_MAX || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return false;
    }
    for (i = 0; i < n; i++) {
        uint8_t c = (uint8_t)name[i];
        if (c < 0x20u || c == 0x7Fu || c == '/' || c == '\\') {
            return false;
        }
    }
    return true;
}

static devui_file_err_t run(up_t *u)
{
    mbedtls_sha256_context hash;
    char sha_hex[65];
    bool with_hash = !u->f->no_hash;
    bool hash_done = false;
    unsigned restarts = 0;
    devui_file_err_t e = begin(u);
    if (e != DEVUI_FILE_OK) {
        return e;
    }
    if (u->f->progress != NULL) {
        u->f->progress(u->f->ctx, u->sent, u->f->size);
    }
    mbedtls_sha256_init(&hash);
    for (;;) {
        bool restart = false;
        bool stored = false;
        uint32_t n;
        /* the first pass goes through every part in order, so the hash is the whole file's: a part the cloud has is
         * only read; later passes (parts a finish said are missing) send without hashing */
        bool hashing = with_hash && !hash_done;
        if (hashing) {
            (void)mbedtls_sha256_starts(&hash, 0);
        }
        for (n = 1; n <= u->parts && !restart; n++) {
            if (has(u, n)) {
                e = hashing ? hash_part(u, n, &hash) : DEVUI_FILE_OK;
            } else {
                e = send_part(u, n, hashing ? &hash : NULL, &restart);
            }
            if (e != DEVUI_FILE_OK) {
                mbedtls_sha256_free(&hash);
                return e;
            }
        }
        if (!restart) {
            if (hashing) {
                uint8_t d[32];
                size_t i;
                (void)mbedtls_sha256_finish(&hash, d);
                for (i = 0; i < sizeof d; i++) {
                    (void)snprintf(sha_hex + 2u * i, 3, "%02x", d[i]);
                }
                hash_done = true;
            }
            e = finish(u, with_hash ? sha_hex : NULL, &stored, &restart);
            if (e != DEVUI_FILE_OK || stored) {
                mbedtls_sha256_free(&hash);
                return e;
            }
        }
        if (restart) {
            /* the cloud dropped the upload under us: from the start, a few times at most */
            if (++restarts > 3u) {
                mbedtls_sha256_free(&hash);
                return DEVUI_FILE_ERR_REFUSED;
            }
            hash_done = false;
            e = begin(u);
            if (e != DEVUI_FILE_OK) {
                mbedtls_sha256_free(&hash);
                return e;
            }
        }
    }
}

devui_file_err_t devui_file_send(const devui_file_send_t *f, devui_file_result_t *result)
{
    devui_file_result_t local;
    up_t u;
    devui_file_err_t e;
    if (result != NULL) {
        memset(result, 0, sizeof *result);
    }
    if (f == NULL || f->read == NULL || f->size == 0u || !name_ok(f->name) ||
        (f->type != NULL && (f->type[0] == '\0' || strlen(f->type) > 127u))) {
        return DEVUI_FILE_ERR_ARG;
    }
    if (f->size > DEVUI_FILE_MAX_SIZE) {
        return DEVUI_FILE_ERR_TOO_LARGE;
    }
    if (!init()) {
        return DEVUI_FILE_ERR_NO_MEM;
    }
    if (xSemaphoreTake(s.busy, 0) != pdTRUE) {
        return DEVUI_FILE_ERR_BUSY;
    }
    memset(&local, 0, sizeof local);
    memset(&u, 0, sizeof u);
    u.f = f;
    u.out = result != NULL ? result : &local;
    u.buf = malloc((size_t)CONFIG_DEVUI_FILE_BUF);
    u.url = malloc(URL_MAX);
    xSemaphoreTake(s.mx, portMAX_DELAY);
    s.answer = malloc(ANSWER_MAX);
    xSemaphoreGive(s.mx);
    if (u.buf == NULL || u.url == NULL || s.answer == NULL) {
        e = DEVUI_FILE_ERR_NO_MEM;
    } else {
        e = run(&u);
    }
    /* the callback of a request given up on finds no buffer and is dropped */
    xSemaphoreTake(s.mx, portMAX_DELAY);
    s.gen++;
    free(s.answer);
    s.answer = NULL;
    xSemaphoreGive(s.mx);
    free(u.buf);
    free(u.url);
    free(u.have);
    if (e == DEVUI_FILE_OK) {
        ESP_LOGI(TAG, "upload %s stored, kept until %s", u.out->id, u.out->expires);
    } else {
        ESP_LOGW(TAG, "upload %s: %s", u.out->id[0] != '\0' ? u.out->id : "(not started)", devui_file_err_name(e));
    }
    xSemaphoreGive(s.busy);
    return e;
}

const char *devui_file_err_name(devui_file_err_t e)
{
    static const char *const names[] = {
        "ok",      "arg",     "too_large", "busy",      "no_mem", "read",    "cancelled",
        "offline", "network", "forbidden", "quota",     "limit",  "refused", "protocol",
    };
    return (unsigned)e < sizeof names / sizeof names[0] ? names[e] : "unknown";
}

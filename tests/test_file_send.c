/* devui_file_send (ports/esp-idf/devui_file/devui_file.c) on the PC, the real file, against a cloud and a storage of
 * the test: the upload in parts, the resume (the cloud says what it has), a part that stops half way, the file's hash
 * through all of it, the cloud's refusals, the patience and the app's cancel. The ESP-IDF's headers are the stubs of
 * tests/file_stub: one thread, a clock the test moves, a request answered at once (or never). The board's proof is
 * another matter; this one is the logic. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui.h"
#include "devui_file.h"
#include "devui_file_parse.h"
#include "devui_test.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sha256.h"

/* ---- the clock and the semaphores ------------------------------------------------------------------------------ */

static uint32_t now_ms;

TickType_t xTaskGetTickCount(void)
{
    return now_ms;
}

void vTaskDelay(TickType_t ticks)
{
    now_ms += ticks;
}

struct test_sem {
    bool given;
    bool mutex;
};

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    struct test_sem *s = calloc(1, sizeof *s);
    s->mutex = true;
    return s;
}

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    return calloc(1, sizeof(struct test_sem));
}

void vSemaphoreDelete(SemaphoreHandle_t s)
{
    free(s);
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    if (s->mutex) {
        return pdTRUE; /* one thread: never contended */
    }
    if (s->given) {
        s->given = false;
        return pdTRUE;
    }
    if (wait != portMAX_DELAY) {
        now_ms += wait; /* nobody will give it: the wait passes */
    }
    return pdFALSE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    s->given = true;
    return pdTRUE;
}

esp_err_t esp_crt_bundle_attach(void *conf)
{
    (void)conf;
    return ESP_OK;
}

/* ---- the cloud and the storage of the test --------------------------------------------------------------------- */

#define PART 1000u /* the cloud's part size here: small, so a file of a few KB has several */
#define MAX_PARTS 16u
#define FILE_ID "0123456789abcdef01234567"

static struct {
    /* the upload the cloud holds */
    bool open;
    uint32_t size;
    uint32_t parts;
    bool have[MAX_PARTS + 1u];
    uint8_t data[MAX_PARTS * PART];
    char name[300];
    char sha[65];
    bool stored;
    /* what the test asks of it */
    devui_err_t request_error; /* devui_db_request's own return (offline...) */
    bool silent;               /* takes the request and never answers */
    uint8_t refuse_begin;      /* a DEVUI_DB_* for file_begin, 0: none */
    uint32_t refuse_retry_ms;
    int part_not_found;        /* the next n file_part say nao_existe */
    int finish_forgets;        /* the next n file_finish forget a part (2), as a storage that lost it */
    int http_status;           /* the storage's answer to a PUT: 200 */
    int fail_put_at;           /* the next PUT stops after this many bytes (-1: none) */
    int fail_puts;             /* how many PUTs stop so */
    bool bad_answer;           /* file_begin answers something that is not the answer */
    /* what it saw */
    int begins, part_asks, finishes, aborts, puts, put_bytes;
    char last_query[700];
} cloud;

static void cloud_reset(void)
{
    memset(&cloud, 0, sizeof cloud);
    cloud.http_status = 200;
    cloud.fail_put_at = -1;
    now_ms = 1000;
}

static void answer(void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx, uint8_t status, const char *json,
                   uint32_t retry_ms)
{
    devui_db_result_t r;
    memset(&r, 0, sizeof r);
    r.status = status;
    r.result = status;
    r.answer = json;
    r.len = json == NULL ? 0 : strlen(json);
    r.retry_after_ms = retry_ms;
    cb(&r, ctx);
}

static size_t have_list(char *out, size_t cap)
{
    size_t o = 0;
    uint32_t n;
    bool first = true;
    for (n = 1; n <= cloud.parts; n++) {
        if (cloud.have[n]) {
            o += (size_t)snprintf(out + o, cap - o, "%s%u", first ? "" : ",", (unsigned)n);
            first = false;
        }
    }
    out[o] = '\0';
    return o;
}

devui_err_t devui_db_request(uint8_t scope, const char *op, const char *table, const char *query,
                             void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    char json[900];
    char list[128];
    size_t qn = strlen(query);
    uint32_t n = 0;
    CHECK(scope == DEVUI_DB_DEVICE);
    CHECK_STREQ(table, "files");
    (void)snprintf(cloud.last_query, sizeof cloud.last_query, "%s", query);
    if (cloud.request_error != ESP_OK) {
        return cloud.request_error;
    }
    if (cloud.silent) {
        return ESP_OK;
    }
    if (strcmp(op, "file_begin") == 0) {
        uint32_t size = 0;
        char name[300];
        cloud.begins++;
        if (cloud.refuse_begin != 0u) {
            answer(cb, ctx, cloud.refuse_begin, "{\"error\":\"x\",\"why\":\"y\"}", cloud.refuse_retry_ms);
            return ESP_OK;
        }
        if (cloud.bad_answer) {
            answer(cb, ctx, DEVUI_DB_OK, "{\"file\":\"curto\",\"parts\":1,\"part_size\":1000,\"have\":[]}", 0);
            return ESP_OK;
        }
        CHECK(devui_file_json_u32(query, qn, "size", &size));
        CHECK(devui_file_json_str(query, qn, "name", name, sizeof name));
        if (!(cloud.open && cloud.size == size && strcmp(cloud.name, name) == 0)) {
            /* another file, or none: from zero */
            bool keep = cloud.open && cloud.size == size && strcmp(cloud.name, name) == 0;
            (void)keep;
            memset(cloud.have, 0, sizeof cloud.have);
            cloud.size = size;
            cloud.parts = devui_file_parts(size, PART);
            (void)snprintf(cloud.name, sizeof cloud.name, "%s", name);
            cloud.open = true;
            (void)have_list(list, sizeof list);
            (void)snprintf(json, sizeof json,
                           "{\"file\":\"" FILE_ID "\",\"part_size\":%u,\"parts\":%u,\"have\":[%s],\"resumed\":false}",
                           (unsigned)PART, (unsigned)cloud.parts, list);
        } else {
            (void)have_list(list, sizeof list);
            (void)snprintf(json, sizeof json,
                           "{\"file\":\"" FILE_ID "\",\"part_size\":%u,\"parts\":%u,\"have\":[%s],\"resumed\":true}",
                           (unsigned)PART, (unsigned)cloud.parts, list);
        }
        answer(cb, ctx, DEVUI_DB_OK, json, 0);
        return ESP_OK;
    }
    if (strcmp(op, "file_part") == 0) {
        cloud.part_asks++;
        CHECK(devui_file_json_u32(query, qn, "n", &n) && n >= 1u && n <= cloud.parts);
        if (cloud.part_not_found > 0) {
            cloud.part_not_found--;
            cloud.open = false; /* the cloud dropped it: the next begin starts from zero */
            answer(cb, ctx, DEVUI_DB_NOT_FOUND, "{\"error\":\"nao_existe\"}", 0);
            return ESP_OK;
        }
        /* as System.Text.Json writes the address: the & as & */
        (void)snprintf(json, sizeof json, "{\"url\":\"https://storage.test/k?partNumber=%u\\u0026uploadId=U\",\"size\":%u,"
                                         "\"expires_s\":900}",
                       (unsigned)n, (unsigned)devui_file_part_len(cloud.size, PART, n));
        answer(cb, ctx, DEVUI_DB_OK, json, 0);
        return ESP_OK;
    }
    if (strcmp(op, "file_finish") == 0) {
        bool all = true;
        cloud.finishes++;
        if (cloud.finish_forgets > 0) {
            cloud.finish_forgets--;
            cloud.have[2] = false;
        }
        for (n = 1; n <= cloud.parts; n++) {
            all = all && cloud.have[n];
        }
        if (!all) {
            (void)have_list(list, sizeof list);
            (void)snprintf(json, sizeof json, "{\"stored\":false,\"have\":[%s]}", list);
        } else {
            cloud.sha[0] = '\0';
            (void)devui_file_json_str(query, qn, "sha256", cloud.sha, sizeof cloud.sha);
            cloud.stored = true;
            cloud.open = false;
            (void)snprintf(json, sizeof json, "{\"stored\":true,\"file\":\"" FILE_ID "\",\"size\":%u,"
                                             "\"expires\":\"2027-01-05T10:00:05Z\"}",
                           (unsigned)cloud.size);
        }
        answer(cb, ctx, DEVUI_DB_OK, json, 0);
        return ESP_OK;
    }
    cloud.aborts++;
    answer(cb, ctx, DEVUI_DB_OK, "{\"ok\":true}", 0);
    return ESP_OK;
}

struct test_http {
    uint32_t part;
    uint32_t len;
    uint32_t got;
    bool broken;
    uint8_t body[PART];
};

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config)
{
    struct test_http *h = calloc(1, sizeof *h);
    const char *p = strstr(config->url, "partNumber=");
    /* the address unescaped, as the cloud meant it */
    CHECK(config->method == HTTP_METHOD_PUT && strncmp(config->url, "https://storage.test/k?", 23) == 0);
    CHECK(p != NULL && strstr(config->url, "&uploadId=U") != NULL && strstr(config->url, "\\u0026") == NULL);
    CHECK(config->crt_bundle_attach == esp_crt_bundle_attach && config->buffer_size_tx >= 2048);
    h->part = p == NULL ? 0u : (uint32_t)strtoul(p + 11, NULL, 10);
    return h;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *key, const char *value)
{
    (void)c, (void)key, (void)value;
    return ESP_OK;
}

esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len)
{
    cloud.puts++;
    c->len = (uint32_t)write_len;
    CHECK(c->len == devui_file_part_len(cloud.size, PART, c->part));
    return ESP_OK;
}

int esp_http_client_write(esp_http_client_handle_t c, const char *buffer, int len)
{
    if (cloud.fail_puts > 0 && cloud.fail_put_at >= 0 && c->got + (uint32_t)len > (uint32_t)cloud.fail_put_at) {
        cloud.fail_puts--;
        c->broken = true;
        return -1; /* the connection dropped half way */
    }
    CHECK(c->got + (uint32_t)len <= c->len);
    memcpy(c->body + c->got, buffer, (size_t)len);
    c->got += (uint32_t)len;
    cloud.put_bytes += len;
    return len;
}

int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c)
{
    if (!c->broken && c->got == c->len && cloud.http_status == 200) {
        /* the storage keeps a part only when it came whole */
        memcpy(cloud.data + (c->part - 1u) * PART, c->body, c->len);
        cloud.have[c->part] = true;
    }
    return 0;
}

int esp_http_client_get_status_code(esp_http_client_handle_t c)
{
    (void)c;
    return cloud.http_status;
}

esp_err_t esp_http_client_close(esp_http_client_handle_t c)
{
    (void)c;
    return ESP_OK;
}

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c)
{
    free(c);
    return ESP_OK;
}

/* ---- the app's side -------------------------------------------------------------------------------------------- */

static struct {
    int reads;
    uint32_t read_bytes;
    int fail_read_after; /* the read fails once this many reads went (-1: never) */
    int cancel_after;    /* cancel says stop once this many reads went (-1: never) */
    uint32_t last_sent;
    int progresses;
    bool progress_went_back;
    int sendings;            /* the calls of `sending` */
    uint32_t last_sending;
    uint32_t sending_step;   /* the largest step forward between two calls */
    int sending_not_forward; /* the calls that did not pass the one before: a part that went again */
    bool sending_wrong_total;
} app;

static uint8_t byte_at(uint32_t i)
{
    return (uint8_t)((i * 2654435761u) >> 24);
}

static int app_read(void *ctx, uint32_t offset, uint8_t *buf, size_t len)
{
    size_t k;
    (void)ctx;
    if (app.fail_read_after >= 0 && app.reads >= app.fail_read_after) {
        return 1;
    }
    app.reads++;
    app.read_bytes += (uint32_t)len;
    for (k = 0; k < len; k++) {
        buf[k] = byte_at(offset + (uint32_t)k);
    }
    return 0;
}

static bool app_cancel(void *ctx)
{
    (void)ctx;
    return app.cancel_after >= 0 && app.reads >= app.cancel_after;
}

static void app_progress(void *ctx, uint32_t sent, uint32_t total)
{
    (void)ctx, (void)total;
    app.progress_went_back = app.progress_went_back || sent < app.last_sent;
    app.last_sent = sent;
    app.progresses++;
}

static void app_sending(void *ctx, uint32_t sent, uint32_t total)
{
    (void)ctx;
    if (sent > app.last_sending) {
        if (sent - app.last_sending > app.sending_step) {
            app.sending_step = sent - app.last_sending;
        }
    } else {
        app.sending_not_forward++;
    }
    app.sending_wrong_total = app.sending_wrong_total || total == 0 || sent > total;
    app.last_sending = sent;
    app.sendings++;
}

static devui_file_send_t request(uint32_t size)
{
    devui_file_send_t f;
    memset(&f, 0, sizeof f);
    f.name = "log 1.bin";
    f.size = size;
    f.read = app_read;
    f.cancel = app_cancel;
    f.progress = app_progress;
    f.sending = app_sending;
    memset(&app, 0, sizeof app);
    app.fail_read_after = -1;
    app.cancel_after = -1;
    return f;
}

/* the cloud's bytes are the file's, and the hash it was told is the whole file's */
static void check_stored(uint32_t size)
{
    uint8_t *want = malloc(size);
    uint8_t d[32];
    char hex[65];
    uint32_t i;
    for (i = 0; i < size; i++) {
        want[i] = byte_at(i);
    }
    CHECK(cloud.stored && cloud.size == size && memcmp(cloud.data, want, size) == 0);
    test_sha256(want, size, d);
    for (i = 0; i < 32u; i++) {
        (void)snprintf(hex + 2u * i, 3, "%02x", d[i]);
    }
    CHECK_STREQ(cloud.sha, hex);
    free(want);
}

/* ---- the tests ------------------------------------------------------------------------------------------------- */

static void test_whole_upload(void)
{
    devui_file_send_t f = request(2500); /* three parts: 1000, 1000 and 500 */
    devui_file_result_t r;
    cloud_reset();
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK);
    check_stored(2500);
    CHECK_STREQ(r.id, FILE_ID);
    CHECK_STREQ(r.expires, "2027-01-05T10:00:05Z");
    CHECK(!r.resumed && r.cloud == DEVUI_DB_OK);
    CHECK(cloud.begins == 1 && cloud.part_asks == 3 && cloud.puts == 3 && cloud.finishes == 1 && cloud.put_bytes == 2500);
    /* the name as a JSON string, and no type when the app gave none */
    CHECK(strstr(cloud.last_query, "\"file\":\"" FILE_ID "\"") != NULL && strstr(cloud.last_query, "\"sha256\":\"") != NULL);
    /* the progress: from nothing to the whole, by whole parts, never back */
    CHECK(app.progresses == 4 && app.last_sent == 2500 && !app.progress_went_back);
    /* each byte read once: sent and hashed in the same pass */
    CHECK(app.read_bytes == 2500);
    /* the bytes on their way: a call for each piece of the buffer (256 B here: 4, 4 and 2), always forward, never a
     * step larger than the buffer, the whole at the end */
    CHECK(app.sendings == 10 && app.last_sending == 2500 && app.sending_step == 256 && app.sending_not_forward == 0);
    CHECK(!app.sending_wrong_total);

    /* without `sending` (an app of before 1.16.0, the field zeroed) it goes the same */
    f = request(2500);
    f.sending = NULL;
    cloud_reset();
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK);
    check_stored(2500);
    CHECK(app.sendings == 0 && app.progresses == 4);
}

static void test_one_small_file_and_the_name(void)
{
    devui_file_send_t f = request(1);
    devui_file_result_t r;
    cloud_reset();
    f.name = "medi\xC3\xA7\xC3\xA3o \"A\".csv";
    f.type = "text/csv";
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK);
    check_stored(1);
    CHECK_STREQ(cloud.name, "medi\xC3\xA7\xC3\xA3o \"A\".csv"); /* through the JSON's escapes and back */
    CHECK(cloud.puts == 1);
}

static void test_resume(void)
{
    devui_file_send_t f = request(3500); /* four parts */
    devui_file_result_t r;
    uint32_t i;
    cloud_reset();
    /* the cloud already has the parts 1 and 3 of this file, from before the restart */
    cloud.open = true;
    cloud.size = 3500;
    cloud.parts = 4;
    (void)snprintf(cloud.name, sizeof cloud.name, "log 1.bin");
    cloud.have[1] = cloud.have[3] = true;
    for (i = 0; i < 1000u; i++) {
        cloud.data[i] = byte_at(i);
        cloud.data[2000u + i] = byte_at(2000u + i);
    }
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK);
    CHECK(r.resumed);
    /* only the parts 2 and 4 went, and the hash is still the whole file's (the parts the cloud had were read for it) */
    CHECK(cloud.puts == 2 && cloud.part_asks == 2 && cloud.put_bytes == 1500);
    check_stored(3500);
    CHECK(app.read_bytes == 3500);
    CHECK(app.progresses == 3 && app.last_sent == 3500 && !app.progress_went_back);
    /* the bytes on their way start from what the cloud had (2000): the parts 2 and 4, 4 and 2 pieces */
    CHECK(app.sendings == 6 && app.last_sending == 3500 && app.sending_not_forward == 0 && app.sending_step == 2256);

    /* without the hash, a resumed upload reads only what it sends */
    f = request(3500);
    f.no_hash = true;
    cloud_reset();
    cloud.open = true;
    cloud.size = 3500;
    cloud.parts = 4;
    (void)snprintf(cloud.name, sizeof cloud.name, "log 1.bin");
    cloud.have[1] = cloud.have[3] = true;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK);
    CHECK(app.read_bytes == 1500 && cloud.stored && cloud.sha[0] == '\0');
    CHECK(strstr(cloud.last_query, "sha256") == NULL);
}

static void test_a_part_that_stops_half_way(void)
{
    devui_file_send_t f = request(2500);
    devui_file_result_t r;
    cloud_reset();
    /* the PUT of the second part drops twice after 300 bytes: it goes again, whole, from its first byte */
    cloud.fail_put_at = 1300 - 1000;
    cloud.fail_puts = 0;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK); /* the control: nothing fails with fail_puts 0 */
    cloud_reset();
    f = request(2500);
    cloud.fail_put_at = 300;
    cloud.fail_puts = 2;
    {
        /* the first part goes; the failures land on the next PUTs, whichever part they are */
        CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK);
    }
    CHECK(cloud.puts == 5); /* 3 parts and 2 that stopped */
    /* the bytes on their way went back to the part's first byte each time it went again: the piece that left before
     * each drop (256), twice more, and then the 10 of the whole file */
    CHECK(app.sendings == 12 && app.sending_not_forward == 2 && app.last_sending == 2500);
    CHECK(app.last_sent == 2500 && !app.progress_went_back); /* what the cloud keeps never goes back */
    /* the bytes that had gone through the hash before the drop do not count twice */
    check_stored(2500);
    CHECK(now_ms > 1000u); /* it paused before trying again */
}

static void test_the_storage_refuses_then_takes(void)
{
    devui_file_send_t f = request(1500);
    devui_file_result_t r;
    cloud_reset();
    f.patience_s = 10;
    /* 403 (an address that expired) through the whole patience: NETWORK, with the status, and nothing stored */
    cloud.http_status = 403;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_NETWORK);
    CHECK(r.http_status == 403 && !cloud.stored && cloud.part_asks >= 3);
    CHECK_STREQ(r.id, FILE_ID);
    /* a new address was asked for each try, and the patience was respected */
    CHECK(cloud.part_asks == cloud.puts && now_ms - 1000u <= 10000u + 1000u);
    /* called again with the storage back: it resumes and ends, and the hash is right */
    cloud.http_status = 200;
    now_ms = 1000;
    f = request(1500);
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK);
    CHECK(r.resumed);
    check_stored(1500);
}

static void test_finish_says_a_part_is_missing(void)
{
    devui_file_send_t f = request(2500);
    devui_file_result_t r;
    cloud_reset();
    cloud.finish_forgets = 1; /* the storage lost the part 2 between its PUT and the finish */
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK);
    CHECK(cloud.finishes == 2 && cloud.puts == 4); /* the part 2 went again, and only it */
    check_stored(2500);
}

static void test_the_cloud_dropped_the_upload(void)
{
    devui_file_send_t f = request(2500);
    devui_file_result_t r;
    cloud_reset();
    cloud.part_not_found = 1; /* file_part: nao_existe (left alone too long, or another file took its place) */
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK);
    CHECK(cloud.begins == 2);
    check_stored(2500);
    /* a cloud that keeps dropping it: refused after a few starts, never a loop */
    cloud_reset();
    f = request(2500);
    cloud.part_not_found = 100;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_REFUSED);
    CHECK(cloud.begins == 4 && !cloud.stored);
}

static void test_the_clouds_refusals(void)
{
    static const struct {
        uint8_t status;
        uint32_t retry_ms;
        devui_file_err_t want;
    } cases[] = {
        {DEVUI_DB_FORBIDDEN, 0, DEVUI_FILE_ERR_FORBIDDEN}, {DEVUI_DB_QUOTA, 0, DEVUI_FILE_ERR_QUOTA},
        {DEVUI_DB_TOO_LARGE, 0, DEVUI_FILE_ERR_TOO_LARGE}, {DEVUI_DB_INVALID, 0, DEVUI_FILE_ERR_REFUSED},
        {DEVUI_DB_ERROR, 0, DEVUI_FILE_ERR_REFUSED},       {DEVUI_DB_LIMIT, 3600000u, DEVUI_FILE_ERR_LIMIT},
    };
    size_t i;
    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        devui_file_send_t f = request(2500);
        devui_file_result_t r;
        cloud_reset();
        cloud.refuse_begin = cases[i].status;
        cloud.refuse_retry_ms = cases[i].retry_ms;
        CHECK(devui_file_send(&f, &r) == cases[i].want);
        CHECK(r.cloud == cases[i].status && r.retry_after_ms == cases[i].retry_ms);
        CHECK(cloud.begins == 1 && cloud.puts == 0 && app.reads == 0 && r.id[0] == '\0');
    }
    {
        /* a short limite (four requests at once) is a pause, not the answer: it tries again within the patience */
        devui_file_send_t f = request(1500);
        devui_file_result_t r;
        cloud_reset();
        cloud.refuse_begin = DEVUI_DB_LIMIT;
        cloud.refuse_retry_ms = 1000;
        f.patience_s = 5;
        CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_LIMIT);
        CHECK(cloud.begins >= 3 && cloud.begins <= 6);
    }
    {
        /* an answer that is not the answer */
        devui_file_send_t f = request(1500);
        cloud_reset();
        cloud.bad_answer = true;
        CHECK(devui_file_send(&f, NULL) == DEVUI_FILE_ERR_PROTOCOL);
    }
}

static void test_no_cloud_and_the_patience(void)
{
    devui_file_send_t f = request(1500);
    devui_file_result_t r;
    cloud_reset();
    /* offline: devui_db_request refuses at once; the default patience is 120 s */
    cloud.request_error = ESP_ERR_INVALID_STATE;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_OFFLINE);
    CHECK(now_ms - 1000u > 60000u && now_ms - 1000u <= 121000u);
    CHECK(cloud.puts == 0 && r.id[0] == '\0');
    /* a cloud that takes the request and never answers: the same, by the wait of each answer */
    cloud_reset();
    f = request(1500);
    f.patience_s = 40;
    cloud.silent = true;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_OFFLINE);
    /* the first answer is waited for 15 s before anything counts as failing; then the 40 s of patience */
    CHECK(now_ms - 1000u >= 15000u && now_ms - 1000u <= 75000u);
    /* the cloud comes back in the middle: the patience starts over at each part that arrives (here, the whole upload
     * takes longer than the patience and still ends) */
    cloud_reset();
    f = request(2500);
    f.patience_s = 3;
    cloud.fail_put_at = 0;
    cloud.fail_puts = 3; /* a failure before each of the three parts: ~1 s of pause each, 3 s in all */
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_NETWORK || cloud.stored);
}

static void test_the_app_stops_it(void)
{
    devui_file_send_t f = request(2500);
    devui_file_result_t r;
    cloud_reset();
    /* the read fails at the start of the second part (a part is four reads of the test's buffer of 256 B): READ, and
     * the first part stays in the cloud */
    f = request(2500);
    app.fail_read_after = 4;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_READ);
    CHECK(cloud.have[1] && !cloud.have[2] && !cloud.stored);
    /* the next call resumes it */
    f = request(2500);
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK && r.resumed);
    check_stored(2500);
    /* cancel: the same, CANCELLED */
    cloud_reset();
    f = request(2500);
    app.cancel_after = 4;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_CANCELLED);
    CHECK(cloud.have[1] && !cloud.stored && cloud.aborts == 0); /* the upload is not thrown away: it resumes */
}

static void test_what_never_leaves_the_board(void)
{
    devui_file_send_t f = request(1000);
    devui_file_result_t r;
    static const char *const bad_names[] = {"", ".", "..", "a/b", "a\\b", "a\nb", "a\x7F"};
    char long_name[258];
    size_t i;
    cloud_reset();
    CHECK(devui_file_send(NULL, &r) == DEVUI_FILE_ERR_ARG);
    for (i = 0; i < sizeof bad_names / sizeof bad_names[0]; i++) {
        f = request(1000);
        f.name = bad_names[i];
        CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_ARG);
    }
    memset(long_name, 'a', 256);
    long_name[256] = '\0';
    f = request(1000);
    f.name = long_name;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_ARG);
    long_name[255] = '\0'; /* 255 bytes: the longest that leaves (the cloud's own rule is in characters) */
    f = request(1000);
    f.name = long_name;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_OK);
    f = request(0);
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_ARG);
    f = request(1000);
    f.read = NULL;
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_ARG);
    f = request(1000);
    f.type = "";
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_ARG);
    f = request(DEVUI_FILE_MAX_SIZE + 1u);
    CHECK(devui_file_send(&f, &r) == DEVUI_FILE_ERR_TOO_LARGE);
    CHECK_STREQ(devui_file_err_name(DEVUI_FILE_OK), "ok");
    CHECK_STREQ(devui_file_err_name(DEVUI_FILE_ERR_PROTOCOL), "protocol");
    CHECK_STREQ(devui_file_err_name((devui_file_err_t)99), "unknown");
}

int main(void)
{
    test_whole_upload();
    test_one_small_file_and_the_name();
    test_resume();
    test_a_part_that_stops_half_way();
    test_the_storage_refuses_then_takes();
    test_finish_says_a_part_is_missing();
    test_the_cloud_dropped_the_upload();
    test_the_clouds_refusals();
    test_no_cloud_and_the_patience();
    test_the_app_stops_it();
    test_what_never_leaves_the_board();
    return TEST_RESULT();
}

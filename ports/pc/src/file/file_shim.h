#ifndef DEVUI_PC_FILE_SHIM_H
#define DEVUI_PC_FILE_SHIM_H

/* What the ESP-IDF component devui_file (ports/esp-idf/devui_file/devui_file.c) uses of the ESP-IDF, over os.h and OpenSSL:
 * the computer sends files with the very code of the board, the resume and the patience included. Only what that file
 * calls, and only for it: the headers of this folder with the ESP-IDF's names lead here. */

#include "devui.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* esp_err.h */
typedef int esp_err_t;
#define ESP_OK DEVUI_OK
#define ESP_FAIL DEVUI_E_FAIL
#define ESP_ERR_INVALID_ARG DEVUI_E_INVALID_ARG
#define ESP_ERR_INVALID_SIZE DEVUI_E_INVALID_SIZE

/* sdkconfig.h: the pieces the file is read in */
#define CONFIG_DEVUI_FILE_BUF 65536

/* esp_log.h: to the log of devui_config_t */
#if defined(__GNUC__)
__attribute__((format(printf, 3, 4)))
#endif
void devui_pc_file_log(int level, const char *tag, const char *fmt, ...);
#define ESP_LOGW(tag, ...) devui_pc_file_log(DEVUI_LOG_LEVEL_WARN, tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) devui_pc_file_log(DEVUI_LOG_LEVEL_INFO, tag, __VA_ARGS__)

/* freertos: a tick is a millisecond */
typedef struct file_sem *SemaphoreHandle_t;
typedef struct {
    long v;
} portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED {0}
#define portMAX_DELAY 0xFFFFFFFFu
#define portTICK_PERIOD_MS 1u
#define pdMS_TO_TICKS(ms) (ms)
#define pdTRUE 1
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
void vSemaphoreDelete(SemaphoreHandle_t m);
int xSemaphoreTake(SemaphoreHandle_t m, uint32_t ticks);
int xSemaphoreGive(SemaphoreHandle_t m);
void taskENTER_CRITICAL(portMUX_TYPE *m);
void taskEXIT_CRITICAL(portMUX_TYPE *m);
uint32_t xTaskGetTickCount(void);
void vTaskDelay(uint32_t ticks);

/* mbedtls/sha256.h */
typedef struct {
    void *md; /* EVP_MD_CTX */
} mbedtls_sha256_context;
void mbedtls_sha256_init(mbedtls_sha256_context *c);
void mbedtls_sha256_free(mbedtls_sha256_context *c);
void mbedtls_sha256_clone(mbedtls_sha256_context *dst, const mbedtls_sha256_context *src);
int mbedtls_sha256_starts(mbedtls_sha256_context *c, int is224);
int mbedtls_sha256_update(mbedtls_sha256_context *c, const unsigned char *p, size_t n);
int mbedtls_sha256_finish(mbedtls_sha256_context *c, unsigned char out[32]);

/* esp_http_client.h and esp_crt_bundle.h: one request, its body in pieces, checked by the system's own roots */
typedef enum { HTTP_METHOD_PUT = 3 } esp_http_client_method_t;
typedef struct {
    const char *url;
    esp_http_client_method_t method;
    esp_err_t (*crt_bundle_attach)(void *conf);
    int timeout_ms; /* with no byte moving */
    int buffer_size, buffer_size_tx;
    bool keep_alive_enable;
} esp_http_client_config_t;
typedef struct file_http *esp_http_client_handle_t;
esp_err_t esp_crt_bundle_attach(void *conf);
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *key, const char *value);
esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len);
int esp_http_client_write(esp_http_client_handle_t c, const char *buffer, int len);
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c);
int esp_http_client_get_status_code(esp_http_client_handle_t c);
esp_err_t esp_http_client_close(esp_http_client_handle_t c);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c);

#endif /* DEVUI_PC_FILE_SHIM_H */

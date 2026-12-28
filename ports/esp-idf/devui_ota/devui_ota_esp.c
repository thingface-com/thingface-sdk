/* devui_ota on the ESP-IDF (P87, T39.1 to T39.4): the platform of the core's engine (core/src/devui_ota_engine.c) with
 * esp_ota_ops, esp_partition, esp_http_client and the mbedTLS's SHA-256, and the engine's small HAL (the NVS devui, the
 * clock, the log, the SHA-256 and the Ed25519 of devui_ota_ed25519.c). The engine runs in the SDK's task (the hooks of
 * the connection) and, in the URL mode, in this component's download task (devui_ota_feed, devui_ota_url_end); a mutex
 * guards what the two share. */

#include "devui_ota.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devui_esp_fw.h"
#include "devui_ota_cfg_keys.h" /* the keys of CONFIG_DEVUI_OTA_KEY_1..4, from the build (CMakeLists.txt) */
#include "devui_ota_ed25519.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "hal/efuse_hal.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "devui_ota";

#define YIELD_EVERY (32u * 1024u) /* lesson 1: the erase held the core for seconds and the watchdog took the board */
#define DL_BUF 2048u
#define DL_STACK 6144u
/* the download task's stack (1.3.0, for a P4 product): in the internal RAM that DMA reaches, never the P4's LP-SRAM
 * (slower, and taken by xTaskCreate's MALLOC_CAP_INTERNAL when the main RAM runs short), allocated only for the
 * download and given back when it ends (at the begin it would hold 6 KB of DRAM for good) */
#define DL_STACK_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)
#define READ_BLOCK 4096u /* the read back of the promotion (1.3.0): 4 KB per read, not 256 B */

#if CONFIG_DEVUI_OTA_CA_MINIMAL
/* D-OTA24's option: the ECDSA roots of the CAs of the storage only (ca/minimal.pem), instead of the IDF's bundle */
extern const char devui_ota_min_roots[] asm("_binary_minimal_pem_start");
#endif

static struct {
    bool started;
    devui_ota_t eng;
    devui_hal_t hal;
    nvs_handle_t nvs;
    SemaphoreHandle_t mtx;
    StaticSemaphore_t mtx_buf;
    const esp_partition_t *part; /* the inactive slot of the OTA under way */
    esp_ota_handle_t h;
    bool open;                   /* the slot is the OTA's (lesson 5: one writer) */
    uint32_t since_yield;
    mbedtls_sha256_context sha;
    char *url;
    TaskHandle_t dl;
    /* the attachment being written (1.7.0) */
    const esp_partition_t *ax_part;
    uint32_t ax_erased;  /* the bytes of the image's range erased so far (sector by sector as the bytes come) */
    uint32_t ax_wlen;
} o;

#if CONFIG_DEVUI_OTA_ATTACHMENTS
#define AX_SECTOR 4096u
/* the URLs of an offer with attachments, until their downloads (the engine's url_buf) */
static uint8_t ax_urls[4096];
#endif

/* --- the engine's HAL ---------------------------------------------------------------------------------------------- */

static int h_load(void *ctx, const char *key, void *buf, size_t *len)
{
    esp_err_t r;
    (void)ctx;
    r = nvs_get_blob(o.nvs, key, buf, len);
    return r == ESP_OK ? DEVUI_OK : r == ESP_ERR_NVS_NOT_FOUND ? DEVUI_ERR_NOT_FOUND : DEVUI_ERR;
}

static int h_store(void *ctx, const char *key, const void *buf, size_t len)
{
    (void)ctx;
    return nvs_set_blob(o.nvs, key, buf, len) == ESP_OK && nvs_commit(o.nvs) == ESP_OK ? DEVUI_OK : DEVUI_ERR;
}

static int h_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    (void)ctx;
    return mbedtls_sha256(data, n, out, 0) == 0 ? DEVUI_OK : DEVUI_ERR;
}

static uint64_t h_now(void *ctx)
{
    (void)ctx;
    return (uint64_t)(esp_timer_get_time() / 1000);
}

static void h_log(void *ctx, devui_log_level_t level, const char *msg)
{
    (void)ctx;
    switch (level) {
    case DEVUI_LOG_ERROR:
        ESP_LOGE(TAG, "%s", msg);
        break;
    case DEVUI_LOG_WARN:
        ESP_LOGW(TAG, "%s", msg);
        break;
    case DEVUI_LOG_INFO:
        ESP_LOGI(TAG, "%s", msg);
        break;
    default:
        ESP_LOGD(TAG, "%s", msg);
        break;
    }
}

/* --- the platform (devui_ota_port_t) -------------------------------------------------------------------------------- */

static void p_state(void *ctx, devui_ota_platform_t *out)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    esp_ota_img_states_t st;
    (void)ctx;
    memset(out, 0, sizeof *out);
    /* the build's bootloader option (T39.4); the engine turns it off when an OTA's image boots NEW (no rollback) */
#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    out->rollback = true;
#endif
    if (run != NULL && esp_ota_get_state_partition(run, &st) == ESP_OK) {
        out->pending_verify = st == ESP_OTA_IMG_PENDING_VERIFY;
        out->new_unverified = st == ESP_OTA_IMG_NEW;
        out->valid = st == ESP_OTA_IMG_VALID;
    }
    out->promoted = boot != NULL && run != NULL && boot->address != run->address;
    out->space = next != NULL ? (uint32_t)next->size : 0u;
    if (run != NULL) {
        strncpy(out->partition, run->label, DEVUI_FW_PARTITION_MAX);
        out->partition[DEVUI_FW_PARTITION_MAX] = '\0';
    }
}

static int32_t p_begin(void *ctx, uint32_t size)
{
    esp_err_t r;
    (void)ctx;
    if (o.open) {
        return ESP_ERR_INVALID_STATE;
    }
    o.part = esp_ota_get_next_update_partition(NULL);
    if (o.part == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    if (size > o.part->size) {
        return ESP_ERR_INVALID_SIZE;
    }
    /* sector by sector as the bytes come, never the whole slot at once (lesson 1) */
    r = esp_ota_begin(o.part, OTA_WITH_SEQUENTIAL_WRITES, &o.h);
    if (r != ESP_OK) {
        return r;
    }
    o.open = true;
    o.since_yield = 0;
    return 0;
}

static int32_t p_write(void *ctx, const uint8_t *d, size_t n)
{
    esp_err_t r;
    (void)ctx;
    if (!o.open) {
        return ESP_ERR_INVALID_STATE;
    }
    r = esp_ota_write(o.h, d, n);
    if (r != ESP_OK) {
        return r;
    }
    o.since_yield += (uint32_t)n;
    if (o.since_yield >= YIELD_EVERY) {
        o.since_yield = 0;
        vTaskDelay(1); /* the core to the other tasks, and the idle task's watchdog */
    }
    return 0;
}

static int32_t p_end(void *ctx)
{
    esp_err_t r;
    (void)ctx;
    if (!o.open) {
        return ESP_ERR_INVALID_STATE;
    }
    o.open = false;
    r = esp_ota_end(o.h); /* the IDF's validation of the image (ESP_ERR_OTA_VALIDATE_FAILED: imagem) */
    return r;
}

static void p_abort(void *ctx)
{
    (void)ctx;
    if (o.open) {
        (void)esp_ota_abort(o.h);
        o.open = false;
    }
}

static int32_t p_read(void *ctx, uint32_t off, uint8_t *buf, size_t n)
{
    (void)ctx;
    return o.part != NULL ? esp_partition_read(o.part, off, buf, n) : ESP_ERR_INVALID_STATE;
}

static int32_t p_set_boot(void *ctx)
{
    (void)ctx;
    return o.part != NULL ? esp_ota_set_boot_partition(o.part) : ESP_ERR_INVALID_STATE;
}

static int32_t p_mark_valid(void *ctx)
{
    (void)ctx;
    return esp_ota_mark_app_valid_cancel_rollback();
}

static void restart_now(void)
{
    esp_restart();
}

/* back to the image before: by the bootloader's rollback when the image is PENDING_VERIFY; else by hand, the boot
 * partition to the other slot (which still holds the image before: the OTA wrote the inactive one). Never an image
 * marked VALID: the app (or the SDK) confirmed it, and going back by hand would undo that (1.3.0) */
static int32_t revert_now(void)
{
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    esp_app_desc_t desc;
    if (run != NULL && esp_ota_get_state_partition(run, &st) == ESP_OK) {
        if (st == ESP_OTA_IMG_VALID) {
            ESP_LOGW(TAG, "the image running is already valid: no revert");
            return ESP_ERR_INVALID_STATE;
        }
#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
        if (st == ESP_OTA_IMG_PENDING_VERIFY) {
            return esp_ota_mark_app_invalid_rollback_and_reboot(); /* returns only when it failed */
        }
#endif
    }
    if (other != NULL && esp_ota_get_partition_description(other, &desc) == ESP_OK &&
        esp_ota_set_boot_partition(other) == ESP_OK) {
        esp_restart();
    }
    return ESP_FAIL;
}

static void revert_later(void)
{
    if (revert_now() != 0) {
        ESP_LOGE(TAG, "ota: the image before could not be restored; this one stays unconfirmed");
    }
}

static int32_t p_revert(void *ctx)
{
    (void)ctx;
    return devui_esp_restart_later(revert_later) ? 0 : revert_now(); /* the history first, when there is one (P95) */
}

static void p_restart(void *ctx)
{
    (void)ctx;
    if (!devui_esp_restart_later(restart_now)) { /* else the SDK's task does it, once the history went (P95) */
        esp_restart();
    }
}

static bool p_running_id(void *ctx, uint8_t out[32])
{
    (void)ctx;
    return esp_partition_get_sha256(esp_ota_get_running_partition(), out) == ESP_OK;
}

/* the core to the other tasks, between the passes over the image at the promotion (1.3.0) */
static void p_yield(void *ctx)
{
    (void)ctx;
    vTaskDelay(1);
}

/* the read back of the promotion (1.3.0): the SHA-256 of the slot's first size bytes, read in blocks of 4 KB (256 B
 * when there is no RAM for them), yielding the core every 32 KB: the P4's 4.3 MB in 256 B pieces held the core up to the
 * task watchdog */
static int32_t p_read_sha256(void *ctx, uint32_t size, uint8_t out[32])
{
    uint8_t small[256];
    uint8_t *buf;
    size_t cap = READ_BLOCK;
    uint32_t off = 0, since = 0;
    esp_err_t r = ESP_OK;
    (void)ctx;
    if (o.part == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    buf = (uint8_t *)heap_caps_malloc(READ_BLOCK, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        buf = small;
        cap = sizeof small;
    }
    mbedtls_sha256_init(&o.sha);
    (void)mbedtls_sha256_starts(&o.sha, 0);
    while (off < size) {
        size_t n = size - off < cap ? (size_t)(size - off) : cap;
        r = esp_partition_read(o.part, off, buf, n);
        if (r != ESP_OK) {
            break;
        }
        (void)mbedtls_sha256_update(&o.sha, buf, n);
        off += (uint32_t)n;
        since += (uint32_t)n;
        if (since >= YIELD_EVERY) {
            since = 0;
            vTaskDelay(1);
        }
    }
    if (r == ESP_OK) {
        (void)mbedtls_sha256_finish(&o.sha, out);
    }
    mbedtls_sha256_free(&o.sha);
    if (buf != small) {
        free(buf);
    }
    return r;
}

static bool p_slot_id(void *ctx, uint8_t out[32])
{
    (void)ctx;
    return o.part != NULL && esp_partition_get_sha256(o.part, out) == ESP_OK;
}

static void p_hash_begin(void *ctx)
{
    (void)ctx;
    mbedtls_sha256_init(&o.sha);
    (void)mbedtls_sha256_starts(&o.sha, 0);
}

static void p_hash_update(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    (void)mbedtls_sha256_update(&o.sha, d, n);
}

static void p_hash_end(void *ctx, uint8_t out[32])
{
    (void)ctx;
    (void)mbedtls_sha256_finish(&o.sha, out);
    mbedtls_sha256_free(&o.sha);
}

static void p_lock(void *ctx)
{
    (void)ctx;
    (void)xSemaphoreTake(o.mtx, portMAX_DELAY);
}

static void p_unlock(void *ctx)
{
    (void)ctx;
    (void)xSemaphoreGive(o.mtx);
}

/* --- the release's attachments (1.7.0; firmware-1.md §10.6) -------------------------------------------------------- */

#if CONFIG_DEVUI_OTA_ATTACHMENTS
/* the partition `slot` of the attachment `name`: <name>_0 (or, with none, <name>) and <name>_1, of the type data */
static const esp_partition_t *ax_find(const char *name, uint8_t slot)
{
    char label[20];
    const esp_partition_t *pt;
    snprintf(label, sizeof label, "%s_%u", name, (unsigned)slot);
    pt = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label);
    if (pt == NULL && slot == 0u) {
        pt = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, name);
    }
    /* at least one sector for the image and the last one for the header, and whole sectors; and only the subtype
     * undefined (0x06) or one of 0x40 to 0x7F: never a partition of the system (nvs, otadata, phy, coredump, the SDK's
     * own NVS "devui"), whatever an attachment is called */
    if (pt == NULL || pt->size < 2u * AX_SECTOR || pt->size % AX_SECTOR != 0u ||
        !(pt->subtype == ESP_PARTITION_SUBTYPE_DATA_UNDEFINED || (pt->subtype >= 0x40 && pt->subtype <= 0x7F))) {
        return NULL;
    }
    return pt;
}

static bool p_ax_same(void *ctx, const char *name_a, uint8_t slot_a, const char *name_b, uint8_t slot_b)
{
    const esp_partition_t *a = ax_find(name_a, slot_a);
    (void)ctx;
    return a != NULL && a == ax_find(name_b, slot_b);
}

static int32_t p_ax_slot(void *ctx, const char *name, uint8_t slot, uint32_t *capacity, uint8_t *header)
{
    const esp_partition_t *pt = ax_find(name, slot);
    (void)ctx;
    if (pt == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    *capacity = (uint32_t)pt->size - AX_SECTOR;
    return esp_partition_read(pt, pt->size - AX_SECTOR, header, DEVUI_FW_AX_HEADER_LEN);
}

static int32_t p_ax_begin(void *ctx, const char *name, uint8_t slot, uint32_t size)
{
    const esp_partition_t *pt = ax_find(name, slot);
    esp_err_t r;
    (void)ctx;
    if (o.open) {
        return ESP_ERR_INVALID_STATE; /* never with the app's slot (the engine: one at a time) */
    }
    if (pt == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    if (size > pt->size - AX_SECTOR) {
        return ESP_ERR_INVALID_SIZE;
    }
    /* the header's sector first: from here the partition is empty until the commit */
    r = esp_partition_erase_range(pt, pt->size - AX_SECTOR, AX_SECTOR);
    if (r != ESP_OK) {
        return r;
    }
    o.ax_part = pt;
    o.ax_erased = 0;
    o.ax_wlen = 0;
    o.since_yield = 0;
    return 0;
}

/* the image's sectors erased as the bytes come, never the whole range at once (lesson 1: the watchdog) */
static int32_t p_ax_write(void *ctx, const uint8_t *d, size_t n)
{
    esp_err_t r;
    (void)ctx;
    if (o.ax_part == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    while (o.ax_wlen + n > o.ax_erased) {
        r = esp_partition_erase_range(o.ax_part, o.ax_erased, AX_SECTOR);
        if (r != ESP_OK) {
            return r;
        }
        o.ax_erased += AX_SECTOR;
    }
    r = esp_partition_write(o.ax_part, o.ax_wlen, d, n);
    if (r != ESP_OK) {
        return r;
    }
    o.ax_wlen += (uint32_t)n;
    o.since_yield += (uint32_t)n;
    if (o.since_yield >= YIELD_EVERY) {
        o.since_yield = 0;
        vTaskDelay(1);
    }
    return 0;
}

static int32_t p_ax_read_sha256(void *ctx, uint32_t size, uint8_t out[32])
{
    const esp_partition_t *keep = o.part;
    int32_t r;
    if (o.ax_part == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    o.part = o.ax_part; /* the read back of the promotion, over the attachment's partition */
    r = p_read_sha256(ctx, size, out);
    o.part = keep;
    return r;
}

static int32_t p_ax_commit(void *ctx, const uint8_t *header)
{
    esp_err_t r;
    (void)ctx;
    if (o.ax_part == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    r = esp_partition_write(o.ax_part, o.ax_part->size - AX_SECTOR, header, DEVUI_FW_AX_HEADER_LEN);
    o.ax_part = NULL;
    return r;
}
#endif

/* --- the URL mode: the download task --------------------------------------------------------------------------------- */

static void dl_task(void *arg)
{
    esp_http_client_config_t hc;
    esp_http_client_handle_t cl;
    uint8_t *buf = NULL;
    esp_err_t r;
    (void)arg;
    memset(&hc, 0, sizeof hc);
    hc.url = o.url;
#if CONFIG_DEVUI_OTA_CA_MINIMAL
    hc.cert_pem = devui_ota_min_roots; /* D-OTA24, the option: the storage's roots only (ca/minimal.pem) */
#else
    hc.crt_bundle_attach = esp_crt_bundle_attach; /* D-OTA24: the R2's chain by the IDF's bundle of CAs, complete */
#endif
    hc.timeout_ms = 30000;                        /* prazo (§13m.3): 30 s with no new byte */
    hc.buffer_size = (int)DL_BUF;
    hc.keep_alive_enable = false;
    cl = esp_http_client_init(&hc);
    if (cl == NULL) {
        devui_ota_url_end(&o.eng, DEVUI_FW_E_MEMORY, 0);
        goto out;
    }
    r = esp_http_client_open(cl, 0);
    if (r != ESP_OK) {
        devui_ota_url_end(&o.eng, r == ESP_ERR_NO_MEM ? DEVUI_FW_E_MEMORY : DEVUI_FW_E_NET, (uint32_t)r);
        goto out_client;
    }
    {
        /* the head: a 200 goes on; one that did not come is rede (or prazo), never an http with the status 0; another
         * status is http with it (403: the URL expired) */
        int64_t head = esp_http_client_fetch_headers(cl);
        uint32_t detail;
        uint8_t err = devui_ota_url_head(head, head == -ESP_ERR_HTTP_EAGAIN, esp_http_client_get_status_code(cl),
                                         &detail);
        if (err != 0u) {
            devui_ota_url_end(&o.eng, err, detail);
            goto out_client;
        }
    }
    buf = (uint8_t *)malloc(DL_BUF);
    if (buf == NULL) {
        devui_ota_url_end(&o.eng, DEVUI_FW_E_MEMORY, 0);
        goto out_client;
    }
    for (;;) {
        int n = esp_http_client_read(cl, (char *)buf, (int)DL_BUF);
        if (n < 0) {
            devui_ota_url_end(&o.eng, n == -ESP_ERR_HTTP_EAGAIN ? DEVUI_FW_E_TIMEOUT : DEVUI_FW_E_NET, (uint32_t)(-n));
            break;
        }
        if (n == 0) {
            if (esp_http_client_is_complete_data_received(cl)) {
                devui_ota_url_end(&o.eng, 0, 0); /* the whole artifact: checked, read back, promoted */
            } else {
                devui_ota_url_end(&o.eng, DEVUI_FW_E_NET, 0);
            }
            break;
        }
        if (devui_ota_feed(&o.eng, buf, (size_t)n) != 0u) {
            break; /* the engine refused or failed it, and told the cloud */
        }
    }
    free(buf);
out_client:
    (void)esp_http_client_close(cl);
    (void)esp_http_client_cleanup(cl);
out:
    free(o.url);
    o.url = NULL;
    o.dl = NULL;
    vTaskDeleteWithCaps(NULL); /* the stack and the TCB of xTaskCreateWithCaps go back to the heap */
}

static int32_t p_url_start(void *ctx, const char *url, size_t len)
{
    (void)ctx;
    if (o.dl != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    o.url = (char *)malloc(len + 1u);
    if (o.url == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(o.url, url, len);
    o.url[len] = '\0';
    if (xTaskCreateWithCaps(dl_task, "devui_ota", DL_STACK, NULL, tskIDLE_PRIORITY + 4, &o.dl, DL_STACK_CAPS) !=
        pdPASS) {
        /* no internal RAM for the stack: memoria, the cloud offers again later; nothing else was taken */
        ESP_LOGW(TAG, "no internal RAM for the download task's stack (%u B): memoria", (unsigned)DL_STACK);
        free(o.url);
        o.url = NULL;
        o.dl = NULL;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "download task: stack of %u B at %p", (unsigned)DL_STACK, (void *)pxTaskGetStackStart(o.dl));
    return 0;
}

/* the task of the download before still closes (its TLS, its client: after its devui_ota_url_end, until it deletes
 * itself), so p_url_start would refuse a new one: the engine answers ocupado to the offer (a pointer's read is atomic) */
static bool p_url_busy(void *ctx)
{
    (void)ctx;
    return o.dl != NULL;
}

/* --- the API ------------------------------------------------------------------------------------------------------ */

static esp_err_t open_nvs(void)
{
    /* the SDK's own NVS (devui_esp.c, open_nvs): the partition devui, or the default in a table without it */
    esp_err_t r = nvs_flash_init_partition("devui");
    if (r == ESP_OK) {
        return nvs_open_from_partition("devui", "devui", NVS_READWRITE, &o.nvs);
    }
    if (r == ESP_ERR_NOT_FOUND) {
        return nvs_open("devui", NVS_READWRITE, &o.nvs);
    }
    return r;
}

esp_err_t devui_ota_begin(const devui_ota_options_t *opt)
{
    devui_ota_config_t cfg;
    devui_ota_port_t port;
    esp_err_t r;
    const uint8_t(*keys)[32];
    uint8_t n_keys;
    if (o.started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (opt == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    keys = opt->keys;
    n_keys = opt->n_keys;
    if (keys == NULL && n_keys == 0u) {
        /* the ring of the configuration (CONFIG_DEVUI_OTA_KEY_1..4: the portal's hex, checked by the build) */
        keys = devui_ota_cfg_keys;
        n_keys = (uint8_t)DEVUI_OTA_CFG_N_KEYS;
        if (n_keys == 0u) {
            ESP_LOGE(TAG, "nenhuma chave de firmware: ponha a \"Chave pública (hex)\" do portal em "
                          "CONFIG_DEVUI_OTA_KEY_1 (menuconfig > devui_ota) ou passe keys");
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (keys == NULL || n_keys == 0u || n_keys > DEVUI_FW_KEYS_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (esp_ota_get_next_update_partition(NULL) == NULL) {
        ESP_LOGE(TAG, "a tabela de partições não tem dois slots de OTA (ota_0, ota_1)");
        return ESP_ERR_NOT_FOUND;
    }
    r = open_nvs();
    if (r != ESP_OK) {
        ESP_LOGE(TAG, "NVS do OTA: %s", esp_err_to_name(r));
        return ESP_FAIL;
    }
    o.mtx = xSemaphoreCreateMutexStatic(&o.mtx_buf);
    memset(&o.hal, 0, sizeof o.hal);
    o.hal.storage.load = h_load;
    o.hal.storage.store = h_store;
    o.hal.crypto.sha256 = h_sha256;
    o.hal.crypto.ed25519_verify = devui_ota_ed25519_verify;
    o.hal.clock.now_ms = h_now;
    o.hal.log.write = h_log;
    memset(&cfg, 0, sizeof cfg);
    cfg.keys = keys;
    cfg.n_keys = n_keys;
    cfg.chip = (uint16_t)CONFIG_IDF_FIRMWARE_CHIP_ID; /* the esp_chip_id_t of this build (firmware-1.md §3.1) */
    /* channel_only: no FW_CAP_URL in the HELLO, and the cloud offers by the channel (no second TLS session) */
    cfg.modes = opt->channel_only ? DEVUI_FW_CAP_CHANNEL
                                  : (DEVUI_FW_CAP_URL | (opt->channel ? DEVUI_FW_CAP_CHANNEL : 0u));
    cfg.window = opt->window;
    cfg.confirm_ms = opt->confirm_ms;
    /* the chip's revision (1.4.0): the image of another range is refused before the first byte written */
    cfg.chip_rev_known = true;
    cfg.chip_rev = (uint16_t)efuse_hal_chip_revision();
    /* D-OTA22: 10 min from the boot by default, the app's in the sdkconfig (CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S) */
    cfg.confirm_deadline_ms = opt->confirm_deadline_ms != 0u ? opt->confirm_deadline_ms
                                                             : (uint32_t)CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S * 1000u;
    /* 1.23.0: the channel mode's stall, 30 s by default, the app's in the sdkconfig (CONFIG_DEVUI_OTA_STALL_S) */
    cfg.stall_ms = opt->stall_ms != 0u ? opt->stall_ms : (uint32_t)CONFIG_DEVUI_OTA_STALL_S * 1000u;
    memset(&port, 0, sizeof port);
    port.state = p_state;
    port.begin = p_begin;
    port.write = p_write;
    port.end = p_end;
    port.abort = p_abort;
    port.read = p_read;
    port.set_boot = p_set_boot;
    port.mark_valid = p_mark_valid;
    port.revert = p_revert;
    port.restart = p_restart;
    port.running_id = p_running_id;
    port.slot_id = p_slot_id;
    port.url_start = p_url_start;
    port.url_busy = p_url_busy;
    port.hash_begin = p_hash_begin;
    port.hash_update = p_hash_update;
    port.hash_end = p_hash_end;
    port.lock = p_lock;
    port.unlock = p_unlock;
    port.yield = p_yield;
    port.read_sha256 = p_read_sha256;
#if CONFIG_DEVUI_OTA_ATTACHMENTS
    /* the release's attachments (1.7.0): the URL mode only (the channel mode never carries them) */
    if ((cfg.modes & DEVUI_FW_CAP_URL) != 0u) {
        cfg.url_buf = ax_urls;
        cfg.url_buf_len = sizeof ax_urls;
        port.ax_slot = p_ax_slot;
        port.ax_begin = p_ax_begin;
        port.ax_write = p_ax_write;
        port.ax_read_sha256 = p_ax_read_sha256;
        port.ax_commit = p_ax_commit;
        port.ax_same = p_ax_same;
    }
#endif
    if (opt->hooks.ax_capacity != NULL && cfg.url_buf == NULL) {
        /* the attachments handed to the app (1.8.0) need the option and the URL mode: said here, not as an espaco at
         * every offer */
        ESP_LOGE(TAG, "o destino dos anexos pede CONFIG_DEVUI_OTA_ATTACHMENTS e o modo URL");
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (devui_ota_init(&o.eng, &o.hal, &cfg, &port, &opt->hooks) != DEVUI_OK) {
        ESP_LOGE(TAG, "o motor do OTA recusou a configuração");
        return ESP_ERR_INVALID_ARG;
    }
    devui_esp_fw_hooks(devui_ota_conn_hooks(&o.eng));
    o.started = true;
    ESP_LOGI(TAG, "OTA ligado: %u chave(s)%s, %s%s, prazo da confirmação %u s, fase %d", (unsigned)n_keys,
             keys == devui_ota_cfg_keys ? " do sdkconfig" : "",
             (cfg.modes & DEVUI_FW_CAP_URL) == 0u       ? "só o modo canal"
             : (cfg.modes & DEVUI_FW_CAP_CHANNEL) != 0u ? "modo URL e canal"
                                                        : "modo URL",
             cfg.url_buf != NULL ? ", com anexos" : "", (unsigned)(cfg.confirm_deadline_ms / 1000u),
             (int)devui_ota_phase(&o.eng));
    return ESP_OK;
}

esp_err_t devui_ota_restart_now(void)
{
    return o.started && devui_ota_restart(&o.eng) == DEVUI_OK ? ESP_OK : ESP_ERR_INVALID_STATE;
}

devui_ota_phase_t devui_ota_state(void)
{
    return o.started ? devui_ota_phase(&o.eng) : DEVUI_OTA_IDLE;
}

esp_err_t devui_ota_attachment(const char *name, devui_ota_attachment_t *out)
{
#if CONFIG_DEVUI_OTA_ATTACHMENTS
    devui_fw_ax_header_t h;
    uint8_t slot = 0;
    if (name == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof *out);
    if (!o.started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (devui_ota_attachment_find(&o.eng, name, &slot, &h) != DEVUI_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    out->partition = ax_find(name, slot);
    if (out->partition == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    out->size = h.image_size;
    memcpy(out->sha256, h.image_sha256, 32);
    memcpy(out->version, h.version, sizeof out->version);
    out->release = h.release;
    return ESP_OK;
#else
    (void)name;
    if (out != NULL) {
        memset(out, 0, sizeof *out);
    }
    return ESP_ERR_NOT_SUPPORTED; /* CONFIG_DEVUI_OTA_ATTACHMENTS off */
#endif
}

esp_err_t devui_ota_attachment_info(const char *name, bool before, devui_ota_ax_info_t *out)
{
#if CONFIG_DEVUI_OTA_ATTACHMENTS
    if (name == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof *out);
    if (!o.started) {
        return ESP_ERR_INVALID_STATE;
    }
    return devui_ota_attachment_info_of(&o.eng, name, before, out) == DEVUI_OK ? ESP_OK : ESP_ERR_NOT_FOUND;
#else
    (void)name;
    (void)before;
    if (out != NULL) {
        memset(out, 0, sizeof *out);
    }
    return ESP_ERR_NOT_SUPPORTED; /* CONFIG_DEVUI_OTA_ATTACHMENTS off */
#endif
}

void devui_ota_progress(devui_ota_progress_t *out)
{
    if (out == NULL) {
        return;
    }
    if (!o.started) {
        memset(out, 0, sizeof *out);
        return;
    }
    devui_ota_read_progress(&o.eng, out);
}

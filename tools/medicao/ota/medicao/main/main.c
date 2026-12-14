/*
 * Firmware de teste da T37.4 (OTA, proposta 2026-11-14 §5), ESP-IDF: mede, em cada relógio da CPU,
 *   - os verificadores Ed25519 candidatos (comum/candidatos.c): a correção nos vetores (comum/vetores.h), o tempo de
 *     UMA verificação do cabeçalho de 100 B e a pilha de uma verificação (tarefa nova, marca d'água do FreeRTOS,
 *     menos a de uma chamada vazia);
 *   - o sha256 em streaming de 1 MB pelo mbedTLS do IDF (com a aceleração que o sdkconfig deixa ligada): em RAM, e
 *     lendo de volta da flash (esp_partition_read de 4 KB do ota_1, sem escrever nada), e a leitura sozinha.
 * Não escreve na flash nem liga o Wi-Fi. As linhas começam por "T374|"; no fim, o resumo se repete a cada 10 s (na
 * USB nativa o reset derruba a porta e as primeiras linhas se perdem). Uma falha sai como "T374|FALHA|...".
 * Não faz parte do SDK publicado (tools/medicao).
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_chip_info.h"
#include "esp_cpu.h"
#include "esp_idf_version.h"
#include "esp_partition.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/sha256.h"
#include "mbedtls/version.h"
#include "sdkconfig.h"

#include "candidatos.h"
#include "vetores.h"

#define OUT "T374|"
#define N_TEMPO 15
#define PILHA_TAREFA 16384

static char s_log[12288];
static size_t s_log_len;
static int s_falhas;

static void sai(const char *fmt, ...)
{
    char linha[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(linha, sizeof linha, fmt, ap);
    va_end(ap);
    if (n < 0) {
        return;
    }
    fputs(linha, stdout);
    size_t k = strlen(linha);
    if (s_log_len + k < sizeof s_log) {
        memcpy(s_log + s_log_len, linha, k);
        s_log_len += k;
    }
}

static int cmp_i64(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return x < y ? -1 : x > y;
}

/* o relógio de fato, pelo contador de ciclos contra o esp_timer (não pelo que se pediu) */
static unsigned mhz_medido(void)
{
    int64_t t0 = esp_timer_get_time();
    uint32_t c0 = esp_cpu_get_cycle_count();
    while (esp_timer_get_time() - t0 < 50000) {
    }
    uint32_t c1 = esp_cpu_get_cycle_count();
    int64_t t1 = esp_timer_get_time();
    return (unsigned)(((double)(c1 - c0) / (double)(t1 - t0)) + 0.5);
}

static int trocar_relogio(int mhz)
{
#if CONFIG_PM_ENABLE
    esp_pm_config_t pm = {.max_freq_mhz = mhz, .min_freq_mhz = mhz, .light_sleep_enable = false};
    esp_err_t e = esp_pm_configure(&pm);
    if (e != ESP_OK) {
        sai(OUT "FALHA|relogio|%d MHz: %s\n", mhz, esp_err_to_name(e));
        return -1;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
#endif
    return (int)mhz_medido();
}

static void correcao(void)
{
    for (size_t c = 0; c + 1 < N_CANDIDATOS; c++) { /* o último é a base */
        int erros = 0, estrito = 1;
        for (size_t v = 0; v < N_VETORES; v++) {
            const vetor_t *x = &VETORES[v];
            int r = CANDIDATOS[c].verificar(x->sig, x->pk, x->msg, x->len);
            if (x->so_estrito) {
                estrito = (r == 0);
                sai(OUT "V|%s|%s|%s\n", CANDIDATOS[c].nome, x->nome, r ? "aceitou (nao estrito)" : "recusou (estrito)");
            } else if (r != x->esperado) {
                erros++;
                sai(OUT "FALHA|vetor|%s|%s|deu %d, esperado %d\n", CANDIDATOS[c].nome, x->nome, r, x->esperado);
            }
        }
        s_falhas += erros;
        sai(OUT "V|%s|%u vetores|erros=%d|estrito=%s\n", CANDIDATOS[c].nome, (unsigned)N_VETORES, erros,
            estrito ? "sim" : "nao");
    }
}

static void tempo(int mhz)
{
    const vetor_t *x = &VETORES[V_MEDIDO];
    for (size_t c = 0; c + 1 < N_CANDIDATOS; c++) {
        int64_t us[N_TEMPO];
        uint32_t cic_min = UINT32_MAX;
        for (int i = -1; i < N_TEMPO; i++) { /* -1: aquecimento, fora da conta */
            uint32_t c0 = esp_cpu_get_cycle_count();
            int64_t t0 = esp_timer_get_time();
            int r = CANDIDATOS[c].verificar(x->sig, x->pk, x->msg, x->len);
            int64_t t1 = esp_timer_get_time();
            uint32_t c1 = esp_cpu_get_cycle_count();
            if (r != 1) {
                s_falhas++;
                sai(OUT "FALHA|tempo|%s|recusou o cabecalho\n", CANDIDATOS[c].nome);
            }
            if (i >= 0) {
                us[i] = t1 - t0;
                if (c1 - c0 < cic_min) {
                    cic_min = c1 - c0;
                }
            }
            vTaskDelay(1);
        }
        qsort(us, N_TEMPO, sizeof us[0], cmp_i64);
        sai(OUT "T|%d|%s|n=%d|med_us=%" PRId64 "|min_us=%" PRId64 "|max_us=%" PRId64 "|min_ciclos=%" PRIu32 "\n", mhz,
            CANDIDATOS[c].nome, N_TEMPO, us[N_TEMPO / 2], us[0], us[N_TEMPO - 1], cic_min);
    }
}

typedef struct {
    const candidato_t *c;
    UBaseType_t livre;
    int r;
    SemaphoreHandle_t fim;
} pilha_arg_t;

static void tarefa_pilha(void *p)
{
    pilha_arg_t *a = p;
    const vetor_t *x = &VETORES[V_MEDIDO];
    a->r = a->c->verificar(x->sig, x->pk, x->msg, x->len);
    a->livre = uxTaskGetStackHighWaterMark(NULL); /* no IDF, em bytes */
    xSemaphoreGive(a->fim);
    vTaskSuspend(NULL);
}

static void pilha(void)
{
    unsigned usada[8] = {0};
    for (size_t c = 0; c < N_CANDIDATOS && c < 8; c++) {
        pilha_arg_t a = {.c = &CANDIDATOS[c], .fim = xSemaphoreCreateBinary()};
        TaskHandle_t h = NULL;
        xTaskCreatePinnedToCore(tarefa_pilha, "pilha", PILHA_TAREFA, &a, uxTaskPriorityGet(NULL), &h,
                                xPortGetCoreID());
        xSemaphoreTake(a.fim, portMAX_DELAY);
        vTaskDelete(h);
        vSemaphoreDelete(a.fim);
        usada[c] = PILHA_TAREFA - (unsigned)a.livre;
    }
    unsigned base = usada[N_CANDIDATOS - 1];
    for (size_t c = 0; c + 1 < N_CANDIDATOS; c++) {
        sai(OUT "P|%s|pilha_us=%u|tarefa=%u|base=%u\n", CANDIDATOS[c].nome, usada[c] - base, usada[c], base);
    }
}

static uint8_t s_buf[4096];

static void hex(char *o, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        sprintf(o + 2 * i, "%02x", b[i]);
    }
}

static void sha(int mhz)
{
    uint8_t d[32];
    char hx[65];
    mbedtls_sha256_context ctx;
    /* RAM: o mesmo bloco de 4 KB 256 vezes; o padrão é (i * 7 + 3) & 0xff, para conferir o digest no PC */
    for (size_t i = 0; i < sizeof s_buf; i++) {
        s_buf[i] = (uint8_t)(i * 7 + 3);
    }
    int64_t t0 = esp_timer_get_time();
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    for (int i = 0; i < 256; i++) {
        mbedtls_sha256_update(&ctx, s_buf, sizeof s_buf);
    }
    mbedtls_sha256_finish(&ctx, d);
    mbedtls_sha256_free(&ctx);
    int64_t t_ram = esp_timer_get_time() - t0;
    hex(hx, d, 32);
    sai(OUT "S|%d|sha256_ram_1MiB|us=%" PRId64 "|digest=%s\n", mhz, t_ram, hx);

    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
    if (p == NULL || p->size < (1u << 20)) {
        sai(OUT "FALHA|sha|sem ota_1 de 1 MiB\n");
        s_falhas++;
        return;
    }
    /* só a leitura */
    t0 = esp_timer_get_time();
    for (uint32_t off = 0; off < (1u << 20); off += sizeof s_buf) {
        if (esp_partition_read(p, off, s_buf, sizeof s_buf) != ESP_OK) {
            s_falhas++;
            sai(OUT "FALHA|sha|leitura em %" PRIu32 "\n", off);
            return;
        }
    }
    int64_t t_le = esp_timer_get_time() - t0;
    /* leitura + sha256, o que a releitura do slot faz */
    t0 = esp_timer_get_time();
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    for (uint32_t off = 0; off < (1u << 20); off += sizeof s_buf) {
        esp_partition_read(p, off, s_buf, sizeof s_buf);
        mbedtls_sha256_update(&ctx, s_buf, sizeof s_buf);
    }
    mbedtls_sha256_finish(&ctx, d);
    mbedtls_sha256_free(&ctx);
    int64_t t_fl = esp_timer_get_time() - t0;
    hex(hx, d, 32);
    sai(OUT "S|%d|sha256_flash_1MiB|us=%" PRId64 "|so_leitura_us=%" PRId64 "|ota_1=0x%" PRIx32 "|digest=%s\n", mhz,
        t_fl, t_le, p->address, hx);
}

void app_main(void)
{
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    sai(OUT "H|chip=%s|rev=%d|idf=%s|mbedtls=%s|otim=%s|sha_hw=%d|candidatos=%u\n", CONFIG_IDF_TARGET,
        ci.revision, esp_get_idf_version(), MBEDTLS_VERSION_STRING,
#if CONFIG_COMPILER_OPTIMIZATION_SIZE
        "-Os",
#elif CONFIG_COMPILER_OPTIMIZATION_PERF
        "-O2",
#elif CONFIG_COMPILER_OPTIMIZATION_DEBUG
        "-Og",
#else
        "-O0",
#endif
#if CONFIG_MBEDTLS_HARDWARE_SHA
        1,
#else
        0,
#endif
        (unsigned)(N_CANDIDATOS - 1));

    correcao();
    pilha();
#if CONFIG_IDF_TARGET_ESP32C3
    static const int RELOGIOS[] = {80, 160};
#else
    static const int RELOGIOS[] = {80, 160, 240};
#endif
    for (size_t i = 0; i < sizeof RELOGIOS / sizeof RELOGIOS[0]; i++) {
        int mhz = trocar_relogio(RELOGIOS[i]);
        if (mhz < 0) {
            continue;
        }
        sai(OUT "C|pedido=%d|medido=%d\n", RELOGIOS[i], mhz);
        tempo(RELOGIOS[i]);
        sha(RELOGIOS[i]);
    }
    sai(OUT "FIM|falhas=%d\n", s_falhas);
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        printf(OUT "REPETE|inicio\n");
        fwrite(s_log, 1, s_log_len, stdout);
        printf(OUT "REPETE|fim\n");
    }
}

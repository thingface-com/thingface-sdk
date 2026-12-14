/* The "Chamada pela API" example (F3 B18, TA.7; README.md): this board presses a button of another device through the
 * cloud. It calls POST https://<host>/v1/devices/<id>/messages with the device key of the menuconfig, the payload
 * {"acao":"<acao>","nonce":"<16 hex>"}, and prints the HTTP code and the body (the device's answer, on a 200).
 *
 * One call at boot, once the board has an IP, and one more at each press of the button: never a call by itself. A
 * 503 (offline, busy), 424 (no answer from the device in time), 422 (the device's firmware serves no API) or 429 (the
 * key's limit) is printed and left to the person; the example never repeats a call on its own. After a 424, a 504 (the
 * api never sends one: it comes from the edge, a proxy that gave up waiting) or a failure of the network the request
 * may have run on the device: the next press sends the same nonce again, so the device can tell a repetition from a
 * new order (the gate answers "repetido"); after any other answer, the next press draws a new one.
 *
 * The key comes from the menuconfig (sdkconfig.local, which git ignores), never from the code, and is never printed. */

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "exemplo_wifi.h"

static const char *TAG = "api_chamada";

#if CONFIG_API_CHAMADA_WAIT_DELIVERED
#define WAIT "delivered"
#elif CONFIG_API_CHAMADA_WAIT_ACCEPTED
#define WAIT "accepted"
#else
#define WAIT "reply"
#endif

#define DEVICE_ID_LEN 26u
#define KEY_MAX 96u    /* bwd_ + 26 + _ + 43 = 74 characters */
#define BODY_MAX 4096u /* the largest message a device answers (scope §6.8): the API's ceiling too */

static EventGroupHandle_t s_net;
#define GOT_IP BIT0

/* What the response's headers said (the HTTP client's events run in the calling task). */
static struct {
    char retry_after[16];
    char content_type[48];
} s_hdr;

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    xEventGroupSetBits(s_net, GOT_IP);
}

static esp_err_t on_http(esp_http_client_event_t *e)
{
    if (e->event_id == HTTP_EVENT_ON_HEADER && e->header_key != NULL && e->header_value != NULL) {
        if (strcasecmp(e->header_key, "Retry-After") == 0) {
            snprintf(s_hdr.retry_after, sizeof s_hdr.retry_after, "%s", e->header_value);
        } else if (strcasecmp(e->header_key, "Content-Type") == 0) {
            snprintf(s_hdr.content_type, sizeof s_hdr.content_type, "%s", e->header_value);
        }
    }
    return ESP_OK;
}

/* The menuconfig's values, checked before any call: a device_id of 26 characters of base32 (it goes in the URL), a key
 * that looks like one (bwd_..., URL-safe characters only) and an "acao" that needs no escape in the JSON. */
static bool config_ok(void)
{
    const char *id = CONFIG_API_CHAMADA_DEVICE_ID, *key = CONFIG_API_CHAMADA_KEY, *acao = CONFIG_API_CHAMADA_ACAO;
    size_t i;
    bool ok = strlen(id) == DEVICE_ID_LEN && strncmp(key, "bwd_", 4) == 0 && strlen(key) < KEY_MAX &&
              acao[0] != '\0' && strlen(acao) <= 32u;
    for (i = 0; ok && id[i] != '\0'; i++) {
        ok = (id[i] >= 'a' && id[i] <= 'z') || (id[i] >= '2' && id[i] <= '7');
    }
    for (i = 0; ok && key[i] != '\0'; i++) {
        ok = isalnum((unsigned char)key[i]) || key[i] == '_' || key[i] == '-';
    }
    for (i = 0; ok && acao[i] != '\0'; i++) {
        ok = isalnum((unsigned char)acao[i]) || acao[i] == '_' || acao[i] == '-';
    }
    if (!ok) {
        ESP_LOGE(TAG, "menuconfig incompleto ou inválido: device_id (26 caracteres de base32), chave bwd_... e acao "
                      "(letras, dígitos, _ e -) em sdkconfig.local (README.md)");
    }
    return ok;
}

static void new_nonce(char out[17])
{
    static const char hex[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < 8u; i++) {
        uint8_t b = (uint8_t)esp_random(); /* the true RNG: the Wi-Fi is on */
        out[2 * i] = hex[b >> 4];
        out[2 * i + 1] = hex[b & 0x0Fu];
    }
    out[16] = '\0';
}

/* The body as text, with what is not printable ASCII as '.': the device's answer is the device's, never trusted. */
static void print_body(const char *body, int len)
{
    static char line[BODY_MAX + 1];
    int i;
    for (i = 0; i < len; i++) {
        line[i] = (body[i] >= 0x20 && body[i] < 0x7F) ? body[i] : '.';
    }
    line[len] = '\0';
    printf("corpo (%d B, %s): %s\n", len, s_hdr.content_type[0] != '\0' ? s_hdr.content_type : "sem Content-Type",
           line);
}

/* What each code means to the caller (the table of docs/api-de-dispositivos.md). True when the request may have run
 * on the device with no answer seen: the next call must send the same nonce. */
static bool explain(int status)
{
    switch (status) {
    case 200:
        printf("200: a placa respondeu (o corpo acima é a resposta dela)\n");
        return false;
    case 202:
        printf("202: entregue no nível pedido (wait=%s); a resposta da placa não vem\n", WAIT);
        return false;
    case 400:
        printf("400: pedido inválido (corpo vazio, wait ou timeout_ms fora da faixa)\n");
        return false;
    case 401:
        printf("401: chave recusada (ausente, malformada, vencida ou revogada)\n");
        return false;
    case 403:
        printf("403: a chave tem papel de leitor, que não manda mensagem\n");
        return false;
    case 404:
        printf("404: o dispositivo não existe, ou a chave não é dele\n");
        return false;
    case 413:
        printf("413: payload acima de 4 KB\n");
        return false;
    case 422:
        printf("422: o firmware da placa não atende a API (SDK anterior ao B18): grave nela um SDK novo\n");
        return false;
    case 429:
        printf("429: limite da chave ou cota do dispositivo; Retry-After: %s s. Nada foi repetido\n",
               s_hdr.retry_after[0] != '\0' ? s_hdr.retry_after : "?");
        return false;
    case 503:
        printf("503: placa offline ou com as sessões cheias (o corpo diz qual); Retry-After: %s. Nada foi repetido\n",
               s_hdr.retry_after[0] != '\0' ? s_hdr.retry_after : "?");
        return false;
    case 424:
        printf("424: a placa não respondeu no prazo; o pedido PODE ter sido executado. O próximo aperto manda o "
               "mesmo nonce, para a placa reconhecer a repetição\n");
        return true;
    case 504: /* the api never answers 504: this one is the edge's, and the request may have run all the same */
        printf("504: a borda desistiu de esperar (não é resposta da api); o pedido PODE ter sido executado. O "
               "próximo aperto manda o mesmo nonce, para a placa reconhecer a repetição\n");
        return true;
    default:
        printf("%d: código inesperado\n", status);
        return false;
    }
}

/* One call. Returns true when the request may have run with no answer seen (424, 504, or the network failed after
 * the request left). */
static bool call(const char *nonce)
{
    static char body[BODY_MAX + 1];
    char url[160], payload[96], auth[8 + KEY_MAX];
    int len, got = 0, status;
    bool maybe_ran;
    esp_err_t err;
    esp_http_client_handle_t h;
    esp_http_client_config_t cfg = {
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach, /* the IDF's bundle of roots: HTTPS only, checked */
        .timeout_ms = CONFIG_API_CHAMADA_TIMEOUT_MS + 5000, /* the cloud's wait plus the way there and back */
        .disable_auto_redirect = true,                       /* a redirect would take the key elsewhere */
        .user_agent = "api-chamada/0.1 (esp-idf)",
        .event_handler = on_http,
    };
    snprintf(url, sizeof url, "https://%s/v1/devices/%s/messages?wait=%s&timeout_ms=%d", CONFIG_API_CHAMADA_HOST,
             CONFIG_API_CHAMADA_DEVICE_ID, WAIT, CONFIG_API_CHAMADA_TIMEOUT_MS);
    cfg.url = url;
    len = snprintf(payload, sizeof payload, "{\"acao\":\"%s\",\"nonce\":\"%s\"}", CONFIG_API_CHAMADA_ACAO, nonce);
    memset(&s_hdr, 0, sizeof s_hdr);
    h = esp_http_client_init(&cfg);
    if (h == NULL) {
        ESP_LOGE(TAG, "esp_http_client_init falhou");
        return false;
    }
    snprintf(auth, sizeof auth, "Bearer %s", CONFIG_API_CHAMADA_KEY);
    esp_http_client_set_header(h, "Authorization", auth); /* copied by the client */
    memset(auth, 0, sizeof auth);
    esp_http_client_set_header(h, "Content-Type", "application/json");
    printf("POST /v1/devices/%s/messages?wait=%s: %s\n", CONFIG_API_CHAMADA_DEVICE_ID, WAIT, payload);

    err = esp_http_client_open(h, len);
    if (err != ESP_OK) { /* nothing went: no connection, or the TLS refused the server */
        printf("sem conexão com %s (%s): nada foi enviado\n", CONFIG_API_CHAMADA_HOST, esp_err_to_name(err));
        esp_http_client_cleanup(h);
        return false;
    }
    if (esp_http_client_write(h, payload, len) != len || esp_http_client_fetch_headers(h) < 0) {
        printf("a rede caiu depois do envio: o pedido PODE ter chegado. O próximo aperto manda o mesmo nonce\n");
        esp_http_client_cleanup(h);
        return true;
    }
    status = esp_http_client_get_status_code(h);
    while (got < (int)BODY_MAX) {
        int n = esp_http_client_read(h, body + got, (int)BODY_MAX - got);
        if (n <= 0) {
            break;
        }
        got += n;
    }
    printf("HTTP %d\n", status);
    print_body(body, got);
    maybe_ran = explain(status);
    esp_http_client_close(h);
    esp_http_client_cleanup(h); /* frees the headers, the key's copy included */
    return maybe_ran;
}

static bool button_pressed(void)
{
#if CONFIG_API_CHAMADA_BUTTON_GPIO >= 0
    if (gpio_get_level((gpio_num_t)CONFIG_API_CHAMADA_BUTTON_GPIO) != 0) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(30)); /* the bounce */
    if (gpio_get_level((gpio_num_t)CONFIG_API_CHAMADA_BUTTON_GPIO) != 0) {
        return false;
    }
    while (gpio_get_level((gpio_num_t)CONFIG_API_CHAMADA_BUTTON_GPIO) == 0) {
        vTaskDelay(pdMS_TO_TICKS(20)); /* one call per press: wait for the release */
    }
    return true;
#else
    return false;
#endif
}

/* The calls run in a task of their own: TLS needs a deeper stack than app_main's. */
static void app_task(void *arg)
{
    char nonce[17];
    bool repeat;
    (void)arg;
    xEventGroupWaitBits(s_net, GOT_IP, pdFALSE, pdTRUE, portMAX_DELAY);
    new_nonce(nonce);
    repeat = call(nonce);
    for (;;) {
        if (!button_pressed()) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        if (!repeat) {
            new_nonce(nonce);
        }
        repeat = call(nonce);
    }
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init(); /* the Wi-Fi keeps its calibration and network there */
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    /* The HTTP client prints the whole request at DEBUG ("Write header"), the Authorization line and so the key
     * included: held at INFO here, even in a build whose log level was raised to debug something else. */
    esp_log_level_set("HTTP_CLIENT", ESP_LOG_INFO);
    if (!config_ok()) {
        return;
    }
#if CONFIG_API_CHAMADA_BUTTON_GPIO >= 0
    {
        const gpio_config_t button = {.pin_bit_mask = 1ULL << CONFIG_API_CHAMADA_BUTTON_GPIO,
                                      .mode = GPIO_MODE_INPUT,
                                      .pull_up_en = GPIO_PULLUP_ENABLE};
        ESP_ERROR_CHECK(gpio_config(&button));
    }
#endif
    s_net = xEventGroupCreate();
    exemplo_wifi_start();
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL));
    {
        /* an IP that came before the handler above */
        esp_netif_ip_info_t ip;
        esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (sta != NULL && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr != 0) {
            xEventGroupSetBits(s_net, GOT_IP);
        }
    }
    xTaskCreate(app_task, "api_chamada", 8192, NULL, 5, NULL);
}

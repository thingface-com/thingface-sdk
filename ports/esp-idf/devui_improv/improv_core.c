/* The core of Improv shared by the serial (improv_serial.c) and an app's BLE (the LED example's improv_ble.c); scope
 * §6.11, Q16. Moved from the LED example into the SDK's devui_improv component on 25/11/2026 (D-C18 of the hub's proposal
 * 2026-11-25-dispositivos-da-comunidade). The redirect URL is
 * the base of the pairing page the cloud sent in the HELLO_ACK (kept by the SDK in its NVS) plus the code, as the
 * SDK's DEVUI_EV_PAIR_CODE gives it. Never a host of the firmware: with no base stored, no URL goes out (an empty
 * list). The current code itself (F2 T12.2, decision of 24/10) is kept here too, for the BLE's own characteristic. */

#include "improv_core.h"

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "devui/devui_conn.h" /* devui_pair_code_trusted: the SDK's own rule for the code's line */
#include "improv_proto.h"
#include "mbedtls/platform_util.h"

#define WIFI_WAIT_MS 20000 /* the Wi-Fi given by Improv has this long to give an IP */
/* the URL's waits (IMPROV_URL_WAIT_MS and the others) are in improv_proto.h, with the decision they feed */

static const char *TAG = "improv";
static EventGroupHandle_t bits;
#define BIT_IP 1
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static char url[DEVUI_IMPROV_URL_MAX + 1]; /* the URL of the last PAIR_CODE; "" = none */
static char code[9];                       /* the code of the last PAIR_CODE; "" = none */
static TickType_t code_end;                /* the tick its time ends */
static bool has_code;                      /* a PAIR_CODE came, with or without a URL */
/* PAIRED or devui_pair_begin said it has one (OWNED); a code, UNPAIRED or devui_pair_begin said it has none (NONE);
 * UNKNOWN from the boot until then */
static improv_owner_t owner = IMPROV_OWNER_UNKNOWN;
static bool online;                        /* between DEVUI_EV_ONLINE and DEVUI_EV_OFFLINE */
static TickType_t online_at;               /* the tick of the last ONLINE */
/* DEVUI_EV_PAIR_CODE_ACCEPTED came for the current code on this connection: the cloud has it (its CODE_ACK). Until then
 * (or, with a cloud that sends no CODE_ACK, until devui_pair_code_trusted's wait) no code goes to the BLE's
 * characteristic, and online no URL waits less than for it. */
static bool accepted;
/* A DEVUI_EV_PAIR_CODE_ACCEPTED came in this boot: this cloud sends CODE_ACK (P63), and the rule before it
 * (devui_pair_code_trusted) no longer applies. */
static bool cloud_acks;
static TickType_t code_at; /* the tick of the last PAIR_CODE */
/* One join at a time: both transports may ask (a phone over BLE while a PC holds the serial). */
static SemaphoreHandle_t join_lock;

bool improv_core_connected(void)
{
    return bits != NULL && (xEventGroupGetBits(bits) & BIT_IP) != 0;
}

void improv_core_set_owned(bool o)
{
    taskENTER_CRITICAL(&lock);
    owner = o ? IMPROV_OWNER_OWNED : IMPROV_OWNER_NONE;
    if (o) {
        has_code = accepted = false;
        url[0] = code[0] = '\0';
    }
    taskEXIT_CRITICAL(&lock);
}

improv_owner_t improv_core_owner(void)
{
    improv_owner_t o;
    taskENTER_CRITICAL(&lock);
    o = owner;
    taskEXIT_CRITICAL(&lock);
    return o;
}

/* Whether the current code is taken as one the cloud has (devui_pair_code_trusted), under the lock: its CODE_ACK, or
 * with a cloud that sends none, the wait online since the later of the ONLINE and the code. */
static bool trusted_locked(TickType_t now)
{
    TickType_t from = (int32_t)(code_at - online_at) > 0 ? code_at : online_at;
    return devui_pair_code_trusted(accepted, cloud_acks, (uint64_t)pdTICKS_TO_MS(now - from));
}

size_t improv_core_code(char out[9])
{
    size_t n = 0;
    taskENTER_CRITICAL(&lock);
    if (improv_code_given(owner == IMPROV_OWNER_OWNED, online, code[0] != '\0' && trusted_locked(xTaskGetTickCount()),
                          (uint32_t)xTaskGetTickCount(), (uint32_t)code_end)) {
        memcpy(out, code, sizeof code);
        n = strlen(out);
    }
    taskEXIT_CRITICAL(&lock);
    if (n == 0) {
        out[0] = '\0';
    }
    return n;
}

/* The redirect URL of the last code, or none without a base (Q16), to each result waiting; with none, the log says
 * why (improv_no_url), for the install page. */
static void url_answer(improv_link_t *l)
{
    char u[DEVUI_IMPROV_URL_MAX + 1];
    improv_no_url_t why;
    taskENTER_CRITICAL(&lock);
    memcpy(u, url, sizeof u);
    why = improv_no_url(owner, has_code);
    taskEXIT_CRITICAL(&lock);
    if (u[0] != '\0') {
        ESP_LOGI(TAG, "URL de redirecionamento: %s", u);
    } else {
        ESP_LOGI(TAG, "URL de redirecionamento: nenhuma %s", improv_no_url_text(why));
    }
    for (uint8_t cmd = 0; cmd < 8; cmd++) {
        if (l->pending & (1u << cmd)) {
            const char *list[1] = {u};
            l->result(cmd, list, u[0] != '\0' ? 1 : 0);
        }
    }
    l->pending = 0;
}

/* A request repeated while one waits gets the same single answer (ESP Web Tools repeats "current state" every second
 * until it has one). */
void improv_core_url_wait(improv_link_t *l, uint8_t cmd)
{
    if (l->pending == 0) {
        l->pending_since = xTaskGetTickCount();
        l->asked_here = false;
    }
    l->pending |= (uint8_t)(1u << (cmd & 7u));
}

/* When the results waiting get their URL (improv_url_step). Right after the Wi-Fi there is no code yet: the app asks
 * for one when the board comes online (main.c, DEVUI_EV_ONLINE), with the base the cloud sends, and the URL goes once
 * the SDK says the cloud has it (DEVUI_EV_PAIR_CODE_ACCEPTED), so the link pairs as soon as it is opened. Online with no
 * code IMPROV_ONLINE_GRACE_MS after the ONLINE, none is coming (an owner, or the app did not ask): no URL. Still offline
 * after IMPROV_URL_WAIT_MS, a code is asked for now (spec §6.4), with the stored base if there is one, and the app keeps
 * it (main.c); its event, or IMPROV_CODE_WAIT_MS, ends the wait. A code handed out offline stays valid at the
 * connection: the SDK hands out the earlier boot's code then, instead of a new one that would give way to it. */
void improv_core_url_poll(improv_link_t *l)
{
    improv_url_in_t in;
    TickType_t now = xTaskGetTickCount();
    esp_err_t r;
    if (l->pending == 0) {
        return;
    }
    taskENTER_CRITICAL(&lock);
    in.online = online;
    in.has_code = has_code;
    in.accepted = trusted_locked(now);
    in.since_online_ms = (uint32_t)pdTICKS_TO_MS(now - online_at);
    taskEXIT_CRITICAL(&lock);
    in.asked_here = l->asked_here;
    in.since_pending_ms = (uint32_t)pdTICKS_TO_MS(now - l->pending_since);
    switch (improv_url_step(&in)) {
    case IMPROV_URL_WAIT:
        break;
    case IMPROV_URL_ANSWER:
        url_answer(l);
        break;
    case IMPROV_URL_ASK:
        r = devui_pair_begin();
        l->asked_here = true;
        l->pending_since = now; /* from here, IMPROV_CODE_WAIT_MS for its event */
        if (r == DEVUI_ERR_HAS_OWNER) { /* offline: the SDK knows the owner from the NVS */
            improv_core_set_owned(true);
        }
        if (r != ESP_OK) {
            ESP_LOGI(TAG, "sem código de pareamento (%s): nenhuma URL", esp_err_to_name(r));
            url_answer(l);
        }
        break;
    }
}

/* With no BLE in the app (the default), no window: the app's BLE (the LED example's improv_ble.c) defines its own. */
__attribute__((weak)) bool improv_ble_in_window(void)
{
    return false;
}

/* Whether the BLE takes a Wi-Fi now (improv_ble_wifi_auth): in the window after the boot, always. After it, with the
 * owner still unknown (offline since the boot), devui_pair_begin tells it from the NVS: DEVUI_ERR_HAS_OWNER refuses;
 * ESP_OK (no owner; the code it makes is the one the URL would ask for anyway) takes it; the SDK stopped refuses. Under
 * join_lock, so one Wi-Fi at a time. */
static bool ble_authorized(void)
{
    esp_err_t r;
    switch (improv_ble_wifi_auth(improv_ble_in_window(), improv_core_owner())) {
    case IMPROV_AUTH_ALLOW:
        return true;
    case IMPROV_AUTH_REFUSE:
        return false;
    case IMPROV_AUTH_ASK:
        break;
    }
    r = devui_pair_begin();
    if (r == DEVUI_ERR_HAS_OWNER) {
        improv_core_set_owned(true);
        return false;
    }
    if (r != ESP_OK) {
        ESP_LOGW(TAG, "dono desconhecido (%s): Wi-Fi pelo BLE recusado", esp_err_to_name(r));
        return false;
    }
    improv_core_set_owned(false);
    return true;
}

uint8_t improv_core_join(const uint8_t *d, uint8_t len, bool ble, void (*on_provisioning)(void))
{
    wifi_config_t c = {0};
    size_t sl;
    uint8_t r = IMPROV_ERR_NONE;
    if (!improv_wifi_parse(d, len, c.sta.ssid, &sl, c.sta.password)) {
        return IMPROV_ERR_INVALID;
    }
    xSemaphoreTake(join_lock, portMAX_DELAY);
    if (ble && !ble_authorized()) {
        xSemaphoreGive(join_lock);
        mbedtls_platform_zeroize(&c, sizeof c); /* the password off the stack: the compiler may drop a memset */
        return IMPROV_ERR_NOT_AUTHORIZED;
    }
    if (on_provisioning != NULL) {
        on_provisioning();
    }
    ESP_LOGI(TAG, "Wi-Fi pelo Improv: %.*s", (int)sl, (const char *)c.sta.ssid);
    xEventGroupClearBits(bits, BIT_IP);
    (void)esp_wifi_disconnect(); /* wifi.c would join again after its wait; the call below joins at once */
    if (esp_wifi_set_config(WIFI_IF_STA, &c) != ESP_OK) {
        r = IMPROV_ERR_NO_CONNECT;
    } else {
        (void)esp_wifi_connect();
        if ((xEventGroupWaitBits(bits, BIT_IP, pdFALSE, pdTRUE, pdMS_TO_TICKS(WIFI_WAIT_MS)) & BIT_IP) == 0) {
            r = IMPROV_ERR_NO_CONNECT;
        }
    }
    xSemaphoreGive(join_lock);
    mbedtls_platform_zeroize(&c, sizeof c); /* the password off the stack: the compiler may drop a memset */
    return r;
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)data;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(bits, BIT_IP);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(bits, BIT_IP);
    }
}

void improv_core_on_event(const devui_event_t *ev)
{
    if (ev->type == DEVUI_EV_ONLINE || ev->type == DEVUI_EV_OFFLINE) {
        taskENTER_CRITICAL(&lock);
        online = ev->type == DEVUI_EV_ONLINE;
        online_at = xTaskGetTickCount();
        accepted = false; /* a code kept across connections is sent again on the new one, and accepted again */
        taskEXIT_CRITICAL(&lock);
    } else if (ev->type == DEVUI_EV_PAIR_CODE) {
        taskENTER_CRITICAL(&lock);
        has_code = true;
        code_at = xTaskGetTickCount();
        accepted = false; /* a new code (or the same one with its time settled): the cloud's word comes after */
        owner = IMPROV_OWNER_NONE; /* a code comes only with no owner */
        url[0] = code[0] = '\0';
        if (ev->pair_url != NULL && strlen(ev->pair_url) <= DEVUI_IMPROV_URL_MAX) {
            strcpy(url, ev->pair_url);
        }
        if (ev->pair_code != NULL && strlen(ev->pair_code) == 8) {
            memcpy(code, ev->pair_code, sizeof code);
            code_end = xTaskGetTickCount() + pdMS_TO_TICKS((uint32_t)ev->pair_ttl_s * 1000u);
        }
        taskEXIT_CRITICAL(&lock);
    } else if (ev->type == DEVUI_EV_PAIR_CODE_ACCEPTED) { /* the cloud has the code (its CODE_ACK) */
        taskENTER_CRITICAL(&lock);
        if (ev->pair_code != NULL && code[0] != '\0' && strcmp(ev->pair_code, code) == 0) {
            accepted = cloud_acks = true;
            code_end = xTaskGetTickCount() + pdMS_TO_TICKS((uint32_t)ev->pair_ttl_s * 1000u);
        }
        taskEXIT_CRITICAL(&lock);
    } else if (ev->type == DEVUI_EV_PAIRED) { /* the code was used: no URL nor code to give any more */
        improv_core_set_owned(true);
    } else if (ev->type == DEVUI_EV_UNPAIRED) { /* back to the limbo: a new code comes at the next connection */
        improv_core_set_owned(false);
    }
}

void improv_core_start(void)
{
    if (bits != NULL) {
        return;
    }
    bits = xEventGroupCreate();
    join_lock = xSemaphoreCreateMutex();
    (void)esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL);
    (void)esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_ip, NULL);
}


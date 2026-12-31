/* The Arduino layer (arduino/src/DevUI.cpp) built with DEVUI_ARDUINO_SERIAL=0, on the PC against fakes of the SDK and
 * of the serial (tests/arduino/stub), as test_arduino.cpp does it with the serial on. The flag is for a board whose UART0
 * TX pin drives something else (the relay on the TX of an ESP32-2432S028): a Serial.begin there hands the pin back to
 * the UART, and each line toggles the relay. What it must hold:
 *   - begin never calls Serial.begin, and nothing the shell does writes to the serial: the pairing (the code's line of
 *     the port, the link, the button, paired, unpaired), a start refused, an exception of the app's callback, and the
 *     warnings of the key's place (scope §6.12), which go to the serial otherwise;
 *   - the pairing still runs: devui_pair_begin once per limbo, again after UNPAIRED;
 *   - the app still gets every event, the pairing code with its URL included, to show it its own way.
 * A control: the same file with the flag at 1 (test_arduino_quiet_control) must fail the first checks, or the test
 * proves nothing. */

#include <Arduino.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "DevUI.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "nvs.h"

extern "C" void devui_arduino_pair_line(const char *line);
extern "C" void devui_arduino_info_line(const char *line);

static int failures;

#define CHECK(cond) check((cond), #cond, __LINE__)
static void check(bool cond, const char *what, int line)
{
    std::printf("%s  linha %d: %s\n", cond ? "ok     " : "FALHOU ", line, what);
    if (!cond) {
        failures++;
    }
}

/* ---- the serial ---- */
SerialStub Serial;

void SerialStub::begin(unsigned long b)
{
    baud = b;
    begins++;
}

SerialStub::operator bool() const
{
    return begins > 0;
}

int SerialStub::printf(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    out += buf;
    return n;
}

const char *esp_err_to_name(esp_err_t code)
{
    return code == ESP_ERR_INVALID_STATE ? "ESP_ERR_INVALID_STATE" : "OUTRO";
}

void esp_log_level_set(const char *, esp_log_level_t) {}

/* ---- the SDK ---- */
static struct {
    devui_err_t start_rc, pair_rc;
    int starts, pair_begins;
    void (*ev_cb)(const devui_event_t *, void *);
    void *ev_ctx;
} f;

/* the key's place: no partition `devui` and no key in the nvs, so a start that makes the key is the case the shell warns
 * about on the serial (warnNewIdentity) */
static bool key_in_nvs;

extern "C" {
devui_err_t devui_start(const devui_config_t *)
{
    f.starts++;
    if (f.start_rc == ESP_OK) {
        key_in_nvs = true;
    }
    return f.start_rc;
}
devui_err_t devui_stop(void)
{
    return ESP_OK;
}
void devui_on_message(void (*)(const devui_msg_t *, void *), void *) {}
void devui_on_event(void (*cb)(const devui_event_t *ev, void *ctx), void *ctx)
{
    f.ev_cb = cb;
    f.ev_ctx = ctx;
}
devui_err_t devui_send(uint16_t, const void *, size_t, uint32_t)
{
    return ESP_OK;
}
devui_err_t devui_reply(const devui_msg_t *, const void *, size_t)
{
    return ESP_OK;
}
devui_err_t devui_reply_read_only(const devui_msg_t *, const void *, size_t)
{
    return ESP_OK;
}
devui_err_t devui_session_info(uint16_t, devui_session_info_t *)
{
    return ESP_OK;
}
devui_status_t devui_status(void)
{
    return DEVUI_STATUS_CONNECTING;
}
devui_err_t devui_pair_begin(void)
{
    f.pair_begins++;
    return f.pair_rc;
}
devui_err_t devui_pair_confirm(void)
{
    return ESP_OK;
}
devui_err_t devui_factory_reset(void)
{
    return ESP_OK;
}
devui_err_t devui_local(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_local_secret(char *, size_t)
{
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_local_secret_renew(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_audit(const char *)
{
    return ESP_OK;
}
devui_err_t devui_notify(const char *, uint8_t, uint8_t, const char *)
{
    return ESP_OK;
}
devui_err_t devui_alarms_set(uint16_t, const char *, bool (*)(uint16_t, devui_alarm_t *, void *),
                             void (*)(const devui_alarms_result_t *, void *), void *)
{
    return ESP_OK;
}
devui_err_t devui_alarms_get(void (*)(const devui_alarms_result_t *, void *), void *)
{
    return ESP_OK;
}
devui_err_t devui_session_close(uint16_t, uint16_t)
{
    return ESP_OK;
}
devui_err_t devui_vault_psk_text(char *out, size_t)
{
    out[0] = '\0';
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_vault_reset(bool)
{
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_vault_enroll(bool)
{
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_call(const char *, const void *, size_t, uint32_t, void (*)(const devui_call_result_t *, void *),
                       void *)
{
    return ESP_OK;
}
devui_err_t devui_fetch(const devui_fetch_request_t *, void (*)(const devui_fetch_event_t *, void *), void *)
{
    return ESP_OK;
}
devui_err_t devui_fetch_get(const char *, const uint8_t *, uint32_t, void (*)(const devui_fetch_event_t *, void *), void *)
{
    return ESP_OK;
}
devui_err_t devui_db_request(uint8_t, const char *, const char *, const char *,
                             void (*)(const devui_db_result_t *, void *), void *)
{
    return ESP_OK;
}
devui_err_t devui_db_insert(uint8_t, const char *, const char *, void (*)(const devui_db_result_t *, void *), void *)
{
    return ESP_OK;
}
devui_err_t devui_db_update(uint8_t, const char *, const char *, const char *,
                            void (*)(const devui_db_result_t *, void *), void *)
{
    return ESP_OK;
}
devui_err_t devui_db_delete(uint8_t, const char *, const char *, void (*)(const devui_db_result_t *, void *), void *)
{
    return ESP_OK;
}
devui_err_t devui_db_find(uint8_t, const char *, const char *, void (*)(const devui_db_result_t *, void *), void *)
{
    return ESP_OK;
}
devui_err_t devui_db_aggregate(uint8_t, const char *, const char *, void (*)(const devui_db_result_t *, void *),
                               void *)
{
    return ESP_OK;
}
devui_err_t devui_publish(const devui_contract_t *, const void *)
{
    return ESP_OK;
}
int64_t devui_time_ms(void)
{
    return 0;
}
devui_err_t devui_history_status(devui_history_status_t *)
{
    return ESP_OK;
}
devui_err_t devui_history_flush(uint32_t)
{
    return ESP_OK;
}
devui_err_t devui_history_give(uint32_t, const void *, size_t, size_t *)
{
    return ESP_OK;
}
devui_err_t devui_get_prefs(devui_prefs_t *)
{
    return ESP_OK;
}
devui_err_t devui_db_queue(uint8_t, uint16_t, size_t)
{
    return ESP_OK;
}
devui_err_t devui_trust_order_local(const uint8_t *, size_t)
{
    return ESP_OK;
}
const char *devui_device_id(void)
{
    return "ABCDEFGHJKMNPQRSTVWXYZ0123";
}

const esp_partition_t *esp_partition_find_first(esp_partition_type_t, esp_partition_subtype_t, const char *)
{
    return nullptr; /* the core's default table: no `devui` */
}
esp_err_t nvs_open(const char *name, nvs_open_mode_t, nvs_handle_t *out_handle)
{
    if (std::strcmp(name, "devui") != 0 || !key_in_nvs) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    *out_handle = 7;
    return ESP_OK;
}
esp_err_t nvs_flash_init_partition(const char *)
{
    return ESP_ERR_NOT_FOUND;
}
esp_err_t nvs_open_from_partition(const char *, const char *, nvs_open_mode_t, nvs_handle_t *)
{
    return ESP_ERR_NVS_PART_NOT_FOUND;
}
esp_err_t nvs_get_blob(nvs_handle_t, const char *, void *, size_t *length)
{
    *length = 32;
    return ESP_OK;
}
void nvs_close(nvs_handle_t) {}
}

/* ---- the app ---- */
static std::vector<int> app_events;
static std::string app_code, app_url;
static bool app_throws;
static void app_event(const devui_event_t *ev, void *)
{
    app_events.push_back((int)ev->type);
    if (ev->type == DEVUI_EV_PAIR_CODE) {
        app_code = ev->pair_code != nullptr ? ev->pair_code : "";
        app_url = ev->pair_url != nullptr ? ev->pair_url : "";
    }
    if (app_throws) {
        throw std::runtime_error("do app");
    }
}

static void event(devui_event_type_t type)
{
    devui_event_t ev = {};
    ev.type = type;
    f.ev_cb(&ev, f.ev_ctx);
}

static const unsigned char bundle[7] = {'D', 'V', 'U', '1', 0, 0, 0};
static const unsigned char manifest[5] = {'{', '}', 0, 0, 0};

int main()
{
    const DevUIBundle ui = {bundle, sizeof bundle, manifest, sizeof manifest, nullptr};
    DevUI.onEvent(app_event);

    /* a start refused: says nothing (with the serial on, "DevUI: devui_start: ..." goes there) */
    f.start_rc = ESP_ERR_INVALID_STATE;
    CHECK(DevUI.begin(ui) == ESP_ERR_INVALID_STATE);
    CHECK(Serial.begins == 0);
    CHECK(Serial.out.empty());

    /* the start that makes the key in the common nvs: the warning of §6.12 stays off the serial too */
    f.start_rc = ESP_OK;
    CHECK(DevUI.begin(ui) == ESP_OK);
    CHECK(f.starts == 2);
    CHECK(Serial.begins == 0);
    CHECK(Serial.out.empty());

    /* online in the limbo: the shell still asks for the code, once */
    event(DEVUI_EV_ONLINE);
    event(DEVUI_EV_ONLINE);
    CHECK(f.pair_begins == 1);

    /* the code: the app gets it with its URL; the serial gets nothing, nor the port's contract line */
    devui_event_t ev = {};
    ev.type = DEVUI_EV_PAIR_CODE;
    ev.pair_code = "7K3M9QXZ";
    ev.pair_url = "https://app.example/p?c=7K3M9QXZ";
    ev.pair_ttl_s = 598;
    f.ev_cb(&ev, f.ev_ctx);
    devui_arduino_pair_line("pair code 7K3M-9QXZ ttl=598");
    devui_arduino_info_line("ordens: tratador ligado");
    CHECK(app_code == "7K3M9QXZ");
    CHECK(app_url == "https://app.example/p?c=7K3M9QXZ");
    CHECK(Serial.out.empty());

    /* the button, paired, unpaired (a new code at the next ONLINE), an exception of the app: none on the serial */
    ev = {};
    ev.type = DEVUI_EV_PAIR_BUTTON;
    ev.pair_ttl_s = 30;
    f.ev_cb(&ev, f.ev_ctx);
    event(DEVUI_EV_PAIRED);
    event(DEVUI_EV_UNPAIRED);
    event(DEVUI_EV_ONLINE);
    CHECK(f.pair_begins == 2);
    app_throws = true;
    event(DEVUI_EV_OFFLINE);
    app_throws = false;
    f.pair_rc = ESP_ERR_INVALID_STATE; /* a pair_begin refused: told on the serial otherwise */
    event(DEVUI_EV_UNPAIRED);
    event(DEVUI_EV_ONLINE);
    CHECK(Serial.begins == 0);
    CHECK(Serial.out.empty());

    /* every event reached the app, in order */
    const std::vector<int> want = {DEVUI_EV_ONLINE,   DEVUI_EV_ONLINE,   DEVUI_EV_PAIR_CODE, DEVUI_EV_PAIR_BUTTON,
                                   DEVUI_EV_PAIRED,   DEVUI_EV_UNPAIRED, DEVUI_EV_ONLINE,    DEVUI_EV_OFFLINE,
                                   DEVUI_EV_UNPAIRED, DEVUI_EV_ONLINE};
    CHECK(app_events == want);

    std::printf("%s: %d falha(s)\n", failures == 0 ? "OK" : "FALHOU", failures);
    return failures == 0 ? 0 : 1;
}

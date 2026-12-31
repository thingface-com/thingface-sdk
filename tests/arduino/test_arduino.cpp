/* F2 T11.1: the Arduino layer (arduino/src/DevUI.cpp) on the PC, against fakes of the SDK (the functions of devui.h)
 * and of the serial and the Wi-Fi (tests/arduino/stub), with the hello world of scope §6.3 (hello_ino.cpp, the very
 * file arduino/examples/Hello/Hello.ino) run through it:
 *   - the hello world: the Wi-Fi before the SDK, the callbacks set before devui_start, DEVUI_CONFIG_DEFAULT() with the
 *     bundle of devui_bundle.h, the serial started, and the echo to every tab;
 *   - the pairing code on the serial: devui_pair_begin once per limbo, again after UNPAIRED or a new begin, never
 *     again with an owner; the event gives the URL only, and the core's line "devui: pair code XXXX-XXXX ttl=NNN"
 *     comes from the port's log (devui_arduino_pair_line);
 *   - the app's events after the shell's own, with the app's context;
 *   - every other method is its function of devui.h, with the same arguments and result;
 *   - the app's callbacks as devui.h promises them (review of T11.1, with real threads): swapped from another task,
 *     onMessage and onEvent return only once the earlier callback is no longer running, and at once from inside a
 *     callback; an exception of the app's callback never crosses the C of the SDK; the SDK holds no pointer to a
 *     DevUIClass (one destroyed while the SDK runs is never called); a begin refused leaves the pairing as it was;
 *   - the warning of scope §6.12 (F2 T11.3): with no partition `devui` and no key in the nvs, begin tells the serial the
 *     identity is new once devui_start made the key, never when the start failed, the key was there or the table has
 *     the partition, and it never reads the key's bytes; it also says that an upload with the core's default table
 *     erases the identity a board had in the SDK's table (review of F0 T7.14);
 *   - the inverse (review of F0 T7.14): the table has `devui` with no key and the common nvs has one: begin tells the
 *     identity is new and the old key was left in the nvs, once devui_start made the key in `devui`; never on a first
 *     boot with the SDK's table (no key anywhere), with the key in `devui`, when `devui` does not initialize, or when
 *     the start failed.
 * A method renamed in DevUI.h breaks this build (the control of T11.1). A hang is a failure: the waits have a
 * deadline and the test exits. */

#include <Arduino.h>
#include <WiFi.h>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "DevUI.h"
#include "devui_bundle.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "nvs.h"

void setup(); /* the sketch's (hello_ino.cpp) */
extern "C" void devui_arduino_pair_line(const char *line); /* DevUI.cpp: the core's pairing line */
void loop();

const unsigned char devui_bundle_data[7] = {'D', 'V', 'U', '1', 0, 0, 0}; /* tests/arduino/stub/devui_bundle.h */
const unsigned char devui_manifest_data[5] = {'{', '}', 0, 0, 0};

static int failures;
static int step; /* the order of the calls, across the fakes */

#define CHECK(cond) check((cond), #cond, __LINE__)
static void check(bool cond, const char *what, int line)
{
    std::printf("%s  linha %d: %s\n", cond ? "ok     " : "FALHOU ", line, what);
    if (!cond) {
        failures++;
    }
}

/* ---- the serial and the Wi-Fi ---- */
SerialStub Serial;
WiFiStub WiFi;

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
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    out += buf;
    return n;
}

void WiFiStub::begin(const char *s, const char *p)
{
    ssid = s;
    password = p;
    step = ++::step;
}

const char *esp_err_to_name(esp_err_t code)
{
    return code == ESP_ERR_INVALID_STATE ? "ESP_ERR_INVALID_STATE" : "OUTRO";
}

static std::vector<std::string> log_levels;
void esp_log_level_set(const char *tag, esp_log_level_t level)
{
    log_levels.push_back(std::string(tag) + "=" + std::to_string((int)level));
}

/* ---- the SDK ---- */
static struct {
    int starts, start_step, stops, pair_begins, pair_confirms, resets, locals, statuses, infos, replies, replies_read_only;
    const uint8_t *order;
    size_t order_len;
    const char *audit_text;
    const char *notify_text, *notify_route;
    uint8_t notify_kind, notify_level;
    uint16_t alarms_n;
    const char *alarms_tag;
    bool (*alarms_one)(uint16_t i, devui_alarm_t *out, void *ctx);
    void (*alarms_cb)(const devui_alarms_result_t *r, void *ctx);
    void *alarms_ctx;
    uint16_t close_session, close_reason;
    /* devui_call (F3 B18 stage 4) */
    const char *call_alias;
    const void *call_data;
    size_t call_len;
    uint32_t call_timeout;
    void (*call_cb)(const devui_call_result_t *, void *);
    void *call_ctx;
    /* devui_db_* (P82, T17.3) */
    uint8_t db_scope, db_where;
    const char *db_op, *db_table, *db_query, *db_id;
    void (*db_cb)(const devui_db_result_t *, void *);
    void *db_ctx;
    /* devui_fetch (spec §13o): the request as the method built it */
    devui_fetch_request_t fetch_q;
    void (*fetch_cb)(const devui_fetch_event_t *, void *);
    void *fetch_ctx;
    uint16_t db_max_records;
    size_t db_max_bytes;
    /* devui_publish, devui_history_* (P95) */
    const devui_contract_t *contract;
    const void *state;
    devui_history_status_t *history_out;
    uint32_t flush_ms, give_id;
    const void *give_records;
    size_t give_len;
    size_t *give_used;
    /* devui_get_prefs (P83) */
    devui_prefs_t *prefs_out;
    devui_err_t start_rc, pair_rc, rc;
    devui_config_t cfg;
    bool msg_cb_at_start, ev_cb_at_start;
    void (*msg_cb)(const devui_msg_t *, void *);
    void *msg_ctx;
    void (*ev_cb)(const devui_event_t *, void *);
    void *ev_ctx;
    int sends;
    uint16_t send_session;
    const void *send_data;
    size_t send_len;
    uint32_t send_flags;
    const devui_msg_t *reply_req;
    uint16_t info_session;
    devui_session_info_t *info_out;
    size_t serial_at_start;
} f;

/* ---- the key's NVS and the partition table (scope §6.12): by default the key is there, as after the first boot ---- */
static struct {
    bool part_devui;      /* the table has the key's own partition */
    bool ns, key;         /* the namespace "devui" and its blob "key" in the common nvs */
    esp_err_t open_rc;    /* an error of nvs_open other than the namespace missing */
    int probes, opens, closes;
    bool bytes_read;      /* nvs_get_blob asked for the key's bytes */
    bool part_key;        /* the namespace "devui" and its key in the partition `devui` */
    esp_err_t init_rc;    /* nvs_flash_init_partition("devui") */
    bool part_inited;
} nvs = {false, true, true, ESP_OK, 0, 0, 0, false, false, ESP_OK, false};
static const char partition_devui_mark = 0; /* any non-null pointer: the partition found */

/* what `devui contract gen` writes for a contract, less the contract */
struct TestState {
    int value;
};
static const devui_contract_t test_contract = {};
template <> struct devui_contract_of<TestState> {
    static const devui_contract_t *get() { return &test_contract; }
};

extern "C" {
devui_err_t devui_start(const devui_config_t *cfg)
{
    f.starts++;
    f.start_step = ++step;
    f.cfg = *cfg;
    f.msg_cb_at_start = f.msg_cb != nullptr;
    f.ev_cb_at_start = f.ev_cb != nullptr;
    f.serial_at_start = Serial.out.size();
    if (f.start_rc == ESP_OK) { /* the port's load_or_create_key: the key is born in devui_start, or the start fails */
        if (nvs.part_devui) {     /* open_nvs: the partition `devui` when the table has it */
            nvs.part_key = true;
        } else {
            nvs.ns = nvs.key = true;
        }
    }
    return f.start_rc;
}
devui_err_t devui_stop(void)
{
    f.stops++;
    return f.rc;
}
void devui_on_message(void (*cb)(const devui_msg_t *m, void *ctx), void *ctx)
{
    f.msg_cb = cb;
    f.msg_ctx = ctx;
}
void devui_on_event(void (*cb)(const devui_event_t *ev, void *ctx), void *ctx)
{
    f.ev_cb = cb;
    f.ev_ctx = ctx;
}
devui_err_t devui_send(uint16_t session, const void *data, size_t len, uint32_t flags)
{
    f.sends++;
    f.send_session = session, f.send_data = data, f.send_len = len, f.send_flags = flags;
    return f.rc;
}
devui_err_t devui_reply(const devui_msg_t *req, const void *data, size_t len)
{
    f.replies++;
    f.reply_req = req, f.send_data = data, f.send_len = len;
    return f.rc;
}
devui_err_t devui_reply_read_only(const devui_msg_t *req, const void *data, size_t len)
{
    f.replies_read_only++;
    f.reply_req = req, f.send_data = data, f.send_len = len;
    return f.rc;
}
devui_err_t devui_session_info(uint16_t session, devui_session_info_t *out)
{
    f.infos++;
    f.info_session = session, f.info_out = out;
    return f.rc;
}
devui_status_t devui_status(void)
{
    f.statuses++;
    return DEVUI_STATUS_CONNECTING;
}
devui_err_t devui_pair_begin(void)
{
    f.pair_begins++;
    return f.pair_rc;
}
devui_err_t devui_pair_confirm(void)
{
    f.pair_confirms++;
    return f.rc;
}
devui_err_t devui_factory_reset(void)
{
    f.resets++;
    return f.rc;
}
devui_err_t devui_local(void)
{
    f.locals++;
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_local_secret(char *out, size_t size)
{
    (void)out;
    (void)size;
    f.locals++;
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_local_secret_renew(void)
{
    f.locals++;
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_audit(const char *text)
{
    f.audit_text = text;
    return f.rc;
}
devui_err_t devui_notify(const char *text, uint8_t kind, uint8_t level, const char *route)
{
    f.notify_text = text;
    f.notify_kind = kind;
    f.notify_level = level;
    f.notify_route = route;
    return f.rc;
}
devui_err_t devui_alarms_set(uint16_t n, const char *tag, bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx),
                             void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx)
{
    f.alarms_n = n;
    f.alarms_tag = tag;
    f.alarms_one = alarm;
    f.alarms_cb = cb;
    f.alarms_ctx = ctx;
    return f.rc;
}
devui_err_t devui_alarms_get(void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx)
{
    f.alarms_n = 0xFFFF;
    f.alarms_cb = cb;
    f.alarms_ctx = ctx;
    return f.rc;
}
devui_err_t devui_session_close(uint16_t session, uint16_t reason)
{
    f.close_session = session;
    f.close_reason = reason;
    return f.rc;
}
devui_err_t devui_vault_psk_text(char *out, size_t size)
{
    (void)size;
    out[0] = '\0';
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_vault_reset(bool new_psk)
{
    (void)new_psk;
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_vault_enroll(bool open)
{
    (void)open;
    return ESP_ERR_NOT_SUPPORTED;
}
devui_err_t devui_call(const char *alias, const void *data, size_t len, uint32_t timeout_ms,
                       void (*cb)(const devui_call_result_t *r, void *ctx), void *ctx)
{
    f.call_alias = alias;
    f.call_data = data;
    f.call_len = len;
    f.call_timeout = timeout_ms;
    f.call_cb = cb;
    f.call_ctx = ctx;
    return f.rc;
}
static void call_result(const devui_call_result_t *r, void *ctx)
{
    (void)r;
    (void)ctx;
}

/* the simple database (P82, T17.3): the shell passes each call through */
devui_err_t devui_fetch(const devui_fetch_request_t *req, void (*cb)(const devui_fetch_event_t *e, void *ctx), void *ctx)
{
    f.fetch_q = *req;
    f.fetch_cb = cb;
    f.fetch_ctx = ctx;
    return f.rc;
}

devui_err_t devui_fetch_get(const char *url, const uint8_t *tag, uint32_t max,
                            void (*cb)(const devui_fetch_event_t *e, void *ctx), void *ctx)
{
    devui_fetch_request_t q = {};
    q.url = url;
    q.method = DEVUI_FETCH_GET;
    q.tag = tag;
    q.max = max;
    return devui_fetch(&q, cb, ctx);
}

devui_err_t devui_db_request(uint8_t scope, const char *op, const char *table, const char *query,
                             void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    f.db_scope = scope;
    f.db_op = op;
    f.db_table = table;
    f.db_query = query;
    f.db_cb = cb;
    f.db_ctx = ctx;
    return f.rc;
}
devui_err_t devui_db_insert(uint8_t scope, const char *table, const char *record,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return devui_db_request(scope, "insert", table, record, cb, ctx);
}
devui_err_t devui_db_update(uint8_t scope, const char *table, const char *id, const char *set,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    f.db_id = id;
    return devui_db_request(scope, "update", table, set, cb, ctx);
}
devui_err_t devui_db_delete(uint8_t scope, const char *table, const char *id,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    f.db_id = id;
    return devui_db_request(scope, "delete", table, nullptr, cb, ctx);
}
devui_err_t devui_db_find(uint8_t scope, const char *table, const char *query,
                          void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return devui_db_request(scope, "find", table, query, cb, ctx);
}
devui_err_t devui_db_aggregate(uint8_t scope, const char *table, const char *query,
                               void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return devui_db_request(scope, "aggregate", table, query, cb, ctx);
}
devui_err_t devui_publish(const devui_contract_t *contract, const void *state)
{
    f.contract = contract;
    f.state = state;
    return f.rc;
}
int64_t devui_time_ms(void)
{
    return 1798340174454;
}
devui_err_t devui_history_status(devui_history_status_t *out)
{
    f.history_out = out;
    return f.rc;
}
devui_err_t devui_history_flush(uint32_t timeout_ms)
{
    f.flush_ms = timeout_ms;
    return f.rc;
}
devui_err_t devui_history_give(uint32_t id, const void *records, size_t len, size_t *used)
{
    f.give_id = id;
    f.give_records = records;
    f.give_len = len;
    f.give_used = used;
    return f.rc;
}
devui_err_t devui_get_prefs(devui_prefs_t *out)
{
    f.prefs_out = out;
    return f.rc;
}
devui_err_t devui_db_queue(uint8_t where, uint16_t max_records, size_t max_bytes)
{
    f.db_where = where;
    f.db_max_records = max_records;
    f.db_max_bytes = max_bytes;
    return f.rc;
}
static void fetch_event(const devui_fetch_event_t *e, void *ctx)
{
    (void)e;
    (void)ctx;
}

static void db_result(const devui_db_result_t *r, void *ctx)
{
    (void)r;
    (void)ctx;
}
devui_err_t devui_trust_order_local(const uint8_t *order, size_t len)
{
    f.order = order;
    f.order_len = len;
    return f.rc;
}
const char *devui_device_id(void)
{
    return "ABCDEFGHJKMNPQRSTVWXYZ0123";
}

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                                const char *label)
{
    nvs.probes++;
    bool hit = nvs.part_devui && type == ESP_PARTITION_TYPE_DATA && subtype == ESP_PARTITION_SUBTYPE_DATA_NVS &&
               label != nullptr && std::strcmp(label, "devui") == 0;
    return hit ? reinterpret_cast<const esp_partition_t *>(&partition_devui_mark) : nullptr;
}
esp_err_t nvs_open(const char *name, nvs_open_mode_t open_mode, nvs_handle_t *out_handle)
{
    if (nvs.open_rc != ESP_OK) {
        return nvs.open_rc;
    }
    if (std::strcmp(name, "devui") != 0 || open_mode != NVS_READONLY || !nvs.ns) {
        return ESP_ERR_NVS_NOT_FOUND; /* read only: a namespace that does not exist is not created */
    }
    nvs.opens++;
    *out_handle = 7;
    return ESP_OK;
}
esp_err_t nvs_flash_init_partition(const char *partition_label)
{
    if (!nvs.part_devui || std::strcmp(partition_label, "devui") != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    nvs.part_inited = nvs.init_rc == ESP_OK;
    return nvs.init_rc;
}
esp_err_t nvs_open_from_partition(const char *part_name, const char *namespace_name, nvs_open_mode_t open_mode,
                                  nvs_handle_t *out_handle)
{
    if (std::strcmp(part_name, "devui") != 0 || !nvs.part_inited) {
        return ESP_ERR_NVS_PART_NOT_FOUND; /* a partition never initialized */
    }
    if (std::strcmp(namespace_name, "devui") != 0 || open_mode != NVS_READONLY || !nvs.part_key) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    nvs.opens++;
    *out_handle = 8;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out_value, size_t *length)
{
    nvs.bytes_read = nvs.bytes_read || out_value != nullptr;
    bool there = handle == 7 ? nvs.key : handle == 8 ? nvs.part_key : false;
    if (std::strcmp(key, "key") != 0 || !there) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    *length = 32;
    return ESP_OK;
}
void nvs_close(nvs_handle_t handle)
{
    nvs.closes += handle == 7 || handle == 8 ? 1 : 0;
}
}

static void event(devui_event_type_t type)
{
    devui_event_t ev = {};
    ev.type = type;
    f.ev_cb(&ev, f.ev_ctx);
}

/* ---- the app's events ---- */
static std::vector<int> app_events;
static void *app_ctx_seen;
static size_t serial_at_app; /* the serial's length when the app saw the event: the shell's line came before */
static void app_event(const devui_event_t *ev, void *ctx)
{
    app_events.push_back((int)ev->type);
    app_ctx_seen = ctx;
    serial_at_app = Serial.out.size();
}

/* ---- the app's messages ---- */
static int msg_calls;
static void *msg_ctx_seen;
static void msg_seen(const devui_msg_t *, void *ctx)
{
    msg_calls++;
    msg_ctx_seen = ctx;
}

/* the SDK's task delivering a message, as devui_esp.c does: whatever the shell gave devui_on_message, if anything */
static void deliver_msg()
{
    static const uint8_t data[] = {'x'};
    devui_msg_t m = {};
    m.session = 1, m.data = data, m.len = sizeof data;
    if (f.msg_cb != nullptr) {
        f.msg_cb(&m, f.msg_ctx);
    }
}

static void deliver_ev(devui_event_type_t type)
{
    devui_event_t ev = {};
    ev.type = type;
    if (f.ev_cb != nullptr) {
        f.ev_cb(&ev, f.ev_ctx);
    }
}

/* A wait with a deadline: a hang fails the test instead of holding ctest. */
template <typename Pred> static bool wait_for(Pred pred, int ms)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!pred()) {
        if (std::chrono::steady_clock::now() > end) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

static void hang(int line)
{
    std::printf("FALHOU  linha %d: travou (prazo vencido)\n", line);
    std::fflush(stdout);
    std::_Exit(1);
}

static void test_hello()
{
    std::printf("-- o olá do §6.3 (Hello.ino)\n");
    setup();
    loop();
    CHECK(WiFi.ssid == "rede" && WiFi.password == "senha");
    CHECK(f.starts == 1);
    CHECK(WiFi.step != 0 && WiFi.step < f.start_step); /* the Wi-Fi first: the key is born with the radio on */
    CHECK(f.msg_cb_at_start && f.ev_cb_at_start);     /* both callbacks before devui_start */
    CHECK(Serial.begins == 1 && Serial.baud == 115200);
    /* the production's endpoint since the 0.6.1 (TM.8): gw-v1.thingface.com */
    CHECK(f.cfg.host != nullptr && std::strcmp(f.cfg.host, DEVUI_RELEASE_HOST) == 0 && f.cfg.port == 443);
    CHECK(f.cfg.ca_pem == nullptr && f.cfg.project_key == nullptr && f.cfg.options == 0);
    CHECK(f.cfg.bundle == devui_bundle_data && f.cfg.bundle_size == sizeof devui_bundle_data);
    CHECK(f.cfg.manifest == devui_manifest_data && f.cfg.manifest_size == sizeof devui_manifest_data);
    /* 1.1.0: the sketch says its firmware's version (a production package requires it) */
    CHECK(f.cfg.fw_version != nullptr && std::strcmp(f.cfg.fw_version, "1.0.0") == 0);
    CHECK(f.cfg.provision_token == nullptr && f.cfg.bundle_sig == nullptr && f.cfg.bundle_sig_size == 0);
    CHECK(log_levels.size() == 1 && log_levels[0] == "devui=" + std::to_string((int)ESP_LOG_WARN));

    static const uint8_t text[] = {'o', 'l', 0xc3, 0xa1};
    devui_msg_t m = {};
    m.session = 7, m.id = 3, m.flags = DEVUI_TEXT, m.data = text, m.len = sizeof text;
    f.msg_cb(&m, f.msg_ctx);
    /* the echo of §6.3: to every tab, the same bytes, no flags (DevUI.send's default) */
    CHECK(f.sends == 1 && f.send_session == DEVUI_ALL && f.send_data == text && f.send_len == sizeof text);
    CHECK(f.send_flags == 0);
}

static void test_pairing()
{
    std::printf("-- o código de pareamento na serial\n");
    f.pair_begins = 0;
    f.pair_rc = ESP_OK;
    event(DEVUI_EV_ONLINE);
    CHECK(f.pair_begins == 1);
    event(DEVUI_EV_ONLINE); /* a reconnection in the same limbo: the SDK keeps the code alive by itself */
    CHECK(f.pair_begins == 1);

    Serial.out.clear();
    devui_event_t ev = {};
    ev.type = DEVUI_EV_PAIR_CODE, ev.pair_code = "7K3M9QXZ", ev.pair_url = "https://app.example/p?c=7K3M9QXZ";
    ev.pair_ttl_s = 600;
    f.ev_cb(&ev, f.ev_ctx);
    /* the event gives the link only: the contract line waits for the cloud to have the code (F2 T12.9e, decision of
     * 23/10), and comes from the port's log (devui_arduino_pair_line) */
    CHECK(Serial.out == "DevUI: ou abra https://app.example/p?c=7K3M9QXZ\n");
    CHECK(Serial.out.find("pair code") == std::string::npos);
    CHECK(Serial.out.find("código de pareamento") == std::string::npos); /* the old text is gone */
    Serial.out.clear();
    ev.pair_url = nullptr; /* no base from the cloud yet: nothing */
    f.ev_cb(&ev, f.ev_ctx);
    CHECK(Serial.out.empty());
    ev.pair_code = "", ev.pair_url = "https://app.example/p?c="; /* never a URL without a code */
    f.ev_cb(&ev, f.ev_ctx);
    ev.pair_code = nullptr;
    f.ev_cb(&ev, f.ev_ctx);
    CHECK(Serial.out.empty());
    /* the core's line, handed over by the port's l_write: the very text of the ESP-IDF's log after its "I (...) ", on a
     * line of its own */
    devui_arduino_pair_line("pair code 7K3M-9QXZ ttl=598");
    CHECK(Serial.out == "devui: pair code 7K3M-9QXZ ttl=598\n");
    Serial.out.clear();

    event(DEVUI_EV_UNPAIRED); /* unlinked: a new code at the next connection */
    event(DEVUI_EV_ONLINE);
    CHECK(f.pair_begins == 2);

    event(DEVUI_EV_UNPAIRED);
    f.pair_rc = DEVUI_ERR_HAS_OWNER; /* the device has an owner: asked, and never again in this limbo */
    event(DEVUI_EV_ONLINE);
    event(DEVUI_EV_ONLINE);
    CHECK(f.pair_begins == 3);

    event(DEVUI_EV_UNPAIRED);
    f.pair_rc = ESP_ERR_INVALID_STATE; /* failed: told on the serial and tried again at the next ONLINE */
    Serial.out.clear();
    event(DEVUI_EV_ONLINE);
    event(DEVUI_EV_ONLINE);
    CHECK(f.pair_begins == 5);
    CHECK(Serial.out.find("devui_pair_begin: ESP_ERR_INVALID_STATE") != std::string::npos);

    f.pair_rc = ESP_OK;
    event(DEVUI_EV_ONLINE);
    CHECK(f.pair_begins == 6);
    DevUI.stop();
    DevUIBundle ui = {devui_bundle_data, sizeof devui_bundle_data, devui_manifest_data, sizeof devui_manifest_data,
                      nullptr};
    DevUI.begin(ui); /* a new start: a new limbo for the shell */
    event(DEVUI_EV_ONLINE);
    CHECK(f.pair_begins == 7);
    CHECK(Serial.begins == 1); /* the serial already runs: not started again */
}

static void test_app_events()
{
    std::printf("-- os eventos do app\n");
    int ctx = 0;
    DevUI.onEvent(app_event, &ctx);
    Serial.out.clear();
    devui_event_t ev = {};
    ev.type = DEVUI_EV_PAIR_CODE, ev.pair_code = "ABCDEFGH", ev.pair_ttl_s = 9;
    ev.pair_url = "https://app.example/p?c=ABCDEFGH";
    f.ev_cb(&ev, f.ev_ctx);
    event(DEVUI_EV_SESSION_OPEN);
    CHECK(app_events.size() == 2 && app_events[0] == DEVUI_EV_PAIR_CODE && app_events[1] == DEVUI_EV_SESSION_OPEN);
    CHECK(app_ctx_seen == &ctx);
    CHECK(serial_at_app > 0 && Serial.out.find("ou abra") < serial_at_app); /* the shell's link first */
    DevUI.onEvent(nullptr);
    event(DEVUI_EV_OFFLINE);
    CHECK(app_events.size() == 2);
}

static void test_thin()
{
    std::printf("-- o resto: cada método é a sua função do devui.h\n");
    f.rc = DEVUI_ERR_OVER_QUOTA;
    int x = 0;
    DevUI.onMessage(msg_seen, &x);
    deliver_msg();
    CHECK(msg_calls == 1 && msg_ctx_seen == &x); /* the app's callback with its context */
    DevUI.onMessage(nullptr, &x);
    deliver_msg();
    CHECK(msg_calls == 1); /* nullptr removes it */
    static const char data[] = "{}";
    CHECK(DevUI.send(9, data, 2, DEVUI_TEXT | DEVUI_STATE) == DEVUI_ERR_OVER_QUOTA);
    CHECK(f.send_session == 9 && f.send_data == data && f.send_len == 2 && f.send_flags == (DEVUI_TEXT | DEVUI_STATE));
    devui_msg_t req = {};
    CHECK(DevUI.reply(&req, data, 1) == DEVUI_ERR_OVER_QUOTA && f.reply_req == &req && f.send_len == 1);
    CHECK(f.replies == 1 && f.replies_read_only == 0);
    devui_msg_t ask = {};
    CHECK(DevUI.replyReadOnly(&ask, data, 2) == DEVUI_ERR_OVER_QUOTA && f.reply_req == &ask && f.send_len == 2);
    CHECK(f.replies == 1 && f.replies_read_only == 1 && f.send_data == data);
    devui_session_info_t info;
    CHECK(DevUI.sessionInfo(4, &info) == DEVUI_ERR_OVER_QUOTA && f.info_session == 4 && f.info_out == &info);
    CHECK(DevUI.status() == DEVUI_STATUS_CONNECTING && f.statuses == 1);
    int before = f.pair_begins;
    CHECK(DevUI.pairBegin() == ESP_OK && f.pair_begins == before + 1);
    CHECK(DevUI.pairConfirm() == DEVUI_ERR_OVER_QUOTA && f.pair_confirms == 1);
    CHECK(DevUI.factoryReset() == DEVUI_ERR_OVER_QUOTA && f.resets == 1);
    CHECK(DevUI.local() == ESP_ERR_NOT_SUPPORTED && f.locals == 1);
    {
        static const uint8_t ordem[3] = {'D', 'V', 'O'};
        CHECK(DevUI.trustOrderLocal(ordem, sizeof ordem) == f.rc && f.order == ordem && f.order_len == 3);
        static const char portao[] = "abriu o portão";
        CHECK(DevUI.audit(portao) == f.rc && f.audit_text == portao);
        static const char tela[] = "/cameras/3";
        CHECK(DevUI.notify(portao, 2, DEVUI_ALERT, tela) == f.rc && f.notify_text == portao && f.notify_kind == 2 &&
              f.notify_level == DEVUI_ALERT && f.notify_route == tela);
        CHECK(DevUI.notify(portao) == f.rc && f.notify_kind == 0 && f.notify_level == DEVUI_NOTICE &&
              f.notify_route == nullptr);
        int alarms_mark = 0;
        DevUIClass::AlarmCallback one = [](uint16_t, devui_alarm_t *, void *) { return false; };
        DevUIClass::AlarmsCallback end = [](const devui_alarms_result_t *, void *) {};
        CHECK(DevUI.alarmsSet(3, "v-1", one, end, &alarms_mark) == f.rc && f.alarms_n == 3 &&
              strcmp(f.alarms_tag, "v-1") == 0 && f.alarms_one == one && f.alarms_cb == end &&
              f.alarms_ctx == &alarms_mark);
        CHECK(DevUI.alarmsGet(end) == f.rc && f.alarms_n == 0xFFFF && f.alarms_cb == end && f.alarms_ctx == nullptr);
        CHECK(DevUI.sessionClose(7, 4405) == f.rc && f.close_session == 7 && f.close_reason == 4405);
        static const char abrir[] = "{\"acao\":\"abrir\"}";
        int ctx_mark = 0;
        CHECK(DevUI.call("portao", abrir, sizeof abrir - 1, call_result, &ctx_mark, 3000) == f.rc &&
              std::strcmp(f.call_alias, "portao") == 0 && f.call_data == abrir && f.call_len == sizeof abrir - 1 &&
              f.call_timeout == 3000 && f.call_cb == call_result && f.call_ctx == &ctx_mark);
        CHECK(DevUI.call("portao", abrir, 2, call_result) == f.rc && f.call_ctx == nullptr && f.call_timeout == 0);
        /* the requests through the cloud (spec §13o): fetchGet is a GET of devui_fetch, with the tag and the max */
        static const char agenda[] = "https://outlook.office365.com/owa/calendar/x.ics";
        static const uint8_t marca[32] = {1};
        CHECK(DevUI.fetchGet(agenda, fetch_event, &ctx_mark, marca, 4096) == f.rc && f.fetch_q.url == agenda &&
              f.fetch_q.method == DEVUI_FETCH_GET && f.fetch_q.tag == marca && f.fetch_q.max == 4096 &&
              f.fetch_q.body == nullptr && f.fetch_q.n_headers == 0 && f.fetch_cb == fetch_event &&
              f.fetch_ctx == &ctx_mark);
        CHECK(DevUI.fetchGet(agenda, fetch_event) == f.rc && f.fetch_q.tag == nullptr && f.fetch_q.max == 0 &&
              f.fetch_ctx == nullptr);
        devui_fetch_request_t q = {};
        q.url = agenda;
        q.method = DEVUI_FETCH_POST;
        CHECK(DevUI.fetch(&q, fetch_event) == f.rc && f.fetch_q.method == DEVUI_FETCH_POST);
        /* the simple database (P82, T17.3): each method is its function */
        static const char rec[] = "{\"valor\":550}";
        CHECK(DevUI.dbInsert(DEVUI_DB_DEVICE, "creditos", rec, db_result, &ctx_mark) == f.rc &&
              std::strcmp(f.db_op, "insert") == 0 && std::strcmp(f.db_table, "creditos") == 0 && f.db_query == rec &&
              f.db_cb == db_result && f.db_ctx == &ctx_mark && f.db_scope == DEVUI_DB_DEVICE);
        CHECK(DevUI.dbUpdate(DEVUI_DB_ACCOUNT, "precos", "0123456789abcdef01234567", rec, db_result) == f.rc &&
              std::strcmp(f.db_op, "update") == 0 && f.db_scope == DEVUI_DB_ACCOUNT && f.db_ctx == nullptr &&
              std::strcmp(f.db_id, "0123456789abcdef01234567") == 0);
        CHECK(DevUI.dbDelete(DEVUI_DB_DEVICE, "creditos", "0123456789abcdef01234567", db_result) == f.rc &&
              std::strcmp(f.db_op, "delete") == 0);
        CHECK(DevUI.dbFind(DEVUI_DB_DEVICE, "creditos", nullptr, db_result) == f.rc &&
              std::strcmp(f.db_op, "find") == 0 && f.db_query == nullptr);
        CHECK(DevUI.dbAggregate(DEVUI_DB_DEVICE, "creditos", rec, db_result) == f.rc &&
              std::strcmp(f.db_op, "aggregate") == 0);
        CHECK(DevUI.dbRequest(DEVUI_DB_DEVICE, "delete_where", "creditos", rec, db_result) == f.rc &&
              std::strcmp(f.db_op, "delete_where") == 0);
        CHECK(DevUI.dbQueue(DEVUI_DB_QUEUE_RAM, 20, 4096) == f.rc && f.db_where == DEVUI_DB_QUEUE_RAM &&
              f.db_max_records == 20 && f.db_max_bytes == 4096);
        devui_prefs_t prefs;
        CHECK(DevUI.getPrefs(&prefs) == f.rc && f.prefs_out == &prefs);
        /* the binary contract (P95): the state's type names its contract, as the generated header has it */
        const TestState state = {1};
        CHECK(DevUI.publish(state) == f.rc && f.contract == &test_contract && f.state == &state);
        static const devui_contract_t other = {};
        CHECK(DevUI.publish(&other, &ctx_mark) == f.rc && f.contract == &other && f.state == &ctx_mark);
        CHECK(DevUI.timeMs() == 1798340174454);
        devui_history_status_t history;
        CHECK(DevUI.historyStatus(&history) == f.rc && f.history_out == &history);
        CHECK(DevUI.historyFlush(5000) == f.rc && f.flush_ms == 5000);
        size_t used = 0;
        CHECK(DevUI.historyGive(7, marca, sizeof marca, &used) == f.rc && f.give_id == 7 && f.give_records == marca &&
              f.give_len == sizeof marca && f.give_used == &used);
        CHECK(DevUI.historyGive(8, nullptr, 0) == f.rc && f.give_id == 8 && f.give_used == nullptr);
    }
    int stops = f.stops;
    CHECK(DevUI.stop() == DEVUI_ERR_OVER_QUOTA && f.stops == stops + 1);
    CHECK(std::strcmp(DevUI.deviceId(), "ABCDEFGHJKMNPQRSTVWXYZ0123") == 0);

    devui_config_t cfg = {};
    cfg.host = "self.host", cfg.port = 8443, cfg.project_key = "pk", cfg.fw_version = "1.2.3";
    cfg.options = DEVUI_OPT_READER_DATA;
    f.start_rc = ESP_ERR_INVALID_STATE;
    Serial.out.clear();
    CHECK(DevUI.begin(cfg) == ESP_ERR_INVALID_STATE);
    CHECK(std::strcmp(f.cfg.host, "self.host") == 0 && f.cfg.port == 8443 && f.cfg.project_key == cfg.project_key &&
          f.cfg.fw_version == cfg.fw_version && f.cfg.options == DEVUI_OPT_READER_DATA);
    CHECK(Serial.out.find("devui_start: ESP_ERR_INVALID_STATE") != std::string::npos);
    CHECK(Serial.out.find("devui_bundle.h não confere") == std::string::npos);
    /* F2 T11.2: the SDK refused the manifest (its container_sha256 is not the container's): said in words */
    f.start_rc = ESP_ERR_INVALID_CRC;
    Serial.out.clear();
    CHECK(DevUI.begin(cfg) == ESP_ERR_INVALID_CRC);
    CHECK(Serial.out.find("devui_bundle.h não confere") != std::string::npos &&
          Serial.out.find("devui pack") != std::string::npos);
    f.start_rc = ESP_OK;
}

/* ---- the app's callbacks as devui.h promises them (review of T11.1) ---- */
static std::atomic<int> gate;             /* 1: the callback entered; 2: it may return */
static std::atomic<void *> blocked_ctx;  /* the context the blocking callback got */
static void msg_blocking(const devui_msg_t *, void *ctx)
{
    blocked_ctx = ctx;
    gate = 1;
    while (gate.load() != 2) {
        std::this_thread::yield();
    }
}
static void ev_blocking(const devui_event_t *, void *ctx)
{
    blocked_ctx = ctx;
    gate = 1;
    while (gate.load() != 2) {
        std::this_thread::yield();
    }
}
static void msg_other(const devui_msg_t *, void *)
{
}
static void ev_other(const devui_event_t *, void *)
{
}

/* devui.h: once devui_on_message (or _event) returns, the earlier callback is neither running nor called again, so its
 * ctx can be freed. The shell's onMessage and onEvent promise the same, from another task. */
static void test_swap_waits()
{
    std::printf("-- a troca de callback de outra task espera a chamada em curso\n");
    for (int which = 0; which < 2; which++) {
        const char *name = which == 0 ? "onMessage" : "onEvent";
        static int a, b;
        gate = 0;
        blocked_ctx = nullptr;
        if (which == 0) {
            DevUI.onMessage(msg_blocking, &a);
        } else {
            DevUI.onEvent(ev_blocking, &a);
        }
        std::thread sdk([which] {
            if (which == 0) {
                deliver_msg();
            } else {
                deliver_ev(DEVUI_EV_SESSION_OPEN);
            }
        });
        if (!wait_for([] { return gate.load() == 1; }, 5000)) {
            hang(__LINE__);
        }
        std::atomic<bool> returned{false};
        std::thread app([which, &returned] {
            if (which == 0) {
                DevUI.onMessage(msg_other, &b);
            } else {
                DevUI.onEvent(ev_other, &b);
            }
            returned = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::printf("        %s\n", name);
        CHECK(!returned.load());         /* the earlier callback still runs: the swap waits for it */
        CHECK(blocked_ctx.load() == &a); /* and it runs with its own context */
        gate = 2;
        if (!wait_for([&returned] { return returned.load(); }, 5000)) {
            hang(__LINE__);
        }
        sdk.join();
        app.join();
    }
    DevUI.onMessage(nullptr);
    DevUI.onEvent(nullptr);
}

static std::atomic<bool> swapped_inside;
static void msg_swaps(const devui_msg_t *, void *ctx)
{
    DevUI.onMessage(msg_seen, ctx); /* from inside a callback: never waits (it would wait for itself) */
    DevUI.onEvent(nullptr);
    swapped_inside = true;
}

static void test_swap_inside()
{
    std::printf("-- a troca de dentro de um callback não espera\n");
    static int a;
    msg_calls = 0;
    DevUI.onMessage(msg_swaps, &a);
    std::thread sdk(deliver_msg);
    if (!wait_for([] { return swapped_inside.load(); }, 5000)) {
        hang(__LINE__);
    }
    sdk.join();
    deliver_msg();
    CHECK(msg_calls == 1 && msg_ctx_seen == &a); /* the next call gets the new pair */
    DevUI.onMessage(nullptr);
}

static void msg_throws(const devui_msg_t *, void *)
{
    throw std::runtime_error("falha do app");
}
static void ev_throws(const devui_event_t *, void *)
{
    throw 42;
}

/* The C of the SDK has no unwind tables (the core compiles C++ with -fexceptions, C without): an exception that
 * reached it would end in std::terminate, or leave the call of devui_cb.h on its list, on a stack that is gone. */
static void test_exceptions()
{
    std::printf("-- a exceção do callback do app não atravessa o C\n");
    DevUI.onMessage(msg_throws);
    DevUI.onEvent(ev_throws);
    Serial.out.clear();
    bool escaped = false;
    try {
        deliver_msg();
    } catch (...) {
        escaped = true;
    }
    CHECK(!escaped);
    CHECK(Serial.out.find("onMessage") != std::string::npos && Serial.out.find("falha do app") != std::string::npos);
    escaped = false;
    try {
        deliver_ev(DEVUI_EV_OFFLINE);
    } catch (...) {
        escaped = true;
    }
    CHECK(!escaped);
    CHECK(Serial.out.find("onEvent") != std::string::npos);
    /* nothing of those calls is left behind: a swap from another task returns */
    std::atomic<bool> done{false};
    std::thread app([&done] {
        DevUI.onMessage(nullptr);
        DevUI.onEvent(nullptr);
        done = true;
    });
    if (!wait_for([&done] { return done.load(); }, 5000)) {
        hang(__LINE__);
    }
    app.join();
}

/* The SDK is one per program; a DevUIClass is only a way to reach it. The SDK must hold no pointer to one: a
 * DevUIClass destroyed while the SDK runs (a local one, or a static one at exit) would be called afterwards. */
static void test_no_pointer_to_shell()
{
    std::printf("-- o SDK não guarda ponteiro para um DevUIClass\n");
    auto *other = new DevUIClass;
    DevUIBundle ui = {devui_bundle_data, sizeof devui_bundle_data, devui_manifest_data, sizeof devui_manifest_data,
                      nullptr};
    other->onMessage(msg_seen);
    other->begin(ui);
    CHECK(f.ev_ctx != other && f.msg_ctx != other);
    delete other;
    msg_calls = 0;
    deliver_ev(DEVUI_EV_ONLINE); /* ASan: a use after free, if the SDK kept the object */
    deliver_msg();
    CHECK(msg_calls == 1); /* the callbacks are the program's, not the object's */
    DevUI.onMessage(nullptr);
}

/* F3 T4.2 (spec §13c.4): a DEVUI_BUNDLE the packer signed carries its 72 bytes to devui_start, as bundle_sig with its
 * size; an unsigned one (nullptr) leaves both empty. */
static void test_begin_signed_bundle()
{
    std::printf("-- o bundle assinado leva a assinatura ao devui_start\n");
    static const unsigned char sig[72] = {0xA0, 0xA1}; /* the 72 bytes of devui pack --sign-key */
    DevUIBundle ui = {devui_bundle_data, sizeof devui_bundle_data, devui_manifest_data, sizeof devui_manifest_data,
                      sig};
    f.start_rc = ESP_OK;
    f.pair_rc = ESP_OK;
    CHECK(DevUI.begin(ui) == ESP_OK);
    CHECK(f.cfg.bundle_sig == sig && f.cfg.bundle_sig_size == sizeof sig);
    DevUI.stop();
    ui.bundle_sig = nullptr;
    CHECK(DevUI.begin(ui) == ESP_OK);
    CHECK(f.cfg.bundle_sig == nullptr && f.cfg.bundle_sig_size == 0);
    DevUI.stop();
}

/* P84 (spec §13c.5; §3.7 of the proposal): the firmware with no interface, for a product whose interface is in the
 * cloud. begin with an empty DevUIBundle (no web/, so no devui_bundle.h) and begin(cfg) with no bundle both start the
 * SDK with no bundle, no manifest and no signature: the HELLO then announces none (test_conn, test_hello_without_bundle). */
static void test_begin_without_ui()
{
    std::printf("-- sem interface no firmware: begin sem bundle\n");
    static const DevUIBundle semUI = {nullptr, 0, nullptr, 0, nullptr};
    f.start_rc = ESP_OK;
    f.pair_rc = ESP_OK;
    CHECK(DevUI.begin(semUI) == ESP_OK);
    CHECK(f.cfg.bundle == nullptr && f.cfg.bundle_size == 0 && f.cfg.manifest == nullptr && f.cfg.manifest_size == 0);
    CHECK(f.cfg.bundle_sig == nullptr && f.cfg.bundle_sig_size == 0);
    CHECK(f.cfg.fw_version == nullptr); /* begin(ui) names no version */
    DevUI.stop();
    CHECK(DevUI.begin(semUI, "2.3.4") == ESP_OK); /* 1.1.0: begin(ui, fw_version) */
    CHECK(f.cfg.fw_version != nullptr && std::strcmp(f.cfg.fw_version, "2.3.4") == 0 && f.cfg.bundle == nullptr);
    DevUI.stop();
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    CHECK(DevUI.begin(cfg) == ESP_OK);
    CHECK(f.cfg.bundle == nullptr && f.cfg.bundle_size == 0 && f.cfg.manifest == nullptr && f.cfg.bundle_sig == nullptr);
    DevUI.stop();
}

/* A begin refused (the SDK already runs) changes nothing: the code asked for this limbo is still alive. */
static void test_begin_refused()
{
    std::printf("-- um begin recusado não pede outro código\n");
    DevUIBundle ui = {devui_bundle_data, sizeof devui_bundle_data, devui_manifest_data, sizeof devui_manifest_data,
                      nullptr};
    f.start_rc = ESP_OK;
    f.pair_rc = ESP_OK;
    CHECK(DevUI.begin(ui) == ESP_OK);
    deliver_ev(DEVUI_EV_ONLINE);
    int asked = f.pair_begins;
    f.start_rc = ESP_ERR_INVALID_STATE;
    CHECK(DevUI.begin(ui) == ESP_ERR_INVALID_STATE);
    deliver_ev(DEVUI_EV_ONLINE); /* a reconnection in the same limbo */
    CHECK(f.pair_begins == asked);
    f.start_rc = ESP_OK;
}

/* Scope §6.12 (F2 T11.3): the warning that the identity is new and lives in the common nvs. */
static const char WARN[] = "DevUI: aviso: identidade nova";
/* the inverse: the SDK's table after a default one, the old key left in the nvs */
static const char LEFT[] = "A chave antiga não foi apagada nem movida";
/* F2 DP39: every later start on a table without `devui` (the identity kept in the common nvs) */
static const char NODEVUI[] = "DevUI: aviso: a tabela de partições não tem a partição \"devui\"";
static void test_new_identity()
{
    std::printf("-- o aviso do §6.12: identidade nova na nvs comum\n");
    DevUIBundle ui = {devui_bundle_data, sizeof devui_bundle_data, devui_manifest_data, sizeof devui_manifest_data,
                      nullptr};
    f.start_rc = ESP_OK;

    /* first boot: no namespace, no key, the default table: the warning, once the key was born */
    nvs.part_devui = false, nvs.ns = nvs.key = false, nvs.open_rc = ESP_OK, nvs.bytes_read = false;
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_OK);
    size_t at = Serial.out.find(WARN);
    CHECK(at != std::string::npos && at >= f.serial_at_start); /* after devui_start, which made the key */
    CHECK(Serial.out.find("device_id") != std::string::npos && Serial.out.find("pareada de novo") != std::string::npos);
    CHECK(Serial.out.find(WARN, at + 1) == std::string::npos); /* once */
    /* and that on a board that ran the SDK's table, the identity is still in `devui`, unseen with the default table,
     * and comes back with the SDK's (F2 DP39: no upload of the core reaches devui) */
    CHECK(Serial.out.find("continua na partição \"devui\" (0x3D0000") != std::string::npos &&
          Serial.out.find("partitions.csv da pasta do exemplo") != std::string::npos);
    CHECK(Serial.out.find("0x12000") == std::string::npos && Serial.out.find("apagou") == std::string::npos);
    CHECK(Serial.out.find(LEFT) == std::string::npos);
    CHECK(Serial.out.find(NODEVUI) == std::string::npos); /* the new identity's warning already says it */
    CHECK(!nvs.bytes_read && nvs.opens == nvs.closes); /* only whether the key is there; the handle closed */

    /* the next boot: the key is there, no new identity; the table still has no `devui`, and that is told at each
     * start, with the way to the SDK's table (F2 DP39) */
    DevUI.stop();
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_OK && nvs.opens >= 1);
    CHECK(Serial.out.find(WARN) == std::string::npos);
    at = Serial.out.find(NODEVUI);
    CHECK(at != std::string::npos && at >= f.serial_at_start && Serial.out.find(NODEVUI, at + 1) == std::string::npos);
    CHECK(Serial.out.find("partitions.csv da pasta do exemplo") != std::string::npos &&
          Serial.out.find("\"Minimal SPIFFS\"") != std::string::npos);
    DevUI.stop();
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_OK && Serial.out.find(NODEVUI) != std::string::npos); /* and at the next one */

    /* the nvs erased (the namespace is there, the key is not): the warning again */
    DevUI.stop();
    nvs.key = false;
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_OK && Serial.out.find(WARN) != std::string::npos);
    CHECK(Serial.out.find(NODEVUI) == std::string::npos);

    /* a start that fails made no key (no radio on, scope §6.12): its error, and no warning */
    DevUI.stop();
    nvs.ns = nvs.key = false;
    f.start_rc = ESP_ERR_INVALID_STATE;
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_ERR_INVALID_STATE);
    CHECK(Serial.out.find("devui_start: ESP_ERR_INVALID_STATE") != std::string::npos);
    CHECK(Serial.out.find(WARN) == std::string::npos && Serial.out.find(NODEVUI) == std::string::npos);
    f.start_rc = ESP_OK;

    /* the table has the partition `devui`: the key is not in the common nvs, nothing to warn */
    nvs.part_devui = true;
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_OK && Serial.out.find(WARN) == std::string::npos);
    CHECK(Serial.out.find(NODEVUI) == std::string::npos);
    DevUI.stop();
    /* ... nor with the key in the common nvs too (a board that ran a default table, its later boots) */
    nvs.ns = nvs.key = true;
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_OK && Serial.out.find(NODEVUI) == std::string::npos);
    DevUI.stop();

    /* the NVS fails: devui_start meets the error and tells it; the shell does not call it a new identity */
    nvs.part_devui = false, nvs.ns = nvs.key = false, nvs.open_rc = ESP_FAIL;
    f.start_rc = ESP_FAIL;
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_FAIL && Serial.out.find(WARN) == std::string::npos);
    f.start_rc = ESP_OK, nvs.open_rc = ESP_OK, nvs.ns = nvs.key = true;
    DevUI.stop();
}

/* Review of F0 T7.14: the board ran a default table of the core (the key in the common nvs) and now has the SDK's. */
static void test_old_identity_left()
{
    std::printf("-- a tabela do SDK depois da padrão: a chave antiga fica na nvs comum\n");
    DevUIBundle ui = {devui_bundle_data, sizeof devui_bundle_data, devui_manifest_data, sizeof devui_manifest_data,
                      nullptr};
    f.start_rc = ESP_OK;
    nvs.open_rc = ESP_OK, nvs.init_rc = ESP_OK, nvs.bytes_read = false, nvs.part_inited = false;

    /* `devui` empty, the key of the default table in the nvs: the warning, once the key was born in `devui` */
    nvs.part_devui = true, nvs.part_key = false, nvs.ns = nvs.key = true;
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_OK && nvs.part_key);
    size_t at = Serial.out.find(LEFT);
    CHECK(at != std::string::npos && at >= f.serial_at_start);
    CHECK(Serial.out.find(WARN) != std::string::npos && Serial.out.find("device_id novo") != std::string::npos);
    CHECK(Serial.out.find("0x3D0000") == std::string::npos); /* not the warning of the default table */
    CHECK(!nvs.bytes_read && nvs.opens == nvs.closes);

    /* the next boot: the key is in `devui` (the old one still in the nvs): nothing */
    DevUI.stop();
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_OK && Serial.out.find(WARN) == std::string::npos);

    /* the first boot of a board with the SDK's table: no key anywhere, nothing to warn (the IDF's case) */
    DevUI.stop();
    nvs.part_key = false, nvs.ns = nvs.key = false, nvs.part_inited = false;
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_OK && nvs.part_key && Serial.out.find(WARN) == std::string::npos);

    /* `devui` does not initialize: the port's error to tell, not a new identity */
    DevUI.stop();
    nvs.part_key = false, nvs.ns = nvs.key = true, nvs.part_inited = false, nvs.init_rc = ESP_FAIL;
    f.start_rc = ESP_FAIL;
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_FAIL && Serial.out.find(WARN) == std::string::npos);
    nvs.init_rc = ESP_OK;

    /* the start fails (no radio on): no key was born, no warning */
    f.start_rc = ESP_ERR_INVALID_STATE;
    Serial.out.clear();
    CHECK(DevUI.begin(ui) == ESP_ERR_INVALID_STATE && Serial.out.find(WARN) == std::string::npos);
    f.start_rc = ESP_OK;
    CHECK(nvs.opens == nvs.closes && !nvs.bytes_read);
    nvs.part_devui = false, nvs.part_key = false, nvs.part_inited = false, nvs.ns = nvs.key = true;
    DevUI.stop();
}

int main()
{
    test_hello();
    test_pairing();
    test_app_events();
    test_thin();
    test_swap_waits();
    test_swap_inside();
    test_exceptions();
    test_no_pointer_to_shell();
    test_begin_signed_bundle();
    test_begin_without_ui();
    test_begin_refused();
    test_new_identity();
    test_old_identity_left();
    std::printf("%s\n", failures == 0 ? "tudo certo" : "falhas");
    return failures == 0 ? 0 : 1;
}

#ifndef DEVUI_ARDUINO_DEVUI_H
#define DEVUI_ARDUINO_DEVUI_H

/* The Arduino layer of the ThingFace SDK (scope §6.2, §6.3, D2; F2 T11.1): a thin C++ shell over the C99 core and its
 * ESP-IDF port, for the Arduino core 3.3 (ESP-IDF 5.5; built and pinned on 3.3.12). Each method is one function of
 * devui.h, with the same arguments, errors and threads (the contract is devui.h's), and the same name without the
 * prefix, in camelCase (devui_factory_reset is factoryReset); begin is devui_start, the name of the hello world of
 * scope §6.3. They are public API, frozen with the C's (decision of 15/10, DP30 of the F2). The only additions are
 * Arduino's habits:
 *
 *   - begin(DEVUI_BUNDLE) starts the SDK with DEVUI_CONFIG_DEFAULT() and the UI that devui_bundle.h embeds;
 *   - the pairing code goes to the serial, as in the hello world of scope §6.3 ("1st boot: makes the key and puts the
 *     pairing code on the serial"): once online in the limbo, begin's handler calls devui_pair_begin once and prints
 *     each DEVUI_EV_PAIR_CODE as XXXX-XXXX with its URL; after DEVUI_EV_UNPAIRED it asks again;
 *   - the context argument of the callbacks and the flags of send are optional (nullptr, 0: bytes);
 *   - an exception of a callback stops in the shell (it is told on the serial): the SDK's C cannot unwind it;
 *   - with no partition `devui` in the table (the core's default tables), the key lives in the common `nvs`; when begin
 *     found no key there and the SDK created one, it warns on the serial that the identity is new and that erasing the
 *     nvs changes it and asks for a new pairing (scope §6.12), and that on a board that ran the SDK's table the
 *     identity it had is still in `devui` (0x3D0000, after the app slots), unseen with this table, and comes back with
 *     the SDK's; at each later start on a table without `devui`, it warns that the identity lives in the common nvs and
 *     points to the SDK's table (F2 DP39); when the table has `devui` with no key there and the common nvs has one (a
 *     board that ran a default table), it warns that the SDK made a new identity in `devui` and the old key was left
 *     behind in the nvs. The SDK's table is the partitions.csv in each example's folder of the package, where the core
 *     takes it from (README.md, Arduino).
 *
 * The Wi-Fi is the app's (WiFi.begin before DevUI.begin: the key is born with the radio on, scope §6.12); the NVS is
 * the core's, opened by it before setup(). The callbacks run in the SDK's task: short, no blocking.
 *
 * The SDK is one per program, and so is the shell's state: DevUI is the way to reach it, and any DevUIClass reaches the
 * same one. The SDK never holds a pointer to a DevUIClass, so destroying one changes nothing.
 *
 * On the ESP8266 (F2, Arduino core 3.1.2) the same class runs over a port of its own (devui_esp8266.cpp): there is no
 * SDK's task, and the SDK and the callbacks run in the sketch's thread, after each loop() and inside its delay() and
 * yield() (nothing to call from loop()); no NVS, the key lives in a sector of the flash layout; and the "8266" profile
 * limits it to 4 sessions and messages of 1 KB (README.md, ESP8266). What the decisions of 18/10 settle there:
 *   - the SDK never waits for the network in the sketch's loop(): send answers ESP_ERR_NO_MEM when the way out is full
 *     (DEVUI_EV_TX_READY follows), and the SDK's own frames that find no room are kept and sent again later, in order
 *     (the core's "try again", devui_hal.h); measured, the longest gap of loop() with the network stalled is 10 to 12 ms;
 *   - what holds loop() is the opening a server answers: one call of BearSSL, ~1.02 s at 160 MHz (~2.04 s at 80 MHz),
 *     and the HELLO's signature, 126 ms; accepted. 160 MHz is recommended, not required. factoryReset alone may wait
 *     (up to 10 s, the network stalled) for its UNPAIR, which it signs as the HELLO (one P-256 more; F3 T4.13);
 *   - every method is for the sketch's thread: from the system's context (a Wi-Fi event's handler, a Ticker attached
 *     with attach) begin, stop, send, reply, pairBegin, pairConfirm and factoryReset answer ESP_ERR_INVALID_STATE,
 *     always; schedule_function or Ticker::attach_scheduled take the call to the sketch's thread;
 *   - a flash layout without a file system (4m, 2m, 1m) has no sector for the key: begin answers ESP_ERR_NOT_SUPPORTED
 *     and says why on the serial;
 *   - a power cut in the middle of a compaction of that sector (rare once the board has an owner) costs the identity:
 *     the board starts with a new key and must be paired again. */

#include <stddef.h>
#include <stdint.h>

#include "devui_arduino.h"
/* devui.h sits in devui/ in the package, beside the core's headers: in src/ it would be this very file on a file
 * system that ignores case (Windows, macOS) */
#include "devui/devui.h"

/* The UI that DevUI.begin embeds: the DVU1 container and its manifest (spec §13a), in the flash. devui_bundle.h, which
 * the packer writes from the sketch's web/ folder, defines DEVUI_BUNDLE as one of these. bundle_sig: the 72 bytes of
 * the bundle's signature when the packer signed it (devui pack --sign-key; F3 T4.2, spec §13c.4), else NULL; it goes
 * in the HELLO for the cloud to check with the product's keys. */
struct DevUIBundle {
    const uint8_t *bundle;
    size_t bundle_size;
    const uint8_t *manifest;
    size_t manifest_size;
    const uint8_t *bundle_sig;
};

class DevUIClass {
public:
    typedef void (*MessageCallback)(const devui_msg_t *m, void *ctx);
    typedef void (*EventCallback)(const devui_event_t *ev, void *ctx);
    typedef void (*CallCallback)(const devui_call_result_t *r, void *ctx);
    typedef void (*DbCallback)(const devui_db_result_t *r, void *ctx);
    typedef bool (*AlarmCallback)(uint16_t i, devui_alarm_t *out, void *ctx);
    typedef void (*AlarmsCallback)(const devui_alarms_result_t *r, void *ctx);
    typedef void (*FetchCallback)(const devui_fetch_event_t *e, void *ctx);

    /* devui_start with DEVUI_CONFIG_DEFAULT() and this UI; the pairing code goes to the serial. */
    devui_err_t begin(const DevUIBundle &ui);
    /* The same, with the firmware's version (the fw_version the portal shows; free text, up to 32 bytes; it must
     * outlive the SDK, as a literal does). A production package requires it (1.1.0): without it devui_start fails. */
    devui_err_t begin(const DevUIBundle &ui, const char *fw_version);
    /* devui_start with a whole config (project_key, fw_version, options, adc_hold...); the pairing code goes to the
     * serial. The config is copied; what it points to must outlive the SDK. */
    devui_err_t begin(const devui_config_t &cfg);
    /* devui_stop */
    devui_err_t stop();
    /* devui_on_message, with its promise: set it before begin, or swap it at any time from any task (never from an
     * ISR); the callback and its ctx go as one pair; once this returns, the earlier callback is neither running nor
     * called again, so its ctx can be freed (it waits for a call in progress: never call it holding what the callback
     * may wait for); from inside a callback it does not wait. nullptr removes it. */
    void onMessage(MessageCallback cb, void *ctx = nullptr);
    /* the app's events, after begin's own handler (pairing on the serial) saw them; as onMessage */
    void onEvent(EventCallback cb, void *ctx = nullptr);
    /* devui_send: flags DEVUI_TEXT, DEVUI_STATE; 0 sends bytes */
    devui_err_t send(uint16_t session, const void *data, size_t len, uint32_t flags = 0);
    /* devui_reply: in the callback, or later with a copy of req's session, id, flags and conn; a request of a
     * connection that ended is refused with DEVUI_ERR_STALE_REQUEST, and nothing is sent */
    devui_err_t reply(const devui_msg_t *req, const void *data, size_t len);
    /* devui_reply_read_only: reply, to a request the board did nothing for (it only read): the cloud keeps no record of
     * that call. Never for a request that did something */
    devui_err_t replyReadOnly(const devui_msg_t *req, const void *data, size_t len);
    /* devui_session_info */
    devui_err_t sessionInfo(uint16_t session, devui_session_info_t *out);
    /* devui_status */
    devui_status_t status();
    /* devui_pair_begin, devui_pair_confirm, devui_factory_reset, devui_local */
    devui_err_t pairBegin();
    devui_err_t pairConfirm();
    devui_err_t factoryReset();
    devui_err_t local();
    /* devui_local_secret, devui_local_secret_renew: the local password (F3 T9.1, spec §13g); ESP_ERR_NOT_SUPPORTED
     * here, as local(): the core of the Arduino brings its sdkconfig without CONFIG_DEVUI_LOCAL, and the ESP8266 is out
     * of the local mode (DP9) */
    devui_err_t localSecret(char *out, size_t size);
    devui_err_t localSecretRenew();
    /* devui_trust_order_local: a trust order brought by a local path (F2 T10.4, scope §10.5) */
    devui_err_t trustOrderLocal(const uint8_t *order, size_t len);
    /* devui_audit: a business event for the device's log in the portal, "abriu o portão" (F3 T2.1) */
    devui_err_t audit(const char *text);
    /* devui_notify: a notice (DEVUI_NOTICE) or an alert (DEVUI_ALERT) on the phones of who allowed it (P96); route: the
     * screen the touch opens ("/cameras/3" or "cameras/3"), or nullptr */
    devui_err_t notify(const char *text, uint8_t kind = 0, uint8_t level = DEVUI_NOTICE, const char *route = nullptr);
    /* devui_alarms_set, devui_alarms_get: the board's list of alarms on the phones (P96). alarm gives the alarm i, one at a
     * time, so the list never sits whole in the RAM; with tag, a list already in force is not sent again; cb once with what
     * came, in the SDK's task (on the ESP8266, both in loop()) */
    devui_err_t alarmsSet(uint16_t n, const char *tag, AlarmCallback alarm, AlarmsCallback cb = nullptr,
                          void *ctx = nullptr);
    devui_err_t alarmsGet(AlarmsCallback cb, void *ctx = nullptr);
    /* devui_session_close: the firmware closes a session, 4405 to refuse a machine (F3 B18) */
    devui_err_t sessionClose(uint16_t session, uint16_t reason);
    /* devui_call: another device, by the alias of a link its owner made; cb once with what came, in the SDK's task (on
     * the ESP8266, in loop()); timeout_ms 0 is the most, 10 s (F3 B18 stage 4) */
    devui_err_t call(const char *alias, const void *data, size_t len, CallCallback cb, void *ctx = nullptr,
                     uint32_t timeout_ms = 0);
    /* devui_db_request, devui_db_insert, devui_db_update, devui_db_delete, devui_db_find, devui_db_aggregate: the
     * simple database of the owner account (P82, T17.3), scope DEVUI_DB_DEVICE or DEVUI_DB_ACCOUNT; cb once with what
     * came, in the SDK's task (on the ESP8266, in loop()) */
    devui_err_t dbRequest(uint8_t scope, const char *op, const char *table, const char *query, DbCallback cb,
                          void *ctx = nullptr);
    devui_err_t dbInsert(uint8_t scope, const char *table, const char *record, DbCallback cb, void *ctx = nullptr);
    devui_err_t dbUpdate(uint8_t scope, const char *table, const char *id, const char *set, DbCallback cb,
                         void *ctx = nullptr);
    devui_err_t dbDelete(uint8_t scope, const char *table, const char *id, DbCallback cb, void *ctx = nullptr);
    devui_err_t dbFind(uint8_t scope, const char *table, const char *query, DbCallback cb, void *ctx = nullptr);
    devui_err_t dbAggregate(uint8_t scope, const char *table, const char *query, DbCallback cb, void *ctx = nullptr);
    /* devui_db_queue: the queue of inserts with no cloud (off by default; only DEVUI_DB_QUEUE_RAM on the ESP8266) */
    devui_err_t dbQueue(uint8_t where, uint16_t maxRecords, size_t maxBytes);
    /* devui_fetch: a request through the cloud (spec §13o), to a destination the product declares; the body comes in
     * order to cb (DEVUI_FETCH_DATA), and DEVUI_FETCH_END once. fetchGet: a GET of url, with tag (32 B, or nullptr) and
     * max (0: 65,536). */
    devui_err_t fetch(const devui_fetch_request_t *req, FetchCallback cb, void *ctx = nullptr);
    devui_err_t fetchGet(const char *url, FetchCallback cb, void *ctx = nullptr, const uint8_t *tag = nullptr,
                         uint32_t max = 0);
    /* devui_vault_psk_text, devui_vault_reset, devui_vault_enroll: the vault mode (F3 T8.2; the ESP32 with
     * CONFIG_DEVUI_VAULT only: ESP_ERR_NOT_SUPPORTED on the ESP8266) */
    devui_err_t vaultPskText(char *out, size_t size);
    devui_err_t vaultReset(bool newPsk);
    devui_err_t vaultEnroll(bool open);
    /* devui_get_prefs: the owner account's preferences as kept (the IANA zone, the POSIX rule, the language; P83,
     * spec devui.1 §13l), also with no cloud; ESP_ERR_NOT_FOUND before the first PREFS or after the limbo */
    devui_err_t getPrefs(devui_prefs_t *out);
    /* devui_publish: the board's state, by the binary contract whose header `devui contract gen` wrote (P95). With the
     * generated struct the contract is found by its type: DevUI.publish(state), as often as loop() runs; the other form
     * names it, DevUI.publish(&thermostat_contract, &state). Best before DevUI.begin too, but for a contract with "buffer":
     * "app": there, right after it, for the samples to be of their owner */
    template <typename State> devui_err_t publish(const State &state);
    devui_err_t publish(const devui_contract_t *contract, const void *state);
    /* devui_time_ms: the cloud's time now, ms since 1970; 0 before the first connection of this boot */
    int64_t timeMs();
    /* devui_history_status, devui_history_flush (before a restart of the sketch's own) and devui_history_give (the answer to
     * DEVUI_EV_HISTORY_WANT, only for a contract with "buffer": "app"): the contract's history */
    devui_err_t historyStatus(devui_history_status_t *out);
    devui_err_t historyFlush(uint32_t timeoutMs);
    devui_err_t historyGive(uint32_t id, const void *records, size_t len, size_t *used = nullptr);
    /* devui_device_id:the device_id in base32, valid after begin (F0 diagnostics, outside the twelve) */
    const char *deviceId();

private:
    devui_err_t start(const devui_config_t &cfg);
};

extern DevUIClass DevUI;

/* The generated header has devui_contract_of<ThermostatState>; a type with none does not compile. */
template <typename State> struct devui_contract_of;
template <typename State> inline devui_err_t DevUIClass::publish(const State &state)
{
    return publish(devui_contract_of<State>::get(), static_cast<const void *>(&state));
}

#endif /* DEVUI_ARDUINO_DEVUI_H */

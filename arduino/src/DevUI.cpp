/* The Arduino layer of the SDK (F2 T11.1): see DevUI.h. Each method calls the function of devui.h of the same name;
 * begin also starts the serial, if the sketch did not, and puts the pairing code on it (scope §6.3). tests/arduino
 * runs this file on the PC against fakes of the SDK and of the serial.
 *
 * The app's callbacks do not go to the SDK as they are: the SDK calls the shell's two trampolines (with no context:
 * the SDK holds no pointer to a DevUIClass), and they call the app's pair. The app's pairs are kept as devui.h keeps
 * them (devui_cb.h, the core's: each pair swapped as one, the swap waiting for a call in progress in another task, and
 * not waiting from inside a callback), and the trampolines stop an exception of the app's callback: the SDK's C is
 * built without unwind tables (the core builds only C++ with -fexceptions), so an exception reaching it would end in
 * std::terminate, or leave its call on the list of devui_cb.h, on a stack that is gone.
 *
 * On the ESP8266 (F2) the SDK is devui_esp8266.cpp, with no task of its own: everything, the callbacks included, runs
 * in the one thread of the sketch, so the callbacks' group has no lock (devui_hal.h, devui_sync_t zeroed); there is no
 * NVS nor partition table (the key's place is the port's, devui_esp8266.cpp), and the shell's texts go to the flash
 * (DEVUI_FMT), since a literal of the ESP8266 lives in its DRAM otherwise. */

#include <Arduino.h>

#include <atomic>
#include <exception>

#include "DevUI.h"
#include "devui/devui_cb.h"
#include "devui/devui_conn.h"
#if !defined(ARDUINO_ARCH_ESP8266)
#include "esp_log.h"
#include "esp_partition.h"
#include "nvs.h"
#include "nvs_flash.h"
#endif

#if defined(ARDUINO_ARCH_ESP8266)
/* one thread: no lock (devui_sync_t zeroed) */
#elif defined(ESP_PLATFORM)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#else
#include <mutex>
#include <thread>
#endif

/* DEVUI_ARDUINO_SERIAL=0 (a build flag, -D DEVUI_ARDUINO_SERIAL=0): the shell never opens the serial nor writes to it
 * (README.md, "A board whose serial pins are taken"). For a board whose UART0 TX pin drives something else (a relay on
 * the TX of the ESP32-2432S028): Serial.begin would hand the pin back to the UART, and each line would toggle it. The
 * pairing code still reaches the app as DEVUI_EV_PAIR_CODE (its pair_code and pair_url), for the app to show it its own
 * way; the shell still asks for it (devui_pair_begin) as with the serial. Out of the shell's hands: the ESP-IDF's log
 * (ESP_LOGx, the port's warnings) still goes to UART0, which reaches a pin only while the pin is the UART's (a pin
 * taken by pinMode is not), and the ROM's boot messages. 1 by default: the serial as the hello world of scope §6.3. */
#ifndef DEVUI_ARDUINO_SERIAL
#define DEVUI_ARDUINO_SERIAL 1
#endif

/* The shell's texts on the serial: in the flash on the ESP8266 (printf_P reads them there), plain elsewhere. */
#if !DEVUI_ARDUINO_SERIAL
namespace {
/* the arguments are still evaluated and checked against the format, as Serial.printf's */
#if defined(__GNUC__)
__attribute__((format(printf, 1, 2)))
#endif
inline int devuiNoSerial(const char *, ...)
{
    return 0;
}
} // namespace
#define DEVUI_FMT(s) s
#define DEVUI_PRINTF devuiNoSerial
#elif defined(ARDUINO_ARCH_ESP8266)
#define DEVUI_FMT(s) PSTR(s)
#define DEVUI_PRINTF Serial.printf_P
#else
#define DEVUI_FMT(s) s
#define DEVUI_PRINTF Serial.printf
#endif

DevUIClass DevUI;

namespace {

/* ---- the threads of devui_cb.h: FreeRTOS on the board (as devui_esp.c), the PC's in tests/arduino; none on the
 * ESP8266, where the sketch and the SDK share one thread ---- */
#if defined(ARDUINO_ARCH_ESP8266)
#elif defined(ESP_PLATFORM)
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

void syncLock(void *)
{
    taskENTER_CRITICAL(&s_mux);
}

void syncUnlock(void *)
{
    taskEXIT_CRITICAL(&s_mux);
}

void *syncSelf(void *)
{
    return xTaskGetCurrentTaskHandle();
}

void syncPause(void *)
{
    vTaskDelay(1); /* a tick: a task of higher priority than the SDK's, waiting, lets it finish the call */
}
#else
std::mutex s_mutex;

void syncLock(void *)
{
    s_mutex.lock();
}

void syncUnlock(void *)
{
    s_mutex.unlock();
}

void *syncSelf(void *)
{
    static thread_local char me; /* one address per thread, for its whole life */
    return &me;
}

void syncPause(void *)
{
    std::this_thread::yield();
}
#endif

/* The program's state: one SDK, one shell. Constant-initialized (no constructor runs), so the order in which static
 * objects are built never matters to it. */
#if defined(ARDUINO_ARCH_ESP8266)
devui_cb_group_t s_cbs = {{nullptr, nullptr, nullptr, nullptr, nullptr}, nullptr};
#else
devui_cb_group_t s_cbs = {{syncLock, syncUnlock, syncSelf, syncPause, nullptr}, nullptr};
#endif
devui_cb_slot_t s_appMessage; /* the app's pair (DevUIClass::MessageCallback, ctx); zeroed: none */
devui_cb_slot_t s_appEvent;   /* the app's pair (DevUIClass::EventCallback, ctx) */
/* devui_pair_begin once per limbo (the SDK keeps the code alive by itself); the SDK's task and begin's task */
#if defined(ARDUINO_ARCH_ESP8266)
/* one thread: a plain flag with std::atomic's four calls (the lx106 has no atomic instructions) */
struct Flag {
    bool v;
    bool load() const
    {
        return v;
    }
    void store(bool x)
    {
        v = x;
    }
    bool exchange(bool x)
    {
        bool was = v;
        v = x;
        return was;
    }
    bool compare_exchange_strong(bool &expected, bool x)
    {
        if (v != expected) {
            expected = v;
            return false;
        }
        v = x;
        return true;
    }
};
Flag s_pairingAsked{false};
#else
std::atomic<bool> s_pairingAsked{false};
#endif

/* An exception of the app's callback, stopped here: told on the serial, and the SDK goes on. */
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
#define DEVUI_TRY try
#define DEVUI_CATCH(which)                                                                                             \
    catch (const std::exception &e)                                                                                    \
    {                                                                                                                  \
        DEVUI_PRINTF(DEVUI_FMT("DevUI: exceção no callback %s, descartada: %s\n"), which, e.what());                   \
    }                                                                                                                  \
    catch (...)                                                                                                        \
    {                                                                                                                  \
        DEVUI_PRINTF(DEVUI_FMT("DevUI: exceção no callback %s, descartada\n"), which);                                 \
    }
#else
#define DEVUI_TRY
#define DEVUI_CATCH(which)
#endif

void callAppMessage(const devui_msg_t *m)
{
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *ctx;
    if (devui_cb_begin(&s_cbs, &s_appMessage, &call, &fn, &ctx)) {
        DEVUI_TRY
        {
            reinterpret_cast<DevUIClass::MessageCallback>(fn)(m, ctx);
        }
        DEVUI_CATCH("onMessage")
        devui_cb_end(&s_cbs, &call);
    }
}

void callAppEvent(const devui_event_t *ev)
{
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *ctx;
    if (devui_cb_begin(&s_cbs, &s_appEvent, &call, &fn, &ctx)) {
        DEVUI_TRY
        {
            reinterpret_cast<DevUIClass::EventCallback>(fn)(ev, ctx);
        }
        DEVUI_CATCH("onEvent")
        devui_cb_end(&s_cbs, &call);
    }
}

/* ---- the trampolines the SDK calls, in its task ---- */
void onSdkMessage(const devui_msg_t *m, void *)
{
    callAppMessage(m);
}

void onSdkEvent(const devui_event_t *ev, void *)
{
    switch (ev->type) {
    case DEVUI_EV_ONLINE: /* the owner is known now: with one, the SDK answers DEVUI_ERR_HAS_OWNER */
        if (!s_pairingAsked.load()) {
            devui_err_t r = devui_pair_begin();
            s_pairingAsked.store(r == ESP_OK || r == DEVUI_ERR_HAS_OWNER);
            if (r != ESP_OK && r != DEVUI_ERR_HAS_OWNER) {
                DEVUI_PRINTF(DEVUI_FMT("DevUI: pareamento: devui_pair_begin: %s (0x%x)\n"), esp_err_to_name(r),
                             (unsigned)r);
            }
        }
        break;
    case DEVUI_EV_PAIR_CODE: { /* the link only: the contract line comes from the port's log once the cloud has the
                                * code (devui_arduino_pair_line, F2 T12.9e); no link without a code */
        char line[DEVUI_PAIR_LINE_MAX];
        if (ev->pair_url != nullptr && devui_pair_line(line, ev->pair_code, ev->pair_ttl_s) > 0) {
            DEVUI_PRINTF(DEVUI_FMT("DevUI: ou abra %s\n"), ev->pair_url);
        }
        break;
    }
    case DEVUI_EV_PAIR_BUTTON:
        DEVUI_PRINTF(DEVUI_FMT("DevUI: pareamento pelo botão: o portal pede os apertos por %u s\n"),
                     (unsigned)ev->pair_ttl_s);
        break;
    case DEVUI_EV_PAIRED:
        DEVUI_PRINTF(DEVUI_FMT("DevUI: pareada: a placa tem dono\n"));
        break;
    case DEVUI_EV_UNPAIRED: /* unlinked, or a reset: a new code at the next connection in the limbo */
        s_pairingAsked.store(false);
        DEVUI_PRINTF(DEVUI_FMT("DevUI: sem dono\n"));
        break;
    default:
        break;
    }
    callAppEvent(ev);
}

/* The trampolines in the SDK (devui_on_* keeps them as one pair each; putting the same pair again is harmless). */
void attach()
{
    devui_on_message(onSdkMessage, nullptr);
    devui_on_event(onSdkEvent, nullptr);
}

/* Scope §6.12, F2 T11.3: the port keeps the key in a partition `devui` of its own when the table has one (the SDK's,
 * ports/esp-idf/devui/partitions.csv); the default tables of the Arduino core have none, so the key goes to the common
 * `nvs`, which the core erases by itself when nvs_flash_init finds no free pages (initArduino), as an erase of the
 * flash does. keyPlace looks before devui_start (whether the key is there, never its bytes) for the two ways a board
 * gets a new identity from its partition table (review of F0 T7.14), and for the board that keeps running on a table
 * without `devui` (F2 DP39):
 *   - no `devui`, and no key in the nvs: the key is born in the common nvs. On a board that ran the SDK's table, this
 *     is also what an upload with the core's default table leaves: `devui` (0x3D0000, after the app slots, F2
 *     DP39) is still there, but outside this table, so the SDK does not see it;
 *   - no `devui`, and the key in the nvs: the identity lives in the common nvs, which an erase or the core itself
 *     can wipe; told at each start, so a sketch built without the SDK's table never goes unnoticed;
 *   - `devui` with no key, and a key in the common nvs: the board ran a default table and now has the SDK's; the SDK
 *     makes another key in `devui`, and the earlier one stays behind in the nvs, unused.
 * start tells each only after devui_start succeeded, when the key was born: a start that fails (no radio on, scope
 * §6.12) made none and says so itself. The namespace and the key's name are the port's (open_nvs and
 * load_or_create_key in devui_esp.c); tests/arduino fakes the NVS and the partition table. */
#if !defined(ARDUINO_ARCH_ESP8266)
enum class KeyPlace { Kept, KeptInNvs, NewInNvs, NewBesideOld };

/* 1: the key is in the namespace "devui" of this NVS partition (nullptr: the common nvs); 0: it is not; -1: the NVS
 * failed (devui_start meets it and tells it). Read only: a namespace that does not exist is not created. */
int keyIn(const char *partition)
{
    nvs_handle_t h;
    size_t len = 0;
    esp_err_t r = partition != nullptr ? nvs_open_from_partition(partition, "devui", NVS_READONLY, &h)
                                       : nvs_open("devui", NVS_READONLY, &h);
    if (r == ESP_OK) {
        r = nvs_get_blob(h, "key", nullptr, &len);
        nvs_close(h);
    }
    return r == ESP_OK ? 1 : r == ESP_ERR_NVS_NOT_FOUND ? 0 : -1;
}

KeyPlace keyPlace()
{
    int common = keyIn(nullptr);
    if (esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "devui") == nullptr) {
        return common == 0 ? KeyPlace::NewInNvs : common == 1 ? KeyPlace::KeptInNvs : KeyPlace::Kept;
    }
    /* the key's own partition: an erase of the app's nvs leaves it. The port initializes it in devui_start; doing it
     * here first is the same (the IDF returns at once for a partition already initialized), and an error of it is
     * the port's to tell */
    if (common != 1 || nvs_flash_init_partition("devui") != ESP_OK) {
        return KeyPlace::Kept;
    }
    return keyIn("devui") == 0 ? KeyPlace::NewBesideOld : KeyPlace::Kept;
}

void warnNewIdentity()
{
    DEVUI_PRINTF("DevUI: aviso: identidade nova: não havia chave na nvs, e o SDK acabou de criar uma. Ela fica na "
                  "partição \"nvs\" comum (a tabela não tem a partição \"devui\"): apagar a nvs (um erase da flash, ou o "
                  "core, que a apaga sozinho quando ela enche) troca o device_id, e a placa precisa ser pareada de "
                  "novo.\n");
    DEVUI_PRINTF("DevUI: se esta placa já rodou um firmware com a tabela de partições do SDK e estava pareada, a "
                  "identidade dela continua na partição \"devui\" (0x3D0000, depois dos apps), que a tabela desta "
                  "gravação (a padrão do core) não tem: o SDK não a enxerga. Para voltar a ela, grave de novo com a "
                  "tabela do SDK (o partitions.csv da pasta do exemplo da biblioteca; o README diz como) e sem apagar "
                  "a flash; até lá, não formate o SPIFFS nem o LittleFS da tabela padrão, que cobre essa região.\n");
}

void warnNoDevuiPartition()
{
    DEVUI_PRINTF("DevUI: aviso: a tabela de partições não tem a partição \"devui\" (a tabela padrão do core): a "
                  "identidade desta placa está na \"nvs\" comum, que um erase da flash ou o próprio core (quando ela "
                  "enche) apaga, trocando o device_id. Use a tabela do SDK: o partitions.csv da pasta do exemplo e, "
                  "no Arduino IDE, o esquema \"Minimal SPIFFS\" (o README diz como). Com ela, a placa ganha "
                  "identidade nova na \"devui\" e precisa ser pareada de novo; se já rodou a tabela do SDK, a "
                  "identidade de antes continua na \"devui\" (0x3D0000) e volta.\n");
}

void warnOldIdentityLeft()
{
    DEVUI_PRINTF("DevUI: aviso: identidade nova: a tabela de partições agora tem a partição \"devui\", que estava sem "
                  "chave, e a chave de antes está na \"nvs\" comum (de um firmware gravado com a tabela padrão do "
                  "core). O SDK guarda a chave na \"devui\" e acabou de criar outra: para a nuvem, esta é outra placa "
                  "(device_id novo), e precisa ser pareada de novo. A chave antiga não foi apagada nem movida: ficou "
                  "na nvs comum, sem uso.\n");
}

#endif /* !ARDUINO_ARCH_ESP8266: keyPlace */

} // namespace

/* The core's contract line (F2 T12.9e), "pair code XXXX-XXXX ttl=NNN": written to the log only for a code the cloud
 * has (devui_conn.h, decision of 23/10). The port's log stops at WARN here (the ESP32's LOG_LOCAL_LEVEL, the ESP8266's
 * DEVUI_8266_LOG_LEVEL), so its l_write hands this INFO line over, and it goes on Serial as the ESP-IDF's log has it
 * after its "I (...) ": "devui: pair code XXXX-XXXX ttl=NNN". The portal reads it from the USB. */
extern "C" void devui_arduino_pair_line(const char *line)
{
    DEVUI_PRINTF(DEVUI_FMT("devui: %s\n"), line);
}

/* The port's INFO lines about the build's trust (F3 T0.4), "confiança: perfil ..., N raiz(es), 3 chave(s) de ordens"
 * and "ordens: tratador ligado ...", which the WARN level would drop: on Serial the same way. */
extern "C" void devui_arduino_info_line(const char *line)
{
    DEVUI_PRINTF(DEVUI_FMT("devui: %s\n"), line);
}

/* thing.begin: devui_thing_begin of the ports, which has the schema's engine in place first. */
extern "C" devui_err_t devui_arduino_start(const devui_config_t *cfg);
extern "C" devui_err_t devui_arduino_start(const devui_config_t *cfg)
{
    return DevUI.begin(*cfg);
}

devui_err_t DevUIClass::begin(const DevUIBundle &ui)
{
    return begin(ui, nullptr);
}

devui_err_t DevUIClass::begin(const DevUIBundle &ui, const char *fw_version)
{
    /* DEVUI_CONFIG_DEFAULT() names only the endpoint, by designated initializers: in C++ (20) the other fields are
     * zero as in C, but GCC and Clang warn about each with -Wextra (-Wmissing-field-initializers) */
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    cfg.bundle = ui.bundle;
    cfg.bundle_size = ui.bundle_size;
    cfg.manifest = ui.manifest;
    cfg.manifest_size = ui.manifest_size;
    cfg.fw_version = fw_version;
    if (ui.bundle_sig != nullptr) { /* F3 T4.2: signed by the packer */
        cfg.bundle_sig = ui.bundle_sig;
        cfg.bundle_sig_size = DEVUI_BUNDLE_SIG_LEN;
    }
    return start(cfg);
}

devui_err_t DevUIClass::begin(const devui_config_t &cfg)
{
    return start(cfg);
}

devui_err_t DevUIClass::start(const devui_config_t &cfg)
{
#if DEVUI_ARDUINO_SERIAL
    if (!Serial) { /* the hello world of §6.3 calls no Serial.begin, and the code goes to the serial */
        Serial.begin(115200);
    }
#endif
#if !defined(ARDUINO_ARCH_ESP8266)
#ifndef DEVUI_ARDUINO_LOG_LEVEL
#define DEVUI_ARDUINO_LOG_LEVEL 2
#endif
    /* the SDK's warnings (the core's default level is ERROR), or what -DDEVUI_ARDUINO_LOG_LEVEL asks */
    esp_log_level_set("devui", (esp_log_level_t)DEVUI_ARDUINO_LOG_LEVEL);
#endif
    /* a new start is a new limbo for the shell; a start refused (the SDK already runs) leaves the code asked */
    bool asked = s_pairingAsked.exchange(false);
    attach();
#if !defined(ARDUINO_ARCH_ESP8266)
    KeyPlace place = keyPlace(); /* with the SDK running, devui_start refuses below and nothing is told */
#endif
    devui_err_t r = devui_start(&cfg);
    if (r != ESP_OK) {
        bool none = false;
        s_pairingAsked.compare_exchange_strong(none, asked); /* unless the SDK's task asked meanwhile */
        DEVUI_PRINTF(DEVUI_FMT("DevUI: devui_start: %s (0x%x)\n"), esp_err_to_name(r), (unsigned)r);
        if (r == ESP_ERR_INVALID_CRC) { /* F2 T11.2: the SDK compares the manifest with the container it embeds */
            DEVUI_PRINTF(DEVUI_FMT("DevUI: erro: o devui_bundle.h não confere: o container_sha256 do manifesto não é o "
                                   "SHA-256 do contêiner (o arquivo foi editado à mão, ou mistura dois empacotamentos). "
                                   "Rode `devui pack web/` de novo; o SDK não sobe com ele.\n"));
        }
    }
#if !defined(ARDUINO_ARCH_ESP8266)
    else if (place == KeyPlace::NewInNvs) {
        warnNewIdentity();
    } else if (place == KeyPlace::KeptInNvs) {
        warnNoDevuiPartition();
    } else if (place == KeyPlace::NewBesideOld) {
        warnOldIdentityLeft();
    }
#endif
    return r;
}

devui_err_t DevUIClass::stop()
{
    return devui_stop();
}

void DevUIClass::onMessage(MessageCallback cb, void *ctx)
{
    devui_cb_put(&s_cbs, &s_appMessage, reinterpret_cast<devui_cb_fn_t>(cb), ctx);
    attach();
}

void DevUIClass::onEvent(EventCallback cb, void *ctx)
{
    devui_cb_put(&s_cbs, &s_appEvent, reinterpret_cast<devui_cb_fn_t>(cb), ctx);
    attach();
}

devui_err_t DevUIClass::send(uint16_t session, const void *data, size_t len, uint32_t flags)
{
    return devui_send(session, data, len, flags);
}

devui_err_t DevUIClass::reply(const devui_msg_t *req, const void *data, size_t len)
{
    return devui_reply(req, data, len);
}

devui_err_t DevUIClass::replyReadOnly(const devui_msg_t *req, const void *data, size_t len)
{
    return devui_reply_read_only(req, data, len);
}

devui_err_t DevUIClass::sessionInfo(uint16_t session, devui_session_info_t *out)
{
    return devui_session_info(session, out);
}

devui_status_t DevUIClass::status()
{
    return devui_status();
}

devui_err_t DevUIClass::pairBegin()
{
    return devui_pair_begin();
}

devui_err_t DevUIClass::pairConfirm()
{
    return devui_pair_confirm();
}

devui_err_t DevUIClass::factoryReset()
{
    return devui_factory_reset();
}

devui_err_t DevUIClass::local()
{
    return devui_local();
}

devui_err_t DevUIClass::localSecret(char *out, size_t size)
{
    return devui_local_secret(out, size);
}

devui_err_t DevUIClass::localSecretRenew()
{
    return devui_local_secret_renew();
}

devui_err_t DevUIClass::trustOrderLocal(const uint8_t *order, size_t len)
{
    return devui_trust_order_local(order, len);
}

devui_err_t DevUIClass::audit(const char *text)
{
    return devui_audit(text);
}

devui_err_t DevUIClass::notify(const char *text, uint8_t kind, uint8_t level, const char *route)
{
    return devui_notify(text, kind, level, route);
}

devui_err_t DevUIClass::alarmsSet(uint16_t n, const char *tag, AlarmCallback alarm, AlarmsCallback cb, void *ctx)
{
    return devui_alarms_set(n, tag, alarm, cb, ctx);
}

devui_err_t DevUIClass::alarmsGet(AlarmsCallback cb, void *ctx)
{
    return devui_alarms_get(cb, ctx);
}

devui_err_t DevUIClass::sessionClose(uint16_t session, uint16_t reason)
{
    return devui_session_close(session, reason);
}

devui_err_t DevUIClass::vaultPskText(char *out, size_t size)
{
    return devui_vault_psk_text(out, size);
}

devui_err_t DevUIClass::vaultReset(bool newPsk)
{
    return devui_vault_reset(newPsk);
}

devui_err_t DevUIClass::vaultEnroll(bool open)
{
    return devui_vault_enroll(open);
}

devui_err_t DevUIClass::call(const char *alias, const void *data, size_t len, CallCallback cb, void *ctx,
                             uint32_t timeout_ms)
{
    return devui_call(alias, data, len, timeout_ms, cb, ctx);
}

devui_err_t DevUIClass::fetch(const devui_fetch_request_t *req, FetchCallback cb, void *ctx)
{
    return devui_fetch(req, cb, ctx);
}

devui_err_t DevUIClass::fetchGet(const char *url, FetchCallback cb, void *ctx, const uint8_t *tag, uint32_t max)
{
    return devui_fetch_get(url, tag, max, cb, ctx);
}

devui_err_t DevUIClass::dbRequest(uint8_t scope, const char *op, const char *table, const char *query, DbCallback cb,
                                  void *ctx)
{
    return devui_db_request(scope, op, table, query, cb, ctx);
}

devui_err_t DevUIClass::dbInsert(uint8_t scope, const char *table, const char *record, DbCallback cb, void *ctx)
{
    return devui_db_insert(scope, table, record, cb, ctx);
}

devui_err_t DevUIClass::dbUpdate(uint8_t scope, const char *table, const char *id, const char *set, DbCallback cb,
                                 void *ctx)
{
    return devui_db_update(scope, table, id, set, cb, ctx);
}

devui_err_t DevUIClass::dbDelete(uint8_t scope, const char *table, const char *id, DbCallback cb, void *ctx)
{
    return devui_db_delete(scope, table, id, cb, ctx);
}

devui_err_t DevUIClass::dbFind(uint8_t scope, const char *table, const char *query, DbCallback cb, void *ctx)
{
    return devui_db_find(scope, table, query, cb, ctx);
}

devui_err_t DevUIClass::dbAggregate(uint8_t scope, const char *table, const char *query, DbCallback cb, void *ctx)
{
    return devui_db_aggregate(scope, table, query, cb, ctx);
}

devui_err_t DevUIClass::dbQueue(uint8_t where, uint16_t maxRecords, size_t maxBytes)
{
    return devui_db_queue(where, maxRecords, maxBytes);
}

devui_err_t DevUIClass::getPrefs(devui_prefs_t *out)
{
    return devui_get_prefs(out);
}

/* The linker takes the contract's engine only into a sketch that calls publish: nothing else here names it. */
devui_err_t DevUIClass::publish(const devui_contract_t *contract, const void *state)
{
    return devui_publish(contract, state);
}

int64_t DevUIClass::timeMs()
{
    return devui_time_ms();
}

devui_err_t DevUIClass::historyStatus(devui_history_status_t *out)
{
    return devui_history_status(out);
}

devui_err_t DevUIClass::historyFlush(uint32_t timeoutMs)
{
    return devui_history_flush(timeoutMs);
}

devui_err_t DevUIClass::historyGive(uint32_t id, const void *records, size_t len, size_t *used)
{
    return devui_history_give(id, records, len, used);
}

const char *DevUIClass::deviceId()
{
    return devui_device_id();
}

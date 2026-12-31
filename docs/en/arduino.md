<!-- pt-BR: 51c394bd636260d8 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# The Arduino library

The `ThingFace` library (the class `DevUI`, the header `DevUI.h`) is a thin C++ shell over the SDK in C, for the ESP32
family on the Arduino core 3.3 (ESP-IDF 5.5) and on PlatformIO with pioarduino, and for the ESP8266 on the core 3.1.2
([The SDK on the ESP8266](esp8266.md), in Portuguese). Each method is one function of `devui.h`, with the same
arguments, the same errors and the same task rules: the contract is the [C API reference](referencia/devui-h.md)'s.

## Installing

**PlatformIO:** put the library in the project's `lib_deps`, with the owner `thingface-com`. For an ESP32:

```ini
[env:esp32dev]
platform = https://github.com/pioarduino/platform-espressif32/releases/download/55.03.312-1/platform-espressif32.zip
board = esp32dev
framework = arduino
board_build.partitions = .pio/libdeps/esp32dev/ThingFace/extras/partitions.csv
monitor_speed = 115200
lib_deps = thingface-com/ThingFace
```

- `esp32dev`, in the path of the table, is the name of the environment (what is between brackets, after `env:`): change it in both places.
- PlatformIO Core must be 6.2.0 or newer, as the platform asks. On Windows, run `pio` from PowerShell or cmd: the platform refuses Git Bash.
- `pio pkg install` downloads the library, and the examples are in `.pio/libdeps/esp32dev/ThingFace/examples`. To start from `Hello`, copy its
  `Hello.ino` and `devui_bundle.h` to `src/`.
- On the ESP8266 the platform and the flash are others: the step by step is in the
  [README of `Hello8266`](../arduino/examples/Hello8266/README.md), in Portuguese.

**Arduino IDE:** in **Tools > Manage Libraries**, search for **ThingFace** and install the one by ThingFace. It entered the catalog on
28/12/2026; if the search does not show it yet, download the `.zip`
from the [library's repository](https://github.com/thingface-com/thingface-arduino) (**Code > Download ZIP**) and use **Sketch > Include Library > Add
.ZIP Library**. The examples show up in **File > Examples > ThingFace**.

In both, there is a library with a similar name, `ThingfaceClient`, which is not ours. ThingFace's already points to the production cloud. The
SDK's repository is needed only to point to another cloud: the [CLI](cli.md), which packs the page and generates the schema's code, comes in the
library, in `extras/devui/devui.py`.

**New project?** Start with the [LED guide](quickstart.md) and the [schema](esquema.md), where the board changes variables and the SDK takes care of
the messages. This page is the reference of the `DevUI` class, for whoever sends and receives their own messages.

## The naming rule

The method is the C function's name **without the `devui_` prefix, in camelCase**: `devui_factory_reset` is
`factoryReset`, `devui_db_insert` is `dbInsert`, `devui_get_prefs` is `getPrefs`. The exceptions are Arduino's habits:

- `begin` is `devui_start`: `DevUI.begin(DEVUI_BUNDLE)` starts the SDK with `DEVUI_CONFIG_DEFAULT()` and the interface
  `devui_bundle.h` embeds; `DevUI.begin(cfg)`, with a whole `devui_config_t` (`project_key`, `fw_version`, the
  options...), which is copied;
- the callbacks' `ctx` and the `flags` of `send` are optional (`nullptr` and `0`, bytes);
- the pairing code goes to `Serial` with no call of the sketch (unless with `DEVUI_ARDUINO_SERIAL=0`, below);
- **`DevUI.call` takes its parameters in another order than `devui_call`:** the callback and its `ctx` come before the
  timeout, so the timeout may be left out. In C, `devui_call(alias, data, len, timeout_ms, cb, ctx)`; on Arduino,
  `DevUI.call(alias, data, len, cb, ctx = nullptr, timeout_ms = 0)` (0 is the most, 10 s).

## The methods

| Arduino | C | What it does |
|---|---|---|
| `begin(const DevUIBundle &ui)` | `devui_start` | starts the SDK with the default configuration and this interface |
| `begin(const devui_config_t &cfg)` | `devui_start` | starts the SDK with a whole configuration |
| `stop()` | `devui_stop` | stops the SDK |
| `onMessage(cb, ctx)` | `devui_on_message` | the callback of the tabs' messages |
| `onEvent(cb, ctx)` | `devui_on_event` | the callback of the events (after `begin`'s handler, which puts the code on the serial) |
| `send(session, data, len, flags)` | `devui_send` | sends to a tab, or to all (`DEVUI_ALL`) |
| `reply(req, data, len)` | `devui_reply` | answers a request of the page |
| `replyReadOnly(req, data, len)` | `devui_reply_read_only` | answers a request that only read: the call of the API or of another board leaves no record ([Confirmation](confirmacao.md#the-answer-that-only-reads)) |
| `sessionInfo(session, &info)` | `devui_session_info` | whether the session is open, its role and its kind |
| `status()` | `devui_status` | stopped, connecting or online |
| `pairBegin()` | `devui_pair_begin` | asks for a pairing code |
| `pairConfirm()` | `devui_pair_confirm` | confirms the pairing by the button |
| `factoryReset()` | `devui_factory_reset` | factory reset: tells the cloud and erases the owner and the SDK's data; the `device_id` stays |
| `local()` | `devui_local` | the local mode ([Local mode](modo-local.md)) |
| `localSecret(text, size)` | `devui_local_secret` | the local password |
| `localSecretRenew()` | `devui_local_secret_renew` | draws another local password |
| `trustOrderLocal(order, len)` | `devui_trust_order_local` | a trust order brought by a local path |
| `audit(text)` | `devui_audit` | a business event in the device's log |
| `notify(text, kind, level, route)` | `devui_notify` | a notice (`DEVUI_NOTICE`) or an alert (`DEVUI_ALERT`) on the phone of who allowed it ([Phone features](recursos-do-celular.md)) |
| `alarmsSet(n, tag, alarm, cb, ctx)` | `devui_alarms_set` | the board's list of alarms on the phones: `alarm` gives one at a time |
| `alarmsGet(cb, ctx)` | `devui_alarms_get` | the version, the number and the tag of the list in force |
| `sessionClose(session, reason)` | `devui_session_close` | the firmware closes a session (4405 refuses a machine) |
| `call(alias, data, len, cb, ctx, timeout_ms)` | `devui_call` | calls another board by its alias (the order above) |
| `dbInsert(scope, table, record, cb, ctx)` | `devui_db_insert` | writes a record ([Database](banco-de-dados.md)) |
| `dbUpdate(scope, table, id, set, cb, ctx)` | `devui_db_update` | changes fields of a record |
| `dbDelete(scope, table, id, cb, ctx)` | `devui_db_delete` | removes a record |
| `dbFind(scope, table, query, cb, ctx)` | `devui_db_find` | finds records |
| `dbAggregate(scope, table, query, cb, ctx)` | `devui_db_aggregate` | sum, average, minimum, maximum, count |
| `dbRequest(scope, op, table, query, cb, ctx)` | `devui_db_request` | the generic request to the database |
| `dbQueue(where, maxRecords, maxBytes)` | `devui_db_queue` | the queue of inserts with no cloud |
| `vaultPskText(text, size)` | `devui_vault_psk_text` | the vault mode's PSK, as a person types it |
| `vaultReset(newPsk)` | `devui_vault_reset` | erases the vault's access list (and, with `true`, draws a new PSK) |
| `vaultEnroll(open)` | `devui_vault_enroll` | opens or closes the enrollment in the vault |
| `getPrefs(&prefs)` | `devui_get_prefs` | the owner account's time zone and language ([The account's preferences](preferencias.md)) |
| `deviceId()` | `devui_device_id` | the `device_id` in base32, after `begin` |

**Send when the value changes.** A `DevUI.send` at every turn of `loop()` fills the send queue: `send` and `reply` start to answer
`ESP_ERR_NO_MEM`, and the page gets the same values over and over. Keep the last value you sent and compare before sending; for a
sensor that changes all the time, send at intervals, with `millis()`.

The types, the events and the constants are the same as C's (`devui_msg_t`, `devui_event_t`, `DEVUI_EV_*`,
`DEVUI_DB_*`...): `DevUI.h` includes `devui.h`.

The remote firmware update is the class `DevUIOta` (`#include <DevUIOta.h>`, before `DevUI.begin`), the same as the
ESP-IDF's `devui_ota`, on the ESP32 and the ESP8266: [Remote firmware update](ota.md), sections Arduino-ESP32 and
ESP8266.

## What each board does not have

- **Local mode:** the Arduino package is built without `CONFIG_DEVUI_LOCAL`; `local`, `localSecret` and
  `localSecretRenew` answer `ESP_ERR_NOT_SUPPORTED`, on the ESP32 and on the ESP8266.
- **Vault mode:** only on the ESP32 with `CONFIG_DEVUI_VAULT`, which the package does not turn on; without it, and
  always on the ESP8266, `vaultPskText`, `vaultReset` and `vaultEnroll` answer `ESP_ERR_NOT_SUPPORTED`.
- **ESP8266:** no trust orders; the database's queue in the RAM only (`dbQueue` with `DEVUI_DB_QUEUE_FLASH` answers
  `ESP_ERR_NOT_SUPPORTED`); a request to the database up to 1,011 B; messages of up to 1 KB. There, the API holds only
  in the sketch's thread (`setup()`, `loop()` and the SDK's callbacks), and nothing needs to be called in `loop()`.

## An example

```cpp
#include <WiFi.h>
#include <DevUI.h>
#include "devui_bundle.h"

void onWritten(const devui_db_result_t *r, void *) {
  Serial.printf("db: %u %.*s\n", r->status, (int)r->len, r->answer ? r->answer : "");
}

void onMessage(const devui_msg_t *m, void *) {
  DevUI.send(DEVUI_ALL, m->data, m->len);  // echo to every tab
  DevUI.dbInsert(DEVUI_DB_DEVICE, "creditos", "{\"valor\":550}", onWritten);
}

void setup() {
  WiFi.begin("network", "password");
  DevUI.onMessage(onMessage);
  DevUI.begin(DEVUI_BUNDLE);  // 1st boot: makes the key and puts the pairing code on the serial
}

void loop() {}
```

The sketch's `web/` folder becomes `devui_bundle.h` with `devui pack web/` ([CLI reference](cli.md#devui-pack)). A
firmware with no interface (in a product with its interface in the cloud) passes an empty `DevUIBundle`,
`{nullptr, 0, nullptr, 0, nullptr}`, and does not include `devui_bundle.h`
([Firmware without an interface](exemplo-led.md#firmware-without-an-interface)).

## The serial

`DevUI.begin` opens `Serial` at 115200 when the sketch has not, and the shell writes there the pairing code and the
warnings of where the key is. On a board whose UART0 TX pin drives something else (a relay), build with
`-D DEVUI_ARDUINO_SERIAL=0` (on PlatformIO, in `build_flags`): the shell never calls `Serial.begin` nor writes to
`Serial`, and the code reaches the app by the events `DEVUI_EV_PAIR_CODE` and `DEVUI_EV_PAIR_CODE_ACCEPTED`, for the
product's display or page.

## The partition table

The board's key lives in the `devui` partition of the SDK's table, which the library carries in the `partitions.csv` of
each example's folder and in `extras/partitions.csv`. In the Arduino IDE, keep `partitions.csv` in the sketch's folder
and pick **Tools > Partition Scheme > "Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)"**; on PlatformIO,
`board_build.partitions = .pio/libdeps/<environment>/ThingFace/extras/partitions.csv`. With the core's default table, the board makes a new
identity in the common `nvs` and warns on the serial.

## ESP32 without PSRAM

On the classic ESP32 without PSRAM, the core's mbedTLS as it ships holds ~40 KB in the SDK's connection, and a second
TLS of the app (an HTTPS API) may not fit. The recommended recipe is to rebuild the core's mbedTLS with dynamic
buffers: [ESP32 without PSRAM on Arduino](esp32-sem-psram.md).

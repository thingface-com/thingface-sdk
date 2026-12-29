# ThingFace (Arduino and PlatformIO)

The device's web UI (the one the sketch ships, or the one published for the product), served by the ThingFace cloud
behind a login over one outbound WSS connection. `DevUI` is a thin C++ layer over the SDK's C99 core and its ESP-IDF
port, for the ESP32 family on the Arduino core 3.3 (ESP-IDF 5.5; built on 3.3.12) and on PlatformIO with pioarduino;
and over a port of its own for the ESP8266 (below). The
library carries the core of the SDK and `esp_websocket_client` 1.8.0 (Apache-2.0, unmodified, NOTICE); it needs no
other library.

```cpp
#include <WiFi.h>
#include <DevUI.h>
#include "devui_bundle.h"
void onMessage(const devui_msg_t *m, void *) { DevUI.send(DEVUI_ALL, m->data, m->len); }
void setup() {
  WiFi.begin("rede", "senha");
  DevUI.onMessage(onMessage);
  DevUI.begin(DEVUI_BUNDLE);   // 1º boot: gera a chave e põe o código de pareamento na serial
}
void loop() {}
```

`examples/Hello` is this sketch, with its page in `web/` and the `devui_bundle.h` that `devui pack web/` writes from it.
`examples/Ola`, `Formulario` and `Painel` are the twins of the SDK's ESP-IDF examples of the same names (a greeting
with the three levels of confirmation, a form of settings kept in the NVS, a live panel of the board), each with the
same page and messages.

## Installing

- **PlatformIO:** `lib_deps = thingface-com/ThingFace@^1.32.2` (the owner is `thingface-com`, with the hyphen). On the ESP32, with
  `board_build.partitions = .pio/libdeps/<environment>/ThingFace/extras/partitions.csv`.
- **Arduino IDE:** Tools > Manage Libraries, search for `ThingFace`, the one by ThingFace. If the search does not show it yet, Sketch > Include
  Library > Add .ZIP Library, with the `.zip` of <https://github.com/thingface-com/thingface-arduino> (Code > Download ZIP).

`ThingfaceClient`, in both registries, is another project's. This library already points to the production cloud.

## The methods

Each method of `DevUI` is one function of `devui.h` (the SDK's C API, `docs/referencia/devui-h.md`), with the same
arguments, errors and threads. **The name is the C one without the `devui_` prefix, in camelCase**:
`devui_factory_reset` is `factoryReset`, `devui_db_insert` is `dbInsert`. The exceptions are Arduino's habits: `begin`
is `devui_start` (`begin(DEVUI_BUNDLE)` with `DEVUI_CONFIG_DEFAULT()` and the UI of `devui_bundle.h`, or
`begin(cfg)` with a whole `devui_config_t`); the callbacks' `ctx` and the `flags` of `send` are optional; and
**`DevUI.call` takes its parameters in another order than `devui_call`**: the callback and its `ctx` come before the
timeout, so the timeout may be left out (`devui_call(alias, data, len, timeout_ms, cb, ctx)` in C,
`DevUI.call(alias, data, len, cb, ctx = nullptr, timeout_ms = 0)` here; 0 is the most, 10 s).

| Arduino | C |
|---|---|
| `begin(const DevUIBundle &)`, `begin(const devui_config_t &)` | `devui_start` |
| `stop()` | `devui_stop` |
| `onMessage(cb, ctx)`, `onEvent(cb, ctx)` | `devui_on_message`, `devui_on_event` |
| `send(session, data, len, flags)`, `reply(req, data, len)` | `devui_send`, `devui_reply` |
| `replyReadOnly(req, data, len)` | `devui_reply_read_only` (only for a request that did nothing: the call leaves no record) |
| `sessionInfo(session, &out)`, `status()` | `devui_session_info`, `devui_status` |
| `pairBegin()`, `pairConfirm()`, `factoryReset()` | `devui_pair_begin`, `devui_pair_confirm`, `devui_factory_reset` |
| `local()`, `localSecret(out, size)`, `localSecretRenew()` | `devui_local`, `devui_local_secret`, `devui_local_secret_renew` |
| `trustOrderLocal(order, len)` | `devui_trust_order_local` |
| `audit(text)` | `devui_audit` |
| `sessionClose(session, reason)` | `devui_session_close` |
| `call(alias, data, len, cb, ctx, timeout_ms)` | `devui_call` (another order: above) |
| `dbInsert`, `dbUpdate`, `dbDelete`, `dbFind`, `dbAggregate`, `dbRequest` | `devui_db_insert`, `devui_db_update`, `devui_db_delete`, `devui_db_find`, `devui_db_aggregate`, `devui_db_request` |
| `dbQueue(where, maxRecords, maxBytes)` | `devui_db_queue` |
| `vaultPskText(out, size)`, `vaultReset(newPsk)`, `vaultEnroll(open)` | `devui_vault_psk_text`, `devui_vault_reset`, `devui_vault_enroll` |
| `getPrefs(&out)` | `devui_get_prefs` |
| `deviceId()` | `devui_device_id` |

What a build leaves out answers `ESP_ERR_NOT_SUPPORTED`: the package is built without `CONFIG_DEVUI_LOCAL` (so
`local`, `localSecret` and `localSecretRenew`, on the ESP32 and the ESP8266) and without `CONFIG_DEVUI_VAULT` (the
`vault*` methods; never on the ESP8266); on the ESP8266, `dbQueue` keeps the queue in the RAM only
(`DEVUI_DB_QUEUE_FLASH` is refused) and a request to the database goes up to 1,011 B. The same table, in Portuguese,
is in `docs/arduino.md`.

## Partitions, serial and flash mode

**Use the SDK's partition table.** The device's key lives in the partition `devui` of the SDK's table, which the
library carries in each example's folder (`partitions.csv`) and in `extras/partitions.csv`:

- Arduino IDE: keep `partitions.csv` in the sketch's folder (copy it into a sketch of your own) and pick Tools >
  Partition Scheme > "Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)".
- PlatformIO: `board_build.partitions = .pio/libdeps/<environment>/ThingFace/extras/partitions.csv`.
- A 2 MB flash: `extras/partitions-2mb.csv`, the same `nvs`, `otadata` and app at 0x10000, one app slot of
  1,949,696 B and no OTA (PlatformIO: `board_build.partitions` with it and `board_upload.flash_size = 2MB`).

With the core's default table the board makes a new identity in the common `nvs` and warns on the serial. An erase of
the whole flash erases the identity too, and the board must be paired again.

**The serial on a C3, S3 or C6 plugged by its own USB.** The pairing code goes to `Serial`, and on these chips the core
sends `Serial` to UART0 unless `ARDUINO_USB_CDC_ON_BOOT=1`: on a board with only the chip's USB (USB-Serial/JTAG), the
code never shows. Arduino IDE: Tools > USB CDC On Boot > "Enabled". PlatformIO: `build_flags = -D
ARDUINO_USB_CDC_ON_BOOT=1`, as the C3 and S3 environments of `platformio/platformio.ini` have it. A board with a
USB-UART chip on UART0 (CP210x, CH340) wants it off. On the C3, PlatformIO also wants `-D ARDUINO_USB_MODE=1` (the
board file `esp32-c3-devkitm-1` leaves it out, and without it the build stops on "`USBSerial` was not declared": the
C3 has only the USB-Serial/JTAG, the core's HWCDC); the Arduino IDE sets it by itself for the C3.

**The C3's flash in DIO.** A C3 whose 2nd stage bootloader is DIO (any board flashed by the ESP-IDF's defaults, as the
test) or whose flash module is DIO must run an app built in DIO too. A QIO app there runs (the cache reads it in the
bootloader's mode), but its own flash driver reads wrong: the NVS takes the `devui` partition for garbage, erases it at
each boot, and the board comes up with a new device_id every time, unpaired. DIO reads on every C3 module, so it is
what `platformio/platformio.ini` builds (`board_build.flash_mode = dio`). The mode is that of the core's prebuilt
libraries the app links (`dio_qspi` or `qio_qspi`), not of the image's header, which says DIO in both. Arduino IDE
(core 3.3.12): Tools > Flash Mode > "DIO"; its default for the C3, "QIO", links `qio_qspi`.

**A board whose serial pins are taken.** `DevUI.begin` opens `Serial` at 115200 when the sketch has not, and the
shell writes its lines there (the pairing code, the warnings of the key's place). On a board whose UART0 TX pin drives
something else (a relay on the TX of an ESP32-2432S028, the "Cheap Yellow Display", whose other pins are all taken),
that `Serial.begin` hands the pin back to the UART and each line toggles it. Build with `-D DEVUI_ARDUINO_SERIAL=0`
(PlatformIO: `build_flags`, which reach the library too): the shell never calls `Serial.begin` nor writes to `Serial`,
on the ESP32 and on the ESP8266. The pairing still runs as without it, and the code reaches the app as
`DEVUI_EV_PAIR_CODE` (`pair_code`, `pair_url`, `pair_ttl_s`) and `DEVUI_EV_PAIR_CODE_ACCEPTED`: show it on the board's
display or page. Out of the flag's reach: the ESP-IDF's own log (`ESP_LOGx`, the port's warnings), which goes to UART0
and reaches the pin only while the pin is the UART's (one taken by `pinMode` is not); the ROM's boot messages; and the
ESP8266's fatal message of BearSSL's stack, written straight to the UARTs. `tests/arduino/test_arduino_quiet.cpp`
checks it, with a control built with the serial on that must fail.

## Remote firmware update (OTA)

`#include <DevUIOta.h>` and `DevUIOta.begin("<the portal's Public key (hex)>", &hooks)` before `DevUI.begin` turn on
the SDK's remote firmware update for a product on a paid plan; `examples/Ota` shows its three hooks. On the ESP32
(core 3.3) the board downloads the signed image by HTTPS into the inactive slot of the SDK's table, and the new image
confirms itself after the restart or goes back by the bootloader's rollback: the library overrides the core's weak
`verifyRollbackLater()` so the core does not confirm it at the boot (a sketch with its own override does not link).
On the ESP8266 (core 3.1.2) the image comes over the SDK's own connection into the free space of the flash layout
(4m1m or 4m2m; 4m3m refuses every offer), is checked before `Update.end()`, and after the restart there is no way
back. Each chip's details and what the OTA costs: `docs/ota.md`, sections Arduino-ESP32 and ESP8266.

## ESP8266

The same library and the same API (`DevUI.h`) on the ESP8266 with 4 MB of flash, on the Arduino core 3.1.2 (Arduino
IDE: the board package "esp8266" 3.1.2; PlatformIO: `platform = espressif8266`). `examples/Hello8266` is the hello
world with the ESP8266's Wi-Fi header (`#include <ESP8266WiFi.h>`); `Ola`, `Formulario` and `Painel` use FreeRTOS and
are for the ESP32 only. The `partitions.csv` of the examples means nothing there. `examples/Hello8266/README.md`
(pt-BR) has the whole way from a new board to the echo on the page: the `platformio.ini`, `pio run`,
`pio run -t upload -t monitor`, the Arduino IDE's board package URL
(`https://arduino.esp8266.com/stable/package_esp8266com_index.json`) and the pairing.

**The endpoint and its roots come in the package.** The library of the registries is what `python tools/pack_arduino.py <dir>`, in the SDK's
repository, writes: it talks to
the production, `gw-v1.thingface.com:443` (since the 0.6.2), with the production roots of the ceremony of 19/11/2026
(`ports/esp-idf/devui/trust/release/roots.pem`), in `src/devui_endpoint_local.h`; it needs no CMake. A package for
the fleet already in the field, on `gw.thingface.com` and its staging chain: `--endpoint gw.thingface.com:443
--roots ports/esp-idf/devui/trust/staging/roots.pem`.
`--endpoint HOST:PORT --roots FILE` packs another cloud (a test setup, a self-host). On the ESP8266 the roots live in the
firmware (no trust orders): another cloud or other roots means flashing the board again.

**The trust orders come on too** (scope §10.5): the package carries the three order keys beside the roots, in
`src/devui_trust_gen.h`, and the ESP32's handler of `TRUST_ORDER` is on; at `DevUI.begin` the serial says
`devui: ordens: tratador ligado (3 chaves, N raiz(es) de origem)`. The production's package takes the keys that go with
its roots (the production ones, `ports/esp-idf/devui/trust/release/order-*.pub.pem`, with the api's ownership key); with
`--endpoint`, `--order-keys DIR` gives a self-host's (`order-active.pub.pem`, `order-backup.pub.pem`,
`order-continuity.pub.pem`), the staging ones by default.

**The serial is 115200** (`DevUI.begin` opens `Serial` at that speed when the sketch has not). Before the Wi-Fi is up,
`W devui: DNS: gw-v1.thingface.com recusado pelo lwIP (-6)` is normal (the SDK tries the cloud before there is a network,
and tries again when the IP comes); then `devui: pair code XXXX-XXXX ttl=NNN`, once per code. On a NodeMCU (CH340 or
CP2102) opening the port does not reset the board: press RST to see the code again.

**Nothing to call in `loop()`.** The ESP8266 has no task for the SDK: it runs in the sketch's thread, from a recurrent
function of the core, after each `loop()` and inside each `delay()` and `yield()` of the sketch, every 10 ms at most.
The callbacks run there too: short, no blocking.

**The SDK never waits for the network in `loop()`.** `send` and `reply` put the message in the SDK's queue; when the
way out is full (a congested Wi-Fi), `send` answers `ESP_ERR_NO_MEM` and `DEVUI_EV_TX_READY` comes when there is room,
as on the ESP32. The SDK's own frames (the upload of the UI, the acks, the credits) do not wait either: one that finds
no room is kept and sent again at a later turn, in order, never lost or repeated. The opening does not wait for the
network: the DNS and the TCP connection are asked of lwIP and looked at once a turn. Measured on a test board (ESP8266EX at
160 MHz, 18/10/2026), the longest gap between two turns of `loop()`:

| Situation | Longest gap of `loop()` |
|---|---|
| online, 4 tabs at 5 messages a second each and the board's echo to all of them | 6 to 15 ms |
| the network stalled online for 6 s (the gateway's TCP window shut), mid-upload of a 47 KB UI, 4 tabs sending | 10 to 12 ms (7.7 s before 18/10) |
| the network stalled for good: the connection ends after 10 s without progress and is retried | 36 to 37 ms (10.0 s before 18/10) |
| the gateway out of reach, a name that does not exist, a gateway that went down | 26 to 41 ms (5 s before 18/10) |

When the network comes back, what waited goes: in those runs no message was lost, repeated or reordered, and the
cloud accepted the UI (its SHA-256 checked). The connection that makes no progress for 10 s ends, as on the ESP32, and
the next attempt follows the usual backoff.

**What holds `loop()`, and is accepted (decision of 18/10):** the opening that a server answers. One step of the TLS
handshake cannot be cut: BearSSL verifies the server's chain and computes the key exchange in one call, ~1.02 s at
160 MHz and ~2.04 s at 80 MHz, once per connection; then the signature of the HELLO, 126 ms at 160 MHz (250 ms at
80 MHz). Online, nothing else comes near it. The factory reset (`DevUI.factoryReset()`) is the one call that may wait,
up to 10 s with the network stalled, to get the UNPAIR out before the data are erased.

**160 MHz is recommended, not required** (Tools > CPU Frequency; PlatformIO `board_build.f_cpu = 160000000L`): at
80 MHz it works (the SDK stops the software watchdog for that one long call, the hardware one stays on), but each
opening holds the sketch twice as long.

**Call the API from the sketch's thread only** (`setup()`, `loop()`, the SDK's callbacks, a function run by
`schedule_function` or `Ticker::attach_scheduled`). A handler of a Wi-Fi event or the callback of a `Ticker` attached
with `attach` runs in the system's context, and every call of the API from there (`begin`, `stop`, `send`, `reply`,
`pairBegin`, `pairConfirm`, `factoryReset`) is refused with `ESP_ERR_INVALID_STATE`, always, with a warning on the
serial (decision of 18/10): the SDK is not reentrant, and the system's context must not wait. `onMessage` and
`onEvent` too belong to the sketch's thread. Take the call to the sketch's thread with `schedule_function(...)` or
`Ticker::attach_scheduled(...)`.

**The "8266" profile**, on by itself on this core (`core/include/devui/devui_config.h`): up to 4 sessions (tabs) at
once, messages of up to 1 KB both ways (a page's message above it is refused by the lib with `TOO_LARGE`; the board's
`send` above 1,014 B answers `ESP_ERR_INVALID_SIZE`), and no signed trust orders (the board behaves as a firmware
without order keys: an order to move it to another endpoint is logged and dropped). The cloud learns each limit at the
connection; nothing else changes.

**Memory since the 1.13.0** (27/11/2026; ESP8266EX at 160 MHz, core 3.1.2, lwIP "v2 Lower Memory"; the lowest values
are the allocator's, `umm_free_heap_size_min()`). The hello world with measurement lines, on the 1.12.0 and on the
1.13.0:

| | 1.12.0 | 1.13.0 |
|---|---|---|
| the same sketch without the SDK, Wi-Fi up | 50.6 KB | 50.6 KB |
| before `DevUI.begin` | 47.9 KB | 49.0 KB |
| after `begin` | 41.6 KB | 43.5 KB |
| lowest during the opening (the TLS handshake, ~2 s) | 17.1 to 17.4 KB | 23.9 to 24.5 KB |
| online, idle (largest free block) | 23.3 KB (18.9 KB) | 32.9 KB (32.9 KB) |
| lowest with 4 sessions, three sending 5 messages of 100 B a second each and the board's echo to all four | 16.7 KB | 26.8 KB |

A thermostat app (a web server, mDNS, WiFiManager, the OTA; `DEVUI_CONN_TXQ` and `DEVUI_CONN_TXBUF` at 768) went from
7.9 to 17.3 KB free online. The SDK online takes 17.6 KB (27.2 KB before): 2.0 KB of static RAM, 5.5 KB at `begin` and
10.1 KB while the connection is up. What changed (`docs/esp8266.md`, "Memória", has the consequences and the build
options):

- BearSSL's stack has two sizes (`devui_8266_stack.h`): `DEVUI_8266_BSSL_STACK` (7,168 B) from the TLS's first byte to
  the HELLO_ACK and for each P-256 after it, and `DEVUI_8266_BSSL_STACK_ONLINE` (3,072 B) while the connection is up.
  The records of a connection that is up took 1,036 B idle and 1,512 B under the load above; the firmware's Ed25519,
  1.9 to 2.1 KB. A P-256 that finds no block of 7.4 KB in the heap ends the connection, which opens again, and the next
  one keeps the big stack 15 s past its HELLO_ACK.
- The TLS's input buffer has the size of the record the port asks for: 837 B, not 4,421. BearSSL asks for the largest
  record that fits both buffers, 512 B since the port's first day, and the cloud's gateway honours it; a gateway that
  does not negotiate gets the 4 KiB buffer from the second opening of each boot on.
- The handshake's blocks are taken last, and the way out's staging after the handshake, so what the handshake gives
  back is one piece with the free heap.
- The core builds the HELLO's signed transcript in `txbuf` (no `DEVUI_CONN_SCRATCH`), keeps no copy of the endpoint's
  name without the trust orders, and reads the TLVs' size rules from the flash; the port's config for `devui_conn_init`
  lives for the call only; the library links as an archive (`dot_a_linkage`), so `DevUIImprov` costs nothing in a
  sketch that does not use it.

The paragraphs below are the measurements of 18 and 19/10/2026, kept for what they say of the stack's overflow and of
the long steps; their heap figures are the ones of before the 1.13.0.

**Memory, measured in a real app** (18/10/2026, this SDK at `a5e41a5`): a water thermostat product
(WiFiManager, `ESP8266WebServer`, mDNS, a DS18B20 on OneWire, its own 21.6 KB UI, 7.4 KB in the bundle), ESP8266EX at
160 MHz, core 3.1.2, a test gateway on the same LAN; the lowest heap read with `umm_free_heap_size_min()` in a build
with `-D UMM_INFO -D UMM_STATS_FULL`, the rest also in the build without them.

| | Heap free (largest block) |
|---|---|
| before `DevUI.begin` (the app, Wi-Fi up) | 39.2 to 39.4 KB |
| after `begin` | 33.6 to 33.8 KB (the SDK takes ~5.6 KB) |
| online, 0, 1 or 4 tabs | 16.4 to 16.9 KB (11.8 to 12.4 KB) |
| lowest during the opening (the TLS handshake; BearSSL's stack lives in the heap while the connection is up: 6,200 B then, 7,168 B since decision 26, below) | 9.6 to 9.8 KB |
| lowest with 4 tabs at 5 messages a second each | 10.0 to 10.2 KB |
| the gateway down (the SDK retrying) | 32.8 KB |

The longest gap of `loop()` in the same runs: 1,021 to 1,035 ms at each opening (the TLS step above), 23 to 28 ms online
with 0 to 4 tabs, 48 to 52 ms under the load of 4 tabs, 23 to 29 ms with the gateway down for 30 to 45 s. In the flash
the SDK takes ~120 KB and ~1.8 KB of static RAM (the app with the SDK: 38,472 B of static RAM, 28,395 B of IRAM,
535,127 B of flash); the UI's bundle stays in the flash (`PROGMEM`). Before that, on a test board (an `ESP8266WebServer`
and mDNS up, the heap held down to 41.5 KB): ~19.8 KB online, ~13 KB at the lowest of a handshake, 11.3 to 12.3 KB
with 4 tabs.

**BearSSL's stack** (decision 26 of 18/10/2026). BearSSL's deep calls (the server's chain, the key exchange, the
signatures) run on a second stack in the heap, taken when TCP is up and given back at the close. Until then it was the
core's (`StackThunk`, 6,200 B, a size the core 3.1.2 offers no way to change), and the worst handshake (a leaf signed by
an anchor directly) left 260 B of it untouched. Now the port has its own, `DEVUI_8266_BSSL_STACK` bytes (7,168 by
default; a build may set more), and no longer takes the core's: an app that does not use `WiFiClientSecure` pays
1,224 B more while connected (968 B more of stack, and the guard of 256 B below it: see the overflow below); one that
does has the core's for its own TLS and pays both while both are up. Measured on the thermostat above (100 openings
each, 18-19/10, ESP8266EX at 160 MHz): untouched at the deepest, 1,252 B against the production gateway and 1,220 B
against a test server with a leaf signed by an anchor (the core's: 292 B and 260 B); online, the heap free went from 16.7 to 15.7 KB (the largest block from 12.0 to 11.1 KB); the opening (the
median of the TLS and the upgrade) and the longest gap of `loop()` (1.03 s at the opening, 23 to 28 ms online) did not
change.

**An overflow of that stack** (decisions 27, 28, 30 and 32 of 19/10/2026). Below the stack, in the same block, a guard of
`DEVUI_8266_BSSL_GUARD` bytes (256 by default) is painted with it and checked whole when each of BearSSL's calls
returns, and inside a call after each multiplication of points (the TLS's curves and the device's own key: the
HELLO's signature, the public key, the checks of a signature) and each step of the server's chain. A guard found
written stops the board with `FATAL ERROR: devui: BearSSL's stack overflowed into the guard below it (...)`, written
straight to UART0 and to UART1 (TX on GPIO2), as the core's postmortem (it shows in any sketch, with or without
`Serial.setDebugOutput(true)`), followed by the core's
`Stack smashing detected.` with `ctx: cont` and a short dump. Built with a stack of 4,096 B on purpose (an overflow of
~1.8 KB, past the guard), the thermostat above stopped that way in 20 boots of 20; the canary of one word checked
before caught 2 of 6, the rest being an exception in `umm_malloc` or the hardware watchdog. What it does not cover:
one of BearSSL's generic curves (P-384, P-521) yields every 10 ms inside a multiplication, and an overflow there may
reach the heap's users before the check; the production gateway's chain and key exchange are P-256, which does not
yield. The cost, measured on the same thermostat against the production gateway (10 openings, 19/10): each check
655 to 661 cycles (~4.1 µs at 160 MHz); online, 15.7 to 15.8 KB free against 15.9 to 16.0 KB before (the guard's
256 B); the opening, 2.05 to 2.18 s (before: 2.03 to 2.30 s), and the stack left untouched, 1,420 B at the least.
With the device's key checked too (19/10, 10 openings against the production gateway, one each 50 s): 9 online (the
other got no answer from the network, TLS and then TCP), the HELLO's signature 126.4 to 126.5 ms as before, the stack
left untouched 1,412 B at the least. An overflow made on purpose inside the signature only (a test build with 2,850 B
more in the signing function's frame, after the handshake): 50 of 50 stopped `at the device's key` with `ctx: cont`,
the guard written 84 to 176 B deep; the same build without the key's checks, 18 of 18 `at a thunk`, 15 of them with
the guard written whole and the heap below reached. The thermostat has no adapter on GPIO2, so the copy on UART1 is
checked in the firmware's code (the FIFO at 0x60000f00 written after UART0's), not read.

**A second TLS connection of the app** (19/10/2026). With the SDK online, an app's own `WiFiClientSecure` that
validates its server's chain does not fit on the ESP8266: on the thermostat above (~15.4 KB free, largest block
10.8 KB) one validating a chain of P-384 failed for lack of memory. With `setInsecure()` and buffers of 512/512
(`setBufferSizes(512, 512)`), without checking the server, it worked: `connect` took 3.5 to 3.8 s, and the SDK paused
up to 1.7 s meanwhile.

**Where the key lives.** Not in the EEPROM (the app's) nor in the file system: in a sector of 4 KB of the SDK's own,
between the end of the file system and the EEPROM (0x3FA000 in the 4 MB layouts with a file system: 4m1m, the
PlatformIO's default, and 4m2m, the Arduino IDE's; 4m3m too). It survives the upload of a new sketch, an OTA, an
`EEPROM.commit()` of the app and a `LittleFS.format()`; an erase of the whole flash (Tools > Erase Flash: "All Flash
Contents") erases it, and the board gets a new identity and must be paired again. A layout without that sector (no file
system: 4m, 2m, 1m) is refused by `DevUI.begin` with `ESP_ERR_NOT_SUPPORTED`, and the serial says why and which
layouts serve (decision of 18/10).

**The one residual risk of the identity** (accepted on 18/10): the sector is a log that, when full, is erased and
written again (a compaction, ~50 ms). A power cut in the middle of one loses the key, and the board starts with a new
identity, to be paired again. The SDK keeps compactions of a board with an owner rare: it compacts while the board is
still unpaired (where a pairing code is written every 10 minutes), and with an owner it writes nothing at a connection
that changed nothing; what remains is a new leaf of the gateway (the clock floor) and a change of owner. There is no
secure boot nor flash encryption on the ESP8266: the key is readable in the flash by whoever holds the board.

Apache-2.0 (LICENSE, NOTICE).

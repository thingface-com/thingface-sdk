# thingface-sdk

ThingFace device SDK: a C99 core with a five-interface HAL (transport, storage, crypto, clock, log) and the ESP-IDF
port. The firmware opens an outbound WSS connection; the cloud serves the device's web UI behind a login (the one the
firmware ships or the one published for the product, as the product says) and relays the messages. Scope, decisions and the F0 task list live in the private `thingface-hub` repository.

**Start here:** [`docs/quickstart.md`](docs/quickstart.md) (pt-BR) connects a board to the internet and lights its LED
from a phone, on the Arduino IDE, PlatformIO or ESP-IDF. [`docs/esquema.md`](docs/esquema.md) is the guide of the schema, the file that says what
the board has, and [`docs/exemplo-led.md`](docs/exemplo-led.md) goes step by step through the ready LED example (`examples/led`).

**Examples** ([`docs/exemplos.md`](docs/exemplos.md)): besides the LED, the F2's Olá (`examples/ola`: the three levels
of confirmation of the page), Formulário (`examples/formulario`: settings saved in the NVS, the whole form or nothing)
and Painel ao vivo (`examples/painel`: live readings, the last sample wins), each in ESP-IDF and in Arduino
(`arduino/examples/Ola`, `Formulario`, `Painel`, which take the page and the shared C files from their ESP-IDF twin
when the library is packed). Each sends its whole state to a tab as it opens and lets its callbacks only copy and
queue; none opens an access point or a local server.

**Documentation** (scope §12.8): `python tools/devui_docs.py` writes the generated pages of `docs/` (the C reference
from the comments of `devui.h`, the Rust one from the `///` of the binding, the examples' index); `--check` fails when
they are out of date, a public symbol has no comment, a link or an anchor is broken, or a guide's numbered steps skip
one or cite one the page does not have (`tests/test_docs.py`, in `ctest`); `--site DIR` builds the static site,
`DIR/pt-BR/<major>.<minor>/`. Standard library only.

The API is `ports/esp-idf/devui/include/devui.h`: twelve functions in the F1, 32 today (plus the diagnostic
`devui_device_id`), each with its errors. One rule to know before
answering a page's request (`devui_reply`) outside its callback: a request is answered only on the connection it came
on. Keep a copy of the message's `session`, `id`, `flags` and `conn`; after a reconnection the request's id would name
another request, so `devui_reply` refuses it with `DEVUI_ERR_STALE_REQUEST` and sends nothing (the page already failed
that request with OFFLINE).

## Frozen v1 API

Since 16/10/2026 (F1 T14.7, decision of the product's owner) the v1 API is frozen: `devui.h` (with `devui_bundle.h`,
the UI that `devui_add_bundle` embeds), what the Rust binding exports (`bindings/rust/devui`) and, since 22/10, the Arduino shell (`arduino/src/DevUI.h` and `devui_arduino.h`, the same for the ESP32 and the ESP8266). Nothing public is
removed, nor changes its signature or its meaning; only compatible additions go in (a new function, a new macro, an
event or an enumerator at the end of its enum, a field at the end of a struct). A break needs a v2, published with
its migration path, while the v1 stays.

The lock is a versioned photo of the public API in `api/`: `api/devui-v1.txt` (both headers: the functions,
variables, typedefs, the fields of each struct in their order, each enumerator with its value, the macros with their
`#if` branch, the includes) and `api/devui-rust-v1.txt` (the binding's pub fns, consts, uses, types, fields,
variants, derives, trait impls and methods) and `api/devui-arduino-v1.txt` (the shell's public methods, each by its name
and parameter types, so an overload is an item of its own and a default value is part of its text; its typedefs,
struct, global object and macros). `python tools/api_snapshot.py --check` (the `api_v1` test of `ctest`)
fails on any item of the photo removed or changed in the sources (a value is compared as written, the text of a
string included, and an enumerator by its computed value), on the fields of a struct out of their order, and on a new
field anywhere but after all of them (a positional initializer would shift); an addition passes, and is listed.
`python tools/api_snapshot.py --update` records the additions in the photo, so they are locked too, and refuses to
write when anything broke. Comments and reformatting do not count. A construct the tool does not parse stops it
(exit 2) instead of being left out.

The five enums of the binding (`Event`, `Error`, `Role`, `Status`, `OfflineReason`) are `#[non_exhaustive]` (decision
of 16/10, before the freeze): a `match` on one of them outside the crate needs a `_ =>` arm, and a later SDK adds a
variant to them as an addition. A new pub field breaks a struct built by a literal (all its fields pub, no
`Default`), and a fn without a default body breaks a pub trait. `Config` takes new fields, since it has `Default`:
build it with `..Default::default()`, as the examples do; an app that writes the whole literal stops compiling when a
field is added.

What no lock sees, and is the review's and the tests': a meaning changed under the same text (a flag that does
something else, an event sent at another moment) and the body of a `static inline`. The test hooks
(`CONFIG_DEVUI_TEST_HOOKS`) and the generated `sys` module (a mirror of `devui.h`, locked through it and through
`gen --check`) are outside the photo.

## Publishing the UI (the `devui` CLI)

`tools/devui.py` (Python 3, standard library only, F2 T4.4) packs a `web/` folder and publishes it to a product, so the
UI of every device of the product changes without an OTA. Since the P84 no board takes it off the air: the product's
**Interface** setting decides (in the cloud, only the publication is served and a board's own bundle is refused; on
the device, the publication comes before each board's own), and only the maker unpublishes:

```sh
python tools/devui.py pack web/ out/            # tools/devui_pack.py, the same options and output
python tools/devui.py publish web/ --project-key pk_... --key-file ~/.devui-key   # or out/bundle.dvu
python tools/devui.py unpublish --project-key pk_... --key-file ~/.devui-key       # the publication leaves every device
python tools/devui.py tables push tabelas.json --project-key pk_... --key-file ~/.devui-key
python tools/devui.py tables get --project-key pk_... --key-file ~/.devui-key      # the tables in force, as JSON
```

`unpublish` is the product page's "Despublicar": `DELETE /v1/products/<project_key>/bundle`; no publication in force,
or a locked product, is exit code 5. `tables` declares the simple database's tables in the product (P84), never in the
firmware: `push` checks the file here by the cloud's rules (exit code 2, nothing sent) and sends it with
`PUT /v1/products/<project_key>/tables`, answering the new version; a field removed is dropped from the old boards'
inserts, a table removed leaves the owners' accounts with its records, and a type change is refused (exit code 5).
`devui pack` refuses a `tabelas.json` beside `web/`. The format is in
[`examples/banco`](examples/banco/README.md#as-tabelas-do-produto).

The publication key (portal: the account's menu, Minha conta > Desenvolvedor > the product > Chaves de publicação)
comes from `--key-file` (`-` reads stdin) or from `DEVUI_PUBLISH_KEY`, never from the command line, where the process list shows it: an argument that
looks like a key is refused. `--api` overrides the default `https://api.thingface.com` (plain `http://` only on a
loopback host); redirects are not followed. The request carries its own User-Agent (`devui-cli/<version>`; the edge
refuses Python's default one with 403/1010). Exit codes: 0 published, 1 unexpected answer, 2 usage or a folder the
packer refuses, 3 no key, 4 key refused (401), 5 bundle refused (413/422), 6 blocked (451), 7 the day's publications
are over (429, with Retry-After), 8 network, 9 unavailable (503), 10 the cloud takes no OIDC token (404). The
walkthrough is step 9 of [`docs/exemplo-led.md`](docs/exemplo-led.md).

With no key, a CI publishes with no secret kept (F2 T4.5): `publish` exchanges the CI's OIDC token at
`POST /v1/products/<project_key>/oidc` for a 15-minute credential of that product. On GitHub Actions
(`permissions: id-token: write`) the CLI asks for the token itself, with the audience `--oidc-audience` /
`DEVUI_OIDC_AUDIENCE` (default `https://api.thingface.com`); another CI hands it in `DEVUI_OIDC_TOKEN` or
`--oidc-token-file`. The relation of trust (repository, branch, repository id) is registered on the product's page;
production takes no issuer until the DP2 (the exchange answers 404).

## Arduino

`arduino/` is the Arduino library (`ThingFace`, header `DevUI.h`): a thin C++ shell over the core and the ESP-IDF port,
for the Arduino core 3.3 (ESP-IDF 5.5, as the ESP-IDF component; built on 3.3.12), with `esp_websocket_client` 1.8.0
vendored in `arduino/third_party` (the core does not ship it). **To use it, install it by its name:** `lib_deps =
thingface-com/ThingFace` on PlatformIO, `ThingFace` in the Arduino IDE's Library Manager (`docs/arduino.md`). To build it from here, `python tools/pack_arduino.py <out>` builds the library
as its own repository would hold it (`library.properties` at the root, the core inside) and checks it, pointing to the
production (`gw-v1.thingface.com:443`, with the roots its gateway presents; `--endpoint HOST:PORT --roots FILE` for
another cloud), with no CMake needed; the ESP8266's whole way is in `arduino/examples/Hello8266/README.md`; `python
tools/arduino_build.py` compiles `examples/Hello` with `arduino-cli` for the ESP32, C3 and S3. The example is the hello
world of the scope, as it is there (`tools/check_hello.py`). The same package is the PlatformIO library
(`library.json` beside `library.properties`). `python tools/check_registries.py <out>` checks the three packages for
the registries (the ESP-IDF component, the Arduino library, the PlatformIO library) with each registry's own tool
(`compote component pack`, `arduino-lint --library-manager update`, `pio pkg pack`) and installs each archive in an
empty project; it publishes nothing.

**Use the SDK's partition table.** The key (the `device_id` and the pairing) lives in the partition `devui` of the SDK's
table, `ports/esp-idf/devui/partitions.csv`, the same for ESP-IDF, Rust, PlatformIO, `arduino-cli` and the Arduino IDE
(F2 DP39). It is the core's "Minimal SPIFFS" layout with `devui` in place of the SPIFFS: `nvs` 0x9000 (20 KB), `otadata`
0xe000, `ota_0` 0x10000 and `ota_1` 0x1f0000 (1,966,080 B each), `devui` 0x3d0000 (16 KB), on a 4 MB flash or bigger,
and the core's own `coredump` at 0x3f0000 (64 KB, the last of 4 MB; the core writes a core dump to the flash, and the
ESP-IDF builds leave it unused unless they enable one). The core 3.3.12's upload writes `boot_app0.bin` at 0xe000 and
the app at 0x10000 whatever the table says, which are this table's `otadata` and `ota_0`, and no upload of the core
reaches `devui`. The library carries the table in each example's folder (`partitions.csv`, where the core takes the
table from) and in `extras/partitions.csv`:

- Arduino IDE: keep `partitions.csv` in the sketch's folder (the examples have it; copy it into a sketch of your own)
  and pick Tools > Partition Scheme > "Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)": the table is the sketch's,
  and that scheme gives the app's limit of `ota_0`, 1,966,080 B (with the default scheme the IDE stops at 1,310,720 B).
- PlatformIO: `board_build.partitions = <the library>/extras/partitions.csv` (`arduino/platformio/platformio.ini`);
  pioarduino writes the app at the table's `ota_0` and `boot_app0.bin` at 0xe000, its `otadata`, by itself.
- `arduino-cli`: `python tools/arduino_build.py --fqbn <board> --upload <port>` compiles the package's example (its
  table, the app's limit of `ota_0`) and uploads with the core's own command, checked before it writes (each image in
  its place, nothing over the `nvs` or `devui`) and after (the command `arduino-cli` ran).

What still erases `devui`, by any of the three: an erase of the whole flash (Tools > Erase All Flash Before Sketch
Upload, `EraseFlash=all`), an extra image of the board's options (`upload.extra_flags`, written wherever it says),
and, with the core's default table, formatting its SPIFFS or LittleFS, which covers 0x3d0000; `arduino_build.py`
refuses the first two. Uploading with the core's default table does not erase `devui`, but the SDK does not see it:
`DevUI.begin` makes a new identity in the common `nvs` and warns on the serial, and uploading again with the SDK's
table, without erasing, brings the earlier identity back. On a table without `devui`, every start warns on the serial
that the identity lives in the common `nvs` and how to use the SDK's table (the sketch's `partitions.csv` and the
"Minimal SPIFFS" scheme). It also warns when `devui` is empty while the `nvs` keeps
the key of a default table (the SDK makes another one in `devui`).

**A 2 MB flash** (F2 DP45 (a)): `ports/esp-idf/devui/partitions/single-app-2mb.csv` (`extras/partitions-2mb.csv` in
the Arduino library) has the same `nvs`, `otadata` and `ota_0` at 0x10000, one app slot of 1,949,696 B and no second
one (so no OTA), `devui` right after it at 0x1ec000 and the `coredump` in the last 64 KB. For a firmware that does not
fit the 1 MB app of the IDF's default table (the LED example on the C6 and, since 11/11, on the C3) on a board
without 4 MB: `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME` with its path and `CONFIG_ESPTOOLPY_FLASHSIZE_2MB=y`. With 4 MB or more, the
SDK's table above keeps OTA.

**ESPUI adapter** ([`adapters/espui`](adapters/espui/README.md), F2 T16.2): an [ESPUI](https://github.com/s00500/ESPUI)
sketch served by the cloud, with ESPUI 2.2.4's API, a component of its own (the library `ThingFaceESPUI`, which needs
`ThingFace` and ArduinoJson). `python tools/pack_espui.py <out>` builds and checks it; its example builds by PlatformIO
in `adapters/espui/platformio`.

## Migrating from the partition table before F2 DP39

In pt-BR, for the documentation site: [`docs/migracao-da-tabela.md`](docs/migracao-da-tabela.md).

The SDK's table until 15/10/2026 had `nvs` 0x9000 (24 KB), `otadata` 0xf000, `phy_init` 0x11000, `devui` 0x12000,
`ota_0` 0x20000 and `ota_1` 0x200000 (0x1e0000 each).

**Boards in the field keep their table and their identity through an OTA, with no erase.** The partition table is read
from the flash at run time, never from the build: the port opens the key's partition by its name
(`nvs_flash_init_partition("devui")`, `devui_esp.c`), the Arduino shell looks for it by name too, the OTA (the app's,
`esp_ota_*` and `esp_https_ota`, or the SDK's optional `devui_ota`, [docs/ota.md](docs/ota.md)) takes the next slot from
the table in the flash, and the SDK has no fixed offset of the table. A firmware built with the new SDK and the new table therefore runs from the old
`ota_1` (0x200000) with the old `devui` (0x12000) and the same `device_id`. The slots of both tables have the same size,
0x1e0000, so an app that fits the new one fits the old. Proved on 16/10/2026 on the test S3: the old table with an
app of the old SDK (`device_id g3ploi56…`), then the LED example of the new SDK written into the old `ota_1` and
`otadata` switched to it (`otatool.py write_ota_partition --slot 1` and `switch_ota_partition --slot 1`, what an OTA
writes): it booted from 0x200000 with the same `device_id`, reached the gateway, and the 16 KB at 0x12000 kept the same
hash. What such a board does not get: the new table itself (no `coredump` partition, the `nvs` stays 24 KB), and nothing
may write it over USB without an erase: the core's Arduino upload and the new table both put the app at 0x10000, over
the old `devui`.

**Boards written over USB** with the new table get a new identity, since the new table puts the app over the old
`devui`. Erase the whole flash and write it with the new table (ESP-IDF: `idf.py -p PORT erase-flash flash`; Rust:
`python -m esptool erase-flash` before the `write-flash` of `examples/rust/README.md`; Arduino: Erase All Flash once),
then give it the Wi-Fi and pair it again; unlink the old device in the portal (Dispositivos), since its `device_id` will
not connect again. Without the erase, the new `devui` and `nvs` would start on what the old table left in their place
(the end of the old `ota_1`, the old `nvs` cut to 20 KB).

## Trust profiles

The ESP-IDF component builds one of three profiles (Kconfig `DEVUI_TRUST`, F1 T2.10 and T2.11; scope §6.5, §10.4,
§10.5), checked by `tools/devui_trust.py` when the build is configured and found again by hash in the app image after
the link:

- **release** (the default, a product's firmware even while in development, and every example's): `gw-v1.thingface.com:443`, the two
  production roots and the three order keys (active, backup, continuity), each pinned in
  `ports/esp-idf/devui/trust/production.sha256`. Any other root or key, a test or staging one included, fails the
  configure, and `devui_start` refuses another host, port or `ca_pem`. The production roots and order keys
  came from the ceremony of 19/11/2026 (TM.8): `trust/release/`, pinned in `trust/production.sha256`.
- **dev** (`CONFIG_DEVUI_TRUST_DEV`, the SDK's and the test builds; `sdkconfig.dev` in each example): `gw.thingface.com:443`
  (the service's gateway for the staging chain, which the fleet already in the field uses), the staging roots of `trust/staging/roots.pem`
  and, optionally, the test environment's (`CONFIG_DEVUI_DEV_TEST_ROOTS`), and the three staging order keys of
  `trust/staging/order-*.pub.pem` (`CONFIG_DEVUI_ORDER_KEYS_DIR` names others); a pinned production root or key is
  refused, and `trust/nonproduction.sha256` names each staging root and key in the refusal of a release build. The app
  may still name another host, port and `ca_pem` at `devui_start` (a test gateway and its CA): only the release build
  refuses them.
- **test or self-host** (`CONFIG_DEVUI_ENDPOINT_TEST`): another endpoint and the roots of its file.

`tests/test_trust.py` (in `ctest`) generates roots and keys with openssl and sees each refusal.

## Tests

`cmake -B build && cmake --build build -j4 && ctest --test-dir build --output-on-failure`. A test that lacks what it asks for is
skipped, and says why. On Windows, 8 tests of `devui_add_schema` are skipped, for they compile with CMake, Ninja and gcc or clang.
Before a version, run them on Linux or in the WSL, at the root of the repository, and see `OK` with nothing skipped:

    wsl python3 tests/test_devui_build.py

`devui_thing_esp8266` compares the RAM and the flash that a schema's header announces with what the compiler of the ESP8266 makes, and
is skipped without it (`xtensa-lx106-elf-g++` 10 or newer, of PlatformIO or of the Arduino core esp8266 3.1.2; `DEVUI_TOOLCHAINS` says
where its `bin` is). Before a version, run it on a machine that has it, and see `OK` with nothing skipped:

    python tests/test_devui_thing.py Small

`lock_hashes` asks for a Python with the `idf-component-manager` that `tools/lock_hashes.py` names, in an environment of its own
(`DEVUI_IDF_PYTHON`).

## License

Apache-2.0 ([LICENSE](LICENSE)); the ESPUI adapter keeps ESPUI's MIT notice in what derives from it
([adapters/espui/NOTICE](adapters/espui/NOTICE)). No file under a copyleft licence of the GNU family may live here: the adapter of a
front under such a licence is kept outside the SDK. `python tools/check_licenses.py` fails on one (SPDX tag, licence
name or header, and the fingerprints of known works that ship without a header), in text, binary, UTF-16 and inside
archives, and reads every file git would keep even in a folder named like a build's; its exceptions are an explicit
list, empty by default, and a failing run says how to resolve it. CI runs it, and `tests/test_check_licenses.py` (in
`ctest`) plants such files in a copy to see it fail. The optional `devui_ota` carries Monocypher 4.0.2 (2-clause BSD or CC0-1.0, at
its maker's choice), named in [NOTICE](NOTICE) with its licence beside it; the same check fails a copy where either is
missing, and the component's package for the Registry (`tools/pack_component.py`) takes both.

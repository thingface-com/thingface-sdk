#!/usr/bin/env python3
"""The SDK as an Arduino library (F2 T11.1) and a PlatformIO library (F2 T12.6), ready to publish (the publication is
the F2's, TM.6).

In the repository, the Arduino layer (arduino/: library.properties, the DevUI shell in src/, the examples) reaches the
C99 core and the ESP-IDF port elsewhere in the tree, and esp_websocket_client is vendored in arduino/third_party (the
core 3.3.x does not ship it, F0 T7.14). The Arduino Library Manager takes one library per repository, with
library.properties at its root; this script builds that root with everything inside and checks it:

    python tools/pack_arduino.py <out dir> [--endpoint HOST:PORT --roots FILE [--order-keys DIR]]
        writes <out dir>/ThingFace and checks it; without --endpoint, the library talks to the production
        (gw-v1.thingface.com:443, with the roots that gateway presents, PRODUCTION_ROOTS, and the order keys that go with
        them, PRODUCTION_ORDER_KEYS); with it, the order keys of --order-keys, the SDK's staging ones by default
    python tools/pack_arduino.py --check
        checks library.properties and library.json only (version, fields, name); no files written

The package (src/ is compiled recursively by the Arduino builder, with src/ on the include path):
    library.properties, library.json (the PlatformIO's manifest, F2 T12.6: the same package for both registries; with
    it PlatformIO builds the library as with library.properties alone, src/ recursively and on the include path),
    README.md (arduino/README.md, the Library Manager's and the PlatformIO registry's page), LICENSE, NOTICE,
    examples/ (each with its devui_bundle.h, packed from its web/, and the SDK's partitions.csv; the F2 twins also with
    the page and the C files of their ESP-IDF example, TWINS, and Casa with what is generated from its schema, SCHEMAS)
    src/DevUI.h, ThingFace.h, DevUI.cpp, devui_arduino.h, devui_esp_arduino.c,
        devui_arduino_roots.c, devui_esp8266.cpp, devui_8266_*.h,
        esp_websocket_client_arduino.c                      (arduino/src, every file; ThingFace.h only includes DevUI.h)
    src/devui/devui.h, src/devui/devui_esp.c.inc            (ports/esp-idf/devui, unchanged)
    src/devui/devui_why.h, devui_waits.h                    (ports/esp-idf/devui: the port's own headers)
    src/devui/esp_err.h, sdkconfig.h                        (arduino/compat: what devui.h includes, for the ESP8266;
                                                             elsewhere they only include the ESP-IDF's own)
    src/devui/monocypher*.c, devui_monocypher_flash.h       (ports/esp-idf/devui_ota/monocypher, with two tables kept in
                                                             the ESP8266's flash: MONOCYPHER_FLASH, the only change)
    src/devui/*.h, src/core/*.c                             (core/)
    src/devui_build_epoch.h                                 (the clock floor's start: cmake/DevuiBuildEpoch.cmake)
    src/devui_endpoint_local.h                              (the endpoint and its roots: the production's, or those of
                                                             --endpoint and --roots)
    src/devui_trust_gen.h                                   (the same roots and the three order keys, in the header of
                                                             tools/devui_trust.py: F3 T0.4)
    src/esp_websocket_client.h, src/esp_websocket_client/   (arduino/third_party, checked against its SOURCE; the
                                                             source as esp_websocket_client.c.inc, compiled by
                                                             esp_websocket_client_arduino.c, never for the ESP8266)
    extras/partitions.csv                                   (the SDK's partition table, ports/esp-idf/devui)
    extras/partitions-2mb.csv                               (its table for a 2 MB flash, no OTA: partitions/)
    extras/devui/*.py                                       (the CLI, tools/devui*.py, and the PlatformIO's step that
                                                             generates a schema's code, arduino/extras: library.json
                                                             names it in build.extraScript)

The SDK's table (scope §6.10: the key in its own partition `devui`) goes byte for byte into each example's folder, where
the core 3.3.12 takes the table from (the Arduino IDE and arduino-cli alike), and into extras/partitions.csv, for the
PlatformIO (board_build.partitions); the Arduino builder ignores extras/. The core's upload writes boot_app0.bin at
0xe000 and the app at 0x10000 whatever the table says (platform.txt), and those are this table's otadata and ota_0
(F2 DP39), with `devui` past both app slots and the core's coredump at 0x3f0000. README.md, Arduino, says how to use it.

The endpoint and its roots (finding 4 of the Hello8266's run, answer 17 of 24/10): the Arduino package has no trust
profile of its own (the ESP-IDF component's tools/devui_trust.py), so the roots go into src/devui_endpoint_local.h, the
port's build roots (CONFIG_DEVUI_ENDPOINT_TEST: the ca_pem of a sketch that gives none). Without --endpoint it names
the production, gw-v1.thingface.com:443, with PRODUCTION_ROOTS: the release's (trust/release/roots.pem, the ceremony
of the production root, TM.8, 19/11/2026; since the 0.6.2). gw.thingface.com keeps the staging chain of the fleet
in the field (decision of 16/10; an ESP8266 takes no trust orders: it is flashed again). --endpoint and --roots are for the test setup and
self-host: another endpoint and its roots. Without the file a board finds no roots ("sem raízes de confiança") and
never connects; so every package has it, and one packed without --endpoint must name the production's.

The order keys (F3 T0.4, F2 DP54 (b)): on ESP-IDF the component's trust profile writes devui_trust_gen.h (the roots
and the three order keys of scope §10.5) and defines DEVUI_TRUST_GEN, which turns the TRUST_ORDER handler on. The
package writes the same header, by tools/devui_trust.py's header() (the profile "endpoint", CONFIG_DEVUI_ENDPOINT_TEST,
which devui_endpoint_local.h defines), into src/, and devui_arduino.h defines DEVUI_TRUST_GEN when it is there. Which
keys:
  - the production's package (no --endpoint): the keys in the folder of PRODUCTION_ROOTS, PRODUCTION_ORDER_KEYS. Until
    the ceremony (TM.8) the production's gateway serves the staging chain, and the board takes the staging order keys,
    as every ESP-IDF build that talks to it does (the profile dev, decision of 16/10; the Registry component); after
    it, roots and keys move to the release's together. --order-keys is refused there, and other keys for the
    production given by hand (--endpoint gw.thingface.com:443 with its roots): that package takes no other.
  - --endpoint (the test setup, self-host): --order-keys DIR, or the SDK's staging ones (trust/staging), as the ESP-IDF
    build dev takes them. A self-host gives its own.
  - a root pinned as production (trust/production.sha256) with an order key that is not a pinned one is refused: a
    board with the release's roots never takes orders signed by a staging or test key.
The check refuses a package whose devui_endpoint_local.h has roots and whose devui_trust_gen.h is missing, has other
roots, or has fewer than the three keys (the handler would be off: "tratador desligado"). The release's keys came
from the ceremony (TM.8, 19/11/2026); PRODUCTION_ROOTS and PRODUCTION_ORDER_KEYS are trust/release since the 0.6.2.

The owner key (F3 T4.6, spec §13c.7; answer 24 of 26/10): owner.pub.pem (and owner-next.pub.pem, optional) beside the
order keys goes into devui_trust_gen.h (the ESP32) and devui_endpoint_local.h (the ESP8266). The production's package
is the Arduino's release: without the owner key in PRODUCTION_ORDER_KEYS the pack fails, and the check refuses a
production's package (or one with roots pinned as production) whose two headers lack it or carry another; --endpoint
(the test setup, self-host) may go without, as the ESP-IDF builds dev and endpoint.

Each example's devui_bundle.h is written here from its web/ folder by tools/devui_pack.py (the same container and
manifest as devui_add_bundle on ESP-IDF, and the same file as `devui pack web/` in the sketch, F2 T11.2).

The ESP8266 (F2, decision of 18/10): the same package, with architectures=esp32,esp8266 and the platforms espressif32
and espressif8266. There only devui_esp8266.cpp, the shell (DevUI.cpp) and the core compile; the ESP-IDF port, its
roots and the vendored client are empty translation units (#if !defined(ARDUINO_ARCH_ESP8266)), and the core takes its
"8266" profile by itself (devui_config.h). The partitions.csv of the examples means nothing to it: the key lives in a
sector of the flash layout (devui_esp8266.cpp). Hello8266 is the hello world with the ESP8266's Wi-Fi header.

Checks: the version of library.properties and of library.json is the SDK's (core/include/devui/devui_version.h); the
fields the Library Manager needs are there; the name does not start with "Arduino"; library.json has the same name,
the arduino framework, the espressif32 and espressif8266 platforms, DevUI.h, an export field (without one, `pio pkg pack` leaves extras/
and the examples' web/ out) and no dependency (the library carries what it needs); the package has every source of
the core that the ESP-IDF component names, the port and the shell; the vendored esp_websocket_client has the hashes
of its SOURCE; no build, test or local file. Exit 0 when all hold; 1 with what failed; 2 on a usage error. The build
date comes from cmake/DevuiBuildEpoch.cmake when cmake is found (on the PATH, or $CMAKE), else from build_epoch_py,
the same rule in Python (tests/test_pack_arduino.py checks both give the same date); nothing is written before it is
known."""

import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import devui  # noqa: E402
import devui_contract  # noqa: E402
import devui_pack  # noqa: E402
import devui_trust  # noqa: E402
import pack_component  # noqa: E402

ARDUINO = os.path.join(ROOT, "arduino")
PORT = os.path.join(ROOT, "ports", "esp-idf", "devui")
TABLE = os.path.join(PORT, "partitions.csv")  # the SDK's partition table
TABLE_IN_PACKAGE = "extras/partitions.csv"
# the SDK's table for a 2 MB flash, no OTA (F2 DP45 (a)): for PlatformIO's board_build.partitions, or a sketch's folder
TABLE_2MB = os.path.join(PORT, "partitions", "single-app-2mb.csv")
TABLE_2MB_IN_PACKAGE = "extras/partitions-2mb.csv"
WS = os.path.join(ARDUINO, "third_party", "esp_websocket_client")
NAME = "ThingFace"
# the fields of library.properties the Library Manager reads (arduino-lint's "required" ones, and includes)
FIELDS = ["name", "version", "author", "maintainer", "sentence", "paragraph", "category", "url", "architectures",
          "includes"]
# ThingFace.h only includes DevUI.h (arduino-lint LS008: a header named after the library; decision of 16/10)
SHELL = ["DevUI.h", "ThingFace.h", "DevUI.cpp", "devui_arduino.h", "devui_esp_arduino.c", "devui_arduino_roots.c",
         "devui_esp8266.cpp", "devui_8266_stack.h", "devui_8266_store.h", "devui_8266_ws.h", "devui_8266_x509.h",
         "esp_websocket_client_arduino.c",
         # the firmware update (P87, T42.2 and T43.2): the API, the ESP32's wrapper of the ESP-IDF component and the
         # ESP8266's platform
         # Improv Serial (25/11/2026; D-C18 of the hub's proposal 2026-11-25-dispositivos-da-comunidade): the Wi-Fi given
         # over the cable and the redirect URL of the pairing code, on the ESP32 and the ESP8266
         "DevUIImprov.h", "DevUIImprov.cpp",
         # a file sent to the cloud (1.14.0; spec §13n): the API and the ESP32's wrapper of the ESP-IDF component
         "DevUIFile.h", "DevUIFile.cpp", "devui_file_arduino.c",
         # the Wi-Fi set up from a phone (proposal 2026-12-17-wifi-pelo-celular of the hub): the API and the ESP32's
         # wrapper of the ESP-IDF component devui_wifi; and the QR code of a text (devui_qr), header only
         "DevUIWifi.h", "DevUIWifi.cpp", "devui_wifi_arduino.c", "DevUIQr.h",
         "devui_8266_contract.h",  # the binary contract on the ESP8266 (P95)
         "DevUIOta.h", "DevUIOta.cpp", "devui_ota_arduino.c", "devui_8266_ota.h", "devui_8266_ota.cpp"]
# what devui.h includes from the ESP-IDF, for the ESP8266's core, which has none (arduino/compat), beside devui.h; and
# the stand-in of the header the devui_ota component's CMakeLists.txt writes from its Kconfig (no ring from a config);
# and where the ESP8266 keeps Monocypher's two tables (MONOCYPHER_FLASH)
COMPAT = ["esp_err.h", "sdkconfig.h", "devui_ota_cfg_keys.h", "devui_monocypher_flash.h"]
# The firmware update (P87): the ESP-IDF component devui_ota, beside devui.h in src/devui/ ({its path: the package's}):
# its header, its platform as devui_ota_esp.c.inc (compiled by devui_ota_arduino.c, never for the ESP8266), the HAL's
# Ed25519 and Monocypher 4.0.2 (BSD-2-Clause or CC0-1.0, NOTICE), which the ESP8266's platform uses too
OTA = os.path.join(ROOT, "ports", "esp-idf", "devui_ota")
OTA_FILES = {"include/devui_ota.h": "devui_ota.h", "devui_ota_esp.c": "devui_ota_esp.c.inc",
             "devui_ota_ed25519.c": "devui_ota_ed25519.c", "devui_ota_ed25519.h": "devui_ota_ed25519.h",
             "monocypher/monocypher.c": "monocypher.c", "monocypher/monocypher.h": "monocypher.h",
             "monocypher/monocypher-ed25519.c": "monocypher-ed25519.c",
             "monocypher/monocypher-ed25519.h": "monocypher-ed25519.h", "monocypher/LICENCE.md": "LICENCE.monocypher.md"}
# Monocypher 4.0.2 as its author published it (monocypher.org, monocypher-4.0.2.tar.gz: src/ and src/optional/): the
# SHA-256 of each file, which the repository's copy must have
MONOCYPHER = {"monocypher/monocypher.c": "afe2b098c8569577a84488e0b98d276d1fba6506adea68bb9241a52111734c59",
              "monocypher/monocypher.h": "f78bb31255cfb7beba66afd2137f5194c8a025cf40488b6cc1e295234d43f374",
              "monocypher/monocypher-ed25519.c": "7c9b16056cbd27521919e8a6f56a228808b9e718afc42e3d33f28c08e5abdee2",
              "monocypher/monocypher-ed25519.h": "bd546edcd468d64e28caa3dbf4b1d6bfad7435c0ce994723fd81aae26405121b"}
# The only change the package makes to it, line for line: on the ESP8266 the two tables of the signature's check stay in
# the flash, not in the RAM (1,600 B; arduino/compat/devui_monocypher_flash.h, which says why it is safe). {its path:
# [(the author's line, the package's)]}: the check undoes them and asks for the author's file, byte for byte. The tables
# of the signing (b_comb_low and b_comb_high) stay as they are: no sketch of the SDK links them.
MONOCYPHER_FLASH = {
    "monocypher/monocypher.c": [
        ('#include "monocypher.h"\n',
         '#include "devui_monocypher_flash.h" // ThingFace: monocypher.h and DEVUI_MONOCYPHER_FLASH\n'),
        ("static const ge_precomp b_window[8] = {\n",
         "static const ge_precomp b_window[8] DEVUI_MONOCYPHER_FLASH = { // ThingFace: in the ESP8266's flash\n")],
    "monocypher/monocypher-ed25519.c": [
        ('#include "monocypher-ed25519.h"\n',
         '#include "devui_monocypher_flash.h" // ThingFace: monocypher-ed25519.h and DEVUI_MONOCYPHER_FLASH\n'),
        ("static const u64 K[80] = {\n",
         "static const u64 K[80] DEVUI_MONOCYPHER_FLASH = { // ThingFace: in the ESP8266's flash\n")]}
# A file sent to the cloud (1.14.0): the ESP-IDF component devui_file, beside devui.h in src/devui/: its header, its
# upload as devui_file.c.inc (compiled by devui_file_arduino.c, never for the ESP8266) and the parsing of the cloud's
# answers, which has no ESP-IDF header and is compiled as it is on both chips
FILE = os.path.join(ROOT, "ports", "esp-idf", "devui_file")
FILE_FILES = {"include/devui_file.h": "devui_file.h", "devui_file.c": "devui_file.c.inc",
              "devui_file_parse.c": "devui_file_parse.c", "devui_file_parse.h": "devui_file_parse.h"}
# The Wi-Fi set up from a phone (proposal 2026-12-17-wifi-pelo-celular): the ESP-IDF component devui_wifi, beside
# devui.h in src/devui/: its header and its three sources as .c.inc (compiled by devui_wifi_arduino.c, never for the
# ESP8266), with the pure part's and the page's headers
WIFI = os.path.join(ROOT, "ports", "esp-idf", "devui_wifi")
WIFI_FILES = {"include/devui_wifi.h": "devui_wifi.h", "devui_wifi.c": "devui_wifi.c.inc",
              "wifi_setup_core.c": "wifi_setup_core.c.inc", "wifi_setup_core.h": "wifi_setup_core.h",
              "wifi_setup_page.c": "wifi_setup_page.c.inc", "wifi_setup_page.h": "wifi_setup_page.h"}
# The QR code of a text (§3.9 of the same proposal): the ESP-IDF component devui_qr, plain C with no ESP-IDF header,
# compiled as it is on both chips. Project Nayuki's encoder in its own folder with its licence (MIT, NOTICE), its source
# as qrcodegen.c.inc: devui_qr.c compiles it inside itself under the SDK's own names (devui_qrcodegen_names.h), and
# never by itself, since LVGL's lv_qrcode carries the same encoder with the same names (18/12/2026)
QR = os.path.join(ROOT, "ports", "esp-idf", "devui_qr")
QR_FILES = {"include/devui_qr.h": "devui_qr.h", "devui_qr.c": "devui_qr.c",
            "devui_qrcodegen_names.h": "devui_qrcodegen_names.h",
            "qrcodegen/qrcodegen.c": "qrcodegen/qrcodegen.c.inc", "qrcodegen/qrcodegen.h": "qrcodegen/qrcodegen.h",
            "qrcodegen/LICENSE": "qrcodegen/LICENSE"}
# the port's headers under include/ that devui_esp.c.inc includes besides devui.h (devui_esp_fw.h: the seam of
# devui_ota, P87; devui_esp_net.h: the seam of devui_wifi; without them the ESP32's build stops at devui_esp.c.inc)
PORT_INCLUDES = ["devui_esp_fw.h", "devui_esp_net.h"]
# the vendored client's source, under a name the Arduino builder does not compile (esp_websocket_client_arduino.c does)
WS_SOURCE = "esp_websocket_client/esp_websocket_client.c.inc"
LOCAL = "devui_endpoint_local.h"
# The production's endpoint and the roots its gateway presents: since the 0.6.2 (TM.8, 19/11/2026) gw-v1.thingface.com,
# whose leaf <- ThingFace Intermediate A1 <- ThingFace Root A; gw.thingface.com keeps the staging chain of the fleet in
# the field (a package for it: --endpoint gw.thingface.com:443 --roots trust/staging/roots.pem)
PRODUCTION_ENDPOINT = "gw-v1.thingface.com:443"
PRODUCTION_ROOTS = os.path.join(PORT, "trust", "release", "roots.pem")
# the order keys that go with those roots: the folder of PRODUCTION_ROOTS (staging until the ceremony; after it, the
# release's, beside its roots), so the two never part (F3 T0.4)
PRODUCTION_ORDER_KEYS = os.path.dirname(PRODUCTION_ROOTS)
# --endpoint without --order-keys: the SDK's staging order keys, as the ESP-IDF build dev (cmake/DevuiTrust.cmake)
STAGING_ORDER_KEYS = os.path.join(PORT, "trust", "staging")
PINS = os.path.join(PORT, "trust", "production.sha256")
NONPROD = os.path.join(PORT, "trust", "nonproduction.sha256")
TRUST_GEN = "devui_trust_gen.h"
# The F2 examples' Arduino twins (T12.1) take their page and the C files they share with their ESP-IDF twin from it,
# so each file lives once in the repository (and a change to one is a change to both): {Arduino example: [(a file or
# a folder of the repository, its place in the sketch's folder)]}. An Arduino sketch compiles only what is in its
# folder, so the package carries the copies.
_JSON = [("examples/comum/json_campos.c", "json_campos.c"), ("examples/comum/json_campos.h", "json_campos.h")]
TWINS = {
    "Ola": [("examples/ola/web", "web")] + _JSON,
    "Formulario": [("examples/formulario/web", "web"), ("examples/formulario/main/form.c", "form.c"),
                   ("examples/formulario/main/form.h", "form.h")] + _JSON,
    "Painel": [("examples/painel/web", "web"), ("examples/painel/main/amostras.c", "amostras.c"),
               ("examples/painel/main/amostras.h", "amostras.h")] + _JSON,
}
# The other examples that take a file of the repository when packed, as the twins: the hello world of the ESP8266 has
# the page of Hello's (F2, decision of 18/10); the OTA's, the page of the ESP-IDF's examples/ota and its JSON (P87)
SIBLINGS = {"Hello8266": [("arduino/examples/Hello/web", "web")], "Ota": [("examples/ota/web", "web")] + _JSON,
            "Casa": [("examples/casa/main/casa.json", "casa.json"), ("examples/casa/main/web", "web")]}
# The examples with a schema of `format` 2, and its file. The Arduino IDE runs nothing before a build, so what `devui schema gen`
# makes of it goes in the package (schema_texts), and it is in no folder of the repository
SCHEMAS = {"Casa": "examples/casa/main/casa.json"}
# the step that generates a schema's code in each build of the PlatformIO, beside the CLI it uses
CLI_IN_PACKAGE = "extras/devui"
PIO_STEP = "devui_schema_pio.py"
FORBIDDEN = ("build", "tests", "__pycache__", "managed_components", "sdkconfig", "dependencies.lock")
# the planning's acronyms (a proposal P87, a decision D-OTA15, a task T42.2), out of the package's texts for people
INTERNAL_ACRONYM = re.compile(r"\bP\d{2}\b|\bD-OTA\d+|\bT\d+\.\d+\b")


def properties(path):
    out = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if line and not line.startswith("#") and "=" in line:
                k, v = line.split("=", 1)
                out[k.strip()] = v
    return out


def properties_problems(path):
    p = properties(path)
    out = []
    for f in FIELDS:
        if not p.get(f, "").strip():
            out.append(f"library.properties: falta o campo {f}")
    want = pack_component.sdk_version()
    if p.get("version") != want:
        out.append(f"library.properties: version {p.get('version')} != a do SDK {want} (devui_version.h)")
    if p.get("name", "").lower().startswith("arduino"):
        out.append("library.properties: o nome não pode começar com \"Arduino\" (Library Manager)")
    if p.get("name") != NAME:
        out.append(f"library.properties: name {p.get('name')} != {NAME} (a pasta do pacote)")
    for arch in ("esp32", "esp8266"):
        if arch not in [a.strip() for a in p.get("architectures", "").split(",")]:
            out.append(f"library.properties: architectures sem {arch}")
    if p.get("includes", "").strip() != "DevUI.h":
        out.append("library.properties: includes deve ser DevUI.h (scope §6.3)")
    return out


PIO_FIELDS = ["name", "version", "description", "keywords", "repository", "authors", "license", "frameworks",
              "platforms", "headers"]


def as_list(v):
    return [x.strip() for x in v.split(",")] if isinstance(v, str) else list(v or [])


def pio_problems(path):
    """library.json, the PlatformIO's manifest; `pio pkg pack` checks its schema (tools/check_registries.py)."""
    try:
        with open(path, encoding="utf-8") as f:
            m = json.load(f)
    except (OSError, ValueError) as e:
        return [f"library.json: ilegível ({e})"]
    out = [f"library.json: falta o campo {f}" for f in PIO_FIELDS if not m.get(f)]
    want = pack_component.sdk_version()
    if m.get("version") != want:
        out.append(f"library.json: version {m.get('version')} != a do SDK {want} (devui_version.h)")
    if m.get("name") != NAME:
        out.append(f"library.json: name {m.get('name')} != {NAME} (o mesmo do library.properties, DP9)")
    if "arduino" not in as_list(m.get("frameworks")):
        out.append("library.json: frameworks sem arduino")
    for platform in ("espressif32", "espressif8266"):
        if platform not in as_list(m.get("platforms")):
            out.append(f"library.json: platforms sem {platform}")
    if as_list(m.get("headers")) != ["DevUI.h"]:
        out.append("library.json: headers deve ser DevUI.h (scope §6.3)")
    if m.get("license") != "Apache-2.0":
        out.append("library.json: license deve ser Apache-2.0 (D25)")
    if m.get("dependencies"):
        out.append("library.json: sem dependencies (o pacote leva o esp_websocket_client e o núcleo)")
    if not (m.get("export") or {}).get("exclude"):
        out.append("library.json: sem export.exclude, o pio pkg pack tira do pacote extras/ e o web/ dos exemplos")
    build = m.get("build") or {}
    for k in ("srcDir", "includeDir", "srcFilter", "flags", "libLDFMode", "libCompatMode"):
        if k in build:
            out.append(f"library.json: build.{k} muda o build do PlatformIO em relação ao library.properties")
    if build.get("extraScript") != f"{CLI_IN_PACKAGE}/{PIO_STEP}":
        out.append(f"library.json: build.extraScript deve ser {CLI_IN_PACKAGE}/{PIO_STEP}, que gera o código do esquema")
    return out


def vendored():
    """(name, version, {relative path: sha256}) from arduino/third_party/esp_websocket_client/SOURCE."""
    meta, hashes = {}, {}
    with open(os.path.join(WS, "SOURCE"), encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            m = re.match(r"^sha256 (\S+) ([0-9a-f]{64})$", line)
            if m:
                hashes[m.group(1)] = m.group(2)
            elif ":" in line:
                k, v = line.split(":", 1)
                meta[k.strip()] = v.strip()
    return meta, hashes


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


EPOCH_MIN = 1704067200  # 2024-01-01: an older date is refused (cmake/DevuiBuildEpoch.cmake)
EPOCH_SLACK_S = 86400  # SOURCE_DATE_EPOCH at most a day after the SDK's newest commit (DEVUI_BUILD_EPOCH_SLACK_S)


def build_epoch_py(sdk_dir=ROOT):
    """The rule of cmake/DevuiBuildEpoch.cmake in Python, for a machine with no cmake (finding 1 of the Hello8266's
    run, 24/10): the date of the SDK's newest commit; SOURCE_DATE_EPOCH when set, refused more than a day after that
    commit; with no commit date, SOURCE_DATE_EPOCH or the PC's clock; a date before 2024 refused."""
    commit = ""
    git = shutil.which("git")
    if git:
        r = subprocess.run([git, "-C", sdk_dir, "log", "-1", "--format=%ct", "--", "."], capture_output=True, text=True)
        out = r.stdout.strip()
        commit = out if r.returncode == 0 and out.isdigit() else ""
    explicit = os.environ.get("SOURCE_DATE_EPOCH", "") != ""
    if not explicit and commit:
        epoch, source = commit, "the SDK's newest commit"
    elif explicit:
        # read as CMake reads it (an istringstream into a 64-bit time_t): blanks before and a sign taken, nothing after,
        # ASCII digits only; what it cannot read is refused, as CMake refuses it
        raw = os.environ["SOURCE_DATE_EPOCH"]
        m = re.fullmatch(r"[ \t\n\v\f\r]*([+-]?[0-9]+)", raw)
        if not m or not -2**63 <= int(m.group(1)) < 2**63:
            raise RuntimeError(f"SOURCE_DATE_EPOCH ilegível: {raw!r} (só os segundos desde 1970, sem nada depois)")
        epoch, source = str(int(m.group(1))), "SOURCE_DATE_EPOCH"
    else:
        epoch, source = str(int(time.time())), "the PC's clock"
        print(f"devui: no commit date for the SDK in {sdk_dir}: the build date {epoch} (the clock floor's start) comes "
              "from the PC's clock, unchecked; SOURCE_DATE_EPOCH sets it")
    if not epoch.isdigit() or int(epoch) < EPOCH_MIN:
        raise RuntimeError(f"a data do build (o início do piso de relógio) é ilegível ou anterior a 2024: \"{epoch}\", "
                           f"de {source}")
    if explicit and commit and int(epoch) - int(commit) > EPOCH_SLACK_S:
        raise RuntimeError(f"SOURCE_DATE_EPOCH={epoch} está {int(epoch) - int(commit)} s depois do commit mais novo do "
                           f"SDK ({commit}), mais de um dia: o piso de relógio de toda placa deste build ficaria no "
                           "futuro (§6.5); tire o SOURCE_DATE_EPOCH ou dê uma data até um dia depois do commit")
    return int(epoch)


def build_epoch():
    """The clock floor's start, by the same module as the ESP-IDF component's (cmake/DevuiBuildEpoch.cmake) when cmake
    is found, else by build_epoch_py, the same rule."""
    cmake = os.environ.get("CMAKE") or shutil.which("cmake")
    if not cmake:
        return build_epoch_py()
    r = subprocess.run([cmake, f"-DDEVUI_SDK_DIR={ROOT}", "-P", os.path.join(ROOT, "cmake", "DevuiBuildEpoch.cmake")],
                       capture_output=True, text=True)
    m = re.search(r"DEVUI_BUILD_EPOCH=(\d+)", r.stdout + r.stderr)
    if r.returncode != 0 or not m:
        raise RuntimeError("DevuiBuildEpoch.cmake falhou:\n" + r.stdout + r.stderr)
    return int(m.group(1))


def bundle_header(web, path):
    """devui_bundle.h of an example: its web/ packed as devui_add_bundle(web) does on ESP-IDF (same container and
    manifest, the packer's defaults), written by the packer's own devui_pack.arduino_header (F2 T11.2)."""
    container, files = devui_pack.pack(web)
    man = devui_pack.manifest(container, "devui-app", "0.0.0", len(files))
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write(devui_pack.arduino_header(container, man))
    return container


def schema_texts(ex):
    """{file in the sketch's folder: text} of what `devui schema gen` makes of an example's schema: the board's code, and the
    page's module with its types; nothing for an example with no schema."""
    if ex not in SCHEMAS:
        return {}
    contract, raw = devui.read_contract(os.path.join(ROOT, *SCHEMAS[ex].split("/")))
    source, stem = (devui_contract.parse(raw), contract), os.path.splitext(os.path.basename(SCHEMAS[ex]))[0]
    return {f"{stem}.h": devui_contract.schema_header(*source), f"web/{stem}.js": devui_contract.schema_module([source]),
            f"web/{stem}.d.ts": devui_contract.schema_types([source])}


def generated_in(folder, names):
    """shutil's ignore for a folder of examples/: what a build of the ESP-IDF generated there is not the repository's."""
    made = {f"{os.path.splitext(os.path.basename(s))[0]}{e}" for s in SCHEMAS.values() for e in (".h", ".js", ".d.ts")}
    return [n for n in names if n in made]


def c_string(s):
    """A C string literal for a #define: one piece per line of `s`, joined by the macro's line continuation."""
    pieces = ['"' + ln.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'
              for ln in s.splitlines(True)] or ['""']
    return " \\\n    ".join(pieces)


def read_roots(roots):
    with open(roots, encoding="ascii") as f:
        pem = f.read()
    if "-----BEGIN CERTIFICATE-----" not in pem:
        raise ValueError(f"--roots {roots}: nenhum certificado PEM")
    return pem


def is_production(endpoint, pem):
    """The production's endpoint with the production's roots (by default, or the same given by hand)."""
    return endpoint == PRODUCTION_ENDPOINT and pem == read_roots(PRODUCTION_ROOTS)


def endpoint_text(endpoint, pem, keys_dir=None):
    """devui_endpoint_local.h for that endpoint and those roots (PEM text); with keys_dir, also the owner keys of that
    folder (F3 T4.6, spec §13c.7), for the ESP8266, which reads them from here (the ESP32 from devui_trust_gen.h)."""
    host, _, port = endpoint.rpartition(":")
    if not host or not port.isdigit() or not 1 <= int(port) <= 65535:
        raise ValueError(f"--endpoint {endpoint}: use HOST:PORT")
    if is_production(endpoint, pem):
        head = ("/* Written by tools/pack_arduino.py: the production's endpoint and the roots its gateway presents\n"
                " * (trust/staging/roots.pem until the ceremony of the production root, TM.8), as the port's build\n"
                " * roots (CONFIG_DEVUI_ENDPOINT_TEST, the path of ESP-IDF; the Arduino package has no trust profile). */\n"
                "#define DEVUI_ARDUINO_ENDPOINT_PRODUCTION 1\n")
    else:
        head = ("/* Tests and self-host only, written by tools/pack_arduino.py --endpoint: never versioned, never\n"
                " * in a release. The same as CONFIG_DEVUI_ENDPOINT_TEST on ESP-IDF (ports/esp-idf/devui/Kconfig). */\n")
    owners = devui_trust.owner_keys_dir(keys_dir) if keys_dir is not None else []
    text = (head + "#define CONFIG_DEVUI_ENDPOINT_TEST 1\n"
            f"#define CONFIG_DEVUI_ENDPOINT_HOST {c_string(host)}\n"
            f"#define CONFIG_DEVUI_ENDPOINT_PORT {int(port)}\n"
            f"#define DEVUI_ENDPOINT_ROOTS_PEM {c_string(pem)}\n")
    if owners:
        text += ("/* the cloud's owner keys (F3 T4.6, spec 13c.7): the ESP8266 port keeps them in the flash */\n"
                 f"#define DEVUI_ENDPOINT_OWNER_KEYS_N {len(owners)}\n"
                 "#define DEVUI_ENDPOINT_OWNER_KEYS {"
                 + ", ".join("{" + devui_trust.c_bytes(k) + "}" for k in owners) + "}\n")
    return text


def pinned_problems(certs, keys, owners):
    """A root pinned as production (trust/production.sha256, the ceremony's) goes only with the pinned order keys and
    owner key (devui_trust.pinned_problems, the same rule as the ESP-IDF endpoint profile): a board with the release's
    roots must never take an order, or a change of owner, signed by a staging or test key."""
    return devui_trust.pinned_problems(certs, keys, owners, devui_trust.load_hashes(PINS),
                                       devui_trust.load_hashes(NONPROD))


def no_owner_text(where):
    """The refusal of a production's package without the owner key (answer 24 of 26/10)."""
    return (f"pacote da produção sem a chave de posse ({where}): a placa aceitaria uma troca de dono forjada pelo "
            "gateway (OWNER_SIG, §13c.7). O pacote da produção é o release do Arduino e a exige (resposta 24 de 26/10); "
            "só o --endpoint (teste, self-host) fica sem")


def trust_text(roots, order_keys):
    """devui_trust_gen.h for those roots (a PEM file) and the order keys of that folder: tools/devui_trust.py's own
    header, profile endpoint (the package defines CONFIG_DEVUI_ENDPOINT_TEST). ValueError when a root does not read,
    a key is not P-256, two are the same, or a root is pinned as production and a key is not."""
    try:
        certs = devui_trust.load_certs(roots, f"--roots {roots}")
        keys = devui_trust.order_keys_dir(order_keys)
        owners = devui_trust.owner_keys_dir(order_keys)  # F3 T4.6: the owner keys beside the order keys
        problems = devui_trust.distinct([], keys, owners) + pinned_problems(certs, keys, owners)
    except devui_trust.Refused as e:
        raise ValueError(str(e))
    if problems:
        raise ValueError("\n".join(problems))
    return devui_trust.header("endpoint", certs, keys, owners)


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


def cli_files():
    return [os.path.join(ROOT, "tools", n) for n in pack_component.CLI] + [os.path.join(ARDUINO, "extras", PIO_STEP)]


def pack(out, endpoint=None, roots=None, order_keys=None):
    """<out>/ThingFace; endpoint and roots None: the production's (PRODUCTION_ENDPOINT, PRODUCTION_ROOTS, with
    PRODUCTION_ORDER_KEYS); order_keys None with an endpoint: STAGING_ORDER_KEYS."""
    if (endpoint is None) != (roots is None):
        raise ValueError("--endpoint e --roots andam juntos")
    production = endpoint is None or is_production(endpoint, read_roots(roots))
    if endpoint is None:
        if order_keys is not None:
            raise ValueError("--order-keys só com --endpoint: o pacote da produção leva as chaves de ordens que andam "
                             "com as raízes dela (" + os.path.relpath(PRODUCTION_ORDER_KEYS, ROOT).replace(os.sep, "/")
                             + ")")
        endpoint, roots, order_keys = PRODUCTION_ENDPOINT, PRODUCTION_ROOTS, PRODUCTION_ORDER_KEYS
    elif is_production(endpoint, read_roots(roots)):
        # the production given by hand takes the production's keys, as the production's package
        if order_keys is not None and trust_text(roots, order_keys) != trust_text(roots, PRODUCTION_ORDER_KEYS):
            raise ValueError("--order-keys: a produção dada à mão leva as chaves de ordens que andam com as raízes "
                             "dela (" + os.path.relpath(PRODUCTION_ORDER_KEYS, ROOT).replace(os.sep, "/") + ")")
        order_keys = PRODUCTION_ORDER_KEYS
    elif order_keys is None:
        order_keys = STAGING_ORDER_KEYS
    if production and not devui_trust.owner_keys_dir(order_keys):
        raise ValueError(no_owner_text("falta " + os.path.relpath(os.path.join(order_keys, "owner.pub.pem"), ROOT)
                                       .replace(os.sep, "/")))
    # what may fail goes first, before anything is written (finding 1: a failure left a package without examples/)
    epoch = build_epoch()
    local = endpoint_text(endpoint, read_roots(roots), order_keys)
    trust = trust_text(roots, order_keys)
    dest = os.path.join(out, NAME)
    if os.path.exists(dest):
        shutil.rmtree(dest)
    src = os.path.join(dest, "src")
    copy(os.path.join(ARDUINO, "library.properties"), os.path.join(dest, "library.properties"))
    copy(os.path.join(ARDUINO, "library.json"), os.path.join(dest, "library.json"))
    copy(os.path.join(ARDUINO, "README.md"), os.path.join(dest, "README.md"))
    copy(os.path.join(ROOT, "LICENSE"), os.path.join(dest, "LICENSE"))
    copy(TABLE, os.path.join(dest, *TABLE_IN_PACKAGE.split("/")))
    copy(TABLE_2MB, os.path.join(dest, *TABLE_2MB_IN_PACKAGE.split("/")))
    for path in cli_files():
        copy(path, os.path.join(dest, *CLI_IN_PACKAGE.split("/"), os.path.basename(path)))
    for name in SHELL:
        copy(os.path.join(ARDUINO, "src", name), os.path.join(src, name))
    # devui.h beside the core's headers, never in src/: on a file system that ignores case (Windows, macOS) it is
    # DevUI.h, and the port's #include "devui.h" looks first in the folder of the file that includes it
    copy(os.path.join(PORT, "include", "devui.h"), os.path.join(src, "devui", "devui.h"))
    copy(os.path.join(PORT, "devui_esp.c"), os.path.join(src, "devui", "devui_esp.c.inc"))
    for name in PORT_INCLUDES:
        copy(os.path.join(PORT, "include", name), os.path.join(src, "devui", name))
    for rel, place in OTA_FILES.items():
        copy(os.path.join(OTA, *rel.split("/")), os.path.join(src, "devui", place))
    for rel in MONOCYPHER_FLASH:
        p = os.path.join(src, "devui", OTA_FILES[rel])
        data = lf(p)
        with open(p, "wb") as f:
            f.write(monocypher_swap(rel, data))
    for rel, place in FILE_FILES.items():
        copy(os.path.join(FILE, *rel.split("/")), os.path.join(src, "devui", place))
    for rel, place in WIFI_FILES.items():
        copy(os.path.join(WIFI, *rel.split("/")), os.path.join(src, "devui", *place.split("/")))
    for rel, place in QR_FILES.items():
        copy(os.path.join(QR, *rel.split("/")), os.path.join(src, "devui", *place.split("/")))
    # the port's own headers, which devui_esp.c.inc includes from its folder (devui_why.h, F1 T3.4)
    for name in sorted(os.listdir(PORT)):
        if name.endswith(".h"):
            copy(os.path.join(PORT, name), os.path.join(src, "devui", name))
    for name in COMPAT:
        copy(os.path.join(ARDUINO, "compat", name), os.path.join(src, "devui", name))
    for name in sorted(os.listdir(os.path.join(ROOT, "core", "include", "devui"))):
        copy(os.path.join(ROOT, "core", "include", "devui", name), os.path.join(src, "devui", name))
    for name in sorted(os.listdir(os.path.join(ROOT, "core", "src"))):
        if name.endswith(".c"):
            copy(os.path.join(ROOT, "core", "src", name), os.path.join(src, "core", name))
    # esp_websocket_client: the header on the include path (src/), the source and its licence in their own folder
    copy(os.path.join(WS, "include", "esp_websocket_client.h"), os.path.join(src, "esp_websocket_client.h"))
    copy(os.path.join(WS, "esp_websocket_client.c"), os.path.join(src, *WS_SOURCE.split("/")))
    for name in ("LICENSE", "SOURCE"):
        copy(os.path.join(WS, name), os.path.join(src, "esp_websocket_client", name))
    meta, _ = vendored()
    with open(os.path.join(dest, "NOTICE"), "w", encoding="utf-8", newline="\n") as f:
        f.write("ThingFace SDK, Arduino library. Apache-2.0 (LICENSE).\n\n"
                f"src/esp_websocket_client/ and src/esp_websocket_client.h: {meta.get('name')} {meta.get('version')}, "
                f"unmodified, from {meta.get('repository')} ({meta.get('path')}, commit {meta.get('commit')}).\n"
                "Copyright Espressif Systems (Shanghai) CO LTD. Apache-2.0 (src/esp_websocket_client/LICENSE).\n\n"
                "src/devui/monocypher.c, monocypher.h, monocypher-ed25519.c and monocypher-ed25519.h: Monocypher 4.0.2, "
                "the Ed25519 of the firmware update, by Loup Vaillant, Michael Savage and Fabio Scotoni. "
                "BSD-2-Clause or CC0-1.0, at your choice (src/devui/LICENCE.monocypher.md).\n"
                "The two .h are unmodified. In each .c, ThingFace changed two lines, marked \"ThingFace\": the #include, and "
                "the declaration of one table of constants (b_window, K), which stays in the flash on the ESP8266 "
                "(src/devui/devui_monocypher_flash.h). The values and the code are the author's.\n")
    with open(os.path.join(src, "devui_build_epoch.h"), "w", encoding="ascii", newline="\n") as f:
        f.write("/* Written by tools/pack_arduino.py: the clock floor's start (scope section 6.5, F1 T2.12), the\n"
                " * date of the SDK's newest commit when the package was built (cmake/DevuiBuildEpoch.cmake). */\n"
                f"#define DEVUI_BUILD_EPOCH {epoch}LL\n")
    ex_src = os.path.join(ARDUINO, "examples")
    for ex in sorted(os.listdir(ex_src)):
        shutil.copytree(os.path.join(ex_src, ex), os.path.join(dest, "examples", ex),
                        ignore=shutil.ignore_patterns(*FORBIDDEN, "devui_bundle.h"))
        for rel, place in TWINS.get(ex, []) + SIBLINGS.get(ex, []):  # what it shares with its twin or sibling
            s, d = os.path.join(ROOT, *rel.split("/")), os.path.join(dest, "examples", ex, place)
            if os.path.isdir(s):
                shutil.copytree(s, d, ignore=generated_in)
            else:
                copy(s, d)
        for name, text in schema_texts(ex).items():
            with open(os.path.join(dest, "examples", ex, *name.split("/")), "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
        # the SDK's table where the core takes it from: the sketch's folder (F2 DP39)
        copy(TABLE, os.path.join(dest, "examples", ex, "partitions.csv"))
        web = os.path.join(dest, "examples", ex, "web")
        if os.path.isdir(web):
            bundle_header(web, os.path.join(dest, "examples", ex, "devui_bundle.h"))
    with open(os.path.join(src, LOCAL), "w", encoding="ascii", newline="\n") as f:
        f.write(local)
    with open(os.path.join(src, TRUST_GEN), "w", encoding="utf-8", newline="\n") as f:
        f.write(trust)
    return dest


def endpoint_of(dest):
    """(host:port, production?) of a package's devui_endpoint_local.h; None without one."""
    p = os.path.join(dest, "src", LOCAL)
    if not os.path.isfile(p):
        return None
    with open(p, encoding="ascii") as f:
        text = f.read()
    host = re.search(r'^#define CONFIG_DEVUI_ENDPOINT_HOST "([^"]*)"$', text, re.M)
    port = re.search(r"^#define CONFIG_DEVUI_ENDPOINT_PORT (\d+)$", text, re.M)
    where = f"{host.group(1) if host else '?'}:{port.group(1) if port else '?'}"
    return where, "#define DEVUI_ARDUINO_ENDPOINT_PRODUCTION 1" in text


def c_literals(text):
    """The text of the C string literals of `text`, joined (the escapes of c_string and devui_trust: \\ \" \\n)."""
    return "".join(re.sub(r"\\(.)", lambda e: "\n" if e.group(1) == "n" else e.group(1), m.group(1))
                   for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', text))


def gen_contents(text):
    """(roots PEM, [order key points]) of a devui_trust_gen.h, as many as its count says (a count above the rows gets
    zero points: the port takes the count, and turns the handler off when it is not 3); ValueError when its blocks are
    not found."""
    m = re.search(r'"devui\.trust\.rts", \d+,\n(.*?)\n\};', text, re.S)
    k = re.search(r'"devui\.trust\.ord", (\d+),\n(.*?)\n\};', text, re.S)
    if not m or not k:
        raise ValueError("sem os blocos devui.trust.rts e devui.trust.ord")
    rows = [bytes(int(x, 16) for x in r.split(", "))
            for r in re.findall(r"\{(0x[0-9a-f]{2}(?:, 0x[0-9a-f]{2})*)\}", k.group(2))]
    count = int(k.group(1))
    return c_literals(m.group(1)), rows[:count] + [bytes(65)] * (count - len(rows))


def gen_owners(text):
    """[owner key points] of a devui_trust_gen.h, as many as its count says (F3 T4.6); [] without the block."""
    k = re.search(r'"devui\.trust\.own", (\d+),\n(.*?)\n\};', text, re.S)
    if not k:
        return []
    rows = [bytes(int(x, 16) for x in r.split(", "))
            for r in re.findall(r"\{(0x[0-9a-f]{2}(?:, 0x[0-9a-f]{2})*)\}", k.group(2))]
    count = int(k.group(1))
    return rows[:count] + [bytes(65)] * (count - len(rows))


def local_owners(text):
    """[owner key points] of a devui_endpoint_local.h (the ESP8266's, F3 T4.6); [] without them."""
    n = re.search(r"^#define DEVUI_ENDPOINT_OWNER_KEYS_N (\d+)$", text, re.M)
    k = re.search(r"^#define DEVUI_ENDPOINT_OWNER_KEYS \{(.*)\}$", text, re.M)
    if not n or not k:
        return []
    rows = [bytes(int(x, 16) for x in r.split(", "))
            for r in re.findall(r"\{(0x[0-9a-f]{2}(?:, 0x[0-9a-f]{2})*)\}", k.group(1))]
    count = int(n.group(1))
    return rows[:count] + [bytes(65)] * (count - len(rows))


def trust_problems(src, endpoint):
    """The TRUST_ORDER handler (F3 T0.4): a package with roots carries the three order keys, with the same roots, in
    devui_trust_gen.h, and devui_arduino.h turns DEVUI_TRUST_GEN on; the production's package carries exactly the keys
    of PRODUCTION_ORDER_KEYS; roots pinned as production go only with the pinned keys."""
    local, gen = os.path.join(src, LOCAL), os.path.join(src, TRUST_GEN)
    if not os.path.isfile(local):
        return []  # said by package_problems
    with open(local, encoding="ascii") as f:
        local_text = f.read()
    production = not endpoint or "#define DEVUI_ARDUINO_ENDPOINT_PRODUCTION 1" in local_text
    m = re.search(r"^#define DEVUI_ENDPOINT_ROOTS_PEM (.*)", local_text, re.M | re.S)
    roots = c_literals(m.group(1)) if m else ""
    if "-----BEGIN CERTIFICATE-----" not in roots:
        return []  # no roots: the board never connects, and takes no order
    off = "o tratador do TRUST_ORDER ficaria desligado (\"ordens: tratador desligado\", F3 T0.4)"
    if not os.path.isfile(gen):
        return [f"pacote: src/{LOCAL} tem raízes e falta src/{TRUST_GEN}, com as três chaves de ordens: {off}"]
    with open(gen, encoding="utf-8") as f:
        text = f.read()
    try:
        gen_roots, keys = gen_contents(text)
    except ValueError as e:
        return [f"pacote: src/{TRUST_GEN} ilegível ({e}): {off}"]
    out = []
    if len(keys) != 3 or any(k == bytes(65) for k in keys):
        out.append(f"pacote: src/{TRUST_GEN} tem raízes e {len(keys)} chave(s) de ordens, não as três: {off}")
    der = [d for _, d in devui_trust.pem_blocks(roots)]
    if [d for _, d in devui_trust.pem_blocks(gen_roots)] != der:
        out.append(f"pacote: as raízes de src/{TRUST_GEN} não são as de src/{LOCAL}")
    # the owner key (F3 T4.6, answer 24 of 26/10): the same in both headers (the ESP32 reads the first, the ESP8266
    # the second); a production's package never goes without it
    owners, owners_8266 = gen_owners(text), local_owners(local_text)
    if owners != owners_8266:
        out.append(f"pacote: as chaves de posse de src/{TRUST_GEN} ({len(owners)}) não são as de src/{LOCAL} "
                   f"({len(owners_8266)}): o ESP32 e o ESP8266 confeririam a troca de dono com chaves diferentes")
    if production and (not owners or not owners_8266 or any(k == bytes(65) for k in owners + owners_8266)):
        out.append("pacote: " + no_owner_text(f"src/{TRUST_GEN} com {len(owners)}, src/{LOCAL} com "
                                              f"{len(owners_8266)}"))
    try:
        out += [f"pacote: {p}" for p in pinned_problems([devui_trust.Cert(d) for d in der], keys, owners)]
    except devui_trust.Refused as e:
        out.append(f"pacote: {e}")
    if production and text != trust_text(PRODUCTION_ROOTS, PRODUCTION_ORDER_KEYS):
        out.append(f"pacote: src/{TRUST_GEN} num pacote da produção deve ter as raízes e as chaves de ordens da "
                   f"produção ({os.path.relpath(PRODUCTION_ORDER_KEYS, ROOT).replace(os.sep, '/')})")
    with open(os.path.join(src, "devui_arduino.h"), encoding="utf-8") as f:
        if not re.search(r'__has_include\("devui_trust_gen\.h"\)\s*\n#define DEVUI_TRUST_GEN 1', f.read()):
            out.append("pacote: src/devui_arduino.h não liga DEVUI_TRUST_GEN com o devui_trust_gen.h: " + off)
    return out


def port_includes():
    """The port's headers that devui_esp.c includes by name (#include "x.h") and that live in the port (its folder or
    include/): each must be beside devui_esp.c.inc in the package. Read from the source, not from PORT_INCLUDES, so a
    header the port starts to include is missed by the check only if it is missed by the port too."""
    with open(os.path.join(PORT, "devui_esp.c"), encoding="utf-8") as f:
        names = re.findall(r'^#include "([^"/]+)"', f.read(), re.M)
    return [n for n in names
            if os.path.isfile(os.path.join(PORT, "include", n)) or os.path.isfile(os.path.join(PORT, n))]


def lf(path):
    """The bytes of a text file with its lines ended in LF (a clone of Windows with core.autocrlf has them in CRLF)."""
    with open(path, "rb") as f:
        return f.read().replace(b"\r\n", b"\n")


def monocypher_swap(rel, data, back=False):
    """The bytes of one of Monocypher's sources with the package's lines (MONOCYPHER_FLASH), or, back, with the author's
    again. ValueError when a line to change is not there exactly once: nothing is changed by halves."""
    for theirs, ours in MONOCYPHER_FLASH[rel]:
        a, b = (ours, theirs) if back else (theirs, ours)
        a, b = b"\n" + a.encode("utf-8"), b"\n" + b.encode("utf-8")  # a whole line, not the end of another
        if data.count(a) != 1:
            raise ValueError(f"{rel}: a linha {a.decode('utf-8').strip()!r} aparece {data.count(a)} vezes, não uma")
        data = data.replace(a, b)
    return data


def monocypher_problems(src):
    """Monocypher in the repository is the author's, byte for byte (MONOCYPHER), and the package's differs from it only by
    the lines of MONOCYPHER_FLASH: with them undone, its .c are the author's again."""
    out = []
    if not os.path.isfile(os.path.join(src, "devui", "devui_monocypher_flash.h")):
        out.append("pacote: falta src/devui/devui_monocypher_flash.h (o Monocypher do pacote o inclui: não compilaria)")
    for rel, want in MONOCYPHER.items():
        if hashlib.sha256(lf(os.path.join(OTA, *rel.split("/")))).hexdigest() != want:
            out.append(f"Monocypher 4.0.2: ports/esp-idf/devui_ota/{rel} não é o que o autor publicou (sha256 {want})")
        p = os.path.join(src, "devui", OTA_FILES[rel])
        if rel not in MONOCYPHER_FLASH or not os.path.isfile(p):
            continue
        try:
            same = hashlib.sha256(monocypher_swap(rel, lf(p), back=True)).hexdigest() == want
        except ValueError as e:
            out.append(f"pacote: src/devui/{OTA_FILES[rel]}: as constantes da assinatura ficariam na RAM do ESP8266 ({e})")
            continue
        if not same:
            out.append(f"pacote: src/devui/{OTA_FILES[rel]} difere do ports/esp-idf/devui_ota/{rel} em mais que as "
                       "linhas de MONOCYPHER_FLASH")
    return out


def package_problems(dest, endpoint=False):
    out = properties_problems(os.path.join(dest, "library.properties"))
    out += pio_problems(os.path.join(dest, "library.json"))
    src = os.path.join(dest, "src")
    cmake = open(os.path.join(PORT, "CMakeLists.txt"), encoding="utf-8").read()
    core = [s.replace("src/", "core/") for s in pack_component.cmake_sources(cmake)]
    if not core:
        out.append("CMakeLists.txt do componente: nenhum fonte do núcleo achado (o padrão mudou?)")
    need = core + SHELL + ["devui/devui.h", "devui/devui_esp.c.inc", "devui/devui_why.h", "devui/devui_waits.h",
                           *["devui/" + n for n in port_includes()], *["devui/" + n for n in OTA_FILES.values()],
                           *["devui/" + n for n in FILE_FILES.values()],
                           *["devui/" + n for n in WIFI_FILES.values()], *["devui/" + n for n in QR_FILES.values()],
                           "devui_build_epoch.h",
                           "devui/devui_proto.h",
                           "esp_websocket_client.h", WS_SOURCE, "esp_websocket_client/LICENSE"] + \
        ["devui/" + n for n in COMPAT]
    for s in need:
        if not os.path.isfile(os.path.join(src, s)):
            out.append(f"pacote: falta src/{s}")
    # every file of arduino/src goes (a header of the ESP8266 port left out breaks only that build)
    for name in sorted(os.listdir(os.path.join(ARDUINO, "src"))):
        if name not in SHELL and name not in (LOCAL, TRUST_GEN):
            out.append(f"pacote: arduino/src/{name} fora do SHELL de pack_arduino.py: não iria no pacote")
    # the shell as it is in arduino/src (on a file system that ignores case, a devui.h copied over it is DevUI.h)
    for name in SHELL:
        p = os.path.join(src, name)
        if os.path.isfile(p) and sha256(p) != sha256(os.path.join(ARDUINO, "src", name)):
            out.append(f"pacote: src/{name} não é o de arduino/src")
    if os.path.isfile(os.path.join(src, "esp_websocket_client", "esp_websocket_client.c")):
        out.append("pacote: src/esp_websocket_client/esp_websocket_client.c como .c: o builder do ESP8266 o compilaria "
                   f"(sem ESP-IDF); vai como {WS_SOURCE}")
    for name in COMPAT:  # as they are in arduino/compat
        p = os.path.join(src, "devui", name)
        if os.path.isfile(p) and sha256(p) != sha256(os.path.join(ARDUINO, "compat", name)):
            out.append(f"pacote: src/devui/{name} não é o de arduino/compat")
    for rel, place in OTA_FILES.items():  # the OTA's, as they are in the component
        p = os.path.join(src, "devui", place)
        if rel not in MONOCYPHER_FLASH and os.path.isfile(p) and \
                sha256(p) != sha256(os.path.join(OTA, *rel.split("/"))):
            out.append(f"pacote: src/devui/{place} não é o ports/esp-idf/devui_ota/{rel}")
    out += monocypher_problems(src)
    for name in PORT_INCLUDES:
        p = os.path.join(src, "devui", name)
        if os.path.isfile(p) and sha256(p) != sha256(os.path.join(PORT, "include", name)):
            out.append(f"pacote: src/devui/{name} não é o ports/esp-idf/devui/include/{name}")
    for rel, place in FILE_FILES.items():  # the upload's, as they are in the component
        p = os.path.join(src, "devui", place)
        if os.path.isfile(p) and sha256(p) != sha256(os.path.join(FILE, *rel.split("/"))):
            out.append(f"pacote: src/devui/{place} não é o ports/esp-idf/devui_file/{rel}")
    for comp, files, name in ((WIFI, WIFI_FILES, "devui_wifi"), (QR, QR_FILES, "devui_qr")):
        for rel, place in files.items():  # as they are in the component
            p = os.path.join(src, "devui", *place.split("/"))
            if os.path.isfile(p) and sha256(p) != sha256(os.path.join(comp, *rel.split("/"))):
                out.append(f"pacote: src/devui/{place} não é o ports/esp-idf/{name}/{rel}")
    if os.path.isfile(os.path.join(src, "devui", "qrcodegen", "qrcodegen.c")):
        out.append("pacote: src/devui/qrcodegen/qrcodegen.c como .c: seus nomes colidiriam com o qrcodegen do LVGL; vai "
                   "como qrcodegen.c.inc, compilado dentro do devui_qr.c")
    for name in ("devui_wifi.c", "wifi_setup_core.c", "wifi_setup_page.c"):
        if os.path.isfile(os.path.join(src, "devui", name)):
            out.append(f"pacote: src/devui/{name} como .c: o builder do ESP8266 o compilaria (sem ESP-IDF); vai como "
                       f"{name}.inc")
    if os.path.isfile(os.path.join(src, "devui", "devui_file.c")):
        out.append("pacote: src/devui/devui_file.c como .c: o builder do ESP8266 o compilaria (sem ESP-IDF); vai "
                   "como devui_file.c.inc")
    if os.path.isfile(os.path.join(src, "devui", "devui_ota_esp.c")):
        out.append("pacote: src/devui/devui_ota_esp.c como .c: o builder do ESP8266 o compilaria (sem ESP-IDF); vai "
                   "como devui_ota_esp.c.inc")
    for s in ("LICENSE", "NOTICE", "README.md", "library.properties", "library.json"):
        if not os.path.isfile(os.path.join(dest, s)):
            out.append(f"pacote: falta {s}")
    # the package's texts for people (README.md is the Library Manager's and the registry's page; NOTICE; the examples'
    # README.md): no acronym of the planning (a proposal, a decision, a task), which a reader outside does not know
    public = ["README.md", "NOTICE"]
    ex_dir = os.path.join(dest, "examples")
    if os.path.isdir(ex_dir):
        public += [os.path.join("examples", ex, "README.md") for ex in sorted(os.listdir(ex_dir))
                   if os.path.isfile(os.path.join(ex_dir, ex, "README.md"))]
    for rel in public:
        p = os.path.join(dest, rel)
        if os.path.isfile(p):
            m = INTERNAL_ACRONYM.search(open(p, encoding="utf-8").read())
            if m:
                out.append(f"pacote: {rel.replace(os.sep, '/')} com sigla interna ({m.group(0)}): o texto é público")
    # the SDK's partition table, as it is in the SDK (the key's partition `devui` and the OTA slots, scope §6.10)
    table = os.path.join(dest, *TABLE_IN_PACKAGE.split("/"))
    if not os.path.isfile(table):
        out.append(f"pacote: falta {TABLE_IN_PACKAGE} (a tabela de partições do SDK)")
    elif sha256(table) != sha256(TABLE):
        out.append(f"pacote: {TABLE_IN_PACKAGE} difere da tabela do SDK (ports/esp-idf/devui/partitions.csv)")
    # and its table for a 2 MB flash (F2 DP45 (a)), as it is in the SDK
    table = os.path.join(dest, *TABLE_2MB_IN_PACKAGE.split("/"))
    if not os.path.isfile(table):
        out.append(f"pacote: falta {TABLE_2MB_IN_PACKAGE} (a tabela de 2 MB do SDK)")
    elif sha256(table) != sha256(TABLE_2MB):
        out.append(f"pacote: {TABLE_2MB_IN_PACKAGE} difere da tabela de 2 MB do SDK "
                   "(ports/esp-idf/devui/partitions/single-app-2mb.csv)")
    for path in cli_files():  # the step of the PlatformIO and the CLI it uses
        p = os.path.join(dest, *CLI_IN_PACKAGE.split("/"), os.path.basename(path))
        if not os.path.isfile(p):
            out.append(f"pacote: falta {CLI_IN_PACKAGE}/{os.path.basename(path)}")
        elif sha256(p) != sha256(path):
            out.append(f"pacote: {CLI_IN_PACKAGE}/{os.path.basename(path)} não é o do SDK")
    # the vendored client is the pinned one, unmodified (SOURCE)
    meta, hashes = vendored()
    placed = {"esp_websocket_client.c": WS_SOURCE,
              "include/esp_websocket_client.h": "esp_websocket_client.h", "LICENSE": "esp_websocket_client/LICENSE"}
    if set(hashes) != set(placed):
        out.append(f"SOURCE: os hashes devem cobrir {sorted(placed)}, cobrem {sorted(hashes)}")
    for rel, want in hashes.items():
        p = os.path.join(src, placed.get(rel, rel))
        if os.path.isfile(p) and sha256(p) != want:
            out.append(f"esp_websocket_client {meta.get('version')}: {rel} não é o da origem (sha256 {sha256(p)}, "
                       f"SOURCE {want})")
    if meta.get("license") != "Apache-2.0":
        out.append(f"esp_websocket_client: licença {meta.get('license')} no SOURCE, esperada Apache-2.0")
    # the same version as the ESP-IDF builds resolve (examples/hello/components.pinned)
    pinned = open(os.path.join(ROOT, "examples", "hello", "components.pinned"), encoding="utf-8").read()
    m = re.search(r"^espressif/esp_websocket_client (\S+) ([0-9a-f]{64})$", pinned, re.M)
    if not m or m.group(1) != meta.get("version") or m.group(2) != meta.get("registry_component_hash"):
        out.append("esp_websocket_client: a versão ou o hash do SOURCE não é o de examples/hello/components.pinned")
    # the endpoint and its roots: always there (without them the board never connects); packed without --endpoint,
    # exactly the production's
    local = os.path.join(src, LOCAL)
    if not os.path.isfile(local):
        out.append(f"pacote: falta src/{LOCAL} (o endpoint e as raízes: sem ele a placa fica \"sem raízes de "
                   "confiança\" e nunca conecta)")
    elif not endpoint:
        with open(local, encoding="ascii", newline="") as f:
            got = f.read()
        if got != endpoint_text(PRODUCTION_ENDPOINT, read_roots(PRODUCTION_ROOTS), PRODUCTION_ORDER_KEYS):
            out.append(f"pacote: src/{LOCAL} num pacote sem --endpoint deve ser o da produção ({PRODUCTION_ENDPOINT} e "
                       f"{os.path.relpath(PRODUCTION_ROOTS, ROOT).replace(os.sep, '/')}), não um endpoint de teste")
    out += trust_problems(src, endpoint)
    for dirpath, dirnames, filenames in os.walk(dest):
        lower = [n.lower() for n in dirnames + filenames]
        for n in sorted({n for n in lower if lower.count(n) > 1}):
            out.append(f"pacote: dois nomes iguais sem caixa em {os.path.relpath(dirpath, dest)}: {n} (Windows, macOS)")
        for n in dirnames + filenames:
            rel = os.path.relpath(os.path.join(dirpath, n), dest).replace(os.sep, "/")
            if rel == "src/devui/sdkconfig.h":
                continue  # the compat header of the ESP8266 (arduino/compat), checked above: not a build's sdkconfig
            if n in FORBIDDEN or n.startswith("sdkconfig") or n.startswith("dependencies.lock"):
                out.append(f"pacote: não devia ter {os.path.relpath(os.path.join(dirpath, n), dest)}")
    examples = os.path.join(dest, "examples")
    for ex in sorted(os.listdir(examples)) if os.path.isdir(examples) else []:
        if not os.path.isfile(os.path.join(examples, ex, ex + ".ino")):
            out.append(f"examples/{ex}: falta {ex}.ino (o Arduino exige o nome da pasta)")
        ex_table = os.path.join(examples, ex, "partitions.csv")
        if not os.path.isfile(ex_table):
            out.append(f"examples/{ex}: falta partitions.csv na pasta do sketch (a tabela do SDK, que o core lê dali; "
                       f"sem ela, a tabela padrão do core não tem a partição devui)")
        elif sha256(ex_table) != sha256(TABLE):
            out.append(f"examples/{ex}: partitions.csv difere da tabela do SDK (ports/esp-idf/devui/partitions.csv)")
        if os.path.isdir(os.path.join(examples, ex, "web")) and \
                not os.path.isfile(os.path.join(examples, ex, "devui_bundle.h")):
            out.append(f"examples/{ex}: falta o devui_bundle.h do web/")
        for rel, place in TWINS.get(ex, []) + SIBLINGS.get(ex, []):  # the copies, as they are in the repository
            s, d = os.path.join(ROOT, *rel.split("/")), os.path.join(examples, ex, place)
            pairs = [(os.path.join(s, n), os.path.join(d, n)) for n in sorted(os.listdir(s)) if not generated_in(s, [n])] \
                if os.path.isdir(s) else [(s, d)]
            for a, b in pairs:
                if not os.path.isfile(b) or sha256(a) != sha256(b):
                    out.append(f"examples/{ex}/{os.path.relpath(b, os.path.join(examples, ex))}: não é o {rel} do SDK")
        for name, text in schema_texts(ex).items():
            p = os.path.join(examples, ex, *name.split("/"))
            if not os.path.isfile(p) or lf(p) != text.encode("utf-8"):
                out.append(f"examples/{ex}/{name}: não é o que o devui schema gen faz do {SCHEMAS[ex]}")
    return out


def main(argv):
    try:
        sys.stdout.reconfigure(errors="backslashreplace")
    except (AttributeError, ValueError):
        pass
    if argv == ["--check"]:
        problems = properties_problems(os.path.join(ARDUINO, "library.properties"))
        problems += pio_problems(os.path.join(ARDUINO, "library.json"))
        dest = None
    else:
        args, endpoint, roots, keys = [], None, None, None
        it = iter(argv)
        for a in it:
            if a == "--endpoint":
                endpoint = next(it, None)
            elif a == "--roots":
                roots = next(it, None)
            elif a == "--order-keys":
                keys = next(it, None)
            else:
                args.append(a)
        if len(args) != 1 or args[0].startswith("-") or (endpoint is None) != (roots is None) or \
                (keys is not None and endpoint is None):
            print(__doc__)
            return 2
        try:
            dest = pack(args[0], endpoint, roots, keys)
        except (RuntimeError, ValueError, OSError, devui_pack.PackError) as e:
            print(f"pack_arduino: {e}")
            return 1
        problems = package_problems(dest, endpoint is not None)
    for p in problems:
        print(p)
    if problems:
        return 1
    where = endpoint_of(dest) if dest else None
    roots_rel = os.path.relpath(PRODUCTION_ROOTS, ROOT).replace(os.sep, "/")
    shown = dest.replace(os.sep, "/") if dest else None  # one separator on Windows too (../lib/ThingFace)
    print(f"ok: {NAME} {pack_component.sdk_version()}" + (f", pacote em {shown}" if dest else "")
          + ("" if where is None else f" (produção: {where[0]}, raízes de {roots_rel})" if where[1]
             else f" (endpoint de teste {where[0]})"))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

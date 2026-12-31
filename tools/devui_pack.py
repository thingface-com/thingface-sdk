#!/usr/bin/env python3
"""devui pack (T5.1): packs a web folder into a DVU1 container and its manifest (spec §13a), deterministically.

Usage: devui_pack.py <web dir> [<out dir>] [--product NAME] [--version V] [--c-source FILE] [--arduino FILE]
                     [--target CHIP] [--sign-key FILE] [--security-version N] [--acoes FILE]
Writes <out>/bundle.dvu and <out>/bundle.manifest.json; with --c-source, also a C file with both as byte arrays, for
the firmware to embed (the SDK computes their SHA-256 at boot; it never receives the hashes ready); with --arduino,
the devui_bundle.h of an Arduino sketch (F2 T11.2): the same container and manifest, for DevUI.begin(DEVUI_BUNDLE).
`devui pack web/` with no output named (scope §6.3, the Arduino hello world) writes devui_bundle.h beside web/, in
the sketch's folder. It only packs: nothing is published (the publishing CLI is another tool, D10).

devui_bundle.h defines its arrays as C++17 inline variables: one object in the program, however many .cpp include it
(a static array would be one copy in the flash per .cpp, the finding of T11.1's review; the Arduino core 3.3 builds
with -std=gnu++2b). It is C++ only, as DevUI.h.

The signature (F3 T4.2; devui.1 spec, thingface-hub §13c.3 and §13c.4): with --sign-key FILE (the maker's Ed25519 key, the
PKCS#8 PEM of `devui keygen`), the packer signs "devui.1/bundle\\0" || SHA-256 of the container || SHA-256 of the
manifest it just wrote (tools/devui_sign.py) and writes the 72 bytes (the key's fingerprint and the Ed25519) next to
them: <out>/bundle.sig, the devui_bundle_sig array of --c-source and devui_bundle_sig_data in DEVUI_BUNDLE of
--arduino. The firmware sends them in the HELLO's BUNDLE_SIG, and the cloud checks them with the product's keys; the
private key never goes into the firmware. A key that does not read: exit code 2, nothing written. The signature covers
these very bytes: pack again, sign again.

The security version (F3 T4.4; spec §13a, §13c.5): --security-version N (an integer from 0 to 4294967295) writes
"security_version": N in the manifest, which the signature covers; the cloud refuses a signed publication below the
highest the product took (anti-rollback). Without it the manifest has no such field, byte for byte as before.

The named actions (F3 B18 etapa 3, decisions C1 and C4; docs/api-de-dispositivos.md, "Ações com nome"): --acoes FILE,
or without it acoes.json beside the web folder (main/acoes.json for main/web/; in Arduino, the sketch's folder), a JSON
list that goes in the manifest as "acoes", so the signature and the MANIFEST_HASH of the HELLO cover it. Each action:
"nome" ([a-z0-9-]{1,32}, unique), "descricao" (1 to 120 characters), "papel_minimo" (dono, operador or leitor),
"payload" (the JSON the device gets; "{{nonce}}" and "{{p:<name>}}" only as the whole value of a field) and optional
"params" ({"<name>": {"tipo": "texto"|"inteiro"|"booleano", "min"?, "max"?, "max_len"? (texto, up to 64)}}), at most
32, each final payload up to 4 KB in the worst case of its parameters and nested at most 124 deep, the whole manifest
up to 8 KB (C5). A list that breaks a rule is refused with the action and the field (acoes.json[2]
("acionar").params.tempo.max: ...), exit code 2, nothing written; JSON that does not parse, with the line and column.
Without the file the manifest has no such field, byte for byte as before.

The simple database's tables (P82) are not the firmware's since the P84 (T24.6; spec §13k.3): they are declared in the
product, in the "Banco de dados" tab of the product's page or with `devui tables push tabelas.json` (tools/devui.py),
never in the manifest. A tabelas.json beside the web folder is an error (exit code 2, nothing written), with that
reason, so a project of before does not believe its tables went with the firmware; --tabelas is gone and says the same.

Exit code 2 with the reason when the folder breaks a rule (path, extension, size, count, an absolute path out of /_devui/ in HTML, CSS or JS: absolute_ref), nothing
written.
--target (IDF_TARGET: esp32, esp32c3...; devui_add_bundle passes it in an ESP-IDF build) picks the room of the default
partition table the size warning uses; without it, or with a chip never measured, the smallest room among the chips
where the example fits that table (DEFAULT_TABLE_ROOM; the C3's and the C6's, negative, would warn on every UI). A
name that is not an IDF_TARGET (ESP32-S3, s3...) is refused, exit code 2.

Ceilings (F1 T2.15): the cloud refuses a container above 512 KiB or whose files sum more than 4 MiB decompressed
(thingface-server-cs, ThingFace.Formats/Dvu1.cs, MaxContainer and MaxRawTotal; spec §13a). The packer refuses the
same folder on the PC, with the same numbers (tests/test_pack.py compares them with the server's source when it is
beside the SDK).
--skip-ceilings turns that check off; it exists only for the control that shows the server refusing what passed here.
A signed publication of the CLI (devui.py publish --sign-key, F3 T4.5) goes up to 4 MiB of container and 16 MiB
decompressed (MAX_SIGNED_CONTAINER, MAX_SIGNED_RAW_TOTAL), the cloud holding the ceiling of the account's plan; the
firmware's bundle, which the device uploads, keeps the 512 KiB even when signed here.

Reproducibility (spec P27, accepted for the F1 on 14/10): the same folder gives the same container, and so the same
BUNDLE_HASH, on the same machine, run after run (tests/test_pack.py: in one process and in two, with other hash
seeds). The gzip header is fixed here (OS = 255 on every Python; gzip.compress wrote 3 on 3.12 for Linux), so what is
left to vary between machines is the deflate stream of the zlib behind Python: the manifest's "deflate" names it.
Measured on 14/10, each folder packed twice on each side, both runs equal:
  folder                          Windows, Python 3.14.5, zlib-ng 2.2.4   WSL Ubuntu 24.04, Python 3.12.3, zlib 1.3
  tests/web (136 B)               c837ba5a9b0a1452...                     c837ba5a9b0a1452... (the same)
  examples/led/web (1,271 B)      79358b2d2bb1dde3...                     79358b2d2bb1dde3... (the same)
  117,550 B of text and JS (*)    4a18cf196245e57c...                     75cb87958c2f3a99...
(*) devui-1.md, gateway.rs and the dist of thingface-js of 14/10, five files: the two small deflate streams match,
the three of 10 KB and more do not (13,491 B against 13,465 B for the biggest), so the two hashes differ. Before the
fixed header, the two small folders differed too, by that one byte. A packer's own deflate, free of the platform, is
left to the F3, before the signature.
"""

import argparse
import hashlib
import json
import os
import re
import sys
import zlib

MAX_FILES = 64
MAX_PATH = 100
# The cloud's ceilings, the same numbers as thingface-server-cs ThingFace.Formats/Dvu1.cs (spec §13a, scope §6.10)
MAX_CONTAINER = 512 * 1024  # the whole container, table included; the server refuses above it
MAX_RAW_TOTAL = 4 * 1024 * 1024  # every file decompressed, summed; the server refuses above it
# A signed publication of the CLI (F3 T4.5): the plan of the product's account gives 1, 2 or 4 MiB; the biggest is
# the hard ceiling, and the cloud refuses above the plan's. The decompressed ceiling is 4 times the container's
# (thingface-server-cs Dvu1.RawCeiling), at least MAX_RAW_TOTAL. A device's upload stays at MAX_CONTAINER.
MAX_SIGNED_CONTAINER = 4 * 1024 * 1024
MAX_SIGNED_RAW_TOTAL = 16 * 1024 * 1024
# The app partition of ESP-IDF's default table ("Single factory app, no OTA"): 1 MB.
DEFAULT_APP_SIZE = 1024 * 1024
# Room left in it by the LED example (Wi-Fi, TLS, esp_websocket_client and the SDK, with the example's own UI and
# sdkconfig.defaults, -Og with the devui component at -Os), per target: DEFAULT_APP_SIZE minus devui_led.bin, built
# by tools/ci_idf_led.sh on ESP-IDF 5.5.5 with the fictitious Wi-Fi and the throwaway CA of 619 B it writes (the
# firmware's size follows them, in steps of 16 B) (decision of 15/10, DP29 of the F2; scope §6.10). Above it, the firmware needs a bigger app slot. Negative: the
# example alone does not fit (the C6 and, since 11/11, the C3: decision of 11/11, both take the SDK's table, as the
# example does on every target). tools/check_app_room.py, run by ci_idf_led.sh after each build, fails when the
# build leaves less than this, so the number cannot age again, as the single 86,000 B of 13/10 (the C3, T7.3) did.
# The packer uses the measured room minus DEFAULT_TABLE_ROOM_MARGIN: it warns a little early, which is safe, and the
# example may grow up to the margin before the check fails and someone has to measure again (each change in the core
# grew it by ~0.5 to 1 KB on 15/10).
DEFAULT_TABLE_ROOM_MEASURED = ("29/12/2026, the SDK 1.32.2 with the phone's features (6.4 to 6.6 KB a target "
                               "since 19/12)")
DEFAULT_TABLE_ROOM_MARGIN = 4096
# 16/10: the handler of the trust orders (its check, what the device keeps, mbedTLS's ECDSA verification) took 7.5 to
# 8.5 KB of each target's room; then (DP45 (c)) -Os in the devui component gave back ~6 to 7 KB and the examples'
# mbedTLS with only what the SDK uses ~22 to 25 KB (before both: ESP32 99,488, C3 5,216, S3 75,744, P4 82,368 and C6
# -56,176 B, examples/led/README.md, "Tamanho"); measured again on 18/10 by the train of f2/esp8266 (the core's
# "try again", decision 6): ESP32 124,192, C3 32,384, S3 99,008, P4 109,616 and C6 -28,960 B; on 23/10 (f2/linha-codigo
# over 0e77f7a) 3.0 to 3.3 KB of the margin were still left; measured again on 26/10 by the run of f3/api-disp-sdk over
# 604f96d, past the margin by 1.5 to 2.2 KB (the F3's audit, BUNDLE_SIG, provisioning token, factory identity and API
# session): ESP32 118,544, C3 26,048, S3 93,376, P4 103,408 and C6 -35,296 B; measured again on 27/10 by the run of
# f3/b18-e4-sdk over 085925a, past the margin by 0.3 to 0.8 KB (the device API's session close, the call of another
# device, devui_call, and the rename to ThingFace): ESP32 114,128, C3 21,232, S3 88,864, P4 98,560 and C6 -40,112 B;
# measured again on 11/11 by the run of c3/tabela over the main of 05460ad (the same sizes as the verification of
# e73fb98 that failed that morning), past the margin by 14.3 to 23.9 KB (the local mode of the P77, the simple
# database of the P82, the account's preferences of the P83 and the REFUSAL 4 of the P84: 26,960 to 27,968 B a target
# since 27/10, 18,432 B on the C6; the C3 no longer fits the default table): ESP32 86,672, C3 -6,672, S3 61,904,
# P4 70,592 and C6 -58,544 B; measured again on 14/12 on the SDK 1.17.0, the first with the example as a release
# build (the production roots and order keys in the place of the staging ones), past the margin by 0.3 to 3.7 KB since
# before the 1.14.0 (the check had been failing on the main, with the CI off): 4,416 to 7,840 B a target since 11/11:
# ESP32 79,136, C3 -14,464, S3 54,512, P4 66,176 and C6 -66,384 B; measured again on 19/12 on the SDK 1.22.0, past the
# margin by 0.4 to 2.9 KB (the requests through the cloud of the 1.21.0, ~4.3 KB, and the unlink that erases the Wi-Fi
# and the board of another product of the 1.22.0, ~1.2 KB; 6,960 to 7,152 B a target since 14/12):
# ESP32 72,160, C3 -21,616, S3 47,552, P4 59,056 and C6 -73,520 B; measured again on 29/12 on the SDK 1.32.2 with the
# phone's features (P96), past the margin by 2.3 to 2.5 KB (6,432 to 6,640 B a target since 19/12, of which the phone's
# features are ~1.1 KB in a firmware that uses none, and the rest is of the 1.23.0 to the 1.32.2):
# ESP32 65,680, C3 -28,176, S3 41,120, P4 52,416 and C6 -80,080 B
DEFAULT_TABLE_ROOM_BUILT = {
    "esp32": 65680,
    "esp32c3": -28176,
    "esp32s3": 41120,
    "esp32c6": -80080,
    "esp32p4": 52416,
}
DEFAULT_TABLE_ROOM = {t: room - DEFAULT_TABLE_ROOM_MARGIN for t, room in DEFAULT_TABLE_ROOM_BUILT.items()}
TARGET_NAMES = {"esp32": "ESP32", "esp32c3": "ESP32-C3", "esp32s3": "ESP32-S3", "esp32c6": "ESP32-C6",
                "esp32p4": "ESP32-P4"}
# What an IDF_TARGET looks like (esp32, esp32s2, esp32c61, esp32h2, linux...): a chip of the IDF never measured here
# still packs, with the fallback room; a name in another spelling (ESP32-S3, s3) is a mistake, refused.
IDF_TARGET_NAME = re.compile(r"^(esp32[a-z0-9]*|linux)$")
# The SDK's partition table, the one the warning names (F2 T3.2): two OTA slots of 1.875 MB, room for a 512 KB bundle.
# In the package of the ESP Component Registry (tools/pack_component.py) it is partitions.csv of the devui component.
SDK_PARTITION_TABLE = "ports/esp-idf/devui/partitions.csv"
# the SDK's table for a 2 MB flash: one app slot of 1.859 MB, no OTA (F2 DP45 (a), decision of 16/10, afternoon)
SDK_PARTITION_TABLE_2MB = "ports/esp-idf/devui/partitions/single-app-2mb.csv"
EXTENSIONS = {
    "html", "htm", "css", "js", "mjs", "json", "webmanifest", "map",
    "svg", "png", "jpg", "jpeg", "gif", "webp", "ico", "woff", "woff2", "txt", "wasm",
}
GZIP_HEADER = bytes.fromhex("1f8b08000000000002ff")  # deflate, no flags, mtime 0, XFL 2 (level 9), OS 255 (unknown)
PATH_OK = re.compile(r"^[A-Za-z0-9._/-]+$")
RESERVED = ("_devui/", ".well-known/")


class PackError(Exception):
    pass


def check_path(rel):
    """The rules of spec §13a; the cloud applies the same ones to whatever arrives (T2.8)."""
    b = rel.encode("utf-8")
    if not 1 <= len(b) <= MAX_PATH:
        raise PackError(f"caminho com {len(b)} bytes (1 a {MAX_PATH}): {rel}")
    if not PATH_OK.match(rel):
        raise PackError(f"caractere fora de A-Z a-z 0-9 . _ - /: {rel}")
    if rel.startswith("/") or "//" in rel or rel.endswith("/"):
        raise PackError(f"barra no começo, dupla ou no fim: {rel}")
    if any(seg in ("", ".", "..") for seg in rel.split("/")):
        raise PackError(f"segmento . ou ..: {rel}")
    low = rel.lower()
    if any(low.startswith(r) or low == r.rstrip("/") for r in RESERVED):
        raise PackError(f"prefixo reservado (D17): {rel}")
    ext = rel.rsplit(".", 1)[-1].lower() if "." in rel.rsplit("/", 1)[-1] else ""
    if ext not in EXTENSIONS:
        raise PackError(f"extensão fora da lista fechada: {rel}")


# Absolute paths (decision of 15/10, "Caminhos absolutos no bundle"; spec §13a): the port of absolute_ref of
# the server (thingface-server-cs Dvu1.AbsoluteRef), which refuses the upload of such a bundle; here the same folder
# is refused on the PC, with the same message, file and line (tests/test_pack.py runs the server's cases, the hub's
# frozen vectors, when they are beside the SDK). The UI is served under /_t/<credential>/: a relative path inherits the prefix, an absolute one falls out of it
# and gets a 404 in the cloud. Only /_devui/ (the platform's lib and env) may be named absolutely.
REF_TYPES = {"html", "htm", "css", "js", "mjs"}  # text/html, text/css and text/javascript in the server's content_type
PLATFORM_PREFIX = b"/_devui/"
PATH_ATTRS = (b"src", b"href", b"action", b"formaction", b"poster", b"data", b"srcset")
ASCII_SPACE = b" \t\n\x0c\r"  # Rust's is_ascii_whitespace (no \x0b, which Python's bytes.isspace() takes)
REF_END = b"\"'`)>" + ASCII_SPACE


def path_byte(b):
    """A byte of a path right after the / of an absolute reference: so //, a lone / and /> are not paths."""
    return chr(b).isascii() and (chr(b).isalnum() or b in b"_.-~%")


def absolute_ref(path, raw):
    """The first absolute path out of /_devui/ in the text of an HTML, CSS or JS file, as "<file>:<line>: <ref>"; None
    when there is none. Textual, with no parser, the server's rule: a / followed by a path byte and not starting
    /_devui/, preceded by a quote (" ' `), by url( and optional spaces, or by a space, one of PATH_ATTRS (any case) and
    = (an HTML attribute without quotes). A path in a comment counts too."""
    for i in range(1, len(raw) - 1):
        if raw[i] != 0x2F or not path_byte(raw[i + 1]) or raw.startswith(PLATFORM_PREFIX, i):
            continue
        before = raw[:i]
        quoted = raw[i - 1] in b"\"'`"
        trimmed = before.rstrip(ASCII_SPACE)
        css_url = len(trimmed) >= 4 and trimmed[-4:].lower() == b"url("
        attr = before.endswith(b"=") and any(
            len(before) - 1 > len(a) and before[-1 - len(a):-1].lower() == a and before[-2 - len(a)] in ASCII_SPACE
            for a in PATH_ATTRS)
        if quoted or css_url or attr:
            line = 1 + before.count(b"\n")
            window = raw[i:i + 60]
            end = next((k for k, b in enumerate(window) if b in REF_END), len(window))
            return f"{path}:{line}: {raw[i:i + end].decode('utf-8', 'replace')}"
    return None


def check_refs(rel, raw):
    ext = rel.rsplit(".", 1)[-1].lower()
    at = absolute_ref(rel, raw) if ext in REF_TYPES else None
    if at is not None:  # the server's words (thingface-server-cs Publish.BundleError, BundleErrorKind.Absolute)
        raise PackError(f"caminho absoluto fora de /_devui/: {at}")


# The interface's configuration (spec §13a, "Origens de fora"; since 1.16.0): devui.json at the root of the bundle. Its
# "connect" lists the outside origins the page may call, which the cloud adds to the connect-src of the page's CSP.
# The port of IsConnectOrigin and ConnectOf of the server (thingface-server-cs src/ThingFace.Formats/Dvu1.cs), with
# the server's words: the cloud refuses on upload what is refused here.
CONFIG_FILE = "devui.json"
MAX_CONNECT = 4
ORIGIN_LABEL = re.compile(r"[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\Z")


def is_connect_origin(o):
    """https://, a host name in lowercase with a dot (never an IP nor a wildcard) and, if any, the port; no path."""
    if not isinstance(o, str) or not o.startswith("https://"):
        return False
    host, colon, port = o[len("https://"):].partition(":")
    if colon and (not re.fullmatch(r"[1-9][0-9]{0,4}", port) or int(port) > 65535):
        return False
    labels = host.split(".")
    if not host or len(host) > 253 or len(labels) < 2 or any(not ORIGIN_LABEL.match(lb) for lb in labels):
        return False
    return not re.fullmatch(r"[0-9]+", labels[-1])  # a last label of digits only is an IP


def json_text(v):
    return json.dumps(v, ensure_ascii=False)


def check_config(raw):
    """Refuses a devui.json the cloud would refuse; returns the origins of its "connect"."""
    def bad(why):
        return PackError(f"formato: {CONFIG_FILE}: {why}")
    try:
        doc = json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, ValueError):
        raise bad("não é JSON") from None
    if not isinstance(doc, dict):
        raise bad("não é um objeto")
    if "connect" not in doc:
        return []
    connect = doc["connect"]
    if not isinstance(connect, list):
        raise bad("connect não é uma lista")
    if len(connect) > MAX_CONNECT:
        raise bad(f"connect com mais de {MAX_CONNECT} origens")
    seen = []
    for o in connect:
        if not is_connect_origin(o):
            raise bad(f"connect: origem fora da forma https://host[:porta]: {json_text(o)}")
        if o in seen:
            raise bad(f"connect: origem repetida: {json_text(o)}")
        seen.append(o)
    return seen


def collect(web):
    """[(path in the bundle, file)], sorted. The .d.ts are left out: types are for the editor, as the casa.d.ts of `devui schema
    gen`, and the page never asks for them."""
    files = []
    for root, dirs, names in os.walk(web):
        dirs.sort()
        for n in names:
            if n.endswith(".d.ts"):
                continue
            full = os.path.join(root, n)
            rel = os.path.relpath(full, web).replace(os.sep, "/")
            files.append((rel, full))
    if not files:
        raise PackError("pasta vazia")
    if len(files) > MAX_FILES:
        raise PackError(f"{len(files)} arquivos (até {MAX_FILES})")
    for rel, _ in files:
        check_path(rel)
    files.sort(key=lambda f: f[0].encode("utf-8"))  # byte order, not the locale's
    return files


def gzip_member(raw):
    """One gzip member with a fixed header around zlib's level 9 deflate: no name, mtime 0, XFL 2, OS 255.

    gzip.compress(mtime=0) gave OS = 3 on Python 3.12 for Linux (zlib writes it) and 255 on 3.13 and later, so the
    same compressor gave two containers (P27). The deflate stream is still the platform's zlib (named in the manifest's
    "deflate"); a deflate of the packer's own is for the F3."""
    c = zlib.compressobj(9, zlib.DEFLATED, -zlib.MAX_WBITS)
    body = c.compress(raw) + c.flush()
    return GZIP_HEADER + body + zlib.crc32(raw).to_bytes(4, "little") + (len(raw) & 0xFFFFFFFF).to_bytes(4, "little")


def check_raw_total(total, signed=False):
    most = MAX_SIGNED_RAW_TOTAL if signed else MAX_RAW_TOTAL
    if total > most:
        raise PackError(f"{total} B descomprimidos somando todos os arquivos; a nuvem recusa acima de {most} B "
                        f"({most // (1024 * 1024)} MiB{', assinado' if signed else ''}, §13a)")


def check_container(size, signed=False):
    if signed:
        if size > MAX_SIGNED_CONTAINER:
            raise PackError(f"contêiner de {size} B; a nuvem recusa acima de {MAX_SIGNED_CONTAINER} B mesmo assinado "
                            "(4 MiB, o teto do plano Fabricante)")
        return
    if size > MAX_CONTAINER:
        raise PackError(f"contêiner de {size} B; a nuvem recusa acima de {MAX_CONTAINER} B (512 KiB por bundle, §13a; "
                        "acima disso, só assinado e publicado pela CLI, com o teto do plano)")


def pack(web, check_ceilings=True, check_absolute=True, signed=False):
    """Returns (container bytes, list of (path, raw_len, gz_len)).

    check_ceilings=False skips the cloud's ceilings: only for the control of T2.15 (the server must refuse then).
    check_absolute=False skips absolute_ref: only for the controls of the checks that look at a packed bundle again
    (tools/pack_espui.py, package_problems).
    signed=True takes the ceilings of a signed publication of the CLI (F3 T4.5: up to 4 MiB, the plan deciding in the
    cloud); a firmware's bundle, which the device uploads, keeps the 512 KiB."""
    files = collect(web)
    if check_ceilings:  # before compressing anything: a folder of 1 GB is refused at once
        check_raw_total(sum(os.path.getsize(full) for _, full in files), signed)
    entries, blobs = [], []
    offset = 0
    for rel, full in files:
        with open(full, "rb") as f:
            raw = f.read()
        if check_absolute:
            check_refs(rel, raw)
            if rel == CONFIG_FILE:
                check_config(raw)
        gz = gzip_member(raw)
        entries.append((rel.encode("utf-8"), offset, len(gz), len(raw)))
        blobs.append(gz)
        offset += len(gz)
    head = bytearray(b"DVU1")
    head += len(entries).to_bytes(2, "little") + (0).to_bytes(2, "little")
    for path, off, gzl, rawl in entries:
        head += bytes([len(path)]) + path
        head += off.to_bytes(4, "little") + gzl.to_bytes(4, "little") + rawl.to_bytes(4, "little")
    container = bytes(head) + b"".join(blobs)
    if check_ceilings:
        check_raw_total(sum(r for _, _, _, r in entries), signed)  # what was read, in case a file grew since the first sum
        check_container(len(container), signed)
    return container, [(p.decode(), r, g) for p, _, g, r in entries]


def table_room(target=None):
    """(target, room) of the default table for that chip; with no target, or one never measured, the smallest room
    among the chips where the example fits (decision of 15/10, DP29): the C3's and the C6's are negative, and a
    warning that fires on every UI is noise."""
    if target in DEFAULT_TABLE_ROOM:
        return target, DEFAULT_TABLE_ROOM[target]
    return min(((t, r) for t, r in DEFAULT_TABLE_ROOM.items() if r >= 0), key=lambda kv: kv[1])


def idf_target(name):
    """--target: an IDF_TARGET, or argparse's error (exit code 2)."""
    if not IDF_TARGET_NAME.match(name):
        raise argparse.ArgumentTypeError(
            f"{name!r} não é um IDF_TARGET; use o nome do ESP-IDF, em minúsculas e sem hífen (medidos: "
            f"{', '.join(DEFAULT_TABLE_ROOM)})")
    return name


def warnings(size, target=None):
    """What the size of a container means for the firmware that embeds it, on that target (IDF_TARGET)."""
    out = []
    chip, room = table_room(target)
    if size > room:
        name = TARGET_NAMES[chip]
        if room < 0:
            why = (f"no {name}, o exemplo do LED não cabe no app de 1 MB da tabela de partições padrão do ESP-IDF nem "
                   f"sem bundle (faltam {-room} B), então este contêiner de {size} B também não")
        else:
            why = (f"contêiner de {size} B, acima dos {room} B que sobram no app de 1 MB da tabela de partições "
                   f"padrão do ESP-IDF no {name} (o exemplo do LED)")
        if chip != target:
            unknown = f"o alvo {target} não foi medido" if target else "sem o alvo (--target)"
            misfit = [TARGET_NAMES[t] for t, r in DEFAULT_TABLE_ROOM.items() if r < 0]
            misfit = f" (no {' e no '.join(misfit)}, o exemplo nem cabe nela)" if misfit else ""
            why = (f"{unknown}, vale o menor limiar entre os alvos em que o exemplo cabe na tabela padrão, o do "
                   f"{name}{misfit}: {why}")
        out.append(f"{why} (medido em {DEFAULT_TABLE_ROOM_MEASURED}); use a tabela de "
                   f"partições do SDK, {SDK_PARTITION_TABLE} (no pacote do Registry, partitions.csv do componente "
                   "devui), com dois slots OTA de 1,875 MB, que comportam o bundle de 512 KB e pedem flash de 4 MB: "
                   "CONFIG_PARTITION_TABLE_CUSTOM=y, CONFIG_PARTITION_TABLE_CUSTOM_FILENAME com o caminho dela e "
                   "CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y no sdkconfig, como em examples/led/sdkconfig.defaults; num "
                   f"flash de 2 MB, sem OTA, a de app único de 1,859 MB, {SDK_PARTITION_TABLE_2MB} "
                   "(partitions/single-app-2mb.csv do componente), com CONFIG_ESPTOOLPY_FLASHSIZE_2MB=y")
    return out


def deflate_name():
    """The compressor behind Python's zlib: the gzips, and so the container's hash, depend on it (spec P27)."""
    ng = getattr(zlib, "ZLIBNG_VERSION", None)
    return f"zlib-ng {ng}" if ng else f"zlib {zlib.ZLIB_VERSION}"


SECURITY_VERSION_MAX = 2**32 - 1


def security_version(text):
    """argparse type of --security-version: an integer from 0 to 4294967295 in decimal digits (spec §13a)."""
    if not re.fullmatch(r"[0-9]{1,10}", text) or int(text) > SECURITY_VERSION_MAX:
        raise argparse.ArgumentTypeError(f"um inteiro de 0 a {SECURITY_VERSION_MAX}")
    return int(text)


# The named actions (F3 B18 etapa 3, decisions C1 and C4): the list `acoes` of the manifest, declared by the developer
# in acoes.json beside web/ (never inside it: the folder is what the browser gets). The cloud learns it only from the
# manifest `devui publish` sends (C3, C7: a device never sends its manifest) and turns
# POST /v1/devices/{id}/actions/{nome} into the payload below; it refuses a bad list at the publication too (defence
# twice). The rules, the same numbers as the cloud's:
ACOES_FILE = "acoes.json"
MAX_ACOES = 32
ACAO_NAME = re.compile(r"[a-z0-9-]{1,32}")
PARAM_NAME = re.compile(r"[a-z0-9_-]{1,32}")
MAX_DESCRICAO = 120  # characters
PAPEIS = ("dono", "operador", "leitor")
TIPOS = ("texto", "inteiro", "booleano")
MAX_TEXTO = 64  # characters of a "texto" parameter, its max_len's ceiling and default
MAX_ACAO_PAYLOAD = 4096  # the final payload, in the worst case of its parameters (the 4 KB of every message, A8)
# the whole manifest (C5 of 27/10): the cloud takes up to 8 KB of it (thingface-server-cs BundleSignature.MaxManifest)
MAX_MANIFEST = 8192
# An app of several devices (F3 B10, spec §13d): its manifest declares each alias and the project_key of its product, in
# "devices"; the cloud's limits (thingface-server-cs AppRules: MaxAliases, MaxAlias, MaxManifest)
APP_ALIASES_MAX = 6
APP_ALIAS_MAX = 16
APP_MANIFEST_MAX = 4096
NONCE_LEN = 16  # "{{nonce}}" becomes 16 hex digits drawn by the cloud
INT64 = (-2**63, 2**63 - 1)  # an "inteiro" parameter, its default range
# the integers the cloud's JSON (serde_json) reads as integers: beyond them it reads a float, and writes it back other
ACAO_INT = (-2**63, 2**64 - 1)
ACAO_KEYS = {"nome", "descricao", "papel_minimo", "payload", "params"}
PARAM_KEYS = {"texto": {"tipo", "max_len"}, "inteiro": {"tipo", "min", "max"}, "booleano": {"tipo"}}
PLACEHOLDER = re.compile(r"\{\{(nonce|p:([^{}]*))\}\}")
# the cloud reads the manifest with serde_json, which refuses JSON nested 128 deep: the manifest's object, the list
# acoes and the action's object take 3 of the 127 it reads, so a payload nests at most 124 lists and objects
MAX_PAYLOAD_DEPTH = 124


def acao_error(where, msg):
    return PackError(f"{where}: {msg}")


def no_duplicates(pairs):
    """object_pairs_hook: a key twice in an object is a mistake json.loads hides (the last one wins)."""
    out = {}
    for k, v in pairs:
        if k in out:
            raise ValueError(f"a chave {k!r} aparece duas vezes no mesmo objeto")
        out[k] = v
    return out


def is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def check_text(v, where):
    """A string the cloud reads back as the same bytes: no lone surrogate (serde_json refuses one)."""
    if any(0xD800 <= ord(ch) <= 0xDFFF for ch in v):
        raise acao_error(where, "texto com um surrogate UTF-16 solto")


def payload_worst(v, params, used, where, depth=0):
    """The bytes the value takes in the final payload in the worst case of its parameters, compact JSON in UTF-8 as
    the cloud writes it; refuses what the template cannot hold. used collects the parameters named; depth counts the
    lists and objects around v."""
    if isinstance(v, (list, dict)) and depth >= MAX_PAYLOAD_DEPTH:
        raise acao_error(where, f"listas e objetos aninhados em mais de {MAX_PAYLOAD_DEPTH} níveis (a nuvem não lê o "
                                "manifesto)")
    if isinstance(v, str):
        check_text(v, where)
        m = PLACEHOLDER.fullmatch(v)
        if m is None:
            if re.fullmatch(r"\{\{[^{}]*\}\}", v):
                raise acao_error(where, f"marcador desconhecido {v[:80]!r}: só {{{{nonce}}}} e {{{{p:<nome>}}}}")
            if "{{" in v or "}}" in v:
                raise acao_error(where, "{{nonce}} e {{p:<nome>}} valem só como o valor inteiro do campo, nunca "
                                        f"dentro de um texto (concatenação): {v[:80]!r}")
            return len(json.dumps(v, ensure_ascii=False).encode("utf-8"))
        if m.group(1) == "nonce":
            return NONCE_LEN + 2  # "0123456789abcdef"
        name = m.group(2)
        if name not in params:
            raise acao_error(where, f"{{{{p:{name}}}}} não está em params")
        used.add(name)
        p = params[name]
        if p["tipo"] == "texto":  # each character as \u00XX at most (a control character), and the quotes
            return 6 * p.get("max_len", MAX_TEXTO) + 2
        if p["tipo"] == "inteiro":
            return max(len(str(p.get("min", INT64[0]))), len(str(p.get("max", INT64[1]))))
        return len("false")
    if isinstance(v, bool) or v is None:
        return len(json.dumps(v))
    if is_int(v):
        if not ACAO_INT[0] <= v <= ACAO_INT[1]:
            raise acao_error(where, f"inteiro fora de {ACAO_INT[0]} a {ACAO_INT[1]}")
        return len(str(v))
    if isinstance(v, float):  # 1e16 is "1e+16" here and "1e16" in the cloud: the manifest would not be canonical there
        raise acao_error(where, "número com casa decimal ou expoente; use inteiro ou texto")
    if isinstance(v, list):
        return 2 + max(len(v) - 1, 0) + sum(payload_worst(x, params, used, f"{where}[{i}]", depth + 1)
                                                for i, x in enumerate(v))
    if isinstance(v, dict):
        n = 2 + max(len(v) - 1, 0)
        for k, x in v.items():
            check_text(k, f"{where}.{k}")
            if "{{" in k or "}}" in k:
                raise acao_error(f"{where}.{k}", "{{...}} só no valor de um campo, nunca no nome")
            n += len(json.dumps(k, ensure_ascii=False).encode("utf-8")) + 1 + payload_worst(x, params, used,
                                                                                             f"{where}.{k}", depth + 1)
        return n
    raise acao_error(where, f"valor JSON inesperado: {type(v).__name__}")


def check_param(name, p, where):
    if not isinstance(name, str) or not PARAM_NAME.fullmatch(name):
        raise acao_error(where, "nome de parâmetro fora de [a-z0-9_-]{1,32}")
    if not isinstance(p, dict):
        raise acao_error(where, "o parâmetro é um objeto {\"tipo\": ...}")
    tipo = p.get("tipo")
    if tipo not in TIPOS:
        raise acao_error(f"{where}.tipo", f"tipo {tipo!r} fora de {', '.join(TIPOS)}")
    extra = sorted(set(p) - PARAM_KEYS[tipo])
    if extra:
        raise acao_error(f"{where}.{extra[0]}", f"campo que o tipo {tipo} não tem (tem: "
                                                f"{', '.join(sorted(PARAM_KEYS[tipo]))})")
    if tipo == "texto" and "max_len" in p:
        if not is_int(p["max_len"]) or not 1 <= p["max_len"] <= MAX_TEXTO:
            raise acao_error(f"{where}.max_len", f"um inteiro de 1 a {MAX_TEXTO}")
    if tipo == "inteiro":
        for k in ("min", "max"):
            if k in p and (not is_int(p[k]) or not INT64[0] <= p[k] <= INT64[1]):
                raise acao_error(f"{where}.{k}", f"um inteiro de {INT64[0]} a {INT64[1]}")
        if p.get("min", INT64[0]) > p.get("max", INT64[1]):
            raise acao_error(f"{where}.min", "min acima de max")


def check_acoes(acoes, src=ACOES_FILE):
    """The list `acoes` by the rules of C1, or PackError naming the action and the field (C4): src[i] ("nome").campo."""
    if not isinstance(acoes, list):
        raise acao_error(src, "a lista de ações é uma lista JSON [ {...}, ... ]")
    if len(acoes) > MAX_ACOES:
        raise acao_error(src, f"{len(acoes)} ações (até {MAX_ACOES})")
    seen = set()
    for i, a in enumerate(acoes):
        where = f"{src}[{i}]"
        if not isinstance(a, dict):
            raise acao_error(where, "a ação é um objeto {\"nome\": ...}")
        nome = a.get("nome")
        if isinstance(nome, str) and ACAO_NAME.fullmatch(nome):
            where = f"{src}[{i}] (\"{nome}\")"
        else:
            raise acao_error(f"{where}.nome", "nome fora de [a-z0-9-]{1,32}")
        if nome in seen:
            raise acao_error(f"{where}.nome", "nome repetido: cada ação tem o seu")
        seen.add(nome)
        extra = sorted(set(a) - ACAO_KEYS)
        if extra:
            raise acao_error(f"{where}.{extra[0]}", f"campo desconhecido (os da ação: {', '.join(sorted(ACAO_KEYS))})")
        missing = sorted({"descricao", "papel_minimo", "payload"} - set(a))
        if missing:
            raise acao_error(f"{where}.{missing[0]}", "campo obrigatório ausente")
        d = a["descricao"]
        if not isinstance(d, str) or not 1 <= len(d) <= MAX_DESCRICAO:
            raise acao_error(f"{where}.descricao", f"um texto de 1 a {MAX_DESCRICAO} caracteres")
        check_text(d, f"{where}.descricao")
        if any(ord(ch) < 0x20 or ord(ch) == 0x7F for ch in d):
            raise acao_error(f"{where}.descricao", "caractere de controle")
        if a["papel_minimo"] not in PAPEIS:
            raise acao_error(f"{where}.papel_minimo", f"{a['papel_minimo']!r} fora de {', '.join(PAPEIS)}")
        params = a.get("params", {})
        if not isinstance(params, dict):
            raise acao_error(f"{where}.params", "um objeto {\"<nome>\": {\"tipo\": ...}}")
        for name, p in params.items():
            check_param(name, p, f"{where}.params.{name}")
        used = set()
        worst = payload_worst(a["payload"], params, used, f"{where}.payload")
        unused = sorted(set(params) - used)
        if unused:
            raise acao_error(f"{where}.params.{unused[0]}", "parâmetro que o payload não usa ({{p:" + unused[0] +
                             "}})")
        if worst > MAX_ACAO_PAYLOAD:
            raise acao_error(f"{where}.payload", f"{worst} B no pior caso dos parâmetros (até {MAX_ACAO_PAYLOAD} B, "
                                                 "o limite de toda mensagem)")
    return acoes


def read_acoes(path):
    """The actions of acoes.json, checked (check_acoes); PackError with the line and column when it is not JSON."""
    try:
        with open(path, "rb") as f:
            raw = f.read(1024 * 1024 + 1)
    except OSError as e:
        raise PackError(f"não consegui ler {path}: {e.strerror or e}")
    if len(raw) > 1024 * 1024:
        raise PackError(f"{path}: acima de 1 MiB")
    try:
        acoes = json.loads(raw.decode("utf-8-sig"), object_pairs_hook=no_duplicates)
    except UnicodeDecodeError:
        raise PackError(f"{path}: não é UTF-8")
    except json.JSONDecodeError as e:
        raise PackError(f"{path}: linha {e.lineno}, coluna {e.colno}: JSON inválido ({e.msg})")
    except ValueError as e:
        raise PackError(f"{path}: {e}")
    except RecursionError:  # nested deeper than Python reads; the cloud reads far less (MAX_PAYLOAD_DEPTH)
        raise PackError(f"{path}: listas e objetos aninhados fundo demais")
    return check_acoes(acoes, os.path.basename(path))


# The simple database's tables of the product (P82; spec §13k.3): since the P84 they are declared in the product, not
# in the manifest; since the P85 each one is {"table", "fields", "device": {"device": [...], "account"?: [...]},
# "guest"?: {"device"?: [...], "account"?: [...]}}, the board in its own records (device.device) always declared.
# `devui tables push` (tools/devui.py) checks the file here before it leaves the machine, by the rules of the cloud's
# TabelasDoManifesto, which checks again. The packer only refuses a tabelas.json beside web/ (T24.6).
TABELAS_FILE = "tabelas.json"
TABELAS_NO_PRODUTO = ("as tabelas do banco são do produto desde a P84, não do firmware: declare-as na aba "
                      "\"Banco de dados\" da página do produto, ou com `devui tables push {path} --project-key pk_...`; "
                      "o pack não as põe mais no manifesto (tire o arquivo de perto da pasta web/)")
MAX_TABELAS = 64
MAX_CAMPOS = 32
NOME_TABELA = re.compile(r"[a-z][a-z0-9_]{0,31}")
TABELA_TIPOS = ("text", "number", "boolean", "date")
PERMISSOES = ("read", "insert", "update", "delete")
RESERVADOS = ("id", "ts", "device", "account")
DEVICE_FORMA = ('"device" agora é um objeto: {"device": [...], "account": [...]}; a placa nos próprios registros é '
                'obrigatória (pode ser [])')


def check_tabelas(tabelas, src=TABELAS_FILE):
    """The list `tabelas` by the rules of the cloud, or PackError naming the table and the field: src[i].campo."""
    def bad(where, why):
        return PackError(f"{src}{where}: {why}")

    if not isinstance(tabelas, list) or len(tabelas) > MAX_TABELAS:
        raise bad("", f"uma lista de até {MAX_TABELAS} tabelas")
    nomes = set()
    for i, t in enumerate(tabelas):
        w = f"[{i}]"
        if not isinstance(t, dict):
            raise bad(w, "um objeto")
        for k in t:
            if k not in ("table", "fields", "device", "guest"):
                raise bad(f"{w}.{k}", "campo desconhecido")
        nome = t.get("table")
        if not isinstance(nome, str) or not NOME_TABELA.fullmatch(nome):
            raise bad(f"{w}.table", "fora de [a-z][a-z0-9_]{0,31}")
        if nome in nomes:
            raise bad(f"{w} ({nome})", "nome repetido")
        nomes.add(nome)
        campos = t.get("fields")
        if not isinstance(campos, dict) or not 1 <= len(campos) <= MAX_CAMPOS:
            raise bad(f"{w}.fields", f"de 1 a {MAX_CAMPOS} campos")
        for c, tipo in campos.items():
            if not NOME_TABELA.fullmatch(c) or c in RESERVADOS:
                raise bad(f"{w}.fields.{c}", "nome inválido ou reservado")
            if tipo not in TABELA_TIPOS:
                raise bad(f"{w}.fields.{c}", "tipo desconhecido (text, number, boolean ou date)")

        def lista(v, where):
            if not isinstance(v, list) or any(x not in PERMISSOES for x in v):
                raise bad(where, "uma lista de read, insert, update e delete")

        def escopos(quem):
            v = t[quem]
            for k, acoes in v.items():
                if k not in ("device", "account"):
                    raise bad(f"{w}.{quem}.{k}", "campo desconhecido")
                lista(acoes, f"{w}.{quem}.{k}")

        # P85: the board in its own records (device.device) is declared in every table, [] included; the list of
        # before ("device": [...], the board in the account's records) is refused showing the new form.
        if not isinstance(t.get("device"), dict):
            raise bad(f"{w}.device", DEVICE_FORMA)
        if "device" not in t["device"]:
            raise bad(f"{w}.device.device", "obrigatório: a placa nos próprios registros (pode ser [])")
        escopos("device")
        if "guest" in t:
            if not isinstance(t["guest"], dict):
                raise bad(f"{w}.guest", "um objeto")
            escopos("guest")
    return tabelas


def read_tabelas(path):
    """The tables of tabelas.json, checked (check_tabelas); PackError with the line and column when it is not JSON."""
    try:
        with open(path, "rb") as f:
            raw = f.read(256 * 1024 + 1)
    except OSError as e:
        raise PackError(f"não consegui ler {path}: {e.strerror or e}")
    if len(raw) > 256 * 1024:
        raise PackError(f"{path}: acima de 256 KiB")
    try:
        tabelas = json.loads(raw.decode("utf-8-sig"), object_pairs_hook=no_duplicates)
    except UnicodeDecodeError:
        raise PackError(f"{path}: não é UTF-8")
    except json.JSONDecodeError as e:
        raise PackError(f"{path}: linha {e.lineno}, coluna {e.colno}: JSON inválido ({e.msg})")
    except ValueError as e:
        raise PackError(f"{path}: {e}")
    return check_tabelas(tabelas, os.path.basename(path))


def refuse_tabelas(web):
    """A tabelas.json beside the web folder: PackError pointing to the product (P84, T24.6); nothing when there is none."""
    path = os.path.join(os.path.dirname(os.path.abspath(web)), TABELAS_FILE)
    if os.path.exists(path):
        raise PackError(f"{path}: " + TABELAS_NO_PRODUTO.format(path=TABELAS_FILE))


def default_acoes(web):
    """acoes.json beside the web folder (examples/x/main/acoes.json for main/web/, the sketch's folder in Arduino),
    or None when there is none."""
    path = os.path.join(os.path.dirname(os.path.abspath(web)), ACOES_FILE)
    return path if os.path.isfile(path) else None


def check_devices(devices, src="--devices"):
    """The aliases of an app of several devices: a JSON object {"alias": "pk_..."} with 1 to APP_ALIASES_MAX aliases, each
    of 1 to APP_ALIAS_MAX lowercase letters, digits, - and _, starting with a letter (the cloud's AppRules.AliasOk), and
    the project_key of its product, a non-empty ASCII text. Returns the dict; a refusal names the alias."""
    if not isinstance(devices, dict):
        raise PackError(f"{src}: um objeto JSON de apelidos, {{\"apelido\": \"pk_...\"}}")
    if not 1 <= len(devices) <= APP_ALIASES_MAX:
        raise PackError(f"{src}: de 1 a {APP_ALIASES_MAX} apelidos (há {len(devices)})")
    for alias, pk in devices.items():
        if not (1 <= len(alias) <= APP_ALIAS_MAX and "a" <= alias[0] <= "z"
                and all("a" <= c <= "z" or "0" <= c <= "9" or c in "-_" for c in alias)):
            raise PackError(f"{src}: apelido {alias!r}: de 1 a {APP_ALIAS_MAX} caracteres, minúsculas, dígitos, - e _, "
                            "começando por letra")
        if not isinstance(pk, str) or not pk.strip() or not pk.isascii() or pk != pk.strip():
            raise PackError(f"{src}: apelido {alias!r}: o project_key do produto dele, um texto ASCII sem espaços nas "
                            "pontas")
    return devices


def read_devices(path):
    """--devices: the JSON file with the aliases (check_devices); a duplicated alias is refused, not taken last."""
    try:
        with open(path, encoding="utf-8") as f:
            devices = json.load(f, object_pairs_hook=no_duplicates)
    except OSError as e:
        raise PackError(f"--devices {path}: {e.strerror or e}") from None
    except ValueError as e:
        raise PackError(f"--devices {path}: não é JSON válido ({e})") from None
    return check_devices(devices, f"--devices {path}")


# the firmware a publication asks for (thingface-server-cs VersoesDaInterface.ExigenciaValida, FirmwareVersions.Compare):
# [v]N.N[.N[.N]], with a pre-release or not, up to 32 bytes
FIRMWARE_MIN = re.compile(r"[vV]?[0-9]+(\.[0-9]+){1,3}(-[0-9A-Za-z-]+(\.[0-9A-Za-z-]+)*)?")


def check_min_firmware(text, where="--min-firmware"):
    if len(text) > 32 or not FIRMWARE_MIN.fullmatch(text):
        raise PackError(f"{where}: uma versão como 1.4.0, de até 32 caracteres (recebi {text[:40]!r})")
    return text


def manifest(container, product, version, files, security_version=None, acoes=None, devices=None, min_firmware=None,
             requires=None):
    m = {
        "container_sha256": hashlib.sha256(container).hexdigest(),
        "deflate": deflate_name(),
        "files": files,
        "format": "DVU1",
        "product": product,
        "protocol": "1",
        "version": version,
    }
    if security_version is not None:  # F3 T4.4: only when asked, so the manifest of before stays byte for byte
        if not 0 <= security_version <= SECURITY_VERSION_MAX:
            raise PackError(f"--security-version: um inteiro de 0 a {SECURITY_VERSION_MAX}")
        m["security_version"] = security_version
    if acoes:  # B18 etapa 3: only when there are actions, so the manifest of before stays byte for byte
        m["acoes"] = check_acoes(acoes)
    if devices is not None:  # an app of several devices (B10): only for it, so a product's manifest stays as it was
        m["devices"] = dict(check_devices(devices))
    if min_firmware is not None:  # only when asked, so the manifest of before stays byte for byte
        m["min_firmware"] = check_min_firmware(min_firmware)
    if requires:  # a version of a Produto de Aplicação: the lowest firmware of each alias
        for alias, least in requires.items():
            if alias not in (devices or {}):
                raise PackError(f"--requires: o apelido {alias!r} não está entre os dispositivos da versão")
            check_min_firmware(least, f"--requires {alias}")
        m["requires"] = dict(requires)
    out = json.dumps(m, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii")
    # the SDK finds the container's hash by this text and refuses a manifest where it appears twice
    # (devui_manifest_names): a payload with a field "container_sha256" would stop the firmware at boot
    if out.count(b'"container_sha256":"') != 1:
        raise PackError("uma ação usa o campo \"container_sha256\" no payload: o firmware recusaria o manifesto")
    if len(out) > MAX_MANIFEST:
        raise PackError(f"manifesto de {len(out)} B com as ações; a nuvem aceita até {MAX_MANIFEST} B (C5): "
                        "encurte descrições e payloads, ou use menos ações")
    if devices is not None and len(out) > APP_MANIFEST_MAX:
        raise PackError(f"manifesto de {len(out)} B; o de uma aplicação vai até {APP_MANIFEST_MAX} B na nuvem")
    return out


def c_array(name, data):
    lines = []
    for i in range(0, len(data), 16):
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
    body = "\n".join(lines) if lines else "    0x00,"
    return f"const unsigned char {name}[] = {{\n{body}\n}};\nconst unsigned long {name}_size = {len(data)}u;\n"


def sign(key_path, container, man):
    """The 72 bytes of the bundle's signature with the key in key_path (spec §13c.3), checked here before anything is
    written; PackError when the key does not read (its text never goes in the message). devui_sign (the Ed25519 of the
    CLI, beside this file) is imported only here: a copy of the packer alone still packs."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import devui_sign
    try:
        with open(key_path, encoding="ascii") as f:
            text = f.read(4096)
    except (OSError, UnicodeDecodeError) as e:
        raise PackError(f"não consegui ler a chave de assinatura de {key_path}: {e.__class__.__name__}")
    try:
        seed = devui_sign.read_private(text)
    except devui_sign.SignKeyError as e:
        raise PackError(f"{key_path}: {e}")
    sig = devui_sign.bundle_signature(seed, container, man)
    msg = devui_sign.message(hashlib.sha256(container).digest(), hashlib.sha256(man).digest())
    if not devui_sign.verify(devui_sign.public_key(seed), msg, sig[8:]):  # a broken arithmetic never reaches a firmware
        raise PackError("a assinatura feita aqui não confere: nada foi gravado")
    return sig


def arduino_header(container, man, sig=None):
    """devui_bundle.h for an Arduino sketch (F2 T11.2): the container and manifest of the ESP-IDF path, byte for byte,
    as C++17 inline variables (one definition in the program, however many .cpp include it) and DEVUI_BUNDLE for
    DevUI.begin. The manifest goes as text (a string literal, its NUL left out of the size), so the hash a person reads
    in the file is the manifest's container_sha256, the one the SDK compares at boot with the SHA-256 it computes of the
    container: a hash edited by hand stops DevUI.begin (devui_manifest_names, F2 T11.2). On the ESP8266 both go to the
    flash (PROGMEM, by DEVUI_IN_FLASH): a const lives in its DRAM otherwise, and the SDK reads them there through
    DEVUI_CONST_READ (core/include/devui/devui_config.h); elsewhere the macro is empty. With sig (--sign-key, F3 T4.2),
    the 72 bytes go too, as devui_bundle_sig_data, the fifth member of DEVUI_BUNDLE; without it, nullptr."""
    def array(name, data):
        lines = [", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + "," for i in range(0, len(data), 16)]
        return (f"inline constexpr unsigned char {name}[] DEVUI_IN_FLASH = {{\n    "
                + "\n    ".join(lines or ["0x00,"]) + "\n};\n")
    def text(name, data):  # canonical JSON in ASCII (manifest()): only " and \ need escaping in C
        s = data.decode("ascii").replace("\\", "\\\\").replace('"', '\\"')
        return f'inline constexpr unsigned char {name}[] DEVUI_IN_FLASH =\n    "{s}";\n'
    return ("/* Generated by devui pack (tools/devui_pack.py) from web/: the DVU1 container and its manifest (spec\n"
            f" * section 13a), {len(container)} B. Do not edit: pack the folder again. The manifest's container_sha256\n"
            " * is the container's SHA-256, and DevUI.begin refuses the two when it is not (a hash edited by hand).\n"
            " * C++17 inline arrays: one copy in the flash for the whole program, however many .cpp include this file. */\n"
            "#ifndef DEVUI_BUNDLE_H\n#define DEVUI_BUNDLE_H\n#include <DevUI.h>\n"
            "static_assert(__cplusplus >= 201703L, \"devui_bundle.h needs C++17 (inline variables)\");\n"
            "#if defined(ARDUINO_ARCH_ESP8266)\n"
            "#define DEVUI_IN_FLASH PROGMEM /* the ESP8266: in the flash, where the SDK reads it */\n"
            "#else\n#define DEVUI_IN_FLASH\n#endif\n"
            + array("devui_bundle_data", container) + text("devui_manifest_data", man)
            + (array("devui_bundle_sig_data", sig) if sig is not None else "")
            + "#define DEVUI_BUNDLE (DevUIBundle{devui_bundle_data, sizeof devui_bundle_data, devui_manifest_data, "
              "sizeof devui_manifest_data - 1, "
            + ("devui_bundle_sig_data" if sig is not None else "nullptr") + "})\n#endif\n")


def read_arduino_header(text):
    """(container, manifest) back from a devui_bundle.h: what the firmware embeds (tests, and the cloud's control)."""
    m = re.search(r"\bdevui_bundle_data\[\](?: DEVUI_IN_FLASH)? = \{([^}]*)\};", text)
    s = re.search(r'\bdevui_manifest_data\[\](?: DEVUI_IN_FLASH)? =\s*"((?:[^"\\]|\\.)*)";', text)
    if not m or not s:
        raise PackError("devui_bundle.h sem o vetor devui_bundle_data ou o texto devui_manifest_data")
    man = re.sub(r"\\(.)", r"\1", s.group(1)).encode("ascii")
    return bytes(int(x, 16) for x in m.group(1).replace(",", " ").split()), man


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("web")
    ap.add_argument("out", nargs="?")
    ap.add_argument("--product", default="devui-app")
    ap.add_argument("--version", default="0.0.0")
    ap.add_argument("--c-source")
    ap.add_argument("--arduino", help="devui_bundle.h of an Arduino sketch (default, with no output named: beside web/)")
    ap.add_argument("--target", type=idf_target,
                    help="IDF_TARGET, for the size warning (without it, the smallest room where the example fits)")
    ap.add_argument("--sign-key", help="a chave privada Ed25519 do fabricante (devui keygen): assina o bundle, e a "
                                       "assinatura vai no firmware (F3 T4.2)")
    ap.add_argument("--security-version", type=security_version,
                    help="a versão de segurança no manifesto (F3 T4.4): a nuvem recusa a publicação assinada abaixo da "
                         "maior que o produto já aceitou")
    ap.add_argument("--acoes", help="as ações com nome do manifesto (B18), um JSON; sem ele, o acoes.json ao lado da "
                                    "pasta web/, se houver")
    ap.add_argument("--devices", help="uma aplicação de várias placas (B10): o JSON {\"apelido\": \"pk_...\"} com o "
                                      "project_key do produto de cada apelido, que vai no manifesto em \"devices\"")
    ap.add_argument("--tabelas", help=argparse.SUPPRESS)  # gone in the P84 (T24.6): only to say where the tables went
    ap.add_argument("--skip-ceilings", action="store_true", help=argparse.SUPPRESS)  # test only (T2.15)
    a = ap.parse_args(argv)
    try:
        acoes_path = a.acoes or default_acoes(a.web)
        acoes = read_acoes(acoes_path) if acoes_path else None
        devices = read_devices(a.devices) if a.devices else None
        if a.tabelas is not None:
            raise PackError("--tabelas: " + TABELAS_NO_PRODUTO.format(path=a.tabelas))
        refuse_tabelas(a.web)
        container, files = pack(a.web, check_ceilings=not a.skip_ceilings)
        man = manifest(container, a.product, a.version, len(files), a.security_version, acoes, devices)
        sig = sign(a.sign_key, container, man) if a.sign_key else None
    except PackError as e:
        print(f"devui pack: {e}", file=sys.stderr)
        return 2
    if a.out is None and a.c_source is None and a.arduino is None:  # `devui pack web/` in a sketch (scope §6.3)
        a.arduino = os.path.join(os.path.dirname(os.path.abspath(a.web)), "devui_bundle.h")
    if a.out is not None:
        os.makedirs(a.out, exist_ok=True)
        with open(os.path.join(a.out, "bundle.dvu"), "wb") as f:
            f.write(container)
        with open(os.path.join(a.out, "bundle.manifest.json"), "wb") as f:
            f.write(man)
        sig_path = os.path.join(a.out, "bundle.sig")
        if sig is not None:
            with open(sig_path, "wb") as f:
                f.write(sig)
        elif os.path.exists(sig_path):
            os.remove(sig_path)  # the signature of an earlier pack is of other bytes
    if a.arduino:
        with open(a.arduino, "w", encoding="ascii", newline="\n") as f:
            f.write(arduino_header(container, man, sig))
        print(f"devui pack: {a.arduino}")
    if a.c_source:
        with open(a.c_source, "w", encoding="ascii", newline="\n") as f:
            f.write("/* Generated by devui_pack.py: the DVU1 container and its manifest (spec section 13a). Do not edit. */\n")
            f.write(c_array("devui_bundle", container))
            f.write(c_array("devui_manifest", man))
            if sig is not None:  # F3 T4.2: the port takes it with the two above (devui_esp.c, weak)
                f.write(c_array("devui_bundle_sig", sig))
    raw_total = sum(r for _, r, _ in files)
    print(f"devui pack: {len(files)} arquivos, {raw_total} B -> {len(container)} B no contêiner, "
          f"sha256 {hashlib.sha256(container).hexdigest()[:16]}...")
    if acoes:
        print(f"devui pack: {len(acoes)} {'ação' if len(acoes) == 1 else 'ações'} com nome de {acoes_path} no manifesto")
    if devices:
        print(f"devui pack: {len(devices)} {'apelido' if len(devices) == 1 else 'apelidos'} da aplicação no manifesto "
              f"({', '.join(devices)})")
    if sig is not None:
        print(f"devui pack: assinado pela chave {sig[:8].hex()}")
    for w in warnings(len(container), a.target):
        print(f"devui pack: aviso: {w}", file=sys.stderr)
    if a.skip_ceilings:
        print("devui pack: aviso: tetos da nuvem não conferidos (--skip-ceilings, só para teste); a nuvem pode recusar "
              "este bundle", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())

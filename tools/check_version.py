#!/usr/bin/env python3
"""The SDK's version in every place it is written, and the changelog by version (P86 of 11/11/2026).

    python tools/check_version.py            exit 0 when everything agrees; 1 with each problem, file and line

The source is core/include/devui/devui_version.h. tools/bump_version.py raises the number and writes every place of
PLACES; this check fails when:
- a copy of the number (PLACES) differs from devui_version.h, or is not found exactly once;
- MAJOR is above MAX_MAJOR (0: below 1.0.0 until the launch);
- the changelog, pt (docs/changelog.md) or en (docs/en/changelog.md), is out of its structure: "Ainda sem versão" /
  "Not versioned yet" first and only with entries, then one title per version, newest first, the newest being the
  current number ("## 0.2.0 (12/11/2026), protocolo 1.2" / "protocol 1.2"), and "Antes do 0.1.0" / "Before 0.1.0"
  last; the same version titles in both languages;
- an entry without a version stands on the number of a version already in the changelog: whoever delivers to the main
  what changes the board or the CLI raises the number in the same push (tools/bump_version.py). A delivery of
  documentation only does not raise it: its entries go under the subsection "### Documentação" / "### Documentation" of
  "Ainda sem versão" / "Not versioned yet", accepted on a published number, and go with the next version (decision of
  11/11).

There is no git tag (decision 5 of P86): the commit of a version is found by the history of devui_version.h or by the
changelog's title."""

import argparse
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VERSION_H = "core/include/devui/devui_version.h"
# below 1.0.0 until the launch (P86, decision 2); `tools/bump_version.py 1.0.0 --release-1.0` sets it to 1
MAX_MAJOR = 1
PARTS = ("MAJOR", "MINOR", "PATCH")
NL = chr(10)
BS = chr(92)

# The copies of the number: (path, regex whose group 1 is the number, which part of it: None for "X.Y.Z"). Each regex
# must match exactly once (re.M). The list of the survey of 11/11 (hub, docs/propostas/2026-11-11-t32-1-levantamento.md).
PLACES = [
    ("ports/esp-idf/devui/idf_component.yml", r'^version: "([^"\n]*)"$', None),
    ("examples/hello/main/idf_component.yml", r'^  thingface/devui:\n    version: "([^"\n]*)"$', None),
    ("arduino/library.properties", r"^version=(.*)$", None),
    ("arduino/library.json", r'^  "version": "([^"\n]*)",$', None),
    ("adapters/espui/library.properties", r"^version=(.*)$", None),
    ("adapters/espui/library.json", r'^  "version": "([^"\n]*)",$', None),
    ("tools/devui.py", r'^VERSION = "([^"\n]*)"$', None),
    ("bindings/rust/devui/Cargo.toml", r'^\[package\]\nname = "devui"\nversion = "([^"\n]*)"$', None),
    ("bindings/rust/gen/Cargo.toml", r'^\[package\]\nname = "devui-bindgen"\nversion = "([^"\n]*)"$', None),
    ("bindings/rust/gen/Cargo.lock", r'^name = "devui-bindgen"\nversion = "([^"\n]*)"$', None),
    ("examples/rust/Cargo.lock", r'^name = "devui"\nversion = "([^"\n]*)"$', None),
    # the schema's house in Rust, on ESP-IDF
    ("examples/casa-rust/Cargo.lock", r'^name = "devui"\nversion = "([^"\n]*)"$', None),
    ("bindings/rust/devui/src/sys.rs", r"^// devui-binding-mark: sdk=(\S+) headers=[0-9a-f]{64}$", None),
    ("bindings/rust/devui/src/sys.rs", r'^pub const DEVUI_BINDING_SDK_VERSION: &str = "([^"\n]*)";$', None),
    ("bindings/rust/devui/src/sys.rs", r"^pub const DEVUI_VERSION_MAJOR: u32 = (\d+);$", 0),
    ("bindings/rust/devui/src/sys.rs", r"^pub const DEVUI_VERSION_MINOR: u32 = (\d+);$", 1),
    ("bindings/rust/devui/src/sys.rs", r"^pub const DEVUI_VERSION_PATCH: u32 = (\d+);$", 2),
    # the crate of the OTA beside the binding (1.6.0), and its own generated sys.rs
    ("bindings/rust/devui-ota/Cargo.toml", r'^\[package\]\nname = "devui-ota"\nversion = "([^"\n]*)"$', None),
    ("examples/rust/Cargo.lock", r'^name = "devui-ota"\nversion = "([^"\n]*)"$', None),
    ("bindings/rust/devui-ota/src/sys.rs", r"^// devui-binding-mark: sdk=(\S+) headers=[0-9a-f]{64}$", None),
    ("bindings/rust/devui-ota/src/sys.rs", r'^pub const DEVUI_BINDING_SDK_VERSION: &str = "([^"\n]*)";$', None),
    # the crate of the files beside the binding (1.14.0), and its own generated sys.rs
    ("bindings/rust/devui-file/Cargo.toml", r'^\[package\]\nname = "devui-file"\nversion = "([^"\n]*)"$', None),
    ("examples/rust/Cargo.lock", r'^name = "devui-file"\nversion = "([^"\n]*)"$', None),
    ("bindings/rust/devui-file/src/sys.rs", r"^// devui-binding-mark: sdk=(\S+) headers=[0-9a-f]{64}$", None),
    ("bindings/rust/devui-file/src/sys.rs", r'^pub const DEVUI_BINDING_SDK_VERSION: &str = "([^"\n]*)";$', None),
    # the crate of the SDK on a computer (1.29.0): its own manifest, lock and generated sys.rs
    ("bindings/rust/devui-pc/Cargo.toml", r'^\[package\]\nname = "devui-pc"\nversion = "([^"\n]*)"$', None),
    ("bindings/rust/devui-pc/Cargo.lock", r'^name = "devui-pc"\nversion = "([^"\n]*)"$', None),
    # the same house on a computer, a program that takes that crate by its path
    ("bindings/rust/casa/Cargo.lock", r'^name = "devui-pc"\nversion = "([^"\n]*)"$', None),
    ("bindings/rust/devui-pc/src/sys.rs", r"^// devui-binding-mark: sdk=(\S+) headers=[0-9a-f]{64}$", None),
    ("bindings/rust/devui-pc/src/sys.rs", r'^pub const DEVUI_BINDING_SDK_VERSION: &str = "([^"\n]*)";$', None),
    ("bindings/rust/devui-pc/src/sys.rs", r"^pub const DEVUI_VERSION_MAJOR: u32 = (\d+);$", 0),
    ("bindings/rust/devui-pc/src/sys.rs", r"^pub const DEVUI_VERSION_MINOR: u32 = (\d+);$", 1),
    ("bindings/rust/devui-pc/src/sys.rs", r"^pub const DEVUI_VERSION_PATCH: u32 = (\d+);$", 2),
    # the library.properties of the T7.14 measurement, written by the script ("...\nversion=0.0.0\n...")
    ("examples/arduino-t714/build.py", r"name=devui_t714" + re.escape(BS) + r"nversion=([0-9A-Za-z.+-]*)"
     + re.escape(BS) + "n", None),
]

# The Rust binding's mark (bindings/rust/mark.rs): the SHA-256 of each header's name, a NUL, its bytes without CR and a
# NUL, in this order. tools/bump_version.py recomputes it; the build script of the devui crate checks it.
MARK_HEADERS = ("ports/esp-idf/devui/include/devui.h", VERSION_H)
SYS_RS = "bindings/rust/devui/src/sys.rs"
# the devui-ota crate's (1.6.0): OTA_MARK_HEADERS of bindings/rust/mark.rs
OTA_MARK_HEADERS = ("ports/esp-idf/devui_ota/include/devui_ota.h", "core/include/devui/devui_ota_engine.h",
                    "core/include/devui/devui_fw.h", VERSION_H)
OTA_SYS_RS = "bindings/rust/devui-ota/src/sys.rs"
# every generated sys.rs, with the headers of its mark
# the devui-file crate's (1.14.0): FILE_MARK_HEADERS of bindings/rust/mark.rs
FILE_MARK_HEADERS = ("ports/esp-idf/devui_file/include/devui_file.h", VERSION_H)
FILE_SYS_RS = "bindings/rust/devui-file/src/sys.rs"
# the devui-pc crate's (1.29.0): PC_MARK_HEADERS of bindings/rust/mark.rs
PC_MARK_HEADERS = ("ports/pc/include/devui.h", "ports/esp-idf/devui_file/include/devui_file.h", VERSION_H)
PC_SYS_RS = "bindings/rust/devui-pc/src/sys.rs"
BINDINGS = ((SYS_RS, MARK_HEADERS), (OTA_SYS_RS, OTA_MARK_HEADERS), (FILE_SYS_RS, FILE_MARK_HEADERS),
            (PC_SYS_RS, PC_MARK_HEADERS))
MARK = re.compile(r"^// devui-binding-mark: sdk=(\S+) headers=([0-9a-f]{64})$", re.M)

# The changelog of each language: (file, the title of the entries without a version, the word before the protocol's
# version in a version's title, the title of the history before the first version)
CHANGELOGS = {
    "pt": ("docs/changelog.md", "Ainda sem versão", "protocolo", "Antes do 0.1.0"),
    "en": ("docs/en/changelog.md", "Not versioned yet", "protocol", "Before 0.1.0"),
}
# The subsection of "Ainda sem versão" with the entries of a delivery of documentation only, which does not raise the
# number (decision of 11/11): accepted on a published number, numbered with the next version
DOC_TITLE = {"pt": "Documentação", "en": "Documentation"}


def read(root, path):
    with open(os.path.join(root, path), encoding="utf-8", newline="") as f:
        return f.read()


def line_of(text, pos):
    return text.count(NL, 0, pos) + 1


def sdk_version(root):
    """(MAJOR, MINOR, PATCH) of devui_version.h; ValueError when a define is missing or twice."""
    text = read(root, VERSION_H)
    out = []
    for p in PARTS:
        found = re.findall(rf"^#define DEVUI_VERSION_{p} (\d+)$", text, re.M)
        if len(found) != 1:
            raise ValueError(f"{VERSION_H}: #define DEVUI_VERSION_{p} <n> aparece {len(found)} vezes (esperada 1)")
        out.append(int(found[0]))
    return tuple(out)


def text_of(v):
    return ".".join(str(x) for x in v)


def headers_fingerprint(root, headers=MARK_HEADERS):
    data = b""
    for name in headers:
        with open(os.path.join(root, name), "rb") as f:
            data += name.encode() + b"\0" + f.read().replace(b"\r", b"") + b"\0"
    return hashlib.sha256(data).hexdigest()


def place_problems(root, v):
    out = []
    for path, pattern, part in PLACES:
        try:
            text = read(root, path)
        except OSError as e:
            out.append(f"{path}: {e.strerror}")
            continue
        found = list(re.finditer(pattern, text, re.M))
        if len(found) != 1:
            out.append(f"{path}: o número do SDK ({pattern}) aparece {len(found)} vezes (esperada 1)")
            continue
        want = text_of(v) if part is None else str(v[part])
        if found[0].group(1) != want:
            out.append(f"{path}:{line_of(text, found[0].start(1))}: {found[0].group(1)} != {want} do {VERSION_H} "
                       f"(suba com tools/bump_version.py, que escreve todos os lugares)")
    return out


def headings(text):
    """[(level, title, line index)] of the Markdown headings outside fenced code."""
    out, fence = [], False
    for i, ln in enumerate(text.split(NL)):
        if re.match(r"^ {0,3}(```|~~~)", ln):
            fence = not fence
            continue
        m = None if fence else re.match(r"^(#{1,6}) (.*?)\s*$", ln)
        if m:
            out.append((len(m.group(1)), m.group(2), i))
    return out


def changelog(root, lang):
    """The second-level sections of a changelog: [(kind, data, title, line, body)], kind "unversioned", "version"
    (data = ((MAJOR, MINOR, PATCH), "DD/MM/AAAA", "X.Y")), "before" or "other"."""
    path, unversioned, word, before = CHANGELOGS[lang]
    text = read(root, path).replace("\r\n", NL)
    lines = text.split(NL)
    h2 = [(t, i) for lvl, t, i in headings(text) if lvl == 2]
    out = []
    for k, (t, i) in enumerate(h2):
        end = h2[k + 1][1] if k + 1 < len(h2) else len(lines)
        body = NL.join(lines[i + 1:end])
        m = re.fullmatch(rf"(\d+)\.(\d+)\.(\d+) \((\d\d/\d\d/\d{{4}})\), {word} (\d+\.\d+)", t)
        if t == unversioned:
            out.append(("unversioned", None, t, i + 1, body))
        elif m:
            out.append(("version", (tuple(int(x) for x in m.group(1, 2, 3)), m.group(4), m.group(5)), t, i + 1, body))
        elif t == before or t.startswith(before + " ("):
            out.append(("before", None, t, i + 1, body))
        else:
            out.append(("other", None, t, i + 1, body))
    return out


def has_entries(body):
    return any(re.match(r"^[-*] ", ln) for ln in body.split(NL))


def split_entries(body, lang):
    """(entries that change the board or the CLI, entries of documentation) of a section's body: an entry is of
    documentation when it is under "### Documentação" ("### Documentation" in en); any other one counts as a change."""
    code = doc = 0
    under = None
    for ln in body.split(NL):
        m = re.match(r"^### (.*?)\s*$", ln)
        if m:
            under = m.group(1)
        elif re.match(r"^[-*] ", ln):
            if under == DOC_TITLE[lang]:
                doc += 1
            else:
                code += 1
    return code, doc


def changelog_problems(root, v, before_bump=False):
    """The structure of the two changelogs against the number v. With before_bump, entries without a version on a
    published number are what tools/bump_version.py is about to number: not a problem."""
    out, titles = [], {}
    for lang, (path, unversioned, word, before) in CHANGELOGS.items():
        try:
            secs = changelog(root, lang)
        except OSError as e:
            out.append(f"{path}: {e.strerror}")
            continue
        kinds = [s[0] for s in secs]
        for kind, _d, t, ln, _b in secs:
            if kind == "other":
                out.append(f"{path}:{ln}: título \"## {t}\" fora da estrutura (\"## {unversioned}\", \"## X.Y.Z "
                           f"(DD/MM/AAAA), {word} X.Y\" ou \"## {before} ...\")")
        if kinds.count("unversioned") > 1 or ("unversioned" in kinds and kinds[0] != "unversioned"):
            out.append(f"{path}: \"## {unversioned}\" é um só, o primeiro título da página")
        if kinds.count("before") != 1 or kinds[-1] != "before":
            out.append(f"{path}: \"## {before}\" (o histórico de antes da primeira versão) é um só, o último título")
        versions = [s for s in secs if s[0] == "version"]
        for a, b in zip(versions, versions[1:]):
            if not a[1][0] > b[1][0]:
                out.append(f"{path}:{b[3]}: {text_of(b[1][0])} depois de {text_of(a[1][0])}: as versões vão da mais "
                           f"nova para a mais velha, sem repetir")
        for _k, (num, date, _p), _t, ln, _b in versions:
            d, mth, y = (int(x) for x in date.split("/"))
            if not (1 <= d <= 31 and 1 <= mth <= 12 and y >= 2026):
                out.append(f"{path}:{ln}: data {date} inválida")
            if num > v:
                out.append(f"{path}:{ln}: o título {text_of(num)} está acima do número do SDK ({text_of(v)}, "
                           f"{VERSION_H})")
        newest = versions[0][1][0] if versions else None
        if v != (0, 0, 0) and newest != v:
            out.append(f"{path}: falta o título da versão atual, \"## {text_of(v)} (DD/MM/AAAA), {word} X.Y\" "
                       f"(tools/bump_version.py o escreve a partir de \"## {unversioned}\")")
        for kind, _d, t, ln, body in secs:
            if kind != "unversioned":
                continue
            if not has_entries(body):
                out.append(f"{path}:{ln}: \"## {unversioned}\" sem entrada: tire o título")
            elif newest is not None and newest == v and not before_bump and split_entries(body, lang)[0]:
                out.append(f"{path}:{ln}: entrada sem versão com o número de uma versão já publicada ({text_of(v)}): "
                           f"a entrega que muda a placa ou a CLI sobe o número (tools/bump_version.py minor|patch); "
                           f"a só de documentação vai em \"### {DOC_TITLE[lang]}\"")
        titles[lang] = [(s[1][0], s[1][1], s[1][2]) for s in versions]
    if len(titles) == 2 and titles["pt"] != titles["en"]:
        out.append(f"{CHANGELOGS['pt'][0]} e {CHANGELOGS['en'][0]}: os títulos de versão diferem "
                   f"(pt {[text_of(t[0]) for t in titles['pt']]}, en {[text_of(t[0]) for t in titles['en']]})")
    return out


def problems(root=ROOT, before_bump=False):
    try:
        v = sdk_version(root)
    except (OSError, ValueError) as e:
        return [str(e)]
    out = []
    if v[0] > MAX_MAJOR:
        out.append(f"{VERSION_H}: {text_of(v)}: o SDK fica abaixo de {MAX_MAJOR + 1}.0.0 até o lançamento "
                   f"(o 1.0.0 é com tools/bump_version.py 1.0.0 --release-1.0)")
    out += place_problems(root, v)
    out += changelog_problems(root, v, before_bump)
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--root", default=ROOT, help=argparse.SUPPRESS)
    a = ap.parse_args(argv)
    try:
        sys.stdout.reconfigure(errors="backslashreplace")
    except (AttributeError, ValueError):
        pass
    bad = problems(os.path.abspath(a.root))
    if bad:
        print("check_version: o número do SDK reprovou:")
        print(NL.join(f"  {b}" for b in bad))
        return 1
    print(f"check_version: {text_of(sdk_version(os.path.abspath(a.root)))} nos {len(PLACES)} lugares de "
          f"{len({p for p, _r, _k in PLACES})} arquivos e no changelog pt e en")
    return 0


if __name__ == "__main__":
    sys.exit(main())

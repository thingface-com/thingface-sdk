#!/usr/bin/env python3
"""The ThingFace adapter for ESPUI as an Arduino library (F2 T16.2, scope §6.15, DP8: a component of its own in the
SDK, Apache-2.0 with ESPUI's MIT notice).

    python tools/pack_espui.py <out dir>
        writes <out dir>/ThingFaceESPUI and checks it

adapters/espui/ is the library as the repository keeps it; the package adds what is generated: src/espui_devui_bundle.h,
the DVU1 container and manifest of adapters/espui/web/ (the ESPUI 2.2.4 front with the adapter's two scripts) as the bundle
holds it (FRONT_REWRITES: ESPUI's socket named SOCKET_NAME in place of its path), written by tools/devui_pack.py as for
any sketch's devui_bundle.h, with the adapter's own names (espui_devui_bundle_data,
ESPUI_DEVUI_BUNDLE...), so a sketch may still have a devui_bundle.h of its own. The SDK's partition table goes into each
example's folder and into extras/, as in the ThingFace package (tools/pack_arduino.py).

The package:
    library.properties, library.json, README.md, LICENSE (Apache-2.0), NOTICE, third_party/espui/LICENSE (ESPUI's MIT)
    src/                    adapters/espui/src and the generated espui_devui_bundle.h
    examples/<ex>/          adapters/espui/examples, each with partitions.csv
    extras/partitions.csv   the SDK's table

Checks: library.properties has the fields of the Library Manager, the SDK's version and depends on ThingFace and
ArduinoJson; library.json has the same name and version and pins ArduinoJson to one version; every source of src/ is in
the package, each with its SPDX line (MIT for what derives from ESPUI, Apache-2.0 for the adapter's own); the NOTICE
names ESPUI 2.2.4 and its commit; third_party/espui/LICENSE is ESPUI 2.2.4's LICENSE, byte for byte (its SHA-256); no
file of the package nor of the bundle carries a GNU copyleft licence (tools/check_licenses.py); and the front as the
generated header holds it (what the device uploads) has the adapter's script before ESPUI's controls.js, no inline
event handler (the cloud's CSP refuses them), ESPUI's socket under SOCKET_NAME, the name the bridge takes, the
adapter's whole NOTICE as NOTICE.txt (DP51: the MIT notices of ESPUI and of what its front embeds travel with the
front, ~1.3 KB of flash), and no
absolute path out of /_devui/ in its HTML, CSS and JS (the cloud refuses the upload: thingface-server-cs Dvu1.cs,
AbsoluteRef; devui_pack.absolute_ref, its port, applied again here). Exit 0 when all hold; 1 with what failed; 2 on a usage error.

ESPUI's socket: controls.js opens new WebSocket("ws://"+host+":"+port+"/ws"). The cloud's rule is textual and refuses
that quoted "/ws" as any absolute path, and the page never opens a socket of its own anyway: the bundle names it
SOCKET_NAME ("ws://<host>:<port>devui-ws", no path at all), the name js/thingface-ws.js takes into the device's channel.
web/js/controls.js stays ESPUI's file; each rewrite must match exactly once where it is expected, or the pack fails.

--controle-sem-ponte (the control of T16.2 only, never a release): the same package with js/thingface-ws.js out of
the front, so nothing takes ESPUI's socket: the browser's WebSocket gets "ws://<host>:devui-ws", which is no URL
(SyntaxError in the console), and the front never connects. ESPUI's own URL ("/ws", unrewritten) would be refused
twice: by the cloud at the upload (an absolute path) and by the browser (ws:// in an https page, mixed content)."""

import gzip
import hashlib
import json
import os
import re
import shutil
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import check_licenses  # noqa: E402
import devui_pack  # noqa: E402
import pack_component  # noqa: E402

ADAPTER = os.path.join(ROOT, "adapters", "espui")
TABLE = os.path.join(ROOT, "ports", "esp-idf", "devui", "partitions.csv")
NAME = "ThingFaceESPUI"
HEADER = "espui_devui_bundle.h"
BRIDGE = "js/thingface-ws.js"
BRIDGE_TAG = "<script src=js/thingface-ws.js></script>"
# the adapter's NOTICE, whole, in the bundle (DP51): the front leaves the device with its notices
NOTICE_IN_BUNDLE = "NOTICE.txt"
FIELDS = ["name", "version", "author", "maintainer", "sentence", "paragraph", "category", "url", "architectures",
          "includes", "depends"]
ESPUI_COMMIT = "356d5b1ffe8dc889c129917070a2de4071771ef5"
# ESPUI's LICENSE at that commit (the MIT text and Lukas Bachschwell's copyright), byte for byte
ESPUI_LICENSE_SHA256 = "88cee113e1d34365bd384b28811f09ad4968f0d37cf0255845a55e4cf0a10889"
# ESPUI's socket in the bundle: a name, not a path (see the docstring); js/thingface-ws.js takes this one
SOCKET_NAME = "devui-ws"
# (file of web/, ESPUI's text, the bundle's): each found exactly once, or the pack fails
FRONT_REWRITES = [("js/controls.js", 'port+"/ws")', 'port+"' + SOCKET_NAME + '")'),
                  ("js/controls.js", 'location+"/ws")', 'location+"' + SOCKET_NAME + '")')]
# the generated names of devui_pack.arduino_header, and the adapter's, each to be found and replaced
RENAMES = [("DEVUI_BUNDLE_H", "ESPUI_DEVUI_BUNDLE_H"), ("devui_bundle_data", "espui_devui_bundle_data"),
           ("devui_manifest_data", "espui_devui_manifest_data"), ("DEVUI_BUNDLE ", "ESPUI_DEVUI_BUNDLE ")]


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)


def properties(path):
    out = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            if "=" in line and not line.lstrip().startswith("#"):
                k, v = line.rstrip("\n").split("=", 1)
                out[k.strip()] = v.strip()
    return out


def bundle_header(web, version, check_absolute=True):
    """The header text of the adapter's UI: devui_pack's devui_bundle.h with the adapter's names."""
    container, files = devui_pack.pack(web, check_absolute=check_absolute)
    man = devui_pack.manifest(container, "espui", version, len(files))
    text = devui_pack.arduino_header(container, man)
    for old, new in RENAMES:
        if old not in text:
            raise RuntimeError(f"devui_pack.arduino_header não tem mais {old!r}: o renome do adaptador falhou")
        text = text.replace(old, new)
    text = text.replace("Generated by devui pack (tools/devui_pack.py) from web/",
                        "Generated by tools/pack_espui.py (devui_pack.py) from adapters/espui/web/")
    if re.search(r"\bdevui_(bundle|manifest)_data\b|\bDEVUI_BUNDLE\b", text):
        raise RuntimeError("sobrou um nome de devui_bundle.h no cabeçalho do adaptador")
    return text, container


def pack(out, control=False, check_absolute=True):
    dest = os.path.join(out, NAME)
    if os.path.exists(dest):
        shutil.rmtree(dest)
    for name in ("library.properties", "library.json", "README.md", "LICENSE", "NOTICE"):
        copy(os.path.join(ADAPTER, name), os.path.join(dest, name))
    copy(os.path.join(ADAPTER, "third_party", "espui", "LICENSE"), os.path.join(dest, "third_party", "espui", "LICENSE"))
    copy(TABLE, os.path.join(dest, "extras", "partitions.csv"))
    for name in sorted(os.listdir(os.path.join(ADAPTER, "src"))):
        copy(os.path.join(ADAPTER, "src", name), os.path.join(dest, "src", name))
    with tempfile.TemporaryDirectory() as tmp:  # never under out: .pio/devui/lib takes each folder for a library
        web = os.path.join(tmp, "web")
        stage_front(os.path.join(ADAPTER, "web"), web, control)
        text, _ = bundle_header(web, pack_component.sdk_version(), check_absolute)
    with open(os.path.join(dest, "src", HEADER), "w", encoding="ascii", newline="\n") as f:
        f.write(text)
    ex_src = os.path.join(ADAPTER, "examples")
    for ex in sorted(os.listdir(ex_src)):
        shutil.copytree(os.path.join(ex_src, ex), os.path.join(dest, "examples", ex))
        copy(TABLE, os.path.join(dest, "examples", ex, "partitions.csv"))
    return dest


def stage_front(src, web, control=False, rewrites=None):
    """web/ as the bundle holds it, in the folder web: FRONT_REWRITES applied (each exactly once), the adapter's NOTICE
    as NOTICE_IN_BUNDLE and, for the control, the bridge out of the front."""
    shutil.copytree(src, web)
    shutil.copyfile(os.path.join(ADAPTER, "NOTICE"), os.path.join(web, NOTICE_IN_BUNDLE))
    for rel, old, new in FRONT_REWRITES if rewrites is None else rewrites:
        path = os.path.join(web, *rel.split("/"))
        with open(path, encoding="utf-8", newline="") as f:
            s = f.read()
        if s.count(old) != 1:
            raise RuntimeError(f"{rel}: {old!r} aparece {s.count(old)} vez(es), não 1: o front do ESPUI mudou")
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(s.replace(old, new))
    if control:  # the control: the front without the bridge
        os.remove(os.path.join(web, *BRIDGE.split("/")))
        index = os.path.join(web, "index.html")
        with open(index, encoding="utf-8", newline="") as f:
            s = f.read()
        if s.count(BRIDGE_TAG) != 1:
            raise RuntimeError(f"index.html sem exatamente um {BRIDGE_TAG}")
        with open(index, "w", encoding="utf-8", newline="") as f:
            f.write(s.replace(BRIDGE_TAG, ""))


def bundle_files(dest):
    """{path: raw bytes} of the bundle in the package's generated header: what the device uploads (spec 13a)."""
    with open(os.path.join(dest, "src", HEADER), encoding="ascii") as f:
        text = f.read()
    m = re.search(r"\bespui_devui_bundle_data\[\](?: DEVUI_IN_FLASH)? = \{([^}]*)\};", text)
    if not m:
        raise RuntimeError(f"src/{HEADER} sem o vetor espui_devui_bundle_data")
    c = bytes(int(x, 16) for x in m.group(1).replace(",", " ").split())
    if c[:4] != b"DVU1":
        raise RuntimeError(f"src/{HEADER}: o vetor não é um contêiner DVU1")
    at, entries = 8, []
    for _ in range(int.from_bytes(c[4:6], "little")):
        n = c[at]
        path = c[at + 1:at + 1 + n].decode("utf-8")
        at += 1 + n
        entries.append((path, int.from_bytes(c[at:at + 4], "little"), int.from_bytes(c[at + 4:at + 8], "little")))
        at += 12
    return {p: gzip.decompress(c[at + off:at + off + gzl]) for p, off, gzl in entries}


def spdx_problems(src):
    out = []
    for name in sorted(os.listdir(src)):
        if name == HEADER:
            continue
        with open(os.path.join(src, name), encoding="utf-8") as f:
            head = f.read(400)
        if name.startswith("ESPUI"):
            if "SPDX-License-Identifier: MIT" not in head or "Lukas Bachschwell" not in head:
                out.append(f"src/{name}: deriva do ESPUI e não traz o SPDX MIT e o copyright do ESPUI no topo")
        elif "SPDX-License-Identifier: Apache-2.0" not in head:
            out.append(f"src/{name}: sem o SPDX Apache-2.0 no topo")
    return out


def front_problems(files, control=False):
    """The checks of the front as the bundle holds it ({path: raw bytes}, bundle_files); control: the front of
    --controle-sem-ponte, which has no bridge."""
    out = []
    s = files.get("index.html", b"").decode("utf-8")
    tags = re.findall(r"<script src=([^>\s]+)>", s)
    if "js/controls.js" not in tags:
        out.append("index.html: falta o controls.js do ESPUI")
    elif control:
        if BRIDGE in tags or BRIDGE in files:
            out.append("o controle (sem a ponte) ainda traz js/thingface-ws.js")
    elif BRIDGE not in tags:
        out.append("index.html: falta o script da ponte (js/thingface-ws.js)")
    elif tags.index(BRIDGE) > tags.index("js/controls.js"):
        out.append("index.html: a ponte (js/thingface-ws.js) tem de vir antes do controls.js do ESPUI")
    controls = files.get("js/controls.js", b"").decode("utf-8")
    if controls.count('"' + SOCKET_NAME + '")') != 2:
        out.append(f"js/controls.js: o socket do ESPUI não está com o nome {SOCKET_NAME!r} nos dois new WebSocket")
    if not control and f'"{SOCKET_NAME}"' not in files.get(BRIDGE, b"").decode("utf-8"):
        out.append(f"{BRIDGE}: a ponte não reconhece o nome {SOCKET_NAME!r} do socket do ESPUI")
    if re.search(r"<[^>]*\son[a-z]+\s*=", s, re.I):
        out.append("index.html: atributo de evento (onload=, onclick=...): a CSP da nuvem o recusa")
    if "<script>" in s or re.search(r"<script(?![^>]*\bsrc=)[^>]*>", s):
        out.append("index.html: script embutido: use um arquivo do bundle")
    with open(os.path.join(ADAPTER, "NOTICE"), "rb") as f:
        if files.get(NOTICE_IN_BUNDLE) != f.read():
            out.append(f"{NOTICE_IN_BUNDLE}: o bundle não leva o NOTICE do adaptador inteiro (os avisos MIT do front)")
    for rel in tags:
        if rel not in files:
            out.append(f"index.html: {rel} não está no bundle")
    for rel in sorted(files):
        if rel.rsplit(".", 1)[-1].lower() in ("html", "htm", "css", "js", "mjs"):
            ref = absolute_ref(rel, files[rel])
            if ref:
                out.append(f"caminho absoluto fora de /_devui/ (a nuvem recusa o bundle): {ref}")
    for rel in sorted(files):
        for member, line, rule, what in check_licenses.scan_bytes(files[rel]):
            out.append(f"bundle {rel}{member}:{line}: licença GNU ({rule}): {ascii(what)}")
    return out


# thingface-server-cs Dvu1.AbsoluteRef (decision of 15/10, "Caminhos absolutos no bundle"; spec 13a): the packer's
# port of the server's rule, which devui_pack.pack already applies; here it looks at the packed bundle again
absolute_ref = devui_pack.absolute_ref


def package_problems(dest, control=False):
    out = []
    lp = properties(os.path.join(dest, "library.properties"))
    for k in FIELDS:
        if not lp.get(k):
            out.append(f"library.properties: falta {k}")
    version = pack_component.sdk_version()
    if lp.get("version") != version:
        out.append(f"library.properties: version {lp.get('version')} != a do SDK {version}")
    deps = [d.strip() for d in lp.get("depends", "").split(",")]
    if "ThingFace" not in deps or not any(d.startswith("ArduinoJson") for d in deps):
        out.append("library.properties: depends tem de citar ThingFace e ArduinoJson")
    if lp.get("name", "").lower().startswith("arduino"):
        out.append("library.properties: o nome não pode começar com Arduino")
    with open(os.path.join(dest, "library.json"), encoding="utf-8") as f:
        lj = json.load(f)
    if lj.get("name") != lp.get("name") or lj.get("version") != version:
        out.append("library.json: name e version têm de ser os do library.properties")
    pins = {d.get("name"): d.get("version", "") for d in lj.get("dependencies", [])}
    if not re.fullmatch(r"\d+\.\d+\.\d+", pins.get("bblanchon/ArduinoJson", "")):
        out.append("library.json: ArduinoJson fixado numa versão exata (bblanchon/ArduinoJson)")
    for name in sorted(os.listdir(os.path.join(ADAPTER, "src"))):
        if not os.path.isfile(os.path.join(dest, "src", name)):
            out.append(f"pacote: falta src/{name}")
    if not os.path.isfile(os.path.join(dest, "src", HEADER)):
        out.append(f"pacote: falta src/{HEADER}")
    out += spdx_problems(os.path.join(dest, "src"))
    with open(os.path.join(dest, "NOTICE"), encoding="utf-8") as f:
        notice = f.read()
    for need in ("ESPUI 2.2.4", ESPUI_COMMIT, "START BIT SISTEMAS LTDA", "EasyUI", "Zepto.js 1.2.0"):
        if need not in notice:
            out.append(f"NOTICE: falta {need!r}")
    with open(os.path.join(dest, "third_party", "espui", "LICENSE"), "rb") as f:
        if hashlib.sha256(f.read()).hexdigest() != ESPUI_LICENSE_SHA256:
            out.append("third_party/espui/LICENSE não é o LICENSE do ESPUI 2.2.4 inteiro (o SHA-256 não confere)")
    _, found = check_licenses.check(dest)
    out += [f"pacote: {p}" for p in found]
    try:
        out += front_problems(bundle_files(dest), control)
    except (RuntimeError, OSError, ValueError, EOFError) as e:
        out.append(f"o bundle do cabeçalho gerado não se lê: {e}")
    return out


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    control = "--controle-sem-ponte" in args
    args = [a for a in args if a != "--controle-sem-ponte"]
    if len(args) != 1 or args[0].startswith("-"):
        print(__doc__.split("\n\n")[1])
        return 2
    try:
        dest = pack(args[0], control)
    except (RuntimeError, OSError, devui_pack.PackError) as e:
        print(f"pack_espui: {e}")
        return 1
    problems = package_problems(dest, control)
    for p in problems:
        print(f"pack_espui: {p}")
    if problems:
        return 1
    print(f"pack_espui: {dest}" + (" (CONTROLE: sem a ponte do WebSocket)" if control else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())

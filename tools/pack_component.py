#!/usr/bin/env python3
"""The SDK as packages of the ESP Component Registry (F1 T2.14), ready to publish (the publication is the F2's).

In the repository, the ESP-IDF component (ports/esp-idf/devui) reaches the C99 core, cmake/DevuiBundle.cmake and
tools/devui_pack.py three levels up; the Registry packs only the component's folder. This script builds that folder
with the rest inside, as the component's CMakeLists.txt expects it, and checks it. The optional OTA (P87, T39.5) is a
second package, thingface/devui_ota (ports/esp-idf/devui_ota with the two sources of the core it builds, devui_fw.c and
devui_ota_engine.c), which depends on thingface/devui of the same version; its manifest is written here (OTA_MANIFEST),
since in the repository a dependency on thingface/devui would send the component manager to the Registry:

    python tools/pack_component.py <out dir>        writes <out dir>/devui and <out dir>/devui_ota and checks them
    python tools/pack_component.py --check          checks the manifest only (version, fields); no files written

Checks: the manifest's version is the SDK's (core/include/devui/devui_version.h), the fields the Registry shows are
there, and each package has every source its CMakeLists.txt names, the LICENSE and the NOTICE (devui_ota's names
Monocypher, whose licence goes with it: tools/check_licenses.py, THIRD_PARTY), and nothing of the tests or of a build.
Exit 0 when all hold; 1 with what failed. The archive itself is `compote component pack` on each folder, with the
ESP-IDF environment loaded (tools/check_registries.py)."""

import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PORT = os.path.join(ROOT, "ports", "esp-idf", "devui")
FIELDS = ["version", "description", "url", "repository", "license", "targets", "dependencies"]
# what goes beside the component's own files: (source relative to ROOT, path in the package)
EXTRA = [
    ("core/include", "core/include"),
    ("core/src", "core/src"),
    ("cmake/DevuiBundle.cmake", "cmake/DevuiBundle.cmake"),
    ("cmake/DevuiSchema.cmake", "cmake/DevuiSchema.cmake"),
    ("cmake/DevuiBuildEpoch.cmake", "cmake/DevuiBuildEpoch.cmake"),
    ("cmake/DevuiTrust.cmake", "cmake/DevuiTrust.cmake"),
    ("tools/devui_trust.py", "tools/devui_trust.py"),
    ("LICENSE", "LICENSE"),
    ("NOTICE", "NOTICE"),
    ("README.md", "README.md"),
]
# the CLI, whole (Python's standard library only), and the step that generates a schema's code in each build with it
# (cmake/DevuiSchema.cmake; in the Arduino library, arduino/extras/devui_schema_pio.py)
CLI = ["devui.py", "devui_build.py", "devui_contract.py", "devui_contract_rust.py", "devui_pack.py", "devui_sign.py", "devui_units.py"]
REPO_BLOB = "https://github.com/thingface-com/thingface-sdk/blob/main/"
# devui_ota (P87): the component's folder, plus these
OTA_PORT = os.path.join(ROOT, "ports", "esp-idf", "devui_ota")
OTA_EXTRA = [
    ("core/src/devui_fw.c", "core/src/devui_fw.c"),
    ("core/src/devui_ota_engine.c", "core/src/devui_ota_engine.c"),
    ("LICENSE", "LICENSE"),
    ("NOTICE", "NOTICE"),
]
OTA_MANIFEST = """## The remote firmware update of the ThingFace SDK (P87), the optional component beside thingface/devui.
## Written by tools/pack_component.py (in the repository the folder has no manifest: a dependency on thingface/devui
## there would send the component manager to the Registry).
version: "{version}"
description: "ThingFace SDK: remote firmware update (OTA), signed by the cloud, checked on the board, with rollback"
url: "https://github.com/thingface-com/thingface-sdk"
repository: "https://github.com/thingface-com/thingface-sdk.git"
license: "Apache-2.0 AND (BSD-2-Clause OR CC0-1.0)"
maintainers:
  - "ThingFace <support@thingface.com>"
tags:
  - ota
  - firmware-update
  - iot
targets:
  - esp32
  - esp32c3
  - esp32s3
  - esp32c6
  - esp32p4
dependencies:
  idf: ">=5.5"
  thingface/devui: "=={version}"
"""
# devui_improv (25/11/2026; D-C18 of the hub's proposal 2026-11-25-dispositivos-da-comunidade): Improv Serial, a third
# package beside thingface/devui, its folder alone plus the licence
IMPROV_PORT = os.path.join(ROOT, "ports", "esp-idf", "devui_improv")
IMPROV_EXTRA = [("LICENSE", "LICENSE"), ("NOTICE", "NOTICE")]
IMPROV_MANIFEST = """## Improv Serial of the ThingFace SDK, the optional component beside thingface/devui (the Wi-Fi given over the cable and
## the redirect URL of the pairing code). Written by tools/pack_component.py (in the repository the folder has no
## manifest: a dependency on thingface/devui there would send the component manager to the Registry).
version: "{version}"
description: "ThingFace SDK: Improv Serial on the console (the Wi-Fi over the cable, the pairing code's link)"
url: "https://github.com/thingface-com/thingface-sdk"
repository: "https://github.com/thingface-com/thingface-sdk.git"
license: "Apache-2.0"
maintainers:
  - "ThingFace <support@thingface.com>"
tags:
  - improv
  - wifi-provisioning
  - iot
targets:
  - esp32
  - esp32c3
  - esp32s3
  - esp32c6
  - esp32p4
dependencies:
  idf: ">=5.5"
  thingface/devui: "=={version}"
"""
# never in the package
FORBIDDEN = ("build", "managed_components", "tests", "__pycache__", "sdkconfig", "dependencies.lock")


def sdk_version():
    text = open(os.path.join(ROOT, "core", "include", "devui", "devui_version.h"), encoding="utf-8").read()
    parts = [re.search(rf"#define DEVUI_VERSION_{p} (\d+)", text) for p in ("MAJOR", "MINOR", "PATCH")]
    if not all(parts):
        return None
    return ".".join(m.group(1) for m in parts)


def manifest_problems(path, websocket=True):
    text = open(path, encoding="utf-8").read()
    out = []
    for f in FIELDS:
        if not re.search(rf"^{f}:", text, re.M):
            out.append(f"{os.path.basename(path)}: falta o campo {f}")
    m = re.search(r'^version:\s*"?([0-9][^"\s]*)"?\s*$', text, re.M)
    want = sdk_version()
    if m is None:
        out.append("idf_component.yml: version ilegível")
    elif m.group(1) != want:
        out.append(f"idf_component.yml: version {m.group(1)} != a do SDK {want} (devui_version.h)")
    if websocket and not re.search(r"^\s+espressif/esp_websocket_client:", text, re.M):
        out.append("idf_component.yml: falta a dependência espressif/esp_websocket_client")
    return out


def cmake_sources(cmake_text):
    """The core's sources the component's CMakeLists.txt names, as paths of the package."""
    return sorted(set(re.findall(r'"\$\{core\}/(src/[A-Za-z0-9_]+\.c)"', cmake_text)))


def pack(out):
    dest = os.path.join(out, "devui")
    if os.path.exists(dest):
        shutil.rmtree(dest)
    shutil.copytree(PORT, dest, ignore=shutil.ignore_patterns(*FORBIDDEN))
    for src, rel in EXTRA + [(f"tools/{n}", f"tools/{n}") for n in CLI]:
        s = os.path.join(ROOT, src)
        d = os.path.join(dest, rel)
        os.makedirs(os.path.dirname(d), exist_ok=True)
        if os.path.isdir(s):
            shutil.copytree(s, d, ignore=shutil.ignore_patterns(*FORBIDDEN))
        else:
            shutil.copy2(s, d)
    return dest


def pack_ota(out):
    dest = os.path.join(out, "devui_ota")
    if os.path.exists(dest):
        shutil.rmtree(dest)
    shutil.copytree(OTA_PORT, dest, ignore=shutil.ignore_patterns(*FORBIDDEN))
    for src, rel in OTA_EXTRA:
        d = os.path.join(dest, rel)
        os.makedirs(os.path.dirname(d), exist_ok=True)
        shutil.copy2(os.path.join(ROOT, src), d)
    # the README the Registry shows: the English guide, without its two marks, with its links to the repository on
    # GitHub (in the package, the relative ones lead nowhere)
    readme = os.path.join(ROOT, "docs", "en", "ota.md")
    with open(readme, encoding="utf-8") as f:
        text = f.read()
    text = re.sub(r"\A(<!--.*?-->\n)+", "", text)
    text = re.sub(r"\]\(\.\./([^)#]+)", lambda m: "](" + REPO_BLOB + m.group(1), text)
    text = re.sub(r"\]\(([a-z0-9-]+\.md)", lambda m: "](" + REPO_BLOB + "docs/en/" + m.group(1), text)
    with open(os.path.join(dest, "README.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    with open(os.path.join(dest, "idf_component.yml"), "w", encoding="utf-8", newline="\n") as f:
        f.write(OTA_MANIFEST.format(version=sdk_version()))
    return dest


def pack_improv(out):
    dest = os.path.join(out, "devui_improv")
    if os.path.exists(dest):
        shutil.rmtree(dest)
    shutil.copytree(IMPROV_PORT, dest, ignore=shutil.ignore_patterns(*FORBIDDEN))
    for src, rel in IMPROV_EXTRA:
        shutil.copy2(os.path.join(ROOT, src), os.path.join(dest, rel))
    with open(os.path.join(dest, "README.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write("# devui_improv\n\nImprov Serial for the ThingFace SDK: the board takes the Wi-Fi it is given over the "
                "cable and answers with the redirect URL of its pairing code. See `include/devui_improv.h`.\n")
    with open(os.path.join(dest, "idf_component.yml"), "w", encoding="utf-8", newline="\n") as f:
        f.write(IMPROV_MANIFEST.format(version=sdk_version()))
    return dest


def improv_package_problems(dest):
    out = manifest_problems(os.path.join(dest, "idf_component.yml"), websocket=False)
    for s in ["include/devui_improv.h", "include/improv_core.h", "include/improv_proto.h", "improv_serial.c",
              "improv_core.c", "improv_proto.c", "Kconfig", "CMakeLists.txt", "LICENSE", "NOTICE", "README.md"]:
        if not os.path.isfile(os.path.join(dest, s)):
            out.append(f"pacote devui_improv: falta {s}")
    for dirpath, dirnames, filenames in os.walk(dest):
        for n in dirnames + filenames:
            if n in FORBIDDEN or n.startswith("sdkconfig") or n.startswith("dependencies.lock"):
                out.append(f"pacote devui_improv: não devia ter {os.path.relpath(os.path.join(dirpath, n), dest)}")
    return out


def ota_package_problems(dest):
    out = manifest_problems(os.path.join(dest, "idf_component.yml"), websocket=False)
    text = open(os.path.join(dest, "idf_component.yml"), encoding="utf-8").read()
    if not re.search(rf'^\s+thingface/devui:\s*"=={re.escape(sdk_version() or "")}"\s*$', text, re.M):
        out.append("devui_ota/idf_component.yml: falta a dependência thingface/devui da mesma versão")
    cmake = open(os.path.join(dest, "CMakeLists.txt"), encoding="utf-8").read()
    srcs = cmake_sources(cmake)
    if srcs != ["src/devui_fw.c", "src/devui_ota_engine.c"]:
        out.append(f"devui_ota/CMakeLists.txt: os fontes do núcleo mudaram ({srcs}): ajuste OTA_EXTRA")
    for s in srcs + ["include/devui_ota.h", "devui_ota_esp.c", "devui_ota_ed25519.c", "devui_ota_ed25519.h",
                     "Kconfig", "ca/minimal.pem", "monocypher/monocypher.c", "monocypher/monocypher.h",
                     "monocypher/monocypher-ed25519.c", "monocypher/monocypher-ed25519.h", "monocypher/LICENCE.md",
                     "LICENSE", "NOTICE", "README.md"]:
        if s.startswith("src/"):
            s = "core/" + s
        if not os.path.isfile(os.path.join(dest, s)):
            out.append(f"pacote devui_ota: falta {s}")
    if 'EXISTS "${CMAKE_CURRENT_LIST_DIR}/core/src"' not in cmake:
        out.append("devui_ota/CMakeLists.txt: não procura o núcleo dentro do pacote")
    for dirpath, dirnames, filenames in os.walk(dest):
        for n in dirnames + filenames:
            if n in FORBIDDEN or n.startswith("sdkconfig") or n.startswith("dependencies.lock"):
                out.append(f"pacote devui_ota: não devia ter {os.path.relpath(os.path.join(dirpath, n), dest)}")
    # the licence check of the SDK over the package: nothing copyleft, and Monocypher named in its NOTICE
    import check_licenses
    _count, problems = check_licenses.check(dest)
    out += [f"pacote devui_ota: {p}" for p in problems]
    return out


def package_problems(dest):
    out = manifest_problems(os.path.join(dest, "idf_component.yml"))
    cmake = open(os.path.join(dest, "CMakeLists.txt"), encoding="utf-8").read()
    srcs = cmake_sources(cmake)
    if not srcs:
        out.append("CMakeLists.txt: nenhum fonte do núcleo achado (o padrão mudou?)")
    for s in srcs + ["core/include/devui/devui_proto.h", "include/devui.h", "devui_esp.c", "Kconfig", "linker.lf",
                     "partitions.csv", "partitions/single-app-2mb.csv", "cmake/DevuiBundle.cmake",
                     "cmake/DevuiSchema.cmake", "cmake/DevuiBuildEpoch.cmake", *[f"tools/{n}" for n in CLI],
                     "cmake/DevuiTrust.cmake", "tools/devui_trust.py", "trust/production.sha256",
                     "trust/nonproduction.sha256", "trust/staging/roots.pem", "trust/staging/order-active.pub.pem",
                     "trust/staging/order-backup.pub.pem", "trust/staging/order-continuity.pub.pem",
                     "trust/staging/owner.pub.pem", "trust/release/roots.pem", "trust/release/order-active.pub.pem",
                     "trust/release/order-backup.pub.pem", "trust/release/order-continuity.pub.pem",
                     "trust/release/owner.pub.pem", "LICENSE", "NOTICE",
                     "README.md"]:
        if s.startswith("src/"):
            s = "core/" + s
        if not os.path.isfile(os.path.join(dest, s)):
            out.append(f"pacote: falta {s}")
    for dirpath, dirnames, filenames in os.walk(dest):
        for n in dirnames + filenames:
            if n in FORBIDDEN or n.startswith("sdkconfig") or n.startswith("dependencies.lock"):
                out.append(f"pacote: não devia ter {os.path.relpath(os.path.join(dirpath, n), dest)}")
    # the clock floor starts at the build date, checked against the SDK's newest commit (F1 T2.12)
    if 'devui_build_epoch(devui_build_epoch "${sdk}")' not in cmake:
        out.append("CMakeLists.txt: a data do build (o piso de relógio) não passa por devui_build_epoch")
    if 'include("${sdk}/cmake/DevuiSchema.cmake")' not in cmake:
        out.append("CMakeLists.txt: o devui_add_schema não chega ao projeto (cmake/DevuiSchema.cmake)")
    # the core is found beside the CMakeLists.txt, never three levels up (outside the package)
    if 'EXISTS "${CMAKE_CURRENT_LIST_DIR}/core/src"' not in cmake:
        out.append("CMakeLists.txt: não procura o núcleo dentro do pacote")
    return out


def main(argv):
    if argv == ["--check"]:
        problems = manifest_problems(os.path.join(PORT, "idf_component.yml"))
        dest = None
    elif len(argv) == 1 and not argv[0].startswith("-"):
        dest = pack(argv[0])
        problems = package_problems(dest)
        ota = pack_ota(argv[0])
        problems += ota_package_problems(ota)
        improv = pack_improv(argv[0])
        problems += improv_package_problems(improv)
    else:
        print(__doc__)
        return 2
    for p in problems:
        print(p)
    if problems:
        return 1
    print(f"ok: devui {sdk_version()}" + (f", pacotes em {dest}, {dest}_ota e {dest}_improv" if dest else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

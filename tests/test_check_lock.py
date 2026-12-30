#!/usr/bin/env python3
"""Tests of tools/check_lock.py and tools/pack_component.py (F1 T2.14): the lock of a build against the pinned list,
and the package of the ESP Component Registry. Each check is seen failing on the case it exists for."""

import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import check_lock  # noqa: E402
import pack_component  # noqa: E402

LOCK = f"""dependencies:
  thingface/devui:
    dependencies:
    - name: idf
      version: '>=5.5'
    source:
      path: /x/ports/esp-idf/devui
      type: local
    version: {pack_component.sdk_version()}
  espressif/esp_websocket_client:
    component_hash: dc00233af846f3a744ada283a300e0d586040aadc3ee67361645ecdce4523672
    dependencies:
    - name: idf
      require: private
      version: '>=5.0'
    source:
      registry_url: https://components.espressif.com/
      type: service
    version: 1.8.0
  idf:
    source:
      type: idf
    version: 5.5.5
direct_dependencies:
- thingface/devui
- idf
manifest_hash: 74a1
target: esp32c6
version: 2.0.0
"""
PINNED = open(os.path.join(ROOT, "examples", "hello", "components.pinned"), encoding="utf-8").read()

failures = 0


def check(cond, what):
    global failures
    if not cond:
        failures += 1
        print("FALHOU:", what)


def run(lock, pinned):
    d = tempfile.mkdtemp()
    try:
        a, b = os.path.join(d, "lock"), os.path.join(d, "pinned")
        open(a, "w", encoding="utf-8").write(lock)
        open(b, "w", encoding="utf-8").write(pinned)
        return check_lock.main([a, b])
    finally:
        shutil.rmtree(d)


# the registry and IDF entries are read; the local one (the SDK by its path) is not pinned
got = check_lock.lock_components(LOCK)
check(got == {"espressif/esp_websocket_client": ("1.8.0", "dc00233af846f3a744ada283a300e0d586040aadc3ee67361645ecdce4523672"),
              "idf": ("5.5.5", "")}, f"componentes lidos: {got}")
check(run(LOCK, PINNED) == 0, "o lock do build igual à lista passa")
# a lesson from an earlier product: another version of a component, without a request, fails
check(run(LOCK.replace("version: 1.8.0", "version: 1.7.1"), PINNED) == 1, "outra versão reprova")
check(run(LOCK.replace("dc00233a", "ffffffff"), PINNED) == 1, "outro hash reprova")
check(run(LOCK.replace("version: 5.5.5", "version: 5.5.4"), PINNED) == 1, "outro IDF reprova")
extra = LOCK.replace("  idf:\n", "  espressif/led_strip:\n    component_hash: aa\n    source:\n      type: service\n"
                     "    version: 3.0.3\n  idf:\n")
check(run(extra, PINNED) == 1, "um componente a mais reprova")
check(run(LOCK.replace("type: service", "type: local"), PINNED) == 1, "um fixado que sumiu do lock reprova")
check(run("", PINNED) == 1, "um lock ilegível reprova")

# the package: everything the component's CMakeLists.txt names, nothing of the tests
d = tempfile.mkdtemp()
try:
    dest = pack_component.pack(d)
    check(pack_component.package_problems(dest) == [], f"pacote: {pack_component.package_problems(dest)}")
    os.remove(os.path.join(dest, "core", "src", "devui_rx.c"))
    check(any("devui_rx.c" in p for p in pack_component.package_problems(dest)), "o fonte que falta é acusado")
    # the CLI inside it runs alone, with all that it imports
    cli = [sys.executable, "-I", "-B", os.path.join(dest, "tools", "devui.py"), "schema", "gen", os.path.join(ROOT, "tests", "thing", "listas.json")]
    said = subprocess.run([*cli, "--c", os.path.join(d, "l.h"), "--js", os.path.join(d, "l.js"), "--rust", os.path.join(d, "l.rs")], capture_output=True)
    check(said.returncode == 0 and os.path.isfile(os.path.join(d, "l.rs")), f"a CLI do pacote gera o código: {said.stderr!r}")
    # the CLI and the step that generates a schema's code (cmake/DevuiSchema.cmake)
    for n in ("tools/devui_contract.py", "tools/devui_contract_rust.py", "tools/devui_build.py", "cmake/DevuiSchema.cmake"):
        os.remove(os.path.join(dest, *n.split("/")))
        check(any(n in p for p in pack_component.package_problems(dest)), f"{n} que falta é acusado")
    # the SDK's partition table goes in the package, the one the packer's warning names (F2 T3.2)
    os.remove(os.path.join(dest, "partitions.csv"))
    check(any("partitions.csv" in p for p in pack_component.package_problems(dest)), "a tabela que falta é acusada")
    # and its table for a 2 MB flash (F2 DP45 (a))
    os.remove(os.path.join(dest, "partitions", "single-app-2mb.csv"))
    check(any("single-app-2mb.csv" in p for p in pack_component.package_problems(dest)),
          "a tabela de 2 MB que falta é acusada")
    os.makedirs(os.path.join(dest, "tests"))
    check(any("tests" in p for p in pack_component.package_problems(dest)), "a pasta dos testes é acusada")
    check(os.path.isfile(os.path.join(dest, "NOTICE")), "o NOTICE vai no pacote do devui")
    # the package of devui_ota (P87, T39.5): its sources, the two of the core, Monocypher with its licence and the
    # NOTICE that names it, the manifest with thingface/devui of the same version; the controls take each away
    ota = pack_component.pack_ota(d)
    check(pack_component.ota_package_problems(ota) == [], f"pacote do OTA: {pack_component.ota_package_problems(ota)}")
    manifest = open(os.path.join(ota, "idf_component.yml"), encoding="utf-8").read()
    check(f'thingface/devui: "=={pack_component.sdk_version()}"' in manifest, "o OTA depende do devui da mesma versão")
    readme = open(os.path.join(ota, "README.md"), encoding="utf-8").read()
    check("](../" not in readme and "<!--" not in readme, "o README do OTA sem link relativo nem as marcas")
    for rel, what in [("core/src/devui_fw.c", "devui_fw.c"), ("ca/minimal.pem", "minimal.pem"),
                      ("monocypher/LICENCE.md", "LICENCE.md")]:
        p = os.path.join(ota, *rel.split("/"))
        os.rename(p, p + ".x")
        check(any(what in q for q in pack_component.ota_package_problems(ota)), f"o OTA sem {rel} é acusado")
        os.rename(p + ".x", p)
    notice = os.path.join(ota, "NOTICE")
    kept = open(notice, encoding="utf-8").read()
    open(notice, "w", encoding="utf-8").write(kept.replace("Monocypher", "x"))
    check(any("NOTICE" in q for q in pack_component.ota_package_problems(ota)), "o NOTICE sem o Monocypher é acusado")
    open(notice, "w", encoding="utf-8").write(kept)
    open(os.path.join(ota, "idf_component.yml"), "w", encoding="utf-8").write(
        manifest.replace(f'"=={pack_component.sdk_version()}"', '"==0.0.1"'))
    check(any("thingface/devui" in q for q in pack_component.ota_package_problems(ota)),
          "o OTA dependendo de outra versão do devui é acusado")
finally:
    shutil.rmtree(d)
check(pack_component.manifest_problems(os.path.join(pack_component.PORT, "idf_component.yml")) == [],
      "o manifesto do repositório passa")
d = tempfile.mkdtemp()
try:
    m = os.path.join(d, "idf_component.yml")
    text = open(os.path.join(pack_component.PORT, "idf_component.yml"), encoding="utf-8").read()
    # the number of now, not a fixed one (P86: it goes up with each delivery)
    current = f'version: "{pack_component.sdk_version()}"'
    check(text.count(current) == 1, "o manifesto tem o número do SDK")
    open(m, "w", encoding="utf-8").write(text.replace(current, 'version: "9.9.9"'))
    check(any("9.9.9" in p for p in pack_component.manifest_problems(m)), "a versão diferente da do SDK é acusada")
    open(m, "w", encoding="utf-8").write(text.replace("license:", "licenca:"))
    check(any("license" in p for p in pack_component.manifest_problems(m)), "o campo que falta é acusado")
finally:
    shutil.rmtree(d)

print("ok" if failures == 0 else f"{failures} falhas")
sys.exit(1 if failures else 0)

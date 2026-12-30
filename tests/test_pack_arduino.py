#!/usr/bin/env python3
"""Tests of tools/pack_arduino.py (F2 T11.1): the SDK as an Arduino library. The package of the repository passes;
each check is seen failing on a copy of the SDK with the fault it exists for (the vendored esp_websocket_client
changed, the version or the name of library.properties, a test endpoint in a package packed for the production, a
package without the endpoint and its roots, devui.h beside DevUI.h, the SDK's partition table changed in the package or
missing from, or changed in, an example's folder; the version, the name, the framework or the export of library.json,
F2 T12.6; the README left out; the production's package without the owner key, F3 T4.6, answer 24 of 26/10). The
build date of the Python rule is the cmake module's (when a cmake is found: the PATH, $CMAKE, or ESP-IDF's under
~/.espressif/tools/cmake), and a date refused leaves nothing written.

    python tests/test_pack_arduino.py"""

import hashlib
import os
import re
import glob
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import devui_pack  # noqa: E402
import devui_trust  # noqa: E402
import pack_arduino  # noqa: E402

# the SDK's number of now (P86: it goes up with each delivery, tools/bump_version.py) and another one, for the controls
# of the two manifests' version
V = pack_arduino.pack_component.sdk_version()
V_OTHER = ".".join(V.split(".")[:2] + [str(int(V.split(".")[2]) + 1)])

# what tools/pack_arduino.py reads from the SDK (examples/: hello's components.pinned, and the page and the C files the
# F2 examples' Arduino twins share with their ESP-IDF twin, TWINS)
PARTS = ["arduino", "core", os.path.join("ports", "esp-idf", "devui"), os.path.join("ports", "esp-idf", "devui_ota"),
         os.path.join("ports", "esp-idf", "devui_file"), os.path.join("ports", "esp-idf", "devui_wifi"),
         os.path.join("ports", "esp-idf", "devui_qr"),
         "cmake", "tools", "LICENSE", "examples"]
CA = """-----BEGIN CERTIFICATE-----
MIIBtest
-----END CERTIFICATE-----
"""

failures = 0


def check(cond, what):
    global failures
    print(("ok      " if cond else "FALHOU  ") + what)
    if not cond:
        failures += 1


def copy_sdk(dest):
    for p in PARTS:
        s, d = os.path.join(ROOT, p), os.path.join(dest, p)
        if os.path.isdir(s):
            shutil.copytree(s, d, ignore=shutil.ignore_patterns("build", "__pycache__", "managed_components",
                                                                "target"))
        else:
            os.makedirs(os.path.dirname(d), exist_ok=True)
            shutil.copy2(s, d)


def pack(sdk, out, *extra, env=None):
    r = subprocess.run([sys.executable, os.path.join(sdk, "tools", "pack_arduino.py"), out, *extra],
                       capture_output=True, text=True, encoding="utf-8", errors="replace",
                       env=dict(env or os.environ, PYTHONIOENCODING="utf-8"))
    return r.returncode, r.stdout + r.stderr


def a_cmake():
    """A cmake to compare the Python rule with: $CMAKE, the PATH, or ESP-IDF's; None without one."""
    found = os.environ.get("CMAKE") or shutil.which("cmake")
    if found:
        return found
    exe = "cmake.exe" if os.name == "nt" else "cmake"
    cands = sorted(glob.glob(os.path.join(os.path.expanduser("~"), ".espressif", "tools", "cmake", "*", "bin", exe)))
    return cands[-1] if cands else None


def epoch_rules(tmp):
    """build_epoch_py gives the date of cmake/DevuiBuildEpoch.cmake, and refuses what it refuses."""
    cmake = a_cmake()
    saved = os.environ.get("SOURCE_DATE_EPOCH")
    out = subprocess.run(["git", "-C", ROOT, "log", "-1", "--format=%ct", "--", "."], capture_output=True,
                         text=True).stdout.strip()
    # outside git (the VM's copy of the worktree, without .git) the SDK has no commit date: only the cases outside it
    commit = int(out) if out.isdigit() else None
    base = commit or 0  # the cases with the commit's date are left out without it, below

    def by_cmake(sdk):
        r = subprocess.run([cmake, f"-DDEVUI_SDK_DIR={sdk}", "-P", os.path.join(ROOT, "cmake", "DevuiBuildEpoch.cmake")],
                           capture_output=True, text=True)
        m = re.search(r"DEVUI_BUILD_EPOCH=(\d+)", r.stdout + r.stderr)
        return int(m.group(1)) if r.returncode == 0 and m else None

    def by_py(sdk):
        try:
            return pack_arduino.build_epoch_py(sdk)
        except RuntimeError:
            return None
    outside = os.path.join(tmp, "fora-do-git")  # a copy outside git: no commit date
    os.makedirs(outside)
    try:
        cases = [("sem SOURCE_DATE_EPOCH: o commit mais novo", None, ROOT, commit),
                 ("SOURCE_DATE_EPOCH até um dia depois do commit", str(base + 86400), ROOT,
                  base + 86400),
                 ("SOURCE_DATE_EPOCH mais de um dia depois do commit", str(base + 86401), ROOT,
                  None),
                 ("SOURCE_DATE_EPOCH antes de 2024", "1700000000", ROOT, None),
                 ("fora do git, com SOURCE_DATE_EPOCH", "1750000000", outside, 1750000000),
                 # the parse of CMake (an istringstream: blanks before, a sign, nothing after)
                 ("SOURCE_DATE_EPOCH com espaço antes", " 1750000000", outside, 1750000000),
                 ("SOURCE_DATE_EPOCH com espaço depois", "1750000000 ", outside, None),
                 ("SOURCE_DATE_EPOCH com quebra de linha depois", "1750000000\n", outside, None),
                 ("SOURCE_DATE_EPOCH com sinal +", "+1750000000", outside, 1750000000),
                 ("SOURCE_DATE_EPOCH com zero à esquerda", "01750000000", outside, 1750000000),
                 ("SOURCE_DATE_EPOCH com dígitos que não são ASCII", "١٧٥٠"
                  "٠٠٠٠٠٠", outside, None),
                 ("SOURCE_DATE_EPOCH além de 64 bits", "99999999999999999999", outside, None)]
        if commit is None:
            print("aviso   o SDK fora do git (sem a data do commit): só os casos fora do git")
            cases = [c for c in cases if c[2] != ROOT]
        for what, sde, sdk, want in cases:
            if sde is None:
                os.environ.pop("SOURCE_DATE_EPOCH", None)
            else:
                os.environ["SOURCE_DATE_EPOCH"] = sde
            got = by_py(sdk)
            check(got == want, f"a data do build em Python, {what}: {got}")
            if cmake:
                check(by_cmake(sdk) == got, f"o cmake dá a mesma data, {what}")
        os.environ.pop("SOURCE_DATE_EPOCH", None)
        import time
        got = by_py(outside)
        check(got is not None and abs(got - time.time()) < 60, "fora do git, sem SOURCE_DATE_EPOCH: o relógio do PC")
        if not cmake:
            print("aviso   sem cmake: a data do Python não foi comparada com a do cmake")
    finally:
        if saved is None:
            os.environ.pop("SOURCE_DATE_EPOCH", None)
        else:
            os.environ["SOURCE_DATE_EPOCH"] = saved


def edit(path, old, new):
    text = open(path, encoding="utf-8", newline="").read()
    assert text.count(old) == 1, (path, old)
    open(path, "w", encoding="utf-8", newline="").write(text.replace(old, new))


def main():
    try:
        sys.stdout.reconfigure(errors="backslashreplace")
    except (AttributeError, ValueError):
        pass
    tmp = tempfile.mkdtemp(prefix="devui-arduino-")
    try:
        # the repository's package passes, with the layout the Library Manager and the shell expect
        rc, log = pack(ROOT, os.path.join(tmp, "repo"))
        check(rc == 0, "o pacote do repositório passa: " + log.strip().splitlines()[-1] if log.strip() else "")
        lib = os.path.join(tmp, "repo", "ThingFace")
        src = os.path.join(lib, "src")
        check(os.path.isfile(os.path.join(lib, "library.properties")), "library.properties na raiz do pacote")
        check(os.path.isfile(os.path.join(src, "devui", "devui.h")), "devui.h em src/devui/")
        names = os.listdir(src)
        check("DevUI.h" in names and "devui.h" not in names, "src/ tem DevUI.h e não devui.h")
        with open(os.path.join(src, "DevUI.h"), "rb") as f:
            check(b"class DevUIClass" in f.read(), "src/DevUI.h é a casca, não o devui.h")
        # ThingFace.h (arduino-lint LS008, decision of 16/10): only DevUI.h, under its guard; no symbol of its own
        bw = os.path.join(src, "ThingFace.h")
        check(os.path.isfile(bw), "src/ThingFace.h no pacote")
        if os.path.isfile(bw):
            with open(bw, encoding="utf-8") as f:
                code = re.sub(r"/\*.*?\*/|//[^\n]*", "", f.read(), flags=re.S).split()
            check(code == ["#ifndef", "DEVUI_ARDUINO_THINGFACE_H", "#define", "DEVUI_ARDUINO_THINGFACE_H",
                           "#include", '"DevUI.h"', "#endif"],
                  "src/ThingFace.h só inclui o DevUI.h, sem símbolo próprio")
        for n in sorted(os.listdir(os.path.join(ROOT, "core", "src"))):
            check(os.path.isfile(os.path.join(src, "core", n)), f"o núcleo vai junto: src/core/{n}")
        # the endpoint and its roots: the production's by default (finding 4 of the Hello8266's run: without them the
        # board found no roots and never connected), and said so; never "endpoint de teste"
        local = os.path.join(src, "devui_endpoint_local.h")
        text = open(local, encoding="ascii").read() if os.path.isfile(local) else ""
        prod_pem = open(os.path.join(ROOT, "ports", "esp-idf", "devui", "trust", "release", "roots.pem"),
                        encoding="ascii").read()
        check('#define CONFIG_DEVUI_ENDPOINT_HOST "gw-v1.thingface.com"' in text and
              "#define CONFIG_DEVUI_ENDPOINT_PORT 443" in text and "#define DEVUI_ARDUINO_ENDPOINT_PRODUCTION 1" in text,
              "sem --endpoint, o pacote aponta para a produção, gw-v1.thingface.com:443 (0.6.2, TM.8)")
        check(pack_arduino.c_string(prod_pem) in text and prod_pem.count("BEGIN CERTIFICATE") == 2,
              "com as duas raízes que o gateway da produção apresenta (trust/release/roots.pem)")
        check("(produção: gw-v1.thingface.com:443" in log and "endpoint de teste" not in log,
              "a saída diz produção, não endpoint de teste")
        # the SDK's partition table, byte for byte, in extras/ (the PlatformIO's, review of F0 T7.14) and in each
        # example's folder, where the core takes it from (F2 DP39: the Arduino IDE's way)
        with open(os.path.join(ROOT, "ports", "esp-idf", "devui", "partitions.csv"), "rb") as f:
            sdk_table = f.read()
        with open(os.path.join(lib, "extras", "partitions.csv"), "rb") as f:
            check(f.read() == sdk_table, "extras/partitions.csv é a tabela do SDK")
        # its table for a 2 MB flash, no OTA (F2 DP45 (a)), byte for byte in extras/
        with open(os.path.join(ROOT, "ports", "esp-idf", "devui", "partitions", "single-app-2mb.csv"), "rb") as f:
            sdk_2mb = f.read()
        two = os.path.join(lib, "extras", "partitions-2mb.csv")
        check(os.path.isfile(two) and open(two, "rb").read() == sdk_2mb,
              "extras/partitions-2mb.csv é a tabela de 2 MB do SDK")
        examples = sorted(os.listdir(os.path.join(lib, "examples")))
        check(examples != [] and all(
            os.path.isfile(os.path.join(lib, "examples", ex, "partitions.csv")) and
            open(os.path.join(lib, "examples", ex, "partitions.csv"), "rb").read() == sdk_table for ex in examples),
              "cada exemplo leva na pasta a tabela do SDK (o core lê a tabela dali)")
        # F2 T12.1: an Arduino twin carries the page and the C files of its ESP-IDF example, byte for byte
        for ex, files in [("Ola", ["web/index.html", "json_campos.c", "json_campos.h"]),
                          ("Formulario", ["web/index.html", "form.c", "form.h", "json_campos.c"]),
                          ("Painel", ["web/index.html", "amostras.c", "amostras.h", "json_campos.c", "devui_bundle.h"]),
                          ("Casa", ["casa.json", "casa.h", "web/index.html", "web/front.js", "web/casa.js", "web/casa.d.ts",
                                    "devui_bundle.h"])]:
            check(all(os.path.isfile(os.path.join(lib, "examples", ex, *f.split("/"))) for f in files),
                  f"o exemplo {ex} leva {', '.join(files)}")
        # and Casa what its schema gives, by the package's own CLI: whoever generates it again gets the same files
        casa = os.path.join(lib, "examples", "Casa")
        r = subprocess.run([sys.executable, os.path.join(lib, "extras", "devui", "devui.py"), "schema", "gen", "casa.json", "--c",
                            "casa.h", "--js", "web/casa.js", "--ts", "web/casa.d.ts", "--check"], cwd=casa, capture_output=True)
        check(r.returncode == 0, "o casa.h e o casa.js do Casa são os que a CLI do pacote gera")
        with open(os.path.join(lib, "examples", "Ola", "json_campos.c"), "rb") as f:
            with open(os.path.join(ROOT, "examples", "comum", "json_campos.c"), "rb") as g:
                check(f.read() == g.read(), "o json_campos.c do Ola é o de examples/comum")
        epoch = open(os.path.join(src, "devui_build_epoch.h"), encoding="ascii").read()
        check("#define DEVUI_BUILD_EPOCH " in epoch and "LL" in epoch, "a data do build vai no pacote")
        # the example's devui_bundle.h has the same container as devui_pack.py gives for its web/ (the ESP-IDF path)
        web = os.path.join(ROOT, "arduino", "examples", "Hello", "web")
        container, _ = devui_pack.pack(web)
        h = open(os.path.join(lib, "examples", "Hello", "devui_bundle.h"), encoding="ascii").read()
        check(hashlib.sha256(container).hexdigest() in h and "#define DEVUI_BUNDLE" in h,
              "o devui_bundle.h do Hello tem o contêiner do devui_pack.py para o mesmo web/")
        body = h.split("devui_bundle_data[] DEVUI_IN_FLASH = {", 1)[1].split("};", 1)[0]
        check(bytes(int(x, 16) for x in body.replace(",", " ").split()) == container,
              "os bytes do devui_bundle.h são os do contêiner")
        # the ESP8266 (F2, 18/10): the bundle in its flash (PROGMEM there, nothing elsewhere), the hello world of the
        # ESP8266 with Hello's page, what devui.h includes from the ESP-IDF beside it, and the vendored client's source
        # under a name the Arduino builder does not compile (its wrapper compiles it, never for the ESP8266)
        check("#if defined(ARDUINO_ARCH_ESP8266)\n#define DEVUI_IN_FLASH PROGMEM" in h and
              "#else\n#define DEVUI_IN_FLASH\n#endif" in h, "o bundle vai em PROGMEM no ESP8266, e só nele")
        h8266 = os.path.join(lib, "examples", "Hello8266", "devui_bundle.h")
        check(os.path.isfile(h8266) and open(h8266, encoding="ascii").read() == h,
              "o Hello8266 leva o bundle da página do Hello")
        check(all(os.path.isfile(os.path.join(src, "devui", n)) for n in ("esp_err.h", "sdkconfig.h")),
              "src/devui/ leva o esp_err.h e o sdkconfig.h de arduino/compat")
        check(os.path.isfile(os.path.join(src, "esp_websocket_client", "esp_websocket_client.c.inc")) and
              not os.path.isfile(os.path.join(src, "esp_websocket_client", "esp_websocket_client.c")) and
              os.path.isfile(os.path.join(src, "esp_websocket_client_arduino.c")),
              "o cliente vendorizado vai como .c.inc, compilado pelo esp_websocket_client_arduino.c")
        # F2 T11.2: the very file `devui pack web/` writes in the sketch (inline arrays, one copy in the flash)
        sketch = os.path.join(tmp, "sketch")
        shutil.copytree(web, os.path.join(sketch, "web"))
        r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "devui_pack.py"), os.path.join(sketch, "web")],
                           capture_output=True, text=True, encoding="utf-8", errors="replace",
                           env=dict(os.environ, PYTHONIOENCODING="utf-8"))
        packed = os.path.join(sketch, "devui_bundle.h")
        check(r.returncode == 0 and os.path.isfile(packed) and open(packed, encoding="ascii").read() == h,
              "o devui_bundle.h do pacote é o que o `devui pack web/` escreve no sketch")
        # F3 T0.4: the package with roots carries the three order keys beside them (devui_trust_gen.h, the header of
        # tools/devui_trust.py), and devui_arduino.h turns the TRUST_ORDER handler on; the production's, until the
        # ceremony, the staging ones (the folder of its roots)
        stg = os.path.join(ROOT, "ports", "esp-idf", "devui", "trust", "staging")
        nonprod = devui_trust.load_hashes(os.path.join(ROOT, "ports", "esp-idf", "devui", "trust",
                                                       "nonproduction.sha256"))
        staging_keys = [nonprod["staging-" + r] for r in devui_trust.ROLES_KEYS]
        rel = os.path.join(ROOT, "ports", "esp-idf", "devui", "trust", "release")
        prod_pins = devui_trust.load_hashes(os.path.join(ROOT, "ports", "esp-idf", "devui", "trust", "production.sha256"))
        prod_keys = [prod_pins[r] for r in devui_trust.ROLES_KEYS]

        def gen_of(lib_dir):
            p = os.path.join(lib_dir, "src", "devui_trust_gen.h")
            if not os.path.isfile(p):
                return None, None, ""
            text = open(p, encoding="utf-8").read()
            pem, keys = pack_arduino.gen_contents(text)
            return pem, [devui_trust.key_hash(k) for k in keys], text
        pem, keys, gen = gen_of(lib)
        check(keys == prod_keys, "o pacote da produção leva as três chaves de ordens de produção (TM.8), na ordem")
        check(pem == prod_pem and "#ifndef CONFIG_DEVUI_ENDPOINT_TEST" in gen,
              "com as mesmas raízes do devui_endpoint_local.h, no perfil endpoint")
        check("#define DEVUI_TRUST_GEN 1" in open(os.path.join(src, "devui_arduino.h"), encoding="utf-8").read(),
              "o devui_arduino.h liga o DEVUI_TRUST_GEN")
        # with --endpoint, the test package has it, and the roots as one macro; the order keys, the staging ones
        roots = os.path.join(tmp, "ca.pem")
        open(roots, "w", encoding="ascii", newline="\n").write(CA)
        rc, log = pack(ROOT, os.path.join(tmp, "naoca"), "--endpoint", "10.0.0.1:19443", "--roots", roots)
        check(rc == 1 and "certificado ilegível" in log and not os.path.exists(os.path.join(tmp, "naoca")),
              "--roots com um certificado ilegível é recusado, sem escrever nada")
        roots = os.path.join(tmp, "test.pem")
        test_pem = devui_trust.to_pem("CERTIFICATE", devui_trust.load_certs(
            os.path.join(stg, "roots.pem"), "x")[1].der)  # one root only: another set than the production's
        open(roots, "w", encoding="ascii", newline="\n").write(test_pem)
        rc, log = pack(ROOT, os.path.join(tmp, "test"), "--endpoint", "10.0.0.1:19443", "--roots", roots)
        local = os.path.join(tmp, "test", "ThingFace", "src", "devui_endpoint_local.h")
        check(rc == 0 and os.path.isfile(local), "--endpoint escreve o devui_endpoint_local.h")
        text = open(local, encoding="ascii").read() if os.path.isfile(local) else ""
        check('#define CONFIG_DEVUI_ENDPOINT_HOST "10.0.0.1"' in text and "#define CONFIG_DEVUI_ENDPOINT_PORT 19443"
              in text and pack_arduino.c_string(test_pem) in text, "o endpoint e as raízes, numa macro de várias linhas")
        # F3 T4.6: the staging owner key beside the staging order keys, for the ESP8266, which reads it from here
        owner = devui_trust.load_key(os.path.join(stg, "owner.pub.pem"), "posse")
        check("#define DEVUI_ENDPOINT_OWNER_KEYS_N 1\n" in text and devui_trust.c_bytes(owner) in text,
              "a chave de posse de staging no devui_endpoint_local.h (o ESP8266 a lê dali)")
        with open(os.path.join(tmp, "test", "ThingFace", "src", "devui_esp8266.cpp"), encoding="utf-8") as f:
            ours = re.findall(r'(?m)^#include "([^"]+)"', f.read())
        check(ours[0] == "devui_arduino.h",
              "o devui_esp8266.cpp lê o endpoint do pacote antes do devui.h; senão o ESP8266 vai à produção")
        check("(endpoint de teste 10.0.0.1:19443)" in log and "DEVUI_ARDUINO_ENDPOINT_PRODUCTION" not in text,
              "outro endpoint é dito de teste")
        pem, keys, _ = gen_of(os.path.join(tmp, "test", "ThingFace"))
        check(pem == test_pem and keys == staging_keys,
              "--endpoint sem --order-keys: as raízes dele e as chaves de ordens de staging (o build dev do ESP-IDF)")
        # --order-keys: another folder (the staging keys in another order stand for a self-host's)
        other = os.path.join(tmp, "chaves")
        os.makedirs(other)
        for a, b in zip(devui_trust.ROLES_KEYS, devui_trust.ROLES_KEYS[1:] + devui_trust.ROLES_KEYS[:1]):
            shutil.copy(os.path.join(stg, f"{a}.pub.pem"), os.path.join(other, f"{b}.pub.pem"))
        rc, log = pack(ROOT, os.path.join(tmp, "self"), "--endpoint", "10.0.0.1:19443", "--roots", roots,
                       "--order-keys", other)
        _, keys, _ = gen_of(os.path.join(tmp, "self", "ThingFace"))
        check(rc == 0 and keys == staging_keys[2:] + staging_keys[:2], "--order-keys DIR: as chaves daquela pasta")
        # answer 24 of 26/10: the test setup and the self-host may go without the owner key (that folder has none)
        self_lib = os.path.join(tmp, "self", "ThingFace", "src")
        check(rc == 0 and pack_arduino.gen_owners(gen_of(os.path.join(tmp, "self", "ThingFace"))[2]) == []
              and pack_arduino.local_owners(open(os.path.join(self_lib, "devui_endpoint_local.h"),
                                                 encoding="ascii").read()) == [],
              "--endpoint com --order-keys sem owner.pub.pem: o pacote sai sem a chave de posse (só o da produção a exige)")
        rc, log = pack(ROOT, os.path.join(tmp, "semep"), "--order-keys", other)
        check(rc == 2 and not os.path.exists(os.path.join(tmp, "semep")), "--order-keys sem --endpoint é recusado")
        os.remove(os.path.join(other, "order-backup.pub.pem"))
        rc, log = pack(ROOT, os.path.join(tmp, "falta"), "--endpoint", "10.0.0.1:19443", "--roots", roots,
                       "--order-keys", other)
        check(rc == 1 and "order-backup.pub.pem não existe" in log and not os.path.exists(os.path.join(tmp, "falta")),
              "--order-keys sem uma das três é recusado, sem escrever nada")
        prod_roots = os.path.join(rel, "roots.pem")
        rc, log = pack(ROOT, os.path.join(tmp, "prod"), "--endpoint", "gw-v1.thingface.com:443", "--roots", prod_roots)
        check(rc == 0 and "(produção: gw-v1.thingface.com:443" in log, "a produção dada à mão também é dita produção")
        check(gen_of(os.path.join(tmp, "prod", "ThingFace"))[2] == gen, "e leva as chaves de ordens da produção")
        # F3 T4.6, answer 24 of 26/10: the production's package carries the owner key, the same in both headers
        prod_owner = [devui_trust.load_key(os.path.join(rel, "owner.pub.pem"), "posse")]
        check(pack_arduino.gen_owners(gen) == prod_owner
              and pack_arduino.local_owners(open(os.path.join(src, "devui_endpoint_local.h"),
                                                 encoding="ascii").read()) == prod_owner,
              "o pacote da produção leva a chave de posse no devui_trust_gen.h e no devui_endpoint_local.h")
        shutil.copytree(rel, os.path.join(tmp, "chaves2"))
        for a, b in zip(devui_trust.ROLES_KEYS, devui_trust.ROLES_KEYS[1:] + devui_trust.ROLES_KEYS[:1]):
            shutil.copy(os.path.join(rel, f"{a}.pub.pem"), os.path.join(tmp, "chaves2", f"{b}.pub.pem"))
        rc, log = pack(ROOT, os.path.join(tmp, "prod2"), "--endpoint", "gw-v1.thingface.com:443", "--roots", prod_roots,
                       "--order-keys", os.path.join(tmp, "chaves2"))
        # the release's roots are pinned (TM.8): the pinned check refuses the keys out of their roles first
        check(rc == 1 and ("a produção dada à mão leva as chaves de ordens" in log
                           or "não é a de produção fixada no SDK, com raízes de produção" in log),
              "a produção dada à mão com outras chaves de ordens é recusada")
        # the check of a package, on what was written: a header changed after the pack
        for what, old, new, expect in [
                ("o pacote da produção com outras chaves de ordens", None, None, "deve ter as raízes e as chaves"),
                ("um pacote com raízes e sem chaves de ordens", '"devui.trust.ord", 3,', '"devui.trust.ord", 0,',
                 "0 chave(s) de ordens, não as três"),
                ("o devui_trust_gen.h com outras raízes", "-----BEGIN CERTIFICATE-----\\n",
                 "-----BEGIN CERTIFICATE-----\\nAAAA", "não são as de src/devui_endpoint_local.h"),
                ("um pacote com raízes e sem o devui_trust_gen.h", "", None, "falta src/devui_trust_gen.h"),
                ("o pacote da produção sem a chave de posse no devui_trust_gen.h (o ESP32)",
                 '"devui.trust.own", 1,', '"devui.trust.own", 0,', "pacote da produção sem a chave de posse")]:
            d = os.path.join(tmp, "mexido")
            shutil.rmtree(d, ignore_errors=True)
            shutil.copytree(lib, d)
            p = os.path.join(d, "src", "devui_trust_gen.h")
            if old is None:  # the keys of another package
                shutil.copy(os.path.join(tmp, "self", "ThingFace", "src", "devui_trust_gen.h"), p)
            elif new is None:
                os.remove(p)
            else:
                body = open(p, encoding="utf-8").read()
                open(p, "w", encoding="utf-8", newline="\n").write(body.replace(old, new, 1))
            got = pack_arduino.package_problems(d)
            check(any(expect in g for g in got), f"reprova: {what}" + ("" if any(expect in g for g in got)
                                                                        else f"\n{got}"))
        # the same in the devui_endpoint_local.h (the ESP8266's), and a key there that is not the one of the ESP32
        for what, cut, expect in [
                ("o pacote da produção sem a chave de posse no devui_endpoint_local.h (o ESP8266)", True,
                 "pacote da produção sem a chave de posse"),
                ("as chaves de posse diferentes nos dois cabeçalhos", False, "não são as de src/devui_endpoint_local.h")]:
            d = os.path.join(tmp, "mexido")
            shutil.rmtree(d, ignore_errors=True)
            shutil.copytree(lib, d)
            p = os.path.join(d, "src", "devui_endpoint_local.h")
            body = open(p, encoding="ascii").read()
            m = re.search(r"^#define DEVUI_ENDPOINT_OWNER_KEYS_N .*\n#define DEVUI_ENDPOINT_OWNER_KEYS .*\n", body, re.M)
            check(m is not None, f"{what}: as linhas da chave de posse no devui_endpoint_local.h")
            if m is None:
                continue
            new = "" if cut else m.group(0).replace("{0x04, ", "{0x05, ", 1)
            open(p, "w", encoding="ascii", newline="\n").write(body.replace(m.group(0), new))
            got = pack_arduino.package_problems(d)
            check(any(expect in g for g in got), f"reprova: {what}" + ("" if any(expect in g for g in got)
                                                                        else f"\n{got}"))
        # a test package (no equality with the production's to catch it): a count of keys that is not 3 turns the
        # port's handler off (devui_order_keys.count == 3u), even with the three rows there (review of T0.4)
        d = os.path.join(tmp, "mexido")
        shutil.rmtree(d, ignore_errors=True)
        shutil.copytree(os.path.join(tmp, "test", "ThingFace"), d)
        p = os.path.join(d, "src", "devui_trust_gen.h")
        check(pack_arduino.package_problems(d, True) == [], "o pacote de teste, como saiu, passa")
        body = open(p, encoding="utf-8").read()
        open(p, "w", encoding="utf-8", newline="\n").write(body.replace('"devui.trust.ord", 3,',
                                                                        '"devui.trust.ord", 4,', 1))
        got = pack_arduino.package_problems(d, True)
        check(any("4 chave(s) de ordens, não as três" in g for g in got),
              "reprova: um pacote de teste com a contagem de chaves 4 (o porte desligaria o tratador)"
              + ("" if got else " (passou)"))
        # the build date: the Python rule is the cmake module's, and a date refused writes nothing
        epoch_rules(tmp)
        # F3 T4.6, answer 24 of 26/10: the production's package is the Arduino's release, and carries the owner key;
        # without owner.pub.pem in the production's keys folder the pack fails before writing anything, by hand too
        sdk = os.path.join(tmp, "sdk-sem-posse")
        copy_sdk(sdk)
        os.remove(os.path.join(sdk, "ports", "esp-idf", "devui", "trust", "release", "owner.pub.pem"))
        for what, extra in [("sem --endpoint", ()),
                            ("dada à mão", ("--endpoint", "gw-v1.thingface.com:443", "--roots", prod_roots))]:
            out = os.path.join(tmp, "sem-posse" + str(len(extra)))
            rc, log = pack(sdk, out, *extra)
            check(rc == 1 and "pacote da produção sem a chave de posse" in log and "owner.pub.pem" in log
                  and not os.path.exists(out),
                  f"reprova: o pacote da produção ({what}) sem a chave de posse, sem escrever nada"
                  + ("" if rc == 1 else f"\n{log}"))
        rc, log = pack(sdk, os.path.join(tmp, "sem-posse-teste"), "--endpoint", "10.0.0.1:19443", "--roots", roots)
        check(rc == 0, "o pacote de teste (--endpoint) sem a chave de posse passa" + ("" if rc == 0 else f"\n{log}"))
        rc, log = pack(ROOT, os.path.join(tmp, "data"), env=dict(os.environ, SOURCE_DATE_EPOCH="1700000000"))
        flat = " ".join(log.split())  # the cmake's message comes wrapped ("before\n  2024")
        check(rc == 1 and ("anterior a 2024" in flat or "before 2024" in flat), "uma data do build recusada reprova")
        check(not os.path.exists(os.path.join(tmp, "data")), "e nada é escrito (achado 1: sobrava um pacote sem examples/)")
        rc, log = pack(ROOT, os.path.join(tmp, "x"), "--endpoint", "10.0.0.1")
        check(rc == 2, "--endpoint sem --roots é recusado")
        rc, log = pack(ROOT, os.path.join(tmp, "y"), "--endpoint", "10.0.0.1", "--roots", roots)
        check(rc == 1 and "use HOST:PORT" in log, "--endpoint sem a porta é recusado")
        rc, log = pack(ROOT, os.path.join(tmp, "z"), "--endpoint", "10.0.0.1:65536", "--roots", roots)
        check(rc == 1 and "use HOST:PORT" in log, "--endpoint com a porta fora de 1..65535 é recusado")

        # the faults, each on its own copy of the SDK
        faults = [
            ("o esp_websocket_client vendorizado mudado",
             os.path.join("arduino", "third_party", "esp_websocket_client", "esp_websocket_client.c"),
             "#define WEBSOCKET_BUFFER_SIZE_BYTE      (1024)", "#define WEBSOCKET_BUFFER_SIZE_BYTE      (2048)",
             "não é o da origem"),
            ("a licença do vendorizado trocada no SOURCE",
             os.path.join("arduino", "third_party", "esp_websocket_client", "SOURCE"),
             "license: Apache-2.0", "license: MIT", "esperada Apache-2.0"),
            ("a versão do vendorizado diferente da fixada no IDF",
             os.path.join("examples", "hello", "components.pinned"),
             "espressif/esp_websocket_client 1.8.0", "espressif/esp_websocket_client 1.8.1", "components.pinned"),
            ("a versão do library.properties diferente da do SDK", os.path.join("arduino", "library.properties"),
             f"version={V}", f"version={V_OTHER}", "!= a do SDK"),
            ("um nome que começa com Arduino", os.path.join("arduino", "library.properties"),
             "name=ThingFace", "name=ArduinoThingFace", "não pode começar com"),
            ("um campo do library.properties faltando", os.path.join("arduino", "library.properties"),
             "includes=DevUI.h\n", "", "falta o campo includes"),
            ("a versão do library.json diferente da do SDK", os.path.join("arduino", "library.json"),
             f'"version": "{V}"', f'"version": "{V_OTHER}"', f"library.json: version {V_OTHER} != a do SDK"),
            ("o nome do library.json diferente do library.properties", os.path.join("arduino", "library.json"),
             '{\n  "name": "ThingFace"', '{\n  "name": "Thingface"', "library.json: name Thingface != ThingFace"),
            ("o library.json sem o framework arduino", os.path.join("arduino", "library.json"),
             '"frameworks": "arduino"', '"frameworks": "espidf"', "frameworks sem arduino"),
            ("o library.json sem o export (o PlatformIO tiraria extras/ e o web/)",
             os.path.join("arduino", "library.json"), '"export": {', '"x-export": {', "sem export.exclude"),
            ("o library.json sem o passo que gera o código do esquema", os.path.join("arduino", "library.json"),
             '"extraScript": "extras/devui/devui_schema_pio.py"', '"x": ""', "build.extraScript deve ser"),
            ("a CLI do passo fora do pacote", os.path.join("tools", "pack_arduino.py"),
             '    for path in cli_files():\n        copy(', '    for path in cli_files()[:-1]:\n        copy(',
             "falta extras/devui/devui_schema_pio.py"),
            ("o README fora do pacote", os.path.join("tools", "pack_arduino.py"),
             '    copy(os.path.join(ARDUINO, "README.md"), os.path.join(dest, "README.md"))\n', "",
             "falta README.md"),
            ("devui.h copiado para src/ (sobre o DevUI.h, onde a caixa não conta)",
             os.path.join("tools", "pack_arduino.py"),
             'copy(os.path.join(PORT, "include", "devui.h"), os.path.join(src, "devui", "devui.h"))',
             'copy(os.path.join(PORT, "include", "devui.h"), os.path.join(src, "devui", "devui.h"))\n'
             '    copy(os.path.join(PORT, "include", "devui.h"), os.path.join(src, "devui.h"))',
             "src/DevUI.h não é o de arduino/src" if os.path.normcase("A") == "a" else "dois nomes iguais sem caixa"),
            ("o devui.h gravado por cima do DevUI.h", os.path.join("tools", "pack_arduino.py"),
             '    copy(os.path.join(PORT, "devui_esp.c"),',
             '    copy(os.path.join(PORT, "include", "devui.h"), os.path.join(src, "DevUI.h"))\n'
             '    copy(os.path.join(PORT, "devui_esp.c"),', "src/DevUI.h não é o de arduino/src"),
            ("a tabela do pacote diferente da do SDK", os.path.join("tools", "pack_arduino.py"),
             '    copy(TABLE, os.path.join(dest, *TABLE_IN_PACKAGE.split("/")))',
             '    copy(TABLE, os.path.join(dest, *TABLE_IN_PACKAGE.split("/")))\n'
             '    open(os.path.join(dest, *TABLE_IN_PACKAGE.split("/")), "a").write("x, data, nvs, , 0x1000\\n")',
             "difere da tabela do SDK"),
            ("a tabela fora do pacote", os.path.join("tools", "pack_arduino.py"),
             '    copy(TABLE, os.path.join(dest, *TABLE_IN_PACKAGE.split("/")))\n', "", "falta extras/partitions.csv"),
            ("a tabela de 2 MB fora do pacote", os.path.join("tools", "pack_arduino.py"),
             '    copy(TABLE_2MB, os.path.join(dest, *TABLE_2MB_IN_PACKAGE.split("/")))\n', "",
             "falta extras/partitions-2mb.csv"),
            ("um exemplo sem a tabela na pasta (o core cairia na tabela padrão, sem devui)",
             os.path.join("tools", "pack_arduino.py"),
             '        copy(TABLE, os.path.join(dest, "examples", ex, "partitions.csv"))\n', "",
             "falta partitions.csv na pasta do sketch"),
            ("a tabela de um exemplo diferente da do SDK", os.path.join("tools", "pack_arduino.py"),
             '        copy(TABLE, os.path.join(dest, "examples", ex, "partitions.csv"))\n',
             '        copy(TABLE, os.path.join(dest, "examples", ex, "partitions.csv"))\n'
             '        open(os.path.join(dest, "examples", ex, "partitions.csv"), "a")'
             '.write("x, data, nvs, , 0x1000\\n")\n',
             "partitions.csv difere da tabela do SDK"),
            ("o código gerado do Casa diferente do que o esquema dá", os.path.join("tools", "pack_arduino.py"),
             "                f.write(text)\n", "                f.write(text + ' ')\n", "examples/Casa/casa.h: não é o que"),
            ("a cópia de um gêmeo do F2 diferente da do exemplo do ESP-IDF", os.path.join("tools", "pack_arduino.py"),
             "                copy(s, d)\n",
             "                copy(s, d)\n                open(d, 'a').write('/* x */\\n')\n",
             "não é o examples/comum/json_campos.c do SDK"),
            ("o library.properties sem o esp8266", os.path.join("arduino", "library.properties"),
             "architectures=esp32,esp8266", "architectures=esp32", "architectures sem esp8266"),
            ("o library.json sem o espressif8266", os.path.join("arduino", "library.json"),
             '"platforms": "espressif32, espressif8266"', '"platforms": "espressif32"', "platforms sem espressif8266"),
            ("o esp_err.h do pacote diferente do de arduino/compat", os.path.join("tools", "pack_arduino.py"),
             '        copy(os.path.join(ARDUINO, "compat", name), os.path.join(src, "devui", name))\n',
             '        copy(os.path.join(ARDUINO, "compat", name), os.path.join(src, "devui", name))\n'
             "        open(os.path.join(src, 'devui', name), 'a').write('/* x */\\n')\n",
             "src/devui/esp_err.h não é o de arduino/compat"),
            ("o cliente vendorizado como .c (o builder do ESP8266 o compilaria)",
             os.path.join("tools", "pack_arduino.py"),
             '    copy(os.path.join(WS, "esp_websocket_client.c"), os.path.join(src, *WS_SOURCE.split("/")))\n',
             '    copy(os.path.join(WS, "esp_websocket_client.c"), os.path.join(src, *WS_SOURCE.split("/")))\n'
             '    copy(os.path.join(WS, "esp_websocket_client.c"), '
             'os.path.join(src, "esp_websocket_client", "esp_websocket_client.c"))\n',
             "o builder do ESP8266 o compilaria"),
            ("um cabeçalho do porte do ESP8266 fora do pacote (só o build do ESP8266 quebraria)",
             os.path.join("tools", "pack_arduino.py"), '"devui_8266_store.h", ', "", "fora do SHELL"),
            ("um endpoint de teste num pacote sem --endpoint (que é o da produção)",
             os.path.join("tools", "pack_arduino.py"),
             "    local = endpoint_text(endpoint, read_roots(roots), order_keys)\n",
             "    local = endpoint_text('10.0.0.1:19443', read_roots(roots), order_keys)\n", "deve ser o da produção"),
            ("o pacote sem o endpoint e as raízes (o de antes de 24/10: a placa ficava sem raízes)",
             os.path.join("tools", "pack_arduino.py"),
             '    with open(os.path.join(src, LOCAL), "w", encoding="ascii", newline="\\n") as f:\n        f.write(local)\n',
             "", "falta src/devui_endpoint_local.h"),
            # P87 (T42.2, T43.2): the firmware update in the package
            ("o devui_esp_fw.h fora do pacote (o devui_esp.c.inc o inclui: o ESP32 não compilaria)",
             os.path.join("tools", "pack_arduino.py"), 'PORT_INCLUDES = ["devui_esp_fw.h", "devui_esp_net.h"]',
             "PORT_INCLUDES = []",
             "falta src/devui/devui_esp_fw.h"),
            ("um arquivo do devui_ota diferente do componente (o Monocypher mudado)",
             os.path.join("tools", "pack_arduino.py"),
             'copy(os.path.join(OTA, *rel.split("/")), os.path.join(src, "devui", place))',
             'copy(os.path.join(OTA, *rel.split("/")), os.path.join(src, "devui", place)); '
             'open(os.path.join(src, "devui", place), "a").write("/* x */")',
             "difere do ports/esp-idf/devui_ota/monocypher/monocypher.c em mais que as linhas"),
            ("um valor de uma tabela do Monocypher trocado no pacote", os.path.join("tools", "pack_arduino.py"),
             "            f.write(monocypher_swap(rel, data))\n",
             '            f.write(monocypher_swap(rel, data).replace(b"{{25967493,", b"{{25967494,"))\n',
             "difere do ports/esp-idf/devui_ota/monocypher/monocypher.c em mais que as linhas"),
            ("as tabelas do Monocypher na RAM do ESP8266 (o pacote sem as linhas trocadas)",
             os.path.join("tools", "pack_arduino.py"),
             "            f.write(monocypher_swap(rel, data))\n", "            f.write(data)\n",
             "src/devui/monocypher-ed25519.c: as constantes da assinatura ficariam na RAM do ESP8266"),
            ("o Monocypher do repositório mudado (o do autor é o que vale)",
             os.path.join("ports", "esp-idf", "devui_ota", "monocypher", "monocypher-ed25519.c"),
             "0x428a2f98d728ae22", "0x428a2f98d728ae23",
             "ports/esp-idf/devui_ota/monocypher/monocypher-ed25519.c não é o que o autor publicou"),
            ("o cabeçalho do atributo fora do pacote (o Monocypher não compilaria)",
             os.path.join("tools", "pack_arduino.py"), ', "devui_monocypher_flash.h"]', "]",
             "falta src/devui/devui_monocypher_flash.h"),
            ("o porte do OTA do ESP-IDF como .c (o builder do ESP8266 o compilaria)",
             os.path.join("tools", "pack_arduino.py"), '"devui_ota_esp.c": "devui_ota_esp.c.inc"',
             '"devui_ota_esp.c": "devui_ota_esp.c"', "devui_ota_esp.c como .c"),
            # the files sent to the cloud (1.14.0): the component devui_file in the package
            ("um arquivo do devui_file diferente do componente",
             os.path.join("tools", "pack_arduino.py"),
             'copy(os.path.join(FILE, *rel.split("/")), os.path.join(src, "devui", place))',
             'copy(os.path.join(FILE, *rel.split("/")), os.path.join(src, "devui", place)); '
             'open(os.path.join(src, "devui", place), "a").write("/* x */")',
             "não é o ports/esp-idf/devui_file/include/devui_file.h"),
            ("o envio de arquivos do ESP-IDF como .c (o builder do ESP8266 o compilaria)",
             os.path.join("tools", "pack_arduino.py"), '"devui_file.c": "devui_file.c.inc"',
             '"devui_file.c": "devui_file.c"', "devui_file.c como .c"),
            ("o embrulho do envio de arquivos fora do pacote", os.path.join("tools", "pack_arduino.py"),
             ' "devui_file_arduino.c",', "", "arduino/src/devui_file_arduino.c fora do SHELL"),
            ("o porte do OTA do ESP8266 fora do pacote", os.path.join("tools", "pack_arduino.py"),
             ', "devui_8266_ota.cpp"]', "]", "arduino/src/devui_8266_ota.cpp fora do SHELL"),
            ("uma sigla do planejamento no NOTICE do pacote (texto público)", os.path.join("tools", "pack_arduino.py"),
             "the Ed25519 of the firmware update, by", "the Ed25519 of the firmware update (P87), by",
             "NOTICE com sigla interna (P87)"),
            ("uma sigla do planejamento no README de um exemplo (texto público)",
             os.path.join("arduino", "examples", "Ota", "README.md"), "antes da frota.", "antes da frota (D-OTA15).",
             "examples/Ota/README.md com sigla interna (D-OTA15)"),
            # F3 T0.4: the TRUST_ORDER handler in the package
            ("um pacote com raízes e sem o devui_trust_gen.h (o tratador ficaria desligado)",
             os.path.join("tools", "pack_arduino.py"),
             '    with open(os.path.join(src, TRUST_GEN), "w", encoding="utf-8", newline="\\n") as f:\n'
             "        f.write(trust)\n", "", "tem raízes e falta src/devui_trust_gen.h"),
            ("um pacote com raízes e sem as chaves de ordens", os.path.join("tools", "pack_arduino.py"),
             "    trust = trust_text(roots, order_keys)\n", "    trust = trust_text(roots, None)\n",
             # the production's roots are pinned since the TM.8: the pinned check says it first
             "raízes de produção sem as três chaves de ordens de produção"),
            ("o devui_arduino.h sem ligar o DEVUI_TRUST_GEN", os.path.join("arduino", "src", "devui_arduino.h"),
             "#define DEVUI_TRUST_GEN 1", "#define DEVUI_TRUST_GEN_NAO 1", "não liga DEVUI_TRUST_GEN"),
            # the production's package (the release's roots, pinned since the TM.8) with the staging order keys
            ("raízes fixadas como produção com as chaves de ordens de staging", os.path.join("tools", "pack_arduino.py"),
             "PRODUCTION_ORDER_KEYS = os.path.dirname(PRODUCTION_ROOTS)\n",
             'PRODUCTION_ORDER_KEYS = os.path.join(PORT, "trust", "staging")\n',
             "não é a de produção fixada no SDK, com raízes de produção"),
        ]
        for n, (what, path, old, new, expect) in enumerate(faults):
            sdk = os.path.join(tmp, f"sdk{n}")
            copy_sdk(sdk)
            edit(os.path.join(sdk, path), old, new)
            rc, log = pack(sdk, os.path.join(tmp, f"out{n}"))
            check(rc == 1 and expect in log, f"reprova: {what}" + ("" if rc == 1 and expect in log else f"\n{log}"))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("tudo certo" if failures == 0 else f"{failures} falhas")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

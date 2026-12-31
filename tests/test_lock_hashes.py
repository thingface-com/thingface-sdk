#!/usr/bin/env python3
"""Tests of tools/lock_hashes.py (T45.5 of the OTA, 16/11/2026), with the IDF's python (the idf_component_manager):

- the repository's locks are the ones the build would write (--check, exit 0);
- in a temporary root with one example (main and the SDK's devui as EXTRA_COMPONENT_DIRS), a new version in the SDK's
  manifest makes --check fail (the defect of 15/11: the bump changed the hash and nothing rewrote it); the rewrite
  makes it pass again and changes only the manifest_hash line, keeping the file's line ends;
- a manifest in main changes the hash, and one in components/ too (the order of components_of).

Without a python that has the build's version of the manager, exit 77 (ctest's SKIP_RETURN_CODE), saying why: the CI and
the VM's ctest have none."""

import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import bump_version  # noqa: E402

PY, WHY = bump_version.idf_python()
TOOL = os.path.join(ROOT, "tools", "lock_hashes.py")


def run(*args, root=None):
    a = [PY, TOOL, *args] + (["--root", root] if root else [])
    r = subprocess.run(a, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return r.returncode, r.stdout + r.stderr


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    if PY is None:
        print(f"test_lock_hashes: pulado: {WHY}")
        return 77
    fails = []

    def check(cond, what):
        print(("ok    " if cond else "FALHA ") + what)
        if not cond:
            fails.append(what)

    rc, out = run("--check")
    check(rc == 0, f"os locks do repositório conferem com o build ({out.strip().splitlines()[-1] if out.strip() else ''})")

    with tempfile.TemporaryDirectory() as t:
        ex = os.path.join(t, "examples", "x")
        os.makedirs(os.path.join(ex, "main"))
        dev = os.path.join(t, "ports", "esp-idf", "devui")
        os.makedirs(dev)
        shutil.copy(os.path.join(ROOT, "ports", "esp-idf", "devui", "idf_component.yml"), dev)
        open(os.path.join(dev, "CMakeLists.txt"), "w").write("idf_component_register()\n")
        open(os.path.join(ex, "main", "CMakeLists.txt"), "w").write("idf_component_register()\n")
        open(os.path.join(ex, "CMakeLists.txt"), "w").write(
            'cmake_minimum_required(VERSION 3.16)\nset(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../ports/esp-idf")\n')
        lock = os.path.join(ex, "dependencies.lock.esp32")
        body = "dependencies:\r\n  idf:\r\n    version: 5.5.5\r\ndirect_dependencies:\r\n- idf\r\nmanifest_hash: " + "0" * 64 + "\r\ntarget: esp32\r\nversion: 2.0.0\r\n"
        open(lock, "wb").write(body.encode())

        rc, _ = run("--check", root=t)
        check(rc == 1, "o hash velho reprova no --check")
        rc, out = run(root=t)
        check(rc == 0 and "1 refeitos" in out, f"a reescrita refaz um lock ({out.strip()})")
        new = open(lock, "rb").read().decode()
        check(run("--check", root=t)[0] == 0, "depois da reescrita, o --check passa")
        check(new.replace(new.split("manifest_hash: ")[1][:64], "0" * 64) == body, "só a linha do manifest_hash mudou, com o CRLF")
        h1 = new.split("manifest_hash: ")[1][:64]

        # a versão nova do SDK muda o hash: o defeito de 15/11
        m = os.path.join(dev, "idf_component.yml")
        y = open(m, encoding="utf-8").read()
        import re
        y2 = re.sub(r'(?m)^version: "?([0-9.]+)"?', 'version: "9.9.9"', y, count=1)
        check(y2 != y, "a versão do manifesto do devui trocada na cópia")
        open(m, "w", encoding="utf-8").write(y2)
        check(run("--check", root=t)[0] == 1, "com a versão nova no manifesto do SDK, o --check reprova")
        run(root=t)
        h2 = open(lock, "rb").read().decode().split("manifest_hash: ")[1][:64]
        check(h2 != h1, "e a reescrita dá outro hash")

        # um manifesto no main entra, e um em components/ também
        open(os.path.join(ex, "main", "idf_component.yml"), "w").write("description: teste\n")
        check(run("--check", root=t)[0] == 1, "o manifesto do main entra no hash")
        run(root=t)
        c = os.path.join(ex, "components", "extra")
        os.makedirs(c)
        open(os.path.join(c, "CMakeLists.txt"), "w").write("idf_component_register()\n")
        open(os.path.join(c, "idf_component.yml"), "w").write("description: extra\n")
        check(run("--check", root=t)[0] == 1, "o manifesto de components/ entra no hash")

    print(f"test_lock_hashes: {'FALHOU: ' + str(len(fails)) if fails else 'tudo ok'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())

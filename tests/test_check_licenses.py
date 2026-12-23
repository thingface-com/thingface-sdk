#!/usr/bin/env python3
"""Tests of tools/check_licenses.py (F2 T16.1): the SDK passes as it is, and a file under a copyleft licence of the GNU
family planted in a copy of it fails, in each of the forms the check exists for. The planted texts are put together
at run time, so this file does not match the check itself."""

import io
import os
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import check_licenses  # noqa: E402

G = "G" + "PL"
GENERAL = "General " + "Public License"
NL = "\n"
NUL = b"\x00"


def zipped(name, content):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr(name, content)
    return out.getvalue()


def tar_gz(name, content):
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w:gz") as t:
        info = tarfile.TarInfo(name)
        info.size = len(content)
        t.addfile(info, io.BytesIO(content))
    return out.getvalue()


SPDX_C = "// SPDX-License-Identifier: " + G + "-3.0-or-later" + NL + "int x;" + NL
# (where it is planted, what it holds, the rule that must catch it): each one alone must fail, by that rule
PLANTS = [
    ("core/src/planted.c", "// SPDX-License-Identifier: " + G + "-3.0-or-later" + NL + "int x;" + NL, "SPDX"),
    ("ports/esp-idf/devui/planted.h", "/* SPDX-License-Identifier: MIT OR L" + G + "-2.1-only */" + NL, "SPDX"),
    ("tools/planted.py", "# This program is free software: you can redistribute it under the terms of the GNU" + NL
     + "# General" + NL + "# Public License as published by the Free Software Foundation." + NL, "nome da licença"),
    ("examples/led/main/planted.c", " * GNU Affero General Public" + NL + " * License" + NL, "nome da licença"),
    ("README.planted.md", "Licensed under " + G + "v3." + NL, "identificador"),
    ("examples/led/web/planted.js", "/* ESP-" + "DASH Lite */ const x = 1;" + NL, "obra conhecida"),
    ("ports/esp-idf/devui/adapter.cpp", '#include "ESPD' + 'ash.h"' + NL, "obra conhecida"),
    ("ports/esp-idf/devui/front.cpp", "const uint8_t DASH" + "_HTML[2] = {31, 139};" + NL, "obra conhecida"),
    ("examples/led/main/planted.bin", NUL + b"\x01\x02" + GENERAL.encode() + NUL, "nome da licença"),
    ("examples/led/main/spdx.bin", NUL + b"SPDX-License-Identifier: A" + G.encode() + b"-3.0" + NUL, "SPDX"),
    # a text saved as UTF-16 (the "Unicode" of Windows editors), with its BOM, and the name among the UTF-16 strings
    # of a binary (the version resources of a Windows executable)
    ("tools/planted16.h", ("\ufeff" + SPDX_C).encode("utf-16-le"), "SPDX"),
    ("tools/planted16be.txt", ("\ufeff/* L" + G + "v2.1 */" + NL).encode("utf-16-be"), "identificador"),
    ("tools/planted.dll", b"MZ" + NUL * 3 + ("GNU " + GENERAL).encode("utf-16-le") + NUL, "nome da licença"),
    # inside an archive: deflated, so the bytes of the file say nothing; and a tar.gz of a library with its LICENSE
    ("tools/vendor.zip", zipped("dash/src/dash.c", SPDX_C), "SPDX"),
    ("ports/esp-idf/lib.tar.gz", tar_gz("lib/LICENSE", ("GNU " + GENERAL + NL).encode()), "nome da licença"),
    # the name split across two C string literals (a notice the firmware prints)
    ("ports/esp-idf/devui/notice.c", 'const char *n = "GNU General "' + NL + '    "Public License v3";' + NL,
     "nome da licença"),
    # the SPDX identifiers are case-insensitive: a manifest written in lower case
    ("examples/led/web/package.json", '{"license": "' + G.lower() + '-3.0"}' + NL, "identificador"),
]

failures = 0
sys.stdout.reconfigure(errors="backslashreplace")  # a finding the console's code page cannot show


def check(cond, what):
    global failures
    if not cond:
        failures += 1
        print("FALHOU:", what)


BASE = check_licenses.EXCEPTIONS  # the texts of the MPL-2.0, which stay in every copy


def copy_sdk():
    d = tempfile.mkdtemp()
    dest = os.path.join(d, "sdk")
    shutil.copytree(ROOT, dest, ignore=shutil.ignore_patterns(*check_licenses.SKIP_DIRS, *check_licenses.SKIP_GLOBS))
    return d, dest


def remove_tree(path):
    for top, _, files in os.walk(path):  # git's objects are read-only, and Windows does not delete those
        for name in files:
            os.chmod(os.path.join(top, name), stat.S_IREAD | stat.S_IWRITE)
    shutil.rmtree(path)


def plant(dest, rel, content):
    path = os.path.join(dest, *rel.split("/"))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(content if isinstance(content, bytes) else content.encode("utf-8"))
    return path


def skipped_dirs():
    for skipped in ("build/esp32s3/x.c", "examples/led/managed_components/foo/x.c", "bindings/rust/gen/target/x.c",
                    "examples/rust/.embuild/espressif/esp-idf/x.c",
                    # the suite's gcc and clang builds in the same copy (the VM's, without .git): the second run reads
                    # the first one's log, where a test's output may quote a licence (decision 25 of 18/10)
                    "build-gcc/Testing/Temporary/LastTest.log", "build-clang/tests/x.c",
                    "examples/led/build_esp32s3/x.c"):
        path = plant(dest, skipped, SPDX_C)
        check(check_licenses.check(dest, BASE)[1] == [], f"{skipped} fica de fora")
        os.remove(path)
    # the control: the same file outside a build's folder fails, also in a folder whose name only starts alike
    for read in ("examples/led/components/foo/x.c", "Testing/Temporary/LastTest.log", "tools/builder/x.c",
                 "core/rebuild-gcc/x.c"):
        path = plant(dest, read, SPDX_C)
        problems = check_licenses.check(dest, BASE)[1]
        check(problems and all(p.startswith(read + ":") for p in problems), f"{read} é lido: {problems}")
        os.remove(path)


def symlink_outside():
    """Where the platform does not let a test make a link (Windows without the privilege), the link is a file that
    os.path reports as one, pointing outside."""
    outside = plant(d, "fora/dash.cpp", SPDX_C)
    rel = "ports/esp-idf/devui/dash.cpp"
    link = os.path.join(dest, *rel.split("/"))
    saved = os.path.islink, os.path.realpath
    try:
        os.symlink(outside, link)
    except OSError:
        plant(dest, rel, "../../../../fora/dash.cpp")
        os.path.islink = lambda p: os.path.abspath(p) == os.path.abspath(link) or saved[0](p)
        os.path.realpath = lambda p, **k: outside if os.path.abspath(p) == os.path.abspath(link) else saved[1](p, **k)
    try:
        problems = check_licenses.check(dest, BASE)[1]
    finally:
        os.path.islink, os.path.realpath = saved
        os.remove(link)
    check(problems and all(p.startswith(rel + ":") for p in problems) and any("link" in p for p in problems),
          f"um link para fora do SDK reprova: {problems}")


# the SDK as it is passes, having read its files (this one and the check's own source among them)
count, problems = check_licenses.check(ROOT, BASE)
check(problems == [], f"o SDK limpo passa: {problems}")
check(count > 50, f"o SDK limpo foi lido ({count} arquivos)")
r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "check_licenses.py")], capture_output=True)
check(r.returncode == 0, f"a linha de comando passa no SDK limpo (saída {r.returncode})")

d, dest = copy_sdk()
try:
    check(check_licenses.check(dest, BASE)[1] == [], "a cópia limpa passa")
    # each plant alone fails, the finding names its file, and the rule it exists for is the one that catches it
    for rel, content, rule in PLANTS:
        path = plant(dest, rel, content)
        problems = check_licenses.check(dest, BASE)[1]
        check(problems and all(p.startswith((rel + ":", rel + "!")) for p in problems),
              f"{rel} reprova sozinho: {problems}")
        check(any(f": {rule}" in p for p in problems), f"{rel} reprova pela regra {rule!r}: {problems}")
        os.remove(path)
    # the command line fails too
    plant(dest, PLANTS[0][0], PLANTS[0][1])
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "check_licenses.py"), dest], capture_output=True)
    check(r.returncode == 1, f"a linha de comando reprova o plantado (saída {r.returncode})")
    # an explicit exception lets that file through; a stale one fails
    check(check_licenses.check(dest, {**BASE, PLANTS[0][0]: "teste"})[1] == [], "a exceção explícita deixa passar")
    other = plant(dest, PLANTS[1][0], PLANTS[1][1])
    problems = check_licenses.check(dest, {**BASE, PLANTS[0][0]: "teste"})[1]
    check(problems and all(p.startswith(PLANTS[1][0] + ":") for p in problems),
          f"a exceção vale só para o seu arquivo: {problems}")
    os.remove(other)
    os.remove(os.path.join(dest, *PLANTS[0][0].split("/")))
    problems = check_licenses.check(dest, {**BASE, PLANTS[0][0]: "teste"})[1]
    check(any("exceção sem achado" in p for p in problems), f"a exceção velha reprova: {problems}")
    # build outputs and fetched components are not read; the same file next to them is
    skipped_dirs()
    # words that only look alike pass: the three letters inside an identifier
    path = plant(dest, "core/src/alike.c", "#define REG_" + G + "EN 1" + NL + "int x" + G + "_count;" + NL)
    check(check_licenses.check(dest, BASE)[1] == [], "identificadores parecidos passam")
    os.remove(path)
    # in a binary, the three letters alone are chance, not a licence (in a text they fail: README.planted.md)
    path = plant(dest, "examples/led/main/noise.bin", NUL + b"\x07 " + G.encode() + b" \x07" + NUL)
    check(check_licenses.check(dest, BASE)[1] == [], "as três letras soltas num binário passam")
    os.remove(path)
    # an archive that does not open is not taken as clean
    path = plant(dest, "tools/broken.zip", b"PK\x03\x04" + NUL * 40)
    problems = check_licenses.check(dest, BASE)[1]
    check(problems and all(p.startswith("tools/broken.zip") for p in problems),
          f"o arquivo compactado ilegível reprova: {problems}")
    os.remove(path)
    # a symbolic link to a file outside the SDK: the repository keeps only the link, the build takes what it points to
    symlink_outside()
    # the command line: a file with many findings shows a few and the count, and the way out is said
    path = plant(dest, "LICENSE.planted", ("GNU " + GENERAL + NL) * 30)
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "check_licenses.py"), dest], capture_output=True,
                       env=dict(os.environ, PYTHONIOENCODING="utf-8"))
    out = r.stdout.decode("utf-8", "replace")
    check(r.returncode == 1 and out.count("LICENSE.planted:") <= 6, f"a saída resume os achados de um arquivo: {out}")
    check("EXCEPTIONS" in out and "fora do SDK" in out, f"a saída diz como resolver: {out}")
    os.remove(path)
    # the third-party code (THIRD_PARTY, P87): Monocypher named in the NOTICE with its licence and folder, and its
    # licence beside it; the controls take each one away
    check(check_licenses.third_party_problems(dest, check_licenses.walk(dest)[0]) == [], "o Monocypher está no NOTICE")
    notice = os.path.join(dest, "NOTICE")
    with open(notice, encoding="utf-8") as f:
        kept = f.read()
    for word in ("Monocypher 4.0.2", "CC0-1.0", "ports/esp-idf/devui_ota/monocypher/"):
        with open(notice, "w", encoding="utf-8") as f:
            f.write(kept.replace(word, "x"))
        problems = check_licenses.check(dest, BASE)[1]
        check(any(p.startswith("NOTICE:") and word in p for p in problems), f"o NOTICE sem {word} reprova: {problems}")
    with open(notice, "w", encoding="utf-8") as f:
        f.write(kept)
    lic = os.path.join(dest, "ports", "esp-idf", "devui_ota", "monocypher", "LICENCE.md")
    os.rename(lic, lic + ".x")
    problems = check_licenses.check(dest, BASE)[1]
    check(any("sem o arquivo de licença LICENCE.md" in p for p in problems), f"sem o LICENCE.md reprova: {problems}")
    os.rename(lic + ".x", lic)
    # a folder with nothing to read fails
    empty = os.path.join(d, "vazio")
    os.makedirs(empty)
    check(any("nenhum arquivo" in p for p in check_licenses.check(empty, BASE)[1]), "a pasta vazia reprova")
    # in a git repository, what git would keep is read even inside a folder named like a build's: a new file under a
    # target/ that no .gitignore covers, and a component called build added on purpose
    git = ["git", "-C", dest, "-c", "core.autocrlf=false"]
    r = subprocess.run(git + ["init", "-q"], capture_output=True)
    check(r.returncode == 0, f"git init na cópia: {r.stderr}")
    check(check_licenses.check(dest, BASE)[1] == [], "a cópia limpa passa, com git")
    skipped_dirs()
    path = plant(dest, "core/target/x.c", SPDX_C)
    problems = check_licenses.check(dest, BASE)[1]
    check(problems and all(p.startswith("core/target/x.c:") for p in problems),
          f"git: um target/ que nenhum .gitignore cobre é lido: {problems}")
    os.remove(path)
    path = plant(dest, "examples/led/components/build/x.c", SPDX_C)
    check(check_licenses.check(dest, BASE)[1] == [], "git: build/ ignorado e não adicionado fica de fora")
    subprocess.run(git + ["add", "-f", "examples/led/components/build/x.c"], capture_output=True)
    problems = check_licenses.check(dest, BASE)[1]
    check(problems and all(p.startswith("examples/led/components/build/x.c:") for p in problems),
          f"git: um componente chamado build, adicionado, é lido: {problems}")
    subprocess.run(git + ["rm", "-q", "--cached", "examples/led/components/build/x.c"], capture_output=True)
    os.remove(path)
    # a repository git cannot read is not taken as clean (without git, a build/ folder would hide what it holds)
    broken = os.path.join(d, "quebrado")
    plant(broken, "core/x.c", "int x;" + NL)
    plant(broken, ".git", "gitdir: " + os.path.join(d, "nao-existe") + NL)
    check(any(": git " in p for p in check_licenses.check(broken, BASE)[1]), "um .git que o git não lê reprova")
finally:
    remove_tree(d)

print("ok" if failures == 0 else f"{failures} falhas")
sys.exit(1 if failures else 0)

#!/usr/bin/env python3
"""The clock floor's start (cmake/DevuiBuildEpoch.cmake, F1 T2.12, decision of 15/10): the build date is the SDK's
newest commit; an explicit SOURCE_DATE_EPOCH more than a day after it is refused, and the PC's clock is used only with
no commit date (a date in the future would put every device's floor ahead of every legitimate certificate).

    python tests/test_build_epoch.py <cmake>

Each case runs the module in script mode against a git repository of its own, with a commit of a known date, so the
test does not depend on the SDK's checkout (tools/mutate.py copies it without .git)."""

import os
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
MODULE = os.path.join(os.path.dirname(HERE), "cmake", "DevuiBuildEpoch.cmake")
DAY = 86400
COMMIT = 1792022400  # 2026-10-15 00:00:00 UTC

failures = 0


def check(cond, what):
    global failures
    print(("ok      " if cond else "FALHOU  ") + what)
    if not cond:
        failures += 1


def repo(path, when):
    os.makedirs(path)
    env = dict(os.environ, GIT_AUTHOR_DATE=f"@{when} +0000", GIT_COMMITTER_DATE=f"@{when} +0000")
    git = ["git", "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false", "-C", path]
    subprocess.run(git + ["init", "-q"], check=True)
    with open(os.path.join(path, "f.txt"), "w") as f:
        f.write("x\n")
    subprocess.run(git + ["add", "f.txt"], check=True)
    subprocess.run(git + ["commit", "-q", "-m", "c"], check=True, env=env)


def run(cmake, sdk, sde):
    env = dict(os.environ)
    env.pop("SOURCE_DATE_EPOCH", None)
    if sde is not None:
        env["SOURCE_DATE_EPOCH"] = str(sde)
    r = subprocess.run([cmake, f"-DDEVUI_SDK_DIR={sdk}", "-P", MODULE], capture_output=True, text=True, env=env)
    out = " ".join((r.stdout + r.stderr).split())  # CMake wraps its error messages at its own width
    epoch = None
    for word in out.split():
        if word.startswith("DEVUI_BUILD_EPOCH="):
            epoch = int(word.split("=", 1)[1])
    return r.returncode, epoch, out


def main(cmake):
    tmp = tempfile.mkdtemp(prefix="devui-epoch-")
    try:
        sdk = os.path.join(tmp, "sdk")
        repo(sdk, COMMIT)

        # with no SOURCE_DATE_EPOCH, the commit's date, whatever the PC's clock says
        rc, e, out = run(cmake, sdk, None)
        check(rc == 0 and e == COMMIT, f"sem SOURCE_DATE_EPOCH: a data do commit ({e})")
        old = os.path.join(tmp, "old")
        repo(old, int(time.time()) - 400 * DAY)
        rc, e, out = run(cmake, old, None)
        check(rc == 0 and e is not None and e < time.time() - 399 * DAY,
              "sem SOURCE_DATE_EPOCH, um SDK de 400 dias atrás (o main de ontem, um bisect): passa, com a data dele")

        # with SOURCE_DATE_EPOCH, at most a day after the commit
        rc, e, out = run(cmake, sdk, COMMIT)
        check(rc == 0 and e == COMMIT, "SOURCE_DATE_EPOCH = a data do commit: passa")
        rc, e, out = run(cmake, sdk, COMMIT + DAY)
        check(rc == 0 and e == COMMIT + DAY, "SOURCE_DATE_EPOCH 1 dia exato depois do commit: passa (a borda)")
        rc, e, out = run(cmake, sdk, COMMIT + DAY + 1)
        check(rc != 0 and e is None, "SOURCE_DATE_EPOCH 1 dia + 1 s depois do commit: o build reprova")
        check("SOURCE_DATE_EPOCH=1792108801 is 86401 s" in out, "a mensagem diz a data e quanto à frente")
        rc, e, out = run(cmake, sdk, COMMIT + 400 * DAY)
        check(rc != 0, "SOURCE_DATE_EPOCH 400 dias à frente: o build reprova")
        rc, e, out = run(cmake, sdk, COMMIT - 30 * DAY)
        check(rc == 0 and e == COMMIT - 30 * DAY, "SOURCE_DATE_EPOCH antes do commit: passa (o piso só fica mais baixo)")
        # CMake gives "-5" on Linux and "0" on Windows, silently: a floor in 1970 would never rise again
        rc, e, out = run(cmake, sdk, -5)
        check(rc != 0 and "unreadable or before 2024" in out, "SOURCE_DATE_EPOCH negativo: o build reprova")
        # CMake gives "" on Windows (the readability check) and the year 5138 on Linux (more than a day ahead)
        rc, e, out = run(cmake, sdk, 99999999999)
        check(rc != 0 and e is None, "SOURCE_DATE_EPOCH no ano 5138: o build reprova")
        rc, e, out = run(cmake, sdk, 1704067199)
        check(rc != 0 and "before 2024" in out, "SOURCE_DATE_EPOCH antes de 2024: o build reprova")
        rc, e, out = run(cmake, sdk, 1704067200)
        check(rc == 0 and e == 1704067200, "SOURCE_DATE_EPOCH em 2024-01-01 00:00: passa (a borda)")

        # no commit date (the package of the Registry): the PC's clock, with the line saying so, or SOURCE_DATE_EPOCH
        loose = os.path.join(tmp, "loose")
        os.makedirs(loose)
        now = int(time.time())
        rc, e, out = run(cmake, loose, None)
        check(rc == 0 and e is not None and abs(e - now) < 120 and "comes from the PC's clock" in out,
              f"fora do git: o relógio do PC, com o aviso ({e})")
        rc, e, out = run(cmake, loose, COMMIT + 400 * DAY)
        check(rc == 0 and e == COMMIT + 400 * DAY, "fora do git, SOURCE_DATE_EPOCH: vale, sem commit para comparar")
        rc, e, out = run(cmake, loose, 1704067199)
        check(rc != 0 and "before 2024" in out, "fora do git, antes de 2024: o build reprova")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"{failures} falha(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(2)
    sys.exit(main(sys.argv[1]))

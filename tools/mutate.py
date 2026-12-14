#!/usr/bin/env python3
"""Applies each mutation of tests/mutations.txt to a copy of the SDK, builds it and runs every test (ctest).

Every mutation must be killed (some test fails). A survivor means a rule without a test watching it.
Usage: python3 tools/mutate.py [build options passed to cmake, e.g. -DCMAKE_C_COMPILER=clang]
MUT_LINES=76,77 runs only those lines of the file.
Exit code: 0 when all mutations are killed and the unmutated copy passes.
"""

import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def load():
    only = {int(x) for x in os.environ.get("MUT_LINES", "").split(",") if x.strip()}
    out = []
    with open(os.path.join(ROOT, "tests", "mutations.txt"), encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line.strip() or line.lstrip().startswith("#") or (only and n not in only):
                continue
            path, rest = line.split(" :: ", 1)
            old, new = rest.split(" ==> ", 1)
            out.append((n, path, old, new))
    return out


def run_vectors(src, extra):
    build = os.path.join(src, "build")
    # Mutations like "if (0)" leave a helper unused; -Werror would refuse to build them, so warnings stay warnings.
    cfg = subprocess.run(["cmake", "-S", src, "-B", build, "-DCMAKE_BUILD_TYPE=Debug", "-DDEVUI_WERROR=OFF", *extra],
                         capture_output=True, text=True)
    if cfg.returncode != 0:
        return "configure", cfg.stdout + cfg.stderr
    b = subprocess.run(["cmake", "--build", build, "--parallel"], capture_output=True, text=True)
    if b.returncode != 0:
        return "build", b.stdout + b.stderr
    r = subprocess.run(["ctest", "--test-dir", build, "--output-on-failure"], capture_output=True, text=True)
    return ("pass" if r.returncode == 0 else "fail"), r.stdout + r.stderr


def main():
    extra = sys.argv[1:]
    muts = load()
    tmp = tempfile.mkdtemp(prefix="devui-mut-")
    try:
        base = os.path.join(tmp, "base")
        shutil.copytree(ROOT, base, ignore=shutil.ignore_patterns("build", ".git"))
        status, log = run_vectors(base, extra)
        if status != "pass":
            print("a cópia sem mutação não passa nos testes:", status)
            print(log[-2000:])
            return 1
        survivors, broken = [], []
        for n, path, old, new in muts:
            src = os.path.join(tmp, f"m{n}")
            shutil.copytree(base, src, ignore=shutil.ignore_patterns("build"))
            fp = os.path.join(src, path)
            text = open(fp, encoding="utf-8").read()
            count = text.count(old)
            if count != 1:
                broken.append((n, f"o trecho aparece {count} vezes em {path}"))
                continue
            open(fp, "w", encoding="utf-8", newline="\n").write(text.replace(old, new))
            status, log = run_vectors(src, extra)
            shutil.rmtree(src, ignore_errors=True)
            if status == "pass":
                survivors.append((n, path, old, new))
                verdict = "SOBREVIVEU"
            elif status == "fail":
                verdict = "morta"
            else:
                broken.append((n, f"não compila ({status})"))
                verdict = "não compila"
            print(f"linha {n}: {verdict}: {old[:70]}")
        print(f"\n{len(muts)} mutações: {len(muts) - len(survivors) - len(broken)} mortas, "
              f"{len(survivors)} sobreviventes, {len(broken)} inválidas")
        for n, why in broken:
            print(f"  inválida, linha {n}: {why}")
        return 0 if not survivors and not broken else 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())

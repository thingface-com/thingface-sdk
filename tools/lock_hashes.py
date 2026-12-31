#!/usr/bin/env python3
"""The manifest_hash of each examples/<example>/dependencies.lock.<target> (T45.5 of the OTA, 16/11/2026).

The build's IDF Component Manager writes in the lock a hash of the project's local manifests, and the
tools/ci_idf_examples.sh refuses a lock the build changes. The SDK's own manifest (ports/esp-idf/devui/idf_component.yml)
is one of them, so every new version of the SDK changes the hash of every example. This script computes it with the
manager's own code (idf_component_tools: ProjectRequirements of the loaded manifests, the same as prepare_dep_dirs of
idf_component_manager/core.py), without a build:

    <the IDF's python> tools/lock_hashes.py [--check] [--root DIR]

The local manifests of an example, in the build's order: main (when main/idf_component.yml exists), then each component
of the EXTRA_COMPONENT_DIRS of its CMakeLists.txt, in the order written (a directory with a CMakeLists.txt is a
component; one without is a folder of components, taken in the order of their names), then its components/, by name;
only those with an idf_component.yml count. Checked on 16/11 against a real idf.py reconfigure of examples/led and
examples/banco (IDF 5.5.5, the manager 2.5.2): the same hash. The hash is the same for every target of an example.

Without --check, rewrites the manifest_hash line of each lock that differs (nothing else in the file) and says how
many; with --check, only lists them, exit 1. Needs the idf_component_manager of the IDF's python env
(~/.espressif/python_env/idf5.5_*/), in the version MANAGER; tools/bump_version.py finds one that has it and runs this
script at the end of a bump."""

import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HASH = re.compile(r"^manifest_hash: ([0-9a-f]{64})$", re.M)
# the IDF Component Manager of the IDF 5.5.5's builds (its constraints file): another version hashes the same manifests
# differently (18/12/2026: the 2.5.3 of an updated python env on the PC wrote 11 hashes that the build in the VM, with
# the 2.5.2, rewrote and the CI refused). DEVUI_IDF_PYTHON (tools/bump_version.py) points to an env that has it.
MANAGER = "2.5.2"


def components_of(example):
    """[(name, path)] of the example's local components with a manifest, in the build's order."""
    out = [("main", os.path.join(example, "main"))]
    cm = open(os.path.join(example, "CMakeLists.txt"), encoding="utf-8").read()
    m = re.search(r"set\(EXTRA_COMPONENT_DIRS\s+(.*?)\)", cm, re.S)
    for raw in re.findall(r'"([^"]+)"', m.group(1)) if m else []:
        d = os.path.normpath(raw.replace("${CMAKE_CURRENT_LIST_DIR}", example))
        if os.path.isfile(os.path.join(d, "CMakeLists.txt")):
            out.append((os.path.basename(d), d))
        elif os.path.isdir(d):
            out += [(n, os.path.join(d, n)) for n in sorted(os.listdir(d)) if os.path.isfile(os.path.join(d, n, "CMakeLists.txt"))]
    comps = os.path.join(example, "components")
    if os.path.isdir(comps):
        out += [(n, os.path.join(comps, n)) for n in sorted(os.listdir(comps)) if os.path.isfile(os.path.join(comps, n, "CMakeLists.txt"))]
    return [(n, p) for n, p in out if os.path.isfile(os.path.join(p, "idf_component.yml"))]


def expected_hash(example):
    from idf_component_manager.core import ManifestManager
    from idf_component_tools.utils import ProjectRequirements

    manifests = [ManifestManager(p.replace(os.sep, "/"), n).load() for n, p in components_of(example)]
    return ProjectRequirements(manifests).manifest_hash


def locks(root):
    """{example dir: [lock paths]}, the examples with a dependencies.lock.<target>."""
    out = {}
    ex = os.path.join(root, "examples")
    for e in sorted(os.listdir(ex)) if os.path.isdir(ex) else []:
        d = os.path.join(ex, e)
        ls = sorted(os.path.join(d, f) for f in os.listdir(d) if f.startswith("dependencies.lock.")) if os.path.isdir(d) else []
        if ls:
            out[d] = ls
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true", help="só confere: lista os locks com o hash diferente, saída 1")
    ap.add_argument("--root", default=ROOT, help=argparse.SUPPRESS)
    a = ap.parse_args(argv)
    sys.stdout.reconfigure(encoding="utf-8")  # on Windows a pipe is cp1252, and who reads this expects UTF-8
    try:
        import idf_component_manager  # noqa: F401
        from importlib.metadata import version
    except ImportError:
        print("lock_hashes: sem o idf_component_manager: rode com o python do IDF (~/.espressif/python_env/idf5.5_*/)")
        return 2
    have = version("idf-component-manager")
    if have != MANAGER:
        print(f"lock_hashes: o idf-component-manager deste python é o {have}, e o build do IDF 5.5.5 usa o {MANAGER}: "
              f"o hash sairia outro. Rode com um python que tenha o {MANAGER} (pip install idf-component-manager=={MANAGER} "
              "num venv; no bump_version.py, DEVUI_IDF_PYTHON=<esse python>)")
        return 2
    wrong, total = [], 0
    for example, paths in locks(os.path.abspath(a.root)).items():
        want = expected_hash(example)
        for p in paths:
            total += 1
            text = open(p, "rb").read().decode("utf-8")
            m = HASH.search(text.replace("\r\n", "\n"))
            if not m:
                print(f"lock_hashes: {os.path.relpath(p, a.root)}: sem a linha manifest_hash")
                return 1
            if m.group(1) == want:
                continue
            wrong.append(os.path.relpath(p, a.root).replace(os.sep, "/"))
            if not a.check:
                new = re.sub(r"(?m)^manifest_hash: [0-9a-f]{64}(\r?)$", lambda x: f"manifest_hash: {want}{x.group(1)}", text, count=1)
                open(p, "wb").write(new.encode("utf-8"))
    if a.check:
        for w in wrong:
            print(f"lock_hashes: {w}: o manifest_hash não é o que o build escreveria")
        print(f"lock_hashes: {total} locks, {len(wrong)} diferentes")
        return 1 if wrong else 0
    print(f"lock_hashes: {total} locks, {len(wrong)} refeitos")
    return 0


if __name__ == "__main__":
    sys.exit(main())

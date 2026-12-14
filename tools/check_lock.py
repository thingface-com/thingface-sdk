#!/usr/bin/env python3
"""Checks what a build's dependencies.lock resolved against the pinned list of the project (F1 T2.14; the lesson of
an earlier product's idf_component.yml, which changed components without a request, scope §17).

    python tools/check_lock.py <dependencies.lock> <components.pinned>

The pinned list has one line per component: "<name> <version> [<component_hash>]" ("#" starts a comment). Every
component the lock took from the Registry (source type service) and the IDF must be in the list with the same version
and hash, and every one of the list must be in the lock. Local components (the SDK itself, by override_path) are not
pinned: their path changes with the machine. Exit 0 when they match; 1 with each difference."""

import sys


def lock_components(text):
    """{name: (version, hash)} of the registry and IDF entries, read from the lock's two-space YAML."""
    out = {}
    name = None
    fields = {}
    in_deps = False

    def close():
        if name is not None and fields.get("type") in ("service", "idf"):
            out[name] = (fields.get("version", ""), fields.get("component_hash", ""))

    for raw in text.splitlines():
        if not raw.strip():
            continue
        indent = len(raw) - len(raw.lstrip(" "))
        line = raw.strip()
        if indent == 0:
            close()
            name, fields = None, {}
            in_deps = line == "dependencies:"
            continue
        if not in_deps:
            continue
        if indent == 2 and line.endswith(":"):
            close()
            name, fields = line[:-1].strip("'\""), {}
        elif indent == 4 and ":" in line and not line.startswith("-"):
            k, _, v = line.partition(":")
            if v.strip():
                fields[k.strip()] = v.strip().strip("'\"")
        elif indent == 6 and line.startswith("type:"):
            fields["type"] = line.partition(":")[2].strip()
    close()
    return out


def pinned(text):
    out = {}
    for raw in text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        out[parts[0]] = (parts[1], parts[2] if len(parts) > 2 else "")
    return out


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    got = lock_components(open(argv[0], encoding="utf-8").read())
    want = pinned(open(argv[1], encoding="utf-8").read())
    problems = []
    if not got:
        problems.append(f"{argv[0]}: nenhum componente do Registry nem do IDF lido (o formato mudou?)")
    for n, (v, h) in sorted(got.items()):
        if n not in want:
            problems.append(f"{n} {v}: no lock, fora da lista fixada")
        elif want[n][0] != v or (want[n][1] and want[n][1] != h):
            problems.append(f"{n}: o lock tem {v} {h[:12]}, a lista fixa {want[n][0]} {want[n][1][:12]}")
    for n in sorted(set(want) - set(got)):
        problems.append(f"{n}: na lista fixada, fora do lock")
    for p in problems:
        print(p)
    if problems:
        return 1
    print("lock igual à lista fixada: " + ", ".join(f"{n} {v}" for n, (v, _) in sorted(got.items())))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

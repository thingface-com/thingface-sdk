#!/usr/bin/env python3
"""What a PlatformIO build used against the pinned list of the project (F2 T11.4; the same check as the ESP-IDF
build's dependencies.lock against components.pinned, F1 T2.14, tools/check_lock.py).

PlatformIO writes no lock of its own (pioarduino's pio-lock comes from a git tag at build time). The pre-script of the
project (arduino/platformio/devui_pio.py) writes, for each environment, what the build resolved:

    core <name> <version> <source>              the PlatformIO core running the build (pioarduino 6.2.0) and the
                                                SHA-256 of the wheel it was installed from ("sha256:<hex>")
    platform <name> <version> <source>          the dev-platform and where it came from (the platform option)
    <package> <version> <source>                each package the build uses (the PlatformIO's "PACKAGES:" list)
    python <name> <version> [<source>]          each distribution of the core's Python environment (penv), but the
                                                core itself and the esptool the platform installs from its package
                                                tool-esptoolpy (both pinned above); the source only when it did not
                                                come from an index (an archive's hash, or its URL)

into .pio/build/<env>/devui-pio.lock, and compares it with the section [<env>] of the project's pio.pinned (the same
lines; "#" starts a comment) plus the "python" lines of penv.txt (pip's format, "<name>==<version>", the file that is
installed in the penv before the first build: R16 for the ~50 Python packages the platform would otherwise install
without a version). Every line of the lock must be in the pinned lists with the same version and source, and every
pinned line in the lock; otherwise the build stops before compiling anything.

    python tools/check_pio_lock.py <devui-pio.lock> <pio.pinned> <env> [<penv.txt>]

Exit 0 when they match; 1 with each difference; 2 on a usage error."""

import re
import sys


def dist_name(name):
    """A Python distribution's name as PEP 503 compares it (PyYAML, pyyaml and py_yaml are one)."""
    return re.sub(r"[-_.]+", "-", name).lower()


def parse_lines(text):
    """{name: (version, source)} of lines "<name> <version> [<source>]"; a "core" or "platform" line is keyed by its
    first word, with the name in front of the version ("pioarduino 6.2.0"); a "python" line by "python <name>"."""
    out = {}
    for raw in text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line or line.startswith("["):
            continue
        parts = line.split()
        if parts[0] in ("core", "platform"):
            if len(parts) < 3:
                raise ValueError(f"linha incompleta: {raw!r}")
            out[parts[0]] = (f"{parts[1]} {parts[2]}", parts[3] if len(parts) > 3 else "")
        elif parts[0] == "python":
            if len(parts) < 3:
                raise ValueError(f"linha incompleta: {raw!r}")
            out[f"python {dist_name(parts[1])}"] = (parts[2], parts[3] if len(parts) > 3 else "")
        else:
            if len(parts) < 2:
                raise ValueError(f"linha incompleta: {raw!r}")
            out[parts[0]] = (parts[1], parts[2] if len(parts) > 2 else "")
    return out


def pinned_section(text, env):
    """The lines of section [env] of pio.pinned."""
    lines, inside, found = [], False, False
    for raw in text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if line.startswith("[") and line.endswith("]"):
            inside = line[1:-1].strip() == env
            found = found or inside
            continue
        if inside:
            lines.append(raw)
    if not found:
        raise ValueError(f"pio.pinned sem a seção [{env}]")
    return parse_lines("\n".join(lines))


def penv_pins(text):
    """{"python <name>": (version, "")} of penv.txt: one "<name>==<version>" a line, from an index; nothing else."""
    out = {}
    for raw in text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        m = re.fullmatch(r"([A-Za-z0-9][A-Za-z0-9._-]*)==([A-Za-z0-9.+!_-]+)", line)
        if not m:
            raise ValueError(f"penv.txt: só <nome>==<versão> por linha: {raw!r}")
        key = f"python {dist_name(m.group(1))}"
        if key in out:
            raise ValueError(f"penv.txt: {m.group(1)} duas vezes")
        out[key] = (m.group(2), "")
    if not out:
        raise ValueError("penv.txt vazio")
    return out


def lock_text(core, platform, packages, python=()):
    """The lock of a build: core (name, version[, source]), platform (name, version, source), packages [(name,
    version, src)], python [(name, version, src)] (the penv's distributions)."""
    rows = [" ".join(("core",) + tuple(core)).rstrip(), f"platform {platform[0]} {platform[1]} {platform[2]}".rstrip()]
    rows += [f"{n} {v} {s}".rstrip() for n, v, s in sorted(packages)]
    rows += [f"python {dist_name(n)} {v} {s}".rstrip() for n, v, s in sorted(python, key=lambda p: dist_name(p[0]))]
    return "\n".join(rows) + "\n"


def compare(got, want):
    problems = []
    if not got:
        problems.append("o lock está vazio (o formato mudou?)")
    for n, (v, s) in sorted(got.items()):
        if n not in want:
            problems.append(f"{n} {v}: no build, fora da lista fixada")
        elif want[n] != (v, s):
            used, pinned = f"{v} {s}".strip(), f"{want[n][0]} {want[n][1]}".strip()
            problems.append(f"{n}: o build usou {used}, a lista fixa {pinned}")
    for n in sorted(set(want) - set(got)):
        problems.append(f"{n}: na lista fixada, fora do build")
    return problems


def check(lock, pinned, env, penv=None):
    """The differences between a build's lock and what pio.pinned's [env] and penv.txt (when given) pin."""
    want = pinned_section(pinned, env)
    if penv is not None:
        want.update(penv_pins(penv))
    return compare(parse_lines(lock), want)


def main(argv):
    if len(argv) not in (3, 4):
        print(__doc__)
        return 2
    try:
        penv = open(argv[3], encoding="utf-8").read() if len(argv) == 4 else None
        problems = check(open(argv[0], encoding="utf-8").read(), open(argv[1], encoding="utf-8").read(), argv[2],
                         penv)
    except (OSError, ValueError) as e:
        print(f"check_pio_lock: {e}")
        return 2
    for p in problems:
        print(p)
    if problems:
        return 1
    print(f"[{argv[2]}] lock igual à lista fixada")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

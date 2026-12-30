#!/usr/bin/env python3
"""The tests of the Rust binding (bindings/rust) that run on a computer, by cargo:

    python tests/test_rust.py <folder of the build> thing      the module `thing` and the code of a schema, over the real engine
    python tests/test_rust.py <folder of the build> gen        the generator of the sys.rs, and the marks of the ones there are
    python tests/test_rust.py <folder of the build> casa       the example, whole, against the cloud of the tests; asks for OpenSSL

With CARGO_TARGET_DIR that is the folder of the build. 77, a test that was skipped, on a machine with no cargo, with one older
than the crates ask for, or where the crates they depend on are neither there nor to be had; each says why."""

import os
import re
import shutil
import subprocess
import sys

RUST = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bindings", "rust")
CRATES = {"thing": "thing-tests", "gen": "gen", "casa": "casa"}
OLDEST = (1, 82)  # `rust-version` of the crates
SKIPPED = 77
FETCH = 240  # s, for the dependencies to come


def skip(why):
    print(f"pulado: {why}")
    return SKIPPED


def main(argv):
    if len(argv) != 2 or argv[1] not in CRATES:
        print(__doc__, file=sys.stderr)
        return 2
    build, which = argv
    cargo = shutil.which("cargo") or shutil.which("cargo", path=os.path.join(os.path.expanduser("~"), ".cargo", "bin"))
    if not cargo:
        return skip("sem o cargo nesta máquina")
    env = {**os.environ, "PATH": os.path.dirname(cargo) + os.pathsep + os.environ.get("PATH", ""), "PYTHON": sys.executable}
    env.setdefault("CARGO_TARGET_DIR", os.path.abspath(build))
    crate = os.path.join(RUST, CRATES[which])
    manifest = ["--locked", "--manifest-path", os.path.join(crate, "Cargo.toml")]

    def ask(*args, timeout=60):
        """(did it work, what it said)"""
        try:
            r = subprocess.run([cargo, *args], cwd=crate, env=env, capture_output=True, encoding="utf-8", errors="replace", timeout=timeout)
        except subprocess.TimeoutExpired:
            return False, f"sem resposta em {timeout} s"
        return r.returncode == 0, (r.stdout + r.stderr).strip()

    ok, said = ask("-vV")
    version, host = re.match(r"cargo (\d+)\.(\d+)", said), re.search(r"^host: (\S+)", said, re.M)
    if not (ok and version and host):
        return skip(f"o cargo não disse a versão: {said}")
    if (int(version[1]), int(version[2])) < OLDEST:
        return skip(f"{version[0]}, e estes crates pedem o {OLDEST[0]}.{OLDEST[1]}")
    fetch = ["fetch", *manifest, "--target", host[1]]  # only what this machine compiles
    if not ask(*fetch, "--offline")[0]:
        ok, said = ask(*fetch, timeout=FETCH)
        if not ok and "--locked" in said:  # it is the Cargo.lock that is old, and not the network that is missing
            print(said, file=sys.stderr)
            return 1
        if not ok:
            return skip(f"as dependências não estão nesta máquina, e não deu para baixar: {said}")

    if which != "casa":
        return subprocess.run([cargo, "test", *manifest], cwd=crate, env=env).returncode and 1
    built = subprocess.run([cargo, "build", *manifest], cwd=crate, env=env).returncode
    if built != 0:
        return 1
    exe = os.path.join(env["CARGO_TARGET_DIR"], "debug", "casa" + (".exe" if os.name == "nt" else ""))
    return subprocess.run([sys.executable, os.path.join(crate, "test_casa.py"), exe], env=env).returncode and 1


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace", line_buffering=True)
    sys.exit(main(sys.argv[1:]))

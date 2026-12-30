#!/usr/bin/env python3
"""The packages of the SDK for a computer, one per system, with OpenSSL inside: thingface-sdk-<version>-linux-x64.tar.gz,
-linux-arm64.tar.gz and -windows-x64.zip, and SHA256SUMS.txt.

    python tools/pc_package.py linux <out folder>                        (Docker)
    python tools/pc_package.py windows <out folder> --dll <build folder with devui.dll and devui.lib> --openssl-license <file>
    python tools/pc_package.py sums <out folder>

In each: include/ (devui.h, devui_file.h, and in devui/ the ones that a generated contract or schema includes), lib/ (and bin/ on Windows), the licences and LEIA.md. The order of the files, their
dates and their owners are fixed, so the same build gives the same bytes."""

import argparse
import gzip
import hashlib
import io
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OPENSSL = ("3.5.10", "809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03")
SOURCES = ["CMakeLists.txt", "cmake", "core", "third_party", "ports/pc", "ports/esp-idf/devui/devui_why.h", "ports/esp-idf/devui_file"]


def version():
    with open(os.path.join(ROOT, "core", "include", "devui", "devui_version.h"), encoding="utf-8") as f:
        return ".".join(re.findall(r"^#define DEVUI_VERSION_(?:MAJOR|MINOR|PATCH) (\d+)", f.read(), flags=re.M))


def read(*p):
    with open(os.path.join(ROOT, *p), "rb") as f:
        return f.read().replace(b"\r\n", b"\n")


def common(system, openssl_license):
    v = version()
    leia = read("ports", "pc", "package", "LEIA.md").decode().replace("@VERSAO@", v).replace("@SISTEMA@", system)
    return {
        "include/devui.h": read("ports", "pc", "include", "devui.h"),
        # what the header `devui contract gen` writes includes, for devui_publish, and the one of a schema
        **{f"include/devui/{n}": read("core", "include", "devui", n)
           for n in ("devui_config.h", "devui_contract.h", "devui_schema.h", "devui_thing.h", "devui_thing.hpp")},
        "include/devui_file.h": read("ports", "esp-idf", "devui_file", "include", "devui_file.h"),
        "LICENSE": read("LICENSE"),
        "NOTICE": read("NOTICE") + b"\nThe library in this package includes OpenSSL " + OPENSSL[0].encode() +
                  b" (https://www.openssl.org/), Copyright (c) The OpenSSL Project Authors,\nlicensed under the Apache License 2.0 "
                  b"(see OpenSSL-LICENSE.txt).\n",
        "OpenSSL-LICENSE.txt": openssl_license,
        # libdatachannel and libjuice are MPL-2.0: what the package carries of them is as published, and ORIGIN.txt says where from
        **{f"third_party/{n}-LICENSE.txt": read("third_party", "rtc", n, "LICENSE.md" if n == "usrsctp" else "LICENSE")
           for n in ("libdatachannel", "libjuice", "usrsctp", "plog")},
        "LEIA.md": leia.replace("@OPENSSL@", OPENSSL[0]).encode(),
    }


def write_tar(path, top, files, links):
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.USTAR_FORMAT) as t:
        for name in sorted([*files, *links]):
            i = tarfile.TarInfo(f"{top}/{name}")
            i.mtime = 1767225600
            if name in links:
                i.type, i.linkname, i.mode = tarfile.SYMTYPE, links[name], 0o777
                t.addfile(i)
            else:
                i.size, i.mode = len(files[name]), 0o755 if ".so" in name else 0o644
                t.addfile(i, io.BytesIO(files[name]))
    with open(path, "wb") as f, gzip.GzipFile(filename="", mode="wb", fileobj=f, mtime=0) as g:
        g.write(raw.getvalue())
    print(path)


def linux(out):
    v = version()
    with tempfile.TemporaryDirectory() as tmp:
        ctx, res = os.path.join(tmp, "ctx"), os.path.join(tmp, "out")
        for s in SOURCES:
            src, dst = os.path.join(ROOT, s), os.path.join(ctx, s)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copytree(src, dst) if os.path.isdir(src) else shutil.copy(src, dst)
        # the links of the .so as a tar: a folder of Windows has none. By a container of the image, and not by the build's -o, which
        # asks for buildx
        tar, name = os.path.join(tmp, "out.tar"), f"devui-pc-package-{os.getpid()}"
        subprocess.run(["docker", "build", "-q", "-t", name, "-f", os.path.join(ROOT, "ports", "pc", "package", "Dockerfile"), "--build-arg",
                        f"OPENSSL_VERSION={OPENSSL[0]}", "--build-arg", f"OPENSSL_SHA256={OPENSSL[1]}", ctx], check=True)
        try:
            subprocess.run(["docker", "create", "--name", name, name, "none"], check=True, stdout=subprocess.DEVNULL)
            with open(tar, "wb") as f:
                subprocess.run(["docker", "cp", f"{name}:/out", "-"], check=True, stdout=f)
        finally:
            subprocess.run(["docker", "rm", "-f", name], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            subprocess.run(["docker", "rmi", "-f", name], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with tarfile.open(tar) as t:
            t.extractall(tmp, members=[m for m in t.getmembers() if m.isfile() or m.isdir()], filter="data")
        with open(os.path.join(res, "OpenSSL-LICENSE.txt"), "rb") as f:
            lic = f.read()
        for arch in ("x64", "arm64"):
            system = f"linux-{arch}"
            files = common(system, lic)
            with open(os.path.join(res, arch, f"libdevui.so.{v}"), "rb") as f:
                files[f"lib/libdevui.so.{v}"] = f.read()
            files["lib/pkgconfig/devui.pc"] = (
                "prefix=${pcfiledir}/../..\n\nName: devui\nDescription: ThingFace SDK (devui.1) for programs on a computer\n"
                f"Version: {v}\nLibs: -L${{prefix}}/lib -ldevui\nCflags: -I${{prefix}}/include\n").encode()
            write_tar(os.path.join(out, f"thingface-sdk-{v}-{system}.tar.gz"), f"thingface-sdk-{v}-{system}", files,
                      {"lib/libdevui.so": "libdevui.so.1", "lib/libdevui.so.1": f"libdevui.so.{v}"})


def windows(out, dll, lic):
    v = version()
    with open(lic, "rb") as f:
        files = common("windows-x64", f.read())
    for name, at in (("devui.dll", "bin/devui.dll"), ("devui.lib", "lib/devui.lib")):
        with open(os.path.join(dll, name), "rb") as f:
            files[at] = f.read()
    # what the licence and LEIA.md say is what is inside, and nothing of who built it
    inside = files["bin/devui.dll"]
    if f"OpenSSL {OPENSSL[0]} ".encode() not in inside or f"\0{v}\0".encode() not in inside:
        sys.exit(f"pc_package: {dll}/devui.dll is not the SDK {v} with OpenSSL {OPENSSL[0]}")
    if re.search(rb"[A-Za-z]:[\\/]Users[\\/]", inside):
        sys.exit(f"pc_package: {dll}/devui.dll has a path of somebody's own folder (ports/pc/package/vcpkg)")
    path = os.path.join(out, f"thingface-sdk-{v}-windows-x64.zip")
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name in sorted(files):
            i = zipfile.ZipInfo(f"thingface-sdk-{v}-windows-x64/{name}", (2026, 1, 1, 0, 0, 0))
            i.compress_type, i.external_attr = zipfile.ZIP_DEFLATED, 0o644 << 16
            z.writestr(i, files[name])
    print(path)


def sums(out):
    names = sorted(n for n in os.listdir(out) if n.startswith("thingface-sdk-"))
    with open(os.path.join(out, "SHA256SUMS.txt"), "w", newline="\n") as f:
        for n in names:
            with open(os.path.join(out, n), "rb") as g:
                f.write(f"{hashlib.sha256(g.read()).hexdigest()}  {n}\n")
    print(len(names), "pacotes")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=("linux", "windows", "sums"))
    ap.add_argument("out")
    ap.add_argument("--dll")
    ap.add_argument("--openssl-license")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    if a.what == "linux":
        linux(a.out)
    elif a.what == "windows":
        if not a.dll or not a.openssl_license:
            ap.error("windows: --dll e --openssl-license")
        windows(a.out, a.dll, a.openssl_license)
    else:
        sums(a.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())

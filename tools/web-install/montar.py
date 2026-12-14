#!/usr/bin/env python3
"""Assembles the onboarding page (F2 T12.3) into a folder ready to serve: the page, its scripts, the firmware of the
LED example and the ESP Web Tools manifest, whose parts and offsets come from the build's flasher_args.json (the same
files `idf.py flash` writes). One build per chip; a second set of builds, with --controle, makes the control's manifest
(manifest-controle.json, opened by index.html?controle).

    python tools/web-install/montar.py --saida <pasta> examples/led/build/esp32c6 \
        [--controle examples/led/build/esp32c6-controle]
    python -m http.server 8765 --bind 127.0.0.1 -d <pasta>      # then http://localhost:8765/

The page needs a secure context for Web Serial: https, or http://localhost.

ESP Web Tools is served from the same folder (ewt/), never from a CDN: its entry script loads the dialog, esptool-js
and the flasher stubs (code that runs in the board's RAM while flashing) by relative import(), which a Subresource
Integrity on the entry script does not cover. The npm tarball of the pinned version is downloaded (or taken from
--ewt-tgz), checked against the sha512 the registry published for it (EWT_INTEGRITY, pinned here), and only its
package/dist/web goes out; any other byte makes this script refuse."""

import argparse
import base64
import hashlib
import io
import json
import pathlib
import shutil
import struct
import sys
import tarfile
import urllib.request

HERE = pathlib.Path(__file__).resolve().parent
PAGE = ["index.html", "pagina.js", "improv.js"]
FAMILY = {"esp32": "ESP32", "esp32c3": "ESP32-C3", "esp32s3": "ESP32-S3", "esp32c6": "ESP32-C6", "esp32p4": "ESP32-P4"}
APP_DESC_MAGIC = 0xABCD5432
EWT_VERSION = "10.4.0"
EWT_URL = f"https://registry.npmjs.org/esp-web-tools/-/esp-web-tools-{EWT_VERSION}.tgz"
# `npm view esp-web-tools@10.4.0 dist.integrity` (16/10/2026)
EWT_INTEGRITY = "sha512-3pwkeFFm5Fj7UQo8SJNYK5RXrtNCpq6X9QoI6bMT4GBZWgrJqjn0YvM9ihG74BtMoSFYXfmDtkehuxe50PTMPQ=="
EWT_PREFIX = "package/dist/web/"


def ewt_tarball(local: str) -> bytes:
    """The pinned tarball, from --ewt-tgz or the registry, refused unless its sha512 is the pinned one."""
    if local:
        data = pathlib.Path(local).read_bytes()
    else:
        with urllib.request.urlopen(EWT_URL, timeout=60) as r:
            data = r.read()
    got = "sha512-" + base64.b64encode(hashlib.sha512(data).digest()).decode()
    if got != EWT_INTEGRITY:
        sys.exit(f"esp-web-tools {EWT_VERSION}: o tarball não confere (sha512 {got}, esperado {EWT_INTEGRITY}); "
                 "nada foi montado")
    return data


def add_ewt(data: bytes, out: pathlib.Path) -> int:
    """Extracts package/dist/web into out/ewt: regular files only, no path that leaves the folder."""
    dest = out / "ewt"
    n = 0
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as t:
        for m in t.getmembers():
            if not m.name.startswith(EWT_PREFIX) or not m.isfile():
                continue
            rel = pathlib.PurePosixPath(m.name[len(EWT_PREFIX):])
            if rel.is_absolute() or ".." in rel.parts or not rel.parts:
                sys.exit(f"esp-web-tools: caminho recusado no tarball: {m.name}")
            f = dest.joinpath(*rel.parts)
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(t.extractfile(m).read())
            n += 1
    if not (dest / "install-button.js").is_file():
        sys.exit("esp-web-tools: install-button.js não veio no tarball")
    return n


def app_version(app: pathlib.Path) -> str:
    """The version in the app's esp_app_desc_t: right after the image header (24 B) and the first segment's (8 B)."""
    b = app.read_bytes()
    magic, = struct.unpack_from("<I", b, 32)
    if magic != APP_DESC_MAGIC:
        sys.exit(f"{app}: sem esp_app_desc_t no começo da imagem")
    return b[48:80].split(b"\0", 1)[0].decode()


def add_build(build: pathlib.Path, out: pathlib.Path, suffix: str):
    args = json.loads((build / "flasher_args.json").read_text())
    chip = args["extra_esptool_args"]["chip"]
    if chip not in FAMILY:
        sys.exit(f"{build}: chip {chip} sem família no ESP Web Tools")
    folder = f"firmware/{chip}{suffix}"
    (out / folder).mkdir(parents=True, exist_ok=True)
    parts, sums, app = [], [], None
    for off, rel in sorted(args["flash_files"].items(), key=lambda kv: int(kv[0], 16)):
        src = build / rel
        dst = f"{folder}/{src.name}"
        shutil.copyfile(src, out / dst)
        parts.append({"path": dst, "offset": int(off, 16)})
        sums.append(f"{hashlib.sha256(src.read_bytes()).hexdigest()}  {dst}  @{off}")
        if rel == args["app"]["file"]:
            app = src
    return {"chipFamily": FAMILY[chip], "parts": parts}, app_version(app), sums


def manifest(builds, out: pathlib.Path, suffix: str, name: str, version: str = ""):
    entries, versions, sums = [], set(), []
    for b in builds:
        e, v, s = add_build(pathlib.Path(b), out, suffix)
        if any(x["chipFamily"] == e["chipFamily"] for x in entries):
            sys.exit(f"{b}: dois builds para {e['chipFamily']}")
        entries.append(e)
        versions.add(v)
        sums += s
    return {
        "name": name,
        "version": version or " / ".join(sorted(versions)),
        # the board gets a new identity only when erased: the installer asks
        "new_install_prompt_erase": True,
        # how long the installer waits for Improv after flashing. A board that kept its Wi-Fi (installed without
        # erase) answers "provisioned" at once and sends the redirect URL when the cloud gives it a code, or 2 s after
        # it is online with none coming (improv_core.c; at most URL_WAIT_MS = 10 s offline, plus 1 s). In the
        # runs of 16/10 (F2 T12.8) the board answered "ready" 1.6 to 3.0 s after the reset, before its Wi-Fi; 30
        # leaves room for the provisioned case
        "new_install_improv_wait_time": 30,
        "builds": entries,
    }, sums


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("builds", nargs="+", help="pastas de build do exemplo do LED (uma por chip)")
    ap.add_argument("--controle", nargs="*", default=[], help="builds do firmware de controle (sem base de pareamento)")
    ap.add_argument("--saida", required=True, help="pasta a montar (apagada antes)")
    ap.add_argument("--ewt-tgz", default="", help=f"o tarball do esp-web-tools {EWT_VERSION} já baixado (padrão: o registry)")
    ap.add_argument("--versao", default="", help="a versão no manifesto (padrão: a do app, PROJECT_VER)")
    a = ap.parse_args()
    ewt = ewt_tarball(a.ewt_tgz)  # before touching the output: a bad tarball leaves nothing behind
    out = pathlib.Path(a.saida)
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    for f in PAGE:
        shutil.copyfile(HERE / f, out / f)
    print(f"esp-web-tools {EWT_VERSION}: {add_ewt(ewt, out)} arquivos em ewt/ (sha512 do registry conferido)")
    m, sums = manifest(a.builds, out, "", "ThingFace: exemplo do LED (desenvolvimento)", a.versao)
    (out / "manifest.json").write_text(json.dumps(m, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    if a.controle:
        mc, sc = manifest(a.controle, out, "-controle", "ThingFace: exemplo do LED (CONTROLE, sem base de pareamento)",
                          a.versao + "-controle" if a.versao else "")
        (out / "manifest-controle.json").write_text(json.dumps(mc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        sums += sc
    (out / "firmware" / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="utf-8")
    print(f"montado em {out}:")
    print("\n".join(sums))


if __name__ == "__main__":
    main()

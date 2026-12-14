#!/usr/bin/env python3
"""Tests of tools/check_rust_image.py (the image of a Rust firmware, decision of 16/10, afternoon).

    python tests/test_check_rust_image.py [<IDF build dir> ...]

Always: the elf2image arguments for each case of the IDF's components/esptool_py/project_include.cmake (5.5) that the
sdkconfig decides (the chip revisions, --min-rev on the ESP32 and the C3 only, dout with BOOTLOADER_FLASH_DC_AWARE,
the MMU page, the padding of a signed app), and the control's tamper: it changes the image's first order key (its
roots without keys), and check-bin, which passes the image, refuses the copy.

With IDF build dirs (tools/ci_idf_led.sh passes build/<target>, the LED example's): the image check_rust_image.py
makes from the build's ELF, with the arguments of the build's sdkconfig, must be byte for byte the .bin the IDF made
from it. Needs the esptool of the ESP-IDF's Python (python -m esptool)."""

import glob
import json
import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.dont_write_bytecode = True
import check_rust_image  # noqa: E402
import devui_trust  # noqa: E402

failures = 0


def check(cond, what):
    global failures
    print(("ok      " if cond else "FALHOU  ") + what)
    if not cond:
        failures += 1


BASE = {"ESPTOOLPY_FLASHMODE": "dio", "ESPTOOLPY_FLASHFREQ": "80m", "ESPTOOLPY_FLASHSIZE": "4MB",
        "MMU_PAGE_MODE": "64KB"}


def args_of(target, rev_min, rev_max, **extra):
    return check_rust_image.elf2image_args(dict(BASE, IDF_TARGET=target, ESP_REV_MIN_FULL=rev_min,
                                                ESP_REV_MAX_FULL=rev_max, **extra))


def test_args():
    head = ["--flash_mode", "dio", "--flash_freq", "80m", "--flash_size", "4MB", "--elf-sha256-offset", "0xb0"]
    a = args_of("esp32s3", 0, 99)
    check(a == head + ["--min-rev-full", "0", "--max-rev-full", "99"], f"S3: as revisões do sdkconfig ({a})")
    a = args_of("esp32c3", 3, 199)
    check(a == head + ["--min-rev", "3", "--min-rev-full", "3", "--max-rev-full", "199"],
          f"C3 a partir da v0.3: --min-rev 3 (a revisão menor), como o IDF ({a})")
    a = args_of("esp32", 300, 399)
    check(a[-6:] == ["--min-rev", "3", "--min-rev-full", "300", "--max-rev-full", "399"],
          f"ESP32 a partir da v3.0: --min-rev 3 (a revisão maior) ({a})")
    a = args_of("esp32", 0, 399)
    check("--min-rev" not in a, f"ESP32 v0.0: sem --min-rev (o 'if(min_rev)' do IDF) ({a})")
    a = args_of("esp32p4", 100, 199)
    check("--min-rev" not in a and a[-4:] == ["--min-rev-full", "100", "--max-rev-full", "199"],
          f"P4: só --min-rev-full e --max-rev-full ({a})")
    a = args_of("esp32c6", 0, 99, BOOTLOADER_FLASH_DC_AWARE=True)
    check(a[:2] == ["--flash_mode", "dout"], f"BOOTLOADER_FLASH_DC_AWARE: dout ({a[:2]})")
    a = args_of("esp32c6", 0, 99, MMU_PAGE_MODE="32KB")
    check(a[8:10] == ["--flash-mmu-page-size", "32KB"], f"página da MMU de 32 KB ({a[8:10]})")
    a = args_of("esp32c6", 0, 99, SECURE_SIGNED_APPS_ECDSA_V2_SCHEME=True)
    check("--secure-pad-v2" in a, "app assinado (ECDSA v2): --secure-pad-v2")
    a = args_of("esp32", 0, 399, SECURE_SIGNED_APPS_ECDSA_SCHEME=True, SECURE_BOOT_ALLOW_SHORT_APP_PARTITION=True)
    check("--secure-pad" not in a, "SECURE_BOOT_ALLOW_SHORT_APP_PARTITION: sem preenchimento")


def image_with_blocks(tmp, keys, owners):
    """An "image" with the three blocks check-bin finds (the roots, the order keys and, since F3 T4.6, the owner keys:
    the header configure writes always has the third, with count 0 when the build has none), and the
    devui_trust_expect.json of a dev build that matches."""
    staging = os.path.join(ROOT, "ports", "esp-idf", "devui", "trust", "staging")
    pem = open(os.path.join(staging, "roots.pem"), "rb").read()
    points = [devui_trust.load_key(os.path.join(staging, f"order-{k}.pub.pem"), k) for k in keys]
    opoints = [devui_trust.load_key(os.path.join(staging, devui_trust.OWNER_FILES[r]), r) for r in owners]
    body = (b"\0" * 64 + devui_trust.MAGIC_ROOTS + struct.pack("<I", len(pem)) + pem + b"\0" * 32 +
            devui_trust.MAGIC_KEYS + struct.pack("<I", len(points)) + b"".join(points) + b"\0" * 32 +
            devui_trust.MAGIC_OWNER + struct.pack("<I", len(opoints)) + b"".join(opoints) + b"\0" * 64)
    image = os.path.join(tmp, "app.bin")
    with open(image, "wb") as f:
        f.write(body)
    certs = [devui_trust.Cert(d) for label, d in devui_trust.pem_blocks(pem.decode()) if label == "CERTIFICATE"]
    expect = os.path.join(tmp, "expect.json")
    with open(expect, "w", encoding="utf-8") as f:
        json.dump({"profile": "dev", "roots": [c.sha256 for c in certs],
                   "root_keys": [devui_trust.root_key_hash(c) for c in certs],
                   "order_keys": [devui_trust.key_hash(p) for p in points],
                   "owner_keys": [devui_trust.key_hash(p) for p in opoints]}, f)
    return image, expect


def test_tamper():
    # a dev build with the SDK's staging keys (owner.pub.pem among them, as owner_keys_dir finds it) and one with none
    for keys, owners in ((["active", "backup", "continuity"], ["owner"]), ([], [])):
        with tempfile.TemporaryDirectory() as tmp:
            image, expect = image_with_blocks(tmp, keys, owners)
            rc, log = check_rust_image.check_bin("dev", expect, image)
            check(rc == 0, f"{len(keys)} chave(s): o check-bin passa a imagem sem troca (saída {rc}: {log[:120]})")
            ctl = os.path.join(tmp, "ctl.bin")
            what = check_rust_image.tamper(image, ctl)
            a, b = open(image, "rb").read(), open(ctl, "rb").read()
            diff = [i for i in range(len(a)) if a[i] != b[i]]
            check(len(diff) == 1, f"{len(keys)} chave(s): {what}: um byte só trocado ({len(diff)})")
            rc, log = check_rust_image.check_bin("dev", expect, ctl)
            check(rc == 1 and "RECUSADO" in log, f"{len(keys)} chave(s): a cópia é recusada (saída {rc})")


def sdkconfig_of(build):
    """The build's config/sdkconfig.json; else its sdkconfig, read as the json would have it."""
    js = os.path.join(build, "config", "sdkconfig.json")
    if os.path.isfile(js):
        with open(js, encoding="utf-8") as f:
            return json.load(f)
    out = {}
    with open(os.path.join(build, "sdkconfig"), encoding="utf-8") as f:
        for ln in f:
            ln = ln.strip()
            if ln.startswith("CONFIG_") and "=" in ln:
                k, v = ln[len("CONFIG_"):].split("=", 1)
                out[k] = v[1:-1] if v.startswith('"') else (True if v == "y" else int(v, 0))
    return out


def test_same_as_idf(build):
    sdk = sdkconfig_of(build)
    bins = [b for b in glob.glob(os.path.join(build, "*.bin")) if os.path.isfile(b[:-4] + ".elf")]
    check(len(bins) == 1, f"{build}: um .bin do app ao lado do seu .elf ({bins})")
    if len(bins) != 1:
        return
    idf_bin, elf = bins[0], bins[0][:-4] + ".elf"
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "app.bin")
        r = subprocess.run([sys.executable, "-m", "esptool", "--chip", sdk["IDF_TARGET"], "elf2image",
                            *check_rust_image.elf2image_args(sdk), "--output", out, elf],
                           capture_output=True, text=True, encoding="utf-8", errors="replace")
        same = r.returncode == 0 and open(out, "rb").read() == open(idf_bin, "rb").read()
        check(same, f"{build} ({sdk['IDF_TARGET']}): a imagem do elf2image com os argumentos do check_rust_image é a "
              f"do IDF, byte a byte" + ("" if r.returncode == 0 else f" (esptool saiu {r.returncode}: {r.stderr[-300:]})"))


def main(argv):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    test_args()
    test_tamper()
    for build in argv:
        test_same_as_idf(build)
    print(f"{failures} falha(s)" if failures else "todos passaram")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

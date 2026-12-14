#!/usr/bin/env python3
"""The image of a Rust firmware (examples/rust, F1 T3.1), kept and checked as the C builds check theirs (decision of
16/10, afternoon, from the review of f1/decisoes-16): cargo links the firmware's ELF by itself, so the post-build step
of cmake/DevuiTrust.cmake never sees it (it skips the libespidf.bin of esp-idf-sys, which links nothing of the SDK).
This writes the image that goes to the flash from that ELF and runs on it the same check-bin of tools/devui_trust.py:
the roots and the order keys found in the image, by hash, against what the build's configure wrote (and, in
release, against the SDK's pins).

    python tools/check_rust_image.py <ELF> [--out app.bin] [--controle]

<ELF>       the firmware cargo linked: target/<triple>/<release|debug>/<bin> (examples/rust:
            target/xtensa-esp32s3-espidf/release/devui-rust-example)
--out       where the image goes (default: <ELF>.bin); it is the file to flash at the app's offset (0x10000)
--controle  the control, a test hook of this check: a copy of the image with one byte of its order keys changed
            (its roots, when the build carries no key) must be refused by check-bin, or this fails

The chip, the trust profile and what configure wrote come from the ESP-IDF build of esp-idf-sys beside the ELF
(target/<triple>/<profile>/build/esp-idf-sys-*/out/build: config/sdkconfig.json and
esp-idf/devui/devui_trust/devui_trust_expect.json; the newest one, when cargo kept more than one). The image is made
by the esptool of the ESP-IDF's Python (python -m esptool elf2image), the one the IDF's own build uses for its .bin.

Exit 0 when the image passes (and, with --controle, the changed copy is refused); 1 when it is refused, or something
needed is missing; 2 on a usage error."""

import glob
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.dont_write_bytecode = True
import devui_trust  # noqa: E402

TRUST = os.path.join(ROOT, "tools", "devui_trust.py")
PINS = os.path.join(ROOT, "ports", "esp-idf", "devui", "trust", "production.sha256")


class Fail(Exception):
    pass


def newest(paths, what):
    if not paths:
        raise Fail(f"{what}: nada achado")
    return max(paths, key=os.path.getmtime)


def idf_build(elf):
    """The ESP-IDF build dir of esp-idf-sys for this ELF, its chip, and the devui_trust_expect.json of its configure."""
    profile_dir = os.path.dirname(os.path.abspath(elf))
    expects = glob.glob(os.path.join(profile_dir, "build", "esp-idf-sys-*", "out", "build", "esp-idf", "devui",
                                     "devui_trust", "devui_trust_expect.json"))
    expect = newest(expects, f"devui_trust_expect.json do build do esp-idf-sys em {profile_dir}/build")
    build = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(expect))))
    with open(os.path.join(build, "config", "sdkconfig.json"), encoding="utf-8") as f:
        sdkconfig = json.load(f)
    if len(expects) > 1:
        print(f"check_rust_image: {len(expects)} builds do esp-idf-sys; vale o mais novo, {build}")
    if os.path.getmtime(expect) > os.path.getmtime(elf):
        raise Fail(f"{expect} é mais novo que {elf}: o ELF é de antes do último configure; compile de novo")
    return build, sdkconfig, expect


def elf2image_args(sdkconfig):
    """The arguments the ESP-IDF's own build gives elf2image for an app (components/esptool_py/project_include.cmake
    of 5.5), in its order: the flash's mode (dout with BOOTLOADER_FLASH_DC_AWARE), frequency and size of the sdkconfig,
    the offset of the ELF's SHA-256 in the app's description, the MMU page when it is not 64 KB, the padding of a signed
    app, and the chip revisions the app accepts (--min-rev on the ESP32 and the C3, --min-rev-full and --max-rev-full
    on all): without them the image says "any revision", and the bootloader boots it on a chip the IDF refuses (the
    C3 below v0.3, the P4 v3 with an app for the earlier ones). tests/test_check_rust_image.py: the same bytes as the
    IDF's .bin from the same ELF."""
    mode = "dout" if sdkconfig.get("BOOTLOADER_FLASH_DC_AWARE") else sdkconfig["ESPTOOLPY_FLASHMODE"]
    args = ["--flash_mode", mode, "--flash_freq", sdkconfig["ESPTOOLPY_FLASHFREQ"],
            "--flash_size", sdkconfig["ESPTOOLPY_FLASHSIZE"], "--elf-sha256-offset", "0xb0"]
    page = sdkconfig.get("MMU_PAGE_MODE", "64KB")
    if page != "64KB":
        args += ["--flash-mmu-page-size", page]
    if not sdkconfig.get("SECURE_BOOT_ALLOW_SHORT_APP_PARTITION"):
        if sdkconfig.get("SECURE_SIGNED_APPS_ECDSA_SCHEME"):
            args.append("--secure-pad")
        elif sdkconfig.get("SECURE_SIGNED_APPS_RSA_SCHEME") or sdkconfig.get("SECURE_SIGNED_APPS_ECDSA_V2_SCHEME"):
            args.append("--secure-pad-v2")
    rev_min, rev_max = int(sdkconfig["ESP_REV_MIN_FULL"]), int(sdkconfig["ESP_REV_MAX_FULL"])
    # the IDF's "if(min_rev)": the ESP32's is the major revision, the C3's the minor; none, or 0, adds nothing
    min_rev = {"esp32": rev_min // 100, "esp32c3": rev_min % 100}.get(sdkconfig["IDF_TARGET"], 0)
    if min_rev:
        args += ["--min-rev", str(min_rev)]
    args += ["--min-rev-full", str(rev_min), "--max-rev-full", str(rev_max)]
    return args


def check_bin(profile, expect, image):
    r = subprocess.run([sys.executable, TRUST, "check-bin", "--profile", profile, "--expect", expect, "--pins", PINS,
                        image], capture_output=True, text=True, encoding="utf-8", errors="replace")
    return r.returncode, (r.stdout + r.stderr).strip()


def tamper(image, out):
    """A copy of the image with one byte of its order keys changed (its roots' PEM when it carries no key)."""
    with open(image, "rb") as f:
        data = bytearray(f.read())
    j = devui_trust.find_block(bytes(data), devui_trust.MAGIC_KEYS, image)
    count = int.from_bytes(data[j:j + 4], "little")
    if count > 0:
        at, what = j + 4 + 1, "o 2º byte da 1ª chave de ordens"  # past the 0x04 of the point
    else:
        i = devui_trust.find_block(bytes(data), devui_trust.MAGIC_ROOTS, image)
        at, what = i + 4 + 40, "um byte do PEM das raízes"
    data[at] ^= 0x01
    with open(out, "wb") as f:
        f.write(data)
    return what


def main(argv):
    for stream in (sys.stdout, sys.stderr):  # pt-BR messages, also on a Windows console in cp1252
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    args, out, control = [], None, False
    it = iter(argv)
    for a in it:
        if a == "--out":
            out = next(it, None)
            if out is None:
                print(__doc__)
                return 2
        elif a == "--controle":
            control = True
        elif a.startswith("-"):
            print(__doc__)
            return 2
        else:
            args.append(a)
    if len(args) != 1:
        print(__doc__)
        return 2
    elf = args[0]
    out = out or elf + ".bin"
    try:
        if not os.path.isfile(elf):
            raise Fail(f"{elf}: não existe (compile com cargo build antes)")
        build, sdkconfig, expect = idf_build(elf)
        chip = sdkconfig["IDF_TARGET"]
        with open(expect, encoding="utf-8") as f:
            profile = json.load(f)["profile"]
        r = subprocess.run([sys.executable, "-m", "esptool", "--chip", chip, "elf2image", *elf2image_args(sdkconfig),
                            "--output", out, elf], capture_output=True, text=True, encoding="utf-8", errors="replace")
        if r.returncode != 0 or not os.path.isfile(out):
            raise Fail(f"esptool elf2image ({chip}) falhou (saída {r.returncode}):\n{r.stdout}{r.stderr}")
        print(f"check_rust_image: imagem de {chip} gravada em {out} ({os.path.getsize(out)} B), do ELF {elf}")
        rc, log = check_bin(profile, expect, out)
        if rc != 0:
            raise Fail(f"check-bin reprovou a imagem (saída {rc}):\n{log}")
        print(f"check_rust_image: {log}")
        if control:
            ctl = out + ".controle.bin"
            what = tamper(out, ctl)
            rc, log = check_bin(profile, expect, ctl)
            if rc != 1 or "RECUSADO" not in log:
                raise Fail(f"controle: a cópia com {what} trocado devia ser recusada pelo check-bin "
                           f"(saída {rc}):\n{log}")
            first = [ln for ln in log.splitlines() if ln.strip() and "RECUSADO" not in ln]
            print(f"check_rust_image: controle: a cópia com {what} trocado foi recusada (saída {rc}): "
                  f"{(first[0] if first else log)[:200]}")
            os.remove(ctl)
    except (Fail, devui_trust.Refused, OSError, ValueError, KeyError) as e:
        print(f"check_rust_image: REPROVOU: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

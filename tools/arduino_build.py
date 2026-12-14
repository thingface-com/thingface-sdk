#!/usr/bin/env python3
"""Builds an example of the Arduino library with arduino-cli against the pinned core (F2 T11.1), and prints its size.

    python tools/arduino_build.py [--cli EXE] [--config YAML] [--fqbn FQBN ...] [--example Hello] [--out DIR]
                                  [--endpoint HOST:PORT --roots FILE [--order-keys DIR]] [--wifi-from FILE]
                                  [--baseline] [--upload PORT] [--jobs N]

It packs the library (tools/pack_arduino.py) into <out>/lib, checks that the core installed is the pinned one, and
compiles a copy of the example of the package (<out>/sketch) for each board (default: ESP32, C3 and S3 with the
boards' default options, no PSRAM) with the SDK's partition table: the partitions.csv the package puts in each
example's folder, where the core takes the table from (the Arduino IDE's way too), and the app's limit set to its
ota_0. The size lines are arduino-cli's: the program (flash) and the global variables (static RAM, before the heap).

The upload (--upload) is the core's own, the Arduino IDE's: the core 3.3.12 writes boot_app0.bin at 0xe000 and the
app at 0x10000 whatever the table says (platform.txt, tools.esptool_py.upload.pattern_args), and since F2 DP39 those
are the SDK table's otadata and ota_0, with the key's partition `devui` past both app slots. It
is checked before (nothing written when a check fails: the board uploads by the core's esptool_py, whose pattern
takes upload.pattern_args; after write-flash only the core's own options and pairs offset file, so no erase of
EraseFlash=all and no extra image of upload.extra_flags, either of which can erase `devui`; each of the four images
once, in its own place: the bootloader at the chip's offset, BOOTLOADER_AT, the table at 0x8000, boot_app0.bin in the
otadata and the app in ota_0, so a core or a table that moved them is refused; none over the nvs or `devui`, none past
the flash) and after (the command arduino-cli ran wrote the same images at the same offsets, with nothing else after
write-flash).

The test setup only (never a release):
  --endpoint, --roots   the package gets a test or self-host endpoint and its roots (pack_arduino.py)
  --order-keys DIR      with --endpoint: the order keys of the package (default: the SDK's staging ones; F3 T0.4)
  --wifi-from FILE      the example's WiFi.begin("rede", "senha") gets the SSID and password of an sdkconfig.local
                        (CONFIG_*_WIFI_SSID, CONFIG_*_WIFI_PASSWORD); the copy must differ from the example in that
                        line only, which is checked and printed. Everything goes to <out>, which git ignores.
  --baseline            also builds a sketch with the same Wi-Fi and no SDK, for the SDK's own share of the size
  --upload PORT         uploads the (single) build to the board on PORT, checked against the SDK's table

arduino-cli and its configuration: --cli/--config, or $ARDUINO_CLI/$ARDUINO_CLI_CONFIG, or arduino-cli on the PATH
with its own configuration. Exit 0 when every build passes; 1 otherwise."""

import argparse
import difflib
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pack_arduino  # noqa: E402

CORE = "esp32:esp32"
CORE_VERSION = "3.3.12"  # the core of F0 T7.14 (ESP-IDF v5.5.5 inside); the scope asks for >= 3.1 (§6.1, §6.2)
FQBNS = ["esp32:esp32:esp32", "esp32:esp32:esp32c3", "esp32:esp32:esp32s3"]
WIFI_LINE = 'WiFi.begin("rede", "senha");'
SIZE_FLASH = re.compile(r"Sketch uses (\d+) bytes \((\d+)%\) of program storage space\. Maximum is (\d+) bytes")
SIZE_RAM = re.compile(r"Global variables use (\d+) bytes \((\d+)%\) of dynamic memory, leaving (\d+) bytes for local "
                      r"variables\. Maximum is (\d+) bytes")
# where the ROM looks for the bootloader, by chip (the IDF's CONFIG_BOOTLOADER_OFFSET_IN_FLASH; the core 3.3.12's
# build.bootloader_addr says the same): the upload is refused for a chip not here, or when the core says otherwise
BOOTLOADER_AT = {"esp32": 0x1000, "esp32c3": 0x0, "esp32s3": 0x0, "esp32c6": 0x0}
TABLE_AT = 0x8000  # the partition table (the IDF's CONFIG_PARTITION_TABLE_OFFSET; the core's pattern writes it there)
# the options of write-flash that the core's pattern has, with the number of values each takes: anything else after
# write-flash (an erase, -e of EraseFlash=all; an image of upload.extra_flags) refuses the upload
WRITE_FLASH_OPTIONS = {"-z": 0, "--compress": 0, "--flash-mode": 1, "--flash-freq": 1, "--flash-size": 1}
TOKEN = re.compile(r'"([^"]*)"|(\S+)')
OFFSET = re.compile(r"0x[0-9a-fA-F]+")
BASELINE = """// The Wi-Fi of the hello world and no SDK: the base of the size (tools/arduino_build.py --baseline).
#include <WiFi.h>
void setup() {
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}
void loop() {}
"""


def c_string(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def wifi_of(path):
    cfg = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r'^CONFIG_\w*?WIFI_(SSID|PASSWORD)="(.*)"$', line.strip())
            if m:
                cfg[m.group(1)] = m.group(2).replace('\\"', '"').replace("\\\\", "\\")
    if "SSID" not in cfg or "PASSWORD" not in cfg:
        raise ValueError(f"{path}: sem CONFIG_*_WIFI_SSID e CONFIG_*_WIFI_PASSWORD")
    return cfg["SSID"], cfg["PASSWORD"]


def test_sketch(example_dir, dest, ssid, password):
    """A copy of the example whose only change is the Wi-Fi line; returns the diff (printed with the secret masked)."""
    name = os.path.basename(example_dir)
    if os.path.exists(dest):
        shutil.rmtree(dest)
    shutil.copytree(example_dir, dest)
    ino = os.path.join(dest, name + ".ino")
    text = open(ino, encoding="utf-8", newline="").read()
    if text.count(WIFI_LINE) != 1:
        raise ValueError(f"{name}.ino: a linha {WIFI_LINE} aparece {text.count(WIFI_LINE)} vezes (esperada 1)")
    new = text.replace(WIFI_LINE, f"WiFi.begin({c_string(ssid)}, {c_string(password)});")
    open(ino, "w", encoding="utf-8", newline="").write(new)
    changed = [ln for ln in difflib.ndiff(text.splitlines(), new.splitlines()) if ln[:2] in ("- ", "+ ")]
    if len(changed) != 2 or "WiFi.begin(" not in changed[0] or "WiFi.begin(" not in changed[1]:
        raise ValueError(f"{name}.ino: a cópia de teste difere do exemplo em mais que a linha do Wi-Fi")
    return [changed[0], changed[1].replace(c_string(password), '"***"')]


def table_rows(path):
    """[(name, type, subtype, offset, size)] of a partition table (CSV of the IDF, offsets and sizes given)."""
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if line:
                name, ty, sub, off, size = [c.strip() for c in line.split(",")][:5]
                out.append((name, ty, sub, int(off, 0), int(size, 0)))
    return out


def write_flash(command):
    """([(offset, path)], problems) of a write-flash command: after write-flash, only the options of the core's own
    pattern (WRITE_FLASH_OPTIONS) and pairs offset file, quoted or not. Anything else is a problem: an erase (-e,
    --erase-all), a placeholder left unexpanded, an offset with no file, or no write-flash at all."""
    tokens = [q if q else w for q, w in TOKEN.findall(command)]
    if "write-flash" not in tokens:
        return [], ["o comando não tem write-flash"]
    tokens = tokens[tokens.index("write-flash") + 1:]
    images, out, i = [], [], 0
    while i < len(tokens):
        tok = tokens[i]
        if OFFSET.fullmatch(tok) and i + 1 < len(tokens) and not tokens[i + 1].startswith("-"):
            images.append((int(tok, 16), tokens[i + 1]))
            i += 2
        elif tok in WRITE_FLASH_OPTIONS:
            i += 1 + WRITE_FLASH_OPTIONS[tok]
        else:
            out.append(f"argumento inesperado no write-flash: {tok}")
            i += 1
    return images, out


def layout_problems(images, table, flash_size, chip):
    """What is wrong with writing these images ([(offset, path)]) on a board with this table and chip: a chip whose
    bootloader offset is not known here, the table past the flash, an image missing, outside the flash or over the nvs
    or the key's partition `devui`, and each image not once and in its own place (the bootloader at the chip's offset
    and before the table, the table at 0x8000 and before the first partition, boot_app0.bin in the otadata, the app in
    ota_0); any other image is refused."""
    rows = table_rows(table)
    keep = [r for r in rows if r[1] == "data" and r[2] == "nvs"]  # the app's nvs and the key's devui
    app = next((r for r in rows if r[1] == "app" and r[2] == "ota_0"), None)
    ota = next((r for r in rows if r[1] == "data" and r[2] == "ota"), None)
    out = []
    if chip not in BOOTLOADER_AT:
        out.append(f"chip {chip!r} sem o offset do bootloader conferido (conhecidos: {', '.join(BOOTLOADER_AT)})")
    end = max((r[3] + r[4] for r in rows), default=0)
    if end > flash_size:
        out.append(f"a tabela vai até {hex(end)}, além da flash ({hex(flash_size)})")
    # by kind of image: (where it starts, where it must end by, what that place is)
    places = {"bootloader": (BOOTLOADER_AT.get(chip), TABLE_AT, "o bootloader"),
              "partitions": (TABLE_AT, min((r[3] for r in rows), default=TABLE_AT), "a tabela"),
              "boot_app0": (ota[3] if ota else None, ota[3] + ota[4] if ota else 0, "a otadata da tabela"),
              "app": (app[3] if app else None, app[3] + app[4] if app else 0, "o ota_0 da tabela")}
    seen = []
    for off, path in images:
        size = os.path.getsize(path) if os.path.isfile(path) else 0
        name = os.path.basename(path)
        if not size:
            out.append(f"{name}: arquivo ausente ou vazio ({path})")
        if off + size > flash_size:
            out.append(f"{name} em {hex(off)}: passa do fim da flash ({hex(flash_size)})")
        for r in keep:
            if off < r[3] + r[4] and r[3] < off + size:
                out.append(f"{name} em {hex(off)}..{hex(off + size)} cobre a partição {r[0]} "
                           f"({hex(r[3])}..{hex(r[3] + r[4])})")
        kind = ("bootloader" if name.endswith(".bootloader.bin") else "partitions" if name.endswith(".partitions.bin")
                else "boot_app0" if name == "boot_app0.bin" else "app" if name.endswith(".ino.bin") else None)
        if kind is None:
            out.append(f"{name} em {hex(off)}: imagem que o upload do SDK não grava")
            continue
        seen.append(kind)
        start, stop, what = places[kind]
        if kind == "app" and (not app or off != app[3]):
            out.append(f"{name}: o app vai em {hex(off)}, não no ota_0 da tabela")
        elif kind == "boot_app0" and (not ota or off != ota[3]):
            out.append(f"boot_app0.bin vai em {hex(off)}, não na otadata da tabela")
        elif off != start or off + size > stop:
            out.append(f"{name} em {hex(off)}..{hex(off + size)}: fora do lugar de {what}"
                       + (f" ({hex(start)}..{hex(stop)})" if start is not None else ""))
    if "app" not in seen:
        out.append("o upload não grava o app")
    for kind in places:
        if seen.count(kind) != 1 and (kind != "app" or kind in seen):
            out.append(f"o upload grava {seen.count(kind)} vez(es) a imagem {kind} (esperada 1)")
    return out


def properties(base, fqbn, sketch, expanded=True):
    """The build properties arduino-cli resolves for this board and sketch (expanded, or as the core writes them)."""
    r = run(base + ["compile", "-b", fqbn, "--show-properties" + ("" if expanded else "=unexpanded"), sketch])
    if r.returncode != 0:
        raise RuntimeError("arduino-cli compile --show-properties falhou:\n" + r.stdout + r.stderr)
    return dict(ln.split("=", 1) for ln in r.stdout.splitlines() if "=" in ln)


def expand(text, props):
    return re.sub(r"\{([\w.]+)\}", lambda m: props.get(m.group(1), m.group(0)), text)


def tool_problems(raw, props):
    """What keeps the core's upload.pattern_args, the plan checked here, from being the command of this upload: a
    board whose serial upload is not the core's esptool_py, or an esptool_py whose pattern does not take it."""
    out = []
    tool = props.get("upload.tool.default") or props.get("upload.tool")
    if tool != "esptool_py":
        out.append(f"a placa grava pela ferramenta {tool!r}, não pela esptool_py do core")
    if "{upload.pattern_args}" not in raw.get("tools.esptool_py.upload.pattern", ""):
        out.append("o padrão de upload da esptool_py não usa {upload.pattern_args} (o core mudou)")
    return out


def upload_plan(raw, props, table, bpath, project, port):
    """(images, problems) of the core's own upload with this table, from the core's properties (raw: as the core
    writes them; props: expanded): the images its pattern writes and what refuses it (nothing is written then)."""
    command = expand(raw["tools.esptool_py.upload.pattern_args"],
                     dict(props, **{"build.path": bpath.replace(os.sep, "/"), "build.project_name": project,
                                    "serial.port": port}))
    planned, problems = write_flash(command)
    m = re.fullmatch(r"(\d+)MB", props.get("build.flash_size", ""))
    if not m:
        problems.append(f"build.flash_size ilegível: {props.get('build.flash_size')!r}")
    problems += tool_problems(raw, props)
    problems += layout_problems(planned, table, int(m.group(1)) * 1024 * 1024 if m else 0, props.get("build.mcu"))
    problems += [f"propriedade não resolvida no comando: {p}" for p in re.findall(r"\{[\w.]+\}", command)]
    return planned, problems


def upload(base, fqbn, port, sketch, bpath, table):
    """The core's own upload, checked against the table before (nothing written when it fails) and after; (rc, log)."""
    raw, props = properties(base, fqbn, sketch, False), properties(base, fqbn, sketch)
    planned, problems = upload_plan(raw, props, table, bpath, os.path.basename(sketch) + ".ino", port)
    plan = ", ".join(f"{hex(o)} {os.path.basename(p)}" for o, p in planned)
    if problems:
        return 1, f"upload recusado (nada gravado): {plan}\n" + "\n".join(problems)
    r = run(base + ["upload", "-v", "-b", fqbn, "-p", port, "--input-dir", bpath, sketch])
    log = r.stdout + r.stderr
    ran, ran_problems = write_flash(next((ln for ln in log.splitlines() if "write-flash" in ln), ""))

    def norm(images):
        return [(o, os.path.normcase(os.path.normpath(p))) for o, p in images]

    if norm(ran) != norm(planned) or ran_problems:
        return 1, log + f"\no comando do arduino-cli não é o planejado ({plan}): {ran} {'; '.join(ran_problems)}"
    return r.returncode, log + ("\ngravado: " if r.returncode == 0 else "\no upload falhou; o comando era: ") + plan


def run(cmd, log=None):
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if log:
        with open(log, "w", encoding="utf-8") as f:
            f.write(" ".join(cmd) + "\n\n" + r.stdout + r.stderr)
    return r


def check_core(base):
    r = run(base + ["core", "list", "--format", "json"])
    if r.returncode != 0:
        raise RuntimeError("arduino-cli core list falhou:\n" + r.stdout + r.stderr)
    data = json.loads(r.stdout or "{}")
    plats = data.get("platforms", data) if isinstance(data, dict) else data
    for p in plats or []:
        pid = p.get("id") or p.get("ID")
        ver = p.get("installed_version") or p.get("installed") or p.get("Installed")
        if pid == CORE:
            if ver != CORE_VERSION:
                raise RuntimeError(f"o core {CORE} instalado é o {ver}; o fixado é o {CORE_VERSION}")
            return ver
    raise RuntimeError(f"o core {CORE} {CORE_VERSION} não está instalado")


def slug(fqbn):
    """The FQBN as a folder's name: its options (EraseFlash=all, a,b) would break the core's recipes on Windows."""
    return re.sub(r"[^\w.-]", "_", fqbn)


def sizes(text):
    f, r = SIZE_FLASH.search(text), SIZE_RAM.search(text)
    return (int(f.group(1)), int(f.group(3)), int(r.group(1)), int(r.group(4))) if f and r else None


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--cli", default=os.environ.get("ARDUINO_CLI", "arduino-cli"))
    ap.add_argument("--config", default=os.environ.get("ARDUINO_CLI_CONFIG"))
    ap.add_argument("--fqbn", action="append")
    ap.add_argument("--example", default="Hello")
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "arduino-build"))
    ap.add_argument("--endpoint")
    ap.add_argument("--roots")
    ap.add_argument("--order-keys")
    ap.add_argument("--wifi-from")
    ap.add_argument("--baseline", action="store_true")
    ap.add_argument("--upload")
    ap.add_argument("--jobs", type=int, help="arduino-cli compile --jobs (the PC's limit: 2)")
    a = ap.parse_args(argv)
    fqbns = a.fqbn or FQBNS
    if (a.endpoint is None) != (a.roots is None) or (a.upload and len(fqbns) != 1) or \
            (a.order_keys and not a.endpoint):
        ap.error("--endpoint e --roots andam juntos; --order-keys só com --endpoint; --upload pede um --fqbn só")
    try:
        sys.stdout.reconfigure(errors="backslashreplace")
    except (AttributeError, ValueError):
        pass
    base = [a.cli] + (["--config-file", a.config] if a.config else [])
    os.makedirs(a.out, exist_ok=True)
    try:
        print(f"core {CORE} {check_core(base)}; {run(base + ['version']).stdout.strip()}")
        lib = pack_arduino.pack(os.path.join(a.out, "lib"), a.endpoint, a.roots, a.order_keys)
        problems = pack_arduino.package_problems(lib, a.endpoint is not None)
        if problems:
            raise RuntimeError("pacote reprovado:\n" + "\n".join(problems))
        example = os.path.join(lib, "examples", a.example)
        sketch = os.path.join(a.out, "sketch", a.example)
        wifi = None
        if a.wifi_from:
            wifi = wifi_of(a.wifi_from)
            for ln in test_sketch(example, sketch, *wifi):
                print(f"teste: {ln}")
        else:
            if os.path.exists(sketch):
                shutil.rmtree(sketch)
            shutil.copytree(example, sketch)
        # the SDK's table as the package's example carries it (package_problems checked it against the SDK's): the
        # core takes partitions.csv from the sketch's folder
        table = os.path.join(sketch, "partitions.csv")
        app_size = next(r[4] for r in table_rows(table) if r[1] == "app" and r[2] == "ota_0")
    except (RuntimeError, ValueError, OSError) as e:
        print(f"arduino_build: {e}")
        return 1
    if a.endpoint:
        print(f"teste: endpoint de teste {a.endpoint}, raízes de {a.roots}")
    jobs = [(f, a.example, sketch) for f in fqbns]
    if a.baseline:
        bdir = os.path.join(a.out, "sketch", "Baseline")
        os.makedirs(bdir, exist_ok=True)
        ssid, pw = wifi or ("rede", "senha")
        with open(os.path.join(bdir, "Baseline.ino"), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"#define WIFI_SSID {c_string(ssid)}\n#define WIFI_PASSWORD {c_string(pw)}\n" + BASELINE)
        shutil.copy(table, os.path.join(bdir, "partitions.csv"))
        jobs += [(f, "Baseline", bdir) for f in fqbns]
    failed = 0
    results = {}
    for fqbn, name, sk in jobs:
        bpath = os.path.join(a.out, "out", name, slug(fqbn))
        log = os.path.join(a.out, f"{name}-{slug(fqbn)}.log")
        r = run(base + ["compile", "-b", fqbn] + (["--jobs", str(a.jobs)] if a.jobs else []) + ["--library", lib, "--build-path", bpath, "--warnings", "default",
                        "--build-property", f"upload.maximum_size={app_size}", sk], log)
        s = sizes(r.stdout + r.stderr)
        if r.returncode != 0 or s is None:
            failed += 1
            print(f"FALHOU  {name} {fqbn} (log: {log})")
            print("\n".join((r.stdout + r.stderr).strip().splitlines()[-25:]))
            continue
        results[(name, fqbn)] = s
        print(f"ok      {name} {fqbn}: flash {s[0]} de {s[1]} B, RAM estática {s[2]} de {s[3]} B")
    for fqbn in fqbns:
        h, b = results.get((a.example, fqbn)), results.get(("Baseline", fqbn))
        if h and b:
            print(f"SDK     {fqbn}: +{h[0] - b[0]} B de flash, +{h[2] - b[2]} B de RAM estática sobre o Wi-Fi só")
    if a.upload and not failed:
        fqbn = fqbns[0]
        try:
            rc, log = upload(base, fqbn, a.upload, sketch,
                             os.path.join(a.out, "out", a.example, slug(fqbn)), table)
        except (RuntimeError, OSError, KeyError, ValueError) as e:
            rc, log = 1, f"upload: {e}"
        print(log)
        failed += rc != 0
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

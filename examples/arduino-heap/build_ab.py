#!/usr/bin/env python3
"""Builds the binaries of the heap A/B on the Arduino core (F2 T11.3): one sdkconfig option of the core at a time.

    python examples/arduino-heap/build_ab.py --wifi-from FILE --endpoint HOST:PORT --roots FILE
                                             [--chips esp32,esp32c3] [--variants A0-base,A1-asym,...]
                                             [--out DIR] [--no-b0] [--no-idf] [--jobs N]

The precompiled core 3.3.12 cannot take another sdkconfig, so the variants build the core the way
esp32-arduino-lib-builder does: an ESP-IDF project with the core as a component, in the Docker image of the very ESP-IDF
the core's libraries were built with (espressif/idf:v5.5.5, commit b774170ff46 of versions.txt; the image's digest and
commit are checked), its sdkconfig the core's own (tools/<chip>-libs/3.3.12/sdkconfig) plus the variant's lines
(variants/*.cfg). Each variant differs from the one it is compared to by one option (README.md); after the build, the
script compares each sdkconfig with the base's and with the one it is compared to, and fails when a key outside the
variant's family changed against the base, a key other than its own option changed against the other, or a line of
the variant did not take.

Built per chip, into <out>/bin/<chip>/<name>/ (bootloader, partition table, app, flash_args, sdkconfig, sizes):
  A0-base ... R1-in4k, ctl16k   the core as a component (Docker), the sketch HeapAB with the shell
  B0-arduino-cli                the same sketch by arduino-cli on the precompiled core: the bridge, A0 must equal it
  IDF-led                       the LED example of the IDF (sdkconfig.test; heap=1 at the board), the 2.3x of F0 T7.14

Test only, never a release: the Wi-Fi comes from an sdkconfig.local (tools/arduino_build.py --wifi-from), the
endpoint and its roots go into the packed library (tools/pack_arduino.py --endpoint) and into the IDF example's
sdkconfig; everything is written under <out>, outside git. Exit 0 when every build passes and every delta holds."""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import arduino_build  # noqa: E402
import pack_arduino  # noqa: E402

IMAGE = "espressif/idf:v5.5.5"
IMAGE_DIGEST = "sha256:a9231d0697ab8f7517cc072e93b7c83e04907bfbfba80b6440d7dbbf90665cf2"
IDF_COMMIT = "b774170ff46c393eeb5e495ea37936038d3f4f4f"  # versions.txt of the core 3.3.12: "esp-idf: v5.5.5 b774170ff46"
CORE_VERSION = arduino_build.CORE_VERSION
CHIPS = ["esp32", "esp32c3"]
FQBN = {"esp32": "esp32:esp32:esp32", "esp32c3": "esp32:esp32:esp32c3:CDCOnBoot=cdc"}
CDC = {"esp32": False, "esp32c3": True}  # the C3 of the test setup has only its native USB-Serial/JTAG
# variant: (compared to, keys allowed to change against the base: a regex)
VARIANTS = {
    "A0-base": (None, None),
    "A1-asym": ("A0-base", r"^CONFIG_MBEDTLS_(ASYMMETRIC_CONTENT_LEN|SSL_(IN|OUT|MAX)_CONTENT_LEN)$"),
    "A2-nodtls": ("A1-asym", r"^CONFIG_MBEDTLS_(ASYMMETRIC_CONTENT_LEN|SSL_(IN|OUT|MAX)_CONTENT_LEN|SSL_PROTO_DTLS|"
                             r"SSL_DTLS_\w+)$"),
    "A3-dyn": ("A2-nodtls", r"^CONFIG_MBEDTLS_(ASYMMETRIC_CONTENT_LEN|SSL_(IN|OUT|MAX)_CONTENT_LEN|SSL_PROTO_DTLS|"
                            r"SSL_DTLS_\w+|DYNAMIC_\w+)$"),
    "A4-freecfg": ("A3-dyn", r"^CONFIG_MBEDTLS_(ASYMMETRIC_CONTENT_LEN|SSL_(IN|OUT|MAX)_CONTENT_LEN|SSL_PROTO_DTLS|"
                            r"SSL_DTLS_\w+|DYNAMIC_\w+)$"),
    "A5-freeca": ("A4-freecfg", r"^CONFIG_MBEDTLS_(ASYMMETRIC_CONTENT_LEN|SSL_(IN|OUT|MAX)_CONTENT_LEN|SSL_PROTO_DTLS|"
                                r"SSL_DTLS_\w+|DYNAMIC_\w+)$"),
    "A6-nopoison": ("A5-freeca", r"^CONFIG_(MBEDTLS_(ASYMMETRIC_CONTENT_LEN|SSL_(IN|OUT|MAX)_CONTENT_LEN|"
                                  r"SSL_PROTO_DTLS|SSL_DTLS_\w+|DYNAMIC_\w+)|HEAP_POISONING_\w+)$"),
    "P1-nopoison": ("A0-base", r"^CONFIG_HEAP_POISONING_\w+$"),
    "R1-in4k": ("A1-asym", r"^CONFIG_MBEDTLS_(ASYMMETRIC_CONTENT_LEN|SSL_(IN|OUT|MAX)_CONTENT_LEN)$"),
    "ctl16k": ("A0-base", r"^$"),
}
# variant: the keys allowed to change against the one it is compared to (its one option and what the Kconfig drags)
OWN = {
    "A1-asym": r"^CONFIG_MBEDTLS_(ASYMMETRIC_CONTENT_LEN|SSL_(IN|OUT|MAX)_CONTENT_LEN)$",
    "A2-nodtls": r"^CONFIG_MBEDTLS_(SSL_PROTO_DTLS|SSL_DTLS_\w+)$",
    "A3-dyn": r"^CONFIG_MBEDTLS_DYNAMIC_BUFFER$",
    "A4-freecfg": r"^CONFIG_MBEDTLS_DYNAMIC_FREE_(CONFIG_DATA|CA_CERT)$",
    "A5-freeca": r"^CONFIG_MBEDTLS_DYNAMIC_FREE_CA_CERT$",
    "A6-nopoison": r"^CONFIG_HEAP_POISONING_\w+$",
    "P1-nopoison": r"^CONFIG_HEAP_POISONING_\w+$",
    "R1-in4k": r"^CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN$",
    "ctl16k": r"^$",
}
HOLD_BOOT = {"ctl16k"}


def log(msg):
    print(msg, flush=True)


def run(cmd, check=True, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", **kw)
    if check and r.returncode != 0:
        raise RuntimeError(f"falhou ({r.returncode}): {' '.join(cmd)}\n{(r.stdout + r.stderr)[-4000:]}")
    return r


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def load_sdkconfig(path):
    d = {}
    with open(path, encoding="utf-8") as f:
        for ln in f:
            ln = ln.strip()
            m = re.match(r"^(CONFIG_\w+)=(.*)$", ln)
            if m:
                d[m.group(1)] = m.group(2)
                continue
            m = re.match(r"^# (CONFIG_\w+) is not set$", ln)
            if m:
                d[m.group(1)] = "n"
    return d


def variant_lines(path):
    out = {}
    with open(path, encoding="utf-8") as f:
        for ln in f:
            m = re.match(r"^(CONFIG_\w+)=(.*)$", ln.strip())
            if m:
                out[m.group(1)] = m.group(2)
    return out


def arduino_data(config):
    with open(config, encoding="utf-8") as f:
        m = re.search(r"^\s*data:\s*(\S+)\s*$", f.read(), re.M)
    if not m:
        raise RuntimeError(f"{config}: sem directories.data")
    return m.group(1)


class Box:
    """The container the variants build in: the IDF image pinned, <out> on /host, the core on /core (read only)."""

    def __init__(self, name, out, core, coretools):
        self.name = name
        r = run(["docker", "inspect", name], check=False)
        if r.returncode != 0:
            run(["docker", "run", "-d", "--name", name, "-v", f"{out}:/host", "-v", f"{core}:/core:ro",
                 "-v", f"{coretools}:/coretools:ro", IMAGE, "sleep", "infinity"])
            log(f"contêiner {name} criado")
            r = run(["docker", "inspect", name])
        info = json.loads(r.stdout)[0]
        if "/host" not in {m["Destination"] for m in info["Mounts"]} or not info["State"]["Running"]:
            raise RuntimeError(f"o contêiner {name} existe sem /host ou parado: remova-o ou use --container")
        img = json.loads(run(["docker", "image", "inspect", IMAGE]).stdout)[0]
        if not any(d.endswith(IMAGE_DIGEST) for d in img.get("RepoDigests", [])):
            raise RuntimeError(f"{IMAGE} não é o digest fixado {IMAGE_DIGEST}: {img.get('RepoDigests')}")
        # a container kept from an earlier run (its ccache) runs the image it was created from, not the tag's of today
        if info.get("Image") != img.get("Id"):
            raise RuntimeError(f"o contêiner {name} roda a imagem {info.get('Image')}, não a fixada ({img.get('Id')}): "
                               "remova-o")
        head = self.sh("cd $IDF_PATH && git rev-parse HEAD").strip()
        if head != IDF_COMMIT:
            raise RuntimeError(f"o IDF do contêiner é {head}; o do core {CORE_VERSION} é {IDF_COMMIT}")

    def sh(self, script, check=True):
        r = run(["docker", "exec", self.name, "bash", "-lc", ". $IDF_PATH/export.sh >/dev/null 2>&1; " + script],
                check=False)
        if check and r.returncode != 0:
            raise RuntimeError(f"no contêiner ({r.returncode}): {script}\n{(r.stdout + r.stderr)[-6000:]}")
        return r.stdout + r.stderr


def stage_sketch(a, out):
    """The packed library and the test setup copy of HeapAB (only the Wi-Fi line differs, checked)."""
    lib = pack_arduino.pack(os.path.join(out, "lib"), a.endpoint, a.roots)
    problems = pack_arduino.package_problems(lib, True)
    if problems:
        raise RuntimeError("pacote reprovado:\n" + "\n".join(problems))
    ssid, pw = arduino_build.wifi_of(a.wifi_from)
    sketch = os.path.join(out, "sketch", "HeapAB")
    for ln in arduino_build.test_sketch(os.path.join(HERE, "HeapAB"), sketch, ssid, pw):
        log(f"teste: {ln}")
    shutil.copy(os.path.join(lib, "examples", "Hello", "devui_bundle.h"), sketch)
    return lib, sketch


def stage_project(out, chip, lib, sketch, coresdk):
    proj = os.path.join(out, "proj", chip)
    if os.path.exists(proj):
        shutil.rmtree(proj)
    shutil.copytree(os.path.join(HERE, "idf"), proj)
    shutil.copytree(os.path.join(HERE, "variants"), os.path.join(proj, "variants"))
    shutil.copytree(os.path.join(lib, "src"), os.path.join(proj, "components", "ThingFace", "src"))
    with open(os.path.join(sketch, "HeapAB.ino"), encoding="utf-8") as f:
        ino = f.read()
    with open(os.path.join(proj, "main", "HeapAB.cpp"), "w", encoding="utf-8", newline="\n") as f:
        f.write("#include <Arduino.h> /* what the Arduino builder adds to a sketch */\n" + ino)
    shutil.copy(os.path.join(sketch, "devui_bundle.h"), os.path.join(proj, "main"))
    shutil.copy(coresdk, os.path.join(proj, "sdkconfig.core"))
    lock = os.path.join(HERE, "idf", f"dependencies.lock.{chip}")
    return proj, os.path.exists(lock)


def collect(box, chip, name, wproj, bdir, dest):
    os.makedirs(dest, exist_ok=True)
    box.sh(f"cd {bdir} && cp heapab.bin bootloader/bootloader.bin partition_table/partition-table.bin "
           f"flash_args sdkconfig /host/bin/{chip}/{name}/ && (cp ota_data_initial.bin /host/bin/{chip}/{name}/ || true) "
           f"&& sed -i 's#bootloader/##; s#partition_table/##' /host/bin/{chip}/{name}/flash_args "
           f"&& cd {wproj} && (idf.py -B {bdir} size > /host/bin/{chip}/{name}/size.txt 2>&1 || true)")


def build_chip(a, box, out, lib, sketch, data, chip, results):
    """The variants of one chip one after another in one build folder, the sdkconfig born again from the defaults each
    time, with ccache: a source whose preprocessed text the variant does not change is not compiled again."""
    coresdk = os.path.join(data, "packages", "esp32", "tools", f"{chip}-libs", CORE_VERSION, "sdkconfig")
    proj, has_lock = stage_project(out, chip, lib, sketch, coresdk)
    wproj = f"/work/{chip}"
    bdir = f"{wproj}/build/cur"
    box.sh(f"rm -rf {wproj} && mkdir -p /work && cp -r /host/proj/{chip} {wproj} && "
           f"rm -rf {wproj}/components/arduino && cp -r /core {wproj}/components/arduino && mkdir -p {wproj}/build "
           f"/host/logs/{chip}")
    order = [v for v in a.variants if v == "A0-base"] + [v for v in a.variants if v != "A0-base"]
    for v in order:
        t0 = time.time()
        defaults = f"sdkconfig.core;variants/common.cfg;variants/common.{chip}.cfg;variants/{v}.cfg"
        cmd = (f"cd {wproj} && rm -f {bdir}/sdkconfig {bdir}/heapab.bin && idf.py --ccache -B {bdir} "
               f"-D IDF_TARGET={chip} -D SDKCONFIG={bdir}/sdkconfig -D 'SDKCONFIG_DEFAULTS={defaults}' "
               f"-D HEAPAB_VARIANT={v} -D HEAPAB_HOLD_BOOT={1 if v in HOLD_BOOT else 0} "
               f"-D HEAPAB_CDC_ON_BOOT={1 if CDC[chip] else 0} build > /host/logs/{chip}/{v}.log 2>&1")
        box.sh(cmd, check=False)
        logp = os.path.join(out, "logs", chip, v + ".log")
        ok = os.path.exists(logp) and "Project build complete" in open(logp, encoding="utf-8", errors="replace").read()
        if not ok:
            log(f"FALHOU  {chip} {v} ({time.time() - t0:.0f} s): {logp}")
            results[(chip, v)] = None
            continue
        if v == "A0-base" and not has_lock:
            box.sh(f"cp {wproj}/dependencies.lock.{chip} /host/proj/{chip}/ 2>/dev/null || true")
        dest = os.path.join(out, "bin", chip, v)
        if os.path.exists(dest):
            shutil.rmtree(dest)
        box.sh(f"mkdir -p /host/bin/{chip}/{v}")
        collect(box, chip, v, wproj, bdir, dest)
        results[(chip, v)] = dest
        log(f"ok      {chip} {v} ({time.time() - t0:.0f} s)")


def build_variants(a, box, out, lib, sketch, data):
    """The chips side by side (one thread each), each in its own folder of the container."""
    import threading
    results = {}
    errors = []

    def one(chip):
        try:
            build_chip(a, box, out, lib, sketch, data, chip, results)
        except (RuntimeError, OSError) as e:
            errors.append(f"{chip}: {e}")

    threads = [threading.Thread(target=one, args=(c,)) for c in a.chips]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    if errors:
        raise RuntimeError("; ".join(errors))
    return results


def changed_keys(a, b):
    """The keys whose value differs; a bool the Kconfig hides (its dependency unmet) is absent: the same as "n"."""
    return sorted(k for k in set(a) | set(b) if a.get(k, "n") != b.get(k, "n"))


def check_deltas(a, out, results):
    """Each variant against the base: every key that changed is in the variant's family, and each line it sets took;
    and against the one it is compared to (when built): only its own option changed (OWN), one at a time."""
    bad = 0
    report = {}
    for chip in a.chips:
        base_p = results.get((chip, "A0-base"))
        if not base_p:
            continue
        base = load_sdkconfig(os.path.join(base_p, "sdkconfig"))
        for v in a.variants:
            p = results.get((chip, v))
            if not p:
                continue
            cfg = load_sdkconfig(os.path.join(p, "sdkconfig"))
            changed = changed_keys(base, cfg)
            fam = VARIANTS[v][1]
            outside = [k for k in changed if not (fam and re.match(fam, k))]
            want = variant_lines(os.path.join(HERE, "variants", v + ".cfg"))
            missed = [k for k, val in want.items() if cfg.get(k, "n") != val]
            ref = VARIANTS[v][0]
            ref_p = results.get((chip, ref)) if ref else None
            if ref_p:
                own = OWN[v]
                vs_ref = changed_keys(load_sdkconfig(os.path.join(ref_p, "sdkconfig")), cfg)
                outside += [f"{k} (contra {ref})" for k in vs_ref if not re.match(own, k)]
            report[f"{chip}/{v}"] = {k: [base.get(k, "-"), cfg.get(k, "-")] for k in changed}
            if outside or missed:
                bad += 1
                log(f"DELTA   {chip} {v}: fora da família {outside}; linhas que não pegaram {missed}")
            else:
                log(f"delta   {chip} {v}: {len(changed)} chaves, todas da família; "
                    + ", ".join(f"{k[len('CONFIG_'):]}={cfg.get(k, '-')}" for k in changed)[:400])
    with open(os.path.join(out, "bin", "deltas.json"), "w", encoding="utf-8") as f:
        json.dump(report, f, indent=1, sort_keys=True)
    return bad


def build_b0(a, out, sketch, lib):
    """The bridge: the same sketch by arduino-cli on the precompiled core, flashed the way arduino-cli uploads it."""
    base = [a.cli, "--config-file", a.config]
    data = arduino_data(a.config)
    hw = os.path.join(data, "packages", "esp32", "hardware", "esp32", CORE_VERSION)
    res = {}
    b0 = os.path.join(out, "sketch-b0", "HeapAB")
    if os.path.exists(b0):
        shutil.rmtree(b0)
    shutil.copytree(sketch, b0)
    with open(os.path.join(b0, "heapab_variant.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write('#define HEAPAB_VARIANT "B0-arduino-cli"\n#define HEAPAB_HOLD_BOOT 0\n')
    for chip in a.chips:
        t0 = time.time()
        dest = os.path.join(out, "bin", chip, "B0-arduino-cli")
        os.makedirs(dest, exist_ok=True)
        bpath = os.path.join(out, "b0-build", chip)
        r = run(base + ["compile", "-b", FQBN[chip], "--library", lib, "--build-path", bpath, "--output-dir", dest,
                        "--warnings", "default", b0], check=False)
        with open(os.path.join(dest, "compile.log"), "w", encoding="utf-8") as f:
            f.write(r.stdout + r.stderr)
        s = arduino_build.sizes(r.stdout + r.stderr)
        if r.returncode != 0 or s is None:
            log(f"FALHOU  {chip} B0-arduino-cli: {os.path.join(dest, 'compile.log')}")
            res[chip] = None
            continue
        for extra in ("HeapAB.ino.merged.bin", "HeapAB.ino.map"):  # not flashed; the .elf stays for a backtrace
            if os.path.exists(os.path.join(dest, extra)):
                os.remove(os.path.join(dest, extra))
        shutil.copy(os.path.join(hw, "tools", "partitions", "boot_app0.bin"), dest)
        boot = "0x1000" if chip == "esp32" else "0x0"
        with open(os.path.join(dest, "flash_args"), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"--flash-mode dio --flash-freq {'40m' if chip == 'esp32' else '80m'} --flash-size 4MB\n"
                    f"{boot} HeapAB.ino.bootloader.bin\n0x8000 HeapAB.ino.partitions.bin\n0xe000 boot_app0.bin\n"
                    f"0x10000 HeapAB.ino.bin\n")
        res[chip] = dest
        log(f"ok      {chip} B0-arduino-cli: flash {s[0]} B, RAM estática {s[2]} B ({time.time() - t0:.0f} s)")
    return res


def build_idf_led(a, box, out):
    """The LED example of the IDF with its test firmware (heap=1 at the board), against the same endpoint."""
    ssid, pw = arduino_build.wifi_of(a.wifi_from)
    host, port = a.endpoint.rsplit(":", 1)
    stage = os.path.join(out, "idf-led")
    if os.path.exists(stage):
        shutil.rmtree(stage)
    os.makedirs(stage)
    with open(os.path.join(stage, "sdkconfig.local"), "w", encoding="utf-8", newline="\n") as f:
        f.write(f"CONFIG_EXAMPLE_WIFI_SSID={arduino_build.c_string(ssid)}\n"
                f"CONFIG_EXAMPLE_WIFI_PASSWORD={arduino_build.c_string(pw)}\n"
                f'CONFIG_EXAMPLE_GATEWAY_HOST="{host}"\nCONFIG_EXAMPLE_GATEWAY_PORT={int(port)}\n')
    shutil.copy(a.roots, os.path.join(stage, "ca.pem"))
    # the SDK as git has it (the worktree's index and files), without builds
    box.sh("rm -rf /work/sdk && mkdir -p /work/sdk")
    files = run(["git", "-C", ROOT, "ls-files", "-z", "--cached", "--others", "--exclude-standard"]).stdout.split("\0")
    tree = os.path.join(out, "sdk-tree")
    if os.path.exists(tree):
        shutil.rmtree(tree)
    for rel in files:
        if not rel or rel.startswith("build/") or not os.path.isfile(os.path.join(ROOT, rel)):
            continue
        dst = os.path.join(tree, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(os.path.join(ROOT, rel), dst)
    box.sh("cp -r /host/sdk-tree/. /work/sdk/ && cp /host/idf-led/sdkconfig.local /work/sdk/examples/led/ && "
           "cp /host/idf-led/ca.pem /work/sdk/examples/led/main/ca.pem")
    res = {}
    for chip in a.chips:
        t0 = time.time()
        bdir = f"/work/sdk/examples/led/build/{chip}-heapab"
        r = box.sh(f"mkdir -p /work/sdk/examples/led/build && cd /work/sdk/examples/led && idf.py -B {bdir} -D IDF_TARGET={chip} -D SDKCONFIG={bdir}/sdkconfig "
                   f"-D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local;sdkconfig.test' build > {bdir}.log 2>&1;"
                   f" rc=$?; mkdir -p /host/logs/{chip}; cp {bdir}.log /host/logs/{chip}/IDF-led.log; exit $rc",
                   check=False)
        logp = os.path.join(out, "logs", chip, "IDF-led.log")
        if not os.path.exists(logp) or "Project build complete" not in open(logp, encoding="utf-8",
                                                                             errors="replace").read():
            log(f"FALHOU  {chip} IDF-led: {logp}\n{r[-2000:]}")
            res[chip] = None
            continue
        dest = os.path.join(out, "bin", chip, "IDF-led")
        os.makedirs(dest, exist_ok=True)
        box.sh(f"cd {bdir} && cp devui_led.bin bootloader/bootloader.bin partition_table/partition-table.bin "
               f"flash_args sdkconfig /host/bin/{chip}/IDF-led/ && (cp ota_data_initial.bin /host/bin/{chip}/IDF-led/ "
               f"|| true) && sed -i 's#bootloader/##; s#partition_table/##' /host/bin/{chip}/IDF-led/flash_args && "
               f"cd /work/sdk/examples/led && (idf.py -B {bdir} size > /host/bin/{chip}/IDF-led/size.txt 2>&1 || true)")
        res[chip] = dest
        log(f"ok      {chip} IDF-led ({time.time() - t0:.0f} s)")
    return res


def manifest(out):
    rows = []
    for chip in sorted(os.listdir(os.path.join(out, "bin"))):
        cdir = os.path.join(out, "bin", chip)
        if not os.path.isdir(cdir):
            continue
        for name in sorted(os.listdir(cdir)):
            d = os.path.join(cdir, name)
            # every image flash_args names is in the folder, so write-flash @flash_args runs from inside it
            with open(os.path.join(d, "flash_args"), encoding="utf-8") as f:
                for ln in f:
                    parts = ln.split()
                    if len(parts) == 2 and parts[0].startswith("0x") and not os.path.isfile(os.path.join(d, parts[1])):
                        raise RuntimeError(f"{chip}/{name}/flash_args cita {parts[1]}, que não está na pasta")
            for fn in sorted(os.listdir(d)):
                if fn.endswith(".bin"):
                    p = os.path.join(d, fn)
                    rows.append({"chip": chip, "variant": name, "file": fn, "bytes": os.path.getsize(p),
                                 "sha256": sha256(p)})
    with open(os.path.join(out, "bin", "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(rows, f, indent=1)
    return rows


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--wifi-from", required=True)
    ap.add_argument("--endpoint", required=True)
    ap.add_argument("--roots", required=True)
    ap.add_argument("--chips", default=",".join(CHIPS))
    ap.add_argument("--variants", default=",".join(VARIANTS))
    ap.add_argument("--out", default=os.path.join(ROOT, "build", "heap-ab"))
    ap.add_argument("--container", default="heap-arduino-ab")
    ap.add_argument("--cli", default=os.environ.get("ARDUINO_CLI", "arduino-cli"))
    ap.add_argument("--config", default=os.environ.get("ARDUINO_CLI_CONFIG"))
    ap.add_argument("--no-b0", action="store_true")
    ap.add_argument("--no-idf", action="store_true")
    a = ap.parse_args(argv)
    a.chips = [c for c in a.chips.split(",") if c]
    a.variants = [v for v in a.variants.split(",") if v]
    for c in a.chips:
        if c not in CHIPS:
            ap.error(f"chip {c}: só {CHIPS}")
    for v in a.variants:
        if v not in VARIANTS:
            ap.error(f"variante {v}: só {list(VARIANTS)}")
    if a.config is None:
        ap.error("--config (o arduino-cli.yaml do core fixado) é obrigatório")
    try:
        sys.stdout.reconfigure(errors="backslashreplace")
    except (AttributeError, ValueError):
        pass
    out = os.path.abspath(a.out)
    os.makedirs(os.path.join(out, "bin"), exist_ok=True)
    data = arduino_data(a.config)
    core = os.path.join(data, "packages", "esp32", "hardware", "esp32", CORE_VERSION)
    try:
        log(f"core esp32 {CORE_VERSION}: {core}")
        for chip in a.chips:
            vt = open(os.path.join(data, "packages", "esp32", "tools", f"{chip}-libs", CORE_VERSION, "versions.txt"),
                      encoding="utf-8").read()
            if f"esp-idf: v5.5.5 {IDF_COMMIT[:11]}" not in vt:
                raise RuntimeError(f"{chip}: o versions.txt do core não cita o IDF {IDF_COMMIT[:11]}")
        lib, sketch = stage_sketch(a, out)
        box = Box(a.container, out, core, os.path.join(data, "packages", "esp32", "tools"))
        log(f"contêiner {a.container}: {IMAGE}@{IMAGE_DIGEST[:19]}..., IDF {IDF_COMMIT[:11]}")
        results = build_variants(a, box, out, lib, sketch, data)
        bad = check_deltas(a, out, results)
        b0 = {} if a.no_b0 else build_b0(a, out, sketch, lib)
        idf = {} if a.no_idf else build_idf_led(a, box, out)
    except (RuntimeError, ValueError, OSError) as e:
        log(f"build_ab: {e}")
        return 1
    try:
        rows = manifest(out)
    except (RuntimeError, OSError) as e:
        log(f"build_ab: {e}")
        return 1
    log(f"manifesto: {len(rows)} imagens em {os.path.join(out, 'bin', 'manifest.json')}")
    failed = [k for k, v in results.items() if v is None] + [k for k, v in b0.items() if v is None] + \
             [k for k, v in idf.items() if v is None]
    if failed:
        log(f"falharam: {failed}")
    return 1 if failed or bad else 0


if __name__ == "__main__":
    sys.exit(main())

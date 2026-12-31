#!/usr/bin/env python3
"""The SDK's three packages for the registries (F2 T12.6), each checked by its registry's own tool, with nothing sent:
the publication is TM.6's, by the maintainer's order (no `compote component upload`, not even --dry-run, which uploads
for validation; no `pio pkg publish`; no request to the Arduino Library Manager).

    python tools/check_registries.py <out dir> [--so idf,arduino,pio,arduino8266] [--ferramentas <dir>]

  idf      tools/pack_component.py, then `compote -W component pack` (the Component Manager's own packing, which
           validates the manifest; warnings fail): the archive must hold the package's files, all of them, and its
           manifest the same version and dependencies; then an empty ESP-IDF project takes the SDK from that archive
           only (unpacked, by its declared dependency thingface/devui with override_path) and `idf.py reconfigure`
           must resolve it, with esp_websocket_client from the Registry, in its dependencies.lock and in the build's
           components. The same for the optional thingface/devui_ota (P87, T39.5): packed by compote, and taken by
           the same empty project from its archive, with its REQUIRES devui resolved to the package of devui.
           Needs the ESP-IDF environment (idf.py and compote on the PATH, or $COMPOTE).
  arduino  tools/pack_arduino.py, then `arduino-lint --library-manager update --compliance strict` on it (the check of
           a library that is in the Library Manager already, as ThingFace is since 29/12/2026; it reads the Library
           Manager's index, which needs the network), with no error and no warning; the controls: the same package
           without ThingFace.h must warn by LS008, and named "ArduinoThingFace" must fail arduino-lint, by the rule of
           that prefix; then
           the package zipped as the Library Manager serves it is installed by `arduino-cli lib install --zip-path`
           into an empty sketchbook of its own, which must list ThingFace with the SDK's version and the same files.
  pio      the same package (library.json, F2 T12.6), `pio pkg pack` (PlatformIO's packing, which validates the
           manifest by its schema): the tarball must hold every file of the package (with no `export` field,
           PlatformIO would drop extras/ and the example's web/index.html); then an empty PlatformIO project installs
           it from the tarball (`pio pkg install -l file://...`), and `pio pkg list` must show ThingFace with the SDK's
           version and the same files.
  arduino8266  the same package compiled for the ESP8266 (D2, 18/10; N4 of the review of 21/10), so a change of the
           core or of the port that breaks the build on the real core fails here and not on the board: the core
           esp8266:esp8266 3.1.2 (20/03/2023, the port's), installed by the pinned arduino-cli from the core's board
           index (the archives checked by the SHA-256 the index gives) into --ferramentas, once, then the package's
           examples/Hello8266 compiled for a 4 MB board (nodemcuv2, its default layout with a file system: the port
           refuses one without). The control: the same sketch calling a method DevUI does not have must fail to
           compile, naming it (the library is really in the build).

The tools, pinned (R16: an exact version, out 14 days or more when pinned; pinned on 16/10/2026), are installed by this
script into --ferramentas (default <out dir>/ferramentas), each checked by its SHA-256 before it runs, once:
    arduino-lint 1.3.0 (19/12/2024), arduino-cli 1.5.1 (05/06/2026, the test), from their GitHub releases;
    pioarduino 6.2.0 (15/09/2026, the PlatformIO core of arduino/platformio, by its wheel's hash) in a venv of its own,
    with its dependencies at the versions of arduino/platformio/penv.txt.
$ARDUINO_LINT, $ARDUINO_CLI and $PIO take a binary already installed, whose version is checked. PlatformIO runs with
a core folder of its own, under <out dir>, never ~/.platformio.

Exit 0 when every part holds; 1 with what failed; 2 on a usage error. Writes in <out dir> and --ferramentas only."""

import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.dont_write_bytecode = True
import pack_arduino  # noqa: E402
import pack_component  # noqa: E402

WIN = os.name == "nt"
EXE = ".exe" if WIN else ""
PARTS = ("idf", "arduino", "pio", "arduino8266")
CORE8266 = ("esp8266:esp8266", "3.1.2", "https://arduino.esp8266.com/stable/package_esp8266com_index.json")
FQBN8266 = "esp8266:esp8266:nodemcuv2"

# (file, sha256) of each tool's release, by system; the hashes are the ones of each release's checksums file
LINT = ("1.3.0", "https://github.com/arduino/arduino-lint/releases/download/1.3.0/", {
    "linux": ("arduino-lint_1.3.0_Linux_64bit.tar.gz",
              "181671ca174988f2601e1cdf2b40a552682db8eaa047de33117e67e70338b63e"),
    "win": ("arduino-lint_1.3.0_Windows_64bit.zip", "4170f93ab5b1d94363e6f2364632b7bdd6c7f724894031b838e737082e8f8c03"),
})
CLI = ("1.5.1", "https://github.com/arduino/arduino-cli/releases/download/v1.5.1/", {
    "linux": ("arduino-cli_1.5.1_Linux_64bit.tar.gz",
              "28a8e119c498a25607821c36cb2dc49e8463941b261a0d99091baa7bc692dd2b"),
    "win": ("arduino-cli_1.5.1_Windows_64bit.zip", "fabe42e0eb04d00e776a66178299ff95a46c623dbc260f997e58fd514853dd40"),
})
PIO_VERSION = "6.2.0"
PIO_WHEEL = ("pioarduino-6.2.0-py3-none-any.whl", "12e251cd3ee51e114ab3f12af74196358263a3983253d172b620d13ff9d9804f")
# what pioarduino 6.2.0 needs to run (its Requires-Dist, and theirs), at the versions of penv.txt
PIO_DEPS = ["ajsonrpc", "anyio", "bottle", "certifi", "charset-normalizer", "click", "colorama", "h11", "idna",
            "intelhex", "markdown-it-py", "marshmallow", "mdurl", "packaging", "pyelftools", "pygments", "pyserial",
            "requests", "rich", "rich-click", "semantic-version", "starlette", "tabulate", "typing-extensions",
            "urllib3", "uvicorn", "wsproto"]
PENV = os.path.join(ROOT, "arduino", "platformio", "penv.txt")
PIO_PLATFORM = ("https://github.com/pioarduino/platform-espressif32/releases/download/55.03.312-1/"
                "platform-espressif32.zip")
# arduino-lint's rule for a library.properties name that starts with "Arduino" (the Library Manager refuses it)
LINT_ARDUINO_PREFIX = "LP012"
# arduino-lint's rule for a library with no header named after it (a warning; ThingFace.h, decision of 16/10)
LINT_HEADER_NAME = "LS008"
# arduino-lint's summary line: the package must pass with no warning either. With none, 1.3.0 writes
# "no errors or warnings"; else "N ERRORS, M WARNINGS"
LINT_SUMMARY = re.compile(r"Linter results for projects: (?:(no) errors or warnings|(\d+) ERRORS, (\d+) WARNINGS)")


def lint_counts(log):
    """(errors, warnings) of arduino-lint's summary line for all the projects; None without exactly one."""
    found = LINT_SUMMARY.findall(log)
    if len(found) != 1:
        return None
    none, errors, warnings = found[0]
    return (0, 0) if none else (int(errors), int(warnings))


class Fail(Exception):
    pass


def say(msg):
    print(f"check_registries: {msg}", flush=True)


def run(cmd, cwd=None, env=None, check=True):
    r = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if check and r.returncode != 0:
        raise Fail(f"{' '.join(map(str, cmd))} saiu com {r.returncode}:\n{r.stdout}{r.stderr}")
    return r


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def files_of(folder):
    """The files under a folder, as sorted paths with "/"."""
    out = []
    for dirpath, _, names in os.walk(folder):
        for n in names:
            out.append(os.path.relpath(os.path.join(dirpath, n), folder).replace(os.sep, "/"))
    return sorted(out)


def same_files(what, expected, got):
    if expected != got:
        missing, extra = sorted(set(expected) - set(got)), sorted(set(got) - set(expected))
        raise Fail(f"{what}: faltam {missing}, sobram {extra}")


# ---------------------------------------------------------------- the pinned tools

def download(url, dest, want):
    if not (os.path.isfile(dest) and sha256(dest) == want):
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with urllib.request.urlopen(url, timeout=120) as r, open(dest + ".part", "wb") as f:
            shutil.copyfileobj(r, f)
        os.replace(dest + ".part", dest)
    got = sha256(dest)
    if got != want:
        raise Fail(f"{os.path.basename(dest)}: sha256 {got}, fixado {want} ({url})")
    return dest


def release_tool(tools, name, pinned):
    version, base, files = pinned
    fname, want = files["win" if WIN else "linux"]
    folder = os.path.join(tools, f"{name}-{version}")
    binary = os.path.join(folder, name + EXE)
    stamp = os.path.join(folder, "sha256")
    if not (os.path.isfile(binary) and os.path.isfile(stamp)):
        archive = download(base + fname, os.path.join(tools, "dl", fname), want)
        tmp = folder + ".part"
        shutil.rmtree(tmp, ignore_errors=True)
        os.makedirs(tmp)
        if fname.endswith(".zip"):
            with zipfile.ZipFile(archive) as z:
                z.extract(name + EXE, tmp)
        else:
            with tarfile.open(archive) as t:
                t.extract(name, tmp, filter="data")
        # the binary's own hash, taken from the checked archive: a binary changed afterwards fails every later run
        write(os.path.join(tmp, "sha256"), sha256(os.path.join(tmp, name + EXE)) + "\n")
        shutil.rmtree(folder, ignore_errors=True)
        os.replace(tmp, folder)
    if sha256(binary) != open(stamp, encoding="utf-8").read().strip():
        raise Fail(f"{binary} não é o que saiu de {fname} (sha256 {sha256(binary)}); apague {folder}")
    return binary


def tool_version(binary, args, pattern, want):
    r = run([binary, *args], check=False)
    m = re.search(pattern, r.stdout + r.stderr)
    if not m or m.group(1) != want:
        raise Fail(f"{binary}: versão {m.group(1) if m else '?'} ({(r.stdout + r.stderr).strip()[:200]}), "
                   f"fixada {want}")
    return binary


def arduino_lint(tools):
    b = os.environ.get("ARDUINO_LINT") or release_tool(tools, "arduino-lint", LINT)
    return tool_version(b, ["--version"], r"^v?(\d+\.\d+\.\d+) ", LINT[0])


def arduino_cli(tools):
    b = os.environ.get("ARDUINO_CLI") or release_tool(tools, "arduino-cli", CLI)
    return tool_version(b, ["version"], r"Version:\s*v?(\d+\.\d+\.\d+)", CLI[0])


def penv_pins():
    pins = {}
    for line in open(PENV, encoding="utf-8"):
        m = re.match(r"^([A-Za-z0-9_.-]+)==(\S+)", line)
        if m:
            pins[re.sub(r"[-_.]+", "-", m.group(1)).lower()] = f"{m.group(1)}=={m.group(2)}"
    missing = [d for d in PIO_DEPS if d not in pins]
    if missing:
        raise Fail(f"penv.txt não fixa {missing}")
    return [pins[d] for d in PIO_DEPS]


def pio(tools):
    if os.environ.get("PIO"):
        b = os.environ["PIO"]
    else:
        venv = os.path.join(tools, f"pioarduino-{PIO_VERSION}")
        b = os.path.join(venv, "Scripts" if WIN else "bin", "pio" + EXE)
        done = os.path.join(venv, "instalado")
        if not os.path.isfile(done):
            shutil.rmtree(venv, ignore_errors=True)
            run([sys.executable, "-m", "venv", venv])
            py = os.path.join(venv, "Scripts" if WIN else "bin", "python" + EXE)
            dl = os.path.join(tools, "dl", "pioarduino")
            run([py, "-m", "pip", "download", "-q", "--disable-pip-version-check", "--no-deps", "-d", dl,
                 f"pioarduino=={PIO_VERSION}"])
            wheel = os.path.join(dl, PIO_WHEEL[0])
            if sha256(wheel) != PIO_WHEEL[1]:
                raise Fail(f"{PIO_WHEEL[0]}: sha256 {sha256(wheel)}, fixado {PIO_WHEEL[1]}")
            run([py, "-m", "pip", "install", "-q", "--disable-pip-version-check", "--no-deps", "--only-binary",
                 ":all:", wheel, *penv_pins()])
            run([py, "-m", "pip", "check"])
            write(done, f"pioarduino {PIO_VERSION} sha256:{PIO_WHEEL[1]}\n" + "\n".join(penv_pins()) + "\n")
    return tool_version(b, ["--version"], r"version\s+(\d+\.\d+\.\d+)", PIO_VERSION)


# ---------------------------------------------------------------- the ESP-IDF component

def check_idf(out):
    version = pack_component.sdk_version()
    base = os.path.join(out, "idf")
    shutil.rmtree(base, ignore_errors=True)
    dest = pack_component.pack(base)
    problems = pack_component.package_problems(dest)
    ota_dest = pack_component.pack_ota(base)
    problems += pack_component.ota_package_problems(ota_dest)
    if problems:
        raise Fail("pack_component.py:\n" + "\n".join(problems))
    compote = os.environ.get("COMPOTE") or shutil.which("compote")
    idf_py = shutil.which("idf.py")
    if not compote or not idf_py:
        raise Fail("compote e idf.py não estão no PATH: carregue o ESP-IDF (export.sh) antes")
    say(f"idf: {run([compote, 'version']).stdout.strip()}")
    dist = os.path.join(base, "dist")
    r = run([compote, "-W", "component", "pack", "--name", "devui", "--dest-dir", dist], cwd=dest)
    say("idf: " + (r.stdout + r.stderr).strip().splitlines()[-1])
    tgz = os.path.join(dist, f"devui_{version}.tgz")
    if not os.path.isfile(tgz):
        raise Fail(f"compote não escreveu {tgz}")
    with tarfile.open(tgz) as t:
        names = sorted(m.name[2:] if m.name.startswith("./") else m.name for m in t.getmembers() if m.isfile())
        manifest = t.extractfile("./idf_component.yml" if "./idf_component.yml" in t.getnames()
                                 else "idf_component.yml").read().decode("utf-8")
    same_files(f"{os.path.basename(tgz)} contra o pacote", files_of(dest), names)
    if not re.search(rf"^version:\s*['\"]?{re.escape(version)}['\"]?\s*$", manifest, re.M):
        raise Fail(f"o idf_component.yml do arquivo não tem a versão {version}:\n{manifest}")
    if not re.search(r"^\s+espressif/esp_websocket_client:\s*['\"]?~1\.8\.0", manifest, re.M):
        raise Fail(f"o idf_component.yml do arquivo perdeu a dependência esp_websocket_client:\n{manifest}")
    r = run([compote, "-W", "component", "pack", "--name", "devui_ota", "--dest-dir", dist], cwd=ota_dest)
    say("idf: " + (r.stdout + r.stderr).strip().splitlines()[-1])
    ota_tgz = os.path.join(dist, f"devui_ota_{version}.tgz")
    if not os.path.isfile(ota_tgz):
        raise Fail(f"compote não escreveu {ota_tgz}")
    with tarfile.open(ota_tgz) as t:
        ota_names = sorted(m.name[2:] if m.name.startswith("./") else m.name for m in t.getmembers() if m.isfile())
    same_files(f"{os.path.basename(ota_tgz)} contra o pacote", files_of(ota_dest), ota_names)
    # an empty project, with the SDK from the archive only
    proj = os.path.join(base, "vazio")
    pkg = os.path.join(proj, "pacote", "devui")
    os.makedirs(pkg)
    with tarfile.open(tgz) as t:
        t.extractall(pkg, filter="data")
    ota_pkg = os.path.join(proj, "pacote", "devui_ota")
    os.makedirs(ota_pkg)
    with tarfile.open(ota_tgz) as t:
        t.extractall(ota_pkg, filter="data")
    os.makedirs(os.path.join(proj, "main"))
    write(os.path.join(proj, "CMakeLists.txt"), "cmake_minimum_required(VERSION 3.16)\n"
          "include($ENV{IDF_PATH}/tools/cmake/project.cmake)\nproject(vazio)\n")
    write(os.path.join(proj, "main", "CMakeLists.txt"), 'idf_component_register(SRCS "main.c")\n')
    write(os.path.join(proj, "main", "main.c"), '#include "devui.h"\n#include "devui_ota.h"\n\n'
          'void app_main(void) { (void)devui_ota_state(); }\n')
    # the release profile (the default) fails the configure on purpose until the production roots are pinned (TM.8;
    # README.md, Trust profiles): the empty project takes the dev profile, as the SDK's examples do
    write(os.path.join(proj, "sdkconfig.defaults"), "CONFIG_DEVUI_TRUST_DEV=y\n")
    write(os.path.join(proj, "main", "idf_component.yml"),
          f'dependencies:\n  idf: ">=5.5"\n  thingface/devui:\n    version: "{version}"\n'
          f'    override_path: "{pkg.replace(os.sep, "/")}"\n'
          f'  thingface/devui_ota:\n    version: "{version}"\n'
          f'    override_path: "{ota_pkg.replace(os.sep, "/")}"\n')
    build = os.path.join(proj, "build")
    run(([sys.executable, idf_py] if WIN else [idf_py]) +
        ["-C", proj, "-B", build, "-D", "IDF_TARGET=esp32", "reconfigure"])
    lock = open(os.path.join(proj, "dependencies.lock"), encoding="utf-8").read()
    for want in (rf"^  thingface/devui:\n(?:    .*\n)*?    version: {re.escape(version)}\n",
                 r"^  espressif/esp_websocket_client:\n(?:    .*\n)*?    version: 1\.8\.0\n"):
        if not re.search(want, lock, re.M):
            raise Fail(f"dependencies.lock do projeto vazio sem {want}:\n{lock}")
    desc = json.load(open(os.path.join(build, "project_description.json"), encoding="utf-8"))
    comps = desc.get("build_component_info") or {}
    dirs = {os.path.normcase(os.path.realpath(v.get("dir", ""))): k for k, v in comps.items()}
    name = dirs.get(os.path.normcase(os.path.realpath(pkg)))
    if not name:
        raise Fail(f"o build do projeto vazio não usa o componente do arquivo ({pkg}): {sorted(comps)}")
    if not any("esp_websocket_client" in k for k in comps):
        raise Fail(f"o build do projeto vazio não tem o esp_websocket_client: {sorted(comps)}")
    ota_name = dirs.get(os.path.normcase(os.path.realpath(ota_pkg)))
    if not ota_name:
        raise Fail(f"o build do projeto vazio não usa o devui_ota do arquivo ({ota_pkg}): {sorted(comps)}")
    ota_reqs = comps[ota_name].get("reqs", []) + comps[ota_name].get("managed_reqs", [])
    if name not in ota_reqs:
        raise Fail(f"o devui_ota do projeto vazio não depende do devui do arquivo ({name}): {ota_reqs}")
    say(f"idf: {os.path.basename(tgz)} ({os.path.getsize(tgz)} B, {len(names)} arquivos) e "
        f"{os.path.basename(ota_tgz)} ({os.path.getsize(ota_tgz)} B, {len(ota_names)} arquivos) instalados num projeto "
        f"vazio (componentes {name} e {ota_name}, esp_websocket_client 1.8.0 do Registry)")


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


# ---------------------------------------------------------------- the Arduino library and the PlatformIO package

def arduino_package(out):
    base = os.path.join(out, "arduino")
    shutil.rmtree(base, ignore_errors=True)
    dest = pack_arduino.pack(base)
    problems = pack_arduino.package_problems(dest)
    if problems:
        raise Fail("pack_arduino.py:\n" + "\n".join(problems))
    return base, dest


def lint(binary, folder, manager="update"):
    """manager: "update", a name already in the Library Manager's index; "submit", a new one."""
    return run([binary, "--library-manager", manager, "--compliance", "strict", "--project-type", "library",
                "--recursive=false", "--format", "text", folder], check=False)


def check_arduino(out, tools):
    base, dest = arduino_package(out)
    version = pack_component.sdk_version()
    al = arduino_lint(tools)
    r = lint(al, dest)
    log = (r.stdout + r.stderr).strip()
    if r.returncode != 0:
        raise Fail(f"arduino-lint reprovou o pacote:\n{log}")
    # a warning fails too (16/10: the LS008 of a package without ThingFace.h was the last one)
    summary = lint_counts(log)
    if summary != (0, 0):
        raise Fail(f"arduino-lint: o pacote devia passar sem erros nem avisos ({summary}):\n{log}")
    say("arduino: arduino-lint " + LINT[0] + " --library-manager update --compliance strict: " +
        (log.splitlines()[-1] if log else "passou"))
    # the control of that: the same package without ThingFace.h must warn, by that rule
    ctl = os.path.join(base, "controle", "sem-ThingFace.h", pack_arduino.NAME)
    shutil.copytree(dest, ctl)
    os.remove(os.path.join(ctl, "src", "ThingFace.h"))
    r = lint(al, ctl)
    log = r.stdout + r.stderr
    rule = [ln.strip() for ln in log.splitlines() if "matching library name" in ln]
    if f"(Rule {LINT_HEADER_NAME})" not in log or not rule or lint_counts(log) in (None, (0, 0)):
        raise Fail(f"controle: o pacote sem ThingFace.h devia levar o aviso {LINT_HEADER_NAME} do arduino-lint "
                   f"(saída {r.returncode}):\n{log}")
    say(f"arduino: controle: sem ThingFace.h, o aviso {LINT_HEADER_NAME} volta: {rule[0][:120]}")
    # the control: a name that starts with "Arduino" must fail, by that rule
    ctl = os.path.join(base, "controle", "ArduinoThingFace")
    shutil.copytree(dest, ctl)
    props = os.path.join(ctl, "library.properties")
    text = open(props, encoding="utf-8").read()
    write(props, text.replace(f"name={pack_arduino.NAME}\n", "name=ArduinoThingFace\n", 1))
    r = lint(al, ctl, "submit")  # no library of this name is in the index
    log = r.stdout + r.stderr
    rule = [ln.strip() for ln in log.splitlines() if 'starts with "Arduino"' in ln]
    if r.returncode == 0 or not rule or f"(Rule {LINT_ARDUINO_PREFIX})" not in log:
        raise Fail(f"controle: o nome ArduinoThingFace devia reprovar no arduino-lint pela {LINT_ARDUINO_PREFIX} "
                   f"(saída {r.returncode}):\n{log}")
    say(f"arduino: controle: ArduinoThingFace reprovado (saída {r.returncode}, {LINT_ARDUINO_PREFIX}): "
        f"{rule[0][:120]}")
    # installed from its zip into an empty sketchbook
    zpath = os.path.join(base, f"{pack_arduino.NAME}-{version}.zip")
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for f in files_of(dest):
            z.write(os.path.join(dest, *f.split("/")), f"{pack_arduino.NAME}/{f}")
    cli = arduino_cli(tools)
    home = os.path.join(base, "cli")
    cfg = os.path.join(home, "arduino-cli.yaml")
    os.makedirs(home)
    write(cfg, "directories:\n"
          f"  data: {json.dumps(os.path.join(home, 'data'))}\n"
          f"  downloads: {json.dumps(os.path.join(home, 'downloads'))}\n"
          f"  user: {json.dumps(os.path.join(home, 'user'))}\n"
          "library:\n  enable_unsafe_install: true\n"
          "updater:\n  enable_notification: false\nmetrics:\n  enabled: false\n")
    run([cli, "--config-file", cfg, "lib", "install", "--zip-path", zpath])
    r = run([cli, "--config-file", cfg, "lib", "list", "--format", "json"])
    libs = json.loads(r.stdout).get("installed_libraries", [])
    got = [(x["library"]["name"], x["library"].get("version"), x["library"].get("install_dir", "")) for x in libs]
    if len(got) != 1 or got[0][0] != pack_arduino.NAME or got[0][1] != version:
        raise Fail(f"arduino-cli lib list: {got}, esperado só {pack_arduino.NAME} {version}")
    same_files("a biblioteca instalada pelo arduino-cli contra o pacote", files_of(dest), files_of(got[0][2]))
    say(f"arduino: {os.path.basename(zpath)} instalado pelo arduino-cli {CLI[0]} num sketchbook vazio: "
        f"{got[0][0]} {got[0][1]} em {got[0][2]}")
    return dest


def check_pio(out, tools, dest=None):
    if dest is None:
        _, dest = arduino_package(out)
    version = pack_component.sdk_version()
    base = os.path.join(out, "pio")
    shutil.rmtree(base, ignore_errors=True)
    os.makedirs(base)
    b = pio(tools)
    env = dict(os.environ, PLATFORMIO_CORE_DIR=os.path.join(base, "core"), PLATFORMIO_NO_ANSI="true",
               PLATFORMIO_DISABLE_PROGRESSBAR="true", PLATFORMIO_SETTING_ENABLE_TELEMETRY="No",
               PLATFORMIO_SETTING_CHECK_PLATFORMIO_INTERVAL="3650",
               # its tree of `pio pkg list` has box-drawing characters: a Windows console in cp1252 cannot write them
               PYTHONIOENCODING="utf-8")
    r = run([b, "pkg", "pack", dest, "-o", base], env=env)
    tgz = os.path.join(base, f"{pack_arduino.NAME}-{version}.tar.gz")
    if not os.path.isfile(tgz):
        raise Fail(f"pio pkg pack não escreveu {tgz}:\n{r.stdout}{r.stderr}")
    with tarfile.open(tgz) as t:
        names = sorted(m.name for m in t.getmembers() if m.isfile())
    same_files(f"{os.path.basename(tgz)} contra o pacote", files_of(dest), names)
    say(f"pio: pio pkg pack (pioarduino {PIO_VERSION}): {os.path.basename(tgz)} ({os.path.getsize(tgz)} B, "
        f"{len(names)} arquivos, os do pacote)")
    proj = os.path.join(base, "vazio")
    os.makedirs(os.path.join(proj, "src"))
    write(os.path.join(proj, "platformio.ini"), f"[env:esp32]\nplatform = {PIO_PLATFORM}\nframework = arduino\n"
          "board = esp32dev\n")
    write(os.path.join(proj, "src", "main.cpp"), "#include <DevUI.h>\nvoid setup() {}\nvoid loop() {}\n")
    spec = "file://" + tgz.replace(os.sep, "/")
    run([b, "pkg", "install", "-d", proj, "-e", "esp32", "-l", spec], env=env)
    ini = open(os.path.join(proj, "platformio.ini"), encoding="utf-8").read()
    if spec not in ini:
        raise Fail(f"pio pkg install não gravou {spec} no lib_deps:\n{ini}")
    r = run([b, "pkg", "list", "-d", proj, "-e", "esp32", "--only-libraries"], env=env)
    if not re.search(rf"\b{pack_arduino.NAME} @ {re.escape(version)}\b", r.stdout):
        raise Fail(f"pio pkg list não mostra {pack_arduino.NAME} @ {version}:\n{r.stdout}{r.stderr}")
    installed = os.path.join(proj, ".pio", "libdeps", "esp32", pack_arduino.NAME)
    got = [f for f in files_of(installed) if f != ".piopm"]
    same_files("a biblioteca instalada pelo PlatformIO contra o pacote", files_of(dest), got)
    say(f"pio: instalado num projeto vazio pelo pio pkg install -l {spec}: {pack_arduino.NAME} @ {version}")


def check_arduino8266(out, tools, dest=None):
    if dest is None:
        _, dest = arduino_package(out)
    cli = arduino_cli(tools)
    core, version, index = CORE8266
    # the core (~200 MB with its toolchain) stays in --ferramentas between runs; the sketchbook is this run's
    home = os.path.join(tools, f"esp8266-{version}")
    cfg = os.path.join(home, "arduino-cli.yaml")
    os.makedirs(home, exist_ok=True)
    write(cfg, "board_manager:\n"
          f"  additional_urls: [{json.dumps(index)}]\n"
          "directories:\n"
          f"  data: {json.dumps(os.path.join(home, 'data'))}\n"
          f"  downloads: {json.dumps(os.path.join(home, 'downloads'))}\n"
          f"  user: {json.dumps(os.path.join(out, 'esp8266', 'user'))}\n"
          "updater:\n  enable_notification: false\nmetrics:\n  enabled: false\n")
    c = [cli, "--config-file", cfg]
    r = run(c + ["core", "list", "--format", "json"])
    have = {x.get("id"): x.get("installed_version") for x in (json.loads(r.stdout or "{}").get("platforms") or [])}
    if have.get(core) != version:
        run(c + ["core", "update-index"])
        run(c + ["core", "install", f"{core}@{version}"])
        r = run(c + ["core", "list", "--format", "json"])
        have = {x.get("id"): x.get("installed_version") for x in (json.loads(r.stdout or "{}").get("platforms") or [])}
    if have.get(core) != version:
        raise Fail(f"arduino-cli core list: {core} {have.get(core)}, esperado {version}")
    sketch = os.path.join(out, "esp8266", "Hello8266")
    shutil.rmtree(sketch, ignore_errors=True)
    shutil.copytree(os.path.join(dest, "examples", "Hello8266"), sketch)
    build = [*c, "compile", "--fqbn", FQBN8266, "--library", dest, "--build-path", os.path.join(out, "esp8266", "build")]
    r = run(build + [sketch], check=False)
    log = (r.stdout + r.stderr).strip()
    if r.returncode != 0:
        raise Fail(f"Hello8266 não compila no core {core} {version} ({FQBN8266}):\n{log[-3000:]}")
    size = [ln.strip() for ln in log.splitlines() if "Sketch uses" in ln or "IROM" in ln or "IRAM" in ln]
    say(f"arduino8266: Hello8266 compilado no {core} {version} ({FQBN8266}) pelo arduino-cli {CLI[0]}: "
        + ("; ".join(size[:3]) if size else "sem a linha de tamanho"))
    # the control: a call DevUI does not have fails the build, by that name
    ino = os.path.join(sketch, "Hello8266.ino")
    text = open(ino, encoding="utf-8").read()
    if text.count("void loop() {") != 1:
        raise Fail("controle: o Hello8266.ino mudou de forma (void loop() { não aparece uma vez)")
    write(ino, text.replace("void loop() {", "void loop() {\n    DevUI.metodoQueNaoExiste();", 1))
    r = run(build + [sketch], check=False)
    log = r.stdout + r.stderr
    if r.returncode == 0 or "metodoQueNaoExiste" not in log:
        raise Fail(f"controle: o Hello8266 chamando DevUI.metodoQueNaoExiste() devia reprovar, nomeando o método "
                   f"(saída {r.returncode}):\n{log[-2000:]}")
    say(f"arduino8266: controle: DevUI.metodoQueNaoExiste() reprova a compilação (saída {r.returncode})")


def main(argv):
    try:
        sys.stdout.reconfigure(errors="backslashreplace")
    except (AttributeError, ValueError):
        pass
    args, parts, tools = [], list(PARTS), None
    it = iter(argv)
    for a in it:
        if a == "--so":
            parts = (next(it, "") or "").split(",")
        elif a == "--ferramentas":
            tools = next(it, None)
        else:
            args.append(a)
    if len(args) != 1 or args[0].startswith("-") or not parts or any(p not in PARTS for p in parts) or \
            (tools is not None and not tools):
        print(__doc__)
        return 2
    out = os.path.abspath(args[0])
    tools = os.path.abspath(tools or os.path.join(out, "ferramentas"))
    os.makedirs(out, exist_ok=True)
    failed = []
    dest = None
    for part in PARTS:
        if part not in parts:
            continue
        try:
            if part == "idf":
                check_idf(out)
            elif part == "arduino":
                dest = check_arduino(out, tools)
            elif part == "pio":
                check_pio(out, tools, dest)
            else:
                check_arduino8266(out, tools, dest)
            say(f"{part}: ok")
        except (Fail, OSError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError) as e:
            say(f"{part}: REPROVOU: {e}")
            failed.append(part)
    if failed:
        say(f"reprovados: {', '.join(failed)}")
        return 1
    say(f"ok: {', '.join(parts)} (devui {pack_component.sdk_version()}), nada enviado")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

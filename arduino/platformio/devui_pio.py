# The pre-script of the PlatformIO project (F2 T11.4), run by `pio run` before anything compiles, for each environment:
#   1. the lock: what the build resolved (the core, the platform and each package the build uses, with version and
#      source, and each distribution of the core's Python environment) goes to .pio/build/<env>/devui-pio.lock and must
#      be the section [<env>] of pio.pinned plus penv.txt, or the build stops (tools/check_pio_lock.py; the same check
#      as the ESP-IDF's lock, F1 T2.14);
#   2. the library: the Arduino layer of arduino/ packed by tools/pack_arduino.py into .pio/devui/lib/ThingFace, the
#      same package the Arduino IDE gets (no copy of the shell kept here), with the example's devui_bundle.h written
#      from its web/ by `devui pack` (F2 T11.2). src_dir is that example, Hello.ino of scope §6.3 as it is.
#      For testing only, as tools/arduino_build.py: DEVUI_PIO_ENDPOINT and DEVUI_PIO_ROOTS (a test endpoint) and
#      DEVUI_PIO_WIFI_FROM (the test Wi-Fi in the packed copy of Hello.ino), all in .pio, which git ignores.
# pack_arduino.py takes the build date from cmake when it finds one (the PATH, or $CMAKE), else from the same rule in
# Python.
# It writes in .pio only: the SDK's tools are imported with no bytecode written beside them (tools/__pycache__).
import json
import os
import shutil
import subprocess
import sys
from urllib.parse import urlparse
from urllib.request import url2pathname

sys.dont_write_bytecode = True

Import("env")  # noqa: F821 (SCons)

from platformio import __version__ as core_version  # noqa: E402
from platformio.project.config import ProjectConfig  # noqa: E402

PROJECT = env.subst("$PROJECT_DIR")  # noqa: F821


# the SDK's PlatformIO projects that run this script, as paths under the SDK's root (None: any one folder name)
PROJECT_SHAPES = (("arduino", "platformio"), ("adapters", None, "platformio"))


def sdk_root(project):
    """The SDK's root, from the project's folder: arduino/platformio (this one) or adapters/<name>/platformio (an
    adapter's, F2 T16.2), and no other place. It never searches upwards: a project elsewhere stops here instead of
    taking whatever folder above it looks like an SDK (another checkout, a parent of the disk)."""
    project = os.path.normpath(os.path.abspath(project))
    for shape in PROJECT_SHAPES:
        d, ok = project, True
        for want in reversed(shape):
            d, name = os.path.split(d)
            if not name or (want is not None and name != want):
                ok = False
                break
        if ok and os.path.isfile(os.path.join(d, "tools", "pack_arduino.py")) and \
                os.path.isfile(os.path.join(d, "arduino", "platformio", "devui_pio.py")):
            return d
    raise RuntimeError(f"devui_pio: {project} não é um projeto do SDK (arduino/platformio ou "
                       "adapters/<nome>/platformio dentro do thingface-sdk)")


SDK = sdk_root(PROJECT)
# pio.pinned and penv.txt are the SDK's, beside this script, for every project that runs it
PINS = os.path.join(SDK, "arduino", "platformio")
sys.path.insert(0, os.path.join(SDK, "tools"))
import check_pio_lock  # noqa: E402
import pack_arduino  # noqa: E402

# the distributions of the penv, listed by its own Python (-I: nothing from the current folder or the user's site)
PENV_LIST = ("import importlib.metadata as m, json\n"
             "print(json.dumps([[d.metadata['Name'], d.version, d.read_text('direct_url.json')]"
             " for d in m.distributions()]))\n")


def penv_dists(core_dir):
    """[(name, version, source)] of the core's Python environment, where the platform's builds run (penv_setup.py):
    the source is "" from an index, "sha256:<hex>" from an archive (pip records its hash), "core:<path>" from a folder
    of the core (the esptool the platform installs from tool-esptoolpy), or the URL."""
    penv = os.path.join(core_dir, "penv")
    py = os.path.join(penv, "Scripts", "python.exe") if os.name == "nt" else os.path.join(penv, "bin", "python")
    r = subprocess.run([py, "-I", "-c", PENV_LIST], capture_output=True, text=True)
    if r.returncode != 0:
        fail([f"o ambiente Python do core ({penv}) não listou seus pacotes:", r.stdout + r.stderr])
    out = {}
    for name, version, direct in json.loads(r.stdout):
        src = ""
        if direct:
            d = json.loads(direct)
            url, archive = d.get("url", ""), d.get("archive_info") or {}
            digest = (archive.get("hashes") or {}).get("sha256")
            if not digest and archive.get("hash", "").startswith("sha256="):
                digest = archive["hash"][len("sha256="):]
            src = f"sha256:{digest}" if digest else url
            if not digest and url.startswith("file:"):
                path = url2pathname(urlparse(url).path)
                try:
                    rel = os.path.relpath(path, core_dir)
                except ValueError:  # another drive
                    rel = os.pardir
                if not rel.startswith(os.pardir):
                    src = "core:" + rel.replace(os.sep, "/")
        out[check_pio_lock.dist_name(name)] = (name, version, src)
    return sorted(out.values())


def fail(lines):
    for ln in lines:
        print(f"devui_pio: {ln}")
    env.Exit(1)  # noqa: F821


def lock():
    pioenv = env.subst("$PIOENV")  # noqa: F821
    platform = env.PioPlatform()  # noqa: F821
    source = env.GetProjectOption("platform")  # noqa: F821
    with open(os.path.join(platform.get_dir(), "platform.json"), encoding="utf-8") as f:
        declared = json.load(f).get("packages", {})

    def origin(p):
        # pioarduino's installer (tool-esp_install) downloads the toolchains and esptool from the URLs of its
        # platform.json and installs them from a folder of the core (file://<core>/tools/...): the source is that URL,
        # the same on every machine, when the version installed is the one platform.json declares for it
        src = p.get("src_url", "")
        d = declared.get(p["name"], {})
        if src.startswith("file://") and d.get("package-version") == p["version"] and "://" in d.get("version", ""):
            src = d["version"]
        return src

    def used():
        # the packages of the build, as PlatformIO's "PACKAGES:" (dump_used_packages), but one the spec does not find
        # (a platform_packages pointing elsewhere, installed from the core's folder) is looked up by name, and one not
        # installed at all is "ausente": a package swapped shows its version instead of vanishing from the lock
        for name, opts in sorted(platform.packages.items()):
            if opts.get("optional"):
                continue
            pkg = platform.get_package(name) or platform.pm.get_package(name)
            if not pkg or not pkg.metadata:  # with the source the project asked for it
                yield {"name": name, "version": "ausente", "src_url": opts.get("version", "")}
                continue
            item = {"name": pkg.metadata.name, "version": str(pkg.metadata.version)}
            if pkg.metadata.spec.external:
                item["src_url"] = pkg.metadata.spec.uri
            yield item

    packages = [(p["name"], p["version"], origin(p)) for p in used()]
    # the penv: the core is the "core" line, with its wheel's hash; the esptool the platform installs from its package
    # tool-esptoolpy is that package's line; every other distribution is a "python" line, pinned by penv.txt
    core_src, python = "", []
    for name, version, src in penv_dists(ProjectConfig.get_instance().get("platformio", "core_dir")):
        if check_pio_lock.dist_name(name) == "pioarduino":
            core_src = src
        elif not (check_pio_lock.dist_name(name) == "esptool" and src == "core:packages/tool-esptoolpy"):
            python.append((name, version, src))
    text = check_pio_lock.lock_text(("pioarduino", core_version, core_src), (platform.name, platform.version, source),
                                    packages, python)
    build = env.subst("$BUILD_DIR")  # noqa: F821
    os.makedirs(build, exist_ok=True)
    with open(os.path.join(build, "devui-pio.lock"), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    with open(os.path.join(PINS, "pio.pinned"), encoding="utf-8") as f:
        pinned = f.read()
    with open(os.path.join(PINS, "penv.txt"), encoding="utf-8") as f:
        penv = f.read()
    try:
        problems = check_pio_lock.check(text, pinned, pioenv, penv)
    except ValueError as e:
        problems = [str(e)]
    if problems:
        fail([f"[{pioenv}] o build não usa o que pio.pinned e penv.txt fixam (o lock está em {build}/devui-pio.lock):"]
             + problems + ["o lock deste build:"] + text.splitlines()
             + ["o ambiente Python do core se acerta com: <core>/penv/(Scripts|bin)/python -m pip install --no-deps -r penv.txt"])
    print(f"devui_pio: [{pioenv}] lock igual a pio.pinned e penv.txt ({len(packages)} pacotes, {len(python)} do "
          f"Python, plataforma {platform.version})")


def library():
    # testing only (never a release), as tools/arduino_build.py: DEVUI_PIO_ENDPOINT=HOST:PORT with
    # DEVUI_PIO_ROOTS=<pem> (a test or self-host endpoint), and DEVUI_PIO_WIFI_FROM=<sdkconfig.local> (the example's
    # WiFi.begin("rede", "senha") gets that network, in the packed copy only, checked to be the one line changed)
    endpoint, roots = os.environ.get("DEVUI_PIO_ENDPOINT"), os.environ.get("DEVUI_PIO_ROOTS")
    if (endpoint is None) != (roots is None):
        fail(["DEVUI_PIO_ENDPOINT e DEVUI_PIO_ROOTS andam juntos"])
    out = os.path.join(PROJECT, ".pio", "devui", "lib")
    try:
        dest = pack_arduino.pack(out, endpoint, roots)
    except (RuntimeError, ValueError, OSError) as e:
        fail([f"o pacote da biblioteca falhou: {e}"])
    problems = pack_arduino.package_problems(dest, endpoint is not None)
    if problems:
        fail(["pacote reprovado:"] + problems)
    print(f"devui_pio: biblioteca {pack_arduino.NAME} {pack_arduino.pack_component.sdk_version()} de arduino/, em {dest}")
    if endpoint:
        print(f"devui_pio: teste: endpoint de teste {endpoint}, raízes de {roots}")
    else:
        print(f"devui_pio: produção: {pack_arduino.PRODUCTION_ENDPOINT}, raízes de "
              f"{os.path.relpath(pack_arduino.PRODUCTION_ROOTS, SDK)}")
    wifi_from = os.environ.get("DEVUI_PIO_WIFI_FROM")
    if wifi_from:
        import arduino_build  # noqa: E402
        hello = os.path.join(dest, "examples", "Hello")
        try:
            diff = arduino_build.test_sketch(hello, hello + ".teste", *arduino_build.wifi_of(wifi_from))
            os.replace(os.path.join(hello + ".teste", "Hello.ino"), os.path.join(hello, "Hello.ino"))
            shutil.rmtree(hello + ".teste")
        except (ValueError, OSError) as e:
            fail([f"teste: {e}"])
        for ln in diff:
            print(f"devui_pio: teste: {ln}")


lock()
library()

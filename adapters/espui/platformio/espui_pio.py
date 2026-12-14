# The adapter's pre-script (F2 T16.2), after the SDK's devui_pio.py (the lock and the ThingFace package): packs the
# ThingFace ESPUI adapter (tools/pack_espui.py) into .pio/devui/lib/ThingFaceESPUI, whose examples/gui is src_dir.
# For testing only: ESPUI_PIO_CONTROLE=1 (the front without the WebSocket bridge, the control of T16.2),
# ESPUI_PIO_SKETCH=<folder> (another sketch, copied to .pio/devui/sketch/<name>; PLATFORMIO_SRC_DIR names it), and
# DEVUI_PIO_WIFI_FROM (the test Wi-Fi in the copy of the sketch, checked to be the one line changed).
import os
import shutil
import sys

sys.dont_write_bytecode = True

Import("env")  # noqa: F821 (SCons)

PROJECT = env.subst("$PROJECT_DIR")  # noqa: F821
SDK = os.path.normpath(os.path.join(PROJECT, "..", "..", ".."))
sys.path.insert(0, os.path.join(SDK, "tools"))
import arduino_build  # noqa: E402
import pack_espui  # noqa: E402


def fail(lines):
    for ln in lines:
        print(f"espui_pio: {ln}")
    env.Exit(1)  # noqa: F821


def main():
    lib = os.path.join(PROJECT, ".pio", "devui", "lib")
    control = os.environ.get("ESPUI_PIO_CONTROLE") == "1"
    try:
        dest = pack_espui.pack(lib, control)
    except (RuntimeError, OSError) as e:
        fail([f"o pacote do adaptador falhou: {e}"])
    problems = pack_espui.package_problems(dest, control)
    if problems:
        fail(["pacote reprovado:"] + problems)
    print(f"espui_pio: adaptador {pack_espui.NAME} em {dest}" + (" (CONTROLE: sem a ponte)" if control else ""))
    sketch = os.environ.get("ESPUI_PIO_SKETCH")
    target = os.path.join(dest, "examples", "gui")
    if sketch:
        target = os.path.join(PROJECT, ".pio", "devui", "sketch", os.path.basename(os.path.normpath(sketch)))
        if os.path.exists(target):
            shutil.rmtree(target)
        shutil.copytree(sketch, target)
        if os.path.normpath(env.subst("$PROJECT_SRC_DIR")) != os.path.normpath(target):  # noqa: F821
            fail([f"ESPUI_PIO_SKETCH pede PLATFORMIO_SRC_DIR={target}"])
        print(f"espui_pio: sketch {sketch}")
    wifi_from = os.environ.get("DEVUI_PIO_WIFI_FROM")
    if wifi_from:
        try:
            diff = arduino_build.test_sketch(target, target + ".teste", *arduino_build.wifi_of(wifi_from))
            name = os.path.basename(target) + ".ino"
            os.replace(os.path.join(target + ".teste", name), os.path.join(target, name))
            shutil.rmtree(target + ".teste")
        except (ValueError, OSError) as e:
            fail([f"teste: {e}"])
        for ln in diff:
            print(f"espui_pio: teste: {ln}")


main()

#!/usr/bin/env python3
"""T7.14 (F0): builds the LED sketch against the Arduino core with the SDK staged as a local library. Measurement
only: nothing here is a release, and the Arduino layer of the SDK comes in the F2 (scope D2).

Usage: build.py [--cli ARDUINO_CLI] [--config ARDUINO_CLI_YAML] [--fqbn FQBN] [--ws-client DIR] [--port N]
                [--upload COMx] [--wait-ip]

The core 3.3.x carries esp-tls, tcp_transport (transport_ws) and mbedTLS prebuilt, but not esp_websocket_client, so
its two files are staged next to the SDK (from the IDF example's managed_components, version 1.8.0). The port is
compiled unchanged: a wrapper gives it the two Kconfig values it needs and the log level of the SDK.

The build date (DEVUI_BUILD_EPOCH, the clock floor's start of F1 T2.12) is the SDK's newest commit, as in the Arduino
package (tools/pack_arduino.py; cmake when found, else the same rule in Python).

The partition table is the SDK's (ports/esp-idf/devui/partitions.csv, in a copy of the sketch's folder; the app's
limit is its ota_0), and --upload is tools/arduino_build.py's: the core 3.3.12's own upload, which writes
boot_app0.bin at 0xe000 and the app at 0x10000, the SDK table's otadata and ota_0 (F2 DP39), checked before anything
is written and after (README.md, Arduino).

The Wi-Fi and the gateway come from examples/led/sdkconfig.local and the roots from examples/led/main/ca.pem (both out
of git); they land only in build/, which git ignores.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SDK = os.path.normpath(os.path.join(HERE, "..", ".."))
LED = os.path.join(SDK, "examples", "led")
sys.path.insert(0, os.path.join(SDK, "tools"))
import arduino_build  # noqa: E402  (the upload at the SDK table's offsets)
import pack_arduino  # noqa: E402  (the build date, as the Arduino package takes it; the SDK's table)


def local_config():
    cfg = {}
    with open(os.path.join(LED, "sdkconfig.local"), encoding="utf-8") as f:
        for line in f:
            m = re.match(r'^CONFIG_EXAMPLE_(\w+)=(.*)$', line.strip())
            if m:
                v = m.group(2)
                cfg[m.group(1)] = v[1:-1] if v.startswith('"') else v
    return cfg


def c_string(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n\"\n    \"") + '"'


def stage(lib, ws_client, args):
    src = os.path.join(lib, "src")
    shutil.rmtree(lib, ignore_errors=True)
    os.makedirs(os.path.join(src, "devui"))
    with open(os.path.join(lib, "library.properties"), "w", encoding="utf-8") as f:
        f.write("name=devui_t714\nversion=1.18.1\nauthor=thingface\nmaintainer=thingface\n"
                "sentence=T7.14 measurement only\nparagraph=\ncategory=Communication\nurl=\n"
                "architectures=esp32\n")
    for name in os.listdir(os.path.join(SDK, "core", "src")):
        shutil.copy(os.path.join(SDK, "core", "src", name), src)
    for name in os.listdir(os.path.join(SDK, "core", "include", "devui")):
        shutil.copy(os.path.join(SDK, "core", "include", "devui", name), os.path.join(src, "devui"))
    port = os.path.join(SDK, "ports", "esp-idf", "devui")
    for name in os.listdir(os.path.join(port, "include")):
        shutil.copy(os.path.join(port, "include", name), src)
    shutil.copy(os.path.join(port, "devui_esp.c"), os.path.join(src, "devui_esp.c.inc"))
    for name in os.listdir(port):  # the port's own headers, which devui_esp.c.inc includes from its folder
        if name.endswith(".h"):
            shutil.copy(os.path.join(port, name), src)
    with open(os.path.join(src, "devui_esp_arduino.c"), "w", encoding="utf-8") as f:
        f.write("/* The ESP-IDF port, unchanged, with the Kconfig values it reads (their defaults), the build date\n"
                " * (the clock floor's start, F1 T2.12: the SDK's newest commit, taken as tools/pack_arduino.py takes\n"
                " * it) and the SDK's own log at INFO: the core is built with LOG_MAXIMUM_LEVEL=ERROR, which would\n"
                " * compile its ESP_LOGI out. */\n"
                f"#define DEVUI_BUILD_EPOCH {pack_arduino.build_epoch()}LL\n"
                "#define CONFIG_DEVUI_TASK_STACK 6144\n#define CONFIG_DEVUI_WS_TASK_STACK 6144\n"
                "#define LOG_LOCAL_LEVEL 3\n#include \"devui_esp.c.inc\"\n")
    shutil.copy(os.path.join(ws_client, "esp_websocket_client.c"), src)
    shutil.copy(os.path.join(ws_client, "include", "esp_websocket_client.h"), src)
    # the UI, packed as the IDF build does (devui_add_bundle)
    pack_out = os.path.join(os.path.dirname(lib), "pack")
    subprocess.run([sys.executable, os.path.join(SDK, "tools", "devui_pack.py"), os.path.join(LED, "web"), pack_out,
                    "--c-source", os.path.join(src, "devui_bundle.c"), "--product", "devui-led", "--version", "0.0.1"],
                   check=True)
    # the test Wi-Fi, gateway and roots: local only
    cfg = local_config()
    with open(os.path.join(LED, "main", "ca.pem"), encoding="utf-8") as f:
        ca = f.read()
    with open(os.path.join(src, "t714_local.h"), "w", encoding="utf-8") as f:
        f.write("/* Generated by build.py from examples/led/sdkconfig.local and main/ca.pem: never versioned. */\n"
                "#pragma once\n"
                f"#define T714_WIFI_SSID {c_string(cfg['WIFI_SSID'])}\n"
                f"#define T714_WIFI_PASSWORD {c_string(cfg['WIFI_PASSWORD'])}\n"
                f"#define T714_GATEWAY_HOST {c_string(cfg['GATEWAY_HOST'])}\n"
                f"#define T714_GATEWAY_PORT {args.port or cfg['GATEWAY_PORT']}\n"
                f"#define T714_WAIT_IP {1 if args.wait_ip else 0}\n"
                f"static const char T714_CA_PEM[] = {c_string(ca)};\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", default="D:/arduino-3312/bin/arduino-cli.exe")
    ap.add_argument("--config", default="D:/arduino-3312/arduino-cli.yaml")
    ap.add_argument("--fqbn", default="esp32:esp32:esp32c6")
    ap.add_argument("--ws-client", default=os.path.join(LED, "managed_components", "espressif__esp_websocket_client"))
    ap.add_argument("--port", type=int, help="gateway port (default: sdkconfig.local)")
    ap.add_argument("--upload", metavar="COM", help="also upload to this serial port")
    ap.add_argument("--wait-ip", action="store_true",
                    help="variant: the first heap line only after the IP (and 5 s), then the SDK starts")
    ap.add_argument("--out", default=os.path.join(HERE, "build"))
    args = ap.parse_args()

    lib = os.path.join(args.out, "lib", "devui_t714")
    stage(lib, args.ws_client, args)
    bpath = os.path.join(args.out, "out")
    base = [args.cli, "--config-file", args.config]
    # a copy of the sketch with the SDK's table beside it, where the core takes the table from
    sketch = os.path.join(args.out, "sketch", "t714_led")
    shutil.rmtree(sketch, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "t714_led"), sketch)
    shutil.copy(pack_arduino.TABLE, os.path.join(sketch, "partitions.csv"))
    app_size = next(r[4] for r in arduino_build.table_rows(pack_arduino.TABLE) if r[1] == "app" and r[2] == "ota_0")
    subprocess.run(base + ["compile", "-b", args.fqbn, "--library", lib, "--build-path", bpath, "--warnings", "default",
                           "--build-property", f"upload.maximum_size={app_size}", sketch], check=True)
    if args.upload:
        print(f"core {arduino_build.CORE} {arduino_build.check_core(base)}")
        rc, log = arduino_build.upload(base, args.fqbn, args.upload, sketch, bpath, pack_arduino.TABLE)
        print(log)
        if rc != 0:
            sys.exit(1)


if __name__ == "__main__":
    main()

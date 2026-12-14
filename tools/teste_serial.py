#!/usr/bin/env python3
"""Changes the test controls of a board running a test firmware (CONFIG_DEVUI_TEST_HOOKS, sdkconfig.test of the LED
example), with no new build: sends "devui-test key=value ..." over the serial, the firmware writes the keys to the NVS
and restarts, and this waits for the boot line that lists the controls in force.

    python tools/teste_serial.py PORT key=value [key=value ...] [--clear] [--listen S] [--log FILE]

An empty value erases a key (burst=); --clear erases them all first. The keys are in the README of examples/led.
It fails (exit 1) when the board does not come back, or when the controls it reports at boot are not the ones sent.
Needs pyserial. The board is never reset by the lines: DTR and RTS stay low (a USB-Serial/JTAG port disappears on the
restart, and is opened again here)."""

import argparse
import re
import sys
import time

import serial

ANSI = re.compile(r"\x1b\[[0-9;]*m")


def open_port(name):
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = name, 115200, 0.2
    s.dtr = False  # set before open(): no reset, no download mode
    s.rts = False
    s.open()
    return s


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("port")
    ap.add_argument("keys", nargs="*", help="key=value (an empty value erases the key)")
    ap.add_argument("--clear", action="store_true", help="erase every control first")
    ap.add_argument("--wait", type=float, default=25, help="seconds to wait for the boot (25)")
    ap.add_argument("--listen", type=float, default=0, help="go on reading the log for S seconds after the boot")
    ap.add_argument("--log", help="write everything read to this file (UTF-8)")
    a = ap.parse_args()
    want = {}
    for k in a.keys:
        if "=" not in k or k.startswith("=") or len(k.split("=", 1)[0]) > 15:
            ap.error(f"{k!r}: key=value, with a key of up to 15 characters")
        key, value = k.split("=", 1)
        want[key] = value
    if not want and not a.clear:
        ap.error("nothing to send")
    line = "devui-test" + (" clear" if a.clear else "") + "".join(f" {k}={v}" for k, v in want.items())

    s = open_port(a.port)
    # the CH340 of the P4 drops what arrives right after the port opens: the command was lost, and this
    # reported a firmware without the hooks (15/10)
    time.sleep(1.0)
    s.reset_input_buffer()
    s.write((line + "\n").encode())
    s.flush()
    print(f"enviado: {line}", flush=True)

    text = ""
    got = b""
    restarted = controls = None
    end = time.time() + a.wait
    listen_end = None
    while time.time() < (listen_end or end):
        try:
            chunk = s.read(4096)
        except (serial.SerialException, OSError):
            try:
                s.close()
            except Exception:  # noqa: BLE001
                pass
            time.sleep(0.5)
            try:
                s = open_port(a.port)
            except (serial.SerialException, OSError):
                time.sleep(0.5)
            continue
        if not chunk:
            continue
        got += chunk
        text = ANSI.sub("", got.decode("utf-8", "replace"))
        if restarted is None and re.search(r"comando: \d+ gravadas, reiniciando", text):
            restarted = True
        if restarted and controls is None:
            m = re.search(r"teste: controles:([^\r\n]*)[\r\n]", text.split("reiniciando", 1)[1])
            if m:  # a whole line, from the boot after the restart
                controls = m.group(1).strip()
                listen_end = time.time() + a.listen
    try:
        s.close()
    except Exception:  # noqa: BLE001
        pass
    if a.log:
        with open(a.log, "w", encoding="utf-8") as f:
            f.write(text)
    for l in text.splitlines():
        if re.search(r"teste: comando|teste: controles|gancho de teste|ganchos de teste", l):
            print("  | " + l.strip(), flush=True)
    if not restarted:
        print("FALHOU: a placa não confirmou o comando (firmware sem CONFIG_DEVUI_TEST_HOOKS?)", flush=True)
        return 1
    if controls is None:
        print("FALHOU: a placa não voltou do boot com a linha dos controles", flush=True)
        return 1
    seen = dict(kv.split("=", 1) for kv in controls.split() if "=" in kv)
    wrong = [k for k, v in want.items() if (seen.get(k) != v if v != "" else k in seen)]
    if wrong:
        print(f"FALHOU: controles no boot ({controls}) diferentes do enviado em {wrong}", flush=True)
        return 1
    print(f"ok: controles no boot: {controls or 'nenhum'}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())

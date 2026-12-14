#!/usr/bin/env python3
"""Checks that a firmware has none of the SDK's test hooks (CONFIG_DEVUI_TEST_HOOKS off): no symbol and no string of
the hooks, in the ELF (symbols included) and in the image that goes to the flash.

    python tools/check_test_hooks.py build/esp32s3/devui_led.elf build/esp32s3/devui_led.bin

Exit 0 when clean; 1 when a marker of the hooks is found (the build with the option on must fail here), or when a file
does not look like a devui firmware at all (no "devui.1" in it: a check that read the wrong file proves nothing)."""

import sys

# Every hook carries one of these: the NVS namespace and the symbol prefix (devui_test, devui_test_stall_ws), the
# port's log lines, the example's serial command and its boot line.
MARKERS = [b"devui_test", b"ganchos de teste", b"gancho de teste", b"devui-test", b"controles:%s"]
# Always in a devui firmware: the WebSocket subprotocol of the device.
PRESENT = b"devui.1"


def main(paths):
    if not paths:
        print(__doc__)
        return 2
    bad = False
    for p in paths:
        with open(p, "rb") as f:
            data = f.read()
        if PRESENT not in data:
            print(f"{p}: sem {PRESENT.decode()!r}; não parece um firmware do devui")
            bad = True
            continue
        found = {m.decode("utf-8"): data.count(m) for m in MARKERS if m in data}
        if found:
            print(f"{p}: ganchos de teste no binário: {found}")
            bad = True
        else:
            print(f"{p}: limpo ({len(data)} B, nenhum dos {len(MARKERS)} marcadores)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

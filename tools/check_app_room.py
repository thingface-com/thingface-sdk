#!/usr/bin/env python3
"""Checks the packer's size warning against the build (decision of 15/10, DP29 of the F2; scope §6.10): the room that
the LED example leaves in the 1 MB app partition of ESP-IDF's default table must be at least the room the packer
assumes for that target (tools/devui_pack.py, DEFAULT_TABLE_ROOM). Run by tools/ci_idf_led.sh after each build.

    python tools/check_app_room.py esp32c3 examples/led/build/esp32c3/devui_led.bin

Exit 0 when the build leaves at least that room; 1 when it leaves less (the example grew: measure again and lower the
number, with the date), or when the file does not look like a devui firmware (no "devui.1" in it: a check that read
the wrong file proves nothing); 2 for a target the packer never measured, or a wrong call."""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import devui_pack  # noqa: E402

# Always in a devui firmware: the WebSocket subprotocol of the device (as in check_test_hooks.py).
PRESENT = b"devui.1"


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    target, path = argv
    if target not in devui_pack.DEFAULT_TABLE_ROOM:
        print(f"{target}: alvo sem sobra medida no empacotador (DEFAULT_TABLE_ROOM em tools/devui_pack.py)")
        return 2
    with open(path, "rb") as f:
        data = f.read()
    if PRESENT not in data:
        print(f"{path}: sem {PRESENT.decode()!r}; não parece um firmware do devui")
        return 1
    room = devui_pack.DEFAULT_APP_SIZE - len(data)
    want = devui_pack.DEFAULT_TABLE_ROOM[target]
    line = (f"{target}: {os.path.basename(path)} de {len(data)} B, sobra de {room} B no app de "
            f"{devui_pack.DEFAULT_APP_SIZE} B da tabela padrão; o empacotador conta com {want} B "
            f"(medido em {devui_pack.DEFAULT_TABLE_ROOM_MEASURED})")
    if room < want:
        print(f"{line}: REPROVADO, o exemplo cresceu {want - room} B; meça de novo e baixe o limiar em "
              "tools/devui_pack.py e no §6.10 do escopo, com a data")
        return 1
    print(f"{line}: ok, {room - want} B de folga")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

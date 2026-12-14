#!/usr/bin/env python3
"""A client of Improv over BLE (improv-wifi.com/ble, version 2.1) and of the pairing code's characteristic of Byte
Wires, for the LED example built with sdkconfig.ble (F2 T12.2): proves the provisioning from a PC with Bluetooth, with
no phone. Needs bleak (pip install bleak; 3.0.2 used on 24/10).

    python tools/improv_ble.py scan                       the boards advertising Improv: name, address, state
    python tools/improv_ble.py state  [--alvo NOME|MAC]   current state and error
    python tools/improv_ble.py info   [--alvo NOME|MAC]   device information (RPC 0x03)
    python tools/improv_ble.py code   [--alvo NOME|MAC]   the pairing code (empty with an owner, or with none yet)
    python tools/improv_ble.py wifi SSID [SENHA] [--alvo NOME|MAC] [--senha-de ARQ]
                                                          Wi-Fi settings (RPC 0x01); on success, the redirect URL

--alvo takes the board's BLE name (BW-LED-XXXX) or address; without it, the first board advertising Improv.
--senha-de reads the password from CONFIG_EXAMPLE_WIFI_PASSWORD of an sdkconfig file (as the test
sdkconfig.local), so it never goes on the command line nor on the output.

Output: "estado: ...", "erro: ...", "info: ...", "codigo: XXXXXXXX" or "codigo: (nenhum)", "url: <url>" or
"url: (nenhuma)". Exit 0 when the answer came; 1 when it did not in the time limit, the board answered an error, or no
board was found; 2 for a usage error."""

import argparse
import asyncio
import re
import sys

from bleak import BleakClient, BleakScanner

BASE = "00467768-6228-2272-4663-2774782680{:02x}"
SVC = BASE.format(0x00)
CHR_STATE, CHR_ERROR, CHR_RPC, CHR_RESULT, CHR_CAPS = (BASE.format(i) for i in range(1, 6))
SVC_DATA = "00004677-0000-1000-8000-00805f9b34fb"
CHR_CODE = "a0fe33b6-ef9b-4a9f-87a0-c1fac386fb01"
STATES = {0x01: "autorização exigida", 0x02: "pronto", 0x03: "provisionando", 0x04: "provisionado"}
ERRORS = {0x00: "nenhum", 0x01: "pacote inválido", 0x02: "comando desconhecido", 0x03: "sem conexão",
          0x04: "não autorizado", 0x05: "hostname inválido", 0xFF: "desconhecido"}
WIFI_WAIT_S = 45  # the board: 20 s for an IP, then up to 10 s for the code and 1 s more for its event


def rpc(cmd, data=b""):
    p = bytes([cmd, len(data)]) + data
    return p + bytes([sum(p) & 0xFF])


def parse_result(p):
    """(command, strings) of an RPC result, or None when it is not whole or its checksum is wrong."""
    if len(p) < 3 or p[1] + 3 != len(p) or sum(p[:-1]) & 0xFF != p[-1]:
        return None
    out, i, data = [], 0, p[2:-1]
    while i < len(data):
        n = data[i]
        out.append(data[i + 1:i + 1 + n].decode("utf-8", "replace"))
        i += 1 + n
    return p[0], out


def password_from(path):
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r'\s*CONFIG_EXAMPLE_WIFI_PASSWORD="(.*)"\s*$', line)
            if m:
                return re.sub(r"\\(.)", r"\1", m.group(1))  # the sdkconfig escapes the quote and the backslash
    raise SystemExit(f"{path}: sem CONFIG_EXAMPLE_WIFI_PASSWORD")


async def find(alvo, timeout=15.0):
    def match(dev, adv):
        if SVC not in [u.lower() for u in adv.service_uuids]:
            return False
        if alvo is None:
            return True
        return alvo.lower() in ((dev.name or "").lower(), (adv.local_name or "").lower(), dev.address.lower())

    return await BleakScanner.find_device_by_filter(match, timeout=timeout)


async def scan():
    found = await BleakScanner.discover(timeout=8.0, return_adv=True, service_uuids=[SVC])
    n = 0
    for dev, adv in found.values():
        sd = adv.service_data.get(SVC_DATA, b"")
        st = STATES.get(sd[0], f"0x{sd[0]:02x}") if sd else "?"
        caps = f"0x{sd[1]:02x}" if len(sd) > 1 else "?"
        print(f"placa: {adv.local_name or dev.name} {dev.address} estado={st} capacidades={caps} rssi={adv.rssi}")
        n += 1
    if n == 0:
        print("nenhuma placa anunciando Improv")
    return 0 if n else 1


async def run(args):
    if args.cmd == "scan":
        return await scan()
    dev = await find(args.alvo)
    if dev is None:
        print("nenhuma placa anunciando Improv" + (f" com o nome ou endereço {args.alvo}" if args.alvo else ""))
        return 1
    print(f"placa: {dev.name} {dev.address}", flush=True)
    async with BleakClient(dev) as c:
        if args.cmd == "code":
            v = bytes(await c.read_gatt_char(CHR_CODE))
            print("codigo:", v.decode("ascii", "replace") if v else "(nenhum)")
            return 0
        st = (await c.read_gatt_char(CHR_STATE))[0]
        er = (await c.read_gatt_char(CHR_ERROR))[0]
        print("estado:", STATES.get(st, hex(st)), flush=True)
        print("erro:", ERRORS.get(er, hex(er)), flush=True)
        if args.cmd == "state":
            print("capacidades:", hex((await c.read_gatt_char(CHR_CAPS))[0]))
            return 0
        results = asyncio.Queue()
        errors = asyncio.Queue()

        def on_state(_, v):
            print("estado:", STATES.get(v[0], hex(v[0])), flush=True)

        def on_error(_, v):
            print("erro:", ERRORS.get(v[0], hex(v[0])), flush=True)
            if v[0] != 0:
                errors.put_nowait(v[0])

        def on_result(_, v):
            r = parse_result(bytes(v))
            if r is None:
                print("resultado com checksum ou tamanho errado:", bytes(v).hex(), flush=True)
            else:
                results.put_nowait(r)

        await c.start_notify(CHR_STATE, on_state)
        await c.start_notify(CHR_ERROR, on_error)
        await c.start_notify(CHR_RESULT, on_result)
        if args.cmd == "info":
            cmd, pkt, wait = 0x03, rpc(0x03), 10
        else:
            ssid = args.ssid.encode("utf-8")
            pw = (password_from(args.senha_de) if args.senha_de else (args.senha or "")).encode("utf-8")
            cmd, pkt, wait = 0x01, rpc(0x01, bytes([len(ssid)]) + ssid + bytes([len(pw)]) + pw), WIFI_WAIT_S
            print(f"wifi: mandando a rede {args.ssid} (senha de {len(pw)} B)", flush=True)
        for i in range(0, len(pkt), 20):  # in writes of 20 B, as the protocol asks a client to handle
            await c.write_gatt_char(CHR_RPC, pkt[i:i + 20], response=True)
        loop = asyncio.get_running_loop()
        end = loop.time() + wait
        while loop.time() < end:
            if not errors.empty():
                return 1
            try:
                rc, strings = await asyncio.wait_for(results.get(), timeout=0.25)
            except asyncio.TimeoutError:
                continue
            if rc != cmd:
                continue
            if cmd == 0x03:
                print("info:", " | ".join(strings))
            else:
                print("url:", strings[0] if strings else "(nenhuma)")
            return 0
        print(f"sem resposta em {wait} s")
        return 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["scan", "state", "info", "code", "wifi"])
    ap.add_argument("ssid", nargs="?")
    ap.add_argument("senha", nargs="?")
    ap.add_argument("--alvo", help="nome BLE (BW-LED-XXXX) ou endereço da placa")
    ap.add_argument("--senha-de", help="sdkconfig de onde ler CONFIG_EXAMPLE_WIFI_PASSWORD")
    args = ap.parse_args()
    if args.cmd == "wifi" and not args.ssid:
        ap.error("wifi: falta o SSID")
    sys.stdout.reconfigure(encoding="utf-8")
    return asyncio.run(run(args))


if __name__ == "__main__":
    sys.exit(main())

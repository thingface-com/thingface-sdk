#!/usr/bin/env python3
"""A client of Improv Serial (improv-wifi.com/serial), for the example's provisioning (F1 T2.17): it opens the serial
without resetting the board, sends one command and prints what comes back, the board's log included.

    python tools/improv_cli.py PORT state             current state; when provisioned, the redirect URL
    python tools/improv_cli.py PORT info              device information
    python tools/improv_cli.py PORT wifi SSID [PASS]  Wi-Fi settings; on success, the redirect URL
    python tools/improv_cli.py PORT order ARQ         a trust order (the order-N.bin of the ceremony's sign-order) by
                                                       the vendor's command 0xF0, in pieces (F2 T10.4, scope §10.5)

Exit 0 with the answer printed as "url: <url>" (or "url: (nenhuma)"), "estado: ..." and "info: ..."; 1 when no answer
came in the time limit or the board answered an error. For an order: "ordem: aceita" exits 0, and "ordem: recusada" (the
reason is on the board's log) or "ordem: indisponivel" exit 1."""

import sys
import time

import serial

STATES = {0x02: "pronto", 0x03: "provisionando", 0x04: "provisionado"}
ERRORS = {0x00: "nenhum", 0x01: "pacote inválido", 0x02: "comando desconhecido", 0x03: "sem conexão", 0xFF: "?"}


def packet(ptype, data):
    p = b"IMPROV" + bytes([1, ptype, len(data)]) + data
    return p + bytes([sum(p) & 0xFF])


def rpc(cmd, data=b""):
    return packet(0x03, bytes([cmd, len(data)]) + data)


def strings(data):
    out, i = [], 0
    while i < len(data):
        n = data[i]
        out.append(data[i + 1:i + 1 + n].decode("utf-8", "replace"))
        i += 1 + n
    return out


def read_packets(port, until, want_result):
    """Yields (type, data) of each Improv packet; prints the log lines that come between them."""
    buf = b""
    while time.monotonic() < until:
        buf += port.read(256)
        while True:
            at = buf.find(b"IMPROV")
            text = buf if at < 0 else buf[:at]
            if b"\n" in text:
                line, _, rest = text.partition(b"\n")
                print("log:", line.decode("utf-8", "replace").rstrip(), flush=True)
                buf = rest + (b"" if at < 0 else buf[at:])
                continue
            if at < 0 or len(buf) < at + 9:
                break
            n = buf[at + 8]
            if len(buf) < at + 10 + n:
                break
            p = buf[at:at + 10 + n]
            buf = buf[at + 10 + n:]
            if sum(p[:-1]) & 0xFF != p[-1]:
                print("pacote com checksum errado", flush=True)
                continue
            yield p[7], p[9:9 + n]


def send_order(s, obj):
    """The order in pieces of up to 249 B (an Improv packet carries 255: the command, its length, the 4 B of the
    header), each one waiting for its answer. A packet of 249 B is 265 B on the wire: the LED example takes it whole
    since its serial's RX ring holds one (SERIAL_RX_BUF in examples/led/main/improv.c, 23/10); a build from before
    lost its end now and then (no answer, then "pacote inválido"), and pieces of up to 240 B (256 B on the wire)
    pass there too."""
    if not 0 < len(obj) <= 4093:
        print("ordem: tamanho fora de 1..4093 B", flush=True)
        return 2
    off = 0
    while off < len(obj):
        piece = obj[off:off + 249]
        s.write(rpc(0xF0, len(obj).to_bytes(2, "little") + off.to_bytes(2, "little") + piece))
        off += len(piece)
        answer = None
        for ptype, data in read_packets(s, time.monotonic() + 20, 0xF0):
            if ptype == 0x02 and data and data[0] != 0:
                print("erro:", ERRORS.get(data[0], hex(data[0])), flush=True)
                return 1
            if ptype == 0x04 and data and data[0] == 0xF0:
                answer = (strings(data[2:2 + data[1]]) or ["?"])[0]
                break
        if answer is None:
            print("sem resposta no prazo", flush=True)
            return 1
        if off < len(obj) and answer != "parte":
            print("ordem:", answer, flush=True)
            return 1
    print("ordem:", answer, flush=True)
    return 0 if answer == "aceita" else 1


def main(argv):
    if len(argv) < 2 or argv[1] not in ("state", "info", "wifi", "order"):
        print(__doc__)
        return 2
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = argv[0], 115200, 0.1
    s.dtr = False
    s.rts = False  # set before open: no reset, no bootloader
    s.open()
    time.sleep(0.2)
    s.reset_input_buffer()
    cmd = argv[1]
    if cmd == "order":
        rc = send_order(s, open(argv[2], "rb").read())
        s.close()
        return rc
    if cmd == "state":
        s.write(rpc(0x02))
        expect = 0x02
    elif cmd == "info":
        s.write(rpc(0x03))
        expect = 0x03
    else:
        ssid = argv[2].encode()
        pw = (argv[3] if len(argv) > 3 else "").encode()
        s.write(rpc(0x01, bytes([len(ssid)]) + ssid + bytes([len(pw)]) + pw))
        expect = 0x01
    rc = 1
    for ptype, data in read_packets(s, time.monotonic() + 45, expect):
        if ptype == 0x01:
            print("estado:", STATES.get(data[0], hex(data[0])), flush=True)
            if cmd == "state" and data[0] != 0x04:
                rc = 0
                break
        elif ptype == 0x02:
            print("erro:", ERRORS.get(data[0], hex(data[0])), flush=True)
            if data[0] != 0:
                break
        elif ptype == 0x04 and data and data[0] == expect:
            got = strings(data[2:2 + data[1]])
            if cmd == "info":
                print("info:", " | ".join(got), flush=True)
            else:
                print("url:", got[0] if got else "(nenhuma)", flush=True)
            rc = 0
            break
    else:
        print("sem resposta no prazo", flush=True)
    s.close()
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

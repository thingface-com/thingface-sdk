#!/usr/bin/env python3
"""Broken input for the two parsers of the SDK on a computer that the network reaches: the frames and the answer of the
gateway (ports/pc/src/wire.c) and the HTTP and the WebSocket of the local page (ports/pc/src/page.c). The program must go on:
no crash (build the driver with the sanitizers), and at the end it still pairs, answers and opens a tab.

    python tests/pc/fuzz_pc.py <driver_pc> [seconds] [seed]"""

import os
import random
import socket
import struct
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
driver, segundos, semente = sys.argv[1], int((sys.argv + ["", ""])[2] or 30), int((sys.argv + ["", "", ""])[3] or time.time())
sys.argv = [sys.argv[0], driver]
import test_pc_sdk as T  # noqa: E402
from nuvem import tlv  # noqa: E402

R = random.Random(semente)


def estraga(b):
    b = bytearray(b)
    for _ in range(R.choice((1, 1, 2, 5))):
        k = R.randrange(6)
        i = R.randrange(len(b) + 1)
        if k == 0 and b:
            b[i % len(b)] ^= 1 << R.randrange(8)
        elif k == 1:
            b[i:i] = R.randbytes(R.choice((1, 2, 7, 300)))
        elif k == 2:
            del b[i:i + R.choice((1, 3, 50))]
        elif k == 3 and b:
            b[i % len(b)] = R.choice((0, 1, 0x7D, 0x7E, 0x7F, 0x80, 0xFE, 0xFF))
        elif k == 4:
            b[i:i] = b[:R.randrange(1, 200)]
        elif len(b) > 9:
            struct.pack_into("<H", b, R.randrange(len(b) - 1), R.choice((0, 1, 0xFFFF, 0x8000, 4096)))
    return bytes(b)


def ws(op, p, mascara=False, fin=0x80):
    h = bytes([fin | op]) + (bytes([len(p)]) if len(p) < 126 else b"\x7e" + struct.pack(">H", len(p)))
    if not mascara:
        return h + p
    m = R.randbytes(4)
    return bytes([h[0], h[1] | 0x80]) + h[2:] + m + bytes(x ^ m[i & 3] for i, x in enumerate(p))


def quadro(tipo, p, flags=0, sessao=0):
    return struct.pack("<BBHI", tipo, flags, sessao, R.randrange(1, 1 << 20)) + p


def da_nuvem():
    s = R.randrange(0, 5)
    return R.choice((
        lambda: quadro(0x20, R.randbytes(R.choice((0, 5, 900, 8000))), R.choice((0, 1, 4, 0x24)), s),
        lambda: quadro(0x10, tlv(0x60, bytes([R.randrange(5)])) + tlv(0x61, R.randbytes(8)), 0, s),
        lambda: quadro(0x11, tlv(0x64, b"\1\0"), 0, s),
        lambda: quadro(0x22, tlv(0x70, struct.pack("<I", R.choice((0, 1, 5000, 0xFFFFFFFF)))), 0, s),
        lambda: quadro(0x27, tlv(0x97, R.randbytes(4)) + tlv(0x98, b"\0") + tlv(0x99, b"{}")),
        lambda: quadro(0x29, tlv(0xB7, R.randbytes(4)) + tlv(0xB8, b"\0")),
        lambda: quadro(0x66, tlv(0x9B, b"America/Sao_Paulo") + tlv(0x9C, b"<-03>3") + tlv(0x9D, b"pt-BR")),
        lambda: quadro(R.randrange(256), R.randbytes(R.randrange(40)), R.randrange(256), R.randrange(65536)),
    ))()


def main():
    print("semente", semente)
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
        t = T.Teste(d)
        n = t.nuvem()
        porta = T.porta_livre()
        p = t.programa(n, f"local-em {porta}", "calado", "eco 1")
        c = n.conexao()
        assert p.cmd("local") == "0" and p.cmd("senha") == "0"
        b = T.Local(porta, T.ultima(p, "senha ")[6:])
        fim = time.monotonic() + segundos
        feitos = [0, 0, 0]
        pedido = (f"GET /_devui/ws HTTP/1.1\r\nHost: 127.0.0.1:{porta}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                  f"Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: AAAAAAAAAAAAAAAAAAAAAA==\r\nOrigin: http://127.0.0.1:{porta}\r\n"
                  f"Sec-WebSocket-Protocol: devui-web.1\r\nCookie: {b.cookie}\r\n\r\n").encode()

        def http():
            while time.monotonic() < fim:
                try:
                    with socket.create_connection(("127.0.0.1", porta), 5) as s:
                        s.settimeout(0.05)
                        x = estraga(R.choice((pedido, pedido, pedido.replace(b"/_devui/ws", b"/"))))
                        k = R.randrange(len(x) + 1)
                        s.sendall(x[:k])
                        s.sendall(x[k:])
                        feitos[0] += 1
                        s.recv(4096)
                except OSError:
                    pass

        def abas():
            while time.monotonic() < fim:
                try:
                    a = b.aba()
                    if a.status != 101:
                        time.sleep(0.05)
                        if a.status == 401:  # the page started again: no login lives through it
                            b.entra(T.ultima(p, "senha ")[6:])
                        continue
                    a.s.settimeout(0.02)
                    for _ in range(R.randrange(1, 12)):
                        x = ws(2, quadro(R.choice((0x20, 0x21, 0x22, 0x30, 0x7F)), R.randbytes(R.choice((0, 9, 700))), R.choice((0, 1, 4, 0x24))), True)
                        a.s.sendall(estraga(x) if R.randrange(3) == 0 else x)
                        feitos[1] += 1
                    a.s.close()
                except (OSError, AssertionError, ConnectionError):
                    pass

        # one thread of each: the randoms keep their order as far as threads let them
        fios = [threading.Thread(target=f, daemon=True) for f in (http, http, abas, abas)]
        for f in fios:
            f.start()
        while time.monotonic() < fim:
            assert p.p.poll() is None, f"o programa terminou com {p.p.returncode}: {p.tudo[-30:]}"
            try:
                for _ in range(R.randrange(1, 30)):
                    x = da_nuvem()
                    x = ws(2, estraga(x) if R.randrange(2) else x)
                    with c.lock:
                        c.escreve(estraga(x) if R.randrange(12) == 0 else x)
                    feitos[2] += 1
                if R.randrange(4) == 0:
                    c.derruba()
            except (OSError, ValueError):
                pass
            if c.fim.wait(0.02):
                n.antes = estraga(ws(2, da_nuvem())) if R.randrange(3) == 0 else b""
                p.cmd("parar")  # the backoff would take the whole time
                p.cmd("iniciar")
                p.cmd("local")
                try:
                    c = n.conexao(3)
                except Exception:  # noqa: BLE001
                    n.antes = b""
            n.erros.clear()
        for f in fios:
            f.join(10)
        n.antes = b""
        p.cmd("parar")
        assert p.cmd("iniciar") == "0" and p.cmd("local") == "0"
        T.atual(p, n)
        t0 = time.monotonic()
        while b.entra(T.ultima(p, "senha ")[6:]) == 429 and time.monotonic() - t0 < 5:
            time.sleep(0.5)
        n.erros.clear()
        t.fim()
        print("pedidos HTTP %d, quadros de abas %d, quadros da nuvem %d: o programa segue inteiro" % tuple(feitos))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Broken input for the direct channel (ports/pc/src/direct.cpp) with real connections: offers, candidates and RTC frames bent on
their way, and messages of the DataChannels that no page of ours writes. The program must go on: no crash (build the driver with the
sanitizers), and at the end a page opens a channel and is answered. fuzz/fuzz_direct.cpp is the fast one, without connections.

    python tests/pc/fuzz_direct.py <driver_pc> <pagina_rtc> [seconds] [seed]"""

import os
import random
import struct
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
segundos, semente = int((sys.argv + [""] * 2)[3] or 30), int((sys.argv + [""] * 3)[4] or time.time())
sys.argv = sys.argv[:3]
import test_pc_direct as D  # noqa: E402
from nuvem import tlv  # noqa: E402

R = random.Random(semente)


def estraga(b):
    b = bytearray(b)
    for _ in range(R.choice((1, 1, 2, 6))):
        i, k = R.randrange(len(b) + 1), R.randrange(5)
        if k == 0 and b:
            b[i % len(b)] ^= 1 << R.randrange(8)
        elif k == 1:
            b[i:i] = R.choice((R.randbytes(7), b"9" * 30, b"\r\n", b"\0", b":", b" ", b"%s%n", b"a=candidate:x"))
        elif k == 2:
            del b[i:i + R.choice((1, 8, 90))]
        elif k == 3:
            b[i:i] = b[R.randrange(len(b) + 1):][:200]
        else:
            linhas = bytes(b).split(b"\r\n")
            R.shuffle(linhas)
            b = bytearray(b"\r\n".join(linhas))
    return bytes(b)


class Torta(D.Pagina):
    """A page whose words to the device are bent, some of them."""
    chance, feitos = 0, 0

    def rtc(self, op, *mais, kind=None):
        if self.chance and op in (3, 5) and R.random() < self.chance:
            Torta.feitos += 1
            t = 0xC5 if op == 3 else 0xC6
            mais = [tlv(t, estraga(m[3:])[:4096 if op == 3 else 512]) if m[0] == t else m for m in mais]
        super().rtc(op, *mais, kind=kind)


def crua():
    """A line of the page: one message of a DataChannel, as anybody would write it."""
    kind = R.choice((1, 1, 2))
    canal = 100 if R.randrange(3) == 0 else R.randrange(16) if kind == 1 else 0
    tipo = R.choice((1, 2, 3, 5, 6, 7, 7, 7, R.randrange(256))) if canal == 100 else R.choice((1, 1, 1, 1, R.randrange(256)))
    flags = R.choice((0, 1, 2, 3, 0x22, 0x26, 0x23, 0x42, R.randrange(256)))
    corpo = R.randbytes(R.choice((0, 1, 4, 5, 8, 80, 900)))
    if canal != 100 and flags & 2:
        n = len(corpo) + R.choice((0, 0, 0, 1, 5000, -1))
        corpo = struct.pack("<I", R.choice((max(0, n), max(0, n), max(0, n), 4 * 1024 * 1024, R.getrandbits(32) if R.randrange(20) == 0 else 7))) + corpo
    return f"cru {kind} {canal} {tipo} {flags} {R.randrange(40)} {corpo.hex()}"


def main():
    print("semente", semente)
    fim, abertos, mensagens, sessao = time.monotonic() + segundos, 0, 0, 0
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
        t = D.T(d)
        _, p, c = t.liga()
        while time.monotonic() < fim:
            assert p.p.poll() is None, f"o programa terminou com {p.p.returncode}: {p.tudo[-30:]}"
            sessao = sessao % 200 + 1
            g = Torta(c, sessao)
            torta = R.randrange(3) == 0
            if not torta:  # whatever the others did, a sound page opens
                g.abre()
                g.abre(D.TRANSF)
                abertos += 1
            try:
                if torta:  # the negotiation itself
                    g.chance = 0.7
                    for _ in range(R.randrange(1, 5)):
                        g.tent[1] += 1
                        g.escreve("oferta 1")
                        time.sleep(R.choice((0.02, 0.1, 0.4)))
                else:
                    if R.randrange(3) == 0:
                        g.escreve("confirma 0")
                    for _ in range(R.randrange(20, 400)):
                        g.escreve(crua())
                        mensagens += 1
                        if R.randrange(40) == 0:  # and the program answers meanwhile
                            k = next((l.split(" ")[2] for l in reversed(p.tudo[-200:]) if l.startswith("d ")), "1")
                            p.cmd(R.choice((f"d-enviar {k} {R.randrange(16)} {R.choice((0, 9, 70000))}", f"d-responder {k} {R.randrange(40)} 5000")))
                    time.sleep(0.1)
                if R.randrange(2):
                    # its own TLVs with anything in them (out of shape, the core ends the connection: fuzz/fuzz_rx.c)
                    c.manda(0x2C, tlv(0xC0, bytes([R.choice((2, 3, 5, 6, 9))])) + tlv(0xC1, g.canal) +
                            b"".join(tlv(R.randrange(0xC2, 0xC9), R.randbytes(R.choice((0, 1, 2, 2, 50)))) for _ in range(4)), 0, sessao)
                g.rtc(6, tlv(0x64, struct.pack("<H", 1000)))
            except (AssertionError, OSError) as e:
                assert p.p.poll() is None, f"o programa terminou com {p.p.returncode}: {p.tudo[-30:]}"
                if "sem resposta" in str(e):
                    raise
            g.fim()
            del c.paginas[g.s]
            c.manda(0x11, tlv(0x64, struct.pack("<H", 1000)), 0, sessao)  # or the ninth is refused
        g = t.pagina(c, 250)
        g.abre()
        s, l = g.soma("manda 1 1 0 100"), ""
        while f" 100 {s} " not in l:
            l = p.espera("d MESSAGE ")
        k = D.canal_de(p, l)
        assert p.cmd(f"d-enviar {k} 1 100") == "0" and g.msg()[4] == 100
        t.fim()
    print(f"{abertos} canais abertos, {mensagens} mensagens cruas, {Torta.feitos} ofertas e candidatos tortos: o programa segue inteiro")
    assert abertos and mensagens and Torta.feitos


if __name__ == "__main__":
    main()

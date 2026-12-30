#!/usr/bin/env python3
"""The house in Rust, whole: the example of this folder over the SDK of a computer, against the cloud of the tests.

    python bindings/rust/casa/test_casa.py <casa, the built example>"""

import os
import queue
import struct
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../tests/pc"))
from contrato import BLOCO, COMPLETO, PUBLISH, Historico  # noqa: E402
from nuvem import Autoridade, Nuvem, tlv  # noqa: E402

exe = os.path.abspath(sys.argv[1])
MARCA = bytes.fromhex("71a87f41")
linhas, tudo = queue.Queue(), []


def espera(inicio, s=12):
    fim = time.time() + s
    while True:
        try:
            l = linhas.get(timeout=max(0.01, fim - time.time()))
        except queue.Empty:
            raise SystemExit(f"FAIL não veio {inicio!r}: {tudo[-20:]}") from None
        if l.startswith(inicio):
            return l


def pede(c, sessao, p, timeout=5):
    """The screens that came before the answer, and it."""
    i, telas, fim = c.dado(sessao, p, flags=0x20), [], time.time() + timeout
    while True:
        q = c.quadros.get(timeout=max(0.01, fim - time.time()))
        if q[0] == 0x20 and q[1] & 0x40 and q[3] == i:
            return telas, q[4]
        if q[0] == PUBLISH and not q[4][0] & BLOCO:
            telas.append(q[4])


def completo(c):
    while True:
        q = c.espera(PUBLISH, 5)[4]
        if q[0] & COMPLETO and not q[0] & BLOCO:
            return q


with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
    ca = Autoridade(d)
    n = Nuvem(ca.folha())
    n.cota = (50, 4000)
    p = subprocess.Popen([exe, os.path.join(d, "dados"), "pk_casa"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         env={**os.environ, "ENDPOINT_HOST": "localhost", "ENDPOINT_PORT": str(n.porta), "ENDPOINT_CA": ca.roots})

    def le():
        for l in p.stdout:
            tudo.append(l.decode("utf-8", "replace").strip())
            linhas.put(tudo[-1])

    def digita(t):
        p.stdin.write(t.encode() + b"\n")
        p.stdin.flush()

    threading.Thread(target=le, daemon=True).start()
    try:
        c = n.conexao()
        assert c.hello[0x12] == b"1.0.0" and b"pk_casa" in c.hello.values(), c.hello
        h = Historico(2).anuncio(c, extra=tlv(0x8A, b"\1") + tlv(0x8D, b"\1"))
        assert h.id[0] == 1 and h.id[1].startswith(MARCA.hex()) and h.id[2] == "casa", h.id
        c.sessao(5, papel=2)
        assert completo(c)[-2:] == b"\0\0"  # the lamp and the gate
        time.sleep(0.4)
        # the front changes the lamp: it is published, and then answered
        telas, r = pede(c, 5, b"\xe0" + MARCA + b"\1\x7d")
        assert r == b"\xe2\0" and telas[-1][-1] == 125, (telas, r)
        espera("lampada em 125")
        # and opens the gate; the variable the program changes next goes to the screens too
        assert pede(c, 5, b"\xe1" + MARCA + b"\0\5\0")[1] == b"\xe2\0"
        espera("portao aberto por 5 s")
        while c.espera(PUBLISH, 5)[4][-1] != 1:
            pass
        # out of the range, and refused by the program
        assert pede(c, 5, b"\xe1" + MARCA + b"\0\x79\0")[1] == b"\xe2\2\0"
        digita("energia")
        time.sleep(0.3)
        assert pede(c, 5, b"\xe1" + MARCA + b"\0\5\0")[1] == b"\xe2\1\0"
        assert sum(l.startswith("portao aberto") for l in tudo) == 1, tudo
        # a reader may not
        c.sessao(6, papel=3)
        assert pede(c, 6, b"\xe1" + MARCA + b"\0\5\0")[1] == b"\xe2\6"
        # the button of the board tells the pages
        digita("")
        while True:
            q = c.espera(0x20, 5)
            if q[4][:1] == b"\xe3":
                break
        assert (q[2], q[4]) == (0, b"\xe3" + MARCA + b"\0" + struct.pack("<H", 5)), q
        assert p.poll() is None
    finally:
        p.kill()
        p.wait()
        if sys.exc_info()[0]:
            print("\n".join(tudo[-20:]))
print("ok")

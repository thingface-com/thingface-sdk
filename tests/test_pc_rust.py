#!/usr/bin/env python3
"""The Rust crate of the SDK on a computer (bindings/rust/devui-pc) by its example, whole, against the cloud of the tests:
the pairing code, the owner, a tab that asks and is answered, the state for all, the restart and the clean end.

    python tests/test_pc_rust.py <servidor, the built example>"""

import os
import queue
import struct
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pc"))
from nuvem import Autoridade, Nuvem, tlv, tlvs  # noqa: E402

exe = os.path.abspath(sys.argv[1])
linhas = queue.Queue()
tudo = []


def abre(pasta, nuvem, ca):
    p = subprocess.Popen([exe, pasta, "pk_teste"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         env={**os.environ, "ENDPOINT_HOST": "localhost", "ENDPOINT_PORT": str(nuvem.porta),
                              "ENDPOINT_CA": ca.roots})

    def le():
        for l in p.stdout:
            tudo.append(l.decode("utf-8", "replace").strip())
            linhas.put(tudo[-1])

    threading.Thread(target=le, daemon=True).start()
    return p


def espera(inicio, s=12):
    fim = time.time() + s
    while True:
        try:
            l = linhas.get(timeout=max(0.01, fim - time.time()))
        except queue.Empty:
            raise SystemExit(f"FAIL não veio {inicio!r}: {tudo[-20:]}") from None
        if l.startswith(inicio):
            return l


with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
    ca = Autoridade(d)
    n = Nuvem(ca.folha(), dono=False)
    p = abre(os.path.join(d, "dados"), n, ca)
    did = espera("dispositivo ").split(" ")[1]
    c = n.conexao()
    assert c.device_id == did and c.hello[7] == b"pk_teste"
    cod = tlvs(c.espera(0x40)[4])[0x46].decode()
    assert any(l.startswith(f"codigo {cod[:4]}-{cod[4:]}") for l in tudo), tudo
    n.dono = True
    c.fecha(1000)
    espera("Paired")
    c = n.conexao()
    c.sessao(9)
    espera("aba 9 abriu (Owner)")
    f, s, _, m, _ = c.mensagem()
    assert s == 0 and f & 0x14 == 0x14 and m.startswith(b'{"no_ar_s":'), (f, s, m)
    i = c.dado(9, "olá".encode(), flags=0x24)

    def resposta():
        while True:
            f, s, rid, m, _ = c.mensagem()
            if f & 0x40:
                return f, s, rid, m

    f, s, rid, m = resposta()
    assert (f, s, rid) == (0x44, 9, i) and '"voce_disse":"olá"'.encode() in m, (f, m)
    # the two answers that only read: in the callback, and later (P91)
    for pergunta in (b"versao", b"tempo"):
        i = c.dado(9, pergunta, flags=0x24)
        f, s, rid, m = resposta()
        assert (f, s, rid) == (0xC4, 9, i) and m.replace(b".", b"").isdigit(), (f, m)
    c.manda(0x66, tlv(0x9B, b"America/Sao_Paulo") + tlv(0x9C, b"<-03>3") + tlv(0x9D, b"pt-BR"))
    assert "America/Sao_Paulo" in espera("Prefs(")
    # killed and up again: the same device, with its owner
    p.kill()
    p.wait()
    p = abre(os.path.join(d, "dados"), n, ca)
    c = n.conexao()
    assert c.device_id == did
    c.sessao(2)
    espera("aba 2 abriu")
    c.dado(2, b"sair", flags=0x24)
    espera("parado")
    assert p.wait(10) == 0 and c.fim.wait(3) and c.fechou == 1000, (p.returncode, c.fechou)
    assert not n.erros, n.erros
print("ok")

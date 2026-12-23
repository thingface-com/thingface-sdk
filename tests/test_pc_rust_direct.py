#!/usr/bin/env python3
"""The direct channel by the Rust crate (bindings/rust/devui-pc), by its example `direto`, whole, against a page (tests/pc/pagina_rtc.cpp)
with a real WebRTC and the cloud of the tests: the live signal, the list of the files, one whole by pieces, the names that are no file of
the folder, and the channel that comes back after its connection fell.

    python tests/test_pc_rust_direct.py <direto, the built example> <pagina_rtc>"""

import os
import queue
import struct
import subprocess
import sys
import tempfile
import threading
import time

exe = os.path.abspath(sys.argv[1])
import test_pc_direct as D  # noqa: E402  (it reads the two arguments)
from nuvem import Autoridade, Nuvem  # noqa: E402
from test_pc_sdk import soma  # noqa: E402

linhas, tudo = queue.Queue(), []


def espera(inicio, s=15):
    fim = time.time() + s
    while True:
        try:
            l = linhas.get(timeout=max(0.01, fim - time.time()))
        except queue.Empty:
            raise SystemExit(f"FAIL não veio {inicio!r}: {tudo[-20:]}") from None
        if l.startswith(inicio):
            return l


def pede(g, i, texto):
    b = texto.encode()
    g.escreve(f"cru 2 0 1 {0x02 | 0x04 | 0x20} {i} {(struct.pack('<I', len(b)) + b).hex()}")
    while True:
        m = g.msg()
        if m[0] == D.TRANSF:
            assert (m[2], m[3]) == (i, 0x40), m
            return m


with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
    pasta = os.path.join(d, "arquivos")
    os.makedirs(os.path.join(pasta, "dentro"))
    grande = bytes((i * 31 >> 3) & 255 for i in range(2_500_000))
    for nome, b in (("grande.bin", grande), ("olá mundo.txt", b"oi"), ("vazio", b"")):
        with open(os.path.join(pasta, nome), "wb") as f:
            f.write(b)
    with open(os.path.join(d, "segredo"), "wb") as f:
        f.write(b"fora da pasta")
    ca = Autoridade(d)
    n = Nuvem(ca.folha())
    p = subprocess.Popen([exe, os.path.join(d, "dados"), pasta], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         env={**os.environ, "ENDPOINT_HOST": "localhost", "ENDPOINT_PORT": str(n.porta), "ENDPOINT_CA": ca.roots})

    def le():
        for l in p.stdout:
            tudo.append(l.decode("utf-8", "replace").strip())
            linhas.put(tudo[-1])

    threading.Thread(target=le, daemon=True).start()
    try:
        try:
            c = n.conexao()
        except queue.Empty:
            raise SystemExit(f"FAIL sem conexão com a nuvem ({p.poll()}): {tudo[-20:]}") from None
        opcoes = struct.unpack("<I", c.hello[0x25])[0]
        assert opcoes & 1 << 9, f"sem o DIRECT no HELLO: {opcoes:x}"
        g = D.Pagina(c, 3)
        g.abre()
        espera("canal 1 abriu")
        # the signal: 20 samples of 4 bytes, 50 times a second, by the stream 1
        t0, vieram = time.time(), 0
        while time.time() - t0 < 2:
            m = g.msg()
            assert (m[0], m[1], m[4]) == (D.VIVO, 1, 80), m
            vieram += 1
        assert vieram > 60, f"{vieram} mensagens do sinal em 2 s"
        g.abre(D.TRANSF)
        lista = "2500000\tgrande.bin\n2\tolá mundo.txt\n0\tvazio\n".encode()
        m = pede(g, 1, "lista")
        assert m[4] == len(lista) and m[5] == soma(lista), m
        de, i = 0, 2
        while True:
            m = pede(g, i, f"ler {de} grande.bin")
            parte = grande[de:de + (1 << 20)]
            assert m[4] == len(parte) and (not parte or m[5] == soma(parte)), (m, de)
            de, i = de + len(parte), i + 1
            if not parte:
                break
        assert de == len(grande)
        assert pede(g, i, "ler 0 olá mundo.txt")[4] == 2
        for ruim in ("ler 0 ../segredo", "ler 0 dentro", "ler 0 dentro/../../segredo", "ler x grande.bin", "ler -1 grande.bin", "ler 0", "nada", "",
                     "ler 99999999999999999999 grande.bin"):
            i += 1
            assert pede(g, i, ruim)[4] == 0, ruim
        # the connection falls and the same channel comes back, with the signal
        g.escreve("derruba 1")
        g.abre()
        espera("canal 1 abriu")
        while g.msg()[0] != D.VIVO:
            pass
        g.rtc(6, D.tlv(0x64, struct.pack("<H", 4403)))
        espera("canal 1 fechou (4403)")
        assert p.poll() is None and not n.erros, (p.returncode, n.erros)
        g.fim()
    finally:
        p.kill()
        n.fecha()
print(f"ok: {vieram / 2:.0f} mensagens do sinal por segundo, 2,5 MB em pedaços de 1 MB, {i} pedidos")

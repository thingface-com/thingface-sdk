#!/usr/bin/env python3
"""tools/contract-sim (a device with a contract, from the command line) against the cloud of the tests: the three versions of the
contract, the samples kept in a file of the program ("buffer": "app") through a killed process, a slow store and a cloud that
says no, and a program that stops publishing. And its generated files are the ones of its contracts.

    python tests/test_contract_sim.py <contract_sim> [scenario...]"""

import concurrent.futures
import glob
import os
import queue
import re
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests", "pc"))
from contrato import AMOSTRA, COMPLETO, DEPOIS, PUBLISH, RECUSADO, Historico, partes, ritmos  # noqa: E402
from nuvem import Autoridade, Nuvem, tlv  # noqa: E402

SIM = os.path.abspath(sys.argv[1])
DEMO = os.path.join(ROOT, "tools", "contract-sim")
NINGUEM = tlv(0x8A, b"\0")
CENARIOS = []


def cenario(f):
    CENARIOS.append(f)
    return f


class Simulado:
    def __init__(self, t, nuvem, *opcoes, pasta="dados"):
        self.p = subprocess.Popen([SIM, "--data", os.path.join(t.raiz, pasta), "--host", "localhost", "--port", str(nuvem.porta), "--ca",
                                   t.ca.roots, "--stats", "0", *map(str, opcoes)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  creationflags=getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0))
        self.linhas, self.tudo = queue.Queue(), []
        threading.Thread(target=self._le, daemon=True).start()
        t.programas.append(self)

    def _le(self):
        for l in self.p.stdout:
            l = l.decode("utf-8", "replace").rstrip("\r\n")
            self.tudo.append(l)
            self.linhas.put(l)
        self.linhas.put(None)

    def espera(self, padrao, timeout=20):
        fim = time.time() + timeout
        while True:
            try:
                l = self.linhas.get(timeout=max(0.01, fim - time.time()))
            except queue.Empty:
                l = None
            assert l is not None, f"não veio {padrao!r}: {self.tudo[-25:]}"
            m = re.search(padrao, l)
            if m:
                return m

    def termina(self):
        """As Ctrl+C: it ends by itself, with the flush."""
        self.p.send_signal(getattr(signal, "CTRL_BREAK_EVENT", signal.SIGTERM))

    def mata(self):
        self.p.kill()
        self.p.wait()


class Teste:
    def __init__(self, raiz):
        self.raiz, self.programas, self.nuvens = raiz, [], []
        self.ca = Autoridade(raiz)

    def nuvem(self):
        n = Nuvem(self.ca.folha())
        n.cota = (20, 4000)
        self.nuvens.append(n)
        return n


@cenario
def gerados(t):
    """The headers and the page's module in the folder are what the CLI gives now."""
    jsons = sorted(glob.glob(os.path.join(DEMO, "demo.v*.json")))
    assert len(jsons) == 3
    cli = [sys.executable, os.path.join(ROOT, "tools", "devui.py"), "contract", "gen"]
    for i, j in enumerate(jsons):
        subprocess.run([*cli, j, "--c", os.path.join(DEMO, f"demo_v{i + 1}_contract.h"), "--check"], check=True, stdout=subprocess.DEVNULL)
    subprocess.run([*cli, *jsons, "--js", os.path.join(DEMO, "demo_contract.js"), "--check"], check=True, stdout=subprocess.DEVNULL)


@cenario
def versoes(t):
    """Each version says its own number and hash, and with somebody watching the screen comes whole, then what changed."""
    with open(os.path.join(DEMO, "demo_contract.js"), encoding="utf-8") as f:
        hashes = re.findall(r'hash"?: ?"([0-9a-f]{64})"', f.read())
    assert len(hashes) == 3, hashes
    for v, so_historico in ((1, False), (2, True)):
        n = t.nuvem()
        p = Simulado(t, n, "--contract", v, "--sim", "noise", "--publish", 50, pasta=f"dados{v}")
        c = n.conexao()
        h = Historico({1: 9, 2: 15}[v]).anuncio(c, extra=tlv(0x8A, b"\1") + ritmos(tela=(200, 5000, 10000, 0)))
        assert h.id == (v, hashes[v - 1], "demo"), h.id
        c.sessao(5)
        h.atende(c, 6, lambda: len(h.telas) >= 8 and len(h.guardadas) >= 2)
        completas = [m for m in h.telas if m[0] & COMPLETO]
        assert completas and len(completas) < len(h.telas) / 2, [m[:1].hex() for m in h.telas]
        com_amostra = [m for m in h.telas if m[0] & AMOSTRA]
        assert com_amostra, "uma mensagem serve às duas"
        for m in com_amostra:
            # a field only of the history: the cloud takes the sample out, so the common ones go in the screen's part too
            corpo = partes(m)[2][2]
            if not m[0] & COMPLETO:
                assert bool(corpo and corpo[0] & 1) == so_historico, m.hex()
        p.termina()
        h.atende(c, 6, lambda: p.p.poll() is not None)
        assert p.p.returncode == 0 and "flush 0" in p.tudo, p.tudo[-5:]


@cenario
def arquivo_do_programa(t):
    """buffer "app": the file outlives a killed process, and every sample arrives once the cloud takes them, in order, with no hole."""
    n = t.nuvem()
    p = Simulado(t, n, "--flush", 0)  # the data folder knows its owner
    n.conexao()
    p.espera("ev online")
    p.termina()
    p.p.wait(15)
    arq = os.path.join(t.raiz, "amostras.bin")
    opcoes = ("--contract", 3, "--store", arq, "--slow-store", 150)
    p = Simulado(t, n, *opcoes)
    c = n.conexao()
    h = Historico(15).anuncio(c, extra=NINGUEM + ritmos())
    primeira = h.serie
    assert h.geracao == 7
    h.atende(c, 12, lambda: len(h.guardadas) >= 3)
    # the cloud says "later", then nothing at all: the samples stay in the file
    q = c.espera(PUBLISH)
    s, xs = h.le(q)
    h.confirma(c, s, xs[0][0], xs[-1][0], DEPOIS, 60000)
    time.sleep(3)
    ate_aqui = max(k[1] for k in h.guardadas)
    p.mata()
    # what a power loss leaves: a record cut in the middle
    with open(arq, "ab") as f:
        f.write(struct.pack("<BBH", 1, 1, 43) + b"cortado")
    p = Simulado(t, n, *opcoes)
    abriu = p.espera(r"store open records=(\d+) answered=(\d+)")
    assert int(abriu[1]) > int(abriu[2]) > 0, abriu[0]
    c = n.conexao()
    h.anuncio(c, extra=NINGUEM + ritmos())
    assert h.serie != primeira, "outra partida, outra série"
    h.atende(c, 25, lambda: any(k[0] == h.serie and k[1] >= 4 for k in h.guardadas))
    assert max(k[1] for k in h.guardadas if k[0] == primeira) > ate_aqui, "as da partida anterior também chegaram"
    assert not h.buracos(), h.buracos()
    horas = [h.guardadas[k][0] for k in sorted(h.guardadas, key=lambda k: (k[0] != primeira, k[1]))]
    assert horas == sorted(horas), horas
    # of the last run, only what it made before knowing the cloud's time has none
    assert all(horas) and {k[0] for k in h.guardadas} == {primeira, h.serie}, h.guardadas
    # refused: the program is told, and goes on
    fim = time.time() + 10
    while time.time() < fim:
        q = c.espera(PUBLISH)
        veio = h.le(q)
        if veio:
            h.confirma(c, veio[0], veio[1][0][0], veio[1][-1][0], RECUSADO)
            break
    p.espera(r"ev stored series=\d+ last=\d+ ok=0")
    p.termina()
    h.atende(c, 10, lambda: p.p.poll() is not None)
    assert p.p.returncode == 0
    assert re.search(r"store kept=\d+ waiting=0 ", "\n".join(p.tudo)), p.tudo[-4:]


@cenario
def congelado(t):
    """A program that stops publishing: no sign of life, no sample, with the connection up."""
    n = t.nuvem()
    p = Simulado(t, n, "--sim", "steady", "--freeze-at", 7, "--stats", 1)
    c = n.conexao()
    h = Historico(9).anuncio(c, extra=tlv(0x8A, b"\1") + ritmos(tela=(1000, 5000, 10000, 0)))
    c.sessao(5)
    p.espera("frozen", 12)
    h.atende(c, 7)  # one sign of life may still tell of the last publish()
    antes = (len(h.telas), len(h.guardadas))
    assert antes[0] >= 2 and antes[1] >= 2, antes
    h.atende(c, 8)
    assert (len(h.telas), len(h.guardadas)) == antes, "nada sai de um programa travado"
    # every sample made before it stopped, however late the connection came, is in the cloud: none waits on the device
    ultima = [l for l in p.tudo if l.startswith("history ")][-1]
    feitas = int(re.search(r" next=(\d+)", ultima)[1]) - 1
    assert len(h.guardadas) == feitas and " pending=0 " in ultima, (ultima, sorted(h.guardadas))
    assert not c.fim.is_set()


def roda(f):
    t0 = time.time()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
        t = Teste(d)
        try:
            f(t)
            for n in t.nuvens:
                assert not n.erros, n.erros
            return f.__name__, None, time.time() - t0
        except BaseException:  # noqa: BLE001
            saida = "\n".join(l[:200] for p in t.programas for l in p.tudo[-20:])
            return f.__name__, traceback.format_exc(limit=-3) + saida, time.time() - t0
        finally:
            for p in t.programas:
                p.mata()
            for n in t.nuvens:
                n.fecha()


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    quais = [f for f in CENARIOS if not sys.argv[2:] or f.__name__ in sys.argv[2:]]
    ruins = 0
    with concurrent.futures.ThreadPoolExecutor(4) as ex:
        for nome, erro, s in ex.map(roda, quais):
            print(f"{'ok  ' if erro is None else 'FAIL'} {nome} ({s:.1f} s)" + (f"\n{erro}" if erro else ""))
            ruins += erro is not None
    return 1 if ruins or not quais else 0


if __name__ == "__main__":
    sys.exit(main())

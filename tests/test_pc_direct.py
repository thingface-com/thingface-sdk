#!/usr/bin/env python3
"""The direct channel of the SDK on a computer (spec §13p): the program (tests/pc/driver_pc.c) and a page (tests/pc/pagina_rtc.cpp)
with a real WebRTC between them, and the cloud of the tests carrying the negotiation.

    python tests/test_pc_direct.py <driver_pc> <pagina_rtc> [scenario...]"""

import concurrent.futures
import os
import queue
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback

PAGINA = os.path.abspath(sys.argv[2])
QUAIS = sys.argv[3:]
sys.argv = [sys.argv[0], sys.argv[1]]
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_pc_sdk as sdk  # noqa: E402
from test_pc_sdk import E, Teste, parou  # noqa: E402
from nuvem import tlv, tlvs  # noqa: E402

VIVO, TRANSF = 1, 2
CENARIOS = []


def cenario(f):
    CENARIOS.append(f)
    return f


def reparte(c):
    juntos = {}
    while True:
        _, f, s, _, p = c.rtc.get()
        juntos[s] = juntos.get(s, b"") + p
        if not f & 1:
            v = tlvs(juntos.pop(s))
            if s in c.paginas:
                try:
                    c.paginas[s].quadro(v)
                except OSError:
                    pass  # that page is gone


class Pagina(sdk.Programa):
    """The page, and the cloud's part of its negotiation: what it says goes to the device by the connection c, and back."""

    def __init__(self, c, sessao, papel=1, manda=1, prazo=120, conceder=True):
        self.p = subprocess.Popen([PAGINA], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.linhas, self.tudo = queue.Queue(), []
        self.c, self.s, self.canal = c, sessao, os.urandom(16)
        self.tent = {VIVO: 0, TRANSF: 0}
        self.manda_ = manda
        self.fechou, self.recusa = None, None
        threading.Thread(target=self._le, daemon=True).start()
        c.sessao(sessao, papel=papel)
        if conceder:
            self.concede(VIVO, prazo)
        self.ouve(c)

    def rtc(self, op, *mais, kind=None):
        p = tlv(0xC0, bytes([op])) + tlv(0xC1, self.canal) + (tlv(0xC2, bytes([kind])) if kind else b"") + b"".join(mais)
        i = None
        for k in range(0, len(p), 700):  # in pieces, as the cloud cuts them
            i = self.c.manda(0x2C, p[k:k + 700], 1 if k + 700 < len(p) else 0, self.s, i)

    def concede(self, kind, prazo=120, ice=b'[{"urls":["stun:127.0.0.1:9"]}]'):
        self.rtc(2, tlv(0xC3, struct.pack("<H", prazo)), tlv(0x77, bytes([self.manda_])), tlv(0xC4, ice), kind=kind)

    def ouve(self, c):
        """The RTC frames the device sends on this connection."""
        if not hasattr(c, "paginas"):  # one reader for the connection: the order of the frames is the cloud's
            c.paginas = {}
            threading.Thread(target=reparte, args=(c,), daemon=True).start()
        c.paginas[self.s] = self

    def quadro(self, v):
        op = v[0xC0][0]
        if v[0xC1] != self.canal:
            return
        if op == 6:
            self.fechou = struct.unpack("<H", v[0x64])[0]
        elif op == 7:
            self.recusa = v[0xC7][0]
        elif struct.unpack("<H", v[0xC8])[0] == self.tent[v[0xC2][0]]:
            self.escreve(f"{'resposta' if op == 4 else 'cand'} {v[0xC2][0]} {(v[0xC5] if op == 4 else v[0xC6]).hex()}")

    def escreve(self, l):
        self.p.stdin.write(l.encode() + b"\n")
        self.p.stdin.flush()

    def _le(self):
        for l in self.p.stdout:
            l = l.decode("utf-8", "replace").rstrip("\r\n")
            a = l.split(" ")
            if a[0] in ("sdp", "cand") and int(a[1]) in self.tent:
                k = int(a[1])
                n = tlv(0xC8, struct.pack("<H", self.tent[k]))
                try:
                    self.rtc(3 if a[0] == "sdp" else 5, n, tlv(0xC5 if a[0] == "sdp" else 0xC6, bytes.fromhex(a[2])), kind=k)
                except OSError:
                    pass
                continue
            self.tudo.append(l)
            self.linhas.put(l)
        self.linhas.put(None)

    def abre(self, kind=VIVO):
        if kind == TRANSF:
            self.concede(TRANSF)
        self.tent[kind] += 1
        self.escreve(f"oferta {kind}")
        self.espera(f"aberta {kind}", 20)

    def msg(self, timeout=20):
        a = self.espera("msg ", timeout).split(" ")
        return int(a[1]), int(a[2]), int(a[3]), int(a[4], 16), int(a[5]), a[6]

    def soma(self, cmd):
        self.escreve(cmd)
        return self.espera("soma ")[5:]

    def fim(self):
        self.p.kill()
        self.p.wait()


def canal_de(p, l=None):
    return int((l or p.espera("d OPEN ")).split(" ")[2])


def campos(l):
    return dict(x.split("=", 1) for x in l.split(" ") if "=" in x)


class T(Teste):
    def __init__(self, raiz):
        super().__init__(raiz)
        self.paginas = []

    def liga(self, *antes, opcoes="1", **k):
        n = self.nuvem()
        p = self.programa(n, "direto " + opcoes, *antes)
        c = n.conexao()
        p.espera("ev ONLINE")
        return n, p, c

    def pagina(self, c, s, **k):
        x = Pagina(c, s, **k)
        self.paginas.append(x)
        return x

    def fim(self):
        for x in self.paginas:
            assert not any(l.startswith("ERRO") for l in x.tudo), [l for l in x.tudo if l.startswith("ERRO")]
            x.fim()
        super().fim()


@cenario
def basico(t):
    n, p, c = t.liga()
    assert struct.unpack("<I", c.hello[0x25])[0] & (1 << 9), "o HELLO anuncia o canal"
    g = t.pagina(c, 3)
    g.abre()
    l = p.espera("d OPEN ")
    k, f = canal_de(p, l), campos(l)
    assert (f["s"], f["papel"], f["de-novo"]) == ("3", "1", "0"), l
    # both ways, on several streams, small and the largest
    for fluxo, tam in ((0, 0), (0, 1), (5, 16383), (15, 16385), (1, 300000), (2, (4 << 20) + (64 << 10))):
        s = g.soma(f"manda 1 {fluxo} 0 {tam}")
        l = p.espera("d MESSAGE ").split(" ")
        assert (l[2], campos(" ".join(l))["fluxo"], l[-3], l[-2]) == (str(k), str(fluxo), str(tam), s), l
        assert p.cmd(f"d-enviar {k} {fluxo} {tam}") == "0"
        s = [x for x in p.tudo if x.startswith("soma ")][-1][5:]
        assert g.msg()[1:] == (fluxo, *g_id(g), 0, tam, s)
    assert p.cmd(f"d-texto {k} 4 olá") == "0" and g.msg()[3] == 4
    assert p.cmd(f"d-enviar {k} 1 {(4 << 20) + (64 << 10) + 1}") == E["SIZE"]
    assert p.cmd(f"d-enviar {k} 16 5") == E["ARG"] and p.cmd("d-enviar 999 1 5") == E["NOT_FOUND"]
    time.sleep(2.3)
    assert p.cmd(f"d-info {k} 2") == "0"
    i = [x for x in p.tudo if x.startswith("info ")][-1].split(" ")
    assert i[1] == "0" and 0 <= int(i[4]) < 500 and i[5:] == ["0", "1"], i
    g.escreve("cru 1 100 3 0 0 02")
    time.sleep(0.2)
    p.cmd(f"d-info {k} 2")
    assert [x for x in p.tudo if x.startswith("info ")][-1].split(" ")[5] == "2", "a página diz que foi pelo TURN"
    # the program closes with a reason of its own: the page and the cloud hear it, and nothing comes after the CLOSE
    assert p.cmd(f"d-fechar {k} 5000") == E["ARG"] and p.cmd(f"d-fechar {k} 4901") == "0"
    assert campos(p.espera("d CLOSE "))["motivo"] == "4901"
    assert g.espera("controle 1 4 ").endswith(struct.pack("<H", 4901).hex())
    assert p.cmd(f"d-enviar {k} 1 5") == E["NOT_FOUND"] and p.cmd(f"d-info {k} 1") == E["NOT_FOUND"]
    time.sleep(0.2)
    assert g.fechou == 4901


def g_id(g):
    return (int([l for l in g.tudo if l.startswith("msg ")][-1].split(" ")[3]),)


@cenario
def pedidos(t):
    """Requests by the transfers: answered out of order and later, given up, above the ceiling, and with that connection lost."""
    n, p, c = t.liga()
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    g.abre(TRANSF)
    for i in range(1, 4):
        g.escreve(f"pedido 2 {i} 32 {i * 1000}")
        l = p.espera("d MESSAGE ")
        assert campos(l)["fluxo"] == "256" and campos(l)["id"] == str(i) and " 20 id=" in l, l
    for i, tam in ((2, 2000000), (1, 10), (3, 0)):
        assert p.cmd(f"d-responder {k} {i} {tam}") == "0"
        m = g.msg()
        assert (m[0], m[2], m[3], m[4]) == (2, i, 0x40, tam), m
    assert p.cmd(f"d-responder {k} 2 5") == "0", "de novo: aceita e jogada fora"
    # given up by the page
    g.escreve("pedido 2 4 32 5")
    p.espera("d MESSAGE ")
    g.escreve("cru 2 100 2 0 4 ")
    time.sleep(0.2)
    assert p.cmd(f"d-responder {k} 4 77") == "0" and p.cmd(f"d-enviar {k} 256 88") == E["ARG"]
    g.escreve("pedido 2 5 32 5")
    p.espera("d MESSAGE ")
    assert p.cmd(f"d-responder {k} 5 88") == "0" and g.msg()[4] == 88, "a resposta do cancelado não vai"
    # a request on a live stream is no request; the cancel that made room for the 17th may come after it; the 33rd is not taken
    for i in range(10, 43):
        g.escreve(f"pedido 2 {i} 32 1")
    for i in range(10, 42):
        assert campos(p.espera("d MESSAGE "))["id"] == str(i)
    time.sleep(0.2)
    assert not any("id=42 " in l for l in p.tudo)
    # the transfers fall: the live goes on, with no event to the program; an answer to a lost request is thrown away
    g.escreve("derruba 2")
    time.sleep(1)
    assert p.cmd(f"d-responder {k} 10 5") == "0" and p.cmd(f"d-enviar {k} 1 500") == "0" and g.msg()[0] == 1
    g.abre(TRANSF)
    g.escreve("pedido 2 40 32 1")
    p.espera("d MESSAGE ")
    assert p.cmd(f"d-responder {k} 40 9") == "0" and g.msg()[2] == 40
    assert not any(l.startswith(("d CLOSE", "d OPEN")) for l in p.tudo[p.tudo.index(next(l for l in p.tudo if l.startswith("d OPEN"))) + 1:])


@cenario
def fila(t):
    """A page that does not confirm: the queue fills, tells, empties and gives room; the count is of what did not arrive."""
    n, p, c = t.liga("calado")
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    assert p.cmd(f"d-limite {k} 1 1000000 200000") == "0" and p.cmd(f"d-limite {k} 1 0 0") == E["ARG"]
    g.escreve("confirma 0")
    g.espera("ok confirma")
    assert p.cmd(f"d-encher {k} 1 50000 100") == E["NO_MEM"]
    foi = int([l for l in p.tudo if l.startswith("foram ")][-1][6:])
    assert 20 <= foi <= 40, foi
    assert p.cmd(f"d-enviar {k} 1 1000001") == E["SIZE"], "acima do limite da fila: nunca caberia"
    time.sleep(0.6)
    assert p.cmd(f"d-info {k} 1") == "0"
    i = [x for x in p.tudo if x.startswith("info ")][-1].split(" ")
    assert int(i[1]) == foi * 50000 and 500 <= int(i[2]) < 5000, (i, foi)
    # another stream is not held by it... but the network's window is one: with the page confirming, it goes at once
    assert not any(l.startswith("d ROOM") for l in p.tudo)
    assert p.cmd(f"d-esvaziar {k} 1") == "0"
    fora = int([l for l in p.tudo if l.startswith("fora ")][-1][5:])
    assert campos(p.espera("d ROOM "))["fluxo"] == "1", "esvaziar também dá lugar, e avisa"
    g.escreve("confirma 1")
    vieram = 0
    while vieram < foi - fora:
        m = g.msg()
        assert m[4] == 50000
        vieram += 1
    assert p.cmd(f"d-enviar {k} 1 1234") == "0" and g.msg()[4] == 1234, "a mensagem no meio terminou, e a ordem ficou"
    p.cmd(f"d-info {k} 1")
    time.sleep(0.2)
    p.cmd(f"d-info {k} 1")
    assert [x for x in p.tudo if x.startswith("info ")][-1].split(" ")[1] == "0"
    # fill and be told, again and again: no refusal without its ROOM
    for _ in range(12):
        while p.cmd(f"d-encher {k} 1 90000 30") == "0":
            pass
        p.espera("d ROOM ")


@cenario
def memoria(t):
    """direct_memory: a stream with nothing queued refused for the others' sake is told when they give room."""
    n, p, c = t.liga(opcoes="1 0 5000000")
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    g.escreve("confirma 0")
    g.espera("ok confirma")
    assert p.cmd(f"d-encher {k} 1 1000000 9") == E["NO_MEM"]
    assert p.cmd(f"d-enviar {k} 2 1100000") == E["NO_MEM"], "o fluxo 2 está vazio, e a memória, cheia"
    g.escreve("confirma 1")
    fluxos = {campos(p.espera("d ROOM "))["fluxo"], campos(p.espera("d ROOM "))["fluxo"]}
    assert fluxos == {"1", "2"} and p.cmd(f"d-enviar {k} 2 1100000") == "0"


@cenario
def vez(t):
    """The streams take turns, and the stream 0 goes ahead: a command never waits for the video."""
    n, p, c = t.liga("calado")
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    g.escreve("confirma 0")
    g.espera("ok confirma")
    for f in (1, 2, 3):
        assert p.cmd(f"d-encher {k} {f} 200000 10") == "0"
    assert p.cmd(f"d-enviar {k} 0 100") == "0"
    g.escreve("confirma 1")
    ordem = [g.msg()[1] for _ in range(31)]
    assert ordem.index(0) <= 1, ordem
    resto = [f for f in ordem if f]
    assert all(set(resto[i:i + 3]) == {1, 2, 3} for i in range(0, 30, 3)), resto


@cenario
def volta(t):
    """The WebRTC made again: OPEN with reopened on the same channel, before any message, with the queues empty."""
    n, p, c = t.liga()
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    assert p.cmd(f"d-limite {k} 1 300000 100000") == "0"
    g.escreve("confirma 0")
    g.espera("ok confirma")
    p.cmd(f"d-encher {k} 1 100000 9")
    g.escreve("derruba 1")
    g.escreve("confirma 1")
    time.sleep(1)
    assert p.cmd(f"d-enviar {k} 1 10") == "0", "sem conexão não vai a lugar nenhum, e não é erro"
    g.abre()
    l = p.espera("d OPEN ")
    assert canal_de(p, l) == k and campos(l)["de-novo"] == "1"
    assert p.cmd(f"d-enviar {k} 1 4321") == "0"
    m = g.msg()
    while m[0] == 1 and m[4] == 100000:
        m = g.msg()  # the ones of the connection before that had arrived
    assert m[4] == 4321, "nada da conexão velha chega na nova"
    assert p.cmd(f"d-enviar {k} 1 300001") == E["SIZE"], "o limite continua depois da volta"


@cenario
def nuvem_cai(t):
    """The cloud goes and comes back: the channel does not feel it, and changes session with the grant."""
    n, p, c = t.liga()
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    c.derruba()
    p.espera("ev OFFLINE")
    s = g.soma("manda 1 2 0 5000")
    assert p.espera("d MESSAGE ").split(" ")[-2] == s
    c2 = n.conexao()
    p.espera("ev ONLINE")
    g.c, g.s = c2, 9
    c2.sessao(9)
    g.concede(VIVO)
    time.sleep(0.3)
    g.soma("manda 1 2 0 5")
    l = p.espera("d MESSAGE ")
    assert canal_de(p, l) == k and campos(l)["s"] == "9"


@cenario
def prazo(t):
    """No renewal: the channel ends by itself at the end of the grant, and the renewal keeps it."""
    n, p, c = t.liga()
    t0 = time.monotonic()  # of the grant, and not of the channels open: on a busy machine that takes seconds
    a, b = t.pagina(c, 3, prazo=30), t.pagina(c, 4, prazo=30)
    a.abre()
    ka = canal_de(p)
    b.abre()
    kb = canal_de(p)
    abriram = time.monotonic() - t0
    time.sleep(max(0, 20 - abriram))
    b.concede(VIVO, 60)
    l = p.espera("d CLOSE ", 20)
    durou = time.monotonic() - t0
    assert canal_de(p, l) == ka and campos(l)["motivo"] == "4408" and 29 < durou < 35, (l, abriram, durou)
    assert p.cmd(f"d-enviar {kb} 1 5") == "0" and b.msg()[4] == 5


@cenario
def revogado(t):
    """The cloud closes: at once, with data running, and the page's own way back is shut."""
    n, p, c = t.liga("calado")
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    p.cmd(f"d-encher {k} 1 100000 20")
    t0 = time.monotonic()
    g.rtc(6, tlv(0x64, struct.pack("<H", 4403)))
    assert campos(p.espera("d CLOSE "))["motivo"] == "4403" and time.monotonic() - t0 < 1
    g.espera("estado 1 ", 20)
    g.tent[VIVO] += 1
    g.escreve("oferta 1")
    time.sleep(1.5)
    assert not any(l == "aberta 1" for l in g.tudo[g.tudo.index("aberta 1") + 1:]), "sem concessão nada se abre"
    assert len([l for l in p.tudo if l.startswith("d OPEN")]) == 1


@cenario
def sem_concessao(t):
    """An offer of a channel the cloud never granted, and a program that did not turn it on."""
    n, p, c = t.liga()
    g = t.pagina(c, 3, conceder=False)
    g.tent[VIVO] = 1
    g.escreve("oferta 1")
    time.sleep(2)
    assert "aberta 1" not in g.tudo and not any(l.startswith("d ") for l in p.tudo)
    n2, p2, c2 = t.liga(opcoes="0")
    assert not struct.unpack("<I", c2.hello.get(0x25, bytes(4)))[0] & (1 << 9)
    g2 = t.pagina(c2, 3)
    g2.tent[VIVO] = 1
    g2.escreve("oferta 1")
    time.sleep(1.5)
    assert "aberta 1" not in g2.tudo


@cenario
def leitor(t):
    """A reader gets, and sends only with READER_DATA; the cloud's CAN_SEND 0 holds for anyone, and changes in a renewal."""
    for opcao, passa in (("1", False), ("2", True)):
        n, p, c = t.liga(opcoes=opcao)
        g = t.pagina(c, 3, papel=3)
        g.abre()
        k = canal_de(p)
        assert p.cmd(f"d-enviar {k} 1 50") == "0" and g.msg()[4] == 50
        g.soma("manda 1 1 0 10")
        g.soma("manda 1 1 0 20")
        time.sleep(0.5)
        assert any(l.startswith("d MESSAGE") for l in p.tudo) == passa
    g.manda_ = 0
    g.concede(VIVO)
    time.sleep(0.2)
    antes = len(p.tudo)
    g.soma("manda 1 1 0 30")
    time.sleep(0.4)
    assert not any(l.startswith("d MESSAGE") for l in p.tudo[antes:])


@cenario
def parar(t):
    """devui_stop with channels open: each CLOSE before it returns, the page told; also from inside the channel's callback."""
    n, p, c = t.liga()
    a, b = t.pagina(c, 3), t.pagina(c, 4)
    for g in (a, b):
        g.abre()
        p.espera("d OPEN ")
    assert p.cmd("parar") == "0"
    assert len([l for l in p.tudo if l.startswith("d CLOSE") and "motivo=1001" in l]) == 2, "os dois antes de voltar"
    for g in (a, b):
        assert g.espera("controle 1 4 ").endswith("e903")
    for modo in ("1", "2"):
        n.geracao += 1
        assert p.cmd("iniciar") == "0"
        c = sdk.atual(p, n)
        g = t.pagina(c, 5)
        g.abre()
        p.espera("d OPEN ")
        p.cmd("d-parar " + modo)
        g.soma("manda 1 1 0 3")
        p.espera("rc parar-no-canal 0")
        p.espera("d CLOSE ")
        parou(p)


@cenario
def porta_unica(t):
    """One UDP port for four pages with two connections each, one of them leaving and coming back; and the address announced."""
    porta = sdk.porta_livre()
    n, p, c = t.liga(opcoes=f"1 {porta} 0 192.0.2.77,[2001:db8::7]:4567")
    gs = [t.pagina(c, 3 + i) for i in range(4)]
    ks = []
    for g in gs:
        g.abre()
        ks.append(canal_de(p))
        g.abre(TRANSF)
    for i in range(5):
        g = gs[1]
        g.escreve("derruba 1")
        g.escreve("derruba 2")
        for x, k in ((0, 0), (2, 2), (3, 3)):
            assert p.cmd(f"d-enviar {ks[k]} 1 {1000 + i}") == "0" and gs[x].msg()[4] == 1000 + i
        time.sleep(0.3)
        g.abre()
        assert canal_de(p) == ks[1]
        g.abre(TRANSF)
    assert p.cmd(f"d-enviar {ks[1]} 1 77") == "0" and gs[1].msg()[4] == 77
    for ruim in ("1 0 0 10.0.0.1", "1 99 0 casa.exemplo", "1 99 0 10.0.0.1:", "1 99 0 10.0.0.1,", "1 99 0 [::1", "1 99 0 10.0.0.1:70000"):
        q = t.programa(n, "direto " + ruim, iniciar=False)
        assert q.cmd("iniciar") == E["ARG"], ruim
    q = t.programa(n, "direto 1 0 0 10.0.0.1:5000", iniciar=False)
    assert q.cmd("iniciar") == "0"


@cenario
def entradas_ruins(t):
    """What no page of ours sends: the channel closes or the piece is dropped, and the program goes on."""
    n, p, c = t.liga()
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    for l in ("cru 1 1 1 0 9 aabb", "cru 1 1 1 1 9 aabb", "cru 1 1 99 0 0 ", "cru 1 100 7 0 0 01ffffffff",
              "cru 1 100 7 0 0 01", "cru 1 100 6 0 0 0102", "cru 1 100 0 0 0 01", "cru 1 1 1 2 9 05000000aa", "cru 1 1 1 32 7 aa"):
        g.escreve(l)
    time.sleep(0.3)
    s = g.soma("manda 1 1 0 100")
    assert p.espera("d MESSAGE ").split(" ")[-2] == s
    for f in (b"", b"\xc0", tlv(0xC0, b"\x02"), tlv(0xC0, b"\x03") + tlv(0xC1, g.canal), tlv(0xC0, b"\x63") + tlv(0xC1, g.canal),
              tlv(0xC0, b"\x02") + tlv(0xC1, os.urandom(16)) + tlv(0xC2, b"\x07") + tlv(0xC3, b"\xff\xff"),
              tlv(0xC0, b"\x05") + tlv(0xC1, g.canal) + tlv(0xC2, b"\x01") + tlv(0xC8, b"\x01\x00") + tlv(0xC6, b"\xff\xfe lixo")):
        c.manda(0x2C, f, 0, 3)
    g.tent[VIVO] += 1
    g.rtc(3, tlv(0xC8, struct.pack("<H", 2)), tlv(0xC5, b"v=0\r\nlixo"), kind=VIVO)
    # what the page wrote goes to no log: it may have addresses
    g.tent[VIVO] += 1
    g.rtc(3, tlv(0xC8, struct.pack("<H", 3)), tlv(0xC5, b"v=0\r\nm=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n"
                                                       b"a=fingerprint:sha-256 203.0.113.77\r\n"), kind=VIVO)
    time.sleep(0.5)
    assert any("a oferta não foi aceita" in l for l in p.tudo) and not any("203.0.113.77" in l for l in p.tudo), p.tudo[-9:]
    g.abre()
    assert canal_de(p) == k
    g.escreve("cru 1 1 1 2 50 ffffffff00")
    assert campos(p.espera("d CLOSE "))["motivo"] == "4413"
    g = t.pagina(c, 4)
    g.abre()
    p.espera("d OPEN ")
    g.escreve("cru 1 1 1 2 9 0a")  # a first piece with no room for the size
    assert campos(p.espera("d CLOSE "))["motivo"] == "4413"


@cenario
def hello_perdido(t):
    """The program sends only when it knows its hello arrived: by the answer to its ping, or by the page's own data. Before that, a data
    piece could pass a hello lost on the way, and nobody would take it."""
    n, p, c = t.liga()
    g = t.pagina(c, 3)
    g.escreve("responde 0")
    g.abre()
    time.sleep(0.5)
    assert not any(l.startswith("d OPEN") for l in p.tudo), "abriu sem saber se o hello dele chegou"
    g.soma("manda 1 2 0 50")
    p.espera("d OPEN ")
    p.espera("d MESSAGE ")


@cenario
def fila_cheia_nao_fecha(t):
    """A program with its queues full, as it should be with a video: the page's command still comes, and closes nothing."""
    n, p, c = t.liga(opcoes="1 0 5000000")
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    g.escreve("confirma 0")
    g.espera("ok confirma")
    assert p.cmd(f"d-encher {k} 1 1000000 9") == E["NO_MEM"] and p.cmd(f"d-enviar {k} 2 999000") in ("0", E["NO_MEM"])
    s = g.soma("manda 1 0 0 3000")
    assert p.espera("d MESSAGE ").split(" ")[-2] == s


@cenario
def pela_metade(t):
    """A page that begins large messages and never ends them: closed itself, and another page goes on."""
    n, p, c = t.liga(opcoes="1 0 5000000")
    boa, ma = t.pagina(c, 3), t.pagina(c, 4)
    boa.abre()
    kb = canal_de(p)
    ma.abre()
    km = canal_de(p)
    for i in range(16):
        ma.escreve(f"cru 1 {i} 1 3 9 00004000aa")  # 4 MB told, 1 byte sent: the size told takes nothing
    s = boa.soma("manda 1 1 0 1000000")
    assert p.espera("d MESSAGE ").split(" ")[-2] == s and not any(l.startswith("d CLOSE") for l in p.tudo)
    ma.escreve("intercala 1 16 4000000 640000")
    l = p.espera("d CLOSE ")
    assert canal_de(p, l) == km and campos(l)["motivo"] == "4413"
    s = boa.soma("manda 1 1 0 1000000")
    assert p.espera("d MESSAGE ").split(" ")[-2] == s and p.cmd(f"d-enviar {kb} 1 10") == "0"


@cenario
def motivo_chega(t):
    """devui_direct_close with much on its way: the page hears the reason; and one that asks for that channel again is told the same."""
    n, p, c = t.liga("calado")
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    p.cmd(f"d-encher {k} 1 1000000 4")
    assert p.cmd(f"d-fechar {k} 4907") == "0"
    assert g.espera("controle 1 4 ").endswith(struct.pack("<H", 4907).hex())
    time.sleep(0.3)
    assert g.fechou == 4907
    g.fechou = None
    g.concede(VIVO)
    time.sleep(0.5)
    assert g.fechou == 4907 and len([l for l in p.tudo if l.startswith("d OPEN")]) == 1


@cenario
def um_fluxo_so(t):
    """The page closes one DataChannel alone: the connection is made again, instead of a stream dead for good."""
    n, p, c = t.liga()
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    g.escreve("fecha-fluxo 1 3")
    time.sleep(1.5)
    g.abre()
    l = p.espera("d OPEN ")
    assert canal_de(p, l) == k and campos(l)["de-novo"] == "1"
    assert p.cmd(f"d-enviar {k} 3 10") == "0" and g.msg()[1] == 3


@cenario
def cancela_cedo(t):
    """The cancel of a request goes by another stream and passes the end of it: the request takes no place of the 16."""
    n, p, c = t.liga()
    g = t.pagina(c, 3)
    g.abre()
    canal_de(p)
    g.abre(TRANSF)
    for i in range(1, 25):
        g.escreve(f"cru 2 100 2 0 {i} ")
        time.sleep(0.03)
        g.escreve(f"pedido 2 {i} 32 1")
    g.escreve("pedido 2 99 32 1")
    assert campos(p.espera("d MESSAGE "))["id"] == "99"
    # the cancels of requests answered already keep no place from the ones to come
    for i in range(1000, 1040):
        g.escreve(f"cru 2 100 2 0 {i} ")
    g.escreve("cru 2 100 2 0 100 ")
    time.sleep(0.2)
    g.escreve("pedido 2 100 32 1")
    g.escreve("pedido 2 101 32 1")
    assert campos(p.espera("d MESSAGE "))["id"] == "101"


@cenario
def fecha_so_a_viva(t):
    """A CLOSE with RTC_KIND 1 takes the live connection alone: the channel goes on by its number. Without the kind, the channel ends."""
    n, p, c = t.liga()
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    g.rtc(6, tlv(0x64, struct.pack("<H", 1006)), kind=VIVO)
    g.espera("estado 1 closed")
    g.escreve("derruba 1")
    g.abre()
    l = p.espera("d OPEN ", sem=("d CLOSE",))
    assert canal_de(p, l) == k and campos(l)["de-novo"] == "1", l
    s = g.soma("manda 1 1 0 100")
    assert p.espera("d MESSAGE ").split(" ")[-2] == s
    g.rtc(6, tlv(0x64, struct.pack("<H", 4403)))
    assert campos(p.espera("d CLOSE "))["motivo"] == "4403"


@cenario
def nomes(t):
    """Candidates with a name for the DNS to find, in the offer and after it: none is looked for, and the others serve."""
    n, p, c = t.liga()
    g = t.pagina(c, 3)
    g.abre()
    canal_de(p)
    for nome in ("exemplo.invalid", "a" * 60 + ".local.", "[::1]", "", "x.local"):
        g.rtc(5, tlv(0xC8, struct.pack("<H", 1)), tlv(0xC6, f"candidate:1 1 UDP 1 {nome} 9 typ host".encode()), kind=VIVO)
    s = g.soma("manda 1 1 0 9")
    assert p.espera("d MESSAGE ").split(" ")[-2] == s


@cenario
def sai_sem_parar(t):
    """The program ends with no devui_stop, with channels open and an offer on its way: it ends well, and at once."""
    for i in range(6):
        n, p, c = t.liga()
        g, h = t.pagina(c, 3), t.pagina(c, 4)
        g.abre()
        p.espera("d OPEN ")
        h.tent[VIVO] = 1
        h.escreve("oferta 1")
        time.sleep(0.01 * i)
        t0 = time.monotonic()
        p.fim()
        assert time.monotonic() - t0 < 2.5, f"saiu em {time.monotonic() - t0:.1f} s"


@cenario
def intercaladas(t):
    """Nine messages of 4 MB at once, a piece of each in turn: all of them half way, within the memory of the default, and all arrive."""
    n, p, c = t.liga()
    g = t.pagina(c, 3)
    g.abre()
    canal_de(p)
    g.escreve(f"intercala 1 9 {4 << 20} {4 << 20}")
    vieram = {(campos(l)["fluxo"], l.split(" ")[-3]) for l in (p.espera("d MESSAGE ", 60) for _ in range(9))}
    assert vieram == {(str(i), str(4 << 20)) for i in range(9)}, vieram
    assert not any(l.startswith("d CLOSE") for l in p.tudo)


@cenario
def fecha_um_so(t):
    """What a channel closed for its memory brought counts no more, nor reaches the program: the others go on."""
    n, p, c = t.liga(opcoes="1 0 5000000")
    ma, a, b = t.pagina(c, 3), t.pagina(c, 4), t.pagina(c, 5)
    canais = []
    for g in (ma, a, b):
        g.abre()
        canais.append(canal_de(p))
    p.cmd("d-devagar 3000")
    a.escreve("manda 1 0 0 1")
    p.espera("d MESSAGE ")  # the callback is held from here
    for i in range(8):
        ma.escreve(f"manda 1 {i} 0 1000000")
    time.sleep(1)
    a.escreve("manda 1 1 0 1000000")
    time.sleep(0.5)
    b.escreve("manda 1 1 0 1000000")
    p.cmd("d-devagar 0")
    vieram = [canal_de(p, p.espera("d MESSAGE ")) for _ in range(2)]
    assert sorted(vieram) == sorted(canais[1:]), vieram
    fim = [(canal_de(p, l), campos(l)["motivo"]) for l in p.tudo if l.startswith("d CLOSE")]
    assert fim == [(canais[0], "4413")], fim


@cenario
def reset_e_morre(t):
    """The reset asked in the channel's callback, and the process ending in the next line: the next start ends it."""
    n = t.nuvem()
    d = t.sub("dados")
    p = t.programa(n, "direto 1", "d-parar 2", "morrer 1", pasta=d)
    c = n.conexao()
    p.espera("ev ONLINE")
    g = t.pagina(c, 3)
    g.abre()
    g.escreve("manda 1 0 0 1")
    p.espera("rc parar-no-canal 0")
    p.p.wait(5)
    p = t.programa(n, pasta=d)
    p.espera("ev UNPAIRED")
    sdk.confere_unpair(n.conexao(), 7)


@cenario
def enxurrada(t):
    """A program slow in its callback and a page that does not wait for the confirmations: the memory has its ceiling."""
    n, p, c = t.liga("d-devagar 6000", opcoes="1 0 8000000")
    g = t.pagina(c, 3)
    g.abre()
    p.espera("d OPEN ")
    for i in range(12):
        g.escreve(f"manda 1 {i} 0 1000000")
    p.cmd("d-devagar 0")
    assert campos(p.espera("d CLOSE ", 25))["motivo"] == "4413"
    g = t.pagina(c, 4)
    g.abre()
    g.soma("manda 1 1 0 1000000")
    assert canal_de(p) and p.espera("d MESSAGE ")


def vazao(t):
    """Not a test, asked for by name: 100 messages of 1 MB each way of the live connection."""
    n, p, c = t.liga("calado")
    g = t.pagina(c, 3)
    g.abre()
    k = canal_de(p)
    t0, foram = time.monotonic(), 0
    while foram < 100:
        p.cmd(f"d-encher {k} 1 1000000 {min(4, 100 - foram)}")
        foram += int([l for l in p.tudo if l.startswith("foram ")][-1][6:])
        while len([l for l in g.tudo if l.startswith("msg ")]) < foram - 3:
            time.sleep(0.002)
    while len([l for l in g.tudo if l.startswith("msg ")]) < 100:
        time.sleep(0.002)
    print(f"vazão: {100 / (time.monotonic() - t0):.1f} MB/s", flush=True)


def roda(f):
    t0 = time.monotonic()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
        t = T(d)
        try:
            f(t)
            t.fim()
            return f.__name__, None, time.monotonic() - t0
        except BaseException:  # noqa: BLE001
            e = traceback.format_exc(limit=-3)
            if os.environ.get("SAIDA"):
                k = int(os.environ["SAIDA"])
                e += "\n".join("  P " + l[:180] for p in t.programas for l in p.tudo[-k:]) + "\n" + \
                     "\n".join("  G " + l[:180] for g in t.paginas for l in g.tudo[-k:])
            for p in t.programas + t.paginas:
                p.p.kill()
            return f.__name__, e, time.monotonic() - t0


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    quais = [f for f in [*CENARIOS, vazao] if (f.__name__ in QUAIS if QUAIS else f is not vazao)]
    ruins = 0
    with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("JUNTOS", "6"))) as ex:
        for nome, erro, s in ex.map(roda, quais):
            print(f"{'ok  ' if erro is None else 'FAIL'} {nome} ({s:.1f} s)" + (f"\n{erro}" if erro else ""), flush=True)
            ruins += erro is not None
    return 1 if ruins or not quais else 0


if __name__ == "__main__":
    sys.exit(main())

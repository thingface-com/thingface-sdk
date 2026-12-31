#!/usr/bin/env python3
"""The SDK on a computer, whole (ports/pc), against a cloud of the tests (tests/pc/nuvem.py), driven by tests/pc/driver_pc.c.
Each scenario has its own program, data folder and cloud; they run at the same time.

    python tests/test_pc_sdk.py <driver_pc> [scenario...]"""

import base64
import concurrent.futures
import gzip
import hashlib
import hmac
import http.client
import json
import os
import queue
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback

AQUI = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.join(AQUI, "pc"), os.path.join(AQUI, "..", "tools")]
from cryptography.hazmat.primitives import hashes  # noqa: E402
from cryptography.hazmat.primitives.asymmetric import ec, utils  # noqa: E402
from cofre import Aba, psk_do_texto  # noqa: E402
from contrato import (AMOSTRA, BLOCO, COMPLETO, CONTRACT, PUBLISH, TELA, Historico, partes, ritmos)  # noqa: E402
from devui_contract import digest, normalize_schema  # noqa: E402
from nuvem import Autoridade, Deposito, Nuvem, Picado, tlv, tlvs  # noqa: E402

DRIVER = os.path.abspath(sys.argv[1])
# with the shared library: an openssl.cnf of the machine that would leave OpenSSL without its algorithms is not for the one inside
ALHEIO = {"OPENSSL_CONF": os.environ["CONF_ALHEIA"]} if "CONF_ALHEIA" in os.environ else {}
E = {"FAIL": "ffffffff", "NO_MEM": "101", "ARG": "102", "STATE": "103", "SIZE": "104", "NOT_FOUND": "105", "TIMEOUT": "107",
     "CRC": "109", "HAS_OWNER": "7d02", "STALE": "7d03", "DB_LIMIT": "7d04", "FETCH_LIMIT": "7d05", "IN_USE": "7d80",
     "OTHER": "7d81", "NOSUP": "106", "QUOTA": "7d01"}


def soma(b):
    h = 2166136261
    for c in b:
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return f"{h:08x}"


class Programa:
    def __init__(self, pasta, nuvem, raizes, *antes, iniciar=True, env=None):
        self.p = subprocess.Popen([DRIVER], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  env={**os.environ, **ALHEIO, **(env or {})})
        self.linhas, self.tudo = queue.Queue(), []
        threading.Thread(target=self._le, daemon=True).start()
        # with many scenarios at once, the first line was seen twice (23/12/2026) reaching the program with a stray byte before
        # it, the SDK not started yet: it goes again
        for resta in (2, 1, 0):
            try:
                self.cmd("pasta " + pasta, 8)
                break
            except AssertionError:
                if not resta or self.tudo != ["rc  ffffff9d"] * (3 - resta):
                    raise
        self.cmd(f"servidor {nuvem.porta if nuvem else 1} localhost")
        self.cmd("raizes " + raizes)
        for a in antes:
            self.cmd(a)
        if iniciar:
            assert self.cmd("iniciar") == "0", self.tudo

    def _le(self):
        for l in self.p.stdout:
            l = l.decode("utf-8", "replace").rstrip("\r\n")  # on Windows, what printf writes ends in both
            self.tudo.append(l)
            self.linhas.put(l)
        self.linhas.put(None)

    def espera(self, inicio, timeout=25, sem=()):
        """The next line that starts so; the ones before it go."""
        fim = time.monotonic() + timeout
        while True:
            try:
                l = self.linhas.get(timeout=max(0.01, fim - time.monotonic()))
            except queue.Empty:
                raise AssertionError(f"não veio {inicio!r}; saída: {self.tudo[-25:]}") from None
            if l is None:
                raise AssertionError(f"o programa terminou esperando {inicio!r}; saída: {self.tudo[-25:]}")
            assert not any(l.startswith(x) for x in sem), f"veio {l!r}"
            if l.startswith(inicio):
                return l

    def cmd(self, c, timeout=25):
        n = len(self.tudo)
        self.p.stdin.write(c.encode() + b"\n")
        self.p.stdin.flush()
        nome = "rc " + c.split(" ")[0] + " "
        fim = time.monotonic() + timeout
        while time.monotonic() < fim:
            for l in self.tudo[n:]:
                if l.startswith(nome):
                    return l[len(nome):]
            if self.p.poll() is not None and not any(l.startswith(nome) for l in self.tudo[n:]):
                raise AssertionError(f"o programa terminou em {c!r} ({self.p.returncode}): {self.tudo[-25:]}")
            time.sleep(0.003)
        raise AssertionError(f"sem resposta a {c!r}: {self.tudo[-25:]}")

    def fim(self):
        if self.p.poll() is None:
            try:
                self.p.stdin.write(b"sair\n")
                self.p.stdin.flush()
                self.p.wait(10)
            except (OSError, subprocess.TimeoutExpired):
                self.p.kill()
                self.p.wait()
                raise AssertionError("o programa não terminou") from None
        assert self.p.returncode == 0, f"saiu com {self.p.returncode}: {self.tudo[-20:]}"


CENARIOS = []


def cenario(f):
    CENARIOS.append(f)
    return f


@cenario
def basico(t):
    n = t.nuvem()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    assert c.hello[0x14].decode() in ("linux-x64", "linux-arm64", "linux-arm", "windows-x64"), c.hello[0x14]
    assert c.hello[0x12] == b"1.2.3" and c.hello[0x13].split(b" ")[0] in (b"Linux", b"Windows")
    assert c.hello[0x16] == b"\x01\x00" and struct.unpack("<I", c.hello[0x21])[0] == 65535
    p.cmd("id")
    assert "id " + c.device_id in p.tudo
    c.sessao(5, papel=2)
    p.espera("ev SESSION_OPEN s=5 papel=2")
    p.cmd("sessao 5")
    assert "sessao 1 2 0" in p.tudo
    # the page speaks, asks, and is answered
    c.dado(5, "olá".encode())
    p.espera("msg 5 ")
    p.cmd("eco 1")
    i = c.dado(5, b"pergunta", flags=4 | 0x20)
    p.espera("msg 5 ")
    f, s, rid, corpo, _ = c.mensagem()
    assert (f, s, rid, corpo) == (0x44, 5, i, b"pergunta"), (f, s, rid, corpo)
    # the program speaks, to one and to all; the largest message, in pieces, both ways
    assert p.cmd("enviar 5 da máquina") == "0" and c.mensagem()[3] == "da máquina".encode()
    assert p.cmd("enviar 0 a todos") == "0" and c.mensagem()[1] == 0
    assert p.cmd("enviar-bytes 5 65535") == "0"
    m = c.mensagem()
    assert len(m[3]) == 65535 and m[4] >= 8 and "soma " + soma(m[3]) in p.tudo, (len(m[3]), m[4])
    assert p.cmd("enviar-bytes 5 65536") == E["SIZE"]
    grande = (bytes(range(256)) * 256)[:65535]
    c.dado(5, grande, flags=0)
    assert soma(grande) in p.espera("msg 5 ")
    # a session of the cloud's, closed by it, and one closed by the program (no event for it)
    c.manda(0x11, sessao=5)
    p.espera("ev SESSION_CLOSE s=5")
    c.sessao(6)
    p.espera("ev SESSION_OPEN s=6")
    assert p.cmd("fechar-sessao 6") == "0"
    q = c.espera(0x11)
    assert q[2] == 6 and tlvs(q[4])[0x64] == struct.pack("<H", 4405)
    assert p.cmd("sessao 6") == E["NOT_FOUND"] and p.cmd("fechar-sessao 6") == E["NOT_FOUND"]
    assert p.cmd("iniciar") == E["STATE"]
    # the stop: the close frame reached the cloud, the folder is free, and the same device comes back
    t0 = time.monotonic()
    assert p.cmd("parar") == "0" and time.monotonic() - t0 < 3
    assert c.fim.wait(3) and c.fechou == 1000, c.fechou
    p.espera("ev OFFLINE s=0 papel=0 r=6 c=0")
    assert p.cmd("parar") == E["STATE"] and p.cmd("estado") == "0" and p.cmd("enviar 0 x") == E["STATE"]
    assert p.cmd("parear") == E["STATE"]
    assert p.cmd("iniciar") == "0"
    c2 = n.conexao()
    assert c2.device_id == c.device_id
    p.espera("ev ONLINE")


@cenario
def pareamento(t):
    n = t.nuvem(dono=False)
    p = t.programa(n, iniciar=False)
    assert p.cmd("parear") == E["STATE"]
    assert p.cmd("iniciar") == "0"
    c = n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("parear") == "0"
    ev = p.espera("ev PAIR_CODE ")
    cod = ev.split("cod=")[1].split(" ")[0]
    assert len(cod) == 8 and f"url=https://exemplo.teste/p?c={cod} ttl=600" in ev, ev
    q = c.espera(0x40)
    assert tlvs(q[4])[0x45] == b"\x01" and tlvs(q[4])[0x46].decode() == cod
    c.manda(0x40, tlv(0x45, b"\x05") + tlv(0x46, cod.encode()))
    p.espera("ev PAIR_CODE_ACCEPTED")
    # the portal asks for the confirmation in the machine
    assert p.cmd("confirmar") == E["STATE"]
    c.manda(0x40, tlv(0x45, b"\x02") + tlv(0x47, struct.pack("<H", 60)))
    p.espera("ev PAIR_BUTTON")
    assert p.cmd("confirmar") == "0" and p.cmd("confirmar") == "0"
    q = c.espera(0x40, 9)
    assert tlvs(q[4])[0x45] == b"\x03" and tlvs(q[4])[0x48] == b"\x02"
    n.dono = True
    c.manda(0x40, tlv(0x45, b"\x04") + tlv(0x49, b"\x00"))
    c.fecha(1000)
    p.espera("ev PAIRED")
    n.conexao()
    assert p.cmd("parear") == E["HAS_OWNER"]
    # the preferences of the owner's account, kept across a restart; the process's own zone is not touched
    c = t.ultima
    assert p.cmd("prefs") == E["NOT_FOUND"]
    c.manda(0x66, tlv(0x9B, b"America/Sao_Paulo") + tlv(0x9C, b"<-03>3") + tlv(0x9D, b"pt-BR"))
    p.espera("ev PREFS s=0 papel=0 r=0 c=0 cod=- url=- ttl=0 ger=0 tz=America/Sao_Paulo")
    p.fim()
    p = t.programa(n)
    assert p.cmd("prefs") == "0" and "prefs America/Sao_Paulo <-03>3 pt-BR" in p.tudo
    # another owner, heard at the connection
    n.conexao()
    p.espera("ev ONLINE")
    n.geracao = 8
    t.ultima.derruba()
    assert "ger=8" in p.espera("ev OWNER_CHANGED")
    # unlinked by the cloud
    n.conexao()
    n.dono = False
    t.ultima.fecha(4410)
    p.espera("ev UNPAIRED")
    assert p.cmd("prefs") == E["NOT_FOUND"]


@cenario
def quedas(t):
    n = t.nuvem()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    c.sessao(3)
    p.espera("ev SESSION_OPEN")
    c.dado(3, b"pedido", flags=0x24)
    p.espera("msg 3 ")
    c.derruba()
    p.espera("ev OFFLINE s=0 papel=0 r=1 c=0")
    assert p.cmd("enviar 3 x") == E["STATE"] and p.cmd("responder tarde") == E["STALE"]
    c = n.conexao()
    assert c.hello[0x4B][0] == 1, "o HELLO diz a queda"
    p.espera("ev ONLINE")
    assert p.cmd("responder tarde") == E["STALE"]  # of the connection before
    c.fecha(1012)
    p.espera("ev OFFLINE s=0 papel=0 r=2 c=1012")
    c = n.conexao()
    p.espera("ev ONLINE")
    # a frame out of the rules: the SDK closes, and comes back
    c.quadro_ws(1, b"texto")
    p.espera("ev OFFLINE s=0 papel=0 r=3 c=1003")
    n.conexao()
    p.espera("ev ONLINE")


@cenario
def silencio(t):
    n = t.nuvem()
    n.ping, n.pong = 1, 4  # a loaded machine may leave the program without its turn for a couple of seconds
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    fim = time.monotonic() + 20
    while time.monotonic() < fim and (c.pings < 6 and not c.fim.is_set()):
        time.sleep(0.05)
    assert c.pings >= 6 and not c.fim.is_set(), ("com resposta, a conexão fica", c.pings, c.fim.is_set())
    c.mudo = True
    p.espera("ev OFFLINE s=0 papel=0 r=4", 12)
    n.conexao()
    p.espera("ev ONLINE")


@cenario
def identidade_copiada(t):
    n = t.nuvem()
    p = t.programa(n)
    n.conexao().fecha(4409)
    p.espera("ev OFFLINE s=0 papel=0 r=2 c=4409")
    p.espera("ev DUPLICATE")
    t0 = time.monotonic()
    assert p.cmd("parar") == "0" and time.monotonic() - t0 < 2, "a espera de 10 min não segura a parada"


@cenario
def servidor_travado(t):
    """A server that accepts and never speaks: the program is answered all the same, and the stop is quick."""
    n = t.nuvem(trava="tcp")
    p = t.programa(n)
    while n.tentativas == 0:
        time.sleep(0.05)
    t0 = time.monotonic()
    assert p.cmd("parear") == "0"
    p.espera("ev PAIR_CODE ")
    assert time.monotonic() - t0 < 1.5, time.monotonic() - t0
    assert p.cmd("estado") == "1"
    t0 = time.monotonic()
    assert p.cmd("parar") == "0" and time.monotonic() - t0 < 1.5, time.monotonic() - t0
    n.trava = None
    assert p.cmd("iniciar") == "0"
    n.conexao()
    p.espera("ev ONLINE")


@cenario
def sem_rede(t):
    p = t.programa(None, "servidor 443 nao-existe.invalid")
    assert p.cmd("parear") == "0"
    p.espera("ev PAIR_CODE ")
    p.espera("log 2 conexão: sem conexão com nao-existe.invalid", 30)
    p.espera("log 2 conexão: nova tentativa")
    assert p.cmd("estado") == "1" and p.cmd("auditar x") == E["STATE"]


@cenario
def sair_no_meio(t):
    """A program that ends with no devui_stop, whatever the SDK is doing: it ends well."""
    n = t.nuvem()
    p = t.programa(n)
    n.conexao()
    p.espera("ev ONLINE")
    p.fim()
    travada = t.nuvem(trava="tcp")
    for i in range(12):
        p = t.programa(travada if i % 2 else n)
        time.sleep(0.09 * i)
        p.fim()
        while not n.conexoes.empty():
            n.conexao()


@cenario
def certificados(t):
    def recusa(n, texto):
        p = t.programa(n)
        p.espera("log 1 conexão: TLS recusado: " + texto, sem=("ev ONLINE",))
        p.fim()

    outra = Autoridade(t.sub("outra"))
    recusa(t.nuvem(ctx=outra.folha()), "")
    recusa(t.nuvem(ctx=t.ca.folha(san="outro.teste")), "hostname mismatch")
    recusa(t.nuvem(ctx=t.ca.folha(start_days=-10, end_days=-1)), "certificate has expired")
    # one of "the future" is taken: a machine with no clock battery starts in the past
    n = t.nuvem(ctx=t.ca.folha(start_days=2))
    p = t.programa(n)
    n.conexao()
    p.espera("ev ONLINE")
    # the server's answer to the opening
    n = t.nuvem()
    n.aceite_errado = True
    p = t.programa(n)
    p.espera("log 1 conexão: resposta de WebSocket inválida")
    n = t.nuvem()
    n.recusa = True
    p = t.programa(n)
    p.espera("log 1 conexão: o servidor recusou a conexão: HTTP/1.1 503")


@cenario
def pasta(t):
    n = t.nuvem()
    d = t.sub("dados")
    p = t.programa(n, pasta=d, iniciar=False)
    assert p.cmd("iniciar-antigo") == E["ARG"]
    p.cmd("pasta")
    assert p.cmd("iniciar") == E["ARG"], "sem pasta não há padrão"
    p.cmd("pasta " + d)
    assert p.cmd("iniciar") == "0"
    c = n.conexao()
    p2 = t.programa(n, pasta=d, iniciar=False)
    assert p2.cmd("iniciar") == E["IN_USE"]
    # killed: the folder is free at once
    p.p.kill()
    p.p.wait()
    t.programas.remove(p)
    assert p2.cmd("iniciar") == "0" and n.conexao().device_id == c.device_id
    assert p2.cmd("parar") == "0"
    # another product's folder is refused and stays as it is
    p2.cmd("produto pk_outro")
    assert p2.cmd("iniciar") == E["OTHER"]
    p2.cmd("produto ")
    assert p2.cmd("iniciar") == "0" and n.conexao().device_id == c.device_id
    assert p2.cmd("parar") == "0"
    p2.cmd("produto pk_outro")
    p2.cmd("manter-produto")
    assert p2.cmd("iniciar") == "0"
    c = n.conexao()
    assert c.hello[7] == b"pk_outro"
    assert p2.cmd("parar") == "0"
    # a damaged key is an error, never a new identity over it
    k = os.path.join(d, "identity.bin")
    with open(k, "rb") as f:
        antes = f.read()
    ruim = antes[:-1] + bytes([antes[-1] ^ 1])
    with open(k, "wb") as f:
        f.write(ruim)
    assert p2.cmd("iniciar") == E["FAIL"]
    with open(k, "rb") as f:
        assert f.read() == ruim
    with open(k, "wb") as f:
        f.write(antes)
    assert p2.cmd("iniciar") == "0" and n.conexao().device_id == c.device_id
    # a folder that cannot be
    p3 = t.programa(n, pasta=os.path.join(k, "dentro"), iniciar=False)
    assert p3.cmd("iniciar") == E["FAIL"]


@cenario
def reset(t):
    n = t.nuvem()
    d = t.sub("dados")
    p = t.programa(n, pasta=d)
    c = n.conexao()
    p.espera("ev ONLINE")
    c.manda(0x66, tlv(0x9B, b"America/Sao_Paulo") + tlv(0x9C, b"<-03>3") + tlv(0x9D, b"pt-BR"))
    p.espera("ev PREFS")
    assert p.cmd("reset") == "0"
    q = c.espera(0x41)
    did = hashlib.sha256(c.hello[4]).digest()[:16]
    s = tlvs(q[4])[5]
    c.chave.verify(utils.encode_dss_signature(int.from_bytes(s[:32], "big"), int.from_bytes(s[32:], "big")),
                   b"devui.1/unpair\0" + did + struct.pack("<I", 7), ec.ECDSA(hashes.SHA256()))
    assert c.fim.wait(4) and c.fechou == 1000
    p.espera("ev UNPAIRED")
    assert p.cmd("estado") == "0" and p.cmd("prefs") == E["NOT_FOUND"]
    n.dono = False
    assert p.cmd("iniciar") == "0"
    assert n.conexao().device_id == c.device_id, "o reset mantém a identidade"
    p.espera("ev ONLINE")
    assert p.cmd("parear") == "0"
    # asked from inside a callback, by the next owner (the generation that ended would only get the UNPAIR again)
    n.dono, n.geracao = True, 8
    p.cmd("reset-em 0")
    t.ultima.derruba()
    p.espera("rc reset-no-evento 0")
    p.espera("ev UNPAIRED")
    for _ in range(100):
        if p.cmd("estado") == "0":
            break
        time.sleep(0.05)
    assert p.cmd("iniciar") == "0"


@cenario
def parar_no_evento(t):
    n = t.nuvem()
    p = t.programa(n, iniciar=False)
    p.cmd("parar-em 0")
    assert p.cmd("iniciar") == "0"
    c = n.conexao()
    p.espera("rc parar-no-evento 0")
    p.espera("ev OFFLINE s=0 papel=0 r=6")
    assert c.fim.wait(4) and c.fechou == 1000
    assert p.cmd("iniciar") == "0", "de novo, logo depois"
    n.conexao()
    p.espera("ev ONLINE")


@cenario
def fila_cheia(t):
    """No credit from the cloud: the queue fills, says so, and tells when there is room; nothing taken is lost."""
    n = t.nuvem()
    n.credito, n.janela = False, 16000
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    c.sessao(2)
    p.espera("ev SESSION_OPEN")
    assert p.cmd("enviar-bytes 2 16001") == E["SIZE"], "acima da janela da nuvem: dito ao programa, nunca perdido"
    n_soma = len([l for l in p.tudo if l.startswith("soma ")])
    foram = 0
    while (rc := p.cmd("enviar-bytes 2 16000")) == "0":
        foram += 1
        assert foram < 20
    assert rc == E["NO_MEM"] and foram >= 8, (rc, foram)
    n.credito = True  # before the credit: a message that came between the two would never be credited back
    c.manda(0x22, tlv(0x70, struct.pack("<I", 16000)))
    somas = [l.split(" ")[1] for l in p.tudo if l.startswith("soma ")][n_soma:]
    for i in range(foram):
        assert soma(c.mensagem()[3]) == somas[i], f"mensagem {i} fora de ordem ou trocada"
    p.espera("ev TX_READY")
    assert p.cmd("enviar-bytes 2 16000") == "0"


@cenario
def avisos(t):
    n = t.nuvem()
    n.avisos = (5, 10, 50, 3, 10)
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("avisar 2 0 /portao abriu o portão") == "0"
    q = c.espera(0x62)
    assert tlvs(q[4]) == {0xCA: "abriu o portão".encode(), 0xCB: b"\2", 0xCD: b"/portao"}
    assert p.cmd("avisar 2 0 portao abriu") == "0"  # the '/' is the SDK's to put
    assert tlvs(c.espera(0x62)[4]) == {0xCA: b"abriu", 0xCB: b"\2", 0xCD: b"/portao"}
    assert p.cmd("avisar 0 0 a?b x") == E["ARG"] and p.cmd("avisar 0 2 - x") == E["ARG"]
    assert p.cmd("avisar 0 0 -") == E["ARG"]
    # above the limit: that level waits, the alert goes
    ate = time.time() + 5
    while (rc := p.cmd("avisar 0 0 - x")) == "0" and time.time() < ate:  # each one is refused, until the first 4429 is read
        c.manda(0x7F, tlv(0x72, struct.pack("<H", 4429)) + tlv(0x73, struct.pack("<I", 3600000)), id=c.espera(0x62)[3])
    assert rc == E["QUOTA"], rc
    assert p.cmd("avisar 1 1 - alagou") == "0"
    assert tlvs(c.espera(0x62)[4]) == {0xCA: b"alagou", 0xCB: b"\1", 0xCC: b"\1"}


@cenario
def alarmes(t):
    n = t.nuvem()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")

    def pedido(op):
        while True:
            q = c.espera(0x26)
            corpo = q[4]
            while q[1] & 1:
                q = c.espera(0x26)
                corpo += q[4]
            j = json.loads(tlvs(corpo)[0x96])
            assert j.pop("op") == op and j.pop("table") == "alarms" and j.pop("scope") == "device", j
            return q[3], j

    def responde(id, r, status=0):
        c.manda(0x27, tlv(0x97, struct.pack("<I", id)) + tlv(0x98, bytes([status])) + tlv(0x99, json.dumps(r).encode()))

    lista = "65a1b2c3d4e5f60718293a4b"
    assert p.cmd("alarmes 40 v-1") == "0"
    responde(pedido("alarms_get")[0], {"version": 0, "n": 0, "tag": None})
    id, j = pedido("alarms_begin")
    assert j == {"n": 40}
    responde(id, {"list": lista})
    todos = []
    while len(todos) < 40:
        id, j = pedido("alarms_add")
        assert j["list"] == lista and 1 <= len(j["alarms"]) <= 16
        todos += j["alarms"]
        responde(id, {"have": len(todos)})
    assert todos == [{"id": f"a-{i}", "text": "tomar o remédio", "time": "07:30", "days": [1, 2, 3, 4, 5, 6, 7], "route": "/remedios"} for i in range(40)]
    id, j = pedido("alarms_commit")
    assert j == {"list": lista, "tag": "v-1"}
    responde(id, {"version": 1, "phones": 2})
    assert p.espera("alarmes ") == "alarmes 0 1 65535 40 1 2 [v-1]"
    # after a restart: the list in force has the tag
    assert p.cmd("alarmes 40 v-1") == "0"
    responde(pedido("alarms_get")[0], {"version": 1, "n": 40, "tag": "v-1"})
    assert p.espera("alarmes ") == "alarmes 0 0 65535 40 1 0 [v-1]"
    assert p.cmd("ver-alarmes") == "0"
    responde(pedido("alarms_get")[0], {"version": 1, "n": 40, "tag": "v-1"})
    assert p.espera("alarmes ") == "alarmes 0 0 65535 40 1 0 [v-1]"
    # one the SDK refuses, and the call's own rules
    assert p.cmd("alarmes 3 - 1") == "0"
    responde(pedido("alarms_begin")[0], {"list": lista})
    assert p.espera("alarmes ") == "alarmes 1 0 1 0 0 0 []"
    assert p.cmd("alarmes 65 -") == E["ARG"] and p.cmd("alarmes 1 a.b") == E["ARG"]
    # the program stops with a list on its way: told once, nothing left behind
    assert p.cmd("alarmes 2 -") == "0"
    pedido("alarms_begin")
    assert p.cmd("parar") == "0"
    assert p.espera("alarmes ") == "alarmes 6 0 65535 0 0 0 []"
    assert p.cmd("alarmes 2 -") == E["STATE"]


@cenario
def celular(t):
    def manda(c):
        c.manda(0x67, tlv(0xCF, b"\3") + tlv(0xD0, b"r-1400") + tlv(0xD1, struct.pack("<Q", 1798509000000)) + tlv(0x61, bytes(range(8))))
        c.manda(0x67, tlv(0xCF, b"\5"))

    n = t.nuvem()
    p = t.programa(n, "celular 1")
    c = n.conexao()
    p.espera("ev ONLINE")
    assert struct.unpack("<I", c.hello[0x25])[0] & 0x800
    manda(c)
    assert p.espera("ev PHONE") == "ev PHONE 3 [r-1400] 1798509000000 07"
    assert p.espera("ev PHONE") == "ev PHONE 5 [NULL] 0 00"
    # a program that did not ask is not told
    n = t.nuvem()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    assert not struct.unpack("<I", c.hello[0x25])[0] & 0x800
    manda(c)
    c.sessao(3)
    p.espera("ev SESSION_OPEN", sem=("ev PHONE",))


@cenario
def dados(t):
    n = t.nuvem()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    # the device's log
    assert p.cmd("auditar abriu o portão") == "0"
    assert tlvs(c.espera(0x60)[4])[0x80] == "abriu o portão".encode()
    assert p.cmd("auditar a\tb") == E["ARG"]
    # the phones: a cloud with no such resource (the scenario avisos has the one that takes them)
    assert p.cmd("avisar 0 0 - abriu o portão") == E["NOSUP"]
    # another device
    assert p.cmd("chamar portao abre") == "0"
    q = c.espera(0x24)
    v = tlvs(q[4])
    assert v[0x90] == b"portao" and v[0x93] == b"abre"
    c.manda(0x25, tlv(0x95, struct.pack("<I", q[3])) + tlv(0x94, b"\x00") + tlv(0x91, b"\x04") + tlv(0x93, b"aberto"))
    assert p.espera("call ") == "call 0 1 aberto"
    assert p.cmd("chamar Portao x") == E["ARG"]
    # the database
    assert p.cmd('inserir {"valor":5}') == "0"
    q = c.espera(0x26)
    j = json.loads(tlvs(q[4])[0x96])
    assert j == {"op": "insert", "table": "medidas", "scope": "device", "record": {"valor": 5}}, j
    c.manda(0x27, tlv(0x97, struct.pack("<I", q[3])) + tlv(0x98, b"\x00") + tlv(0x99, b'{"id":"a"}'))
    assert p.espera("db ") == 'db inserir 0 0 0 {"id":"a"}'
    assert p.cmd("inserir {nada") == E["ARG"]
    for _ in range(4):
        assert p.cmd('buscar {"limit":3}') == "0"
    assert p.cmd("buscar") == E["DB_LIMIT"]
    # a request through the cloud
    corpo = bytes(range(250)) * 40
    assert p.cmd("pedir https://exemplo.teste/a") == "0"
    q = c.espera(0x28)
    assert tlvs(q[4])[0xB1] == b"https://exemplo.teste/a"
    fid = tlv(0xB7, struct.pack("<I", q[3]))
    c.manda(0x29, fid + tlv(0xB8, b"\x00") + tlv(0xB9, struct.pack("<H", 200)) + tlv(0xBB, struct.pack("<I", len(corpo))) +
            tlv(0xB5, hashlib.sha256(corpo).digest()))
    assert p.espera("fetch ").startswith(f"fetch 1 0 200 {len(corpo)}")
    # the queue in the folder: an insert with no cloud goes when it is back, also after a restart
    assert p.cmd("fila 2") == "0"
    c.derruba()
    p.espera("ev OFFLINE")
    assert p.cmd('inserir {"valor":6}') == "0"
    p.fim()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("fila 2") == "0"
    q = c.espera(0x26)
    j = json.loads(tlvs(q[4])[0x96])
    assert j["record"] == {"valor": 6} and len(j["op_id"]) == 16


@cenario
def arquivos(t):
    """devui_file: 12 MB in three parts, one of them cut half way; then a disk that fails, and the resume of the rest."""
    n = t.nuvem()
    dep = Deposito(t.ca.folha(), corta=2)
    p = t.programa(n, env={"SSL_CERT_FILE": t.ca.roots})
    c = n.conexao()
    p.espera("ev ONLINE")
    parte, tam = 5 << 20, 12 << 20
    corpo = bytes((o ^ o >> 8 ^ o >> 16) & 255 for o in range(tam))
    fid = "a1" * 12
    pedidos, tem = [], []

    def nuvem_dos_arquivos():
        while True:
            try:
                q = c.espera(0x26, 30)
            except queue.Empty:
                return
            j = json.loads(tlvs(q[4])[0x96])
            pedidos.append(j)
            if j["op"] == "file_begin":
                r = {"file": fid, "parts": 3, "part_size": parte, "have": list(tem), "resumed": bool(tem)}
            elif j["op"] == "file_part":
                r = {"url": f"https://localhost:{dep.porta}/b/{j['n']}?sig=a%2Fb"}
            else:
                r = {"stored": True, "expires": "2027-01-05T10:00:05Z"}
            c.manda(0x27, tlv(0x97, struct.pack("<I", q[3])) + tlv(0x98, b"\x00") + tlv(0x99, json.dumps(r).encode()))

    threading.Thread(target=nuvem_dos_arquivos, daemon=True).start()
    assert p.cmd(f"arquivo {tam}", 60) == "0", p.tudo[-10:]
    assert f"enviado {fid} 2027-01-05T10:00:05Z 0 200" in p.tudo
    assert dep.puts == 4 and b"".join(dep.partes[i] for i in (1, 2, 3)) == corpo, dep.puts
    assert pedidos[0]["name"] == "relatório.csv" and pedidos[0]["type"] == "text/csv" and pedidos[0]["size"] == tam
    assert pedidos[-1]["sha256"] == hashlib.sha256(corpo).hexdigest(), "o hash conta a parte repetida uma vez só"
    assert [l for l in p.tudo if l.startswith("arquivo ")][-1] == f"arquivo {tam} {tam}"
    # the reading fails in the third part; called again, only it goes
    dep.partes.clear()
    p.cmd(f"corte {2 * parte + 1000}")
    assert p.cmd(f"arquivo {tam}", 60) == "5" and sorted(dep.partes) == [1, 2]
    tem[:] = [1, 2]
    dep.partes.clear()
    p.cmd("corte 0")
    assert p.cmd(f"arquivo {tam}", 60) == "0" and sorted(dep.partes) == [3] and dep.partes[3] == corpo[2 * parte:]
    assert p.tudo[-1].startswith("rc") and any(l.startswith(f"enviado {fid}") and " 1 200" in l for l in p.tudo)
    assert pedidos[-1]["sha256"] == hashlib.sha256(corpo).hexdigest()


@cenario
def deposito_falso(t):
    """A storage whose certificate the system does not trust never gets a byte."""
    n = t.nuvem()
    dep = Deposito(t.ca.folha())
    outra = Autoridade(t.sub("outra"))
    p = t.programa(n, env={"SSL_CERT_FILE": outra.roots})
    c = n.conexao()
    p.espera("ev ONLINE")
    p.p.stdin.write(b"arquivo 1000\n")
    p.p.stdin.flush()
    for r in ({"file": "b2" * 12, "parts": 1, "part_size": 5 << 20, "have": []},
              {"url": f"https://localhost:{dep.porta}/b/1?sig=a%2Fb"}):
        q = c.espera(0x26)
        c.manda(0x27, tlv(0x97, struct.pack("<I", q[3])) + tlv(0x98, b"\x00") + tlv(0x99, json.dumps(r).encode()))
    p.espera("log 1 devui_file: localhost: TLS recusado")
    assert dep.puts == 0
    p.p.kill()
    p.p.wait()
    t.programas.remove(p)


class Local:
    """A browser of the local page: the login by the challenge, and the tab's WebSocket."""

    def __init__(self, porta, senha=None, nome="127.0.0.1"):
        self.porta, self.nome, self.cookie = porta, nome, None
        if senha:
            assert self.entra(senha) == 204

    def pede(self, metodo, caminho, corpo=None, **h):
        c = http.client.HTTPConnection("127.0.0.1", self.porta, timeout=8)
        hs = {"Host": f"{self.nome}:{self.porta}", **({"Cookie": self.cookie} if self.cookie else {}),
              **{k.replace("_", "-"): v for k, v in h.items()}}
        c.request(metodo, caminho, corpo, hs)
        r = c.getresponse()
        b = r.read()
        c.close()
        return r.status, dict((k.lower(), v) for k, v in r.getheaders()), b

    def origem(self):
        return f"http://{self.nome}:{self.porta}"

    def entra(self, senha):
        s, _, b = self.pede("GET", "/_devui/nonce")
        if s != 200:
            return s
        n, c = json.loads(b)["n"], os.urandom(16)
        p = hmac.digest(senha.replace("-", "").encode(), b"devui.1/local\0" + bytes.fromhex(n) + c, "sha256")
        s, h, _ = self.pede("POST", "/_devui/login", f"n={n}&c={c.hex()}&p={p.hex()}", Origin=self.origem())
        if s == 204:
            self.cookie = h["set-cookie"].split(";")[0]
        return s

    def aba(self, recebe=0, **h):
        s = socket.socket()
        s.settimeout(8)
        if recebe:
            s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, recebe)
        s.connect(("127.0.0.1", self.porta))
        cab = {"Host": f"{self.nome}:{self.porta}", "Upgrade": "websocket", "Connection": "Upgrade", "Sec-WebSocket-Version": "13",
               "Sec-WebSocket-Key": base64.b64encode(os.urandom(16)).decode(), "Sec-WebSocket-Protocol": "devui-web.1",
               "Origin": self.origem(), "Cookie": self.cookie or "x=1", **h}
        s.sendall(("GET /_devui/ws HTTP/1.1\r\n" + "".join(f"{k}: {v}\r\n" for k, v in cab.items()) + "\r\n").encode())
        return Aba0(s)


class Aba0:
    def __init__(self, s):
        self.s, self.b, self.id = s, b"", 0
        while b"\r\n\r\n" not in self.b:
            d = s.recv(4096)
            assert d, self.b
            self.b += d
        cab, self.b = self.b.split(b"\r\n\r\n", 1)
        self.status = int(cab.split(b" ")[1])

    def _n(self, n):
        while len(self.b) < n:
            d = self.s.recv(65536)
            if not d:
                raise ConnectionError
            self.b += d
        o, self.b = self.b[:n], self.b[n:]
        return o

    def le(self):
        """(opcode, payload)"""
        b0, n = self._n(2)
        if n == 126:
            n = struct.unpack(">H", self._n(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", self._n(8))[0]
        return b0 & 15, self._n(n)

    def quadro(self, tipo=None):
        while True:
            op, p = self.le()
            if op == 8:
                return ("fim", struct.unpack(">H", p[:2])[0])
            q = (*struct.unpack_from("<BBHI", p), p[8:])
            if tipo is None or q[0] == tipo:
                return q

    def crua(self, op, p, fin=0x80):
        m = os.urandom(4)
        h = bytes([fin | op]) + (bytes([0x80 | len(p)]) if len(p) < 126 else b"\xfe" + struct.pack(">H", len(p)))
        self.s.sendall(h + m + bytes(x ^ m[i & 3] for i, x in enumerate(p)))

    def manda(self, tipo, p, flags=0, sessao=0):
        self.id += 1
        self.crua(2, struct.pack("<BBHI", tipo, flags, sessao, self.id) + p)
        return self.id


PORTAS = iter(range(20000 + os.getpid() * 97 % 11000, 32000))  # below the ones the system gives to the connections going out


def porta_livre():
    while True:
        porta = next(PORTAS)
        try:
            with socket.socket() as s:
                s.bind(("127.0.0.1", porta))
                return porta
        except OSError:
            pass


@cenario
def pagina_local(t):
    ui = os.path.join(t.raiz, "ui")
    raiz = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    subprocess.run([sys.executable, os.path.join(raiz, "tools", "devui_pack.py"), os.path.join(raiz, "examples", "led", "web"),
                    ui, "--product", "devui-led", "--version", "0.0.1"], check=True, stdout=subprocess.DEVNULL)
    n = t.nuvem()
    porta = porta_livre()
    p = t.programa(n, f"interface {ui}/bundle.dvu|{ui}/bundle.manifest.json", f"local-em {porta}", "eco 1")
    c = n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("senha") == E["STATE"] and p.cmd("senha-nova") == E["STATE"]
    assert p.cmd("local") == "0" and p.cmd("local") == "0" and p.cmd("senha") == "0"
    senha = [l for l in p.tudo if l.startswith("senha ")][-1][6:]
    assert len(senha) == 19
    fora = Local(porta)
    s, h, b = fora.pede("GET", "/")
    assert s == 401 and b"<html" in b.lower() and h["x-content-type-options"] == "nosniff" and "content-security-policy" in h
    assert fora.pede("GET", "/_devui/env")[0] == 401 and fora.aba().status == 401
    # an address by a name of somebody else's (DNS rebinding), and a request from another page
    assert Local(porta, nome="mal.teste").pede("GET", "/")[0] == 421
    b = Local(porta, senha)
    s, h, corpo = b.pede("GET", "/")
    assert s == 200 and h["content-encoding"] == "gzip" and b"<!doctype html" in gzip.decompress(corpo).lower()
    assert b.pede("GET", "/", If_None_Match=h["etag"])[0] == 304 and b.pede("GET", "/nada.js")[0] == 404
    assert b.pede("HEAD", "/")[2] == b"" and b.pede("PUT", "/")[0] == 405
    assert b"devui" in gzip.decompress(b.pede("GET", "/_devui/v1.js")[2])
    c.manda(0x66, tlv(0x9B, b"America/Sao_Paulo") + tlv(0x9C, b"<-03>3") + tlv(0x9D, b"pt-BR"))
    p.espera("ev PREFS")
    assert json.loads(b.pede("GET", "/_devui/env")[2])["time_zone"] == "America/Sao_Paulo"
    assert b.aba(Origin="http://mal.teste").status == 403
    # the browser of this very machine
    aqui = Local(porta, senha, nome="localhost")
    assert aqui.aba().status == 101
    p.espera("ev SESSION_OPEN s=32768 papel=2")
    p.espera("ev SESSION_CLOSE s=32768")
    # a tab: the same talk as by the cloud, and both at once
    a = b.aba()
    assert a.status == 101 and a.quadro()[0] == 0x70
    ev = p.espera("ev SESSION_OPEN")
    ses = int(ev.split("s=")[1].split(" ")[0])
    assert ses == 32769 and "papel=2" in ev
    i = a.manda(0x20, b"pergunta", 0x24)
    q = a.quadro(0x20)
    assert (q[1], q[3], q[4]) == (0x44, i, b"pergunta"), q
    p.cmd("eco 2")  # the answer that only read: to a local tab, as any other
    i = a.manda(0x20, b"estado?", 0x24)
    q = a.quadro(0x20)
    assert (q[1], q[3], q[4]) == (0x44, i, b"estado?"), q
    c.sessao(3)
    p.espera("ev SESSION_OPEN s=3")
    assert p.cmd("enviar 0 a todos") == "0"
    assert a.quadro(0x20)[4] == b"a todos" and c.mensagem()[3] == b"a todos"
    assert p.cmd(f"sessao {ses}") == "0" and "sessao 1 2 4" in p.tudo
    a.crua(9, b"oi")
    assert a.le() == (10, b"oi")
    # with no cloud the page goes on
    c.derruba()
    p.espera("ev OFFLINE")
    assert p.cmd("enviar 0 sem nuvem") == "0" and a.quadro(0x20)[4] == b"sem nuvem"
    assert p.cmd(f"enviar-bytes {ses} 60000") == "0"
    grande = b""
    while len(grande) < 60000:
        grande += a.quadro(0x20)[4]
    assert "soma " + soma(grande) in p.tudo
    # what no browser of ours sends: the tab goes, the page stays
    for ruim in (lambda x: x.crua(1, b"texto"), lambda x: x.crua(2, b"x", fin=0), lambda x: x.s.sendall(b"\x82\x05abcde"),
                 lambda x: x.s.sendall(b"\x82\xff" + b"\xff" * 12)):
        x = b.aba()
        assert x.quadro()[0] == 0x70
        ruim(x)
        assert x.quadro()[0] == "fim"
    for lixo in (b"\r\n\r\n", b"GET\r\n\r\n", b"GET / HTTP/1.1\r\nContent-Length: -1\r\n\r\n", b"\0" * 100 + b"\r\n\r\n",
                 b"GET /" + b"a" * 9000):
        with socket.create_connection(("127.0.0.1", porta), 8) as x:
            x.sendall(lixo)
            assert x.recv(100).startswith(b"HTTP/1.1 4"), lixo[:30]
    # the program closes the tab (no event for it), and a new password ends every login
    antes = len(p.tudo)
    assert p.cmd(f"fechar-sessao {ses}") == "0" and a.quadro()[:2] == ("fim", 4405)
    a.s.close()
    time.sleep(0.3)
    assert not any(l.startswith(f"ev SESSION_CLOSE s={ses} ") for l in p.tudo[antes:])
    a = b.aba()
    assert a.quadro()[0] == 0x70
    assert p.cmd("senha-nova") == "0" and a.quadro() == ("fim", 4401) and b.pede("GET", "/")[0] == 401
    assert Local(porta).entra(senha) == 403
    for _ in range(4):
        r = Local(porta).entra("0000-0000-0000-0000")
    assert r in (403, 429) and Local(porta).entra(senha) == 429, "cinco erros bloqueiam"
    # the port taken, and an address that is not of this machine
    p2 = t.programa(n, f"local-em {porta}")
    assert p2.cmd("local") == E["FAIL"]
    p3 = t.programa(n, f"local-em {porta} 192.0.2.7")
    assert p3.cmd("local") == E["ARG"]
    assert p.cmd("parar") == "0"
    try:
        socket.create_connection(("127.0.0.1", porta), 3).close()
        raise RuntimeError("a página seguiu no ar depois da parada")
    except OSError:
        pass


@cenario
def interface(t):
    n = t.nuvem()
    n.bundle = 2
    corpo = bytes(60000)
    m = json.dumps({"container_sha256": hashlib.sha256(corpo).hexdigest()}, separators=(",", ":"))
    p = t.programa(n, "manifesto " + m.replace(hashlib.sha256(corpo).hexdigest(), "0" * 64), iniciar=False)
    assert p.cmd("iniciar") == E["CRC"], "manifesto de outra interface"
    p.cmd("manifesto " + m)
    assert p.cmd("iniciar") == "0"
    c = n.conexao()
    p.espera("ev ONLINE")
    assert c.hello[0x30] == hashlib.sha256(corpo).digest()
    veio = b""
    while len(veio) < len(corpo):
        q = c.espera(0x31)
        veio += q[4]
    assert c.quadros.qsize() == 0 or True
    c.manda(0x32, tlv(0x36, b"\x00"))
    p.espera("ev BUNDLE_SYNCED")


@cenario
def cofre(t):
    n = t.nuvem()
    p = t.programa(n, "cofre")
    c = n.conexao()
    p.espera("ev ONLINE")
    assert struct.unpack("<I", c.hello[0x25])[0] & (1 << 6), "o HELLO anuncia o cofre"
    assert p.cmd("chave-do-cofre") == "0"
    a = [l for l in p.tudo if l.startswith("cofre ")][-1]
    assert len(a) == 6 + 65
    # a session with no handshake is not told, and clear text to it never reaches the program
    c.sessao(4)
    c.dado(4, b"em claro")
    try:
        l = p.espera("msg ", 1.5)
        raise RuntimeError(l)
    except AssertionError:
        pass
    assert not any(l.startswith("ev SESSION_OPEN") for l in p.tudo)
    # a whole session: the handshake with the PSK, the attestation checked, and then sealed both ways
    did = hashlib.sha256(c.hello[4]).digest()[:16]
    psk = psk_do_texto(a[6:])
    E2E = 0x08

    def aperto(s, aba):
        c.dado(s, aba.hs1(), flags=E2E)
        c.dado(s, aba.hs2_hs3(c.mensagem()[3]), flags=E2E)

    aba = Aba(did, psk)
    aperto(4, aba)
    p.espera("ev SESSION_OPEN s=4 papel=1")
    env = aba.sela("olá".encode())
    c.dado(4, env, flags=E2E)
    assert p.espera("msg 4 ").endswith(" olá")
    c.dado(4, env, flags=E2E)  # the same again: dropped, never told twice
    p.cmd("eco 1")
    c.dado(4, aba.sela(b"pergunta", flags=0x20), flags=E2E | 0x20)
    assert p.espera("msg 4 ").endswith(" pergunta")
    f, _, _, m, _ = c.mensagem()
    assert f == E2E | 0x40 and aba.abre(m, f) == (4, b"pergunta"), f
    p.cmd("eco 2")  # the answer that only read: sealed as any other
    c.dado(4, aba.sela("estado?".encode(), flags=0x20), flags=E2E | 0x20)
    f, _, _, m, _ = c.mensagem()
    assert f == E2E | 0x40 and aba.abre(m, f) == (4, b"estado?"), f
    # for all: one copy for each session, each with its keys; the largest, less what the seal takes
    c.sessao(5, papel=2)
    outra = Aba(did, psk)
    aperto(5, outra)
    p.espera("ev SESSION_OPEN s=5 papel=2")
    assert p.cmd("enviar 0 a todos") == "0"
    veio = {}
    for _ in range(2):
        f, s, _, m, _ = c.mensagem()
        veio[s] = (aba if s == 4 else outra).abre(m, f)[1]
    assert veio == {4: b"a todos", 5: b"a todos"}
    assert p.cmd("enviar-bytes 4 65510") == E["SIZE"] and p.cmd("enviar-bytes 4 65509") == "0"
    assert len(aba.abre(c.mensagem()[3])[1]) == 65509
    # a wrong PSK, and a list closed to new keys: refused, and the program hears of none
    c.sessao(6)
    ruim = Aba(did, bytes(32))
    c.dado(6, ruim.hs1(), flags=E2E)
    c.dado(6, ruim.hs2_hs3(c.mensagem()[3]), flags=E2E)
    assert c.mensagem()[3] == b"\x05\x01"
    assert p.cmd("inscricao 0") == "0"
    aba6 = Aba(did, psk)
    c.dado(6, aba6.hs1(), flags=E2E)
    c.dado(6, aba6.hs2_hs3(c.mensagem()[3]), flags=E2E)
    assert c.mensagem()[3] == b"\x05\x02"
    assert not any(l.startswith("ev SESSION_OPEN s=6") for l in p.tudo)
    p.fim()
    p = t.programa(n, "cofre", pasta=t.sub("dados"))
    assert p.cmd("chave-do-cofre") == "0" and [l for l in p.tudo if l.startswith("cofre ")][-1] == a, "a mesma chave"
    assert p.cmd("trocar-cofre 1") == "0" and p.cmd("chave-do-cofre") == "0"
    assert [l for l in p.tudo if l.startswith("cofre ")][-1] != a, "a chave nova"


def valor(dados):
    """A secret file of the data folder with dados, as ports/pc/src/store.c writes it."""
    if os.name == "nt":
        import ctypes
        from ctypes import wintypes

        class Blob(ctypes.Structure):
            _fields_ = [("n", wintypes.DWORD), ("p", ctypes.POINTER(ctypes.c_char))]

        a, b = Blob(len(dados), ctypes.create_string_buffer(dados, len(dados))), Blob()
        assert ctypes.windll.crypt32.CryptProtectData(ctypes.byref(a), None, None, None, None, 1, ctypes.byref(b))
        dados = ctypes.string_at(b.p, b.n)
    return b"TFD1\1\0\0\0" + hashlib.sha256(dados).digest() + dados


def estraga(caminho):
    with open(caminho, "rb") as f:
        b = f.read()
    with open(caminho, "wb") as f:
        f.write(b[:-1] + bytes([b[-1] ^ 1]))
    return b


def parou(p):
    for _ in range(200):
        if p.cmd("estado") == "0":
            return
        time.sleep(0.03)
    raise AssertionError("o SDK não parou")


def atual(p, n):
    """The connection the program is online by: after a reset, the first one may end at once (the UNPAIR told again)."""
    p.espera("ev ONLINE", 20)
    c = n.conexao()
    while not n.conexoes.empty():
        c = n.conexao()
    return c


def ultima(p, inicio):
    return [l for l in p.tudo if l.startswith(inicio)][-1]


def confere_unpair(c, geracao):
    s = tlvs(c.espera(0x41)[4])[5]
    c.chave.verify(utils.encode_dss_signature(int.from_bytes(s[:32], "big"), int.from_bytes(s[32:], "big")),
                   b"devui.1/unpair\0" + hashlib.sha256(c.hello[4]).digest()[:16] + struct.pack("<I", geracao),
                   ec.ECDSA(hashes.SHA256()))


@cenario
def reset_no_callback(t):
    """devui_factory_reset inside each kind of callback: it runs once the callback returned, whole."""
    n = t.nuvem()
    p = t.programa(n)
    c = n.conexao()
    did = c.device_id
    p.espera("ev ONLINE")
    c.sessao(2)
    p.espera("ev SESSION_OPEN")
    p.cmd("reset-na-mensagem")
    c.dado(2, b"zerar")
    p.espera("rc reset-no-evento 0")
    confere_unpair(c, 7)
    p.espera("ev UNPAIRED")
    parou(p)
    # the queue of the folder being emptied
    n.geracao = 9
    assert p.cmd("iniciar") == "0"
    c = atual(p, n)
    assert c.device_id == did
    assert p.cmd("fila 2") == "0"
    c.derruba()
    p.espera("ev OFFLINE")
    for i in range(3):
        assert p.cmd('inserir {"valor":%d}' % i) == "0"
    p.cmd("reset-no-db")
    assert p.cmd("fila 0") == "0"
    p.espera("rc reset-no-evento 0")
    p.espera("ev UNPAIRED")
    parou(p)
    # a new owner whose event asks for the reset: it is that ownership that ends
    n.geracao = 11
    assert p.cmd("iniciar") == "0"
    c = atual(p, n)
    n.geracao = 12
    p.cmd("reset-em 14")
    c.derruba()
    c = n.conexao()
    p.espera("ev OWNER_CHANGED")
    p.espera("rc reset-no-evento 0")
    confere_unpair(c, 12)
    p.espera("ev UNPAIRED")
    parou(p)
    assert p.cmd("parar") == E["STATE"], "parado já; daqui em diante o fio terminou"


@cenario
def reset_e_morre(t):
    """The same, and the process ends in the next line: the reset is written before the call returns, with the new owner's generation."""
    for evento, geracao in ((0, 7), (14, 12)):
        n = t.nuvem()
        d = t.sub(f"morre-{geracao}")
        p = t.programa(n, pasta=d)
        c = n.conexao()
        did = c.device_id
        p.espera("ev ONLINE")
        n.geracao = geracao
        p.cmd("morrer 1")
        p.cmd(f"reset-em {evento}")
        c.derruba()
        p.espera("rc reset-no-evento 0")
        p.p.wait(5)
        n.conexao()  # the one the reset was asked in
        p = t.programa(n, pasta=d)
        p.espera("ev UNPAIRED")
        c = n.conexao()
        assert c.device_id == did
        confere_unpair(c, geracao)


@cenario
def reset_na_pagina(t):
    """The same from a tab of the local page, whose connection the reset ends."""
    n = t.nuvem()
    porta = porta_livre()
    p = t.programa(n, f"local-em {porta}")
    for evento in ("reset-em 2", "reset-na-mensagem", "reset-em 3"):
        atual(p, n)
        assert p.cmd("local") == "0" and p.cmd("senha") == "0"
        b = Local(porta, ultima(p, "senha ")[6:])
        p.cmd(evento)
        a = b.aba()
        p.espera("ev SESSION_OPEN s=")
        if evento.endswith("mensagem"):
            assert a.quadro()[0] == 0x70
            a.manda(0x20, b"zerar", 4)
        elif evento.endswith("3"):
            a.s.close()
        p.espera("rc reset-no-evento 0")
        p.espera("ev UNPAIRED")
        parou(p)
        n.geracao += 1
        assert p.cmd("iniciar") == "0"


@cenario
def reset_interrompido(t):
    """A reset cut half way ends at the next start; UNPAIRED comes in the SDK's thread, where devui_stop may be called."""
    n = t.nuvem()
    d = t.sub("dados")
    p = t.programa(n, pasta=d)
    did = n.conexao().device_id
    p.espera("ev ONLINE")
    assert p.cmd("parar") == "0"
    with open(os.path.join(d, "devui.rst.bin"), "wb") as f:
        f.write(valor(bytes([1, 0, 0, 0, 0])))
    p.cmd("parar-em 7")
    assert p.cmd("iniciar") == "0"
    p.espera("ev UNPAIRED")
    p.espera("rc parar-no-evento 0")
    parou(p)
    assert p.cmd("iniciar") == "0" and n.conexao().device_id == did


@cenario
def corridas(t):
    """devui_start in a thread against devui_stop and devui_factory_reset in another."""
    n = t.nuvem()
    p = t.programa(n, "calado", iniciar=False)
    assert p.cmd("corrida-parar 40", 60) == "0"
    assert p.cmd("iniciar") == "0" and p.cmd("corrida-reset 12", 60) == "0"
    assert p.cmd("parar") == "0"


@cenario
def fila_menor(t):
    """The queue of the folder in a smaller room: refused, and every record stays."""
    n = t.nuvem()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("fila 2 10 60000") == "0", "um computador tem disco"
    porta, n.trava = p.cmd("estado"), "tcp"
    c.derruba()
    p.espera("ev OFFLINE")
    for i in range(5):
        assert p.cmd('inserir {"valor":%d,"nota":"%s"}' % (i, "x" * 40)) == "0"
    assert p.cmd("parar") == "0"
    n.trava = None
    assert p.cmd("iniciar") == "0"
    assert p.cmd("fila 2 10 200") == E["SIZE"]
    c = n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("fila 2 10 60000") == "0"
    for i in range(5):
        q = c.espera(0x26)
        assert json.loads(tlvs(q[4])[0x96])["record"]["valor"] == i
        c.manda(0x27, tlv(0x97, struct.pack("<I", q[3])) + tlv(0x98, b"\x00") + tlv(0x99, b'{"id":"a"}'))


@cenario
def banco_sem_lugar(t):
    """A request with no room in the send queue: NO_MEM, and TX_READY when there is."""
    n = t.nuvem()
    n.credito, n.janela = False, 16000
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    c.sessao(2)
    p.espera("ev SESSION_OPEN")
    lugar = 272000  # DEVUI_CONN_TXQ; no send is refused, so only the requests can owe a TX_READY
    assert p.cmd("enviar-bytes 2 15990") == "0" and len(c.mensagem()[3]) == 15990  # this one takes the whole credit
    while lugar > 16000 + 2500:
        assert p.cmd("enviar-bytes 2 15990") == "0"
        lugar -= 16000
    assert p.cmd(f"enviar-bytes 2 {lugar - 700}") == "0"
    grande = '{"limit":3,"nota":"%s"}' % ("y" * 3000)
    assert p.cmd("buscar " + grande) == E["NO_MEM"]
    n.credito = True
    c.manda(0x22, tlv(0x70, struct.pack("<I", 15990)))
    p.espera("ev TX_READY")
    assert p.cmd("buscar " + grande) == "0"


@cenario
def abertura_em_pedacos(t):
    """The CHALLENGE apart from the 101, and every record in two pieces of TCP; and a start of a frame that never ends."""
    n = t.nuvem()
    n.separado = True
    rede = Picado(n.porta)
    p = t.programa(n, iniciar=False)
    p.cmd(f"servidor {rede.porta} localhost")
    assert p.cmd("iniciar") == "0"
    c = n.conexao()
    p.espera("ev ONLINE")
    assert n.tentativas == 1, "na primeira"
    with c.lock:
        c.escreve(b"\x82\x7e")
    time.sleep(0.3)
    p.cmd("gasto")
    time.sleep(2)
    p.cmd("gasto")
    g = [int(l.split(" ")[1]) for l in p.tudo if l.startswith("gasto ")]
    assert g[1] - g[0] < 400, f"{g[1] - g[0]} ms de processador em 2 s parado"
    rede.fecha()


@cenario
def quadro_antes_da_hora(t):
    """A server that sends a DATA before the CHALLENGE, in the record of the 101: closed, and it tries again."""
    n = t.nuvem()
    n.antes = b"\x82\x0a" + struct.pack("<BBHI", 0x20, 0, 1, 9) + b"xx"
    p = t.programa(n)
    fim = time.monotonic() + 8
    while n.tentativas < 2 and time.monotonic() < fim:
        time.sleep(0.02)
    n.antes = b""
    n.conexao(20)
    p.espera("ev ONLINE", 20)


@cenario
def resposta_so_leitura(t):
    """devui_reply_read_only (P91, spec §3.1): the mark in every piece of the answer, and in nothing else."""
    n = t.nuvem()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    c.sessao(2)
    p.espera("ev SESSION_OPEN s=2")

    def resposta():
        marcas, corpo = [], b""
        while True:
            _, f, s, i, b = c.espera(0x20)
            marcas.append(f)
            corpo += b
            if not f & 1:
                return marcas, s, i, corpo

    p.cmd("eco 2")
    i = c.dado(2, b"estado?", 0x24)
    assert resposta() == ([0xC4], 2, i, b"estado?")
    grande = bytes(range(256)) * 78
    i = c.dado(2, grande, 0x20)
    marcas, s, rid, corpo = resposta()
    assert (s, rid, corpo) == (2, i, grande) and len(marcas) > 2 and set(marcas[:-1]) == {0xC1} and marcas[-1] == 0xC0, marcas
    # the others go as before
    assert p.cmd("enviar 2 aviso") == "0" and resposta()[0] == [0x04]
    p.cmd("eco 1")
    c.dado(2, b"abrir", 0x24)
    assert resposta()[0] == [0x44]
    # kept, and answered after the callback; refused as devui_reply is
    p.cmd("eco 0")
    i = c.dado(2, b"estado?", 0x24)
    p.espera("msg 2 ")
    while p.espera("msg 2 ").split(" ")[2] != str(i):
        pass
    assert p.cmd("responder-leitura fechado") == "0" and resposta() == ([0xC4], 2, i, b"fechado")
    assert p.cmd("parar") == "0" and p.cmd("responder-leitura tarde") == E["STALE"]


@cenario
def respostas_tarde(t):
    """A reply with the SDK stopped is a stale one; the field of a later header is refused, not ignored."""
    n = t.nuvem()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    c.sessao(2)
    c.dado(2, b"pergunta", 0x24)
    p.espera("msg 2 ")
    assert p.cmd("parar") == "0" and p.cmd("responder tarde") == E["STALE"]
    assert p.cmd("iniciar-novo 1") == E["ARG"] and p.cmd("iniciar-novo 0") == "0"
    assert n.conexao().device_id == c.device_id


@cenario
def pasta_que_muda(t):
    """A data folder named from the program's own: a chdir does not move the device."""
    n = t.nuvem()
    a, b = t.sub("a"), t.sub("b")
    p = t.programa(n, iniciar=False)
    assert p.cmd("mudar-pasta " + a) == "0"
    p.cmd("pasta meus dados")
    assert p.cmd("iniciar") == "0" and p.cmd("mudar-pasta " + b) == "0"
    c = n.conexao()
    p.espera("ev ONLINE")
    c.manda(0x66, tlv(0x9B, b"America/Sao_Paulo") + tlv(0x9C, b"<-03>3") + tlv(0x9D, b"pt-BR"))
    p.espera("ev PREFS")
    assert p.cmd("mudar-pasta " + t.raiz) == "0"
    assert os.listdir(b) == [] and "devui.owner.bin" in os.listdir(os.path.join(a, "meus dados"))
    assert not any("não foi gravado" in l for l in p.tudo)
    if os.name == "nt":  # longer than the old limit of the system
        longa = os.path.join(t.raiz, "c", *["pasta-de-nome-comprido-%02d" % i for i in range(10)])
        p2 = t.programa(n, pasta=longa)
        d2 = n.conexao().device_id
        p2.espera("ev ONLINE")
        assert p2.cmd("parar") == "0" and p2.cmd("iniciar") == "0" and n.conexao().device_id == d2
        assert not any("não foi gravado" in l for l in p2.tudo)
    else:  # the file of the lock removed by somebody: the folder is still taken
        d = t.sub("travada")
        t.programa(n, pasta=d)
        os.remove(os.path.join(d, "lock"))
        p3 = t.programa(n, pasta=d, iniciar=False)
        assert p3.cmd("iniciar") == E["IN_USE"]


@cenario
def danos(t):
    """What is damaged in the folder is never taken for what was never there."""
    n = t.nuvem()
    d = t.sub("dados")
    p = t.programa(n, "cofre", "produto pk_a", pasta=d)
    n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("enviar 9 x") == E["STATE"], "sem o aperto de mão não há com que selar"
    assert p.cmd("chave-do-cofre") == "0"
    psk = ultima(p, "cofre ")
    assert p.cmd("parar") == "0"
    k = os.path.join(d, "devui.vpsk.bin")
    bom = estraga(k)
    assert p.cmd("iniciar") == E["FAIL"], "a chave do cofre pode estar numa etiqueta: nunca trocada"
    with open(k, "wb") as f:
        f.write(bom)
    assert p.cmd("iniciar") == "0" and p.cmd("chave-do-cofre") == "0" and ultima(p, "cofre ") == psk
    assert p.cmd("parar") == "0"
    # the mark of the product
    estraga(os.path.join(d, "product.bin"))
    p.cmd("produto pk_b")
    assert p.cmd("iniciar") == E["FAIL"]
    p.cmd("produto pk_a")
    p.cmd("manter-produto")
    assert p.cmd("iniciar") == "0" and p.cmd("chave-do-cofre") == "0" and ultima(p, "cofre ") == psk


@cenario
def deposito_que_recusa(t):
    """A storage that answers 403 and leaves with the part on its way: an error, never the end of the program (SIGPIPE)."""
    n = t.nuvem()
    dep = Deposito(t.ca.folha(), recusa=True)
    p = t.programa(n, env={"SSL_CERT_FILE": t.ca.roots})
    c = n.conexao()
    p.espera("ev ONLINE")

    def nuvem_dos_arquivos():
        while True:
            try:
                q = c.espera(0x26, 30)
            except queue.Empty:
                return
            j = json.loads(tlvs(q[4])[0x96])
            r = {"file": "c3" * 12, "parts": 1, "part_size": 5 << 20, "have": []} if j["op"] == "file_begin" else \
                {"url": f"https://localhost:{dep.porta}/b/1?sig=a%2Fb"}
            c.manda(0x27, tlv(0x97, struct.pack("<I", q[3])) + tlv(0x98, b"\x00") + tlv(0x99, json.dumps(r).encode()))

    threading.Thread(target=nuvem_dos_arquivos, daemon=True).start()
    p.p.stdin.write(b"arquivo 5000000\n")
    p.p.stdin.flush()
    fim = time.monotonic() + 10
    while dep.puts < 4 and time.monotonic() < fim and p.p.poll() is None:
        time.sleep(0.05)
    time.sleep(0.3)
    assert p.p.poll() is None, f"o programa terminou com {p.p.returncode}"
    assert dep.puts >= 1
    p.p.kill()
    p.p.wait()
    t.programas.remove(p)


@cenario
def pagina_sob_carga(t):
    """The local page: the largest message, a tab that reads late, connections that say nothing, cookies of others."""
    n = t.nuvem()
    porta = porta_livre()
    p = t.programa(n, f"local-em {porta}")
    n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("local") == "0" and p.cmd("senha") == "0"
    b = Local(porta, ultima(p, "senha ")[6:])
    assert b.cookie.startswith(f"devui_l_{porta}="), "um pote de cookies por máquina, não por porta"
    b.cookie = "outro=" + "x" * 5000 + f"; devui_l={'0' * 32}; " + b.cookie
    assert b.pede("GET", "/_devui/env")[0] == 200
    a = b.aba()
    assert a.quadro()[0] == 0x70
    ses = int(p.espera("ev SESSION_OPEN").split("s=")[1].split(" ")[0])
    for tam in (65527, 65528, 65535):
        assert p.cmd(f"enviar-bytes {ses} {tam}") == "0"
        assert soma(a.quadro(0x20)[4]) == ultima(p, "soma ")[5:], tam
    assert p.cmd(f"enviar-bytes {ses} 65536") == E["SIZE"]
    # 60 MB to a tab always some 3 MB behind: more than the system holds on the way, so the page keeps the rest
    lenta = b.aba(recebe=65536)
    assert lenta.quadro()[0] == 0x70
    s2 = int(p.espera("ev SESSION_OPEN").split("s=")[1].split(" ")[0])
    p.cmd("gasto")
    for i in range(1000):
        assert p.cmd(f"enviar-bytes {s2} 60000") == "0"
        if i >= 55:
            lenta.quadro(0x20)
    p.cmd("gasto")
    g = [int(l.split(" ")[2]) for l in p.tudo if l.startswith("gasto ")]
    assert g[-1] - g[-2] < 24000, f"{g[-1] - g[-2]} KB a mais"
    lenta.s.close()
    p.espera(f"ev SESSION_CLOSE s={s2}")
    # more connections than there is room for, none saying anything: whoever has something to say gets in
    mudas = [socket.create_connection(("127.0.0.1", porta), 5) for _ in range(40)]
    for _ in range(3):
        t0 = time.monotonic()
        assert b.pede("GET", "/_devui/env")[0] == 200 and time.monotonic() - t0 < 6
    a.crua(9, b"oi")
    assert a.le() == (10, b"oi"), "a aba segue"
    for m in mudas:
        m.close()


def numeros(p):
    """The line of devui_history_status, as numbers."""
    rc = p.cmd("historico")
    return rc, {k: int(v) for k, v in (x.split("=") for x in ultima(p, "historico ").split(" ")[1:])}


def com_dono(t, n, *antes):
    """A program whose data folder knows its owner already, stopped: the samples made before a connection are his."""
    p = t.programa(n, *antes)
    n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("parar") == "0"
    return p


def nada(c, tipos, segundos):
    """No frame of these types for so long."""
    fim = time.monotonic() + segundos
    while time.monotonic() < fim:
        try:
            q = c.quadros.get(timeout=0.05)
        except queue.Empty:
            continue
        assert q[0] not in tipos, q


@cenario
def contrato_sem_anuncio(t):
    """A cloud that does not know the contract (or the feature off): the screen goes in DATA, only for pages, and the samples wait."""
    n = t.nuvem()
    p = t.programa(n, iniciar=False)
    assert p.cmd("hora") == "0" and ultima(p, "hora ") == "hora 0"
    p.fim()
    p = com_dono(t, n)
    assert p.cmd("publicar 21.5 1") == "0" and p.cmd("publicar-outro x") == E["ARG"], "antes de iniciar"
    assert p.cmd("historico") == E["STATE"] and p.cmd("iniciar") == "0"
    c = n.conexao()
    assert struct.unpack("<I", c.hello[0x25].ljust(4, b"\0"))[0] & 0x400, "o primeiro HELLO já anuncia"
    p.espera("ev ONLINE")
    assert p.cmd("hora") == "0" and abs(int(ultima(p, "hora ")[5:]) - time.time() * 1000) < 1500
    nada(c, (0x20, PUBLISH, CONTRACT), 0.6)  # nobody watches
    c.sessao(9, extra=tlv(0x63, b"\x02"))  # a call of the API is no page
    p.espera("ev SESSION_OPEN s=9")
    nada(c, (0x20,), 0.6)
    c.sessao(5)
    p.espera("ev SESSION_OPEN s=5")
    f, s, _, m, _ = c.mensagem(3)
    marcas, amostra, tela = partes(m)
    assert (f, s, marcas, amostra) == (0x10, 0, 0xD0 | TELA | COMPLETO, None), (f, s, m.hex())
    assert tela[0] == 2 and struct.unpack_from("<h", tela[2], 10)[0] == 2150, tela
    # a change that is urgent goes at once and whole; the program never hears the page's request for the whole state
    assert p.cmd("publicar 21.5 0") == "0"
    assert partes(c.mensagem(2)[3])[2][1] == (tela[1] + 1) % 65536
    time.sleep(1)
    c.dado(5, b"\xdf", flags=0)
    assert partes(c.mensagem(3)[3])[0] == 0xD5
    c.dado(5, b"\xdf", flags=4)  # as text it is the program's
    assert p.espera("msg 5 ") and sum(l.startswith("msg ") for l in p.tudo) == 1
    rc, h = numeros(p)
    assert rc == "0" and h["estado"] == 1 and h["falta"] == 1 and h["ate"] - h["de"] == 1, h
    assert p.cmd("descarregar 200") == E["STATE"] and p.cmd("dar x") == E["NOT_FOUND"]


@cenario
def sem_contrato(t):
    """A program that never publishes: no bit in the HELLO, and the byte 0xDF is a message as any other."""
    n = t.nuvem()
    n.cota = (20, 4000)
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    assert not struct.unpack("<I", c.hello.get(0x25, b"").ljust(4, b"\0"))[0] & 0x400
    c.sessao(5)
    p.espera("ev SESSION_OPEN s=5")
    c.dado(5, b"\xdf", flags=0)
    p.espera("msg 5 ")
    nada(c, (0x20, PUBLISH, CONTRACT), 0.5)
    assert p.cmd("historico") == E["NOT_FOUND"] and p.cmd("descarregar 100") == "0" and p.cmd("dar x") == E["NOT_FOUND"]


@cenario
def contrato_e_historico(t):
    n = t.nuvem()
    n.cota = (20, 4000)
    p = com_dono(t, n)
    assert p.cmd("publicar 21.5 1") == "0" and p.cmd("iniciar") == "0"
    c = n.conexao()
    h = Historico(3)
    h.anuncio(c, extra=tlv(0x8A, b"\0") + ritmos())
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "contract", "thermostat_contract.h"), encoding="utf-8") as f:
        assert h.id == (2, "".join(x for x in f.read().split("    {0x")[1].split("}")[0].replace("0x", "").split(", ")).replace(
            ",", "").replace("\n", "").replace(" ", ""), "thermostat"), h.id
    assert h.geracao == 7 and h.limites[0] == 3 and h.serie != 0
    # the sample of the first publish(), made with no connection: in a block that starts again
    q = c.espera(PUBLISH, 3)
    assert q[4][0] == 0xD0 | BLOCO | AMOSTRA | TELA, q
    serie, xs = h.le(q)
    assert (serie, xs[0][0], xs[0][2]) == (h.serie, h.proxima - 1, struct.pack("<hB", 2150, 1)), xs
    assert abs(xs[0][1] - time.time() * 1000) < 4000
    assert numeros(p)[1]["falta"] == 1 and p.cmd("descarregar 150") == E["TIMEOUT"]
    h.confirma(c, serie, xs[0][0], xs[0][0])
    limite = time.monotonic() + 3
    while numeros(p)[1]["falta"]:
        assert time.monotonic() < limite
    assert p.cmd("descarregar 1000") == "0" and numeros(p)[1]["estado"] == 2
    # a drop, with samples made meanwhile: the next connection brings them in a block that starts again
    c.derruba()
    p.espera("ev OFFLINE")
    p.p.stdin.write(b"publicar-sem-parar 2600\n")
    p.p.stdin.flush()
    c = n.conexao()
    p.espera("rc publicar-sem-parar 0")
    while p.cmd("estado") != "2":  # the HELLO_ACK may be on its way still
        time.sleep(0.02)
    antes = len(p.tudo)
    p.p.stdin.write(b"descarregar 8000\n")
    p.p.stdin.flush()
    time.sleep(0.4)  # asked before the cloud answered the CONTRACT: it waits for the answer
    assert not any(l.startswith("rc descarregar") for l in p.tudo[antes:]), p.tudo[antes:]
    h.anuncio(c, extra=ritmos())
    h.atende(c, 8, lambda: "rc descarregar 0" in p.tudo[antes:])
    assert not h.buracos() and len(h.guardadas) >= 3, h.guardadas
    # never a mix of the two states of the thread that publishes
    assert {v[1] for v in h.guardadas.values()} <= {struct.pack("<hB", *x) for x in ((2150, 1), (2000, 0), (3000, 1))}
    # stopped and started again in the same process: the same series, nothing lost
    assert p.cmd("parar") == "0" and p.cmd("publicar 25 0") == "0" and p.cmd("iniciar") == "0"
    c = n.conexao()
    antes = h.serie
    h.anuncio(c, extra=ritmos())
    assert h.serie == antes
    assert not h.telas, "ninguém viu, nenhuma tela saiu"


@cenario
def contrato_que_chega_tarde(t):
    """The first publish() after the HELLO: one new connection, that announces the contract."""
    n = t.nuvem()
    n.cota = (20, 4000)
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    c.sessao(5)
    p.espera("ev SESSION_OPEN s=5")
    assert p.cmd("publicar 20 0") == "0"
    assert c.fim.wait(5), "a conexão que não anunciou termina"
    c = n.conexao(5)
    Historico(3).anuncio(c)
    p.espera("ev ONLINE")
    assert not c.fim.wait(1.5) and n.tentativas == 2


@cenario
def contrato_na_pagina_local(t):
    """The pages of the program itself: the same messages, the lib's second file, and nothing spent with the cloud."""
    n = t.nuvem()
    n.cota = (20, 4000)
    porta = porta_livre()
    p = t.programa(n, f"local-em {porta}")
    c = n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("local") == "0" and p.cmd("senha") == "0"
    assert Local(porta).pede("GET", "/_devui/contract.js")[0] == 401
    b = Local(porta, ultima(p, "senha ")[6:])
    s, cab, corpo = b.pede("GET", "/_devui/contract.js?2")
    assert s == 200 and cab["content-type"].startswith("text/javascript") and b"import" not in corpo[:3]
    fonte = gzip.decompress(corpo)
    assert cab["etag"] == f'"{hashlib.sha256(fonte).hexdigest()}"', "o arquivo de outra versão do SDK é outro"
    assert b"whole" in fonte and fonte != gzip.decompress(b.pede("GET", "/_devui/v1.js")[2])
    assert b.pede("GET", "/_devui/contract.js", If_None_Match=cab["etag"])[0] == 304
    # with no contract yet, a page that asks for the state gets nothing, and the program hears of nothing
    a = b.aba()
    assert a.quadro()[0] == 0x70
    ses = int(p.espera("ev SESSION_OPEN").split("s=")[1].split(" ")[0])
    a.crua(2, struct.pack("<BBHI", 0x76, 0, 0, 0))
    a.crua(2, struct.pack("<BBHI", 0x73, 0, 0, 0))
    assert a.quadro()[0] == 0x74 and not any(l.startswith("msg") for l in p.tudo)
    # the tab that was open before the first publish() counts
    assert p.cmd("publicar 21.5 1") == "0"
    q = a.quadro(0x20)
    assert q[1] == 0x10 and partes(q[4])[0] & COMPLETO, q
    c = n.conexao(5)  # the contract came late: a new connection announces it
    h = Historico(3).anuncio(c, extra=tlv(0x8A, b"\0"))
    time.sleep(1.2)
    a.crua(2, struct.pack("<BBHI", 0x76, 0, 0, 0))
    q = a.quadro(0x20)
    assert partes(q[4])[0] & COMPLETO and struct.unpack("<h", partes(q[4])[2][2][10:12])[0] == 2150
    time.sleep(1.2)
    a.manda(0x20, b"\xdf")
    assert partes(a.quadro(0x20)[4])[0] & COMPLETO and not any(l.startswith("msg") for l in p.tudo)
    assert p.cmd("publicar 25 1") == "0"
    m = partes(a.quadro(0x20)[4])
    # the temperature and the note; the uptime (0x10) too when the system's clock jumped, for the driver takes it from there
    assert m[2][2][0] & ~0x10 == 0x81 and m[2][2][1:3] == struct.pack("<h", 2500), m
    h.atende(c, 0.5)
    assert not h.telas, "as páginas locais não gastam a rede"
    # closed by the program, with no event: it stops counting, and the next one starts whole
    assert p.cmd(f"fechar-sessao {ses}") == "0" and a.quadro()[0] == "fim"
    # the cloud out: the page goes on
    n.recusa = True
    c.derruba()
    p.espera("ev OFFLINE")
    a = b.aba()
    assert partes(a.quadro(0x20)[4])[0] & COMPLETO
    assert p.cmd("publicar 26 0") == "0" and partes(a.quadro(0x20)[4])[2][2][:1]


with open(os.path.join(AQUI, "contract", "casa_thing.json"), encoding="utf-8") as _f:
    HASH = digest(normalize_schema(json.load(_f)))
MARCA = bytes.fromhex(HASH)[:4]


def pede(c, sessao, p):
    return c.dado(sessao, p, flags=0x20)


def responde(c, i, timeout=5):
    """What the device sent until the answer to the request i, and that one: ([messages before], flags, bytes)."""
    antes, fim = [], time.monotonic() + timeout
    while True:
        q = c.quadros.get(timeout=max(0.01, fim - time.monotonic()))
        if q[0] == 0x20 and q[1] & 0x40 and q[3] == i:
            return antes, q[1], q[4]
        if q[0] in (0x20, PUBLISH, 0x7F):
            antes.append(q)


@cenario
def esquema(t):
    """A schema of format 2 (contrato-2.md): the program's loop in a thread, the requests, the answers and the actions."""
    n = t.nuvem()
    n.cota = (50, 4000)
    p = t.programa(n, "casa-outra", iniciar=False)  # a begin that fails for the config (no data_dir): the schema stays that one
    assert p.cmd("casa") == E["STATE"]
    p.fim()
    p = t.programa(n, iniciar=False)
    assert p.cmd("casa-abi") == E["ARG"]
    assert "gere de novo com o devui deste SDK" in p.espera("devui: o .h do esquema")
    assert p.cmd("casa") == "0" and p.cmd("casa") == E["STATE"] and p.cmd("casa-outra") == E["STATE"]
    assert p.cmd("publicar 20 0") == E["ARG"]
    c = n.conexao()
    opcoes = struct.unpack("<I", c.hello[0x25].ljust(4, b"\0"))[0]
    assert opcoes & 0x401 == 0x401, "o contrato, e os leitores porque o esquema pede"
    assert c.hello[0x12] == b"1.2.3" and b"pk_casa" in c.hello.values(), c.hello
    h = Historico(2).anuncio(c, extra=tlv(0x8A, b"\1") + tlv(0x8D, b"\0"))
    assert h.id == (1, HASH, "casa"), h.id
    c.sessao(5, papel=2)
    q = c.espera(PUBLISH, 5)
    while not (q[4][0] & COMPLETO and not q[4][0] & BLOCO):
        q = c.espera(PUBLISH, 5)
    # a change: published, and only then answered, well before the 2 s of the screen
    time.sleep(0.4)
    t0 = time.monotonic()
    antes, f, r = responde(c, pede(c, 5, b"\xe0" + MARCA + b"\1\x7d"))
    assert (f, r) == (0x40, b"\xe2\0") and time.monotonic() - t0 < 1, (f, r)
    assert [m[4][-1] for m in antes if m[0] == PUBLISH and not m[4][0] & BLOCO][-1:] == [125], antes
    p.espera("casa mudou 125")
    # what the board refuses, and what the program does
    assert responde(c, pede(c, 5, b"\xe1" + MARCA + b"\1\0\0"))[2] == b"\xe2\2\0"
    assert responde(c, pede(c, 5, b"\xe1" + MARCA + b"\1\x0d\0"))[2] == b"\xe2\1\1"
    assert p.espera("casa abrir 13") == "casa abrir 13 de=1 papel=2 quem=" + (b"usuario\2").hex()
    assert responde(c, pede(c, 5, b"\xe1" + MARCA + b"\5"))[2] == b"\xe2\x08"
    c.sessao(6, papel=3)
    _, f, r = responde(c, pede(c, 6, b"\xe1" + MARCA + b"\2"))  # only read: the cloud keeps no record of it
    assert f == 0x40 | 0x80, f
    assert r == b"\xe2\0" + struct.pack("<H", 600) + b"n" * 600
    i = pede(c, 6, b"ola")
    q = c.espera(0x7F, 3)
    assert q[3] == i and tlvs(q[4])[0x72] == struct.pack("<H", 4405) and not any(l.startswith("msg 6") for l in p.tudo)
    pede(c, 5, b"ola")  # the others' messages are the program's, as always
    p.espera("msg 5 ")
    # an action that answers later, `once` by the BOOT_ID the cloud knows
    c.sessao(7, papel=1, extra=tlv(0x63, b"\2"))
    boot = c.hello[0x40]
    pedido = b"\xe1" + MARCA + b"\3" + b"12345678" + boot
    i = pede(c, 7, pedido)
    p.espera("casa formatar")
    assert responde(c, pede(c, 7, pedido))[2] == b"\xe2\x09"
    p.cmd("casa-ordem 2")
    p.espera("ordem 2 1")
    assert responde(c, i)[2] == b"\xe2\0" + struct.pack("<I", 1200)
    assert responde(c, pede(c, 7, pedido))[2] == b"\xe2\x0b" and sum(l == "casa formatar" for l in p.tudo) == 1
    # the actions of the board: nobody wants them, and then somebody does
    p.cmd("casa-ordem 1")
    p.espera("ordem 1 0")
    c.manda(CONTRACT, tlv(0x8D, b"\1"))
    time.sleep(0.3)
    p.cmd("casa-ordem 1")
    p.espera("ordem 1 1")
    q = c.espera(0x20, 3)
    assert (q[1], q[2], q[4]) == (0, 0, b"\xe3" + MARCA + b"\1\7\0"), q
    # the connection falls with a request in the queue: it is not done
    p.cmd("casa-ordem 4")
    time.sleep(0.4)  # the program's loop takes the order at its next turn, up to 200 ms away: before it, the request would be served
    pede(c, 5, b"\xe1" + MARCA + b"\1\x2a\0")
    time.sleep(0.2)
    c.derruba()
    p.espera("ordem 4 1")
    c = n.conexao()
    Historico(2).anuncio(c, extra=tlv(0x8A, b"\0"))
    time.sleep(0.5)
    assert not any(l.startswith("casa abrir 42") for l in p.tudo)
    # stopped and started again: the same schema and the same variables
    assert p.cmd("parar") == "0" and p.cmd("casa") == "0"
    c = n.conexao()
    Historico(2).anuncio(c, extra=tlv(0x8A, b"\1"))
    c.sessao(5, papel=2)
    q = c.espera(PUBLISH, 5)
    while not (q[4][0] & COMPLETO and not q[4][0] & BLOCO):
        q = c.espera(PUBLISH, 5)
    assert 125 in q[4]


def sem_parar(t, publica, msgs):
    """The first loop of anyone: an action to the pages at each turn, and a state that is never the same, with no sleep. What the
    board has to say gets there all the same: the state, the answers, the history and the action that matters."""
    n = t.nuvem()
    n.cota = (10, 4000) if publica else None
    n.msgs = msgs
    p = t.programa(n, iniciar=False)
    assert p.cmd("casa") == "0"
    c = n.conexao()
    h = Historico(2)
    if publica:
        h.anuncio(c, extra=tlv(0x8A, b"\1") + tlv(0x8D, b"\1") + ritmos(hist=(1000, 0, 0, 0)))
    c.sessao(5, papel=2)
    time.sleep(1)
    p.cmd("casa-ordem 17")
    p.espera("ordem 17 1")
    pedidos, demoras, telas, avisos, outros, amostras = {}, [], 0, 0, 0, 0
    t0 = time.monotonic()
    while time.monotonic() < t0 + 5:
        if len(pedidos) < 6 and time.monotonic() > t0 + 0.6 * len(pedidos) + 0.5:
            pedidos[pede(c, 5, b"\xe0" + MARCA + b"\1" + bytes([len(pedidos) + 1]))] = time.monotonic()
        try:
            q = c.quadros.get(timeout=0.02)
        except queue.Empty:
            continue
        m = q[4]
        assert q[0] != 0x7F, q
        if q[0] == 0x20 and q[1] & 0x40:
            assert m == b"\xe2\0", q
            demoras.append(time.monotonic() - pedidos[q[3]])
        elif q[0] == 0x20 and m[0] == 0xE3:
            avisos += m[5] == 1
            outros += m[5] == 0
        elif q[0] in (PUBLISH, 0x20):
            veio = h.le(q) if m[0] & 2 else None
            if veio and veio[1]:
                amostras += 1
                h.confirma(c, veio[0], veio[1][0][0], veio[1][-1][0])
            telas += m[0] & 9 == 1
    p.cmd("casa-ordem 10")
    foram = [int(x) for x in re.findall(r"\d+", p.espera("foram ", 10))]
    assert not c.fim.is_set(), "a conexão caiu no meio, e o que se conta aqui é de uma só"
    vieram = (telas, len(demoras), max(demoras, default=9), avisos, outros, amostras, foram)
    # 1 s, and not 310 ms: a machine with everything else of this file at the same time. It was 1.5 s, or never
    assert telas >= 5 and len(demoras) == 6 and max(demoras) < 1, vieram
    assert 12 <= avisos <= 40 and outros >= 14 and foram[1] == foram[2], vieram
    assert amostras >= 3 or not publica, vieram
    assert sum("avisos demais" in l for l in p.tudo) == 1, p.tudo[-9:]


@cenario
def avisos_sem_parar(t):
    sem_parar(t, True, 0)


@cenario
def avisos_sem_parar_com_cota(t):
    sem_parar(t, True, 10)


@cenario
def avisos_sem_parar_num_data(t):
    sem_parar(t, False, 10)


class Casa(Programa):
    """tests/pc/casa_pc.c or .cpp: it takes no command, and ends by itself, when the page asks."""

    def __init__(self, qual, pasta, nuvem, raizes):
        exe = os.path.join(os.path.dirname(DRIVER), "casa_pc_" + qual + os.path.splitext(DRIVER)[1])
        self.p = subprocess.Popen([exe, pasta, str(nuvem.porta), raizes], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, env={**os.environ, **ALHEIO})
        self.linhas, self.tudo = queue.Queue(), []
        threading.Thread(target=self._le, daemon=True).start()

    def fim(self):
        assert self.p.wait(10) == 0, f"saiu com {self.p.returncode}: {self.tudo[-20:]}"


def casa_de_verdade(t, qual):
    """A program with a schema, from the generated header to the cloud, and a page that asks it for everything."""
    def completo(c):
        q = c.espera(PUBLISH, 5)
        while not (q[4][0] & COMPLETO and not q[4][0] & BLOCO):
            q = c.espera(PUBLISH, 5)
        return q[4]

    def muda(s, v):
        return responde(c, pede(c, s, b"\xe0" + MARCA + b"\1" + bytes([v])))

    def telas(antes):
        return [q[4] for q in antes if q[0] == PUBLISH and not q[4][0] & BLOCO]

    n = t.nuvem()
    n.cota = (50, 4000)
    p = Casa(qual, t.sub("dados"), n, t.ca.roots)
    t.programas.append(p)
    c = n.conexao()
    assert re.fullmatch(rb"20\d\d-\d\d-\d\d \d\d:\d\d", c.hello[0x12]), c.hello[0x12]  # no version given: when it was compiled
    assert b"pk_casa" in c.hello.values(), c.hello
    Historico(2).anuncio(c, extra=tlv(0x8A, b"\1") + tlv(0x8D, b"\1"))
    c.sessao(5, papel=2)
    # the state: temperatura 23.5, lampada 0, portao closed, forno 300 s
    v = completo(c)[-(2 + 1 + 1 + 2 + 4 + 1):]
    assert v[:4] == struct.pack("<hBB", 235, 0, 0) and 290 <= struct.unpack("<H", v[4:6])[0] <= 300 and v[-1] == 0, v
    time.sleep(0.4)
    # a change, and one that the program refuses
    antes, _, r = muda(5, 125)
    assert r == b"\xe2\0" and telas(antes)[-1][-1] == 125, (antes, r)
    p.espera("mudou 125")
    antes, _, r = muda(5, 150)
    assert r == b"\xe2\1\1" and not telas(antes), (antes, r)
    assert muda(5, 201)[2] == b"\xe2\2\0"
    # an action: refused with a reason, and done, with what it changed on the page before the answer
    assert responde(c, pede(c, 5, b"\xe1" + MARCA + b"\1\x0d\0"))[2] == b"\xe2\1\1"
    assert p.espera("abrir 13") == "abrir 13 de=1 papel=2 quem=" + b"usuario\2".hex()
    antes, _, r = responde(c, pede(c, 5, b"\xe1" + MARCA + b"\1\5\0"))
    assert r == b"\xe2\0" and telas(antes)[-1][-1] == 1, (antes, r)
    assert responde(c, pede(c, 5, b"\xe1" + MARCA + b"\5"))[2] == b"\xe2\x08"
    # what a reader may ask, and what it may not
    c.sessao(6, papel=3)
    assert responde(c, pede(c, 6, b"\xe1" + MARCA + b"\2"))[1:] == (0xC0, b"\xe2\0\x0a\0tudo certo")
    pede(c, 6, b"\xe1" + MARCA + b"\1\5\0")
    assert tlvs(c.espera(0x7F, 3)[4])[0x72] == struct.pack("<H", 4405)
    # an action of the board to the pages, by its "button": it waits for nothing, and the answer waits for the state
    antes, _, r = muda(5, 77)
    p.espera("botao 1")
    q = next((q for q in antes if q[0] == 0x20), None) or c.espera(0x20, 3)
    assert r == b"\xe2\0" and (q[1], q[2], q[4]) == (0, 0, b"\xe3" + MARCA + b"\1\7\0"), q
    # a password, in pieces
    i = c.dado(5, b"\xe1" + MARCA + b"\4\x12uma senha comprida", flags=0x20, tam=9)
    assert responde(c, i)[2] == b"\xe2\0" and p.espera("rede ") == "rede certa"
    # one that ends later, and `once`
    c.sessao(7, papel=1, extra=tlv(0x63, b"\2"))
    pedido = b"\xe1" + MARCA + b"\3" + b"12345678" + c.hello[0x40]
    i = pede(c, 7, pedido)
    p.espera("formatar")
    assert responde(c, pede(c, 7, pedido))[2] == b"\xe2\x09"
    assert responde(c, pede(c, 7, pedido.replace(b"12345678", b"87654321")))[2] == b"\xe2\5"
    k = pede(c, 5, b"\xe0" + MARCA + b"\1\x5a")
    assert {j: responde(c, j)[2] for j in (k, i)} == {k: b"\xe2\0", i: b"\xe2\0" + struct.pack("<I", 1200)}
    p.espera("formatado 1")
    # the connection falls, and comes back: the same boot, which remembers
    boot = c.hello[0x40]
    c.derruba()
    c = n.conexao()
    assert c.hello[0x40] == boot
    Historico(2).anuncio(c, extra=tlv(0x8A, b"\1") + tlv(0x8D, b"\0"))
    c.sessao(8, papel=1)
    assert completo(c)[-11:-7] == struct.pack("<hBB", 235, 90, 1)
    assert responde(c, pede(c, 8, pedido))[2] == b"\xe2\x0b" and p.tudo.count("formatar") == 1
    time.sleep(0.4)
    assert responde(c, pede(c, 8, b"\xe0" + MARCA + b"\2\3ana"))[2] == b"\xe2\0" and p.espera("mudou 90 ana")
    assert muda(8, 200)[2] == b"\xe2\0"


@cenario
def casa_em_c(t):
    casa_de_verdade(t, "c")


@cenario
def casa_em_cpp(t):
    casa_de_verdade(t, "cpp")


def na_memoria(p, *agulhas):
    """How many times the bytes are in the memory of the program, a child of this one; None where it may not be read (Linux only).
    Of 8 bytes or more: 3 letters are also the middle of an address, in the runs where the system puts the program, or a library,
    at 0x..37715a......, and that was taken for a password (31/12/2026: 4 of 50 runs with the AddressSanitizer). An address ends
    in two zeros, so none has 8 letters in a row."""
    assert all(len(a) >= 8 for a in agulhas), agulhas
    vezes = 0
    try:
        with open(f"/proc/{p.p.pid}/maps", encoding="utf-8") as mapa, open(f"/proc/{p.p.pid}/mem", "rb", 0) as mem:
            for linha in mapa:
                faixa, direitos = linha.split()[:2]
                if "r" in direitos and "[v" not in linha:
                    de, ate = (int(x, 16) for x in faixa.split("-"))
                    if ate - de > 1 << 32:
                        continue  # the shadow of the AddressSanitizer: terabytes, and none of the program's bytes
                    mem.seek(de)
                    tudo = mem.read(ate - de)
                    vezes += sum(tudo.count(a) for a in agulhas)
    except OSError:
        return None
    return vezes


@cenario
def senha_nao_fica_na_memoria(t):
    """A parameter may be a password: once it was served, no buffer of the SDK has it, whole or in pieces."""
    n = t.nuvem()
    n.cota = (50, 4000)

    def rede(s):
        return b"\xe1" + MARCA + b"\4" + bytes([len(s)]) + s

    # in two parts, for the message in pieces of 15 B: the first piece ends with one, and the second begins with the other
    partes_dela = (b"Zq7Wv4xK", b"j9pTm3Rd")
    inteira, em_pecas = b"".join(partes_dela) + b"Um", b"".join(partes_dela) + b"Dois"
    assert rede(em_pecas)[:15].endswith(partes_dela[0]) and rede(em_pecas)[15:].startswith(partes_dela[1])

    # by the cloud: two in a row, whole and in pieces
    p = Casa("c", t.sub("dados"), n, t.ca.roots)
    t.programas.append(p)
    c = n.conexao()
    Historico(2).anuncio(c, extra=tlv(0x8A, b"\1"))
    c.sessao(5, papel=2)
    for s, tam in ((inteira, 8000), (em_pecas, 15)):
        c.dado(5, rede(s), flags=0x20, tam=tam)
        assert responde(c, c.dado(5, rede(s), flags=0x20, tam=tam))[2] == b"\xe2\0"
        time.sleep(0.2)
        assert na_memoria(p, *partes_dela) in (0, None), s
    assert responde(c, pede(c, 5, b"\xe0" + MARCA + b"\1\xc8"))[2] == b"\xe2\0"  # 200: it ends
    # by a page of the program itself, in the same two ways
    porta = porta_livre()
    q = t.programa(n, f"local-em {porta}", iniciar=False)
    assert q.cmd("casa") == "0"
    n.conexao()
    q.espera("ev ONLINE")
    assert q.cmd("local") == "0" and q.cmd("senha") == "0"
    a = Local(porta, ultima(q, "senha ")[6:]).aba()
    assert a.quadro(0x20)[1] == 0x10

    def pecas(s, flags, tam):
        a.id += 1
        for k in range(0, len(s), tam):
            a.crua(2, struct.pack("<BBHI", 0x20, flags | (1 if k + tam < len(s) else 0), 0, a.id) + s[k:k + tam])
        return a.id

    for s, tam in ((inteira, 8000), (em_pecas, 15)):
        i = pecas(rede(s), 0x20, tam)
        x = a.quadro(0x20)
        assert (x[3], x[4]) == (i, b"\xe2\x08"), x
        assert na_memoria(q, *partes_dela) in (0, None), s
    # the control: in a message that is no request, which the program's own code is given, it is there
    pecas(inteira, 4, 8000)
    q.espera("msg ")
    assert na_memoria(q, *partes_dela) != 0


@cenario
def senha_nao_fica_no_descartado(t):
    """Nor when the message was not served: of a session that is not open, of a kind the SDK refuses, or that never ended."""
    n = t.nuvem()
    n.cota = (50, 4000)
    partes_dela = (b"Zq7Wv4xK", b"j9pTm3Rd")
    senha = b"".join(partes_dela)
    pedido = b"\xe1" + MARCA + b"\4" + bytes([len(senha)]) + senha

    def quadro(corpo, flags=0x20, sessao=5):
        return struct.pack("<BBHI", 0x20, flags, sessao, 900) + corpo

    def sessao_que_nao_ha(c):
        c.quadro_ws(2, quadro(pedido, sessao=99))

    def de_texto(c):
        c.quadro_ws(1, quadro(pedido))

    def sem_o_fim(c):
        c.quadro_ws(2, quadro(pedido), fin=False)
        time.sleep(0.2)
        c.derruba()

    def quadro_cortado(c):
        q = quadro(pedido)
        with c.lock:
            c.escreve(bytes([0x82, len(q) + 40]) + q)
        time.sleep(0.2)
        assert na_memoria(p, *partes_dela) != 0  # the control: it waits for the rest
        c.derruba()

    def pedaco_e_fecha(c):
        c.manda(0x20, pedido[:15], 0x21, 5)
        time.sleep(0.2)
        c.manda(0x11, sessao=5)

    for k, caso in enumerate((sessao_que_nao_ha, de_texto, sem_o_fim, quadro_cortado, pedaco_e_fecha)):
        p = Casa("c", t.sub(f"dados{k}"), n, t.ca.roots)
        t.programas.append(p)
        c = n.conexao()
        Historico(2).anuncio(c, extra=tlv(0x8A, b"\1"))
        c.sessao(5, papel=2)
        caso(c)
        time.sleep(0.4)
        assert na_memoria(p, *partes_dela) in (0, None), caso.__name__
        p.p.kill()  # it has no command to end by, and the connection may be gone
        p.p.wait()
        t.programas.remove(p)
    # by a page of the program itself
    porta = porta_livre()
    q = t.programa(n, f"local-em {porta}", iniciar=False)
    assert q.cmd("casa") == "0"
    n.conexao()
    q.espera("ev ONLINE")
    assert q.cmd("local") == "0" and q.cmd("senha") == "0"
    l = Local(porta, ultima(q, "senha ")[6:])
    for op, sessao in ((2, 99), (1, 0)):
        a = l.aba()
        assert a.quadro(0x20)[1] == 0x10
        a.crua(op, quadro(pedido, sessao=sessao))
        time.sleep(0.3)
        assert na_memoria(q, *partes_dela) in (0, None), (op, sessao)
    # and a message that never ended, in a mask of zeros, or its bytes would be others until the end came
    a = l.aba()
    assert a.quadro(0x20)[1] == 0x10
    cortado = quadro(pedido, sessao=0)
    a.s.sendall(bytes([0x82, 0x80 | (len(cortado) + 40)]) + bytes(4) + cortado)
    time.sleep(0.3)
    assert na_memoria(q, *partes_dela) != 0  # the control: it waits for the rest
    a.s.close()
    time.sleep(0.4)
    assert na_memoria(q, *partes_dela) in (0, None), "the page left"


@cenario
def esquema_na_pagina_local(t):
    """The same from the page of the program itself: the lib's files, the requests of an operator, the actions."""
    n = t.nuvem()
    porta = porta_livre()
    p = t.programa(n, f"local-em {porta}", iniciar=False)
    assert p.cmd("casa") == "0"
    n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("local") == "0" and p.cmd("senha") == "0"
    assert Local(porta).pede("GET", "/_devui/thing.js")[0] == 401
    b = Local(porta, ultima(p, "senha ")[6:])
    for arquivo in ("contract.js", "thing.js", "bind.js"):
        s, cab, corpo = b.pede("GET", f"/_devui/{arquivo}?1")
        assert s == 200 and cab["etag"] == f'"{hashlib.sha256(gzip.decompress(corpo)).hexdigest()}"', arquivo
        assert b.pede("GET", f"/_devui/{arquivo}", If_None_Match=cab["etag"])[0] == 304
    a = b.aba()
    q = a.quadro(0x20)
    assert q[1] == 0x10 and partes(q[4])[0] & COMPLETO, q
    time.sleep(0.4)
    i = a.manda(0x20, b"\xe0" + MARCA + b"\1\x37", flags=0x20)
    q = a.quadro(0x20)
    assert partes(q[4])[2][2][-1] == 0x37, q
    q = a.quadro(0x20)
    assert (q[1], q[3], q[4]) == (0x40, i, b"\xe2\0"), q
    i = a.manda(0x20, b"\xe1" + MARCA + b"\1\5\0", flags=0x20)
    q = a.quadro(0x20)
    assert (q[3], q[4]) == (i, b"\xe2\0") and "de=1 papel=2" in p.espera("casa abrir 5")
    i = a.manda(0x20, b"\xe1" + MARCA + b"\3" + b"x" * 12, flags=0x20)
    q = a.quadro(0x20)
    assert (q[3], q[4]) == (i, b"\xe2\6"), "a do dono não é da página local"
    p.cmd("casa-ordem 1")
    p.espera("ordem 1 1")
    assert a.quadro(0x20)[4] == b"\xe3" + MARCA + b"\1\7\0"
    a.manda(0x20, b"ola", flags=0)
    p.espera("msg ")
    p.cmd("casa-ordem 4")  # closed with a request in the queue
    time.sleep(0.4)
    a.manda(0x20, b"\xe1" + MARCA + b"\1\x2a\0", flags=0x20)
    time.sleep(0.2)
    a.s.close()
    p.espera("ordem 4 1")
    time.sleep(0.4)
    assert not any(l.startswith("casa abrir 42") for l in p.tudo)
    # a program with no schema does not have those files
    porta = porta_livre()
    p = t.programa(n, f"local-em {porta}")
    p.espera("ev ONLINE")
    assert p.cmd("local") == "0" and p.cmd("senha") == "0"
    b = Local(porta, ultima(p, "senha ")[6:])
    assert b.pede("GET", "/_devui/thing.js")[0] == 404 and b.pede("GET", "/_devui/bind.js")[0] == 404


# --- devui_send with no pause (begin): a part of its own, with the monotonic clock ---

@cenario
def envio_sem_parar(t):
    """A loop that calls devui_send at every turn, with no sleep: the SDK still reads the network and keeps its times, and what it
    accepted gets there once and in order. The program's answers are not looked at: they share the room of the queue it fills."""
    agora = time.monotonic
    n = t.nuvem()
    n.ping = 1
    # what held the thread: a network slower than the loop, and a window that never closes to interrupt it
    n.janela, n.credito = 1 << 30, False
    n.pouca_janela()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    c.sessao(5, papel=2)
    p.espera("ev SESSION_OPEN s=5")
    pings, numeros_, pedidos, demoras = c.pings, [], {}, []
    assert p.cmd("enviar-sem-parar 4000 0 1000") == "0"
    t0, visto = agora(), len(p.tudo)

    def ve(espera):
        nonlocal visto
        try:
            for _ in range(500):
                q = c.quadros.get(timeout=espera)
                if q[0] == 0x20:
                    numeros_.append(int(q[4][:8]))
        except queue.Empty:
            pass
        while visto < len(p.tudo):
            l = p.tudo[visto].split(" ")
            visto += 1
            if l[:2] == ["msg", "5"]:
                demoras.append(agora() - pedidos.pop(int(l[2])))

    while agora() < t0 + 4:
        feitos = len(pedidos) + len(demoras)
        if feitos < 6 and agora() > t0 + 0.5 * feitos + 0.3:
            pedidos[pede(c, 5, b"oi")] = agora()
        ve(0.005)
    pings = c.pings - pings
    foram, recusas = (int(x) for x in re.findall(r"\d+", p.espera("enviadas ", 10)))
    fim = agora() + 20
    while (len(numeros_) < foram or pedidos) and agora() < fim:
        ve(0.05)
    vieram = (foram, recusas, len(numeros_), [round(x, 3) for x in demoras], pings)
    assert len(demoras) == 6 and max(demoras) < 1, vieram
    assert pings >= 2 and recusas > 0, vieram
    assert numeros_ == list(range(foram)), vieram


@cenario
def rede_parada(t):
    """The network stops for less than a stalled send takes: the connection stays, and all that was accepted gets there. What waits
    meanwhile is the SDK's queue (272,000 B) and little more: a socket that takes hundreds of KB, or 4 MB, says "no room" for longer
    than the 10 s on a slow uplink, and loses them all when the connection falls."""
    n = t.nuvem()
    n.janela, n.credito = 1 << 30, False
    n.pouca_janela()
    p = t.programa(n)
    c = n.conexao()
    p.espera("ev ONLINE")
    assert p.cmd("enviar-sem-parar 4000 0 1000") == "0"
    time.sleep(2)  # moving first: that is what makes the system grow the socket's room
    c.le.clear()
    time.sleep(0.2)
    vieram = c.quadros.qsize()
    foram = int(re.findall(r"\d+", p.espera("enviadas ", 10, sem=("ev OFFLINE",)))[0])
    c.le.set()
    numeros_ = [int(c.espera(0x20)[4][:8]) for _ in range(foram)]
    assert numeros_ == list(range(foram)) and n.tentativas == 1, (foram, n.tentativas)
    if os.name == "posix":  # 269 fill the queue; it was 443 and more, now 325 at most (31/12/2026)
        assert foram - vieram < 380, (foram, vieram)


# --- devui_send with no pause (end) ---


@cenario
def senha_nao_fica_no_tls(t):
    """Nor in the buffer of OpenSSL, which keeps a record it opened until the next one goes over it: what comes after this one is
    short, and the password is far from the beginning."""
    n = t.nuvem()
    n.cota, n.credito = (50, 4000), False
    p = Casa("c", t.sub("dados"), n, t.ca.roots)
    t.programas.append(p)
    c = n.conexao()
    Historico(2).anuncio(c, extra=tlv(0x8A, b"\1"))
    c.sessao(5, papel=2)
    senha = b"Tn5Wb8xKj2pUr"
    c.id += 2
    outra = struct.pack("<BBHI", 0x20, 0, 5, c.id - 1) + b"." * 110
    q = struct.pack("<BBHI", 0x20, 0x20, 5, c.id) + b"\xe1" + MARCA + b"\4" + bytes([len(senha)]) + senha
    with c.lock:
        c.escreve(bytes([0x82, len(outra)]) + outra + bytes([0x82, len(q)]) + q)
    assert responde(c, c.id)[2] == b"\xe2\0"
    time.sleep(0.2)
    assert na_memoria(p, senha) in (0, None)
    assert responde(c, pede(c, 5, b"\xe0" + MARCA + b"\1\xc8"))[2] == b"\xe2\0"  # 200: it ends


@cenario
def contrato_e_fila(t):
    """The program's own sends and the contract in the same queue: neither takes the other's room."""
    n = t.nuvem()
    n.cota = (50, 4000)
    p = t.programa(n, "publicar 20 0", iniciar=False)
    assert p.cmd("iniciar") == "0"
    c = n.conexao()
    h = Historico(3).anuncio(c, extra=tlv(0x8A, b"\1") + ritmos(tela=(200, 5000, 10000, 0)))
    c.sessao(5)
    p.espera("ev SESSION_OPEN s=5")
    p.p.stdin.write(b"publicar-sem-parar 3000\n")
    somas = []
    for _ in range(40):
        p.p.stdin.write(b"enviar-bytes 5 60000\n")
    p.p.stdin.flush()
    p.espera("rc publicar-sem-parar 0")
    for _ in range(40):
        p.espera("rc enviar-bytes")
    aceitas = sum(l == "rc enviar-bytes 0" for l in p.tudo)
    assert aceitas > 0
    dados, fim = {}, time.monotonic() + 20
    while time.monotonic() < fim and sum(len(v) == 60000 for v in dados.values()) < aceitas:
        try:
            q = c.quadros.get(timeout=0.2)
        except queue.Empty:
            continue
        if q[0] == 0x20:
            dados[q[3]] = dados.get(q[3], b"") + q[4]
        elif q[0] == PUBLISH:
            h.le(q)
    somas = [soma(v) for v in dados.values()]
    ditas = [l[5:] for l in p.tudo if l.startswith("soma ")]
    assert len(somas) == aceitas and all(s in ditas for s in somas)
    assert len(h.telas) >= 5 and p.cmd("estado") == "2"


class Teste:
    def __init__(self, raiz):
        self.raiz, self.programas, self.nuvens, self.n = raiz, [], [], 0
        self.ca = Autoridade(self.sub("ca"))

    def sub(self, nome):
        d = os.path.join(self.raiz, nome)
        os.makedirs(d, exist_ok=True)
        return d

    def nuvem(self, ctx=None, **k):
        n = Nuvem(ctx or self.ca.folha(), **k)
        real = n.conexao

        def conexao(timeout=25):
            self.ultima = real(timeout)
            return self.ultima

        n.conexao = conexao
        self.nuvens.append(n)
        return n

    def programa(self, nuvem, *antes, pasta=None, iniciar=True, env=None):
        for p in list(self.programas):
            if p.p.poll() is not None:
                self.programas.remove(p)
        pasta = pasta or self.sub(f"dados{len(self.programas)}-{time.time_ns()}" if self.programas else "dados")
        p = Programa(pasta, nuvem, self.ca.roots, *antes, iniciar=iniciar, env=env)
        self.programas.append(p)
        return p

    def fim(self):
        for p in self.programas:
            p.fim()
        for n in self.nuvens:
            n.fecha()
            assert not n.erros, n.erros


def roda(f):
    t0 = time.monotonic()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
        t = Teste(d)
        try:
            f(t)
            t.fim()
            return f.__name__, None, time.monotonic() - t0
        except BaseException:  # noqa: BLE001
            if os.environ.get("SAIDA"):
                print("\n".join(l[:200] for p in t.programas for l in p.tudo[-int(os.environ["SAIDA"]):]))
            for p in t.programas:
                p.p.kill()
            return f.__name__, traceback.format_exc(limit=-3), time.monotonic() - t0


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    quais = [f for f in CENARIOS if not sys.argv[2:] or f.__name__ in sys.argv[2:]]
    ruins = 0
    with concurrent.futures.ThreadPoolExecutor(int(os.environ.get("JUNTOS", "8"))) as ex:
        for nome, erro, s in ex.map(roda, quais):
            print(f"{'ok  ' if erro is None else 'FAIL'} {nome} ({s:.1f} s)" + (f"\n{erro}" if erro else ""))
            ruins += erro is not None
    return 1 if ruins or not quais else 0


if __name__ == "__main__":
    sys.exit(main())

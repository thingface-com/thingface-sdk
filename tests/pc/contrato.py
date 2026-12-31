"""The cloud's side of the binary contract (contrato-1.md) for the tests of the computer port: as little of a gateway as takes
the samples in their order and answers for them. The screens' messages come out as they went."""

import struct
import time

from nuvem import tlv, tlvs

TELA, AMOSTRA, COMPLETO, BLOCO = 1, 2, 4, 8
GUARDADO, DEPOIS, COTA, DONO, RECUSADO = 0, 1, 2, 3, 4
CONTRACT, PUBLISH, PUBLISH_ACK = 0x2F, 0x2D, 0x2E


def partes(m):
    """The parts of a message that is no block: marks, sample (number, when, values) or None, screen (version, number, body) or None."""
    assert m[0] & 0xF0 == 0xD0 and not m[0] & BLOCO, m.hex()
    at, amostra, tela = 1, None, None
    if m[0] & AMOSTRA:
        n, quando, tam = struct.unpack_from("<IIH", m, 1)
        amostra = (n, quando, m[11:11 + tam])
        at = 11 + tam
    if m[0] & TELA:
        v, n = struct.unpack_from("<HH", m, at)
        tela = (v, n, m[at + 4:])
    return m[0], amostra, tela


def bloco(m, tamanho):
    """A block: marks, series, generation, version and [(number, time, values)]. tamanho 0: samples of variable size."""
    assert m[0] & (0xF0 | BLOCO | AMOSTRA) == 0xDA, m.hex()
    serie, n, geracao, versao = struct.unpack_from("<IIIH", m, 1)
    hora = int.from_bytes(m[15:21], "little")
    periodo, quantas = struct.unpack_from("<IH", m, 21)
    at, out = 27, []
    for i in range(quantas):
        t = tamanho
        if not t:
            t = struct.unpack_from("<H", m, at)[0]
            at += 2
        out.append((n + i, hora + i * periodo if hora else 0, m[at:at + t]))
        at += t
    assert at == len(m), (at, len(m))
    return m[0], serie, geracao, versao, out


def ritmos(tela=(1000, 30000, 60000, 0), hist=(1000, 0, 0, 0), vivo=1):
    return tlv(0x89, struct.pack("<8IB", *tela, *hist, vivo))


class Historico:
    """What the cloud keeps of one device, across its connections."""

    def __init__(self, tamanho):
        self.tamanho = tamanho
        self.guardadas, self.repetidas, self.blocos, self.soltas = {}, 0, 0, 0
        self.telas = []  # the messages with a screen, as they came
        self.id, self.serie, self.base, self.recomeco = None, None, None, False

    def anuncio(self, c, resultado=0, extra=b"", timeout=10):
        """The CONTRACT of a connection, and the answer to it."""
        t = tlvs(c.espera(CONTRACT, timeout)[4])
        self.id = (struct.unpack_from("<H", t[0x85])[0], t[0x85][2:34].hex(), t[0x85][34:].decode())
        if 0x86 in t:
            self.serie, self.proxima, self.geracao, self.base = struct.unpack("<IIIQ", t[0x86])
            self.limites = struct.unpack("<HIH", t[0x87])
        c.manda(CONTRACT, tlv(0x88, bytes([resultado])) + extra)
        self.recomeco = False  # a loose sample is taken until a block; after a retry, only a block that starts again
        self.surdo = False
        return self

    def le(self, q):
        """A PUBLISH: what its samples are, as (series, number) with their time and values, kept already."""
        m = q[4]
        if m[0] & BLOCO:
            marcas, serie, _, versao, xs = bloco(m, self.tamanho)
            self.blocos += 1
            self.surdo = self.surdo and not marcas & TELA
        else:
            marcas, a, tela = partes(m)
            if tela:
                self.telas.append(m)
            if not a:
                return None
            serie, xs = self.serie, [(a[0], self.base + a[1], a[2])]
            versao = self.id[0]
            self.soltas += 1
        if self.surdo:
            return None
        for n, hora, valores in xs:
            self.repetidas += (serie, n) in self.guardadas
            self.guardadas.setdefault((serie, n), (hora, valores, versao))
        return serie, xs

    def confirma(self, c, serie, de, ate, resultado=GUARDADO, espera=0):
        self.surdo = self.surdo or resultado in (DEPOIS, COTA)
        c.manda(PUBLISH_ACK, tlv(0x8C, struct.pack("<BIII", resultado, serie, de, ate)) +
                (tlv(0x73, struct.pack("<I", espera)) if espera else b""))

    def atende(self, c, segundos, ate=None):
        """Takes what comes for so long (or until `ate()`), and confirms it all."""
        fim = time.monotonic() + segundos
        while time.monotonic() < fim and not (ate and ate()):
            try:
                q = c.quadros.get(timeout=0.1)
            except Exception:  # noqa: BLE001 (queue.Empty)
                continue
            if q[0] == PUBLISH:
                veio = self.le(q)
                if veio and veio[1]:
                    self.confirma(c, veio[0], veio[1][0][0], veio[1][-1][0])
        assert not ate or ate(), "não chegou a tempo"

    def buracos(self):
        """The numbers missing between the first and the last of each series."""
        out = {}
        for s in {k[0] for k in self.guardadas}:
            ns = sorted(n for r, n in self.guardadas if r == s)
            faltam = set(range(ns[0], ns[-1] + 1)) - set(ns)
            if faltam:
                out[s] = sorted(faltam)
        return out

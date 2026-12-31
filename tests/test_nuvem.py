#!/usr/bin/env python3
"""The cloud of the tests (tests/pc/nuvem.py) in what no program of the computer port exercises, because only a board does it:
a message in several WebSocket frames, and the signatures of who owns the device."""

import hashlib
import os
import socket
import struct
import sys
import types
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pc"))
from cryptography.hazmat.primitives import hashes, serialization  # noqa: E402
from cryptography.hazmat.primitives.asymmetric import ec, utils  # noqa: E402
from nuvem import Conexao, tlvs  # noqa: E402


def quadro(op, p, fin):
    m = os.urandom(4)
    h = bytes([(128 if fin else 0) | op]) + (bytes([128 | len(p)]) if len(p) < 126 else bytes([128 | 126]) + struct.pack(">H", len(p)))
    return h + m + bytes(b ^ m[i % 4] for i, b in enumerate(p))


class ANuvem(unittest.TestCase):
    def setUp(self):
        self.placa, s = socket.socketpair()
        self.placa.settimeout(5)
        s.settimeout(5)
        self.addCleanup(self.placa.close)
        self.addCleanup(s.close)
        self.nuvem = types.SimpleNamespace(dono=True, geracao=7, ping=30, pong=75, janela=65535, bundle=0, msgs=0, cota=None,
                                           posse=None, avisos=None)
        self.c = Conexao(self.nuvem, s)

    def test_a_message_in_pieces(self):
        inteira = os.urandom(2500)
        self.placa.sendall(quadro(2, inteira[:1024], False) + quadro(9, b"oi", True) + quadro(0, inteira[1024:2048], False) +
                           quadro(0, inteira[2048:], True) + quadro(2, b"outra", True))
        self.assertEqual(self.c._ws(), inteira)
        self.assertEqual(self.c._ws(), b"outra")
        self.assertEqual((self.c.pings, self.placa.recv(100)), (1, b"\x8a\x02oi"))

    def test_an_empty_first_piece(self):
        self.placa.sendall(quadro(2, b"", False) + quadro(0, b"tudo", True))
        self.assertEqual(self.c._ws(), b"tudo")

    def test_pieces_out_of_order(self):
        for quadros in (quadro(0, b"a", True), quadro(2, b"a", False) + quadro(2, b"b", True)):
            with self.subTest(quadros[0]):
                self.placa.sendall(quadros)
                with self.assertRaisesRegex(AssertionError, "fora de ordem"):
                    self.c._ws()

    def ack(self):
        self.c.ack()
        p = self.placa.recv(4096)
        return tlvs(p[(4 if p[1] == 126 else 2) + 8:])

    def test_who_owns_it_is_signed(self):
        ponto = lambda k: k.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)  # noqa: E731
        self.c.hello = {4: ponto(ec.generate_private_key(ec.SECP256R1()))}
        did, ger = hashlib.sha256(self.c.hello[4]).digest()[:16], struct.pack("<I", 7)
        t = self.ack()
        self.assertFalse({0x5F, 0x66} & set(t))  # with no key, as it was
        k = self.nuvem.posse = ec.generate_private_key(ec.SECP256R1())
        for dono, tipo, outro, dominio, antes in ((True, 0x5F, 0x66, b"devui.1/owner\0", b""), (False, 0x66, 0x5F, b"devui.1/unown\0", ger)):
            with self.subTest(dono=dono):
                self.nuvem.dono = dono
                t = self.ack()
                self.assertNotIn(outro, t)
                self.assertEqual((t[0x50], len(t[tipo])), (bytes([dono]), 72 + len(antes)))
                v = t[tipo][len(antes):]
                self.assertEqual((t[tipo][:len(antes)], v[:8]), (antes, hashlib.sha256(ponto(k)).digest()[:8]))
                sig = utils.encode_dss_signature(int.from_bytes(v[8:40], "big"), int.from_bytes(v[40:], "big"))
                k.public_key().verify(sig, dominio + did + ger, ec.ECDSA(hashes.SHA256()))


if __name__ == "__main__":
    unittest.main()

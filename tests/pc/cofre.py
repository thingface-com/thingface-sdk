"""The browser's side of the vault mode (spec devui-1 §13i): the initiator of Noise_XXpsk3_25519_AESGCM_SHA256, the check of
the attestation and the sealed messages, for tests/test_pc_sdk.py."""

import hashlib
import hmac
import struct

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

ALFABETO = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"


def psk_do_texto(t):
    n = 0
    t = t.replace("-", "")
    assert len(t) == 55
    for c in t:
        n = n << 5 | ALFABETO.index(c)
    assert n & 7 == 0
    b = (n >> 3).to_bytes(34, "big")
    assert hashlib.sha256(b[:32]).digest()[:2] == b[32:], "a conferência do texto"
    return b[:32]


def _gcm(k, n, ad, p, abre=False):
    nonce = b"\0\0\0\0" + struct.pack(">Q", n)
    return AESGCM(k).decrypt(nonce, p, ad) if abre else AESGCM(k).encrypt(nonce, p, ad)


class Aba:
    def __init__(self, did, psk, s=None):
        self.did, self.psk = did, psk
        self.s = s or X25519PrivateKey.generate()
        self.h = self.ck = hashlib.sha256(b"Noise_XXpsk3_25519_AESGCM_SHA256").digest() \
            if len(b"Noise_XXpsk3_25519_AESGCM_SHA256") > 32 else b"Noise_XXpsk3_25519_AESGCM_SHA256"
        self.k, self.n = None, 0
        self._hash(b"devui.1/vault\0" + did)
        self.tx = 0

    def _hash(self, d):
        self.h = hashlib.sha256(self.h + d).digest()

    def _hkdf(self, ikm, n):
        t, out, ult = hmac.digest(self.ck, ikm, "sha256"), [], b""
        for i in range(1, n + 1):
            ult = hmac.digest(t, ult + bytes([i]), "sha256")
            out.append(ult)
        return out

    def _key(self, ikm):
        self.ck, self.k = self._hkdf(ikm, 2)
        self.n = 0

    def _enc(self, p, abre=False):
        c = _gcm(self.k, self.n, self.h, p, abre)
        self.n += 1
        self._hash(p if abre else c)
        return c

    @staticmethod
    def _pub(k):
        return k.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)

    def hs1(self):
        self.e = X25519PrivateKey.generate()
        p = self._pub(self.e)
        self._hash(p)
        self._key(p)
        return b"\x01" + p + self._enc(b"")

    def hs2_hs3(self, m):
        assert m[0] == 2 and len(m) == 226, m[:2]
        re = m[1:33]
        self._hash(re)
        self._key(re)
        self._key(self.e.exchange(X25519PublicKey.from_public_bytes(re)))
        rs = self._enc(m[33:81], True)
        self._key(self.e.exchange(X25519PublicKey.from_public_bytes(rs)))
        atesta = self._enc(m[81:], True)
        pub, sig = atesta[:65], atesta[65:]
        assert hashlib.sha256(pub).digest()[:16] == self.did, "a atestação é de outro dispositivo"
        ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), pub).verify(
            utils.encode_dss_signature(int.from_bytes(sig[:32], "big"), int.from_bytes(sig[32:], "big")),
            b"devui.1/vault-key\0" + self.did + rs, ec.ECDSA(hashes.SHA256()))
        s = self._enc(self._pub(self.s))
        self._key(self.s.exchange(X25519PublicKey.from_public_bytes(re)))
        self.ck, t, self.k = self._hkdf(self.psk, 3)
        self.n = 0
        self._hash(t)
        out = b"\x03" + s + self._enc(b"")
        self.vai, self.vem = self._hkdf(b"", 2)
        return out

    def sela(self, dados, iflags=4, flags=0):
        n, self.tx = self.tx, self.tx + 1
        return b"\x04" + struct.pack("<Q", n) + _gcm(self.vai, n, bytes([flags & 0x60]), bytes([iflags]) + dados)

    def abre(self, env, flags=0):
        assert env[0] == 4, env[:2]
        p = _gcm(self.vem, struct.unpack("<Q", env[1:9])[0], bytes([flags & 0x60]), env[9:], True)
        return p[0], p[1:]

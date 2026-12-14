#!/usr/bin/env python3
"""The signature of a bundle for `devui publish` (F3 T4.2; devui.1 spec, thingface-hub §13c.3; the server's
thingface-server-cs ThingFace.Formats/BundleSignature.cs): Ed25519 (RFC 8032) in pure Python, with the standard
library only, as the rest of the CLI.

What is signed: the message "devui.1/bundle\\0" (15 bytes) || SHA-256 of the DVU1 container (32) || SHA-256 of the
canonical manifest (32). The manifest names the container (container_sha256) and the product (the project_key), so the
signature covers both. As it travels, a signature is 72 bytes: the key's fingerprint (the first 8 bytes of the SHA-256
of its 32-byte public key) and the 64 bytes of Ed25519.

The private key is a PKCS#8 PEM file (`-----BEGIN PRIVATE KEY-----`), the same `openssl genpkey -algorithm ed25519`
writes; `devui keygen` makes one. It stays on the maker's machine: only the public key goes to the console.

The arithmetic follows RFC 8032 §5.1 and §6 and is checked against its test vectors (tests/test_devui_cli.py). It is
not constant-time: big Python integers leak timing to whoever measures the signing process on the same machine. The
signing runs once per publication, on the maker's own machine or CI, never as a service.
"""

import base64
import hashlib
import os

CONTEXT = b"devui.1/bundle\0"
SIG_LEN = 8 + 64
PKCS8_PREFIX = bytes.fromhex("302e020100300506032b657004220420")
SPKI_PREFIX = bytes.fromhex("302a300506032b6570032100")

_p = 2 ** 255 - 19
_L = 2 ** 252 + 27742317777372353535851937790883648493
_d = (-121665 * pow(121666, _p - 2, _p)) % _p
_SQRT_M1 = pow(2, (_p - 1) // 4, _p)


class SignKeyError(Exception):
    """A key file that is not an Ed25519 private key."""


def _add(P, Q):
    x1, y1, z1, t1 = P
    x2, y2, z2, t2 = Q
    a = (y1 - x1) * (y2 - x2) % _p
    b = (y1 + x1) * (y2 + x2) % _p
    c = 2 * t1 * t2 * _d % _p
    d = 2 * z1 * z2 % _p
    e, f, g, h = b - a, d - c, d + c, b + a
    return (e * f % _p, g * h % _p, f * g % _p, e * h % _p)


def _mul(s, P):
    Q = (0, 1, 1, 0)
    while s > 0:
        if s & 1:
            Q = _add(Q, P)
        P = _add(P, P)
        s >>= 1
    return Q


def _recover_x(y, sign):
    x2 = (y * y - 1) * pow(_d * y * y + 1, _p - 2, _p) % _p
    if x2 == 0:
        return None if sign else 0
    x = pow(x2, (_p + 3) // 8, _p)
    if (x * x - x2) % _p != 0:
        x = x * _SQRT_M1 % _p
    if (x * x - x2) % _p != 0:
        return None
    if (x & 1) != sign:
        x = _p - x
    return x


_gy = 4 * pow(5, _p - 2, _p) % _p
_gx = _recover_x(_gy, 0)
_G = (_gx, _gy, 1, _gx * _gy % _p)


def _compress(P):
    x, y, z, _ = P
    zi = pow(z, _p - 2, _p)
    x, y = x * zi % _p, y * zi % _p
    return int.to_bytes(y | ((x & 1) << 255), 32, "little")


def _decompress(s):
    if len(s) != 32:
        return None
    y = int.from_bytes(s, "little")
    sign = y >> 255
    y &= (1 << 255) - 1
    if y >= _p:
        return None
    x = _recover_x(y, sign)
    if x is None:
        return None
    return (x, y, 1, x * y % _p)


def _h(*parts):
    return int.from_bytes(hashlib.sha512(b"".join(parts)).digest(), "little")


def _expand(seed):
    h = hashlib.sha512(seed).digest()
    a = int.from_bytes(h[:32], "little")
    a &= (1 << 254) - 8
    a |= 1 << 254
    return a, h[32:]


def public_key(seed):
    """The 32 bytes of the public key of a 32-byte seed."""
    a, _ = _expand(seed)
    return _compress(_mul(a, _G))


def sign(seed, msg):
    """The Ed25519 signature (64 bytes) of msg (RFC 8032 §5.1.6)."""
    a, prefix = _expand(seed)
    A = _compress(_mul(a, _G))
    r = _h(prefix, msg) % _L
    R = _compress(_mul(r, _G))
    k = _h(R, A, msg) % _L
    s = (r + k * a) % _L
    return R + int.to_bytes(s, 32, "little")


def verify(public, msg, sig):
    """Whether sig is public's signature of msg (RFC 8032 §5.1.7): the CLI checks its own before sending."""
    if len(public) != 32 or len(sig) != 64:
        return False
    A = _decompress(public)
    R = _decompress(sig[:32])
    s = int.from_bytes(sig[32:], "little")
    if A is None or R is None or s >= _L:
        return False
    k = _h(sig[:32], public, msg) % _L
    left = _mul(s, _G)
    right = _add(R, _mul(k, A))
    return _compress(left) == _compress(right)


def fingerprint(public):
    """The first 8 bytes of the SHA-256 of the public key: how a signature names its key (16 hex digits)."""
    return hashlib.sha256(public).digest()[:8]


def message(container_sha256, manifest_sha256):
    return CONTEXT + container_sha256 + manifest_sha256


def bundle_signature(seed, container, manifest):
    """The 72 bytes that travel: fingerprint || Ed25519 of the message of the container and the manifest."""
    sig = sign(seed, message(hashlib.sha256(container).digest(), hashlib.sha256(manifest).digest()))
    return fingerprint(public_key(seed)) + sig


def _pem(label, der):
    b64 = base64.b64encode(der).decode("ascii")
    lines = [b64[i:i + 64] for i in range(0, len(b64), 64)]
    return f"-----BEGIN {label}-----\n" + "\n".join(lines) + f"\n-----END {label}-----\n"


def private_pem(seed):
    return _pem("PRIVATE KEY", PKCS8_PREFIX + seed)


def public_pem(public):
    return _pem("PUBLIC KEY", SPKI_PREFIX + public)


def public_b64(public):
    return base64.b64encode(public).decode("ascii")


def read_private(text):
    """The 32-byte seed of a PKCS#8 PEM of an Ed25519 key; SignKeyError otherwise (the text never goes in the message)."""
    t = text.strip()
    head, tail = "-----BEGIN PRIVATE KEY-----", "-----END PRIVATE KEY-----"
    if not (t.startswith(head) and t.endswith(tail)):
        raise SignKeyError("não é uma chave privada PEM (-----BEGIN PRIVATE KEY-----); uma chave cifrada "
                        "(ENCRYPTED PRIVATE KEY) não é lida")
    try:
        der = base64.b64decode("".join(t[len(head):-len(tail)].split()), validate=True)
    except ValueError:
        raise SignKeyError("o PEM da chave privada não é base64")
    if len(der) != len(PKCS8_PREFIX) + 32 or not der.startswith(PKCS8_PREFIX):
        raise SignKeyError("a chave privada não é Ed25519 (openssl genpkey -algorithm ed25519)")
    return der[len(PKCS8_PREFIX):]


def new_seed():
    return os.urandom(32)

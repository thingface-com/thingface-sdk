#!/usr/bin/env python3
"""The trust profiles of the ESP-IDF port (F1 T2.10, T2.11; scope §6.5, §10.4, §10.5, D6, D25): the roots and the
order keys a firmware carries, checked when the build is configured and found again in the image after the link.

    python tools/devui_trust.py configure --profile release --release-dir DIR --pins FILE --nonprod FILE --out DIR
    python tools/devui_trust.py configure --profile dev --staging-roots FILE [--test-roots FILE] [--order-keys DIR]
                                          --pins FILE --nonprod FILE --out DIR
    python tools/devui_trust.py configure --profile endpoint --roots FILE [--order-keys DIR]
                                          [--pins FILE --nonprod FILE] --out DIR
    python tools/devui_trust.py check-bin --profile P --expect FILE [--pins FILE] <app.bin>

Profiles (the Kconfig choice DEVUI_TRUST of ports/esp-idf/devui):
  release   a product, also while it is being developed (§6.5): gw.thingface.com and the production roots only. DIR
            holds what the ceremony (TM.8, thingface-ceremony) writes: roots.pem (the active root first, then the
            backup) and order-active.pub.pem, order-backup.pub.pem, order-continuity.pub.pem. Each must be the one the
            SDK pins in trust/production.sha256 (the hashes of the ceremony's record: for each root, the
            certificate's SHA-256 and its key's; for each order key, the SHA-256 of its 65-byte point). The ceremony was on 19/11/2026 (TM.8): the
            SDK carries its files in trust/release.
  dev       the service's own builds (the SDK's and the test): the staging roots of the SDK plus, optionally, the
            roots of the test environment; never a pinned production root or order key (§10.4).
  endpoint  test or self-host (CONFIG_DEVUI_ENDPOINT_TEST): another endpoint and the roots of its file. With --pins, a
            root of the file pinned as production makes it a release: then only with the pinned order keys and owner
            key (pinned_problems, the same rule as tools/pack_arduino.py's package).

How a release build tells a test or staging root (the choice of T2.10): by the allowlist, never by the absence of a
mark. A root or an order key is production only when its hash is pinned in the SDK; any other is refused, a test CA
made a minute ago included (no list of known test roots can name it). On top of it, for a clear message, a known
non-production fingerprint (trust/nonproduction.sha256: the staging roots) or a subject that says TEST, STAGING or
THROWAWAY is named as such.

configure writes <out>/devui_trust_gen.h (the roots as PEM and the three order keys as 65-byte points, each block after
a 16-byte magic, so check-bin can find them in the image) and <out>/devui_trust_expect.json. check-bin finds both
blocks in the image that goes to the flash and checks them by hash: in release, against the pins themselves.

The owner keys (F3 T4.6, spec §13c.7): owner.pub.pem and, optional, owner-next.pub.pem, in the folder of the order keys
(dev: the SDK's staging ones; endpoint: --order-keys) or in the release folder, each pinned there as owner and
owner-next. They are the cloud api's keys that sign the ownership generation; a firmware without them keeps the F2's
rule (unsigned). A third block (devui.trust.own) carries them, and check-bin finds it too. The release must carry
owner.pub.pem, pinned as owner (answer 24 of 26/10): without it, the configure and check-bin refuse; only dev and
endpoint may go without (endpoint only with roots that are not the production's).

Exit: 0 accepted; 1 refused (one line per problem); 2 usage. Standard library only (the IDF's Python, CI, the VM)."""

import argparse
import base64
import hashlib
import json
import os
import re
import struct
import sys

ROLES_ROOTS = ["root-active", "root-backup"]
# each root is pinned twice: the SHA-256 of its certificate and of its key's 65-byte point (the cert_sha256 and the
# public_key_sha256 of the ceremony's record). mbedTLS takes a trust anchor by its name and key, never checking its own
# signature, so another certificate with the same key would act as the same root: the key's pin names it too.
ROOT_KEY = {r: f"{r}-key" for r in ROLES_ROOTS}
ROLES_KEYS = ["order-active", "order-backup", "order-continuity"]
ROLES_OWNER = ["owner", "owner-next"]  # F3 T4.6: the current (required in release) and the next owner key of the api
PIN_NAMES = ROLES_ROOTS + [ROOT_KEY[r] for r in ROLES_ROOTS] + ROLES_KEYS + ROLES_OWNER
OWNER_FILES = {r: f"{r}.pub.pem" for r in ROLES_OWNER}
KEY_FILES = {r: f"{r}.pub.pem" for r in ROLES_KEYS}  # the names thingface-ceremony writes
MAGIC_ROOTS = b"devui.trust.rts\0"
MAGIC_KEYS = b"devui.trust.ord\0"
MAGIC_OWNER = b"devui.trust.own\0"
MARK = re.compile(r"\b(test|staging|throwaway)\b", re.I)

# P-256 (SEC 2, FIPS 186-4): y^2 = x^3 - 3x + b over GF(p)
P256_P = 2**256 - 2**224 + 2**192 + 2**96 - 1
P256_B = 0x5AC635D8AA3A93E7B3EBBD55769886BC651D06B0CC53B0F63BCE3C3E27D2604B
OID_EC_PUBKEY = bytes.fromhex("2a8648ce3d0201")
OID_P256 = bytes.fromhex("2a8648ce3d030107")
OID_CN = bytes.fromhex("550403")
OID_O = bytes.fromhex("55040a")


class Refused(Exception):
    pass


# ------------------------------------------------------------------------------------------------- DER, PEM, P-256

def der(b, i=0):
    """One TLV at i: (tag, value, end). DER only: a definite length in its shortest form. mbedTLS also reads a longer
    form, so the same certificate could come in bytes with another hash (and past the refusal of a pinned root)."""
    if i + 2 > len(b):
        raise ValueError("DER truncado")
    tag, n = b[i], b[i + 1]
    i += 2
    if n & 0x80:
        k = n & 0x7F
        if k == 0 or k > 4 or i + k > len(b):
            raise ValueError("comprimento DER inválido")
        n = int.from_bytes(b[i:i + k], "big")
        if n < 0x80 or b[i] == 0:
            raise ValueError("comprimento fora da forma DER (não é o mais curto)")
        i += k
    if i + n > len(b):
        raise ValueError("DER truncado")
    return tag, b[i:i + n], i + n


def children(b):
    out, i = [], 0
    while i < len(b):
        tag, val, end = der(b, i)
        out.append((tag, val, b[i:end]))
        i = end
    return out


def pem_blocks(text):
    """[(label, der bytes)]; text outside the blocks is ignored (comments)."""
    out = []
    for m in re.finditer(r"-----BEGIN ([A-Z0-9 ]+)-----(.*?)-----END \1-----", text, re.S):
        try:
            out.append((m.group(1), base64.b64decode("".join(m.group(2).split()), validate=True)))
        except ValueError as e:
            raise Refused(f"bloco PEM {m.group(1)} ilegível: {e}")
    return out


def to_pem(label, data):
    b64 = base64.b64encode(data).decode()
    return f"-----BEGIN {label}-----\n" + "".join(b64[i:i + 64] + "\n" for i in range(0, len(b64), 64)) + \
        f"-----END {label}-----\n"


def whole(b):
    """The one TLV that is all of b: (tag, value); bytes after it are refused (mbedTLS would ignore them)."""
    tag, val, end = der(b)
    if end != len(b):
        raise ValueError(f"{len(b) - end} byte(s) depois da estrutura DER")
    return tag, val


def p256_point(spki):
    """The 65-byte uncompressed point of a SubjectPublicKeyInfo, or a Refused saying why it is not P-256."""
    tag, val = whole(spki)
    if tag != 0x30:
        raise Refused("chave pública: não é uma SubjectPublicKeyInfo")
    alg, bits = children(val)[:2]
    oids = [v for t, v, _ in children(alg[1]) if t == 0x06]
    if oids[:1] != [OID_EC_PUBKEY] or oids[1:2] != [OID_P256]:
        raise Refused("chave pública: não é ECDSA P-256")
    if bits[0] != 0x03 or len(bits[1]) != 66 or bits[1][0] != 0 or bits[1][1] != 0x04:
        raise Refused("chave pública: o ponto não tem 65 bytes descomprimidos")
    point = bits[1][1:]
    x, y = int.from_bytes(point[1:33], "big"), int.from_bytes(point[33:], "big")
    if x >= P256_P or y >= P256_P or (y * y - (x * x * x - 3 * x + P256_B)) % P256_P != 0:
        raise Refused("chave pública: o ponto não está na curva P-256")
    return point


def name_text(name_der):
    parts = []
    for _, rdn, _ in children(name_der):
        for _, atv, _ in children(rdn):
            oid, value = children(atv)[:2]
            label = {OID_O: "O", OID_CN: "CN"}.get(oid[1])
            if label:
                parts.append(f"{label}={value[1].decode('utf-8', 'replace')}")
    return ", ".join(parts) or "(sem O nem CN)"


class Cert:
    def __init__(self, data):
        self.der = data
        self.sha256 = hashlib.sha256(data).hexdigest()
        try:
            tbs = children(children(whole(data)[1])[0][1])
            if tbs and tbs[0][0] == 0xA0:  # [0] version
                tbs = tbs[1:]
            # serial, signature, issuer, validity, subject, subjectPublicKeyInfo
            self.issuer, self.subject_der, spki = tbs[2][2], tbs[4][2], tbs[5][2]
        except (ValueError, IndexError):
            raise Refused(f"certificado ilegível (sha256 {self.sha256})")
        self.subject = name_text(tbs[4][1])
        self.self_issued = self.issuer == self.subject_der
        try:
            self.point, self.why_not_p256 = p256_point(spki), None
        except (Refused, ValueError, IndexError) as e:
            self.point, self.why_not_p256 = None, str(e)


def load_certs(path, what, p256=False):
    """The certificates of a PEM file; p256: each must have a P-256 key (D6: the roots of the service)."""
    if not os.path.isfile(path):
        raise Refused(f"{what}: {path} não existe")
    with open(path, encoding="utf-8", errors="replace") as f:
        blocks = pem_blocks(f.read())
    other = sorted({label for label, _ in blocks if label != "CERTIFICATE"})
    if other:
        raise Refused(f"{what}: {path} tem blocos que não são certificados ({', '.join(other)})")
    if not blocks:
        raise Refused(f"{what}: {path} não tem nenhum certificado")
    certs = [Cert(d) for _, d in blocks]
    for c in certs:
        if p256 and c.point is None:
            raise Refused(f"{what}: {c.subject} ({c.sha256}): {c.why_not_p256}")
    return certs


def load_key(path, what):
    if not os.path.isfile(path):
        raise Refused(f"{what}: {path} não existe")
    with open(path, encoding="utf-8", errors="replace") as f:
        blocks = pem_blocks(f.read())
    if [label for label, _ in blocks] != ["PUBLIC KEY"]:
        raise Refused(f"{what}: {path} devia ter uma PUBLIC KEY e só ela")
    try:
        return p256_point(blocks[0][1])
    except ValueError as e:
        raise Refused(f"{what}: {path}: {e}")
    except Refused as e:
        raise Refused(f"{what}: {path}: {e}")


def load_hashes(path):
    """name -> sha256 hex from '<name> <64 hex>' lines ('#' starts a comment)."""
    out = {}
    if path is None:
        return out
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            parts = line.split()
            if len(parts) != 2 or not re.fullmatch(r"[0-9a-f]{64}", parts[1]):
                raise Refused(f"{path}:{n}: esperava '<nome> <sha256 em hexa minúsculo>'")
            if parts[0] in out:
                raise Refused(f"{path}:{n}: {parts[0]} repetido")
            out[parts[0]] = parts[1]
    return out


def key_hash(point):
    return hashlib.sha256(point).hexdigest()


def root_key_hash(c):
    """The SHA-256 of a root's P-256 point; None for another key (a self-host's root may be P-384)."""
    return key_hash(c.point) if c.point is not None else None


# ------------------------------------------------------------------------------------------------- the profiles

def nonprod_note(h, subject, nonprod):
    known = [n for n, v in nonprod.items() if v == h]
    if known:
        return f" (é a {known[0]}, impressão conhecida de fora da produção)"
    if subject and MARK.search(subject):
        return f" (o titular diz que não é de produção: {subject})"
    return ""


def release(a, pins, nonprod):
    problems = []
    roots_path = os.path.join(a.release_dir, "roots.pem")
    missing = [p for p in [roots_path] + [os.path.join(a.release_dir, f) for f in KEY_FILES.values()]
               if not os.path.isfile(p)]
    if missing:
        raise Refused("build de release sem os arquivos públicos da produção: falta " + ", ".join(missing) + ". "
                      "Eles saem da cerimônia (TM.8); até ela, o build de release falha de propósito. Para teste, "
                      "CONFIG_DEVUI_TRUST_DEV; para teste ou self-host, CONFIG_DEVUI_ENDPOINT_TEST")
    owner_path = os.path.join(a.release_dir, OWNER_FILES["owner"])
    if not os.path.isfile(owner_path):
        # answer 24 of 26/10 (F3 T4.6): without it the board would take any ownership generation unsigned (§13c.7)
        raise Refused(f"build de release sem a chave de posse: falta {owner_path}, a chave pública da api que assina a "
                      "geração da posse (OWNER_SIG, §13c.7). Sem ela, a placa aceitaria uma troca de dono forjada; o "
                      "release a exige, e só o perfil dev (ou o endpoint de teste) fica sem. Ela sai do arquivo "
                      "[owner_sig] key_file do servidor (a pública) e é fixada como owner em production.sha256")
    if not any(r in pins for r in PIN_NAMES):
        problems.append(f"o SDK não fixa nenhuma impressão de produção ({a.pins} vazio): a cerimônia (TM.8) as grava "
                        "ali; até ela, o build de release falha de propósito")
    for r in PIN_NAMES:
        if pins and r not in pins and r != "owner-next":  # owner-next only when there is one
            problems.append(f"{a.pins}: falta {r}")
    certs = load_certs(roots_path, "raízes de produção", p256=True)
    if len(certs) != 2:
        problems.append(f"{roots_path}: {len(certs)} certificado(s); o release leva as duas raízes, a ativa primeiro "
                        "e a de reserva (D6)")
    for role, c in zip(ROLES_ROOTS, certs):
        note = nonprod_note(c.sha256, c.subject, nonprod)
        if not c.self_issued:
            problems.append(f"{role} ({c.subject}): não é uma raiz (o emissor não é o titular)")
        if note or c.sha256 != pins.get(role):
            problems.append(f"{role} ({c.subject}, sha256 {c.sha256}): não é a raiz de produção fixada no SDK"
                            + (f" ({pins[role]})" if role in pins else "") + note)
        kh, kpin = key_hash(c.point), ROOT_KEY[role]
        if kh != pins.get(kpin):
            problems.append(f"{role} ({c.subject}, sha256 do ponto da chave {kh}): não é a chave da raiz de produção "
                            f"fixada no SDK ({kpin}" + (f" {pins[kpin]})" if kpin in pins else ")"))
    keys = []
    for role in ROLES_KEYS:
        p = load_key(os.path.join(a.release_dir, KEY_FILES[role]), f"chave de ordens {role}")
        h = key_hash(p)
        note = nonprod_note(h, None, nonprod)
        if note or h != pins.get(role):
            problems.append(f"{role} (sha256 do ponto {h}): não é a chave de ordens de produção fixada no SDK"
                            + (f" ({pins[role]})" if role in pins else "") + note)
        keys.append(p)
    owners = owner_keys_dir(a.release_dir)
    for role, p in zip(ROLES_OWNER, owners):
        if key_hash(p) != pins.get(role):
            problems.append(f"{role} (sha256 do ponto {key_hash(p)}): não é a chave de posse de produção fixada no SDK"
                            + (f" ({pins[role]})" if role in pins else ""))
    problems += distinct(certs, keys, owners)
    return problems, certs, keys, owners


def owner_keys_dir(d):
    """The owner keys of a folder (F3 T4.6): owner.pub.pem, then owner-next.pub.pem only with it; none: []."""
    if d is None or not os.path.isfile(os.path.join(d, OWNER_FILES["owner"])):
        return []
    out = [load_key(os.path.join(d, OWNER_FILES["owner"]), "chave de posse owner")]
    nxt = os.path.join(d, OWNER_FILES["owner-next"])
    if os.path.isfile(nxt):
        out.append(load_key(nxt, "chave de posse owner-next"))
    return out


def distinct(certs, keys, owners=()):
    out = []
    if len({c.sha256 for c in certs}) != len(certs):
        out.append("raiz repetida")
    if len(set(keys)) != len(keys):
        out.append("chave de ordens repetida: as três são chaves diferentes, cada uma no seu token (§10.5)")
    if set(keys) & {c.point for c in certs if c.point is not None}:
        out.append("uma chave de ordens é a chave de uma raiz: as de ordens são separadas das da CA (§10.5)")
    if len(set(owners)) != len(owners):
        out.append("chave de posse repetida: a próxima é outra chave")
    if set(owners) & (set(keys) | {c.point for c in certs if c.point is not None}):
        out.append("uma chave de posse é uma chave de ordens ou de uma raiz: a de posse é só da api (§13c.7)")
    return out


def order_keys_dir(d):
    if d is None:
        return []
    return [load_key(os.path.join(d, KEY_FILES[r]), f"chave de ordens {r}") for r in ROLES_KEYS]


def dev(a, pins, nonprod):
    problems = []
    staging = load_certs(a.staging_roots, "raízes de staging do SDK", p256=True)
    test = load_certs(a.test_roots, "raízes de teste (CONFIG_DEVUI_DEV_TEST_ROOTS)") if a.test_roots else []
    certs, seen = [], set()
    for c in staging + test:  # the test file may repeat a staging root (the test main/ca.pem did)
        if c.sha256 not in seen:
            seen.add(c.sha256)
            certs.append(c)
    keys = order_keys_dir(a.order_keys)
    prod = {v: n for n, v in pins.items()}
    for c in certs:
        if c.sha256 in prod:
            problems.append(f"{c.subject} (sha256 {c.sha256}) é a {prod[c.sha256]} de produção: o build de "
                            "desenvolvimento confia só nas raízes de teste e de staging (§10.4)")
        if c.point is not None and key_hash(c.point) in prod:
            problems.append(f"{c.subject} tem a chave {prod[key_hash(c.point)]} de produção (outro certificado com a "
                            "mesma chave age como a mesma raiz): fora do build de desenvolvimento (§10.4)")
    for r, p in zip(ROLES_KEYS, keys):
        if key_hash(p) in prod:
            problems.append(f"{r} é a {prod[key_hash(p)]} de produção: fora do build de release (§10.4)")
    # the owner key is the cloud api's (§13c.7), not a trust anchor: the development build talks to gw.thingface.com,
    # whose api signs with the production one (TM.8, 19/11: the same key the SDK always carried in trust/staging), so
    # it may carry it; only the roots and the order keys of production stay out of it
    owners = owner_keys_dir(a.order_keys)
    problems += distinct(certs, keys, owners)
    return problems, certs, keys, owners


def pinned_problems(certs, keys, owners, pins, nonprod):
    """Roots pinned as production (the ceremony's, in pins) are a release whatever the profile that carries them (the
    endpoint, or the Arduino package): they go only with the pinned order keys, and with the pinned owner key (F3
    T4.6, answer 24 of 26/10), never without one, never another. Other roots: nothing."""
    pinned = set(pins.values())
    if not any(c.sha256 in pinned or root_key_hash(c) in pinned for c in certs):
        return []
    out = []
    for role, k in zip(ROLES_KEYS, keys):
        h = key_hash(k)
        if pins.get(role) != h:
            out.append(f"chave de ordens {role} (sha256 do ponto {h}) não é a de produção fixada no SDK, com raízes "
                       "de produção: a placa aceitaria na produção ordens assinadas por ela"
                       + nonprod_note(h, None, nonprod))
    if len(keys) != 3:
        out.append("raízes de produção sem as três chaves de ordens de produção")
    if not owners:
        out.append("raízes de produção sem a chave de posse de produção (owner.pub.pem, §13c.7)")
    for role, k in zip(ROLES_OWNER, owners):
        h = key_hash(k)
        if pins.get(role) != h:
            out.append(f"chave de posse {role} (sha256 do ponto {h}) não é a de produção fixada no SDK, com raízes "
                       "de produção: a placa aceitaria na produção uma troca de dono assinada por ela"
                       + nonprod_note(h, None, nonprod))
    return out


def endpoint(a, pins, nonprod):
    certs = load_certs(a.roots, "raízes do endpoint (CONFIG_DEVUI_ENDPOINT_ROOTS)")
    keys = order_keys_dir(a.order_keys)
    owners = owner_keys_dir(a.order_keys)
    # the endpoint with the production's roots is a release: the same keys as one (answer 24 of 26/10)
    return distinct([], keys, owners) + pinned_problems(certs, keys, owners, pins, nonprod), certs, keys, owners


# ------------------------------------------------------------------------------------------------- output

def c_string(text):
    lines = text.splitlines(keepends=True)
    return "\n".join('        "' + ln.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'
                     for ln in lines)


def c_bytes(b):
    return ", ".join(f"0x{x:02x}" for x in b)


KCONFIG = {"release": "CONFIG_DEVUI_TRUST_RELEASE", "dev": "CONFIG_DEVUI_TRUST_DEV",
           "endpoint": "CONFIG_DEVUI_ENDPOINT_TEST"}


def header(profile, certs, keys, owners=()):
    pem = "".join(to_pem("CERTIFICATE", c.der) for c in certs)
    rows = [c_bytes(k) for k in keys] + [c_bytes(bytes(65))] * (3 - len(keys))
    orows = [c_bytes(k) for k in owners] + [c_bytes(bytes(65))] * (2 - len(owners))
    lines = [
        f"/* @generated by tools/devui_trust.py: the trust of the profile {profile} (F1 T2.10, T2.11). Do not edit. */",
        "#pragma once",
        "/* the sdkconfig.h of the code that includes this must have the profile it was written for: a CMake that saw",
        " * another profile than the C (a stale header, a variable set by hand) does not compile */",
        f"#ifndef {KCONFIG[profile]}",
        f'#error "devui_trust_gen.h was written for the trust profile {profile}, not the one of this sdkconfig"',
        "#endif",
        "#include <stdint.h>",
        f'#define DEVUI_TRUST_PROFILE_NAME "{profile}"',
        f"#define DEVUI_TRUST_ROOTS_N {len(certs)}",
        "/* the roots, PEM, after a magic that tools/devui_trust.py check-bin finds in the image */",
        "static const struct {",
        "    char magic[16];",
        "    uint32_t len; /* bytes of pem, without its NUL */",
        f"    char pem[{len(pem) + 1}];",
        "} devui_trust_roots __attribute__((used, aligned(4))) = {",
        '    "devui.trust.rts", ' + str(len(pem)) + ",",
        c_string(pem),
        "};",
        "/* the order keys of scope §10.5 (active, backup, continuity), uncompressed P-256 points; count 0: none */",
        "static const struct {",
        "    char magic[16];",
        "    uint32_t count;",
        "    uint8_t keys[3][65];",
        "} devui_order_keys __attribute__((used, aligned(4))) = {",
        f'    "devui.trust.ord", {len(keys)},',
        "    {" + ",\n     ".join("{" + r + "}" for r in rows) + "}",
        "};",
        "/* the owner keys of spec §13c.7 (the current and the next), uncompressed P-256 points; count 0: none, and the",
        " * ownership generation goes unchecked, as in the F2 */",
        "static const struct {",
        "    char magic[16];",
        "    uint32_t count;",
        "    uint8_t keys[2][65];",
        "} devui_owner_keys __attribute__((used, aligned(4))) = {",
        f'    "devui.trust.own", {len(owners)},',
        "    {" + ",\n     ".join("{" + r + "}" for r in orows) + "}",
        "};",
        "",
    ]
    return "\n".join(lines)


def write_if_changed(path, text):
    try:
        with open(path, encoding="utf-8", newline="") as f:
            if f.read() == text:
                return
    except OSError:
        pass
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def configure(a):
    pins = load_hashes(a.pins)
    nonprod = load_hashes(a.nonprod)
    unknown = sorted(set(pins) - set(PIN_NAMES))
    if unknown:
        raise Refused(f"{a.pins}: nomes desconhecidos {unknown}; esperava {PIN_NAMES}")
    problems, certs, keys, owners = {"release": release, "dev": dev, "endpoint": endpoint}[a.profile](a, pins, nonprod)
    if problems:
        raise Refused("\n".join(problems))
    os.makedirs(a.out, exist_ok=True)
    write_if_changed(os.path.join(a.out, "devui_trust_gen.h"), header(a.profile, certs, keys, owners))
    expect = {"profile": a.profile, "roots": [c.sha256 for c in certs], "root_keys": [root_key_hash(c) for c in certs],
              "order_keys": [key_hash(k) for k in keys], "owner_keys": [key_hash(k) for k in owners]}
    write_if_changed(os.path.join(a.out, "devui_trust_expect.json"), json.dumps(expect, indent=1) + "\n")
    print(f"devui: confiança {a.profile}: {len(certs)} raiz(es) "
          + ", ".join(f"{c.subject} {c.sha256[:16]}" for c in certs)
          + f"; {len(keys)} chave(s) de ordens" + ("".join(f", {key_hash(k)[:16]}" for k in keys))
          + f"; {len(owners)} chave(s) de posse" + ("".join(f", {key_hash(k)[:16]}" for k in owners)))


# ------------------------------------------------------------------------------------------------- check-bin

def find_block(data, magic, what):
    at = [m.start() for m in re.finditer(re.escape(magic), data)]
    if len(at) != 1:
        raise Refused(f"{what}: {len(at)} blocos {magic[:-1].decode()} na imagem; esperava 1")
    return at[0] + len(magic)


def check_bin(a):
    with open(a.expect, encoding="utf-8") as f:
        expect = json.load(f)
    with open(a.bin, "rb") as f:
        data = f.read()
    i = find_block(data, MAGIC_ROOTS, a.bin)
    (n,) = struct.unpack_from("<I", data, i)
    pem = data[i + 4:i + 4 + n].decode("ascii", "replace")
    certs = [Cert(d) for label, d in pem_blocks(pem) if label == "CERTIFICATE"]
    roots, root_keys = [c.sha256 for c in certs], [root_key_hash(c) for c in certs]
    j = find_block(data, MAGIC_KEYS, a.bin)
    (count,) = struct.unpack_from("<I", data, j)
    if count > 3:
        raise Refused(f"{a.bin}: {count} chaves de ordens no bloco")
    keys = [key_hash(data[j + 4 + 65 * k:j + 4 + 65 * (k + 1)]) for k in range(count)]
    w = find_block(data, MAGIC_OWNER, a.bin)
    (wcount,) = struct.unpack_from("<I", data, w)
    if wcount > 2:
        raise Refused(f"{a.bin}: {wcount} chaves de posse no bloco")
    owners = [key_hash(data[w + 4 + 65 * k:w + 4 + 65 * (k + 1)]) for k in range(wcount)]
    want_owners = expect.get("owner_keys", [])
    problems = []
    if a.profile == "release":
        # against the SDK's pins themselves, not only what configure wrote
        pins = load_hashes(a.pins)
        want_roots, want_keys = [pins.get(r) for r in ROLES_ROOTS], [pins.get(r) for r in ROLES_KEYS]
        want_root_keys = [pins.get(ROOT_KEY[r]) for r in ROLES_ROOTS]
        want_owners = [pins.get(r) for r in ROLES_OWNER][:max(1, len(want_owners))]
        if not owners:  # answer 24 of 26/10: the release carries the owner key
            problems.append("imagem de release sem chave de posse (o bloco devui.trust.own com 0 chaves): o release "
                            "leva a owner fixada (§13c.7)")
    else:
        want_roots, want_keys, want_root_keys = expect["roots"], expect["order_keys"], expect["root_keys"]
    if expect["profile"] != a.profile:
        problems.append(f"o build foi configurado como {expect['profile']}, não {a.profile}")
    if roots != want_roots or roots != expect["roots"]:
        problems.append(f"raízes na imagem {roots}; esperava {want_roots}")
    if root_keys != want_root_keys or root_keys != expect["root_keys"]:
        problems.append(f"chaves das raízes na imagem {root_keys}; esperava {want_root_keys}")
    if keys != want_keys or keys != expect["order_keys"]:
        problems.append(f"chaves de ordens na imagem {keys}; esperava {want_keys}")
    if owners != want_owners or owners != expect.get("owner_keys", []):
        problems.append(f"chaves de posse na imagem {owners}; esperava {want_owners}")
    if problems:
        raise Refused("\n".join(f"{a.bin}: {p}" for p in problems))
    print(f"devui: {a.bin}: {len(roots)} raiz(es), {len(keys)} chave(s) de ordens e {len(owners)} de posse conferidas "
          f"por hash ({a.profile})")


def main(argv):
    for stream in (sys.stdout, sys.stderr):  # pt-BR messages, also on a Windows console in cp1252
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(prog="devui_trust.py", description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("configure")
    c.add_argument("--profile", required=True, choices=["release", "dev", "endpoint"])
    c.add_argument("--release-dir")
    c.add_argument("--staging-roots")
    c.add_argument("--test-roots")
    c.add_argument("--roots")
    c.add_argument("--order-keys")
    c.add_argument("--pins")
    c.add_argument("--nonprod")
    c.add_argument("--out", required=True)
    b = sub.add_parser("check-bin")
    b.add_argument("--profile", required=True, choices=["release", "dev", "endpoint"])
    b.add_argument("--expect", required=True)
    b.add_argument("--pins")
    b.add_argument("bin")
    a = ap.parse_args(argv)
    need = {("configure", "release"): ["release_dir", "pins"], ("configure", "dev"): ["staging_roots"],
            ("configure", "endpoint"): ["roots"], ("check-bin", "release"): ["pins"]}.get((a.cmd, a.profile), [])
    for n in need:
        if not getattr(a, n):
            ap.error(f"--profile {a.profile} pede --{n.replace('_', '-')}")
    try:
        (configure if a.cmd == "configure" else check_bin)(a)
    except Refused as e:
        print(f"devui: RECUSADO ({a.cmd} {a.profile}):\n{e}", file=sys.stderr)
        return 1
    except (OSError, ValueError) as e:
        print(f"devui: RECUSADO ({a.cmd} {a.profile}): {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

#!/usr/bin/env python3
"""Gera comum/vetores.h, os vetores Ed25519 da medição da T37.4 (testes do OTA).

    python -I tools/medicao/ota/vetores.py

Assina com o Ed25519 em Python do próprio SDK (tools/devui_sign.py, conferido contra a RFC 8032 nos testes da CLI).
Os vetores:
  - os três primeiros da RFC 8032 §7.1 (mensagens de 0, 1 e 2 B): todo verificador tem de aceitar;
  - "cabecalho": um cabeçalho de envelope de 100 B (o tamanho do desenho: magic, versões, security_version, tamanho,
    sha256 da imagem, id da chave, id da release e a versão em texto), assinado por uma chave de teste fixa (a
    semente é o sha256 de um texto; não é chave de nada);
  - os controles negativos, que todo verificador tem de recusar: um bit trocado na mensagem, no R e no S, outra chave;
  - "maleavel": a mesma assinatura com S + L no lugar de S (RFC 8032 §5.1.7 manda recusar S >= L). A equação vale
    (L é a ordem do grupo), então só um verificador estrito recusa: o resultado entra na comparação, não na falha.
"""

import hashlib
import os
import struct
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.normpath(os.path.join(AQUI, "..", "..")))
import devui_sign  # noqa: E402

L = 2 ** 252 + 27742317777372353535851937790883648493

RFC8032 = [  # (semente, pública, mensagem, assinatura), RFC 8032 §7.1 TEST 1, 2 e 3
    ("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
     "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
     "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"),
    ("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
     "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"),
    ("c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
     "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
     "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"),
]


def cabecalho():
    """100 B no formato do desenho (não é o formato final da T37.3: só o tamanho e o tipo de conteúdo importam)."""
    img = hashlib.sha256(b"imagem de teste da T37.4").digest()
    h = b"TFFW"                                   # magic
    h += struct.pack("<BBH", 1, 2, 0)             # versão do formato, chip-alvo, reservado
    h += struct.pack("<II", 7, 409600)            # security_version, tamanho da imagem
    h += img                                      # sha256 da imagem
    h += hashlib.sha256(b"chave").digest()[:8]   # id da chave
    h += hashlib.sha256(b"release").digest()[:16]  # id da release
    h += b"1.4.2+teste".ljust(28, b"\0")        # versão em texto
    assert len(h) == 100, len(h)
    return h


def c_bytes(b):
    if not b:
        return "{0}"
    linhas = []
    for i in range(0, len(b), 16):
        linhas.append("    " + ", ".join("0x%02x" % x for x in b[i:i + 16]))
    return "{\n" + ",\n".join(linhas) + "\n}"


def main():
    vets = []  # (nome, pública, mensagem, assinatura, esperado, só_estrito)
    for i, (sk, pk, msg, sig) in enumerate(RFC8032, 1):
        seed, pk, msg, sig = (bytes.fromhex(x) for x in (sk, pk, msg, sig))
        assert devui_sign.public_key(seed) == pk and devui_sign.sign(seed, msg) == sig
        vets.append(("rfc8032_%d" % i, pk, msg, sig, 1, 0))

    seed = hashlib.sha256(b"thingface T37.4 chave de teste, nao e chave de nada").digest()
    pk = devui_sign.public_key(seed)
    msg = cabecalho()
    sig = devui_sign.sign(seed, msg)
    assert devui_sign.verify(pk, msg, sig)
    vets.append(("cabecalho", pk, msg, sig, 1, 0))

    m2 = bytearray(msg); m2[40] ^= 1
    vets.append(("msg_trocada", pk, bytes(m2), sig, 0, 0))
    s2 = bytearray(sig); s2[5] ^= 1
    vets.append(("r_trocado", pk, msg, bytes(s2), 0, 0))
    s3 = bytearray(sig); s3[40] ^= 1
    vets.append(("s_trocado", pk, msg, bytes(s3), 0, 0))
    outra = devui_sign.public_key(hashlib.sha256(b"outra").digest())
    vets.append(("outra_chave", outra, msg, sig, 0, 0))
    s = int.from_bytes(sig[32:], "little") + L
    assert s < 2 ** 253  # os 3 bits altos do último byte seguem zerados
    mal = sig[:32] + s.to_bytes(32, "little")
    assert not devui_sign.verify(pk, msg, mal)
    vets.append(("maleavel", pk, msg, mal, 0, 1))

    out = ["/* Gerado por vetores.py (T37.4): não edite. */", "#pragma once", "#include <stddef.h>",
           "#include <stdint.h>", ""]
    for nome, pk, msg, sig, _, _ in vets:
        out.append("static const uint8_t V_%s_PK[32] = %s;" % (nome, c_bytes(pk)))
        out.append("static const uint8_t V_%s_MSG[%d] = %s;" % (nome, max(1, len(msg)), c_bytes(msg)))
        out.append("static const uint8_t V_%s_SIG[64] = %s;" % (nome, c_bytes(sig)))
    out += ["", "typedef struct {", "    const char *nome;", "    const uint8_t *pk;", "    const uint8_t *msg;",
            "    size_t len;", "    const uint8_t *sig;", "    int esperado;   /* 1 = aceitar */",
            "    int so_estrito; /* 1 = só um verificador estrito recusa (S >= L) */", "} vetor_t;", "",
            "static const vetor_t VETORES[] = {"]
    for nome, pk, msg, sig, esp, est in vets:
        out.append('    {"%s", V_%s_PK, V_%s_MSG, %d, V_%s_SIG, %d, %d},' % (nome, nome, nome, len(msg), nome, esp, est))
    out += ["};", "#define N_VETORES (sizeof VETORES / sizeof VETORES[0])",
            "#define V_MEDIDO 3 /* o cabecalho de 100 B: o que se cronometra */", ""]
    os.makedirs(os.path.join(AQUI, "comum"), exist_ok=True)
    with open(os.path.join(AQUI, "comum", "vetores.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out))
    print("comum/vetores.h: %d vetores" % len(vets))


if __name__ == "__main__":
    sys.exit(main())

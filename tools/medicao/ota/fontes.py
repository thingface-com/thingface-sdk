#!/usr/bin/env python3
"""Busca os três verificadores Ed25519 comparados na T37.4 (testes do OTA) e os põe em third_party/ (fora do git).

    python -I tools/medicao/ota/fontes.py

Cada arquivo baixado é conferido pelo sha256 fixado aqui (o que se mediu em 14/11/2026); um hash diferente para tudo.
Dos pacotes só se extraem os fontes nomeados em PEGAR (nada de binário, nada de link simbólico). Licenças:
Monocypher 4.0.2, BSD-2-Clause ou CC0-1.0 (à escolha); orlp/ed25519, zlib; TweetNaCl 20140427, domínio público.
Todas compatíveis com o Apache-2.0 do SDK."""

import hashlib
import io
import os
import sys
import tarfile
import urllib.request

AQUI = os.path.dirname(os.path.abspath(__file__))
DEST = os.path.join(AQUI, "third_party")

FONTES = [
    ("monocypher", "https://monocypher.org/download/monocypher-4.0.2.tar.gz",
     "38d07179738c0c90677dba3ceb7a7b8496bcfea758ba1a53e803fed30ae0879c"),
    ("orlp", "https://github.com/orlp/ed25519/archive/b1f19fab4aebe607805620d25a5e42566ce46a0e.tar.gz",
     "aedb26c46d3dc3b721ab37c5248d5c923142e4d56009a9605c470383f32ce77a"),
    ("tweetnacl.c", "https://tweetnacl.cr.yp.to/20140427/tweetnacl.c",
     "02e65bc3013ff2168983365e55906bc783c4c7e0a60d8100f17bb303a17175c4"),
    ("tweetnacl.h", "https://tweetnacl.cr.yp.to/20140427/tweetnacl.h",
     "43f29ad721d9927b747b0100ab4160c119e7bb180c7c98a66e4bf79d31244287"),
]

# membro do pacote -> destino em third_party/
PEGAR = {
    "monocypher": {
        "monocypher-4.0.2/src/monocypher.c": "monocypher/monocypher.c",
        "monocypher-4.0.2/src/monocypher.h": "monocypher/monocypher.h",
        "monocypher-4.0.2/src/optional/monocypher-ed25519.c": "monocypher/monocypher-ed25519.c",
        "monocypher-4.0.2/src/optional/monocypher-ed25519.h": "monocypher/monocypher-ed25519.h",
        "monocypher-4.0.2/LICENCE.md": "monocypher/LICENCE.md",
    },
    "orlp": {
        "ed25519-b1f19fab4aebe607805620d25a5e42566ce46a0e/src/" + n: "orlp/" + n
        for n in ("ed25519.h", "fe.c", "fe.h", "fixedint.h", "ge.c", "ge.h", "precomp_data.h", "sc.c", "sc.h",
                  "sha512.c", "sha512.h", "verify.c")
    } | {"ed25519-b1f19fab4aebe607805620d25a5e42566ce46a0e/license.txt": "orlp/license.txt"},
}


def baixar(url):
    with urllib.request.urlopen(url, timeout=60) as r:
        return r.read()


def gravar(rel, dados):
    caminho = os.path.join(DEST, rel)
    os.makedirs(os.path.dirname(caminho), exist_ok=True)
    with open(caminho, "wb") as f:
        f.write(dados)


def main():
    for nome, url, sha in FONTES:
        dados = baixar(url)
        h = hashlib.sha256(dados).hexdigest()
        if h != sha:
            print(f"{nome}: sha256 {h}, esperado {sha}: parei", file=sys.stderr)
            return 1
        if nome in PEGAR:
            with tarfile.open(fileobj=io.BytesIO(dados), mode="r:gz") as t:
                faltam = dict(PEGAR[nome])
                for m in t.getmembers():
                    if m.name in faltam and m.isfile():
                        gravar(faltam.pop(m.name), t.extractfile(m).read())
                if faltam:
                    print(f"{nome}: faltaram {sorted(faltam)}", file=sys.stderr)
                    return 1
        else:
            gravar("tweetnacl/" + nome, dados)
        print(f"{nome}: ok ({len(dados)} B, sha256 {h[:16]}...)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

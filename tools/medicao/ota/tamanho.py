#!/usr/bin/env python3
"""O que cada verificador Ed25519 ocupa no firmware, pelo mapa do ligador (GNU ld), depois da coleta de seções.

    python -I tamanho.py MAPA [esp32|esp32c3|esp32s3|esp8266]

Soma, por candidato, o tamanho das seções de entrada que vieram dos arquivos objeto dele e ficaram no binário (a parte
do mapa depois de "Linker script and memory map"; as descartadas ficam antes), separado em flash, IRAM e DRAM pelo
endereço. Os auxiliares da libgcc (multiplicação de 64 bits e afins) não entram: são compartilhados com o resto do
firmware. A conferência do método é a diferença de tamanho entre um build sem nenhum verificador e um só com o
Monocypher (os ambientes tam_base/tam_mono e MED_CANDS=nenhum/mono)."""

import re
import sys

CANDIDATOS = {  # nome do membro (o arquivo objeto sem .o/.obj), e de onde ele tem de vir
    "monocypher": ("monocypher.c", "monocypher-ed25519.c"),
    "orlp": ("fe.c", "ge.c", "sc.c", "sha512.c", "verify.c"),
    "tweetnacl": ("tweetnacl.c",),
}
# os fontes do orlp têm nomes genéricos (o mbedTLS também tem um sha512.c): só valem do libmain.a do IDF (o componente
# main deste firmware) ou de um caminho com orlp (o PlatformIO)
DE_ONDE = {"orlp": ("libmain.a", "orlp")}


# faixas de endereço (início, fim, região) por chip
FAIXAS = {
    "esp8266": [(0x40200000, 0x40300000, "flash"), (0x40100000, 0x40108000, "iram"), (0x3FFE8000, 0x40000000, "dram")],
    "esp32": [(0x400D0000, 0x40400000, "flash"), (0x3F400000, 0x3F800000, "flash"), (0x40070000, 0x400A0000, "iram"),
              (0x3FFAE000, 0x40000000, "dram")],
    "esp32s3": [(0x42000000, 0x44000000, "flash"), (0x3C000000, 0x3E000000, "flash"), (0x40370000, 0x403E0000, "iram"),
                (0x3FC88000, 0x3FD00000, "dram")],
    "esp32c3": [(0x42000000, 0x42800000, "flash"), (0x3C000000, 0x3C800000, "flash"), (0x4037C000, 0x403E0000, "iram"),
                (0x3FC80000, 0x3FCE0000, "dram")],
}

LINHA = re.compile(r"^\s*(\S+)?\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+(\S.*\.(?:o|obj)\)?)\s*$")


def candidato(obj):
    o = obj.replace(chr(92), "/")
    if o.endswith(")") and "(" in o:
        onde, membro = o[:-1].rsplit("(", 1)
    else:
        onde, membro = o.rsplit("/", 1) if "/" in o else ("", o)
    for suf in (".obj", ".o"):
        if membro.endswith(suf):
            membro = membro[: -len(suf)]
    membro = membro.rsplit("/", 1)[-1]
    for nome, fontes in CANDIDATOS.items():
        if membro in fontes and (nome not in DE_ONDE or any(d in onde for d in DE_ONDE[nome])):
            return nome
    return None


def main():
    mapa, chip = sys.argv[1], sys.argv[2]
    txt = open(mapa, encoding="utf-8", errors="replace").read()
    i = txt.find("Linker script and memory map")
    if i < 0:
        print("mapa sem 'Linker script and memory map'", file=sys.stderr)
        return 1
    linhas = txt[i:].splitlines()
    soma = {n: {"flash": 0, "iram": 0, "dram": 0, "bss": 0} for n in CANDIDATOS}
    pendente = None
    for ln in linhas:
        m = LINHA.match(ln)
        if m is None:
            s = ln.strip()
            pendente = s if s.startswith(".") and " " not in s else None
            continue
        sec = m.group(1) or pendente or ""
        pendente = None
        addr, size, obj = int(m.group(2), 16), int(m.group(3), 16), m.group(4)
        if size == 0 or addr == 0:
            continue
        n = candidato(obj)
        if n is None:
            continue
        reg = None
        for a, b, r in FAIXAS[chip]:
            if a <= addr < b:
                reg = r
        if reg is None:
            continue
        if reg == "dram" and (".bss" in sec or "COMMON" in sec):
            reg = "bss"
        soma[n][reg] += size
    print("candidato\tflash\tiram\tdram(.data/.rodata)\tbss\ttotal_flash_imagem")
    for n, s in soma.items():
        # o que vai na imagem gravada: flash + iram + dram inicializada (a bss não ocupa a imagem)
        print("%s\t%d\t%d\t%d\t%d\t%d" % (n, s["flash"], s["iram"], s["dram"], s["bss"],
                                          s["flash"] + s["iram"] + s["dram"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())

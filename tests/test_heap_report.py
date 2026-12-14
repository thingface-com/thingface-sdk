#!/usr/bin/env python3
"""Tests of examples/arduino-heap/heap_report.py (F2 T11.3): the cost of the SDK read from serial logs written here, with
known numbers. A run online in the whole regime counts, with its cost, peak, largest block and the 16 KB of the control;
a run that never came online, one that came online only inside the regime window and one that fell are each flagged
and left out of the variant's median; the byte-addressable heap (ESP32) has its own cost, largest block and control;
the IDF example's log ("I (ms) medida: ...") is read too, and the ratio comes out."""

import json
import os
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "examples", "arduino-heap"))
import heap_report  # noqa: E402

failures = 0


def check(cond, what):
    global failures
    print(("ok      " if cond else "FALHOU  ") + what)
    if not cond:
        failures += 1


def heapab(variant, W, R, status_from=0, status_until=None, peak_min=None, block=30000, t0=1500):
    """A HeapAB log: the first line (only the Wi-Fi) then one line every 5 s; the SDK costs W - R from 5 s on; the
    control takes 16,400 B right after the 12th line, 55 s after the first; status 2 from status_from s on (until
    status_until, if given), 1 before."""
    out = ["heapab: variante=%s chip=esp32 rev=3.1 cpu=240 MHz idf=v5.5.5 core=3.3.12" % variant,
           "heapab: device_id ABCDEFGHJKMNPQRSTVWXYZ0123"]
    held = 0
    low = peak_min if peak_min is not None else R - 9000
    for k in range(0, 62):
        s = k * 5
        free = W if k == 0 else R - held
        mn = W if k == 0 else low - held
        st = 2 if s >= status_from and (status_until is None or s < status_until) else 1
        out.append("medida: t=%d heap_livre=%d heap_min=%d maior_bloco=%d sessoes=0 pilha_sdk_folga=1000 "
                   "pilha_ws_folga=1000 rssi=-50 livre_8bit=%d min_8bit=%d maior_8bit=%d status=%d"
                   % (t0 + s * 1000, free, mn, block - held, free - 40000, mn - 40000, block - 4000 - held, st))
        if k + 1 == 12:
            held = 16400
            out.append("medida: controle: 16 KB alocados de propósito depois da linha 12, 55 s depois da primeira (ok)")
    return "\n".join(out) + "\n"


def idf(W, R):
    out = []
    held = 0
    for k in range(0, 62):
        s = k * 5
        free = W if k == 0 else R - held
        out.append("\x1b[0;32mI (%d) medida: heap_livre=%d heap_min=%d maior_bloco=31000 sessoes=0 pilha_sdk_folga=900 "
                   "pilha_ws_folga=900 rssi=-51\x1b[0m" % (800 + s * 1000, free, free - 8000))
        if k + 1 == 12:
            held = 16400
            out.append("W (%d) medida: controle: 16 KB alocados de propósito (ok)" % (800 + s * 1000 + 3))
    return "\n".join(out) + "\n"


def main():
    with tempfile.TemporaryDirectory() as d:
        logs = {
            "esp32_A0-base_1.txt": heapab("A0-base", 150000, 80000),
            "esp32_A0-base_2.txt": heapab("A0-base", 150000, 80200),
            "esp32_A0-base_nunca.txt": heapab("A0-base", 150000, 140000, status_from=10 ** 6),  # gateway out of reach
            "esp32_A0-base_tarde.txt": heapab("A0-base", 150000, 120000, status_from=40),  # online only at 40 s
            "esp32_A0-base_caiu.txt": heapab("A0-base", 150000, 120000, status_until=100),
            "esp32_A1-asym_1.txt": heapab("A1-asym", 150000, 92000),
            "esp32_IDF-led_1.txt": idf(160000, 125000),
        }
        paths = []
        for name, text in logs.items():
            p = os.path.join(d, name)
            with open(p, "w", encoding="utf-8") as f:
                f.write(text)
            paths.append(p)
        js = os.path.join(d, "resumo.json")
        rc = heap_report.main(paths + ["--json", js])
        check(rc == 0, "heap_report sai com 0")
        with open(js, encoding="utf-8") as f:
            res = json.load(f)
        runs = {r["file"]: r["m"] for r in res["runs"]}
        m = runs["esp32_A0-base_1.txt"]
        check(m["W"] == 150000 and m["R"] == 80000 and m["custo"] == 70000, "custo = W - R em regime: %s" % m)
        check(m["pico"] == 150000 - 71000, "pico = W - heap_min antes do controle")
        check(m["drop"] == 16400 and m["custo2"] == 70000, "o controle: queda de 16.400 B, e o custo2 a desconta")
        check(m["bloco"] == 30000 and m["bloco8"] == 26000, "o maior bloco em regime, o interno e o de 8 bits")
        check(m["R8"] == 40000 and m["custo8"] == 70000 and m["drop8"] == 16400, "o heap de 8 bits e o controle nele")
        check(not m["caiu"] and not m["fora"], "a execução boa não é marcada")
        check(runs["esp32_A0-base_nunca.txt"]["fora"], "nunca online: marcada FORA")
        check(runs["esp32_A0-base_tarde.txt"]["fora"], "online só aos 40 s, dentro da janela: marcada FORA")
        check(runs["esp32_A0-base_caiu.txt"]["caiu"], "caiu depois de online: marcada CAIU")
        a0 = res["resumo"]["esp32/A0-base"]
        check(a0["n"] == 2 and a0["custo"] == 69900 and a0["espalhamento"] == 200,
              "a mediana do A0 só com as duas boas: %s" % a0)
        a1 = res["resumo"]["esp32/A1-asym"]
        check(a1["vs"] == "A0-base" and a1["dcusto"] == 58000 - 69900, "o A1 contra o A0: %s" % a1)
        led = runs["esp32_IDF-led_1.txt"]
        check(led["custo"] == 35000 and led["drop"] == 16400 and not led["fora"],
              "o log do exemplo do IDF: custo e controle: %s" % led)
        check(res["resumo"]["esp32/IDF-led"]["vs"] == "A6-nopoison", "o IDF-led comparado com o A6")
    print("tudo certo" if failures == 0 else "%d falha(s)" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

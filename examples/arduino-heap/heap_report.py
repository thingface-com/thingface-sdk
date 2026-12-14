#!/usr/bin/env python3
"""Reads the serial logs of the heap A/B (F2 T11.3) and prints, per run, the heap with only the Wi-Fi, the SDK's cost in
regime and at the peak, and the in-run control; then each variant against the one it is compared to.

    python examples/arduino-heap/heap_report.py LOG [LOG ...] [--json FILE]

A log is what the serial printed from the boot on (an internal reset script, PORT 310 FILE): the "medida:" lines of
HeapAB (with t=ms) or of the IDF example's heap=1 ("I (ms) medida: ..."). The variant and the chip come from the
"heapab:" line; for the IDF example, from the file name, <chip>_IDF-led_<n>.txt.

Per run (bytes; the regime window and the control as in README.md):
  W        heap_livre of the first line: only the Wi-Fi on, before the SDK
  R        median heap_livre in [30 s, 55 s) (before the 16 KB of the control, right after the 12th line, 55 s after
           the first, as heap=1), with the SDK online
  bloco    median maior_bloco (the largest free block) in the same window
  R2       median heap_livre from 65 s on, plus the drop the control made in this run
  drop     the control: the median of the 15 s before it minus that of the 15 s after (16,384 + the block's header)
  custo    W - R: the SDK's cost in regime; custo2 = W - R2
  pico     W - heap_min of the last line before the control: the SDK's cost at the handshake's peak
On the ESP32 the same from the byte-addressable heap (livre_8bit, min_8bit, maior_8bit), when the log has it, with its
own drop (drop8: HeapAB takes the 16 KB there, so it must show in both). A run whose SDK went offline after the first
online (CAIU), or was not online in the whole regime window, never online included (FORA), is flagged and left out of
the variants: its peak and regime are not the A/B's."""

import argparse
import json
import os
import re
import statistics
import sys

ANSI = re.compile(r"\x1b\[[0-9;]*m")
LINE = re.compile(r"medida: (?:t=(\d+) )?heap_livre=(\d+) heap_min=(\d+) maior_bloco=(\d+) sessoes=(-?\d+)"
                  r"(?:.*?rssi=(-?\d+))?(?:.*?livre_8bit=(\d+) min_8bit=(\d+)(?: maior_8bit=(\d+))?)?(?:.*?status=(\d+))?")
IDF_TIME = re.compile(r"^[IWE] \((\d+)\) medida:")
CONTROL = re.compile(r"medida: controle: 16 KB alocados de propósito")
HEAPAB = re.compile(r"heapab: variante=(\S+) chip=(\S+) rev=(\S+)")
DEVICE = re.compile(r"device_id (\w{26})")
WARN = "DevUI: aviso: identidade nova"

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)


def compared_to():
    try:
        import build_ab  # noqa: E402
        out = {k: v[0] for k, v in build_ab.VARIANTS.items()}
    except ImportError:
        out = {}
    out["B0-arduino-cli"] = "A0-base"
    out["IDF-led"] = "A6-nopoison"
    # F2 T16.4 (EspuiHeap/): the ESPUI adapter against the same SDK with no adapter, and its control across runs
    out["E1-espui"] = "E0-sdk"
    out["E1-ctl16k"] = "E1-espui"
    return out


def parse(path):
    rows, control_t, variant, chip, rev, dev, warn = [], None, None, None, None, None, False
    with open(path, encoding="utf-8", errors="replace") as f:
        for raw in f:
            ln = ANSI.sub("", raw).strip()
            m = HEAPAB.search(ln)
            if m:
                variant, chip, rev = m.groups()
            m = DEVICE.search(ln)
            if m:
                dev = m.group(1)
            if WARN in ln:
                warn = True
            m = LINE.search(ln)
            if m:
                t = int(m.group(1)) if m.group(1) else None
                if t is None:
                    mt = IDF_TIME.search(ln)
                    t = int(mt.group(1)) if mt else None
                rows.append({"t": t, "livre": int(m.group(2)), "min": int(m.group(3)), "bloco": int(m.group(4)),
                             "rssi": int(m.group(6)) if m.group(6) else None,
                             "l8": int(m.group(7)) if m.group(7) else None,
                             "m8": int(m.group(8)) if m.group(8) else None,
                             "b8": int(m.group(9)) if m.group(9) else None,
                             "status": int(m.group(10)) if m.group(10) else None})
                continue
            if CONTROL.search(ln) and "ctl16k" not in ln:
                mt = IDF_TIME.search(ln)
                control_t = rows[-1]["t"] if rows and rows[-1]["t"] is not None else (int(mt.group(1)) if mt else None)
    base = os.path.basename(path)
    if variant is None:
        parts = os.path.splitext(base)[0].split("_")
        chip, variant = (parts[0], parts[1]) if len(parts) >= 2 else ("?", "?")
    return {"file": base, "variant": variant, "chip": chip, "rev": rev, "device_id": dev, "warn": warn,
            "rows": rows, "control_t": control_t}


def med(xs):
    xs = [x for x in xs if x is not None]
    return int(statistics.median(xs)) if xs else None


def metrics(run):
    rows = [r for r in run["rows"] if r["t"] is not None]
    if not rows:
        return {"erro": "sem linhas medida"}
    t0 = rows[0]["t"]
    rel = [dict(r, s=(r["t"] - t0) / 1000.0) for r in rows]
    w, w8 = rel[0]["livre"], rel[0]["l8"]
    ct = run["control_t"]
    cs = (ct - t0) / 1000.0 if ct is not None else 57.5
    pre = [r for r in rel if 30 <= r["s"] <= min(55, cs - 1)]
    post = [r for r in rel if r["s"] >= cs + 5]
    before = [r for r in rel if cs - 15 <= r["s"] < cs]
    after = [r for r in rel if cs < r["s"] <= cs + 15]
    drop = med([r["livre"] for r in before]) - med([r["livre"] for r in after]) if before and after else None
    last_pre = [r for r in rel if r["s"] < cs]
    online = [r["status"] for r in rel if r["status"] is not None]
    went_off = bool(online) and 2 in online and any(s != 2 for s in online[online.index(2):])
    # HeapAB tells the SDK's status (2: online); the regime is the SDK online in the limbo, so a run that never came
    # online (the gateway out of reach) or came only after 30 s measured something else, with a smaller "cost"
    out_of_regime = bool(online) and (not pre or any(r["status"] != 2 for r in pre))
    out = {"W": w, "R": med([r["livre"] for r in pre]), "bloco": med([r["bloco"] for r in pre]), "drop": drop,
           "linhas": len(rel), "rssi": med([r["rssi"] for r in rel]), "caiu": went_off, "fora": out_of_regime}
    out["R2"] = med([r["livre"] for r in post]) + drop if post and drop is not None else None
    out["custo"] = w - out["R"] if out["R"] is not None else None
    out["custo2"] = w - out["R2"] if out["R2"] is not None else None
    out["pico"] = w - last_pre[-1]["min"] if last_pre else None
    if w8 is not None:
        r8 = med([r["l8"] for r in pre])
        drop8 = med([r["l8"] for r in before]) - med([r["l8"] for r in after]) if before and after else None
        out.update({"W8": w8, "R8": r8, "custo8": w8 - r8 if r8 is not None else None,
                    "pico8": w8 - last_pre[-1]["m8"] if last_pre and last_pre[-1]["m8"] is not None else None,
                    "bloco8": med([r["b8"] for r in pre]), "drop8": drop8})
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("logs", nargs="+")
    ap.add_argument("--json")
    a = ap.parse_args(argv)
    try:
        sys.stdout.reconfigure(errors="backslashreplace")
    except (AttributeError, ValueError):
        pass
    runs = []
    for p in a.logs:
        r = parse(p)
        r["m"] = metrics(r)
        runs.append(r)
    print(f"{'arquivo':34} {'chip':8} {'variante':16} {'W':>7} {'R':>7} {'custo':>6} {'custo2':>6} {'pico':>6} "
          f"{'drop':>6} {'bloco':>6} {'rssi':>5} id/aviso")
    for r in runs:
        m = r["m"]
        if "erro" in m:
            print(f"{r['file']:34} {m['erro']}")
            continue
        flag = (" CAIU" if m["caiu"] else "") + (" FORA" if m["fora"] else "")
        print(f"{r['file']:34} {r['chip']:8} {r['variant']:16} {m['W']:>7} {m['R'] or '-':>7} {m['custo'] or '-':>6} "
              f"{m['custo2'] or '-':>6} {m['pico'] or '-':>6} {m['drop'] or '-':>6} {m['bloco'] or '-':>6} {m['rssi'] or '-':>5} "
              f"{(r['device_id'] or '-')[:8]}{' AVISO' if r['warn'] else ''}{flag}")
    # per chip and variant: the median of its runs, then against the one it is compared to
    groups = {}
    for r in runs:
        if "erro" not in r["m"] and r["m"]["custo"] is not None and not r["m"]["caiu"] and not r["m"]["fora"]:
            groups.setdefault((r["chip"], r["variant"]), []).append(r["m"])
    cmp_to = compared_to()
    print(f"\n{'chip':8} {'variante':16} {'n':>2} {'custo':>6} {'pico':>6} {'vs':16} {'dcusto':>7} {'dpico':>7} "
          f"{'espalh.':>7}")
    summary = {}
    for (chip, v), ms in sorted(groups.items()):
        c, p = med([m["custo"] for m in ms]), med([m["pico"] for m in ms])
        spread = max(m["custo"] for m in ms) - min(m["custo"] for m in ms)
        ref = cmp_to.get(v)
        rm = groups.get((chip, ref)) if ref else None
        dc = dp = None
        if rm:
            dc = c - med([m["custo"] for m in rm])
            dp = p - med([m["pico"] for m in rm]) if p is not None else None
        summary[f"{chip}/{v}"] = {"n": len(ms), "custo": c, "pico": p, "vs": ref, "dcusto": dc, "dpico": dp,
                                  "espalhamento": spread}
        print(f"{chip:8} {v:16} {len(ms):>2} {c:>6} {p if p is not None else '-':>6} {ref or '-':16} "
              f"{dc if dc is not None else '-':>7} {dp if dp is not None else '-':>7} {spread:>7}")
    # the 2.3x of F0 T7.14, again: the core as it comes (B0, else A0) over the IDF example, on the same chip
    for chip in sorted({c for c, _ in groups}):
        idf = groups.get((chip, "IDF-led"))
        for v in ("B0-arduino-cli", "A0-base", "A6-nopoison"):
            g = groups.get((chip, v))
            if idf and g:
                ci, cv = med([m["custo"] for m in idf]), med([m["custo"] for m in g])
                pi, pv = med([m["pico"] for m in idf]), med([m["pico"] for m in g])
                print(f"razão   {chip:8} {v:16} / IDF-led: custo {cv / ci:.2f}x ({cv} / {ci}), "
                      f"pico {pv / pi:.2f}x ({pv} / {pi})")
    if a.json:
        with open(a.json, "w", encoding="utf-8") as f:
            json.dump({"runs": [{k: v for k, v in r.items() if k != "rows"} for r in runs], "resumo": summary}, f,
                      indent=1, ensure_ascii=False)
    return 0


if __name__ == "__main__":
    sys.exit(main())

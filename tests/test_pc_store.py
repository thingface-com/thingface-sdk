#!/usr/bin/env python3
"""The data folder of the computer port under programs that die: the lock of a program killed is free for the next one, and a
value written over and over is always whole, whatever the instant of the kill (the power cut itself is the flush's and the
file system's: this shows the order of the steps).

    python tests/test_pc_store.py <test_pc_os>"""

import os
import random
import subprocess
import sys
import tempfile
import time

exe = os.path.abspath(sys.argv[1])
fails = 0


def check(cond, what):
    global fails
    print(("ok   " if cond else "FAIL ") + what)
    fails += not cond


def look(d):
    r = subprocess.run([exe, "look", d], capture_output=True, text=True, timeout=30)
    return r.returncode, r.stdout.strip()


def start(mode, d):
    p = subprocess.Popen([exe, mode, d], stdout=subprocess.PIPE, text=True)
    assert p.stdout.readline().strip() == "aberta"
    return p


with tempfile.TemporaryDirectory() as tmp:
    r = subprocess.run([exe, os.path.join(tmp, "t")], capture_output=True, text=True, timeout=60)
    check(r.returncode == 0, "sistema e pasta " + r.stdout.strip())
    d = os.path.join(tmp, "d")
    check(look(d)[0] == 3, "pasta nova: nenhum valor")
    p = start("hold", d)
    check(look(d)[0] == 5, "outro programa com a pasta aberta: em uso")
    p.kill()
    p.wait()
    check(look(d)[0] == 3, "programa morto: a trava se solta")
    rnd, seen, had, bad, cut = random.Random(7), [], False, 0, 0
    for _ in range(40):
        p = start("hammer", d)
        time.sleep(rnd.uniform(0.0, 0.12))
        p.kill()
        p.wait()
        cut += os.path.exists(os.path.join(d, "valor.bin.tmp"))
        rc, out = look(d)
        # no value (3) is right only until the first whole one: on a slow machine more than one death comes before it
        bad += rc != 0 and not (rc == 3 and not had)
        had = had or rc == 0
        seen.append(out)
    check(bad == 0, f"40 mortes no meio da gravação: o valor sempre inteiro ({bad} ruins)")
    check(cut > 0, f"controle: {cut} das mortes pegaram uma gravação no meio")
sys.exit(1 if fails else 0)

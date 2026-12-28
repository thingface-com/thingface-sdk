#!/usr/bin/env python3
"""A firmware that never publishes pays nothing for the binary contract (P95): the engine and its memories are not in it.

    python test_contract_link.py <nm> <a program with a contract> <a program without one>...

A program that uses the whole connection and no contract must have no symbol of the engine; the one with a contract is the
control, which must have them (or this looked at nothing). On the chips the linker does the same: devui_conn.c only
follows a pointer that the port's publish() gives it."""

import subprocess
import sys

ENGINE = ("devui_contract_init", "devui_contract_publish", "devui_contract_next", "devui_conn_contract_init",
          "devui_conn_contract_publish")


def symbols(nm, program):
    out = subprocess.run([nm, program], capture_output=True, text=True, check=True).stdout
    return {ln.split()[-1].lstrip("_") for ln in out.splitlines() if ln.strip()}


def main(nm, control, *programs):
    bad = [f"{control}: falta {s}, e o controle devia ter" for s in ENGINE if s not in symbols(nm, control)]
    for p in programs:
        have = symbols(nm, p)
        if "devui_conn_tick" not in have:
            bad.append(f"{p}: não usa a conexão; não prova nada")
        bad += [f"{p}: leva {s} sem usar contrato" for s in sorted(have) if s in ENGINE or s.startswith("thermostat_contract")]
    print("\n".join(bad) or f"ok: o motor só está em {control}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))

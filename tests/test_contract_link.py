#!/usr/bin/env python3
"""A firmware that never publishes pays nothing for the binary contract (P95): the engine and its memories are not in it.

    python test_contract_link.py <nm> <a program with a contract> <one that calls the codec of format 2>
                                 <a board with a schema of format 2> <a program without either>...

A program that uses the whole connection and no contract must have no symbol of the engine; the one with a contract is the
control, which must have them (or this looked at nothing). On the chips the linker does the same: devui_conn.c only
follows a pointer that the port's publish() gives it. The codec of format 2 (devui_schema.c) and its part of the connection
(devui_conn_thing.c) are only in who calls them: not in the program of format 1 either."""

import subprocess
import sys

ENGINE = ("devui_contract_init", "devui_contract_publish", "devui_contract_next", "devui_conn_contract_init",
          "devui_conn_contract_publish")
SCHEMA = ("devui_schema_state", "devui_schema_judge", "devui_schema_once_start")
# nor the list of alarms on the phones (P96, devui_alarms.h) without a call of it
ALARMS = ("devui_conn_alarms_set", "devui_conn_alarms_get")
THING = ("devui_conn_thing_init", "devui_conn_thing_loop", "devui_schema_judge", "devui_contract_init_schema")
THING_ONLY = ("devui_schema_", "devui_conn_thing_", "devui_thing_")


def symbols(nm, program):
    out = subprocess.run([nm, program], capture_output=True, text=True, check=True).stdout
    return {ln.split()[-1].lstrip("_") for ln in out.splitlines() if ln.strip()}


def main(nm, control, schema, thing, *programs):
    bad = [f"{control}: falta {s}, e o controle devia ter" for s in ENGINE if s not in symbols(nm, control)]
    bad += [f"{schema}: falta {s}, e o controle do formato 2 devia ter" for s in SCHEMA if s not in symbols(nm, schema)]
    bad += [f"{thing}: falta {s}, e a placa com esquema devia ter" for s in THING if s not in symbols(nm, thing)]
    bad += [f"{schema}: leva {s} só por ler o formato 2" for s in sorted(symbols(nm, schema)) if s.startswith("devui_conn_thing_")]
    for p in (control, *programs):
        bad += [f"{p}: leva {s} sem usar o formato 2" for s in sorted(symbols(nm, p)) if s.startswith(THING_ONLY)]
    for p in programs:
        have = symbols(nm, p)
        if "devui_conn_tick" not in have:
            bad.append(f"{p}: não usa a conexão; não prova nada")
        bad += [f"{p}: leva {s} sem usar a lista de alarmes" for s in ALARMS if s in have]
        bad += [f"{p}: leva {s} sem usar contrato" for s in sorted(have) if s in ENGINE or s.startswith("thermostat_contract")]
    print("\n".join(bad) or f"ok: o motor só está em {control} e {thing}, e o formato 2 só em {schema} e {thing}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))

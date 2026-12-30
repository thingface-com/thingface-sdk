#!/usr/bin/env python3
"""The public API of the SDK on a computer (ports/pc/include/devui.h) against the ESP32's (ports/esp-idf/devui/include/
devui.h): the same functions, structs, enumerators and values, but for the differences listed here. Whoever adds to one
adds to the other, or says here why not. Each kind of divergence is seen failing on a copy.

    python tests/test_pc_api.py"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import api_snapshot  # noqa: E402

PC = os.path.join(ROOT, "ports", "pc", "include", "devui.h")

# Only on the board, and why.
BOARD_ONLY = {
    "include \"esp_err.h\"", "include \"sdkconfig.h\"",  # the errors and the build of the ESP-IDF
    "typedef devui_err_t",  # esp_err_t there, int here: the same type
}
# Only on the computer.
PC_ONLY = {
    "function devui_version",  # the board has it in devui/devui_version.h
    "typedef devui_err_t", "macro DEVUI_ERR_DATA_IN_USE", "macro DEVUI_ERR_OTHER_PRODUCT",
    "macro DEVUI_LOG_LEVEL_ERROR", "macro DEVUI_LOG_LEVEL_WARN", "macro DEVUI_LOG_LEVEL_INFO",
    "macro DEVUI_LOG_LEVEL_DEBUG",
}
# The direct channel (spec §13p, P90) is WebRTC, of a computer: no board has it.
DIRECT = re.compile(r"(macro|enum|enumerator|struct|field|typedef|function) (DEVUI_DIRECT_|devui_direct_|devui_on_direct$)")
# The errors have a name of their own here, with the ESP-IDF's value.
ERRORS = {"DEVUI_OK": 0, "DEVUI_E_FAIL": -1, "DEVUI_E_NO_MEM": 0x101, "DEVUI_E_INVALID_ARG": 0x102,
          "DEVUI_E_INVALID_STATE": 0x103, "DEVUI_E_INVALID_SIZE": 0x104, "DEVUI_E_NOT_FOUND": 0x105,
          "DEVUI_E_NOT_SUPPORTED": 0x106, "DEVUI_E_TIMEOUT": 0x107, "DEVUI_E_INVALID_CRC": 0x109}
# The configuration is each machine's own; what both have keeps its type.
CONFIG = "field devui_config_t."


# The values that are each machine's own, and why.
OTHER_VALUE = {"macro DEVUI_DB_QUEUE_FLASH_MAX"}  # a disk is not 16 KB of NVS


def base(key):
    return re.sub(r" \[.*\]$", "", key)


def items(text):
    text = re.sub(r"^DEVUI_API ", "", text, flags=re.M)
    out = {}
    for key, body in api_snapshot.c_items(text):
        if base(key) in ("macro DEVUI_API", "macro DEVUI_CONFIG_DEFAULT", "macro DEVUI_CONFIG_DEFAULT_"):
            continue
        out.setdefault(base(key), body)
    return out


def compare(board_text, pc_text):
    board, pc = items(board_text), items(pc_text)
    bad = []
    for key, body in board.items():
        if key in BOARD_ONLY or key.startswith(CONFIG) and key not in pc:
            continue
        if key not in pc:
            bad.append(f"falta no computador: {key}")
        elif pc[key] != body and key not in OTHER_VALUE:
            bad.append(f"diferente: {key}: {body!r} na placa, {pc[key]!r} no computador")
    for key in pc:
        name = key.split(" ", 1)[1]
        if key not in board and key not in PC_ONLY and not DIRECT.match(key) and not key.startswith(CONFIG) and \
                not (key.startswith("macro ") and name in ERRORS):
            bad.append(f"falta na placa: {key}")
    for name, value in ERRORS.items():
        m = re.fullmatch(rf"#define {name} \(?(-?\w+)\)?", pc.get(f"macro {name}", ""))
        if not m or int(m.group(1), 0) != value:
            bad.append(f"valor do erro {name}")
    # the order of the fields and of the enumerators is part of the layout
    for kind in ("field ", "enumerator "):
        a = [k for k in board if k.startswith(kind) and k in pc and not k.startswith(CONFIG)]
        b = [k for k in pc if k.startswith(kind) and k in board and not k.startswith(CONFIG)]
        if a != b:
            bad.append(f"ordem diferente: {kind.strip()}")
    if next((k for k in pc if k.startswith(CONFIG)), None) != CONFIG + "struct_size":
        bad.append("struct_size não é o primeiro campo de devui_config_t")
    return bad


def exported(pc_text):
    """Every function of the header is exported by the shared library."""
    return [l for l in re.findall(r"^(?!DEVUI_API)[\w ]+[ *]devui_\w+\(.*", pc_text, flags=re.M)
            if not l.startswith(("typedef", "static inline"))]


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    fails = 0

    def check(cond, what):
        nonlocal fails
        print(("ok   " if cond else "FAIL ") + what)
        fails += not cond

    with open(api_snapshot.HEADER, encoding="utf-8") as f:
        board = f.read()
    with open(PC, encoding="utf-8") as f:
        pc = f.read()
    bad = compare(board, pc)
    check(not bad, "os dois contratos conferem" + "".join("\n       " + b for b in bad))
    check(not exported(pc), f"toda função é exportada {exported(pc)}")
    check(sum(k.startswith("function ") for k in items(pc)) >= 30, "o leitor viu as funções")
    with open(os.path.join(ROOT, "ports", "esp-idf", "devui_file", "include", "devui_file.h"), encoding="utf-8") as f:
        arquivo = re.findall(r"^(?:devui_file_err_t|const char \*) ?(devui_file_\w+)\(", f.read(), flags=re.M)
    with open(os.path.join(ROOT, "core", "include", "devui", "devui_thing.h"), encoding="utf-8") as f:
        esquema = re.findall(r"^(?:int|void|bool|uint32_t) \*?(devui_thing_\w+)\(", f.read(), flags=re.M)
    esquema.append("devui_schema_lists")  # devui_schema.h: the header of a schema with lists names it
    check(len(esquema) == 12, "o leitor viu as funções do esquema")
    with open(os.path.join(ROOT, "ports", "pc", "package", "exports.txt"), encoding="utf-8") as f:
        exporta = f.read().split()
    quer = sorted([k.split(" ")[1] for k in items(pc) if k.startswith("function ")] + arquivo + esquema)
    check(exporta == quer, f"exports.txt tem todas as funções públicas, e só elas {set(exporta) ^ set(quer)}")

    def planted(what, old, new, text=pc):
        check(text.count(old) == 1, f"controle bem plantado: {what}")
        broken = text.replace(old, new)
        got = compare(board, broken) if text is pc else compare(broken, pc)
        check(bool(got) or bool(exported(broken)), f"reprova: {what}")

    planted("função retirada", "DEVUI_API devui_err_t devui_pair_begin(void);\n", "")
    planted("função não exportada", "DEVUI_API devui_err_t devui_pair_begin(void);", "devui_err_t devui_pair_begin(void);")
    planted("valor de uma constante", "#define DEVUI_REQUEST 0x20u", "#define DEVUI_REQUEST 0x40u")
    planted("valor de um erro", "#define DEVUI_E_TIMEOUT 0x107", "#define DEVUI_E_TIMEOUT 0x108")
    planted("evento no meio do enum", "    DEVUI_EV_ONLINE = 0, ", "    DEVUI_EV_ZERO, DEVUI_EV_ONLINE,")
    planted("tipo de um campo", "    uint32_t conn; ", "    uint64_t conn; ")
    planted("campos trocados", "    bool open;\n    uint8_t role;", "    uint8_t role;\n    bool open;")
    planted("struct_size fora do começo", "    size_t struct_size;", "    int antes; size_t struct_size;")
    planted("adição só na placa", "devui_err_t devui_pair_begin(void);",
            "devui_err_t devui_pair_begin(void);\ndevui_err_t devui_nova(void);", board)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())

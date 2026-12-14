#!/usr/bin/env python3
"""BearSSL's calls in the ESP8266 port (arduino/src/devui_esp8266.cpp, decision 26 of 18/10): each one that computes
(the engine's, the reset that seeds the DRBG and writes the ClientHello, the flush that encrypts a record, the curves)
runs on the port's stack, through a thunk (devui_thunk_<fn>, DEVUI_8266_THUNK), or inside a function that only a
thunk calls (the port's ECDSA); called directly, it would run on the 4 KB of loop()'s. Directly, only those listed in
DIRECT: the context's setters and getters, which compute nothing, and the small hashes of the port (SHA-1 and SHA-256,
~0.6 KB of frames), the DRBG of the key's birth (once, in begin) among them. A call of BearSSL not listed fails, so a
new one is looked at before it lands.

And the guard below that stack (decisions 27 and 28 of 19/10): each thunk, on its way out of the outermost call, is
back on the caller's stack before it calls devui_8266_stack_check (the whole guard, stack_guard_ok, and
devui_8266_stack_smashed when written), with fn's result (a2, a3) kept around it; inside one call, the guard is
checked after each step the port sees (GUARDED_STEPS: the callbacks of the chain and each multiplication of points,
the curves the engine and the chain get being EC_GUARDED, and those of the device's key, in devui_8266_sign_raw,
pub_raw and verify_raw, EC_P256_GUARDED: decision 30), and reported from the caller's stack; and the message of an
overflow goes straight to the FIFOs of UART0 and UART1 (USF(0) and USF(1), as the core's postmortem: decision 32),
never through ets_printf, os_printf or Serial, which the core drops without the debug output on. EC_GUARDED is
br_ec_all_m15 entry for entry, and EC_P256_GUARDED br_ec_p256_m15 (ec_guarded_problems): each field of br_ec_impl in
its place, each wrapper handing its own arguments, in order, to the same entry of the one under it and returning what
it returned, the guard checked after each multiplication (not before), and the same curves (generator and order have
one type, so a swap of the two compiles). Each byte of the message waits for room in its FIFO first.

    python tests/test_bssl_stack_8266.py [devui_esp8266.cpp]

Each run checks first that copies with a direct br_ssl_engine_flush, with the ECDSA's verify left without its thunk,
with the thunk's check taken out, with the message through ets_printf, with the message on UART0 only, with the
engine's curves back to br_ec_all_m15, with a multiplication without its check (of the engine's and of the key's),
with the signature, the public key or the check of a point back on br_ec_p256_m15, the check of a signature on
br_ec_get_default, UART1's FIFO written with no wait, ecp_muladd returning 1, ecg_mulgen returning 0, the guard checked
before ecp_mul's multiplication, EC_GUARDED with generator and order
swapped, with ecg_order asking the generator, with muladd's x and y swapped and without Curve25519, and
EC_P256_GUARDED with generator and order swapped, with muladd's x and y swapped, with a second curve and with ecp_xoff
asking br_ec_all_m15, fail (the control)."""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PORT = os.path.join(ROOT, "arduino", "src", "devui_esp8266.cpp")

# what may run on the caller's stack: no computation, or a small one (the frames measured from the prologues of the
# core's libbearssl.a 3.1.2: sha2small_round 384 B, sha2small_out 128 B, hmac_drbg_update 464 B)
DIRECT = {
    "br_ssl_client_zero", "br_ssl_engine_current_state", "br_ssl_engine_last_error", "br_ssl_engine_add_flags",
    "br_ssl_engine_set_versions", "br_ssl_engine_set_suites", "br_ssl_engine_set_hash",
    "br_ssl_engine_set_prf_sha256", "br_ssl_engine_set_default_aes_gcm", "br_ssl_engine_set_default_chapol",
    "br_ssl_engine_set_ec", "br_ssl_engine_set_ecdsa", "br_ssl_engine_set_x509", "br_ssl_engine_set_buffers_bidi",
    "br_ssl_engine_get_mfln_negotiated",
    "br_x509_minimal_init", "br_x509_minimal_set_ecdsa", "br_x509_minimal_set_hash",
    "br_x509_minimal_set_time_callback",
    "br_sha256_init", "br_sha256_update", "br_sha256_out", "br_sha1_init", "br_sha1_update", "br_sha1_out",
    "br_hmac_drbg_init", "br_hmac_drbg_generate",
}
# the functions only a thunk calls (DEVUI_8266_THUNK(devui_8266_...)): their bodies run on the port's stack
THUNKED_BODIES = ("devui_8266_sign_raw", "devui_8266_pub_raw", "devui_8266_verify_raw")


def strip_comments(text):
    """Comments out, their line breaks kept (the lines reported are the file's)."""
    return re.sub(r"/\*.*?\*/|//[^\n]*", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)


def body_spans(text, names):
    """The spans of the bodies of the functions named (defined at the file's level)."""
    spans = []
    for name in names:
        m = re.search(r"^[^\n;]*\b" + name + r"\s*\([^;{]*\)\s*\{", text, re.M)
        if m is None:
            raise ValueError(f"{name}: definição não achada no porte")
        depth, i = 1, m.end()
        while depth:
            depth += {"{": 1, "}": -1}.get(text[i], 0)
            i += 1
        spans.append((m.start(), i))
    return spans


def direct_calls(text):
    """The BearSSL functions called by name outside the thunked bodies: (name, line)."""
    code = strip_comments(text)
    spans = body_spans(code, THUNKED_BODIES)
    out = []
    for m in re.finditer(r"(?<![\w.>])(br_\w+)\s*\(", code):
        if any(a <= m.start() < b for a, b in spans):
            continue
        out.append((m.group(1), code.count("\n", 0, m.start()) + 1))
    return out


def thunks(text):
    return set(re.findall(r"^DEVUI_8266_THUNK\((\w+)\);", strip_comments(text), re.M))


def thunk_macro(code):
    """The lines of DEVUI_8266_THUNK's assembly, as strings: [instruction, ...] (the comments already out)."""
    m = re.search(r"#define DEVUI_8266_THUNK\(fn\)(.*?)\n\s*\)\n", code, re.S)
    if m is None:
        return None
    return [re.sub(r"\s+", " ", x).strip() for x in re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1).replace('" #fn "', "FN"))]


def guard_problems(text):
    """What is missing of the guard's check in the thunk and of the message's way out (decisions 27 and 28)."""
    code = strip_comments(text)
    bad = []
    asm = thunk_macro(code)
    if asm is None:
        return ["DEVUI_8266_THUNK: macro não achada no porte"]
    ins = [x.replace("\\n", "").strip() for x in asm]
    ins = [x for x in ins if x]
    try:
        first = ins.index("call0 FN")
        end = ins.index("ret", first)
    except ValueError:
        return ["DEVUI_8266_THUNK: sem a chamada de fn seguida de ret"]
    out = ins[first + 1:end]
    want = ["l32i a1, a15, 8", "s32i a2, a1, 0", "s32i a3, a1, 4", "call0 devui_8266_stack_check",
            "l32i a2, a1, 0", "l32i a3, a1, 4"]
    pos = []
    for w in want:
        pos.append(out.index(w) if w in out else -1)
    if -1 in pos or pos != sorted(pos):
        bad.append("DEVUI_8266_THUNK: a saída da chamada de fora não volta à pilha de quem chama, guarda a2/a3, chama "
                   "devui_8266_stack_check e restaura a2/a3, nessa ordem (a guarda inteira, decisão 27)")
    try:
        (chk_a, chk_b), = body_spans(code, ("devui_8266_stack_check",))
        chk = code[chk_a:chk_b]
        if "stack_guard_ok" not in chk or "devui_8266_stack_smashed" not in chk:
            bad.append("devui_8266_stack_check: não confere stack_guard_ok nem chama devui_8266_stack_smashed")
    except ValueError as e:
        bad.append(str(e))
    try:
        (sm_a, sm_b), = body_spans(code, ("devui_8266_stack_smashed",))
        sm = code[sm_a:sm_b]
        for f in ("ets_printf", "os_printf", "printf", "Serial", "ets_putc", "DEBUG_ESP_PORT"):
            if re.search(r"\b" + f + r"\b", sm):
                bad.append(f"devui_8266_stack_smashed: {f}, que o core descarta sem o debug ligado; escreva direto no "
                           "UART0 (decisão 28)")
        if "uart_say_P" not in sm or "__stack_chk_fail" not in sm:
            bad.append("devui_8266_stack_smashed: sem uart_say_P ou sem __stack_chk_fail")
        (put_a, put_b), = body_spans(code, ("uart_put",))
        put = code[put_a:put_b]
        for n in (0, 1):
            w = re.search(r"\bUSF\(" + str(n) + r"\)\s*=", put)
            if not w:
                bad.append(f"uart_put: não escreve no FIFO do UART{n} (USF({n})); o postmortem do core escreve nos "
                           "dois (decisões 28 e 32)")
                continue
            # and waits for room first, as the core's uart1_write_char_d: the message is longer than the FIFO's 128 B
            room = r"while\s*\(\s*\(\s*\(\s*USS\(" + str(n) + r"\)\s*>>\s*USTXC\s*\)\s*&\s*0xff\s*\)\s*>=\s*0x7e\s*\)"
            writes = list(re.finditer(r"\bUSF\(" + str(n) + r"\)\s*=", put))
            if len(writes) != 1 or not any(x.end() <= w.start() for x in re.finditer(room, put)):
                bad.append(f"uart_put: escreve em USF({n}) sem esperar vaga no FIFO (USS({n}) >= 0x7e) antes; a "
                           "mensagem passa dos 128 B do FIFO")
    except ValueError as e:
        bad.append(str(e))
    bad += inside_problems(code)
    return bad


# the steps inside one of BearSSL's calls after which the guard is checked too: the port's callbacks of the chain and
# the multiplications of points of EC_GUARDED and of EC_P256_GUARDED
GUARDED_STEPS = ("xw_start_cert", "xw_append", "xw_end_cert", "xw_end_chain", "ecg_mul", "ecg_mulgen", "ecg_muladd",
                 "ecp_mul", "ecp_mulgen", "ecp_muladd")


def inside_problems(code):
    bad = []
    for name in GUARDED_STEPS:
        try:
            (a, b), = body_spans(code, (name,))
        except ValueError as e:
            bad.append(str(e))
            continue
        if not re.search(r"\bguard_point\s*\(", code[a:b]):
            bad.append(f"{name}: sem guard_point; um estouro nesse passo segue até o fim da chamada (decisão 27)")
    try:
        (a, b), = body_spans(code, ("guard_point",))
        if "stack_guard_ok" not in code[a:b] or "devui_8266_stack_smashed_inside" not in code[a:b]:
            bad.append("guard_point: não confere stack_guard_ok nem chama devui_8266_stack_smashed_inside")
    except ValueError as e:
        bad.append(str(e))
    # the curves the engine and the chain get are the guarded ones, never br_ec_all_m15 itself
    for call in re.finditer(r"\b(br_ssl_engine_set_ec|br_x509_minimal_set_ecdsa)\s*\(([^;]*)\)\s*;", code):
        if "EC_GUARDED" not in call.group(2):
            bad.append(f"{call.group(1)}: curvas sem EC_GUARDED; a guarda não é conferida depois de cada multiplicação")
    if len(re.findall(r"\b(?:br_ssl_engine_set_ec|br_x509_minimal_set_ecdsa)\s*\(", code)) < 2:
        bad.append("br_ssl_engine_set_ec/br_x509_minimal_set_ecdsa: não achadas no porte")
    # and the device's key (the thunked bodies) on the guarded P-256 only, never on one of BearSSL's tables of curves
    for name in THUNKED_BODIES:
        try:
            (a, b), = body_spans(code, (name,))
        except ValueError as e:
            bad.append(str(e))
            continue
        # any of BearSSL's tables or its default (br_ec_get_default), not only the ones named today
        raw = sorted(set(re.findall(r"\bbr_ec_\w+", code[a:b])) - EC_NOT_TABLES)
        if raw or "EC_P256_GUARDED" not in code[a:b]:
            bad.append(f"{name}: curvas {raw or 'nenhuma'} em vez de EC_P256_GUARDED; a guarda não é conferida "
                       "depois de cada multiplicação da chave (decisão 30)")
    # from inside, the report goes back to the caller's stack first (save), as the thunk's does
    m = re.search(r'devui_8266_stack_smashed_inside:\\n"(.*?)\.size devui_8266_stack_smashed_inside', code, re.S)
    ins = [re.sub(r"\s+", " ", x.replace("\\n", "")).strip() for x in re.findall(r'"([^"]*)"', m.group(1))] if m else []
    want = ["l32i a15, a15, 8", "mov a1, a15", "call0 devui_8266_stack_smashed"]
    if not all(w in ins for w in want) or [ins.index(w) for w in want] != sorted(ins.index(w) for w in want):
        bad.append("devui_8266_stack_smashed_inside: não volta à pilha de quem chama (save) antes do relato")
    return bad


# br_ec_impl's fields after supported_curves, in bearssl_ec.h's order (the core 3.1.2's), and the curves of
# br_ec_all_m15 there (its supported_curves, 0x23800000 in the core's libbearssl.a: bits 23, 24, 25 and 29)
EC_FIELDS = ("generator", "order", "xoff", "mul", "mulgen", "muladd")
EC_CURVES = {"BR_EC_secp256r1", "BR_EC_secp384r1", "BR_EC_secp521r1", "BR_EC_curve25519"}
# the guarded tables: (the table, the one under it, its wrappers' prefix, the curves of the one under it, those of
# br_ec_p256_m15 being 1 << BR_EC_secp256r1; and the place the message names, guard_point's argument)
EC_TABLES = (("EC_GUARDED", "br_ec_all_m15", "ecg_", EC_CURVES, "GUARD_AT_EC"),
             ("EC_P256_GUARDED", "br_ec_p256_m15", "ecp_", {"BR_EC_secp256r1"}, "GUARD_AT_KEY"))
# the fields that multiply: the guard is checked after the one under it returns, before the wrapper does
EC_MULS = ("mul", "mulgen", "muladd")
# BearSSL's names of br_ec_ that are no table of curves (in the device key's bodies, beside EC_P256_GUARDED)
EC_NOT_TABLES = {"br_ec_private_key", "br_ec_public_key", "br_ec_compute_pub"}


def ec_guarded_problems(code):
    return [b for t in EC_TABLES for b in ec_table_problems(code, *t)]


def ec_table_problems(code, table, base, prefix, want_curves, where):
    """table is base entry for entry: each field in its place, each <prefix><field> handing its own arguments, in their
    order, to base.<field>, and returning what it returned (one return: the call itself, or the variable it was
    stored in), and the same curves (generator and order have the same type: swapped, they still compile); in the
    multiplications, guard_point(where) between that call and the return (after the step, so the step's own overflow
    is caught)."""
    m = re.search(r"\bconst\s+br_ec_impl\s+" + table + r"\s*=\s*\{(.*?)\}\s*;", code, re.S)
    if m is None:
        return [f"{table}: definição não achada no porte"]
    body = m.group(1)
    depth, cut = 0, None
    for i, ch in enumerate(body):
        depth += {"(": 1, ")": -1}.get(ch, 0)
        if ch == "," and depth == 0:
            cut = i
            break
    if cut is None:
        return [f"{table}: inicializador sem supported_curves seguido das funções"]
    bad = []
    curves = set(re.findall(r"\bBR_EC_\w+", body[:cut]))
    if curves != want_curves:
        bad.append(f"{table}: supported_curves {sorted(curves)}, não as de {base} {sorted(want_curves)}")
    fns = [x.strip() for x in body[cut + 1:].split(",")]
    if fns != [prefix + f for f in EC_FIELDS]:
        bad.append(f"{table}: funções {fns}, não {prefix}<campo> na ordem de br_ec_impl {list(EC_FIELDS)}")
    for f in EC_FIELDS:
        name = prefix + f
        try:
            (a, b), = body_spans(code, (name,))
        except ValueError as e:
            bad.append(str(e))
            continue
        fn = code[a:b]
        sig = re.search(name + r"\s*\(([^)]*)\)", fn)
        params = [re.findall(r"\w+", p)[-1] for p in sig.group(1).split(",")] if sig else []
        calls = re.findall(r"\b(br_ec_\w+)\s*\.\s*(\w+)\s*\(([^)]*)\)", fn)
        args = [[x.strip() for x in c[2].split(",")] for c in calls]
        if [c[:2] for c in calls] != [(base, f)] or args != [params]:
            bad.append(f"{name}: não passa ({', '.join(params)}) a {base}.{f}, e só a ela, na mesma ordem")
            continue
        call = re.search(r"\b" + base + r"\s*\.\s*" + f + r"\s*\(", fn)
        rets = list(re.finditer(r"\breturn\b\s*([^;]*);", fn))
        var = re.search(r"\b(\w+)\s*=\s*$", fn[:call.start()])
        if len(rets) != 1 or not (rets[0].start(1) == call.start() and fn[call.start():rets[0].end(1)].endswith(")")
                                  or var is not None and rets[0].group(1).strip() == var.group(1)):
            bad.append(f"{name}: não devolve o que {base}.{f} devolveu (um return só, da chamada ou da variável dela)")
            continue
        if f in EC_MULS:
            gps = [(g.start(), g.group(1)) for g in re.finditer(r"\bguard_point\s*\(\s*(\w*)\s*\)", fn)]
            if [w for _, w in gps] != [where] or not call.start() < gps[0][0] < rets[0].start():
                bad.append(f"{name}: sem guard_point({where}) só uma vez, depois de {base}.{f} e antes do return "
                           "(decisões 27 e 30)")
    return bad


def check(text):
    bad = guard_problems(text) + ec_guarded_problems(strip_comments(text))
    for name, line in direct_calls(text):
        if name not in DIRECT:
            bad.append(f"linha {line}: {name} chamada direto, na pilha de quem chama (loop(): 4 KB); use "
                       f"devui_thunk_{name} (DEVUI_8266_THUNK) ou, se não calcula nada, ponha em DIRECT")
    for name in sorted(set(THUNKED_BODIES) - thunks(text)):
        bad.append(f"{name}: sem DEVUI_8266_THUNK; seu corpo não roda na pilha do porte")
    for name in sorted(re.findall(r"\bdevui_thunk_(\w+)\s*\(", strip_comments(text))):
        if name not in thunks(text):
            bad.append(f"devui_thunk_{name}: chamada sem DEVUI_8266_THUNK({name})")
    return bad


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else PORT
    with open(path, encoding="utf-8") as f:
        text = f.read()
    # the control: the same file with the flush called directly, and a thunk with no DEVUI_8266_THUNK, must fail
    control = text.replace("DEVUI_8266_THUNK(devui_8266_verify_raw);", "", 1)
    control += "\nvoid control_flush(br_ssl_engine_context *e)\n{\n    br_ssl_engine_flush(e, 0);\n}\n"
    flagged = check(control)
    if not any("br_ssl_engine_flush chamada direto" in b for b in flagged) or \
            not any(b.startswith("devui_8266_verify_raw: sem") for b in flagged):
        print("controle: o teste não reprovou a cópia com o flush direto e o thunk do ECDSA tirado")
        return 1
    # the thunk's check taken out, the message through ets_printf or on UART0 only, the engine's curves back to
    # br_ec_all_m15, a multiplication (the engine's, the key's) without its check, and the key's three calls back on
    # br_ec_p256_m15 (decisions 27, 28, 30 and 32): each copy must differ from the file and fail with its message
    controls = [
        (text.replace("call0 devui_8266_stack_check", "nop", 1), "DEVUI_8266_THUNK: a saída"),
        (text.replace('uart_say_P(PSTR("\\nFATAL ERROR', 'ets_printf(PSTR("\\nFATAL ERROR', 1),
         "devui_8266_stack_smashed: ets_printf"),
        (re.sub(r"(uart_put\(char c\)\s*\{.*?)USF\(1\) = c;", r"\1", text, count=1, flags=re.S),
         "uart_put: não escreve no FIFO do UART1"),
        (text.replace("br_ssl_engine_set_ec(ENG, &EC_GUARDED)", "br_ssl_engine_set_ec(ENG, &br_ec_all_m15)", 1),
         "br_ssl_engine_set_ec: curvas"),
        (re.sub(r"(ecg_muladd\([^)]*\)\s*\{[^}]*?)guard_point\(GUARD_AT_EC\);", r"\1", text, count=1),
         "ecg_muladd: sem guard_point"),
        (re.sub(r"(ecp_mulgen\([^)]*\)\s*\{[^}]*?)guard_point\(GUARD_AT_KEY\);", r"\1", text, count=1),
         "ecp_mulgen: sem guard_point"),
        (text.replace("br_ecdsa_i15_sign_raw(&EC_P256_GUARDED,", "br_ecdsa_i15_sign_raw(&br_ec_p256_m15,", 1),
         "devui_8266_sign_raw: curvas ['br_ec_p256_m15']"),
        (text.replace("br_ec_compute_pub(&EC_P256_GUARDED,", "br_ec_compute_pub(&br_ec_p256_m15,", 1),
         "devui_8266_pub_raw: curvas ['br_ec_p256_m15']"),
        (text.replace("return (int)EC_P256_GUARDED.mul(q,", "return (int)br_ec_p256_m15.mul(q,", 1),
         "devui_8266_verify_raw: curvas ['br_ec_p256_m15']"),
        # BearSSL's default table (a name the list of tables does not have), the FIFO of UART1 written with no wait
        # for room, a multiplication's result not handed back (the check of a signature would accept any), and the
        # guard checked before the multiplication, not after (decisions 27, 28, 30 and 32)
        (text.replace("br_ecdsa_i15_vrfy_raw(&EC_P256_GUARDED,", "br_ecdsa_i15_vrfy_raw(br_ec_get_default(),", 1),
         "devui_8266_verify_raw: curvas ['br_ec_get_default']"),
        (re.sub(r"(uart_put\(char c\)\s*\{.*?)while \(\(\(USS\(1\)[^\n]*\n\s*\}\n", r"\1", text, count=1, flags=re.S),
         "uart_put: escreve em USF(1) sem esperar"),
        (re.sub(r"(ecp_muladd\([^)]*\)\s*\{[^}]*?)return r;", r"\1return 1;", text, count=1),
         "ecp_muladd: não devolve o que br_ec_p256_m15.muladd devolveu"),
        (re.sub(r"(ecg_mulgen\([^)]*\)\s*\{[^}]*?)return n;", r"\1return 0;", text, count=1),
         "ecg_mulgen: não devolve o que br_ec_all_m15.mulgen devolveu"),
        (re.sub(r"(ecp_mul\([^)]*\)\s*\{\s*)(uint32_t r = [^;]*;)(\s*)(guard_point\(GUARD_AT_KEY\);)", r"\1\4\3\2",
                text, count=1),
         "ecp_mul: sem guard_point(GUARD_AT_KEY) só uma vez, depois"),
    ]
    for c, want in controls:
        if c == text or not any(b.startswith(want) for b in check(c)):
            print(f"controle: o teste não reprovou a cópia que devia dar \"{want}\" (ou a cópia não mudou nada)")
            return 1
    # EC_GUARDED with generator and order swapped (same type: it compiles), ecg_order asking the generator, muladd's
    # x and y swapped, and Curve25519 left out of the curves: each must fail
    ec_controls = [
        text.replace("ecg_generator, ecg_order, ecg_xoff", "ecg_order, ecg_generator, ecg_xoff", 1),
        text.replace("return br_ec_all_m15.order(curve, len);", "return br_ec_all_m15.generator(curve, len);", 1),
        text.replace("br_ec_all_m15.muladd(a, b, len, x, xlen, y, ylen, curve)",
                     "br_ec_all_m15.muladd(a, b, len, y, ylen, x, xlen, curve)", 1),
        text.replace(" |\n                                          (1u << BR_EC_curve25519)", "", 1),
        text.replace("ecp_generator, ecp_order, ecp_xoff", "ecp_order, ecp_generator, ecp_xoff", 1),
        text.replace("br_ec_p256_m15.muladd(a, b, len, x, xlen, y, ylen, curve)",
                     "br_ec_p256_m15.muladd(a, b, len, y, ylen, x, xlen, curve)", 1),
        text.replace("{(uint32_t)(1u << BR_EC_secp256r1),",
                     "{(uint32_t)((1u << BR_EC_secp256r1) | (1u << BR_EC_secp384r1)),", 1),
        text.replace("return br_ec_p256_m15.xoff(curve, len);", "return br_ec_all_m15.xoff(curve, len);", 1),
    ]
    if any(c == text or not ec_guarded_problems(strip_comments(c)) for c in ec_controls):
        print("controle: o teste não reprovou EC_GUARDED com generator e order trocados, com ecg_order pedindo o "
              "gerador, com x e y trocados no muladd ou sem a Curve25519, ou EC_P256_GUARDED com generator e order "
              "trocados, com x e y trocados no muladd, com uma segunda curva ou com ecp_xoff pedindo a br_ec_all_m15")
        return 1
    bad = check(text)
    for b in bad:
        print(b)
    if bad:
        return 1
    n = len(direct_calls(text))
    print(f"test_bssl_stack_8266: ok ({n} chamadas diretas, todas de DIRECT; {len(thunks(text))} thunks)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

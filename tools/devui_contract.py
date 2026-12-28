#!/usr/bin/env python3
"""The binary contract of the screen and the history (thingface-hub docs/protocol/contrato-1.md, P95): validation, canonical form,
hash, and the two generated files. It is the module behind `devui contract` (tools/devui.py) and it never touches the
network. Python's standard library only.

    normalize(source)      the contract with every default filled in, in wire units (§2), or ContractError with the
                           refusal code of the spec, the field and the reason
    canonical(c), digest(c)      the canonical JSON and its SHA-256
    check_versions(list)   the rules between versions of one contract (§2): the same name, type and scale per field,
                           and an enum that only grows at its end
    c_header(c)            the header of the firmware, C99 and C++11, over <devui/devui_contract.h>
    js_module(list)        the ES module of the page, with every version

**The C header** has the state's struct (<Name>State), the enum constants (<NAME>_<FIELD>_<VALUE>), the table of the
fields, the two static memories and `<name>_contract`, the devui_contract_t the SDK takes. A field whose name is a
reserved word of C or C++ gets a `_` at the end in the struct ("default" is the member default_); names that would
collide in C are refused (`c_name_clash`), only when generating.

*One copy of the memories.* The header may be included by any number of .c and .cpp files, and the memories must exist
once. A documented macro ("define X_IMPLEMENTATION in one file") was discarded: forgetting it, or defining it twice, is a link
error that says nothing to who wrote a sketch. A C++17 `inline` variable does not serve C nor the Arduino cores. So the linker
does it: the memories are common symbols (`__attribute__((common))`: every file reserves the same block, and the linker makes
one, whatever its flags), and the constants, which have an initializer and so cannot be common, are weak (one symbol
wins; the constants of the other files leave with --gc-sections, on by default in the ESP-IDF and in both Arduino
cores). Clang has no common symbols in C++: there the memories are weak too, and the second copy also needs --gc-sections to
leave. On Windows, whose object format has no weak definitions, the constants (and Clang's and MSVC's memories) are
selectany, which is the same.

**The JS module** is data only; the page's library brings the decoder. Its default export:

    { name: "thermostat",
      versions: { "2": {
        hash: "<64 hex>",                 the SHA-256 of the canonical form
        fields: [[name, type, to, extra]] in the contract's order; the name with its dot ("heat.relay");
                                          to: 1 screen, 2 history, 3 both;
                                          extra: the scale (decimal, decimal32), the list of values (enum), the max (text,
                                          bytes), or null
        historyOnly: false,               some field goes only to the history (§3: the samples never reach the page)
        screen: {alive, every, idle, whole} in ms, or null
        history: {buffer, every, guest, keep, live, send} or null: ms and bytes as in the canonical form (buffer -1 is
                                          "app"; send null is "now", or {bytes, samples, time} with 0 for none)
      } } }

A new version is one more key of `versions`; the names above do not change.
"""

import hashlib
import json
import math
import re
import struct

ABI = 1  # DEVUI_CONTRACT_ABI of the devui_contract.h the header is written for
MAX_FILE = 64 * 1024
NAME = r"[a-z][a-z0-9_]{0,31}"
SCREEN, HISTORY = 1, 2
INTS = ("int8", "uint8", "int16", "uint16", "int32", "uint32")
SIZE = {"bool": 1, "enum": 1, "int8": 1, "uint8": 1, "int16": 2, "uint16": 2, "int32": 4, "uint32": 4, "float": 4,
        "decimal": 2, "decimal32": 4, "ipv4": 4, "countdown": 2, "countup": 4}
DECIMALS = ("decimal", "decimal32")
NUMERIC = INTS + ("float",) + DECIMALS
UNIT = {"ms": 1, "s": 1000, "min": 60000, "h": 3600000, "d": 86400000}
SCALES = [10 ** i for i in range(7)]
# What the memory is counted with (§1.2): a chunk's header, the least chunks, and the interval between two confirmations
CHUNK, CHUNKS, ACK_MS = 16, 4, 60000
BLOCK_HEADER, QUEUE_HEADER = 27, 10  # §3.2; DEVUI_CONN_TXQ_HDR
SCREEN_HEADER = 1 + 4 + 10  # marks, version and number, and the whole state's hash, series and alive (§3)
DEFAULT_TXQ = 4096  # devui_conn.h, where the build sets no DEVUI_CONN_TXQ


class ContractError(Exception):
    """A refusal: `code` is the spec's (or c_name_clash, which is this tool's), `where` the
    place in the file and `why` the reason, in Portuguese as every message of the CLI."""

    def __init__(self, code, where, why):
        super().__init__(f"{where}: {why} ({code})" if where else f"{why} ({code})")
        self.code, self.where, self.why = code, where, why


def refuse(cond, code, where, why):
    if cond:
        raise ContractError(code, where, why)


def show(v):
    """A value of the file inside a message: short, and in ASCII."""
    s = json.dumps(v, ensure_ascii=True)
    return s if len(s) <= 60 else s[:57] + "..."


# ---------------------------------------------------------------------------------------------------------------------
# reading and normalizing (§1, §2)


def parse(raw):
    """The JSON of a contract's file (bytes). A repeated key and NaN, which Python would take, are refused: another
    reader could take the other value, and the hash would not be the same."""
    refuse(len(raw) > MAX_FILE, "bad_json", "", f"o arquivo tem {len(raw)} bytes; o máximo é {MAX_FILE}")

    def pairs(items):
        seen = {}
        for k, v in items:
            refuse(k in seen, "bad_json", "", f"a chave {show(k)} aparece duas vezes no mesmo objeto")
            seen[k] = v
        return seen

    def constant(x):
        raise ContractError("bad_json", "", f"{x} não é um número de JSON")

    try:
        return json.loads(raw.decode("utf-8"), object_pairs_hook=pairs, parse_constant=constant)
    except (UnicodeDecodeError, ValueError, RecursionError) as e:
        raise ContractError("bad_json", "", f"não é JSON em UTF-8: {e}")


def round_half_away(x):
    return int(math.floor(abs(x) + 0.5)) * (-1 if x < 0 else 1)


def duration(v, lo, hi, code, where):
    m = re.fullmatch(r"([0-9]{1,9})(ms|s|min|h|d)", v) if isinstance(v, str) else None
    refuse(m is None, code, where, f'esperava uma duração, como "500ms", "2s", "5min", "8h" ou "30d"; veio {show(v)}')
    n = int(m[1]) * UNIT[m[2]]
    refuse(not lo <= n <= hi, code, where, f"{v} fora da faixa, de {time_text(lo)} a {time_text(hi)}")
    return n


def integer(v, lo, hi, code, where):
    refuse(not isinstance(v, int) or isinstance(v, bool) or not lo <= v <= hi, code, where,
           f"esperava um inteiro de {lo} a {hi}; veio {show(v)}")
    return v


def flag(o, k, default, where):
    v = o.get(k, default)
    refuse(not isinstance(v, bool), "bad_" + k, f"{where}.{k}", f"esperava true ou false; veio {show(v)}")
    return v


def keys(o, allowed, where):
    refuse(not isinstance(o, dict), "bad_shape", where, f"esperava um objeto; veio {show(o)}")
    extra = sorted(set(o) - set(allowed))
    refuse(bool(extra), "unknown_key", where,
           f"chave desconhecida {', '.join(show(x) for x in extra)}; as que existem: {', '.join(allowed)}")


def norm_field(f, i):
    where = f"fields[{i}]"
    if isinstance(f, dict) and isinstance(f.get("name"), str):
        where += f" ({show(f['name'])[1:-1]})"
    keys(f, ["name", "type", "to", "scale", "null", "tolerance", "urgent", "values", "max"], where)
    name = f.get("name")
    refuse(not isinstance(name, str) or not re.fullmatch(NAME + r"(\." + NAME + ")?", name), "bad_name", where + ".name",
           "o nome leva minúsculas, algarismos e _, começa com letra, tem até 32 caracteres e no máximo um ponto "
           f"(grupo.campo); veio {show(name)}")
    t = f.get("type")
    refuse(not isinstance(t, str) or (t not in SIZE and t not in ("text", "bytes")), "bad_type", where + ".type",
           f"tipo desconhecido: {show(t)}; os que existem: {', '.join([*SIZE, 'text', 'bytes'])}")
    to = f.get("to", ["screen"])
    refuse(not isinstance(to, list) or not to or any(x not in ("screen", "history") for x in to)
           or len(set(to)) != len(to), "bad_to", where + ".to",
           f'esperava uma lista com "screen", "history" ou os dois; veio {show(to)}')
    dest = (SCREEN if "screen" in to else 0) | (HISTORY if "history" in to else 0)
    refuse(bool(dest & HISTORY) and t in ("countdown", "countup"), "history_type", where + ".to",
           f"{t} não vai ao histórico: o valor passa sozinho com o tempo")
    o = {"name": name, "to": dest, "type": t}
    accepts = {"name", "type", "to"}
    if t in DECIMALS:
        accepts |= {"scale", "null"}
        s = f.get("scale")
        refuse(type(s) is not int or s not in SCALES, "bad_scale", where + ".scale",
               f"{t} pede a escala: 1, 10, 100, 1000, 10000, 100000 ou 1000000; veio {show(s)}")
        o["scale"], o["null"] = s, flag(f, "null", False, where)
    if t == "enum":
        accepts.add("values")
        v = f.get("values")
        refuse(not isinstance(v, list) or not 1 <= len(v) <= 255
               or any(not isinstance(x, str) or not re.fullmatch(NAME, x) for x in v) or len(set(v)) != len(v),
               "bad_values", where + ".values", "enum pede de 1 a 255 nomes, sem repetição, cada um com minúsculas, "
                                                f"algarismos e _, até 32 caracteres; veio {show(v)}")
        o["values"] = list(v)
    if t in ("text", "bytes"):
        accepts.add("max")
        o["max"] = integer(f.get("max"), 1, 254 if t == "text" else 4000, "bad_max", where + ".max")
    if dest & SCREEN:
        accepts.add("urgent")
        o["urgent"] = flag(f, "urgent", False, where)
        if t in NUMERIC:
            accepts.add("tolerance")
            v = f.get("tolerance", 0)
            refuse(isinstance(v, bool) or not isinstance(v, (int, float)) or not 0 <= v <= 1e9, "bad_tolerance",
                   where + ".tolerance", f"esperava um número de 0 a 1000000000, na unidade do valor; veio {show(v)}")
            if t == "float":
                o["tolerance"] = struct.pack("<f", v).hex()
            elif t in DECIMALS:
                o["tolerance"] = round_half_away(v * o["scale"])
                refuse(o["tolerance"] > 2 ** 31 - 1, "bad_tolerance", where + ".tolerance",
                       f"{show(v)} vezes a escala {o['scale']} passa de 2147483647")
            else:
                refuse(v != int(v), "bad_tolerance", where + ".tolerance", f"em {t} a tolerância é inteira; veio {show(v)}")
                o["tolerance"] = int(v)
    extra = sorted(set(f) - accepts)
    refuse(bool(extra), "option_not_allowed", where, f"{', '.join(extra)} não vale para {t} com este destino")
    return o


def size_bytes(v, where):
    m = re.fullmatch(r"([0-9]{1,7})(B|KB)", v) if isinstance(v, str) else None
    refuse(m is None, "bad_buffer", where, f'esperava "app" ou um tamanho, como "512B" ou "2KB"; veio {show(v)}')
    n = int(m[1]) * (1024 if m[2] == "KB" else 1)
    refuse(not 64 <= n <= 1 << 20, "bad_buffer", where, f"{v} fora da faixa, de 64B a 1024KB")
    return n


def field_size(f):
    """The field's bytes on the wire at its longest (§1.1)."""
    return 1 + f["max"] if f["type"] == "text" else 2 + f["max"] if f["type"] == "bytes" else SIZE[f["type"]]


def sample_size(c):
    """§1.3: the sample at its longest."""
    return sum(field_size(f) for f in c["fields"] if f["to"] & HISTORY)


def screen_size(c):
    return sum(field_size(f) for f in c["fields"] if f["to"] & SCREEN)


def packet_samples(c):
    """The samples of the biggest packet `send` lets gather."""
    h, size = c["history"], sample_size(c)
    if not h["send"]:
        return 1
    s = h["send"]
    return min(([s["samples"]] if s["samples"] else []) + ([s["time"] // h["every"]] if s["time"] else [])
               + ([max(1, s["bytes"] // size)] if s["bytes"] else []))


def memory_needed(c):
    """The least `buffer` (§1.2, buffer_small): two packets and two intervals of confirmation, and the chunks' headers."""
    per_ack = -(-ACK_MS // c["history"]["every"])
    return max(2 * packet_samples(c), 2 * per_ack) * sample_size(c) + CHUNKS * CHUNK


def check_rates(c):
    s, h = c["screen"], c["history"]
    if s and h:
        a, b = max(s["every"], h["every"]), min(s["every"], h["every"])
        refuse(a % b != 0, "not_multiple", "screen.every, history.every",
               f"a maior ({time_text(a)}) tem de ser múltipla da menor ({time_text(b)}), para uma mensagem servir às duas")
    if h and h["buffer"] != -1:
        need = memory_needed(c)
        refuse(need > h["buffer"], "buffer_small", "history.buffer",
               f"{h['buffer']} B não guardam dois pacotes e dois intervalos de confirmação de 60 s: são precisos {need} B, "
               f"com amostras de {sample_size(c)} B")


SCREEN_KEYS = ["every", "alive", "whole", "idle"]
HISTORY_KEYS = ["every", "keep", "send", "live", "buffer", "guest"]


def norm_screen(s, where="screen"):
    keys(s, SCREEN_KEYS, where)
    every = duration(s.get("every", "2s"), 200, 3600000, "bad_every", where + ".every")
    alive = duration(s["alive"], 5000, 3600000, "bad_alive", where + ".alive") if "alive" in s else max(30000, every)
    whole = duration(s["whole"], 10000, 3600000, "bad_whole", where + ".whole") if "whole" in s else max(60000, every)
    refuse(alive < every, "bad_alive", where + ".alive", f"{time_text(alive)} é menor que every ({time_text(every)})")
    refuse(whole < every, "bad_whole", where + ".whole", f"{time_text(whole)} é menor que every ({time_text(every)})")
    idle = s.get("idle", "off")
    idle = 0 if idle == "off" else duration(idle, 10000, 86400000, "bad_idle", where + ".idle")
    return {"alive": alive, "every": every, "idle": idle, "whole": whole}


def norm_send(send, every, where):
    if send == "now":
        return None
    keys(send, ["time", "samples", "bytes"], where)
    refuse(not send, "bad_send", where, 'esperava "now", ou um objeto com time, samples ou bytes; veio {}')
    return {"bytes": integer(send["bytes"], 32, 4000, "bad_send", where + ".bytes") if "bytes" in send else 0,
            "samples": integer(send["samples"], 2, 10000, "bad_send", where + ".samples") if "samples" in send else 0,
            "time": duration(send["time"], every, 86400000, "bad_send", where + ".time") if "time" in send else 0}


def norm_history(h, where="history"):
    keys(h, HISTORY_KEYS, where)
    every = duration(h.get("every"), 1000, 86400000, "bad_every", where + ".every")
    send = norm_send(h.get("send", {"time": "1min"} if every < 60000 else "now"), every, where + ".send")
    guest = h.get("guest", "none")
    refuse(guest not in ("none", "read"), "bad_guest", where + ".guest", f'esperava "none" ou "read"; veio {show(guest)}')
    buffer = -1 if h.get("buffer") == "app" else size_bytes(h.get("buffer"), where + ".buffer")
    return {"buffer": buffer, "every": every, "guest": guest,
            "keep": duration(h.get("keep"), 3600000, 3650 * 86400000, "bad_keep", where + ".keep"),
            "live": flag(h, "live", True, where), "send": send}


def check_adjustment(kind, o):
    """The values of a remote adjustment ("screen" or "history"), each alone: the ranges of the file's. The rules between
    fields need the contract and the product's own adjustment, and are the cloud's."""
    if kind == "screen":
        for k, lo, hi in (("every", 200, 3600000), ("alive", 5000, 3600000), ("whole", 10000, 3600000), ("idle", 10000, 86400000)):
            if k in o and (k, o[k]) != ("idle", "off"):
                duration(o[k], lo, hi, "bad_" + k, f"screen.{k}")
        return
    if "every" in o:
        duration(o["every"], 1000, 86400000, "bad_every", "history.every")
    if "keep" in o:
        duration(o["keep"], 3600000, 3650 * 86400000, "bad_keep", "history.keep")
    if "send" in o:
        norm_send(o["send"], 1000, "history.send")
    refuse(o.get("guest", "none") not in ("none", "read"), "bad_guest", "history.guest",
           f'esperava "none" ou "read"; veio {show(o.get("guest"))}')


def normalize(src):
    """The contract in its canonical values (§2). The order of the checks is the reference's (gen_contrato.py), so a
    file with two mistakes gets the same code everywhere."""
    keys(src, ["format", "name", "version", "fields", "screen", "history"], "contrato")
    refuse(type(src.get("format")) is not int or src["format"] != 1, "bad_format", "format",
           f"esta CLI conhece o formato 1; veio {show(src.get('format'))}")
    name = src.get("name")
    refuse(not isinstance(name, str) or not re.fullmatch(NAME, name), "bad_name", "name",
           "o nome leva minúsculas, algarismos e _, começa com letra e tem até 32 caracteres; "
           f"veio {show(name)}")
    integer(src.get("version"), 1, 65535, "bad_version", "version")
    fs = src.get("fields")
    refuse(not isinstance(fs, list) or not 1 <= len(fs) <= 128, "bad_fields", "fields",
           "esperava uma lista de 1 a 128 campos")
    fields = [norm_field(f, i) for i, f in enumerate(fs)]
    names = [f["name"] for f in fields]
    for i, n in enumerate(names):
        refuse(n in names[:i], "repeated_name", f"fields[{i}]", f"o nome {n} já é de outro campo")
    groups = {n.split(".")[0] for n in names if "." in n}
    for i, n in enumerate(names):
        refuse(n in groups, "repeated_name", f"fields[{i}]", f"{n} é campo e também grupo ({n}.…)")
    for key, bit in (("screen", SCREEN), ("history", HISTORY)):
        has = any(f["to"] & bit for f in fields)
        refuse(key in src and not has, key + "_mismatch", key, f"há {key}, mas nenhum campo vai para lá")
        refuse(has and key not in src, key + "_mismatch", key, f'há campo com destino {key}, mas falta a chave "{key}"')
    c = {"fields": fields, "format": 1, "history": None, "name": name, "screen": None, "version": src["version"]}
    if "screen" in src:
        refuse(screen_size(c) > 4000, "screen_large", "fields",
               f"os campos da tela chegam a {screen_size(c)} B no pior caso; o máximo é 4000")
        c["screen"] = norm_screen(src["screen"])
    if "history" in src:
        c["history"] = norm_history(src["history"])
        refuse(sample_size(c) > 4000, "sample_large", "fields",
               f"a amostra chega a {sample_size(c)} B no pior caso; o máximo é 4000")
    check_rates(c)
    return c


def canonical(c):
    return json.dumps(c, sort_keys=True, separators=(",", ":"), ensure_ascii=True)


def digest(c):
    return hashlib.sha256(canonical(c).encode("ascii")).hexdigest()


def check_versions(contracts):
    """The versions of one contract, sorted by number; ContractError when they are not versions of each other (§2). A
    field is compared with the last version that had it, so leaving and coming back does not change its type."""
    cs = sorted(contracts, key=lambda c: c["version"])
    last = {}
    for i, c in enumerate(cs):
        v = f"versão {c['version']}"
        refuse(c["name"] != cs[0]["name"], "incompatible", v,
               f"é do contrato {c['name']}, e a versão {cs[0]['version']} é de {cs[0]['name']}")
        refuse(i > 0 and c["version"] == cs[i - 1]["version"], "incompatible", v, "veio em dois arquivos")
        for f in c["fields"]:
            where = f"{v}, campo {f['name']}"
            old, n = last.get(f["name"], (None, 0))
            if old:
                refuse(old["type"] != f["type"], "incompatible", where,
                       f"era {old['type']} na versão {n} e virou {f['type']}; use outro nome")
                refuse(old.get("scale") != f.get("scale"), "incompatible", where,
                       f"a escala era {old.get('scale')} na versão {n} e virou {f.get('scale')}; use outro nome")
                refuse(old.get("values", []) != f.get("values", [])[:len(old.get("values", []))], "incompatible",
                       where, f"os valores da versão {n} têm de continuar nas mesmas posições; os novos vão no fim")
            last[f["name"]] = (f, c["version"])
    return cs


# ---------------------------------------------------------------------------------------------------------------------
# text


def time_text(ms):
    """At most two units, rounded down: 22 h 2 min."""
    parts = []
    for name, n in (("d", 86400000), ("h", 3600000), ("min", 60000), ("s", 1000), ("ms", 1)):
        q, ms = divmod(ms, n)
        if q:
            parts.append(f"{q} {name}")
        elif parts:
            break
        if len(parts) == 2:
            break
    return " ".join(parts) or "0 s"


def account(c, pt=False):
    """The memory account, in lines: English for the header, Portuguese for the CLI."""
    def say(en, br):
        out.append(br if pt else en)

    n, size, out = len(c["fields"]), sample_size(c), []
    screens = sum(1 for f in c["fields"] if f["to"] & SCREEN)
    h = c["history"]
    if c["screen"]:
        say(f"screen: {screens} of the {n} fields, up to {screen_size(c)} B of values in a whole state",
            f"tela: {screens} dos {n} campos, até {screen_size(c)} B de valores no estado completo")
    if h:
        say(f"sample: {size} B at its longest, one every {time_text(h['every'])}",
            f"amostra: {size} B no pior caso, uma a cada {time_text(h['every'])}")
        s = h["send"]
        if s:
            p, limits = packet_samples(c), [f"{s['bytes']} B"] * bool(s["bytes"]) + [time_text(s["time"])] * bool(s["time"])
            en = " or ".join(limits + [f"{s['samples']} samples"] * bool(s["samples"]))
            br = " ou ".join(limits + [f"{s['samples']} amostras"] * bool(s["samples"]))
            say(f"packet: at {en}, whichever comes first: up to {p} samples, {p * size} B",
                f"pacote: com {br}, o que vier primeiro: até {p} amostras, {p * size} B")
        else:
            say("packet: none, each sample goes as it is made", "pacote: nenhum, cada amostra vai na hora")
        if h["buffer"] == -1:
            say("history memory: none here, the application keeps the samples",
                "memória do histórico: nenhuma aqui, o aplicativo guarda as amostras")
        else:
            fit, need = (h["buffer"] - CHUNKS * CHUNK) // size, memory_needed(c)
            time = time_text(fit * h["every"])
            say(f"history memory: {h['buffer']} B, {fit} samples after {CHUNKS} chunk headers of {CHUNK} B: {time} without the cloud",
                f"memória do histórico: {h['buffer']} B, {fit} amostras fora {CHUNKS} cabeçalhos de trecho de {CHUNK} B: {time} sem a nuvem")
            say(f"margin: {h['buffer'] - need} B above the {need} B the rules ask for",
                f"margem: {h['buffer'] - need} B acima dos {need} B que as regras pedem")
    say(f"send queue: DEVUI_CONN_TXQ of at least {queue_needed(c)} B",
        f"fila de envio: DEVUI_CONN_TXQ de pelo menos {queue_needed(c)} B")
    return out


def sample_variable(c):
    return any(f["to"] & HISTORY and f["type"] in ("text", "bytes") for f in c["fields"])


def sample_in_block(c):
    """A sample's bytes in a block, at its longest: a variable one has its size before it."""
    return sample_size(c) + (2 if sample_variable(c) else 0)


def queue_needed(c):
    """The send queue that takes a block with one sample, and the whole state."""
    return max(sample_in_block(c) + BLOCK_HEADER if c["history"] else 0,
               screen_size(c) + SCREEN_HEADER if c["screen"] else 0) + QUEUE_HEADER


# ---------------------------------------------------------------------------------------------------------------------
# the C header

RESERVED = set("""
auto break case char const continue default do double else enum extern float for goto if inline int long register restrict
return short signed sizeof static struct switch typedef union unsigned void volatile while
alignas alignof and and_eq asm bitand bitor bool catch char8_t char16_t char32_t class co_await co_return co_yield compl
concept const_cast consteval constexpr constinit decltype delete dynamic_cast explicit export false friend mutable
namespace new noexcept not not_eq nullptr operator or or_eq private protected public reinterpret_cast requires
static_assert static_cast template this thread_local throw true try typeid typename typeof typeof_unqual using virtual wchar_t
xor xor_eq
int8_t uint8_t int16_t uint16_t int32_t uint32_t linux unix i386 errno
""".split())
C_TYPE = {"bool": "bool", "enum": "uint8_t", "int8": "int8_t", "uint8": "uint8_t", "int16": "int16_t",
          "uint16": "uint16_t", "int32": "int32_t", "uint32": "uint32_t", "float": "float", "decimal": "float",
          "decimal32": "double", "countdown": "uint16_t", "countup": "uint32_t"}
C_NOTE = {"float": "NAN is null", "ipv4": "in the written order", "countdown": "seconds left", "countup": "seconds gone by"}


def c_member(name):
    return name + "_" if name in RESERVED else name


def camel(name):
    return "".join(p[:1].upper() + p[1:] for p in name.split("_"))


def c_declaration(f, member):
    t = f["type"]
    if t == "ipv4":
        d = f"uint8_t {member}[4];"
    elif t == "text":
        d = f"char {member}[{f['max'] + 1}];"
    elif t == "bytes":
        d = f"struct {{ uint16_t len; uint8_t data[{f['max']}]; }} {member};"
    else:
        d = f"{C_TYPE[t]} {member};"
    note = C_NOTE.get(t)
    if t in DECIMALS:
        note = f"steps of 1/{f['scale']}; NAN " + ("is null" if f["null"] else "goes as 0")
    elif t == "text":
        note = "UTF-8, ends in NUL"
    elif t == "enum":
        note = "one of the constants above"
    return d + (f" /* {note} */" if note else "")


def c_paths(c):
    """{field's name: its member in the struct, as heat.relay}; two that would be the same name are refused."""
    out, seen = {}, {}
    for f in c["fields"]:
        parts = f["name"].split(".")
        path = ".".join(c_member(p) for p in parts)
        for i in range(1, len(parts) + 1):  # the group too: the group int and the field int_
            sub, src = ".".join(path.split(".")[:i]), ".".join(parts[:i])
            refuse(seen.setdefault(sub, src) != src, "c_name_clash", f"campo {f['name']}",
                   f"em C, {src} e {seen[sub]} teriam o mesmo nome no struct ({sub}); mude um dos dois")
        out[f["name"]] = path
    return out


def c_constants(c):
    """[(enum field, [(constant, position)])]; two constants with the same name are refused."""
    up, out = c["name"].upper(), []
    seen = {f"{up}_CONTRACT_H": "o próprio arquivo gerado", f"{up}_CONTRACT_TXQ": "o próprio arquivo gerado"}
    for f in c["fields"]:
        if f["type"] == "enum":
            names = []
            for i, v in enumerate(f["values"]):
                n, src = f"{up}_{f['name'].replace('.', '_').upper()}_{v.upper()}", f"{f['name']} = {v}"
                refuse(n in seen, "c_name_clash", f"campo {f['name']}",
                       f"a constante {n} serviria a {src} e a {seen.get(n)}; mude um dos nomes")
                seen[n] = src
                names.append((n, i))
            out.append((f, names))
    return out


def c_struct(c, paths):
    """The struct's lines: a group is a nested struct where its first field is, whatever the order of the others."""
    out, done = [], set()
    for f in c["fields"]:
        group = f["name"].split(".")[0] if "." in f["name"] else None
        if group is None:
            out.append("    " + c_declaration(f, paths[f["name"]]))
        elif group not in done:
            done.add(group)
            out.append("    struct {")
            out += ["        " + c_declaration(g, paths[g["name"]].split(".")[1]) for g in c["fields"]
                    if g["name"].startswith(group + ".")]
            out.append(f"    }} {c_member(group)};")
    return out


def c_field(f, state, path):
    flags = [n for on, n in ((f["to"] & SCREEN, "DEVUI_CF_SCREEN"), (f["to"] & HISTORY, "DEVUI_CF_HISTORY"),
                             (f.get("urgent"), "DEVUI_CF_URGENT"), (f.get("null"), "DEVUI_CF_NULL")) if on]
    tol = f.get("tolerance", 0)
    if isinstance(tol, str):  # a float: its bits
        tol = int.from_bytes(bytes.fromhex(tol), "little")
    top = len(f["values"]) if f["type"] == "enum" else f.get("max", 0)  # an enum's: how many values it has
    return (f"    {{(uint32_t)offsetof({state}, {path}), {tol}u, {f.get('scale', 1)}u, {top}u, "
            f"DEVUI_CT_{f['type'].upper()}, {' | '.join(flags)}}},")


def c_header(c):
    """The header of one version (the highest, when there are several)."""
    refuse(c["name"] == "devui" or c["name"].startswith("devui_"), "c_name_clash", "name",
           f"em C, {c['name']}_contract e as constantes do contrato teriam nomes do próprio SDK (devui_); mude o nome do contrato")
    name, up, state = c["name"], c["name"].upper(), camel(c["name"]) + "State"
    paths, constants = c_paths(c), c_constants(c)
    s, h, n, h32 = c["screen"], c["history"], len(c["fields"]), bytes.fromhex(digest(c))
    size = sample_size(c)
    work = f"DEVUI_CONTRACT_WORK({screen_size(c)}u, {size}u, {n}u)"
    memory = h is not None and h["buffer"] != -1
    out = [f"/* The contract {name}, version {c['version']}. Generated by `devui contract gen`: do not edit, change the JSON and",
           " * generate again. It may be included by any number of C and C++ files; the memories below exist once.",
           " *"]
    out += [" *   " + x for x in account(c)]
    out += [" */", f"#ifndef {up}_CONTRACT_H", f"#define {up}_CONTRACT_H", "",
            "#include <stdbool.h>", "#include <stddef.h>", "#include <stdint.h>", "",
            "#include <devui/devui_config.h>", "#include <devui/devui_contract.h>", "",
            f"#if !defined(DEVUI_CONTRACT_ABI) || DEVUI_CONTRACT_ABI != {ABI}",
            '#error "this contract was generated for another version of the SDK: run devui contract gen of the installed one"',
            "#endif"]
    if h:
        out += ["#ifndef DEVUI_HAS_HISTORY",
                '#error "this contract has history, and the installed SDK does not: update the SDK"', "#endif"]
    out += ["", C_MACROS]
    out += ["#ifdef __cplusplus", 'extern "C" {', "#endif", ""]
    for f, names in constants:
        out += [f"/* {f['name']} */", "enum {"]
        out += [f"    {x} = {i}," for x, i in names[:-1]] + [f"    {names[-1][0]} = {names[-1][1]}"]
        out += ["};", ""]
    out += [f"typedef struct {state} {{", *c_struct(c, paths), f"}} {state};", ""]
    out += [f"#ifdef DEVUI_CONN_TXQ", f"#define {up}_CONTRACT_TXQ DEVUI_CONN_TXQ", "#else",
            f"#define {up}_CONTRACT_TXQ {DEFAULT_TXQ}u /* the default of devui_conn.h */", "#endif"]
    if h:
        out += [f"DEVUI_CONTRACT_ASSERT({sample_in_block(c)}u + {BLOCK_HEADER}u + {QUEUE_HEADER}u <= {up}_CONTRACT_TXQ, {name}_sample_fits,",
                f'                      "{name}: a sample does not fit the send queue, DEVUI_CONN_TXQ");']
    if s:
        out += [f"DEVUI_CONTRACT_ASSERT({screen_size(c)}u + {SCREEN_HEADER}u + {QUEUE_HEADER}u <= {up}_CONTRACT_TXQ, {name}_state_fits,",
                f'                      "{name}: a whole state does not fit the send queue, DEVUI_CONN_TXQ");']
    out += [f"#undef {up}_CONTRACT_TXQ", ""]
    out += [f"extern DEVUI_CONTRACT_WEAK const devui_contract_field_t {name}_contract_fields[{n}];",
            f"extern DEVUI_CONTRACT_WEAK const devui_contract_t {name}_contract; /* what publish() takes */", "",
            f"DEVUI_CONTRACT_MEMORY({name}_contract_work, {work});"]
    if memory:
        out.append(f"DEVUI_CONTRACT_MEMORY({name}_contract_history, {h['buffer']}u);")
    out += ["", f"DEVUI_CONTRACT_ONCE const devui_contract_field_t {name}_contract_fields[{n}] DEVUI_CONTRACT_FLASH = {{",
            "    /* offset, tolerance, scale, max, type, flags */",
            *[c_field(f, state, paths[f["name"]]) for f in c["fields"]], "};", ""]
    rates = [s[k] if s else 0 for k in SCREEN_KEYS] + [h["every"] if h else 0] \
        + [h["send"][k] if h and h["send"] else 0 for k in ("time", "samples", "bytes")]
    boolean = lambda v: "true" if v else "false"  # noqa: E731
    out += [f"DEVUI_CONTRACT_ONCE const devui_contract_t {name}_contract = {{",
            f'    "{name}", {name}_contract_fields, {n}u, {c["version"]}u,',
            "    {" + ", ".join(f"0x{b:02x}" for b in h32[:16]) + ",",
            "     " + ", ".join(f"0x{b:02x}" for b in h32[16:]) + "},",
            "    /* screen: every, alive, whole, idle; history: every, send.time, send.samples, send.bytes, live */",
            "    {" + ", ".join(f"{r}u" for r in rates) + f", {1 if h and h['live'] else 0}u}},",
            f"    (uint32_t)sizeof({state}), {size}u,",
            f"    {boolean(sample_variable(c))}, "
            f"{boolean(history_only(c))}, {boolean(h and h['buffer'] == -1)}, /* variable sample, history only, app */",
            f"    {name}_contract_work, (uint32_t)sizeof({name}_contract_work),",
            f"    {name}_contract_history, {h['buffer']}u" if memory else "    NULL, 0u",
            "};", "",
            "#ifdef __cplusplus", '} /* extern "C" */', "",
            "/* The contract of a state's type, for DevUI.publish(state) */",
            "template <typename State> struct devui_contract_of;",
            f"template <> struct devui_contract_of<{state}> {{",
            f"    static const devui_contract_t *get() {{ return &{name}_contract; }}", "};", "#endif", "", "#endif", ""]
    return "\n".join(out)


C_MACROS = """\
/* One copy in the whole program, however many files include this one: the memories are common symbols, and the
 * constants weak ones (selectany on Windows). */
#ifndef DEVUI_CONTRACT_WEAK /* on the declaration; DEVUI_CONTRACT_ONCE, on the definition */
#if defined(_WIN32)
#define DEVUI_CONTRACT_WEAK
#define DEVUI_CONTRACT_ONCE __declspec(selectany)
#else
#define DEVUI_CONTRACT_WEAK __attribute__((weak))
#define DEVUI_CONTRACT_ONCE
#endif
#endif
#ifndef DEVUI_CONTRACT_MEMORY /* `bytes` bytes, aligned to 4 */
#if defined(_WIN32) && (defined(_MSC_VER) || defined(__clang__))
#define DEVUI_CONTRACT_MEMORY(name, bytes) __declspec(selectany) uint32_t name[((bytes) + 3u) / 4u] = {0}
#elif defined(__clang__) && defined(__cplusplus) /* it has no common symbols in C++ */
#define DEVUI_CONTRACT_MEMORY(name, bytes) __attribute__((weak)) uint32_t name[((bytes) + 3u) / 4u]
#else
#define DEVUI_CONTRACT_MEMORY(name, bytes) uint32_t name[((bytes) + 3u) / 4u] __attribute__((common))
#endif
#endif
#ifndef DEVUI_CONTRACT_FLASH /* the fields' table: in the flash on the ESP8266, where a const takes RAM */
#if defined(ARDUINO_ARCH_ESP8266)
#include <pgmspace.h>
#define DEVUI_CONTRACT_FLASH PROGMEM
#else
#define DEVUI_CONTRACT_FLASH
#endif
#endif
#ifndef DEVUI_CONTRACT_ASSERT
#if defined(__cplusplus)
#define DEVUI_CONTRACT_ASSERT(cond, name, text) static_assert(cond, text)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define DEVUI_CONTRACT_ASSERT(cond, name, text) _Static_assert(cond, text)
#else
#define DEVUI_CONTRACT_ASSERT(cond, name, text) typedef char name[(cond) ? 1 : -1]
#endif
#endif
"""


def history_only(c):
    return any(f["to"] == HISTORY for f in c["fields"])


# ---------------------------------------------------------------------------------------------------------------------
# the JS module


def js_module(contracts):
    """The ES module of every version (check_versions' list); its shape is in this file's docstring."""
    def compact(v):
        return json.dumps(v, ensure_ascii=True, sort_keys=True)

    out = [f"// The contract {contracts[0]['name']}. Generated by `devui contract gen`: do not edit, change the JSON and generate again.",
           "export default {", f"  name: {compact(contracts[0]['name'])},", "  versions: {"]
    for c in contracts:
        out += [f"    {compact(str(c['version']))}: {{", f"      hash: {compact(digest(c))},", "      fields: ["]
        for f in c["fields"]:
            extra = f.get("scale", f.get("values", f.get("max")))
            out.append(f"        {compact([f['name'], f['type'], f['to'], extra])},")
        out += ["      ],", f"      historyOnly: {compact(history_only(c))},", f"      screen: {compact(c['screen'])},",
                f"      history: {compact(c['history'])},", "    },"]
    out += ["  },", "};", ""]
    return "\n".join(out)

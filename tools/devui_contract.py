#!/usr/bin/env python3
"""The binary contract of the screen and the history (thingface-hub docs/protocol/contrato-1.md, P95): validation, canonical form,
hash, and the two generated files. It is the module behind `devui contract` (tools/devui.py) and it never touches the
network. Python's standard library only.

It also reads the schema, the `format` 2 of the same file (docs/protocol/contrato-2.md: lists, requests and actions):
validation, canonical form, hash, sizes, the page's two files and the firmware's.

    normalize(source)      the contract with every default filled in, in wire units (§2), or ContractError with the
                           refusal code of the spec, the field and the reason
    normalize_schema(source)     the same for a `format` 2; normalize_any(source) takes both, by the file's `format`
    canonical(c), digest(c)      the canonical JSON and its SHA-256
    check_versions(list)   the rules between versions of one contract (§2): the same name, type and scale per field,
                           and an enum that only grows at its end; also across the two formats
    c_header(c)            the header of the firmware, C99 and C++11, over <devui/devui_contract.h>
    js_module(list)        the ES module of the page, with every version
    schema_module(list), schema_types(list)      the same for a schema, and its types (.d.ts); both take [(source, c)],
                           for `unit`, `label` and the range as it was written are not in the canonical form
    schema_header(src, c)  the header of the firmware of a schema (casa.h), C11 and C++17, over <devui/devui_thing.h>
    next_version(raw, n)   the file of a schema with another number, and no other byte changed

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

**The header of a schema** (casa.h) is what a program of a board is written against, and in Portuguese, for it is read by who
writes the program. In C++, the object `thing`: the variables, on, ui, done, begin and loop, over devui_thing.hpp; in C, the
object with the schema's name and the functions casa_*. Both have the same tables after them, the ones of devui_schema.h and,
for the engine of the screen and of the history, the one of `format` 1. In C++ everything is `inline`; in C, weak, as above. An
action or a reason with the name of a macro of an Arduino core (`round`, `word`) gets a `_` at the end, as a reserved word.
The start of the file has the account of its memory: `motor` there is of the engine as designed, and the rest is exact
(tests/test_devui_thing.py measures it). The item of a list is a struct of its own, <Name><List>Item; the list, tf::Items or tf::List
in C++, and in C an array or a struct of `count` and `items`. An enum with the values of an earlier one is the same type in C++,
so that a parameter goes to the item with a plain assignment.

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

**The JS module of a schema** has `format: 2` before the name, and in each version of `format` 2 the keys `refuse` and
`actions`, always there, and a fifth place in the fields, only when it is not empty. Its shape is at the top of
thingface-js src/schema.ts, which reads it. A version of `format` 1 of the same contract goes as above. After the data comes the
code that keeps the page's controls locked until the library takes them (PAGE_HOLD); with no `document`, as in node, it does nothing.

**The types of a schema** (casa.d.ts, beside casa.js, for the editor to complete the names) import nothing:
<Name>State, <Name>Point (of the history) and <Name>Thing, what connect() gives back. They have the names of every version,
each as it is in the last version that has it.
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
NULLABLE = DECIMALS + ("float",)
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


def place(where, i, o):
    """The i-th item of a list in a message, with its name when it has one: fields[2] (heat.state)."""
    named = isinstance(o, dict) and isinstance(o.get("name"), str)
    return f"{where}[{i}]" + (f" ({show(o['name'])[1:-1]})" if named else "")


def dotted_name(o, where):
    name = o.get("name")
    refuse(not isinstance(name, str) or not re.fullmatch(NAME + r"(\." + NAME + ")?", name), "bad_name", where + ".name",
           "o nome leva minúsculas, algarismos e _, começa com letra, tem até 32 caracteres e no máximo um ponto "
           f"(grupo.campo); veio {show(name)}")
    return name


def plain_name(o, where):
    name = o.get("name")
    refuse(not isinstance(name, str) or not re.fullmatch(NAME, name), "bad_name", where,
           "o nome leva minúsculas, algarismos e _, começa com letra e tem até 32 caracteres; "
           f"veio {show(name)}")
    return name


def name_list(v, most, code, where, what):
    refuse(not isinstance(v, list) or not 1 <= len(v) <= most
           or any(not isinstance(x, str) or not re.fullmatch(NAME, x) for x in v) or len(set(v)) != len(v),
           code, where, f"{what} de 1 a {most} nomes, sem repetição, cada um com minúsculas, "
                        f"algarismos e _, até 32 caracteres; veio {show(v)}")
    return list(v)


def tolerance(f, t, scale, where):
    """The field's tolerance in wire units (§2)."""
    v = f.get("tolerance", 0)
    refuse(isinstance(v, bool) or not isinstance(v, (int, float)) or not 0 <= v <= 1e9, "bad_tolerance",
           where + ".tolerance", f"esperava um número de 0 a 1000000000, na unidade do valor; veio {show(v)}")
    if t == "float":
        return struct.pack("<f", v).hex()
    if t in DECIMALS:
        n = round_half_away(v * scale)
        refuse(n > 2 ** 31 - 1, "bad_tolerance", where + ".tolerance",
               f"{show(v)} vezes a escala {scale} passa de 2147483647")
        return n
    refuse(v != int(v), "bad_tolerance", where + ".tolerance", f"em {t} a tolerância é inteira; veio {show(v)}")
    return int(v)


def norm_field(f, i):
    where = place("fields", i, f)
    keys(f, ["name", "type", "to", "scale", "null", "tolerance", "urgent", "values", "max"], where)
    name = dotted_name(f, where)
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
        o["values"] = name_list(f.get("values"), 255, "bad_values", where + ".values", "enum pede")
    if t in ("text", "bytes"):
        accepts.add("max")
        o["max"] = integer(f.get("max"), 1, 254 if t == "text" else 4000, "bad_max", where + ".max")
    if dest & SCREEN:
        accepts.add("urgent")
        o["urgent"] = flag(f, "urgent", False, where)
        if t in NUMERIC:
            accepts.add("tolerance")
            o["tolerance"] = tolerance(f, t, o.get("scale"), where)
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
    """The field's bytes on the wire at its longest (§1.1; a long text and a list, contrato-2.md §3, §4)."""
    if f["type"] == "list":
        return (0 if f["fixed"] else 1) + f["count"] * values_size(f["fields"])
    if f["type"] == "text":
        return (1 if f["max"] <= SHORT_TEXT else 2) + f["max"]
    return 2 + f["max"] if f["type"] == "bytes" else SIZE[f["type"]]


def values_size(fs):
    """Parameters, returns or the fields of an item (contrato-2.md §3): a bit per optional one, and the values."""
    return bits_size(sum(f["optional"] for f in fs)) + sum(field_size(f) for f in fs)


def bits_size(n):
    return -(-n // 8)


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
    name = plain_name(src, "name")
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


# ---------------------------------------------------------------------------------------------------------------------
# the schema, `format` 2 (contrato-2.md §1, §2)

SHORT_TEXT = 254  # the longest `max` of a text with its size in one byte
MAX_MESSAGE = 4000  # §1.6: the screen, the sample, a request and a reply
SET_HEADER, ACTION_HEADER, ONCE_HEADER, REPLY_HEADER = 5, 6, 12, 2  # §4: the kind, the mark, the number; the id and the boot
MAX_BUFFER = 1 << 20
SETTERS = {"owner": 1, "operator": 2}
ROLES = {**SETTERS, "reader": 3}
ORIGINS = {"people": 1, "api": 2}
BOARD, FRONT = 1, 2
RANGE = {"int8": (-128, 127), "uint8": (0, 255), "int16": (-32768, 32767), "uint16": (0, 65535),
         "int32": (-2 ** 31, 2 ** 31 - 1), "uint32": (0, 2 ** 32 - 1),
         "decimal": (-32767, 32767), "decimal32": (-(2 ** 31 - 1), 2 ** 31 - 1)}  # the lowest one is the null
# §1.5: what a parameter, a return and a reason may not be called; and a field with no group, a group and an action
RESERVED_INSIDE = ("ok", "later", "invalid", "reply", "from", "role", "who", "constructor")
RESERVED_ROOT = ("begin", "loop", "on", "ui", "done", "tf", "set", "state", "can", "history", "then", "changed", "online",
                 "outdated") + RESERVED_INSIDE
SCHEMA_KEYS = ["format", "name", "version", "fields", "actions", "refuse", "screen", "history"]
ACTION_KEYS = ("name", "label", "to", "params")
BOARD_KEYS = ("role", "from", "returns", "refuse", "timeout", "once", "reads")
# §1: a key of none of these is unknown_key; one that is here and does not serve the type, or the case, is option_not_allowed
VALUE_KEYS = ("name", "type", "label", "unit", "decimals", "min", "max", "values", "null", "size", "fields")
KEYS_OF = {"field": VALUE_KEYS + ("history", "set", "from", "urgent", "tolerance"),
           "param": VALUE_KEYS + ("optional",), "item": VALUE_KEYS + ("optional",)}


def is_object(o, where):
    refuse(not isinstance(o, dict), "bad_shape", where, f"esperava um objeto; veio {show(o)}")


def only(o, accepts, where, what):
    extra = sorted(set(o) - set(accepts))
    refuse(bool(extra), "option_not_allowed", where,
           f"{', '.join(show(x)[1:-1] for x in extra)} não vale para {what}; as que valem: {', '.join(sorted(accepts))}")


def free(name, where, inside=True):
    refuse(name in (RESERVED_INSIDE if inside else RESERVED_ROOT), "reserved_name", where,
           f"{name} é um nome reservado do SDK; use outro")


def unique(names, where):
    for i, n in enumerate(names):
        refuse(n in names[:i], "repeated_name", f"{where}[{i}]", f"o nome {n} aparece duas vezes")


def note_text(o, k, most, where):
    """`unit` and `label`: checked, and out of the canonical form."""
    if k in o:
        v = o[k]
        refuse(not isinstance(v, str) or not 1 <= len(v) <= most or any(ord(x) < 32 or ord(x) == 127 for x in v),
               "bad_" + k, f"{where}.{k}", f"esperava um texto de 1 a {most} caracteres, sem os de controle; veio {show(v)}")


def bound(f, k, t, scale, where):
    """`min` or `max` in wire units; the type's own without it, and none (null) in a float."""
    code, where = "bad_" + k, f"{where}.{k}"
    top = 3.4e38 if t == "float" else 2 ** 32
    v = f.get(k, 0)
    refuse(isinstance(v, bool) or not isinstance(v, (int, float)) or not abs(v) <= top, code, where,
           f"esperava um número que caiba em {t}; veio {show(v)}")
    if t == "float":
        return struct.pack("<f", v + 0.0).hex() if k in f else None  # -0 is 0
    lo, hi = RANGE[t]
    if k not in f:
        return lo if k == "min" else hi
    n = round_half_away(v * scale)
    refuse(abs(v * scale - n) > 1e-3, code, where,  # what binary does to an exact value, and no more
           f"{show(v)} tem mais casas do que {t} leva" + (f" com escala {scale}" if t in DECIMALS else ""))
    refuse(not lo <= n <= hi, code, where, f"{show(v)} não cabe em {t}, de {decimal_text(lo, scale)} a {decimal_text(hi, scale)}")
    return n


def decimal_text(n, scale):
    """A value in wire units as it is written in the file: -500 at scale 10 is -50.0."""
    places = len(str(scale)) - 1
    digits = str(abs(n)).rjust(places + 1, "0")
    return "-" * (n < 0) + (f"{digits[:-places]}.{digits[-places:]}" if places else digits)


def norm_value(f, kind, where):
    """What a field, a parameter (or return: "param") and an item share (§1.1): the canonical value and the keys it accepts."""
    keys(f, KEYS_OF[kind], where)
    name = dotted_name(f, where) if kind == "field" else plain_name(f, where + ".name")
    t = f.get("type")
    refuse(not isinstance(t, str) or (t not in SIZE and t not in ("text", "bytes", "list")), "bad_type", where + ".type",
           f"tipo desconhecido: {show(t)}; os que existem: {', '.join([*SIZE, 'text', 'bytes', 'list'])}")
    refuse(kind != "field" and t in ("countdown", "countup"), "type_not_here", where + ".type",
           f"{t} só existe em campo: a contagem é do estado")
    refuse(kind == "item" and t == "list", "type_not_here", where + ".type", "não há lista dentro de lista")
    o, accepts = {"name": name, "type": t}, {"name", "type", "label"}
    note_text(f, "label", 60, where)
    if t in NUMERIC:
        accepts |= {"min", "max", "unit"}
        note_text(f, "unit", 12, where)
        scale = 1
        if t in DECIMALS:
            accepts.add("decimals")
            scale = o["scale"] = 10 ** integer(f.get("decimals"), 0, 6, "bad_decimals", where + ".decimals")
        for k in ("min", "max"):
            o[k] = bound(f, k, t, scale, where)
        lo, hi = (f.get("min", -math.inf), f.get("max", math.inf)) if t == "float" else (o["min"], o["max"])
        refuse(lo > hi, "bad_min", where + ".min",
               f"o mínimo ({show(f.get('min', lo))}) é maior que o máximo ({show(f.get('max', hi))})")
    elif t == "enum":
        accepts.add("values")
        o["values"] = name_list(f.get("values"), 255, "bad_values", where + ".values", "enum pede")
    elif t in ("text", "bytes"):
        accepts.add("max")
        most = 4000 if t == "bytes" else 1000 if kind == "param" else SHORT_TEXT
        o["max"] = integer(f.get("max"), 1, most, "bad_max", where + ".max")
    elif t == "list":
        accepts |= {"size", "max", "fields"}
        o.update(norm_list(f, where))
    return o, accepts


def norm_list(f, where):
    """§1.3."""
    refuse(("size" in f) == ("max" in f), "bad_list", where,
           "a lista pede size (quantidade fixa) ou max (até quantos itens), um dos dois")
    k = "size" if "size" in f else "max"
    count = integer(f[k], 1, 255, "bad_list", f"{where}.{k}")
    items = some_values(f.get("fields"), "item", "bad_fields", where + ".fields", "a lista pede de 1 a 32 campos por item")
    return {"count": count, "fields": items, "fixed": k == "size"}


def some_values(fs, kind, code, where, why):
    """The fields of an item, the parameters or the returns: from 1 to 32 values that may be optional."""
    refuse(not isinstance(fs, list) or not 1 <= len(fs) <= 32, code, where, f"{why}; veio {show(fs)}")
    out = []
    for i, f in enumerate(fs):
        at = place(where, i, f)
        o, accepts = norm_value(f, kind, at)
        accepts.add("optional")
        o["optional"] = flag(f, "optional", False, at)
        if o["type"] in NULLABLE:
            o["null"] = flag(f, "null", False, at)
            if not o["optional"]:  # an absent value already says "no value"
                accepts.add("null")
        only(f, accepts, at, f"{o['type']} {'com optional' if o['optional'] else 'aqui'}")
        if kind == "param":
            free(o["name"], at)
        out.append(o)
    unique([o["name"] for o in out], where)
    return out


def norm_origins(o, where):
    v = o.get("from", ["people", "api"])
    refuse(not isinstance(v, list) or not v or any(x not in ("people", "api") for x in v) or len(set(v)) != len(v),
           "bad_from", where + ".from", f'esperava uma lista com "people", "api" ou os dois; veio {show(v)}')
    return sum(ORIGINS[x] for x in v)


def choice(o, k, default, options, where):
    v = o.get(k, default)
    refuse(not isinstance(v, str) or v not in options, "bad_" + k, f"{where}.{k}",
           f"esperava {' ou '.join(show(x) for x in options)}; veio {show(v)}")
    return options[v]


def norm_schema_field(f, i):
    """§1.2."""
    where = place("fields", i, f)
    o, accepts = norm_value(f, "field", where)
    t = o["type"]
    accepts |= {"history", "set"}
    h = f.get("history", False)
    refuse(not isinstance(h, bool) and h != "only", "bad_history", where + ".history",
           f'esperava true, false ou "only"; veio {show(h)}')
    o["to"] = HISTORY if h == "only" else SCREEN | HISTORY if h else SCREEN
    refuse(h is not False and t in ("countdown", "countup", "list"), "history_type", where + ".history",
           f"{t} não vai ao histórico")
    o["set"] = choice(f, "set", None, SETTERS, where) if "set" in f else 0
    if o["set"]:
        refuse(t in ("countdown", "countup"), "set_type", where + ".set", f"{t} não se muda pelo front: o valor passa sozinho")
        refuse(t == "list" and not o["fixed"], "set_type", where + ".set",
               "só a lista de tamanho fixo (size) se muda pelo front; para a variável, use uma action")
        refuse(t == "list" and any(x["optional"] for x in o["fields"]), "set_type", where + ".set",
               "a lista que o front muda não tem campo optional no item")
        accepts.add("from")
        o["from"] = norm_origins(f, where)
        refuse(h == "only", "set_type", where + ".set", "um campo que não vai à tela não se muda pelo front")
    if t in NULLABLE:  # the null of a request: the board may always publish no value
        if o["set"]:
            accepts.add("null")
        o["null"] = flag(f, "null", False, where) if o["set"] else False
    if o["to"] & SCREEN:
        accepts.add("urgent")
        o["urgent"] = flag(f, "urgent", t in ("bool", "enum"), where)
        if t in NUMERIC:
            accepts.add("tolerance")
            o["tolerance"] = tolerance(f, t, o.get("scale"), where)
    only(f, accepts, where, f"{t} com estas opções")
    return o


def norm_action(a, i):
    """§1.4."""
    where = place("actions", i, a)
    keys(a, ACTION_KEYS + BOARD_KEYS, where)
    name = dotted_name(a, where)
    note_text(a, "label", 60, where)
    to = a.get("to", ["board"])
    refuse(not isinstance(to, list) or not to or any(x not in ("board", "front") for x in to) or len(set(to)) != len(to),
           "bad_to", where + ".to", f'esperava uma lista com "board", "front" ou os dois; veio {show(to)}')

    def values(k, what):
        return some_values(a[k], "param", "bad_" + k, f"{where}.{k}", f"esperava de 1 a 32 {what}") if k in a else []

    o = {"name": name, "params": values("params", "parâmetros"),
         "to": (BOARD if "board" in to else 0) | (FRONT if "front" in to else 0)}
    if not o["to"] & BOARD:
        only(a, ACTION_KEYS, where, "uma action só para o front")
        return o
    o["role"] = choice(a, "role", "operator", ROLES, where)
    o["from"] = norm_origins(a, where)
    o["returns"] = values("returns", "retornos")
    o["refuse"] = norm_reasons(a, where + ".refuse", [p["name"] for p in o["params"]], "um parâmetro")
    o["timeout"] = duration(a.get("timeout", "10s"), 1000, 600000, "bad_timeout", where + ".timeout")
    o["once"], o["reads"] = flag(a, "once", False, where), flag(a, "reads", False, where)
    refuse(o["once"] and o["reads"], "once_reads", where, "once não combina com reads: o que só lê pode repetir")
    return o


def norm_reasons(o, where, taken, whose):
    """The reasons of a refusal, of an action or of the root: they share the names with `taken`."""
    if "refuse" not in o:
        return []
    out = name_list(o["refuse"], 200, "bad_refuse", where, "esperava")
    for i, r in enumerate(out):
        free(r, f"{where}[{i}]")
    for i, r in enumerate(out):
        refuse(r in taken, "repeated_name", f"{where}[{i}]", f"o motivo {r} tem o nome de {whose}")
    return out


def check_roots(fields, actions):
    """§1.1, §1.5: one name for the board and the page, so fields, groups and actions share them. Returns the first parts."""
    named = [(place(k, i, o), o["name"]) for k, os in (("fields", fields), ("actions", actions)) for i, o in enumerate(os)]
    seen, groups = {}, {n.split(".")[0] for _, n in named if "." in n}
    for where, n in named:
        refuse(n in seen, "repeated_name", where, f"o nome {n} já é de {seen.get(n)}")
        seen[n] = where
    for where, n in named:
        refuse(n in groups, "repeated_name", where, f"{n} já é nome de grupo ({n}.…)")
    for where, n in named:
        free(n.split(".")[0], where, inside=False)
    return {n.split(".")[0] for _, n in named}


def set_size(fields):
    """The largest request of a change (§4): every field with `set`, and every item of the lists."""
    fs = [f for f in fields if f["set"]]
    return SET_HEADER + bits_size(len(fs)) + sum(
        1 + f["count"] * (1 + bits_size(len(f["fields"])) + sum(field_size(x) for x in f["fields"])) if f["type"] == "list"
        else field_size(f) for f in fs)


def action_size(a):
    """The largest request of an action (§4), or the largest message of one only for the front (§5)."""
    return ACTION_HEADER + (ONCE_HEADER if a.get("once") else 0) + values_size(a["params"])


def reply_size(a):
    return REPLY_HEADER + values_size(a.get("returns", []))


def norm_schema_history(src, c):
    """The history of a schema (§1.6): `every`, `keep` and `buffer` have defaults. It goes into `c`, with the rules between
    the rates checked."""
    h = src.get("history", {})
    is_object(h, "history")
    c["history"] = norm_history({"every": "1min", "keep": "30d", **h, "buffer": "1024KB"})  # the memory comes last
    refuse(sample_size(c) > MAX_MESSAGE, "sample_large", "fields",
           f"a amostra chega a {sample_size(c)} B no pior caso; o máximo é {MAX_MESSAGE}")
    if "buffer" in h:
        c["history"]["buffer"] = -1 if h["buffer"] == "app" else size_bytes(h["buffer"], "history.buffer")
    else:
        c["history"]["buffer"] = max(512, -(-memory_needed(c) // 64) * 64)
    check_rates(c)
    refuse(c["history"]["buffer"] > MAX_BUFFER, "buffer_small", "history.buffer",
           f"o histórico pede {memory_needed(c)} B de memória, e o máximo é 1024KB: espace as amostras ou diminua o pacote")


def normalize_schema(src):
    """A `format` 2 in its canonical values (contrato-2.md §2). As in normalize, the order of the checks is the reference's
    (gen_esquema.py)."""
    keys(src, SCHEMA_KEYS, "esquema")
    refuse(type(src.get("format")) is not int or src["format"] != 2, "bad_format", "format",
           f"um esquema tem o formato 2; veio {show(src.get('format'))}")
    name = plain_name(src, "name")
    integer(src.get("version"), 1, 65535, "bad_version", "version")
    refuse("fields" not in src and "actions" not in src, "empty", "esquema", "faltam os campos (fields) ou as actions (actions)")
    for k, most, what in (("fields", 128, "campos"), ("actions", 64, "actions")):
        refuse(k in src and (not isinstance(src[k], list) or not 1 <= len(src[k]) <= most), "bad_" + k, k,
               f"esperava uma lista de 1 a {most} {what}")
    fields = [norm_schema_field(f, i) for i, f in enumerate(src.get("fields", []))]
    actions = [norm_action(a, i) for i, a in enumerate(src.get("actions", []))]
    roots = check_roots(fields, actions)
    refuse("refuse" in src and not any(f["set"] for f in fields), "option_not_allowed", "refuse",
           "os motivos da raiz são dos pedidos de mudança, e nenhum campo tem set")
    reasons = norm_reasons(src, "refuse", roots, "um campo, grupo ou action")
    c = {"actions": actions, "fields": fields, "format": 2, "history": None, "name": name, "refuse": reasons, "screen": None,
         "version": src["version"]}
    for key, bit in (("screen", SCREEN), ("history", HISTORY)):
        refuse(key in src and not any(f["to"] & bit for f in fields), key + "_mismatch", key,
               f"há {key}, mas nenhum campo vai para lá")
    if any(f["to"] & SCREEN for f in fields):
        size = screen_size(c) + sum(f["type"] == "list" for f in fields)  # a list in a change has one byte more
        refuse(size > MAX_MESSAGE, "screen_large", "fields",
               f"os campos da tela chegam a {size} B no pior caso; o máximo é {MAX_MESSAGE}")
        c["screen"] = norm_screen(src.get("screen", {}))
    if any(f["to"] & HISTORY for f in fields):
        norm_schema_history(src, c)
    refuse(set_size(fields) > MAX_MESSAGE, "request_large", "fields",
           f"o pedido que muda todos os campos com set chega a {set_size(fields)} B; o máximo é {MAX_MESSAGE}")
    for i, a in enumerate(actions):
        where = place("actions", i, a)
        refuse(action_size(a) > MAX_MESSAGE, "request_large", where + ".params",
               f"o pedido chega a {action_size(a)} B no pior caso; o máximo é {MAX_MESSAGE}")
        refuse(reply_size(a) > MAX_MESSAGE, "reply_large", where + ".returns",
               f"a resposta chega a {reply_size(a)} B no pior caso; o máximo é {MAX_MESSAGE}")
    return c


def normalize_any(src):
    """The contract of a file, whatever its `format`."""
    if isinstance(src, dict) and type(src.get("format")) is int and src["format"] == 1:
        return normalize(src)
    if isinstance(src, dict) and type(src.get("format")) is int and src["format"] == 2:
        return normalize_schema(src)
    keys(src, SCHEMA_KEYS, "contrato")
    raise ContractError("bad_format", "format", f"esta CLI conhece os formatos 1 e 2; veio {show(src.get('format'))}")


def canonical(c):
    return json.dumps(c, sort_keys=True, separators=(",", ":"), ensure_ascii=True)


def digest(c):
    return hashlib.sha256(canonical(c).encode("ascii")).hexdigest()


def notes(src):
    """[(where, text or None)] of every `unit` and `label` of a file that was already checked, in its order. The hash does not have
    them, and a published version does not change in them either (contrato-2.md §6). A `format` 1 has none: its keys are all in
    the hash. With the same hash, two files have the same places in the same order."""
    out = []

    def of(where, o, keys_):
        out.extend((f"{where}.{k}", o.get(k)) for k in keys_)

    def values(where, vs):
        for i, v in enumerate(vs):
            at = place(where, i, v)
            of(at, v, ("unit", "label"))
            values(at + ".fields", v.get("fields", []))

    values("fields", src.get("fields", []))
    for i, a in enumerate(src.get("actions", [])):
        at = place("actions", i, a)
        of(at, a, ("label",))
        for k in ("params", "returns"):
            values(f"{at}.{k}", a.get(k, []))
    return out


def named_values(c):
    """Every value that keeps its type between versions, with what names it in all of them: the fields, and in a schema the
    parameters, the returns and the fields of the items (contrato-2.md §2)."""
    groups = [("campo ", c["fields"])]
    for a in c.get("actions", []):
        groups += [(f"action {a['name']}, parâmetro ", a["params"]), (f"action {a['name']}, retorno ", a.get("returns", []))]
    for what, fs in groups:
        for f in fs:
            yield what + f["name"], f
            for x in f.get("fields", []):
                yield f"{what}{f['name']}, item {x['name']}", x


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
        for where, f in named_values(c):
            old, n = last.get(where, (None, 0))
            if old:
                at = f"{v}, {where}"
                refuse(old["type"] != f["type"], "incompatible", at,
                       f"era {old['type']} na versão {n} e virou {f['type']}; use outro nome")
                refuse(old.get("scale") != f.get("scale"), "incompatible", at,
                       f"a escala era {old.get('scale')} na versão {n} e virou {f.get('scale')}; use outro nome")
                refuse(old.get("values", []) != f.get("values", [])[:len(old.get("values", []))], "incompatible",
                       at, f"os valores da versão {n} têm de continuar nas mesmas posições; os novos vão no fim")
                refuse(old.get("fixed") != f.get("fixed"), "incompatible", at,
                       f"a lista tinha {'size' if old.get('fixed') else 'max'} na versão {n} e virou "
                       f"{'size' if f.get('fixed') else 'max'}; use outro nome")
            last[where] = (f, c["version"])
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
    if c["format"] == 1:  # a schema's queue takes its replies too: it comes with the generated code
        say(f"send queue: DEVUI_CONN_TXQ of at least {queue_needed(c)} B",
            f"fila de envio: DEVUI_CONN_TXQ de pelo menos {queue_needed(c)} B")
    return out


def messages_account(c):
    """The sizes that only a schema has, in lines for the CLI: the longest requests, replies and actions, with the header."""
    out, n = [], sum(1 for f in c["fields"] if f["set"])
    if n:
        out.append(f"pedido de mudança: {n} dos {len(c['fields'])} campos, até {set_size(c['fields'])} B")
    for title, bit, size in (("pedido de action", BOARD, action_size), ("resposta de action", BOARD, reply_size),
                             ("action para o front", FRONT, lambda a: ACTION_HEADER + values_size(a["params"]))):
        those = [a for a in c["actions"] if a["to"] & bit]
        if those:
            top = max(those, key=size)
            out.append(f"{title}: até {size(top)} B ({top['name']})")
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
    return c_groups([(f["name"], c_declaration(f, paths[f["name"]].split(".")[-1])) for f in c["fields"]])


def c_groups(members):
    """The lines of [(name, its declaration, of one line or more)], a group.name inside its group."""
    out, done = [], set()
    for name, text in members:
        group = name.split(".")[0] if "." in name else None
        if group is None:
            out += ["    " + x for x in text.split("\n")]
        elif group not in done:
            done.add(group)
            out.append("    struct {")
            out += ["        " + x for n, t in members if n.startswith(group + ".") for x in t.split("\n")]
            out.append(f"    }} {c_member(group)};")
    return out


def c_field(f, state, path):
    flags = [n for on, n in ((f["to"] & SCREEN, "DEVUI_CF_SCREEN"), (f["to"] & HISTORY, "DEVUI_CF_HISTORY"),
                             (f.get("urgent"), "DEVUI_CF_URGENT"), (f.get("null"), "DEVUI_CF_NULL")) if on]
    tol = f.get("tolerance", 0)
    if isinstance(tol, str):  # a float: its bits
        tol = int.from_bytes(bytes.fromhex(tol), "little")
    top = len(f["values"]) if f["type"] == "enum" else f.get("max", 0)  # an enum's: how many values it has
    scale = f"(uint32_t)sizeof((({state} *)0)->{path})" if f["type"] == "list" else f"{f.get('scale', 1)}u"
    return (f"    {{(uint32_t)offsetof({state}, {path}), {tol}u, {scale}, {top}u, "
            f"DEVUI_CT_{f['type'].upper()}, {' | '.join(flags)}}},")


def c_header(c):
    """The header of one version (the highest, when there are several)."""
    refuse(c["name"] == "devui" or c["name"].startswith("devui_"), "c_name_clash", "name",
           f"em C, {c['name']}_contract e as constantes do contrato teriam nomes do próprio SDK (devui_); mude o nome do contrato")
    name, up, state = c["name"], c["name"].upper(), camel(c["name"]) + "State"
    paths, constants = c_paths(c), c_constants(c)
    s, h, n = c["screen"], c["history"], len(c["fields"])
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
    rates = [s[k] if s else 0 for k in SCREEN_KEYS]
    out += [f"DEVUI_CONTRACT_ONCE const devui_contract_t {name}_contract = {{", *c_contract(c, f"{name}_contract", state, rates),
            "};", "",
            "#ifdef __cplusplus", '} /* extern "C" */', "",
            "/* The contract of a state's type, for DevUI.publish(state) */",
            "template <typename State> struct devui_contract_of;",
            f"template <> struct devui_contract_of<{state}> {{",
            f"    static const devui_contract_t *get() {{ return &{name}_contract; }}", "};", "#endif", "", "#endif", ""]
    return "\n".join(out)


def c_bool(v):
    return "true" if v else "false"


def c_hash(c):
    """The two lines of the hash."""
    h = bytes.fromhex(digest(c))
    return ["{" + ", ".join(f"0x{b:02x}" for b in h[:16]) + ",", " " + ", ".join(f"0x{b:02x}" for b in h[16:]) + "}"]


def c_contract(c, prefix, state, screen_rates):
    """What is inside the braces of a devui_contract_t, whose table and memories are <prefix>_fields, _work and _history."""
    h, n = c["history"], len(c["fields"])
    rates = screen_rates + [h["every"] if h else 0] + [h["send"][k] if h and h["send"] else 0 for k in ("time", "samples", "bytes")]
    first, last = c_hash(c)
    work = c["format"] == 1 or work_size(c)
    return [f'    "{c["name"]}", {prefix + "_fields" if n else "NULL"}, {n}u, {c["version"]}u,', f"    {first}", f"    {last},",
            "    /* screen: every, alive, whole, idle; history: every, send.time, send.samples, send.bytes, live */",
            "    {" + ", ".join(f"{r}u" for r in rates) + f", {1 if h and h['live'] else 0}u}},",
            f"    (uint32_t)sizeof({state}), {sample_size(c)}u,",
            f"    {c_bool(sample_variable(c))}, "
            f"{c_bool(history_only(c))}, {c_bool(h and h['buffer'] == -1)}, /* variable sample, history only, app */",
            f"    {prefix}_work, (uint32_t)sizeof({prefix}_work)," if work else "    NULL, 0u,",
            f"    {prefix}_history, {h['buffer']}u" if h and h["buffer"] != -1 else "    NULL, 0u"]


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
    out = [f"// The contract {contracts[0]['name']}. Generated by `devui contract gen`: do not edit, change the JSON and generate again.",
           "export default {", f"  name: {compact(contracts[0]['name'])},", "  versions: {"]
    for c in contracts:
        out += js_version(c, contract_fields(c))
    out += ["  },", "};", ""]
    return "\n".join(out)


def compact(v):
    return json.dumps(v, ensure_ascii=True, sort_keys=True)


def contract_fields(c):
    """The fields of a version of `format` 1 in the module."""
    return [[f["name"], f["type"], f["to"], f.get("scale", f.get("values", f.get("max")))] for f in c["fields"]]


def js_version(c, fields, more=()):
    """The lines of one version: `more` are the ones only a schema has."""
    return [f"    {compact(str(c['version']))}: {{", f"      hash: {compact(digest(c))},", "      fields: [",
            *[f"        {compact(f)}," for f in fields], "      ],", *more,
            f"      historyOnly: {compact(history_only(c))},", f"      screen: {compact(c['screen'])},",
            f"      history: {compact(c['history'])},", "    },"]


# ---------------------------------------------------------------------------------------------------------------------
# the page's files of a schema: its module and its types

DEFAULTS = {"set": 0, "from": 3, "null": False, "role": ROLES["operator"], "returns": [], "refuse": [], "timeout": 10000,
            "once": False, "reads": False}


def not_default(o, *names):
    return {k: o[k] for k in names if k in o and o[k] != DEFAULTS[k]}


def written_range(f, c):
    """{min, max}: the ones the file `f` gives, in the unit of the value, and only when they are not the type's own."""
    if c["type"] not in NUMERIC:
        return {}
    own = RANGE.get(c["type"], (None, None))  # a float has none
    return {k: f[k] + 0 for k, top in zip(("min", "max"), own) if k in f and c[k] != top}  # + 0: -0.0 is 0


def page_value(f, c, field=False):
    """A field, parameter, return or item in the module: `f` as in the file, `c` canonical."""
    t = c["type"]
    if t == "list":
        extra = [c["count"], int(c["fixed"]), [page_value(*x) for x in zip(f["fields"], c["fields"])]]
    else:
        extra = c.get("scale", c.get("values", c["max"] if t in ("text", "bytes") else None))
    more = {**not_default(c, "set", "from", "null"), **written_range(f, c), **{k: f[k] for k in ("unit", "label") if k in f}}
    return [c["name"], t, c["to"] if field else int(c["optional"]), extra] + ([more] if more else [])


def page_values(a, c, k):
    return [page_value(*x) for x in zip(a.get(k, []), c.get(k, []))]


def page_action(a, c):
    more = {**not_default(c, "role", "from", "refuse", "timeout", "once", "reads"), **{k: a[k] for k in ("label",) if k in a}}
    if c.get("returns"):
        more["returns"] = page_values(a, c, "returns")
    return [c["name"], c["to"], page_values(a, c, "params")] + ([more] if more else [])


# The end of the module of a schema, the only part of it that runs. The module comes before the page's `load`, when the portal shows
# the page, and thing.js only after it: what the person did between the two was lost. thing.js calls `__tfHold` as bind.js takes the
# controls (thingface-js src/thing.ts), and gets the one that had the focus. The portal has the same text (portal/src/esquema/pagina.ts).
PAGE_HOLD = r"""
// Until the page is connected to the device, its controls stay locked: a gesture made before would be lost in silence. The
// library lets them go; if it does not come, the person is told.
((d, hold) => {
  if (!d?.querySelectorAll || hold in d) return;
  const all = "[tf-action],input[tf],select[tf],textarea[tf]";
  let focus, late, note;
  const lock = () => {
    for (const e of d.querySelectorAll(all)) {
      if (e === d.activeElement) focus = e;
      if (!("disabled" in e)) e.setAttribute("aria-disabled", "true");
      else if (!e.disabled) e.disabled = true;
      late ??= setTimeout(tell, 15000);
    }
  };
  const tell = () => {
    if (!d.querySelector(all)) return void (late = undefined);
    note = d.createElement("p");
    note.setAttribute("role", "alert");
    note.style.cssText = "position:fixed;left:0;right:0;bottom:0;z-index:2147483647;margin:0;padding:12px;background:#222;color:#fff;font:16px sans-serif;text-align:center";
    note.textContent = /^pt/i.test(d.documentElement.lang || navigator.language)
      ? "Os controles est\u00e3o travados: esta p\u00e1gina ainda n\u00e3o se conectou ao dispositivo. Se demorar, recarregue a p\u00e1gina."
      : "The controls are locked: this page is not connected to the device yet. If it takes long, reload the page.";
    d.body.append(note);
  };
  const click = (e) => {
    if (e.target.closest?.("[tf-action]")) e.preventDefault();
  };
  const seen = new MutationObserver(lock);
  d[hold] = () => {
    seen.disconnect();
    d.removeEventListener("click", click, true);
    clearTimeout(late);
    note?.remove();
    return focus;
  };
  d.addEventListener("click", click, true);
  seen.observe(d, { childList: true, subtree: true, attributes: true, attributeFilter: ["tf", "tf-action", "disabled"] });
  lock();
})(globalThis.document, "__tfHold");
"""


def schema_module(versions):
    """The ES module of a schema with its versions, [(source, canonical)] sorted by number; one of them may be of `format` 1."""
    name = versions[0][1]["name"]
    out = [f"// The schema {name}. Generated by `devui schema gen`: do not edit, change the JSON and generate again.",
           "export default {", "  format: 2,", f"  name: {compact(name)},", "  versions: {"]
    for src, c in versions:
        if c["format"] == 1:
            out += js_version(c, contract_fields(c))
            continue
        actions = [page_action(*x) for x in zip(src.get("actions", []), c["actions"])]
        out += js_version(c, [page_value(*x, field=True) for x in zip(src.get("fields", []), c["fields"])],
                          [f"      refuse: {compact(c['refuse'])},", "      actions: [", *[f"        {compact(a)}," for a in actions],
                           "      ],"])
    out += ["  },", "};", ""]
    return "\n".join(out) + PAGE_HOLD


def ts_type(c, how):
    """The type of a value in the page. `how`: "state", a field; "read", what else the page gets; "write", a parameter;
    "change", what set() takes."""
    t = c["type"]
    if t == "list":
        item = ts_object(c["fields"], "read" if how == "state" else how)
        base = f"{{ [position: number]: {item} }}" if how == "change" else item + "[]"
    else:
        base = {"bool": "boolean", "text": "string", "ipv4": "string", "bytes": "Uint8Array",
                "enum": " | ".join(json.dumps(v) for v in c.get("values", []))}.get(t, "number")
    # what the page reads of a decimal may always be empty; what it asks for, only with `null`
    empty = how == "state" or c.get("optional") or c.get("null") or (how == "read" and t in NULLABLE)
    return base + " | null" * bool(empty)


def ts_member(c, how):
    """`name: type` of a parameter, a return or an item; what may be left out has the ?."""
    left_out = how == "change" or (how == "write" and c["optional"])
    return f"{c['name']}{'?' * bool(left_out)}: {ts_type(c, how)}"


def ts_object(cs, how):
    return "{ " + "; ".join(ts_member(c, how) for c in cs) + " }"


def ts_note(f, c, last=None):
    """What the editor says of a name: the label, the range with the unit, and the last version with it, if it is gone."""
    r = written_range(f, c) if "type" in c else {}
    limits = f"{r['min']} to {r['max']}" if len(r) == 2 else f"from {r['min']}" if "min" in r else f"up to {r['max']}" if r else ""
    return "; ".join(x for x in (f.get("label"), " ".join(x for x in (limits, f.get("unit")) if x),
                                 last and f"only up to version {last}") if x)


def ts_action_note(a, c, last):
    """The same of an action, with its parameters and its reasons."""
    params = [(p["name"], ts_note(f, p)) for f, p in zip(a.get("params", []), c["params"])]
    return ". ".join(x for x in (ts_note(a, c, last), *[f"`{n}`: {t}" for n, t in params if t],
                                 "Refused with: " + ", ".join(c["refuse"]) if c.get("refuse") else "") if x)


def every_name(versions, key, use):
    """[(source, canonical, the version it left in or None)] of the fields or the actions with this `use` in some version, as in
    the last one where each has it: first the ones of the newest. `use` counts by version, as in the page's thing.js: what the
    newest no longer lets the page change, or no longer takes, a board of the version before still does. A name that became a
    group, or the other way, is the newest's."""
    out, names, groups, newest = [], set(), set(), versions[-1][1]["version"]
    for src, c in reversed(versions):
        for f, x in zip(src.get(key, []), c.get(key, [])):
            root, dot, _ = x["name"].partition(".")
            if not use(x) or x["name"] in names or (root in names if dot else root in groups):
                continue
            names.add(x["name"])
            groups |= {root} if dot else set()
            out.append((f, x, None if c["version"] == newest else c["version"]))
    return out


def ts_tree(entries, pad, before="", group=""):
    """The lines of [(name, comment, ": type")]: `group.name` inside `group`, where its first one is."""
    out, done = [], set()
    for name, note, text in entries:
        root, dot, _ = name.partition(".")
        if dot:
            if root not in done:
                done.add(root)
                inside = [(n.partition(".")[2], *x) for n, *x in entries if n.startswith(root + ".")]
                out += [f"{pad}{before}{root}{group}: {{", *ts_tree(inside, pad + "  ", before, group), pad + "};"]
            continue
        if note:
            out.append(f"{pad}/** {note.replace('*/', '* /')} */")
        out.append(f"{pad}{before}{name}{text};")
    return out


def ts_names(names):
    return " | ".join(json.dumps(n) for n in names) or "never"


def schema_types(versions):
    """The .d.ts beside the module: what connect() gives for this schema. Nothing is imported, for it to serve any project."""
    name = versions[0][1]["name"]
    big = camel(name)
    screen, history = (every_name(versions, "fields", lambda f, bit=bit: f["to"] & bit) for bit in (SCREEN, HISTORY))
    settable = every_name(versions, "fields", lambda f: f.get("set"))
    calls, emits = (every_name(versions, "actions", lambda a, bit=bit: a["to"] & bit) for bit in (BOARD, FRONT))

    def call(c):
        params = f"params{'?' * all(p['optional'] for p in c['params'])}: {ts_object(c['params'], 'write')}" if c["params"] else ""
        back = [ts_member(r, "read") for r in c["returns"]]
        if c["once"]:  # done already, by an attempt before: `repeated`, and none of the values
            back = [x.replace(":", "?:", 1) for x in back] + ["repeated?: boolean"] * all(r["name"] != "repeated" for r in c["returns"])
        return f": ({params}) => Promise<{'{ ' + '; '.join(back) + ' }' if back else 'void'}>"

    def heard(c):
        return f": ((params: {ts_object(c['params'], 'read') if c['params'] else '{}'}) => void) | null"

    change = ts_tree([(c["name"], ts_note(f, c, last), "?: " + ts_type(c, "change")) for f, c, last in settable], "    ", "", "?")
    point = [f"{json.dumps(c['name'])}?: {ts_type(c, 'read')}" for _, c, _ in history]
    values = "{ " + "; ".join(point) + " }" if point else "{}"
    kept, asked = ts_names(c["name"] for _, c, _ in history), ts_names(c["name"] for _, c, _ in calls + settable)
    out = [f"// The types of the schema {name}. Generated by `devui schema gen`: do not edit, change the JSON and generate again.", "",
           "/** What the board published last. A value is null before the first state, when the board has none to give, and when the",
           " * version of the board does not have it. */",
           f"export interface {big}State {{",
           *ts_tree([(c["name"], ts_note(f, c, last), ": " + ts_type(c, "state")) for f, c, last in screen], "  ", "readonly "),
           "}", "",
           "/** A point of the history: `t` in ms since 1970; `min` and `max` only where the cloud reduced a long interval. */",
           f"export interface {big}Point {{", "  t: number;", "  series: number;", "  n: number;", f"  values: {values};", "  approx?: boolean;",
           f"  min?: {values};", f"  max?: {values};", "}", "",
           "/** What `await connect(...)` gives. */",
           f"export interface {big}Thing {{",
           f"  readonly state: {big}State;",
           "  /** Asks the board to change the state: everything given here, or nothing. It fails with `code`, `reason` and `field`. */",
           *(["  set(change: {", *change, "  }): Promise<void>;"] if change else ["  set(change: Record<string, never>): Promise<void>;"]),
           "  /** Whether this board has it and this person may do it. */",
           f"  can(name: {asked}): boolean;",
           "  /** The history of one or more fields, and then each new sample. Gives back what turns it off. */",
           "  history(",
           f"    fields: {kept} | readonly ({kept})[],",
           "    options: { last?: string | number; from?: number | Date; to?: number | Date; points?: number },",
           f"    fn: (points: {big}Point[], meta: {{ live: boolean; gap: {{ from: number; to: number }} | null; error: (Error & {{ readonly code: string }}) | null }}) => void,",
           "  ): () => void;",
           "  /** The rest of the library: the person, the files, the database, the connection. */",
           "  readonly tf: any;",
           "  /** What the page wants to hear of: `thing.on.state = (state) => { ... }`. */",
           "  readonly on: {",
           f"    state: ((state: {big}State) => void) | null;",
           "    online: ((online: boolean) => void) | null;",
           "    outdated: (() => void) | null;",
           *ts_tree([(c["name"], ts_action_note(a, c, last), heard(c)) for a, c, last in emits], "    "),
           "  };",
           *ts_tree([(c["name"], ts_action_note(a, c, last), call(c)) for a, c, last in calls], "  ", "readonly "),
           "}", "",
           f"declare const esquema: {{ readonly __thing?: {big}Thing }};", "export default esquema;", ""]
    return "\n".join(out)


def next_version(raw, version):
    """The bytes of a schema's file with this number. Nothing else changes: not a space, nor an end of line."""
    out, n = re.subn(rb'("version"\s*:\s*)[0-9]+', lambda m: m[1] + str(version).encode("ascii"), raw)
    # a good file has the key once, as a schema has no other `version`; written "\\u0076ersion", it is not found
    refuse(n != 1 or parse(out).get("version") != version, "bad_version", "version", f"não achei o número no arquivo: escreva {version} à mão")
    return out


# ---------------------------------------------------------------------------------------------------------------------
# the board's header of a schema: casa.h

THING_ABI = SCHEMA_ABI = 1  # DEVUI_THING_ABI of devui_thing.h and DEVUI_SCHEMA_ABI of devui_schema.h
THING_STACK = 512  # DEVUI_THING_STACK: a request with more than this, and its answer, are in the heap while the function runs
QUEUE_ITEM, QUEUE_MIN = 20, 256  # §7: what a request that waits takes besides its bytes, and the least the queue has
SMALL_CHIP = 1014  # §1.6: the longest message of the ESP8266
SMALL_MESSAGE = 200  # fits the queue of any build
SMALL_ENGINE = 384 + 4 + 12  # measured in the ELF: devui_thing_t, of which the engine of the screen is 320, and the port's pointer and event
# a function-like macro of an Arduino core or of the libc would take the name of a method: it gets a _ at the end
MACROS = set("""abs assert bit calloc cli constrain degrees free interrupts isascii isfinite isinf isnan isnormal log_d log_e log_i log_n
log_v log_w malloc max min offsetof panic radians realloc round sei signbit sq toascii tone word yield zalloc""".split())
# what the object of the program in C may not be called: a function or a variable of the libc, which on a computer would be taken
# for it even by the SDK
LIBC = set("""accept alarm bind close connect listen open pause pipe recv send socket sync
abort abs atexit clock div environ exit exp free gamma index link log main printf puts random read remove rename select
signal sleep stdin stdout stderr system time wait write y0 y1 yn j0 j1 jn""".split())

C_LOCALS = ("c", "p", "who", "reply", "answer", "novo")  # nor this: what the generated functions that use it have inside


def method(name):
    return name + "_" if name in MACROS else c_member(name)


def c_path(name, last=c_member):
    """heat.relay as a member of the struct."""
    *group, own = name.split(".")
    return ".".join([c_member(g) for g in group] + [last(own)])


def c_word(name):
    """And as one word, for the names of C: heat_relay."""
    return name.replace(".", "_")


def comment(text):
    return text.replace("*/", "* /").replace("/*", "/ *")


class Names:
    """The names the generated file gives; two different things with the same one are refused."""

    def __init__(self):
        self.taken, self.enums, self.same = {}, {}, {}

    def give(self, name, who):
        old = self.taken.setdefault(name, who)
        refuse(old != who, "c_name_clash", who, f"no código da placa, {old} e {who} teriam o mesmo nome ({name}); mude um dos dois")
        return name

    def give_reasons(self, title, reasons):
        """What each is called in C++, inside its own request: `int` and `int_` would be the same."""
        for r in reasons:
            self.give(f"{title}: {method(r)}", f"{title}, motivo {r}")

    def give_member(self, struct_name, path, name, who):
        """`name` (heat.relay) at `path` of a struct, and its group: the group int and the field int_ would be one."""
        if "." in name:
            self.give(f"{struct_name}: {path.split('.')[0]}", f"o grupo {name.split('.')[0]}")
        self.give(f"{struct_name}: {path}", who)


class Values:
    """The values of one struct: the fields, the parameters of an action, its returns or an item. `pairs` is [(as in the file,
    canonical)]."""

    def __init__(self, names, struct_name, title, big, upper, pairs):
        self.struct, self.pairs, self.enums, self.upper = names.give(struct_name, title), pairs, [], upper
        self.type = {}  # of the enums, in C++
        self.items = {}  # {list: the Values of its item}
        for f, c in pairs:  # first, as they are in the file: an enum there may be the type of one here
            if c["type"] == "list":
                own = big + camel(c_word(c["name"]))
                self.items[c["name"]] = Values(names, own + "Item", f"{title} {c['name']}, item", own, self.prefix(c), list(zip(f["fields"], c["fields"])))
        for _, c in pairs:
            who = f"{title} {c['name']}"
            names.give_member(self.struct, c_path(c["name"]), c["name"], who)
            if c["type"] == "enum":
                t = self.type[c["name"]] = big + camel(c_word(c["name"]))
                if names.enums.get(t) == (big, c["values"]):
                    continue  # a parameter and a return of one action: the same type
                names.enums[t] = (big, c["values"])
                names.give(t, who)
                constants = [names.give(f"{self.prefix(c)}_{v.upper()}", f"{who} = {v}") for v in c["values"]]
                members = [c_member(v) for v in c["values"]]
                for v, m in zip(c["values"], members):
                    names.give(f"{t}: {m}", f"{who} = {v}")
                self.enums.append((c["name"], t, members, constants, names.same.setdefault(tuple(c["values"]), t)))

    def prefix(self, c):
        """Of the constants of an enum in C."""
        return f"{self.upper}_{c_word(c['name']).upper()}"

    def cpp(self):
        """The struct, and before it the types it asks for."""
        return self.before("cpp") + self.cpp_enums() + self.struct_of([(c["name"], self.cpp_declaration(f, c)) for f, c in self.pairs],
                                                                      "struct %s {", "};")

    def c(self):
        return self.before("c") + self.c_enums() + self.struct_of([(c["name"], self.c_declaration(f, c)) for f, c in self.pairs],
                                                                  "typedef struct {", "} %s;")

    def before(self, language):
        return [x for v in self.items.values() for x in getattr(v, language)()]

    def every(self):
        """[canonical] of the values, those of the items too."""
        return [c for _, c in self.pairs] + [x for v in self.items.values() for x in v.every()]

    def struct_of(self, members, first, last):
        return [first.replace("%s", self.struct), *c_groups(members), last.replace("%s", self.struct)]

    def cpp_declaration(self, f, c):
        t = c["type"]
        kind = {"text": f"tf::Text<{c.get('max')}>", "bytes": f"tf::Bytes<{c.get('max')}>", "ipv4": "tf::Ipv4", "countdown": "tf::Countdown",
                "countup": "tf::Countup", "enum": self.type.get(c["name"])}.get(t) or C_TYPE.get(t)
        if t == "list":
            kind = f"tf::{'Items' if c['fixed'] else 'List'}<{self.items[c['name']].struct}, {c['count']}>"
        start = "" if t in ("text", "bytes", "ipv4", "countdown", "countup", "enum", "list") else \
            " = NAN" if t in NULLABLE else " = false" if t == "bool" else " = 0"
        if c.get("optional"):
            kind, start = f"tf::Optional<{kind}>", ""
        return f"{kind} {c_member(c['name'].split('.')[-1])}{start};{self.note(f, c, False)}"

    def c_declaration(self, f, c):
        member = c_member(c["name"].split(".")[-1])
        own = "value" if c.get("optional") else member
        if c["type"] in ("countdown", "countup"):
            d = f"devui_{c['type']}_t {member};"
        elif c["type"] == "list":
            item = self.items[c["name"]].struct
            d = f"{item} {own}[{c['count']}];" if c["fixed"] else f"struct {{ uint8_t count; {item} items[{c['count']}]; }} {own};"
        else:
            d = c_declaration(c, own).split(" /*")[0]
        if c.get("optional"):
            d = f"struct {{ bool has; {d} }} {member};"
        return d + self.note(f, c, True)

    def note(self, f, c, in_c):
        t, r = c["type"], written_range(f, c)
        places = len(str(c.get("scale", 1))) - 1
        parts = [f.get("label"), f.get("unit"), places and f"{places} casa{'s' * (places > 1)}",
                 f"de {r['min']} a {r['max']}" if len(r) == 2 else f"a partir de {r['min']}" if "min" in r else f"até {r['max']}" if r else None,
                 t in NULLABLE and "NAN: sem valor", t in ("text", "bytes") and f"até {c['max']} B",
                 t == "list" and f"{'' if c['fixed'] else 'até '}{c['count']} ite{'ns' if c['count'] > 1 else 'm'}",
                 t == "countdown" and ("segundos que faltam, em .left" if in_c else "segundos que faltam"),
                 t == "countup" and ("segundos que passaram, em .past" if in_c else "segundos que passaram"),
                 t == "enum" and in_c and f"{self.prefix(c)}_...", c.get("set") and "o front muda"]
        text = "; ".join(x for x in parts if x)
        return f" /* {comment(text)} */" if text else ""

    def cpp_enums(self):
        out = []
        for name, t, members, _, same in self.enums:
            if same != t:
                out.append(f"typedef {same} {t}; /* {name}: os mesmos valores */")
                continue
            out += [f"struct {t} {{ /* {name} */", f"    enum Value : uint8_t {{ {', '.join(members)} }};",
                    f"    constexpr {t}(Value v = {members[0]}) : _value(v) {{}}", "    constexpr operator Value() const { return _value; }",
                    "private:", "    Value _value;", "};"]
        return out

    def c_enums(self):
        return [f"enum {{ {', '.join(f'{x} = {i}' for i, x in enumerate(constants))} }}; /* {name} */" for name, _, _, constants, _ in self.enums]

    def c_start(self, every=False):
        """The initializer in C: the ones with no value yet. `every`: also of the items of a list with `max`, in the returns, where
        no function adds one."""
        nan = [f".{c_path(c['name'])} = NAN" for _, c in self.pairs if c["type"] in NULLABLE and not c.get("optional")]
        for _, c in self.pairs:  # in the state, an item of a list with `max` starts when it is added
            item = self.items[c["name"]].c_start() if c["type"] == "list" and (c["fixed"] or every) and not c.get("optional") else "{0}"
            if item != "{0}":
                nan.append(f".{c_path(c['name'])}{'.items' * (not c['fixed'])} = {{{', '.join([item] * c['count'])}}}")
        return "{" + (", ".join(nan) or "0") + "}"

    def c_empty(self, to, i="i"):
        """The same in lines, over a memory of zeros, with every item: `to` is what comes before a member (`p->`)."""
        out = [f"{to}{c_path(c['name'])} = NAN;" for _, c in self.pairs if c["type"] in NULLABLE and not c.get("optional")]
        for _, c in self.pairs:
            at = f"{to}{c_path(c['name'])}{'.items' * (not c.get('fixed'))}[{i}]."
            inside = self.items[c["name"]].c_empty(at) if c["type"] == "list" and not c.get("optional") else []
            if inside:
                out += [f"for (size_t {i} = 0; {i} < {c['count']}u; {i}++) {{", *("    " + x for x in inside), "}"]
        return out

    def table(self, entries, lists):
        """Puts the entries of devui_schema_value_t in `entries`, in one piece, and after them the ones of the items; and the lists
        in `lists`. Returns where they begin."""
        first = len(entries)
        entries += [None] * len(self.pairs)
        for i, (_, c) in enumerate(self.pairs):
            at = len(lists)
            entries[first + i] = self.entry(c, at)
            if c["type"] == "list":
                lists.append(None)
                item = self.items[c["name"]]
                inside = item.table(entries, lists)
                entries[inside] += f" /* {inside}: item de {c['name']} */"
                path = c_path(c["name"]) + ".value" * c.get("optional", False)
                count = "0u" if c["fixed"] else f"offsetof({self.struct}, {path}.count)"
                lists[at] = f"    {{{inside}u, sizeof({item.struct}), {count}, {len(item.pairs)}u}}, /* {at}: {c['name']} */"
        return first

    def entry(self, c, at_list=0):
        t, path = c["type"], c_path(c["name"])
        at = lambda x: f"offsetof({self.struct}, {x})"  # noqa: E731
        flags = [n for on, n in ((c.get("to", 0) & SCREEN, "DEVUI_CF_SCREEN"), (c.get("to", 0) & HISTORY, "DEVUI_CF_HISTORY"),
                                 (c.get("urgent"), "DEVUI_CF_URGENT"), (c.get("null"), "DEVUI_CF_NULL"),
                                 (c.get("optional"), "DEVUI_CF_OPTIONAL"), (c.get("fixed"), "DEVUI_CF_FIXED")) if on]
        size = len(c["values"]) if t == "enum" else c["max"] if t in ("text", "bytes") else c["count"] if t == "list" else 0
        low, high = (c_wire(c[k]) if t in NUMERIC else "0u" for k in ("min", "max"))
        value = path + ".value" * c.get("optional", False)
        if t == "list":
            low, value = f"{at_list}u", value + ".items" * (not c["fixed"])
        return (f"    {{{low}, {high}, {c_wire(c.get('tolerance', 0))}, {at(value)}, "
                f"{at(path + '.has') if c.get('optional') else '0u'}, {size}u, DEVUI_CT_{t.upper()}, {' | '.join(flags) or '0u'}, "
                f"{len(str(c.get('scale', 1))) - 1}u, {c.get('set', 0)}u, {c.get('from', 0)}u}},")


def c_wire(v):
    """A value in wire units as the 32 bits of the table; a float comes as the hexadecimal of its bytes, or null."""
    if v is None:
        return "DEVUI_SCHEMA_NO_LIMIT"
    if isinstance(v, str):
        return f"0x{int.from_bytes(bytes.fromhex(v), 'little'):08X}u"
    return f"0x{v & 0xFFFFFFFF:08X}u" if v < 0 else f"{v}u"


class BoardAction:
    """An action in the board's code: its names, its structs and what each language calls."""

    def __init__(self, names, big, upper, i, source, c):
        self.i, self.c, self.name = i, c, c["name"]
        self.board, self.front = bool(c["to"] & BOARD), bool(c["to"] & FRONT)
        title, short = f"action {self.name}", camel(c_word(self.name))
        self.big, self.upper = big + short, f"{upper}_{c_word(self.name).upper()}"
        self.params, self.returns = (
            Values(names, self.big + end, f"{title}, {what}", self.big, self.upper, list(zip(source.get(k, []), c.get(k, [])))) if c.get(k) else None
            for k, end, what in (("params", "Params", "parâmetro"), ("returns", "Returns", "retorno")))
        names.give_reasons(title, c.get("refuse", []))
        self.reasons = [(method(r), names.give(f"{self.upper}_{r.upper()}", f"{title}, motivo {r}")) for r in c.get("refuse", [])]
        self.word, self.slot = c_word(self.name), method(c_word(self.name))
        names.give(f"on em C: {self.slot}", title)
        names.give_member("on", c_path(self.name, method), self.name, title)
        if self.board:
            names.give(self.big, title)
        self.short = short if "." in self.name and self.board else None

    def structs(self):
        return [x for x in (self.params, self.returns) if x]

    def cpp_request(self):
        """The type a function of the program receives."""
        if not self.board:
            return []
        params = self.params.struct if self.params else "tf::NoParams"
        answers = ["ok = 0", *(f"{r} = {i + 1}" for i, (r, _) in enumerate(self.reasons)), "later = DEVUI_THING_LATER"]
        return [f"struct {self.big} : {params}, tf::Who {{", f"    typedef {params} Params;",
                f"    typedef {self.returns.struct if self.returns else 'tf::NoReply'} Reply;",
                f"    enum Answer : uint16_t {{ {', '.join(answers)} }};", *(["    Reply reply;"] if self.returns else []), "};"]

    def cpp_sends(self, values, call):
        """The parameters of a method that sends `values`, and the argument of `call`."""
        if not values:
            return "()", call.replace("%s", "nullptr")
        empty = " = {}" if all(c["optional"] for _, c in values.pairs) else ""
        return f"(const {values.struct} &p{empty})", call.replace("%s", "&p")

    def cpp_ui(self, contract):
        args, call = self.cpp_sends(self.params, f"devui_thing_emit(&{contract}, {self.i}, %s)")
        return f"static bool {method(self.name.split('.')[-1])}{args} {{ return {call}; }}"

    def cpp_done(self, contract):
        args, call = self.cpp_sends(self.returns, f"devui_thing_done(&{contract}, {self.i}, 0, %s)")
        return "\n".join(["struct {", f"    static bool ok{args} {{ return {call}; }}",
                          *(f"    static bool {r}() {{ return devui_thing_done(&{contract}, {self.i}, {i + 1}, nullptr); }}"
                            for i, (r, _) in enumerate(self.reasons)), f"}} {method(self.name.split('.')[-1])};"])

    def size(self):
        """What its function has at hand, in bytes: the parameters, who asked and the returns."""
        return request_layout(self.c["params"], self.c.get("returns", []))

    def c_handler(self):
        args = ([f"const {self.params.struct} *p"] if self.params else []) + ([f"{self.returns.struct} *reply"] if self.returns else [])
        return f"uint16_t (*{self.slot})({', '.join(args + ['const devui_thing_who_t *who'])});"

    def c_run(self, name, thing):
        """The function of this action, alone: its parameters are not in the stack of the others."""
        if self.size() > THING_STACK:
            return c_run_borrowed(name, self.word, f"{thing}.on.{self.slot}", self.params and self.params.struct, self.returns)
        args = ["&p"] * bool(self.params) + ["&reply"] * bool(self.returns) + ["&who"]
        out = [f"static DEVUI_THING_APART uint16_t {name}_run_{self.word}(devui_thing_call_t *c)", "{", "    devui_thing_who_t who;", "    uint16_t answer;",
               *([f"    {self.params.struct} p;"] if self.params else []),
               *([f"    {self.returns.struct} reply = {self.returns.c_start(every=True)};"] if self.returns else [])]
        if self.params:
            out += ["    if (!devui_thing_read(c, &p)) {", f"        {name}_wipe(&p, sizeof p);", "        return DEVUI_THING_LOST;", "    }"]
        out += ["    devui_thing_asker(c, &who);", f"    answer = {thing}.on.{self.slot}({', '.join(args)});"]
        if self.params:
            out.append(f"    {name}_wipe(&p, sizeof p);")
        if self.returns:
            out += ["    if (answer == 0 && !devui_thing_returns(c, &reply)) {", "        answer = DEVUI_THING_LOST;", "    }",
                    f"    {name}_wipe(&reply, sizeof reply);"]
        return out + ["    return answer;", "}"]


def c_run_borrowed(name, word, function, params, returns):
    """The same for what is too big for the stack: in the heap, while the function runs (devui_thing_borrow)."""
    members = [f"        {params} p;"] * bool(params) + ([f"        {returns.struct} reply;"] if returns else [])
    args = ["&m->p"] * bool(params) + ["&m->reply"] * bool(returns) + ["&who"]
    end = "devui_thing_give_back(m, sizeof *m);"
    out = [f"static DEVUI_THING_APART uint16_t {name}_run_{word}(devui_thing_call_t *c)", "{", "    struct {", *members,
           "    } *const m = devui_thing_borrow(sizeof *m); /* grande demais para a pilha */", "    devui_thing_who_t who;", "    uint16_t answer;",
           "    if (m == NULL) {", "        return DEVUI_THING_BUSY;", "    }"]
    if params:
        out += ["    if (!devui_thing_read(c, &m->p)) {", f"        {end}", "        return DEVUI_THING_LOST;", "    }"]
    if returns:
        out += ["    " + x for x in returns.c_empty("m->reply.")]
    out += ["    devui_thing_asker(c, &who);", f"    answer = {function}({', '.join(args)});"]
    if returns:
        out += ["    if (answer == 0 && !devui_thing_returns(c, &m->reply)) {", "        answer = DEVUI_THING_LOST;", "    }"]
    return out + [f"    {end}", "    return answer;", "}"]


# ---- the account of the memory: the ESP8266 lays out a struct as every other chip of 32 bits


def up(n, align):
    return -(-n // align) * align


def value_layout(c):
    """(bytes, alignment) of a value in its struct."""
    t = c["type"]
    if t == "list":
        size, align = struct_layout(c["fields"])
        size *= c["count"]
        size = size if c["fixed"] else up(align + size, align)
        return (up(align + size, align), align) if c.get("optional") else (size, align)
    size, align = {"text": (c.get("max", 0) + 1 if t == "text" else 0, 1), "bytes": (up(c.get("max", 0), 2) + 2 if t == "bytes" else 0, 2),
                   "ipv4": (4, 1), "countdown": (8, 4), "countup": (8, 4), "decimal": (4, 4), "decimal32": (8, 8)}.get(t) or (SIZE[t], SIZE[t])
    return (up(align + size, align), align) if c.get("optional") else (size, align)


def struct_layout(values):
    """The same of the struct of these values, with its groups."""
    parts, groups = [], {}
    for c in values:
        group, dot, own = c["name"].partition(".")
        if not dot:
            parts.append(value_layout(c))
        elif group in groups:
            groups[group].append({**c, "name": own})
        else:
            groups[group] = [{**c, "name": own}]
            parts.append(groups[group])
    at, most = 0, 1
    for p in parts:
        size, align = struct_layout(p) if isinstance(p, list) else p
        at, most = up(at, align) + size, max(most, align)
    return max(up(at, most), 1), most


def request_layout(params, returns=()):
    """The bytes of the struct a function of the program receives, in C++: the parameters, who asked and the reply."""
    size, most = struct_layout(params) if params else (0, 1)
    size += 19  # tf::Who
    if returns:
        n, align = struct_layout(returns)
        size, most = up(size, align) + n, max(most, align)
    return up(size, most)


def borrowed(c):
    """The most a function of the program takes of the heap while it runs; 0: they all fit the stack."""
    sizes = [request_layout(a["params"], a["returns"]) for a in c["actions"] if a["to"] & BOARD]
    sizes += [request_layout(c["fields"])] * any(f["set"] for f in c["fields"])
    return max([n for n in sizes if n > THING_STACK], default=0)


def request_size(c):
    """The longest request the board takes, with its header; 0 if it takes none."""
    return max([set_size(c["fields"])] * any(f["set"] for f in c["fields"]) + [action_size(a) for a in c["actions"] if a["to"] & BOARD], default=0)


def queue_size(c):
    """§7: two of the longest request, each in whole words."""
    n = request_size(c)
    return max(QUEUE_MIN, 2 * up(QUEUE_ITEM + n, 4)) if n else 0


def later_count(c):
    """A place for each action that comes to the board, in their order; one only to the front has none."""
    return sum(1 for a in c["actions"] if a["to"] & BOARD)


def work_size(c):
    """What the engine of the screen asks for: the values twice, a countdown with 2 B more and a list as in its struct, and a bit a
    field; and the record of a sample that is the application's."""
    screen = [f for f in c["fields"] if f["to"] & SCREEN]
    slots = sum(4 if f["type"] == "countdown" else value_layout(f)[0] if f["type"] == "list" else field_size(f) for f in screen)
    return 2 * slots + bits_size(len(screen)) + (28 + sample_size(c) if c["history"] and c["history"]["buffer"] == -1 else 0)


def board_ram(c):
    """[(what, bytes)] of the RAM in the ESP8266. `variáveis e funções` counts every function as one of the forms that take 4 B
    more (devui_thing.hpp)."""
    size, align = struct_layout(c["fields"]) if c["fields"] else (1, 1)
    functions = sum(1 for a in c["actions"] if a["to"] & BOARD) + 2 * any(f["set"] for f in c["fields"])
    align = max(align, 4) if functions else align
    h = c["history"]
    return [(what, n) for what, n in (
        ("motor", SMALL_ENGINE), ("histórico", h["buffer"] if h and h["buffer"] != -1 else 0), ("fila dos pedidos", queue_size(c)),
        ("variáveis", up(up(size, 4) + 4 * functions, align) if functions else size), ("funções", 4 * functions),
        ("tela", up(work_size(c), 4)), ("esquema", 112 + up(len(c["name"]) + 1 + 17, 4)), ("actions", 16 * later_count(c)),
        ("once", 164 * any(a.get("once") for a in c["actions"]))) if n]


def board_flash(c):
    """The bytes of the tables."""
    values = c["fields"] + [x for a in c["actions"] for x in a["params"] + a.get("returns", [])]
    lists = [x for x in values if x["type"] == "list"]
    return 24 * (len(values) + sum(len(x["fields"]) for x in lists)) + 8 * len(lists) + 16 * len(c["actions"]) + 16 * len(c["fields"]) + 88


def number(n):
    return f"{n:,}".replace(",", ".")


def board_account(c):
    ram = board_ram(c)
    return [f"RAM no ESP8266: até {number(sum(n for _, n in ram))} B ({', '.join(f'{what} {number(n)}' for what, n in ram)})",
            *([f"memória livre que uma função usa enquanto roda: até {number(borrowed(c))} B, por não caber na pilha"] if borrowed(c) else []),
            f"flash: {number(board_flash(c))} B de tabelas, além do código do SDK"]


# ---- the file


def heaviest(values):
    """What weighs the most in a message, for who has to make it smaller."""
    top = max(values, key=field_size, default=None)
    way = " (uma lista maior se devolve em partes, por uma action, ou fica no banco de dados)"
    return f"; o que mais pesa é {top['name']}, com {field_size(top)} B{way * (top['type'] == 'list')}" if top else ""


def state_size(c):
    """The longest message of the screen: the whole state or, with many fields or lists, the change of all of them (§3)."""
    screen = [f for f in c["fields"] if f["to"] & SCREEN]
    return screen_size(c) + max(SCREEN_HEADER, 5 + bits_size(len(screen)) + sum(f["type"] == "list" for f in screen))


def board_limits(c):
    """The compile-time checks: only there are the chip and its queue known."""
    name, up_ = c["name"], c["name"].upper()
    out, checks = [], []
    if c["screen"]:
        checks.append((state_size(c), "o estado completo", [f for f in c["fields"] if f["to"] & SCREEN]))
    if c["history"]:
        checks.append((sample_in_block(c) + BLOCK_HEADER, "uma amostra do histórico", [f for f in c["fields"] if f["to"] & HISTORY]))
    for bit, size, what, k in ((BOARD, reply_size, "a resposta de {}", "returns"),
                               (FRONT, lambda a: ACTION_HEADER + values_size(a["params"]), "a action {} para o front", "params")):
        those = [a for a in c["actions"] if a["to"] & bit]
        if those:
            top = max(those, key=size)
            checks.append((size(top), what.format(top["name"]), top[k]))
    checks = [x for x in checks if x[0] > SMALL_MESSAGE]
    if checks:
        out += ["#ifdef DEVUI_CONN_TXQ", f"#define {up_}_TXQ DEVUI_CONN_TXQ", "#else",
                f"#define {up_}_TXQ {DEFAULT_TXQ}u /* o padrão de devui_conn.h */", "#endif"]
        fits = lambda some: [f'static_assert({n + QUEUE_HEADER}u <= {up_}_TXQ, "{name}: {what} chega a {n} B e não cabe na fila de envio '  # noqa: E731
                             f'deste chip, DEVUI_CONN_TXQ{heaviest(vs)}");' for n, what, vs in some]
        never = [x for x in checks if x[0] > SMALL_CHIP]
        out += fits([x for x in checks if x not in never])
        if never:
            out += ["#if defined(DEVUI_PROFILE_8266) && DEVUI_PROFILE_8266",
                    *(f'#error "{name}: {what} chega a {n} B, e o ESP8266 envia até {SMALL_CHIP} B{heaviest(vs)}"' for n, what, vs in never),
                    "#else", *fits(never), "#endif"]
        out += [f"#undef {up_}_TXQ"]
    if request_size(c) > SMALL_CHIP:
        big = [(set_size(c["fields"]), "o pedido que muda todos os campos com set", [f for f in c["fields"] if f["set"]])] \
            + [(action_size(a), f"o pedido de {a['name']}", a["params"]) for a in c["actions"] if a["to"] & BOARD]
        n, what, vs = max(big, key=lambda x: x[0])
        out += ["#if defined(DEVUI_PROFILE_8266) && DEVUI_PROFILE_8266",
                f'#error "{name}: {what} chega a {n} B, e o ESP8266 recebe até {SMALL_CHIP} B{heaviest(vs)}"', "#endif"]
    return out


BOARD_MACROS = """\
/* Uma cópia só no programa, por mais arquivos que incluam este. */
#ifndef DEVUI_THING_ONCE
#if defined(__cplusplus)
#define DEVUI_THING_ONCE inline
#define DEVUI_THING_MEMORY(type, name, n) inline type name[n]
#elif defined(_WIN32)
#define DEVUI_THING_ONCE __declspec(selectany)
#define DEVUI_THING_MEMORY(type, name, n) __declspec(selectany) type name[n] = {0}
#else
#define DEVUI_THING_ONCE __attribute__((weak))
#define DEVUI_THING_MEMORY(type, name, n) __attribute__((weak)) type name[n]
#endif
#endif
#ifndef DEVUI_THING_APART /* uma função que o compilador não junta a outra: o que ela tem na pilha é só dela */
#if defined(__GNUC__)
#define DEVUI_THING_APART __attribute__((noinline))
#else
#define DEVUI_THING_APART __declspec(noinline)
#endif
#endif
#ifndef DEVUI_CONTRACT_FLASH /* no ESP8266, uma constante ocupa RAM se não for posta na flash */
#if defined(ARDUINO_ARCH_ESP8266)
#include <pgmspace.h>
#define DEVUI_CONTRACT_FLASH PROGMEM
#else
#define DEVUI_CONTRACT_FLASH
#endif
#endif
"""


def schema_header(source, c):
    """The header of a schema (`source`, as in the file, and `c`, canonical), for the board."""
    name, big, upper = c["name"], camel(c["name"]), c["name"].upper()
    refuse(name == "devui" or name.startswith("devui_"), "c_name_clash", "name",
           f"em C, os nomes do código de {name} seriam os do próprio SDK (devui_); mude o nome do esquema")
    names = Names()
    for x in (f"{upper}_H", f"{upper}_TXQ", big + "Set", big + "Thing"):
        names.give(x, "o próprio arquivo gerado")
    state = Values(names, big + "State", "campo", big, upper, list(zip(source.get("fields", []), c["fields"])))
    actions = [BoardAction(names, big, upper, i, *x) for i, x in enumerate(zip(source.get("actions", []), c["actions"]))]
    for f in c["fields"]:
        if f["type"] in ("text", "ipv4", "bytes", "countdown", "countup"):  # board_c_functions gives these a function
            names.give(f"{name}_set_{c_word(f['name'])}", f"campo {f['name']}")
        if f["type"] == "list" and not f["fixed"]:
            names.give(f"{name}_add_{c_word(f['name'])}", f"campo {f['name']}")
    settable = any(f["set"] for f in c["fields"])
    names.give_reasons("a mudança do estado", c["refuse"])
    reasons = [(method(r), names.give(f"{upper}_SET_{r.upper()}", f"motivo {r}")) for r in c["refuse"]]
    out = [f"/* {name}, versão {c['version']}. Gerado por `devui schema gen`: não edite; mude o esquema e gere de novo.", " *",
           *(" *   " + x for x in account(c, pt=True) + messages_account(c) + board_account(c)), " */",
           f"#ifndef {upper}_H", f"#define {upper}_H", "",
           "#ifdef DEVUI_THING_SCHEMA", f'#error "um programa tem um esquema só, e {name}.h é o segundo: junte os dois num só"', "#endif",
           "#define DEVUI_THING_SCHEMA", "", "#if defined(__has_include)", "#if !__has_include(<devui/devui_thing.h>)",
           '#error "o SDK do ThingFace instalado não conhece o esquema: atualize o SDK"', "#endif", "#endif",
           "#include <assert.h>", "#include <math.h>", "#include <string.h>", "#ifdef __cplusplus", "#include <devui/devui_thing.hpp>", "#else",
           "#include <devui/devui_thing.h>", "#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L",
           f'#error "{name}.h pede C11 ou mais novo: compile com -std=gnu11"', "#endif", "#endif",
           f"#if DEVUI_THING_ABI != {THING_ABI} || DEVUI_SCHEMA_ABI != {SCHEMA_ABI}",
           f'#error "{name}.h foi gerado para outra versão do SDK do ThingFace: gere o código de novo com o devui do SDK instalado"', "#endif", "",
           BOARD_MACROS, "#ifdef __cplusplus", ""]
    out += board_cpp(c, big, names, state, actions, settable, reasons)
    out += ["", "#else /* C */", ""]
    out += board_c(c, big, state, actions, settable, reasons)
    out += ["", "#endif", ""]
    out += board_tables(c, big, state, actions)
    out += ["", "#ifdef __cplusplus", f"}} /* namespace {name}_generated */", "#else", ""]
    out += board_c_functions(c, state, actions)
    limits = board_limits(c)
    out += ["", "#endif", *(["", *limits, ""] if limits else []), "#endif", ""]
    return "\n".join(out)


def board_cpp(c, big, names, state, actions, settable, reasons):
    """The structs and the object `thing` of C++."""
    name = c["name"]
    contract, out = f"{name}_contract", []
    for v in [state] + [s for a in actions for s in a.structs()]:
        out += v.cpp()
    for a in actions:
        out += a.cpp_request()
    shorts = [a.short for a in actions if a.short]
    out += [f"typedef {a.big} {a.short};" for a in actions if a.short and shorts.count(a.short) == 1 and a.short not in names.taken]
    if settable:
        out += [f"struct {big}Set : {big}State, tf::Who {{ /* o estado como ficaria */", f"    typedef {big}State Params;", "    typedef tf::NoReply Reply;",
                "    enum Answer : uint16_t { " + ", ".join(["ok = 0", *(f"{r} = {i + 1}" for i, (r, _) in enumerate(reasons)),
                                                            "invalid = DEVUI_THING_INVALID | 255u"]) + " };", "};"]
    board, front = [a for a in actions if a.board], [a for a in actions if a.front]
    on = [(a.name, f"tf::On<{a.big}> {method(a.name.split('.')[-1])};") for a in board]
    on += [("set", f"tf::On<{big}Set> set; /* opcional: confere uma mudança antes de ela valer */"),
           ("changed", f"tf::Changed<{big}State> changed; /* opcional: o front mudou, e já vale */")] if settable else []
    out += ["", f"namespace {name}_generated {{", f"extern const devui_thing_contract_t {contract};"]
    parts = [("On", "on", on), ("Ui", "ui", [(a.name, a.cpp_ui(contract)) for a in front]),
             ("Done", "done", [(a.name, a.cpp_done(contract)) for a in board])]
    for kind, _, members in parts:
        if members:
            out += [f"struct {kind} {{", *c_groups(members), "};"]
    out += ["}", "", f"struct {big}Thing : {big}State, tf::Thing<{name}_generated::{contract}> {{"]
    out += [f"    {'static constexpr ' * (k != 'On')}{name}_generated::{k} {member}{'{}' * (k != 'On')};" for k, member, members in parts if members]
    out += ["};", f"inline {big}Thing thing;", "", f"namespace {name}_generated {{", f"inline uint16_t {name}_call(devui_thing_call_t *c)", "{"]
    if not board and not settable:
        return out + ["    (void)c;", "    return DEVUI_THING_NONE;", "}"]
    out.append("    switch (c->action) {")
    out += [f"    case {a.i}: return thing.on.{c_path(a.name, method)}.run(c);" for a in board]
    if settable:
        out += ["    case DEVUI_THING_SET: return thing.on.set.run(c);", "    case DEVUI_THING_CHANGED: return thing.on.changed.run(thing);"]
    return out + ["    default: return DEVUI_THING_NONE;", "    }", "}"]


def c_object(name):
    return name + "_" if name in RESERVED or name in LIBC or name in C_LOCALS else name


def board_c(c, big, state, actions, settable, reasons):
    """The structs and the object of the program in C."""
    name, thing, out = c["name"], c_object(c["name"]), []
    fields = c_groups([(x["name"], state.c_declaration(f, x)) for f, x in state.pairs]) or ["    uint8_t empty; /* sem campos */"]
    for v in [state] + [s for a in actions for s in a.structs()]:
        out += v.c() if v.pairs else ["typedef struct {", *fields, f"}} {v.struct};"]
    for x, items in [(f"{a.name}: 0 é ok, e DEVUI_THING_LATER, depois", a.reasons) for a in actions] + [("on.set: 0 é ok", reasons)]:
        if items:
            out.append(f"enum {{ {', '.join(f'{k} = {i + 1}' for i, (_, k) in enumerate(items))} }}; /* {x} */")
    board = [a for a in actions if a.board]
    handlers = [a.c_handler() for a in board]
    handlers += [f"uint16_t (*set)(const {big}State *novo, const devui_thing_who_t *who); /* opcional: confere uma mudança antes de ela valer */",
                 f"void (*changed)(const {big}State *s); /* opcional: o front mudou, e já vale */"] if settable else []
    out += ["typedef struct {", "    union {", f"        {big}State state; /* todas as variáveis, para copiar */", "        struct {",
            *("        " + x for x in fields), "        };", "    };"]
    out += ["    struct {", *("        " + x for x in handlers), "    } on;"] if handlers else []
    nan = state.c_start() if state.pairs else "{0}"  # {0} is of the whole object: inside .state, GCC asks for the inner braces
    out += [f"}} {name}_thing_t;", f"DEVUI_THING_ONCE {name}_thing_t {thing} = {nan if nan == '{0}' else f'{{.state = {nan}}}'};", ""]
    big_set = settable and request_layout(c["fields"]) > THING_STACK
    if (settable and not big_set) or any((a.params or a.returns) and a.size() <= THING_STACK for a in board):
        out += ["/* Um parâmetro pode ser uma senha: nada do pedido fica na pilha. */", f"static void {name}_wipe(void *p, size_t n)", "{",
                "    volatile uint8_t *b = (volatile uint8_t *)p; /* um memset no fim da função o compilador tira */",
                "    while (n-- != 0) {", "        *b++ = 0;", "    }", "}"]
    for a in board:
        out += a.c_run(name, thing)
    if big_set:
        out += c_run_borrowed(name, "set", f"{thing}.on.set", state.struct, None)
    elif settable:
        out += [f"static DEVUI_THING_APART uint16_t {name}_run_set(devui_thing_call_t *c)", "{", "    devui_thing_who_t who;", "    uint16_t answer;",
                f"    {big}State novo;", "    if (!devui_thing_read(c, &novo)) {", f"        {name}_wipe(&novo, sizeof novo);",
                "        return DEVUI_THING_LOST;", "    }", "    devui_thing_asker(c, &who);", f"    answer = {thing}.on.set(&novo, &who);",
                f"    {name}_wipe(&novo, sizeof novo);", "    return answer;", "}"]
    out += [f"static uint16_t {name}_call(devui_thing_call_t *c)", "{"]
    if board or settable:
        out.append("    switch (c->action) {")
        for case, slot, run in [(a.i, a.slot, a.word) for a in board] + [("DEVUI_THING_SET", "set", "set")] * settable:
            out += [f"    case {case}:", f"        return {thing}.on.{slot} == NULL ? DEVUI_THING_NONE : {name}_run_{run}(c);"]
        if settable:
            out += ["    case DEVUI_THING_CHANGED:", f"        if ({thing}.on.changed == NULL) {{", "            return DEVUI_THING_NONE;", "        }", f"        {thing}.on.changed(&{thing}.state);", "        return 0;"]
        out += ["    default:", "        return DEVUI_THING_NONE;", "    }"]
    else:
        out += ["    (void)c;", "    return DEVUI_THING_NONE;"]
    return out + ["}"]


def board_tables(c, big, state, actions):
    """The constants and the memories, the same text for C and C++."""
    name, once = c["name"], any(a.get("once") for a in c["actions"])
    entries, lists, first, out = [], [], {}, []
    state.table(entries, lists)
    for a in actions:
        for k, v in (("params", a.params), ("returns", a.returns)):
            if v:
                first[a.i, k] = v.table(entries, lists)
                entries[first[a.i, k]] += f" /* {first[a.i, k]}: {a.name}, {'parâmetros' if k == 'params' else 'retornos'} */"
    if entries:
        out += [f"DEVUI_THING_ONCE const devui_schema_value_t {name}_values[{len(entries)}] DEVUI_CONTRACT_FLASH = {{",
                "    /* min, max, tolerance, offset, has, size, type, flags, decimals, set, from */", *entries, "};"]
    if lists:
        out += [f"DEVUI_THING_ONCE const devui_schema_list_t {name}_lists[{len(lists)}] DEVUI_CONTRACT_FLASH = {{",
                "    /* first, stride, count_at, items */", *lists, "};"]
    if actions:
        out += [f"DEVUI_THING_ONCE const devui_schema_action_t {name}_actions[{len(actions)}] DEVUI_CONTRACT_FLASH = {{",
                "    /* timeout, params, returns, params_size, param_count, return_count, to, role, from, flags */"]
        for a in actions:
            x = a.c
            flags = " | ".join(n for k, n in (("once", "DEVUI_SCHEMA_ONCE"), ("reads", "DEVUI_SCHEMA_READS")) if x.get(k)) or "0u"
            out.append(f"    {{{x.get('timeout', 0)}u, {first.get((a.i, 'params'), 0)}u, {first.get((a.i, 'returns'), 0)}u, "
                       f"{f'sizeof({a.params.struct})' if a.params else '0u'}, {len(x['params'])}u, {len(x.get('returns', []))}u, {x['to']}u, "
                       f"{x.get('role', 0)}u, {x.get('from', 0)}u, {flags}}}, /* {a.i}: {a.name} */")
        out.append("};")
    if c["fields"]:  # `max` there is only of a text and of the bytes, and a board may always publish a decimal with no value
        out += [f"DEVUI_THING_ONCE const devui_contract_field_t {name}_fields[{len(c['fields'])}] DEVUI_CONTRACT_FLASH = {{",
                "    /* os mesmos campos, para o motor da tela e do histórico: offset, tolerance, scale, max, type, flags */",
                *(c_field({**f, "null": f["type"] in DECIMALS, "max": f["max"] if f["type"] in ("text", "bytes") else 0}, state.struct, c_path(f["name"]))
                  for f in c["fields"]), "};"]
    h, queue, later = c["history"], queue_size(c), later_count(c)
    memories = [("uint32_t", "work", -(-work_size(c) // 4)), ("uint32_t", "history", -(-h["buffer"] // 4) if h and h["buffer"] != -1 else 0),
                ("uint32_t", "queue", queue // 4), ("devui_thing_later_t", "later", later), ("devui_schema_once_t", "once", int(once))]
    out += [f"DEVUI_THING_MEMORY({t}, {name}_{what}, {n});" for t, what, n in memories if n]
    fs, (hash1, hash2) = c["fields"], c_hash(c)
    counts = [len(fs), len(actions), sum(1 for f in fs if f["to"] & SCREEN), sum(1 for f in fs if f["set"])]
    out += [f"DEVUI_THING_ONCE const devui_thing_def_t {name}_def DEVUI_CONTRACT_FLASH = {{",
            f'    {{"{name}", {f"{name}_values" if entries else "NULL"}, {f"{name}_lists, devui_schema_lists" if lists else "NULL, NULL"}, '
            f'{f"{name}_actions" if actions else "NULL"},', f"     {hash1}", f"     {hash2},",
            f"     {c['version']}u, " + ", ".join(f"{n}u" for n in counts) + f", {c_bool(history_only(c))}}}, /* fields, actions, screen, set, history only */",
            f"    {name}_call, {name}_object, {f'(uint8_t *){name}_queue' if queue else 'NULL'}, {f'{name}_later' if later else 'NULL'}, "
            f"{f'{name}_once' if once else 'NULL'},",
            f"    {queue}u, sizeof({state.struct}), {c_bool(any(f['type'] in ('countdown', 'countup') for f in fs))}, "
            f"{c_bool(any(a['to'] & BOARD and a['role'] == ROLES['reader'] for a in c['actions']))}}}; /* counts, reader */"]
    # with no field on the screen the whole state goes just the same, to say which boot it is (§3): `every` 0, `alive` 30 s
    rates = [c["screen"][k] for k in SCREEN_KEYS] if c["screen"] else [0, 30000, 60000, 0]
    contract = c_contract(c, name, state.struct, rates)
    return [f"#ifdef __cplusplus", f"inline constexpr {state.struct} *{name}_object = &thing;", "#else",
            f"#define {name}_object &{c_object(name)}.state", "#endif", *out,
            f"DEVUI_THING_ONCE const devui_thing_contract_t {name}_contract = {{{{", *contract, f"}}, &{name}_def}};",
            "#ifndef __cplusplus", f"#undef {name}_object", "#endif"]


def board_c_functions(c, state, actions):
    """What the program calls in C."""
    name = c["name"]
    this, contract = f"{name}_thing_t *c", f"&{name}_contract"
    every = [x for v in [state] + [s for a in actions for s in a.structs()] for x in v.every()]
    out = ["/* A versão do firmware de quem não dá outra, nem tem a do projeto (o PROJECT_VER do ESP-IDF): a data em que o arquivo que",
           " * chama o begin foi compilado. */",
           f"static inline const char *{name}_built(void)", "{", "    static char text[17];",
           '    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";', "    const char *const d = __DATE__, *const t = __TIME__;",
           "    int m = 0;", "    while (m < 11 && memcmp(months + 3 * m, d, 3) != 0) {", "        m++;", "    }",
           "    memcpy(text, d + 7, 4);", "    text[4] = text[7] = '-';", "    text[5] = (char)('0' + (m + 1) / 10);",
           "    text[6] = (char)('0' + (m + 1) % 10);", "    text[8] = d[4] == ' ' ? '0' : d[4];", "    text[9] = d[5];", "    text[10] = ' ';",
           "    memcpy(text + 11, t, 5);", "    return text;", "}",
           "/* `o->config`: um devui_config_t inteiro, para quem não usa o padrão; `abi` e `built` não precisam ser preenchidos. 0, ou o",
           " * erro do SDK. */",
           f"static inline int {name}_begin_with({this}, const struct devui_thing_options *o)", "{", "    struct devui_thing_options x = *o;", "    (void)c;",
           "    x.abi = DEVUI_THING_ABI;", f"    x.built = {name}_built();", f"    return devui_thing_begin({contract}, &x);", "}",
           "/* `key`: a chave do produto (pk_...). */",
           f"static inline int {name}_begin({this}, const char *key)", "{", "    const struct devui_thing_options o = {.key = key};",
           f"    return {name}_begin_with(c, &o);", "}",
           "/* Publica o que mudou e atende os pedidos; depois dorme até wait_ms, ou até chegar um pedido. */",
           f"static inline void {name}_loop({this}, uint32_t wait_ms)", "{", "    (void)c;", f"    devui_thing_wait({contract}, wait_ms);", "}"]
    if any(x["type"] == "text" for x in every):
        out += ["/* Um texto numa variável, num parâmetro ou num retorno: casa_text(p.nome, sizeof p.nome, \"...\"). O maior é cortado onde".replace("casa_", name + "_"),
                " * começa um caractere. */", f"static inline void {name}_text(char *to, size_t size, const char *from)", "{", "    size_t n = 0;",
                "    from = from != NULL ? from : \"\";", "    for (; n + 1 < size && *from != 0; n++) {", "        to[n] = *from++;", "    }",
                "    if (((uint8_t)*from & 0xC0u) == 0x80u) {",
                "        while (n != 0 && ((uint8_t)to[--n] & 0xC0u) == 0x80u) {", "        }", "    }", "    memset(to + n, 0, size - n);", "}"]
    for _, f in state.pairs:
        path, t = f"c->{c_path(f['name'])}", f["type"]
        head = f"static inline void {name}_set_{c_word(f['name'])}({this}, "
        if t == "text":
            out.append(f"{head}const char *text) {{ {name}_text({path}, sizeof {path}, text); }}")
        elif t == "ipv4":
            out.append(f"{head}const uint8_t ip[4]) {{ memcpy({path}, ip, 4); }}")
        elif t == "bytes":
            out += [f"{head}const void *data, size_t len)", "{", f"    {path}.len = (uint16_t)(len < {f['max']}u ? len : {f['max']}u);",
                    f"    if ({path}.len != 0) {{", f"        memmove({path}.data, data, {path}.len);", "    }", "}"]
        elif t == "countdown":  # as devui_thing.hpp
            out += [f"{head}uint32_t seconds) /* 0 para */", "{", f"    {path}.left = (uint16_t)(seconds < 0xFFFFu ? seconds : 0xFFFFu);",
                    f"    {path}.end = seconds != 0 ? devui_thing_now_s() + {path}.left : 0;", "}"]
        elif t == "list" and not f["fixed"]:
            item, word = state.items[f["name"]], c_word(f["name"])
            out += [f"/* Um item novo no fim de {f['name']}, vazio, para preencher; NULL com a lista cheia. */",
                    f"static inline {item.struct} *{name}_add_{word}({this})", "{", f"    {item.struct} *x;", f"    if ({path}.count >= {f['count']}u) {{",
                    "        return NULL;", "    }", f"    x = &{path}.items[{path}.count++];", "    memset(x, 0, sizeof *x);",
                    *("    " + x for x in item.c_empty("x->")), "    return x;", "}",
                    f"/* Tira o item da posição `at`, de 0 em diante; false se não há. */",
                    f"static inline bool {name}_remove_{word}({this}, size_t at)", "{", f"    if (at >= {path}.count || {path}.count > {f['count']}u) {{",
                    "        return false;", "    }", f"    {path}.count--;",
                    f"    memmove(&{path}.items[at], &{path}.items[at + 1u], ({path}.count - at) * sizeof {path}.items[0]);",
                    f"    memset(&{path}.items[{path}.count], 0, sizeof {path}.items[0]);", "    return true;", "}"]
        elif t == "countup":
            out += [f"{head}uint32_t seconds) /* 0: começa agora */", "{", f"    {path}.past = seconds;",
                    f"    {path}.since = devui_thing_now_s() - seconds;", "}"]
    for a in actions:
        if a.front:
            args, p = (f", const {a.params.struct} *p", "p") if a.params else ("", "NULL")
            out.append(f"static inline bool {name}_ui_{a.word}({this}{args}) {{ (void)c; return devui_thing_emit({contract}, {a.i}, {p}); }}")
        if a.board:
            args, p = (f", const {a.returns.struct} *reply", "reply") if a.returns else ("", "NULL")
            out.append(f"static inline bool {name}_done_{a.word}({this}, uint16_t answer{args}) "
                       f"{{ (void)c; return devui_thing_done({contract}, {a.i}, answer, {p}); }}")
    return out

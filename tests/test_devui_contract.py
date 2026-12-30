#!/usr/bin/env python3
"""Tests of tools/devui_contract.py and of `devui contract` (P95; thingface-hub docs/protocol/contrato-1.md):

  - every contract of tests/vectors/contrato-1.vec gives its canonical form, hash and sample, or its refusal code;
  - the refusals the vectors do not have, with the field and the reason, and the rules between versions;
  - the generated files of tests/contract/ are what its JSONs give now, the same bytes at every run;
  - the generated header, compiled as C99, C11, C++11 and C++17 with every warning an error, included from two
    files (and from C and C++ in one program): one copy of the memories, each field of the table at its member, and the
    #errors and the compile-time checks seen failing. It needs gcc and g++ (CC and CXX choose others): without them
    these are skipped, and say so;
  - the JS module read by node, when there is one;
  - `push`, `get` and `set` against a fake API of the standard library, as in test_devui_cli.py."""

import http.server
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import devui  # noqa: E402
import devui_contract as dc  # noqa: E402
from test_devui_cli import CRED, JWT, KEY, PKEY, CliBase  # noqa: E402

VEC = os.path.join(HERE, "vectors", "contrato-1.vec")
DATA = os.path.join(HERE, "contract")
V1, V2 = (os.path.join(DATA, f"thermostat.v{n}.json") for n in (1, 2))
INCLUDE = os.path.join(ROOT, "core", "include")
CC, CXX = os.environ.get("CC", "gcc"), os.environ.get("CXX", "g++")
# Clang has no common symbols in C++ (the generated header's DEVUI_CONTRACT_MEMORY): its second copy leaves this way
GC = ["-fdata-sections", "-Wl,--gc-sections"] if "clang" in CXX else []
WARN = ["-Wall", "-Wextra", "-Wpedantic", "-Werror"]


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def vectors():
    """{name: {"source": ..., "canon" ..., or "refuse": ...}} of the contracts of the .vec."""
    out, cur = {}, None
    for ln in read(VEC).splitlines():
        if ln.startswith("contract "):
            cur = out.setdefault(ln[9:], {})
        elif ln == "end":
            cur = None
        elif cur is not None and ln.startswith("  "):
            k, _, v = ln[2:].partition(" ")
            cur[k] = v
    return out


VECTORS = vectors()


def source(name="full"):
    return json.loads(VECTORS[name]["source"])


def contract(name="full"):
    return dc.normalize(source(name))


class Vectors(unittest.TestCase):
    def test_every_contract(self):
        good = refused = 0
        for name, v in VECTORS.items():
            with self.subTest(name):
                src = dc.parse(v["source"].encode())
                if "refuse" in v:
                    refused += 1
                    with self.assertRaises(dc.ContractError) as e:
                        dc.normalize(src)
                    self.assertEqual(e.exception.code, v["refuse"])
                    self.assertTrue(e.exception.where and e.exception.why)
                else:
                    good += 1
                    c = dc.normalize(src)
                    self.assertEqual(dc.canonical(c), v["canon"])
                    self.assertEqual(dc.digest(c), v["hash"])
                    self.assertEqual(dc.sample_size(c), int(v["sample"]))
        self.assertGreaterEqual(good, 3)  # the file was read
        self.assertGreaterEqual(refused, 24)

    def test_the_order_of_the_file_is_not_in_the_hash_but_the_order_of_the_fields_is(self):
        src = source()
        turned = dict(reversed(list(src.items())))
        self.assertEqual(dc.digest(dc.normalize(turned)), VECTORS["full"]["hash"])
        src["fields"].reverse()
        self.assertNotEqual(dc.digest(dc.normalize(src)), VECTORS["full"]["hash"])


class Refusals(unittest.TestCase):
    """The codes of the spec that the vectors do not have, and the place each message names."""

    def refused(self, code, change, where, base="full"):
        src = source(base)
        change(src)
        with self.assertRaises(dc.ContractError) as e:
            dc.normalize(src)
        self.assertEqual((e.exception.code, e.exception.where), (code, where), str(e.exception))

    def test_codes_and_places(self):
        f = lambda i, **k: (lambda s: s["fields"][i].update(k))  # noqa: E731
        s = lambda **k: (lambda c: c["screen"].update(k))  # noqa: E731
        h = lambda **k: (lambda c: c["history"].update(k))  # noqa: E731
        temp = "fields[0] (temperature)"
        for code, change, where in [
                ("bad_scale", f(0, scale=True), temp + ".scale"),
                ("bad_null", f(0, null=1), temp + ".null"),
                ("bad_urgent", f(0, urgent="yes"), temp + ".urgent"),
                ("bad_tolerance", f(0, tolerance=-1), temp + ".tolerance"),
                ("bad_tolerance", f(0, tolerance=21474836.48), temp + ".tolerance"),
                ("bad_format", lambda c: c.update(format=1.0), "format"),
                ("bad_scale", f(0, scale=100.0), temp + ".scale"),
                ("screen_large", lambda c: c["fields"].append({"name": "blob", "type": "bytes", "max": 3971}), "fields"),
                ("bad_to", f(0, to=["screen", "screen"]), temp + ".to"),
                ("bad_to", f(0, to="screen"), temp + ".to"),
                ("bad_values", f(2, values=["a", "a"]), "fields[2] (heat.state).values"),
                ("bad_values", f(2, values=[]), "fields[2] (heat.state).values"),
                ("bad_max", f(7, max=0), "fields[7] (note).max"),
                ("bad_fields", lambda c: c.update(fields=[]), "fields"),
                ("bad_shape", lambda c: c.update(screen=[]), "screen"),
                ("bad_shape", lambda c: c["fields"].insert(0, "x"), "fields[0]"),
                ("unknown_key", s(evry="2s"), "screen"),
                ("unknown_key", f(0, Scale=1), temp),
                ("screen_mismatch", lambda c: c.pop("screen"), "screen"),
                ("bad_every", s(every="2 s"), "screen.every"),
                ("bad_every", s(every=2), "screen.every"),
                ("bad_whole", s(every="1h", whole="1min"), "screen.whole"),
                ("bad_idle", s(idle="5s"), "screen.idle"),
                ("bad_every", lambda c: c["history"].pop("every"), "history.every"),
                ("bad_keep", h(keep="30min"), "history.keep"),
                ("bad_keep", lambda c: c["history"].pop("keep"), "history.keep"),
                ("bad_live", h(live=1), "history.live"),
                ("bad_guest", h(guest="write"), "history.guest"),
                ("bad_buffer", h(buffer="2MB"), "history.buffer"),
                ("bad_buffer", h(buffer="63B"), "history.buffer"),
                ("bad_buffer", lambda c: c["history"].pop("buffer"), "history.buffer"),
                ("bad_send", h(send={"time": "1min"}), "history.send.time"),  # below every
                ("bad_send", h(send={"samples": 1}), "history.send.samples"),
                ("bad_send", h(send={"bytes": 4001}), "history.send.bytes")]:
            with self.subTest(code=code, where=where):
                self.refused(code, change, where)

    def test_buffer_small_at_the_exact_byte(self):
        # 3 B a sample, one a second: two minutes are 120 samples, 360 B, and four chunks of 16 B
        src = source()
        src["screen"]["every"] = "1s"
        src["history"].update(every="1s", buffer="424B")
        c = dc.normalize(src)
        self.assertEqual(dc.memory_needed(c), 424)
        src["history"]["buffer"] = "423B"
        with self.assertRaises(dc.ContractError) as e:
            dc.normalize(src)
        self.assertEqual(e.exception.code, "buffer_small")
        self.assertIn("424 B", str(e.exception))

    def test_the_tolerance_in_wire_units(self):
        for value, want in ((0.005, 1), (0.0049, 0), (0.014, 1), (0.015, 2), (4, 400)):  # scale 100, half away from zero
            src = source()
            src["fields"][0]["tolerance"] = value
            self.assertEqual(dc.normalize(src)["fields"][0]["tolerance"], want, value)

    def test_what_json_lets_through_and_another_reader_would_read_differently(self):
        for raw in (b'{"format": 1, "format": 1}', b'{"format": NaN}', b"{", b'{"a": "\xff"}', b"[" * 100000,
                    b'{"x": "' + b"a" * dc.MAX_FILE + b'"}'):
            with self.subTest(raw[:30]):
                with self.assertRaises(dc.ContractError) as e:
                    dc.parse(raw)
                self.assertEqual(e.exception.code, "bad_json")


class Versions(unittest.TestCase):
    def both(self, change):
        a, b = source(), source()
        b["version"] = 3
        change(b)
        return dc.check_versions([dc.normalize(b), dc.normalize(a)])

    def test_a_field_may_come_and_go_and_an_enum_may_grow(self):
        def change(b):
            b["fields"].pop(0)
            b["fields"][1]["values"].append("fault")
            b["fields"].append({"name": "humidity", "type": "uint8", "to": ["history"]})
        self.assertEqual([c["version"] for c in self.both(lambda b: change(b))], [2, 3])

    def test_refusals(self):
        for what, change in [
                ("virou int16", lambda b: (b["fields"][5].update(type="int16"))),
                ("a escala era 100", lambda b: b["fields"][0].update(scale=10)),
                ("mesmas posições", lambda b: b["fields"][2].update(values=["off", "on", "waiting"])),
                ("mesmas posições", lambda b: b["fields"][2].update(values=["off", "waiting"])),
                ("é do contrato", lambda b: b.update(name="other")),
                ("dois arquivos", lambda b: b.update(version=2))]:
            with self.subTest(what):
                with self.assertRaises(dc.ContractError) as e:
                    self.both(change)
                self.assertEqual(e.exception.code, "incompatible")
                self.assertIn(what, str(e.exception))

    def test_a_field_that_left_comes_back_with_its_type(self):
        a, b, c = source(), source(), source()
        b["version"], c["version"] = 3, 4
        b["fields"].pop(5)
        c["fields"][5]["type"] = "int16"
        with self.assertRaises(dc.ContractError):
            dc.check_versions([dc.normalize(x) for x in (a, b, c)])


def small(fields, name="demo", **more):
    return dc.normalize({"format": 1, "name": name, "version": 1, "screen": {}, "fields": fields, **more})


class Generated(unittest.TestCase):
    def test_the_files_of_the_repository_are_up_to_date(self):
        cs = dc.check_versions([dc.normalize(dc.parse(read(p).encode())) for p in (V1, V2)])
        self.assertEqual(read(os.path.join(DATA, "thermostat_contract.h")), dc.c_header(cs[-1]))
        self.assertEqual(read(os.path.join(DATA, "thermostat_contract.js")), dc.js_module(cs))

    def test_the_same_bytes_whatever_the_hash_seed(self):
        code = ("import sys,json; sys.path.insert(0, sys.argv[1]); import devui_contract as d; "
                "c = d.normalize(json.load(open(sys.argv[2]))); print(d.c_header(c) + d.js_module([c]))")
        outs = {subprocess.run([sys.executable, "-c", code, os.path.join(ROOT, "tools"), V2], capture_output=True,
                               env={**os.environ, "PYTHONHASHSEED": s}, check=True).stdout for s in ("0", "1", "77")}
        self.assertEqual(len(outs), 1)

    def test_names_that_would_collide_in_c(self):
        enum = {"type": "enum"}
        for fields in ([{"name": "a", "values": ["b_c"], **enum}, {"name": "a_b", "values": ["c"], **enum}],
                       [{"name": "contract", "values": ["h"], **enum}],
                       [{"name": "int", "type": "bool"}, {"name": "int_", "type": "bool"}],
                       [{"name": "int.x", "type": "bool"}, {"name": "int_", "type": "bool"}]):
            with self.subTest(fields):
                with self.assertRaises(dc.ContractError) as e:
                    dc.c_header(small(fields))
                self.assertEqual(e.exception.code, "c_name_clash")

    def test_names_of_the_sdk(self):
        for name in ("devui", "devui_conn", "devui_x"):
            with self.subTest(name):
                c = small([{"name": "a", "type": "bool"}])
                c["name"] = name
                self.assertTrue(dc.digest(c))  # the contract is good: only its header would not be
                with self.assertRaises(dc.ContractError) as e:
                    dc.c_header(c)
                self.assertEqual(e.exception.code, "c_name_clash")
        for name in ("devuix", "my_devui"):
            c["name"] = name
            self.assertIn(f"{name}_contract", dc.c_header(c))

    def test_the_account(self):
        text = "\n".join(dc.account(contract()))
        # (2048 - 64) // 3 samples of 2 min
        self.assertIn("661 samples", text)
        self.assertIn("22 h 2 min", text)
        self.assertIn("up to 20 samples, 1420 B", "\n".join(dc.account(contract("private"))))
        self.assertEqual(dc.time_text(3600000 * 25 + 60000), "1 d 1 h")
        self.assertEqual(dc.time_text(3600000 + 5000), "1 h")  # 5 s are nothing beside it

    def test_the_default_queue_is_the_cores(self):
        text = read(os.path.join(INCLUDE, "devui", "devui_conn.h"))
        self.assertIn(f"#define DEVUI_CONN_TXQ {dc.DEFAULT_TXQ}u", text)
        self.assertIn(f"#define DEVUI_CONN_TXQ_HDR {dc.QUEUE_HEADER}u", text)
        self.assertIn(f"#define DEVUI_CONTRACT_ABI {dc.ABI}\n", read(os.path.join(INCLUDE, "devui", "devui_contract.h")))

    @unittest.skipUnless(shutil.which("node"), "sem o node")
    def test_the_module_in_node(self):
        with tempfile.TemporaryDirectory() as tmp:
            for names in (["full"], ["private"], ["types"]):
                cs = [contract(n) for n in names]
                path = os.path.join(tmp, "m.mjs")
                with open(path, "w", encoding="utf-8") as f:
                    f.write(dc.js_module(cs))
                r = subprocess.run(["node", "--input-type=module", "-e",
                                    "const m = await import(process.argv[1]); console.log(JSON.stringify(m))",
                                    "file:///" + path.replace("\\", "/").lstrip("/")], capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stderr)
                got = json.loads(r.stdout)["default"]
                self.assertEqual(got["name"], cs[0]["name"])
                for c in cs:
                    v = got["versions"][str(c["version"])]
                    self.assertEqual(sorted(v), ["fields", "hash", "history", "historyOnly", "screen"])
                    self.assertEqual((v["hash"], v["screen"], v["history"], v["historyOnly"]),
                                     (dc.digest(c), c["screen"], c["history"], names == ["private"]))
                    self.assertEqual([x[:3] for x in v["fields"]], [[f["name"], f["type"], f["to"]] for f in c["fields"]])
                    self.assertEqual([x[3] for x in v["fields"]],
                                     [f.get("scale", f.get("values", f.get("max"))) for f in c["fields"]])


# A contract with what could go wrong in C: reserved words as fields, group and values, a group apart from its others,
# every type, the highest tolerance of a decimal32
AWKWARD = {"format": 1, "name": "awkward_1", "version": 9, "screen": {}, "fields": [
    {"name": "class.default", "type": "decimal32", "scale": 1000000, "tolerance": 2147.483647, "null": True},
    {"name": "int", "type": "int32"}, {"name": "class.new", "type": "bytes", "max": 5},
    {"name": "uint8_t", "type": "enum", "values": ["int", "for"]}, {"name": "class.x", "type": "text", "max": 1},
    {"name": "level", "type": "float", "tolerance": 0.5, "urgent": True}, {"name": "ip", "type": "ipv4"},
    {"name": "left", "type": "countdown"}, {"name": "up", "type": "countup"}, {"name": "on", "type": "bool"}]}

# What each member of the struct must be, by type: checked in the program with sizeof
C_SIZEOF = {"bool": "sizeof(bool)", "enum": "1", "int8": "1", "uint8": "1", "int16": "2", "uint16": "2", "int32": "4",
            "uint32": "4", "float": "4", "decimal": "4", "decimal32": "sizeof(double)", "ipv4": "4", "countdown": "2",
            "countup": "4"}


@unittest.skipUnless(shutil.which(CC) and shutil.which(CXX), f"sem {CC} e {CXX}: o cabeçalho gerado não foi compilado")
class Compiled(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="devui-contract-")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        # the core's header as it is, with and without DEVUI_HAS_HISTORY, whatever this SDK defines today
        text = read(os.path.join(INCLUDE, "devui", "devui_contract.h"))
        self.core = re.sub(r"^#define DEVUI_HAS_HISTORY\b.*\n", "", text, flags=re.M)
        self.sdk(history=True)

    def write(self, name, text):
        path = os.path.join(self.tmp, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        return path

    def sdk(self, history, abi=dc.ABI):
        text = self.core.replace(f"#define DEVUI_CONTRACT_ABI {dc.ABI}\n",
                                 f"#define DEVUI_CONTRACT_ABI {abi}\n" + "#define DEVUI_HAS_HISTORY 1\n" * history)
        self.assertIn(f"_ABI {abi}\n", text)
        self.write("sdk/devui/devui_contract.h", text)

    def compile(self, src, std, *flags):
        """(object, stderr or None when it compiled) of one file."""
        cxx = src.endswith(".cpp")
        obj = src + "." + std.replace("+", "x") + ".o"
        r = subprocess.run([CXX if cxx else CC, f"-std={std}", *WARN, "-I", os.path.join(self.tmp, "sdk"), "-I", INCLUDE,
                            "-I", self.tmp, *flags, "-c", src, "-o", obj], capture_output=True, text=True)
        return obj, None if r.returncode == 0 else r.stderr

    def build(self, c, stds, *flags, ext=(".c", ".c")):
        """The program of two files that include the header: main.* checks the table, other.* gives its addresses."""
        n, state = c["name"], dc.camel(c["name"]) + "State"
        self.write(f"{n}_contract.h", dc.c_header(c))
        paths = dc.c_paths(c)
        checks = []
        for i, f in enumerate(c["fields"]):
            want = C_SIZEOF.get(f["type"]) or (f"{f['max']} + 1" if f["type"] == "text" else None)
            m = f"s.{paths[f['name']]}"
            if f["type"] == "bytes":
                checks.append(f"    CHECK(sizeof({m}.data) == {f['max']} && sizeof({m}.len) == 2);")
            else:
                checks.append(f"    CHECK(sizeof({m}) == {want});")
            tol = f.get("tolerance", 0)
            tol = struct.unpack("<I", bytes.fromhex(tol))[0] if isinstance(tol, str) else min(tol, 2 ** 32 - 1)
            flags_ = f["to"] | (4 if f.get("urgent") else 0) | (8 if f.get("null") else 0)
            checks += [f"    CHECK((const char *)&s + c->fields[{i}].offset == (const char *)&{m});",
                       f"    CHECK(c->fields[{i}].type == DEVUI_CT_{f['type'].upper()} && c->fields[{i}].flags == {flags_});",
                       f"    CHECK(c->fields[{i}].tolerance == {tol}u && c->fields[{i}].scale == {f.get('scale', 1)}u "
                       f"&& c->fields[{i}].max == {len(f['values']) if 'values' in f else f.get('max', 0)}u);"]
        for _f, names in dc.c_constants(c):
            checks += [f"    CHECK({x} == {i});" for x, i in names]
        h = c["history"]
        buffer = h["buffer"] if h and h["buffer"] > 0 else 0
        checks += [f"    CHECK(strcmp(c->name, \"{n}\") == 0 && c->field_count == {len(c['fields'])} && c->version == {c['version']});",
                   f"    CHECK(c->state_size == sizeof({state}) && c->sample_max == {dc.sample_size(c)});",
                   f"    CHECK(c->work_size >= DEVUI_CONTRACT_WORK({dc.screen_size(c)}u, {dc.sample_size(c)}u, {len(c['fields'])}u));",
                   f"    CHECK(((size_t)c->work & 3u) == 0 && c->history_size == {buffer}u && (c->history != NULL) == {int(buffer > 0)});",
                   f"    CHECK(c->history_only == {int(dc.history_only(c))} && c->history_app == {int(bool(h) and h['buffer'] == -1)});",
                   f"    CHECK(c->sample_variable == {int(any(f['to'] & 2 and f['type'] in ('text', 'bytes') for f in c['fields']))});"]
        r = c["screen"], h, (h or {}).get("send")
        rates = [r[0][k] if r[0] else 0 for k in ("every", "alive", "whole", "idle")] + [h["every"] if h else 0] + \
            [r[2][k] if r[2] else 0 for k in ("time", "samples", "bytes")] + [int(bool(h and h["live"]))]
        members = ["screen_every", "screen_alive", "screen_whole", "screen_idle", "history_every", "send_time", "send_samples",
                   "send_bytes", "history_live"]
        checks += [f"    CHECK(c->rates.{m} == {v}u);" for m, v in zip(members, rates)]
        proto = f"""
#ifdef __cplusplus
extern "C"
#endif
const devui_contract_t *other(const devui_contract_field_t **fields, void **work, void **history);
"""
        self.main = self.write("main" + ext[0], f"""#include "{n}_contract.h"
#include <stdio.h>
#include <string.h>
#include "{n}_contract.h"
{proto}
#define CHECK(x) do {{ if (!(x)) {{ printf("%d: %s\\n", __LINE__, #x); bad = 1; }} }} while (0)
int main(void) {{
    static {state} s;
    const devui_contract_t *c = &{n}_contract;
    const devui_contract_field_t *fields;
    void *work, *history;
    unsigned i;
    int bad = 0;
{chr(10).join(checks)}
    CHECK(other(&fields, &work, &history) == c && fields == c->fields && work == c->work && history == c->history);
#ifdef __cplusplus
    CHECK(devui_contract_of<{state}>::get() == c);
#endif
    for (i = 0; i < 32; i++) printf("%02x", c->hash[i]);
    printf("\\n");
    return bad;
}}
""")
        self.other = self.write("other" + ext[1], f"""#include "{n}_contract.h"
{proto}
const devui_contract_t *other(const devui_contract_field_t **fields, void **work, void **history) {{
    *fields = {n}_contract.fields;
    *work = {n}_contract.work;
    *history = {n}_contract.history;
    return &{n}_contract;
}}
""")
        objs = []
        for src, std in zip((self.main, self.other), stds):
            obj, err = self.compile(src, std, *flags)
            self.assertIsNone(err, err)
            objs.append(obj)
        exe = os.path.join(self.tmp, "prog")
        r = subprocess.run([CXX if ".cpp" in ext else CC, *objs, "-o", exe, *GC[1:]], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        return exe

    def runs(self, c, *a, **k):
        r = subprocess.run([self.build(c, *a, **k)], capture_output=True, text=True)
        self.assertEqual((r.returncode, r.stdout), (0, dc.digest(c) + "\n"))

    CASES = [("full", None), ("private", None), ("types", None), ("awkward", AWKWARD)]

    def test_in_every_language(self):
        for name, src in self.CASES:
            c = dc.normalize(src) if src else contract(name)
            for ext, stds in [((".c", ".c"), ("c99", "c99")), ((".c", ".c"), ("c11", "c17")),
                              ((".cpp", ".cpp"), ("c++11", "c++11")), ((".cpp", ".cpp"), ("c++17", "c++17")),
                              ((".cpp", ".c"), ("c++11", "c99")), ((".c", ".cpp"), ("gnu99", "gnu++17"))]:
                with self.subTest(name, stds=stds):
                    self.runs(c, stds, ext=ext)

    def test_the_memories_exist_once(self):
        # with no --gc-sections (but Clang's, GC above): the 60 KB of a copy per file would show twice in the .bss
        src = source()
        src["history"]["buffer"] = "60KB"
        c = dc.normalize(src)
        for ext, stds in [((".c", ".c"), ("c99", "c99")), ((".cpp", ".cpp"), ("c++11", "c++11"))]:
            exe = self.build(c, stds, *GC[:1], ext=ext)
            out = subprocess.run(["size", exe], capture_output=True, text=True, check=True).stdout
            bss = int(out.splitlines()[1].split()[2])
            self.assertTrue(60 * 1024 <= bss < 70 * 1024, out)
        # the control: a static memory per file is seen here as two
        header = os.path.join(self.tmp, "thermostat_contract.h")
        text = read(header)
        self.write("thermostat_contract.h", text.replace("uint32_t name[((bytes) + 3u) / 4u] __attribute__((common))",
                                                         "static uint32_t name[((bytes) + 3u) / 4u]"))
        objs = [self.compile(s, "c++11")[0] for s in (self.main, self.other)]
        exe = os.path.join(self.tmp, "twice")
        subprocess.run([CXX, *objs, "-o", exe], check=True)
        out = subprocess.run(["size", exe], capture_output=True, text=True, check=True).stdout
        self.assertGreater(int(out.splitlines()[1].split()[2]), 120 * 1024)

    def fails(self, c, text, *flags):
        self.write(f"{c['name']}_contract.h", dc.c_header(c))
        for ext, std in ((".c", "c99"), (".c", "c11"), (".cpp", "c++11")):
            _obj, err = self.compile(self.write("one" + ext, f'#include "{c["name"]}_contract.h"\n'), std, *flags)
            self.assertIsNotNone(err, f"{std}: compiled")
            self.assertIn(text, err)

    def compiles(self, c, *flags):
        self.write(f"{c['name']}_contract.h", dc.c_header(c))
        for ext, std in ((".c", "c99"), (".c", "c11"), (".cpp", "c++11")):
            _obj, err = self.compile(self.write("one" + ext, f'#include "{c["name"]}_contract.h"\n'), std, *flags)
            self.assertIsNone(err, err)

    def test_history_in_an_sdk_without_it(self):
        self.sdk(history=False)
        self.fails(contract(), "has history, and the installed SDK does not")
        self.compiles(contract("types"), "-DDEVUI_CONN_TXQ=5000u")  # the screen alone needs nothing of it

    def test_another_abi(self):
        self.sdk(history=True, abi=dc.ABI + 1)
        self.fails(contract(), "generated for another version of the SDK")

    def test_the_send_queue(self):
        c = dc.normalize(
            {"format": 1, "name": "demo", "version": 1, "history": {"every": "1h", "keep": "1h", "buffer": "4KB"},
             "fields": [{"name": "a", "type": "bytes", "max": 498, "to": ["history"]}]})
        # a variable sample has its size before it in the block (2 B)
        self.assertEqual(dc.queue_needed(c), 500 + 27 + 2 + 10)
        self.compiles(c, "-DDEVUI_CONN_TXQ=539u")
        self.fails(c, "demo", "-DDEVUI_CONN_TXQ=538u")
        fixed = dc.normalize(
            {"format": 1, "name": "demo", "version": 1, "history": {"every": "1h", "keep": "1h", "buffer": "4KB"},
             "fields": [{"name": "a", "type": "int32", "to": ["history"]},
                        {"name": "b", "type": "text", "max": 9, "to": ["screen"]}], "screen": {"every": "1h", "alive": "1h", "whole": "1h"}})
        self.assertIn("(4u + 27u + 10u <=", dc.c_header(fixed))  # a text only of the screen is not in it
        s = small([{"name": "a", "type": "bytes", "max": 498}])
        self.assertEqual(dc.queue_needed(s), 500 + 15 + 10)
        self.compiles(s, "-DDEVUI_CONN_TXQ=525u")
        self.fails(s, "demo", "-DDEVUI_CONN_TXQ=524u")
        # with no DEVUI_CONN_TXQ, the core's default, 4,096, takes the largest contract the rules let through
        big = small([{"name": "a", "type": "bytes", "max": 3998}])
        self.assertEqual(dc.screen_size(big), 4000)
        self.compiles(big)
        self.fails(big, "demo", f"-DDEVUI_CONN_TXQ={dc.queue_needed(big) - 1}u")

    def test_the_table_goes_to_the_flash_of_the_esp8266(self):
        self.write("sdk/pgmspace.h", '#define PROGMEM __attribute__((section(".irom.text")))\n#define PSTR(s) (s)\n')
        c = contract()
        self.write("thermostat_contract.h", dc.c_header(c))
        for ext, std in ((".c", "gnu99"), (".cpp", "gnu++17")):
            obj, err = self.compile(self.write("one" + ext, '#include "thermostat_contract.h"\n'), std,
                                    "-DARDUINO_ARCH_ESP8266")
            self.assertIsNone(err, err)
            out = subprocess.run(["objdump", "-t", obj], capture_output=True, text=True, check=True).stdout
            section = {ln.split()[-1]: ln for ln in out.splitlines() if "thermostat_contract" in ln}
            self.assertIn(".irom.text", section["thermostat_contract_fields"])
            self.assertNotIn(".irom.text", section["thermostat_contract"])
            if not (GC and ext == ".cpp"):
                self.assertIn("*COM*", section["thermostat_contract_history"])


class ContractApi(http.server.BaseHTTPRequestHandler):
    """The fake routes of the product's contracts: a version is kept for good, the rates are checked by the same rules.
    Like the edge, it refuses Python's User-Agent."""
    read = staticmethod(dc.normalize)  # what this cloud takes: the `format` 1

    def answer(self, status, out, headers=()):
        out = json.dumps(out).encode() if isinstance(out, (dict, list)) else out
        self.send_response(status)
        for k, v in headers:
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)

    def handle_any(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        srv = self.server
        srv.requests.append({"method": self.command, "path": self.path, "headers": dict(self.headers.items()),
                             "body": body})
        base = f"/v1/products/{PKEY}"
        if self.headers.get("User-Agent", "").startswith("Python-urllib"):
            return self.answer(403, b"error code: 1010")
        if self.command == "POST" and self.path == base + "/oidc":
            ok = self.headers.get("Authorization") == f"Bearer {JWT}"
            return self.answer(201, {"credential": CRED, "product": PKEY}) if ok else self.answer(401, {})
        if self.headers.get("Authorization") not in (f"Bearer {KEY}", f"Bearer {CRED}"):
            return self.answer(401, {"error": "unauthorized"})
        if srv.reply is not None:
            return self.answer(*srv.reply)
        m = re.fullmatch(re.escape(base) + r"/contracts(?:/([a-z0-9_]+)/(rates|[0-9]+))?", self.path)
        if not m or (self.command == "PUT" and self.headers.get("Content-Type") != "application/json"):
            return self.answer(404, {"error": "not_found"})
        name, what = m.groups()
        if self.command == "PUT" and what == "rates":
            srv.rates.append(json.loads(body))
            return self.answer(200, {"ok": True})
        if self.command == "PUT":
            try:
                c = self.read(dc.parse(body))
            except dc.ContractError as e:
                return self.answer(422, {"error": "invalid_contract", "field": e.where, "code": e.code})
            old = srv.contracts.get((name, what))
            if old and dc.digest(self.read(old)) != dc.digest(c):
                return self.answer(409, {"error": "contract_version_taken"})
            srv.contracts[name, what] = json.loads(body)
            return self.answer(200 if old else 201, {"hash": dc.digest(c)})
        if name is None:
            return self.answer(200, {"contracts": [{"name": n, "version": int(v)} for n, v in sorted(srv.contracts)]})
        c = srv.contracts.get((name, what))
        return self.answer(200, {"name": name, "hash": dc.digest(self.read(c)), "source": c}) if c else self.answer(404, {"error": "not_found"})

    do_PUT = do_GET = do_POST = handle_any

    def log_message(self, *a):
        pass


class CloudBase(CliBase):
    """CliBase, with the fake API of the contracts."""
    api_class = ContractApi

    def setUp(self):
        super().setUp()
        self.srv.shutdown()
        self.srv.server_close()
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), self.api_class)
        self.srv.requests, self.srv.reply, self.srv.contracts, self.srv.rates = [], None, {}, []
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.api = f"http://127.0.0.1:{self.srv.server_address[1]}"


class Cli(CloudBase):
    def write(self, value, name="c.json"):
        path = os.path.join(self.tmp, name)
        with open(path, "w", encoding="utf-8") as f:
            f.write(value if isinstance(value, str) else json.dumps(value))
        return path

    def local(self, *args):
        return self.run_cli("contract", *args, api=False, key=None)

    def cloud(self, *args, **kw):
        return self.run_cli("contract", *args, "--project-key", PKEY, **kw)

    # --- offline ----------------------------------------------------------------------------------------------------

    def test_check(self):
        rc, out, err = self.local("check", V1, V2)
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("thermostat versão 2: válido, hash " + VECTORS["full"]["hash"], out)
        self.assertIn("661 amostras", out)

    def test_check_says_the_file_the_field_the_reason_and_the_code(self):
        src = source()
        src["fields"][0].pop("scale")
        path = self.write(src)
        for command in (["check", path], ["gen", path, "--js", os.path.join(self.tmp, "o.js")]):
            rc, _, err = self.local(*command)
            self.assertEqual(rc, devui.USAGE)
            for x in (path, "fields[0] (temperature).scale", "pede a escala", "(bad_scale)"):
                self.assertIn(x, err)
        self.assertFalse(os.path.exists(os.path.join(self.tmp, "o.js")))

    def test_check_other_bad_inputs(self):
        for args in (["check", os.path.join(self.tmp, "none.json")], ["check", self.write("{")], ["check", V2, V2],
                     ["check"], ["gen", V2]):
            rc, _, err = self.local(*args)
            self.assertEqual(rc, devui.USAGE, args)
            self.assertTrue(err)

    def test_gen_and_its_check(self):
        h, js = os.path.join(self.tmp, "t.h"), os.path.join(self.tmp, "t.js")
        rc, out, err = self.local("gen", V2, V1, "--c", h, "--js", js)  # the order of the files does not matter
        self.assertEqual(rc, devui.OK, err)
        for path, name in ((h, "thermostat_contract.h"), (js, "thermostat_contract.js")):
            with open(path, "rb") as a:
                self.assertEqual(a.read(), read(os.path.join(DATA, name)).encode())
        check = ["gen", V1, V2, "--c", h, "--js", js, "--check"]
        self.assertEqual(self.local(*check)[0], devui.OK)
        with open(h, "rb") as f:
            text = f.read()
        with open(h, "wb") as f:  # git's CRLF is not a change
            f.write(text.replace(b"\n", b"\r\n"))
        self.assertEqual(self.local(*check)[0], devui.OK)
        with open(h, "wb") as f:
            f.write(text.replace(b"2048u", b"2049u"))
        rc, _, err = self.local(*check)
        self.assertEqual(rc, devui.UNEXPECTED)
        self.assertIn(h, err)
        self.assertNotIn(js, err)
        with open(h, "rb") as f:
            self.assertIn(b"2049u", f.read())  # --check wrote nothing
        os.remove(js)
        self.assertIn(js, self.local(*check)[2])

    # --- the cloud ---------------------------------------------------------------------------------------------------

    def test_push(self):
        rc, out, err = self.cloud("push", V2)
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("registrada: hash " + VECTORS["full"]["hash"], out)
        req = self.srv.requests[0]
        self.assertEqual((req["method"], req["path"]), ("PUT", f"/v1/products/{PKEY}/contracts/thermostat/2"))
        with open(V2, "rb") as f:
            self.assertEqual(req["body"], f.read())
        self.assertNotIn(KEY, out + err)
        rc, out, err = self.cloud("push", V2)
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("já estava registrada", out)

    def test_push_the_same_number_with_another_content(self):
        self.assertEqual(self.cloud("push", V2)[0], devui.OK)
        src = source()
        src["fields"][0]["tolerance"] = 0.2
        rc, _, err = self.cloud("push", self.write(src))
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("contract_version_taken", err)
        self.assertIn('suba o "version"', err)

    def test_push_checks_here_first(self):
        src = source()
        src["version"] = 0
        rc, _, err = self.cloud("push", self.write(src))
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("bad_version", err)
        self.assertEqual(self.srv.requests, [])

    def test_a_422_says_the_field_and_the_code(self):
        self.srv.reply = (422, {"error": "invalid_contract", "field": "fields[0]", "code": "incompatible"})
        rc, _, err = self.cloud("push", V2)
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("invalid_contract): fields[0]: incompatible", err)

    def test_another_hash_is_not_a_success(self):
        for body in ({"hash": "0" * 64}, {}):
            self.srv.reply = (201, body)
            rc, out, _ = self.cloud("push", V2)
            self.assertEqual((rc, out), (devui.UNEXPECTED, ""))
        self.srv.reply = (200, {})  # and an answer to get with neither the list nor the source
        for args in ([], ["--name", "thermostat", "--version", "2"]):
            rc, out, _ = self.cloud("get", *args)
            self.assertEqual((rc, out), (devui.UNEXPECTED, ""))

    def test_the_other_answers(self):
        for status, body, code in ((401, {}, devui.KEY_REFUSED), (404, {"error": "not_found"}, devui.UNEXPECTED),
                                   (429, {}, devui.DAILY_LIMIT), (503, {"error": "busy"}, devui.UNAVAILABLE),
                                   (500, {}, devui.UNEXPECTED), (413, {"error": "too_large"}, devui.BUNDLE_REFUSED)):
            self.srv.reply = (status, body, [("Retry-After", "5")])
            for args in (["push", V2], ["get"], ["set", "--name", "thermostat", "--defaults"]):
                rc, out, err = self.cloud(*args)
                self.assertEqual((rc, out), (code, ""), (status, args, err))

    def test_no_key_and_the_oidc(self):
        self.assertEqual(self.cloud("push", V2, key=None)[0], devui.NO_KEY)
        self.assertEqual(self.srv.requests, [])
        rc, out, err = self.cloud("push", V2, key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.OK, err)
        rc, out, err = self.cloud("get", key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.OK, err)
        json.loads(out)  # the notice of the exchange is not in the JSON
        self.assertNotIn(CRED, out + err)

    def test_get(self):
        self.cloud("push", V2)
        rc, out, err = self.cloud("get")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(out), [{"name": "thermostat", "version": 2}])
        rc, out, err = self.cloud("get", "--name", "thermostat", "--version", "2")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(out), source())  # the file itself, ready for gen
        self.assertIn(VECTORS["full"]["hash"], err)
        self.assertEqual(self.srv.requests[-1]["path"], f"/v1/products/{PKEY}/contracts/thermostat/2")
        self.assertEqual(self.cloud("get", "--name", "thermostat", "--version", "3")[0], devui.UNEXPECTED)
        for half in (["--name", "thermostat"], ["--version", "2"], ["--name", "../x", "--version", "2"]):
            self.assertEqual(self.cloud("get", *half)[0], devui.USAGE)

    def test_set(self):
        rc, out, err = self.cloud("set", "--name", "thermostat", "--screen", "every=5s", "--screen", "idle=off",
                                  "--history", "send.time=5min", "--history", "send.samples=20", "--history", "live=false")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual((self.srv.requests[-1]["method"], self.srv.requests[-1]["path"]),
                         ("PUT", f"/v1/products/{PKEY}/contracts/thermostat/rates"))
        self.assertEqual(self.srv.rates[-1], {"device": None, "screen": {"every": "5s", "idle": "off"},
                                              "history": {"send": {"time": "5min", "samples": 20}, "live": False}})
        rc, _, err = self.cloud("set", "--name", "thermostat", "--device", "abc123", "--history", "send=now")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.rates[-1], {"device": "abc123", "screen": {}, "history": {"send": "now"}})
        self.assertEqual(self.cloud("set", "--name", "thermostat", "--defaults")[0], devui.OK)
        self.assertEqual(self.srv.rates[-1], {"device": None, "screen": {}, "history": {}})

    def test_set_refused_here(self):
        for args in ([], ["--defaults", "--screen", "every=5s"], ["--screen", "every"], ["--screen", "buffer=2KB"],
                     ["--history", "buffer=2KB"], ["--screen", "every=5s", "--screen", "every=6s"], ["--history", "live=1"],
                     ["--history", "send=now", "--history", "send.time=1min"], ["--history", "send.time=1min", "--history", "send=now"],
                     ["--history", "send.samples=x"], ["--history", "send=5min"], ["--history", "guest=write"],
                     ["--screen", "every=100ms"], ["--history", "keep=1min"], ["--screen", "idle=1s"]):
            rc, _, err = self.cloud("set", "--name", "thermostat", *args)
            self.assertEqual(rc, devui.USAGE, (args, err))
        self.assertEqual(self.srv.requests, [])

    def test_set_refused_by_the_cloud(self):
        self.srv.reply = (422, {"error": "invalid_rates", "field": "history.buffer", "code": "buffer_small"})
        rc, _, err = self.cloud("set", "--name", "thermostat", "--history", "every=1s")
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("history.buffer: buffer_small", err)


if __name__ == "__main__":
    unittest.main()

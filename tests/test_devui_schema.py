#!/usr/bin/env python3
"""Tests of the schema, the `format` 2 of `devui contract` (thingface-hub docs/protocol/contrato-2.md; tools/devui_contract.py):

  - every record of tests/vectors/esquema-2.vec: each `schema` gives its canonical form, hash and sizes, or its refusal
    code, and each `compat` its answer. The messages (`reader`, `request`, `emit`, `reply`) are of the board and of the page:
    this CLI writes none, so of each valid one only the mark and the size are checked, against the hash and the sizes that
    `check` prints. An unknown record or key fails;
  - the refusals the vectors do not have, with the field and the reason, and each size at its exact byte;
  - `check` with both formats, and the name `schema` of the command;
  - the module and the types of the page: as text; read by the codec of thingface-js (src/schema.ts) with the messages of the
    vectors; and by its TypeScript, with a page that uses them. These two need node and the thingface-js beside the SDK;
  - `gen`, `push` and `next` with the copies of the published versions, against the fake API of test_devui_contract.py."""

import copy
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import devui  # noqa: E402
import devui_contract as dc  # noqa: E402
from test_devui_cli import PKEY, CliBase  # noqa: E402
from test_devui_contract import CloudBase, ContractApi  # noqa: E402

VEC = os.path.join(HERE, "vectors", "esquema-2.vec")
LIB = os.path.join(os.path.dirname(ROOT), "thingface-js")  # beside the SDK, only to read
TSC = os.path.join(LIB, "node_modules", "typescript", "bin", "tsc")
KEYS = {"schema": {"source", "canon", "hash", "sizes", "refuse"}, "compat": {"old", "new", "expect"},
        "reader": {"schema", "read", "expect"}, "request": {"schema", "write", "who", "bytes", "reply", "handler"},
        "emit": {"schema", "write", "bytes"}, "reply": {"schema", "action", "values", "bytes"}}


def records(text):
    """[(type, name, [(key, value)])] of a .vec; ValueError for whatever it does not know."""
    out, cur = [], None
    for n, ln in enumerate(text.splitlines(), 1):
        kind, _, rest = ln.strip().partition(" ")
        if cur is None:
            if not ln or ln.startswith("#"):
                continue
            if ln.startswith(" ") or kind not in KEYS or not rest:
                raise ValueError(f"line {n}: unknown record {ln[:60]!r}")
            cur = (kind, rest, [])
        elif ln == "end":
            out.append(cur)
            cur = None
        elif not ln.startswith("  ") or kind not in KEYS[cur[0]]:
            raise ValueError(f"line {n}: unknown key in {cur[0]} {cur[1]}: {ln[:60]!r}")
        else:
            cur[2].append((kind, rest))
    if cur is not None:
        raise ValueError(f"{cur[0]} {cur[1]} has no end")
    return out


with open(VEC, encoding="utf-8") as _f:
    RECORDS = records(_f.read())
SOURCES = {name: json.loads(dict(items)["source"]) for kind, name, items in RECORDS if kind == "schema"}


def source(name="casa"):
    return copy.deepcopy(SOURCES[name])


class Vectors(unittest.TestCase):
    def schema(self, v):
        src = dc.parse(v["source"].encode())
        if "refuse" in v:
            with self.assertRaises(dc.ContractError) as e:
                dc.normalize_schema(src)
            self.assertEqual(e.exception.code, v["refuse"])
            self.assertTrue(e.exception.where and e.exception.why)
            return "refused"
        c = dc.normalize_schema(src)
        self.assertEqual(dc.canonical(c), v["canon"])
        self.assertEqual(dc.digest(c), v["hash"])
        sizes = f"state={dc.screen_size(c)} sample={dc.sample_size(c)} buffer={c['history']['buffer'] if c['history'] else 0}"
        self.assertEqual(sizes, v["sizes"])
        self.assertEqual(dc.normalize_any(src), c)
        return "accepted"

    def compat(self, v):
        got = "ok"
        try:
            dc.check_versions([json.loads(v["new"]), json.loads(v["old"])])
        except dc.ContractError as e:
            got = e.code
        self.assertEqual(got, v["expect"])
        return "compat " + got

    def message(self, kind, items):
        """The mark of a valid message is the hash of its schema, and its bytes fit the size this CLI gives for it."""
        v = dict(items)
        c = dc.normalize_schema(source(v["schema"]))
        b = bytes.fromhex(items[1][1] if kind == "reader" else v["bytes"])
        at = 1  # where the mark is
        if kind == "reader":  # its first message, always a whole state
            self.assertEqual((items[1][0], b[0]), ("read", 0xD5))
            at, most = 5, dc.SCREEN_HEADER + dc.screen_size(c)
        elif kind == "reply":
            at, most = None, dc.reply_size(next(a for a in c["actions"] if a["name"] == v["action"]))
        elif "reply" in v:
            return "message refused"
        elif b[0] == 0xE0:
            most = dc.set_size(c["fields"])
        else:
            self.assertEqual(b[0], 0xE3 if kind == "emit" else 0xE1)
            a = c["actions"][b[5]]
            self.assertEqual(a["name"], json.loads(v["write"])["action"])
            most = dc.ACTION_HEADER + dc.values_size(a["params"]) if kind == "emit" else dc.action_size(a)
        if at is not None:
            self.assertEqual(b[at:at + 4].hex(), dc.digest(c)[:8])
        self.assertLessEqual(len(b), most)
        return "message at its largest" if len(b) == most else "message"

    def test_every_record(self):
        count = {}
        for kind, name, items in RECORDS:
            with self.subTest(kind=kind, name=name):
                what = self.schema(dict(items)) if kind == "schema" else self.compat(dict(items)) if kind == "compat" \
                    else self.message(kind, items)
                count[what] = count.get(what, 0) + 1
        self.assertEqual(sum(count.values()), len(RECORDS))
        for what, least in (("accepted", 7), ("refused", 29), ("compat ok", 2), ("compat incompatible", 3),
                            ("message", 14), ("message at its largest", 7), ("message refused", 24)):
            self.assertGreaterEqual(count.get(what, 0), least, what)  # the file was read

    def test_what_the_reader_of_the_file_does_not_know_is_an_error(self):
        for text in ("novo x\nend\n", "schema x\n  outra 1\nend\n", "schema x\n  hash 1\n", "  hash 1\n", "schema\nend\n"):
            with self.subTest(text), self.assertRaises(ValueError):
                records(text)


class Refusals(unittest.TestCase):
    def refused(self, code, where, src, text=""):
        with self.assertRaises(dc.ContractError) as e:
            dc.normalize_schema(src)
        self.assertEqual((e.exception.code, e.exception.where), (code, where), str(e.exception))
        self.assertIn(text, e.exception.why)

    def test_codes_and_places(self):
        f = lambda i, **k: (lambda s: s["fields"][i].update(k))  # noqa: E731
        a = lambda **k: (lambda s: s["actions"][0].update(k))  # noqa: E731
        p = lambda **k: (lambda s: s["actions"][0]["params"][0].update(k))  # noqa: E731
        item = lambda **k: (lambda s: s["fields"][0]["fields"][0].update(k))  # noqa: E731
        temp, lamp, gate = "fields[0] (temperatura)", "fields[1] (lampada.intensidade)", "fields[2] (portao.aberto)"
        action = "actions[0] (portao.abrir)"
        param, lamps = action + ".params[0] (tempo)", "fields[0] (lampadas)"
        for base, code, where, change in [
                ("casa", "bad_shape", "fields[0]", lambda s: s["fields"].insert(0, "x")),
                ("casa", "bad_shape", "actions[1]", lambda s: s["actions"].append(1)),
                ("casa", "bad_shape", "screen", lambda s: s.update(screen=None)),
                ("casa", "bad_shape", "history", lambda s: s.update(history=[])),
                ("casa", "bad_format", "format", lambda s: s.update(format=2.0)),
                ("casa", "bad_name", "name", lambda s: s.update(name="a.b")),
                ("casa", "bad_version", "version", lambda s: s.update(version=0)),
                ("casa", "bad_fields", "fields", lambda s: s.update(fields=[])),
                ("casa", "bad_actions", "actions", lambda s: s.update(actions=[{"name": "a"}] * 65)),
                ("casa", "bad_type", temp + ".type", f(0, type="number")),
                ("casa", "bad_decimals", temp + ".decimals", f(0, decimals=7)),
                ("casa", "bad_decimals", temp + ".decimals", f(0, decimals=1.0)),
                ("casa", "bad_unit", temp + ".unit", f(0, unit="x" * 13)),
                ("casa", "bad_label", temp + ".label", f(0, label="a\nb")),
                ("casa", "option_not_allowed", gate, f(2, unit="s")),
                ("casa", "unknown_key", temp, f(0, foo=1)),
                ("casa", "unknown_key", temp, f(0, optional=True)),  # a field is always there
                ("casa", "unknown_key", param, p(set="owner")),
                ("casa", "unknown_key", action, a(set="owner")),
                ("lampadas", "unknown_key", lamps + ".fields[0] (intensidade)", item(history=True)),
                ("casa", "option_not_allowed", param, p(size=2)),
                ("casa", "option_not_allowed", param, p(type="float", optional=True, null=False)),
                ("casa", "option_not_allowed", action, a(to=["front"])),
                ("casa", "bad_to", action + ".to", a(to=[["board"]])),
                ("casa", "bad_from", action + ".from", a(**{"from": [{"people": 1}]})),
                ("casa", "bad_set", lamp + ".set", f(1, set=["owner"])),
                ("casa", "bad_keep", "history.keep", lambda s: s.update(history={"keep": "1s", "buffer": "1B"})),
                ("casa", "bad_buffer", "history.buffer", lambda s: s.update(history={"buffer": "1B"})),
                ("casa", "bad_min", temp + ".min", f(0, min="1")),
                ("casa", "bad_min", temp + ".min", f(0, min=-3276.8)),  # the null
                ("casa", "bad_max", temp + ".max", f(0, max=10 ** 400)),
                ("casa", "bad_history", temp + ".history", f(0, history=1)),
                ("casa", "history_type", gate + ".history", f(2, type="countup", history="only")),
                ("casa", "bad_set", lamp + ".set", f(1, set="reader")),
                ("casa", "set_type", lamp + ".set", f(1, history="only")),
                ("casa", "bad_from", lamp + ".from", f(1, **{"from": []})),
                ("casa", "option_not_allowed", temp, f(0, **{"from": ["api"]})),
                ("casa", "bad_null", lamp + ".null", f(1, type="float", null=1)),
                ("casa", "bad_urgent", gate + ".urgent", f(2, urgent=1)),
                ("casa", "bad_tolerance", lamp + ".tolerance", f(1, tolerance=0.5)),
                ("casa", "option_not_allowed", temp, f(0, history="only", urgent=True)),
                ("lampadas", "bad_list", lamps + ".size", f(0, size=256)),
                ("lampadas", "bad_list", lamps, lambda s: s["fields"][0].pop("size")),
                ("lampadas", "bad_fields", lamps + ".fields", f(0, fields=[])),
                ("lampadas", "bad_name", lamps + ".fields[0] (a.b).name", item(name="a.b")),
                ("lampadas", "type_not_here", lamps + ".fields[0] (intensidade).type", item(type="countdown")),
                ("lampadas", "bad_optional", lamps + ".fields[0] (intensidade).optional", item(optional=1)),
                ("lampadas", "set_type", lamps + ".set", item(optional=True)),
                ("lampadas", "repeated_name", lamps + ".fields[1]", item(name="cor")),
                ("casa", "bad_to", action + ".to", a(to=[])),
                ("casa", "bad_params", action + ".params", a(params=[])),
                ("casa", "type_not_here", param + ".type", p(type="countdown")),
                ("casa", "bad_returns", action + ".returns", a(returns={})),
                ("casa", "reserved_name", action + ".returns[0] (ok)", a(returns=[{"name": "ok", "type": "bool"}])),
                ("casa", "bad_refuse", action + ".refuse", a(refuse=["A"])),
                ("casa", "reserved_name", action + ".refuse[0]", a(refuse=["later"])),
                ("casa", "bad_role", action + ".role", a(role=["owner"])),
                ("casa", "bad_from", action + ".from", a(**{"from": ["device"]})),
                ("casa", "bad_timeout", action + ".timeout", a(timeout="500ms")),
                ("casa", "bad_once", action + ".once", a(once=1)),
                ("casa", "repeated_name", "refuse[0]", lambda s: s.update(refuse=["portao"])),
                ("casa", "reserved_name", "refuse[0]", lambda s: s.update(refuse=["who"])),
                ("casa", "bad_every", "history.every", lambda s: s.update(history={"every": "0s"})),
                ("casa", "not_multiple", "screen.every, history.every", lambda s: s.update(screen={"every": "7s"})),
                ("gatepulse", "history_mismatch", "history", lambda s: s.update(history={})),
                ("só actions", "screen_mismatch", "screen", lambda s: s.update(screen={}))]:
            with self.subTest(code=code, where=where):
                src = source(base)
                change(src)
                self.refused(code, where, src)

    def test_the_range_in_exact_places(self):
        field = {"name": "a", "type": "decimal", "decimals": 2, "set": "operator"}
        src = {"format": 2, "name": "x", "version": 1, "fields": [field]}
        for value, want in ((0.07, 7), (-0.29, -29), (1.1, 110), (327.67, 32767)):  # none is exact in binary
            field["max"], field["min"] = max(value, 0), min(value, 0)
            c = dc.normalize_schema(src)["fields"][0]
            self.assertEqual(c["max"] if value > 0 else c["min"], want)
        field.update(type="decimal32", min=0, max=1000000.000009)  # 0.0009 of the wire's unit is of the binary
        self.assertEqual(dc.normalize_schema(src)["fields"][0]["max"], 100000000)
        field.update(max=1000000.00002)  # 0.002 is a place too many, whatever the size
        self.refused("bad_max", "fields[0] (a).max", src, "mais casas")
        field.update(type="decimal", min=0, max=0.075)
        self.refused("bad_max", "fields[0] (a).max", src, "mais casas")
        field.update(max=400)
        self.refused("bad_max", "fields[0] (a).max", src, "de -327.67 a 327.67")
        field.update(min=2, max=1)
        self.refused("bad_min", "fields[0] (a).min", src, "o mínimo (2) é maior que o máximo (1)")

    def test_the_zero_of_a_float_has_no_sign(self):
        def low(v):
            return dc.normalize_schema({"format": 2, "name": "x", "version": 1, "fields": [
                {"name": "a", "type": "float", "min": v}]})
        self.assertEqual(low(-0.0)["fields"][0]["min"], "00000000")
        self.assertEqual(dc.digest(low(-0.0)), dc.digest(low(0)))

    def largest(self, code, where, build, most):
        """`build(n)` passes with n = most and is refused with one byte more."""
        dc.normalize_schema(build(most))
        self.refused(code, where, build(most + 1), "4001 B")

    def test_each_size_at_its_last_byte(self):
        def fields(*fs, **more):
            return {"format": 2, "name": "x", "version": 1, "fields": list(fs), **more}

        def action(**k):
            return {"format": 2, "name": "x", "version": 1, "actions": [{"name": "a", **k}]}

        def data(n, **k):
            return {"name": "b", "type": "bytes", "max": n, **k}

        self.largest("screen_large", "fields", lambda n: fields(data(n)), 3998)
        # a list: how many (1), and the byte more of a change; its item is 2 B and the data
        self.largest("screen_large", "fields", lambda n: fields({"name": "l", "type": "list", "max": 1, "fields": [data(n)]}), 3996)
        self.largest("sample_large", "fields", lambda n: fields(data(n, history="only")), 3998)
        # E0, the mark and one byte of bits; in a list, also k, the position and the bits of the item
        self.largest("request_large", "fields", lambda n: fields(data(n, set="operator")), 3992)
        self.largest("request_large", "fields", lambda n: fields(
            {"name": "l", "type": "list", "size": 1, "set": "owner", "fields": [data(n)]}), 3989)
        params = "actions[0] (a).params"
        self.largest("request_large", params, lambda n: action(params=[data(n)]), 3992)
        self.largest("request_large", params, lambda n: action(params=[data(n, optional=True)], to=["front"]), 3991)
        self.largest("request_large", params, lambda n: action(params=[data(n)], once=True), 3980)
        self.largest("reply_large", "actions[0] (a).returns", lambda n: action(returns=[data(n)]), 3996)

    def test_the_default_memory(self):
        def buffer(size, **h):
            return dc.normalize_schema({"format": 2, "name": "x", "version": 1, "history": h, "fields": [
                {"name": "b", "type": "bytes", "max": size - 2, "history": "only"}]})["history"]["buffer"]
        self.assertEqual(buffer(10), 512)
        self.assertEqual(buffer(224), 512)  # two samples and 64 B, exact
        self.assertEqual(buffer(225), 576)
        self.assertEqual(buffer(4000, every="1s", send={"samples": 131}), 262 * 4000 + 64)  # the most is 1 MB
        with self.assertRaises(dc.ContractError) as e:
            buffer(4000, every="1s", send={"samples": 132})
        self.assertEqual((e.exception.code, e.exception.where), ("buffer_small", "history.buffer"))

    def test_a_written_memory_is_checked_with_the_real_sample(self):
        # two packets of 4000 B are 26 samples of 300 B; counted with samples of 1 B they would ask for 8064 B
        def build(buffer):
            return {"format": 2, "name": "x", "version": 1, "history": {"every": "1min", "send": {"bytes": 4000}, "buffer": buffer},
                    "fields": [{"name": "b", "type": "bytes", "max": 298, "history": "only"}]}
        self.assertEqual(dc.normalize_schema(build("7864B"))["history"]["buffer"], 2 * 13 * 300 + 64)
        self.refused("buffer_small", "history.buffer", build("7863B"), "7864 B")

    def test_a_long_text_only_in_a_parameter_and_a_return(self):
        long = {"name": "t", "type": "text", "max": 255}
        src = {"format": 2, "name": "x", "version": 1, "actions": [{"name": "a", "params": [long], "returns": [long]}]}
        c = dc.normalize_schema(src)
        self.assertEqual((dc.action_size(c["actions"][0]), dc.reply_size(c["actions"][0])), (6 + 2 + 255, 2 + 2 + 255))
        src["fields"] = [long]
        self.refused("bad_max", "fields[0] (t).max", src)


class Versions(unittest.TestCase):
    def test_what_is_compared(self):
        for base, what, change in [
                ("lampadas", "campo lampadas, item intensidade: era uint8",
                 lambda s: s["fields"][0]["fields"][0].update(type="uint16")),
                ("lampadas", "campo lampadas: a lista tinha size",
                 lambda s: (s["fields"][0].pop("size"), s["fields"][0].pop("set"), s["fields"][0].update(max=64))),
                ("lampadas", "action ordenar, parâmetro ids, item id: era uint16",
                 lambda s: s["actions"][0]["params"][0]["fields"][0].update(type="int16")),
                ("meetings", "action alarme.salvar, retorno id: era uint16",
                 lambda s: s["actions"][5]["returns"][0].update(type="uint8")),
                ("casa", "campo temperatura: a escala era 10", lambda s: s["fields"][0].update(decimals=2))]:
            with self.subTest(what):
                new = source(base)
                new["version"] += 1
                change(new)
                with self.assertRaises(dc.ContractError) as e:
                    dc.check_versions([dc.normalize_schema(source(base)), dc.normalize_schema(new)])
                self.assertEqual(e.exception.code, "incompatible")
                self.assertIn(what, str(e.exception))


class Cli(CliBase):
    def write(self, value, name="s.json"):
        path = os.path.join(self.tmp, name)
        with open(path, "w", encoding="utf-8") as f:
            json.dump(value, f)
        return path

    def test_check_with_either_name(self):
        path = self.write(source("meetings"))
        for command in ("contract", "schema"):
            rc, out, err = self.run_cli(command, "check", path, api=False, key=None)
            self.assertEqual(rc, devui.OK, err)
            for x in ("meetings versão 2: válido, hash 51310a20ffd9", "até 2086 B de valores no estado completo",
                      "pedido de mudança: 12 dos 26 campos, até 21 B", "pedido de action: até 1011 B (agenda.salvar)",
                      "resposta de action: até 2705 B (eventos.ler)"):
                self.assertIn(x, out)

    def test_check_the_other_sizes(self):
        out = self.run_cli("schema", "check", self.write(source("lampadas")), api=False, key=None)[1]
        self.assertIn("action para o front: até 310 B (avisar)", out)
        out = self.run_cli("schema", "check", self.write(source("casa")), api=False, key=None)[1]
        self.assertIn("amostra: 2 B no pior caso, uma a cada 1 min", out)
        self.assertIn("memória do histórico: 512 B", out)

    def test_check_across_the_two_formats(self):
        old = {"format": 1, "name": "casa", "version": 1, "screen": {}, "fields": [
            {"name": "temperatura", "type": "decimal", "scale": 10}]}
        new = source("casa")
        new["version"] = 2
        paths = [self.write(old, "a.json"), self.write(new, "b.json")]
        self.assertEqual(self.run_cli("schema", "check", *paths, api=False, key=None)[0], devui.OK)
        old["fields"][0]["scale"] = 100
        self.write(old, "a.json")
        rc, _, err = self.run_cli("schema", "check", *paths, api=False, key=None)
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("versão 2, campo temperatura: a escala era 100", err)

    def test_check_refuses(self):
        src = source("casa")
        src["actions"][0]["params"][0]["max"] = 70000
        path = self.write(src)
        rc, out, err = self.run_cli("contract", "check", path, api=False, key=None)
        self.assertEqual((rc, out), (devui.USAGE, ""))
        for x in (path, "actions[0] (portao.abrir).params[0] (tempo).max", "70000 não cabe em uint16", "(bad_max)"):
            self.assertIn(x, err)
        for fmt, code in ((3, "bad_format"), ("2", "bad_format"), (1, "unknown_key")):  # `actions` is not of the format 1
            rc, _, err = self.run_cli("contract", "check", self.write({**source("casa"), "format": fmt}), api=False, key=None)
            self.assertEqual(rc, devui.USAGE)
            self.assertIn(code, err)


# The version of the HeatLatch of before the schema, in the `format` 1, with less fields
HEATLATCH_2 = {"format": 1, "name": "heatlatch", "version": 2, "screen": {"every": "5s", "alive": "10s"},
               "history": {"every": "1min", "keep": "30d", "buffer": "512B", "send": {"time": "5min"}},
               "fields": [{"name": "temperature", "type": "decimal", "scale": 100, "null": True, "to": ["screen", "history"]},
                          {"name": "cool.state", "type": "enum", "values": ["disabled", "off", "waiting", "on"], "urgent": True},
                          {"name": "ip", "type": "ipv4"}, {"name": "reset_reason", "type": "text", "max": 32}]}


def made(*names):
    """[(source, canonical)] for the generator, of the vectors' schemas or of sources."""
    out = [(x, dc.normalize_any(x)) for x in (source(n) if isinstance(n, str) else n for n in names)]
    dc.check_versions([c for _, c in out])
    return out


class Module(unittest.TestCase):
    """casa.js as text: what the page's reader does with it is in PageModule."""

    def test_the_module_of_the_house(self):
        text = dc.schema_module(made("casa"))
        self.assertTrue(text.isascii())
        for x in ("  format: 2,\n  name: \"casa\",", '["temperatura", "decimal", 3, 10, {"unit": "\\u00b0C"}],',
                  '["lampada.intensidade", "uint8", 1, null, {"set": 2}],', "      refuse: [],",
                  '["portao.abrir", 3, [["tempo", "uint16", 0, null, {"max": 120, "min": 1, "unit": "s"}]], {"refuse": ["sem_energia"]}],'):
            self.assertIn(x, text)
        self.assertTrue(text.endswith("  },\n};\n" + dc.PAGE_HOLD))

    @unittest.skipUnless(os.path.exists(os.path.join(LIB, "test", "hold.js")), "sem a thingface-js ao lado")
    def test_the_lock_is_the_one_the_library_tests(self):
        with open(os.path.join(LIB, "test", "hold.js"), encoding="utf-8") as f:
            self.assertEqual(f.read(), dc.PAGE_HOLD)

    def test_only_what_is_not_the_default(self):
        src = {"format": 2, "name": "x", "version": 1, "fields": [
            {"name": "a", "type": "int8", "min": -128, "max": 127, "label": "A"},
            {"name": "b", "type": "decimal", "decimals": 2, "min": 0.07, "set": "owner", "from": ["people"], "null": True},
            {"name": "c", "type": "float", "min": -0.0, "max": 0.1},
            {"name": "d", "type": "text", "max": 9, "set": "operator", "from": ["api", "people"]}],
            "actions": [{"name": "e", "label": "E", "role": "operator", "timeout": "10s", "once": False},
                        {"name": "f", "to": ["front"]},
                        {"name": "g", "role": "reader", "from": ["api"], "timeout": "1min", "once": True,
                         "returns": [{"name": "h", "type": "bytes", "max": 3, "optional": True}]}]}
        c = dc.normalize_schema(src)
        self.assertEqual([dc.page_value(*x, field=True) for x in zip(src["fields"], c["fields"])], [
            ["a", "int8", 1, None, {"label": "A"}], ["b", "decimal", 1, 100, {"set": 1, "from": 1, "null": True, "min": 0.07}],
            ["c", "float", 1, None, {"min": 0.0, "max": 0.1}], ["d", "text", 1, 9, {"set": 2}]])
        self.assertIn('"min": 0.0', dc.compact(dc.page_value(src["fields"][2], c["fields"][2], field=True)))  # with no sign
        self.assertEqual([dc.page_action(*x) for x in zip(src["actions"], c["actions"])], [
            ["e", 1, [], {"label": "E"}], ["f", 2, []],
            ["g", 1, [], {"role": 3, "from": 2, "timeout": 60000, "once": True, "returns": [["h", "bytes", 1, 3]]}]])

    def test_a_version_of_the_format_1_goes_as_in_the_module_of_a_contract(self):
        text, alone = dc.schema_module(made(HEATLATCH_2, "heatlatch")), dc.js_module([dc.normalize(HEATLATCH_2)])
        block = alone[alone.index('    "2": {'):alone.index("  },\n};")]
        self.assertIn(block, text)
        self.assertIn('    "3": {', text)

    def test_the_types_take_the_names_of_every_version(self):
        a = {"format": 2, "name": "x_y", "version": 1, "fields": [
            {"name": "modo", "type": "enum", "values": ["a"]}, {"name": "velho", "type": "bool", "label": "Fim */ x"},
            {"name": "g", "type": "bool"}], "actions": [{"name": "sai"}]}
        b = {"format": 2, "name": "x_y", "version": 2, "fields": [
            {"name": "modo", "type": "enum", "values": ["a", "b"]}, {"name": "g.h", "type": "bool"}]}
        text = dc.schema_types(made(a, b))
        for x in ("export interface XYState {", '  readonly modo: "a" | "b" | null;', "  /** Fim * / x; only up to version 1 */\n",
                  "  readonly velho: boolean | null;", "  readonly g: {", "  readonly sai: () => Promise<void>;"):
            self.assertIn(x, text)
        self.assertNotIn("readonly g: boolean", text)  # the newest has a group with that name
        self.assertNotIn("import", text)

    def test_the_types_keep_what_only_a_version_before_lets_the_page_do(self):
        """The page's thing.js puts together the versions by what each one lets: a name that lost its `set`, its place on the
        screen or its way to the board in the newest still has them in the boards of before."""
        a = {"format": 2, "name": "x", "version": 1, "fields": [{"name": "luz", "type": "bool", "set": "operator"},
                                                                {"name": "rpm", "type": "uint16"}],
             "actions": [{"name": "abrir", "to": ["board", "front"]}]}
        b = {"format": 2, "name": "x", "version": 2, "fields": [{"name": "luz", "type": "bool"},
                                                                {"name": "rpm", "type": "uint16", "history": "only"}],
             "actions": [{"name": "abrir", "to": ["front"], "params": [{"name": "s", "type": "uint8"}]}]}
        text = dc.schema_types(made(a, b))
        gone = "/** only up to version 1 */\n"
        for x in ("  readonly luz: boolean | null;", f"  {gone}  readonly rpm: number | null;", f"    {gone}    luz?: boolean;",
                  'can(name: "abrir" | "luz")', f"  {gone}  readonly abrir: () => Promise<void>;",
                  "    abrir: ((params: { s: number }) => void) | null;", '  values: { "rpm"?: number };'):
            self.assertIn(x, text)

    def test_the_next_number_changes_no_other_byte(self):
        raw = b'{ "format":2,\r\n\t"name" : "version", "version"  :\t1 ,"fields":[{"name":"version","type":"bool","label":"\\"version\\": 1"}]}\r\n'
        self.assertEqual(dc.next_version(raw, 12), raw.replace(b":\t1 ,", b":\t12 ,"))
        self.assertEqual(dc.normalize_schema(dc.parse(dc.next_version(raw, 12)))["version"], 12)
        with self.assertRaises(dc.ContractError):
            dc.next_version(raw.replace(b'"version"  :', b'"\\u0076ersion":'), 2)


class NewCloud(ContractApi):
    """The cloud that takes the two formats."""
    read = staticmethod(dc.normalize_any)


class Published(CloudBase):
    """One file, and the copies of what was published beside it."""
    api_class = NewCloud

    def setUp(self):
        super().setUp()
        self.file = os.path.join(self.tmp, "casa.json")
        self.copy = os.path.join(self.tmp, "esquema", "casa.v1.json")
        self.js, self.ts = os.path.join(self.tmp, "casa.js"), os.path.join(self.tmp, "casa.d.ts")
        self.put(json.dumps(source("casa"), indent=2, ensure_ascii=False).encode())

    def put(self, raw, path=None):
        with open(path or self.file, "wb") as f:
            f.write(raw)

    def get(self, path=None):
        with open(path or self.file, "rb") as f:
            return f.read()

    def change(self, old, new):
        raw = self.get()
        self.assertEqual(raw.count(old), 1)
        self.put(raw.replace(old, new))

    def local(self, *args):
        return self.run_cli("schema", *args, api=False, key=None)

    def gen(self, *more):
        return self.local("gen", self.file, "--js", self.js, "--ts", self.ts, *more)

    def push(self, path=None, command="schema"):
        return self.run_cli(command, "push", path or self.file, "--project-key", PKEY)

    def test_from_the_first_version_to_the_second(self):
        raw = self.get()
        self.assertEqual(self.gen()[0], devui.OK)
        self.change(b'"uint8"', b'"uint16"')  # nothing published: the same number may change at will
        self.assertEqual(self.gen("--check")[0], devui.UNEXPECTED)
        self.put(raw)
        rc, out, err = self.push()
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("casa versão 1 registrada", out)
        self.assertIn(self.copy, out)
        self.assertEqual((self.srv.requests[-1]["path"], self.srv.requests[-1]["body"]), (f"/v1/products/{PKEY}/contracts/casa/1", raw))
        self.assertEqual(self.get(self.copy), raw)
        self.assertEqual(self.gen()[0], devui.OK)

        self.change(b'"max": 120', b'"max": 60')
        before = self.get(self.js)
        for args in (["check", self.file], ["gen", self.file, "--js", self.js], ["gen", self.file, "--js", self.js, "--check"]):
            rc, out, err = self.local(*args)
            self.assertEqual((rc, out), (devui.USAGE, ""), args)
            self.assertIn("a versão 1 já foi publicada: rode devui schema next", err)
        sent = len(self.srv.requests)
        self.assertEqual(self.push()[0], devui.USAGE)
        self.assertEqual(len(self.srv.requests), sent)  # refused here, with nothing sent
        self.assertEqual(self.get(self.js), before)

        rc, out, err = self.local("next", self.file)
        self.assertEqual((rc, err), (devui.OK, ""))
        self.assertEqual(self.get(), raw.replace(b'"version": 1', b'"version": 2').replace(b'"max": 120', b'"max": 60'))
        rc, out, err = self.gen()
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("gerado de casa versão 1, casa versão 2", out)
        self.assertEqual([x in self.get(self.js) for x in (b'"1": {', b'"2": {', b'"max": 120', b'"max": 60')], [True] * 4)
        self.assertIn("com a cópia em esquema/: 1\n", self.local("check", self.file)[1])
        self.assertEqual(self.push()[0], devui.OK)
        self.assertEqual(sorted(os.listdir(os.path.dirname(self.copy))), ["casa.v1.json", "casa.v2.json"])

    def test_the_unit_and_the_label_ask_for_a_new_version_too(self):
        """They are out of the hash, and the cloud refuses them all the same (409)."""
        src = {**source("casa"), "actions": [{"name": "abrir", "label": "Abrir", "params": [{"name": "tempo", "type": "uint16", "unit": "s"}],
                                              "returns": [{"name": "vagas", "type": "uint8", "label": "Vagas"}]}]}
        src["fields"] = [{"name": "alvo", "type": "decimal", "decimals": 1, "unit": "C"},
                         {"name": "luzes", "type": "list", "size": 2, "fields": [{"name": "brilho", "type": "uint8", "min": 0, "label": "Brilho"}]}]
        raw = json.dumps(src, indent=1).encode()
        self.put(raw)
        self.change(b'"C"', b'"F"')  # nothing published: at will
        self.assertEqual(self.gen()[0], devui.OK)
        self.put(raw)
        self.assertEqual(self.push()[0], devui.OK)
        self.assertEqual(self.gen()[0], devui.OK)
        made, sent = self.get(self.js), len(self.srv.requests)
        for old, new, where in ((b'"C"', b'"F"', "fields[0] (alvo).unit"), (b'"Brilho"', b'"Luz"', "fields[1] (luzes).fields[0] (brilho).label"),
                                (b'"Abrir"', b'"Abre"', "actions[0] (abrir).label"), (b'"Vagas"', b'"Livres"', "actions[0] (abrir).returns[0] (vagas).label"),
                                (b'"unit": "s"', b'"label": "s"', "actions[0] (abrir).params[0] (tempo).unit"),
                                (b'"name": "alvo"', b'"name": "alvo", "label": "Alvo"', "fields[0] (alvo).label")):
            self.put(raw)
            self.change(old, new)
            self.assertEqual(dc.digest(dc.normalize_any(dc.parse(self.get()))), dc.digest(dc.normalize_any(src)))
            for args in (["check", self.file], ["gen", self.file, "--js", self.js], ["gen", self.file, "--js", self.js, "--check"]):
                rc, out, err = self.local(*args)
                self.assertEqual((rc, out), (devui.USAGE, ""), args)
                self.assertIn(f"casa.json mudou {where}, mas a versão 1 já foi publicada: rode devui schema next", err)
            self.assertEqual(self.push()[0], devui.USAGE)
        self.assertEqual((self.get(self.js), len(self.srv.requests), self.get(self.copy)), (made, sent, raw))
        self.assertEqual(self.local("next", self.file)[0], devui.OK)
        self.assertEqual(self.push()[0], devui.OK)
        self.assertIn(b'"label": "Alvo"', self.get(self.copy.replace("casa.v1", "casa.v2")))

    def test_the_same_thing_written_in_another_way_is_not_a_change(self):
        self.push()
        self.put(json.dumps({**source("casa"), "screen": {"every": "2s"}}, indent=7).encode())
        self.assertEqual(self.gen()[0], devui.OK)
        rc, out, _ = self.push()
        self.assertEqual(rc, devui.OK)
        self.assertIn("já estava registrada", out)
        self.assertEqual(self.get(self.copy), self.get())

    def test_the_code_in_rust(self):
        rs = os.path.join(self.tmp, "casa.rs")
        rc, out, err = self.local("gen", self.file, "--rust", rs)
        self.assertEqual((rc, err), (devui.OK, ""))
        self.assertIn("casa.rs gerado de casa versão 1\n", out)
        self.assertIn(b"pub trait Actions {", self.get(rs))
        self.assertEqual(self.local("gen", self.file, "--rust", rs, "--check")[0], devui.OK)
        self.change(b'"max": 120', b'"max": 60')
        self.assertEqual(self.local("gen", self.file, "--rust", rs, "--check")[0], devui.UNEXPECTED)
        self.put(json.dumps({**source("casa"), "name": "loop"}).encode())
        rc, _, err = self.local("gen", self.file, "--rust", rs)
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("palavra reservada do Rust", err)
        self.put(json.dumps(HEATLATCH_2).encode())
        rc, _, err = self.local("gen", self.file, "--rust", rs)
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("--rust é só do esquema (formato 2), e heatlatch versão 2 é do formato 1", err)

    def test_the_versions_must_agree_with_what_was_published(self):
        self.push()
        self.change(b'"uint8"', b'"uint16"')
        self.local("next", self.file)
        rc, _, err = self.push()
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("esquema recusado: versão 2, campo lampada.intensidade: era uint8 na versão 1", err)

    def test_next(self):
        rc, out, err = self.local("next", self.file)  # never published here: it goes, and says what may be missing
        self.assertEqual(rc, devui.OK)
        self.assertIn("a versão 1 não tem cópia", err)
        self.assertIn(self.copy, err)
        for number in (7, 3):
            src = source("casa")
            src["version"] = number
            os.makedirs(os.path.dirname(self.copy), exist_ok=True)
            self.put(json.dumps(src).encode(), self.copy.replace("casa.v1", f"casa.v{number}"))
        self.assertIn("agora é a versão 8", self.local("next", self.file)[1])  # above every one published
        raw = self.get(self.copy.replace("casa.v1", "casa.v7"))
        old = os.path.join(self.tmp, "old.json")
        self.put(json.dumps(HEATLATCH_2).encode(), old)
        for path, text in ((self.copy.replace("casa.v1", "casa.v7"), "é a cópia"), (old, "cada versão tem o seu arquivo")):
            rc, _, err = self.local("next", path)
            self.assertEqual(rc, devui.USAGE)
            self.assertIn(text, err)
        self.assertEqual(self.get(self.copy.replace("casa.v1", "casa.v7")), raw)
        self.put(self.get().replace(b'"version": 8', b'"version": 65535'))
        self.assertEqual(self.local("next", self.file)[0], devui.USAGE)

    def test_a_copy_that_is_not_what_its_name_says(self):
        self.push()
        os.rename(self.copy, self.copy.replace("casa.v1", "casa.v2"))
        rc, _, err = self.gen()
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("casa.v2.json traz casa versão 1", err)

    def test_a_copy_pushed_to_another_product_makes_no_other_copy(self):
        self.push()
        self.srv.contracts.clear()
        rc, out, err = self.push(self.copy)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(os.listdir(os.path.dirname(self.copy)), ["casa.v1.json"])

    def test_a_version_of_the_format_1_beside_the_schema(self):
        name = os.path.join(self.tmp, "heatlatch.json")
        self.put(json.dumps(source("heatlatch")).encode(), name)
        os.makedirs(os.path.dirname(self.copy))
        self.put(json.dumps(HEATLATCH_2).encode(), os.path.join(os.path.dirname(self.copy), "heatlatch.v2.json"))
        rc, out, err = self.local("gen", name, "--js", self.js, "--ts", self.ts)
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("heatlatch versão 2, heatlatch versão 3", out)

    def test_the_format_1_has_no_copies_nor_types(self):
        old = os.path.join(self.tmp, "heatlatch.v2.json")
        self.put(json.dumps(HEATLATCH_2).encode(), old)
        rc, out, err = self.push(old)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(out.count("\n"), 1)
        self.assertFalse(os.path.exists(os.path.dirname(self.copy)))
        rc, _, err = self.local("gen", old, "--ts", self.ts)
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("formato 1", err)

    def test_a_cloud_that_does_not_know_the_schema(self):
        for refusal in ({"code": "bad_format", "field": "format"}, {"code": "unknown_key", "field": "actions"}):
            self.srv.reply = (422, {"error": "invalid_contract", **refusal})
            for command in ("schema", "contract"):
                rc, out, err = self.push(command=command)
                self.assertEqual((rc, out), (devui.BUNDLE_REFUSED, ""))
                self.assertIn("a nuvem ainda não registra o esquema", err)
                self.assertIn(refusal["code"], err)
        self.assertFalse(os.path.exists(self.copy))
        self.srv.reply = (422, {"error": "invalid_contract", "code": "incompatible", "field": "fields[0]"})
        self.assertIn("esquema recusado pela nuvem (422, invalid_contract): fields[0]: incompatible", self.push()[2])

    def test_a_number_the_product_has_with_another_content(self):
        raw = self.get()
        self.push()
        shutil.rmtree(os.path.dirname(self.copy))
        self.change(b'"max": 120', b'"max": 60')
        rc, _, err = self.push()
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        for x in ("contract_version_taken", self.copy.replace(os.sep, "/"), "devui schema get --name casa --version 1", "devui schema next"):
            self.assertIn(x, err)
        # and what it says to do works, with the folder made
        rc, out, err = self.run_cli("schema", "get", "--name", "casa", "--version", "1", "--project-key", PKEY, "--out", self.copy)
        self.assertEqual((rc, json.loads(self.get(self.copy))), (devui.OK, json.loads(raw)), err)
        self.assertIn("gravada em", out)
        self.assertEqual(self.local("next", self.file)[0], devui.OK)
        self.assertEqual(self.push()[0], devui.OK)

    def test_a_copy_that_was_edited_is_not_sent_to_next(self):
        self.push()
        self.put(self.get(self.copy).replace(b'"max": 120', b'"max": 60'), self.copy)
        rc, _, err = self.push(self.copy)
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("é a cópia dela, que não se edita", err)
        self.assertIn("--out " + self.copy.replace(os.sep, "/"), err)
        self.assertNotIn("schema next", err)

    def test_get_writes_one_version_and_the_types_have_their_name(self):
        rc, _, err = self.run_cli("schema", "get", "--project-key", PKEY, "--out", self.js)
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("--name e --version", err)
        rc, _, err = self.local("gen", self.file, "--js", self.js, "--ts", os.path.join(self.tmp, "casa.ts"))
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("termina em .d.ts", err)
        self.assertEqual(os.listdir(self.tmp), ["casa.json"])

    def test_the_copy_that_could_not_be_written_is_said(self):
        self.put(b"", os.path.dirname(self.copy))  # a file where the folder would be
        rc, _, err = self.push()
        self.assertEqual(rc, devui.UNEXPECTED)
        self.assertIn("a versão foi publicada, mas não gravei a cópia", err)
        os.remove(os.path.dirname(self.copy))
        self.assertEqual(self.push()[0], devui.OK)
        self.assertTrue(os.path.exists(self.copy))


def page(fs, vals):
    """The values of a record as the page has them: the bytes, hex in the vectors, marked for the script below."""
    out = {}
    for k, v in vals.items():
        f = next(f for f in fs if f["name"] == k)
        if v is not None and f["type"] == "bytes":
            v = {"$hex": v}
        elif isinstance(v, list):
            v = [page(f["fields"], x) for x in v]
        elif isinstance(v, dict):
            v = {p: page(f["fields"], x) for p, x in v.items()}
        out[k] = v
    return out


def grouped(vals):
    """{"a.b": 1} as {"a": {"b": 1}}."""
    out = {}
    for k, v in vals.items():
        group, dot, name = k.partition(".")
        (out.setdefault(group, {}) if dot else out)[name if dot else k] = v
    return out


# argv: the lib's schema.ts, and a JSON with the modules and what each of them is to give
SCRIPT = """
import { readFileSync } from "node:fs";
import assert from "node:assert/strict";
const [, , lib, todo] = process.argv;
const { Reader } = await import(lib);
const hex = (b) => Buffer.from(b).toString("hex"), unhex = (s) => new Uint8Array(Buffer.from(s, "hex"));
const into = (_k, v) => (v && typeof v === "object" && "$hex" in v ? unhex(v.$hex) : v);
const plain = (v) => JSON.parse(JSON.stringify(v, (_k, x) => (x instanceof Uint8Array ? { $hex: hex(x) } : x)));
const { modules, records } = JSON.parse(readFileSync(todo, "utf8"));
const readers = {};
for (const [name, { url, format, versions }] of Object.entries(modules)) {
  const { default: m, ...rest } = await import(url);
  assert.deepEqual([rest, m.format, Object.keys(m)], [{}, 2, ["format", "name", "versions"]], name);
  readers[name] = new Reader(m);
  assert.deepEqual([...readers[name].versions.values()].map((v) => [v.v, v.hash, v.old]), versions, `${name}: a version the page does not take`);
  for (const [v, d] of Object.entries(m.versions)) assert.equal(Array.isArray(d.refuse) && Array.isArray(d.actions), format[v] === 2, name);
}
let n = 0;
for (const { schema, what, args, bytes, want } of records) {
  const r = readers[schema], v = [...r.versions.values()].at(-1), a = JSON.parse(JSON.stringify(args), into);
  if (what === "set") assert.equal(hex(v.set(a[0])), bytes);
  if (what === "action") assert.equal(hex(v.action(a[0], a[1], a[2] ?? undefined)), bytes);
  if (what === "emit") assert.deepEqual(plain(r.emitted(unhex(bytes))), want);
  if (what === "reply") assert.deepEqual(plain(v.reply(unhex(bytes), a[0])), want);
  if (what === "read") {
    assert.equal(r.read(unhex(bytes), 1000), a[0]);
    if (want) assert.deepEqual(plain(r.state(1000)), want);
  }
  n++;
}
console.log(n);
"""

USE = """
import casa from "./casa.js";
import heat from "./heatlatch.js";
import meet from "./meetings.js";
import gate from "./gatepulse.js";
import type { CasaState } from "./casa.js";
declare function connect<T>(schema: { readonly __thing?: T }, opts?: { debug?: boolean }): Promise<T>;

const thing = await connect(casa);
const t: number | null = thing.state.temperatura;
const open: boolean | null = thing.state.portao.aberto;
await thing.set({ lampada: { intensidade: 125 } });
await thing.portao.abrir({ tempo: 5 });
thing.on.portao.abrir = ({ tempo }) => { tempo.toFixed(); };
thing.on.state = (s: CasaState) => { s.lampada.intensidade?.toFixed(); };
thing.on.online = (on) => { const x: boolean = on; };
thing.on.outdated = null;
const off: () => void = thing.history("temperatura", { last: "8h" }, (points, meta) => { points[0]?.values.temperatura?.toFixed(); meta.live; });
if (thing.can("portao.abrir") && thing.can("lampada.intensidade")) thing.tf.whatever();
// @ts-expect-error: no such field
thing.state.umidade;
// @ts-expect-error: the state is the board's
thing.state.temperatura = 1;
// @ts-expect-error: read only in the schema
thing.set({ temperatura: 1 });
// @ts-expect-error: a parameter missing
thing.portao.abrir({});
// @ts-expect-error: a parameter of another type
thing.portao.abrir({ tempo: "5" });
// @ts-expect-error: no such name
thing.can("portao.fechar");
// @ts-expect-error: not in the history
thing.history("portao.aberto", {}, () => {});

const h = await connect(heat);
await h.set({ cool: { on_at: 28.5, off_at: 27 }, heat: { enabled: true } });
h.history(["temperature", "cool.relay"], { last: 60000 }, () => {});
const state: "disabled" | "off" | "waiting" | "on" | null = h.state.cool.state;
// @ts-expect-error: a request takes no empty limit here
h.set({ cool: { on_at: null } });

const m = await connect(meet);
await m.sincronizar();
const { id } = await m.alarme.salvar({ min: 480, dias: 127, on: true, texto: "x", som: "sino", volume: null });
id.toFixed();
for (const e of (await m.eventos.ler({ de: 0 })).itens) e.titulo.trim();
m.state.alarmes?.[0]?.som?.trim();
await m.som.testar();
// @ts-expect-error: not a value of the enum
m.agenda.colorir({ i: 0, cor: "preto" });

const g = await connect(gate);
const done = await g.gate.open();
if (done.repeated) g.state.last.who?.subarray(0, 1);
"""

# a page in JavaScript, where the editor completes and checks by the same types
FRONT = """
import casa from "./casa.js";
/** @type {<T>(schema: { readonly __thing?: T }) => Promise<T>} */
const connect = async () => /** @type {any} */ (null);
const thing = await connect(casa);
thing.portao.abrir({ tempo: 5 });
// @ts-expect-error: not a number
thing.portao.abrir({ tempo: true });
"""


@unittest.skipUnless(shutil.which("node") and os.path.exists(os.path.join(LIB, "src", "schema.ts")), "sem o node, ou sem a thingface-js ao lado")
class PageModule(unittest.TestCase):
    """The generated files with who uses them: the page's codec (thingface-js src/schema.ts) and its TypeScript."""

    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="devui-schema-")
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)

    def write(self, name, text):
        path = os.path.join(self.tmp, name)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        return path

    def node(self, *args):
        r = subprocess.run(["node", *args], capture_output=True, text=True, encoding="utf-8", timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return r.stdout

    def test_the_page_reads_and_writes_the_vectors_by_the_generated_module(self):
        schemas = {name: made(name) for kind, name, items in RECORDS if kind == "schema" and "canon" in dict(items)}
        schemas["heatlatch, format 1 e 2"] = made(HEATLATCH_2, "heatlatch")
        modules = {}
        for i, (name, vs) in enumerate(schemas.items()):
            modules[name] = {"url": pathlib.Path(self.write(f"m{i}.mjs", dc.schema_module(vs))).as_uri(),
                             "format": {str(c["version"]): c["format"] for _, c in vs},
                             "versions": [[c["version"], dc.digest(c)[:8], c["format"] == 1] for _, c in vs]}
        records = []

        def record(schema, what, bytes, args=(), want=None):
            records.append({"schema": schema, "what": what, "args": list(args), "bytes": bytes, "want": want})

        for kind, _, items in RECORDS:
            v = dict(items)
            if kind in ("schema", "compat"):
                continue
            c = schemas[v["schema"]][0][1]
            action = lambda name: next(a for a in c["actions"] if a["name"] == name)  # noqa: B023, E731
            w = json.loads(v.get("write", "{}"))
            if kind == "reader":
                for (word, b), (_, want) in zip(items[1:], items[2:]):
                    if word == "read":
                        what, _, state = want.partition(" ")
                        record(v["schema"], "read", b, [what], grouped(page(c["fields"], json.loads(state))) if state else None)
            elif kind == "request" and "set" in w:
                record(v["schema"], "set", v["bytes"], [page(c["fields"], w["set"])])
            elif kind == "request" and "action" in w:
                once = {"id": {"$hex": w["id"]}, "boot": w["boot"]} if "id" in w else None
                record(v["schema"], "action", v["bytes"], [w["action"], page(action(w["action"])["params"], w.get("params", {})), once])
            elif kind == "emit":
                record(v["schema"], "emit", v["bytes"], want={"name": w["action"], "params": page(action(w["action"])["params"], w["params"])})
            elif kind == "reply":
                values = page(action(v["action"])["returns"], json.loads(v["values"]))
                record(v["schema"], "reply", v["bytes"], [v["action"]], {"ok": True, "values": values, "repeated": False})
        todo = self.write("todo.json", json.dumps({"modules": modules, "records": records}))
        script = self.write("run.mjs", SCRIPT)
        out = self.node(script, pathlib.Path(LIB, "src", "schema.ts").as_uri(), todo)
        self.assertEqual(int(out), len(records))
        self.assertGreaterEqual(len(records), 48)  # 17 states, 26 requests, 2 actions and 3 answers

    @unittest.skipUnless(os.path.exists(TSC), "sem o TypeScript da thingface-js")
    def test_the_types_in_a_page(self):
        for name, vs in (("casa", made("casa")), ("heatlatch", made(HEATLATCH_2, "heatlatch")), ("meetings", made("meetings")),
                         ("gatepulse", made("gatepulse"))):
            self.write(name + ".js", dc.schema_module(vs))
            self.write(name + ".d.ts", dc.schema_types(vs))
        self.write("package.json", '{"type": "module"}')
        self.write("use.ts", USE)
        self.write("front.js", FRONT)
        self.node(TSC, "-p", self.write("tsconfig.json", json.dumps({"compilerOptions": {
            "target": "ES2022", "lib": ["ES2022", "DOM"], "module": "NodeNext", "moduleResolution": "NodeNext", "strict": True,
            "noUncheckedIndexedAccess": True, "exactOptionalPropertyTypes": True, "verbatimModuleSyntax": True, "noEmit": True,
            "allowJs": True, "checkJs": True, "types": []}, "include": ["*.ts", "front.js"]})))


if __name__ == "__main__":
    unittest.main()

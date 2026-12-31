#!/usr/bin/env python3
"""Tests of tools/devui_contract_rust.py by itself: what it refuses, the names, and the command that a build.rs runs. What the
file does is tested in Rust, by the crate of this folder.

    python bindings/rust/thing-tests/test_generator.py"""

import json
import os
import re
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "../../.."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import devui_contract as dc  # noqa: E402
import devui_contract_rust as rust  # noqa: E402

TOOL = os.path.join(ROOT, "tools", "devui_contract_rust.py")
with open(os.path.join(ROOT, "tests", "vectors", "esquema-2.vec"), encoding="utf-8") as f:
    GOOD = [json.loads(m[1]) for m in re.finditer(r"^schema .*\n  source (.*)\n  canon ", f.read(), re.M)]
SCHEMAS = [s for s in GOOD if s["format"] == 2]


def module(source):
    return rust.rust_module(source, dc.normalize_schema(source))


def schema(**more):
    return {"format": 2, "name": "x", "version": 1, **more}


def enum(name, *values):
    return {"name": name, "type": "enum", "values": list(values)}


class Examples(unittest.TestCase):
    def test_the_house_is_one(self):
        # the same schema and page in C and in Rust: a program may be changed for the other with the page as it is
        def read(*path):
            with open(os.path.join(ROOT, *path), encoding="utf-8") as f:
                return f.read()
        for here, there in (("casa.json", "casa.json"), ("web/index.html", "web/index.html"), ("web/front.js", "web/front.js")):
            self.assertEqual(read("examples/casa-rust", here), read("examples/casa/main", there), here)
        self.assertEqual(read("bindings/rust/casa/casa.json"), read("examples/casa/main/casa.json"))


class Generator(unittest.TestCase):
    def test_every_schema_of_the_vectors(self):
        self.assertGreaterEqual(len(SCHEMAS), 6)
        for s in SCHEMAS:
            with self.subTest(s["name"]):
                self.assertEqual(module(s), module(s))

    def test_the_lists(self):
        item = {"name": "a", "type": "enum", "values": ["b", "c"]}
        text = module(schema(fields=[item, {"name": "g.x", "type": "list", "size": 2, "fields": [item]},
                                     {"name": "y", "type": "list", "max": 3, "fields": [{"name": "id", "type": "text", "max": 4, "optional": True}]}],
                             actions=[{"name": "f", "params": [{"name": "y", "type": "list", "max": 9, "fields": [item]}]}]))
        for x in ("pub x: [GXItem; 2],", "pub y: ::devui::thing::List<YItem, 3>,", "pub y: &'a [FYItem],", "pub type GXA = A;", "pub type FYA = A;",
                  "impl ::devui::thing::ById for YItem {\n    type Id<'a> = &'a str;", "codec: ::core::option::Option::Some(devui_schema_lists),"):
            self.assertIn(x, text)
        self.assertEqual(text.count("::ById for"), 1)
        self.assertNotIn("devui_schema_lists", module(schema(fields=[item])))  # the code of the lists is only of who has one

    def test_two_names_that_would_be_one(self):
        boolean = {"type": "bool"}
        two = [{"name": "type", **boolean}, {"name": "type_", **boolean}]
        for s in (schema(fields=[{"name": "type", **boolean}, {"name": "type_", **boolean}]),
                  schema(fields=[enum("a.b", "c"), enum("a_b", "d")]),  # AB
                  schema(fields=[enum("a", "b_1", "b1")]),  # B1
                  schema(actions=[{"name": "a.b_c"}, {"name": "a_b.c"}]),  # a_b_c
                  schema(fields=[enum("a_b", "c")], actions=[{"name": "a.b"}]),
                  schema(actions=[{"name": "a", "params": [enum("m", "b")], "returns": [enum("m", "c")]}]),
                  schema(fields=[{"name": "a", "type": "list", "max": 2, "fields": [{"name": "b", **boolean}]}], actions=[{"name": "a_item"}]),
                  # type_, in each place that has members
                  schema(fields=[{"name": "a", "type": "list", "max": 2, "fields": two}]),
                  schema(actions=[{"name": "a", "params": two}]),
                  schema(actions=[{"name": "a", "returns": two}]),
                  schema(actions=[{"name": "a", "refuse": ["type", "type_"]}]),
                  schema(fields=[{"name": "a", **boolean, "set": "operator"}], refuse=["type", "type_"]),
                  schema(actions=[{"name": "type", "to": ["front"]}, {"name": "type_", "to": ["front"]}]),
                  schema(actions=[{"name": "type.a"}, {"name": "type_"}]),
                  schema(actions=[{"name": "type.a"}, {"name": "type_.b"}])):
            with self.subTest(s), self.assertRaises(dc.ContractError) as e:
                module(s)
            self.assertEqual(e.exception.code, "c_name_clash")

    def test_the_names_of_the_file_itself_give_way(self):
        text = module(schema(fields=[enum("lampada.fields", "a")], actions=[{"name": "thing"}]))
        self.assertIn("pub enum LampadaFields {", text)
        self.assertIn("pub struct LampadaFields_ {", text)
        self.assertIn("pub struct Thing_<'a> {", text)

    def test_what_only_rust_refuses(self):
        for name in ("loop", "match"):
            with self.subTest(name), self.assertRaises(dc.ContractError) as e:
                module({**schema(actions=[{"name": "a"}]), "name": name})
            self.assertEqual(e.exception.code, "bad_name")
        text = module(schema(fields=[{"name": "a", "type": "bool", "label": "um \u202e dois"}]))  # rustc refuses it in a comment
        self.assertIn("/// um  dois", text)

    def run_tool(self, *args):
        r = subprocess.run([sys.executable, "-B", TOOL, *args], capture_output=True)
        return r.returncode, r.stderr.decode("utf-8")

    def test_the_command(self):
        casa = next(s for s in SCHEMAS if s["name"] == "casa")
        with tempfile.TemporaryDirectory() as d:
            path, out = os.path.join(d, "a casa.json"), os.path.join(d, "casa.rs")

            def write(where, s):
                os.makedirs(os.path.dirname(where), exist_ok=True)
                with open(where, "w", encoding="utf-8") as f:
                    json.dump(s, f)

            write(path, casa)
            self.assertEqual(self.run_tool(path, d), (0, ""))  # a folder: by the schema's name
            with open(out, encoding="utf-8") as f:
                self.assertEqual(f.read(), module(casa))
            os.remove(out)
            write(os.path.join(d, "esquema", "casa.v1.json"), casa)
            self.assertEqual(self.run_tool(path, out)[0], 0)
            os.remove(out)
            changed = {**casa, "fields": casa["fields"][:2]}
            write(path, changed)
            code, err = self.run_tool(path, out)
            self.assertEqual(code, 2)
            self.assertIn("a versão 1 já foi publicada", err)
            write(path, {**casa, "version": 2, "fields": [{"name": "Casa", "type": "bool"}]})
            code, err = self.run_tool(path, out)
            self.assertEqual(code, 2)
            self.assertIn("bad_name", err)
            code, err = self.run_tool(os.path.join(ROOT, "tests", "contract", "thermostat.v1.json"), out)
            self.assertEqual(code, 2)
            self.assertIn("formato 1", err)
            self.assertEqual(self.run_tool()[0], 2)
            self.assertFalse(os.path.exists(out))


if __name__ == "__main__":
    unittest.main()

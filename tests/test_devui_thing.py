#!/usr/bin/env python3
"""Tests of the board's code of a schema: what `devui schema gen --c` writes (casa.h, tools/devui_contract.py) and the C++ layer
under it (core/include/devui/devui_thing.hpp). What it calls is a false engine (tests/thing/fake.c), over the core's real codec,
and then the real one, with a connection of the core: in one thread (real.c), and in the ESP8266's port (real8266.cpp).

  - the headers the tests keep, byte for byte (tests/thing/casa.h, the example's, and the ones of tests/contract, which the
    engine's tests include), and what the generator refuses;
  - every schema compiled in C and in C++ with every warning an error, by whichever compilers there are: GCC and Clang (or
    CC and CXX), MSVC, and the ones of the boards, looked for in the folders of DEVUI_TOOLCHAINS (separated as in a PATH),
    ~/.platformio and ~/.espressif. tests/thing/rascunho.cpp is the program of the proposal, as its author wrote it;
  - the generated tables equal to the ones test_schema.c lays out by itself from the `canon`;
  - tests/thing/tipos.*: every type, every form of a function and every answer, running; and listas.*, the same of the lists;
  - tests/thing/alarmes.cpp: the alarms of the Meetings, as who writes its program would, in the boards that take them;
  - the messages of the compile errors, seen;
  - in the ESP8266, no code before setup(), and the RAM and the flash the header announces."""

import glob
import json
import os
import re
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
from test_devui_cli import CliBase  # noqa: E402
from test_devui_schema import RECORDS  # noqa: E402

THING = os.path.join(HERE, "thing")
CORE = os.path.join(ROOT, "core")
CODEC = [os.path.join(CORE, "src", f"devui_{n}.c") for n in ("schema", "contract", "proto")]
TOOLS = [os.path.join(x, "bin") for x in os.environ.get("DEVUI_TOOLCHAINS", "").split(os.pathsep) if x] + \
    [os.path.join(os.path.expanduser("~"), *x.split("/")) for x in (".platformio/packages/toolchain-*/bin", ".espressif/tools/*/*/*/bin")]
WARN = ["-Wall", "-Wextra", "-Werror", "-Wno-psabi"]


def read(*path):
    with open(os.path.join(*path), encoding="utf-8") as f:
        return f.read()


SCHEMAS = {name: json.loads(dict(items)["source"]) for kind, name, items in RECORDS if kind == "schema" and "canon" in dict(items)}
CASA, TIPOS, LISTAS = (json.loads(read(THING, n + ".json")) for n in ("casa", "tipos", "listas"))


def header(source):
    return dc.schema_header(source, dc.normalize_schema(source))


def schema(name="x", **more):
    return {"format": 2, "name": name, "version": 1, **more}


def said(r):
    """The output of a compiler: MSVC writes in the code page of the machine."""
    b = r.stdout + r.stderr
    try:
        return b.decode("utf-8")
    except UnicodeDecodeError:
        return b.decode("oem" if sys.platform == "win32" else "latin-1", "replace")


class Gnu:
    """GCC or Clang; `prefix` is of a cross compiler, whose programs do not run here."""

    def __init__(self, name, cc, cxx, runs=True, flags=(), std="gnu++17"):
        self.name, self.cc, self.cxx, self.runs, self.flags, self.std = name, cc, cxx, runs, list(flags), std
        self.clang = "clang" in os.path.basename(cc)

    def compile(self, source, out, include, define=(), cxx=None, std=None):
        """(ok, what the compiler said) of one file to an object."""
        cxx = source.endswith(".cpp") if cxx is None else cxx
        cmd = [self.cxx if cxx else self.cc, "-std=" + (std or (self.std if cxx else "gnu11")), *WARN, "-Os", "-ffunction-sections", "-fdata-sections",
               *(["-Wpedantic"] if not cxx else ["-Wno-gnu-designator"] if self.clang else ["-fno-rtti", "-fno-exceptions"] if not self.runs else []),
               *self.flags,
               *(f"-I{i}" for i in include), *(f"-D{d}" for d in define), *(["-x", "c++"] if cxx else []), "-c", source, "-o", out]
        r = subprocess.run(cmd, capture_output=True)
        return r.returncode == 0, said(r)

    def link(self, objects, out):
        r = subprocess.run([self.cxx, *objects, "-o", out, "-lm"], capture_output=True)
        return r.returncode == 0, said(r)


class Msvc:
    name, runs, clang = "msvc", True, False

    def __init__(self, env):
        self.env, self.cl = env, shutil.which("cl", path=env.get("PATH", env.get("Path")))

    def compile(self, source, out, include, define=(), cxx=None, std=None):
        cxx = source.endswith(".cpp") if cxx is None else cxx
        cmd = [self.cl, "/nologo", "/utf-8", "/std:" + ("c++17" if cxx else "c11"), "/W3", "/WX", "/EHsc", "/D_CRT_SECURE_NO_WARNINGS",
               *(f"/I{i}" for i in include), *(f"/D{d}" for d in define), "/TP" if cxx else "/TC", "/c", source, "/Fo" + out]
        r = subprocess.run(cmd, capture_output=True, env=self.env)
        return r.returncode == 0, said(r)

    def link(self, objects, out):
        r = subprocess.run([self.cl, "/nologo", *objects, "/Fe" + out], capture_output=True, env=self.env)
        return r.returncode == 0, said(r)


def find_msvc():
    where = os.path.join(os.environ.get("ProgramFiles(x86)", ""), "Microsoft Visual Studio", "Installer", "vswhere.exe")
    if sys.platform != "win32" or not os.path.isfile(where):
        return []
    path = subprocess.run([where, "-latest", "-products", "*", "-property", "installationPath"], capture_output=True, text=True).stdout.strip()
    vars_ = os.path.join(path, "VC", "Auxiliary", "Build", "vcvars64.bat")
    if not os.path.isfile(vars_):
        return []
    r = subprocess.run(f'"{vars_}" >nul && set', shell=True, capture_output=True, text=True, errors="replace")
    found = Msvc(dict(x.split("=", 1) for x in r.stdout.splitlines() if "=" in x))
    return [found] if found.cl else []


def find_all():
    pairs = [(os.environ["CC"], os.environ.get("CXX", "g++"))] if "CC" in os.environ else [("gcc", "g++"), ("clang", "clang++")]
    out = [Gnu(os.path.basename(cc), cc, cxx) for cc, cxx in pairs if shutil.which(cc) and shutil.which(cxx)] + find_msvc()
    small = ["-DARDUINO_ARCH_ESP8266", "-mtext-section-literals", "-mlongcalls"]
    for name, program, flags, std in (("esp8266", "xtensa-lx106-elf-g++", small, "gnu++17"), ("esp32s3", "xtensa-esp32s3-elf-g++", ["-mlongcalls"], "gnu++2b"),
                                      ("esp32c6", "riscv32-esp-elf-g++", ["-march=rv32imac_zicsr_zifencei"], "gnu++2b")):
        for cxx in (x for p in TOOLS for x in sorted(glob.glob(os.path.join(p, program + "*")), reverse=True)):
            if int(subprocess.run([cxx, "-dumpversion"], capture_output=True, text=True).stdout.split(".")[0] or 0) >= 10:
                out.append(Gnu(name, cxx.replace("g++", "gcc"), cxx, False, flags, std))
                break
    return out


COMPILERS = find_all()
HOST = [c for c in COMPILERS if c.runs]
SMALL = next((c for c in COMPILERS if c.name == "esp8266"), None)


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="devui-gerador-")
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.include = [self.tmp, os.path.join(CORE, "include"), THING, HERE]

    def write(self, name, text):
        path = os.path.join(self.tmp, name)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        return path

    def object(self, c, source, include=(), **k):
        out = os.path.join(self.tmp, f"{os.path.basename(source)}-{c.name}-{len(os.listdir(self.tmp))}.o")
        ok, text = c.compile(source, out, [*include, *self.include, *([os.path.join(THING, "arduino")] if c is SMALL else [])], **k)
        self.assertTrue(ok, f"{c.name}: {source}\n{text}")
        return out

    def core(self, c, **k):
        """The whole core, but for the firmware update, which is of a component of its own."""
        return [self.object(c, x, **k) for x in sorted(glob.glob(os.path.join(CORE, "src", "*.c")))
                if os.path.basename(x) not in ("devui_fw.c", "devui_ota_engine.c")] + [self.object(c, os.path.join(HERE, "sha256.c"), **k)]

    def run_program(self, c, objects):
        out = os.path.join(self.tmp, f"program-{c.name}-{len(os.listdir(self.tmp))}.exe")
        ok, text = c.link(objects, out)
        self.assertTrue(ok, f"{c.name}\n{text}")
        r = subprocess.run([out], capture_output=True)
        self.assertEqual(r.returncode, 0, f"{c.name}\n" + r.stderr.decode("utf-8", "replace"))
        return r.stdout.decode("utf-8", "replace").replace("\r", "")


class Text(CliBase):
    def test_the_example(self):
        """tests/thing/casa.h; when it changes on purpose: devui schema gen tests/thing/casa.json --c tests/thing/casa.h"""
        self.assertEqual(CASA, SCHEMAS["casa"])
        self.assertEqual(header(CASA), read(THING, "casa.h"))

    def test_the_headers_of_the_engine_s_tests(self):
        """devui schema gen tests/contract/casa_thing.json --c tests/contract/casa_thing.h, and the same of the others"""
        self.assertEqual(json.loads(read(HERE, "contract", "lampadas_thing.json")), SCHEMAS["lampadas"])
        for name in ("casa_thing", "botao_thing", "letreiro_thing", "lampadas_thing"):
            self.assertEqual(header(json.loads(read(HERE, "contract", name + ".json"))), read(HERE, "contract", name + ".h"))

    def test_the_cli(self):
        path, out = os.path.join(THING, "casa.json"), os.path.join(self.tmp, "casa.h")
        rc, text, err = self.run_cli("schema", "gen", path, "--c", out, api=False, key=None)
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("casa versão 1", text)
        self.assertIn("RAM no ESP8266: até ", text)
        self.assertEqual(read(out), read(THING, "casa.h"))
        self.assertEqual(self.run_cli("schema", "gen", path, "--c", out, "--check", api=False, key=None)[0], devui.OK)

    def test_names_that_would_be_one(self):
        def enum(name, *values):
            return {"name": name, "type": "enum", "values": list(values)}

        def items(name, *fields):
            return {"name": name, "type": "list", "max": 2, "fields": list(fields)}
        for s in (schema(fields=[items("a", enum("m", "b")), enum("a_m", "c")]),  # XAM
                  schema(fields=[items("a.b", enum("m", "b")), items("a_b", enum("m", "b"))]),  # XABItem
                  schema(fields=[items("a", {"name": "int", "type": "bool"}, {"name": "int_", "type": "bool"})]),
                  schema(fields=[enum("a", "b_c"), enum("a_b", "c")]),  # X_A_B_C
                  schema(fields=[enum("a.b", "c"), enum("a_b", "d")]),  # XAB
                  schema(fields=[{"name": "int", "type": "bool"}, {"name": "int_", "type": "bool"}]),
                  schema(fields=[{"name": "int.x", "type": "bool"}, {"name": "int_", "type": "bool"}]),
                  schema(fields=[enum("m", "auto", "auto_")]),
                  schema(actions=[{"name": "a.b_c"}, {"name": "a_b.c"}]),
                  schema(fields=[{"name": n, "type": "text", "max": 4} for n in ("a.b", "a_b")]),  # x_set_a_b
                  schema(actions=[{"name": "thing"}]),
                  schema(actions=[{"name": "a", "params": [enum("m", "b")], "refuse": ["m_b"]}]),
                  schema(actions=[{"name": "a", "params": [enum("m", "b")], "returns": [enum("m", "c")]}]),
                  schema(actions=[{"name": "a", "refuse": ["round", "round_"]}]),
                  schema(fields=[{"name": "a", "type": "bool", "set": "operator"}], refuse=["int", "int_"]),
                  schema("devui_x", fields=[{"name": "a", "type": "bool"}])):
            with self.subTest(s):
                with self.assertRaises(dc.ContractError) as e:
                    header(s)
                self.assertEqual(e.exception.code, "c_name_clash")
                self.assertIn("mude", e.exception.why)

    def test_the_messages_against_the_chip(self):
        text = {"type": "text", "max": 1000}
        big = schema(actions=[{"name": "salvar", "params": [{"name": "a", **text}, {"name": "b", "type": "text", "max": 50}]}])
        self.assertIn('#error "x: o pedido de salvar chega a 1059 B, e o ESP8266 recebe até 1014 B; o que mais pesa é a, com 1002 B"', header(big))
        list_ = {"type": "list", "max": 200, "fields": [{"name": "x", "type": "uint32"}, {"name": "y", "type": "bool", "optional": True}]}
        h = header(schema(fields=[{"name": "a", **list_}], actions=[{"name": "ler", "returns": [{"name": "b", **list_}]}]))
        for what, n in (("o estado completo", 1216), ("a resposta de ler", 1203)):  # each of them, and how else to have such a list
            self.assertIn(f'#error "x: {what} chega a {n} B, e o ESP8266 envia até 1014 B; o que mais pesa é {"a" if n == 1216 else "b"}, com 1201 B '
                          '(uma lista maior se devolve em partes, por uma action, ou fica no banco de dados)"', h)
        self.assertNotIn("1014", header(CASA))
        self.assertNotIn("TXQ", header(CASA))

    def test_the_memory(self):
        def ram(**k):
            return dict(dc.board_ram(dc.normalize_schema(schema(**k))))
        bare = ram(fields=[{"name": "a", "type": "bool"}])
        self.assertEqual({k for k in bare}, {"motor", "variáveis", "tela", "esquema"})  # who has no request pays for none
        # §7: two of the longest request with 20 B each, and at least 256 B; a place for each action that comes to the board
        long = {"name": "p", "type": "text", "max": 200}
        some = ram(actions=[{"name": "f", "to": ["front"]}, {"name": "b", "once": True, "params": [long]}])
        self.assertEqual((some["fila dos pedidos"], some["actions"], some["once"]), (2 * (20 + 220), 16, 164))
        self.assertEqual(ram(actions=[{"name": "b"}])["fila dos pedidos"], 256)
        app = dc.normalize_schema(schema(fields=[{"name": "a", "type": "uint16", "history": True}], history={"buffer": "app"}))
        self.assertEqual(dc.work_size(app), 2 * 2 + 1 + 28 + 2)
        self.assertNotIn("histórico", dict(dc.board_ram(app)))
        # §7: the 64 lamps, 64 B in the struct and 128 B in the engine of the screen, and a bit
        lamps = dc.normalize_schema(schema(fields=[{"name": "l", "type": "list", "size": 64, "fields": [{"name": "x", "type": "uint8"}]}]))
        self.assertEqual((dict(dc.board_ram(lamps))["variáveis"], dc.work_size(lamps)), (64, 129))


@unittest.skipUnless(COMPILERS, "no compiler")
class Compiled(Base):
    def test_every_schema_in_both_languages(self):
        big = set()  # the ones the ESP8266 does not take
        for name, s in {**SCHEMAS, "tipos": TIPOS, "listas": LISTAS, "app": APP, "only": ONLY, "time": schema("time", fields=[{"name": "a", "type": "bool"}]),
                        "vazio": schema("int", actions=[{"name": "f", "to": ["front"]}])}.items():
            for c in COMPILERS:
                with self.subTest(name, compiler=c.name):
                    self.write("s.h", header(s))
                    source = self.write("s.c", '#include "s.h"\nint use(void);\nint use(void) { return 0; }\n')
                    if c is SMALL and '"list"' in json.dumps(s) and name != "listas" and "#error \"" + s["name"] + ": " in header(s):
                        ok, text = c.compile(source, os.path.join(self.tmp, "s.o"), [*self.include, os.path.join(THING, "arduino")])
                        self.assertFalse(ok)
                        self.assertRegex(text, "e o ESP8266 envia até 1014 B; o que mais pesa é [a-z_]+, com [0-9]+ B")
                        big.add(name)
                        continue
                    self.object(c, source)
                    self.object(c, source, cxx=True)
        self.assertEqual(big, {"meetings"} if SMALL else set())

    def test_the_object_of_c(self):
        """Its name is not lost behind one of the generated functions' own, nor does {0} of a text or of a group warn."""
        for name in dc.C_LOCALS:
            s = schema(name, fields=[{"name": "g.a", "type": "text", "max": 4, "set": "operator"}], actions=[
                {"name": "f", "params": [{"name": "a", "type": "text", "max": 4}], "returns": [{"name": "b", "type": "text", "max": 4}]}])
            self.write("s.h", header(s))
            source = self.write("s.c", f'#include "s.h"\nconst char *use(void);\nconst char *use(void) {{ return {name}_.g.a; }}\n')
            for c in COMPILERS:
                with self.subTest(name, compiler=c.name):
                    self.object(c, source)

    def test_the_program_as_it_was_written(self):
        for c in COMPILERS:
            if c.name == "msvc":
                continue  # `{ tempo: 5 }` is of GCC and Clang; .tempo = 5 is in the C++20 of all of them
            for std in (["gnu++17", "gnu++20"] if c.runs else [c.std]):
                with self.subTest(c.name, std=std):
                    self.object(c, os.path.join(THING, "rascunho.cpp"), [os.path.join(THING, "arduino")], std=std)

    def test_an_action_to_the_front_written_in_the_call(self):
        """thing.ui.x({ ... }) with a list whose item has a number that may have no value: GCC 13 and 14 refused it."""
        point = [{"name": "id", "type": "uint8"}, {"name": "v", "type": "decimal", "decimals": 1}]
        self.write("graf.h", header(schema("graf", actions=[
            {"name": "mostrar", "to": ["front"], "params": [{"name": "t", "type": "text", "max": 9}, {"name": "p", "type": "list", "max": 4, "fields": point}]},
            {"name": "par", "to": ["front"], "params": [{"name": "p", "type": "list", "size": 2, "fields": [{"name": "v", "type": "float"}]}]},
            {"name": "talvez", "to": ["front"], "params": [{"name": "p", "type": "list", "max": 3, "optional": True, "fields": point}]},
            {"name": "ler", "returns": [{"name": "p", "type": "list", "max": 4, "fields": point}]}])))
        source = self.write("graf.cpp", """#include "graf.h"
void f();
void f()
{
    thing.ui.mostrar({"a", {}});
    thing.ui.mostrar({"a", {2, {{1, 2.5f}, {2, 3.0f}}}});
    thing.ui.par({});
    thing.ui.par({{{{1.0f}, {2.0f}}}});
    thing.ui.talvez({});
    thing.ui.talvez({nullptr});
    thing.done.ler.ok({});
}
""")
        for c in COMPILERS:
            for std in ("gnu++17", "gnu++20") if isinstance(c, Gnu) else (None,):
                with self.subTest(c.name, std=std):
                    self.object(c, source, std=std)

    def test_the_alarms_of_the_meetings(self):
        """tests/thing/alarmes.cpp in each board; in the ESP8266, why not."""
        self.write("meetings.h", header(SCHEMAS["meetings"]))
        source = os.path.join(THING, "alarmes.cpp")
        for c in COMPILERS:
            with self.subTest(c.name):
                if c is not SMALL:
                    self.object(c, source)
                    continue
                ok, text = c.compile(source, os.path.join(self.tmp, "s.o"), [*self.include, os.path.join(THING, "arduino")])
                self.assertFalse(ok)
                self.assertIn("o estado completo chega a 2101 B, e o ESP8266 envia até 1014 B; o que mais pesa é alarmes, com 1911 B", text)
                self.assertIn("a resposta de eventos.ler chega a 2705 B", text)
                self.assertIn("uma lista maior se devolve em partes, por uma action, ou fica no banco de dados", text)

    def test_only_who_has_a_list_carries_its_codec(self):
        for c in (x for x in COMPILERS if isinstance(x, Gnu)):
            core = [self.object(c, os.path.join(CORE, "src", f"devui_{n}.c")) for n in ("schema", "contract", "proto", "conn_contract", "conn_thing")]
            nm = "nm" if c.runs else c.cc.replace("gcc", "nm")
            for s in (CASA, LISTAS):
                with self.subTest(s["name"], compiler=c.name):
                    n = s["name"]
                    self.write("s.h", header(s))
                    source = self.write("s.cpp", '#include "s.h"\n#include "devui/devui_conn_thing.h"\ndevui_thing_t t;\nextern "C" void use(const devui_thing_port_t *p);\n'
                                        f'void use(const devui_thing_port_t *p) {{ devui_conn_thing_init(&t, &{n}_generated::{n}_contract, p, 1, 1, 1); devui_conn_thing_loop(&t); }}\n')
                    out = os.path.join(self.tmp, f"{n}-{c.name}.elf")
                    r = subprocess.run([c.cc, *(["-no-pie"] if c.runs else []), "-nostdlib", "-Wl,--gc-sections", "-Wl,-e,use", "-Wl,--unresolved-symbols=ignore-all",
                                        self.object(c, source), *core, "-o", out], capture_output=True)
                    self.assertEqual(r.returncode, 0, said(r))
                    names = subprocess.run([nm, out], capture_output=True, text=True, check=True).stdout
                    self.assertIn("devui_schema_judge", names)
                    self.assertEqual("devui_schema_lists" in names, s is LISTAS)

    def test_the_queue_of_the_build(self):
        source = self.write("s.cpp", '#include "s.h"\n')
        self.write("s.h", header(SCHEMAS["heatlatch"]))
        c = COMPILERS[0]
        self.object(c, source, define=["DEVUI_CONN_TXQ=512"])
        self.write("s.h", header(schema(fields=[{"name": n, "type": "text", "max": 200 + i} for i, n in enumerate("abc")])))
        ok, text = c.compile(source, os.path.join(self.tmp, "s.o"), self.include, define=["DEVUI_CONN_TXQ=512"])
        self.assertFalse(ok)
        self.assertIn("o estado completo chega a 621 B", text)
        self.assertIn("o que mais pesa é c, com 203 B", text)


APP = {**CASA, "name": "app", "history": {"buffer": "app"}}
ONLY = schema("only", fields=[{"name": "a", "type": "uint16", "history": "only"}], history={"buffer": "app"}, actions=[
    {"name": "only.set"}, {"name": "x.y"}, {"name": "only.x_y"}])  # OnlySet and OnlyXY are of the file: these have no short name


@unittest.skipUnless(HOST, "no compiler of this computer")
class Running(Base):
    def test_the_tables_are_the_ones_of_the_canon(self):
        """tests/test_schema.c lays out the structs by itself; its --tables prints them."""
        extra = {"tipos": TIPOS, "listas": LISTAS, "app": APP, "only": ONLY}
        vec = read(HERE, "vectors", "esquema-2.vec")
        for n, s in extra.items():
            c = dc.normalize_schema(s)
            vec += f"schema {n}\n  source {json.dumps(s)}\n  canon {dc.canonical(c)}\n  hash {dc.digest(c)}\n" \
                   f"  sizes state={dc.screen_size(c)} sample={dc.sample_size(c)} buffer=0\nend\n"
        path = self.write("all.vec", vec)
        for c in HOST:
            tool = os.path.join(self.tmp, f"test_schema-{c.name}.exe")
            objects = [self.object(c, os.path.join(HERE, n)) for n in ("test_schema.c", "sha256.c")]
            codec = [self.object(c, x) for x in [*CODEC, os.path.join(THING, "fake.c")]]
            ok, text = c.link(objects + codec, tool)
            self.assertTrue(ok, text)
            out = subprocess.run([tool, path, "--tables"], capture_output=True, check=True).stdout.decode("utf-8").replace("\r", "")
            want = dict(re.findall(r"^vector (.*)\n(schema (?:.*\n)*?end\n)", out, re.M))
            for name, s in {**SCHEMAS, **extra}.items():
                for cxx in (False, True):
                    with self.subTest(name, compiler=c.name, cxx=cxx):
                        self.write("s.h", header(s))
                        n = s["name"]
                        o = self.object(c, os.path.join(THING, "tables.c"), cxx=cxx,
                                        define=['SCHEMA="s.h"',
                                                f"CONTRACT={n}_contract", f"GENERATED={n}_generated"])
                        got = self.run_program(c, [o] + codec)
                        # with no field the struct of C has a byte, as C++'s
                        self.assertEqual(got, want[name] if s.get("fields") else want[name].replace(" state 0 ", " state 1 "))

    def programs(self, c, engine, stds=(None,), **k):
        """tests/thing/tipos.* and listas.* in the two languages, over the objects of an engine."""
        self.write("tipos.h", header(TIPOS))
        self.write("listas.h", header(LISTAS))
        self.write("meetings.h", header(SCHEMAS["meetings"]))
        if not any("PROFILE_8266" in x for x in k.get("define", ())):
            with self.subTest(c.name, program="alarmes"):
                o = self.object(c, os.path.join(THING, "alarmes.cpp"), define=["DEVUI_THING_HOST"])
                self.assertEqual(self.run_program(c, [o] + engine), "ok\n")
        for end in ("c", "cpp"):
            for std in stds if end == "cpp" and c.name != "msvc" else (None,):
                for names in (("tipos", "outro"), ("listas",)):
                    with self.subTest(c.name, language=end, std=std, program=names[0]):
                        self.assertEqual(self.run_program(c, [self.object(c, os.path.join(THING, f"{n}.{end}"), std=std, **k)
                                                              for n in names] + engine), "ok\n")

    def test_a_short_list_that_a_function_of_c_returns(self):
        """In the stack: what the function does not fill has no value, as in C++ and as in one that is in the heap (listas.c)."""
        self.write("curta.h", header(schema("curta", actions=[{"name": "ler", "returns": [{"name": "itens", "type": "list", "max": 3, "fields": [
            {"name": "v", "type": "decimal", "decimals": 1}, {"name": "n", "type": "uint8"}]}]}])))
        source = self.write("curta.c", """#include "devui_test.h"
#include "fake.h"
#include "curta.h"
static uint16_t ler(CurtaLerReturns *reply, const devui_thing_who_t *who)
{
    (void)who;
    reply->itens.count = 2;
    reply->itens.items[0].v = 1.0f;
    return 0;
}
int main(void)
{
    curta.on.ler = ler;
    CHECK_STREQ(fake_ask(&curta_contract, 0xE1, "00", 2, 1), "e200" "02" "0a0000" "008000");
    CHECK(fake_seen.borrowed == 0);
    return TEST_RESULT();
}
""")
        for c in HOST:
            with self.subTest(c.name):
                self.assertEqual(self.run_program(c, [self.object(c, x) for x in [source, *CODEC, os.path.join(THING, "fake.c")]]), "ok\n")

    def test_the_types_the_functions_and_the_answers(self):
        for c in HOST:
            self.programs(c, [self.object(c, x) for x in [*CODEC, os.path.join(THING, "fake.c")]], (None, "gnu++20", "gnu++2b"))

    def test_the_same_over_the_real_engine(self):
        for c in HOST:
            self.programs(c, self.core(c) + [self.object(c, os.path.join(THING, "real.c"))])

    def test_the_same_in_the_port_of_the_esp8266(self):
        """With the profile of its core, which keeps the constants in the flash (tests/pgm)."""
        os.makedirs(os.path.join(self.tmp, "devui"))  # as in the package of the Arduino
        shutil.copy(os.path.join(ROOT, "ports", "esp-idf", "devui", "include", "devui.h"), os.path.join(self.tmp, "devui"))
        self.include += [os.path.join(ROOT, "arduino", "src"), os.path.join(HERE, "api", "stub"), os.path.join(HERE, "pgm")]
        flash = {"define": ["DEVUI_PROFILE_8266=1", "DEVUI_PGM=1", "DEVUI_CONTRACT_FLASH=DEVUI_RODATA"]}
        for c in HOST:
            self.programs(c, self.core(c, **flash) + [self.object(c, os.path.join(THING, "real8266.cpp"), **flash)], **flash)


@unittest.skipUnless(COMPILERS, "no compiler")
class Messages(Base):
    """What who writes a program reads, in the first lines of the compiler."""

    def refused(self, body, message, before="", changed=lambda h: h, cxx=True):
        self.write("tipos.h", changed(header(TIPOS)))
        source = self.write("p.cpp" if cxx else "p.c", f'#include "tipos.h"\n{before}\nvoid f(void);\nvoid f(void) {{ {body} }}\n')
        for c in COMPILERS:
            with self.subTest(body, compiler=c.name):
                ok, text = c.compile(source, os.path.join(self.tmp, "p.o"), [*self.include, os.path.join(THING, "arduino")], cxx=cxx)
                self.assertFalse(ok)
                # GCC of before the 12 writes the accents of a static_assert as \\303\\247
                text = re.sub(r"((?:\\[0-3][0-7]{2})+)", lambda m: bytes(int(x, 8) for x in m[1][1:].split("\\")).decode("utf-8", "replace"), text)
                self.assertRegex(text, message)
                self.assertLess(text[:text.index(re.search(message, text)[0])].count("error"), 3, text)

    def test_a_good_one(self):  # the control of the others
        self.write("tipos.h", header(TIPOS))
        source = self.write("p.cpp", '#include "tipos.h"\nvoid f();\nvoid f() { thing.on.round_ = [](auto& p) { return p.ok; }; }\n')
        for c in COMPILERS:
            self.object(c, source)

    def test_a_function_that_captures(self):
        for body in ("int x = 0; thing.on.round_ = [&](auto& p) { x++; return p.ok; };",
                     "int x = 0; thing.on.round_ = [x](const TiposRound&) { (void)x; };",
                     "int x = 0; thing.on.changed = [&x](auto&) { x++; };"):
            self.refused(body, "a função de thing.on não pode capturar variáveis: deixe os \\[\\] vazios e use variáveis globais")

    def test_what_a_function_may_give_back(self):
        for body in ("thing.on.round_ = [](auto&) { return true; };", "thing.on.round_ = [](auto&) { return 0; };",
                     "thing.on.round_ = [](auto&) { return TiposAlarmeSalvar::cheio; };"):
            self.refused(body, "a função de thing.on devolve p.ok, p.later ou um motivo do esquema, ou nada")

    def test_what_a_function_receives(self):
        self.refused("thing.on.round_ = [](int) {};", "a função de thing.on recebe o pedido: escreva \\[\\]\\(auto& p\\)")

    def test_a_reason_of_another_action(self):
        self.refused("thing.on.round_ = [](auto& p) { return p.cheio; };", "cheio")
        self.refused("thing.on.set = [](auto& novo) { return novo.later; };", "later")

    def test_the_header_of_another_sdk(self):
        self.refused("", "tipos.h foi gerado para outra versão do SDK do ThingFace: gere o código de novo",
                     changed=lambda h: h.replace("DEVUI_THING_ABI != 1", "DEVUI_THING_ABI != 2"))
        self.refused("", "tipos.h foi gerado para outra versão", cxx=False, changed=lambda h: h.replace("DEVUI_SCHEMA_ABI != 1", "DEVUI_SCHEMA_ABI != 2"))
        self.refused("", "o SDK do ThingFace instalado não conhece o esquema: atualize o SDK",
                     changed=lambda h: h.replace("__has_include(<devui/devui_thing.h>)", "__has_include(<devui/nao_ha.h>)"))

    def test_two_schemas_in_one_program(self):
        self.write("casa.h", header(CASA))
        self.refused("", "um programa tem um esquema só, e casa.h é o segundo", before='#include "casa.h"')

    def test_an_old_language(self):
        self.write("tipos.h", header(TIPOS))
        for c in COMPILERS:
            if c.name != "msvc":
                for end, std, message in (("cpp", "gnu++14", "pede C\\+\\+17"), ("c", "gnu99", "pede C11")):
                    source = self.write("p." + end, '#include "tipos.h"\n')
                    ok, text = c.compile(source, os.path.join(self.tmp, "p.o"), [*self.include, os.path.join(THING, "arduino")], std=std)
                    self.assertFalse(ok)
                    self.assertRegex(text, message)


NO_SMALL = ("no compiler of the ESP8266: the RAM and the flash that the header announces were NOT checked. It is the xtensa-lx106-elf-g++ 10 or newer, "
            "of PlatformIO (`pio pkg install -g -t platformio/toolchain-xtensa`) or of the Arduino core esp8266 3.1.2, with its folder bin in "
            "DEVUI_TOOLCHAINS when it is not in ~/.platformio. Then: python tests/test_devui_thing.py Small")


@unittest.skipUnless(SMALL, NO_SMALL)
class Small(Base):
    def symbols(self, s):
        """{symbol: bytes} of a program with this schema, in C++; and, as "", the constants with no name, which `nm` does not
        show: the image the compiler copies a local variable from. They are RAM too."""
        self.write("s.h", header(s))
        source = self.write("s.cpp", '#include "s.h"\n#include "devui/devui_conn_thing.h"\nchar engine[sizeof(devui_thing_t)];\n'
                                     'void use();\nvoid use() { thing.begin(); thing.loop(); }\n')
        o = self.object(SMALL, source)
        out = subprocess.run([SMALL.cc.replace("elf-gcc", "elf-nm"), "-S", o], capture_output=True, text=True, check=True).stdout
        self.assertNotRegex(out, "_GLOBAL__|init_array")  # everything is born ready
        sizes = {}
        for ln in out.splitlines():
            if len(ln.split()) == 4:
                n = ln.split()[3]
                m = re.search(r"_generated\d+(\w+)E$", n)
                sizes[m[1] if m else n] = int(ln.split()[1], 16)
        out = subprocess.run([SMALL.cc.replace("elf-gcc", "elf-size"), "-A", o], capture_output=True, text=True, check=True).stdout
        self.assertRegex(out, r"(?m)^\.rodata\.\w*builtE? ")  # the control: with -fdata-sections, what has a name is in a section of its own
        sizes[""] = sum(int(n) for n in re.findall(r"(?m)^\.rodata(?:\.cst\d+)? +(\d+) ", out))
        return sizes

    def test_an_action_is_not_over_the_parameters_of_another(self):
        """The stack has 4 KB: what the function of a small action, or on.changed, runs over is not the longest request."""
        self.write("tipos.h", header(TIPOS))
        for end in ("c", "cpp"):
            begin = "thing.begin()" if end == "cpp" else 'tipos_begin(&tipos, "")'
            source = self.write("p." + end, f'#include "tipos.h"\nvoid f(void);\nvoid f(void) {{ {begin}; }}\n')
            out = os.path.join(self.tmp, f"p-{end}.o")
            ok, text = Gnu("", SMALL.cc, SMALL.cxx, False, [*SMALL.flags, "-fstack-usage"]).compile(
                source, out, [*self.include, os.path.join(THING, "arduino")])
            self.assertTrue(ok, text)
            stack = [ln.split("\t") for ln in read(out[:-2] + ".su").splitlines()]
            frame = {k: [int(n) for f, n, _ in stack if re.search(k, f)] for k in ("tipos_call", "run.*([Rr]ound|toca|Toca)", "run.*[sS]alvar")}
            for k, most in (("tipos_call", 32), ("run.*([Rr]ound|toca|Toca)", 64)):
                self.assertTrue(frame[k] and max(frame[k]) <= most, (end, frame))
            self.assertGreater(min(frame["run.*[sS]alvar"]), 300)  # the control

    def test_what_is_too_big_for_the_stack(self):
        """A function's request with a list or a long text is in the heap, and the header says how much; the others are where they were."""
        lamps = schema("luzes", fields=[{"name": "l", "type": "list", "size": 64, "set": "operator", "fields": [{"name": "x", "type": "uint8"}]}])
        for s, most, which, struct_name in ((lamps, 0, "", "LuzesSet"), (LISTAS, 852, "[Ll]er", "ListasLer"), (SCHEMAS["lampadas"], 620, "[Ll]er|[sS]et", "LampadasLer")):
            self.assertEqual(dc.borrowed(dc.normalize_schema(s)), most)
            self.assertEqual("memória livre que uma função usa" in header(s), most > 0)
            self.write("s.h", header(s))
            n = s["name"]
            for end in ("c", "cpp"):
                begin = "thing.begin()" if end == "cpp" else f'{n}_begin(&{n}, "")'
                size = f"static_assert(sizeof({struct_name}) <= {most} && sizeof({struct_name}) + 4 >= {most}, \"\");\n" if most and end == "cpp" else ""
                source = self.write("p." + end, f'#include "s.h"\n{size}void f(void);\nvoid f(void) {{ {begin}; }}\n')
                out = os.path.join(self.tmp, f"p-{end}.o")
                ok, text = Gnu("", SMALL.cc, SMALL.cxx, False, [*SMALL.flags, "-fstack-usage"]).compile(
                    source, out, [*self.include, os.path.join(THING, "arduino")])
                self.assertTrue(ok, text)
                frames = {f: int(b) for f, b, _ in (ln.split("\t") for ln in read(out[:-2] + ".su").splitlines()) if re.search(f"run.*({which})", f)}
                self.assertTrue(frames)
                self.assertLessEqual(max(frames.values()), 144, frames)

    def test_the_account_in_the_header(self):
        for name, s in (("casa", CASA), ("tipos", TIPOS), ("listas", LISTAS), ("lampadas", SCHEMAS["lampadas"]), ("heatlatch", SCHEMAS["heatlatch"]),
                        ("gatepulse", SCHEMAS["gatepulse"])):
            with self.subTest(name):
                got, c = self.symbols(s), dc.normalize_schema(s)
                # of the `extremos` that `ler` returns, two numbers: a short list still has its image (tf::fresh, devui_thing.hpp)
                self.assertEqual(got[""], 8 if s is LISTAS else 0)
                ram = dict(dc.board_ram(c))
                once = up(got.get(f"{name}_once", 0))
                self.assertEqual([ram.get(k, 0) for k in ("variáveis", "fila dos pedidos", "tela", "histórico", "actions", "once")],
                                 [got["thing"], *(got.get(f"{name}_{k}", 0) for k in ("queue", "work", "history", "later")), once])
                self.assertEqual(ram["esquema"], got[f"{name}_contract"] + up(len(name) + 1 + 17))
                self.assertEqual(ram["motor"], got["engine"] + 4 + 12)
                self.assertEqual(dc.board_flash(c), sum(got.get(f"{name}_{k}", 0) for k in ("values", "lists", "actions", "fields", "def")))


def up(n):
    return -(-n // 4) * 4


if __name__ == "__main__":
    if sys.argv[1:] == ["--esp8266"]:  # a test of its own in the ctest, to be seen there as skipped, and not inside one that passes
        if SMALL is None:
            print(NO_SMALL)
            sys.exit(77)
        sys.argv[1:] = ["Small"]
    try:
        unittest.main()
    finally:
        if SMALL is None:
            print(NO_SMALL, file=sys.stderr)

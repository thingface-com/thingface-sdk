#!/usr/bin/env python3
"""Tests of the step that generates a schema's code in each compilation (tools/devui_build.py), and of the two that run it:
arduino/extras/devui_schema_pio.py, with an fake SCons environment, and cmake/DevuiSchema.cmake, in a real build with
ninja (skipped without cmake, ninja or a C compiler; $CC and $CMAKE choose them). The builds of the ESP-IDF and of the PlatformIO
themselves are by hand: they need both installed."""

import ast
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import tokenize
import types
import unittest

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT / "tools"))
import pack_component  # noqa: E402

TOOL = ROOT / "tools" / "devui_build.py"
CASA = json.loads((HERE / "thing" / "casa.json").read_text(encoding="utf-8"))
LESS = {k: v for k, v in CASA.items() if k != "actions"}
OLD = 1_600_000_000  # a date to see which files are written again


class Base(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="devui com espaço ")
        self.addCleanup(tmp.cleanup)
        self.dir = pathlib.Path(tmp.name).resolve()

    def write(self, name, text):
        path = self.dir / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text if isinstance(text, str) else json.dumps(text, ensure_ascii=False), encoding="utf-8")
        return path

    def read(self, name):
        return (self.dir / name).read_text(encoding="utf-8")

    def run_tool(self, *args, code=0):
        r = subprocess.run([sys.executable, "-B", str(TOOL), *map(str, args)], cwd=self.dir, capture_output=True, encoding="utf-8")
        self.assertEqual(r.returncode, code, r.stdout + r.stderr)
        return r.stdout if code == 0 else r.stderr

    def project(self, *more, code=0):
        return self.run_tool("--project", self.dir, "--src", self.dir / "src", "--include", self.dir / "include", *more, code=code)

    def age(self, *names):
        for n in names:
            os.utime(self.dir / n, (OLD, OLD))

    def written(self, *names):
        return [n for n in names if (self.dir / n).stat().st_mtime != OLD]


class Project(Base):
    """--project, the PlatformIO's."""
    FILES = ("src/casa.h", "web/casa.js", "web/casa.d.ts")

    def setUp(self):
        super().setUp()
        self.write("casa.json", CASA)
        self.write("src/main.cpp", '#include "casa.h"\n')
        self.write("web/index.html", "<p>casa</p>")

    def test_the_three_files_as_the_cli_writes_them(self):
        said = self.project()
        self.assertIn("devui: gerado de casa.json: src/casa.h, web/casa.js, web/casa.d.ts\n  RAM no ESP8266", said)
        subprocess.run([sys.executable, "-B", str(ROOT / "tools" / "devui.py"), "schema", "gen", "casa.json", "--c", "c.h", "--js", "c.js", "--ts",
                        "c.d.ts"], cwd=self.dir, check=True, capture_output=True)
        for a, b in zip(self.FILES, ("c.h", "c.js", "c.d.ts")):
            self.assertEqual(self.read(a), self.read(b))
        self.assertFalse((self.dir / "src/devui_bundle.h").exists())  # nobody includes it: the page is not in the firmware

    def test_only_what_changes_is_written(self):
        self.project()
        self.age(*self.FILES)
        self.assertEqual(self.project(), "")
        self.assertEqual(self.written(*self.FILES), [])
        (self.dir / "src/casa.h").write_bytes((self.dir / "src/casa.h").read_bytes().replace(b"\n", b"\r\n"))  # as git may leave it
        self.assertEqual(self.project(), "")
        self.write("casa.json", LESS)
        self.project()
        self.assertEqual(self.written(*self.FILES), list(self.FILES))

    def test_a_file_edited_or_deleted_comes_back(self):
        self.project()
        right = self.read("src/casa.h")
        self.write("src/casa.h", right + "// eu\n")
        (self.dir / "web/casa.js").unlink()
        self.assertIn(": src/casa.h, web/casa.js\n", self.project())
        self.assertEqual(self.read("src/casa.h"), right)

    def test_the_refusal_names_the_file_and_the_field_and_writes_nothing(self):
        self.project()
        self.age(*self.FILES)
        bad = json.loads(json.dumps(CASA))
        bad["fields"][1]["type"] = "uint9"
        self.write("casa.json", bad)
        said = self.project(code=1)
        self.assertRegex(said, r"^devui: erro: esquema recusado: casa\.json: fields\[1\] \(lampada\.intensidade\)\.type: tipo desconhecido")
        self.assertEqual(self.written(*self.FILES), [])
        # a mistake that hides even the format does not compile the old code in silence
        self.write("casa.json", '{"format": dois, "name": "casa"}')
        self.assertRegex(self.project(code=1), r"^devui: erro: esquema recusado: casa\.json: não é JSON")

    def test_a_published_version_changed_says_a_command_that_runs(self):
        self.write("esquema/casa.v1.json", CASA)
        self.write("casa.json", LESS)
        said = self.project(code=1)
        self.assertIn("a versão 1 já foi publicada: rode ", said)
        self.assertIn(f'{(ROOT / "tools" / "devui.py").as_posix()}', said)
        self.assertIn(" schema next casa.json para criar a versão 2", said)
        self.assertNotIn("rode devui ", said)

    def test_a_project_without_a_schema_is_left_alone(self):
        for text in ('{"format": 1, "name": "casa", "version": 1, "fields": []}', '[{"format": "2"}]', "{quebrado"):
            self.write("casa.json", text)
            self.write("src/main.cpp", '#include "devui_bundle.h"\n')
            self.assertEqual(self.project(), "")
            self.assertEqual(sorted(p.name for p in self.dir.rglob("*") if p.is_file()), ["casa.json", "index.html", "main.cpp"])

    def test_two_schemas_ask_which(self):
        self.write("src/lar.json", CASA)
        said = self.project(code=1)
        self.assertIn("(casa.json, src/lar.json)", said)
        self.assertIn("custom_devui_schema = casa.json", said)
        self.project("--schema=src/lar.json")
        self.assertTrue((self.dir / "src/lar.h").exists())
        self.assertFalse((self.dir / "src/casa.h").exists())
        self.assertIn("não achei x.json", self.project("--schema=x.json", code=1))

    def test_where_the_header_and_the_page_are(self):
        self.write("include/casa.h", "/* casa, versão 1. Gerado por `devui schema gen`: a de antes */\n")
        (self.dir / "web").rename(self.dir / "pagina")
        self.assertIn(": include/casa.h\n", self.project())
        self.assertFalse((self.dir / "src/casa.h").exists())
        self.write("casa.json", '{"format": dois}')  # the code of include/ tells it is the schema, as the one of src/ does
        self.assertIn("casa.json: não é JSON", self.project(code=1))
        self.write("casa.json", CASA)
        self.assertIn(": pagina/casa.js, pagina/casa.d.ts\n", self.project("--web=pagina"))
        self.assertIn("não achei a pasta da página: nada", self.project("--web=nada", code=1))

    def test_the_page_in_the_firmware_goes_with_the_schema(self):
        self.write("src/main.cpp", '#include "casa.h"\n  #  include "devui_bundle.h"\n')
        self.project()
        first = self.read("src/devui_bundle.h")
        self.assertIn("#define DEVUI_BUNDLE ", first)
        self.age("src/devui_bundle.h")
        self.assertEqual(self.project(), "")
        self.assertEqual(self.written("src/devui_bundle.h"), [])
        self.write("casa.json", LESS)
        self.project("--pack=--product minha-casa")
        self.assertNotEqual(self.read("src/devui_bundle.h"), first)
        self.assertIn("minha-casa", self.read("src/devui_bundle.h"))
        # what was said to `devui pack` by hand, and platformio.ini does not say, is not lost in silence
        said = self.project("--pack=--version 1.2.0", code=1)
        self.assertIn("custom_devui_pack = --version 1.2.0 --product minha-casa", said)
        self.assertIn("minha-casa", self.read("src/devui_bundle.h"))
        self.project("--pack=--version=1.2.0 --product=outra")

    def test_a_signed_page_is_not_left_without_the_signature_nor_old_in_silence(self):
        self.write("src/main.cpp", '#include "devui_bundle.h"\n')
        key = self.dir / "a chave.pem"
        subprocess.run([sys.executable, "-B", str(ROOT / "tools" / "devui.py"), "keygen", str(key)], check=True, capture_output=True)
        sign = f'--pack=--sign-key "{key}"'  # in Windows with \\, as the person copies it
        self.project(sign)
        signed = self.read("src/devui_bundle.h")
        self.assertIn("devui_bundle_sig_data[]", signed)
        self.assertEqual(self.project(), "")  # without the key, and the page is the same
        self.write("casa.json", LESS)
        self.assertIn("está assinado, e a página mudou", self.project(code=1))
        self.assertEqual(self.read("src/devui_bundle.h"), signed)
        # packed in another machine, whose compressor may be the only difference: only a warning
        self.write("src/devui_bundle.h", signed.replace('deflate\\":\\"', 'deflate\\":\\"outro '))
        self.assertEqual(self.project(), "")
        self.project(sign)
        self.assertNotEqual(self.read("src/devui_bundle.h"), signed)

    def test_the_options_of_the_pack_that_are_wrong_say_so(self):
        self.write("src/main.cpp", '#include "devui_bundle.h"\n')
        for options, what in (("--produto x", "--produto"), ('--product "x', "aspas que não fecham"), ("--help", "--help")):
            self.assertIn(what, self.project("--pack=" + options, code=1))

    def test_a_file_the_person_wrote_is_never_erased(self):
        self.write("src/main.cpp", '#include "devui_bundle.h"\n')
        for name in (*self.FILES, "src/devui_bundle.h"):
            with self.subTest(name):
                self.write(name, "// meu\n")
                self.assertIn(f"{name} já existe e não foi gerado", self.project(code=1))
                self.assertEqual(self.read(name), "// meu\n")
                self.write(name, "")  # one a write that stopped left empty is no work of anybody
                self.project()

    def test_the_sources_beside_the_schema_and_not_the_library_s(self):
        """src_dir = ., where the library's own examples are below, in .pio/."""
        self.write(".pio/libdeps/x/ThingFace/examples/a/a.ino", '#include "devui_bundle.h"\n')
        self.run_tool("--project", self.dir, "--src", self.dir, "--include", self.dir / "include")
        self.assertTrue((self.dir / "casa.h").exists())
        self.assertFalse((self.dir / "devui_bundle.h").exists())


class Files(Base):
    """What the CMake asks."""

    def test_the_header_the_page_and_the_stamp(self):
        schema = self.write("main/casa.json", CASA)
        (self.dir / "web").mkdir()
        (self.dir / "build").mkdir()
        self.run_tool(schema, "--header", self.dir / "build/casa.h", "--web", self.dir / "web", "--stamp", self.dir / "build/stamp")
        self.assertEqual(sorted(p.name for p in self.dir.rglob("*") if p.is_file()), ["casa.d.ts", "casa.h", "casa.js", "casa.json", "stamp"])
        schema.write_text("{}", encoding="utf-8")
        (self.dir / "build/stamp").unlink()
        self.assertIn(str(schema), self.run_tool(schema, "--header", self.dir / "build/casa.h", "--stamp", self.dir / "build/stamp", code=1))
        self.assertFalse((self.dir / "build/stamp").exists())

    def test_a_contract_of_format_1_is_not_of_this_step(self):
        old = HERE / "contract" / "thermostat.v1.json"
        self.assertIn("é um contrato do formato 1", self.run_tool(old, "--header", self.dir / "x.h", code=1))
        self.assertEqual(list(self.dir.iterdir()), [])


class Page(Base):
    def test_only_the_page(self):
        """With no --header, the page's two files and nothing else (devui_build::page, of Rust)."""
        self.write("casa.json", CASA)
        self.write("web/index.html", "<p>casa</p>")
        self.assertIn("devui: gerado de casa.json: web/casa.js, web/casa.d.ts\n", self.run_tool("casa.json", "--web", "web"))
        self.assertEqual(sorted(str(p.relative_to(self.dir).as_posix()) for p in self.dir.rglob("*") if p.is_file()),
                         ["casa.json", "web/casa.d.ts", "web/casa.js", "web/index.html"])
        self.write("web/casa.js", "// a minha\n")
        self.assertIn("web/casa.js já existe e não foi gerado pelo devui", self.run_tool("casa.json", "--web", "web", code=1))


class PlatformIO(Base):
    """The library's script, with the two names SCons gives it."""

    def run_script(self, clean=False, **options):
        lib = self.dir / "a biblioteca"
        shutil.copytree(ROOT / "tools", lib / "extras" / "devui", ignore=lambda d, names: [n for n in names if n not in pack_component.CLI],
                        dirs_exist_ok=True)
        places = {"$PYTHONEXE": sys.executable, "$PROJECT_DIR": str(self.dir), "$PROJECT_SRC_DIR": str(self.dir / "src"),
                  "$PROJECT_INCLUDE_DIR": str(self.dir / "include")}
        left = []
        env = types.SimpleNamespace(subst=places.__getitem__, GetProjectOption=lambda n, default: options.get(n, default),
                                    GetOption=lambda n: clean, Exit=left.append)
        code = (ROOT / "arduino" / "extras" / "devui_schema_pio.py").read_text(encoding="utf-8")
        exec(compile(code, "devui_schema_pio.py", "exec"),
             {"Import": lambda *names: self.assertEqual(names, ("env", "pio_lib_builder")), "env": env,
              "pio_lib_builder": types.SimpleNamespace(path=str(lib))})
        return left

    def test_generates_refuses_and_leaves_the_clean_alone(self):
        self.write("outra/casa.json", CASA)
        self.write("pagina/index.html", "<p>")
        self.assertEqual(self.run_script(), [])
        self.assertFalse((self.dir / "src").exists())
        self.assertEqual(self.run_script(custom_devui_schema="outra/casa.json", custom_devui_web="pagina"), [])
        self.assertTrue((self.dir / "src/casa.h").exists() and (self.dir / "pagina/casa.js").exists())
        self.write("casa.json", '{"format": 2, "fields": []}')
        self.assertEqual(self.run_script(), [1])
        self.assertEqual(self.run_script(clean=True), [])


class Python(unittest.TestCase):
    @unittest.skipIf(sys.version_info < (3, 12), "o tokenize só separa as f-strings desde o Python 3.12")
    def test_the_cli_of_the_packages_runs_in_the_python_of_the_build_systems(self):
        """The ESP-IDF 5.5 takes the Python 3.9: no syntax after it, nor the f-strings that only the 3.12 reads (the same quote
        inside, a backslash or a line of its own in the braces)."""
        for name in pack_component.CLI:
            path, open_quotes = ROOT / "tools" / name, []
            ast.parse(path.read_text(encoding="utf-8"), feature_version=(3, 9))
            with open(path, "rb") as f:
                for t in tokenize.tokenize(f.readline):
                    quote = t.string.lstrip("rRbBuUfF")
                    if t.type in (tokenize.FSTRING_START, tokenize.STRING):
                        self.assertNotIn(quote[0], [q for q in open_quotes if len(q) == 1], f"{name}:{t.start[0]}")
                        self.assertFalse(open_quotes and "\\" in t.string, f"{name}:{t.start[0]}")
                    if t.type == tokenize.FSTRING_START:
                        open_quotes.append(quote)
                    elif t.type == tokenize.FSTRING_END:
                        open_quotes.pop()
                    elif t.type == tokenize.NL and open_quotes:
                        self.assertEqual(len(open_quotes[-1]), 3, f"{name}:{t.start[0]}")


CMAKE, NINJA = os.environ.get("CMAKE") or shutil.which("cmake"), shutil.which("ninja")
CC = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")


WHY_NOT = ("o devui_add_schema numa compilação de verdade pede cmake, ninja e um gcc ou clang; no Windows, rode este arquivo no WSL "
           "(README.md, Tests)")


@unittest.skipUnless(CMAKE and NINJA and CC and "cl" != pathlib.Path(CC).stem.lower(), WHY_NOT)
class Cmake(Base):
    """devui_add_schema with the two things the ESP-IDF gives it: COMPONENT_LIB, and the SDK's component that includes the file."""
    HEAD = f"""cmake_minimum_required(VERSION 3.22)
project(casa C)
add_library(sdk INTERFACE)
target_include_directories(sdk INTERFACE "{ROOT.as_posix()}/core/include")
set(COMPONENT_LIB sdk)
include("{ROOT.as_posix()}/cmake/DevuiBundle.cmake")
include("{ROOT.as_posix()}/cmake/DevuiSchema.cmake")
add_library(app STATIC main.c)
set(COMPONENT_LIB app)
"""
    MAIN = '#include "casa.h"\nint f(void);\nint f(void) { return casa.portao.aberto; }\n'

    def setUp(self):
        super().setUp()
        self.write("casa.json", CASA)
        self.write("main.c", self.MAIN)
        self.write("web/index.html", "<p>casa</p>")
        self.lines("devui_add_schema(casa.json)\ndevui_add_bundle(web)\n")

    def lines(self, text):
        self.write("CMakeLists.txt", self.HEAD + text)

    def build(self, ok=True):
        if not (self.dir / "b" / "build.ninja").exists():
            r = subprocess.run([CMAKE, "-G", "Ninja", f"-DCMAKE_C_COMPILER={CC}", f"-DPython3_EXECUTABLE={sys.executable}", "-S", ".", "-B", "b"],
                               cwd=self.dir, capture_output=True, encoding="utf-8", errors="replace")
            if r.returncode != 0:
                self.assertFalse(ok, r.stdout + r.stderr)
                return r.stdout + r.stderr
        r = subprocess.run([CMAKE, "--build", "b", "--", "-v"], cwd=self.dir, capture_output=True, encoding="utf-8", errors="replace")
        self.assertEqual(r.returncode == 0, ok, r.stdout + r.stderr)
        return r.stdout + r.stderr

    def test_a_change_reaches_the_program_and_the_page_in_the_same_build(self):
        for order in ("devui_add_schema(casa.json)\ndevui_add_bundle(web)\n", "devui_add_bundle(web)\ndevui_add_schema(casa.json)\n"):
            with self.subTest(order):
                shutil.rmtree(self.dir / "b", ignore_errors=True)
                for n in ("casa.js", "casa.d.ts"):
                    (self.dir / "web" / n).unlink(missing_ok=True)
                self.write("casa.json", CASA)
                self.write("main.c", self.MAIN)
                self.lines(order)
                self.build()
                self.build()  # the first may have the folder of the page listed again
                self.assertIn("no work to do", self.build())
                pack = self.dir / "b/devui_bundle_app/bundle.dvu"
                before = pack.read_bytes()
                other = json.loads(json.dumps(CASA))
                other["fields"][2]["name"] = "portao.livre"
                self.write("casa.json", other)
                self.assertIn("aberto", self.build(ok=False))  # the program still names the field: this build, and not the next, says so
                self.write("main.c", self.MAIN.replace("aberto", "livre"))
                self.build()
                self.assertNotEqual(pack.read_bytes(), before)
                self.assertFalse((self.dir / "casa.h").exists())

    def test_a_file_that_comes_out_the_same_compiles_nothing(self):
        self.build()
        self.build()
        self.write("casa.json", json.dumps(CASA, indent=1))  # other bytes, the same schema
        said = self.build()
        self.assertIn("devui_build.py", said)
        self.assertNotIn("main.c", said)
        self.assertNotIn("devui_pack.py", said)
        self.assertIn("no work to do", self.build())

    def test_the_refusal_stops_the_build_and_the_configuration(self):
        self.build()
        bad = json.loads(json.dumps(CASA))
        bad["fields"][1]["type"] = "uint9"
        self.write("casa.json", bad)
        refusal = "casa.json: fields[1] (lampada.intensidade).type: tipo desconhecido"
        self.assertIn(refusal, self.build(ok=False))
        shutil.rmtree(self.dir / "b")
        self.assertIn(refusal, self.build(ok=False))

    def test_a_published_version_is_an_input(self):
        self.build()
        self.write("esquema/casa.v1.json", CASA)
        self.write("casa.json", {**LESS, "version": 2})
        self.build()
        self.assertIn('"1": {', self.read("web/casa.js"))
        (self.dir / "esquema/casa.v1.json").unlink()
        self.build()
        self.assertNotIn('"1": {', self.read("web/casa.js"))

    def test_the_mistakes_of_the_line(self):
        for line, what in [("devui_add_schema(x.json)", "não achei"), ("devui_add_schema(casa.json PAGINA web)", "não conheço PAGINA;web"),
                           ("devui_add_schema(casa.json WEB nada)", "não achei a pasta da página")]:
            shutil.rmtree(self.dir / "b", ignore_errors=True)
            self.lines(line + "\n")
            self.assertIn(what, " ".join(self.build(ok=False).split()))

    def test_an_old_copy_the_compiler_would_take_instead(self):
        self.write("CMakeLists.txt", self.HEAD.replace("STATIC main.c", "STATIC src/main.c") + "target_include_directories(app PUBLIC include)\n"
                   "devui_add_schema(casa.json)\n")
        self.write("src/main.c", self.MAIN)
        self.build()
        for name in ("casa.h", "src/casa.h", "include/casa.h"):  # after a build that passed: it is seen too
            with self.subTest(name):
                copy = self.write(name, "// de antes")
                self.assertIn(f"devui_add_schema: apague {copy.as_posix()}. A", self.build(ok=False))  # the path whole, in one line
                copy.unlink()
                self.build()

    def test_a_page_created_after_the_first_build(self):
        shutil.rmtree(self.dir / "web")
        self.lines("devui_add_schema(casa.json)\n")
        self.build()
        (self.dir / "web").mkdir()
        self.build()
        self.assertTrue((self.dir / "web/casa.js").exists())

    def test_the_clean_takes_what_was_generated_and_the_next_build_brings_it_back(self):
        self.build()
        subprocess.run([CMAKE, "--build", "b", "--target", "clean"], cwd=self.dir, check=True, capture_output=True)
        self.assertTrue((self.dir / "web/index.html").exists())
        self.build()
        self.assertTrue((self.dir / "web/casa.js").exists())


if __name__ == "__main__":
    unittest.main()

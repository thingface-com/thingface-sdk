#!/usr/bin/env python3
"""Tests of tools/check_pio_lock.py (F2 T11.4): the PlatformIO project's pio.pinned, as it is, matches a lock written
the way devui_pio.py writes it; each change of version or source of a package, the platform or the core, a package
more or less, and a section missing are seen failing; the same for the core's Python environment against penv.txt
(R16: each pin out 14 days or more before 15/10/2026).

    python tests/test_check_pio_lock.py"""

import datetime
import os
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import check_pio_lock  # noqa: E402

PINNED = os.path.join(ROOT, "arduino", "platformio", "pio.pinned")
PENV = os.path.join(ROOT, "arduino", "platformio", "penv.txt")
WHEEL = "sha256:12e251cd3ee51e114ab3f12af74196358263a3983253d172b620d13ff9d9804f"  # platformio.ini
ENVS = ("esp32", "esp32c3", "esp32s3")


def section_rows(env):
    """The lines of the project's pio.pinned for env, as a build would write them."""
    rows = check_pio_lock.pinned_section(open(PINNED, encoding="utf-8").read(), env)
    core = rows.pop("core")
    plat = rows.pop("platform")
    pname, pver = plat[0].split()
    return tuple(core[0].split()) + (core[1],), (pname, pver, plat[1]), [(n, v, s) for n, (v, s) in rows.items()]


def penv_rows():
    """The penv of penv.txt, as devui_pio.py lists it: (name, version, "") from the index."""
    return [(k.split(" ", 1)[1], v, s) for k, (v, s) in check_pio_lock.penv_pins(open(PENV, encoding="utf-8").read())
            .items()]


class Lock(unittest.TestCase):
    def setUp(self):
        self.pinned = open(PINNED, encoding="utf-8").read()
        self.penv = open(PENV, encoding="utf-8").read()

    def test_the_projects_pins_are_whole(self):
        # each environment of platformio.ini has its section, with the core, the platform by its release URL, and
        # the Arduino core 3.3.12 of arduino-cli (tools/arduino_build.py)
        for env in ENVS:
            core, plat, pkgs = section_rows(env)
            self.assertEqual(core, ("pioarduino", "6.2.0", WHEEL))
            self.assertEqual(plat[2], "https://github.com/pioarduino/platform-espressif32/releases/download/"
                                      "55.03.312-1/platform-espressif32.zip")
            names = {n: v for n, v, _ in pkgs}
            self.assertTrue(names.get("framework-arduinoespressif32", "").startswith("3.3.12"), names)
            for n, v, s in pkgs:
                self.assertTrue(v and s.startswith("https://"), (env, n, v, s))
        ini = open(os.path.join(ROOT, "arduino", "platformio", "platformio.ini"), encoding="utf-8").read()
        self.assertIn("platform = " + plat[2] + "\n", ini)

    def test_the_same_build_passes(self):
        for env in ENVS:
            text = check_pio_lock.lock_text(*section_rows(env))
            self.assertEqual(check_pio_lock.check(text, self.pinned, env), [], env)
            text = check_pio_lock.lock_text(*section_rows(env), penv_rows())
            self.assertEqual(check_pio_lock.check(text, self.pinned, env, self.penv), [], env)

    def test_penv_pins_are_r16(self):
        # every line of penv.txt is an exact version with its release date on PyPI, 14 days or more before the pin
        # (15/10/2026); neither the core (pinned by its wheel) nor esptool (by tool-esptoolpy) is in it
        pinned_on = datetime.date(2026, 10, 15)
        rows = [ln for ln in self.penv.splitlines() if ln.strip() and not ln.startswith("#")]
        self.assertGreater(len(rows), 40)
        for ln in rows:
            m = re.fullmatch(r"(\S+)==(\S+)  # (\d\d)/(\d\d)/(\d{4})( \(.*\))?", ln)
            self.assertTrue(m, ln)
            out = datetime.date(int(m.group(5)), int(m.group(4)), int(m.group(3)))
            self.assertGreaterEqual((pinned_on - out).days, 14, ln)
        names = {k.split(" ", 1)[1] for k in check_pio_lock.penv_pins(self.penv)}
        self.assertFalse(names & {"pioarduino", "esptool"})
        self.assertIn("uv", names)  # the platform's installer itself
        with self.assertRaises(ValueError):
            check_pio_lock.penv_pins("uv>=0.1.0\n")  # a range is no pin
        with self.assertRaises(ValueError):
            check_pio_lock.penv_pins("uv==0.12.21\nUV==0.12.21\n")

    def test_each_penv_change_fails(self):
        # the control of R16 in the penv: a version swapped (the platform's uv 0.13.1 of 14/10), a distribution more or
        # less, one installed from a file, and the core from another wheel, each stops the build
        args = section_rows("esp32")
        penv = penv_rows()
        i = [n for n, _, _ in penv].index("uv")
        core = args[0]
        cases = {
            "uv 0.13.1": (args, penv[:i] + [("uv", "0.13.1", "")] + penv[i + 1:]),
            "um pacote a mais": (args, penv + [("freertos-gdb", "1.0.4", "")]),
            "um pacote a menos": (args, penv[:i] + penv[i + 1:]),
            "de um arquivo": (args, penv[:i] + [("uv", "0.12.21", "sha256:" + "0" * 64)] + penv[i + 1:]),
            "o core de outra roda": (((core[0], core[1], "sha256:" + "1" * 64),) + args[1:], penv),
            "o core do índice": (((core[0], core[1]),) + args[1:], penv),
        }
        for what, (a, p) in cases.items():
            problems = check_pio_lock.check(check_pio_lock.lock_text(*a, p), self.pinned, "esp32", self.penv)
            self.assertTrue(problems, what)
        # PyYAML and pyyaml are one distribution
        j = [n for n, _, _ in penv].index("pyyaml")
        renamed = penv[:j] + [("PyYAML", penv[j][1], "")] + penv[j + 1:]
        self.assertEqual(check_pio_lock.check(check_pio_lock.lock_text(*args, renamed), self.pinned, "esp32",
                                              self.penv), [])

    def test_each_change_fails(self):
        core, plat, pkgs = section_rows("esp32")
        name, ver, src = pkgs[0]
        cases = {
            "versão de um pacote": (core, plat, [(name, ver + ".1", src)] + pkgs[1:]),
            "origem de um pacote": (core, plat, [(name, ver, src + "x")] + pkgs[1:]),
            "um pacote a mais": (core, plat, pkgs + [("tool-extra", "1.0.0", "https://x/y.zip")]),
            "um pacote a menos": (core, plat, pkgs[1:]),
            "a versão da plataforma": (core, (plat[0], plat[1] + "1", plat[2]), pkgs),
            "a origem da plataforma": (core, (plat[0], plat[1], plat[2].replace("55.03.312-1", "55.03.312")), pkgs),
            "a versão do core": ((core[0], "6.2.1"), plat, pkgs),
        }
        for what, rows in cases.items():
            problems = check_pio_lock.check(check_pio_lock.lock_text(*rows), self.pinned, "esp32")
            self.assertTrue(problems, what)
        # the C3's packages are not the ESP32's (RISC-V toolchain): one env's lock fails against another's section
        text = check_pio_lock.lock_text(*section_rows("esp32c3"))
        self.assertTrue(check_pio_lock.check(text, self.pinned, "esp32"))

    def test_a_missing_section_is_an_error(self):
        with self.assertRaises(ValueError):
            check_pio_lock.check("core pioarduino 6.2.0\n", self.pinned, "esp32c6")

    def test_cli(self):
        with tempfile.TemporaryDirectory() as tmp:
            lock = os.path.join(tmp, "devui-pio.lock")
            open(lock, "w", encoding="utf-8").write(check_pio_lock.lock_text(*section_rows("esp32s3")))
            run = lambda env: subprocess.run([sys.executable, os.path.join(ROOT, "tools", "check_pio_lock.py"), lock,
                                              PINNED, env], capture_output=True, text=True).returncode
            self.assertEqual(run("esp32s3"), 0)
            self.assertEqual(run("esp32c3"), 1)
            self.assertEqual(run("nenhum"), 2)
            # with penv.txt: the lock without the penv's lines fails, with them passes
            cli = [sys.executable, os.path.join(ROOT, "tools", "check_pio_lock.py"), lock, PINNED, "esp32s3", PENV]
            self.assertEqual(subprocess.run(cli, capture_output=True).returncode, 1)
            open(lock, "w", encoding="utf-8").write(check_pio_lock.lock_text(*section_rows("esp32s3"), penv_rows()))
            self.assertEqual(subprocess.run(cli, capture_output=True).returncode, 0)


def devui_pio_sdk_root():
    """sdk_root of arduino/platformio/devui_pio.py, taken from its source (the script itself runs only in SCons)."""
    import ast
    path = os.path.join(ROOT, "arduino", "platformio", "devui_pio.py")
    tree = ast.parse(open(path, encoding="utf-8").read(), path)
    keep = [n for n in tree.body if (isinstance(n, ast.FunctionDef) and n.name == "sdk_root")
            or (isinstance(n, ast.Assign) and any(getattr(t, "id", "") == "PROJECT_SHAPES" for t in n.targets))]
    scope = {"os": os}
    exec(compile(ast.Module(body=keep, type_ignores=[]), path, "exec"), scope)
    return scope["sdk_root"]


class SdkRoot(unittest.TestCase):
    """devui_pio.py finds the SDK from the project's folder (F2 T16.2), only at the SDK's own project paths."""

    def setUp(self):
        self.sdk_root = devui_pio_sdk_root()
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def tree(self, *dirs):
        """An SDK's marks (tools/pack_arduino.py, arduino/platformio/devui_pio.py) under each dir, relative to tmp."""
        for d in dirs:
            for f in (("tools", "pack_arduino.py"), ("arduino", "platformio", "devui_pio.py")):
                p = os.path.join(self.tmp.name, d, *f)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                open(p, "w").close()

    def at(self, *parts):
        p = os.path.join(self.tmp.name, *parts)
        os.makedirs(p, exist_ok=True)
        return p

    def test_the_repositorys_projects(self):
        self.assertEqual(self.sdk_root(os.path.join(ROOT, "arduino", "platformio")), os.path.normpath(ROOT))
        self.assertEqual(self.sdk_root(os.path.join(ROOT, "adapters", "espui", "platformio")), os.path.normpath(ROOT))

    def test_another_sdk_above_is_not_taken(self):
        # an SDK checkout with a user's project somewhere below it: the search must not climb to it
        self.tree("sdk")
        for project in (self.at("sdk", "meu", "projeto"), self.at("sdk", "examples", "x", "platformio"),
                        self.at("sdk", "adapters", "espui", "outro"), self.at("sdk", "adapters", "platformio")):
            with self.assertRaises(RuntimeError, msg=project):
                self.sdk_root(project)

    def test_no_sdk_up_to_the_disk(self):
        for project in (self.at("x", "arduino", "platformio"), self.at("adapters", "espui", "platformio"),
                        os.path.abspath(os.sep)):
            with self.assertRaises(RuntimeError, msg=project):
                self.sdk_root(project)

    def test_a_tree_with_the_marks(self):
        self.tree("sdk")
        sdk = os.path.join(self.tmp.name, "sdk")
        self.assertEqual(self.sdk_root(self.at("sdk", "arduino", "platformio")), sdk)
        self.assertEqual(self.sdk_root(self.at("sdk", "adapters", "outro", "platformio")), sdk)


if __name__ == "__main__":
    unittest.main(verbosity=1)

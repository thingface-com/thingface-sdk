#!/usr/bin/env python3
"""Tests of the packer's room per target against the build (decision of 15/10, DP29 of the F2; scope §6.10):
tools/check_app_room.py at its edges on every target (a firmware that leaves exactly the room passes, one byte bigger
fails), the CI's targets all measured, ci_idf_led.sh running the check on each build (and run for real with an idf.py
of its own: the throwaway CA of 619 B, the check only on the CI's inputs), and devui_add_bundle passing
the IDF_TARGET to the packer (a real cmake build: the C6's and the C3's warnings in IDF builds for them, none for the
S3, and none with no IDF_TARGET, as in the host's build of tests/CMakeLists.txt).

    python tests/test_app_room.py        (cmake on the PATH or in $CMAKE, and a C compiler, for the last one)"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import check_app_room  # noqa: E402
import devui_pack  # noqa: E402

TOOL = os.path.join(ROOT, "tools", "check_app_room.py")


class AppRoom(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def firmware(self, size, marker=b"devui.1"):
        p = os.path.join(self.tmp.name, "devui_led.bin")
        with open(p, "wb") as f:
            f.write(marker + bytes(size - len(marker)))
        return p

    def run_tool(self, *args):
        env = dict(os.environ, PYTHONIOENCODING="utf-8")
        return subprocess.run([sys.executable, TOOL, *args], env=env, capture_output=True, text=True,
                              encoding="utf-8")

    def test_edges_on_every_target(self):
        # the room the packer assumes, left exactly, passes; one byte less fails, on each chip with its own number
        for t, room in devui_pack.DEFAULT_TABLE_ROOM.items():
            exact = devui_pack.DEFAULT_APP_SIZE - room
            self.assertEqual(check_app_room.main([t, self.firmware(exact)]), 0, t)
            self.assertEqual(check_app_room.main([t, self.firmware(exact + 1)]), 1, t)
        self.assertEqual(devui_pack.DEFAULT_APP_SIZE, 0x100000)  # the factory app of the IDF's default table

    def test_cli_says_why(self):
        t, room = "esp32c3", devui_pack.DEFAULT_TABLE_ROOM["esp32c3"]
        r = self.run_tool(t, self.firmware(devui_pack.DEFAULT_APP_SIZE - room + 7))
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("REPROVADO, o exemplo cresceu 7 B", r.stdout)
        r = self.run_tool(t, self.firmware(devui_pack.DEFAULT_APP_SIZE - room - 5))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("ok, 5 B de folga", r.stdout)

    def test_refuses_what_it_cannot_judge(self):
        # a target with no room measured, and a file that is not a devui firmware (a check that read the wrong file
        # proves nothing)
        self.assertEqual(check_app_room.main(["esp32h2", self.firmware(1000)]), 2)
        self.assertEqual(check_app_room.main(["esp32", self.firmware(1000, marker=b"outro")]), 1)
        self.assertEqual(check_app_room.main(["esp32"]), 2)

    def test_every_ci_target_is_measured(self):
        # a chip that joins the CI's targets without its room measured fails here, and so does a room left behind (the
        # targets are the workflow's TF_IDF_TARGETS, which the hub's verification builds; DP2, 24/10)
        # (the public tree carries no workflows: there, there is no list to compare with)
        workflow = os.path.join(ROOT, ".github", "workflows", "verificar.yml")
        if not os.path.exists(workflow):
            self.skipTest("no .github/workflows in this tree")
        with open(workflow, encoding="utf-8") as f:
            m = re.search(r'^\s*TF_IDF_TARGETS: "([^"]*)"$', f.read(), re.M)
        self.assertIsNotNone(m)
        ci = set(m.group(1).split())
        self.assertEqual(ci, set(devui_pack.DEFAULT_TABLE_ROOM))

    def test_ci_runs_the_check_on_each_build(self):
        with open(os.path.join(ROOT, "tools", "ci_idf_led.sh"), encoding="utf-8") as f:
            sh = f.read()
        self.assertIn('    python "$root/tools/check_app_room.py" "$target" "build/$target/devui_led.bin"\n', sh)

    def test_ci_script_checks_only_on_its_own_inputs(self):
        # tools/ci_idf_led.sh run for real, over a copy of the tools, with an idf.py of its own that writes a firmware
        # of a chosen size: the throwaway CA always has the 619 B the rooms were measured with (one of 623 B made the
        # ESP32 and the C6 16 B bigger, and the check failed one run in five); the check runs on the CI's inputs,
        # written now or by an earlier run, and fails one byte below the room; a local CA or Wi-Fi skips it, saying so
        bash, openssl = shutil.which("bash"), shutil.which("openssl")
        if os.name == "nt" or not bash or not openssl:
            self.skipTest("sem bash e openssl de um Linux")
        root = os.path.join(self.tmp.name, "sdk")
        os.makedirs(os.path.join(root, "tools"))
        os.makedirs(os.path.join(root, "examples", "led", "main"))
        for t in ("ci_idf_led.sh", "check_app_room.py", "check_test_hooks.py", "devui_pack.py"):
            shutil.copy(os.path.join(ROOT, "tools", t), os.path.join(root, "tools", t))
        # the script also compares the image tools/check_rust_image.py writes from the ELF with the IDF's .bin;
        # the fake idf.py below writes no ELF, so that check gets a stand-in here (it has its own test)
        os.makedirs(os.path.join(root, "tests"))
        with open(os.path.join(root, "tests", "test_check_rust_image.py"), "w", encoding="utf-8", newline="\n") as f:
            f.write("import sys\nsys.exit(0)\n")
        fake = os.path.join(self.tmp.name, "bin")
        os.makedirs(fake)
        with open(os.path.join(fake, "idf.py"), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"#!{sys.executable}\n"
                    "import os, sys\n"
                    "if sys.argv[1:] == ['--version']:\n"
                    "    print('ESP-IDF v5.5.5'); sys.exit(0)\n"
                    "d = sys.argv[sys.argv.index('-B') + 1]\n"
                    "t = [a for a in sys.argv if a.startswith('IDF_TARGET=')][0].split('=')[1]\n"
                    "os.makedirs(d, exist_ok=True)\n"
                    "fw = b'devui.1' + bytes(int(os.environ['FAKE_BIN_SIZE']) - 7)\n"
                    "for n in ('devui_led.bin', 'devui_led.elf'):\n"
                    "    open(os.path.join(d, n), 'wb').write(fw)\n"
                    "open('dependencies.lock.' + t, 'w').write('fake\\n')\n")
        with open(os.path.join(fake, "python"), "w", encoding="utf-8", newline="\n") as f:
            f.write(f'#!/bin/sh\nexec "{sys.executable}" "$@"\n')
        for n in ("idf.py", "python"):
            os.chmod(os.path.join(fake, n), 0o755)
        led = os.path.join(root, "examples", "led")
        exact = devui_pack.DEFAULT_APP_SIZE - devui_pack.DEFAULT_TABLE_ROOM["esp32"]

        def run(size):
            env = dict(os.environ, PATH=fake + os.pathsep + os.environ["PATH"], FAKE_BIN_SIZE=str(size),
                       PYTHONIOENCODING="utf-8")
            env.pop("IDF_PATH", None)
            r = subprocess.run([bash, os.path.join(root, "tools", "ci_idf_led.sh"), "esp32"], env=env,
                               capture_output=True, text=True, encoding="utf-8", errors="replace")
            return r.returncode, r.stdout + r.stderr

        rc, out = run(exact)
        self.assertEqual(rc, 0, out)
        self.assertIn("main/ca.pem descartável gerado (619 B)", out)
        self.assertIn("esp32: devui_led.bin", out)
        self.assertIn("ok, 0 B de folga", out)
        self.assertEqual(os.path.getsize(os.path.join(led, "main", "ca.pem")), 619)
        # the inputs of the earlier run are still the CI's: the check runs, and a byte less of room fails
        rc, out = run(exact + 1)
        self.assertEqual(rc, 1, out)
        self.assertNotIn("descartável gerado", out)
        self.assertIn("REPROVADO", out)
        # a local CA, or a local Wi-Fi: the firmware's size is no longer the measured one, the check is skipped
        with open(os.path.join(led, "main", "ca.pem"), "a", encoding="ascii") as f:
            f.write("\n")
        rc, out = run(exact + 1)
        self.assertEqual(rc, 0, out)
        self.assertIn("sobra do app não conferida", out)
        # another CA of the same 619 B (a subject of the same length)
        ca = os.path.join(led, "main", "ca.pem")
        for _ in range(100):
            subprocess.run([openssl, "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                            "-nodes", "-days", "1", "-subj", "/CN=thingface CI throwaway CB", "-keyout",
                            os.path.join(self.tmp.name, "k.pem"), "-out", ca], capture_output=True, check=True)
            if os.path.getsize(ca) == 619:
                break
        self.assertEqual(os.path.getsize(ca), 619)
        rc, out = run(exact + 1)
        self.assertEqual(rc, 0, out)
        self.assertIn("sobra do app não conferida", out)
        os.remove(ca)
        self.assertEqual(run(exact)[0], 0)  # a new throwaway CA
        with open(os.path.join(led, "sdkconfig.local"), "a", encoding="ascii") as f:
            f.write("CONFIG_EXAMPLE_GATEWAY_PORT=8443\n")
        rc, out = run(exact + 1)
        self.assertEqual(rc, 0, out)
        self.assertIn("sobra do app não conferida", out)

    def test_cmake_passes_the_idf_target(self):
        cmake = os.environ.get("CMAKE") or shutil.which("cmake")
        if not cmake:
            self.skipTest("sem cmake")
        proj = os.path.join(self.tmp.name, "proj")
        os.makedirs(os.path.join(proj, "web"))
        with open(os.path.join(proj, "web", "index.html"), "w", encoding="utf-8") as f:
            f.write("<p>ok</p>")
        with open(os.path.join(proj, "lib.c"), "w", encoding="utf-8") as f:
            f.write("int devui_room_test;\n")
        sdk = ROOT.replace("\\", "/")
        with open(os.path.join(proj, "CMakeLists.txt"), "w", encoding="utf-8") as f:
            f.write("cmake_minimum_required(VERSION 3.16)\nproject(room C)\n"
                    f'include("{sdk}/cmake/DevuiBundle.cmake")\n'
                    "add_library(room STATIC lib.c)\ndevui_add_bundle(room web)\n")
        env = dict(os.environ, PYTHONIOENCODING="utf-8")

        def build(target):
            b = os.path.join(self.tmp.name, f"build-{target}")
            define = [f"-DIDF_TARGET={target}"] if target else []
            r = subprocess.run([cmake, "-S", proj, "-B", b, *define], env=env, capture_output=True, text=True,
                               encoding="utf-8", errors="replace")
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r = subprocess.run([cmake, "--build", b], env=env, capture_output=True, text=True, encoding="utf-8",
                               errors="replace")
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            return r.stdout + r.stderr

        out = build("esp32c6")
        self.assertIn("devui pack: aviso:", out)
        self.assertIn("ESP32-C6", out)
        self.assertNotIn("sem o alvo", out)
        # the C3 too since 11/11 (decision of 11/11: the example does not fit its default table either)
        out = build("esp32c3")
        self.assertIn("devui pack: aviso:", out)
        self.assertIn("ESP32-C3", out)
        self.assertNotIn("devui pack: aviso:", build("esp32s3"))
        # no IDF_TARGET (a host build, or a caller of devui_add_bundle outside the IDF): no --target, and the room
        # where the example fits counts, so a small UI packs in silence
        out = build(None)
        self.assertIn("devui pack", out)
        self.assertNotIn("devui pack: aviso:", out)


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""Tests of tools/devui_pack.py (T5.1, F1 T2.15): determinism (in one process and across processes, P27), a changed
byte changes the hash, round trip of the content, every path and extension rule of spec §13a seen refusing, and the
cloud's ceilings (4 MiB decompressed, 512 KiB container) refused on the PC, the same numbers as the server's."""

import base64
import gzip
import hashlib
import inspect
import io
import json
import os
import random
import re
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import devui_pack  # noqa: E402

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools", "devui_pack.py")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# the SDK's partition table, which the size warning must name (F2 T3.2)
SDK_TABLE = "ports/esp-idf/devui/partitions.csv"


def sibling_file(repo, env, rel):
    """A file of a sibling repository: the folder in the environment variable env, or a folder named repo beside some
    parent of the SDK; None when it is not there."""
    cands = [os.environ[env]] if os.environ.get(env) else []
    d = ROOT
    while os.path.dirname(d) != d:
        cands.append(os.path.join(os.path.dirname(d), repo))
        d = os.path.dirname(d)
    for c in cands:
        p = os.path.join(c, *rel.split("/"))
        if os.path.isfile(p):
            with open(p, encoding="utf-8") as f:
                return f.read()
    return None


# The server's rules of the bundle (spec §13a). They were in thingface-server src/bundle.rs until the Rust shutdown
# (T13.6); now the C# has them (thingface-server-cs src/ThingFace.Formats/Dvu1.cs: the ceilings, content_type and
# absolute_ref) and the hub keeps the frozen vectors the C# passes (thingface-hub docs/vectors/dvu1.json).
CS_DVU1 = ("thingface-server-cs", "THINGFACE_SERVER_CS_DIR", "src/ThingFace.Formats/Dvu1.cs")
CS_PUBLISH = ("thingface-server-cs", "THINGFACE_SERVER_CS_DIR", "src/ThingFace.Desenvolvedor/Publicacao/Publish.cs")
HUB_DVU1 = ("thingface-hub", "THINGFACE_HUB_DIR", "docs/vectors/dvu1.json")


def write(root, rel, data):
    p = os.path.join(root, *rel.split("/"))
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f:
        f.write(data)


def parse(container):
    """An independent reader of the layout of spec §13a."""
    assert container[:4] == b"DVU1"
    count = int.from_bytes(container[4:6], "little")
    assert container[6:8] == b"\x00\x00"
    at, entries = 8, []
    for _ in range(count):
        n = container[at]
        path = container[at + 1:at + 1 + n].decode()
        at += 1 + n
        off, gzl, rawl = (int.from_bytes(container[at + 4 * k:at + 4 * k + 4], "little") for k in range(3))
        at += 12
        entries.append((path, off, gzl, rawl))
    data = container[at:]
    return {p: gzip.decompress(data[o:o + g]) for p, o, g, r in entries}, entries


class Pack(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.web = os.path.join(self.tmp.name, "web")
        write(self.web, "index.html", b"<!doctype html><p>LED</p>")
        write(self.web, "app.js", b"console.log(1)")
        write(self.web, "img/logo.svg", b"<svg/>")

    def tearDown(self):
        self.tmp.cleanup()

    def test_deterministic_and_sorted(self):
        a, _ = devui_pack.pack(self.web)
        time.sleep(1.1)  # a gzip stamped with the current second would change here (seen with mtime=None)
        b, _ = devui_pack.pack(self.web)
        self.assertEqual(hashlib.sha256(a).digest(), hashlib.sha256(b).digest())
        files, entries = parse(a)
        self.assertEqual([e[0] for e in entries], ["app.js", "img/logo.svg", "index.html"])
        self.assertEqual(files["index.html"], b"<!doctype html><p>LED</p>")
        for name, _off, _gzl, rawl in entries:
            self.assertEqual(len(files[name]), rawl)

    def test_round_trip_sizes(self):
        c, _ = devui_pack.pack(self.web)
        files, entries = parse(c)
        for path, _, _, rawl in entries:
            self.assertEqual(len(files[path]), rawl)

    def test_one_byte_changes_the_hash(self):
        a, _ = devui_pack.pack(self.web)
        write(self.web, "app.js", b"console.log(2)")
        b, _ = devui_pack.pack(self.web)
        self.assertNotEqual(hashlib.sha256(a).digest(), hashlib.sha256(b).digest())

    def test_manifest_is_canonical(self):
        c, files = devui_pack.pack(self.web)
        m = devui_pack.manifest(c, "lampada", "1.2.3", len(files))
        self.assertEqual(
            m,
            ('{"container_sha256":"%s","deflate":"%s","files":3,"format":"DVU1","product":"lampada","protocol":"1",'
             '"version":"1.2.3"}' % (hashlib.sha256(c).hexdigest(), devui_pack.deflate_name())).encode(),
        )

    def test_manifest_with_the_security_version(self):
        # F3 T4.4 (devui.1 spec, thingface-hub §13a): "security_version" in its place among the sorted keys, only when asked
        c, files = devui_pack.pack(self.web)
        m = devui_pack.manifest(c, "lampada", "1.2.3", len(files), 5)
        self.assertEqual(
            m,
            ('{"container_sha256":"%s","deflate":"%s","files":3,"format":"DVU1","product":"lampada","protocol":"1",'
             '"security_version":5,"version":"1.2.3"}' % (hashlib.sha256(c).hexdigest(), devui_pack.deflate_name())
             ).encode(),
        )
        self.assertEqual(devui_pack.manifest(c, "lampada", "1.2.3", len(files)),
                         devui_pack.manifest(c, "lampada", "1.2.3", len(files), None))
        for bad in (-1, 2**32):
            with self.assertRaises(devui_pack.PackError):
                devui_pack.manifest(c, "lampada", "1.2.3", len(files), bad)
        out = os.path.join(self.tmp.name, "out")
        self.assertEqual(devui_pack.main([self.web, out, "--security-version", "9"]), 0)
        with open(os.path.join(out, "bundle.manifest.json"), "rb") as f:
            self.assertEqual(json.loads(f.read())["security_version"], 9)
        with self.assertRaises(SystemExit):
            devui_pack.main([self.web, out, "--security-version", "4294967296"])

    def test_size_warnings(self):
        # per target (decision of 15/10, DP29): at the room measured for the chip, nothing; one byte more, the warning
        for t, room in devui_pack.DEFAULT_TABLE_ROOM.items():
            if room < 0:
                continue  # the C3 and the C6: test_c3_and_c6_always_warn
            self.assertEqual(devui_pack.warnings(room, t), [], t)
            w = devui_pack.warnings(room + 1, t)
            self.assertEqual(len(w), 1, t)
            self.assertIn("tabela de partições padrão", w[0])
            self.assertIn(f"acima dos {room} B", w[0])
            self.assertIn(f"no {devui_pack.TARGET_NAMES[t]} ", w[0])
            self.assertIn(devui_pack.DEFAULT_TABLE_ROOM_MEASURED, w[0])
            self.assertNotIn("menor limiar", w[0])
        # above the container ceiling it is no longer a warning: the pack refuses (test_container_ceiling)
        self.assertEqual(len(devui_pack.warnings(devui_pack.MAX_CONTAINER + 1, "esp32")), 1)

    def test_rooms_differ_per_target(self):
        # the warning reads the target's own room, not one number for all: a size between two rooms warns on one chip
        # and not on the other
        rooms = sorted((r, t) for t, r in devui_pack.DEFAULT_TABLE_ROOM.items() if r >= 0)
        (low, t_low), (high, t_high) = rooms[0], rooms[-1]
        self.assertLess(low, high)
        self.assertEqual(len(devui_pack.warnings(low + 1, t_low)), 1)
        self.assertEqual(devui_pack.warnings(low + 1, t_high), [])

    def test_c3_and_c6_always_warn(self):
        # the LED example alone does not fit the 1 MB app on the C6, nor on the C3 since 11/11 (decision of 11/11: the
        # C3 takes the SDK's table, as the C6): any container warns on those chips, and says so
        for t in ("esp32c3", "esp32c6"):
            self.assertLess(devui_pack.DEFAULT_TABLE_ROOM[t], 0, t)
            for size in (0, 1, 100_000):
                w = devui_pack.warnings(size, t)
                self.assertEqual(len(w), 1, t)
                self.assertIn("não cabe", w[0])
                self.assertIn(devui_pack.TARGET_NAMES[t], w[0])
                self.assertIn(f"faltam {-devui_pack.DEFAULT_TABLE_ROOM[t]} B", w[0])
                self.assertIn(SDK_TABLE, w[0])
                self.assertNotIn("menor limiar", w[0])

    def test_no_target_takes_the_smallest_room_that_fits(self):
        # with no target, or one never measured, the smallest room among the chips where the example fits the default
        # table (the S3's since 11/11): the C3's and the C6's are negative, and a warning on every UI, in the host's
        # tests and by hand, is noise
        fits = {t: r for t, r in devui_pack.DEFAULT_TABLE_ROOM.items() if r >= 0}
        chip, room = min(fits.items(), key=lambda kv: kv[1])
        self.assertEqual((chip, room), ("esp32s3", devui_pack.DEFAULT_TABLE_ROOM["esp32s3"]))
        for t in ("esp32c3", "esp32c6"):  # in the table, and left out here
            self.assertLess(devui_pack.DEFAULT_TABLE_ROOM[t], 0, t)
        self.assertEqual(devui_pack.table_room(None), (chip, room))
        self.assertEqual(devui_pack.table_room("esp32h2"), (chip, room))
        for t, w_prefix in ((None, "sem o alvo (--target)"), ("esp32h2", "o alvo esp32h2 não foi medido")):
            for size in (0, 1, room):
                self.assertEqual(devui_pack.warnings(size, t), [], (t, size))
            w = devui_pack.warnings(room + 1, t)
            self.assertEqual(len(w), 1)
            self.assertTrue(w[0].startswith(w_prefix + ", vale o menor limiar entre os alvos em que o exemplo cabe "
                                            "na tabela padrão, o do ESP32-S3 (no ESP32-C3 e no ESP32-C6, o exemplo nem "
                                            "cabe nela): "
                                            f"contêiner de {room + 1} B, acima dos {room} B"), w[0])
            self.assertIn(SDK_TABLE, w[0])
        # every measured target is a chip of the table, with a name for the warning
        self.assertEqual(set(devui_pack.TARGET_NAMES), set(devui_pack.DEFAULT_TABLE_ROOM))

    def test_size_warning_names_the_sdk_table(self):
        # F2 T3.2: above the room of the default table, the warning says which table holds the bundle (the SDK's, a
        # file that exists) and where to set it; at the room, nothing
        room = devui_pack.DEFAULT_TABLE_ROOM["esp32s3"]
        self.assertEqual(devui_pack.warnings(room, "esp32s3"), [])
        w = devui_pack.warnings(room + 1, "esp32s3")
        self.assertEqual(len(w), 1)
        self.assertIn(SDK_TABLE, w[0])
        self.assertIn("CONFIG_PARTITION_TABLE_CUSTOM_FILENAME", w[0])
        self.assertTrue(os.path.isfile(os.path.join(ROOT, *SDK_TABLE.split("/"))), SDK_TABLE)
        # every setting the table needs is in the warning, as the example it cites sets it: the custom table on and a
        # flash of 4 MB (with the IDF's default of 2 MB the build refuses the table)
        with open(os.path.join(ROOT, "examples", "led", "sdkconfig.defaults"), encoding="utf-8") as f:
            led = f.read().splitlines()
        for s in ("CONFIG_PARTITION_TABLE_CUSTOM=y", "CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y"):
            self.assertIn(s, w[0])
            self.assertIn(s, led)

    def test_cli_warns_above_the_default_table_room(self):
        # the warning reaches the build's output: devui_add_bundle runs this CLI with the IDF_TARGET, which writes it
        # to stderr and still packs (exit 0); a small UI gets no warning on a chip where the example fits
        env = dict(os.environ, PYTHONIOENCODING="utf-8")
        out = os.path.join(self.tmp.name, "out")

        def run(*extra):
            r = subprocess.run([sys.executable, TOOL, self.web, out, *extra], env=env, capture_output=True,
                               text=True, encoding="utf-8")
            self.assertEqual(r.returncode, 0, r.stderr)
            return r.stderr

        room = devui_pack.DEFAULT_TABLE_ROOM["esp32s3"]
        self.assertNotIn("aviso", run("--target", "esp32s3"))
        # the C6 and, since 11/11, the C3 warn even for this small UI; with no target, or an IDF chip never measured,
        # the S3's room counts, so nothing (decision of 15/10, DP29: a negative room would warn on every UI)
        self.assertIn("não cabe", run("--target", "esp32c6"))
        self.assertIn("não cabe", run("--target", "esp32c3"))
        self.assertNotIn("aviso", run())
        self.assertNotIn("aviso", run("--target", "esp32h2"))
        # incompressible: the container passes the S3's room
        write(self.web, "noise.wasm", random.Random(32).randbytes(room + 1))
        err = run("--target", "esp32s3")
        self.assertGreater(os.path.getsize(os.path.join(out, "bundle.dvu")), room)
        self.assertIn("devui pack: aviso:", err)
        self.assertIn("ESP32-S3", err)
        self.assertIn(SDK_TABLE, err)
        self.assertIn("sem o alvo (--target)", run())

    def test_cli_refuses_a_target_that_is_not_an_idf_target(self):
        # another spelling of a chip (the warning would fall back to the S3's room in silence): exit code 2, the reason,
        # nothing written; the IDF's names, measured or not, pack
        env = dict(os.environ, PYTHONIOENCODING="utf-8")
        for bad in ("ESP32-S3", "esp32-s3", "s3", "Esp32", ""):
            out = os.path.join(self.tmp.name, "out-bad")
            r = subprocess.run([sys.executable, TOOL, self.web, out, "--target", bad], env=env, capture_output=True,
                               text=True, encoding="utf-8")
            self.assertEqual(r.returncode, 2, bad)
            self.assertIn(f"{bad!r} não é um IDF_TARGET", r.stderr)
            self.assertFalse(os.path.exists(out), bad)
        for good in ("esp32", "esp32s3", "esp32c61", "esp32h2", "linux"):
            self.assertEqual(devui_pack.idf_target(good), good)

    def test_raw_total_ceiling_sums_every_file(self):
        # two files that sum exactly the server's ceiling pass; one byte more, in a third file, is refused: the sum is
        # what counts, and no file alone comes near 4 MiB
        have = sum(os.path.getsize(f) for _, f in devui_pack.collect(self.web))  # setUp's three files
        half = (devui_pack.MAX_RAW_TOTAL - have) // 2
        write(self.web, "a.txt", b"a" * half)
        write(self.web, "b.txt", b"b" * (devui_pack.MAX_RAW_TOTAL - have - half))
        _, files = devui_pack.pack(self.web)
        self.assertEqual(sum(r for _, r, _ in files), devui_pack.MAX_RAW_TOTAL)
        write(self.web, "c.txt", b"c")
        with self.assertRaises(devui_pack.PackError) as e:
            devui_pack.pack(self.web)
        self.assertIn(str(devui_pack.MAX_RAW_TOTAL + 1), str(e.exception))

    def test_container_ceiling(self):
        devui_pack.check_container(devui_pack.MAX_CONTAINER)  # the exact ceiling passes, as in the server (> refuses)
        with self.assertRaises(devui_pack.PackError):
            devui_pack.check_container(devui_pack.MAX_CONTAINER + 1)
        # incompressible content: 500,000 B fit in the container; 600,000 B do not, though far below 4 MiB raw
        rnd = random.Random(27)
        write(self.web, "noise.wasm", rnd.randbytes(500_000))
        c, _ = devui_pack.pack(self.web)
        self.assertLessEqual(len(c), devui_pack.MAX_CONTAINER)
        write(self.web, "noise.wasm", rnd.randbytes(600_000))
        with self.assertRaises(devui_pack.PackError) as e:
            devui_pack.pack(self.web)
        self.assertIn(str(devui_pack.MAX_CONTAINER), str(e.exception))

    def test_five_mb_of_zeros_refused_on_the_pc(self):
        # the control of T2.15: the gzip bomb of the server's test (5 MiB of zeros compress to a few KB). Refused here,
        # before any output. With the check off on purpose, the container comes out small and only its size table says
        # 5 MiB: the server is the one left to refuse it (seen end to end with the server's binary, T2.15)
        zeros = os.path.join(self.tmp.name, "zeros")
        write(zeros, "index.html", bytes(5 * 1024 * 1024))
        with self.assertRaises(devui_pack.PackError) as e:
            devui_pack.pack(zeros)
        self.assertIn(str(devui_pack.MAX_RAW_TOTAL), str(e.exception))
        out = os.path.join(self.tmp.name, "out")
        self.assertEqual(devui_pack.main([zeros, out]), 2)
        self.assertFalse(os.path.exists(os.path.join(out, "bundle.dvu")))
        c, files = devui_pack.pack(zeros, check_ceilings=False)
        self.assertLess(len(c), 64 * 1024)
        self.assertEqual(files, [("index.html", 5 * 1024 * 1024, len(c) - (8 + 1 + 10 + 12))])
        self.assertEqual(devui_pack.main([zeros, out, "--skip-ceilings"]), 0)
        self.assertEqual(open(os.path.join(out, "bundle.dvu"), "rb").read(), c)

    def test_raw_total_refused_before_compressing(self):
        # a big folder is refused by the sizes on disk, without a single gzip
        write(self.web, "big.txt", bytes(devui_pack.MAX_RAW_TOTAL))
        with mock.patch.object(devui_pack.zlib, "compressobj", side_effect=AssertionError("comprimiu antes de recusar")):
            with self.assertRaises(devui_pack.PackError):
                devui_pack.pack(self.web)

    def test_raw_total_checked_again_on_what_was_read(self):
        # a file that grew between the sizes on disk and the read: the sum of what was read is checked too
        write(self.web, "big.txt", bytes(devui_pack.MAX_RAW_TOTAL))
        with mock.patch.object(devui_pack.os.path, "getsize", return_value=0):
            with self.assertRaises(devui_pack.PackError):
                devui_pack.pack(self.web)

    def test_same_hash_in_two_processes(self):
        # P27: the same folder gives the same container in two runs of the CLI on this machine, each with its own
        # string hash seed (nothing may depend on the order of a set or a dict built from the paths)
        for i in range(12):
            write(self.web, f"d{i}/f{i}.css", b"p{color:red}" * i)
        outs = []
        for seed in ("1", "2"):
            out = os.path.join(self.tmp.name, "out" + seed)
            env = dict(os.environ, PYTHONHASHSEED=seed)
            r = subprocess.run([sys.executable, TOOL, self.web, out], env=env, capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            outs.append([open(os.path.join(out, n), "rb").read() for n in ("bundle.dvu", "bundle.manifest.json")])
        self.assertEqual(outs[0], outs[1])
        self.assertIn(b'"deflate":"%s"' % devui_pack.deflate_name().encode(), outs[0][1])

    def test_gzip_header_is_fixed(self):
        # P27: the 10 bytes of each gzip header are the same on every Python (3.12 let zlib write OS = 3 on Linux,
        # 3.13 writes 255); what is left to vary is the deflate stream, which the manifest's "deflate" names. The
        # stream is zlib's level 9, the same gzip.compress makes here
        write(self.web, "big.txt", b"".join(b"linha %d\n" % i for i in range(5000)))
        c, _ = devui_pack.pack(self.web)
        files, entries = parse(c)
        data = c[len(c) - sum(e[2] for e in entries):]
        for path, off, gzl, _ in entries:
            with self.subTest(path=path):
                gz = data[off:off + gzl]
                self.assertEqual(gz[:10], bytes.fromhex("1f8b08000000000002ff"))
                ref = gzip.compress(files[path], compresslevel=9, mtime=0)
                self.assertEqual(gz[:9] + gz[10:], ref[:9] + ref[10:])

    def test_deflate_names_the_compressor(self):
        import zlib

        ng = getattr(zlib, "ZLIBNG_VERSION", None)
        self.assertEqual(devui_pack.deflate_name(), f"zlib-ng {ng}" if ng else f"zlib {zlib.ZLIB_VERSION}")
        # both libraries on any machine: the CI's Python has zlib, the Windows one zlib-ng
        with mock.patch.object(devui_pack.zlib, "ZLIBNG_VERSION", "2.2.4", create=True):
            self.assertEqual(devui_pack.deflate_name(), "zlib-ng 2.2.4")
        with mock.patch.object(devui_pack.zlib, "ZLIBNG_VERSION", None, create=True):
            self.assertEqual(devui_pack.deflate_name(), f"zlib {zlib.ZLIB_VERSION}")

    def test_ceilings_are_the_specs(self):
        # spec §13a: 512 KiB of container and 4 MiB unpacked. Pinned here because the CI cannot read the server's
        # private source; test_ceilings_match_the_server still compares both when the server is beside the SDK
        self.assertEqual(devui_pack.MAX_CONTAINER, 512 * 1024)
        self.assertEqual(devui_pack.MAX_RAW_TOTAL, 4 * 1024 * 1024)
        # F3 T4.5: a signed publication of the CLI, up to the Fabricante's 4 MiB (16 MiB decompressed)
        self.assertEqual(devui_pack.MAX_SIGNED_CONTAINER, 4 * 1024 * 1024)
        self.assertEqual(devui_pack.MAX_SIGNED_RAW_TOTAL, 16 * 1024 * 1024)

    def test_ceilings_match_the_server(self):
        # one place for the numbers would be the server's source; the repos are separate, so this reads it when it is
        # beside the SDK (this machine, its worktrees) and compares, and says so when it is not there. The C#'s Dvu1.cs
        # since the Rust shutdown (T13.6), and the hub's frozen vectors for the ceilings they carry.
        src = sibling_file(*CS_DVU1)
        if src is None:
            self.skipTest("thingface-server-cs/src/ThingFace.Formats/Dvu1.cs não encontrado "
                          "(THINGFACE_SERVER_CS_DIR ou pasta irmã)")
        consts = {}
        for name, expr in re.findall(r"public const (?:int|long) (\w+) = ([0-9_ *]+);", src):
            value = 1
            for factor in expr.split("*"):
                value *= int(factor.strip().replace("_", ""))
            consts[re.sub(r"(?<!^)(?=[A-Z])", "_", name).upper()] = value  # MaxSignedRawTotal -> MAX_SIGNED_RAW_TOTAL
        for name in ("MAX_FILES", "MAX_PATH", "MAX_CONTAINER", "MAX_RAW_TOTAL", "MAX_SIGNED_CONTAINER",
                     "MAX_SIGNED_RAW_TOTAL"):
            with self.subTest(name=name):
                self.assertEqual(getattr(devui_pack, name, None), consts[name])
        body = src[src.index("public static string? ContentType"):src.index("public static BundleError? CheckPath")]
        self.assertEqual(devui_pack.EXTENSIONS, set(re.findall(r'"([a-z0-9]+)"\s*(?:or|=>)', body)))
        vec = sibling_file(*HUB_DVU1)
        if vec is None:
            self.skipTest("thingface-hub/docs/vectors/dvu1.json não encontrado (THINGFACE_HUB_DIR ou pasta irmã)")
        vec = json.loads(vec)
        for name in ("max_files", "max_path", "max_container", "max_signed_container"):
            with self.subTest(vector=name):
                self.assertEqual(getattr(devui_pack, name.upper()), vec[name])
        self.assertEqual(devui_pack.GZIP_HEADER.hex(), vec["gzip_header"])
        for case in vec["content_type"]:
            ext = case["path"].rsplit(".", 1)[-1].lower() if "." in case["path"] else ""
            with self.subTest(path=case["path"]):
                self.assertEqual(ext in devui_pack.EXTENSIONS, case["type"] is not None)

    # Absolute paths (decision of 15/10): the server refuses the upload (absolute_ref; thingface-server src/bundle.rs
    # until the Rust shutdown, thingface-server-cs Dvu1.AbsoluteRef now); the luz-do-aquario packed fetch('/duty') here
    # and only the cloud refused it. A copy of the server's cases, for when the hub is not beside the SDK;
    # test_absolute_ref_runs_the_servers_cases reads them from the hub's vectors.
    ABSOLUTE_FOUND = [
        ("app.js", b"x;\nfetch('/duty?c=1')", "app.js:2: /duty?c=1"),
        ("app.js", b"call(`/presets/remover?i=${i}`)", "app.js:1: /presets/remover?i=${i}"),
        ("app.mjs", b"import x from \"/lib/x.js\";", "app.mjs:1: /lib/x.js"),
        ("index.html", b"<img src=\"/logo.png\">", "index.html:1: /logo.png"),
        ("index.html", b"<a\nhref=/sobre>", "index.html:2: /sobre"),
        ("index.html", b"<img SRCSET=/a.png>", "index.html:1: /a.png"),
        ("index.html", b"<form action='/x'>", "index.html:1: /x"),
        ("a.css", b"body{background:url( /img/f.png)}", "a.css:1: /img/f.png"),
        ("a.css", b"@import \"/b.css\";", "a.css:1: /b.css"),
        ("a.css", b"x{src:URL(/f.woff2)}", "a.css:1: /f.woff2"),
        ("app.js", b"const _d = '/_devuiX/x';", "app.js:1: /_devuiX/x"),
        ("app.js", b"// ok\nfetch('/estado')", "app.js:2: /estado"),
        ("app.js", b"// fetch('/velho')\nfetch('novo')", "app.js:1: /velho"),  # a comment counts
    ]
    ABSOLUTE_NOT = [
        b"import('/_devui/v1.js'); fetch('/_devui/env')",
        b"<script src=\"//cdn.example/x.js\"></script>",
        b"s.split('/'); a / b; x = /ab+c/g.test(y); y=/re/",
        b"<img src=\"a.png\"/><br/>",
        b"<script src=\"./app.js\"></script><img src=img/logo.png>",
        b"<div data-src=/x></div>",
        b"url(img/a.png) url('./b.png')",
        b"/inicio sem nada antes",
        b"",
        b"/",
    ]

    def check_absolute_cases(self, found, not_found):
        for file, text, want in found:
            with self.subTest(text=text):
                self.assertEqual(devui_pack.absolute_ref(file, text), want)
        for text in not_found:
            with self.subTest(text=text):
                self.assertIsNone(devui_pack.absolute_ref("x.html", text))

    def test_absolute_ref_finds_the_path_with_its_line(self):
        self.check_absolute_cases(self.ABSOLUTE_FOUND, self.ABSOLUTE_NOT)

    def test_absolute_ref_runs_the_servers_cases(self):
        # the server's cases, so the two rules cannot drift apart without this failing. Until the Rust shutdown (T13.6)
        # they were read from the test in thingface-server src/bundle.rs; now from the hub's frozen vectors
        # (docs/vectors/dvu1.json, absolute_ref: the same cases and more, which the C#'s Dvu1.AbsoluteRef passes)
        vec = sibling_file(*HUB_DVU1)
        if vec is None:
            self.skipTest("thingface-hub/docs/vectors/dvu1.json não encontrado (THINGFACE_HUB_DIR ou pasta irmã)")
        cases = json.loads(vec)["absolute_ref"]
        found = [(c["path"], base64.b64decode(c["raw"]["b64"]), c["result"]) for c in cases if c["result"] is not None]
        not_found = [(c["path"], base64.b64decode(c["raw"]["b64"])) for c in cases if c["result"] is None]
        self.assertGreaterEqual(len(found), 11)
        self.assertGreaterEqual(len(not_found), 10)
        for file, raw, want in found:
            with self.subTest(file=file, raw=raw):
                self.assertEqual(devui_pack.absolute_ref(file, raw), want)
        for file, raw in not_found:
            with self.subTest(file=file, raw=raw):
                self.assertIsNone(devui_pack.absolute_ref(file, raw))
        # the server's message for the upload, the one the packer repeats (test_absolute_path_refused_with_the_...)
        publish = sibling_file(*CS_PUBLISH)
        if publish is None:
            self.skipTest("thingface-server-cs/src/ThingFace.Desenvolvedor/Publicacao/Publish.cs não encontrado "
                          "(THINGFACE_SERVER_CS_DIR ou pasta irmã)")
        self.assertIn('BundleErrorKind.Absolute => $"caminho absoluto fora de /_devui/: {e.Detail}"', publish)

    def test_the_outside_origins_of_devui_json(self):
        # devui.json at the root (spec §13a, "Origens de fora"): what the cloud would refuse is refused here, with
        # the cloud's words; what it takes goes in the bundle as any other file
        ok = ["https://simulador.example.com.br", "https://a.b", "https://api.example.com:8443",
              "https://x1.example.com:65535"]
        for o in ok:
            with self.subTest(ok=o):
                self.assertTrue(devui_pack.is_connect_origin(o))
        bad = ["http://example.com", "wss://example.com", "https://", "https://localhost", "https://*.example.com",
               "https://*", "https://Example.com", "https://example.com/", "https://example.com/api",
               "https://example.com?x=1", "https://user@example.com", "https://192.168.0.1", "https://example.com:0",
               "https://example.com:08443", "https://example.com:65536", "https://example.com:",
               "https://example.com:1:2", "https://-a.example.com", "https://a-.example.com", "https://a..example.com",
               "https://example.com.", "https://example.com; script-src *", "https://example.com 'unsafe-inline'",
               "https://ex\u00e3mple.com", " https://example.com", "", "https://example.com\n", 1, None,
               "https://" + "a" * 64 + ".com"]
        for o in bad:
            with self.subTest(bad=o):
                self.assertFalse(devui_pack.is_connect_origin(o))
        self.assertEqual(devui_pack.check_config(b'{"connect":["https://a.example.com"],"futuro":1}'),
                         ["https://a.example.com"])
        self.assertEqual(devui_pack.check_config(b"{}"), [])
        four = ["https://%s.example.com" % c for c in "abcd"]
        self.assertEqual(devui_pack.check_config(json.dumps({"connect": four}).encode()), four)
        cases = [
            (b"nada", "formato: devui.json: n\u00e3o \u00e9 JSON"),
            (b"\xff", "formato: devui.json: n\u00e3o \u00e9 JSON"),
            (b"[]", "formato: devui.json: n\u00e3o \u00e9 um objeto"),
            (b'{"connect":"https://a.example.com"}', "formato: devui.json: connect n\u00e3o \u00e9 uma lista"),
            (json.dumps({"connect": four + ["https://e.example.com"]}).encode(),
             "formato: devui.json: connect com mais de 4 origens"),
            (b'{"connect":["https://*.example.com"]}',
             'formato: devui.json: connect: origem fora da forma https://host[:porta]: "https://*.example.com"'),
            (b'{"connect":["https://a.example.com","https://a.example.com"]}',
             'formato: devui.json: connect: origem repetida: "https://a.example.com"'),
        ]
        for raw, msg in cases:
            with self.subTest(raw=raw):
                with self.assertRaises(devui_pack.PackError) as e:
                    devui_pack.check_config(raw)
                self.assertEqual(str(e.exception), msg)
        # in the folder: refused by pack and by the tool, nothing written; the good one is packed
        write(self.web, "devui.json", b'{"connect":["https://example.com/api"]}')
        with self.assertRaises(devui_pack.PackError):
            devui_pack.pack(self.web)
        out = os.path.join(self.tmp.name, "out-cfg")
        err = io.StringIO()
        with mock.patch("sys.stderr", err):
            self.assertEqual(devui_pack.main([self.web, out]), 2)
        self.assertIn("devui pack: formato: devui.json: connect: origem fora da forma", err.getvalue())
        self.assertFalse(os.path.exists(os.path.join(out, "bundle.dvu")), "nothing written")
        # a devui.json in another folder is not the configuration
        os.remove(os.path.join(self.web, "devui.json"))
        write(self.web, "x/devui.json", b"nada")
        devui_pack.pack(self.web)
        write(self.web, "devui.json", b'{"connect":["https://example.com"]}')
        _, files = devui_pack.pack(self.web)
        self.assertIn("devui.json", [f[0] for f in files])
        # the server's own numbers and words, when it is beside the SDK
        dvu1 = sibling_file(*CS_DVU1)
        if dvu1 is None:
            self.skipTest("thingface-server-cs/src/ThingFace.Formats/Dvu1.cs n\u00e3o encontrado")
        self.assertIn('public const string ConfigPath = "devui.json";', dvu1)
        self.assertIn("public const int MaxConnect = %d;" % devui_pack.MAX_CONNECT, dvu1)
        for words in ("n\u00e3o \u00e9 JSON", "n\u00e3o \u00e9 um objeto", "connect n\u00e3o \u00e9 uma lista", "connect com mais de {",
                      "connect: origem fora da forma https://host[:porta]: {", "connect: origem repetida: {",
                      'Fail(BundleErrorKind.Format, $"{ConfigPath}: {bad}")'):
            self.assertIn(words, dvu1)

    def test_absolute_path_refused_with_the_servers_message(self):
        # the folder of the luz-do-aquario: fetch('/duty') in app.js; the server would answer
        # "caminho absoluto fora de /_devui/: app.js:2: /duty?c=1"
        write(self.web, "app.js", b"x;\nfetch('/duty?c=1')")
        with self.assertRaises(devui_pack.PackError) as e:
            devui_pack.pack(self.web)
        self.assertEqual(str(e.exception), "caminho absoluto fora de /_devui/: app.js:2: /duty?c=1")
        out = os.path.join(self.tmp.name, "out")
        err = io.StringIO()
        with mock.patch("sys.stderr", err):
            self.assertEqual(devui_pack.main([self.web, out]), 2)
        self.assertIn("devui pack: caminho absoluto fora de /_devui/: app.js:2: /duty?c=1", err.getvalue())
        self.assertFalse(os.path.exists(os.path.join(out, "bundle.dvu")), "nothing written")
        # control: the same line in a .txt passes (the rule is only for HTML, CSS and JS), and so does the relative path
        write(self.web, "leia.txt", b"fetch('/duty?c=1')")
        write(self.web, "app.js", b"x;\nfetch('duty?c=1')")
        devui_pack.pack(self.web)

    def test_rules_refuse(self):
        bad = [
            "_devui/v1.js", "_DEVUI/x.js", ".well-known/x.txt", ".Well-Known/a.txt", "a b.html", "x.exe",
            "noext", "dir/" + "a" * 100 + ".js", "100%.js", "a\\b.js",
        ]
        for rel in bad:
            with self.subTest(rel=rel):
                with self.assertRaises(devui_pack.PackError):
                    devui_pack.check_path(rel)
        for rel in ["index.html", "a/b/c.css", "fonts/x.woff2", "m.webmanifest"]:
            devui_pack.check_path(rel)  # control: these pass

    def test_the_types_beside_a_module_stay_out(self):
        before = devui_pack.pack(self.web)
        write(self.web, "casa.d.ts", b"export {};")  # what `devui schema gen --ts` writes in web/
        write(self.web, "sub/x.d.ts", b"export {};")
        self.assertEqual(devui_pack.pack(self.web), before)
        write(self.web, "casa.ts", b"")
        with self.assertRaises(devui_pack.PackError):
            devui_pack.pack(self.web)

    def test_too_many_files(self):
        # setUp made 3 files: 61 more is exactly the limit of 64, and passes; one more is refused
        for i in range(61):
            write(self.web, f"f{i:02}.txt", b"x")
        devui_pack.pack(self.web)
        write(self.web, "f99.txt", b"x")
        with self.assertRaises(devui_pack.PackError):
            devui_pack.pack(self.web)

    def test_manifest_with_the_devices_of_an_app(self):
        # F3 B10 (spec §13d): an app of several devices declares each alias and the project_key of its product in
        # "devices", in its place among the sorted keys and only when asked; the cloud's alias rule refused here
        c, files = devui_pack.pack(self.web)
        m = devui_pack.manifest(c, "devui-app", "1.0.0", len(files), devices={"varanda": "pk_b", "sala": "pk_a"})
        self.assertEqual(
            m,
            ('{"container_sha256":"%s","deflate":"%s","devices":{"sala":"pk_a","varanda":"pk_b"},"files":3,'
             '"format":"DVU1","product":"devui-app","protocol":"1","version":"1.0.0"}'
             % (hashlib.sha256(c).hexdigest(), devui_pack.deflate_name())).encode(),
        )
        self.assertNotIn(b'"devices"', devui_pack.manifest(c, "devui-app", "1.0.0", len(files)))
        for bad in ({}, {f"a{i}": "pk" for i in range(devui_pack.APP_ALIASES_MAX + 1)}, {"Sala": "pk"}, {"1sala": "pk"},
                    {"sala!": "pk"}, {"a" * (devui_pack.APP_ALIAS_MAX + 1): "pk"}, {"sala": ""}, {"sala": " pk"},
                    {"sala": 7}, {"sala": "pk_ção"}, ["sala"]):
            with self.assertRaises(devui_pack.PackError, msg=repr(bad)):
                devui_pack.manifest(c, "devui-app", "1.0.0", len(files), devices=bad)
        self.assertEqual(len(devui_pack.manifest(c, "x", "1", len(files),
                                                 devices={"a" * 16: "p" * 40, "b" * 16: "q" * 40})) > 0, True)
        with self.assertRaises(devui_pack.PackError):  # the app's manifest ceiling is the cloud's 4096 B, not 8192
            devui_pack.manifest(c, "x", "1", len(files), devices={f"a{i}": "p" * 700 for i in range(6)})
        # the CLI: --devices FILE into bundle.manifest.json; a duplicated alias or a bad file is exit code 2
        out = os.path.join(self.tmp.name, "out")
        dev = os.path.join(self.tmp.name, "devices.json")
        with open(dev, "w", encoding="utf-8") as f:
            f.write('{"sala": "pk_a", "varanda": "pk_b"}')
        self.assertEqual(devui_pack.main([self.web, out, "--devices", dev]), 0)
        with open(os.path.join(out, "bundle.manifest.json"), "rb") as f:
            self.assertEqual(json.loads(f.read())["devices"], {"sala": "pk_a", "varanda": "pk_b"})
        with open(dev, "w", encoding="utf-8") as f:
            f.write('{"sala": "pk_a", "sala": "pk_b"}')
        self.assertEqual(devui_pack.main([self.web, out, "--devices", dev]), 2)
        self.assertEqual(devui_pack.main([self.web, out, "--devices", dev + ".nao"]), 2)

    def test_cli_writes_the_outputs(self):
        out = os.path.join(self.tmp.name, "out")
        csrc = os.path.join(self.tmp.name, "bundle.c")
        self.assertEqual(devui_pack.main([self.web, out, "--c-source", csrc]), 0)
        c = open(os.path.join(out, "bundle.dvu"), "rb").read()
        self.assertTrue(c.startswith(b"DVU1"))
        src = open(csrc, encoding="ascii").read()
        self.assertIn("const unsigned char devui_bundle[]", src)
        self.assertIn(f"devui_bundle_size = {len(c)}u;", src)
        write(self.web, "../outside.js", b"x")  # outside the folder: not collected
        write(self.web, "evil.exe", b"x")
        self.assertEqual(devui_pack.main([self.web, out]), 2)

    def test_arduino_header_is_the_idf_container(self):
        # F2 T11.2: `devui pack web/` in a sketch writes devui_bundle.h beside web/, and nothing else; its arrays are the
        # container and the manifest of the ESP-IDF path (out dir and --c-source) for the same folder: the same hash
        sketch = os.path.dirname(self.web)
        self.assertEqual(devui_pack.main([self.web + os.sep]), 0)
        self.assertEqual(sorted(os.listdir(sketch)), ["devui_bundle.h", "web"])
        h = open(os.path.join(sketch, "devui_bundle.h"), encoding="ascii").read()
        out = os.path.join(self.tmp.name, "idf")
        self.assertEqual(devui_pack.main([self.web, out, "--c-source", os.path.join(self.tmp.name, "b.c")]), 0)
        container = open(os.path.join(out, "bundle.dvu"), "rb").read()
        man = open(os.path.join(out, "bundle.manifest.json"), "rb").read()
        self.assertEqual(devui_pack.read_arduino_header(h), (container, man))
        self.assertIn(hashlib.sha256(container).hexdigest(), h)
        self.assertIn("inline constexpr unsigned char devui_bundle_data[]", h)  # one object, however many .cpp
        self.assertIn("#define DEVUI_BUNDLE (DevUIBundle{devui_bundle_data, sizeof devui_bundle_data, "
                      "devui_manifest_data, sizeof devui_manifest_data - 1, nullptr})", h)
        # the hash a person reads is the manifest's own, as text: the one the SDK compares at boot (F2 T11.2)
        self.assertIn('\\"container_sha256\\":\\"%s\\"' % hashlib.sha256(container).hexdigest(), h)
        # a product with " and \ goes escaped, and comes back as the manifest's bytes
        odd = os.path.join(self.tmp.name, "odd.h")
        self.assertEqual(devui_pack.main([self.web, "--arduino", odd, "--product", 'a"b\\c']), 0)
        odd_man = devui_pack.read_arduino_header(open(odd, encoding="ascii").read())[1]
        self.assertEqual(odd_man, devui_pack.manifest(container, 'a"b\\c', "0.0.0", len(devui_pack.pack(self.web)[1])))
        self.assertIn(b'"product":"a\\"b\\\\c"', odd_man)
        # --arduino names the file; with an out dir, both are written
        named = os.path.join(self.tmp.name, "named.h")
        self.assertEqual(devui_pack.main([self.web, out, "--arduino", named]), 0)
        self.assertEqual(open(named, encoding="ascii").read(), h)

    def test_arduino_header_above_the_ceiling_is_refused(self):
        # F2 T11.2, the control: the folder above the cloud's ceiling is refused on the PC, exit 2, and no header is
        # written (one more byte than 4 MiB decompressed)
        write(self.web, "big.txt", b"x" * (devui_pack.MAX_RAW_TOTAL + 1))
        sketch = os.path.dirname(self.web)
        self.assertEqual(devui_pack.main([self.web]), 2)
        self.assertFalse(os.path.exists(os.path.join(sketch, "devui_bundle.h")))
        os.remove(os.path.join(self.web, "big.txt"))
        self.assertEqual(devui_pack.main([self.web]), 0)  # control: without it, the same folder packs
        self.assertTrue(os.path.exists(os.path.join(sketch, "devui_bundle.h")))

    def test_sign_key_writes_the_signature_beside_the_bundle(self):
        # F3 T4.2 (devui.1 spec, thingface-hub §13c.4): with --sign-key, the 72 bytes (the key's fingerprint and the Ed25519
        # of "devui.1/bundle\0" || SHA-256 of the container || SHA-256 of the manifest) go to bundle.sig, to the C
        # source and to devui_bundle.h, and they verify with the public key over the bytes written; without it, none
        import devui_sign
        seed = bytes(range(32))
        key = os.path.join(self.tmp.name, "chave.pem")
        with open(key, "w", encoding="ascii") as f:
            f.write(devui_sign.private_pem(seed))
        out = os.path.join(self.tmp.name, "out")
        csrc = os.path.join(self.tmp.name, "bundle.c")
        hdr = os.path.join(self.tmp.name, "devui_bundle.h")
        self.assertEqual(devui_pack.main([self.web, out, "--c-source", csrc, "--arduino", hdr, "--sign-key", key]), 0)
        container = open(os.path.join(out, "bundle.dvu"), "rb").read()
        man = open(os.path.join(out, "bundle.manifest.json"), "rb").read()
        sig = open(os.path.join(out, "bundle.sig"), "rb").read()
        self.assertEqual(len(sig), 72)
        public = devui_sign.public_key(seed)
        self.assertEqual(sig[:8], devui_sign.fingerprint(public))
        msg = devui_sign.message(hashlib.sha256(container).digest(), hashlib.sha256(man).digest())
        self.assertTrue(devui_sign.verify(public, msg, sig[8:]))
        # the control: one byte of the container changed, the same signature does not verify
        bad = bytearray(container)
        bad[-1] ^= 1
        self.assertFalse(devui_sign.verify(public, devui_sign.message(hashlib.sha256(bytes(bad)).digest(),
                                                                      hashlib.sha256(man).digest()), sig[8:]))
        src = open(csrc, encoding="ascii").read()
        self.assertIn("const unsigned char devui_bundle_sig[]", src)
        self.assertIn("devui_bundle_sig_size = 72u;", src)
        self.assertIn(", ".join(f"0x{b:02x}" for b in sig[:16]), src)
        h = open(hdr, encoding="ascii").read()
        self.assertIn("inline constexpr unsigned char devui_bundle_sig_data[]", h)
        self.assertIn("sizeof devui_manifest_data - 1, devui_bundle_sig_data})", h)
        self.assertEqual(devui_pack.read_arduino_header(h), (container, man))
        # packed again without the key: the signature of before is gone, not left beside other bytes
        self.assertEqual(devui_pack.main([self.web, out, "--c-source", csrc]), 0)
        self.assertFalse(os.path.exists(os.path.join(out, "bundle.sig")))
        self.assertNotIn("devui_bundle_sig", open(csrc, encoding="ascii").read())

    def test_sign_key_that_does_not_read_writes_nothing(self):
        # a file that is not an Ed25519 private key: exit 2, nothing written, and its text never in the message
        key = os.path.join(self.tmp.name, "chave.pem")
        with open(key, "w", encoding="ascii") as f:
            # built here, as in test_devui_cli: no fixed PEM in the source for the secret scan to take
            label, body = "PRIVATE KEY", base64.b64encode(b"SEGREDO").decode()
            f.write(f"-----BEGIN {label}-----\n{body}\n-----END {label}-----\n")
        out = os.path.join(self.tmp.name, "out")
        err = io.StringIO()
        with mock.patch("sys.stderr", err):
            self.assertEqual(devui_pack.main([self.web, out, "--sign-key", key]), 2)
        self.assertFalse(os.path.exists(out))
        self.assertNotIn("U0VHUkVETw", err.getvalue())
        self.assertEqual(devui_pack.main([self.web, out, "--sign-key", key + ".nao"]), 2)


class Tabelas(unittest.TestCase):
    """The simple database's tables (P82) left the firmware in the P84 (T24.6, spec §13k.3): they are the product's.
    check_tabelas stays, with the cloud's rules, for `devui tables push`; the manifest never carries `tabelas`; a
    tabelas.json beside web/ is an error pointing to the product, with nothing written, and --tabelas says the same."""

    OK = [{"table": "creditos", "fields": {"valor": "number", "maquina": "text"},
           "device": {"device": ["insert"], "account": ["read", "insert"]}, "guest": {"device": ["read"]}}]

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.web = os.path.join(self.tmp.name, "web")
        os.mkdir(self.web)
        with open(os.path.join(self.web, "index.html"), "w") as f:
            f.write("<!doctype html><p>t</p>\n")
        self.out = os.path.join(self.tmp.name, "out")

    def pack(self, *extra):
        return subprocess.run([sys.executable, TOOL, self.web, self.out, "--product", "pk", *extra],
                              capture_output=True, text=True, encoding="utf-8",
                              env=dict(os.environ, PYTHONIOENCODING="utf-8"))

    def test_the_manifest_has_no_tables(self):
        self.assertNotIn("tabelas", inspect.signature(devui_pack.manifest).parameters)
        self.assertNotIn(b"tabelas", devui_pack.manifest(b"x", "pk", "1", 1))

    def test_refusals_name_the_place(self):
        casos = [
            ([{"table": "T", "fields": {"a": "text"}}], "tabelas.json[0].table"),
            ([{"table": "t", "fields": {"ts": "date"}}], "tabelas.json[0].fields.ts"),
            ([{"table": "t", "fields": {"a": "int"}}], "tabelas.json[0].fields.a"),
            ([{"table": "t", "fields": {"a": "text"}, "cor": 1}], "tabelas.json[0].cor"),
            ([{"table": "t", "fields": {"a": "text"}, "device": {"device": ["apagar"]}}],
             "tabelas.json[0].device.device"),
            ([{"table": "t", "fields": {"a": "text"}, "device": {"device": [], "account": ["apagar"]}}],
             "tabelas.json[0].device.account"),
            ([{"table": "t", "fields": {"a": "text"}, "device": {"device": [], "cor": []}}],
             "tabelas.json[0].device.cor"),
            ([{"table": "t", "fields": {"a": "text"}, "device": {"device": []}, "guest": {"cor": []}}],
             "tabelas.json[0].guest.cor"),
            ([{"table": "t", "fields": {"a": "text"}, "device": {"device": []}},
              {"table": "t", "fields": {"a": "text"}, "device": {"device": []}}], "tabelas.json[1] (t)"),
        ]
        for tab, onde in casos:
            with self.assertRaises(devui_pack.PackError) as e:
                devui_pack.check_tabelas(tab)
            self.assertIn(onde, str(e.exception))
        self.assertEqual(devui_pack.check_tabelas(self.OK), self.OK)

    def test_the_list_of_before_is_refused_showing_the_new_form(self):
        # P85 (decision 1): "device": [...] was the board in the account's records; the new form is an object
        for antiga in (["read", "insert"], []):
            with self.assertRaises(devui_pack.PackError) as e:
                devui_pack.check_tabelas([{"table": "t", "fields": {"a": "text"}, "device": antiga}])
            msg = str(e.exception)
            self.assertIn("tabelas.json[0].device", msg)
            self.assertIn('"device" agora é um objeto: {"device": [...], "account": [...]}', msg)
            self.assertIn("pode ser []", msg)

    def test_the_board_in_its_own_records_is_required(self):
        # P85 (decision C): without the object device, or without device.device, the declaration is refused
        casos = [
            ({"table": "t", "fields": {"a": "text"}}, "tabelas.json[0].device: \"device\" agora é um objeto"),
            ({"table": "t", "fields": {"a": "text"}, "device": {}}, "tabelas.json[0].device.device: obrigatório"),
            ({"table": "t", "fields": {"a": "text"}, "device": {"account": ["read"]}},
             "tabelas.json[0].device.device: obrigatório"),
            ({"table": "t", "fields": {"a": "text"}, "device": "read"}, "tabelas.json[0].device: \"device\" agora"),
        ]
        for t, onde in casos:
            with self.assertRaises(devui_pack.PackError) as e:
                devui_pack.check_tabelas([t])
            self.assertIn(onde, str(e.exception))

    def test_the_empty_list_is_a_choice(self):
        # P85 (decision 2): [] says the board touches nothing of its own; device.account stays optional
        for device in ({"device": []}, {"device": [], "account": []},
                       {"device": ["read", "insert", "update", "delete"], "account": ["read"]}):
            tab = [{"table": "t", "fields": {"a": "text"}, "device": device}]
            self.assertEqual(devui_pack.check_tabelas(tab), tab)

    def test_a_tabelas_json_beside_web_is_an_error_pointing_to_the_product(self):
        with open(os.path.join(self.tmp.name, "tabelas.json"), "w") as f:
            json.dump(self.OK, f)
        r = self.pack()
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn("tabelas.json", r.stderr)
        self.assertIn("Banco de dados", r.stderr)
        self.assertIn("devui tables push", r.stderr)
        self.assertFalse(os.path.exists(self.out))  # nothing written
        # the Arduino default (no output named: devui_bundle.h beside web/) writes nothing either
        r = subprocess.run([sys.executable, TOOL, self.web], capture_output=True, text=True, encoding="utf-8",
                              env=dict(os.environ, PYTHONIOENCODING="utf-8"))
        self.assertEqual(r.returncode, 2, r.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.tmp.name, "devui_bundle.h")))

    def test_without_the_file_the_pack_passes(self):
        r = self.pack()
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(os.path.join(self.out, "bundle.manifest.json"), "rb") as f:
            self.assertNotIn(b"tabelas", f.read())

    def test_the_option_is_gone_and_says_where_the_tables_went(self):
        tab = os.path.join(self.tmp.name, "minhas.json")
        with open(tab, "w") as f:
            json.dump(self.OK, f)
        r = self.pack("--tabelas", tab)
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertIn("--tabelas", r.stderr)
        self.assertIn("devui tables push", r.stderr)
        self.assertFalse(os.path.exists(self.out))


if __name__ == "__main__":
    unittest.main(verbosity=1)

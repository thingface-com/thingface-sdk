#!/usr/bin/env python3
"""Tests of the SDK's partition table (F2 T3.2, scope §6.10): ports/esp-idf/devui/partitions.csv holds the app with
a bundle of 512 KB in two OTA slots of a 4 MB flash and keeps the key in its own NVS partition (devui); the LED example
names it, and the copies of the two Rust examples are the same file. The builds that fit the app with a 512 KB bundle in it, per
chip, are the LED example's idf.py with -D DEVUI_LED_WEB (examples/led/README.md; the IDF refuses an app bigger than
its slot); tools/ci_idf_led.sh builds only the example's own UI.

The Arduino builds use it too (F2 DP39): the core 3.3.12's upload writes boot_app0.bin at 0xe000 and the app at
0x10000 whatever the table says, so this table has its otadata and ota_0 there and `devui` after both app slots,
past both slots; the core's own upload (the Arduino IDE's, tools/arduino_build.py's, the PlatformIO's) keeps the key.
Checked here without a board or a core: the upload's plan from the core's pattern, and the old table (0x12000) as the
control of the check."""

import configparser
import os
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import arduino_build  # noqa: E402
import devui_pack  # noqa: E402

TABLE = os.path.join(ROOT, "ports", "esp-idf", "devui", "partitions.csv")
# the SDK's table for a 2 MB flash, one app slot and no OTA (F2 DP45 (a), decision of 16/10, afternoon)
TABLE_2MB = os.path.join(ROOT, "ports", "esp-idf", "devui", "partitions", "single-app-2mb.csv")
FLASH = 4 * 1024 * 1024  # CONFIG_ESPTOOLPY_FLASHSIZE_4MB of the examples
# Where the core 3.3.12's upload writes boot_app0.bin and the app, whatever the table says
# (tools.esptool_py.upload.pattern_args of platform.txt; CORE_PATTERN below)
CORE_BOOT_APP0, CORE_APP = 0xE000, 0x10000
# The SDK's table before F2 DP39 (the control: the core's upload over it covers devui and the nvs, and misses ota_0)
OLD_TABLE = """nvs,      data, nvs,     0x9000,   0x6000
otadata,  data, ota,     0xf000,   0x2000
phy_init, data, phy,     0x11000,  0x1000
devui,    data, nvs,     0x12000,  0x4000
ota_0,    app,  ota_0,   0x20000,  0x1e0000
ota_1,    app,  ota_1,   0x200000, 0x1e0000
"""
# The biggest LED example (Wi-Fi, TLS, esp_websocket_client, the SDK, its own UI of ~1 KB) of the five chips: the C6,
# 1,084,208 B (IDF 5.5.5, -Og, 15/10, examples/led/README.md); it no longer fits the 1 MB slot of the IDF's default
# table. This app plus the cloud's ceiling for a container must fit a slot. The check per chip, with a real bundle of
# 512 KB, is the IDF's build (it refuses an app bigger than its slot), as the README's table was measured.
BIGGEST_APP = 1084208


def rows(path):
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            name, ty, sub, off, size = [c.strip() for c in line.split(",")][:5]
            out.append((name, ty, sub, int(off, 0), int(size, 0)))
    return out


def setting(path, key):
    with open(path, encoding="utf-8") as f:
        m = re.search(rf'^{key}="?([^"\n]*)"?\s*$', f.read(), re.M)
    return m.group(1) if m else None


class Table(unittest.TestCase):
    def setUp(self):
        self.rows = rows(TABLE)
        self.by_name = {r[0]: r for r in self.rows}

    def test_fits_the_flash_without_overlap(self):
        end = 0x9000  # the bootloader and the table itself come first (CONFIG_PARTITION_TABLE_OFFSET 0x8000)
        for name, ty, _sub, off, size in self.rows:
            with self.subTest(name=name):
                self.assertGreaterEqual(off, end)
                # app partitions are 64 KB aligned, the others 4 KB (a flash sector), in offset and in size
                self.assertEqual(off % (0x10000 if ty == "app" else 0x1000), 0)
                self.assertEqual(size % 0x1000, 0)
                end = off + size
        self.assertLessEqual(end, FLASH)

    def test_two_ota_slots_hold_the_app_with_a_512_kb_bundle(self):
        apps = [r for r in self.rows if r[1] == "app"]
        self.assertEqual([r[2] for r in apps], ["ota_0", "ota_1"])
        self.assertEqual(self.by_name["otadata"][1:3] + self.by_name["otadata"][4:], ("data", "ota", 0x2000))
        self.assertEqual(apps[0][4], apps[1][4])
        self.assertEqual(apps[0][4], 0x1E0000)  # 1.875 MB, the scope's number
        self.assertGreaterEqual(apps[0][4], BIGGEST_APP + devui_pack.MAX_CONTAINER)

    def test_the_key_has_its_own_nvs(self):
        # the port opens "devui" (devui_esp.c): erasing the app's nvs never changes the device_id (scope §6.12)
        self.assertEqual(self.by_name["devui"][1:3], ("data", "nvs"))
        self.assertEqual(self.by_name["nvs"][1:3], ("data", "nvs"))

    def test_the_core_upload_offsets_are_this_tables(self):
        # F2 DP39: boot_app0.bin (the otadata's image, 8 KB) fills the otadata, and the app starts ota_0
        self.assertEqual(self.by_name["otadata"][3], CORE_BOOT_APP0)
        self.assertEqual(self.by_name["ota_0"][3], CORE_APP)
        self.assertEqual(self.by_name["nvs"][3:], (0x9000, 0x5000))  # the core's nvs, 20 KB, up to its otadata
        self.assertEqual(self.by_name["ota_1"][3], CORE_APP + self.by_name["ota_0"][4])
        # devui after both slots: the core's upload (an app up to ota_0's size) never reaches it, nor does an OTA
        # (each slot its own partition)
        devui = self.by_name["devui"]
        self.assertEqual(devui[3], 0x3D0000)
        self.assertGreaterEqual(devui[3], self.by_name["ota_1"][3] + self.by_name["ota_1"][4])
        self.assertEqual(devui[4], 0x4000)

    def test_the_core_dump_at_the_end_of_4_mb(self):
        # the core 3.3.12 writes a core dump to the flash (CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH): its partition where
        # the core's own tables have it, the last 64 KB of 4 MB, after devui (decision of 15/10, F2 DP39)
        dump = self.by_name["coredump"]
        self.assertEqual(self.rows[-1], dump)
        self.assertEqual(dump[1:], ("data", "coredump", 0x3F0000, 0x10000))
        self.assertEqual(dump[3] + dump[4], FLASH)
        self.assertGreaterEqual(dump[3], self.by_name["devui"][3] + self.by_name["devui"][4])
        # and nothing else: the decision's partitions, phy_init gone (no build reads it)
        self.assertEqual([r[0] for r in self.rows], ["nvs", "otadata", "ota_0", "ota_1", "devui", "coredump"])

    def test_c_examples_name_the_sdk_table(self):
        # the LED and the "Estado da placa" examples (F1 T3.5): a board moves between them keeping its key
        for example in ("led", "estado-da-placa"):
            with self.subTest(example=example):
                self.check_names_the_sdk_table(os.path.join(ROOT, "examples", example))

    def check_names_the_sdk_table(self, led):
        defaults = os.path.join(led, "sdkconfig.defaults")
        self.assertEqual(setting(defaults, "CONFIG_PARTITION_TABLE_CUSTOM"), "y")
        self.assertEqual(setting(defaults, "CONFIG_ESPTOOLPY_FLASHSIZE_4MB"), "y")
        name = setting(defaults, "CONFIG_PARTITION_TABLE_CUSTOM_FILENAME")
        self.assertIsNotNone(name)
        # the IDF resolves a relative name against the project's folder
        self.assertEqual(os.path.normcase(os.path.realpath(os.path.join(led, name))),
                         os.path.normcase(os.path.realpath(TABLE)))
        self.assertFalse(os.path.exists(os.path.join(led, "partitions.csv")), "a copy beside the example drifts")

    def test_the_rust_copies_are_the_same(self):
        for example in ("rust", "casa-rust"):
            with self.subTest(example=example):
                rust = os.path.join(ROOT, "examples", example)
                self.assertEqual(setting(os.path.join(rust, "sdkconfig.defaults"), "CONFIG_PARTITION_TABLE_CUSTOM_FILENAME"),
                                 "partitions.csv")
                with open(TABLE, "rb") as a, open(os.path.join(rust, "partitions.csv"), "rb") as b:
                    self.assertEqual(a.read(), b.read())

    def test_platformio_uses_the_table_and_its_otadata(self):
        pio = os.path.join(ROOT, "arduino", "platformio")
        ini = configparser.ConfigParser(inline_comment_prefixes=(";",))
        ini.read(os.path.join(pio, "platformio.ini"), encoding="utf-8")
        # pioarduino resolves a path that is no file of the core against the project's folder
        self.assertEqual(os.path.normcase(os.path.realpath(os.path.join(pio, ini["env"]["board_build.partitions"]))),
                         os.path.normcase(os.path.realpath(TABLE)))
        # it writes the app at the table's ota_0 by itself, and boot_app0.bin at 0xe000 unless the board says
        # otherwise: 0xe000 is the table's otadata, so no project or board moves it (F2 DP39)
        self.assertEqual(CORE_BOOT_APP0, self.by_name["otadata"][3])
        for name, section in ini.items():
            if name == "env" or name.startswith("env:"):
                self.assertNotIn("board_upload.arduino.boot_app0", section, f"[{name}] move o boot_app0.bin")
            if name.startswith("env:"):
                self.assertNotIn("board_build.partitions", section, f"[{name}] troca a tabela")

    def test_packer_warning_names_this_file(self):
        self.assertEqual(os.path.normcase(os.path.join(ROOT, *devui_pack.SDK_PARTITION_TABLE.split("/"))),
                         os.path.normcase(TABLE))


class Table2MB(unittest.TestCase):
    """The SDK's table for a 2 MB flash (F2 DP45 (a)): the same layout as the SDK's table where the Arduino core and
    PlatformIO write (otadata at 0xe000, the app at 0x10000), one app slot that holds the biggest LED example (the
    C6's) with a 512 KB bundle, the key's devui after it and the core's coredump at the end of 2 MB."""

    def setUp(self):
        self.rows = rows(TABLE_2MB)
        self.by_name = {r[0]: r for r in self.rows}

    def test_fits_2_mb_without_overlap(self):
        end = 0x9000
        for name, ty, _sub, off, size in self.rows:
            with self.subTest(name=name):
                self.assertGreaterEqual(off, end)
                self.assertEqual(off % (0x10000 if ty == "app" else 0x1000), 0)
                self.assertEqual(size % 0x1000, 0)
                end = off + size
        self.assertEqual(end, 2 * 1024 * 1024)  # every byte of the 2 MB, nothing left over

    def test_the_partitions_and_the_core_upload_offsets(self):
        self.assertEqual([r[0] for r in self.rows], ["nvs", "otadata", "ota_0", "devui", "coredump"])
        sdk = {r[0]: r for r in rows(TABLE)}
        for name in ("nvs", "otadata"):  # where the SDK's table has them: the Arduino core's nvs and boot_app0.bin
            self.assertEqual(self.by_name[name], sdk[name])
        self.assertEqual(self.by_name["otadata"][3], CORE_BOOT_APP0)
        self.assertEqual(self.by_name["ota_0"][1:4], ("app", "ota_0", CORE_APP))

    def test_one_slot_holds_the_biggest_app_with_a_512_kb_bundle(self):
        apps = [r for r in self.rows if r[1] == "app"]
        self.assertEqual(len(apps), 1)  # no OTA: a second slot does not fit beside this one in 2 MB
        self.assertGreaterEqual(apps[0][4], BIGGEST_APP + devui_pack.MAX_CONTAINER)

    def test_devui_after_the_app_and_the_coredump_last(self):
        ota0, devui, dump = self.by_name["ota_0"], self.by_name["devui"], self.by_name["coredump"]
        self.assertEqual(devui[1:3] + devui[4:], ("data", "nvs", 0x4000))
        self.assertEqual(devui[3], ota0[3] + ota0[4])  # the core's upload of an app up to the slot never reaches it
        self.assertEqual(dump[1:], ("data", "coredump", 2 * 1024 * 1024 - 0x10000, 0x10000))

    def test_the_packages_carry_it(self):
        self.assertEqual(os.path.normcase(os.path.join(ROOT, *devui_pack.SDK_PARTITION_TABLE_2MB.split("/"))),
                         os.path.normcase(TABLE_2MB))


# tools.esptool_py.upload.pattern_args and .pattern of the core 3.3.12 (platform.txt), as arduino-cli shows them
# unexpanded
CORE_PATTERN = ('--chip {build.mcu} --port "{serial.port}" --baud {upload.speed} {upload.flags} --before default-reset '
                '--after hard-reset write-flash {upload.erase_cmd} -z --flash-mode keep --flash-freq keep --flash-size '
                'keep {build.bootloader_addr} "{build.path}/{build.project_name}.bootloader.bin" 0x8000 '
                '"{build.path}/{build.project_name}.partitions.bin" 0xe000 '
                '"{runtime.platform.path}/tools/partitions/boot_app0.bin" 0x10000 '
                '"{build.path}/{build.project_name}.bin" {upload.extra_flags}')
CORE_UPLOAD = '{upload.flash_prefix} --esptool "{path}/{cmd}" --build-dir "{build.path}" {upload.pattern_args}'
# build.mcu and build.bootloader_addr of the three boards of tools/arduino_build.py (boards.txt of the core 3.3.12)
CHIPS = {"esp32": "0x1000", "esp32c3": "0x0", "esp32s3": "0x0"}


# The tables of the factory identity (F3 T5.1): the SDK's table plus devui_id and devui_keys (and, on testing only,
# efuse_em of the virtual eFuse), in the room between devui and the coredump
FACTORY = os.path.join(ROOT, "ports", "esp-idf", "devui", "partitions", "factory-id.csv")
FACTORY_VIRTUAL = os.path.join(ROOT, "ports", "esp-idf", "devui", "partitions", "factory-id-virtual.csv")


def factory_problems(base, table):
    """What breaks a factory table: a row of the SDK's table moved or missing (a board on it would lose its nvs,
    devui or apps), an overlap, or a new partition out of the room the SDK's table leaves free."""
    out = []
    by_name = {r[0]: r for r in table}
    for r in base:
        if by_name.get(r[0]) != r:
            out.append("moved or missing: " + r[0])
    end = 0x9000
    for name, ty, _sub, off, size in sorted(table, key=lambda r: r[3]):
        if off < end:
            out.append("overlap: " + name)
        if off % (0x10000 if ty == "app" else 0x1000) or size % 0x1000:
            out.append("unaligned: " + name)
        end = off + size
    if end > FLASH:
        out.append("past the flash")
    return out


class FactoryTables(unittest.TestCase):
    def setUp(self):
        self.base = rows(TABLE)

    def test_the_sdk_rows_stay_and_the_new_ones_fit(self):
        for path, extra in ((FACTORY, {"devui_id", "devui_keys"}),
                            (FACTORY_VIRTUAL, {"devui_id", "devui_keys", "efuse_em"})):
            with self.subTest(table=os.path.basename(path)):
                table = rows(path)
                self.assertEqual(factory_problems(self.base, table), [])
                self.assertEqual({r[0] for r in table} - {r[0] for r in self.base}, extra)

    def test_the_kinds_of_the_new_partitions(self):
        by_name = {r[0]: r for r in rows(FACTORY_VIRTUAL)}
        self.assertEqual(by_name["devui_id"][1:3], ("data", "nvs"))
        self.assertGreaterEqual(by_name["devui_id"][4], 0x3000)  # an NVS needs 3 pages
        self.assertEqual(by_name["devui_keys"][1:3], ("data", "nvs_keys"))
        self.assertEqual(by_name["efuse_em"][1:3], ("data", "efuse"))
        with open(FACTORY, encoding="utf-8") as f:
            line = [l for l in f if l.startswith("devui_keys")][0]
        self.assertIn("encrypted", line)  # flash encryption protects the ESP32's NVS keys
        self.assertNotIn("efuse_em", {r[0] for r in rows(FACTORY)})  # the virtual eFuse never in a product's table

    def test_control_a_moved_devui_or_an_overlap_is_seen(self):
        moved = [r if r[0] != "devui" else ("devui", "data", "nvs", 0x3d1000, 0x4000) for r in rows(FACTORY)]
        self.assertIn("moved or missing: devui", factory_problems(self.base, moved))
        over = rows(FACTORY) + [("x", "data", "nvs", 0x3d5000, 0x1000)]
        self.assertTrue(any(p.startswith("overlap") for p in factory_problems(self.base, over)))

    def test_the_test_fragment_names_the_virtual_table(self):
        frag = os.path.join(ROOT, "examples", "led", "sdkconfig.factory")
        self.assertEqual(setting(frag, "CONFIG_EFUSE_VIRTUAL"), "y")
        self.assertEqual(setting(frag, "CONFIG_EFUSE_VIRTUAL_KEEP_IN_FLASH"), "y")
        self.assertTrue(setting(frag, "CONFIG_PARTITION_TABLE_CUSTOM_FILENAME").endswith("factory-id-virtual.csv"))

    def test_the_port_refuses_the_virtual_efuse_in_release(self):
        with open(os.path.join(ROOT, "ports", "esp-idf", "devui", "devui_esp.c"), encoding="utf-8") as f:
            src = f.read()
        self.assertIn("#if CONFIG_EFUSE_VIRTUAL && CONFIG_DEVUI_TRUST_RELEASE\n#error", src)
        # the SDK never writes an eFuse: no esp_efuse_write_* nor the IDF's key generation in the port
        self.assertIsNone(re.search(r"esp_efuse_write\w*\(|esp_efuse_set_\w*\(|nvs_flash_generate_keys_v2\(", src))

    def test_the_only_efuse_write_is_the_test_one_under_the_virtual_efuse(self):
        files = {}
        for rel in tracked_files():
            if rel and not rel.startswith("tests/") and os.path.splitext(rel)[1] in WRITE_SCAN_EXT:
                with open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace") as f:
                    files[rel] = f.read()
        self.assertIn(BENCH_MAIN, files)  # the scan saw the repository, not an empty list
        self.assertGreater(len(files), 50)
        self.assertEqual(efuse_write_problems(files, self.kconfig()), [])

    def test_control_an_efuse_write_out_of_the_virtual_block_is_seen(self):
        with open(os.path.join(ROOT, BENCH_MAIN), encoding="utf-8") as f:
            main = f.read()
        kconfig = self.kconfig()
        self.assertEqual(efuse_write_problems({BENCH_MAIN: main}, kconfig), [])
        # the guard of the build taken out: the write would reach a real eFuse
        no_error = main.replace("#if !CONFIG_EFUSE_VIRTUAL\n#error", "#if 0\n#error", 1)
        self.assertNotEqual(no_error, main)
        self.assertTrue(efuse_write_problems({BENCH_MAIN: no_error}, kconfig))
        # the call moved out of the block
        moved = main + "\nvoid x(void) { esp_efuse_write_key(EFUSE_BLK_KEY0, 0, 0, 32); }\n"
        self.assertTrue(efuse_write_problems({BENCH_MAIN: moved}, kconfig))
        # the option without the virtual eFuse in its depends
        no_dep = kconfig.replace("&& EFUSE_VIRTUAL ", "", 1)
        self.assertNotEqual(no_dep, kconfig)
        self.assertTrue(efuse_write_problems({BENCH_MAIN: main}, no_dep))
        # a write in the port, a burn by espefuse in a tool, the flash encryption or secure boot turned on
        for rel, text in (("ports/esp-idf/devui/x.c", "    esp_efuse_write_field_bit(F);"),
                          ("tools/x.py", "run(['espefuse.py', 'burn_key', 'BLOCK_KEY0'])"),
                          ("tools/x.sh", "espefuse --port PORT burn-efuse FLASH_CRYPT_CNT 1"),
                          ("ports/esp-idf/devui/y.c", "    esp_flash_encryption_set_release_mode();"),
                          ("examples/led/sdkconfig.x", "CONFIG_SECURE_FLASH_ENC_ENABLED=y"),
                          ("ports/esp-idf/devui/z.c", "    esp_secure_boot_enable_secure_features();"),
                          ("ports/esp-idf/devui/w.c", "    esp_secure_boot_permanently_enable();")):
            with self.subTest(rel=rel):
                self.assertTrue(efuse_write_problems({BENCH_MAIN: main, rel: text}, kconfig))
        # what only reads stays out
        self.assertEqual(efuse_write_problems({BENCH_MAIN: main, "p.c": "if (!esp_flash_encryption_enabled()) {"},
                                              kconfig), [])
        # nor the secure boot's state, which the HELLO's KEY_STORE reads (F3 T5.5)
        self.assertEqual(efuse_write_problems({BENCH_MAIN: main, "p.c": "if (esp_secure_boot_enabled()) {"},
                                              kconfig), [])

    def test_the_test_fragment_never_logs_the_key(self):
        # CONFIG_EFUSE_VIRTUAL_LOG_ALL_WRITES would print the test setup key's bytes as the IDF writes them
        frag = os.path.join(ROOT, "examples", "led", "sdkconfig.factory")
        with open(frag, encoding="utf-8") as f:
            self.assertIn("# CONFIG_EFUSE_VIRTUAL_LOG_ALL_WRITES is not set", f.read())
        self.assertIsNone(setting(frag, "CONFIG_EFUSE_VIRTUAL_LOG_ALL_WRITES"))

    def test_the_old_key_in_the_clear_goes_with_the_factory_identity(self):
        # a key born in the devui NVS (not encrypted) before CONFIG_DEVUI_FACTORY_ID is erased at devui_start
        with open(os.path.join(ROOT, "ports", "esp-idf", "devui", "devui_esp.c"), encoding="utf-8") as f:
            src = f.read()
        self.assertRegex(src, r"r = load_or_create_key\(\);\n    if \(r != ESP_OK\) \{\n        return r;\n    \}\n"
                              r"#if CONFIG_DEVUI_FACTORY_ID\n(?:    /\*[^\n]*\n(?:     \*[^\n]*\n)*)?"
                              r"    if \(nvs_erase_key\(s\.nvs, \"key\"\) == ESP_OK\)")

    @staticmethod
    def kconfig():
        with open(os.path.join(ROOT, "examples", "led", "main", "Kconfig.projbuild"), encoding="utf-8") as f:
            return f.read()


# What writes an eFuse or turns on what burns them (flash encryption, secure boot), in C, by espefuse or in a config
EFUSE_WRITE = re.compile(r"esp_efuse_write\w*\s*\(|esp_efuse_set_\w*\s*\(|esp_efuse_batch_write\w*\s*\(|"
                         r"esp_efuse_disable\w*\s*\(|esp_efuse_enable\w*\s*\(|"
                         r"esp_flash_encrypt(?:ion)?_(?!enabled\b|cfg_verify)\w*\s*\(|"
                         r"esp_secure_boot_(?:enable(?!d\s*\()|permanently)\w*\s*\(|espefuse|burn[_-](?:key|efuse|block)|"
                         r"^CONFIG_SECURE_(?:BOOT|FLASH_ENC_ENABLED)\w*=y", re.M)
def tracked_files():
    """The repository's files, relative to ROOT: git ls-files; outside a repository (the VM's copy of the worktree,
    which the hub's tools/vm/na-vm.sh makes from git's own list, without .git), every file of the tree, walked as
    tools/check_licenses.py walks it (no build folders)."""
    r = subprocess.run(["git", "ls-files"], cwd=ROOT, capture_output=True, text=True)
    if r.returncode == 0:
        return r.stdout.split("\n")
    import check_licenses
    files, _ = check_licenses.walk(ROOT)
    return [rel for _, rel in files]


WRITE_SCAN_EXT = {".c", ".h", ".cpp", ".ino", ".py", ".sh", ".ps1", ".cmake", ".txt", ".projbuild", ".yml", ".rs",
                  ".toml", ".json", ".csv", ""}
BENCH_MAIN = "examples/led/main/main.c"
BENCH_GUARD = "#if CONFIG_EXAMPLE_FACTORY_VIRTUAL_PROVISION\n#if !CONFIG_EFUSE_VIRTUAL\n#error"


def efuse_write_problems(files, kconfig):
    """Every write of an eFuse in the repository: only the test of the LED example, inside the block of
    CONFIG_EXAMPLE_FACTORY_VIRTUAL_PROVISION that refuses to build without CONFIG_EFUSE_VIRTUAL, an option that
    depends on EFUSE_VIRTUAL. Anything else is a path to a real eFuse (the rule: no agent and no SDK ever burns one)."""
    out = []
    for rel, text in sorted(files.items()):
        lines = text.split("\n")
        for n, line in enumerate(lines):
            if not EFUSE_WRITE.search(line) or line.lstrip().startswith(("//", "*", "/*", "# ")):
                continue  # a comment only names it
            if rel != BENCH_MAIN:
                out.append("%s:%d: %s" % (rel, n + 1, line.strip()))
                continue
            stack = []  # the #if stack at this line: the call must sit under the guarded block
            for prev in lines[:n]:
                p = prev.strip()
                if p.startswith("#if"):
                    stack.append(p)
                elif p.startswith("#endif") and stack:
                    stack.pop()
            if "#if CONFIG_EXAMPLE_FACTORY_VIRTUAL_PROVISION" not in stack or BENCH_GUARD not in text:
                out.append("%s:%d: outside the virtual eFuse's block: %s" % (rel, n + 1, line.strip()))
    m = re.search(r"config EXAMPLE_FACTORY_VIRTUAL_PROVISION\n(?:[^\n]*\n)*?\s*depends on ([^\n]*)", kconfig)
    if m is None or not re.search(r"(?:^|&&)\s*EFUSE_VIRTUAL\s*(?:&&|$)", m.group(1)):
        out.append("Kconfig.projbuild: EXAMPLE_FACTORY_VIRTUAL_PROVISION does not depend on EFUSE_VIRTUAL")
    return out


class UploadCase(unittest.TestCase):
    """A build folder with the four images of the ESP32's hello world, and the core's properties for that board."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        d = self.tmp.name
        self.raw = {"tools.esptool_py.upload.pattern_args": CORE_PATTERN,
                    "tools.esptool_py.upload.pattern": CORE_UPLOAD}
        # the board's properties as the core gives them by default (boards.txt), for the ESP32
        self.props = {"build.mcu": "esp32", "build.bootloader_addr": "0x1000", "runtime.platform.path": d,
                      "build.flash_size": "4MB", "upload.speed": "921600", "upload.flags": "", "upload.erase_cmd": "",
                      "upload.extra_flags": "", "upload.tool": "esptool_py", "upload.tool.default": "esptool_py"}
        os.makedirs(os.path.join(d, "tools", "partitions"))
        for name, size in (("Hello.ino.bootloader.bin", 0x6000), ("Hello.ino.partitions.bin", 0xC00),
                           (os.path.join("tools", "partitions", "boot_app0.bin"), 0x2000),
                           ("Hello.ino.bin", 1017744)):  # the hello world's app of the ESP32 (15/10)
            self.write(name, size)

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, name, size):
        with open(os.path.join(self.tmp.name, name), "wb") as f:
            f.write(b"\xff" * size)


class ArduinoUpload(UploadCase):
    """tools/arduino_build.py's upload with the SDK's table: the plan from the core's pattern, and its check."""

    def plan(self, **changes):
        """(images by name, problems) of the upload of this board: self.props with these changes (a_b__c is a.b_c)."""
        p = dict(self.props, **{k.replace("__", "~").replace("_", ".").replace("~", "_"): v
                                for k, v in changes.items()})
        images, problems = arduino_build.upload_plan(self.raw, p, TABLE, self.tmp.name, "Hello.ino", "PORT")
        return [(o, os.path.basename(f)) for o, f in images], "\n".join(problems)

    def test_the_core_upload_keeps_the_nvs_and_devui_on_each_chip(self):
        for chip, boot in CHIPS.items():
            with self.subTest(chip=chip):
                images, problems = self.plan(build_mcu=chip, build_bootloader__addr=boot)
                self.assertEqual(images, [(int(boot, 16), "Hello.ino.bootloader.bin"),
                                          (0x8000, "Hello.ino.partitions.bin"), (CORE_BOOT_APP0, "boot_app0.bin"),
                                          (CORE_APP, "Hello.ino.bin")])
                self.assertEqual(problems, "")

    def test_the_bootloader_at_another_chips_offset_is_refused(self):
        for chip, boot in CHIPS.items():
            with self.subTest(chip=chip):
                other = "0x0" if boot == "0x1000" else "0x1000"
                self.assertIn("fora do lugar de o bootloader",
                              self.plan(build_mcu=chip, build_bootloader__addr=other)[1])

    def test_a_chip_not_checked_is_refused(self):
        self.assertIn("sem o offset do bootloader", self.plan(build_mcu="esp32p4", build_bootloader__addr="0x2000")[1])

    def test_the_core_upload_over_the_old_table_is_refused(self):
        # the control of the check: the core's own offsets with the SDK's table before F2 DP39 cover devui and the
        # nvs, and miss ota_0 and the otadata
        old = os.path.join(self.tmp.name, "old.csv")
        with open(old, "w", encoding="utf-8") as f:
            f.write(OLD_TABLE)
        command = arduino_build.expand(CORE_PATTERN, dict(self.props, **{"build.path": self.tmp.name,
                                                                         "build.project_name": "Hello.ino"}))
        images, extra = arduino_build.write_flash(command)
        self.assertEqual(extra, [])
        problems = "\n".join(arduino_build.layout_problems(images, old, FLASH, "esp32"))
        self.assertIn("cobre a partição devui", problems)
        self.assertIn("cobre a partição nvs", problems)
        self.assertIn("não no ota_0", problems)
        self.assertIn("não na otadata", problems)
        _, problems = arduino_build.upload_plan(self.raw, self.props, old, self.tmp.name, "Hello.ino", "PORT")
        self.assertIn("cobre a partição devui", "\n".join(problems))

    def test_a_changed_core_pattern_is_refused(self):
        # a core that moved the app or boot_app0.bin out of this table's places
        for old, new, why in ((" 0x10000 ", " 0x20000 ", "não no ota_0"), (" 0xe000 ", " 0xf000 ", "não na otadata")):
            with self.subTest(new=new):
                self.raw["tools.esptool_py.upload.pattern_args"] = CORE_PATTERN.replace(old, new)
                self.assertIn(why, self.plan()[1])

    def test_an_erase_of_the_whole_flash_is_refused(self):
        # EraseFlash=all (boards.txt: upload.erase_cmd=-e) erases devui with the rest, whatever the offsets
        self.assertIn("argumento inesperado no write-flash: -e", self.plan(upload_erase__cmd="-e")[1])

    def test_an_extra_image_is_refused(self):
        # PartitionScheme=esp_sr_16 of the S3 boards (upload.extra_flags, unquoted) and tinyuf2's (quoted)
        self.write("srmodels.bin", 0x1000)
        d = self.tmp.name.replace(os.sep, "/")
        for extra in (f"0xC10000 {d}/srmodels.bin", f'0x3D0000 "{d}/srmodels.bin"'):
            with self.subTest(extra=extra):
                self.assertIn("imagem que o upload do SDK não grava", self.plan(upload_extra__flags=extra)[1])

    def test_an_option_or_property_left_is_refused(self):
        self.assertIn("argumento inesperado", self.plan(upload_extra__flags="--no-verify")[1])
        del self.props["upload.erase_cmd"]
        problems = self.plan()[1]
        self.assertIn("{upload.erase_cmd}", problems)
        self.assertIn("propriedade não resolvida", problems)

    def test_another_upload_tool_is_refused(self):
        self.assertIn("ferramenta 'esptool_py_app_only'", self.plan(upload_tool_default="esptool_py_app_only")[1])
        self.raw["tools.esptool_py.upload.pattern"] = CORE_UPLOAD.replace("{upload.pattern_args}", "--chip esp32")
        self.assertIn("não usa {upload.pattern_args}", self.plan()[1])

    def test_an_image_past_the_flash_its_place_or_missing(self):
        self.assertIn("além da flash", self.plan(build_flash__size="2MB")[1])  # the table needs 4 MB
        self.assertIn("ilegível", self.plan(build_flash__size="")[1])
        self.write("Hello.ino.bin", 0x1E0000 + 1)  # one byte past ota_0, into ota_1 (16 MB: inside the flash)
        self.assertIn("fora do lugar de o ota_0", self.plan(build_flash__size="16MB")[1])
        self.write("Hello.ino.bootloader.bin", 0x7001)  # the ESP32's bootloader over the table at 0x8000
        self.assertIn("fora do lugar de o bootloader", self.plan()[1])
        os.remove(os.path.join(self.tmp.name, "Hello.ino.bin"))
        self.assertIn("ausente", self.plan()[1])

    def test_each_image_once(self):
        images = [(0x1000, "a.bootloader.bin"), (0x8000, "a.partitions.bin"), (0xE000, "boot_app0.bin")]
        self.assertIn("o upload não grava o app",
                      "\n".join(arduino_build.layout_problems(images, TABLE, FLASH, "esp32")))
        twice = images + [(0xE000, "boot_app0.bin"), (0x10000, "a.ino.bin")]
        self.assertIn("2 vez(es) a imagem boot_app0",
                      "\n".join(arduino_build.layout_problems(twice, TABLE, FLASH, "esp32")))

    def test_the_command_that_ran(self):
        # the line arduino-cli -v prints: the flasher, then esptool's arguments; an -e there is seen after the upload
        line = ('"C:/core/tools/flasher.exe" --esptool "C:/esptool.exe" --build-dir "C:/b" --chip esp32 --port "PORT" '
                '--baud 921600  --before default-reset --after hard-reset write-flash  -z --flash-mode keep '
                '--flash-freq keep --flash-size keep 0x1000 "C:/b/Hello.ino.bootloader.bin" 0x10000 '
                '"C:/b/Hello.ino.bin" ')
        self.assertEqual(arduino_build.write_flash(line),
                         ([(0x1000, "C:/b/Hello.ino.bootloader.bin"), (0x10000, "C:/b/Hello.ino.bin")], []))
        self.assertEqual(arduino_build.write_flash(line.replace("write-flash ", "write-flash -e"))[1],
                         ["argumento inesperado no write-flash: -e"])
        self.assertEqual(arduino_build.write_flash("esptool erase-flash")[1], ["o comando não tem write-flash"])
        # an offset with an option after it is no image (the option is read as one)
        self.assertEqual(arduino_build.write_flash("write-flash 0x1000 --erase-all"),
                         ([], ["argumento inesperado no write-flash: 0x1000",
                               "argumento inesperado no write-flash: --erase-all"]))


class ArduinoUploadRun(UploadCase):
    """tools/arduino_build.py's upload() with a fake arduino-cli: a refused plan never reaches `arduino-cli upload`,
    and the command it ran is checked after."""

    def setUp(self):
        super().setUp()
        self.calls, self.ran = [], None
        self.saved = arduino_build.run
        arduino_build.run = self.fake

    def tearDown(self):
        arduino_build.run = self.saved
        super().tearDown()

    def expand(self, pattern):
        return arduino_build.expand(pattern, dict(self.props, **{"build.path": self.tmp.name.replace(os.sep, "/"),
                                                                 "build.project_name": "Hello.ino",
                                                                 "serial.port": "PORT"}))

    def fake(self, cmd, log=None):
        self.calls.append(cmd)
        if "--show-properties=unexpanded" in cmd:
            out = "\n".join(f"{k}={v}" for k, v in dict(self.props, **self.raw).items())
        elif "--show-properties" in cmd:
            out = "\n".join(f"{k}={v}" for k, v in self.props.items())
        else:  # the upload: the line arduino-cli -v prints, from the core's pattern_args (or self.ran)
            args = self.raw["tools.esptool_py.upload.pattern_args"]
            out = f'"flasher.exe" --esptool "esptool.exe" {self.ran or self.expand(args)}\nHard resetting...'
        return subprocess.CompletedProcess(cmd, 0, out, "")

    def upload(self):
        return arduino_build.upload(["arduino-cli"], "esp32:esp32:esp32", "PORT", os.path.join(self.tmp.name, "Hello"),
                                    self.tmp.name, TABLE)

    def uploads(self):
        return [c for c in self.calls if "upload" in c]

    def test_the_upload_writes_the_plan(self):
        rc, log = self.upload()
        self.assertEqual(rc, 0, log)
        self.assertIn("gravado: 0x1000 Hello.ino.bootloader.bin, 0x8000 Hello.ino.partitions.bin, "
                      "0xe000 boot_app0.bin, 0x10000 Hello.ino.bin", log)
        self.assertEqual(len(self.uploads()), 1)
        # the core's own upload, the Arduino IDE's: no property of the upload changed (F2 DP39)
        self.assertNotIn("--upload-property", self.uploads()[0])

    def test_a_refused_plan_writes_nothing(self):
        self.props["upload.erase_cmd"] = "-e"  # EraseFlash=all
        rc, log = self.upload()
        self.assertEqual(rc, 1)
        self.assertIn("upload recusado (nada gravado)", log)
        self.assertEqual(self.uploads(), [])

    def test_a_command_that_is_not_the_plan(self):
        planned = self.expand(CORE_PATTERN)
        # arduino-cli ran another command than the core's properties gave (the app elsewhere), or the plan with an
        # erase in it
        for ran, why in ((planned.replace(" 0x10000 ", " 0x20000 "), "não é o planejado"),
                         (planned.replace("write-flash ", "write-flash --erase-all "),
                          "argumento inesperado no write-flash: --erase-all")):
            with self.subTest(why=why):
                self.ran = ran
                rc, log = self.upload()
                self.assertEqual(rc, 1)
                self.assertIn(why, log)


if __name__ == "__main__":
    unittest.main(verbosity=1)

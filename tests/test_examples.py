#!/usr/bin/env python3
"""The F2 examples (T12.1, scope §12.4): Olá, Formulário and Painel ao vivo, each in ESP-IDF (examples/ola, formulario,
painel) and in Arduino (arduino/examples/Ola, Formulario, Painel), on the PC:

  - the twins are one example: the Arduino one takes the page (web/) and the C files it shares (json_campos.c/.h,
    form.c/.h) from the ESP-IDF one when the library is packed (tools/pack_arduino.py, TWINS), so each lives once in
    the repository: a second copy in the Arduino folder fails here (tests/test_pack_arduino.py checks the package);
  - each sketch has the Wi-Fi line tools/arduino_build.py --wifi-from swaps for the test network, once;
  - each ESP-IDF example is a release build (no trust profile in its sdkconfig.defaults: the SDK's default, with
    gw-v1.thingface.com and the production roots), has the service's development build beside it (sdkconfig.dev,
    CONFIG_DEVUI_TRUST_DEV) and uses the SDK's partition table, so a board moves between the examples keeping its key;
    what cannot exist in a release build (the test hooks, the virtual eFuse) brings the development profile with it.
    Controls: a copy of the examples with the development profile back in one sdkconfig.defaults, or with a test
    file that lost it, is caught;
  - no example opens an access point or a local server (scope §10.2, item 12): no call that does it in any example's
    source, the earlier ones included (the port scan with the cloud down is the test, on the board). Controls: a
    copy of an example with a softAP, an HTTP server, a UDP socket, OTA by the network or mDNS is caught. The SDK's
    devui_wifi (examples/wifi-celular, arduino/examples/WifiCelular; proposal 2026-12-17-wifi-pelo-celular of the hub)
    is what the rule allows: its network always has WPA2 and a password shown on the product only, and its page
    answers on that network only; the example calls devui_wifi_setup_start, never the radio's AP nor a server;
  - the bootloader's rollback (P87, T39.5): every ESP-IDF example whose table has two OTA slots, and every example
    with devui_ota whatever its table, turns CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE on in its sdkconfig.defaults (an
    OTA never updates the bootloader: what the first flashing by cable gives is what the board keeps). Controls: a
    copy of the examples with the line taken out of one, or turned off, is caught.
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import arduino_build  # noqa: E402
import pack_arduino  # noqa: E402

# ESP-IDF folder, Arduino folder
TWINS = [("ola", "Ola"), ("formulario", "Formulario"), ("painel", "Painel")]
SOURCES = (".c", ".h", ".cpp", ".ino", ".rs")
# What opens an access point or a port that listens on the board (ESP-IDF, Arduino cores 2 and 3, esp-idf-svc, lwIP,
# sockets): the AP, the servers, UDP, OTA by the network (ArduinoOTA, 3232) and mDNS (5353)
OPENS = re.compile(r"WIFI_MODE_AP\b|WIFI_MODE_APSTA\b|WIFI_IF_AP\b|\bWIFI_AP\b|\bWIFI_AP_STA\b|softAP|"
                   r"esp_netif_create_default_wifi_ap|"
                   r"httpd_start|httpd_ssl_start|WebServer\b|WiFiServer\b|NetworkServer\b|AsyncWebServer|"
                   r"EspHttpServer|WiFiUDP\b|NetworkUDP\b|AsyncUDP\b|ArduinoOTA\b|\bMDNS\s*\.\s*begin\b|"
                   r"\bmdns_init\b|EspMdns|"
                   r"TcpListener|UdpSocket::bind|\blisten\s*\(|\blwip_listen\b|"
                   r"\bbind\s*\(\s*\w+\s*,\s*\(struct sockaddr")
SKIP_DIRS = {"build", "managed_components", "target", ".embuild", "__pycache__", ".pio"}
# the examples, and the ESPUI adapter's example and library (F2 T16.2: ESPUI's own web server is gone from it)
BASES = ("examples", os.path.join("arduino", "examples"), os.path.join("adapters", "espui", "examples"),
         os.path.join("adapters", "espui", "src"))


def read(path):
    with open(path, "rb") as f:
        return f.read()


def opens_something(root):
    """[(file, line, text)] of every source of the examples under root with a call that opens an AP or a server."""
    out = []
    for base in BASES:
        for d, dirs, files in os.walk(os.path.join(root, base)):
            dirs[:] = [x for x in dirs if x not in SKIP_DIRS]
            for name in files:
                if not name.endswith(SOURCES):
                    continue
                path = os.path.join(d, name)
                with open(path, encoding="utf-8", errors="replace") as f:
                    for n, line in enumerate(f, 1):
                        code = line.split("//", 1)[0]  # a comment that names one is no call
                        if OPENS.search(code) and not code.lstrip().startswith(("*", "/*")):
                            out.append((os.path.relpath(path, root), n, line.strip()))
    return out


class Twins(unittest.TestCase):
    def test_each_twin_takes_its_files_from_the_esp_idf_example(self):
        self.assertEqual(sorted(pack_arduino.TWINS), sorted(ino for _idf, ino in TWINS))
        for idf, ino in TWINS:
            ard = os.path.join(ROOT, "arduino", "examples", ino)
            with self.subTest(example=ino):
                places = dict((place, rel) for rel, place in pack_arduino.TWINS[ino])
                self.assertEqual(places.get("web"), f"examples/{idf}/web")  # the same page
                for place, rel in places.items():
                    self.assertTrue(os.path.exists(os.path.join(ROOT, *rel.split("/"))), rel)
                    # one copy only: the package makes the sketch's
                    self.assertFalse(os.path.exists(os.path.join(ard, place)), f"arduino/examples/{ino}/{place}")
                self.assertEqual(sorted(os.listdir(ard)), [ino + ".ino"])

    def test_each_sketch_has_the_test_wifi_line_once(self):
        for _idf, ino in TWINS:
            with self.subTest(example=ino):
                text = read(os.path.join(ROOT, "arduino", "examples", ino, ino + ".ino")).decode("utf-8")
                self.assertEqual(text.count(arduino_build.WIFI_LINE), 1)

    def test_idf_examples_use_the_sdks_table(self):
        for idf, _ino in TWINS:
            with self.subTest(example=idf):
                text = read(os.path.join(ROOT, "examples", idf, "sdkconfig.defaults")).decode("utf-8")
                m = re.search(r'^CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="([^"]+)"$', text, re.M)
                self.assertIsNotNone(m)
                table = os.path.normpath(os.path.join(ROOT, "examples", idf, m.group(1)))
                self.assertEqual(table, os.path.join(ROOT, "ports", "esp-idf", "devui", "partitions.csv"))


# What a release build refuses (devui_esp.c: an #error), so the file that turns it on brings the development profile
NOT_IN_RELEASE = re.compile(r"^CONFIG_(DEVUI_TEST_HOOKS|EFUSE_VIRTUAL)=y$", re.M)
TRUST = re.compile(r"^CONFIG_DEVUI_(TRUST_\w+|ENDPOINT_TEST)\b", re.M)
DEV = re.compile(r"^CONFIG_DEVUI_TRUST_DEV=y$", re.M)
# they take the SDK by another road and name their own endpoint: examples/hello (the Registry's component, a test
# endpoint in its sdkconfig.local) and examples/api-chamada (the cloud's HTTP API, no SDK)
NO_PROFILE = {"hello", "api-chamada"}


def trust_profile_faults(root):
    """[text] of what is wrong with the trust profile of the ESP-IDF examples under root (empty: nothing)."""
    out = []
    base = os.path.join(root, "examples")
    for ex in sorted(os.listdir(base)):
        d = os.path.join(base, ex)
        if not os.path.isfile(os.path.join(d, "sdkconfig.defaults")) or ex in NO_PROFILE:
            continue
        for name in sorted(os.listdir(d)):
            if not name.startswith("sdkconfig.") or name == "sdkconfig.local":
                continue
            text = read(os.path.join(d, name)).decode("utf-8")
            where = f"examples/{ex}/{name}"
            if name == "sdkconfig.dev":
                if not DEV.search(text):
                    out.append(f"{where}: sem CONFIG_DEVUI_TRUST_DEV=y")
            elif NOT_IN_RELEASE.search(text):
                if not DEV.search(text):
                    out.append(f"{where}: liga o que o release recusa e não traz o perfil de desenvolvimento")
            elif TRUST.search(text):
                out.append(f"{where}: escolhe um perfil de confiança (só o sdkconfig.dev e os de teste escolhem)")
        if not os.path.isfile(os.path.join(d, "sdkconfig.dev")):
            out.append(f"examples/{ex}: sem sdkconfig.dev")
    return out


class TrustProfile(unittest.TestCase):
    def test_the_examples_are_release_builds_with_a_dev_file_beside(self):
        self.assertEqual(trust_profile_faults(ROOT), [])
        # the release build is the SDK's default, not a line of the example
        kconfig = read(os.path.join(ROOT, "ports", "esp-idf", "devui", "Kconfig")).decode("utf-8")
        self.assertRegex(kconfig, r"choice DEVUI_TRUST\n(?:.*\n)*?\s+default DEVUI_TRUST_RELEASE\n")

    def test_controls_a_profile_out_of_place_is_caught(self):
        with tempfile.TemporaryDirectory() as tmp:
            shutil.copytree(os.path.join(ROOT, "examples"), os.path.join(tmp, "examples"),
                            ignore=shutil.ignore_patterns(*SKIP_DIRS, "sdkconfig.local"))
            self.assertEqual(trust_profile_faults(tmp), [])
            led = os.path.join(tmp, "examples", "led")

            def swap(name, old, new):
                path = os.path.join(led, name)
                text = read(path).decode("utf-8")
                self.assertIn(old, text)
                with open(path, "w", encoding="utf-8", newline="\n") as f:
                    f.write(text.replace(old, new))
                return text

            # the development profile back in the defaults: the example would go to the staging chain again
            keep = swap("sdkconfig.defaults", "CONFIG_PARTITION_TABLE_CUSTOM=y\n",
                        "CONFIG_DEVUI_TRUST_DEV=y\nCONFIG_PARTITION_TABLE_CUSTOM=y\n")
            self.assertEqual(len(trust_profile_faults(tmp)), 1)
            swap("sdkconfig.defaults", "CONFIG_DEVUI_TRUST_DEV=y\n", "")
            self.assertEqual(read(os.path.join(led, "sdkconfig.defaults")).decode("utf-8"), keep)
            # the test file without the profile: its build would stop at the port's #error
            swap("sdkconfig.test", "CONFIG_DEVUI_TRUST_DEV=y\n", "")
            self.assertEqual(len(trust_profile_faults(tmp)), 1)
            swap("sdkconfig.test", "CONFIG_DEVUI_TEST_HOOKS=y\n", "CONFIG_DEVUI_TRUST_DEV=y\nCONFIG_DEVUI_TEST_HOOKS=y\n")
            # the development file gone, or emptied
            os.remove(os.path.join(led, "sdkconfig.dev"))
            self.assertEqual(len(trust_profile_faults(tmp)), 1)
            with open(os.path.join(led, "sdkconfig.dev"), "w", encoding="utf-8") as f:
                f.write("# nothing\n")
            self.assertEqual(len(trust_profile_faults(tmp)), 1)


class MbedtlsOfTheSdk(unittest.TestCase):
    """F2 DP45 (c): every ESP-IDF example (and the Rust one) has the same mbedTLS settings, those of what the SDK
    uses (a TLS 1.2 client, ECDSA P-256), so none drifts back to the IDF's default, ~25 KB bigger on the C6. Out of
    it, the examples that do not run the SDK (NOT_SDK): examples/api-chamada calls the cloud's HTTP API (F3 B18), whose
    edge sends a chain signed by a P-384 key (GTS Root R4), so it keeps the IDF's mbedTLS, with P-384. The examples
    with devui_ota (P87) have the same cut less one line: the firmware's storage (Cloudflare R2) sends a chain with
    P-384 roots too, so P-384 stays on (devui_ota does not build without it), and so does the bundle of CAs. The
    examples with devui_file (1.14.0) too: the upload goes to that same storage."""

    NOT_SDK = {"api-chamada"}
    P384 = "CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED=n"

    @staticmethod
    def mbedtls(path):
        text = read(path).decode("utf-8")
        return [ln for ln in text.splitlines() if ln.startswith("CONFIG_MBEDTLS_")]

    def test_the_examples_have_the_same_mbedtls_settings(self):
        examples = sorted(e for e in os.listdir(os.path.join(ROOT, "examples"))
                          if os.path.isfile(os.path.join(ROOT, "examples", e, "sdkconfig.defaults"))
                          and e not in self.NOT_SDK)
        self.assertGreaterEqual(len(examples), 7)
        want = self.mbedtls(os.path.join(ROOT, "examples", "led", "sdkconfig.defaults"))
        for line in ("CONFIG_MBEDTLS_TLS_CLIENT_ONLY=y", "CONFIG_MBEDTLS_KEY_EXCHANGE_RSA=n",
                     "CONFIG_MBEDTLS_SSL_RENEGOTIATION=n", "CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED=n"):
            self.assertIn(line, want)
        for curve in ("SECP256R1", "CURVE25519"):  # the curves of the handshake, as negotiated before (D6)
            self.assertNotIn(f"CONFIG_MBEDTLS_ECP_DP_{curve}_ENABLED=n", want)
        # with the P-384 roots of the storage: the firmware's download (devui_ota) and the files' upload (devui_file)
        ota = set(ota_examples(ROOT)) | set(file_examples(ROOT))
        self.assertIn("ota", ota)
        self.assertIn("arquivo", ota)
        for e in examples:
            with self.subTest(example=e):
                got = self.mbedtls(os.path.join(ROOT, "examples", e, "sdkconfig.defaults"))
                self.assertEqual(got, [ln for ln in want if ln != self.P384] if e in ota else want)
                if e in ota:
                    self.assertNotIn("CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=n", got)

    def test_the_api_caller_keeps_p384(self):
        # the cut of the SDK's examples would break its handshake with the API's edge (README.md of the example)
        for e in self.NOT_SDK:
            with self.subTest(example=e):
                lines = self.mbedtls(os.path.join(ROOT, "examples", e, "sdkconfig.defaults"))
                self.assertIn("CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y", lines)
                self.assertNotIn("CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED=n", lines)


def sdkconfig_defaults(root, example):
    with open(os.path.join(root, "examples", example, "sdkconfig.defaults"), encoding="utf-8") as f:
        return f.read()


def idf_examples(root):
    """The ESP-IDF examples: a folder of examples/ with a sdkconfig.defaults and a CMakeLists.txt (or a Cargo.toml:
    the Rust one, whose esp-idf-sys reads the same file)."""
    out = []
    for e in sorted(os.listdir(os.path.join(root, "examples"))):
        d = os.path.join(root, "examples", e)
        if os.path.isfile(os.path.join(d, "sdkconfig.defaults")) and (
                os.path.isfile(os.path.join(d, "CMakeLists.txt")) or os.path.isfile(os.path.join(d, "Cargo.toml"))):
            out.append(e)
    return out


def examples_with(root, component, crate):
    """The examples that build a component of the SDK (named in a requirement of one of their CMakeLists.txt, or the
    Rust one with its crate among its dependencies)."""
    out = []
    for e in idf_examples(root):
        cargo = os.path.join(root, "examples", e, "Cargo.toml")
        if os.path.isfile(cargo):
            with open(cargo, encoding="utf-8") as f:
                if re.search(rf"(?m)^{re.escape(crate)}\s*=", f.read()):
                    out.append(e)
                    continue
        for d, dirs, files in os.walk(os.path.join(root, "examples", e)):
            dirs[:] = [x for x in dirs if x not in SKIP_DIRS]
            if "CMakeLists.txt" in files:
                with open(os.path.join(d, "CMakeLists.txt"), encoding="utf-8") as f:
                    if re.search(rf"REQUIRES[^)]*\b{re.escape(component)}\b", f.read()):
                        out.append(e)
                        break
    return out


def ota_examples(root):
    """The examples that build devui_ota (the crate devui-ota in the Rust one, 1.6.0)."""
    return examples_with(root, "devui_ota", "devui-ota")


def file_examples(root):
    """The examples that build devui_file (the crate devui-file in the Rust one, 1.14.0): the upload goes to the same
    storage as the firmware's download, with the same P-384 roots."""
    return examples_with(root, "devui_file", "devui-file")


def table_has_ota_slots(root, example):
    """Whether the example's partition table (CONFIG_PARTITION_TABLE_CUSTOM_FILENAME, relative to its folder) has
    ota_0 and ota_1; a built-in table (single app) has none."""
    m = re.search(r'^CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="([^"]+)"$', sdkconfig_defaults(root, example), re.M)
    if m is None:
        return False
    with open(os.path.normpath(os.path.join(root, "examples", example, m.group(1))), encoding="utf-8") as f:
        subtypes = {ln.split(",")[2].strip() for ln in f
                    if ln.strip() and not ln.lstrip().startswith("#") and ln.count(",") >= 2}
    return {"ota_0", "ota_1"} <= subtypes


def without_rollback(root):
    """[example] of the ones that must have the bootloader's rollback (OTA slots in the table, or devui_ota) and do
    not turn it on in their sdkconfig.defaults."""
    must = set(ota_examples(root)) | {e for e in idf_examples(root) if table_has_ota_slots(root, e)}
    return sorted(e for e in must if not re.search(r"^CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y$",
                                                   sdkconfig_defaults(root, e), re.M))


class RollbackInTheBootloader(unittest.TestCase):
    """P87, T39.5: the bootloader is never updated by an OTA, so the rollback has to come from the first flashing."""

    def test_every_example_with_ota_slots_has_the_rollback(self):
        self.assertGreaterEqual(len([e for e in idf_examples(ROOT) if table_has_ota_slots(ROOT, e)]), 11)
        self.assertEqual(ota_examples(ROOT), ["ota", "rust"])  # the Rust one by the crate devui-ota (1.6.0)
        self.assertFalse(table_has_ota_slots(ROOT, "hello"))  # single app: no OTA slot, nothing to ask
        self.assertEqual(without_rollback(ROOT), [])

    def _copy(self):
        """A copy of examples/ and of the SDK's table, which the examples name by a relative path."""
        tmp = tempfile.mkdtemp(prefix="devui-rb-")
        self.addCleanup(shutil.rmtree, tmp, True)
        shutil.copytree(os.path.join(ROOT, "examples"), os.path.join(tmp, "examples"),
                        ignore=shutil.ignore_patterns(*SKIP_DIRS))
        os.makedirs(os.path.join(tmp, "ports", "esp-idf", "devui"))
        shutil.copy2(os.path.join(ROOT, "ports", "esp-idf", "devui", "partitions.csv"),
                     os.path.join(tmp, "ports", "esp-idf", "devui", "partitions.csv"))
        return tmp

    def _edit(self, path, old, new):
        with open(path, encoding="utf-8") as f:
            text = f.read()
        self.assertIn(old, text)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text.replace(old, new, 1))

    def test_control_the_ota_example_without_the_rollback_is_caught(self):
        tmp = self._copy()
        self._edit(os.path.join(tmp, "examples", "ota", "sdkconfig.defaults"),
                   "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y\n", "")
        self.assertEqual(without_rollback(tmp), ["ota"])

    def test_control_the_rollback_turned_off_is_caught(self):
        tmp = self._copy()
        self._edit(os.path.join(tmp, "examples", "ola", "sdkconfig.defaults"),
                   "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y", "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=n")
        self.assertEqual(without_rollback(tmp), ["ola"])

    def test_control_devui_ota_in_a_single_app_example_still_asks_for_it(self):
        # examples/hello has a single-app table (no OTA slot): with devui_ota it must have the rollback too
        tmp = self._copy()
        self._edit(os.path.join(tmp, "examples", "hello", "main", "CMakeLists.txt"), "REQUIRES ", "REQUIRES devui_ota ")
        self.assertEqual(ota_examples(tmp), ["hello", "ota", "rust"])
        self.assertEqual(without_rollback(tmp), ["hello"])


class ApiCallerKeepsTheKey(unittest.TestCase):
    """examples/api-chamada (F3 B18) carries a device key: the TLS is checked (the bundle, no skip of the name, HTTPS
    only), no redirect takes the key elsewhere, and the HTTP client's DEBUG dump of the request ("Write header", the
    Authorization line included) stays off even in a build with the log level raised."""

    def source(self):
        with open(os.path.join(ROOT, "examples", "api-chamada", "main", "main.c"), encoding="utf-8") as f:
            return f.read()

    def test_the_key_stays_out_of_logs_and_redirects(self):
        src = self.source()
        self.assertIn(".crt_bundle_attach = esp_crt_bundle_attach", src)
        self.assertIn(".disable_auto_redirect = true", src)
        self.assertNotIn("skip_cert_common_name_check", src)
        self.assertNotIn("http://", src)
        self.assertTrue(re.search(r'esp_log_level_set\("HTTP_CLIENT", ESP_LOG_(INFO|WARN|ERROR|NONE)\)', src),
                        "o log do cliente HTTP não está preso em INFO")
        # the key reaches only the Authorization header, never a print
        for line in src.splitlines():
            if "CONFIG_API_CHAMADA_KEY" in line and re.search(r"(?<![a-z])printf|ESP_LOG", line):
                self.fail("a chave num print: " + line.strip())

    def test_no_answer_keeps_the_nonce_and_waits_the_default(self):
        """B12: the api's "no answer from the device" is 424 sem_resposta, and a 504 that still arrives is the edge's:
        both may have run, so both keep the nonce for the next press (never a repeat by itself). B13: the cloud's
        wait defaults to 10000 ms, the most it allows."""
        src = self.source()
        body = re.search(r"static bool explain\(int status\)\s*\{(.*?)\n\}", src, re.S).group(1)
        keeps = {}
        pending = []
        for status, block in re.findall(r"case (\d+):(.*?)(?=case \d+:|default:|$)", body, re.S):
            pending.append(int(status))
            if "return" in block:
                for s in pending:
                    keeps[s] = "return true" in block
                pending = []
        self.assertTrue(keeps.get(424), "o 424 sem_resposta não guarda o nonce")
        self.assertTrue(keeps.get(504), "o 504 da borda não guarda o nonce")
        self.assertEqual([s for s, k in keeps.items() if k], [424, 504], "outro código guarda o nonce")
        with open(os.path.join(ROOT, "examples", "api-chamada", "main", "Kconfig.projbuild"), encoding="utf-8") as f:
            kconfig = f.read()
        m = re.search(r"config API_CHAMADA_TIMEOUT_MS\b.*?range (\d+) (\d+)\s+default (\d+)", kconfig, re.S)
        self.assertEqual(m.groups(), ("1000", "10000", "10000"), "o prazo padrão não é 10000")


class NoOpenPort(unittest.TestCase):
    def test_no_example_opens_an_ap_or_a_server(self):
        self.assertEqual(opens_something(ROOT), [])

    def _planted(self, rel, line):
        """A copy of the examples with one line added to rel: the check must name it."""
        tmp = tempfile.mkdtemp(prefix="devui-ex-")
        try:
            for base in BASES:
                shutil.copytree(os.path.join(ROOT, base), os.path.join(tmp, base),
                                ignore=shutil.ignore_patterns(*SKIP_DIRS))
            with open(os.path.join(tmp, rel), "a", encoding="utf-8") as f:
                f.write("\n" + line + "\n")
            return opens_something(tmp)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)

    def test_control_the_espui_adapter_is_read(self):
        found = self._planted(os.path.join("adapters", "espui", "src", "ESPUI.cpp"),
                              "static AsyncWebServer server(80);")
        self.assertTrue(any("ESPUI.cpp" in f and "AsyncWebServer" in t for f, _, t in found), found)

    def test_control_a_softap_is_caught(self):
        found = self._planted(os.path.join("arduino", "examples", "Ola", "Ola.ino"),
                              'void abrir() { WiFi.softAP("placa"); }')
        self.assertEqual([f[0] for f in found], [os.path.join("arduino", "examples", "Ola", "Ola.ino")])

    def test_control_an_http_server_is_caught(self):
        found = self._planted(os.path.join("examples", "painel", "main", "main.c"),
                              "static void abrir(httpd_handle_t *h, httpd_config_t *c) { httpd_start(h, c); }")
        self.assertEqual([f[0] for f in found], [os.path.join("examples", "painel", "main", "main.c")])

    def test_control_a_station_and_ap_mode_is_caught(self):
        found = self._planted(os.path.join("examples", "comum", "exemplo_wifi.c"),
                              "static void ap(void) { esp_wifi_set_mode(WIFI_MODE_APSTA); }")
        self.assertEqual(len(found), 1)

    def test_control_what_else_listens_is_caught(self):
        # an AP by the mode alone, the Arduino core 3's server and UDP, OTA by the network (3232) and mDNS (5353): each
        # opens a port on the board too
        ino = os.path.join("arduino", "examples", "Painel", "Painel.ino")
        c = os.path.join("examples", "formulario", "main", "main.c")
        for rel, line in [(ino, "void a() { WiFi.mode(WIFI_AP); }"), (ino, "void a() { WiFi.mode(WIFI_AP_STA); }"),
                          (ino, "NetworkServer servidor(80);"), (ino, "WiFiServer servidor(80);"),
                          (ino, "NetworkUDP udp;"), (ino, "WiFiUDP udp;"), (ino, "AsyncUDP udp;"),
                          (ino, "void a() { ArduinoOTA.begin(); }"), (ino, "void a() { MDNS.begin(\"placa\"); }"),
                          (c, "static void a(void) { mdns_init(); }"),
                          (c, "static void a(void) { httpd_ssl_start(NULL, NULL); }")]:
            with self.subTest(line=line):
                self.assertEqual([f[0] for f in self._planted(rel, line)], [rel])

    def test_a_comment_is_no_call(self):
        self.assertEqual(self._planted(os.path.join("examples", "ola", "main", "main.c"),
                                       "/* never httpd_start() here */"), [])


class PhoneFeatures(unittest.TestCase):
    """The examples of the guide of the phone's features (docs/recursos-do-celular.md): what the product would declare
    (examples/celular/celular.json, and each declaration written in the guide, in both languages) follows the cloud's rules,
    the interface names no Bluetooth service out of it and passes the packer, and the guide has the three sketches."""

    FEATURES = ("notice", "alert", "alarm", "location", "sos", "ble")
    SKETCHES = ("AvisoNoCelular", "AlertaNoCelular", "AlarmesDaPlaca")
    GUIDES = ("docs/recursos-do-celular.md", "docs/en/recursos-do-celular.md")

    @staticmethod
    def text(rel):
        return read(os.path.join(ROOT, *rel.split("/"))).decode("utf-8")

    def faults(self, decl):
        """[text] of what the cloud would refuse in a declaration."""
        out = []
        if set(decl) - {"phone", "kinds"} or not decl.get("phone"):
            out.append("campos")
        for name, f in decl.get("phone", {}).items():
            if name not in self.FEATURES or set(f) - {"services"} != {"pt", "en"}:
                out.append(name)
            elif not all(1 <= len(f[k]) <= 120 for k in ("pt", "en")):
                out.append(f"{name}: tamanho")
            services = f.get("services")
            if (name == "ble") != (services is not None) or \
                    services is not None and not (1 <= len(services) <= 4 and
                                                  all(re.fullmatch(r"[0-9a-f]{4}", s) for s in services)):
                out.append(f"{name}: services")
        for kind, f in decl.get("kinds", {}).items():
            if not (kind.isdigit() and int(kind) <= 255) or set(f) != {"pt", "en"} or \
                    not all(1 <= len(v) <= 60 for v in f.values()):
                out.append(f"kinds {kind}")
        return out

    def test_the_declarations_follow_the_rules(self):
        whole = json.loads(self.text("examples/celular/celular.json"))
        self.assertEqual((self.faults(whole), sorted(whole["phone"])), ([], sorted(self.FEATURES)))
        for guide in self.GUIDES:
            text = self.text(guide)
            blocks = [json.loads(b) for b in re.findall(r"^```json\n(.*?)^```", text, re.S | re.M)]
            blocks += [{"phone": blocks[0]["phone"], **json.loads("{%s}" % k)} for k in re.findall(r'`("kinds": .*?)`', text)]
            self.assertEqual([self.faults(b) for b in blocks], [[], []], guide)
        # controls
        for bad in ({"phone": {}}, {"phone": {"notice": {"pt": "x"}}}, {"phone": {"ble": {"pt": "x", "en": "x"}}},
                    {"phone": {"alarm": {"pt": "x" * 121, "en": "x"}}}, {"phone": {"push": {"pt": "x", "en": "x"}}}):
            self.assertEqual(len(self.faults(bad)), 1, bad)

    def test_the_interface_stays_in_the_declaration_and_packs(self):
        web = os.path.join(ROOT, "examples", "celular", "web")
        declared = json.loads(self.text("examples/celular/celular.json"))["phone"]["ble"]["services"]
        used = re.findall(r"service: '([^']+)'", self.text("examples/celular/web/bluetooth.js"))
        self.assertTrue(used and set(used) <= set(declared), used)
        # each part of the page asks for a feature that is declared
        parts = re.findall(r"mostrarSeHouver\('(\w+)', '(\w+)'\)",
                           "".join(self.text(f"examples/celular/web/{f}") for f in sorted(os.listdir(web)) if f != "celular.js"))
        self.assertEqual(sorted(f for _p, f in parts), ["alarm", "ble", "location", "sos"])
        page = self.text("examples/celular/web/index.html")
        for part, _f in parts:
            self.assertIn(f'<section id="{part}" hidden>', page)
        with tempfile.TemporaryDirectory() as tmp:
            r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "devui_pack.py"), web, os.path.join(tmp, "b.dvu")],
                               capture_output=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_the_guide_has_the_sketches(self):
        for name in self.SKETCHES:
            sketch = self.text(f"arduino/examples/{name}/{name}.ino")
            self.assertEqual(sketch.count(arduino_build.WIFI_LINE), 1, name)
            for guide in self.GUIDES:
                self.assertIn(f"(../arduino/examples/{name}/{name}.ino)", self.text(guide))

    def test_the_limits_of_the_guide_are_the_clouds(self):
        """The numbers of the cloud, row by row (recursos-1.md §2, §3 and §5.3): a person's notices and alerts are counted
        apart, and what the product declares only reaches a board at its next connection."""
        limits = [[5, 10, 50], [3, 10], [200], [50], [64], [60], [30], [20]]
        for guide, title, again in zip(self.GUIDES, ("Limites", "Limits"), ("Desligue e ligue a placa", "Turn the board off and on")):
            text = self.text(guide)
            table = re.search(rf"^## {title}\n\n((?:\|.*\n)+)", text, re.M).group(1).splitlines()[2:]
            self.assertEqual([[int(n) for n in re.findall(r"\d+", row.split("|")[2])] for row in table], limits, guide)
            self.assertEqual(text.count(again), 2, guide)


if __name__ == "__main__":
    unittest.main()

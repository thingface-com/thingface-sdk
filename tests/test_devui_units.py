#!/usr/bin/env python3
"""Tests of tools/devui_units.py (`devui units register`): the board's identity line read from a fake serial port
(split, corrupted, with the port going away in the restart, never arriving), checked against its own public key before
anything is sent, and the pre-registration against a fake API of the standard library, with each answer of the contract
(thingface-server-cs, PreRegistro/LineBatch.cs and Preregs.cs) turned into its exit code. The pre-registration key comes
from the environment or a file, never the command line, and neither it nor the QR's secret goes in any output. No board
and no pyserial are needed: the port is opened by a function the test gives."""

import base64
import contextlib
import hashlib
import http.server
import io
import json
import os
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import devui  # noqa: E402
import devui_units  # noqa: E402

CLI = os.path.join(ROOT, "tools", "devui.py")
KEY = "tfu_" + "abcdefghijklmnopqrstuvwxyz" + "_" + "Ab0-_" * 8 + "xyz"
PKEY = "pk_teste"
PUB = b"\x04" + bytes(range(64))
DEVICE = base64.b32encode(hashlib.sha256(PUB).digest()[:16]).decode().lower().rstrip("=")
LINE = f"I (812) devui: identity {DEVICE} pk={PUB.hex()}\r\n".encode()  # up to the 1.27.0
MARK = hashlib.sha256(PKEY.encode()).hexdigest()[:16]


def marked(mark, tail=b"\r\n"):
    """The line of the 1.28.0, with the mark of the firmware's project_key"""
    return LINE.rstrip() + f" product={mark}".encode() + tail


# what the ports write before that line when the board had another product's firmware (ESP-IDF, with its colours, and
# ESP8266), and with keep_on_product_change, where nothing changes
OTHER = "W (790) devui: firmware de outro produto: reset de fábrica assim que a conexão abrir (a placa sai da conta)\r\n"
KEPT = "W devui: firmware de outro produto (keep_on_product_change): identidade, dono e produto ficam\r\n"
SECRET = "segredodoqrsegredodoqr2222"


class Port:
    """A fake serial port: gives the chunks (an exception is raised, as a port that went away) and keeps the lines."""

    def __init__(self, chunks):
        self.chunks, self.dtr, self._rts, self.pulses, self.closed = list(chunks), None, False, 0, False
        self.flushed = 0

    @property
    def rts(self):
        return self._rts

    @rts.setter
    def rts(self, v):
        if self._rts and not v:
            self.pulses += 1
        self._rts = v

    def reset_input_buffer(self):
        self.flushed += 1

    def read(self, _n):
        if not self.chunks:
            return b""
        c = self.chunks.pop(0)
        if isinstance(c, Exception):
            raise c
        return c

    def close(self):
        self.closed = True


class Api(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        self.server.requests.append((self.path, dict(self.headers.items()), body))
        status, headers, out = self.server.reply
        out = json.dumps(out).encode()
        self.send_response(status)
        for k, v in headers.items():
            self.send_header(k, v)
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)

    def log_message(self, *a):
        pass


def accepted(device=DEVICE):
    return 201, {}, {"accepted": [{"line": 1, "device_id": device, "tail": device[-6:], "label": "", "secret": SECRET,
                                   "url": f"https://app.exemplo/q/p/{device}#{SECRET}"}],
                     "refused": [], "awaiting": 1, "max": 10}


def refused(error):
    return 201, {}, {"accepted": [], "refused": [{"line": 1, "device_id": DEVICE, "error": error}], "awaiting": 0,
                     "max": 10}


class UnitsTest(unittest.TestCase):
    def setUp(self):
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Api)
        self.srv.requests, self.srv.reply = [], accepted()
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.api = f"http://127.0.0.1:{self.srv.server_address[1]}"
        self.opened = []

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()

    def run_units(self, *ports, extra=(), key=KEY, wait="5", project=PKEY):
        """Runs `units register` with these ports, one for each time the CLI opens it (an exception: it did not open)."""
        ports = list(ports)

        def open_port(name, baud):
            p = ports.pop(0) if ports else OSError("sem porta")
            self.opened.append((name, baud))
            if isinstance(p, Exception):
                raise p
            return p

        env = {k: v for k, v in os.environ.items() if k != devui_units.KEY_ENV}
        if key is not None:
            env[devui_units.KEY_ENV] = key
        out, err = io.StringIO(), io.StringIO()
        argv = ["register", "--port", "COMx", "--project-key", project, "--api", self.api, "--wait", wait, *extra]
        with mock.patch.dict(os.environ, env, clear=True), mock.patch.object(devui_units, "PAUSE", 0.001), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = devui_units.main(argv, open_port)
        for text in (out.getvalue(), err.getvalue()):
            self.assertNotIn(KEY, text)
            self.assertNotIn(SECRET, text)
        return rc, out.getvalue(), err.getvalue()

    def test_reads_the_board_and_registers_it(self):
        p = Port([b"ets Jul 29 2019\r\n\xff\xfe", LINE])
        rc, out, err = self.run_units(p, extra=("--label", "lote 1"))
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(out, DEVICE + "\n")
        self.assertEqual((p.pulses, p.closed, p.flushed), (1, True, 1))
        (path, headers, body), = self.srv.requests
        self.assertEqual(path, f"/v1/products/{PKEY}/units")
        self.assertEqual(headers["Authorization"], f"Bearer {KEY}")
        self.assertTrue(headers["User-Agent"].startswith("devui-cli/"))
        self.assertEqual(json.loads(body), {"units": [{"device_id": DEVICE, "public_key": PUB.hex(),
                                                       "label": "lote 1"}]})

    def test_the_line_in_pieces_and_the_port_that_goes_away_in_the_restart(self):
        gone, back = Port([OSError("sumiu")]), Port([LINE[:40], LINE[40:90], LINE[90:]])
        rc, out, err = self.run_units(gone, OSError("ainda não voltou"), back)
        self.assertEqual((rc, out), (devui.OK, DEVICE + "\n"), err)
        self.assertTrue(gone.closed)
        self.assertEqual(back.pulses, 0)  # restarted once, never again when the port comes back

    def test_no_reset_leaves_the_lines_alone(self):
        p = Port([LINE])
        rc, _, err = self.run_units(p, extra=("--no-reset",))
        self.assertEqual((rc, p.pulses), (devui.OK, 0))
        self.assertIn("reset", err)

    def test_a_line_that_does_not_match_its_key_is_not_sent(self):
        other = LINE.replace(PUB.hex()[-4:].encode(), b"0000")
        rc, out, err = self.run_units(Port([other]), wait="0.3")
        self.assertEqual((rc, out, self.srv.requests), (devui_units.BOARD, "", []))
        self.assertIn("não confere", err)
        # and the good line after a corrupted one is taken
        rc, _, _ = self.run_units(Port([other, LINE]))
        self.assertEqual(rc, devui.OK)

    def test_the_board_about_to_change_its_identity_is_not_registered(self):
        for chunks in ([OTHER.encode() + LINE], [b"\x1b[0;33m" + OTHER.encode()[:60], OTHER.encode()[60:], LINE],
                       [OTHER.encode(), b"x" * 2000, marked(MARK)]):
            with self.subTest(len(chunks)):
                rc, out, err = self.run_units(Port(chunks))
                self.assertEqual((rc, out, self.srv.requests), (devui_units.BOARD, "", []))
                self.assertIn("outro produto", err)
        rc, _, err = self.run_units(Port([KEPT.encode() + LINE]))  # the identity stays: registered
        self.assertEqual(rc, devui.OK, err)

    def test_the_firmware_of_another_product_is_refused_by_the_mark(self):
        other = hashlib.sha256(b"pk_outro").hexdigest()[:16]
        for chunks in ([marked(other)], [LINE.rstrip(), b" product=" + other[:5].encode(), other[5:].encode() + b"\n"]):
            with self.subTest(len(chunks)):
                rc, out, err = self.run_units(Port(chunks))
                self.assertEqual((rc, out, self.srv.requests), (devui_units.BOARD, "", []))
                self.assertIn(PKEY, err)
        for line in (marked(MARK), marked(MARK, b"\x1b[0m\n")):  # with the log's colours too
            rc, out, err = self.run_units(Port([line]))
            self.assertEqual((rc, out), (devui.OK, DEVICE + "\n"), err)

    def test_a_port_that_fails_with_the_errors_of_linux(self):
        class TermiosError(Exception):  # termios.error is no OSError, and pyserial lets it out of reset_input_buffer
            pass

        class Broken(Port):
            def reset_input_buffer(self):
                raise TermiosError(5, "Input/output error")

        gone = Broken([])
        with mock.patch.object(devui_units, "PORT_ERRORS", (OSError, ValueError, TermiosError), create=True):
            rc, _, err = self.run_units(gone, wait="0.3")
            self.assertEqual((rc, self.srv.requests), (devui_units.BOARD, []), err)
            self.assertTrue(gone.closed)
            rc, _, err = self.run_units(Broken([]), Port([LINE]))  # the port came back
            self.assertEqual(rc, devui.OK, err)

    @unittest.skipIf(sys.platform == "win32", "sem termios no Windows")
    def test_termios_is_among_the_errors(self):
        import termios
        self.assertIn(termios.error, devui_units.PORT_ERRORS)

    def test_the_warnings_are_the_ports(self):
        for port in (("ports", "esp-idf", "devui", "devui_esp.c"), ("arduino", "src", "devui_esp8266.cpp")):
            with open(os.path.join(ROOT, *port), encoding="utf-8") as f:
                src = f.read()
            self.assertRegex(src, devui_units.OTHER_PRODUCT.pattern.replace(".", "[^ ]"), port)
            self.assertIn(KEPT.split("devui: ")[1].strip(), src)

    def test_a_silent_board_and_a_port_that_does_not_open(self):
        rc, _, err = self.run_units(Port([b"hello world\n"]), wait="0.3")
        self.assertEqual(rc, devui_units.BOARD)
        self.assertIn("identity", err)
        rc, _, err = self.run_units(OSError("acesso negado"))
        self.assertEqual(rc, devui_units.BOARD)
        self.assertIn("COMx", err)
        self.assertEqual(self.srv.requests, [])

    def test_already_registered_is_a_success(self):
        self.srv.reply = refused("already_registered")
        rc, out, err = self.run_units(Port([LINE]))
        self.assertEqual((rc, out), (devui.OK, DEVICE + "\n"))
        self.assertIn("já estava", err)

    def test_refusals_of_the_cloud(self):
        for reply, code, text in [
            (refused("owned"), devui.BUNDLE_REFUSED, "Placas para reconhecer"),
            (refused("invalid_label"), devui.BUNDLE_REFUSED, "invalid_label"),
            ((401, {}, {"error": "unauthorized"}), devui.KEY_REFUSED, "401"),
            ((409, {}, {"error": "prereg_limit", "max": 20, "awaiting": 20}), devui.BUNDLE_REFUSED, "20 de 20"),
            ((400, {}, {"error": "invalid_body"}), devui.BUNDLE_REFUSED, "invalid_body"),
            ((429, {"Retry-After": "61"}, {}), devui.DAILY_LIMIT, "1 min 1 s"),
            ((503, {}, {"error": "unavailable"}), devui.UNAVAILABLE, "503"),
            ((403, {}, {}), devui.UNEXPECTED, "403"),
            ((404, {}, {}), devui.UNEXPECTED, "404"),
            ((302, {"Location": "/outro"}, {}), devui.UNEXPECTED, "redirecionamento"),
            ((201, {}, {"accepted": [], "refused": []}), devui.UNEXPECTED, "não disse"),
            (accepted("a" * 26), devui.UNEXPECTED, "não disse"),
            ((201, {}, []), devui.UNEXPECTED, "não disse"),
        ]:
            with self.subTest(text):
                self.srv.reply = reply
                rc, out, err = self.run_units(Port([LINE]))
                self.assertEqual((rc, out), (code, ""), err)
                self.assertIn(text, err)

    def test_the_key_is_checked_before_the_board_is_touched(self):
        for key in (None, "", "bwk_" + KEY[4:], KEY + "x"):
            with self.subTest(key and key[:4]):
                rc, _, _ = self.run_units(Port([LINE]), key=key)
                self.assertEqual(rc, devui.NO_KEY)
        rc, _, _ = self.run_units(Port([LINE]), project="pk/../x")
        self.assertEqual(rc, devui.USAGE)
        rc, _, _ = self.run_units(Port([LINE]), extra=("--label", "a\nb"))
        self.assertEqual(rc, devui.USAGE)
        rc, _, _ = self.run_units(Port([LINE]), extra=("--label", KEY))
        self.assertEqual(rc, devui.USAGE)
        self.assertEqual((self.opened, self.srv.requests), ([], []))

    def test_the_key_of_a_file(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "k")
            with open(path, "w", encoding="utf-8") as f:
                f.write(KEY + "\n")
            rc, _, err = self.run_units(Port([LINE]), extra=("--key-file", path), key=None)
        self.assertEqual(rc, devui.OK, err)

    def test_through_the_cli(self):
        env = {**os.environ, "PYTHONIOENCODING": "utf-8"}

        def cli(*args):
            r = subprocess.run([sys.executable, CLI, *args], env=env, capture_output=True, text=True, encoding="utf-8",
                               timeout=60)
            return r.returncode, r.stdout + r.stderr

        rc, text = cli("units", "register", "--help")
        self.assertEqual(rc, 0, text)
        self.assertIn("--no-reset", text)
        self.assertIn("units", cli("--help")[1])
        self.assertEqual(cli("units")[0], devui.USAGE)
        # the pre-registration key on the command line of any command: refused, never echoed
        for args in (("units", "register", "--port", "x", "--project-key", KEY), ("publish", KEY)):
            rc, text = cli(*args)
            self.assertEqual(rc, devui.USAGE)
            self.assertIn("linha de comando", text)
            self.assertNotIn(KEY, text)

    @unittest.skipUnless(os.path.isdir(os.path.join(ROOT, "..", "thingface-server-cs")), "sem o servidor ao lado")
    def test_the_contract_is_the_servers(self):
        base = os.path.join(ROOT, "..", "thingface-server-cs", "src", "ThingFace.Desenvolvedor", "PreRegistro")
        with open(os.path.join(base, "PreregModel.cs"), encoding="utf-8") as f:
            model = f.read()
        self.assertIn('KeyPrefix = "tfu_"', model)
        for code in ("already_registered", "owned"):
            self.assertIn(f'"{code}"', model)
        with open(os.path.join(base, "LineBatch.cs"), encoding="utf-8") as f:
            batch = f.read()
        self.assertIn('Prefix = "/v1/products/"', batch)
        self.assertIn('Suffix = "/units"', batch)


if __name__ == "__main__":
    unittest.main()

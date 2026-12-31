#!/usr/bin/env python3
"""Tests of tools/devui.py, the publishing CLI (F2 T4.4): `pack` gives the packer's own files, and `publish`, against
a fake API of the standard library, sends the packer's container to the route of T4.3 with the key and its own
User-Agent, and turns each answer of the contract (thingface-server-cs, Publicacao/Publish.cs) into its exit code:
201, 401, 413, 422, 451, 429 with Retry-After, 503. The key comes from the environment or a file, never the command
line; with no key (nor OIDC) nothing is sent. With no key, the OIDC of the CI (T4.5): the fake GitHub Actions gives
its token only for the audience asked for and to the runner's token, the fake exchange gives the credential only for
that token, and the publication goes with the credential; the token given by the environment or a file, the key
first, the exchange's 404, 401 and 429, and no token nor credential in any output. When the server's source is beside
the SDK (THINGFACE_SERVER_CS_DIR, or a sibling thingface-server-cs; the Rust's thingface-server until its shutdown,
T13.6), the routes, the key's format and the signed message are compared with it, and the OIDC's audience with the
services' model config of the hub (THINGFACE_HUB_DIR, or a sibling thingface-hub).

The signature (F3 T4.2, spec §13c.3 of thingface-hub): tools/devui_sign.py against the test vectors of RFC 8032
and, when OpenSSL is on the PATH, against OpenSSL itself (the key `keygen` writes, the public key it prints and the
signature of a publication); `publish --sign-key` sends the canonical manifest and the 72 bytes that verify, and says
when the cloud did not check them; `keygen` never writes over a file and the private key never goes in any output."""

import base64
import hashlib
import http.server
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import devui  # noqa: E402
import devui_pack  # noqa: E402
import devui_sign  # noqa: E402

CLI = os.path.join(ROOT, "tools", "devui.py")
PACKER = os.path.join(ROOT, "tools", "devui_pack.py")
WEB = os.path.join(ROOT, "examples", "led", "web")
KEY = "bwk_" + "abcdefghijklmnopqrstuvwxyz"[:26] + "_" + "Ab0-_" * 8 + "xyz"
OTHER_KEY = "bwk_" + "2" * 26 + "_" + "Q" * 43
PKEY = "pk_teste"
APP_PRODUCT = "matriz" + "a" * 20
APP = "avulsa" + "a" * 20
APP_KEY = "bwk_" + "3" * 26 + "_" + "A" * 43
# The OIDC (T4.5): the GitHub's request token, the OIDC token (a JWT) and the credential the exchange gives
GH_REQ = "ghreq-segredo-do-runner-0123456789"
JWT = "eyJhbGciOiJSUzI1NiJ9.eyJyZXBvc2l0b3J5IjoiZG4zMi9sdXoifQ.c2lnbmF0dXJhLWZhbHNhLWRvLXRlc3Rl"
CRED = "bwk_" + "7" * 26 + "_" + "Cred-_" * 7 + "x"
OIDC_ENVS = (devui.KEY_ENV, devui.OIDC_TOKEN_ENV, devui.OIDC_AUDIENCE_ENV, devui.GITHUB_URL_ENV,
             devui.GITHUB_TOKEN_ENV)


class Api(http.server.BaseHTTPRequestHandler):
    """The fake API: answers what the test set and keeps every request. Like the edge, it refuses Python's default
    User-Agent with 403/1010 (scope §17)."""

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        srv = self.server
        srv.requests.append({"path": self.path, "headers": dict(self.headers.items()), "body": body})
        if self.headers.get("User-Agent", "").startswith("Python-urllib"):
            status, headers, out = 403, {}, b"error code: 1010"
        elif self.path.endswith("/oidc"):  # the exchange of T4.5: only the OIDC token, with no body
            if srv.oidc_reply is not None:
                status, headers, out = srv.oidc_reply
                out = json.dumps(out).encode() if isinstance(out, dict) else out
            elif self.headers.get("Authorization") != f"Bearer {JWT}" or body:
                status, headers, out = 401, {}, b'{"error":"unauthorized"}'
            else:
                status, headers = 201, {"Cache-Control": "no-store"}
                out = json.dumps({"credential": CRED, "expires_at": 1, "product": PKEY}).encode()
        elif srv.reply is None and srv.want_key and self.headers.get("Authorization") != f"Bearer {srv.want_key}":
            status, headers, out = 401, {}, b'{"error":"unauthorized"}'
        elif srv.reply is None:  # the real answer of a publication: the container's SHA-256
            status, headers = 201, {}
            ans = {"hash": hashlib.sha256(body).hexdigest(), "files": 3}
            sig = self.headers.get("Devui-Signature")
            if sig is not None and srv.checks_signature:  # the F3 cloud: says it is signed, and by which key
                ans.update(signed=True, signing_key=unb64url(sig)[:8].hex())
            man = self.headers.get("Devui-Manifest")
            if man is not None and srv.knows_actions:  # the B18 cloud: the names of the manifest's actions
                ans["acoes"] = [x["nome"] for x in json.loads(unb64url(man)).get("acoes", [])]
            out = json.dumps(ans).encode()
        else:
            status, headers, out = srv.reply
            out = json.dumps(out).encode() if isinstance(out, dict) else out
        self.send_response(status)
        for k, v in headers.items():
            self.send_header(k, v)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)

    def do_GET(self):  # the GitHub Actions' token (T4.5); else only a followed redirect would come here
        srv = self.server
        srv.requests.append({"path": self.path, "headers": dict(self.headers.items()), "body": b""})
        status, out = 200, b""
        if self.path.startswith("/gh-token"):
            # like the GitHub: the runner's token as `bearer`, and a token only for the audience asked for
            q = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query)
            if self.headers.get("Authorization") != f"bearer {GH_REQ}":
                status, out = 401, b'{"message":"Bad credentials"}'
            elif q.get("audience") != [srv.want_aud] or q.get("api-version", ["2.0"]) != ["2.0"]:
                status, out = 400, b'{"message":"audience"}'
            elif srv.gh_reply is not None:
                status, out = srv.gh_reply
            else:
                out = json.dumps({"count": 1, "value": JWT}).encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)

    def log_message(self, *a):
        pass


def fresh(srv):
    """The fake API's state: what it answers (None: the contract's success) and what it wants."""
    srv.requests, srv.reply = [], None
    srv.oidc_reply, srv.gh_reply = None, None
    srv.want_key = None  # the Bearer the bundle route wants (None: any)
    srv.want_aud = devui.DEFAULT_AUDIENCE  # the audience the fake GitHub gives a token for
    srv.checks_signature = True  # False: a cloud of before the F3, which ignores the signature's headers
    srv.knows_actions = True  # False: a cloud of before the F3 B18 etapa 3, which ignores the manifest's acoes


def unb64url(s):
    return base64.urlsafe_b64decode(s + "=" * (-len(s) % 4))


# RFC 8032 §7.1, TEST 1, 2 and 3: (secret key, public key, message, signature)
RFC8032 = [
    ("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
     "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
     "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"),
    ("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
     "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
     "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"),
    ("c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
     "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
     "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a"),
]


class CliBase(unittest.TestCase):
    """The fake API, a temporary folder and the CLI run as a process."""

    def setUp(self):
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Api)
        fresh(self.srv)
        self.thread = threading.Thread(target=self.srv.serve_forever, daemon=True)
        self.thread.start()
        self.api = f"http://127.0.0.1:{self.srv.server_address[1]}"
        self.tmp = tempfile.mkdtemp(prefix="devui-cli-")

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run_cli(self, *args, key=KEY, stdin=None, api=True, env_extra=None):
        # nothing of a real CI's (a GitHub runner's ACTIONS_ID_TOKEN_*) goes in: only what the test gives
        env = {k: v for k, v in os.environ.items() if k not in OIDC_ENVS}
        env["PYTHONIOENCODING"] = "utf-8"  # the messages are pt-BR; a Windows pipe would get cp1252
        if key is not None:
            env[devui.KEY_ENV] = key
        env.update(env_extra or {})
        argv = [sys.executable, CLI, *args]
        if api:
            argv += ["--api", self.api]
        r = subprocess.run(argv, env=env, input=stdin, capture_output=True, text=True, encoding="utf-8", timeout=60)
        return r.returncode, r.stdout, r.stderr

    def publish(self, *extra, **kw):
        return self.run_cli("publish", WEB, "--project-key", PKEY, *extra, **kw)

    def container(self):
        return devui_pack.pack(WEB)[0]


class CliTest(CliBase):
    # --- pack ---------------------------------------------------------------------------------------------------

    def test_pack_is_the_packers(self):
        a, b = os.path.join(self.tmp, "cli"), os.path.join(self.tmp, "packer")
        rc, out, err = self.run_cli("pack", WEB, a, "--product", "p", "--version", "1.2.3", api=False)
        self.assertEqual(rc, 0, err)
        r = subprocess.run([sys.executable, PACKER, WEB, b, "--product", "p", "--version", "1.2.3"],
                           capture_output=True, text=True, encoding="utf-8",
                           env={**os.environ, "PYTHONIOENCODING": "utf-8"})
        self.assertEqual(r.returncode, 0, r.stderr)
        for name in ("bundle.dvu", "bundle.manifest.json"):
            with open(os.path.join(a, name), "rb") as fa, open(os.path.join(b, name), "rb") as fb:
                self.assertEqual(fa.read(), fb.read(), name)
        self.assertEqual(out, r.stdout)

    def test_pack_refuses_what_the_packer_refuses(self):
        web = os.path.join(self.tmp, "web")
        os.makedirs(web)
        with open(os.path.join(web, "x.exe"), "wb") as f:
            f.write(b"MZ")
        rc, _, err = self.run_cli("pack", web, os.path.join(self.tmp, "o"), api=False)
        self.assertEqual(rc, 2)
        self.assertIn("extensão fora da lista", err)

    # --- publish: the request ---------------------------------------------------------------------------------

    def test_publish_sends_the_packers_container_to_the_route(self):
        rc, out, err = self.publish()
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(len(self.srv.requests), 1)
        req = self.srv.requests[0]
        self.assertEqual(req["path"], f"/v1/products/{PKEY}/bundle")
        self.assertEqual(req["headers"]["Authorization"], f"Bearer {KEY}")
        self.assertEqual(req["body"], self.container())
        self.assertEqual(req["headers"]["Content-Type"], "application/octet-stream")
        self.assertIn(hashlib.sha256(self.container()).hexdigest(), out)
        self.assertNotIn(KEY, out + err)

    def test_publish_carries_its_own_user_agent(self):
        rc, _, err = self.publish()
        self.assertEqual(rc, devui.OK, err)
        ua = self.srv.requests[0]["headers"]["User-Agent"]
        self.assertTrue(ua.startswith(f"devui-cli/{devui.VERSION} "), ua)
        self.assertNotIn("Python-urllib", ua)

    def test_the_edge_refuses_pythons_user_agent(self):
        # the control of the fake edge: without the CLI's User-Agent it answers 403/1010, and the CLI says so
        saved = devui.USER_AGENT
        try:
            devui.USER_AGENT = "Python-urllib/3"
            code, err = self.in_process(["publish", WEB, "--project-key", PKEY, "--api", self.api])
        finally:
            devui.USER_AGENT = saved
        self.assertEqual(code, devui.UNEXPECTED)
        self.assertIn("403", err)

    def in_process(self, argv):
        import contextlib
        import io
        old = os.environ.get(devui.KEY_ENV)
        os.environ[devui.KEY_ENV] = KEY
        e = io.StringIO()
        try:
            with contextlib.redirect_stderr(e), contextlib.redirect_stdout(io.StringIO()):
                code = devui.main(argv)
        finally:
            if old is None:
                os.environ.pop(devui.KEY_ENV, None)
            else:
                os.environ[devui.KEY_ENV] = old
        return code, e.getvalue()

    def test_publish_a_packed_container(self):
        out = os.path.join(self.tmp, "o")
        self.assertEqual(self.run_cli("pack", WEB, out, api=False)[0], 0)
        rc, _, err = self.run_cli("publish", os.path.join(out, "bundle.dvu"), "--project-key", PKEY)
        self.assertEqual(rc, devui.OK, err)
        with open(os.path.join(out, "bundle.dvu"), "rb") as f:
            self.assertEqual(self.srv.requests[0]["body"], f.read())

    def test_a_file_that_is_not_a_container_is_not_sent(self):
        p = os.path.join(self.tmp, "x.dvu")
        with open(p, "wb") as f:
            f.write(b"<html>")
        rc, _, err = self.run_cli("publish", p, "--project-key", PKEY)
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("DVU1", err)
        self.assertEqual(self.srv.requests, [])

    def test_a_container_above_the_ceiling_is_not_sent(self):
        p = os.path.join(self.tmp, "big.dvu")
        with open(p, "wb") as f:
            f.write(b"DVU1" + b"\0" * devui_pack.MAX_CONTAINER)  # one byte past 512 KiB
        rc, _, err = self.run_cli("publish", p, "--project-key", PKEY)
        self.assertEqual(rc, devui.USAGE, err)
        self.assertEqual(self.srv.requests, [])

    def test_a_folder_that_breaks_the_rules_is_not_sent(self):
        web = os.path.join(self.tmp, "web")
        os.makedirs(os.path.join(web, "_devui"))
        with open(os.path.join(web, "_devui", "v1.js"), "w") as f:
            f.write("x")
        rc, _, err = self.run_cli("publish", web, "--project-key", PKEY)
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("reservado", err)
        self.assertEqual(self.srv.requests, [])

    # --- publish: the answers --------------------------------------------------------------------------------

    def test_401_the_key_refused(self):
        self.srv.reply = (401, {}, {"error": "unauthorized"})
        rc, out, err = self.publish()
        self.assertEqual(rc, devui.KEY_REFUSED)
        self.assertIn("chave recusada", err)
        self.assertNotIn("publicado", out)
        self.assertNotIn(KEY, out + err)

    def test_451_blocked(self):
        self.srv.reply = (451, {}, {"error": "blocked"})
        rc, _, err = self.publish()
        self.assertEqual(rc, devui.BLOCKED)
        self.assertIn("bloqueado", err)

    def test_429_the_days_quota_with_retry_after(self):
        self.srv.reply = (429, {"Retry-After": "18725"}, {"error": "daily_limit", "max": 20})
        rc, _, err = self.publish()
        self.assertEqual(rc, devui.DAILY_LIMIT)
        self.assertIn("20 por dia", err)
        self.assertIn("tente de novo em 5 h 12 min (Retry-After: 18725 s)", err)  # hours: no seconds

    def test_429_with_a_date(self):
        self.srv.reply = (429, {"Retry-After": "Wed, 21 Oct 2099 07:28:00 GMT"}, {"error": "daily_limit"})
        rc, _, err = self.publish()
        self.assertEqual(rc, devui.DAILY_LIMIT)
        self.assertIn("Retry-After:", err)

    def test_422_with_the_reason(self):
        self.srv.reply = (422, {}, {"error": "invalid_bundle", "why": "caminho: ../x"})
        rc, _, err = self.publish()
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("caminho: ../x", err)

    def test_413_too_large(self):
        self.srv.reply = (413, {}, {"error": "too_large"})
        self.assertEqual(self.publish()[0], devui.BUNDLE_REFUSED)

    def test_503_unavailable(self):
        self.srv.reply = (503, {"Retry-After": "5"}, {"error": "busy"})
        rc, _, err = self.publish()
        self.assertEqual(rc, devui.UNAVAILABLE)
        self.assertIn("5 s", err)

    def test_404_names_the_api(self):
        self.srv.reply = (404, {}, b"{}")
        rc, _, err = self.publish()
        self.assertEqual(rc, devui.UNEXPECTED)
        self.assertIn("--api", err)

    def test_another_hash_is_not_a_success(self):
        self.srv.reply = (201, {}, {"hash": "0" * 64, "files": 3})
        rc, out, err = self.publish()
        self.assertEqual(rc, devui.UNEXPECTED)
        self.assertNotIn("publicado:", out)

    def test_a_redirect_is_not_followed(self):
        # 302: urllib would follow it (as a GET, with the Authorization header); a 307 of a POST it never follows
        for code in (302, 307):
            self.srv.requests = []
            self.srv.reply = (code, {"Location": self.api + "/outro"}, b"")
            rc, _, err = self.publish()
            self.assertEqual(rc, devui.UNEXPECTED, err)
            self.assertIn("redirecionamento", err)
            self.assertEqual([r["path"] for r in self.srv.requests], [f"/v1/products/{PKEY}/bundle"])

    def test_no_server(self):
        port = self.srv.server_address[1]
        self.srv.shutdown()
        self.srv.server_close()
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Api)  # for tearDown
        fresh(self.srv)
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        env_api = f"http://127.0.0.1:{port}"
        rc, _, err = self.run_cli("publish", WEB, "--project-key", PKEY, "--api", env_api, "--timeout", "5", api=False)
        self.assertEqual(rc, devui.NETWORK, err)

    # --- the key -------------------------------------------------------------------------------------------------

    def test_no_key_sends_nothing(self):
        rc, _, err = self.publish(key=None)
        self.assertEqual(rc, devui.NO_KEY)
        self.assertIn(devui.KEY_ENV, err)
        self.assertEqual(self.srv.requests, [])

    def test_a_text_that_is_not_a_key_sends_nothing(self):
        for bad in ("bwk_curta", KEY + "\nmais", KEY[:-1] + "=", "Bearer " + KEY):
            rc, _, err = self.publish(key=bad)
            self.assertEqual(rc, devui.NO_KEY, bad)
        self.assertEqual(self.srv.requests, [])

    def test_the_key_from_a_file(self):
        p = os.path.join(self.tmp, "chave")
        with open(p, "w", encoding="utf-8") as f:
            f.write(KEY + "\n")
        rc, _, err = self.publish("--key-file", p, key=None)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[0]["headers"]["Authorization"], f"Bearer {KEY}")

    def test_the_file_wins_over_the_environment(self):
        p = os.path.join(self.tmp, "chave")
        with open(p, "w", encoding="utf-8") as f:
            f.write(KEY)
        rc, _, err = self.publish("--key-file", p, key=OTHER_KEY)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[0]["headers"]["Authorization"], f"Bearer {KEY}")

    def test_the_key_from_stdin(self):
        rc, _, err = self.publish("--key-file", "-", key=None, stdin=KEY + "\n")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[0]["headers"]["Authorization"], f"Bearer {KEY}")

    def test_a_missing_key_file(self):
        rc, _, err = self.publish("--key-file", os.path.join(self.tmp, "nada"), key=KEY)
        self.assertEqual(rc, devui.NO_KEY)
        self.assertEqual(self.srv.requests, [])

    def test_the_key_on_the_command_line_is_refused_and_not_echoed(self):
        for argv in (["--key", KEY], [f"--key={KEY}"], [KEY]):
            rc, out, err = self.publish(*argv, key=None)
            self.assertEqual(rc, devui.USAGE, argv)
            self.assertNotIn(KEY[4:], out + err)
            self.assertIn("linha de comando", err)
        self.assertEqual(self.srv.requests, [])

    def test_no_abbreviation_of_key_file(self):
        p = os.path.join(self.tmp, "chave")
        with open(p, "w", encoding="utf-8") as f:
            f.write(KEY)
        rc, _, _ = self.publish("--key", p, key=None)  # --key is no option: argparse must not take it for --key-file
        self.assertEqual(rc, devui.USAGE)
        self.assertEqual(self.srv.requests, [])

    # --- the OIDC of the CI (T4.5) --------------------------------------------------------------------------------

    def github(self, url=None, **more):
        env = {devui.GITHUB_URL_ENV: url or f"{self.api}/gh-token?api-version=2.0", devui.GITHUB_TOKEN_ENV: GH_REQ}
        env.update(more)
        return env

    def paths(self):
        return [r["path"] for r in self.srv.requests]

    def assert_no_secret(self, text):
        for secret in (JWT, GH_REQ, CRED, KEY, *JWT.split("."), CRED[4:], GH_REQ[6:]):
            self.assertNotIn(secret, text)

    def test_oidc_from_the_github_actions(self):
        self.srv.want_key = CRED
        rc, out, err = self.publish(key=None, env_extra=self.github())
        self.assertEqual(rc, devui.OK, err)
        aud = urllib.parse.quote(devui.DEFAULT_AUDIENCE, safe="")
        self.assertEqual(self.paths(), [f"/gh-token?api-version=2.0&audience={aud}", f"/v1/products/{PKEY}/oidc",
                                        f"/v1/products/{PKEY}/bundle"])
        gh, ex, pub = self.srv.requests
        self.assertEqual(gh["headers"]["Authorization"], f"bearer {GH_REQ}")
        self.assertEqual(ex["headers"]["Authorization"], f"Bearer {JWT}")
        self.assertEqual(ex["body"], b"")
        self.assertEqual(pub["headers"]["Authorization"], f"Bearer {CRED}")
        self.assertEqual(pub["body"], self.container())
        for r in self.srv.requests:
            self.assertTrue(r["headers"]["User-Agent"].startswith("devui-cli/"))
        self.assertIn("credencial de 15 min", out)
        self.assertIn("publicado:", out)
        self.assert_no_secret(out + err)

    def test_oidc_github_url_without_a_query(self):
        rc, _, err = self.publish(key=None, env_extra=self.github(f"{self.api}/gh-token"))
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.paths()[0], "/gh-token?audience=" + urllib.parse.quote(devui.DEFAULT_AUDIENCE, safe=""))

    def test_oidc_the_audience_is_checked(self):
        # the control of the fake GitHub: a token only for the audience it wants. With another one (as with none,
        # were the CLI to forget it) there is no token, the CLI stops with 3 and nothing reaches the cloud
        self.srv.want_aud = "https://outro.exemplo"
        rc, _, err = self.publish(key=None, env_extra=self.github())
        self.assertEqual(rc, devui.NO_KEY, err)
        self.assertIn("id-token: write", err)
        self.assertEqual(self.paths()[1:], [])
        self.assertEqual(self.srv.requests[0]["path"].split("?")[0], "/gh-token")
        # and with that audience asked for, by the option or by the variable, it publishes
        for extra, env in ((["--oidc-audience", "https://outro.exemplo"], {}),
                           ([], {devui.OIDC_AUDIENCE_ENV: "https://outro.exemplo"})):
            self.srv.requests = []
            rc, _, err = self.publish(*extra, key=None, env_extra=self.github(**env))
            self.assertEqual(rc, devui.OK, err)
            self.assertIn("audience=https%3A%2F%2Foutro.exemplo", self.paths()[0])

    def test_oidc_the_runners_token_is_checked(self):
        rc, _, err = self.publish(key=None, env_extra=self.github(**{devui.GITHUB_TOKEN_ENV: "outro"}))
        self.assertEqual(rc, devui.NO_KEY, err)
        self.assertEqual(len(self.srv.requests), 1)

    def test_oidc_github_answer_without_a_token(self):
        for reply in ((200, b'{"count":0}'), (200, b'{"value":"nao-e-jwt"}'), (500, b"")):
            self.srv.requests, self.srv.gh_reply = [], reply
            rc, _, err = self.publish(key=None, env_extra=self.github())
            self.assertEqual(rc, devui.NO_KEY, (reply, err))
            self.assertEqual(len(self.srv.requests), 1, reply)  # nothing to the cloud

    def test_oidc_token_given_by_the_environment(self):
        self.srv.want_key = CRED
        rc, out, err = self.publish(key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT + "\n"})
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.paths(), [f"/v1/products/{PKEY}/oidc", f"/v1/products/{PKEY}/bundle"])
        self.assertEqual(self.srv.requests[0]["headers"]["Authorization"], f"Bearer {JWT}")
        self.assert_no_secret(out + err)

    def test_oidc_token_given_wins_over_the_github(self):
        rc, _, err = self.publish(key=None, env_extra=self.github(**{devui.OIDC_TOKEN_ENV: JWT}))
        self.assertEqual(rc, devui.OK, err)
        self.assertNotIn("/gh-token", " ".join(self.paths()))

    def test_oidc_token_from_a_file_and_from_stdin(self):
        self.srv.want_key = CRED
        p = os.path.join(self.tmp, "token")
        with open(p, "w", encoding="utf-8") as f:
            f.write(JWT + "\n")
        rc, _, err = self.publish("--oidc-token-file", p, key=None)
        self.assertEqual(rc, devui.OK, err)
        rc, _, err = self.publish("--oidc-token-file", "-", key=None, stdin=JWT)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.paths(), [f"/v1/products/{PKEY}/oidc", f"/v1/products/{PKEY}/bundle"] * 2)

    def test_the_key_comes_before_the_oidc(self):
        self.srv.want_key = KEY
        rc, _, err = self.publish(env_extra=self.github(**{devui.OIDC_TOKEN_ENV: JWT}))
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.paths(), [f"/v1/products/{PKEY}/bundle"])
        self.assertEqual(self.srv.requests[0]["headers"]["Authorization"], f"Bearer {KEY}")

    def test_key_file_and_oidc_token_file_together(self):
        rc, _, err = self.publish("--key-file", "x", "--oidc-token-file", "y", key=None)
        self.assertEqual(rc, devui.USAGE, err)
        self.assertEqual(self.srv.requests, [])

    def test_oidc_404_the_oidc_off(self):
        self.srv.oidc_reply = (404, {}, b'{"error":"not_found"}')
        rc, out, err = self.publish(key=None, env_extra=self.github())
        self.assertEqual(rc, devui.OIDC_UNAVAILABLE)
        self.assertIn("desligado", err)
        self.assertIn(devui.KEY_ENV, err)
        self.assertNotIn(f"/v1/products/{PKEY}/bundle", self.paths())
        self.assert_no_secret(out + err)

    def test_oidc_401_no_relation_matches(self):
        self.srv.oidc_reply = (401, {}, {"error": "unauthorized"})
        rc, out, err = self.publish(key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.KEY_REFUSED)
        for word in ("relação de confiança", "repositório", "ramo", "id do repositório", "página do produto"):
            self.assertIn(word, err)
        self.assertEqual(self.paths(), [f"/v1/products/{PKEY}/oidc"])
        self.assert_no_secret(out + err)

    def test_oidc_the_fake_exchange_checks_the_bearer(self):
        # the control of the fake exchange: another token is refused (401), as the cloud refuses it
        other = "eyJhbGciOiJub25lIn0.eyJvdXRybyI6MX0.YXNzaW5hdHVyYQ"
        rc, _, err = self.publish(key=None, env_extra={devui.OIDC_TOKEN_ENV: other})
        self.assertEqual(rc, devui.KEY_REFUSED, err)

    def test_oidc_429_with_retry_after(self):
        self.srv.oidc_reply = (429, {"Retry-After": "30"}, {"error": "try_later"})
        rc, _, err = self.publish(key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.DAILY_LIMIT)
        self.assertIn("30 s", err)
        self.assertEqual(len(self.srv.requests), 1)

    def test_oidc_answer_without_a_credential(self):
        for body in ({"credential": "nao-e-chave"}, {"credential": CRED, "product": "pk_outro"}, b"x"):
            self.srv.requests, self.srv.oidc_reply = [], (201, {}, body)
            rc, _, err = self.publish(key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT})
            self.assertEqual(rc, devui.UNEXPECTED, (body, err))
            self.assertEqual(len(self.srv.requests), 1)

    def test_the_credential_refused_by_the_bundle_route(self):
        # the control of want_key: a credential other than the exchange's is refused by the fake bundle route
        self.srv.want_key = OTHER_KEY
        rc, _, err = self.publish(key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.KEY_REFUSED, err)
        self.assertEqual(len(self.srv.requests), 2)

    def test_no_secret_in_any_output(self):
        # every path of the OIDC, the success and each refusal: neither token nor the credential in what it writes
        cases = [(None, None, {}), (None, None, {devui.OIDC_TOKEN_ENV: JWT})]
        cases += [((st, {}, {"error": "x"}), None, {}) for st in (401, 403, 404, 429, 500, 503)]
        cases += [(None, (500, b'{"value":"' + JWT.encode() + b'"}'), {})]
        for oidc_reply, gh_reply, more in cases:
            self.srv.oidc_reply, self.srv.gh_reply = oidc_reply, gh_reply
            rc, out, err = self.publish(key=None, env_extra=self.github(**more))
            self.assert_no_secret(out + err)

    def test_an_invalid_oidc_token_sends_nothing(self):
        for bad in ("abc", JWT + ".x", "Bearer " + JWT, JWT + "\noutra"):
            rc, out, err = self.publish(key=None, env_extra={devui.OIDC_TOKEN_ENV: bad})
            self.assertEqual(rc, devui.NO_KEY, bad)
            self.assert_no_secret(out + err)
        self.assertEqual(self.srv.requests, [])

    def test_the_oidc_token_on_the_command_line_is_refused(self):
        for argv in (["--oidc-token", JWT], [f"--oidc-token-file={JWT}"], [JWT]):
            rc, out, err = self.publish(*argv, key=None)
            self.assertEqual(rc, devui.USAGE, argv)
            self.assertIn("linha de comando", err)
            self.assert_no_secret(out + err)
        self.assertEqual(self.srv.requests, [])

    def test_the_token_is_not_spent_before_the_pack(self):
        # the cloud takes each token once: a folder that breaks the rules stops the CLI before the GitHub and the cloud
        web = os.path.join(self.tmp, "web")
        os.makedirs(os.path.join(web, "_devui"))
        with open(os.path.join(web, "_devui", "v1.js"), "w") as f:
            f.write("x")
        rc, _, err = self.run_cli("publish", web, "--project-key", PKEY, key=None, env_extra=self.github())
        self.assertEqual(rc, devui.USAGE, err)
        self.assertEqual(self.srv.requests, [])

    def test_the_github_url_needs_https(self):
        rc, _, err = self.publish(key=None, env_extra=self.github("http://example.com/token?x=1"))
        self.assertEqual(rc, devui.NO_KEY, err)
        self.assertEqual(self.srv.requests, [])

    def test_no_key_and_no_oidc_names_both(self):
        rc, _, err = self.publish(key=None)
        self.assertEqual(rc, devui.NO_KEY)
        self.assertIn(devui.OIDC_TOKEN_ENV, err)
        self.assertIn("id-token: write", err)

    # --- the API -------------------------------------------------------------------------------------------------

    def test_plain_http_only_on_loopback(self):
        for api in ("http://api.thingface.com", "http://192.168.1.10:8080", "ftp://127.0.0.1"):
            # no key: were the check gone, the CLI would stop at the key (3), never reaching the network
            rc, _, err = self.run_cli("publish", WEB, "--project-key", PKEY, "--api", api, api=False, key=None)
            self.assertEqual(rc, devui.USAGE, (api, err))
        for api in ("http://127.0.0.1:1", "http://localhost:1", "http://[::1]:1", "https://api.exemplo.test"):
            devui.api_url(api, PKEY)  # accepted

    def test_the_default_api_is_productions(self):
        self.assertEqual(devui.DEFAULT_API, "https://api.thingface.com")
        self.assertEqual(devui.api_url(devui.DEFAULT_API, PKEY),
                         f"https://api.thingface.com/v1/products/{PKEY}/bundle")

    def test_the_project_key_cannot_change_the_path(self):
        for pk in ("../admin", "pk/x", "pk?x=1", ""):
            with self.assertRaises(devui.Fail):
                devui.api_url(devui.DEFAULT_API, pk)

    # --- against the sources -------------------------------------------------------------------------------------

    def test_version_is_the_sdks(self):
        with open(os.path.join(ROOT, "core", "include", "devui", "devui_version.h"), encoding="utf-8") as f:
            h = f.read()
        parts = [re.search(rf"#define DEVUI_VERSION_{n} (\d+)", h).group(1) for n in ("MAJOR", "MINOR", "PATCH")]
        self.assertEqual(devui.VERSION, ".".join(parts))

    def test_key_format_and_route_match_the_server(self):
        # the repos are separate: compared when the server's source is beside the SDK (as test_pack.py does); the
        # C#'s since the Rust shutdown (T13.6; before, thingface-server src/apikeys.rs and src/api/publish.rs)
        apikeys, v1, publish = (cs_file(p) for p in ("src/ThingFace.Formats/ApiKeys.cs", V1_CS, PUBLISH_CS))
        if apikeys is None or v1 is None or publish is None:
            self.skipTest("thingface-server-cs não encontrado (THINGFACE_SERVER_CS_DIR ou pasta irmã)")
        nums = {n: int(re.search(rf"const int {n} = (\d+);", apikeys).group(1)) for n in ("IdLen", "SecretLen")}
        self.assertIn('public const string Prefix = "bwk_";', apikeys)
        self.assertEqual(devui.KEY_FORMAT.pattern,
                         rf"bwk_[a-z2-7]{{{nums['IdLen']}}}_[A-Za-z0-9_-]{{{nums['SecretLen']}}}")
        # POST /v1/products/<project_key>/bundle (and DELETE, the unpublishing of the P84), and the key as
        # Authorization: Bearer; the tables of the product (P84) on the same prefix
        self.assertIn('s is ["", "v1", "products", { Length: > 0 } pk, "bundle" or "oidc" or "tables" or "fetch" '
                      'or "phone"]', v1)
        self.assertIn('"bundle" => Publish.HandleAsync(h, pk)', v1)
        self.assertIn('"bundle" when h.Request.Method == "DELETE" => Interface.UnpublishV1Async(h, pk)', v1)
        self.assertIn('"bundle" => "POST,DELETE"', v1)
        self.assertIn('v.StartsWith("Bearer ", StringComparison.Ordinal) ? v[7..]', publish)

    def test_oidc_route_audience_and_answer_match_the_server(self):
        # the C#'s route and answer (before, thingface-server src/api/oidc.rs), and the audience of the services'
        # model config in the hub (before, the commented default of thingface-server thingface.example.toml)
        v1, exchange, oidc = (cs_file(p) for p in (V1_CS, "src/ThingFace.Desenvolvedor/Publicacao/Exchange.cs",
                                                     "src/ThingFace.Formats/Oidc.cs"))
        servicos = hub_file("deploy/vps/servicos.toml")
        if v1 is None or exchange is None or oidc is None:
            self.skipTest("thingface-server-cs não encontrado (THINGFACE_SERVER_CS_DIR ou pasta irmã)")
        self.assertIn('_ => Exchange.HandleAsync(h, pk)', v1)
        self.assertIn('Res.Json(h, 201, Res.M(("credential", text), ("expires_at", expires), '
                      '("product", product.ProjectKey)))', exchange)
        self.assertIn("public const int CredentialMinutes = 15;", oidc)
        if servicos is None:
            self.skipTest("thingface-hub/deploy/vps/servicos.toml não encontrado (THINGFACE_HUB_DIR ou pasta irmã)")
        oidc_section = servicos[servicos.index("[accounts.oidc]"):]
        self.assertEqual(re.search(r'^audience = "([^"]*)"', oidc_section, re.M).group(1), devui.DEFAULT_AUDIENCE)


class TablesApi(http.server.BaseHTTPRequestHandler):
    """The fake route of the product's tables (P84, T24.4; the server's is another front's): PUT keeps the JSON list
    and answers the new version, GET answers the list in force and its version, both only to the key (or the OIDC's
    credential, from the same fake exchange as the publication's). Like the edge, it refuses Python's User-Agent."""

    def answer(self, status, out):
        out = json.dumps(out).encode() if isinstance(out, (dict, list)) else out
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)

    def handle_any(self, method):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        srv = self.server
        srv.requests.append({"method": method, "path": self.path, "headers": dict(self.headers.items()),
                             "body": body})
        if self.headers.get("User-Agent", "").startswith("Python-urllib"):
            return self.answer(403, b"error code: 1010")
        if method == "POST" and self.path == f"/v1/products/{PKEY}/oidc":
            if self.headers.get("Authorization") != f"Bearer {JWT}":
                return self.answer(401, {"error": "unauthorized"})
            return self.answer(201, {"credential": CRED, "expires_at": 1, "product": PKEY})
        if self.path != f"/v1/products/{PKEY}/tables":
            return self.answer(404, {"error": "not_found"})
        if self.headers.get("Authorization") not in (f"Bearer {KEY}", f"Bearer {CRED}"):
            return self.answer(401, {"error": "unauthorized"})
        if srv.reply is not None:
            return self.answer(*srv.reply)
        if method == "PUT":
            if self.headers.get("Content-Type") != "application/json":
                return self.answer(415, {"error": "content_type"})
            srv.tables, srv.version = json.loads(body), srv.version + 1
            return self.answer(200, {"version": srv.version})
        return self.answer(200, {"tables": srv.tables, "version": srv.version})

    def do_PUT(self):
        self.handle_any("PUT")

    def do_GET(self):
        self.handle_any("GET")

    def do_POST(self):
        self.handle_any("POST")

    def log_message(self, *a):
        pass


class FetchApi(TablesApi):
    """The fake route of the product's destinations (the hub's proposal 2026-12-19, D2): PUT keeps the list and answers
    the new version, GET the list in force; a host that is an IP is refused as the cloud does (422 invalid_fetch)."""

    def handle_any(self, method):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        srv = self.server
        srv.requests.append({"method": method, "path": self.path, "headers": dict(self.headers.items()),
                             "body": body})
        if self.path != f"/v1/products/{PKEY}/fetch":
            return self.answer(404, {"error": "not_found"})
        if self.headers.get("Authorization") != f"Bearer {KEY}":
            return self.answer(401, {"error": "unauthorized"})
        if method == "PUT":
            lista = json.loads(body)
            if any(str(d.get("host", "")).replace(".", "").isdigit() for d in lista):
                return self.answer(422, {"error": "invalid_fetch", "why": "fetch[0].host: sem IP"})
            srv.tables, srv.version = lista, srv.version + 1
            return self.answer(200, {"version": srv.version, "fetch": lista, "at": 1})
        return self.answer(200, {"fetch": srv.tables, "version": srv.version, "at": 1})


class FetchTest(CliBase):
    """`devui fetch push <destinos.json>` sends the list to PUT /v1/products/<pk>/fetch with the publication's key; the
    cloud checks it (422 with the field, nothing changed); `devui fetch get` prints the list in force."""

    OK = [{"host": "outlook.office365.com", "path_prefix": "/owa/calendar/", "methods": ["GET"], "max_bytes": 131072}]

    def setUp(self):
        super().setUp()
        self.srv.shutdown()
        self.srv.server_close()
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), FetchApi)
        self.srv.requests, self.srv.reply, self.srv.tables, self.srv.version = [], None, [], 0
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.api = f"http://127.0.0.1:{self.srv.server_address[1]}"

    def write(self, value):
        path = os.path.join(self.tmp, "destinos.json")
        with open(path, "w", encoding="utf-8") as f:
            f.write(value if isinstance(value, str) else json.dumps(value))
        return path

    def test_push_and_get(self):
        rc, out, err = self.run_cli("fetch", "push", self.write(self.OK), "--project-key", PKEY)
        self.assertEqual(rc, devui.OK, err)
        req = self.srv.requests[0]
        self.assertEqual((req["method"], req["path"]), ("PUT", f"/v1/products/{PKEY}/fetch"))
        self.assertEqual(json.loads(req["body"]), self.OK)
        self.assertIn("versão 1", out)
        self.assertNotIn(KEY, out + err)
        rc, out, err = self.run_cli("fetch", "get", "--project-key", PKEY)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(out), self.OK)

    def test_the_clouds_refusal_says_the_field(self):
        rc, _, err = self.run_cli("fetch", "push", self.write([{"host": "10.0.0.1", "methods": ["GET"]}]),
                                  "--project-key", PKEY)
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("fetch[0].host", err)

    def test_not_a_list_or_not_json_is_refused_here(self):
        for value in ['{"host":"a.com"}', '[{"host":']:
            rc, _, err = self.run_cli("fetch", "push", self.write(value), "--project-key", PKEY)
            self.assertEqual(rc, devui.USAGE, err)
            self.assertIn("nada foi enviado", err)
        self.assertEqual(self.srv.requests, [])


class PhoneApi(TablesApi):
    """The fake route of the phone's resources (recursos-1 §1): PUT keeps the declaration and answers the new version, GET
    the one in force; a text missing in a language is refused as the cloud does (422 invalid_phone), and so is an old
    version (409 conflict) and, with `terms`, the first resource (409 developer_terms_required)."""

    def handle_any(self, method):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        srv = self.server
        srv.requests.append({"method": method, "path": self.path, "headers": dict(self.headers.items()),
                             "body": body})
        if self.path == f"/v1/products/{PKEY}/phone":
            key, app = KEY, False
        elif self.path in (f"/v1/app-products/{APP_PRODUCT}/phone", f"/v1/apps/{APP}/phone"):
            key, app = APP_KEY, True
        else:
            return self.answer(404, {"error": "not_found"})
        if self.headers.get("Authorization") != f"Bearer {key}":
            return self.answer(401, {"error": "unauthorized"})
        if srv.reply is not None:
            return self.answer(*srv.reply)
        if method == "PUT":
            v = json.loads(body)
            if app and v.get("kinds"):
                return self.answer(422, {"error": "invalid_phone", "why": "kinds: as frases são dos avisos da placa"})
            if app and "notice" in v["phone"]:
                return self.answer(422, {"error": "invalid_phone", "why": "phone.notice: é a placa que manda"})
            if len(body) > 32 * 1024:
                return self.answer(413, {"error": "too_large", "max": 32 * 1024})
            if v.get("version", srv.version) != srv.version:
                return self.answer(409, {"error": "conflict", "version": srv.version})
            if srv.terms and v["phone"] and not srv.tables["phone"]:
                return self.answer(409, {"error": "developer_terms_required", "version": srv.terms})
            for name, r in v["phone"].items():
                if not r.get("en"):
                    return self.answer(422, {"error": "invalid_phone",
                                             "why": f"phone.{name}.en: de 1 a 120 caracteres, numa linha"})
            srv.tables, srv.version = {"phone": v["phone"], "kinds": v.get("kinds", {})}, srv.version + 1
        now = {"phone": srv.tables["phone"]} if app else srv.tables  # an application's answer has no kinds
        return self.answer(200, {"version": srv.version, **now, "at": 1})


class PhoneTest(CliBase):
    """`devui phone push <celular.json>` sends the declaration to PUT /v1/products/<pk>/phone with the publication's key;
    the cloud checks it (422 with the field, nothing changed); `devui phone get` prints the one in force."""

    OK = {"phone": {"notice": {"pt": "Portão aberto.", "en": "Gate open."},
                    "ble": {"pt": "Ler a balança.", "en": "Read the scale.", "services": ["181d"]}},
          "kinds": {"1": {"pt": "O portão abriu", "en": "The gate opened"}}}

    def setUp(self):
        super().setUp()
        self.srv.shutdown()
        self.srv.server_close()
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), PhoneApi)
        self.srv.requests, self.srv.reply, self.srv.version = [], None, 0
        self.srv.tables, self.srv.terms = {"phone": {}, "kinds": {}}, None
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.api = f"http://127.0.0.1:{self.srv.server_address[1]}"

    def write(self, value):
        path = os.path.join(self.tmp, "celular.json")
        with open(path, "w", encoding="utf-8") as f:
            f.write(value if isinstance(value, str) else json.dumps(value))
        return path

    def push(self, value):
        return self.run_cli("phone", "push", self.write(value), "--project-key", PKEY)

    def test_push_and_get(self):
        rc, out, err = self.push(self.OK)
        self.assertEqual(rc, devui.OK, err)
        req = self.srv.requests[0]
        self.assertEqual((req["method"], req["path"]), ("PUT", f"/v1/products/{PKEY}/phone"))
        self.assertEqual(json.loads(req["body"]), self.OK)
        self.assertIn("2 recursos do celular e 1 frase: versão 1", out)
        self.assertNotIn(KEY, out + err)
        rc, out, err = self.run_cli("phone", "get", "--project-key", PKEY)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(out), self.OK)
        # what get prints goes back in a push
        rc, _, err = self.push(out)
        self.assertEqual(rc, devui.OK, err)

    def test_the_biggest_declaration_fits_the_route(self):
        name = {"pt": "ã" * 120, "en": "ã" * 120}
        big = {"phone": {k: name for k in ("notice", "alarm", "alert", "location", "sos")},
               "kinds": {str(k): {"pt": "ã" * 60, "en": "ã" * 60} for k in range(32)}}
        big["phone"]["ble"] = {**name, "services": [f"0000181{i}-0000-1000-8000-00805f9b34fb" for i in range(4)]}
        rc, _, err = self.push(big)
        self.assertEqual(rc, devui.OK, err)

    def test_the_clouds_refusal_says_the_field(self):
        rc, _, err = self.push({"phone": {"notice": {"pt": "Portão aberto."}}})
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("phone.notice.en", err)

    def test_an_old_version_in_the_file_is_a_conflict(self):
        self.srv.version = 4
        rc, _, err = self.push({**self.OK, "version": 3})
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("409, conflict", err)

    def test_the_first_resource_asks_for_the_developer_terms_and_says_where(self):
        self.srv.terms = "2027-01-15"
        rc, out, err = self.push(self.OK)
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        for piece in ("409, developer_terms_required", "2027-01-15", "Quem criou esta chave", "Recursos do celular",
                      "Ler e aceitar", "Nada mudou na nuvem"):
            self.assertIn(piece, err)
        self.assertNotIn(KEY, out + err)
        self.assertEqual(self.srv.version, 0)
        # who already declares one is not asked
        self.srv.tables = {"phone": self.OK["phone"], "kinds": {}}
        rc, _, err = self.push(self.OK)
        self.assertEqual(rc, devui.OK, err)

    def test_not_a_declaration_or_not_json_is_refused_here(self):
        for value in ["[]", "{}", '{"notice":{"pt":"a","en":"b"}}', '{"phone":[]}', '{"phone":{},"kinds":[]}',
                      '{"phone":', '{"phone":{"notice":{"pt":"\\ud800","en":"b"}}}']:
            rc, _, err = self.push(value)
            self.assertEqual(rc, devui.USAGE, (value, err))
            self.assertIn("nada foi enviado", err)
        self.assertEqual(self.srv.requests, [])

    # --- an application of several devices (recursos-1 §6.7) ------------------------------------------------------

    OF_AN_APP = {"phone": {"alarm": {"pt": "Lembrar a ronda.", "en": "Remind you of the round."},
                           "ble": {"pt": "Ler a balança.", "en": "Read the scale.", "services": ["181d"]}}}

    def app_push(self, value, *who, key=None):
        return self.run_cli("phone", "push", self.write(value), *who, key=key or APP_KEY)

    def test_an_application_declares_in_its_own_route_with_its_own_key(self):
        for who, path, whose in ((("--app-product", APP_PRODUCT), f"/v1/app-products/{APP_PRODUCT}/phone",
                                  "do Produto de Aplicação"), (("--app", APP), f"/v1/apps/{APP}/phone", "da aplicação")):
            self.srv.requests.clear()
            self.srv.tables, self.srv.version = {"phone": {}, "kinds": {}}, 0
            rc, out, err = self.app_push(self.OF_AN_APP, *who)
            self.assertEqual(rc, devui.OK, err)
            self.assertEqual([(r["method"], r["path"]) for r in self.srv.requests], [("PUT", path)])
            self.assertEqual(json.loads(self.srv.requests[0]["body"]), self.OF_AN_APP)
            self.assertIn(f"2 recursos do celular: versão 1 da declaração {whose}", out)
            self.assertNotIn(APP_KEY, out + err)
            rc, out, err = self.run_cli("phone", "get", *who, key=APP_KEY)
            self.assertEqual(rc, devui.OK, err)
            self.assertEqual(self.srv.requests[-1]["path"], path)
            self.assertEqual(json.loads(out), self.OF_AN_APP)  # no kinds: an application has none
            self.assertEqual(self.app_push(out, *who)[0], devui.OK)

    def test_an_applications_refusals_say_what_to_do(self):
        conflict = {"error": "conflict", "version": 4}
        terms = {"error": "developer_terms_required", "version": "2027-01-15"}
        for who, whose in ((("--app-product", APP_PRODUCT), "do Produto de Aplicação"), (("--app", APP), "da aplicação")):
            for reply, pieces in (
                    ((409, conflict), ("409, conflict", f"declaração {whose} mudou", "versão 4", "phone get")),
                    ((409, terms), ("409, developer_terms_required", "2027-01-15", "Quem criou esta chave aceita",
                                    f"Recursos do celular {whose}", "Ler e aceitar")),
                    ((409, {"error": "app_from_product"}), ("409, app_from_product", "é ele que declara", "--app-product"))):
                self.srv.reply = reply
                rc, out, err = self.app_push(self.OF_AN_APP, *who)
                self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
                for piece in (*pieces, "Nada mudou na nuvem"):
                    self.assertIn(piece, err)
                self.assertNotIn(APP_KEY, out + err)
            self.srv.reply = None
            # what an application does not have: the cloud's reason goes to the person
            for value, why in ((self.OK, "kinds: as frases"), ({"phone": self.OK["phone"]}, "phone.notice: é a placa")):
                rc, _, err = self.app_push(value, *who)
                self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
                self.assertIn(why, err)
            for args in (("phone", "get"), ("phone", "push", self.write(self.OF_AN_APP))):
                rc, _, err = self.run_cli(*args, *who, key=KEY)  # another's key
                self.assertEqual(rc, devui.KEY_REFUSED, err)
                self.assertIn(f"não é {whose}", err)
        # a cloud of before: the route is not there
        self.srv.reply = (404, {"error": "not_found"})
        rc, _, err = self.app_push(self.OF_AN_APP, "--app", APP)
        self.assertEqual(rc, devui.UNEXPECTED, err)
        self.assertIn("recursos do celular das aplicações", err)

    def test_an_application_is_named_right_or_nothing_leaves(self):
        ok = self.write(self.OF_AN_APP)
        for who in ((), ("--app", "curto"), ("--app-product", ""), ("--app", APP, "--app-product", APP_PRODUCT),
                    ("--app", APP, "--project-key", PKEY), ("--app", APP, "--oidc-audience", "x")):
            rc, _, err = self.run_cli("phone", "push", ok, *who, key=APP_KEY)
            self.assertEqual(rc, devui.USAGE, (who, err))
        # the CI's OIDC is a product's: without the key, an application asks for it and exchanges nothing
        for args, whose in ((("push", ok, "--app", APP), "da aplicação"),
                            (("get", "--app-product", APP_PRODUCT), "do Produto de Aplicação")):
            rc, _, err = self.run_cli("phone", *args, key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT})
            self.assertEqual(rc, devui.NO_KEY, err)
            self.assertIn(f"na aba Chaves {whose}", err)  # where this key is created, and not the product's place
        rc, _, err = self.app_push("{}", "--app", APP)
        self.assertEqual(rc, devui.USAGE, err)
        self.assertNotIn("kinds", err)
        self.assertEqual(self.srv.requests, [])

    def test_the_applications_routes_match_the_server(self):
        routes = cs_file("src/ThingFace.Desenvolvedor/Aplicacoes/RecursosDaAplicacaoRotas.cs")
        if routes is None:
            self.skipTest("thingface-server-cs não encontrado (THINGFACE_SERVER_CS_DIR ou pasta irmã)")
        self.assertIn('["", "v1", "app-products", { Length: > 0 } id, "phone"] => (true, id)', routes)
        self.assertIn('["", "v1", "apps", { Length: > 0 } id, "phone"] => (false, id)', routes)
        self.assertIn('V1.GuardAsync(h, "GET,HEAD,PUT"', routes)
        for error in ("conflict", "developer_terms_required", "app_from_product"):
            self.assertIn(f'new ApiException(409, "{error}"', routes)


class TablesTest(CliBase):
    """P84, T24.4: `devui tables push <arquivo.json>` checks the file with the packer's check_tabelas before anything
    leaves the machine, and sends the list to PUT /v1/products/<pk>/tables with the publication's key (or the OIDC's
    credential); `devui tables get` prints the product's tables, ready for a push."""

    OK = [{"table": "creditos", "fields": {"valor": "number", "maquina": "text"},
           "device": {"device": ["insert"], "account": ["read", "insert"]}, "guest": {"device": ["read"]}}]

    def setUp(self):
        super().setUp()
        self.srv.shutdown()
        self.srv.server_close()
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), TablesApi)
        self.srv.requests, self.srv.reply, self.srv.tables, self.srv.version = [], None, [], 0
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.api = f"http://127.0.0.1:{self.srv.server_address[1]}"

    def write(self, value, name="tabelas.json"):
        path = os.path.join(self.tmp, name)
        with open(path, "w", encoding="utf-8") as f:
            f.write(value if isinstance(value, str) else json.dumps(value))
        return path

    def push(self, path, **kw):
        return self.run_cli("tables", "push", path, "--project-key", PKEY, **kw)

    def test_push_sends_the_list_to_the_products_route(self):
        rc, out, err = self.push(self.write(self.OK))
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(len(self.srv.requests), 1)
        req = self.srv.requests[0]
        self.assertEqual((req["method"], req["path"]), ("PUT", f"/v1/products/{PKEY}/tables"))
        self.assertEqual(req["headers"]["Authorization"], f"Bearer {KEY}")
        self.assertEqual(req["headers"]["Content-Type"], "application/json")
        self.assertTrue(req["headers"]["User-Agent"].startswith(f"devui-cli/{devui.VERSION} "))
        self.assertEqual(json.loads(req["body"]), self.OK)
        self.assertIn("versão 1", out)
        self.assertNotIn(KEY, out + err)

    def test_an_invalid_file_is_refused_before_leaving_the_machine(self):
        casos = [
            ([{"table": "creditos", "fields": {"valor": "int"}}], "tabelas.json[0].fields.valor"),
            ([{"table": "creditos", "fields": {"ts": "date"}}], "tabelas.json[0].fields.ts"),
            ([{"table": "Creditos", "fields": {"valor": "number"}}], "tabelas.json[0].table"),
            ({"table": "creditos"}, "tabelas.json"),
            ('[{"table": "creditos",', "JSON inválido"),
        ]
        for value, where in casos:
            rc, _, err = self.push(self.write(value))
            self.assertEqual(rc, devui.USAGE, (value, err))
            self.assertIn(where, err)
            self.assertIn("nada foi enviado", err)
        self.assertEqual(self.srv.requests, [])  # not even the OIDC exchange nor the route

    def test_the_list_of_before_is_refused_with_the_new_form(self):
        # P85: the "device" list of before, and a declaration without device.device, are exit code 2, naming the table
        # and the field, with nothing sent
        sem = {"table": "creditos", "fields": {"valor": "number"}}
        casos = [
            ([dict(sem, device=["read", "insert"])], "tabelas.json[0].device: \"device\" agora é um objeto: "
             "{\"device\": [...], \"account\": [...]}; a placa nos próprios registros é obrigatória (pode ser [])"),
            ([sem], "tabelas.json[0].device: \"device\" agora é um objeto"),
            ([dict(sem, device={"account": ["read"]})], "tabelas.json[0].device.device: obrigatório"),
        ]
        for value, says in casos:
            rc, out, err = self.push(self.write(value))
            self.assertEqual(rc, devui.USAGE, (value, err))
            self.assertIn(says, err)
            self.assertIn("nada foi enviado", err)
            self.assertEqual(out, "")
        self.assertEqual(self.srv.requests, [])

    def test_the_empty_list_goes(self):
        tab = [{"table": "leituras", "fields": {"valor": "number"}, "device": {"device": []}}]
        rc, out, err = self.push(self.write(tab))
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(self.srv.requests[-1]["body"]), tab)

    def test_get_shows_what_the_cloud_answers_without_converting(self):
        # the cloud answers the four lists explicit (proposal §2.2); get prints them as they are, ready for a push
        nuvem = [{"table": "leituras", "fields": {"valor": "number"}, "device": {"device": ["insert"], "account": []},
                  "guest": {"device": [], "account": []}}]
        self.srv.tables, self.srv.version = nuvem, 4
        rc, out, err = self.run_cli("tables", "get", "--project-key", PKEY)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(out), nuvem)
        rc, _, err = self.push(self.write(out, "de-volta.json"))
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.tables, nuvem)

    def test_an_invalid_file_spends_no_oidc_token(self):
        rc, _, err = self.push(self.write([{"table": "t", "fields": {}}]), key=None,
                               env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.USAGE, err)
        self.assertEqual(self.srv.requests, [])

    def test_get_prints_the_tables_ready_for_a_push(self):
        self.assertEqual(self.push(self.write(self.OK))[0], devui.OK)
        rc, out, err = self.run_cli("tables", "get", "--project-key", PKEY)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(out), self.OK)
        self.assertIn("1 tabela, versão 1", err)
        req = self.srv.requests[-1]
        self.assertEqual((req["method"], req["path"], req["body"]), ("GET", f"/v1/products/{PKEY}/tables", b""))
        # what get prints goes back as it is: a new version, the same list
        rc, out, err = self.push(self.write(out, "de-volta.json"))
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("versão 2", out)
        self.assertEqual(self.srv.tables, self.OK)

    def test_the_oidc_credential_takes_the_place_of_the_key(self):
        rc, out, err = self.push(self.write(self.OK), key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual([r["path"] for r in self.srv.requests],
                         [f"/v1/products/{PKEY}/oidc", f"/v1/products/{PKEY}/tables"])
        self.assertEqual(self.srv.requests[1]["headers"]["Authorization"], f"Bearer {CRED}")
        self.assertNotIn(JWT, out + err)
        self.assertNotIn(CRED, out + err)

    def test_no_key_sends_nothing(self):
        rc, _, err = self.push(self.write(self.OK), key=None)
        self.assertEqual(rc, devui.NO_KEY, err)
        self.assertEqual(self.srv.requests, [])

    def test_the_answers_of_the_cloud(self):
        path = self.write(self.OK)
        casos = [
            ((422, {"error": "type_changed", "why": "creditos.valor era number"}), devui.BUNDLE_REFUSED,
             "creditos.valor era number"),
            ((409, {"error": "version_changed"}), devui.BUNDLE_REFUSED, "version_changed"),
            ((429, {"error": "too_many"}), devui.DAILY_LIMIT, "429"),
            ((503, {"error": "unavailable"}), devui.UNAVAILABLE, "503"),
            ((200, {"ok": True}), devui.UNEXPECTED, "versão das tabelas"),
            ((200, {"version": True}), devui.UNEXPECTED, "versão das tabelas"),
        ]
        for reply, code, says in casos:
            self.srv.reply = reply
            rc, _, err = self.push(path)
            self.assertEqual(rc, code, (reply, err))
            self.assertIn(says, err)
        self.srv.reply = None
        rc, _, err = self.push(path, key=OTHER_KEY)
        self.assertEqual(rc, devui.KEY_REFUSED, err)
        rc, _, err = self.run_cli("tables", "push", path, "--project-key", "pk_outro")
        self.assertEqual(rc, devui.UNEXPECTED, err)
        self.assertIn("404", err)

    def test_get_without_the_list_is_not_a_success(self):
        self.srv.reply = (200, {"version": 3})
        rc, out, err = self.run_cli("tables", "get", "--project-key", PKEY)
        self.assertEqual(rc, devui.UNEXPECTED, err)
        self.assertEqual(out, "")

    def test_the_key_on_the_command_line_is_refused(self):
        rc, _, err = self.run_cli("tables", "push", self.write(self.OK), "--project-key", PKEY, "--key-file", KEY)
        self.assertEqual(rc, devui.USAGE)
        self.assertNotIn(KEY, err)
        self.assertEqual(self.srv.requests, [])


class UnpublishApi(TablesApi):
    """The fake route of the unpublishing (P84, decision 10; the server's is thingface-server-cs V1.cs): DELETE on the
    product's bundle route takes the publication in force off and answers its hash; with none, 409 no_cli_bundle;
    only to the key or the OIDC's credential."""

    def handle_any(self, method):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        srv = self.server
        srv.requests.append({"method": method, "path": self.path, "headers": dict(self.headers.items()), "body": body})
        if self.headers.get("User-Agent", "").startswith("Python-urllib"):
            return self.answer(403, b"error code: 1010")
        if method == "POST" and self.path == f"/v1/products/{PKEY}/oidc":
            if self.headers.get("Authorization") != f"Bearer {JWT}":
                return self.answer(401, {"error": "unauthorized"})
            return self.answer(201, {"credential": CRED, "expires_at": 1, "product": PKEY})
        if self.path != f"/v1/products/{PKEY}/bundle":
            return self.answer(404, {"error": "not_found"})
        if method != "DELETE":
            return self.answer(405, b"")
        if self.headers.get("Authorization") not in (f"Bearer {KEY}", f"Bearer {CRED}"):
            return self.answer(401, {"error": "unauthorized"})
        if srv.reply is not None:
            return self.answer(*srv.reply)
        if srv.published is None:
            return self.answer(409, {"error": "no_cli_bundle"})
        retired, srv.published = srv.published, None
        return self.answer(200, {"retired": retired})

    def do_DELETE(self):
        self.handle_any("DELETE")


class UnpublishTest(CliBase):
    """P84, decision 10: `devui unpublish --project-key pk_...` takes the product's publication off the air by DELETE
    /v1/products/<pk>/bundle, with the publication's key (or the OIDC's credential); the cloud's refusals keep their
    exit codes, and the key never goes into an output."""

    HASH = "ab" * 32

    def setUp(self):
        super().setUp()
        self.srv.shutdown()
        self.srv.server_close()
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), UnpublishApi)
        self.srv.requests, self.srv.reply, self.srv.published = [], None, self.HASH
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.api = f"http://127.0.0.1:{self.srv.server_address[1]}"

    def unpublish(self, **kw):
        return self.run_cli("unpublish", "--project-key", PKEY, **kw)

    def test_unpublish_deletes_the_products_bundle(self):
        rc, out, err = self.unpublish()
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(len(self.srv.requests), 1)
        req = self.srv.requests[0]
        self.assertEqual((req["method"], req["path"], req["body"]), ("DELETE", f"/v1/products/{PKEY}/bundle", b""))
        self.assertEqual(req["headers"]["Authorization"], f"Bearer {KEY}")
        self.assertTrue(req["headers"]["User-Agent"].startswith(f"devui-cli/{devui.VERSION} "))
        self.assertIn(self.HASH, out)
        self.assertNotIn(KEY, out + err)
        self.assertIsNone(self.srv.published)
        # again: nothing in force
        rc, _, err = self.unpublish()
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("nada a despublicar", err)

    def test_the_oidc_credential_takes_the_place_of_the_key(self):
        rc, out, err = self.unpublish(key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual([(r["method"], r["path"]) for r in self.srv.requests],
                         [("POST", f"/v1/products/{PKEY}/oidc"), ("DELETE", f"/v1/products/{PKEY}/bundle")])
        self.assertEqual(self.srv.requests[1]["headers"]["Authorization"], f"Bearer {CRED}")
        self.assertNotIn(JWT, out + err)
        self.assertNotIn(CRED, out + err)

    def test_no_key_sends_nothing(self):
        rc, _, err = self.unpublish(key=None)
        self.assertEqual(rc, devui.NO_KEY, err)
        self.assertEqual(self.srv.requests, [])

    def test_the_answers_of_the_cloud(self):
        casos = [
            ((409, {"error": "product_locked"}), devui.BUNDLE_REFUSED, "travado"),
            ((429, {"error": "too_many"}), devui.DAILY_LIMIT, "429"),
            ((503, {"error": "unavailable"}), devui.UNAVAILABLE, "503"),
            ((200, {"ok": True}), devui.UNEXPECTED, "hash retirado"),
        ]
        for reply, code, says in casos:
            self.srv.reply = reply
            rc, _, err = self.unpublish()
            self.assertEqual(rc, code, (reply, err))
            self.assertIn(says, err)
        self.srv.reply = None
        rc, _, err = self.unpublish(key=OTHER_KEY)
        self.assertEqual(rc, devui.KEY_REFUSED, err)
        self.assertEqual(self.srv.published, self.HASH)
        rc, _, err = self.run_cli("unpublish", "--project-key", "pk_outro")
        self.assertEqual(rc, devui.UNEXPECTED, err)
        self.assertIn("404", err)


class FirmwareApi(TablesApi):
    """The fake routes of the firmware (OTA, T38.5; the server's is thingface-server-cs Firmware/FirmwareV1.cs): POST
    .../firmware/releases keeps the .bin and answers the next release; POST .../rollouts opens one (409 rollout_open
    with one open); GET .../rollouts/<id> answers the boards in pages of `page` by `after`; pause, resume and complete
    move it, and advance opens the next phase (409 no_next_phase in the last). A list or the product goes in phases
    unless the body says `phased: false` (D-OTA28), with the server's defaults; `extra` goes into the rollout of the
    GET (a pause, the stop's rate). Only to the key or the OIDC's credential; like the edge, it refuses Python's
    User-Agent."""

    def handle_any(self, method):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        srv = self.server
        u = urllib.parse.urlsplit(self.path)
        srv.requests.append({"method": method, "path": u.path, "query": urllib.parse.parse_qsl(u.query),
                             "headers": dict(self.headers.items()), "body": body})
        if self.headers.get("User-Agent", "").startswith("Python-urllib"):
            return self.answer(403, b"error code: 1010")
        if method == "POST" and u.path == f"/v1/products/{PKEY}/oidc":
            if self.headers.get("Authorization") != f"Bearer {JWT}":
                return self.answer(401, {"error": "unauthorized"})
            return self.answer(201, {"credential": CRED, "expires_at": 1, "product": PKEY})
        base = f"/v1/products/{PKEY}/firmware/"
        if not u.path.startswith(base):
            return self.answer(404, b"")
        if self.headers.get("Authorization") not in (f"Bearer {KEY}", f"Bearer {CRED}"):
            return self.answer(401, {"error": "unauthorized"})
        if srv.reply is not None:
            return self.answer(*srv.reply)
        rest = u.path[len(base):].split("/")
        q = dict(urllib.parse.parse_qsl(u.query))
        if len(rest) == 3 and rest[0] == "releases" and rest[2] == "flash-pack" and method == "POST":
            # the flash pack (24/11): the cloud answers the release with the pack's summary
            n = int(rest[1])
            if n not in srv.release_docs:
                return self.answer(404, {"error": "not_found"})
            srv.flash_packs.append((n, int(q.get("variant", "0")), body))
            rel = dict(srv.release_docs[n], variants=list(srv.variants[n]), flash_packs=[{"variant": int(q.get("variant", "0"))}])
            return self.answer(201, {"release": rel})
        if rest == ["releases"] and method == "POST" and "attachment_of" in q:
            # the attachment (22/11): any binary, by its name and version
            if srv.attach_reply is not None:
                return self.answer(*srv.attach_reply)
            n = int(q["attachment_of"])
            if n not in srv.release_docs:
                return self.answer(404, {"error": "not_found"})
            srv.attachments.setdefault(n, []).append({"name": q["name"], "version": q["version"], "image_size": len(body),
                                                      "image_sha256": hashlib.sha256(body).hexdigest()})
            rel = dict(srv.release_docs[n], variants=list(srv.variants[n]), attachments=list(srv.attachments[n]))
            return self.answer(201, {"release": rel, "key_state": "active"})
        if rest == ["releases"] and method == "POST":
            # the variant (20/11): the range of the chip's revisions from the image's header, as the cloud reads it
            rmax = int.from_bytes(body[17:19], "little") if len(body) >= 24 else 0
            variant = {"chip": q["chip"], "rev_min": int.from_bytes(body[15:17], "little") if len(body) >= 24 else 0,
                       "rev_max": 65535 if rmax in (0, 65535) else rmax, "image_size": len(body),
                       "image_sha256": hashlib.sha256(body).hexdigest()}
            if "variant_of" in q:
                if srv.variant_reply is not None:
                    return self.answer(*srv.variant_reply)
                n = int(q["variant_of"])
                srv.variants[n].append(variant)
                rel = dict(srv.release_docs[n], variants=list(srv.variants[n]))
                return self.answer(201, {"release": rel, "key_state": "active"})
            srv.releases.append(body)
            n = len(srv.releases)
            srv.variants[n] = [variant]
            srv.release_docs[n] = {
                "id": f"rel{n}", "release": n, "version": q.get("version", "1.4.0"),
                "security_version": int(q.get("security_version", 0)), "chip": q["chip"], "image_size": len(body),
                "image_sha256": hashlib.sha256(body).hexdigest(), "key_id": q.get("key_id", "0011223344556677"),
                "commit": q.get("commit"), "notes": q.get("notes"), "state": "published"}
            return self.answer(201, {"release": dict(srv.release_docs[n], variants=list(srv.variants[n])),
                                     "key_state": "active"})
        if rest == ["releases"]:
            return self.answer(200, {"releases": [], "security_floor": 0, "kept_max": 5, "image_max": 0x600000})
        if rest == ["rollouts"] and method == "POST":
            if self.headers.get("Content-Type") != "application/json":
                return self.answer(415, b"")
            if srv.open is not None:
                return self.answer(409, {"error": "rollout_open", "rollout": srv.open})
            b = json.loads(body)
            srv.open = "r" * 26
            n = len(srv.units) if b["target"] == "product" else len(b.get("devices", []))
            srv.phased = b.get("phased", b["target"] != "device")
            srv.phase = 1
            return self.answer(201, {"rollout": {"id": srv.open, "release": b["release"], "version": "1.4.0",
                                                 "target": b["target"], "devices": n, "state": "active",
                                                 "counts": {"pending": n}, **self.phases(b)}})
        if rest == ["rollouts"]:
            return self.answer(200, {"rollouts": [], **({} if srv.current is None else {"current": srv.current})})
        if len(rest) >= 2 and rest[0] == "rollouts" and rest[1] != srv.open:
            return self.answer(404, {"error": "not_found"})
        if len(rest) == 2 and method == "GET":
            after = q.get("after")
            rows = [d for d in srv.units if after is None or d > after]
            page = rows[:srv.page]
            return self.answer(200, {"rollout": {"id": srv.open, "release": 1, "state": "active",
                                                 "counts": {"pending": len(srv.units)}, **self.phases({}),
                                                 **srv.extra},
                                     "units": [{"device_id": d, "state": "pending",
                                                **({"not_offered": srv.not_offered[d]} if d in srv.not_offered else {}),
                                                **srv.unit_extra.get(d, {})}
                                               for d in page],
                                     "next": page[-1] if len(rows) > srv.page else None})
        if len(rest) == 3 and method == "POST" and rest[2] == "advance":
            if not srv.phased or srv.phase >= 3:
                return self.answer(409, {"error": "no_next_phase", "phased": bool(srv.phased), "phase": srv.phase})
            srv.phase += 1
            return self.answer(200, {"rollout": {"id": srv.open, "release": 1, "state": "active", "counts": {},
                                                 **self.phases({})}})
        if len(rest) == 3 and method == "POST":
            state = {"pause": "paused", "resume": "active", "complete": "completed"}[rest[2]]
            v = {"rollout": {"id": srv.open, "release": 1, "state": state, "counts": {}}}
            if rest[2] == "complete":
                # the current version (22/12): with no body, the cloud decides
                if body and self.headers.get("Content-Type") != "application/json":
                    return self.answer(415, b"")
                if not body or json.loads(body)["current"]:
                    srv.current = {"rollout": srv.open, "release": 1, "version": "1.4.0", "suspended_at": None}
                v["current"] = srv.current
            return self.answer(200, v)
        return self.answer(405, b"")

    def phases(self, b):
        """The phases of the rollout's JSON (Rollouts.cs Json): phased, and the open one, the sizes and the limits."""
        srv = self.server
        if not srv.phased:
            return {"phased": False}
        return {"phased": True, "phase": srv.phase, "phase_sizes": [3, 6, 20],
                "phase_minutes": b.get("phase_minutes", 60), "failure_pct": b.get("failure_pct", 5),
                "failure_min": b.get("failure_min", 3)}


def app_image(size=4096, chip=9, rev_min=0, rev_max=0):
    """An app image's first bytes as the cloud reads them (0xE9, the chip at offset 12, the range of the chip's
    revisions at 15 and 17); the rest is filler."""
    head = (bytes([0xE9, 1, 2, 0x20]) + bytes(8) + chip.to_bytes(2, "little") + bytes(1) + rev_min.to_bytes(2, "little")
            + rev_max.to_bytes(2, "little"))
    return head + bytes(size - len(head))


class FirmwareTest(CliBase):
    """OTA, T38.5 (D-OTA20): `devui firmware publish` sends the raw .bin to POST /v1/products/<pk>/firmware/releases
    with the chip, the version (required for the ESP8266), the security_version, the key id of the transition release
    and the commit in the query; `firmware rollout` opens the rollout of a release (the product, one board or a list
    from a file); `firmware status` shows the product's rollouts or one, with every page of the boards; `pause`,
    `resume` and `complete` move it. All with the publication's key (or the OIDC's credential), no second factor; a
    bad local input sends nothing, and the cloud's refusals keep their exit codes."""

    def setUp(self):
        super().setUp()
        self.srv.shutdown()
        self.srv.server_close()
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), FirmwareApi)
        self.srv.requests, self.srv.reply, self.srv.releases, self.srv.open = [], None, [], None
        self.srv.variants, self.srv.release_docs, self.srv.variant_reply = {}, {}, None
        self.srv.attachments, self.srv.attach_reply = {}, None
        self.srv.flash_packs = []
        self.srv.units, self.srv.page = [], 500
        self.srv.phased, self.srv.phase, self.srv.extra, self.srv.not_offered = False, 1, {}, {}
        self.srv.unit_extra = {}
        self.srv.current = None
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.api = f"http://127.0.0.1:{self.srv.server_address[1]}"

    def write(self, data, name="app.bin"):
        path = os.path.join(self.tmp, name)
        with open(path, "wb" if isinstance(data, bytes) else "w", **({} if isinstance(data, bytes) else
                                                                     {"encoding": "utf-8"})) as f:
            f.write(data)
        return path

    def fw(self, *args, **kw):
        return self.run_cli("firmware", *args, "--project-key", PKEY, **kw)

    def test_publish_sends_the_raw_bin_with_the_query(self):
        image = app_image()
        rc, out, err = self.fw("publish", self.write(image), "--chip", "esp32s3", "--security-version", "3",
                               "--commit", "ci-42")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(len(self.srv.requests), 1)
        req = self.srv.requests[0]
        self.assertEqual((req["method"], req["path"]), ("POST", f"/v1/products/{PKEY}/firmware/releases"))
        self.assertEqual(req["query"], [("chip", "esp32s3"), ("security_version", "3"), ("commit", "ci-42")])
        self.assertEqual(req["body"], image)
        self.assertEqual(req["headers"]["Authorization"], f"Bearer {KEY}")
        self.assertEqual(req["headers"]["Content-Type"], "application/octet-stream")
        self.assertTrue(req["headers"]["User-Agent"].startswith(f"devui-cli/{devui.VERSION} "))
        # the release in JSON on the standard output (a CI reads the number), the summary on the error output
        v = json.loads(out)
        self.assertEqual(v["release"]["release"], 1)
        self.assertEqual(v["release"]["image_sha256"], hashlib.sha256(image).hexdigest())
        self.assertIn("release 1 publicada", err)
        self.assertIn("devui firmware rollout --release 1", err)
        self.assertNotIn(KEY, out + err)

    def test_publish_sends_the_notes_in_the_query_from_the_option_or_the_file(self):
        """D-OTA34: --notes and --notes-file go as `notes` in the query (the line breaks as \\n, the ends trimmed, the
        file's BOM dropped); the notes come back in the JSON."""
        notes = "Corrige o <b>relé</b> & o Wi-Fi\nMelhora a bateria"
        rc, out, err = self.fw("publish", self.write(app_image()), "--chip", "esp32s3",
                               "--notes", "  " + notes.replace("\n", "\r\n") + "\r\n")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[-1]["query"], [("chip", "esp32s3"), ("notes", notes)])
        self.assertEqual(json.loads(out)["release"]["notes"], notes)
        path = self.write(("\ufeff" + notes + "\n").encode("utf-8"), "NOTAS.txt")
        rc, _, err = self.fw("publish", self.write(app_image()), "--chip", "esp32s3", "--notes-file", path)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[-1]["query"], [("chip", "esp32s3"), ("notes", notes)])
        # a text file pasted in --notes brings the mark too: the cloud drops it, and it does not count in the ceiling
        for text, sent in (("\ufeff" + "a" * 2000, [("notes", "a" * 2000)]), ("\ufeff\n", [])):
            rc, _, err = self.fw("publish", self.write(app_image()), "--chip", "esp32s3", "--notes", text)
            self.assertEqual(rc, devui.OK, err)
            self.assertEqual(self.srv.requests[-1]["query"], [("chip", "esp32s3")] + sent)
        # the ceiling: 2000 characters, 1000 emojis (4000 bytes) go; only spaces is no notes
        for text in ("a" * 2000, "\U0001F600" * 1000):
            rc, _, err = self.fw("publish", self.write(app_image()), "--chip", "esp32s3", "--notes", text)
            self.assertEqual(rc, devui.OK, err)
            self.assertEqual(self.srv.requests[-1]["query"], [("chip", "esp32s3"), ("notes", text)])
        rc, _, err = self.fw("publish", self.write(app_image()), "--chip", "esp32s3", "--notes", " \n ")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[-1]["query"], [("chip", "esp32s3")])

    def test_bad_notes_send_nothing(self):
        """D-OTA34: past 2000 characters or 4000 bytes, a control character, both options, a file that is not UTF-8:
        exit code 2 and nothing sent."""
        image = self.write(app_image())
        for args, word in ((("--notes", "a" * 2001), "teto"), (("--notes", "\U0001F600" * 1001), "teto"),
                           (("--notes", "sino\x07"), "controle"),
                           (("--notes", "a", "--notes-file", image), "not allowed with argument"),
                           (("--notes-file", self.write(b"\xff\xfe\x00", "ruim.txt")), "UTF-8"),
                           (("--notes-file", os.path.join(self.tmp, "nenhum.txt")), "não consegui ler"),
                           (("--notes-file", self.write(b"a" * (64 * 1024 + 1), "grande.txt")), "teto")):
            rc, _, err = self.fw("publish", image, "--chip", "esp32s3", *args)
            self.assertEqual(rc, devui.USAGE, (args, err))
            self.assertIn(word, err)
        self.assertEqual(self.srv.requests, [])
        # the cloud's refusal in words
        self.srv.reply = (400, {"error": "invalid_notes", "why": "notes: até 2000 caracteres", "max": 2000,
                                "max_bytes": 4000})
        rc, _, err = self.fw("publish", image, "--chip", "esp32s3", "--notes", "x")
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("as notas: até 2000 caracteres e 4000 bytes de UTF-8", err)

    def test_two_images_make_one_release_with_a_variant_for_each_revision(self):
        """Variants (20/11, D3): the first .bin makes the release with the notes and the commit; the second joins it by
        variant_of, with the same version, security_version and key, without the notes. The JSON is the release with
        its two variants, and the summary names each range."""
        v1 = app_image(chip=0x12, rev_min=0, rev_max=199)
        v3 = app_image(chip=0x12, rev_min=300, rev_max=399)
        rc, out, err = self.fw("publish", self.write(v1, "p4-v1.bin"), self.write(v3, "p4-v3.bin"), "--chip", "esp32p4",
                               "--security-version", "2", "--commit", "abc", "--notes", "Nova tela")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(len(self.srv.requests), 2)
        first, second = self.srv.requests
        self.assertEqual(first["query"], [("chip", "esp32p4"), ("security_version", "2"), ("commit", "abc"),
                                          ("notes", "Nova tela")])
        self.assertEqual(second["query"], [("chip", "esp32p4"), ("security_version", "2"), ("variant_of", "1")])
        self.assertEqual((first["body"], second["body"]), (v1, v3))
        v = json.loads(out)
        self.assertEqual([(x["rev_min"], x["rev_max"]) for x in v["release"]["variants"]], [(0, 199), (300, 399)])
        self.assertIn("release 1 publicada", err)
        self.assertIn("esp32p4 v0.0 a v1.99", err)
        self.assertIn("esp32p4 v3.0 a v3.99", err)
        # one more image into an existing release: only variant_of, no notes nor commit
        rc, out, err = self.fw("publish", self.write(app_image(chip=0x12, rev_min=500), "p4-v5.bin"), "--chip",
                               "esp32p4", "--variant-of", "1")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[-1]["query"], [("chip", "esp32p4"), ("variant_of", "1")])
        self.assertIn("esp32p4 v5.0 a *", err)

    @staticmethod
    def sdk_table():
        """The SDK's partition table (ota_0 at 0x10000), as the IDF writes it, without the MD5."""
        def e(label, t, st, off, size):
            return (b"\xaa\x50" + bytes([t, st]) + off.to_bytes(4, "little") + size.to_bytes(4, "little")
                    + label.ljust(16, b"\x00") + bytes(4))
        body = (e(b"nvs", 1, 2, 0x9000, 0x5000) + e(b"otadata", 1, 0, 0xE000, 0x2000) + e(b"ota_0", 0, 0x10, 0x10000, 0x1E0000)
                + e(b"devui", 1, 2, 0x3D0000, 0x4000))
        return body + b"\xff" * (0xC00 - len(body))

    def build_dir(self, chip="esp32s3", app_offset="0x10000", encrypted="false", boot_chip=9):
        """An ESP-IDF build folder of its own with its flasher_args.json and the parts."""
        d = tempfile.mkdtemp(dir=self.tmp)
        os.makedirs(os.path.join(d, "bootloader"), exist_ok=True)
        os.makedirs(os.path.join(d, "partition_table"), exist_ok=True)
        with open(os.path.join(d, "bootloader", "bootloader.bin"), "wb") as f:
            f.write(b"\xe9" + bytes(11) + boot_chip.to_bytes(2, "little") + bytes(986))
        with open(os.path.join(d, "partition_table", "partition-table.bin"), "wb") as f:
            f.write(self.sdk_table())
        with open(os.path.join(d, "ota_data_initial.bin"), "wb") as f:
            f.write(b"\xff" * 0x2000)
        with open(os.path.join(d, "flasher_args.json"), "w", encoding="utf-8") as f:
            json.dump({"bootloader": {"offset": "0x0", "file": "bootloader/bootloader.bin", "encrypted": encrypted},
                       "partition-table": {"offset": "0x8000", "file": "partition_table/partition-table.bin"},
                       "otadata": {"offset": "0xe000", "file": "ota_data_initial.bin"},
                       "app": {"offset": app_offset, "file": "app.bin"},
                       "extra_esptool_args": {"chip": chip}}, f)
        return d

    @staticmethod
    def dvfu(body):
        """The parts of a DVFU body: (kind, offset, bytes)."""
        assert body[:5] == b"DVFU\x01"
        n, i, out = body[5], 6, []
        for _ in range(n):
            size = int.from_bytes(body[i + 5:i + 9], "little")
            out.append((body[i], int.from_bytes(body[i + 1:i + 5], "little"), body[i + 9:i + 9 + size]))
            i += 9 + size
        assert i == len(body)
        return out

    def test_the_flash_pack_goes_from_the_build_folder(self):
        """`firmware flash-pack --build` (24/11): the parts of the flasher_args.json, the app with no bytes, to
        .../releases/<n>/flash-pack?variant=K; `publish --flash-pack` sends it right after the image."""
        rc, _, err = self.fw("publish", self.write(app_image()), "--chip", "esp32s3", "--flash-pack", self.build_dir())
        self.assertEqual(rc, devui.OK, err)
        req = self.srv.requests[-1]
        self.assertEqual((req["path"], req["query"]), (f"/v1/products/{PKEY}/firmware/releases/1/flash-pack", [("variant", "0")]))
        parts = self.dvfu(req["body"])
        self.assertEqual([(k, o) for k, o, _ in parts], [(1, 0x0), (2, 0x8000), (3, 0xE000), (4, 0x10000)])
        self.assertEqual(parts[-1][2], b"")
        self.assertEqual(parts[1][2], self.sdk_table())
        # o mesmo depois, numa release já publicada, e parte por parte
        rc, _, err = self.fw("flash-pack", "--release", "1", "--variant", "0", "--build", self.build_dir())
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[-1]["body"], req["body"])
        boot = self.write(b"\xe9" + bytes(10), "boot.bin")
        rc, _, err = self.fw("flash-pack", "--release", "1", "--part", "bootloader:0x0:" + boot, "--part",
                             "table:0x8000:" + self.write(self.sdk_table(), "t.bin"), "--part",
                             "otadata:0xe000:" + self.write(b"\xff" * 0x2000, "o.bin"), "--part", "app:0x10000")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual([(k, o) for k, o, _ in self.dvfu(self.srv.requests[-1]["body"])],
                         [(1, 0), (2, 0x8000), (3, 0xE000), (4, 0x10000)])

    def test_a_bad_flash_pack_sends_nothing(self):
        """Read and checked before anything goes: the build of another chip, the app where the table does not put it,
        a part twice, the app with a file, --build and --part together, no flasher_args.json."""
        n = len(self.srv.requests)
        cases = [
            ("publish", self.write(app_image()), "--chip", "esp32c3", "--flash-pack", self.build_dir()),
            ("flash-pack", "--release", "1", "--build", self.build_dir(app_offset="0x20000")),
            ("flash-pack", "--release", "1", "--part", "app:0x10000", "--part", "app:0x20000"),
            ("flash-pack", "--release", "1", "--part", "app:0x10000:x.bin"),
            ("flash-pack", "--release", "1", "--part", "table:0x8100:x.bin"),
            ("flash-pack", "--release", "1", "--build", self.build_dir(), "--part", "app:0x10000"),
            ("flash-pack", "--release", "1", "--build", self.tmp),
            # revisão de 25/11: o bootloader de outro chip, o build cifrado, a tabela com otadata e o pacote sem ele
            ("flash-pack", "--release", "1", "--build", self.build_dir(boot_chip=5)),
            ("flash-pack", "--release", "1", "--build", self.build_dir(encrypted="true")),
            ("flash-pack", "--release", "1", "--part", "table:0x8000:" + self.write(self.sdk_table(), "t2.bin"),
             "--part", "app:0x10000"),
        ]
        for args in cases:
            rc, _, err = self.fw(*args)
            self.assertNotEqual(rc, devui.OK, args)
            self.assertEqual(len(self.srv.requests), n, (args, err))
        self.assertEqual(self.srv.flash_packs, [])

    def test_attachments_join_the_release_after_its_image(self):
        """The release's attachments (22/11): each --attach goes after the image, by attachment_of with its name and
        version, the binary as it is (no 0xE9 needed); --attach-to adds them to a release with no .bin. The summary names
        them."""
        image = app_image(chip=0x12)
        c6 = b"\x00c6 firmware" * 50
        rc, out, err = self.fw("publish", self.write(image, "p4.bin"), "--chip", "esp32p4", "--security-version", "1",
                               "--attach", "c6:1.2.0:" + self.write(c6, "c6.bin"))
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(len(self.srv.requests), 2)
        self.assertEqual(self.srv.requests[1]["query"], [("attachment_of", "1"), ("name", "c6"), ("version", "1.2.0")])
        self.assertEqual(self.srv.requests[1]["body"], c6)
        self.assertEqual([x["name"] for x in json.loads(out)["release"]["attachments"]], ["c6"])
        self.assertIn(f"anexos: c6 1.2.0 ({len(c6)} B)", err)
        rc, _, err = self.fw("publish", "--attach-to", "1", "--attach", "gps:3:" + self.write(b"g", "gps.bin"))
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[-1]["query"], [("attachment_of", "1"), ("name", "gps"), ("version", "3")])
        self.assertIn("anexos: c6 1.2.0", err)
        self.assertIn("gps 3 (1 B)", err)

    def test_a_bad_attachment_sends_nothing_and_a_refused_one_says_how_to_go_on(self):
        """All the attachments are read before anything goes, and --attach-to takes nothing but --attach; when the
        cloud refuses one after the image, the message gives the command for the rest (--attach-to)."""
        image = self.write(app_image(chip=0x12), "p4.bin")
        for args, word in ((("--attach", "C6:1:x.bin"), "NOME:VERSÃO:ARQUIVO"),
                           (("--attach", "c6:1:" + self.write(b"", "vazio.bin")), "está vazio"),
                           (("--attach", "c6:1:" + self.write(b"a", "a.bin"), "--attach", "c6:2:" + self.write(b"b", "b.bin")),
                            "cada nome uma vez")):
            rc, _, err = self.fw("publish", image, "--chip", "esp32p4", *args)
            self.assertEqual(rc, devui.USAGE, err)
            self.assertIn(word, err)
        rc, _, err = self.fw("publish", "--attach-to", "1", "--chip", "esp32p4", "--attach", "c6:1:" + self.write(b"a", "a.bin"))
        self.assertEqual(rc, devui.USAGE, err)
        self.assertIn("--attach-to só leva --attach", err)
        rc, _, err = self.fw("publish", "--attach-to", "1")
        self.assertEqual(rc, devui.USAGE, err)
        self.assertEqual(self.srv.requests, [])
        self.srv.attach_reply = (409, {"error": "too_many_attachments", "max": 4})
        g = self.write(b"g", "gps.bin")
        rc, _, err = self.fw("publish", image, "--chip", "esp32p4", "--attach", "gps:3:" + g)
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("no máximo 4 anexos", err)
        self.assertIn(f"devui firmware publish --attach-to 1 --attach {shlex.quote('gps:3:' + g)} --project-key {PKEY}", err)
        self.assertNotIn("nada mudou na nuvem", err)

    def test_a_bad_second_image_sends_nothing_and_a_refused_one_says_how_to_go_on(self):
        """All the images are checked before anything goes; when the cloud refuses the second, the release has the
        first, and the message gives the command for the rest (--variant-of). The notes do not go with
        --variant-of."""
        v1 = self.write(app_image(chip=0x12, rev_min=0, rev_max=199), "p4-v1.bin")
        rc, _, err = self.fw("publish", v1, self.write(b"\x7fELF" + bytes(64), "p4-v3.elf"), "--chip", "esp32p4")
        self.assertEqual(rc, devui.USAGE, err)
        self.assertIn("0xE9", err)
        rc, _, err = self.fw("publish", v1, "--chip", "esp32p4", "--variant-of", "1", "--notes", "x")
        self.assertEqual(rc, devui.USAGE, err)
        self.assertIn("--variant-of", err)
        self.assertEqual(self.srv.requests, [])
        self.srv.variant_reply = (409, {"error": "overlapping_revisions", "chip": "esp32p4", "rev_min": 100,
                                        "rev_max": 65535, "with_rev_min": 0, "with_rev_max": 199})
        v3 = self.write(app_image(chip=0x12, rev_min=100), "p4-v3.bin")
        rc, _, err = self.fw("publish", v1, v3, "--chip", "esp32p4")
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("v1.0 a *", err)
        self.assertIn("encosta", err)
        # the command for the rest runs as printed: the project's key and the API (not the default) go with it, the
        # path quoted; and no "nothing changed" (the release changed: it has the first image)
        self.assertIn(f"devui firmware publish {shlex.quote(v3)} --chip esp32p4 --variant-of 1 --project-key {PKEY}", err)
        self.assertIn(f"--api {shlex.quote(self.api)}", err)
        self.assertIn("não entrou, e a release 1 ficou como estava antes dela", err)
        self.assertNotIn("nada mudou na nuvem", err)
        self.assertEqual(len(self.srv.releases), 1)
        for reply, word in (((409, {"error": "variant_mismatch", "field": "version", "image": "2.0", "release": "1.0"}),
                             "outra version"),
                            ((409, {"error": "release_in_rollout", "release": 1}), "já foi implantada"),
                            ((409, {"error": "variant_no_rollback", "chip": "esp8266"}), "release só dele"),
                            ((409, {"error": "too_many_variants", "max": 8}), "no máximo 8 imagens"),
                            ((409, {"error": "firmware_storage_full", "max": 3221225472, "used": 3221225000,
                                    "needed": 4096}), "guarda 3221225000 B de 3221225472 B")):
            self.srv.variant_reply = reply
            rc, _, err = self.fw("publish", v3, "--chip", "esp32p4", "--variant-of", "1")
            self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
            self.assertIn(word, err)

    def test_the_esp8266_needs_the_version_and_nothing_goes_without_it(self):
        path = self.write(app_image(chip=0x8266 & 0xFFFF))
        rc, _, err = self.fw("publish", path, "--chip", "esp8266")
        self.assertEqual(rc, devui.USAGE, err)
        self.assertIn("--version", err)
        self.assertEqual(self.srv.requests, [])
        rc, _, err = self.fw("publish", path, "--chip", "esp8266", "--version", "2.0.1")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[0]["query"], [("chip", "esp8266"), ("version", "2.0.1")])

    def test_the_transition_release_names_the_key(self):
        rc, _, err = self.fw("publish", self.write(app_image()), "--chip", "esp32", "--key-id", "0123456789abcdef")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.srv.requests[0]["query"], [("chip", "esp32"), ("key_id", "0123456789abcdef")])

    def test_a_bad_local_input_sends_nothing(self):
        good = self.write(app_image())
        casos = [
            (("publish", self.write(b"\x7fELF" + bytes(64), "app.elf"), "--chip", "esp32"), "0xE9"),
            (("publish", self.write(app_image(devui.FIRMWARE_MAX + 1), "grande.bin"), "--chip", "esp32"), "teto"),
            (("publish", self.write(b"", "vazio.bin"), "--chip", "esp32"), "vazio"),
            (("publish", os.path.join(self.tmp, "nao-existe.bin"), "--chip", "esp32"), "não consegui ler"),
            (("publish", good, "--chip", "ESP32-S3"), "invalid choice"),
            (("publish", good, "--chip", "esp32", "--key-id", "ABC"), "16 hex"),
            (("publish", good, "--chip", "esp32", "--commit", "tem espaço"), "--commit"),
            (("publish", good, "--chip", "esp32", "--version", "v" * 33), "32 bytes"),
            (("publish", good, "--chip", "esp32", "--security-version", "-1"), "--security-version"),
            (("rollout", "--release", "0", "--product"), "--release"),
            (("rollout", "--release", "1"), "one of the arguments"),
            (("rollout", "--release", "1", "--product", "--device", "placa1"), "not allowed with"),
            (("rollout", "--release", "1", "--device", "Placa_1"), "--device"),
            (("rollout", "--release", "1", "--devices", self.write("placa1\nPLACA2\n", "lista.txt")), "linha 2"),
            (("rollout", "--release", "1", "--devices", self.write("# só comentário\n\n", "nada.txt")), "de 1 a"),
            (("rollout", "--release", "1", "--devices", self.write("\n".join(f"p{i}" for i in range(1001)),
                                                                  "muitas.txt")), "de 1 a 1000"),
            (("status", "../outro"), "status"),
            (("pause",), "pause"),
            (("advance",), "advance"),
            # the phases (D-OTA28): only a list or the product, --no-phases alone, the server's ranges
            (("rollout", "--release", "1", "--device", "placa1", "--no-phases"), "só da lista e do produto"),
            (("rollout", "--release", "1", "--device", "placa1", "--failure-pct", "10"), "só da lista e do produto"),
            (("rollout", "--release", "1", "--product", "--no-phases", "--failure-min", "2"), "não combina"),
            (("rollout", "--release", "1", "--product", "--failure-pct", "101"), "--failure-pct"),
            (("rollout", "--release", "1", "--product", "--failure-min", "0"), "--failure-min"),
            (("rollout", "--release", "1", "--product", "--failure-min", "1001"), "--failure-min"),
            (("rollout", "--release", "1", "--product", "--phase-minutes", "10081"), "--phase-minutes"),
            (("rollout", "--release", "1", "--product", "--phase-minutes", "-1"), "--phase-minutes"),
        ]
        for args, says in casos:
            rc, _, err = self.fw(*args)
            self.assertEqual(rc, devui.USAGE, (args, err))
            self.assertIn(says, err, args)
        self.assertEqual(self.srv.requests, [])

    def test_the_rollout_targets(self):
        self.srv.units = ["placa1", "placa2", "placa3"]
        rc, out, err = self.fw("rollout", "--release", "4", "--product")
        self.assertEqual(rc, devui.OK, err)
        req = self.srv.requests[-1]
        self.assertEqual((req["method"], req["path"]), ("POST", f"/v1/products/{PKEY}/firmware/rollouts"))
        self.assertEqual(req["headers"]["Content-Type"], "application/json")
        self.assertEqual(json.loads(req["body"]), {"release": 4, "target": "product"})
        rid = json.loads(out)["rollout"]["id"]
        self.assertIn(f"devui firmware status {rid}", err)
        # one open per product (D-OTA21): the cloud's 409 says which
        rc, _, err = self.fw("rollout", "--release", "4", "--device", "placa1")
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("rollout_open", err)
        self.assertIn(rid, err)
        self.assertEqual(json.loads(self.srv.requests[-1]["body"]), {"release": 4, "target": "device",
                                                                     "devices": ["placa1"]})
        self.srv.open = None
        lista = self.write("placa2  # a de teste\n\nplaca3\nplaca2\n", "lista.txt")
        rc, _, err = self.fw("rollout", "--release", "4", "--devices", lista)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(self.srv.requests[-1]["body"]), {"release": 4, "target": "list",
                                                                     "devices": ["placa2", "placa3"]})
        self.srv.open = None
        rc, _, err = self.fw("rollout", "--release", "4", "--devices", "-", stdin="placa9\n")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(self.srv.requests[-1]["body"])["devices"], ["placa9"])

    def test_the_phases_go_by_default_and_the_options_shape_them(self):
        """D-OTA28: with nothing said, the body is the same (the cloud goes in phases for a list and the product) and
        the summary says the phase; --no-phases is `phased: false`; the limits go with `phased: true`."""
        self.srv.units = [f"p{i:02d}" for i in range(20)]
        rc, out, err = self.fw("rollout", "--release", "4", "--product")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(self.srv.requests[-1]["body"]), {"release": 4, "target": "product"})
        self.assertTrue(json.loads(out)["rollout"]["phased"])
        self.assertIn("fase 1 de 3, até 3 placas", err)
        self.srv.open = None
        rc, out, err = self.fw("rollout", "--release", "4", "--product", "--no-phases")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(self.srv.requests[-1]["body"]), {"release": 4, "target": "product", "phased": False})
        self.assertIn("sem fases (todas de uma vez)", err)
        self.srv.open = None
        lista = self.write("placa1\nplaca2\n", "lista.txt")
        rc, out, err = self.fw("rollout", "--release", "4", "--devices", lista, "--failure-pct", "10", "--failure-min",
                               "2", "--phase-minutes", "0")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(self.srv.requests[-1]["body"]),
                         {"release": 4, "target": "list", "devices": ["placa1", "placa2"], "phased": True,
                          "failure_pct": 10, "failure_min": 2, "phase_minutes": 0})
        self.srv.open = None
        rc, out, err = self.fw("rollout", "--release", "4", "--product", "--failure-pct", "0")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(self.srv.requests[-1]["body"]),
                         {"release": 4, "target": "product", "phased": True, "failure_pct": 0})
        # a board alone: never phases, and the body says nothing of them
        self.srv.open = None
        rc, out, err = self.fw("rollout", "--release", "4", "--device", "placa1")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(self.srv.requests[-1]["body"]), {"release": 4, "target": "device",
                                                                     "devices": ["placa1"]})

    def test_status_says_the_phase_and_why_it_is_paused(self):
        """The summary of `status` (D-OTA29): the phase, and the pause by the automatic stop with its rate, or by hand;
        the list too. The standard output stays the cloud's JSON."""
        self.srv.units = [f"p{i:02d}" for i in range(20)]
        rc, out, _ = self.fw("rollout", "--release", "1", "--product")
        rid = json.loads(out)["rollout"]["id"]
        self.srv.extra = {"state": "paused", "paused_reason": "failure_rate", "stopped_failing": 1,
                          "stopped_population": 3}
        rc, out, err = self.fw("status", rid)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(out)["rollout"]["paused_reason"], "failure_rate")
        self.assertIn("paused; fase 1 de 3, até 3 placas", err)
        self.assertIn("pausada pela parada automática: 1 de 3 placas das fases abertas falharam ou reverteram "
                      "(limite 5 %)", err)
        self.assertIn("devui firmware resume", err)
        self.srv.extra = {"state": "paused", "paused_reason": "manual"}
        rc, out, err = self.fw("status", rid)
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("pausada à mão", err)
        self.assertNotIn("parada automática", err)
        self.srv.extra = {}
        rc, out, err = self.fw("status", rid)
        self.assertNotIn("pausada", err)
        # the list: one line a rollout
        self.srv.reply = (200, {"rollouts": [{"id": "a" * 26, "release": 3, "state": "paused", "paused_reason":
                                              "failure_rate", "phased": True, "phase": 2, "phase_sizes": [3, 6, 20],
                                              "failure_pct": 5, "stopped_failing": 2, "stopped_population": 6,
                                              "counts": {"reverted": 2}}]})
        rc, out, err = self.fw("status")
        self.assertEqual(rc, devui.OK, err)
        self.assertIn(f"implantação {'a' * 26}, release 3: paused; fase 2 de 3, até 6 placas; pausada pela parada "
                      "automática: 2 de 6 placas", err)
        self.assertNotIn("sem espaço", err)
        # D-OTA42: the boards without room for the image say why
        self.srv.reply = (200, {"rollouts": [{"id": "b" * 26, "release": 4, "state": "active", "phased": False,
                                              "counts": {"applied": 1, "no_space": 2}}]})
        rc, out, err = self.fw("status")
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("applied 1, no_space 2 (2 sem espaço livre para a imagem", err)
        self.assertIn("layout 4m1m ou 4m2m", err)

    def test_status_says_why_a_board_got_no_offer(self):
        """The unit's not_offered (20/12/2026): `firmware status <id>` says, a board a line, why the cloud did not offer
        and what to do; the floor with its numbers; a reason this CLI does not know by its code; nothing for the
        others, and nothing for a reason that is not a plain word."""
        self.srv.units = [f"p{i:02d}" for i in range(6)]
        self.srv.not_offered = {
            "p00": {"reason": "floor", "device_floor": 1, "release_floor": 0, "at": 1},
            "p01": {"reason": "key", "at": 1},
            "p02": {"reason": "new_reason", "at": 1},
            "p03": {"reason": "x\x1b[31m", "at": 1},
            "p04": None,
        }
        rc, out, _ = self.fw("rollout", "--release", "1", "--product")
        rid = json.loads(out)["rollout"]["id"]
        rc, out, err = self.fw("status", rid)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(out)["units"][0]["not_offered"]["device_floor"], 1)
        self.assertIn("placa p00 sem oferta: a placa guarda o piso de segurança 1, acima do da release (0); publique "
                      "com --security-version 1 ou mais", err)
        self.assertIn("placa p01 sem oferta: a chave que assinou a release não está no firmware da placa", err)
        self.assertIn("placa p02 sem oferta: motivo new_reason", err)
        for quiet in ("p03", "p04", "p05"):
            self.assertNotIn(f"placa {quiet}", err)
        self.assertNotIn("\x1b", err)
        # many: the first lines, and the count of the rest
        self.srv.units = [f"q{i:02d}" for i in range(devui.NOT_OFFERED_LINES + 3)]
        self.srv.not_offered = {d: {"reason": "ota_off"} for d in self.srv.units}
        self.srv.page = 500
        rc, out, err = self.fw("status", rid)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(err.count("sem oferta: o firmware da placa não ligou"), devui.NOT_OFFERED_LINES)
        self.assertIn("e mais 3 placas sem oferta", err)

    def test_status_says_the_refusals_and_the_failures_in_words(self):
        """20/12/2026: `firmware status <id>` says, a board a line, why it refused (the reason of its last FW_STATUS,
        while deferred or refused) and its failures (the last_failure the cloud keeps apart: how many, the error and
        where the download stopped). Nothing for a board with neither, nor for a reason out of the table."""
        self.srv.units = [f"p{i:02d}" for i in range(6)]
        busy = {"state": 2, "reason": 1, "progress": None, "error": None}
        self.srv.unit_extra = {
            "p00": {"state": "deferred", "last_status": busy},
            "p01": {"state": "downloading", "failures": 2,
                    "last_status": {"state": 3, "reason": None, "progress": 30, "error": None},
                    "last_failure": {"state": 7, "error": 3, "progress": 71, "at": 1}},
            "p02": {"state": "refused", "last_status": {"state": 2, "reason": 4}},
            "p03": {"state": "reverted", "failures": 0, "last_failure": {"state": 6, "error": 18, "progress": None}},
            "p04": {"state": "deferred", "last_status": {"state": 2, "reason": 77}},
            # a reason left in a status that is no refusal, and a board that downloads: nothing
            "p05": {"state": "downloading", "last_status": {"state": 3, "reason": 1, "progress": 5}},
        }
        rc, out, _ = self.fw("rollout", "--release", "1", "--product")
        rid = json.loads(out)["rollout"]["id"]
        rc, out, err = self.fw("status", rid)
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("placa p00: recusou a oferta: ocupado (outra atualização em andamento na placa) (a nuvem oferece "
                      "de novo)", err)
        self.assertIn("placa p01: falhou 2 vezes, a última com o erro 3 (prazo, 30 s sem receber dados) aos 71 % do "
                      "download", err)
        self.assertIn("placa p02: recusou a oferta: a chave da release não está no firmware da placa", err)
        self.assertNotIn("placa p02: recusou a oferta: a chave da release não está no firmware da placa (a nuvem", err)
        self.assertIn("placa p03: revertida 1 vez, a última com o erro 18 (reiniciou antes de confirmar e foi "
                      "revertida)", err)
        for quiet in ("p04", "p05"):
            self.assertNotIn(f"placa {quiet}", err)

    def test_advance_opens_the_next_phase_by_hand(self):
        """D-OTA32: `firmware advance` is POST .../advance; in the last phase, or with no phases, the cloud's 409
        no_next_phase says so (5); the key of a developer is the 403 admin_only (11)."""
        self.srv.units = [f"p{i:02d}" for i in range(20)]
        rc, out, _ = self.fw("rollout", "--release", "1", "--product")
        rid = json.loads(out)["rollout"]["id"]
        rc, out, err = self.fw("advance", rid)
        self.assertEqual(rc, devui.OK, err)
        req = self.srv.requests[-1]
        self.assertEqual((req["method"], req["path"]), ("POST", f"/v1/products/{PKEY}/firmware/rollouts/{rid}/advance"))
        self.assertEqual(json.loads(out)["rollout"]["phase"], 2)
        self.assertIn("na fase seguinte, aberta à mão; fase 2 de 3, até 6 placas", err)
        self.assertEqual(self.fw("advance", rid)[0], devui.OK)
        rc, _, err = self.fw("advance", rid)
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("no_next_phase", err)
        self.assertIn("já está na última fase (3)", err)
        self.srv.reply = (409, {"error": "no_next_phase", "phased": False, "phase": 1})
        rc, _, err = self.fw("advance", rid)
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("não vai em fases", err)
        self.srv.reply = (403, {"error": "admin_only"})
        rc, _, err = self.fw("advance", rid)
        self.assertEqual(rc, devui.FORBIDDEN, err)
        self.assertIn("administrador", err)
        self.srv.reply = None
        rc, _, err = self.fw("advance", "x" * 26)
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("não existe neste produto", err)

    def test_the_refusals_of_the_rollout(self):
        """The 409 pilot_required of an ESP8266 release with no pilot board (D-OTA15) in clear words, with the way out;
        the 400 invalid_phases by its why."""
        casos = [
            ((409, {"error": "pilot_required", "release": 2, "chip": "esp8266"}),
             ["release 2 é de esp8266, que não volta sozinha", "placa-piloto",
              "devui firmware rollout --release 2 --device <placa>"]),
            ((400, {"error": "invalid_phases", "why": "device_target", "failure_pct_max": 100}),
             ["as fases são só da lista e do produto"]),
            ((400, {"error": "invalid_phases", "why": "limits_without_phases"}), ["não combinam com --no-phases"]),
            ((400, {"error": "invalid_phases", "why": "out_of_range", "failure_pct_max": 100, "failure_min_max": 1000,
                    "phase_minutes_max": 10080}), ["--failure-pct de 0 a 100", "--phase-minutes de 0 a 10080"]),
        ]
        for reply, says in casos:
            self.srv.reply = reply
            rc, _, err = self.fw("rollout", "--release", "2", "--product")
            self.assertEqual(rc, devui.BUNDLE_REFUSED, (reply, err))
            for text in says:
                self.assertIn(text, err, reply)
            self.assertIn("nada mudou na nuvem", err)
            # what a maker reads: no acronym of the planning (a decision, a task, a proposal)
            self.assertNotRegex(err, r"D-OTA|\bT\d+\.\d+|\bP\d{2}\b", reply)

    def test_status_joins_every_page_and_the_moves(self):
        self.srv.units, self.srv.page = [f"p{i:03d}" for i in range(7)], 3
        rc, out, _ = self.fw("rollout", "--release", "1", "--product")
        rid = json.loads(out)["rollout"]["id"]
        rc, out, err = self.fw("status", rid)
        self.assertEqual(rc, devui.OK, err)
        v = json.loads(out)
        self.assertEqual([u["device_id"] for u in v["units"]], self.srv.units)
        self.assertIsNone(v["next"])
        gets = [r for r in self.srv.requests if r["method"] == "GET"]
        self.assertEqual([r["query"] for r in gets], [[], [("after", "p002")], [("after", "p005")]])
        self.assertTrue(all(r["path"] == f"/v1/products/{PKEY}/firmware/rollouts/{rid}" for r in gets))
        self.assertIn("pending 7", err)
        rc, out, err = self.fw("status")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(out), {"rollouts": []})
        self.assertEqual(self.srv.requests[-1]["path"], f"/v1/products/{PKEY}/firmware/rollouts")
        for act, state in (("pause", "paused"), ("resume", "active"), ("complete", "completed")):
            rc, out, err = self.fw(act, rid)
            self.assertEqual(rc, devui.OK, err)
            self.assertEqual(json.loads(out)["rollout"]["state"], state)
            req = self.srv.requests[-1]
            self.assertEqual((req["method"], req["path"]), ("POST", f"/v1/products/{PKEY}/firmware/rollouts/{rid}/{act}"))
        rc, _, err = self.fw("pause", "x" * 26)
        self.assertEqual(rc, devui.BUNDLE_REFUSED, err)
        self.assertIn("não existe neste produto", err)
        rc, out, err = self.fw("releases")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(out)["security_floor"], 0)

    def test_the_current_version(self):
        # status shows it; complete lets the cloud decide, and --no-current leaves it as it was
        for args, body, becomes in (((), b"", True), (("--no-current",), b'{"current":false}', False)):
            self.srv.open, self.srv.current = "r" * 26, None
            rc, out, err = self.fw("complete", "r" * 26, *args)
            self.assertEqual(rc, devui.OK, err)
            req = self.srv.requests[-1]
            self.assertEqual((req["path"].rsplit("/", 1)[-1], req["body"]), ("complete", body))
            self.assertEqual("é a versão vigente do produto" in err, becomes, err)
            self.assertEqual(json.loads(out)["current"] is not None, becomes)
        rc, _, err = self.fw("status")
        self.assertEqual(rc, devui.OK, err)
        self.assertNotIn("vigente", err)
        self.srv.current = {"rollout": "r" * 26, "release": 3, "version": "1.4.0", "suspended_at": None}
        self.assertIn("versão vigente: release 3 (1.4.0)\n", self.fw("status")[2])
        self.srv.current.update(suspended_at=1, suspended_reason="failure_rate", stopped_failing=3, stopped_population=20)
        self.assertIn("suspensa pela parada automática: 3 de 20 placas", self.fw("status")[2])
        self.srv.current.update(suspended_reason="manual")
        self.assertIn("suspensa à mão", self.fw("status")[2])
        # only complete has the option, and nothing goes with it elsewhere
        n = len(self.srv.requests)
        self.assertEqual(self.fw("pause", "r" * 26, "--no-current")[0], devui.USAGE)
        self.assertEqual(len(self.srv.requests), n)

    def test_the_answers_of_the_cloud(self):
        path = self.write(app_image())
        casos = [
            ((403, {"error": "admin_only"}), devui.FORBIDDEN, "administrador"),
            ((403, {"error": "plan_required", "feature": "firmware"}), devui.FORBIDDEN, "planos pagos"),
            ((403, b"error code: 1010"), devui.UNEXPECTED, "borda"),
            ((400, {"error": "invalid_firmware", "check": "chip", "why": "a imagem é de outro chip"}),
             devui.BUNDLE_REFUSED, "a imagem é de outro chip"),
            ((400, {"error": "version_mismatch", "image_version": "1.4.0", "version": "1.5"}), devui.BUNDLE_REFUSED,
             "1.4.0"),
            # a imagem do core Arduino-ESP32 (o servidor manda o image_project) e a do ESP8266 (sem ele)
            ((400, {"error": "version_required", "chip": "esp32s3", "image_project": "arduino-lib-builder"}),
             devui.BUNDLE_REFUSED, "core Arduino-ESP32 (project_name arduino-lib-builder)"),
            ((400, {"error": "version_required", "chip": "esp8266"}), devui.BUNDLE_REFUSED, "imagem do ESP8266"),
            ((409, {"error": "security_version_rollback", "min": 7, "security_version": 2}), devui.BUNDLE_REFUSED,
             "piso do produto (7)"),
            ((409, {"error": "firmware_key_revoked"}), devui.BUNDLE_REFUSED, "revogada"),
            ((413, {"error": "too_large", "max": 6291456}), devui.BUNDLE_REFUSED, "6291456"),
            ((503, {"error": "firmware_keys_off"}), devui.UNAVAILABLE, "firmware_keys_off"),
            ((429, {"error": "too_many"}), devui.DAILY_LIMIT, "429"),
            ((201, {"ok": True}), devui.UNEXPECTED, "sem o campo release"),
        ]
        for reply, code, says in casos:
            self.srv.reply = reply
            rc, _, err = self.fw("publish", path, "--chip", "esp32s3")
            self.assertEqual(rc, code, (reply, err))
            self.assertIn(says, err, reply)
        self.srv.reply = None
        rc, _, err = self.fw("publish", path, "--chip", "esp32s3", key=OTHER_KEY)
        self.assertEqual(rc, devui.KEY_REFUSED, err)
        self.assertEqual(self.srv.releases, [])
        rc, _, err = self.run_cli("firmware", "releases", "--project-key", "pk_outro")
        self.assertEqual(rc, devui.UNEXPECTED, err)
        self.assertIn("sem o firmware pela CLI", err)

    def test_no_key_sends_nothing_and_the_oidc_takes_its_place(self):
        rc, _, err = self.fw("releases", key=None)
        self.assertEqual(rc, devui.NO_KEY, err)
        self.assertEqual(self.srv.requests, [])
        rc, out, err = self.fw("publish", self.write(app_image()), "--chip", "esp32", key=None,
                               env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual([(r["method"], r["path"]) for r in self.srv.requests],
                         [("POST", f"/v1/products/{PKEY}/oidc"), ("POST", f"/v1/products/{PKEY}/firmware/releases")])
        self.assertEqual(self.srv.requests[1]["headers"]["Authorization"], f"Bearer {CRED}")
        self.assertNotIn(JWT, out + err)
        self.assertNotIn(CRED, out + err)
        # the standard output is the cloud's JSON alone, the notice of the exchange on the error output
        self.assertEqual(json.loads(out)["release"]["release"], 1)
        self.assertIn("token OIDC trocado", err)

    def test_the_status_pages_spend_one_oidc_token(self):
        self.srv.units, self.srv.page = [f"p{i:03d}" for i in range(5)], 2
        self.fw("rollout", "--release", "1", "--product")
        self.srv.requests = []
        rc, out, err = self.fw("status", "r" * 26, key=None, env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual([r["path"].rsplit("/", 1)[-1] for r in self.srv.requests], ["oidc"] + ["r" * 26] * 3)
        self.assertTrue(all(r["headers"]["Authorization"] == f"Bearer {CRED}" for r in self.srv.requests[1:]))
        self.assertEqual(len(json.loads(out)["units"]), 5)

    def test_a_bad_bin_spends_no_oidc_token(self):
        rc, _, err = self.fw("publish", self.write(b"\x00" * 64), "--chip", "esp32", key=None,
                             env_extra={devui.OIDC_TOKEN_ENV: JWT})
        self.assertEqual(rc, devui.USAGE, err)
        self.assertEqual(self.srv.requests, [])

    def test_the_key_on_the_command_line_is_refused(self):
        rc, out, err = self.run_cli("firmware", "releases", "--project-key", PKEY, "--key-file", KEY)
        self.assertEqual(rc, devui.USAGE)
        self.assertNotIn(KEY, out + err)
        self.assertEqual(self.srv.requests, [])

    def test_the_list_never_swallows_nor_shows_the_key(self):
        # the list and the key both on the standard input: refused before reading it, the key never in the output
        for flag in ("--key-file", "--oidc-token-file"):
            rc, out, err = self.fw("rollout", "--release", "1", "--devices", "-", flag, "-", key=None,
                                   stdin=f"{KEY}\nplaca1\n")
            self.assertEqual(rc, devui.USAGE, err)
            self.assertIn("entrada padrão", err)
            self.assertNotIn(KEY, out + err)
        # a list that took the key (or a token) by mistake: the line is not echoed
        for secret in (KEY, JWT):
            lista = self.write(f"placa1\n{secret}\n", "lista.txt")
            rc, out, err = self.fw("rollout", "--release", "1", "--devices", lista)
            self.assertEqual(rc, devui.USAGE, err)
            self.assertIn("linha 2", err)
            self.assertNotIn(secret, out + err)
            self.assertNotIn(secret[:20], out + err)
        self.assertEqual(self.srv.requests, [])

    def test_routes_chips_and_ceilings_match_the_server(self):
        fw, rel, rol, env = (cs_file(p) for p in (FIRMWARE_V1_CS, "src/ThingFace.Desenvolvedor/Firmware/Releases.cs",
                                                  "src/ThingFace.Desenvolvedor/Firmware/Rollouts.cs",
                                                  "src/ThingFace.Formats/FirmwareEnvelope.cs"))
        v1 = cs_file(V1_CS)
        if None in (fw, rel, rol, env, v1):
            self.skipTest("thingface-server-cs com o firmware pela CLI não encontrado (THINGFACE_SERVER_CS_DIR ou "
                          "pasta irmã)")
        # the routes on the api. host, the key as in the publication, and the methods
        self.assertIn('s[1] != "v1" || s[2] != "products" || s[3].Length == 0 || s[4] != "firmware"', fw)
        self.assertIn('["releases"] or ["rollouts"] => (s[3], rest)', fw)
        self.assertIn('["rollouts", { Length: > 0 }, "pause" or "resume" or "complete" or "advance"] => (s[3], rest)', fw)
        self.assertIn('case ["rollouts", var id, "advance"]:', fw)
        self.assertIn('["releases"] or ["rollouts"] => "GET,HEAD,POST"', fw)
        self.assertIn('var text = Publish.Bearer(h.Request) ?? throw Unauthorized();', fw)
        self.assertIn("Firmware.FirmwareV1.Match(WebCore.RawPath(h.Request))", v1)
        self.assertIn('throw DevCore.AdminOnly();', fw)
        # the upload's query and the rollout's body
        for name in ("chip", "version", "security_version", "key_id", "commit", "notes", "variant_of"):
            self.assertIn(f'case "{name}":', rel)
        # the refusals of the variants (20/11) that the CLI puts in words
        for name in ("overlapping_revisions", "variant_mismatch", "release_in_rollout", "variant_no_rollback",
                     "too_many_variants"):
            self.assertIn(f'"{name}"', rel)
        self.assertIn('"revision_mismatch"', rol)
        storage = cs_file("src/ThingFace.Desenvolvedor/Firmware/FirmwareStorage.cs")
        if storage is not None:
            self.assertIn('new ApiException(409, "firmware_storage_full", new SerdeMap { ["max"] = MaxBytes, ["used"] = before, '
                          '["needed"] = added })', storage)
        # the release notes (D-OTA34): the ceilings, the refusal and what passes
        notes = cs_file("src/ThingFace.Comum/Firmware/FirmwareReleaseNotes.cs")
        self.assertIsNotNone(notes)
        self.assertIn(f"public const int MaxChars = {devui.FIRMWARE_NOTES_MAX};", notes)
        self.assertIn(f"public const int MaxBytes = {devui.FIRMWARE_NOTES_MAX_BYTES};", notes)
        self.assertIn("if (c is not ('\\n' or '\\t') && (c <= 0x1F || c is >= 0x7F and <= 0x9F))", notes)
        self.assertIn('.Replace("\\r\\n", "\\n", StringComparison.Ordinal).Replace(\'\\r\', \'\\n\').TrimStart(\'\\uFEFF\').Trim();', notes)
        self.assertIn('throw new ApiException(400, "invalid_notes", new SerdeMap', rel)
        self.assertIn(f"public const int MaxImage = 0x{devui.FIRMWARE_MAX:X};", rel)
        self.assertIn('commit: até 64 de [0-9A-Za-z._/-]', rel)
        self.assertIn(f"public const int ListMax = {devui.ROLLOUT_LIST_MAX};", rol)
        self.assertIn('new Field("release", new Shape.Unsigned(32)), new Field("target", new Shape.Str()), '
                      'new Field("devices", new Shape.StrList(), Default: true)', rol)
        for target in ('case "device" when devices.Count == 1:', 'case "list" when devices.Count is >= 1 and <= ListMax:',
                       'case "product" when devices.Count == 0:'):
            self.assertIn(target, rol)
        # the phases (T42.1, D-OTA28): the fields, the default (phases for a list and the product) and the ranges
        self.assertIn('new Field("phased", new Shape.OptBool(), Default: true), new Field("failure_pct", '
                      'new Shape.OptUnsigned(32), Default: true)', rol)
        self.assertIn('new Field("failure_min", new Shape.OptUnsigned(32), Default: true), new Field("phase_minutes", '
                      'new Shape.OptUnsigned(32), Default: true)', rol)
        self.assertIn('var phased = body.OptBool("phased") ?? target != "device";', rol)
        self.assertIn(f'if (pct is > {devui.FAILURE_PCT_MAX} || min is 0 || ', rol)
        rules = cs_file("src/ThingFace.Comum/Firmware/FirmwareRolloutRules.cs")
        self.assertIsNotNone(rules)
        self.assertIn(f"public const long FailureMinMax = {devui.FAILURE_MIN_MAX};", rules)
        self.assertEqual(devui.PHASE_MINUTES_MAX, 7 * 24 * 60)
        self.assertIn("public const long MinutesMax = 7 * 24 * 60;", rules)
        self.assertIn('public const string StopReason = "failure_rate";', rules)
        # the chips of the envelope's table, by the HELLO's name
        table = env[env.index("class FirmwareChips"):]
        table = table[:table.index("];")]
        self.assertEqual(sorted(re.findall(r'\(\w+, "(\w+)"\)', table)), sorted(devui.FIRMWARE_CHIPS))


class AppApi(TablesApi):
    """The fake routes of a Produto de Aplicação (thingface-server-cs AppProductsV1), only to the key: the devices and
    the versions, the publication (the manifest kept for the test to read), the release and the withdrawal."""

    def handle_any(self, method):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        srv = self.server
        srv.requests.append({"method": method, "path": self.path, "headers": dict(self.headers.items()), "body": body})
        base = f"/v1/app-products/{APP_PRODUCT}/versions"
        if not self.path.startswith(base) or self.headers.get("Authorization") != f"Bearer {KEY}":
            return self.answer(401, {"error": "unauthorized"})
        if srv.reply is not None and method == "POST":
            return self.answer(*srv.reply)
        if method == "GET":
            return self.answer(200, {"name": "Casa", "versions": [], "devices": [
                {"alias": "placa", "product": "pk_placa", "required": True},
                {"alias": "servidor", "product": "pk_serv", "required": False}]})
        if self.path == base:
            return self.answer(201, {"number": 7, "hash": hashlib.sha256(body).hexdigest(), "state": "draft"})
        if self.path == f"{base}/7/release":
            return self.answer(200, {"number": 7, "state": "released", "percent": json.loads(body)["percent"]})
        return self.answer(200, {"number": 7, "state": "withdrawn"}) if self.path == f"{base}/7/withdraw" \
            else self.answer(404, {"error": "not_found"})


class AppTest(CliBase):
    """The Produto de Aplicação by the CLI: the manifest made from the cloud's devices, nothing reaching the clients
    without the release, and the JSON alone on the standard output."""

    def setUp(self):
        super().setUp()
        self.srv.shutdown()
        self.srv.server_close()
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), AppApi)
        self.srv.requests, self.srv.reply = [], None
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.api = f"http://127.0.0.1:{self.srv.server_address[1]}"

    def app(self, *args, **kw):
        return self.run_cli("app", *args, "--app-product", APP_PRODUCT, **kw)

    def sent(self):
        return [f"{r['method']} {r['path'].split('/versions')[1]}" for r in self.srv.requests]

    def manifest(self):
        b = next(r for r in self.srv.requests if r["method"] == "POST")["headers"]["Devui-Manifest"]
        return json.loads(base64.urlsafe_b64decode(b + "=" * (-len(b) % 4)))

    def test_publish_makes_the_manifest_and_does_not_release(self):
        rc, out, err = self.app("publish", WEB, "--requires", "placa=1.2.0")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.sent(), ["GET ", "POST "])
        self.assertEqual(self.manifest()["devices"], {"placa": "pk_placa", "servidor": "pk_serv"})
        self.assertEqual(self.manifest()["requires"], {"placa": "1.2.0"})
        self.assertEqual(json.loads(out)["number"], 7)
        self.assertIn("não chega a ninguém", err)
        self.assertNotIn(KEY, out + err)

    def test_publish_with_release_and_only_some_devices(self):
        rc, out, err = self.app("publish", WEB, "--use", "placa", "--release")
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(self.sent(), ["GET ", "POST ", "POST /7/release"])
        self.assertEqual(self.manifest()["devices"], {"placa": "pk_placa"})
        self.assertNotIn("requires", self.manifest())
        self.assertEqual(json.loads(out)["percent"], 100)

    def test_release_in_a_part_and_withdraw(self):
        self.assertEqual(self.app("release", "7", "--percent", "10")[0], devui.OK)
        self.assertEqual(json.loads(self.srv.requests[-1]["body"]), {"percent": 10})
        self.assertEqual(self.app("withdraw", "7")[0], devui.OK)
        self.assertEqual(self.app("withdraw", "9")[0], devui.BUNDLE_REFUSED)
        self.assertEqual(self.app("release", "7", "--percent", "0")[0], devui.USAGE)

    def test_what_is_wrong_here_never_leaves(self):
        for args in (["--requires", "placa"], ["--requires", "placa=nova"], ["--requires", "outro=1.0.0"], ["--use", "outro"]):
            self.srv.requests.clear()
            rc, _, err = self.app("publish", WEB, *args)
            self.assertEqual(rc, devui.USAGE, err)
            self.assertNotIn("POST ", self.sent())

    def test_the_refusals_say_why(self):
        for reply, code, text in (((409, {"error": "phase_backwards", "percent": 50}), devui.BUNDLE_REFUSED, "só aumenta"),
                                  ((409, {"error": "version_withdrawn"}), devui.BUNDLE_REFUSED, "já foi retirada"),
                                  ((429, {"error": "daily_limit", "max": 20}), devui.DAILY_LIMIT, "do dia"),
                                  ((503, {"error": "unavailable"}), devui.UNAVAILABLE, "indisponível")):
            self.srv.reply = reply
            rc, _, err = self.app("release", "7")
            self.assertEqual(rc, code, err)
            self.assertIn(text, err)
        self.srv.reply = None
        self.assertEqual(self.app("versions", key=OTHER_KEY)[0], devui.KEY_REFUSED)

    def test_without_a_key_it_says_where_the_application_creates_one(self):
        rc, _, err = self.app("versions", key=None)
        self.assertEqual(rc, devui.NO_KEY, err)
        self.assertIn("na aba Chaves do Produto de Aplicação", err)
        self.assertNotIn("o produto > Chaves", err)
        self.assertEqual(self.srv.requests, [])


class MinFirmwareTest(CliBase):
    """--min-firmware (P2 of the Produto de Aplicação): in the manifest, even unsigned; a cloud that does not know it is
    said, and one without it stays as before."""

    def reply(self, **more):
        h = hashlib.sha256(self.container()).hexdigest()
        self.srv.reply = (201, {}, {"hash": h, "files": 1, "signed": False, "acoes": [], **more})

    def test_the_requirement_goes_in_the_manifest(self):
        self.reply(min_firmware="1.4.0", older=["a" * 64])
        rc, out, err = self.publish("--min-firmware", "1.4.0")
        self.assertEqual(rc, devui.OK, err)
        b = self.srv.requests[-1]["headers"]["Devui-Manifest"]
        self.assertEqual(json.loads(base64.urlsafe_b64decode(b + "=" * (-len(b) % 4)))["min_firmware"], "1.4.0")
        self.assertIn("1.4.0 ou mais novo", out)

    def test_a_cloud_that_drops_it_is_an_error_and_a_bad_one_never_leaves(self):
        self.reply()
        rc, _, err = self.publish("--min-firmware", "1.4.0")
        self.assertEqual(rc, devui.UNEXPECTED)
        self.assertIn("para todas as placas", err)
        self.srv.requests.clear()
        self.assertEqual(self.publish("--min-firmware", ">=1.4")[0], devui.USAGE)
        self.assertEqual(self.srv.requests, [])


class SignTest(CliBase):
    """F3 T4.2: the Ed25519 of the CLI and the signed publication."""

    def keyfile(self):
        path = os.path.join(self.tmp, "fabrica.pem")
        rc, out, err = self.run_cli("keygen", path, api=False)
        self.assertEqual(rc, 0, err)
        return path, out

    def test_ed25519_gives_the_rfc8032_vectors(self):
        for sk, pk, msg, sig in RFC8032:
            seed, msg = bytes.fromhex(sk), bytes.fromhex(msg)
            self.assertEqual(devui_sign.public_key(seed).hex(), pk)
            self.assertEqual(devui_sign.sign(seed, msg).hex(), sig)
            self.assertTrue(devui_sign.verify(bytes.fromhex(pk), msg, bytes.fromhex(sig)))
            # the control of the verification: one bit of the message or of the signature, and it fails
            self.assertFalse(devui_sign.verify(bytes.fromhex(pk), msg + b"x", bytes.fromhex(sig)))
            bad = bytearray.fromhex(sig)
            bad[5] ^= 1
            self.assertFalse(devui_sign.verify(bytes.fromhex(pk), msg, bytes(bad)))

    def test_keygen_writes_a_pkcs8_key_once_and_prints_only_the_public(self):
        path, out = self.keyfile()
        with open(path, encoding="ascii") as f:
            text = f.read()
        seed = devui_sign.read_private(text)
        public = devui_sign.public_key(seed)
        self.assertIn(base64.b64encode(public).decode(), out)
        self.assertIn(devui_sign.fingerprint(public).hex(), out)
        self.assertNotIn(text.strip().splitlines()[1], out)  # the private key's base64 is never printed
        rc, out2, _ = self.run_cli("pubkey", path, api=False)
        self.assertEqual((rc, out2), (0, out[out.index("impressão"):]))
        # never over a key that is there
        rc, _, err = self.run_cli("keygen", path, api=False)
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("já existe", err)
        with open(path, encoding="ascii") as f:
            self.assertEqual(f.read(), text)
        if os.name == "posix":
            self.assertEqual(os.stat(path).st_mode & 0o777, 0o600)
        if os.name == "nt":  # 0o600 is no ACL: no entry inherited from the folder, and one only, the user's
            r = subprocess.run(["icacls", path], capture_output=True, text=True)
            entries = [ln for ln in r.stdout.splitlines()[:-1] if ln.strip()]
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertNotIn("(I)", r.stdout)
            self.assertEqual(len(entries), 1, r.stdout)

    def test_publish_signed_sends_a_manifest_and_a_signature_that_verify(self):
        path, _ = self.keyfile()
        rc, out, err = self.publish("--sign-key", path, "--version", "1.2.3")
        self.assertEqual(rc, devui.OK, err)
        h = self.srv.requests[0]["headers"]
        container = self.srv.requests[0]["body"]
        man = unb64url(h["Devui-Manifest"])
        sig = unb64url(h["Devui-Signature"])
        m = json.loads(man)
        self.assertEqual(man, json.dumps(m, sort_keys=True, separators=(",", ":")).encode())  # canonical
        self.assertEqual((m["container_sha256"], m["product"], m["version"], m["format"]),
                         (hashlib.sha256(container).hexdigest(), PKEY, "1.2.3", "DVU1"))
        with open(path, encoding="ascii") as f:
            seed = devui_sign.read_private(f.read())
        public = devui_sign.public_key(seed)
        self.assertEqual(len(sig), devui_sign.SIG_LEN)
        self.assertEqual(sig[:8], devui_sign.fingerprint(public))
        msg = b"devui.1/bundle\0" + hashlib.sha256(container).digest() + hashlib.sha256(man).digest()
        self.assertTrue(devui_sign.verify(public, msg, sig[8:]))
        self.assertIn(f"assinada pela chave {sig[:8].hex()}", out)
        with open(path, encoding="ascii") as f:
            self.assertNotIn(f.read().strip().splitlines()[1], out + err)
        # by the environment's variable, the same
        rc, _, err = self.publish(env_extra={devui.SIGN_KEY_ENV: path})
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("Devui-Signature", self.srv.requests[1]["headers"])
        # unsigned with neither: no signature's header goes
        rc, _, err = self.publish()
        self.assertEqual(rc, devui.OK, err)
        self.assertNotIn("Devui-Signature", self.srv.requests[2]["headers"])

    def test_a_signed_bundle_goes_up_to_4_mib_and_an_unsigned_one_stops_at_512_kib(self):
        # F3 T4.5: the plan's ceiling is the cloud's; the CLI only holds the biggest, 4 MiB, signed
        path, _ = self.keyfile()
        web = os.path.join(self.tmp, "web")
        os.makedirs(web)
        with open(os.path.join(web, "index.html"), "w") as f:
            f.write("<!doctype html><img src=\"fundo.png\">")
        with open(os.path.join(web, "fundo.png"), "wb") as f:
            f.write(os.urandom(2 * 1024 * 1024 - 8192))  # noise: gzip does not shrink it
        # control: unsigned, the 2 MiB folder is not sent, and the message points at the signature
        rc, _, err = self.run_cli("publish", web, "--project-key", PKEY)
        self.assertEqual(rc, devui.USAGE, err)
        self.assertIn("assinado", err)
        self.assertEqual(self.srv.requests, [])
        # signed, it goes, whole
        rc, out, err = self.run_cli("publish", web, "--project-key", PKEY, "--sign-key", path)
        self.assertEqual(rc, devui.OK, err)
        body = self.srv.requests[0]["body"]
        self.assertGreater(len(body), devui_pack.MAX_CONTAINER)
        self.assertLessEqual(len(body), 2 * 1024 * 1024)
        self.assertIn("Devui-Signature", self.srv.requests[0]["headers"])
        # a container file: the same, and above 4 MiB not even signed
        big = os.path.join(self.tmp, "big.dvu")
        with open(big, "wb") as f:
            f.write(body)
        rc, _, err = self.run_cli("publish", big, "--project-key", PKEY)
        self.assertEqual(rc, devui.USAGE, err)
        rc, _, err = self.run_cli("publish", big, "--project-key", PKEY, "--sign-key", path)
        self.assertEqual(rc, devui.OK, err)
        with open(big, "wb") as f:
            f.write(b"DVU1" + b"\0" * devui_pack.MAX_SIGNED_CONTAINER)  # one byte past 4 MiB
        rc, _, err = self.run_cli("publish", big, "--project-key", PKEY, "--sign-key", path)
        self.assertEqual(rc, devui.USAGE, err)
        self.assertEqual(len(self.srv.requests), 2)

    def test_the_413_says_the_ceilings_of_the_plan(self):
        self.srv.reply = (413, {}, {"error": "too_large", "max": 524288, "unsigned_max": 524288,
                                    "signed_max": 2097152})
        rc, _, err = self.publish()
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("acima de 524288 B", err)
        self.assertIn("2097152 B assinado", err)
        self.assertIn("--sign-key", err)
        # signed, at the plan's own ceiling: no advice to sign
        path, _ = self.keyfile()
        self.srv.reply = (413, {}, {"error": "too_large", "max": 2097152, "unsigned_max": 524288,
                                    "signed_max": 2097152})
        rc, _, err = self.publish("--sign-key", path)
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("acima de 2097152 B", err)
        self.assertNotIn("--sign-key", err)

    def test_a_cloud_that_did_not_check_the_signature_is_said(self):
        path, _ = self.keyfile()
        self.srv.checks_signature = False
        rc, _, err = self.publish("--sign-key", path)
        self.assertEqual(rc, devui.UNEXPECTED)
        self.assertIn("sem conferir a assinatura", err)

    def test_the_clouds_refusal_of_the_signature_is_exit_5_with_the_reason(self):
        path, _ = self.keyfile()
        self.srv.reply = (422, {}, {"error": "invalid_signature", "why": "assinatura: a chave ab foi revogada"})
        rc, _, err = self.publish("--sign-key", path)
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("assinatura recusada pela nuvem (422): assinatura: a chave ab foi revogada", err)

    def test_the_security_version_goes_in_the_signed_manifest(self):
        # F3 T4.4 (devui.1 spec, thingface-hub §13a, §13c.5): --security-version N in the signed manifest, as an integer
        path, _ = self.keyfile()
        rc, _, err = self.publish("--sign-key", path, "--security-version", "7")
        self.assertEqual(rc, devui.OK, err)
        man = unb64url(self.srv.requests[0]["headers"]["Devui-Manifest"])
        m = json.loads(man)
        self.assertEqual(m["security_version"], 7)
        self.assertEqual(man, json.dumps(m, sort_keys=True, separators=(",", ":")).encode())  # canonical
        # without it, the manifest of before, byte for byte (no field)
        rc, _, err = self.publish("--sign-key", path)
        self.assertEqual(rc, devui.OK, err)
        self.assertNotIn(b"security_version", unb64url(self.srv.requests[1]["headers"]["Devui-Manifest"]))
        # with no signature, nothing carries it: refused before anything goes
        n = len(self.srv.requests)
        rc, _, err = self.publish("--security-version", "7")
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("--sign-key", err)
        # not an integer of 32 bits
        for bad in ["-1", "4294967296", "1.5", "x", "+3"]:
            rc, _, _ = self.publish("--sign-key", path, "--security-version", bad)
            self.assertEqual(rc, devui.USAGE, bad)
        self.assertEqual(len(self.srv.requests), n)
        rc, _, err = self.publish("--sign-key", path, "--security-version", "4294967295")
        self.assertEqual(rc, devui.OK, err)

    def test_the_clouds_lock_and_rollback_are_exit_5_with_the_reason(self):
        # F3 T4.3, T4.4 (spec §13c.5): the 409 of a locked product and of an old security version
        path, _ = self.keyfile()
        self.srv.reply = (409, {}, {"error": "product_locked"})
        rc, _, err = self.publish()
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("o produto está travado (409)", err)
        self.srv.reply = (409, {}, {"error": "security_version_rollback", "min": 4, "security_version": 2})
        rc, _, err = self.publish("--sign-key", path, "--security-version", "2")
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("versão de segurança abaixo da do produto (4) (409)", err)

    def test_a_key_that_is_not_ed25519_sends_nothing(self):
        bad = os.path.join(self.tmp, "ruim.pem")
        with open(bad, "w", encoding="ascii") as f:
            # a PEM with three zero bytes in it, built here: no fixed PEM in the source for the secret scan to take
            label, body = "PRIVATE KEY", base64.b64encode(bytes(3)).decode()
            f.write(f"-----BEGIN {label}-----\n{body}\n-----END {label}-----\n")
        rc, _, err = self.publish("--sign-key", bad)
        self.assertEqual(rc, devui.NO_KEY)
        self.assertEqual(self.srv.requests, [])
        rc, _, _ = self.publish("--sign-key", os.path.join(self.tmp, "nenhum.pem"))
        self.assertEqual(rc, devui.NO_KEY)
        self.assertEqual(self.srv.requests, [])

    def test_openssl_reads_the_key_and_checks_the_signature(self):
        openssl = shutil.which("openssl")
        if openssl is None:
            self.skipTest("sem openssl no PATH")
        path, out = self.keyfile()
        pub = os.path.join(self.tmp, "pub.pem")
        r = subprocess.run([openssl, "pkey", "-in", path, "-pubout", "-out", pub], capture_output=True, text=True)
        if r.returncode != 0:
            self.skipTest(f"este openssl não lê Ed25519: {r.stderr.strip()[:80]}")
        with open(pub, encoding="ascii") as f:
            self.assertEqual(f.read().strip(), out[out.index("-----BEGIN PUBLIC KEY-----"):].strip())
        # the other way: a key OpenSSL made, read by the CLI, gives OpenSSL's public key
        theirs, theirs_pub = os.path.join(self.tmp, "openssl.pem"), os.path.join(self.tmp, "openssl.pub")
        for cmd in (["genpkey", "-algorithm", "ed25519", "-out", theirs],
                    ["pkey", "-in", theirs, "-pubout", "-out", theirs_pub]):
            r = subprocess.run([openssl, *cmd], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
        rc, out2, err = self.run_cli("pubkey", theirs, api=False)
        self.assertEqual(rc, 0, err)
        with open(theirs_pub, encoding="ascii") as f:
            self.assertEqual(f.read().strip(), out2[out2.index("-----BEGIN PUBLIC KEY-----"):].strip())
        rc, _, err = self.publish("--sign-key", path)
        self.assertEqual(rc, devui.OK, err)
        h, container = self.srv.requests[0]["headers"], self.srv.requests[0]["body"]
        man, sig = unb64url(h["Devui-Manifest"]), unb64url(h["Devui-Signature"])
        msg = os.path.join(self.tmp, "msg")
        sigf = os.path.join(self.tmp, "sig")
        with open(msg, "wb") as f:
            f.write(b"devui.1/bundle\0" + hashlib.sha256(container).digest() + hashlib.sha256(man).digest())
        for name, value, want in (("boa", sig[8:], 0), ("trocada", sig[8:-1] + bytes([sig[-1] ^ 1]), 1)):
            with open(sigf, "wb") as f:
                f.write(value)
            r = subprocess.run([openssl, "pkeyutl", "-verify", "-pubin", "-inkey", pub, "-rawin", "-in", msg,
                                "-sigfile", sigf], capture_output=True, text=True)
            self.assertEqual(r.returncode != 0, bool(want), f"{name}: {r.stdout} {r.stderr}")

    def test_the_signed_message_matches_the_server(self):
        # the C#'s (before the Rust shutdown, T13.6: thingface-server src/signing.rs and src/api/publish.rs)
        src, publish = cs_file("src/ThingFace.Formats/BundleSignature.cs"), cs_file(PUBLISH_CS)
        if src is None or publish is None:
            self.skipTest("thingface-server-cs não encontrado (THINGFACE_SERVER_CS_DIR ou pasta irmã)")
        self.assertIn('public static ReadOnlySpan<byte> Context => "devui.1/bundle\\0"u8;', src)
        self.assertEqual(devui_sign.CONTEXT, b"devui.1/bundle\0")
        self.assertIn("public const int SigLen = 8 + 64;", src)
        self.assertIn('var man = Header(r, "devui-manifest");', publish)
        self.assertIn('var sig = Header(r, "devui-signature");', publish)


# The server's files the CLI is compared with. They were in thingface-server (src/apikeys.rs, src/api/publish.rs,
# src/api/oidc.rs, src/oidc.rs, src/signing.rs, thingface.example.toml) until the Rust shutdown (T13.6); now in the
# C# (thingface-server-cs) and, the services' model config, in the hub.
V1_CS = "src/ThingFace.Desenvolvedor/Publicacao/V1.cs"
PUBLISH_CS = "src/ThingFace.Desenvolvedor/Publicacao/Publish.cs"
FIRMWARE_V1_CS = "src/ThingFace.Desenvolvedor/Firmware/FirmwareV1.cs"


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


def cs_file(rel):
    """A file of thingface-server-cs: THINGFACE_SERVER_CS_DIR, or a thingface-server-cs beside a parent of the SDK."""
    return sibling_file("thingface-server-cs", "THINGFACE_SERVER_CS_DIR", rel)


def hub_file(rel):
    """A file of thingface-hub: THINGFACE_HUB_DIR, or a thingface-hub beside a parent of the SDK."""
    return sibling_file("thingface-hub", "THINGFACE_HUB_DIR", rel)


if __name__ == "__main__":
    unittest.main()

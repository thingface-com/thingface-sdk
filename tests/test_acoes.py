#!/usr/bin/env python3
"""Tests of the named actions in the manifest (F3 B18 etapa 3, decisions C1 and C4): the packer (tools/devui_pack.py)
and the publishing CLI (tools/devui.py) take the list `acoes` from acoes.json beside web/ (or --acoes), put it in the
canonical manifest, and refuse every rule broken with the action and the field, nothing written or sent. The worst
case of a payload is checked against an independent substitution of the worst values; the manifest without actions is
the one of before, byte for byte."""

import base64
import copy
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import unittest.mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, HERE)
import devui  # noqa: E402
import devui_pack  # noqa: E402
import devui_sign  # noqa: E402
from test_devui_cli import KEY, PKEY, CliBase, unb64url  # noqa: E402

PORTAO = [
    {"nome": "acionar", "descricao": "Aciona o portão", "papel_minimo": "operador",
     "payload": {"acao": "pulso", "nonce": "{{nonce}}"}},
    {"nome": "abrir-por", "descricao": "Abre por um tempo", "papel_minimo": "dono",
     "payload": {"acao": "abrir", "segundos": "{{p:segundos}}", "luz": "{{p:luz}}", "quem": "{{p:quem}}",
                 "nonce": "{{nonce}}", "lista": [1, None, True, "{{p:segundos}}"]},
     "params": {"segundos": {"tipo": "inteiro", "min": 1, "max": 120}, "luz": {"tipo": "booleano"},
                "quem": {"tipo": "texto", "max_len": 20}}},
]


def worst_values(params):
    """The value of each parameter that takes the most bytes, chosen here apart from the packer's arithmetic."""
    out = {}
    for name, p in params.items():
        if p["tipo"] == "texto":
            out[name] = "\x01" * p.get("max_len", 64)  # a control character: \u0001, 6 bytes
        elif p["tipo"] == "inteiro":
            lo, hi = p.get("min", -2**63), p.get("max", 2**63 - 1)
            out[name] = lo if len(str(lo)) >= len(str(hi)) else hi
        else:
            out[name] = False
    return out


def substitute(v, values):
    if isinstance(v, str):
        if v == "{{nonce}}":
            return "0123456789abcdef"
        if v.startswith("{{p:"):
            return values[v[4:-2]]
        return v
    if isinstance(v, list):
        return [substitute(x, values) for x in v]
    if isinstance(v, dict):
        return {k: substitute(x, values) for k, x in v.items()}
    return v


def final_size(acao):
    """The bytes of the final payload with the worst values, as the cloud writes it (compact JSON, UTF-8)."""
    v = substitute(acao["payload"], worst_values(acao.get("params", {})))
    return len(json.dumps(v, ensure_ascii=False, separators=(",", ":")).encode("utf-8"))


class Packer(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="devui-acoes-")
        self.web = os.path.join(self.tmp, "web")
        os.makedirs(self.web)
        with open(os.path.join(self.web, "index.html"), "wb") as f:
            f.write(b"<!doctype html><p>portao</p>")
        self.acoes_path = os.path.join(self.tmp, "acoes.json")
        self.out = os.path.join(self.tmp, "out")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def put(self, acoes, raw=None):
        with open(self.acoes_path, "wb") as f:
            f.write(raw if raw is not None else json.dumps(acoes, ensure_ascii=False, indent=2).encode("utf-8"))

    def refused(self, acoes, where, why="", raw=None):
        """acoes refused by the CLI of the packer with exit code 2, naming `where`, and nothing written."""
        self.put(acoes, raw)
        shutil.rmtree(self.out, ignore_errors=True)
        with unittest.mock.patch("sys.stderr", new_callable=lambda: _Capture()) as err:
            rc = devui_pack.main([self.web, self.out])
        self.assertEqual(rc, 2, f"{where}: aceito")
        self.assertIn(where, err.text, err.text)
        self.assertIn(why, err.text, err.text)
        self.assertFalse(os.path.exists(self.out), "gravou com ações recusadas")

    def manifest_of(self, *extra):
        self.assertEqual(devui_pack.main([self.web, self.out, *extra]), 0)
        with open(os.path.join(self.out, "bundle.manifest.json"), "rb") as f:
            return f.read()

    # --- what passes ------------------------------------------------------------------------------------------

    def test_the_actions_beside_web_go_in_the_canonical_manifest(self):
        before = self.manifest_of()
        self.put(PORTAO)
        man = self.manifest_of()
        m = json.loads(man)
        self.assertEqual(m["acoes"], PORTAO)
        self.assertEqual(man, json.dumps(m, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode())
        self.assertTrue(man.isascii())
        # the rest of the manifest is the one of before; the field is the only change
        del m["acoes"]
        self.assertEqual(json.dumps(m, sort_keys=True, separators=(",", ":")).encode(), before)
        # the firmware's check of the container's hash still finds it once (devui_manifest_names)
        self.assertEqual(man.count(b'"container_sha256":"'), 1)

    def test_without_acoes_the_manifest_of_before_byte_for_byte(self):
        c, files = devui_pack.pack(self.web)
        plain = devui_pack.manifest(c, "p", "1", len(files))
        self.assertEqual(devui_pack.manifest(c, "p", "1", len(files), None, None), plain)
        self.assertEqual(devui_pack.manifest(c, "p", "1", len(files), None, []), plain)
        self.assertNotIn(b"acoes", plain)
        self.put([])
        self.assertNotIn(b"acoes", self.manifest_of())

    def test_explicit_acoes_and_the_arduino_header(self):
        other = os.path.join(self.tmp, "outro.json")
        with open(other, "w", encoding="utf-8") as f:
            json.dump(PORTAO[:1], f)
        self.put(PORTAO)  # --acoes wins over the file beside web/
        self.assertEqual(json.loads(self.manifest_of("--acoes", other))["acoes"], PORTAO[:1])
        h = os.path.join(self.tmp, "devui_bundle.h")
        self.assertEqual(devui_pack.main([self.web, "--arduino", h]), 0)
        with open(h, encoding="ascii") as f:
            container, man = devui_pack.read_arduino_header(f.read())
        self.assertEqual(json.loads(man)["acoes"], PORTAO)
        self.assertEqual(json.loads(man)["container_sha256"], hashlib.sha256(container).hexdigest())
        # an --acoes that does not exist: refused, not ignored
        self.assertEqual(devui_pack.main([self.web, self.out, "--acoes", other + ".nao"]), 2)

    def test_worst_case_is_the_real_substitution(self):
        devui_pack.check_acoes(PORTAO)
        for a in PORTAO + [
            {"nome": "x", "descricao": "d", "papel_minimo": "leitor", "payload": "{{p:t}}",
             "params": {"t": {"tipo": "texto"}}},
            {"nome": "y", "descricao": "d", "papel_minimo": "leitor", "payload": {"n": "{{p:n}}", "é": ["ç", 2**64 - 1]},
             "params": {"n": {"tipo": "inteiro"}}},
            {"nome": "z", "descricao": "d", "papel_minimo": "leitor", "payload": [], "params": {}},
        ]:
            self.assertEqual(devui_pack.payload_worst(a["payload"], a.get("params", {}), set(), "t"), final_size(a),
                             a["nome"])

    def test_the_4_kb_limit_exactly(self):
        # {"x":"<n a's>"} is 8 + n bytes: 4096 passes, 4097 does not
        ok = [{"nome": "a", "descricao": "d", "papel_minimo": "dono", "payload": {"x": "a" * 4088}}]
        self.assertEqual(final_size(ok[0]), 4096)
        devui_pack.check_acoes(ok)
        big = copy.deepcopy(ok)
        big[0]["payload"]["x"] += "a"
        self.refused(big, 'acoes.json[0] ("a").payload', "4097 B")
        # the worst case of a parameter counts, not its example: 11 texts of 64 control characters
        params = {f"t{i}": {"tipo": "texto"} for i in range(11)}
        many = [{"nome": "b", "descricao": "d", "papel_minimo": "dono", "params": params,
                 "payload": {k: "{{p:" + k + "}}" for k in params}}]
        self.assertGreater(final_size(many[0]), 4096)
        self.refused(many, 'acoes.json[0] ("b").payload', "pior caso")
        del params["t10"], many[0]["payload"]["t10"]
        self.assertLessEqual(final_size(many[0]), 4096)
        devui_pack.check_acoes(many)

    def test_the_whole_manifest_up_to_8_kb(self):
        # C5: the manifest with the actions up to 8192 B (the cloud's ceiling), each payload still up to 4 KB
        c, files = devui_pack.pack(self.web)

        def acoes(n):
            return [{"nome": "a", "descricao": "d", "papel_minimo": "dono", "payload": {"x": "a" * 4000}},
                    {"nome": "b", "descricao": "d", "papel_minimo": "dono", "payload": {"x": "b" * n}}]
        base = len(devui_pack.manifest(c, "devui-app", "0.0.0", len(files), None, acoes(0)))
        exact = 8192 - base  # each "b" adds one byte to the manifest
        self.assertLessEqual(exact + 8, 4096)  # the payload itself stays under its own 4 KB
        man = devui_pack.manifest(c, "devui-app", "0.0.0", len(files), None, acoes(exact))
        self.assertEqual(len(man), 8192)
        with self.assertRaises(devui_pack.PackError) as e:
            devui_pack.manifest(c, "devui-app", "0.0.0", len(files), None, acoes(exact + 1))
        self.assertIn("manifesto de 8193 B", str(e.exception))
        self.assertIn("até 8192 B", str(e.exception))
        self.refused(acoes(exact + 1), "manifesto de 8193 B", "até 8192 B")
        self.put(acoes(exact))
        self.assertEqual(len(self.manifest_of()), 8192)

    def test_thirty_two_actions_and_not_more(self):
        acoes = [{"nome": f"a{i}", "descricao": "d", "papel_minimo": "leitor", "payload": {}} for i in range(32)]
        devui_pack.check_acoes(acoes)
        acoes.append({"nome": "a32", "descricao": "d", "papel_minimo": "leitor", "payload": {}})
        self.refused(acoes, "acoes.json", "33 ações (até 32)")

    # --- each rule refused, naming the action and the field --------------------------------------------------

    def test_each_rule_refused_with_the_action_and_the_field(self):
        A = 'acoes.json[1] ("abrir-por")'
        cases = [
            # (what to change in PORTAO[1], where, why)
            (lambda a: a.update(nome="Abrir"), "acoes.json[1].nome", "[a-z0-9-]{1,32}"),
            (lambda a: a.update(nome="a" * 33), "acoes.json[1].nome", "[a-z0-9-]{1,32}"),
            (lambda a: a.pop("nome"), "acoes.json[1].nome", ""),
            (lambda a: a.update(nome="acionar"), 'acoes.json[1] ("acionar").nome', "repetido"),
            (lambda a: a.update(cor="azul"), f"{A}.cor", "campo desconhecido"),
            (lambda a: a.pop("descricao"), f"{A}.descricao", "obrigatório"),
            (lambda a: a.pop("payload"), f"{A}.payload", "obrigatório"),
            (lambda a: a.pop("papel_minimo"), f"{A}.papel_minimo", "obrigatório"),
            (lambda a: a.update(descricao=""), f"{A}.descricao", "1 a 120"),
            (lambda a: a.update(descricao="x" * 121), f"{A}.descricao", "1 a 120"),
            (lambda a: a.update(descricao="linha\nnova"), f"{A}.descricao", "controle"),
            (lambda a: a.update(descricao=7), f"{A}.descricao", "1 a 120"),
            (lambda a: a.update(papel_minimo="admin"), f"{A}.papel_minimo", "dono, operador, leitor"),
            (lambda a: a.update(params=[]), f"{A}.params", "objeto"),
            (lambda a: a["params"].update({"Seg": {"tipo": "texto"}}), f"{A}.params.Seg", "[a-z0-9_-]"),
            (lambda a: a["params"].update(segundos={"tipo": "real"}), f"{A}.params.segundos.tipo", "texto, inteiro"),
            (lambda a: a["params"].update(segundos="inteiro"), f"{A}.params.segundos", "objeto"),
            (lambda a: a["params"]["quem"].update(min=1), f"{A}.params.quem.min", "o tipo texto não tem"),
            (lambda a: a["params"]["luz"].update(max_len=3), f"{A}.params.luz.max_len", "o tipo booleano não tem"),
            (lambda a: a["params"]["quem"].update(max_len=65), f"{A}.params.quem.max_len", "1 a 64"),
            (lambda a: a["params"]["quem"].update(max_len=0), f"{A}.params.quem.max_len", "1 a 64"),
            (lambda a: a["params"]["segundos"].update(min=121), f"{A}.params.segundos.min", "min acima de max"),
            (lambda a: a["params"]["segundos"].update(min=1.5), f"{A}.params.segundos.min", "inteiro"),
            (lambda a: a["params"]["segundos"].update(max=True), f"{A}.params.segundos.max", "inteiro"),
            (lambda a: a["params"]["segundos"].update(max=2**63), f"{A}.params.segundos.max", "inteiro"),
            (lambda a: a["params"].update(sobra={"tipo": "booleano"}), f"{A}.params.sobra", "não usa"),
            (lambda a: a["payload"].update(acao="abrir {{nonce}}"), f"{A}.payload.acao", "concatenação"),
            (lambda a: a["payload"].update(acao="{{p:segundos}}s"), f"{A}.payload.acao", "concatenação"),
            (lambda a: a["payload"].update(acao="{{agora}}"), f"{A}.payload.acao", "marcador desconhecido"),
            (lambda a: a["payload"].update(acao="{{p:tempo}}"), f"{A}.payload.acao", "não está em params"),
            (lambda a: a["payload"].update({"{{nonce}}": 1}), f"{A}.payload.{{{{nonce}}}}", "nunca no nome"),
            (lambda a: a["payload"]["lista"].append("x{{p:luz}}"), f"{A}.payload.lista[4]", "concatenação"),
            (lambda a: a["payload"].update(v=1.5), f"{A}.payload.v", "casa decimal"),
            (lambda a: a["payload"].update(v=2**64), f"{A}.payload.v", "inteiro fora"),
            (lambda a: a["payload"].update(v=-2**63 - 1), f"{A}.payload.v", "inteiro fora"),
        ]
        for change, where, why in cases:
            acoes = copy.deepcopy(PORTAO)
            change(acoes[1])
            with self.subTest(where=where, why=why):
                self.refused(acoes, where, why)

    def test_not_a_list_nor_objects(self):
        self.refused({"acoes": PORTAO}, "acoes.json", "lista")
        self.refused(["acionar"], "acoes.json[0]", "objeto")

    def test_json_that_does_not_parse_says_the_line(self):
        self.refused(None, "acoes.json: linha 3, coluna", "JSON inválido", raw=b'[\n  {"nome": "a",\n   "x" 1}\n]')
        self.refused(None, "acoes.json", "duas vezes",
                     raw=b'[{"nome": "a", "nome": "b", "descricao": "d", "papel_minimo": "dono", "payload": 1}]')
        self.refused(None, "acoes.json", "UTF-8", raw=b'[{"nome": "\xff"}]')
        # NaN, which Python's json reads and the cloud's does not
        self.refused(None, 'acoes.json[0] ("a").payload', "casa decimal",
                     raw=b'[{"nome": "a", "descricao": "d", "papel_minimo": "dono", "payload": NaN}]')
        # a lone surrogate, which the cloud's JSON refuses
        self.refused(None, 'acoes.json[0] ("a").payload', "surrogate",
                     raw=b'[{"nome": "a", "descricao": "d", "papel_minimo": "dono", "payload": "\\ud800"}]')

    def test_the_nesting_the_cloud_reads(self):
        """serde_json (the cloud) refuses JSON 128 lists and objects deep: the manifest goes up to 127, and the
        payload's share is 124. Counted here on the manifest's bytes, apart from the packer's arithmetic."""
        def nested(n):
            v = 1
            for i in range(n):
                v = [v] if i % 2 else {"a": v}
            return v

        def depth(raw):
            most = cur = 0
            in_str = esc = False
            for ch in raw.decode("ascii"):
                if in_str:
                    esc, in_str = (False, True) if esc else (ch == "\\", ch != '"')
                elif ch == '"':
                    in_str = True
                elif ch in "[{":
                    cur += 1
                    most = max(most, cur)
                elif ch in "]}":
                    cur -= 1
            return most

        self.put([{"nome": "a", "descricao": "d", "papel_minimo": "dono", "payload": nested(124)}])
        self.assertEqual(depth(self.manifest_of()), 127)
        self.refused([{"nome": "a", "descricao": "d", "papel_minimo": "dono", "payload": nested(125)}],
                     'acoes.json[0] ("a").payload', "124 níveis")
        # deeper than Python's own reader: refused, never a traceback
        self.refused(None, "acoes.json", "fundo demais", raw=b"[" * 200000 + b"]" * 200000)

    def test_a_payload_naming_container_sha256_would_stop_the_firmware(self):
        acoes = [{"nome": "a", "descricao": "d", "papel_minimo": "dono", "payload": {"container_sha256": "x"}}]
        self.refused(acoes, "container_sha256", "firmware recusaria")
        # as the value of a parameter, or as a text, the manifest still has it once: passes
        acoes[0]["payload"] = {"x": "\"container_sha256\":\"", "container_sha256": 1}
        devui_pack.check_acoes(acoes)
        self.put(acoes)
        self.manifest_of()


class Cmake(unittest.TestCase):
    """devui_add_bundle: acoes.json beside web/ goes in the manifest the build embeds, and is an input of the pack (a
    change, a new file and a deleted one pack again); --acoes relative to the component's folder."""

    def setUp(self):
        self.cmake = os.environ.get("CMAKE") or shutil.which("cmake")
        if not self.cmake:
            self.skipTest("sem cmake")
        self.tmp = tempfile.mkdtemp(prefix="devui-acoes-cmake-")

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def project(self, opts=""):
        proj = os.path.join(self.tmp, "proj")
        os.makedirs(os.path.join(proj, "web"), exist_ok=True)
        with open(os.path.join(proj, "web", "index.html"), "w", encoding="utf-8") as f:
            f.write("<p>ok</p>")
        with open(os.path.join(proj, "lib.c"), "w", encoding="utf-8") as f:
            f.write("int devui_acoes_test;\n")
        with open(os.path.join(proj, "CMakeLists.txt"), "w", encoding="utf-8") as f:
            f.write("cmake_minimum_required(VERSION 3.16)\nproject(acoes C)\n"
                    f'include("{ROOT.replace(os.sep, "/")}/cmake/DevuiBundle.cmake")\n'
                    f"add_library(acoes OBJECT lib.c)\ndevui_add_bundle(acoes web {opts})\n")
        return proj

    def build(self, proj, ok=True):
        b = os.path.join(self.tmp, "build")
        env = dict(os.environ, PYTHONIOENCODING="utf-8")
        if not os.path.isdir(b):
            r = subprocess.run([self.cmake, "-S", proj, "-B", b], env=env, capture_output=True, text=True,
                               encoding="utf-8", errors="replace")
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        r = subprocess.run([self.cmake, "--build", b], env=env, capture_output=True, text=True, encoding="utf-8",
                           errors="replace")
        self.assertEqual(r.returncode == 0, ok, r.stdout + r.stderr)
        if not ok:
            return r.stdout + r.stderr
        with open(os.path.join(b, "devui_bundle_acoes", "bundle.manifest.json"), "rb") as f:
            return json.loads(f.read()).get("acoes")

    def test_acoes_beside_web_is_an_input(self):
        proj = self.project()
        path = os.path.join(proj, "acoes.json")
        self.assertIsNone(self.build(proj))
        with open(path, "w", encoding="utf-8") as f:  # a new file beside web/: packs again
            json.dump(PORTAO[:1], f)
        self.assertEqual(self.build(proj), PORTAO[:1])
        with open(path, "w", encoding="utf-8") as f:  # changed
            json.dump(PORTAO, f)
        self.assertEqual(self.build(proj), PORTAO)
        bad = copy.deepcopy(PORTAO)
        bad[1]["papel_minimo"] = "chefe"
        with open(path, "w", encoding="utf-8") as f:  # a bad list stops the build, naming the action
            json.dump(bad, f)
        self.assertIn('acoes.json[1] ("abrir-por").papel_minimo', self.build(proj, ok=False))
        os.remove(path)  # deleted: the manifest of before
        self.assertIsNone(self.build(proj))

    def test_acoes_option_relative_to_the_project(self):
        proj = self.project("--acoes outras/acoes-portao.json")
        os.makedirs(os.path.join(proj, "outras"))
        with open(os.path.join(proj, "outras", "acoes-portao.json"), "w", encoding="utf-8") as f:
            json.dump(PORTAO, f)
        self.assertEqual(self.build(proj), PORTAO)


class _Capture:
    def __init__(self):
        self.text = ""

    def write(self, s):
        self.text += s

    def flush(self):
        pass


class Publish(CliBase):
    """The CLI: the actions beside web/ in the published manifest; a bad list sends nothing."""

    def setUp(self):
        super().setUp()
        self.web = os.path.join(self.tmp, "web")
        os.makedirs(self.web)
        with open(os.path.join(self.web, "index.html"), "wb") as f:
            f.write(b"<!doctype html><p>portao</p>")
        self.acoes_path = os.path.join(self.tmp, "acoes.json")

    def put(self, acoes):
        with open(self.acoes_path, "w", encoding="utf-8") as f:
            json.dump(acoes, f, ensure_ascii=False)

    def pub(self, *extra, **kw):
        return self.run_cli("publish", self.web, "--project-key", PKEY, *extra, **kw)

    def test_unsigned_with_actions_sends_the_manifest_alone(self):
        rc, out, err = self.pub()
        self.assertEqual(rc, devui.OK, err)
        self.assertNotIn("Devui-Manifest", self.srv.requests[0]["headers"])  # without actions, as before
        self.put(PORTAO)
        rc, out, err = self.pub("--version", "1.4.0")
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("2 ações com nome", out)
        h = self.srv.requests[1]["headers"]
        self.assertNotIn("Devui-Signature", h)
        man = unb64url(h["Devui-Manifest"])
        m = json.loads(man)
        self.assertEqual(m["acoes"], PORTAO)
        self.assertEqual((m["product"], m["version"], m["container_sha256"]),
                         (PKEY, "1.4.0", hashlib.sha256(self.srv.requests[1]["body"]).hexdigest()))
        # the manifest a firmware embeds from `devui pack` with the same product and version: the same bytes
        out_dir = os.path.join(self.tmp, "pk")
        rc, _, err = self.run_cli("pack", self.web, out_dir, "--product", PKEY, "--version", "1.4.0", api=False)
        self.assertEqual(rc, 0, err)
        with open(os.path.join(out_dir, "bundle.manifest.json"), "rb") as f:
            self.assertEqual(f.read(), man)

    def test_the_cloud_must_say_it_kept_the_actions(self):
        self.put(PORTAO)
        rc, out, err = self.pub()
        self.assertEqual(rc, devui.OK, err)
        self.assertIn("com 2 ações (acionar, abrir-por)", out)
        # a cloud of before the B18 etapa 3 publishes and drops them: said, never a silent success
        self.srv.knows_actions = False
        rc, out, err = self.pub()
        self.assertEqual(rc, devui.UNEXPECTED, out)
        self.assertIn("não guardou as ações", err)
        self.assertIn("acionar, abrir-por", err)
        # the cloud's refusal of the manifest (C4, the 422 invalid_manifest) with its reason
        self.srv.reply = (422, {}, {"error": "invalid_manifest", "why": "manifesto: acoes[0] (acionar).nome: x"})
        rc, _, err = self.pub()
        self.assertEqual(rc, devui.BUNDLE_REFUSED)
        self.assertIn("manifesto recusado pela nuvem (422): manifesto: acoes[0] (acionar)", err)

    def test_signed_with_actions_the_signature_covers_them(self):
        path = os.path.join(self.tmp, "fabrica.pem")
        rc, _, err = self.run_cli("keygen", path, api=False)
        self.assertEqual(rc, 0, err)
        self.put(PORTAO)
        rc, _, err = self.pub("--sign-key", path)
        self.assertEqual(rc, devui.OK, err)
        h = self.srv.requests[0]["headers"]
        man, sig = unb64url(h["Devui-Manifest"]), unb64url(h["Devui-Signature"])
        self.assertEqual(json.loads(man)["acoes"], PORTAO)
        with open(path, encoding="ascii") as f:
            public = devui_sign.public_key(devui_sign.read_private(f.read()))
        container = self.srv.requests[0]["body"]
        msg = b"devui.1/bundle\0" + hashlib.sha256(container).digest() + hashlib.sha256(man).digest()
        self.assertTrue(devui_sign.verify(public, msg, sig[8:]))

    def test_a_bad_list_sends_nothing(self):
        bad = copy.deepcopy(PORTAO)
        bad[0]["papel_minimo"] = "chefe"
        self.put(bad)
        rc, _, err = self.pub()
        self.assertEqual(rc, devui.USAGE)
        self.assertIn('acoes.json[0] ("acionar").papel_minimo', err)
        self.assertIn("nada foi enviado", err)
        # C5: a manifest above 8 KB with the actions, refused before anything goes
        self.put([{"nome": f"a{i}", "descricao": "d", "papel_minimo": "dono", "payload": {"x": "a" * 3000}}
                  for i in range(3)])
        rc, _, err = self.pub()
        self.assertEqual(rc, devui.USAGE)
        self.assertIn("até 8192 B", err)
        self.put(bad)
        # --acoes with a packed container
        other = os.path.join(self.tmp, "outra.json")
        with open(other, "w", encoding="utf-8") as f:
            json.dump(bad, f)
        dvu = os.path.join(self.tmp, "bundle.dvu")
        with open(dvu, "wb") as f:
            f.write(devui_pack.pack(self.web)[0])
        rc, _, err = self.run_cli("publish", dvu, "--project-key", PKEY, "--acoes", other)
        self.assertEqual(rc, devui.USAGE)
        self.assertIn('outra.json[0] ("acionar").papel_minimo', err)
        self.assertEqual(self.srv.requests, [])
        # the same container with a good --acoes: the manifest goes
        self.put(PORTAO)
        rc, _, err = self.run_cli("publish", dvu, "--project-key", PKEY, "--acoes", self.acoes_path)
        self.assertEqual(rc, devui.OK, err)
        self.assertEqual(json.loads(unb64url(self.srv.requests[0]["headers"]["Devui-Manifest"]))["acoes"], PORTAO)


if __name__ == "__main__":
    unittest.main(verbosity=1)

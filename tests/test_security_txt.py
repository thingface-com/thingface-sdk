#!/usr/bin/env python3
"""The SDK's security.txt and SECURITY.md (F2 T14.1; scope §10.2 item 16, §10.4): the file passes the conference of
RFC 9116 (tools/check_security_txt.py) with a month to spare, so this test fails 30 days before Expires; the controls
see an expired file, and every other rule, refused. SECURITY.md names the same contacts, policy and deadline, and,
when the server's checkout sits beside the SDK, the file is the same as the one the cloud serves. The packer refuses a
web folder that brings its own .well-known/security.txt (`/.well-known/` is the service's, D17)."""

import datetime
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import check_security_txt as sec  # noqa: E402
import devui_pack  # noqa: E402

TOOL = os.path.join(ROOT, "tools", "check_security_txt.py")
UTC = datetime.timezone.utc
GOOD = ("# c\r\nContact: mailto:security@x.test\nExpires: 2027-01-01T00:00:00Z\n"
        "Preferred-Languages: pt, en\nPolicy: https://x.test/p\n")


def at(s):
    return datetime.datetime.fromisoformat(s).replace(tzinfo=UTC)


def read(*rel):
    # newline="": the line ends as they are in the bytes (a lone CR is not turned into LF)
    with open(os.path.join(ROOT, *rel), encoding="utf-8", newline="") as f:
        return f.read()


def hub_security_txt():
    """The hub's docs/security/security.txt (the source since T13.5 of the Rust shutdown; the C# relay serves a copy):
    THINGFACE_HUB_DIR, or a thingface-hub beside a parent."""
    cands = [os.environ["THINGFACE_HUB_DIR"]] if os.environ.get("THINGFACE_HUB_DIR") else []
    d = ROOT
    while os.path.dirname(d) != d:
        cands.append(os.path.join(os.path.dirname(d), "thingface-hub"))
        d = os.path.dirname(d)
    for c in cands:
        p = os.path.join(c, "docs", "security", "security.txt")
        if os.path.isfile(p):
            with open(p, encoding="utf-8", newline="") as f:
                return f.read()
    return None


class ShippedFile(unittest.TestCase):
    def test_valid_and_not_about_to_expire(self):
        fields, errors = sec.due(read(".well-known", "security.txt"), datetime.datetime.now(UTC))
        self.assertEqual(errors, [], "\n".join(errors))
        # one box since the change to ThingFace (27/10: thingface.com is the only domain; before, one per domain)
        self.assertEqual(fields["contacts"], ["mailto:security@thingface.com"])
        self.assertEqual(fields["languages"], "pt, en")
        self.assertEqual(len(fields["policies"]), 2)

    def test_cli_passes_the_shipped_file_and_fails_an_expired_one(self):
        r = subprocess.run([sys.executable, TOOL], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, "security.txt")
            with open(p, "w", encoding="utf-8") as f:
                f.write("Contact: mailto:a@x.test\nExpires: 2020-01-01T00:00:00Z\n")
            r = subprocess.run([sys.executable, TOOL, p], capture_output=True, text=True)
            self.assertEqual(r.returncode, 1, r.stdout)
            self.assertIn("Expires vencido", r.stdout)
            # a valid file inside the margin fails too: the renewal is due
            soon = datetime.datetime.now(UTC) + datetime.timedelta(days=10)
            with open(p, "w", encoding="utf-8") as f:
                f.write(f"Contact: mailto:a@x.test\nExpires: {soon.strftime('%Y-%m-%dT%H:%M:%SZ')}\n")
            r = subprocess.run([sys.executable, TOOL, p], capture_output=True, text=True)
            self.assertEqual(r.returncode, 1, r.stdout)
            # the failure says what to do: both copies, at most a year ahead, and a release of the server
            for what in ("renove", "thingface-hub/docs/security/security.txt",
                         "thingface-sdk/.well-known/security.txt", "366 dias", "publique"):
                self.assertIn(what, r.stdout)
            r = subprocess.run([sys.executable, TOOL, p, "--margin-days", "5"], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout)

    def test_security_md_names_the_same_contacts_policy_and_deadline(self):
        fields, _ = sec.check(read(".well-known", "security.txt"), datetime.datetime.now(UTC))
        md = read("SECURITY.md")
        for c in fields["contacts"]:
            self.assertIn(c.removeprefix("mailto:"), md)
        for p in fields["policies"]:
            self.assertIn(p, md)
        self.assertIn("within 3 business days", md)
        self.assertIn("até 3 dias úteis", md)
        self.assertIn("DRAFT / RASCUNHO", md)
        # the abuse and security boxes, once in each language (F2 T14.1, answer 6 of 24/10; one domain since 27/10)
        for box in ("abuse@thingface.com", "security@thingface.com"):
            self.assertEqual(md.count(box), 2, box)

    def test_the_same_file_as_the_hub(self):
        hub = hub_security_txt()
        if hub is None:
            self.skipTest("thingface-hub não está ao lado do SDK")
        self.assertEqual(read(".well-known", "security.txt"), hub)


class Rules(unittest.TestCase):
    NOW = at("2026-10-15T12:00:00")

    def test_expired_is_refused(self):
        self.assertEqual(sec.check(GOOD, self.NOW)[1], [], "control: the good one passes")
        for late in ("2027-01-01T00:00:00", "2027-06-01T00:00:00"):
            errors = sec.check(GOOD, at(late))[1]
            self.assertTrue(any("Expires vencido" in e for e in errors), errors)
        self.assertEqual(sec.check(GOOD, at("2026-12-31T23:59:59"))[1], [])

    def test_the_rules_of_the_rfc(self):
        cases = [
            ("Expires: 2027-01-01T00:00:00Z\n", "nenhum Contact"),
            ("Contact: mailto:a@x.test\n", "nenhum Expires"),
            ("Contact: mailto:a@x.test\nExpires: 2027-01-01T00:00:00Z\nExpires: 2027-01-02T00:00:00Z\n",
             "Expires mais de uma vez"),
            ("Contact: mailto:a@x.test\nExpires: 2027-01-01\n", "RFC 3339"),
            ("Contact: mailto:a@x.test\nExpires: 2028-01-01T00:00:00Z\n", "a mais de 366 dias"),
            ("Contact: http://x.test/c\nExpires: 2027-01-01T00:00:00Z\n", "http://"),
            ("Contact: a@x.test\nExpires: 2027-01-01T00:00:00Z\n", "sem mailto:"),
            ("Contact: mailto:a@x.test\nExpires: 2027-01-01T00:00:00Z\nPolicy: http://x.test/p\n", "policy em http://"),
            ("Contacts: mailto:a@x.test\nContact: mailto:a@x.test\nExpires: 2027-01-01T00:00:00Z\n", "desconhecido"),
            ("Contact: mailto:a@x.test\nExpires: 2027-01-01T00:00:00Z\nPreferred-Languages: pt\n"
             "Preferred-Languages: en\n", "Preferred-Languages mais de uma vez"),
            ("Contact: mailto:a@x.test\nExpires: 2027-01-01T00:00:00Z\nsó texto\n", "nem comentário"),
            ("Contact: mailto:a@x.test\nExpires: 2027-01-01T00:00:00Z\nPolicy:\n", "sem valor"),
            # §4 (ABNF): `fs SP` between the name and the value, and every line ends in LF
            ("Contact:mailto:a@x.test\nExpires: 2027-01-01T00:00:00Z\n", "espaço depois de ':'"),
            ("Contact: mailto:a@x.test\nExpires: 2027-01-01T00:00:00Z", "não termina em LF"),
            ("Contact: mailto:a@x.test\rExpires: 2027-01-01T00:00:00Z\n", "CR sem LF"),
        ]
        for text, why in cases:
            with self.subTest(why=why):
                errors = sec.check(text, self.NOW)[1]
                self.assertTrue(any(why in e for e in errors), errors)
        # control: names are case-insensitive, CRLF and LF both end a line, https:// and tel: are contacts
        ok = "CONTACT: https://x.test/c\r\ncontact: tel:+55-11-0000-0000\r\nexpires: 2027-01-01T00:00:00Z\r\n"
        fields, errors = sec.check(ok, self.NOW)
        self.assertEqual(errors, [])
        self.assertEqual(len(fields["contacts"]), 2)


class Packer(unittest.TestCase):
    def test_a_web_folder_with_its_own_security_txt_is_refused(self):
        with tempfile.TemporaryDirectory() as web:
            def put(rel, data):
                p = os.path.join(web, *rel.split("/"))
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, "wb") as f:
                    f.write(data)
            put("index.html", b"<p>x</p>")
            put("well-known/security.txt", b"Contact: mailto:a@x.test\n")
            devui_pack.pack(web)  # control: the same file outside /.well-known/ is packed
            put(".well-known/security.txt", b"Contact: mailto:a@x.test\n")
            with self.assertRaises(devui_pack.PackError) as e:
                devui_pack.pack(web)
            self.assertIn("reservado", str(e.exception))


if __name__ == "__main__":
    unittest.main(verbosity=1)

#!/usr/bin/env python3
"""The versions of visual/thingface-ui, the style sheets and fonts the cloud serves at /_devui/lib/thingface-ui@<version>/
(docs/aparencia.md), against their record, visual/versions.json.

    python tests/test_visual.py               the check
    python tests/test_visual.py --record      records the files as they are now under "version", which must be a new one

A page may link an exact version, whose bytes never change, or the major (thingface-ui@1), which follows our releases with
nobody looking at that page. So:
  - the files are the ones of the version in "version": a change with no new version fails;
  - inside a major, nothing a page leans on goes away: every file, every selector and every --tf-* variable of an earlier
    version, in the same file and in the same @media, and every font by family and weight;
  - inside a major, a font file never changes its bytes under the same name (the cloud lets the browser keep it for a year).
A value may change, and so may a layout: that, no test here sees, and it is looked at in both themes before publishing.
Each rule is seen failing on a copy."""

import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FOLDER = os.path.join(ROOT, "visual", "thingface-ui")
RECORD = os.path.join(ROOT, "visual", "versions.json")
VERSION = re.compile(r"(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)\Z")


def files():
    """{name: bytes}, the text with LF, as git keeps it."""
    out = {}
    for n in sorted(os.listdir(FOLDER)):
        with open(os.path.join(FOLDER, n), "rb") as f:
            b = f.read()
        out[n] = b if n.endswith(".woff2") else b.replace(b"\r\n", b"\n")
    return out


def rules(css, where=()):
    """[(the @media or @supports around it, the selector, its declarations)] of a style sheet as simple as ours: no strings with braces."""
    out, i = [], 0
    while (a := css.find("{", i)) >= 0:
        head, depth, b = " ".join(css[i:a].split()), 1, a + 1
        while depth:
            depth += {"{": 1, "}": -1}.get(css[b], 0)
            b += 1
        body = css[a + 1:b - 1]
        out += rules(body, (*where, head)) if head.startswith(("@media", "@supports")) else [(" ".join(where), head, body)]
        i = b
    return out


def names(have):
    """What a page may lean on, one line each: a selector and a variable by file and by @media, and a font by family and
    weight. The class that stays only in a :hover, or the variable that stays in one theme only, is a line that went."""
    out = set()
    for n, b in have.items():
        if not n.endswith(".css"):
            continue
        for where, head, body in rules(re.sub(r"/\*.*?\*/", "", b.decode("utf-8"), flags=re.S)):
            at = " ".join(filter(None, (n, where)))
            if head == "@font-face":
                family, weight = (re.search(p, body)[1] for p in (r'font-family: "([^"]+)"', r"font-weight: (\d+)"))
                out.add(f"{at} @font-face {family} {weight}")
                continue
            for s in (" ".join(x.split()) for x in head.split(",")):
                out.add(f"{at} {s}")
                out |= {f"{at} {s} {v}" for v in re.findall(r"(--tf-[a-z0-9-]+)\s*:", body)}
    return sorted(out)


def inside(have):
    """What holds in a version by itself: the two dark blocks are the same, every color of the light theme is in them, and
    the fonts of the CSS are the font files."""
    out = []
    themes = {}
    for where, head, body in rules(re.sub(r"/\*.*?\*/", "", have["thingface-tokens.css"].decode("utf-8"), flags=re.S)):
        themes[(where, head)] = dict(re.findall(r"(--tf-[a-z0-9-]+):\s*([^;]+);", body))
    light = themes.get(("", ":root"), {})
    by_system = themes.get(("@media (prefers-color-scheme: dark)", ':root:not([data-theme="light"])'), {})
    chosen = themes.get(("", ':root[data-theme="dark"]'), {})
    fixed = ("--tf-space-", "--tf-radius", "--tf-font-")  # the same in both themes, written once
    if by_system != chosen:
        out.append("thingface-tokens.css: os dois blocos do tema escuro não são iguais")
    if missing := sorted(v for v in light if v not in chosen and not v.startswith(fixed)):
        out.append(f"thingface-tokens.css: sem valor no tema escuro: {', '.join(missing)}")
    used = sorted(re.findall(r'url\("([^"]+)"\)', have["thingface-fonts.css"].decode("utf-8")))
    if used != sorted(n for n in have if n.endswith(".woff2")):
        out.append("thingface-fonts.css: as fontes do CSS não são os arquivos .woff2 da pasta")
    return out


def entry(have):
    return {"files": {n: hashlib.sha256(b).hexdigest() for n, b in have.items()}, "names": names(have)}


def number(v):
    return tuple(int(x) for x in v.split("."))


def problems(record, have):
    out = []
    v, versions = record["version"], record["versions"]
    if not VERSION.match(v) or v not in versions:
        return [f"versions.json: a versão {v} não está registrada"]
    if any(number(o) > number(v) for o in versions):
        out.append(f"versions.json: há uma versão registrada mais nova que a {v}")
    now = entry(have)
    if now != versions[v]:
        diff = sorted(n for n in set(now["files"]) | set(versions[v]["files"]) if now["files"].get(n) != versions[v]["files"].get(n))
        out.append(f"os arquivos não são os da {v} ({', '.join(diff) or 'os nomes'}): suba a versão em versions.json e rode com --record")
    out += inside(have) if {"thingface-tokens.css", "thingface-fonts.css"} <= set(have) else ["faltam os CSS do pacote"]
    for o, e in versions.items():
        if number(o)[0] != number(v)[0] or number(o) >= number(v):
            continue
        gone = sorted(set(e["names"]) - set(now["names"]))
        if gone:
            out.append(f"saiu da {o}: {'; '.join(gone)}; isso só numa versão maior nova")
        for n in sorted(set(e["files"]) - set(now["files"])):
            out.append(f"{n}: o arquivo da {o} saiu; isso só numa versão maior nova")
        for n, h in e["files"].items():
            if n.endswith(".woff2") and now["files"].get(n, h) != h:
                out.append(f"{n}: a fonte da {o} mudou; dê outro nome à nova")
    return out


def load():
    with open(RECORD, encoding="utf-8") as f:
        return json.load(f)


class Versions(unittest.TestCase):
    def setUp(self):
        self.record, self.have = load(), files()

    def next_minor(self, change):
        """The record with one more minor version, of the files after `change`."""
        have = change(dict(self.have))
        a, b, _ = number(self.record["version"])
        v = f"{a}.{b + 1}.0"
        return {"version": v, "versions": {**self.record["versions"], v: entry(have)}}, have

    def test_the_files_are_the_versions(self):
        self.assertEqual(problems(self.record, self.have), [])

    def test_a_change_with_no_new_version_fails(self):
        self.have["thingface-tokens.css"] += b"\n"
        self.assertIn("suba a versão", " ".join(problems(self.record, self.have)))

    def test_a_new_version_that_only_adds_passes(self):
        def more(h):
            h["thingface-ui.css"] += b".tf-new { color: red; }\n"
            return h
        self.assertEqual(problems(*self.next_minor(more)), [])

    def test_what_a_page_leans_on_going_away_inside_a_major_fails(self):
        dark = b':root[data-theme="dark"] {'
        cases = {
            "a variable, everywhere": ("thingface-tokens.css", lambda b: b.replace(b"--tf-accent-soft", b"--tf-accent-pale"), "--tf-accent-soft"),
            "a variable, in one theme only": ("thingface-tokens.css", lambda b: b[:b.index(dark)] + b[b.index(dark):].replace(b"--tf-bg:", b"--tf-ground:"), "--tf-bg"),
            "the dark theme chosen": ("thingface-tokens.css", lambda b: b[:b.index(dark)], 'data-theme="dark"'),
            "a class, its rule but not its :checked": ("thingface-ui.css", lambda b: b.replace(b"\n.tf-switch {", b"\n.tf-toggle {"), ".tf-switch"),
            "the state a component answers to": ("thingface-ui.css", lambda b: b.replace(b'[aria-pressed="true"]', b".on"), "aria-pressed"),
            "a font's family": ("thingface-fonts.css", lambda b: b.replace(b'font-family: "IBM Plex Sans"', b'font-family: "Plex"'), "IBM Plex Sans 400"),
        }
        for what, (file, change, says) in cases.items():
            with self.subTest(what):
                have = {**self.have, file: change(self.have[file])}
                self.assertNotEqual(have[file], self.have[file])
                self.assertIn(says, " ".join(problems(*self.next_minor(lambda _h, have=have: have))))

    def test_a_file_taken_away_inside_a_major_fails(self):
        for gone in ("thingface-ui.css", "LICENSE"):
            have = {n: b for n, b in self.have.items() if n != gone}
            self.assertIn(f"{gone}: o arquivo", " ".join(problems(*self.next_minor(lambda _h, have=have: have))))

    def test_the_two_dark_blocks_that_differ_fail(self):
        def other(h):
            a, _, b = h["thingface-tokens.css"].rpartition(b"--tf-bg: #0a101a")
            h["thingface-tokens.css"] = a + b"--tf-bg: #000000" + b
            return h
        self.assertIn("não são iguais", " ".join(problems(*self.next_minor(other))))

    def test_a_font_changed_under_its_name_fails(self):
        def other(h):
            h["ibm-plex-sans-latin-400.woff2"] += b"\0"
            return h
        self.assertIn("dê outro nome", " ".join(problems(*self.next_minor(other))))

    def test_what_the_guide_tells_to_copy_packs(self):
        """docs/aparencia.md, "Copiar os arquivos": the files in web/, the licence with the name the packer takes."""
        with tempfile.TemporaryDirectory(prefix="devui-visual-") as tmp:
            web = os.path.join(tmp, "web")
            os.mkdir(web)
            for n, b in {**self.have, "index.html": b"<!doctype html>"}.items():
                with open(os.path.join(web, "LICENSE.txt" if n == "LICENSE" else n), "wb") as f:
                    f.write(b)
            r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "devui_pack.py"), web, os.path.join(tmp, "out")], capture_output=True)
            self.assertEqual(r.returncode, 0, r.stderr)


def record():
    r, have = load(), files()
    v = r["version"]
    if not VERSION.match(v):
        raise SystemExit(f"versions.json: {v} não é uma versão X.Y.Z")
    if v in r["versions"]:
        raise SystemExit(f"a {v} já está registrada, e uma versão publicada não muda: ponha a nova em \"version\"")
    new = {"version": v, "versions": {**r["versions"], v: entry(have)}}
    bad = problems(new, have)
    if bad:
        raise SystemExit("\n".join(bad))
    with open(RECORD, "w", encoding="utf-8", newline="\n") as f:
        json.dump(new, f, ensure_ascii=False, indent=1)
        f.write("\n")
    print("ok:", v)


if __name__ == "__main__":
    if sys.argv[1:] == ["--record"]:
        record()
    else:
        unittest.main()

#!/usr/bin/env python3
"""The hello worlds of scope §6.3, checked against the scope's text (F1 T2.9 for ESP-IDF, F2 T11.1 for Arduino).

The scope (thingface-hub, docs/propostas/2026-10-12-nuvem-de-ui-para-embarcados.md) shows two snippets in §6.3: the
hello world in ESP-IDF and the one in Arduino. The examples copy them as they are:
  - examples/hello/main/hello.c: the C snippet, byte for byte, between the marks "/* ---- scope §6.3 ---- */" and
    "/* ---- end ---- */" (the includes above them are the file's own);
  - arduino/examples/Hello/Hello.ino: the whole file is the C++ snippet, byte for byte.
A difference either way (the example edited, or the scope changed without the example) fails, with the diff.

    python tools/check_hello.py [--scope FILE] [--idf FILE] [--arduino FILE] [--skip-without-scope]

The scope is looked for in --scope, then $DEVUI_SCOPE_DOC, then in a thingface-hub beside this repository or beside
one of its parents (a worktree in wt/<name>/thingface-sdk). Exit 0 when both match, 1 with the differences, 2 when the
scope or a snippet is not found; with --skip-without-scope, 77 (ctest's skip) when the scope is not found (the SDK's
CI has no copy of the private hub)."""

import argparse
import difflib
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCOPE_REL = os.path.join("thingface-hub", "docs", "propostas", "2026-10-12-nuvem-de-ui-para-embarcados.md")
SECTION = "### 6.3 API pública"
# the paragraph that introduces each snippet in §6.3; the snippet is the next fenced block after it
ANCHOR_IDF = "Olá mundo no ESP-IDF"
ANCHOR_ARDUINO = "No Arduino (F2)"
MARK_BEGIN = "/* ---- scope §6.3 ---- */\n"
MARK_END = "/* ---- end ---- */"
SKIP = 77


def find_scope(explicit):
    if explicit:
        return explicit if os.path.isfile(explicit) else None
    env = os.environ.get("DEVUI_SCOPE_DOC")
    if env:
        return env if os.path.isfile(env) else None
    d = ROOT
    for _ in range(4):
        d = os.path.dirname(d)
        cand = os.path.join(d, SCOPE_REL)
        if os.path.isfile(cand):
            return cand
    return None


def read(path):
    with open(path, encoding="utf-8", newline="") as f:
        return f.read()


def section(text):
    start = text.find("\n" + SECTION + "\n")
    if start < 0:
        raise LookupError(f"o escopo não tem a seção \"{SECTION}\"")
    end = text.find("\n### ", start + 1)
    return text[start:end if end >= 0 else len(text)]


def snippet(sec, anchor, lang):
    """The fenced block of language `lang` right after the paragraph that starts with `anchor`."""
    at = sec.find("\n" + anchor)
    if at < 0:
        raise LookupError(f"o §6.3 não tem o parágrafo \"{anchor}\"")
    fence = "\n```" + lang + "\n"
    line_end = sec.find("\n", at + 1)
    open_at = sec.find(fence, line_end)
    if open_at < 0 or sec[line_end:open_at].strip() != "":  # only blank lines between the paragraph and the fence
        raise LookupError(f"depois de \"{anchor}\" não vem um bloco ```{lang}")
    body_at = open_at + len(fence)
    close_at = sec.find("\n```", body_at - 1)
    if close_at < 0:
        raise LookupError(f"o bloco ```{lang} de \"{anchor}\" não fecha")
    return sec[body_at:close_at + 1]  # with its last newline


def idf_region(text):
    b = text.find(MARK_BEGIN)
    e = text.find(MARK_END)
    if b < 0 or e < 0 or e < b or text.count(MARK_BEGIN) != 1 or text.count(MARK_END) != 1:
        raise LookupError("hello.c: as marcas do trecho do escopo faltam, estão fora de ordem ou se repetem")
    return text[b + len(MARK_BEGIN):e]


def shown(path):
    """The path relative to the SDK when it is inside it, else as given (another drive has no relative path)."""
    try:
        rel = os.path.relpath(path, ROOT)
    except ValueError:
        return path
    return path if rel.startswith("..") else rel


def compare(name, want, got, problems):
    if want == got:
        print(f"ok      {name}: igual ao §6.3 ({len(got.encode('utf-8'))} B)")
        return
    diff = difflib.unified_diff(want.splitlines(True), got.splitlines(True), "escopo §6.3", name)
    problems.append(f"{name}: diferente do §6.3 do escopo\n" + "".join(diff))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--scope")
    ap.add_argument("--idf", default=os.path.join(ROOT, "examples", "hello", "main", "hello.c"))
    ap.add_argument("--arduino", default=os.path.join(ROOT, "arduino", "examples", "Hello", "Hello.ino"))
    ap.add_argument("--skip-without-scope", action="store_true")
    a = ap.parse_args(argv)
    scope = find_scope(a.scope)
    if scope is None:
        print("check_hello: o escopo (thingface-hub) não foi achado: --scope ou DEVUI_SCOPE_DOC")
        return SKIP if a.skip_without_scope else 2
    print(f"escopo: {scope}")
    try:
        sec = section(read(scope))
        want_idf = snippet(sec, ANCHOR_IDF, "c")
        want_ard = snippet(sec, ANCHOR_ARDUINO, "cpp")
        got_idf = idf_region(read(a.idf))
        got_ard = read(a.arduino)
    except (LookupError, OSError) as e:
        print(f"check_hello: {e}")
        return 2
    problems = []
    compare(shown(a.idf), want_idf, got_idf, problems)
    compare(shown(a.arduino), want_ard, got_ard, problems)
    for p in problems:
        print("FALHOU  " + p)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())

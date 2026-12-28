#!/usr/bin/env python3
"""The lock of the frozen v1 API (F1 T14.7, decision of 16/10; scope §6.3, §13.2, §15.2, D21): after the freeze
nothing public is removed nor changes its signature or meaning; only compatible additions go in. A break needs a v2.

The photo of the public API lives in api/, versioned: api/devui-v1.txt for the public headers of
ports/esp-idf/devui/include, devui.h and devui_bundle.h (functions, variables, typedefs, the fields of each struct in
their order, each enumerator with its value, the macros with the #if branch they live in, the includes) and
api/devui-rust-v1.txt for what the Rust binding exports
(bindings/rust/devui/src/lib.rs: the pub fns, consts, uses, mods, types, the fields and variants of its structs and
enums, their derives and trait impls, and the pub methods), and api/devui-arduino-v1.txt for the Arduino shell
(arduino/src/DevUI.h and devui_arduino.h, the same for the ESP32 and the ESP8266; since 21/10, before the Library
Manager fixes its name: the public members of its class, a method by its name and parameter types, so the two
begin() are two items and a parameter's type changed is a removal; its struct, its global object, its macros). One
line per item, `<kind> <name> | <text>`, the text with
its whitespace collapsed; comments do not count, so a comment may change freely.

  python tools/api_snapshot.py              print the photo of today's sources (both files, in turn)
  python tools/api_snapshot.py --check      today's sources against the photo: exit 1 on a removal, a change, or an
                                            addition that breaks (below); an addition passes, and is listed
  python tools/api_snapshot.py --update     write the photo again with today's sources, only when --check passes: it
                                            records the additions, so they are locked too; a removal or a change is
                                            refused (a v2, or a hand edit of api/ that the review sees)
  --header PATH --bundle-header PATH --rust PATH --arduino PATH --arduino-c PATH --api DIR
                                            other sources and another photo folder (the tests use copies)

What counts as a break: an item gone, or its text changed (a parameter, its type or its name, a return type, a
macro's value, an enumerator's value, computed from its expression, a field's type, a struct's tag, the text of a
string literal); the fields of a C struct out of their order, and a new field anywhere but after all of them (a
positional initializer would shift); and, in Rust, a variant added to an enum without #[non_exhaustive] (an
exhaustive match outside the crate stops compiling; the five enums of the binding have it since 16/10, so a variant
of theirs is an addition), a pub field added to a struct that is built by a literal (one with all its fields pub, no
#[non_exhaustive] and no impl Default), and a fn without a default body added to a pub trait. A static inline
function is its signature (its body is code, not API); a pub item's #[cfg] and #[repr] are part of its text; an
exported macro_rules! is its name only.

What the photo cannot see: a meaning changed under the same text (the review's, and the tests'); the body of a
static inline; in Rust, a new field of Config breaks an app that wrote the whole literal without
`..Default::default()` (the examples use it). A construct the tool does not parse stops it with exit 2 and says
which, instead of leaving it out. The test hooks (CONFIG_DEVUI_TEST_HOOKS) and
the generated `sys` module (a mirror of devui.h, locked through it and through `gen --check`) are outside it.
Standard library only.
"""

import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HEADER = os.path.join(ROOT, "ports", "esp-idf", "devui", "include", "devui.h")
# the other public header of the component: the UI that devui_add_bundle embeds, named in devui_config_t
BUNDLE_HEADER = os.path.join(ROOT, "ports", "esp-idf", "devui", "include", "devui_bundle.h")
RUST = os.path.join(ROOT, "bindings", "rust", "devui", "src", "lib.rs")
ARDUINO = os.path.join(ROOT, "arduino", "src", "DevUI.h")
ARDUINO_C = os.path.join(ROOT, "arduino", "src", "devui_arduino.h")
API = os.path.join(ROOT, "api")
C_PHOTO = "devui-v1.txt"
RUST_PHOTO = "devui-rust-v1.txt"
ARDUINO_PHOTO = "devui-arduino-v1.txt"
# The binding's modules in files of their own (1.5.0, 1.6.0): (the file, the path its items are named under). Read from
# the repository always, also when --rust names another lib.rs (the tests plant changes in lib.rs only).
RUST_MODULES = [
    (os.path.join(ROOT, "bindings", "rust", "devui", "src", "db.rs"), "db::"),
    (os.path.join(ROOT, "bindings", "rust", "devui", "src", "db", "model.rs"), "db::"),
]
# The crate of the OTA beside the binding (1.6.0), with a photo of its own: its lib.rs and its model, re-exported at
# the root
OTA_RUST = [
    (os.path.join(ROOT, "bindings", "rust", "devui-ota", "src", "lib.rs"), ""),
    (os.path.join(ROOT, "bindings", "rust", "devui-ota", "src", "model.rs"), ""),
]
OTA_RUST_PHOTO = "devui-ota-rust-v1.txt"
# The SDK on a computer (1.29.0; ports/pc), with photos of its own: its headers and its crate, whose modules come partly
# from the crates of the board
PC_HEADERS = [os.path.join(ROOT, "ports", "pc", "include", "devui.h"),
              os.path.join(ROOT, "ports", "esp-idf", "devui_file", "include", "devui_file.h")]
PC_PHOTO = "devui-pc-v1.txt"
_PC = os.path.join(ROOT, "bindings", "rust", "devui-pc", "src")
PC_RUST = [
    (os.path.join(_PC, "lib.rs"), ""),
    (os.path.join(_PC, "db.rs"), "db::"),
    (os.path.join(ROOT, "bindings", "rust", "devui", "src", "db", "model.rs"), "db::", "const db::QUEUE_FLASH_MAX"),  # the crate has its own value
    (os.path.join(_PC, "fetch.rs"), "fetch::"),
    (os.path.join(_PC, "file.rs"), "file::"),
    (os.path.join(ROOT, "bindings", "rust", "devui-file", "src", "model.rs"), "file::"),
]
PC_RUST_PHOTO = "devui-pc-rust-v1.txt"
# #if branches that are not the public API: their content is left out of the photo
PRIVATE_CONDS = {"CONFIG_DEVUI_TEST_HOOKS"}

PHOTO_HEAD = """\
# The frozen v1 API of the ThingFace SDK ({what}), since 16/10/2026 (F1 T14.7, scope §13.2 and §15.2, D21).
# Generated by tools/api_snapshot.py --update; it only grows. `python tools/api_snapshot.py --check` (ctest api_v1)
# fails on any line below removed or changed in the sources: a break of the v1 needs a v2, with its migration path.
# <kind> <name> | <text>
"""


class ParseError(Exception):
    pass


STRING = re.compile(r'"(?:\\.|[^"\\])*"')


def squash(s):
    """Whitespace collapsed, none inside brackets nor before a comma: a reformatting is not a change. A string literal
    is kept as it is (a space inside one is part of a value)."""
    strings = []

    def hide(m):
        strings.append(m.group(0))
        return f"\0{len(strings) - 1}\0"

    s = STRING.sub(hide, s)
    s = re.sub(r"\s+", " ", s).strip()
    s = re.sub(r"([(\[]) ", r"\1", s)
    s = re.sub(r" ([)\],])", r"\1", s)
    s = re.sub(r",(?=\S)", ", ", s)
    return re.sub(r"\0(\d+)\0", lambda m: strings[int(m.group(1))], s)


def strip_comments(text, rust=False):
    """Comments out, strings and char literals kept (a lifetime is not a char literal)."""
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            if j < 0:
                raise ParseError("comentário /* sem */")
            out.append(" ")
            i = j + 2
        elif c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif c == "'" and (not rust or re.match(r"'(\\.|[^\\'])'", text[i:i + 4])):
            m = re.match(r"'(\\.|[^\\'])*'", text[i:])
            if not m:
                raise ParseError(f"literal de caractere que a ferramenta não entende perto de {text[i:i + 20]!r}")
            out.append(m.group(0))
            i += m.end()
        else:
            out.append(c)
            i += 1
    return "".join(out)


def split_top(text, sep, angles=False):
    """Splits at sep outside (), [] and {}; with angles (Rust), outside <> too, the > of a -> or => aside."""
    parts, depth, cur, prev = [], 0, [], ""
    for c in text:
        arrow = c == ">" and prev in "-="
        prev = c
        if c in "([{" or (angles and c == "<"):
            depth += 1
        elif c in ")]}" or (angles and c == ">" and not arrow):
            depth -= 1
        if c == sep and depth == 0:
            parts.append("".join(cur))
            cur = []
        else:
            cur.append(c)
    parts.append("".join(cur))
    return [p for p in (p.strip() for p in parts) if p]


# ---------------------------------------------------------------- C: devui.h

def c_value(expr, known):
    """The value of an enumerator: an integer constant expression of literals and earlier enumerators (+ - * << >> | &
    ^ ~ and parentheses), computed here so that a value changed is seen, however it is written."""
    expr = expr.strip()
    toks = re.findall(r"0[xX][0-9a-fA-F]+[uUlL]*|\d+[uUlL]*|\w+|<<|>>|[-+*|&^~()]|\S", expr)
    py = []
    for t in toks:
        m = re.fullmatch(r"(0[xX][0-9a-fA-F]+|\d+)[uUlL]*", t)
        if m:
            py.append(str(int(m.group(1), 0)))
        elif t in known:
            py.append(str(known[t]))
        elif t in ("+", "-", "*", "<<", ">>", "|", "&", "^", "~", "(", ")"):
            py.append(t)
        else:
            raise ParseError(f"valor de enumerador que a ferramenta não calcula: {expr!r}")
    try:
        return int(eval(" ".join(py), {"__builtins__": {}}, {}))  # only integers and operators reach here
    except Exception:
        raise ParseError(f"valor de enumerador que a ferramenta não calcula: {expr!r}") from None


def c_items(text):
    """[(key, text)] of devui.h, in its order."""
    text = strip_comments(text.replace("\r\n", "\n")).replace("\\\n", " ")
    items, code = [], []
    conds = []  # one frame per open #if: {"prev": [earlier branches' conditions], "cur": this branch's, "priv": ...}
    guard = None

    def label():
        parts = []
        for fr in conds:
            parts += [f"!({p})" for p in fr["prev"]]
            if fr["cur"]:
                parts.append(fr["cur"])
        return " && ".join(parts)

    def private():
        return any(fr["priv"] for fr in conds)

    def flush():
        body = " ".join(t for t, _ in code)
        cond = code[0][1] if code else ""
        code.clear()
        for decl in c_split(body):
            items.extend(c_decl(decl, cond))

    def frame(cond, outer_priv):
        return {"prev": [], "cur": cond, "priv": outer_priv or cond in PRIVATE_CONDS or "__cplusplus" in cond}

    for line in text.split("\n"):
        s = line.strip()
        if not s.startswith("#"):
            if s and not private():
                code.append((s, label()))
            continue
        flush()
        m = re.match(r"#\s*(\w+)\s*(.*)", s)
        d, rest = m.group(1), m.group(2).strip()
        if d == "ifndef" and guard is None and not items and not conds:
            guard = rest
            conds.append({"prev": [], "cur": "", "priv": False})  # the guard's own #endif
        elif d in ("if", "ifdef", "ifndef"):
            name = {"ifdef": "defined(%s)", "ifndef": "!defined(%s)"}.get(d, "%s") % rest
            conds.append(frame(name, private()))
        elif d in ("elif", "else"):
            fr = conds.pop()
            nxt = frame(rest if d == "elif" else "", private())
            nxt["prev"] = fr["prev"] + [fr["cur"]]
            conds.append(nxt)
        elif d == "endif":
            conds.pop()
        elif private():
            continue
        elif d == "define":
            mm = re.match(r"(\w+)(\([^)]*\))?\s*(.*)", rest)
            if mm.group(1) == guard:
                continue
            cond = label()
            key = f"macro {mm.group(1)}" + (f" [{cond}]" if cond else "")
            args = squash(mm.group(2)) if mm.group(2) else ""
            items.append((key, f"#define {mm.group(1)}{args} {squash(mm.group(3))}".rstrip()))
        elif d == "include":
            items.append((f"include {rest}", f"#include {rest}"))
        else:
            raise ParseError(f"diretiva que a ferramenta não entende: {s!r}")
    flush()
    if conds:
        raise ParseError("#if sem #endif")
    return items


def c_split(body):
    """The declarations of a run of code: split at a ; outside brackets, and after the } that closes a function's body
    (a static inline), which has no ; of its own."""
    out, cur, depth, prev_close = [], [], 0, -1
    i = 0
    while i < len(body):
        c = body[i]
        if c == '"':
            m = STRING.match(body, i)
            j = m.end() if m else len(body)
            cur.append(body[i:j])
            i = j
            continue
        if c in "([{":
            if c == "{" and depth == 0:
                head = "".join(cur).strip()
                prev_close = 1 if re.search(r"\)\s*$", head) else 0  # a { right after a ) opens a function's body
            depth += 1
        elif c in ")]}":
            depth -= 1
        if c == ";" and depth == 0:
            out.append("".join(cur))
            cur = []
        else:
            cur.append(c)
            if c == "}" and depth == 0 and prev_close == 1:
                out.append("".join(cur))
                cur, prev_close = [], -1
        i += 1
    out.append("".join(cur))
    return [p for p in (p.strip() for p in out) if p]


def c_decl(decl, cond):
    d = squash(decl)
    suffix = f" [{cond}]" if cond else ""
    m = re.fullmatch(r"((?:static |extern )?(?:inline |__inline__ )*[\w\s\*]+?\s*\*?\s*\b(\w+)\(.*\)) ?\{.*\}", d)
    if m:  # a function with its body in the header (static inline): its signature is the API, its body is not
        return [(f"function {m.group(2)}{suffix}", m.group(1) + ";")]
    m = re.fullmatch(r"(typedef )?(struct|enum|union)(?: (\w+))? ?\{(.*)\} ?(\w+)?", d)
    if m and (m.group(1) or m.group(3)) and bool(m.group(1)) == bool(m.group(5)):
        typedef, kind, tag, body, name = m.groups()
        # the tag is part of the API (`struct devui_tag` in an app); a type with no typedef is named by it
        if not typedef:
            name = f"{kind} {tag}"
        text = (f"typedef {kind} {tag + ' ' if tag else ''}{name}" if typedef else name)
        out = [(f"{kind} {name}{suffix}" if typedef else f"{name}{suffix}", text)]
        if kind == "enum":
            known, nxt = {}, 0
            for e in split_top(body, ","):
                em = re.fullmatch(r"(\w+)(?: ?= ?(.+))?", e)
                if not em:
                    raise ParseError(f"enumerador que a ferramenta não entende em {name}: {e!r}")
                v = c_value(em.group(2), known) if em.group(2) else nxt
                known[em.group(1)] = v
                nxt = v + 1
                out.append((f"enumerator {name}.{em.group(1)}{suffix}", f"{em.group(1)} = {v}"))
        else:
            for f in split_top(body, ";"):
                fm = re.search(r"\(\*\s*(\w+)\)", f) or re.search(r"(\w+)\s*(\[[^\]]*\])*\s*(:\s*\d+)?$", f)
                if not fm:
                    raise ParseError(f"campo que a ferramenta não entende em {name}: {f!r}")
                out.append((f"field {name}.{fm.group(1)}{suffix}", squash(f)))
        return out
    if d.startswith("typedef "):
        fp = re.search(r"\(\*\s*(\w+)\)", d)
        name = fp.group(1) if fp else re.search(r"(\w+)(\[[^\]]*\])*$", d).group(1)
        return [(f"typedef {name}{suffix}", d + ";")]
    m = re.fullmatch(r"(?:extern )?([\w\s\*]+?)\s*\*?\s*\b(\w+)\((.*)\)", d)
    if m:
        return [(f"function {m.group(2)}{suffix}", d + ";")]
    m = re.fullmatch(r"extern [\w\s\*]+?\b(\w+)(\[\w*\])?", d)
    if m:
        return [(f"variable {m.group(1)}{suffix}", d + ";")]
    raise ParseError(f"declaração que a ferramenta não entende em devui.h: {d!r}")


# ---------------------------------------------------------------- the Arduino shell: DevUI.h

CLASS = re.compile(r"\bclass (\w+) ?\{(.*?)\} ?;", re.S)
# outside the classes: the body of a method that is a template (its declaration in the class is the API), and a class
# template only declared (devui_contract_of, which the headers of `devui contract gen` specialize)
TEMPLATE_BODY = re.compile(r"\btemplate ?<[^<>;{}]*>[^;{}]*\b\w+::\w+ ?\([^;{}]*\)\s*\{[^{}]*\}")
TEMPLATE_DECL = re.compile(r"\btemplate ?<[^<>;{}]*>\s*(?:struct|class) (\w+) ?;")


def arduino_items(text):
    """[(key, text)] of the Arduino shell's DevUI.h: what is C in it (the bundle struct, the global object, the
    includes) as in devui.h, and the public members of each class: a typedef by its name, a method by its name and the
    types of its parameters (the overloads are items of their own; a default value is part of the text)."""
    text = strip_comments(text.replace("\r\n", "\n"))
    classes = []

    def take(m):
        classes.append((m.group(1), m.group(2)))
        return ""

    text = TEMPLATE_BODY.sub("", CLASS.sub(take, text))
    templates = [(f"template {m.group(1)}", squash(m.group(0))) for m in TEMPLATE_DECL.finditer(text)]
    items = c_items(TEMPLATE_DECL.sub("", text)) + templates
    for cls, body in classes:
        items.append((f"class {cls}", f"class {cls}"))
        parts = re.split(r"\b(public|private|protected)\s*:", body)
        # a class starts private; each label covers what follows it
        chunks = [("private", parts[0])] + list(zip(parts[1::2], parts[2::2]))
        for access, chunk in chunks:
            if access != "public":
                continue
            for decl in c_split(squash(chunk)):
                d = squash(decl)
                if d.startswith("typedef "):
                    fp = re.search(r"\(\*\s*(\w+)\)", d)
                    name = fp.group(1) if fp else re.search(r"(\w+)$", d).group(1)
                    items.append((f"typedef {cls}::{name}", d + ";"))
                    continue
                m = re.fullmatch(r"(.*?)\b(\w+) ?\((.*)\)( const)?", d)
                if not m:
                    raise ParseError(f"membro que a ferramenta não entende em {cls}: {d!r}")
                types = []
                for prm in split_top(m.group(3), ","):
                    prm = squash(prm.split("=")[0])
                    if prm and prm != "void":
                        # the parameter's name goes; what is left is its type (`const DevUIBundle &ui` -> `const
                        # DevUIBundle &`)
                        prm = re.sub(r"(?<=[\w*&\s])\s*\b\w+$", "", prm) if re.search(r"[\s*&]\w+$", prm) else prm
                    types.append(squash(prm))
                types = [x for x in types if x]
                items.append((f"method {cls}::{m.group(2)}({', '.join(types)}){m.group(4) or ''}", d + ";"))
    return items


# ---------------------------------------------------------------- Rust: the binding's lib.rs

BLOCK_ITEMS = ("fn", "struct", "enum", "impl", "mod", "trait", "union")


def rust_split_items(text):
    """Top-level items of a Rust source (comments out), each with its outer attributes."""
    items, cur, depth, i, n = [], [], 0, 0, len(text)
    while i < n:
        c = text[i]
        if c == '"' or (c == "'" and re.match(r"'(\\.|[^\\'])'", text[i:i + 4])):
            m = re.match(r'"(\\.|[^"\\])*"' if c == '"' else r"'(\\.|[^\\'])'", text[i:], re.S)
            cur.append(m.group(0))
            i += m.end()
            continue
        cur.append(c)
        i += 1
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        if depth != 0:
            continue
        item = "".join(cur).strip()
        head = re.sub(r"^(#!?\[.*?\]\s*)+", "", item, flags=re.S)
        if c == "]" and item.startswith("#!"):
            cur = []  # an inner attribute (#![no_std]): not an item
        elif c == ";":
            items.append(item)
            cur = []
        elif c == "}":
            kw = re.match(r"(?:pub(?:\([^)]*\))?\s+)?(?:unsafe\s+|const\s+|async\s+|extern\s+\"C\"\s+)*(\w+)", head)
            if kw and kw.group(1) in BLOCK_ITEMS or head.startswith("macro_rules!"):
                items.append(item)
                cur = []
    if "".join(cur).strip():
        raise ParseError(f"fim de arquivo no meio de um item: {''.join(cur).strip()[:60]!r}")
    return items


def use_paths(tree):
    """The paths of a use tree: a::{b::{c, d as e}, f} is a::b::c, a::b::d as e and a::f; a glob stays a glob."""
    tree = tree.strip()
    i = tree.find("{")
    if i < 0:
        return [tree]
    prefix, inner = tree[:i], tree[i + 1:tree.rindex("}")]
    return [p if p == "self" and not prefix else (prefix.rstrip(":") if p == "self" else prefix + p)
            for part in split_top(inner, ",") for p in use_paths(part)]


def rust_attrs(item):
    m = re.match(r"((?:#\[.*?\]\s*)*)(.*)", item, re.S)
    return m.group(1), m.group(2).strip()


def body_of(head):
    i = head.find("{")
    return head[:i].strip(), head[i + 1:head.rindex("}")]


def rust_items(text):
    text = strip_comments(text.replace("\r\n", "\n"), rust=True)
    out, pub_types, impls, structs, aliases = [], set(), [], {}, []
    for item in rust_split_items(text):
        attrs, head = rust_attrs(item)
        if head.startswith("impl"):
            impls.append(head)
            continue
        if re.match(r"type\s", head):
            aliases.append(head)  # a private alias may still be part of a pub signature (below)
        if head.startswith("macro_rules!") and "#[macro_export]" in squash(attrs).replace(" ", ""):
            name = re.match(r"macro_rules!\s*(\w+)", head).group(1)
            out.append((f"macro {name}", f"macro_rules! {name}"))  # the name; its arms are the review's
            continue
        if not re.match(r"pub\s", head):
            continue
        derives = [d.strip() for a in re.findall(r"#\[derive\((.*?)\)\]", attrs) for d in a.split(",") if d.strip()]
        nonex = "#[non_exhaustive]" in squash(attrs).replace(" ", "")
        # the attributes that change what the item is outside the crate: where it exists, its layout
        kept = "".join(squash(a) + " " for a in re.findall(r"#\[(?:cfg|repr)\b.*?\]", attrs, re.S))
        kw = re.match(r"pub\s+(?:unsafe\s+|const\s+(?=fn)|async\s+|extern\s+\"C\"\s+)*(\w+)\s+(\w+)?", head)
        kind, name = kw.group(1), kw.group(2)
        if kind == "use":
            m = re.fullmatch(r"pub use (.+);", squash(head))
            if not m:
                raise ParseError(f"pub use que a ferramenta não entende: {squash(head)!r}")
            for path in use_paths(m.group(1)):
                out.append((f"use {path.split(' as ')[-1].split('::')[-1]}", f"{kept}pub use {path};"))
        elif kind == "fn":
            sig = head[:head.find("{")] if "{" in head else head
            out.append((f"fn {name}", kept + squash(sig)))
        elif kind in ("const", "static", "type", "mod"):
            out.append((f"{kind} {name}", kept + squash(head)))
        elif kind in ("struct", "enum", "union", "trait"):
            pub_types.add(name)
            hdr = head[:head.find("{")] if "{" in head else head
            hdr = re.sub(r"\(.*", "", hdr) if kind == "struct" else hdr
            out.append((f"{kind} {name}", kept + squash(("#[non_exhaustive] " if nonex else "") + hdr.rstrip(";"))))
            for d in derives:
                out.append((f"derive {name}.{d}", d))
            if kind == "struct":
                fields = []
                if "{" in head:
                    fields = split_top(body_of(head)[1], ",", angles=True)
                elif "(" in head:
                    fields = split_top(head[head.find("(") + 1:head.rindex(")")], ",", angles=True)
                    fields = [f"{k}: {f}" for k, f in enumerate(fields)]
                private = False
                for f in fields:
                    f = rust_attrs(f)[1]
                    fm = re.match(r"pub\s+(\w+)\s*:\s*(.*)", f) or re.match(r"(\d+): pub\s+(.*)", f)
                    if fm:
                        out.append((f"field {name}.{fm.group(1)}", squash(f"{fm.group(1)}: {fm.group(2)}")))
                    else:
                        private = True
                structs[name] = {"nonex": nonex, "private": private}
            elif kind == "enum":
                for v in split_top(body_of(head)[1], ",", angles=True):
                    v = squash(rust_attrs(v)[1])
                    out.append((f"variant {name}::{re.match(r'\w+', v).group(0)}", v))
                structs[name] = {"nonex": nonex}
            elif kind == "trait":
                # each fn of the trait: one gone breaks the callers, one new without a body breaks the implementors
                for sub in rust_split_items(body_of(head)[1]):
                    _, sh = rust_attrs(sub)
                    fm = re.match(r"(?:unsafe\s+)?fn\s+(\w+)", sh)
                    if fm:
                        sig = sh[:sh.find("{")] if "{" in sh else sh.rstrip(";")
                        out.append((f"trait fn {name}::{fm.group(1)}", squash(sig) + (" {..}" if "{" in sh else ";")))
        elif kind in ("macro_rules",):
            continue
        else:
            raise ParseError(f"item pub que a ferramenta não entende: {squash(head)[:80]!r}")
    for head in impls:
        hdr, body = body_of(head)
        hdr = squash(hdr)
        m = re.fullmatch(r"impl(?:<.*?>)? (?:(.+?) for )?([\w:]+)(?:<.*>)?", hdr)
        if not m:
            raise ParseError(f"impl que a ferramenta não entende: {hdr!r}")
        trait, ty = m.groups()
        if ty not in pub_types:
            continue
        if trait:
            out.append((f"impl {trait} for {ty}", hdr))
            continue
        for sub in rust_split_items(body):
            _, sh = rust_attrs(sub)
            sm = re.match(r"pub\s+(?:const\s+|unsafe\s+)*fn\s+(\w+)", sh)
            if sm:
                out.append((f"method {ty}::{sm.group(1)}", squash(sh[:sh.find("{")])))
            elif re.match(r"pub\s+const\s+(\w+)", sh):
                out.append((f"const {ty}::{re.match(r'pub\s+const\s+(\w+)', sh).group(1)}", squash(sh)))
    # a private type alias named by a pub signature is part of it (on_message's MsgFn, for one)
    named = " ".join(t for _, t in out)
    for head in aliases:
        name = re.match(r"type\s+(\w+)", head).group(1)
        if re.search(rf"\b{name}\b", named):
            out.append((f"type {name}", squash(head)))
    return out, structs


def prefixed(items, structs, p):
    """The items of a module file named under its path p ("db::"): a type of the module never meets one of lib.rs with
    the same name (db::Status and Status)."""
    if not p:
        return items, structs
    out = []
    for k, t in items:
        m = re.fullmatch(r"impl (.+) for (\w+)", k)
        if m:
            out.append((f"impl {m.group(1)} for {p}{m.group(2)}", t))
        elif k.startswith("trait fn "):
            out.append((f"trait fn {p}{k[9:]}", t))
        else:
            kind, rest = k.split(" ", 1)
            out.append((f"{kind} {p}{rest}", t))
    return out, {p + n: v for n, v in structs.items()}


def rust_files(files):
    """The items of several Rust files, each under its path, and their structs."""
    items, structs = [], {}
    for path, p, *out in files:  # out: the items that do not leave the file
        with open(path, encoding="utf-8") as fh:
            i, s = prefixed(*rust_items(fh.read()), p)
        items += [x for x in i if x[0] not in out]
        structs.update(s)
    return items, structs


# ---------------------------------------------------------------- photo and comparison

def photo_text(what, items):
    keys = [k for k, _ in items]
    dup = sorted({k for k in keys if keys.count(k) > 1})
    if dup:
        raise ParseError(f"item repetido: {', '.join(dup)}")
    return PHOTO_HEAD.format(what=what) + "".join(f"{k} | {t}\n" for k, t in items)


def read_photo(path):
    items = []
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            if " | " not in line:
                raise ParseError(f"{path}:{n}: linha sem ' | '")
            k, t = line.split(" | ", 1)
            items.append((k, t))
    return items


def compare(frozen, now, rust_structs=None):
    """(breaks, additions): the lines that break the v1, and the items added."""
    f, c = dict(frozen), dict(now)
    breaks, adds = [], []
    for k, t in frozen:
        if k not in c:
            breaks.append(f"removido: {k}\n    v1:    {t}")
        elif c[k] != t:
            breaks.append(f"mudou: {k}\n    v1:    {t}\n    agora: {c[k]}")
    # the fields of each C struct keep their order (positional initializers, the layout)
    order_f, order_c = {}, {}
    for items, order in ((frozen, order_f), (now, order_c)):
        for k, _ in items:
            if k.startswith("field ") and rust_structs is None:
                s, fld = k[6:].split(".", 1)
                order.setdefault(s, []).append(fld)
    for s, flds in order_f.items():
        seq = [x for x in order_c.get(s, []) if x in flds]
        if seq != [x for x in flds if x in seq]:
            breaks.append(f"ordem dos campos de {s} mudou\n    v1:    {', '.join(flds)}\n    agora: {', '.join(seq)}")
        # a new field goes after every field of the v1: one before them shifts a positional initializer ({a, b})
        now_flds = order_c.get(s, [])
        last = max((now_flds.index(x) for x in flds if x in now_flds), default=-1)
        for x in now_flds[:last]:
            if x not in flds:
                breaks.append(f"campo novo fora do fim de {s}: {x}\n    um campo novo vai depois de todos os da v1 "
                              f"(um inicializador por posição mudaria de campo)")
    for k, t in now:
        if k in f:
            continue
        why = None
        if rust_structs is not None and k.startswith("trait fn ") and not t.endswith("{..}"):
            tr = k[9:].split("::")[0]
            if f"trait {tr}" in f:
                why = f"fn nova sem corpo padrão no trait {tr}: quem o implementa fora do crate deixa de compilar"
        elif rust_structs is not None:
            if k.startswith("variant "):
                e = k[8:].split("::")[0]
                if f"enum {e}" in f and not rust_structs.get(e, {}).get("nonex"):
                    why = f"variante nova em {e}, sem #[non_exhaustive]: um match exaustivo fora do crate deixa de compilar"
            elif k.startswith("field "):
                s = k[6:].split(".")[0]
                info = rust_structs.get(s, {})
                if (f"struct {s}" in f and not info.get("nonex") and not info.get("private")
                        and f"impl Default for {s}" not in c):
                    why = f"campo pub novo em {s}, que se constrói por literal (sem #[non_exhaustive] nem Default)"
        if why:
            breaks.append(f"adição que quebra: {k}\n    {why}\n    agora: {t}")
        else:
            adds.append(f"{k} | {t}")
    return breaks, adds


def sources(args):
    with open(args.header, encoding="utf-8") as fh:
        c = c_items(fh.read())
    with open(args.bundle_header, encoding="utf-8") as fh:
        c += [(f"devui_bundle.h: {k}", t) for k, t in c_items(fh.read())]
    with open(args.rust, encoding="utf-8") as fh:
        r, structs = rust_items(fh.read())
    mr, ms = rust_files(RUST_MODULES)
    r, structs = r + mr, {**structs, **ms}
    o, ostructs = rust_files(OTA_RUST)
    pc = []
    for path in PC_HEADERS:
        with open(path, encoding="utf-8") as fh:  # DEVUI_API: how a function leaves the library
            text = re.sub(r"^DEVUI_API ", "", fh.read(), flags=re.M)
        pc += [(f"{os.path.basename(path)}: {k}", t) for k, t in c_items(text)]
    pr, prstructs = rust_files(PC_RUST)
    with open(args.arduino, encoding="utf-8") as fh:
        a = arduino_items(fh.read())
    with open(args.arduino_c, encoding="utf-8") as fh:
        a += [(f"devui_arduino.h: {k}", t) for k, t in c_items(fh.read())]
    return [("devui.h and devui_bundle.h", C_PHOTO, c, None),
            ("the Rust binding, bindings/rust/devui", RUST_PHOTO, r, structs),
            ("the Rust crate of the OTA, bindings/rust/devui-ota", OTA_RUST_PHOTO, o, ostructs),
            ("the SDK on a computer, ports/pc/include/devui.h and devui_file.h", PC_PHOTO, pc, None),
            ("the Rust crate for a computer, bindings/rust/devui-pc", PC_RUST_PHOTO, pr, prstructs),
            ("the Arduino shell, arduino/src/DevUI.h and devui_arduino.h", ARDUINO_PHOTO, a, None)]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--check", action="store_true")
    g.add_argument("--update", action="store_true")
    ap.add_argument("--header", default=HEADER)
    ap.add_argument("--bundle-header", default=BUNDLE_HEADER)
    ap.add_argument("--rust", default=RUST)
    ap.add_argument("--arduino", default=ARDUINO)
    ap.add_argument("--arduino-c", default=ARDUINO_C)
    ap.add_argument("--api", default=API)
    args = ap.parse_args(argv)
    try:
        srcs = sources(args)
    except ParseError as e:
        print(f"api_snapshot: {e}")
        return 2
    except (AttributeError, IndexError, ValueError) as e:  # a shape the parser did not foresee: never a silent pass
        print(f"api_snapshot: fonte que a ferramenta não entende ({type(e).__name__}: {e})")
        return 2
    if not (args.check or args.update):
        for what, _, items, _ in srcs:
            sys.stdout.write(photo_text(what, items))
        return 0
    failed = False
    for what, name, items, structs in srcs:
        path = os.path.join(args.api, name)
        if not os.path.exists(path):
            if args.update:
                os.makedirs(args.api, exist_ok=True)
                with open(path, "w", encoding="utf-8", newline="\n") as fh:
                    fh.write(photo_text(what, items))
                print(f"{name}: foto nova, {len(items)} itens")
                continue
            print(f"{name}: sem foto em {args.api}")
            failed = True
            continue
        breaks, adds = compare(read_photo(path), items, structs)
        for b in breaks:
            print(f"{name}: {b}")
        if breaks:
            print(f"{name}: REPROVADO, {len(breaks)} quebra(s) da API v1 congelada: uma quebra pede a v2 (README, "
                  f"\"Frozen v1 API\")")
            failed = True
            continue
        if args.update:
            with open(path, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(photo_text(what, items))
            print(f"{name}: foto atualizada, {len(adds)} adição(ões) registrada(s)")
            continue
        for a in adds:
            print(f"{name}: adição: {a}")
        tail = f"; {len(adds)} adição(ões) ainda fora da foto (--update as registra)" if adds else ""
        print(f"{name}: confere com a API v1 congelada{tail}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

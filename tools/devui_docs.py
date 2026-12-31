#!/usr/bin/env python3
"""The SDK's documentation, built from this repository (F2 T12.4, scope §12.8), with Python's standard library only.

    python tools/devui_docs.py                 writes the generated pages of docs/ (below)
    python tools/devui_docs.py --check         exit 1 when a generated page is not what the sources give now, a public
                                               symbol has no documentation, a link or an anchor of the pages is
                                               broken, or a guide's numbered steps skip one or cite one it does not
                                               have (step_problems); nothing is written
    python tools/devui_docs.py --site DIR      the static site in DIR (it checks first, and writes nothing on a failure)
    --root DIR                                 another copy of the repository (the tests' controls)

Generated, committed, and checked to be up to date (the API and its documentation change in the same commit):
    docs/referencia/devui-h.md   the C API, from the comments of ports/esp-idf/devui/include/devui.h
    docs/referencia/rust.md      the Rust binding, from the /// of bindings/rust/devui/src/lib.rs
    docs/exemplos.md             the examples of examples/ and arduino/examples/, from their README.md (or, for an
                                 Arduino sketch without one, the ESP-IDF twin's, or the .ino's opening comment)
The reference keeps the comments' English (the API reference is in English, D2, §12.8); the guides are pt-BR (D23).

Written by hand: docs/quickstart.md, docs/confirmacao.md, docs/ui-na-csp.md, docs/aparencia.md, docs/rota.md, docs/compatibilidade.md, docs/limites.md,
docs/changelog.md, docs/migracao-da-tabela.md, docs/banco-de-dados.md, docs/preferencias.md, docs/modo-local.md,
docs/arduino.md, docs/cli.md, docs/sdk-de-computador.md, docs/esquema.md, docs/exemplo-led.md, docs/formato-1.md, docs/esp8266.md, docs/api-de-dispositivos.md, docs/ota.md and the examples'
README.md; the guides of EN_TITLES have their English version in docs/en/ (below), whose links are written from docs/, as the site renders them. The site puts them all
under DIR/pt-BR/<major>.<minor>/ (one tree per version of the SDK, the language in the path: DP6, docs.thingface.com),
each example with its README and its source, and DIR/index.html points to the current tree. A link to a file of the
repository outside the site goes to it on GitHub (the tree of SOURCE_REF).

The rule of documentation: every public symbol of devui.h (function, macro, type, member of an enum or of a struct)
has a comment of its own, above it or after it on the same line; a run of members or macros with no blank line
between them shares the comment above its first one. NO_DOC_HERE lists the few that are documented elsewhere, each
with where; a new symbol is never in it. In lib.rs every `pub` item and every `pub fn` of an inherent impl has a ///.

Exit 0 when everything holds; 1 with what failed; 2 on a usage error."""

import argparse
import hashlib
import html
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HEADER = "ports/esp-idf/devui/include/devui.h"
RUST = "bindings/rust/devui/src/lib.rs"
VERSION_H = "core/include/devui/devui_version.h"
REPO_URL = "https://github.com/thingface-com/thingface-sdk"
SOURCE_REF = "main"  # the site's links to files of the repository (a release's tree will name its tag)
LANG = "pt-BR"
GENERATED = "<!-- Gerado por tools/devui_docs.py a partir de {src}: não edite à mão; rode o script. -->"


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()

# Symbols of devui.h documented elsewhere in it, not by a comment of their own: frozen (scope §6.3, D21), and each says
# where. A symbol not here with no comment fails the check.
NO_DOC_HERE = {
    "devui_err_t": "the header's opening comment, \"Errors (devui_err_t is esp_err_t)\", and its table",
    "devui_event_t.type": "the enum devui_event_type_t, whose members say which fields each event fills",
    "devui_event_t.session": "the events of a tab (SESSION_OPEN, SESSION_CLOSE): its session, as devui_msg_t.session",
    "devui_msg_t.data": "the struct's comment: the message's bytes, valid during the callback only",
    "devui_msg_t.len": "the struct's comment: the length of data",
    "devui_session_info_t": "function 7, devui_session_info",
    "devui_session_info_t.open": "function 7, devui_session_info: whether the session is open",
    "devui_session_info_t.role": "function 7, devui_session_info, and devui_event_t.role (D19)",
    "devui_status_t": "function 8, devui_status",
    "DEVUI_STATUS_STOPPED": "function 8, devui_status: stopped",
    "DEVUI_STATUS_ONLINE": "function 8, devui_status: online",
    "DEVUI_OFFLINE_UNKNOWN": "the enum's comment: no cause seen",
    "devui_config_t": "function 1, devui_start, and the comment of each member",
}

# ---------------------------------------------------------------------------------------------------------------------
# devui.h


class Sym:
    def __init__(self, kind, name, decl, doc, line, cond=None):
        self.kind, self.name, self.decl, self.doc, self.line, self.cond = kind, name, decl, doc, line, cond
        self.members = []  # (name, type or value, doc, line)
        self.variants = []  # DEVUI_CONFIG_DEFAULT's: (condition, decl, doc)


def comment_text(lines):
    """The text of a C comment (its lines, /* */ and the leading * taken off), with its line structure."""
    out = []
    for i, ln in enumerate(lines):
        s = ln.strip()
        if i == 0:
            s = s[s.index("/*") + 2:]
        if s.endswith("*/"):
            s = s[:-2]
        if i > 0 and s.startswith("*"):
            s = s[1:]
        out.append(s.rstrip())
    while out and not out[0].strip():
        out.pop(0)
    while out and not out[-1].strip():
        out.pop()
    if out:  # the first line has no space after /*'s; the others one after the *
        out = [out[0].strip()] + [x[1:] if x.startswith(" ") else x for x in out[1:]]
    return "\n".join(out)


def take_comment(lines, i):
    """The comment that starts at lines[i] (at /*): (its text, the index of its last line)."""
    j = i
    while "*/" not in lines[j][lines[j].index("/*") + 2 if j == i else 0:]:
        j += 1
    return comment_text(lines[i:j + 1]), j


def split_trailing(line):
    """(code, comment that starts on this line or None)."""
    k = line.find("/*")
    return (line, None) if k < 0 else (line[:k].rstrip(), line[k:])


def parse_header(text):
    """(the opening comment, [Sym]) of devui.h, in the header's order; NO_DOC_HERE is applied by header_problems."""
    lines = text.split("\n")
    syms, overview = [], None
    pending, pending_end = None, -2  # the last comment and the index of its last line
    conds = []
    group = None  # the doc a run of #defines shares: the comment above its first one
    i = 0
    while i < len(lines):
        raw = lines[i]
        s = raw.strip()
        if not s:
            group = None
            i += 1
            continue
        if s.startswith("/*"):
            doc, j = take_comment(lines, i)
            if overview is None:
                overview = doc
                pending_end = -2
            else:
                pending, pending_end = doc, j
            group = None
            i = j + 1
            continue
        above = pending if pending_end == i - 1 else None
        if s.startswith("#ifdef __cplusplus"):
            while not lines[i].strip().startswith("#endif"):
                i += 1
            i += 1
            continue
        if s.startswith("#") and not s.startswith(("#define", "#include")):
            group = None  # a run of #defines never crosses a conditional
        if re.match(r"#\s*(if|ifdef|ifndef)\b", s):  # each level: the conditions of its branches so far
            conds.append([s.split(None, 1)[1]])
            i += 1
            continue
        if re.match(r"#\s*elif\b", s):
            conds[-1].append(s.split(None, 1)[1])
            i += 1
            continue
        if re.match(r"#\s*else\b", s):
            conds[-1].append(" && ".join(f"!({c})" for c in conds[-1]))
            i += 1
            continue
        if re.match(r"#\s*endif\b", s):
            conds.pop()
            i += 1
            continue
        if s.startswith("#include") or s in ("extern \"C\" {", "}"):
            i += 1
            continue
        cond = " && ".join(c[-1] for c in conds if c[-1] != "DEVUI_H") or None
        if s.startswith("#define"):
            code, trail = split_trailing(raw)
            j = i
            if trail is not None:
                while "*/" not in lines[j][(lines[j].index("/*") + 2) if j == i else 0:]:
                    j += 1
                trail = comment_text([trail] + lines[i + 1:j + 1])
            m = re.match(r"#define\s+(\w+(?:\([^)]*\))?)\s*(.*)$", code.strip())
            if m.group(1) == "DEVUI_H":
                i = j + 1
                continue
            name = m.group(1).split("(")[0]
            doc = trail or above or group
            if trail is None and above is not None:
                group = above
            elif trail is not None:
                group = None
            decl = "#define " + m.group(1) + (" " + m.group(2) if m.group(2) else "")
            same = next((x for x in syms if x.name == name and x.kind == "macro"), None)
            if same is not None:  # DEVUI_CONFIG_DEFAULT(): one per build profile
                same.variants.append((cond, decl, doc))
            else:
                sym = Sym("macro", name, decl, doc, i + 1, cond)
                sym.variants.append((cond, decl, doc))
                syms.append(sym)
            i = j + 1
            continue
        group = None
        if s.startswith("typedef") and ("{" in s):
            kind = "struct" if "struct" in s.split("{")[0] else "enum"
            j = i + 1
            body = []
            while not lines[j].strip().startswith("}"):
                body.append((j, lines[j]))
                j += 1
            name = re.match(r"\}\s*(\w+)\s*;", lines[j].strip()).group(1)
            sym = Sym(kind, name, f"typedef {kind} {{ ... }} {name};", above, i + 1, cond)
            parse_members(sym, body)
            syms.append(sym)
            i = j + 1
            continue
        # a typedef or a prototype, up to its ;
        j, code = i, ""
        while True:
            c, trail = split_trailing(lines[j])
            code += " " + c.strip()
            if ";" in c:
                break
            j += 1
        code = re.sub(r"\s+", " ", code).strip()
        if code.startswith("typedef"):
            name = re.match(r"typedef .*?(\w+)\s*;$", code).group(1)
            syms.append(Sym("typedef", name, code, above, i + 1, cond))
        else:
            m = re.match(r"^([\w\s\*]+?)\b(\w+)\s*\(", code)
            if m is None:
                raise ValueError(f"{HEADER}:{i + 1}: declaração não reconhecida: {code}")
            syms.append(Sym("function", m.group(2), code, above, i + 1, cond))
        i = j + 1
    return overview or "", syms


def parse_members(sym, body):
    """The members of a struct or an enum: (name, type or value, doc, line). A comment line inside the body documents
    the run of members below it, up to a blank line or another comment; a trailing comment documents its own member
    only, and the run above it goes on."""
    run = None
    k = 0
    value = -1
    while k < len(body):
        j, raw = body[k]
        s = raw.strip()
        if not s:
            run = None
            k += 1
            continue
        if s.startswith("/*"):
            text_lines = [raw]
            while "*/" not in body[k][1]:
                k += 1
                text_lines.append(body[k][1])
            run = comment_text(text_lines)
            k += 1
            continue
        code, trail = split_trailing(raw)
        if trail is not None:
            t_lines = [trail]
            while "*/" not in body[k][1][(body[k][1].index("/*") + 2) if body[k][1] is raw else 0:]:
                k += 1
                t_lines.append(body[k][1])
            trail = comment_text(t_lines)
        code = code.strip()
        if sym.kind == "enum":
            m = re.match(r"(\w+)\s*(?:=\s*([^,]+))?,?$", code)
            value = int(m.group(2), 0) if m.group(2) else value + 1
            sym.members.append((m.group(1), str(value), trail or run, j + 1))
        else:
            m = re.match(r"(.*?)\(\s*\*\s*(\w+)\s*\)\s*(\(.*\))\s*;$", code)
            if m:
                sym.members.append((m.group(2), f"{m.group(1).strip()} (*){m.group(3)}", trail or run, j + 1))
            else:
                m = re.match(r"(.*?)(\w+)\s*(\[\s*\w+\s*\])?\s*;$", code)  # an array field keeps its size
                sym.members.append((m.group(2), (m.group(1).strip() + " " + (m.group(3) or "")).strip(),
                                    trail or run, j + 1))
        k += 1


def header_problems(syms):
    out = []
    for s in syms:
        if not s.doc and s.name not in NO_DOC_HERE:
            out.append(f"{HEADER}:{s.line}: {s.name} sem documentação (um comentário acima ou na mesma linha)")
        for name, _t, doc, line in s.members:
            key = name if s.kind == "enum" else f"{s.name}.{name}"
            if not doc and key not in NO_DOC_HERE:
                out.append(f"{HEADER}:{line}: {key} sem documentação (um comentário acima ou na mesma linha)")
    names = {s.name for s in syms} | {m[0] for s in syms if s.kind == "enum" for m in s.members} | \
            {f"{s.name}.{m[0]}" for s in syms if s.kind == "struct" for m in s.members}
    for k in NO_DOC_HERE:
        if k not in names:
            out.append(f"tools/devui_docs.py: NO_DOC_HERE cita {k}, que não existe mais em {HEADER}: tire-o de lá")
    return out


# ---------------------------------------------------------------------------------------------------------------------
# lib.rs

STRIP_RS = re.compile(r'"(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)\'')


def rs_code(line):
    """A line of Rust without its strings, chars and // comment (strings first: a // inside one is no comment)."""
    return STRIP_RS.sub('""', line).split("//", 1)[0].rstrip()


class RsItem:
    def __init__(self, kind, name, sig, doc, line, owner=None):
        self.kind, self.name, self.sig, self.doc, self.line, self.owner = kind, name, sig, doc, line, owner
        self.members = []  # fields or variants: (name, sig, doc)


def parse_rust(text):
    """(the crate's //! text, [RsItem]): the pub items at the top, the pub fns of inherent impls, with their ///."""
    lines = text.split("\n")
    crate = "\n".join(ln[4:] if ln.startswith("//! ") else ln[3:] for ln in lines if ln.startswith("//!"))
    items, doc = [], []
    stack = []  # (kind, item or owner name, depth at open)
    depth = 0
    i = 0
    while i < len(lines):
        raw = lines[i]
        s = raw.strip()
        if s.startswith("///"):
            doc.append(s[4:] if s.startswith("/// ") else s[3:])
            i += 1
            continue
        if s.startswith("#[") or s.startswith("//"):
            i += 1
            continue
        code = rs_code(raw)
        top = stack[-1] if stack else None
        here = top[0] if top else None
        item_doc, doc = "\n".join(doc), []
        if here in (None, "impl") and re.match(r"\s*pub\s+(const|fn|struct|enum|type|static|trait|mod|use)\b", raw):
            kind = re.match(r"\s*pub\s+(\w+)", raw).group(1)
            sig, j = s, i
            if kind == "fn":  # up to the body's { (or a ;)
                while not re.search(r"[{;]\s*$", rs_code(lines[j])):
                    j += 1
                    sig += " " + lines[j].strip()
                sig = re.sub(r"\s*\{\s*$", "", sig)
            elif kind in ("struct", "enum", "trait"):
                sig = re.sub(r"\s*\{\s*$", "", sig)
            else:
                while not sig.rstrip().endswith(";"):
                    j += 1
                    sig += " " + lines[j].strip()
            name = re.match(r"\s*pub\s+\w+\s+(\w+)", raw)
            name = name.group(1) if name else s
            if kind not in ("mod", "use"):
                items.append(RsItem("method" if here == "impl" else kind, name, sig, item_doc, i + 1,
                                    top[1] if here == "impl" else None))
            # the braces of the lines it took
            for k in range(i, j + 1):
                c = rs_code(lines[k])
                opens, closes = c.count("{"), c.count("}")
                for _ in range(opens):
                    stack.append((kind if kind in ("struct", "enum") else "body", items[-1] if kind in (
                        "struct", "enum") else None, depth))
                    depth += 1
                for _ in range(closes):
                    depth -= 1
                    stack.pop()
            i = j + 1
            continue
        if here in ("struct", "enum") and depth == top[2] + 1 and s and s != "}":
            m = re.match(r"pub\s+(\w+)\s*:\s*(.+?),?$", s) if here == "struct" else re.match(r"(\w+)(.*?),?$", s)
            if m:
                top[1].members.append((m.group(1), s.rstrip(","), item_doc))
        m = re.match(r"\s*impl\b(?:<[^>]*>)?\s+(.+?)\s*\{\s*$", code) if here is None else None
        opens, closes = code.count("{"), code.count("}")
        for n in range(opens):
            if n == 0 and m is not None:
                target = m.group(1)
                stack.append(("impl" if " for " not in target else "body",
                              re.match(r"(\w+)", target).group(1), depth))
            else:
                stack.append(("body", None, depth))
            depth += 1
        for _ in range(closes):
            depth -= 1
            stack.pop()
        i += 1
    return crate, items


def rust_problems(items):
    return [f"{RUST}:{it.line}: {it.name} sem /// (todo item pub tem documentação)" for it in items if not it.doc]


# ---------------------------------------------------------------------------------------------------------------------
# Markdown of the reference

def md_escape(text):
    """A comment's prose as Markdown text: the characters that would turn into markup escaped (an underscore inside a
    word, as in devui_send, is no markup). A rustdoc link, [`Error`], becomes its code; a code span stays as it is."""
    text = re.sub(r"\[(`[^`]+`)\](?!\()", r"\1", text)
    parts = re.split(r"(`[^`]*`)", text)
    return "".join(p if i % 2 else re.sub(r"([\\*<\[\]|])", r"\\\1", p) for i, p in enumerate(parts))


def doc_md(text):
    """A comment as Markdown: paragraphs joined, the indented runs (tables, lists of the comment) as preformatted."""
    out, para, pre = [], [], []

    def flush():
        if para:
            out.append(md_escape(" ".join(x.strip() for x in para)))
            para.clear()
        if pre:
            out.append("```text\n" + "\n".join(pre) + "\n```")
            pre.clear()

    for ln in text.split("\n"):
        if not ln.strip():
            flush()
        elif ln.startswith("  ") or (pre and ln.startswith(" ")):
            if para:
                flush()
            pre.append(ln)
        else:
            if pre:
                flush()
            para.append(ln)
    flush()
    return "\n\n".join(out)


SAME = "(o mesmo comentário da linha de cima)"


def cell(text):
    return md_escape(" ".join((text or "").split())) or "—"


def header_md(overview, syms):
    out = [GENERATED.format(src=f"`{HEADER}`"), "", "# Referência da API em C (`devui.h`)", "",
           "A API pública do SDK no ESP-IDF e no Arduino (a casca `DevUI` chama estas funções, com os mesmos erros). "
           "O texto de cada símbolo é o comentário dele no cabeçalho, em inglês, como o código; os guias e os "
           "exemplos estão em português.", "",
           "- [Visão geral](#visão-geral)", "- [Funções](#funções)", "- [Tipos](#tipos)", "- [Macros](#macros)", "",
           "## Visão geral", "", doc_md(overview), "", "## Funções", ""]
    for s in (x for x in syms if x.kind == "function"):
        doc = s.doc or ""
        num = re.match(r"(\d+)\.\s+", doc)
        title = f"{num.group(1)}. `{s.name}`" if num else f"`{s.name}`"
        if num:
            doc = doc[num.end():]
        out += [f"### {title}", "", "```c", s.decl, "```", ""]
        if s.cond:
            out += [f"Só com `{s.cond}`.", ""]
        out += [doc_md(doc) if doc else f"Documentado em: {md_escape(NO_DOC_HERE.get(s.name, ''))}.", ""]
    out += ["## Tipos", ""]
    for s in (x for x in syms if x.kind in ("typedef", "struct", "enum")):
        out += [f"### `{s.name}`", "", "```c", s.decl, "```", ""]
        out += [doc_md(s.doc) if s.doc else f"Documentado em: {md_escape(NO_DOC_HERE.get(s.name, ''))}.", ""]
        if s.kind == "struct":
            out += ["| Campo | Tipo | Descrição |", "|---|---|---|"]
            prev = None
            for name, ty, doc, _line in s.members:
                text = doc or NO_DOC_HERE.get(f"{s.name}.{name}")
                out.append(f"| `{name}` | `{ty}` | {SAME if text == prev else cell(text)} |")
                prev = text
            out.append("")
        elif s.kind == "enum":
            out += ["| Nome | Valor | Descrição |", "|---|---|---|"]
            prev = None
            for name, value, doc, _line in s.members:
                text = doc or NO_DOC_HERE.get(name)
                out.append(f"| `{name}` | {value} | {SAME if text == prev else cell(text)} |")
                prev = text
            out.append("")
    out += ["## Macros", ""]
    for s in (x for x in syms if x.kind == "macro"):
        out += [f"### `{s.name}`", ""]
        for cond, decl, doc in s.variants:
            out += ["```c", decl, "```", ""]
            if cond:
                out += [f"Com `{cond}`.", ""]
            if doc:
                out += [doc_md(doc), ""]
    return "\n".join(out).rstrip() + "\n"


def rust_md(crate, items):
    out = [GENERATED.format(src=f"`{RUST}`"), "", "# Referência do binding Rust (`devui`)", "",
           "O binding para Rust no ESP-IDF (`bindings/rust/devui`): uma camada fina e segura sobre as funções do "
           "`devui.h` (a [referência em C](devui-h.md)); o que ele ainda não cobre está na abertura do crate, logo "
           "abaixo. O texto de cada item é o `///` dele, em inglês, como o código.", "", "## O crate", "", doc_md(crate.replace("\n\n", "\n \n")), ""]
    sections = [("Constantes", ("const", "static")), ("Tipos", ("struct", "enum", "type", "trait")),
                ("Funções", ("fn",))]
    methods = {}
    for it in items:
        if it.kind == "method":
            methods.setdefault(it.owner, []).append(it)
    for title, kinds in sections:
        out += [f"## {title}", ""]
        for it in (x for x in items if x.kind in kinds):
            out += [f"### `{it.name}`", "", "```rust", it.sig, "```", "", doc_md(it.doc), ""]
            if it.members:
                head = "Campo" if it.kind == "struct" else "Variante"
                out += [f"| {head} | Descrição |", "|---|---|"]
                for _name, sig, doc in it.members:
                    esc = sig.replace("|", "\\|")
                    out.append(f"| `{esc}` | {cell(doc)} |")
                out.append("")
            for m in methods.get(it.name, []):
                out += [f"#### `{it.name}::{m.name}`", "", "```rust", m.sig, "```", "", doc_md(m.doc), ""]
    return "\n".join(out).rstrip() + "\n"


# ---------------------------------------------------------------------------------------------------------------------
# The examples

def first_paragraph(md):
    """(title, the first paragraph) of a README.md."""
    title, para, seen_title = None, [], False
    for ln in md.split("\n"):
        if ln.startswith("# ") and not seen_title:
            title, seen_title = ln[2:].strip(), True
            continue
        if not ln.strip():
            if para:
                break
            continue
        if ln.startswith(("#", "|", "```", "- ", "> ")):
            if para:
                break
            continue
        para.append(ln.strip())
    return title, " ".join(para)


def ino_summary(path):
    """The first sentence of a sketch's opening // comment, or None."""
    lines = []
    for ln in read(path).split("\n"):
        if not ln.startswith("//"):
            break
        lines.append(ln[2:].strip())
    text = " ".join(lines).strip()
    return re.split(r"(?<=[.:])\s", text, maxsplit=1)[0] if text else None


def page_title(path):
    m = re.search(r"<title>(.*?)</title>", read(path), re.S)
    return m.group(1).strip() if m else None


def examples(root):
    """[(name, title, summary, idf dir or None, arduino dir or None)], the ESP-IDF ones first, by name."""
    out = []
    ex = os.path.join(root, "examples")
    ard = os.path.join(root, "arduino", "examples")
    ard_names = {n.lower(): n for n in os.listdir(ard)} if os.path.isdir(ard) else {}
    for n in sorted(os.listdir(ex)):
        readme = os.path.join(ex, n, "README.md")
        if not os.path.isfile(readme):
            continue
        title, summary = first_paragraph(read(readme))
        twin = ard_names.pop(n.replace("-", ""), None)
        out.append((n, title or n, summary, f"examples/{n}", f"arduino/examples/{twin}" if twin else None))
    for n in sorted(ard_names.values()):
        sketch = os.path.join(ard, n, n + ".ino")
        readme = os.path.join(ard, n, "README.md")
        if os.path.isfile(readme):
            title, summary = first_paragraph(read(readme))
        else:
            web = os.path.join(ard, n, "web", "index.html")
            title = page_title(web) if os.path.isfile(web) else n
            summary = ino_summary(sketch) if os.path.isfile(sketch) else None
        out.append((n, title or n, summary or "", None, f"arduino/examples/{n}"))
    return out


def examples_md(root):
    out = [GENERATED.format(src="`examples/*/README.md` e `arduino/examples/`"), "", "# Exemplos", "",
           "Cada exemplo compila no ESP-IDF 5.5.5 (`idf.py`, a partir da pasta dele) ou no Arduino (a biblioteca "
           "`ThingFace`, core 3.3); o do computador, no Linux e no Windows; os das rotas e dos recursos do celular são só a página, e rodam no simulador. O que cada um faz, como compilar e o que olhar na placa estão no `README.md` "
           "dele. O exemplo do [esquema](esquema.md) é a Casa, que existe também em Rust. Os exemplos da F2 (Olá, Formulário e Painel ao vivo) existem nos dois, com a mesma página e as "
           "mesmas mensagens.", "", "| Exemplo | ESP-IDF | Arduino | O que mostra |", "|---|---|---|---|"]
    for _n, title, summary, idf, ard in examples(root):
        idf_cell = f"[`{idf}`](../{idf}/README.md)" if idf else "—"
        ard_cell = f"[`{ard}`](../{ard}/{os.path.basename(ard)}.ino)" if ard else "—"
        out.append(f"| {md_escape(title)} | {idf_cell} | {ard_cell} | {cell(short(summary))} |")
    return "\n".join(out) + "\n"


def short(text, size=240):
    """A summary for the table: the links of the README as their text (their paths are the README's), cut after the
    first sentence that ends past size characters."""
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", text)
    m = re.search(r"(?<=[.:;])\s", text[size:])
    return text if m is None else text[:size + m.start()].rstrip(":;") + " (…)"


# ---------------------------------------------------------------------------------------------------------------------
# Markdown to HTML (the subset the pages use) and the links

def slug(text, seen):
    """GitHub's anchor of a heading: lower case, the punctuation out (letters with accents stay), spaces to -."""
    s = re.sub(r"[^\w\- ]", "", text.strip().lower()).replace(" ", "-")
    n = seen.get(s, 0)
    seen[s] = n + 1
    return s if n == 0 else f"{s}-{n}"


def strip_inline(text):
    """A heading's text as GitHub reads it for the anchor: the markup of links and code out."""
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", text)
    return re.sub(r"\\(.)", r"\1", text.replace("`", "").replace("**", ""))


def anchors_of(md):
    seen, out, fence = {}, set(), False
    for ln in md.split("\n"):
        if ln.startswith("```"):
            fence = not fence
        elif not fence and re.match(r"#{1,6} ", ln):
            out.add(slug(strip_inline(ln.lstrip("#").strip()), seen))
    return out


LINK = re.compile(r"(?<!\\)\[((?:[^\]\\]|\\.)*)\]\(([^)\s]+)\)")


def inline(text, link):
    """Inline Markdown to HTML: `code`, **bold**, [text](url) (url through link()), <https://...>, the escapes."""
    out, pos = [], 0
    for m in re.finditer(r"`([^`]+)`|(?<!\\)\[((?:[^\]\\]|\\.)*)\]\(([^)\s]+)\)|<(https?://[^>\s]+)>", text):
        out.append(prose(text[pos:m.start()]))
        if m.group(1) is not None:
            out.append(f"<code>{html.escape(m.group(1))}</code>")
        elif m.group(2) is not None:
            out.append(f'<a href="{html.escape(link(m.group(3)))}">{inline(m.group(2), link)}</a>')
        else:
            out.append(f'<a href="{html.escape(m.group(4))}">{html.escape(m.group(4))}</a>')
        pos = m.end()
    out.append(prose(text[pos:]))
    return "".join(out)


def prose(text):
    """Plain text as HTML: escaped, **bold**, and the backslash escapes of Markdown resolved (\\< is \\&lt; by then)."""
    text = html.escape(text, quote=False)
    text = re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", text)
    return re.sub(r"\\([\\*_\[\]|`#.&-])", r"\1", text)


def table_row(ln):
    cells = re.split(r"(?<!\\)\|", ln.strip().strip("|"))
    return [c.strip().replace("\\|", "|") for c in cells]


def md_html(md, link):
    """The Markdown of the pages as HTML: headings with GitHub's anchors, paragraphs, fenced code, tables, lists (nested
    by indentation), block quotes and inline markup. Raw HTML is escaped, never passed on."""
    lines = md.split("\n")
    out, seen, i = [], {}, 0
    while i < len(lines):
        ln = lines[i]
        if ln.startswith("<!--"):
            i += 1
            continue
        if ln.startswith("```"):
            lang = ln[3:].strip()
            j = i + 1
            while j < len(lines) and not lines[j].startswith("```"):
                j += 1
            code = html.escape("\n".join(lines[i + 1:j]))
            cls = f' class="language-{lang}"' if lang else ""
            out.append(f"<pre><code{cls}>{code}</code></pre>")
            i = j + 1
            continue
        m = re.match(r"(#{1,6}) (.*)$", ln)
        if m:
            n, text = len(m.group(1)), m.group(2).strip()
            out.append(f'<h{n} id="{html.escape(slug(strip_inline(text), seen))}">{inline(text, link)}</h{n}>')
            i += 1
            continue
        if ln.startswith("|") and i + 1 < len(lines) and re.match(r"\|[\s:|-]+\|?\s*$", lines[i + 1]):
            head = table_row(ln)
            rows = []
            j = i + 2
            while j < len(lines) and lines[j].startswith("|"):
                rows.append(table_row(lines[j]))
                j += 1
            out.append("<table><thead><tr>" + "".join(f"<th>{inline(c, link)}</th>" for c in head) +
                       "</tr></thead><tbody>" + "".join("<tr>" + "".join(f"<td>{inline(c, link)}</td>" for c in r) +
                                                        "</tr>" for r in rows) + "</tbody></table>")
            i = j
            continue
        if ln.startswith(">"):
            j = i
            quote = []
            while j < len(lines) and lines[j].startswith(">"):
                quote.append(lines[j][1:].lstrip())
                j += 1
            out.append("<blockquote>" + md_html("\n".join(quote), link) + "</blockquote>")
            i = j
            continue
        if re.match(r"(- |\d+\. )", ln):
            j, html_list = list_html(lines, i, link)
            out.append(html_list)
            i = j
            continue
        if not ln.strip():
            i += 1
            continue
        para = []
        while i < len(lines) and lines[i].strip() and not re.match(r"(#{1,6} |```|\||>|- |\d+\. )", lines[i]):
            para.append(lines[i].strip())
            i += 1
        out.append(f"<p>{inline(' '.join(para), link)}</p>")
    return "\n".join(out)


def list_html(lines, i, link):
    """A list at lines[i]: (the index after it, its HTML). An item holds the lines indented as deep as its text (the
    marker's width), a blank line included when the next line is that deep; that block is rendered as a page of its
    own (paragraphs, tables, code, a nested list), and an item of a single paragraph goes without the <p>."""
    first = re.match(r"( *)(- |\d+\. )", lines[i])
    indent, ordered = len(first.group(1)), first.group(2)[0].isdigit()
    items = []
    while i < len(lines):
        m = re.match(r"( *)(- |\d+\. )(.*)$", lines[i])
        if not m or len(m.group(1)) != indent or m.group(2)[0].isdigit() != ordered:
            break
        content = indent + len(m.group(2))
        block = [m.group(3)]
        i += 1
        while i < len(lines):
            ln = lines[i]
            if not ln.strip():
                k = i
                while k < len(lines) and not lines[k].strip():
                    k += 1
                if k < len(lines) and len(lines[k]) - len(lines[k].lstrip()) >= content:
                    block += [""] * (k - i)
                    i = k
                    continue
                break
            lead = len(ln) - len(ln.lstrip())
            if lead <= indent:
                break
            block.append(ln[min(lead, content):])
            i += 1
        inner = md_html("\n".join(block), link)
        if inner.startswith("<p>") and inner.endswith("</p>") and inner.count("<p>") == 1:
            inner = inner[3:-4]
        items.append(f"<li>{inner}</li>")
        k = i
        while k < len(lines) and not lines[k].strip():
            k += 1
        if k > i and k < len(lines) and re.match(r" {%d}(- |\d+\. )" % indent, lines[k]):
            i = k  # a blank line between two items of this list
    tag = "ol" if ordered else "ul"
    return i, f"<{tag}>" + "".join(items) + f"</{tag}>"


def md_links(md):
    """[(line, target)] of the Markdown links of a page, the ones inside code left out."""
    out, fence = [], False
    for n, ln in enumerate(md.split("\n"), 1):
        if ln.lstrip().startswith("```"):
            fence = not fence
            continue
        if fence:
            continue
        for m in LINK.finditer(re.sub(r"`[^`]*`", "", ln)):
            out.append((n, m.group(2)))
    return out


# ---------------------------------------------------------------------------------------------------------------------
# The pages and the site

def version(root):
    text = read(os.path.join(root, VERSION_H))
    v = [re.search(rf"#define DEVUI_VERSION_{k} (\d+)", text).group(1) for k in ("MAJOR", "MINOR")]
    return ".".join(v)


def generated(root):
    """{path relative to the root: the content it must have}."""
    overview, syms = parse_header(read(os.path.join(root, HEADER)))
    crate, items = parse_rust(read(os.path.join(root, RUST)))
    return {"docs/referencia/devui-h.md": header_md(overview, syms),
            "docs/referencia/rust.md": rust_md(crate, items),
            "docs/exemplos.md": examples_md(root)}


def pages(root):
    """The site's pages: [(source path relative to the root, its page in the tree, its title, its Markdown)]."""
    gen = generated(root)

    def md(path):
        return gen[path] if path in gen else read(os.path.join(root, path))

    out = [("docs/quickstart.md", "quickstart.html", "Do zero ao LED no celular"),
           ("docs/esquema.md", "esquema.html", "O esquema: o que a sua placa tem e o que ela faz"),
           ("docs/exemplo-led.md", "exemplo-led.html", "O exemplo do LED no ESP-IDF, passo a passo"),
           ("docs/confirmacao.md", "confirmacao.html", "Os níveis de confirmação"),
           ("docs/ui-na-csp.md", "ui-na-csp.html", "A interface dentro da CSP"),
           ("docs/aparencia.md", "aparencia.html", "Aparência: as cores do ThingFace na sua interface"),
           ("docs/rota.md", "rota.html", "Rota: o voltar, o endereço e o atalho dentro da sua interface"),
           ("docs/recursos-do-celular.md", "recursos-do-celular.html", "Recursos do celular: avisos, alarmes, localização e Bluetooth"),
           ("docs/compatibilidade.md", "compatibilidade.html", "Compatibilidade: SDK, protocolo e lib"),
           ("docs/limites.md", "limites.html", "Limites e números medidos"),
           ("docs/esp8266.md", "esp8266.html", "O SDK no ESP8266"),
           ("docs/esp32-sem-psram.md", "esp32-sem-psram.html", "ESP32 sem PSRAM no Arduino"),
           ("docs/ota.md", "ota.html", "Atualização remota de firmware (OTA)"),
           ("docs/api-de-dispositivos.md", "api-de-dispositivos.html", "API de dispositivos: acionar uma placa por HTTP"),
           ("docs/changelog.md", "changelog.html", "O que mudou"),
           ("docs/exemplos.md", "exemplos/index.html", "Exemplos"),
           ("docs/referencia/devui-h.md", "referencia/devui-h.html", "Referência da API em C"),
           ("docs/referencia/rust.md", "referencia/rust.html", "Referência do binding Rust"),
           ("docs/migracao-da-tabela.md", "migracao-da-tabela.html", "Migração da tabela de partições"),
           ("docs/banco-de-dados.md", "banco-de-dados.html", "Banco de dados"),
           ("docs/arquivos.md", "arquivos.html", "Arquivos: a placa envia um arquivo para a nuvem"),
           ("docs/preferencias.md", "preferencias.html", "Preferências da conta: fuso e idioma"),
           ("docs/modo-local.md", "modo-local.html", "Modo local: a interface na rede local"),
           ("docs/wifi-pelo-celular.md", "wifi-pelo-celular.html", "Wi-Fi pelo celular"),
           ("docs/requisicoes-pela-nuvem.md", "requisicoes-pela-nuvem.html", "Requisições pela nuvem"),
           ("docs/formato-1.md", "formato-1.html", "O formato 1 e o devui_publish: referência"),
           ("docs/sdk-de-computador.md", "sdk-de-computador.html", "O SDK no computador (Linux e Windows)"),
           ("docs/arduino.md", "arduino.html", "A biblioteca Arduino"),
           ("docs/cli.md", "cli.html", "Referência da CLI")]
    out = [(src, page, title, md(src)) for src, page, title in out]
    for n, title, _summary, idf, ard in examples(root):
        src = f"{idf}/README.md" if idf else f"{ard}/README.md"
        body = md(src) if os.path.isfile(os.path.join(root, src)) else f"# {title}\n"
        out.append((src, f"exemplos/{n}.html", title, body + example_sources(root, idf, ard)))
    return out


# What else is the example's own, besides its main.c and its web/index.html
EXTRA_SOURCES = {"examples/casa": ("examples/casa/main/casa.json", "examples/casa/main/web/index.html",
                                   "examples/casa/main/web/front.js"),
                 "examples/casa-rust": ("examples/casa-rust/src/main.rs", "examples/casa-rust/build.rs", "examples/casa-rust/casa.json")}


def example_sources(root, idf, ard):
    """The example's main source and its page, as they are in the repository (the code the builds compile: F2 T12.4,
    on purpose), with where the whole folder is."""
    where = " e ".join(f"[`{d}`]({REPO_URL}/tree/{SOURCE_REF}/{d})" for d in (idf, ard) if d)
    parts = ["", "## Código", "",
             "O arquivo principal e a página do exemplo, como estão no repositório (é o mesmo código que os builds "
             f"compilam). A pasta inteira, com o resto dos arquivos: {where}.", ""]
    files = []
    if idf:
        main = os.path.join(root, idf, "main")
        files += [f"{idf}/main/{f}" for f in sorted(os.listdir(main)) if f == "main.c"] if os.path.isdir(main) else []
        files += [f for f in (f"{idf}/web/index.html", *EXTRA_SOURCES.get(idf, ())) if os.path.isfile(os.path.join(root, f))]
    if ard:
        files.append(f"{ard}/{os.path.basename(ard)}.ino")
    for f in files:
        lang = {"c": "c", "ino": "cpp", "html": "html", "js": "js", "json": "json", "rs": "rust"}.get(f.rsplit(".", 1)[-1], "")
        code = read(os.path.join(root, f)).rstrip("\n")
        parts += [f"### `{f}`", "", f"```{lang}", code, "```", ""]
    return "\n".join(parts)


def resolve(root, src, target, page_of):
    """Where a link of the page made from src goes: (kind, value) with kind 'page' (a page of the site, value its
    path in the tree, plus the anchor), 'repo' (a file or folder of the repository), 'external' or 'anchor' (on the
    same page); or ('broken', why)."""
    if re.match(r"[a-z]+:", target):
        return "external", target
    path, _, frag = target.partition("#")
    if not path:
        return "anchor", frag
    full = os.path.normpath(os.path.join(os.path.dirname(src), path)).replace(os.sep, "/")
    if full.startswith("../") or full == "..":
        return "broken", f"sai do repositório: {target}"
    if full in page_of:
        return "page", (page_of[full], frag)
    if os.path.isdir(os.path.join(root, full)):  # a folder: its page when its README is one, else GitHub's tree
        readme = full + "/README.md"
        return ("page", (page_of[readme], frag)) if readme in page_of else ("repo", full)
    if os.path.isfile(os.path.join(root, full)):
        if frag and full.endswith(".md"):
            return "broken", f"âncora #{frag} num arquivo fora do site: {target}"
        return "repo", full
    return "broken", f"não existe: {target}"


def link_problems(root, the_pages, en=()):
    """The broken links and anchors of the pages and of their English versions (en: en_pages(root)). An English page
    links the English version of a page when there is one, else the pt-BR page (as build_en does), and its anchors
    are that page's; an anchor alone (#...) is one of the page itself, in either language."""
    page_of = {src: page for src, page, _t, _md in the_pages}
    src_of = {page: src for src, page, _t, _md in the_pages}
    anchors = {src: anchors_of(md) for src, _p, _t, md in the_pages}
    en_anchors = {src: anchors_of(md) for src, md, _behind in en}
    todo = [(src, src, md, 1, anchors) for src, _p, _t, md in the_pages]
    todo += [(src, en_path(src), md, 2, dict(anchors, **en_anchors)) for src, md, _behind in en]  # below the mark
    out = []
    for src, rel, md, first, have in todo:
        for line, target in md_links(md):
            kind, value = resolve(root, src, target, page_of)
            where = f"{rel}:{line + first - 1}"
            if kind == "broken":
                out.append(f"{where}: link quebrado: {value}")
            elif kind == "anchor" and value not in have[src]:
                out.append(f"{where}: âncora #{value} não existe nesta página")
            elif kind == "page" and value[1]:
                dest = src_of[value[0]]
                if value[1] not in have[dest]:
                    name = en_path(dest) if have is not anchors and dest in en_anchors else dest
                    out.append(f"{where}: âncora #{value[1]} não existe em {name}")
    return out


# The English version of each hand-written guide (F2 T12.5, scope §12.8: a draft, then the maintainer's review):
# docs/en/<the same name>, whose first line names the pt-BR text it was translated from,
# "<!-- pt-BR: <the first 16 hex of its SHA-256> -->". The site puts them under DIR/en/<major>.<minor>/, with the same
# page names; a link to a page with no English version goes to the pt-BR one. When the pt-BR page changes and the
# English one does not, the English page carries the mark that it is behind (the pt-BR is the source): the check only
# says so, it does not fail.
EN = "en"
EN_TITLES = {"docs/quickstart.md": "From zero to the LED on your phone",
             "docs/esquema.md": "The schema: what your board has and what it does",
             "docs/exemplo-led.md": "The LED example on ESP-IDF, step by step",
             "docs/api-de-dispositivos.md": "Device API: driving a board over HTTP",
             "docs/confirmacao.md": "The confirmation levels",
             "docs/ui-na-csp.md": "The interface inside the CSP",
             "docs/aparencia.md": "Appearance: ThingFace's colors in your interface",
             "docs/rota.md": "Route: the back, the address and the shortcut inside your interface",
             "docs/recursos-do-celular.md": "Phone features: notices, alarms, location and Bluetooth",
             "docs/compatibilidade.md": "Compatibility: SDK, protocol and lib",
             "docs/limites.md": "Limits and measured numbers",
             "docs/esp32-sem-psram.md": "ESP32 without PSRAM on Arduino",
             "docs/ota.md": "Remote firmware update (OTA)",
             "docs/changelog.md": "What changed",
             "docs/migracao-da-tabela.md": "Migrating the partition table",
             "docs/banco-de-dados.md": "Database",
             "docs/arquivos.md": "Files: the board sends a file to the cloud",
             "docs/preferencias.md": "The account's preferences: time zone and language",
             "docs/modo-local.md": "Local mode: the interface on the local network",
             "docs/wifi-pelo-celular.md": "Wi-Fi from the phone",
             "docs/requisicoes-pela-nuvem.md": "Requests through the cloud",
             "docs/formato-1.md": "Format 1 and devui_publish: reference",
             "docs/sdk-de-computador.md": "The SDK on a computer (Linux and Windows)",
             "docs/arduino.md": "The Arduino library",
             "docs/cli.md": "CLI reference"}
EN_MARK = re.compile(r"\A<!-- pt-BR: ([0-9a-f]{16}) -->\n")


def en_path(src):
    return "docs/en/" + os.path.basename(src)


def pt_hash(root, src):
    """The first 16 hex of the SHA-256 of a pt-BR page (its lines with LF, as git keeps them)."""
    return hashlib.sha256(read(os.path.join(root, src)).encode("utf-8")).hexdigest()[:16]


def en_pages(root):
    """[(pt-BR source, English Markdown without the mark, behind?)] of the guides with an English version."""
    out = []
    for src in EN_TITLES:
        full = os.path.join(root, en_path(src))
        if not os.path.isfile(full):
            continue
        text = read(full)
        m = EN_MARK.match(text)
        out.append((src, text[m.end():] if m else text, not m or m.group(1) != pt_hash(root, src)))
    return out


def en_problems(root):
    """A guide with no English version, or one with no mark of its pt-BR text."""
    out = []
    for src in EN_TITLES:
        full = os.path.join(root, en_path(src))
        if not os.path.isfile(full):
            out.append(f"{en_path(src)}: falta a versão en de {src} (F2 T12.5)")
        elif not EN_MARK.match(read(full)):
            out.append(f"{en_path(src)}: a primeira linha deve ser <!-- pt-BR: {pt_hash(root, src)} --> "
                       f"(o texto pt-BR de que ela foi traduzida)")
    return out


# The steps of a guide (T12.7, 23/10: the rehearsal's control deleted step 7 of the quickstart, and nothing caught it).
# A heading "## N. ..." is a numbered section; at each level they go 1, 2, 3... with no gap and no repeat, and a text
# that cites "passo N" ("step N" in English; "passos 7 e 8", "passo 8.2") names a section of the page, and N.M the item
# M of its top-level numbered list. Only the pages with numbered sections: elsewhere "passo 7" is another page's.
NUMBERED = re.compile(r"(#{1,6}) (\d+)\. ")
CITE = re.compile(r"\b(?:passos?|steps?)\s+(\d+(?:\.\d+)?(?:(?:\s*,\s*|\s+(?:e|a|ou|and|to|or)\s+)\d+(?:\.\d+)?)*)",
                  re.I)


def step_problems(rel, md, first=1):
    """The problems of a page's steps, as lines; first is the number, in its file, of md's first line."""
    lines = md.split("\n")
    fence, clean = False, []
    heads = []  # (level, number, line)
    items = {}  # section number: the numbers of its top-level list items
    cur, cur_level = None, None
    for n, ln in enumerate(lines, first):
        if ln.lstrip().startswith("```"):
            fence = not fence
            clean.append("")
            continue
        if fence:
            clean.append("")
            continue
        h = NUMBERED.match(ln)
        other = re.match(r"(#{1,6}) ", ln)
        if h:
            heads.append((len(h.group(1)), int(h.group(2)), n))
            cur, cur_level = int(h.group(2)), len(h.group(1))
            items.setdefault(cur, set())
        elif other and cur_level is not None and len(other.group(1)) <= cur_level:
            cur, cur_level = None, None  # a heading of the same level or above ends the numbered section
        elif cur is not None:
            it = re.match(r"(\d+)\. ", ln)
            if it:
                items[cur].add(int(it.group(1)))
        clean.append(re.sub(r"`[^`]*`", lambda m: " " * len(m.group(0)), ln))
    if not heads:
        return []
    out, last = [], {}
    for level, num, n in heads:
        want = last.get(level, 0) + 1
        if num != want:
            out.append(f"{rel}:{n}: a seção numerada {num} vem depois da {want - 1}: a numeração pula ou repete "
                       f"(esperava {want})")
        last = {lv: v for lv, v in last.items() if lv < level}
        last[level] = num
    text = "\n".join(clean)
    for m in CITE.finditer(text):
        line = text.count("\n", 0, m.start()) + first
        for ref in re.findall(r"\d+(?:\.\d+)?", m.group(1)):
            sec, _, item = ref.partition(".")
            if int(sec) not in items:
                out.append(f"{rel}:{line}: cita o passo {ref}, mas a página não tem a seção {sec}")
            elif item and int(item) not in items[int(sec)]:
                out.append(f"{rel}:{line}: cita o passo {ref}, mas a seção {sec} não tem o item {item}")
    return out


def problems(root):
    """Everything that fails the check, as lines."""
    out = []
    _overview, syms = parse_header(read(os.path.join(root, HEADER)))
    out += header_problems(syms)
    out += rust_problems(parse_rust(read(os.path.join(root, RUST)))[1])
    for path, want in generated(root).items():
        full = os.path.join(root, path)
        have = read(full) if os.path.isfile(full) else None  # a checkout with CRLF reads the same
        if have != want:
            out.append(f"{path}: {'falta' if have is None else 'desatualizado'}; rode python tools/devui_docs.py")
    the_pages = pages(root)
    out += link_problems(root, the_pages, en_pages(root))
    gen = generated(root)
    for src, _page, _title, md in the_pages:
        if src not in gen:
            out += step_problems(src, md)
    for src, md, _behind in en_pages(root):
        out += step_problems(en_path(src), md, first=2)  # below the line of the pt-BR mark
    out += en_problems(root)
    return out


CSS = """:root{color-scheme:light dark;--fundo:#fff;--texto:#1d1d1f;--fraco:#5f5f66;--borda:#d8d8dc;--codigo:#f4f4f6;
--link:#1f5fbf}@media (prefers-color-scheme:dark){:root{--fundo:#161618;--texto:#ececf0;--fraco:#a0a0a8;
--borda:#3a3a40;--codigo:#222226;--link:#7aa7ff}}*{box-sizing:border-box}body{margin:0;background:var(--fundo);
color:var(--texto);font:16px/1.55 system-ui,sans-serif}header{border-bottom:1px solid var(--borda);padding:.6rem 16px}
header a{margin-right:1rem}main{max-width:52rem;margin:0 auto;padding:1rem 16px 3rem}a{color:var(--link)}
pre{background:var(--codigo);padding:.75rem;overflow-x:auto;border-radius:6px;font-size:.88rem}
code{font-family:ui-monospace,Consolas,monospace;font-size:.92em}table{border-collapse:collapse;display:block;
overflow-x:auto;margin:1rem 0}th,td{border:1px solid var(--borda);padding:.3rem .5rem;text-align:left;
vertical-align:top}blockquote{margin:1rem 0;padding:.25rem 1rem;border-left:4px solid var(--borda);
color:var(--fraco)}footer{color:var(--fraco);font-size:.85rem;max-width:52rem;margin:0 auto;padding:0 16px 2rem}"""


def page_html(title, body, depth, ver, lang=LANG):
    up = "../" * depth
    if lang == EN:
        pt = up + f"../{LANG}/{ver}/"
        nav = (f'<a href="{up}index.html">Home</a><a href="{up}quickstart.html">Quickstart</a>'
               f'<a href="{pt}exemplos/index.html">Examples (pt-BR)</a><a href="{pt}referencia/devui-h.html">C API</a>'
               f'<a href="{pt}referencia/rust.html">Rust</a>')
        foot = "documentation built from the repository (tools/devui_docs.py), drafted in English from the pt-BR"
    else:
        nav = (f'<a href="{up}index.html">Início</a><a href="{up}quickstart.html">Quickstart</a>'
               f'<a href="{up}exemplos/index.html">Exemplos</a><a href="{up}referencia/devui-h.html">API em C</a>'
               f'<a href="{up}referencia/rust.html">Rust</a>')
        foot = "documentação gerada do repositório (tools/devui_docs.py)"
    return (f'<!doctype html>\n<html lang="{lang}">\n<meta charset="utf-8">\n'
            f'<meta name="viewport" content="width=device-width, initial-scale=1">\n'
            f"<title>{html.escape(title)} · ThingFace SDK {ver}</title>\n"
            f'<link rel="stylesheet" href="{up}estilo.css">\n<header>{nav}</header>\n<main>\n{body}\n</main>\n'
            f"<footer>ThingFace SDK {ver}, {foot}. Apache-2.0.</footer>\n")


def index_md(ver):
    lines = [f"# ThingFace SDK {ver}", "",
             "A documentação do SDK de dispositivo: o firmware traz a própria interface web e abre uma conexão WSS "
             "de saída; a nuvem serve essa interface atrás de um login e repassa as mensagens.", "",
             "- [Do zero ao LED no celular](quickstart.md): o primeiro projeto, no Arduino IDE, no PlatformIO ou no ESP-IDF.",
             "- [O esquema](esquema.md): o que a sua placa tem e o que ela faz, com o código dos dois lados gerado.",
             "- [O exemplo do LED no ESP-IDF](exemplo-led.md): o Wi-Fi pela USB, a interface assinada e a publicação pelo CI.",
             "- [Os níveis de confirmação](confirmacao.md): o que a página sabe em cada forma de mandar.",
             "- [A interface dentro da CSP](ui-na-csp.md): o que a página pode e não pode na origem isolada.",
             "- [Aparência](aparencia.md): as cores do ThingFace, nos temas claro e escuro, para usar na interface.",
             "- [Rota](rota.md): o voltar, o F5, o endereço e o atalho no celular, dentro da interface.",
             "- [Compatibilidade](compatibilidade.md): as versões do SDK, do protocolo e da lib que funcionam juntas.",
             "- [Limites e números medidos](limites.md): o que o protocolo e a nuvem impõem, e o que o SDK custa.",
             "- [O que mudou](changelog.md): as mudanças por versão do SDK.",
             "- [Exemplos](exemplos.md): Olá, Formulário e Painel ao vivo, no ESP-IDF e no Arduino, e os da F0 e "
             "da F1.",
             "- [Referência da API em C](referencia/devui-h.md) (`devui.h`) e "
             "[do binding Rust](referencia/rust.md).",
             "- [Migração da tabela de partições](migracao-da-tabela.md) (de antes de 15/10/2026).", ""]
    return "\n".join(lines)


def build_site(root, out):
    ver = version(root)
    the_pages = pages(root)
    page_of = {src: page for src, page, _t, _md in the_pages}
    tree = os.path.join(out, LANG, ver)
    if os.path.isdir(tree):
        shutil.rmtree(tree)
    os.makedirs(tree)
    index = ("docs/index.md", "index.html", f"ThingFace SDK {ver}", index_md(ver))
    for src, page, title, md in [index] + the_pages:
        depth = page.count("/")

        def link(target, src=src, depth=depth):
            kind, value = resolve(root, src, target, dict(page_of, **{"docs/index.md": "index.html"}))
            if kind == "page":
                return "../" * depth + value[0] + (f"#{value[1]}" if value[1] else "")
            if kind == "repo":
                what = "tree" if os.path.isdir(os.path.join(root, value)) else "blob"
                return f"{REPO_URL}/{what}/{SOURCE_REF}/{value}"
            if kind == "anchor":
                return f"#{value}"
            return target

        path = os.path.join(tree, page)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(page_html(title, md_html(md, link), depth, ver))
    with open(os.path.join(tree, "estilo.css"), "w", encoding="utf-8", newline="\n") as f:
        f.write(CSS + "\n")
    build_en(root, out, ver, page_of)
    with open(os.path.join(out, "index.html"), "w", encoding="utf-8", newline="\n") as f:
        f.write(f'<!doctype html>\n<meta charset="utf-8">\n<meta http-equiv="refresh" content="0; url={LANG}/{ver}/">'
                f'\n<title>ThingFace SDK</title>\n<a href="{LANG}/{ver}/">{LANG}/{ver}</a>\n')
    return tree


def build_en(root, out, ver, page_of):
    """The English tree, DIR/en/<ver>/, beside the pt-BR one (F2 T12.5)."""
    tree = os.path.join(out, EN, ver)
    if os.path.isdir(tree):
        shutil.rmtree(tree)
    os.makedirs(tree)
    have = {page_of[src] for src, _md, _behind in en_pages(root)}
    lines = [f"# ThingFace SDK {ver}", "",
             "The documentation of the device SDK: the firmware carries its own web interface and opens an outgoing "
             "WSS connection; the cloud serves that interface behind a login and relays the messages. Drafted in "
             "English from the pt-BR pages, which are the reference.", ""]
    for src, _md, behind in en_pages(root):
        lines.append(f"- [{EN_TITLES[src]}]({os.path.basename(src)})" + (" (behind its pt-BR page)" if behind else ""))
    entries = [("docs/index.md", "index.html", f"ThingFace SDK {ver}", "\n".join(lines) + "\n", False)]
    entries += [(src, page_of[src], EN_TITLES[src], md, behind) for src, md, behind in en_pages(root)]
    for src, page, title, md, behind in entries:
        depth = page.count("/")
        pt_tree = "../" * (depth + 2) + f"{LANG}/{ver}/"

        def link(target, src=src, depth=depth, pt_tree=pt_tree):
            kind, value = resolve(root, src, target, dict(page_of, **{"docs/index.md": "index.html"}))
            if kind == "page":
                where = ("../" * depth) if value[0] in have or value[0] == "index.html" else pt_tree
                return where + value[0] + (f"#{value[1]}" if value[1] else "")
            if kind == "repo":
                what = "tree" if os.path.isdir(os.path.join(root, value)) else "blob"
                return f"{REPO_URL}/{what}/{SOURCE_REF}/{value}"
            if kind == "anchor":
                return f"#{value}"
            return target

        body = md_html(md, link)
        if behind:
            body = ('<blockquote><p><strong>This page is behind its Portuguese version.</strong> The '
                    f'<a href="{pt_tree}{page}">pt-BR page</a> changed after this translation; until the English one '
                    "is reviewed, the pt-BR page is the reference.</p></blockquote>\n" + body)
        path = os.path.join(tree, page)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(page_html(title, body, depth, ver, EN))
    with open(os.path.join(tree, "estilo.css"), "w", encoding="utf-8", newline="\n") as f:
        f.write(CSS + "\n")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--site")
    ap.add_argument("--root", default=ROOT)
    a = ap.parse_args(argv)
    try:
        sys.stdout.reconfigure(errors="backslashreplace")
    except (AttributeError, ValueError):
        pass
    root = os.path.abspath(a.root)
    try:
        if a.check or a.site:
            bad = problems(root)
            if bad:
                print("devui_docs: a documentação reprovou:")
                print("\n".join(f"  {b}" for b in bad))
                return 1
            behind = [en_path(src) for src, _md, b in en_pages(root) if b]
            if behind:
                print("devui_docs: aviso: páginas en atrás da pt-BR (a marca aparece no site): " + ", ".join(behind))
            if a.site:
                print(f"devui_docs: site em {build_site(root, a.site)}")
            else:
                print("devui_docs: em dia (referência, exemplos e links)")
            return 0
        _overview, syms = parse_header(read(os.path.join(root, HEADER)))
        undocumented = header_problems(syms) + rust_problems(
            parse_rust(read(os.path.join(root, RUST)))[1])
        for path, text in generated(root).items():
            full = os.path.join(root, path)
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
            print(f"devui_docs: {path}")
        if undocumented:
            print("devui_docs: símbolos sem documentação (o --check reprova):")
            print("\n".join(f"  {b}" for b in undocumented))
            return 1
        return 0
    except (OSError, ValueError, AttributeError, IndexError, StopIteration, KeyError) as e:
        print(f"devui_docs: {type(e).__name__}: {e}")
        return 1


if __name__ == "__main__":
    sys.exit(main())

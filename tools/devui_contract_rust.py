#!/usr/bin/env python3
"""The board's code of a schema in Rust, casa.rs (thingface-hub docs/protocol/contrato-2.md), over the module `thing` of the
crates in bindings/rust. It is the module behind `devui schema gen --rust`, and what the build.rs of a program runs, by
bindings/rust/devui-build:

    python devui_contract_rust.py <schema.json> <out.rs, or a folder: then it is <name>.rs there>

    rust_module(source, c)      the file, of a schema as it was written (`source`) and canonical (`c`)

**What the file has,** inside the module that `devui::schema!(casa)` makes: State, the variables; Thing, the object of the
program, which reads and changes them as its own fields and has `ui`, `done` and `loop_for`; `begin`, which gives it once;
the trait Actions, with a function an action and, with some field that has `set`, `set` and `changed`; and for each action
its request (PortaoAbrir), its parameters and its returns. A list has the type of its item (AlarmesItem), the same in the state,
in the parameters and in the returns; there it is a slice of them. The two modules at the end are not for the program: `raw`,
the structs as the engine has them, and `tables`, the constants and the memories.

A name that is a word of Rust gets a `_` at the end, and so does a schema's name that the file itself uses (the action
`thing` is Thing_). Two names of the schema that would be one in Rust are refused (`c_name_clash`), only when generating.

Python's standard library only."""

import os
import sys

if __name__ == "__main__":  # beside the CLI, whatever the folder it is run from
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import devui_contract as dc  # noqa: E402

BOARD, FRONT, SCREEN, HISTORY = dc.BOARD, dc.FRONT, dc.SCREEN, dc.HISTORY
THING_ABI = SCHEMA_ABI = 1  # DEVUI_THING_ABI of devui_thing.h and DEVUI_SCHEMA_ABI of devui_schema.h

RESERVED = set("""abstract as async await become box break const continue crate do dyn else enum extern false final fn for gen if impl in
let loop macro match mod move mut override priv pub ref return self Self static struct super trait true try type typeof unsafe unsized
use virtual where while yield""".split())
OWN_TYPES = ("Thing", "State", "Actions", "Answer", "Origin", "Role", "Set", "Ui", "Done", "Self")
RUST_TYPE = {"bool": "bool", "int8": "i8", "uint8": "u8", "int16": "i16", "uint16": "u16", "int32": "i32", "uint32": "u32", "float": "f32",
             "decimal": "f32", "decimal32": "f64"}
LIB = "::devui::thing::"
BIDI = "\u202a\u202b\u202c\u202d\u202e\u2066\u2067\u2068\u2069"  # they turn the text around, and rustc refuses them in a comment
OPTION = "::core::option::Option"


def member(name):
    return name + "_" if name in RESERVED else name


def word(name):
    """heat.relay as one word: heat_relay."""
    return name.replace(".", "_")


def camel(name):
    return dc.camel(word(name))


def engine_type(c):
    """The type of a value in the engine's struct, but for an enum. Of a list, whoever took it from the schema put its Item in it."""
    if c["type"] == "text":
        return f"{LIB}Text<{c['max'] + 1}>"
    if c["type"] == "bytes":
        return f"{LIB}Bytes<{c['max']}>"
    if c["type"] == "list":
        return f"[{c['item'].name}; {c['count']}]" if c["fixed"] else f"{LIB}List<{c['item'].name}, {c['count']}>"
    return {"ipv4": LIB + "Ipv4", "countdown": LIB + "Countdown", "countup": LIB + "Countup"}.get(c["type"]) or RUST_TYPE[c["type"]]


def path(name):
    """heat.relay as a member of the struct."""
    return ".".join(member(p) for p in name.split("."))


class Names:
    """The names the file gives, in each of its places; two things of the schema with the same one are refused."""

    def __init__(self):
        self.taken = {("tipo", n): "o próprio arquivo gerado" for n in OWN_TYPES}

    def give(self, place, name, who):
        if place == "tipo" and name in OWN_TYPES:
            name += "_"
        old = self.taken.setdefault((place, name), who)
        dc.refuse(old != who, "c_name_clash", who, f"no código em Rust, {old} e {who} teriam o mesmo nome ({name}); mude um dos dois")
        return name

    def members(self, title, what, names_):
        """Of one struct, or the reasons of one refusal: `type` and `type_` would be the same."""
        for n in names_:
            self.give((title, what), member(n), f"{title}, {what} {n}")

    def spare(self, name):
        """Of a type that a program hardly names: it gives way to the others."""
        while ("tipo", name) in self.taken:
            name += "_"
        self.taken["tipo", name] = "o próprio arquivo gerado"
        return name


def note(f, c, how):
    """The comment of a value: `how` is of the state, or not."""
    t, r = c["type"], dc.written_range(f, c)
    places = len(str(c.get("scale", 1))) - 1
    empty = t in dc.NULLABLE and ("NAN: sem valor" if how == "state" else c.get("null") and "None: sem valor")
    parts = [f.get("label"), f.get("unit"), places and f"{places} casa{'s' * (places > 1)}",
             f"de {r['min']} a {r['max']}" if len(r) == 2 else f"a partir de {r['min']}" if "min" in r else f"até {r['max']}" if r else None,
             empty, t == "list" and f"{'' if c['fixed'] else 'até '}{c['count']} ite{'ns' if c['count'] > 1 else 'm'}", t in ("text", "bytes") and f"até {c['max']} B", t == "countdown" and "segundos que faltam",
             t == "countup" and "segundos que passaram", c.get("set") and "o front muda"]
    return "; ".join(x for x in parts if x)


def comments(text, pad=""):
    text = "".join(x for x in text if x not in BIDI)
    return [f"{pad}/// {text}"] if text else []


def grouped(values):
    """[(group or None, [value])], a group where its first value is, as in the struct of C. A value is (name, anything)."""
    out, groups = [], {}
    for v in values:
        group = v[0].split(".")[0] if "." in v[0] else None
        if group is None:
            out.append((None, [v]))
        elif group in groups:
            groups[group].append(v)
        else:
            groups[group] = [v]
            out.append((group, groups[group]))
    return out


def own(name):
    return member(name.split(".")[-1])


class Enums:
    """The enums of the file, one a type; a parameter and a return of the same action may have the same one."""

    def __init__(self, names):
        self.names, self.given, self.same, self.lines = names, {}, {}, []

    def give(self, base, c, who, where):
        """(the type, its first value)"""
        key = (base, base + camel(c["name"]), tuple(c["values"]))
        if base and key in self.given:
            return self.given[key]
        t = self.names.give("tipo", key[1], who)
        if key[2] in self.same:
            old, first = self.same[key[2]]
            self.lines += [f"/// {where}: os mesmos valores de `{old}`.", f"pub type {t} = {old};", ""]
            self.given[key] = t, first
            return self.given[key]
        variants = []
        for v in c["values"]:
            n = dc.camel(v)
            variants.append(self.names.give(t, n + "_" if n in RESERVED else n, f"{who} = {v}"))
        self.lines += [f"/// {where}", "#[repr(u8)]", "#[derive(::core::clone::Clone, ::core::marker::Copy, ::core::fmt::Debug, "
                       "::core::default::Default, ::core::cmp::PartialEq, ::core::cmp::Eq)]", f"pub enum {t} {{", "    #[default]",
                       *(f"    {v}," for v in variants), "}", ""]
        # the engine lets no other through
        self.lines += [f"impl {t} {{", "    fn _of(x: u8) -> Self {", "        match x {", *(f"            {i} => {t}::{v}," for i, v in enumerate(variants) if i),
                       f"            _ => {t}::{variants[0]},", "        }", "    }", "}", ""]
        self.given[key] = self.same[key[2]] = t, variants[0]
        return self.given[key]


class Item:
    """The item of a list: one struct, of the program and of the engine, as the state is."""

    def __init__(self, names, enums, big, title, f, c):
        self.word = big + camel(c["name"])
        self.name, self.list = names.give("tipo", self.word + "Item", f"{title}, item"), c["name"]
        self.pairs, self.types = list(zip(f["fields"], c["fields"])), {}
        names.members(title, "item", [x["name"] for x in c["fields"]])
        for _, x in self.pairs:
            if x["type"] == "enum":
                self.types[x["name"]] = enums.give(self.word, x, f"{title}, item, {x['name']}", f"`{x['name']}` do item de `{c['name']}`")

    def value(self, c):
        """(type, how it is born)"""
        kind, start = born(c, self.types)
        return (f"{LIB}Optional<{kind}>", f"{LIB}Optional::none({start})") if c["optional"] else (kind, start)

    def by_id(self):
        """For find and remove, with a field `id`."""
        c = next((c for _, c in self.pairs if c["name"] == "id"), None)
        if not c:
            return []
        kind = {"text": "&'a str", "bytes": "&'a [u8]"}.get(c["type"]) or self.value({**c, "optional": False})[0]
        see = {"text": "x.as_str() == id", "bytes": "x.as_slice() == id"}.get(c["type"], "*x == id")
        return [f"impl {LIB}ById for {self.name} {{", f"    type Id<'a> = {kind};", "    fn has_id(&self, id: Self::Id<'_>) -> bool {",
                f"        self.id.as_ref().is_some_and(|x| {see})" if c["optional"] else f"        let x = &self.id;\n        {see}", "    }", "}"]

    def lines(self):
        out = [f"/// Um item de `{self.list}`. O que não se disser nele, com `..Default::default()`, nasce sem valor ou zero.", "#[repr(C)]",
               "#[derive(::core::clone::Clone, ::core::marker::Copy, ::core::fmt::Debug, ::core::cmp::PartialEq)]", f"pub struct {self.name} {{"]
        for f, c in self.pairs:
            out += comments(note(f, c, "state"), "    ") + [f"    pub {member(c['name'])}: {self.value(c)[0]},"]
        start = ", ".join(f"{member(c['name'])}: {self.value(c)[1]}" for _, c in self.pairs)
        return out + ["}", f"impl {LIB}Item for {self.name} {{", f"    const NEW: Self = {self.name} {{ {start} }};", "}",
                      f"impl ::core::default::Default for {self.name} {{", "    fn default() -> Self {", f"        <Self as {LIB}Item>::NEW", "    }", "}",
                      "// SAFETY: repr(C), na ordem e com os tipos da tabela; zero é um valor em todos eles",
                      f"unsafe impl {LIB}Raw for {self.name} {{}}", *self.by_id(), ""]


def with_items(names, enums, big, title, pairs):
    """The pairs of a struct, each list with its Item in it."""
    return [(f, {**c, "item": Item(names, enums, big, f"{title} {c['name']}", f, c)} if c["type"] == "list" else c) for f, c in pairs]


def born(c, enums):
    """(type, its first value) of a value as the state and the items have it, but for `optional`. `enums`: {name: (type, first)}."""
    t = c["type"]
    if t == "enum":
        return enums[c["name"]][0], "::".join(enums[c["name"]])
    if t == "list" and c["fixed"]:
        return engine_type(c), f"[<{c['item'].name} as {LIB}Item>::NEW; {c['count']}]"
    start = {"text": "Text::EMPTY", "bytes": "Bytes::EMPTY", "ipv4": "Ipv4::UNSPECIFIED", "countdown": "Countdown::NEW", "countup": "Countup::NEW",
             "list": "List::EMPTY"}.get(t)
    return engine_type(c), LIB + start if start else f"{RUST_TYPE[t]}::NAN" if t in dc.NULLABLE else "false" if t == "bool" else "0"


class Values:
    """The parameters of an action, or its returns: the struct of the program, in the types of Rust, and the engine's."""

    def __init__(self, names, enums, a, end, title, what, pairs):
        self.name, self.title = names.give("tipo", a.big + end, title), title
        self.types = {}
        names.members(f"action {a.name}", what, [c["name"] for _, c in pairs])
        for _, c in pairs:
            if c["type"] == "enum":
                self.types[c["name"]] = enums.give(a.big, c, f"{title}, {what} {c['name']}", f"`{c['name']}` de `{a.name}`")[0]
        self.pairs = with_items(names, enums, a.big, f"{title}, {what}", pairs)  # after them: the type of the same values is theirs
        self.life = any(c["type"] in ("text", "bytes", "list") for _, c in pairs)

    def of(self, life):
        return self.name + (f"<{life}>" if self.life else "")

    def natural(self, c):
        t = c["type"]
        kind = {"text": "&'a str", "bytes": "&'a [u8]", "ipv4": LIB + "Ipv4", "enum": self.types.get(c["name"]),
                "list": f"&'a [{c['item'].name}]" if t == "list" else None}.get(t) or RUST_TYPE[t]
        return f"{OPTION}<{kind}>" if c["optional"] or c.get("null") else kind

    def raw(self, c):
        kind = "u8" if c["type"] == "enum" else engine_type(c)
        return f"{LIB}Optional<{kind}>" if c["optional"] else kind

    def view(self, c):
        """The value for the program, out of the engine's."""
        t, x = c["type"], "x" if c["optional"] else "self." + member(c["name"])
        star = "*" if c["optional"] else ""
        e = {"text": f"{x}.as_str()", "bytes": f"{x}.as_slice()", "enum": f"super::{self.types.get(c['name'])}::_of({star}{x})",
             "list": f"{x}.as_slice()"}.get(t, star + x)
        if c["optional"]:
            return f"self.{member(c['name'])}.as_ref().map(|x| {e})"
        return f"{LIB}some({x})" if c.get("null") else e

    def put(self, c):
        """And into it."""
        t, to, x = c["type"], "to." + member(c["name"]), "self." + member(c["name"])
        if c["optional"]:
            way = f"{LIB}{putter(c)}(to, x)" if t == "list" else "to.set(x)" if t in ("text", "bytes") else "*to = x as u8" if t == "enum" else "*to = x"
            return f"{to}.put({x}, |to, x| {way});"
        if t == "list":
            return f"{LIB}{putter(c)}(&mut {to}, {x});"
        if t in ("text", "bytes"):
            return f"{to}.set({x});"
        return f"{to} = {x}{' as u8' if t == 'enum' else f'.unwrap_or({RUST_TYPE[t]}::NAN)' if c.get('null') else ''};"

    def lines(self):
        kind = "::core::clone::Clone, ::core::marker::Copy, ::core::fmt::Debug, ::core::default::Default, ::core::cmp::PartialEq"
        out = [f"/// {self.title[0].upper()}{self.title[1:]}.", f"#[derive({kind})]", f"pub struct {self.of(chr(39) + 'a')} {{"]
        for f, c in self.pairs:
            out += comments(note(f, c, "value"), "    ") + [f"    pub {member(c['name'])}: {self.natural(c)},"]
        return out + ["}", "", f"impl {self.of(chr(39) + '_')} {{", f"    fn _put(&self, to: &mut raw::{self.name}) {{",
                      *("        " + self.put(c) for _, c in self.pairs), "    }", "}", ""]

    def raw_lines(self):
        return ["    #[repr(C)]", f"    pub struct {self.name} {{", *(f"        pub {member(c['name'])}: {self.raw(c)}," for _, c in self.pairs), "    }",
                "    // SAFETY: repr(C), na ordem e com os tipos da tabela; zero é um valor em todos eles", f"    unsafe impl {LIB}Raw for {self.name} {{}}",
                f"    impl {self.name} {{", f"        pub fn view(&self) -> super::{self.of(chr(39) + '_')} {{", f"            super::{self.name} {{",
                *(f"                {member(c['name'])}: {self.view(c)}," for _, c in self.pairs), "            }", "        }", "    }"]

    def table(self, entries, lists):
        return table(self.pairs, f"raw::{self.name}", entries, lists)


def putter(c):
    return "put_items" if c["fixed"] else "put_list"


class Action:
    def __init__(self, names, enums, i, source, c):
        self.i, self.c, self.name = i, c, c["name"]
        self.board, self.front = bool(c["to"] & BOARD), bool(c["to"] & FRONT)
        self.word, title = member(word(self.name)), f"action {self.name}"
        self.big = camel(self.name)
        self.params, self.returns = (
            Values(names, enums, self, end, f"{what}s de `{self.name}`", what, list(zip(source.get(k, []), c.get(k, [])))) if c.get(k) else None
            for k, end, what in (("params", "Params", "parâmetro"), ("returns", "Returns", "retorno")))
        self.reasons = [(member(r), r) for r in c.get("refuse", [])]
        names.members(title, "motivo", c.get("refuse", []))
        if self.board:
            self.big = names.give("tipo", self.big, title)
            names.give("a função de cada action", self.word, title)

    def raw(self, v):
        return f"raw::{v.name}" if v else "()"

    def values(self):
        return [v for v in (self.params, self.returns) if v]

    def request(self):
        """What a function of the program receives."""
        if not self.board:
            return []
        out = [f"/// O pedido de `{self.name}`{': os parâmetros' if self.params else ''}, e quem pediu (`from`, `role` e `who`, o pseudônimo da pessoa).",
               f"pub struct {self.big}<'a> {{"]
        if self.params:
            out.append(f"    _params: {self.params.of(chr(39) + 'a')},")
        if self.returns:
            out.append(f"    _returns: &'a {LIB}Returns<raw::{self.returns.name}>,")
        out += [*WHO, "}", ""]
        if self.params:
            out += deref(self.big, self.params.of("'a"), "&self._params")
        out.append(f"impl {self.big}<'_> {{")
        if self.returns:
            out += ["    /// Feito, com o que ela devolve.", f"    pub fn ok(&self, returns: {self.returns.of(chr(39) + '_')}) -> Answer {{",
                    "        self._returns.fill(|to| returns._put(to));", "        Answer::OK", "    }"]
        else:
            out += answer("Feito.", "ok", "Answer::OK")
        out += refusals(self.reasons)
        out += answer(f"A resposta vem depois, por `thing.done.{path(self.name)}`; até lá, outro pedido desta action recebe \"ocupado\".",
                      "later", "Answer::LATER")
        return out + ["}", ""]

    def handler(self):
        limit = f"em até {dc.time_text(self.c['timeout'])}"
        return [f"    /// O front chamou `{self.name}`. Quem pediu espera a resposta {limit}.",
                f"    fn {self.word}(&mut self, thing: &mut Thing, p: {self.big}) -> Answer;"]

    def run(self):
        fields = ["_params: p.view(), "] * bool(self.params) + ["_returns: returns, "] * bool(self.returns)
        return [f"        {self.i} => c.run::<{self.raw(self.params)}, {self.raw(self.returns)}>(|{'p' if self.params else '_'}, {'returns' if self.returns else '_'}, who| {{",
                f"            actions.{self.word}(thing, {self.big} {{ {''.join(fields)}from: who.from, role: who.role, who: who.who }})", "        }),"]

    def sends(self, v, call):
        """(the argument of a method that sends `v`, what fills the engine's struct)."""
        if not v:
            return "", "|_: &mut ()| ()"
        return f", {call}: {v.of(chr(39) + '_')}", f"|to: &mut raw::{v.name}| {call}._put(to)"

    def ui(self):
        arg, put = self.sends(self.params, "p")
        return [f"    /// Avisa as telas abertas: `{self.name}`. `false`: não havia nenhuma, ou não coube na fila.",
                f"    pub fn {own(self.name)}(&self{arg}) -> bool {{", "        // SAFETY: o struct é o desta action na tabela",
                f"        unsafe {{ {LIB}emit(&tables::CONTRACT, {self.i}, {put}) }}", "    }"]

    def done(self):
        """The methods of `thing.done.<action>`."""
        arg, put = self.sends(self.returns, "returns")
        out = ["    /// Terminou bem. `false`: ninguém esperava.", f"    pub fn ok(&self{arg}) -> bool {{",
               "        // SAFETY: o struct é o desta action na tabela", f"        unsafe {{ {LIB}done(&tables::CONTRACT, {self.i}, Answer::OK, {put}) }}", "    }"]
        for i, (r, name) in enumerate(self.reasons):
            out += [f"    /// O motivo `{name}`.", f"    pub fn {r}(&self) -> bool {{", "        // SAFETY: uma recusa não leva valores",
                    f"        unsafe {{ {LIB}done(&tables::CONTRACT, {self.i}, Answer::refused({i}), |_: &mut ()| ()) }}", "    }"]
        return out


WHO = ["    pub from: Origin,", "    pub role: Role,", "    pub who: &'a str,"]


def deref(name, target, at):
    return [f"impl<'a> ::core::ops::Deref for {name}<'a> {{", f"    type Target = {target};", "    fn deref(&self) -> &Self::Target {", f"        {at}", "    }", "}", ""]


def answer(text, name, value):
    return [f"    /// {text}", f"    pub fn {name}(&self) -> Answer {{", f"        {value}", "    }"]


def refusals(reasons):
    return [x for i, (r, name) in enumerate(reasons) for x in answer(f"Recusado: `{name}`.", r, f"Answer::refused({i})")]


def tree(names, kind, about, actions, leaf):
    """The structs of `thing.ui` and of `thing.done`. `leaf(a)` is ("method", lines) or ("struct", lines of its methods)."""
    out, top, methods = [], [], []

    def struct(name, members, body, text=()):
        """members: [(name, type)]"""
        return [*text, f"pub struct {name} {{", *(f"    pub {m}: {t}," for m, t in members), f"    _one: {LIB}OneTask,", "}", "", f"impl {name} {{",
                f"    const NEW: Self = {name} {{ {''.join(f'{m}: {t}::NEW, ' for m, t in members)}_one: {LIB}OneTask::NEW }};", *body, "}", ""]

    for group, those in grouped([(a.name, a) for a in actions]):
        members, body = [], []
        for name, a in those:
            what, lines = leaf(a)
            names.give((kind, group, what), own(name), f"action {name}")
            if what == "method":
                body += lines
            else:
                t = names.spare(kind + camel(name))
                out += struct(t, [], lines)
                members.append((own(name), t))
        if group is None:
            top, methods = top + members, methods + body
        else:
            t = names.spare(kind + dc.camel(group))
            out += struct(t, members, body)
            names.give((kind, None, "struct"), member(group), f"o grupo {group}")
            top.append((member(group), t))
    return struct(kind, top, methods, comments(about)) + out


# ---- the state


class State:
    def __init__(self, names, enums, pairs):
        self.types = {}
        for _, c in pairs:
            names.give("variável", path(c["name"]), f"campo {c['name']}")
            if "." in c["name"]:
                names.give("variável", path(c["name"]).split(".")[0], f"o grupo {c['name'].split('.')[0]}")
            if c["type"] == "enum":
                self.types[c["name"]] = enums.give("", c, f"campo {c['name']}", f"`{c['name']}`")
        self.pairs = with_items(names, enums, "", "campo", pairs)

    def lines(self, names):
        out, top, new = [], [], []
        kind = ["#[repr(C)]", "#[derive(::core::clone::Clone, ::core::fmt::Debug)]"]
        for group, those in grouped([(c["name"], (f, c)) for f, c in self.pairs]):
            members, values = [], []
            for name, (f, c) in those:
                t, start = born(c, self.types)
                members += comments(note(f, c, "state"), "    ") + [f"    pub {own(name)}: {t},"]
                values.append(f"{own(name)}: {start}")
            if group is None:
                top, new = top + members, new + values
            else:
                t = names.spare(dc.camel(group) + "Fields")
                out += [f"/// O grupo `{group}`.", *kind, f"pub struct {t} {{", *members, "}", ""]
                top.append(f"    pub {member(group)}: {t},")
                new.append(f"{member(group)}: {t} {{ {', '.join(values)} }}")
        if not self.pairs:
            top, new = ["    _none: u8,"], ["_none: 0"]
        return ["/// As variáveis. A placa muda, e as telas acompanham; o que o front muda chega aqui dentro do `loop_for`.", *kind, "pub struct State {", *top, "}", "",
                "impl State {", "    const NEW: State = State {", *(f"        {x}," for x in new), "    };", "}",
                "// SAFETY: repr(C), na ordem e com os tipos da tabela; zero é um valor em todos eles",
                f"unsafe impl {LIB}Raw for State {{}}", "", *out]

    def table(self, entries, lists):
        return table(self.pairs, "State", entries, lists)


# ---- the tables: the same numbers of casa.h


def table(pairs, struct, entries, lists):
    """Puts the entries of a struct in `entries`, in one piece, and after them the ones of its items; and its lists in `lists`: the
    same order of casa.h. Returns where they begin."""
    first = len(entries)
    entries += [None] * len(pairs)
    for i, (_, c) in enumerate(pairs):
        at = len(lists)
        entries[first + i] = entry(c, struct, at)
        if c["type"] == "list":
            lists.append(None)
            item, own = c["item"], path(c["name"]) + ".value" * c.get("optional", False)
            inside = table(item.pairs, item.name, entries, lists)
            entries[inside] = f"// {inside}: item de {c['name']}\n" + entries[inside]
            count = "None" if c["fixed"] else f"Some(offset_of!({struct}, {own}))"
            lists[at] = f"list({inside}, size_of::<{item.name}>(), {count}, {len(item.pairs)}), // {at}: {c['name']}"
    return first


def entry(c, struct, at_list):
    """A devui_schema_value_t."""
    t, at = c["type"], path(c["name"])
    optional = c.get("optional", False)
    flags = [n for on, n in ((c.get("to", 0) & SCREEN, "DEVUI_CF_SCREEN"), (c.get("to", 0) & HISTORY, "DEVUI_CF_HISTORY"),
                             (c.get("urgent"), "DEVUI_CF_URGENT"), (c.get("null"), "DEVUI_CF_NULL"), (optional, "DEVUI_CF_OPTIONAL"),
                             (c.get("fixed"), "DEVUI_CF_FIXED")) if on]
    size = len(c["values"]) if t == "enum" else c["max"] if t in ("text", "bytes") else c["count"] if t == "list" else 0
    low, high = (wire(c[k]) if t in dc.NUMERIC else "0" for k in ("min", "max"))
    low = str(at_list) if t == "list" else low
    return (f"value(({low}, {high}, {wire(c.get('tolerance', 0))}), offset_of!({struct}, {at + '.value' * optional}){items_at(c)}, "
            f"{f'offset_of!({struct}, {at}.has)' if optional else '0'}, {size}, DEVUI_CT_{t.upper()}, {' | '.join(flags) or '0'}, "
            f"{len(str(c.get('scale', 1))) - 1}, {c.get('set', 0)}, {c.get('from', 0)}),")


def items_at(c):
    """What comes before the items of a list with `max`."""
    return f" + {engine_type(c).replace('List<', 'List::<')}::ITEMS" if c["type"] == "list" and not c["fixed"] else ""


def contract_entry(c):
    """And a devui_contract_field_t. A board may always publish a decimal with no value."""
    flags = [n for on, n in ((c["to"] & SCREEN, "DEVUI_CF_SCREEN"), (c["to"] & HISTORY, "DEVUI_CF_HISTORY"), (c.get("urgent"), "DEVUI_CF_URGENT"),
                             (c["type"] in dc.DECIMALS, "DEVUI_CF_NULL")) if on]
    most = len(c["values"]) if c["type"] == "enum" else c["max"] if c["type"] in ("text", "bytes") else 0
    scale = f"size_of::<{engine_type(c)}>() as u32" if c["type"] == "list" else c.get("scale", 1)  # the engine keeps copies of all of it
    return (f"field(offset_of!(State, {path(c['name'])}), {wire(c.get('tolerance', 0))}, {scale}, {most}, DEVUI_CT_{c['type'].upper()}, "
            f"{' | '.join(flags)}),")


def wire(v):
    """A value in wire units as the 32 bits of the table; a float comes as the hexadecimal of its bytes, or null."""
    if v is None:
        return "DEVUI_SCHEMA_NO_LIMIT"
    if isinstance(v, str):
        return f"0x{int.from_bytes(bytes.fromhex(v), 'little'):08X}"
    return f"0x{v & 0xFFFFFFFF:08X}" if v < 0 else str(v)


def tables(c, state, actions):
    fs, h = c["fields"], c["history"]
    lines, lists, at = [], [], {}  # `at`: the first value of each group
    state.table(lines, lists)
    for a in actions:
        for k, what, v in (("params", "parâmetros", a.params), ("returns", "retornos", a.returns)):
            at[a.i, k] = v.table(lines, lists) if v else 0
            if v:
                lines[at[a.i, k]] = f"// {at[a.i, k]}: {what} de {a.name}\n" + lines[at[a.i, k]]
    out, count = [], len(lines)
    if count:
        out += [f"static VALUES: [devui_schema_value_t; {count}] = [", "    // (min, max, tolerance), offset, has, size, type, flags, decimals, set, from",
                *("    " + y for x in lines for y in x.split("\n")), "];"]
    if lists:
        out += [f"static LISTS: [devui_schema_list_t; {len(lists)}] = [", "    // first, stride, count_at, items", *("    " + x for x in lists), "];"]
    if actions:
        out += [f"static ACTIONS: [devui_schema_action_t; {len(actions)}] = ["]
        for a in actions:
            x = a.c
            flags = " | ".join(f"DEVUI_SCHEMA_{k.upper()} as u8" for k in ("once", "reads") if x.get(k)) or "0"
            out += [f"    // {a.i}: {a.name}", "    devui_schema_action_t {",
                    f"        timeout: {x.get('timeout', 0)}, params: {at[a.i, 'params']}, returns: {at[a.i, 'returns']}, "
                    f"params_size: {f'size_of::<raw::{a.params.name}>() as u16' if a.params else 0},",
                    f"        param_count: {len(x['params'])}, return_count: {len(x.get('returns', []))}, to: {x['to']}, role: {x.get('role', 0)}, "
                    f"from: {x.get('from', 0)}, flags: {flags},", "    },"]
        out.append("];")
    if fs:
        out += [f"static FIELDS: [devui_contract_field_t; {len(fs)}] = [", "    // os mesmos campos, para o motor da tela e do histórico: offset, tolerance, scale, max, type, flags",
                *("    " + contract_entry(f) for _, f in state.pairs), "];"]
    queue, later, once, work = dc.queue_size(c), dc.later_count(c), any(a.get("once") for a in c["actions"]), dc.work_size(c)
    history = h["buffer"] if h and h["buffer"] != -1 else 0
    for name, kind in (("WORK", work and f"[u32; {-(-work // 4)}]"), ("HISTORY", history and f"[u32; {-(-history // 4)}]"),
                       ("QUEUE", queue and f"[u32; {queue // 4}]"), ("LATER", later and f"[devui_thing_later_t; {later}]"),
                       ("ONCE", once and "devui_schema_once_t")):
        if kind:
            out.append(f"static {name}: Memory<{kind}> = Memory::new(zeroed());")
    b, null = (lambda v: "true" if v else "false"), "::core::ptr::null_mut()"
    digest = list(bytes.fromhex(dc.digest(c)))
    screen = [c["screen"][k] for k in dc.SCREEN_KEYS] if c["screen"] else [0, 30000, 60000, 0]  # with nothing on the screen, the whole state says the boot
    send = [h["send"][k] if h and h["send"] else 0 for k in ("time", "samples", "bytes")]
    out += ["pub static STATE: Memory<State> = Memory::new(State::NEW);", "", "static HASH: [u8; 32] = [",
            *(f"    {', '.join(f'0x{x:02x}' for x in digest[i:i + 16])}," for i in (0, 16)), "];",
            "// SAFETY: tudo aqui é estático, e só o motor escreve nas memórias", "static DEF: Constant<devui_thing_def_t> = unsafe {",
            "    Constant::new(devui_thing_def_t {", "        schema: devui_schema_t {", f'            name: c"{c["name"]}".as_ptr(),',
            f"            values: {'VALUES.as_ptr()' if count else '::core::ptr::null()'},", f"            lists: {'LISTS.as_ptr()' if lists else '::core::ptr::null()'},",
            f"            codec: {'::core::option::Option::Some(devui_schema_lists)' if lists else '::core::option::Option::None'},",
            f"            actions: {'ACTIONS.as_ptr()' if actions else '::core::ptr::null()'},", "            hash: HASH,", f"            version: {c['version']},",
            f"            field_count: {len(fs)},", f"            action_count: {len(actions)},", f"            screen_count: {sum(1 for f in fs if f['to'] & SCREEN)},",
            f"            set_count: {sum(1 for f in fs if f['set'])},", f"            history_only: {b(dc.history_only(c))},", "        },",
            f"        call: ::core::option::Option::Some({LIB}call),", "        object: STATE.at().cast(),", f"        queue: {'QUEUE.at().cast()' if queue else null},",
            f"        later: {'LATER.at().cast()' if later else null},", f"        once: {'ONCE.at()' if once else null},", f"        queue_size: {queue},",
            "        state_size: size_of::<State>() as u16,", f"        counts: {b(any(f['type'] in ('countdown', 'countup') for f in fs))},",
            f"        reader: {b(any(a['to'] & BOARD and a['role'] == dc.ROLES['reader'] for a in c['actions']))},", "    })", "};",
            "// SAFETY: o mesmo", "pub static CONTRACT: Contract = unsafe {", "    Constant::new(devui_thing_contract_t {", "        contract: devui_contract_t {",
            f'            name: c"{c["name"]}".as_ptr(),', f"            fields: {'FIELDS.as_ptr()' if fs else '::core::ptr::null()'},", f"            field_count: {len(fs)},",
            f"            version: {c['version']},", "            hash: HASH,", "            rates: devui_contract_rates_t {",
            *(f"                {k}: {v}," for k, v in zip(("screen_every", "screen_alive", "screen_whole", "screen_idle", "history_every", "send_time", "send_samples",
                                                             "send_bytes", "history_live"), [*screen, h["every"] if h else 0, *send, int(bool(h and h["live"]))])),
            "            },", "            state_size: size_of::<State>() as u32,", f"            sample_max: {dc.sample_size(c)},",
            f"            sample_variable: {b(dc.sample_variable(c))},", f"            history_only: {b(dc.history_only(c))},",
            f"            history_app: {b(h and h['buffer'] == -1)},", f"            work: {'WORK.at().cast()' if work else null},",
            f"            work_size: {-(-work // 4) * 4},", f"            history: {'HISTORY.at().cast()' if history else null},",
            f"            history_size: {history},", "        },", "        def: DEF.at(),", "    })", "};"]
    return ["mod tables {", "    use ::core::mem::{offset_of, size_of};", "", f"    use {LIB}{{field, list, sys::*, value, zeroed, Constant, Contract, Memory}};", "",
            f"    use super::{{{', '.join(['raw', 'State', *(i.name for i in items(state, actions))])}}};", "", *("    " + x if x else "" for x in out), "}"]


# ---- the file


THING = """\
/// O objeto do programa: as variáveis ({fields}){extras}. Só existe um, o que o `begin` devolve.
pub struct Thing {{
{members}    _one: ::devui::thing::OneTask,
}}

/// Liga o SDK com este esquema, no lugar do `devui::start`: `casa::begin(config)`. A versão do firmware, sem outra na
/// configuração, é a do Cargo.toml do programa. `Err(InvalidState)`: o objeto já foi dado, ou o SDK já estava ligado.
pub fn begin(config: impl ::core::convert::Into<::devui::Config>) -> ::devui::Result<Thing> {{
    const VERSION: &::core::ffi::CStr = match ::core::ffi::CStr::from_bytes_with_nul(concat!(env!("CARGO_PKG_VERSION"), "\\0").as_bytes()) {{
        ::core::result::Result::Ok(v) => v,
        ::core::result::Result::Err(_) => c"",
    }};
    ::devui::thing::begin(&tables::CONTRACT, &config.into(), VERSION)?;
    ::core::result::Result::Ok(Thing::NEW)
}}

impl Thing {{
    const NEW: Self = Thing {{ {new}_one: ::devui::thing::OneTask::NEW }};

{loop}}}

impl ::core::ops::Deref for Thing {{
    type Target = State;
    fn deref(&self) -> &State {{
        // SAFETY: só há um Thing, usado por uma thread de cada vez, e o motor só mexe nas variáveis dentro do `loop_for`
        unsafe {{ &*tables::STATE.at() }}
    }}
}}

impl ::core::ops::DerefMut for Thing {{
    fn deref_mut(&mut self) -> &mut State {{
        // SAFETY: o mesmo
        unsafe {{ &mut *tables::STATE.at() }}
    }}
}}

impl ::core::ops::Drop for Thing {{
    fn drop(&mut self) {{
        // SAFETY: este é o objeto, e acaba aqui
        unsafe {{ ::devui::thing::release() }};
    }}
}}
"""

def items(state, actions):
    """Every Item of the file."""
    return [c["item"] for v in [state] + [v for a in actions for v in a.values()] for _, c in v.pairs if c["type"] == "list"]


ANY = "impl Actions + ?::core::marker::Sized"  # with no name of a type that one of the schema may have: the action `a` is A

LOOP = """\
    /// Publica o que mudou e atende os pedidos{by}. Sem nenhum, espera um por até `wait`, e volta assim que o atende. As
    /// variáveis só mudam aqui dentro. Chame sempre, no laço do programa: enquanto ele não volta aqui, os pedidos esperam.
    pub fn loop_for(&mut self{arg}, wait: ::core::time::Duration) {{
        // SAFETY: só há um Thing, e `_serve` usa os structs das tabelas
        unsafe {{ ::devui::thing::turn(&tables::CONTRACT, wait, &mut |{call}| {serve}) }};
    }}
"""


def rust_module(source, c):
    """The file of a schema (`source`, as it was written, and `c`, canonical)."""
    name = c["name"]
    dc.refuse(name in RESERVED, "bad_name", "name", f"{name} é palavra reservada do Rust, e o nome do esquema é o do módulo no programa; escolha outro nome")
    names = Names()
    enums = Enums(names)
    state = State(names, enums, list(zip(source.get("fields", []), c["fields"])))
    actions = [Action(names, enums, i, *x) for i, x in enumerate(zip(source.get("actions", []), c["actions"]))]
    settable = any(f["set"] for f in c["fields"])
    board, front = [a for a in actions if a.board], [a for a in actions if a.front]
    memory = [(what, n) for what, n in (("tela", dc.work_size(c)), ("histórico", c["history"]["buffer"] if c["history"] else 0), ("fila dos pedidos", dc.queue_size(c))) if n > 0]
    out = [f"// {name}, versão {c['version']}. Gerado por `devui schema gen`: não edite; mude o esquema e gere de novo.", "//",
           *("//   " + x for x in dc.account(c, pt=True) + dc.messages_account(c)),
           f"//   memória reservada: {', '.join(f'{what} {n} B' for what, n in memory)}, além das variáveis" if memory else "//", "",
           "const _: () = assert!(", f"    {LIB}sys::DEVUI_THING_ABI == {THING_ABI} && {LIB}sys::DEVUI_SCHEMA_ABI == {SCHEMA_ABI},",
           f'    "{name}.rs foi gerado para outra versão do SDK do ThingFace: gere o código de novo com o do SDK que o programa usa"', ");", "",
           f"pub use {LIB}{{Answer, Origin}};", "pub use ::devui::Role;", ""]
    body = state.lines(names) + [x for i in items(state, actions) for x in i.lines()]
    for a in actions:
        for v in a.values():
            body += v.lines()
        body += a.request()
    out += enums.lines + body
    if settable:
        names.members("a mudança do estado", "motivo", c["refuse"])
        out += ["/// O pedido de mudança: o estado como ficaria, e quem pediu.", "pub struct Set<'a> {", "    _state: &'a State,", *WHO, "}", "", *deref("Set", "State", "self._state"),
                "impl Set<'_> {", *answer("Pode mudar.", "ok", "Answer::OK"), *refusals([(member(r), r) for r in c["refuse"]]),
                *answer("Um valor inválido, sem dizer qual.", "invalid", "Answer::INVALID"), "}", ""]
    if board or settable:
        out += ["/// O que o programa faz quando o front pede: uma função para cada action. Todas rodam dentro do `loop_for`, na mesma",
                "/// thread. A que não se quer atender devolve `Answer::UNSUPPORTED`.", "pub trait Actions {"]
        for a in board:
            out += a.handler()
        if settable:
            out += ["    /// Opcional: confere uma mudança antes de ela valer.", "    fn set(&mut self, thing: &mut Thing, novo: Set) -> Answer {", "        let _ = thing;", "        novo.ok()", "    }",
                    "    /// Opcional: o front mudou alguma variável, e já vale.", "    fn changed(&mut self, thing: &mut Thing) {", "        let _ = thing;", "    }"]
        out += ["}", ""]
        if not board:
            out += ["/// Para quem não escreve nenhuma das duas: `thing.loop_for(&mut (), wait)`.", "impl Actions for () {}", ""]
    parts = [x for x in (
        ("Ui", "ui", "As actions que avisam as telas abertas. Sem nenhuma aberta, o aviso se perde.", lambda a: ("method", a.ui()), front),
        ("Done", "done", "A resposta das actions que devolveram `p.later()`.", lambda a: ("struct", a.done()), board)) if x[-1]]
    for kind, _, about, leaf, those in parts:
        out += tree(names, kind, about, those, leaf)
    loop = LOOP.format(by=", com as funções de `actions`", arg=f", actions: &mut ({ANY})", call="c", serve="_serve(actions, c)") if board or settable else \
        LOOP.format(by="", arg="", call="_", serve=f"{LIB}sys::DEVUI_THING_NONE as u16")
    first = next((path(f["name"]) for f in c["fields"]), None)
    extras = "".join(f", `{m}`" for _, m, _, _, _ in parts)
    out += THING.format(fields=f"`thing.{first}`" if first else "nenhuma, neste esquema", extras=extras.replace(", ", " e ", 1) if len(parts) == 1 else extras,
                        members="".join(f"    pub {m}: {kind},\n" for kind, m, _, _, _ in parts), new="".join(f"{m}: {kind}::NEW, " for kind, m, _, _, _ in parts),
                        loop=loop).replace("casa::begin", f"{name}::begin").splitlines() + [""]
    if board or settable:
        out += [f"fn _serve(actions: &mut ({ANY}), c: &mut {LIB}Call) -> u16 {{",
                "    // o mesmo objeto, para a função: o do programa está emprestado ao `loop_for` que chamou esta",
                "    let thing = &mut *::core::mem::ManuallyDrop::new(Thing::NEW);", "    match c.action() {"]
        for a in board:
            out += a.run()
        if settable:
            out += [f"        {LIB}sys::DEVUI_THING_SET => c.run::<State, ()>(|state, _, who| {{",
                    "            match actions.set(thing, Set { _state: state, from: who.from, role: who.role, who: who.who }) {",
                    "                Answer::UNSUPPORTED => Answer::INVALID, // para o motor seria não ter a função, e a mudança valeria",
                    "                answer => answer,", "            }", "        }),",
                    f"        {LIB}sys::DEVUI_THING_CHANGED => {{", "            actions.changed(thing);", "            0", "        }"]
        out += [f"        _ => {LIB}sys::DEVUI_THING_NONE as u16,", "    }", "}", ""]
    own = [i.name for i in items(State([], enums, []), actions)]
    out += ["// os parâmetros e os retornos como o motor os tem", "mod raw {", *([f"    use super::{{{', '.join(own)}}};"] if own else []), *(x for a in actions for v in a.values() for x in v.raw_lines()), "}", "", *tables(c, state, actions)]
    return "\n".join(out) + "\n"


def main(argv):
    """For a build.rs: the file of the version being edited, by the checks of the CLI, the published versions included."""
    import devui
    if len(argv) != 2:
        print("uso: devui_contract_rust.py <esquema.json> <saída.rs ou pasta>", file=sys.stderr)
        return devui.USAGE
    try:
        c, raw, at = devui.every_version(argv[:1], "gravado")[0][-1]
        if c["format"] != 2:
            raise devui.Fail(devui.USAGE, f"{at} é um contrato do formato 1, e o código em Rust é do esquema, o formato 2")
        text = rust_module(dc.parse(raw), c)
    except devui.Fail as e:
        print(e, file=sys.stderr)
        return e.code
    except dc.ContractError as e:
        print(f"esquema recusado: {argv[0]}: {e}", file=sys.stderr)
        return devui.USAGE
    out = os.path.join(argv[1], c["name"] + ".rs") if os.path.isdir(argv[1]) else argv[1]
    try:
        with open(out, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    except OSError as e:
        print(f"não gravei {out}: {e.strerror or e}", file=sys.stderr)
        return devui.USAGE
    return devui.OK


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    sys.exit(main(sys.argv[1:]))

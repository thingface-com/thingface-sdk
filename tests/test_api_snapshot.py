#!/usr/bin/env python3
"""Tests of tools/api_snapshot.py, the lock of the frozen v1 API (F1 T14.7, decision of 16/10): the SDK's sources
against the photo in api/, and each kind of break seen failing on a copy of devui.h or of the binding's lib.rs, next to
the additions that must pass. Each fault is planted by a replacement that must hit exactly once, so a control that
stopped planting anything fails here instead of passing for nothing.

    python tests/test_api_snapshot.py"""

import contextlib
import io
import os
import shutil
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import api_snapshot  # noqa: E402

failures = 0


def check(cond, what):
    global failures
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        failures += 1


def read(p):
    with open(p, encoding="utf-8") as f:
        return f.read()


def run(*args):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = api_snapshot.main(list(args))
    return rc, out.getvalue()


HEADER = read(api_snapshot.HEADER)
BUNDLE = read(api_snapshot.BUNDLE_HEADER)
RUST = read(api_snapshot.RUST)

# the SDK of this commit against its photo, with nothing pending
rc, out = run("--check")
check(rc == 0, f"o SDK confere com a foto em api/ (saída {rc})")
check("adição" not in out, "a foto em api/ está em dia: nenhuma adição fora dela")
for name, text in ((api_snapshot.C_PHOTO, HEADER), (api_snapshot.RUST_PHOTO, RUST),
                   (api_snapshot.ARDUINO_PHOTO, None)):
    check(os.path.exists(os.path.join(api_snapshot.API, name)), f"api/{name} existe")
c_items = dict(api_snapshot.c_items(HEADER))
for fn in ("devui_start", "devui_stop", "devui_on_message", "devui_on_event", "devui_send", "devui_reply",
           "devui_session_info", "devui_status", "devui_pair_begin", "devui_pair_confirm", "devui_factory_reset",
           "devui_local"):
    check(f"function {fn}" in c_items, f"as doze funções do §6.3 estão na foto: {fn}")
check(not any("devui_test_stall_ws" in k for k in c_items), "o gancho de teste (CONFIG_DEVUI_TEST_HOOKS) fica fora")


def plant(text, old, new, what):
    n = text.count(old)
    if n != 1:
        raise SystemExit(f"FAIL o controle \"{what}\" não planta: {old!r} aparece {n} vezes")
    return text.replace(old, new)


tmp = tempfile.mkdtemp()
try:
    api = os.path.join(tmp, "api")
    shutil.copytree(api_snapshot.API, api)
    h, r = os.path.join(tmp, "devui.h"), os.path.join(tmp, "lib.rs")

    def case(header=HEADER, rust=RUST, update=False):
        with open(h, "w", encoding="utf-8", newline="\n") as f:
            f.write(header)
        with open(r, "w", encoding="utf-8", newline="\n") as f:
            f.write(rust)
        return run("--update" if update else "--check", "--header", h, "--rust", r, "--api", api)

    rc, out = case()
    check(rc == 0, "a cópia sem mudança confere")

    def fails(what, key, **kw):
        rc, out = case(**kw)
        check(rc == 1 and key in out, f"{what} reprova ({key!r}; saída {rc})")

    def passes(what, key=None, **kw):
        rc, out = case(**kw)
        check(rc == 0 and (key is None or key in out), f"{what} passa (saída {rc})")

    # C: the three controls of T14.7
    fails("renomear uma função pública (devui_send → devui_send_msg)", "removido: function devui_send",
          header=plant(HEADER, "devui_err_t devui_send(", "devui_err_t devui_send_msg(", "renomear"))
    fails("mudar um parâmetro (o flags de devui_send, uint32_t → uint16_t)", "mudou: function devui_send",
          header=plant(HEADER, "size_t len, uint32_t flags);", "size_t len, uint16_t flags);", "parâmetro"))
    new_fn = plant(HEADER, "devui_err_t devui_local(void);",
                   "devui_err_t devui_local(void);\ndevui_err_t devui_flush(uint32_t timeout_ms);", "função nova")
    passes("acrescentar uma função nova (devui_flush)", "adição: function devui_flush", header=new_fn)
    # the rest of what the photo locks in C
    fails("o tipo de retorno mudado (devui_status → int)", "mudou: function devui_status",
          header=plant(HEADER, "devui_status_t devui_status(void);", "int devui_status(void);", "retorno"))
    fails("tirar uma macro (DEVUI_ALL)", "removido: macro DEVUI_ALL",
          header=plant(HEADER, "#define DEVUI_ALL 0u\n", "", "macro"))
    fails("mudar o valor de uma flag (DEVUI_TEXT 0x04 → 0x08)", "mudou: macro DEVUI_TEXT",
          header=plant(HEADER, "#define DEVUI_TEXT 0x04u", "#define DEVUI_TEXT 0x08u", "flag"))
    fails("um evento no meio do enum (os seguintes mudam de valor)", "mudou: enumerator devui_event_type_t.DEVUI_EV_PAIR_CODE",
          header=plant(HEADER, "    DEVUI_EV_PAIR_CODE,", "    DEVUI_EV_NEW,\n    DEVUI_EV_PAIR_CODE,", "enum meio"))
    passes("um evento novo no fim do enum", "adição: enumerator devui_event_type_t.DEVUI_EV_NEW",
           header=plant(HEADER, "    DEVUI_EV_HISTORY_STORED\n", "    DEVUI_EV_HISTORY_STORED,\n    DEVUI_EV_NEW\n", "enum fim"))
    fails("tirar um campo de devui_config_t (task_wdt)", "removido: field devui_config_t.task_wdt",
          header=plant(HEADER, "    bool task_wdt;\n", "", "campo"))
    fails("mudar o tipo de um campo (devui_msg_t.len, size_t → uint32_t)", "mudou: field devui_msg_t.len",
          header=plant(HEADER, "    size_t len;\n} devui_msg_t;", "    uint32_t len;\n} devui_msg_t;", "campo tipo"))
    swapped = plant(HEADER, "    uint16_t port;\n    const char *ca_pem;",
                    "    const char *ca_pem;\n    uint16_t port;", "ordem")
    fails("trocar a ordem de dois campos de devui_config_t", "ordem dos campos de devui_config_t", header=swapped)
    passes("um campo novo no fim de devui_config_t", "adição: field devui_config_t.extra",
           header=plant(HEADER, "    bool keep_on_product_change;\n} devui_config_t;",
                        "    bool keep_on_product_change;\n    int extra;\n} devui_config_t;", "campo novo"))
    bundle_h = os.path.join(tmp, "devui_bundle.h")
    with open(bundle_h, "w", encoding="utf-8", newline="\n") as f:
        f.write(plant(BUNDLE, "extern const unsigned long devui_bundle_size;\n",
                      "extern const unsigned int devui_bundle_size;\n", "bundle"))
    rc, out = run("--check", "--header", api_snapshot.HEADER, "--bundle-header", bundle_h, "--rust", api_snapshot.RUST,
                  "--api", api)
    check(rc == 1 and "mudou: devui_bundle.h: variable devui_bundle_size" in out,
          f"mudar o tipo de devui_bundle_size (devui_bundle.h) reprova ({rc})")
    rc, out = case(header=plant(HEADER, "/* 8. Stopped, connecting or online. */",
                                "/* 8. Stopped,\n * connecting or online (reworded). */", "comentário"))
    check(rc == 0 and "adição" not in out and "mudou" not in out, f"só um comentário mudado passa, sem nada a dizer ({rc})")
    rc, out = case(header=plant(HEADER, "void devui_test_stall_ws(void);",
                                "void devui_test_stall_ws(void);\nvoid devui_x(void);", "gancho"))
    check(rc == 0 and "devui_x" not in out, f"uma função nova sob CONFIG_DEVUI_TEST_HOOKS fica fora da API ({rc})")
    rc, out = case(header=plant(HEADER, "devui_err_t devui_send(uint16_t session, const void *data, size_t len, uint32_t flags);",
                                "devui_err_t devui_send(uint16_t session,\n                       const void *data, size_t len,"
                                " uint32_t flags);", "reformatar"))
    check(rc == 0 and "mudou" not in out, f"a mesma assinatura em duas linhas não é mudança ({rc})")

    # Rust: the same three, and what breaks only in Rust
    fails("renomear uma função pub do binding (send → send_msg)", "removido: fn send",
          rust=plant(RUST, "pub fn send(session", "pub fn send_msg(session", "renomear rs"))
    fails("mudar um parâmetro no binding (send: session u16 → u32)", "mudou: fn send",
          rust=plant(RUST, "pub fn send(session: u16,", "pub fn send(session: u32,", "parâmetro rs"))
    passes("acrescentar uma função pub nova ao binding", "adição: fn flush",
           rust=plant(RUST, "pub fn local() -> Result<()> {", "pub fn flush() {}\n\npub fn local() -> Result<()> {",
                      "função rs"))
    fails("tirar um método pub (Message::text)", "removido: method Message::text",
          rust=plant(RUST, "    pub fn text(&self)", "    fn text(&self)", "método"))
    # the five enums of the binding are #[non_exhaustive] (decision of 16/10): a new variant is an addition, and
    # taking the attribute off is a break
    for enum in ("Error", "Role", "OfflineReason", "Event", "Status"):
        check(api_snapshot.rust_items(RUST)[1].get(enum, {}).get("nonex"), f"{enum} é #[non_exhaustive]")
    passes("uma variante nova em Event (#[non_exhaustive])", "adição: variant Event::Flushed",
           rust=plant(RUST, "    TrustOrder { event: u8,", "    Flushed,\n    TrustOrder { event: u8,", "variante"))
    fails("tirar o #[non_exhaustive] de Event", "mudou: enum Event",
          rust=plant(RUST, "#[non_exhaustive]\npub enum Event", "pub enum Event", "non_exhaustive"))
    fails("um campo pub novo em Request (construída por literal)", "adição que quebra: field Request.extra",
          rust=plant(RUST, "    pub conn: u32,\n}", "    pub conn: u32,\n    pub extra: u8,\n}", "campo rs"))
    passes("um campo pub novo em Config (que tem Default)", "adição: field Config.extra",
           rust=plant(RUST, "    pub ca_pem: Option<&'static CStr>,\n}",
                      "    pub ca_pem: Option<&'static CStr>,\n    pub extra: u8,\n}", "campo Config"))
    rc, out = case(rust=plant(RUST, "    pub ca_pem: Option<&'static CStr>,\n}",
                              "    pub ca_pem: Option<&'static CStr>,\n    pub map: Map<u8, fn(u8) -> u8>,\n}", "genérico"))
    check(rc == 0 and "adição: field Config.map | map: Map<u8, fn(u8) -> u8>" in out and out.count("adição:") == 1,
          f"um campo com vírgula e -> dentro de <> é um item só ({rc})")
    fails("tirar um derive (Copy de Request)", "removido: derive Request.Copy",
          rust=plant(RUST, "#[derive(Debug, Clone, Copy)]\npub struct Request", "#[derive(Debug, Clone)]\npub struct Request",
                     "derive"))
    fails("mudar o alias privado de uma assinatura pub (MsgFn sem Sync)", "mudou: type MsgFn",
          rust=plant(RUST, "type MsgFn = dyn Fn(&Message<'_>) + Send + Sync;", "type MsgFn = dyn Fn(&Message<'_>) + Send;",
                     "alias"))

    # the review of 16/10: a field new before the end of a struct breaks its positional initializers
    fails("um campo novo no meio de devui_config_t", "campo novo fora do fim de devui_config_t: extra",
          header=plant(HEADER, "    uint16_t port;\n    const char *ca_pem;",
                       "    uint16_t port;\n    int extra;\n    const char *ca_pem;", "campo meio"))
    fails("um campo novo no começo de devui_msg_t", "campo novo fora do fim de devui_msg_t: extra",
          header=plant(HEADER, "typedef struct {\n    uint16_t session;", "typedef struct {\n    int extra;\n    uint16_t session;",
                       "campo começo"))
    # a static inline function: its signature is the item, its body is not, and the next declaration stays its own
    inline = plant(HEADER, "devui_err_t devui_local(void);",
                   "static inline int devui_twice(int x) { return 2 * x; }\ndevui_err_t devui_local(void);", "inline")
    rc, out = case(header=inline)
    check(rc == 0 and "adição: function devui_twice | static inline int devui_twice(int x);" in out
          and out.count("adição:") == 1, f"uma static inline nova é uma adição, só a assinatura ({rc})")

    # --update: records an addition, and locks it; refuses a break and leaves the photo as it was
    before = read(os.path.join(api, api_snapshot.C_PHOTO))
    rc, out = case(header=swapped, update=True)
    check(rc == 1 and read(os.path.join(api, api_snapshot.C_PHOTO)) == before, "--update recusa uma quebra e não toca a foto")
    rc, out = case(header=new_fn, update=True)
    check(rc == 0 and "function devui_flush" in read(os.path.join(api, api_snapshot.C_PHOTO)),
          "--update registra a função nova na foto")
    fails("tirar a função registrada pelo --update", "removido: function devui_flush")
finally:
    shutil.rmtree(tmp)


# the review of 16/10, on small sources: what the planting on devui.h and lib.rs does not reach
def c_cmp(a, b):
    try:
        return api_snapshot.compare(api_snapshot.c_items(a), api_snapshot.c_items(b))
    except Exception as e:  # a source the tool does not take fails the check, with the reason
        return [f"exceção: {e!r}"], []


def rs_cmp(a, b):
    try:
        fa, _ = api_snapshot.rust_items(a)
        fb, sb = api_snapshot.rust_items(b)
        return api_snapshot.compare(fa, fb, sb)
    except Exception as e:
        return [f"exceção: {e!r}"], []


def c_value_of(src, key):
    try:
        return dict(api_snapshot.c_items(src)).get(key)
    except Exception as e:
        return repr(e)


def broke(v, key):
    return any(key in b for b in v[0])


check(broke(c_cmp('#define DEVUI_H "a b"\n', '#define DEVUI_H "a  b"\n'), "mudou: macro DEVUI_H"),
      "C: um espaço a mais dentro de uma string de macro é mudança de valor")
check(broke(c_cmp("typedef struct devui_tag {\n int a;\n} s_t;\n", "typedef struct {\n int a;\n} s_t;\n"),
            "mudou: struct s_t"), "C: tirar a etiqueta de uma struct (struct devui_tag) reprova")
check(broke(c_cmp("struct devui_s {\n int a;\n int b;\n};\n", "struct devui_s {\n int a;\n};\n"),
            "removido: field struct devui_s.b"), "C: uma struct sem typedef entra na foto, com os campos")
check(c_value_of("typedef enum {\n A = 1 << 2,\n B,\n C = -1,\n D = (A | 0x1)\n} e_t;\n", "enumerator e_t.D") == "D = 5",
"C: enumerador com expressão (<<, |, -, parênteses) tem o valor calculado")
check(broke(c_cmp("typedef enum {\n A = 1 << 2,\n B\n} e_t;\n", "typedef enum {\n A = 1 << 3,\n B\n} e_t;\n"),
            "mudou: enumerator e_t.A"), "C: o valor de um enumerador por expressão mudado reprova")
check(broke(rs_cmp('pub const S: &str = "a b";\n', 'pub const S: &str = "a  b";\n'), "mudou: const S"),
      "Rust: um espaço a mais dentro de uma string de const é mudança de valor")
check(broke(rs_cmp("pub trait T {\n    fn a(&self);\n    fn b(&self);\n}\n", "pub trait T {\n    fn a(&self);\n}\n"),
            "removido: trait fn T::b"), "Rust: tirar um método de um trait pub reprova")
check(broke(rs_cmp("pub trait T {\n    fn a(&self);\n}\n", "pub trait T {\n    fn a(&self);\n    fn b(&self);\n}\n"),
            "adição que quebra: trait fn T::b"), "Rust: um método obrigatório novo num trait pub reprova")
check(not rs_cmp("pub trait T {\n    fn a(&self);\n}\n",
                 "pub trait T {\n    fn a(&self);\n    fn b(&self) {}\n}\n")[0],
      "Rust: um método novo com corpo (padrão) num trait pub passa")
check(broke(rs_cmp("#[macro_export]\nmacro_rules! devui_m {\n    () => {};\n}\n", ""), "removido: macro devui_m"),
      "Rust: tirar uma macro exportada reprova")
check(broke(rs_cmp("pub use a::{b::{c, d}, e};\n", "pub use a::{b::{c}, e};\n"), "removido: use d"),
      "Rust: pub use aninhado, cada nome é um item")
check(not rs_cmp("pub use a::{b::{c, d}, e};\n", "pub use a::{b::{c, d}, e};\n")[0]
      and not rs_cmp("pub use sys::*;\n", "pub use sys::*;\n")[0], "Rust: pub use aninhado e glob confere consigo")
check(broke(rs_cmp("pub enum E {\n    A,\n}\n", "pub enum E {\n    A,\n    B,\n}\n"), "adição que quebra: variant E::B"),
      "Rust: variante nova em enum sem #[non_exhaustive] reprova")
check(broke(rs_cmp('#[cfg(feature = "x")]\npub fn f() {}\n', "pub fn f() {}\n"), "mudou: fn f"),
      "Rust: o #[cfg] de um item pub é parte dele")
check(broke(rs_cmp("#[repr(u8)]\npub enum E {\n    A = 1,\n}\n", "pub enum E {\n    A = 1,\n}\n"), "mudou: enum E"),
      "Rust: o #[repr] de um enum é parte dele")

# the Arduino shell (21/10): the class's public methods by name and parameter types, the rest as in C
ARDUINO = read(api_snapshot.ARDUINO)
a_items = dict(api_snapshot.arduino_items(ARDUINO))
for key in ("method DevUIClass::begin(const DevUIBundle &)", "method DevUIClass::begin(const devui_config_t &)",
            "method DevUIClass::send(uint16_t, const void *, size_t, uint32_t)",
            "method DevUIClass::trustOrderLocal(const uint8_t *, size_t)", "method DevUIClass::deviceId()",
            "typedef DevUIClass::MessageCallback", "variable DevUI", "field struct DevUIBundle.manifest_size"):
    check(key in a_items, f"Arduino: {key} está na foto")
check(not any("::start(" in k for k in a_items), "Arduino: o método privado (start) fica fora")


def ard_cmp(old, new, what):
    try:
        a = api_snapshot.arduino_items(ARDUINO)
        b = api_snapshot.arduino_items(plant(ARDUINO, old, new, what))
        return api_snapshot.compare(a, b)
    except Exception as e:
        return [f"exceção: {e!r}"], []


check(broke(ard_cmp("send(uint16_t session,", "send(uint32_t session,", "tipo do parâmetro"),
            "removido: method DevUIClass::send(uint16_t, const void *, size_t, uint32_t)"),
      "Arduino: o tipo de um parâmetro mudado reprova (a assinatura velha some)")
check(broke(ard_cmp("uint32_t flags = 0);", "uint32_t flags = 1);", "valor padrão"),
            "mudou: method DevUIClass::send"), "Arduino: um valor padrão mudado reprova")
check(broke(ard_cmp("    devui_err_t trustOrderLocal(const uint8_t *order, size_t len);\n", "", "método tirado"),
            "removido: method DevUIClass::trustOrderLocal"), "Arduino: um método público tirado reprova")
check(broke(ard_cmp("    devui_err_t begin(const devui_config_t &cfg);\n", "", "sobrecarga tirada"),
            "removido: method DevUIClass::begin(const devui_config_t &)"),
      "Arduino: tirar uma das sobrecargas de begin reprova, a outra fica")
v = ard_cmp("    const char *deviceId();\n", "    const char *deviceId();\n    uint32_t uptime();\n", "método novo")
check(not v[0] and any("DevUIClass::uptime()" in x for x in v[1]), "Arduino: um método público novo é adição e passa")
check(not ard_cmp("    devui_err_t start(const devui_config_t &cfg);",
                  "    devui_err_t start(const devui_config_t &cfg, int x);", "privado")[0],
      "Arduino: mudar um método privado não conta")
check(broke(ard_cmp("extern DevUIClass DevUI;", "extern DevUIClass ThingFace;", "objeto global"),
            "removido: variable DevUI"), "Arduino: renomear o objeto global DevUI reprova")

print("ok" if failures == 0 else f"{failures} falhas")
sys.exit(1 if failures else 0)

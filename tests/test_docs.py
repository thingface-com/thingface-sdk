#!/usr/bin/env python3
"""The SDK's documentation (F2 T12.4, scope §12.8; tools/devui_docs.py), on the PC:

  - the generated pages of docs/ are what devui.h, lib.rs and the examples give now, and every link and anchor of the
    pages leads somewhere (the check passes on the repository);
  - the controls, each on a copy of the repository: a new symbol of devui.h with no comment (a macro, a function, a
    member of an enum or of a struct) fails, and with one it passes once the pages are generated again; a comment
    changed without generating fails; a pub fn of lib.rs with no /// fails; a broken link, a broken anchor or a link
    out of the repository fails, in a guide, in its English version and in an example's README; a guide without one
    of its numbered steps (the control of T12.7: the quickstart without the Wi-Fi step, in pt-BR and in English), or citing a
    step or an item it does not have, fails;
  - the site: one tree per version with the language in the path (DP6), every link of it to a page of the site goes to
    a file of the tree and an anchor of it, none to a .md, the links to the repository go to GitHub, and the code of an
    example's page is the very file the builds compile;
  - the Markdown renderer: raw HTML is escaped, never passed on."""

import html.parser
import io
import os
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import devui_docs  # noqa: E402

COPY = ["docs", "visual", "examples", "arduino", "ports", "bindings", "core", "README.md", "LICENSE", "NOTICE"]
SKIP = ("build", "target", "managed_components", "__pycache__", ".embuild", "sdkconfig", "sdkconfig.old")


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def run(*args):
    out = io.StringIO()
    with redirect_stdout(out):
        rc = devui_docs.main(list(args))
    return rc, out.getvalue()


class Repo(unittest.TestCase):
    def test_the_repository_passes(self):
        rc, out = run("--check")
        self.assertEqual(rc, 0, out)
        self.assertEqual(devui_docs.problems(ROOT), [])

    def test_a_run_of_macros_shares_the_comment_above_its_first_to_the_end(self):
        # the third of a run, like the second, still has the comment: the second, with none of its own, keeps the run
        text = "/* opening */\n\n/* the comment of a run */\n#define DEVUI_A 1\n#define DEVUI_B 2\n#define DEVUI_C 3\n"
        _overview, syms = devui_docs.parse_header(text)
        self.assertEqual([(s.name, s.doc) for s in syms],
                         [(n, "the comment of a run") for n in ("DEVUI_A", "DEVUI_B", "DEVUI_C")])

    def test_every_public_symbol_is_in_the_reference(self):
        _overview, syms = devui_docs.parse_header(read(os.path.join(ROOT, devui_docs.HEADER)))
        ref = read(os.path.join(ROOT, "docs", "referencia", "devui-h.md"))
        names = [s.name for s in syms] + [m[0] for s in syms for m in s.members]
        # the twelve functions of scope §6.3, and the frozen names a reader looks for
        for name in ["devui_start", "devui_stop", "devui_on_message", "devui_on_event", "devui_send", "devui_reply",
                     "devui_session_info", "devui_status", "devui_pair_begin", "devui_pair_confirm",
                     "devui_factory_reset", "devui_local", "DEVUI_STATE", "DEVUI_EV_TX_READY",
                     "DEVUI_ERR_STALE_REQUEST", "devui_config_t", "ca_pem"]:
            self.assertIn(name, names)
        for name in names:
            self.assertIn(f"`{name}`", ref, name)
        self.assertGreater(len(names), 80)  # the parser read the whole header, members included

    def test_every_pub_item_of_the_binding_is_in_its_reference(self):
        _crate, items = devui_docs.parse_rust(read(os.path.join(ROOT, devui_docs.RUST)))
        ref = read(os.path.join(ROOT, "docs", "referencia", "rust.md"))
        for it in items:
            self.assertIn(f"`{it.name}`" if it.kind != "method" else f"`{it.owner}::{it.name}`", ref)
        names = {it.name for it in items}
        for name in ["start", "send", "reply", "Config", "Message", "Event", "Error", "factory_reset"]:
            self.assertIn(name, names)


class Controls(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="devui-docs-")
        for name in COPY:
            src = os.path.join(ROOT, name)
            if os.path.isdir(src):
                shutil.copytree(src, os.path.join(self.tmp, name), ignore=shutil.ignore_patterns(*SKIP))
            else:
                shutil.copy(src, os.path.join(self.tmp, name))
        os.makedirs(os.path.join(self.tmp, "tools"))
        rc, out = run("--check", "--root", self.tmp)
        self.assertEqual(rc, 0, out)  # the copy passes before each change

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def edit(self, rel, old, new):
        path = os.path.join(self.tmp, rel)
        with open(path, encoding="utf-8", newline="") as f:
            text = f.read()
        self.assertEqual(text.count(old), 1, f"{rel}: {old!r}")
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(text.replace(old, new))

    def fails_with(self, what):
        rc, out = run("--check", "--root", self.tmp)
        self.assertEqual(rc, 1, out)
        self.assertIn(what, out)
        return out

    def test_a_new_macro_without_a_comment_fails(self):
        self.edit(devui_docs.HEADER, "\n/* devui_config_t.options",
                  "\n#define DEVUI_FOO 0x40u\n\n/* devui_config_t.options")
        self.fails_with("DEVUI_FOO sem documentação")

    def test_a_new_macro_with_a_comment_passes_once_generated(self):
        self.edit(devui_docs.HEADER, "\n/* devui_config_t.options",
                  "\n#define DEVUI_FOO 0x40u /* a flag of the test */\n\n/* devui_config_t.options")
        self.fails_with("docs/referencia/devui-h.md: desatualizado")
        rc, out = run("--root", self.tmp)
        self.assertEqual(rc, 0, out)
        rc, out = run("--check", "--root", self.tmp)
        self.assertEqual(rc, 0, out)
        ref = read(os.path.join(self.tmp, "docs", "referencia", "devui-h.md"))
        self.assertIn("### `DEVUI_FOO`", ref)
        self.assertIn("a flag of the test", ref)

    def test_a_macro_after_a_trailing_comment_does_not_borrow_it(self):
        # DEVUI_RELEASE_PORT shares the comment above DEVUI_RELEASE_HOST (a run); one after DEVUI_TEXT, whose comment is
        # its own, gets nothing
        self.edit(devui_docs.HEADER, "#define DEVUI_ACK_REQ 0x02u",
                  "#define DEVUI_FOO 0x80u\n#define DEVUI_ACK_REQ 0x02u")
        self.fails_with("DEVUI_FOO sem documentação")

    def test_a_run_ends_at_a_macro_with_its_own_comment(self):
        # DEVUI_RELEASE_PORT shares the comment above DEVUI_RELEASE_HOST; a macro with a trailing comment of its own
        # ends that run, and the one after it, with none, gets nothing
        self.edit(devui_docs.HEADER, "#define DEVUI_RELEASE_PORT 443",
                  "#define DEVUI_RELEASE_PORT 443\n#define DEVUI_BAR 1 /* its own */\n#define DEVUI_FOO 2")
        out = self.fails_with("DEVUI_FOO sem documentação")
        self.assertNotIn("DEVUI_BAR sem", out)

    def test_a_new_function_without_a_comment_fails(self):
        self.edit(devui_docs.HEADER, "\n/* F0 diagnostics, outside the twelve",
                  "\ndevui_err_t devui_foo(void);\n\n/* F0 diagnostics, outside the twelve")
        self.fails_with("devui_foo sem documentação")

    def test_a_new_enum_member_without_a_comment_fails(self):
        self.edit(devui_docs.HEADER, "    DEVUI_EV_UPDATE_ADVISED,  /* the firmware",
                  "    DEVUI_EV_FOO,\n    DEVUI_EV_UPDATE_ADVISED,  /* the firmware")
        self.fails_with("DEVUI_EV_FOO sem documentação")

    def test_a_new_struct_member_without_a_comment_fails(self):
        self.edit(devui_docs.HEADER, "    const struct devui_history *history;\n} devui_event_t;",
                  "    const struct devui_history *history;\n\n    uint32_t foo;\n} devui_event_t;")
        self.fails_with("devui_event_t.foo sem documentação")

    def test_a_renamed_symbol_leaves_no_stale_exemption(self):
        self.edit(devui_docs.HEADER, "    DEVUI_STATUS_STOPPED = 0,", "    DEVUI_STATUS_HALTED = 0,")
        out = self.fails_with("DEVUI_STATUS_HALTED sem documentação")
        self.assertIn("NO_DOC_HERE cita DEVUI_STATUS_STOPPED", out)

    def test_a_comment_changed_without_generating_fails(self):
        self.edit(devui_docs.HEADER, "Stopped, connecting or online.", "Stopped, connecting or online (changed).")
        self.fails_with("docs/referencia/devui-h.md: desatualizado")

    def test_a_pub_fn_of_the_binding_without_a_doc_fails(self):
        self.edit(devui_docs.RUST, "/// 12. The local mode", "pub fn foo() -> u8 {\n    1\n}\n\n/// 12. The local mode")
        self.fails_with("foo sem ///")

    def test_a_pub_method_of_the_binding_without_a_doc_fails(self):
        self.edit(devui_docs.RUST, "    /// The data as text,",
                  "    pub fn foo(&self) -> u8 {\n        1\n    }\n    /// The data as text,")
        self.fails_with("foo sem ///")

    def test_a_broken_link_fails(self):
        self.edit("docs/exemplo-led.md", "do SDK (`examples/led`).",
                  "do SDK ([`examples/led`](../examples/ledd/README.md)).")
        self.fails_with("docs/exemplo-led.md:")
        self.fails_with("link quebrado: não existe: ../examples/ledd/README.md")

    def test_a_broken_anchor_fails(self):
        self.edit("docs/migracao-da-tabela.md", "(exemplo-led.md#6-passar-o-wi-fi-e-pegar-o-link-de-pareamento)",
                  "(exemplo-led.md#6-passar-o-wifi)")
        self.fails_with("âncora #6-passar-o-wifi não existe em docs/exemplo-led.md")

    def test_a_broken_anchor_of_the_same_page_fails(self):
        link = "(#por-que-um-valor-foi-recusado)"
        with open(os.path.join(ROOT, "docs", "api-de-dispositivos.md"), encoding="utf-8") as f:
            line = next(i for i, x in enumerate(f, 1) if link in x)  # the page grows: its line, not a fixed number
        self.edit("docs/api-de-dispositivos.md", link, "(#por-que-foi-recusado)")
        self.fails_with(f"docs/api-de-dispositivos.md:{line}: âncora #por-que-foi-recusado não existe nesta página")

    def test_a_broken_anchor_of_the_same_english_page_fails(self):
        # the English pages had no link check at all (B18, 26/10): their own anchors, the links to other pages and
        # the anchors of those; a line number is the file's, the pt-BR mark and the note of the links' convention
        # (the second line, since 11/11) included
        self.edit("docs/en/limites.md", "](confirmacao.md)", "](#no-such-heading)")
        self.fails_with("docs/en/limites.md:22: âncora #no-such-heading não existe nesta página")

    def test_a_broken_anchor_to_an_english_page_fails(self):
        # an English page with an English version links its anchors, not the pt-BR page's
        link = "exemplo-led.md#the-codes-line-on-the-serial"
        with open(os.path.join(ROOT, "docs", "en", "changelog.md"), encoding="utf-8") as f:
            line = next(i for i, x in enumerate(f, 1) if link in x)  # the changelog grows: its line, not a fixed number
        self.edit("docs/en/changelog.md", link, "exemplo-led.md#a-linha-do-código-na-serial")
        self.fails_with(f"docs/en/changelog.md:{line}: âncora #a-linha-do-código-na-serial não existe em "
                        "docs/en/exemplo-led.md")

    def test_a_broken_link_of_an_english_page_fails(self):
        # its links go from docs/, as the site renders them (build_en), not from docs/en/
        self.edit("docs/en/limites.md", "](confirmacao.md)", "](../esp8266.md)")
        self.fails_with("docs/en/limites.md:22: link quebrado: não existe: ../esp8266.md")

    def test_a_link_out_of_the_repository_fails(self):
        self.edit("docs/migracao-da-tabela.md", "](../README.md)", "](../../thingface-hub/AGENTS.md)")
        self.fails_with("sai do repositório")

    def test_a_broken_link_of_an_example_fails(self):
        self.edit("examples/rust/README.md", "](../estado-da-placa/README.md)", "](../estado/README.md)")
        self.fails_with("examples/rust/README.md:")

    def drop_section(self, rel, head, next_head):
        """The copy's page without the section from head up to next_head."""
        path = os.path.join(self.tmp, rel)
        with open(path, encoding="utf-8", newline="") as f:
            text = f.read()
        a, b = text.index(head), text.index(next_head)
        self.assertLess(a, b)
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(text[:a] + text[b:])

    def test_a_deleted_step_fails(self):
        # the control of T12.7 (23/10): the quickstart without the step of the Wi-Fi by Improv (the 7 then, the 6 since
        # the step of the test environment left, 14/12), and the link of the migration page to its anchor taken to the
        # page; nothing caught it then
        self.drop_section("docs/exemplo-led.md", "## 6. Passar o Wi-Fi", "## 7. Criar a conta")
        self.edit("docs/migracao-da-tabela.md", "exemplo-led.md#6-passar-o-wi-fi-e-pegar-o-link-de-pareamento",
                  "exemplo-led.md")
        # the changelog links a subsection of that step too (T12.9e): taken to the page as well
        self.edit("docs/changelog.md", "exemplo-led.md#a-linha-do-código-na-serial", "exemplo-led.md")
        out = self.fails_with("docs/exemplo-led.md:")
        self.assertNotIn("âncora", out)  # the steps' check alone
        self.assertIn("a seção numerada 7 vem depois da 5", out)
        self.assertIn("cita o passo 6, mas a página não tem a seção 6", out)

    def test_a_deleted_step_of_the_english_page_fails(self):
        self.drop_section("docs/en/exemplo-led.md", "## 6. Give the Wi-Fi", "## 7. Create the account")
        out = self.fails_with("docs/en/exemplo-led.md:")
        self.assertIn("a seção numerada 7 vem depois da 5", out)
        self.assertIn("cita o passo 6, mas", out)

    def test_a_cited_item_that_does_not_exist_fails(self):
        self.edit("docs/exemplo-led.md", "Abra o link do e-mail do passo 7.2", "Abra o link do e-mail do passo 7.7")
        self.fails_with("cita o passo 7.7, mas a seção 7 não tem o item 7")

    def test_a_cited_step_past_the_last_fails(self):
        self.edit("docs/exemplo-led.md", "(passos 6 e 7); o dispositivo antigo", "(passos 6 e 11); o dispositivo antigo")
        self.fails_with("cita o passo 11, mas a página não tem a seção 11")

    def test_a_page_without_numbered_steps_may_cite_another_pages(self):
        # the English migracao-da-tabela.md cites the quickstart's step 6, and has no numbered sections of its own
        self.assertIn("step 6 of the", read(os.path.join(self.tmp, "docs", "en", "migracao-da-tabela.md")))
        self.assertEqual(devui_docs.step_problems("x.md", "# T\n\nVeja o passo 7 do quickstart.\n"), [])
        # and with numbered sections, a citation inside code is no citation
        md = "# T\n\n## 1. Um\n\nO `passo 9` e:\n\n```\npasso 9\n```\n\n## 2. Dois\n\nVolte ao passo 1.\n"
        self.assertEqual(devui_docs.step_problems("x.md", md), [])

    def test_a_generated_page_edited_by_hand_fails(self):
        self.edit("docs/exemplos.md", "# Exemplos", "# Exemplos!")
        self.fails_with("docs/exemplos.md: desatualizado")


class English(unittest.TestCase):
    """F2 T12.5: every hand-written guide has its English version, which names the pt-BR text it came from; a pt-BR page
    changed without its English one puts the mark on the English page (the check only says so)."""

    def site(self):
        out = tempfile.mkdtemp(prefix="devui-site-en-")
        self.addCleanup(shutil.rmtree, out, True)
        rc, log = run("--site", out, "--root", self.tmp)
        self.assertEqual(rc, 0, log)
        return os.path.join(out, devui_docs.EN, devui_docs.version(self.tmp)), log

    # the copy and the helpers of the controls, without running their tests again
    setUp, tearDown, edit, fails_with = Controls.setUp, Controls.tearDown, Controls.edit, Controls.fails_with

    def test_a_guide_without_its_english_version_fails(self):
        os.remove(os.path.join(self.tmp, "docs", "en", "limites.md"))
        self.fails_with("falta a versão en de docs/limites.md")

    def test_an_english_page_without_the_mark_fails(self):
        self.edit("docs/en/limites.md", "<!-- pt-BR: ", "<!-- pt: ")
        self.fails_with("docs/en/limites.md: a primeira linha deve ser")

    def test_a_pt_br_page_changed_puts_the_mark_on_its_english_page_only(self):
        tree, _log = self.site()
        self.assertNotIn("behind its Portuguese version", read(os.path.join(tree, "limites.html")))
        self.edit("docs/limites.md", "# Limites e números medidos", "# Limites e números medidos (revisto)")
        rc, out = run("--check", "--root", self.tmp)
        self.assertEqual(rc, 0, out)
        self.assertIn("docs/en/limites.md", out)
        tree, _log = self.site()
        self.assertIn("behind its Portuguese version", read(os.path.join(tree, "limites.html")))
        self.assertNotIn("behind its Portuguese version", read(os.path.join(tree, "confirmacao.html")))


class LinkCollector(html.parser.HTMLParser):
    def __init__(self):
        super().__init__()
        self.links, self.ids = [], set()

    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        if "id" in a:
            self.ids.add(a["id"])
        if tag in ("a", "link") and "href" in a:
            self.links.append(a["href"])


class Site(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = tempfile.mkdtemp(prefix="devui-site-")
        rc, log = run("--site", cls.out)
        assert rc == 0, log
        cls.tree = os.path.join(cls.out, devui_docs.LANG, devui_docs.version(ROOT))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.out, ignore_errors=True)

    def parsed(self, path):
        p = LinkCollector()
        p.feed(read(path))
        return p

    def test_one_tree_per_version_with_the_language_in_the_path(self):
        self.assertTrue(os.path.isfile(os.path.join(self.tree, "index.html")))
        self.assertRegex(os.path.relpath(self.tree, self.out).replace(os.sep, "/"), r"^pt-BR/\d+\.\d+$")
        index = read(os.path.join(self.out, "index.html"))
        self.assertIn(f'url={devui_docs.LANG}/{devui_docs.version(ROOT)}/', index)
        for page in ["quickstart.html", "esquema.html", "exemplo-led.html", "migracao-da-tabela.html", "exemplos/index.html", "exemplos/ola.html",
                     "exemplos/formulario.html", "exemplos/painel.html", "referencia/devui-h.html",
                     "referencia/rust.html"]:
            self.assertTrue(os.path.isfile(os.path.join(self.tree, page)), page)

    def test_every_link_of_the_site_leads_somewhere(self):
        pages = {}
        for d, _dirs, files in os.walk(self.tree):
            for f in files:
                if f.endswith(".html"):
                    pages[os.path.normpath(os.path.join(d, f))] = self.parsed(os.path.join(d, f))
        self.assertGreater(len(pages), 10)
        for path, p in pages.items():
            for href in p.links:
                with self.subTest(page=os.path.relpath(path, self.tree), href=href):
                    if href.startswith("https://"):
                        # the page library's public repository (docs/aparencia.md: its simulator), the Arduino library's
                        # (docs/arduino.md: its .zip), and nothing else
                        self.assertTrue(href.startswith(devui_docs.REPO_URL + "/") or "github.com/thingface-com" not in href
                                        or href in ("https://github.com/thingface-com/thingface-js",
                                                    "https://github.com/thingface-com/thingface-arduino"))
                        continue
                    self.assertNotRegex(href, r"\.md(#|$)")  # every page of the site is .html
                    target, _, frag = href.partition("#")
                    dest = os.path.normpath(os.path.join(os.path.dirname(path), target)) if target else path
                    self.assertTrue(os.path.isfile(dest), dest)
                    if frag:
                        self.assertIn(frag, pages[dest].ids)

    def test_an_examples_code_is_the_file_the_build_compiles(self):
        page = read(os.path.join(self.tree, "exemplos", "formulario.html"))
        for rel in ["examples/formulario/main/main.c", "arduino/examples/Formulario/Formulario.ino",
                    "examples/formulario/web/index.html"]:
            src = read(os.path.join(ROOT, rel)).rstrip("\n")
            self.assertIn(html_escape(src), page, rel)

    def test_links_to_the_repository_go_to_github(self):
        p = self.parsed(os.path.join(self.tree, "migracao-da-tabela.html"))
        self.assertIn(f"{devui_docs.REPO_URL}/blob/{devui_docs.SOURCE_REF}/ports/esp-idf/devui/partitions.csv", p.links)


def html_escape(text):
    import html as h
    return h.escape(text)


class Renderer(unittest.TestCase):
    def render(self, md):
        return devui_docs.md_html(md, lambda t: t)

    def test_raw_html_is_escaped(self):
        out = self.render('Texto <script>alert(1)</script> e <img src=x onerror=alert(1)>\n\n<b>x</b>')
        self.assertNotIn("<script>", out)
        self.assertNotIn("<img", out)
        self.assertNotIn("<b>", out)
        self.assertIn("&lt;script&gt;", out)

    def test_code_is_escaped_and_kept(self):
        out = self.render("```c\nif (a < b && c) { x = \"<y>\"; }\n```")
        self.assertIn("<pre><code class=\"language-c\">if (a &lt; b &amp;&amp; c) { x = &quot;&lt;y&gt;&quot;; }"
                      "</code></pre>", out)

    def test_a_table_inside_a_list_item(self):
        out = self.render("- Item:\n\n  | a | b |\n  |---|---|\n  | 1 | 2 |\n\n  depois.\n- Outro")
        self.assertIn("<ul><li><p>Item:</p>\n<table><thead><tr><th>a</th><th>b</th></tr></thead>", out)
        self.assertIn("<p>depois.</p></li><li>Outro</li></ul>", out)

    def test_anchors_are_githubs(self):
        out = self.render("# Do zero ao LED na página\n## 7. Passar o Wi-Fi\n## 7. Passar o Wi-Fi")
        self.assertIn('id="do-zero-ao-led-na-página"', out)
        self.assertIn('id="7-passar-o-wi-fi"', out)
        self.assertIn('id="7-passar-o-wi-fi-1"', out)

    def test_inline(self):
        out = self.render("Um `a<b` e **forte** e [link](x.md#y) e <https://exemplo.com> e um \\* solto.")
        self.assertIn("<code>a&lt;b</code>", out)
        self.assertIn("<strong>forte</strong>", out)
        self.assertIn('<a href="x.md#y">link</a>', out)
        self.assertIn('<a href="https://exemplo.com">https://exemplo.com</a>', out)
        self.assertIn("um * solto", out)

    def test_md_escape_keeps_code_and_rustdoc_links(self):
        self.assertEqual(devui_docs.md_escape("a *b* [`Error`] `x*y` <z>"), "a \\*b\\* `Error` `x*y` \\<z>")


if __name__ == "__main__":
    unittest.main()

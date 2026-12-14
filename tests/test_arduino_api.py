#!/usr/bin/env python3
"""The Arduino layer's public methods are the functions of devui.h with the C names (decision of 15/10, DP30 of the
F2): each method is its function's name without the devui_ prefix, in camelCase (devui_factory_reset is
factoryReset), but for begin, the devui_start of the hello world of scope §6.3; no method without its function, no
public function of devui.h without its method (the test hooks of CONFIG_DEVUI_TEST_HOOKS aside).

    python tests/test_arduino_api.py"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHELL = os.path.join(ROOT, "arduino", "src", "DevUI.h")
API = os.path.join(ROOT, "ports", "esp-idf", "devui", "include", "devui.h")
# the one name the scope fixes apart from the rule (§6.3: DevUI.begin(DEVUI_BUNDLE))
RENAMED = {"devui_start": "begin"}


def camel(c_name):
    first, *rest = c_name[len("devui_"):].split("_")
    return first + "".join(w.capitalize() for w in rest)


def shell_methods(text):
    """The public methods of DevUIClass (its typedefs aside)."""
    body = text[text.index("class DevUIClass"):]
    public = body[body.index("public:"):body.index("private:")]
    public = re.sub(r"/\*.*?\*/|//[^\n]*", "", public[len("public:"):], flags=re.S)
    out = set()
    for decl in public.split(";"):  # one declaration per statement, however many share a line
        decl = decl.strip()
        if not decl or decl.startswith("typedef"):
            continue
        m = re.match(r"[\w\s*&:<>,]+?\b(\w+)\s*\(", decl)
        if m is None:
            raise ValueError(f"declaração que o teste não entende em DevUI.h: {decl!r}")
        out.add(m.group(1))
    return out


def c_functions(text):
    """The public functions of devui.h, those under #if CONFIG_DEVUI_TEST_HOOKS aside."""
    text = re.sub(r"#if CONFIG_DEVUI_TEST_HOOKS.*?#endif", "", text, flags=re.S)
    return set(re.findall(r"^(?:const\s+)?\w+\s*\*?\s*(devui_\w+)\(", text, re.M))


def main():
    with open(SHELL, encoding="utf-8") as f:
        methods = shell_methods(f.read())
    with open(API, encoding="utf-8") as f:
        funcs = c_functions(f.read())
    want = {RENAMED.get(c, camel(c)): c for c in funcs}
    bad = 0
    for m in sorted(methods - set(want)):
        print(f"DevUI.{m}: nenhuma função devui_* de devui.h tem esse nome (a regra: o nome C sem o prefixo, em "
              "camelCase)")
        bad += 1
    for m in sorted(set(want) - methods):
        print(f"{want[m]}: sem o método DevUI.{m}")
        bad += 1
    if len(funcs) < 13 or "devui_start" not in funcs:  # the twelve and devui_device_id: a parser that read nothing
        print(f"devui.h: só {len(funcs)} funções lidas: {sorted(funcs)}")
        bad += 1
    if bad:
        return 1
    print(f"{len(methods)} métodos, cada um a sua função de devui.h: "
          + ", ".join(f"{m}={want[m]}" for m in sorted(methods)))
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Every event of the ESP-IDF port's queues has its case in handle() (test of 31/10): devui_local() queued
EV_LOCAL_START, handle() had no case for it, the event fell in the default, call_done was never given and the app
waited until ESP_ERR_TIMEOUT. The port does not run on the PC, so the check is on its source, per build:

    python tests/test_port_events.py [<devui_esp.c>]

For each set of the CONFIG_DEVUI_* options of the file (none, all, each one alone, each one off), with a small
preprocessor that keeps only the code of that build (an #if on anything else keeps both branches):
1. every EV_* of ev_kind_t named in the code outside its enum and outside handle() (queued, compared, waited for) has a
   `case` in handle() of that same build (an #if around the case that the sender does not have is the same mistake);
2. every EV_* that call_task / call_task_with queue is in the case group that runs run_call and gives call_done (the
   caller waits on it).
The checks are also run against copies of the source with a case taken out, moved under another #if, or moved out of
the run_call group: each must be refused (the control that the check finds what it looks for)."""

import itertools
import os
import re
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PORT = os.path.join(ROOT, "ports", "esp-idf", "devui", "devui_esp.c")

OPTION = re.compile(r"\bCONFIG_DEVUI_\w+")
DIRECTIVE = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$")
EV = re.compile(r"\bEV_[A-Z0-9_]+\b")
LABEL = re.compile(r"\b(?:case\s+(EV_[A-Z0-9_]+)|default)\s*:")
CALL = re.compile(r"\bcall_task(?:_with)?\s*\(\s*(EV_[A-Z0-9_]+)")


def strip_comments(src):
    """Comments and string literals out, the lines kept (a comment may name an EV_*)."""
    out, i, n = [], 0, len(src)
    while i < n:
        if src.startswith("/*", i):
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("\n" * src.count("\n", i, j))
            i = j
        elif src.startswith("//", i):
            j = src.find("\n", i)
            i = n if j < 0 else j
        elif src[i] == '"':
            j = i + 1
            while j < n and src[j] != '"':
                j += 2 if src[j] == chr(92) else 1
            out.append('""')
            i = j + 1
        elif src[i] == "'":
            j = i + 1
            while j < n and src[j] != "'":
                j += 2 if src[j] == chr(92) else 1
            out.append("' '")
            i = j + 1
        else:
            out.append(src[i])
            i += 1
    return "".join(out)


def evaluate(expr, on):
    """True or False for an expression only of CONFIG_DEVUI_* (and defined()); None for any other."""
    expr = re.sub(r"\bdefined\s*\(\s*(\w+)\s*\)|\bdefined\s+(\w+)", lambda m: m.group(1) or m.group(2), expr).strip()
    for word in re.findall(r"[A-Za-z_]\w*", expr):
        if not word.startswith("CONFIG_DEVUI_"):
            return None
    py = OPTION.sub(lambda m: "1" if m.group(0) in on else "0", expr)
    py = py.replace("&&", " and ").replace("||", " or ")
    py = re.sub(r"!(?!=)", " not ", py)
    try:
        return bool(eval(py, {"__builtins__": {}}, {}))  # noqa: S307: only 0, 1, and, or, not, parentheses
    except SyntaxError:
        return None


def build(src, on):
    """The lines of the build with the options `on` (the directives become blank lines)."""
    lines, stack, active = [], [], True
    for line in src.split("\n"):
        m = DIRECTIVE.match(line)
        if not m:
            lines.append(line if active else "")
            continue
        kind, rest = m.group(1), m.group(2).strip()
        if kind in ("if", "ifdef", "ifndef"):
            if kind == "if":
                v = evaluate(rest, on)
            else:
                name = rest.split()[0]
                v = (name in on) if name.startswith("CONFIG_DEVUI_") else None
                if v is not None and kind == "ifndef":
                    v = not v
            parent = active
            if not parent:
                stack.append({"parent": parent, "taken": True, "unknown": False})
                active = False
            elif v is None:
                stack.append({"parent": parent, "taken": False, "unknown": True})
                active = True
            else:
                stack.append({"parent": parent, "taken": v, "unknown": False})
                active = v
        elif kind == "elif":
            top = stack[-1]
            if not top["parent"]:
                active = False
            elif top["unknown"]:
                active = True
            elif top["taken"]:
                active = False
            else:
                v = evaluate(rest, on)
                if v is None:
                    top["unknown"] = True
                    active = True
                else:
                    top["taken"] = v
                    active = v
        elif kind == "else":
            top = stack[-1]
            active = top["parent"] and (top["unknown"] or not top["taken"])
        else:
            active = stack.pop()["parent"]
        lines.append("")
    if stack:
        raise ValueError("an #if without its #endif")
    return "\n".join(lines)


def block(src, start):
    """The braces' body that starts at or after `start`: (begin, end) of the text between { and }."""
    i = src.index("{", start)
    depth = 0
    for j in range(i, len(src)):
        if src[j] == "{":
            depth += 1
        elif src[j] == "}":
            depth -= 1
            if depth == 0:
                return i + 1, j
    raise ValueError("a brace without its pair")


def kinds(src):
    m = re.search(r"typedef\s+enum\s*\{", src)
    end = src.index("}", m.end())
    if not re.match(r"\}\s*ev_kind_t\s*;", src[end:]):
        raise ValueError("ev_kind_t not found")
    return set(EV.findall(src[m.end():end])), (m.start(), end)


def problems(source, on):
    """What the build with the options `on` gets wrong, in words; empty if nothing."""
    src = build(strip_comments(source), on)
    known, (e0, e1) = kinds(src)
    h = re.search(r"\bstatic\s+void\s+handle\s*\(\s*ev_t\s*\*\s*\w+\s*,\s*uint32_t\s+\w+\s*\)\s*\{", src)
    if h is None:
        return ["handle() not found"]
    b0, b1 = block(src, h.start())
    body = src[b0:b1]
    # the case groups: labels with nothing between them, then their body up to the next label
    groups, labels, last = [], [], None
    for m in LABEL.finditer(body):
        if last is not None and body[last:m.start()].strip():
            groups.append((labels, body[last:m.start()]))
            labels = []
        labels.append(m.group(1) or "default")
        last = m.end()
    if labels:
        groups.append((labels, body[last:]))
    cases = {k for ls, _ in groups for k in ls if k != "default"}
    calls = {k for ls, text in groups if "run_call(" in text and re.search(r"xSemaphoreGive\s*\(\s*s\.call_done", text)
             for k in ls}
    outside = src[:e0] + src[e1:h.start()] + src[b1:]
    used = {k for k in EV.findall(outside) if k in known}
    out = ["%s is used but handle() has no case for it" % k for k in sorted(used - cases)]
    out += ["%s is a call (call_task) outside the run_call group of handle()" % k
            for k in sorted(set(CALL.findall(outside)) - calls)]
    return out


def configurations(source):
    options = sorted(set(OPTION.findall("\n".join(l for l in source.split("\n") if DIRECTIVE.match(l)))))
    every = set(options)
    out = [set(), set(every)]
    out += [{o} for o in options]
    out += [every - {o} for o in options]
    return out


def check(source):
    """Each problem once, with how many of the builds have it and the one of them with the fewest options."""
    found = {}
    for on in configurations(source):
        for p in problems(source, on):
            found.setdefault(p, []).append(on)
    out = []
    for p, builds in sorted(found.items()):
        least = min(builds, key=lambda b: (len(b), sorted(b)))
        out.append("%s (%d of the builds; e.g. with %s)" % (p, len(builds), ", ".join(sorted(least)) or
                                                             "no CONFIG_DEVUI_*"))
    return out


class PortEvents(unittest.TestCase):
    maxDiff = None

    @classmethod
    def setUpClass(cls):
        with open(PORT, encoding="utf-8") as f:
            cls.src = f.read()

    def test_every_event_has_its_case(self):
        self.assertEqual(check(self.src), [])

    def test_the_local_calls_are_seen(self):
        # the check looks where the test defect was: with the local mode, devui_local's event is a call
        on = {"CONFIG_DEVUI_LOCAL"}
        src = build(strip_comments(self.src), on)
        self.assertIn("EV_LOCAL_START", CALL.findall(src))
        self.assertIn("EV_LOCAL_RENEW", CALL.findall(src))

    def _cases(self):
        h = self.src.index("static void handle(ev_t *e")
        b0, b1 = block(self.src, h)
        return h, b0, b1

    def test_control_case_taken_out(self):
        _, b0, b1 = self._cases()
        body = self.src[b0:b1]
        for k in sorted(set(re.findall(r"case\s+(EV_[A-Z0-9_]+)\s*:", body))):
            mutated = self.src[:b0] + re.sub(r"case\s+%s\s*:" % k, "", body, count=1) + self.src[b1:]
            self.assertTrue(any(k in p for p in check(mutated)), "%s taken out and not seen" % k)

    def test_control_case_under_another_if(self):
        # EV_LOCAL_SEND's case under CONFIG_DEVUI_VAULT: the local build without the vault queues it and drops it
        _, b0, b1 = self._cases()
        body = self.src[b0:b1].replace("#if CONFIG_DEVUI_LOCAL\n    case EV_LOCAL_SEND:",
                                       "#if CONFIG_DEVUI_VAULT\n    case EV_LOCAL_SEND:", 1)
        self.assertNotEqual(body, self.src[b0:b1], "the case of EV_LOCAL_SEND moved: update the control")
        found = check(self.src[:b0] + body + self.src[b1:])
        self.assertTrue(any(p.startswith("EV_LOCAL_SEND is used") and "e.g. with CONFIG_DEVUI_LOCAL)" in p
                            for p in found), found)

    def test_control_call_out_of_its_group(self):
        # EV_PAIR_BEGIN with a case of its own that does not give call_done: the caller would wait for nothing
        _, b0, b1 = self._cases()
        body = self.src[b0:b1]
        mutated_body = re.sub(r"case\s+EV_PAIR_BEGIN\s*:", "", body, count=1)
        own = "case EV_PAIR_BEGIN:\n        break;\n    case EV_STOP:"
        mutated_body = mutated_body.replace("case EV_STOP:", own, 1)
        found = check(self.src[:b0] + mutated_body + self.src[b1:])
        self.assertTrue(any("EV_PAIR_BEGIN is a call" in p for p in found), found)

    def test_preprocessor(self):
        text = "a\n#if CONFIG_DEVUI_X\nb\n#elif CONFIG_DEVUI_Y\nc\n#else\nd\n#endif\n#if SOC_Z\ne\n#else\nf\n#endif\n"
        self.assertEqual(build(text, {"CONFIG_DEVUI_X"}).split(), ["a", "b", "e", "f"])
        self.assertEqual(build(text, {"CONFIG_DEVUI_Y"}).split(), ["a", "c", "e", "f"])
        self.assertEqual(build(text, set()).split(), ["a", "d", "e", "f"])
        self.assertEqual(build("#if !CONFIG_DEVUI_X && CONFIG_DEVUI_Y\ng\n#endif\n", {"CONFIG_DEVUI_Y"}).split(), ["g"])


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        PORT = sys.argv.pop(1)
    unittest.main()

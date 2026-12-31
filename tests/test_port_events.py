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
the run_call group: each must be refused (the control that the check finds what it looks for).

And the order of the factory reset in this port and in the ESP8266's (ResetOrder), and the answer that only read in
both (ReadOnlyReply)."""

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


class ResetOrder(unittest.TestCase):
    """The order the factory reset asks of the two boards' ports (devui_conn.h, devui_reset_begin; spec §6.4): what it is
    goes to the storage before the UNPAIR and the erase; the start ends one that was cut before it looks at the product
    and at the key; and the mark of another product's firmware is stored only once the key was changed."""

    ESP8266 = os.path.join(ROOT, "arduino", "src", "devui_esp8266.cpp")

    def body(self, src, name):
        m = re.search(r"^[\w ]*\b%s\([^;{]*\)\s*\{" % name, src, re.M)
        self.assertIsNotNone(m, name)
        b0, b1 = block(src, m.start())
        return src[b0:b1]

    def in_order(self, text, *names):
        at = [text.find(x) for x in names]
        self.assertNotIn(-1, at, names)
        self.assertEqual(at, sorted(at), names)

    def test_the_order(self):
        for path, run in ((PORT, "reset_in_task"), (self.ESP8266, "factory_reset")):
            with self.subTest(os.path.basename(path)), open(path, encoding="utf-8") as f:
                src = strip_comments(f.read())
                self.in_order(self.body(src, "devui_start"), "reset_resume()", "product_check()", "load_or_create_key()")
                self.in_order(self.body(src, run), "devui_reset_begin(", "devui_conn_unpair(", "rc = erase_data(*kind)")
                self.in_order(self.body(src, "erase_data"), "kind == DEVUI_RESET_NEW_KEY", "devui_reset_end(",
                              "DEVUI_EV_UNPAIRED")
                other = src[src.index("%s(DEVUI_RESET_PRODUCT" % run):]
                self.in_order(other, "== DEVUI_RESET_NEW_KEY", "product_mark")

    def test_inside_a_callback_it_waits_for_the_return(self):
        """devui_factory_reset inside a callback: the core is in the middle of what called it, so the reset is only
        written (a restart right after is ended by the next start) and runs in the SDK's own turn, never there."""
        for path, run in ((PORT, "reset_in_task"), (self.ESP8266, "factory_reset")):
            with self.subTest(os.path.basename(path)), open(path, encoding="utf-8") as f:
                src = strip_comments(f.read())
                ask = self.body(src, "reset_ask")
                self.in_order(ask, "!s.resetting", "s.owner_event != 0u", "DEVUI_STORE_OWNER_GEN_KEY", "devui_reset_begin(",
                              "s.reset_asked = true")
                self.in_order(self.body(src, "e_owner_changed"), "s.owner_event = owner_gen", "emit_ev(", "s.owner_event = 0u")
                self.assertNotRegex(ask, r"erase_data|devui_conn_|%s\(" % run)
                self.in_order(self.body(src, run), "s.reset_asked = false", "s.resetting = true", "devui_reset_begin(",
                              "erase_data(*kind)", "s.resetting = false")
        with open(PORT, encoding="utf-8") as f:
            src = strip_comments(f.read())
        self.in_order(self.body(src, "devui_factory_reset"), "== s.task", "return reset_ask()", "call_task(EV_RESET)")
        self.assertRegex(self.body(src, "drain_app"), r"^[^{}]*reset_turn\(\);[^{}]*while[^{}]*\{[^{}]*handle\([^{}]*reset_turn\(\);")
        # an app that sends without a pause fills the queue again behind each message: only what was there when it began, and the
        # network's events in a row end in time for the tick
        self.assertRegex(self.body(src, "drain_app"), r"n = uxQueueMessagesWaiting\(s\.q_app\);[^{}]*while \(n-- > 0 && ")
        self.assertRegex(self.body(src, "task"), r"for \(n = 0; [^{}]*esp_timer_get_time\(\) < end &&[^{}]*\{\s*handle\(&e, 0\);\s*drain_app\(\);")
        self.in_order(self.body(src, "task"), "devui_conn_tick(", "report_closed(0)", "reset_turn()", "wdt_feed()")
        with open(self.ESP8266, encoding="utf-8") as f:
            src = strip_comments(f.read())
        self.in_order(self.body(src, "devui_factory_reset"), "s.in_poll || s.in_call", "return reset_ask()",
                      "factory_reset(0u")
        self.in_order(self.body(src, "poll"), "s.reset_asked", "!s.running", "step()", "s.in_poll = false",
                      "after_callbacks()")
        self.in_order(self.body(src, "after_callbacks"), "if (s.reset_asked)", "factory_reset(0u", "do_stop()")

    def test_the_esp8266_applies_the_zone_out_of_the_yield(self):
        """poll may run inside a yield() of the sketch, over what it has on its 4 KB stack: there the port only marks
        the preferences. tzset and the app's callback run between two loop() (schedule_function), the zone first; and
        a stop before that turn does not lose the event (devui_start keeps the mark; the factory reset drops it)."""
        with open(self.ESP8266, encoding="utf-8") as f:
            src = strip_comments(f.read())
        take = self.body(src, "e_prefs")
        self.assertIn("s.prefs_due = true", take)
        self.assertNotRegex(take, r"tz_apply|tz_restore|tzset|emit")
        self.in_order(self.body(src, "poll"), "s.in_poll = false", "schedule_function(prefs_turn)", "after_callbacks()")
        self.assertNotRegex(self.body(src, "poll"), r"prefs_turn\(\)")
        self.in_order(self.body(src, "prefs_turn"), "s.in_poll || s.in_call", "s.prefs_due = false", "s.in_poll = true",
                      "tz_apply(", "emit_ev(", "s.in_poll = false", "after_callbacks()")
        self.assertNotIn("prefs_due", self.body(src, "devui_start"))
        self.assertIn("s.prefs_due = false", self.body(src, "erase_data"))

    def test_the_notice_leaves_before_the_socket_goes(self):
        """The UNPAIR of a reset made offline goes in the SDK's own turn, right before the close (devui_conn.c,
        reset_hello_ack). On the ESP8266 the close of that turn hands the socket to a phase of its own instead of
        dropping it, and reads no frame there; on the ESP32 the closer waits for the cloud's close (its timeout)."""
        with open(self.ESP8266, encoding="utf-8") as f:
            src = strip_comments(f.read())
        close = self.body(src, "t_close")
        self.in_order(close, "unpair_sent", "OP_LINGER", "return;", "drop_socket()")
        self.assertRegex(close, r"unpair_sent\s*&&\s*!s\.in_call")
        turn = self.body(src, "linger_turn")
        self.in_order(turn, "tx_pump()", "linger_look(", "drop_socket()", "report_closed(")
        self.assertNotRegex(turn, r"ws_process|devui_conn_on_message|on_readable|\bdelay\(")
        self.assertRegex(self.body(src, "step"), r"OP_LINGER\)\s*\{\s*linger_turn\(\)")
        with open(PORT, encoding="utf-8") as f:
            src = strip_comments(f.read())
        self.assertNotIn("esp_websocket_client_destroy", self.body(src, "t_close"))
        closer = self.body(src, "closer_task")
        self.in_order(closer, "esp_websocket_client_close", "client_free(c)")
        self.assertIn("esp_websocket_client_destroy", self.body(src, "client_free"))


class Comments(unittest.TestCase):
    def test_no_comment_opens_inside_another(self):
        """A path as devui/*.c in a comment is a /* to the compiler, which warns about it in the build of who uses the SDK."""
        inside = []
        for folder in ("adapters", "arduino/src", "core", "examples", "ports"):
            for at, _, names in os.walk(os.path.join(ROOT, folder)):
                for name in (n for n in names if re.search(r"\.(c|h|cpp|hpp|ino)$", n)):
                    with open(os.path.join(at, name), encoding="utf-8", errors="replace") as f:
                        src = f.read()
                    for m in re.finditer(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/', src, re.S):
                        if m[0].startswith("/*") and "/*" in m[0][2:]:
                            inside.append("%s:%d" % (name, src.count("\n", 0, m.start()) + 1))
        self.assertEqual(inside, [])


class ReadOnlyReply(ResetOrder):
    """devui_reply_read_only (P91, spec §3.1) is devui_reply with one mark more, in the two boards' ports: one body for
    both, the mark handed to the core with the request's TEXT, and to a local tab never. What the core does with it is
    in test_conn.c."""

    test_the_order = test_inside_a_callback_it_waits_for_the_return = test_the_notice_leaves_before_the_socket_goes = None

    def test_one_body_and_the_mark(self):
        for path, out in ((PORT, "queue_out(EV_REPLY,"), (self.ESP8266, "devui_conn_reply(")):
            with self.subTest(os.path.basename(path)), open(path, encoding="utf-8") as f:
                src = strip_comments(f.read())
                self.assertEqual(self.body(src, "devui_reply").split(), "return reply_out(req, data, len, 0);".split())
                self.assertEqual(self.body(src, "devui_reply_read_only").split(),
                                 "return reply_out(req, data, len, DEVUI_F_READ_ONLY);".split())
                body = " ".join(self.body(src, "reply_out").split())
                self.assertEqual(body.count("mark"), 1)
                self.assertRegex(body, re.escape(out) + r"[^;]*\(uint8_t\)\(\(req->flags & DEVUI_F_TEXT\) \| mark\)")


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        PORT = sys.argv.pop(1)
    unittest.main()

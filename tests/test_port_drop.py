#!/usr/bin/env python3
"""How the ESP-IDF port lets go of a connection (ports/esp-idf/devui/devui_esp.c): one that went silent cost ~6 KB each time
until 1.32.2, and one dropped with no memory for its closer task left the fragments of a message behind.

And what stays of a message in the WebSocket client's buffer, with a schema: nothing, served or not (Data).

The port does not run on the PC, so its own functions are taken out of the source, as they are, and compiled with an
ESP-IDF of the test, where a client counts what was freed and a task is run when the test says: alive (its destroy returns),
or stuck (its destroy never does, and in the SDK's task that is the end of the product). The controls are the same source
with the mistake put back: each must fail.

    CC=gcc python tests/test_port_drop.py        skipped (77) with no GCC or Clang"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from test_port_events import PORT, block  # noqa: E402

CC = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
CC = None if CC and re.fullmatch(r"cl(\.exe)?", os.path.basename(CC), re.I) else CC
FUNCTIONS = ("devui_esp_msg_free", "closer_done", "stop_owed_check", "client_free", "closer_task", "cur_out", "closer_start", "drop_ws", "silent_turn",
             "drop_silent", "watch_ws")

BEFORE = r"""
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "devui_waits.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s, linha %d: %s\n", now_in, __LINE__, #x); exit(1); } } while (0)
#define ESP_LOGW(...) ((void)0)
#define TAG 0
#define pdMS_TO_TICKS(x) (x)
#define pdPASS 1
#define taskENTER_CRITICAL(l) (locked++)
#define taskEXIT_CRITICAL(l) (locked--)
#define free give
typedef void *TaskHandle_t;
typedef int mbedtls_x509_crt;
typedef struct { bool stuck, gone; } ws_t;
typedef ws_t *esp_websocket_client_handle_t;
typedef int *esp_transport_handle_t;
enum { DEVUI_STATUS_STOPPED = 9, DEVUI_STATUS_ONLINE = 1, DEVUI_OFFLINE_SILENT, DEVUI_OFFLINE_STOPPED };

static const char *now_in = "";
static int locked, taken, notified, closed, reported;
static int64_t clock_us;
static bool no_task, at_once, in_closer;
static jmp_buf out;

static void *take(size_t n) { taken++; return calloc(1, n); }
static void (give)(void *p)
{
#undef free
    if (p != NULL) {
        taken--;
        free(p);
    }
#define free give
}
/* with a schema, what a message half arrived had is zeroed before it goes */
static int wiped;
static void wipe(const uint8_t *p, size_t n) { (void)p; wiped += (int)n; }
static void (*s_wipe)(const uint8_t *data, size_t len);
static int64_t esp_timer_get_time(void) { return clock_us; }
static bool wdt_pause(void) { return true; }
static void wdt_resume(bool on) { (void)on; }
static void xTaskNotifyGive(TaskHandle_t t) { (void)t; notified++; }
static void vTaskDelete(TaskHandle_t t) { (void)t; }
static int esp_websocket_client_close_with_code(ws_t *h, int code, const char *d, int n, int t)
{
    (void)h, (void)code, (void)d, (void)n, (void)t;
    closed++;
    return 0;
}
static void esp_websocket_client_destroy(ws_t *h)
{
    if (h->stuck) {
        CHECK(in_closer); /* in the SDK's task: the product stops here for good */
        longjmp(out, 1);
    }
    give(h);
}
static void esp_transport_destroy(int *t) { give(t); }
static void mbedtls_x509_crt_free(mbedtls_x509_crt *c) { taken -= *c; *c = 0; }
static void why(int cause, int code) { (void)cause, (void)code; }
static void report_closed(int code) { (void)code; reported++; }
static void devui_conn_stop(void *c) { (void)c; }
static void db_stop(void) {}
static void fetch_stop(void) {}
static int xTaskCreate(void (*f)(void *), const char *name, int stack, void *arg, int priority, TaskHandle_t *t);
"""

AFTER = r"""
static struct { void (*f)(void *); void *arg; } tasks[16];
static int n_tasks;

static void run(void (*f)(void *), void *arg)
{
    in_closer = true;
    if (setjmp(out) == 0) {
        f(arg);
    }
    in_closer = false;
}
static int xTaskCreate(void (*f)(void *), const char *name, int stack, void *arg, int priority, TaskHandle_t *t)
{
    (void)name, (void)stack, (void)priority, (void)t;
    CHECK(locked == 0);
    if (no_task) {
        return 0;
    }
    if (at_once) { /* on the other core, or above in priority: it ends before the create returns */
        run(f, arg);
    } else {
        tasks[n_tasks].f = f;
        tasks[n_tasks++].arg = arg;
    }
    return pdPASS;
}
static void run_tasks(void)
{
    for (int i = 0; i < n_tasks; i++) {
        run(tasks[i].f, tasks[i].arg);
    }
    n_tasks = 0;
}
static void turn(int64_t ms)
{
    clock_us += ms * 1000;
    silent_turn();
    stop_owed_check();
    if (s.running) {
        watch_ws();
    }
}
static client_t *connect_(bool stuck)
{
    client_t *c = take(sizeof *c);
    c->h = take(sizeof *c->h);
    c->h->stuck = stuck;
    c->ws = take(4), c->ssl = take(4), c->rx = take(100), c->frag = take(100);
    c->rx_len = 60, c->frag_len = 40;
    c->roots = 1, taken++;
    CHECK(s.cur == NULL);
    s.cur = c;
    s.running = true;
    s.status = DEVUI_STATUS_ONLINE;
    s.last_event_ms = clock_us / 1000;
    return c;
}
#define ONE 7 /* what a client takes */
static void start(const char *name)
{
    now_in = name;
    memset(&s, 0, sizeof s);
    s.silence_ms = 105000;
    taken = reported = notified = closed = n_tasks = 0;
    no_task = at_once = false;
    clock_us = 1000000;
}

int main(void)
{
    for (int k = 0; k < 2; k++) {
        start("a nuvem que ficou muda, tres vezes");
        at_once = k == 1;
        for (int i = 0; i < 3; i++) {
            (void)connect_(false);
            turn(104999);
            CHECK(s.cur != NULL && reported == i);
            turn(1);
            CHECK(s.cur == NULL && reported == i + 1 && closed == i); /* no close frame to who does not answer */
            (void)connect_(false); /* the core is back before the old one ended: that one's end leaves this alone */
            run_tasks();
            CHECK(s.cur != NULL && taken == ONE && s.closers == 0);
            drop_ws(1000);
            run_tasks();
            CHECK(taken == 0 && s.closers == 0 && closed == i + 1);
        }

        start("a tarefa do WebSocket travada");
        at_once = k == 1;
        (void)connect_(true);
        turn(105000);
        run_tasks();
        CHECK(s.cur == NULL && reported == 1 && taken == ONE && s.closers == 1);
        (void)connect_(false); /* the product goes on */
        turn(1000);
        CHECK(s.cur != NULL);
        stop();
        run_tasks();
        CHECK(taken == ONE && s.status != DEVUI_STATUS_STOPPED);
        turn(DEVUI_ESP_STOP_WAIT_MAX_MS - 1);
        CHECK(s.status != DEVUI_STATUS_STOPPED);
        turn(1);
        CHECK(s.status == DEVUI_STATUS_STOPPED);

        start("sem memoria para a tarefa, travada ou nao");
        at_once = k == 1;
        no_task = true;
        (void)connect_(false);
        turn(105000);
        (void)connect_(true); /* the last to come is the first to go: stuck, it does not hold the other */
        turn(105000);
        CHECK(s.cur == NULL && reported == 2 && taken == 2 * ONE && s.closers == 2);
        no_task = false;
        turn(10); /* not at each turn */
        CHECK(taken == 2 * ONE && n_tasks == 0);
        turn(1000);
        run_tasks();
        CHECK(s.silent == NULL && taken == ONE && s.closers == 1);

        start("devui_stop logo depois");
        at_once = k == 1;
        no_task = true;
        (void)connect_(false);
        turn(105000);
        stop();
        CHECK(!s.running && s.status != DEVUI_STATUS_STOPPED); /* its memory is not back */
        no_task = false;
        turn(1000);
        run_tasks();
        CHECK(s.status == DEVUI_STATUS_STOPPED && taken == 0);
    }

    start("uma queda comum");
    connect_(false)->notify = &s;
    drop_ws(1000);
    CHECK(s.cur == NULL && taken == ONE);
    run_tasks();
    CHECK(taken == 0 && s.closers == 0 && closed == 1 && notified == 1);
    CHECK(wiped == 0); /* no schema */
    s_wipe = wipe;
    (void)connect_(false);
    drop_ws(1000);
    run_tasks();
    CHECK(taken == 0 && wiped == 100);
    s_wipe = NULL;
    drop_ws(0);
    drop_silent();
    CHECK(n_tasks == 0 && s.closers == 0);

    start("uma queda comum, sem memoria para a tarefa");
    no_task = true;
    (void)connect_(false);
    stop();
    CHECK(taken == 0 && s.closers == 0 && s.status == DEVUI_STATUS_STOPPED);
    CHECK(locked == 0);
    return 0;
}
"""


def program(src):
    """The harness around the port's own functions, and around the EV_STOP of its handle()."""
    m = re.search(r"typedef struct client \{.*?\} client_t;\n", src, re.S)
    parts = [m[0], "static struct { client_t *cur, *silent; uint8_t closers; bool stop_owed, running, close_pending;"
                   " int64_t stop_at, silent_at, last_event_ms; uint32_t silence_ms, reported_gen, gen; int status; void *conn; } s;\n"]
    for name in FUNCTIONS:
        f = re.search(r"^(?:static )?[\w ]+\*?%s\([^;{]*\)\s*\{" % name, src, re.M)
        parts.append(src[f.start():block(src, f.start())[1] + 1] + "\n")
    at = src.index("if (s.running) {", src.index("case EV_STOP:", src.index("static void handle(")))
    parts.append("static void stop(void)\n{\n" + src[at:block(src, at)[1] + 1] + "\n}\n")
    return BEFORE + "#include <string.h>\n" + "".join(parts) + AFTER


@unittest.skipUnless(CC, "no GCC nor Clang")
class Drop(unittest.TestCase):
    program = staticmethod(lambda src: program(src))

    @classmethod
    def setUpClass(cls):
        with open(PORT, encoding="utf-8") as f:
            cls.src = f.read()

    def said(self, src):
        """What the first check that failed says; empty when all of them passed."""
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
            c, exe = os.path.join(d, "drop.c"), os.path.join(d, "drop.exe")
            with open(c, "w", encoding="utf-8", newline="\n") as f:
                f.write(self.program(src))
            r = subprocess.run([CC, "-std=gnu11", "-Wall", "-Wextra", "-g", "-I", os.path.dirname(PORT), c, "-o", exe],
                               capture_output=True, text=True, encoding="utf-8", errors="replace")
            self.assertEqual(r.returncode, 0, r.stderr)
            r = subprocess.run([exe], capture_output=True, text=True, encoding="utf-8", errors="replace")
            self.assertEqual(r.returncode != 0, bool(r.stderr), r)
            return r.stderr

    def test_the_port(self):
        self.assertEqual(self.said(self.src), "")

    def test_controls(self):
        for old, new, where in (
                ("    drop_silent();\n    report", "    s.cur = NULL;\n    report", "muda"),  # 1.32.2: abandoned
                ("    drop_silent();\n    report", "    drop_ws(0);\n    report", "sem memoria para a tarefa, travada"),
                ("    devui_esp_msg_free(c->frag, c->frag_len);\n    free(c);", "    free(c);", "muda"),
                ("    devui_esp_msg_free(c->frag, c->frag_len);\n    free(c);", "    free(c->frag);\n    free(c);", "uma queda comum"),
                ("*next = c->next; /*", "*next = NULL; /*", "sem memoria para a tarefa, travada"),
                ("            s.silent_at = esp_timer_get_time() + 1000000;\n", "", "sem memoria para a tarefa, travada")):
            with self.subTest(new):
                self.assertEqual(self.src.count(old), 1, old)
                self.assertIn(where, self.said(self.src.replace(old, new)))

ASK = r"""
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "linha %d: %s\n", __LINE__, #x); exit(1); } } while (0)
enum { ESP_OK, DEVUI_ERR_HAS_OWNER, ESP_ERR_INVALID_STATE, DEVUI_OK = 0, DEVUI_ERR_OWNED = -1 };
enum { EV_PAIR_ASK = 1 };
typedef struct { int kind; } ev_t;
static struct { bool pair_active, owned; int codes; } conn;
static struct { bool running, product_reset; __typeof__(conn) *conn; } s = {.running = true, .conn = &conn};
static void (*s_wipe)(void);
static bool s_pair_asked;
static int posted;
static void post(const ev_t *e) { posted += e->kind == EV_PAIR_ASK; }
static void schema(void) {}
static int devui_conn_pair_begin(__typeof__(conn) *c)
{
    if (c->owned) {
        return DEVUI_ERR_OWNED;
    }
    c->pair_active = true;
    c->codes++; /* a new one each time: the cloud takes one a minute */
    return DEVUI_OK;
}
static void online(void) { ONLINE }
static void asked(void) { ASKED }
static int begin(void) { int rc; BEGIN }
int main(void)
{
    online();
    CHECK(posted == 0); /* no schema: the program asks, as always */
    s_wipe = schema;
    s.product_reset = true;
    online();
    CHECK(posted == 0); /* this connection is about to end */
    s.product_reset = false;
    online();
    CHECK(posted == 1);
    asked();
    CHECK(conn.codes == 1);
    CHECK(begin() == ESP_OK && conn.codes == 1); /* the program's own call, late: it has the code already */
    CHECK(begin() == ESP_OK && conn.codes == 2);
    asked(); /* a reconnection: the core sends the same one */
    CHECK(conn.codes == 2);
    conn.pair_active = false, conn.owned = true;
    asked();
    CHECK(begin() == DEVUI_ERR_HAS_OWNER && conn.codes == 2);
    conn.owned = false; /* unlinked in the portal */
    asked();
    CHECK(conn.codes == 3);
    return 0;
}
"""


@unittest.skipUnless(CC, "no GCC nor Clang")
class PairingCode(unittest.TestCase):
    """With a schema the board shows its pairing code with no line of the program for it, as on the Arduino."""

    said = Drop.said
    program = staticmethod(lambda src: ask_program(src))

    def test_the_port_and_controls(self):
        with open(PORT, encoding="utf-8") as f:
            src = f.read()
        self.assertEqual(self.said(src), "")
        for old, new, where in (("if (s_wipe != NULL && !s.product_reset) {", "if (!s.product_reset) {", "posted == 0"),
                                ("            s_pair_asked = devui_conn_pair_begin(s.conn) == DEVUI_OK;",
                                 "            (void)devui_conn_pair_begin(s.conn);", "conn.codes == 1"),
                                ("if (s.running && !s.conn->pair_active) {", "if (s.running) {", "conn.codes == 2")):
            with self.subTest(new):
                self.assertEqual(src.count(old), 1, old)
                self.assertIn(where, self.said(src.replace(old, new)))


def ask_program(src):
    online = re.search(r"#ifndef DEVUI_THING_START[^\n]*\n(        if \(.*?)#endif", src, re.S)[1]
    asked = re.search(r"case EV_PAIR_ASK:[^\n]*\n(.*?)        break;", src, re.S)[1]
    begin = re.search(r"\n(    if \(s_pair_asked\) \{.*?)\n\}\n", src, re.S)[1]
    return ASK.replace("ONLINE }", online + "}").replace("ASKED }", asked + "}").replace("BEGIN }", begin + "}")


DATA = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s, linha %d: %s\n", now_in, __LINE__, #x); exit(1); } } while (0)
#define DEVUI_ESP_MAX_FRAME 64
enum { EV_TEXT = 1, EV_OVERSIZE, EV_MSG };
typedef struct { int kind; uint32_t gen; uint8_t *buf; size_t len; } ev_t;
typedef struct { uint8_t op_code; bool fin; const char *data_ptr; int data_len, payload_len, payload_offset; } esp_websocket_event_data_t;
typedef void *TaskHandle_t;
typedef int mbedtls_x509_crt;
typedef int *esp_websocket_client_handle_t;
typedef int *esp_transport_handle_t;
static const char *now_in = "";
static struct { uint32_t lost_gen; } s;
static int no_memory, last;
static void (*s_wipe)(const uint8_t *data, size_t len);
static void wipe(const uint8_t *p, size_t n) { memset((void *)(uintptr_t)p, 0, n); }
static void *app_alloc(size_t n) { return no_memory ? NULL : malloc(n); }
static void *app_realloc(void *p, size_t n) { return no_memory ? NULL : realloc(p, n); }
static void post(const ev_t *e);
"""

DATA_AFTER = r"""
static void post(const ev_t *e) { last = e->kind; devui_esp_msg_free(e->buf, e->len); }

static client_t c;
static char room[80]; /* the client's buffer, filled again by each event */
static void event(uint8_t op, bool fin, int at, int n, int whole)
{
    esp_websocket_event_data_t d = {.op_code = op, .fin = fin, .data_ptr = room, .data_len = n, .payload_len = whole, .payload_offset = at};
    memset(room, 'S', sizeof room);
    last = 0;
    ws_data(&c, &d);
}
static int left(void)
{
    int k, n = 0;
    for (k = 0; k < (int)sizeof room; k++) {
        n += room[k] != 0;
    }
    return n;
}
#define REST(n) ((int)sizeof room - (n)) /* past the event's bytes, nothing is touched */

int main(void)
{
    esp_websocket_event_data_t none = {.op_code = 2, .fin = true};
    c.gen = 7;
    now_in = "sem esquema";
    event(2, true, 0, 20, 20);
    CHECK(last == EV_MSG && left() == REST(0));
    s_wipe = wipe;
    now_in = "atendida";
    event(2, true, 0, 20, 20);
    CHECK(last == EV_MSG && left() == REST(20));
    now_in = "em pedacos";
    event(2, true, 0, 20, 30);
    CHECK(last == 0 && left() == REST(20));
    event(2, true, 20, 10, 30);
    CHECK(last == EV_MSG && left() == REST(10));
    event(2, false, 0, 20, 20);
    CHECK(last == 0 && left() == REST(20));
    event(0, true, 0, 5, 5);
    CHECK(last == EV_MSG && left() == REST(5));
    now_in = "de texto";
    event(1, true, 0, 20, 20);
    CHECK(last == EV_TEXT && left() == REST(20));
    now_in = "grande demais";
    event(2, true, 0, 20, DEVUI_ESP_MAX_FRAME + 1);
    CHECK(last == EV_OVERSIZE && left() == REST(20));
    event(2, true, 20, 20, DEVUI_ESP_MAX_FRAME + 1); /* and the rest of it, which finds no buffer */
    CHECK(last == 0 && left() == REST(20));
    event(2, false, 0, 40, 40);
    event(0, true, 0, 40, 40);
    CHECK(last == EV_OVERSIZE && left() == REST(40));
    now_in = "sem memoria";
    no_memory = 1;
    event(2, true, 0, 20, 20);
    CHECK(last == 0 && s.lost_gen == 7 && left() == REST(20));
    no_memory = 0;
    s.lost_gen = 0;
    event(2, false, 0, 20, 30);
    no_memory = 1; /* now for the fragments' own buffer */
    event(2, false, 20, 10, 30);
    CHECK(last == 0 && s.lost_gen == 7 && left() == REST(10));
    now_in = "do cliente";
    event(8, true, 0, 20, 20); /* its code is read after the event */
    CHECK(last == 0 && left() == REST(0));
    event(9, true, 0, 20, 20);
    CHECK(last == 0 && left() == REST(0));
    now_in = "vazia";
    no_memory = 0;
    ws_data(&c, &none);
    CHECK(last == EV_MSG);
    return 0;
}
"""


@unittest.skipUnless(CC, "no GCC nor Clang")
class Data(unittest.TestCase):
    """With a schema, the WebSocket client's buffer keeps nothing of a message, whatever became of it: it may be a password."""

    said = Drop.said
    program = staticmethod(lambda src: data_program(src))

    def test_the_port_and_controls(self):
        with open(PORT, encoding="utf-8") as f:
            src = f.read()
        self.assertEqual(self.said(src), "")
        call = "    ws_take(c, d);\n    if (s_wipe != NULL && "
        copy = "        memcpy(c->rx + d->payload_offset, d->data_ptr, (size_t)d->data_len);\n"
        early = "        s_wipe((const uint8_t *)d->data_ptr, (size_t)d->data_len);\n"
        for old, new, where in ((call, "    ws_take(c, d);\n    if (0 && ", "atendida"),
                                (call, "    ws_take(c, d);\n    if (", None),  # called with no schema: the program falls
                                (call, "    ws_take(c, d);\n    if (last != EV_TEXT && s_wipe != NULL && ", "de texto"),
                                (call, "    ws_take(c, d);\n    if (last != EV_OVERSIZE && s_wipe != NULL && ", "grande demais"),
                                (call, "    ws_take(c, d);\n    if (s.lost_gen == 0 && s_wipe != NULL && ", "sem memoria"),
                                (" && d->op_code <= 0x2 && d->data_ptr", " && d->data_ptr", "do cliente")):
            with self.subTest(new):
                self.assertEqual(src.count(old), 1, old)
                if where is None:
                    with self.assertRaises(AssertionError):
                        self.said(src.replace(old, new))
                else:
                    self.assertIn(where, self.said(src.replace(old, new)))
        with self.subTest("1.34.0"):  # zeroed only after the copy
            old = src.replace(call, "    ws_take(c, d);\n    if (0 && ").replace(copy, copy + "        if (s_wipe != NULL)\n    " + early)
            self.assertIn("de texto", self.said(old))


def data_program(src):
    m = re.search(r"typedef struct client \{.*?\} client_t;\n", src, re.S)
    parts = [m[0]]
    for name in ("devui_esp_msg_free", "ws_take", "ws_data"):
        f = re.search(r"^(?:static )?void %s\([^;{]*\)\s*\{" % name, src, re.M)
        parts.append(src[f.start():block(src, f.start())[1] + 1] + "\n")
    return DATA + "".join(parts) + DATA_AFTER


if __name__ == "__main__":
    if not CC:
        print("sem GCC nem Clang: pulado")
        sys.exit(77)
    unittest.main()

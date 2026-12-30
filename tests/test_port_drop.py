#!/usr/bin/env python3
"""How the ESP-IDF port lets go of a connection (ports/esp-idf/devui/devui_esp.c): one that went silent cost ~6 KB each time
until 1.32.2, and one dropped with no memory for its closer task left the fragments of a message behind.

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
FUNCTIONS = ("closer_done", "stop_owed_check", "client_free", "closer_task", "cur_out", "closer_start", "drop_ws", "silent_turn",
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
        f = re.search(r"^static [\w ]+\*?%s\([^;{]*\)\s*\{" % name, src, re.M)
        parts.append(src[f.start():block(src, f.start())[1] + 1] + "\n")
    at = src.index("if (s.running) {", src.index("case EV_STOP:", src.index("static void handle(")))
    parts.append("static void stop(void)\n{\n" + src[at:block(src, at)[1] + 1] + "\n}\n")
    return BEFORE + "#include <string.h>\n" + "".join(parts) + AFTER


@unittest.skipUnless(CC, "no GCC nor Clang")
class Drop(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PORT, encoding="utf-8") as f:
            cls.src = f.read()

    def said(self, src):
        """What the first check that failed says; empty when all of them passed."""
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as d:
            c, exe = os.path.join(d, "drop.c"), os.path.join(d, "drop.exe")
            with open(c, "w", encoding="utf-8", newline="\n") as f:
                f.write(program(src))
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
                ("    free(c->frag);\n    free(c);", "    free(c);", "muda"),
                ("*next = c->next; /*", "*next = NULL; /*", "sem memoria para a tarefa, travada"),
                ("            s.silent_at = esp_timer_get_time() + 1000000;\n", "", "sem memoria para a tarefa, travada")):
            with self.subTest(new):
                self.assertEqual(self.src.count(old), 1, old)
                self.assertIn(where, self.said(self.src.replace(old, new)))


if __name__ == "__main__":
    if not CC:
        print("sem GCC nem Clang: pulado")
        sys.exit(77)
    unittest.main()

/* The computer port's system layer and data folder (ports/pc/src/os.h, store.h), on Linux and on Windows.
 *   test_pc_os <empty folder>          the checks
 *   test_pc_os hold <folder>           opens the folder, says "aberta" and waits to be killed (tests/test_pc_store.py)
 *   test_pc_os hammer <folder>         writes values over one another until it is killed
 *   test_pc_os look <folder>           0: the value is whole; 3: none; 4: damaged; 5: the folder is in use */
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "os.h"
#include "store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) \
    do { \
        if (!(c)) { \
            fails++; \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); \
        } \
    } while (0)

/* --- threads and waits ---------------------------------------------------------------------------------------------- */
static os_mutex_t *mu;
static os_cond_t *cv;
static int count;
static uintptr_t other;

static void add(void *arg)
{
    int i;
    for (i = 0; i < 20000; i++) {
        os_mutex_lock(mu);
        count++;
        os_mutex_unlock(mu);
    }
    os_mutex_lock(mu);
    *(int *)arg = 1;
    other = os_thread_self();
    os_cond_broadcast(cv);
    os_mutex_unlock(mu);
}

static void test_threads(void)
{
    int a = 0, b = 0;
    uint64_t t0;
    os_thread_t *x, *y;
    mu = os_mutex_new();
    cv = os_cond_new();
    x = os_thread_start(add, &a);
    y = os_thread_start(add, &b);
    CHECK(x != NULL && y != NULL);
    os_mutex_lock(mu);
    while (!a || !b) {
        if (!os_cond_wait_ms(cv, mu, 5000)) {
            break;
        }
    }
    CHECK(a && b && count == 40000);
    t0 = os_mono_ms();
    CHECK(!os_cond_wait_ms(cv, mu, 60) || os_mono_ms() - t0 < 60); /* the time passes with nobody waking it */
    CHECK(os_mono_ms() - t0 < 2000);
    os_mutex_unlock(mu);
    os_thread_join(x);
    os_thread_join(y);
    CHECK(other != 0 && other != os_thread_self());
    os_cond_free(cv);
    os_mutex_free(mu);
    CHECK(os_unix_ms() > 1700000000000u); /* the wall clock, in milliseconds since 1970 */
}

static os_waker_t wk;
static os_flag_t cancel;
static void wake_later(void *arg)
{
    os_sleep_ms(80);
    os_flag_set(&cancel, arg != NULL);
    os_wake(&wk);
}

static void test_net(void)
{
    os_wait_t w[2] = {{OS_NO_SOCK, OS_READ, 0}, {0, OS_READ, 0}};
    os_thread_t *t;
    uint64_t t0;
    os_sock_t s;
    int one = 1;
    CHECK(os_net_init() && os_waker_open(&wk));
    w[1].sock = wk.rd;
    t0 = os_mono_ms();
    CHECK(os_wait(w, 2, 60) == 0 && os_mono_ms() - t0 >= 40);
    t = os_thread_start(wake_later, NULL);
    t0 = os_mono_ms();
    CHECK(os_wait(w, 2, 5000) == 1 && w[1].got == OS_READ && w[0].got == 0);
    CHECK(os_mono_ms() - t0 < 2000);
    os_thread_join(t);
    os_wake(&wk);
    os_wake(&wk);
    os_wake_clear(&wk);
    CHECK(os_wait(w, 2, 0) == 0); /* drained whole */
    /* a port nobody listens to: refused, not hung */
    t0 = os_mono_ms();
    s = os_tcp_connect("127.0.0.1", 1, 4000, &wk, &cancel);
    CHECK(s == OS_NO_SOCK && os_mono_ms() - t0 < 4500);
    /* an address that never answers (RFC 5737): the stop ends it long before its time */
    t = os_thread_start(wake_later, &one);
    t0 = os_mono_ms();
    s = os_tcp_connect("192.0.2.1", 443, 20000, &wk, &cancel);
    CHECK(s == OS_NO_SOCK && os_mono_ms() - t0 < 3000);
    os_thread_join(t);
    os_flag_set(&cancel, false);
    CHECK(os_tcp_connect("nome.que.nao.existe.invalid", 443, 3000, &wk, &cancel) == OS_NO_SOCK);
    os_waker_close(&wk);
}

/* --- the data folder ------------------------------------------------------------------------------------------------ */
static void flip(const char *dir, const char *name, long at)
{
    char p[600];
    FILE *f;
    int c;
    snprintf(p, sizeof p, "%s/%s", dir, name);
    f = fopen(p, "r+b");
    CHECK(f != NULL);
    if (f != NULL) {
        fseek(f, at, SEEK_SET);
        c = fgetc(f);
        fseek(f, at, SEEK_SET);
        fputc(c ^ 1, f);
        fclose(f);
    }
}

static bool has_text(const char *dir, const char *name, const char *text)
{
    char p[600];
    uint8_t *b = NULL;
    size_t n = 0, i, t = strlen(text);
    bool yes = false;
    snprintf(p, sizeof p, "%s/%s", dir, name);
    CHECK(os_read_file(p, &b, &n, 100000) == OS_OK);
    for (i = 0; b != NULL && i + t <= n; i++) {
        yes = yes || memcmp(b + i, text, t) == 0;
    }
    free(b);
    return yes;
}

static void test_store(const char *root)
{
    char dir[500], p[600], b[64];
    store_t *s = NULL, *s2 = NULL;
    size_t n;
    FILE *f;
    static uint8_t big[STORE_VALUE_MAX + 1];
    /* a folder of folders, with a name out of ASCII, in UTF-8 on both systems */
    snprintf(dir, sizeof dir, "%s/um/pr\xC3\xA9" "dio \xE2\x82\xAC", root);
    CHECK(store_open(dir, &s) == STORE_OK);
    CHECK(store_open(dir, &s2) == STORE_IN_USE); /* also from the same program */
    if (s == NULL) {
        return;
    }
    n = sizeof b;
    CHECK(store_get(s, "devui.key", b, &n, true) == STORE_NOT_FOUND);
    CHECK(store_put(s, "devui.key", "segredo-de-teste", 16, true) == STORE_OK);
    CHECK(store_put(s, "devui.win", "\1\2\3\4", 4, false) == STORE_OK);
    CHECK(store_put(s, "vazio", "", 0, false) == STORE_OK);
    n = sizeof b;
    CHECK(store_get(s, "devui.key", b, &n, true) == STORE_OK && n == 16 && memcmp(b, "segredo-de-teste", 16) == 0);
    n = sizeof b;
    CHECK(store_get(s, "devui.win", b, &n, false) == STORE_OK && n == 4 && b[3] == 4);
    n = sizeof b;
    CHECK(store_get(s, "vazio", b, &n, false) == STORE_OK && n == 0);
    n = 15; /* no room */
    CHECK(store_get(s, "devui.key", b, &n, true) == STORE_ERR);
    n = sizeof b; /* a secret asked as plain, and the other way round */
    CHECK(store_get(s, "devui.key", b, &n, false) == STORE_DAMAGED);
    n = sizeof b;
    CHECK(store_get(s, "devui.win", b, &n, true) == STORE_DAMAGED);
#ifdef _WIN32
    CHECK(!has_text(dir, "devui.key.bin", "segredo-de-teste")); /* DPAPI */
#else
    CHECK(has_text(dir, "devui.key.bin", "segredo-de-teste"));
#endif
    CHECK(has_text(dir, "devui.win.bin", "\1\2\3\4"));
    CHECK(!store_exposed(s, "devui.key"));
    /* names that would leave the folder, or that the lock and the temporaries use */
    CHECK(store_put(s, "../fora", "x", 1, false) == STORE_ERR && store_put(s, "a/b", "x", 1, false) == STORE_ERR);
    CHECK(store_put(s, "", "x", 1, false) == STORE_ERR && store_put(s, ".oculto", "x", 1, false) == STORE_ERR);
    CHECK(store_put(s, "grande", big, sizeof big, false) == STORE_ERR);
    CHECK(store_put(s, "grande", big, sizeof big - 1, false) == STORE_OK);
    /* what a cut leaves behind: a temporary, never read, and written over */
    snprintf(p, sizeof p, "%s/devui.win.bin.tmp", root);
    f = fopen(p, "wb");
    if (f != NULL) {
        fputs("meio", f);
        fclose(f);
    }
    CHECK(store_put(s, "devui.win", "\5\6\7\10", 4, false) == STORE_OK);
    /* a lock let go comes back; what was kept is there */
    store_close(s);
    s = NULL;
    CHECK(store_open(dir, &s) == STORE_OK);
    n = sizeof b;
    CHECK(s != NULL && store_get(s, "devui.win", b, &n, false) == STORE_OK && b[0] == 5);
    CHECK(store_del(s, "devui.win") == STORE_OK && store_del(s, "devui.win") == STORE_OK);
    n = sizeof b;
    CHECK(store_get(s, "devui.win", b, &n, false) == STORE_NOT_FOUND);
    store_close(s);
    /* damage, byte by byte of each part: told as damage, never as "there is none" */
    snprintf(dir, sizeof dir, "%s/dano", root);
    CHECK(store_open(dir, &s) == STORE_OK);
    {
        static const long AT[] = {0, 4, 8, 39, 40, 45};
        size_t i;
        for (i = 0; i < sizeof AT / sizeof *AT; i++) {
            CHECK(store_put(s, "k", "abcdefgh", 8, false) == STORE_OK);
            flip(dir, "k.bin", AT[i]);
            n = sizeof b;
            CHECK(store_get(s, "k", b, &n, false) == STORE_DAMAGED);
        }
        snprintf(p, sizeof p, "%s/k.bin", dir);
        f = fopen(p, "wb"); /* cut short, and empty */
        if (f != NULL) {
            fwrite("TFD1", 1, 4, f);
            fclose(f);
        }
        n = sizeof b;
        CHECK(store_get(s, "k", b, &n, false) == STORE_DAMAGED);
        f = fopen(p, "wb");
        if (f != NULL) {
            fclose(f);
        }
        n = sizeof b;
        CHECK(store_get(s, "k", b, &n, false) == STORE_DAMAGED);
    }
    store_close(s);
    CHECK(store_open("", &s) == STORE_ERR);
    snprintf(p, sizeof p, "%s/dano/k.bin/dentro", root); /* below a file */
    CHECK(store_open(p, &s) == STORE_ERR);
}

/* A value the hammer writes: n, and 3,000 bytes that follow from it. */
#define VAL 3004u
static void value(uint8_t *b, uint32_t n)
{
    size_t i;
    memcpy(b, &n, 4);
    for (i = 4; i < VAL; i++) {
        b[i] = (uint8_t)(n * 31u + i);
    }
}

int main(int argc, char **argv)
{
    static uint8_t b[VAL], want[VAL];
    store_t *s = NULL;
    uint32_t n = 0;
    size_t len = sizeof b;
    int rc;
    if (argc == 2) {
        test_threads();
        test_net();
        test_store(argv[1]);
        printf("%s\n", fails == 0 ? "ok" : "FALHOU");
        return fails == 0 ? 0 : 1;
    }
    if (argc != 3) {
        return 2;
    }
    rc = store_open(argv[2], &s);
    if (rc != STORE_OK) {
        return rc == STORE_IN_USE ? 5 : 1;
    }
    if (strcmp(argv[1], "look") == 0) {
        rc = store_get(s, "valor", b, &len, true);
        store_close(s);
        if (rc != STORE_OK) {
            return rc == STORE_NOT_FOUND ? 3 : 4;
        }
        memcpy(&n, b, 4);
        value(want, n);
        printf("%u\n", (unsigned)n);
        return len == VAL && memcmp(b, want, VAL) == 0 ? 0 : 4;
    }
    printf("aberta\n");
    fflush(stdout);
    if (strcmp(argv[1], "hammer") == 0) {
        for (;;) {
            value(b, ++n);
            if (store_put(s, "valor", b, VAL, true) != STORE_OK) {
                return 1;
            }
        }
    }
    for (;;) {
        os_sleep_ms(1000);
    }
}

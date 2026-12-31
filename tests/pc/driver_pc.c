/* A program of the SDK on a computer driven by lines on its input, for tests/test_pc_sdk.py: a command a line, and on the
 * output one line per answer ("rc <command> <value>") and per event ("ev ...", "msg ..."). */
#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#define chdir _chdir
#include <psapi.h>
#define pausa(ms) Sleep(ms)
#else
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#define pausa(ms) nanosleep(&(struct timespec){(ms) / 1000, (long)((ms) % 1000) * 1000000L}, NULL)
#endif
#include "casa_thing.h"
#include "devui.h"
#include "devui_file.h"
#include "thermostat_contract.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static char g_dir[600], g_host[100] = "gw.teste", g_ca[600], g_key[100], *g_pem;
static uint8_t *g_ui, *g_ui_man;
static size_t g_ui_size, g_ui_man_size;
static int g_local_port;
static char g_local_addr[64];
static int g_port, g_echo, g_stop_on, g_reset_on, g_reset_msg, g_reset_db, g_fill;
static volatile int g_unpaired;
static devui_msg_t g_kept;
static bool g_vault, g_keep_product, g_quiet;

static void out(const char *fmt, ...)
{
    char b[2200];
    va_list a;
    int n;
    va_start(a, fmt);
    n = vsnprintf(b, sizeof b - 1, fmt, a);
    va_end(a);
    if (n < 0 || n >= (int)sizeof b - 1) {
        n = (int)sizeof b - 2;
    }
    b[n] = '\n';
    fwrite(b, 1, (size_t)n + 1u, stdout); /* one call a line: the threads do not mix */
    fflush(stdout);
}

/* What the program spent of processor (ms) and holds of memory (KB). */
static void spent(unsigned long *ms, unsigned long *kb)
{
#ifdef _WIN32
    FILETIME a, b, k, u;
    PROCESS_MEMORY_COUNTERS m;
    GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    *ms = (unsigned long)(((ULONGLONG)k.dwLowDateTime + u.dwLowDateTime) / 10000u); /* a test's: under 7 minutes */
    K32GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m);
    *kb = (unsigned long)(m.PagefileUsage / 1024u);
#else
    struct timespec t;
    long all = 0, rss = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    *ms = (unsigned long)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
    if (f != NULL) {
        if (fscanf(f, "%ld %ld", &all, &rss) != 2) {
            rss = 0;
        }
        fclose(f);
    }
    *kb = (unsigned long)rss * 4u;
#endif
}

static void on_log(int level, const char *msg, void *ctx)
{
    (void)ctx;
    if (!g_quiet) {
        out("log %d %s", level, msg);
    }
}

static unsigned sum(const uint8_t *p, size_t n)
{
    unsigned h = 2166136261u;
    while (n-- > 0) {
        h = (h ^ *p++) * 16777619u;
    }
    return h;
}

static void on_msg(const devui_msg_t *m, void *ctx)
{
    (void)ctx;
    if ((m->flags & DEVUI_REQUEST) != 0) { /* before the line: who reads it may answer at once */
        g_kept = *m;
        g_kept.data = NULL;
    }
    out("msg %u %u %02x %lu %08x %.*s", (unsigned)m->session, (unsigned)m->id, (unsigned)m->flags, (unsigned long)m->len,
        sum(m->data, m->len), m->len < 80 ? (int)m->len : 0, (const char *)m->data);
    if (g_reset_msg) {
        g_reset_msg = 0;
        out("rc reset-no-evento %x", (unsigned)devui_factory_reset());
    }
    if ((m->flags & DEVUI_REQUEST) != 0) {
        if (g_echo) {
            devui_err_t rc = g_echo == 2 ? devui_reply_read_only(m, m->data, m->len) : devui_reply(m, m->data, m->len);
            if (rc != DEVUI_OK) {
                out("rc eco %x", (unsigned)rc);
            }
        }
    }
}

static int g_die;
static void morre(void)
{
    if (g_die) {
        fflush(stdout);
        _Exit(0);
    }
}

static void on_ev(const devui_event_t *e, void *ctx)
{
    static const char *const N[] = {"ONLINE", "OFFLINE", "SESSION_OPEN", "SESSION_CLOSE", "PAIR_CODE", "PAIR_BUTTON", "PAIRED",
                                    "UNPAIRED", "BUNDLE_SYNCED", "BUNDLE_REJECTED", "TX_READY", "DUPLICATE", "CLOCK_SET",
                                    "UPDATE_ADVISED", "OWNER_CHANGED", "TRUST_ORDER", "PAIR_CODE_ACCEPTED", "PREFS",
                                    "HISTORY_SAMPLE", "HISTORY_WANT", "HISTORY_STORED"};
    (void)ctx;
    if (e->type == DEVUI_EV_PHONE) {
        out("ev PHONE %u [%s] %llu %02x", (unsigned)e->phone->kind, e->phone->alarm != NULL ? e->phone->alarm : "NULL",
            (unsigned long long)e->phone->at_ms, e->phone->user != NULL ? (unsigned)e->phone->user[7] : 0u);
        return;
    }
    out("ev %s s=%u papel=%u r=%u c=%u cod=%s url=%s ttl=%u ger=%lu tz=%s", N[e->type], (unsigned)e->session, (unsigned)e->role,
        (unsigned)e->result, (unsigned)e->close_code, e->pair_code != NULL ? e->pair_code : "-",
        e->pair_url != NULL ? e->pair_url : "-", (unsigned)e->pair_ttl_s, (unsigned long)e->owner_gen,
        e->prefs != NULL ? e->prefs->time_zone : "-");
    if (e->type == DEVUI_EV_UNPAIRED) {
        g_unpaired = 1;
        pausa(5); /* the thread that waits for it goes ahead of the one in the reset */
    }
    if (g_stop_on == (int)e->type + 1) {
        g_stop_on = 0;
        out("rc parar-no-evento %x", (unsigned)devui_stop());
    }
    if (g_reset_on == (int)e->type + 1) {
        g_reset_on = 0;
        out("rc reset-no-evento %x", (unsigned)devui_factory_reset());
        morre();
    }
}

static int g_alarm_bad = -1;

static bool one_alarm(uint16_t i, devui_alarm_t *out, void *ctx)
{
    static char id[17]; /* until the next call, as devui.h asks */
    (void)ctx;
    snprintf(id, sizeof id, "a-%u", (unsigned)(i & 0xFFu));
    out->id = i == g_alarm_bad ? "A" : id;
    out->text = "tomar o remédio";
    out->route = i % 2u != 0u ? "remedios" : "/remedios"; /* both go with the '/' */
    out->hour = 7;
    out->minute = 30;
    out->days = 0x7F;
    return true;
}

static void on_alarms(const devui_alarms_result_t *r, void *ctx)
{
    (void)ctx;
    out("alarmes %u %d %u %u %u %u [%s]", (unsigned)r->status, (int)r->sent, (unsigned)r->bad, (unsigned)r->n,
        (unsigned)r->version, (unsigned)r->phones, r->tag);
}

static void on_db(const devui_db_result_t *r, void *ctx)
{
    out("db %s %u %u %lu %.*s", (const char *)ctx, (unsigned)r->status, (unsigned)r->queued, (unsigned long)r->retry_after_ms,
        (int)r->len, r->answer != NULL ? r->answer : "");
    if (g_reset_db) {
        g_reset_db = 0;
        out("rc reset-no-evento %x", (unsigned)devui_factory_reset());
    }
}

static void on_call(const devui_call_result_t *r, void *ctx)
{
    (void)ctx;
    out("call %u %u %.*s", (unsigned)r->status, (unsigned)r->text, (int)r->len, r->data != NULL ? (const char *)r->data : "");
}

static void on_fetch(const devui_fetch_event_t *e, void *ctx)
{
    (void)ctx;
    out("fetch %u %u %u %lu %lu %08x", (unsigned)e->kind, (unsigned)e->result, (unsigned)e->status, (unsigned long)e->size,
        (unsigned long)e->offset, sum(e->data, e->len));
}

/* devui_file: a file made of its offsets; g_file_cut stops the reading at a byte, as a disk that fails. */
static uint32_t g_file_cut;
static int file_read(void *ctx, uint32_t offset, uint8_t *buf, size_t len)
{
    size_t i;
    (void)ctx;
    for (i = 0; i < len; i++) {
        uint32_t o = offset + (uint32_t)i;
        buf[i] = (uint8_t)(o ^ o >> 8 ^ o >> 16);
    }
    return g_file_cut != 0 && offset + len > g_file_cut ? -1 : 0;
}

static void file_progress(void *ctx, uint32_t sent, uint32_t total)
{
    (void)ctx;
    out("arquivo %lu %lu", (unsigned long)sent, (unsigned long)total);
}

/* The direct channel. "d <event> <channel> ...". */
static int g_direct, g_dport, g_dslow, g_dstop, g_phones;
static char g_daddr[200];
static size_t g_dmem;
#ifndef SEM_CANAL_DIRETO /* the library with DEVUI_PC_DIRECT=OFF has none of its functions */
static void on_direct(const devui_direct_event_t *e, void *ctx)
{
    static const char *const N[] = {"OPEN", "MESSAGE", "ROOM", "CLOSE"};
    (void)ctx;
    out("d %s %lu s=%u papel=%u tipo=%u fluxo=%u motivo=%u de-novo=%d %02x id=%lu %lu %08x %.*s", N[e->type], (unsigned long)e->channel,
        (unsigned)e->session, (unsigned)e->role, (unsigned)e->session_kind, (unsigned)e->stream, (unsigned)e->reason, (int)e->reopened,
        (unsigned)e->flags, (unsigned long)e->id, (unsigned long)e->len, sum(e->data, e->len), e->len < 60 ? (int)e->len : 0,
        e->data != NULL ? (const char *)e->data : "");
    if (g_dslow != 0) {
        pausa(g_dslow);
    }
    if (g_dstop && e->type == DEVUI_DIRECT_MESSAGE) {
        out("rc parar-no-canal %x", (unsigned)(g_dstop == 2 ? devui_factory_reset() : devui_stop()));
        morre();
        g_dstop = 0;
    }
}
#endif

static devui_err_t publica(double graus, int rele)
{
    ThermostatState st;
    memset(&st, 0, sizeof st);
    st.temperature = (float)graus;
    st.heat.relay = rele != 0;
    st.heat.state = rele != 0 ? THERMOSTAT_HEAT_STATE_ON : THERMOSTAT_HEAT_STATE_OFF;
    st.uptime_s = (uint32_t)time(NULL);
    st.wifi_rssi = -50;
    memcpy(st.ip, "\x0a\x00\x00\x01", 4);
    snprintf(st.note, sizeof st.note, "%.2f", graus);
    return devui_publish(&thermostat_contract, &st);
}

static uint8_t g_bundle[60000];
static char g_manifest[400];

static uint8_t *whole(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b = (uint8_t *)malloc(4000000);
    *n = f != NULL && b != NULL ? fread(b, 1, 4000000, f) : 0;
    if (f != NULL) {
        fclose(f);
    }
    return b;
}

static devui_err_t start_by(devui_err_t (*how)(const devui_config_t *c))
{
    devui_config_t c = DEVUI_CONFIG_DEFAULT();
    c.data_dir = g_dir;
    c.host = g_host;
    c.port = (uint16_t)g_port;
    c.ca_pem = g_pem;
    c.fw_version = "1.2.3";
    c.project_key = g_key[0] != '\0' ? g_key : NULL;
    c.vault = g_vault;
    c.keep_on_product_change = g_keep_product;
    c.log = on_log;
    c.local_port = (uint16_t)g_local_port;
    c.local_address = g_local_addr[0] != '\0' ? g_local_addr : NULL;
    c.direct = g_direct != 0;
    c.options = (g_direct == 2 ? DEVUI_OPT_READER_DATA : 0) | (g_phones ? DEVUI_OPT_PHONE : 0);
    c.direct_port = (uint16_t)g_dport;
    c.direct_address = g_daddr[0] != '\0' ? g_daddr : NULL;
    c.direct_memory = g_dmem;
    if (g_ui != NULL) {
        c.bundle = g_ui;
        c.bundle_size = g_ui_size;
        c.manifest = g_ui_man;
        c.manifest_size = g_ui_man_size;
    }
    if (g_manifest[0] != '\0') {
        c.bundle = g_bundle;
        c.bundle_size = sizeof g_bundle;
        c.manifest = (const uint8_t *)g_manifest;
        c.manifest_size = strlen(g_manifest);
    }
    return how(&c);
}
static devui_err_t start(void)
{
    return start_by(devui_start);
}

/* Another thread of the program that starts the SDK: at once, or when UNPAIRED came. */
static int g_wait_unpaired;
static devui_err_t g_started;
static void starter(void)
{
    int i;
    for (i = 0; g_wait_unpaired && !g_unpaired && i < 5000; i++) {
        pausa(1);
    }
    g_started = start();
}
#ifdef _WIN32
static DWORD WINAPI starter_main(LPVOID a)
{
    (void)a;
    starter();
    return 0;
}
typedef HANDLE fio_t;
static fio_t fio(void) { return CreateThread(NULL, 0, starter_main, NULL, 0, NULL); }
static void junta(fio_t f) { WaitForSingleObject(f, INFINITE); CloseHandle(f); }
#else
static void *starter_main(void *a)
{
    (void)a;
    starter();
    return NULL;
}
typedef pthread_t fio_t;
static fio_t fio(void) { pthread_t f; (void)pthread_create(&f, NULL, starter_main, NULL); return f; }
static void junta(fio_t f) { (void)pthread_join(f, NULL); }
#endif

/* publish() from another thread, for g_publicar_ms: 20 degrees with the relay off, or 30 with it on, never a mix. */
static int g_publicar_ms;
static long long agora_ms(void)
{
#ifdef _WIN32
    return (long long)GetTickCount64();
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
#endif
}
static void publicador(void)
{
    const long long fim = agora_ms() + g_publicar_ms;
    int i;
    for (i = 0; agora_ms() < fim; i++) {
        (void)publica(i % 2 != 0 ? 30 : 20, i % 2);
        if (i % 50 == 0) {
            pausa(1);
        }
    }
}
#ifdef _WIN32
static DWORD WINAPI publicador_main(LPVOID a)
{
    (void)a;
    publicador();
    return 0;
}
static fio_t fio_publicador(void) { return CreateThread(NULL, 0, publicador_main, NULL, 0, NULL); }
#else
static void *publicador_main(void *a)
{
    (void)a;
    publicador();
    return NULL;
}
static fio_t fio_publicador(void) { pthread_t f; (void)pthread_create(&f, NULL, publicador_main, NULL); return f; }
#endif

/* devui_send from another thread at each turn, with no sleep, for g_enviar_ms: the numbers of what was accepted, in a row. */
static int g_enviar_ms, g_enviar_para, g_enviar_bytes;
static void enviador(void)
{
    static char b[4000];
    const long long fim = agora_ms() + g_enviar_ms;
    unsigned foram = 0, recusas = 0;
    memset(b, '.', sizeof b);
    while (agora_ms() < fim) {
        char n[12];
        memcpy(b, n, (size_t)snprintf(n, sizeof n, "%08u", foram));
        if (devui_send((uint16_t)g_enviar_para, b, (size_t)g_enviar_bytes, 0) == DEVUI_OK) {
            foram++;
        } else {
            recusas++;
        }
    }
    out("enviadas %u recusadas %u", foram, recusas);
}
#ifdef _WIN32
static DWORD WINAPI enviador_main(LPVOID a)
{
    (void)a;
    enviador();
    return 0;
}
static fio_t fio_enviador(void) { return CreateThread(NULL, 0, enviador_main, NULL, 0, NULL); }
#else
static void *enviador_main(void *a)
{
    (void)a;
    enviador();
    return NULL;
}
static fio_t fio_enviador(void) { pthread_t f; (void)pthread_create(&f, NULL, enviador_main, NULL); return f; }
#endif

/* A program with a schema of format 2 (tests/contract/casa_thing.h), its loop in a thread of its own. What the commands ask of it
 * is done there, one at a time. */
#if defined(__GNUC__)
static int g_casa_ordem, g_casa_fim;
#define LE(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define POE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_SEQ_CST)
#else /* there a volatile is enough */
static volatile int g_casa_ordem, g_casa_fim;
#define LE(x) (x)
#define POE(x, v) ((x) = (v))
#endif

static uint16_t casa_abrir(const CasaPortaoAbrirParams *p, const devui_thing_who_t *who)
{
    out("casa abrir %u de=%u papel=%u quem=%s", (unsigned)p->tempo, (unsigned)who->from, (unsigned)who->role, who->who);
    return p->tempo == 13 ? CASA_PORTAO_ABRIR_TRAVADO : 0;
}
static uint16_t casa_formatar(CasaCartaoFormatarReturns *r, const devui_thing_who_t *who)
{
    (void)r, (void)who;
    out("casa formatar");
    return DEVUI_THING_LATER;
}
static uint16_t casa_ler(CasaLerReturns *r, const devui_thing_who_t *who)
{
    out("casa ler papel=%u", (unsigned)who->role);
    memset(r->nota, 'n', 600);
    return 0;
}
static void casa_mudou(const CasaState *s)
{
    out("casa mudou %u %s", (unsigned)s->lampada.intensidade, s->nome);
}

static devui_err_t casa_comeca(const devui_config_t *c)
{
    const struct devui_thing_options o = {.key = "pk_casa", .fw_version = "nunca: a do config vale", .config = c};
    return (devui_err_t)casa_begin_with(&casa, &o);
}

/* 10 and more: the loop of who never sleeps, as a first sketch is. 1: an action to the front at each turn, 2: a state that is
 * never the same, 4: at each 300 ms another action, of the ones that matter. 10 ends it, and tells how many went. */
static void casa_laco(void)
{
    int sem_parar = 0, uma = 0, outra = 0, outra_tentou = 0;
    long long proxima = 0;
    unsigned voltas = 0;
    while (!LE(g_casa_fim)) {
        const int ordem = LE(g_casa_ordem);
        bool foi = false;
        if (ordem >= 10) {
            sem_parar = ordem - 10;
            foi = true;
            if (sem_parar == 0) {
                out("foram %d %d de %d em %u voltas", uma, outra, outra_tentou, voltas);
            }
            uma = outra = outra_tentou = 0;
            voltas = 0;
        }
        if ((sem_parar & 1) != 0) {
            const CasaPortaoAbrirParams p = {7};
            uma += casa_ui_portao_abrir(&casa, &p);
        }
        if ((sem_parar & 2) != 0) {
            casa.state.temperatura = (float)(voltas % 1000u) / 10.0f;
        }
        if ((sem_parar & 4) != 0 && agora_ms() >= proxima) {
            const CasaAvisarParams p = {"fogo"};
            proxima = agora_ms() + 300;
            outra_tentou++;
            outra += casa_ui_avisar(&casa, &p);
        }
        voltas++;
        if (ordem == 1) {
            const CasaPortaoAbrirParams p = {7};
            foi = casa_ui_portao_abrir(&casa, &p);
        } else if (ordem == 2) {
            const CasaCartaoFormatarReturns r = {1200};
            foi = casa_done_cartao_formatar(&casa, 0, &r);
        } else if (ordem == 3) {
            casa.state.temperatura = 30.5f;
            foi = true;
        } else if (ordem == 4) {
            pausa(900); /* a loop that takes its time: what comes meanwhile waits */
            foi = true;
        }
        if (ordem != 0) {
            POE(g_casa_ordem, 0);
            out("ordem %d %d", ordem, (int)foi);
        }
        casa_loop(&casa, sem_parar != 0 ? 0 : 200);
    }
}
#ifdef _WIN32
static DWORD WINAPI casa_main(LPVOID a)
{
    (void)a;
    casa_laco();
    return 0;
}
static fio_t fio_casa(void) { return CreateThread(NULL, 0, casa_main, NULL, 0, NULL); }
#else
static void *casa_main(void *a)
{
    (void)a;
    casa_laco();
    return NULL;
}
static fio_t fio_casa(void) { pthread_t f; (void)pthread_create(&f, NULL, casa_main, NULL); return f; }
#endif

/* a second schema (tests/contract/more_things.c) */
extern const devui_thing_contract_t botao_contract;

/* n rounds of a devui_stop against a devui_start on its way in another thread: whoever is first, both return, and nothing
 * is left running. */
static devui_err_t race_stop(int n)
{
    int i;
    for (i = 0; i < n; i++) {
        fio_t f;
        g_wait_unpaired = 0;
        f = fio();
        pausa(i % 12);
        (void)devui_stop();
        junta(f);
        (void)devui_stop();
        if (g_started != DEVUI_OK || devui_status() != DEVUI_STATUS_STOPPED) {
            return -1;
        }
    }
    return DEVUI_OK;
}

/* n rounds of a reset with the program starting again from another thread as soon as UNPAIRED comes: the reset returns,
 * and the new run goes on. */
static devui_err_t race_reset(int n)
{
    int i;
    for (i = 0; i < n; i++) {
        fio_t f;
        g_wait_unpaired = 1;
        g_unpaired = 0;
        f = fio();
        if (devui_factory_reset() != DEVUI_OK) {
            return -1;
        }
        junta(f);
        if (g_started != DEVUI_OK || devui_status() == DEVUI_STATUS_STOPPED) {
            return -2;
        }
    }
    return DEVUI_OK;
}

int main(void)
{
    static char line[70000];
    fio_t casa_fio = 0, envia_fio = 0;
#ifdef _WIN32
    (void)_setmode(_fileno(stdout), _O_BINARY);
#endif
#ifndef SEM_CANAL_DIRETO
    devui_on_direct(on_direct, NULL); /* the first call of the process: nothing of the SDK is there yet */
#endif
    devui_on_message(on_msg, NULL);
    devui_on_event(on_ev, NULL);
    while (fgets(line, sizeof line, stdin) != NULL) {
        char *a;
        devui_err_t rc = 0;
        line[strcspn(line, "\r\n")] = '\0';
        a = strchr(line, ' ');
        if (a != NULL) {
            *a++ = '\0';
        } else {
            a = line + strlen(line);
        }
        if (strcmp(line, "pasta") == 0) {
            snprintf(g_dir, sizeof g_dir, "%s", a);
        } else if (strcmp(line, "servidor") == 0) {
            sscanf(a, "%d %99s", &g_port, g_host);
        } else if (strcmp(line, "raizes") == 0) {
            FILE *f = fopen(a, "rb");
            size_t n;
            snprintf(g_ca, sizeof g_ca, "%s", a);
            free(g_pem);
            g_pem = (char *)calloc(1, 20000);
            n = f != NULL && g_pem != NULL ? fread(g_pem, 1, 19999, f) : 0;
            rc = (devui_err_t)n;
            if (f != NULL) {
                fclose(f);
            }
        } else if (strcmp(line, "produto") == 0) {
            snprintf(g_key, sizeof g_key, "%s", a);
        } else if (strcmp(line, "manter-produto") == 0) {
            g_keep_product = true;
        } else if (strcmp(line, "cofre") == 0) {
            g_vault = true;
        } else if (strcmp(line, "calado") == 0) {
            g_quiet = true;
        } else if (strcmp(line, "manifesto") == 0) {
            snprintf(g_manifest, sizeof g_manifest, "%s", a);
        } else if (strcmp(line, "iniciar") == 0) {
            rc = start();
        } else if (strcmp(line, "iniciar-antigo") == 0) { /* the struct of a program built with a shorter header, and a bad one */
            devui_config_t c = DEVUI_CONFIG_DEFAULT();
            c.data_dir = g_dir;
            c.fw_version = "1";
            c.struct_size = 8;
            rc = devui_start(&c);
        } else if (strcmp(line, "iniciar-novo") == 0) { /* of a later header, with a field this library does not know */
            struct {
                devui_config_t c;
                uint64_t mais;
            } c;
            memset(&c, 0, sizeof c);
            c.c.struct_size = sizeof c;
            c.c.data_dir = g_dir;
            c.c.host = g_host;
            c.c.port = (uint16_t)g_port;
            c.c.ca_pem = g_pem;
            c.c.fw_version = "2";
            c.mais = (uint64_t)atoi(a);
            rc = devui_start(&c.c);
        } else if (strcmp(line, "celular") == 0) { /* before iniciar: DEVUI_OPT_PHONE */
            g_phones = atoi(a);
        } else if (strcmp(line, "direto") == 0) { /* 1, or 2 with READER_DATA; port; memory; addresses */
            unsigned long m = 0;
            g_daddr[0] = '\0';
            sscanf(a, "%d %d %lu %199s", &g_direct, &g_dport, &m, g_daddr);
            g_dmem = m;
#ifndef SEM_CANAL_DIRETO
        } else if (strcmp(line, "d-enviar") == 0 || strcmp(line, "d-encher") == 0) { /* channel stream bytes [how many] */
            unsigned c = 0, f = 0, n = 0, i, k, vezes = 1;
            uint8_t *b;
            sscanf(a, "%u %u %u %u", &c, &f, &n, &vezes);
            b = (uint8_t *)malloc(n + 1u);
            for (k = 0; k < vezes && rc == DEVUI_OK; k++) {
                for (i = 0; b != NULL && i < n; i++) {
                    b[i] = (uint8_t)(i * 7u + (unsigned)g_fill);
                }
                rc = devui_direct_send(c, (uint16_t)f, b, n, 0);
                if (rc == DEVUI_OK) {
                    g_fill++;
                    if (line[3] == 'n') {
                        out("soma %08x", sum(b, n));
                    }
                }
            }
            out("foram %u", rc == DEVUI_OK ? k : k - 1);
            free(b);
        } else if (strcmp(line, "d-texto") == 0) {
            unsigned c = 0, f = 0;
            int at = 0;
            sscanf(a, "%u %u %n", &c, &f, &at);
            rc = devui_direct_send(c, (uint16_t)f, a + at, strlen(a + at), DEVUI_TEXT);
        } else if (strcmp(line, "d-responder") == 0) { /* channel id bytes */
            unsigned c = 0, id = 0, n = 0;
            uint8_t *b;
            sscanf(a, "%u %u %u", &c, &id, &n);
            b = (uint8_t *)calloc(1, n + 1u);
            rc = devui_direct_reply(c, id, b, n, 0);
            free(b);
        } else if (strcmp(line, "d-limite") == 0) {
            unsigned c = 0, f = 0;
            unsigned long m = 0, l = 0;
            sscanf(a, "%u %u %lu %lu", &c, &f, &m, &l);
            rc = devui_direct_limit(c, (uint16_t)f, m, l);
        } else if (strcmp(line, "d-esvaziar") == 0) {
            unsigned c = 0, f = 0;
            uint32_t n = 0;
            sscanf(a, "%u %u", &c, &f);
            rc = devui_direct_flush(c, (uint16_t)f, &n);
            out("fora %lu", (unsigned long)n);
        } else if (strcmp(line, "d-info") == 0) {
            unsigned c = 0, f = 0;
            devui_direct_info_t i;
            memset(&i, 0, sizeof i);
            sscanf(a, "%u %u", &c, &f);
            rc = devui_direct_info(c, (uint16_t)f, &i, sizeof i);
            out("info %lu %lu %lu %ld %u %d", (unsigned long)i.queued, (unsigned long)i.age_ms, (unsigned long)i.rate, (long)i.rtt_ms,
                (unsigned)i.path, (int)i.open);
        } else if (strcmp(line, "d-fechar") == 0) {
            unsigned c = 0, m = 0;
            sscanf(a, "%u %u", &c, &m);
            rc = devui_direct_close(c, (uint16_t)m);
#endif
        } else if (strcmp(line, "d-devagar") == 0) {
            g_dslow = atoi(a);
        } else if (strcmp(line, "d-parar") == 0) { /* 1 devui_stop, 2 devui_factory_reset, inside the next message */
            g_dstop = atoi(a);
        } else if (strcmp(line, "gasto") == 0) {
            unsigned long ms = 0, kb = 0;
            spent(&ms, &kb);
#if defined(__SANITIZE_ADDRESS__)
            kb = 0; /* its quarantine keeps what is freed: the number says nothing */
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
            kb = 0;
#endif
#endif
            out("gasto %lu %lu", ms, kb);
        } else if (strcmp(line, "mudar-pasta") == 0) {
            rc = chdir(a);
        } else if (strcmp(line, "corrida-parar") == 0) {
            rc = race_stop(atoi(a));
        } else if (strcmp(line, "corrida-reset") == 0) {
            rc = race_reset(atoi(a));
        } else if (strcmp(line, "reset-na-mensagem") == 0) {
            g_reset_msg = 1;
        } else if (strcmp(line, "reset-no-db") == 0) {
            g_reset_db = 1;
        } else if (strcmp(line, "parar") == 0) {
            rc = devui_stop();
        } else if (strcmp(line, "eco") == 0) {
            g_echo = atoi(a);
        } else if (strcmp(line, "parar-em") == 0) {
            g_stop_on = atoi(a) + 1;
        } else if (strcmp(line, "morrer") == 0) { /* the process ends right after a reset asked inside a callback */
            g_die = 1;
        } else if (strcmp(line, "reset-em") == 0) {
            g_reset_on = atoi(a) + 1;
        } else if (strcmp(line, "enviar") == 0) {
            char *t = strchr(a, ' ');
            rc = devui_send((uint16_t)atoi(a), t + 1, strlen(t + 1), DEVUI_TEXT);
        } else if (strcmp(line, "enviar-bytes") == 0) {
            unsigned sess = 0, n = 0, i;
            uint8_t *b;
            sscanf(a, "%u %u", &sess, &n);
            b = (uint8_t *)malloc(n + 1u);
            for (i = 0; b != NULL && i < n; i++) {
                b[i] = (uint8_t)(i * 7u + (unsigned)g_fill);
            }
            g_fill++;
            rc = devui_send((uint16_t)sess, b, n, 0);
            out("soma %08x", sum(b, n));
            free(b);
        } else if (strcmp(line, "responder") == 0) {
            rc = devui_reply(&g_kept, a, strlen(a));
        } else if (strcmp(line, "responder-leitura") == 0) {
            rc = devui_reply_read_only(&g_kept, a, strlen(a));
        } else if (strcmp(line, "sessao") == 0) {
            devui_session_info_t i;
            rc = devui_session_info((uint16_t)atoi(a), &i);
            out("sessao %d %u %u", (int)i.open, (unsigned)i.role, (unsigned)i.kind);
        } else if (strcmp(line, "fechar-sessao") == 0) {
            rc = devui_session_close((uint16_t)atoi(a), 4405);
        } else if (strcmp(line, "parear") == 0) {
            rc = devui_pair_begin();
        } else if (strcmp(line, "confirmar") == 0) {
            rc = devui_pair_confirm();
        } else if (strcmp(line, "reset") == 0) {
            rc = devui_factory_reset();
        } else if (strcmp(line, "auditar") == 0) {
            rc = devui_audit(a);
        } else if (strcmp(line, "avisar") == 0) { /* avisar <tipo> <nível> <rota ou -> <texto> */
            unsigned kind = 0, level = 0;
            char route[300] = "";
            int at = 0;
            sscanf(a, "%u %u %299s %n", &kind, &level, route, &at);
            rc = devui_notify(a[at] != '\0' ? a + at : NULL, (uint8_t)kind, (uint8_t)level,
                              strcmp(route, "-") == 0 ? NULL : route);
        } else if (strcmp(line, "alarmes") == 0) { /* alarmes <n> <etiqueta ou -> [o que falha] */
            unsigned n = 0;
            char tag[64] = "";
            g_alarm_bad = -1;
            sscanf(a, "%u %63s %d", &n, tag, &g_alarm_bad);
            rc = devui_alarms_set((uint16_t)n, strcmp(tag, "-") == 0 ? NULL : tag, one_alarm, on_alarms, NULL);
        } else if (strcmp(line, "ver-alarmes") == 0) {
            rc = devui_alarms_get(on_alarms, NULL);
        } else if (strcmp(line, "chamar") == 0) {
            char *t = strchr(a, ' ');
            *t++ = '\0';
            rc = devui_call(a, t, strlen(t), 2000, on_call, NULL);
        } else if (strcmp(line, "inserir") == 0) {
            rc = devui_db_insert(DEVUI_DB_DEVICE, "medidas", a, on_db, (void *)"inserir");
        } else if (strcmp(line, "buscar") == 0) {
            rc = devui_db_find(DEVUI_DB_ACCOUNT, "medidas", a[0] != '\0' ? a : NULL, on_db, (void *)"buscar");
        } else if (strcmp(line, "fila") == 0) {
            unsigned w = 0, n = 10, b = 2048;
            sscanf(a, "%u %u %u", &w, &n, &b);
            rc = devui_db_queue((uint8_t)w, (uint16_t)n, b);
        } else if (strcmp(line, "pedir") == 0) {
            rc = devui_fetch_get(a, NULL, 0, on_fetch, NULL);
        } else if (strcmp(line, "chave-do-cofre") == 0) {
            char t[DEVUI_VAULT_PSK_TEXT_SIZE] = "";
            rc = devui_vault_psk_text(t, sizeof t);
            out("cofre %s", t);
        } else if (strcmp(line, "trocar-cofre") == 0) {
            rc = devui_vault_reset(atoi(a) != 0);
        } else if (strcmp(line, "inscricao") == 0) {
            rc = devui_vault_enroll(atoi(a) != 0);
        } else if (strcmp(line, "interface") == 0) {
            char *m = strchr(a, '|');
            *m++ = '\0';
            g_ui = whole(a, &g_ui_size);
            g_ui_man = whole(m, &g_ui_man_size);
        } else if (strcmp(line, "local-em") == 0) {
            sscanf(a, "%d %63s", &g_local_port, g_local_addr);
        } else if (strcmp(line, "local") == 0) {
            rc = devui_local();
        } else if (strcmp(line, "senha") == 0) {
            char t[DEVUI_LOCAL_SECRET_SIZE] = "";
            rc = devui_local_secret(t, sizeof t);
            out("senha %s", t);
        } else if (strcmp(line, "senha-nova") == 0) {
            rc = devui_local_secret_renew();
        } else if (strcmp(line, "corte") == 0) {
            g_file_cut = (uint32_t)strtoul(a, NULL, 10);
        } else if (strcmp(line, "arquivo") == 0) {
            devui_file_send_t f;
            devui_file_result_t r;
            memset(&f, 0, sizeof f);
            f.name = "relatório.csv";
            f.type = "text/csv";
            f.size = (uint32_t)strtoul(a, NULL, 10);
            f.read = file_read;
            f.progress = file_progress;
            f.patience_s = 20;
            rc = (devui_err_t)devui_file_send(&f, &r);
            out("enviado %s %s %d %d", r.id, r.expires, (int)r.resumed, r.http_status);
        } else if (strcmp(line, "prefs") == 0) {
            devui_prefs_t p;
            memset(&p, 0, sizeof p);
            rc = devui_get_prefs(&p);
            out("prefs %s %s %s", p.time_zone, p.posix_tz, p.locale);
        } else if (strcmp(line, "publicar") == 0) { /* degrees relay */
            double graus = 0;
            int rele = 0;
            sscanf(a, "%lf %d", &graus, &rele);
            rc = publica(graus, rele);
        } else if (strcmp(line, "publicar-outro") == 0) { /* another contract than the one in use, and none */
            devui_contract_t outro = thermostat_contract;
            rc = devui_publish(NULL, a) == DEVUI_E_INVALID_ARG ? devui_publish(&outro, line) : -98;
        } else if (strcmp(line, "publicar-sem-parar") == 0) { /* milliseconds, in another thread */
            g_publicar_ms = atoi(a);
            junta(fio_publicador());
        } else if (strcmp(line, "enviar-sem-parar") == 0) { /* milliseconds session bytes, in another thread; once */
            if (envia_fio != 0 || sscanf(a, "%d %d %d", &g_enviar_ms, &g_enviar_para, &g_enviar_bytes) != 3 ||
                g_enviar_bytes < 8 || g_enviar_bytes > 4000) {
                rc = -98;
            } else {
                envia_fio = fio_enviador();
            }
        } else if (strcmp(line, "historico") == 0) {
            devui_history_status_t h;
            memset(&h, 0, sizeof h);
            rc = devui_history_status(&h);
            out("historico estado=%u falta=%d serie=%lu de=%lu ir=%lu ate=%lu", (unsigned)h.state, (int)h.pending, (unsigned long)h.series,
                (unsigned long)h.first, (unsigned long)h.unsent, (unsigned long)h.next);
        } else if (strcmp(line, "descarregar") == 0) {
            rc = devui_history_flush((uint32_t)atoi(a));
        } else if (strcmp(line, "dar") == 0) {
            rc = devui_history_give(1, a, strlen(a), NULL);
        } else if (strcmp(line, "casa") == 0) {
            if (casa_fio == 0) { /* before its loop: from there on they are its own */
                casa.state.temperatura = 23.5f;
                casa.on.portao_abrir = casa_abrir;
                casa.on.cartao_formatar = casa_formatar;
                casa.on.ler = casa_ler;
                casa.on.changed = casa_mudou;
            }
            rc = start_by(casa_comeca);
            if (rc == DEVUI_OK && casa_fio == 0) {
                casa_fio = fio_casa();
            }
        } else if (strcmp(line, "casa-outra") == 0) { /* a second schema, and a devui_publish beside the first */
            const struct devui_thing_options o = {.abi = DEVUI_THING_ABI, .key = "x", .fw_version = "1"};
            rc = (devui_err_t)devui_thing_begin(&botao_contract, &o);
        } else if (strcmp(line, "casa-abi") == 0) { /* a program compiled for another version of the SDK */
            const struct devui_thing_options o = {.abi = DEVUI_THING_ABI + 1u, .key = "x", .fw_version = "1"};
            rc = (devui_err_t)devui_thing_begin(&casa_contract, &o);
        } else if (strcmp(line, "casa-ordem") == 0) {
            POE(g_casa_ordem, atoi(a));
        } else if (strcmp(line, "hora") == 0) {
            out("hora %lld", (long long)devui_time_ms());
        } else if (strcmp(line, "id") == 0) {
            out("id %s", devui_device_id());
        } else if (strcmp(line, "estado") == 0) {
            rc = (devui_err_t)devui_status();
        } else if (strcmp(line, "sair") == 0) {
            break;
        } else {
            rc = -99;
        }
        out("rc %s %x", line, (unsigned)rc);
    }
    if (envia_fio != 0) {
        junta(envia_fio);
    }
    if (casa_fio != 0) {
        POE(g_casa_fim, 1);
        junta(casa_fio);
    }
    free(g_pem);
    return 0;
}

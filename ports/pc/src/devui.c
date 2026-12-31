/* The SDK on a computer (devui.h): one thread owns the connection's core (devui_conn.h), the wire and the data folder; the
 * program's calls reach it by a queue. What the program's threads look at (status, sessions, the room of the send queue)
 * is copied under one mutex. */
#include "devui.h"

#include "contract.h"
#include "crypto.h"
#include "devui/devui_alarms.h"
#include "devui/devui_cb.h"
#include "devui/devui_conn.h"
#include "devui/devui_conn_thing.h"
#include "devui/devui_version.h"
#include "devui_why.h"
#include "os.h"
#ifdef DEVUI_DIRECT
#include "direct.h"
#endif
#include "page.h"
#include "store.h"
#include "trust_release.h"
#include "wire.h"

#include <openssl/crypto.h>
#include <openssl/pem.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define CHIP_OS "windows"
#else
#define CHIP_OS "linux"
#endif
#if defined(__x86_64__) || defined(_M_X64)
#define CHIP CHIP_OS "-x64"
#elif defined(__aarch64__) || defined(_M_ARM64)
#define CHIP CHIP_OS "-arm64"
#elif defined(__arm__)
#define CHIP CHIP_OS "-arm"
#else
#define CHIP CHIP_OS
#endif

#define MAX_FRAME 8192u          /* the largest frame taken; a larger message comes in pieces */
#define MAX_MSG 65535u           /* the largest message, each way; up, also the window the cloud gives (tx_max) */
#define SESSION_WINDOW 131072u   /* what the cloud may have on its way to one session */
#define SESSIONS DEVUI_RX_MAX_SESSIONS
#define TICK_MS 50               /* the core's own granularity (DEVUI_CREDIT_FLUSH_MS) */
#define SERVE_MAX 16u            /* what the program queued, at a time: then the network again */
#define NET_TURN_MS 20u          /* the network and the queue in a row, before the turn's own work (devui_conn_tick) */
#define SILENCE_MS 45000u        /* until the HELLO_ACK says the ping's interval */
#define ASK_WAIT_MS 2000u
#define CALL_WAIT_MS 14500u      /* devui_pair_begin and _confirm: a send stuck (10 s), and a callback */
#define RESET_WAIT_MS 17500u
#define LOCAL_ROOM (4u << 20)    /* what waits for the local tabs, on its way to the SDK's thread */
#ifndef HISTORY_ROOM             /* the test's is smaller */
#define HISTORY_ROOM (4u << 20)  /* the history's events, on their way to the program (buffer "app") */
#endif
#define CLOSE_LINGER_MS 1000u
#define UNPAIR_LINGER_MS 3000u
#define KEY_FILE "identity"
#define PRODUCT_FILE "product"

typedef struct node {
    struct node *next;
    enum { N_SEND, N_REPLY, N_CALL, N_SESSION_CLOSE, N_JOB, N_RTC, N_HISTORY } kind;
} node_t;

typedef struct { /* N_SEND, N_REPLY, N_SESSION_CLOSE */
    node_t n;
    uint16_t session, reason;
    uint32_t id, conn;
    uint8_t flags;
    bool local; /* to the local page only */
    size_t len, need; /* need: the room it was given in the send queue */
    uint8_t data[1];
} out_t;

typedef struct { /* N_CALL */
    node_t n;
    void (*cb)(const devui_call_result_t *r, void *ctx);
    void *ctx;
    uint32_t timeout_ms;
    size_t alias_len, len;
    char alias[DEVUI_CALL_ALIAS_MAX];
    uint8_t data[1];
} call_t;

typedef struct { /* N_JOB: a function run in the SDK's thread, with somebody waiting for its answer */
    node_t n;
    devui_err_t (*fn)(void *arg);
    void *arg;
    devui_err_t rc;
    bool done, left; /* left: who waited gave up; the SDK's thread frees it */
} job_t;

typedef struct { /* N_HISTORY: an event of the history. They all go by the queue: a sample is made in any thread, and the program
                  * hears of it before the SDK asks for it or tells what became of it */
    node_t n;
    devui_event_type_t type;
    devui_history_t h;
    uint8_t record[1]; /* SAMPLE: h.len bytes */
} history_t;

typedef struct rec { /* a request of the program in the core: its callback */
    struct rec *prev, *next;
    union {
        void (*db)(const devui_db_result_t *r, void *ctx);
        void (*fetch)(const devui_fetch_event_t *e, void *ctx);
    } cb;
    void *ctx;
} rec_t;

static struct {
    /* made once, never freed */
    os_mutex_t *life; /* start and stop, one at a time */
    os_mutex_t *mu;   /* the fields marked below */
    os_mutex_t *logmu;
    os_mutex_t *cbmu;
    os_mutex_t *ctmu; /* the contract's engine; mu may be taken inside it, never the other way */
    os_cond_t *answered;
    os_waker_t wake;
    bool ready;

    /* under mu */
    devui_status_t status;
    bool accepting, stop_asked, reset_asked; /* reset_asked: by a callback, for when it returned */
    uintptr_t self; /* the SDK's thread */
    uint32_t run;   /* counts the threads devui_start made: who waits for one knows it from the next */
    node_t *head, *tail;
    struct {
        uint16_t session;
        uint8_t role, kind;
    } sessions[SESSIONS];
    struct {
        uint16_t session;
        uint32_t conn;
    } locals[DEVUI_LOCAL_TABS_MAX]; /* the tabs of the local page */
    size_t local_pending;
    devui_conn_contract_t *contract; /* NULL until the first devui_publish */
    size_t history_pending;
    bool history_lost;
    uint32_t history_dropped; /* samples that found no room: the engine counts only its own ring's */
    uint32_t owner_gen;     /* the connection's, for contract_owner */
    uint64_t utc, utc_at;   /* the cloud's time, and when it was so on the machine's clock; 0: not known yet */
    uint32_t live_conn;
    uint32_t owner_event; /* of the SDK's thread: inside OWNER_CHANGED, its generation */
    size_t tx_max; /* the largest message this connection takes */
    size_t tx_pending, core_txq, tx_refused;
    unsigned calls_out;
    devui_quota_t quota;
    devui_prefs_t prefs;
    bool has_prefs;
    char device_id[27];

    /* the SDK's thread's (devui_start writes them before it runs) */
    os_thread_t *thread; /* under life */
    devui_config_t cfg;  /* its strings are copies */
    store_t *store;
    identity_t id;
    devui_conn_t *conn;
    devui_hal_t hal;
    uint8_t root_hashes[DEVUI_ORDER_MAX_ROOTS][32];
    int64_t floor;
    char os_name[32];
    wire_t *wire;
    bool wire_open_told; /* the core heard of it */
    bool close_pending;
    uint16_t close_code;
    uint32_t gen;
    bool unpaired_owed; /* a reset cut half way ended in devui_start: its event is the SDK's thread's to tell */
    devui_why_t why;
    uint8_t last_drop;
    uint16_t last_drop_code;
    bool online;
    uint32_t ping_ms, silence_ms;
    uint64_t last_rx, last_ping;
    struct {
        uint16_t session, reason;
        uint32_t conn;
    } owed[SESSIONS];
    struct {
        bool used;
        void (*cb)(const devui_call_result_t *r, void *ctx);
        void *ctx;
    } calls[DEVUI_CALL_MAX];
    rec_t *db_recs, *fetch_recs;
    uint8_t *dbq_buf;
    void (*log)(int level, const char *msg, void *ctx);
    void *log_ctx;
} s;

static devui_cb_group_t s_cbs;
static devui_cb_slot_t s_on_msg, s_on_ev;

/* --- once ----------------------------------------------------------------------------------------------------------- */

static void cb_lock(void *ctx)
{
    (void)ctx;
    os_mutex_lock(s.cbmu);
}
static void cb_unlock(void *ctx)
{
    (void)ctx;
    os_mutex_unlock(s.cbmu);
}
static void *cb_self(void *ctx)
{
    (void)ctx;
    return (void *)os_thread_self();
}
static void cb_pause(void *ctx)
{
    (void)ctx;
    os_sleep_ms(1);
}

static void once(void)
{
    /* OpenSSL undoes itself at the exit of the process, under the feet of a thread still in it: a program that ends without
     * devui_stop would crash there. The system takes the memory back all the same. */
    uint64_t how = OPENSSL_INIT_NO_ATEXIT;
#ifdef DEVUI_PC_OWN_OPENSSL
    how |= OPENSSL_INIT_NO_LOAD_CONFIG; /* the one inside the library: OPENSSL_CONF and the system's openssl.cnf speak to others */
#endif
    (void)OPENSSL_init_crypto(how, NULL);
    s.life = os_mutex_new();
    s.mu = os_mutex_new();
    s.logmu = os_mutex_new();
    s.cbmu = os_mutex_new();
    s.ctmu = os_mutex_new();
    s.answered = os_cond_new();
    s_cbs.sync.lock = cb_lock;
    s_cbs.sync.unlock = cb_unlock;
    s_cbs.sync.self = cb_self;
    s_cbs.sync.pause = cb_pause;
    s.ready = s.life != NULL && s.mu != NULL && s.logmu != NULL && s.cbmu != NULL && s.ctmu != NULL && s.answered != NULL && os_net_init() &&
              os_waker_open(&s.wake);
}

static bool ready(void)
{
    os_once(once);
    return s.ready;
}

/* --- log ------------------------------------------------------------------------------------------------------------ */

static void log_line(int level, const char *msg)
{
    os_mutex_lock(s.logmu);
    if (s.log != NULL) {
        s.log(level, msg, s.log_ctx);
    } else if (level <= DEVUI_LOG_LEVEL_WARN) {
        fprintf(stderr, "devui: %s\n", msg);
    }
    os_mutex_unlock(s.logmu);
}

#if defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
static void say(int level, const char *fmt, ...)
{
    char b[400];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    log_line(level, b);
}
#define LOGE(...) say(DEVUI_LOG_LEVEL_ERROR, __VA_ARGS__)
#define LOGW(...) say(DEVUI_LOG_LEVEL_WARN, __VA_ARGS__)
#define LOGI(...) say(DEVUI_LOG_LEVEL_INFO, __VA_ARGS__)

void devui_pc_log(int level, const char *msg); /* the other files of the port (file/file_shim.c) */
void devui_pc_log(int level, const char *msg)
{
    if (ready()) {
        log_line(level, msg);
    }
}

static void h_log(void *ctx, devui_log_level_t level, const char *msg)
{
    (void)ctx;
    log_line((int)level, msg);
}

static uint64_t h_now(void *ctx)
{
    (void)ctx;
    return os_mono_ms();
}

/* --- the data folder ------------------------------------------------------------------------------------------------ */

static int h_load(void *ctx, const char *key, void *buf, size_t *len)
{
    int rc = store_get(s.store, key, buf, len, true);
    (void)ctx;
    if (rc == STORE_DAMAGED) {
        LOGW("pasta de dados: %s está danificado e não será usado", key);
    } else if (rc == STORE_ERR) {
        LOGW("pasta de dados: %s não pôde ser lido", key);
    }
    return rc == STORE_OK ? DEVUI_OK : rc == STORE_NOT_FOUND ? DEVUI_ERR_NOT_FOUND : DEVUI_ERR;
}

static int h_store(void *ctx, const char *key, const void *buf, size_t len)
{
    (void)ctx;
    if (store_put(s.store, key, buf, len, true) != STORE_OK) {
        LOGE("pasta de dados: %s não foi gravado (disco cheio ou sem permissão?)", key);
        return DEVUI_ERR;
    }
    return DEVUI_OK;
}

typedef struct {
    bool new_key, ok;
} erase_t;

static void erase_one(void *ctx, const char *name)
{
    erase_t *e = (erase_t *)ctx;
    char key[64];
    size_t n = strlen(name);
    if (n < 5 || n - 4 >= sizeof key || strcmp(name + n - 4, ".bin") != 0) {
        return; /* the lock, or a temporary (the next write takes it) */
    }
    memcpy(key, name, n - 4);
    key[n - 4] = '\0';
    if (devui_reset_keeps_key(key) || strcmp(key, PRODUCT_FILE) == 0 || (strcmp(key, KEY_FILE) == 0 && !e->new_key)) {
        return;
    }
    e->ok = store_del(s.store, key) == STORE_OK && e->ok;
}

/* The SDK's data of a factory reset (spec §6.4), and the key with DEVUI_RESET_NEW_KEY only. The event of it is the
 * caller's to tell. */
static devui_err_t erase_data(devui_reset_t kind)
{
    erase_t e = {false, true};
    e.new_key = kind == DEVUI_RESET_NEW_KEY;
    if (os_list_dir(s.cfg.data_dir, erase_one, &e) != OS_OK || !e.ok || devui_reset_end(&s.hal.storage) != DEVUI_OK) {
        LOGE("reset de fábrica: a pasta de dados não foi apagada inteira; o próximo início termina");
        return DEVUI_E_FAIL;
    }
    os_mutex_lock(s.mu);
    s.has_prefs = false;
    os_mutex_unlock(s.mu);
    LOGW("reset de fábrica: dados do SDK apagados; %s",
         e.new_key ? "identidade nova no próximo início" : "a identidade (device_id) fica");
    return DEVUI_OK;
}

/* --- to the program ------------------------------------------------------------------------------------------------- */

static void emit_ev(const devui_event_t *ev)
{
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *ctx;
    if (devui_cb_begin(&s_cbs, &s_on_ev, &call, &fn, &ctx)) {
        ((void (*)(const devui_event_t *, void *))fn)(ev, ctx);
        devui_cb_end(&s_cbs, &call);
    }
}

static void emit(devui_event_type_t type, uint8_t result)
{
    devui_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    ev.result = result;
    emit_ev(&ev);
}

static void set_status(devui_status_t st)
{
    os_mutex_lock(s.mu);
    s.status = st;
    s.live_conn = st == DEVUI_STATUS_ONLINE ? s.conn->conn_seq : 0u;
    if (st != DEVUI_STATUS_ONLINE) {
        memset(s.sessions, 0, sizeof s.sessions);
    }
    os_mutex_unlock(s.mu);
}

/* What any thread reads of the connection, from the SDK's own. */
static void look(void)
{
    uint64_t utc = devui_conn_time_ms(s.conn), now = os_mono_ms();
    os_mutex_lock(s.mu);
    s.owner_gen = s.conn->owner_gen;
    if (utc != 0) { /* after a devui_start, the last one still tells the time until the cloud does */
        s.utc = utc;
        s.utc_at = now;
    }
    os_mutex_unlock(s.mu);
}

static void why(uint8_t reason, uint16_t code)
{
    devui_why_note(&s.why, s.gen, reason, code);
}

static void e_state(void *ctx, devui_conn_state_t st)
{
    bool was = s.online;
    (void)ctx;
    if (st == DEVUI_CONN_WAIT_RETRY) {
        uint64_t now = os_mono_ms();
        LOGI("conexão: nova tentativa em %llu ms",
             (unsigned long long)(s.conn->deadline > now ? s.conn->deadline - now : 0u));
    }
    s.online = st == DEVUI_CONN_READY;
    look();
    set_status(s.online ? DEVUI_STATUS_ONLINE : DEVUI_STATUS_CONNECTING);
    if (s.online && !was) {
        LOGI("conexão: pronta");
        emit(DEVUI_EV_ONLINE, 0);
    } else if (!s.online && was) {
        static const char *const NAMES[] = {"?", "rede", "nuvem", "dispositivo", "silêncio", "envio parado", "parada"};
        devui_event_t ev;
        memset(&ev, 0, sizeof ev);
        ev.type = DEVUI_EV_OFFLINE;
        devui_why_of(&s.why, s.gen, &ev.result, &ev.close_code);
        LOGI("offline: motivo %s, código %u", ev.result < 7 ? NAMES[ev.result] : "?", (unsigned)ev.close_code);
        s.last_drop = ev.result; /* the next HELLO tells the cloud (spec §6.2.1) */
        s.last_drop_code = ev.close_code;
        emit_ev(&ev);
    }
}

static void e_session(void *ctx, uint16_t session, bool open, uint8_t role, bool reopened, const uint8_t *user, uint8_t kind)
{
    size_t i, at = SESSIONS;
    devui_event_t ev;
    (void)ctx;
    os_mutex_lock(s.mu);
    for (i = 0; i < SESSIONS; i++) {
        if (s.sessions[i].session == session) {
            at = i;
            break;
        }
        if (s.sessions[i].session == 0 && at == SESSIONS) {
            at = i;
        }
    }
    if (i == SESSIONS && !open) { /* closed by the program before (devui_session_close): it asked, so no event */
        os_mutex_unlock(s.mu);
        return;
    }
    if (at < SESSIONS) {
        s.sessions[at].session = open ? session : 0;
        s.sessions[at].role = open ? role : 0;
        s.sessions[at].kind = open ? kind : 0;
    }
    os_mutex_unlock(s.mu);
    memset(&ev, 0, sizeof ev);
    ev.type = open ? DEVUI_EV_SESSION_OPEN : DEVUI_EV_SESSION_CLOSE;
    ev.session = session;
    ev.role = role;
    ev.reopened = reopened;
    ev.user = user;
    ev.session_kind = kind;
#ifdef DEVUI_DIRECT
    if (open && s.cfg.direct) {
        direct_session(session, role, kind);
    }
#endif
    emit_ev(&ev);
}

/* The role and the kind of an open session; false when it is not open. */
static bool session_find(uint16_t session, devui_session_info_t *out)
{
    size_t i;
    bool found = false;
    os_mutex_lock(s.mu);
    for (i = 0; i < SESSIONS && !found; i++) {
        if (s.sessions[i].session == session) {
            found = true;
            if (out != NULL) {
                out->open = true;
                out->role = s.sessions[i].role;
                out->kind = s.sessions[i].kind;
            }
        }
    }
    os_mutex_unlock(s.mu);
    return found;
}

static void deliver(const devui_msg_t *m)
{
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *ctx;
    if (devui_cb_begin(&s_cbs, &s_on_msg, &call, &fn, &ctx)) {
        ((void (*)(const devui_msg_t *, void *))fn)(m, ctx);
        devui_cb_end(&s_cbs, &call);
    }
}

static void e_data(void *ctx, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    devui_msg_t m;
    (void)ctx;
    if (!session_find(session, NULL)) {
        return; /* a message to a session the program closed, on its way before the close left: dropped */
    }
    memset(&m, 0, sizeof m);
    m.session = session;
    m.id = id;
    m.flags = flags;
    m.conn = s.conn->conn_seq;
    m.data = data;
    m.len = len;
    deliver(&m);
}

static void e_params(void *ctx, const devui_params_t *p)
{
    (void)ctx;
    if (p->ping_interval_s != 0) {
        s.ping_ms = p->ping_interval_s * 1000u;
        s.silence_ms = ((uint32_t)p->ping_interval_s + p->pong_timeout_s) * 1000u;
    }
    os_mutex_lock(s.mu);
    devui_quota_set(&s.quota, p->quota_msgs_per_s, p->quota_bytes_per_s);
    s.tx_max = p->uplink_window < MAX_MSG ? p->uplink_window : MAX_MSG;
    os_mutex_unlock(s.mu);
    if (p->update_advised) {
        emit(DEVUI_EV_UPDATE_ADVISED, 0);
    }
}

static void e_error(void *ctx, uint16_t code, uint16_t session, uint32_t id, uint32_t retry_after_ms)
{
    (void)ctx;
    LOGW("ERROR %u da nuvem (sessão %u, id %lu, volte em %lu ms)", (unsigned)code, (unsigned)session, (unsigned long)id,
         (unsigned long)retry_after_ms);
}

static void e_tx_ready(void *ctx)
{
    (void)ctx;
    emit(DEVUI_EV_TX_READY, 0);
}

static void e_replaced(void *ctx)
{
    (void)ctx;
    LOGE("outro programa com esta identidade tomou a conexão (4409): a pasta de dados foi copiada? Nova tentativa em 10 min");
    emit(DEVUI_EV_DUPLICATE, 0);
}

static void e_pair(void *ctx, const devui_pair_event_t *p)
{
    devui_event_t ev;
    (void)ctx;
    memset(&ev, 0, sizeof ev);
    ev.pair_code = p->code;
    ev.pair_url = p->url;
    ev.pair_ttl_s = p->ttl_s;
    switch (p->kind) {
    case DEVUI_PAIR_EV_CODE: ev.type = DEVUI_EV_PAIR_CODE; break;
    case DEVUI_PAIR_EV_BUTTON: ev.type = DEVUI_EV_PAIR_BUTTON; break;
    case DEVUI_PAIR_EV_PAIRED: ev.type = DEVUI_EV_PAIRED; break;
    case DEVUI_PAIR_EV_UNPAIRED: ev.type = DEVUI_EV_UNPAIRED; break;
    case DEVUI_PAIR_EV_ACCEPTED: ev.type = DEVUI_EV_PAIR_CODE_ACCEPTED; break;
    default: return;
    }
    emit_ev(&ev);
}

static void e_owner_changed(void *ctx, uint32_t owner_gen)
{
    devui_event_t ev;
    (void)ctx;
    memset(&ev, 0, sizeof ev);
    ev.type = DEVUI_EV_OWNER_CHANGED;
    ev.owner_gen = owner_gen;
    LOGW("troca de dono: geração %lu", (unsigned long)owner_gen);
    s.owner_event = owner_gen;
    emit_ev(&ev);
    s.owner_event = 0;
}

static void prefs_keep(const devui_prefs_frame_t *p)
{
    os_mutex_lock(s.mu);
    s.has_prefs = p != NULL;
    if (p != NULL) {
        memcpy(s.prefs.time_zone, p->time_zone, sizeof s.prefs.time_zone);
        memcpy(s.prefs.posix_tz, p->posix_tz, sizeof s.prefs.posix_tz);
        memcpy(s.prefs.locale, p->locale, sizeof s.prefs.locale);
    }
    os_mutex_unlock(s.mu);
}

static void e_prefs(void *ctx, const devui_prefs_frame_t *p)
{
    devui_event_t ev;
    devui_prefs_t copy;
    (void)ctx;
    prefs_keep(p);
    memset(&ev, 0, sizeof ev);
    ev.type = DEVUI_EV_PREFS;
    if (p != NULL) {
        copy = s.prefs; /* written by this thread only */
        ev.prefs = &copy;
    }
    emit_ev(&ev);
}

static void e_phone(void *ctx, const devui_conn_phone_t *e)
{
    devui_event_t ev;
    devui_phone_t p;
    (void)ctx;
    memset(&ev, 0, sizeof ev);
    memset(&p, 0, sizeof p);
    ev.type = DEVUI_EV_PHONE;
    p.kind = e->kind;
    p.alarm = e->ref[0] != '\0' ? e->ref : NULL;
    p.at_ms = e->at_ms;
    p.user = e->user;
    ev.phone = &p;
    emit_ev(&ev);
}

static void e_trust_order(void *ctx, const devui_trust_event_t *e)
{
    devui_event_t ev;
    (void)ctx;
    memset(&ev, 0, sizeof ev);
    ev.type = DEVUI_EV_TRUST_ORDER;
    ev.order_event = (uint8_t)e->what;
    ev.order_kind = e->kind;
    ev.order_reason = e->reason;
    ev.order_seq = e->seq;
    emit_ev(&ev);
}

static void e_bundle_done(void *ctx, uint8_t result)
{
    (void)ctx;
    emit(result == 0 ? DEVUI_EV_BUNDLE_SYNCED : DEVUI_EV_BUNDLE_REJECTED, result);
}

/* --- the transport -------------------------------------------------------------------------------------------------- */

static STACK_OF(X509) *roots_of_pem(const char *pem)
{
    BIO *b = BIO_new_mem_buf(pem, -1);
    STACK_OF(X509) *st = sk_X509_new_null();
    X509 *x;
    while (b != NULL && st != NULL && (x = PEM_read_bio_X509(b, NULL, NULL, NULL)) != NULL) {
        if (sk_X509_push(st, x) <= 0) {
            X509_free(x);
        }
    }
    BIO_free(b);
    if (st != NULL && sk_X509_num(st) == 0) {
        sk_X509_free(st);
        st = NULL;
    }
    return st;
}

/* The roots a trust order brought (§13b.6): u8 n, then n of u16 LE and the DER. */
static STACK_OF(X509) *roots_of_area(uint8_t area)
{
    uint8_t *b = (uint8_t *)malloc(DEVUI_ORDER_MAX);
    size_t len = DEVUI_ORDER_MAX, at = 1;
    STACK_OF(X509) *st = sk_X509_new_null();
    unsigned i;
    bool ok = b != NULL && st != NULL &&
              h_load(NULL, area == DEVUI_TRUST_AREA_A ? DEVUI_STORE_TRUST_ROOTS_A : DEVUI_STORE_TRUST_ROOTS_B, b, &len) ==
                  DEVUI_OK &&
              len >= 1 && b[0] >= 1;
    for (i = 0; ok && i < b[0]; i++) {
        size_t n = at + 2 <= len ? devui_get_u16(b + at) : 0;
        const unsigned char *p = b + at + 2;
        X509 *x = n > 0 && at + 2 + n <= len ? d2i_X509(NULL, &p, (long)n) : NULL;
        ok = x != NULL && sk_X509_push(st, x) > 0;
        at += 2 + n;
    }
    free(b);
    if (!ok) {
        LOGE("ordens: as raízes da área %u não são legíveis", (unsigned)area);
        sk_X509_pop_free(st, X509_free);
        return NULL;
    }
    return st;
}

static int t_connect(void *ctx, const char *host, const char *device_id)
{
    uint8_t area = devui_conn_trust_area(s.conn);
    STACK_OF(X509) *roots = area != DEVUI_TRUST_BUILD ? roots_of_area(area) : roots_of_pem(s.cfg.ca_pem);
    (void)ctx;
    s.gen++;
    if (roots == NULL) {
        return DEVUI_ERR;
    }
    wire_close(s.wire, 0, 0);
    s.wire_open_told = false;
    s.silence_ms = SILENCE_MS;
    s.ping_ms = 30000u;
    /* an order's MOVE names a host with no port: 443 (§2); the configuration's endpoint keeps its own */
    s.wire = wire_open(host, strcmp(host, s.cfg.host) == 0 ? s.cfg.port : DEVUI_RELEASE_PORT, device_id, roots, s.floor,
                       &s.wake);
    return s.wire != NULL ? DEVUI_OK : DEVUI_ERR;
}

/* The connection ended here, for a reason noted before; the core hears of it out of its own call. */
static void ended(uint16_t code)
{
    s.close_pending = true;
    s.close_code = code;
}

static int t_send(void *ctx, const uint8_t *frame, size_t len)
{
    int rc;
    (void)ctx;
    if (s.wire == NULL || !s.wire_open_told || s.close_pending) {
        return DEVUI_ERR;
    }
    rc = wire_send(s.wire, frame, len);
    if (rc == WIRE_OK) {
        return DEVUI_OK;
    }
    why(rc == WIRE_STALLED ? DEVUI_OFFLINE_SEND_STALLED : DEVUI_OFFLINE_NETWORK, 0);
    ended(0);
    return DEVUI_ERR;
}

static void t_close(void *ctx, uint16_t code)
{
    (void)ctx;
    if (!s.close_pending) {
        why(DEVUI_OFFLINE_DEVICE, code);
        wire_close(s.wire, code, s.conn->unpair_sent ? UNPAIR_LINGER_MS : CLOSE_LINGER_MS);
        s.wire = NULL;
        ended(code);
    }
}

static bool stopping(void)
{
    bool yes;
    os_mutex_lock(s.mu);
    yes = s.stop_asked || s.reset_asked;
    os_mutex_unlock(s.mu);
    return yes;
}

static bool on_message(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    devui_conn_on_message(s.conn, data, len);
    return !s.close_pending && !stopping() && s.wire != NULL;
}

/* --- the program's requests to the core ----------------------------------------------------------------------------- */

static size_t call_need(size_t alias_len, size_t len) /* the CALL's TLVs: the alias, the time, the data's head */
{
    return DEVUI_CONN_TXQ_HDR + 3u + alias_len + 7u + 3u + len;
}

static size_t sealed(void)
{
    return s.cfg.vault ? DEVUI_VAULT_OVERHEAD : 0u;
}

/* After the core took it: meanwhile it counted twice, never zero times. */
static void tx_took(size_t need)
{
    os_mutex_lock(s.mu);
    s.core_txq = s.conn->txq_len;
    s.tx_pending -= need;
    os_mutex_unlock(s.mu);
}

static void call_tell(void (*cb)(const devui_call_result_t *r, void *ctx), void *ctx, const devui_conn_call_result_t *c)
{
    devui_call_result_t r;
    os_mutex_lock(s.mu);
    s.calls_out--;
    os_mutex_unlock(s.mu);
    memset(&r, 0, sizeof r);
    r.status = c->status;
    r.result = c->result;
    r.data = c->data;
    r.len = c->len;
    r.text = c->text;
    r.retry_after_ms = c->retry_after_ms;
    r.error_code = c->error_code;
    if (cb != NULL) {
        cb(&r, ctx);
    }
}

static void call_core_cb(void *ctx, const devui_conn_call_result_t *r)
{
    size_t i = (size_t)(uintptr_t)ctx;
    void (*cb)(const devui_call_result_t *, void *) = s.calls[i].cb;
    void *app = s.calls[i].ctx;
    s.calls[i].used = false; /* first, so the callback may call again */
    call_tell(cb, app, r);
}

/* The program heard DEVUI_OK: a call the core does not take any more is told as not sent, never dropped. */
static void call_run(call_t *q)
{
    devui_conn_call_result_t none;
    size_t i;
    int rc = DEVUI_ERR_STATE;
    for (i = 0; i < DEVUI_CALL_MAX && s.calls[i].used; i++) {
    }
    if (i < DEVUI_CALL_MAX) {
        s.calls[i].used = true;
        s.calls[i].cb = q->cb;
        s.calls[i].ctx = q->ctx;
        rc = devui_conn_call(s.conn, q->alias, q->alias_len, q->data, q->len, q->timeout_ms, call_core_cb,
                             (void *)(uintptr_t)i);
        if (rc != DEVUI_OK) {
            s.calls[i].used = false;
        }
    }
    tx_took(call_need(q->alias_len, q->len));
    if (rc != DEVUI_OK) {
        memset(&none, 0, sizeof none);
        none.status = DEVUI_CALL_STATUS_NOT_SENT;
        call_tell(q->cb, q->ctx, &none);
    }
}

/* --- the local page ------------------------------------------------------------------------------------------------- */

/* Under mu: is this local session open? */
static bool local_find(uint16_t session, uint32_t *conn)
{
    size_t i;
    for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
        if (session != 0 && s.locals[i].session == session) {
            if (conn != NULL) {
                *conn = s.locals[i].conn;
            }
            return true;
        }
    }
    return false;
}

static void l_session(void *ctx, uint16_t session, bool open, const uint8_t *user)
{
    devui_event_t ev;
    size_t i;
    uint32_t conn = 0;
    bool known = open;
    (void)ctx;
    devui_conn_contract_local(s.conn, open);
    devui_conn_contract_local_session(s.conn, session, open, user);
    (void)page_session(session, &conn);
    os_mutex_lock(s.mu);
    for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
        if (s.locals[i].session == (open ? 0u : session)) {
            s.locals[i].session = open ? session : 0;
            s.locals[i].conn = open ? conn : 0;
            known = true;
            break;
        }
    }
    os_mutex_unlock(s.mu);
    if (!known) {
        return; /* the program closed it: no event comes for it */
    }
    memset(&ev, 0, sizeof ev);
    ev.type = open ? DEVUI_EV_SESSION_OPEN : DEVUI_EV_SESSION_CLOSE;
    ev.session = session;
    ev.role = open ? DEVUI_LOCAL_ROLE : 0;
    ev.user = user;
    ev.session_kind = open ? DEVUI_SESSION_LOCAL : 0;
    emit_ev(&ev);
}

static void l_data(void *ctx, uint16_t session, uint32_t id, uint8_t flags, uint32_t conn, const uint8_t *data, size_t len)
{
    devui_msg_t m;
    bool open;
    (void)ctx;
    if (devui_conn_contract_local_data(s.conn, flags, data, len)) {
        return; /* a reader of the contract asks for the whole state: the engine's, never the program's */
    }
    os_mutex_lock(s.mu);
    open = local_find(session, NULL);
    os_mutex_unlock(s.mu);
    if (!open) {
        return; /* closed by the program, the close still on its way to the tab */
    }
    if (devui_conn_contract_local_request(s.conn, session, id, flags, conn, data, len)) {
        return; /* a request of the schema: devui_thing_loop's */
    }
    memset(&m, 0, sizeof m);
    m.session = session;
    m.id = id;
    m.flags = flags;
    m.conn = conn;
    m.data = data;
    m.len = len;
    deliver(&m);
}

static void l_want(void *ctx)
{
    static const uint8_t WANT = DEVUI_CONTRACT_WANT;
    (void)ctx;
    (void)devui_conn_contract_local_data(s.conn, 0, &WANT, 1);
}

static bool l_prefs(devui_prefs_frame_t *out)
{
    return devui_conn_get_prefs(s.conn, out);
}

static bool any_local(void) /* under mu */
{
    size_t i;
    bool any = false;
    for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
        any = any || s.locals[i].session != 0;
    }
    return any;
}

static devui_err_t j_local(void *arg)
{
    page_config_t k;
    int rc;
    (void)arg;
    memset(&k, 0, sizeof k);
    k.hal = &s.hal;
    k.address = s.cfg.local_address;
    k.port = s.cfg.local_port != 0 ? s.cfg.local_port : 8080u;
    k.cfg.max_tabs = DEVUI_LOCAL_TABS_MAX;
    k.cfg.max_rx_frame = MAX_FRAME;
    k.cfg.max_rx_msg = MAX_MSG;
    k.cfg.max_tx_msg = MAX_MSG;
    k.cfg.bundle = s.cfg.bundle;
    k.cfg.bundle_size = s.cfg.bundle_size;
    k.cfg.bundle_hash = s.cfg.bundle != NULL ? s.conn->bundle_hash : NULL;
    k.session = l_session;
    k.data = l_data;
    k.want = l_want;
    k.prefs = l_prefs;
    k.log = log_line;
    if (page_running()) {
        return DEVUI_OK;
    }
    rc = page_start(&k);
    if (rc == PAGE_OK) {
        LOGI("página local no ar na porta %u", (unsigned)k.port);
    }
    return rc == PAGE_OK ? DEVUI_OK : rc == PAGE_ADDRESS ? DEVUI_E_INVALID_ARG : DEVUI_E_FAIL;
}

typedef struct {
    char *out;
    size_t size;
} text_t;

static devui_err_t j_local_secret(void *arg)
{
    const text_t *t = (const text_t *)arg;
    return page_secret(t->out, t->size) ? DEVUI_OK : DEVUI_E_INVALID_STATE;
}

static devui_err_t j_local_renew(void *arg)
{
    (void)arg;
    return !page_running() ? DEVUI_E_INVALID_STATE : page_renew() ? DEVUI_OK : DEVUI_E_FAIL;
}

/* A close that finds no room behind what the transport holds is owed, never lost. */
static void session_close_now(uint16_t session, uint16_t reason, uint32_t conn)
{
    size_t i;
    if (conn != s.conn->conn_seq || devui_conn_session_close(s.conn, session, reason) != DEVUI_ERR_QUEUE_FULL) {
        return;
    }
    for (i = 0; i < SESSIONS; i++) {
        if (s.owed[i].session == 0) {
            s.owed[i].session = session;
            s.owed[i].reason = reason;
            s.owed[i].conn = conn;
            return;
        }
    }
}

static void history_tell(const history_t *h)
{
    devui_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = h->type;
    ev.history = &h->h;
    os_mutex_lock(s.mu);
    s.history_pending -= sizeof *h + h->h.len;
    os_mutex_unlock(s.mu);
    emit_ev(&ev);
}

static void run(node_t *n)
{
    if (n->kind == N_JOB) {
        job_t *j = (job_t *)n;
        devui_err_t rc = j->fn != NULL ? j->fn(j->arg) : DEVUI_E_INVALID_STATE;
        bool left;
        os_mutex_lock(s.mu);
        j->rc = rc;
        j->done = true;
        left = j->left;
        os_cond_broadcast(s.answered);
        os_mutex_unlock(s.mu);
        if (left) {
            free(j);
        }
        return;
    }
    if (n->kind == N_CALL) {
        call_run((call_t *)n);
    } else if (n->kind == N_HISTORY) {
        history_tell((history_t *)n);
#ifdef DEVUI_DIRECT
    } else if (n->kind == N_RTC) {
        out_t *o = (out_t *)n;
        (void)devui_conn_rtc(s.conn, o->session, o->data, o->len); /* offline: the page asks again */
#endif
    } else {
        out_t *o = (out_t *)n;
        if (o->local) {
            if (n->kind == N_SESSION_CLOSE) {
                if (page_close(o->session, o->reason)) {
                    devui_conn_contract_local(s.conn, false);
                    devui_conn_contract_local_session(s.conn, o->session, false, NULL);
                }
            } else if (n->kind == N_REPLY) {
                (void)page_reply(o->session, o->conn, o->id, o->flags, o->data, o->len);
            } else {
                (void)page_send(o->session, o->flags, o->data, o->len);
            }
            os_mutex_lock(s.mu);
            s.local_pending -= o->need;
            os_mutex_unlock(s.mu);
        } else if (n->kind == N_SESSION_CLOSE) {
            session_close_now(o->session, o->reason, o->conn);
        } else {
            int rc = n->kind == N_SEND
                         ? devui_conn_send(s.conn, o->session, o->flags, o->data, o->len)
                         : devui_conn_reply(s.conn, o->conn, o->session, o->id, o->flags, o->data, o->len);
            if (rc != DEVUI_OK && rc != DEVUI_ERR_STATE && rc != DEVUI_ERR_STALE) { /* those: it ended meanwhile (D8) */
                LOGW("envio recusado pela conexão (%lu B, %d)", (unsigned long)o->len, rc);
            }
            tx_took(o->need);
            if (n->kind == N_SEND && o->session == DEVUI_ALL && page_running()) {
                (void)page_send(DEVUI_ALL, o->flags, o->data, o->len); /* for all: the local tabs too */
            }
        }
    }
    free(n);
}

static node_t *pop(void)
{
    node_t *n;
    os_mutex_lock(s.mu);
    n = s.head;
    if (n != NULL) {
        s.head = n->next;
        if (s.head == NULL) {
            s.tail = NULL;
        }
    }
    os_mutex_unlock(s.mu);
    return n;
}

static void push_locked(node_t *n)
{
    n->next = NULL;
    if (s.tail != NULL) {
        s.tail->next = n;
    } else {
        s.head = n;
    }
    s.tail = n;
    os_wake(&s.wake);
}

/* --- the binary contract (contract.c has devui_publish) --------------------------------------------------------------- */

bool contract_ready(void)
{
    return ready();
}

void contract_lock(void *ctx)
{
    (void)ctx;
    os_mutex_lock(s.ctmu);
}

void contract_unlock(void *ctx)
{
    (void)ctx;
    os_mutex_unlock(s.ctmu);
}

uint32_t contract_owner(void)
{
    uint32_t gen;
    os_mutex_lock(s.mu);
    gen = s.owner_gen;
    os_mutex_unlock(s.mu);
    return gen;
}

void contract_use(devui_conn_contract_t *k)
{
    os_mutex_lock(s.mu);
    s.contract = k;
    os_wake(&s.wake);
    os_mutex_unlock(s.mu);
}

devui_conn_contract_t *contract_used(void)
{
    devui_conn_contract_t *k;
    os_mutex_lock(s.mu);
    k = s.contract;
    os_mutex_unlock(s.mu);
    return k;
}

void contract_wake(void)
{
    os_wake(&s.wake);
}

static size_t k_tx_pending(void *ctx)
{
    size_t n;
    (void)ctx;
    os_mutex_lock(s.mu);
    n = s.tx_pending;
    os_mutex_unlock(s.mu);
    return n;
}

static bool k_tx_take(void *ctx, size_t need)
{
    bool fits;
    (void)ctx;
    os_mutex_lock(s.mu);
    s.core_txq = s.conn->txq_len;
    fits = s.tx_pending + s.core_txq + need <= DEVUI_CONN_TXQ;
    s.tx_pending += fits ? need : 0u;
    os_mutex_unlock(s.mu);
    return fits;
}

static void k_tx_done(void *ctx, size_t need)
{
    (void)ctx;
    tx_took(need);
}

static bool k_local(void *ctx, const uint8_t *msg, size_t len, bool state)
{
    (void)ctx;
    return page_send(DEVUI_ALL, state ? DEVUI_F_STATE : 0u, msg, len) == DEVUI_OK;
}

static bool h_quota_take(void *ctx, size_t bytes); /* below, with the rest of the start */

int contract_reply(void *ctx, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    const size_t need = len + DEVUI_CONN_TXQ_HDR + sealed();
    int rc = DEVUI_ERR_QUOTA;
    if (session >= DEVUI_SESSION_LOCAL_MIN) {
        return page_reply(session, conn, id, flags, data, len);
    }
    if (!k_tx_take(ctx, need)) {
        return DEVUI_ERR_QUEUE_FULL;
    }
    if (h_quota_take(ctx, len)) {
        rc = devui_conn_reply(s.conn, conn, session, id, flags, data, len);
    }
    tx_took(need);
    return rc;
}

static void history_push(devui_event_type_t type, const devui_history_t *what)
{
    const size_t size = sizeof(history_t) + what->len;
    history_t *h = (history_t *)calloc(1, size);
    bool lost = false;
    if (h != NULL) {
        h->n.kind = N_HISTORY;
        h->type = type;
        h->h = *what;
        if (what->len > 0) {
            memcpy(h->record, what->record, what->len);
            h->h.record = h->record;
        }
    }
    os_mutex_lock(s.mu);
    /* an answer of the cloud never comes again, and is small: it goes in with no room left too */
    if (h != NULL && (type == DEVUI_EV_HISTORY_STORED || s.history_pending + size <= HISTORY_ROOM)) {
        s.history_pending += size;
        push_locked(&h->n);
        h = NULL;
        s.history_lost = s.history_lost && type != DEVUI_EV_HISTORY_SAMPLE;
    } else if (type == DEVUI_EV_HISTORY_SAMPLE) { /* the question comes again by itself */
        lost = !s.history_lost;
        s.history_lost = true;
        s.history_dropped++;
    }
    os_mutex_unlock(s.mu);
    free(h);
    if (lost) {
        LOGW("histórico: o programa não recebe as amostras (SDK parado, ou o callback preso): as novas se perdem");
    }
}

static void k_record(void *ctx, const uint8_t *record, uint32_t len)
{
    devui_history_t h;
    (void)ctx;
    memset(&h, 0, sizeof h);
    h.record = record;
    h.len = len;
    h.series = devui_get_u32(record + 4); /* the record's head: devui_contract.h */
    h.number = devui_get_u32(record + 8);
    history_push(DEVUI_EV_HISTORY_SAMPLE, &h);
}

static void k_want(void *ctx, const devui_contract_ask_t *ask)
{
    devui_history_t h;
    (void)ctx;
    memset(&h, 0, sizeof h);
    h.series = ask->series;
    h.number = ask->after;
    h.bytes = ask->bytes;
    h.id = ask->id;
    history_push(DEVUI_EV_HISTORY_WANT, &h);
}

static void k_stored(void *ctx, uint32_t series, uint32_t last, bool stored)
{
    devui_history_t h;
    (void)ctx;
    memset(&h, 0, sizeof h);
    h.series = series;
    h.number = last;
    h.stored = stored;
    history_push(DEVUI_EV_HISTORY_STORED, &h);
}

const devui_conn_contract_port_t contract_port = {NULL, h_now, contract_lock, contract_unlock, k_tx_pending, k_tx_take, k_tx_done,
                                                  k_local, k_record, k_want, k_stored};

/* The contract of the last devui_publish on this connection, with the tabs that opened before it. */
static void contract_attach(void)
{
    devui_conn_contract_t *k;
    size_t i;
    os_mutex_lock(s.mu);
    k = s.contract;
    os_mutex_unlock(s.mu);
    if (k == NULL || s.conn->contract == k) {
        return;
    }
    devui_conn_contract_attach(s.conn, k);
    for (i = page_tabs(); i > 0; i--) {
        devui_conn_contract_local(s.conn, true);
    }
}

typedef struct {
    uint32_t id, len, used;
    const uint8_t *records;
} give_t;

static devui_err_t j_give(void *arg)
{
    give_t *g = (give_t *)arg;
    if (s.conn->contract == NULL || !s.conn->contract->e.c->history_app) {
        return DEVUI_E_NOT_FOUND;
    }
    switch (devui_conn_contract_give(s.conn, g->id, g->records, g->len, &g->used)) {
    case DEVUI_CONTRACT_GIVE_BUILT:
    case DEVUI_CONTRACT_GIVE_END: return DEVUI_OK;
    case DEVUI_CONTRACT_GIVE_BAD: return DEVUI_E_INVALID_ARG;
    default: return DEVUI_E_INVALID_STATE;
    }
}

static devui_err_t j_flush(void *arg)
{
    devui_contract_status_t st;
    (void)arg;
    if (!devui_conn_contract_status(s.conn, &st) || !st.pending) {
        return DEVUI_OK;
    }
    if (devui_conn_contract_flush(s.conn)) {
        return DEVUI_E_TIMEOUT; /* not yet */
    }
    /* just connected, and the cloud did not say yet whether it takes the samples: worth the wait */
    return st.mode == DEVUI_CONTRACT_MODE_SCREEN && s.conn->contract->per_s != 0 && s.conn->contract->result == 0
               ? DEVUI_E_TIMEOUT
               : DEVUI_E_INVALID_STATE;
}

static devui_err_t j_history(void *arg)
{
    devui_history_status_t *out = (devui_history_status_t *)arg;
    devui_contract_status_t st;
    if (!devui_conn_contract_status(s.conn, &st) || st.series == 0) { /* 0: no history, by the contract or by the vault */
        return DEVUI_E_NOT_FOUND;
    }
    memset(out, 0, sizeof *out);
    out->state = st.mode == DEVUI_CONTRACT_MODE_OFFLINE ? DEVUI_HISTORY_OFFLINE
                 : st.mode == DEVUI_CONTRACT_MODE_ALL   ? DEVUI_HISTORY_ON
                                                        : DEVUI_HISTORY_WAITING;
    out->pending = st.pending;
    out->series = st.series;
    out->first = st.first;
    out->unsent = st.unsent;
    out->next = st.next;
    out->used = st.used;
    os_mutex_lock(s.mu);
    out->dropped = st.dropped + s.history_dropped;
    os_mutex_unlock(s.mu);
    out->refused = st.refused;
    return DEVUI_OK;
}

#ifdef DEVUI_DIRECT
/* --- the direct channel --------------------------------------------------------------------------------------------- */

static void rtc_send(uint16_t session, const uint8_t *tlvs, size_t n) /* from the channel's thread */
{
    out_t *o = (out_t *)calloc(1, sizeof *o + n);
    if (o == NULL) {
        return;
    }
    o->n.kind = N_RTC;
    o->session = session;
    o->len = n;
    memcpy(o->data, tlvs, n);
    os_mutex_lock(s.mu);
    if (s.status != DEVUI_STATUS_STOPPED) { /* also while it stops: the closes */
        push_locked(&o->n);
        o = NULL;
    }
    os_mutex_unlock(s.mu);
    free(o);
}

static void on_rtc(void *ctx, uint16_t session, const uint8_t *tlvs, size_t len)
{
    (void)ctx;
    if (s.cfg.direct) {
        direct_frame(session, tlvs, len);
    }
}
#endif

/* --- the simple database and the requests through the cloud --------------------------------------------------------- */

static rec_t *rec_new(rec_t **list, void *ctx)
{
    rec_t *r = (rec_t *)calloc(1, sizeof *r);
    if (r != NULL) {
        r->ctx = ctx;
        r->next = *list;
        if (*list != NULL) {
            (*list)->prev = r;
        }
        *list = r;
    }
    return r;
}

static void rec_free(rec_t **list, rec_t *r)
{
    if (r->prev != NULL) {
        r->prev->next = r->next;
    } else {
        *list = r->next;
    }
    if (r->next != NULL) {
        r->next->prev = r->prev;
    }
    free(r);
}

static void db_core_cb(void *ctx, const devui_conn_db_result_t *c)
{
    rec_t *rec = (rec_t *)ctx;
    void (*cb)(const devui_db_result_t *, void *) = rec->cb.db;
    void *app = rec->ctx;
    devui_db_result_t r;
    rec_free(&s.db_recs, rec); /* first, so the callback may ask again */
    memset(&r, 0, sizeof r);
    r.status = c->status;
    r.result = c->result;
    r.answer = c->answer;
    r.len = c->len;
    r.retry_after_ms = c->retry_after_ms;
    r.error_code = c->error_code;
    r.queued = c->queued;
    if (cb != NULL) {
        cb(&r, app);
    }
}

/* A request that goes now leaves the room the sends queued before it were promised; refused, TX_READY tells of the room. */
static bool room_for(size_t need)
{
    bool fits;
    os_mutex_lock(s.mu);
    fits = !s.online || need > DEVUI_CONN_TXQ || s.tx_pending + s.conn->txq_len + need <= DEVUI_CONN_TXQ;
    if (!fits) {
        s.tx_refused = need > s.tx_refused ? need : s.tx_refused;
    }
    os_mutex_unlock(s.mu);
    return fits;
}

typedef struct {
    devui_db_req_t q;
    void (*cb)(const devui_db_result_t *r, void *ctx);
    void *ctx;
} db_arg_t;

static devui_err_t j_db(void *arg)
{
    const db_arg_t *d = (const db_arg_t *)arg;
    int n = devui_db_compose(NULL, 0, &d->q), rc;
    rec_t *rec;
    bool queued = s.dbq_buf != NULL && strcmp(d->q.op, "insert") == 0;
    size_t need = DEVUI_CONN_TXQ_HDR + 3u + (size_t)(n > 0 ? n : 0);
    if (!queued && !room_for(need)) {
        return DEVUI_E_NO_MEM;
    }
    rec = rec_new(&s.db_recs, d->ctx);
    if (rec == NULL) {
        return DEVUI_E_NO_MEM;
    }
    rec->cb.db = d->cb;
    rc = devui_conn_db(s.conn, &d->q, db_core_cb, rec);
    if (rc != DEVUI_OK) {
        rec_free(&s.db_recs, rec);
    }
    switch (rc) {
    case DEVUI_OK: return DEVUI_OK;
    case DEVUI_ERR_INVALID: return DEVUI_E_INVALID_ARG;
    case DEVUI_ERR_TOO_LARGE: return DEVUI_E_INVALID_SIZE;
    case DEVUI_ERR_DB_SLOTS: return DEVUI_ERR_DB_LIMIT;
    case DEVUI_ERR_QUEUE_FULL: return DEVUI_E_NO_MEM;
    case DEVUI_ERR: return queued ? DEVUI_E_FAIL : DEVUI_E_INVALID_STATE; /* the folder did not keep it; the connection just ended */
    default: return DEVUI_E_INVALID_STATE;
    }
}

/* The machine's alarms on the phones (P96; devui_alarms.h): a list on its way is in the heap, and the core's stop ends it
 * with its callback, as a request to the database. */
typedef struct {
    devui_conn_alarms_t a; /* first: the core gives its ctx, this */
    bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx);
    void (*cb)(const devui_alarms_result_t *r, void *ctx);
    void *ctx;
} alarms_rec_t;

typedef struct {
    uint16_t n;
    bool get;
    const char *tag;
    bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx);
    void (*cb)(const devui_alarms_result_t *r, void *ctx);
    void *ctx;
} alarms_arg_t;

static bool alarms_one(void *ctx, uint16_t i, devui_conn_alarm_t *out)
{
    const alarms_rec_t *rec = (const alarms_rec_t *)ctx;
    devui_alarm_t one;
    memset(&one, 0, sizeof one);
    if (!rec->alarm(i, &one, rec->ctx)) {
        return false;
    }
    out->id = one.id;
    out->text = one.text;
    out->note = one.note;
    out->route = one.route;
    out->at = one.at;
    out->hour = one.hour;
    out->minute = one.minute;
    out->days = one.days;
    return true;
}

static void alarms_done(void *ctx, const devui_conn_alarms_result_t *c)
{
    alarms_rec_t *rec = (alarms_rec_t *)ctx;
    devui_alarms_result_t r;
    memset(&r, 0, sizeof r);
    r.status = c->status;
    r.result = c->result;
    r.sent = c->sent;
    r.bad = c->bad;
    r.n = c->n;
    r.version = c->version;
    r.phones = c->phones;
    r.tag = c->tag;
    r.answer = c->answer;
    r.len = c->len;
    r.retry_after_ms = c->retry_after_ms;
    r.error_code = c->error_code;
    if (rec->cb != NULL) {
        rec->cb(&r, rec->ctx);
    }
    free(rec); /* after the callback: the tag is in it */
}

static bool alarms_room(void *ctx, size_t need)
{
    (void)ctx;
    return room_for(need);
}

static devui_err_t j_alarms(void *arg)
{
    const alarms_arg_t *d = (const alarms_arg_t *)arg;
    alarms_rec_t *rec = (alarms_rec_t *)calloc(1, sizeof *rec);
    int rc;
    if (rec == NULL) {
        return DEVUI_E_NO_MEM;
    }
    rec->a.alarm = alarms_one;
    rec->a.done = alarms_done;
    rec->a.room = alarms_room;
    rec->a.ctx = rec;
    rec->alarm = d->alarm;
    rec->cb = d->cb;
    rec->ctx = d->ctx;
    rc = d->get ? devui_conn_alarms_get(s.conn, &rec->a) : devui_conn_alarms_set(s.conn, &rec->a, d->n, d->tag);
    if (rc != DEVUI_OK) {
        free(rec);
    }
    switch (rc) {
    case DEVUI_OK: return DEVUI_OK;
    case DEVUI_ERR_INVALID: return DEVUI_E_INVALID_ARG;
    case DEVUI_ERR_UNSUPPORTED: return DEVUI_E_NOT_SUPPORTED;
    case DEVUI_ERR_DB_SLOTS: return DEVUI_ERR_DB_LIMIT;
    case DEVUI_ERR_QUEUE_FULL: return DEVUI_E_NO_MEM;
    default: return DEVUI_E_INVALID_STATE;
    }
}

typedef struct {
    uint8_t where;
    uint16_t max_records;
    size_t max_bytes;
} dbq_arg_t;

static devui_err_t j_db_queue(void *arg)
{
    const dbq_arg_t *d = (const dbq_arg_t *)arg;
    devui_db_queue_t q;
    uint8_t *buf = NULL;
    int rc;
    if (d->where != DEVUI_DB_QUEUE_OFF && (buf = (uint8_t *)malloc(d->max_bytes)) == NULL) {
        return DEVUI_E_NO_MEM;
    }
    if (devui_conn_db_queue(s.conn, NULL) != DEVUI_OK) {
        free(buf); /* from a callback of the queue going off: its room is still in use */
        return DEVUI_E_INVALID_STATE;
    }
    free(s.dbq_buf);
    s.dbq_buf = NULL;
    if (buf == NULL) {
        return DEVUI_OK;
    }
    memset(&q, 0, sizeof q);
    q.buf = buf;
    q.size = d->max_bytes;
    q.max_records = d->max_records;
    q.persist = d->where == DEVUI_DB_QUEUE_FLASH;
    rc = devui_conn_db_queue(s.conn, &q);
    if (rc != DEVUI_OK) {
        free(buf);
        return rc == DEVUI_ERR_TOO_LARGE ? DEVUI_E_INVALID_SIZE : DEVUI_E_INVALID_ARG;
    }
    s.dbq_buf = buf;
    return DEVUI_OK;
}

static void fetch_core_cb(void *ctx, const devui_conn_fetch_ev_t *c)
{
    rec_t *rec = (rec_t *)ctx;
    void (*cb)(const devui_fetch_event_t *, void *) = rec->cb.fetch;
    void *app = rec->ctx;
    devui_fetch_event_t e;
    if (c->kind == DEVUI_FETCH_EV_END) {
        rec_free(&s.fetch_recs, rec);
    }
    memset(&e, 0, sizeof e);
    e.kind = (uint8_t)c->kind;
    e.result = c->result;
    e.status = c->status;
    e.type = c->type;
    e.type_len = c->type_len;
    e.location = c->location;
    e.location_len = c->location_len;
    e.size = c->size;
    e.tag = c->tag;
    e.data = c->data;
    e.len = c->len;
    e.offset = c->offset;
    e.retry_after_ms = c->retry_after_ms;
    e.error_code = c->error_code;
    if (cb != NULL) {
        cb(&e, app);
    }
}

typedef struct {
    const devui_fetch_request_t *q;
    void (*cb)(const devui_fetch_event_t *e, void *ctx);
    void *ctx;
} fetch_arg_t;

static devui_err_t j_fetch(void *arg)
{
    const fetch_arg_t *d = (const fetch_arg_t *)arg;
    devui_conn_fetch_header_t h[DEVUI_FETCH_HEADERS_N];
    devui_conn_fetch_req_t q;
    rec_t *rec;
    uint8_t i;
    int rc;
    size_t need = DEVUI_CONN_TXQ_HDR + 64u + strlen(d->q->url) + d->q->body_len; /* 64: the rest of the frame, at most */
    for (i = 0; i < d->q->n_headers; i++) {
        need += 8u + (d->q->headers[i].name != NULL ? strlen(d->q->headers[i].name) : 0u) +
                (d->q->headers[i].value != NULL ? strlen(d->q->headers[i].value) : 0u);
    }
    if (!room_for(need)) {
        return DEVUI_E_NO_MEM;
    }
    memset(&q, 0, sizeof q);
    for (i = 0; i < d->q->n_headers; i++) {
        h[i].name = d->q->headers[i].name;
        h[i].value = d->q->headers[i].value;
    }
    q.url = d->q->url;
    q.method = d->q->method;
    q.headers = d->q->n_headers > 0 ? h : NULL;
    q.n_headers = d->q->n_headers;
    q.body = d->q->body;
    q.body_len = d->q->body_len;
    q.tag = d->q->tag;
    q.max = d->q->max;
    rec = rec_new(&s.fetch_recs, d->ctx);
    if (rec == NULL) {
        return DEVUI_E_NO_MEM;
    }
    rec->cb.fetch = d->cb;
    rc = devui_conn_fetch(s.conn, &q, fetch_core_cb, rec);
    if (rc != DEVUI_OK) {
        rec_free(&s.fetch_recs, rec);
    }
    switch (rc) {
    case DEVUI_OK: return DEVUI_OK;
    case DEVUI_ERR_INVALID: return DEVUI_E_INVALID_ARG;
    case DEVUI_ERR_TOO_LARGE: return DEVUI_E_INVALID_SIZE;
    case DEVUI_ERR_UNSUPPORTED: return DEVUI_ERR_FETCH_OFF;
    case DEVUI_ERR_FETCH_SLOTS:
    case DEVUI_ERR_FETCH_BUCKET: return DEVUI_ERR_FETCH_LIMIT;
    case DEVUI_ERR_QUEUE_FULL: return DEVUI_E_NO_MEM;
    default: return DEVUI_E_INVALID_STATE;
    }
}

/* After the core's stop, which ended each request with its callback; the queue's copy in the folder stays. */
static void requests_stop(void)
{
    devui_conn_db_queue_release(s.conn);
    while (s.db_recs != NULL) {
        rec_free(&s.db_recs, s.db_recs);
    }
    while (s.fetch_recs != NULL) {
        rec_free(&s.fetch_recs, s.fetch_recs);
    }
    free(s.dbq_buf);
    s.dbq_buf = NULL;
}

/* --- the other jobs ------------------------------------------------------------------------------------------------- */

static devui_err_t j_pair_begin(void *arg)
{
    int rc = devui_conn_pair_begin(s.conn);
    (void)arg;
    return rc == DEVUI_OK ? DEVUI_OK : rc == DEVUI_ERR_OWNED ? DEVUI_ERR_HAS_OWNER : DEVUI_E_INVALID_STATE;
}

static devui_err_t j_pair_confirm(void *arg)
{
    (void)arg;
    return devui_conn_pair_confirm(s.conn) > 0 ? DEVUI_OK : DEVUI_E_INVALID_STATE;
}

typedef struct {
    const uint8_t *p;
    size_t len;
} bytes_t;

static devui_err_t j_audit(void *arg)
{
    const bytes_t *b = (const bytes_t *)arg;
    uint64_t now = os_unix_ms();
    /* the machine's own clock goes with it only when it is valid; the event's time is the cloud's (spec §13c) */
    int rc = devui_conn_audit(s.conn, (const char *)b->p, b->len, (int64_t)(now / 1000u) >= s.floor ? now : 0u);
    switch (rc) {
    case DEVUI_OK: return DEVUI_OK;
    case DEVUI_ERR_INVALID: return DEVUI_E_INVALID_ARG;
    case DEVUI_ERR_UNSUPPORTED: return DEVUI_E_NOT_SUPPORTED;
    case DEVUI_ERR_QUOTA: return DEVUI_ERR_OVER_QUOTA;
    case DEVUI_ERR_QUEUE_FULL: return DEVUI_E_NO_MEM;
    default: return DEVUI_E_INVALID_STATE;
    }
}

typedef struct {
    const char *text, *route;
    size_t text_len, route_len;
    uint8_t kind, level;
} notify_t;

static devui_err_t j_notify(void *arg)
{
    const notify_t *n = (const notify_t *)arg;
    switch (devui_conn_notify(s.conn, n->text, n->text_len, n->kind, n->level, n->route, n->route_len)) {
    case DEVUI_OK: return DEVUI_OK;
    case DEVUI_ERR_INVALID: return DEVUI_E_INVALID_ARG;
    case DEVUI_ERR_UNSUPPORTED: return DEVUI_E_NOT_SUPPORTED;
    case DEVUI_ERR_QUOTA: return DEVUI_ERR_OVER_QUOTA;
    case DEVUI_ERR_QUEUE_FULL: return DEVUI_E_NO_MEM;
    default: return DEVUI_E_INVALID_STATE;
    }
}

static devui_err_t j_trust_order(void *arg)
{
    const bytes_t *b = (const bytes_t *)arg;
    int rc = devui_conn_trust_order(s.conn, b->p, b->len);
    return rc < 0 ? DEVUI_E_INVALID_STATE : rc == DEVUI_ORDER_OK ? DEVUI_OK : DEVUI_E_INVALID_ARG;
}

static devui_err_t j_vault_text(void *arg)
{
    return devui_conn_vault_psk_text(s.conn, (char *)arg) == DEVUI_OK ? DEVUI_OK : DEVUI_E_INVALID_STATE;
}

static devui_err_t j_vault_reset(void *arg)
{
    int rc = devui_conn_vault_reset(s.conn, arg != NULL);
    return rc == DEVUI_OK ? DEVUI_OK : rc == DEVUI_ERR_STATE || rc == DEVUI_ERR_NO_ENTROPY ? DEVUI_E_INVALID_STATE : DEVUI_E_FAIL;
}

static devui_err_t j_vault_enroll(void *arg)
{
    return devui_conn_vault_enroll(s.conn, arg != NULL) == DEVUI_OK ? DEVUI_OK : DEVUI_E_INVALID_STATE;
}

#ifdef DEVUI_DIRECT
/* Every direct channel ends, telling the cloud and its page, with the connection still up. Its callback may be waiting for this
 * very thread (a call that runs here): what is queued is answered meanwhile. */
static void direct_end(void)
{
    node_t *n;
    direct_stop_ask();
    while (!direct_stopped()) {
        n = pop();
        if (n == NULL) {
            os_sleep_ms(2);
        } else {
            if (n->kind == N_JOB) {
                ((job_t *)n)->fn = NULL;
            }
            run(n);
        }
    }
    for (n = pop(); n != NULL; n = pop()) { /* the closes it left, while there is a connection to take them */
        if (n->kind == N_JOB) {
            ((job_t *)n)->fn = NULL;
        }
        run(n);
    }
}
#endif

/* The reset is asked: the program's calls stop here, and j_reset runs once the callback returned. */
static bool reset_take(void)
{
    bool yes;
    os_mutex_lock(s.mu);
    yes = s.accepting;
    if (yes) {
        s.accepting = false;
        s.reset_asked = true;
        os_wake(&s.wake);
    }
    os_mutex_unlock(s.mu);
    return yes;
}

/* A reset asked inside a callback of the program runs once the callback returned, and what it is goes to the folder now: a program
 * that ends right after asking finds it done by the next devui_start. In the SDK's thread, as everything that writes there. */
static devui_err_t j_reset_ask(void *arg)
{
    (void)arg;
    if (!reset_take()) {
        return DEVUI_E_INVALID_STATE;
    }
    if (s.owner_event != 0) { /* inside OWNER_CHANGED: the new owner is the one that ends, and the core stores it only after */
        uint8_t g[4];
        devui_put_u32(g, s.owner_event);
        (void)h_store(NULL, DEVUI_STORE_OWNER_GEN_KEY, g, sizeof g);
    }
    (void)devui_reset_begin(&s.hal.storage, s.conn->owner_unknown ? DEVUI_RESET_UNKNOWN : 0u);
    return DEVUI_OK;
}

/* The factory reset (spec §6.4), in the order devui_reset_begin says; the SDK stops after it. Never inside a callback of
 * the program: the core, the page and the queue it empties are in the middle of something there (devui_factory_reset). */
static devui_err_t j_reset(void *arg)
{
    devui_reset_t kind;
    devui_err_t rc;
    bool sent;
    (void)arg;
    os_mutex_lock(s.mu);
    s.accepting = false; /* the callbacks of what ends below find the SDK stopped */
    s.reset_asked = false;
    os_mutex_unlock(s.mu);
#ifdef DEVUI_DIRECT
    if (s.cfg.direct) {
        direct_end();
    }
#endif
    kind = devui_reset_begin(&s.hal.storage, s.conn->owner_unknown ? DEVUI_RESET_UNKNOWN : 0u);
    page_stop(); /* the tabs close before the password goes with the rest */
    why(DEVUI_OFFLINE_STOPPED, 0);
    sent = devui_conn_unpair(s.conn) == DEVUI_OK; /* the close with 1000 went with it (t_close) */
    requests_stop();
    LOGI("reset de fábrica: %s", sent ? "a nuvem foi avisada" : "sem conexão; a nuvem é avisada na próxima");
    os_mutex_lock(s.mu);
    s.stop_asked = true;
    os_mutex_unlock(s.mu);
    rc = erase_data(kind);
    if (rc == DEVUI_OK) {
        emit(DEVUI_EV_UNPAIRED, 0);
    }
    return rc;
}

/* --- the SDK's thread ----------------------------------------------------------------------------------------------- */

static void wire_step(void)
{
    uint16_t code = 0;
    int rc;
    if (s.wire == NULL || s.close_pending) {
        return;
    }
    if (!s.wire_open_told) {
        wire_state_t st = wire_state(s.wire);
        if (st == WIRE_FAILED) {
            if (wire_reached(s.wire)) {
                LOGW("conexão: %s", wire_why(s.wire));
            } else {
                LOGI("conexão: %s", wire_why(s.wire));
            }
            why(DEVUI_OFFLINE_NETWORK, 0);
            ended(0);
        } else if (st == WIRE_UP) {
            int64_t f = wire_floor(s.wire);
            if (f > s.floor) {
                uint8_t b[8];
                int i;
                s.floor = f;
                for (i = 0; i < 8; i++) {
                    b[i] = (uint8_t)((uint64_t)f >> (8 * i));
                }
                (void)h_store(NULL, DEVUI_STORE_FLOOR_KEY, b, sizeof b);
            }
            s.wire_open_told = true;
            s.last_rx = s.last_ping = os_mono_ms();
            devui_conn_on_open(s.conn);
        }
        return;
    }
    rc = wire_read(s.wire, on_message, NULL, &code);
    if (s.close_pending || s.wire == NULL || rc == WIRE_OK) {
        return;
    }
    if (rc == WIRE_REFUSED) {
        t_close(NULL, code);
    } else {
        why(rc == WIRE_CLOSED ? DEVUI_OFFLINE_CLOUD : rc == WIRE_STALLED ? DEVUI_OFFLINE_SEND_STALLED : DEVUI_OFFLINE_NETWORK,
            code);
        ended(code);
    }
}

static void keepalive(uint64_t now)
{
    if (s.wire == NULL || !s.wire_open_told || s.close_pending) {
        return;
    }
    if (now - s.last_rx >= s.silence_ms) {
        LOGW("conexão: sem resposta do servidor há %lu ms", (unsigned long)(now - s.last_rx));
        why(DEVUI_OFFLINE_SILENT, 0);
        ended(0);
    } else if (now - s.last_ping >= s.ping_ms) {
        s.last_ping = now;
        if (wire_ping(s.wire) != WIRE_OK) {
            why(DEVUI_OFFLINE_NETWORK, 0);
            ended(0);
        }
    }
}

/* What ended is told to the core out of any call of its own. */
static void tell_closed(void)
{
    if (s.close_pending) {
        wire_close(s.wire, 0, 0);
        s.wire = NULL;
        s.wire_open_told = false;
        s.close_pending = false;
        devui_conn_on_closed(s.conn, s.close_code);
    }
}

static void room(void)
{
    bool tell;
    os_mutex_lock(s.mu);
    s.core_txq = s.conn->txq_len;
    tell = s.tx_refused != 0 && s.tx_pending + s.core_txq + s.tx_refused <= DEVUI_CONN_TXQ;
    if (tell) {
        s.tx_refused = 0;
    }
    os_mutex_unlock(s.mu);
    if (tell) {
        emit(DEVUI_EV_TX_READY, 0);
    }
}

/* Everything the SDK holds but its thread, back; what waited is answered. */
static void finish(void)
{
    node_t *n;
#ifdef DEVUI_DIRECT
    if (s.cfg.direct) {
        direct_end();
    }
#endif
    os_mutex_lock(s.mu);
    s.accepting = false;
    os_mutex_unlock(s.mu);
    page_stop();
    why(DEVUI_OFFLINE_STOPPED, 0);
    devui_conn_stop(s.conn); /* the close with 1000; each request ends with its callback */
    requests_stop();
    wire_close(s.wire, 0, 0);
    s.wire = NULL;
    s.wire_open_told = s.close_pending = false;
    set_status(DEVUI_STATUS_CONNECTING);
    while ((n = pop()) != NULL) {
        if (n->kind == N_JOB) {
            ((job_t *)n)->fn = NULL;
        }
        run(n); /* a send is dropped (at most once), a call is told as not sent, a job refused */
    }
    devui_conn_deinit(s.conn);
    identity_free(&s.id);
    store_close(s.store);
    s.store = NULL;
    os_mutex_lock(s.mu);
    s.status = DEVUI_STATUS_STOPPED;
    s.self = 0;
    s.has_prefs = false;
    os_mutex_unlock(s.mu);
}

/* What the program had queued when this begins, SERVE_MAX at most: a program that never stops sending must not hold the
 * thread. True when something is left. */
static bool serve(void)
{
    size_t n = 0;
    const node_t *q;
    node_t *one;
    bool left;
    os_mutex_lock(s.mu);
    for (q = s.head; q != NULL && n < SERVE_MAX; q = q->next) {
        n++;
    }
    os_mutex_unlock(s.mu);
    while (n-- > 0 && !stopping() && (one = pop()) != NULL) {
        run(one);
    }
    os_mutex_lock(s.mu);
    left = s.head != NULL;
    os_mutex_unlock(s.mu);
    return left;
}

static bool wire_waits(void)
{
    return s.wire != NULL && s.wire_open_told && !s.close_pending && wire_ready(s.wire);
}

static void thread_main(void *arg)
{
    bool reset, left = false;
    (void)arg;
    os_mutex_lock(s.mu);
    s.self = os_thread_self();
    os_mutex_unlock(s.mu);
    if (s.unpaired_owed) {
        s.unpaired_owed = false;
        emit(DEVUI_EV_UNPAIRED, 0);
    }
    devui_conn_start(s.conn, DEVUI_START_DELIBERATE);
    while (!stopping()) {
        os_wait_t w[2 + PAGE_WAITS];
        size_t n_page, i;
        bool now_ready = wire_waits();
        uint64_t end;
        w[0].sock = s.wake.rd;
        w[0].want = OS_READ;
        w[1].sock = s.wire != NULL && s.wire_open_told ? wire_sock(s.wire) : OS_NO_SOCK;
        w[1].want = OS_READ;
        n_page = page_waits(w + 2);
        if (os_wait(w, 2 + n_page, now_ready || left ? 0 : TICK_MS) < 0) {
            os_sleep_ms(TICK_MS);
        }
        if (w[0].got != 0) {
            os_wake_clear(&s.wake);
        }
        if (w[1].got != 0) {
            s.last_rx = os_mono_ms();
        }
        if (!s.wire_open_told || w[1].got != 0 || now_ready) {
            wire_step();
        }
        page_step(w + 2, n_page);
        end = os_mono_ms() + NET_TURN_MS;
        left = serve();
        while (!stopping() && wire_waits() && os_mono_ms() < end) { /* a message may make the program send: in turns */
            wire_step();
            left = serve();
        }
        if (stopping()) {
            break;
        }
        tell_closed();
        contract_attach();
        devui_conn_tick(s.conn);
        look();
        for (i = 0; i < SESSIONS; i++) {
            if (s.owed[i].session != 0) {
                uint16_t sess = s.owed[i].session;
                s.owed[i].session = 0;
                session_close_now(sess, s.owed[i].reason, s.owed[i].conn);
            }
        }
        keepalive(os_mono_ms());
        tell_closed();
        room();
    }
    os_mutex_lock(s.mu);
    reset = s.reset_asked;
    os_mutex_unlock(s.mu);
    if (reset) {
        (void)j_reset(NULL); /* a callback asked for it, and returned */
    }
    finish();
    OPENSSL_thread_stop();
}

/* Runs fn in the SDK's thread and gives its answer; at once from a callback. wait_ms 0: as long as it takes (arg is the
 * caller's own, so it never leaves before the answer). */
static devui_err_t run_there(devui_err_t (*fn)(void *arg), void *arg, uint32_t wait_ms)
{
    uint64_t end;
    devui_err_t rc;
    job_t *j;
    if (!ready()) {
        return DEVUI_E_FAIL;
    }
    os_mutex_lock(s.mu);
    if (!s.accepting) {
        os_mutex_unlock(s.mu);
        return DEVUI_E_INVALID_STATE;
    }
    if (s.self == os_thread_self()) {
        os_mutex_unlock(s.mu);
        return fn(arg);
    }
    j = (job_t *)calloc(1, sizeof *j);
    if (j == NULL) {
        os_mutex_unlock(s.mu);
        return DEVUI_E_NO_MEM;
    }
    j->n.kind = N_JOB;
    j->fn = fn;
    j->arg = arg;
    push_locked(&j->n);
    end = os_mono_ms() + wait_ms;
    while (!j->done) {
        uint64_t now = os_mono_ms();
        if (wait_ms != 0 && now >= end) {
            j->left = true;
            os_mutex_unlock(s.mu);
            return DEVUI_E_TIMEOUT;
        }
        (void)os_cond_wait_ms(s.answered, s.mu, wait_ms != 0 ? (uint32_t)(end - now) : 1000u);
    }
    rc = j->rc;
    os_mutex_unlock(s.mu);
    free(j);
    return rc;
}

/* --- start and stop ------------------------------------------------------------------------------------------------- */

static void cfg_free(void)
{
    const char *const own[] = {s.cfg.data_dir, s.cfg.project_key, s.cfg.fw_version, s.cfg.provision_token,
                               s.cfg.host, s.cfg.ca_pem, s.cfg.local_address, s.cfg.direct_address};
    size_t i;
    if (s.cfg.provision_token != NULL) {
        OPENSSL_cleanse((void *)(uintptr_t)s.cfg.provision_token, strlen(s.cfg.provision_token));
    }
    for (i = 0; i < sizeof own / sizeof *own; i++) {
        free((void *)(uintptr_t)own[i]);
    }
    memset(&s.cfg, 0, sizeof s.cfg);
}

static bool dup(const char **p)
{
    size_t n;
    char *c;
    if (*p == NULL) {
        return true;
    }
    n = strlen(*p) + 1;
    c = (char *)malloc(n);
    if (c != NULL) {
        memcpy(c, *p, n);
    }
    *p = c;
    return c != NULL;
}

/* The program's configuration as this version reads it: a shorter one (an older header) leaves the rest at zero. */
static devui_err_t cfg_take(const devui_config_t *in)
{
    devui_config_t c;
    size_t i;
    bool ok = true;
    memset(&c, 0, sizeof c);
    if (in == NULL || in->struct_size < offsetof(devui_config_t, log_ctx) + sizeof in->log_ctx ||
        in->struct_size > 65536u) {
        return DEVUI_E_INVALID_ARG;
    }
    for (i = sizeof c; i < in->struct_size; i++) { /* a field this version does not know, and not at its default */
        if (((const uint8_t *)in)[i] != 0) {
            LOGE("o programa foi compilado com um devui.h mais novo e usa um campo que esta biblioteca não conhece");
            return DEVUI_E_INVALID_ARG;
        }
    }
    memcpy(&c, in, in->struct_size < sizeof c ? in->struct_size : sizeof c);
    c.struct_size = sizeof c;
    if (c.host == NULL || c.host[0] == '\0') {
        c.host = DEVUI_RELEASE_HOST;
    }
    if (c.port == 0) {
        c.port = DEVUI_RELEASE_PORT;
    }
    if (c.data_dir == NULL || c.data_dir[0] == '\0' || c.fw_version == NULL || c.fw_version[0] == '\0' ||
        strlen(c.fw_version) > 32u || strlen(c.host) > 253u ||
        (c.options & ~(uint32_t)(DEVUI_OPT_READER_DATA | DEVUI_OPT_OWNER_EVENT | DEVUI_OPT_PHONE)) != 0 ||
        (c.provision_token != NULL && strlen(c.provision_token) > DEVUI_PROVISION_TOKEN_MAX) ||
        (c.bundle_sig != NULL) != (c.bundle_sig_size != 0) ||
        (c.bundle_sig != NULL && c.bundle_sig_size != DEVUI_BUNDLE_SIG_LEN) || (c.bundle != NULL) != (c.manifest != NULL)) {
        return DEVUI_E_INVALID_ARG;
    }
#ifdef DEVUI_DIRECT
    if (c.direct && (c.vault || !direct_address_ok(c.direct_address, c.direct_port))) {
        LOGE(c.vault ? "o canal direto ainda não funciona com o modo cofre" : "direct_address: um IP por endereço, com porta se direct_port for 0");
        return DEVUI_E_INVALID_ARG;
    }
#else
    if (c.direct) {
        LOGE("esta biblioteca foi compilada sem o canal direto");
        return DEVUI_E_NOT_SUPPORTED;
    }
#endif
    if (c.ca_pem == NULL && strcmp(c.host, DEVUI_RELEASE_HOST) != 0) {
        LOGE("outro servidor (%s) pede as raízes dele (ca_pem)", c.host);
        return DEVUI_E_INVALID_ARG;
    }
    s.cfg = c;
    ok = dup(&s.cfg.data_dir) && ok;
    ok = dup(&s.cfg.project_key) && ok;
    ok = dup(&s.cfg.fw_version) && ok;
    ok = dup(&s.cfg.provision_token) && ok;
    ok = dup(&s.cfg.host) && ok;
    ok = dup(&s.cfg.ca_pem) && ok;
    ok = dup(&s.cfg.local_address) && ok;
    ok = dup(&s.cfg.direct_address) && ok;
    return ok ? DEVUI_OK : DEVUI_E_NO_MEM;
}

static devui_err_t key_open(void)
{
    uint8_t d[32];
    size_t n = sizeof d;
    int rc = store_get(s.store, KEY_FILE, d, &n, true);
    devui_err_t out = DEVUI_E_FAIL;
    if (rc == STORE_NOT_FOUND) {
        if (!identity_new(&s.id, d)) {
            LOGE("a chave do dispositivo não foi criada");
        } else if (store_put(s.store, KEY_FILE, d, sizeof d, true) != STORE_OK) {
            LOGE("a chave do dispositivo não foi gravada em %s (disco cheio ou sem permissão?)", s.cfg.data_dir);
            identity_free(&s.id);
        } else {
            LOGI("identidade nova em %s", s.cfg.data_dir);
            out = DEVUI_OK;
        }
    } else if (rc != STORE_OK || n != sizeof d || !identity_load(&s.id, d)) {
        LOGE("a chave do dispositivo em %s existe e não pode ser lida: arquivo danificado, ou de outro usuário ou outra "
             "máquina. Nada foi apagado",
             s.cfg.data_dir);
    } else {
        if (store_exposed(s.store, KEY_FILE)) {
            LOGW("a chave do dispositivo em %s pode ser lida por outros usuários: a permissão deveria ser 600",
                 s.cfg.data_dir);
        }
        out = DEVUI_OK;
    }
    OPENSSL_cleanse(d, sizeof d);
    return out;
}

/* The mark of the product (P89): the first 8 bytes of the SHA-256 of project_key ("" with none). */
static devui_err_t product_check(void)
{
    const char *pk = s.cfg.project_key != NULL ? s.cfg.project_key : "";
    uint8_t h[32], kept[8];
    size_t n = sizeof kept;
    int rc = store_get(s.store, PRODUCT_FILE, kept, &n, false);
    if (!crypto_sha256(pk, strlen(pk), h)) {
        LOGE("a marca do produto não foi calculada");
        return DEVUI_E_FAIL;
    }
    if (rc == STORE_OK && n != sizeof kept) {
        rc = STORE_DAMAGED;
    }
    if (rc == STORE_ERR || (rc == STORE_DAMAGED && !s.cfg.keep_on_product_change)) {
        LOGE("a marca do produto em %s %s", s.cfg.data_dir,
             rc == STORE_ERR ? "não pôde ser lida" : "está danificada: confira a project_key e ligue keep_on_product_change uma vez");
        return DEVUI_E_FAIL;
    }
    if (rc == STORE_OK) {
        if (memcmp(h, kept, sizeof kept) == 0) {
            return DEVUI_OK;
        }
        if (!s.cfg.keep_on_product_change) {
            LOGE("a pasta %s é de um dispositivo de outro produto: use outra pasta (ou keep_on_product_change)",
                 s.cfg.data_dir);
            return DEVUI_ERR_OTHER_PRODUCT;
        }
        LOGW("a pasta %s passa ao produto novo, com a mesma identidade e o mesmo dono", s.cfg.data_dir);
    }
    if (store_put(s.store, PRODUCT_FILE, h, sizeof kept, false) != STORE_OK) {
        LOGE("a marca do produto não foi gravada em %s (disco cheio ou sem permissão?)", s.cfg.data_dir);
        return DEVUI_E_FAIL;
    }
    return DEVUI_OK;
}

static uint8_t root_hashes(void)
{
    STACK_OF(X509) *st = roots_of_pem(s.cfg.ca_pem);
    int i, n = st != NULL ? sk_X509_num(st) : 0;
    for (i = 0; i < n && n <= (int)DEVUI_ORDER_MAX_ROOTS; i++) {
        unsigned int l = 0;
        if (X509_digest(sk_X509_value(st, i), EVP_sha256(), s.root_hashes[i], &l) != 1) {
            n = 0;
        }
    }
    sk_X509_pop_free(st, X509_free);
    return n <= (int)DEVUI_ORDER_MAX_ROOTS ? (uint8_t)n : 0u;
}

static int64_t h_clock_floor(void *ctx)
{
    (void)ctx;
    return s.floor;
}

static bool h_last_drop(void *ctx, uint8_t *reason, uint16_t *code)
{
    (void)ctx;
    *reason = s.last_drop;
    *code = s.last_drop_code;
    return true;
}

static bool h_quota_take(void *ctx, size_t bytes)
{
    bool ok;
    (void)ctx;
    os_mutex_lock(s.mu);
    ok = devui_quota_take(&s.quota, os_mono_ms(), bytes);
    os_mutex_unlock(s.mu);
    return ok;
}

static devui_err_t conn_open(bool own_trust)
{
    devui_conn_config_t cc;
    devui_conn_events_t ev;
    uint32_t base = s.conn != NULL ? s.conn->conn_seq : 0u;
    int rc;
    if (s.conn == NULL && (s.conn = (devui_conn_t *)calloc(1, sizeof *s.conn)) == NULL) {
        return DEVUI_E_NO_MEM;
    }
    s.hal.transport.connect = t_connect;
    s.hal.transport.send = t_send;
    s.hal.transport.close = t_close;
    crypto_hal(&s.hal.crypto, &s.id);
    s.hal.clock.now_ms = h_now;
    s.hal.log.write = h_log;
    memset(&ev, 0, sizeof ev);
    ev.state = e_state;
    ev.session = e_session;
    ev.data = e_data;
    ev.params = e_params;
    ev.error = e_error;
    ev.bundle_done = e_bundle_done;
    ev.tx_ready = e_tx_ready;
    ev.pair = e_pair;
    ev.owner_changed = e_owner_changed;
#ifdef DEVUI_DIRECT
    ev.rtc = on_rtc;
#endif
    ev.trust_order = e_trust_order;
    ev.replaced = e_replaced;
    ev.prefs = e_prefs;
    ev.phone = e_phone;
    memset(&cc, 0, sizeof cc);
    cc.host = s.cfg.host;
    cc.sdk_version = devui_version();
    cc.fw_version = s.cfg.fw_version;
    os_name(s.os_name, sizeof s.os_name);
    cc.platform_version = s.os_name;
    cc.chip = CHIP;
    cc.key_scheme = DEVUI_KEY_STORE_NVS; /* a file of the system's user: the lowest level, never a claim above it */
    cc.project_key = s.cfg.project_key;
    cc.provision_token = s.cfg.provision_token;
    cc.max_rx_frame = MAX_FRAME;
    cc.max_rx_msg = MAX_MSG;
    cc.session_window = SESSION_WINDOW;
    cc.max_tx_msg = MAX_MSG;
    cc.max_sessions = SESSIONS;
    cc.options = s.cfg.options | (s.cfg.direct ? DEVUI_OPT_DIRECT : 0u);
    cc.bundle = s.cfg.bundle;
    cc.bundle_size = s.cfg.bundle_size;
    cc.manifest = s.cfg.manifest;
    cc.manifest_size = s.cfg.manifest_size;
    cc.bundle_sig = s.cfg.bundle_sig;
    (void)crypto_random(&cc.boot_id, sizeof cc.boot_id);
    cc.last_drop = h_last_drop;
    cc.quota_in_port = true;
    cc.quota_take = h_quota_take;
    cc.conn_seq_base = base;
    cc.vault = s.cfg.vault;
    if (own_trust) { /* the service: its orders and its signed changes of owner */
        uint8_t n = root_hashes();
        cc.owner_keys = TRUST_OWNER_KEYS;
        cc.n_owner_keys = (uint8_t)(sizeof TRUST_OWNER_KEYS / sizeof *TRUST_OWNER_KEYS);
        if (n > 0) {
            cc.order_keys = TRUST_ORDER_KEYS;
            cc.root_hashes = (const uint8_t(*)[32])s.root_hashes;
            cc.n_root_hashes = n;
            cc.clock_floor = h_clock_floor;
        }
    }
    rc = devui_conn_init(s.conn, &s.hal, &cc, &ev);
    if (rc != DEVUI_OK) {
        LOGE("a conexão não iniciou (%d)", rc);
        return rc == DEVUI_ERR_MANIFEST ? DEVUI_E_INVALID_CRC : DEVUI_E_FAIL;
    }
    return DEVUI_OK;
}

static devui_err_t start_locked(const devui_config_t *cfg)
{
    devui_err_t rc = cfg_take(cfg);
    devui_reset_t cut;
    bool own_trust;
    uint8_t f[8];
    size_t n = sizeof f, i;
    devui_prefs_frame_t p;
    if (rc != DEVUI_OK) {
        return rc;
    }
    own_trust = s.cfg.ca_pem == NULL;
    if (own_trust) {
        s.cfg.ca_pem = TRUST_ROOTS;
        if (!dup(&s.cfg.ca_pem)) {
            return DEVUI_E_NO_MEM;
        }
    } else {
        STACK_OF(X509) *st = roots_of_pem(s.cfg.ca_pem);
        if (st == NULL) {
            LOGE("ca_pem não tem nenhum certificado legível");
            return DEVUI_E_INVALID_ARG;
        }
        sk_X509_pop_free(st, X509_free);
    }
    { /* whole, so a chdir of the program does not move the device */
        char *whole = os_full_path(s.cfg.data_dir);
        if (whole == NULL) {
            LOGE("a pasta de dados %s não tem um caminho válido", s.cfg.data_dir);
            return DEVUI_E_FAIL;
        }
        free((void *)(uintptr_t)s.cfg.data_dir);
        s.cfg.data_dir = whole;
    }
    i = (size_t)store_open(s.cfg.data_dir, &s.store);
    if ((int)i != STORE_OK) {
        LOGE((int)i == STORE_IN_USE ? "a pasta de dados %s está em uso por outro programa"
                                    : "a pasta de dados %s não pôde ser criada ou aberta",
             s.cfg.data_dir);
        return (int)i == STORE_IN_USE ? DEVUI_ERR_DATA_IN_USE : DEVUI_E_FAIL;
    }
    memset(&s.hal, 0, sizeof s.hal);
    s.hal.storage.load = h_load;
    s.hal.storage.store = h_store;
    rc = product_check();
    if (rc != DEVUI_OK) {
        return rc;
    }
    if (!store_readable(s.store, DEVUI_STORE_RESET_KEY) || !store_readable(s.store, DEVUI_STORE_OWNER_KEY)) {
        LOGE("a pasta de dados %s não pôde ser lida agora", s.cfg.data_dir); /* not taken for "no reset", "no owner" */
        return DEVUI_E_FAIL;
    }
    cut = devui_reset_unfinished(&s.hal.storage);
    if (cut != DEVUI_RESET_NONE) {
        LOGW("reset de fábrica interrompido: termina agora");
        rc = erase_data(cut);
        if (rc != DEVUI_OK) {
            return rc;
        }
        s.unpaired_owed = true;
    }
    rc = key_open();
    if (rc != DEVUI_OK) {
        return rc;
    }
    s.floor = TRUST_FLOOR;
    if (h_load(NULL, DEVUI_STORE_FLOOR_KEY, f, &n) == DEVUI_OK && n == sizeof f) {
        uint64_t v = 0;
        for (i = 0; i < 8; i++) {
            v |= (uint64_t)f[i] << (8 * i);
        }
        s.floor = (int64_t)v > s.floor ? (int64_t)v : s.floor;
    }
    os_mutex_lock(s.mu);
    s.tx_pending = s.core_txq = s.tx_refused = 0;
    s.calls_out = 0;
    s.stop_asked = s.reset_asked = false;
    s.live_conn = 0;
    memset(s.sessions, 0, sizeof s.sessions);
    memset(s.locals, 0, sizeof s.locals);
    s.local_pending = 0;
    devui_quota_init(&s.quota);
    os_mutex_unlock(s.mu);
    memset(s.owed, 0, sizeof s.owed);
    memset(s.calls, 0, sizeof s.calls);
    s.online = s.close_pending = s.wire_open_told = false;
    s.last_drop = 0;
    s.last_drop_code = 0;
    rc = conn_open(own_trust);
    if (rc != DEVUI_OK) {
        return rc;
    }
    prefs_keep(devui_conn_get_prefs(s.conn, &p) ? &p : NULL);
    look();
    contract_attach(); /* published before: the first HELLO announces it */
    os_mutex_lock(s.mu);
    memcpy(s.device_id, s.conn->device_id_b32, sizeof s.device_id);
    s.status = DEVUI_STATUS_CONNECTING;
    s.accepting = true;
    os_mutex_unlock(s.mu);
#ifdef DEVUI_DIRECT
    if (s.cfg.direct) {
        direct_config_t k;
        memset(&k, 0, sizeof k);
        k.port = s.cfg.direct_port;
        k.address = s.cfg.direct_address;
        k.memory = s.cfg.direct_memory != 0 ? s.cfg.direct_memory : (size_t)64u << 20;
        k.reader_data = (s.cfg.options & DEVUI_OPT_READER_DATA) != 0;
        k.send = rtc_send;
        k.log = log_line;
        if (!direct_start(&k)) {
            os_mutex_lock(s.mu);
            s.status = DEVUI_STATUS_STOPPED;
            s.accepting = false;
            os_mutex_unlock(s.mu);
            LOGE("o fio do canal direto não foi criado");
            devui_conn_deinit(s.conn);
            return DEVUI_E_FAIL;
        }
    }
#endif
    s.thread = os_thread_start(thread_main, NULL);
    os_mutex_lock(s.mu);
    s.run++;
    os_mutex_unlock(s.mu);
    if (s.thread == NULL) {
        os_mutex_lock(s.mu);
        s.status = DEVUI_STATUS_STOPPED;
        s.accepting = false;
        os_mutex_unlock(s.mu);
#ifdef DEVUI_DIRECT
        direct_stop_ask();
        while (!direct_stopped()) {
            os_sleep_ms(2);
        }
#endif
        devui_conn_deinit(s.conn);
        LOGE("o fio do SDK não foi criado");
        return DEVUI_E_FAIL;
    }
    return DEVUI_OK;
}

#ifdef DEVUI_DIRECT
bool direct_in_sdk(void)
{
    bool yes;
    if (!ready()) { /* devui_on_direct may be the program's first call */
        return false;
    }
    os_mutex_lock(s.mu);
    yes = s.self != 0 && s.self == os_thread_self();
    os_mutex_unlock(s.mu);
    return yes;
}
#endif

static bool in_sdk_thread(void)
{
    bool yes;
    os_mutex_lock(s.mu);
    yes = s.self != 0 && s.self == os_thread_self();
    os_mutex_unlock(s.mu);
#ifdef DEVUI_DIRECT
    yes = yes || direct_in_thread(); /* the SDK's thread waits for the channel's at the end: neither may wait for it */
#endif
    return yes;
}

/* Under life, from another thread: the SDK's thread ends (it was asked to) and what devui_start made goes. */
static void reap(void)
{
    if (s.thread != NULL) {
        os_thread_join(s.thread);
        s.thread = NULL;
        wire_settle(1500);
        cfg_free();
    }
}

devui_err_t devui_start(const devui_config_t *cfg)
{
    devui_err_t rc;
    bool stopped;
    if (!ready()) {
        return DEVUI_E_NO_MEM;
    }
    if (in_sdk_thread()) {
        return DEVUI_E_INVALID_STATE; /* the thread that asks is the one that has to end first */
    }
    os_mutex_lock(s.life);
    os_mutex_lock(s.mu);
    stopped = s.status == DEVUI_STATUS_STOPPED || s.stop_asked || s.reset_asked;
    os_mutex_unlock(s.mu);
    if (!stopped) {
        os_mutex_unlock(s.life);
        return DEVUI_E_INVALID_STATE;
    }
    reap();
    if (cfg != NULL && cfg->struct_size >= offsetof(devui_config_t, log_ctx) + sizeof cfg->log_ctx) {
        os_mutex_lock(s.logmu);
        s.log = cfg->log;
        s.log_ctx = cfg->log_ctx;
        os_mutex_unlock(s.logmu);
    }
    rc = start_locked(cfg);
    if (rc != DEVUI_OK) {
        identity_free(&s.id);
        store_close(s.store);
        s.store = NULL;
        cfg_free();
    }
    os_mutex_unlock(s.life);
    return rc;
}

devui_err_t devui_stop(void)
{
    bool running, mine;
    if (!ready()) {
        return DEVUI_E_INVALID_STATE;
    }
    mine = in_sdk_thread();
    if (!mine) {
        os_mutex_lock(s.life); /* first: a devui_start on its way ends, and it is that one that stops */
    }
    os_mutex_lock(s.mu);
    running = s.status != DEVUI_STATUS_STOPPED;
    if (running) {
        s.stop_asked = true;
        s.accepting = false;
        os_wake(&s.wake);
    }
    os_mutex_unlock(s.mu);
    if (mine) {
        return DEVUI_OK;
    }
    reap();
    os_mutex_lock(s.logmu); /* the program's log and its ctx are its own again */
    s.log = NULL;
    s.log_ctx = NULL;
    os_mutex_unlock(s.logmu);
    os_mutex_unlock(s.life);
    return running ? DEVUI_OK : DEVUI_E_INVALID_STATE;
}

/* --- the program's calls -------------------------------------------------------------------------------------------- */

void devui_on_message(void (*cb)(const devui_msg_t *m, void *ctx), void *ctx)
{
    if (ready()) {
        (void)devui_cb_put(&s_cbs, &s_on_msg, (devui_cb_fn_t)cb, ctx);
    }
}

void devui_on_event(void (*cb)(const devui_event_t *ev, void *ctx), void *ctx)
{
    if (ready()) {
        (void)devui_cb_put(&s_cbs, &s_on_ev, (devui_cb_fn_t)cb, ctx);
    }
}

/* The state, the size, the room and the quota, in one look; the room is taken when it is DEVUI_OK. size: what goes on the
 * wire of the largest frame's message, 0 for a call (the cloud gives it no window). Under mu. */
static devui_err_t tx_take(size_t need, size_t size, size_t len)
{
    if (s.status != DEVUI_STATUS_ONLINE || !s.accepting) {
        return DEVUI_E_INVALID_STATE;
    }
    if (size > s.tx_max || need > DEVUI_CONN_TXQ) {
        return DEVUI_E_INVALID_SIZE;
    }
    if (s.tx_pending + s.core_txq + need > DEVUI_CONN_TXQ) {
        s.tx_refused = need > s.tx_refused ? need : s.tx_refused;
        return DEVUI_E_NO_MEM;
    }
    if (!devui_quota_take(&s.quota, os_mono_ms(), len)) {
        return DEVUI_ERR_OVER_QUOTA;
    }
    s.tx_pending += need;
    return DEVUI_OK;
}

static bool session_open(uint16_t session) /* under mu */
{
    size_t i;
    for (i = 0; i < SESSIONS && s.sessions[i].session != session; i++) {
    }
    return i < SESSIONS;
}

/* here: only to the local page, whatever the connection */
static devui_err_t queue_to(bool here, int kind, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags, const void *data,
                            size_t len)
{
    out_t *o;
    devui_err_t rc;
    if (len > MAX_MSG - sealed()) {
        return DEVUI_E_INVALID_SIZE;
    }
    o = (out_t *)calloc(1, sizeof *o + len);
    if (o == NULL) {
        return DEVUI_E_NO_MEM;
    }
    o->n.kind = kind == N_SEND ? N_SEND : N_REPLY;
    o->session = session;
    o->id = id;
    o->conn = conn;
    o->flags = flags;
    o->len = len;
    if (len > 0) {
        memcpy(o->data, data, len);
    }
    os_mutex_lock(s.mu);
    o->local = here || session >= DEVUI_SESSION_LOCAL_MIN ||
               (kind == N_SEND && session == DEVUI_ALL && s.status != DEVUI_STATUS_ONLINE && any_local());
    if (o->local) { /* no credit nor quota of the cloud: only the room on the way */
        uint32_t tab = 0;
        bool open = session == DEVUI_ALL || local_find(session, &tab);
        o->need = len + 64u;
        rc = kind == N_REPLY && (!open || tab != conn) ? DEVUI_ERR_STALE_REQUEST
             : !open || !s.accepting                   ? DEVUI_E_INVALID_STATE
             : s.local_pending + o->need > LOCAL_ROOM  ? DEVUI_E_NO_MEM
                                                       : DEVUI_OK;
        if (rc == DEVUI_OK) {
            s.local_pending += o->need;
            push_locked(&o->n);
        }
        os_mutex_unlock(s.mu);
        if (rc != DEVUI_OK) {
            free(o);
        }
        return rc;
    }
    o->need = len + DEVUI_CONN_TXQ_HDR + sealed();
    if (s.cfg.vault && session == DEVUI_ALL && kind == N_SEND) { /* sealed for each session: a copy for each */
        size_t i, copies = 0;
        for (i = 0; i < SESSIONS; i++) {
            copies += s.sessions[i].session != 0 ? 1u : 0u;
        }
        o->need *= copies > 1 ? copies : 1u;
    }
    if (kind == N_REPLY && (conn == 0 || conn != s.live_conn)) {
        rc = DEVUI_ERR_STALE_REQUEST;
    } else if (s.cfg.vault && kind == N_SEND && session != DEVUI_ALL && s.accepting && !session_open(session)) {
        rc = DEVUI_E_INVALID_STATE; /* its handshake did not end: nothing to seal it with */
    } else {
        rc = tx_take(o->need, len + sealed(), len);
        rc = rc == DEVUI_E_INVALID_STATE && kind == N_REPLY ? DEVUI_ERR_STALE_REQUEST : rc;
    }
    if (rc == DEVUI_OK) {
        push_locked(&o->n);
    }
    os_mutex_unlock(s.mu);
    if (rc != DEVUI_OK) {
        free(o);
    }
    return rc;
}

static devui_err_t queue_out(int kind, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags, const void *data,
                             size_t len)
{
    return queue_to(false, kind, conn, session, id, flags, data, len);
}

bool contract_send(bool cloud, const uint8_t *data, size_t len)
{
    bool here, fits;
    os_mutex_lock(s.mu);
    fits = devui_conn_thing_fits(s.tx_pending + s.core_txq, len + DEVUI_CONN_TXQ_HDR + sealed());
    os_mutex_unlock(s.mu);
    if (cloud && fits && queue_out(N_SEND, 0, DEVUI_ALL, 0, 0, data, len) == DEVUI_OK) {
        return true; /* the local tabs too */
    }
    os_mutex_lock(s.mu);
    here = any_local();
    os_mutex_unlock(s.mu);
    return here && queue_to(true, N_SEND, 0, DEVUI_ALL, 0, 0, data, len) == DEVUI_OK;
}

devui_err_t devui_send(uint16_t session, const void *data, size_t len, uint32_t flags)
{
    if (!ready() || session == DEVUI_SESSION_INVALID || (data == NULL && len > 0)) {
        return DEVUI_E_INVALID_ARG;
    }
    return queue_out(N_SEND, 0, session, 0, (uint8_t)(flags & (DEVUI_F_TEXT | DEVUI_F_STATE)), data, len);
}

/* devui_reply and devui_reply_read_only: mark is 0 or DEVUI_F_READ_ONLY (P91), which a local tab never gets */
static devui_err_t reply_out(const devui_msg_t *req, const void *data, size_t len, uint8_t mark)
{
    if (!ready() || req == NULL || (req->flags & DEVUI_F_REQUEST) == 0 || (data == NULL && len > 0)) {
        return DEVUI_E_INVALID_ARG;
    }
    return queue_out(N_REPLY, req->conn, req->session, req->id, (uint8_t)((req->flags & DEVUI_F_TEXT) | mark), data,
                     len);
}

devui_err_t devui_reply(const devui_msg_t *req, const void *data, size_t len)
{
    return reply_out(req, data, len, 0);
}

devui_err_t devui_reply_read_only(const devui_msg_t *req, const void *data, size_t len)
{
    return reply_out(req, data, len, DEVUI_F_READ_ONLY);
}

devui_err_t devui_session_info(uint16_t session, devui_session_info_t *out)
{
    if (!ready() || out == NULL || session == 0) {
        return DEVUI_E_INVALID_ARG;
    }
    memset(out, 0, sizeof *out);
    if (session >= DEVUI_SESSION_LOCAL_MIN) {
        os_mutex_lock(s.mu);
        out->open = local_find(session, NULL);
        os_mutex_unlock(s.mu);
        out->role = out->open ? DEVUI_LOCAL_ROLE : 0;
        out->kind = out->open ? DEVUI_SESSION_LOCAL : 0;
        return out->open ? DEVUI_OK : DEVUI_E_NOT_FOUND;
    }
    return session_find(session, out) ? DEVUI_OK : DEVUI_E_NOT_FOUND;
}

devui_err_t devui_session_close(uint16_t session, uint16_t reason)
{
    out_t *o;
    size_t i;
    devui_err_t rc = DEVUI_E_NOT_FOUND;
    if (!ready() || session == 0 || session == DEVUI_SESSION_INVALID || (reason != 0 && (reason < 1000u || reason > 4999u))) {
        return DEVUI_E_INVALID_ARG;
    }
    o = (out_t *)calloc(1, sizeof *o);
    if (o == NULL) {
        return DEVUI_E_NO_MEM;
    }
    o->n.kind = N_SESSION_CLOSE;
    o->session = session;
    o->reason = reason;
    os_mutex_lock(s.mu);
    o->conn = s.live_conn;
    o->local = session >= DEVUI_SESSION_LOCAL_MIN;
    if (o->local) {
        for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
            if (s.locals[i].session == session) {
                s.locals[i].session = 0;
                push_locked(&o->n);
                rc = DEVUI_OK;
                break;
            }
        }
    } else if (s.status != DEVUI_STATUS_ONLINE || !s.accepting) {
        rc = DEVUI_E_INVALID_STATE;
    } else {
        for (i = 0; i < SESSIONS; i++) {
            if (s.sessions[i].session == session) { /* forgotten at once: no event comes for it */
                memset(&s.sessions[i], 0, sizeof s.sessions[i]);
                push_locked(&o->n);
                rc = DEVUI_OK;
                break;
            }
        }
    }
    os_mutex_unlock(s.mu);
    if (rc != DEVUI_OK) {
        free(o);
    }
    return rc;
}

devui_status_t devui_status(void)
{
    devui_status_t st = DEVUI_STATUS_STOPPED;
    if (ready()) {
        os_mutex_lock(s.mu);
        st = s.status;
        os_mutex_unlock(s.mu);
    }
    return st;
}

const char *devui_device_id(void)
{
    return s.device_id; /* written by devui_start only */
}

devui_err_t devui_get_prefs(devui_prefs_t *out)
{
    devui_err_t rc = DEVUI_E_NOT_FOUND;
    if (!ready() || out == NULL) {
        return DEVUI_E_INVALID_ARG;
    }
    os_mutex_lock(s.mu);
    if (s.has_prefs) {
        *out = s.prefs;
        rc = DEVUI_OK;
    }
    os_mutex_unlock(s.mu);
    return rc;
}

devui_err_t devui_pair_begin(void)
{
    return run_there(j_pair_begin, NULL, CALL_WAIT_MS);
}

devui_err_t devui_pair_confirm(void)
{
    return run_there(j_pair_confirm, NULL, CALL_WAIT_MS);
}

devui_err_t devui_factory_reset(void)
{
    devui_err_t rc;
    uint32_t run;
    bool channel = false;
    if (!ready()) {
        return DEVUI_E_INVALID_STATE;
    }
#ifdef DEVUI_DIRECT
    channel = direct_in_thread();
#endif
    os_mutex_lock(s.mu);
    run = s.run;
    if ((s.self != 0 && s.self == os_thread_self()) || channel) { /* in a callback: it runs once the callback returned */
        os_mutex_unlock(s.mu);
        rc = run_there(j_reset_ask, NULL, ASK_WAIT_MS);
        if (rc == DEVUI_E_TIMEOUT || rc == DEVUI_E_NO_MEM) { /* a channel's callback, that a callback of that thread waits for */
            rc = reset_take() || stopping() ? DEVUI_OK : DEVUI_E_INVALID_STATE;
        }
        return rc;
    }
    os_mutex_unlock(s.mu);
    rc = run_there(j_reset, NULL, RESET_WAIT_MS);
    if (rc != DEVUI_E_INVALID_STATE && rc != DEVUI_E_TIMEOUT && rc != DEVUI_E_NO_MEM) {
        os_mutex_lock(s.life); /* the thread ends by itself: with it gone, the data folder is free */
        if (s.run == run) {    /* a devui_start since then saw to it, and the thread now is another */
            reap();
        }
        os_mutex_unlock(s.life);
    }
    return rc;
}

devui_err_t devui_trust_order_local(const uint8_t *order, size_t len)
{
    bytes_t b;
    b.p = order;
    b.len = len;
    return order == NULL || len == 0 || len > DEVUI_ORDER_MAX ? DEVUI_E_INVALID_ARG : run_there(j_trust_order, &b, 0);
}

devui_err_t devui_audit(const char *text)
{
    bytes_t b;
    if (text == NULL) {
        return DEVUI_E_INVALID_ARG;
    }
    b.p = (const uint8_t *)text;
    for (b.len = 0; b.len <= DEVUI_AUDIT_MAX && text[b.len] != '\0'; b.len++) {
    }
    return devui_audit_text_ok(b.p, b.len) ? run_there(j_audit, &b, 0) : DEVUI_E_INVALID_ARG;
}

devui_err_t devui_notify(const char *text, uint8_t kind, uint8_t level, const char *route)
{
    notify_t n;
    memset(&n, 0, sizeof n);
    n.text = text;
    n.route = route;
    n.kind = kind;
    n.level = level;
    while (text != NULL && n.text_len <= DEVUI_NOTIFY_MAX && text[n.text_len] != '\0') {
        n.text_len++;
    }
    while (route != NULL && n.route_len <= DEVUI_ROUTE_MAX && route[n.route_len] != '\0') {
        n.route_len++;
    }
    return run_there(j_notify, &n, 0);
}

devui_err_t devui_call(const char *alias, const void *data, size_t len, uint32_t timeout_ms,
                       void (*cb)(const devui_call_result_t *r, void *ctx), void *ctx)
{
    size_t n = 0;
    call_t *q;
    devui_err_t rc;
    while (alias != NULL && n <= DEVUI_CALL_ALIAS_MAX && alias[n] != '\0') {
        n++;
    }
    if (!ready() || !devui_call_alias_ok((const uint8_t *)alias, n) || (data == NULL && len > 0)) {
        return DEVUI_E_INVALID_ARG;
    }
    if (len > DEVUI_CALL_MAX_LEN) {
        return DEVUI_E_INVALID_SIZE;
    }
    q = (call_t *)calloc(1, sizeof *q + len);
    if (q == NULL) {
        return DEVUI_E_NO_MEM;
    }
    q->n.kind = N_CALL;
    q->cb = cb;
    q->ctx = ctx;
    q->timeout_ms = timeout_ms;
    q->alias_len = n;
    q->len = len;
    memcpy(q->alias, alias, n);
    if (len > 0) {
        memcpy(q->data, data, len);
    }
    os_mutex_lock(s.mu);
    rc = s.status == DEVUI_STATUS_ONLINE && s.calls_out >= DEVUI_CALL_MAX ? DEVUI_E_NO_MEM : tx_take(call_need(n, len), 0, len);
    if (rc == DEVUI_OK) {
        s.calls_out++;
        push_locked(&q->n);
    }
    os_mutex_unlock(s.mu);
    if (rc != DEVUI_OK) {
        free(q);
    }
    return rc;
}

static devui_err_t db_call(uint8_t scope, const char *op, const char *table, const char *id, const char *key,
                           const char *value, const char *more, void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    db_arg_t d;
    int n;
    memset(&d, 0, sizeof d);
    d.q.scope = scope;
    d.q.op = op;
    d.q.table = table;
    d.q.id = id;
    d.q.key = key;
    d.q.value = value;
    d.q.more = more;
    d.cb = cb;
    d.ctx = ctx;
    n = devui_db_compose(NULL, 0, &d.q);
    if (n < 0) {
        return n == DEVUI_ERR_INVALID ? DEVUI_E_INVALID_ARG : DEVUI_E_INVALID_SIZE;
    }
    return run_there(j_db, &d, 0);
}

devui_err_t devui_db_request(uint8_t scope, const char *op, const char *table, const char *query,
                             void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return db_call(scope, op, table, NULL, NULL, NULL, query, cb, ctx);
}

devui_err_t devui_db_insert(uint8_t scope, const char *table, const char *record,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return record == NULL ? DEVUI_E_INVALID_ARG : db_call(scope, "insert", table, NULL, "record", record, NULL, cb, ctx);
}

devui_err_t devui_db_update(uint8_t scope, const char *table, const char *id, const char *set,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return id == NULL || set == NULL ? DEVUI_E_INVALID_ARG : db_call(scope, "update", table, id, "set", set, NULL, cb, ctx);
}

devui_err_t devui_db_delete(uint8_t scope, const char *table, const char *id,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return id == NULL ? DEVUI_E_INVALID_ARG : db_call(scope, "delete", table, id, NULL, NULL, NULL, cb, ctx);
}

devui_err_t devui_db_find(uint8_t scope, const char *table, const char *query,
                          void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return db_call(scope, "find", table, NULL, NULL, NULL, query, cb, ctx);
}

devui_err_t devui_db_aggregate(uint8_t scope, const char *table, const char *query,
                               void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return db_call(scope, "aggregate", table, NULL, NULL, NULL, query, cb, ctx);
}

devui_err_t devui_alarms_set(uint16_t n, const char *tag, bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx),
                             void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx)
{
    alarms_arg_t d;
    memset(&d, 0, sizeof d);
    d.n = n;
    d.tag = tag;
    d.alarm = alarm;
    d.cb = cb;
    d.ctx = ctx;
    return n > 0u && alarm == NULL ? DEVUI_E_INVALID_ARG : run_there(j_alarms, &d, 0);
}

devui_err_t devui_alarms_get(void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx)
{
    alarms_arg_t d;
    memset(&d, 0, sizeof d);
    d.get = true;
    d.cb = cb;
    d.ctx = ctx;
    return run_there(j_alarms, &d, 0);
}

int64_t devui_time_ms(void)
{
    uint64_t t = 0;
    if (ready()) {
        os_mutex_lock(s.mu);
        t = s.utc != 0 ? s.utc + (os_mono_ms() - s.utc_at) : 0u;
        os_mutex_unlock(s.mu);
    }
    return (int64_t)t;
}

devui_err_t devui_history_give(uint32_t id, const void *records, size_t len, size_t *used)
{
    give_t g;
    devui_err_t rc;
    memset(&g, 0, sizeof g);
    if (used != NULL) {
        *used = 0;
    }
    if (records == NULL && len > 0) {
        return DEVUI_E_INVALID_ARG;
    }
    g.id = id;
    g.records = (const uint8_t *)records;
    g.len = len > DEVUI_CONN_TXQ ? DEVUI_CONN_TXQ : (uint32_t)len; /* far more than a block takes */
    rc = run_there(j_give, &g, 0);
    if (used != NULL) {
        *used = g.used;
    }
    return rc;
}

devui_err_t devui_history_flush(uint32_t timeout_ms)
{
    uint64_t end = os_mono_ms() + timeout_ms;
    for (;;) {
        devui_err_t rc = run_there(j_flush, NULL, 0);
        if (rc != DEVUI_E_TIMEOUT || in_sdk_thread() || os_mono_ms() >= end) {
            return rc;
        }
        os_sleep_ms(20);
    }
}

devui_err_t devui_history_status(devui_history_status_t *out)
{
    return out == NULL ? DEVUI_E_INVALID_ARG : run_there(j_history, out, 0);
}

devui_err_t devui_db_queue(uint8_t where, uint16_t max_records, size_t max_bytes)
{
    dbq_arg_t d;
    if (where > DEVUI_DB_QUEUE_FLASH ||
        (where != DEVUI_DB_QUEUE_OFF && (max_records == 0 || max_bytes < 64u || max_bytes > (64u << 20))) ||
        (where == DEVUI_DB_QUEUE_FLASH && max_bytes > DEVUI_DB_QUEUE_FLASH_MAX)) {
        return DEVUI_E_INVALID_ARG;
    }
    d.where = where;
    d.max_records = max_records;
    d.max_bytes = max_bytes;
    return run_there(j_db_queue, &d, 0);
}

devui_err_t devui_fetch(const devui_fetch_request_t *req, void (*cb)(const devui_fetch_event_t *e, void *ctx), void *ctx)
{
    fetch_arg_t d;
    if (req == NULL || req->url == NULL || req->n_headers > DEVUI_FETCH_HEADERS_N ||
        (req->n_headers > 0 && req->headers == NULL)) {
        return DEVUI_E_INVALID_ARG;
    }
    d.q = req;
    d.cb = cb;
    d.ctx = ctx;
    return run_there(j_fetch, &d, 0);
}

devui_err_t devui_fetch_get(const char *url, const uint8_t *tag, uint32_t max,
                            void (*cb)(const devui_fetch_event_t *e, void *ctx), void *ctx)
{
    devui_fetch_request_t q;
    memset(&q, 0, sizeof q);
    q.url = url;
    q.method = DEVUI_FETCH_GET;
    q.tag = tag;
    q.max = max;
    return devui_fetch(&q, cb, ctx);
}

devui_err_t devui_vault_psk_text(char *out, size_t size)
{
    return out == NULL || size < DEVUI_VAULT_PSK_TEXT_SIZE ? DEVUI_E_INVALID_ARG : run_there(j_vault_text, out, 0);
}

devui_err_t devui_vault_reset(bool new_psk)
{
    return run_there(j_vault_reset, new_psk ? &s : NULL, CALL_WAIT_MS);
}

devui_err_t devui_vault_enroll(bool open)
{
    return run_there(j_vault_enroll, open ? &s : NULL, CALL_WAIT_MS);
}

devui_err_t devui_local(void)
{
    return run_there(j_local, NULL, CALL_WAIT_MS);
}

devui_err_t devui_local_secret(char *out, size_t size)
{
    text_t t;
    t.out = out;
    t.size = size;
    return out == NULL || size < DEVUI_LOCAL_SECRET_SIZE ? DEVUI_E_INVALID_ARG : run_there(j_local_secret, &t, 0);
}

devui_err_t devui_local_secret_renew(void)
{
    return run_there(j_local_renew, NULL, CALL_WAIT_MS);
}

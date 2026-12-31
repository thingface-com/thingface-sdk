/* The ESP-IDF port (T4.1, T4.3, T4.4): the HAL of the core over esp_websocket_client, NVS, mbedTLS and esp_timer, and
 * the public API of devui.h. One task of the SDK owns the core, and lives as long as the program: the WebSocket task
 * and the IP events post to the network queue, the app to its own queue, so the core never runs in two tasks at once
 * and a burst of the app never pushes a network event out. */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "bootloader_random.h"
#include "esp_flash_encrypt.h"
#include "esp_secure_boot.h"
#include "devui.h"
#include "devui/devui_cb.h"
#include "devui/devui_conn.h"
#include "devui/devui_alarms.h"
#include "devui/devui_conn_contract.h"
#include "devui/devui_conn_thing.h"
#include "devui/devui_local.h"
#include "devui/devui_local_lib.h"
#include "devui/devui_owner.h"
#include "devui/devui_version.h"
#include "devui_waits.h"
#include "devui_esp_fw.h"
#include "devui_esp_net.h"
#include "devui_esp_local.h"
#include "devui_why.h"
#include "esp_chip_info.h"
#include "esp_app_desc.h" /* the project's version, the fw_version of a release build, or of a schema, that names none (1.1.0) */
#include "esp_cpu.h"
#include "esp_rom_sys.h"
#include "esp_event.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "esp_transport.h"
#include "esp_transport_ssl.h"
#include "esp_transport_ws.h"
#include "esp_heap_caps.h"
#include "esp_websocket_client.h"
#include "esp_wifi.h"
#include "soc/soc_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#if CONFIG_DEVUI_TEST_HOOKS
#include "lwip/priv/tcp_priv.h"
#include "lwip/priv/tcpip_priv.h"
#include "lwip/tcp.h"
#include "lwip/netif.h"
#include "esp_netif_net_stack.h"
#endif
#if CONFIG_DEVUI_TEST_TLS_RECORDS
#include "mbedtls/debug.h"
#endif
#include "mbedtls/ecdsa.h"
#if CONFIG_DEVUI_VAULT
#include "mbedtls/gcm.h"
#endif
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "nvs.h"
#include "nvs_flash.h"
#if CONFIG_DEVUI_FACTORY_ID
#include "esp_efuse.h"
#include "esp_partition.h"
#if CONFIG_DEVUI_FACTORY_ID_HMAC
#include "esp_hmac.h"
#endif
#if CONFIG_DEVUI_FACTORY_ID_ECDSA && !CONFIG_EFUSE_VIRTUAL
#include "ecdsa/ecdsa_alt.h"
#include "hal/efuse_hal.h"
#endif
#if CONFIG_EFUSE_VIRTUAL
#include "mbedtls/md.h"
#endif
#endif

static const char *TAG = "devui";

/* The firmware update's hooks (P87): set by the optional component devui_ota before devui_start (devui_esp_fw.h) */
static const devui_conn_fw_t *s_fw;

void devui_esp_fw_hooks(const devui_conn_fw_t *fw)
{
    s_fw = fw;
}

#if CONFIG_DEVUI_VAULT
/* the vault's X25519: the Everest/HACL* of the IDF's mbedTLS (devui_esp_x25519.c) */
int devui_esp_x25519(void *ctx, const uint8_t scalar[32], const uint8_t *point, uint8_t out[32]);
/* What a vault message adds (devui_vault.h), counted in the send queue's room as the core counts it */
#define VAULT_EXTRA(on) ((on) ? (size_t)DEVUI_VAULT_OVERHEAD : 0u)
#else
#define VAULT_EXTRA(on) 0u
#endif

#ifndef DEVUI_BUILD_EPOCH
#error "DEVUI_BUILD_EPOCH (the build date, the clock floor's start) comes from the component's CMakeLists.txt"
#endif

/* The test hooks never in a release build (F1 T2.10): the Kconfig does not offer them there; this holds for an
 * sdkconfig.h made some other way */
#if CONFIG_DEVUI_TEST_HOOKS && CONFIG_DEVUI_TRUST_RELEASE
#error "CONFIG_DEVUI_TEST_HOOKS in a release build (CONFIG_DEVUI_TRUST_RELEASE): the test hooks are for testing only"
#endif
/* The virtual eFuse (DP7 of the F3: the test setup proves the factory identity with it) never in a release build: there the
 * factory key would be read from a copy in RAM or in the flash, by software, and protect nothing */
#if CONFIG_EFUSE_VIRTUAL && CONFIG_DEVUI_TRUST_RELEASE
#error "CONFIG_EFUSE_VIRTUAL in a release build (CONFIG_DEVUI_TRUST_RELEASE): the virtual eFuse is for testing only"
#endif

/* The test hooks (CONFIG_DEVUI_TEST_HOOKS): read from the NVS at devui_start, so one firmware serves every control of
 * the tests (F1 T2.2, T2.4, T7.4, T7.9). Without the option, TEST() is a constant 0 and none of it is compiled. */
#if CONFIG_DEVUI_TEST_HOOKS
static struct {
    bool no_quota;     /* control of F1 T2.2: only the gateway's 4429 holds the device back */
    bool fixed_ping;   /* control of F1 T2.4: the server's ping interval is ignored */
    bool ignore_net;   /* control of T7.9: only the keepalive tells a dead connection */
    bool measure;      /* the measurements of T7.4, as CONFIG_DEVUI_MEASURE_LOG */
    bool proto10;      /* control of F1 T1.4: announce 1.0 and ignore PAIR as an unknown type, logging it */
    bool floor_any;    /* control of F1 T2.12: the floor rises with any verified leaf, as in the F0 (no 397-day rule) */
    uint32_t sign_delay_ms; /* control of T7.4: a known delay that the measurement must show */
    uint32_t send_wait_ms;  /* diagnosis of the C6 drops (f1/c6-quedas): the send's wait, in place of the default */
    bool send_in_lock;      /* control of the decision of 14/10: the wait inside the client's lock, as before it */
    bool tx_diag;           /* the same diagnosis: each send timed, the socket's TCP state sampled (diag_task) */
    uint32_t loss_pm;       /* the same diagnosis, a positive control: TCP segments to and from the gateway dropped
                             * at the Wi-Fi netif, each with this probability in 1/1000, both ways */
    bool wdt_no_pause;      /* control of F1 T3.2: the task stays in the Task WDT during its waits for the network */
    bool stall_task;        /* control of F1 T3.2 (a product's stall control): once online, the SDK's task stops */
    bool stack_late;        /* control of F1 T3.3: the task's stack from the heap, after the DRAM ran out */
    /* item 13 (c, d) of the decisions of 15/10, answered on 16/10: the app's callbacks under a concurrent swap */
    bool cb_nolock;   /* control: the callbacks' group with no threads (devui_sync_t NULL, item 12a): no lock */
    uint32_t cb_pump; /* the SDK's task calls the message callback this many times a turn (~50 turns/s), with a
                       * message of session 0 (never a page's), through the same path as a page's message */
    bool cb_cost;     /* measures the two critical sections of each message (devui_cb_begin, devui_cb_end) */
    uint32_t order_wait_s;  /* F2 T10.3: the 7 days of a waiting trust order, in seconds of operation (0: 7 days) */
    uint32_t order_cont_s;  /* F2 T10.3: the 90 days of the continuity key, in seconds (0: 90 days) */
} test;
#define TEST(field) (test.field)
#else
#define TEST(field) 0
#endif

/* The measurements of T7.4 (signature, opening by step): with CONFIG_DEVUI_MEASURE_LOG, or the hook measure=1. */
#if CONFIG_DEVUI_MEASURE_LOG
#define MEASURE(...) ESP_LOGI(TAG, __VA_ARGS__)
#define MEASURING 1
#elif CONFIG_DEVUI_TEST_HOOKS
#define MEASURE(...)                    \
    do {                                \
        if (test.measure) {             \
            ESP_LOGI(TAG, __VA_ARGS__); \
        }                               \
    } while (0)
#define MEASURING 1
#else
#define MEASURE(...) ((void)0)
#define MEASURING 0
#endif

/* The trust of T4.2 goes through esp-tls's certificate-bundle hook, the one place that sees the mbedTLS config. */
#ifndef CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#error "devui needs CONFIG_MBEDTLS_CERTIFICATE_BUNDLE (on by default): its hook is where the SDK sets its roots"
#endif

#define DEVUI_ESP_STACK CONFIG_DEVUI_TASK_STACK       /* the SDK's task, static (scope §6.3) */
#define DEVUI_ESP_WS_STACK CONFIG_DEVUI_WS_TASK_STACK /* the WebSocket task runs the TLS handshake */
#if CONFIG_DEVUI_TEST_TLS_RECORDS
/* T7.6: frames of 8 KiB, so the gateway has something to cut in records of 4 KB */
#define DEVUI_ESP_WS_BUFFER 8192
#define DEVUI_ESP_MAX_FRAME 8192u
#define DEVUI_ESP_MAX_MSG 8192u
#define DEVUI_ESP_SESSION_WINDOW 16384u
#else
#define DEVUI_ESP_WS_BUFFER 1024  /* esp_websocket_client buffer_size (scope §6.4) */
#define DEVUI_ESP_MAX_FRAME 1024u /* MAX_RX_FRAME announced (spec §7.4) */
#define DEVUI_ESP_MAX_MSG 4096u
#define DEVUI_ESP_SESSION_WINDOW 4096u
#endif
#define DEVUI_ESP_SESSIONS 4u /* announced in the HELLO */
/* the events of the WebSocket task and of the network: every DATA frame the cloud may have in flight (each costs at
 * least DEVUI_MIN_FRAME_COST of a session's window, P29), and room for the rest; a frame that still does not fit
 * ends the connection, never a silent loss */
#define DEVUI_ESP_NET_QUEUE (DEVUI_ESP_SESSIONS * (DEVUI_ESP_SESSION_WINDOW / DEVUI_MIN_FRAME_COST) + 16u)
#define DEVUI_ESP_APP_QUEUE 16u /* devui_send, devui_reply, start and stop */
#define DEVUI_ESP_NET_TURN_MS 50 /* the network's events in a row, before the turn's own work (devui_conn_tick) */
#define DEVUI_ESP_MAX_SESSIONS 16u
/* every session the core opens has its slot in s.sessions: a session missing there is one devui_session_close forgot */
_Static_assert(DEVUI_ESP_SESSIONS <= DEVUI_ESP_MAX_SESSIONS, "s.sessions holds every session announced");
/* the core tracks as many as the port announces (devui_config.h sets 4 for this port; a build may ask for more) */
_Static_assert(DEVUI_ESP_SESSIONS <= DEVUI_RX_MAX_SESSIONS, "the core tracks every session announced");
/* The WebSocket task is out of the Task WDT (scope §6.3, §17): the SDK watches it by the time since its last event,
 * pongs included. Past the server's ping interval plus its pong timeout, the connection is taken as dead or stuck. */
#define DEVUI_ESP_WS_SILENCE_MS 105000 /* until the HELLO_ACK: the spec's default ping of 30 s plus 75 s for the pong */
/* The send's wait and the app's calls' (devui_waits.h, checked on the PC by tests/test_waits.c). */

typedef enum {
    EV_OPEN,
    EV_MSG,
    EV_CLOSED,
    EV_OVERSIZE,
    EV_TEXT,
    EV_IP,
    EV_LINK_DOWN,
    EV_SEND,
    EV_REPLY,
    EV_START,
    EV_STOP,
    EV_PAIR_BEGIN, /* the calls of the app that run in the SDK's task and answer in call_rc */
    EV_PAIR_CONFIRM,
    EV_RESET,
    EV_PRODUCT_RESET, /* P89: the firmware of another product, the connection open: the factory reset, then a restart */
    EV_PAIR_ASK,    /* online with a schema: the pairing code nobody has to ask for */
    EV_TRUST_LOCAL, /* devui_trust_order_local: the object in call_obj/call_len */
    EV_AUDIT,       /* devui_audit: the text in call_obj/call_len (F3 T2.1) */
    EV_JOB,         /* call_obj a job_call_t: a call only its own function names, so the linker drops both of an app that
                     * never makes it (devui_notify) */
    EV_SESSION_CLOSE, /* devui_session_close: code the session, gen the reason, conn its connection (F3 B18, B9) */
    EV_CALL,         /* devui_call: buf a call_req_t (F3 B18 stage 4) */
    EV_DB,           /* devui_db_*: call_obj a db_call_t (P82, T17.3) */
    EV_DB_QUEUE,     /* devui_db_queue: call_obj a db_queue_call_t */
    EV_FETCH,        /* devui_fetch: call_obj a fetch_call_t (spec §13o) */
    EV_HISTORY_GIVE, /* devui_history_give: call_obj a give_call_t (P95) */
    /* the local mode (F3 T9.1, T9.2; spec §13g, P77): the two calls that run in the SDK's task, and the app's sends,
     * replies and closes to a local session (0x8000-0xFFFE), in q_app with the others, in order */
    EV_LOCAL_START,
    EV_LOCAL_RENEW,
    EV_LOCAL_SEND,
    EV_LOCAL_REPLY,
    EV_LOCAL_CLOSE,
    EV_WAKE,         /* devui_thing_loop left something for the core's next turn: nothing but the turn itself */
    EV_VAULT_TEXT,   /* devui_vault_psk_text: the text into call_obj (F3 T8.2) */
    EV_VAULT_RESET,  /* devui_vault_reset: call_len 1 with a new PSK */
    EV_VAULT_ENROLL, /* devui_vault_enroll: call_len 1 open */
    EV_TEST_PREFS    /* devui_test_prefs (CONFIG_DEVUI_TEST_HOOKS): the payload in call_obj/call_len */
} ev_kind_t;

/* A devui_call on its way to the SDK's task (EV_CALL's buf): the alias, the callback, then the data. */
typedef struct {
    void (*cb)(const devui_call_result_t *r, void *ctx);
    void *ctx;
    uint32_t timeout_ms;
    uint8_t alias_len;
    char alias[DEVUI_CALL_ALIAS_MAX];
    uint8_t data[];
} call_req_t;

/* What a devui_call takes of the core's send queue: the item's header, the CALL's TLVs (alias, timeout, the data's
 * header; devui_conn_call) and the data. */
static size_t call_need(size_t alias_len, size_t len)
{
    return DEVUI_CONN_TXQ_HDR + 3u + alias_len + 7u + 3u + len;
}

typedef struct {
    uint8_t kind;
    uint8_t flags;
    uint16_t code; /* close code, or the session of a send */
    uint32_t gen;  /* the WebSocket client it came from, or the id of a reply */
    uint8_t *buf;  /* owned by the queue item */
    size_t len;
} ev_t;

/* An item of the app's queue (q_app): the event and, for EV_REPLY, the connection its request came on (conn_seq).
 * Apart from ev_t so the network's queue, with hundreds of items, does not grow by it. */
typedef struct {
    ev_t e;
    uint32_t conn;
} app_ev_t;

/* One WebSocket client, the context of its handler: the frame it is assembling is its own, so a client being torn
 * down never writes into the buffer of the next one. */
typedef struct client {
    esp_websocket_client_handle_t h;
    esp_transport_handle_t ssl; /* the transports are the SDK's (ext_transport): it reaches the socket for TCP_NODELAY */
    esp_transport_handle_t ws;
    /* the roots, parsed for this connection: with CONFIG_MBEDTLS_DYNAMIC_FREE_CA_CERT (scope §6.4), the IDF frees the
     * CA chain of the config after each handshake, so a chain kept across connections is empty on the second one
     * (seen on a test board on 13/10: every reconnection refused, flags 0x08) */
    mbedtls_x509_crt roots;
    uint32_t gen;
    uint8_t *rx;
    size_t rx_len;
    uint8_t *frag;   /* a message in WebSocket fragments (FIN = 0, then continuations), joined until FIN (F1 T2.5) */
    size_t frag_len;
    uint16_t close_code;        /* sent by the closer task; 0 = just destroy */
    TaskHandle_t notify;        /* told by the closer task once the close returned (the factory reset waits for it) */
    volatile TaskHandle_t task; /* its WebSocket task, set by that task at WEBSOCKET_EVENT_BEGIN */
    struct client *next;        /* in s.silent */
} client_t;

typedef struct {
    uint16_t session; /* 0 = free */
    uint8_t role;
    uint8_t kind; /* DEVUI_SESSION_BROWSER, DEVUI_SESSION_API or DEVUI_SESSION_DEVICE (F3 B18) */
} sess_slot_t;

/* A call in the core (devui_conn_call): the app's callback, until the core's comes (F3 B18 stage 4). */
typedef struct {
    bool used;
    void (*cb)(const devui_call_result_t *r, void *ctx);
    void *ctx;
} call_rec_t;

/* A request to the database in the core (devui_conn_db; P82, T17.3): the app's callback, until the core's comes. In a
 * list: a queued insert keeps its own until its answer, maybe after many connections, or until devui_stop frees it. */
typedef struct db_rec {
    struct db_rec *prev;
    struct db_rec *next;
    void (*cb)(const devui_db_result_t *r, void *ctx);
    void *ctx;
} db_rec_t;

/* devui_db_* on its way to the SDK's task (EV_DB's call_obj, the caller's: it waits for the answer) */
typedef struct {
    devui_db_req_t q;
    void (*cb)(const devui_db_result_t *r, void *ctx);
    void *ctx;
} db_call_t;

/* A request through the cloud in the core (devui_conn_fetch; spec §13o): the app's callback, until its END. In a
 * list, for devui_stop. */
typedef struct fetch_rec {
    struct fetch_rec *prev;
    struct fetch_rec *next;
    void (*cb)(const devui_fetch_event_t *e, void *ctx);
    void *ctx;
} fetch_rec_t;

/* devui_fetch on its way to the SDK's task (EV_FETCH's call_obj, the caller's: it waits for the answer) */
typedef struct {
    const devui_fetch_request_t *q;
    void (*cb)(const devui_fetch_event_t *e, void *ctx);
    void *ctx;
} fetch_call_t;

/* devui_history_give on its way to the SDK's task (EV_HISTORY_GIVE's call_obj, the caller's: it waits for the answer) */
typedef struct {
    uint32_t id;
    const uint8_t *records;
    uint32_t len;
    uint32_t *used;
} give_call_t;

/* A call run in the SDK's task by the function it brings (EV_JOB's call_obj, the caller's: it waits for the answer) */
typedef struct job_call_s {
    devui_err_t (*run)(const struct job_call_s *job);
} job_call_t;

/* devui_db_queue on its way to the SDK's task (EV_DB_QUEUE's call_obj) */
typedef struct {
    uint8_t where;
    uint16_t max_records;
    size_t max_bytes;
} db_queue_call_t;

static struct {
    devui_config_t cfg;
    devui_conn_t *conn;
    devui_hal_t hal;
    devui_conn_config_t cc;
    devui_conn_events_t ev;
    QueueHandle_t q_net;
    QueueHandle_t q_app;
    TaskHandle_t task;
    StaticTask_t task_tcb;
    StackType_t task_stack[DEVUI_ESP_STACK / sizeof(StackType_t)];
    volatile bool running;
    nvs_handle_t nvs;
    bool nvs_open;
    /* the key's NVS is the default partition (no `devui` in the table): the KEY_STORE's scheme (F3 T5.5) */
    bool nvs_default;
    /* the key */
    mbedtls_ecp_group grp;
    bool grp_ready;
    uint8_t d[32];
    uint8_t pub[65];
#if CONFIG_DEVUI_FACTORY_ID
    nvs_handle_t nvs_id; /* the encrypted partition devui_id, with the factory key (HMAC, FLASH_ENC) */
    bool nvs_id_open;
    bool hw_key; /* ECDSA: the key is the eFuse's, the peripheral signs (s.d unused) */
#endif
    /* the WebSocket client of the current attempt; gen tells its events from a previous one's */
    client_t *cur;
    uint32_t gen;
    uint32_t reported_gen;       /* the core already heard of the end of this attempt */
    uint32_t opened_gen;         /* this attempt reached the server */
    volatile uint32_t lost_gen;  /* an event of this attempt did not fit in the queue */
    bool close_pending;          /* t_close ran: the core hears of it after the tick */
    bool net_wait;               /* the current wait comes from the network, not from the server */
    uint32_t net_base;           /* the core's count of failures when it began (devui_conn_network_back) */
    volatile uint32_t hold_until; /* devui_esp_net_hold: no new attempt before it (ms, 0: none) */
    volatile bool hold_release;  /* devui_esp_net_hold(false): the next attempt at once */
    bool ever_ready;
    bool product_reset; /* P89: this boot's project_key differs from the one kept: reset when the connection opens */
    bool reset_asked;   /* devui_factory_reset inside a callback: it runs once the callback returned (reset_turn) */
    uint32_t owner_event; /* inside OWNER_CHANGED: its generation, which the core stores after it; else 0 */
    bool resetting;     /* a factory reset is running: one asked by its own callbacks is this one */
    devui_start_reason_t first_reason;
    char headers[48];
    /* trust (T4.2): the roots, and the clock floor, which starts at the build date and only rises with a verified
     * leaf's notBefore, capped by its intermediate's notAfter, and at most 397 days at a time (scope §6.5, Q24) */
    int64_t clock_floor;              /* seconds since 1970 */
    volatile int64_t floor_candidate; /* from the last verified chain, written in the WebSocket task */
    volatile int64_t int_not_after;
    volatile int64_t last_event_ms; /* written by the WebSocket task */
    int64_t ip_at_ms;               /* the last IP event: a drop right after it comes from the network */
    int64_t connecting_at;          /* when the current attempt started (T7.4) */
    int64_t ready_at;               /* when it got the HELLO_ACK (T7.15) */
    volatile int64_t at_tcp, at_cert, at_ws; /* its steps, written in the WebSocket task */
#if CONFIG_DEVUI_TEST_HOOKS
    volatile uint32_t stall_gen;    /* test hook of T4.5: events of this client never return; 0 = none */
#endif
    /* app side (its callbacks: s_on_msg and s_on_ev, below) */
    const uint8_t *ev_user; /* the pseudonym of the SESSION_OPEN being emitted */
    uint8_t ev_kind;        /* and its SESSION_KIND (F3 B18) */
    volatile devui_status_t status;
    /* the core's conn_seq while online, 0 otherwise; written by the SDK's task, read by devui_reply (F1 T3.5) */
    volatile uint32_t live_conn;
    sess_slot_t sessions[DEVUI_ESP_MAX_SESSIONS];
    /* devui_session_close's that did not fit behind what the transport held (DEVUI_ERR_QUEUE_FULL): tried again at each
     * turn of the SDK's task, on the connection they were asked on (F3 B18); the SDK's task only */
    struct {
        uint16_t session, reason;
        uint32_t conn;
    } close_owed[DEVUI_ESP_SESSIONS];
    devui_quota_t quota; /* the plan's quota, applied where the app sends (F1 T2.2); under s_lock */
    /* The app's sends still in q_app, with the core's item header, under s_lock (F1 T2.1): with the core's queue they
     * are checked in devui_send, so a send the core could not keep is refused to the app, never dropped after its OK */
    size_t tx_pending;
    size_t tx_refused; /* the largest send refused for room, header included: DEVUI_EV_TX_READY when it fits */
    /* devui_call (F3 B18 stage 4): the calls taken and not yet answered, in q_app or in the core, under s_lock (at
     * most DEVUI_CALL_MAX, the core's); and the callback of each one in the core, the SDK's task's */
    size_t calls_out;
    call_rec_t call_recs[DEVUI_CALL_MAX];
    /* the database (P82, T17.3), the SDK's task's: the requests' records, and the queue's room (devui_db_queue) */
    db_rec_t *db_recs;
    uint8_t *dbq_buf;
    /* the requests through the cloud (spec §13o), the SDK's task's: their records */
    fetch_rec_t *fetch_recs;
    uint32_t silence_ms; /* ping interval plus pong timeout of the server (F1 T2.4) */
    /* the app's calls that run in the SDK's task (call_task): one at a time, and the answer */
    SemaphoreHandle_t call_lock;
    SemaphoreHandle_t call_done;
    devui_err_t call_rc;
    const uint8_t *call_obj; /* EV_TRUST_LOCAL's order, set under call_lock (the caller waits for the answer) */
    size_t call_len;
    devui_why_t why; /* the first cause of the end of an attempt, for DEVUI_EV_OFFLINE (F1 T3.4); the SDK's task's */
    /* the closer tasks still destroying a client (drop_ws), and a STOPPED that waits for them: devui_stop publishes
     * STOPPED only once the connection's memory (its TLS session: ~40 KB with the fixed buffers of the Arduino core) is
     * back in the heap, so an app that pauses the SDK to open a TLS of its own can wait for that status (11/11, the
     * ESP32 without PSRAM); at most DEVUI_ESP_STOP_WAIT_MAX_MS after the stop (stop_owed_check: a client stuck in its
     * destroy never holds STOPPED); all three under s_lock */
    uint8_t closers;
    bool stop_owed;
    int64_t stop_at; /* when the owed STOPPED started waiting (esp_timer_get_time) */
    /* the clients gone silent that found no memory for their closer task (drop_silent), counted in closers; and when they
     * try again; the SDK's task's */
    client_t *silent;
    int64_t silent_at;
    /* LAST_DROP of the HELLO (spec §6.2.1, P61): the OFFLINE of the last connection that was online since boot (0 and
     * 0: none yet); the SDK's task's, as the HELLO */
    uint8_t last_drop;
    uint16_t last_drop_code;
    /* the SDK's task in the Task WDT (F1 T3.2); read and changed by that task only */
    bool wdt_on;
    bool wdt_failed; /* esp_task_wdt_add refused (no Task WDT in this build): not tried again until a devui_start */
    /* the owner account's preferences (P83): the core's copy for the app's tasks, under s_lock; and the firmware's own
     * TZ, as it was before the SDK first set it, which comes back when they go (the limbo, the factory reset) */
    bool has_prefs;
    devui_prefs_t prefs;
    bool tz_applied;  /* the SDK set TZ (and the firmware's is saved) */
    bool tz_fw_set;   /* the firmware had a TZ of its own */
    char tz_fw[96];   /* that TZ (cut at 95: a firmware's TZ that long is not restored, and UTC comes back) */
} s; /* zeroed, in .bss: an initializer would put the whole struct, task stack included, in .data */

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

/* The binary contract (P95): NULL until the first devui_publish, the only function here that names the engine and its
 * memory, so a firmware that never calls it links neither. Written once. */
static devui_conn_contract_t *volatile s_contract;
/* A DEVUI_EV_HISTORY_WANT that waits for a DEVUI_EV_HISTORY_SAMPLE in progress (pub_want); the SDK's task's */
static void (*s_want_owed)(void);
/* The cloud's clock less the board's, for devui_time_ms from any task, under s_lock (e_server_time) */
static uint64_t s_time_offset;
static bool s_time_known;
/* The update's restart that waits for the history (devui_esp_restart_later); the SDK's task's */
static void (*s_restart)(void);
static int64_t s_restart_by; /* esp_timer_get_time */
#define DEVUI_ESP_HISTORY_FLUSH_MS 5000u

/* --- memory (scope §17, F1 T3.3) ------------------------------------------------------------------------------------ *
 * Every buffer of the port comes from the internal RAM, asked for by its capabilities: a plain malloc, with
 * CONFIG_SPIRAM_USE_MALLOC, hands out PSRAM above CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL or when the internal RAM is short.
 * On the P4 the internal RAM also counts the TCM and the LP-SRAM, slow and tiny, so there it is the DMA-capable DRAM
 * (the L2MEM), the only one that does DMA. CONFIG_DEVUI_BUFFERS_IN_PSRAM sends the application's buffers only (the
 * copies of the messages, both ways, and the core's reassembly of a message in more than one frame) to the PSRAM, when
 * it has room. They are all freed with free() or heap_caps_free(). Not the port's, and so still a plain malloc: the
 * esp_websocket_client's buffers. */
#if CONFIG_IDF_TARGET_ESP32P4
#define DEVUI_ESP_CAPS_DRAM (MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#else
#define DEVUI_ESP_CAPS_DRAM (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#endif

static void *sdk_calloc(size_t n)
{
    return heap_caps_calloc(1, n, DEVUI_ESP_CAPS_DRAM);
}

/* The region of an address, for the log of the checks below. */
static const char *mem_name(const void *p)
{
    if (esp_ptr_external_ram(p)) {
        return "PSRAM";
    }
#if SOC_RTC_FAST_MEM_SUPPORTED
    if (esp_ptr_in_rtc_dram_fast(p)) {
        return "LP-SRAM";
    }
#endif
    if (esp_ptr_in_dram(p)) {
        return "DRAM";
    }
#if CONFIG_IDF_TARGET_ESP32P4
    return esp_ptr_internal(p) ? "TCM" : "?"; /* the only other internal RAM of the P4's heap (0x30100000, 8 KB) */
#else
    return esp_ptr_internal(p) ? "interna" : "?";
#endif
}

static bool in_dram(const void *p)
{
    return esp_ptr_in_dram(p);
}

/* The first buffer of a message, said once per boot: where the messages live is part of the base of a measurement. */
static void app_buf_seen(const void *p)
{
    static volatile bool told;
    if (!told && p != NULL) {
        told = true;
        ESP_LOGI(TAG, "memória: buffers das mensagens em %s (%p)", mem_name(p), p);
    }
}

static void *app_alloc(size_t n)
{
    void *p = NULL;
#if CONFIG_DEVUI_BUFFERS_IN_PSRAM
    p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    if (p == NULL) {
        p = heap_caps_malloc(n, DEVUI_ESP_CAPS_DRAM);
    }
    app_buf_seen(p);
    return p;
}

static void *app_realloc(void *old, size_t n)
{
    void *p = NULL;
#if CONFIG_DEVUI_BUFFERS_IN_PSRAM
    p = heap_caps_realloc(old, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    if (p == NULL) {
        p = heap_caps_realloc(old, n, DEVUI_ESP_CAPS_DRAM);
    }
    return p;
}

#ifdef DEVUI_PORT_ALLOC
/* The core's reassembly of a message in more than one frame (devui_rx.h; the component's CMakeLists.txt defines
 * DEVUI_PORT_ALLOC): an application's buffer like the others, by the same capabilities. Called by the SDK's task only.
 * In the Arduino package the core is built without it, and its reassembly stays with the C library's malloc. */
void *devui_port_realloc(void *p, size_t n)
{
    static bool told;
    void *q = app_realloc(p, n); /* heap_caps_realloc: NULL is a malloc */
    if (!told && q != NULL) {
        told = true; /* where the reassembly lives, once per boot (as app_buf_seen) */
        ESP_LOGI(TAG, "memória: remontagem das mensagens em %s (%p)", mem_name(q), q);
    }
    return q;
}

void devui_port_free(void *p)
{
    heap_caps_free(p);
}
#endif

/* --- the end of a connection, and why (F1 T3.4) ---------------------------------------------------------------------- */

/* A cause of the end of the current attempt (devui_why.h: the first one wins). */
static void why(uint8_t reason, uint16_t code)
{
    devui_why_note(&s.why, s.gen, reason, code);
}

/* --- the SDK's task in the Task WDT (scope §6.3, §17, F1 T3.2) --------------------------------------------------------
 * In while it runs with cfg.task_wdt, out when stopped. A bounded wait for the network or for the WebSocket client is
 * not a stuck task: the task leaves the watchdog for it and comes back after it, and knows it is out (feeding a
 * watchdog it is not in only fills the log, a lesson from an earlier product). Feeding it from inside the wait would hide a
 * real hang. */
static void wdt_follow(void)
{
    bool want = s.running && s.cfg.task_wdt;
    if (want && !s.wdt_on && !s.wdt_failed) {
        esp_err_t r = esp_task_wdt_add(NULL);
        s.wdt_on = r == ESP_OK;
        s.wdt_failed = !s.wdt_on;
        if (s.wdt_on) {
            ESP_LOGI(TAG, "task do SDK no Task WDT");
        } else {
            ESP_LOGE(TAG, "task do SDK fora do Task WDT: %s (o Task WDT do ESP-IDF está ligado?)", esp_err_to_name(r));
        }
    } else if (!want && s.wdt_on) {
        (void)esp_task_wdt_delete(NULL);
        s.wdt_on = false;
        ESP_LOGI(TAG, "task do SDK fora do Task WDT (parada)");
    }
}

/* Out of the watchdog for a wait; true when it left, for wdt_resume. */
static bool wdt_pause(void)
{
    if (!s.wdt_on || TEST(wdt_no_pause)) {
        return false;
    }
    s.wdt_on = esp_task_wdt_delete(NULL) != ESP_OK;
    return !s.wdt_on;
}

static void wdt_resume(bool paused)
{
    if (paused) {
        s.wdt_on = esp_task_wdt_add(NULL) == ESP_OK;
    }
}

/* Fed after each event the task handled (handle) and at the end of each turn of its loop: a burst of events, each one
 * shorter than the watchdog's time (the app's callbacks among them), never adds up to it, while one event that never
 * ends (a callback stuck, the stall_task hook) still stops the feeding (item 27 of the F1's decisions of 15/10). */
static void wdt_feed(void)
{
    if (s.wdt_on) {
        (void)esp_task_wdt_reset();
    }
}

/* The app's callbacks (devui_cb.h): each pair (function, context) swapped as one, from any task, while the SDK's task
 * calls it; the call itself runs with no lock held. */
static portMUX_TYPE s_cb_lock = portMUX_INITIALIZER_UNLOCKED;

static void cb_lock(void *ctx)
{
    (void)ctx;
    taskENTER_CRITICAL(&s_cb_lock);
}

static void cb_unlock(void *ctx)
{
    (void)ctx;
    taskEXIT_CRITICAL(&s_cb_lock);
}

static void *cb_self(void *ctx)
{
    (void)ctx;
    return xTaskGetCurrentTaskHandle();
}

static void cb_pause(void *ctx)
{
    (void)ctx;
    vTaskDelay(1); /* a tick: a task of higher priority than the SDK's, waiting, lets it finish the call */
}

static devui_cb_group_t s_cbs = {.sync = {.lock = cb_lock, .unlock = cb_unlock, .self = cb_self, .pause = cb_pause}};
static devui_cb_slot_t s_on_msg; /* void (*)(const devui_msg_t *, void *) */
static devui_cb_slot_t s_on_ev;  /* void (*)(const devui_event_t *, void *) */

/* With a schema of format 2 (devui_thing_begin, before the first connection), devui_conn_thing_wipe; NULL without one. A request
 * may carry a password, and what held a copy of it is zeroed. The message itself, e.buf, is the core's to zero, once it gets
 * there. */
static void (*s_wipe)(const uint8_t *data, size_t len);

/* What came from a page, whole or in part, goes back to the heap, served or not. len is what was asked of the heap, never
 * heap_caps_get_allocated_size: with the heap's poisoning it counts the guard after the bytes, and zeroing that one is a
 * corrupt heap (seen on an ESP32-S3, 30/12/2026). */
void devui_esp_msg_free(uint8_t *buf, size_t len)
{
    if (s_wipe != NULL && buf != NULL) {
        s_wipe(buf, len);
    }
    free(buf);
}

/* From the WebSocket task or the event loop, never blocking. An event that does not fit is not dropped in silence:
 * the attempt it belongs to is marked, and the SDK's task ends it, so no message is ever delivered with a hole. */
static void post(const ev_t *e)
{
    if (s.q_net == NULL || xQueueSend(s.q_net, e, 0) != pdTRUE) {
        devui_esp_msg_free(e->buf, e->len);
        if (e->gen != 0) {
            s.lost_gen = e->gen;
        }
    }
}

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

static void emit(devui_event_type_t type, uint16_t session, uint8_t role, bool reopened, uint8_t result)
{
    devui_event_t ev = {.type = type, .session = session, .role = role, .reopened = reopened, .result = result,
                        .user = s.ev_user, .session_kind = s.ev_kind};
    emit_ev(&ev);
}

/* --- WebSocket task --------------------------------------------------------------------------------------------- */

/* Small frames go out at once (scope §6.4): the transports are the SDK's (ext_transport), so it reaches the socket. */
static void nodelay(const client_t *c)
{
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 4, 0)
    /* the IDF before 5.4 has no esp_transport_get_socket: small frames may wait for the Nagle algorithm there */
    (void)c;
    ESP_LOGW(TAG, "TCP_NODELAY indisponível neste ESP-IDF (antes do 5.4)");
#else
    int one = 1;
    int got = 0;
    socklen_t gl = sizeof got;
    int fd = esp_transport_get_socket(c->ws);
    if (fd < 0 || setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one) != 0 ||
        getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &got, &gl) != 0 || got == 0) {
        ESP_LOGW(TAG, "TCP_NODELAY não ligou (socket %d)", fd);
    } else {
        ESP_LOGD(TAG, "TCP_NODELAY ligado no socket %d", fd);
    }
#endif
}

/* The code of EV_PAIR_ASK is the one going: a devui_pair_begin of the program's own then has it already, told by its event, and
 * another one would wait a minute for the cloud to take it. */
static bool s_pair_asked;

static void ws_take(client_t *c, const esp_websocket_event_data_t *d)
{
    ev_t e = {.gen = c->gen};
    if (d->op_code == 0x1) { /* text: devui.1 is binary only */
        e.kind = EV_TEXT;
        post(&e);
        return;
    }
    if (d->op_code != 0x2 && d->op_code != 0x0) {
        return; /* ping, pong and close are the client's */
    }
    if (d->payload_offset == 0) {
        devui_esp_msg_free(c->rx, c->rx_len);
        c->rx = NULL;
        if (d->payload_len < 0 || (size_t)d->payload_len > DEVUI_ESP_MAX_FRAME) {
            e.kind = EV_OVERSIZE; /* above our MAX_RX_FRAME (spec §7.4) */
            post(&e);
            return;
        }
        c->rx = (uint8_t *)app_alloc(d->payload_len > 0 ? (size_t)d->payload_len : 1u);
        if (c->rx == NULL) {
            s.lost_gen = c->gen;
            return;
        }
        c->rx_len = (size_t)d->payload_len;
    }
    if (c->rx == NULL || d->data_len < 0 || d->payload_len < 0 ||
        (size_t)d->payload_offset + (size_t)d->data_len > (size_t)d->payload_len) {
        return;
    }
    if (d->data_len > 0) {
        memcpy(c->rx + d->payload_offset, d->data_ptr, (size_t)d->data_len);
    }
    if (d->payload_offset + d->data_len != d->payload_len) {
        return; /* more of this WebSocket frame comes in the next event */
    }
    if (d->fin && c->frag == NULL) { /* the usual case: a whole message in one frame, no copy */
        e.kind = EV_MSG;
        e.buf = c->rx;
        e.len = (size_t)d->payload_len;
        c->rx = NULL;
        post(&e);
        return;
    }
    /* a fragment: joined to the ones before, within the same limit as a whole frame */
    if (c->frag_len + (size_t)d->payload_len > DEVUI_ESP_MAX_FRAME) {
        devui_esp_msg_free(c->frag, c->frag_len);
        c->frag = NULL;
        c->frag_len = 0;
        e.kind = EV_OVERSIZE;
        post(&e);
        return;
    }
    {
        /* with a schema, the most it may be from the first one on: a realloc that moves leaves a copy behind */
        uint8_t *nb = (uint8_t *)app_realloc(c->frag, s_wipe != NULL ? DEVUI_ESP_MAX_FRAME + 1u
                                                                     : c->frag_len + (size_t)d->payload_len + 1u);
        if (nb == NULL) {
            s.lost_gen = c->gen;
            return;
        }
        memcpy(nb + c->frag_len, c->rx, (size_t)d->payload_len);
        c->frag = nb;
        c->frag_len += (size_t)d->payload_len;
    }
    devui_esp_msg_free(c->rx, c->rx_len);
    c->rx = NULL;
    if (d->fin) {
        e.kind = EV_MSG;
        e.buf = c->frag;
        e.len = c->frag_len;
        c->frag = NULL;
        c->frag_len = 0;
        post(&e);
    }
}

/* The client's own buffer, which it only fills again, is zeroed whatever became of the message: taken, refused (text, too large)
 * or lost for want of memory. A ping, a pong and a close are the client's, still to be read by it. */
static void ws_data(client_t *c, const esp_websocket_event_data_t *d)
{
    ws_take(c, d);
    if (s_wipe != NULL && d->op_code <= 0x2 && d->data_ptr != NULL && d->data_len > 0) {
        s_wipe((const uint8_t *)d->data_ptr, (size_t)d->data_len);
    }
}

static void ws_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    client_t *c = (client_t *)arg;
    const esp_websocket_event_data_t *d = (const esp_websocket_event_data_t *)data;
    ev_t e = {.gen = c->gen};
    (void)base;
    s.last_event_ms = esp_timer_get_time() / 1000;
#if CONFIG_DEVUI_TEST_HOOKS
    while (s.stall_gen != 0 && s.stall_gen == c->gen) {
        vTaskDelay(portMAX_DELAY); /* devui_test_stall_ws: a client stuck for good */
    }
#endif
    switch (id) {
    case WEBSOCKET_EVENT_BEGIN:
        c->task = xTaskGetCurrentTaskHandle();
        {
            /* the client's task is born at each connection, its stack from the heap (pvPortMalloc): late, it may land
             * out of the DRAM (scope §17), and its TLS handshake slows down. The SDK cannot choose it: it says so. */
            static bool told;
            const void *stack = pxTaskGetStackStart(NULL);
            if (!in_dram(stack)) {
                ESP_LOGW(TAG, "pilha da task do WebSocket FORA da DRAM: %s (%p): o handshake fica lento (§17)",
                         mem_name(stack), stack);
            } else if (!told) {
                told = true;
                ESP_LOGI(TAG, "pilha da task do WebSocket em %s (%p)", mem_name(stack), stack);
            }
        }
        break;
    case WEBSOCKET_EVENT_CONNECTED:
        nodelay(c); /* here, in the task that owns the socket, before anything is written */
        if (c->gen == s.gen) {
            s.at_ws = esp_timer_get_time();
        }
        e.kind = EV_OPEN;
        post(&e);
        break;
    case WEBSOCKET_EVENT_DATA:
        if (d != NULL) {
            ws_data(c, d);
        }
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_CLOSED:
        e.kind = EV_CLOSED;
        e.code = d != NULL && d->close_status_code > 0 ? (uint16_t)d->close_status_code : 0;
        post(&e);
        break;
    default:
        break;
    }
}

/* --- HAL ------------------------------------------------------------------------------------------------------------ */

/* Seconds since 1970 of an X.509 time (UTC, proleptic Gregorian). */
static int64_t x509_unix(const mbedtls_x509_time *t)
{
    int64_t y = t->year - (t->mon <= 2);
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (t->mon + (t->mon > 2 ? -3 : 9)) + 2) / 5 + t->day - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + doe - 719468;
    return days * 86400 + t->hour * 3600 + t->min * 60 + t->sec;
}

/* Called by mbedTLS for each certificate of the chain, from the root down to the leaf (depth 0). The chain itself is
 * checked by mbedTLS against the SDK's roots; the dates are the SDK's, because the IDF builds mbedTLS without
 * MBEDTLS_HAVE_TIME_DATE: a leaf that ended before the floor is refused, and the floor's next value is noted. */
static int verify_cert(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
    (void)ctx;
    if (*flags != 0) {
        ESP_LOGW(TAG, "cadeia do servidor, nível %d: flags 0x%08lx", depth, (unsigned long)*flags);
    }
    if (depth == 1) {
        s.int_not_after = x509_unix(&crt->valid_to);
    } else if (depth == 0) {
        s.at_cert = esp_timer_get_time();
        /* against the floor only, never the system clock (SNTP, unauthenticated): scope §6.5 */
        if (devui_leaf_expired(x509_unix(&crt->valid_to), s.clock_floor)) {
            ESP_LOGW(TAG, "certificado do servidor vencido antes do piso de relógio: recusado");
            *flags |= MBEDTLS_X509_BADCERT_EXPIRED;
        } else {
            int64_t nb = x509_unix(&crt->valid_from);
            int64_t cap = s.int_not_after;
            if (TEST(floor_any)) {
                s.floor_candidate = cap != 0 && nb > cap ? cap : nb; /* the F0's rule, for the control */
            } else {
                s.floor_candidate = devui_floor_next(s.clock_floor, nb, cap);
                if (nb - s.clock_floor > DEVUI_FLOOR_MAX_RISE_S) { /* both within years 0-9999 and 2024 on */
                    ESP_LOGW(TAG, "piso de relógio: notBefore %lld a mais de 397 dias do piso %lld: a folha vale, o "
                                  "piso fica",
                             (long long)nb, (long long)s.clock_floor);
                }
            }
        }
    }
    return 0;
}

#if CONFIG_DEVUI_TEST_TLS_RECORDS
/* T7.6: the size of each application-data record received (ciphertext, as mbedTLS reads it); a line on each new
 * largest and every 200 records. The cloud promises records of at most 4 KB of plaintext (D5), up to 256 B more on
 * the wire. */
static void tls_debug(void *ctx, int level, const char *file, int line, const char *str)
{
    static uint32_t n, largest, above;
    const char *p = strstr(str, "input record: msgtype = 23,");
    const char *m = p != NULL ? strstr(p, "msglen = ") : NULL;
    (void)ctx, (void)level, (void)file, (void)line;
    if (m != NULL) {
        uint32_t len = (uint32_t)strtoul(m + 9, NULL, 10);
        bool more = len > largest;
        n++;
        largest = more ? len : largest;
        above += len > 4096 + 256;
        if (more || n % 200 == 0) {
            ESP_LOGI(TAG, "medida: registros TLS recebidos=%lu maior=%lu acima_de_4K=%lu", (unsigned long)n,
                     (unsigned long)largest, (unsigned long)above);
        }
    }
}

/* esp-tls calls this after the SDK's hook, on every connection; linked in its place (--wrap). */
void __wrap_mbedtls_esp_enable_debug_log(mbedtls_ssl_config *conf, int threshold)
{
    (void)threshold;
    mbedtls_debug_set_threshold(3);
    mbedtls_ssl_conf_dbg(conf, tls_debug, NULL);
}
#endif

/* esp-tls calls this with the mbedTLS config of each connection (it already asked for a verified peer), in the
 * WebSocket task of that connection. Only the current attempt's own task gets roots: a client abandoned while still
 * opening must not take the next one's (with CONFIG_MBEDTLS_DYNAMIC_FREE_CA_CERT its handshake would free them), nor
 * touch the floor candidate. Without a chain the handshake fails: esp-tls ignores the return, mbedTLS requires one. */
static esp_err_t trust_attach(void *conf)
{
    mbedtls_ssl_config *c = (mbedtls_ssl_config *)conf;
    client_t *cur = s.cur;
    if (cur == NULL || cur->task != xTaskGetCurrentTaskHandle()) {
        /* its handshake fails for want of roots (-0x2700): said, since that error alone reads as a bad certificate */
        ESP_LOGW(TAG, "TLS de uma tentativa que não é a atual (%s): sem raízes, o handshake falha",
                 cur == NULL ? "nenhuma atual" : cur->task == NULL ? "task da atual ainda sem nome" : "outra task");
        return ESP_FAIL;
    }
    s.at_tcp = esp_timer_get_time(); /* esp-tls builds the TLS config once the TCP connection is up */
    s.int_not_after = 0;
    s.floor_candidate = 0;
    mbedtls_ssl_conf_ca_chain(c, &cur->roots, NULL);
    mbedtls_ssl_conf_verify(c, verify_cert, NULL);
    return ESP_OK;
}

/* The server was reached: the verified chain may raise the floor. */
static void on_open_transport(void)
{
    int64_t cand = s.floor_candidate;
    if (cand > s.clock_floor && s.nvs_open && nvs_set_i64(s.nvs, DEVUI_STORE_FLOOR_KEY, cand) == ESP_OK &&
        nvs_commit(s.nvs) == ESP_OK) {
        s.clock_floor = cand;
        ESP_LOGI(TAG, "piso de relógio: %lld", (long long)cand);
    }
}

/* The build's trust (F1 T2.10, T2.11): the roots of its profile (release, dev, or test and self-host) and the three
 * order keys of scope §10.5, written and checked by tools/devui_trust.py when the component is configured
 * (cmake/DevuiTrust.cmake), and checked again in the app image after the link. */
#if DEVUI_TRUST_GEN
#include "devui_trust_gen.h"
#define DEVUI_BUILD_ROOTS (devui_trust_roots.pem)
#elif CONFIG_DEVUI_ENDPOINT_TEST
/* the Arduino package (arduino/src/devui_arduino_roots.c): the roots of its test or self-host endpoint */
extern const char devui_endpoint_roots[] asm("_binary_devui_endpoint_roots_pem_start");
#define DEVUI_BUILD_ROOTS devui_endpoint_roots
#endif

#if DEVUI_TRUST_GEN
/* An INFO line about the build's trust that the Arduino build must show too: its log stops at WARN, so there it goes
 * through DEVUI_INFO_LINE_HOOK (devui_esp_arduino.c), as the pairing code's line does (F3 T0.4) */
static void trust_line(const char *line)
{
#ifdef DEVUI_INFO_LINE_HOOK
    DEVUI_INFO_LINE_HOOK(line);
#else
    ESP_LOGI(TAG, "%s", line);
#endif
}

/* The order keys must be valid P-256 points (the build checked them; this guards the image itself) and must stay in
 * the firmware, where the TRUST_ORDER handler verifies the orders with them (F2 T10.3): 0, or ESP_FAIL. */
static esp_err_t order_keys_check(void)
{
    /* read through a volatile: with no key (count 0) the compiler would fold the loop away, and the linker would drop
     * the block from the image, where check-bin looks for it (seen in the hello world's build) */
    const uint32_t n = *(const volatile uint32_t *)&devui_order_keys.count;
    uint32_t i;
    for (i = 0; i < n && i < 3; i++) {
        mbedtls_ecp_point q;
        int rc;
        mbedtls_ecp_point_init(&q);
        rc = mbedtls_ecp_point_read_binary(&s.grp, &q, devui_order_keys.keys[i], sizeof devui_order_keys.keys[i]);
        if (rc == 0) {
            rc = mbedtls_ecp_check_pubkey(&s.grp, &q);
        }
        mbedtls_ecp_point_free(&q);
        if (rc != 0) {
            ESP_LOGE(TAG, "chave de ordens %u inválida (-0x%04x)", (unsigned)i, (unsigned)-rc);
            return ESP_FAIL;
        }
    }
    /* the owner keys (F3 T4.6, spec §13c.7): the same guard, and the same volatile read to keep the block */
    const uint32_t w = *(const volatile uint32_t *)&devui_owner_keys.count;
    for (i = 0; i < w && i < 2; i++) {
        mbedtls_ecp_point q;
        int rc;
        mbedtls_ecp_point_init(&q);
        rc = mbedtls_ecp_point_read_binary(&s.grp, &q, devui_owner_keys.keys[i], sizeof devui_owner_keys.keys[i]);
        if (rc == 0) {
            rc = mbedtls_ecp_check_pubkey(&s.grp, &q);
        }
        mbedtls_ecp_point_free(&q);
        if (rc != 0) {
            ESP_LOGE(TAG, "chave de posse %u inválida (-0x%04x)", (unsigned)i, (unsigned)-rc);
            return ESP_FAIL;
        }
    }
    {
        char line[112];
        snprintf(line, sizeof line, "confiança: perfil %s, %d raiz(es), %u chave(s) de ordens, %u de posse",
                 DEVUI_TRUST_PROFILE_NAME, DEVUI_TRUST_ROOTS_N, (unsigned)n, (unsigned)w);
        trust_line(line);
    }
    return ESP_OK;
}
#endif

/* --- the trust orders (F2 T10.3, spec §13b.6; scope §10.5) -------------------------------------------------------- */

/* The values of devui.h's DEVUI_ORDER_* are the core's (devui_trust.h): the event passes them as they are. */
_Static_assert(DEVUI_ORDER_APPLIED == DEVUI_TRUST_EV_APPLIED && DEVUI_ORDER_PENDING == DEVUI_TRUST_EV_PENDING &&
                   DEVUI_ORDER_REFUSED == DEVUI_TRUST_EV_REFUSED && DEVUI_ORDER_DUE == DEVUI_TRUST_EV_DUE &&
                   DEVUI_ORDER_CONFIRMED == DEVUI_TRUST_EV_CONFIRMED && DEVUI_ORDER_RETURNED == DEVUI_TRUST_EV_RETURNED,
               "devui.h's DEVUI_ORDER_* must be devui_trust.h's");

/* the SHA-256 of the DER of each root of the build's trust (the state of origin, §13b.6) */
static uint8_t s_root_hashes[DEVUI_ORDER_MAX_ROOTS][32];

/* The crypto HAL's verify (devui_hal.h): an ECDSA P-256 signature over the order's id, by the mbedTLS of the IDF, as
 * the device's own signature; with sig NULL, only the point. In the SDK's task only, as the signature (s.grp). */
static int c_verify(void *ctx, const uint8_t key[65], const uint8_t hash[32], const uint8_t *sig)
{
    mbedtls_ecp_point q;
    mbedtls_mpi r, sv;
    int rc;
    (void)ctx;
    mbedtls_ecp_point_init(&q);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&sv);
    rc = mbedtls_ecp_point_read_binary(&s.grp, &q, key, 65);
    if (rc == 0) {
        rc = mbedtls_ecp_check_pubkey(&s.grp, &q);
    }
    if (rc == 0 && sig != NULL) {
        rc = mbedtls_mpi_read_binary(&r, sig, 32);
        if (rc == 0) {
            rc = mbedtls_mpi_read_binary(&sv, sig + 32, 32);
        }
        if (rc == 0) {
            rc = mbedtls_ecdsa_verify(&s.grp, hash, 32, &q, &r, &sv); /* a high s verifies too (§13b.6) */
        }
    }
    mbedtls_mpi_free(&r);
    mbedtls_mpi_free(&sv);
    mbedtls_ecp_point_free(&q);
    return rc == 0 ? DEVUI_OK : DEVUI_ERR;
}

/* The roots of the build's trust, by the SHA-256 of each one's DER: their number (1 to 4), or 0 when the PEM does not
 * read or has more (then no handler: the state of origin names at most 4) */
static uint8_t trust_root_hashes(const char *pem)
{
    mbedtls_x509_crt chain;
    const mbedtls_x509_crt *c;
    uint8_t n = 0;
    bool over = false;
    mbedtls_x509_crt_init(&chain);
    if (pem != NULL && mbedtls_x509_crt_parse(&chain, (const unsigned char *)pem, strlen(pem) + 1) == 0) {
        for (c = &chain; c != NULL && c->raw.p != NULL; c = c->next) {
            if (n == DEVUI_ORDER_MAX_ROOTS) {
                over = true;
                break;
            }
            (void)mbedtls_sha256(c->raw.p, c->raw.len, s_root_hashes[n++], 0);
        }
    }
    mbedtls_x509_crt_free(&chain);
    return over ? 0 : n;
}

/* The roots of a trust area (an order's DEST_ROOTS as it came: u8 n ‖ n × (u16 LE ‖ DER)), parsed into chain. The
 * X.509 is read here, at the connection to the destination: a root that does not read fails the connection, which
 * falls in the return rule (§13b.6). */
static int area_roots(mbedtls_x509_crt *chain, uint8_t area)
{
    const char *key = area == DEVUI_TRUST_AREA_A ? DEVUI_STORE_TRUST_ROOTS_A : DEVUI_STORE_TRUST_ROOTS_B;
    size_t len = 0, p = 1;
    uint8_t *b;
    int rc = DEVUI_ERR;
    if (!s.nvs_open || nvs_get_blob(s.nvs, key, NULL, &len) != ESP_OK || len < 1 || len > DEVUI_ORDER_MAX) {
        ESP_LOGE(TAG, "ordens: as raízes da área %u não estão na NVS", (unsigned)area);
        return DEVUI_ERR;
    }
    b = (uint8_t *)sdk_calloc(len);
    if (b == NULL) {
        return DEVUI_ERR;
    }
    if (nvs_get_blob(s.nvs, key, b, &len) == ESP_OK && b[0] >= 1) {
        unsigned i;
        rc = DEVUI_OK;
        for (i = 0; i < b[0] && rc == DEVUI_OK; i++) {
            size_t n = p + 2 <= len ? devui_get_u16(b + p) : len;
            if (p + 2 + n > len || mbedtls_x509_crt_parse_der(chain, b + p + 2, n) != 0) {
                ESP_LOGE(TAG, "ordens: a raiz %u da área %u não é um X.509 legível", i, (unsigned)area);
                rc = DEVUI_ERR;
            }
            p += 2 + n;
        }
    }
    free(b);
    return rc;
}

static int64_t h_clock_floor(void *ctx)
{
    (void)ctx;
    return s.clock_floor;
}

static void net_wait_on(void);
static void net_hold_turn(void);

static int t_connect(void *ctx, const char *host, const char *device_id)
{
    esp_websocket_client_config_t cfg;
    client_t *c;
    uint8_t area = s.conn != NULL ? devui_conn_trust_area(s.conn) : DEVUI_TRUST_BUILD;
    (void)ctx;
    if (s.cfg.ca_pem == NULL || s.cfg.ca_pem[0] == '\0') {
        ESP_LOGE(TAG, "sem raízes de confiança: a verificação nunca é desligada (§6.4)");
        return DEVUI_ERR;
    }
    net_wait_on(); /* until the server is reached, a failure here is the network's */
    c = (client_t *)sdk_calloc(sizeof *c);
    if (c == NULL) {
        return DEVUI_ERR;
    }
    mbedtls_x509_crt_init(&c->roots);
    if (area != DEVUI_TRUST_BUILD) {
        /* an order's area (§13b.6): its roots, from the NVS; the build's never mix in */
        if (area_roots(&c->roots, area) != DEVUI_OK) {
            mbedtls_x509_crt_free(&c->roots);
            free(c);
            return DEVUI_ERR;
        }
        ESP_LOGI(TAG, "ordens: conectando a %s pela área %u", host, (unsigned)area);
    } else if (mbedtls_x509_crt_parse(&c->roots, (const unsigned char *)s.cfg.ca_pem, strlen(s.cfg.ca_pem) + 1) != 0) {
        ESP_LOGE(TAG, "raízes de confiança ilegíveis");
        mbedtls_x509_crt_free(&c->roots);
        free(c);
        return DEVUI_ERR;
    }
    memset(&cfg, 0, sizeof cfg);
    snprintf(s.headers, sizeof s.headers, "Devui-Device: %s\r\n", device_id);
    /* the transports are built here and handed over (ext_transport): the client then applies none of its own
     * settings, so the WebSocket's are set here too, control frames included, which its ping and pong rely on */
    c->ssl = esp_transport_ssl_init();
    c->ws = c->ssl != NULL ? esp_transport_ws_init(c->ssl) : NULL;
    if (c->ws == NULL) {
        if (c->ssl != NULL) {
            esp_transport_destroy(c->ssl);
        }
        mbedtls_x509_crt_free(&c->roots);
        free(c);
        return DEVUI_ERR;
    }
    {
        const esp_transport_ws_config_t wc = {
            .ws_path = "/",
            .sub_protocol = "devui.1",
            .headers = s.headers,
            .propagate_control_frames = true,
        };
        /* the transport keeps the pointer and esp-tls applies it to the socket at the opening; the client's own
         * keep_alive_enable never reaches an ext_transport (devui_waits.h) */
        static esp_transport_keep_alive_t keep_alive = {
            .keep_alive_enable = true,
            .keep_alive_idle = DEVUI_TCP_KEEPALIVE_IDLE_S,
            .keep_alive_interval = DEVUI_TCP_KEEPALIVE_INTVL_S,
            .keep_alive_count = DEVUI_TCP_KEEPALIVE_COUNT,
        };
        esp_transport_ssl_set_keep_alive(c->ssl, &keep_alive);
        esp_transport_ssl_crt_bundle_attach(c->ssl, trust_attach);
        if (esp_transport_ws_set_config(c->ws, &wc) != ESP_OK) { /* no memory: the upgrade would go without devui.1 */
            esp_transport_destroy(c->ws);
            esp_transport_destroy(c->ssl);
            mbedtls_x509_crt_free(&c->roots);
            free(c);
            return DEVUI_ERR;
        }
    }
    cfg.host = host;
    /* an order's MOVE names a host without a port: 443 (§2); the build's endpoint, and an area on it, keep the port */
    cfg.port = strcmp(host, s.cfg.host) == 0 ? s.cfg.port : DEVUI_RELEASE_PORT;
    cfg.transport = WEBSOCKET_TRANSPORT_OVER_SSL;
    cfg.ext_transport = c->ws;
    cfg.disable_auto_reconnect = true; /* the core decides when (scope §6.9) */
    cfg.buffer_size = DEVUI_ESP_WS_BUFFER;
    cfg.task_stack = DEVUI_ESP_WS_STACK;
    cfg.network_timeout_ms = DEVUI_ESP_OPEN_TIMEOUT_MS; /* the opening's wait (devui_waits.h) */
    cfg.ping_interval_sec = 30;   /* the spec's default, until the HELLO_ACK says otherwise (F1 T2.4) */
    cfg.pingpong_timeout_sec = 0; /* the client's own pong deadline is fixed at init: the SDK watches it instead */
    c->gen = ++s.gen;
    s.silence_ms = DEVUI_ESP_WS_SILENCE_MS; /* until this connection's HELLO_ACK */
    s.last_event_ms = esp_timer_get_time() / 1000;
    c->h = esp_websocket_client_init(&cfg);
    s.cur = c; /* before its task starts: trust_attach looks for it */
    if (c->h == NULL ||
        esp_websocket_register_events(c->h, WEBSOCKET_EVENT_ANY, ws_event, c) != ESP_OK ||
        esp_websocket_client_start(c->h) != ESP_OK) {
        s.cur = NULL;
        if (c->h != NULL) {
            esp_websocket_client_destroy(c->h);
        }
        esp_transport_destroy(c->ws);
        esp_transport_destroy(c->ssl);
        mbedtls_x509_crt_free(&c->roots);
        free(c);
        return DEVUI_ERR;
    }
    return DEVUI_OK;
}

#if CONFIG_DEVUI_TEST_HOOKS
/* --- diagnosis of the C6 drops (branch f1/c6-quedas, hook tx_diag): where a send's time goes ---------------------- *
 * A task samples the TCP pcb of the current connection every DIAG_PERIOD_MS, through tcpip_api_call (so the list is
 * walked in the tcpip thread; the call's own latency is kept too), into a ring. Each send is timed. Every 5 s one line
 * sums it up; a send slower than DIAG_SLOW_MS gets a line with the last sample, and one that fails or takes 2 s or more
 * dumps the samples that changed in the DIAG_DUMP_MS before it (at most one dump in 20 s). The counters of the 5 s
 * window are written by the SDK's task and cleared by this one without a lock: a diagnosis, not a measurement to the
 * unit. */
#define DIAG_PERIOD_MS 50
#define DIAG_RING 128 /* 6.4 s */
#define DIAG_SLOW_MS 1000
#define DIAG_DUMP_MS 4000

typedef struct {
    uint32_t t_ms, api_us, inflight, snd_buf, snd_wnd, cwnd, ssthresh, rcv_wnd;
    int16_t rto, rtime, sa, sv;
    uint16_t queuelen, send_ms; /* send_ms: how long the send in progress has been waiting (0 = none) */
    uint8_t found, state, nrtx, dupacks, persist, unacked, unsent;
    int8_t rssi;
} diag_sample_t;

static struct {
    volatile uint16_t lport; /* the local port of the current connection; 0 = none */
    volatile int64_t send_start_ms;
    volatile uint32_t dump_at_ms; /* a dump was asked for, at this time */
    volatile int dump_rc;
    diag_sample_t ring[DIAG_RING];
    uint32_t head;
    /* the 5 s window */
    uint32_t sends, fails, max_ms, hist[6]; /* <10, <100, <500, <1000, <2500, >=2500 ms */
} dg;

static volatile uint32_t loss_in_n, loss_out_n; /* the positive control's drops (hook loss), counted */

typedef struct {
    struct tcpip_api_call_data base;
    uint16_t lport;
    diag_sample_t *out;
} diag_call_t;

static err_t diag_snap(struct tcpip_api_call_data *d)
{
    diag_call_t *c = (diag_call_t *)d;
    diag_sample_t *o = c->out;
    for (struct tcp_pcb *p = tcp_active_pcbs; p != NULL; p = p->next) {
        if (p->local_port != c->lport) {
            continue;
        }
        o->found = 1;
        o->state = (uint8_t)p->state;
        o->inflight = p->snd_nxt - p->lastack;
        o->snd_buf = p->snd_buf;
        o->snd_wnd = p->snd_wnd;
        o->cwnd = p->cwnd;
        o->ssthresh = p->ssthresh;
        o->rcv_wnd = p->rcv_wnd;
        o->rto = p->rto;
        o->rtime = p->rtime;
        o->sa = p->sa;
        o->sv = p->sv;
        o->queuelen = p->snd_queuelen;
        o->nrtx = p->nrtx;
        o->dupacks = p->dupacks;
        o->persist = p->persist_backoff;
        for (struct tcp_seg *g = p->unacked; g != NULL && o->unacked < 255; g = g->next) {
            o->unacked++;
        }
        for (struct tcp_seg *g = p->unsent; g != NULL && o->unsent < 255; g = g->next) {
            o->unsent++;
        }
        break;
    }
    return ERR_OK;
}

static void diag_line(const char *what, const diag_sample_t *x)
{
    ESP_LOGW(TAG, "diag %s t=%lu api=%luus st=%u infl=%lu q=%u ua=%u us=%u sbuf=%lu swnd=%lu cwnd=%lu ssth=%lu "
             "rto=%d rtime=%d sa=%d sv=%d nrtx=%u dup=%u pers=%u rwnd=%lu send=%ums rssi=%d",
             what, (unsigned long)x->t_ms, (unsigned long)x->api_us, x->state, (unsigned long)x->inflight, x->queuelen,
             x->unacked, x->unsent, (unsigned long)x->snd_buf, (unsigned long)x->snd_wnd, (unsigned long)x->cwnd,
             (unsigned long)x->ssthresh, x->rto, x->rtime, x->sa, x->sv, x->nrtx, x->dupacks, x->persist,
             (unsigned long)x->rcv_wnd, x->send_ms, x->rssi);
}

static void diag_task(void *arg)
{
    uint32_t last_sum = 0, blocked = 0, rtx_edges = 0, max_nrtx = 0, max_rtime = 0, max_api = 0, max_q = 0, n = 0;
    int rssi_min = 0, rssi_max = -128;
    uint8_t prev_nrtx = 0;
    TickType_t wake = xTaskGetTickCount();
    (void)arg;
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(DIAG_PERIOD_MS));
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        diag_sample_t x = {.t_ms = now};
        int rssi = 0;
        int64_t st = dg.send_start_ms;
        x.send_ms = st != 0 ? (uint16_t)(now - st > 65535 ? 65535 : now - st) : 0;
#if SOC_WIFI_SUPPORTED /* the P4's Wi-Fi is a coprocessor's (esp_wifi_remote): no RSSI or statistics here */
        if (esp_wifi_sta_get_rssi(&rssi) == ESP_OK) {
            x.rssi = (int8_t)rssi;
        }
#else
        (void)rssi;
#endif
        if (dg.lport != 0) {
            diag_call_t c = {.lport = dg.lport, .out = &x};
            int64_t t0 = esp_timer_get_time();
            (void)tcpip_api_call(diag_snap, &c.base);
            x.api_us = (uint32_t)(esp_timer_get_time() - t0);
        }
        dg.ring[dg.head++ % DIAG_RING] = x;
        if (x.found) {
            n++;
            /* lwIP's select says "not writable" below these marks (lwip/opt.h, from LWIP_TCP_SND_BUF_DEFAULT) */
            blocked += x.queuelen >= TCP_SNDQUEUELOWAT || x.snd_buf <= TCP_SNDLOWAT;
            rtx_edges += x.nrtx > prev_nrtx;
            prev_nrtx = x.nrtx;
            max_nrtx = x.nrtx > max_nrtx ? x.nrtx : max_nrtx;
            max_rtime = x.rtime > (int16_t)max_rtime ? (uint32_t)x.rtime : max_rtime;
            max_q = x.queuelen > max_q ? x.queuelen : max_q;
        }
        max_api = x.api_us > max_api ? x.api_us : max_api;
        if (x.rssi != 0) {
            rssi_min = rssi_min == 0 || x.rssi < rssi_min ? x.rssi : rssi_min;
            rssi_max = x.rssi > rssi_max ? x.rssi : rssi_max;
        }
        if (dg.dump_at_ms != 0) {
            /* only after a send that failed (the connection is gone by then), at most once in 20 s, and only the
             * samples that changed: the first version dumped after every slow send, and its log on the UART stalled
             * the sends it was measuring (test, 14/10) */
            uint32_t at = dg.dump_at_ms;
            static uint32_t last_dump;
            if (last_dump == 0 || at - last_dump >= 20000) {
                const diag_sample_t *prev = NULL;
                last_dump = at;
                ESP_LOGW(TAG, "diag dump: envio falho ou >= 2 s (rc %d); amostras que mudaram nos %d ms antes", dg.dump_rc,
                         DIAG_DUMP_MS);
                for (uint32_t i = 0; i < DIAG_RING; i++) {
                    const diag_sample_t *y = &dg.ring[(dg.head + i) % DIAG_RING];
                    if (y->t_ms == 0 || y->t_ms + DIAG_DUMP_MS < at || y->t_ms > at + 100) {
                        continue;
                    }
                    if (prev != NULL && prev->inflight == y->inflight && prev->queuelen == y->queuelen &&
                        prev->nrtx == y->nrtx && prev->rto == y->rto && prev->rtime == y->rtime &&
                        prev->dupacks == y->dupacks && prev->snd_wnd == y->snd_wnd && prev->cwnd == y->cwnd &&
                        prev->found == y->found) {
                        continue;
                    }
                    diag_line("r", y);
                    prev = y;
                }
#if SOC_WIFI_SUPPORTED
                (void)esp_wifi_statis_dump(WIFI_STATIS_RXTX | WIFI_STATIS_HW);
#endif
            }
            dg.dump_at_ms = 0;
        }
        if (now - last_sum >= 5000) {
            if (dg.sends != 0 || n != 0) {
                ESP_LOGW(TAG, "diag soma: envios=%lu falhas=%lu max=%lums hist<10/100/500/1000/2500/+=%lu/%lu/%lu/%lu/%lu/%lu "
                         "amostras=%lu bloqueado=%lu rtx=%lu max_nrtx=%lu max_rtime=%lu max_q=%lu max_api=%luus rssi=%d..%d perdas=%lu/%lu",
                         (unsigned long)dg.sends, (unsigned long)dg.fails, (unsigned long)dg.max_ms,
                         (unsigned long)dg.hist[0], (unsigned long)dg.hist[1], (unsigned long)dg.hist[2],
                         (unsigned long)dg.hist[3], (unsigned long)dg.hist[4], (unsigned long)dg.hist[5],
                         (unsigned long)n, (unsigned long)blocked, (unsigned long)rtx_edges, (unsigned long)max_nrtx,
                         (unsigned long)max_rtime, (unsigned long)max_q, (unsigned long)max_api, rssi_min, rssi_max,
                         (unsigned long)loss_in_n, (unsigned long)loss_out_n);
            }
            dg.sends = dg.fails = dg.max_ms = 0;
            memset(dg.hist, 0, sizeof dg.hist);
            n = blocked = rtx_edges = max_nrtx = max_rtime = max_api = max_q = 0;
            rssi_min = 0;
            rssi_max = -128;
            last_sum = now;
        }
    }
}


/* The positive control (hook loss): the STA netif's input and output wrapped, and each TCP segment of the gateway's
 * port dropped with probability loss_pm/1000. Input frames are Ethernet (the Wi-Fi netif), output packets are IP. */
static netif_input_fn loss_in_orig;
static netif_output_fn loss_out_orig;

static bool loss_pick(const uint8_t *ip, size_t len, bool from_gw)
{
    size_t ihl;
    uint16_t port;
    if (len < 20 || (ip[0] >> 4) != 4 || ip[9] != 6) {
        return false;
    }
    ihl = (size_t)(ip[0] & 0x0f) * 4u;
    if (len < ihl + 4) {
        return false;
    }
    port = (uint16_t)((ip[ihl + (from_gw ? 0 : 2)] << 8) | ip[ihl + (from_gw ? 1 : 3)]);
    return port == s.cfg.port && esp_random() % 1000u < test.loss_pm;
}

static err_t loss_in(struct pbuf *p, struct netif *n)
{
    const uint8_t *f = (const uint8_t *)p->payload;
    if (p->len > 34 && f[12] == 0x08 && f[13] == 0x00 && loss_pick(f + 14, p->len - 14u, true)) {
        loss_in_n++;
        pbuf_free(p);
        return ERR_OK;
    }
    return loss_in_orig(p, n);
}

static err_t loss_out(struct netif *n, struct pbuf *p, const ip4_addr_t *a)
{
    if (loss_pick((const uint8_t *)p->payload, p->len, false)) {
        loss_out_n++;
        return ERR_OK; /* as if the radio lost it: TCP retransmits */
    }
    return loss_out_orig(n, p, a);
}

static void loss_install(void)
{
    struct netif *n;
    esp_netif_t *e = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (test.loss_pm == 0 || loss_in_orig != NULL) {
        return;
    }
    if (e == NULL || (n = esp_netif_get_netif_impl(e)) == NULL) {
        ESP_LOGE(TAG, "diag: sem a netif WIFI_STA_DEF, a perda induzida não foi ligada");
        return;
    }
    loss_in_orig = n->input;
    loss_out_orig = n->output;
    n->input = loss_in;
    n->output = loss_out;
    ESP_LOGW(TAG, "diag: perda de %lu/1000 nos segmentos TCP da porta %u, nos dois sentidos", (unsigned long)test.loss_pm,
             s.cfg.port);
}

/* In the SDK's task, once the WebSocket is open: the local port tells this connection's pcb. */
static void diag_on_open(void)
{
    struct sockaddr_storage a;
    socklen_t al = sizeof a;
    int fd;
    loss_install();
    if (!test.tx_diag || s.cur == NULL) {
        return;
    }
    fd = esp_transport_get_socket(s.cur->ws);
    if (fd >= 0 && getsockname(fd, (struct sockaddr *)&a, &al) == 0 && a.ss_family == AF_INET) {
        dg.lport = ntohs(((struct sockaddr_in *)&a)->sin_port);
        ESP_LOGW(TAG, "diag: conexão no socket %d, porta local %u", fd, dg.lport);
    }
}

static void diag_send_done(int64_t t0, int rc)
{
    uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000 - t0);
    dg.send_start_ms = 0;
    dg.sends++;
    dg.fails += rc != DEVUI_OK;
    dg.max_ms = ms > dg.max_ms ? ms : dg.max_ms;
    dg.hist[ms < 10 ? 0 : ms < 100 ? 1 : ms < 500 ? 2 : ms < 1000 ? 3 : ms < 2500 ? 4 : 5]++;
    if (ms >= DIAG_SLOW_MS || rc != DEVUI_OK) {
        const diag_sample_t *y = &dg.ring[(dg.head + DIAG_RING - 1) % DIAG_RING]; /* the last sample, racy but only read */
        ESP_LOGW(TAG, "diag envio: %lu ms, %s; última amostra t=%lu q=%u infl=%lu nrtx=%u rto=%d rtime=%d dup=%u",
                 (unsigned long)ms, rc == DEVUI_OK ? "ok" : "falhou", (unsigned long)y->t_ms, y->queuelen,
                 (unsigned long)y->inflight, y->nrtx, y->rto, y->rtime, y->dupacks);
    }
    if (rc != DEVUI_OK || ms >= 2000) { /* a send that failed, or one that would have, near the default 2.5 s */
        dg.dump_rc = rc;
        dg.dump_at_ms = (uint32_t)(esp_timer_get_time() / 1000);
    }
}
#endif

static void drop_ws(uint16_t close_code);

static int select_writable(int fd, int64_t ms)
{
    fd_set w, x;
    struct timeval tv;
    FD_ZERO(&w);
    FD_SET(fd, &w);
    FD_ZERO(&x);
    FD_SET(fd, &x);
    tv.tv_sec = (time_t)(ms / 1000);
    tv.tv_usec = (suseconds_t)(ms % 1000 * 1000);
    return select(fd + 1, NULL, &w, &x, &tv);
}

/* Room in the socket, waited for outside the client's lock, so its WebSocket task keeps reading meanwhile (decision of
 * 14/10). 1 writable (or with an error, which the send then meets and the client reports), 0 no room until end_ms, -1
 * the socket is gone (the client is closing). */
static int wait_writable(int fd, int64_t end)
{
    int r;
    if (fd < 0) {
        return -1;
    }
    r = select_writable(fd, 0);
    while (r == 0 || (r < 0 && errno == EINTR)) {
        int64_t left = end - esp_timer_get_time() / 1000;
        if (left <= 0) {
            r = 0;
            break;
        }
        r = select_writable(fd, left);
    }
    return r > 0 ? 1 : r == 0 ? 0 : -1;
}

static int t_send(void *ctx, const uint8_t *frame, size_t len)
{
    uint32_t wait_ms = DEVUI_ESP_SEND_WAIT_MS, locked_ms = DEVUI_ESP_SEND_LOCKED_MS;
    int64_t start = esp_timer_get_time() / 1000, left;
    bool paused;
    int rc, room;
    (void)ctx;
    if (s.cur == NULL) {
        return DEVUI_ERR;
    }
#if CONFIG_DEVUI_TEST_HOOKS
    int64_t t0 = esp_timer_get_time() / 1000;
    if (test.send_wait_ms != 0) {
        wait_ms = test.send_wait_ms;
    }
    if (test.send_in_lock) { /* the control: the whole wait inside the lock, as before 14/10 */
        locked_ms = test.send_wait_ms != 0 ? test.send_wait_ms : DEVUI_ESP_SEND_LOCKED_MS;
        wait_ms = 0;
    }
    if (test.tx_diag) {
        dg.send_start_ms = t0;
    }
#endif
    /* the network's wait is bounded and is not a stuck task: out of the Task WDT for it (wdt_pause, F1 T3.2) */
    paused = wdt_pause();
    room = wait_ms == 0 ? 1 : wait_writable(esp_transport_get_socket(s.cur->ws), start + wait_ms);
    if (room == 0) {
        ESP_LOGW(TAG, "envio: o socket não teve espaço em %lu ms: conexão abandonada", (unsigned long)wait_ms);
        why(DEVUI_OFFLINE_SEND_STALLED, 0);
        drop_ws(0);
        s.close_pending = true; /* as t_close: the core hears of it after this call returns */
        rc = DEVUI_ERR;
    } else if (room < 0) {
        rc = DEVUI_ERR; /* the socket is gone: the client is closing, and its events tell the core */
    } else {
        left = start + wait_ms - esp_timer_get_time() / 1000; /* what is left of the wait, for the second record */
        if (left < (int64_t)locked_ms) {
            left = locked_ms;
        }
        rc = esp_websocket_client_send_bin(s.cur->h, (const char *)frame, (int)len, pdMS_TO_TICKS(left)) == (int)len
                 ? DEVUI_OK
                 : DEVUI_ERR;
    }
    wdt_resume(paused);
#if CONFIG_DEVUI_TEST_HOOKS
    if (test.tx_diag) {
        diag_send_done(t0, rc);
    }
#endif
    return rc;
}

/* Closing and destroying wait for the WebSocket task: close up to 2 s and then without limit if that task is stuck,
 * destroy up to its network timeout (DEVUI_ESP_OPEN_TIMEOUT_MS: 10 s seen on a test board on 13/10, 15 s since 27/10).
 * Both run in a short task of their own, so the SDK's task never stands still; with a stuck client, that short task is
 * what stays behind. */
/* A closer ended: the last one publishes the STOPPED that devui_stop owes (s.stop_owed), unless a devui_start came
 * meanwhile. */
static void closer_done(void)
{
    taskENTER_CRITICAL(&s_lock);
    if (s.closers > 0) {
        s.closers--;
    }
    if (s.stop_owed && devui_esp_stop_due(s.closers, 0)) {
        s.stop_owed = false;
        if (!s.running) {
            s.status = DEVUI_STATUS_STOPPED;
        }
    }
    taskEXIT_CRITICAL(&s_lock);
}

/* At each turn of the SDK's task: a STOPPED owed for DEVUI_ESP_STOP_WAIT_MAX_MS goes out even with a closer still
 * running (a client stuck in its destroy), so an app waiting for it is never stuck; the log says the memory is not back.
 * A closer that ends later only lowers s.closers. */
static void stop_owed_check(void)
{
    uint32_t waited = 0;
    bool late = false;
    taskENTER_CRITICAL(&s_lock);
    if (s.stop_owed) {
        waited = (uint32_t)((esp_timer_get_time() - s.stop_at) / 1000);
        if (devui_esp_stop_due(s.closers, waited)) {
            s.stop_owed = false;
            late = s.closers != 0;
            if (!s.running) {
                s.status = DEVUI_STATUS_STOPPED;
            }
        }
    }
    taskEXIT_CRITICAL(&s_lock);
    if (late) {
        ESP_LOGW(TAG, "parada: a memória da conexão ainda não voltou depois de %u ms (o cliente travou ao fechar); "
                      "STOPPED assim mesmo",
                 (unsigned)waited);
    }
}

/* Everything of a client, once its WebSocket task ended: destroy waits for it. */
static void client_free(client_t *c)
{
    esp_websocket_client_destroy(c->h);
    esp_transport_destroy(c->ws); /* the client never destroys an ext_transport; the WebSocket's parent goes after it */
    esp_transport_destroy(c->ssl);
    mbedtls_x509_crt_free(&c->roots); /* already emptied by the IDF after a handshake: then a no-op */
    devui_esp_msg_free(c->rx, c->rx_len);
    devui_esp_msg_free(c->frag, c->frag_len);
    free(c);
}

static void closer_task(void *arg)
{
    client_t *c = (client_t *)arg;
    if (c->close_code != 0) {
        (void)esp_websocket_client_close_with_code(c->h, c->close_code, NULL, 0,
                                                    pdMS_TO_TICKS(DEVUI_ESP_CLOSER_CLOSE_MS));
    }
    if (c->notify != NULL) {
        xTaskNotifyGive(c->notify); /* the factory reset erases the key only now */
    }
    client_free(c);
    closer_done();
    vTaskDelete(NULL);
}

/* The current client, no longer current: from here on a closer is owed to it. */
static client_t *cur_out(uint16_t close_code)
{
    client_t *c = s.cur;
    if (c != NULL) {
        s.cur = NULL;
        c->close_code = close_code;
        taskENTER_CRITICAL(&s_lock);
        s.closers++;
        taskEXIT_CRITICAL(&s_lock);
    }
    return c;
}

static bool closer_start(client_t *c)
{
    return xTaskCreate(closer_task, "devui_drop", 3072, c, 4, NULL) == pdPASS;
}

static void drop_ws(uint16_t close_code)
{
    client_t *c = cur_out(close_code);
    if (c != NULL && !closer_start(c)) {
        bool paused = wdt_pause(); /* destroy waits for the WebSocket task, without limit if it is stuck */
        client_free(c); /* no memory for the task: the slow way */
        wdt_resume(paused);
        closer_done(); /* done here, before EV_STOP reads s.closers: its STOPPED goes out at once */
    }
}

/* The clients gone silent that still have no closer: a try a second. */
static void silent_turn(void)
{
    while (s.silent != NULL && esp_timer_get_time() >= s.silent_at) {
        client_t *c = s.silent, *next = c->next; /* read before: the closer may have freed c when closer_start returns */
        if (!closer_start(c)) {
            s.silent_at = esp_timer_get_time() + 1000000;
            return;
        }
        s.silent = next;
    }
}

/* The current client, whose WebSocket task may be stuck for good (watch_ws): destroy could never return, so it is never
 * called in the SDK's task. With no memory for the closer, the client waits for it in s.silent. */
static void drop_silent(void)
{
    client_t *c = cur_out(0);
    if (c != NULL) {
        c->next = s.silent;
        s.silent = c;
        s.silent_at = 0;
        silent_turn();
    }
}

/* A wait that comes from the network begins: the core's count of failures is noted, to go back to once it comes. */
static void net_wait_on(void)
{
    if (!s.net_wait) {
        s.net_wait = true;
        s.net_base = s.conn != NULL ? devui_conn_failures(s.conn) : 0;
    }
}

/* The end of the current attempt, told to the core once. */
static void report_closed(uint16_t code)
{
    if (s.reported_gen == s.gen) {
        return;
    }
    s.reported_gen = s.gen;
    if (s.opened_gen != s.gen) {
        net_wait_on(); /* it never reached the server: a network failure, which an IP coming back cuts short */
    }
    devui_conn_on_closed(s.conn, code);
}

static void t_close(void *ctx, uint16_t code)
{
    (void)ctx;
    why(DEVUI_OFFLINE_DEVICE, code);
    drop_ws(code);
    s.close_pending = true; /* the core hears of it after this call returns, as from the transport */
}

static int st_load(void *ctx, const char *key, void *buf, size_t *len)
{
    esp_err_t r;
    (void)ctx;
    if (!s.nvs_open) {
        return DEVUI_ERR;
    }
    r = nvs_get_blob(s.nvs, key, buf, len);
    return r == ESP_OK ? DEVUI_OK : r == ESP_ERR_NVS_NOT_FOUND ? DEVUI_ERR_NOT_FOUND : DEVUI_ERR;
}

static int st_store(void *ctx, const char *key, const void *buf, size_t len)
{
    (void)ctx;
    if (!s.nvs_open || nvs_set_blob(s.nvs, key, buf, len) != ESP_OK || nvs_commit(s.nvs) != ESP_OK) {
        return DEVUI_ERR;
    }
    return DEVUI_OK;
}

static int rng(void *ctx, unsigned char *out, size_t n)
{
    (void)ctx;
    esp_fill_random(out, n);
    return 0;
}

static bool radio_on(void);

/* The HAL's RNG under the entropy guard (scope §6.12), as the key's: with a radio on; without one,
 * bootloader_random_enable() with the app's ADC paused by adc_hold; otherwise DEVUI_ERR_NO_ENTROPY, and no pairing code
 * is born. Only the code draws from it (decision of 14/10). */
static int c_random(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    if (radio_on()) {
        esp_fill_random(out, n);
        return DEVUI_OK;
    }
    if (s.cfg.adc_hold == NULL) {
        return DEVUI_ERR_NO_ENTROPY;
    }
    s.cfg.adc_hold(true, s.cfg.adc_ctx);
    bootloader_random_enable();
    esp_fill_random(out, n);
    bootloader_random_disable();
    s.cfg.adc_hold(false, s.cfg.adc_ctx);
    return DEVUI_OK;
}

/* The common RNG, with no guard, for the core's jitter (decision of 14/10): without a radio and without adc_hold (the
 * P4 that does not lend its ADC), esp_fill_random still varies, and the fleet does not come back all at once. Never
 * for a secret. */
static int c_random_common(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    esp_fill_random(out, n);
    return DEVUI_OK;
}

static int c_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    (void)ctx;
    return mbedtls_sha256(data, n, out, 0) == 0 ? DEVUI_OK : DEVUI_ERR;
}

#if CONFIG_DEVUI_VAULT
/* The vault's AES-256-GCM (devui_hal.h's aead) by the mbedTLS of the IDF, by the hardware's AES where the chip has it:
 * the context is set up for each message (P79 §3.3: the raw keys only are kept per session). */
static int c_aead(void *ctx, bool seal, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad,
                  size_t ad_len, const uint8_t *in, size_t len, uint8_t *out)
{
    mbedtls_gcm_context g;
    uint8_t empty[1] = {0};
    int r;
    (void)ctx;
    if (!seal && len < 16u) {
        return DEVUI_ERR;
    }
    /* an empty payload or AD may come as NULL (as the POSIX port's OpenSSL takes them): the IDF's AES-GCM refuses a
     * NULL buffer even of 0 bytes (-1; test of 31/10, test_vault on the S3), so it gets a byte that is never read */
    if (in == NULL && len == 0u) {
        in = empty;
    }
    if (ad == NULL && ad_len == 0u) {
        ad = empty;
    }
    if (out == NULL && !seal && len == 16u) {
        out = empty;
    }
    mbedtls_gcm_init(&g);
    r = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (r == 0 && seal) {
        r = mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, len, nonce, 12, ad, ad_len, in, out, 16, out + len);
    } else if (r == 0) {
        r = mbedtls_gcm_auth_decrypt(&g, len - 16u, nonce, 12, ad, ad_len, in + len - 16u, 16, in, out);
    }
    mbedtls_gcm_free(&g);
    return r == 0 ? DEVUI_OK : DEVUI_ERR;
}
#endif

static int c_pubkey(void *ctx, uint8_t out[65])
{
    (void)ctx;
    memcpy(out, s.pub, 65);
    return DEVUI_OK;
}

static int c_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    mbedtls_mpi d, r, sv;
    int ok;
#if MEASURING
    int64_t t0 = esp_timer_get_time();
#endif
    (void)ctx;
    mbedtls_mpi_init(&d);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&sv);
    /* deterministic nonce, RFC 6979 (scope §6.6); with the factory's ECDSA key, the peripheral's deterministic mode */
#if CONFIG_DEVUI_FACTORY_ID_ECDSA && !CONFIG_EFUSE_VIRTUAL
    if (s.hw_key) {
        ok = esp_ecdsa_privkey_load_mpi(&d, EFUSE_BLK_KEY0 + CONFIG_DEVUI_FACTORY_ECDSA_KEY_ID) == 0;
    } else
#endif
    {
        ok = mbedtls_mpi_read_binary(&d, s.d, 32) == 0;
    }
    ok = ok &&
         mbedtls_ecdsa_sign_det_ext(&s.grp, &r, &sv, &d, hash, 32, MBEDTLS_MD_SHA256, rng, NULL) == 0 &&
         mbedtls_mpi_write_binary(&r, sig, 32) == 0 && mbedtls_mpi_write_binary(&sv, sig + 32, 32) == 0;
    if (TEST(sign_delay_ms) != 0) {
        vTaskDelay(pdMS_TO_TICKS(TEST(sign_delay_ms))); /* a known delay that the measurement must show */
    }
    mbedtls_mpi_free(&d);
    mbedtls_mpi_free(&r);
    mbedtls_mpi_free(&sv);
    MEASURE("medida: assinatura %lld us", (long long)(esp_timer_get_time() - t0)); /* T7.4 */
    return ok ? DEVUI_OK : DEVUI_ERR;
}

static uint64_t k_now(void *ctx)
{
    (void)ctx;
    return (uint64_t)(esp_timer_get_time() / 1000);
}

static void l_write(void *ctx, devui_log_level_t level, const char *msg)
{
    (void)ctx;
#ifdef DEVUI_PAIR_LINE_HOOK
    /* the Arduino build (devui_esp_arduino.c), whose log stops at WARN: the pairing code's contract line (F2 T12.9e,
     * devui_conn.h) is printed by the shell instead */
    if (level == DEVUI_LOG_INFO && (strncmp(msg, "pair code ", 10) == 0 || strncmp(msg, "identity ", 9) == 0)) {
        DEVUI_PAIR_LINE_HOOK(msg);
        return;
    }
#endif
    switch (level) {
    case DEVUI_LOG_ERROR:
        ESP_LOGE(TAG, "%s", msg);
        break;
    case DEVUI_LOG_WARN:
        ESP_LOGW(TAG, "%s", msg);
        break;
    case DEVUI_LOG_INFO:
        ESP_LOGI(TAG, "%s", msg);
        break;
    default:
        ESP_LOGD(TAG, "%s", msg);
        break;
    }
}

/* --- the key (T4.3) --------------------------------------------------------------------------------------------- */

/* Wi-Fi started: the RNG is truly random (Espressif). BT comes with the F1. */
static bool radio_on(void)
{
#if !SOC_WIFI_SUPPORTED && !SOC_BT_SUPPORTED
    /* no radio of its own (the P4): the Wi-Fi of a coprocessor (esp_wifi_remote) answers OK here, but gives this
     * chip's RNG no entropy; the key then needs adc_hold and the SAR ADC (scope §17) */
    return false;
#else
    uint16_t n = 0;
    return esp_wifi_scan_get_ap_num(&n) == ESP_OK; /* ESP_ERR_WIFI_NOT_INIT or NOT_STARTED otherwise */
#endif
}

static bool public_from_d(void)
{
    mbedtls_mpi d;
    mbedtls_ecp_point q;
    size_t olen = 0;
    bool ok;
    mbedtls_mpi_init(&d);
    mbedtls_ecp_point_init(&q);
    ok = mbedtls_mpi_read_binary(&d, s.d, 32) == 0 && mbedtls_ecp_check_privkey(&s.grp, &d) == 0 &&
         mbedtls_ecp_mul(&s.grp, &q, &d, &s.grp.G, rng, NULL) == 0 &&
         mbedtls_ecp_point_write_binary(&s.grp, &q, MBEDTLS_ECP_PF_UNCOMPRESSED, &olen, s.pub, sizeof s.pub) == 0 &&
         olen == 65;
    mbedtls_mpi_free(&d);
    mbedtls_ecp_point_free(&q);
    return ok;
}

/* --- the factory identity (F3 T5.1; scope §6.11, §6.12, §8.2 item 6, D15) -----------------------------------------
 * With CONFIG_DEVUI_FACTORY_ID, the key survives devui_factory_reset(): in the encrypted NVS partition devui_id (HMAC
 * on the C3, S3 and C6; flash encryption on the ESP32), which the reset never touches, or in the eFuse itself (ECDSA on
 * the P4). The SDK never burns an eFuse nor turns flash encryption on: without the manufacturer's, the key is never
 * born (ESP_ERR_NOT_FOUND). With CONFIG_EFUSE_VIRTUAL (the test setup, DP7 of the F3), the peripherals still read the real
 * eFuse, so the key of the virtual one is used by software, with the same arithmetic: the HMAC-SHA256 of the IDF's
 * seeds, or the ECDSA key in little endian; the release build refuses the virtual eFuse. */
#if CONFIG_DEVUI_FACTORY_ID
#define DEVUI_ID_PART "devui_id"
#if CONFIG_EFUSE_VIRTUAL
#define DEVUI_EFUSE_VIRTUAL 1
#else
#define DEVUI_EFUSE_VIRTUAL 0
#endif
#define DEVUI_FID_STR_(x) #x
#define DEVUI_FID_STR(x) DEVUI_FID_STR_(x)

static const char *key_where(void)
{
#if CONFIG_DEVUI_FACTORY_ID_HMAC
    return "NVS devui_id cifrada pela chave HMAC do eFuse KEY" DEVUI_FID_STR(CONFIG_DEVUI_FACTORY_HMAC_KEY_ID);
#elif CONFIG_DEVUI_FACTORY_ID_ECDSA
    return "eFuse KEY" DEVUI_FID_STR(CONFIG_DEVUI_FACTORY_ECDSA_KEY_ID) " (periférico ECDSA)";
#else
    return "NVS devui_id cifrada sob a flash encryption (nvs_keys devui_keys)";
#endif
}

#if CONFIG_DEVUI_FACTORY_ID_HMAC || CONFIG_DEVUI_FACTORY_ID_ECDSA
static esp_efuse_block_t fid_block(void)
{
#if CONFIG_DEVUI_FACTORY_ID_HMAC
    return (esp_efuse_block_t)(EFUSE_BLK_KEY0 + CONFIG_DEVUI_FACTORY_HMAC_KEY_ID);
#else
    return (esp_efuse_block_t)(EFUSE_BLK_KEY0 + CONFIG_DEVUI_FACTORY_ECDSA_KEY_ID);
#endif
}

#if CONFIG_EFUSE_VIRTUAL
/* a key block read as zeros: the virtual copy hid the key (read protection), and a key of zeros protects nothing */
static bool fid_zero(const uint8_t k[32])
{
    uint8_t acc = 0;
    for (int i = 0; i < 32; i++) {
        acc |= k[i];
    }
    if (acc == 0) {
        ESP_LOGE(TAG, "identidade de fábrica: o eFuse virtual leu a chave como zeros");
    }
    return acc == 0;
}
#endif

/* the eFuse key has the purpose the scheme needs, written by the manufacturer; never written here */
static bool fid_present(esp_efuse_purpose_t purpose)
{
    if (esp_efuse_get_key_purpose(fid_block()) == purpose) {
        return true;
    }
    ESP_LOGE(TAG, "identidade de fábrica: o eFuse KEY%d não tem a chave (propósito %d); quem a grava é o fabricante, "
                  "nunca o SDK: a chave não nasce",
             (int)(fid_block() - EFUSE_BLK_KEY0), (int)purpose);
    return false;
}
#endif

#if CONFIG_DEVUI_FACTORY_ID_HMAC
/* HMAC-SHA256 of the eFuse key over 8 words of a seed, as the IDF's nvs_sec_provider (EKEY_SEED, TKEY_SEED) */
static esp_err_t fid_hmac(uint32_t seed_word, uint8_t out[32])
{
    uint32_t seed[8];
    esp_err_t r;
    for (int i = 0; i < 8; i++) {
        seed[i] = seed_word;
    }
#if CONFIG_EFUSE_VIRTUAL
    {
        uint8_t k[32];
        r = esp_efuse_read_block(fid_block(), k, 0, 256);
        if (r == ESP_OK && fid_zero(k)) {
            r = ESP_ERR_INVALID_STATE;
        }
        if (r == ESP_OK && mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), k, sizeof k,
                                           (const unsigned char *)seed, sizeof seed, out) != 0) {
            r = ESP_FAIL;
        }
        memset(k, 0, sizeof k);
    }
#else
    r = esp_hmac_calculate((hmac_key_id_t)CONFIG_DEVUI_FACTORY_HMAC_KEY_ID, seed, sizeof seed, out);
#endif
    return r;
}
#endif

#if !CONFIG_DEVUI_FACTORY_ID_ECDSA
/* The XTS keys of devui_id */
static esp_err_t fid_nvs_keys(nvs_sec_cfg_t *cfg)
{
#if CONFIG_DEVUI_FACTORY_ID_HMAC
    esp_err_t r;
    if (!fid_present(ESP_EFUSE_KEY_PURPOSE_HMAC_UP)) {
        return ESP_ERR_NOT_FOUND;
    }
    r = fid_hmac(0xAEBE5A5Au, cfg->eky);
    if (r == ESP_OK) {
        r = fid_hmac(0xCEDEA5A5u, cfg->tky);
    }
    if (r == ESP_OK && memcmp(cfg->eky, cfg->tky, sizeof cfg->eky) == 0) {
        r = ESP_FAIL;
    }
    return r;
#else /* CONFIG_DEVUI_FACTORY_ID_FLASH_ENC */
    const esp_partition_t *p;
    esp_err_t r;
    if (!esp_flash_encryption_enabled()) {
        ESP_LOGE(TAG, "identidade de fábrica: a flash encryption está desligada; quem a liga é o fabricante, nunca o "
                      "SDK: a chave não nasce");
        return ESP_ERR_NOT_FOUND;
    }
    p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS_KEYS, "devui_keys");
    if (p == NULL || !p->encrypted) {
        ESP_LOGE(TAG, "identidade de fábrica: sem a partição nvs_keys devui_keys cifrada na tabela");
        return ESP_ERR_NOT_FOUND;
    }
    r = nvs_flash_read_security_cfg(p, cfg);
    if (r == ESP_ERR_NVS_KEYS_NOT_INITIALIZED) {
        r = nvs_flash_generate_keys(p, cfg); /* the NVS's keys, under flash encryption: no eFuse is written */
    }
    return r;
#endif
}

static esp_err_t open_id(void)
{
    nvs_sec_cfg_t cfg;
    esp_err_t r;
    if (s.nvs_id_open) {
        return ESP_OK;
    }
    r = fid_nvs_keys(&cfg);
    if (r == ESP_OK) {
        r = nvs_flash_secure_init_partition(DEVUI_ID_PART, &cfg);
        if (r == ESP_ERR_NOT_FOUND) {
            ESP_LOGE(TAG, "identidade de fábrica: a tabela não tem a partição %s (partitions/factory-id.csv)",
                     DEVUI_ID_PART);
        }
    }
    memset(&cfg, 0, sizeof cfg);
    if (r == ESP_OK) {
        r = nvs_open_from_partition(DEVUI_ID_PART, "devui", NVS_READWRITE, &s.nvs_id);
    }
    if (r != ESP_OK) {
        /* never erased here: a partition that does not open with these keys is not given a new key */
        ESP_LOGE(TAG, "identidade de fábrica: %s não abriu: %s", DEVUI_ID_PART, esp_err_to_name(r));
        return r == ESP_ERR_NOT_FOUND ? r : ESP_ERR_INVALID_STATE;
    }
    s.nvs_id_open = true;
    return ESP_OK;
}
#endif

#if CONFIG_DEVUI_FACTORY_ID_ECDSA
/* The P4: the key is the eFuse's (purpose ECDSA_KEY, little endian), never born nor written by the SDK */
static esp_err_t load_efuse_key(void)
{
    if (!fid_present(ESP_EFUSE_KEY_PURPOSE_ECDSA_KEY)) {
        return ESP_ERR_NOT_FOUND;
    }
#if CONFIG_EFUSE_VIRTUAL
    {
        uint8_t le[32];
        esp_err_t r = esp_efuse_read_block(fid_block(), le, 0, 256);
        if (r == ESP_OK && fid_zero(le)) {
            r = ESP_ERR_INVALID_STATE;
        }
        for (int i = 0; i < 32; i++) {
            s.d[i] = le[31 - i];
        }
        memset(le, 0, sizeof le);
        if (r != ESP_OK || !public_from_d()) {
            memset(s.d, 0, sizeof s.d);
            return ESP_ERR_INVALID_STATE;
        }
        return ESP_OK;
    }
#else
    {
        mbedtls_ecp_keypair kp;
        size_t olen = 0;
        bool ok;
#if CONFIG_IDF_TARGET_ESP32P4
        /* the ECDSA peripheral of the P4 exists only from the revision v3.0 (the IDF's ecdsa_ll_is_supported) */
        if (efuse_hal_chip_revision() < 300) {
            ESP_LOGE(TAG, "identidade de fábrica: a P4 v%u.%u não tem o periférico ECDSA (só a partir da v3.0)",
                     efuse_hal_chip_revision() / 100, efuse_hal_chip_revision() % 100);
            return ESP_ERR_NOT_SUPPORTED;
        }
#endif
        mbedtls_ecp_keypair_init(&kp);
        ok = mbedtls_ecp_group_load(&kp.MBEDTLS_PRIVATE(grp), MBEDTLS_ECP_DP_SECP256R1) == 0 &&
             esp_ecdsa_load_pubkey(&kp, fid_block()) == 0 &&
             mbedtls_ecp_point_write_binary(&kp.MBEDTLS_PRIVATE(grp), &kp.MBEDTLS_PRIVATE(Q),
                                            MBEDTLS_ECP_PF_UNCOMPRESSED, &olen, s.pub, sizeof s.pub) == 0 &&
             olen == 65;
        mbedtls_ecp_keypair_free(&kp);
        if (!ok) {
            ESP_LOGE(TAG, "identidade de fábrica: o periférico ECDSA não exportou a chave pública do eFuse");
            return ESP_ERR_INVALID_STATE;
        }
        s.hw_key = true;
        return ESP_OK;
    }
#endif
}
#endif
#endif /* CONFIG_DEVUI_FACTORY_ID */

/* The key is born once, only under a condition the SDK checks itself (scope §6.12): a radio on, or
 * bootloader_random_enable() with the app's ADC paused by adc_hold. Otherwise it is never born. */
static esp_err_t load_or_create_key(void)
{
    size_t len = sizeof s.d;
    nvs_handle_t h = s.nvs;
    esp_err_t r;
    mbedtls_mpi d;
    bool radio, ok;
#if CONFIG_DEVUI_FACTORY_ID
    ESP_LOGI(TAG, "identidade: chave de fábrica, %s%s", key_where(),
             DEVUI_EFUSE_VIRTUAL ? "; eFuse VIRTUAL (só teste)" : "");
#if CONFIG_DEVUI_FACTORY_ID_ECDSA
    (void)len, (void)h, (void)d, (void)radio, (void)ok;
    return load_efuse_key();
#else
    r = open_id();
    if (r != ESP_OK) {
        return r;
    }
    h = s.nvs_id;
#endif
#endif
    r = nvs_get_blob(h, "key", s.d, &len);
    if (r == ESP_OK && len == sizeof s.d) {
        return public_from_d() ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    if (r != ESP_ERR_NVS_NOT_FOUND) {
        return r == ESP_OK ? ESP_ERR_INVALID_SIZE : r;
    }
    radio = radio_on();
    if (!radio && s.cfg.adc_hold == NULL) {
        ESP_LOGE(TAG, "sem fonte de entropia (rádio desligado e sem adc_hold): a chave não nasce");
        return ESP_ERR_INVALID_STATE;
    }
    if (!radio) {
        s.cfg.adc_hold(true, s.cfg.adc_ctx);
        bootloader_random_enable();
    }
    mbedtls_mpi_init(&d);
    ok = mbedtls_ecp_gen_privkey(&s.grp, &d, rng, NULL) == 0 && mbedtls_mpi_write_binary(&d, s.d, 32) == 0;
    mbedtls_mpi_free(&d);
    if (!radio) {
        bootloader_random_disable();
        s.cfg.adc_hold(false, s.cfg.adc_ctx);
    }
    if (!ok || !public_from_d() || nvs_set_blob(h, "key", s.d, sizeof s.d) != ESP_OK || nvs_commit(h) != ESP_OK) {
        memset(s.d, 0, sizeof s.d);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "chave nova gerada (%s)", radio ? "rádio ligado" : "bootloader_random com o ADC pausado");
    return ESP_OK;
}

/* --- events of the core ------------------------------------------------------------------------------------------ */

static void e_state(void *ctx, devui_conn_state_t st)
{
    static const char *const names[] = {"parada", "esperando", "conectando", "esperando CHALLENGE",
                                        "esperando HELLO_ACK", "pronta"};
    devui_status_t was = s.status;
    (void)ctx;
    if (st == DEVUI_CONN_WAIT_RETRY) {
        int64_t wait = (int64_t)s.conn->deadline - esp_timer_get_time() / 1000;
        ESP_LOGI(TAG, "conexão: %s %lld ms", names[st], (long long)(wait > 0 ? wait : 0));
    } else if ((size_t)st < sizeof names / sizeof names[0]) {
        ESP_LOGI(TAG, "conexão: %s", names[st]);
    }
    if (st == DEVUI_CONN_CONNECTING) {
        s.connecting_at = esp_timer_get_time();
        s.at_tcp = s.at_cert = s.at_ws = 0;
    } else if (st == DEVUI_CONN_READY && s.connecting_at != 0) {
        int64_t t0 = s.connecting_at;
        int64_t end = esp_timer_get_time();
        /* T7.4: where the opening goes; a step that was not seen reads -1. dns+tcp: until esp-tls builds the TLS
         * config; cadeia: until the leaf is verified; tls+upgrade: the rest of the handshake and the HTTP upgrade;
         * hello: CHALLENGE, the signed HELLO and the HELLO_ACK */
        MEASURE("medida: abertura %lld ms (dns+tcp %lld, cadeia %lld, tls+upgrade %lld, hello %lld)",
                 (long long)((end - t0) / 1000), (long long)(s.at_tcp ? (s.at_tcp - t0) / 1000 : -1),
                 (long long)(s.at_cert && s.at_tcp ? (s.at_cert - s.at_tcp) / 1000 : -1),
                 (long long)(s.at_ws && s.at_cert ? (s.at_ws - s.at_cert) / 1000 : -1),
                 (long long)(s.at_ws ? (end - s.at_ws) / 1000 : -1));
        (void)t0, (void)end;
    }
    if (st == DEVUI_CONN_READY && s.product_reset) {
        ev_t pe = {.kind = EV_PRODUCT_RESET};
        post(&pe); /* out of the core's callback: the reset closes this connection */
    }
    if (st == DEVUI_CONN_READY) {
#ifndef DEVUI_THING_START /* on the Arduino, DevUI.cpp asks, with a schema or without */
        if (s_wipe != NULL && !s.product_reset) {
            ev_t pe = {.kind = EV_PAIR_ASK};
            post(&pe); /* after the app's DEVUI_EV_ONLINE, below, which may ask first */
        }
#endif
        s.ready_at = esp_timer_get_time();
        s.ever_ready = true;
        s.net_wait = false;
    }
    /* STOPPED is published by EV_STOP once `running` is false, so a status of STOPPED always means devui_start is
     * accepted; until then the core's stop reads as connecting */
    s.live_conn = st == DEVUI_CONN_READY ? s.conn->conn_seq : 0u;
    s.status = st == DEVUI_CONN_READY ? DEVUI_STATUS_ONLINE : DEVUI_STATUS_CONNECTING;
    if (s.status == DEVUI_STATUS_ONLINE && was != DEVUI_STATUS_ONLINE) {
        emit(DEVUI_EV_ONLINE, 0, 0, false, 0);
    } else if (s.status != DEVUI_STATUS_ONLINE && was == DEVUI_STATUS_ONLINE) {
        static const char *const whys[] = {"?", "rede", "nuvem", "dispositivo", "silêncio", "envio parado", "parada"};
        devui_event_t ev = {.type = DEVUI_EV_OFFLINE};
        devui_why_of(&s.why, s.gen, &ev.result, &ev.close_code);
        taskENTER_CRITICAL(&s_lock);
        memset(s.sessions, 0, sizeof s.sessions);
        taskEXIT_CRITICAL(&s_lock);
        ESP_LOGI(TAG, "offline: motivo %s, código %u", ev.result < sizeof whys / sizeof whys[0] ? whys[ev.result] : "?",
                 ev.close_code);
        s.last_drop = ev.result; /* the next HELLO tells the cloud (spec §6.2.1) */
        s.last_drop_code = ev.close_code;
        emit_ev(&ev);
    }
}

static void e_session(void *ctx, uint16_t session, bool open, uint8_t role, bool reopened, const uint8_t *user,
                      uint8_t kind)
{
    size_t i, free_slot = DEVUI_ESP_MAX_SESSIONS;
    (void)ctx;
    /* by session number: the cloud never reuses one on a connection, so numbers grow past the slots */
    taskENTER_CRITICAL(&s_lock);
    for (i = 0; i < DEVUI_ESP_MAX_SESSIONS; i++) {
        if (s.sessions[i].session == session) {
            break;
        }
        if (s.sessions[i].session == 0 && free_slot == DEVUI_ESP_MAX_SESSIONS) {
            free_slot = i;
        }
    }
    if (i == DEVUI_ESP_MAX_SESSIONS) {
        if (!open) {
            /* the cloud's close of a session the app closed (devui_session_close), before the core sent that close: the
             * app asked, so no event (F3 B18) */
            taskEXIT_CRITICAL(&s_lock);
            return;
        }
        i = free_slot;
    }
    if (i < DEVUI_ESP_MAX_SESSIONS) {
        s.sessions[i].session = open ? session : 0;
        s.sessions[i].role = open ? role : 0;
        s.sessions[i].kind = open ? kind : 0;
    }
    taskEXIT_CRITICAL(&s_lock);
    s.ev_user = user; /* valid during the callback only, like the event */
    s.ev_kind = kind;
    emit(open ? DEVUI_EV_SESSION_OPEN : DEVUI_EV_SESSION_CLOSE, session, role, reopened, 0);
    s.ev_user = NULL;
    s.ev_kind = 0;
}

#if CONFIG_DEVUI_TEST_HOOKS
/* Item 13 (d): the cycles of the two critical sections of a message (devui_cb_begin and devui_cb_end, the call itself
 * left out), summed; a sample whose task changed core in the middle is dropped (each core counts its own cycles). */
static struct {
    uint32_t n, dropped, max;
    uint64_t sum;
    int64_t since;
} cost;

static void cost_note(uint32_t cycles, bool same_core)
{
    int64_t now = esp_timer_get_time();
    if (!same_core) {
        cost.dropped++;
    } else {
        cost.n++;
        cost.sum += cycles;
        cost.max = cycles > cost.max ? cycles : cost.max;
    }
    if (cost.since == 0) {
        cost.since = now;
    } else if (now - cost.since >= 5000000 && cost.n > 0) {
        uint32_t mhz = esp_rom_get_cpu_ticks_per_us();
        ESP_LOGI(TAG, "medida: seções críticas do callback (%s): %lu mensagens, média %lu ciclos (%lu ns a %lu MHz), "
                      "máx %lu, %lu descartadas (troca de núcleo)",
                 s_cbs.sync.lock != NULL ? "com trava" : "sem trava", (unsigned long)cost.n,
                 (unsigned long)(cost.sum / cost.n), (unsigned long)(cost.sum * 1000u / cost.n / (mhz ? mhz : 1u)),
                 (unsigned long)mhz, (unsigned long)cost.max, (unsigned long)cost.dropped);
        memset(&cost, 0, sizeof cost);
        cost.since = now;
    }
}
#endif

static void deliver(const devui_msg_t *m)
{
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *app_ctx;
#if CONFIG_DEVUI_TEST_HOOKS
    int core = xPortGetCoreID();
    uint32_t c0 = esp_cpu_get_cycle_count(), c1, c2;
#endif
    if (devui_cb_begin(&s_cbs, &s_on_msg, &call, &fn, &app_ctx)) {
#if CONFIG_DEVUI_TEST_HOOKS
        c1 = esp_cpu_get_cycle_count();
#endif
        ((void (*)(const devui_msg_t *, void *))fn)(m, app_ctx);
#if CONFIG_DEVUI_TEST_HOOKS
        c2 = esp_cpu_get_cycle_count();
#endif
        devui_cb_end(&s_cbs, &call);
#if CONFIG_DEVUI_TEST_HOOKS
        if (test.cb_cost) {
            cost_note((c1 - c0) + (esp_cpu_get_cycle_count() - c2), xPortGetCoreID() == core);
        }
#endif
    }
}

#if CONFIG_DEVUI_LOCAL
/* The local mode's events (devui_esp_local.h), in the SDK's task: a tab's session, as an operator (D19; spec §13g),
 * kind DEVUI_SESSION_LOCAL; and its messages, with the tab's own connection number (bit 31 set). */
void devui_esp_local_on_session(uint16_t session, bool open, const uint8_t *user)
{
    devui_conn_contract_local(s.conn, open); /* a page of the contract's screen (P95) */
    devui_conn_contract_local_session(s.conn, session, open, user);
    s.ev_user = user;
    s.ev_kind = open ? DEVUI_SESSION_LOCAL : 0;
    emit(open ? DEVUI_EV_SESSION_OPEN : DEVUI_EV_SESSION_CLOSE, session, open ? DEVUI_LOCAL_ROLE : 0, false, 0);
    s.ev_user = NULL;
    s.ev_kind = 0;
}

void devui_esp_local_on_data(uint16_t session, uint32_t id, uint8_t flags, uint32_t conn, const uint8_t *data,
                             size_t len)
{
    devui_msg_t m = {.session = session, .id = id, .flags = flags, .conn = conn, .data = data, .len = len};
    if (devui_conn_contract_local_data(s.conn, flags, data, len)) {
        return; /* the page asked for the contract's whole state (P95): the SDK's */
    }
    if (devui_conn_contract_local_request(s.conn, session, id, flags, conn, data, len)) {
        return; /* a request of the schema (contrato-2.md): devui_thing_loop's */
    }
    deliver(&m);
}

void devui_esp_local_on_want(void)
{
    static const uint8_t want = DEVUI_CONTRACT_WANT;
    (void)devui_conn_contract_local_data(s.conn, 0, &want, 1);
}
#endif

/* Is this session in s.sessions? Not when devui_session_close forgot it and its close still waits in q_app. */
static bool session_known(uint16_t session)
{
    size_t i;
    bool found = false;
    taskENTER_CRITICAL(&s_lock);
    for (i = 0; i < DEVUI_ESP_MAX_SESSIONS; i++) {
        found = found || s.sessions[i].session == session;
    }
    taskEXIT_CRITICAL(&s_lock);
    return found;
}

static void e_data(void *ctx, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    devui_msg_t m = {.session = session, .id = id, .flags = flags, .conn = s.conn->conn_seq, .data = data, .len = len};
    (void)ctx;
    if (!session_known(session)) {
        return; /* a message to a session the app closed, in flight before its close left (F3 B18): dropped */
    }
    deliver(&m);
}

static void e_params(void *ctx, const devui_params_t *p)
{
    (void)ctx;
    /* the keepalive the server announces (spec §10): the client pings at its interval, and the SDK gives up on a
     * connection silent for the interval plus the pong timeout (F1 T2.4) */
    if (p->ping_interval_s != 0 && !TEST(fixed_ping)) {
        if (s.cur != NULL) {
            (void)esp_websocket_client_set_ping_interval_sec(s.cur->h, p->ping_interval_s);
        }
        s.silence_ms = ((uint32_t)p->ping_interval_s + p->pong_timeout_s) * 1000u;
    }
    taskENTER_CRITICAL(&s_lock);
    devui_quota_set(&s.quota, p->quota_msgs_per_s, p->quota_bytes_per_s);
    taskEXIT_CRITICAL(&s_lock);
    if (p->update_advised) {
        emit(DEVUI_EV_UPDATE_ADVISED, 0, 0, false, 0);
    }
}

static void e_error(void *ctx, uint16_t code, uint16_t session, uint32_t id, uint32_t retry_after_ms)
{
    (void)ctx;
    ESP_LOGW(TAG, "ERROR %u da nuvem (sessão %u, id %lu, volte em %lu ms)", code, session, (unsigned long)id,
             (unsigned long)retry_after_ms);
}

static void e_tx_ready(void *ctx)
{
    (void)ctx;
    emit(DEVUI_EV_TX_READY, 0, 0, false, 0);
}

/* 4409 (decision 29 of 25/10): after the DEVUI_EV_OFFLINE of that close, which e_state told on the core's
 * state(WAIT_RETRY); alone when the 4409 came before the connection was up */
static void e_replaced(void *ctx)
{
    (void)ctx;
    ESP_LOGE(TAG, "outra placa com esta identidade tomou a conexão (4409): nova tentativa em 10 min");
    emit(DEVUI_EV_DUPLICATE, 0, 0, false, 0);
}

/* The module of the network from a phone (devui_wifi, P88): weak, so an app without it links none of it. Running, the
 * SDK announces FORGET_WIFI in the HELLO (bit 8 of OPTIONS), and an UNPAIRED whose end of ownership asked for it
 * forgets the stored network and opens the board's own (the Wi-Fi QR) by itself, after the app's callback. */
bool devui_wifi_port_running(void) __attribute__((weak));
void devui_wifi_port_forget(void) __attribute__((weak));

static void e_pair(void *ctx, const devui_pair_event_t *p)
{
    devui_event_t ev = {.pair_code = p->code, .pair_url = p->url, .pair_ttl_s = p->ttl_s};
    (void)ctx;
    switch (p->kind) {
    case DEVUI_PAIR_EV_CODE:
        ev.type = DEVUI_EV_PAIR_CODE;
        break;
    case DEVUI_PAIR_EV_BUTTON:
        ev.type = DEVUI_EV_PAIR_BUTTON;
        break;
    case DEVUI_PAIR_EV_PAIRED:
        ev.type = DEVUI_EV_PAIRED;
        break;
    case DEVUI_PAIR_EV_UNPAIRED:
        ev.type = DEVUI_EV_UNPAIRED;
        ev.forget_wifi = p->forget_wifi; /* P88: the unlink asked to forget the network */
        break;
    case DEVUI_PAIR_EV_ACCEPTED: /* F2: the cloud's CODE_ACK of the current code (spec §6.4, P63) */
        ev.type = DEVUI_EV_PAIR_CODE_ACCEPTED;
        break;
    default: /* a kind this port does not know: nothing to tell */
        return;
    }
    emit_ev(&ev);
    if (ev.forget_wifi) {
        if (devui_wifi_port_forget != NULL) {
            ESP_LOGW(TAG, "desvinculada com o pedido de apagar o Wi-Fi: esquecendo a rede guardada");
            devui_wifi_port_forget(); /* the board's network opens: the Wi-Fi QR */
        } else {
            ESP_LOGW(TAG, "desvinculada com o pedido de apagar o Wi-Fi, sem o devui_wifi: a rede fica com o app");
        }
    }
}

/* F2 T6.2 (spec §13b.1): the core stores the new generation only after this returns, so after the app's callback */
static void e_owner_changed(void *ctx, uint32_t owner_gen)
{
    devui_event_t ev = {.type = DEVUI_EV_OWNER_CHANGED, .owner_gen = owner_gen};
    (void)ctx;
    ESP_LOGW(TAG, "troca de dono: geração %lu", (unsigned long)owner_gen);
    s.owner_event = owner_gen;
    emit_ev(&ev);
    s.owner_event = 0u;
}

/* --- the owner account's preferences (T20.1 of the time zone, spec §13l, P83) ------------------------------------ */

_Static_assert(sizeof(((devui_prefs_t *)0)->time_zone) == sizeof(((devui_prefs_frame_t *)0)->time_zone) &&
                   sizeof(((devui_prefs_t *)0)->posix_tz) == sizeof(((devui_prefs_frame_t *)0)->posix_tz) &&
                   sizeof(((devui_prefs_t *)0)->locale) == sizeof(((devui_prefs_frame_t *)0)->locale),
               "devui_prefs_t and the core's devui_prefs_frame_t");

static void prefs_to_app(devui_prefs_t *dst, const devui_prefs_frame_t *src)
{
    memcpy(dst->time_zone, src->time_zone, sizeof dst->time_zone);
    memcpy(dst->posix_tz, src->posix_tz, sizeof dst->posix_tz);
    memcpy(dst->locale, src->locale, sizeof dst->locale);
}

static void tz_restore(void);

/* Does the newlib read this rule right? Measured on an ESP32-S3 with the IDF 5.5.5 (T23.2, 10/11, every transition of
 * 2027 against the tzdata 2026f, tools/hora_local_teste.py): the hours of RFC 8536 above 24 yes (Asia/Jerusalem's
 * /26, Asia/Gaza's /50); a transition time with a sign no (America/Nuuk's M3.5.0/-1 gave -01 with summer time in
 * January). Such a rule is not set: TZ goes back to the firmware's own (UTC when it has none), never to a zone that
 * would be wrong by an hour half of the year; the preferences are kept and told all the same (spec §13l.2). */
static bool tz_newlib_reads(const char *posix)
{
    const char *p;
    for (p = strchr(posix, '/'); p != NULL; p = strchr(p + 1, '/')) {
        if (p[1] == '+' || p[1] == '-') {
            return false;
        }
    }
    return true;
}

/* The rule in TZ (devui_config_t.manual_tz off): the firmware's own TZ is kept first, once, to come back when the
 * preferences go. */
static void tz_apply(const char *posix)
{
    if (s.cfg.manual_tz) {
        return;
    }
    if (!tz_newlib_reads(posix)) {
        ESP_LOGW(TAG, "fuso: a newlib não lê a regra %s (hora de transição com sinal): TZ fica o do firmware", posix);
        tz_restore();
        return;
    }
    if (!s.tz_applied) {
        const char *fw = getenv("TZ");
        s.tz_fw_set = fw != NULL && strlen(fw) < sizeof s.tz_fw;
        if (s.tz_fw_set) {
            memcpy(s.tz_fw, fw, strlen(fw) + 1);
        }
        s.tz_applied = true;
    }
    if (setenv("TZ", posix, 1) != 0) {
        ESP_LOGW(TAG, "fuso: setenv(TZ) falhou; o fuso fica como estava");
        return;
    }
    tzset();
    ESP_LOGI(TAG, "fuso: TZ=%s", posix);
}

/* The preferences went (the limbo, the factory reset): back to the firmware's TZ, or to UTC when it had none. */
static void tz_restore(void)
{
    if (!s.tz_applied) {
        return;
    }
    if (s.tz_fw_set) {
        (void)setenv("TZ", s.tz_fw, 1);
    } else {
        (void)unsetenv("TZ");
    }
    tzset();
    s.tz_applied = false;
    ESP_LOGI(TAG, "fuso: de volta ao do firmware (%s)", s.tz_fw_set ? s.tz_fw : "UTC");
}

static void prefs_set(const devui_prefs_frame_t *p)
{
    devui_prefs_t copy;
    if (p != NULL) {
        prefs_to_app(&copy, p);
    }
    taskENTER_CRITICAL(&s_lock);
    s.has_prefs = p != NULL;
    if (p != NULL) {
        s.prefs = copy;
    }
    taskEXIT_CRITICAL(&s_lock);
}

/* the core kept them already (or erased them: p NULL, the limbo) */
static void e_prefs(void *ctx, const devui_prefs_frame_t *p)
{
    devui_event_t ev = {.type = DEVUI_EV_PREFS};
    devui_prefs_t copy;
    (void)ctx;
    prefs_set(p);
    if (p == NULL) {
        ESP_LOGI(TAG, "preferências da conta apagadas (limbo)");
        tz_restore();
    } else {
        ESP_LOGI(TAG, "preferências da conta: fuso %s (%s), idioma %s", p->time_zone, p->posix_tz, p->locale);
        tz_apply(p->posix_tz);
        prefs_to_app(&copy, p);
        ev.prefs = &copy;
    }
    emit_ev(&ev);
}

/* What happened on a phone (P96): the core gives it only to an app with DEVUI_OPT_PHONE */
static void e_phone(void *ctx, const devui_conn_phone_t *e)
{
    devui_event_t ev = {.type = DEVUI_EV_PHONE};
    devui_phone_t p = {0};
    (void)ctx;
    p.kind = e->kind;
    p.alarm = e->ref[0] != '\0' ? e->ref : NULL;
    p.at_ms = e->at_ms;
    p.user = e->user;
    ev.phone = &p;
    emit_ev(&ev);
}

devui_err_t devui_get_prefs(devui_prefs_t *out)
{
    bool has;
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    taskENTER_CRITICAL(&s_lock);
    has = s.has_prefs;
    if (has) {
        *out = s.prefs;
    }
    taskEXIT_CRITICAL(&s_lock);
    return has ? ESP_OK : ESP_ERR_NOT_FOUND;
}

/* F2 T10.3 (spec §13b.6): the core logged the order already */
static void e_trust_order(void *ctx, const devui_trust_event_t *e)
{
    devui_event_t ev = {.type = DEVUI_EV_TRUST_ORDER,
                        .order_event = (uint8_t)e->what,
                        .order_kind = e->kind,
                        .order_reason = e->reason,
                        .order_seq = e->seq};
    (void)ctx;
    emit_ev(&ev);
}

static void e_bundle_done(void *ctx, uint8_t result)
{
    (void)ctx;
    /* T7.15: the upload starts right after the HELLO_ACK, when the cloud asks for the bundle */
    MEASURE("medida: upload do bundle (%u B) terminou %lld ms depois de ficar pronta, resultado %u",
            (unsigned)s.cfg.bundle_size, (long long)((esp_timer_get_time() - s.ready_at) / 1000), result);
    emit(result == 0 ? DEVUI_EV_BUNDLE_SYNCED : DEVUI_EV_BUNDLE_REJECTED, 0, 0, false, result);
}

/* The cloud's time at the CHALLENGE (decision of 16/10; scope §6.5): a clock below the floor is invalid (a board starts
 * in 1970), and is set from it; the app hears DEVUI_EV_CLOCK_SET. A valid clock (the app's SNTP, an earlier CHALLENGE,
 * or a restart, which keeps the RTC's time) is left alone, and the floor never moves with the clock. A server time below
 * the floor, or above floor + DEVUI_FLOOR_MAX_RISE_S (decision of 16/10, afternoon), sets nothing: a warning in the log. */
_Static_assert(DEVUI_FLOOR_MAX_RISE_S == 397 * 86400, "the warning below says 397 dias");
static void e_server_time(void *ctx, uint64_t unix_ms)
{
    struct timeval now, tv;
    (void)ctx;
    taskENTER_CRITICAL(&s_lock);
    s_time_offset = unix_ms - k_now(NULL); /* devui_time_ms; modulo 2^64 */
    s_time_known = true;
    taskEXIT_CRITICAL(&s_lock);
    gettimeofday(&now, NULL);
    if (!devui_clock_needs_set((int64_t)now.tv_sec, s.clock_floor, unix_ms)) {
        if ((int64_t)now.tv_sec < s.clock_floor) {
            /* below the floor, or above its cap (floor + DEVUI_FLOOR_MAX_RISE_S, decision of 16/10, afternoon) */
            bool below = (int64_t)(unix_ms / 1000u) < s.clock_floor;
            ESP_LOGW(TAG, "relógio inválido, e a hora do servidor (%llu ms) está %s piso %lld%s: não acertado",
                     (unsigned long long)unix_ms, below ? "abaixo do" : "acima do teto, o", (long long)s.clock_floor,
                     below ? "" : " mais 397 dias");
        }
        return;
    }
    tv.tv_sec = (time_t)(unix_ms / 1000u);
    tv.tv_usec = (suseconds_t)(unix_ms % 1000u) * 1000;
    if (settimeofday(&tv, NULL) != 0) {
        ESP_LOGW(TAG, "relógio: settimeofday falhou (errno %d)", errno);
        return;
    }
    ESP_LOGI(TAG, "relógio acertado pela hora do servidor: %llu ms (estava em %lld s, abaixo do piso %lld)",
             (unsigned long long)unix_ms, (long long)now.tv_sec, (long long)s.clock_floor);
    emit(DEVUI_EV_CLOCK_SET, 0, 0, false, 0);
}

static void db_stop(void); /* the database's queue lets go (P82, T17.3): below, with the rest of it */
static void fetch_stop(void); /* and the requests through the cloud's records (spec §13o) */

/* --- the SDK's task -------------------------------------------------------------------------------------------------- */

/* The contract in use on this connection (P95), as soon as there is one: devui_conn_init knows none, and the first
 * devui_publish may come later. The local pages already open are told again. */
static void contract_attach(void)
{
    if (s_contract == NULL || s.conn->contract == s_contract) {
        return;
    }
    devui_conn_contract_attach(s.conn, s_contract);
#if CONFIG_DEVUI_LOCAL
    for (size_t n = devui_esp_local_tabs(); n > 0; n--) {
        devui_conn_contract_local(s.conn, true);
    }
#endif
}

/* The update's restart that waited for the history (devui_esp_restart_later). */
static void restart_turn(void)
{
    void (*restart)(void) = s_restart;
    if (restart == NULL ||
        (s.running && esp_timer_get_time() < s_restart_by && devui_conn_contract_flush(s.conn))) {
        return;
    }
    s_restart = NULL;
    restart();
}

/* DEVUI_OK, or the core's error: DEVUI_ERR_MANIFEST when the manifest does not name the container (F2 T11.2; the core
 * logged why), and the SDK does not run. */
static int start_conn(void)
{
    int rc;
    /* the connections are numbered on from the last one of the earlier start: a request kept across devui_stop and
     * devui_start never matches a connection of the new start (s.conn is zeroed once, at its allocation) */
    s.cc.conn_seq_base = s.conn->conn_seq;
    rc = devui_conn_init(s.conn, &s.hal, &s.cc, &s.ev);
    if (rc != DEVUI_OK) {
        ESP_LOGE(TAG, "a conexão não iniciou (%d)", rc);
        s.running = false;
        return rc;
    }
    {
        devui_prefs_frame_t p; /* the preferences of the NVS (P83): the app has them, and the TZ, before any cloud */
        bool has = devui_conn_get_prefs(s.conn, &p);
        prefs_set(has ? &p : NULL);
        if (has) {
            tz_apply(p.posix_tz);
        }
    }
    s.reported_gen = s.opened_gen = s.gen;
    s.net_wait = s.ever_ready = s.close_pending = false;
    s.wdt_failed = false; /* each start tries the Task WDT again (wdt_follow) */
    taskENTER_CRITICAL(&s_lock);
    s.stop_owed = false; /* a start before the closer ended: its STOPPED is no longer owed */
    s.status = DEVUI_STATUS_CONNECTING;
    taskEXIT_CRITICAL(&s_lock);
    contract_attach(); /* published before the start: the first HELLO announces it */
    devui_conn_start(s.conn, s.first_reason);
    return DEVUI_OK;
}

static esp_err_t open_nvs(void);

/* The mark of the firmware's product (P89): the first 8 bytes of the SHA-256 of project_key ("" with none). The factory
 * reset keeps it, as the key: another product's firmware flashed after a reset is still another product's. */
#define DEVUI_ESP_PRODUCT_KEY "devui.pkey"

/* Every key of the SDK's NVS namespace except the identity key (unless new_key), the product's mark and the ones
 * devui_reset_keeps_key keeps: the clock floor (decision of
 * 14/10), the reset the cloud has not confirmed and the trust orders' "trust.*" (F2 T10.3: a reset neither undoes the
 * sequence nor moves the device back).
 * One key per pass, with the iterator released before the erase, so it never walks a page being changed; the
 * namespace holds a handful of keys, and the passes are capped. */
static esp_err_t erase_all_but_kept(bool new_key)
{
    int pass;
    for (pass = 0; pass < 64; pass++) {
        nvs_iterator_t it = NULL;
        nvs_entry_info_t info;
        bool found = false;
        esp_err_t r = nvs_entry_find_in_handle(s.nvs, NVS_TYPE_ANY, &it);
        while (r == ESP_OK) {
            if (nvs_entry_info(it, &info) == ESP_OK && !devui_reset_keeps_key(info.key) &&
                strcmp(info.key, DEVUI_ESP_PRODUCT_KEY) != 0 && (new_key || strcmp(info.key, "key") != 0)) {
                found = true;
                break;
            }
            r = nvs_entry_next(&it);
        }
        nvs_release_iterator(it);
        if (r != ESP_OK && r != ESP_ERR_NVS_NOT_FOUND) {
            return r;
        }
        if (!found) {
            return nvs_commit(s.nvs);
        }
        r = nvs_erase_key(s.nvs, info.key);
        if (r != ESP_OK) {
            return r;
        }
    }
    return ESP_FAIL;
}

static const devui_storage_t s_reset_storage = {.load = st_load, .store = st_store};

/* What devui_reset_begin has to know of this build: the factory identity outlives DEVUI_RESET_NEW_KEY too. */
#if CONFIG_DEVUI_FACTORY_ID
#define DEVUI_ESP_RESET_HOW DEVUI_RESET_FIXED_ID
#else
#define DEVUI_ESP_RESET_HOW 0u
#endif

/* The SDK's data (its NVS namespace: the server's window, the pairing base, the owner and its generation), and the key
 * only with DEVUI_RESET_NEW_KEY (devui_reset_begin): the identity outlives the reset (spec §6.4). The clock floor stays
 * in the NVS and in RAM too: a reset device still refuses a certificate that ended before it (decision of 14/10). */
static devui_err_t erase_data(devui_reset_t kind)
{
    esp_err_t r = erase_all_but_kept(kind == DEVUI_RESET_NEW_KEY);
    if (r == ESP_OK && devui_reset_end(&s_reset_storage) != DEVUI_OK) {
        r = ESP_FAIL; /* the next devui_start erases again (devui_reset_unfinished) */
    }
    memset(s.d, 0, sizeof s.d);
    memset(s.pub, 0, sizeof s.pub);
    if (r == ESP_OK) {
        prefs_set(NULL); /* the owner's preferences went with the NVS (P83): TZ back to the firmware's */
        tz_restore();
#if CONFIG_DEVUI_FACTORY_ID
        /* the factory key is not in this namespace (devui_id, or the eFuse): it stays, and the next devui_start
         * reads it again */
        ESP_LOGW(TAG, "reset de fábrica: dados do SDK apagados; a chave de fábrica fica (%s); o piso de relógio fica",
                 key_where());
#else
        ESP_LOGW(TAG, "reset de fábrica: %s; o piso de relógio fica",
                 kind == DEVUI_RESET_NEW_KEY ? "chave e dados do SDK apagados (identidade nova)"
                                             : "dados do SDK apagados; a identidade (device_id) fica");
#endif
        if (kind == DEVUI_RESET_OWED) {
            ESP_LOGW(TAG, "reset de fábrica: a nuvem confirma na próxima conexão; até lá ninguém abre a placa");
        }
        emit(DEVUI_EV_UNPAIRED, 0, 0, false, 0);
    }
    return r;
}

/* The erase of a factory reset with no SDK running (stopped, or never started) */
static devui_err_t erase_stopped(void)
{
    esp_err_t r = open_nvs();
    return r != ESP_OK ? r : erase_data(devui_reset_begin(&s_reset_storage, DEVUI_ESP_RESET_HOW));
}

/* A power cut in the middle of a factory reset (spec §6.4): it ends here, before the key is read. */
static esp_err_t reset_resume(void)
{
    devui_reset_t kind = devui_reset_unfinished(&s_reset_storage);
    if (kind == DEVUI_RESET_NONE) {
        return ESP_OK;
    }
    ESP_LOGW(TAG, "reset de fábrica interrompido: termina agora");
    return erase_data(kind);
}

static void product_mark(uint8_t out[8])
{
    uint8_t h[32];
    const char *pk = s.cfg.project_key != NULL ? s.cfg.project_key : "";
    (void)mbedtls_sha256((const unsigned char *)pk, strlen(pk), h, 0);
    memcpy(out, h, 8);
}

static void product_mark_store(void)
{
    uint8_t now[8];
    product_mark(now);
    if (!s.nvs_open || nvs_set_blob(s.nvs, DEVUI_ESP_PRODUCT_KEY, now, sizeof now) != ESP_OK ||
        nvs_commit(s.nvs) != ESP_OK) {
        ESP_LOGW(TAG, "a marca do produto do firmware não foi gravada");
    }
}

/* At devui_start (P89): no mark kept (a board new, or of an SDK of before) stores this firmware's, and nothing else;
 * the same, nothing; another, the reset when the connection opens (EV_PRODUCT_RESET), unless keep_on_product_change,
 * which takes the new mark as it is. */
static void product_check(void)
{
    uint8_t now[8], kept[8];
    size_t n = sizeof kept;
    esp_err_t r;
    s.product_reset = false;
    if (!s.nvs_open) {
        return;
    }
    product_mark(now);
    r = nvs_get_blob(s.nvs, DEVUI_ESP_PRODUCT_KEY, kept, &n);
    if (r != ESP_OK || n != sizeof kept) {
        product_mark_store();
        return;
    }
    if (memcmp(now, kept, sizeof now) == 0) {
        return;
    }
    if (s.cfg.keep_on_product_change) {
        ESP_LOGW(TAG, "firmware de outro produto (keep_on_product_change): identidade, dono e produto ficam");
        product_mark_store();
        return;
    }
    /* `devui units register` reads the second (tools/devui_units.py, OTHER_PRODUCT): that identity is about to go */
#if CONFIG_DEVUI_FACTORY_ID
    ESP_LOGW(TAG, "firmware de outro produto: assim que a conexão abrir, a placa sai da conta e do produto antigos; a "
                  "identidade de fábrica fica");
#else
    ESP_LOGW(TAG, "firmware de outro produto: reset de fábrica assim que a conexão abrir (a placa sai da conta e do "
                  "produto antigos, e só então a identidade é trocada)");
#endif
    s.product_reset = true;
}

/* The factory reset in the SDK's task (spec §6.4): UNPAIR if online, the close with 1000, and the erase only once that
 * close returned (or after DEVUI_ESP_CLOSE_WAIT_MS, if the closer is stuck). What it is (devui_reset_begin) goes to
 * the NVS before all of it, so a power cut anywhere here is finished by the next start. how: DEVUI_RESET_PRODUCT, or 0;
 * *kind says what it was. */
static uint8_t reset_how(uint8_t how)
{
    return (uint8_t)(how | DEVUI_ESP_RESET_HOW | (s.running && s.conn->owner_unknown ? DEVUI_RESET_UNKNOWN : 0u));
}

static devui_err_t reset_in_task(uint8_t how, devui_reset_t *kind)
{
    devui_err_t rc;
    s.reset_asked = false;
    s.resetting = true;
    *kind = devui_reset_begin(&s_reset_storage, reset_how(how));
#if CONFIG_DEVUI_LOCAL
    devui_esp_local_stop(); /* the tabs close before the password is erased with the rest */
#endif
    if (s.running) {
        bool sent;
        bool closing = s.cur != NULL;
        if (closing) {
            s.cur->notify = xTaskGetCurrentTaskHandle();
        }
        (void)ulTaskNotifyTake(pdTRUE, 0);
        why(DEVUI_OFFLINE_STOPPED, 0);
        sent = devui_conn_unpair(s.conn) == DEVUI_OK; /* t_close: the closer task closes with 1000 */
        db_stop(); /* the queue's NVS copy goes with the erase below (the old owner's records) */
        fetch_stop();
        if (s.cur != NULL) {
            drop_ws(0); /* between attempts the core closes nothing: the client goes all the same */
        }
        if (closing) {
            bool paused = wdt_pause(); /* a wait for the client's close, bounded */
            uint32_t done = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(DEVUI_ESP_CLOSE_WAIT_MS));
            wdt_resume(paused);
            if (done == 0) {
                ESP_LOGW(TAG, "reset de fábrica: o fechamento não confirmou em %d ms", DEVUI_ESP_CLOSE_WAIT_MS);
            }
        }
        ESP_LOGI(TAG, "reset de fábrica: %s", sent ? "UNPAIR enviado, conexão fechada com 1000" : "offline, sem UNPAIR");
        s.close_pending = false;
        s.reported_gen = s.gen;
        s.running = false;
        s.status = DEVUI_STATUS_STOPPED;
    }
    rc = erase_data(*kind);
    s.resetting = false;
    return rc;
}

/* devui_factory_reset inside a callback of the app (this task): the core is in the middle of what called it (the new
 * owner's generation is stored after OWNER_CHANGED returns; the queue of the database is being emptied), so the reset
 * waits for the callback to return. What it is goes to the NVS now: an app that restarts right after asking finds the
 * reset ended by the next devui_start (reset_resume). */
static devui_err_t reset_ask(void)
{
    if (!s.resetting && !s.reset_asked) {
        if (s.owner_event != 0u) { /* inside OWNER_CHANGED: the new owner is the one that ends, also after a restart */
            uint8_t g[4];
            devui_put_u32(g, s.owner_event);
            (void)s_reset_storage.store(s_reset_storage.ctx, DEVUI_STORE_OWNER_GEN_KEY, g, sizeof g);
        }
        (void)devui_reset_begin(&s_reset_storage, reset_how(0u));
        s.reset_asked = true;
    }
    return ESP_OK;
}

static void reset_turn(void)
{
    devui_reset_t kind;
    if (s.reset_asked) {
        (void)reset_in_task(0u, &kind);
    }
}

/* --- the simple database (P82, spec §13k; T17.3) ------------------------------------------------------------------ */

static void db_link(db_rec_t *r)
{
    r->prev = NULL;
    r->next = s.db_recs;
    if (s.db_recs != NULL) {
        s.db_recs->prev = r;
    }
    s.db_recs = r;
}

static void db_unlink(db_rec_t *r)
{
    if (r->prev != NULL) {
        r->prev->next = r->next;
    } else {
        s.db_recs = r->next;
    }
    if (r->next != NULL) {
        r->next->prev = r->prev;
    }
}

/* The core's callback of a request: its record goes free first, so the app's callback may ask again. A record of the
 * queue that an earlier boot kept has no callback in the core, so it never comes here. */
static void db_core_cb(void *ctx, const devui_conn_db_result_t *c)
{
    db_rec_t *rec = (db_rec_t *)ctx;
    void (*cb)(const devui_db_result_t *, void *) = rec->cb;
    void *app_ctx = rec->ctx;
    devui_db_result_t r = {0};
    db_unlink(rec);
    free(rec);
    r.status = c->status;
    r.result = c->result;
    r.answer = c->answer;
    r.len = c->len;
    r.retry_after_ms = c->retry_after_ms;
    r.error_code = c->error_code;
    r.queued = c->queued;
    if (cb != NULL) {
        cb(&r, app_ctx);
    }
}

/* The queue lets go (devui_stop, the factory reset): no callback for its records, theirs freed here, the NVS copy as
 * it is (the reset's erase takes it). After devui_conn_stop, which ended every other request with its callback. */
static void db_stop(void)
{
    devui_conn_db_queue_release(s.conn);
    while (s.db_recs != NULL) {
        db_rec_t *r = s.db_recs;
        db_unlink(r);
        free(r);
    }
    free(s.dbq_buf);
    s.dbq_buf = NULL;
}

/* --- the requests through the cloud (spec §13o) ------------------------------------------------------------------ */

static void fetch_unlink(fetch_rec_t *r)
{
    if (r->prev != NULL) {
        r->prev->next = r->next;
    } else {
        s.fetch_recs = r->next;
    }
    if (r->next != NULL) {
        r->next->prev = r->prev;
    }
}

/* The core's callback: the app's, with the record freed at the END first, so the app may ask again. */
static void fetch_core_cb(void *ctx, const devui_conn_fetch_ev_t *c)
{
    fetch_rec_t *rec = (fetch_rec_t *)ctx;
    void (*cb)(const devui_fetch_event_t *, void *) = rec->cb;
    void *app_ctx = rec->ctx;
    devui_fetch_event_t e = {0};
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
    if (c->kind == DEVUI_FETCH_EV_END) {
        fetch_unlink(rec);
        free(rec);
    }
    if (cb != NULL) {
        cb(&e, app_ctx);
    }
}

/* devui_stop: after devui_conn_stop, which ended every request with its END; what is left is freed. */
static void fetch_stop(void)
{
    while (s.fetch_recs != NULL) {
        fetch_rec_t *r = s.fetch_recs;
        fetch_unlink(r);
        free(r);
    }
}

/* An EV_FETCH in the SDK's task: into the core, which copies it into its send queue. */
static devui_err_t fetch_in_task(const fetch_call_t *d)
{
    devui_conn_fetch_header_t h[DEVUI_FETCH_HEADERS_N];
    devui_conn_fetch_req_t q = {0};
    fetch_rec_t *rec;
    uint8_t i;
    int rc;
    if (d->q->n_headers > DEVUI_FETCH_HEADERS_N || (d->q->n_headers > 0 && d->q->headers == NULL)) {
        return ESP_ERR_INVALID_ARG;
    }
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
    rec = (fetch_rec_t *)calloc(1, sizeof *rec);
    if (rec == NULL) {
        return ESP_ERR_NO_MEM;
    }
    rec->cb = d->cb;
    rec->ctx = d->ctx;
    rec->next = s.fetch_recs;
    if (s.fetch_recs != NULL) {
        s.fetch_recs->prev = rec;
    }
    s.fetch_recs = rec;
    rc = devui_conn_fetch(s.conn, &q, fetch_core_cb, rec);
    if (rc != DEVUI_OK) {
        fetch_unlink(rec);
        free(rec);
    }
    switch (rc) {
    case DEVUI_OK: return ESP_OK;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_TOO_LARGE: return ESP_ERR_INVALID_SIZE;
    case DEVUI_ERR_UNSUPPORTED: return DEVUI_ERR_FETCH_OFF;
    case DEVUI_ERR_FETCH_SLOTS:
    case DEVUI_ERR_FETCH_BUCKET: return DEVUI_ERR_FETCH_LIMIT;
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    default: return ESP_ERR_INVALID_STATE;
    }
}

/* An EV_DB in the SDK's task: into the core, with its answer to the app at once. */
static devui_err_t db_in_task(const db_call_t *d)
{
    db_rec_t *rec;
    int n = devui_db_compose(NULL, 0, &d->q), rc;
    bool fits;
    if (n < 0) {
        return n == DEVUI_ERR_INVALID ? ESP_ERR_INVALID_ARG : ESP_ERR_INVALID_SIZE;
    }
    /* a request that goes now leaves the room the app's sends queued before it were promised (tx_pending); a queued
     * insert waits in its own room */
    taskENTER_CRITICAL(&s_lock);
    fits = s.tx_pending + s.conn->txq_len + DEVUI_CONN_TXQ_HDR + 3u + (size_t)n <= DEVUI_CONN_TXQ;
    taskEXIT_CRITICAL(&s_lock);
    if (!fits && !(s.dbq_buf != NULL && strcmp(d->q.op, "insert") == 0) && s.status == DEVUI_STATUS_ONLINE) {
        return ESP_ERR_NO_MEM;
    }
    rec = (db_rec_t *)calloc(1, sizeof *rec);
    if (rec == NULL) {
        return ESP_ERR_NO_MEM;
    }
    rec->cb = d->cb;
    rec->ctx = d->ctx;
    db_link(rec);
    rc = devui_conn_db(s.conn, &d->q, db_core_cb, rec);
    if (rc != DEVUI_OK) {
        db_unlink(rec);
        free(rec);
    }
    switch (rc) {
    case DEVUI_OK: return ESP_OK;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_TOO_LARGE: return ESP_ERR_INVALID_SIZE;
    case DEVUI_ERR_DB_SLOTS: return DEVUI_ERR_DB_LIMIT;
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    case DEVUI_ERR: return ESP_FAIL; /* the NVS did not keep a queued insert */
    default: return ESP_ERR_INVALID_STATE; /* offline, stopping, or no RNG for the op_id */
    }
}

/* An EV_DB_QUEUE in the SDK's task: the queue goes off (its records' callbacks, indisponivel), and on again in a new
 * room of the heap. */
static devui_err_t db_queue_in_task(const db_queue_call_t *d)
{
    devui_db_queue_t q = {0};
    uint8_t *buf = NULL;
    int rc;
    if (d->where != DEVUI_DB_QUEUE_OFF) {
        buf = (uint8_t *)malloc(d->max_bytes);
        if (buf == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (devui_conn_db_queue(s.conn, NULL) != DEVUI_OK) {
        free(buf); /* from a callback of the queue going off: its room is still in use */
        return ESP_ERR_INVALID_STATE;
    }
    free(s.dbq_buf);
    s.dbq_buf = NULL;
    if (buf == NULL) {
        return ESP_OK;
    }
    q.buf = buf;
    q.size = d->max_bytes;
    q.max_records = d->max_records;
    q.persist = d->where == DEVUI_DB_QUEUE_FLASH;
    rc = devui_conn_db_queue(s.conn, &q);
    if (rc != DEVUI_OK) {
        free(buf);
        return rc == DEVUI_ERR_TOO_LARGE ? ESP_ERR_INVALID_SIZE : ESP_ERR_INVALID_ARG; /* the NVS's copy as it is */
    }
    s.dbq_buf = buf;
    return ESP_OK;
}

/* The app's calls that run in the SDK's task, which owns the core. */
/* A block out of the app's records (P95, "buffer": "app") */
static devui_err_t give_in_task(const give_call_t *g)
{
    switch (devui_conn_contract_give(s.conn, g->id, g->records, g->len, g->used)) {
    case DEVUI_CONTRACT_GIVE_BUILT:
    case DEVUI_CONTRACT_GIVE_END: return ESP_OK;
    case DEVUI_CONTRACT_GIVE_BAD: return ESP_ERR_INVALID_ARG;
    default: return ESP_ERR_INVALID_STATE;
    }
}

static devui_err_t run_call(uint8_t kind, const uint8_t *obj, size_t len)
{
    int rc;
    if (kind == EV_RESET) {
        devui_reset_t what;
        return reset_in_task(0u, &what);
    }
    if (!s.running) {
        return ESP_ERR_INVALID_STATE;
    }
#if CONFIG_DEVUI_LOCAL
    if (kind == EV_LOCAL_START) {
        devui_esp_local_cfg_t lc = {.hal = &s.hal, .bundle = s.cc.bundle, .bundle_size = s.cc.bundle_size,
                                    .bundle_hash = s.cc.bundle != NULL ? s.conn->bundle_hash : NULL,
                                    .tabs = CONFIG_DEVUI_LOCAL_TABS, .max_rx_frame = DEVUI_ESP_MAX_FRAME,
                                    .max_rx_msg = DEVUI_ESP_MAX_MSG, .max_tx_msg = s.conn->cfg.max_tx_msg};
        return devui_esp_local_start(&lc);
    }
    if (kind == EV_LOCAL_RENEW) {
        return devui_esp_local_renew();
    }
#endif
    if (kind == EV_PAIR_CONFIRM) {
        return devui_conn_pair_confirm(s.conn) > 0 ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
#if CONFIG_DEVUI_VAULT
    if (kind == EV_VAULT_TEXT) {
        return devui_conn_vault_psk_text(s.conn, (char *)(uintptr_t)obj) == DEVUI_OK ? ESP_OK
                                                                                           : ESP_ERR_INVALID_STATE;
    }
    if (kind == EV_VAULT_ENROLL) {
        return devui_conn_vault_enroll(s.conn, len != 0) == DEVUI_OK ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    if (kind == EV_VAULT_RESET) {
        rc = devui_conn_vault_reset(s.conn, len != 0);
        return rc == DEVUI_OK ? ESP_OK : rc == DEVUI_ERR_STATE || rc == DEVUI_ERR_NO_ENTROPY ? ESP_ERR_INVALID_STATE
                                                                                             : ESP_FAIL;
    }
#endif
    if (kind == EV_TRUST_LOCAL) {
        rc = devui_conn_trust_order(s.conn, obj, len);
        if (rc < 0) {
            return ESP_ERR_INVALID_STATE; /* a build with no order keys */
        }
        if (rc != DEVUI_ORDER_OK) {
            ESP_LOGW(TAG, "ordem local recusada: %s", devui_order_reason_name((devui_order_reason_t)rc));
            return ESP_ERR_INVALID_ARG;
        }
        ESP_LOGI(TAG, "ordem local aceita");
        return ESP_OK;
    }
    if (kind == EV_DB) {
        return db_in_task((const db_call_t *)(const void *)obj);
    }
    if (kind == EV_FETCH) {
        return fetch_in_task((const fetch_call_t *)(const void *)obj);
    }
    if (kind == EV_HISTORY_GIVE) {
        return give_in_task((const give_call_t *)(const void *)obj);
    }
    if (kind == EV_TEST_PREFS) { /* queued only by the test hook */
#if CONFIG_DEVUI_TEST_HOOKS
        return devui_conn_prefs_take(s.conn, obj, len) == DEVUI_OK ? ESP_OK : ESP_ERR_INVALID_ARG;
#else
        return ESP_ERR_NOT_SUPPORTED;
#endif
    }
    if (kind == EV_DB_QUEUE) {
        return db_queue_in_task((const db_queue_call_t *)(const void *)obj);
    }
    if (kind == EV_JOB) {
        const job_call_t *job = (const job_call_t *)(const void *)obj;
        return job->run(job);
    }
    if (kind == EV_AUDIT) {
        /* the device's own clock goes with the event only when it is valid: at or above the floor (scope §6.5); the
         * cloud keeps it apart, and the event's time is the cloud's (spec §13c) */
        struct timeval tv;
        uint64_t device_ms = 0;
        gettimeofday(&tv, NULL);
        if ((int64_t)tv.tv_sec >= s.clock_floor && tv.tv_sec > 0) {
            device_ms = (uint64_t)tv.tv_sec * 1000u + (uint64_t)(tv.tv_usec / 1000);
        }
        rc = devui_conn_audit(s.conn, (const char *)obj, len, device_ms);
        switch (rc) {
        case DEVUI_OK: return ESP_OK;
        case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
        case DEVUI_ERR_UNSUPPORTED: return ESP_ERR_NOT_SUPPORTED;
        case DEVUI_ERR_QUOTA: return DEVUI_ERR_OVER_QUOTA;
        case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
        default: return ESP_ERR_INVALID_STATE; /* offline, in the limbo, or the transport failed (the core closes) */
        }
    }
    if (s_pair_asked) {
        s_pair_asked = false; /* once: the next call is for a new code */
        if (s.conn->pair_active) {
            return ESP_OK;
        }
    }
    rc = devui_conn_pair_begin(s.conn);
    return rc == DEVUI_OK ? ESP_OK : rc == DEVUI_ERR_OWNED ? DEVUI_ERR_HAS_OWNER : ESP_ERR_INVALID_STATE;
}

/* conn: for EV_REPLY, the connection of its request (app_ev_t); 0 for the rest */
/* --- devui_call (F3 B18 stage 4, spec §13f) --------------------------------------------------------------------- */

/* Tells the app what a call gave, once, in the SDK's task, and frees its place among the DEVUI_CALL_MAX. */
static void call_tell(void (*cb)(const devui_call_result_t *r, void *ctx), void *ctx, const devui_conn_call_result_t *c)
{
    devui_call_result_t r = {0};
    taskENTER_CRITICAL(&s_lock);
    s.calls_out--;
    taskEXIT_CRITICAL(&s_lock);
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

/* The core's callback of a call: its record goes free first, so the app's callback may call again. */
static void call_core_cb(void *ctx, const devui_conn_call_result_t *r)
{
    call_rec_t *rec = (call_rec_t *)ctx;
    void (*cb)(const devui_call_result_t *, void *) = rec->cb;
    void *app_ctx = rec->ctx;
    rec->used = false;
    rec->cb = NULL;
    rec->ctx = NULL;
    call_tell(cb, app_ctx, r);
}

/* An EV_CALL in the SDK's task: into the core, behind what the app queued before it. The app heard ESP_OK, so a call
 * the core does not take (the connection ended meanwhile, the SDK stopped) is told as not sent, never dropped. */
static void call_in_task(const call_req_t *q, size_t len)
{
    devui_conn_call_result_t not_sent = {.status = DEVUI_CALL_STATUS_NOT_SENT};
    size_t i;
    int rc = DEVUI_ERR_STATE;
    if (s.running) {
        for (i = 0; i < DEVUI_CALL_MAX; i++) {
            if (!s.call_recs[i].used) {
                s.call_recs[i].used = true;
                s.call_recs[i].cb = q->cb;
                s.call_recs[i].ctx = q->ctx;
                rc = devui_conn_call(s.conn, q->alias, q->alias_len, q->data, len, q->timeout_ms, call_core_cb,
                                     &s.call_recs[i]);
                if (rc != DEVUI_OK) {
                    s.call_recs[i].used = false;
                }
                break;
            }
        }
    }
    /* after the core took it: meanwhile it counts twice, never zero times */
    taskENTER_CRITICAL(&s_lock);
    s.tx_pending -= call_need(q->alias_len, len);
    taskEXIT_CRITICAL(&s_lock);
    if (rc != DEVUI_OK) {
        if (s.running) {
            ESP_LOGW(TAG, "chamada a %.*s não saiu (%d)", (int)q->alias_len, q->alias, rc);
        }
        call_tell(q->cb, q->ctx, &not_sent);
    }
}

devui_err_t devui_call(const char *alias, const void *data, size_t len, uint32_t timeout_ms,
                       void (*cb)(const devui_call_result_t *r, void *ctx), void *ctx)
{
    app_ev_t a = {.e = {.kind = EV_CALL}};
    size_t n = alias == NULL ? 0u : strnlen(alias, DEVUI_CALL_ALIAS_MAX + 1u), need;
    call_req_t *q;
    devui_err_t rc = ESP_OK;
    if (!devui_call_alias_ok((const uint8_t *)alias, n) || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    need = call_need(n, len);
    if (len > DEVUI_CALL_MAX_LEN || need > DEVUI_CONN_TXQ) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (s.status != DEVUI_STATUS_ONLINE) {
        return ESP_ERR_INVALID_STATE;
    }
    taskENTER_CRITICAL(&s_lock);
    if (s.calls_out >= DEVUI_CALL_MAX) {
        rc = ESP_ERR_NO_MEM; /* one's callback frees one */
    } else if (s.tx_pending + s.conn->txq_len + need > DEVUI_CONN_TXQ) {
        s.tx_refused = need > s.tx_refused ? need : s.tx_refused;
        rc = ESP_ERR_NO_MEM;
    } else if (!TEST(no_quota) && !devui_quota_take(&s.quota, (uint64_t)(esp_timer_get_time() / 1000), len)) {
        rc = DEVUI_ERR_OVER_QUOTA;
    } else {
        s.tx_pending += need;
        s.calls_out++;
    }
    taskEXIT_CRITICAL(&s_lock);
    if (rc != ESP_OK) {
        return rc;
    }
    q = (call_req_t *)app_alloc(sizeof *q + (len > 0 ? len : 1u));
    if (q != NULL) {
        q->cb = cb;
        q->ctx = ctx;
        q->timeout_ms = timeout_ms;
        q->alias_len = (uint8_t)n;
        memcpy(q->alias, alias, n);
        if (len > 0) {
            memcpy(q->data, data, len);
        }
        a.e.buf = (uint8_t *)q;
        a.e.len = len;
        if (xQueueSend(s.q_app, &a, 0) == pdTRUE) {
            return ESP_OK;
        }
        free(q); /* the app's queue is full */
    }
    taskENTER_CRITICAL(&s_lock);
    s.tx_pending -= need;
    s.calls_out--;
    s.tx_refused = need > s.tx_refused ? need : s.tx_refused;
    taskEXIT_CRITICAL(&s_lock);
    return ESP_ERR_NO_MEM;
}

/* A devui_session_close in the SDK's task: the app was told ESP_OK and forgot the session, so a close that does not
 * fit behind what the transport holds is owed, tried again at each turn (close_owed_retry), never lost: the session
 * would stay open in the cloud and in the core, its slot taken, until the cloud closed it. */
static void session_close_now(uint16_t session, uint16_t reason, uint32_t conn)
{
    size_t i, free_i = DEVUI_ESP_SESSIONS;
    int rc = devui_conn_session_close(s.conn, session, reason);
    if (rc != DEVUI_ERR_QUEUE_FULL) {
        if (rc != DEVUI_OK && rc != DEVUI_ERR_NOT_OPEN) { /* closed by the cloud meanwhile: nothing to do */
            ESP_LOGW(TAG, "fechamento da sessão %u recusado pela conexão (%d)", session, rc);
        }
        return;
    }
    for (i = 0; i < DEVUI_ESP_SESSIONS; i++) {
        if (s.close_owed[i].session == session && s.close_owed[i].conn == conn) {
            return; /* owed already */
        }
        if (free_i == DEVUI_ESP_SESSIONS && s.close_owed[i].session == 0) {
            free_i = i;
        }
    }
    if (free_i == DEVUI_ESP_SESSIONS) { /* never: at most DEVUI_ESP_SESSIONS sessions are open */
        ESP_LOGW(TAG, "fechamento da sessão %u perdido: a saída está cheia", session);
        return;
    }
    s.close_owed[free_i].session = session;
    s.close_owed[free_i].reason = reason;
    s.close_owed[free_i].conn = conn;
}

static void close_owed_retry(void)
{
    size_t i;
    for (i = 0; i < DEVUI_ESP_SESSIONS; i++) {
        uint16_t session = s.close_owed[i].session;
        if (session == 0) {
            continue;
        }
        s.close_owed[i].session = 0;
        if (s.close_owed[i].conn == s.conn->conn_seq) { /* another connection: it ended, and the session with it */
            session_close_now(session, s.close_owed[i].reason, s.close_owed[i].conn);
        }
    }
}

static void handle(ev_t *e, uint32_t conn)
{
    bool current = e->gen == s.gen && s.cur != NULL;
    switch (e->kind) {
    case EV_OPEN:
        if (current) {
            on_open_transport();
#if CONFIG_DEVUI_TEST_HOOKS
            diag_on_open();
#endif
            s.opened_gen = s.gen;
            s.net_wait = false; /* the server was reached: from here on, waits are the server's */
            devui_conn_on_open(s.conn);
        }
        break;
    case EV_MSG:
        if (current) {
            devui_conn_on_message(s.conn, e->buf, e->len);
        }
        break;
    case EV_OVERSIZE:
    case EV_TEXT:
        if (current) {
            t_close(NULL, e->kind == EV_TEXT ? DEVUI_CODE_UNSUPPORTED_DATA : DEVUI_CODE_TOO_LARGE);
        }
        break;
    case EV_CLOSED:
        if (e->gen == s.gen) {
            ESP_LOGI(TAG, "conexão fechada, código %u", e->code);
            why(devui_why_of_close(e->code), e->code);
            drop_ws(0);
            report_closed(e->code);
            /* a new IP kills the sockets of the old one (lwIP), and its event comes before the drop it causes: that
             * drop is the network's, so the wait is cut short as for an IP coming back (T7.9) */
            if (e->code == 0 && s.running && s.ever_ready && s.conn->state == DEVUI_CONN_WAIT_RETRY &&
                esp_timer_get_time() / 1000 - s.ip_at_ms < 3000) {
                devui_conn_start(s.conn, DEVUI_START_WIFI_BACK);
            }
        }
        break;
    case EV_SEND:
    case EV_REPLY:
        if (s.running) {
            int rc = e->kind == EV_SEND ? devui_conn_send(s.conn, e->code, e->flags, e->buf, e->len)
                                        : devui_conn_reply(s.conn, conn, e->code, e->gen, e->flags, e->buf, e->len);
#if CONFIG_DEVUI_LOCAL
            if (e->kind == EV_SEND && e->code == DEVUI_ALL) {
                (void)devui_esp_local_send(DEVUI_ALL, e->flags, e->buf, e->len); /* DEVUI_ALL: the local tabs too */
            }
#endif
            /* the room was checked in devui_send: here only a connection that ended meanwhile (D8: at most once);
             * a reply whose request's connection ended after devui_reply took it is dropped by the core, unsent */
            if (rc == DEVUI_ERR_STALE) {
                ESP_LOGW(TAG, "resposta descartada: o pedido era da conexão %lu, que acabou", (unsigned long)conn);
            } else if (rc != DEVUI_OK) {
                ESP_LOGW(TAG, "envio recusado pela conexão (%u B, %d)", (unsigned)e->len, rc);
            }
        }
        /* after the core took it: meanwhile it counts twice, never zero times */
        taskENTER_CRITICAL(&s_lock);
        s.tx_pending -= e->len + DEVUI_CONN_TXQ_HDR + VAULT_EXTRA(s.cfg.vault);
        taskEXIT_CRITICAL(&s_lock);
        break;
    case EV_CALL:
        call_in_task((const call_req_t *)e->buf, e->len);
        break;
#if CONFIG_DEVUI_LOCAL
    case EV_LOCAL_SEND: {
        int rc = devui_esp_local_send(e->code, e->flags, e->buf, e->len);
        if (rc != DEVUI_OK && rc != DEVUI_LOCAL_ERR_NOT_OPEN) { /* closed meanwhile: dropped, as any (D8) */
            ESP_LOGW(TAG, "envio local recusado (%u B, %d)", (unsigned)e->len, rc);
        }
        break;
    }
    case EV_LOCAL_REPLY:
        if (devui_esp_local_reply(e->code, conn, e->gen, e->flags, e->buf, e->len) == DEVUI_LOCAL_ERR_STALE) {
            ESP_LOGW(TAG, "resposta local descartada: a aba do pedido fechou");
        }
        break;
    case EV_LOCAL_CLOSE:
        if (devui_esp_local_close(e->code, (uint16_t)e->gen) == DEVUI_OK) {
            devui_conn_contract_local(s.conn, false); /* this close tells no event */
            devui_conn_contract_local_session(s.conn, e->code, false, NULL);
        }
        break;
#endif
    case EV_SESSION_CLOSE:
        /* in the queue's order, behind what the app queued before it; only on the connection it was asked on (the cloud
         * may number a session of the next one the same) */
        if (s.running && conn != 0 && conn == s.conn->conn_seq) {
            session_close_now(e->code, (uint16_t)e->gen, conn);
        }
        break;
    case EV_IP:
        s.ip_at_ms = esp_timer_get_time() / 1000;
        /* an IP came back: only a wait that came from the network is cut short, never the fleet's window or a wait
         * the server asked for (clone, revocation, RETRY_AFTER_MS; scope §6.9). Before the first connection, the
         * draw is the boot's again, inside the whole window. The attempts that failed without a network leave the
         * count of failures as it was: a board that waited minutes for its first network (set up from a phone) met
         * it with a backoff grown to tens of seconds (tools/placa-com-tela, 18/12/2026). */
        if (s.running && s.net_wait) {
            s.net_wait = false;
            devui_conn_network_back(s.conn, s.ever_ready ? DEVUI_START_WIFI_BACK : s.first_reason, s.net_base);
        }
        break;
    case EV_WAKE:
        break;
    case EV_LINK_DOWN: /* the Wi-Fi fell: the socket is dead, do not wait for the pong timeout */
        if (s.cur != NULL) {
            why(DEVUI_OFFLINE_NETWORK, 0);
            drop_ws(0);
            s.opened_gen = 0;
            report_closed(0);
        }
        net_wait_on();
        break;
    case EV_START:
        (void)start_conn(); /* refused: the core logged why, and the SDK stays stopped */
        break;
    case EV_PRODUCT_RESET:
        if (s.product_reset && s.running) {
            devui_reset_t kind;
            s.product_reset = false;
            ESP_LOGW(TAG, "firmware de outro produto: reset de fábrica (UNPAIR assinado)");
            /* with an owner, only its data go: the key, and the old mark, stay until the cloud says it has no owner
             * (the next connection, at READY), so a notice lost is told again. Then this runs again, and the key goes */
            if (reset_in_task(DEVUI_RESET_PRODUCT, &kind) == ESP_OK) {
                if (kind == DEVUI_RESET_NEW_KEY) {
                    product_mark_store(); /* after the erase: the mark of the firmware that runs */
                }
                ESP_LOGW(TAG, "firmware de outro produto: reiniciando %s",
                         kind != DEVUI_RESET_NEW_KEY ? "para confirmar a saída da conta antiga"
                         : DEVUI_ESP_RESET_HOW != 0u ? "sem dono; a identidade de fábrica fica"
                                                     : "com identidade nova");
                esp_restart();
            }
            ESP_LOGE(TAG, "firmware de outro produto: o reset falhou; tenta de novo no próximo boot");
        }
        break;
    case EV_PAIR_ASK: /* with an owner the core refuses, and there is no code */
        if (s.running && !s.conn->pair_active) {
            s_pair_asked = devui_conn_pair_begin(s.conn) == DEVUI_OK;
        }
        break;
    case EV_PAIR_BEGIN:
    case EV_PAIR_CONFIRM:
    case EV_RESET:
#if CONFIG_DEVUI_LOCAL
    case EV_LOCAL_START: /* devui_local, devui_local_renew: calls too (test of 31/10; tests/test_port_events.py) */
    case EV_LOCAL_RENEW:
#endif
    case EV_TRUST_LOCAL:
    case EV_AUDIT:
    case EV_JOB:
    case EV_DB:
    case EV_DB_QUEUE:
    case EV_FETCH:
    case EV_HISTORY_GIVE:
    case EV_VAULT_TEXT:
    case EV_VAULT_RESET:
    case EV_VAULT_ENROLL:
    case EV_TEST_PREFS:
        s.call_rc = run_call(e->kind, s.call_obj, s.call_len);
        xSemaphoreGive(s.call_done);
        break;
    case EV_STOP:
#if CONFIG_DEVUI_LOCAL
        devui_esp_local_stop(); /* devui_stop ends the local mode too; a devui_start then a devui_local bring it back */
#endif
        if (s.running) {
            why(DEVUI_OFFLINE_STOPPED, 0);
            devui_conn_stop(s.conn);
            db_stop(); /* after the requests ended with indisponivel; the queue's NVS copy stays */
            fetch_stop();
            drop_ws(0);
            s.close_pending = false;
            s.reported_gen = s.gen;
            taskENTER_CRITICAL(&s_lock);
            s.running = false;
            /* STOPPED once the client's memory is back (closer_done), or now when no closer is left, or past
             * DEVUI_ESP_STOP_WAIT_MAX_MS (stop_owed_check) */
            if (devui_esp_stop_due(s.closers, 0)) {
                s.status = DEVUI_STATUS_STOPPED;
            } else {
                s.stop_owed = true;
                s.stop_at = esp_timer_get_time();
            }
            taskEXIT_CRITICAL(&s_lock);
        }
        break;
    default:
        break;
    }
    if (e->kind == EV_MSG) { /* of a connection that ended too */
        devui_esp_msg_free(e->buf, e->len);
    } else {
        free(e->buf);
    }
    wdt_feed(); /* one event done: the next one starts the watchdog's time again */
}

/* A connection silent for too long: the cloud or the network stopped answering, or the WebSocket task is stuck (T4.5).
 * The core reconnects and the product keeps running; the client is destroyed apart (drop_silent). In the first
 * case its memory comes back (measured on the ESP32 on 30/12/2026, within about a second; until 1.32.2 the client was
 * abandoned, and each time cost ~6 KB until the restart). With a task stuck for good, its memory and the closer's stay
 * lost, and each devui_stop after it takes the whole DEVUI_ESP_STOP_WAIT_MAX_MS to tell STOPPED. */
static void watch_ws(void)
{
    int64_t now = esp_timer_get_time() / 1000;
    if (s.cur == NULL || now - s.last_event_ms < (int64_t)s.silence_ms) {
        return;
    }
    ESP_LOGW(TAG, "a task do WebSocket não dá sinal há %lld ms: conexão abandonada", (long long)(now - s.last_event_ms));
    why(DEVUI_OFFLINE_SILENT, 0);
    drop_silent();
    report_closed(0);
}

#if CONFIG_DEVUI_TEST_HOOKS
void devui_test_stall_ws(void)
{
    s.stall_gen = s.gen;
}
#endif

/* What the app had queued when this begins, never more than the queue holds: an app that sends without a pause fills it again
 * behind each message, and must not hold the task. The rest goes at the next one, in the same order. */
static void drain_app(void)
{
    app_ev_t a;
    bool ready;
    UBaseType_t n = uxQueueMessagesWaiting(s.q_app);
    reset_turn(); /* asked by a callback of the network event just handled */
    while (n-- > 0 && xQueueReceive(s.q_app, &a, 0) == pdTRUE) {
        handle(&a.e, a.conn);
        reset_turn();
    }
    /* the core's queue only shrinks in this task, so this is where room comes back (F1 T2.1) */
    taskENTER_CRITICAL(&s_lock);
    ready = s.tx_refused != 0 && s.tx_pending + s.conn->txq_len + s.tx_refused <= DEVUI_CONN_TXQ;
    if (ready) {
        s.tx_refused = 0;
    }
    taskEXIT_CRITICAL(&s_lock);
    if (ready) {
        emit(DEVUI_EV_TX_READY, 0, 0, false, 0);
    }
}

/* The task never ends: devui_stop leaves it idle and devui_start wakes it, so its static stack and TCB are never
 * handed to a new task while FreeRTOS still holds the old ones. */
static void task(void *arg)
{
    ev_t e;
    int n;
    const void *stack = pxTaskGetStackStart(NULL);
    (void)arg;
    /* scope §17: a stack born late on the P4 landed in the LP-SRAM, a task 3 to 10 times slower (devui_start refuses
     * a stack out of the DRAM); a measurement of time starts by this line */
    ESP_LOGI(TAG, "pilha da task do SDK em %s (%p, %u B)", mem_name(stack), stack, (unsigned)DEVUI_ESP_STACK);
    for (;;) {
        wdt_follow();
        /* the network first, as much as is waiting (bounded, in number and in time: with an app that sends without a pause,
         * each event brings a queue of sends behind it): one event per turn let 40 msg/s overflow the queue on the test
         * setup (13/10); then the app's sends. With some left from the last turn, no wait */
        if (xQueueReceive(s.q_net, &e, uxQueueMessagesWaiting(s.q_app) > 0 ? 0 : pdMS_TO_TICKS(20)) == pdTRUE) {
            int64_t end = esp_timer_get_time() + DEVUI_ESP_NET_TURN_MS * 1000;
            handle(&e, 0);
            drain_app(); /* each message may make the app send: its queue (16) must not fill behind a burst */
            for (n = 0; n < (int)DEVUI_ESP_NET_QUEUE && esp_timer_get_time() < end &&
                        xQueueReceive(s.q_net, &e, 0) == pdTRUE; n++) {
                handle(&e, 0);
                drain_app();
            }
        }
        drain_app();
        silent_turn(); /* after a devui_stop too: the STOPPED it owes waits for them */
        stop_owed_check();
        if (s.running) {
            if (s.lost_gen != 0 && s.lost_gen == s.gen && s.cur != NULL) {
                ESP_LOGW(TAG, "um evento da rede não coube na fila: conexão refeita");
                t_close(NULL, DEVUI_CODE_GOING_AWAY);
            }
            watch_ws();
#if CONFIG_DEVUI_LOCAL
            devui_esp_local_turn(); /* the tabs' events: their callbacks in this task, as the cloud's */
#endif
            net_hold_turn();
            contract_attach();
            if (s_want_owed != NULL) {
                s_want_owed();
            }
            devui_conn_tick(s.conn);
            close_owed_retry(); /* after the tick, which gives the transport what it held */
            if (s.close_pending) {
                s.close_pending = false;
                report_closed(0);
            }
        }
        reset_turn(); /* or by one of the tick's */
        restart_turn();
#if CONFIG_DEVUI_TEST_HOOKS
        if (test.cb_pump > 0 && s.running) { /* item 13 (c, d): calls of the message callback with no page */
            static const uint8_t pump[] = "devui-test-pump";
            devui_msg_t m = {.session = 0, .data = pump, .len = sizeof pump - 1};
            for (n = 0; n < (int)test.cb_pump; n++) {
                deliver(&m);
            }
        }
        if (test.stall_task && s.status == DEVUI_STATUS_ONLINE) {
            ESP_LOGW(TAG, "gancho de teste: a task do SDK parou de propósito (stall_task), %s do Task WDT",
                     s.wdt_on ? "dentro" : "fora");
            for (;;) {
                vTaskDelay(portMAX_DELAY);
            }
        }
#endif
        wdt_feed();
    }
}

static void on_net(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    ev_t e = {0};
    (void)arg;
    (void)data;
    if (TEST(ignore_net) && s.ever_ready) {
        return; /* control of T7.9: only the keepalive tells a dead connection */
    }
    if (base == IP_EVENT) {
        e.kind = EV_IP;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        e.kind = EV_LINK_DOWN;
    } else {
        return;
    }
    post(&e);
}

/* devui_wifi's hold (devui_esp_net.h): written by its task, read here, in the SDK's task, before each tick */
void devui_esp_net_hold(bool hold)
{
    if (hold) {
        uint32_t until = (uint32_t)(esp_timer_get_time() / 1000) + DEVUI_ESP_NET_HOLD_MAX_MS;
        s.hold_until = until != 0 ? until : 1;
        s.hold_release = false;
    } else if (s.hold_until != 0) {
        s.hold_until = 0;
        s.hold_release = true;
    }
}

static void net_hold_turn(void)
{
    uint32_t until = s.hold_until;
    uint64_t now = (uint64_t)(esp_timer_get_time() / 1000);
    if (until != 0) {
        if ((int32_t)((uint32_t)now - until) < 0) {
            devui_conn_postpone(s.conn, now + 250); /* checked again in a quarter second */
        } else {
            s.hold_until = 0; /* never released: let go anyway (DEVUI_ESP_NET_HOLD_MAX_MS) */
        }
    }
    if (s.hold_release) {
        s.hold_release = false;
        if (s.conn->state == DEVUI_CONN_WAIT_RETRY) {
            /* the memory is there now: U[0, 2 s], but not before 1.5 s, since the radio leaving the access point's mode
             * holds the link for a moment (a TCP opened 1 s after it timed out, 18/12/2026) */
            devui_conn_start(s.conn, DEVUI_START_WIFI_BACK);
            devui_conn_postpone(s.conn, now + DEVUI_ESP_NET_SETTLE_MS);
        }
    }
}

/* --- public API ------------------------------------------------------------------------------------------------------ */

static devui_start_reason_t start_reason(void)
{
    esp_reset_reason_t r = esp_reset_reason();
    return r == ESP_RST_POWERON || r == ESP_RST_BROWNOUT ? DEVUI_START_POWER_ON : DEVUI_START_DELIBERATE;
}

#if CONFIG_DEVUI_TEST_HOOKS
/* The hooks of a test, as strings in the namespace devui_test of the default NVS partition (never the key's own):
 * written by the example's serial command, read again at each devui_start. Each hook set is logged, so a log never
 * hides a test firmware's behaviour. */
static void test_hooks_load(void)
{
    static const char *const names[] = {"no_quota", "fixed_ping", "ignore_net", "sign_delay", "measure", "proto10",
                                        "send_wait", "tx_diag", "loss", "send_in_lock", "floor_any",
                                        "wdt_no_pause", "stall_task", "stack_late", "cb_nolock", "cb_pump",
                                        "cb_cost", "order_wait", "order_cont"};
    nvs_handle_t h;
    char v[16];
    memset(&test, 0, sizeof test);
    ESP_LOGW(TAG, "ganchos de teste compilados (CONFIG_DEVUI_TEST_HOOKS): firmware só para teste");
    if (nvs_open("devui_test", NVS_READONLY, &h) != ESP_OK) {
        return; /* nothing written yet */
    }
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        size_t len = sizeof v;
        long n;
        if (nvs_get_str(h, names[i], v, &len) != ESP_OK) {
            continue;
        }
        n = strtol(v, NULL, 10);
        switch (i) {
        case 0: test.no_quota = n != 0; break;
        case 1: test.fixed_ping = n != 0; break;
        case 2: test.ignore_net = n != 0; break;
        case 3: test.sign_delay_ms = n > 0 && n < 10000 ? (uint32_t)n : 0; break;
        case 4: test.measure = n != 0; break;
        case 5: test.proto10 = n != 0; break;
        case 6: test.send_wait_ms = n >= 100 && n <= 60000 ? (uint32_t)n : 0; break;
        case 7: test.tx_diag = n != 0; break;
        case 8: test.loss_pm = n > 0 && n < 1000 ? (uint32_t)n : 0; break;
        case 9: test.send_in_lock = n != 0; break;
        case 10: test.floor_any = n != 0; break;
        case 11: test.wdt_no_pause = n != 0; break;
        case 12: test.stall_task = n != 0; break;
        case 13: test.stack_late = n != 0; break;
        case 14: test.cb_nolock = n != 0; break;
        case 15: test.cb_pump = n > 0 && n <= 100 ? (uint32_t)n : 0; break;
        case 16: test.cb_cost = n != 0; break;
        case 17: test.order_wait_s = n > 0 ? (uint32_t)n : 0; break;
        default: test.order_cont_s = n > 0 ? (uint32_t)n : 0; break;
        }
        ESP_LOGW(TAG, "gancho de teste: %s=%ld", names[i], n);
    }
    nvs_close(h);
}
#endif

#if CONFIG_DEVUI_TEST_HOOKS
static void bench_cb(const devui_msg_t *m, void *ctx)
{
    (void)m, (void)ctx;
}

/* Item 13 (d): the two critical sections of a message alone, 1000 times in a row with the scheduler held (the task
 * stays on its core), with the port's lock and with none (devui_sync_t NULL, item 12a); the least of 5 rounds. */
static uint32_t test_sections(devui_cb_group_t *g)
{
    static devui_cb_slot_t slot;
    uint32_t best = UINT32_MAX;
    devui_cb_put(g, &slot, (devui_cb_fn_t)bench_cb, NULL);
    for (int round = 0; round < 5; round++) {
        uint32_t c0;
        devui_cb_call_t call;
        devui_cb_fn_t fn;
        void *ctx;
        vTaskSuspendAll();
        c0 = esp_cpu_get_cycle_count();
        for (int i = 0; i < 1000; i++) {
            if (devui_cb_begin(g, &slot, &call, &fn, &ctx)) {
                devui_cb_end(g, &call);
            }
        }
        c0 = esp_cpu_get_cycle_count() - c0;
        (void)xTaskResumeAll();
        best = c0 < best ? c0 : best;
    }
    devui_cb_put(g, &slot, NULL, NULL);
    return best / 1000u;
}

/* The callbacks' group of this start: the port's lock, or none with cb_nolock (the control of item 13 (c)); set
 * before the SDK's task runs, with no callback in progress. */
static void cb_hooks(void)
{
    static const devui_sync_t threads = {.lock = cb_lock, .unlock = cb_unlock, .self = cb_self, .pause = cb_pause};
    static const devui_sync_t none = {0};
    s_cbs.sync = test.cb_nolock ? none : threads;
    if (test.cb_cost) { /* groups of their own: the SDK's has no callback in progress, and keeps none */
        devui_cb_group_t g1 = {.sync = threads}, g0 = {.sync = none};
        uint32_t with = test_sections(&g1), without = test_sections(&g0);
        uint32_t mhz = esp_rom_get_cpu_ticks_per_us();
        ESP_LOGI(TAG, "medida: as duas seções críticas de uma mensagem, sem chamada: com a trava do porte %lu ciclos "
                      "(%lu ns), sem trava %lu ciclos (%lu ns), a %lu MHz, %s",
                 (unsigned long)with, (unsigned long)(with * 1000u / (mhz ? mhz : 1u)), (unsigned long)without,
                 (unsigned long)(without * 1000u / (mhz ? mhz : 1u)), (unsigned long)mhz,
                 portNUM_PROCESSORS > 1 ? "dois núcleos" : "um núcleo");
    }
    if (test.cb_nolock) {
        ESP_LOGW(TAG, "gancho de teste: callbacks sem trava (cb_nolock): a troca concorrente pode chamar o par errado");
    }
}
#endif

/* The key's NVS: its own partition `devui` (T5.2) or, in a table without one, the default. Any other error of the
 * `devui` partition stops here: falling back to the default would give the device a new key, a new id, and no owner. */
static esp_err_t open_nvs(void)
{
    esp_err_t r;
    if (s.nvs_open) {
        return ESP_OK;
    }
    r = nvs_flash_init_partition("devui");
    if (r == ESP_OK) {
        r = nvs_open_from_partition("devui", "devui", NVS_READWRITE, &s.nvs);
    } else if (r == ESP_ERR_NOT_FOUND) {
        r = nvs_open("devui", NVS_READWRITE, &s.nvs);
        s.nvs_default = r == ESP_OK;
    }
    if (r != ESP_OK) {
        ESP_LOGE(TAG, "NVS da chave: %s", esp_err_to_name(r));
        return r;
    }
    s.nvs_open = true;
    return ESP_OK;
}

/* Where the identity key lives, for the HELLO's KEY_STORE (F3 T5.5, spec §13c.10, P76): the scheme by the build and
 * by the NVS open_nvs took, the signals read from the chip now. The partition `devui` is never encrypted:
 * nvs_flash_init_partition opens a plain NVSPartition whatever CONFIG_NVS_ENCRYPTION says (IDF 5.5,
 * nvs_partition_lookup.cpp); only the default partition, which the app opens with nvs_flash_init (the secure one under
 * that option), is. So NVS_ENC only for a key in the default partition of a build with the NVS encryption. */
static void key_store(uint8_t *scheme, uint8_t *signals)
{
#if CONFIG_DEVUI_FACTORY_ID_HMAC
    *scheme = DEVUI_KEY_STORE_FACTORY_HMAC;
#elif CONFIG_DEVUI_FACTORY_ID_ECDSA
    *scheme = DEVUI_KEY_STORE_FACTORY_ECDSA;
#elif CONFIG_DEVUI_FACTORY_ID_FLASH_ENC
    *scheme = DEVUI_KEY_STORE_FACTORY_FLASH_ENC;
#elif CONFIG_NVS_ENCRYPTION
    *scheme = s.nvs_default ? DEVUI_KEY_STORE_NVS_ENC : DEVUI_KEY_STORE_NVS;
#else
    *scheme = DEVUI_KEY_STORE_NVS;
#endif
    *signals = 0;
    if (esp_flash_encryption_enabled()) {
        *signals |= DEVUI_KEY_SIG_FLASH_ENC;
    }
    if (esp_secure_boot_enabled()) {
        *signals |= DEVUI_KEY_SIG_SECURE_BOOT;
    }
#if CONFIG_EFUSE_VIRTUAL
    *signals |= DEVUI_KEY_SIG_EFUSE_VIRTUAL; /* the cloud counts it as level 0 outside the test setup */
#endif
}

/* Health of the HELLO (spec §4.1, F1 T2.8). HEAP_MIN: the smallest free internal heap since boot; on the P4, the
 * DMA-capable one, since only the DRAM does DMA (the SDIO of the C6, the lwIP) and MALLOC_CAP_INTERNAL there also counts
 * the TCM and the LP-SRAM (scope §17). */
static uint32_t h_heap_min(void *ctx)
{
    (void)ctx;
#if CONFIG_IDF_TARGET_ESP32P4
    return (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
#else
    return (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
#endif
}

/* STACK_SLACK (P17): the smallest free stack of the SDK's task since it started, in bytes; before the task exists,
 * not measured (absent, never 0). */
static uint32_t h_stack_slack(void *ctx)
{
    (void)ctx;
    if (s.task == NULL) {
        return DEVUI_HEALTH_UNKNOWN;
    }
    return (uint32_t)(uxTaskGetStackHighWaterMark(s.task) * sizeof(StackType_t));
}

/* The diagnosis of a drop (spec §6.2.1, P61; 21/10). LAST_DROP: why the last connection that was online ended, as
 * its DEVUI_EV_OFFLINE said; reason 0 before the first drop of the boot. */
static bool h_last_drop(void *ctx, uint8_t *reason, uint16_t *code)
{
    (void)ctx;
    *reason = s.last_drop;
    *code = s.last_drop_code;
    return true;
}

/* WIFI_RSSI: the station's RSSI now; absent when not associated, and on a chip whose Wi-Fi is a coprocessor's (the
 * P4's esp_wifi_remote, as the diagnosis of the send above). */
static bool h_wifi_rssi(void *ctx, int8_t *dbm)
{
    (void)ctx;
#if SOC_WIFI_SUPPORTED
    int rssi = 0;
    if (esp_wifi_sta_get_rssi(&rssi) == ESP_OK && rssi < 0 && rssi >= -128) {
        *dbm = (int8_t)rssi;
        return true;
    }
#endif
    (void)dbm;
    return false;
}

/* The quota of what the core sends by itself (the FW_STATUS of devui_ota, spec §13m.3): the same bucket as the app's
 * devui_send and devui_call, so the two together never pass the gateway's quota (4429). */
static bool h_quota_take(void *ctx, size_t bytes)
{
    bool ok;
    (void)ctx;
    taskENTER_CRITICAL(&s_lock);
    ok = TEST(no_quota) || devui_quota_take(&s.quota, (uint64_t)(esp_timer_get_time() / 1000), bytes);
    taskEXIT_CRITICAL(&s_lock);
    return ok;
}

/* The UI of devui_add_bundle(web), when the app has one and passed no bundle: the hello world of scope §6.3 names none.
 * Weak: without devui_add_bundle they are NULL (devui_add_bundle(web) forces them into the link, cmake/). */
extern const unsigned char devui_bundle[] __attribute__((weak));
extern const unsigned long devui_bundle_size __attribute__((weak));
extern const unsigned char devui_manifest[] __attribute__((weak));
extern const unsigned long devui_manifest_size __attribute__((weak));
/* the signature of that UI, when the build signed it (devui_pack.py --sign-key, F3 T4.2): in the same object as the
 * two above, so linked with them */
extern const unsigned char devui_bundle_sig[] __attribute__((weak));
extern const unsigned long devui_bundle_sig_size __attribute__((weak));

#if CONFIG_DEVUI_TEST_HOOKS
/* Control of F1 T3.3 (hook stack_late): the stack of a task created late, after the DRAM ran out, as pvPortMalloc
 * would give it then. The DRAM is held in blocks until it has no room for the stack, the stack is taken as a task's
 * (internal RAM), and the DRAM is given back. Never freed: the task lives for ever. */
static StackType_t *late_stack(void)
{
    void *held[128];
    size_t n = 0;
    StackType_t *p;
    while (n < sizeof held / sizeof held[0] &&
           heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) >= DEVUI_ESP_STACK) {
        /* the largest block itself may not fit, with the heap's own header and alignment: a little less */
        size_t big = heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        held[n] = heap_caps_malloc(big > 256 ? big - 64 : big, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (held[n] == NULL) {
            held[n] = heap_caps_malloc(big / 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        }
        if (held[n] == NULL) {
            break;
        }
        n++;
    }
    size_t left = heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL), blocks = n;
    p = (StackType_t *)heap_caps_malloc(DEVUI_ESP_STACK, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    while (n > 0) {
        heap_caps_free(held[--n]);
    }
    ESP_LOGW(TAG, "gancho de teste: pilha criada tarde, com a DRAM presa em %u blocos (maior livre %u B) (stack_late): %p",
             (unsigned)blocks, (unsigned)left, (void *)p);
    return p != NULL ? p : s.task_stack;
}
#endif

devui_err_t devui_start(const devui_config_t *cfg)
{
    esp_chip_info_t chip;
    esp_err_t r;
    if (cfg == NULL || cfg->host == NULL ||
        (cfg->options & ~(uint32_t)(DEVUI_OPT_READER_DATA | DEVUI_OPT_OWNER_EVENT | DEVUI_OPT_PHONE)) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (cfg->provision_token != NULL && strlen(cfg->provision_token) > DEVUI_PROVISION_TOKEN_MAX) {
        return ESP_ERR_INVALID_ARG; /* the account's token (F3 T5.3, spec §13c.6): never cut */
    }
    if ((cfg->bundle_sig != NULL) != (cfg->bundle_sig_size != 0) ||
        (cfg->bundle_sig != NULL && cfg->bundle_sig_size != DEVUI_BUNDLE_SIG_LEN)) {
        return ESP_ERR_INVALID_ARG; /* the 72 bytes of devui_pack.py --sign-key (spec §13c.4) */
    }
#if !CONFIG_DEVUI_VAULT
    if (cfg->vault) {
        ESP_LOGE(TAG, "modo cofre pedido, mas o build não o tem (CONFIG_DEVUI_VAULT)");
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif
#if CONFIG_DEVUI_TRUST_RELEASE || defined(DEVUI_ARDUINO_ENDPOINT_PRODUCTION)
    /* a production firmware says its version (1.1.0, 19/11/2026): the portal shows it on the device's card and in its
     * health. The release build of the ESP-IDF takes the project's (PROJECT_VER, esp_app_get_description) when the app
     * names none; the Arduino's production package requires the sketch's (the core's version is not the sketch's) */
    const char *fw_version = cfg->fw_version;
#if CONFIG_DEVUI_TRUST_RELEASE && !defined(DEVUI_ARDUINO_ENDPOINT_PRODUCTION)
    if (fw_version == NULL || fw_version[0] == '\0') {
        fw_version = esp_app_get_description()->version;
    }
#endif
    if (fw_version == NULL || fw_version[0] == '\0') {
        ESP_LOGE(TAG, "firmware de produção sem fw_version: informe a versão do firmware (devui_config_t.fw_version; "
                      "no Arduino, DevUI.begin(DEVUI_BUNDLE, \"1.0.0\"))");
        return ESP_ERR_INVALID_ARG;
    }
#endif
#if CONFIG_DEVUI_TRUST_RELEASE
    /* a release build talks only to the service, through the production roots (scope §6.5, F1 T2.10): another endpoint
     * or other roots only by a development (CONFIG_DEVUI_TRUST_DEV) or a test or self-host build (_ENDPOINT_TEST) */
    if (cfg->ca_pem != NULL || strcmp(cfg->host, DEVUI_RELEASE_HOST) != 0 ||
        (cfg->port != 0 && cfg->port != DEVUI_RELEASE_PORT)) {
        ESP_LOGE(TAG, "build de release: só %s:%d e as raízes de produção (outro endpoint: CONFIG_DEVUI_ENDPOINT_TEST)",
                 DEVUI_RELEASE_HOST, DEVUI_RELEASE_PORT);
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif
    if (s.running) {
        return ESP_ERR_INVALID_STATE;
    }
    s.cfg = *cfg;
#if CONFIG_DEVUI_TRUST_RELEASE || defined(DEVUI_ARDUINO_ENDPOINT_PRODUCTION)
    s.cfg.fw_version = fw_version;
#endif
    if (s.cfg.bundle == NULL && devui_bundle != NULL && &devui_bundle_size != NULL && devui_manifest != NULL &&
        &devui_manifest_size != NULL) {
        s.cfg.bundle = devui_bundle, s.cfg.bundle_size = devui_bundle_size;
        s.cfg.manifest = devui_manifest, s.cfg.manifest_size = devui_manifest_size;
    }
    /* the signature the build wrote goes with its very bundle, whether the app named it (the LED example) or not */
    if (s.cfg.bundle_sig == NULL && s.cfg.bundle != NULL && s.cfg.bundle == devui_bundle &&
        s.cfg.manifest == devui_manifest && devui_bundle_sig != NULL && &devui_bundle_sig_size != NULL &&
        devui_bundle_sig_size == DEVUI_BUNDLE_SIG_LEN) {
        s.cfg.bundle_sig = devui_bundle_sig, s.cfg.bundle_sig_size = devui_bundle_sig_size;
    }
#ifdef DEVUI_BUILD_ROOTS
    if (s.cfg.ca_pem == NULL) {
        s.cfg.ca_pem = DEVUI_BUILD_ROOTS;
    }
#endif
    if (s.cfg.port == 0) {
        s.cfg.port = 443;
    }
    r = open_nvs();
    if (r != ESP_OK) {
        return r;
    }
    r = reset_resume(); /* a factory reset cut in the middle ends first */
    if (r != ESP_OK) {
        return r;
    }
    product_check(); /* P89: the firmware of another product */
#if CONFIG_DEVUI_TEST_HOOKS
    test_hooks_load();
    cb_hooks();
    {
        static TaskHandle_t diag;
        if (test.tx_diag && diag == NULL) {
            (void)xTaskCreate(diag_task, "devui_diag", 4096, NULL, 4, &diag); /* below the SDK and WebSocket tasks (5) */
        }
    }
#endif
    if (!s.grp_ready) {
        mbedtls_ecp_group_init(&s.grp);
        if (mbedtls_ecp_group_load(&s.grp, MBEDTLS_ECP_DP_SECP256R1) != 0) {
            return ESP_FAIL;
        }
        s.grp_ready = true;
    }
#if DEVUI_TRUST_GEN
    r = order_keys_check();
    if (r != ESP_OK) {
        return r;
    }
#endif
    r = load_or_create_key();
    if (r != ESP_OK) {
        return r;
    }
#if CONFIG_DEVUI_FACTORY_ID
    /* A key born in the devui NVS before the factory identity was turned on is no longer this device's, and that NVS
     * is not encrypted: it never stays there in the clear until a factory reset */
    if (nvs_erase_key(s.nvs, "key") == ESP_OK) {
        (void)nvs_commit(s.nvs);
        ESP_LOGW(TAG, "identidade de fábrica: a chave antiga da NVS devui (em claro) foi apagada");
    }
#endif
    {
        int64_t stored = 0;
        (void)nvs_get_i64(s.nvs, DEVUI_STORE_FLOOR_KEY, &stored);
        /* the floor starts at the build date (scope §6.5): a stored one below it is only older news */
        s.clock_floor = stored > DEVUI_BUILD_EPOCH ? stored : DEVUI_BUILD_EPOCH;
        ESP_LOGI(TAG, "piso de relógio: %lld (NVS %lld, build %lld)", (long long)s.clock_floor, (long long)stored,
                 (long long)DEVUI_BUILD_EPOCH);
    }

    memset(&s.hal, 0, sizeof s.hal);
    s.hal.transport.connect = t_connect;
    s.hal.transport.send = t_send;
    s.hal.transport.close = t_close;
    s.hal.storage.load = st_load;
    s.hal.storage.store = st_store;
    s.hal.crypto.random = c_random;
    s.hal.crypto.random_common = c_random_common;
    s.hal.crypto.sha256 = c_sha256;
    s.hal.crypto.public_key = c_pubkey;
    s.hal.crypto.sign = c_sign;
    s.hal.crypto.verify = c_verify;
#if CONFIG_DEVUI_VAULT
    s.hal.crypto.x25519 = devui_esp_x25519; /* the vault mode (F3 T8.2, P79) */
    s.hal.crypto.aead = c_aead;
#endif
    s.hal.clock.now_ms = k_now;
    s.hal.log.write = l_write;
    memset(&s.ev, 0, sizeof s.ev);
    s.ev.state = e_state;
    s.ev.session = e_session;
    s.ev.data = e_data;
    s.ev.params = e_params;
    s.ev.bundle_done = e_bundle_done;
    s.ev.tx_ready = e_tx_ready;
    s.ev.replaced = e_replaced;
    s.ev.error = e_error;
    s.ev.pair = e_pair;
    s.ev.owner_changed = e_owner_changed;
    s.ev.server_time = e_server_time;
    s.ev.trust_order = e_trust_order;
    s.ev.prefs = e_prefs;
    s.ev.phone = e_phone;
    esp_chip_info(&chip);
    memset(&s.cc, 0, sizeof s.cc);
    s.cc.host = s.cfg.host;
    s.cc.sdk_version = devui_version();
    s.cc.fw_version = s.cfg.fw_version;
    s.cc.platform_version = esp_get_idf_version();
    s.cc.chip = CONFIG_IDF_TARGET;
    s.cc.chip_rev = chip.revision;
    key_store(&s.cc.key_scheme, &s.cc.key_signals);
    ESP_LOGI(TAG, "KEY_STORE: esquema %u, sinais 0x%02x", (unsigned)s.cc.key_scheme, (unsigned)s.cc.key_signals);
    s.cc.project_key = s.cfg.project_key;
    /* a board about to change its identity (P89) does not spend the account's token on the old one */
    s.cc.provision_token = s.product_reset ? NULL : s.cfg.provision_token;
    s.cc.max_rx_frame = DEVUI_ESP_MAX_FRAME;
    s.cc.max_rx_msg = DEVUI_ESP_MAX_MSG;
    s.cc.session_window = DEVUI_ESP_SESSION_WINDOW;
    s.cc.max_tx_msg = DEVUI_ESP_MAX_MSG;
    s.cc.max_sessions = DEVUI_ESP_SESSIONS;
    s.cc.quota_in_port = true; /* devui_send is asynchronous here: the quota is applied where the app calls it */
    s.cc.quota_take = h_quota_take; /* and the core's own sends (FW_STATUS) in that same bucket */
    s.cc.proto_1_0 = TEST(proto10);
    s.cc.bundle = s.cfg.bundle;
    s.cc.bundle_size = s.cfg.bundle_size;
    s.cc.manifest = s.cfg.manifest;
    s.cc.manifest_size = s.cfg.manifest_size;
    s.cc.bundle_sig = s.cfg.bundle_sig;
    s.cc.boot_id = esp_random();
    s.cc.reset_reason = (uint8_t)esp_reset_reason();
    s.cc.heap_min = h_heap_min;
    s.cc.stack_slack = h_stack_slack;
    s.cc.last_drop = h_last_drop;
    s.cc.wifi_rssi = h_wifi_rssi;
    s.cc.options = s.cfg.options;
    if (devui_wifi_port_running != NULL && devui_wifi_port_running()) {
        s.cc.options |= DEVUI_OPT_FORGET_WIFI; /* P88: devui_wifi forgets the network when the unlink asks */
    }
    s.cc.vault = s.cfg.vault; /* refused above without CONFIG_DEVUI_VAULT */
    s.cc.fw = s_fw; /* the firmware update of devui_ota (P87), when the app turned it on */
    /* the signed change of owner (F3 T4.6, spec §13c.7): with the build's owner keys, only a signed generation counts */
#if DEVUI_TRUST_GEN
    if (devui_owner_keys.count > 0u && devui_owner_keys.count <= DEVUI_OWNER_KEYS_MAX) {
        s.cc.owner_keys = (const uint8_t(*)[65])devui_owner_keys.keys;
        s.cc.n_owner_keys = (uint8_t)devui_owner_keys.count;
    }
#endif
    /* the handler of the trust orders (F2 T10.3): with the build's three order keys and its roots (1 to 4) */
#if DEVUI_TRUST_GEN
    if (devui_order_keys.count == 3u) {
        uint8_t n = trust_root_hashes(s.cfg.ca_pem);
        if (n > 0) {
            s.cc.order_keys = (const uint8_t(*)[65])devui_order_keys.keys;
            s.cc.root_hashes = (const uint8_t(*)[32])s_root_hashes;
            s.cc.n_root_hashes = n;
            s.cc.clock_floor = h_clock_floor;
            {
                char line[64];
                snprintf(line, sizeof line, "ordens: tratador ligado (3 chaves, %u raiz(es) de origem)", (unsigned)n);
                trust_line(line);
            }
        } else {
            ESP_LOGW(TAG, "ordens: tratador desligado: as raízes não leem ou passam de %u", DEVUI_ORDER_MAX_ROOTS);
        }
    } else {
        ESP_LOGW(TAG, "ordens: tratador desligado: o build não traz as três chaves de ordens");
    }
#else
    ESP_LOGW(TAG, "ordens: tratador desligado: o build não traz as três chaves de ordens");
#endif
#if CONFIG_DEVUI_TEST_HOOKS
    s.cc.order_wait_s = test.order_wait_s;
    s.cc.order_continuity_s = test.order_cont_s;
#endif

    if (s.task == NULL) {
        /* first start: the connection is set up here, so devui_device_id() answers as soon as this returns. A first
         * start refused (no memory, a manifest of another container) can be called again: what it made is kept and
         * used, never made twice */
        static bool handlers;
        int rc;
        /* the task is born here, at the first devui_start, with its stack static (in the .bss, the DRAM), never from
         * the heap of a later moment (scope §17). A stack out of the DRAM makes the task 3 to 10 times slower (on the
         * P4, in the LP-SRAM or the TCM): refused, before anything of the start is set up (item 27 (3) of the F1's
         * decisions of 15/10; until then only logged) */
        StackType_t *stack = s.task_stack;
#if CONFIG_DEVUI_TEST_HOOKS
        if (test.stack_late) {
            stack = late_stack();
        }
#endif
        if (!in_dram(stack)) {
            ESP_LOGE(TAG, "pilha da task do SDK FORA da DRAM: %s (%p): devui_start recusado (§17)", mem_name(stack),
                     (void *)stack);
            if (stack != s.task_stack) {
                heap_caps_free(stack); /* the hook's, from the heap */
            }
            return ESP_FAIL;
        }
        if (s.conn == NULL) {
            s.conn = (devui_conn_t *)sdk_calloc(sizeof *s.conn);
        }
        if (s.q_net == NULL) {
            s.q_net = xQueueCreateWithCaps(DEVUI_ESP_NET_QUEUE, sizeof(ev_t), DEVUI_ESP_CAPS_DRAM);
        }
        if (s.q_app == NULL) {
            s.q_app = xQueueCreateWithCaps(DEVUI_ESP_APP_QUEUE, sizeof(app_ev_t), DEVUI_ESP_CAPS_DRAM);
        }
        if (s.call_lock == NULL) {
            s.call_lock = xSemaphoreCreateMutex();
        }
        if (s.call_done == NULL) {
            s.call_done = xSemaphoreCreateBinary();
        }
        if (s.conn == NULL || s.q_net == NULL || s.q_app == NULL || s.call_lock == NULL || s.call_done == NULL) {
            return ESP_ERR_NO_MEM;
        }
        if (!handlers) {
            (void)esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_net, NULL);
            (void)esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_net, NULL);
            (void)esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_net, NULL);
            handlers = true;
        }
        s.first_reason = start_reason();
        s.running = true;
        rc = start_conn();
        if (rc != DEVUI_OK) {
            /* the manifest names another container: the hash of devui_bundle.h edited by hand (F2 T11.2) */
            /* or the vault's PSK and static key not drawn: no entropy source yet (scope §6.12) */
            return rc == DEVUI_ERR_MANIFEST ? ESP_ERR_INVALID_CRC
                   : rc == DEVUI_ERR_NO_ENTROPY ? ESP_ERR_INVALID_STATE
                                                : ESP_FAIL;
        }
        ESP_LOGI(TAG, "device_id %s", s.conn->device_id_b32);
        if (s.conn->trust_on) {
            /* what the ceremony needs to aim an order at this device: its state of origin and the SEQ it kept */
            uint8_t st[32];
            char hex[65];
            const devui_trust_t *t = &s.conn->trust;
            if (devui_order_state_hash(&s.hal.crypto, (const uint8_t *)t->host, strlen(t->host),
                                       (const uint8_t(*)[32])t->roots, t->n_roots, st) == DEVUI_OK) {
                for (int i = 0; i < 32; i++) {
                    snprintf(hex + 2 * i, 3, "%02x", st[i]);
                }
                ESP_LOGI(TAG, "ordens: estado de origem %s (%s, %u raiz(es)), sequência %lu", hex, t->host,
                         (unsigned)t->n_roots, (unsigned long)t->seq);
            }
        }
        ESP_LOGI(TAG, "memória: conexão (%u B) em %s (%p)", (unsigned)sizeof *s.conn, mem_name(s.conn), s.conn);
        s.task = xTaskCreateStatic(task, "devui", sizeof s.task_stack / sizeof(StackType_t), NULL, 5, stack,
                                   &s.task_tcb);
        return s.task != NULL ? ESP_OK : ESP_FAIL;
    }
    /* a start after a stop: the SDK's task, idle, sets the connection up again */
    {
        app_ev_t e = {.e = {.kind = EV_START}};
        s.first_reason = DEVUI_START_DELIBERATE;
        s.running = true;
        if (xQueueSend(s.q_app, &e, pdMS_TO_TICKS(1000)) != pdTRUE) {
            s.running = false;
            return ESP_ERR_TIMEOUT;
        }
    }
    return ESP_OK;
}

devui_err_t devui_stop(void)
{
    app_ev_t e = {.e = {.kind = EV_STOP}};
    if (!s.running) {
        return ESP_ERR_INVALID_STATE;
    }
    return xQueueSend(s.q_app, &e, pdMS_TO_TICKS(1000)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

void devui_on_message(void (*cb)(const devui_msg_t *m, void *ctx), void *ctx)
{
    devui_cb_put(&s_cbs, &s_on_msg, (devui_cb_fn_t)cb, ctx);
}

void devui_on_event(void (*cb)(const devui_event_t *ev, void *ctx), void *ctx)
{
    devui_cb_put(&s_cbs, &s_on_ev, (devui_cb_fn_t)cb, ctx);
}

/* conn: for EV_REPLY, the connection of its request; 0 for EV_SEND */
static devui_err_t queue_out(uint8_t kind, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags,
                             const void *data, size_t len)
{
    app_ev_t a = {.e = {.kind = kind, .flags = flags, .code = session, .gen = id, .len = len}, .conn = conn};
    if (s.status != DEVUI_STATUS_ONLINE) {
        return ESP_ERR_INVALID_STATE;
    }
    /* the core's, cut to what its send queue holds; in the vault mode, less what the envelope adds */
    if (len + VAULT_EXTRA(s.cfg.vault) > s.conn->cfg.max_tx_msg) {
        return ESP_ERR_INVALID_SIZE;
    }
    {
        devui_err_t rc = ESP_OK;
        size_t need = len + DEVUI_CONN_TXQ_HDR + VAULT_EXTRA(s.cfg.vault);
        taskENTER_CRITICAL(&s_lock);
        /* what waits for credit, here and in the core, has to fit the core's queue (F1 T2.1); the core's length is
         * only raised by the SDK's task, from what is counted here, so this is never less than the truth */
        if (s.tx_pending + s.conn->txq_len + need > DEVUI_CONN_TXQ) {
            s.tx_refused = need > s.tx_refused ? need : s.tx_refused;
            rc = ESP_ERR_NO_MEM;
        } else if (!TEST(no_quota) && !devui_quota_take(&s.quota, (uint64_t)(esp_timer_get_time() / 1000), len)) {
            rc = DEVUI_ERR_OVER_QUOTA; /* refused here, before the gateway's 4429 (F1 T2.2) */
        } else {
            s.tx_pending += need;
        }
        taskEXIT_CRITICAL(&s_lock);
        if (rc != ESP_OK) {
            return rc;
        }
        a.e.buf = (uint8_t *)app_alloc(len > 0 ? len : 1u);
        if (a.e.buf != NULL) {
            if (len > 0) {
                memcpy(a.e.buf, data, len);
            }
            if (xQueueSend(s.q_app, &a, 0) == pdTRUE) {
                return ESP_OK;
            }
            free(a.e.buf); /* the app's queue is full; network events have their own */
        }
        taskENTER_CRITICAL(&s_lock);
        s.tx_pending -= need;
        s.tx_refused = need > s.tx_refused ? need : s.tx_refused;
        taskEXIT_CRITICAL(&s_lock);
        return ESP_ERR_NO_MEM;
    }
}

#if CONFIG_DEVUI_LOCAL
/* A send, reply or close to a local session (F3 T9.2), in q_app behind what the app queued before it. A local tab takes
 * no credit nor quota of the cloud: q_app's length bounds what waits. */
static devui_err_t local_out(uint8_t kind, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags,
                             const void *data, size_t len)
{
    app_ev_t a = {.e = {.kind = kind, .flags = flags, .code = session, .gen = id, .len = len}, .conn = conn};
    if (len > s.conn->cfg.max_tx_msg) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (kind != EV_LOCAL_CLOSE) {
        a.e.buf = (uint8_t *)app_alloc(len > 0 ? len : 1u);
        if (a.e.buf == NULL) {
            return ESP_ERR_NO_MEM;
        }
        if (len > 0) {
            memcpy(a.e.buf, data, len);
        }
    }
    if (xQueueSend(s.q_app, &a, 0) != pdTRUE) {
        free(a.e.buf);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
#endif

devui_err_t devui_send(uint16_t session, const void *data, size_t len, uint32_t flags)
{
    uint8_t f = (uint8_t)(flags & (DEVUI_F_TEXT | DEVUI_F_STATE));
    if (session == DEVUI_SESSION_INVALID || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
#if CONFIG_DEVUI_LOCAL
    if (session >= DEVUI_SESSION_LOCAL_MIN) { /* a local tab (spec §13g): never through the cloud */
        return devui_esp_local_session(session, NULL) ? local_out(EV_LOCAL_SEND, 0, session, 0, f, data, len)
                                                      : ESP_ERR_INVALID_STATE;
    }
    if (session == DEVUI_ALL && s.status != DEVUI_STATUS_ONLINE && devui_esp_local_tabs() > 0) {
        return local_out(EV_LOCAL_SEND, 0, DEVUI_ALL, 0, f, data, len); /* the cloud is out: the local tabs only */
    }
#else
    if (session > DEVUI_SESSION_CLOUD_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
#endif
    return queue_out(EV_SEND, 0, session, 0, f, data, len);
}

/* devui_reply and devui_reply_read_only: mark is 0 or DEVUI_F_READ_ONLY (P91), which a local tab never gets */
static devui_err_t reply_out(const devui_msg_t *req, const void *data, size_t len, uint8_t mark)
{
    devui_err_t rc;
    if (req == NULL || (req->flags & DEVUI_F_REQUEST) == 0) {
        return ESP_ERR_INVALID_ARG;
    }
#if CONFIG_DEVUI_LOCAL
    if (req->session >= DEVUI_SESSION_LOCAL_MIN) {
        /* a local tab's request: only while that tab lives (its connection, bit 31 set) */
        uint32_t conn = 0;
        if (!devui_esp_local_session(req->session, &conn) || conn != req->conn) {
            return DEVUI_ERR_STALE_REQUEST;
        }
        return local_out(EV_LOCAL_REPLY, req->conn, req->session, req->id, (uint8_t)(req->flags & DEVUI_F_TEXT), data,
                         len);
    }
#endif
    /* the id is of the request's own connection: answered on another one, it would answer another request (F1 T3.5).
     * Offline, the request's connection is over too. The core checks again when the reply leaves the queue, for a
     * connection that ends in between. */
    if (req->conn == 0 || req->conn != s.live_conn) {
        return DEVUI_ERR_STALE_REQUEST;
    }
    rc = queue_out(EV_REPLY, req->conn, req->session, req->id, (uint8_t)((req->flags & DEVUI_F_TEXT) | mark), data, len);
    /* went offline after the check above: the request's connection ended */
    return rc == ESP_ERR_INVALID_STATE ? DEVUI_ERR_STALE_REQUEST : rc;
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
    size_t i;
    if (out == NULL || session == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    out->open = false;
    out->role = 0;
    out->kind = 0;
#if CONFIG_DEVUI_LOCAL
    if (session >= DEVUI_SESSION_LOCAL_MIN) {
        if (!devui_esp_local_session(session, NULL)) {
            return ESP_ERR_NOT_FOUND;
        }
        out->open = true;
        out->role = DEVUI_LOCAL_ROLE;
        out->kind = DEVUI_SESSION_LOCAL;
        return ESP_OK;
    }
#endif
    taskENTER_CRITICAL(&s_lock);
    for (i = 0; i < DEVUI_ESP_MAX_SESSIONS; i++) {
        if (s.sessions[i].session == session) {
            out->open = true;
            out->role = s.sessions[i].role;
            out->kind = s.sessions[i].kind;
        }
    }
    taskEXIT_CRITICAL(&s_lock);
    return out->open ? ESP_OK : ESP_ERR_NOT_FOUND;
}

devui_status_t devui_status(void)
{
    return s.status;
}

/* Runs a call of the app in the SDK's task and waits for its answer, as long as the call can take there (devui_waits.h);
 * from a callback (the SDK's task itself), at once. obj/len: EV_TRUST_LOCAL's order, read only while the caller waits. */
static devui_err_t call_task_with(uint8_t kind, const uint8_t *obj, size_t len)
{
    app_ev_t e = {.e = {.kind = kind}};
    uint32_t wait_ms = devui_esp_call_wait_ms(kind == EV_RESET);
    devui_err_t rc;
    if (s.task == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xTaskGetCurrentTaskHandle() == s.task) {
        /* never through call_obj: another task's call may be waiting in the queue with its own there */
        return run_call(kind, obj, len);
    }
    (void)xSemaphoreTake(s.call_lock, portMAX_DELAY);
    s.call_obj = obj;
    s.call_len = len;
    (void)xSemaphoreTake(s.call_done, 0); /* the late answer of a call that gave up waiting */
    if (xQueueSend(s.q_app, &e, pdMS_TO_TICKS(1000)) != pdTRUE) {
        rc = ESP_ERR_TIMEOUT; /* never queued: the task never reads the object */
    } else if (xSemaphoreTake(s.call_done, pdMS_TO_TICKS(wait_ms)) == pdTRUE) {
        rc = s.call_rc;
    } else if (kind == EV_TRUST_LOCAL || kind == EV_AUDIT || kind == EV_JOB || kind == EV_VAULT_TEXT || kind == EV_DB ||
               kind == EV_DB_QUEUE || kind == EV_FETCH || kind == EV_HISTORY_GIVE || kind == EV_TEST_PREFS) {
        /* queued and not answered yet: the task will read the object (an order, an event's text, a request to the
         * database), which is the caller's buffer, so the caller waits for the answer instead of giving up (an order's
         * check is two P-256 verifications and a write) */
        (void)xSemaphoreTake(s.call_done, portMAX_DELAY);
        rc = s.call_rc;
    } else {
        rc = ESP_ERR_TIMEOUT;
    }
    s.call_obj = NULL;
    xSemaphoreGive(s.call_lock);
    return rc;
}

static devui_err_t call_task(uint8_t kind)
{
    return call_task_with(kind, NULL, 0);
}

devui_err_t devui_trust_order_local(const uint8_t *order, size_t len)
{
    if (order == NULL || len == 0 || len > DEVUI_ORDER_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    return call_task_with(EV_TRUST_LOCAL, order, len);
}

#if CONFIG_DEVUI_TEST_HOOKS
devui_err_t devui_test_prefs(const uint8_t *payload, size_t len)
{
    if (payload == NULL || len == 0 || len > 512u) {
        return ESP_ERR_INVALID_ARG;
    }
    return call_task_with(EV_TEST_PREFS, payload, len);
}
#endif

devui_err_t devui_audit(const char *text)
{
    size_t n;
    if (text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    n = strnlen(text, DEVUI_AUDIT_MAX + 1u);
    if (!devui_audit_text_ok((const uint8_t *)text, n)) {
        return ESP_ERR_INVALID_ARG; /* refused here, with no trip to the SDK's task */
    }
    return call_task_with(EV_AUDIT, (const uint8_t *)text, n);
}

/* --- the notices and the alerts to the phones (P96) --------------------------------------------------------------- */

typedef struct {
    job_call_t job; /* first: the job is this */
    const char *text, *route;
    uint8_t kind, level;
} notify_call_t;

static devui_err_t notify_in_task(const job_call_t *job)
{
    const notify_call_t *n = (const notify_call_t *)(const void *)job;
    int rc = devui_conn_notify(s.conn, n->text, n->text != NULL ? strnlen(n->text, DEVUI_NOTIFY_MAX + 1u) : 0u, n->kind,
                               n->level, n->route, n->route != NULL ? strnlen(n->route, DEVUI_ROUTE_MAX + 1u) : 0u);
    switch (rc) {
    case DEVUI_OK: return ESP_OK;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_UNSUPPORTED: return ESP_ERR_NOT_SUPPORTED;
    case DEVUI_ERR_QUOTA: return DEVUI_ERR_OVER_QUOTA;
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    default: return ESP_ERR_INVALID_STATE; /* offline, in the limbo, or the transport failed (the core closes) */
    }
}

devui_err_t devui_notify(const char *text, uint8_t kind, uint8_t level, const char *route)
{
    notify_call_t n = {.job = {.run = notify_in_task}, .text = text, .route = route, .kind = kind, .level = level};
    return call_task_with(EV_JOB, (const uint8_t *)&n, sizeof n);
}

/* --- the board's alarms on the phones (P96; devui_alarms.h) -------------------------------------------------------- *
 * Only reached from devui_alarms_set and devui_alarms_get, so the linker drops all of it from an app without them; a list on its
 * way is in the heap, and the core's stop ends it with its callback, as a request to the database. */

typedef struct {
    devui_conn_alarms_t a; /* first: the core gives its ctx, this */
    bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx);
    void (*cb)(const devui_alarms_result_t *r, void *ctx);
    void *ctx;
} alarms_rec_t;

typedef struct {
    job_call_t job; /* first: the job is this */
    uint16_t n;
    bool get;
    const char *tag;
    bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx);
    void (*cb)(const devui_alarms_result_t *r, void *ctx);
    void *ctx;
} alarms_call_t;

static bool alarms_one(void *ctx, uint16_t i, devui_conn_alarm_t *out)
{
    const alarms_rec_t *rec = (const alarms_rec_t *)ctx;
    devui_alarm_t one = {0};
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
    devui_alarms_result_t r = {0};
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

/* what the app's sends queued before it were promised stays theirs, as in db_in_task */
static bool alarms_room(void *ctx, size_t need)
{
    bool fits;
    (void)ctx;
    taskENTER_CRITICAL(&s_lock);
    fits = s.tx_pending + s.conn->txq_len + need <= DEVUI_CONN_TXQ;
    taskEXIT_CRITICAL(&s_lock);
    return fits;
}

static devui_err_t alarms_in_task(const job_call_t *job)
{
    const alarms_call_t *d = (const alarms_call_t *)(const void *)job;
    alarms_rec_t *rec = (alarms_rec_t *)calloc(1, sizeof *rec);
    int rc;
    if (rec == NULL) {
        return ESP_ERR_NO_MEM;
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
    case DEVUI_OK: return ESP_OK;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_UNSUPPORTED: return ESP_ERR_NOT_SUPPORTED;
    case DEVUI_ERR_DB_SLOTS: return DEVUI_ERR_DB_LIMIT;
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    default: return ESP_ERR_INVALID_STATE;
    }
}

devui_err_t devui_alarms_set(uint16_t n, const char *tag, bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx),
                             void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx)
{
    alarms_call_t d = {.job = {.run = alarms_in_task}, .n = n, .tag = tag, .alarm = alarm, .cb = cb, .ctx = ctx};
    if (n > 0u && alarm == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return call_task_with(EV_JOB, (const uint8_t *)&d, sizeof d);
}

devui_err_t devui_alarms_get(void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx)
{
    alarms_call_t d = {.job = {.run = alarms_in_task}, .get = true, .cb = cb, .ctx = ctx};
    return call_task_with(EV_JOB, (const uint8_t *)&d, sizeof d);
}

/* devui_db_*: the request checked here (devui_db_compose measures it), then into the core in the SDK's task. */
static devui_err_t db_call(uint8_t scope, const char *op, const char *table, const char *id, const char *key,
                           const char *value, const char *more, void (*cb)(const devui_db_result_t *r, void *ctx),
                           void *ctx)
{
    db_call_t d = {.q = {.scope = scope, .op = op, .table = table, .id = id, .key = key, .value = value, .more = more},
                   .cb = cb,
                   .ctx = ctx};
    int n = devui_db_compose(NULL, 0, &d.q);
    if (n < 0) {
        return n == DEVUI_ERR_INVALID ? ESP_ERR_INVALID_ARG : ESP_ERR_INVALID_SIZE; /* with no trip to the task */
    }
    return call_task_with(EV_DB, (const uint8_t *)&d, sizeof d);
}

devui_err_t devui_fetch(const devui_fetch_request_t *req, void (*cb)(const devui_fetch_event_t *e, void *ctx), void *ctx)
{
    fetch_call_t d = {.q = req, .cb = cb, .ctx = ctx};
    if (req == NULL || req->url == NULL) {
        return ESP_ERR_INVALID_ARG; /* with no trip to the task */
    }
    return call_task_with(EV_FETCH, (const uint8_t *)&d, sizeof d);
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

devui_err_t devui_db_request(uint8_t scope, const char *op, const char *table, const char *query,
                             void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return db_call(scope, op, table, NULL, NULL, NULL, query, cb, ctx);
}

devui_err_t devui_db_insert(uint8_t scope, const char *table, const char *record,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    if (record == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return db_call(scope, "insert", table, NULL, "record", record, NULL, cb, ctx);
}

devui_err_t devui_db_update(uint8_t scope, const char *table, const char *id, const char *set,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    if (id == NULL || set == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return db_call(scope, "update", table, id, "set", set, NULL, cb, ctx);
}

devui_err_t devui_db_delete(uint8_t scope, const char *table, const char *id,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    if (id == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return db_call(scope, "delete", table, id, NULL, NULL, NULL, cb, ctx);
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

devui_err_t devui_db_queue(uint8_t where, uint16_t max_records, size_t max_bytes)
{
    db_queue_call_t d = {.where = where, .max_records = max_records, .max_bytes = max_bytes};
    if (where > DEVUI_DB_QUEUE_FLASH || (where != DEVUI_DB_QUEUE_OFF && (max_records == 0 || max_bytes < 64u)) ||
        (where == DEVUI_DB_QUEUE_FLASH && max_bytes > DEVUI_DB_QUEUE_FLASH_MAX)) {
        return ESP_ERR_INVALID_ARG; /* with the NVS: never more than DEVUI_DB_QUEUE_FLASH_MAX of the SDK's 16 KB */
    }
    return call_task_with(EV_DB_QUEUE, (const uint8_t *)&d, sizeof d);
}

/* --- the binary contract of the screen and the history (P95; devui_conn_contract.h) -------------------------------- *
 * All of pub and the engine, pub_k, are only reached from devui_publish: the linker drops them from a firmware that never
 * calls it. A schema of format 2 (devui_thing_begin, below) has its own engine, and pub alone. */

static devui_conn_contract_t pub_k;
static struct {
    StaticSemaphore_t lock_mem, turn_mem;
    SemaphoreHandle_t lock; /* the engine's (devui_conn_contract.h, THE LOCK) */
    /* "buffer": "app": one devui_publish at a time, from the sample to the end of its event, which runs with the engine's
     * lock free: an app that writes a card there never holds the SDK's task */
    SemaphoreHandle_t turn;
    const uint8_t *record; /* the sample's, of the devui_publish in progress; stable until the next one */
    uint32_t record_len;
    volatile bool telling;    /* a sample was made and its event did not end: the app may not have it yet */
    devui_contract_ask_t ask; /* of the event owed (s_want_owed) */
} pub;

static void pub_lock(void *ctx)
{
    (void)ctx;
    (void)xSemaphoreTake(pub.lock, portMAX_DELAY);
}

static void pub_unlock(void *ctx)
{
    (void)ctx;
    (void)xSemaphoreGive(pub.lock);
}

static size_t pub_tx_pending(void *ctx)
{
    size_t n;
    (void)ctx;
    taskENTER_CRITICAL(&s_lock);
    n = s.tx_pending;
    taskEXIT_CRITICAL(&s_lock);
    return n;
}

/* the room of queue_out, for a message of the contract: never what a devui_send was promised */
static bool pub_tx_take(void *ctx, size_t need)
{
    bool fits;
    (void)ctx;
    taskENTER_CRITICAL(&s_lock);
    fits = s.tx_pending + s.conn->txq_len + need <= DEVUI_CONN_TXQ;
    if (fits) {
        s.tx_pending += need;
    }
    taskEXIT_CRITICAL(&s_lock);
    return fits;
}

static void pub_tx_done(void *ctx, size_t need)
{
    (void)ctx;
    taskENTER_CRITICAL(&s_lock);
    s.tx_pending -= need;
    taskEXIT_CRITICAL(&s_lock);
}

#if CONFIG_DEVUI_LOCAL
static bool pub_local(void *ctx, const uint8_t *msg, size_t len, bool state)
{
    (void)ctx;
    return devui_esp_local_send(DEVUI_ALL, state ? DEVUI_F_STATE : 0u, msg, len) == DEVUI_OK;
}
#endif

static void pub_record(void *ctx, const uint8_t *record, uint32_t len)
{
    (void)ctx;
    pub.record = record;
    pub.record_len = len;
    pub.telling = true; /* with the engine's lock, so before any question that counts this sample */
}

/* The question counts every sample made until it, and the app that answers "no more" gives them all up: so it is told only
 * when the app has the last one, a turn later if need be. */
static void pub_want_turn(void)
{
    if (!pub.telling) {
        devui_history_t h = {.series = pub.ask.series, .number = pub.ask.after, .bytes = pub.ask.bytes, .id = pub.ask.id};
        devui_event_t ev = {.type = DEVUI_EV_HISTORY_WANT, .history = &h};
        s_want_owed = NULL;
        emit_ev(&ev);
    }
}

static void pub_want(void *ctx, const devui_contract_ask_t *ask)
{
    (void)ctx;
    pub.ask = *ask;
    s_want_owed = pub_want_turn;
    pub_want_turn();
}

static void pub_stored(void *ctx, uint32_t series, uint32_t last, bool stored)
{
    devui_history_t h = {.series = series, .number = last, .stored = stored};
    devui_event_t ev = {.type = DEVUI_EV_HISTORY_STORED, .history = &h};
    (void)ctx;
    emit_ev(&ev);
}

static const devui_conn_contract_port_t PUB_PORT = {
    .now_ms = k_now,
    .lock = pub_lock,
    .unlock = pub_unlock,
    .tx_pending = pub_tx_pending,
    .tx_take = pub_tx_take,
    .tx_done = pub_tx_done,
#if CONFIG_DEVUI_LOCAL
    .local = pub_local,
#endif
    .record = pub_record,
    .want = pub_want,
    .stored = pub_stored,
};

static void pub_ready(void)
{
    pub.lock = xSemaphoreCreateMutexStatic(&pub.lock_mem);
    pub.turn = xSemaphoreCreateMutexStatic(&pub.turn_mem);
#if CONFIG_DEVUI_LOCAL
    devui_esp_local_lib(DEVUI_LOCAL_R_LIB_CONTRACT, devui_local_contract_gz, devui_local_contract_gz_len,
                        devui_local_contract_sha256);
#endif
}

/* After a publish(), in its task: the event of the sample it made, if it made one ("buffer": "app"). */
static void pub_tell(void)
{
    if (pub.record != NULL) {
        devui_history_t h = {.record = pub.record,
                             .len = pub.record_len,
                             .series = devui_get_u32(pub.record + 4), /* devui_contract.h, the record's format */
                             .number = devui_get_u32(pub.record + 8)};
        devui_event_t ev = {.type = DEVUI_EV_HISTORY_SAMPLE, .history = &h};
        pub.record = NULL;
        emit_ev(&ev);
    }
    pub.telling = false;
}

/* The first devui_publish, once, whatever the tasks in it: the others wait for it. */
static bool pub_first(const devui_contract_t *contract)
{
    static uint8_t state; /* 0 none, 1 a task is in it, 2 done; under s_lock */
    uint8_t was;
    bool ok;
    for (;;) {
        taskENTER_CRITICAL(&s_lock);
        was = state;
        state = was == 0u ? 1u : was;
        taskEXIT_CRITICAL(&s_lock);
        if (was != 1u) {
            break;
        }
        vTaskDelay(1);
    }
    if (was == 2u) {
        return true;
    }
    pub_ready();
    ok = devui_conn_contract_init(&pub_k, contract, &PUB_PORT, esp_random(), (uint16_t)esp_random(),
                                  s.conn != NULL ? s.conn->owner_gen : 0u) == DEVUI_OK;
    taskENTER_CRITICAL(&s_lock);
    s_contract = ok ? &pub_k : NULL;
    state = ok ? 2u : 0u;
    taskEXIT_CRITICAL(&s_lock);
    return ok;
}

devui_err_t devui_publish(const devui_contract_t *contract, const void *state)
{
    int rc;
    if (xPortInIsrContext()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (contract == NULL || state == NULL || (s_contract == NULL && !pub_first(contract))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!contract->history_app) {
        rc = devui_conn_contract_publish(&pub_k, contract, state);
        return rc == DEVUI_OK ? ESP_OK : ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreGetMutexHolder(pub.turn) == xTaskGetCurrentTaskHandle()) {
        return ESP_ERR_INVALID_STATE; /* inside its own DEVUI_EV_HISTORY_SAMPLE */
    }
    (void)xSemaphoreTake(pub.turn, portMAX_DELAY);
    pub.record = NULL;
    rc = devui_conn_contract_publish(&pub_k, contract, state);
    pub_tell();
    (void)xSemaphoreGive(pub.turn);
    return rc == DEVUI_OK ? ESP_OK : ESP_ERR_INVALID_ARG;
}

_Static_assert(DEVUI_HISTORY_RECORD_HEADER == DEVUI_CONTRACT_RECORD_HEADER, "the record of devui.h and the engine's");

int64_t devui_time_ms(void)
{
    uint64_t t;
    taskENTER_CRITICAL(&s_lock);
    t = s_time_known ? k_now(NULL) + s_time_offset : 0u;
    taskEXIT_CRITICAL(&s_lock);
    return (int64_t)t;
}

/* --- a schema of format 2 (contrato-2.md; devui_thing.h, devui_conn_thing.h) ------------------------------------------- *
 * What the generated header calls, in the program's task; only it does, so a firmware without a schema has none of this. */

#ifndef DEVUI_THING_START /* the Arduino build (devui_esp_arduino.c) goes by DevUI.begin, which has the serial's part */
#define DEVUI_THING_START devui_start
/* The project's version (PROJECT_VER of its CMakeLists.txt, version.txt or git describe); "1" is what the ESP-IDF writes
 * when there is none of them. On the Arduino it would be the core's. */
static const char *project_version(void)
{
    const char *v = esp_app_get_description()->version;
    return strcmp(v, "1") != 0 ? v : NULL;
}
#else
#define project_version() NULL
#endif

static struct {
    devui_thing_t t;
    const devui_thing_contract_t *c; /* NULL until devui_thing_begin made the engine */
    StaticSemaphore_t came_mem;
    SemaphoreHandle_t came; /* given at each request, for devui_thing_wait */
} thing;

/* The SDK's task: into the core at once, in the room and in the quota of the app's own answers. */
static int thing_reply(void *ctx, uint32_t conn, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    const size_t need = len + DEVUI_CONN_TXQ_HDR + VAULT_EXTRA(s.cfg.vault);
    int rc = DEVUI_ERR_QUOTA;
#if CONFIG_DEVUI_LOCAL
    if (session >= DEVUI_SESSION_LOCAL_MIN) {
        return devui_esp_local_reply(session, conn, id, flags, data, len);
    }
#endif
    if (!pub_tx_take(ctx, need)) {
        return DEVUI_ERR_QUEUE_FULL;
    }
    if (h_quota_take(ctx, len)) {
        rc = devui_conn_reply(s.conn, conn, session, id, flags, data, len);
    }
    pub_tx_done(ctx, need);
    return rc;
}

static bool thing_emit(void *ctx, bool cloud, const uint8_t *data, size_t len)
{
    size_t used;
    (void)ctx;
    taskENTER_CRITICAL(&s_lock);
    used = s.tx_pending + (cloud ? s.conn->txq_len : 0u);
    taskEXIT_CRITICAL(&s_lock);
    if (cloud && devui_conn_thing_fits(used, len + DEVUI_CONN_TXQ_HDR + VAULT_EXTRA(s.cfg.vault)) && devui_send(DEVUI_ALL, data, len, 0) == ESP_OK) {
        return true; /* the local tabs too */
    }
#if CONFIG_DEVUI_LOCAL
    return devui_esp_local_tabs() > 0 && local_out(EV_LOCAL_SEND, 0, DEVUI_ALL, 0, 0, data, len) == ESP_OK;
#else
    return false;
#endif
}

static void thing_wake_sdk(void *ctx)
{
    ev_t e = {.kind = EV_WAKE};
    (void)ctx;
    if (s.q_net != NULL) {
        (void)xQueueSend(s.q_net, &e, 0); /* the queue that the task sleeps on; full, it is awake already */
    }
}

static void thing_wake_program(void *ctx)
{
    (void)ctx;
    (void)xSemaphoreGive(thing.came);
}

static void thing_published(void *ctx)
{
    (void)ctx;
    pub_tell();
}

static const devui_thing_port_t THING_PORT = {
    .contract = {.now_ms = k_now,
                 .lock = pub_lock,
                 .unlock = pub_unlock,
                 .tx_pending = pub_tx_pending,
                 .tx_take = pub_tx_take,
                 .tx_done = pub_tx_done,
#if CONFIG_DEVUI_LOCAL
                 .local = pub_local,
#endif
                 .record = pub_record,
                 .want = pub_want,
                 .stored = pub_stored},
    .reply = thing_reply,
    .emit = thing_emit,
    .wake_sdk = thing_wake_sdk,
    .wake_program = thing_wake_program,
    .published = thing_published,
};

int devui_thing_begin(const devui_thing_contract_t *c, const struct devui_thing_options *o)
{
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    if (c == NULL || o == NULL || xPortInIsrContext()) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!devui_thing_abi_ok(o)) { /* a component or a library compiled apart */
        ESP_LOGE(TAG, "%s", DEVUI_THING_ABI_TEXT);
        return ESP_ERR_INVALID_ARG;
    }
    if (s.running) { /* the HELLO that announces the schema may have gone */
        ESP_LOGE(TAG, "o begin do esquema com o SDK já iniciado: ele substitui o devui_start (e o DevUI.begin), chame só ele");
        return ESP_ERR_INVALID_STATE;
    }
    if (thing.c != c && (thing.c != NULL || s_contract != NULL)) {
        ESP_LOGE(TAG, "um firmware tem um esquema só, com um objeto só: inclua o .h gerado num arquivo só (ou não junte C e C++ "
                      "nele), e não use devui_publish com outro contrato");
        return ESP_ERR_INVALID_STATE;
    }
    if (thing.c == NULL) {
        pub_ready();
        thing.came = xSemaphoreCreateBinaryStatic(&thing.came_mem);
#if CONFIG_DEVUI_LOCAL
        devui_esp_local_lib(DEVUI_LOCAL_R_LIB_THING, devui_local_thing_gz, devui_local_thing_gz_len, devui_local_thing_sha256);
        devui_esp_local_lib(DEVUI_LOCAL_R_LIB_BIND, devui_local_bind_gz, devui_local_bind_gz_len, devui_local_bind_sha256);
#endif
        if (devui_conn_thing_init(&thing.t, c, &THING_PORT, esp_random(), (uint16_t)esp_random(),
                                  s.conn != NULL ? s.conn->owner_gen : 0u) != DEVUI_OK) {
            return ESP_ERR_INVALID_ARG;
        }
        thing.c = c;
        s_wipe = devui_conn_thing_wipe;
        s_contract = &thing.t.k; /* start_conn hands it to the connection, before the HELLO */
    }
    if (o->config != NULL) {
        cfg = *(const devui_config_t *)o->config;
    }
    cfg.project_key = o->key != NULL ? o->key : cfg.project_key;
    cfg.fw_version = devui_thing_version(cfg.fw_version, o, project_version());
    return DEVUI_THING_START(&cfg);
}

void devui_thing_loop(const devui_thing_contract_t *c)
{
    if (c != NULL && c == thing.c) { /* and not before the begin */
        (void)devui_conn_thing_loop(&thing.t);
    }
}

void devui_thing_wait(const devui_thing_contract_t *c, uint32_t wait_ms)
{
    const TickType_t ticks = devui_esp_wait_ticks(wait_ms, configTICK_RATE_HZ);
    TickType_t start, left = ticks;
    if (c == NULL || c != thing.c) {
        vTaskDelay(ticks);
        return;
    }
    if (devui_conn_thing_loop(&thing.t)) {
        return;
    }
    start = xTaskGetTickCount(); /* after the loop: one that takes longer than the wait would leave it nothing to yield */
    while (xSemaphoreTake(thing.came, left) == pdTRUE) { /* given for a request, or left so by one that a loop served before */
        if (devui_conn_thing_loop(&thing.t)) {
            return;
        }
        left = xTaskGetTickCount() - start;
        left = left < ticks ? ticks - left : 0;
    }
}

bool devui_thing_emit(const devui_thing_contract_t *c, uint8_t action, const void *params)
{
    return c != NULL && c == thing.c && devui_conn_thing_emit(&thing.t, action, params);
}

bool devui_thing_done(const devui_thing_contract_t *c, uint8_t action, uint16_t answer, const void *returns)
{
    return c != NULL && c == thing.c && devui_conn_thing_done(&thing.t, action, answer, returns);
}

uint32_t devui_thing_now_s(void)
{
    return (uint32_t)(k_now(NULL) / 1000u);
}

/* The engine's own numbers, straight from it: ops->status and ops->flush only take the port's lock, so they are good from
 * any task, where devui_conn_contract_status and _flush read the connection, the SDK's task's. */
devui_err_t devui_history_status(devui_history_status_t *out)
{
    devui_conn_contract_t *k = s_contract;
    devui_contract_status_t st;
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof *out);
    if (k == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    k->ops->status(k, &st);
    if (st.series == 0u) { /* never 0 with a history */
        return ESP_ERR_NOT_FOUND;
    }
    out->state = st.mode == DEVUI_CONTRACT_MODE_ALL       ? DEVUI_HISTORY_ON
                 : st.mode == DEVUI_CONTRACT_MODE_OFFLINE ? DEVUI_HISTORY_OFFLINE
                                                          : DEVUI_HISTORY_WAITING;
    out->pending = st.pending;
    out->series = st.series;
    out->first = k->e.c->history_app ? st.unsent : st.first; /* the engine does not keep it for the app's */
    out->unsent = st.unsent;
    out->next = st.next;
    out->used = st.used;
    out->dropped = st.dropped;
    out->refused = st.refused;
    return ESP_OK;
}

devui_err_t devui_history_flush(uint32_t timeout_ms)
{
    const bool wait = s.task == NULL || xTaskGetCurrentTaskHandle() != s.task;
    const int64_t end = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    devui_conn_contract_t *k = s_contract;
    devui_history_status_t st;
    if (k == NULL) {
        return ESP_OK;
    }
    while (k->ops->flush(k, true)) { /* the SDK's task sends; true while an answer is missing */
        if (!wait || esp_timer_get_time() >= end) {
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(20) > 0 ? pdMS_TO_TICKS(20) : 1);
    }
    return devui_history_status(&st) == ESP_OK && st.pending ? ESP_ERR_INVALID_STATE : ESP_OK;
}

devui_err_t devui_history_give(uint32_t id, const void *records, size_t len, size_t *used)
{
    uint32_t took = 0;
    give_call_t g = {.id = id, .records = (const uint8_t *)records, .len = (uint32_t)len, .used = &took};
    devui_conn_contract_t *k = s_contract;
    devui_err_t rc;
    if (used != NULL) {
        *used = 0;
    }
    if (records == NULL && len > 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (k == NULL || !k->e.c->history_app) {
        return ESP_ERR_NOT_FOUND;
    }
    rc = call_task_with(EV_HISTORY_GIVE, (const uint8_t *)&g, sizeof g);
    if (used != NULL) {
        *used = took;
    }
    return rc;
}

bool devui_esp_restart_later(void (*restart)(void))
{
    devui_conn_contract_t *k = s_contract;
    if (k == NULL || !s.running) {
        return false;
    }
    if (xTaskGetCurrentTaskHandle() != s.task) {
        (void)devui_history_flush(DEVUI_ESP_HISTORY_FLUSH_MS);
        return false;
    }
    if (!devui_conn_contract_flush(s.conn)) {
        return false;
    }
    if (s_restart == NULL) {
        ESP_LOGI(TAG, "histórico: as amostras saem antes de reiniciar (até %u s)", DEVUI_ESP_HISTORY_FLUSH_MS / 1000u);
        s_restart_by = esp_timer_get_time() + (int64_t)DEVUI_ESP_HISTORY_FLUSH_MS * 1000;
        s_restart = restart;
    }
    return true;
}

devui_err_t devui_session_close(uint16_t session, uint16_t reason)
{
    app_ev_t a = {.e = {.kind = EV_SESSION_CLOSE, .code = session, .gen = reason}, .conn = s.live_conn};
    size_t i;
    bool found = false;
#if CONFIG_DEVUI_LOCAL
    if (session >= DEVUI_SESSION_LOCAL_MIN && session != DEVUI_SESSION_INVALID &&
        (reason == 0 || (reason >= 1000u && reason <= 4999u))) {
        if (!devui_esp_local_session(session, NULL)) {
            return ESP_ERR_NOT_FOUND;
        }
        return local_out(EV_LOCAL_CLOSE, 0, session, reason, 0, NULL, 0);
    }
#endif
    if (session == 0 || session > DEVUI_SESSION_CLOUD_MAX || (reason != 0 && (reason < 1000u || reason > 4999u))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s.status != DEVUI_STATUS_ONLINE || a.conn == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    taskENTER_CRITICAL(&s_lock);
    for (i = 0; i < DEVUI_ESP_MAX_SESSIONS; i++) {
        found = found || s.sessions[i].session == session;
    }
    taskEXIT_CRITICAL(&s_lock);
    if (!found) {
        return ESP_ERR_NOT_FOUND;
    }
    /* queued as a send is, from any task (the SDK's own, in a callback, included): what the app queued before it goes
     * first, a devui_reply to the session's request included */
    if (xQueueSend(s.q_app, &a, 0) != pdTRUE) {
        return ESP_ERR_NO_MEM;
    }
    /* forgotten here at once: devui_session_info answers ESP_ERR_NOT_FOUND from now on, and no event comes */
    taskENTER_CRITICAL(&s_lock);
    for (i = 0; i < DEVUI_ESP_MAX_SESSIONS; i++) {
        if (s.sessions[i].session == session) {
            s.sessions[i].session = 0;
            s.sessions[i].role = 0;
            s.sessions[i].kind = 0;
        }
    }
    taskEXIT_CRITICAL(&s_lock);
    return ESP_OK;
}

devui_err_t devui_pair_begin(void)
{
    return call_task(EV_PAIR_BEGIN);
}

devui_err_t devui_pair_confirm(void)
{
    return call_task(EV_PAIR_CONFIRM);
}

devui_err_t devui_factory_reset(void)
{
    if (s.task != NULL && xTaskGetCurrentTaskHandle() == s.task) {
        return reset_ask(); /* inside a callback */
    }
    if (s.task != NULL && s.running) {
        return call_task(EV_RESET);
    }
    return erase_stopped(); /* stopped, or never started: the cloud is told at the next connection */
}

devui_err_t devui_vault_psk_text(char *out, size_t size)
{
    if (out == NULL || size < DEVUI_VAULT_PSK_TEXT_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }
    out[0] = '\0';
#if CONFIG_DEVUI_VAULT
    if (!s.running || !s.cfg.vault) {
        return ESP_ERR_INVALID_STATE;
    }
    return call_task_with(EV_VAULT_TEXT, (const uint8_t *)out, size);
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

devui_err_t devui_vault_reset(bool new_psk)
{
#if CONFIG_DEVUI_VAULT
    if (!s.running || !s.cfg.vault) {
        return ESP_ERR_INVALID_STATE;
    }
    return call_task_with(EV_VAULT_RESET, NULL, new_psk ? 1u : 0u);
#else
    (void)new_psk;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

devui_err_t devui_vault_enroll(bool open)
{
#if CONFIG_DEVUI_VAULT
    if (!s.running || !s.cfg.vault) {
        return ESP_ERR_INVALID_STATE;
    }
    return call_task_with(EV_VAULT_ENROLL, NULL, open ? 1u : 0u);
#else
    (void)open;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

devui_err_t devui_local(void)
{
#if CONFIG_DEVUI_LOCAL
    if (s.task == NULL || !s.running) {
        return ESP_ERR_INVALID_STATE;
    }
    return call_task(EV_LOCAL_START); /* the password and the server, in the SDK's task (F3 T9.1, spec §13g) */
#else
    return ESP_ERR_NOT_SUPPORTED; /* a build without CONFIG_DEVUI_LOCAL */
#endif
}

devui_err_t devui_local_secret(char *out, size_t size)
{
#if CONFIG_DEVUI_LOCAL
    if (out == NULL || size < DEVUI_LOCAL_SECRET_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }
    return devui_esp_local_secret(out, size);
#else
    (void)out;
    (void)size;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

devui_err_t devui_local_secret_renew(void)
{
#if CONFIG_DEVUI_LOCAL
    if (s.task == NULL || !s.running || !devui_esp_local_running()) {
        return ESP_ERR_INVALID_STATE;
    }
    return call_task(EV_LOCAL_RENEW); /* the tabs close in the SDK's task, their events with them */
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

const char *devui_device_id(void)
{
    return s.conn != NULL ? s.conn->device_id_b32 : "";
}

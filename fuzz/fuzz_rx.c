/* libFuzzer target (T1.6): the frame codec, the TLV walk and the receiver, on both sides, and the device connection
 * from the open socket onwards; and the trust orders (F2 T10.3): the object's form and the ten steps of their check,
 * which run on bytes nobody signed yet, and what the device keeps of them. The input is a list of frames, each one
 * prefixed by its length (u16 LE); the first byte picks the side and the limits (0x81: the orders).
 * Build: cmake -DDEVUI_BUILD_FUZZ=ON with clang; run: ./fuzz_rx corpus/ -max_total_time=3600 */

#include "devui/devui_alarms.h"
#include "devui/devui_conn.h"
#include "devui/devui_proto.h"
#include "devui/devui_rx.h"
#include "devui/devui_trust.h"

#include "../tests/sha256.h"

#include <stdlib.h>
#include <string.h>

/* --- a do-nothing HAL for the connection --------------------------------------------------------------------------- */

static uint64_t clock_ms;

static int t_connect(void *c, const char *h, const char *id)
{
    (void)c;
    (void)h;
    (void)id;
    return DEVUI_OK;
}
static int t_send(void *c, const uint8_t *f, size_t n)
{
    (void)c;
    (void)f;
    (void)n;
    return DEVUI_OK;
}
static void t_close(void *c, uint16_t code)
{
    (void)c;
    (void)code;
}
static int c_random(void *c, uint8_t *o, size_t n)
{
    (void)c;
    memset(o, 0x5A, n);
    return DEVUI_OK;
}
static int c_sha256(void *c, const uint8_t *d, size_t n, uint8_t o[32])
{
    size_t i;
    (void)c;
    memset(o, 0, 32);
    for (i = 0; i < n; i++) {
        o[i % 32] ^= d[i]; /* not a hash; the fuzzer only needs the code path */
    }
    return DEVUI_OK;
}
static int c_pub(void *c, uint8_t o[65])
{
    (void)c;
    memset(o, 4, 65);
    return DEVUI_OK;
}
static int c_sign(void *c, const uint8_t h[32], uint8_t s[64])
{
    (void)c;
    memcpy(s, h, 32);
    memcpy(s + 32, h, 32);
    return DEVUI_OK;
}
static uint64_t k_now(void *c)
{
    (void)c;
    return clock_ms;
}

static void run_rx(devui_role_t role, uint8_t knobs, const uint8_t *data, size_t size)
{
    devui_rx_t rx;
    devui_rx_config_t cfg;
    devui_rx_config_default(&cfg, role);
    if (knobs & 0x10) {
        cfg.max_rx_frame = 64;
        cfg.max_rx_msg = 100;
    }
    cfg.max_sessions = (uint8_t)(knobs & 0x0F);
    devui_rx_init(&rx, &cfg);
    if (knobs & 0x20) {
        devui_rx_set_phase(&rx, DEVUI_PHASE_HANDSHAKE);
    }
    if (knobs & 0x40) {
        (void)devui_rx_open_session(&rx, 1);
        (void)devui_rx_open_session(&rx, 2);
        devui_rx_note_sent(&rx, 1, 500);
        devui_rx_set_bundle_want(&rx, true);
    }
    while (size >= 2) {
        size_t n = (size_t)(data[0] | (data[1] << 8));
        devui_rx_out_t out;
        uint8_t *frame;
        data += 2;
        size -= 2;
        if (n > size) {
            n = size;
        }
        /* an exact-size heap copy, so AddressSanitizer sees any read past the frame */
        frame = (uint8_t *)malloc(n > 0 ? n : 1);
        if (frame == NULL) {
            break;
        }
        if (n > 0) {
            memcpy(frame, data, n);
        }
        devui_rx_feed(&rx, frame, n, &out);
        if (out.kind == DEVUI_RX_DELIVER || out.kind == DEVUI_RX_CONTROL) {
            volatile uint8_t sink = 0;
            size_t i;
            for (i = 0; i < out.len; i++) {
                sink ^= out.data[i]; /* touch every byte handed out */
            }
            (void)sink;
        }
        if (out.kind == DEVUI_RX_CONTROL) {
            devui_tlv_iter_t it;
            devui_tlv_t t;
            volatile uint8_t sink = 0;
            devui_tlv_iter_init(&it, out.data, out.len);
            while (devui_tlv_next(&it, &t) == DEVUI_TLV_OK) {
                uint16_t i;
                for (i = 0; i < t.len; i++) {
                    sink ^= t.value[i]; /* every value byte, so a TLV that runs past the frame is seen */
                }
            }
            (void)sink;
        }
        free(frame);
        data += n;
        size -= n;
    }
    devui_rx_deinit(&rx);
}

/* What the phone's resources give the app (P96): every byte handed out is read. */
static void c_phone(void *ctx, const devui_conn_phone_t *e)
{
    volatile uint8_t sink = e->kind;
    size_t i;
    (void)ctx;
    for (i = 0; i < strlen(e->ref) + 1u; i++) {
        sink ^= (uint8_t)e->ref[i];
    }
    for (i = 0; e->user != NULL && i < 8u; i++) {
        sink ^= e->user[i];
    }
    (void)sink;
}

static bool c_alarm(void *ctx, uint16_t i, devui_conn_alarm_t *out)
{
    (void)ctx;
    out->id = i % 2u == 0u ? "a" : "b";
    out->text = "\"alarme\"";
    out->at = i + 1;
    return true;
}

static bool alarms_busy;
static void c_alarms(void *ctx, const devui_conn_alarms_result_t *r)
{
    volatile size_t sink = strlen(r->tag);
    (void)ctx;
    (void)sink;
    alarms_busy = false;
}

static void run_conn(const uint8_t *data, size_t size)
{
    static devui_conn_t conn;
    static devui_conn_alarms_t alarms;
    devui_conn_events_t ev;
    devui_hal_t hal;
    devui_conn_config_t cfg;
    memset(&hal, 0, sizeof hal);
    hal.transport.connect = t_connect;
    hal.transport.send = t_send;
    hal.transport.close = t_close;
    hal.crypto.random = c_random;
    hal.crypto.sha256 = c_sha256;
    hal.crypto.public_key = c_pub;
    hal.crypto.sign = c_sign;
    hal.clock.now_ms = k_now;
    memset(&cfg, 0, sizeof cfg);
    cfg.host = "gw.thingface.com";
    cfg.sdk_version = "0.0.0";
    cfg.chip = "esp32";
    cfg.max_rx_frame = 1024;
    cfg.max_rx_msg = 4096;
    cfg.session_window = 4096;
    cfg.max_tx_msg = 4096;
    cfg.max_sessions = 4;
    cfg.options = DEVUI_OPT_PHONE;
    memset(&ev, 0, sizeof ev);
    ev.phone = c_phone;
    memset(&alarms, 0, sizeof alarms);
    alarms.alarm = c_alarm;
    alarms.done = c_alarms;
    alarms_busy = false;
    clock_ms = 1;
    if (devui_conn_init(&conn, &hal, &cfg, &ev) != DEVUI_OK) {
        return;
    }
    devui_conn_start(&conn, DEVUI_START_WIFI_BACK);
    clock_ms += 3000;
    devui_conn_tick(&conn);
    devui_conn_on_open(&conn);
    while (size >= 2) {
        size_t n = (size_t)(data[0] | (data[1] << 8));
        uint8_t *frame;
        data += 2;
        size -= 2;
        if (n > size) {
            n = size;
        }
        frame = (uint8_t *)malloc(n > 0 ? n : 1);
        if (frame == NULL) {
            break;
        }
        if (n > 0) {
            memcpy(frame, data, n);
        }
        devui_conn_on_message(&conn, frame, n);
        free(frame);
        clock_ms += 20;
        devui_conn_tick(&conn);
        if (conn.state == DEVUI_CONN_READY) {
            uint8_t msg[300];
            memset(msg, 0x33, sizeof msg);
            (void)devui_conn_send(&conn, 0, DEVUI_F_TEXT, msg, n % sizeof msg);
            (void)devui_conn_notify(&conn, "a", 1, 1, 0, NULL, 0);
            if (!alarms_busy) {
                alarms_busy = devui_conn_alarms_set(&conn, &alarms, 40, n % 2u == 0u ? "v" : NULL) == DEVUI_OK;
            }
        }
        data += n;
        size -= n;
    }
    devui_conn_on_closed(&conn, (uint16_t)(size + 4000u));
    devui_conn_deinit(&conn);
}

/* --- the trust orders (F2 T10.3) ------------------------------------------------------------------------------------ */

/* the storage in memory, kept across the reboots of one input */
static struct {
    char key[16];
    uint8_t val[4400];
    size_t len;
    bool used;
} kv[12];
static bool kv_fail;

static int o_load(void *c, const char *key, void *buf, size_t *len)
{
    size_t i;
    (void)c;
    for (i = 0; i < sizeof kv / sizeof kv[0]; i++) {
        if (kv[i].used && strcmp(kv[i].key, key) == 0) {
            if (*len < kv[i].len) {
                return DEVUI_ERR;
            }
            memcpy(buf, kv[i].val, kv[i].len);
            *len = kv[i].len;
            return DEVUI_OK;
        }
    }
    return DEVUI_ERR_NOT_FOUND;
}

static int o_store(void *c, const char *key, const void *buf, size_t len)
{
    size_t i, free_i = sizeof kv / sizeof kv[0];
    (void)c;
    if (kv_fail || len > sizeof kv[0].val || strlen(key) >= sizeof kv[0].key) {
        return DEVUI_ERR;
    }
    for (i = 0; i < sizeof kv / sizeof kv[0]; i++) {
        if (kv[i].used && strcmp(kv[i].key, key) == 0) {
            break;
        }
        if (!kv[i].used && free_i == sizeof kv / sizeof kv[0]) {
            free_i = i;
        }
    }
    if (i == sizeof kv / sizeof kv[0]) {
        if (free_i == sizeof kv / sizeof kv[0]) {
            return DEVUI_ERR;
        }
        i = free_i;
        kv[i].used = true;
        memcpy(kv[i].key, key, strlen(key) + 1);
    }
    memcpy(kv[i].val, buf, len);
    kv[i].len = len;
    return DEVUI_OK;
}

static int o_sha256(void *c, const uint8_t *d, size_t n, uint8_t o[32])
{
    (void)c;
    test_sha256(d, n, o); /* a real one: the state of origin and the id are reachable */
    return DEVUI_OK;
}

/* not a P-256: a point is any 0x04 ‖ 64 B, and a signature verifies when its first byte is 0x5A (the seeds have
 * both), so the steps after the signature and what the device keeps are reached */
static int o_verify(void *c, const uint8_t key[65], const uint8_t hash[32], const uint8_t *sig)
{
    (void)c;
    if (key[0] != 0x04u) {
        return DEVUI_ERR;
    }
    (void)hash;
    return sig == NULL || sig[0] == 0x5Au ? DEVUI_OK : DEVUI_ERR;
}

static int trust_boot(devui_trust_t *t, const devui_hal_t *hal)
{
    static const uint8_t dev[16] = {0xe2, 0xc8, 0x99, 0x33, 0x5d, 0x91, 0x5a, 0x3f,
                                    0x25, 0x0e, 0x64, 0xab, 0x84, 0x6f, 0xed, 0xf3};
    static const uint8_t roots[2][32] = {
        {0x96, 0x63, 0x0f, 0x42, 0x89, 0xae, 0x95, 0x1c, 0x1a, 0x10, 0x65, 0x19, 0x46, 0x15, 0x0c, 0x77,
         0xbc, 0x36, 0xd2, 0x42, 0xed, 0xe1, 0x32, 0x8d, 0xe3, 0x43, 0x0f, 0x13, 0x1b, 0x2a, 0xf8, 0x81},
        {0xf2, 0x01, 0x0c, 0x88, 0xb7, 0x80, 0xfe, 0x22, 0x10, 0x76, 0x54, 0x16, 0xb6, 0xa6, 0x93, 0x9f,
         0x32, 0x3b, 0x59, 0x5b, 0x5e, 0xe9, 0x49, 0x9c, 0x81, 0x5e, 0xb3, 0x78, 0xe8, 0x0e, 0xca, 0x5c}};
    uint8_t keys[3][65];
    int i;
    for (i = 0; i < 3; i++) {
        memset(keys[i], 0x30 + i, 65);
        keys[i][0] = 0x04;
    }
    if (devui_trust_init(t, hal, (const uint8_t(*)[65])keys, "gw.thingface.com", roots, 2, dev, "prod-x") !=
        DEVUI_OK) {
        return DEVUI_ERR;
    }
    t->wait_s = 100;
    t->continuity_s = 1000;
    return DEVUI_OK;
}

/* Each frame: 0 B a reboot (init from the storage), 1 B operation (that byte × 10 s), 2 B the storage starts or stops
 * failing, 3 B a connection and its HELLO_ACK, more an order (as the cloud's or a local path's). The state is the
 * vectors' (their device, host and roots). */
static void run_trust(const uint8_t *data, size_t size)
{
    static devui_trust_t t;
    devui_hal_t hal;
    devui_trust_event_t ev;
    memset(kv, 0, sizeof kv);
    kv_fail = false;
    memset(&hal, 0, sizeof hal);
    hal.storage.load = o_load;
    hal.storage.store = o_store;
    hal.crypto.sha256 = o_sha256;
    hal.crypto.verify = o_verify;
    clock_ms = 1;
    if (trust_boot(&t, &hal) != DEVUI_OK) {
        return;
    }
    (void)devui_trust_tick(&t, &hal, clock_ms, &ev);
    while (size >= 2) {
        size_t n = (size_t)(data[0] | (data[1] << 8));
        uint8_t *frame;
        data += 2;
        size -= 2;
        if (n > size) {
            n = size;
        }
        frame = (uint8_t *)malloc(n > 0 ? n : 1); /* exact size, as above */
        if (frame == NULL) {
            break;
        }
        if (n > 0) {
            memcpy(frame, data, n);
        }
        if (n == 0) {
            if (trust_boot(&t, &hal) != DEVUI_OK) {
                free(frame);
                break;
            }
        } else if (n == 1) {
            clock_ms += (uint64_t)frame[0] * 10000u + 1000u;
        } else if (n == 2) {
            kv_fail = !kv_fail;
        } else if (n == 3) {
            (void)devui_trust_connecting(&t, &hal);
            (void)devui_trust_hello_ack(&t, &hal, &ev);
        } else {
            (void)devui_trust_order(&t, &hal, frame, n, 1792108800u, &ev);
            (void)devui_trust_connecting(&t, &hal);
        }
        (void)devui_trust_tick(&t, &hal, clock_ms, &ev);
        free(frame);
        data += n;
        size -= n;
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t knobs;
    if (size < 1) {
        return 0;
    }
    knobs = data[0];
    if (knobs == 0x81) {
        run_trust(data + 1, size - 1);
    } else if (knobs & 0x80) {
        run_conn(data + 1, size - 1);
    } else {
        run_rx((knobs & 0x01) ? DEVUI_ROLE_CLOUD : DEVUI_ROLE_DEVICE, knobs, data + 1, size - 1);
    }
    return 0;
}

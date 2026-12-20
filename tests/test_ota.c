/* The firmware update's engine (devui_ota_engine.c, T39.1 to T39.4, P87) through the real connection (devui_conn.c)
 * against a fake HAL and a fake platform: two app slots in memory, the boot partition, the rollback of the bootloader
 * and the PENDING_VERIFY. What needs a board (writing the flash, restarting for real) is the test (T41.1); here the
 * restart is a new devui_ota_init over the same storage and slots, as the board after a boot.
 * The three controls of the task list: a wrong signature leaves the inactive slot as it was (test_bad_signature), a bit
 * flipped in the slot after the end means no set_boot_partition (test_flip_after_end), and an is_healthy false reverts
 * and tells revertida (test_unhealthy_reverts). Each was seen failing with its check off by hand (report of T39). */

#include "devui/devui_conn.h"
#include "devui/devui_ota_engine.h"
#include "devui_ota_ed25519.h"
#include "devui_test.h"
#include "monocypher-ed25519.h"
#include "sha256.h"

#include <stdlib.h>

#define SLOT 8192u
#define IMG 3000u
#define CHIP 5u /* esp32c3 */
#define MAX_SENT 256

/* --- fake HAL --------------------------------------------------------------------------------------------------- */

typedef struct {
    uint8_t buf[DEVUI_CONN_TXBUF];
    size_t len;
} sent_t;

typedef struct {
    char key[16];
    uint8_t buf[512]; /* the NVS keeps far more; the record of the attachments (1.8.0) is 349 B */
    size_t len;
} kv_t;

static struct {
    uint64_t now;
    sent_t sent[MAX_SENT];
    int n_sent;
    kv_t kv[32];
    int n_kv;
    int closes;
    bool store_dead; /* the power is gone: nothing more reaches the storage (the cut of test_cut_at_promotion) */
} f;

static devui_hal_t hal;
static devui_conn_config_t cfg;
static devui_conn_events_t ev;
static devui_conn_t conn;

static int t_connect(void *ctx, const char *host, const char *id)
{
    (void)ctx;
    (void)host;
    (void)id;
    return DEVUI_OK;
}

static int t_send(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    if (f.n_sent < MAX_SENT && len <= DEVUI_CONN_TXBUF) {
        memcpy(f.sent[f.n_sent].buf, frame, len);
        f.sent[f.n_sent].len = len;
        f.n_sent++;
    }
    return DEVUI_OK;
}

static void t_close(void *ctx, uint16_t code)
{
    (void)ctx;
    (void)code;
    f.closes++;
}

static kv_t *kv_find(const char *key)
{
    int i;
    for (i = 0; i < f.n_kv; i++) {
        if (strcmp(f.kv[i].key, key) == 0) {
            return &f.kv[i];
        }
    }
    return NULL;
}

static int s_load(void *ctx, const char *key, void *buf, size_t *len)
{
    kv_t *k = kv_find(key);
    (void)ctx;
    if (k == NULL || *len < k->len) {
        return DEVUI_ERR_NOT_FOUND;
    }
    memcpy(buf, k->buf, k->len);
    *len = k->len;
    return DEVUI_OK;
}

static int s_store(void *ctx, const char *key, const void *buf, size_t len)
{
    kv_t *k = kv_find(key);
    (void)ctx;
    if (f.store_dead) {
        return DEVUI_ERR;
    }
    if (strlen(key) > 15u || len > sizeof k->buf) {
        return DEVUI_ERR; /* the NVS's limits */
    }
    if (k == NULL) {
        if (f.n_kv >= 32) {
            return DEVUI_ERR;
        }
        k = &f.kv[f.n_kv++];
        snprintf(k->key, sizeof k->key, "%s", key);
    }
    memcpy(k->buf, buf, len);
    k->len = len;
    return DEVUI_OK;
}

/* the warnings logged, joined, for the tests that tell causes apart by them */
static char warns[2048];

static void l_write(void *ctx, devui_log_level_t level, const char *msg)
{
    size_t n = strlen(warns);
    (void)ctx;
    if (level == DEVUI_LOG_WARN && n + strlen(msg) + 2 < sizeof warns) {
        snprintf(warns + n, sizeof warns - n, "%s\n", msg);
    }
}

static int c_random(void *ctx, uint8_t *out, size_t n)
{
    size_t i;
    (void)ctx;
    for (i = 0; i < n; i++) {
        out[i] = (uint8_t)(i * 7u + 1u);
    }
    return DEVUI_OK;
}

static int c_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    (void)ctx;
    test_sha256(data, n, out);
    return DEVUI_OK;
}

static int c_pubkey(void *ctx, uint8_t out[65])
{
    int i;
    (void)ctx;
    out[0] = 0x04;
    for (i = 1; i < 65; i++) {
        out[i] = (uint8_t)i;
    }
    return DEVUI_OK;
}

static int c_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    (void)ctx;
    memcpy(sig, hash, 32);
    memcpy(sig + 32, hash, 32);
    return DEVUI_OK;
}

static uint64_t k_now(void *ctx)
{
    (void)ctx;
    return f.now;
}

/* --- fake platform: two app slots, the boot partition, the bootloader's rollback ---------------------------------- */

static struct {
    uint8_t slot[2][SLOT];
    int running, boot;
    bool rollback, pending_verify, new_unverified;
    bool valid_slot[2]; /* ESP_OTA_IMG_VALID of each slot: mark_valid, or the app's own confirmation */
    int ws;
    size_t wlen;
    int begins, writes, ends, aborts, set_boots, mark_valids, reverts, restarts, url_starts;
    int yields, port_reads; /* 1.3.0: the core given away at the promotion; the port's read_sha256 */
    int flip_after_end;
    int cut_at_set_boot; /* the power goes at the set_boot: 1 just after the boot partition changed, 2 just before */
    int hash_open;       /* hash_begin less hash_end: 0 whenever no SHA-256 is under way */
    int mark_valid_fail; /* the next mark_valid calls that fail (the otadata not written) */
    bool url_busy;       /* the task of the download before still closes its TLS: url_start refuses */
    int32_t end_rc;
    char url[2100];
    test_sha256_ctx_t sha;
} p;

static void p_state(void *ctx, devui_ota_platform_t *out)
{
    (void)ctx;
    out->rollback = p.rollback;
    out->pending_verify = p.pending_verify;
    out->new_unverified = p.new_unverified;
    out->valid = p.valid_slot[p.running];
    out->promoted = p.boot != p.running;
    out->space = SLOT;
    snprintf(out->partition, sizeof out->partition, "%s", p.running == 0 ? "ota_0" : "ota_1");
}

static int32_t p_begin(void *ctx, uint32_t size)
{
    (void)ctx;
    p.begins++;
    if (size > SLOT) {
        return 0x1503;
    }
    p.ws = 1 - p.running;
    p.wlen = 0;
    return 0;
}

static int32_t p_write(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    p.writes++;
    if (p.wlen + n > SLOT) {
        return 0x1504;
    }
    memcpy(p.slot[p.ws] + p.wlen, d, n);
    p.wlen += n;
    return 0;
}

static int32_t p_end(void *ctx)
{
    (void)ctx;
    p.ends++;
    if (p.flip_after_end) {
        p.slot[p.ws][100] ^= 0x10u; /* a bit flipped in the flash after the end (the injection of T39.2) */
    }
    return p.end_rc;
}

static void p_abort(void *ctx)
{
    (void)ctx;
    p.aborts++;
}

static int32_t p_read(void *ctx, uint32_t off, uint8_t *buf, size_t n)
{
    (void)ctx;
    memcpy(buf, p.slot[1 - p.running] + off, n);
    return 0;
}

static int32_t p_set_boot(void *ctx)
{
    (void)ctx;
    p.set_boots++;
    p.valid_slot[1 - p.running] = false; /* the new image, not confirmed */
    if (p.cut_at_set_boot != 2) {
        p.boot = 1 - p.running;
    }
    f.store_dead = p.cut_at_set_boot != 0;
    return 0;
}

static int32_t p_mark_valid(void *ctx)
{
    (void)ctx;
    p.mark_valids++;
    if (p.mark_valid_fail > 0) {
        p.mark_valid_fail--;
        return 0x105; /* ESP_ERR_NOT_FOUND, say; the image stays PENDING_VERIFY */
    }
    p.pending_verify = false;
    p.valid_slot[p.running] = true;
    return 0;
}

static int32_t p_revert(void *ctx)
{
    (void)ctx;
    p.reverts++;
    p.boot = 1 - p.running; /* back to the other slot, the image before; the test restarts the board */
    return 0;
}

static void p_restart(void *ctx)
{
    (void)ctx;
    p.restarts++;
}

static bool p_running_id(void *ctx, uint8_t out[32])
{
    (void)ctx;
    test_sha256(p.slot[p.running], SLOT, out);
    return true;
}

static bool p_slot_id(void *ctx, uint8_t out[32])
{
    (void)ctx;
    test_sha256(p.slot[1 - p.running], SLOT, out);
    return true;
}

static int32_t p_url_start(void *ctx, const char *url, size_t len)
{
    (void)ctx;
    if (p.url_busy) {
        return 0x103; /* ESP_ERR_INVALID_STATE: the port's p_url_start while its task still runs */
    }
    p.url_starts++;
    memcpy(p.url, url, len < sizeof p.url - 1 ? len : sizeof p.url - 1);
    p.url[len < sizeof p.url - 1 ? len : sizeof p.url - 1] = '\0';
    return 0;
}

static bool p_url_busy(void *ctx)
{
    (void)ctx;
    return p.url_busy;
}

static void p_yield(void *ctx)
{
    (void)ctx;
    p.yields++;
}

/* the port's read back (1.3.0, the ESP-IDF's in blocks of 4 KB): the SHA-256 of the slot just written */
static int32_t p_read_sha(void *ctx, uint32_t size, uint8_t out[32])
{
    (void)ctx;
    p.port_reads++;
    if (size > SLOT) {
        return 0x102;
    }
    test_sha256(p.slot[1 - p.running], size, out);
    return 0;
}

static void p_hb(void *ctx)
{
    (void)ctx;
    p.hash_open++;
    test_sha256_init(&p.sha);
}

static void p_hu(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    test_sha256_update(&p.sha, d, n);
}

static void p_he(void *ctx, uint8_t out[32])
{
    (void)ctx;
    p.hash_open--;
    test_sha256_final(&p.sha, out);
}

/* --- the release: a key pair of test, an image of the chip, the artifact ------------------------------------------ */

static uint8_t sk[64], pk[32], sk_other[64], pk_other[32];
static uint8_t image[IMG], image_sha[32];
static uint8_t art[DEVUI_FW_HEADER_LEN + IMG];
static devui_ota_t eng;
static devui_ota_config_t ocfg;
static uint32_t ocfg_stall_ms; /* the stall_ms of the configuration (1.23.0); 0: the SDK's */
static devui_ota_port_t oport;
static devui_ota_hooks_t ohooks;
static struct {
    int healthy; /* is_healthy's answer */
    int healthy_calls;
    int on_offer; /* on_offer's answer */
    uint32_t retry;
    int ready_calls;
    int on_ready; /* on_ready's answer */
} app;

/* the envelope's chip, when not the board's (0: CHIP) */
static uint16_t envelope_chip;

static void make_image(uint8_t seed)
{
    uint32_t i;
    for (i = 0; i < IMG; i++) {
        image[i] = (uint8_t)(i * 31u + seed);
    }
    image[0] = DEVUI_FW_IMAGE_MAGIC;
    devui_put_u16(image + 12, CHIP);
    test_sha256(image, IMG, image_sha);
}

/* the cloud's envelope (firmware-1.md §3, §4), signed with key */
static void make_artifact(uint32_t release, uint32_t secver, const uint8_t *signer_sk, const uint8_t *named_pk)
{
    devui_fw_header_t h;
    uint8_t msg[DEVUI_FW_SIGNED_MSG_LEN];
    memset(&h, 0, sizeof h);
    h.format = 1;
    h.header_len = DEVUI_FW_HEADER_LEN;
    h.chip = envelope_chip != 0u ? envelope_chip : CHIP;
    h.security_version = secver;
    h.release = release;
    h.image_size = IMG;
    memcpy(h.image_sha256, image_sha, 32);
    (void)devui_fw_key_id(&hal.crypto, named_pk, h.key_id);
    h.version_len = 5;
    memcpy(h.version, "1.4.0", 5);
    devui_fw_header_fields(&h, art);
    devui_fw_signed_message(art, msg);
    crypto_ed25519_sign(art + DEVUI_FW_SIGNED_LEN, signer_sk, msg, sizeof msg);
    memcpy(art + DEVUI_FW_HEADER_LEN, image, IMG);
}

static bool a_healthy(void *ctx)
{
    (void)ctx;
    app.healthy_calls++;
    return app.healthy != 0;
}

static int a_offer(void *ctx, const devui_fw_offer_t *o, uint32_t *retry)
{
    (void)ctx;
    (void)o;
    *retry = app.retry;
    return app.on_offer;
}

static int a_ready(void *ctx, uint32_t release)
{
    (void)ctx;
    (void)release;
    app.ready_calls++;
    return app.on_ready;
}

static const uint8_t *keys_ring;
/* the ESP8266's profile (T43.2): the channel mode only, its window, and no image to go back to */
static struct {
    bool on;
    uint32_t window;
} b8266;
/* the ESP32's channel_only (0.5.0): the channel mode only, with the bootloader's rollback */
static bool chan_only;
/* the port reads the slot back itself (1.3.0, read_sha256) */
static bool port_sha;
/* the board knows its chip's revision (1.4.0, the variants' guard) */
static bool rev_known;
static uint16_t board_rev;
/* the attachments' port (1.7.0), defined with their tests */
static bool ax_board;
static uint8_t ax_url_buf[4096];
static int32_t p_ax_slot(void *ctx, const char *name, uint8_t slot, uint32_t *cap, uint8_t *header);
static int32_t p_ax_begin(void *ctx, const char *name, uint8_t slot, uint32_t size);
static void dest_hooks(void); /* the app's destination of the attachments (1.8.0), when on */
static void dest_reset(void);
static int32_t p_ax_write(void *ctx, const uint8_t *d, size_t n);
static int32_t p_ax_read_sha(void *ctx, uint32_t size, uint8_t out[32]);
static int32_t p_ax_commit(void *ctx, const uint8_t *header);
static bool p_ax_same(void *ctx, const char *name_a, uint8_t slot_a, const char *name_b, uint8_t slot_b);

/* the board as at a boot: the engine reads the storage and the platform, then the connection */
static int boot(void)
{
    int rc;
    memset(&ocfg, 0, sizeof ocfg);
    ocfg.keys = (const uint8_t(*)[32])keys_ring;
    ocfg.n_keys = 1;
    ocfg.chip = CHIP;
    ocfg.modes = DEVUI_FW_CAP_URL | DEVUI_FW_CAP_CHANNEL;
    if (b8266.on) {
        ocfg.modes = DEVUI_FW_CAP_CHANNEL;
        ocfg.window = b8266.window;
        ocfg.no_way_back = true;
    }
    if (chan_only) {
        ocfg.modes = DEVUI_FW_CAP_CHANNEL;
    }
    ocfg.stall_ms = ocfg_stall_ms;
    ocfg.chip_rev_known = rev_known;
    ocfg.chip_rev = board_rev;
    memset(&oport, 0, sizeof oport);
    oport.state = p_state;
    oport.begin = p_begin;
    oport.write = p_write;
    oport.end = p_end;
    oport.abort = p_abort;
    oport.read = p_read;
    oport.set_boot = p_set_boot;
    oport.mark_valid = p_mark_valid;
    oport.revert = p_revert;
    oport.restart = p_restart;
    oport.running_id = p_running_id;
    oport.slot_id = p_slot_id;
    oport.url_start = p_url_start;
    oport.url_busy = p_url_busy;
    oport.hash_begin = p_hb;
    oport.hash_update = p_hu;
    oport.hash_end = p_he;
    oport.yield = p_yield;
    if (port_sha) {
        oport.read_sha256 = p_read_sha;
    }
    if (ax_board) {
        ocfg.url_buf = ax_url_buf;
        ocfg.url_buf_len = sizeof ax_url_buf;
        oport.ax_slot = p_ax_slot;
        oport.ax_begin = p_ax_begin;
        oport.ax_write = p_ax_write;
        oport.ax_read_sha256 = p_ax_read_sha;
        oport.ax_commit = p_ax_commit;
        oport.ax_same = p_ax_same;
    }
    memset(&ohooks, 0, sizeof ohooks);
    ohooks.is_healthy = a_healthy;
    ohooks.on_offer = a_offer;
    ohooks.on_ready = NULL;
    dest_hooks();
    rc = devui_ota_init(&eng, &hal, &ocfg, &oport, &ohooks);
    if (rc != DEVUI_OK) {
        return rc;
    }
    cfg.fw = devui_ota_conn_hooks(&eng);
    return devui_conn_init(&conn, &hal, &cfg, &ev);
}

/* the board restarts into the boot partition (the bootloader's choice) */
static void restart_board(void)
{
    devui_conn_deinit(&conn);
    p.running = p.boot;
    CHECK(boot() == DEVUI_OK);
}

/* --- frames ------------------------------------------------------------------------------------------------------- */

static void feed(uint8_t type, uint8_t flags, uint16_t session, uint32_t id, const uint8_t *pl, size_t n)
{
    uint8_t *b = (uint8_t *)malloc(DEVUI_HDR_SIZE + n);
    devui_hdr_t h;
    if (b == NULL) {
        return;
    }
    h.type = type;
    h.flags = flags;
    h.session = session;
    h.id = id;
    devui_hdr_encode(&h, b);
    if (n > 0) {
        memcpy(b + DEVUI_HDR_SIZE, pl, n);
    }
    devui_conn_on_message(&conn, b, DEVUI_HDR_SIZE + n);
    free(b);
}

static const uint8_t NONCE[32] = {1, 2, 3};
static const uint8_t CONNID[8] = {0xC0};
static uint32_t down_id; /* the cloud's id sequence on this connection */

static void to_ready(uint16_t quota_msgs)
{
    uint8_t pl[80];
    size_t u = 0;
    uint8_t one = 1, t[8], b2[2], b4[4];
    devui_conn_start(&conn, DEVUI_START_DELIBERATE);
    f.now += 3000;
    devui_conn_tick(&conn);
    devui_conn_on_open(&conn);
    devui_put_u64(t, 1791900000000ull);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_NONCE, NONCE, 32);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_CONN_ID, CONNID, 8);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_SERVER_TIME_MS, t, 8);
    feed(DEVUI_T_CHALLENGE, 0, 0, 1, pl, u);
    u = 0;
    devui_put_u16(b2, 4096);
    devui_put_u32(b4, 65536);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_OWNED, &one, 1);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_MAX_TX_FRAME, b2, 2);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_UPLINK_WINDOW, b4, 4);
    if (quota_msgs != 0u) {
        devui_put_u16(b2, quota_msgs);
        (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_QUOTA_MSGS_PER_S, b2, 2);
    }
    feed(DEVUI_T_HELLO_ACK, 0, 0, 2, pl, u);
    down_id = 2;
    CHECK(conn.state == DEVUI_CONN_READY);
}

static void drop_link(void)
{
    devui_conn_on_closed(&conn, 1006);
}

static bool find_tlv(const uint8_t *pl, size_t n, uint8_t type, devui_tlv_t *out)
{
    devui_tlv_iter_t it;
    devui_tlv_iter_init(&it, pl, n);
    while (devui_tlv_next(&it, out) == DEVUI_TLV_OK) {
        if (out->type == type) {
            return true;
        }
    }
    return false;
}

/* the last HELLO the board sent */
static const sent_t *last_hello(void)
{
    int i;
    for (i = f.n_sent - 1; i >= 0; i--) {
        if (f.sent[i].buf[0] == DEVUI_T_HELLO) {
            return &f.sent[i];
        }
    }
    return NULL;
}

static bool hello_tlv(uint8_t type, devui_tlv_t *t)
{
    const sent_t *h = last_hello();
    return h != NULL && find_tlv(h->buf + DEVUI_HDR_SIZE, h->len - DEVUI_HDR_SIZE, type, t);
}

/* the FW_STATUS frames sent from index `from` on: "1", "2:7", "3:40", "4", "7:12" (state, and its TLV), joined by ' ' */
static void statuses(int from, char *out, size_t cap)
{
    int i;
    out[0] = '\0';
    for (i = from; i < f.n_sent; i++) {
        const uint8_t *pl = f.sent[i].buf + DEVUI_HDR_SIZE;
        size_t n = f.sent[i].len - DEVUI_HDR_SIZE;
        devui_tlv_t st, x;
        char one[24];
        if (f.sent[i].buf[0] != DEVUI_T_FW_STATUS || !find_tlv(pl, n, DEVUI_TLV_FW_STATE, &st)) {
            continue;
        }
        if (st.value[0] == DEVUI_FW_DOWNLOADING) {
            continue; /* the progress has its own test */
        }
        if (find_tlv(pl, n, DEVUI_TLV_FW_REASON, &x) || find_tlv(pl, n, DEVUI_TLV_FW_ERROR, &x)) {
            snprintf(one, sizeof one, "%u:%u", st.value[0], x.value[0]);
        } else {
            snprintf(one, sizeof one, "%u", st.value[0]);
        }
        if (strlen(out) + strlen(one) + 2 < cap) {
            if (out[0] != '\0') {
                strcat(out, " ");
            }
            strcat(out, one);
        }
    }
}

static int count_type(int from, uint8_t type)
{
    int i, n = 0;
    for (i = from; i < f.n_sent; i++) {
        n += f.sent[i].buf[0] == type;
    }
    return n;
}

static void offer(uint32_t release, uint8_t mode, uint32_t secver, const uint8_t *named_pk, uint32_t size)
{
    uint8_t pl[400], id[8], b4[4];
    size_t u = 0;
    static const char url[] = "https://conta.r2.cloudflarestorage.com/fw/7.dvfw?X-Amz-Signature=5a5a";
    devui_put_u32(b4, release);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_RELEASE, b4, 4);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_MODE, &mode, 1);
    devui_put_u32(b4, size);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_SIZE, b4, 4);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_SHA256, image_sha, 32);
    devui_put_u32(b4, secver);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_SECURITY_VERSION, b4, 4);
    (void)devui_fw_key_id(&hal.crypto, named_pk, id);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_KEY_ID, id, 8);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_VERSION, "1.4.0", 5);
    if (mode == DEVUI_FW_MODE_URL) {
        (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_URL, url, (uint16_t)(sizeof url - 1u));
    }
    feed(DEVUI_T_FW_OFFER, 0, 0, ++down_id, pl, u);
}

/* the URL mode's bytes, in pieces of 700, then the end of the stream */
static void url_download(size_t upto)
{
    size_t at = 0;
    while (at < upto) {
        size_t n = upto - at < 700u ? upto - at : 700u;
        if (devui_ota_feed(&eng, art + at, n) != 0u) {
            devui_conn_tick(&conn); /* the falhou goes out from the SDK's task */
            return;
        }
        at += n;
        f.now += 100;
        devui_conn_tick(&conn);
    }
    devui_ota_url_end(&eng, 0, 0);
    devui_conn_tick(&conn);
}

static void reset_all(void)
{
    memset(&f, 0, sizeof f);
    memset(&p, 0, sizeof p);
    memset(&app, 0, sizeof app);
    memset(&b8266, 0, sizeof b8266);
    chan_only = false;
    ocfg_stall_ms = 0;
    port_sha = false;
    ax_board = false;
    dest_reset();
    rev_known = false;
    board_rev = 0;
    envelope_chip = 0;
    app.healthy = 1;
    f.now = 1000;
    memset(p.slot[0], 0xA5, SLOT); /* the image running, as flashed by cable */
    memset(p.slot[1], 0x5A, SLOT); /* the inactive slot */
    p.running = 0;
    p.boot = 0;
    p.rollback = true;
    memset(&hal, 0, sizeof hal);
    hal.transport.connect = t_connect;
    hal.transport.send = t_send;
    hal.transport.close = t_close;
    hal.storage.load = s_load;
    hal.storage.store = s_store;
    hal.crypto.random = c_random;
    hal.crypto.sha256 = c_sha256;
    hal.crypto.public_key = c_pubkey;
    hal.crypto.sign = c_sign;
    hal.crypto.ed25519_verify = devui_ota_ed25519_verify;
    hal.clock.now_ms = k_now;
    hal.log.write = l_write;
    memset(&cfg, 0, sizeof cfg);
    cfg.host = "gw.thingface.com";
    cfg.sdk_version = "0.1.1";
    cfg.chip = "esp32c3";
    cfg.max_rx_frame = 1024;
    cfg.max_rx_msg = 4096;
    cfg.session_window = 4096;
    cfg.max_tx_msg = 4096;
    cfg.max_sessions = 4;
    memset(&ev, 0, sizeof ev);
    keys_ring = pk;
    make_image(3);
    make_artifact(7, 2, sk, pk);
    CHECK(boot() == DEVUI_OK);
}

static void slot_hash(int s, uint8_t out[32])
{
    test_sha256(p.slot[s], SLOT, out);
}

/* --- tests -------------------------------------------------------------------------------------------------------- */

/* T39.4: the capabilities in the HELLO, from the platform's state; and the control: no rollback in the bootloader, no
 * ROLLBACK bit (the portal shows "sem rollback") */
static void test_hello_caps(void)
{
    devui_tlv_t t;
    uint8_t id[8];
    reset_all();
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && t.len == 4);
    CHECK(devui_get_u32(t.value) == (DEVUI_FW_CAP_OTA | DEVUI_FW_CAP_URL | DEVUI_FW_CAP_CHANNEL | DEVUI_FW_CAP_ROLLBACK));
    CHECK(hello_tlv(DEVUI_TLV_FW_PARTITION, &t) && t.len == 5 && memcmp(t.value, "ota_0", 5) == 0);
    CHECK(hello_tlv(DEVUI_TLV_FW_SPACE, &t) && devui_get_u32(t.value) == SLOT);
    (void)devui_fw_key_id(&hal.crypto, pk, id);
    CHECK(hello_tlv(DEVUI_TLV_FW_KEY_ID, &t) && t.len == 8 && memcmp(t.value, id, 8) == 0);
    CHECK(hello_tlv(DEVUI_TLV_FW_SECURITY_VERSION, &t) && devui_get_u32(t.value) == 0u);
    CHECK(!hello_tlv(DEVUI_TLV_FW_RELEASE, &t)); /* flashed by cable: no release of the OTA */
    CHECK(!hello_tlv(DEVUI_TLV_FW_LAST, &t));
    /* the HELLO's SIGNATURE is still its last TLV, after the OTA's */
    {
        const sent_t *h = last_hello();
        CHECK(h != NULL && h->buf[h->len - 64 - 3] == DEVUI_TLV_SIGNATURE);
    }
    drop_link();
    p.rollback = false; /* a bootloader built without BOOTLOADER_APP_ROLLBACK_ENABLE */
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && (devui_get_u32(t.value) & DEVUI_FW_CAP_ROLLBACK) == 0u);
    devui_conn_deinit(&conn);
}

/* T39.1/T39.2: the URL mode end to end on the host: aceitou, the bytes, pronta, the promotion; the image is in the
 * inactive slot byte for byte; with no on_ready the board restarts by itself */
static void test_url_good(void)
{
    char st[128];
    int from;
    reset_all();
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    CHECK(p.url_starts == 1 && strncmp(p.url, "https://conta.r2", 16) == 0);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    CHECK(p.set_boots == 1 && p.boot == 1);
    CHECK(memcmp(p.slot[1], image, IMG) == 0);
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_PROMOTED);
    /* the floor does not rise at the promotion (firmware-1.md §6) */
    CHECK(eng.floor == 0u);
    f.now += 1000;
    devui_conn_tick(&conn);
    CHECK(p.restarts == 0);
    f.now += 2000;
    devui_conn_tick(&conn);
    CHECK(p.restarts == 1);
    /* PROMOTED in the HELLO of a reconnection before the restart */
    drop_link();
    to_ready(0);
    {
        devui_tlv_t t;
        CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && (devui_get_u32(t.value) & DEVUI_FW_CAP_PROMOTED) != 0u);
        CHECK(hello_tlv(DEVUI_TLV_FW_LAST, &t) && t.len == 6 && devui_get_u32(t.value) == 7u && t.value[4] == 4u);
    }
    devui_conn_deinit(&conn);
}

/* control 1 (T39.1): signed with a key out of the ring under the ring's fingerprint: refused before the first write,
 * the inactive slot with the same hash before and after */
static void test_bad_signature(void)
{
    uint8_t before[32], after[32];
    char st[128];
    int from;
    reset_all();
    make_artifact(7, 2, sk_other, pk); /* names the ring's key, signed by another */
    to_ready(0);
    slot_hash(1, before);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    slot_hash(1, after);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:6");
    CHECK(memcmp(before, after, 32) == 0);
    CHECK(p.begins == 0 && p.writes == 0 && p.set_boots == 0);
    devui_conn_deinit(&conn);
}

/* 1.2.0: the progress for the app's screen, phase by phase: idle all 0; accepted with no byte, the offer's size; the
 * header not read, still the offer's; halfway 50 %; promoted 100 %; after the restart, confirming at 100 % with the
 * release; a failure back to idle with no count left */
static void test_progress(void)
{
    devui_ota_progress_t pr;
    const uint32_t total = DEVUI_FW_HEADER_LEN + IMG;
    reset_all();
    to_ready(0);
    memset(&pr, 0xA5, sizeof pr);
    devui_ota_read_progress(&eng, &pr);
    CHECK(pr.phase == DEVUI_OTA_IDLE && pr.release == 0u && pr.received == 0u && pr.total == 0u && pr.percent == 0u);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    devui_ota_read_progress(&eng, &pr);
    CHECK(pr.phase == DEVUI_OTA_DOWNLOADING && pr.release == 7u && pr.received == 0u && pr.total == total &&
          pr.percent == 0u);
    CHECK(devui_ota_feed(&eng, art, 100) == 0u); /* inside the header: its size not read yet */
    CHECK(eng.total == total); /* 1.7.0: the offer's size from the accept (with the attachments', none here) */
    devui_ota_read_progress(&eng, &pr);
    CHECK(pr.received == 100u && pr.total == total && pr.percent == 100u * 100u / total);
    CHECK(devui_ota_feed(&eng, art + 100, total / 2u - 100u) == 0u);
    CHECK(eng.total == total); /* the header's size from here on */
    devui_ota_read_progress(&eng, &pr);
    CHECK(pr.received == total / 2u && pr.total == total && pr.percent == 50u);
    CHECK(devui_ota_feed(&eng, art + total / 2u, total - total / 2u - 1u) == 0u);
    devui_ota_read_progress(&eng, &pr);
    CHECK(pr.received == total - 1u && pr.percent == 99u);
    CHECK(devui_ota_feed(&eng, art + total - 1u, 1u) == 0u);
    devui_ota_read_progress(&eng, &pr);
    CHECK(pr.phase == DEVUI_OTA_DOWNLOADING && pr.received == total && pr.percent == 100u); /* checking the slot */
    devui_ota_url_end(&eng, 0, 0);
    devui_conn_tick(&conn);
    devui_ota_read_progress(&eng, &pr);
    CHECK(pr.phase == DEVUI_OTA_PROMOTED && pr.release == 7u && pr.received == total && pr.total == total &&
          pr.percent == 100u);
    p.pending_verify = true;
    restart_board();
    devui_ota_read_progress(&eng, &pr);
    CHECK(pr.phase == DEVUI_OTA_CONFIRMING && pr.release == 7u && pr.received == 0u && pr.total == 0u &&
          pr.percent == 100u);
    devui_conn_deinit(&conn);
    /* a failure halfway: back to idle, the count gone */
    reset_all();
    make_artifact(7, 2, sk_other, pk); /* signed by another key: refused when the header is read */
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    devui_ota_read_progress(&eng, &pr);
    CHECK(pr.phase == DEVUI_OTA_IDLE && pr.release == 0u && pr.received == 0u && pr.total == 0u && pr.percent == 0u);
    devui_conn_deinit(&conn);
}

/* control 2 (T39.2): a bit flipped in the slot after esp_ota_end: the read back sees it, no set_boot_partition */
static void test_flip_after_end(void)
{
    char st[128];
    int from;
    reset_all();
    to_ready(0);
    p.flip_after_end = 1;
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:12");
    CHECK(p.ends == 1 && p.set_boots == 0 && p.boot == 0);
    /* the slot dropped after the end too (T43.2): the ESP8266's Updater would otherwise keep the image, which its own
     * end stages for the eboot */
    CHECK(p.aborts == 1);
    devui_conn_deinit(&conn);
}

/* the FW_DETAIL of the last FW_STATUS sent since from; 0xFFFFFFFF with none */
static uint32_t last_detail(int from)
{
    uint32_t d = 0xFFFFFFFFu;
    int i;
    for (i = from; i < f.n_sent; i++) {
        devui_tlv_t x;
        if (f.sent[i].buf[0] == DEVUI_T_FW_STATUS &&
            find_tlv(f.sent[i].buf + DEVUI_HDR_SIZE, f.sent[i].len - DEVUI_HDR_SIZE, DEVUI_TLV_FW_DETAIL, &x)) {
            d = devui_get_u32(x.value);
        }
    }
    return d;
}

/* the image with the range of revisions min..max in its esp_image_header_t (15 and 17), signed as release 7 */
static void image_for_revisions(uint16_t min, uint16_t max)
{
    devui_put_u16(image + 15, min);
    devui_put_u16(image + 17, max);
    test_sha256(image, IMG, image_sha);
    make_artifact(7, 2, sk, pk);
}

/* 1.4.0 (D7 of the variants of 20/11): the board that knows its chip's revision refuses, before the first byte written,
 * the image whose range does not hold it (falhou, chip 7, the revision in the FW_DETAIL), with nothing begun; the image of
 * its range goes; a maximum of 0 or 0xFFFF is open; the board that does not know its revision (an older port) does not
 * check */
static void test_revision_guard(void)
{
    char st[128];
    int from;
    reset_all();
    rev_known = true;
    board_rev = 302;
    image_for_revisions(0, 199);
    restart_board();
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:7");
    CHECK(last_detail(from) == 302u);
    CHECK(p.begins == 0 && p.writes == 0 && p.set_boots == 0);
    devui_conn_deinit(&conn);

    reset_all();
    rev_known = true;
    board_rev = 302;
    image_for_revisions(300, 399);
    restart_board();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    CHECK(p.set_boots == 1 && devui_ota_phase(&eng) == DEVUI_OTA_PROMOTED);
    devui_conn_deinit(&conn);

    reset_all();
    rev_known = true;
    board_rev = 302;
    image_for_revisions(300, 0); /* no maximum */
    restart_board();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    CHECK(p.set_boots == 1);
    devui_conn_deinit(&conn);

    /* an envelope of another chip (step 4): chip 7 too, but with no FW_DETAIL (the revision is not the reason) */
    reset_all();
    rev_known = true;
    board_rev = 302;
    envelope_chip = (uint16_t)(CHIP + 1u);
    image_for_revisions(300, 399);
    restart_board();
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:7");
    CHECK(last_detail(from) == 0xFFFFFFFFu);
    devui_conn_deinit(&conn);

    reset_all();
    image_for_revisions(0, 199); /* the revision not known: no check */
    restart_board();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    CHECK(p.set_boots == 1);
    devui_conn_deinit(&conn);
}

/* 1.3.0 (S2, a P4 image of 4.3 MB): the promotion gives the core to the other tasks between its passes (after
 * the end, after the read back, before the set_boot); with the port's read_sha256 (the ESP-IDF's, in blocks of 4 KB),
 * the read back is the port's, and a bit flipped after the end is still caught (hash, 12): not promoted */
static void test_promote_yields(void)
{
    char st[128];
    int from;
    reset_all();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    CHECK(p.set_boots == 1 && p.yields == 3 && p.port_reads == 0);
    devui_conn_deinit(&conn);

    reset_all();
    port_sha = true;
    restart_board();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    CHECK(p.set_boots == 1 && p.yields == 3 && p.port_reads == 1);
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_PROMOTED);
    devui_conn_deinit(&conn);

    reset_all();
    port_sha = true;
    restart_board();
    to_ready(0);
    p.flip_after_end = 1;
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:12");
    CHECK(p.port_reads == 1 && p.set_boots == 0 && p.boot == 0);
    devui_conn_deinit(&conn);
    port_sha = false;
}

/* the confirmation (T39.3, D-OTA5): restarted into the new image, PENDING_VERIFY in the HELLO, nothing before 60 s
 * after the HELLO_ACK, then is_healthy, mark_valid, aplicada; the floor and FW_RELEASE after it */
static void test_confirm(void)
{
    char st[128];
    int from;
    devui_tlv_t t;
    reset_all();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    CHECK(p.set_boots == 1);
    p.pending_verify = true; /* the bootloader marked the new image */
    restart_board();
    CHECK(p.running == 1 && devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && (devui_get_u32(t.value) & DEVUI_FW_CAP_PENDING_VERIFY) != 0u);
    CHECK(hello_tlv(DEVUI_TLV_FW_PARTITION, &t) && memcmp(t.value, "ota_1", 5) == 0);
    from = f.n_sent;
    f.now += 59000;
    devui_conn_tick(&conn);
    CHECK(app.healthy_calls == 0 && p.mark_valids == 0);
    /* a drop before the 60 s starts the count again at the next HELLO_ACK (lesson 8) */
    drop_link();
    to_ready(0);
    f.now += 30000;
    devui_conn_tick(&conn);
    CHECK(app.healthy_calls == 0);
    f.now += 30001;
    devui_conn_tick(&conn);
    CHECK(app.healthy_calls == 1 && p.mark_valids == 1);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    CHECK(eng.floor == 2u && devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
    drop_link();
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_RELEASE, &t) && devui_get_u32(t.value) == 7u);
    CHECK(hello_tlv(DEVUI_TLV_FW_SECURITY_VERSION, &t) && devui_get_u32(t.value) == 2u);
    CHECK(hello_tlv(DEVUI_TLV_FW_LAST, &t) && t.value[4] == DEVUI_FW_APPLIED);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && (devui_get_u32(t.value) & DEVUI_FW_CAP_PENDING_VERIFY) == 0u);
    /* the same release offered again: aplicada, nothing downloaded */
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    CHECK(p.url_starts == 1);
    /* a release below the floor now: rebaixamento */
    from = f.n_sent;
    offer(8, DEVUI_FW_MODE_URL, 1, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:5");
    devui_conn_deinit(&conn);
}

/* control 3 (T39.3): is_healthy false: the SDK reverts, and the image before tells revertida (17) at its first
 * connection and in the FW_LAST; the release is suspended */
static void test_unhealthy_reverts(void)
{
    char st[128];
    int from;
    devui_tlv_t t;
    reset_all();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    p.pending_verify = true;
    restart_board();
    to_ready(0);
    app.healthy = 0;
    f.now += 60001;
    devui_conn_tick(&conn);
    CHECK(app.healthy_calls == 1 && p.reverts == 1 && p.mark_valids == 0);
    CHECK(eng.floor == 0u); /* the floor never rose */
    p.pending_verify = false;
    restart_board(); /* the revert's restart: the image before */
    CHECK(p.running == 0 && devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
    from = f.n_sent;
    to_ready(0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "6:17");
    CHECK(hello_tlv(DEVUI_TLV_FW_LAST, &t) && t.value[4] == DEVUI_FW_REVERTED && t.value[5] == DEVUI_FW_E_HEALTH);
    CHECK(!hello_tlv(DEVUI_TLV_FW_RELEASE, &t));
    /* told once: the next connection only has the FW_LAST */
    drop_link();
    from = f.n_sent;
    to_ready(0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "");
    /* the release is suspended on this board (lesson 6) */
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:7");
    devui_conn_deinit(&conn);
}

/* the bootloader reverted (the new image restarted before confirming, lesson 8): revertida (18) seen at the boot */
static void test_bootloader_reverted(void)
{
    char st[128];
    int from;
    reset_all();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    p.boot = 0; /* the bootloader went back to the image before */
    restart_board();
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
    from = f.n_sent;
    to_ready(0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "6:18");
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "6:18 2:7");
    devui_conn_deinit(&conn);
}

/* the mark ota_em_curso: a restart in the middle is falhou (16) at the next boot; three in a row suspend the release */
static void test_interrupted_and_brake(void)
{
    char st[128];
    int from, i;
    reset_all();
    for (i = 0; i < 3; i++) {
        to_ready(0);
        offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
        (void)devui_ota_feed(&eng, art, 500); /* the power goes in the middle */
        restart_board();
        from = f.n_sent;
        to_ready(0);
        statuses(from, st, sizeof st);
        CHECK_STREQ(st, "7:16");
        drop_link();
    }
    from = f.n_sent;
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:7");
    /* another release is not suspended */
    from = f.n_sent;
    offer(9, DEVUI_FW_MODE_URL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1");
    devui_conn_deinit(&conn);
}

/* the channel mode (§13m.4): FW_WANT after the aceitou with OFFSET 0, the next one at half the window, the resume after
 * a drop from where it stopped, pronta at the artifact's end */
static void test_channel(void)
{
    char st[128];
    int from, wants;
    size_t at = 0;
    uint8_t chunk[1024];
    reset_all();
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    CHECK(count_type(from, DEVUI_T_FW_WANT) == 1);
    {
        /* the aceitou before the FW_WANT, which asks from 0 with 4 pieces of 1,008 */
        int i, seen_status = -1, seen_want = -1;
        for (i = from; i < f.n_sent; i++) {
            if (f.sent[i].buf[0] == DEVUI_T_FW_STATUS && seen_status < 0) {
                seen_status = i;
            }
            if (f.sent[i].buf[0] == DEVUI_T_FW_WANT && seen_want < 0) {
                devui_tlv_t t;
                seen_want = i;
                CHECK(find_tlv(f.sent[i].buf + 8, f.sent[i].len - 8, DEVUI_TLV_OFFSET, &t) &&
                      devui_get_u32(t.value) == 0u);
                CHECK(find_tlv(f.sent[i].buf + 8, f.sent[i].len - 8, DEVUI_TLV_CREDIT_BYTES, &t) &&
                      devui_get_u32(t.value) == 4032u);
            }
        }
        CHECK(seen_status >= 0 && seen_want > seen_status);
    }
    /* two pieces, then a drop */
    while (at < 2016u) {
        devui_put_u32(chunk, 7);
        devui_put_u32(chunk + 4, (uint32_t)at);
        memcpy(chunk + 8, art + at, 1008);
        feed(DEVUI_T_FW_CHUNK, 0, 0, ++down_id, chunk, 1016);
        at += 1008;
    }
    wants = count_type(from, DEVUI_T_FW_WANT);
    CHECK(wants == 2); /* half of the window consumed */
    drop_link();
    from = f.n_sent;
    to_ready(0);
    CHECK(count_type(from, DEVUI_T_FW_WANT) == 1); /* the resume */
    while (at < sizeof art) {
        size_t n = sizeof art - at < 1008u ? sizeof art - at : 1008u;
        devui_put_u32(chunk, 7);
        devui_put_u32(chunk + 4, (uint32_t)at);
        memcpy(chunk + 8, art + at, n);
        feed(DEVUI_T_FW_CHUNK, 0, 0, ++down_id, chunk, n + 8);
        at += n;
    }
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "4");
    CHECK(p.set_boots == 1 && memcmp(p.slot[1], image, IMG) == 0);
    devui_conn_deinit(&conn);
}

/* the channel mode: a FW_CHUNK out of the window: 4400 and falhou janela (15) */
static void test_channel_window(void)
{
    char st[128];
    int from;
    uint8_t chunk[1024];
    reset_all();
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    devui_put_u32(chunk, 7);
    devui_put_u32(chunk + 4, 1008); /* a hole */
    memcpy(chunk + 8, art + 1008, 100);
    feed(DEVUI_T_FW_CHUNK, 0, 0, ++down_id, chunk, 108);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:15");
    CHECK(count_type(from, DEVUI_T_ERROR) == 1);
    devui_conn_deinit(&conn);
}

/* The channel's pieces of [*at, upto), 1,008 B each, as the Borda sends them */
static void ch_bytes(size_t *at, size_t upto)
{
    uint8_t chunk[1024];
    while (*at < upto) {
        size_t n = upto - *at < 1008u ? upto - *at : 1008u;
        devui_put_u32(chunk, 7);
        devui_put_u32(chunk + 4, (uint32_t)*at);
        memcpy(chunk + 8, art + *at, n);
        feed(DEVUI_T_FW_CHUNK, 0, 0, ++down_id, chunk, n + 8);
        *at += n;
    }
}

/* the OFFSET of the last FW_WANT sent from `from` on, or -1 */
static long last_want_offset(int from)
{
    int i;
    long off = -1;
    for (i = from; i < f.n_sent; i++) {
        devui_tlv_t t;
        if (f.sent[i].buf[0] == DEVUI_T_FW_WANT &&
            find_tlv(f.sent[i].buf + 8, f.sent[i].len - 8, DEVUI_TLV_OFFSET, &t)) {
            off = (long)devui_get_u32(t.value);
        }
    }
    return off;
}

/* 1.23.0: the channel mode with no new byte for the stall_ms (30 s), the connection up (a Wi-Fi losing in bursts, the
 * Borda retransmitting: the CYD of 19/12, FW_ERROR 3 three times and the release suspended) no longer fails: the SDK
 * drops the connection, and the next one resumes from where it stopped (§13m.4), with no falhou and nothing in the
 * brake. Before it, 29 s with no byte do nothing. */
static void test_channel_stall_resumes(void)
{
    char st[128];
    int from, closes;
    size_t at = 0;
    reset_all();
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    ch_bytes(&at, 2016u);
    closes = f.closes;
    f.now += 29999;
    devui_conn_tick(&conn);
    CHECK(f.closes == closes && devui_ota_phase(&eng) == DEVUI_OTA_DOWNLOADING);
    f.now += 1;
    devui_conn_tick(&conn);
    CHECK(f.closes == closes + 1); /* the connection dropped by the SDK */
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_DOWNLOADING);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1"); /* aceitou, and no falhou */
    /* the ticks until the port tells the close drop nothing more */
    f.now += 1000;
    devui_conn_tick(&conn);
    CHECK(f.closes == closes + 1);
    drop_link(); /* the port tells the close */
    from = f.n_sent;
    to_ready(0);
    CHECK(count_type(from, DEVUI_T_FW_WANT) == 1 && last_want_offset(from) == 2016); /* the resume */
    ch_bytes(&at, sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "4");
    CHECK(p.set_boots == 1 && memcmp(p.slot[1], image, IMG) == 0);
    CHECK(eng.brake_fails == 0u);
    devui_conn_deinit(&conn);
}

/* 1.23.0: three drops in a row with no byte between them, and the fourth stall is the prazo (falhou 3), as before: a
 * Borda that no longer sends (the release no longer offered, §13m.4) still ends. A byte between two stalls starts the
 * count again: a slow network that still moves never fails. */
static void test_channel_stall_gives_up(void)
{
    char st[128];
    int from, first, i;
    size_t at = 0;
    reset_all();
    to_ready(0);
    first = f.n_sent;
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    ch_bytes(&at, 1008u);
    /* five stalls, each followed by a short piece: never fails */
    for (i = 0; i < 5; i++) {
        f.now += 30000;
        devui_conn_tick(&conn);
        drop_link();
        from = f.n_sent;
        to_ready(0);
        CHECK(last_want_offset(from) == (long)at);
        ch_bytes(&at, at + 200u); /* 1,008 + 5 x 200, inside the 3,160 B of the artifact */
    }
    statuses(first, st, sizeof st);
    CHECK_STREQ(st, "1");
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_DOWNLOADING);
    /* now nothing comes: three drops, then falhou prazo */
    for (i = 0; i < 3; i++) {
        int closes = f.closes;
        f.now += 30000;
        devui_conn_tick(&conn);
        CHECK(f.closes == closes + 1 && devui_ota_phase(&eng) == DEVUI_OTA_DOWNLOADING);
        drop_link();
        to_ready(0);
    }
    from = f.n_sent;
    f.now += 30000;
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "7:3");
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE && eng.brake_fails == 1u);
    devui_conn_deinit(&conn);
}

/* 1.23.0: the stall_ms of the configuration (devui_ota_options_t.stall_ms, CONFIG_DEVUI_OTA_STALL_S): 10 s here */
static void test_channel_stall_ms(void)
{
    int closes;
    size_t at = 0;
    reset_all();
    ocfg_stall_ms = 10000u;
    CHECK(boot() == DEVUI_OK);
    to_ready(0);
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    ch_bytes(&at, 1008u);
    closes = f.closes;
    f.now += 9999;
    devui_conn_tick(&conn);
    CHECK(f.closes == closes);
    f.now += 1;
    devui_conn_tick(&conn);
    CHECK(f.closes == closes + 1);
    devui_conn_deinit(&conn);
    ocfg_stall_ms = 0;
}

/* --- the ESP8266's side of the channel mode (T43.2) ----------------------------------------------------------------- */

/* the cloud's FW_CHUNKs of [*at, upto) in pieces of `piece` B, as the Borda sends them after each FW_WANT */
static void chunks(size_t *at, size_t upto, size_t piece)
{
    uint8_t chunk[1024];
    while (*at < upto) {
        size_t n = upto - *at < piece ? upto - *at : piece;
        devui_put_u32(chunk, 7);
        devui_put_u32(chunk + 4, (uint32_t)*at);
        memcpy(chunk + 8, art + *at, n);
        feed(DEVUI_T_FW_CHUNK, 0, 0, ++down_id, chunk, n + 8);
        *at += n;
    }
}

/* The ESP32 with channel_only (0.5.0, devui_ota_options_t): the HELLO has the channel and the rollback and no URL; an
 * offer by the URL is refused (modo) with no download task; by the channel it downloads, promotes and, after the
 * restart, confirms itself after the 60 s as by the URL. Control: the same board without it announces the URL. */
static void test_channel_only(void)
{
    char st[128];
    int from;
    size_t at = 0;
    devui_tlv_t t;
    reset_all();
    chan_only = true;
    CHECK(boot() == DEVUI_OK);
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) &&
          devui_get_u32(t.value) == (DEVUI_FW_CAP_OTA | DEVUI_FW_CAP_CHANNEL | DEVUI_FW_CAP_ROLLBACK));
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:3");
    CHECK(p.url_starts == 0 && p.begins == 0 && devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    chunks(&at, sizeof art, 1008);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    CHECK(p.url_starts == 0 && p.set_boots == 1 && memcmp(p.slot[1], image, IMG) == 0);
    p.pending_verify = true;
    restart_board();
    CHECK(p.running == 1 && devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
    from = f.n_sent;
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    CHECK(app.healthy_calls == 1 && p.mark_valids == 1 && p.reverts == 0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    devui_conn_deinit(&conn);
    /* the control: without channel_only, the URL is in the HELLO */
    reset_all();
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && (devui_get_u32(t.value) & DEVUI_FW_CAP_URL) != 0u);
    devui_conn_deinit(&conn);
}

/* the CREDIT_BYTES of the FW_WANTs sent from `from` on, and how many */
static int wants(int from, uint32_t *credit)
{
    int i, n = 0;
    for (i = from; i < f.n_sent; i++) {
        devui_tlv_t t;
        if (f.sent[i].buf[0] == DEVUI_T_FW_WANT &&
            find_tlv(f.sent[i].buf + 8, f.sent[i].len - 8, DEVUI_TLV_CREDIT_BYTES, &t)) {
            *credit = devui_get_u32(t.value);
            n++;
        }
    }
    return n;
}

/* The ESP8266's window of one piece (T37.4: on the test LAN, the window of 1 was as fast as the one of 4, with
 * 2.4 KB more heap at its lowest): each FW_WANT asks for 1,008 B, and one goes after each piece. */
static void test_8266_one_piece(void)
{
    char st[128];
    int from;
    size_t at = 0;
    uint32_t credit = 0;
    reset_all();
    b8266.on = true;
    b8266.window = 1008;
    CHECK(boot() == DEVUI_OK);
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    CHECK(wants(from, &credit) == 1 && credit == 1008u);
    chunks(&at, 3u * 1008u, 1008);
    CHECK(wants(from, &credit) == 4 && credit == 1008u);
    chunks(&at, sizeof art, 1008);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    CHECK(p.set_boots == 1 && memcmp(p.slot[1], image, IMG) == 0);
    /* the URL mode is not the ESP8266's: an offer by it is refused, modo (3) */
    devui_conn_deinit(&conn);
    reset_all();
    b8266.on = true;
    CHECK(boot() == DEVUI_OK);
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:3");
    CHECK(p.url_starts == 0);
    devui_conn_deinit(&conn);
}

/* The control of T43.2: a wrong signature in the channel mode is refused with the header, before the first write
 * (the Update.begin never runs, so the Update.end is never reached either); the pieces after it are ignored, with no
 * ERROR, and the board stays on its image. */
static void test_8266_bad_signature(void)
{
    char st[128];
    int from;
    size_t at = 0;
    uint8_t before[32], after[32];
    reset_all();
    b8266.on = true;
    b8266.window = 1008;
    make_artifact(7, 2, sk_other, pk);
    CHECK(boot() == DEVUI_OK);
    to_ready(0);
    slot_hash(1, before);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    chunks(&at, sizeof art, 1008);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:6");
    slot_hash(1, after);
    CHECK(memcmp(before, after, 32) == 0);
    CHECK(p.begins == 0 && p.writes == 0 && p.ends == 0 && p.set_boots == 0 && p.boot == 0);
    CHECK(count_type(from, DEVUI_T_ERROR) == 0);
    devui_conn_deinit(&conn);
}

/* The ESP8266 has no way back (no_way_back): the new image is aplicada at its first HELLO_ACK, with no is_healthy and
 * no 60 s, and the deadline never reverts it; the HELLO has the channel and no ROLLBACK. */
static void test_8266_confirm(void)
{
    char st[128];
    int from;
    size_t at = 0;
    devui_tlv_t t;
    reset_all();
    b8266.on = true;
    p.rollback = false;
    CHECK(boot() == DEVUI_OK);
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && devui_get_u32(t.value) == (DEVUI_FW_CAP_OTA | DEVUI_FW_CAP_CHANNEL));
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    chunks(&at, sizeof art, 1008);
    CHECK(p.set_boots == 1);
    restart_board(); /* the eboot copied: the new image runs */
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
    from = f.n_sent;
    to_ready(0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    CHECK(app.healthy_calls == 0 && p.reverts == 0 && eng.floor == 2u);
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
    f.now += 3600000u; /* an hour: no deadline */
    devui_conn_tick(&conn);
    CHECK(p.reverts == 0);
    drop_link();
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_RELEASE, &t) && devui_get_u32(t.value) == 7u);
    CHECK(hello_tlv(DEVUI_TLV_FW_LAST, &t) && t.value[4] == DEVUI_FW_APPLIED);
    devui_conn_deinit(&conn);
}

/* The ESP8266 promoted and the image before still runs: the eboot never copied (the power went before the restart, and
 * the command in the RTC's memory with it). falhou, interrompido (16), one failure of the brake, never a reversion: the
 * release is offered and accepted again. */
static void test_8266_not_copied(void)
{
    char st[128];
    int from;
    size_t at = 0;
    reset_all();
    b8266.on = true;
    CHECK(boot() == DEVUI_OK);
    to_ready(0);
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    chunks(&at, sizeof art, 1008);
    CHECK(p.set_boots == 1);
    p.boot = 0; /* the copy never happened */
    warns[0] = '\0';
    restart_board();
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
    /* no image of an OTA ran before (flashed by cable): nothing to tell the image before by */
    CHECK(strstr(warns, "the image promoted does not run: never copied, or its copy was interrupted") != NULL);
    from = f.n_sent;
    to_ready(0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "7:16");
    CHECK(eng.brake_fails == 1u && !eng.brake_suspended && eng.floor == 0u);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1");
    devui_conn_deinit(&conn);
}

/* The B8 of 15/11: the power goes in the middle of the eboot's copy. The eboot does not resume it, and what runs is a
 * mixture of the image before and the new one (when it runs at all). The report on the wire is the one of the copy
 * never made (falhou 16, one failure of the brake, the release offered again), but the log tells the two apart by the
 * identity of the image before, kept when it was applied: "never copied" only when that is what runs. */
static void test_8266_copy_cut(void)
{
    char st[128];
    int from, mixed;
    for (mixed = 0; mixed <= 1; mixed++) {
        size_t at = 0;
        uint8_t run[36];
        reset_all();
        b8266.on = true;
        /* release 5 applied before by an OTA: its identity kept, as the confirmation keeps it (the image in slot 0) */
        devui_put_u32(run, 5);
        test_sha256(p.slot[0], SLOT, run + 4);
        CHECK(s_store(NULL, DEVUI_OTA_KEY_RUN, run, sizeof run) == DEVUI_OK);
        CHECK(boot() == DEVUI_OK);
        CHECK(eng.run_release == 5u);
        to_ready(0);
        offer(7, DEVUI_FW_MODE_CHANNEL, 2, pk, IMG);
        chunks(&at, sizeof art, 1008);
        CHECK(p.set_boots == 1);
        p.boot = 0; /* the eboot's copy did not take */
        if (mixed) {
            p.slot[0][IMG / 2] ^= 0x01u; /* ...but began: a part of the new image over the one before */
        }
        warns[0] = '\0';
        restart_board();
        CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
        if (mixed) {
            CHECK(strstr(warns, "the image promoted was not copied whole") != NULL);
            CHECK(strstr(warns, "never copied") == NULL);
        } else {
            CHECK(strstr(warns, "the image promoted was never copied: the board runs the one before") != NULL);
            CHECK(strstr(warns, "not copied whole") == NULL);
        }
        from = f.n_sent;
        to_ready(0);
        statuses(from, st, sizeof st);
        CHECK_STREQ(st, "7:16");
        CHECK(eng.brake_fails == 1u && !eng.brake_suspended);
        CHECK(eng.run_matches == !mixed); /* a mixture is no release: no FW_RELEASE, and the release comes again */
        devui_conn_deinit(&conn);
    }
}

/* the reasons of recusou (§13m.3), each by its own cause */
static void test_refusals(void)
{
    char st[128];
    int from;
    reset_all();
    to_ready(0);
    from = f.n_sent;
    offer(7, 3, 2, pk, IMG);              /* an FW_MODE unknown */
    offer(7, DEVUI_FW_MODE_URL, 2, pk_other, IMG); /* a key out of the ring */
    offer(7, DEVUI_FW_MODE_URL, 2, pk, SLOT + 1u); /* above FW_SPACE */
    app.on_offer = DEVUI_OTA_REFUSE;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    app.on_offer = DEVUI_OTA_DEFER;
    app.retry = 120000;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:3 2:4 2:6 2:8 2:9");
    {
        /* the adiada carries its RETRY_AFTER_MS */
        devui_tlv_t t;
        const sent_t *s = &f.sent[f.n_sent - 1];
        CHECK(s->buf[0] == DEVUI_T_FW_STATUS && find_tlv(s->buf + 8, s->len - 8, DEVUI_TLV_RETRY_AFTER_MS, &t) &&
              devui_get_u32(t.value) == 120000u);
    }
    app.on_offer = DEVUI_OTA_ACCEPT;
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    offer(8, DEVUI_FW_MODE_URL, 2, pk, IMG); /* another while one downloads: ocupado, and the first goes on */
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 2:1");
    url_download(sizeof art);
    from = f.n_sent;
    offer(8, DEVUI_FW_MODE_URL, 2, pk, IMG); /* promoted, waiting for the restart: ocupado (lesson 5) */
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:1");
    devui_conn_deinit(&conn);
    /* PENDING_VERIFY: pendente */
    reset_all();
    p.pending_verify = true;
    CHECK(boot() == DEVUI_OK);
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:2");
    devui_conn_deinit(&conn);
}

/* the envelope's checks against the offer accepted: an artifact of another release than the offer's is oferta (9) */
static void test_offer_mismatch(void)
{
    char st[128];
    int from;
    reset_all();
    make_artifact(8, 2, sk, pk);
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:9");
    CHECK(p.begins == 0);
    devui_conn_deinit(&conn);
}

/* the network: the download ended short (falhou tamanho), and the board stays on its image */
static void test_short_and_net(void)
{
    char st[128];
    int from;
    reset_all();
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art - 10u);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    (void)devui_ota_feed(&eng, art, 1000);
    devui_ota_url_end(&eng, DEVUI_FW_E_HTTP, 403);
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:10 1 7:2");
    CHECK(p.aborts == 2 && p.set_boots == 0 && p.boot == 0);
    /* every SHA-256 begun was closed: the ESP32's mbedTLS holds its SHA engine while a context is open */
    CHECK(p.hash_open == 0);
    devui_conn_deinit(&conn);
}

/* the progress (§13m.3): the first with the first byte, then 10 points or 5 s with a change, never two in less than
 * 1 s; and with the quota, baixando is skipped and the other states wait, never lost */
static void test_progress_and_quota(void)
{
    int i, n = 0, from, seen;
    uint64_t at[64];
    uint8_t pct[64];
    size_t off = 0;
    char st[128];
    reset_all();
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    seen = f.n_sent;
    while (off < sizeof art) { /* 100 B every 100 ms: about 3.1 % a second, a slow download */
        size_t k = sizeof art - off < 100u ? sizeof art - off : 100u;
        (void)devui_ota_feed(&eng, art + off, k);
        off += k;
        f.now += 100;
        devui_conn_tick(&conn);
        for (; seen < f.n_sent; seen++) {
            devui_tlv_t t;
            const sent_t *s = &f.sent[seen];
            if (n < 64 && s->buf[0] == DEVUI_T_FW_STATUS && find_tlv(s->buf + 8, s->len - 8, DEVUI_TLV_FW_PROGRESS, &t)) {
                at[n] = f.now;
                pct[n] = t.value[0];
                n++;
            }
        }
    }
    CHECK(n >= 3);
    for (i = 1; i < n; i++) {
        CHECK(at[i] - at[i - 1] >= 1000u);
        CHECK(pct[i] >= pct[i - 1] + 10u || at[i] - at[i - 1] >= 5000u);
    }
    devui_ota_url_end(&eng, 0, 0);
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    devui_conn_deinit(&conn);
    /* the quota: 1 message a second, spent by the aceitou; the pronta waits for the bucket */
    reset_all();
    to_ready(1);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    {
        size_t k = 0;
        while (k < sizeof art) {
            size_t m = sizeof art - k < 1000u ? sizeof art - k : 1000u;
            (void)devui_ota_feed(&eng, art + k, m);
            k += m;
        }
    }
    devui_ota_url_end(&eng, 0, 0);
    devui_conn_tick(&conn); /* the bucket is empty: nothing more now */
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1");
    f.now += 1000;
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    devui_conn_deinit(&conn);
}

/* on_ready RESTART_LATER: no restart until the app asks */
static void test_on_ready_later(void)
{
    reset_all();
    ohooks.on_ready = a_ready;
    app.on_ready = DEVUI_OTA_RESTART_LATER;
    eng.hooks.on_ready = a_ready;
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    f.now += 10000;
    devui_conn_tick(&conn);
    CHECK(app.ready_calls == 1 && p.restarts == 0);
    CHECK(devui_ota_restart(&eng) == DEVUI_OK && p.restarts == 1);
    devui_conn_deinit(&conn);
}

/* without the hooks, a connection never sends any OTA TLV nor reacts to the frames (an SDK with no devui_ota) */
static void test_no_ota(void)
{
    devui_tlv_t t;
    reset_all();
    devui_conn_deinit(&conn);
    cfg.fw = NULL;
    CHECK(devui_conn_init(&conn, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(0);
    CHECK(!hello_tlv(DEVUI_TLV_FW_CAPS, &t));
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    CHECK(count_type(0, DEVUI_T_FW_STATUS) == 0);
    devui_conn_deinit(&conn);
}

/* a failure in the middle of the stream (the network, a deadline, the window): the stream's SHA-256 is closed, as at
 * the end; with it open, the ESP32's mbedTLS keeps its SHA engine locked until the next restart */
static void test_hash_closed_on_failure(void)
{
    char st[128];
    int from;
    reset_all();
    to_ready(0);
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    CHECK(devui_ota_feed(&eng, art, 1000) == 0u); /* past the header: the hash is open */
    CHECK(p.hash_open == 1);
    devui_ota_url_end(&eng, DEVUI_FW_E_NET, 0x7001);
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:1");
    CHECK(p.hash_open == 0);
    /* and a whole download after it: balanced too */
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    CHECK(p.set_boots == 1 && p.hash_open == 0);
    devui_conn_deinit(&conn);
}

/* the power goes at the promotion (promote): just after the set_boot took, the new image runs and must confirm itself
 * as any other (aplicada, the floor raised, FW_RELEASE), never as an OTA interrupted with no record; just before it
 * took, the image before runs and it is an OTA interrupted (falhou 16, one failure of the brake), not a reversion that
 * suspends the release */
static void test_cut_at_promotion(void)
{
    char st[128];
    int from;
    devui_tlv_t t;
    reset_all();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    p.cut_at_set_boot = 1;
    url_download(sizeof art);
    CHECK(p.set_boots == 1 && p.boot == 1);
    f.store_dead = false;
    p.cut_at_set_boot = 0;
    p.pending_verify = true; /* the bootloader marked the new image */
    restart_board();
    CHECK(p.running == 1 && devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
    from = f.n_sent;
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    CHECK(p.mark_valids == 1 && eng.floor == 2u);
    drop_link();
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_RELEASE, &t) && devui_get_u32(t.value) == 7u);
    CHECK(hello_tlv(DEVUI_TLV_FW_SECURITY_VERSION, &t) && devui_get_u32(t.value) == 2u);
    devui_conn_deinit(&conn);

    reset_all();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    p.cut_at_set_boot = 2;
    url_download(sizeof art);
    CHECK(p.set_boots == 1 && p.boot == 0);
    f.store_dead = false;
    p.cut_at_set_boot = 0;
    restart_board();
    CHECK(p.running == 0 && devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
    from = f.n_sent;
    to_ready(0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "7:16");
    /* one failure, not a suspension: the same release is taken again */
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1");
    devui_conn_deinit(&conn);
}

/* --- the review of 15/11 (T41.2) ---------------------------------------------------------------------------------- */

/* one bucket (§13m.3): with the quota in the port (the ESP-IDF's), the FW_STATUS is taken from the port's bucket, the
 * one of the app's devui_send, so the app's DATA and the FW_STATUS together never pass the gateway's quota (modelled
 * here by a third bucket with the same quota, which every message that leaves must pass: a refusal there is a 4429).
 * Returns how many the gateway refused; with hook false the core keeps its own bucket (the control). */
static devui_quota_t port_q, gw_q;

static bool q_take(void *ctx, size_t bytes)
{
    (void)ctx;
    return devui_quota_take(&port_q, f.now, bytes);
}

static void q_params(void *ctx, const devui_params_t *pr)
{
    (void)ctx;
    devui_quota_set(&port_q, pr->quota_msgs_per_s, pr->quota_bytes_per_s); /* as the port's e_params */
    devui_quota_set(&gw_q, pr->quota_msgs_per_s, pr->quota_bytes_per_s);
}

static int one_bucket_run(bool hook, char *st, size_t cap)
{
    int over = 0, seen, from, k;
    size_t off = 0;
    reset_all();
    devui_conn_deinit(&conn);
    devui_quota_init(&port_q);
    devui_quota_init(&gw_q);
    cfg.quota_in_port = true;
    cfg.quota_take = hook ? q_take : NULL;
    ev.params = q_params;
    CHECK(devui_conn_init(&conn, &hal, &cfg, &ev) == DEVUI_OK);
    to_ready(3);
    from = seen = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    for (k = 0; k < 120; k++) { /* 12 s: the app tries a DATA every 100 ms while the download goes */
        if (k < 60 && devui_quota_take(&port_q, f.now, 10)) {
            over += !devui_quota_take(&gw_q, f.now, 10); /* the app's DATA, taken by the port's devui_send */
        }
        if (off < sizeof art) {
            size_t n = sizeof art - off < 100u ? sizeof art - off : 100u;
            (void)devui_ota_feed(&eng, art + off, n);
            off += n;
            if (off == sizeof art) {
                devui_ota_url_end(&eng, 0, 0);
            }
        }
        devui_conn_tick(&conn);
        for (; seen < f.n_sent; seen++) {
            if (f.sent[seen].buf[0] == DEVUI_T_FW_STATUS) {
                over += !devui_quota_take(&gw_q, f.now, f.sent[seen].len - DEVUI_HDR_SIZE);
            }
        }
        f.now += 100;
    }
    statuses(from, st, cap);
    devui_conn_deinit(&conn);
    return over;
}

static void test_one_bucket(void)
{
    char st[128];
    CHECK(one_bucket_run(true, st, sizeof st) == 0);
    CHECK_STREQ(st, "1 4"); /* held until they fit, never lost */
    /* the control: two buckets, the FW_STATUS of the core's beside the app's of the port's: the gateway refuses */
    CHECK(one_bucket_run(false, st, sizeof st) > 0);
}

/* D-OTA22: the deadline is to reconnect. Reconnected at 9 min 30 s, the 60 s up and is_healthy go to their end past
 * the 10 min; with no reconnection, back to the image before at 10 min; reconnected in time but never 60 s up (a
 * connection that drops every 30 s), back at the cap, 10 + 5 min */
static void promoted_and_restarted(void)
{
    reset_all();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    CHECK(p.set_boots == 1);
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
    (void)devui_conn_start(&conn, DEVUI_START_DELIBERATE); /* trying to connect, no network */
}

static void test_deadline_to_reconnect(void)
{
    char st[128];
    int from;
    uint64_t boot0;
    /* reconnected at 9 min 30 s: aplicada at 10 min 30 s */
    promoted_and_restarted();
    boot0 = f.now;
    f.now = boot0 + 567000;
    devui_conn_tick(&conn);
    from = f.n_sent;
    to_ready(0); /* its HELLO_ACK at 9 min 30 s */
    CHECK(f.now == boot0 + 570000);
    f.now = boot0 + 601000;
    devui_conn_tick(&conn);
    CHECK(p.reverts == 0 && app.healthy_calls == 0); /* past the 10 min: no reversion */
    f.now = boot0 + 629999;
    devui_conn_tick(&conn);
    CHECK(p.reverts == 0 && app.healthy_calls == 0);
    f.now = boot0 + 630000;
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    CHECK(p.mark_valids == 1 && p.reverts == 0 && eng.floor == 2u);
    devui_conn_deinit(&conn);

    /* no reconnection: back at 10 min, revertida 17 */
    promoted_and_restarted();
    boot0 = f.now;
    f.now = boot0 + 599999;
    devui_conn_tick(&conn);
    CHECK(p.reverts == 0);
    f.now = boot0 + 600000;
    devui_conn_tick(&conn);
    CHECK(p.reverts == 1 && app.healthy_calls == 0 && p.mark_valids == 0);
    p.pending_verify = false;
    restart_board();
    from = f.n_sent;
    to_ready(0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "6:17");
    devui_conn_deinit(&conn);

    /* reconnected in time, never 60 s up: back at the cap */
    promoted_and_restarted();
    boot0 = f.now;
    f.now = boot0 + 567000;
    to_ready(0);
    while (f.now < boot0 + 870000) {
        f.now += 27000;
        devui_conn_tick(&conn);
        CHECK(p.reverts == 0);
        drop_link();
        to_ready(0);
    }
    f.now = boot0 + 899999;
    devui_conn_tick(&conn);
    CHECK(p.reverts == 0 && app.healthy_calls == 0);
    f.now = boot0 + 900000;
    devui_conn_tick(&conn);
    CHECK(p.reverts == 1 && p.mark_valids == 0);
    devui_conn_deinit(&conn);
}

/* 1.3.0 (S4): the new image runs already VALID at the init (the app confirmed it before the SDK started,
 * or the SDK did and the power went before fw_pend was cleared): aplicada, with no CONFIRMING and no deadline, told at
 * the first connection. The control is test_confirm: the same image PENDING_VERIFY goes to CONFIRMING */
static void test_valid_at_boot(void)
{
    char st[128];
    int from;
    devui_tlv_t t;
    reset_all();
    to_ready(0);
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    CHECK(p.set_boots == 1);
    p.valid_slot[1] = true; /* the app's own esp_ota_mark_app_valid_cancel_rollback, before devui_ota_begin */
    restart_board();
    CHECK(p.running == 1 && devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
    CHECK(eng.floor == 2u && eng.run_release == 7u && eng.pend_release == 0u);
    from = f.n_sent;
    to_ready(0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    CHECK(hello_tlv(DEVUI_TLV_FW_RELEASE, &t) && devui_get_u32(t.value) == 7u);
    CHECK(hello_tlv(DEVUI_TLV_FW_LAST, &t) && t.value[4] == DEVUI_FW_APPLIED);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && (devui_get_u32(t.value) & DEVUI_FW_CAP_PENDING_VERIFY) == 0u);
    drop_link();
    f.now += 3600000; /* no deadline: nothing to revert */
    devui_conn_tick(&conn);
    CHECK(p.reverts == 0 && p.mark_valids == 0 && app.healthy_calls == 0);
    devui_conn_deinit(&conn);
}

/* 1.3.0 (S4): the image boots PENDING_VERIFY and the app confirms it by itself while the SDK waits. With no network,
 * the deadline finds it valid and does not revert it (aplicada at the next connection); with is_healthy false, the
 * same. The controls are test_deadline_to_reconnect and test_unhealthy_reverts: with no confirmation by the app, both
 * revert */
static void test_valid_meanwhile(void)
{
    char st[128];
    int from;
    uint64_t boot0;
    promoted_and_restarted();
    boot0 = f.now;
    p.valid_slot[1] = true; /* the app's confirmation */
    p.pending_verify = false;
    f.now = boot0 + 600000;
    devui_conn_tick(&conn);
    CHECK(p.reverts == 0 && p.mark_valids == 0 && devui_ota_phase(&eng) == DEVUI_OTA_IDLE && eng.floor == 2u);
    from = f.n_sent;
    to_ready(0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    devui_conn_deinit(&conn);

    promoted_and_restarted();
    to_ready(0);
    app.healthy = 0;
    p.valid_slot[1] = true;
    p.pending_verify = false;
    from = f.n_sent;
    f.now += 60001;
    devui_conn_tick(&conn);
    CHECK(app.healthy_calls == 1 && p.reverts == 0 && devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    devui_conn_deinit(&conn);
}

/* The floor of a board, tied to the keys (1.19.0): confirmed, the floor goes with the ring of the image that confirmed;
 * at a boot with a firmware that carries none of those keys (another product's, flashed by cable) it goes back to 0, in
 * the HELLO too. The same product's firmware keeps it; so does a floor whose ring is of another floor (raised by a firmware
 * before the 1.19.0 after the ring). A floor with no ring (raised before the 1.19.0) goes back to 0 at a boot with no
 * update waiting for its confirmation (the firmware came by cable, 1.25.0), whatever the firmware's keys; with one
 * waiting it stays, and the confirmation gives it its ring. */
static void floor_two_confirmed(void)
{
    promoted_and_restarted();
    p.valid_slot[1] = true; /* the app's confirmation */
    p.pending_verify = false;
    f.now += 600000;
    devui_conn_tick(&conn);
    CHECK(eng.floor == 2u && devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
}

static void test_floor_ring(void)
{
    devui_tlv_t t;
    kv_t *k;
    floor_two_confirmed();
    k = kv_find(DEVUI_OTA_KEY_FLRING);
    CHECK(k != NULL && k->len == DEVUI_OTA_LEN_FLRING && devui_get_u32(k->buf) == 2u && k->buf[4] == 1u &&
          memcmp(k->buf + 5, eng.key_ids[0], 8) == 0);
    /* the same product's firmware: the floor stays */
    restart_board();
    CHECK(eng.floor == 2u);
    /* another product's firmware, flashed by cable: none of the ring's keys, the floor back to 0 */
    keys_ring = pk_other;
    restart_board();
    CHECK(eng.floor == 0u);
    k = kv_find(DEVUI_OTA_KEY_FLOOR);
    CHECK(k != NULL && k->len == 4u && devui_get_u32(k->buf) == 0u);
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_SECURITY_VERSION, &t) && devui_get_u32(t.value) == 0u);
    /* and the first product's firmware back: the floor does not come back with it */
    keys_ring = pk;
    restart_board();
    CHECK(eng.floor == 0u);
    devui_conn_deinit(&conn);

    /* a floor with no ring (the board raised it before the 1.19.0), and a firmware that came by cable: back to 0,
     * another product's firmware... */
    floor_two_confirmed();
    k = kv_find(DEVUI_OTA_KEY_FLRING);
    CHECK(k != NULL);
    k->key[0] = 'x'; /* gone: as the 1.18.x left it */
    keys_ring = pk_other;
    restart_board();
    CHECK(eng.floor == 0u);
    k = kv_find(DEVUI_OTA_KEY_FLOOR);
    CHECK(k != NULL && k->len == 4u && devui_get_u32(k->buf) == 0u);
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_SECURITY_VERSION, &t) && devui_get_u32(t.value) == 0u);
    devui_conn_deinit(&conn);

    /* ...or the same product's: nothing on the board says whose floor it is */
    floor_two_confirmed();
    k = kv_find(DEVUI_OTA_KEY_FLRING);
    CHECK(k != NULL);
    k->key[0] = 'x';
    restart_board();
    CHECK(eng.floor == 0u);
    devui_conn_deinit(&conn);

    /* a floor with no ring, and an update waiting for its confirmation (the firmware came by an OTA of the floor's
     * product): the floor stays through the boot, and the confirmation gives it its ring */
    {
        uint8_t two[4];
        reset_all();
        to_ready(0);
        offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
        url_download(sizeof art);
        CHECK(p.set_boots == 1);
        p.pending_verify = true;
        devui_put_u32(two, 2u); /* as the firmware before the 1.19.0 left it: the floor, and no ring */
        CHECK(hal.storage.store(hal.storage.ctx, DEVUI_OTA_KEY_FLOOR, two, sizeof two) == DEVUI_OK);
        CHECK(kv_find(DEVUI_OTA_KEY_FLRING) == NULL);
        restart_board();
        CHECK(eng.floor == 2u && devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
        CHECK(kv_find(DEVUI_OTA_KEY_FLRING) == NULL);
        (void)devui_conn_start(&conn, DEVUI_START_DELIBERATE);
        p.valid_slot[1] = true;
        p.pending_verify = false;
        f.now += 600000;
        devui_conn_tick(&conn);
        k = kv_find(DEVUI_OTA_KEY_FLRING);
        CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE && eng.floor == 2u && k != NULL && devui_get_u32(k->buf) == 2u);
        restart_board();
        CHECK(eng.floor == 2u);
        devui_conn_deinit(&conn);
    }

    /* a ring of another floor (a firmware before the 1.19.0 raised the floor after it): the floor stays */
    floor_two_confirmed();
    k = kv_find(DEVUI_OTA_KEY_FLOOR);
    CHECK(k != NULL);
    devui_put_u32(k->buf, 3u);
    keys_ring = pk_other;
    restart_board();
    CHECK(eng.floor == 3u);
    devui_conn_deinit(&conn);
}

/* esp_ota_mark_app_valid_cancel_rollback that fails: tried once more; failing twice, no floor and no aplicada, but
 * falhou flash (13, the esp_err_t in the FW_DETAIL), no revert by the SDK, and the bootloader decides at the next
 * boot */
static void test_mark_valid_fails(void)
{
    char st[128];
    int from;
    devui_tlv_t t;
    /* once: the second try takes */
    promoted_and_restarted();
    p.mark_valid_fail = 1;
    from = f.n_sent;
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    CHECK(p.mark_valids == 2 && eng.floor == 2u);
    devui_conn_deinit(&conn);

    /* twice: falhou 13 */
    promoted_and_restarted();
    p.mark_valid_fail = 2;
    from = f.n_sent;
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "7:13");
    {
        const sent_t *s = &f.sent[f.n_sent - 1];
        CHECK(s->buf[0] == DEVUI_T_FW_STATUS && find_tlv(s->buf + 8, s->len - 8, DEVUI_TLV_FW_DETAIL, &t) &&
              devui_get_u32(t.value) == 0x105u);
    }
    CHECK(p.mark_valids == 2 && p.reverts == 0 && p.restarts == 0);
    CHECK(eng.floor == 0u && devui_ota_phase(&eng) == DEVUI_OTA_IDLE);
    f.now += 3600000; /* no deadline after it: the SDK never reverts it by itself */
    devui_conn_tick(&conn);
    CHECK(p.reverts == 0);
    drop_link();
    to_ready(0);
    CHECK(!hello_tlv(DEVUI_TLV_FW_RELEASE, &t));
    CHECK(hello_tlv(DEVUI_TLV_FW_SECURITY_VERSION, &t) && devui_get_u32(t.value) == 0u);
    CHECK(hello_tlv(DEVUI_TLV_FW_LAST, &t) && t.value[4] == DEVUI_FW_FAILED && t.value[5] == DEVUI_FW_E_FLASH);
    from = f.n_sent;
    offer(9, DEVUI_FW_MODE_URL, 2, pk, IMG); /* still PENDING_VERIFY: pendente */
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:2");
    /* the bootloader goes back at the next boot: revertida 18 */
    p.boot = 0;
    p.pending_verify = false;
    restart_board();
    from = f.n_sent;
    to_ready(0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "6:18");
    devui_conn_deinit(&conn);

    /* or it keeps the image (still pending): it confirms itself at that boot, the record of the promotion kept */
    promoted_and_restarted();
    p.mark_valid_fail = 2;
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    restart_board();
    CHECK(p.running == 1 && devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
    from = f.n_sent;
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "5");
    CHECK(eng.floor == 2u);
    devui_conn_deinit(&conn);
}

/* an offer while the task of the download before still closes its TLS (URL mode): recusou ocupado (1), which the cloud
 * offers again, never an aceitou that fails as memoria and counts in the brake; and the head of the response that did
 * not come is rede (or prazo), never http with the status 0 */
static void test_offer_while_closing(void)
{
    char st[128];
    uint32_t d = 77;
    int from, i;
    reset_all();
    to_ready(0);
    for (i = 0; i < 3; i++) { /* three: with each a failure, the third would suspend the release */
        p.url_busy = true;
        from = f.n_sent;
        offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
        statuses(from, st, sizeof st);
        CHECK_STREQ(st, "2:1");
    }
    CHECK(p.url_starts == 0 && eng.brake_fails == 0 && !eng.brake_suspended);
    p.url_busy = false;
    from = f.n_sent;
    offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    devui_conn_deinit(&conn);

    CHECK(devui_ota_url_head(-1, false, -1, &d) == DEVUI_FW_E_NET && d == 1u); /* ESP_FAIL: the TLS fell */
    CHECK(devui_ota_url_head(-0x7007, true, 0, &d) == DEVUI_FW_E_TIMEOUT && d == 0x7007u);
    CHECK(devui_ota_url_head(120, false, 0, &d) == DEVUI_FW_E_NET && d == 0u); /* no status: never http 0 */
    CHECK(devui_ota_url_head(120, false, 403, &d) == DEVUI_FW_E_HTTP && d == 403u);
    CHECK(devui_ota_url_head(0, false, 200, &d) == 0u && d == 0u); /* chunked */
    CHECK(devui_ota_url_head(3160, false, 200, &d) == 0u);
}

/* --- the release's attachments (1.7.0; firmware-1.md §10) ------------------------------------------------------- */

#define AXCAP 4096u /* each attachment partition's room for the image (its size less the header's sector) */
#define AXIMG 2000u
#define AXPARTS 3

static struct {
    char label[AXPARTS][16]; /* the partitions in the table ("" none) */
    uint8_t data[AXPARTS][AXCAP];
    uint8_t hdr[AXPARTS][DEVUI_FW_AX_HEADER_LEN]; /* the start of the last sector; 0xFF erased */
    int open;
    size_t wlen;
    int begins, writes, commits;
    bool flip_on_read; /* a bit flipped in the partition after the write: the read back sees it */
} ax;
static bool ax_board; /* the port has the ax_* and the url_buf */
static uint8_t ax_url_buf[4096];
static uint8_t aximg[4][AXIMG], aximg_sha[4][32];
static uint8_t axart[4][DEVUI_FW_AX_HEADER_LEN + AXIMG];
static const char *axname[4] = {"c6", "c6", "gps", "c6_0"};

static int ax_part(const char *name, uint8_t slot)
{
    char want[20], alone[20];
    int i;
    snprintf(want, sizeof want, "%s_%u", name, (unsigned)slot);
    snprintf(alone, sizeof alone, "%s", name);
    for (i = 0; i < AXPARTS; i++) {
        if (strcmp(ax.label[i], want) == 0) {
            return i;
        }
    }
    for (i = 0; slot == 0u && i < AXPARTS; i++) {
        if (strcmp(ax.label[i], alone) == 0) {
            return i;
        }
    }
    return -1;
}

static int32_t p_ax_slot(void *ctx, const char *name, uint8_t slot, uint32_t *cap, uint8_t *header)
{
    int i = ax_part(name, slot);
    (void)ctx;
    if (i < 0) {
        return 0x105; /* ESP_ERR_NOT_FOUND */
    }
    *cap = AXCAP;
    memcpy(header, ax.hdr[i], DEVUI_FW_AX_HEADER_LEN);
    return 0;
}

static int32_t p_ax_begin(void *ctx, const char *name, uint8_t slot, uint32_t size)
{
    int i = ax_part(name, slot);
    (void)ctx;
    ax.begins++;
    if (i < 0 || size > AXCAP) {
        return 0x104;
    }
    memset(ax.hdr[i], 0xFF, DEVUI_FW_AX_HEADER_LEN); /* the header's sector first: the partition is empty */
    ax.open = i;
    ax.wlen = 0;
    return 0;
}

static int32_t p_ax_write(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    ax.writes++;
    if (ax.wlen + n > AXCAP) {
        return 0x1504;
    }
    memcpy(ax.data[ax.open] + ax.wlen, d, n);
    ax.wlen += n;
    return 0;
}

static int32_t p_ax_read_sha(void *ctx, uint32_t size, uint8_t out[32])
{
    (void)ctx;
    if (ax.flip_on_read) {
        ax.data[ax.open][10] ^= 0x01u;
        ax.flip_on_read = false;
    }
    test_sha256(ax.data[ax.open], size, out);
    return 0;
}

static bool p_ax_same(void *ctx, const char *name_a, uint8_t slot_a, const char *name_b, uint8_t slot_b)
{
    int a = ax_part(name_a, slot_a);
    (void)ctx;
    return a >= 0 && a == ax_part(name_b, slot_b);
}

static int32_t p_ax_commit(void *ctx, const uint8_t *header)
{
    (void)ctx;
    ax.commits++;
    memcpy(ax.hdr[ax.open], header, DEVUI_FW_AX_HEADER_LEN);
    return 0;
}

/* --- the attachments handed to the app (1.8.0) ------------------------------------------------------------------- */

/* the app's destination: the coprocessor's firmware written straight into it (here, a buffer) */
static struct {
    bool on;
    uint32_t cap;               /* for "c6"; the other names are not the app's */
    bool holds;                 /* the coprocessor holds held_sha (what ax_have answers by) */
    uint8_t held_sha[32];
    int begins, writes, ends_ok, ends_fail;
    int32_t begin_rc, write_rc, end_rc;
    int write_fail_at;          /* the write number that answers write_rc (0: none) */
    uint32_t next_off;
    bool off_bad;               /* an offset other than the bytes taken so far */
    bool open;
    uint8_t data[AXCAP];
    uint32_t len;
    devui_ota_ax_info_t begun;  /* the last ax_begin's */
} dst;

static uint32_t d_capacity(void *ctx, const char *name)
{
    (void)ctx;
    return strcmp(name, "c6") == 0 ? dst.cap : 0u;
}

static bool d_have(void *ctx, const devui_ota_ax_info_t *a)
{
    (void)ctx;
    return dst.holds && memcmp(a->sha256, dst.held_sha, 32) == 0;
}

static int32_t d_begin(void *ctx, const devui_ota_ax_info_t *a)
{
    (void)ctx;
    dst.begins++;
    if (dst.begin_rc != 0) {
        return dst.begin_rc;
    }
    CHECK(!dst.open); /* never a begin over one open */
    dst.begun = *a;
    dst.open = true;
    dst.len = 0;
    dst.next_off = 0;
    return 0;
}

static int32_t d_write(void *ctx, uint32_t offset, const uint8_t *d, size_t n)
{
    (void)ctx;
    dst.writes++;
    if (dst.write_fail_at != 0 && dst.writes == dst.write_fail_at) {
        return dst.write_rc;
    }
    if (offset != dst.next_off || !dst.open || dst.len + n > sizeof dst.data) {
        dst.off_bad = true;
        return 0x1504;
    }
    memcpy(dst.data + dst.len, d, n);
    dst.len += (uint32_t)n;
    dst.next_off += (uint32_t)n;
    return 0;
}

static int32_t d_end(void *ctx, bool ok)
{
    (void)ctx;
    CHECK(dst.open); /* exactly one end for each begin that answered 0 */
    dst.open = false;
    if (!ok) {
        dst.ends_fail++;
        return 0;
    }
    dst.ends_ok++;
    if (dst.end_rc == 0) {
        test_sha256(dst.data, dst.len, dst.held_sha);
        dst.holds = true;
    }
    return dst.end_rc;
}

static void dest_hooks(void)
{
    if (dst.on) {
        ocfg.url_buf = ax_url_buf;
        ocfg.url_buf_len = sizeof ax_url_buf;
        ohooks.ax_capacity = d_capacity;
        ohooks.ax_have = d_have;
        ohooks.ax_begin = d_begin;
        ohooks.ax_write = d_write;
        ohooks.ax_end = d_end;
    }
}

static void dest_reset(void)
{
    memset(&dst, 0, sizeof dst);
}

/* the board again, with the attachments' port and these partitions (NULL ends) */
static void ax_setup(bool on, const char *const *labels)
{
    int i;
    memset(&ax, 0, sizeof ax);
    for (i = 0; i < AXPARTS; i++) {
        memset(ax.hdr[i], 0xFF, DEVUI_FW_AX_HEADER_LEN);
    }
    for (i = 0; labels != NULL && labels[i] != NULL && i < AXPARTS; i++) {
        snprintf(ax.label[i], sizeof ax.label[i], "%s", labels[i]);
    }
    ax_board = on;
    devui_conn_deinit(&conn);
    CHECK(boot() == DEVUI_OK);
}

/* an attachment's artifact (firmware-1.md §10.2): its image from seed, its header for the release, signed by signer */
static void make_ax(int k, uint32_t release, uint8_t seed, const uint8_t *signer_sk)
{
    devui_fw_ax_header_t h;
    uint8_t msg[DEVUI_FW_AX_SIGNED_MSG_LEN];
    uint32_t i;
    for (i = 0; i < AXIMG; i++) {
        aximg[k][i] = (uint8_t)(i * 13u + seed);
    }
    test_sha256(aximg[k], AXIMG, aximg_sha[k]);
    memset(&h, 0, sizeof h);
    h.format = 1;
    h.header_len = DEVUI_FW_AX_HEADER_LEN;
    h.name_len = (uint8_t)strlen(axname[k]);
    memcpy(h.name, axname[k], h.name_len);
    h.version_len = 5;
    memcpy(h.version, "1.2.0", 5);
    h.release = release;
    h.image_size = AXIMG;
    memcpy(h.image_sha256, aximg_sha[k], 32);
    (void)devui_fw_key_id(&hal.crypto, pk, h.key_id);
    devui_fw_ax_header_fields(&h, axart[k]);
    devui_fw_ax_signed_message(axart[k], msg);
    crypto_ed25519_sign(axart[k] + DEVUI_FW_AX_SIGNED_LEN, signer_sk, msg, sizeof msg);
    memcpy(axart[k] + DEVUI_FW_AX_HEADER_LEN, aximg[k], AXIMG);
}

/* the offer of the release with the attachments ks[0..n) (their sizes as size, 0: AXIMG) */
static void offer_ax(uint32_t release, const int *ks, int n, uint32_t size)
{
    uint8_t pl[1024], id[8], b4[4], v[700];
    size_t u = 0, w = 1;
    uint8_t mode = DEVUI_FW_MODE_URL;
    int i;
    static const char url[] = "https://conta.r2.cloudflarestorage.com/fw/app.dvfw?X-Amz-Signature=5a5a";
    v[0] = (uint8_t)n;
    for (i = 0; i < n; i++) {
        char au[64];
        size_t nl = strlen(axname[ks[i]]), ul;
        snprintf(au, sizeof au, "https://conta.r2.cloudflarestorage.com/fw/ax%d.bin", ks[i]);
        ul = strlen(au);
        v[w++] = (uint8_t)nl;
        memcpy(v + w, axname[ks[i]], nl);
        w += nl;
        v[w++] = 5;
        memcpy(v + w, "1.2.0", 5);
        w += 5;
        devui_put_u32(v + w, size != 0u ? size : AXIMG);
        memcpy(v + w + 4, aximg_sha[ks[i]], 32);
        devui_put_u16(v + w + 36, (uint16_t)ul);
        w += 38;
        memcpy(v + w, au, ul);
        w += ul;
    }
    devui_put_u32(b4, release);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_RELEASE, b4, 4);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_MODE, &mode, 1);
    devui_put_u32(b4, IMG);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_SIZE, b4, 4);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_SHA256, image_sha, 32);
    devui_put_u32(b4, 2);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_SECURITY_VERSION, b4, 4);
    (void)devui_fw_key_id(&hal.crypto, pk, id);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_KEY_ID, id, 8);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_VERSION, "1.4.0", 5);
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_URL, url, (uint16_t)(sizeof url - 1u));
    (void)devui_tlv_put(pl, sizeof pl, &u, DEVUI_TLV_FW_ATTACH, v, (uint16_t)w);
    feed(DEVUI_T_FW_OFFER, 0, 0, ++down_id, pl, u);
}

/* an attachment's artifact by the URL mode, as the port's task does: pieces of 700 until the engine stops it (the image
 * already here, or a failure), else the end of the stream; then the SDK's task */
static uint8_t ax_download(int k)
{
    size_t at = 0, total = sizeof axart[k];
    uint8_t r = 0;
    while (at < total && r == 0u) {
        size_t n = total - at < 700u ? total - at : 700u;
        r = devui_ota_feed(&eng, axart[k] + at, n);
        at += n;
        f.now += 100;
    }
    if (r == 0u) {
        devui_ota_url_end(&eng, 0, 0);
    }
    devui_conn_tick(&conn);
    return r;
}

/* the TEXT of the last FW_STATUS sent, or "" */
static void last_status_text(char *out, size_t cap)
{
    int i;
    out[0] = '\0';
    for (i = f.n_sent - 1; i >= 0; i--) {
        devui_tlv_t t;
        if (f.sent[i].buf[0] == DEVUI_T_FW_STATUS) {
            if (find_tlv(f.sent[i].buf + DEVUI_HDR_SIZE, f.sent[i].len - DEVUI_HDR_SIZE, DEVUI_TLV_TEXT, &t)) {
                snprintf(out, cap, "%.*s", (int)t.len, (const char *)t.value);
            }
            return;
        }
    }
}

/* the release with the attachment k downloaded, promoted, restarted into and confirmed (60 s, is_healthy) */
static void ax_apply(uint32_t release, int k)
{
    char st[128];
    int from = f.n_sent;
    int ks[1];
    ks[0] = k;
    make_artifact(release, 2, sk, pk);
    offer_ax(release, ks, 1, 0);
    (void)ax_download(k);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE && eng.run_release == release);
}

static const char *const C6_TWO[] = {"c6_0", "c6_1", NULL};
static const char *const C6_ONE[] = {"c6", NULL};

/* the board with the app's destination for "c6" (cap bytes) and, port_too, also the partitions' port (with C6_TWO) */
static void dest_setup(bool port_too, uint32_t cap)
{
    memset(&dst, 0, sizeof dst);
    dst.on = true;
    dst.cap = cap;
    ax_setup(port_too, port_too ? C6_TWO : NULL);
}

/* the attachment handed to the app as it comes (1.8.0): no partition, no port's ax_*; ax_begin with the signed
 * header's fields, the writes in order from the offset 0, one ax_end(true) after the SHA-256 and the signature, the
 * app's download only after it; the record of the image running, before and after the confirmation and across a
 * restart; the HELLO announces ATTACH with the destination alone */
static void test_ax_dest_good(void)
{
    char st[128];
    int from, ks[1] = {0};
    devui_ota_ax_info_t a;
    devui_tlv_t t;
    uint8_t slot;
    devui_fw_ax_header_t h;
    reset_all();
    dest_setup(false, AXCAP);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && (devui_get_u32(t.value) & DEVUI_FW_CAP_ATTACH) != 0u);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_ERR_NOT_FOUND); /* flashed by cable */
    from = f.n_sent;
    offer_ax(7, ks, 1, 0);
    CHECK(ax_download(0) == 0u);
    CHECK(dst.begins == 1 && dst.ends_ok == 1 && dst.ends_fail == 0 && !dst.off_bad);
    CHECK(dst.len == AXIMG && memcmp(dst.data, aximg[0], AXIMG) == 0);
    CHECK(strcmp(dst.begun.name, "c6") == 0 && strcmp(dst.begun.version, "1.2.0") == 0 && dst.begun.size == AXIMG &&
          dst.begun.release == 7u && memcmp(dst.begun.sha256, aximg_sha[0], 32) == 0);
    CHECK(ax.begins == 0 && ax.commits == 0);
    CHECK(p.url_starts == 2 && strstr(p.url, "/app.dvfw") != NULL && p.begins == 0);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_OK && a.release == 7u && a.size == AXIMG &&
          strcmp(a.version, "1.2.0") == 0 && memcmp(a.sha256, aximg_sha[0], 32) == 0);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", true, &a) == DEVUI_ERR_NOT_FOUND); /* before: flashed by cable */
    CHECK(devui_ota_attachment_info_of(&eng, "gps", false, &a) == DEVUI_ERR_NOT_FOUND);
    CHECK(devui_ota_attachment_find(&eng, "c6", &slot, &h) == DEVUI_ERR_NOT_FOUND); /* no partition */
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE && eng.run_release == 7u);
    restart_board();
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_OK && a.release == 7u);
    devui_conn_deinit(&conn);
}

/* the image the app already has (ax_have): its signed header checked, no ax_begin, the app's next; the record says
 * the release that brought it now */
static void test_ax_dest_have(void)
{
    char st[128];
    int from, ks[1] = {0};
    devui_ota_ax_info_t a;
    reset_all();
    dest_setup(false, AXCAP);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    ax_apply(7, 0);
    CHECK(dst.begins == 1 && dst.holds);
    make_ax(0, 8, 11, sk);
    make_artifact(8, 2, sk, pk);
    from = f.n_sent;
    offer_ax(8, ks, 1, 0);
    CHECK(ax_download(0) == DEVUI_FW_AX_HAVE);
    CHECK(dst.begins == 1 && dst.ends_ok == 1 && dst.ends_fail == 0);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_OK && a.release == 8u);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", true, &a) == DEVUI_OK && a.release == 7u);
    devui_conn_deinit(&conn);
}

/* the failures (1.8.0): a byte changed on the way (the hash at the end): one ax_end(false), falhou with the TEXT, the
 * app's download never started; the next attempt from ax_begin and the offset 0; the app's ax_write or ax_end that
 * answers an error: flash with its code; an ax_begin refused has no ax_end; a network cut in the middle: ax_end(false) */
static void test_ax_dest_failures(void)
{
    char st[128], text[40];
    int from, ks[1] = {0};
    devui_ota_ax_info_t a;
    reset_all();
    dest_setup(false, AXCAP);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    axart[0][DEVUI_FW_AX_HEADER_LEN + 100] ^= 0x01u;
    from = f.n_sent;
    offer_ax(7, ks, 1, 0);
    CHECK(ax_download(0) == 0u);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:12");
    last_status_text(text, sizeof text);
    CHECK_STREQ(text, "anexo c6");
    CHECK(dst.begins == 1 && dst.ends_ok == 0 && dst.ends_fail == 1 && p.url_starts == 1 && p.set_boots == 0);
    make_ax(0, 7, 11, sk);
    dst.end_rc = 0x10b;
    from = f.n_sent;
    offer_ax(7, ks, 1, 0);
    CHECK(ax_download(0) == 0u);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:13");
    CHECK(dst.begins == 2 && dst.ends_ok == 1 && dst.ends_fail == 1 && !dst.off_bad && p.url_starts == 2);
    /* the brake: three failures of the release suspend it; another release for the rest */
    dst.end_rc = 0;
    make_ax(0, 8, 11, sk);
    make_artifact(8, 2, sk, pk);
    dst.begin_rc = 0x101;
    from = f.n_sent;
    offer_ax(8, ks, 1, 0);
    CHECK(ax_download(0) != 0u);
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:13");
    CHECK(dst.begins == 3 && dst.ends_fail == 1); /* no ax_end for the begin refused */
    dst.begin_rc = 0;
    dst.write_fail_at = dst.writes + 2;
    dst.write_rc = 0x1503;
    from = f.n_sent;
    offer_ax(8, ks, 1, 0);
    CHECK(ax_download(0) != 0u);
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:13");
    CHECK(dst.begins == 4 && dst.ends_fail == 2);
    /* the network cut in the middle of it */
    dst.write_fail_at = 0;
    make_ax(0, 9, 11, sk);
    make_artifact(9, 2, sk, pk);
    from = f.n_sent;
    offer_ax(9, ks, 1, 0);
    CHECK(devui_ota_feed(&eng, axart[0], 700) == 0u);
    devui_ota_url_end(&eng, DEVUI_FW_E_NET, 5);
    devui_conn_tick(&conn);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:1");
    CHECK(dst.begins == 5 && dst.ends_fail == 3 && !dst.open);
    /* and again, whole: from the offset 0 */
    from = f.n_sent;
    offer_ax(9, ks, 1, 0);
    CHECK(ax_download(0) == 0u);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    CHECK(dst.begins == 6 && dst.ends_ok == 2 && !dst.off_bad && memcmp(dst.data, aximg[0], AXIMG) == 0);
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_OK && a.release == 9u);
    devui_conn_deinit(&conn);
}

/* the record across releases (1.8.0): a release without the attachment keeps the one the image ran with (its older
 * release), and the one before is the release confirmed before; during the confirmation, the one before is the
 * release confirmed */
static void test_ax_dest_record(void)
{
    char st[128];
    int from;
    devui_ota_ax_info_t a;
    reset_all();
    dest_setup(false, AXCAP);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    ax_apply(7, 0);
    /* 8: the app alone */
    make_artifact(8, 2, sk, pk);
    from = f.n_sent;
    offer(8, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_OK && a.release == 7u);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", true, &a) == DEVUI_OK && a.release == 7u);
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE && eng.run_release == 8u);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_OK && a.release == 7u);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", true, &a) == DEVUI_OK && a.release == 7u);
    /* 9: a new coprocessor image */
    make_ax(0, 9, 23, sk);
    ax_apply(9, 0);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_OK && a.release == 9u &&
          memcmp(a.sha256, aximg_sha[0], 32) == 0);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", true, &a) == DEVUI_OK && a.release == 7u); /* 8's record: the 7's */
    restart_board();
    CHECK(devui_ota_attachment_info_of(&eng, "c6", true, &a) == DEVUI_OK && a.release == 7u);
    devui_conn_deinit(&conn);
}

/* the refusals and the init (1.8.0): an image larger than the app's room is espaco, with nothing begun; a name not the
 * app's with no partition is espaco; the destination's hooks all four or none */
static void test_ax_dest_refusals(void)
{
    char st[64];
    int from, ks[1] = {0}, kg[1] = {2};
    devui_ota_t e2;
    devui_ota_hooks_t hk;
    reset_all();
    dest_setup(false, AXIMG - 1u);
    make_ax(0, 7, 11, sk);
    make_ax(2, 7, 11, sk);
    to_ready(0);
    from = f.n_sent;
    offer_ax(7, ks, 1, 0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:6");
    from = f.n_sent;
    offer_ax(7, kg, 1, 0); /* "gps": not the app's, and no partition port */
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:6");
    CHECK(dst.begins == 0 && p.url_starts == 0);
    hk = ohooks;
    hk.ax_end = NULL;
    CHECK(devui_ota_init(&e2, &hal, &ocfg, &oport, &hk) == DEVUI_ERR);
    devui_conn_deinit(&conn);
}

/* the review of the 1.8.0: an image flashed by cable after a confirmed release has no way back in the record and
 * inherits nothing, during its next release's confirmation and after it */
static void test_ax_dest_cable(void)
{
    char st[128];
    int from;
    devui_ota_ax_info_t a;
    reset_all();
    dest_setup(false, AXCAP);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    ax_apply(7, 0);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_OK && a.release == 7u);
    memset(p.slot[p.running], 0x3C, SLOT); /* another image, flashed by cable */
    restart_board();
    to_ready(0);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_ERR_NOT_FOUND);
    make_artifact(8, 2, sk, pk);
    from = f.n_sent;
    offer(8, DEVUI_FW_MODE_URL, 2, pk, IMG);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_ERR_NOT_FOUND); /* nothing inherited */
    CHECK(devui_ota_attachment_info_of(&eng, "c6", true, &a) == DEVUI_ERR_NOT_FOUND);  /* the way back: the cable's */
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE && eng.run_release == 8u);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", true, &a) == DEVUI_ERR_NOT_FOUND);
    restart_board();
    CHECK(devui_ota_attachment_info_of(&eng, "c6", true, &a) == DEVUI_ERR_NOT_FOUND);
    devui_conn_deinit(&conn);
}

/* the review of the 1.8.0: the 1.7.x's record (name and SHA-256 only) is still read, so a board that confirmed a
 * release with an attachment under the 1.7.x finds it and keeps its partition after the update */
static void test_ax_record_17(void)
{
    uint8_t old[5 + 4 * (1 + 12 + 32)], slot = 9;
    devui_fw_ax_header_t h;
    devui_ota_ax_info_t a;
    reset_all();
    ax_setup(true, C6_TWO);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    ax_apply(7, 0);
    memset(old, 0, sizeof old);
    devui_put_u32(old, 7);
    old[4] = 1;
    old[5] = 2;
    memcpy(old + 6, "c6", 2);
    memcpy(old + 6 + 12, aximg_sha[0], 32);
    CHECK(s_store(NULL, "devui.fw_axrun", old, sizeof old) == DEVUI_OK);
    restart_board();
    CHECK(eng.axrun.release == 7u && eng.axrun.n == 1u);
    CHECK(devui_ota_attachment_find(&eng, "c6", &slot, &h) == DEVUI_OK && slot == 0u);
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_OK && a.release == 7u && a.size == 0u &&
          a.version[0] == '\0' && memcmp(a.sha256, aximg_sha[0], 32) == 0);
    devui_conn_deinit(&conn);
}

/* both destinations in one release: "c6" to the app, "gps" to its partition */
static void test_ax_dest_mixed(void)
{
    char st[128];
    int from, ks[2] = {0, 2};
    static const char *const MIX[] = {"gps_0", "gps_1", NULL};
    devui_ota_ax_info_t a;
    uint8_t slot;
    devui_fw_ax_header_t h;
    reset_all();
    memset(&dst, 0, sizeof dst);
    dst.on = true;
    dst.cap = AXCAP;
    ax_setup(true, MIX);
    make_ax(0, 7, 11, sk);
    make_ax(2, 7, 31, sk);
    make_artifact(7, 2, sk, pk);
    to_ready(0);
    from = f.n_sent;
    offer_ax(7, ks, 2, 0);
    CHECK(ax_download(0) == 0u);
    CHECK(ax_download(2) == 0u);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    CHECK(dst.ends_ok == 1 && ax.commits == 1);
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_attachment_info_of(&eng, "c6", false, &a) == DEVUI_OK && a.release == 7u);
    CHECK(devui_ota_attachment_info_of(&eng, "gps", false, &a) == DEVUI_OK && a.release == 7u);
    CHECK(devui_ota_attachment_find(&eng, "gps", &slot, &h) == DEVUI_OK && slot == 0u);
    devui_conn_deinit(&conn);
}


/* the attachment first, the app last: the attachment's partition written, checked again and its header written last;
 * the app's download only after it; the image promoted and, after the restart, the attachment of the image running
 * found by its record, before and after the confirmation and across a restart; the HELLO announces ATTACH */
static void test_ax_good(void)
{
    char st[128];
    int from, ks[1] = {0};
    uint8_t slot = 9;
    devui_fw_ax_header_t h;
    devui_tlv_t t;
    reset_all();
    ax_setup(true, C6_TWO);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && (devui_get_u32(t.value) & DEVUI_FW_CAP_ATTACH) != 0u);
    CHECK(devui_ota_attachment_find(&eng, "c6", &slot, &h) == DEVUI_ERR_NOT_FOUND); /* flashed by cable */
    from = f.n_sent;
    offer_ax(7, ks, 1, 0);
    CHECK(p.url_starts == 1 && strstr(p.url, "/ax0.bin") != NULL);
    {
        devui_ota_progress_t pr;
        devui_ota_read_progress(&eng, &pr);
        CHECK(pr.total == DEVUI_FW_AX_HEADER_LEN + AXIMG + DEVUI_FW_HEADER_LEN + IMG);
    }
    CHECK(ax_download(0) == 0u);
    CHECK(ax.begins == 1 && ax.commits == 1 && memcmp(ax.hdr[0], axart[0], DEVUI_FW_AX_HEADER_LEN) == 0);
    CHECK(memcmp(ax.data[0], aximg[0], AXIMG) == 0);
    CHECK(p.url_starts == 2 && strstr(p.url, "/app.dvfw") != NULL); /* the app after the attachment */
    CHECK(p.begins == 0);                                            /* and only then its slot */
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_CONFIRMING);
    CHECK(devui_ota_attachment_find(&eng, "c6", &slot, &h) == DEVUI_OK && slot == 0u && h.release == 7u &&
          memcmp(h.image_sha256, aximg_sha[0], 32) == 0 && h.image_size == AXIMG && strcmp(h.version, "1.2.0") == 0);
    CHECK(devui_ota_attachment_find(&eng, "gps", &slot, &h) == DEVUI_ERR_NOT_FOUND);
    to_ready(0);
    f.now += 60001;
    devui_conn_tick(&conn);
    CHECK(devui_ota_phase(&eng) == DEVUI_OTA_IDLE && eng.run_release == 7u);
    restart_board();
    slot = 9;
    CHECK(devui_ota_attachment_find(&eng, "c6", &slot, &h) == DEVUI_OK && slot == 0u);
    devui_conn_deinit(&conn);
}

/* the attachment the board already has (A5): its signed header checked, the download stopped with nothing written, the
 * app's next; a release that keeps the same image costs one header */
static void test_ax_have(void)
{
    char st[128];
    int from, ks[1] = {0};
    uint8_t slot = 9;
    devui_fw_ax_header_t h;
    reset_all();
    ax_setup(true, C6_TWO);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    ax_apply(7, 0);
    make_ax(0, 8, 11, sk); /* the same image, its header for the release 8 */
    make_artifact(8, 2, sk, pk);
    from = f.n_sent;
    offer_ax(8, ks, 1, 0);
    CHECK(ax_download(0) == DEVUI_FW_AX_HAVE);
    CHECK(ax.begins == 1 && ax.writes > 0 && ax.commits == 1); /* the ones of the release 7 only */
    CHECK(p.url_starts == 4 && strstr(p.url, "/app.dvfw") != NULL); /* 7: two; 8: the header, then the app */
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_attachment_find(&eng, "c6", &slot, &h) == DEVUI_OK && slot == 0u && h.release == 7u);
    devui_conn_deinit(&conn);
}

/* the reversion (A6): the attachment of the release confirmed is never written over; the new one goes to the other
 * partition, and after a reversion the image before finds its own; the next release again spares it */
static void test_ax_rollback(void)
{
    char st[128];
    int from, ks[1] = {0};
    uint8_t slot = 9;
    devui_fw_ax_header_t h;
    reset_all();
    ax_setup(true, C6_TWO);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    ax_apply(7, 0); /* c6 A in c6_0 */
    make_ax(0, 8, 22, sk);
    make_artifact(8, 2, sk, pk);
    offer_ax(8, ks, 1, 0);
    CHECK(ax_download(0) == 0u);
    CHECK(memcmp(ax.hdr[1], axart[0], DEVUI_FW_AX_HEADER_LEN) == 0); /* B in c6_1: A spared */
    url_download(sizeof art);
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_attachment_find(&eng, "c6", &slot, &h) == DEVUI_OK && slot == 1u && h.release == 8u);
    to_ready(0);
    app.healthy = 0;
    f.now += 60001;
    devui_conn_tick(&conn);
    CHECK(p.reverts == 1);
    p.pending_verify = false;
    restart_board(); /* the image of the release 7 again */
    CHECK(devui_ota_attachment_find(&eng, "c6", &slot, &h) == DEVUI_OK && slot == 0u && h.release == 7u);
    app.healthy = 1;
    make_ax(0, 9, 33, sk);
    make_artifact(9, 2, sk, pk);
    to_ready(0);
    from = f.n_sent;
    offer_ax(9, ks, 1, 0);
    CHECK(ax_download(0) == 0u);
    CHECK(memcmp(ax.hdr[1], axart[0], DEVUI_FW_AX_HEADER_LEN) == 0); /* C over B, A spared again */
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    devui_conn_deinit(&conn);
    /* one partition only: written over, the release confirmed loses its copy (documented) */
    reset_all();
    ax_setup(true, C6_ONE);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    ax_apply(7, 0);
    make_ax(0, 8, 22, sk);
    make_artifact(8, 2, sk, pk);
    offer_ax(8, ks, 1, 0);
    CHECK(ax_download(0) == 0u && memcmp(ax.hdr[0], axart[0], DEVUI_FW_AX_HEADER_LEN) == 0);
    devui_conn_deinit(&conn);
}

/* espaco (§13m.3) before anything: an attachment with no partition, a board with no attachments (no ATTACH in its
 * HELLO), an image larger than the partition */
static void test_ax_refusals(void)
{
    char st[128];
    int from, ks[1] = {2}, k0[1] = {0};
    devui_tlv_t t;
    reset_all();
    ax_setup(true, C6_TWO);
    make_ax(2, 7, 11, sk);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    from = f.n_sent;
    offer_ax(7, ks, 1, 0); /* "gps": no partition */
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:6");
    from = f.n_sent;
    offer_ax(7, k0, 1, AXCAP + 1u);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:6");
    CHECK(p.url_starts == 0 && ax.begins == 0 && eng.brake_fails == 0);
    devui_conn_deinit(&conn);
    reset_all();
    ax_setup(false, C6_TWO);
    to_ready(0);
    CHECK(hello_tlv(DEVUI_TLV_FW_CAPS, &t) && (devui_get_u32(t.value) & DEVUI_FW_CAP_ATTACH) == 0u);
    make_ax(0, 7, 11, sk);
    from = f.n_sent;
    offer_ax(7, k0, 1, 0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:6");
    devui_conn_deinit(&conn);
}

/* an attachment's failures are the release's (falhou, the TEXT with its name), with nothing promoted and the app's
 * download never started: a signature by another key (before the first write), a bit flipped seen by the read back
 * (the header never written: the partition empty, nothing found) */
static void test_ax_failures(void)
{
    char st[128], text[40];
    int from, ks[1] = {0};
    uint8_t slot;
    devui_fw_ax_header_t h;
    reset_all();
    ax_setup(true, C6_TWO);
    make_ax(0, 7, 11, sk_other);
    to_ready(0);
    from = f.n_sent;
    offer_ax(7, ks, 1, 0);
    CHECK(ax_download(0) == DEVUI_FW_E_SIGNATURE);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:6");
    last_status_text(text, sizeof text);
    CHECK_STREQ(text, "anexo c6");
    CHECK(ax.begins == 0 && ax.commits == 0 && p.url_starts == 1 && p.begins == 0 && p.set_boots == 0);
    make_ax(0, 7, 11, sk);
    ax.flip_on_read = true;
    from = f.n_sent;
    offer_ax(7, ks, 1, 0);
    CHECK(ax_download(0) == 0u);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 7:12");
    CHECK(ax.commits == 0 && ax.hdr[0][0] == 0xFFu && p.url_starts == 2 && p.set_boots == 0);
    CHECK(devui_ota_attachment_find(&eng, "c6", &slot, &h) == DEVUI_ERR_NOT_FOUND);
    /* the third failure in a row suspends the release, as any (D-OTA23) */
    from = f.n_sent;
    offer_ax(7, ks, 1, 0);
    CHECK(ax_download(0) == 0u);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 4");
    devui_conn_deinit(&conn);
}

/* the review of 22/11 (high): the same release offered again during its download (the Borda offers at every HELLO, and
 * the URL mode's download goes on across a reconnection) is refused busy, and the download under way keeps its
 * attachments: in the middle of one, and between it and the app's; every attachment written, the record with it */
static void test_ax_offer_during_download(void)
{
    char st[160];
    int from, ks[1] = {0};
    size_t half = sizeof axart[0] / 2u, at = 0;
    uint8_t slot = 9;
    devui_fw_ax_header_t h;
    reset_all();
    ax_setup(true, C6_TWO);
    make_ax(0, 7, 11, sk);
    to_ready(0);
    from = f.n_sent;
    offer_ax(7, ks, 1, 0);
    while (at < half) {
        CHECK(devui_ota_feed(&eng, axart[0] + at, 500) == 0u);
        at += 500;
    }
    drop_link();
    to_ready(0);
    offer_ax(7, ks, 1, 0); /* the reconnection's HELLO: offered again, in the middle of the attachment */
    while (at < sizeof axart[0]) {
        size_t n = sizeof axart[0] - at < 500u ? sizeof axart[0] - at : 500u;
        CHECK(devui_ota_feed(&eng, axart[0] + at, n) == 0u);
        at += n;
    }
    p.url_busy = true; /* the attachment's task still closes: the app's waits */
    devui_ota_url_end(&eng, 0, 0);
    devui_conn_tick(&conn);
    CHECK(p.url_starts == 1);
    offer_ax(7, ks, 1, 0); /* and again between the attachment and the app */
    p.url_busy = false;
    devui_conn_tick(&conn);
    CHECK(p.url_starts == 2 && strstr(p.url, "/app.dvfw") != NULL);
    url_download(sizeof art);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "1 2:1 2:1 4");
    CHECK(ax.commits == 1 && eng.axpend.n == 1u && eng.axpend.release == 7u);
    p.pending_verify = true;
    restart_board();
    CHECK(devui_ota_attachment_find(&eng, "c6", &slot, &h) == DEVUI_OK && slot == 0u);
    devui_conn_deinit(&conn);
}

/* two attachments that find one partition (c6 slot 0 and c6_0 alone are both c6_0): espaco, nothing written */
static void test_ax_one_partition_two_names(void)
{
    char st[64];
    int from, ks[2] = {0, 3};
    reset_all();
    ax_setup(true, C6_TWO);
    make_ax(0, 7, 11, sk);
    make_ax(3, 7, 12, sk);
    to_ready(0);
    from = f.n_sent;
    offer_ax(7, ks, 2, 0);
    statuses(from, st, sizeof st);
    CHECK_STREQ(st, "2:6");
    CHECK(p.url_starts == 0 && ax.begins == 0);
    devui_conn_deinit(&conn);
}

int main(void)
{
    uint8_t seed[32];
    memset(seed, 0x11, sizeof seed);
    crypto_ed25519_key_pair(sk, pk, seed);
    memset(seed, 0x22, sizeof seed);
    crypto_ed25519_key_pair(sk_other, pk_other, seed);
    test_hello_caps();
    test_url_good();
    test_bad_signature();
    test_progress();
    test_flip_after_end();
    test_confirm();
    test_unhealthy_reverts();
    test_bootloader_reverted();
    test_interrupted_and_brake();
    test_channel();
    test_channel_only();
    test_channel_window();
    test_channel_stall_resumes();
    test_channel_stall_gives_up();
    test_channel_stall_ms();
    test_8266_one_piece();
    test_8266_bad_signature();
    test_8266_confirm();
    test_8266_not_copied();
    test_8266_copy_cut();
    test_refusals();
    test_offer_mismatch();
    test_short_and_net();
    test_hash_closed_on_failure();
    test_cut_at_promotion();
    test_progress_and_quota();
    test_on_ready_later();
    test_no_ota();
    test_one_bucket();
    test_deadline_to_reconnect();
    test_mark_valid_fails();
    test_offer_while_closing();
    test_valid_at_boot();
    test_valid_meanwhile();
    test_floor_ring();
    test_promote_yields();
    test_revision_guard();
    test_ax_good();
    test_ax_have();
    test_ax_rollback();
    test_ax_refusals();
    test_ax_failures();
    test_ax_offer_during_download();
    test_ax_one_partition_two_names();
    test_ax_dest_good();
    test_ax_dest_have();
    test_ax_dest_failures();
    test_ax_dest_record();
    test_ax_dest_refusals();
    test_ax_dest_mixed();
    test_ax_dest_cable();
    test_ax_record_17();
    /* the factory reset keeps the OTA's state: the floor never goes back (devui_reset_keeps_key) */
    {
        int i, kept = 0;
        reset_all();
        to_ready(0);
        offer(7, DEVUI_FW_MODE_URL, 2, pk, IMG);
        url_download(sizeof art);
        for (i = 0; i < f.n_kv; i++) {
            if (strncmp(f.kv[i].key, "devui.fw_", 9) == 0) {
                CHECK(devui_reset_keeps_key(f.kv[i].key));
                kept++;
            }
        }
        CHECK(kept >= 3); /* the mark, the FW_LAST and the promoted release */
        CHECK(!devui_reset_keeps_key("devui.owner"));
        devui_conn_deinit(&conn);
    }
    return TEST_RESULT();
}

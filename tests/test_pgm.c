/* The core built as on the ESP8266 (F2, decision of 18/10): the "8266" profile (devui_config.h, DEVUI_PROFILE_8266)
 * and the constants in the flash (DEVUI_PGM), on the PC. tests/CMakeLists.txt builds the core again for it with both on
 * and tests/pgm/pgmspace.h in place of the ESP8266 core's.
 *
 *   - the profile's limits reach the core: the buffers (1 KB), the sessions tracked (4: a config of 16 is cut to them),
 *     the largest message (1,014 B), and no trust orders' handler even with order keys and a verify;
 *   - the app's bundle and manifest are read only through DEVUI_CONST_READ (memcpy_P there): here they live in a region
 *     of memory the test keeps unreadable (as the ESP8266's flash is to a byte read, Exception 3 of the measurement of
 *     17/10), opened only inside memcpy_P. A direct read by the core is a SIGSEGV: the test fails by crashing. The
 *     manifest's check at init and the bundle's upload are both run, and the bytes the upload sends are the bundle's;
 *   - the core's log texts (DEVUI_STR) reach the log whole, the ones log_hex builds included.
 * Where there is no mmap (Windows), the region is plain memory: the same checks, without the trap. */

#define _DEFAULT_SOURCE /* mmap's MAP_ANONYMOUS under -std=c99 */

#include "devui/devui_conn.h"
#include "devui_test.h"
#include "sha256.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/mman.h>
#include <unistd.h>
#define TRAP 1
#else
#define TRAP 0
#endif

/* --- the "flash": one region, unreadable but inside memcpy_P ----------------------------------------------------- */

static uint8_t *flash;
static size_t flash_size;
static unsigned flash_reads; /* memcpy_P calls that read it */

static void flash_lock(int readable)
{
#if TRAP
    if (mprotect(flash, flash_size, readable ? PROT_READ | PROT_WRITE : PROT_NONE) != 0) {
        perror("mprotect");
        exit(2);
    }
#else
    (void)readable;
#endif
}

static int in_flash(const void *p)
{
    return (const uint8_t *)p >= flash && (const uint8_t *)p < flash + flash_size;
}

void *memcpy_P(void *dst, const void *src, size_t n)
{
    if (!in_flash(src)) {
        return memcpy(dst, src, n); /* the core's texts (log_hex): in the RAM on the PC */
    }
    flash_reads++;
    flash_lock(1);
    memcpy(dst, src, n);
    flash_lock(0);
    return dst;
}

/* --- a HAL ------------------------------------------------------------------------------------------------------- */

static uint8_t pub[65];
static char log_all[4096];
static uint8_t sent[8192];
static size_t sent_len;
static unsigned frames;
static uint8_t last_hello[DEVUI_CONN_TXBUF]; /* the last HELLO sent, whole */
static size_t last_hello_len;

static int h_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    (void)ctx;
    if (in_flash(data)) { /* as the ESP8266 port's: a copy of the flash, a piece at a time */
        uint8_t *copy = (uint8_t *)malloc(n > 0 ? n : 1);
        size_t i;
        if (copy == NULL) {
            return DEVUI_ERR;
        }
        for (i = 0; i < n; i += 64) {
            memcpy_P(copy + i, data + i, n - i < 64 ? n - i : 64);
        }
        test_sha256(copy, n, out);
        free(copy);
    } else {
        test_sha256(data, n, out);
    }
    return DEVUI_OK;
}

static int h_pubkey(void *ctx, uint8_t out[65])
{
    (void)ctx;
    memcpy(out, pub, 65);
    return DEVUI_OK;
}

static int h_random(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    memset(out, 0x42, n);
    return DEVUI_OK;
}

static uint8_t last_signed[32]; /* the hash the last signature was asked for */

static int h_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    (void)ctx;
    memcpy(last_signed, hash, 32);
    memset(sig, 1, 64);
    return DEVUI_OK;
}

static int h_verify(void *ctx, const uint8_t key[65], const uint8_t hash[32], const uint8_t *sig)
{
    (void)ctx, (void)key, (void)hash, (void)sig;
    return DEVUI_OK;
}

static uint64_t h_now(void *ctx)
{
    (void)ctx;
    return 1000;
}

static void h_log(void *ctx, devui_log_level_t level, const char *msg)
{
    (void)ctx, (void)level;
    if (strlen(log_all) + strlen(msg) + 2 < sizeof log_all) {
        strcat(log_all, msg);
        strcat(log_all, "\n");
    }
}

static int h_connect(void *ctx, const char *host, const char *id)
{
    (void)ctx, (void)host, (void)id;
    return DEVUI_OK;
}

static unsigned hellos;

static uint32_t h_health(void *ctx)
{
    (void)ctx;
    return 1234u;
}

/* The diagnosis of a drop (spec §6.2.1, P61): the ESP8266 port always sets both (devui_esp8266.cpp) */
static bool h_last_drop(void *ctx, uint8_t *reason, uint16_t *code)
{
    (void)ctx;
    *reason = 2;
    *code = 1012;
    return true;
}

static bool h_wifi_rssi(void *ctx, int8_t *dbm)
{
    (void)ctx;
    *dbm = -71;
    return true;
}

static int h_send(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    frames++;
    if (len >= DEVUI_HDR_SIZE && frame[0] == DEVUI_T_HELLO) {
        hellos++;
        last_hello_len = len <= sizeof last_hello ? len : 0;
        memcpy(last_hello, frame, last_hello_len);
    }
    /* a BUNDLE_CHUNK's payload, after its 8 B header (spec §3.1, §9) */
    if (len > DEVUI_HDR_SIZE && frame[0] == DEVUI_T_BUNDLE_CHUNK && sent_len + len - DEVUI_HDR_SIZE <= sizeof sent) {
        memcpy(sent + sent_len, frame + DEVUI_HDR_SIZE, len - DEVUI_HDR_SIZE);
        sent_len += len - DEVUI_HDR_SIZE;
    }
    return DEVUI_OK;
}

static void h_close(void *ctx, uint16_t code)
{
    (void)ctx, (void)code;
}

static int h_load(void *ctx, const char *key, void *buf, size_t *len)
{
    (void)ctx, (void)key, (void)buf, (void)len;
    return DEVUI_ERR_NOT_FOUND;
}

static int h_store(void *ctx, const char *key, const void *buf, size_t len)
{
    (void)ctx, (void)key, (void)buf, (void)len;
    return DEVUI_OK;
}

/* The OTA's hook of the HELLO (devui_conn_fw_t.hello), standing for the TLVs that make a HELLO longer: one TLV of
 * hello_pad bytes, header and all. */
static size_t hello_pad;

static bool fw_hello(void *ctx, uint8_t *p, size_t cap, size_t *used, bool longest)
{
    static const uint8_t zeros[1024] = {0};
    (void)ctx, (void)longest;
    return hello_pad < 3u || devui_tlv_put(p, cap, used, 0x7Fu, zeros, (uint16_t)(hello_pad - 3u));
}

static void fw_frame(void *ctx, struct devui_conn_s *c, uint8_t type, const uint8_t *payload, size_t len)
{
    (void)ctx, (void)c, (void)type, (void)payload, (void)len;
}

static void fw_link(void *ctx, struct devui_conn_s *c, bool up)
{
    (void)ctx, (void)c, (void)up;
}

static void fw_tick(void *ctx, struct devui_conn_s *c, uint64_t now)
{
    (void)ctx, (void)c, (void)now;
}

static const devui_conn_fw_t fw_pad = {fw_hello, fw_frame, fw_link, fw_tick, NULL};

/* The last HELLO sent was signed over the transcript of spec §6.2: the context, the nonce, the device_id, the host,
 * the conn_id and the HELLO's TLVs as they went on the wire, without the SIGNATURE (its last 67 B). */
static bool hello_signed_ok(const devui_conn_t *c, const char *host)
{
    static uint8_t tr[2048];
    uint8_t want[32];
    size_t tlvs, n;
    if (last_hello_len < DEVUI_HDR_SIZE + 67u) {
        return false;
    }
    tlvs = last_hello_len - DEVUI_HDR_SIZE - 67u;
    if (last_hello[DEVUI_HDR_SIZE + tlvs] != DEVUI_TLV_SIGNATURE) {
        return false;
    }
    n = devui_hello_transcript(tr, sizeof tr, c->nonce, c->device_id, host, c->conn_id, last_hello + DEVUI_HDR_SIZE, tlvs);
    if (n == 0 || h_sha256(NULL, tr, n, want) != DEVUI_OK) {
        return false;
    }
    return memcmp(want, last_signed, 32) == 0;
}

static devui_hal_t hal(void)
{
    devui_hal_t h;
    memset(&h, 0, sizeof h);
    h.transport.connect = h_connect;
    h.transport.send = h_send;
    h.transport.close = h_close;
    h.storage.load = h_load;
    h.storage.store = h_store;
    h.crypto.random = h_random;
    h.crypto.sha256 = h_sha256;
    h.crypto.public_key = h_pubkey;
    h.crypto.sign = h_sign;
    h.crypto.verify = h_verify;
    h.clock.now_ms = h_now;
    h.log.write = h_log;
    return h;
}

#define BUNDLE_SIZE 3000u
#define MANIFEST_MAX 200u

/* The manifest of the bundle in the flash, naming hash32 (as tools/devui_pack.py writes it, the fields that matter) */
static size_t put_manifest(uint8_t *at, const uint8_t hash32[32])
{
    char m[MANIFEST_MAX];
    int i, n = snprintf(m, sizeof m, "{\"container_sha256\":\"");
    for (i = 0; i < 32; i++) {
        n += snprintf(m + n, sizeof m - (size_t)n, "%02x", hash32[i]);
    }
    n += snprintf(m + n, sizeof m - (size_t)n, "\",\"format\":\"DVU1\"}");
    memcpy(at, m, (size_t)n);
    return (size_t)n;
}

int main(void)
{
    static devui_conn_t c;
    static const uint8_t order_keys[3][65] = {{4}, {4}, {4}};
    static const uint8_t root_hashes[1][32] = {{1}};
    uint8_t hash[32], bad[32];
    devui_hal_t h = hal();
    devui_conn_config_t cfg;
    size_t man_len, i;
    uint8_t *bundle, *manifest;
    int rc;

    /* the profile reaches the core's sizes */
    CHECK(DEVUI_CONN_TXBUF == 1024u && DEVUI_CONN_TXQ == 1024u);
    CHECK(DEVUI_CONN_CTLQ == 160u);
    CHECK(DEVUI_RX_MAX_SESSIONS == 4u && DEVUI_TRUST_ORDERS == 0);
    /* 4,232 B on the ESP8266 (measured on 18/10, the port's log at begin), 4,056 B before the backlog of the "try
     * again" (decision of 18/10, item 6); 4,584 B on a 64-bit host; 13,056 B with the defaults before it; +136 B
     * with the owner keys an OWNER_KEY brought (F3 T4.10, P72 A1, 27/10: two points of 65 B, the sequence). The calls
     * of another device (F3 B18 stage 4, 27/10: the DEVUI_CALL_MAX slots of devui_conn_call, 4 of 32 B on a 64-bit
     * host and of 24 B on the ESP8266) add 128 B on a 64-bit host and 96 B on the ESP8266; with both, 4,960 B on a
     * 64-bit host, measured on 27/10. The simple database (P82, T17.3, 10/11: the DEVUI_DB_MAX slots of devui_conn_db,
     * 4 of 32 B on a 64-bit host and of 24 B on the ESP8266, and the queue's state; its records live in the app's
     * room) adds 192 B on a 64-bit host: 5,152 B, measured on 10/11. The owner account's preferences (P83, T23.2,
     * 10/11: the PREFS frame kept in the connection, the IANA zone, the POSIX rule and the language, with has_prefs)
     * add 184 B: 5,336 B on a 64-bit host, measured on 11/11 in the final round of the P84 (T26.2). The memory's
     * review of 26/11/2026 took the HELLO's transcript out of it (512 B) and made the connection's host a pointer
     * without the orders' handler (254 B): 4,632 B on a 64-bit host, measured on 27/11; on the ESP8266, 4,136 B. The
     * requests through the cloud (spec §13o, 19/12/2026: the DEVUI_FETCH_MAX slots of devui_conn_fetch, 2 of 64 B on a
     * 64-bit host and of 56 B on the ESP8266, and the FETCH_QUOTA's bucket) add 168 B: 4,800 B on a 64-bit host,
     * measured on 19/12 against 4,632 B of the main before them (6e9ed9b). They replace a second TLS of tens of KB on
     * the board that uses them; DEVUI_FETCH_MAX 0 takes them out */
    printf("sizeof(devui_conn_t) no perfil 8266: %u B\n", (unsigned)sizeof(devui_conn_t));
    CHECK(sizeof(devui_conn_t) < 4900u); /* the transcript's buffer (512 B) or the host's copy (254 B) back in it would
                                          * not pass */

    flash_size = 2u * 4096u;
#if TRAP
    flash = (uint8_t *)mmap(NULL, flash_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(flash != MAP_FAILED);
    if (flash == MAP_FAILED) {
        return TEST_RESULT();
    }
#else
    flash = (uint8_t *)malloc(flash_size);
#endif
    bundle = flash;
    manifest = flash + 4096u;
    memcpy(bundle, "DVU1", 4);
    for (i = 4; i < BUNDLE_SIZE; i++) {
        bundle[i] = (uint8_t)(i * 7u + 3u);
    }
    test_sha256(bundle, BUNDLE_SIZE, hash);
    man_len = put_manifest(manifest, hash);
    flash_lock(0); /* from here on, only memcpy_P reads it */

    memset(pub, 0, sizeof pub);
    pub[0] = 4;
    memset(&cfg, 0, sizeof cfg);
    cfg.host = "gw.example";
    cfg.sdk_version = "0.0.0";
    cfg.chip = "esp8266";
    cfg.max_rx_frame = 1024;
    cfg.max_rx_msg = 1024;
    cfg.session_window = 1024;
    cfg.max_tx_msg = 4096;   /* cut to what the queue holds */
    cfg.max_sessions = 16;   /* cut to the sessions tracked */
    cfg.bundle = bundle;
    cfg.bundle_size = BUNDLE_SIZE;
    cfg.manifest = manifest;
    cfg.manifest_size = man_len;
    cfg.order_keys = order_keys; /* with a verify in the HAL: the handler would be on, but it is compiled out */
    cfg.root_hashes = root_hashes;
    cfg.n_root_hashes = 1;

    rc = devui_conn_init(&c, &h, &cfg, NULL);
    CHECK(rc == DEVUI_OK);
    CHECK(c.cfg.max_sessions == 4u);
    CHECK(c.cfg.max_tx_msg == 1024u - DEVUI_CONN_TXQ_HDR);
    CHECK(!c.trust_on);
    CHECK(strstr(log_all, "handler is compiled out") != NULL); /* a DEVUI_STR text, whole */
    CHECK(flash_reads > 0);
    CHECK(memcmp(c.bundle_hash, hash, 32) == 0);

    /* the upload reads the bundle through DEVUI_CONST_READ: what goes out is the bundle */
    c.state = DEVUI_CONN_READY;
    c.uploading = true;
    c.upload_offset = 0;
    c.uplink_in_flight = 0;
    c.params.uplink_window = 8192;
    c.params.max_tx_frame = 1024;
    {
        unsigned before = flash_reads;
        devui_conn_tick(&c);
        CHECK(frames > 0 && sent_len > 0);
        CHECK(flash_reads > before);
        CHECK(sent_len == BUNDLE_SIZE);
        flash_lock(1);
        CHECK(sent_len <= BUNDLE_SIZE && memcmp(sent, bundle, sent_len) == 0);
        flash_lock(0);
    }

    /* a manifest naming another hash: refused, read through DEVUI_CONST_READ too, and said whole in the log */
    memcpy(bad, hash, 32);
    bad[31] ^= 1u;
    flash_lock(1);
    man_len = put_manifest(manifest, bad);
    flash_lock(0);
    cfg.manifest_size = man_len;
    log_all[0] = '\0';
    rc = devui_conn_init(&c, &h, &cfg, NULL);
    CHECK(rc == DEVUI_ERR_MANIFEST);
    CHECK(strstr(log_all, "pack the web folder again") != NULL);
    CHECK(!devui_manifest_names(manifest, man_len, hash));
    CHECK(devui_manifest_names(manifest, man_len, bad));
    devui_conn_deinit(&c);

    /* log_hex: a DEVUI_STR before and after, joined in the RAM (an unknown frame type, P7) */
    {
        uint8_t frame[DEVUI_HDR_SIZE] = {0x7E, 0, 0, 0, 0, 0, 0, 0};
        flash_lock(1);
        man_len = put_manifest(manifest, hash);
        flash_lock(0);
        cfg.manifest_size = man_len;
        CHECK(devui_conn_init(&c, &h, &cfg, NULL) == DEVUI_OK);
        c.state = DEVUI_CONN_CONNECTING; /* as the tick leaves it, for devui_conn_on_open */
        devui_conn_on_open(&c);          /* the receive engine set up, then as if the HELLO_ACK had come */
        devui_rx_set_phase(&c.rx, DEVUI_PHASE_READY);
        c.state = DEVUI_CONN_READY;
        log_all[0] = '\0';
        devui_conn_on_message(&c, frame, sizeof frame);
        CHECK(strstr(log_all, "unknown frame type 0x7e ignored (P7)") != NULL);
        devui_conn_deinit(&c);
    }
    /* the HELLO's signed transcript and txbuf (1,024 B in the profile): send_hello builds the transcript in txbuf,
     * around the TLVs, and a config whose longest transcript would not fit it is refused at init; the longest one that
     * passes init signs its HELLO, over the transcript of the spec (the F2 review of 18/10). Until the memory's review
     * of 26/11/2026 the transcript had a buffer of its own, 512 B in the profile, and this config's HELLO filled it:
     * 71 B of transcript, the host and 405 B of TLVs (a PREV_CONN_ID, both health values and, as the ESP8266 port
     * sets them, LAST_DROP and WIFI_RSSI, 10 B, spec §6.2.1; OPTIONS, 7 B, which the SDK sends always since F3 B18 for
     * its API sessions bit, A12; and KEY_STORE, 5 B, always since F3 T5.5, §13c.10), so a host of 37 characters was
     * one byte too many. Now that one fits; the OTA's hook stands for what makes a HELLO longer (fw_pad): with a host
     * of 36 characters, 512 B of it make the 1,024 B exactly, and 513 make 1,025. */
    {
        static const char fw32[] = "fw-0123456789abcdef0123456789abc";
        static const char key64[] = "pk-0123456789abcdef0123456789abcdef0123456789abcdef0123456789abc";
        char host[64];
        devui_conn_config_t big = cfg;
        uint8_t p[64], f[DEVUI_HDR_SIZE + 64], t8[8] = {0};
        size_t u = 0;
        devui_hdr_t hd = {DEVUI_T_CHALLENGE, 0, 0, 1};
        unsigned before;
        CHECK(strlen(fw32) == 32u && strlen(key64) == 64u);
        CHECK(strlen("arduino-esp8266 3.1.2-0123456789") == 32u);
        flash_lock(1);
        man_len = put_manifest(manifest, hash);
        flash_lock(0);
        big.manifest_size = man_len;
        big.fw_version = fw32;
        big.project_key = key64;
        big.platform_version = "arduino-esp8266 3.1.2-0123456789"; /* 32, the longest the HELLO takes */
        big.heap_min = h_health;
        big.stack_slack = h_health;
        big.last_drop = h_last_drop;
        big.wifi_rssi = h_wifi_rssi;
        memset(host, 'h', 37);
        host[37] = '\0';
        big.host = host;
        CHECK(devui_conn_init(&c, &h, &big, NULL) == DEVUI_OK); /* 513 B: one too many for the 512 B of before */
        devui_conn_deinit(&c);
        big.fw = &fw_pad;
        host[36] = '\0';
        hello_pad = 513;
        log_all[0] = '\0';
        CHECK(devui_conn_init(&c, &h, &big, NULL) == DEVUI_ERR); /* 71 + 36 + 405 + 513 = 1,025 B */
        CHECK(strstr(log_all, "HELLO too long for this build's buffer (DEVUI_CONN_CTLBUF)") != NULL);
        hello_pad = 512; /* 1,024 B: passes, and its longest HELLO is signed at the CHALLENGE */
        CHECK(devui_conn_init(&c, &h, &big, NULL) == DEVUI_OK);
        c.has_prev = true; /* a reconnection: the HELLO cites the last connection */
        c.state = DEVUI_CONN_CONNECTING;
        devui_conn_on_open(&c);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_NONCE, pub, 32);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CONN_ID, pub, 8);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_SERVER_TIME_MS, t8, 8);
        devui_hdr_encode(&hd, f);
        memcpy(f + DEVUI_HDR_SIZE, p, u);
        log_all[0] = '\0';
        before = hellos;
        devui_conn_on_message(&c, f, DEVUI_HDR_SIZE + u);
        CHECK(hellos == before + 1u);
        CHECK(strstr(log_all, "HELLO signature failed") == NULL);
        CHECK(c.state == DEVUI_CONN_WAIT_HELLO_ACK);
        /* the frame is the header, the 917 B of TLVs and the SIGNATURE; signed over the 1,024 B of its transcript */
        CHECK(last_hello_len == DEVUI_HDR_SIZE + 405u + 512u + 67u);
        CHECK(hello_signed_ok(&c, host));
        hello_pad = 0;
        devui_conn_deinit(&c);
    }
    /* F3 T4.2 (spec §13c.4): the bundle's signature lives in the flash with the bundle (PROGMEM, devui_bundle.h) and
     * reaches the HELLO through DEVUI_CONST_READ only (a direct read is the trap's SIGSEGV). Its 75 B counted in the
     * 512 B the transcript had until the memory's review of 26/11/2026, where the longest config of the block above
     * could not be signed; in txbuf it fits (547 B), as a config of the usual lengths does. */
    {
        static const char fw32[] = "fw-0123456789abcdef0123456789abc";
        static const char key64[] = "pk-0123456789abcdef0123456789abcdef0123456789abcdef0123456789abc";
        uint8_t *sig = manifest + MANIFEST_MAX; /* in the "flash", after the manifest */
        devui_conn_config_t sg = cfg;
        uint8_t p[64], f[DEVUI_HDR_SIZE + 64], t8[8] = {0};
        size_t u = 0, off;
        devui_hdr_t hd = {DEVUI_T_CHALLENGE, 0, 0, 1};
        unsigned before = flash_reads;
        int found = 0;
        flash_lock(1);
        for (i = 0; i < DEVUI_BUNDLE_SIG_LEN; i++) {
            sig[i] = (uint8_t)(0xA0u + i);
        }
        man_len = put_manifest(manifest, hash);
        flash_lock(0);
        sg.manifest_size = man_len;
        sg.bundle_sig = sig;
        sg.fw_version = fw32;
        sg.project_key = key64;
        sg.platform_version = "arduino-esp8266 3.1.2-0123456789";
        sg.heap_min = h_health;
        sg.stack_slack = h_health;
        sg.last_drop = h_last_drop;
        sg.wifi_rssi = h_wifi_rssi;
        sg.host = "h";
        log_all[0] = '\0';
        CHECK(devui_conn_init(&c, &h, &sg, NULL) == DEVUI_OK); /* 71 + 1 + 400 + 75 B: over the 512 of before */
        devui_conn_deinit(&c);
        /* the usual lengths: a project key of 24, a version of 8, the core's version as the platform's */
        sg.fw_version = "1.0.0-rc";
        sg.project_key = "pk_0123456789abcdefghijk";
        sg.platform_version = "3.1.2";
        sg.host = "gw.thingface.com";
        CHECK(devui_conn_init(&c, &h, &sg, NULL) == DEVUI_OK);
        c.state = DEVUI_CONN_CONNECTING;
        devui_conn_on_open(&c);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_NONCE, pub, 32);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_CONN_ID, pub, 8);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_SERVER_TIME_MS, t8, 8);
        devui_hdr_encode(&hd, f);
        memcpy(f + DEVUI_HDR_SIZE, p, u);
        log_all[0] = '\0';
        last_hello_len = 0;
        devui_conn_on_message(&c, f, DEVUI_HDR_SIZE + u);
        CHECK(c.state == DEVUI_CONN_WAIT_HELLO_ACK && last_hello_len > DEVUI_HDR_SIZE);
        CHECK(hello_signed_ok(&c, "gw.thingface.com"));
        CHECK(flash_reads > before);
        for (off = DEVUI_HDR_SIZE; off + 3u <= last_hello_len;) {
            uint16_t l = devui_get_u16(last_hello + off + 1);
            if (last_hello[off] == DEVUI_TLV_BUNDLE_SIG) {
                flash_lock(1);
                found = l == DEVUI_BUNDLE_SIG_LEN && memcmp(last_hello + off + 3, sig, DEVUI_BUNDLE_SIG_LEN) == 0;
                flash_lock(0);
            }
            off += 3u + l;
        }
        CHECK(found);
        devui_conn_deinit(&c);
        /* F3 T5.3 (spec §13c.6): the provisioning token (77 B in the HELLO) did not fit with the signature in the
         * 512 B the transcript had until the memory's review of 26/11/2026, even at the usual lengths; in txbuf the
         * two fit together, and the token is never logged */
        sg.provision_token = "bwp_aaaaaaaaaaaaaaaaaaaaaaaaaa_BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB";
        CHECK(strlen(sg.provision_token) == 74u);
        log_all[0] = '\0';
        CHECK(devui_conn_init(&c, &h, &sg, NULL) == DEVUI_OK);
        CHECK(strstr(log_all, "bwp_") == NULL);
        devui_conn_deinit(&c);
        sg.bundle_sig = NULL;
        CHECK(devui_conn_init(&c, &h, &sg, NULL) == DEVUI_OK);
        devui_conn_deinit(&c);
    }
    /* F3 T4.6 (spec §13c.7): the cloud's owner keys live in the flash on the ESP8266 (PROGMEM, devui_esp8266.cpp) and
     * reach the check only through DEVUI_CONST_READ (a direct read is the trap's SIGSEGV); the reason of an ignored
     * generation, a DEVUI_STR text, reaches the log whole. The HAL's verify here says yes to all: what is under test is
     * the reading of the keys, the fingerprint that picks one, and the log. */
    {
        uint8_t *keys = manifest + MANIFEST_MAX + 128u; /* two points of 65 B, after the bundle's signature */
        uint8_t k0[65], fp[32], p[96], f[DEVUI_HDR_SIZE + 96], g4[4], sg72[72];
        size_t u;
        unsigned before;
        devui_hdr_t hd = {DEVUI_T_OWNER_CHANGED, 0, 0, 5};
        flash_lock(1);
        man_len = put_manifest(manifest, hash);
        for (i = 0; i < 130u; i++) {
            keys[i] = (uint8_t)(0x30u + i);
        }
        keys[0] = 4u;
        keys[65] = 4u;
        memcpy(k0, keys + 65, sizeof k0); /* the second key signs */
        flash_lock(0);
        test_sha256(k0, sizeof k0, fp);
        cfg.manifest_size = man_len;
        cfg.owner_keys = (const uint8_t(*)[65])keys;
        cfg.n_owner_keys = 2;
        CHECK(devui_conn_init(&c, &h, &cfg, NULL) == DEVUI_OK);
        c.state = DEVUI_CONN_CONNECTING;
        devui_conn_on_open(&c);
        devui_rx_set_phase(&c.rx, DEVUI_PHASE_READY);
        c.state = DEVUI_CONN_READY;
        c.params.owned = true;
        /* signed by the second key: taken (the event, then stored) */
        u = 0;
        devui_put_u32(g4, 100u);
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_GEN, g4, 4);
        memset(sg72, 0, sizeof sg72);
        memcpy(sg72, fp, 8); /* the fingerprint of the second key, and a r || s the HAL takes */
        (void)devui_tlv_put(p, sizeof p, &u, DEVUI_TLV_OWNER_SIG, sg72, sizeof sg72);
        devui_hdr_encode(&hd, f);
        memcpy(f + DEVUI_HDR_SIZE, p, u);
        log_all[0] = '\0';
        before = flash_reads;
        devui_conn_on_message(&c, f, DEVUI_HDR_SIZE + u);
        CHECK(c.owner_gen == 100u);
        CHECK(flash_reads >= before + 2u); /* both keys read, by memcpy_P */
        CHECK(strstr(log_all, "ignored") == NULL);
        /* a fingerprint of no key of the firmware: ignored, the reason whole in the log */
        p[u - 72u] ^= 1u;
        devui_put_u32(p + 3, 200u);
        hd.id = 6;
        devui_hdr_encode(&hd, f);
        memcpy(f + DEVUI_HDR_SIZE, p, u);
        log_all[0] = '\0';
        devui_conn_on_message(&c, f, DEVUI_HDR_SIZE + u);
        CHECK(c.owner_gen == 100u);
        CHECK(strstr(log_all, "owner change ignored (key: OWNER_SIG of no owner key of this firmware): generation 200") !=
              NULL);
        devui_conn_deinit(&c);
        cfg.owner_keys = NULL;
        cfg.n_owner_keys = 0;
    }
    printf("leituras da \"flash\" por memcpy_P: %u%s\n", flash_reads, TRAP ? "" : " (sem a armadilha: sem mmap)");
    return TEST_RESULT();
}

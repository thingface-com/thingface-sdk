/* Improv in the LED example (examples/led/main/improv_proto.c), on the PC: the data of "send Wi-Fi settings" that both
 * transports parse (the serial's path through the core split off in F2 T12.2 had no board test), the BLE's RPC packet
 * from writes of 20 B, when the pairing code is given, when a result gets its redirect URL, when the BLE takes a Wi-Fi
 * and when it stays on (decision 28 of 25/10: with an owner, only in the window after the boot). */

#include <stdint.h>
#include <stdlib.h>

#include "devui_test.h"
#include "improv_proto.h"

/* "send Wi-Fi settings" data: SSID length, SSID, password length, password */
static size_t wifi_data(uint8_t *out, const char *ssid, size_t sl, const char *pw, size_t pl)
{
    out[0] = (uint8_t)sl;
    memcpy(out + 1, ssid, sl);
    out[1 + sl] = (uint8_t)pl;
    memcpy(out + 2 + sl, pw, pl);
    return 2 + sl + pl;
}

static void test_wifi_parse(void)
{
    uint8_t d[300], ssid[32], pw[64];
    size_t n, sl = 99;
    char s32[33], p63[64], p64[65];
    memset(s32, 'S', 32);
    memset(p63, 'p', 63);
    memset(p64, 'q', 64);

    n = wifi_data(d, "casa", 4, "segredo1", 8);
    memset(pw, 0x55, sizeof pw);
    CHECK(improv_wifi_parse(d, n, ssid, &sl, pw));
    CHECK(sl == 4 && memcmp(ssid, "casa", 4) == 0 && ssid[4] == 0 && ssid[31] == 0);
    CHECK_STREQ((const char *)pw, "segredo1");

    /* an open network: no password */
    n = wifi_data(d, "aberta", 6, "", 0);
    CHECK(improv_wifi_parse(d, n, ssid, &sl, pw) && sl == 6 && pw[0] == '\0');

    /* the longest of each: an SSID of 32 B (no NUL) and a password of 63 B (with its NUL) */
    n = wifi_data(d, s32, 32, p63, 63);
    CHECK(improv_wifi_parse(d, n, ssid, &sl, pw) && sl == 32 && memcmp(ssid, s32, 32) == 0);
    CHECK(strlen((const char *)pw) == 63);

    /* too long: an SSID of 33 B, a password of 64 B */
    n = wifi_data(d, "SSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS", 33, "x", 1);
    CHECK(!improv_wifi_parse(d, n, ssid, &sl, pw));
    n = wifi_data(d, "casa", 4, p64, 64);
    CHECK(!improv_wifi_parse(d, n, ssid, &sl, pw));

    /* lengths past the data: the password's length byte missing, the password cut short, nothing */
    n = wifi_data(d, "casa", 4, "segredo1", 8);
    CHECK(!improv_wifi_parse(d, 5, ssid, &sl, pw));     /* the SSID, no password length */
    CHECK(!improv_wifi_parse(d, n - 1, ssid, &sl, pw)); /* one byte of the password short */
    CHECK(!improv_wifi_parse(d, 1, ssid, &sl, pw));
    CHECK(!improv_wifi_parse(d, 0, ssid, &sl, pw));
    CHECK(!improv_wifi_parse(NULL, 10, ssid, &sl, pw));
    /* the SSID ends the data exactly: the password's length is not read past it (ASan sees a read of the byte after) */
    {
        uint8_t *exact = malloc(5);
        CHECK(exact != NULL);
        if (exact != NULL) {
            memcpy(exact, "" "casa", 5);
            CHECK(!improv_wifi_parse(exact, 5, ssid, &sl, pw));
            free(exact);
        }
    }
    /* bytes after the password are left alone (the serial's RPC frames the length) */
    CHECK(improv_wifi_parse(d, n + 3, ssid, &sl, pw) && sl == 4);
}

/* an RPC packet: command | length | data | checksum */
static size_t rpc(uint8_t *out, uint8_t cmd, const uint8_t *data, size_t len)
{
    uint8_t sum = 0;
    out[0] = cmd;
    out[1] = (uint8_t)len;
    memcpy(out + 2, data, len);
    for (size_t i = 0; i < 2 + len; i++) {
        sum = (uint8_t)(sum + out[i]);
    }
    out[2 + len] = sum;
    return 3 + len;
}

/* the writes of 20 B a client sends (tools/improv_ble.py, the protocol's minimum MTU): the lengths of each whole
 * packet the reassembly gave, and whether each was valid */
static int feed_in_writes(improv_ble_rx_t *r, const uint8_t *p, size_t n, size_t *whole, int max)
{
    int got = 0;
    for (size_t off = 0; off < n; off += 20) {
        size_t k = n - off < 20 ? n - off : 20;
        for (size_t i = 0; i < k; i++) {
            size_t w = improv_ble_rx_byte(r, p[off + i]);
            if (w != 0 && got < max) {
                whole[got++] = w;
            }
        }
    }
    return got;
}

static void test_ble_packet(void)
{
    improv_ble_rx_t r = {0};
    uint8_t d[300], p[300];
    size_t whole[4], n;
    char p63[64];
    memset(p63, 'p', 63);

    /* the longest Wi-Fi a client sends: 2 + 32 + 63 = 97 B of data, 100 B in 5 writes */
    n = rpc(p, 0x01, d, wifi_data(d, "SSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS", 32, p63, 63));
    CHECK(n == 100);
    CHECK(feed_in_writes(&r, p, n, whole, 4) == 1 && whole[0] == 100);
    CHECK(improv_ble_rpc_valid(r.p, whole[0]));

    /* the longest packet the protocol allows: 255 B of data, 258 B; its length must not wrap to 2 (a uint8_t) */
    memset(d, 0xA5, 255);
    n = rpc(p, 0x7E, d, 255);
    CHECK(n == 258);
    CHECK(feed_in_writes(&r, p, n, whole, 4) == 1 && whole[0] == 258);
    CHECK(improv_ble_rpc_valid(r.p, 258));
    n = rpc(p, 0x7E, d, 253);
    CHECK(feed_in_writes(&r, p, n, whole, 4) == 1 && whole[0] == 256 && improv_ble_rpc_valid(r.p, 256));

    /* two packets back to back in the same writes */
    {
        uint8_t two[20];
        size_t a = rpc(two, 0x03, d, 0), b = rpc(two + a, 0x03, d, 0);
        CHECK(feed_in_writes(&r, two, a + b, whole, 4) == 2 && whole[0] == 3 && whole[1] == 3);
    }

    /* a wrong checksum, a length that does not match */
    n = rpc(p, 0x03, d, 0);
    p[2] ^= 1;
    CHECK(!improv_ble_rpc_valid(p, n));
    n = rpc(p, 0x01, (const uint8_t *)"ab", 2);
    CHECK(improv_ble_rpc_valid(p, n));
    CHECK(!improv_ble_rpc_valid(p, n - 1));
    CHECK(!improv_ble_rpc_valid(p, 2));
    CHECK(!improv_ble_rpc_valid(p, 259));
}

static void test_code_given(void)
{
    /* the happy case: no owner, online, the cloud has the code (DEVUI_EV_PAIR_CODE_ACCEPTED), time left */
    CHECK(improv_code_given(false, true, true, 12000, 600000));
    CHECK(!improv_code_given(false, true, false, 12000, 600000)); /* not accepted yet: until 25/10, 2 s after the code */
    CHECK(!improv_code_given(true, true, true, 12000, 600000));   /* an owner */
    CHECK(!improv_code_given(false, false, true, 12000, 600000)); /* offline */
    CHECK(!improv_code_given(false, true, true, 600000, 600000)); /* expired */
    /* across the wrap of the tick count */
    CHECK(improv_code_given(false, true, true, 0xFFFFFFFFu - 2000u, 500000u));
    CHECK(!improv_code_given(false, true, true, 1000u, 0xFFFFFFFFu - 10u)); /* ended */
}

/* When a result gets its URL (F2 ble-pos): online, once the cloud has the code; none coming after the grace; past the
 * wait, the code there is, or one asked for offline. */
static void test_url_step(void)
{
    improv_url_in_t in = {0};
    /* right after the Wi-Fi: offline, no code, waiting */
    CHECK(improv_url_step(&in) == IMPROV_URL_WAIT);
    in.since_pending_ms = IMPROV_URL_WAIT_MS - 1u;
    CHECK(improv_url_step(&in) == IMPROV_URL_WAIT);
    /* online with a code the cloud does not have yet: wait (until 25/10 it went at once) */
    in.online = true;
    in.has_code = true;
    in.since_online_ms = 100;
    CHECK(improv_url_step(&in) == IMPROV_URL_WAIT);
    in.accepted = true; /* the event */
    CHECK(improv_url_step(&in) == IMPROV_URL_ANSWER);
    /* online with no code: none coming after the grace (an owner): the empty list */
    in.accepted = in.has_code = false;
    in.since_online_ms = IMPROV_ONLINE_GRACE_MS - 1u;
    CHECK(improv_url_step(&in) == IMPROV_URL_WAIT);
    in.since_online_ms = IMPROV_ONLINE_GRACE_MS;
    CHECK(improv_url_step(&in) == IMPROV_URL_ANSWER);
    /* past the wait, online with no code before the grace: still the grace (the app's code comes at the ONLINE) */
    in.since_pending_ms = IMPROV_URL_WAIT_MS;
    in.since_online_ms = 100;
    CHECK(improv_url_step(&in) == IMPROV_URL_WAIT);
    /* past the wait, online with a code not accepted: its acceptance until IMPROV_ACCEPT_WAIT_MS after the ONLINE,
     * then the URL anyway (a 4429: the SDK sends it again) */
    in.has_code = true;
    in.since_online_ms = IMPROV_ACCEPT_WAIT_MS - 1u;
    CHECK(improv_url_step(&in) == IMPROV_URL_WAIT);
    in.since_online_ms = IMPROV_ACCEPT_WAIT_MS;
    CHECK(improv_url_step(&in) == IMPROV_URL_ANSWER);
    /* offline past the wait: the code there is (born offline, or of this boot), else ask for one */
    in.online = false;
    CHECK(improv_url_step(&in) == IMPROV_URL_ANSWER);
    in.has_code = false;
    CHECK(improv_url_step(&in) == IMPROV_URL_ASK);
    /* asked here: its event answers, or IMPROV_CODE_WAIT_MS */
    in.asked_here = true;
    in.since_pending_ms = 0;
    CHECK(improv_url_step(&in) == IMPROV_URL_WAIT);
    in.since_pending_ms = IMPROV_CODE_WAIT_MS;
    CHECK(improv_url_step(&in) == IMPROV_URL_ANSWER);
    in.since_pending_ms = 0;
    in.has_code = true;
    CHECK(improv_url_step(&in) == IMPROV_URL_ANSWER);
}

/* Decision 28 of 25/10: in the window after the boot, a Wi-Fi is taken with an owner too, connected or not; after it,
 * only with no owner (the deauthentication no longer opens an owner's board). */
static void test_ble_auth(void)
{
    CHECK(improv_ble_wifi_auth(true, IMPROV_OWNER_OWNED) == IMPROV_AUTH_ALLOW); /* the window: the physical proof */
    CHECK(improv_ble_wifi_auth(true, IMPROV_OWNER_UNKNOWN) == IMPROV_AUTH_ALLOW);
    CHECK(improv_ble_wifi_auth(true, IMPROV_OWNER_NONE) == IMPROV_AUTH_ALLOW);
    CHECK(improv_ble_wifi_auth(false, IMPROV_OWNER_NONE) == IMPROV_AUTH_ALLOW);
    CHECK(improv_ble_wifi_auth(false, IMPROV_OWNER_OWNED) == IMPROV_AUTH_REFUSE); /* was "allow" with no Wi-Fi */
    CHECK(improv_ble_wifi_auth(false, IMPROV_OWNER_UNKNOWN) == IMPROV_AUTH_ASK);
}

/* Whether the BLE stays on, and the life of a board: with no owner, on; paired in the window, off at its end; paired
 * after it, off at once; an owner from the boot, off at the window's end; the owner unknown past it, ask. */
static void test_ble_fate(void)
{
    const uint32_t window_s = 120;
    struct {
        uint32_t paired_at_s; /* 0: an owner from the boot; UINT32_MAX: never */
        uint32_t off_at_s;    /* the first second the BLE goes off; UINT32_MAX: never */
    } lives[] = {{UINT32_MAX, UINT32_MAX}, {60, 120}, {300, 300}, {0, 120}};
    CHECK(improv_ble_fate(true, IMPROV_OWNER_OWNED) == IMPROV_BLE_KEEP);
    CHECK(improv_ble_fate(true, IMPROV_OWNER_UNKNOWN) == IMPROV_BLE_KEEP);
    CHECK(improv_ble_fate(false, IMPROV_OWNER_NONE) == IMPROV_BLE_KEEP);
    CHECK(improv_ble_fate(false, IMPROV_OWNER_OWNED) == IMPROV_BLE_OFF);
    CHECK(improv_ble_fate(false, IMPROV_OWNER_UNKNOWN) == IMPROV_BLE_ASK);
    for (size_t k = 0; k < sizeof lives / sizeof lives[0]; k++) {
        uint32_t off = UINT32_MAX;
        for (uint32_t t = 0; t < 3600 && off == UINT32_MAX; t++) {
            improv_owner_t o = t >= lives[k].paired_at_s ? IMPROV_OWNER_OWNED : IMPROV_OWNER_NONE;
            if (improv_ble_fate(t < window_s, o) == IMPROV_BLE_OFF) {
                off = t;
            }
        }
        CHECK(off == lives[k].off_at_s);
    }
}

/* Why a result goes with no URL (the log line the install page reads): an owner, whatever else; with no owner, a code
 * means the base is what is missing. The texts are the ones tools/web-install/improv.js looks for. */
static void test_no_url(void)
{
    CHECK(improv_no_url(IMPROV_OWNER_OWNED, false) == IMPROV_NO_URL_OWNED); /* until 30/10 the page said "no base" */
    CHECK(improv_no_url(IMPROV_OWNER_OWNED, true) == IMPROV_NO_URL_OWNED);
    CHECK(improv_no_url(IMPROV_OWNER_NONE, true) == IMPROV_NO_URL_NO_BASE);
    CHECK(improv_no_url(IMPROV_OWNER_UNKNOWN, true) == IMPROV_NO_URL_NO_BASE);
    CHECK(improv_no_url(IMPROV_OWNER_NONE, false) == IMPROV_NO_URL_NO_CODE);
    CHECK(improv_no_url(IMPROV_OWNER_UNKNOWN, false) == IMPROV_NO_URL_NO_CODE);
    CHECK(strcmp(improv_no_url_text(IMPROV_NO_URL_OWNED), "(a placa já tem dono)") == 0);
    CHECK(strcmp(improv_no_url_text(IMPROV_NO_URL_NO_CODE), "(sem código de pareamento)") == 0);
    CHECK(strcmp(improv_no_url_text(IMPROV_NO_URL_NO_BASE), "(sem a base de pareamento da nuvem)") == 0);
}

int main(void)
{
    test_wifi_parse();
    test_ble_packet();
    test_code_given();
    test_url_step();
    test_ble_auth();
    test_ble_fate();
    test_no_url();
    return TEST_RESULT();
}

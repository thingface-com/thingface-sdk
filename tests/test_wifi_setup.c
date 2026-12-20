/* devui_wifi's pure part on the PC (ports/esp-idf/devui_wifi/wifi_setup_core.c; proposal 2026-12-17-wifi-pelo-celular
 * of the hub): the board's network (password, name, the Wi-Fi QR's text), the DNS answer, the route of each request,
 * the scan and the state as JSON, the form the page posts, the reason a join failed and the times of the setup. The
 * DNS and the form take bytes from anyone on the board's network: their malformed inputs are here too. */

#include <stdint.h>
#include <stdlib.h>

#include "devui_test.h"
#include "wifi_setup_core.h"

/* ---- the board's network ---- */

/* a source of bytes of the test: a counter from `*ctx` */
static void counter(uint8_t *buf, size_t n, void *ctx)
{
    unsigned *c = ctx;
    for (size_t i = 0; i < n; i++) {
        buf[i] = (uint8_t)(*c)++;
    }
}

/* 16 bytes from 248 to 255, then 10, 11, 12...: the first ones must be skipped (kept, they would give "23456789") */
static void high_then_low(uint8_t *buf, size_t n, void *ctx)
{
    unsigned *c = ctx;
    for (size_t i = 0; i < n; i++, (*c)++) {
        buf[i] = *c < 16 ? (uint8_t)(248 + *c % 8) : (uint8_t)(*c - 6);
    }
}

static void test_password(void)
{
    char p[WS_PASS_LEN + 1];
    unsigned c = 0;
    ws_password(p, WS_PASS_LEN, counter, &c);
    CHECK_STREQ(p, "23456789"); /* bytes 0..7 */
    CHECK(ws_password_valid(p, WS_PASS_LEN));
    c = 0;
    ws_password(p, WS_PASS_LEN, high_then_low, &c);
    CHECK_STREQ(p, "cdefghjk"); /* 248..255 skipped, never folded into the alphabet; lowercase since 1.18.1 */
    c = 30;
    ws_password(p, WS_PASS_LEN, counter, &c);
    CHECK(p[0] == 'z' && p[1] == '2'); /* 30 is the last symbol, 31 wraps to the first */
    CHECK(ws_password_valid("cdefghjk", WS_PASS_LEN));
    CHECK(ws_password_valid("CDEFGHJK", WS_PASS_LEN)); /* a password drawn before 1.18.1 */
    CHECK(!ws_password_valid("cdefGHJK", WS_PASS_LEN)); /* never a mix of the two */
    CHECK(!ws_password_valid("2345678i", WS_PASS_LEN));
    CHECK(!ws_password_valid("2345678", WS_PASS_LEN));
    CHECK(!ws_password_valid("234567890", WS_PASS_LEN));
    CHECK(!ws_password_valid("2345678O", WS_PASS_LEN)); /* O is not in the alphabet */
    CHECK(!ws_password_valid("2345678l", WS_PASS_LEN));
    CHECK(!ws_password_valid(NULL, WS_PASS_LEN));
    /* the fixed one of a label: 12 characters */
    char f[WS_PASS_FIXED_LEN + 1];
    c = 0;
    ws_password(f, WS_PASS_FIXED_LEN, counter, &c);
    CHECK_STREQ(f, "23456789abcd");
    CHECK(ws_password_valid("23456789ABCD", WS_PASS_FIXED_LEN)); /* a label printed before 1.18.1 stays valid */
    CHECK(ws_password_valid(f, WS_PASS_FIXED_LEN) && !ws_password_valid(f, WS_PASS_LEN));
    c = 0;
    ws_password(f, 99, counter, &c); /* never past WS_PASS_MAX */
    CHECK(strlen(f) == WS_PASS_MAX);
}

static void test_ssid(void)
{
    const uint8_t mac[6] = {0x24, 0x6f, 0x28, 0xaa, 0x3f, 0x2a};
    char s[WS_SSID_MAX + 1];
    ws_ssid(s, "Horas", mac);
    CHECK_STREQ(s, "Horas-3F2A");
    ws_ssid(s, "", mac);
    CHECK_STREQ(s, "ThingFace-3F2A");
    ws_ssid(s, NULL, mac);
    CHECK_STREQ(s, "ThingFace-3F2A");
    /* 27 bytes of prefix fit; a longer one is cut, never inside a UTF-8 character */
    ws_ssid(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123", mac);
    CHECK_STREQ(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0-3F2A");
    CHECK(strlen(s) == WS_SSID_MAX);
    ws_ssid(s, "ABCDEFGHIJKLMNOPQRSTUVWXY\xc3\xa9Z", mac); /* the é (bytes 25 and 26) fits whole */
    CHECK_STREQ(s, "ABCDEFGHIJKLMNOPQRSTUVWXY\xc3\xa9-3F2A");
    ws_ssid(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZ\xc3\xa9Z", mac); /* the é (bytes 26 and 27) would be cut: left out */
    CHECK_STREQ(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZ-3F2A");
    /* drawn at each opening: 4 of the name's alphabet (uppercase), the same cut of the prefix */
    unsigned c = 0;
    ws_ssid_drawn(s, "Horas", counter, &c);
    CHECK_STREQ(s, "Horas-2345");
    c = 0;
    ws_ssid_drawn(s, "Horas", high_then_low, &c);
    CHECK_STREQ(s, "Horas-CDEF");
    c = 0;
    ws_ssid_drawn(s, NULL, counter, &c);
    CHECK_STREQ(s, "ThingFace-2345");
    c = 0;
    ws_ssid_drawn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123", counter, &c);
    CHECK_STREQ(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0-2345");
    CHECK(strlen(s) == WS_SSID_MAX);
}

static void test_qr_text(void)
{
    char t[128];
    CHECK(ws_wifi_qr_text(t, sizeof t, "Horas-3F2A", "H7KX2QNM") == strlen("WIFI:T:WPA;S:Horas-3F2A;P:H7KX2QNM;;"));
    CHECK_STREQ(t, "WIFI:T:WPA;S:Horas-3F2A;P:H7KX2QNM;;");
    ws_wifi_qr_text(t, sizeof t, "a;b,c:d\"e\\f", "x;y");
    CHECK_STREQ(t, "WIFI:T:WPA;S:a\\;b\\,c\\:d\\\"e\\\\f;P:x\\;y;;");
    /* the exact size fits; one byte less does not, and leaves an empty string */
    size_t need = strlen("WIFI:T:WPA;S:Horas-3F2A;P:H7KX2QNM;;") + 1;
    CHECK(ws_wifi_qr_text(t, need, "Horas-3F2A", "H7KX2QNM") == need - 1);
    CHECK(ws_wifi_qr_text(t, need - 1, "Horas-3F2A", "H7KX2QNM") == 0 && t[0] == 0);
    CHECK(ws_wifi_qr_text(t, sizeof t, NULL, "x") == 0);
}

/* ---- DNS ---- */

/* a query for `name` (dotted) of `type`, id 0x1234, RD set */
static size_t query(uint8_t *q, const char *name, uint16_t type)
{
    size_t n = 0;
    const uint8_t head[12] = {0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0};
    memcpy(q, head, 12);
    n = 12;
    while (*name) {
        const char *dot = strchr(name, '.');
        size_t k = dot ? (size_t)(dot - name) : strlen(name);
        q[n++] = (uint8_t)k;
        memcpy(q + n, name, k);
        n += k;
        name += k + (dot ? 1 : 0);
    }
    q[n++] = 0;
    q[n++] = (uint8_t)(type >> 8);
    q[n++] = (uint8_t)type;
    q[n++] = 0;
    q[n++] = 1;
    return n;
}

static void test_dns(void)
{
    const uint8_t ip[4] = {192, 168, 4, 1};
    uint8_t q[600], a[600];
    size_t qn = query(q, "connectivitycheck.gstatic.com", 1);
    size_t an = ws_dns_answer(q, qn, a, sizeof a, ip);
    CHECK(an == qn + 16);
    CHECK(a[0] == 0x12 && a[1] == 0x34);                  /* the id */
    CHECK(a[2] == 0x85 && a[3] == 0x00);                  /* answer, authoritative, RD, NOERROR */
    CHECK(a[5] == 1 && a[7] == 1 && a[9] == 0 && a[11] == 0); /* one question, one answer */
    CHECK(memcmp(a + 12, q + 12, qn - 12) == 0);          /* the question copied */
    CHECK(a[qn] == 0xC0 && a[qn + 1] == 0x0C);            /* the name by pointer */
    CHECK(a[qn + 3] == 1 && a[qn + 5] == 1 && a[qn + 9] == 60 && a[qn + 11] == 4);
    CHECK(memcmp(a + qn + 12, ip, 4) == 0);

    /* answered in place, in the query's own buffer (the board keeps one of WS_DNS_MAX): the same bytes */
    {
        uint8_t one[WS_DNS_MAX];
        memcpy(one, q, qn);
        CHECK(ws_dns_answer(one, qn, one, sizeof one, ip) == an && memcmp(one, a, an) == 0);
    }

    /* AAAA: no answer, NOERROR */
    qn = query(q, "captive.apple.com", 28);
    an = ws_dns_answer(q, qn, a, sizeof a, ip);
    CHECK(an == qn && a[7] == 0 && (a[3] & 15) == 0);

    /* ANY in IN: answered; A in another class: not */
    qn = query(q, "x.y", 255);
    CHECK(ws_dns_answer(q, qn, a, sizeof a, ip) == qn + 16);
    qn = query(q, "x.y", 1);
    q[qn - 1] = 3; /* CH */
    CHECK(ws_dns_answer(q, qn, a, sizeof a, ip) == qn);

    /* dropped: an answer, an opcode, two questions, a compressed name, a label past the end, no type, too small */
    qn = query(q, "x.y", 1);
    q[2] |= 0x80;
    CHECK(ws_dns_answer(q, qn, a, sizeof a, ip) == 0);
    qn = query(q, "x.y", 1);
    q[2] |= 0x28; /* opcode 5 */
    CHECK(ws_dns_answer(q, qn, a, sizeof a, ip) == 0);
    qn = query(q, "x.y", 1);
    q[5] = 2;
    CHECK(ws_dns_answer(q, qn, a, sizeof a, ip) == 0);
    qn = query(q, "x.y", 1);
    q[12] = 0xC0;
    CHECK(ws_dns_answer(q, qn, a, sizeof a, ip) == 0);
    /* the same pointer in a packet long enough for it to pass as a label of 192 bytes: still dropped */
    memset(q + qn, 0, 300 - qn);
    CHECK(ws_dns_answer(q, 300, a, sizeof a, ip) == 0);
    qn = query(q, "x.y", 1);
    q[12] = 60; /* a label longer than the packet */
    CHECK(ws_dns_answer(q, qn, a, sizeof a, ip) == 0);
    qn = query(q, "x.y", 1);
    CHECK(ws_dns_answer(q, qn - 3, a, sizeof a, ip) == 0); /* the class cut */
    CHECK(ws_dns_answer(q, 11, a, sizeof a, ip) == 0);
    CHECK(ws_dns_answer(q, qn, a, qn + 15, ip) == 0); /* the answer does not fit in out */
    CHECK(ws_dns_answer(q, qn, a, qn + 16, ip) == qn + 16);
    CHECK(ws_dns_answer(q, 0, a, sizeof a, ip) == 0);
    CHECK(ws_dns_answer(NULL, qn, a, sizeof a, ip) == 0);

    /* a name of more than 255 bytes: dropped */
    memset(q, 0, sizeof q);
    query(q, "a", 1);
    size_t n = 12;
    for (int i = 0; i < 5; i++) {
        q[n++] = 60;
        memset(q + n, 'a', 60);
        n += 60;
    }
    q[n++] = 0;
    q[n++] = 0;
    q[n++] = 1;
    q[n++] = 0;
    q[n++] = 1;
    CHECK(ws_dns_answer(q, n, a, sizeof a, ip) == 0);
    /* and one of 4 labels of 60 (245 bytes with the lengths): answered */
    n = 12;
    for (int i = 0; i < 4; i++) {
        q[n++] = 60;
        memset(q + n, 'a', 60);
        n += 60;
    }
    q[n++] = 0;
    q[n++] = 0;
    q[n++] = 1;
    q[n++] = 0;
    q[n++] = 1;
    CHECK(ws_dns_answer(q, n, a, sizeof a, ip) == n + 16);
}

/* ---- HTTP ---- */

static void test_route(void)
{
    const char *me = "192.168.4.1";
    CHECK(ws_route("GET", "/", "192.168.4.1", me) == WS_ROUTE_PAGE);
    CHECK(ws_route("GET", "/?x=1", "192.168.4.1:80", me) == WS_ROUTE_PAGE);
    CHECK(ws_route("GET", "/", NULL, me) == WS_ROUTE_PAGE);
    CHECK(ws_route("GET", "/api/redes", me, me) == WS_ROUTE_NETWORKS);
    CHECK(ws_route("GET", "/api/estado", me, me) == WS_ROUTE_STATE);
    CHECK(ws_route("POST", "/api/atualizar", me, me) == WS_ROUTE_SCAN);
    CHECK(ws_route("POST", "/api/conectar", me, me) == WS_ROUTE_JOIN);
    /* the phones' checks and every other host: to the page */
    CHECK(ws_route("GET", "/generate_204", "connectivitycheck.gstatic.com", me) == WS_ROUTE_REDIRECT);
    CHECK(ws_route("GET", "/hotspot-detect.html", "captive.apple.com", me) == WS_ROUTE_REDIRECT);
    CHECK(ws_route("GET", "/connecttest.txt", "www.msftconnecttest.com", me) == WS_ROUTE_REDIRECT);
    CHECK(ws_route("GET", "/api/redes", "192.168.4.10", me) == WS_ROUTE_REDIRECT); /* a prefix is not the host */
    CHECK(ws_route("GET", "/api/redes", "192.168.4.1.evil", me) == WS_ROUTE_REDIRECT);
    /* the wrong method or path */
    CHECK(ws_route("POST", "/", me, me) == WS_ROUTE_REDIRECT);
    CHECK(ws_route("GET", "/api/conectar", me, me) == WS_ROUTE_REDIRECT);
    CHECK(ws_route("GET", "/api/redesx", me, me) == WS_ROUTE_REDIRECT);
    CHECK(ws_route("GET", "/index.html", me, me) == WS_ROUTE_REDIRECT);
}

/* ---- JSON ---- */

static ws_net_t net(const char *ssid, int rssi, bool secured, bool enterprise)
{
    ws_net_t n;
    memset(&n, 0, sizeof n);
    memcpy(n.ssid, ssid, strlen(ssid));
    n.rssi = (int8_t)rssi;
    n.secured = secured;
    n.enterprise = enterprise;
    return n;
}

static void test_networks(void)
{
    char out[1024];
    CHECK(ws_signal(-40) == 4 && ws_signal(-55) == 4 && ws_signal(-56) == 3 && ws_signal(-67) == 3);
    CHECK(ws_signal(-68) == 2 && ws_signal(-75) == 2 && ws_signal(-76) == 1 && ws_signal(-100) == 1);

    ws_net_t nets[7];
    nets[0] = net("Apto 302", -80, true, false);
    nets[1] = net("Casa-Souza", -50, true, false);
    nets[2] = net("", -40, true, false); /* hidden */
    nets[3] = net("Casa-Souza", -70, true, false); /* the same name, weaker */
    nets[4] = net("Caf\xc3\xa9 \"visitante\"", -60, false, false);
    nets[5] = net("Empresa", -65, true, true);
    nets[6] = net("\xff\x01", -90, true, false); /* not UTF-8 */
    size_t n = ws_networks_json(out, sizeof out, nets, 7, 10);
    CHECK(n == strlen(out));
    CHECK_STREQ(out, "{\"redes\":["
                     "{\"s\":\"Casa-Souza\",\"n\":4,\"p\":1,\"e\":0},"
                     "{\"s\":\"Caf\xc3\xa9 \\\"visitante\\\"\",\"n\":3,\"p\":0,\"e\":0},"
                     "{\"s\":\"Empresa\",\"n\":3,\"p\":1,\"e\":1},"
                     "{\"s\":\"Apto 302\",\"n\":1,\"p\":1,\"e\":0},"
                     "{\"x\":\"ff01\",\"n\":1,\"p\":1,\"e\":0}]}");
    /* max: the strongest ones */
    nets[0] = net("A", -80, true, false);
    nets[1] = net("B", -50, true, false);
    nets[2] = net("C", -60, true, false);
    ws_networks_json(out, sizeof out, nets, 3, 2);
    CHECK_STREQ(out, "{\"redes\":[{\"s\":\"B\",\"n\":4,\"p\":1,\"e\":0},{\"s\":\"C\",\"n\":3,\"p\":1,\"e\":0}]}");
    /* a control character in a name, and an empty scan */
    nets[0] = net("a\nb", -50, true, false);
    ws_networks_json(out, sizeof out, nets, 1, 5);
    CHECK_STREQ(out, "{\"redes\":[{\"s\":\"a\\u000ab\",\"n\":4,\"p\":1,\"e\":0}]}");
    CHECK(ws_networks_json(out, sizeof out, NULL, 0, 5) == strlen("{\"redes\":[]}"));
    CHECK_STREQ(out, "{\"redes\":[]}");
    /* overlong UTF-8 and a surrogate go as hex */
    nets[0] = net("\xc0\xaf", -50, true, false);
    nets[1] = net("\xed\xa0\x80", -60, true, false);
    nets[2] = net("\xe2\x82", -70, true, false); /* cut */
    ws_networks_json(out, sizeof out, nets, 3, 5);
    CHECK(strstr(out, "\"x\":\"c0af\"") && strstr(out, "\"x\":\"eda080\"") && strstr(out, "\"x\":\"e282\""));
    /* does not fit: the list stops at what fits, never empties; only a buffer without room for [] gives 0 */
    nets[0] = net("Casa-Souza", -50, true, false);
    CHECK(ws_networks_json(out, 20, nets, 1, 5) == strlen("{\"redes\":[]}"));
    CHECK_STREQ(out, "{\"redes\":[]}");
    CHECK(ws_networks_json(out, 2, nets, 1, 5) == 0 && out[0] == 0);
    /* hostile neighbours: names of 32 control characters, the strongest, beaconed to fill the buffer; the real network,
     * weaker, still shows in a buffer of the board's size when it fits after them, and the list is never empty */
    ws_net_t many[10];
    for (int k = 0; k < 9; k++) {
        memset(&many[k], 0, sizeof many[k]);
        memset(many[k].ssid, 1 + k, 32);
        many[k].rssi = (int8_t)(-30 - k);
        many[k].secured = true;
    }
    many[9] = net("Casa-Souza", -60, true, false);
    char board[1600];
    size_t bn = ws_networks_json(board, sizeof board, many, 10, 20);
    CHECK(bn > 0 && bn == strlen(board) && board[bn - 1] == '}' && board[bn - 2] == ']');
    CHECK(strstr(board, "\"s\":\"\\u0001") != NULL); /* the first hostile one is there */
    CHECK(strstr(board, "Casa-Souza") == NULL);           /* the weakest did not fit: cut, not emptied */
    /* a full 32-byte name (no NUL in the array) */
    nets[0] = net("0123456789abcdef0123456789abcdef", -50, true, false);
    ws_networks_json(out, sizeof out, nets, 1, 5);
    CHECK(strstr(out, "\"s\":\"0123456789abcdef0123456789abcdef\"") != NULL);
}

static void test_state(void)
{
    char out[256];
    const uint8_t name[] = "Casa-Souza";
    CHECK(ws_state_json(out, sizeof out, NULL, NULL, WS_STATE_TRYING, name, 10, 2, NULL) > 0);
    CHECK_STREQ(out, "{\"v\":1,\"estado\":\"tentando\",\"rede\":\"Casa-Souza\",\"passo\":2}");
    ws_state_json(out, sizeof out, NULL, NULL, WS_STATE_DONE, name, 10, 3, "https://app.thingface.com/parear?c=K7QM2XPA");
    CHECK_STREQ(out, "{\"v\":1,\"estado\":\"pronto\",\"rede\":\"Casa-Souza\",\"passo\":3,"
                     "\"par\":\"https://app.thingface.com/parear?c=K7QM2XPA\"}");
    ws_state_json(out, sizeof out, NULL, NULL, WS_STATE_IDLE, NULL, 0, 0, NULL);
    CHECK_STREQ(out, "{\"v\":1,\"estado\":\"ocioso\",\"passo\":0}");
    const uint8_t odd[] = {0xff, 0x00};
    ws_state_json(out, sizeof out, NULL, NULL, WS_STATE_WRONG_PASSWORD, odd, 1, 2, "");
    CHECK_STREQ(out, "{\"v\":1,\"estado\":\"senha\",\"rx\":\"ff\",\"passo\":2}");
    ws_state_json(out, sizeof out, NULL, NULL, WS_STATE_NO_ANSWER, name, 10, 2, NULL);
    CHECK(strstr(out, "\"sem_resposta\"") != NULL);
    ws_state_json(out, sizeof out, NULL, NULL, WS_STATE_NO_INTERNET, name, 10, 3, NULL);
    CHECK(strstr(out, "\"sem_internet\"") != NULL);
    CHECK(ws_state_json(out, 10, NULL, NULL, WS_STATE_TRYING, name, 10, 2, NULL) == 0 && out[0] == 0);
    /* the product and the board's network, for the page's header and footer */
    ws_state_json(out, sizeof out, "Contador \"de\" horas", "Horas-3F2A", WS_STATE_IDLE, NULL, 0, 0, NULL);
    CHECK_STREQ(out, "{\"v\":1,\"produto\":\"Contador \\\"de\\\" horas\",\"ap\":\"Horas-3F2A\",\"estado\":\"ocioso\",\"passo\":0}");
    CHECK(ws_state_json(out, sizeof out, NULL, NULL, (ws_state_t)99, name, 10, 2, NULL) == 0);
    /* the board on the network, its own closing before the cloud (no memory for both): "na_rede", the network named */
    ws_state_json(out, sizeof out, NULL, NULL, WS_STATE_HANDOFF, name, 10, 3, NULL);
    CHECK_STREQ(out, "{\"v\":1,\"estado\":\"na_rede\",\"rede\":\"Casa-Souza\",\"passo\":3}");
    CHECK(ws_state_json(out, sizeof out, NULL, NULL, (ws_state_t)(WS_STATE_HANDOFF + 1), name, 10, 3, NULL) == 0);
    /* the local API is a contract since the app talks to it (the hub's docs/protocol/wifi-local-1.md): the state says its
     * version first, and a client reads a state without it as version 0, the same fields */
    CHECK(WS_API_VERSION == 1);
    CHECK(strncmp(out, "{\"v\":1,", 7) == 0);

}

/* ---- the form ---- */

static int join(const char *body, uint8_t ssid[33], size_t *sl, char pass[65])
{
    return ws_parse_join(body, strlen(body), ssid, sl, pass);
}

static void test_join(void)
{
    uint8_t s[33];
    size_t sl = 99;
    char p[65];
    CHECK(join("s=Casa-Souza&p=segredo123", s, &sl, p));
    CHECK(sl == 10 && memcmp(s, "Casa-Souza", 10) == 0 && s[10] == 0);
    CHECK_STREQ(p, "segredo123");
    /* percent and plus */
    CHECK(join("p=a%20b+c%25dddd&s=Caf%C3%A9+visitante", s, &sl, p));
    CHECK(sl == 15 && memcmp(s, "Caf\xc3\xa9 visitante", 15) == 0);
    CHECK_STREQ(p, "a b c%dddd");
    /* an open network: an empty password, or none */
    CHECK(join("s=Aberta&p=", s, &sl, p) && p[0] == 0);
    CHECK(join("s=Aberta", s, &sl, p) && p[0] == 0);
    /* the name in hex */
    CHECK(join("x=ff01&p=12345678", s, &sl, p) && sl == 2 && s[0] == 0xff && s[1] == 0x01);
    /* the password's sizes: 7 no, 8 and 63 yes, 64 only in hex, 65 no */
    CHECK(!join("s=a&p=1234567", s, &sl, p));
    CHECK(join("s=a&p=12345678", s, &sl, p));
    char body[200];
    char long_pass[66];
    memset(long_pass, 'k', 63);
    long_pass[63] = 0;
    snprintf(body, sizeof body, "s=a&p=%s", long_pass);
    CHECK(join(body, s, &sl, p) && strlen(p) == 63);
    memset(long_pass, 'f', 64);
    long_pass[64] = 0;
    snprintf(body, sizeof body, "s=a&p=%s", long_pass);
    CHECK(join(body, s, &sl, p) && strlen(p) == 64);
    long_pass[0] = 'k';
    snprintf(body, sizeof body, "s=a&p=%s", long_pass);
    CHECK(!join(body, s, &sl, p));
    memset(long_pass, 'f', 65);
    long_pass[65] = 0;
    snprintf(body, sizeof body, "s=a&p=%s", long_pass);
    CHECK(!join(body, s, &sl, p));
    /* the name's sizes: empty no, 32 yes, 33 no */
    CHECK(!join("s=&p=12345678", s, &sl, p));
    CHECK(join("s=0123456789abcdef0123456789abcdef&p=12345678", s, &sl, p) && sl == 32);
    CHECK(!join("s=0123456789abcdef0123456789abcdefX&p=12345678", s, &sl, p));
    /* refused: no name, two names, a bad escape, a cut escape, a NUL in the name, an odd hex, a control in the pass */
    CHECK(!join("p=12345678", s, &sl, p));
    CHECK(!join("s=a&x=61&p=12345678", s, &sl, p));
    CHECK(!join("s=a%zz&p=12345678", s, &sl, p));
    CHECK(!join("s=a&p=1234567%4", s, &sl, p));
    CHECK(!join("s=a%00b&p=12345678", s, &sl, p));
    CHECK(!join("x=610&p=12345678", s, &sl, p));
    CHECK(!join("s=a&p=1234%0a5678", s, &sl, p));
    CHECK(!join("s=a&p=12345678&p=12345678", s, &sl, p));
    CHECK(!join("garbage", s, &sl, p));
    /* a refused form leaves no password behind */
    CHECK(!join("p=segredo123", s, &sl, p) && p[0] == 0);
    /* unknown fields are ignored */
    CHECK(join("s=a&p=12345678&lang=pt", s, &sl, p));
    /* the body is not NUL-terminated: only len bytes are read */
    const char cut[] = "s=abc&p=12345678XYZ";
    CHECK(ws_parse_join(cut, strlen(cut) - 3, s, &sl, p) && strcmp(p, "12345678") == 0);
}

/* the network given by other means (devui_wifi_setup_join): the page's rules */
static void test_join_ok(void)
{
    const char h64[] = "0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789abcdef";
    CHECK(ws_join_ok((const uint8_t *)"rede", 4, "12345678"));
    CHECK(ws_join_ok((const uint8_t *)"rede", 4, ""));                     /* an open network */
    CHECK(ws_join_ok((const uint8_t *)"rede", 4, h64));                    /* a 64-hex PSK */
    CHECK(!ws_join_ok((const uint8_t *)"rede", 4, "senha com espa\xc3\xa7o"));     /* WPA: printable ASCII only */
    CHECK(ws_join_ok((const uint8_t *)"0123456789abcdef0123456789abcdef", 32, "senha com espaco"));
    CHECK(!ws_join_ok((const uint8_t *)"rede", 4, "1234567"));            /* too short */
    CHECK(!ws_join_ok((const uint8_t *)"rede", 4, "12345678\n"));         /* a control character */
    char g64[65];
    memcpy(g64, h64, 65);
    g64[10] = 'g';
    CHECK(!ws_join_ok((const uint8_t *)"rede", 4, g64));                  /* 64 characters must be hex */
    char long65[66];
    memset(long65, 'a', 65);
    long65[65] = 0;
    CHECK(!ws_join_ok((const uint8_t *)"rede", 4, long65));
    CHECK(!ws_join_ok((const uint8_t *)"", 0, "12345678"));               /* no name */
    CHECK(!ws_join_ok((const uint8_t *)"0123456789abcdef0123456789abcdefX", 33, "12345678"));
    CHECK(!ws_join_ok((const uint8_t *)"a\0b", 3, "12345678"));            /* a NUL inside the name */
    CHECK(!ws_join_ok(NULL, 4, "12345678"));
    CHECK(!ws_join_ok((const uint8_t *)"rede", 4, NULL));
}

/* ---- the memory for the cloud ---- */

static void test_cloud_fits(void)
{
    /* the measures of a CYD with LVGL (18/12/2026): 52 KB free at the IP went down to 1.8 KB in the handshake */
    CHECK(!ws_cloud_fits(52404, 51188, WS_CLOUD_ROOM_STATIC, WS_CLOUD_BLOCK_STATIC));
    CHECK(ws_cloud_fits(WS_CLOUD_ROOM_STATIC, WS_CLOUD_BLOCK_STATIC, WS_CLOUD_ROOM_STATIC, WS_CLOUD_BLOCK_STATIC));
    CHECK(!ws_cloud_fits(90000, WS_CLOUD_BLOCK_STATIC - 1, WS_CLOUD_ROOM_STATIC, WS_CLOUD_BLOCK_STATIC)); /* split */
    CHECK(ws_cloud_fits(52404, 51188, WS_CLOUD_ROOM_DYNAMIC, WS_CLOUD_BLOCK_DYNAMIC)); /* dynamic TLS buffers */
}

/* ---- the reasons and the times ---- */

static void test_reasons_and_times(void)
{
    CHECK(ws_join_failure(WS_REASON_AUTH_FAIL) == WS_STATE_WRONG_PASSWORD);
    CHECK(ws_join_failure(WS_REASON_4WAY_HANDSHAKE_TIMEOUT) == WS_STATE_WRONG_PASSWORD);
    CHECK(ws_join_failure(WS_REASON_HANDSHAKE_TIMEOUT) == WS_STATE_WRONG_PASSWORD);
    CHECK(ws_join_failure(WS_REASON_MIC_FAILURE) == WS_STATE_WRONG_PASSWORD);
    CHECK(ws_join_failure(WS_REASON_NO_AP_FOUND) == WS_STATE_NO_ANSWER);
    CHECK(ws_join_failure(WS_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD) == WS_STATE_NO_ANSWER);
    CHECK(ws_join_failure(WS_REASON_BEACON_TIMEOUT) == WS_STATE_TRYING);
    CHECK(ws_join_failure(WS_REASON_ASSOC_FAIL) == WS_STATE_TRYING);

    /* "senha errada" only when the key is refused again: one handshake timeout is also the board's own network */
    {
        int k = 0;
        CHECK(ws_join_verdict(WS_REASON_4WAY_HANDSHAKE_TIMEOUT, &k) == WS_STATE_TRYING && k == 1);
        CHECK(ws_join_verdict(WS_REASON_BEACON_TIMEOUT, &k) == WS_STATE_TRYING && k == 1); /* not the key: kept */
        CHECK(ws_join_verdict(WS_REASON_HANDSHAKE_TIMEOUT, &k) == WS_STATE_WRONG_PASSWORD && k == 2);
        k = 0;
        CHECK(ws_join_verdict(WS_REASON_NO_AP_FOUND, &k) == WS_STATE_NO_ANSWER && k == 0);
        k = 0;
        CHECK(ws_join_verdict(WS_REASON_AUTH_FAIL, &k) == WS_STATE_TRYING);
        CHECK(ws_join_verdict(WS_REASON_MIC_FAILURE, &k) == WS_STATE_WRONG_PASSWORD);
    }

    CHECK(ws_should_open(false, false, 0, 0, 0));
    CHECK(ws_should_open(false, true, 0, 0, 0)); /* never stored: open, even with an IP from elsewhere */
    CHECK(!ws_should_open(true, true, 0, 500000, 0));
    CHECK(!ws_should_open(true, false, 1000, 1000 + WS_OPEN_AFTER_MS - 1, 0));
    CHECK(ws_should_open(true, false, 1000, 1000 + WS_OPEN_AFTER_MS, 0));
    CHECK(ws_should_open(true, false, 0xFFFFF000u, 0xFFFFF000u + WS_OPEN_AFTER_MS, 0)); /* across the wrap */
    /* the app's own time */
    CHECK(!ws_should_open(true, false, 1000, 1000 + 29999, 30000));
    CHECK(ws_should_open(true, false, 1000, 1000 + 30000, 30000));

    CHECK(!ws_retry_due(0, WS_RETRY_EVERY_MS - 1, 0, false));
    CHECK(ws_retry_due(0, WS_RETRY_EVERY_MS, 0, false));
    CHECK(!ws_retry_due(0, WS_RETRY_EVERY_MS * 5, 1, false)); /* a phone on the board's network */
    CHECK(!ws_retry_due(0, WS_RETRY_EVERY_MS * 5, 0, true));  /* a join of the page runs */
    CHECK(ws_retry_due(0xFFFFFFF0u, 0xFFFFFFF0u + WS_RETRY_EVERY_MS, 0, false));
}

int main(void)
{
    test_password();
    test_ssid();
    test_qr_text();
    test_dns();
    test_route();
    test_networks();
    test_state();
    test_join();
    test_join_ok();
    test_cloud_fits();
    test_reasons_and_times();
    return TEST_RESULT();
}

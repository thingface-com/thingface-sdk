/* The pure part of devui_wifi (wifi_setup_core.h): no ESP-IDF header and no static buffer. */
#include "wifi_setup_core.h"

#include <stdio.h>
#include <string.h>

/* Zeros through a volatile pointer: a memset of what is not read again is dropped by the compiler (seen on the ESP32-C3). */
static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n-- > 0u) {
        *v++ = 0;
    }
}

/* ---- the board's network ---- */

/* `len` characters of a 31-symbol alphabet into out, NUL-terminated; only the bytes below 248 = 8 * 31 */
static void draw(char *out, size_t len, const char *alphabet, void (*fill)(uint8_t *buf, size_t n, void *ctx),
                 void *ctx)
{
    size_t got = 0;
    uint8_t r[16];
    if (len > WS_PASS_MAX) {
        len = WS_PASS_MAX;
    }
    while (got < len) {
        fill(r, sizeof r, ctx);
        for (size_t i = 0; i < sizeof r && got < len; i++) {
            if (r[i] < 248) {
                out[got++] = alphabet[r[i] % 31];
            }
        }
    }
    out[len] = 0;
    wipe(r, sizeof r);
}

void ws_password(char *out, size_t len, void (*fill)(uint8_t *buf, size_t n, void *ctx), void *ctx)
{
    draw(out, len, WS_PASS_ALPHABET, fill, ctx);
}

bool ws_password_valid(const char *p, size_t len)
{
    if (p == NULL || len == 0 || len > WS_PASS_MAX || strlen(p) != len) {
        return false;
    }
    bool now = true, before = true; /* one alphabet or the other, never a mix */
    for (size_t i = 0; i < len; i++) {
        now = now && strchr(WS_PASS_ALPHABET, p[i]) != NULL;
        before = before && strchr(WS_PASS_ALPHABET_OLD, p[i]) != NULL;
    }
    return now || before;
}

static void ssid_with(char *out, const char *prefix, const char tail[4])
{
    const char *p = prefix != NULL && prefix[0] != 0 ? prefix : "ThingFace";
    size_t room = WS_SSID_MAX - 5; /* "-XXXX" */
    size_t n = strlen(p);
    if (n > room) {
        n = room;
        while (n > 0 && ((unsigned char)p[n] & 0xC0) == 0x80) { /* never half a UTF-8 character */
            n--;
        }
    }
    memcpy(out, p, n);
    out[n++] = '-';
    memcpy(out + n, tail, 4);
    out[n + 4] = 0;
}

void ws_ssid(char *out, const char *prefix, const uint8_t mac[6])
{
    static const char hex[] = "0123456789ABCDEF";
    const char tail[4] = {hex[mac[4] >> 4], hex[mac[4] & 15], hex[mac[5] >> 4], hex[mac[5] & 15]};
    ssid_with(out, prefix, tail);
}

void ws_ssid_drawn(char *out, const char *prefix, void (*fill)(uint8_t *buf, size_t n, void *ctx), void *ctx)
{
    char tail[5];
    draw(tail, 4, WS_NAME_ALPHABET, fill, ctx);
    ssid_with(out, prefix, tail);
}

/* appends `s` to out[*at], escaping the Wi-Fi QR's specials; false when it does not fit (with the NUL) */
static bool qr_escaped(char *out, size_t n, size_t *at, const char *s)
{
    for (; *s; s++) {
        bool special = *s == '\\' || *s == ';' || *s == ',' || *s == ':' || *s == '"';
        if (*at + (special ? 2 : 1) >= n) {
            return false;
        }
        if (special) {
            out[(*at)++] = '\\';
        }
        out[(*at)++] = *s;
    }
    return true;
}

static bool append(char *out, size_t n, size_t *at, const char *s)
{
    size_t k = strlen(s);
    if (*at + k >= n) {
        return false;
    }
    memcpy(out + *at, s, k);
    *at += k;
    out[*at] = 0;
    return true;
}

size_t ws_wifi_qr_text(char *out, size_t n, const char *ssid, const char *pass)
{
    size_t at = 0;
    if (out == NULL || n == 0 || ssid == NULL || pass == NULL) {
        return 0;
    }
    out[0] = 0;
    if (!append(out, n, &at, "WIFI:T:WPA;S:") || !qr_escaped(out, n, &at, ssid) || !append(out, n, &at, ";P:") ||
        !qr_escaped(out, n, &at, pass) || !append(out, n, &at, ";;")) {
        out[0] = 0;
        return 0;
    }
    return at;
}

/* ---- DNS ---- */

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

size_t ws_dns_answer(const uint8_t *q, size_t qn, uint8_t *out, size_t cap, const uint8_t ip[4])
{
    if (q == NULL || out == NULL || ip == NULL || qn < 12 || qn > WS_DNS_MAX) {
        return 0;
    }
    uint16_t flags = be16(q + 2);
    if ((flags & 0x8000) != 0 || ((flags >> 11) & 15) != 0) { /* an answer, or not a standard query */
        return 0;
    }
    if (be16(q + 4) != 1 || be16(q + 6) != 0 || be16(q + 8) != 0) { /* one question, no answer nor authority */
        return 0;
    }
    /* the name: labels of 1 to 63 bytes, no compression, 255 bytes at most */
    size_t at = 12;
    for (;;) {
        if (at >= qn) {
            return 0;
        }
        uint8_t label = q[at];
        if (label == 0) {
            at++;
            break;
        }
        if ((label & 0xC0) != 0 || at + 1 + label > qn || at + 1 + label - 12 > 255) {
            return 0;
        }
        at += 1u + label;
    }
    if (at + 4 > qn) {
        return 0;
    }
    uint16_t qtype = be16(q + at);
    uint16_t qclass = be16(q + at + 2);
    size_t question = at + 4 - 12; /* the name, its type and class */
    bool answer = qclass == 1 && (qtype == 1 || qtype == 255); /* A, or ANY, in IN */
    size_t len = 12 + question + (answer ? 16u : 0u);
    if (len > cap) {
        return 0;
    }
    memcpy(out, q, 2);                                     /* the id */
    put16(out + 2, (uint16_t)(0x8400 | (flags & 0x0100))); /* an answer, authoritative, RD copied, NOERROR */
    put16(out + 4, 1);
    put16(out + 6, answer ? 1 : 0);
    put16(out + 8, 0);
    put16(out + 10, 0);
    memmove(out + 12, q + 12, question);
    if (answer) {
        uint8_t *a = out + 12 + question;
        put16(a, 0xC00C); /* the name: a pointer to the question's */
        put16(a + 2, 1);  /* A */
        put16(a + 4, 1);  /* IN */
        put16(a + 6, 0);  /* TTL 60 s */
        put16(a + 8, 60);
        put16(a + 10, 4);
        memcpy(a + 12, ip, 4);
    }
    return len;
}

/* ---- HTTP ---- */

/* `path` up to its query is `want` */
static bool path_is(const char *path, const char *want)
{
    size_t k = strlen(want);
    return strncmp(path, want, k) == 0 && (path[k] == 0 || path[k] == '?');
}

/* `host` (with or without a port) is `self` */
static bool host_is_self(const char *host, const char *self)
{
    if (host == NULL || host[0] == 0) {
        return true; /* an HTTP/1.0 request names no host: it reached the board's address */
    }
    size_t k = strlen(self);
    return strncmp(host, self, k) == 0 && (host[k] == 0 || host[k] == ':');
}

ws_route_t ws_route(const char *method, const char *path, const char *host, const char *self)
{
    if (method == NULL || path == NULL || self == NULL || !host_is_self(host, self)) {
        return WS_ROUTE_REDIRECT;
    }
    bool get = strcmp(method, "GET") == 0;
    bool post = strcmp(method, "POST") == 0;
    if (get && path_is(path, "/")) {
        return WS_ROUTE_PAGE;
    }
    if (get && path_is(path, "/api/redes")) {
        return WS_ROUTE_NETWORKS;
    }
    if (get && path_is(path, "/api/estado")) {
        return WS_ROUTE_STATE;
    }
    if (post && path_is(path, "/api/atualizar")) {
        return WS_ROUTE_SCAN;
    }
    if (post && path_is(path, "/api/conectar")) {
        return WS_ROUTE_JOIN;
    }
    return WS_ROUTE_REDIRECT;
}

/* ---- JSON ---- */

/* the bytes of a scanned name (up to 32, NUL-terminated or full) */
static size_t name_len(const uint8_t *s)
{
    size_t k = 0;
    while (k < 32 && s[k] != 0) {
        k++;
    }
    return k;
}

int ws_signal(int rssi)
{
    return rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -75 ? 2 : 1;
}

/* whether s[0..n) is well-formed UTF-8 (no overlong form, no surrogate, nothing past U+10FFFF) */
static bool utf8_ok(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        size_t k;
        uint32_t cp;
        if (c < 0x80) {
            i++;
            continue;
        } else if (c >= 0xC2 && c <= 0xDF) {
            k = 1;
            cp = c & 0x1Fu;
        } else if (c >= 0xE0 && c <= 0xEF) {
            k = 2;
            cp = c & 0x0Fu;
        } else if (c >= 0xF0 && c <= 0xF4) {
            k = 3;
            cp = c & 0x07u;
        } else {
            return false;
        }
        for (size_t j = 1; j <= k; j++) {
            if (i + j >= n || (s[i + j] & 0xC0) != 0x80) {
                return false;
            }
            cp = (cp << 6) | (s[i + j] & 0x3Fu);
        }
        if ((k == 2 && cp < 0x800) || (k == 3 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF)) {
            return false;
        }
        i += k + 1;
    }
    return true;
}

/* appends s[0..len) as a JSON string (with its quotes), or as hex digits when hex is true */
static bool json_bytes(char *out, size_t n, size_t *at, const uint8_t *s, size_t len, bool hex)
{
    static const char digits[] = "0123456789abcdef";
    if (*at + 1 >= n) {
        return false;
    }
    out[(*at)++] = '"';
    for (size_t i = 0; i < len; i++) {
        uint8_t c = s[i];
        char esc[7];
        size_t k;
        if (hex) {
            esc[0] = digits[c >> 4];
            esc[1] = digits[c & 15];
            k = 2;
        } else if (c == '"' || c == '\\') {
            esc[0] = '\\';
            esc[1] = (char)c;
            k = 2;
        } else if (c < 0x20 || c == 0x7F) {
            esc[0] = '\\';
            esc[1] = 'u';
            esc[2] = '0';
            esc[3] = '0';
            esc[4] = digits[c >> 4];
            esc[5] = digits[c & 15];
            k = 6;
        } else {
            esc[0] = (char)c;
            k = 1;
        }
        if (*at + k + 1 >= n) {
            return false;
        }
        memcpy(out + *at, esc, k);
        *at += k;
    }
    out[(*at)++] = '"';
    out[*at] = 0;
    return true;
}

/* appends the name as "<key>":"..." or, when it is not UTF-8, "<key_hex>":"<hex>" */
static bool json_name(char *out, size_t n, size_t *at, const char *key, const char *key_hex, const uint8_t *s,
                      size_t len)
{
    bool hex = !utf8_ok(s, len);
    return append(out, n, at, "\"") && append(out, n, at, hex ? key_hex : key) && append(out, n, at, "\":") &&
           json_bytes(out, n, at, s, len, hex);
}

size_t ws_networks_json(char *out, size_t n, ws_net_t *nets, size_t count, size_t max)
{
    size_t at = 0;
    if (out == NULL || n < 3 || (nets == NULL && count > 0)) {
        if (out != NULL && n > 0) {
            out[0] = 0;
        }
        return 0;
    }
    out[0] = 0;
    /* strongest first (insertion sort: a scan holds a few dozen) */
    for (size_t i = 1; i < count; i++) {
        ws_net_t t = nets[i];
        size_t j = i;
        while (j > 0 && nets[j - 1].rssi < t.rssi) {
            nets[j] = nets[j - 1];
            j--;
        }
        nets[j] = t;
    }
    if (!append(out, n, &at, "{\"redes\":[")) {
        return 0;
    }
    size_t shown = 0;
    for (size_t i = 0; i < count && shown < max; i++) {
        size_t len = name_len(nets[i].ssid);
        if (len == 0) {
            continue; /* hidden: "Outra rede..." */
        }
        bool repeat = false;
        for (size_t j = 0; j < i && !repeat; j++) {
            repeat = name_len(nets[j].ssid) == len && memcmp(nets[j].ssid, nets[i].ssid, len) == 0;
        }
        if (repeat) {
            continue;
        }
        char tail[32];
        snprintf(tail, sizeof tail, ",\"n\":%d,\"p\":%d,\"e\":%d}", ws_signal(nets[i].rssi),
                 nets[i].secured || nets[i].enterprise ? 1 : 0, nets[i].enterprise ? 1 : 0);
        size_t before = at;
        /* the item must leave room for the closing "]}": what does not fit ends the list there */
        if ((shown > 0 && !append(out, n - 2, &at, ",")) || !append(out, n - 2, &at, "{") ||
            !json_name(out, n - 2, &at, "s", "x", nets[i].ssid, len) || !append(out, n - 2, &at, tail)) {
            at = before;
            out[at] = 0;
            break;
        }
        shown++;
    }
    if (!append(out, n, &at, "]}")) {
        out[0] = 0;
        return 0;
    }
    return at;
}

/* ---- the form ---- */

static int hexval(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* percent-decodes v[0..vn) into out (at most cap bytes); -1 on a bad escape or too long */
static long form_decode(const char *v, size_t vn, uint8_t *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < vn; i++) {
        int c = (unsigned char)v[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            if (i + 2 >= vn) {
                return -1;
            }
            int hi = hexval(v[i + 1]);
            int lo = hexval(v[i + 2]);
            if (hi < 0 || lo < 0) {
                return -1;
            }
            c = hi * 16 + lo;
            i += 2;
        }
        if (o >= cap) {
            return -1;
        }
        out[o++] = (uint8_t)c;
    }
    return (long)o;
}

/* one field of the form (k=v, percent-decoded into buf); false refuses the whole form */
static bool join_field(char key, const uint8_t *buf, long got, uint8_t ssid[33], size_t *ssid_len, char pass[65],
                       bool *have_name, bool *have_pass)
{
    if (key == 's') {
        if (*have_name || got < 1 || got > 32) {
            return false;
        }
        memcpy(ssid, buf, (size_t)got);
        *ssid_len = (size_t)got;
        *have_name = true;
    } else if (key == 'x') {
        if (*have_name || got < 2 || got > 64 || got % 2 != 0) {
            return false;
        }
        for (long j = 0; j < got; j += 2) {
            int hi = hexval((char)buf[j]);
            int lo = hexval((char)buf[j + 1]);
            if (hi < 0 || lo < 0) {
                return false;
            }
            ssid[j / 2] = (uint8_t)(hi * 16 + lo);
        }
        *ssid_len = (size_t)got / 2;
        *have_name = true;
    } else if (key == 'p') {
        if (*have_pass || got > 64) {
            return false;
        }
        bool all_hex = got == 64;
        for (long j = 0; j < got; j++) {
            if (buf[j] < 0x20 || buf[j] > 0x7E) {
                return false; /* a WPA passphrase is printable ASCII */
            }
            all_hex = all_hex && hexval((char)buf[j]) >= 0;
        }
        if ((got != 0 && got < 8) || (got == 64 && !all_hex)) {
            return false;
        }
        memcpy(pass, buf, (size_t)got);
        *have_pass = true;
    }
    return true;
}

bool ws_parse_join(const char *body, size_t len, uint8_t ssid[33], size_t *ssid_len, char pass[65])
{
    bool have_name = false, have_pass = false, ok = true;
    uint8_t buf[129];
    if (body == NULL || ssid == NULL || ssid_len == NULL || pass == NULL) {
        return false;
    }
    memset(ssid, 0, 33);
    memset(pass, 0, 65);
    *ssid_len = 0;
    size_t i = 0;
    while (ok && i < len) {
        size_t end = i;
        while (end < len && body[end] != '&') {
            end++;
        }
        const char *eq = memchr(body + i, '=', end - i);
        if (eq == NULL) {
            ok = false;
            break;
        }
        size_t kn = (size_t)(eq - (body + i));
        const char *v = eq + 1;
        long got = form_decode(v, (size_t)(body + end - v), buf, sizeof buf - 1);
        ok = got >= 0 && (kn != 1 || join_field(body[i], buf, got, ssid, ssid_len, pass, &have_name, &have_pass));
        i = end + 1;
    }
    /* what was decoded (a password among it) never stays on the stack, on any path */
    wipe(buf, sizeof buf);
    if (!ok || !have_name || memchr(ssid, 0, *ssid_len) != NULL) {
        memset(pass, 0, 65);
        memset(ssid, 0, 33);
        *ssid_len = 0;
        return false;
    }
    return true;
}

bool ws_join_ok(const uint8_t *ssid, size_t ssid_len, const char *pass)
{
    if (ssid == NULL || pass == NULL || ssid_len < 1 || ssid_len > 32 || memchr(ssid, 0, ssid_len) != NULL) {
        return false;
    }
    size_t n = 0;
    while (n < 65 && pass[n] != 0) { /* strnlen is POSIX, not C99 */
        n++;
    }
    if (n > 64 || (n != 0 && n < 8)) {
        return false;
    }
    bool all_hex = n == 64;
    for (size_t i = 0; i < n; i++) {
        if ((unsigned char)pass[i] < 0x20 || (unsigned char)pass[i] > 0x7E) {
            return false;
        }
        all_hex = all_hex && hexval(pass[i]) >= 0;
    }
    return n != 64 || all_hex;
}

/* ---- the page's state ---- */

size_t ws_state_json(char *out, size_t n, const char *product, const char *ap, ws_state_t st, const uint8_t *ssid,
                     size_t ssid_len, int passo, const char *pair_url)
{
    static const char *const words[] = {"ocioso",       "tentando", "senha",  "sem_resposta",
                                        "sem_internet", "pronto",   "na_rede"};
    size_t at = 0;
    char num[16];
    if (out == NULL || n == 0 || (unsigned)st > WS_STATE_HANDOFF) {
        return 0;
    }
    out[0] = 0;
    snprintf(num, sizeof num, ",\"passo\":%d", passo);
    char ver[16];
    /* the API's version first: the app reads it before anything else of the state (WS_API_VERSION) */
    snprintf(ver, sizeof ver, "{\"v\":%d,", WS_API_VERSION);
    bool ok = append(out, n, &at, ver);
    if (ok && product != NULL) {
        ok = append(out, n, &at, "\"produto\":") &&
             json_bytes(out, n, &at, (const uint8_t *)product, strlen(product), false) && append(out, n, &at, ",");
    }
    if (ok && ap != NULL) {
        ok = append(out, n, &at, "\"ap\":") && json_bytes(out, n, &at, (const uint8_t *)ap, strlen(ap), false) &&
             append(out, n, &at, ",");
    }
    ok = ok && append(out, n, &at, "\"estado\":\"") && append(out, n, &at, words[st]) && append(out, n, &at, "\"");
    if (ok && ssid != NULL && ssid_len > 0) {
        ok = append(out, n, &at, ",") && json_name(out, n, &at, "rede", "rx", ssid, ssid_len);
    }
    ok = ok && append(out, n, &at, num);
    if (ok && pair_url != NULL && pair_url[0] != 0) {
        ok = append(out, n, &at, ",\"par\":") &&
             json_bytes(out, n, &at, (const uint8_t *)pair_url, strlen(pair_url), false);
    }
    ok = ok && append(out, n, &at, "}");
    if (!ok) {
        out[0] = 0;
        return 0;
    }
    return at;
}

/* ---- why a join failed ---- */

ws_state_t ws_join_failure(int reason)
{
    switch (reason) {
    case WS_REASON_MIC_FAILURE:
    case WS_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WS_REASON_802_1X_AUTH_FAILED:
    case WS_REASON_AUTH_FAIL:
    case WS_REASON_HANDSHAKE_TIMEOUT:
        return WS_STATE_WRONG_PASSWORD;
    case WS_REASON_NO_AP_FOUND:
    case WS_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WS_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WS_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return WS_STATE_NO_ANSWER;
    default:
        return WS_STATE_TRYING;
    }
}

ws_state_t ws_join_verdict(int reason, int *key_refusals)
{
    ws_state_t st = ws_join_failure(reason);
    if (st != WS_STATE_WRONG_PASSWORD) {
        return st;
    }
    *key_refusals += 1;
    return *key_refusals >= WS_JOIN_KEY_TRIES ? WS_STATE_WRONG_PASSWORD : WS_STATE_TRYING;
}

/* ---- the memory for the cloud ---- */

bool ws_cloud_fits(size_t free8, size_t largest8, size_t need, size_t block)
{
    return free8 >= need && largest8 >= block;
}

/* ---- the times ---- */

bool ws_should_open(bool has_stored, bool sta_up, uint32_t down_since, uint32_t now, uint32_t after)
{
    if (!has_stored) {
        return true;
    }
    return !sta_up && (uint32_t)(now - down_since) >= (after != 0 ? after : WS_OPEN_AFTER_MS);
}

bool ws_retry_due(uint32_t last_try, uint32_t now, int phones, bool joining)
{
    return phones <= 0 && !joining && (uint32_t)(now - last_try) >= WS_RETRY_EVERY_MS;
}

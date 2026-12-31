/* The local mode, the platform-free part (devui_local.h; F3 T9.1, T9.2; spec §13g, P77). */

#include "devui/devui_local.h"
#include "devui/devui_rx.h" /* the messages in pieces, and devui_port_realloc */

#include <stdlib.h>
#include <string.h>

#ifdef DEVUI_PORT_ALLOC
#define LOCAL_REALLOC devui_port_realloc
#define LOCAL_FREE devui_port_free
#else
#define LOCAL_REALLOC realloc
#define LOCAL_FREE free
#endif
#if !DEVUI_RX_SECRETS /* devui_rx.h: the profile of a chip that serves no page of its own */
#define devui_rx_free(flags, msg, len) LOCAL_FREE(msg)
#define devui_rx_grow(flags, msg, len, n) (uint8_t *)LOCAL_REALLOC(msg, (len) + (n))
#define devui_rx_took(flags, msg, len, p, n) ((void)0)
#endif

static const char B32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"; /* Crockford */
static const char HEX[] = "0123456789abcdef";
static const uint8_t LABEL[] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'l', 'o', 'c', 'a', 'l', 0};
static const uint8_t USER_LABEL[] = {'d', 'e', 'v', 'u', 'i', '.', '1', '/', 'l', 'o', 'c',
                                     'a', 'l', '-', 'u', 's', 'e', 'r', 0};

static uint64_t now_ms(const devui_local_t *l)
{
    return l->hal->clock.now_ms(l->hal->clock.ctx);
}

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n-- > 0) {
        *v++ = 0;
    }
}

static bool same(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t d = 0;
    size_t i;
    for (i = 0; i < n; i++) {
        d = (uint8_t)(d | (a[i] ^ b[i]));
    }
    return d == 0;
}

static void to_hex(const uint8_t *in, size_t n, char *out)
{
    size_t i;
    for (i = 0; i < n; i++) {
        out[2 * i] = HEX[in[i] >> 4];
        out[2 * i + 1] = HEX[in[i] & 0x0F];
    }
    out[2 * n] = '\0';
}

static int hex_val(char c)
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

/* exactly 2n hex characters into n bytes */
static bool from_hex(const char *s, size_t len, uint8_t *out, size_t n)
{
    size_t i;
    if (len != 2u * n) {
        return false;
    }
    for (i = 0; i < n; i++) {
        int hi = hex_val(s[2 * i]), lo = hex_val(s[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* --- the password and the login ------------------------------------------------------------------------------------ */

void devui_local_init(devui_local_t *l, const devui_hal_t *hal, const devui_local_events_t *ev,
                      const devui_local_config_t *cfg)
{
    memset(l, 0, sizeof *l);
    l->hal = hal;
    l->ev = *ev;
    l->cfg = *cfg;
    if (l->cfg.max_tabs == 0 || l->cfg.max_tabs > DEVUI_LOCAL_TABS_MAX) {
        l->cfg.max_tabs = DEVUI_LOCAL_TABS_MAX;
    }
    if (l->cfg.max_rx_frame < DEVUI_HDR_SIZE + 1u) {
        l->cfg.max_rx_frame = 1024u;
    }
    if (l->cfg.max_rx_msg == 0) {
        l->cfg.max_rx_msg = 4096u;
    }
    if (l->cfg.max_tx_msg == 0) {
        l->cfg.max_tx_msg = 4096u;
    }
    l->last_session = 0xFFFEu; /* the first one given is 0x8000 */
}

static int make_secret(devui_local_t *l)
{
    uint8_t r[10];
    uint8_t s[DEVUI_LOCAL_SECRET_CHARS];
    size_t i;
    uint32_t acc = 0;
    unsigned bits = 0, k = 0;
    int rc = l->hal->crypto.random(l->hal->crypto.ctx, r, sizeof r);
    if (rc != DEVUI_OK) {
        return rc == DEVUI_ERR_NO_ENTROPY ? DEVUI_ERR_NO_ENTROPY : DEVUI_ERR;
    }
    /* 80 bits, 5 at a time, the most significant first */
    for (i = 0; i < sizeof r; i++) {
        acc = (acc << 8) | r[i];
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            s[k++] = (uint8_t)B32[(acc >> bits) & 31u];
        }
    }
    wipe(r, sizeof r);
    if (l->hal->storage.store == NULL ||
        l->hal->storage.store(l->hal->storage.ctx, DEVUI_STORE_LOCAL_SECRET_KEY, s, sizeof s) != DEVUI_OK) {
        wipe(s, sizeof s);
        return DEVUI_ERR;
    }
    memcpy(l->secret, s, sizeof s);
    wipe(s, sizeof s);
    l->has_secret = true;
    return DEVUI_OK;
}

static bool secret_ok(const uint8_t *s, size_t n)
{
    size_t i;
    if (n != DEVUI_LOCAL_SECRET_CHARS) {
        return false;
    }
    for (i = 0; i < n; i++) {
        if (s[i] == 0 || strchr(B32, (char)s[i]) == NULL) {
            return false;
        }
    }
    return true;
}

void devui_local_on_want(devui_local_t *l, void (*cb)(void *ctx))
{
    l->want = cb;
}

int devui_local_secret_init(devui_local_t *l)
{
    uint8_t s[DEVUI_LOCAL_SECRET_CHARS + 1];
    size_t n = sizeof s;
    if (l->has_secret) {
        return DEVUI_OK;
    }
    if (l->hal->storage.load != NULL &&
        l->hal->storage.load(l->hal->storage.ctx, DEVUI_STORE_LOCAL_SECRET_KEY, s, &n) == DEVUI_OK && secret_ok(s, n)) {
        memcpy(l->secret, s, DEVUI_LOCAL_SECRET_CHARS);
        wipe(s, sizeof s);
        l->has_secret = true;
        return DEVUI_OK;
    }
    wipe(s, sizeof s);
    return make_secret(l); /* none yet, or not one of ours: a new one */
}

static void close_tab(devui_local_t *l, devui_local_tab_t *t, uint16_t code, bool tell);

int devui_local_secret_new(devui_local_t *l)
{
    size_t i;
    int rc = make_secret(l);
    if (rc != DEVUI_OK) {
        return rc;
    }
    memset(l->logins, 0, sizeof l->logins);
    memset(l->nonces, 0, sizeof l->nonces);
    for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
        if (l->tabs[i].used) {
            close_tab(l, &l->tabs[i], DEVUI_CODE_UNAUTHENTICATED, true);
        }
    }
    return DEVUI_OK;
}

int devui_local_secret_text(const devui_local_t *l, char *out, size_t size)
{
    size_t i, k = 0;
    if (!l->has_secret) {
        return DEVUI_LOCAL_ERR_NO_SECRET;
    }
    if (out == NULL || size < DEVUI_LOCAL_SECRET_TEXT) {
        return DEVUI_ERR;
    }
    for (i = 0; i < DEVUI_LOCAL_SECRET_CHARS; i++) {
        if (i > 0 && i % 4 == 0) {
            out[k++] = '-';
        }
        out[k++] = (char)l->secret[i];
    }
    out[k] = '\0';
    return DEVUI_OK;
}

/* HMAC-SHA256 (RFC 2104) over the HAL's one-shot SHA-256: the key is at most 64 B, the message at most 64 B. */
static int hmac(const devui_hal_t *hal, const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len,
                uint8_t out[32])
{
    uint8_t buf[64 + 64];
    uint8_t inner[32];
    size_t i;
    int rc;
    if (key_len > 64 || msg_len > 64) {
        return DEVUI_ERR;
    }
    memset(buf, 0, 64);
    memcpy(buf, key, key_len);
    for (i = 0; i < 64; i++) {
        buf[i] ^= 0x36u;
    }
    memcpy(buf + 64, msg, msg_len);
    rc = hal->crypto.sha256(hal->crypto.ctx, buf, 64 + msg_len, inner);
    if (rc == DEVUI_OK) {
        for (i = 0; i < 64; i++) {
            buf[i] ^= (uint8_t)(0x36u ^ 0x5Cu);
        }
        memcpy(buf + 64, inner, 32);
        rc = hal->crypto.sha256(hal->crypto.ctx, buf, 64 + 32, out);
    }
    wipe(buf, sizeof buf);
    wipe(inner, sizeof inner);
    return rc == DEVUI_OK ? DEVUI_OK : DEVUI_ERR;
}

int devui_local_proof(const devui_hal_t *hal, const uint8_t *password, size_t password_len, const uint8_t nonce[16],
                      const uint8_t cnonce[16], uint8_t out[32])
{
    uint8_t msg[sizeof LABEL + 32];
    memcpy(msg, LABEL, sizeof LABEL);
    memcpy(msg + sizeof LABEL, nonce, 16);
    memcpy(msg + sizeof LABEL + 16, cnonce, 16);
    return hmac(hal, password, password_len, msg, sizeof msg, out);
}

static bool locked(devui_local_t *l, uint32_t *retry_ms)
{
    uint64_t now = now_ms(l);
    if (l->locked_until > now) {
        if (retry_ms != NULL) {
            uint64_t w = l->locked_until - now;
            *retry_ms = w > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)w;
        }
        return true;
    }
    return false;
}

int devui_local_nonce(devui_local_t *l, char *out, size_t size, uint32_t *retry_ms)
{
    size_t i, slot = 0;
    uint64_t now = now_ms(l), oldest = UINT64_MAX;
    int rc;
    if (out == NULL || size < DEVUI_LOCAL_TOKEN_HEX + 1u) {
        return DEVUI_ERR;
    }
    if (locked(l, retry_ms)) {
        return DEVUI_LOCAL_ERR_LOCKED;
    }
    /* a free slot or a past one first; else the oldest leaves */
    for (i = 0; i < DEVUI_LOCAL_NONCES; i++) {
        if (!l->nonces[i].used || l->nonces[i].until <= now) {
            slot = i;
            break;
        }
        if (l->nonces[i].until < oldest) {
            oldest = l->nonces[i].until;
            slot = i;
        }
    }
    rc = l->hal->crypto.random(l->hal->crypto.ctx, l->nonces[slot].n, 16);
    if (rc != DEVUI_OK) {
        l->nonces[slot].used = false;
        return rc == DEVUI_ERR_NO_ENTROPY ? DEVUI_ERR_NO_ENTROPY : DEVUI_ERR;
    }
    l->nonces[slot].used = true;
    l->nonces[slot].until = now + DEVUI_LOCAL_NONCE_TTL_MS;
    to_hex(l->nonces[slot].n, 16, out);
    return DEVUI_OK;
}

/* the value of field name ("n", "c", "p") of a form body; false when absent or repeated */
static bool field(const char *body, size_t len, char name, const char **val, size_t *vlen)
{
    size_t i = 0;
    bool found = false;
    while (i < len) {
        size_t j = i;
        while (j < len && body[j] != '&') {
            j++;
        }
        if (j - i >= 2 && body[i] == name && body[i + 1] == '=') {
            if (found) {
                return false;
            }
            found = true;
            *val = body + i + 2;
            *vlen = j - i - 2;
        }
        i = j + 1;
    }
    return found;
}

int devui_local_login(devui_local_t *l, const char *body, size_t len, char *cookie, size_t size, uint32_t *retry_ms)
{
    const char *v;
    size_t vlen, i, slot = 0;
    uint8_t n[16], c[16], p[32], want[32];
    uint64_t now = now_ms(l), oldest = UINT64_MAX;
    bool ok = false;
    if (cookie == NULL || size < DEVUI_LOCAL_TOKEN_HEX + 1u || body == NULL) {
        return DEVUI_ERR;
    }
    if (locked(l, retry_ms)) {
        return DEVUI_LOCAL_ERR_LOCKED;
    }
    if (!l->has_secret || !field(body, len, 'n', &v, &vlen) || !from_hex(v, vlen, n, sizeof n) ||
        !field(body, len, 'c', &v, &vlen) || !from_hex(v, vlen, c, sizeof c) || !field(body, len, 'p', &v, &vlen) ||
        !from_hex(v, vlen, p, sizeof p)) {
        return DEVUI_LOCAL_ERR_DENIED;
    }
    /* the challenge: known, alive, and used once whatever the answer */
    for (i = 0; i < DEVUI_LOCAL_NONCES; i++) {
        if (l->nonces[i].used && same(l->nonces[i].n, n, 16)) {
            ok = l->nonces[i].until > now;
            l->nonces[i].used = false;
            break;
        }
    }
    if (!ok) {
        return DEVUI_LOCAL_ERR_DENIED;
    }
    if (devui_local_proof(l->hal, l->secret, sizeof l->secret, n, c, want) != DEVUI_OK) {
        return DEVUI_ERR;
    }
    ok = same(want, p, sizeof want);
    wipe(want, sizeof want);
    if (!ok) {
        if (++l->fails >= DEVUI_LOCAL_FAILS) {
            uint64_t w = (uint64_t)DEVUI_LOCAL_LOCK_MS << (l->locks < 5u ? l->locks : 5u);
            l->fails = 0;
            l->locks = (uint8_t)(l->locks < 255u ? l->locks + 1u : l->locks);
            l->locked_until = now + (w > DEVUI_LOCAL_LOCK_MAX_MS ? DEVUI_LOCAL_LOCK_MAX_MS : w);
        }
        return DEVUI_LOCAL_ERR_DENIED;
    }
    l->fails = 0;
    l->locks = 0;
    for (i = 0; i < DEVUI_LOCAL_LOGINS; i++) {
        if (!l->logins[i].used || l->logins[i].until <= now) {
            slot = i;
            break;
        }
        if (l->logins[i].until < oldest) {
            oldest = l->logins[i].until;
            slot = i;
        }
    }
    if (l->hal->crypto.random(l->hal->crypto.ctx, l->logins[slot].tok, 16) != DEVUI_OK) {
        l->logins[slot].used = false;
        return DEVUI_ERR;
    }
    l->logins[slot].used = true;
    l->logins[slot].until = now + (uint64_t)DEVUI_LOCAL_LOGIN_TTL_S * 1000u;
    to_hex(l->logins[slot].tok, 16, cookie);
    return DEVUI_OK;
}

/* the 16 B of devui_l in a Cookie header */
static bool cookie_value(const char *h, uint8_t tok[16])
{
    static const char name[] = DEVUI_LOCAL_COOKIE "=";
    const size_t nl = sizeof name - 1u;
    const char *p = h;
    if (h == NULL) {
        return false;
    }
    while (*p != '\0') {
        while (*p == ' ' || *p == ';') {
            p++;
        }
        if (strncmp(p, name, nl) == 0) {
            const char *v = p + nl;
            size_t n = 0;
            while (v[n] != '\0' && v[n] != ';' && v[n] != ' ') {
                n++;
            }
            return from_hex(v, n, tok, 16);
        }
        while (*p != '\0' && *p != ';') {
            p++;
        }
    }
    return false;
}

static int login_of(devui_local_t *l, const char *cookie_header)
{
    uint8_t tok[16];
    uint64_t now = now_ms(l);
    size_t i;
    if (!cookie_value(cookie_header, tok)) {
        return -1;
    }
    for (i = 0; i < DEVUI_LOCAL_LOGINS; i++) {
        if (l->logins[i].used && same(l->logins[i].tok, tok, 16)) {
            if (l->logins[i].until <= now) {
                l->logins[i].used = false;
                return -1;
            }
            return (int)i;
        }
    }
    return -1;
}

bool devui_local_cookie_ok(devui_local_t *l, const char *cookie_header)
{
    return login_of(l, cookie_header) >= 0;
}

void devui_local_logout(devui_local_t *l, const char *cookie_header)
{
    int i = login_of(l, cookie_header);
    if (i >= 0) {
        memset(&l->logins[i], 0, sizeof l->logins[i]); /* its tabs close at the next devui_local_tick */
    }
}

/* Is the login a tab came with still alive? (logged out, left for a new one, past, or a new password: no) */
static bool login_live(const devui_local_t *l, const uint8_t tok[16], uint64_t now)
{
    size_t i;
    for (i = 0; i < DEVUI_LOCAL_LOGINS; i++) {
        if (l->logins[i].used && l->logins[i].until > now && same(l->logins[i].tok, tok, 16)) {
            return true;
        }
    }
    return false;
}

/* --- requests -------------------------------------------------------------------------------------------------------- */

static bool port_ok(const char *p)
{
    size_t n = 0;
    if (*p == '\0') {
        return true;
    }
    if (*p++ != ':') {
        return false;
    }
    while (p[n] >= '0' && p[n] <= '9') {
        n++;
    }
    return n >= 1 && n <= 5 && p[n] == '\0';
}

bool devui_local_host_ok(const char *host)
{
    const char *p = host;
    size_t n;
    if (host == NULL || *host == '\0') {
        return false;
    }
    if (*p == '[') { /* IPv6 literal */
        p++;
        n = 0;
        while (p[n] != ']' && p[n] != '\0') {
            if (hex_val(p[n]) < 0 && p[n] != ':' && p[n] != '.') {
                return false;
            }
            n++;
        }
        return n >= 2 && p[n] == ']' && port_ok(p + n + 1);
    }
    {
        /* IPv4: four numbers up to 255 */
        int parts = 0;
        const char *q = p;
        bool v4 = true;
        while (v4 && parts < 4) {
            unsigned v = 0;
            size_t d = 0;
            while (q[d] >= '0' && q[d] <= '9' && d < 4) {
                v = v * 10u + (unsigned)(q[d] - '0');
                d++;
            }
            if (d == 0 || d > 3 || v > 255u) {
                v4 = false;
                break;
            }
            q += d;
            parts++;
            if (parts < 4) {
                if (*q != '.') {
                    v4 = false;
                } else {
                    q++;
                }
            }
        }
        if (v4 && parts == 4 && port_ok(q)) {
            return true;
        }
    }
    /* a name of mDNS: letters, digits, '-' and '.', ending in ".local" */
    n = 0;
    while (p[n] != '\0' && p[n] != ':') {
        char c = lower(p[n]);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) {
            return false;
        }
        n++;
    }
    if (n < 7 || n > 253 || !port_ok(p + n)) {
        return false;
    }
    {
        static const char tail[] = ".local";
        size_t i;
        for (i = 0; i < 6; i++) {
            if (lower(p[n - 6 + i]) != tail[i]) {
                return false;
            }
        }
    }
    return true;
}

bool devui_local_origin_ok(const char *origin, const char *host)
{
    size_t i;
    if (origin == NULL || host == NULL || strncmp(origin, "http://", 7) != 0) {
        return false;
    }
    origin += 7;
    for (i = 0; host[i] != '\0'; i++) {
        if (lower(origin[i]) != lower(host[i])) {
            return false;
        }
    }
    return origin[i] == '\0';
}

static const char *type_of(const char *path)
{
    static const struct {
        const char *ext;
        const char *type;
    } T[] = {{"html", "text/html; charset=utf-8"},
             {"htm", "text/html; charset=utf-8"},
             {"css", "text/css; charset=utf-8"},
             {"js", "text/javascript; charset=utf-8"},
             {"mjs", "text/javascript; charset=utf-8"},
             {"json", "application/json"},
             {"webmanifest", "application/manifest+json"},
             {"map", "application/json"},
             {"svg", "image/svg+xml"},
             {"png", "image/png"},
             {"jpg", "image/jpeg"},
             {"jpeg", "image/jpeg"},
             {"gif", "image/gif"},
             {"webp", "image/webp"},
             {"ico", "image/x-icon"},
             {"woff", "font/woff"},
             {"woff2", "font/woff2"},
             {"txt", "text/plain; charset=utf-8"},
             {"wasm", "application/wasm"}};
    const char *dot = strrchr(path, '.');
    size_t i;
    if (dot == NULL || strchr(dot, '/') != NULL) {
        return NULL;
    }
    for (i = 0; i < sizeof T / sizeof T[0]; i++) {
        const char *a = dot + 1, *b = T[i].ext;
        while (*a != '\0' && lower(*a) == *b) {
            a++;
            b++;
        }
        if (*a == '\0' && *b == '\0') {
            return T[i].type;
        }
    }
    return NULL;
}

bool devui_local_find(const uint8_t *bundle, size_t size, const char *path, devui_local_file_t *out)
{
    char want[128];
    size_t wl = strlen(path), at = 8, data, i;
    uint16_t count;
    if (bundle == NULL || size < 8 || memcmp(bundle, "DVU1", 4) != 0) {
        return false;
    }
    if (wl == 0 || path[wl - 1] == '/') { /* a folder: its index.html */
        if (wl + 10 >= sizeof want) {
            return false;
        }
        memcpy(want, path, wl);
        memcpy(want + wl, "index.html", 11);
        wl += 10;
    } else {
        if (wl >= sizeof want) {
            return false;
        }
        memcpy(want, path, wl + 1);
    }
    count = devui_get_u16(bundle + 4);
    /* the table first, to know where the data begins */
    for (i = 0; i < count; i++) {
        if (at + 1 > size || at + 1u + bundle[at] + 12u > size) {
            return false;
        }
        at += 1u + bundle[at] + 12u;
    }
    data = at;
    at = 8;
    for (i = 0; i < count; i++) {
        size_t pl = bundle[at];
        const uint8_t *e = bundle + at + 1 + pl;
        if (pl == wl && memcmp(bundle + at + 1, want, wl) == 0) {
            size_t off = devui_get_u32(e), gz = devui_get_u32(e + 4);
            if (off > size - data || gz > size - data - off) {
                return false;
            }
            out->offset = data + off;
            out->len = gz;
            out->type = type_of(want);
            return out->type != NULL;
        }
        at += 1u + pl + 12u;
    }
    return false;
}

static bool is(const char *a, const char *b)
{
    return a != NULL && strcmp(a, b) == 0;
}

/* Is devui-web.1 one of the tokens of a Sec-WebSocket-Protocol list ("a, b"), whole? */
static bool subprotocol_ok(const char *list)
{
    static const char want[] = DEVUI_LOCAL_SUBPROTOCOL;
    const char *p = list;
    if (list == NULL) {
        return false;
    }
    while (*p != '\0') {
        size_t n = 0;
        while (*p == ' ' || *p == '\t' || *p == ',') {
            p++;
        }
        while (p[n] != '\0' && p[n] != ',' && p[n] != ' ' && p[n] != '\t') {
            n++;
        }
        if (n == sizeof want - 1u && memcmp(p, want, n) == 0) {
            return true;
        }
        p += n;
    }
    return false;
}

devui_local_route_t devui_local_route(devui_local_t *l, const devui_local_req_t *r, devui_local_file_t *file)
{
    const char *path = r->path != NULL ? r->path : "";
    bool get = is(r->method, "GET") || is(r->method, "HEAD");
    bool post = is(r->method, "POST");
    if (!devui_local_host_ok(r->host)) {
        return DEVUI_LOCAL_R_421; /* DNS rebinding: a page of another name that resolved to the board */
    }
    if (r->open_ap) {
        return DEVUI_LOCAL_R_403; /* never on an open AP (§10.2 item 12) */
    }
    if (strcmp(path, "/_devui/login") == 0) {
        if (get) {
            return DEVUI_LOCAL_R_LOGIN_PAGE;
        }
        if (!post) {
            return DEVUI_LOCAL_R_405;
        }
        return devui_local_origin_ok(r->origin, r->host) ? DEVUI_LOCAL_R_LOGIN : DEVUI_LOCAL_R_403;
    }
    if (strcmp(path, "/_devui/nonce") == 0) {
        return get ? DEVUI_LOCAL_R_NONCE : DEVUI_LOCAL_R_405;
    }
    if (strcmp(path, "/_devui/logout") == 0) {
        if (!post) {
            return DEVUI_LOCAL_R_405;
        }
        return devui_local_origin_ok(r->origin, r->host) ? DEVUI_LOCAL_R_LOGOUT : DEVUI_LOCAL_R_403;
    }
    if (strcmp(path, "/_devui/ws") == 0) {
        if (!is(r->method, "GET") || !r->upgrade) {
            return DEVUI_LOCAL_R_404;
        }
        if (!devui_local_cookie_ok(l, r->cookie)) {
            return DEVUI_LOCAL_R_401;
        }
        if (!devui_local_origin_ok(r->origin, r->host) || !subprotocol_ok(r->subprotocol)) {
            return DEVUI_LOCAL_R_403;
        }
        return DEVUI_LOCAL_R_WS;
    }
    if (!get) {
        return DEVUI_LOCAL_R_405;
    }
    if (!devui_local_cookie_ok(l, r->cookie)) {
        /* a page asked for without login gets the login page; the rest (/_devui/, a script, an image) a plain 401 */
        if (strncmp(path, "/_devui/", 8) != 0 && (path[0] == '\0' || path[strlen(path) - 1] == '/' ||
                                                  type_of(path) == NULL || strstr(path, ".htm") != NULL)) {
            return DEVUI_LOCAL_R_LOGIN_401;
        }
        return DEVUI_LOCAL_R_401;
    }
    if (strcmp(path, "/_devui/env") == 0) {
        return DEVUI_LOCAL_R_ENV;
    }
    if (strcmp(path, "/_devui/v1.js") == 0) {
        return DEVUI_LOCAL_R_LIB;
    }
    if (strcmp(path, "/_devui/contract.js") == 0) {
        return DEVUI_LOCAL_R_LIB_CONTRACT;
    }
    if (strcmp(path, "/_devui/thing.js") == 0) {
        return DEVUI_LOCAL_R_LIB_THING;
    }
    if (strcmp(path, "/_devui/bind.js") == 0) {
        return DEVUI_LOCAL_R_LIB_BIND;
    }
    if (strncmp(path, "/_devui/", 8) == 0 || strncmp(path, "/.well-known/", 13) == 0 || path[0] != '/' ||
        strstr(path, "..") != NULL) {
        return DEVUI_LOCAL_R_404;
    }
    return devui_local_find(l->cfg.bundle, l->cfg.bundle_size, path + 1, file) ? DEVUI_LOCAL_R_FILE
                                                                               : DEVUI_LOCAL_R_404;
}

uint16_t devui_local_status(devui_local_route_t r)
{
    switch (r) {
    case DEVUI_LOCAL_R_LOGIN_401:
    case DEVUI_LOCAL_R_401:
        return 401;
    case DEVUI_LOCAL_R_403:
        return 403;
    case DEVUI_LOCAL_R_404:
        return 404;
    case DEVUI_LOCAL_R_405:
        return 405;
    case DEVUI_LOCAL_R_421:
        return 421;
    case DEVUI_LOCAL_R_WS:
        return 101;
    case DEVUI_LOCAL_R_LOGOUT:
        return 204;
    default:
        return 200;
    }
}

/* --- the tabs -------------------------------------------------------------------------------------------------------- */

static devui_local_tab_t *tab_of(devui_local_t *l, int handle)
{
    size_t i;
    for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
        if (l->tabs[i].used && l->tabs[i].handle == handle) {
            return &l->tabs[i];
        }
    }
    return NULL;
}

static devui_local_tab_t *tab_by_session(const devui_local_t *l, uint16_t session)
{
    size_t i;
    for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
        if (l->tabs[i].used && l->tabs[i].session == session) {
            return (devui_local_tab_t *)&l->tabs[i];
        }
    }
    return NULL;
}

static bool in_range(uint16_t session)
{
    return session >= DEVUI_SESSION_LOCAL_MIN && session != DEVUI_SESSION_INVALID;
}

static bool recently_closed(const devui_local_t *l, uint16_t session, uint64_t now)
{
    size_t i;
    for (i = 0; i < sizeof l->closed / sizeof l->closed[0]; i++) {
        if (l->closed[i].session == session && now - l->closed[i].at < DEVUI_LOCAL_REUSE_MS) {
            return true;
        }
    }
    return false;
}

static void send_frame(devui_local_t *l, devui_local_tab_t *t, uint8_t type, uint8_t flags, uint32_t id,
                       const uint8_t *payload, size_t len)
{
    devui_hdr_t h = {type, flags, 0, id};
    uint8_t small[DEVUI_HDR_SIZE + 160];
    uint8_t *f = len <= sizeof small - DEVUI_HDR_SIZE ? small : (uint8_t *)LOCAL_REALLOC(NULL, DEVUI_HDR_SIZE + len);
    if (f == NULL) {
        return; /* no memory: the message is lost, as a drop (D8) */
    }
    devui_hdr_encode(&h, f);
    if (len > 0) {
        memcpy(f + DEVUI_HDR_SIZE, payload, len);
    }
    l->ev.send(l->ev.ctx, t->handle, f, DEVUI_HDR_SIZE + len);
    if (f != small) {
        LOCAL_FREE(f);
    }
}

static void send_error(devui_local_t *l, devui_local_tab_t *t, uint16_t code, uint32_t id)
{
    uint8_t p[3 + 2]; /* the TLV, whole */
    size_t used = 0;
    uint8_t c[2];
    devui_put_u16(c, code);
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_TLV_ERROR_CODE, c, 2);
    send_frame(l, t, DEVUI_T_ERROR, 0, id, p, sizeof p);
}

static void send_ack(devui_local_t *l, devui_local_tab_t *t, uint32_t id, uint8_t level)
{
    uint8_t p[3 + 1];
    size_t used = 0;
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_TLV_ACK_LEVEL, &level, 1);
    send_frame(l, t, DEVUI_T_ACK, 0, id, p, sizeof p);
}

static void send_welcome(devui_local_t *l, devui_local_tab_t *t)
{
    uint8_t p[128];
    size_t used = 0;
    uint8_t role = DEVUI_LOCAL_ROLE, one = 1, b2[2], b4a[4], b4b[4], pi[2], po[2];
    devui_put_u16(b2, l->cfg.max_rx_frame);
    devui_put_u32(b4a, l->cfg.max_rx_msg);
    devui_put_u32(b4b, l->cfg.max_tx_msg);
    devui_put_u16(pi, DEVUI_LOCAL_PING_S);
    devui_put_u16(po, DEVUI_LOCAL_PONG_S);
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_TLV_ROLE, &role, 1);
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_LOCAL_TLV_CAN_SEND, &one, 1);
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_TLV_USER_PSEUDONYM, t->user, 8);
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_LOCAL_TLV_PRESENCE, &one, 1);
    if (l->cfg.bundle_hash != NULL) {
        (void)devui_tlv_put(p, sizeof p, &used, DEVUI_TLV_BUNDLE_HASH, l->cfg.bundle_hash, 32);
    }
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_TLV_MAX_RX_FRAME, b2, 2);
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_TLV_MAX_RX_MSG, b4a, 4);
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_TLV_MAX_TX_MSG, b4b, 4);
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_TLV_PING_INTERVAL_S, pi, 2);
    (void)devui_tlv_put(p, sizeof p, &used, DEVUI_TLV_PONG_TIMEOUT_S, po, 2);
    if (used <= sizeof p) { /* always, 87 B at most; said for the compiler: with _FORTIFY_SOURCE (Ubuntu's gcc at -O2 and above) it
                             * takes the frames above 160 B of send_frame for a read past p, and -Werror stops there */
        send_frame(l, t, DEVUI_LOCAL_T_WELCOME, 0, ++t->tx_id, p, used);
    }
}

int devui_local_attach(devui_local_t *l, int handle, uint16_t session, const uint8_t login[16])
{
    devui_local_tab_t *t = NULL;
    uint8_t buf[sizeof USER_LABEL + 16], h[32];
    size_t i, open = 0;
    if (!in_range(session)) {
        return DEVUI_LOCAL_ERR_RANGE; /* a number of the cloud's range is never a local session */
    }
    if (tab_by_session(l, session) != NULL || tab_of(l, handle) != NULL) {
        return DEVUI_ERR;
    }
    for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
        if (l->tabs[i].used) {
            open++;
        } else if (t == NULL) {
            t = &l->tabs[i];
        }
    }
    if (t == NULL || open >= l->cfg.max_tabs) {
        return DEVUI_LOCAL_ERR_FULL;
    }
    memset(t, 0, sizeof *t);
    t->used = true;
    t->handle = handle;
    t->session = session;
    t->conn = DEVUI_LOCAL_CONN_BIT | (++l->conn_seq & ~DEVUI_LOCAL_CONN_BIT);
    if (t->conn == DEVUI_LOCAL_CONN_BIT) { /* never 0 below the bit */
        t->conn = DEVUI_LOCAL_CONN_BIT | (++l->conn_seq & ~DEVUI_LOCAL_CONN_BIT);
    }
    t->last_rx = now_ms(l);
    memcpy(t->login, login, 16);
    /* the pseudonym: one per login, never a person's of the cloud */
    memcpy(buf, USER_LABEL, sizeof USER_LABEL);
    memcpy(buf + sizeof USER_LABEL, login, 16);
    if (l->hal->crypto.sha256(l->hal->crypto.ctx, buf, sizeof buf, h) == DEVUI_OK) {
        memcpy(t->user, h, 8);
    }
    l->last_session = session;
    send_welcome(l, t);
    if (l->ev.session != NULL) {
        uint8_t user[8];
        memcpy(user, t->user, 8);
        l->ev.session(l->ev.ctx, session, true, user);
    }
    return DEVUI_OK;
}

int devui_local_open(devui_local_t *l, int handle, const char *cookie_header, uint16_t *session)
{
    int li = login_of(l, cookie_header);
    uint16_t s = l->last_session;
    uint64_t now = now_ms(l);
    uint32_t tries;
    if (li < 0) {
        return DEVUI_LOCAL_ERR_DENIED;
    }
    if (devui_local_tabs(l) >= l->cfg.max_tabs) {
        return DEVUI_LOCAL_ERR_FULL;
    }
    for (tries = 0; tries < 0x7FFFu; tries++) {
        s = (uint16_t)(s >= 0xFFFEu ? DEVUI_SESSION_LOCAL_MIN : s + 1u);
        if (tab_by_session(l, s) == NULL && !recently_closed(l, s, now)) {
            break;
        }
    }
    {
        int rc = devui_local_attach(l, handle, s, l->logins[li].tok);
        if (rc == DEVUI_OK && session != NULL) {
            *session = s;
        }
        return rc;
    }
}

static void forget(devui_local_t *l, devui_local_tab_t *t)
{
    l->closed[l->closed_next].session = t->session;
    l->closed[l->closed_next].at = now_ms(l);
    l->closed_next = (uint8_t)((l->closed_next + 1u) % (sizeof l->closed / sizeof l->closed[0]));
    devui_rx_free(t->msg_flags, t->msg, t->msg_len);
    memset(t, 0, sizeof *t);
}

/* close a tab: the port closes its socket; tell: the session event goes to the app */
static void close_tab(devui_local_t *l, devui_local_tab_t *t, uint16_t code, bool tell)
{
    int handle = t->handle;
    uint16_t session = t->session;
    forget(l, t);
    if (l->ev.close != NULL) {
        l->ev.close(l->ev.ctx, handle, code);
    }
    if (tell && l->ev.session != NULL) {
        l->ev.session(l->ev.ctx, session, false, NULL);
    }
}

void devui_local_closed(devui_local_t *l, int handle)
{
    devui_local_tab_t *t = tab_of(l, handle);
    uint16_t session;
    if (t == NULL) {
        return; /* closed by the module already, or never a tab */
    }
    session = t->session;
    forget(l, t);
    if (l->ev.session != NULL) {
        l->ev.session(l->ev.ctx, session, false, NULL);
    }
}

void devui_local_tick(devui_local_t *l)
{
    uint64_t now = now_ms(l);
    size_t i;
    for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
        if (!l->tabs[i].used) {
            continue;
        }
        if (!login_live(l, l->tabs[i].login, now)) {
            close_tab(l, &l->tabs[i], DEVUI_CODE_UNAUTHENTICATED, true); /* its login ended: the tab with it */
        } else if (now - l->tabs[i].last_rx >= DEVUI_LOCAL_SILENT_MS) {
            close_tab(l, &l->tabs[i], DEVUI_CODE_NORMAL, true);
        }
    }
}

void devui_local_drop_all(devui_local_t *l)
{
    size_t i;
    for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
        if (l->tabs[i].used) {
            close_tab(l, &l->tabs[i], DEVUI_CODE_GOING_AWAY, true);
        }
    }
}

/* the frame types of the browser leg that only the relay sends: from a tab, 4400 (the direction, §3.4 step 5) */
static bool relay_only(uint8_t type)
{
    return type == DEVUI_T_ACK || type == DEVUI_T_ERROR || type == DEVUI_T_GOAWAY || type == DEVUI_LOCAL_T_WELCOME ||
           type == DEVUI_LOCAL_T_EVENT || type == DEVUI_LOCAL_T_PONG;
}

static void deliver(devui_local_t *l, devui_local_tab_t *t, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    int handle = t->handle;
    uint32_t conn = t->conn;
    uint16_t session = t->session;
    if (l->ev.data != NULL) {
        l->ev.data(l->ev.ctx, session, id, (uint8_t)(flags & (DEVUI_F_TEXT | DEVUI_F_ACK_REQ | DEVUI_F_REQUEST)), conn,
                   data, len);
    }
    /* the callback may have closed the tab (devui_local_session_close) */
    t = tab_of(l, handle);
    if (t == NULL) {
        return;
    }
    /* the board is the relay: level 1 for a plain DATA, level 2 after the callback for one with ACK_REQ (§12) */
    if (flags & DEVUI_F_ACK_REQ) {
        send_ack(l, t, id, 2);
    } else if ((flags & DEVUI_F_REQUEST) == 0) {
        send_ack(l, t, id, 1);
    }
}

/* What there was of a message in pieces goes. */
static void msg_over(devui_local_tab_t *t)
{
    devui_rx_free(t->msg_flags, t->msg, t->msg_len);
    t->msg = NULL;
    t->msg_len = 0;
    t->msg_open = false;
}

void devui_local_feed(devui_local_t *l, int handle, const uint8_t *frame, size_t len)
{
    devui_local_tab_t *t = tab_of(l, handle);
    devui_hdr_t h;
    const uint8_t *payload;
    size_t plen;
    if (t == NULL) {
        return;
    }
    t->last_rx = now_ms(l);
    if (!devui_hdr_decode(frame, len, &h)) {
        send_error(l, t, DEVUI_CODE_BAD_FRAME, 0); /* §3.4 step 1 */
        return;
    }
    if (len > l->cfg.max_rx_frame) {
        send_error(l, t, DEVUI_CODE_TOO_LARGE, h.id); /* step 2 */
        return;
    }
    if (h.type != DEVUI_T_DATA && h.type != DEVUI_LOCAL_T_PING && h.type != DEVUI_LOCAL_T_TOKEN &&
        h.type != DEVUI_LOCAL_T_WANT_STATE) {
        if (relay_only(h.type)) {
            send_error(l, t, DEVUI_CODE_BAD_FRAME, h.id); /* step 5: not from this side */
        }
        return; /* step 3: unknown, ignored (P7) */
    }
    if (h.session != 0) {
        send_error(l, t, DEVUI_CODE_BAD_FRAME, h.id); /* the device field of a device's page is 0 (§12, P47) */
        return;
    }
    if (h.type == DEVUI_LOCAL_T_PING) {
        send_frame(l, t, DEVUI_LOCAL_T_PONG, 0, 0, NULL, 0);
        return;
    }
    if (h.type == DEVUI_LOCAL_T_WANT_STATE) { /* it has no id of its own, as the PING; the engine limits how often */
        if (l->want != NULL) {
            l->want(l->ev.ctx);
        }
        return;
    }
    /* origin ids rise (step 7): a piece of the message in progress repeats its id */
    if (!(h.id > t->rx_id || (h.type == DEVUI_T_DATA && t->msg_open && h.id == t->msg_id && h.id == t->rx_id) ||
          (h.type == DEVUI_T_DATA && t->msg_drop && h.id == t->msg_id && h.id == t->rx_id))) {
        send_error(l, t, DEVUI_CODE_BAD_FRAME, h.id);
        return;
    }
    t->rx_id = h.id;
    if (h.type == DEVUI_LOCAL_T_TOKEN) {
        return; /* no token on the local leg: the login is the cookie */
    }
    /* step 8: the flags a tab may send */
    if ((h.flags & (DEVUI_F_E2E | DEVUI_F_STATE | DEVUI_F_REPLY)) != 0) {
        send_error(l, t, DEVUI_CODE_BAD_FRAME, h.id);
        return;
    }
    payload = frame + DEVUI_HDR_SIZE;
    plen = len - DEVUI_HDR_SIZE;
    if (t->msg_drop) {
        if (h.id == t->msg_id) {
            if ((h.flags & DEVUI_F_MORE) == 0) {
                t->msg_drop = false;
            }
            return; /* the rest of a refused message: no other ERROR */
        }
        t->msg_drop = false;
    }
    if (t->msg_open && h.id != t->msg_id) {
        /* a new message before the last piece of the one in progress: that one is lost */
        msg_over(t);
    }
    if (!t->msg_open && (h.flags & DEVUI_F_MORE) == 0) {
        if (plen > l->cfg.max_rx_msg) {
            send_error(l, t, DEVUI_CODE_TOO_LARGE, h.id);
            return;
        }
        deliver(l, t, h.id, h.flags, payload, plen);
        return;
    }
    if (!t->msg_open) {
        t->msg_open = true;
        t->msg_id = h.id;
        t->msg_flags = h.flags;
        t->msg_len = 0;
    }
    if (t->msg_len + plen > l->cfg.max_rx_msg) {
        msg_over(t);
        t->msg_drop = (h.flags & DEVUI_F_MORE) != 0;
        send_error(l, t, DEVUI_CODE_TOO_LARGE, h.id);
        return;
    }
    if (plen > 0) {
        uint8_t *m = devui_rx_grow(t->msg_flags, t->msg, t->msg_len, plen);
        if (m == NULL) {
            msg_over(t);
            t->msg_drop = (h.flags & DEVUI_F_MORE) != 0;
            send_error(l, t, DEVUI_CODE_TOO_LARGE, h.id);
            return;
        }
        t->msg = m;
        memcpy(t->msg + t->msg_len, payload, plen);
        t->msg_len += plen;
        (void)devui_rx_took(t->msg_flags, m, t->msg_len, payload, plen);
    }
    if ((h.flags & DEVUI_F_MORE) == 0) {
        uint8_t *m = t->msg;
        size_t n = t->msg_len;
        uint8_t flags = t->msg_flags;
        t->msg = NULL;
        t->msg_len = 0;
        t->msg_open = false;
        deliver(l, t, h.id, flags, m, n);
        devui_rx_free(flags, m, n);
    }
}

static int send_data(devui_local_t *l, devui_local_tab_t *t, uint8_t flags, uint32_t id, const uint8_t *data,
                     size_t len)
{
    devui_hdr_t h = {DEVUI_T_DATA, flags, 0, id};
    uint8_t *f = (uint8_t *)LOCAL_REALLOC(NULL, DEVUI_HDR_SIZE + len);
    if (f == NULL) {
        return DEVUI_ERR;
    }
    devui_hdr_encode(&h, f);
    if (len > 0) {
        memcpy(f + DEVUI_HDR_SIZE, data, len);
    }
    l->ev.send(l->ev.ctx, t->handle, f, DEVUI_HDR_SIZE + len);
    LOCAL_FREE(f);
    return DEVUI_OK;
}

int devui_local_send(devui_local_t *l, uint16_t session, uint8_t flags, const uint8_t *data, size_t len)
{
    size_t i;
    int rc = DEVUI_OK;
    flags = (uint8_t)(flags & (DEVUI_F_TEXT | DEVUI_F_STATE));
    if (len > l->cfg.max_tx_msg) {
        return DEVUI_LOCAL_ERR_SIZE;
    }
    if (session == DEVUI_SESSION_CONN) {
        for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
            if (l->tabs[i].used) {
                int r = send_data(l, &l->tabs[i], flags, ++l->tabs[i].tx_id, data, len);
                rc = r != DEVUI_OK ? r : rc;
            }
        }
        return rc;
    }
    if (!in_range(session)) {
        return DEVUI_LOCAL_ERR_RANGE;
    }
    {
        devui_local_tab_t *t = tab_by_session(l, session);
        if (t == NULL) {
            return DEVUI_LOCAL_ERR_NOT_OPEN;
        }
        return send_data(l, t, flags, ++t->tx_id, data, len);
    }
}

int devui_local_reply(devui_local_t *l, uint16_t session, uint32_t conn, uint32_t id, uint8_t flags,
                      const uint8_t *data, size_t len)
{
    devui_local_tab_t *t;
    if (!in_range(session)) {
        return DEVUI_LOCAL_ERR_RANGE;
    }
    t = tab_by_session(l, session);
    if (t == NULL || t->conn != conn) {
        return DEVUI_LOCAL_ERR_STALE; /* the request's tab is gone, maybe with a new one on its number */
    }
    if (len > l->cfg.max_tx_msg) {
        return DEVUI_LOCAL_ERR_SIZE;
    }
    return send_data(l, t, (uint8_t)(DEVUI_F_REPLY | (flags & DEVUI_F_TEXT)), id, data, len);
}

int devui_local_session_close(devui_local_t *l, uint16_t session, uint16_t reason)
{
    devui_local_tab_t *t;
    if (!in_range(session)) {
        return DEVUI_LOCAL_ERR_RANGE;
    }
    t = tab_by_session(l, session);
    if (t == NULL) {
        return DEVUI_LOCAL_ERR_NOT_OPEN;
    }
    close_tab(l, t, reason != 0 ? reason : DEVUI_CODE_NORMAL, false);
    return DEVUI_OK;
}

bool devui_local_session_open(const devui_local_t *l, uint16_t session, uint32_t *conn)
{
    devui_local_tab_t *t = in_range(session) ? tab_by_session(l, session) : NULL;
    if (t != NULL && conn != NULL) {
        *conn = t->conn;
    }
    return t != NULL;
}

size_t devui_local_tabs(const devui_local_t *l)
{
    size_t i, n = 0;
    for (i = 0; i < DEVUI_LOCAL_TABS_MAX; i++) {
        n += l->tabs[i].used ? 1u : 0u;
    }
    return n;
}

/* GET /_devui/env (§13l.4, P83): the texts were checked when the PREFS came and again here, so none has a byte that JSON
 * would escape (each rule is a subset of the printable ASCII with no quote nor backslash) */
static bool env_put(char *out, size_t cap, size_t *at, const char *s, size_t n)
{
    if (cap - *at <= n) {
        return false;
    }
    memcpy(out + *at, s, n);
    *at += n;
    out[*at] = '\0';
    return true;
}

static bool env_field(char *out, size_t cap, size_t *at, const char *name, const char *v, bool ok)
{
    if (!ok) {
        return env_put(out, cap, at, name, strlen(name)) && env_put(out, cap, at, "null", 4);
    }
    return env_put(out, cap, at, name, strlen(name)) && env_put(out, cap, at, "\"", 1) &&
           env_put(out, cap, at, v, strlen(v)) && env_put(out, cap, at, "\"", 1);
}

/* the length of a text kept in a field of cap bytes: cap when it has no NUL (none of the rules then) */
static size_t field_len(const char *s, size_t cap)
{
    const char *z = (const char *)memchr(s, 0, cap);
    return z == NULL ? cap : (size_t)(z - s);
}

size_t devui_local_env(char *out, size_t cap, const devui_prefs_frame_t *prefs)
{
    static const char head[] = "{\"mode\":\"local\",\"portalOrigins\":[]";
    size_t at = 0;
    bool loc = false, tz = false;
    if (out == NULL || cap == 0u) {
        return 0;
    }
    out[0] = '\0';
    if (prefs != NULL) {
        loc = devui_locale_ok((const uint8_t *)prefs->locale, field_len(prefs->locale, sizeof prefs->locale));
        tz = devui_time_zone_ok((const uint8_t *)prefs->time_zone,
                                field_len(prefs->time_zone, sizeof prefs->time_zone));
    }
    if (!env_put(out, cap, &at, head, sizeof head - 1u) ||
        !env_field(out, cap, &at, ",\"locale\":", loc ? prefs->locale : NULL, loc) ||
        !env_field(out, cap, &at, ",\"time_zone\":", tz ? prefs->time_zone : NULL, tz) ||
        !env_put(out, cap, &at, "}", 1)) {
        out[0] = '\0';
        return 0;
    }
    return at;
}

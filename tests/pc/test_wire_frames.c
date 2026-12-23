/* The reader of the gateway's frames (take, in ports/pc/src/wire.c) with whatever may come: well formed frames, in any pieces,
 * reach the program whole and in order; broken ones never touch memory that is not theirs (run it with the sanitizers) nor
 * leave the buffer in a state that was not. The randoms are the same in every run. */
#include "../../ports/pc/src/wire.c"

#include <stdio.h>

static uint32_t g_r = 2463534242u;
static uint32_t rnd(uint32_t n)
{
    g_r ^= g_r << 13;
    g_r ^= g_r >> 17;
    g_r ^= g_r << 5;
    return g_r % n;
}

static int g_fails;
#define CHECK(c)                                                                                                                 \
    do {                                                                                                                         \
        if (!(c)) {                                                                                                              \
            printf("FAIL linha %d: %s\n", __LINE__, #c);                                                                         \
            g_fails++;                                                                                                           \
        }                                                                                                                        \
    } while (0)

static uint8_t g_want[70000];
static size_t g_want_len, g_msgs;
static bool g_whole;
static bool got(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    g_msgs++;
    g_whole = len == g_want_len && memcmp(data, g_want, len) == 0;
    return rnd(50) != 0;
}

static size_t frame_of(uint8_t *out, uint8_t b0, const uint8_t *p, size_t n)
{
    size_t h = 2;
    out[0] = b0;
    if (n < 126) {
        out[1] = (uint8_t)n;
    } else {
        out[1] = 126;
        out[2] = (uint8_t)(n >> 8);
        out[3] = (uint8_t)n;
        h = 4;
    }
    if (n > 0) {
        memcpy(out + h, p, n);
    }
    return h + n;
}

/* Bytes as the socket would bring them: into the room left, taken at each piece. The last answer of take. */
static int feed(wire_t *w, const uint8_t *b, size_t n, uint16_t *code)
{
    int rc = WIRE_OK;
    while (n > 0 && rc == WIRE_OK) {
        size_t k = 1u + rnd(rnd(4) == 0 ? 3u : 20000u);
        k = k > n ? n : k;
        k = k > RBUF - w->rlen ? RBUF - w->rlen : k;
        if (k == 0) {
            return -99; /* full of a frame that does not end: it would wait for ever */
        }
        memcpy(w->rbuf + w->rlen, b, k);
        w->rlen += k;
        b += k;
        n -= k;
        rc = take(w, got, NULL, code);
        CHECK(w->rlen <= RBUF && w->mlen <= WIRE_MSG_MAX);
    }
    return rc;
}

int main(void)
{
    static uint8_t b[300000], raw[70000];
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    wire_t w;
    size_t i, k, whole = 0, bad = 0;
    memset(&w, 0, sizeof w);
    w.rbuf = (uint8_t *)malloc(RBUF);
    w.msg = (uint8_t *)malloc(WIRE_MSG_MAX);
    w.sock = OS_NO_SOCK;
    w.cancel_wk.rd = w.cancel_wk.wr = OS_NO_SOCK;
    w.ssl = SSL_new(ctx); /* no handshake: what is written there fails, as on a connection that ended */
    if (w.rbuf == NULL || w.msg == NULL || w.ssl == NULL) {
        return 2;
    }
    for (i = 0; i < 6000; i++) { /* a message, in one frame or in several, with a pong in between */
        uint16_t code = 0;
        size_t at = 0, n = 0, parts = 1u + rnd(4);
        int rc;
        g_want_len = rnd(4) == 0 ? rnd(65536) : rnd(3) == 0 ? 120u + rnd(12) : rnd(900);
        for (k = 0; k < g_want_len; k++) {
            g_want[k] = (uint8_t)rnd(256);
        }
        for (k = 0; k < parts; k++) {
            size_t len = k + 1 == parts ? g_want_len - at : rnd((uint32_t)(g_want_len - at) + 1u);
            n += frame_of(b + n, (uint8_t)((k + 1 == parts ? 0x80u : 0u) | (k == 0 ? 2u : 0u)), g_want + at, len);
            at += len;
            if (rnd(5) == 0) {
                n += frame_of(b + n, 0x8A, raw, rnd(126));
            }
        }
        w.rlen = w.mlen = 0;
        w.in_msg = w.text = false;
        g_msgs = 0;
        g_whole = false;
        rc = feed(&w, b, n, &code);
        CHECK((rc == WIRE_OK || rc == WIRE_GONE) && g_msgs == 1 && g_whole);
        CHECK(rc == WIRE_GONE || w.rlen == 0);
        whole++;
    }
    for (i = 0; i < 2; i++) { /* the rest of a message that did not start, and a message inside another */
        uint16_t code = 0;
        size_t n = i == 0 ? 0 : frame_of(b, 0x02, raw, 9);
        n += frame_of(b + n, i == 0 ? 0x80 : 0x82, raw, 9);
        w.rlen = w.mlen = 0;
        w.in_msg = w.text = false;
        g_msgs = 0;
        CHECK(feed(&w, b, n, &code) == WIRE_REFUSED && code == 1002 && g_msgs == 0);
    }
    for (i = 0; i < 400000; i++) { /* anything: frames of random heads, and frames spoiled */
        uint16_t code = 0;
        size_t n = 0, frames = 1u + rnd(4);
        int rc;
        for (k = 0; k < frames; k++) {
            size_t len = rnd(40) == 0 ? rnd(65536) : rnd(200);
            n += frame_of(b + n, (uint8_t)(rnd(3) == 0 ? rnd(256) : 0x82u), raw, len);
            if (rnd(2) == 0) {
                b[n - 1u - rnd((uint32_t)(n > 300 ? 300 : n))] = (uint8_t)rnd(256);
            }
        }
        if (rnd(3) == 0) {
            b[1] = (uint8_t)(rnd(2) == 0 ? 126 : rnd(256)); /* a size that is not the one */
        }
        w.rlen = w.mlen = 0;
        w.in_msg = rnd(4) == 0;
        w.text = false;
        rc = feed(&w, b, n, &code);
        CHECK(rc != -99);
        CHECK(rc != WIRE_REFUSED || code == 1002 || code == DEVUI_CODE_TOO_LARGE || code == DEVUI_CODE_UNSUPPORTED_DATA);
        bad += rc != WIRE_OK;
    }
    CHECK(bad > 50000);
    printf("%lu mensagens inteiras, 400000 entradas quebradas (%lu encerram): %s\n", (unsigned long)whole, (unsigned long)bad,
           g_fails == 0 ? "ok" : "FALHOU");
    SSL_free(w.ssl);
    SSL_CTX_free(ctx);
    free(w.rbuf);
    free(w.msg);
    return g_fails != 0;
}

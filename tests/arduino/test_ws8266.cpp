/* The way in of the ESP8266 port's WebSocket (arduino/src/devui_8266_ws.h) on the PC (F2 review of 18/10): the
 * server's frames fed to the port's buffer a few bytes at a time, as TCP hands them.
 *
 *   - a message whole, and one in fragments (the CHALLENGE in 3, as F1 T2.5's test server sends it), joined in place
 *     and delivered once, whole, with a ping between two fragments answered on the way;
 *   - the limit: a message of MAX_RX_FRAME passes, whole or joined; one byte above it closes with 4413 (F1 T2.16);
 *   - what the server must not send: a masked frame, a 64-bit length, a text message, a control frame in pieces or
 *     above 125 B, a continuation with no message, a new message inside a fragmented one, a reserved opcode;
 *   - the buffer of the port (MAX_RX_FRAME + 2 + 125) always holds what ws_next waits for;
 *   - the server's close answered with its code, none when it had none or one that may not go on the wire (RFC 6455
 *     §5.5.1, §7.4; decision 24 of 18/10);
 *   - the close right after the notice of a factory reset (UNPAIR), inside the SDK's turn: when it may end;
 *   - the 101's Sec-WebSocket-Accept: RFC 6455's example, and a 101 without it, with another or with two refused
 *     (decision 24 of 18/10). */

#include "devui_8266_ws.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace devui8266;

namespace {

int failures = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                             \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

constexpr size_t MAX = 1024;          /* P_MAX_RX_FRAME */
constexpr size_t CAP = MAX + 2 + 125; /* P_RBUF */
constexpr uint16_t TOO_LARGE = 4413, BAD = 4400, UNSUPPORTED = 1003;

/* A server frame (never masked): FIN, the opcode, the payload */
std::vector<uint8_t> frame(bool fin, uint8_t op, const std::vector<uint8_t> &p, bool masked = false, int len64 = 0)
{
    std::vector<uint8_t> f;
    f.push_back((uint8_t)((fin ? 0x80u : 0u) | op));
    uint8_t m = masked ? 0x80u : 0u;
    if (len64 != 0) {
        f.push_back((uint8_t)(m | 127u));
        for (int i = 7; i >= 0; i--) {
            f.push_back((uint8_t)((uint64_t)p.size() >> (8 * i)));
        }
    } else if (p.size() < 126) {
        f.push_back((uint8_t)(m | p.size()));
    } else {
        f.push_back((uint8_t)(m | 126u));
        f.push_back((uint8_t)(p.size() >> 8));
        f.push_back((uint8_t)(p.size() & 0xFFu));
    }
    if (masked) {
        f.insert(f.end(), {1, 2, 3, 4});
    }
    f.insert(f.end(), p.begin(), p.end());
    return f;
}

std::vector<uint8_t> bytes(size_t n, uint8_t seed)
{
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; i++) {
        v[i] = (uint8_t)(seed + i * 7u);
    }
    return v;
}

struct Got {
    std::vector<std::vector<uint8_t>> msgs;
    std::vector<std::vector<uint8_t>> pings;
    unsigned pongs = 0;
    int close = -1;
    std::vector<uint8_t> close_reply; /* what the port sends back (ws_close_reply) */
    int fail = -1;
    uint8_t why = 0;
};

/* The port's loop: the stream fed `step` bytes at a time into a buffer of CAP, each item taken as the port takes it */
Got run(const std::vector<uint8_t> &stream, size_t step)
{
    Got g;
    WsRx r{};
    uint8_t buf[CAP];
    size_t blen = 0, at = 0;
    for (;;) {
        WsItem it;
        uint8_t k = ws_next(&r, buf, &blen, MAX, TOO_LARGE, BAD, UNSUPPORTED, &it);
        if (k == WS_NEED) {
            if (at == stream.size()) {
                break;
            }
            if (blen == CAP) {
                std::fprintf(stderr, "the buffer is full and ws_next waits: stuck\n");
                failures++;
                break;
            }
            size_t n = stream.size() - at;
            n = n < step ? n : step;
            n = n < CAP - blen ? n : CAP - blen;
            std::memcpy(buf + blen, stream.data() + at, n);
            blen += n;
            at += n;
            continue;
        }
        if (k == WS_FAIL) {
            g.fail = it.code;
            g.why = it.why;
            break;
        }
        if (k == WS_MSG) {
            g.msgs.emplace_back(it.p, it.p + it.len);
        } else if (k == WS_PING) {
            g.pings.emplace_back(it.p, it.p + it.len);
        } else if (k == WS_PONG) {
            g.pongs++;
        } else if (k == WS_CLOSE) {
            g.close = it.code;
            uint8_t c[2];
            g.close_reply.assign(c, c + ws_close_reply(&it, c));
            break;
        }
        ws_drop(buf, &blen, &it);
    }
    return g;
}

void cat(std::vector<uint8_t> &s, const std::vector<uint8_t> &f)
{
    s.insert(s.end(), f.begin(), f.end());
}

const size_t STEPS[] = {1, 3, 7, 64, 1500};

void test_whole_and_fragments()
{
    std::vector<uint8_t> a = bytes(100, 1), ch = bytes(60, 9), big = bytes(MAX, 3), b = bytes(5, 77);
    std::vector<uint8_t> s;
    cat(s, frame(true, 2, a));
    /* the CHALLENGE in 3 fragments, a ping between the 2nd and the 3rd */
    cat(s, frame(false, 2, std::vector<uint8_t>(ch.begin(), ch.begin() + 20)));
    cat(s, frame(false, 0, std::vector<uint8_t>(ch.begin() + 20, ch.begin() + 45)));
    cat(s, frame(true, 9, {'p', 'i'}));
    cat(s, frame(true, 0, std::vector<uint8_t>(ch.begin() + 45, ch.end())));
    cat(s, frame(true, 10, {}));
    /* a message of exactly MAX, in 4 fragments of 256 (2-byte length headers), with a ping of 125 B before the last */
    for (int i = 0; i < 4; i++) {
        if (i == 3) {
            cat(s, frame(true, 9, bytes(125, 5)));
        }
        cat(s, frame(i == 3, i == 0 ? 2 : 0, std::vector<uint8_t>(big.begin() + 256 * i, big.begin() + 256 * (i + 1))));
    }
    cat(s, frame(true, 2, big)); /* MAX whole */
    cat(s, frame(true, 2, b));
    cat(s, frame(true, 2, {})); /* an empty message: delivered as it is (the core judges it) */
    cat(s, frame(true, 8, {0x03, 0xE8}));
    for (size_t step : STEPS) {
        Got g = run(s, step);
        CHECK(g.fail == -1);
        CHECK(g.msgs.size() == 6u);
        if (g.msgs.size() == 6u) {
            CHECK(g.msgs[0] == a);
            CHECK(g.msgs[1] == ch);
            CHECK(g.msgs[2] == big);
            CHECK(g.msgs[3] == big);
            CHECK(g.msgs[4] == b);
            CHECK(g.msgs[5].empty());
        }
        CHECK(g.pings.size() == 2u && g.pings[0] == std::vector<uint8_t>({'p', 'i'}) && g.pings[1] == bytes(125, 5));
        CHECK(g.pongs == 1u);
        CHECK(g.close == 1000);
    }
}

void test_limit()
{
    for (size_t step : STEPS) {
        /* whole, one byte above */
        Got g = run(frame(true, 2, bytes(MAX + 1, 1)), step);
        CHECK(g.fail == TOO_LARGE && g.why == WSF_TOO_LARGE && g.msgs.empty());
        /* joined, one byte above: refused at the fragment that passes it, before it is read whole */
        std::vector<uint8_t> s;
        cat(s, frame(false, 2, bytes(MAX - 10, 1)));
        cat(s, frame(true, 0, bytes(11, 2)));
        g = run(s, step);
        CHECK(g.fail == TOO_LARGE && g.why == WSF_TOO_LARGE && g.msgs.empty());
        /* a 64-bit length */
        g = run(frame(true, 2, bytes(10, 1), false, 1), step);
        CHECK(g.fail == TOO_LARGE && g.why == WSF_LEN64);
    }
}

void test_refused()
{
    struct Case {
        std::vector<uint8_t> s;
        uint16_t code;
        uint8_t why;
    };
    std::vector<Case> cases;
    cases.push_back({frame(true, 2, bytes(4, 1), true), BAD, WSF_MASKED});
    cases.push_back({frame(true, 1, {'h', 'i'}), UNSUPPORTED, WSF_TEXT});
    cases.push_back({frame(false, 9, {}), BAD, WSF_CONTROL});
    cases.push_back({frame(true, 9, bytes(126, 1)), BAD, WSF_CONTROL});
    cases.push_back({frame(true, 0, bytes(4, 1)), BAD, WSF_CONTINUATION});
    cases.push_back({frame(true, 3, bytes(4, 1)), BAD, WSF_OPCODE});
    cases.push_back({frame(true, 0x0B, {}), BAD, WSF_OPCODE});
    {
        std::vector<uint8_t> s;
        cat(s, frame(false, 2, bytes(4, 1)));
        cat(s, frame(true, 2, bytes(4, 2)));
        cases.push_back({s, BAD, WSF_INTERLEAVED});
    }
    {
        std::vector<uint8_t> s = frame(true, 2, bytes(4, 1));
        s[0] |= 0x40u; /* RSV1, with no extension agreed */
        cases.push_back({s, BAD, WSF_OPCODE});
    }
    for (const Case &c : cases) {
        for (size_t step : STEPS) {
            Got g = run(c.s, step);
            CHECK(g.fail == c.code && g.why == c.why && g.msgs.empty());
        }
    }
}

/* The server's close goes back with its code (RFC 6455 §5.5.1): with a reason too, only the code; with none, none */
void test_close_reply()
{
    struct Case {
        std::vector<uint8_t> payload;
        int code;
        std::vector<uint8_t> reply;
    };
    const Case cases[] = {
        {{0x03, 0xE8}, 1000, {0x03, 0xE8}},
        {{0x11, 0x39}, 4409, {0x11, 0x39}},             /* the gateway's "replaced" */
        {{0x03, 0xF5, 'b', 'y', 'e'}, 1013, {0x03, 0xF5}}, /* a reason after the code */
        {{}, 1005, {}},                                 /* no code: 1005 never goes on the wire */
        /* codes that may not go on the wire (RFC 6455 §7.4), answered with none */
        {{0x03, 0xEE}, 1006, {}},
        {{0x03, 0xF7}, 1015, {}},
        {{0x03, 0xE7}, 999, {}},
        {{0x03, 0xEC}, 1004, {}},
        {{0x07, 0xD0}, 2000, {}},
        {{0x13, 0x88}, 5000, {}},
        {{0x03, 0xF6}, 1014, {0x03, 0xF6}}, /* the edges that may */
        {{0x0B, 0xB8}, 3000, {0x0B, 0xB8}},
        {{0x13, 0x87}, 4999, {0x13, 0x87}},
    };
    for (const Case &c : cases) {
        for (size_t step : STEPS) {
            std::vector<uint8_t> s;
            cat(s, frame(true, 2, bytes(10, 1)));
            cat(s, frame(true, 8, c.payload));
            Got g = run(s, step);
            CHECK(g.msgs.size() == 1u && g.close == c.code && g.close_reply == c.reply);
        }
    }
    WsItem msg{};
    msg.kind = WS_MSG;
    msg.code = 1000;
    uint8_t out[2] = {0xAA, 0xAA};
    CHECK(ws_close_reply(&msg, out) == 0 && out[0] == 0xAA); /* only a close is answered */
}

/* SHA-1 (FIPS 180-4), the test's own, for the key and the GUID as the port hashes them with BearSSL's */
void sha1(const std::string &m, uint8_t out[20])
{
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    std::vector<uint8_t> d(m.begin(), m.end());
    uint64_t bits = (uint64_t)m.size() * 8u;
    d.push_back(0x80u);
    while (d.size() % 64u != 56u) {
        d.push_back(0);
    }
    for (int i = 7; i >= 0; i--) {
        d.push_back((uint8_t)(bits >> (8 * i)));
    }
    auto rol = [](uint32_t x, int n) { return (uint32_t)(x << n | x >> (32 - n)); };
    for (size_t b = 0; b < d.size(); b += 64) {
        uint32_t w[80];
        for (size_t i = 0; i < 16; i++) {
            w[i] = (uint32_t)d[b + 4 * i] << 24 | (uint32_t)d[b + 4 * i + 1] << 16 | (uint32_t)d[b + 4 * i + 2] << 8 |
                   d[b + 4 * i + 3];
        }
        for (int i = 16; i < 80; i++) {
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        uint32_t a = h[0], bb = h[1], c = h[2], e4 = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) {
                f = (bb & c) | (~bb & e4), k = 0x5A827999u;
            } else if (i < 40) {
                f = bb ^ c ^ e4, k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (bb & c) | (bb & e4) | (c & e4), k = 0x8F1BBCDCu;
            } else {
                f = bb ^ c ^ e4, k = 0xCA62C1D6u;
            }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = e4, e4 = c, c = rol(bb, 30), bb = a, a = t;
        }
        h[0] += a, h[1] += bb, h[2] += c, h[3] += e4, h[4] += e;
    }
    for (int i = 0; i < 20; i++) {
        out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
    }
}

std::string b64(const std::string &s)
{
    char out[64];
    ws_b64((const uint8_t *)s.data(), s.size(), out);
    return out;
}

/* The 101's Sec-WebSocket-Accept (RFC 6455 §4.2.2, §1.3's example): the port refuses an opening without it, with
 * another, or with two */
void test_accept()
{
    /* base64, RFC 4648 §10, and the client's key of RFC 6455 §1.3 (the nonce "the sample nonce") */
    CHECK(b64("").empty() && b64("f") == "Zg==" && b64("fo") == "Zm8=" && b64("foo") == "Zm9v");
    CHECK(b64("foob") == "Zm9vYg==" && b64("fooba") == "Zm9vYmE=" && b64("foobar") == "Zm9vYmFy");
    CHECK(b64("the sample nonce") == "dGhlIHNhbXBsZSBub25jZQ==");
    CHECK(b64(std::string("\xfb\xff\xbf", 3)) == "+/+/");
    /* the expected answer, as ws_request makes it: SHA-1 of the key and the GUID, in base64 */
    uint8_t digest[20];
    sha1(std::string("dGhlIHNhbXBsZSBub25jZQ==") + WS_GUID, digest);
    char expected[29];
    ws_b64(digest, sizeof digest, expected);
    CHECK(std::strcmp(expected, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);
    const std::string st = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n";
    const std::string end = "Sec-WebSocket-Protocol: devui.1\r\n\r\n";
    struct Case {
        std::string head;
        bool ok;
    };
    const Case cases[] = {
        {st + "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n" + end, true},
        {st + "sec-websocket-accept:s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n" + end, true}, /* the name in any case */
        {st + "SEC-WEBSOCKET-ACCEPT \t: \ts3pPLMBiTxaQ9kYGzzhZRbK+xOo= \t\r\n" + end, true},
        {st + end + "", false},                                                      /* none */
        {st + "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOO=\r\n" + end, false}, /* one letter's case */
        {st + "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=x\r\n" + end, false},
        {st + "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo\r\n" + end, false},
        {st + "Sec-WebSocket-Accept:\r\n" + end, false},
        {st + "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n" +
             "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n" + end,
         false}, /* two */
        {st + "Sec-WebSocket-Accept: AAAAAAAAAAAAAAAAAAAAAAAAAAA=\r\n" +
             "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n" + end,
         false},
        /* only a header of that name: one that starts alike, or the value in another header, is not it */
        {st + "Sec-WebSocket-Accept-Not: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n" + end, false},
        {st + "X-Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n" + end, false},
        {st + "X-Echo: Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n" + end, false},
    };
    for (const Case &c : cases) {
        bool got = ws_accept_ok(c.head.c_str(), expected);
        if (got != c.ok) {
            std::fprintf(stderr, "accept: %s for\n%s\n", got ? "accepted" : "refused", c.head.c_str());
        }
        CHECK(got == c.ok);
    }
    /* another key's answer is not this one's */
    sha1(std::string("AQIDBAUGBwgJCgsMDQ4PEA==") + WS_GUID, digest);
    char other[29];
    ws_b64(digest, sizeof digest, other);
    CHECK(!ws_accept_ok(cases[0].head.c_str(), other));
}

/* The close that waits for the notice of a factory reset (UNPAIR) to arrive, a look at each turn of the SDK */
void test_linger()
{
    constexpr uint32_t ACKED = 2000, LOST = 10000;
    for (uint32_t t0 : {1000u, 0xFFFFFF00u}) { /* and with millis() turning over in the middle */
        Linger l = {t0, 0, false};
        /* not acknowledged: it waits, then it is lost */
        CHECK(linger_look(&l, false, false, t0, ACKED, LOST) == LINGER_WAIT);
        CHECK(linger_look(&l, false, false, t0 + 9999u, ACKED, LOST) == LINGER_WAIT);
        CHECK(linger_look(&l, false, false, t0 + 10000u, ACKED, LOST) == LINGER_LOST);
        /* the cloud closed before acknowledging it all: lost, at once */
        l = {t0, 0, false};
        CHECK(linger_look(&l, false, true, t0 + 5u, ACKED, LOST) == LINGER_LOST);
        /* acknowledged: the cloud's own close ends it... */
        l = {t0, 0, false};
        CHECK(linger_look(&l, true, false, t0 + 300u, ACKED, LOST) == LINGER_WAIT);
        CHECK(linger_look(&l, true, true, t0 + 350u, ACKED, LOST) == LINGER_DONE);
        /* ... both in the same look too, */
        l = {t0, 0, false};
        CHECK(linger_look(&l, true, true, t0 + 300u, ACKED, LOST) == LINGER_DONE);
        /* ... or 2 s from the acknowledgement, however late it came */
        l = {t0, 0, false};
        CHECK(linger_look(&l, true, false, t0 + 9900u, ACKED, LOST) == LINGER_WAIT);
        CHECK(linger_look(&l, true, false, t0 + 11899u, ACKED, LOST) == LINGER_WAIT);
        CHECK(linger_look(&l, true, false, t0 + 11900u, ACKED, LOST) == LINGER_DONE);
    }
}

} // namespace

int main()
{
    test_whole_and_fragments();
    test_limit();
    test_refused();
    test_close_reply();
    test_linger();
    test_accept();
    if (failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("ok\n");
    return 0;
}

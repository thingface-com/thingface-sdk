#ifndef DEVUI_8266_WS_H
#define DEVUI_8266_WS_H

/* The way in of the ESP8266 port's client WebSocket (devui_esp8266.cpp, F2): the server's frames in the port's buffer,
 * one item at a time, a message in fragments joined in place (FIN 0, then continuations; F1 T2.5, as the ESP-IDF
 * port joins them), within the same limit as a whole frame. Apart from the port so the PC runs it
 * (tests/arduino/test_ws8266.cpp); nothing here touches the network.
 *
 * The buffer holds, from its start, the fragments joined so far (WsRx.joined bytes), then the frames as they came. A
 * buffer of max_msg + 2 + 125 bytes always has room for what ws_next waits for: a frame of a message (its header and
 * the rest of the message) or a control frame (125 B at most) between two fragments. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace devui8266 {

/* what ws_next found */
enum WsKind : uint8_t {
    WS_NEED = 0, /* nothing whole yet: more bytes */
    WS_MSG,      /* a binary message, whole (p, len) */
    WS_PING,     /* a ping (its payload: p, len) */
    WS_PONG,
    WS_CLOSE, /* a close (code: 1005 when it had none) */
    WS_FAIL,  /* the connection must close with code (why says what came) */
};

/* why a WS_FAIL */
enum WsWhy : uint8_t {
    WSF_MASKED = 1,     /* a frame of the server masked (RFC 6455 §5.1) */
    WSF_LEN64,          /* a 64-bit length: far above any limit here */
    WSF_TOO_LARGE,      /* a message above max_msg, whole or joined */
    WSF_TEXT,           /* a text message: devui.1 is binary only */
    WSF_CONTROL,        /* a control frame fragmented or above 125 B */
    WSF_CONTINUATION,   /* a continuation with no message begun */
    WSF_INTERLEAVED,    /* a new message before the fragmented one ended */
    WSF_OPCODE,         /* a reserved opcode, or RSV bits with no extension */
};

struct WsRx {
    size_t joined; /* the bytes of a fragmented message joined at the buffer's start */
    bool in_msg;   /* a fragmented message began (its first frame came with FIN 0) */
};

struct WsItem {
    uint8_t kind;   /* WsKind */
    uint8_t why;    /* WsWhy, for WS_FAIL */
    uint16_t code;  /* WS_CLOSE: the close code; WS_FAIL: the code to close with */
    const uint8_t *p;
    size_t len;
    size_t at, size; /* the bytes of the buffer this item takes (ws_drop) */
};

/* The next item in buf[0..*blen), the fragments of a message joined in place (the buffer shrinks by their headers). A
 * WS_MSG or a control item stays in the buffer until ws_drop. too_large and bad_frame are the close codes of the
 * port (DEVUI_CODE_TOO_LARGE, DEVUI_CODE_BAD_FRAME), unsupported its code for a text message. */
inline uint8_t ws_next(WsRx *r, uint8_t *buf, size_t *blen, size_t max_msg, uint16_t too_large, uint16_t bad_frame,
                       uint16_t unsupported, WsItem *it)
{
    memset(it, 0, sizeof *it);
    for (;;) {
        size_t s = r->joined; /* the frames start here */
        if (*blen < s + 2u) {
            return it->kind = WS_NEED;
        }
        uint8_t b0 = buf[s], b1 = buf[s + 1u];
        uint8_t op = (uint8_t)(b0 & 0x0Fu);
        bool fin = (b0 & 0x80u) != 0, control = (op & 0x08u) != 0;
        size_t len = b1 & 0x7Fu, hl = 2;
        uint8_t why = 0;
        uint16_t code = bad_frame;
        if ((b1 & 0x80u) != 0) {
            why = WSF_MASKED;
        } else if ((b0 & 0x70u) != 0 || (control && op > 0x0Au) || (!control && op > 0x02u)) {
            why = WSF_OPCODE;
        } else if (len == 127u) {
            why = WSF_LEN64, code = too_large;
        } else if (control && (!fin || len > 125u)) {
            why = WSF_CONTROL;
        } else if (op == 0x01u) {
            why = WSF_TEXT, code = unsupported;
        } else if (op == 0x00u && !r->in_msg) {
            why = WSF_CONTINUATION;
        } else if (op == 0x02u && r->in_msg) {
            why = WSF_INTERLEAVED;
        }
        if (why == 0 && len == 126u) {
            if (*blen < s + 4u) {
                return it->kind = WS_NEED;
            }
            len = (size_t)buf[s + 2u] << 8 | buf[s + 3u];
            hl = 4;
        }
        if (why == 0 && !control && r->joined + len > max_msg) {
            why = WSF_TOO_LARGE, code = too_large;
        }
        if (why != 0) {
            it->why = why;
            it->code = code;
            return it->kind = WS_FAIL;
        }
        if (*blen < s + hl + len) {
            return it->kind = WS_NEED;
        }
        if (control) {
            it->p = buf + s + hl;
            it->len = len;
            it->at = s;
            it->size = hl + len;
            if (op == 0x08u) {
                it->code = (uint16_t)(len >= 2u ? (uint16_t)(buf[s + hl] << 8 | buf[s + hl + 1u]) : 1005u);
                return it->kind = WS_CLOSE;
            }
            return it->kind = op == 0x09u ? WS_PING : WS_PONG;
        }
        /* a frame of a message: its payload goes beside what was joined, over its own header */
        memmove(buf + r->joined, buf + s + hl, *blen - (s + hl));
        *blen -= hl;
        r->joined += len;
        if (!fin) {
            r->in_msg = true;
            continue;
        }
        it->p = buf;
        it->len = r->joined;
        it->at = 0;
        it->size = r->joined;
        r->joined = 0;
        r->in_msg = false;
        return it->kind = WS_MSG;
    }
}

/* The item's bytes out of the buffer, once the port used them. */
inline void ws_drop(uint8_t *buf, size_t *blen, const WsItem *it)
{
    memmove(buf + it->at, buf + it->at + it->size, *blen - (it->at + it->size));
    *blen -= it->size;
}

/* The answer to the server's close (RFC 6455 §5.5.1: an endpoint that receives a close sends one back, typically with
 * the code it received, before it closes the TCP): its payload in out, and its length. A close with no code (1005)
 * is answered with none, and so is one whose code may not go on the wire (§7.4: below 1000, 1004 to 1006, 1015, and
 * from 5000 on; 1016 to 2999 are the IANA's, none assigned yet): echoed, it would be a protocol error of the device. */
inline size_t ws_close_reply(const WsItem *it, uint8_t out[2])
{
    uint16_t c = it->code;
    bool sendable = (c >= 1000u && c <= 1003u) || (c >= 1007u && c <= 1014u) || (c >= 3000u && c <= 4999u);
    if (it->kind != WS_CLOSE || !sendable) {
        return 0;
    }
    out[0] = (uint8_t)(it->code >> 8);
    out[1] = (uint8_t)(it->code & 0xFFu);
    return 2;
}

/* --- the opening's answer (RFC 6455 §4.1, §4.2.2) --------------------------------------------------------------- */

/* What the server's Sec-WebSocket-Accept hashes after the client's key (SHA-1 of key + GUID, then base64) */
constexpr char WS_GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

/* base64 (RFC 4648, with padding) of p[0..n): 4 * ((n + 2) / 3) characters and a NUL in out. No table, so nothing of
 * it sits in the ESP8266's RAM or must be read from its flash a byte at a time. */
inline void ws_b64(const uint8_t *p, size_t n, char *out)
{
    auto c = [](uint32_t v) -> char {
        v &= 63u;
        return (char)(v < 26u ? 'A' + v : v < 52u ? 'a' + (v - 26u) : v < 62u ? '0' + (v - 52u) : v == 62u ? '+' : '/');
    };
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0u) | (i + 2 < n ? p[i + 2] : 0u);
        out[o++] = c(v >> 18);
        out[o++] = c(v >> 12);
        out[o++] = i + 1 < n ? c(v >> 6) : '=';
        out[o++] = i + 2 < n ? c(v) : '=';
    }
    out[o] = '\0';
}

/* Whether the head of the 101 (NUL-terminated, its status line first) carries exactly one Sec-WebSocket-Accept, and
 * it is the expected one (base64 of SHA-1 of the key and WS_GUID): the name in any case, the value as it is, the
 * blanks around it left out. With none, a wrong one or two, the opening is refused, as the ESP-IDF port's
 * esp_websocket_client refuses it: a 101 that does not answer this key is not this upgrade's (a proxy's cache, a
 * server that is not WebSocket). */
inline bool ws_accept_ok(const char *head, const char *expected)
{
    static const char NAME[] = "sec-websocket-accept";
    const size_t nl = sizeof NAME - 1;
    int found = 0;
    bool ok = false;
    for (const char *l = strstr(head, "\r\n"); l != nullptr; l = strstr(l, "\r\n")) {
        l += 2;
        size_t i = 0;
        while (i < nl && (l[i] >= 'A' && l[i] <= 'Z' ? (char)(l[i] + ('a' - 'A')) : l[i]) == NAME[i]) {
            i++;
        }
        if (i < nl) {
            continue;
        }
        const char *v = l + nl;
        while (*v == ' ' || *v == '\t') {
            v++;
        }
        if (*v != ':') {
            continue;
        }
        v++;
        while (*v == ' ' || *v == '\t') {
            v++;
        }
        const char *e = v;
        while (*e != '\0' && *e != '\r' && *e != '\n') {
            e++;
        }
        while (e > v && (e[-1] == ' ' || e[-1] == '\t')) {
            e--;
        }
        found++;
        ok = (size_t)(e - v) == strlen(expected) && memcmp(v, expected, (size_t)(e - v)) == 0;
    }
    return found == 1 && ok;
}

/* The close right after the notice of a factory reset (UNPAIR), in the SDK's own turn: the socket goes only once the
 * cloud's TCP acknowledged all that was sent, and lets the cloud close first (its frames are read and thrown away: a
 * close with bytes not read is a RST). linger_look says, at each turn, whether it may end. */
struct Linger {
    uint32_t since;    /* when the close was asked for (millis) */
    uint32_t acked_at; /* when all of it was acknowledged */
    bool acked;
};

enum LingerEnd : uint8_t {
    LINGER_WAIT = 0,
    LINGER_DONE, /* the cloud has the notice */
    LINGER_LOST, /* it may not have it: the core tells it again at the next connection */
};

/* acked: nothing waits to be sent or acknowledged; peer_closed: the cloud closed its side, or the connection broke.
 * After the acknowledgement the cloud has close_ms to close; without one, the connection is given up after lost_ms. */
inline uint8_t linger_look(Linger *l, bool acked, bool peer_closed, uint32_t now, uint32_t close_ms, uint32_t lost_ms)
{
    if (acked && !l->acked) {
        l->acked = true;
        l->acked_at = now;
    }
    if (l->acked) {
        return peer_closed || now - l->acked_at >= close_ms ? LINGER_DONE : LINGER_WAIT;
    }
    return peer_closed || now - l->since >= lost_ms ? LINGER_LOST : LINGER_WAIT;
}

} // namespace devui8266

#endif /* DEVUI_8266_WS_H */

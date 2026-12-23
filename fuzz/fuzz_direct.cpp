/* libFuzzer target: what comes to the direct channel (spec §13p) of a program on a computer, from both sides: the RTC frames of the
 * cloud, with the page's offer and candidates in them, and the messages of the page's DataChannels. ports/pc/src/direct.cpp is
 * compiled in here, so its insides are at hand: the channel's thread does not run, each step is taken by hand, and no connection
 * is made (the offer goes as far as the library's own reader of it; tests/pc/fuzz_direct.py is the one with connections).
 * After each step the counters must say what the queues hold: one that went wrong ends as memory never given back.
 * Build: cmake -DDEVUI_BUILD_FUZZ=ON with clang and OpenSSL 3; run: ./fuzz_direct corpus/ -max_total_time=600 */

#include "../ports/pc/src/direct.cpp"

#include <cstdlib>

extern "C" bool direct_in_sdk(void)
{
    return false;
}

namespace {

const char SDP[] = "v=0\r\no=- 46117 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\na=group:BUNDLE 0\r\na=msid-semantic: WMS\r\n"
                   "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\nc=IN IP4 0.0.0.0\r\na=candidate:1 1 udp 2113937151 "
                   "0f3c1c4e-1111-2222-3333-444455556666.local 54321 typ host generation 0\r\na=ice-ufrag:Ab1c\r\n"
                   "a=ice-pwd:0123456789abcdefghijklmn\r\na=ice-options:trickle\r\na=fingerprint:sha-256 "
                   "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\r\n"
                   "a=setup:actpass\r\na=mid:0\r\na=sctp-port:5000\r\na=max-message-size:262144\r\n";
const char CAND[] = "candidate:842163049 1 udp 1677729535 203.0.113.9 46154 typ srflx raddr 0.0.0.0 rport 0 generation 0 ufrag Ab1c";

struct In8 {
    const uint8_t *p;
    size_t n;
    uint8_t u8()
    {
        return n != 0 ? (n--, *p++) : 0;
    }
    uint16_t u16()
    {
        uint8_t a = u8();
        return uint16_t(a | u8() << 8);
    }
    Bytes some(size_t want)
    {
        want = std::min(want, n);
        Bytes b(p, p + want);
        p += want;
        n -= want;
        return b;
    }
};

volatile uint8_t sink;

void event(const devui_direct_event_t *e, void *)
{
    for (size_t i = 0; i < e->len; i += 97) {
        sink = uint8_t(sink ^ e->data[i]);
    }
}

/* The text with a few changes of its own, as a page of anybody's would write it. */
string bent(const char *base, In8 &in)
{
    string s = base;
    for (unsigned k = in.u8() & 7; k != 0; k--) {
        size_t at = in.u16() % (s.size() + 1);
        Bytes b = in.some(in.u8() & 31);
        size_t cut = in.u8() & 63;
        s.replace(at, std::min(cut, s.size() - at), string(b.begin(), b.end()));
    }
    return s;
}

void check()
{
    size_t held = 0, in = 0;
    for (auto &x : g.ch) {
        size_t mine = 0;
        for (uint16_t i = 0; i <= DEVUI_DIRECT_STREAMS; i++) {
            Stream &s = i < DEVUI_DIRECT_STREAMS ? x.second->s[i] : x.second->b;
            size_t left = 0;
            for (auto &m : s.q) {
                held += m.data.size();
                left += m.data.size() - m.at;
            }
            if (left != s.queued) {
                abort();
            }
            if (s.in.capacity() > s.in_counted || s.in_counted > DEVUI_DIRECT_MAX) {
                abort(); /* what counts is what is held */
            }
            mine += s.in_counted;
        }
        for (auto &e : g.events) {
            mine += e.e.channel == x.first ? e.mem : 0;
        }
        if (mine != x.second->in) {
            abort();
        }
    }
    for (auto &x : g.ch) {
        in += x.second->in;
    }
    if (held != g.held || g.held > g.k.memory || in > std::max(size_t(2 * DEVUI_DIRECT_MAX), g.k.memory)) {
        abort();
    }
}

void frame_in(In8 &in)
{
    static const uint8_t OPS[] = {DEVUI_RTC_GRANT, DEVUI_RTC_OFFER, DEVUI_RTC_CANDIDATE, DEVUI_RTC_CLOSE, DEVUI_RTC_GRANT, 0, 1, 7};
    uint8_t how = in.u8(), which = in.u8(), wire[DEVUI_RTC_CHANNEL_LEN] = {uint8_t(which % 20)};
    uint16_t session = which >> 6;
    Bytes b;
    if ((how & 0x80) != 0) { /* a frame of nobody's */
        b = in.some(in.u8());
    } else {
        uint8_t op = OPS[how & 7], kind = uint8_t(how >> 3 & 3), can = uint8_t(how >> 5 & 1), t2[2];
        uint16_t x = in.u16();
        tlv(b, DEVUI_TLV_RTC_OP, &op, 1);
        tlv(b, DEVUI_TLV_RTC_CHANNEL, wire, sizeof wire);
        tlv(b, DEVUI_TLV_RTC_KIND, &kind, 1);
        put32(wire, op == DEVUI_RTC_GRANT ? 30 + x % 600u : x); /* wire: only as room for the number */
        memcpy(t2, wire, 2);
        tlv(b, op == DEVUI_RTC_GRANT ? DEVUI_TLV_RTC_LEASE_S : op == DEVUI_RTC_CLOSE ? DEVUI_TLV_REASON : DEVUI_TLV_RTC_ATTEMPT, t2, 2);
        if (op == DEVUI_RTC_GRANT) {
            string ice = bent("[{\"urls\":[\"stun:stun.example:3478\",\"stun:192.0.2.1\"]}]", in);
            tlv(b, DEVUI_TLV_CAN_SEND, &can, 1);
            tlv(b, DEVUI_TLV_RTC_ICE, ice.data(), ice.size());
        } else if (op == DEVUI_RTC_CANDIDATE) {
            string s = bent(CAND, in);
            tlv(b, DEVUI_TLV_RTC_CANDIDATE, s.data(), s.size());
        }
        if ((how & 0x40) != 0 && !b.empty()) {
            size_t at = in.u16() % b.size();
            b[at] = in.u8();
        }
    }
    Tlvs t(b);
    if (t.num(DEVUI_TLV_RTC_OP, 0) != DEVUI_RTC_OFFER) {
        frame(session, b);
        return;
    }
    /* an offer: what offer() does, without the connection */
    int n = 0;
    string sdp = addresses_only(bent(SDP, in), n);
    try {
        rtc::Description d(sdp, rtc::Description::Type::Offer);
        sink = uint8_t(d.generateSdp().size());
    } catch (const std::exception &) {
    }
    for (auto &x : g.ch) {
        unsigned kind = t.num(DEVUI_TLV_RTC_KIND, 0);
        Channel &c = *x.second;
        if (c.wire[0] == which % 20 && (kind == LIVE || (kind == TRANSFERS && c.open))) {
            Conn &k = kind == LIVE ? c.live : c.bulk;
            fell(c, k);
            k = Conn();
            k.serial = g.serial++;
        }
    }
}

void page_in(In8 &in)
{
    uint8_t how = in.u8();
    if (g.ch.empty()) {
        return;
    }
    Channel &c = *std::next(g.ch.begin(), how % 4 % g.ch.size())->second;
    Conn &k = (how & 4) != 0 ? c.bulk : c.live;
    if (k.serial == 0) {
        return; /* no connection, no message */
    }
    uint16_t id = (how & 8) != 0 ? CONTROL : &k == &c.bulk ? 0 : how >> 4;
    Bytes b(8);
    b[0] = (how & 8) != 0 ? how >> 4 : uint8_t(P_DATA);
    b[1] = in.u8();
    put32(b.data() + 4, in.u8() & 15);
    if (id != CONTROL && (b[1] & (F_FIRST | F_REPLY)) == F_FIRST) { /* with F_REPLY, a first piece as it comes; its size, near what comes, or past every limit */
        uint8_t v[4], s = in.u8();
        put32(v, s < 200 ? s : uint32_t(s - 199) << 17);
        b.insert(b.end(), v, v + 4);
    }
    Bytes more = in.some(in.u8());
    b.insert(b.end(), more.begin(), more.end());
    if ((b[1] & 0x80) != 0) {
        b.resize(b.size() + size_t(in.u8()) * 64);
    }
    b.shrink_to_fit(); /* so that AddressSanitizer sees a read past it */
    taken(c, k, id, b.data(), b.size());
}

void program(In8 &in)
{
    static uint8_t zeros[70000];
    uint8_t how = in.u8(), id = in.u8();
    uint32_t n = g.ch.empty() ? 1 : std::next(g.ch.begin(), how % 4 % g.ch.size())->first;
    uint16_t stream = id % 18 == 17 ? uint16_t(DEVUI_DIRECT_BULK) : id % 18;
    size_t len = in.u16();
    devui_direct_info_t i;
    switch (how >> 2 & 7) {
    case 0: (void)devui_direct_send(n, stream, zeros, len, 0); break;
    case 1:
    case 2: (void)devui_direct_reply(n, id & 15u, zeros, len, DEVUI_TEXT); break;
    case 3: (void)devui_direct_limit(n, stream, len * 16, len); break;
    case 4: (void)devui_direct_flush(n, stream, nullptr); break;
    case 5: (void)devui_direct_info(n, stream, &i, sizeof i); break;
    case 6: (void)devui_direct_close(n, id < 128 ? 0 : 4900 + id % 100); break;
    default: { /* the network took what was in the queues, as piece() counts it */
        auto it = g.ch.find(n);
        Stream *s = it != g.ch.end() ? stream_of(*it->second, stream) : nullptr;
        if (s != nullptr && !s->q.empty()) {
            Out &m = s->q.front();
            size_t k = std::min(m.data.size() - m.at, PIECE);
            s->sent += uint32_t(k);
            s->way.emplace_back(s->sent, m.since);
            s->queued -= k;
            m.at += k;
            if (m.at == m.data.size()) {
                g.held -= m.data.size();
                s->q.pop_front();
            }
        }
    }
    }
}

void grant_of(uint8_t which, uint16_t session)
{
    uint8_t op = DEVUI_RTC_GRANT, kind = LIVE, can = 1, lease[2] = {120, 0}, wire[DEVUI_RTC_CHANNEL_LEN] = {which};
    Bytes b;
    tlv(b, DEVUI_TLV_RTC_OP, &op, 1);
    tlv(b, DEVUI_TLV_RTC_CHANNEL, wire, sizeof wire);
    tlv(b, DEVUI_TLV_RTC_KIND, &kind, 1);
    tlv(b, DEVUI_TLV_RTC_LEASE_S, lease, 2);
    tlv(b, DEVUI_TLV_CAN_SEND, &can, 1);
    frame(session, b);
}

/* A connection as it is once both hellos arrived: what a run rarely gets to alone, for the pong brings the clock of now. */
void opened(Channel &c, Conn &k)
{
    const uint8_t hello[] = {P_HELLO, 0, 0, 0, 0, 0, 0, 0, 1};
    Bytes pong(16);
    pong[0] = P_PONG;
    put32(pong.data() + 8, uint32_t(now_ms()));
    put32(pong.data() + 12, uint32_t(uint64_t(now_ms()) >> 32));
    k.serial = g.serial++;
    taken(c, k, CONTROL, hello, sizeof hello);
    taken(c, k, CONTROL, pong.data(), pong.size());
}

/* What run() does of its own, with the clock wherever it is. */
void turn(uint8_t how)
{
    std::deque<Todo> todo;
    todo.swap(g.todo);
    for (auto &x : todo) {
        x.f();
    }
    for (auto &x : g.ch) {
        pump(*x.second);
        if ((how & 1) != 0) {
            x.second->live.ack_at = x.second->bulk.ack_at = x.second->live.ping_at = x.second->bulk.ping_at = 0;
        }
        clock_step(*x.second, now_ms());
    }
    if ((how & 2) != 0 && !g.ch.empty()) {
        end(g.ch.begin()->first, LEASE_OVER, true);
    }
    rooms();
    g.frames.clear();
    g.gone.clear();
    g.logs.clear();
    std::deque<Event> events = std::move(g.events);
    g.events.clear();
    for (auto &e : events) {
        size_t n = e.mem;
        give(e);
        auto it = g.ch.find(e.e.channel);
        if (it != g.ch.end()) {
            it->second->in -= n;
        }
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    In8 in{data, size};
    uint8_t first = in.u8();
    g.on = g.taking = true;
    g.k.memory = (first & 1) != 0 ? 1u << 20 : 24u << 20;
    g.k.reader_data = (first & 2) != 0;
    cb_fn = event;
    g.held = 0;
    g.ended.clear();
    g.next = g.serial = 1;
    for (uint16_t i = 0; i < 3; i++) {
        g.sessions[i] = {uint8_t(1 + i), 1};
    }
    for (uint8_t i = 0; i < (first >> 2 & 3); i++) { /* none, for a run to make its own; or up to three open ones */
        grant_of(i, i);
        Channel &c = *g.ch.at(i + 1u);
        opened(c, c.live);
        opened(c, c.bulk);
    }
    while (in.n != 0) {
        switch (in.u8() & 7) {
        case 0:
        case 1: frame_in(in); break;
        case 2:
        case 3:
        case 4: page_in(in); break;
        case 5:
        case 6: program(in); break;
        default: {
            uint8_t how = in.u8();
            if ((how & 0x18) == 0x18 && !g.ch.empty()) { /* a connection came back */
                Channel &c = *g.ch.begin()->second;
                Conn &k = (how & 4) != 0 ? c.bulk : c.live;
                fell(c, k);
                k = Conn();
                opened(c, k);
            }
            turn(how);
        }
        }
        check();
    }
    while (!g.ch.empty()) {
        end(g.ch.begin()->first, STOPPED, true);
    }
    check();
    turn(0);
    if (g.held != 0) {
        abort();
    }
    g.todo.clear();
    g.sessions.clear();
    if (size < 200) { /* the program's own configuration, by the same bytes */
        (void)direct_address_ok(string(reinterpret_cast<const char *>(data), size).c_str(), uint16_t(first));
    }
    return 0;
}

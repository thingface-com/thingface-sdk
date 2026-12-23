#include "direct.h"

extern "C" {
#include "devui/devui_proto.h"
}
#include "devui.h"

#include <rtc/rtc.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using std::string;
using Bytes = std::vector<uint8_t>;

namespace {

constexpr size_t PIECE = 16384 - 8;      /* the bytes of a piece, after its head (§13p.6) */
constexpr uint16_t CONTROL = 100;        /* the control's DataChannel */
constexpr size_t WINDOW_MIN = 64 * 1024; /* on the way with no confirmation: at least this */
constexpr size_t WINDOW_MAX = 8u << 20;
constexpr int64_t WINDOW_MS = 300;       /* and what the rate measured takes in this long */
constexpr int64_t REOPEN_MS = 30000;     /* the live connection fell: how long the page has to come back */
constexpr int64_t ACK_MS = 50;
constexpr int64_t PING_MS = 2000;
constexpr int64_t LINGER_MS = 1000, LAST_MS = 150; /* a connection closing: how long what it holds may still go, and after it */
constexpr int64_t ENDED_MS = 180000;                /* a channel the program closed: how long a page may still ask for it */
constexpr size_t RAW_MAX = 16u << 20;               /* what one connection brings while a callback runs; a page of ours: 8 MB */
constexpr int CANDIDATES_MAX = 64;
constexpr size_t ASKED_MAX = 2 * DEVUI_DIRECT_REQUESTS; /* the page keeps to 16; the cancel that made room for one may come after it */
constexpr size_t CHANNELS_MAX = 16;
constexpr uint8_t LIVE = 1, TRANSFERS = 2;
constexpr uint16_t LEASE_OVER = 4408, NETWORK = 1006, STOPPED = 1001;

enum : uint8_t { P_HELLO = 0, P_DATA = 1, P_CANCEL = 2, P_PATH = 3, P_BYE = 4, P_PING = 5, P_PONG = 6, P_RX = 7 };
constexpr uint8_t F_MORE = 0x01, F_FIRST = 0x02, F_TEXT = 0x04, F_REQUEST = 0x20, F_REPLY = 0x40;

int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = uint8_t(v >> (8 * i));
    }
}

uint32_t get32(const uint8_t *p)
{
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

rtc::binary head(uint8_t type, uint8_t flags, uint32_t id, size_t room)
{
    rtc::binary b;
    b.reserve(8 + room);
    b.resize(8);
    auto *p = reinterpret_cast<uint8_t *>(b.data());
    p[0] = type;
    p[1] = flags;
    p[2] = p[3] = 0;
    put32(p + 4, id);
    return b;
}

void add(rtc::binary &b, const void *p, size_t n)
{
    auto *q = static_cast<const std::byte *>(p);
    b.insert(b.end(), q, q + n);
}

struct Out { /* a message on its way */
    Bytes data;
    uint8_t flags;
    uint32_t id;
    size_t at = 0;
    int64_t since;
};

struct Stream {
    std::deque<Out> q;
    size_t queued = 0; /* the bytes of q not handed yet */
    size_t max = DEVUI_DIRECT_MAX, low = DEVUI_DIRECT_MAX / 2;
    size_t want = 0; /* the size a send was refused with: a ROOM is owed */
    uint32_t next_id = 1;
    /* what went and was not confirmed: the running count of bytes at the end of each piece, and since when it waits */
    uint32_t sent = 0, acked = 0;
    std::deque<std::pair<uint32_t, int64_t>> way;
    /* what comes; the memory it takes, that grows with the pieces, counts in Channel.in */
    Bytes in;
    size_t in_total = 0, in_counted = 0;
    uint32_t in_id = 0, got = 0, got_told = 0;
    bool in_open = false;
    uint8_t in_flags = 0;
};

struct Conn { /* one WebRTC connection of a channel */
    std::shared_ptr<rtc::PeerConnection> pc;
    std::map<uint16_t, std::shared_ptr<rtc::DataChannel>> dc;
    uint16_t attempt = 0;
    uint32_t serial = 0; /* the callbacks of a connection that went name another one */
    /* hello: the page's came. up: it answered a ping, sent after our own hello, so it has that one: only then data goes, or a hello
     * lost on the way would arrive after the data, which goes by another stream (§13p.6) */
    bool up = false, hello = false, full = false;
    int cands = 0;
    size_t rate_bytes = 0;
    int64_t rate_from = 0, ack_at = 0, ping_at = 0, acked_at = 0;
    double gap = 0; /* ms between the page's confirmations while the window is full */
    double rate = 0; /* bytes a ms */
    int rtt = -1;
    size_t turn = 1;
};

struct Channel {
    uint32_t number = 0;
    std::array<uint8_t, DEVUI_RTC_CHANNEL_LEN> wire{};
    uint16_t session = 0;
    uint8_t role = 0, kind = 0, path = DEVUI_DIRECT_PATH_UNKNOWN;
    bool can_send = false, open = false, was_open = false;
    int64_t lease = 0, down_since = 0;
    std::vector<string> stun;
    Conn live, bulk;
    Stream s[DEVUI_DIRECT_STREAMS], b;
    std::set<uint32_t> asked; /* the requests of the page with no answer yet */
    std::deque<uint32_t> cancelled; /* given up before the last piece of them came: the cancel goes by another stream */
    size_t in = 0; /* the memory of what came, or is coming, and the program did not take yet */
};

struct Event {
    devui_direct_event_t e{};
    Bytes data;
    size_t mem = 0; /* what it counts in Channel.in */
};

struct Dying { /* closed by us, with its BYE on the way */
    std::shared_ptr<rtc::PeerConnection> pc;
    std::map<uint16_t, std::shared_ptr<rtc::DataChannel>> dc;
    int64_t since, empty_at;
};

struct Raw { /* what a connection brought and the thread did not see yet */
    std::atomic<size_t> bytes{0};
    std::atomic<bool> over{false};
};

struct Todo {
    std::function<void()> f;
    uint32_t channel; /* whose it is, to close it when it fails; 0: nobody's */
};

/* Two locks. mu: the channels, held also while the library is called. tm: only what the thread has to do, and with it held nothing
 * else is locked nor called. The library's callbacks run with locks of its own held, which it also takes when called: they touch tm
 * alone, never mu, or the two would wait for each other. */
struct State {
    std::mutex mu, tm;
    std::condition_variable cv; /* of tm */
    bool taking = false;        /* of tm */
    std::deque<Todo> todo;      /* of tm; each runs in the channel's thread, with mu held */
    bool on = false, stop = false, quit = false;
    direct_config_t k{};
    string address;
    std::thread th;
    std::thread::id id;
    std::map<uint32_t, std::unique_ptr<Channel>> ch;
    std::map<uint16_t, std::pair<uint8_t, uint8_t>> sessions; /* role and kind */
    std::deque<Event> events;
    std::vector<std::shared_ptr<rtc::PeerConnection>> gone; /* closed out of mu: closing waits for its callbacks */
    std::vector<Dying> dying;
    std::vector<std::pair<uint16_t, Bytes>> frames;
    std::vector<std::pair<int, string>> logs; /* given to the program out of mu, as its events */
    std::map<string, std::pair<uint16_t, int64_t>> ended;
    uint32_t next = 1, serial = 1;
    size_t held = 0; /* the queues of what goes */
};
/* never destroyed: a program may end (return of main, exit) with the channel's thread still running, and a static object would be
 * taken from under it */
State &g = *new State;

/* the callback, as devui_on_message: with it changed, the old one is not running (nor from inside itself) */
std::mutex &cb_mu = *new std::mutex;
std::condition_variable &cb_cv = *new std::condition_variable;
void (*cb_fn)(const devui_direct_event_t *, void *);
void *cb_ctx;
bool cb_in;

void say(int level, const string &s)
{
    g.logs.emplace_back(level, s);
}

void later(std::function<void()> f, uint32_t channel = 0)
{
    {
        std::lock_guard<std::mutex> l(g.tm);
        if (!g.taking) {
            return;
        }
        g.todo.push_back({std::move(f), channel});
    }
    g.cv.notify_one();
}

void poke() /* the thread looks at the queues */
{
    later([] {});
}

/* --- to the cloud --------------------------------------------------------------------------------------------------- */

void tlv(Bytes &o, uint8_t t, const void *p, size_t n)
{
    auto *q = static_cast<const uint8_t *>(p);
    o.push_back(t);
    o.push_back(uint8_t(n));
    o.push_back(uint8_t(n >> 8));
    o.insert(o.end(), q, q + n);
}

Bytes frame_of(const Channel &c, uint8_t op, uint8_t kind)
{
    Bytes o;
    tlv(o, DEVUI_TLV_RTC_OP, &op, 1);
    tlv(o, DEVUI_TLV_RTC_CHANNEL, c.wire.data(), c.wire.size());
    if (kind != 0) {
        tlv(o, DEVUI_TLV_RTC_KIND, &kind, 1);
    }
    return o;
}

void with_text(const Channel &c, uint8_t op, uint8_t kind, uint16_t attempt, uint8_t t, const string &text)
{
    uint8_t a[2] = {uint8_t(attempt), uint8_t(attempt >> 8)};
    Bytes o = frame_of(c, op, kind);
    tlv(o, DEVUI_TLV_RTC_ATTEMPT, a, 2);
    tlv(o, t, text.data(), text.size());
    g.frames.emplace_back(c.session, std::move(o));
}

/* --- the program's events ------------------------------------------------------------------------------------------- */

void tell(const Channel &c, devui_direct_type_t type, uint16_t stream = 0, uint16_t reason = 0, bool reopened = false)
{
    Event v;
    v.e.type = type;
    v.e.channel = c.number;
    v.e.session = c.session;
    v.e.role = c.role;
    v.e.session_kind = c.kind;
    v.e.stream = stream;
    v.e.reason = reason;
    v.e.reopened = reopened;
    g.events.push_back(std::move(v));
}

/* --- the queues ----------------------------------------------------------------------------------------------------- */

Stream *stream_of(Channel &c, uint16_t n)
{
    return n == DEVUI_DIRECT_BULK ? &c.b : n < DEVUI_DIRECT_STREAMS ? &c.s[n] : nullptr;
}

bool fits(const Stream &s, size_t n)
{
    return s.queued + n <= s.max && g.held + n <= g.k.memory;
}

/* What was coming in a stream is no more. */
void forget_in(Channel &c, Stream &s)
{
    c.in -= s.in_counted;
    s.in_counted = 0;
    s.in = Bytes();
    s.in_open = false;
}

void empty(Channel &c, Stream &s)
{
    for (auto &m : s.q) {
        g.held -= m.data.size();
    }
    s.q.clear();
    s.queued = 0;
    s.way.clear();
    s.sent = s.acked = s.got = s.got_told = 0;
    forget_in(c, s);
}

void rooms()
{
    for (auto &x : g.ch) {
        Channel &c = *x.second;
        for (uint16_t i = 0; i <= DEVUI_DIRECT_STREAMS; i++) {
            Stream &s = i < DEVUI_DIRECT_STREAMS ? c.s[i] : c.b;
            if (s.want != 0 && s.queued <= s.low && fits(s, s.want)) {
                s.want = 0;
                tell(c, DEVUI_DIRECT_ROOM, i < DEVUI_DIRECT_STREAMS ? i : uint16_t(DEVUI_DIRECT_BULK));
            }
        }
    }
}

size_t on_way(const Stream &s)
{
    return uint32_t(s.sent - s.acked);
}

bool put(Conn &k, uint16_t id, rtc::binary &&b)
{
    auto it = k.dc.find(id);
    if (it == k.dc.end() || !it->second->isOpen()) {
        return false;
    }
    try {
        if (it->second->bufferedAmount() > (id == CONTROL ? 64 * 1024 : WINDOW_MAX)) {
            return false; /* it confirms what it does not take: no page of ours */
        }
        it->second->send(std::move(b));
        return true;
    } catch (const std::exception &) {
        return false; /* it is closing: its state comes */
    }
}

/* One piece of a stream to its connection. */
bool piece(Conn &k, uint16_t id, Stream &s)
{
    Out &m = s.q.front();
    bool first = m.at == 0;
    size_t n = std::min(m.data.size() - m.at, first ? PIECE - 4 : PIECE);
    bool last = m.at + n == m.data.size();
    rtc::binary b = head(P_DATA, uint8_t(m.flags | (first ? F_FIRST : 0) | (last ? 0 : F_MORE)), m.id, n + 4);
    if (first) {
        uint8_t t[4];
        put32(t, uint32_t(m.data.size()));
        add(b, t, 4);
    }
    add(b, m.data.data() + m.at, n);
    if (!put(k, id, std::move(b))) {
        return false;
    }
    s.sent += uint32_t(n);
    if (n != 0) { /* an empty one is never confirmed: nothing waits for it */
        s.way.emplace_back(s.sent, m.since);
    }
    s.queued -= n;
    m.at += n;
    if (last) {
        g.held -= m.data.size();
        s.q.pop_front();
    }
    return true;
}

size_t window(const Conn &k)
{
    /* and two rounds of its confirmations: over a long way, or to a tab in the background, the minimum alone would never grow */
    double ms = std::max(double(WINDOW_MS) + 2.0 * std::max(k.rtt, 0), 2.0 * std::min(k.gap, 2000.0));
    return std::min(WINDOW_MAX, std::max(WINDOW_MIN, size_t(k.rate * ms)));
}

/* What the network takes now, a piece of each stream in turn; the stream 0 before all. */
void pump(Channel &c)
{
    if (c.open && c.live.up) {
        size_t way = 0;
        for (auto &s : c.s) {
            way += on_way(s);
        }
        while (!c.s[0].q.empty() && way < window(c.live) + WINDOW_MIN && piece(c.live, 0, c.s[0])) {
            way += PIECE; /* the commands have a little more room than the others */
        }
        for (size_t idle = 0; idle < DEVUI_DIRECT_STREAMS && way < window(c.live);) {
            uint16_t i = uint16_t(c.live.turn);
            c.live.turn = c.live.turn % (DEVUI_DIRECT_STREAMS - 1) + 1;
            if (c.s[i].q.empty() || !piece(c.live, i, c.s[i])) {
                idle++;
            } else {
                idle = 0;
                way += PIECE;
            }
        }
        c.live.full = way >= window(c.live);
    }
    c.bulk.full = on_way(c.b) >= window(c.bulk);
    while (c.bulk.up && !c.b.q.empty() && on_way(c.b) < window(c.bulk) && piece(c.bulk, 0, c.b)) {
    }
}

/* --- the connections ------------------------------------------------------------------------------------------------ */

void drop(Conn &k, bool last_words = false)
{
    k.serial = 0;
    if (last_words && k.pc != nullptr) {
        g.dying.push_back({std::move(k.pc), std::move(k.dc), now_ms(), 0});
        k.pc = nullptr;
    }
    k.dc.clear();
    if (k.pc != nullptr) {
        g.gone.push_back(std::move(k.pc));
        k.pc = nullptr;
    }
    k.up = k.hello = false;
}

void drop_bulk(Channel &c)
{
    drop(c.bulk);
    empty(c, c.b);
    c.asked.clear();
    c.cancelled.clear();
}

/* What a channel brought and the program was not told yet. Only of one that closes for the memory it takes: of any other, what came
 * before the end is the program's. */
void shed(const Channel &c)
{
    g.events.erase(std::remove_if(g.events.begin(), g.events.end(),
                                  [&](const Event &v) { return v.e.channel == c.number && v.e.type == DEVUI_DIRECT_MESSAGE; }),
                   g.events.end());
}

/* The end of a channel; to_cloud: the other side does not know yet. */
void end(uint32_t number, uint16_t reason, bool to_cloud)
{
    auto it = g.ch.find(number);
    if (it == g.ch.end()) {
        return;
    }
    Channel &c = *it->second;
    if (to_cloud) {
        uint8_t v[2] = {uint8_t(reason), uint8_t(reason >> 8)};
        rtc::binary bye = head(P_BYE, 0, 0, 2);
        Bytes o = frame_of(c, DEVUI_RTC_CLOSE, 0);
        tlv(o, DEVUI_TLV_REASON, v, 2);
        g.frames.emplace_back(c.session, std::move(o));
        add(bye, v, 2);
        (void)put(c.live, CONTROL, std::move(bye));
        if (reason != LEASE_OVER && reason != NETWORK && reason != STOPPED) {
            /* the page that heard neither of the two, and asks for the channel again, is told */
            g.ended[string(reinterpret_cast<const char *>(c.wire.data()), c.wire.size())] = {reason, now_ms() + ENDED_MS};
        }
    }
    drop(c.live, to_cloud);
    drop_bulk(c);
    for (auto &s : c.s) {
        empty(c, s);
    }
    if (to_cloud && reason == DEVUI_CODE_TOO_LARGE) {
        shed(c);
    }
    if (c.was_open) {
        tell(c, DEVUI_DIRECT_CLOSE, 0, reason);
    }
    g.ch.erase(it);
}

void taken(Channel &c, Conn &k, uint16_t id, const uint8_t *p, size_t n);

Conn *conn_of(uint32_t number, uint32_t serial, Channel **c)
{
    auto it = g.ch.find(number);
    if (it == g.ch.end() || serial == 0) {
        return nullptr;
    }
    *c = it->second.get();
    return (*c)->live.serial == serial ? &(*c)->live : (*c)->bulk.serial == serial ? &(*c)->bulk : nullptr;
}

void fell(Channel &c, Conn &k)
{
    if (&k == &c.bulk) {
        drop_bulk(c);
        return;
    }
    drop(k);
    c.open = false;
    c.down_since = now_ms();
}

/* The addresses the program says it is reached by, besides the machine's own. After the answer: before it a browser takes none. */
void addresses(Channel &c, uint8_t kind, uint16_t attempt)
{
    for (size_t at = 0, n = 0; at < g.address.size(); n++) {
        size_t e = std::min(g.address.find(',', at), g.address.size());
        string a = g.address.substr(at, e - at), host = a, port = std::to_string(g.k.port);
        size_t colon = a.rfind(':'), shut = a.rfind(']');
        at = e + 1;
        if (shut != string::npos) {
            host = a.substr(1, shut - 1);
            if (colon != string::npos && colon > shut) {
                port = a.substr(colon + 1);
            }
        } else if (colon != string::npos && a.find(':') == colon) {
            host = a.substr(0, colon);
            port = a.substr(colon + 1);
        }
        with_text(c, DEVUI_RTC_CANDIDATE, kind, attempt, DEVUI_TLV_RTC_CANDIDATE,
                  "candidate:" + std::to_string(900 + n) + " 1 UDP 2114977791 " + host + " " + port + " typ host");
    }
}

/* A candidate with an IP, or the browser's own .local name: for any other name the library would ask the DNS, in a thread each, for
 * whatever the page wrote. */
bool plain(const string &candidate)
{
    size_t at = 0, e = 0;
    for (int i = 0; i < 5; i++) {
        at = i == 0 ? 0 : candidate.find_first_not_of(' ', e);
        e = at == string::npos ? string::npos : candidate.find(' ', at);
        if (e == string::npos) {
            return false;
        }
    }
    string a = candidate.substr(at, e - at);
    return a.find_first_not_of("0123456789abcdefABCDEF.:") == string::npos ||
           (a.size() > 6 && a.size() <= 64 && a.compare(a.size() - 6, 6, ".local") == 0);
}

string addresses_only(const string &sdp, int &n);

/* The library's complaint quotes the page's text, addresses and all: it goes to no log (§13p.2). */
rtc::Description read_offer(const string &sdp, int &n)
{
    try {
        return rtc::Description(addresses_only(sdp, n), rtc::Description::Type::Offer);
    } catch (const std::exception &) {
        throw std::invalid_argument("o SDP da página não se lê");
    }
}

string addresses_only(const string &sdp, int &n)
{
    string o;
    for (size_t at = 0; at < sdp.size();) {
        size_t e = std::min(sdp.find('\n', at), sdp.size() - 1) + 1;
        string l = sdp.substr(at, e - at);
        at = e;
        if (l.compare(0, 12, "a=candidate:") != 0 || (plain(l.substr(2)) && n++ < CANDIDATES_MAX)) {
            o += l;
        }
    }
    return o;
}

void offer(Channel &c, uint8_t kind, uint16_t attempt, const string &sdp)
{
    Conn &k = kind == LIVE ? c.live : c.bulk;
    uint32_t number = c.number, serial = g.serial++;
    rtc::Configuration cfg;
    if (serial == 0) {
        serial = g.serial++;
    }
    fell(c, k);
    k = Conn();
    k.attempt = attempt;
    k.serial = serial;
    cfg.disableAutoNegotiation = true;
    if (g.k.port != 0) {
        cfg.enableIceUdpMux = true;
        cfg.portRangeBegin = cfg.portRangeEnd = g.k.port;
    }
    try {
        for (auto &u : c.stun) {
            cfg.iceServers.emplace_back(u);
        }
        auto pc = std::make_shared<rtc::PeerConnection>(cfg);
        k.pc = pc;
        pc->onLocalDescription([number, serial, kind, attempt](rtc::Description d) {
            string s = d.generateSdp();
            later([=] {
                Channel *c2;
                if (conn_of(number, serial, &c2) != nullptr) {
                    with_text(*c2, DEVUI_RTC_ANSWER, kind, attempt, DEVUI_TLV_RTC_SDP, s);
                    addresses(*c2, kind, attempt);
                }
            });
        });
        pc->onLocalCandidate([number, serial, kind, attempt](rtc::Candidate d) {
            string s = d.candidate();
            later([=] {
                Channel *c2;
                if (conn_of(number, serial, &c2) != nullptr) {
                    with_text(*c2, DEVUI_RTC_CANDIDATE, kind, attempt, DEVUI_TLV_RTC_CANDIDATE, s);
                }
            });
        });
        pc->onStateChange([number, serial](rtc::PeerConnection::State st) {
            if (st == rtc::PeerConnection::State::Failed || st == rtc::PeerConnection::State::Closed ||
                st == rtc::PeerConnection::State::Disconnected) {
                later([=] {
                    Channel *c2;
                    Conn *k2 = conn_of(number, serial, &c2);
                    if (k2 != nullptr) {
                        fell(*c2, *k2);
                    }
                });
            }
        });
        pc->setRemoteDescription(read_offer(sdp, k.cands));
        auto raw = std::make_shared<Raw>();
        for (uint16_t i = 0; i <= DEVUI_DIRECT_STREAMS; i++) {
            uint16_t id = i == DEVUI_DIRECT_STREAMS ? CONTROL : i;
            if (kind == TRANSFERS && i != 0 && id != CONTROL) {
                continue;
            }
            rtc::DataChannelInit in;
            in.negotiated = true;
            in.id = id;
            in.protocol = "devui.1";
            auto d = pc->createDataChannel("devui.1", in);
            d->onMessage([number, serial, id, raw](rtc::message_variant m) {
                if (auto *b = std::get_if<rtc::binary>(&m)) {
                    auto p = std::make_shared<rtc::binary>(std::move(*b));
                    size_t n = p->size() + 256;
                    if (raw->over) {
                        return;
                    }
                    if (raw->bytes.fetch_add(n) + n > RAW_MAX) { /* a page of ours waits for the confirmations */
                        raw->over = true;
                        later([=] { end(number, DEVUI_CODE_TOO_LARGE, true); });
                        return;
                    }
                    later(
                        [=] {
                            raw->bytes -= n;
                            Channel *c2;
                            Conn *k2 = conn_of(number, serial, &c2);
                            if (k2 != nullptr && p->size() >= 8) {
                                taken(*c2, *k2, id, reinterpret_cast<const uint8_t *>(p->data()), p->size());
                            }
                        },
                        number);
                }
            });
            d->onClosed([number, serial] { /* also one alone: a connection with a stream less is no use */
                later([=] {
                    Channel *c2;
                    Conn *k2 = conn_of(number, serial, &c2);
                    if (k2 != nullptr) {
                        fell(*c2, *k2);
                    }
                });
            });
            d->onError([](string) {}); /* with none it keeps the text, and races for it when closing; the state tells the fall */
            if (id == CONTROL) {
                d->onOpen([number, serial] {
                    later([=] {
                        Channel *c2;
                        Conn *k2 = conn_of(number, serial, &c2);
                        if (k2 != nullptr) {
                            uint8_t v = 1;
                            rtc::binary b = head(P_HELLO, 0, 0, 1);
                            add(b, &v, 1);
                            (void)put(*k2, CONTROL, std::move(b));
                        }
                    });
                });
            }
            k.dc[id] = d;
        }
        pc->setLocalDescription(rtc::Description::Type::Answer);
    } catch (const std::exception &e) {
        say(DEVUI_LOG_LEVEL_WARN, string("canal direto: a oferta não foi aceita: ") + e.what());
        uint8_t v[2] = {uint8_t(NETWORK), uint8_t(NETWORK >> 8)};
        Bytes o = frame_of(c, DEVUI_RTC_CLOSE, kind); /* that connection only: the page tries another */
        tlv(o, DEVUI_TLV_REASON, v, 2);
        g.frames.emplace_back(c.session, std::move(o));
        fell(c, k);
    }
}

/* --- what the page sends -------------------------------------------------------------------------------------------- */

/* The memory of what the pages sent and the program did not take: of n more bytes in c, it has room. All of the channels together have
 * as much as what goes, and two whole messages at least. Past that, the channel that holds the most closes, not the one that asks:
 * waiting would never end, with every message half way. False: this one closes. */
bool room_in(Channel &c, size_t n)
{
    size_t max = std::max(size_t(2 * DEVUI_DIRECT_MAX), g.k.memory);
    for (;;) {
        size_t all = 0;
        Channel *most = &c;
        for (auto &x : g.ch) {
            all += x.second->in;
            most = x.second->in > most->in ? x.second.get() : most;
        }
        if (all + n <= max) {
            return true;
        }
        if (most == &c) {
            return false;
        }
        say(DEVUI_LOG_LEVEL_WARN, "canal direto: a página que mais ocupa a memória foi fechada");
        end(most->number, DEVUI_CODE_TOO_LARGE, true);
    }
}

/* The message of a stream grows with what came, half as much again at a time: the size a page tells takes nothing. */
bool grow_in(Channel &c, Stream &s, size_t need)
{
    size_t cap = s.in_counted;
    if (need <= cap) {
        return true;
    }
    cap = std::min(s.in_total, std::max({need, cap + cap / 2, size_t(64 * 1024)}));
    if (!room_in(c, cap - s.in_counted)) {
        return false;
    }
    s.in.reserve(cap);
    c.in += cap - s.in_counted;
    s.in_counted = cap;
    return true;
}

void data(Channel &c, Conn &k, uint16_t id, uint8_t flags, uint32_t mid, const uint8_t *p, size_t n)
{
    Stream &s = &k == &c.bulk ? c.b : c.s[id];
    uint16_t stream = &k == &c.bulk ? uint16_t(DEVUI_DIRECT_BULK) : id;
    s.got += uint32_t(n - ((flags & F_FIRST) != 0 && n >= 4 ? 4 : 0));
    if (!c.can_send) {
        return; /* a reader, of a program that did not ask for what they send */
    }
    if ((flags & F_FIRST) != 0) {
        size_t total = n >= 4 ? get32(p) : DEVUI_DIRECT_MAX + 1;
        forget_in(c, s);
        if (total > DEVUI_DIRECT_MAX) {
            say(DEVUI_LOG_LEVEL_WARN, "canal direto: mensagem da página acima do limite: fechado");
            end(c.number, DEVUI_CODE_TOO_LARGE, true);
            return;
        }
        s.in_open = true;
        s.in_total = total;
        s.in_id = mid;
        s.in_flags = flags;
        p += 4;
        n -= 4;
    }
    if (!s.in_open || mid != s.in_id || s.in.size() + n > s.in_total) {
        forget_in(c, s);
        return;
    }
    if (!grow_in(c, s, s.in.size() + n)) {
        say(DEVUI_LOG_LEVEL_WARN, "canal direto: a página passou da memória: fechado");
        end(c.number, DEVUI_CODE_TOO_LARGE, true);
        return;
    }
    s.in.insert(s.in.end(), p, p + n);
    if ((flags & F_MORE) != 0) {
        return;
    }
    s.in_open = false;
    if (s.in.size() != s.in_total) {
        forget_in(c, s);
        return;
    }
    if ((s.in_flags & F_REQUEST) != 0) {
        auto gave_up = std::find(c.cancelled.begin(), c.cancelled.end(), mid);
        if (gave_up != c.cancelled.end()) {
            c.cancelled.erase(gave_up);
            forget_in(c, s);
            return;
        }
        if (stream != DEVUI_DIRECT_BULK || mid == 0 || c.asked.size() >= ASKED_MAX || !c.asked.insert(mid).second) {
            forget_in(c, s);
            return;
        }
    }
    Event v;
    v.e.type = DEVUI_DIRECT_MESSAGE;
    v.e.channel = c.number;
    v.e.session = c.session;
    v.e.role = c.role;
    v.e.session_kind = c.kind;
    v.e.stream = stream;
    v.e.flags = uint8_t(((s.in_flags & F_TEXT) != 0 ? DEVUI_TEXT : 0) | ((s.in_flags & F_REQUEST) != 0 ? DEVUI_REQUEST : 0));
    v.e.id = (s.in_flags & F_REQUEST) != 0 ? mid : 0;
    v.data = std::move(s.in);
    v.mem = s.in_counted;
    s.in = Bytes();
    s.in_counted = 0;
    g.events.push_back(std::move(v)); /* its bytes stay in Channel.in until the callback returned */
}

/* What the other side confirms: n x (stream u8, its count of bytes u32). */
void confirmed(Channel &c, Conn &k, const uint8_t *p, size_t n)
{
    int64_t now = now_ms();
    if (k.full && k.acked_at != 0) {
        k.gap = k.gap == 0 ? double(now - k.acked_at) : k.gap * 0.7 + double(now - k.acked_at) * 0.3;
    }
    k.acked_at = now;
    for (; n >= 5; p += 5, n -= 5) {
        Stream *s = &k == &c.bulk ? (p[0] == 0 ? &c.b : nullptr) : stream_of(c, p[0]);
        uint32_t v = get32(p + 1);
        if (s == nullptr || uint32_t(v - s->acked) > on_way(*s)) {
            continue; /* an old one, or of nothing sent */
        }
        k.rate_bytes += uint32_t(v - s->acked);
        s->acked = v;
        while (!s->way.empty() && int32_t(s->way.front().first - v) <= 0) {
            s->way.pop_front();
        }
    }
    if (k.rate_from == 0) {
        k.rate_from = now;
        k.rate_bytes = 0;
    } else if (now - k.rate_from >= 200) {
        double r = double(k.rate_bytes) / double(now - k.rate_from);
        /* up at once: less than the network takes is what was sent; down slowly */
        k.rate = r > k.rate ? r : k.rate * 0.8 + r * 0.2;
        k.rate_from = now;
        k.rate_bytes = 0;
    }
}

/* Both hellos arrived, here and there: data goes from now on. */
void ready(Channel &c, Conn &k)
{
    if (k.up) {
        return;
    }
    k.up = true;
    if (&k == &c.live) {
        bool again = c.was_open;
        c.open = c.was_open = true;
        c.down_since = 0;
        tell(c, DEVUI_DIRECT_OPEN, 0, 0, again);
    }
}

void ping(Conn &k, int64_t now)
{
    uint8_t v[8];
    rtc::binary b = head(P_PING, 0, 0, 8);
    put32(v, uint32_t(now));
    put32(v + 4, uint32_t(uint64_t(now) >> 32));
    add(b, v, 8);
    (void)put(k, CONTROL, std::move(b));
    k.ping_at = now + PING_MS;
}

void taken(Channel &c, Conn &k, uint16_t id, const uint8_t *p, size_t n)
{
    uint8_t type = p[0], flags = p[1];
    uint32_t mid = get32(p + 4);
    p += 8;
    n -= 8;
    if (id != CONTROL) {
        if (type == P_DATA && k.hello) {
            ready(c, k); /* it only sends once it knows of our hello */
            data(c, k, id, flags, mid, p, n);
        }
        return;
    }
    switch (type) {
    case P_HELLO:
        if (n < 1 || p[0] < 1 || k.hello) {
            return;
        }
        k.hello = true;
        if (&k == &c.live) {
            for (auto &s : c.s) { /* what was on its way went with the connection before */
                empty(c, s);
            }
        }
        ping(k, now_ms());
        return;
    case P_CANCEL:
        if (&k == &c.bulk) {
            if (c.asked.erase(mid) == 0) { /* of one still to come, or answered already: the oldest leaves */
                c.cancelled.push_back(mid);
                if (c.cancelled.size() > ASKED_MAX) {
                    c.cancelled.pop_front();
                }
            }
            for (auto it = c.b.q.begin(); it != c.b.q.end(); ++it) {
                if (it->id == mid && it->at == 0 && (it->flags & F_REPLY) != 0) {
                    c.b.queued -= it->data.size();
                    g.held -= it->data.size();
                    c.b.q.erase(it);
                    break;
                }
            }
        }
        return;
    case P_PATH:
        if (n >= 1 && &k == &c.live) {
            c.path = p[0] == 2 ? DEVUI_DIRECT_PATH_RELAY : p[0] == 1 ? DEVUI_DIRECT_PATH_DIRECT : DEVUI_DIRECT_PATH_UNKNOWN;
        }
        return;
    case P_BYE:
        if (&k == &c.live) {
            end(c.number, n >= 2 ? uint16_t(p[0] | p[1] << 8) : 1000, false);
        }
        return;
    case P_PING:
        if (n == 8) {
            rtc::binary b = head(P_PONG, 0, 0, 8);
            add(b, p, 8);
            (void)put(k, CONTROL, std::move(b));
        }
        return;
    case P_PONG:
        if (n == 8) {
            int64_t t = int64_t(uint64_t(get32(p)) | uint64_t(get32(p + 4)) << 32), d = now_ms() - t;
            if (d >= 0 && d < 60000) {
                k.rtt = int(d);
                if (k.hello) {
                    ready(c, k);
                }
            }
        }
        return;
    case P_RX: confirmed(c, k, p, n); return;
    default: return;
    }
}

/* --- what the cloud sends ------------------------------------------------------------------------------------------- */

struct Tlvs {
    std::map<uint8_t, std::pair<const uint8_t *, size_t>> v;
    Tlvs(const Bytes &b)
    {
        for (size_t at = 0; at + 3 <= b.size();) {
            size_t n = size_t(b[at + 1]) | size_t(b[at + 2]) << 8;
            if (at + 3 + n > b.size()) {
                break;
            }
            v[b[at]] = {b.data() + at + 3, n};
            at += 3 + n;
        }
    }
    unsigned num(uint8_t t, unsigned none) const
    {
        auto it = v.find(t);
        return it == v.end() || it->second.second == 0 ? none
               : it->second.second == 1                ? it->second.first[0]
                                                       : unsigned(it->second.first[0] | it->second.first[1] << 8);
    }
    string text(uint8_t t) const
    {
        auto it = v.find(t);
        return it == v.end() ? string() : string(reinterpret_cast<const char *>(it->second.first), it->second.second);
    }
};

void granted(uint16_t session, const Tlvs &t, const string &wire)
{
    Channel *c = nullptr;
    unsigned lease = t.num(DEVUI_TLV_RTC_LEASE_S, 0);
    for (auto &x : g.ch) {
        if (memcmp(x.second->wire.data(), wire.data(), wire.size()) == 0) {
            c = x.second.get();
        }
    }
    if (lease < 30 || lease > 600) {
        return;
    }
    auto over = c == nullptr ? g.ended.find(wire) : g.ended.end();
    if (over != g.ended.end()) {
        uint8_t op = DEVUI_RTC_CLOSE, v[2] = {uint8_t(over->second.first), uint8_t(over->second.first >> 8)};
        Bytes o;
        tlv(o, DEVUI_TLV_RTC_OP, &op, 1);
        tlv(o, DEVUI_TLV_RTC_CHANNEL, wire.data(), wire.size());
        tlv(o, DEVUI_TLV_REASON, v, 2);
        g.frames.emplace_back(session, std::move(o));
        return;
    }
    if (c == nullptr) {
        auto who = g.sessions.find(session);
        if (g.ch.size() >= CHANNELS_MAX || who == g.sessions.end() || t.num(DEVUI_TLV_RTC_KIND, 0) != LIVE) {
            uint8_t op = DEVUI_RTC_REFUSE, kind = uint8_t(t.num(DEVUI_TLV_RTC_KIND, LIVE)), why = 6;
            Bytes o;
            tlv(o, DEVUI_TLV_RTC_OP, &op, 1);
            tlv(o, DEVUI_TLV_RTC_CHANNEL, wire.data(), wire.size());
            tlv(o, DEVUI_TLV_RTC_KIND, &kind, 1);
            tlv(o, DEVUI_TLV_RTC_RESULT, &why, 1);
            g.frames.emplace_back(session, std::move(o));
            return;
        }
        auto n = std::make_unique<Channel>();
        c = n.get();
        while (g.next == 0 || g.ch.count(g.next) != 0) {
            g.next++;
        }
        c->number = g.next++;
        memcpy(c->wire.data(), wire.data(), wire.size());
        c->role = who->second.first;
        c->kind = who->second.second;
        c->down_since = now_ms();
        g.ch[c->number] = std::move(n);
    }
    c->session = session;
    c->lease = now_ms() + int64_t(lease) * 1000;
    c->can_send = t.num(DEVUI_TLV_CAN_SEND, 0) == 1 && (c->role != 3 || g.k.reader_data);
    if (t.v.count(DEVUI_TLV_RTC_ICE) != 0) { /* the STUN of the list: each "stun:host[:port]" of the JSON */
        string ice = t.text(DEVUI_TLV_RTC_ICE);
        c->stun.clear();
        for (size_t at = 0; c->stun.size() < 2 && (at = ice.find("\"stun:", at)) != string::npos;) {
            size_t e = ice.find('"', at + 1);
            if (e == string::npos) {
                break;
            }
            c->stun.push_back(ice.substr(at + 1, e - at - 1));
            at = e;
        }
    }
}

void frame(uint16_t session, const Bytes &b)
{
    Tlvs t(b);
    string wire = t.text(DEVUI_TLV_RTC_CHANNEL);
    unsigned op = t.num(DEVUI_TLV_RTC_OP, 0), kind = t.num(DEVUI_TLV_RTC_KIND, 0), attempt = t.num(DEVUI_TLV_RTC_ATTEMPT, 0);
    Channel *c = nullptr;
    if (wire.size() != DEVUI_RTC_CHANNEL_LEN) {
        return;
    }
    if (op == DEVUI_RTC_GRANT) {
        granted(session, t, wire);
        return;
    }
    for (auto &x : g.ch) {
        if (memcmp(x.second->wire.data(), wire.data(), wire.size()) == 0) {
            c = x.second.get();
        }
    }
    if (c == nullptr) {
        return; /* no grant of it: nothing is opened */
    }
    Conn &k = kind == TRANSFERS ? c->bulk : c->live;
    if (op == DEVUI_RTC_CLOSE) {
        if (kind == TRANSFERS) {
            drop_bulk(*c);
        } else if (kind == LIVE) { /* that connection only: the channel goes on by its number, and the page offers again */
            fell(*c, k);
        } else {
            end(c->number, uint16_t(t.num(DEVUI_TLV_REASON, 1000)), false);
        }
    } else if (op == DEVUI_RTC_OFFER && (kind == LIVE || (kind == TRANSFERS && c->open)) && attempt > k.attempt) {
        offer(*c, uint8_t(kind), uint16_t(attempt), t.text(DEVUI_TLV_RTC_SDP));
    } else if (op == DEVUI_RTC_CANDIDATE && attempt == k.attempt && k.pc != nullptr) {
        string s = t.text(DEVUI_TLV_RTC_CANDIDATE);
        if (plain(s) && k.cands++ < CANDIDATES_MAX) {
            try {
                k.pc->addRemoteCandidate(rtc::Candidate(s, "0"));
            } catch (const std::exception &) {
                /* one the library does not read (an odd protocol): the others serve */
            }
        }
    }
}

/* --- the thread ----------------------------------------------------------------------------------------------------- */

void clock_step(Channel &c, int64_t now)
{
    for (Conn *k : {&c.live, &c.bulk}) {
        if (!k->hello) {
            continue;
        }
        if (now >= k->ack_at) {
            rtc::binary b = head(P_RX, 0, 0, 5 * DEVUI_DIRECT_STREAMS);
            for (uint8_t i = 0; i < (k == &c.live ? DEVUI_DIRECT_STREAMS : 1); i++) {
                Stream &s = k == &c.live ? c.s[i] : c.b;
                if (s.got != s.got_told) {
                    uint8_t v[5] = {i};
                    put32(v + 1, s.got);
                    s.got_told = s.got;
                    add(b, v, 5);
                }
            }
            if (b.size() > 8) {
                (void)put(*k, CONTROL, std::move(b));
            }
            k->ack_at = now + ACK_MS;
        }
        if (now >= k->ping_at) {
            ping(*k, now);
        }
    }
}

void give(Event &v)
{
    void (*fn)(const devui_direct_event_t *, void *);
    void *ctx;
    {
        std::lock_guard<std::mutex> l(cb_mu);
        fn = cb_fn;
        ctx = cb_ctx;
        cb_in = fn != nullptr;
    }
    if (fn != nullptr) {
        v.e.data = v.data.data();
        v.e.len = v.data.size();
        fn(&v.e, ctx);
        std::lock_guard<std::mutex> l(cb_mu);
        cb_in = false;
        cb_cv.notify_all();
    }
}

void run()
{
    std::unique_lock<std::mutex> l(g.mu);
    g.id = std::this_thread::get_id();
    for (;;) {
        std::deque<Todo> todo;
        auto wait = std::chrono::milliseconds(!g.events.empty() ? 0 : !g.dying.empty() ? 10 : g.stop ? 0 : g.ch.empty() ? 500 : 20);
        l.unlock();
        {
            std::unique_lock<std::mutex> t(g.tm);
            g.cv.wait_for(t, wait, [] { return !g.todo.empty(); });
            todo.swap(g.todo);
        }
        l.lock();
        for (auto &x : todo) {
            try {
                x.f();
            } catch (const std::exception &e) { /* no memory for what a page sent: that page's channel, not the program */
                say(DEVUI_LOG_LEVEL_ERROR, string("canal direto: ") + e.what());
                end(x.channel, DEVUI_CODE_TOO_LARGE, true);
            }
        }
        todo.clear();
        int64_t now = now_ms();
        for (auto it = g.dying.begin(); it != g.dying.end();) {
            size_t left = 0;
            for (auto &d : it->dc) {
                left += d.second->bufferedAmount();
            }
            it->empty_at = left != 0 ? 0 : it->empty_at != 0 ? it->empty_at : now;
            if (g.quit || now - it->since > LINGER_MS || (it->empty_at != 0 && now - it->empty_at > LAST_MS)) {
                g.gone.push_back(std::move(it->pc));
                it = g.dying.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = g.ended.begin(); it != g.ended.end();) {
            it = it->second.second < now ? g.ended.erase(it) : std::next(it);
        }
        std::vector<std::pair<uint32_t, uint16_t>> over;
        for (auto &x : g.ch) {
            Channel &c = *x.second;
            if (g.stop) {
                over.emplace_back(c.number, STOPPED);
            } else if (now > c.lease) {
                over.emplace_back(c.number, LEASE_OVER);
            } else if (c.down_since != 0 && now - c.down_since > REOPEN_MS) {
                over.emplace_back(c.number, NETWORK);
            } else {
                pump(c);
            }
        }
        for (auto &o : over) {
            end(o.first, o.second, true);
        }
        rooms();
        auto frames = std::move(g.frames);
        g.frames.clear();
        auto gone = std::move(g.gone);
        g.gone.clear();
        auto logs = std::move(g.logs);
        g.logs.clear();
        bool out = g.stop && g.ch.empty() && g.dying.empty();
        std::deque<Event> events = std::move(g.events);
        g.events.clear();
        if (g.quit) {
            events.clear(); /* the process is ending: no callback of the program any more */
            logs.clear();
        }
        l.unlock();
        for (auto &x : logs) {
            if (g.k.log != nullptr) {
                g.k.log(x.first, x.second.c_str());
            }
        }
        for (auto &f : frames) {
            g.k.send(f.first, f.second.data(), f.second.size());
        }
        for (auto &p : gone) {
            try {
                p->close();
            } catch (const std::exception &) {
            }
        }
        gone.clear();
        for (auto &e : events) {
            size_t n = e.mem;
            give(e);
            if (n != 0) {
                std::lock_guard<std::mutex> h(g.mu);
                auto it = g.ch.find(e.e.channel);
                if (it != g.ch.end()) {
                    it->second->in -= n;
                }
            }
        }
        l.lock();
        if (out && g.events.empty()) {
            break;
        }
        for (auto &x : g.ch) {
            clock_step(*x.second, now_ms()); /* the confirmations after the callbacks: a slow program holds the page */
        }
    }
    g.on = false;
    {
        std::lock_guard<std::mutex> t(g.tm);
        g.taking = false;
        g.todo.clear();
    }
    g.id = std::thread::id();
}

} // namespace

/* --- the SDK's side ------------------------------------------------------------------------------------------------- */

extern "C" bool direct_address_ok(const char *list, uint16_t port)
{
    string s = list != nullptr ? list : "";
    if (list == nullptr) {
        return true;
    }
    for (size_t at = 0; at <= s.size();) {
        size_t e = std::min(s.find(',', at), s.size()), colon, digits = 0;
        string a = s.substr(at, e - at), host = a, p;
        at = e + 1;
        if (!a.empty() && a[0] == '[') {
            size_t shut = a.find(']');
            if (shut == string::npos || (shut + 1 < a.size() && a[shut + 1] != ':')) {
                return false;
            }
            host = a.substr(1, shut - 1);
            p = shut + 1 < a.size() ? a.substr(shut + 2) : "";
            if (shut + 1 < a.size() && p.empty()) {
                return false;
            }
        } else if ((colon = a.find(':')) != string::npos && a.find(':', colon + 1) == string::npos) {
            host = a.substr(0, colon);
            p = a.substr(colon + 1);
            if (p.empty()) {
                return false;
            }
        }
        if (host.empty() || host.find_first_not_of("0123456789abcdefABCDEF.:") != string::npos ||
            host.find_first_of(".:") == string::npos) {
            return false; /* an IP: a name is nothing to a browser's ICE */
        }
        for (char ch : p) {
            digits += ch >= '0' && ch <= '9' ? 1 : 100;
        }
        if (p.empty() ? port == 0 : digits > 5 || atoi(p.c_str()) < 1 || atoi(p.c_str()) > 65535) {
            return false;
        }
    }
    return true;
}

/* The end of the process with the SDK running (return of main, exit): the library has static objects, taken down after this. Never from
 * the channel's own thread, which would wait for itself, and only so long: a callback of the program may be stuck. */
static void at_exit()
{
#ifdef _WIN32
    constexpr int WAIT_MS = 200; /* in a DLL the threads are gone by now, and nobody answers */
#else
    constexpr int WAIT_MS = 1000;
#endif
    bool asked = false;
    for (int i = 0; i < WAIT_MS; i++) {
        std::unique_lock<std::mutex> l(g.mu, std::try_to_lock);
        if (l.owns_lock()) {
            if (!g.on || g.id == std::this_thread::get_id()) {
                return;
            }
            g.stop = g.quit = true;
            if (!asked) { /* poke(), but never waiting for tm: a thread that is gone may have it */
                std::unique_lock<std::mutex> t(g.tm, std::try_to_lock);
                if (t.owns_lock()) {
                    g.todo.push_back({[] {}, 0});
                    g.cv.notify_one();
                    asked = true;
                }
            }
            l.unlock();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

extern "C" bool direct_start(const direct_config_t *cfg)
{
    static std::once_flag once;
    std::lock_guard<std::mutex> l(g.mu);
    if (g.on) {
        return true;
    }
    std::call_once(once, [] {
        rtc::SctpSettings s;
        s.sendBufferSize = 256 * 1024; /* the window is this file's, by what the page confirms: no second long queue under it */
        s.recvBufferSize = 1024 * 1024;
        rtc::SetSctpSettings(s);
        rtc::InitLogger(rtc::LogLevel::None); /* it would tell IP addresses */
        /* their static tables are made now, and so taken down after at_exit */
        (void)rtc::Candidate("candidate:1 1 UDP 1 127.0.0.1 9 typ host", "0");
        (void)rtc::IceServer("stun:127.0.0.1:9");
        (void)atexit(at_exit);
    });
    g.k = *cfg;
    g.address = cfg->address != nullptr ? cfg->address : "";
    g.stop = false;
    g.held = 0;
    g.ended.clear();
    g.logs.clear();
    g.ch.clear();
    g.sessions.clear();
    g.events.clear();
    {
        std::lock_guard<std::mutex> t(g.tm);
        g.taking = true;
        g.todo.clear();
    }
    try {
        g.th = std::thread(run);
    } catch (const std::exception &) {
        std::lock_guard<std::mutex> t(g.tm);
        g.taking = false;
        return false;
    }
    g.on = true;
    return true;
}

extern "C" void direct_stop_ask(void)
{
    std::lock_guard<std::mutex> l(g.mu);
    g.stop = true;
    poke();
}

extern "C" bool direct_stopped(void)
{
    {
        std::lock_guard<std::mutex> l(g.mu);
        if (g.on) {
            return false;
        }
    }
    if (g.th.joinable()) {
        g.th.join();
    }
    return true;
}

extern "C" bool direct_in_thread(void)
{
    std::lock_guard<std::mutex> l(g.mu);
    return g.id == std::this_thread::get_id();
}

extern "C" void direct_session(uint16_t session, uint8_t role, uint8_t kind)
{
    later([=] { g.sessions[session] = {role, kind}; });
}

extern "C" void direct_frame(uint16_t session, const uint8_t *tlvs, size_t n)
{
    auto b = std::make_shared<Bytes>(tlvs, tlvs + n);
    later([=] { frame(session, *b); });
}

/* --- the program's side --------------------------------------------------------------------------------------------- */

extern "C" void devui_on_direct(void (*cb)(const devui_direct_event_t *e, void *ctx), void *ctx)
{
    bool mine = direct_in_thread() || direct_in_sdk(); /* that thread too: the callback may be waiting for it */
    std::unique_lock<std::mutex> l(cb_mu);
    cb_fn = cb;
    cb_ctx = ctx;
    if (!mine) {
        cb_cv.wait(l, [] { return !cb_in; });
    }
}

static devui_err_t queue(uint32_t channel, uint16_t stream, const void *p, size_t len, uint8_t flags, uint32_t id)
{
    std::lock_guard<std::mutex> l(g.mu);
    auto it = g.on ? g.ch.find(channel) : g.ch.end();
    if (it == g.ch.end() || !it->second->was_open) {
        return DEVUI_E_NOT_FOUND;
    }
    Channel &c = *it->second;
    Stream *s = stream_of(c, stream);
    if (s == nullptr) {
        return DEVUI_E_INVALID_ARG;
    }
    if ((flags & F_REPLY) != 0 && c.asked.count(id) == 0) {
        return DEVUI_OK; /* the page gave up, or the connection it came on went: taken, and thrown away */
    }
    if (len > s->max || len > g.k.memory) {
        return DEVUI_E_INVALID_SIZE;
    }
    if (!fits(*s, len)) {
        s->want = std::max({s->want, len, size_t(1)});
        poke();
        return DEVUI_E_NO_MEM;
    }
    if ((flags & F_REPLY) == 0 && !c.open) {
        return DEVUI_OK; /* between a connection and the next: nothing is kept, and OPEN tells it came back */
    }
    Out o;
    try {
        o.data.assign(static_cast<const uint8_t *>(p), static_cast<const uint8_t *>(p) + len);
    } catch (const std::bad_alloc &) {
        s->want = std::max({s->want, len, size_t(1)});
        return DEVUI_E_NO_MEM;
    }
    if ((flags & F_REPLY) != 0) {
        c.asked.erase(id);
    }
    o.flags = flags;
    o.id = (flags & F_REPLY) != 0 ? id : s->next_id++;
    o.since = now_ms();
    s->q.push_back(std::move(o));
    s->queued += len;
    g.held += len;
    poke();
    return DEVUI_OK;
}

extern "C" devui_err_t devui_direct_send(uint32_t channel, uint16_t stream, const void *p, size_t len, uint32_t flags)
{
    return (p == nullptr && len > 0) || stream == DEVUI_DIRECT_BULK ? DEVUI_E_INVALID_ARG /* by the transfers only answers go */
                                   : queue(channel, stream, p, len, (flags & DEVUI_TEXT) != 0 ? F_TEXT : 0, 0);
}

extern "C" devui_err_t devui_direct_reply(uint32_t channel, uint32_t id, const void *p, size_t len, uint32_t flags)
{
    return id == 0 || (p == nullptr && len > 0)
               ? DEVUI_E_INVALID_ARG
               : queue(channel, DEVUI_DIRECT_BULK, p, len, uint8_t(F_REPLY | ((flags & DEVUI_TEXT) != 0 ? F_TEXT : 0)), id);
}

extern "C" devui_err_t devui_direct_limit(uint32_t channel, uint16_t stream, size_t max, size_t low)
{
    std::lock_guard<std::mutex> l(g.mu);
    auto it = g.ch.find(channel);
    Stream *s = it != g.ch.end() ? stream_of(*it->second, stream) : nullptr;
    if (it == g.ch.end()) {
        return DEVUI_E_NOT_FOUND;
    }
    if (s == nullptr || max == 0 || low >= max) {
        return DEVUI_E_INVALID_ARG;
    }
    s->max = max;
    s->low = low;
    s->want = std::min(s->want, max);
    poke();
    return DEVUI_OK;
}

extern "C" devui_err_t devui_direct_flush(uint32_t channel, uint16_t stream, uint32_t *dropped)
{
    std::lock_guard<std::mutex> l(g.mu);
    auto it = g.ch.find(channel);
    Stream *s = it != g.ch.end() ? stream_of(*it->second, stream) : nullptr;
    uint32_t n = 0;
    if (it == g.ch.end()) {
        return DEVUI_E_NOT_FOUND;
    }
    if (s == nullptr) {
        return DEVUI_E_INVALID_ARG;
    }
    while (!s->q.empty() && s->q.back().at == 0) {
        s->queued -= s->q.back().data.size();
        g.held -= s->q.back().data.size();
        s->q.pop_back();
        n++;
    }
    if (dropped != nullptr) {
        *dropped = n;
    }
    poke();
    return DEVUI_OK;
}

extern "C" devui_err_t devui_direct_info(uint32_t channel, uint16_t stream, devui_direct_info_t *out, size_t size)
{
    devui_direct_info_t i;
    std::lock_guard<std::mutex> l(g.mu);
    auto it = g.ch.find(channel);
    Stream *s = it != g.ch.end() ? stream_of(*it->second, stream) : nullptr;
    if (it == g.ch.end()) {
        return DEVUI_E_NOT_FOUND;
    }
    if (s == nullptr || out == nullptr || size < 24) {
        return DEVUI_E_INVALID_ARG;
    }
    Channel &c = *it->second;
    Conn &k = stream == DEVUI_DIRECT_BULK ? c.bulk : c.live;
    int64_t oldest = !s->way.empty() ? s->way.front().second : !s->q.empty() ? s->q.front().since : 0;
    memset(&i, 0, sizeof i);
    i.queued = uint32_t(s->queued + on_way(*s));
    i.age_ms = oldest != 0 ? uint32_t(now_ms() - oldest) : 0;
    i.rate = uint32_t(k.rate * 1000.0);
    i.rtt_ms = k.rtt;
    i.path = c.path;
    i.open = c.open;
    memset(out, 0, size);
    memcpy(out, &i, std::min(size, sizeof i));
    return DEVUI_OK;
}

extern "C" devui_err_t devui_direct_close(uint32_t channel, uint16_t reason)
{
    std::lock_guard<std::mutex> l(g.mu);
    if (reason != 0 && (reason < 4900 || reason > 4999)) {
        return DEVUI_E_INVALID_ARG;
    }
    if (!g.on || g.ch.count(channel) == 0) {
        return DEVUI_E_NOT_FOUND;
    }
    later([=] { end(channel, reason != 0 ? reason : uint16_t(1000), true); });
    return DEVUI_OK;
}

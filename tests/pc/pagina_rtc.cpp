// The page's side of the direct channel (spec §13p.6), for tests/test_pc_direct.py: a WebRTC of its own, driven by lines on the
// input, written from the spec and not from ports/pc/src/direct.cpp. Every line out is one event.
#include <rtc/rtc.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using std::string;
static std::mutex mu;
static void out(const string &s)
{
    std::lock_guard<std::mutex> l(mu);
    fputs((s + "\n").c_str(), stdout);
    fflush(stdout);
}
static string hex(const string &s)
{
    static const char d[] = "0123456789abcdef";
    string r;
    for (unsigned char c : s) {
        r += d[c >> 4];
        r += d[c & 15];
    }
    return r;
}
static string unhex(const string &s)
{
    string r;
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        r += char(std::stoi(s.substr(i, 2), nullptr, 16));
    }
    return r;
}
static unsigned sum(const string &s)
{
    unsigned h = 2166136261u;
    for (unsigned char c : s) {
        h = (h ^ c) * 16777619u;
    }
    return h;
}
struct In {
    string data;
    size_t total = 0;
    unsigned id = 0;
    uint8_t flags = 0;
};
struct Conn {
    std::shared_ptr<rtc::PeerConnection> pc;
    std::map<int, std::shared_ptr<rtc::DataChannel>> dc;
    std::map<int, In> in;
    std::map<int, uint32_t> got, told;
    std::map<int, uint32_t> next;
    std::atomic<bool> answered{false}, told_open{false};
};
static std::map<string, std::shared_ptr<Conn>> conns; // "1" live, "2" transfers
static std::recursive_mutex cm;
static std::atomic<bool> confirm{true}, hello{true}, pong{true};
static std::atomic<int> fill{0};

static void put(Conn &k, int id, uint8_t type, uint8_t flags, uint32_t mid, const string &p)
{
    rtc::binary b(8 + p.size());
    auto *q = reinterpret_cast<uint8_t *>(b.data());
    q[0] = type;
    q[1] = flags;
    q[2] = q[3] = 0;
    memcpy(q + 4, &mid, 4);
    memcpy(q + 8, p.data(), p.size());
    k.dc[id]->send(std::move(b));
}
static void message(Conn &k, int id, uint8_t flags, uint32_t mid, const string &p)
{
    size_t at = 0;
    do {
        size_t n = std::min<size_t>(p.size() - at, 16000);
        uint32_t t = uint32_t(p.size());
        string x = at == 0 ? string(reinterpret_cast<char *>(&t), 4) : "";
        x += p.substr(at, n);
        put(k, id, 1, uint8_t(flags | (at == 0 ? 2 : 0) | (at + n < p.size() ? 1 : 0)), mid, x);
        at += n;
    } while (at < p.size());
}
/* Open for the test: the ping answered, and every stream open too. The library opens them one at a time, in the order of a hash
 * table (with the libstdc++, the control before 0 and 1): a "manda" on one still closed is refused, and the message never goes. */
static void opened(Conn &k, const string &kind)
{
    for (auto &d : k.dc) {
        if (!d.second->isOpen()) {
            return;
        }
    }
    if (k.answered && !k.told_open.exchange(true)) {
        out("aberta " + kind);
    }
}
static void offer(const string &kind, const string &ice)
{
    rtc::Configuration cfg;
    cfg.disableAutoNegotiation = true;
    if (!ice.empty()) {
        cfg.iceServers.emplace_back(ice);
    }
    auto k = std::make_shared<Conn>();
    std::weak_ptr<Conn> w = k;
    k->pc = std::make_shared<rtc::PeerConnection>(cfg);
    k->pc->onLocalDescription([kind](rtc::Description d) { out("sdp " + kind + " " + hex(d.generateSdp())); });
    k->pc->onLocalCandidate([kind](rtc::Candidate c) { out("cand " + kind + " " + hex(c.candidate())); });
    k->pc->onStateChange([kind](rtc::PeerConnection::State s) {
        std::ostringstream o;
        o << s;
        out("estado " + kind + " " + o.str());
    });
    for (int i = 0; i <= 16; i++) {
        int id = i == 16 ? 100 : i;
        if (kind == "2" && i != 0 && i != 16) {
            continue;
        }
        rtc::DataChannelInit in;
        in.negotiated = true;
        in.id = uint16_t(id);
        in.protocol = "devui.1";
        auto d = k->pc->createDataChannel("devui.1", in);
        d->onOpen([w, id, kind] {
            auto c = w.lock();
            if (c && id == 100) {
                if (hello) {
                    put(*c, 100, 0, 0, 0, string(1, '\1'));
                    put(*c, 100, 5, 0, 0, string(8, '\7')); // open once this one is answered: our hello arrived (§13p.6)
                }
            }
            if (c) {
                opened(*c, kind);
            }
        });
        d->onMessage([w, id, kind](rtc::message_variant m) {
            auto c = w.lock();
            auto *b = std::get_if<rtc::binary>(&m);
            if (!c || !b || b->size() < 8) {
                return;
            }
            std::lock_guard<std::recursive_mutex> l(cm);
            string p(reinterpret_cast<const char *>(b->data()) + 8, b->size() - 8);
            auto *h = reinterpret_cast<const uint8_t *>(b->data());
            uint32_t mid;
            memcpy(&mid, h + 4, 4);
            if (id == 100) {
                if (h[0] == 5 && !pong) {
                    return;
                }
                if (h[0] == 5) {
                    put(*c, 100, 6, 0, 0, p);
                } else if (h[0] == 6 && p == string(8, '\7')) {
                    c->answered = true;
                    opened(*c, kind);
                } else if (h[0] != 7 && h[0] != 6) {
                    out("controle " + kind + " " + std::to_string(h[0]) + " " + hex(p));
                }
                return;
            }
            In &x = c->in[id];
            if ((h[1] & 2) != 0) {
                uint32_t t;
                memcpy(&t, p.data(), 4);
                p = p.substr(4);
                x = In();
                x.total = t;
                x.id = mid;
                x.flags = h[1];
            }
            c->got[id] += uint32_t(p.size());
            if (mid != x.id) {
                out("ERRO pedaço de outra mensagem");
            }
            x.data += p;
            if ((h[1] & 1) == 0) {
                char l2[200];
                snprintf(l2, sizeof l2, "msg %s %d %u %02x %zu %08x %s", kind.c_str(), id, mid, unsigned(x.flags & 0xFC), x.data.size(),
                         sum(x.data), x.data.size() < 60 ? x.data.c_str() : "");
                out(x.data.size() == x.total ? l2 : "ERRO tamanho");
                x.data.clear();
            }
        });
        k->dc[id] = d;
    }
    {
        std::lock_guard<std::recursive_mutex> l(cm);
        conns[kind] = k;
    }
    k->pc->setLocalDescription(rtc::Description::Type::Offer);
}
int main()
{
    string line;
    rtc::InitLogger(rtc::LogLevel::None);
    std::thread([] {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            std::lock_guard<std::recursive_mutex> l(cm);
            for (auto &c : conns) {
                string p;
                for (auto &g : c.second->got) {
                    if (confirm && g.second != c.second->told[g.first]) {
                        c.second->told[g.first] = g.second;
                        p += char(g.first);
                        p += string(reinterpret_cast<char *>(&g.second), 4);
                    }
                }
                if (!p.empty() && c.second->dc[100]->isOpen()) {
                    put(*c.second, 100, 7, 0, 0, p);
                }
            }
        }
    }).detach();
    while (std::getline(std::cin, line)) {
        std::istringstream i(line);
        string cmd, kind, a;
        i >> cmd >> kind;
        try {
            std::unique_lock<std::recursive_mutex> l(cm);
            if (cmd == "oferta") {
                l.unlock();
                i >> a;
                offer(kind, a);
            } else if (cmd == "resposta") {
                i >> a;
                conns.at(kind)->pc->setRemoteDescription(rtc::Description(unhex(a), rtc::Description::Type::Answer));
            } else if (cmd == "cand") {
                i >> a;
                conns.at(kind)->pc->addRemoteCandidate(rtc::Candidate(unhex(a), "0"));
            } else if (cmd == "manda" || cmd == "pedido") { // kind id flags bytes
                unsigned id = 0, flags = 0, n = 0;
                i >> id >> flags >> n;
                string p(n, 0);
                for (unsigned x = 0; x < n; x++) {
                    p[x] = char(x * 7 + unsigned(fill));
                }
                fill++;
                char s[30];
                snprintf(s, sizeof s, "soma %08x", sum(p));
                out(s);
                message(*conns.at(kind), cmd == "pedido" ? 0 : int(id), uint8_t(flags), cmd == "pedido" ? id : ++conns.at(kind)->next[int(id)], p);
            } else if (cmd == "intercala") { // kind n total bytes: n messages, one a stream, a piece of each in turn, bytes of each
                unsigned n = 0;
                size_t total = 0, bytes = 0;
                i >> n >> total >> bytes;
                auto k = conns.at(kind);
                l.unlock();
                for (size_t at = 0; at < bytes; at += 16000) {
                    for (unsigned x = 0; x < n; x++) {
                        string p(std::min<size_t>(bytes - at, 16000), 'i');
                        uint32_t t = uint32_t(total);
                        put(*k, int(x), 1, uint8_t((at == 0 ? 2 : 0) | (at + p.size() < total ? 1 : 0)), 700,
                            (at == 0 ? string(reinterpret_cast<char *>(&t), 4) : "") + p);
                    }
                    for (;;) { // no faster than the way takes
                        size_t left = 0;
                        for (unsigned x = 0; x < n; x++) {
                            left += k->dc.at(int(x))->bufferedAmount();
                        }
                        if (left < 2000000 || !k->dc.at(0)->isOpen()) {
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                }
            } else if (cmd == "cru") { // kind channel type flags id hex
                int ch;
                unsigned t, f, id;
                i >> ch >> t >> f >> id >> a;
                put(*conns.at(kind), ch, uint8_t(t), uint8_t(f), id, unhex(a));
            } else if (cmd == "confirma") {
                confirm = kind == "1";
            } else if (cmd == "responde") { /* 0: no answer to a ping */
                pong = kind == "1";
            } else if (cmd == "fecha-fluxo") { // kind id: that DataChannel alone
                int id;
                i >> id;
                conns.at(kind)->dc.at(id)->close();
            } else if (cmd == "derruba") {
                auto k = conns.at(kind);
                conns.erase(kind);
                l.unlock();
                k->pc->close();
            } else if (cmd == "sair") {
                break;
            }
            out("ok " + cmd);
        } catch (const std::exception &e) {
            out("ERRO " + cmd + " " + e.what());
        }
    }
    _Exit(0);
}

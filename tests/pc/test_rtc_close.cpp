// A connection that closes while its SCTP tells how much is still waiting to go: up to 0.25.0 the library took the callback away under the thread
// that was in it, which then ran what was freed. Two transports with a wire in memory between
// them; the wire is cut, so that the queue fills, and the callback is held while it is taken away.
#include "impl/sctptransport.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

using namespace rtc;
using impl::SctpTransport;
using impl::Transport;

static std::atomic<bool> cut{false};

/* What is under the SCTP: it gives what the other side sent, from a thread of its own. */
struct Wire : Transport {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<message_ptr> q;
    bool over = false;
    Wire *peer = nullptr;
    std::thread th;
    bool send(message_ptr m) override
    {
        if (!cut) {
            std::lock_guard<std::mutex> l(peer->mu);
            peer->q.push_back(std::move(m));
            peer->cv.notify_one();
        }
        return true;
    }
    void run()
    {
        std::unique_lock<std::mutex> l(mu);
        for (;;) {
            cv.wait(l, [&] { return over || !q.empty(); });
            if (over) {
                return;
            }
            auto m = std::move(q.front());
            q.pop_front();
            l.unlock();
            recv(std::move(m));
            l.lock();
        }
    }
    void end()
    {
        {
            std::lock_guard<std::mutex> l(mu);
            over = true;
        }
        cv.notify_one();
        th.join();
    }
};

static std::atomic<bool> inside{false}, freed_inside{false};
struct Held { /* what the callback holds */
    ~Held()
    {
        if (inside) {
            freed_inside = true;
        }
    }
};

template <typename F> static bool wait(F f)
{
    auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!f()) {
        if (std::chrono::steady_clock::now() > until) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

int main()
{
    auto wa = std::make_shared<Wire>(), wb = std::make_shared<Wire>();
    wa->peer = wb.get();
    wb->peer = wa.get();
    auto held = std::make_shared<Held>();
    auto a = std::make_shared<SctpTransport>(
        wa, Configuration(), SctpTransport::Ports(), [](message_ptr) {},
        [held](uint16_t, size_t) {
            if (!inside.exchange(true)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
                inside = false;
            }
        },
        [](Transport::State) {});
    auto b = std::make_shared<SctpTransport>(
        wb, Configuration(), SctpTransport::Ports(), [](message_ptr) {}, [](uint16_t, size_t) {}, [](Transport::State) {});
    held.reset(); /* only the callback has it now */
    a->start();
    b->start();
    wa->th = std::thread([&] { wa->run(); });
    wb->th = std::thread([&] { wb->run(); });
    bool up = wait([&] { return a->state() == Transport::State::Connected && b->state() == Transport::State::Connected; });
    bool called = false;
    if (up) {
        cut = true;
        std::thread sends([&] {
            while (a->send(make_message(size_t(60000), Message::Binary, 0))) {
            }
        });
        called = wait([] { return inside.load(); });
        a->onBufferedAmount(nullptr); /* what closing does (PeerConnection::closeTransports) */
        sends.join();
    }
    printf("ligou %d, chamou %d, liberado durante a chamada %d\n", up, called, freed_inside.load());
    fflush(stdout);
    wa->end();
    wb->end();
    a->stop();
    b->stop();
    a.reset();
    b.reset();
    return up && called && !freed_inside ? 0 : 1;
}

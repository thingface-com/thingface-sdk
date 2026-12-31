// The messages of a DataChannel reach the callback in their order, also while it opens: the library gives them from the thread that
// opens the channels and from the one that receives (CHANGES of tools/third_party_rtc.py). Here the first is held with a message in
// hand while the second brings another one.
#include "impl/channel.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

struct Fake : rtc::impl::Channel {
    std::mutex mu;
    std::deque<std::string> q;
    std::atomic<bool> held{false};
    rtc::optional<rtc::message_variant> receive() override
    {
        std::string s;
        {
            std::lock_guard<std::mutex> l(mu);
            if (q.empty()) {
                return rtc::nullopt;
            }
            s = q.front();
            q.pop_front();
        }
        if (s == "1") {
            held = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
        return rtc::message_variant(s);
    }
    rtc::optional<rtc::message_variant> peek() override { return rtc::nullopt; }
    size_t availableAmount() const override { return 0; }
    void bring(const char *s)
    {
        {
            std::lock_guard<std::mutex> l(mu);
            q.push_back(s);
        }
        triggerAvailable(1);
    }
};

int main()
{
    Fake c;
    std::string got; /* the callback runs with a lock of the library's */
    c.messageCallback = [&](rtc::message_variant m) { got += std::get<std::string>(m); };
    c.bring("1"); /* before the channel opens: it waits */
    std::thread opens([&] { c.triggerOpen(); });
    while (!c.held) {
        std::this_thread::yield();
    }
    c.bring("2");
    c.bring("3");
    opens.join();
    printf("veio %s\n", got.c_str());
    return got == "123" ? 0 : 1;
}

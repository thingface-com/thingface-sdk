/* The thing in C++: what the header of `devui schema gen` (casa.h) is made of, over devui_thing.h. C++17.
 *
 * Every type of the state has the layout the engine reads (devui_schema.h) and takes a plain assignment. Nothing here
 * allocates memory, and everything is born ready: there is no code to run before setup(). */
#ifndef DEVUI_THING_HPP
#define DEVUI_THING_HPP

#if defined(_MSVC_LANG) ? _MSVC_LANG < 201703L : __cplusplus < 201703L
#error "o código do esquema pede C++17 ou mais novo: compile com -std=gnu++17"
#endif

#include <math.h>
#include <string.h>

#include <new>
#include <type_traits>
#include <utility>

#include "devui/devui_thing.h"

#if defined(ARDUINO) && defined(__has_include)
#if __has_include(<DevUI.h>)
#include <DevUI.h>
#define DEVUI_THING_ARDUINO 1
#endif
#endif

namespace tf {

/* What p.from and p.role are compared with. */
inline constexpr uint8_t PEOPLE = DEVUI_SCHEMA_PEOPLE, API = DEVUI_SCHEMA_API;
inline constexpr uint8_t OWNER = DEVUI_SCHEMA_OWNER, OPERATOR = DEVUI_SCHEMA_OPERATOR, READER = DEVUI_SCHEMA_READER;

/* ---- what is taken as a text: a const char *, a literal, and what has c_str() (String, std::string) -------------------- */

template <class T> auto chars(const T &x, int) -> decltype(static_cast<const char *>(x.c_str())) { return x.c_str(); }
template <class T> auto chars(const T &x, long) -> std::enable_if_t<std::is_convertible<const T &, const char *>::value, const char *>
{
    return x;
}
template <class T, class = void> struct is_text : std::false_type {};
template <class T> struct is_text<T, std::void_t<decltype(chars(std::declval<const T &>(), 0))>> : std::true_type {};

/* ---- the values ---------------------------------------------------------------------------------------------------------- */

/* text: up to N bytes. A longer one is cut where a character starts. */
template <uint16_t N> class Text {
    char s_[N + 1u] = {};

public:
    constexpr Text() = default;
    template <class T, class = std::enable_if_t<is_text<T>::value>> Text(const T &x) { put(chars(x, 0)); }
    template <class T, class = std::enable_if_t<is_text<T>::value>> Text &operator=(const T &x)
    {
        put(chars(x, 0));
        return *this;
    }
    const char *c_str() const { return s_; }
    operator const char *() const { return s_; }
    size_t length() const { return strlen(s_); }

private:
    void put(const char *x)
    {
        size_t n = 0;
        x = x != nullptr ? x : "";
        for (; n < N && *x != 0; n++) {
            s_[n] = *x++;
        }
        if (((uint8_t)*x & 0xC0u) == 0x80u) { /* what is left starts in the middle of a character: all of it goes */
            while (n != 0 && ((uint8_t)s_[--n] & 0xC0u) == 0x80u) {
            }
        }
        memset(s_ + n, 0, sizeof s_ - n);
    }
};
template <class T> struct is_own_text : std::false_type {};
template <uint16_t N> struct is_own_text<Text<N>> : std::true_type {};
inline bool same(const char *a, const char *b) { return a != nullptr && b != nullptr && strcmp(a, b) == 0; }
template <uint16_t N, class T, class = std::enable_if_t<is_text<T>::value>> bool operator==(const Text<N> &a, const T &b)
{
    return same(a.c_str(), chars(b, 0));
}
template <uint16_t N, class T, class = std::enable_if_t<is_text<T>::value>> bool operator!=(const Text<N> &a, const T &b)
{
    return !(a == b);
}
template <uint16_t N, class T, class = std::enable_if_t<is_text<T>::value && !is_own_text<T>::value>>
bool operator==(const T &a, const Text<N> &b)
{
    return b == a;
}
template <uint16_t N, class T, class = std::enable_if_t<is_text<T>::value && !is_own_text<T>::value>>
bool operator!=(const T &a, const Text<N> &b)
{
    return !(b == a);
}

/* bytes: up to N. Takes a uint8_t array and what has data() and size(); the rest, by set(). More than N is cut. */
template <uint16_t N> struct Bytes {
    uint16_t len = 0;
    uint8_t data[N] = {};

    constexpr Bytes() = default;
    template <class T, class = decltype(std::declval<const T &>().data() + std::declval<const T &>().size())> Bytes(const T &x)
    {
        set(x.data(), x.size());
    }
    template <size_t M> Bytes(const uint8_t (&x)[M]) { set(x, M); }
    void set(const void *x, size_t n)
    {
        len = (uint16_t)(n < N ? n : N);
        if (len != 0) {
            memmove(data, x, len);
        }
    }
};

/* What is taken as an address, in the order they are tried: a text ("192.168.0.10"; what is not an address is 0.0.0.0), the
 * address of the ESP-IDF (esp_ip4_addr_t), and four bytes, as an IPAddress. */
template <class T> std::enable_if_t<is_text<T>::value> address(uint8_t *to, const T &x, int)
{
    const char *s = chars(x, 0);
    uint8_t ip[4] = {};
    memset(to, 0, 4);
    for (int i = 0; i < 4; i++) {
        unsigned v = 0, digits = 0;
        for (; s != nullptr && *s >= '0' && *s <= '9' && digits < 4; s++, digits++) {
            v = v * 10u + (unsigned)(*s - '0');
        }
        if (digits == 0 || v > 255u || *s != (i < 3 ? '.' : 0)) {
            return;
        }
        ip[i] = (uint8_t)v;
        s++;
    }
    memcpy(to, ip, 4);
}
template <class T> std::enable_if_t<!is_text<T>::value && sizeof(std::declval<const T &>().addr) == 4> address(uint8_t *to, const T &x, int)
{
    memcpy(to, &x.addr, 4);
}
template <class T> std::enable_if_t<!is_text<T>::value && std::is_convertible<decltype(std::declval<const T &>()[3]), uint8_t>::value>
address(uint8_t *to, const T &x, long)
{
    for (int i = 0; i < 4; i++) {
        to[i] = x[i];
    }
}
template <class T> using IfAddress = decltype(address(static_cast<uint8_t *>(nullptr), std::declval<const T &>(), 0));

/* ipv4: takes any of them, is given back as an IPAddress, and is read byte by byte. */
class Ipv4 {
    uint8_t ip_[4] = {};

public:
    constexpr Ipv4() = default;
    constexpr Ipv4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : ip_{a, b, c, d} {}
    template <class T, class = IfAddress<T>> Ipv4(const T &x) { address(ip_, x, 0); }
    uint8_t operator[](int i) const { return ip_[i]; }
    uint8_t &operator[](int i) { return ip_[i]; }
    template <class T, class = std::enable_if_t<std::is_class<T>::value && !std::is_abstract<T>::value &&
                                                std::is_constructible<T, uint8_t, uint8_t, uint8_t, uint8_t>::value>>
    operator T() const
    {
        return T(ip_[0], ip_[1], ip_[2], ip_[3]);
    }
    template <class T, class = IfAddress<T>> bool operator==(const T &x) const
    {
        uint8_t other[4];
        address(other, x, 0);
        return memcmp(ip_, other, 4) == 0;
    }
    template <class T, class = IfAddress<T>> bool operator!=(const T &x) const { return !(*this == x); }
};

inline int64_t seconds(int64_t s, int64_t most) { return s < 0 ? 0 : s < most ? s : most; }

/* countdown: `= 300` starts to count, and 0 stops; to read it is what is left now, in seconds. Up to 65535. */
struct Countdown : devui_countdown_t {
    constexpr Countdown() : devui_countdown_t{0, 0, 0} {}
    template <class T, class = std::enable_if_t<std::is_arithmetic<T>::value>> Countdown &operator=(T s)
    {
        left = (uint16_t)seconds((int64_t)s, 0xFFFF);
        end = left != 0 ? devui_thing_now_s() + left : 0u;
        return *this;
    }
    operator uint16_t() const
    {
        const int32_t more = (int32_t)(end - devui_thing_now_s());
        return end != 0 && more > 0 ? (uint16_t)more : (uint16_t)0;
    }
};
/* countup: `= 0` starts from zero; to read it is how long ago, in seconds. Until the first assignment, since the boot. */
struct Countup : devui_countup_t {
    constexpr Countup() : devui_countup_t{0, 0} {}
    template <class T, class = std::enable_if_t<std::is_arithmetic<T>::value>> Countup &operator=(T s)
    {
        past = (uint32_t)seconds((int64_t)s, 0xFFFFFFFF);
        since = devui_thing_now_s() - past;
        return *this;
    }
    operator uint32_t() const { return devui_thing_now_s() - since; }
};

/* a parameter or a return that may be missing: `if (p.volume) usar(p.volume.value)`, or p.volume.value_or(50) */
template <class T> struct Optional {
    bool has = false;
    T value{};

    constexpr Optional() = default;
    constexpr Optional(std::nullptr_t) {}
    template <class U, class = std::enable_if_t<std::is_constructible<T, const U &>::value>>
    constexpr Optional(const U &x) : has(true), value(static_cast<T>(x)) {}
    constexpr explicit operator bool() const { return has; }
    constexpr T value_or(const T &other) const { return has ? value : other; }
};

/* A list with `size`: `thing.lampadas[56].intensidade = 125`, and `for (auto &x : thing.lampadas)`. The positions go from 0 to size() - 1,
 * and, as in an array, nobody checks one: a number that comes from outside is to be compared with size() first. */
template <class T, uint8_t N> struct Items {
    T items[N]; /* every item is born with what its struct says. With a `= {}` here, GCC 13 and 14 refuse thing.ui.x({ ... }) if it has a NAN */

    T &operator[](size_t i) { return items[i]; }
    const T &operator[](size_t i) const { return items[i]; }
    static constexpr size_t size() { return N; }
    T *begin() { return items; }
    T *end() { return items + N; }
    const T *begin() const { return items; }
    const T *end() const { return items + N; }
};

/* The `id` of an item against another number or text; two numbers of different types by their value, which is never cut. With a
 * decimal, both in the precision of the item's: 0.1 finds the one that was given 0.1. */
template <class A, class B> bool same_id(const A &a, const B &b)
{
    if constexpr (std::is_floating_point<A>::value && std::is_arithmetic<B>::value) {
        return a == static_cast<A>(b);
    } else if constexpr (std::is_floating_point<B>::value && std::is_arithmetic<A>::value) {
        return static_cast<double>(a) == static_cast<double>(b);
    } else if constexpr (std::is_arithmetic<A>::value && std::is_arithmetic<B>::value) {
        return static_cast<int64_t>(a) == static_cast<int64_t>(b);
    } else {
        return a == b;
    }
}
template <class T, class = void> struct has_id : std::false_type {};
template <class T> struct has_id<T, std::void_t<decltype(std::declval<T &>().id)>> : std::true_type {};

/* A list with `max`: up to N items, in order.
 *
 *   if (auto *a = thing.alarmes.add()) a->id = 7;     a new one at the end; nullptr with the list full
 *   if (auto *a = thing.alarmes.find(7)) ...          the one with that `id`, if the item has a field with this name
 *   thing.alarmes.remove(7);                          and out with it; false if there was none
 *   thing.alarmes.remove_at(0);                       the same by the position
 *
 * and also [], size(), full(), clear() and `for (auto &a : thing.alarmes)`. A pointer or a position is good until the next remove. */
template <class T, uint8_t N> struct List {
    uint8_t count = 0;
    T items[N]; /* no `= {}`: see Items */

    size_t size() const { return count < N ? count : N; }
    bool full() const { return count >= N; }
    T &operator[](size_t i) { return items[i]; }
    const T &operator[](size_t i) const { return items[i]; }
    T *begin() { return items; }
    T *end() { return items + size(); }
    const T *begin() const { return items; }
    const T *end() const { return items + size(); }

    T *add()
    {
        if (full()) {
            return nullptr;
        }
        return new (static_cast<void *>(&items[count++])) T(); /* as new, whatever was there before */
    }
    T *add(const T &x)
    {
        if (full()) {
            return nullptr;
        }
        items[count] = x;
        return &items[count++];
    }
    template <class Id> T *find(const Id &id) { return const_cast<T *>(static_cast<const List *>(this)->find(id)); }
    template <class Id> const T *find(const Id &id) const /* in a function that receives `const auto &p` */
    {
        static_assert(has_id<T>::value, "o item desta lista não tem um campo id: procure com um for, e tire com remove_at(posição)");
        if constexpr (has_id<T>::value) {
            for (const T &x : *this) {
                if (same_id(x.id, id)) {
                    return &x;
                }
            }
        }
        return nullptr;
    }
    template <class Id> bool remove(const Id &id)
    {
        T *const x = find(id);
        return x != nullptr && remove_at((size_t)(x - items));
    }
    bool remove_at(size_t i)
    {
        const size_t n = size();
        if (i >= n) {
            return false;
        }
        for (; i + 1u < n; i++) {
            items[i] = items[i + 1u];
        }
        new (static_cast<void *>(&items[i])) T();
        count = (uint8_t)i;
        return true;
    }
    void clear()
    {
        while (remove_at(size() - 1u)) {
        }
        count = 0;
    }
};

/* ---- the requests ---------------------------------------------------------------------------------------------------------- */

/* p.from, p.role and p.who, beside the parameters */
struct Who : devui_thing_who_t {
    constexpr Who() : devui_thing_who_t{0, 0, {}} {}
};
struct NoParams {};
struct NoReply {};

/* Where a function that is not `Answer (P &)` is kept, with its own type: 4 B more, only for who writes one. */
template <class P, class A, class F> struct Adapted {
    static inline F function = nullptr;
    static A run(P &p)
    {
        if constexpr (std::is_invocable<F, P &>::value) {
            if constexpr (std::is_void<A>::value || !std::is_void<std::invoke_result_t<F, P &>>::value) {
                return static_cast<A>(function(p));
            } else {
                function(p);
                return P::ok;
            }
        } else {
            if constexpr (std::is_void<A>::value || !std::is_void<std::invoke_result_t<F>>::value) {
                return static_cast<A>(function());
            } else {
                function();
                return P::ok;
            }
        }
    }
};

/* A function of the program for P, which answers A; with A void, whatever it gives back is dropped. */
template <class P, class A> class Function {
    A (*function_)(P &) = nullptr;

    template <class F> void keep(F f)
    {
        Adapted<P, A, F>::function = f;
        function_ = f != nullptr ? &Adapted<P, A, F>::run : nullptr;
    }
    template <class F> using Plain = decltype(+std::declval<F>()); /* of a function, or of a lambda with no auto */
    template <class F, class = void> struct plain : std::false_type {};
    template <class F> struct plain<F, std::void_t<Plain<F>>> : std::is_pointer<Plain<F>> {};

    template <class F, class R> void take(F f)
    {
        if constexpr (std::is_convertible<F, A (*)(P &)>::value) {
            function_ = f;
        } else if constexpr (plain<F>::value) {
            keep(+f);
        } else if constexpr (std::is_convertible<F, R (*)(P &)>::value) {
            keep(static_cast<R (*)(P &)>(f));
        } else if constexpr (std::is_convertible<F, R (*)(const P &)>::value) {
            keep(static_cast<R (*)(const P &)>(f));
        } else if constexpr (std::is_convertible<F, R (*)(P)>::value) {
            keep(static_cast<R (*)(P)>(f));
        } else {
            static_assert(!sizeof(F *), "a função de thing.on não pode capturar variáveis: deixe os [] vazios e use variáveis globais");
        }
    }
    template <class F, class R> void check(F f)
    {
        constexpr bool good = std::is_void<A>::value || std::is_void<R>::value || std::is_same<R, A>::value;
        static_assert(good, "a função de thing.on devolve p.ok, p.later ou um motivo do esquema, ou nada");
        if constexpr (good) {
            take<F, R>(f);
        }
    }

public:
    Function &operator=(std::nullptr_t)
    {
        function_ = nullptr;
        return *this;
    }
    template <class F> Function &operator=(F f)
    {
        if constexpr (std::is_invocable<F, P &>::value) {
            check<F, std::invoke_result_t<F, P &>>(f);
        } else if constexpr (std::is_invocable<F>::value) { /* [] { ... }: it does not look at the request */
            check<F, std::invoke_result_t<F>>(f);
        } else {
            static_assert(!sizeof(F *), "a função de thing.on recebe o pedido: escreva [](auto& p) { ... }");
        }
        return *this;
    }
    explicit operator bool() const { return function_ != nullptr; }
    A operator()(P &p) const { return function_(p); }
};

/* A parameter may be a password: nothing of the request stays in the stack. */
inline void wipe(void *p, size_t n)
{
    for (volatile uint8_t *b = static_cast<volatile uint8_t *>(p); n != 0; n--) {
        *b++ = 0;
    }
}

/* A request over `room`, before it is read. The returns start with what their struct says; the parameters and the Who are written whole
 * by devui_thing_read and devui_thing_asker. Not `P p;`: with a NAN in P, GCC copies it from a constant, which is RAM in the ESP8266 (208 B
 * in the set of a HeatLatch). Left there: a list of the returns whose items are only numbers, when it has up to 64 B. */
template <class P> P &fresh(void *room)
{
    if constexpr (std::is_same<typename P::Reply, NoReply>::value) {
        memset(room, 0, sizeof(P));
        return *std::launder(static_cast<P *>(room));
    } else {
        return *new (room) P;
    }
}

/* thing.on.<action> and thing.on.set. P has the parameters, the Who, the Answer and, with returns, the `reply`. */
template <class P> struct On : Function<P, typename P::Answer> {
    using Function<P, typename P::Answer>::operator=;
#if defined(__GNUC__)
    __attribute__((noinline)) /* the parameters of one action are not in the stack of the others */
#endif
    uint16_t run(devui_thing_call_t *c) const
    {
        if (!*this) {
            return DEVUI_THING_NONE;
        }
        if constexpr (sizeof(P) > DEVUI_THING_STACK) {
            void *const room = devui_thing_borrow(sizeof(P));
            if (room == nullptr) {
                return DEVUI_THING_BUSY;
            }
            const uint16_t answer = ask(c, fresh<P>(room));
            devui_thing_give_back(room, sizeof(P));
            return answer;
        } else {
            alignas(P) uint8_t room[sizeof(P)];
            const uint16_t answer = ask(c, fresh<P>(room));
            wipe(room, sizeof room);
            return answer;
        }
    }

private:
    uint16_t ask(devui_thing_call_t *c, P &p) const
    {
        if constexpr (!std::is_same<typename P::Params, NoParams>::value) {
            if (!devui_thing_read(c, static_cast<typename P::Params *>(&p))) {
                return DEVUI_THING_LOST;
            }
        }
        devui_thing_asker(c, static_cast<Who *>(&p));
        uint16_t answer = (*this)(p);
        if constexpr (!std::is_same<typename P::Reply, NoReply>::value) {
            if (answer == 0u && !devui_thing_returns(c, &p.reply)) {
                answer = DEVUI_THING_LOST;
            }
        }
        return answer;
    }
};

/* thing.on.changed: with the state, already changed */
template <class S> struct Changed : Function<S, void> {
    using Function<S, void>::operator=;
    uint16_t run(S &state) const
    {
        if (!*this) {
            return DEVUI_THING_NONE;
        }
        (*this)(state);
        return 0;
    }
};

/* ---- the start --------------------------------------------------------------------------------------------------------------- */

/* "2026-12-29 14:05": when the file that calls begin was compiled, the firmware's version for who gives none. */
struct Built {
    char text[17] = {};
    constexpr Built(const char *date, const char *time)
    {
        const char *const months = "JanFebMarAprMayJunJulAugSepOctNovDec";
        int m = 0;
        while (m < 11 && (months[3 * m] != date[0] || months[3 * m + 1] != date[1] || months[3 * m + 2] != date[2])) {
            m++;
        }
        const char s[] = {date[7], date[8], date[9], date[10], '-', (char)('0' + (m + 1) / 10), (char)('0' + (m + 1) % 10), '-',
                          date[4] == ' ' ? '0' : date[4], date[5], ' ', time[0], time[1], ':', time[3], time[4]};
        for (int i = 0; i < 16; i++) {
            text[i] = s[i];
        }
    }
};
static constexpr Built built{__DATE__, __TIME__}; /* one a file, on purpose: the date is of the sketch's */

/* What every thing has besides its state and its actions. */
template <const devui_thing_contract_t &C> struct Thing {
#ifdef DEVUI_THING_ARDUINO
    static constexpr DevUIClass &tf = DevUI; /* the rest of the SDK */
#endif
    /* `key`, the product's (pk_...). With no `fw_version`: the project's, on the ESP-IDF, or `when`, the compilation's. True: the
     * SDK started. */
    static bool begin(const char *key = nullptr, const char *fw_version = nullptr, const Built &when = built)
    {
        const devui_thing_options o = {DEVUI_THING_ABI, key, fw_version, when.text, nullptr};
        return devui_thing_begin(&C, &o) == 0;
    }
    /* with a whole devui_config_t */
    template <class Config, class = decltype(std::declval<const Config &>().project_key)>
    static bool begin(const Config &cfg, const char *fw_version = nullptr, const Built &when = built)
    {
        const char *own = cfg.fw_version != nullptr && cfg.fw_version[0] != 0 ? cfg.fw_version : fw_version;
        const devui_thing_options o = {DEVUI_THING_ABI, cfg.project_key, own, when.text, &cfg};
        return devui_thing_begin(&C, &o) == 0;
    }
#ifdef DEVUI_THING_ARDUINO
    /* with the page in the firmware: DEVUI_BUNDLE, of devui_bundle.h */
    static bool begin(const DevUIBundle &ui, const char *key = nullptr, const char *fw_version = nullptr, const Built &when = built)
    {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
        devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
#pragma GCC diagnostic pop
        cfg.bundle = ui.bundle;
        cfg.bundle_size = ui.bundle_size;
        cfg.manifest = ui.manifest;
        cfg.manifest_size = ui.manifest_size;
        cfg.bundle_sig = ui.bundle_sig;
        cfg.bundle_sig_size = ui.bundle_sig != nullptr ? 72u : 0u; /* DEVUI_BUNDLE_SIG_LEN */
        cfg.project_key = key;
        cfg.fw_version = fw_version;
        return begin(cfg, nullptr, when);
    }
#endif
    /* Publishes what changed and serves the requests; with wait_ms, then sleeps until a request comes, up to it. */
    static void loop() { devui_thing_loop(&C); }
    static void loop(uint32_t wait_ms) { devui_thing_wait(&C, wait_ms); }
};

} /* namespace tf */

#endif

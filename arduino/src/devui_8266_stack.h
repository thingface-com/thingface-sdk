#ifndef DEVUI_8266_STACK_H
#define DEVUI_8266_STACK_H

/* BearSSL's stack in the ESP8266 port (devui_esp8266.cpp, decision 26 of 18/10): a second stack of the port's own, in
 * the heap while the port needs it, on which its thunks (DEVUI_8266_THUNK, in the port) run BearSSL's deep calls: the engine's
 * eight entry points, which verify the server's chain and compute the key exchange inside them, its flush and the
 * client's reset (tests/test_bssl_stack_8266.py), and the port's ECDSA.
 *
 * Why not the core's (StackThunk.cpp, 6,200 B): its size is a #define of the core (3.1.2) with no flag, no weak symbol
 * and no -D that moves it, and the worst handshake measured on a test board (a leaf signed by an anchor directly: the key
 * exchange and the signature's check in one call) left 260 B of it untouched, with the Wi-Fi's interrupts on top (they
 * run on the stack they find). This one is DEVUI_8266_BSSL_STACK bytes; the port no longer takes the core's, so an app
 * that does not use WiFiClientSecure pays this one instead of the core's. One that does keeps the core's for its own
 * TLS, untouched, and pays both while both are up: the two never meet (separate globals, separate thunks, one thread).
 * The core's postmortem knows loop()'s stack and its own second one, not this: an exception inside BearSSL is reported
 * as "ctx: sys", with the DRAM dumped from this stack up to its end (tens of KB at 115,200 bd, which the hardware
 * watchdog may cut); the guard's failure is reported from the caller's stack (the thunk goes back to it first).
 *
 * The guard (decision 27 of 19/10): DEVUI_8266_BSSL_GUARD bytes below the stack, in the same block, painted with it
 * and checked whole (stack_guard_ok) at each thunk's way out and, inside one of BearSSL's calls, after each step the
 * port sees: its callbacks of the chain and each multiplication of points, of the engine's and the chain's curves (the
 * port's EC_GUARDED) and of the device's own key, in its signature, its public key and its checks (EC_P256_GUARDED,
 * decision 30 of 19/10). The message goes to UART0 and UART1, as the core's postmortem (decision 32). An overflow of up
 * to that much writes in the guard only. A deeper one has also written the heap below, and the heap is in use inside
 * the call: the Wi-Fi's interrupts allocate (umm_malloc), and BearSSL reads its own context there; so it is caught at
 * the step that made it, before the rest of the call. On a test board (19/10, a stack of 4,096 B, an overflow of ~1.8 KB
 * at the key exchange): the canary of one word that was checked until then caught 2 of 6 (the others: exception 3 in
 * umm_malloc, in sys, or the hardware watchdog); the whole guard at the thunks' way out, 3 of 10 (the others: the
 * same, or exception 28 inside BearSSL); with the checks after each curve, 20 of 20, "ctx: cont". Two holes stay: a
 * call of BearSSL that yields inside (optimistic_yield in ec_prime_i15, the generic curves P-384 and P-521) lets the
 * sys context run before the step returns, and a frame larger than the guard may skip it whole.
 *
 * Two sizes (the memory's review of 26/11/2026, decisions M1, M3 and M4 of the hub's proposal
 * 2026-11-26-ram-do-sdk-reducao): the handshake and the P-256 take DEVUI_8266_BSSL_STACK bytes, and a connection that
 * is up holds DEVUI_8266_BSSL_STACK_ONLINE only. Measured on a test board (ESP8266EX at 160 MHz, the production gateway,
 * AES-128-GCM): the handshake used 5,580 to 5,980 B in ten openings; the records of a connection that is up, 1,036 B
 * idle and 1,512 B under 4 tabs at 15 messages a second with the board's echo to all of them (the Wi-Fi's interrupts on
 * top); the firmware's Ed25519, 1.9 KB (T37.4). So the big stack sat in the heap for the connection's whole life with
 * 5.6 KB of it never written again. stack_resize swaps the block held for one of another size, with no thunk running:
 * the port shrinks it once the HELLO_ACK came, and grows it again for each P-256 after that (an owner's signature, the
 * factory reset's UNPAIR), which are rare; the Ed25519 fits the small one.
 *
 * Apart from the port so the PC runs it (tests/arduino/test_stack8266.cpp): the reference count, the paint, the
 * high-water mark, the guard, the resize. The thunks are Xtensa and live in the port; they read the three words at the
 * start of Stack (bot, top, save) by their offsets below, so the layout is fixed. */

#include <stddef.h>
#include <stdint.h>

#ifndef DEVUI_8266_BSSL_STACK
#define DEVUI_8266_BSSL_STACK 7168u /* the measured peak of 5,940 B, with 1.2 KB to spare (decision 26 of 18/10) */
#endif
/* The stack a connection holds once it is up (the TLS records, and the firmware's Ed25519): twice the 1,512 B the
 * records took under load, and the Ed25519's 1.9 KB with an interrupt on top. A build may set another (a multiple of 4,
 * at most DEVUI_8266_BSSL_STACK); below 2,560 B the Ed25519 of an OTA grows the stack as the P-256 does. */
#ifndef DEVUI_8266_BSSL_STACK_ONLINE
#define DEVUI_8266_BSSL_STACK_ONLINE 3072u
#endif
#ifndef DEVUI_8266_BSSL_GUARD
#define DEVUI_8266_BSSL_GUARD 256u /* below the stack, in the same block (decision 27 of 19/10) */
#endif
/* what the firmware's Ed25519 asks of the stack it runs on: its 1.9 KB and an interrupt (the test setup saw 476 B of them) */
#define DEVUI_8266_ED25519_STACK 2560u

/* the offsets of Stack's first three words, which the thunks read (the ESP8266's pointers have 4 B) */
#define DEVUI_8266_STK_BOT 0
#define DEVUI_8266_STK_TOP 4
#define DEVUI_8266_STK_SAVE 8

namespace devui8266 {

constexpr uint32_t STK_PAINT = 0xdeadbeefu; /* the paint, of the stack and of the guard below it */

struct Stack {
    uint32_t *bot;  /* the block's lowest word, the guard's first; null while nobody holds the stack */
    uint32_t *top;  /* the stack pointer a thunk starts from: 16-B aligned, below the block's end */
    uint32_t *save; /* the caller's stack pointer while a thunk runs on this stack; null otherwise */
    uint32_t refs;
    uint32_t words; /* the stack's, above the guard */
    uint32_t guard; /* the guard's words, from bot up */
};

/* The guard and a stack of that size in one block of the heap, painted, as st's; false when the heap had no block of
 * that size: st is left as it was. */
inline bool stack_install(Stack &st, void *(*alloc)(size_t), uint32_t bytes, uint32_t guard_bytes)
{
    uint32_t words = bytes / 4u, guard = guard_bytes / 4u, all = words + guard;
    uint32_t *p = words >= 8u ? static_cast<uint32_t *>(alloc((size_t)all * 4u)) : nullptr;
    if (p == nullptr) {
        return false;
    }
    for (uint32_t i = 0; i < all; i++) {
        p[i] = STK_PAINT;
    }
    st.bot = p;
    st.words = words;
    st.guard = guard;
    /* the last word stays above the first frame, as the core's; the ABI wants the stack pointer on 16 B */
    st.top = reinterpret_cast<uint32_t *>(reinterpret_cast<uintptr_t>(p + all - 1) & ~static_cast<uintptr_t>(15));
    st.save = nullptr;
    return true;
}

/* Take a reference; the first allocates the guard and the stack in one block and paints both. false when the heap had
 * no block of that size: nothing is held, and the caller fails what it was doing (the core's aborts the sketch). */
inline bool stack_add_ref(Stack &st, void *(*alloc)(size_t), uint32_t bytes = DEVUI_8266_BSSL_STACK,
                          uint32_t guard_bytes = DEVUI_8266_BSSL_GUARD)
{
    if (st.refs == 0 && !stack_install(st, alloc, bytes, guard_bytes)) {
        return false;
    }
    st.refs++;
    return true;
}

/* The stack's size, above the guard; 0 with none. */
inline uint32_t stack_bytes(const Stack &st)
{
    return st.bot != nullptr ? st.words * 4u : 0u;
}

/* The stack held, swapped for one of another size (the guard's size kept), with the references as they were: true when
 * the stack has that size now. The old block goes back to the heap first, so the new one may take its place and the
 * two never add up (the heap of a board that is online has no room for both); the new one is freshly painted, so the
 * high-water mark counts from here. false with no stack held, with a thunk running on it (save), or when the heap had
 * no block for the new size: then a block of the old size is taken again, which was there a moment before; when even
 * that one is refused (an interrupt of the Wi-Fi took the room meanwhile), nobody has a stack (stack_bytes 0) and the
 * caller must end what runs on it before any thunk is called. */
inline bool stack_resize(Stack &st, void *(*alloc)(size_t), void (*release)(void *), uint32_t bytes)
{
    if (st.refs == 0 || st.bot == nullptr || st.save != nullptr) {
        return false;
    }
    if (st.words == bytes / 4u) {
        return true;
    }
    uint32_t old_bytes = st.words * 4u, guard_bytes = st.guard * 4u;
    release(st.bot);
    st.bot = st.top = nullptr;
    st.words = st.guard = 0;
    if (stack_install(st, alloc, bytes, guard_bytes)) {
        return true;
    }
    (void)stack_install(st, alloc, old_bytes, guard_bytes);
    return false;
}

/* Drop a reference; the last frees the stack. One with no reference held does nothing. */
inline void stack_del_ref(Stack &st, void (*release)(void *))
{
    if (st.refs == 0) {
        return;
    }
    if (--st.refs == 0) {
        release(st.bot);
        st.bot = st.top = st.save = nullptr;
        st.words = st.guard = 0;
    }
}

/* The bytes used at most since the stack was taken, counted as the core counts its own (stack_thunk_get_max_usage):
 * from the lowest word written (the paint counted from the block's bottom up) to the block's end. More than the
 * stack's size once a call went into the guard. 0 with no stack. */
inline uint32_t stack_max_usage(const Stack &st)
{
    if (st.bot == nullptr) {
        return 0;
    }
    uint32_t all = st.words + st.guard, n = 0;
    while (n < all && st.bot[n] == STK_PAINT) {
        n++;
    }
    return (all - n) * 4u;
}

/* The bytes of the stack untouched since it was taken: what never ran on it. 0 once a call went into the guard, and
 * with no stack. */
inline uint32_t stack_spare(const Stack &st)
{
    uint32_t used = stack_max_usage(st), size = st.words * 4u;
    return used >= size ? 0 : size - used;
}

/* The guard, every word of it, which each thunk checks on its way out: false once anything ran below the stack */
inline bool stack_guard_ok(const Stack &st)
{
    if (st.bot == nullptr) {
        return true;
    }
    uint32_t bad = 0;
    for (uint32_t i = 0; i < st.guard; i++) {
        bad |= st.bot[i] ^ STK_PAINT;
    }
    return bad == 0;
}

/* A stack pointer on the second stack from bot to top, as the core's postmortem tells one on its own (above the
 * lowest word, at most the top); false with none (the core's getters give 0 and 0 then). The port's poll
 * asks it of the core's stack: an app's WiFiClientSecure inside a call of the core's BearSSL that yields
 * (optimistic_yield, each 10 ms of the curves of ec_prime_i15: P-384 and P-521), and the yield runs the recurrent
 * functions there. */
inline bool stack_holds(uintptr_t sp, uintptr_t bot, uintptr_t top)
{
    return sp > bot && sp <= top;
}

} // namespace devui8266

#endif

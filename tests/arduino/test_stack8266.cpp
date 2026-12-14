/* BearSSL's stack in the ESP8266 port (arduino/src/devui_8266_stack.h) on the PC (decision 26 of 18/10): what does not
 * depend on the Xtensa (the thunks themselves run on the board only).
 *
 *   - the first reference allocates DEVUI_8266_BSSL_STACK bytes and the guard below them (DEVUI_8266_BSSL_GUARD,
 *     decision 27 of 19/10) in one block and paints it; the top is 16-B aligned, inside the block, below its last
 *     word; the next references neither allocate nor repaint;
 *   - the last reference frees the same buffer, once; a drop with none held does nothing;
 *   - a heap with no block of that size: nothing held, nothing to free, and the next attempt can still take it;
 *   - the spare (the paint from the bottom up) and the high-water mark, as the core counts its own;
 *   - the guard, every word of it: a write anywhere in it fails it, the lowest word kept (the canary of before, which
 *     a frame that went past it without writing it let through), and a stack used to its last word does not;
 *   - a stack pointer on a second stack, as the core's postmortem tells one (stack_holds: the port's poll skips its
 *     turn on the core's, under an app's WiFiClientSecure that yields);
 *   - the resize (the memory's review of 26/11/2026): the stack held swapped for one of another size, the old block
 *     freed before the new one is asked for, the references and the guard's size kept, the new block painted (the
 *     high-water mark starts again); refused with no stack, with a thunk running, and by a heap with no block of the
 *     new size, which gets the old size back; and a heap that refuses that one too leaves no stack, the references
 *     held, for the caller to end what it ran. */

#include "devui_8266_stack.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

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

int allocs = 0, frees = 0;
size_t last_size = 0;
void *last_freed = nullptr;
bool refuse = false;
size_t refuse_above = 0; /* not 0: a block above this many bytes is refused (a heap with room for the small stack only) */
bool held = false;       /* a block is out: the heap of a board that is online has no room for two stacks at once */
int overlaps = 0;        /* blocks asked for while one was out */
alignas(16) unsigned char arena[DEVUI_8266_BSSL_STACK + DEVUI_8266_BSSL_GUARD + 64];
constexpr uint32_t G = DEVUI_8266_BSSL_GUARD / 4u; /* the guard's words */
size_t arena_shift = 4; /* the heap's blocks on 4 or 8 B, not 16: the top is aligned by the port */

void *t_alloc(size_t n)
{
    allocs++;
    last_size = n;
    if (held) {
        overlaps++;
    }
    if (refuse || (refuse_above != 0 && n > refuse_above) || n + arena_shift > sizeof arena) {
        return nullptr;
    }
    held = true;
    std::memset(arena, 0x11, sizeof arena);
    return arena + arena_shift;
}

void t_free(void *p)
{
    frees++;
    last_freed = p;
    held = false;
}

void reset_counts()
{
    allocs = frees = 0;
    last_size = 0;
    last_freed = nullptr;
    refuse = false;
    refuse_above = 0;
    held = false;
    overlaps = 0;
}

void test_take_and_drop()
{
    Stack st = {};
    reset_counts();
    CHECK(stack_add_ref(st, t_alloc));
    /* the stack and the guard below it, one block */
    CHECK(allocs == 1 && last_size == (DEVUI_8266_BSSL_STACK / 4u) * 4u + G * 4u);
    CHECK(G == 64u); /* 256 B by default */
    CHECK(st.refs == 1 && st.bot == reinterpret_cast<uint32_t *>(arena + arena_shift) && st.save == nullptr);
    CHECK(st.words == DEVUI_8266_BSSL_STACK / 4u && st.guard == G);
    const uint32_t all = st.words + st.guard;
    bool painted = true;
    for (uint32_t i = 0; i < all; i++) {
        painted = painted && st.bot[i] == STK_PAINT;
    }
    CHECK(painted);
    CHECK(reinterpret_cast<uintptr_t>(st.top) % 16u == 0);
    CHECK(st.top >= st.bot + st.guard && st.top <= st.bot + all - 1);
    CHECK(st.bot + all - 1 - st.top < 4); /* at most 12 B of the end lost to the alignment */
    CHECK(stack_spare(st) == st.words * 4u && stack_max_usage(st) == 0 && stack_guard_ok(st));

    /* a second reference (the HELLO's signature while the connection holds the stack): no new block, no repaint */
    st.bot[all - 2] = 0x12345678u;
    CHECK(stack_add_ref(st, t_alloc));
    CHECK(allocs == 1 && st.refs == 2 && st.bot[all - 2] == 0x12345678u);
    stack_del_ref(st, t_free);
    CHECK(frees == 0 && st.refs == 1 && st.bot != nullptr);
    stack_del_ref(st, t_free);
    CHECK(frees == 1 && last_freed == arena + arena_shift && st.refs == 0);
    CHECK(st.bot == nullptr && st.top == nullptr && st.save == nullptr && st.words == 0 && st.guard == 0);
    stack_del_ref(st, t_free); /* none held */
    CHECK(frees == 1 && st.refs == 0);
    CHECK(stack_spare(st) == 0 && stack_max_usage(st) == 0 && stack_guard_ok(st));

    /* taken again: painted again (the high-water mark is per taking, as the core's) */
    CHECK(stack_add_ref(st, t_alloc));
    CHECK(allocs == 2 && st.bot[all - 2] == STK_PAINT && stack_max_usage(st) == 0);
    stack_del_ref(st, t_free);
    CHECK(frees == 2);

    /* a first taking starts with no caller saved, whatever the word held (a thunk reads it to tell a nested call) */
    st.save = st.top = reinterpret_cast<uint32_t *>(arena);
    CHECK(stack_add_ref(st, t_alloc) && st.save == nullptr && st.top != reinterpret_cast<uint32_t *>(arena));
    stack_del_ref(st, t_free);
}

void test_no_memory()
{
    Stack st = {};
    reset_counts();
    refuse = true;
    CHECK(!stack_add_ref(st, t_alloc));
    CHECK(st.refs == 0 && st.bot == nullptr && st.top == nullptr);
    stack_del_ref(st, t_free); /* the caller's drop after a failed take must not free */
    CHECK(frees == 0);
    refuse = false;
    CHECK(stack_add_ref(st, t_alloc) && st.refs == 1);
    stack_del_ref(st, t_free);
    CHECK(frees == 1);
    /* a size below a frame's worth is refused without asking the heap */
    reset_counts();
    CHECK(!stack_add_ref(st, t_alloc, 16));
    CHECK(allocs == 0 && st.refs == 0);
    /* the guard counts in the block asked: a heap with room for the stack only refuses both */
    reset_counts();
    CHECK(!stack_add_ref(st, t_alloc, static_cast<uint32_t>(sizeof arena - arena_shift - 8u), 64u));
    CHECK(allocs == 1 && st.refs == 0 && st.bot == nullptr);
}

void test_high_water()
{
    Stack st = {};
    reset_counts();
    CHECK(stack_add_ref(st, t_alloc));
    uint32_t *base = st.bot + st.guard; /* the stack's lowest word, above the guard */
    /* a call ran down to word 65 (the stack grows down from top): 65 words of paint left at the bottom */
    for (uint32_t *p = st.top; p >= base + 65; p--) {
        *p = 0;
    }
    CHECK(stack_spare(st) == 65u * 4u);
    CHECK(stack_max_usage(st) == st.words * 4u - 65u * 4u);
    CHECK(stack_guard_ok(st));
    /* a word above the lowest written keeps the paint by chance: the count stops at the first written from below */
    base[30] = 0;
    CHECK(stack_spare(st) == 30u * 4u);
    /* the whole stack, to its last word: no overflow, the guard untouched */
    base[0] = 0;
    CHECK(stack_spare(st) == 0 && stack_max_usage(st) == st.words * 4u && stack_guard_ok(st));
    stack_del_ref(st, t_free);
}

/* The guard (decision 27 of 19/10): a write in any of its words fails it, and what used it is counted past the stack */
void test_guard()
{
    for (uint32_t w = 0; w < G; w++) {
        Stack st = {};
        reset_counts();
        CHECK(stack_add_ref(st, t_alloc));
        st.bot[w] = 0;
        CHECK(!stack_guard_ok(st));
        CHECK(stack_spare(st) == 0 && stack_max_usage(st) == (st.words + st.guard - w) * 4u);
        stack_del_ref(st, t_free);
    }
    /* the test case (19/10, a stack of 4,096 B): a frame went past the lowest word without writing it, as the guard's
     * middle written alone; the lowest word and the paint above it intact */
    Stack st = {};
    reset_counts();
    CHECK(stack_add_ref(st, t_alloc, 4096u));
    CHECK(st.guard == G && last_size == 4096u + G * 4u);
    st.bot[G / 2] = 0x40100b35u;
    CHECK(st.bot[0] == STK_PAINT && !stack_guard_ok(st));
    /* a word written with the paint's value is no write the guard can tell (the paint's limit, as the core's) */
    st.bot[G / 2] = STK_PAINT;
    CHECK(stack_guard_ok(st));
    stack_del_ref(st, t_free);
    /* with no guard asked, nothing to fail */
    reset_counts();
    CHECK(stack_add_ref(st, t_alloc, 4096u, 0u));
    CHECK(st.guard == 0 && last_size == 4096u && stack_guard_ok(st));
    st.bot[0] = 0;
    CHECK(stack_guard_ok(st) && stack_max_usage(st) == 4096u);
    stack_del_ref(st, t_free);
}

void test_resize()
{
    const uint32_t small = DEVUI_8266_BSSL_STACK_ONLINE, big = DEVUI_8266_BSSL_STACK;
    Stack st = {};
    reset_counts();
    CHECK(small < big && small % 4u == 0 && DEVUI_8266_ED25519_STACK <= small);
    /* nothing to resize with no stack held */
    CHECK(!stack_resize(st, t_alloc, t_free, small) && allocs == 0 && frees == 0);
    CHECK(stack_bytes(st) == 0);
    /* the big one, used, then the small one in its place: the old block freed first, the new one painted */
    CHECK(stack_add_ref(st, t_alloc) && stack_bytes(st) == big);
    st.bot[st.guard + 10] = 0; /* a frame went this deep */
    CHECK(stack_max_usage(st) == big - 40u);
    CHECK(stack_resize(st, t_alloc, t_free, small));
    CHECK(frees == 1 && allocs == 2 && last_size == small + G * 4u);
    CHECK(overlaps == 0); /* the old block went back before the new one was asked for: the two never add up */
    CHECK(st.refs == 1 && stack_bytes(st) == small && st.guard == G && st.save == nullptr);
    CHECK(stack_max_usage(st) == 0 && stack_spare(st) == small && stack_guard_ok(st));
    CHECK(reinterpret_cast<uintptr_t>(st.top) % 16u == 0 && st.top <= st.bot + st.guard + st.words - 1);
    /* the same size again: nothing moves */
    CHECK(stack_resize(st, t_alloc, t_free, small) && frees == 1 && allocs == 2);
    /* a second reference does not stop it (the port resizes for a curve, then counts the reference), and is kept */
    CHECK(stack_add_ref(st, t_alloc) && st.refs == 2 && allocs == 2);
    CHECK(stack_resize(st, t_alloc, t_free, big) && st.refs == 2 && stack_bytes(st) == big);
    CHECK(frees == 2 && allocs == 3 && last_size == big + G * 4u);
    stack_del_ref(st, t_free);
    CHECK(st.refs == 1 && frees == 2);
    /* never with a thunk running on it */
    st.save = reinterpret_cast<uint32_t *>(arena);
    CHECK(!stack_resize(st, t_alloc, t_free, small) && frees == 2 && allocs == 3 && stack_bytes(st) == big);
    st.save = nullptr;
    /* a heap with no block for the big one: the small one is taken again, the references kept */
    CHECK(stack_resize(st, t_alloc, t_free, small) && stack_bytes(st) == small);
    reset_counts();
    refuse_above = small + G * 4u;
    CHECK(!stack_resize(st, t_alloc, t_free, big));
    CHECK(frees == 1 && allocs == 2 && last_size == small + G * 4u);
    CHECK(st.refs == 1 && stack_bytes(st) == small && st.guard == G && stack_max_usage(st) == 0);
    /* a heap that refuses even the size it had: nobody has a stack, and the last reference frees nothing more */
    reset_counts();
    refuse = true;
    CHECK(!stack_resize(st, t_alloc, t_free, big));
    CHECK(frees == 1 && allocs == 2);
    CHECK(st.refs == 1 && stack_bytes(st) == 0 && st.bot == nullptr && st.top == nullptr);
    CHECK(stack_max_usage(st) == 0 && stack_guard_ok(st));
    CHECK(!stack_resize(st, t_alloc, t_free, small) && allocs == 2); /* nothing to resize */
    stack_del_ref(st, t_free);
    CHECK(st.refs == 0 && frees == 2 && last_freed == nullptr);
    CHECK(overlaps == 0);
    /* and the next reference takes one as ever */
    reset_counts();
    CHECK(stack_add_ref(st, t_alloc, small) && stack_bytes(st) == small && st.refs == 1);
    stack_del_ref(st, t_free);
}

void test_alignment()
{
    for (size_t shift = 0; shift < 16; shift += 4) {
        Stack st = {};
        reset_counts();
        arena_shift = shift;
        CHECK(stack_add_ref(st, t_alloc));
        CHECK(reinterpret_cast<uintptr_t>(st.top) % 16u == 0);
        CHECK(st.top <= st.bot + st.guard + st.words - 1 && st.top > st.bot + st.guard + st.words - 5);
        stack_del_ref(st, t_free);
    }
    arena_shift = 4;
}

void test_holds()
{
    const uintptr_t bot = 0x3ffef000u, top = bot + 6196u;
    CHECK(stack_holds(top, bot, top));            /* the first frame starts at the top */
    CHECK(stack_holds(top - 16u, bot, top));      /* a frame below it */
    CHECK(stack_holds(bot + 4u, bot, top));       /* down to the word above the canary */
    CHECK(!stack_holds(bot, bot, top));           /* the canary's word is no frame's (the postmortem's bound) */
    CHECK(!stack_holds(top + 4u, bot, top));      /* loop()'s, just above */
    CHECK(!stack_holds(bot - 16u, bot, top));     /* the heap below */
    CHECK(!stack_holds(0x3fffeff0u, bot, top));   /* the cont stack */
    CHECK(!stack_holds(0x3fffeff0u, 0, 0));       /* no stack held: the core's getters give 0 and 0 */
    CHECK(!stack_holds(0, 0, 0));
}

} // namespace

int main()
{
    test_take_and_drop();
    test_no_memory();
    test_high_water();
    test_guard();
    test_alignment();
    test_resize();
    test_holds();
    if (failures != 0) {
        std::fprintf(stderr, "test_stack8266: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("test_stack8266: ok\n");
    return 0;
}

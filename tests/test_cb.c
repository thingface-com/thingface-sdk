/* The app's callbacks swapped while the SDK's task calls them (devui_cb.h; the race found by F1 T3.1), with real
 * threads: the pair always together, devui_cb_put waiting for a call of an earlier pair in another thread (and only
 * for an earlier one), no wait from inside a callback, and a stress of swaps against two dispatchers, meant for
 * ThreadSanitizer too (the tsan job of the CI); and a group with no threads (devui_sync_t all NULL). A hang is a
 * failure: the waits have a deadline and the test exits. */

#define _POSIX_C_SOURCE 200809L

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "devui/devui_cb.h"
#include "devui_test.h"

/* --- the threads of the test as a devui_sync_t ------------------------------------------------------------------- */

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_key_t me_key;

static void s_lock(void *ctx)
{
    (void)ctx;
    pthread_mutex_lock(&mu);
}

static void s_unlock(void *ctx)
{
    (void)ctx;
    pthread_mutex_unlock(&mu);
}

/* each thread's identity: an address on its own stack, set when it starts (thread_init) */
static void *s_self(void *ctx)
{
    void *me = pthread_getspecific(me_key);
    (void)ctx;
    if (me == NULL) {
        fprintf(stderr, "a thread without thread_init\n");
        abort();
    }
    return me;
}

static void s_pause(void *ctx)
{
    (void)ctx;
    sched_yield();
}

static devui_cb_group_t g = {.sync = {.lock = s_lock, .unlock = s_unlock, .self = s_self, .pause = s_pause}};

static void thread_init(void *stack_mark)
{
    pthread_setspecific(me_key, stack_mark);
}

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void sleep_ms(int ms)
{
    struct timespec t = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L};
    nanosleep(&t, NULL);
}

/* true once *f is set, false if ms pass first */
static int wait_set(atomic_int *f, int ms)
{
    int64_t end = now_ms() + ms;
    while (atomic_load(f) == 0) {
        if (now_ms() > end) {
            return 0;
        }
        sleep_ms(1);
    }
    return 1;
}

/* a thread that never came back: the test cannot join it, so it ends here */
static void hung(const char *what)
{
    fprintf(stderr, "test_cb: %s did not return (a wait with no end)\n", what);
    _exit(1);
}

typedef void (*app_cb_t)(void *ctx);

static void call_slot(devui_cb_slot_t *slot)
{
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *ctx;
    if (devui_cb_begin(&g, slot, &call, &fn, &ctx)) {
        ((app_cb_t)fn)(ctx);
        devui_cb_end(&g, &call);
    }
}

/* --- one thread: the pair, NULL, the generation, the list of calls ----------------------------------------------- */

static int ctx_a, ctx_b;
static atomic_int seen_a, seen_b;

static void count_a(void *ctx)
{
    CHECK(ctx == &ctx_a);
    atomic_fetch_add(&seen_a, 1);
}

static void count_b(void *ctx)
{
    CHECK(ctx == &ctx_b);
    atomic_fetch_add(&seen_b, 1);
}

static void test_single(void)
{
    devui_cb_slot_t slot = {0};
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *ctx;
    CHECK(!devui_cb_begin(&g, &slot, &call, &fn, &ctx));
    CHECK(g.calls == NULL);
    devui_cb_put(&g, &slot, (devui_cb_fn_t)count_a, &ctx_a);
    CHECK(slot.gen == 1);
    CHECK(devui_cb_begin(&g, &slot, &call, &fn, &ctx));
    CHECK(fn == (devui_cb_fn_t)count_a && ctx == &ctx_a);
    CHECK(g.calls == &call && call.gen == 1 && call.slot == &slot);
    devui_cb_end(&g, &call);
    CHECK(g.calls == NULL);
    devui_cb_put(&g, &slot, (devui_cb_fn_t)count_b, &ctx_b);
    call_slot(&slot);
    CHECK(atomic_load(&seen_b) == 1 && atomic_load(&seen_a) == 0);
    devui_cb_put(&g, &slot, NULL, NULL);
    CHECK(!devui_cb_begin(&g, &slot, &call, &fn, &ctx));
    CHECK(slot.gen == 3);
    /* two calls in progress at once, ended out of order: the list keeps the other */
    {
        devui_cb_call_t c1, c2;
        devui_cb_put(&g, &slot, (devui_cb_fn_t)count_a, &ctx_a);
        CHECK(devui_cb_begin(&g, &slot, &c1, &fn, &ctx));
        CHECK(devui_cb_begin(&g, &slot, &c2, &fn, &ctx));
        devui_cb_end(&g, &c1);
        CHECK(g.calls == &c2 && c2.next == NULL);
        devui_cb_end(&g, &c2);
        CHECK(g.calls == NULL);
    }
}

/* --- a port of one thread: devui_sync_t all NULL (decision of 16/10, item 12a) ----------------------------------- */

static devui_cb_group_t g0; /* zeroed: no lock, no self, no pause */
static devui_cb_slot_t slot_0;

static void call_slot0(devui_cb_slot_t *slot)
{
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *ctx;
    if (devui_cb_begin(&g0, slot, &call, &fn, &ctx)) {
        ((app_cb_t)fn)(ctx);
        devui_cb_end(&g0, &call);
    }
}

/* a callback of the group with no threads that puts another pair in its own slot: no wait, the next call is B's */
static void swap0_to_b(void *ctx)
{
    CHECK(ctx == &ctx_a);
    devui_cb_put(&g0, &slot_0, (devui_cb_fn_t)count_b, &ctx_b);
    atomic_fetch_add(&seen_a, 1);
}

static void test_no_threads(void)
{
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *ctx;
    int a = atomic_load(&seen_a), b = atomic_load(&seen_b);
    CHECK(!devui_cb_begin(&g0, &slot_0, &call, &fn, &ctx));
    devui_cb_put(&g0, &slot_0, (devui_cb_fn_t)count_a, &ctx_a);
    CHECK(slot_0.gen == 1 && slot_0.fn == (devui_cb_fn_t)count_a && slot_0.ctx == &ctx_a);
    CHECK(devui_cb_begin(&g0, &slot_0, &call, &fn, &ctx));
    CHECK(fn == (devui_cb_fn_t)count_a && ctx == &ctx_a);
    CHECK(g0.calls == NULL); /* nobody can wait for a call: no list */
    ((app_cb_t)fn)(ctx);
    devui_cb_end(&g0, &call);
    CHECK(atomic_load(&seen_a) == a + 1);
    devui_cb_put(&g0, &slot_0, (devui_cb_fn_t)swap0_to_b, &ctx_a);
    call_slot0(&slot_0); /* swaps from inside */
    CHECK(atomic_load(&seen_a) == a + 2);
    CHECK(slot_0.gen == 3);
    call_slot0(&slot_0);
    CHECK(atomic_load(&seen_b) == b + 1 && atomic_load(&seen_a) == a + 2);
    devui_cb_put(&g0, &slot_0, NULL, NULL);
    CHECK(!devui_cb_begin(&g0, &slot_0, &call, &fn, &ctx) && fn == NULL);
    CHECK(slot_0.gen == 4 && g0.calls == NULL);
}

/* --- a devui_sync_t half set: refused, never a lock by halves ----------------------------------------------------- */

static void test_mixed_sync(void)
{
    const devui_sync_t full = {.lock = s_lock, .unlock = s_unlock, .self = s_self, .pause = s_pause};
    unsigned mask;
    /* every mix of the four: bit 0 lock, 1 unlock, 2 self, 3 pause set; 0 (none) and 15 (all) are the valid ones */
    for (mask = 1; mask < 15; mask++) {
        devui_cb_group_t gm = {.sync = full};
        devui_cb_slot_t slot = {0};
        devui_cb_call_t call;
        devui_cb_fn_t fn = (devui_cb_fn_t)count_b;
        void *ctx = &ctx_b;
        int left_locked;
        gm.sync.lock = (mask & 1u) ? s_lock : NULL;
        gm.sync.unlock = (mask & 2u) ? s_unlock : NULL;
        gm.sync.self = (mask & 4u) ? s_self : NULL;
        gm.sync.pause = (mask & 8u) ? s_pause : NULL;
        CHECK(!devui_sync_valid(&gm.sync));
        CHECK(!devui_cb_put(&gm, &slot, (devui_cb_fn_t)count_a, &ctx_a)); /* refused: nothing stored */
        CHECK(slot.fn == NULL && slot.ctx == NULL && slot.gen == 0);
        slot.fn = (devui_cb_fn_t)count_a; /* even a pair already there is never called through a half lock */
        slot.ctx = &ctx_a;
        CHECK(!devui_cb_begin(&gm, &slot, &call, &fn, &ctx));
        CHECK(fn == NULL && ctx == NULL && gm.calls == NULL);
        devui_cb_end(&gm, &call); /* even out of contract, harmless: no lock, no list */
        left_locked = pthread_mutex_trylock(&mu) != 0; /* and the lock was not left taken */
        if (!left_locked) {
            pthread_mutex_unlock(&mu);
        }
        CHECK(!left_locked);
        if (devui_test_failures != 0) {
            fprintf(stderr, "test_mixed_sync: mask %u (bit 0 lock, 1 unlock, 2 self, 3 pause)\n", mask);
            return;
        }
    }
    {
        const devui_sync_t none = {0};
        CHECK(devui_sync_valid(&full) && devui_sync_valid(&none));
        CHECK(devui_sync_valid(&g0.sync) && devui_sync_valid(&g.sync));
    }
}

/* --- put waits for a call of an earlier pair in another thread, and only for an earlier one ---------------------- */

static devui_cb_slot_t slot_w, slot_x, slot_y;
static atomic_int in_hold1, release1, in_hold2, release2, done_s1, done_s2, done_inner;

static void hold1(void *ctx)
{
    (void)ctx;
    atomic_store(&in_hold1, 1);
    while (atomic_load(&release1) == 0) {
        sleep_ms(1);
    }
}

static void hold2(void *ctx)
{
    (void)ctx;
    atomic_store(&in_hold2, 1);
    while (atomic_load(&release2) == 0) {
        sleep_ms(1);
    }
}

static void *t_dispatch_w(void *arg)
{
    int mark;
    (void)arg;
    thread_init(&mark);
    call_slot(&slot_w);
    return NULL;
}

static void *t_put_w_b(void *arg)
{
    int mark;
    (void)arg;
    thread_init(&mark);
    devui_cb_put(&g, &slot_w, (devui_cb_fn_t)count_b, &ctx_b);
    atomic_store(&done_s1, 1);
    return NULL;
}

static void *t_put_w_hold2(void *arg)
{
    int mark;
    (void)arg;
    thread_init(&mark);
    devui_cb_put(&g, &slot_w, (devui_cb_fn_t)hold2, NULL);
    atomic_store(&done_s2, 1);
    return NULL;
}

/* waits until the slot's generation reaches gen: the puts of other threads, in a known order */
static void wait_gen(const devui_cb_slot_t *slot, uint32_t gen)
{
    int64_t end = now_ms() + 5000;
    for (;;) {
        uint32_t now;
        pthread_mutex_lock(&mu);
        now = slot->gen;
        pthread_mutex_unlock(&mu);
        if (now == gen) {
            return;
        }
        if (now_ms() > end) {
            hung("a put of another thread");
        }
        sleep_ms(1);
    }
}

static void reset_flags(void)
{
    atomic_store(&in_hold1, 0);
    atomic_store(&release1, 0);
    atomic_store(&in_hold2, 0);
    atomic_store(&release2, 0);
    atomic_store(&done_s1, 0);
    atomic_store(&done_s2, 0);
    atomic_store(&done_inner, 0);
}

static void test_put_waits(void)
{
    pthread_t d, s;
    reset_flags();
    devui_cb_put(&g, &slot_w, (devui_cb_fn_t)hold1, NULL);
    pthread_create(&d, NULL, t_dispatch_w, NULL);
    if (!wait_set(&in_hold1, 5000)) {
        hung("the first call");
    }
    pthread_create(&s, NULL, t_put_w_b, NULL);
    sleep_ms(200);
    /* the swap is visible at once, but put has not returned: the old callback still runs */
    CHECK(atomic_load(&done_s1) == 0);
    atomic_store(&release1, 1);
    if (!wait_set(&done_s1, 5000)) {
        hung("devui_cb_put after the call ended");
    }
    pthread_join(d, NULL);
    pthread_join(s, NULL);
    CHECK(g.calls == NULL);
}

static void *t_dispatch_w2(void *arg)
{
    int mark;
    (void)arg;
    thread_init(&mark);
    call_slot(&slot_w); /* hold2, the newest pair */
    return NULL;
}

/* put(B) and put(hold2) both wait for hold1; then hold2 runs and blocks; hold1 ends: both return, though a call of
 * hold2 (newer than B's pair, and hold2's own) still runs */
static void test_put_waits_for_earlier_only(void)
{
    pthread_t d1, d2, s1, s2;
    uint32_t gen;
    reset_flags();
    devui_cb_put(&g, &slot_w, (devui_cb_fn_t)hold1, NULL);
    gen = slot_w.gen;
    pthread_create(&d1, NULL, t_dispatch_w, NULL);
    if (!wait_set(&in_hold1, 5000)) {
        hung("the first call");
    }
    pthread_create(&s1, NULL, t_put_w_b, NULL);
    wait_gen(&slot_w, gen + 1);
    pthread_create(&s2, NULL, t_put_w_hold2, NULL);
    wait_gen(&slot_w, gen + 2);
    pthread_create(&d2, NULL, t_dispatch_w2, NULL);
    if (!wait_set(&in_hold2, 5000)) {
        hung("the second call");
    }
    CHECK(atomic_load(&done_s1) == 0 && atomic_load(&done_s2) == 0);
    atomic_store(&release1, 1);
    CHECK(wait_set(&done_s1, 2000)); /* not waiting for hold2, the pair after its own */
    CHECK(wait_set(&done_s2, 2000)); /* not waiting for its own pair's call */
    CHECK(atomic_load(&release2) == 0);
    atomic_store(&release2, 1);
    pthread_join(d1, NULL);
    pthread_join(d2, NULL);
    if (!wait_set(&done_s1, 5000) || !wait_set(&done_s2, 5000)) {
        hung("devui_cb_put");
    }
    pthread_join(s1, NULL);
    pthread_join(s2, NULL);
    CHECK(g.calls == NULL);
}

/* the generation wraps (2^32 puts: a few days of an app that swaps a callback per message): the call that started
 * with 0xFFFFFFFF is still earlier than the pair 0 that a put leaves, so that put waits for it */
static void test_put_waits_across_wrap(void)
{
    pthread_t d, s;
    reset_flags();
    pthread_mutex_lock(&mu);
    slot_w.gen = 0xFFFFFFFEu;
    pthread_mutex_unlock(&mu);
    devui_cb_put(&g, &slot_w, (devui_cb_fn_t)hold1, NULL);
    CHECK(slot_w.gen == 0xFFFFFFFFu);
    pthread_create(&d, NULL, t_dispatch_w, NULL);
    if (!wait_set(&in_hold1, 5000)) {
        hung("the call of the last generation");
    }
    pthread_create(&s, NULL, t_put_w_b, NULL);
    wait_gen(&slot_w, 0);
    sleep_ms(200);
    CHECK(atomic_load(&done_s1) == 0); /* the pair 0 came after the call of 0xFFFFFFFF */
    atomic_store(&release1, 1);
    if (!wait_set(&done_s1, 5000)) {
        hung("devui_cb_put across the wrap");
    }
    pthread_join(d, NULL);
    pthread_join(s, NULL);
    CHECK(g.calls == NULL);
}

/* --- from inside a callback, put never waits ---------------------------------------------------------------------- */

/* a callback that removes itself and puts another: it would wait for itself */
static void self_swap(void *ctx)
{
    (void)ctx;
    devui_cb_put(&g, &slot_x, NULL, NULL);
    devui_cb_put(&g, &slot_x, (devui_cb_fn_t)count_a, &ctx_a);
    atomic_store(&done_inner, 1);
}

static void *t_dispatch_x(void *arg)
{
    int mark;
    (void)arg;
    thread_init(&mark);
    call_slot(&slot_x);
    return NULL;
}

/* a callback of slot x that swaps slot y while another thread is in y's old callback: it does not wait for it (two
 * callbacks swapping each other's slot from two threads would wait for each other for ever) */
static void swap_y(void *ctx)
{
    (void)ctx;
    devui_cb_put(&g, &slot_y, (devui_cb_fn_t)count_b, &ctx_b);
    atomic_store(&done_inner, 1);
}

static void *t_dispatch_y(void *arg)
{
    int mark;
    (void)arg;
    thread_init(&mark);
    call_slot(&slot_y);
    return NULL;
}

/* a put of slot x from outside any callback, while another thread is in y's callback: nothing to wait for */
static void *t_put_x_swap_y(void *arg)
{
    int mark;
    (void)arg;
    thread_init(&mark);
    devui_cb_put(&g, &slot_x, (devui_cb_fn_t)swap_y, NULL);
    atomic_store(&done_s1, 1);
    return NULL;
}

static void test_put_inside(void)
{
    pthread_t d, dy, s;
    int before = atomic_load(&seen_a);
    reset_flags();
    devui_cb_put(&g, &slot_x, (devui_cb_fn_t)self_swap, NULL);
    pthread_create(&d, NULL, t_dispatch_x, NULL);
    if (!wait_set(&done_inner, 5000)) {
        hung("devui_cb_put from inside its own callback");
    }
    pthread_join(d, NULL);
    call_slot(&slot_x);
    CHECK(atomic_load(&seen_a) == before + 1); /* the pair put inside is the one called next */

    reset_flags();
    devui_cb_put(&g, &slot_y, (devui_cb_fn_t)hold1, NULL); /* y's generation is now below x's */
    pthread_create(&dy, NULL, t_dispatch_y, NULL);
    if (!wait_set(&in_hold1, 5000)) {
        hung("the call of y");
    }
    pthread_create(&s, NULL, t_put_x_swap_y, NULL);
    CHECK(wait_set(&done_s1, 2000));
    pthread_create(&d, NULL, t_dispatch_x, NULL);
    CHECK(wait_set(&done_inner, 2000));
    atomic_store(&release1, 1);
    if (!wait_set(&done_s1, 5000) || !wait_set(&done_inner, 5000)) {
        hung("devui_cb_put of another slot");
    }
    pthread_join(s, NULL);
    pthread_join(d, NULL);
    pthread_join(dy, NULL);
    CHECK(g.calls == NULL);
}

/* --- stress: two dispatchers against a thread swapping A, B and none ---------------------------------------------- */

static devui_cb_slot_t slot_s;
static int stress_a, stress_b;
static atomic_int a_allowed, b_allowed, wrong_ctx, late, stop, calls_a, calls_b;

static void spin(void)
{
    volatile int i;
    for (i = 0; i < 64; i++) {
    }
}

/* each callback checks its context, and that it is not running after the put that took it out returned */
static void stress_cb_a(void *ctx)
{
    if (ctx != &stress_a) {
        atomic_fetch_add(&wrong_ctx, 1);
    }
    if (atomic_load(&a_allowed) == 0) {
        atomic_fetch_add(&late, 1);
    }
    spin();
    if (atomic_load(&a_allowed) == 0) {
        atomic_fetch_add(&late, 1);
    }
    atomic_fetch_add(&calls_a, 1);
}

static void stress_cb_b(void *ctx)
{
    if (ctx != &stress_b) {
        atomic_fetch_add(&wrong_ctx, 1);
    }
    if (atomic_load(&b_allowed) == 0) {
        atomic_fetch_add(&late, 1);
    }
    spin();
    if (atomic_load(&b_allowed) == 0) {
        atomic_fetch_add(&late, 1);
    }
    atomic_fetch_add(&calls_b, 1);
}

static void *t_stress_dispatch(void *arg)
{
    int mark;
    (void)arg;
    thread_init(&mark);
    while (atomic_load(&stop) == 0) {
        call_slot(&slot_s);
    }
    return NULL;
}

static void *t_stress_swap(void *arg)
{
    int mark;
    unsigned i;
    (void)arg;
    thread_init(&mark);
    for (i = 0; atomic_load(&stop) == 0; i++) {
        switch (i % 3u) {
        case 0:
            atomic_store(&a_allowed, 1);
            devui_cb_put(&g, &slot_s, (devui_cb_fn_t)stress_cb_a, &stress_a);
            atomic_store(&b_allowed, 0); /* put returned: B is neither running nor called again */
            break;
        case 1:
            atomic_store(&b_allowed, 1);
            devui_cb_put(&g, &slot_s, (devui_cb_fn_t)stress_cb_b, &stress_b);
            atomic_store(&a_allowed, 0);
            break;
        default:
            devui_cb_put(&g, &slot_s, NULL, NULL);
            atomic_store(&a_allowed, 0);
            atomic_store(&b_allowed, 0);
            break;
        }
    }
    return NULL;
}

static void test_stress(int ms)
{
    pthread_t d1, d2, sw;
    pthread_create(&d1, NULL, t_stress_dispatch, NULL);
    pthread_create(&d2, NULL, t_stress_dispatch, NULL);
    pthread_create(&sw, NULL, t_stress_swap, NULL);
    sleep_ms(ms);
    atomic_store(&stop, 1);
    pthread_join(sw, NULL);
    pthread_join(d1, NULL);
    pthread_join(d2, NULL);
    printf("stress %d ms: %d calls of A, %d of B, %d with a wrong context, %d after their put returned\n", ms,
           atomic_load(&calls_a), atomic_load(&calls_b), atomic_load(&wrong_ctx), atomic_load(&late));
    CHECK(atomic_load(&wrong_ctx) == 0);
    CHECK(atomic_load(&late) == 0);
    /* control: both pairs were called, so the checks above saw something */
    CHECK(atomic_load(&calls_a) > 100 && atomic_load(&calls_b) > 100);
    CHECK(g.calls == NULL);
}

int main(void)
{
    int mark;
    const char *ms = getenv("DEVUI_CB_STRESS_MS");
    pthread_key_create(&me_key, NULL);
    thread_init(&mark);
    test_single();
    test_no_threads();
    test_mixed_sync();
    test_put_waits();
    test_put_waits_for_earlier_only();
    test_put_waits_across_wrap();
    test_put_inside();
    test_stress(ms != NULL ? atoi(ms) : 1000);
    return TEST_RESULT();
}

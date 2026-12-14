/* Retry policy (T1.4) with a simulated clock: floor, ceiling, growth, reset after a healthy connection, server
 * parameters, codes, and the storm control: with jitter the fleet spreads; without it, every device retries at the
 * same instant. */

#include "devui/devui_backoff.h"
#include "devui/devui_proto.h"
#include "devui_test.h"

static uint32_t lcg(uint32_t *s)
{
    *s = *s * 1664525u + 1013904223u;
    return *s;
}

static void test_bounds(void)
{
    devui_backoff_t b;
    uint32_t seed = 7, d, n, i;
    devui_backoff_init(&b);
    /* failure n: 2 s + U[0, min(118 s, 2 s * 2^n)] */
    for (n = 0; n < 12; n++) {
        uint32_t top = 2000u << n;
        if (top > 118000u || n >= 10) {
            top = 118000u;
        }
        d = devui_backoff_closed(&b, 0, 0, 0, lcg(&seed));
        CHECK(d >= DEVUI_BACKOFF_FLOOR_MS);
        CHECK(d <= DEVUI_BACKOFF_FLOOR_MS + top);
    }
    /* extremes of the random value */
    devui_backoff_init(&b);
    CHECK(devui_backoff_closed(&b, 0, 0, 0, 0) == 2000u);
    CHECK(devui_backoff_closed(&b, 0, 0, 0, 0xFFFFFFFFu) == 2000u + 4000u);
    for (i = 0; i < 30; i++) {
        d = devui_backoff_closed(&b, 0, 0, 0, 0xFFFFFFFFu);
    }
    CHECK(d == DEVUI_BACKOFF_CEIL_MS); /* never above the ceiling */
}

static void test_reset_after_healthy(void)
{
    devui_backoff_t b;
    int i;
    devui_backoff_init(&b);
    for (i = 0; i < 6; i++) {
        (void)devui_backoff_closed(&b, 0, 0, 0, 0xFFFFFFFFu);
    }
    CHECK(b.failures == 6);
    /* 59 s connected is not healthy: the count goes on */
    devui_backoff_connected(&b, 1000);
    (void)devui_backoff_closed(&b, 1000 + 59999, 0, 0, 0);
    CHECK(b.failures == 7);
    /* 60 s is: the count starts again, and the next retry is back to 2-4 s */
    devui_backoff_connected(&b, 100000);
    CHECK(devui_backoff_closed(&b, 160000, 0, 0, 0xFFFFFFFFu) == 4000u);
    CHECK(b.failures == 1);
}

static void test_server_params_and_codes(void)
{
    devui_backoff_t b;
    uint32_t d;
    int i;
    devui_backoff_init(&b);
    devui_backoff_set_params(&b, 900000, 1000); /* ceiling above 10 min, window below 5 s */
    CHECK(b.ceil_ms == DEVUI_BACKOFF_CEIL_MAX_MS);
    CHECK(b.window_ms == DEVUI_BACKOFF_WINDOW_FLOOR_MS);
    for (i = 0; i < 40; i++) {
        d = devui_backoff_closed(&b, 0, 0, 0, 0xFFFFFFFFu);
    }
    CHECK(d == DEVUI_BACKOFF_CEIL_MAX_MS);
    devui_backoff_set_params(&b, 0, 0); /* 0 keeps the values */
    CHECK(b.ceil_ms == DEVUI_BACKOFF_CEIL_MAX_MS && b.window_ms == DEVUI_BACKOFF_WINDOW_FLOOR_MS);
    devui_backoff_set_params(&b, 0, 3600000u); /* a window of an hour, from a server or the NVS: capped at 10 min */
    CHECK(b.window_ms == DEVUI_BACKOFF_CEIL_MAX_MS);

    devui_backoff_init(&b);
    CHECK(devui_backoff_closed(&b, 0, DEVUI_CODE_TRY_LATER, 7500, 0) == 7500u);
    CHECK(devui_backoff_closed(&b, 0, DEVUI_CODE_QUOTA, 1234, 0xFFFFFFFFu) == 1234u);
    d = devui_backoff_closed(&b, 0, DEVUI_CODE_REVOKED, 0, 0);
    CHECK(d == DEVUI_BACKOFF_HOURLY_MS / 2u);
    d = devui_backoff_closed(&b, 0, DEVUI_CODE_BLOCKED, 0, 0xFFFFFFFFu);
    CHECK(d == DEVUI_BACKOFF_HOURLY_MS / 2u * 3u);
    d = devui_backoff_closed(&b, 0, DEVUI_CODE_VERSION, 0, 0);
    CHECK(d == DEVUI_BACKOFF_DAILY_MS / 2u);
    devui_backoff_set_params(&b, 0, 40000);
    d = devui_backoff_closed(&b, 0, DEVUI_CODE_RESTARTING, 0, 0xFFFFFFFFu);
    CHECK(d == 40000u);
}

/* Decision of 15/10: 4410 (unlinked by the cloud) reconnects with the normal backoff, not about once an hour: the
 * device goes back to the limbo, ready to pair again. Control: revoked and blocked still wait about an hour. */
static void test_unlinked_normal_backoff(void)
{
    devui_backoff_t b;
    uint32_t d = 0;
    int i;
    devui_backoff_init(&b);
    /* the first 4410: 2 s + U[0, 2 s], counted as a normal failure */
    CHECK(devui_backoff_closed(&b, 0, DEVUI_CODE_UNLINKED, 0, 0) == DEVUI_BACKOFF_FLOOR_MS);
    CHECK(b.failures == 1);
    CHECK(devui_backoff_closed(&b, 0, DEVUI_CODE_UNLINKED, 0, 0xFFFFFFFFu) == 2000u + 4000u);
    /* 4410 again and again (a cloud that keeps closing): it grows like any failure and stops at the ceiling */
    for (i = 0; i < 30; i++) {
        d = devui_backoff_closed(&b, 0, DEVUI_CODE_UNLINKED, 0, 0xFFFFFFFFu);
    }
    CHECK(d == DEVUI_BACKOFF_CEIL_MS);
    /* the usual case: a healthy connection, then the unlink: the count starts again, back in 2-4 s */
    devui_backoff_connected(&b, 100000);
    CHECK(devui_backoff_closed(&b, 100000 + 3600000u, DEVUI_CODE_UNLINKED, 0, 0xFFFFFFFFu) == 4000u);
    /* RETRY_AFTER_MS is not the 4410's: ignored, as for any normal failure */
    devui_backoff_init(&b);
    CHECK(devui_backoff_closed(&b, 0, DEVUI_CODE_UNLINKED, 7500, 0) == DEVUI_BACKOFF_FLOOR_MS);
    /* control: revoked and blocked keep U[0.5, 1.5] h */
    devui_backoff_init(&b);
    CHECK(devui_backoff_closed(&b, 0, DEVUI_CODE_REVOKED, 0, 0) == DEVUI_BACKOFF_HOURLY_MS / 2u);
    CHECK(devui_backoff_closed(&b, 0, DEVUI_CODE_BLOCKED, 0, 0) == DEVUI_BACKOFF_HOURLY_MS / 2u);
    CHECK(b.failures == 0); /* and they count no failure */
}

static void test_first_attempt(void)
{
    devui_backoff_t b;
    devui_backoff_init(&b);
    devui_backoff_set_params(&b, 0, 30000);
    CHECK(devui_backoff_first(&b, DEVUI_START_DELIBERATE, 0xFFFFFFFFu) == DEVUI_BACKOFF_QUICK_MS);
    CHECK(devui_backoff_first(&b, DEVUI_START_WIFI_BACK, 0) == 0u);
    CHECK(devui_backoff_first(&b, DEVUI_START_POWER_ON, 0xFFFFFFFFu) == 30000u);
    CHECK(devui_backoff_first(&b, DEVUI_START_SILENT_DROP, 0) == 0u);
}

/* 1000 devices lose the connection at the same instant and keep failing. With real randomness, the retries of the
 * third round spread over seconds; with jitter off (the same random value for everyone), all 1000 coincide. */
static uint32_t peak_of_round(int jitter, int rounds)
{
    static uint32_t when[1000];
    static uint32_t buckets[400];
    devui_backoff_t b[1000];
    uint32_t seed = 12345, peak = 0;
    int i, r;
    for (i = 0; i < 1000; i++) {
        devui_backoff_init(&b[i]);
        when[i] = 0;
    }
    for (r = 0; r < rounds; r++) {
        for (i = 0; i < 1000; i++) {
            uint32_t rnd = jitter ? lcg(&seed) : 0x80000000u;
            when[i] += devui_backoff_closed(&b[i], when[i], 0, 0, rnd);
        }
    }
    for (i = 0; i < 400; i++) {
        buckets[i] = 0;
    }
    for (i = 0; i < 1000; i++) {
        uint32_t s = when[i] / 1000u; /* per-second buckets */
        if (s < 400) {
            buckets[s]++;
        }
    }
    for (i = 0; i < 400; i++) {
        if (buckets[i] > peak) {
            peak = buckets[i];
        }
    }
    return peak;
}

static void test_storm(void)
{
    uint32_t with_jitter = peak_of_round(1, 3);
    uint32_t without = peak_of_round(0, 3);
    printf("pico por segundo na 3a rodada: com jitter %u, sem jitter %u (de 1000)\n", with_jitter, without);
    CHECK(without == 1000u);    /* control: without jitter, everyone at the same second */
    CHECK(with_jitter < 200u);  /* with jitter, spread over ~14 s */
}

int main(void)
{
    test_bounds();
    test_reset_after_healthy();
    test_server_params_and_codes();
    test_unlinked_normal_backoff();
    test_first_attempt();
    test_storm();
    return TEST_RESULT();
}

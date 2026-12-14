/* The LED example's Wi-Fi decisions (examples/led/main/wifi_policy.c), on the PC: an empty menuconfig keeps the network
 * Improv stored (the defect of the quickstart's rehearsal, 15/10: it was erased at every boot), and the wait before
 * joining again grows from 1 s to 30 s, drawn from the upper half of its top, and starts over after a working
 * connection. */

#include <stdint.h>

#include "devui_test.h"
#include "wifi_policy.h"

static void test_source(void)
{
    const uint8_t stored[32] = "rede-do-improv";
    const uint8_t none[32] = {0};
    CHECK(wifi_policy_source("", stored) == WIFI_SRC_STORED); /* the defect: this was the menuconfig's empty SSID */
    CHECK(wifi_policy_source(NULL, stored) == WIFI_SRC_STORED);
    CHECK(wifi_policy_source("rede-do-menuconfig", stored) == WIFI_SRC_MENUCONFIG);
    CHECK(wifi_policy_source("rede-do-menuconfig", none) == WIFI_SRC_MENUCONFIG);
    CHECK(wifi_policy_source("", none) == WIFI_SRC_NONE);
    CHECK(wifi_policy_source("", NULL) == WIFI_SRC_NONE);
    /* an SSID of 32 bytes has no terminator: only its first byte is read */
    {
        uint8_t full[32];
        memset(full, 'x', sizeof full);
        CHECK(wifi_policy_source("", full) == WIFI_SRC_STORED);
    }
}

static void test_retry_bounds(void)
{
    /* the top of each wait, failure after failure: 1, 2, 4, 8, 16, then 30 s for ever */
    static const uint32_t top[] = {1000u, 2000u, 4000u, 8000u, 16000u, 30000u, 30000u, 30000u};
    uint32_t n;
    for (n = 0; n < sizeof top / sizeof top[0]; n++) {
        CHECK(wifi_policy_retry_ms(n, 0u) == top[n] / 2u);          /* the smallest draw: half of the top */
        CHECK(wifi_policy_retry_ms(n, top[n] - top[n] / 2u) == top[n]); /* the largest: the top itself */
    }
    /* never past the ceiling, whatever the count and the draw (the shift stays defined) */
    for (n = 0; n < 200u; n++) {
        uint32_t d = wifi_policy_retry_ms(n, 0xFFFFFFFFu);
        CHECK(d >= WIFI_RETRY_MAX_MS / 2u || n < 5u);
        CHECK(d <= WIFI_RETRY_MAX_MS);
    }
    CHECK(wifi_policy_retry_ms(UINT32_MAX, 0xFFFFFFFFu) <= WIFI_RETRY_MAX_MS);
    CHECK(wifi_policy_retry_ms(UINT32_MAX, 0u) == WIFI_RETRY_MAX_MS / 2u);
}

static void test_retry_spreads(void)
{
    /* the draw spreads the boards of one house over the upper half of the top: 1000 draws at the ceiling cover it */
    uint32_t seed = 12345u, lo = UINT32_MAX, hi = 0u, i;
    for (i = 0; i < 1000u; i++) {
        uint32_t d;
        seed = seed * 1664525u + 1013904223u;
        d = wifi_policy_retry_ms(10u, seed);
        lo = d < lo ? d : lo;
        hi = d > hi ? d : hi;
    }
    CHECK(lo >= 15000u && lo < 15500u);
    CHECK(hi <= 30000u && hi > 29500u);
}

int main(void)
{
    test_source();
    test_retry_bounds();
    test_retry_spreads();
    return TEST_RESULT();
}

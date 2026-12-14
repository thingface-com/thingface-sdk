/* The samples of the "Painel ao vivo" example (examples/painel/main/amostras.c, copied into the Arduino example), on
 * the PC: the state with the last sample or the history, the widest history within the buffer and within the SDK's
 * largest message, nothing written past the buffer, and the tabs waiting for their history. */

#include <stdint.h>
#include <string.h>

#include "amostras.h"
#include "devui_test.h"
#include "json_campos.h"

#define SDK_MAX_TX_MSG 4096 /* DEVUI_ESP_MAX_MSG of the ESP-IDF port (ports/esp-idf/devui/devui_esp.c) */

static const am_settings_t ST = {.periodo_ms = 1000, .ao_vivo = true, .perdidas = 0};

static am_sample_t widest(void)
{
    am_sample_t s = {.uptime_s = 4294967295u, .heap = 4294967295u, .heap_min = 4294967295u, .rssi = -32767,
                     .temp_dc = -32767};
    return s;
}

static void test_empty(void)
{
    am_history_t h;
    char b[AM_STATE_CAP];
    memset(&h, 0, sizeof h);
    CHECK(am_state_json(&h, &ST, false, b, sizeof b) > 0);
    CHECK_STREQ(b, "{\"periodo_ms\":1000,\"ao_vivo\":true,\"perdidas\":0,\"amostra\":null}");
    CHECK(am_state_json(&h, &ST, true, b, sizeof b) > 0);
    CHECK_STREQ(b, "{\"periodo_ms\":1000,\"ao_vivo\":true,\"perdidas\":0,\"historico\":[]}");
}

static void test_last_and_history(void)
{
    am_history_t h;
    char b[AM_STATE_CAP];
    const am_settings_t paused = {.periodo_ms = 2000, .ao_vivo = false, .perdidas = 3};
    unsigned i;
    memset(&h, 0, sizeof h);
    for (i = 0; i < 45; i++) {
        am_sample_t s = {.seq = 999, .uptime_s = i, .heap = 1000u + i, .heap_min = 900, .rssi = -60,
                         .temp_dc = AM_NO_READING};
        am_add(&h, s);
    }
    CHECK(h.count == 45);
    CHECK(am_state_json(&h, &paused, false, b, sizeof b) > 0);
    CHECK_STREQ(b, "{\"periodo_ms\":2000,\"ao_vivo\":false,\"perdidas\":3,\"amostra\":{\"seq\":45,\"uptime_s\":44,"
                   "\"heap\":1044,\"heap_min\":900,\"rssi\":-60,\"temp_dc\":null}}");
    /* the history: the last 30 (seq 16 to 45), oldest first */
    CHECK(am_state_json(&h, &ST, true, b, sizeof b) > 0);
    CHECK(jc_check((const uint8_t *)b, strlen(b)) == 0);
    CHECK(strstr(b, "\"historico\":[{\"seq\":16,\"uptime_s\":15,") != NULL);
    CHECK(strstr(b, "{\"seq\":15,") == NULL);
    CHECK(strstr(b, "{\"seq\":45,\"uptime_s\":44,\"heap\":1044,\"heap_min\":900,\"rssi\":-60,\"temp_dc\":null}]}") !=
          NULL);
}

/* Every number at its widest: the history still fits the buffer, and the SDK's largest message. A history that does
 * not fit goes nowhere (ESP_ERR_INVALID_SIZE), and the tab that opens starts with an empty chart. */
static void test_widest_history_fits(void)
{
    am_history_t h;
    static char b[AM_STATE_CAP + 64];
    const am_settings_t wide = {.periodo_ms = 4294967295u, .ao_vivo = false, .perdidas = 4294967295u};
    int n;
    unsigned i;
    memset(&h, 0, sizeof h);
    h.count = 4294967295u - 2u * AM_HISTORY; /* seq of 10 digits */
    for (i = 0; i < 2 * AM_HISTORY; i++) {
        am_add(&h, widest());
    }
    /* one sample is AM_SAMPLE_MAX bytes, exactly */
    {
        am_history_t one;
        char s[256];
        memset(&one, 0, sizeof one);
        one.count = 4294967294u;
        am_add(&one, widest());
        n = am_state_json(&one, &wide, false, s, sizeof s);
        CHECK(n == (int)strlen("{\"periodo_ms\":4294967295,\"ao_vivo\":false,\"perdidas\":4294967295,\"amostra\":}") +
                       AM_SAMPLE_MAX);
    }
    memset(b, 'x', sizeof b);
    n = am_state_json(&h, &wide, true, b, AM_STATE_CAP);
    CHECK(n > 0 && (size_t)n < AM_STATE_CAP);
    CHECK(n > 0 && (size_t)n == strlen(b));
    CHECK(n <= SDK_MAX_TX_MSG);
    CHECK(AM_STATE_CAP - 1 <= SDK_MAX_TX_MSG);
    CHECK(jc_check((const uint8_t *)b, strlen(b)) == 0);
    /* a realistic history of an S3 with PSRAM (a free heap of 7 digits) is far over 2 KB */
    {
        am_history_t s3;
        memset(&s3, 0, sizeof s3);
        for (i = 0; i < 100; i++) {
            am_sample_t s = {.uptime_s = 100u + i, .heap = 8312345u, .heap_min = 8201234u, .rssi = -58,
                             .temp_dc = 412};
            am_add(&s3, s);
        }
        n = am_state_json(&s3, &ST, true, b, AM_STATE_CAP);
        CHECK(n > 2048 && (size_t)n < AM_STATE_CAP);
    }
}

/* A buffer too small: -1, and nothing written past it. */
static void test_small_buffer(void)
{
    am_history_t h;
    char b[200];
    size_t cap;
    int i;
    memset(&h, 0, sizeof h);
    for (i = 0; i < 5; i++) {
        am_add(&h, widest());
    }
    for (cap = 1; cap < 150; cap++) {
        memset(b, 'x', sizeof b);
        int n = am_state_json(&h, &ST, true, b, cap);
        CHECK(n == -1);
        CHECK(b[cap] == 'x');
    }
    /* the last sample alone: it fits exactly its length and the NUL, and not one byte less */
    {
        int n = am_state_json(&h, &ST, false, b, sizeof b);
        CHECK(n > 0 && (size_t)n == strlen(b));
        memset(b, 'x', sizeof b);
        CHECK(am_state_json(&h, &ST, false, b, (size_t)n + 1u) == n);
        CHECK(am_state_json(&h, &ST, false, b, (size_t)n) == -1);
        CHECK(b[n] == 'x' || b[n] == '\0');
    }
}

static void test_pending(void)
{
    am_pending_t p;
    unsigned i;
    memset(&p, 0, sizeof p);
    CHECK(am_pending_add(&p, 7));
    CHECK(am_pending_add(&p, 7)); /* once */
    CHECK(p.n == 1);
    CHECK(am_pending_add(&p, 9));
    am_pending_remove(&p, 7);
    CHECK(p.n == 1 && p.session[0] == 9);
    am_pending_remove(&p, 7); /* not there: nothing */
    CHECK(p.n == 1);
    for (i = 0; i < AM_PENDING - 1; i++) {
        CHECK(am_pending_add(&p, (uint16_t)(100 + i)));
    }
    CHECK(p.n == AM_PENDING);
    CHECK(!am_pending_add(&p, 500)); /* full */
    CHECK(p.n == AM_PENDING);
    am_pending_remove(&p, 9);
    CHECK(p.n == AM_PENDING - 1);
    for (i = 0; i < p.n; i++) {
        CHECK(p.session[i] != 9);
    }
}

int main(void)
{
    test_empty();
    test_last_and_history();
    test_widest_history_fits();
    test_small_buffer();
    test_pending();
    return TEST_RESULT();
}

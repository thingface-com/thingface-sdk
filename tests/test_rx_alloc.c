/* The reassembly in the port's allocator (devui_rx.h, item 27 of the F1's decisions of 15/10): built with
 * DEVUI_PORT_ALLOC, as the ESP-IDF component builds the core, every buffer of a message in more than one frame comes
 * from devui_port_realloc and goes back by devui_port_free, never by the C library's. The spy below keeps the buffers it
 * handed out: a buffer it never gave, freed through it, and one it gave that never came back are both caught. */

#include <stdint.h>
#include <stdlib.h>

#include "devui/devui_rx.h"
#include "devui_test.h"

#define LIVE_MAX 64
static void *live[LIVE_MAX];
static int n_realloc, n_free, foreign_free;

static int live_find(const void *p)
{
    int i;
    for (i = 0; i < LIVE_MAX; i++) {
        if (live[i] == p) {
            return i;
        }
    }
    return -1;
}

static int live_count(void)
{
    int i, n = 0;
    for (i = 0; i < LIVE_MAX; i++) {
        n += live[i] != NULL;
    }
    return n;
}

void *devui_port_realloc(void *p, size_t n)
{
    void *q;
    int i = p != NULL ? live_find(p) : -1;
    n_realloc++;
    if (p != NULL && i < 0) {
        foreign_free++; /* a buffer of someone else's handed to the port */
    }
    q = realloc(p, n);
    if (q == NULL) {
        return NULL;
    }
    if (i >= 0) {
        live[i] = q;
    } else {
        i = live_find(NULL);
        if (i >= 0) {
            live[i] = q;
        }
    }
    return q;
}

void devui_port_free(void *p)
{
    int i;
    if (p == NULL) {
        return;
    }
    n_free++;
    i = live_find(p);
    if (i < 0) {
        foreign_free++;
    } else {
        live[i] = NULL;
    }
    free(p);
}

static size_t frame(uint8_t *f, uint8_t flags, uint16_t session, uint32_t id, const uint8_t *payload, size_t n)
{
    f[0] = DEVUI_T_DATA;
    f[1] = flags;
    f[2] = (uint8_t)(session & 0xFFu);
    f[3] = (uint8_t)(session >> 8);
    f[4] = (uint8_t)(id & 0xFFu);
    f[5] = (uint8_t)((id >> 8) & 0xFFu);
    f[6] = (uint8_t)((id >> 16) & 0xFFu);
    f[7] = (uint8_t)(id >> 24);
    memcpy(f + DEVUI_HDR_SIZE, payload, n);
    return DEVUI_HDR_SIZE + n;
}

static devui_rx_out_t feed(devui_rx_t *rx, uint8_t flags, uint32_t id, const uint8_t *payload, size_t n)
{
    static uint8_t f[1024];
    devui_rx_out_t o;
    devui_rx_feed(rx, f, frame(f, flags, 1, id, payload, n), &o);
    return o;
}

static void device_rx(devui_rx_t *rx)
{
    devui_rx_config_t cfg;
    devui_rx_config_default(&cfg, DEVUI_ROLE_DEVICE);
    devui_rx_init(rx, &cfg);
    CHECK(devui_rx_open_session(rx, 1));
}

/* A request of 3,000 B in three frames of 1,000 (the device's MAX_RX_FRAME is 1,024): whole, in a buffer of the port,
 * given back to the port at the next feed. */
static void message_in_three_frames(void)
{
    static uint8_t msg[3000];
    const uint8_t more = (uint8_t)(DEVUI_F_REQUEST | DEVUI_F_MORE), last = DEVUI_F_REQUEST;
    devui_rx_t rx;
    devui_rx_out_t o;
    size_t i;

    for (i = 0; i < sizeof msg; i++) {
        msg[i] = (uint8_t)(i * 7u + 3u);
    }
    device_rx(&rx);
    o = feed(&rx, more, 1, msg, 1000);
    CHECK(o.kind == DEVUI_RX_PENDING);
    o = feed(&rx, more, 1, msg + 1000, 1000);
    CHECK(o.kind == DEVUI_RX_PENDING);
    o = feed(&rx, last, 1, msg + 2000, 1000);
    CHECK(o.kind == DEVUI_RX_DELIVER && o.len == sizeof msg && memcmp(o.data, msg, sizeof msg) == 0);
    CHECK(n_realloc >= 1);              /* the port's allocator took the pieces */
    CHECK(live_find(o.data) >= 0);      /* the message handed out lives in a buffer of the port */
    o = feed(&rx, last, 2, msg, 10);    /* a whole message in one frame: no copy, and the last buffer goes back */
    CHECK(o.kind == DEVUI_RX_DELIVER && o.data != NULL && live_find(o.data) < 0);
    CHECK(n_free >= 1 && live_count() == 0);
    devui_rx_deinit(&rx);
    CHECK(foreign_free == 0 && live_count() == 0);
}

/* A partial abandoned for another id (P31), and one still open at deinit: both go back to the port. */
static void partials_go_back(void)
{
    static const uint8_t a[] = "abcdefgh";
    const uint8_t more = DEVUI_F_MORE, last = 0;
    devui_rx_t rx;
    devui_rx_out_t o;

    device_rx(&rx);
    o = feed(&rx, more, 1, a, 4);
    CHECK(o.kind == DEVUI_RX_PENDING && live_count() == 1);
    o = feed(&rx, more, 2, a + 4, 4); /* another message in the middle: the first is dropped */
    CHECK(o.kind == DEVUI_RX_PENDING && live_count() == 1);
    o = feed(&rx, last, 2, a, 2);
    CHECK(o.kind == DEVUI_RX_DELIVER && o.len == 6 && memcmp(o.data, "efghab", 6) == 0);
    o = feed(&rx, more, 3, a, 8);
    CHECK(o.kind == DEVUI_RX_PENDING);
    devui_rx_deinit(&rx); /* the delivered one and the open partial */
    CHECK(foreign_free == 0 && live_count() == 0);
}

int main(void)
{
    message_in_three_frames();
    partials_go_back();
    return TEST_RESULT();
}

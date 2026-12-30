/* The receiver when the memory for a reassembly runs out: the message is refused with 4413 like one too large, and the
 * rest of it is refused with 4400 (§7.3, P43), never delivered as a whole message. A reply takes no place in the id
 * sequence, so only the dead mark of its key catches its tail. The receiver is built here with an allocator that
 * fails on demand, which the conformance vectors cannot do. */

#include <stdint.h>
#include <stdlib.h>

static int fail_realloc;

static void *test_realloc(void *p, size_t n)
{
    return fail_realloc ? NULL : realloc(p, n);
}

#define DEVUI_REALLOC test_realloc
#define DEVUI_FREE free
#include "../core/src/devui_rx.c"

#include "devui_test.h"

static size_t frame(uint8_t *f, uint8_t flags, uint16_t session, uint32_t id, const char *payload)
{
    size_t n = strlen(payload);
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

static devui_rx_out_t feed(devui_rx_t *rx, uint8_t flags, uint16_t session, uint32_t id, const char *payload)
{
    uint8_t f[64];
    devui_rx_out_t o;
    devui_rx_feed(rx, f, frame(f, flags, session, id, payload), &o);
    return o;
}

static void reply_out_of_memory_midway(void)
{
    devui_rx_config_t cfg;
    devui_rx_t rx;
    devui_rx_out_t o;
    const uint8_t reply = DEVUI_F_REPLY, reply_more = (uint8_t)(DEVUI_F_REPLY | DEVUI_F_MORE);

    devui_rx_config_default(&cfg, DEVUI_ROLE_CLOUD);
    devui_rx_init(&rx, &cfg);
    CHECK(devui_rx_open_session(&rx, 1));

    o = feed(&rx, reply_more, 1, 2, "ab");
    CHECK(o.kind == DEVUI_RX_PENDING);
    fail_realloc = 1;
    o = feed(&rx, reply_more, 1, 2, "cd");
    fail_realloc = 0;
    CHECK(o.kind == DEVUI_RX_ERROR && o.code == DEVUI_CODE_TOO_LARGE);
    /* the rest of it, with memory back: 4400, not a whole reply "ef" */
    o = feed(&rx, reply_more, 1, 2, "ef");
    CHECK(o.kind == DEVUI_RX_ERROR && o.code == DEVUI_CODE_BAD_FRAME);
    o = feed(&rx, reply, 1, 2, "gh");
    CHECK(o.kind == DEVUI_RX_ERROR && o.code == DEVUI_CODE_BAD_FRAME);
    /* the next reply (another id) starts from scratch */
    o = feed(&rx, reply_more, 1, 3, "ok");
    CHECK(o.kind == DEVUI_RX_PENDING);
    o = feed(&rx, reply, 1, 3, "!");
    CHECK(o.kind == DEVUI_RX_DELIVER && o.len == 3 && memcmp(o.data, "ok!", 3) == 0);
    devui_rx_deinit(&rx);
}

static void reply_out_of_memory_first_piece(void)
{
    devui_rx_config_t cfg;
    devui_rx_t rx;
    devui_rx_out_t o;
    const uint8_t reply = DEVUI_F_REPLY, reply_more = (uint8_t)(DEVUI_F_REPLY | DEVUI_F_MORE);

    devui_rx_config_default(&cfg, DEVUI_ROLE_CLOUD);
    devui_rx_init(&rx, &cfg);
    CHECK(devui_rx_open_session(&rx, 1));

    fail_realloc = 1;
    o = feed(&rx, reply_more, 1, 2, "ab");
    fail_realloc = 0;
    CHECK(o.kind == DEVUI_RX_ERROR && o.code == DEVUI_CODE_TOO_LARGE);
    o = feed(&rx, reply, 1, 2, "cd");
    CHECK(o.kind == DEVUI_RX_ERROR && o.code == DEVUI_CODE_BAD_FRAME);
    devui_rx_deinit(&rx);
}

/* A request in pieces: no piece of it is delivered, and asked again, with memory, it goes whole. */
static void request_out_of_memory_and_again(void)
{
    const uint8_t whole = DEVUI_F_REQUEST, more = (uint8_t)(DEVUI_F_REQUEST | DEVUI_F_MORE);
    int k;
    for (k = 0; k < 2; k++) { /* the memory ends at the first piece, or at the second */
        devui_rx_config_t cfg;
        devui_rx_t rx;
        devui_rx_out_t o;
        devui_rx_config_default(&cfg, DEVUI_ROLE_DEVICE);
        devui_rx_init(&rx, &cfg);
        CHECK(devui_rx_open_session(&rx, 1));
        fail_realloc = k == 0;
        o = feed(&rx, more, 1, 2, "ab");
        CHECK(k == 0 ? o.kind == DEVUI_RX_ERROR && o.code == DEVUI_CODE_TOO_LARGE : o.kind == DEVUI_RX_PENDING);
        fail_realloc = k == 1;
        o = feed(&rx, more, 1, 2, "cd");
        fail_realloc = 0;
        CHECK(o.kind == DEVUI_RX_ERROR && o.code == (k == 0 ? DEVUI_CODE_BAD_FRAME : DEVUI_CODE_TOO_LARGE));
        o = feed(&rx, whole, 1, 2, "ef");
        CHECK(o.kind == DEVUI_RX_ERROR && o.code == DEVUI_CODE_BAD_FRAME);
        o = feed(&rx, more, 1, 3, "ab");
        CHECK(o.kind == DEVUI_RX_PENDING);
        o = feed(&rx, whole, 1, 3, "cd");
        CHECK(o.kind == DEVUI_RX_DELIVER && o.len == 4 && memcmp(o.data, "abcd", 4) == 0);
        devui_rx_deinit(&rx);
    }
}

int main(void)
{
    reply_out_of_memory_midway();
    reply_out_of_memory_first_piece();
    request_out_of_memory_and_again();
    return TEST_RESULT();
}

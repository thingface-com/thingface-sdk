/* F1 T3.4: why a connection ended (ports/esp-idf/devui/devui_why.h), as DEVUI_EV_OFFLINE tells it: the first cause
 * of each attempt wins, a close the transport reports is the cloud's with a close frame and the network's without one,
 * and an attempt with no cause noted reads UNKNOWN. */

#include "devui_test.h"
#include "devui_why.h"

static void first_cause_wins(void)
{
    devui_why_t w = {0};
    uint8_t r;
    uint16_t c;
    /* the SDK closes (4400 protocol), then its transport reports the end with no code */
    devui_why_note(&w, 1, DEVUI_OFFLINE_DEVICE, 4400);
    devui_why_note(&w, 1, devui_why_of_close(0), 0);
    devui_why_of(&w, 1, &r, &c);
    CHECK(r == DEVUI_OFFLINE_DEVICE && c == 4400);
    /* the next attempt starts clean: the Wi-Fi falls, then the socket's error */
    devui_why_note(&w, 2, DEVUI_OFFLINE_NETWORK, 0);
    devui_why_note(&w, 2, DEVUI_OFFLINE_SILENT, 0);
    devui_why_of(&w, 2, &r, &c);
    CHECK(r == DEVUI_OFFLINE_NETWORK && c == 0);
}

static void close_codes(void)
{
    CHECK(devui_why_of_close(0) == DEVUI_OFFLINE_NETWORK);
    CHECK(devui_why_of_close(1012) == DEVUI_OFFLINE_CLOUD);
    CHECK(devui_why_of_close(4409) == DEVUI_OFFLINE_CLOUD);
    CHECK(devui_why_of_close(1) == DEVUI_OFFLINE_CLOUD);
}

static void no_cause_is_unknown(void)
{
    devui_why_t w = {0};
    uint8_t r = 99;
    uint16_t c = 99;
    /* nothing noted yet: attempt 0, the port's "none" */
    devui_why_of(&w, 0, &r, &c);
    CHECK(r == DEVUI_OFFLINE_UNKNOWN && c == 0);
    /* a cause of attempt 3 says nothing about attempt 4 */
    devui_why_note(&w, 3, DEVUI_OFFLINE_CLOUD, 1012);
    devui_why_of(&w, 4, &r, &c);
    CHECK(r == DEVUI_OFFLINE_UNKNOWN && c == 0);
    devui_why_of(&w, 3, &r, &c);
    CHECK(r == DEVUI_OFFLINE_CLOUD && c == 1012);
}

int main(void)
{
    first_cause_wins();
    close_codes();
    no_cause_is_unknown();
    return TEST_RESULT();
}

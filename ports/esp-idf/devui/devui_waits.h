#ifndef DEVUI_WAITS_H
#define DEVUI_WAITS_H

/* The waits of the ESP-IDF port that bound a send and the app's calls run in the SDK's task, apart from the ESP-IDF so
 * tests/test_waits.c checks them against each other on the PC: the caller of a call must wait at least as long as the
 * call can take in the task, or it gets ESP_ERR_TIMEOUT while the work still goes on (item 27 of the F1's decisions of
 * 15/10: the factory reset's caller gave up at 10 s with the erase still to come). */

#include <stdbool.h>
#include <stdint.h>

/* A send may wait for the network up to DEVUI_ESP_SEND_WAIT_MS, with the SDK's task out of the Task WDT meanwhile
 * (decision of 14/10: on the C6 under load, a TCP retransmission by RTO took 1.5 to 2.5 s, the old wait of 2.5 s inside
 * the client's lock ran out, and the client aborted the connection). The wait for room in the socket goes outside the
 * client's lock, so its WebSocket task keeps reading; the send itself, inside the lock, gets what is left of the wait
 * (at least DEVUI_ESP_SEND_LOCKED_MS), because the IDF's WebSocket transport writes a frame's header and payload as two
 * TLS records: room for the first does not mean room for the second, which may still wait for an ACK, one RTO (seen on
 * the test setup on 14/10: 13 ms outside the lock, then 2.5 s inside). A socket with no room in the whole wait is a dead
 * connection: it is abandoned. So one send takes up to DEVUI_ESP_SEND_MAX_MS: room at the very end of the wait, then the
 * locked part's minimum. */
#define DEVUI_ESP_SEND_WAIT_MS 10000
#define DEVUI_ESP_SEND_LOCKED_MS 2500 /* before 14/10 the whole wait, inside the lock (half the Task WDT, F1 T2.4) */
#define DEVUI_ESP_SEND_MAX_MS (DEVUI_ESP_SEND_WAIT_MS + DEVUI_ESP_SEND_LOCKED_MS)

/* The closer task's close with a code waits this long for the server's answer (its frame goes out with no limit, behind
 * the client's lock); the factory reset waits DEVUI_ESP_CLOSE_WAIT_MS for that task, and erases after it either way. */
#define DEVUI_ESP_CLOSER_CLOSE_MS 2000
#define DEVUI_ESP_CLOSE_WAIT_MS 3000

/* The opening (decision of 27/10): the TLS handshake and the WebSocket upgrade wait for the network up to
 * DEVUI_ESP_OPEN_TIMEOUT_MS, the client's network_timeout_ms (one wait per read or write of the socket; it also bounds
 * the client's other reads and writes, and how long its destroy may wait for its task). The ESP8266 and POSIX ports
 * have the same deadline (P_OPEN_TIMEOUT_MS, OPEN_TIMEOUT_S). It stays under DEVUI_GATEWAY_OPENING_MS, the gateway's
 * default opening_timeout_ms, so a board on a network that stalls gives up and tries again before the gateway cuts it
 * (the ESP32 front measured openings of 8.6 s and 16.5 s on a home network, and the gateway's old 10 s cut one: EOF,
 * -0x7280 on the board). tests/test_waits.c checks both. */
#define DEVUI_ESP_OPEN_TIMEOUT_MS 15000
#define DEVUI_GATEWAY_OPENING_MS 20000

/* The TCP keep-alive of the gateway's connection (18/12/2026): a router's NAT that forgets an idle TCP connection drops
 * it silently on both sides. One measured on a customer's network forgot it between 240 s and 270 s, under the gateway's
 * idle ping of 300 s then, and the board fell every ~6 min with no tab open (DEVUI_OFFLINE_SILENT). A probe after
 * DEVUI_TCP_KEEPALIVE_IDLE_S without traffic keeps the NAT's entry alive whatever ping the gateway asks for; the SDK's
 * own ping deadline still decides that the connection is gone. The ESP8266 port has the same numbers
 * (P_TCP_KEEPALIVE_*). */
#define DEVUI_TCP_KEEPALIVE_IDLE_S 120
#define DEVUI_TCP_KEEPALIVE_INTVL_S 15
#define DEVUI_TCP_KEEPALIVE_COUNT 4

/* devui_stop publishes DEVUI_STATUS_STOPPED once the closer task gave the client's memory back (its TLS session), so an
 * app may wait for that status before opening a TLS of its own (11/11). The closer may take its close (up to
 * DEVUI_ESP_CLOSER_CLOSE_MS) and then the client's destroy, which waits for the WebSocket task up to the network timeout
 * and with no limit when that task is stuck: past DEVUI_ESP_STOP_WAIT_MAX_MS from the stop, STOPPED goes out anyway (and
 * the log says the memory is not back yet), so an app waiting for it is never stuck with the client. tests/test_waits.c
 * checks that a closer that ends normally always beats the cap, and that a stuck one does not hold STOPPED. */
#define DEVUI_ESP_STOP_WAIT_SLACK_MS 5000
#define DEVUI_ESP_STOP_WAIT_MAX_MS (DEVUI_ESP_OPEN_TIMEOUT_MS + DEVUI_ESP_STOP_WAIT_SLACK_MS)

/* Whether the STOPPED owed by a devui_stop goes out now: no closer left, or the cap reached. DEVUI_TEST_STOP_NO_CAP is
 * the tests' control only (tests/CMakeLists.txt: the check of the stuck closer must fail without the cap). */
static inline bool devui_esp_stop_due(uint32_t closers, uint32_t since_stop_ms)
{
#if defined(DEVUI_TEST_STOP_NO_CAP)
    (void)since_stop_ms;
    return closers == 0u;
#else
    return closers == 0u || since_stop_ms >= (uint32_t)DEVUI_ESP_STOP_WAIT_MAX_MS;
#endif
}

/* What a call adds to its sends and waits: the erase of the NVS, the event the call tells the app (its callback), and
 * the rest of the turn the SDK's task was in when the call came. */
#define DEVUI_ESP_CALL_SLACK_MS 2000
/* devui_pair_begin and devui_pair_confirm run in the SDK's task and wait for it this long: the begin sends one PAIR. */
#define DEVUI_ESP_CALL_WAIT_MS (DEVUI_ESP_SEND_MAX_MS + DEVUI_ESP_CALL_SLACK_MS)
/* devui_factory_reset waits for the UNPAIR's send, the close, and the erase (devui.h, 11). */
#define DEVUI_ESP_RESET_WAIT_MS (DEVUI_ESP_SEND_MAX_MS + DEVUI_ESP_CLOSE_WAIT_MS + DEVUI_ESP_CALL_SLACK_MS)

/* The ticks of a wait of the program's: at least one, for a wait of 0 ticks would be a loop that never yields, with the idle task
 * and its watchdog starved (1 ms at 100 Hz). In 64 bits: the product goes past 32 at 71 minutes with 1000 Hz. */
static inline uint32_t devui_esp_wait_ticks(uint32_t ms, uint32_t hz)
{
    const uint64_t ticks = (uint64_t)ms * hz / 1000u;
    return ms != 0u && ticks == 0u ? 1u : ticks < 0xFFFFFFFFu ? (uint32_t)ticks : 0xFFFFFFFFu;
}

/* How long the app's call waits for the SDK's task (call_task). */
static inline uint32_t devui_esp_call_wait_ms(bool reset)
{
    return reset ? (uint32_t)DEVUI_ESP_RESET_WAIT_MS : (uint32_t)DEVUI_ESP_CALL_WAIT_MS;
}

#endif

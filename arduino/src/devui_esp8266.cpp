/* The SDK's port to the ESP8266 (F2, decision of 18/10): the functions of devui.h, the same API as the ESP32's
 * (ports/esp-idf/devui/devui_esp.c is the reference of the behaviour), over the Arduino core of the ESP8266 (3.1.2).
 * Only this file and the core's C99 are compiled there; on any other target it is empty.
 *
 * One thread. The ESP8266 has no task for the SDK: the core of the SDK runs in the sketch's thread, called by a
 * recurrent function of the core (schedule_recurrent_function_us), which the Arduino core runs after each loop() and
 * inside each delay() and yield() of the sketch, every DEVUI_8266_POLL_US at most. A sketch with an empty loop(), as the
 * hello world of scope §6.3, needs nothing more. The callbacks run there too: short, no blocking (devui.h); a delay()
 * inside one does not run the SDK again (the core's recurrent functions never nest, and an app's call into the core
 * keeps it out: InCall). devui_send and devui_reply go straight into the core's send queue; the frames go to the port's
 * staging and out as lwIP takes them (tx_pump), so the sketch never waits for the network: with the way out full, a
 * send answers ESP_ERR_NO_MEM (DEVUI_EV_TX_READY follows), a frame of the core (a piece of the bundle's upload, of a
 * message of the queue, an ACK, a CREDIT) is refused with the core's "try again" (DEVUI_ERR_AGAIN, devui_hal.h) and
 * goes at a later turn, and the frames received wait (back pressure). The API is for the sketch's thread only: a call
 * from the system's context (a Wi-Fi event, a Ticker) is refused, ESP_ERR_INVALID_STATE (decision of 18/10, item 7).
 * The opening runs a step per turn (open_step), so loop() runs between the steps, and nothing in the SDK's turn
 * waits for the network: the name by lwIP's DNS with a callback, the TCP connection by lwIP's tcp_connect, each looked
 * at once a turn (before the review of 18/10, WiFiClient::connect held loop() up to 5 s at each attempt with the
 * gateway out of reach, measured on the thermostat), and the close waits neither for the close frame nor for the
 * peer's acks.
 * What cannot be cut holds it, measured on a test board on 18/10 (ESP8266EX, gateway on the LAN): BearSSL's one call that
 * verifies the server's chain and computes the key exchange (the server's first flight is one TLS record: 1.02 s at
 * 160 MHz, 2.04 s at 80 MHz; only when a server answers) and the HELLO's signature (126 / 250 ms). Online, under 4 tabs
 * at 5 and 10 msg/s, the longest gap between two turns of loop() was 17 ms. With the network stalled online (the
 * gateway's TCP window shut, mid-upload of a bundle of 47 KB, 4 tabs at 5 msg/s), the longest gap was 10 to 12 ms
 * for a stall of 6 s and 37 ms for one that did not end; before the "try again" of 18/10 a frame of the core waited
 * for room inside the SDK's turn, and loop() stood 7.7 s and 10.0 s (measured on 18/10).
 *
 * Transport: the core's BearSSL (TLS 1.2, ECDHE-ECDSA with ChaCha20-Poly1305 or AES-128-GCM) driven directly over a
 * WiFiClient, with the chain verified against the build's roots and the server's name, and the dates by the SDK's rule
 * only (scope §6.5: the leaf refused when it ended before the clock floor; notBefore not checked, as in the ESP-IDF port,
 * whose mbedTLS has no clock) through BearSSL's time callback, which the core's WiFiClientSecure does not offer (it takes
 * one fixed time, and checks notBefore against it: the measurement of 17/10, finding 8). The X.509 context and the
 * anchors go back to the heap after the handshake (renegotiation refused; the gateway never renegotiates): +4 KB online
 * (cut c7 of the measurement). The client WebSocket is hand-made: masked frames out; in, a message in fragments is
 * joined in place, as the ESP-IDF port joins them (F1 T2.5, devui_8266_ws.h), and one above MAX_RX_FRAME, whole or
 * joined, closes the connection with 4413 (F1 T2.16), which the core retries. As the ESP-IDF port's
 * esp_websocket_client, the 101 must carry the Sec-WebSocket-Accept of the client's key, and a close from the server
 * is answered with a close of the same code before the TCP closes (RFC 6455 §4.2.2, §5.5.1; decision 24 of 18/10).
 *
 * Crypto: BearSSL's ECDSA P-256 with RFC 6979 (br_ecdsa_i15_sign_raw) and SHA-256; the multiplications of points run
 * on a second stack of the port's own (devui_8266_stack.h, DEVUI_8266_BSSL_STACK: 7 KB for the handshake and the
 * P-256, and DEVUI_8266_BSSL_STACK_ONLINE, 3 KB, once the connection has its HELLO_ACK: the memory's review of
 * 26/11/2026; until decision 26 of 18/10 the
 * core's StackThunk of 6,200 B, which the worst handshake left with 260 B), since they do not fit the 4 KB of loop()'s
 * (the measurement's control: "Stack smashing detected"); the engine's calls run there too, and the guard below it is
 * checked after each multiplication, the key's (EC_P256_GUARDED) and the TLS's (EC_GUARDED). The key is born with the
 * radio on (scope §6.12), drawn by hand: br_ec_keygen reads the curve's order from the flash byte by byte and faults
 * (Exception 3, seen on 17/10).
 *
 * The watchdog. That one call of BearSSL's engine has no point to yield (the core's BearSSL yields only in its
 * generic curves, ec_prime_i15: P-384 and P-521, each 10 ms; P-256 and X25519 have their own code, which does not), and
 * at 80 MHz the software watchdog reset the
 * board in the handshake (the measurement of 18/10). The port stops the software watchdog for each call that feeds the
 * engine a record in the opening, and starts it again after (ESP.wdtDisable/wdtEnable); the hardware watchdog stays on
 * (~8 s). With it, 5 openings at 80 MHz on 18/10, no reset.
 *
 * Storage (the key, the clock floor and the SDK's few values): a log in one sector of 4 KB of its own, the gap the
 * core's flash layouts leave between the end of the file system and the EEPROM's sector. Never the EEPROM of the core
 * (the app's), the file system, the sketch's space or the OTA's: see storage below for the addresses. */

#if defined(ARDUINO_ARCH_ESP8266)

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <Schedule.h>
#include <StackThunk.h> /* the bounds of the core's second stack only (on_core_bssl_stack): the port has its own */
#include <bearssl/bearssl.h>
#include <coredecls.h> /* can_yield */
#include <flash_hal.h>
#include <lwip/dns.h>
#include <lwip/tcp.h>
#include <include/ClientContext.h> /* the WiFiClient over a pcb the port connects itself (Tcp below) */
#include <sys/time.h>
#include <time.h>
#include <umm_malloc/umm_heap_select.h>
#include <umm_malloc/umm_malloc_cfg.h>
#include <user_interface.h>

#include <new>

#include "devui_arduino.h" /* the first of ours: it brings the package's endpoint, which devui.h reads as it is included */
#include "devui_8266_contract.h"
#include "devui_8266_ota.h"
#include "devui_8266_stack.h"
#include "devui_8266_store.h"
#include "devui_8266_ws.h"
#include "devui_8266_x509.h"
#include "devui_build_epoch.h"
#include "devui/devui.h"
#include "devui/devui_alarms.h"
#include "devui/devui_cb.h"
#include "devui/devui_conn.h"
#include "devui/devui_ota_engine.h"
#include "devui/devui_version.h"
#include "devui/devui_why.h"
#include "devui/monocypher-ed25519.h"

/* DEVUI_ARDUINO_SERIAL=0: the SDK writes nothing to the serial (DevUI.cpp has the reason) */
#ifndef DEVUI_ARDUINO_SERIAL
#define DEVUI_ARDUINO_SERIAL 1
#endif
extern "C" void devui_arduino_pair_line(const char *line); /* DevUI.cpp: the pairing code's line on Serial */

#ifndef DEVUI_BUILD_EPOCH
#error "DEVUI_BUILD_EPOCH (the build date, the clock floor's start) comes from devui_build_epoch.h (tools/pack_arduino.py)"
#endif

/* --- limits ----------------------------------------------------------------------------------------------------------
 * As the ESP-IDF port's (frame 1 KiB, 4 sessions); with the "8266" profile (devui_config.h), on by itself here, the
 * message from a page and the window of each session are 1 KiB too (cut c6 of the measurement: the reassembly of a
 * message of 4 KB would not fit the heap in a peak). Each is announced in the HELLO, so the cloud and the lib honour it:
 * a page's message above it is refused by the lib with TOO_LARGE. */
#define P_MAX_RX_FRAME 1024u
#if defined(DEVUI_PROFILE_8266) && DEVUI_PROFILE_8266
#define P_MAX_RX_MSG 1024u
#define P_SESSION_WINDOW 1024u
#else
#define P_MAX_RX_MSG 4096u
#define P_SESSION_WINDOW 4096u
#endif
#define P_MAX_TX_MSG (DEVUI_CONN_TXQ - DEVUI_CONN_TXQ_HDR) /* what the core's send queue holds */
#define P_MAX_SESSIONS (DEVUI_RX_MAX_SESSIONS < 4u ? DEVUI_RX_MAX_SESSIONS : 4u)
/* BearSSL's buffers, both for records of P_TLS_RECORD bytes: 512 B and BearSSL's overhead, 325 B in and 85 B out.
 * BearSSL asks the server for the largest record that fits BOTH buffers (RFC 6066's max_fragment_length, sent by
 * itself: br_ssl_engine_set_buffers_bidi), so with the 597 B of the output buffer it has asked for records of 512 B
 * since the port's first day, and a gateway that honours the extension sends them at 512 B. The input buffer was
 * 4,421 B all the same (D5: the Rust gateway, rustls, sent records of up to 4 KiB and negotiated nothing), and with
 * the cloud's gateway of today, which honours the extension (measured on 26/11/2026: openssl s_client, and the board
 * with an input buffer of 837 B), 3.6 KB of it were never written. Now it has the size of the record asked for (the
 * memory's review of 26/11/2026, decisions M2 and M5 of the hub's proposal 2026-11-26-ram-do-sdk-reducao; M2 chose
 * 1 KiB on the premise that the port asked for 4 KiB: the wire stays as it was, at 512 B). A gateway that does not
 * negotiate (a self-host behind a TLS stack without the extension) sends records of up to 4 KiB, which this buffer
 * does not hold: the port sees it (the handshake's end, or a record too large) and opens the next attempts of this
 * boot with the 4 KiB of before (s.tls_full). */
#define P_TLS_RECORD 512u
#define P_TLS_IN (P_TLS_RECORD + 325u)
#define P_TLS_IN_FULL (4096u + 325u)
#define P_TLS_OUT (P_TLS_RECORD + 85u)
/* the way in: a devui frame at its largest, whole or in WebSocket fragments joined in place, and a control frame of
 * 125 B between two fragments (devui_8266_ws.h) */
#define P_RBUF (P_MAX_RX_FRAME + 2u + 125u)
/* the way out's staging (tx_pump): one frame of the core at its largest, its WebSocket header, and room for the small
 * frames of a turn (ACK, CREDIT, pong) */
#define P_TXSTAGE (DEVUI_CONN_TXBUF + 14u + 512u)
/* the room the way out keeps for what one frame from the cloud makes the port or the core send (a pong of 125 B and its
 * 6 B of header at most; an ACK, a CREDIT, an ERROR: tens of bytes): below it, the frames received wait in rbuf, and
 * TCP holds the rest (back pressure) */
#define P_RX_MARGIN 160u
/* what an app's message of len bytes takes in the way out at most: two pieces (devui and WebSocket headers) */
#define P_TX_NEED(len) ((len) + 2u * (DEVUI_HDR_SIZE + 8u))
#define P_SEND_WAIT_MS 10000u /* as the ESP-IDF port's DEVUI_ESP_SEND_WAIT_MS */
#define P_CLOSE_WAIT_MS 500u  /* the close frame's wait, before the socket goes */
/* The close after the factory reset's UNPAIR: in the app's call (may_wait), after the close frame left the staging, the
 * wait for the cloud's acks of all that lwIP holds, before the socket goes; in the SDK's own turn (the reset made
 * offline, told at the next connection), no wait inside the turn: the phase OP_LINGER looks at it at each one, and this
 * is what the cloud has, after its acks, to close first. Without it the UNPAIR could still be in lwIP's queue (a young
 * connection's small window) when tcp_close ran, and a tcp_close with received bytes not read yet is a RST, which drops
 * that queue: on 20/12/2026, on a test ESP8266, the reset of the board flashed with another product's firmware, which
 * comes right after the HELLO_ACK, reached the cloud 1 time in 5 (5 in 5 when the info log slowed the board) */
#define P_CLOSE_ACK_MS 2000u
/* Another product's firmware (product_reset_now): after the factory reset, the restart waits this long, so lwIP sends
 * the FIN or the RST it holds */
#define P_RESTART_FLUSH_MS 500u
#define P_OPEN_TIMEOUT_MS 15000u      /* TLS and the upgrade, under the gateway's opening_timeout_ms (devui_waits.h) */
/* the TCP keep-alive under a NAT that forgets an idle connection (DEVUI_TCP_KEEPALIVE_* of devui_waits.h, 18/12/2026) */
#define P_TCP_KEEPALIVE_IDLE_S 120
#define P_TCP_KEEPALIVE_INTVL_S 15
#define P_TCP_KEEPALIVE_COUNT 4
#define P_DNS_TIMEOUT_MS 5000u        /* the gateway's name (lwIP's DNS, its own retries within it) */
#define P_TCP_TIMEOUT_MS 5000u        /* the TCP connection (writes then take 2 ms at most: tx_pump) */
/* The WebSocket silent for this long is taken as dead (as the ESP-IDF port's DEVUI_ESP_WS_SILENCE_MS): until the
 * HELLO_ACK, the spec's default ping of 30 s plus 75 s for the pong; then the server's interval plus its timeout */
#define P_SILENCE_MS 105000u
/* How long the big stack of BearSSL stays past the HELLO_ACK of the connection that follows one a curve ended for lack
 * of it (stack_short; the memory's review of 26/11/2026): what the cloud signs right after a HELLO_ACK is checked on
 * it. Any other connection gives it back at the turn of its HELLO_ACK. */
#define P_STACK_HOLD_MS 15000u
#ifndef DEVUI_8266_POLL_US
#define DEVUI_8266_POLL_US 10000u /* the recurrent function's period: the core asks a tick every 100 ms or less */
#endif
/* The port's log: errors and warnings by default, as the ESP32's (DevUI.begin sets the tag "devui" to WARN); a build may
 * ask for the info lines too (-DDEVUI_8266_LOG_LEVEL=2) and the measurements (-DDEVUI_MEASURE_LOG) */
#ifndef DEVUI_8266_LOG_LEVEL
#define DEVUI_8266_LOG_LEVEL 1
#endif

#define LOGE(fmt, ...) logf_P(0, PSTR(fmt), ##__VA_ARGS__)
#define LOGW(fmt, ...) logf_P(1, PSTR(fmt), ##__VA_ARGS__)
#define LOGI(fmt, ...) logf_P(2, PSTR(fmt), ##__VA_ARGS__)
#if defined(DEVUI_MEASURE_LOG)
#define MEASURE(fmt, ...) logf_P(-1, PSTR(fmt), ##__VA_ARGS__)
#else
#define MEASURE(fmt, ...) ((void)0)
#endif

extern "C" {
/* BearSSL's stack (devui_8266_stack.h): the port's own, not the core's StackThunk (decision 26 of 18/10). The thunks
 * below read its first three words. */
devui8266::Stack devui_8266_stk = {};
void devui_8266_stack_check();
void devui_8266_stack_smashed(int where);
void devui_8266_stack_smashed_inside(int where);
void __stack_chk_fail(void); /* the core's (core_esp8266_postmortem.cpp) */
/* The thunks of BearSSL's engine, as the core's WiFiClientSecure has them on its stack: each call on the port's */
unsigned char *devui_thunk_br_ssl_engine_recvapp_buf(const br_ssl_engine_context *cc, size_t *len);
void devui_thunk_br_ssl_engine_recvapp_ack(br_ssl_engine_context *cc, size_t len);
unsigned char *devui_thunk_br_ssl_engine_recvrec_buf(const br_ssl_engine_context *cc, size_t *len);
void devui_thunk_br_ssl_engine_recvrec_ack(br_ssl_engine_context *cc, size_t len);
unsigned char *devui_thunk_br_ssl_engine_sendapp_buf(const br_ssl_engine_context *cc, size_t *len);
void devui_thunk_br_ssl_engine_sendapp_ack(br_ssl_engine_context *cc, size_t len);
unsigned char *devui_thunk_br_ssl_engine_sendrec_buf(const br_ssl_engine_context *cc, size_t *len);
void devui_thunk_br_ssl_engine_sendrec_ack(br_ssl_engine_context *cc, size_t len);
/* two more the core's WiFiClientSecure calls on loop()'s stack: the flush encrypts a record (AES-GCM: ~1 KB of
 * frames), the reset seeds the DRBG and writes the ClientHello */
void devui_thunk_br_ssl_engine_flush(br_ssl_engine_context *cc, int force);
int devui_thunk_br_ssl_client_reset(br_ssl_client_context *cc, const char *server_name, int resume_session);
/* and the port's ECDSA */
int devui_8266_sign_raw(const uint8_t *priv, const uint8_t *hash, uint8_t *sig);
int devui_8266_pub_raw(const uint8_t *priv, uint8_t *pub);
int devui_8266_verify_raw(const uint8_t *key, const uint8_t *hash, const uint8_t *sig);
int devui_thunk_devui_8266_sign_raw(const uint8_t *priv, const uint8_t *hash, uint8_t *sig);
int devui_thunk_devui_8266_pub_raw(const uint8_t *priv, uint8_t *pub);
int devui_thunk_devui_8266_verify_raw(const uint8_t *key, const uint8_t *hash, const uint8_t *sig);
/* the firmware's Ed25519 (devui_ota, T43.2) */
int devui_8266_ed25519_raw(const uint8_t *sig, const uint8_t *pub, const uint8_t *msg, size_t len);
int devui_thunk_devui_8266_ed25519_raw(const uint8_t *sig, const uint8_t *pub, const uint8_t *msg, size_t len);
/* the measurement's (a sketch of the test setup reads them; nothing in the SDK needs them) */
uint32_t devui_8266_stack_refs();
uint32_t devui_8266_stack_size();
uint32_t devui_8266_stack_max_usage();
/* the test: a curve at will, through the port's own way to it (the stack it asks for, with a connection up or not);
 * the linker drops them, and the Ed25519 with them, from every sketch that does not call them */
int devui_8266_bench_curve(void);
int devui_8266_bench_ed25519(void);
bool devui_8266_bench_lose(void);
}

static_assert(offsetof(devui8266::Stack, bot) == DEVUI_8266_STK_BOT &&
                  offsetof(devui8266::Stack, top) == DEVUI_8266_STK_TOP &&
                  offsetof(devui8266::Stack, save) == DEVUI_8266_STK_SAVE,
              "the thunks read Stack's words by these offsets");

/* A thunk: devui_thunk_<fn> calls fn with the same arguments on the port's stack (call0 ABI: a2-a7 untouched; a12-a15
 * the callee's to keep), as the core's make_stack_thunk does on its own, with two differences. The caller's stack
 * pointer is cleared again on the way out, so a thunk called while one already runs (save not null: fn reached from
 * inside BearSSL) calls fn where it is, on this stack, instead of starting over at its top on what is in use (nothing
 * of the port does it today: poll never runs inside itself, s.in_poll, nor during an app's call, s.in_call). And the
 * check is the port's: the whole guard below the stack (stack_check, decision 27 of 19/10; the core's checks one
 * word, stack_thunk_fatal_smashing), from the caller's stack, with fn's result (a2, a3) kept in the two free words of
 * the 16 the thunk took there: the core's postmortem knows loop()'s and its own second stack, not this one, and from
 * here it would dump the DRAM from the heap up to its end. A nested call is not checked: the outermost one checks
 * what it ran, its own included. The interrupts of the Wi-Fi and the timers run on whichever stack they find: on this
 * one inside a call, which the measured peak includes. Neither this thunk nor the core's masks them: the stack pointer
 * changes in one instruction, always to a stack in use, and no interrupt calls a thunk. Every call holds a reference
 * (stack_take): with no stack, top is null. Each thunk in a section of its own (.text.devui_thunk_<fn>), so the
 * linker drops the ones nothing calls, and what they call: in the object's plain .text, which is never dropped, a
 * thunk keeps its function and everything under it in every sketch (the firmware's Ed25519 of the OTA's ESP8266
 * platform, T43.2, would take Monocypher into every sketch, OTA or not: +19 KB of flash and 0.2 KB of RAM). */
#define DEVUI_8266_THUNK(fn)                                                                                           \
    __asm__("\n"                                                                                                       \
    ".section .text.devui_thunk_" #fn ",\"ax\",@progbits\n"                                                            \
    ".literal_position\n"                                                                                              \
    ".global devui_thunk_" #fn "\n"                                                                                    \
    ".type devui_thunk_" #fn ", @function\n"                                                                           \
    ".align 4\n"                                                                                                       \
    "devui_thunk_" #fn ":\n"                                                                                           \
    "  addi a1, a1, -16          /* the caller's a0 and a15, on its stack */\n"                                        \
    "  s32i a0, a1, 12\n"                                                                                              \
    "  s32i a15, a1, 8\n"                                                                                              \
    "  movi a15, devui_8266_stk\n"                                                                                     \
    "  l32i a0, a15, 8           /* save: on this stack already? */\n"                                                 \
    "  bnez a0, .LN_DSTK_" #fn "\n"                                                                                    \
    "  s32i a1, a15, 8           /* save = the caller's stack pointer */\n"                                            \
    "  l32i a1, a15, 4           /* the stack pointer = top */\n"                                                      \
    "  call0 " #fn "\n"                                                                                                \
    "  movi a15, devui_8266_stk\n"                                                                                     \
    "  l32i a1, a15, 8           /* back on the caller's stack */\n"                                                   \
    "  movi a0, 0\n"                                                                                                   \
    "  s32i a0, a15, 8           /* save = null */\n"                                                                  \
    "  s32i a2, a1, 0            /* fn's result, while the guard is checked */\n"                                      \
    "  s32i a3, a1, 4\n"                                                                                               \
    "  call0 devui_8266_stack_check /* the guard, from the caller's stack: no return once written */\n"                \
    "  l32i a2, a1, 0\n"                                                                                               \
    "  l32i a3, a1, 4\n"                                                                                               \
    "  l32i a15, a1, 8\n"                                                                                              \
    "  l32i a0, a1, 12\n"                                                                                              \
    "  addi a1, a1, 16\n"                                                                                              \
    "  ret\n"                                                                                                          \
    ".LN_DSTK_" #fn ":\n"                                                                                              \
    "  call0 " #fn "             /* inside a thunk already: where it is */\n"                                          \
    "  l32i a15, a1, 8\n"                                                                                              \
    "  l32i a0, a1, 12\n"                                                                                              \
    "  addi a1, a1, 16\n"                                                                                              \
    "  ret\n"                                                                                                          \
    ".size devui_thunk_" #fn ", . - devui_thunk_" #fn "\n"                                                             \
    )

extern "C" {
DEVUI_8266_THUNK(br_ssl_engine_recvapp_buf);
DEVUI_8266_THUNK(br_ssl_engine_recvapp_ack);
DEVUI_8266_THUNK(br_ssl_engine_recvrec_buf);
DEVUI_8266_THUNK(br_ssl_engine_recvrec_ack);
DEVUI_8266_THUNK(br_ssl_engine_sendapp_buf);
DEVUI_8266_THUNK(br_ssl_engine_sendapp_ack);
DEVUI_8266_THUNK(br_ssl_engine_sendrec_buf);
DEVUI_8266_THUNK(br_ssl_engine_sendrec_ack);
DEVUI_8266_THUNK(br_ssl_engine_flush);
DEVUI_8266_THUNK(br_ssl_client_reset);

/* Straight to the FIFOs of UART0 and UART1, as the core's postmortem writes (uart_write_char_d: both, one byte at a
 * time): ets_printf goes through the putc the core installs, which drops every byte unless the sketch turned the debug
 * output on (Serial.setDebugOutput(true), DEBUG_ESP_PORT); the message of an overflow must come out in any sketch
 * (decision 28 of 19/10), and on UART1 too (TX on GPIO2), where a board whose UART0 is the app's reads the core's
 * postmortem (decision 32 of 19/10). */
static void uart_put(char c)
{
    while (((USS(0) >> USTXC) & 0xff) >= 0x7e) {
    }
    USF(0) = c;
    while (((USS(1) >> USTXC) & 0xff) >= 0x7e) {
    }
    USF(1) = c;
}

static void uart_say_P(PGM_P text)
{
    for (char c; (c = (char)pgm_read_byte(text++)) != 0;) {
        if (c == '\n') {
            uart_put('\r');
        }
        uart_put(c);
    }
}

static void uart_say_u(uint32_t v)
{
    char d[10];
    int n = 0;
    do {
        d[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    while (n > 0) {
        uart_put(d[--n]);
    }
}

/* Where the guard was found written (devui_8266_stack_smashed's where) */
enum : int {
    GUARD_AT_THUNK = 0, /* a thunk's way out */
    GUARD_AT_X509,      /* the port's callbacks of the chain (XW_VT), between BearSSL's steps inside one call */
    GUARD_AT_EC,        /* after each multiplication of points of the engine and the chain (EC_GUARDED) */
    GUARD_AT_KEY,       /* after each multiplication of points of the device's key (EC_P256_GUARDED) */
};

/* The guard below BearSSL's stack, whole: each thunk's last step (DEVUI_8266_THUNK), on the caller's stack */
void devui_8266_stack_check()
{
    if (!devui8266::stack_guard_ok(devui_8266_stk)) {
        devui_8266_stack_smashed(GUARD_AT_THUNK);
    }
}

void devui_8266_stack_smashed(int where)
{
    /* memory below the stack is overwritten: no return, the core's postmortem reports it ("Stack smashing detected",
     * ctx: cont) and restarts */
    uart_say_P(PSTR("\nFATAL ERROR: devui: BearSSL's stack overflowed into the guard below it (at "));
    uart_say_P(where == GUARD_AT_X509  ? PSTR("the chain")
               : where == GUARD_AT_EC  ? PSTR("a curve")
               : where == GUARD_AT_KEY ? PSTR("the device's key")
                                       : PSTR("a thunk"));
    uart_say_P(PSTR("; stack "));
    uart_say_u(devui_8266_stk.words * 4u);
    uart_say_P(PSTR(" B, guard "));
    uart_say_u(devui_8266_stk.guard * 4u);
    uart_say_P(PSTR(" B, used "));
    uart_say_u(devui8266::stack_max_usage(devui_8266_stk));
    uart_say_P(PSTR(" B): build with a larger DEVUI_8266_BSSL_STACK (the handshake, the P-256) or "
                    "DEVUI_8266_BSSL_STACK_ONLINE (a connection that is up)\n"));
    __stack_chk_fail();
}

} // extern "C"

/* The same from inside a call on BearSSL's stack (the port's callbacks, in the middle of one of BearSSL's calls): back
 * on the caller's stack first (save), so the postmortem tells "ctx: cont" and dumps that one, not the DRAM from here
 * to its end; where it is when no thunk runs (save null). No return. */
__asm__("\n"
        ".text\n"
        ".literal_position\n"
        ".global devui_8266_stack_smashed_inside\n"
        ".type devui_8266_stack_smashed_inside, @function\n"
        ".align 4\n"
        "devui_8266_stack_smashed_inside:\n"
        "  movi a15, devui_8266_stk\n"
        "  l32i a15, a15, 8           /* save */\n"
        "  beqz a15, 1f\n"
        "  mov a1, a15\n"
        "1:\n"
        "  call0 devui_8266_stack_smashed /* where, in a2 */\n"
        ".size devui_8266_stack_smashed_inside, . - devui_8266_stack_smashed_inside\n");

namespace {

/* The guard checked between BearSSL's steps inside one call too (decision 27: where it is cheap, 64 words): an
 * overflow is caught at the step that made it, before the rest of the call (the key exchange runs ~1 s at 160 MHz)
 * leaves the interrupts and BearSSL itself time to use the heap it wrote */
inline void guard_point(int where)
{
    if (!devui8266::stack_guard_ok(devui_8266_stk)) {
        devui_8266_stack_smashed_inside(where);
    }
}

/* The curves of the engine (the key exchange, the server's signature) and of the chain's checks, each multiplication
 * followed by the guard's check: br_ec_all_m15's own functions under it */
uint32_t ecg_mul(unsigned char *g, size_t glen, const unsigned char *x, size_t xlen, int curve)
{
    uint32_t r = br_ec_all_m15.mul(g, glen, x, xlen, curve);
    guard_point(GUARD_AT_EC);
    return r;
}

size_t ecg_mulgen(unsigned char *r, const unsigned char *x, size_t xlen, int curve)
{
    size_t n = br_ec_all_m15.mulgen(r, x, xlen, curve);
    guard_point(GUARD_AT_EC);
    return n;
}

uint32_t ecg_muladd(unsigned char *a, const unsigned char *b, size_t len, const unsigned char *x, size_t xlen,
                    const unsigned char *y, size_t ylen, int curve)
{
    uint32_t r = br_ec_all_m15.muladd(a, b, len, x, xlen, y, ylen, curve);
    guard_point(GUARD_AT_EC);
    return r;
}

const unsigned char *ecg_generator(int curve, size_t *len)
{
    return br_ec_all_m15.generator(curve, len);
}

const unsigned char *ecg_order(int curve, size_t *len)
{
    return br_ec_all_m15.order(curve, len);
}

size_t ecg_xoff(int curve, size_t *len)
{
    return br_ec_all_m15.xoff(curve, len);
}

/* the curves br_ec_all_m15 serves (P-256, P-384, P-521, Curve25519: bearssl_ec.h's ids) */
const br_ec_impl EC_GUARDED = {(uint32_t)((1u << BR_EC_secp256r1) | (1u << BR_EC_secp384r1) | (1u << BR_EC_secp521r1) |
                                          (1u << BR_EC_curve25519)),
                               ecg_generator, ecg_order, ecg_xoff, ecg_mul, ecg_mulgen, ecg_muladd};

/* The device's own P-256 (devui_8266_sign_raw, pub_raw and verify_raw: the HELLO's signature, the public key, the
 * checks of a signature and of a point), each multiplication followed by the guard's check, as the engine's curves
 * (decision 30 of 19/10): br_ec_p256_m15's own functions under it. The table in DRAM, as EC_GUARDED (decision 31). */
uint32_t ecp_mul(unsigned char *g, size_t glen, const unsigned char *x, size_t xlen, int curve)
{
    uint32_t r = br_ec_p256_m15.mul(g, glen, x, xlen, curve);
    guard_point(GUARD_AT_KEY);
    return r;
}

size_t ecp_mulgen(unsigned char *r, const unsigned char *x, size_t xlen, int curve)
{
    size_t n = br_ec_p256_m15.mulgen(r, x, xlen, curve);
    guard_point(GUARD_AT_KEY);
    return n;
}

uint32_t ecp_muladd(unsigned char *a, const unsigned char *b, size_t len, const unsigned char *x, size_t xlen,
                    const unsigned char *y, size_t ylen, int curve)
{
    uint32_t r = br_ec_p256_m15.muladd(a, b, len, x, xlen, y, ylen, curve);
    guard_point(GUARD_AT_KEY);
    return r;
}

const unsigned char *ecp_generator(int curve, size_t *len)
{
    return br_ec_p256_m15.generator(curve, len);
}

const unsigned char *ecp_order(int curve, size_t *len)
{
    return br_ec_p256_m15.order(curve, len);
}

size_t ecp_xoff(int curve, size_t *len)
{
    return br_ec_p256_m15.xoff(curve, len);
}

/* the curve br_ec_p256_m15 serves (P-256 only) */
const br_ec_impl EC_P256_GUARDED = {(uint32_t)(1u << BR_EC_secp256r1),
                                    ecp_generator, ecp_order, ecp_xoff, ecp_mul, ecp_mulgen, ecp_muladd};

} // namespace

extern "C" {
uint32_t devui_8266_stack_refs()
{
    return devui_8266_stk.refs;
}

uint32_t devui_8266_stack_size()
{
    return devui_8266_stk.words * 4u;
}

uint32_t devui_8266_stack_max_usage()
{
    return devui8266::stack_max_usage(devui_8266_stk);
}
}

namespace {

/* BearSSL's stack lives in the DRAM (as the core's: an IRAM heap would be slow for the interrupts on it, and the core
 * saw soft resets) */
void *stack_alloc(size_t n)
{
    HeapSelectDram ephemeral;
    return malloc(n);
}

/* A reference to BearSSL's stack with at least `need` bytes, and its return (below, with the program's state: the two
 * sizes of devui_8266_stack.h) */
bool stack_take(uint32_t need = DEVUI_8266_BSSL_STACK);
void stack_drop();
void stack_short(uint32_t need);

} // namespace

static_assert(DEVUI_8266_BSSL_STACK_ONLINE % 4u == 0u && DEVUI_8266_BSSL_STACK_ONLINE >= 1536u &&
                  DEVUI_8266_BSSL_STACK_ONLINE <= DEVUI_8266_BSSL_STACK,
              "the stack of a connection that is up: the records took 1,512 B on a test board");
static_assert(DEVUI_8266_ED25519_STACK <= DEVUI_8266_BSSL_STACK, "the Ed25519 runs on a stack the P-256's one holds");
static_assert(BR_ERR_TOO_LARGE == devui8266::TLS_ERR_TOO_LARGE, "devui_8266_x509.h names BearSSL's error by its number");

/* The roots of the build, in the flash: those of devui_endpoint_local.h (devui_arduino.h), which the package always
 * has: the production's by default, a test setup's or a self-host's with --endpoint; a sketch may name others in ca_pem */
#if CONFIG_DEVUI_ENDPOINT_TEST
static const char s_build_roots[] PROGMEM = DEVUI_ENDPOINT_ROOTS_PEM;
#define DEVUI_BUILD_ROOTS s_build_roots
#ifdef DEVUI_ENDPOINT_OWNER_KEYS
/* the cloud's owner keys of the build (F3 T4.6, spec §13c.7), in the flash */
static const uint8_t s_owner_keys[DEVUI_ENDPOINT_OWNER_KEYS_N][65] PROGMEM = DEVUI_ENDPOINT_OWNER_KEYS;
#endif
#endif

namespace {

/* --- log ------------------------------------------------------------------------------------------------------------- */

/* level -1: a measurement, always (only compiled with DEVUI_MEASURE_LOG) */
void logf_P(int level, PGM_P fmt, ...)
{
    static const char L[] PROGMEM = "EWI";
    if (level > DEVUI_8266_LOG_LEVEL) {
        return;
    }
#if !DEVUI_ARDUINO_SERIAL
    (void)fmt; /* the serial is not the SDK's (DevUI.cpp, DEVUI_ARDUINO_SERIAL) */
    (void)L;
#else
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf_P(line, sizeof line, fmt, ap);
    va_end(ap);
    if (level < 0) {
        Serial.printf_P(PSTR("devui: %s\n"), line);
    } else {
        Serial.printf_P(PSTR("%c devui: %s\n"), (char)pgm_read_byte(L + level), line);
    }
#endif
}

/* msg (in the flash or in the RAM) starts with head (in the flash) */
bool starts_with_P(const char *msg, const char *head, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++) {
        if (pgm_read_byte(msg + i) != pgm_read_byte(head + i)) {
            return false; /* a shorter msg stops at its NUL, which no character of head is */
        }
    }
    return true;
}

/* msg is a contract line: the pairing code's, "pair code " (F2 T12.9e), or the identity's, "identity " (the hub's
 * proposal of 24/11/2026, recording through the portal) */
bool is_pair_line(const char *msg)
{
    static const char pair[] PROGMEM = "pair code ";
    static const char identity[] PROGMEM = "identity ";
    return starts_with_P(msg, pair, sizeof pair - 1u) || starts_with_P(msg, identity, sizeof identity - 1u);
}

/* the core's log (devui_hal.h): its texts are in the flash here (DEVUI_STR), or built in the RAM; print reads both. The
 * pairing code's contract line, an INFO, goes to DevUI.cpp whatever the level (devui_arduino_pair_line). */
void l_write(void *ctx, devui_log_level_t level, const char *msg)
{
    static const char L[] PROGMEM = "EWID";
    (void)ctx;
    if (level == DEVUI_LOG_INFO && is_pair_line(msg)) {
        devui_arduino_pair_line(msg); /* built in the RAM (devui_pair_line) */
        return;
    }
    if ((int)level > DEVUI_8266_LOG_LEVEL || !DEVUI_ARDUINO_SERIAL) {
        return;
    }
    Serial.write((char)pgm_read_byte(L + (level & 3)));
    Serial.print(F(" devui: "));
    Serial.println(FPSTR(msg));
}

/* --- the program's state ---------------------------------------------------------------------------------------------- */

typedef struct {
    uint16_t session; /* 0 = free */
    uint8_t role;
    uint8_t kind; /* DEVUI_SESSION_BROWSER, DEVUI_SESSION_API or DEVUI_SESSION_DEVICE (F3 B18) */
} sess_slot_t;

/* The phases of an opening (open_step), and the close that waits for the UNPAIR to arrive (linger_turn) */
enum : uint8_t { OP_NONE = 0, OP_DNS, OP_TCP, OP_TLS, OP_WAIT_101, OP_LINGER };

/* WiFiClient with the two things the port needs that it keeps protected: a client over a pcb the port connects itself
 * (lwIP's tcp_connect, looked at a turn at a time; WiFiClient::connect waits up to its timeout in the SDK's thread), and
 * a close that does not wait for the peer's acks (WiFiClient::stop flushes first, up to 300 ms with the peer silent) */
class Tcp : public WiFiClient {
public:
    Tcp() = default;
    explicit Tcp(ClientContext *c) : WiFiClient(c)
    {
    }
    void close_now()
    {
        if (_client != nullptr) {
            (void)_client->close(); /* tcp_close: lwIP sends what it holds, then the FIN, by itself */
        }
    }
};

/* The transport of the current attempt; allocated at the first devui_start (heap), never freed */
struct Transport {
    Tcp tcp;
    br_ssl_client_context *cc;
    br_x509_minimal_context *xc;
    struct {
        const br_x509_class *vtable;
        br_x509_minimal_context *inner;
    } xw; /* the X.509 engine wrapped: the dates are the SDK's */
    uint8_t *ibuf, *obuf;
    BearSSL::X509List *ta;
    bool thunk; /* holds a reference to the second stack */
    bool open;  /* the WebSocket is up */
    bool reading; /* a message of rbuf is with the core, or with the app: the buffer stays as it is until it returns */
    uint8_t phase;     /* an opening in progress (OP_TLS, OP_WAIT_101), OP_LINGER, or OP_NONE */
    uint32_t deadline; /* the opening's */
    devui8266::Linger linger; /* OP_LINGER's */
    uint32_t last_rx_ms, last_ping_ms;
    uint8_t *txs;            /* the way out's staging (P_TXSTAGE B, heap, while connected) */
    size_t txs_len;
    uint32_t tx_progress_ms; /* the last time the way out moved, or its first byte waiting */
    bool tx_refused;         /* an app's send was refused for room (ESP_ERR_NO_MEM): DEVUI_EV_TX_READY when it has */
    char accept[29];         /* the Sec-WebSocket-Accept the 101 must carry (ws_request) */
    size_t rlen;
    devui8266::WsRx ws; /* a message in fragments, joined at rbuf's start */
    uint8_t rbuf[P_RBUF];
};

struct State {
    devui_config_t cfg;
    devui_conn_t *conn;
    Transport *tr;
    bool running;
    bool scheduled;      /* the recurrent function is in the core's list (once per program) */
    bool in_poll;        /* the SDK is running now (poll): a devui_stop from a callback waits for its end */
    bool prefs_due;      /* the account's preferences changed: prefs_turn applies them and tells the app */
    bool prefs_queued;   /* prefs_turn is in the core's list */
    bool in_call;        /* an app's call is inside the core: poll, which a delay() or yield() in it may run, waits */
    bool stop_asked;
    bool reset_asked;    /* devui_factory_reset inside a callback: poll runs it once the callback returned */
    uint32_t owner_event; /* inside OWNER_CHANGED: its generation, which the core stores after it; else 0 */
    bool resetting;      /* a factory reset is running: one asked by its own callbacks is this one */
    bool product_reset;  /* this boot's project_key differs from the one kept (product_check): reset once online */
    bool may_wait;       /* the factory reset's UNPAIR: t_send waits for room (P_SEND_WAIT_MS), as before 18/10 */
    uint32_t sys_warned; /* the last warning of a call from the system's context (one each 5 s at most) */
    devui_status_t status;
    uint32_t live_conn;  /* the core's conn_seq while online, 0 otherwise */
    devui_start_reason_t first_reason;
    /* the attempts: gen counts them; why says the first cause of each one's end (devui_why.h) */
    uint32_t gen, reported_gen, opened_gen;
    devui_why_t why;
    /* LAST_DROP of the HELLO (spec §6.2.1, P61): the OFFLINE of the last connection that was online since boot (0 and
     * 0: none yet) */
    uint8_t last_drop;
    uint16_t last_drop_code;
    bool close_pending; /* t_close ran: the core hears it after the call returns */
    bool net_wait;      /* the current wait comes from the network, not from the server */
    uint32_t net_base;  /* the core's count of failures when it began (devui_conn_network_back) */
    bool ever_ready;
    bool link_up;       /* the Wi-Fi had an IP at the last poll */
    /* the memory's review of 26/11/2026 */
    bool tls_full;         /* a gateway of this boot did not negotiate the small records: the 4 KiB buffer (P_TLS_IN) */
    bool stack_online;     /* the connection got its HELLO_ACK: BearSSL's stack rests at DEVUI_8266_BSSL_STACK_ONLINE */
    bool stack_shrink_due; /* it just did (e_state): the stack shrinks at the end of a turn (step) */
    bool stack_hold;       /* a curve ended a connection for lack of its stack (stack_short): the next one keeps the big
                            * stack P_STACK_HOLD_MS past its HELLO_ACK */
    uint16_t ping_interval_s; /* here, in the hole the bools leave: the pointer below then costs no byte */
    uint32_t stack_ready_ms; /* when the HELLO_ACK came */
    /* the binary contract (P95): NULL until the first devui_publish, the only one that names the engine */
    devui_conn_contract_t *contract;
    uint32_t silence_ms;
    /* trust (T4.2): the clock floor, and the next value of it from the chain verified in this attempt */
    int64_t clock_floor;
    int64_t floor_candidate, leaf_nb, int_na;
    /* the name of the attempt: dns_found (lwIP's thread) writes them, for the attempt that asked (gen) only */
    volatile uint8_t dns_state; /* 0 waiting, 1 found (dns_ip), 2 not found */
    bool restart_due;           /* the update's restart waits for the samples (CtRestart) */
    uint16_t restart_ms;        /* since when: the low half of millis() */
    ip_addr_t dns_ip;
    uint8_t cert_i;
    /* the key */
    uint8_t d[32];
    uint8_t pub[65];
    bool key_ready;
    sess_slot_t sessions[DEVUI_RX_MAX_SESSIONS];
    char platform[32]; /* the HELLO's PLATFORM_VERSION: "arduino-esp8266 3.1.2" */
    const uint8_t *ev_user;
    uint8_t ev_kind; /* the SESSION_KIND of the SESSION_OPEN being emitted (F3 B18) */
#if defined(DEVUI_MEASURE_LOG)
    uint64_t at_connecting, at_tcp, at_cert, at_ws; /* the steps of an opening (T7.4), us */
    uint32_t again_n, again_at; /* the frames refused with DEVUI_ERR_AGAIN, told each 5 s */
#endif
};

State s; /* zeroed, in the .bss */

/* A call of the API from the system's context (a handler of a Wi-Fi event, a Ticker's callback: they run in the SYS
 * context, whenever the sketch's thread yields) is refused, always, with ESP_ERR_INVALID_STATE (decision of 18/10,
 * item 7; logged at most once each 5 s): the core is not reentrant, and the sketch's thread may be inside it, suspended
 * in a yield of its own (a callback's delay()); and even with the SDK idle, a call from there would run the core in a
 * context that must not wait or yield. Before, it was refused only when the SDK was busy, so the same call passed or
 * not by the moment it came (a Ticker at 20 Hz: 335 of 379 passed, measured on 18/10). From the sketch's thread
 * (setup, loop, the SDK's callbacks, a function of schedule_function or Ticker::attach_scheduled) can_yield() is
 * true. */
bool from_sys()
{
    if (can_yield()) {
        return false;
    }
    if (s.sys_warned == 0 || millis() - s.sys_warned >= 5000u) {
        s.sys_warned = millis() | 1u;
        LOGW("chamada da API fora da thread do sketch (evento do Wi-Fi, Ticker): recusada; use schedule_function");
    }
    return true;
}

/* An app's call into the core: while it runs, the recurrent function does nothing (a wait for room in the way out, or
 * the close frame's, yields, and the core runs in one call at a time) */
struct InCall {
    bool was;
    InCall() : was(s.in_call)
    {
        s.in_call = true;
    }
    ~InCall()
    {
        s.in_call = was;
    }
};

/* The app's callbacks (devui_cb.h): one thread, so no lock (devui_sync_t zeroed, decision of 16/10, item 12a). */
devui_cb_group_t s_cbs = {{nullptr, nullptr, nullptr, nullptr, nullptr}, nullptr};
devui_cb_slot_t s_on_msg;
devui_cb_slot_t s_on_ev;

void emit_ev(const devui_event_t *ev)
{
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *ctx;
    if (devui_cb_begin(&s_cbs, &s_on_ev, &call, &fn, &ctx)) {
        ((void (*)(const devui_event_t *, void *))fn)(ev, ctx);
        devui_cb_end(&s_cbs, &call);
    }
}

void emit(devui_event_type_t type, uint16_t session, uint8_t role, bool reopened, uint8_t result)
{
    devui_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    ev.session = session;
    ev.role = role;
    ev.reopened = reopened;
    ev.result = result;
    ev.user = s.ev_user;
    ev.session_kind = s.ev_kind;
    emit_ev(&ev);
}

void why(uint8_t reason, uint16_t code)
{
    devui_why_note(&s.why, s.gen, reason, code);
}

/* --- storage -----------------------------------------------------------------------------------------------------------
 * One sector of 4 KB of the SDK's own: the one between the end of the file system (FS_end) and the EEPROM's sector
 * (EEPROM_start), which the core's flash layouts with a file system leave unused. In the layouts of a 4 MB flash
 * (eagle.flash.4m1m.ld, the PlatformIO's default for the esp12e and the nodemcuv2; 4m2m, the Arduino IDE's; 4m3m), all
 * of the core 3.1.2, in offsets of the flash (the symbols minus 0x40200000):
 *
 *   0x000000-0x0FFFFF  the sketch (1,044,464 B at most: irom0 ends at 0x100000)
 *   then               free space, which an OTA of the sketch writes from the top down: [_FS_start - size, _FS_start)
 *   0x300000 (4m1m), 0x200000 (4m2m), 0x100000 (4m3m) - 0x3F9FFF   the file system (LittleFS or SPIFFS, _FS_end
 *                      0x3FA000 exclusive: 125, 253 or 381 blocks of 8 KB)
 *   0x3FA000-0x3FAFFF  THIS SECTOR: past the file system's end, below the EEPROM; no part of the core writes it
 *   0x3FB000-0x3FBFFF  the EEPROM of the core (_EEPROM_start): the app's (EEPROM.begin/commit)
 *   0x3FC000-0x3FFFFF  the NONOS SDK's: RF calibration and the Wi-Fi's settings (ESP.eraseConfig erases these 16 KB)
 *
 * So it survives a new sketch (the upload writes from 0x0 only), an OTA of the sketch (it writes below _FS_start), an
 * OTA or upload of the file system ([_FS_start, _FS_end)), a LittleFS.format() or SPIFFS.format() (the same range), an
 * EEPROM.commit() of the app (its own sector) and ESP.eraseConfig() (the last 16 KB). An erase of the whole flash
 * (esptool erase-flash, or the Arduino IDE's Tools > Erase Flash: "All Flash Contents") erases it, as it erases the
 * ESP32's partition `devui`: a new identity. The same gap exists in 2m1m, 2m512, 8m6m, 8m7m, 16m14m and 16m15m (at
 * _FS_end each). A layout without it (4m, 2m, 1m, 512k: no file system, or one that ends at the EEPROM) is refused by
 * devui_start (ESP_ERR_NOT_SUPPORTED, logged): no sector there is out of reach of the sketch, the OTA or the FS.
 *
 * The log in it, and the rules that keep its compactions (the one moment a reset can cost the key) rare:
 * devui_8266_store.h. The flash layout's limits come from flash_hal.h's FS_end and EEPROM_start, which a build with
 * FLASH_MAP_SUPPORT (the layout chosen at boot by the chip's size) also has. */

using devui8266::TAG_FLOOR;
using devui8266::TAG_KEY;

struct StoreKey {
    const char *name; /* in the flash */
    uint8_t tag;
};

const char K_KEY[] PROGMEM = "key";
const char K_WINDOW[] PROGMEM = DEVUI_STORE_WINDOW_KEY;
const char K_OWNER[] PROGMEM = DEVUI_STORE_OWNER_KEY;
const char K_OGEN[] PROGMEM = DEVUI_STORE_OWNER_GEN_KEY;
const char K_PAIRCODE[] PROGMEM = DEVUI_STORE_PAIR_CODE_KEY;
const char K_FLOOR[] PROGMEM = DEVUI_STORE_FLOOR_KEY;
const char K_PAIRBASE[] PROGMEM = DEVUI_STORE_PAIR_BASE_KEY;
const char K_OKEYS[] PROGMEM = DEVUI_STORE_OWNER_KEYS_KEY;
/* the firmware update's (devui_8266_ota.cpp, T43.2): the engine's keys */
const char K_FW_FLOOR[] PROGMEM = DEVUI_OTA_KEY_FLOOR;
const char K_FW_RUN[] PROGMEM = DEVUI_OTA_KEY_RUN;
const char K_FW_LAST[] PROGMEM = DEVUI_OTA_KEY_LAST;
const char K_FW_BRAKE[] PROGMEM = DEVUI_OTA_KEY_BRAKE;
const char K_FW_DOING[] PROGMEM = DEVUI_OTA_KEY_DOING;
const char K_FW_PEND[] PROGMEM = DEVUI_OTA_KEY_PEND;
const char K_FW_NORB[] PROGMEM = DEVUI_OTA_KEY_NORB;
const char K_FW_FLRING[] PROGMEM = DEVUI_OTA_KEY_FLRING;
const char K_RESET[] PROGMEM = DEVUI_STORE_RESET_KEY;
const char K_PREFS[] PROGMEM = DEVUI_STORE_PREFS_KEY; /* not in the log: devui_8266_store.h, prefs_* */

/* the core's keys and their tags (devui_8266_store.h) */
const StoreKey KEYS[] PROGMEM = {
    {K_KEY, devui8266::TAG_KEY},           {K_WINDOW, devui8266::TAG_WINDOW}, {K_OWNER, devui8266::TAG_OWNER},
    {K_OGEN, devui8266::TAG_OGEN},         {K_PAIRCODE, devui8266::TAG_PAIRCODE},
    {K_FLOOR, devui8266::TAG_FLOOR},       {K_PAIRBASE, devui8266::TAG_PAIRBASE},
    {K_OKEYS, devui8266::TAG_OKEYS},
    {K_FW_FLOOR, devui8266::TAG_FW_FLOOR}, {K_FW_RUN, devui8266::TAG_FW_RUN}, {K_FW_LAST, devui8266::TAG_FW_LAST},
    {K_FW_BRAKE, devui8266::TAG_FW_BRAKE}, {K_FW_DOING, devui8266::TAG_FW_DOING}, {K_FW_PEND, devui8266::TAG_FW_PEND},
    {K_FW_NORB, devui8266::TAG_FW_NORB},   {K_FW_FLRING, devui8266::TAG_FW_FLRING},
    {K_RESET, devui8266::TAG_RESET},
};
static_assert(devui8266::ST_TAGS == 18u && sizeof KEYS / sizeof KEYS[0] == devui8266::ST_TAGS - 1u &&
                  devui8266::TAG_PKEY == 17u,
              "a key of the core or of the OTA for each tag of devui_8266_store.h, but the port's own TAG_PKEY");
static_assert(DEVUI_OTA_LEN_RUN == 36u && DEVUI_OTA_LEN_PEND == 40u && DEVUI_OTA_LEN_LAST == 7u &&
                  DEVUI_OTA_LEN_BRAKE == 6u && DEVUI_OTA_LEN_FLOOR == 4u && DEVUI_OTA_LEN_DOING == 4u &&
                  DEVUI_OTA_LEN_NORB == 1u && DEVUI_OTA_LEN_FLRING == 37u,
              "the OTA's records fit their tags (devui_8266_store.h, tag_max)");

uint32_t st_base; /* the sector's offset in the flash; 0 = none (a layout without the gap) */
devui8266::Store st;

bool f_read(uint32_t off, void *buf, size_t n)
{
    return ESP.flashRead(st_base + off, (uint32_t *)buf, n);
}

bool f_write(uint32_t off, const void *buf, size_t n)
{
    return ESP.flashWrite(st_base + off, (const uint32_t *)buf, n);
}

bool f_erase()
{
    return ESP.flashEraseSector(st_base / FLASH_SECTOR_SIZE);
}

const devui8266::StoreFlash FLASH_OPS = {f_read, f_write, f_erase};

/* The sector of the layout this sketch was built with, or 0 (see above). */
uint32_t store_sector()
{
    uint32_t fs_start = (uint32_t)FS_start, fs_end = (uint32_t)FS_end, ee = (uint32_t)EEPROM_start;
    if (fs_end <= fs_start || ee < fs_end + FLASH_SECTOR_SIZE || (fs_end & (FLASH_SECTOR_SIZE - 1)) != 0 ||
        fs_end < 0x40200000u) {
        return 0;
    }
    return fs_end - 0x40200000u;
}

bool store_open()
{
    if (st.open) {
        return true;
    }
    st_base = store_sector();
    if (st_base == 0) {
        return false;
    }
    devui8266::store_open(st, &FLASH_OPS);
    return true;
}

int store_get(uint8_t tag, uint8_t *buf, size_t cap)
{
    return devui8266::store_get(st, tag, buf, cap);
}

bool store_set(uint8_t tag, const uint8_t *val, uint8_t len)
{
    return store_open() && devui8266::store_set(st, tag, val, len);
}

bool key_of(const char *name, StoreKey *out)
{
    for (size_t i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++) {
        memcpy_P(out, &KEYS[i], sizeof *out);
        if (strcmp_P(name, out->name) == 0) {
            return true;
        }
    }
    return false;
}

int s_load(void *ctx, const char *key, void *buf, size_t *len)
{
    StoreKey k;
    (void)ctx;
    if (!st.open) {
        return DEVUI_ERR;
    }
    int n;
    if (strcmp_P(key, K_PREFS) == 0) {
        n = devui8266::prefs_get(st, (uint8_t *)buf, *len);
    } else if (key_of(key, &k)) {
        n = store_get(k.tag, (uint8_t *)buf, *len);
    } else {
        return DEVUI_ERR_NOT_FOUND; /* a key the port does not keep (the trust orders', compiled out here) */
    }
    if (n == -1) {
        return DEVUI_ERR_NOT_FOUND;
    }
    if (n < 0) {
        return DEVUI_ERR;
    }
    *len = (size_t)n;
    return DEVUI_OK;
}

int s_store(void *ctx, const char *key, const void *buf, size_t len)
{
    StoreKey k;
    (void)ctx;
    if (st.open && strcmp_P(key, K_PREFS) == 0) {
        return len <= DEVUI_PREFS_STORE_MAX && devui8266::prefs_set(st, (const uint8_t *)buf, (uint8_t)len) ? DEVUI_OK
                                                                                                            : DEVUI_ERR;
    }
    if (!st.open || !key_of(key, &k) || len > devui8266::tag_max(k.tag)) {
        return DEVUI_ERR;
    }
    /* store_put: the window only when it moved enough (devui_8266_store.h) */
    return devui8266::store_put(st, k.tag, (const uint8_t *)buf, (uint8_t)len) ? DEVUI_OK : DEVUI_ERR;
}

/* --- crypto ------------------------------------------------------------------------------------------------------------- */

} // namespace

extern "C" int devui_8266_sign_raw(const uint8_t *priv, const uint8_t *hash, uint8_t *sig)
{
    br_ec_private_key sk = {BR_EC_secp256r1, (unsigned char *)priv, 32};
    /* RFC 6979: BearSSL's ECDSA draws k deterministically from the key and the hash (HMAC-DRBG over SHA-256) */
    return (int)br_ecdsa_i15_sign_raw(&EC_P256_GUARDED, &br_sha256_vtable, hash, &sk, sig);
}

extern "C" int devui_8266_pub_raw(const uint8_t *priv, uint8_t *pub)
{
    br_ec_private_key sk = {BR_EC_secp256r1, (unsigned char *)priv, 32};
    br_ec_public_key pk;
    return (int)br_ec_compute_pub(&EC_P256_GUARDED, &pk, pub, &sk);
}

extern "C" int devui_8266_verify_raw(const uint8_t *key, const uint8_t *hash, const uint8_t *sig)
{
    br_ec_public_key pk = {BR_EC_secp256r1, (unsigned char *)key, 65};
    if (sig == nullptr) {
        /* the point alone: a multiplication by 1 decodes and checks it (0 when it is not on the curve) */
        uint8_t q[65];
        static const uint8_t one[1] = {1};
        memcpy(q, key, 65);
        return (int)EC_P256_GUARDED.mul(q, 65, one, 1, BR_EC_secp256r1);
    }
    return (int)br_ecdsa_i15_vrfy_raw(&EC_P256_GUARDED, hash, 32, &pk, sig, 64);
}

/* The firmware's Ed25519 (devui_ota, T43.2; firmware-1.md §4): Monocypher 4.0.2's crypto_ed25519_check, the same as the
 * ESP-IDF's (ports/esp-idf/devui_ota/devui_ota_ed25519.c; the form of the key, the R and S < L the core checked first,
 * devui_fw_ed25519_verify). On the port's stack, as the P-256: it takes 1.9 KB of stack (T37.4, measured alone on
 * loop()'s), and under the SDK's turn loop()'s 4 KB have not that to spare. 140 ms at 160 MHz, 280 ms at 80 (T37.4),
 * twice per OTA: the header before the first write and again after the copy was read back. */
extern "C" int devui_8266_ed25519_raw(const uint8_t *sig, const uint8_t *pub, const uint8_t *msg, size_t len)
{
    return crypto_ed25519_check(sig, pub, msg, len);
}

extern "C" {
DEVUI_8266_THUNK(devui_8266_sign_raw);
DEVUI_8266_THUNK(devui_8266_pub_raw);
DEVUI_8266_THUNK(devui_8266_verify_raw);
DEVUI_8266_THUNK(devui_8266_ed25519_raw);
}

namespace {

/* The radio is on (scope §6.12): the RNG is truly random only then (Espressif). The Wi-Fi started, as the ESP-IDF
 * port's test (esp_wifi_scan_get_ap_num): a mode other than off (WiFi.mode, WiFi.begin). */
bool radio_on()
{
    return wifi_get_opmode() != NULL_MODE;
}

int c_random(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    if (!radio_on()) {
        return DEVUI_ERR_NO_ENTROPY; /* the ESP8266 has no other source (no bootloader_random) */
    }
    ESP.random(out, n);
    return DEVUI_OK;
}

int c_random_common(void *ctx, uint8_t *out, size_t n)
{
    (void)ctx;
    ESP.random(out, n);
    return DEVUI_OK;
}

/* --- BearSSL's stack, in its two sizes (devui_8266_stack.h; the memory's review of 26/11/2026) ----------------------
 * The transport holds a reference from the TLS's first byte to the socket's end. Until the HELLO_ACK the stack is the
 * big one (the handshake, the HELLO's signature and the owner's are P-256); once the connection is ready it rests at
 * DEVUI_8266_BSSL_STACK_ONLINE (step), and a curve that asks for more grows it for the call and gives it back
 * (stack_take, stack_drop): the P-256 of an owner's signature or of the factory reset's UNPAIR, which are rare. With
 * no connection, a curve takes the stack it asks for and frees it (the key's birth, as before). */
void drop_socket();

/* the size the stack rests at while the transport holds it */
uint32_t stack_rest()
{
    return s.stack_online ? DEVUI_8266_BSSL_STACK_ONLINE : DEVUI_8266_BSSL_STACK;
}

/* A resize left no stack: the heap refused the new size and then the one it had a moment before (an interrupt of the
 * Wi-Fi took the room in between). Nothing may run on it, so the connection ends before the next thunk, as a close of
 * the device's; the core opens it again. */
void stack_lost()
{
    LOGW("a pilha do BearSSL não voltou do heap (%u B livres): a conexão fecha e abre de novo",
         (unsigned)ESP.getFreeHeap());
    why(DEVUI_OFFLINE_DEVICE, 0);
    drop_socket();
    s.close_pending = true;
}

bool stack_take(uint32_t need)
{
    devui8266::Stack &st = devui_8266_stk;
    if (st.refs == 0) {
        /* nobody holds one: the stack of a connection that is up at least, whatever the curve asks for (its margin
         * over the Ed25519's 2,560 B costs nothing here: the block goes back when the call returns) */
        return devui8266::stack_add_ref(st, stack_alloc,
                                        need > DEVUI_8266_BSSL_STACK_ONLINE ? need : DEVUI_8266_BSSL_STACK_ONLINE);
    }
    if (devui8266::stack_bytes(st) < need && !devui8266::stack_resize(st, stack_alloc, free, need)) {
        return false; /* stack_short: the connection ends */
    }
    return devui8266::stack_add_ref(st, stack_alloc); /* one more reference: nothing is allocated */
}

void stack_drop()
{
    devui8266::Stack &st = devui_8266_stk;
    devui8266::stack_del_ref(st, free);
    /* the transport's reference alone again: back to the size it rests at (the block the big one leaves has the room;
     * were it refused, the big one is taken again and the next drop tries) */
    if (st.refs == 1 && s.tr != nullptr && s.tr->thunk && devui8266::stack_bytes(st) != stack_rest()) {
        (void)devui8266::stack_resize(st, stack_alloc, free, stack_rest());
        if (devui8266::stack_bytes(st) == 0) {
            stack_lost();
        }
    }
}

/* The heap had no block for the stack a curve asked for (decision M4 of 26/11/2026). With a connection up, it ends
 * here, as a close of the device's (the core hears it after the call, close_pending), and the core opens it again:
 * the opening holds the big stack until the HELLO_ACK, so what the cloud signs for this device is checked there, and
 * a board with no room for it does not open at all, as before. The same when the resize left no stack (the heap
 * refused even the size it had): nothing may run on it. With no connection, the call just fails, as before. */
void stack_short(uint32_t need)
{
    LOGW("sem memória para a pilha de %u B de uma curva (%u B livres)", (unsigned)need, (unsigned)ESP.getFreeHeap());
    if (s.tr != nullptr && s.tr->thunk) {
        LOGW("a conexão fecha e abre de novo: a abertura tem essa pilha");
        /* and the next connection keeps it a while past its HELLO_ACK (step): what the cloud signs right after one
         * (an OWNER_KEY) is checked then, instead of ending that connection the same way, and the one after it */
        s.stack_hold = true;
        why(DEVUI_OFFLINE_DEVICE, 0);
        drop_socket();
        s.close_pending = true;
    }
}

/* SHA-256 of data in the RAM or in the flash (the app's bundle and manifest, PROGMEM: devui_hal.h, DEVUI_PGM) */
int c_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32])
{
    br_sha256_context h;
    (void)ctx;
    br_sha256_init(&h);
    if ((uintptr_t)data >= 0x40200000u) {
        uint8_t chunk[64] __attribute__((aligned(4)));
        for (size_t i = 0; i < n; i += sizeof chunk) {
            size_t k = n - i < sizeof chunk ? n - i : sizeof chunk;
            memcpy_P(chunk, data + i, k);
            br_sha256_update(&h, chunk, k);
        }
    } else {
        br_sha256_update(&h, data, n);
    }
    br_sha256_out(&h, out);
    return DEVUI_OK;
}

int c_pubkey(void *ctx, uint8_t out[65])
{
    (void)ctx;
    memcpy(out, s.pub, 65);
    return DEVUI_OK;
}

int c_sign(void *ctx, const uint8_t hash[32], uint8_t sig[64])
{
    (void)ctx;
#if defined(DEVUI_MEASURE_LOG)
    uint64_t t0 = micros64();
#endif
    if (!stack_take()) {
        stack_short(DEVUI_8266_BSSL_STACK);
        return DEVUI_ERR;
    }
    bool ok = devui_thunk_devui_8266_sign_raw(s.d, hash, sig) == 64;
    stack_drop();
    MEASURE("medida: assinatura %u us", (unsigned)(micros64() - t0));
    return ok ? DEVUI_OK : DEVUI_ERR;
}

int c_verify(void *ctx, const uint8_t key[65], const uint8_t hash[32], const uint8_t *sig)
{
    (void)ctx;
    if (!stack_take()) {
        stack_short(DEVUI_8266_BSSL_STACK);
        return DEVUI_ERR; /* nothing was checked: the core takes it as a signature that does not verify */
    }
    int r = devui_thunk_devui_8266_verify_raw(key, hash, sig);
    stack_drop();
    return r == 1 ? DEVUI_OK : DEVUI_ERR;
}

uint64_t k_now(void *ctx)
{
    (void)ctx;
    return micros64() / 1000u;
}

int c_ed25519(void *ctx, const uint8_t pub[32], const uint8_t *msg, size_t len, const uint8_t sig[64])
{
    (void)ctx;
#if defined(DEVUI_MEASURE_LOG)
    uint64_t t0 = micros64();
#endif
    /* Monocypher's 1.9 KB fit the stack of a connection that is up (DEVUI_8266_BSSL_STACK_ONLINE): an OTA never waits
     * for the heap to have the P-256's 7 KB */
    if (!stack_take(DEVUI_8266_ED25519_STACK)) {
        stack_short(DEVUI_8266_ED25519_STACK);
        return DEVUI_ERR;
    }
    int r = devui_thunk_devui_8266_ed25519_raw(sig, pub, msg, len);
    stack_drop();
    MEASURE("medida: Ed25519 do firmware %u us", (unsigned)(micros64() - t0));
    return r == 0 ? DEVUI_OK : DEVUI_ERR;
}

/* the firmware update's hooks of the next devui_start (devui_8266_ota.cpp; NULL: no OTA) */
const devui_conn_fw_t *s_fw;

/* The key is born once, with the radio on (scope §6.12); otherwise never. Not br_ec_keygen: in the core's BearSSL it
 * reads the curve's order (in the flash) byte by byte, and the ESP8266 faults (Exception 3, seen on 17/10). The same
 * rule by hand: a uniform 0 < k < n, from an HMAC-DRBG seeded by the chip's RNG, with n copied to the RAM. */
devui_err_t load_or_create_key()
{
    int n = store_get(TAG_KEY, s.d, sizeof s.d);
    bool born = false;
    if (n == -2 || (n >= 0 && n != (int)sizeof s.d)) {
        LOGE("chave: o valor guardado no setor do SDK não é uma chave (%d)", n);
        return ESP_ERR_INVALID_SIZE;
    }
    if (n < 0) {
        uint8_t seed[32], order[32];
        size_t ol = 0;
        br_hmac_drbg_context drbg;
        if (!radio_on()) {
            LOGE("sem fonte de entropia (rádio desligado): a chave não nasce");
            return ESP_ERR_INVALID_STATE;
        }
        const unsigned char *o = br_ec_p256_m15.order(BR_EC_secp256r1, &ol);
        if (ol != sizeof order) {
            return ESP_FAIL;
        }
        memcpy_P(order, o, sizeof order);
        ESP.random(seed, sizeof seed);
        br_hmac_drbg_init(&drbg, &br_sha256_vtable, seed, sizeof seed);
        static const uint8_t zero[32] = {0};
        do {
            br_hmac_drbg_generate(&drbg, s.d, sizeof s.d);
        } while (memcmp(s.d, zero, sizeof s.d) == 0 || memcmp(s.d, order, sizeof order) >= 0);
        memset(seed, 0, sizeof seed);
        memset(&drbg, 0, sizeof drbg);
        if (!store_set(TAG_KEY, s.d, sizeof s.d)) {
            memset(s.d, 0, sizeof s.d);
            LOGE("chave: o setor do SDK na flash não aceitou a gravação");
            return ESP_FAIL;
        }
        born = true;
    }
    if (!stack_take()) {
        LOGE("sem memória para a pilha do BearSSL (%u B livres)", (unsigned)ESP.getFreeHeap());
        memset(s.d, 0, sizeof s.d);
        return ESP_ERR_NO_MEM;
    }
    int pl = devui_thunk_devui_8266_pub_raw(s.d, s.pub);
    stack_drop();
    if (pl != 65) {
        memset(s.d, 0, sizeof s.d);
        return ESP_ERR_INVALID_STATE;
    }
    if (born) {
        LOGI("chave nova gerada (rádio ligado)");
    }
    s.key_ready = true;
    return ESP_OK;
}

/* --- transport: BearSSL over a WiFiClient, and a client WebSocket --------------------------------------------------- */

#define ENG (&s.tr->cc->eng)

/* The X.509 dates (scope §6.5): the leaf is refused when it ended before the clock floor, never against the system
 * clock; notBefore is not checked (as in the ESP-IDF port). The first certificate is the leaf, the second its
 * intermediate; BearSSL calls this for the certificates it reads only, never for an anchor, and reads none after the
 * one an anchor signed (xw_end_chain takes the cap from the anchor then). */
int x_time(void *ctx, uint32_t nbd, uint32_t nbs, uint32_t nad, uint32_t nas)
{
    (void)ctx;
    int64_t nb = ((int64_t)nbd - 719528) * 86400 + nbs; /* days since year 0 to seconds since 1970 */
    int64_t na = ((int64_t)nad - 719528) * 86400 + nas;
    if (s.cert_i == 0) {
        s.leaf_nb = nb;
        if (devui_leaf_expired(na, s.clock_floor)) {
            LOGW("certificado do servidor vencido antes do piso de relógio: recusado");
            return 1;
        }
    } else if (s.cert_i == 1) {
        s.int_na = na;
    }
    return 0;
}

struct XWrap {
    const br_x509_class *vtable;
    br_x509_minimal_context *inner;
};

void xw_start_chain(const br_x509_class **ctx, const char *server_name)
{
    XWrap *w = (XWrap *)ctx;
    s.cert_i = 0;
    s.leaf_nb = s.int_na = 0;
    w->inner->vtable->start_chain(&w->inner->vtable, server_name);
}

void xw_start_cert(const br_x509_class **ctx, uint32_t length)
{
    XWrap *w = (XWrap *)ctx;
    w->inner->vtable->start_cert(&w->inner->vtable, length);
    guard_point(GUARD_AT_X509);
}

void xw_append(const br_x509_class **ctx, const unsigned char *buf, size_t len)
{
    XWrap *w = (XWrap *)ctx;
    w->inner->vtable->append(&w->inner->vtable, buf, len);
    guard_point(GUARD_AT_X509);
}

void xw_end_cert(const br_x509_class **ctx)
{
    XWrap *w = (XWrap *)ctx;
    w->inner->vtable->end_cert(&w->inner->vtable);
    guard_point(GUARD_AT_X509);
    s.cert_i++;
}

/* The cap of the floor when BearSSL read no certificate after the leaf, so an anchor signed the leaf (Q24, as the
 * ESP-IDF port, whose verified chain ends in the anchor: devui_8266_x509.h): the notAfter of the anchor whose name
 * BearSSL matched to the leaf's issuer (saved_dn_hash, a SHA-256: br_x509_minimal_init), from its certificate in the
 * roots of the attempt; 0 when none matched. A leaf that is an anchor itself (BearSSL's direct trust; mbedTLS's
 * locally trusted leaf, which has no depth 1) gets at most its own notAfter, above its notBefore: no cap either. */
int64_t anchor_not_after()
{
    const BearSSL::X509List *ta = s.tr->ta;
    if (ta == nullptr || s.tr->xc == nullptr) {
        return 0;
    }
    int64_t cap = 0;
    for (size_t i = 0; i < ta->getCount(); i++) {
        const br_x509_trust_anchor *a = &ta->getTrustAnchors()[i];
        const br_x509_certificate *c = &ta->getX509Certs()[i];
        br_sha256_context h;
        uint8_t dn_hash[32];
        br_sha256_init(&h);
        br_sha256_update(&h, a->dn.data, a->dn.len);
        br_sha256_out(&h, dn_hash);
        cap = devui8266::anchor_cap(cap, s.tr->xc->saved_dn_hash, dn_hash, c->data, c->data_len);
    }
    if (cap != 0) {
        LOGI("piso de relógio: uma âncora assinou a folha; o teto é o notAfter dela, %lld", (long long)cap);
    }
    return cap;
}

unsigned xw_end_chain(const br_x509_class **ctx)
{
    XWrap *w = (XWrap *)ctx;
    unsigned r = w->inner->vtable->end_chain(&w->inner->vtable);
    guard_point(GUARD_AT_X509);
#if defined(DEVUI_MEASURE_LOG)
    s.at_cert = micros64();
#endif
    if (r == 0) {
        if (s.int_na == 0) {
            s.int_na = anchor_not_after(); /* the leaf was signed by an anchor: its notAfter is the cap */
        }
        s.floor_candidate = devui_floor_next(s.clock_floor, s.leaf_nb, s.int_na);
        if (s.leaf_nb - s.clock_floor > DEVUI_FLOOR_MAX_RISE_S) {
            LOGW("piso de relógio: notBefore %lld a mais de 397 dias do piso %lld: a folha vale, o piso fica",
                 (long long)s.leaf_nb, (long long)s.clock_floor);
        }
    } else {
        LOGW("cadeia do servidor recusada (erro BearSSL %u)", r);
    }
    return r;
}

const br_x509_pkey *xw_get_pkey(const br_x509_class *const *ctx, unsigned *usages)
{
    const XWrap *w = (const XWrap *)ctx;
    return w->inner->vtable->get_pkey(&w->inner->vtable, usages);
}

const br_x509_class XW_VT = {sizeof(XWrap), xw_start_chain, xw_start_cert, xw_append,
                             xw_end_cert,   xw_end_chain,   xw_get_pkey};

const uint16_t SUITES[] = {BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
                           BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256};

/* With a schema (or a contract), a message may carry a password: what held one is zeroed. */
void wipe(void *p, size_t n)
{
    if (s.contract != nullptr && p != nullptr) {
        memset(p, 0, n);
        __asm__ volatile("" : : "r"(p) : "memory"); /* freed next, some of it: without this the memset would not be done */
    }
}

/* The TLS state of the attempt goes back to the heap; the socket closes. */
void drop_socket()
{
    Transport *t = s.tr;
    if (t == nullptr) {
        return;
    }
    if (!t->reading) {
        wipe(t->rbuf, sizeof t->rbuf); /* a message half arrived, or not looked at yet */
    }
    if (t->cc != nullptr) {
        wipe(t->ibuf, ENG->ibuf_len);
    }
    t->tcp.close_now(); /* never WiFiClient::stop: its flush waits for the peer's acks */
    delete t->cc;
    t->cc = nullptr;
    delete t->xc;
    t->xc = nullptr;
    free(t->ibuf);
    free(t->obuf);
    free(t->txs);
    t->ibuf = t->obuf = t->txs = nullptr;
    t->txs_len = 0;
    t->tx_refused = false;
    delete t->ta;
    t->ta = nullptr;
    s.stack_online = s.stack_shrink_due = false;
    if (t->thunk) {
        t->thunk = false; /* first: the reference goes, the stack with it, and nothing is resized on the way */
        stack_drop();
    }
    t->open = false;
    t->phase = OP_NONE;
    t->rlen = 0;
    t->ws = devui8266::WsRx{};
}

/* --- the way out, without waiting ---------------------------------------------------------------------------------------
 * The core's frames (t_send), the pings and the upgrade's request go to a staging buffer of the port (P_TXSTAGE), and
 * tx_pump moves them on when there is room: into BearSSL's engine, and its records into TCP, only as much as lwIP's
 * send buffer takes at that moment (availableForWrite; a write that would wait is cut to 2 ms by the client's
 * timeout). The sketch's loop() never waits for the network: on the test Wi-Fi a lost segment held a blocking write
 * for 1 to 4 s (lwIP's 1,072 B and 8 segments of send buffer full until the retransmission, measured on 18/10). The
 * frames of one turn go out together, in one record. A frame of the core that does not fit the staging is refused
 * with DEVUI_ERR_AGAIN (the core's "try again", devui_hal.h; decision of 18/10, item 6): the core keeps it, and sends
 * it again at a later turn, in order (devui_conn_tx_room as soon as the staging moves); while it keeps one, the frames
 * received wait (ws_process). Before, the frame waited for room inside the SDK's turn, up to P_SEND_WAIT_MS, holding
 * loop() (7.7 s for a stall of 6 s, measured on 18/10). Only the factory reset's UNPAIR still waits (an app's call that
 * promises it, as on the ESP32: may_wait); the one the core sends by itself, after a reset made offline, waits a turn
 * at a time (OP_LINGER). Staged bytes that make no progress for P_SEND_WAIT_MS end the connection
 * (DEVUI_OFFLINE_SEND_STALLED), as the ESP-IDF port's send that stalls: the deadline of a network that does not come
 * back is the same as before. */

/* Moves what it can now; true when something moved. */
bool tx_pump()
{
    Transport *t = s.tr;
    bool moved = false;
    for (int i = 0; i < 32; i++) {
        unsigned stt = br_ssl_engine_current_state(ENG);
        if (stt & BR_SSL_CLOSED) {
            break;
        }
        if (stt & BR_SSL_SENDREC) {
            size_t len, room = (size_t)t->tcp.availableForWrite();
            if (room == 0) {
                break;
            }
            unsigned char *buf = devui_thunk_br_ssl_engine_sendrec_buf(ENG, &len);
            size_t w = t->tcp.write(buf, len < room ? len : room);
            if (w == 0) {
                break;
            }
            devui_thunk_br_ssl_engine_sendrec_ack(ENG, w);
            t->tx_progress_ms = millis();
            moved = true;
            continue;
        }
        if ((stt & BR_SSL_SENDAPP) && t->txs_len > 0) {
            size_t len;
            unsigned char *buf = devui_thunk_br_ssl_engine_sendapp_buf(ENG, &len);
            size_t k = len < t->txs_len ? len : t->txs_len;
            memcpy(buf, t->txs, k);
            devui_thunk_br_ssl_engine_sendapp_ack(ENG, k);
            memmove(t->txs, t->txs + k, t->txs_len - k);
            t->txs_len -= k;
            if (t->txs_len == 0) {
                devui_thunk_br_ssl_engine_flush(ENG, 0); /* the record goes now (the frames of this turn, together) */
            }
            t->tx_progress_ms = millis();
            moved = true;
            continue;
        }
        break;
    }
    return moved;
}

/* The staging's free room; none before the handshake's end, when it is taken (open_step). */
size_t tx_free()
{
    return s.tr->txs != nullptr ? P_TXSTAGE - s.tr->txs_len : 0u;
}

/* Whether all that was staged left (into TCP). */
bool tx_empty()
{
    return s.tr->txs_len == 0 && (br_ssl_engine_current_state(ENG) & BR_SSL_SENDREC) == 0;
}

/* Room for n more bytes in the staging; with none, false at once, or (may_wait: the factory reset) after waiting for it
 * P_SEND_WAIT_MS at most. */
bool tx_room(size_t n)
{
    Transport *t = s.tr;
    if (t->txs == nullptr || n > P_TXSTAGE) {
        return false;
    }
    if (t->txs_len + n > P_TXSTAGE && !s.may_wait) {
        (void)tx_pump();
        if (t->txs_len + n > P_TXSTAGE) {
            return false;
        }
    }
    uint32_t t0 = millis();
    while (t->txs_len + n > P_TXSTAGE) {
        if (!tx_pump()) {
            if (millis() - t0 >= P_SEND_WAIT_MS || !t->tcp.connected() ||
                (br_ssl_engine_current_state(ENG) & BR_SSL_CLOSED) != 0) {
                return false;
            }
            delay(1);
        }
    }
    if (millis() - t0 >= 50u) {
        MEASURE("medida: envio esperou %u ms por espaço na saída (%u B pedidos)", (unsigned)(millis() - t0),
                (unsigned)n);
    }
    if (t->txs_len == 0) {
        t->tx_progress_ms = millis(); /* the stall watch counts from the first byte waiting */
    }
    return true;
}

/* Bytes as they are (the upgrade's request). */
bool stage_raw(const uint8_t *p, size_t n)
{
    Transport *t = s.tr;
    if (!tx_room(n)) {
        return false;
    }
    memcpy(t->txs + t->txs_len, p, n);
    t->txs_len += n;
    return true;
}

/* A client frame: FIN, the opcode, masked (RFC 6455 §5.3), staged. 0, or -1 when there was no room. */
int ws_send(uint8_t opcode, const uint8_t *p, size_t n)
{
    Transport *t = s.tr;
    uint8_t hdr[8];
    size_t hl = 2;
    hdr[0] = (uint8_t)(0x80u | opcode);
    if (n < 126) {
        hdr[1] = (uint8_t)(0x80u | n);
    } else if (n < 65536) {
        hdr[1] = 0x80u | 126u;
        hdr[2] = (uint8_t)(n >> 8);
        hdr[3] = (uint8_t)(n & 0xFFu);
        hl = 4;
    } else {
        return -1;
    }
    ESP.random(hdr + hl, 4);
    if (!tx_room(hl + 4 + n)) {
        return -1;
    }
    uint8_t *o = t->txs + t->txs_len;
    memcpy(o, hdr, hl + 4);
    for (size_t j = 0; j < n; j++) {
        o[hl + 4 + j] = (uint8_t)(p[j] ^ hdr[hl + (j & 3u)]);
    }
    t->txs_len += hl + 4 + n;
    return 0;
}

/* One pass of the way in, without waiting: the records TCP has into the engine, the application data into rbuf (while
 * there is room). 1: rbuf got bytes; 0: nothing more now; -1: the connection closed or failed. */
int rx_pass()
{
    Transport *t = s.tr;
    for (;;) {
        unsigned stt = br_ssl_engine_current_state(ENG);
        if (stt & BR_SSL_CLOSED) {
            return -1;
        }
        if ((stt & BR_SSL_RECVAPP) && t->rlen < P_RBUF) {
            size_t len;
            unsigned char *buf = devui_thunk_br_ssl_engine_recvapp_buf(ENG, &len);
            size_t k = len < P_RBUF - t->rlen ? len : P_RBUF - t->rlen;
            memcpy(t->rbuf + t->rlen, buf, k);
            wipe(buf, k); /* or it stays there until a record as large comes */
            devui_thunk_br_ssl_engine_recvapp_ack(ENG, k);
            t->rlen += k;
            return 1;
        }
        if (stt & BR_SSL_RECVREC) {
            int avail = t->tcp.available();
            if (avail > 0) {
                size_t len;
                unsigned char *buf = devui_thunk_br_ssl_engine_recvrec_buf(ENG, &len);
                int r = t->tcp.read(buf, len < (size_t)avail ? len : (size_t)avail);
                if (r <= 0) {
                    return -1;
                }
                devui_thunk_br_ssl_engine_recvrec_ack(ENG, (size_t)r);
                continue;
            }
            if (!t->tcp.connected()) {
                return -1;
            }
        }
        (void)tx_pump(); /* the engine may owe a record (an alert, a close_notify) */
        return 0;
    }
}

/* The roots of this attempt: the app's ca_pem (or the build's), parsed by the core's helper (PEM in the RAM or in the
 * flash) */
bool roots_load()
{
    const char *pem = s.cfg.ca_pem;
    if (pem == nullptr || pgm_read_byte(pem) == '\0') {
        LOGE("sem raízes de confiança: a verificação nunca é desligada (§6.4)");
        return false;
    }
    s.tr->ta = new (std::nothrow) BearSSL::X509List(pem);
    if (s.tr->ta == nullptr || s.tr->ta->getCount() == 0) {
        LOGE("raízes de confiança ilegíveis");
        return false;
    }
    return true;
}

void report_closed(uint16_t code);

/* A wait that comes from the network begins: the core's count of failures is noted, to go back to once it comes. */
void net_wait_on()
{
    if (!s.net_wait) {
        s.net_wait = true;
        s.net_base = s.conn != nullptr ? devui_conn_failures(s.conn) : 0;
    }
}
bool ws_process();
bool tcp_begin();
bool tls_begin();
void on_open_transport();

/* A gateway that does not negotiate the small records (decision M5 of 26/11/2026): from the next attempt on, and until
 * the board restarts, the input buffer is the 4 KiB of before. Said once. */
void tls_go_full()
{
    s.tls_full = true;
    LOGW("o gateway não negociou registros TLS de %u B (max_fragment_length): as próximas aberturas usam o buffer de "
         "4 KiB (3,6 KB a mais de memória)",
         (unsigned)P_TLS_RECORD);
}

/* The WebSocket upgrade's request (RFC 6455 §4.1), with the subprotocol and the device's header (spec §2). */
bool ws_request(const char *host, const char *device_id)
{
    uint8_t key[16];
    char key64[25];
    char req[288];
    ESP.random(key, sizeof key);
    devui8266::ws_b64(key, sizeof key, key64);
    /* what the 101 must carry (RFC 6455 §4.2.2): base64 of SHA-1 of the key and the GUID (open_step checks it) */
    br_sha1_context h;
    uint8_t digest[20];
    br_sha1_init(&h);
    br_sha1_update(&h, key64, strlen(key64));
    br_sha1_update(&h, devui8266::WS_GUID, sizeof devui8266::WS_GUID - 1);
    br_sha1_out(&h, digest);
    devui8266::ws_b64(digest, sizeof digest, s.tr->accept);
    int n = snprintf_P(req, sizeof req,
                       PSTR("GET / HTTP/1.1\r\nHost: %s:%u\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                            "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: devui.1\r\n"
                            "Devui-Device: %s\r\n\r\n"),
                       host, (unsigned)s.cfg.port, key64, device_id);
    return n > 0 && n < (int)sizeof req && stage_raw((const uint8_t *)req, (size_t)n);
}

/* The opening, a step at a time (F2: the sketch's loop() runs between two steps). TCP is connected in t_connect; here
 * each step moves at most one TLS record into BearSSL's engine: the engine asks for a record's 5 B of header, then for
 * its body, never past it (recvrec_buf's length is what the record still lacks: ssl_engine.c), so its long
 * computations (the chain's signatures, the server's key exchange, the client's ECDHE) happen in separate steps, one
 * per record, and the sketch gets its turn between them. (Before the review of 18/10 the header was read ahead with
 * WiFiClient::peekBytes, which copies from the first pbuf only: a header split between two TCP segments made the
 * opening wait for its 10 s.) Each such computation is one call that cannot be cut (measured on the board: devui_esp8266.cpp's
 * header). Then the upgrade's request, and its answer.
 * 2: did something cheap (another step may follow at once); 0: waits for the network; 1: the WebSocket is up; -1: it
 * failed (logged). */
int open_step()
{
    Transport *t = s.tr;
    if ((int32_t)(millis() - t->deadline) >= 0) {
        static const char N1[] PROGMEM = "DNS";
        static const char N2[] PROGMEM = "TCP";
        static const char N3[] PROGMEM = "TLS";
        static const char N4[] PROGMEM = "upgrade";
        LOGW("abertura: sem resposta (%S) de %s:%u", t->phase == OP_DNS   ? N1
                                                     : t->phase == OP_TCP ? N2
                                                     : t->phase == OP_TLS ? N3
                                                                          : N4,
             s.conn->conn_host, (unsigned)s.cfg.port);
        return -1;
    }
    if (t->phase == OP_DNS) {
        if (s.dns_state == 0) {
            return 0;
        }
        if (s.dns_state != 1) {
            LOGW("DNS: %s não resolveu", s.conn->conn_host);
            return -1;
        }
        return tcp_begin() ? 2 : -1;
    }
    if (t->phase == OP_TCP) {
        uint8_t st = t->tcp.status();
        if (st == ESTABLISHED) {
            return tls_begin() ? 2 : -1;
        }
        if (st == CLOSED) { /* lwIP gave up: a RST, an ICMP, or no route */
            LOGW("conexão TCP com %s:%u falhou", s.conn->conn_host, (unsigned)s.cfg.port);
            return -1;
        }
        return 0; /* SYN_SENT: lwIP retries by itself, until the deadline */
    }
    unsigned stt = br_ssl_engine_current_state(ENG);
    if (stt & BR_SSL_CLOSED) {
        /* a verification refused lands here: never retried without it (scope §6.4) */
        int err = br_ssl_engine_last_error(ENG);
        LOGW("TLS falhou (erro BearSSL %d)", err);
        if (t->phase == OP_TLS && !s.tls_full && devui8266::tls_record_too_large(err)) {
            tls_go_full(); /* a record above the buffer: the gateway does not send them at the size asked for */
        }
        return -1;
    }
    if (tx_pump()) {
        return 2; /* the handshake's records, the upgrade's request */
    }
    if (t->phase == OP_TLS && (stt & BR_SSL_SENDAPP)) {
        if (!s.tls_full && !br_ssl_engine_get_mfln_negotiated(ENG)) {
            /* the handshake's records fitted, but the gateway did not take the extension: its next records may come at
             * 4 KiB (D5), above this buffer. This attempt ends before anything is sent on it. */
            tls_go_full();
            return -1;
        }
        /* the handshake ended: the X.509 context and the anchors go back to the heap (never read again: no
         * renegotiation), the way out's staging is taken in their place, and the upgrade goes */
        delete t->xc;
        t->xc = nullptr;
        delete t->ta;
        t->ta = nullptr;
        t->txs = (uint8_t *)malloc(P_TXSTAGE);
        if (t->txs == nullptr) {
            LOGE("sem memória para a saída (%u B livres)", (unsigned)ESP.getFreeHeap());
            return -1;
        }
        if (!ws_request(s.conn->conn_host, s.conn->device_id_b32)) {
            LOGW("upgrade: o pedido não saiu");
            return -1;
        }
        t->phase = OP_WAIT_101;
        return 2;
    }
    if (t->phase == OP_WAIT_101 && (stt & BR_SSL_RECVAPP)) {
        size_t len;
        unsigned char *buf = devui_thunk_br_ssl_engine_recvapp_buf(ENG, &len);
        if (t->rlen >= P_RBUF - 1) {
            LOGW("resposta do upgrade maior que o buffer");
            return -1;
        }
        size_t k = len < P_RBUF - 1 - t->rlen ? len : P_RBUF - 1 - t->rlen;
        memcpy(t->rbuf + t->rlen, buf, k);
        devui_thunk_br_ssl_engine_recvapp_ack(ENG, k);
        t->rlen += k;
        t->rbuf[t->rlen] = '\0';
        char *end = strstr((char *)t->rbuf, "\r\n\r\n");
        if (end == nullptr) {
            return 2;
        }
        if (strncmp_P((char *)t->rbuf, PSTR("HTTP/1.1 101"), 12) != 0) {
            LOGW("upgrade recusado: %.40s", (char *)t->rbuf);
            return -1;
        }
        /* as the ESP-IDF port's esp_websocket_client: a 101 that does not answer this key is refused (the head alone
         * is read: the bytes after it are the first frame's) */
        end[2] = '\0';
        bool accepted = devui8266::ws_accept_ok((char *)t->rbuf, t->accept);
        end[2] = '\r';
        if (!accepted) {
            LOGW("upgrade recusado: o Sec-WebSocket-Accept falta ou não é o desta chave (%s)", t->accept);
            return -1;
        }
        /* bytes after the head belong to the first frame (the CHALLENGE, if it came in the same record): kept */
        size_t head = (size_t)(end + 4 - (char *)t->rbuf);
        memmove(t->rbuf, t->rbuf + head, t->rlen - head);
        t->rlen -= head;
        return 1;
    }
    if (stt & BR_SSL_RECVREC) {
        int avail = t->tcp.available();
        if (avail <= 0) {
            return t->tcp.connected() ? 0 : -1;
        }
        size_t len;
        unsigned char *buf = devui_thunk_br_ssl_engine_recvrec_buf(ENG, &len);
        size_t want = len < (size_t)avail ? len : (size_t)avail; /* len: the rest of this record (or of its header) */
        int r = t->tcp.read(buf, want); /* read() crosses the pbufs of the segments (peekBytes does not) */
        if (r <= 0) {
            return -1;
        }
        /* a record's last piece may start one of the long computations (~0.5 s at 160 MHz, measured): the software
         * watchdog is stopped for that call alone, the hardware one stays on */
        ESP.wdtDisable();
        devui_thunk_br_ssl_engine_recvrec_ack(ENG, (size_t)r);
        ESP.wdtEnable(0u);
        t->last_rx_ms = millis();
        return 2;
    }
    return 0;
}

/* The name of the gateway, from lwIP's DNS (its thread): kept for the attempt that asked only. */
void dns_found(const char *name, const ip_addr_t *ip, void *arg)
{
    (void)name;
    if ((uint32_t)(uintptr_t)arg != s.gen || s.tr == nullptr || s.tr->phase != OP_DNS) {
        return; /* the answer of an attempt already given up */
    }
    if (ip != nullptr) {
        s.dns_ip = *ip;
        s.dns_state = 1;
    } else {
        s.dns_state = 2;
    }
}

/* lwIP's word that the connection is up: nothing to do, open_step sees ESTABLISHED (the pcb's arg is the
 * ClientContext's, which waits for nothing here) */
err_t tcp_connected(void *arg, tcp_pcb *pcb, err_t err)
{
    (void)arg, (void)pcb, (void)err;
    return ERR_OK;
}

/* The TCP connection to the name found: lwIP's tcp_connect, which returns at once; open_step looks at it each turn. */
bool tcp_begin()
{
    Transport *t = s.tr;
    tcp_pcb *pcb = tcp_new();
    if (pcb == nullptr) {
        LOGE("sem memória para o TCP (%u B livres)", (unsigned)ESP.getFreeHeap());
        return false;
    }
    ClientContext *ctx = new (std::nothrow) ClientContext(pcb, nullptr, nullptr);
    if (ctx == nullptr) {
        (void)tcp_close(pcb);
        LOGE("sem memória para o TCP (%u B livres)", (unsigned)ESP.getFreeHeap());
        return false;
    }
    t->tcp = Tcp(ctx); /* the client owns it from here (its reference count): drop_socket closes it */
    ip_addr_t ip = s.dns_ip;
    if (tcp_connect(pcb, &ip, s.cfg.port, tcp_connected) != ERR_OK) {
        LOGW("conexão TCP com %s:%u falhou", s.conn->conn_host, (unsigned)s.cfg.port);
        return false;
    }
    t->phase = OP_TCP;
    t->deadline = millis() + P_TCP_TIMEOUT_MS;
    return true;
}

/* TCP is up: BearSSL over it, and its ClientHello. The roots and BearSSL's stack (DEVUI_8266_BSSL_STACK) are taken
 * here, not at the attempt's start: with the gateway out of reach the board spends seconds in DNS and TCP, with the heap
 * free.
 *
 * The order of the blocks (the memory's review of 26/11/2026): first what stays with the connection (the client's
 * context, the two buffers), then what only the handshake reads (the roots, the X.509 context, the big stack), so what
 * the handshake gives back is one piece with the heap's free end, not holes between the connection's blocks: measured
 * on a test board, the largest free block of a board that is online went from 19.0 to 31.5 KB with it. The way out's
 * staging is taken at the handshake's end (open_step), in the room the X.509 context leaves: the handshake's own
 * records never pass through it. */
bool tls_begin()
{
    Transport *t = s.tr;
    size_t in = s.tls_full ? P_TLS_IN_FULL : P_TLS_IN;
    t->tcp.setNoDelay(true); /* small frames go out at once (scope §6.4) */
    t->tcp.keepAlive(P_TCP_KEEPALIVE_IDLE_S, P_TCP_KEEPALIVE_INTVL_S, P_TCP_KEEPALIVE_COUNT); /* the NAT keeps the entry */
    t->tcp.setTimeout(2);    /* a write never waits (tx_pump): it takes what lwIP takes now */
#if defined(DEVUI_MEASURE_LOG)
    s.at_tcp = micros64();
#endif
    /* zeroed, with the {}: an opening that ends before br_ssl_client_zero, for lack of memory, meets drop_socket, which reads
     * from it how much of ibuf to zero */
    t->cc = new (std::nothrow) br_ssl_client_context{};
    t->ibuf = (uint8_t *)malloc(in);
    t->obuf = (uint8_t *)malloc(P_TLS_OUT);
    t->txs = nullptr;
    t->txs_len = 0;
    if (t->cc == nullptr || t->ibuf == nullptr || t->obuf == nullptr) {
        LOGE("sem memória para o TLS (%u B livres)", (unsigned)ESP.getFreeHeap());
        return false;
    }
    /* The core's X509List allocates with the plain operator new, which ends the program when the heap refuses
     * ("Unhandled C++ exception: OOM"): on a test board, a reconnection with 6 to 7 KB free restarted it (27/12/2026).
     * What comes right after the roots needs more than they do, so without room for it the opening fails here, as it
     * would a few lines below, and the board tries again. */
    if (ESP.getMaxFreeBlockSize() < DEVUI_8266_BSSL_STACK ||
        ESP.getFreeHeap() < DEVUI_8266_BSSL_STACK + sizeof(br_x509_minimal_context)) {
        LOGE("sem memória para a abertura (%u B livres)", (unsigned)ESP.getFreeHeap());
        return false;
    }
    if (!roots_load()) {
        return false;
    }
    t->xc = new (std::nothrow) br_x509_minimal_context;
    if (t->xc == nullptr) {
        LOGE("sem memória para o TLS (%u B livres)", (unsigned)ESP.getFreeHeap());
        return false;
    }
    if (!stack_take()) {
        LOGE("sem memória para a pilha do BearSSL (%u B livres)", (unsigned)ESP.getFreeHeap());
        return false;
    }
    t->thunk = true;
    br_ssl_client_zero(t->cc);
    br_ssl_engine_set_versions(ENG, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(ENG, SUITES, sizeof SUITES / sizeof SUITES[0]);
    br_ssl_engine_set_hash(ENG, br_sha256_ID, &br_sha256_vtable);
    br_ssl_engine_set_prf_sha256(ENG, &br_tls12_sha256_prf);
    br_ssl_engine_set_default_aes_gcm(ENG);
    br_ssl_engine_set_default_chapol(ENG);
    br_ssl_engine_set_ec(ENG, &EC_GUARDED);
    br_ssl_engine_set_ecdsa(ENG, &br_ecdsa_i15_vrfy_asn1);
    br_x509_minimal_init(t->xc, &br_sha256_vtable, t->ta->getTrustAnchors(), t->ta->getCount());
    br_x509_minimal_set_ecdsa(t->xc, &EC_GUARDED, &br_ecdsa_i15_vrfy_asn1);
    br_x509_minimal_set_hash(t->xc, br_sha256_ID, &br_sha256_vtable);
    br_x509_minimal_set_time_callback(t->xc, nullptr, x_time);
    t->xw.vtable = &XW_VT;
    t->xw.inner = t->xc;
    br_ssl_engine_set_x509(ENG, &t->xw.vtable);
    br_ssl_engine_set_buffers_bidi(ENG, t->ibuf, in, t->obuf, P_TLS_OUT);
    if (ENG->max_frag_len != P_TLS_RECORD) {
        /* never with these buffers (BearSSL's rule, above): said, since the input buffer is sized by it */
        LOGE("o BearSSL pede registros de %u B, não de %u", (unsigned)ENG->max_frag_len, (unsigned)P_TLS_RECORD);
        return false;
    }
    /* the gateway (rustls) never renegotiates; with renegotiation refused here too, the X.509 engine is never read
     * after the handshake, and its context and the anchors go back to the heap (cut c7 of the measurement) */
    br_ssl_engine_add_flags(ENG, BR_OPT_NO_RENEGOTIATION);
    if (!devui_thunk_br_ssl_client_reset(t->cc, s.conn->conn_host, 0)) {
        return false;
    }
    t->phase = OP_TLS;
    t->deadline = millis() + P_OPEN_TIMEOUT_MS;
    t->last_rx_ms = millis();
    return true;
}

/* The core's connect (devui_hal.h): it only starts the opening, which nothing waits for in the SDK's thread: the name
 * by lwIP's DNS with a callback (an IP is taken as it is), then the TCP connection by lwIP's tcp_connect, the TLS and
 * the upgrade, a step at a time from poll (open_step). The core hears of the open (devui_conn_on_open) or of the
 * failure (devui_conn_on_closed) from poll. */
int t_connect(void *ctx, const char *host, const char *device_id)
{
    Transport *t = s.tr;
    (void)ctx, (void)device_id; /* the opening reads both from the core: conn_host and device_id_b32 */
    drop_socket();
    s.gen++;
    net_wait_on(); /* until the server is reached, a failure here is the network's */
    s.floor_candidate = 0;
    s.silence_ms = P_SILENCE_MS;
    s.dns_state = 0;
    t->phase = OP_DNS; /* before the DNS's call: an answer from its cache comes back inside it */
    t->deadline = millis() + P_DNS_TIMEOUT_MS;
    ip_addr_t ip;
    if (ipaddr_aton(host, &ip)) {
        s.dns_ip = ip; /* an IP: no DNS */
        s.dns_state = 1;
        return DEVUI_OK;
    }
    err_t e = dns_gethostbyname(host, &ip, dns_found, (void *)(uintptr_t)s.gen);
    if (e == ERR_OK) {
        s.dns_ip = ip; /* in lwIP's cache */
        s.dns_state = 1;
    } else if (e != ERR_INPROGRESS) {
        LOGW("DNS: %s recusado pelo lwIP (%d)", host, (int)e);
        drop_socket();
        return DEVUI_ERR;
    }
    return DEVUI_OK;
}

/* The opening's steps of one turn of poll: the cheap ones in a row (writes, small pieces), until one took a while
 * (BearSSL's long computations) or the network has nothing, so the sketch waits at most one long step per turn. */
void open_turn()
{
    Transport *t = s.tr;
    uint32_t t0 = millis();
    int r;
    do {
        r = open_step();
    } while (r == 2 && millis() - t0 < 5u);
    if (r < 0) {
        why(DEVUI_OFFLINE_NETWORK, 0);
        drop_socket();
        report_closed(0);
    } else if (r == 1) {
#if defined(DEVUI_MEASURE_LOG)
        s.at_ws = micros64();
#endif
        t->phase = OP_NONE;
        t->open = true;
        t->last_rx_ms = t->last_ping_ms = millis();
        /* the core learns it is open before any frame of this socket is read: the CHALLENGE may have come with the
         * 101, and a frame read before devui_conn_on_open is dropped (seen on a test board: HELLO late, 1013) */
        on_open_transport();
        s.opened_gen = s.gen;
        s.net_wait = false; /* the server was reached: from here on, waits are the server's */
        devui_conn_on_open(s.conn);
        if (t->open && t->rlen > 0) {
            (void)ws_process(); /* frames that came with the 101 */
        }
    }
}

int t_send(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    if (s.tr == nullptr || !s.tr->open) {
        return DEVUI_ERR;
    }
    if (ws_send(0x2, frame, len) != 0) {
        if (!s.may_wait && len + 14u <= P_TXSTAGE && s.tr->tcp.connected() &&
            (br_ssl_engine_current_state(ENG) & BR_SSL_CLOSED) == 0) {
            /* no room now, nothing staged: the core keeps the frame and sends it again (the stall watch of step() ends
             * a way out that never moves) */
#if defined(DEVUI_MEASURE_LOG)
            s.again_n++;
#endif
            return DEVUI_ERR_AGAIN;
        }
        /* the connection failed, or the factory reset's wait found no room for P_SEND_WAIT_MS: it is abandoned (as the
         * ESP-IDF port's send stalled), and the core hears of it after the call */
        why(s.tr->tcp.connected() ? DEVUI_OFFLINE_SEND_STALLED : DEVUI_OFFLINE_NETWORK, 0);
        drop_socket();
        s.close_pending = true;
        return DEVUI_ERR;
    }
    return DEVUI_OK;
}

void t_close(void *ctx, uint16_t code)
{
    (void)ctx;
    why(DEVUI_OFFLINE_DEVICE, code);
    if (s.tr != nullptr && s.tr->open && s.conn->unpair_sent && !s.in_call) {
        /* the notice of a reset made offline, in the SDK's turn: the socket stays until the cloud has it (linger_turn),
         * with nothing more read from it, and only then the core hears of the close */
        Transport *t = s.tr;
        uint8_t c[2] = {(uint8_t)(code >> 8), (uint8_t)(code & 0xFFu)};
        (void)ws_send(0x8, c, 2); /* with no room for it, no close frame */
        (void)tx_pump();
        t->open = false;
        t->rlen = 0;
        t->ws = devui8266::WsRx{};
        t->linger = devui8266::Linger{millis(), 0, false};
        t->phase = OP_LINGER;
        return;
    }
    if (s.tr != nullptr && s.tr->open) {
        uint8_t c[2] = {(uint8_t)(code >> 8), (uint8_t)(code & 0xFFu)};
        /* the close frame, best effort: it goes to lwIP now, as far as there is room, and the socket goes (tcp_close
         * sends what lwIP holds, then the FIN); only in an app's call (devui_stop, the factory reset's UNPAIR) it waits
         * P_CLOSE_WAIT_MS at most for the rest, never in the SDK's turn; with no room for it (the way out held by the
         * network), no close frame */
        if (s.tr->txs_len + 8u <= P_TXSTAGE && ws_send(0x8, c, 2) == 0) {
            uint32_t t0 = millis();
            (void)tx_pump();
            while (s.in_call && !s.in_poll && !tx_empty() && millis() - t0 < P_CLOSE_WAIT_MS) {
                if (!tx_pump()) {
                    delay(1);
                }
            }
            if (s.may_wait && s.in_call && !s.in_poll && tx_empty() && !s.tr->tcp.flush(P_CLOSE_ACK_MS)) {
                LOGW("reset de fábrica: a nuvem não confirmou o UNPAIR em %u ms", (unsigned)P_CLOSE_ACK_MS);
            }
        }
    }
    drop_socket();
    s.close_pending = true; /* the core hears of it after this call returns, as from the transport */
}

/* The end of the current attempt, told to the core once. */
void report_closed(uint16_t code)
{
    if (s.reported_gen == s.gen) {
        return;
    }
    s.reported_gen = s.gen;
    if (s.opened_gen != s.gen) {
        net_wait_on(); /* it never reached the server: a network failure, which an IP coming back cuts short */
    }
    devui_conn_on_closed(s.conn, code);
}

/* OP_LINGER, a look a turn: what is staged goes on, what the cloud still sends is thrown away as it came (never opened:
 * no frame is treated, no session exists), and the socket goes when linger_look says so. */
void linger_turn()
{
    Transport *t = s.tr;
    uint8_t b[64];
    (void)tx_pump();
    for (int i = 0; i < 32 && t->tcp.available() > 0; i++) {
        if (t->tcp.read(b, sizeof b) <= 0) {
            break;
        }
    }
    uint8_t end = devui8266::linger_look(&t->linger, tx_empty() && t->tcp.availableForWrite() == TCP_SND_BUF,
                                         !t->tcp.connected(), millis(), P_CLOSE_ACK_MS, P_SEND_WAIT_MS);
    if (end == devui8266::LINGER_WAIT) {
        return;
    }
    if (end == devui8266::LINGER_LOST) {
        /* the cloud closes as soon as it has the UNPAIR: its close often comes before its last ack is seen here */
        LOGI("reset de fábrica: UNPAIR enviado, e a conexão fechou antes da confirmação; a placa confere na próxima");
    }
    MEASURE("medida: UNPAIR %s, confirmado em %d ms, socket fechado em %u ms",
            end == devui8266::LINGER_DONE ? "entregue" : "perdido",
            t->linger.acked ? (int)(t->linger.acked_at - t->linger.since) : -1, (unsigned)(millis() - t->linger.since));
    drop_socket();
    report_closed(0);
}

bool ws_fail(uint16_t code, uint8_t why_code)
{
    static const char W1[] PROGMEM = "quadro do servidor mascarado";
    static const char W2[] PROGMEM = "comprimento de 64 bits";
    static const char W3[] PROGMEM = "mensagem maior que MAX_RX_FRAME";
    static const char W4[] PROGMEM = "texto";
    static const char W5[] PROGMEM = "quadro de controle fragmentado ou maior que 125 B";
    static const char W6[] PROGMEM = "continuação sem mensagem começada";
    static const char W7[] PROGMEM = "mensagem nova no meio de uma fragmentada";
    static const char W8[] PROGMEM = "opcode reservado ou bits RSV";
    static const char *const WHY[] = {W1, W2, W3, W4, W5, W6, W7, W8};
    LOGW("quadro recusado (%u): %S", (unsigned)code,
         why_code >= 1 && why_code <= sizeof WHY / sizeof WHY[0] ? WHY[why_code - 1] : PSTR("?"));
    t_close(nullptr, code);
    return false;
}

/* Takes the items of rbuf (devui8266::ws_next: a message in fragments joined, F1 T2.5); a whole binary message goes to
 * the core straight from the buffer. False when the connection ended. */
bool ws_process()
{
    Transport *t = s.tr;
    while (t->open) {
        if (devui_conn_tx_waiting(s.conn)) {
            (void)tx_pump();
            devui_conn_tx_room(s.conn); /* what the core holds goes first, as far as there is room, then this frame */
            if (!t->open) {
                return false;
            }
        }
        if (tx_free() < P_RX_MARGIN || devui_conn_tx_waiting(s.conn)) {
            /* the way out is full (the network holds it), or the core holds frames it refused: the frame waits, so
             * loop() never does, and the answers it would make never pile up behind the ones held */
            return true;
        }
        devui8266::WsItem it;
        switch (devui8266::ws_next(&t->ws, t->rbuf, &t->rlen, P_MAX_RX_FRAME, DEVUI_CODE_TOO_LARGE, DEVUI_CODE_BAD_FRAME,
                                   DEVUI_CODE_UNSUPPORTED_DATA, &it)) {
        case devui8266::WS_NEED:
            return true;
        case devui8266::WS_FAIL:
            return ws_fail(it.code, it.why);
        case devui8266::WS_MSG:
            t->reading = true;
            devui_conn_on_message(s.conn, it.p, it.len);
            t->reading = false;
            if (!t->open) { /* the core closed it meanwhile */
                wipe(t->rbuf, sizeof t->rbuf);
                return false;
            }
            break;
        case devui8266::WS_CLOSE: {
            LOGI("conexão fechada pela nuvem, código %u", (unsigned)it.code);
            why(devui_why_of_close(it.code), it.code);
            /* RFC 6455 §5.5.1: the close goes back, with the code it came with, before the TCP closes. As the port's
             * own close in the SDK's turn (t_close), it goes to lwIP now, as far as there is room, and nothing waits
             * for it (tcp_close sends what lwIP holds, then the FIN); with no room, no close frame */
            uint8_t c[2];
            size_t cl = devui8266::ws_close_reply(&it, c);
            if (tx_free() >= 6u + cl && ws_send(0x8, c, cl) == 0) {
                (void)tx_pump();
            }
            drop_socket();
            report_closed(it.code);
            return false;
        }
        case devui8266::WS_PING:
            if (ws_send(0xA, it.p, it.len) != 0) {
                why(DEVUI_OFFLINE_NETWORK, 0);
                drop_socket();
                report_closed(0);
                return false;
            }
            break;
        default: /* pong: nothing but the sign of life (on_readable) */
            break;
        }
        devui8266::ws_drop(t->rbuf, &t->rlen, &it);
        wipe(t->rbuf + t->rlen, sizeof t->rbuf - t->rlen); /* where it was: a request the core refused may have a password too */
    }
    return t->open;
}

void on_readable()
{
    Transport *t = s.tr;
    for (int guard = 0; t->open && guard < 32; guard++) {
        int r = rx_pass();
        if (r < 0) {
            /* the peer went away without a close frame (TCP, TLS): 1006, never on the wire */
            why(DEVUI_OFFLINE_NETWORK, 0);
            drop_socket();
            report_closed(0);
            return;
        }
        bool got = r > 0;
        if (got) {
            t->last_rx_ms = millis();
        }
        if (t->rlen > 0 && !ws_process()) {
            return;
        }
        if (!got) {
            return; /* nothing more now */
        }
    }
}

/* --- events of the core ------------------------------------------------------------------------------------------------ */

void e_state(void *ctx, devui_conn_state_t stt)
{
    static const char names[][20] PROGMEM = {"parada", "esperando", "conectando", "esperando CHALLENGE",
                                             "esperando HELLO_ACK", "pronta"};
    devui_status_t was = s.status;
    (void)ctx;
    if (stt == DEVUI_CONN_WAIT_RETRY) {
        int64_t wait = (int64_t)s.conn->deadline - (int64_t)(micros64() / 1000u);
        LOGI("conexão: %S %lld ms", names[stt], (long long)(wait > 0 ? wait : 0));
    } else if ((size_t)stt < sizeof names / sizeof names[0]) {
        LOGI("conexão: %S", names[stt]);
    }
#if defined(DEVUI_MEASURE_LOG)
    if (stt == DEVUI_CONN_CONNECTING) {
        s.at_connecting = micros64();
        s.at_tcp = s.at_cert = s.at_ws = 0;
    } else if (stt == DEVUI_CONN_READY && s.at_connecting != 0) {
        uint64_t end = micros64(), t0 = s.at_connecting;
        uint32_t hfree = 0, hmax = 0;
        uint8_t frag = 0;
        MEASURE("medida: abertura %lld ms (dns+tcp %lld, cadeia %lld, tls+upgrade %lld, hello %lld)",
                (long long)((end - t0) / 1000), (long long)(s.at_tcp ? (int64_t)(s.at_tcp - t0) / 1000 : -1),
                (long long)(s.at_cert && s.at_tcp ? (int64_t)(s.at_cert - s.at_tcp) / 1000 : -1),
                (long long)(s.at_ws && s.at_cert ? (int64_t)(s.at_ws - s.at_cert) / 1000 : -1),
                (long long)(s.at_ws ? (int64_t)(end - s.at_ws) / 1000 : -1));
        hfree = ESP.getFreeHeap();
        hmax = ESP.getMaxFreeBlockSize();
        frag = ESP.getHeapFragmentation();
        MEASURE("medida: heap pronta livre=%u maior_bloco=%u frag=%u%% pilha_cont_livre=%u pilha_tls_max=%u",
                (unsigned)hfree, (unsigned)hmax, frag, (unsigned)ESP.getFreeContStack(),
                (unsigned)devui8266::stack_max_usage(devui_8266_stk));
        s.at_connecting = 0;
    }
#endif
    if (stt == DEVUI_CONN_READY) {
        s.ever_ready = true;
        s.net_wait = false;
        s.stack_shrink_due = true; /* the HELLO_ACK and its signatures are behind: step() shrinks BearSSL's stack */
        s.stack_ready_ms = millis();
    }
    /* STOPPED is the port's to publish (devui_stop), so a status of STOPPED always means devui_start is accepted */
    s.live_conn = stt == DEVUI_CONN_READY ? s.conn->conn_seq : 0u;
    s.status = stt == DEVUI_CONN_READY ? DEVUI_STATUS_ONLINE : DEVUI_STATUS_CONNECTING;
    if (s.status == DEVUI_STATUS_ONLINE && was != DEVUI_STATUS_ONLINE) {
        emit(DEVUI_EV_ONLINE, 0, 0, false, 0);
    } else if (s.status != DEVUI_STATUS_ONLINE && was == DEVUI_STATUS_ONLINE) {
        devui_event_t ev;
        memset(&ev, 0, sizeof ev);
        ev.type = DEVUI_EV_OFFLINE;
        devui_why_of(&s.why, s.gen, &ev.result, &ev.close_code);
        memset(s.sessions, 0, sizeof s.sessions);
        LOGI("offline: motivo %u, código %u", ev.result, ev.close_code);
        s.last_drop = ev.result; /* the next HELLO tells the cloud (spec §6.2.1) */
        s.last_drop_code = ev.close_code;
        emit_ev(&ev);
    }
}

void e_session(void *ctx, uint16_t session, bool open, uint8_t role, bool reopened, const uint8_t *user, uint8_t kind)
{
    size_t i, free_slot = DEVUI_RX_MAX_SESSIONS;
    (void)ctx;
    for (i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
        if (s.sessions[i].session == session) {
            break;
        }
        if (s.sessions[i].session == 0 && free_slot == DEVUI_RX_MAX_SESSIONS) {
            free_slot = i;
        }
    }
    if (i == DEVUI_RX_MAX_SESSIONS) {
        i = free_slot;
    }
    if (i < DEVUI_RX_MAX_SESSIONS) {
        s.sessions[i].session = open ? session : 0;
        s.sessions[i].role = open ? role : 0;
        s.sessions[i].kind = open ? kind : 0;
    }
    s.ev_user = user; /* valid during the callback only, like the event */
    s.ev_kind = kind;
    emit(open ? DEVUI_EV_SESSION_OPEN : DEVUI_EV_SESSION_CLOSE, session, role, reopened, 0);
    s.ev_user = nullptr;
    s.ev_kind = 0;
}

void e_data(void *ctx, uint16_t session, uint32_t id, uint8_t flags, const uint8_t *data, size_t len)
{
    devui_msg_t m;
    devui_cb_call_t call;
    devui_cb_fn_t fn;
    void *app_ctx;
    (void)ctx;
    m.session = session;
    m.id = id;
    m.flags = flags;
    m.conn = s.conn->conn_seq;
    m.data = data;
    m.len = len;
    if (devui_cb_begin(&s_cbs, &s_on_msg, &call, &fn, &app_ctx)) {
        ((void (*)(const devui_msg_t *, void *))fn)(&m, app_ctx);
        devui_cb_end(&s_cbs, &call);
    }
}

void e_params(void *ctx, const devui_params_t *p)
{
    (void)ctx;
    /* the keepalive the server announces (spec §10): the port pings at its interval, and gives up on a connection
     * silent for the interval plus the pong timeout (F1 T2.4) */
    if (p->ping_interval_s != 0) {
        s.ping_interval_s = p->ping_interval_s;
        s.silence_ms = ((uint32_t)p->ping_interval_s + p->pong_timeout_s) * 1000u;
    }
    if (p->update_advised) {
        emit(DEVUI_EV_UPDATE_ADVISED, 0, 0, false, 0);
    }
}

void e_error(void *ctx, uint16_t code, uint16_t session, uint32_t id, uint32_t retry_after_ms)
{
    (void)ctx;
    LOGW("ERROR %u da nuvem (sessão %u, id %u, volte em %u ms)", code, session, (unsigned)id,
         (unsigned)retry_after_ms);
}

void e_tx_ready(void *ctx)
{
    (void)ctx;
    emit(DEVUI_EV_TX_READY, 0, 0, false, 0);
}

/* 4409 (decision 29 of 25/10): after the DEVUI_EV_OFFLINE of that close, which e_state told on the core's
 * state(WAIT_RETRY); alone when the 4409 came before the connection was up */
void e_replaced(void *ctx)
{
    (void)ctx;
    LOGE("outra placa com esta identidade tomou a conexão (4409): nova tentativa em 10 min");
    emit(DEVUI_EV_DUPLICATE, 0, 0, false, 0);
}

void e_pair(void *ctx, const devui_pair_event_t *p)
{
    devui_event_t ev;
    (void)ctx;
    memset(&ev, 0, sizeof ev);
    ev.pair_code = p->code;
    ev.pair_url = p->url;
    ev.pair_ttl_s = p->ttl_s;
    switch (p->kind) {
    case DEVUI_PAIR_EV_CODE:
        ev.type = DEVUI_EV_PAIR_CODE;
        break;
    case DEVUI_PAIR_EV_BUTTON:
        ev.type = DEVUI_EV_PAIR_BUTTON;
        break;
    case DEVUI_PAIR_EV_PAIRED:
        ev.type = DEVUI_EV_PAIRED;
        break;
    case DEVUI_PAIR_EV_UNPAIRED:
        ev.type = DEVUI_EV_UNPAIRED;
        break;
    case DEVUI_PAIR_EV_ACCEPTED: /* F2: the cloud's CODE_ACK of the current code (spec §6.4, P63) */
        ev.type = DEVUI_EV_PAIR_CODE_ACCEPTED;
        break;
    default: /* a kind this port does not know: nothing to tell */
        return;
    }
    emit_ev(&ev);
}

/* The owner account's preferences (T20.1 of the time zone, spec §13l, P83): the core keeps them (devui_conn_get_prefs);
 * the port sets TZ, unless devui_config_t.manual_tz, and puts the firmware's own back when they go. */
bool tz_applied, tz_fw_set;
char tz_fw[96];

void prefs_to_app(devui_prefs_t *dst, const devui_prefs_frame_t *src)
{
    memcpy(dst->time_zone, src->time_zone, sizeof dst->time_zone);
    memcpy(dst->posix_tz, src->posix_tz, sizeof dst->posix_tz);
    memcpy(dst->locale, src->locale, sizeof dst->locale);
}

void tz_restore();

/* A transition time with a sign (America/Nuuk's /-1): the newlib of the ESP-IDF reads it wrong (measured on the S3,
 * T23.2); here, as there, such a rule is not set, and TZ is the firmware's (not measured on the ESP8266's newlib). */
bool tz_newlib_reads(const char *posix)
{
    for (const char *p = strchr(posix, '/'); p != nullptr; p = strchr(p + 1, '/')) {
        if (p[1] == '+' || p[1] == '-') {
            return false;
        }
    }
    return true;
}

void tz_apply(const char *posix)
{
    if (s.cfg.manual_tz) {
        return;
    }
    if (tz_applied) {
        const char *now = getenv("TZ");
        if (now != nullptr && strcmp(now, posix) == 0) {
            return; /* the same zone, at every connection: tzset costs a stack and changes nothing */
        }
    }
    if (!tz_newlib_reads(posix)) {
        LOGW("fuso: a newlib não lê a regra %s (hora de transição com sinal): TZ fica o do firmware", posix);
        tz_restore();
        return;
    }
    if (!tz_applied) {
        const char *fw = getenv("TZ");
        tz_fw_set = fw != nullptr && strlen(fw) < sizeof tz_fw;
        if (tz_fw_set) {
            memcpy(tz_fw, fw, strlen(fw) + 1);
        }
        tz_applied = true;
    }
    setenv("TZ", posix, 1);
    tzset();
    LOGI("fuso: TZ=%s", posix);
}

void tz_restore()
{
    if (!tz_applied) {
        return;
    }
    if (tz_fw_set) {
        setenv("TZ", tz_fw, 1);
    } else {
        unsetenv("TZ");
    }
    tzset();
    tz_applied = false;
}

/* The core keeps them (devui_conn_get_prefs) and says so in the middle of a turn, which may run inside a yield() of the
 * sketch, over whatever it has on its stack: tzset (newlib's sscanf) and the app's callback do not fit there. On a test
 * board, a web server sending from a 992 B buffer overflowed the sketch's 4 KB right after a connection (28/12/2026). */
void e_prefs(void *ctx, const devui_prefs_frame_t *p)
{
    (void)ctx, (void)p;
    s.prefs_due = true;
}

void after_callbacks();

/* Between two loop() of the sketch (schedule_function: never inside a yield), with its stack empty. The last ones win. */
void prefs_turn()
{
    s.prefs_queued = false;
    if (!s.running || !s.prefs_due || s.in_poll || s.in_call) {
        return; /* poll queues it again while it is due */
    }
    s.prefs_due = false;
    devui_prefs_frame_t p;
    devui_event_t ev;
    devui_prefs_t copy;
    memset(&ev, 0, sizeof ev);
    ev.type = DEVUI_EV_PREFS;
    s.in_poll = true;
    if (!devui_conn_get_prefs(s.conn, &p)) {
        LOGI("preferências da conta apagadas (limbo)");
        tz_restore();
    } else {
        LOGI("preferências da conta: fuso %s, idioma %s", p.time_zone, p.locale);
        tz_apply(p.posix_tz);
        prefs_to_app(&copy, &p);
        ev.prefs = &copy;
    }
    emit_ev(&ev);
    s.in_poll = false;
    after_callbacks();
}

/* What happened on a phone (P96): the core gives it only to a sketch with DEVUI_OPT_PHONE */
void e_phone(void *ctx, const devui_conn_phone_t *e)
{
    devui_event_t ev;
    devui_phone_t p;
    (void)ctx;
    memset(&ev, 0, sizeof ev);
    memset(&p, 0, sizeof p);
    ev.type = DEVUI_EV_PHONE;
    p.kind = e->kind;
    p.alarm = e->ref[0] != '\0' ? e->ref : nullptr;
    p.at_ms = e->at_ms;
    p.user = e->user;
    ev.phone = &p;
    emit_ev(&ev);
}

void e_owner_changed(void *ctx, uint32_t owner_gen)
{
    devui_event_t ev;
    (void)ctx;
    memset(&ev, 0, sizeof ev);
    ev.type = DEVUI_EV_OWNER_CHANGED;
    ev.owner_gen = owner_gen;
    LOGW("troca de dono: geração %u", (unsigned)owner_gen);
    s.owner_event = owner_gen;
    emit_ev(&ev);
    s.owner_event = 0u;
}

void e_bundle_done(void *ctx, uint8_t result)
{
    (void)ctx;
    MEASURE("medida: upload do bundle (%u B) terminou, resultado %u", (unsigned)s.cfg.bundle_size, result);
    emit(result == 0 ? DEVUI_EV_BUNDLE_SYNCED : DEVUI_EV_BUNDLE_REJECTED, 0, 0, false, result);
}

/* The cloud's time at the CHALLENGE (decision of 16/10; scope §6.5), as the ESP-IDF port: a clock below the floor is
 * invalid (the board starts in 1970) and is set from it; a valid one is left alone; the floor never moves with it. */
void e_server_time(void *ctx, uint64_t unix_ms)
{
    struct timeval now, tv;
    (void)ctx;
    gettimeofday(&now, nullptr);
    if (!devui_clock_needs_set((int64_t)now.tv_sec, s.clock_floor, unix_ms)) {
        if ((int64_t)now.tv_sec < s.clock_floor) {
            bool below = (int64_t)(unix_ms / 1000u) < s.clock_floor;
            LOGW("relógio inválido, e a hora do servidor (%llu ms) está %S piso %lld%S: não acertado",
                 (unsigned long long)unix_ms, below ? PSTR("abaixo do") : PSTR("acima do teto, o"),
                 (long long)s.clock_floor, below ? PSTR("") : PSTR(" mais 397 dias"));
        }
        return;
    }
    tv.tv_sec = (time_t)(unix_ms / 1000u);
    tv.tv_usec = (suseconds_t)(unix_ms % 1000u) * 1000;
    if (settimeofday(&tv, nullptr) != 0) {
        LOGW("relógio: settimeofday falhou");
        return;
    }
    LOGI("relógio acertado pela hora do servidor: %llu ms", (unsigned long long)unix_ms);
    emit(DEVUI_EV_CLOCK_SET, 0, 0, false, 0);
}

/* --- health of the HELLO (spec §4.1) -------------------------------------------------------------------------------- */

uint32_t h_heap_min(void *ctx)
{
    (void)ctx;
#if defined(UMM_STATS_FULL)
    return (uint32_t)umm_free_heap_size_min(); /* the low-water mark: only with -DUMM_STATS_FULL (core's option) */
#else
    return DEVUI_HEALTH_UNKNOWN; /* not measured: absent, never 0 (scope §17) */
#endif
}

/* The SDK runs on the stack of loop() (cont): its lowest free since boot */
uint32_t h_stack_slack(void *ctx)
{
    (void)ctx;
    return ESP.getFreeContStack();
}

/* The diagnosis of a drop (spec §6.2.1, P61; 21/10). LAST_DROP: why the last connection that was online ended, as its
 * DEVUI_EV_OFFLINE said (the cause the serial showed only in a LOGW until then); reason 0 before the first drop. */
bool h_last_drop(void *ctx, uint8_t *reason, uint16_t *code)
{
    (void)ctx;
    *reason = s.last_drop;
    *code = s.last_drop_code;
    return true;
}

/* WIFI_RSSI: the station's RSSI now; the core gives 31 when it has none, and nothing while not associated. */
bool h_wifi_rssi(void *ctx, int8_t *dbm)
{
    (void)ctx;
    if (WiFi.status() != WL_CONNECTED) {
        return false;
    }
    int32_t rssi = WiFi.RSSI();
    if (rssi >= 0 || rssi < -128) {
        return false;
    }
    *dbm = (int8_t)rssi;
    return true;
}

/* --- the SDK's turn ------------------------------------------------------------------------------------------------------ */

/* The server was reached: the verified chain may raise the floor (Q24's rule, devui_floor_next). */
void on_open_transport()
{
    int64_t cand = s.floor_candidate;
    uint8_t b[8];
    if (cand <= s.clock_floor) {
        return;
    }
    memcpy(b, &cand, 8); /* the ESP-IDF port keeps it as nvs_set_i64: the host's order, little-endian on both */
    if (store_set(TAG_FLOOR, b, 8)) {
        s.clock_floor = cand;
        LOGI("piso de relógio: %lld", (long long)cand);
    }
}

void db_stop(); /* the database's queue lets go (P82, T17.3): below, with the rest of it */
void fetch_stop(); /* and the requests through the cloud's records (spec §13o) */

void do_stop()
{
    s.stop_asked = false;
    if (!s.running) {
        return;
    }
    why(DEVUI_OFFLINE_STOPPED, 0);
    devui_conn_stop(s.conn); /* t_close(1000) when connected */
    db_stop();               /* the database's queue, after its requests ended (P82, T17.3) */
    fetch_stop();
    drop_socket();
    s.close_pending = false;
    s.reported_gen = s.gen;
    s.running = false;
    s.status = DEVUI_STATUS_STOPPED;
}

/* The Wi-Fi's IP, as the ESP-IDF port's events: a link that fell kills the socket at once (no wait for the pong
 * timeout); an IP that came back cuts short a wait that came from the network, never one the server asked for. */
void link_watch()
{
    bool up = WiFi.status() == WL_CONNECTED;
    if (up == s.link_up) {
        return;
    }
    s.link_up = up;
    if (!up) {
        if (s.tr->open || s.tr->phase != OP_NONE) {
            why(DEVUI_OFFLINE_NETWORK, 0);
            drop_socket();
            s.opened_gen = 0;
            report_closed(0);
        }
        net_wait_on();
    } else if (s.net_wait) {
        /* the attempts that failed without a network leave the count of failures as it was (as on ESP-IDF) */
        s.net_wait = false;
        devui_conn_network_back(s.conn, s.ever_ready ? DEVUI_START_WIFI_BACK : s.first_reason, s.net_base);
    }
}

void step()
{
    Transport *t = s.tr;
    link_watch();
    if (t->phase == OP_LINGER) {
        linger_turn(); /* the notice of a reset, on its way: nothing else runs on this socket */
    } else if (t->phase != OP_NONE) {
        open_turn(); /* the opening, a step a turn: the sketch's loop() runs between them */
    }
    if (t->open) {
        on_readable();
    }
    /* a connection silent past the server's ping interval plus its pong timeout is dead (F1 T2.4) */
    if (t->open && millis() - t->last_rx_ms >= s.silence_ms) {
        LOGW("conexão sem sinal há %u ms: abandonada", (unsigned)(millis() - t->last_rx_ms));
        why(DEVUI_OFFLINE_SILENT, 0);
        drop_socket();
        report_closed(0);
    }
    if (s.close_pending) {
        s.close_pending = false;
        report_closed(0);
    }
    if (!s.running) {
        return;
    }
    if (s.contract != nullptr) {
        devui_conn_contract_attach(s.conn, s.contract); /* the first devui_publish came since the last turn */
    }
    devui_conn_tick(s.conn); /* it may start an opening (t_connect): its steps go from the next turn on */
    if (s.close_pending) {
        s.close_pending = false;
        report_closed(0);
    }
    if (t->open && s.ping_interval_s > 0 && millis() - t->last_ping_ms >= (uint32_t)s.ping_interval_s * 1000u &&
        tx_free() >= 6u) { /* without room, the next turn (the stall watch below ends a way out that never moves) */
        t->last_ping_ms = millis();
        if (ws_send(0x9, nullptr, 0) != 0) { /* the keepalive (spec §10) */
            why(DEVUI_OFFLINE_NETWORK, 0);
            drop_socket();
            report_closed(0);
        }
    }
    /* what this turn staged goes out now, as far as lwIP takes it; what makes no progress for P_SEND_WAIT_MS ends the
     * connection (the ESP-IDF port's send stalled) */
    if (t->open) {
        (void)tx_pump();
        if (devui_conn_tx_waiting(s.conn)) {
            devui_conn_tx_room(s.conn); /* what the core holds goes in this turn, not at the next one */
            if (t->open) {
                (void)tx_pump();
            }
        }
    }
#if defined(DEVUI_MEASURE_LOG)
    if (s.again_n != 0 && millis() - s.again_at >= 5000u) {
        MEASURE("medida: %u quadros do núcleo recusados com DEVUI_ERR_AGAIN (tente de novo) em %u ms",
                (unsigned)s.again_n, (unsigned)(millis() - s.again_at));
        s.again_n = 0;
        s.again_at = millis();
    }
#endif
    if (t->open) {
        if (t->tx_refused && t->txs_len <= P_TXSTAGE / 2u) {
            t->tx_refused = false;
            emit(DEVUI_EV_TX_READY, 0, 0, false, 0);
        }
        if (!tx_empty() && millis() - t->tx_progress_ms >= P_SEND_WAIT_MS) {
            LOGW("envio: nada saiu em %u ms: conexão abandonada", (unsigned)P_SEND_WAIT_MS);
            why(DEVUI_OFFLINE_SEND_STALLED, 0);
            drop_socket();
            report_closed(0);
        }
    }
    /* The connection got its HELLO_ACK in this turn (e_state): the handshake's stack goes back to the heap, and the
     * small one of a connection that is up takes its place (devui_8266_stack.h: 4 KB less from here on). At the turn's
     * end, never inside the frame that brought the HELLO_ACK: the owner's signature it may carry is a P-256 too. */
    if (s.stack_shrink_due && (!s.stack_hold || millis() - s.stack_ready_ms >= P_STACK_HOLD_MS)) {
        s.stack_shrink_due = false;
        s.stack_hold = false;
        if (t->open && t->thunk && devui_8266_stk.refs == 1) {
            s.stack_online = true;
            (void)devui8266::stack_resize(devui_8266_stk, stack_alloc, free, DEVUI_8266_BSSL_STACK_ONLINE);
            if (devui8266::stack_bytes(devui_8266_stk) == 0) {
                stack_lost(); /* close_pending: the core hears it at the next turn */
            }
        }
    }
}

/* The core's BearSSL is running under this call: an app's WiFiClientSecure in a computation that yields
 * (devui8266::stack_holds). The SDK waits for the next turn instead of running on what that stack has left, under the
 * app's frames (the core's 6,200 B, with no room for the core and the callbacks), and of calling the app back inside
 * its own TLS. */
bool on_core_bssl_stack()
{
    uint32_t sp;
    __asm__ __volatile__("mov %0, a1" : "=r"(sp));
    return devui8266::stack_holds(sp, stack_thunk_get_stack_bot(), stack_thunk_get_stack_top());
}

/* The mark of the firmware's product (the board flashed with another product's firmware, 1.24.0, as the ESP32's): the
 * first 8 B of the SHA-256 of project_key ("" with none). */
void product_mark(uint8_t out[devui8266::PRODUCT_MARK_LEN])
{
    uint8_t h[32];
    const char *pk = s.cfg.project_key != nullptr ? s.cfg.project_key : "";
    br_sha256_context c;
    br_sha256_init(&c);
    br_sha256_update(&c, pk, strlen(pk));
    br_sha256_out(&c, h);
    memcpy(out, h, devui8266::PRODUCT_MARK_LEN);
}

/* At devui_start (devui_8266_store.h, product_check): another product's firmware sets s.product_reset, and the reset
 * waits for the connection to open (product_reset_now). */
void product_check()
{
    uint8_t mark[devui8266::PRODUCT_MARK_LEN];
    product_mark(mark);
    s.product_reset = false;
    switch (devui8266::product_check(st, mark, s.cfg.keep_on_product_change)) {
    case devui8266::MARK_KEPT:
        LOGW("firmware de outro produto (keep_on_product_change): identidade, dono e produto ficam");
        break;
    case devui8266::MARK_RESET:
        LOGW("firmware de outro produto: reset de fábrica assim que a conexão abrir (a placa sai da conta e do "
             "produto antigos, e só então a identidade é trocada)");
        s.product_reset = true;
        break;
    case devui8266::MARK_FAILED:
        LOGW("a marca do produto do firmware não foi gravada");
        break;
    default:
        break;
    }
}

devui_err_t factory_reset(uint8_t how, devui_reset_t *kind);

/* Another product's firmware, the connection open (poll, at the end of a turn, out of the core's callbacks): the
 * factory reset (the signed UNPAIR takes the board out of the old account and product) and a restart. With an owner,
 * only its data go: the key, and the old mark, stay until the cloud says it has no owner (the next connection), so a
 * notice lost is told again; then this runs again, the key goes, this firmware's mark is stored, and the board restarts
 * with a new identity. A reset that failed leaves the old mark: the next boot tries again. */
void product_reset_now()
{
    uint8_t mark[devui8266::PRODUCT_MARK_LEN];
    s.product_reset = false;
    LOGW("firmware de outro produto: reset de fábrica (UNPAIR assinado)");
    devui_reset_t kind = DEVUI_RESET_NONE;
    if (factory_reset(DEVUI_RESET_PRODUCT, &kind) != ESP_OK) {
        LOGE("firmware de outro produto: o reset falhou; tenta de novo no próximo boot");
        return;
    }
    if (kind == DEVUI_RESET_NEW_KEY) {
        product_mark(mark);
        if (!store_set(devui8266::TAG_PKEY, mark, sizeof mark)) {
            LOGW("a marca do produto do firmware não foi gravada");
        }
        LOGW("firmware de outro produto: reiniciando com identidade nova");
    } else {
        LOGW("firmware de outro produto: reiniciando para confirmar a saída da conta antiga");
    }
    for (uint32_t t0 = millis(); millis() - t0 < P_RESTART_FLUSH_MS;) {
        delay(10); /* the system's turn: lwIP sends what it holds (P_RESTART_FLUSH_MS) */
    }
    ESP.restart();
}

/* What devui_8266_contract.h needs of the port */
struct CtHost {
    typedef InCall Call;
    static State &st() { return s; }
    static devui_conn_t *conn() { return s.conn; }
    static bool running() { return s.running; }
    static bool online() { return s.status == DEVUI_STATUS_ONLINE; }
    static bool from_sys() { return ::from_sys(); }
    static bool busy() { return s.in_poll || s.in_call; }
    static void turn() { delay(10); }
    static uint32_t ms() { return millis(); }
    static const devui_conn_contract_port_t *port();
    static const devui_thing_port_t *thing_port();
    static void thing_clash()
    {
        LOGE("um firmware tem um esquema só, com um objeto só: inclua o .h gerado num arquivo só (ou não junte C e C++ nele), "
             "e não use DevUI.publish com outro contrato");
    }
    static void thing_late()
    {
        LOGE("thing.begin com o SDK já iniciado: ele substitui o DevUI.begin, chame só o thing.begin");
    }
    static void thing_abi() { LOGE(DEVUI_THING_ABI_TEXT); }
    static void wipe();
    static void random(uint8_t *p, size_t n) { ESP.random(p, n); }
    static void emit(const devui_event_t *ev) { emit_ev(ev); }
};
typedef devui8266::ContractRestart<CtHost> CtRestart;
typedef devui8266::Contract<CtHost> Ct;
/* in the struct's order: ctx, now_ms, lock, unlock, tx_pending, tx_take, tx_done, local, record, want, stored; in the
 * flash, where the core reads it by whole words */
const devui_conn_contract_port_t CT_PORT PROGMEM = {nullptr, k_now,   nullptr,       nullptr,     nullptr,      nullptr,
                                                    nullptr, nullptr, Ct::on_record, Ct::on_want, Ct::on_stored};
const devui_conn_contract_port_t *CtHost::port()
{
    return &CT_PORT;
}

/* and a schema of format 2's */
typedef devui8266::Thing<CtHost> Th;
const devui_thing_port_t TH_PORT PROGMEM = {{nullptr, k_now, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, Ct::on_record,
                                             Ct::on_want, Ct::on_stored},
                                            Th::reply, Th::emit, Th::wake_sdk, nullptr, Th::published, Th::wipe};
const devui_thing_port_t *CtHost::thing_port()
{
    return &TH_PORT;
}
void CtHost::wipe()
{
    if (s.tr != nullptr) {
        memset(s.tr->rbuf + s.tr->rlen, 0, sizeof s.tr->rbuf - s.tr->rlen);
    }
}
/* the memory of format 1's contract, which its generated header counts on, and format 2 has to leave as it was */
static_assert(sizeof(devui_contract_engine_t) == 248 && sizeof(devui_conn_contract_t) == 320, "the engine of the contract grew");

/* What a callback of the app may have asked for, once the SDK is out of its turn. */
void after_callbacks()
{
    if (s.reset_asked) {
        devui_reset_t kind; /* the reset stops the SDK too */
        (void)factory_reset(0u, &kind);
    } else if (s.stop_asked) {
        do_stop();
    } else if (s.product_reset && s.running && s.status == DEVUI_STATUS_ONLINE) {
        product_reset_now();
    }
}

/* The recurrent function (Schedule.h): after each loop(), and inside the sketch's delay() and yield(). Always true: it
 * stays in the core's list for the program's life, idle while the SDK is stopped, and while the core's BearSSL runs
 * under it (on_core_bssl_stack). */
bool poll()
{
    if (s.reset_asked && !s.in_poll && !s.in_call && !on_core_bssl_stack()) {
        devui_reset_t kind; /* by a callback of an app's call, maybe one that stopped the SDK */
        (void)factory_reset(0u, &kind);
        return true;
    }
    if (!s.running && !s.in_poll && !s.in_call && CtRestart::ready()) {
        ESP.restart(); /* the app stopped the SDK while the update's restart waited */
    }
    if (!s.running || s.in_poll || s.in_call || on_core_bssl_stack()) {
        return true;
    }
    s.in_poll = true;
    step();
    s.in_poll = false;
    if (s.prefs_due && !s.prefs_queued) {
        s.prefs_queued = schedule_function(prefs_turn); /* no memory for it: the next turn asks again */
    }
    after_callbacks();
    if (CtRestart::ready()) {
        ESP.restart(); /* into the new firmware: the contract's samples are in the cloud (restart_waits) */
    }
    return true;
}

devui_start_reason_t start_reason()
{
    const rst_info *r = ESP.getResetInfoPtr();
    return r != nullptr && r->reason == REASON_DEFAULT_RST ? DEVUI_START_POWER_ON : DEVUI_START_DELIBERATE;
}

const devui_storage_t RESET_STORAGE = {s_load, s_store, nullptr};

/* Every value of the SDK but the identity key, the product's mark and devui_reset_keeps_key's (devui8266::reset_keeps; no
 * trust orders here); the key goes only with DEVUI_RESET_NEW_KEY (devui_reset_begin): the identity outlives the reset
 * (spec §6.4). The key in the RAM goes: devui_start reads it again. */
devui_err_t erase_data(devui_reset_t kind)
{
    if (!store_open()) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (!devui8266::store_reset(st, kind == DEVUI_RESET_NEW_KEY) ||
        devui_reset_end(&RESET_STORAGE) != DEVUI_OK) {
        return ESP_FAIL; /* the next devui_start erases again (devui_reset_unfinished) */
    }
    memset(s.d, 0, sizeof s.d);
    memset(s.pub, 0, sizeof s.pub);
    s.key_ready = false;
    if (s.conn != nullptr) {
        memset(&s.conn->prefs, 0, sizeof s.conn->prefs); /* the owner's preferences go with the flash (P83) */
        s.conn->has_prefs = false;
    }
    tz_restore();
    s.prefs_due = false; /* nothing left to tell: DEVUI_EV_UNPAIRED says it */
    LOGW("reset de fábrica: %S; o piso de relógio fica",
         kind == DEVUI_RESET_NEW_KEY ? PSTR("chave e dados do SDK apagados (identidade nova)")
                                     : PSTR("dados do SDK apagados; a identidade (device_id) fica"));
    if (kind == DEVUI_RESET_OWED) {
        LOGW("reset de fábrica: a nuvem confirma na próxima conexão; até lá ninguém abre a placa");
    }
    emit(DEVUI_EV_UNPAIRED, 0, 0, false, 0);
    return ESP_OK;
}

/* A power cut in the middle of a factory reset (spec §6.4): it ends here, before the key is read. */
devui_err_t reset_resume()
{
    devui_reset_t kind = devui_reset_unfinished(&RESET_STORAGE);
    if (kind == DEVUI_RESET_NONE) {
        return ESP_OK;
    }
    LOGW("reset de fábrica interrompido: termina agora");
    return erase_data(kind);
}

uint8_t reset_how(uint8_t how)
{
    return (uint8_t)(how | (s.running && s.conn->owner_unknown ? DEVUI_RESET_UNKNOWN : 0u));
}

/* What the reset is (devui_reset_begin) goes to the flash before all of it: a power cut anywhere here is finished by the
 * next devui_start. how: DEVUI_RESET_PRODUCT, or 0; *kind says what it was. */
devui_err_t factory_reset(uint8_t how, devui_reset_t *kind)
{
    InCall busy;
    if (!store_open()) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    s.reset_asked = false;
    s.resetting = true;
    *kind = devui_reset_begin(&RESET_STORAGE, reset_how(how));
    if (s.running) {
        why(DEVUI_OFFLINE_STOPPED, 0);
        s.may_wait = true; /* the UNPAIR, and what the core held before it, wait for room (P_SEND_WAIT_MS at most) */
        bool sent = devui_conn_unpair(s.conn) == DEVUI_OK; /* t_close: the close frame with 1000 */
        s.may_wait = false;
        db_stop();
        fetch_stop();
        drop_socket();
        LOGI("reset de fábrica: %S", sent ? PSTR("UNPAIR enviado, conexão fechada com 1000") : PSTR("offline, sem UNPAIR"));
        s.close_pending = false;
        s.stop_asked = false;
        s.reported_gen = s.gen;
        s.running = false;
        s.status = DEVUI_STATUS_STOPPED;
    }
    devui_err_t rc = erase_data(*kind);
    s.resetting = false;
    return rc;
}

/* devui_factory_reset inside a callback of the app: the core is in the middle of what called it (the new owner's
 * generation is stored after OWNER_CHANGED returns), so the reset waits for poll. What it is goes to the flash now: a
 * sketch that restarts right after asking finds the reset ended by the next devui_start (reset_resume). */
devui_err_t reset_ask()
{
    if (!store_open()) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (!s.resetting && !s.reset_asked) {
        if (s.owner_event != 0u) { /* inside OWNER_CHANGED: the new owner is the one that ends, also after a restart */
            uint8_t g[4];
            devui_put_u32(g, s.owner_event);
            (void)RESET_STORAGE.store(RESET_STORAGE.ctx, DEVUI_STORE_OWNER_GEN_KEY, g, sizeof g);
        }
        (void)devui_reset_begin(&RESET_STORAGE, reset_how(0u));
        s.reset_asked = true;
    }
    return ESP_OK;
}

/* Room in the way out for an app's message of len bytes, plus the margin of the frames from the cloud; when there is
 * none, the send is refused with ESP_ERR_NO_MEM (devui.h: wait for DEVUI_EV_TX_READY), so the sketch never waits for
 * the network in its loop(). */
bool app_room(size_t len)
{
    if (s.tr != nullptr && s.tr->open && tx_free() >= P_TX_NEED(len) + P_RX_MARGIN) {
        return true;
    }
    if (s.tr != nullptr) {
        s.tr->tx_refused = true;
    }
    return false;
}

devui_err_t map_send(int rc)
{
    switch (rc) {
    case DEVUI_OK:
        return ESP_OK;
    case DEVUI_ERR_QUEUE_FULL:
        return ESP_ERR_NO_MEM;
    case DEVUI_ERR_TOO_LARGE:
        return ESP_ERR_INVALID_SIZE;
    case DEVUI_ERR_QUOTA:
        return DEVUI_ERR_OVER_QUOTA;
    case DEVUI_ERR_STALE:
        return DEVUI_ERR_STALE_REQUEST;
    default:
        /* a session that closed, or a socket that failed on this send (the connection ends): as on the ESP32, where the
         * message was taken and then dropped (D8, at most once) */
        return ESP_OK;
    }
}

/* devui_call (F3 B18 stage 4, spec §13f): the app's callback of each call in the core, until the core's comes, in
 * loop() (devui_conn_on_message, the tick or the close), as every callback of this port. */
struct CallRec {
    bool used;
    void (*cb)(const devui_call_result_t *r, void *ctx);
    void *ctx;
};
CallRec call_recs[DEVUI_CALL_MAX];

/* The core's callback of a call: its record goes free first, so the app's callback may call again. */
void call_core_cb(void *ctx, const devui_conn_call_result_t *c)
{
    CallRec *rec = (CallRec *)ctx;
    void (*cb)(const devui_call_result_t *, void *) = rec->cb;
    void *app_ctx = rec->ctx;
    rec->used = false;
    rec->cb = nullptr;
    rec->ctx = nullptr;
    if (cb == nullptr) {
        return;
    }
    devui_call_result_t r = {};
    r.status = c->status;
    r.result = c->result;
    r.data = c->data;
    r.len = c->len;
    r.text = c->text;
    r.retry_after_ms = c->retry_after_ms;
    r.error_code = c->error_code;
    cb(&r, app_ctx);
}

/* The simple database (P82, spec §13k; T17.3): the app's callback of each request in the core, until the core's comes,
 * in loop(); in a list, since a queued insert keeps its own until its answer, maybe many connections later, or until
 * devui_stop frees it. The queue lives in the RAM only (no NVS here: DEVUI_DB_QUEUE_FLASH is not supported). */
struct DbRec {
    DbRec *prev;
    DbRec *next;
    void (*cb)(const devui_db_result_t *r, void *ctx);
    void *ctx;
};
DbRec *db_recs;
uint8_t *dbq_buf;

void db_link(DbRec *r)
{
    r->prev = nullptr;
    r->next = db_recs;
    if (db_recs != nullptr) {
        db_recs->prev = r;
    }
    db_recs = r;
}

void db_unlink(DbRec *r)
{
    if (r->prev != nullptr) {
        r->prev->next = r->next;
    } else {
        db_recs = r->next;
    }
    if (r->next != nullptr) {
        r->next->prev = r->prev;
    }
}

/* The core's callback of a request: its record goes free first, so the app's callback may ask again. */
void db_core_cb(void *ctx, const devui_conn_db_result_t *c)
{
    DbRec *rec = (DbRec *)ctx;
    void (*cb)(const devui_db_result_t *, void *) = rec->cb;
    void *app_ctx = rec->ctx;
    db_unlink(rec);
    free(rec);
    if (cb == nullptr) {
        return;
    }
    devui_db_result_t r = {};
    r.status = c->status;
    r.result = c->result;
    r.answer = c->answer;
    r.len = c->len;
    r.retry_after_ms = c->retry_after_ms;
    r.error_code = c->error_code;
    r.queued = c->queued;
    cb(&r, app_ctx);
}

/* The queue lets go (devui_stop, the factory reset), after devui_conn_stop ended the other requests: no callback for its
 * records, theirs freed here. */
void db_stop()
{
    devui_conn_db_queue_release(s.conn);
    while (db_recs != nullptr) {
        DbRec *r = db_recs;
        db_unlink(r);
        free(r);
    }
    free(dbq_buf);
    dbq_buf = nullptr;
}

/* The requests through the cloud (spec §13o): the app's callback of each one in the core, until its END, in loop(). */
struct FetchRec {
    FetchRec *prev;
    FetchRec *next;
    void (*cb)(const devui_fetch_event_t *e, void *ctx);
    void *ctx;
};
FetchRec *fetch_recs;

void fetch_unlink(FetchRec *r)
{
    if (r->prev != nullptr) {
        r->prev->next = r->next;
    } else {
        fetch_recs = r->next;
    }
    if (r->next != nullptr) {
        r->next->prev = r->prev;
    }
}

void fetch_core_cb(void *ctx, const devui_conn_fetch_ev_t *c)
{
    FetchRec *rec = (FetchRec *)ctx;
    void (*cb)(const devui_fetch_event_t *, void *) = rec->cb;
    void *app_ctx = rec->ctx;
    if (c->kind == DEVUI_FETCH_EV_END) {
        fetch_unlink(rec);
        free(rec);
    }
    if (cb == nullptr) {
        return;
    }
    devui_fetch_event_t e = {};
    e.kind = (uint8_t)c->kind;
    e.result = c->result;
    e.status = c->status;
    e.type = c->type;
    e.type_len = c->type_len;
    e.location = c->location;
    e.location_len = c->location_len;
    e.size = c->size;
    e.tag = c->tag;
    e.data = c->data;
    e.len = c->len;
    e.offset = c->offset;
    e.retry_after_ms = c->retry_after_ms;
    e.error_code = c->error_code;
    cb(&e, app_ctx);
}

void fetch_stop()
{
    while (fetch_recs != nullptr) {
        FetchRec *r = fetch_recs;
        fetch_unlink(r);
        free(r);
    }
}

} // namespace

/* --- the firmware update's seam (devui_8266_ota.h) -------------------------------------------------------------------- */

namespace devui8266 {

bool ota_hal(devui_hal_t *out)
{
    if (!::store_open()) { /* the port's (above), not devui8266::store_open of the log */
        return false;
    }
    memset(out, 0, sizeof *out);
    out->storage.load = s_load;
    out->storage.store = s_store;
    out->crypto.sha256 = c_sha256;
    out->crypto.ed25519_verify = c_ed25519;
    out->clock.now_ms = k_now;
    out->log.write = l_write;
    return true;
}

void fw_hooks(const devui_conn_fw_t *fw)
{
    s_fw = fw;
}

bool restart_waits()
{
    return CtRestart::waits();
}

} // namespace devui8266

/* --- public API (devui.h) ---------------------------------------------------------------------------------------------- */

extern "C" {

const char *esp_err_to_name(esp_err_t code)
{
    static char buf[28];
    PGM_P name;
    switch (code) {
    case ESP_OK: name = PSTR("ESP_OK"); break;
    case ESP_FAIL: name = PSTR("ESP_FAIL"); break;
    case ESP_ERR_NO_MEM: name = PSTR("ESP_ERR_NO_MEM"); break;
    case ESP_ERR_INVALID_ARG: name = PSTR("ESP_ERR_INVALID_ARG"); break;
    case ESP_ERR_INVALID_STATE: name = PSTR("ESP_ERR_INVALID_STATE"); break;
    case ESP_ERR_INVALID_SIZE: name = PSTR("ESP_ERR_INVALID_SIZE"); break;
    case ESP_ERR_NOT_FOUND: name = PSTR("ESP_ERR_NOT_FOUND"); break;
    case ESP_ERR_NOT_SUPPORTED: name = PSTR("ESP_ERR_NOT_SUPPORTED"); break;
    case ESP_ERR_TIMEOUT: name = PSTR("ESP_ERR_TIMEOUT"); break;
    case ESP_ERR_INVALID_RESPONSE: name = PSTR("ESP_ERR_INVALID_RESPONSE"); break;
    case ESP_ERR_INVALID_CRC: name = PSTR("ESP_ERR_INVALID_CRC"); break;
    case DEVUI_ERR_OVER_QUOTA: name = PSTR("DEVUI_ERR_OVER_QUOTA"); break;
    case DEVUI_ERR_HAS_OWNER: name = PSTR("DEVUI_ERR_HAS_OWNER"); break;
    case DEVUI_ERR_STALE_REQUEST: name = PSTR("DEVUI_ERR_STALE_REQUEST"); break;
    default: name = PSTR("UNKNOWN ERROR"); break;
    }
    strncpy_P(buf, name, sizeof buf - 1);
    buf[sizeof buf - 1] = '\0';
    return buf;
}

devui_err_t devui_start(const devui_config_t *cfg)
{
    devui_err_t r;
    if (cfg == nullptr || cfg->host == nullptr ||
        (cfg->options & ~(uint32_t)(DEVUI_OPT_READER_DATA | DEVUI_OPT_OWNER_EVENT | DEVUI_OPT_PHONE)) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (cfg->provision_token != nullptr && strlen(cfg->provision_token) > DEVUI_PROVISION_TOKEN_MAX) {
        return ESP_ERR_INVALID_ARG; /* the account's token (F3 T5.3, spec §13c.6): never cut */
    }
    if ((cfg->bundle_sig != nullptr) != (cfg->bundle_sig_size != 0) ||
        (cfg->bundle_sig != nullptr && cfg->bundle_sig_size != DEVUI_BUNDLE_SIG_LEN)) {
        return ESP_ERR_INVALID_ARG; /* the 72 bytes of devui pack --sign-key (spec §13c.4) */
    }
    if (cfg->vault) {
        return ESP_ERR_NOT_SUPPORTED; /* the vault mode is not on the ESP8266 (P79 §12, DP9) */
    }
#if defined(DEVUI_ARDUINO_ENDPOINT_PRODUCTION)
    /* a production firmware says its version (1.1.0, 19/11/2026), as on the ESP32: the portal shows it */
    if (cfg->fw_version == nullptr || cfg->fw_version[0] == '\0') {
        Serial.println(F("devui: firmware de produção sem fw_version: informe a versão do firmware "
                         "(DevUI.begin(DEVUI_BUNDLE, \"1.0.0\"))"));
        return ESP_ERR_INVALID_ARG;
    }
#endif
    if (s.running || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    s.cfg = *cfg;
#ifdef DEVUI_BUILD_ROOTS
    if (s.cfg.ca_pem == nullptr) {
        s.cfg.ca_pem = DEVUI_BUILD_ROOTS;
    }
#endif
    if (s.cfg.port == 0) {
        s.cfg.port = 443;
    }
    if (!store_open()) {
        LOGE("este layout de flash não deixa um setor para o SDK entre o fim do sistema de arquivos e a EEPROM "
             "(_FS_end 0x%08x, _EEPROM_start 0x%08x): use um com sistema de arquivos, como o 4m1m ou o 4m2m (README)",
             (unsigned)(uint32_t)FS_end, (unsigned)(uint32_t)EEPROM_start);
        return ESP_ERR_NOT_SUPPORTED;
    }
    r = reset_resume(); /* a factory reset cut in the middle ends first */
    if (r != ESP_OK) {
        return r;
    }
    product_check(); /* the firmware of another product (1.24.0) */
    if (!s.key_ready) {
        r = load_or_create_key();
        if (r != ESP_OK) {
            return r;
        }
    }
    {
        int64_t stored = 0;
        uint8_t b[8];
        if (store_get(TAG_FLOOR, b, sizeof b) == 8) {
            memcpy(&stored, b, 8);
        }
        /* the floor starts at the build date (scope §6.5): a stored one below it is only older news */
        s.clock_floor = stored > DEVUI_BUILD_EPOCH ? stored : DEVUI_BUILD_EPOCH;
        LOGI("piso de relógio: %lld (flash %lld, build %lld)", (long long)s.clock_floor, (long long)stored,
             (long long)DEVUI_BUILD_EPOCH);
    }
    /* the connection and the transport, once and for the program's life, before the block below: freed at this
     * call's end, that one would leave a hole under them */
    if (s.conn == nullptr) {
        s.conn = (devui_conn_t *)calloc(1, sizeof *s.conn);
    }
    if (s.tr == nullptr) {
        s.tr = new (std::nothrow) Transport();
    }
    if (s.conn == nullptr || s.tr == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    /* What devui_conn_init takes (the HAL, the connection's config, the events) lives for this call only: the core
     * copies the three into devui_conn_t, and the port never reads its own copies again (they were 304 B of the .bss
     * until the memory's review of 26/11/2026). */
    struct Init {
        devui_hal_t hal;
        devui_conn_config_t cc;
        devui_conn_events_t ev;
    };
    struct InitHold {
        Init *p;
        ~InitHold()
        {
            free(p);
        }
    } hold = {(Init *)malloc(sizeof(Init))};
    Init *in = hold.p;
    if (in == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    memset(&in->hal, 0, sizeof in->hal);
    in->hal.transport.connect = t_connect;
    in->hal.transport.send = t_send;
    in->hal.transport.close = t_close;
    in->hal.storage.load = s_load;
    in->hal.storage.store = s_store;
    in->hal.crypto.random = c_random;
    in->hal.crypto.random_common = c_random_common;
    in->hal.crypto.sha256 = c_sha256;
    in->hal.crypto.public_key = c_pubkey;
    in->hal.crypto.sign = c_sign;
    in->hal.crypto.verify = c_verify;
    in->hal.clock.now_ms = k_now;
    in->hal.log.write = l_write;
    memset(&in->ev, 0, sizeof in->ev);
    in->ev.state = e_state;
    in->ev.session = e_session;
    in->ev.data = e_data;
    in->ev.params = e_params;
    in->ev.bundle_done = e_bundle_done;
    in->ev.tx_ready = e_tx_ready;
    in->ev.replaced = e_replaced;
    in->ev.error = e_error;
    in->ev.pair = e_pair;
    in->ev.owner_changed = e_owner_changed;
    in->ev.server_time = e_server_time;
    in->ev.prefs = e_prefs;
    in->ev.phone = e_phone;
    memset(&in->cc, 0, sizeof in->cc);
    in->cc.host = s.cfg.host;
    in->cc.sdk_version = devui_version();
    in->cc.fw_version = s.cfg.fw_version;
    snprintf_P(s.platform, sizeof s.platform, PSTR("arduino-esp8266 %s"), ESP.getCoreVersion().c_str());
    in->cc.platform_version = s.platform;
    in->cc.chip = "esp8266";
    in->cc.chip_rev = 0;
    /* the key in the SDK's own sector of the flash, which nothing encrypts (F3 T5.5, §13c.10): NVS, no signal */
    in->cc.key_scheme = DEVUI_KEY_STORE_NVS;
    in->cc.key_signals = 0;
    in->cc.project_key = s.cfg.project_key;
    /* a board about to change its identity (product_reset_now) does not spend the account's token on the old one */
    in->cc.provision_token = s.product_reset ? nullptr : s.cfg.provision_token;
    in->cc.max_rx_frame = P_MAX_RX_FRAME;
    in->cc.max_rx_msg = P_MAX_RX_MSG;
    in->cc.session_window = P_SESSION_WINDOW;
    in->cc.max_tx_msg = P_MAX_TX_MSG;
    in->cc.max_sessions = (uint8_t)P_MAX_SESSIONS;
    in->cc.quota_in_port = false; /* devui_send goes into the core at once here: the core applies the quota itself */
    in->cc.bundle = s.cfg.bundle;
    in->cc.bundle_size = s.cfg.bundle_size;
    in->cc.manifest = s.cfg.manifest;
    in->cc.manifest_size = s.cfg.manifest_size;
    in->cc.bundle_sig = s.cfg.bundle_sig; /* in the flash (PROGMEM), read by DEVUI_CONST_READ */
    in->cc.boot_id = ESP.random();
    in->cc.reset_reason = (uint8_t)(ESP.getResetInfoPtr() != nullptr ? ESP.getResetInfoPtr()->reason : 0);
    in->cc.heap_min = h_heap_min;
    in->cc.stack_slack = h_stack_slack;
    in->cc.last_drop = h_last_drop;
    in->cc.wifi_rssi = h_wifi_rssi;
    in->cc.options = s.cfg.options;
    in->cc.fw = s_fw; /* the firmware update of devui_ota (T43.2), when the sketch turned it on before */
    /* no trust orders here: the "8266" profile compiles the handler out (devui_config.h), as a firmware without order
     * keys (spec §13b.6). The owner keys, yes (F3 T4.6, spec §13c.7): in the flash, read by DEVUI_CONST_READ; a
     * signed generation costs one BearSSL P-256 verification, only when it changes */
#ifdef DEVUI_ENDPOINT_OWNER_KEYS
    in->cc.owner_keys = s_owner_keys;
    in->cc.n_owner_keys = DEVUI_ENDPOINT_OWNER_KEYS_N;
#endif
    /* the connections are numbered on from the last one of the earlier start (s.conn is zeroed once, at its
     * allocation): a request kept across devui_stop and devui_start never matches a connection of the new start */
    in->cc.conn_seq_base = s.conn->conn_seq;
    /* and the cloud's clock outlives a stop (devui_time_ms): the core reads its offset only after a CHALLENGE of its own */
    const uint64_t cloud_offset = s.conn->server_offset;
    int rc = devui_conn_init(s.conn, &in->hal, &in->cc, &in->ev);
    s.conn->server_offset = cloud_offset;
    if (rc != DEVUI_OK) {
        LOGE("a conexão não iniciou (%d)", rc);
        /* the manifest names another container: the hash of devui_bundle.h edited by hand (F2 T11.2) */
        return rc == DEVUI_ERR_MANIFEST ? ESP_ERR_INVALID_CRC : ESP_FAIL;
    }
    {
        devui_prefs_frame_t p; /* the preferences of the flash (P83): the TZ before any cloud */
        if (devui_conn_get_prefs(s.conn, &p)) {
            tz_apply(p.posix_tz);
        }
    }
    if (!s.scheduled) {
        if (!schedule_recurrent_function_us(poll, DEVUI_8266_POLL_US)) {
            return ESP_ERR_NO_MEM;
        }
        s.scheduled = true;
        s.first_reason = start_reason();
    } else {
        s.first_reason = DEVUI_START_DELIBERATE; /* a start after a stop */
    }
    s.reported_gen = s.opened_gen = s.gen;
    s.net_wait = s.ever_ready = s.close_pending = s.stop_asked = false; /* prefs_due stays: a stop may have come before prefs_turn */
    s.link_up = WiFi.status() == WL_CONNECTED;
    s.ping_interval_s = 30; /* the spec's default, until the HELLO_ACK says otherwise (F1 T2.4) */
    s.silence_ms = P_SILENCE_MS;
    s.status = DEVUI_STATUS_CONNECTING;
    s.running = true;
    if (s.contract != nullptr) {
        devui_conn_contract_attach(s.conn, s.contract); /* published before: the first HELLO announces it */
    }
    devui_conn_start(s.conn, s.first_reason);
    LOGI("device_id %s; conexão %u B, setor da flash 0x%06x", s.conn->device_id_b32, (unsigned)sizeof *s.conn,
         (unsigned)st_base);
    return ESP_OK;
}

devui_err_t devui_stop(void)
{
    if (!s.running || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s.in_poll) {
        /* from a callback: at the end of the SDK's turn, as the ESP32's queue does */
        s.stop_asked = true;
    } else {
        InCall busy;
        do_stop();
    }
    return ESP_OK;
}

void devui_on_message(void (*cb)(const devui_msg_t *m, void *ctx), void *ctx)
{
    devui_cb_put(&s_cbs, &s_on_msg, (devui_cb_fn_t)cb, ctx);
}

void devui_on_event(void (*cb)(const devui_event_t *ev, void *ctx), void *ctx)
{
    devui_cb_put(&s_cbs, &s_on_ev, (devui_cb_fn_t)cb, ctx);
}

devui_err_t devui_send(uint16_t session, const void *data, size_t len, uint32_t flags)
{
    if (session > DEVUI_SESSION_CLOUD_MAX || (data == nullptr && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s.status != DEVUI_STATUS_ONLINE) {
        return ESP_ERR_INVALID_STATE;
    }
    if (len > s.conn->cfg.max_tx_msg) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!app_room(len)) {
        return ESP_ERR_NO_MEM;
    }
    InCall busy;
    return map_send(devui_conn_send(s.conn, session, (uint8_t)(flags & (DEVUI_F_TEXT | DEVUI_F_STATE)),
                                    (const uint8_t *)data, len));
}

/* devui_reply and devui_reply_read_only: mark is 0 or DEVUI_F_READ_ONLY (P91) */
static devui_err_t reply_out(const devui_msg_t *req, const void *data, size_t len, uint8_t mark)
{
    if (req == nullptr || (req->flags & DEVUI_F_REQUEST) == 0 || (data == nullptr && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    /* the id is of the request's own connection: answered on another one, it would answer another request (F1 T3.5) */
    if (req->conn == 0 || req->conn != s.live_conn || s.status != DEVUI_STATUS_ONLINE) {
        return DEVUI_ERR_STALE_REQUEST;
    }
    if (len > s.conn->cfg.max_tx_msg) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!app_room(len)) {
        return ESP_ERR_NO_MEM;
    }
    InCall busy;
    return map_send(devui_conn_reply(s.conn, req->conn, req->session, req->id,
                                     (uint8_t)((req->flags & DEVUI_F_TEXT) | mark), (const uint8_t *)data, len));
}

devui_err_t devui_reply(const devui_msg_t *req, const void *data, size_t len)
{
    return reply_out(req, data, len, 0);
}

devui_err_t devui_reply_read_only(const devui_msg_t *req, const void *data, size_t len)
{
    return reply_out(req, data, len, DEVUI_F_READ_ONLY);
}

devui_err_t devui_session_info(uint16_t session, devui_session_info_t *out)
{
    if (out == nullptr || session == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    out->open = false;
    out->role = 0;
    out->kind = 0;
    for (size_t i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
        if (s.sessions[i].session == session) {
            out->open = true;
            out->role = s.sessions[i].role;
            out->kind = s.sessions[i].kind;
        }
    }
    return out->open ? ESP_OK : ESP_ERR_NOT_FOUND;
}

devui_status_t devui_status(void)
{
    return s.status;
}

devui_err_t devui_get_prefs(devui_prefs_t *out)
{
    devui_prefs_frame_t p;
    if (out == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s.conn == nullptr || !devui_conn_get_prefs(s.conn, &p)) {
        return ESP_ERR_NOT_FOUND;
    }
    prefs_to_app(out, &p);
    return ESP_OK;
}

devui_err_t devui_pair_begin(void)
{
    if (!s.running || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    InCall busy;
    int rc = devui_conn_pair_begin(s.conn);
    return rc == DEVUI_OK ? ESP_OK : rc == DEVUI_ERR_OWNED ? DEVUI_ERR_HAS_OWNER : ESP_ERR_INVALID_STATE;
}

devui_err_t devui_pair_confirm(void)
{
    if (!s.running || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    InCall busy;
    return devui_conn_pair_confirm(s.conn) > 0 ? ESP_OK : ESP_ERR_INVALID_STATE;
}

/* Spec §6.4: with the SDK running and online, UNPAIR goes to the cloud and the connection closes with 1000 (both sent
 * here, before this returns), and only then the SDK's data are erased; offline or stopped, at once, and the cloud is told
 * at the next connection. */
devui_err_t devui_factory_reset(void)
{
    devui_reset_t kind;
    if (from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s.in_poll || s.in_call) {
        return reset_ask(); /* inside a callback */
    }
    return factory_reset(0u, &kind);
}

devui_err_t devui_local(void)
{
    return ESP_ERR_NOT_SUPPORTED; /* the ESP8266 is out of the local mode (DP9 of the F3, spec §13g) */
}

devui_err_t devui_local_secret(char *out, size_t size)
{
    (void)out;
    (void)size;
    return ESP_ERR_NOT_SUPPORTED;
}

devui_err_t devui_local_secret_renew(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

/* A business event (F3 T2.1, spec §13c), the same core as the ESP32's: the device's clock goes with it only when it is
 * valid (at or above the floor); sent here, before this returns. */
devui_err_t devui_audit(const char *text)
{
    if (text == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t n = strnlen(text, DEVUI_AUDIT_MAX + 1u);
    if (!devui_audit_text_ok((const uint8_t *)text, n)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s.running || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    uint64_t device_ms = 0;
    if ((int64_t)tv.tv_sec >= s.clock_floor && tv.tv_sec > 0) {
        device_ms = (uint64_t)tv.tv_sec * 1000u + (uint64_t)(tv.tv_usec / 1000);
    }
    InCall busy;
    switch (devui_conn_audit(s.conn, text, n, device_ms)) {
    case DEVUI_OK: return ESP_OK;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_UNSUPPORTED: return ESP_ERR_NOT_SUPPORTED;
    case DEVUI_ERR_QUOTA: return DEVUI_ERR_OVER_QUOTA;
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    default: return ESP_ERR_INVALID_STATE;
    }
}

/* A notice or an alert to the phones (P96), the same core as the ESP32's; sent here, before this returns. */
devui_err_t devui_notify(const char *text, uint8_t kind, uint8_t level, const char *route)
{
    if (!s.running || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    InCall busy;
    switch (devui_conn_notify(s.conn, text, text != nullptr ? strnlen(text, DEVUI_NOTIFY_MAX + 1u) : 0u, kind, level, route,
                              route != nullptr ? strnlen(route, DEVUI_ROUTE_MAX + 1u) : 0u)) {
    case DEVUI_OK: return ESP_OK;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_UNSUPPORTED: return ESP_ERR_NOT_SUPPORTED;
    case DEVUI_ERR_QUOTA: return DEVUI_ERR_OVER_QUOTA;
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    default: return ESP_ERR_INVALID_STATE;
    }
}

/* The board's alarms on the phones (P96; devui_alarms.h), the same core as the ESP32's: a list on its way is in the heap,
 * asked for and told in loop(), and the core's stop ends it with its callback. */
namespace {
struct AlarmsRec {
    devui_conn_alarms_t a;
    bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx);
    void (*cb)(const devui_alarms_result_t *r, void *ctx);
    void *ctx;
};

bool alarms_one(void *ctx, uint16_t i, devui_conn_alarm_t *out)
{
    const AlarmsRec *rec = (const AlarmsRec *)ctx;
    devui_alarm_t one = {};
    if (!rec->alarm(i, &one, rec->ctx)) {
        return false;
    }
    out->id = one.id;
    out->text = one.text;
    out->note = one.note;
    out->route = one.route;
    out->at = one.at;
    out->hour = one.hour;
    out->minute = one.minute;
    out->days = one.days;
    return true;
}

void alarms_done(void *ctx, const devui_conn_alarms_result_t *c)
{
    AlarmsRec *rec = (AlarmsRec *)ctx;
    devui_alarms_result_t r = {};
    r.status = c->status;
    r.result = c->result;
    r.sent = c->sent;
    r.bad = c->bad;
    r.n = c->n;
    r.version = c->version;
    r.phones = c->phones;
    r.tag = c->tag;
    r.answer = c->answer;
    r.len = c->len;
    r.retry_after_ms = c->retry_after_ms;
    r.error_code = c->error_code;
    if (rec->cb != nullptr) {
        rec->cb(&r, rec->ctx);
    }
    free(rec); /* after the callback: the tag is in it */
}

devui_err_t alarms_go(bool get, uint16_t n, const char *tag, bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx),
                      void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx)
{
    if (!s.running || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    AlarmsRec *rec = (AlarmsRec *)calloc(1, sizeof *rec);
    if (rec == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    rec->a.alarm = alarms_one;
    rec->a.done = alarms_done;
    rec->a.ctx = rec;
    rec->alarm = alarm;
    rec->cb = cb;
    rec->ctx = ctx;
    int rc;
    {
        InCall busy;
        rc = get ? devui_conn_alarms_get(s.conn, &rec->a) : devui_conn_alarms_set(s.conn, &rec->a, n, tag);
    }
    if (rc != DEVUI_OK) {
        free(rec);
    }
    switch (rc) {
    case DEVUI_OK: return ESP_OK;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_UNSUPPORTED: return ESP_ERR_NOT_SUPPORTED;
    case DEVUI_ERR_DB_SLOTS: return DEVUI_ERR_DB_LIMIT;
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    default: return ESP_ERR_INVALID_STATE;
    }
}
} // namespace

devui_err_t devui_alarms_set(uint16_t n, const char *tag, bool (*alarm)(uint16_t i, devui_alarm_t *out, void *ctx),
                             void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx)
{
    return n > 0u && alarm == nullptr ? ESP_ERR_INVALID_ARG : alarms_go(false, n, tag, alarm, cb, ctx);
}

devui_err_t devui_alarms_get(void (*cb)(const devui_alarms_result_t *r, void *ctx), void *ctx)
{
    return alarms_go(true, 0, nullptr, nullptr, cb, ctx);
}

/* The vault mode (F3 T8.2, P79) is not on the ESP8266 (§12 of the proposal, DP9): the core builds without it (the
 * "8266" profile), and devui_start refuses devui_config_t.vault. */
devui_err_t devui_vault_psk_text(char *out, size_t size)
{
    if (out == nullptr || size < DEVUI_VAULT_PSK_TEXT_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }
    out[0] = '\0';
    return ESP_ERR_NOT_SUPPORTED;
}

devui_err_t devui_vault_reset(bool new_psk)
{
    (void)new_psk;
    return ESP_ERR_NOT_SUPPORTED;
}

devui_err_t devui_vault_enroll(bool open)
{
    (void)open;
    return ESP_ERR_NOT_SUPPORTED;
}

/* The firmware closes a session (F3 B18, decision B9 of 27/10), the same core as the ESP32's: sent here, before this
 * returns, behind what the transport holds; forgotten at once, with no event (the app asked). */
devui_err_t devui_session_close(uint16_t session, uint16_t reason)
{
    if (session == 0 || session > DEVUI_SESSION_CLOUD_MAX || (reason != 0 && (reason < 1000u || reason > 4999u))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s.running || s.status != DEVUI_STATUS_ONLINE || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    int rc;
    {
        InCall busy;
        rc = devui_conn_session_close(s.conn, session, reason);
    }
    switch (rc) {
    case DEVUI_OK: break;
    case DEVUI_ERR_NOT_OPEN: return ESP_ERR_NOT_FOUND;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    default: return ESP_ERR_INVALID_STATE; /* not ready, or the transport failed (the connection ends) */
    }
    for (size_t i = 0; i < DEVUI_RX_MAX_SESSIONS; i++) {
        if (s.sessions[i].session == session) {
            s.sessions[i].session = 0;
            s.sessions[i].role = 0;
            s.sessions[i].kind = 0;
        }
    }
    return ESP_OK;
}

/* A call of another device (F3 B18 stage 4, decision D6 of 27/10), the same core as the ESP32's: the CALL goes here,
 * before this returns, or waits in the core's queue behind what the app queued before it; the callback comes in
 * loop(). */
devui_err_t devui_call(const char *alias, const void *data, size_t len, uint32_t timeout_ms,
                       void (*cb)(const devui_call_result_t *r, void *ctx), void *ctx)
{
    size_t n = alias == nullptr ? 0u : strnlen(alias, DEVUI_CALL_ALIAS_MAX + 1u);
    if (!devui_call_alias_ok((const uint8_t *)alias, n) || (data == nullptr && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len > DEVUI_CALL_MAX_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (!s.running || s.status != DEVUI_STATUS_ONLINE || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    CallRec *rec = nullptr;
    for (size_t i = 0; i < DEVUI_CALL_MAX; i++) {
        if (!call_recs[i].used) {
            rec = &call_recs[i];
            break;
        }
    }
    if (rec == nullptr) {
        return ESP_ERR_NO_MEM; /* DEVUI_CALL_MAX wait: one's callback frees one */
    }
    rec->used = true;
    rec->cb = cb;
    rec->ctx = ctx;
    int rc;
    {
        InCall busy;
        rc = devui_conn_call(s.conn, alias, n, (const uint8_t *)data, len, timeout_ms, call_core_cb, rec);
    }
    if (rc != DEVUI_OK) {
        rec->used = false;
        rec->cb = nullptr;
        rec->ctx = nullptr;
    }
    switch (rc) {
    case DEVUI_OK: return ESP_OK;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_TOO_LARGE: return ESP_ERR_INVALID_SIZE;
    case DEVUI_ERR_CALLS:
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    case DEVUI_ERR_QUOTA: return DEVUI_ERR_OVER_QUOTA;
    default: return ESP_ERR_INVALID_STATE; /* not ready, or the transport failed (the connection ends) */
    }
}

/* The simple database (P82, spec §13k; T17.3), the same core as the ESP32's: the request goes here, before this
 * returns, or waits in the core's queue; the callback comes in loop(). */
static devui_err_t db_call(uint8_t scope, const char *op, const char *table, const char *id, const char *key,
                           const char *value, const char *more, void (*cb)(const devui_db_result_t *r, void *ctx),
                           void *ctx)
{
    devui_db_req_t q = {scope, op, table, id, key, value, more};
    int n = devui_db_compose(nullptr, 0, &q);
    if (n < 0) {
        return n == DEVUI_ERR_INVALID ? ESP_ERR_INVALID_ARG : ESP_ERR_INVALID_SIZE;
    }
    if (!s.running || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    DbRec *rec = (DbRec *)calloc(1, sizeof *rec);
    if (rec == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    rec->cb = cb;
    rec->ctx = ctx;
    db_link(rec);
    int rc;
    {
        InCall busy;
        rc = devui_conn_db(s.conn, &q, db_core_cb, rec);
    }
    if (rc != DEVUI_OK) {
        db_unlink(rec);
        free(rec);
    }
    switch (rc) {
    case DEVUI_OK: return ESP_OK;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_TOO_LARGE: return ESP_ERR_INVALID_SIZE;
    case DEVUI_ERR_DB_SLOTS: return DEVUI_ERR_DB_LIMIT;
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    case DEVUI_ERR: return ESP_FAIL;
    default: return ESP_ERR_INVALID_STATE; /* offline, no RNG for the op_id, or the transport failed */
    }
}

/* A request through the cloud (spec §13o): into the core here, in the app's context; the events come in loop(). */
devui_err_t devui_fetch(const devui_fetch_request_t *req, void (*cb)(const devui_fetch_event_t *e, void *ctx), void *ctx)
{
    if (req == nullptr || req->url == nullptr || req->n_headers > DEVUI_FETCH_HEADERS_N ||
        (req->n_headers > 0 && req->headers == nullptr)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s.running || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    devui_conn_fetch_header_t h[DEVUI_FETCH_HEADERS_N];
    for (uint8_t i = 0; i < req->n_headers; i++) {
        h[i].name = req->headers[i].name;
        h[i].value = req->headers[i].value;
    }
    devui_conn_fetch_req_t q = {};
    q.url = req->url;
    q.method = req->method;
    q.headers = req->n_headers > 0 ? h : nullptr;
    q.n_headers = req->n_headers;
    q.body = req->body;
    q.body_len = req->body_len;
    q.tag = req->tag;
    q.max = req->max;
    FetchRec *rec = (FetchRec *)calloc(1, sizeof *rec);
    if (rec == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    rec->cb = cb;
    rec->ctx = ctx;
    rec->next = fetch_recs;
    if (fetch_recs != nullptr) {
        fetch_recs->prev = rec;
    }
    fetch_recs = rec;
    int rc;
    {
        InCall busy;
        rc = devui_conn_fetch(s.conn, &q, fetch_core_cb, rec);
    }
    if (rc != DEVUI_OK) {
        fetch_unlink(rec);
        free(rec);
    }
    switch (rc) {
    case DEVUI_OK: return ESP_OK;
    case DEVUI_ERR_INVALID: return ESP_ERR_INVALID_ARG;
    case DEVUI_ERR_TOO_LARGE: return ESP_ERR_INVALID_SIZE;
    case DEVUI_ERR_UNSUPPORTED: return DEVUI_ERR_FETCH_OFF;
    case DEVUI_ERR_FETCH_SLOTS:
    case DEVUI_ERR_FETCH_BUCKET: return DEVUI_ERR_FETCH_LIMIT;
    case DEVUI_ERR_QUEUE_FULL: return ESP_ERR_NO_MEM;
    default: return ESP_ERR_INVALID_STATE;
    }
}

devui_err_t devui_fetch_get(const char *url, const uint8_t *tag, uint32_t max,
                            void (*cb)(const devui_fetch_event_t *e, void *ctx), void *ctx)
{
    devui_fetch_request_t q;
    memset(&q, 0, sizeof q);
    q.url = url;
    q.method = DEVUI_FETCH_GET;
    q.tag = tag;
    q.max = max;
    return devui_fetch(&q, cb, ctx);
}

devui_err_t devui_db_request(uint8_t scope, const char *op, const char *table, const char *query,
                             void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return db_call(scope, op, table, nullptr, nullptr, nullptr, query, cb, ctx);
}

devui_err_t devui_db_insert(uint8_t scope, const char *table, const char *record,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    if (record == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    return db_call(scope, "insert", table, nullptr, "record", record, nullptr, cb, ctx);
}

devui_err_t devui_db_update(uint8_t scope, const char *table, const char *id, const char *set,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    if (id == nullptr || set == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    return db_call(scope, "update", table, id, "set", set, nullptr, cb, ctx);
}

devui_err_t devui_db_delete(uint8_t scope, const char *table, const char *id,
                            void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    if (id == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    return db_call(scope, "delete", table, id, nullptr, nullptr, nullptr, cb, ctx);
}

devui_err_t devui_db_find(uint8_t scope, const char *table, const char *query,
                          void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return db_call(scope, "find", table, nullptr, nullptr, nullptr, query, cb, ctx);
}

devui_err_t devui_db_aggregate(uint8_t scope, const char *table, const char *query,
                               void (*cb)(const devui_db_result_t *r, void *ctx), void *ctx)
{
    return db_call(scope, "aggregate", table, nullptr, nullptr, nullptr, query, cb, ctx);
}

devui_err_t devui_db_queue(uint8_t where, uint16_t max_records, size_t max_bytes)
{
    if (where > DEVUI_DB_QUEUE_FLASH || (where != DEVUI_DB_QUEUE_OFF && (max_records == 0 || max_bytes < 64u))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (where == DEVUI_DB_QUEUE_FLASH) {
        return ESP_ERR_NOT_SUPPORTED; /* no NVS here: the RAM only (devui.h) */
    }
    if (!s.running || from_sys()) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t *buf = nullptr;
    if (where != DEVUI_DB_QUEUE_OFF) {
        buf = (uint8_t *)malloc(max_bytes);
        if (buf == nullptr) {
            return ESP_ERR_NO_MEM;
        }
    }
    InCall busy;
    if (devui_conn_db_queue(s.conn, nullptr) != DEVUI_OK) { /* off first: its records' callbacks, indisponivel */
        free(buf); /* from one of those callbacks: the old room is still in use */
        return ESP_ERR_INVALID_STATE;
    }
    free(dbq_buf);
    dbq_buf = nullptr;
    if (buf == nullptr) {
        return ESP_OK;
    }
    devui_db_queue_t q = {};
    q.buf = buf;
    q.size = max_bytes;
    q.max_records = max_records;
    if (devui_conn_db_queue(s.conn, &q) != DEVUI_OK) {
        free(buf);
        return ESP_ERR_INVALID_ARG;
    }
    dbq_buf = buf;
    return ESP_OK;
}

const char *devui_device_id(void)
{
    return s.conn != nullptr ? s.conn->device_id_b32 : "";
}

/* The cloud's time (contrato-1.md, P95): 0 before the first CHALLENGE of this boot */
int64_t devui_time_ms(void)
{
    return s.conn != nullptr && s.conn->server_offset != 0u ? (int64_t)(k_now(nullptr) + s.conn->server_offset) : 0;
}

} /* extern "C" */

/* --- the binary contract of the screen and the history (contrato-1.md, P95): devui_8266_contract.h ---------------------- */

extern "C" {

devui_err_t devui_publish(const devui_contract_t *c, const void *state)
{
    return Ct::publish(c, state);
}

devui_err_t devui_history_status(devui_history_status_t *out)
{
    return Ct::status(out);
}

devui_err_t devui_history_flush(uint32_t timeout_ms)
{
    return Ct::flush(timeout_ms);
}

devui_err_t devui_history_give(uint32_t id, const void *records, size_t len, size_t *used)
{
    return Ct::give(id, records, len, used);
}

} /* extern "C" */

/* --- a schema of format 2 (contrato-2.md; devui_thing.h): devui_8266_contract.h, Thing --------------------------------- */

extern "C" {

devui_err_t devui_arduino_start(const devui_config_t *cfg); /* DevUI.begin (DevUI.cpp): the serial and the pairing code there */

int devui_thing_begin(const devui_thing_contract_t *c, const struct devui_thing_options *o)
{
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
    const devui_config_t standard = DEVUI_CONFIG_DEFAULT();
#pragma GCC diagnostic pop
    return Th::begin(c, o, devui_arduino_start, standard);
}

void devui_thing_loop(const devui_thing_contract_t *c)
{
    (void)Th::loop(c);
}

void devui_thing_wait(const devui_thing_contract_t *c, uint32_t wait_ms)
{
    Th::wait(c, wait_ms);
}

bool devui_thing_emit(const devui_thing_contract_t *c, uint8_t action, const void *params)
{
    return Th::send(c, action, params);
}

bool devui_thing_done(const devui_thing_contract_t *c, uint8_t action, uint16_t answer, const void *returns)
{
    return Th::done(c, action, answer, returns);
}

uint32_t devui_thing_now_s(void)
{
    return static_cast<uint32_t>(k_now(nullptr) / 1000u);
}

} /* extern "C" */

/* A loss on purpose (examples/Contrato, `lose`): the next message of a contract with only what changed, no sample in it,
 * is taken from the core as sent and dropped, so the open pages find a number missing and ask for the whole state. The
 * way out is swapped for this one frame; the linker drops both from every sketch that does not call it. The id it took is
 * a hole the cloud allows (spec §3.3); in a DATA (a cloud with no PUBLISH) its few bytes of credit are gone until the next
 * connection. */
static int t_send_lose(void *ctx, const uint8_t *frame, size_t len)
{
    devui_hdr_t h;
    if (len > DEVUI_HDR_SIZE + 5u && devui_hdr_decode(frame, len, &h) &&
        (h.type == DEVUI_T_PUBLISH || (h.type == DEVUI_T_DATA && (h.flags & DEVUI_F_TEXT) == 0)) &&
        frame[DEVUI_HDR_SIZE] == (DEVUI_CONTRACT_MARKS | DEVUI_CONTRACT_M_SCREEN)) {
        s.conn->hal.transport.send = t_send;
        LOGW("teste: uma mensagem do contrato perdida de propósito (%u B)", (unsigned)(len - DEVUI_HDR_SIZE));
        return DEVUI_OK;
    }
    return t_send(ctx, frame, len);
}

extern "C" bool devui_8266_bench_lose(void)
{
    if (!s.running || s.contract == nullptr || from_sys()) {
        return false;
    }
    s.conn->hal.transport.send = t_send_lose;
    return true;
}

/* The test P-256 (devui_8266_bench_curve): the device's key signs a fixed digest and its public key checks the
 * signature, by the HAL's two functions, as the HELLO's signature and an owner's are. 0 when it verified; -1 with no
 * key yet (before devui_start); -2 when the signature was not made; -3 when it did not verify. With a connection up
 * and no room in the heap for the P-256's stack, the connection ends (stack_short) and this answers -2 or -3. */
extern "C" int devui_8266_bench_curve(void)
{
    uint8_t h[32], sig[64];
    if (!s.key_ready || from_sys()) {
        return -1;
    }
    InCall busy; /* as an app's call into the core: the SDK's turn waits */
    for (size_t i = 0; i < sizeof h; i++) {
        h[i] = (uint8_t)(0xA5u ^ i);
    }
    if (c_sign(nullptr, h, sig) != DEVUI_OK) {
        return -2;
    }
    return c_verify(nullptr, s.pub, h, sig) == DEVUI_OK ? 0 : -3;
}

/* The test Ed25519 (devui_8266_bench_ed25519): RFC 8032's first test vector (the empty message) through the
 * firmware's check of an OTA (c_ed25519). 0 when it verified. */
extern "C" int devui_8266_bench_ed25519(void)
{
    static const uint8_t PUB[32] PROGMEM = {0xd7, 0x5a, 0x98, 0x01, 0x82, 0xb1, 0x0a, 0xb7, 0xd5, 0x4b, 0xfe,
                                            0xd3, 0xc9, 0x64, 0x07, 0x3a, 0x0e, 0xe1, 0x72, 0xf3, 0xda, 0xa6,
                                            0x23, 0x25, 0xaf, 0x02, 0x1a, 0x68, 0xf7, 0x07, 0x51, 0x1a};
    static const uint8_t SIG[64] PROGMEM = {
        0xe5, 0x56, 0x43, 0x00, 0xc3, 0x60, 0xac, 0x72, 0x90, 0x86, 0xe2, 0xcc, 0x80, 0x6e, 0x82, 0x8a,
        0x84, 0x87, 0x7f, 0x1e, 0xb8, 0xe5, 0xd9, 0x74, 0xd8, 0x73, 0xe0, 0x65, 0x22, 0x49, 0x01, 0x55,
        0x5f, 0xb8, 0x82, 0x15, 0x90, 0xa3, 0x3b, 0xac, 0xc6, 0x1e, 0x39, 0x70, 0x1c, 0xf9, 0xb4, 0x6b,
        0xd2, 0x5b, 0xf5, 0xf0, 0x59, 0x5b, 0xbe, 0x24, 0x65, 0x51, 0x41, 0x43, 0x8e, 0x7a, 0x10, 0x0b};
    uint8_t pub[32], sig[64], msg[1] = {0};
    if (from_sys()) {
        return -1;
    }
    InCall busy;
    memcpy_P(pub, PUB, sizeof pub);
    memcpy_P(sig, SIG, sizeof sig);
    return c_ed25519(nullptr, pub, msg, 0, sig) == DEVUI_OK ? 0 : -1;
}

#endif /* ARDUINO_ARCH_ESP8266 */

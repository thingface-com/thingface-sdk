#ifndef DEVUI_CONFIG_H
#define DEVUI_CONFIG_H

/* The build's knobs of the core, read by its headers before their defaults: the sizes of the connection's buffers
 * (devui_conn.h), the sessions the receive engine tracks (devui_rx.h), the trust orders' handler, and how the core reads
 * its constant data. A build may set any of them with -D; without one, each keeps the SDK's default, and the core
 * compiles to the same code as before this header existed.
 *
 * The "8266" profile (DEVUI_PROFILE_8266; F2, decision of 18/10): the limits measured on an ESP8266 with ~50 KB of heap
 * (internal measurements, cuts c1 to c5), each a value the protocol already negotiates, so the
 * cloud needs nothing new. It is on by itself when the Arduino core of the ESP8266 builds the SDK (the Arduino IDE
 * passes no build flags); -DDEVUI_PROFILE_8266=0 turns it off, and each limit may still be set alone.
 *   DEVUI_CONN_TXBUF 1024      the largest frame the device sends (MAX_TX_FRAME capped to it; a bigger message goes
 *                              in pieces). The buffer where the core builds the HELLO, its signed transcript and the
 *                              control frames (DEVUI_CONN_CTLBUF, devui_conn.h) is as big, up to 1,536 B: a HELLO
 *                              whose transcript would not fit it is refused at the init, which says so (until the
 *                              memory's review of 26/11/2026 the transcript had a buffer of 512 B of its own,
 *                              DEVUI_CONN_SCRATCH, which a signed UI and a provisioning token together did not fit)
 *   DEVUI_CONN_TXQ 1024        the send queue: messages of up to 1,014 B (MAX_TX_MSG)
 *   DEVUI_CONN_CTLQ 160        the control frames the port refused with DEVUI_ERR_AGAIN, kept in order (devui_hal.h;
 *                              decision of 18/10, item 6): the ESP8266's port is the one that refuses them
 *   DEVUI_RX_MAX_SESSIONS 4    the sessions tracked; the port announces at most this many
 *   DEVUI_TRUST_ORDERS 0       no handler of trust orders: as a firmware without order keys (spec §13b.6)
 *   DEVUI_VAULT 0              no vault mode (F3 T8.2, P79: out of the ESP8266, DP9)
 *
 * Constants in the flash (DEVUI_PGM): on the ESP8266 a const lives in the DRAM unless it is placed in the flash, which
 * only reads in aligned words of 32 bits. With DEVUI_PGM 1 (on by itself with the ESP8266's Arduino core) the core's log
 * texts go to the flash (DEVUI_STR) and the core reads the app's bundle and manifest, which the packer puts in the
 * flash there (PROGMEM), through DEVUI_CONST_READ; the port's log reads the texts it gets with the same care. */

#if !defined(DEVUI_PROFILE_8266) && defined(ARDUINO_ARCH_ESP8266)
#define DEVUI_PROFILE_8266 1
#endif

#if defined(DEVUI_PROFILE_8266) && DEVUI_PROFILE_8266
#ifndef DEVUI_CONN_TXBUF
#define DEVUI_CONN_TXBUF 1024u
#endif
#ifndef DEVUI_CONN_TXQ
#define DEVUI_CONN_TXQ 1024u
#endif
#ifndef DEVUI_CONN_CTLQ
#define DEVUI_CONN_CTLQ 160u
#endif
#ifndef DEVUI_RX_MAX_SESSIONS
#define DEVUI_RX_MAX_SESSIONS 4u
#endif
#ifndef DEVUI_TRUST_ORDERS
#define DEVUI_TRUST_ORDERS 0
#endif
#ifndef DEVUI_VAULT
#define DEVUI_VAULT 0
#endif
#endif

/* The ESP-IDF port (the ESP-IDF component, the Arduino package of the ESP32 family and the Rust binding over it)
 * announces 4 sessions in the HELLO (DEVUI_ESP_SESSIONS, devui_esp.c), so the core tracks 4 there, not the 16 of its
 * default: 744 B less in devui_conn_t and ~1 KB more of heap free online (measured on 27/11/2026 on the ESP32 without
 * PSRAM). Every translation unit of those builds sees ESP_PLATFORM, so the structs are the same in all of them. */
#if !defined(DEVUI_RX_MAX_SESSIONS) && defined(ESP_PLATFORM)
#define DEVUI_RX_MAX_SESSIONS 4u
#endif

/* The send queue of the ESP-IDF component's Kconfig (CONFIG_DEVUI_TX_QUEUE, 4096 by default), read here from the
 * sdkconfig so every translation unit that includes the core's headers (the port's, devui_ota's, devui_improv's) sees
 * the same devui_conn_t; a -DDEVUI_CONN_TXQ of the build still wins. The Arduino package has no such option in its
 * sdkconfig and keeps the default, or the build's -D. */
#if !defined(DEVUI_CONN_TXQ) && defined(ESP_PLATFORM)
#include "sdkconfig.h"
#ifdef CONFIG_DEVUI_TX_QUEUE
#define DEVUI_CONN_TXQ (CONFIG_DEVUI_TX_QUEUE + 0u)
#endif
#endif

/* The Arduino package for the ESP32 family builds the port without CONFIG_DEVUI_VAULT (its vault calls answer
 * ESP_ERR_NOT_SUPPORTED, docs/arduino.md): the core leaves the vault out too, as the ESP-IDF component does by default,
 * and devui_conn_t loses its ~2.5 KB (measured on 11/11/2026 on the ESP32 without PSRAM: 2,568 B of heap). Every
 * translation unit of the package sees the same ARDUINO_ARCH_ESP32, so the struct is the same in all of them. */
#if !defined(DEVUI_VAULT) && defined(ARDUINO_ARCH_ESP32) && !defined(CONFIG_DEVUI_VAULT)
#define DEVUI_VAULT 0
#endif

/* The vault mode (F3 T8.2, P79, spec §13i; devui_vault.h): end-to-end encryption of the browser sessions. 1 builds it
 * in (devui_conn_config_t.vault turns it on, with a HAL that has x25519 and aead); 0 leaves it out, with its RAM in
 * devui_conn_t (~2.4 KB with 16 sessions) and its code. The ESP-IDF component sets it from CONFIG_DEVUI_VAULT (off by
 * default); the "8266" profile has it off. */
#ifndef DEVUI_VAULT
#define DEVUI_VAULT 1
#endif

#if !defined(DEVUI_PGM) && defined(ARDUINO_ARCH_ESP8266)
#define DEVUI_PGM 1
#endif

#if defined(DEVUI_PGM) && DEVUI_PGM
#include <pgmspace.h> /* the ESP8266 core's: PSTR, memcpy_P, strlen_P */
/* A log text of the core, in the flash; the port's log reads it with the _P functions (they read the DRAM too). */
#define DEVUI_STR(s) PSTR(s)
#define DEVUI_STR_LEN(s) strlen_P(s)
#define DEVUI_STR_COPY(dst, src, n) memcpy_P((dst), (src), (n))
/* n bytes of the app's bundle or manifest, which may be in the flash */
#define DEVUI_CONST_READ(dst, src, n) memcpy_P((dst), (src), (n))
/* A table of the core's own, in the flash too: the core reads it an element at a time, through DEVUI_CONST_READ (the
 * TLVs' size rules, 420 B that sat in the DRAM until the memory's review of 26/11/2026) */
#ifdef PROGMEM
#define DEVUI_RODATA PROGMEM
#else
#define DEVUI_RODATA
#endif
#else
#define DEVUI_STR(s) (s)
#define DEVUI_STR_LEN(s) strlen(s)
#define DEVUI_STR_COPY(dst, src, n) memcpy((dst), (src), (n))
#define DEVUI_CONST_READ(dst, src, n) memcpy((dst), (src), (n))
#define DEVUI_RODATA
#endif

#endif /* DEVUI_CONFIG_H */

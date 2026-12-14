/* The decisions and the parsing of Improv in the example, with no ESP-IDF header, so the PC tests them
 * (tests/test_improv.c): the data of "send Wi-Fi settings" (both transports), the BLE's RPC packet (its reassembly from
 * the writes and its checksum), whether the pairing code is given, when a result gets its redirect URL, whether the
 * BLE takes a Wi-Fi, and whether the BLE stays on. improv_core.c and improv_ble.c apply them. */
#ifndef IMPROV_PROTO_H
#define IMPROV_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The data of "send Wi-Fi settings": SSID length, SSID, password length, password. The SSID (up to 32 B, no NUL: an
 * SSID is not a C string) goes to ssid[32] with the rest zeroed, the password (up to 63 B) to password[64] with a NUL
 * after it. false (nothing written) when a length passes the data or its field. */
bool improv_wifi_parse(const uint8_t *d, size_t len, uint8_t ssid[32], size_t *ssid_len, uint8_t password[64]);

/* The BLE's RPC packet: command | length | data | checksum (the sum of every byte before it), at most 258 B. */
#define IMPROV_BLE_PACKET_MAX (2u + 255u + 1u)
typedef struct {
    uint8_t p[IMPROV_BLE_PACKET_MAX];
    size_t n;
} improv_ble_rx_t;
/* One byte of a write to the RPC characteristic: the packet's length once it is whole (it is in r->p, and the next
 * byte starts another), else 0. */
size_t improv_ble_rx_byte(improv_ble_rx_t *r, uint8_t b);
/* A whole packet's length and checksum. */
bool improv_ble_rpc_valid(const uint8_t *p, size_t n);

/* Whether the pairing code is given (the BLE's characteristic): no owner, online, the SDK said the cloud has the
 * current code (DEVUI_EV_PAIR_CODE_ACCEPTED, on this connection), and it has time left. Until 25/10 it was a wait of
 * 2 s after the code's event (F2 ble-pos). The ticks wrap (after ~49 days at 1 kHz): the signed difference says it.
 * `accepted` is devui_pair_code_trusted's answer. */
bool improv_code_given(bool owned, bool online, bool accepted, uint32_t now, uint32_t code_end);

/* Whether the example takes the current code as one the cloud has (the BLE's characteristic and the URL online) is the
 * SDK's rule for its own contract line, devui_pair_code_trusted (core/include/devui/devui_conn.h; F2, answers 47 to 49
 * of 25/10): its DEVUI_EV_PAIR_CODE_ACCEPTED on this connection (the cloud's CODE_ACK, spec §6.4, P63); or, while no
 * CODE_ACK came in this boot (a cloud before P63, which never sends one: the characteristic would stay empty for good),
 * DEVUI_PAIR_NO_ACK_WAIT_MS (5 s) online with the code, since the later of the ONLINE and the code's event. Once a
 * CODE_ACK came, this cloud sends them, and a code it does not confirm (one it did not keep) is never given. */

/* When a result that waits for the redirect URL gets it (improv_core_url_poll). */
#define IMPROV_URL_WAIT_MS 10000    /* from the result's start: past this, the URL of the code there is, or a code now */
#define IMPROV_ONLINE_GRACE_MS 2000 /* online with no code this long after the ONLINE: none comes (an owner, no base) */
#define IMPROV_CODE_WAIT_MS 1000    /* a code asked for here (offline): its event */
#define IMPROV_ACCEPT_WAIT_MS 5000  /* online past IMPROV_URL_WAIT_MS with a code not yet accepted: its acceptance (the
                                     * cloud's CODE_ACK) comes right after the send at the ONLINE; a 4429 makes it wait
                                     * for the resend (up to a minute), and a cloud without CODE_ACK never sends it: the
                                     * URL goes then without it */
typedef struct {
    bool online;               /* between DEVUI_EV_ONLINE and DEVUI_EV_OFFLINE */
    bool has_code;             /* a DEVUI_EV_PAIR_CODE came (and no owner since) */
    bool accepted;             /* DEVUI_EV_PAIR_CODE_ACCEPTED for the current code, on this connection */
    bool asked_here;           /* a code was asked for here (offline) */
    uint32_t since_online_ms;  /* since the last ONLINE */
    uint32_t since_pending_ms; /* since the result started waiting, or since the code was asked for here */
} improv_url_in_t;
typedef enum {
    IMPROV_URL_WAIT,   /* not yet */
    IMPROV_URL_ANSWER, /* the URL of the current code, or an empty list without one (or without a base) */
    IMPROV_URL_ASK,    /* offline with no code: ask the SDK for one now (spec §6.4), then wait for its event */
} improv_url_step_t;
/* Online, the URL goes once the cloud has the code (the event), so a link handed out pairs at once; with no code
 * IMPROV_ONLINE_GRACE_MS after the ONLINE, none is coming. Past IMPROV_URL_WAIT_MS: the code there is, even one the cloud
 * has not confirmed (offline, a network with no internet, accepted on 25/10; online, IMPROV_ACCEPT_WAIT_MS after the
 * ONLINE; the SDK keeps sending it, and one handed out offline stays valid at the connection, core/src/devui_conn.c),
 * or, offline with none, one is asked for here. */
improv_url_step_t improv_url_step(const improv_url_in_t *in);

/* The owner as the example knows it: unknown from the boot until the SDK tells (devui_pair_begin, a code, PAIRED,
 * UNPAIRED). */
typedef enum { IMPROV_OWNER_UNKNOWN, IMPROV_OWNER_NONE, IMPROV_OWNER_OWNED } improv_owner_t;
typedef enum {
    IMPROV_AUTH_ALLOW,  /* the Wi-Fi is taken */
    IMPROV_AUTH_REFUSE, /* "not authorized" */
    IMPROV_AUTH_ASK,    /* ask the SDK first (devui_pair_begin knows the owner from the NVS), then decide again */
} improv_auth_t;
/* Whether the BLE takes a Wi-Fi (decision 28 of 25/10): in the window after the boot (powering the board is the
 * physical proof), yes, with or without an owner, connected or not; after it, only with no owner; with an owner, no
 * (the BLE is off by then anyway); with the owner still unknown, ask. Until 25/10 a board with an owner took a Wi-Fi
 * whenever it had none, so a deauthentication opened it to anyone in range (the window closes that). */
improv_auth_t improv_ble_wifi_auth(bool in_window, improv_owner_t owner);

typedef enum {
    IMPROV_BLE_KEEP, /* the BLE stays on */
    IMPROV_BLE_OFF,  /* off for good, until the next boot: the stack's heap goes back */
    IMPROV_BLE_ASK,  /* ask the SDK for the owner first (devui_pair_begin), then decide again */
} improv_ble_fate_t;
/* Whether the BLE stays on (decision 28 of 25/10): in the window after the boot, yes; after it, only with no owner. A
 * board paired with the BLE on turns it off as soon as it has an owner and the window is over. */
improv_ble_fate_t improv_ble_fate(bool in_window, improv_owner_t owner);

/* Why a result goes with no redirect URL, for the board's log line, which the install page reads (tools/web-install,
 * explainNoUrl): an owner (no code is ever given), no code (the SDK gave none), or a code with no base from the cloud
 * (a board that never reached it, so the firmware cannot build a link). Until 30/10 one line named the three, and the
 * page took every board with an owner for one with no base. */
typedef enum {
    IMPROV_NO_URL_OWNED,
    IMPROV_NO_URL_NO_CODE,
    IMPROV_NO_URL_NO_BASE,
} improv_no_url_t;
improv_no_url_t improv_no_url(improv_owner_t owner, bool has_code);
/* The reason as the log says it, after "URL de redirecionamento: nenhuma ". */
const char *improv_no_url_text(improv_no_url_t why);

#endif /* IMPROV_PROTO_H */

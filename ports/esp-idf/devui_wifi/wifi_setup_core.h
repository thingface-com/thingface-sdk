/* The pure part of devui_wifi (proposal 2026-12-17-wifi-pelo-celular of the hub): no ESP-IDF header, so the same file
 * runs on the board, in the Arduino package and in tests/test_wifi_setup.c on the PC. The board's own network (its
 * name, its password, the Wi-Fi QR's text), the DNS answer that sends every name to the board, the route of each
 * request, the page's JSON, the form the page posts, the reason a join failed and the times of the setup (when the
 * board's network opens, when the old network is tried, when the page says "Pronto"). */
#ifndef WIFI_SETUP_CORE_H
#define WIFI_SETUP_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- the board's network ---- */

/* the password of the board's network: characters of an alphabet with no look-alikes (no 0/O, 1/I/L), ~4.95 bits
 * each: 8 (~39 bits) for one drawn at each opening and shown on a screen, 12 (~59 bits) for the fixed one of a label,
 * which lives as long as the board and may be read by anyone who once saw the label */
#define WS_PASS_LEN 8
#define WS_PASS_FIXED_LEN 12
#define WS_PASS_MAX WS_PASS_FIXED_LEN
/* lowercase, easier to type on a phone; no 0 1 i l o */
#define WS_PASS_ALPHABET "23456789abcdefghjkmnpqrstuvwxyz"
/* the alphabet before 1.18.1: a fixed password kept in the NVS then stays valid (a label printed with it) */
#define WS_PASS_ALPHABET_OLD "23456789ABCDEFGHJKMNPQRSTUVWXYZ"
/* the name: the app's prefix, a dash and 4 characters. With the fixed password, the end of the AP's MAC in hex, always
 * the same; with a password drawn at each opening, 4 drawn too (WS_NAME_ALPHABET): a phone that once read the QR of a
 * network keeps its password by the name, and the camera of an Android (Xiaomi, 18/12) gave the old one to a new QR of
 * the same name, even after the network was forgotten in the settings */
#define WS_SSID_MAX 32
#define WS_NAME_ALPHABET WS_PASS_ALPHABET_OLD

/* Fills `out` (`len` + 1 bytes, `len` up to WS_PASS_MAX) with a password, drawing bytes from `fill` (the hardware's
 * random source on the board) and keeping only those below 248, so each character is unbiased (31 symbols). */
void ws_password(char *out, size_t len, void (*fill)(uint8_t *buf, size_t n, void *ctx), void *ctx);
/* Whether `p` is a password of `len` characters ws_password could give, or gave before 1.18.1 (the uppercase
 * alphabet; a stored one is checked before use). */
bool ws_password_valid(const char *p, size_t len);
/* The name of the board's network into `out` (WS_SSID_MAX + 1 bytes): `prefix` (cut at a whole UTF-8 character to
 * leave room), "-", and mac[4], mac[5] in upper hex. An empty or NULL prefix gives "ThingFace". */
void ws_ssid(char *out, const char *prefix, const uint8_t mac[6]);
/* The same with 4 characters of WS_NAME_ALPHABET drawn from `fill` (unbiased, as ws_password) in place of the MAC. */
void ws_ssid_drawn(char *out, const char *prefix, void (*fill)(uint8_t *buf, size_t n, void *ctx), void *ctx);
/* The text of the Wi-Fi QR (WIFI:T:WPA;S:<ssid>;P:<pass>;;), with \ ; , : " escaped by a backslash in both. Returns
 * its length, or 0 when it does not fit in `n` (with the NUL). */
size_t ws_wifi_qr_text(char *out, size_t n, const char *ssid, const char *pass);

/* ---- DNS: every name is the board ---- */

#define WS_DNS_MAX 512 /* a DNS message over UDP */

/* The answer to the query `q` (`qn` bytes) into `out` (`cap` bytes): one question, class IN; type A gets one answer,
 * `ip`, TTL 60 s; any other type gets none (NOERROR, so a phone asking AAAA falls back to A). Returns the answer's
 * length, or 0 to drop the packet (a malformed query, an answer, more than one question, a compressed or too long
 * name, an `out` too small). */
size_t ws_dns_answer(const uint8_t *q, size_t qn, uint8_t *out, size_t cap, const uint8_t ip[4]);

/* ---- HTTP: the route of a request on the board's network ---- */

typedef enum {
    WS_ROUTE_PAGE,     /* GET / on the board's address: the page */
    WS_ROUTE_NETWORKS, /* GET /api/redes: the scan */
    WS_ROUTE_SCAN,     /* POST /api/atualizar: a new scan */
    WS_ROUTE_JOIN,     /* POST /api/conectar: the network chosen */
    WS_ROUTE_STATE,    /* GET /api/estado: the page asks every second */
    WS_ROUTE_REDIRECT, /* anything else, any host (the phones' connectivity checks too): 302 to the page */
} ws_route_t;

/* The route of `method` and `path` (the query string is ignored) sent with `host` (the Host header, port allowed;
 * NULL or empty when there was none). The page and its API answer only on the board's address `self` (as text,
 * "192.168.4.1"); every other host, path or method is sent to the page, which is what makes the phone open it. */
ws_route_t ws_route(const char *method, const char *path, const char *host, const char *self);

/* ---- the scan, as JSON for the page ---- */

typedef struct {
    uint8_t ssid[33]; /* as the radio gives it: up to 32 bytes, NUL-terminated (a hidden network has none) */
    int8_t rssi;
    bool secured;     /* WPA/WPA2/WPA3 personal (or WEP): asks for a password */
    bool enterprise;  /* WPA2/WPA3-Enterprise: listed, never chosen */
} ws_net_t;

/* The signal of `rssi` in four steps, as the page draws it: 4 from -55 dBm, 3 from -67, 2 from -75, else 1. */
int ws_signal(int rssi);

/* Sorts `nets` (strongest first), drops the hidden ones and the repeats of a name (the strongest stays), and writes
 * {"redes":[{"s":"name","n":4,"p":1,"e":0},...]} into `out`: "s" the name in JSON (a name that is not UTF-8 goes as
 * "x", its bytes in hex, which the page sends back the same way), "n" the signal, "p" a password asked, "e"
 * enterprise. Up to `max` networks, and only those that fit in `n`: names made of quotes or control characters (any
 * neighbour may beacon them) cut the list short, never empty it. Returns the length, or 0 when even the empty list does
 * not fit. `nets` is reordered. */
size_t ws_networks_json(char *out, size_t n, ws_net_t *nets, size_t count, size_t max);

/* ---- the network the page posts (application/x-www-form-urlencoded) ---- */

/* The form `body` (`len` bytes): s=<name> or x=<name in hex>, and p=<password>, percent-encoded. The name 1 to 32
 * bytes; the password empty (an open network), 8 to 63 characters or 64 hex digits (WPA). `ssid` gets 33 bytes and
 * `pass` 65, both NUL-terminated; `ssid_len` the name's bytes. Returns false on anything else (the page says the
 * form was refused). */
bool ws_parse_join(const char *body, size_t len, uint8_t ssid[33], size_t *ssid_len, char pass[65]);

/* The same rules for a network given by other means than the page (devui_wifi_setup_join: a serial console, a test
 * rig): `ssid` 1 to 32 bytes with no NUL inside, `pass` (NUL-terminated) empty, 8 to 63 printable ASCII characters
 * or 64 hex digits. */
bool ws_join_ok(const uint8_t *ssid, size_t ssid_len, const char *pass);

/* ---- the page's state ---- */

typedef enum {
    WS_STATE_IDLE,           /* nothing chosen yet */
    WS_STATE_TRYING,         /* joining the network chosen */
    WS_STATE_WRONG_PASSWORD, /* the network refused the password */
    WS_STATE_NO_ANSWER,      /* the network did not answer in time */
    WS_STATE_NO_INTERNET,    /* joined, but the cloud did not answer in time */
    WS_STATE_DONE,           /* joined and the cloud answered */
    WS_STATE_HANDOFF,        /* joined, and the board's network closes before the cloud: no memory for both */
} ws_state_t;

/* The version of the board's local Wi-Fi API (`/api/redes`, `/api/conectar`, `/api/estado`), said in the state as
 * `"v"`. The API became a contract when the ThingFace app started to talk to it in the page's place (the hub's
 * docs/protocol/wifi-local-1.md; the app of one version meets firmwares of many): a field is only ever added, and
 * what would break a client raises this number. A state without `"v"` (SDK 1.18.0 to 1.24.x) reads as version 0, with
 * the same fields. */
#define WS_API_VERSION 1

/* {"produto":"...","ap":"Horas-3F2A","estado":"tentando","rede":"name","passo":2,"par":"https://..."} into `out`: the
 * product's name and the board's network (for the page's header and footer; NULL leaves them out), the state's word
 * (ocioso, tentando, senha, sem_resposta, sem_internet, pronto, na_rede), the network's name (JSON, or "rx" in hex as in
 * ws_networks_json), the step of "Conectando" (1 password received, 2 joining, 3 connecting to the cloud) and the
 * pairing link when there is one (NULL or empty: none). Returns the length, or 0 when `n` is too small. */
size_t ws_state_json(char *out, size_t n, const char *product, const char *ap, ws_state_t st, const uint8_t *ssid,
                     size_t ssid_len, int passo, const char *pair_url);

/* ---- why a join failed ---- */

/* The reasons of ESP-IDF's wifi_event_sta_disconnected_t (esp_wifi_types.h; devui_wifi.c checks they are the same) */
#define WS_REASON_MIC_FAILURE 14
#define WS_REASON_4WAY_HANDSHAKE_TIMEOUT 15
#define WS_REASON_802_1X_AUTH_FAILED 23
#define WS_REASON_BEACON_TIMEOUT 200
#define WS_REASON_NO_AP_FOUND 201
#define WS_REASON_AUTH_FAIL 202
#define WS_REASON_ASSOC_FAIL 203
#define WS_REASON_HANDSHAKE_TIMEOUT 204
#define WS_REASON_CONNECTION_FAIL 205
#define WS_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY 210
#define WS_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD 211
#define WS_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD 212

/* A disconnection while joining: WS_STATE_WRONG_PASSWORD for the reasons of a refused key, WS_STATE_NO_ANSWER for a
 * network not found, WS_STATE_TRYING for the rest (the radio tries again until the join's time is up). */
ws_state_t ws_join_failure(int reason);

/* The refusals of the key in a row that make "senha errada": a 4-way handshake that timed out is also what the board's
 * own network does to a right password (the radio serves the board's network on its channel while the home network
 * waits on another: seen on a CYD, 18/12/2026, with the right password called wrong after 14 s), so one alone proves
 * nothing. The radio tries again in a second; a wrong password refuses every time. */
#define WS_JOIN_KEY_TRIES 2

/* What a disconnection while joining says, given `key_refusals` refusals of the key before it in this test: the state
 * the page shows (WS_STATE_TRYING: try again), and the count to keep in *key_refusals. */
ws_state_t ws_join_verdict(int reason, int *key_refusals);

/* ---- the memory for the cloud (decision of 18/12/2026) ---- */

/* With the board's network up (the access point, the page's server, the DNS: ~30 KB of 8-bit RAM on an ESP32), the
 * cloud's first TLS may not fit: measured on a CYD with LVGL (tools/placa-com-tela, 18/12/2026), the handshake took
 * 51 to 66 KB of what was free at the IP, and with less the mbedTLS failed (-0x2700, -0x7F00) and the page said
 * "sem conexão" of a network that worked. When the 8-bit RAM free at the IP is below `need`, or its largest block below
 * `block`, the board's network closes first (WS_STATE_HANDOFF). */
#define WS_CLOUD_ROOM_STATIC (72u * 1024u) /* the core's TLS with fixed buffers (two of ~16.7 KB, the Arduino core 3.3) */
#define WS_CLOUD_BLOCK_STATIC (17u * 1024u)
#define WS_CLOUD_ROOM_DYNAMIC (36u * 1024u) /* CONFIG_MBEDTLS_DYNAMIC_BUFFER (docs/esp32-sem-psram.md) */
#define WS_CLOUD_BLOCK_DYNAMIC (8u * 1024u)
/* the board's network closes WS_HANDOFF_READ_MS after the page read "na_rede", or WS_HANDOFF_MAX_MS after it began if
 * the page never did (the phone loses the board's network for a few seconds while the board joins the network chosen:
 * the board's network moves to that channel; seen on 18/12/2026 with a fixed 3 s, the page missed it), or at once with
 * no phone on it */
#define WS_HANDOFF_READ_MS 1000u
#define WS_HANDOFF_MAX_MS 10000u

/* Whether the cloud's TLS fits beside the board's network. */
bool ws_cloud_fits(size_t free8, size_t largest8, size_t need, size_t block);

/* ---- the times of the setup (decisions D5, D9 and §3.4 of the proposal) ---- */

#define WS_OPEN_AFTER_MS (120u * 1000u)  /* the stored network away this long: the board's network opens */
#define WS_RETRY_EVERY_MS (60u * 1000u)  /* with the board's network open, the old network tried this often */
#define WS_JOIN_TIMEOUT_MS (30u * 1000u) /* the network chosen must give an IP in this time */
/* then the cloud must answer in this time (decision D3): 90 s, since on a board with little heap the first TLS
 * handshake may fail with the board's network still up and the next one, after the SDK's backoff, connect (the CYD of
 * the hour counter, 18/12/2026: 37 KB at the lowest) */
#define WS_CLOUD_TIMEOUT_MS (90u * 1000u)
#define WS_CLOSE_AFTER_MS (10u * 1000u)  /* "Pronto" shown this long before the board's network closes */

/* Whether the board's network should open now: no network stored, or the stored one away (no IP) since `down_since`
 * for `after` ms (0: WS_OPEN_AFTER_MS). Times in ms of a monotonic clock (wrap-safe). */
bool ws_should_open(bool has_stored, bool sta_up, uint32_t down_since, uint32_t now, uint32_t after);
/* With the board's network open for lack of the old one, whether to try the old one now: WS_RETRY_EVERY_MS after the
 * last try, and never while a phone is on the board's network (`phones` > 0) or a join chosen by the page runs. */
bool ws_retry_due(uint32_t last_try, uint32_t now, int phones, bool joining);

#ifdef __cplusplus
}
#endif

#endif /* WIFI_SETUP_CORE_H */

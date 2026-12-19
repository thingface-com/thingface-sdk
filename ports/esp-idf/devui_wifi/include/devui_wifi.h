/* devui_wifi: the board's Wi-Fi set up from a phone, with no cable, no computer and no app (proposal
 * 2026-12-17-wifi-pelo-celular of the hub). An optional component beside devui: an app that does not call it links
 * none of it (0 B of flash and RAM, docs/wifi-pelo-celular.md).
 *
 * With no network stored, or with the stored one away for 2 minutes, the board opens a network of its own (WPA2, a
 * password the app shows: DEVUI_WIFI_SETUP_OPEN carries the text of a Wi-Fi QR). A phone that joins it opens the
 * board's page by itself (a captive portal): the list of networks the board sees, the password, the test on the spot,
 * and "Pronto" once the board reached the cloud. The board's network then closes, and everything it used (the access
 * point, the page's server, the DNS, the buffers) is freed. With the module on, the SDK runs the station's connection
 * (decision D2): the app does not call esp_wifi_connect (on Arduino, WiFi.begin).
 *
 * Use, after esp_netif_init, the default event loop and esp_wifi_init (the Wi-Fi not started yet):
 *
 *     static void on_setup(const devui_wifi_setup_event_t *ev, void *ctx) {
 *         if (ev->kind == DEVUI_WIFI_SETUP_OPEN) show_qr(ev->qr_text);   // and ev->ap_ssid, ev->ap_pass in text
 *     }
 *     devui_wifi_setup_config_t w = DEVUI_WIFI_SETUP_DEFAULT("Contador de horas", "Horas", on_setup, NULL);
 *     ESP_ERROR_CHECK(devui_wifi_setup_start(&w));
 *     ...
 *     static void on_event(const devui_event_t *ev, void *arg) { devui_wifi_setup_on_event(ev); ... }
 *
 * The callback runs in the module's task (a 4096-byte stack, CONFIG_DEVUI_WIFI_TASK_STACK) or in the esp_timer task:
 * short, no blocking call. The event's strings are valid only during the callback: copy what you keep. */
#ifndef DEVUI_WIFI_H
#define DEVUI_WIFI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "devui.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* the bytes of a buffer for the board's network password (the fixed one of a label has 12 characters, one drawn at
 * each opening 8), with its NUL */
#define DEVUI_WIFI_PASS_BUF 13

typedef enum {
    DEVUI_WIFI_SETUP_OPEN,           /* the board's network is up: ap_ssid, ap_pass and qr_text (show the QR) */
    DEVUI_WIFI_SETUP_PHONE,          /* a phone joined the board's network: phones is how many are on it */
    DEVUI_WIFI_SETUP_TRYING,         /* the board tries the network the page chose: ssid */
    DEVUI_WIFI_SETUP_WRONG_PASSWORD, /* that network refused the password: ssid */
    DEVUI_WIFI_SETUP_NO_ANSWER,      /* that network did not answer in 30 s: ssid */
    DEVUI_WIFI_SETUP_NO_INTERNET,    /* joined, but the cloud did not answer in 90 s (kept: the board goes on trying,
                                      * and JOINED follows when it does) */
    DEVUI_WIFI_SETUP_JOINED,         /* joined and the cloud answered: the board's network closes in 10 s (or closed
                                      * already: see CONNECTED) */
    DEVUI_WIFI_SETUP_CLOSED,         /* the board's network is down (joined, the old network came back, or stopped) */
    DEVUI_WIFI_SETUP_CONNECTED,      /* the network chosen gave an IP: ssid; it is the stored network from now on, and
                                      * the board reaches the cloud (JOINED or NO_INTERNET follows; the page shows
                                      * "Conectando ao ThingFace"). With too little memory for the cloud's TLS beside
                                      * the board's network (cloud_room), the page says the board is on the network,
                                      * the board's network closes (CLOSED) and JOINED or NO_INTERNET comes after it;
                                      * on NO_INTERNET the board's network opens again (OPEN, a new password). Last in
                                      * the list, so the values above stay what they were */
} devui_wifi_setup_kind_t;

typedef struct {
    devui_wifi_setup_kind_t kind;
    const char *ap_ssid; /* the board's network (OPEN, and every event while it is up) */
    const char *ap_pass; /* its password (OPEN only; never logged by the SDK) */
    const char *qr_text; /* WIFI:T:WPA;S:<ap_ssid>;P:<ap_pass>;; with the format's escapes (OPEN only) */
    const char *ssid;    /* the network chosen on the page (TRYING to JOINED, and CONNECTED), as text; NULL otherwise */
    int phones;          /* phones on the board's network */
} devui_wifi_setup_event_t;

typedef void (*devui_wifi_setup_cb_t)(const devui_wifi_setup_event_t *ev, void *ctx);

typedef enum {
    DEVUI_WIFI_PASS_EACH_OPEN = 0, /* a new password of 8 characters each time the board's network opens: for a
                                    * product with a screen */
    DEVUI_WIFI_PASS_FIXED,         /* one password of 12 characters for the board's life (drawn once, kept in the NVS,
                                    * gone with devui_wifi_setup_forget): for a label, on a product with no screen
                                    * (decision D4) */
} devui_wifi_pass_mode_t;

typedef struct {
    const char *product;        /* the page's header ("Contador de horas"), up to 64 bytes; must outlive the module */
    const char *ssid_prefix;    /* the board's network: prefix + "-" + 4 characters, drawn at each opening with
                                 * DEVUI_WIFI_PASS_EACH_OPEN ("Horas-7K3Q"), the end of the MAC with
                                 * DEVUI_WIFI_PASS_FIXED ("Horas-3F2A"); <= 27 bytes */
    devui_wifi_pass_mode_t pass_mode;
    devui_wifi_setup_cb_t on_event; /* may be NULL */
    void *ctx;
    uint32_t open_after_ms;     /* the stored network away this long: open (0: 120000, decision of 17/12) */
    uint32_t cloud_room;        /* bytes of 8-bit RAM free at the IP that the cloud's TLS needs beside the board's
                                 * network; with less, the board's network closes first (CONNECTED). 0: measured,
                                 * 72 KB with the core's fixed TLS buffers, 36 KB with CONFIG_MBEDTLS_DYNAMIC_BUFFER
                                 * (docs/esp32-sem-psram.md); UINT32_MAX: always close first */
} devui_wifi_setup_config_t;

#define DEVUI_WIFI_SETUP_DEFAULT(product_, prefix_, cb_, ctx_) \
    {.product = (product_), .ssid_prefix = (prefix_), .pass_mode = DEVUI_WIFI_PASS_EACH_OPEN, .on_event = (cb_), \
     .ctx = (ctx_), .open_after_ms = 0, .cloud_room = 0}

/* Starts the module: reads the stored network, starts the Wi-Fi (station) and joins it, or opens the board's network
 * when there is none. From here on the driver's storage is RAM: the module writes the network that worked to the
 * flash itself. Start it before devui_start: the SDK then tells the cloud that this board forgets its network when its
 * owner unlinks it and asks to (the portal's "Apagar também o Wi-Fi da placa", P88), and does it by itself: the
 * stored network goes and the board's own opens (the event DEVUI_EV_UNPAIRED has forget_wifi). Once; ESP_ERR_INVALID_STATE on a second call, ESP_ERR_INVALID_ARG without product, with a product over
 * 64 bytes or a prefix over 27, ESP_ERR_NO_MEM. */
esp_err_t devui_wifi_setup_start(const devui_wifi_setup_config_t *cfg);

/* From the app's devui callback (devui_config_t.on_event): the cloud's answer (DEVUI_EV_ONLINE) is what turns the
 * page's "Conectando" into "Pronto", and the pairing link (DEVUI_EV_PAIR_CODE) is what the page offers to copy. */
void devui_wifi_setup_on_event(const devui_event_t *ev);

/* Opens the board's network now (a button of the product; decision D11), also with the board online: it stays up
 * until the page's network works or devui_wifi_setup_close. ESP_OK also when it is open already. */
esp_err_t devui_wifi_setup_open(void);

/* Closes the board's network now (the app's own "Cancelar"). The stored network goes on as before. It does not open by
 * itself again before open_after_ms (also with no network stored); devui_wifi_setup_open opens it at any time. */
esp_err_t devui_wifi_setup_close(void);

/* Forgets the stored network (and the fixed password) and opens the board's network. */
esp_err_t devui_wifi_setup_forget(void);

/* The network chosen by other means than the page (a serial console, a test rig), while the board's network is up:
 * the same test the page's form starts (TRYING, CONNECTED, then JOINED or a failure), and the page shows it as if a
 * phone had sent it. ssid: 1 to 32 bytes, as text; pass: empty (an open network), 8 to 63 characters or 64 hex digits.
 * ESP_ERR_INVALID_STATE with the board's network down, ESP_ERR_INVALID_ARG otherwise refused. The password is not
 * kept past the test, as the page's. */
esp_err_t devui_wifi_setup_join(const char *ssid, const char *pass);

/* Whether the board's network is up. */
bool devui_wifi_setup_is_open(void);

/* The board's network name and password as they will be (DEVUI_WIFI_PASS_FIXED: the fixed one, drawn now if it never
 * was), for a label printed at the factory. ssid: 33 bytes; pass: DEVUI_WIFI_PASS_BUF. ESP_ERR_INVALID_STATE before
 * devui_wifi_setup_start or with DEVUI_WIFI_PASS_EACH_OPEN (that password exists only while the network is up). */
esp_err_t devui_wifi_setup_credentials(char *ssid, char *pass);

/* The text of a Wi-Fi QR for any network (WIFI:T:WPA;S:..;P:..;;, escaped): its length, or 0 when it does not fit in
 * n bytes with the NUL. */
size_t devui_wifi_qr_text(char *out, size_t n, const char *ssid, const char *pass);

#ifdef __cplusplus
}
#endif

#endif /* DEVUI_WIFI_H */

<!-- pt-BR: 0dd1f5988c7bc2c5 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# Wi-Fi from the phone

The customer buys the board, plugs it in and does everything from the phone: puts the board on their Wi-Fi, creates
the account and pairs it. No cable, no computer and no app to install. It is the optional module `devui_wifi` (on
Arduino, `DevUIWifi`), for ESP-IDF and Arduino on the ESP32 family.

## How it works for the customer

1. **A board with no network stored.** It opens a network of its own, with WPA2 and a password (for example
   `Horas-7K3Q`). The product's screen shows that network's Wi-Fi QR: the phone's camera joins it in one tap. On a
   product with no screen, the name and the password go on the label ([The board's network](#the-boards-network)).
2. **The page opens by itself.** On joining, the phone opens the board's page, as on a hotel network. It lists the
   networks the board sees, strongest first, and says the board only uses 2.4 GHz. It has "Atualizar" (refresh) and
   "Outra rede…" (another network), for a hidden one.
3. **The password.** The customer taps the network and types the password; on an open network the board goes straight
   on.
4. **The test on the spot.** The board tests the network with its own still up, and the page shows the progress. A
   wrong password shows under the field; a network that does not answer in 30 s offers "Try again" or "Choose another
   network"; a network on which the board cannot connect to ThingFace in 90 s says so, and the board stays on it, trying;
   once it does, the page turns to "Done".
5. **Done.** The page says "The board is on the network" and offers the pairing link to copy. The board's network
   closes 10 s later, and the phone goes back to the network it was on by itself.
6. **Pairing.** The pairing QR on the product's screen (or the link) opens `app.thingface.com/parear?c=…`. Whoever has
   no account yet creates one there: the e-mail's confirmation link goes back to the pairing.
7. **A new router.** When the stored network does not answer for 2 minutes, the board opens its network again and
   keeps trying the old one every 60 s, never while a phone is on the board's network. When the old one comes back, the
   board's network closes.

The USB still works: Improv Serial (`devui_improv`, `DevUIImprov`) gives the network over the cable as before. The
network that comes over the cable (or that the app gives the station on its own) becomes the stored one as soon as the
board gets an IP, and the board's network, if up, closes.

## Turning it on

The module runs the board's connection to the customer's Wi-Fi: the app does **not** call `esp_wifi_connect` (on Arduino,
`WiFi.begin`). Call it before `devui_start`, since the board's key is born with the radio on.

### ESP-IDF

In `main/CMakeLists.txt`, add `devui_wifi` (and `devui_qr`, to draw the QR with the SDK) to `PRIV_REQUIRES`.

```c
#include "devui_wifi.h"

static void on_setup(const devui_wifi_setup_event_t *ev, void *ctx)
{
    if (ev->kind == DEVUI_WIFI_SETUP_OPEN) {
        show_qr(ev->qr_text);   /* WIFI:T:WPA;S:<network>;P:<password>;; */
    }
}

static void on_event(const devui_event_t *ev, void *ctx)
{
    devui_wifi_setup_on_event(ev);   /* the cloud's answer and the pairing link go to the page */
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wc));

    devui_wifi_setup_config_t w = DEVUI_WIFI_SETUP_DEFAULT("Hour counter", "Hours", on_setup, NULL);
    ESP_ERROR_CHECK(devui_wifi_setup_start(&w));

    devui_on_event(on_event, NULL);
    /* ... devui_start(&cfg) */
}
```

The whole example is [`examples/wifi-celular`](../examples/wifi-celular/README.md).

### Arduino

```cpp
#include <DevUI.h>
#include <DevUIWifi.h>

void onSetup(const devui_wifi_setup_event_t *ev, void *) {
  if (ev->kind == DEVUI_WIFI_SETUP_OPEN) showQr(ev->qr_text);
}
void onEvent(const devui_event_t *ev, void *) { DevUIWifi.onEvent(ev); }

void setup() {
  DevUIWifi.begin("Hour counter", "Hours", onSetup);   // in place of WiFi.begin()
  DevUI.onEvent(onEvent);
  DevUI.begin(DEVUI_BUNDLE, "1.0.0");
}
```

The whole example is [`arduino/examples/WifiCelular`](../arduino/examples/WifiCelular/WifiCelular.ino).

## The API

| Function | What it does |
|---|---|
| `devui_wifi_setup_start(&cfg)` | Turns the module on: reads the stored network, starts the Wi-Fi and joins it, or opens the board's network when there is none. |
| `devui_wifi_setup_on_event(ev)` | From `devui`'s callback: the cloud's answer turns the page into "Done", and the pairing link goes to it. |
| `devui_wifi_setup_open()` | Opens the board's network now (a button of the product), also with the board online. It stays up until the page's network works or `devui_wifi_setup_close()`. |
| `devui_wifi_setup_close()` | Closes the board's network. |
| `devui_wifi_setup_forget()` | Forgets the stored network (and the fixed password) and opens the board's network. |
| `devui_wifi_setup_is_open()` | Whether the board's network is up. |
| `devui_wifi_setup_join(ssid, pass)` | The network chosen by another way than the page (a serial console, an app, a test), with the board's network up: the same test the page starts, and the page shows it as if a phone had sent it. |
| `devui_wifi_setup_credentials(ssid, pass)` | With the fixed password: the board's network name and password, for a factory label. |
| `devui_wifi_qr_text(out, n, ssid, pass)` | The text of a Wi-Fi QR, with the format's escapes. |

On Arduino, the same names on the `DevUIWifi` object: `begin`, `onEvent`, `open`, `close`, `forget`, `isOpen`, `join`
and `credentials`.

The events (`devui_wifi_setup_event_t.kind`), for the product's screen:

| Event | When | What comes |
|---|---|---|
| `DEVUI_WIFI_SETUP_OPEN` | the board's network came up | `ap_ssid`, `ap_pass` and `qr_text` |
| `DEVUI_WIFI_SETUP_PHONE` | a phone joined or left the board's network | `phones` |
| `DEVUI_WIFI_SETUP_TRYING` | the board tests the network chosen | `ssid` |
| `DEVUI_WIFI_SETUP_WRONG_PASSWORD` | the network refused the password twice in a row, or once and the 30 s were up (a single refusal also comes from the radio shared between the board's network and the one chosen) | `ssid` |
| `DEVUI_WIFI_SETUP_NO_ANSWER` | the network did not answer in 30 s | `ssid` |
| `DEVUI_WIFI_SETUP_CONNECTED` | the network chosen gave an IP: it is the stored network from now on, and the board reaches for the cloud (the page shows "Connecting to ThingFace") | `ssid` |
| `DEVUI_WIFI_SETUP_NO_INTERNET` | joined, but the cloud did not answer in 90 s (the network stays stored; `JOINED` follows when it does) | `ssid` |
| `DEVUI_WIFI_SETUP_JOINED` | joined and the cloud answered; the board's network closes in 10 s (or closed already: see "Little memory") | `ssid` |
| `DEVUI_WIFI_SETUP_CLOSED` | the board's network closed | — |

The product's screen follows the three steps of the network chosen: "Testing <network>..." on `TRYING`, "Wi-Fi ok:
connecting to ThingFace..." on `CONNECTED`, and the next step (pairing) on `JOINED`, without waiting for the board's
network to close. Keep "the board's network is up" (between `OPEN` and `CLOSED`) apart from the step of the network
chosen: with little memory, `CLOSED` comes before `JOINED`.

Keep a `default` in a `switch` over the events: a newer version may add one (`CONNECTED` came in 1.20.0), and ESP-IDF
builds with `-Werror=switch`. The callback runs in the module's task or in the `esp_timer` task: copy what you need and
return. The board's network
password comes only in `DEVUI_WIFI_SETUP_OPEN`, and the SDK never logs it.

## Unlinking and erasing the Wi-Fi

With the module started before `devui_start` (as in the examples), the board tells the cloud it can forget its
network, and on unlinking the portal shows the option **Also erase the board's Wi-Fi**, checked:

- **checked:** the board leaves the account, forgets its stored network and opens its own, with the Wi-Fi QR, as it
  left the factory. Whoever takes it sets the network up from a phone and links the board to their account;
- **unchecked:** the board leaves the account, stays on its network and shows the QR to link it to an account, as
  before.

The app writes nothing for it: the SDK itself forgets the network and opens the board's own right after the callback of
`DEVUI_EV_UNPAIRED`, which brings `forget_wifi` true. Use the field to erase there what the app keeps of its own. A
board that was off at the unlink gets the request when it connects again.

The request comes signed by the cloud, as the unlink itself, and counts once, when the board goes to "no owner": after
that, the new network a person gives stays. A board without the module, or with an SDK before 1.21.0, does not announce
it, and the portal does not even show the option. The board's own factory reset (`devui_factory_reset`) touches neither
the network, which stays with the app, nor the `device_id`.

## The board's network

- **The name:** the app's prefix, a dash and 4 characters. With `DEVUI_WIFI_PASS_EACH_OPEN`, the 4 are drawn at each
  opening, with the password (`Horas-7K3Q`, then `Horas-M2XD`): a phone keeps a network's password by its name, and the
  camera of an Android that once read the QR of a name gave the old password to the new QR, even with the network
  forgotten in the settings. With `DEVUI_WIFI_PASS_FIXED`, the end of the MAC in hex (`Horas-3F2A`), always the same,
  as the password is. The prefix has up to 27 bytes, the name up to 32. The whole name comes in the
  `DEVUI_WIFI_SETUP_OPEN` event (`ap_ssid`): the screen shows that one, without building it.
- **The board's network password:** lowercase, easy to type on a phone, from an alphabet with no look-alikes (no
  `0`/`o`, `1`/`i`/`l`). A fixed password kept before 1.18.1, in uppercase, stays valid. With
  `DEVUI_WIFI_PASS_EACH_OPEN` (the default), 8 new characters each time it opens: the case of a product with a
  screen. With `DEVUI_WIFI_PASS_FIXED`, 12 characters for the board's life, drawn once and kept in the NVS: the case of
  a product with no screen, the password on the label (`devui_wifi_setup_credentials`, in a buffer of
  `DEVUI_WIFI_PASS_BUF` bytes). `devui_wifi_setup_forget` erases it.
- **Always with a password:** the board's network never opens without one: WPA2 and WPA3 together, or WPA2 alone
  where the driver does not take both. The password is the proof that whoever sets it up is in front of the board.
- **When it opens:** with no network stored (the first use, or after `devui_wifi_setup_forget`); when the stored
  network is away for 2 minutes (`open_after_ms` changes the time); or when the app asks (`devui_wifi_setup_open`).
- **When it closes:** 10 s after "Done"; when the stored network comes back (unless the app opened it); with
  `devui_wifi_setup_close`. With no network stored it does not close by itself: it is the only way in. Closed by the
  app, it opens by itself again only after `open_after_ms` (2 minutes), also with no network stored.
- **Only the network that worked goes to the flash:** while the module runs the driver stores in RAM; the board's
  network and a network under test never reach the flash. After a test that failed, the board goes back to the stored
  network. A network given from outside (Improv, the app) reaches the flash once it gives an IP.

## The QR

The SDK gives the two texts and, if the product wants it, the matrix; drawing stays with the product, and the SDK
depends on no display library.

- The Wi-Fi QR of the board's network: `qr_text` of `DEVUI_WIFI_SETUP_OPEN`.
- The pairing link: `pair_url` of `DEVUI_EV_PAIR_CODE`.

With `devui_qr` (on Arduino, `DevUIQr.h`), `devui_qr_encode` gives a text's matrix (correction M, the smallest version
that fits), and `devui_qr_module(qr, x, y)` says whether a module is dark. Two rules for a phone to read it at once:
each module a whole number of pixels (never a fractional scale) and a light margin around it.

```c
uint8_t qr[DEVUI_QR_BUF_LEN(6)], tmp[DEVUI_QR_BUF_LEN(6)];
int side = devui_qr_encode(text, qr, tmp, 6);           /* 0: does not fit in version 6 */
int px = 140 / (side + 2);                              /* whole, with one module of margin on each side */
for (int y = 0; y < side; y++)
    for (int x = 0; x < side; x++)
        paint(x0 + (x + 1) * px, y0 + (y + 1) * px, px, devui_qr_module(qr, x, y) ? BLACK : WHITE);
```

With LVGL, `lv_qrcode` does the same with the same texts, and the product does not carry two encoders:

```c
lv_obj_t *qr = lv_qrcode_create(lv_screen_active());
lv_qrcode_set_size(qr, 140);   /* 33 modules (version 4) + 2 of margin: 4 px a module */
lv_qrcode_update(qr, text, strlen(text));
```

On a product with no screen, `devui_qr_print` (on Arduino, `DevUIQr::print(text, Serial)`) draws the QR on the serial
in half blocks. The serial's `pair code` line stays as it is: the portal reads it in "Ler pela USB".

The example [`arduino/examples/QrNaTela`](../arduino/examples/QrNaTela/QrNaTela.ino) draws both QRs on a TFT screen
with TFT_eSPI.

## What it costs

Who does not use the module pays nothing: `devui_wifi` and `devui_qr` only go into a firmware that calls their
functions. Measured on the ESP32 (ESP-IDF 5.5.5 and Arduino core 3.3.12), the same image before and after:

| What the firmware does | Flash | Static RAM (`.data` + `.bss`) |
|---|---|---|
| Only includes `DevUIWifi.h` and `DevUIQr.h` (or adds `devui_wifi` and `devui_qr` to `PRIV_REQUIRES`), no call | 0 B | 0 B |
| Calls `DevUIQr::print` (the QR on the serial) | +8,176 B | 0 B |
| Calls `DevUIWifi.begin` (the whole Wi-Fi from the phone, with the 8.4 KB gzip page) | +49,408 B | 0 B |

The first two rows compared the whole image, section by section: on Arduino (a 1,096,608 B sketch) and on ESP-IDF
(the `ola` example, 940,496 B), the image with the headers is the same size and differs only in the bytes of the build
time and of the hashes.

The heap, measured on an ESP32-S3 (ESP-IDF 5.5.5, the `wifi-celular` example), with the board online, the cloud's TLS up
and the board's network opened by the `abrir` command:

| Moment | Free internal heap |
|---|---|
| The board's network closed | 223,748 B |
| The board's network open (the access point, the page, the DNS and the scan) | 194,408 B: **29.3 KB** less |
| The minimum while it is open | 189,316 B: a peak of **~34 KB** |
| Closed again | 223,060 B, the same over five openings in a row |

The 688 B that stay after the first opening are the access point's network interface, which the module makes once and
keeps. Both examples print the free heap and the minimum every 5 s, to measure your board.

With the board's network closed, only the control state (a few hundred bytes of heap) and an `esp_timer` remain. The
board's network, the page, the DNS and the buffers are born when it opens and freed when it closes.

### Little memory: the board's network closes before the cloud

The tightest moment is joining the network chosen: the board opens the secure connection to the cloud while its own
network is still up. On an ESP32 without PSRAM, with the Arduino core as it comes (fixed TLS buffers, two of ~16.7 KB),
the handshake takes **51 to 66 KB** of the 8-bit RAM free at the IP, and the board's network holds about **30 KB** of it
(measured on a CYD with LVGL 9.5: the driver in AP and STA mode, ~14 KB; the page's server, ~8 KB; the module's task,
~5 KB; the DNS and the list of networks, the rest). Short of it, mbedTLS fails (`-0x2700` on the chain, `-0x7F00` in
`ssl_setup`) and the page said "no connection" of a network that worked.

So, at the IP, the module measures the free 8-bit RAM (and its largest block) against the room the TLS asks for
(`devui_wifi_setup_config_t.cloud_room`; 0 is the measure: 72 KB with fixed buffers, 36 KB with
`CONFIG_MBEDTLS_DYNAMIC_BUFFER`):

- **with room**, nothing changes: the page waits for the cloud and says "Done", with the pairing link;
- **without it**, the page says "The board is on the network" and "follow the board's screen", the board's network
  closes as soon as the page has read it (10 s at most; at once with no phone on it) (`CLOSED`), and the board connects
  with its memory; `JOINED` comes when the cloud answers. If it does
  not answer in 90 s, `NO_INTERNET` comes, and the board's network opens again (with another password: `OPEN`), the
  page on "no connection" to choose another network.

Measure the 8-bit RAM (`heap_caps_get_free_size(MALLOC_CAP_8BIT)`): Arduino's `ESP.getFreeHeap()` adds some 40 KB of
IRAM that only takes 32-bit accesses and that the TLS does not use. On a product with a screen and little RAM, the
[dynamic buffers recipe](esp32-sem-psram.md) gives back about 37 KB and keeps "Done" on the page. The SDK repository's
`tools/placa-com-tela` runs the whole flow on a CYD, with a second board as the phone, and is where these numbers were
measured.

## Security

- The board's network password only appears on the product's screen (or label): who is not in front of the board does
  not get in.
- The page and its API answer only to whoever is on the board's network (the requester's address is checked), never to
  someone on the customer's network. The requests that change something carry the page's own header, which another site's
  page cannot send.
- The page goes over HTTP inside the board's WPA2 network, as in the [local mode](modo-local.md). The customer network's
  password stays in the board's NVS only: never in the log, the cloud or back to the page.
- Changing the network does not change the owner. A paired board that opens its network again lets whoever is in front
  of it change the Wi-Fi; the pairing stays, as for someone holding the board.
- A network's name comes from whoever is nearby: the page always shows it as text, never as HTML.

## Limits

- **ESP32 family only.** On the ESP8266, `DevUIWifi.begin` answers `ESP_ERR_NOT_SUPPORTED`: there is no memory for the
  board's network and the page beside the SDK.
- **2.4 GHz.** The board only sees 2.4 GHz networks, and the page says so.
- **Enterprise networks** (WPA2-Enterprise) show in the list and cannot be chosen.
- **The local mode on the same port.** With the [local mode](modo-local.md) on, its server already holds port 80, and
  the Wi-Fi page does not come up (the log says so). Use one or the other.
- **The iPhone** opens the page in a network sign-in window, which closes when the board's network closes. That is why
  the pairing link is copied rather than opened there.
- **The channel.** When the board tests the network chosen, its own network moves to that network's channel, and the phone may
  leave it for a moment. The page says so and comes back by itself when the phone joins again.

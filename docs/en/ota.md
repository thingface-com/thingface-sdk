<!-- pt-BR: 744536ec44fe6a1f -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# Remote firmware update (OTA)

`devui_ota` is the SDK's optional component that updates the board's firmware through the cloud. The maker
uploads the `.bin` in the portal (or with the CLI); the cloud signs it with the product's firmware key and offers the
release to the boards over the SDK's own connection (`FW_OFFER`). The board downloads the artifact by HTTPS straight
from the storage (Cloudflare R2, a signed URL valid for a few minutes) and:

1. before the first byte written, checks the header: the Ed25519 signature of one of the keys of the ring, the chip,
   the size and the anti-downgrade floor (`security_version`, kept in the board's NVS);
2. writes the inactive slot (`esp_ota_begin` with `OTA_WITH_SEQUENTIAL_WRITES`, yielding the core every 32 KB);
3. reads the slot back from the flash, checks the SHA-256 and the signature again, and only then promotes it;
4. restarts (or lets the app decide when) and, in the new image, confirms itself or goes back to the one before.

An app without `devui_ota` builds and runs as before. The OTA is the ESP-IDF's (proved on boards on the ESP32 and the
S3; the C3 builds) and the Arduino library's: on the ESP32 with the core 3.3 ([Arduino-ESP32](#arduino-esp32)) and on
the ESP8266, over the SDK's own connection and with smaller guarantees ([ESP8266](#esp8266)). The examples are
[`examples/ota`](../examples/ota/README.md) and [`arduino/examples/Ota`](../arduino/examples/Ota/README.md).

## Turning the OTA on

What the firmware needs:

| | Why | Where |
|---|---|---|
| The SDK's partition table, with `ota_0` and `ota_1` | the OTA writes the slot that is not running | `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME` naming the `partitions.csv` of the `devui` component |
| `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` | a new image that dies before confirming goes back to the one before by itself | `sdkconfig.defaults`, **before the first flashing by cable** (see [Bootloader without rollback](#bootloader-without-rollback)) |
| The curve P-384 in the mbedTLS | the storage's roots are P-384 keys ([The bundle of CAs](#the-bundle-of-cas)) | do not turn `CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED` off; without it the build stops |
| The ESP-IDF's bundle of CAs | it checks the storage's chain | `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y` (the IDF's default) |
| The product's firmware public key | the board takes only what this key signed | `CONFIG_DEVUI_OTA_KEY_1` ([The key](#the-firmware-public-key)) |

The component: in the repository, `ports/esp-idf/devui_ota`, beside `devui` (the `EXTRA_COMPONENT_DIRS` of
`ports/esp-idf` brings both); in the ESP Component Registry, the package `thingface/devui_ota`, which depends on
`thingface/devui` of the same version. `main` names `devui_ota` in its `PRIV_REQUIRES`, and the app calls
`devui_ota_begin` once, after `nvs_flash_init` and before `devui_start`:

```c
#include "devui_ota.h"

devui_ota_options_t ota = {
    .hooks = {.on_offer = on_offer, .on_ready = on_ready, .is_healthy = is_healthy}, /* all three optional */
};
ESP_ERROR_CHECK(devui_ota_begin(&ota)); /* keys NULL: the ring of CONFIG_DEVUI_OTA_KEY_1..4 */
ESP_ERROR_CHECK(devui_start(&cfg));
```

The `PROJECT_VER` of the project's `CMakeLists.txt` is the version the portal shows and the one the release carries:
raise it for each release. The OTA belongs to the paid plans: the product's Firmware tab shows only on them.

## The firmware public key

The portal shows the product's firmware public key in hex, 64 characters (Product > Firmware > Firmware key, "Public
key (hex)", with the Copy button). Paste it into the `sdkconfig` (in the product's `sdkconfig.defaults`: the key is
public and may go to git):

```
CONFIG_DEVUI_OTA_KEY_1="d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"
```

(that value is a test vector of RFC 8032, not a product's key). The build checks the text: 64 hex characters, upper or
lower case, not all zeros, no key twice and no gap in the ring. A typo stops `idf.py build` with the message
`devui_ota: CONFIG_DEVUI_OTA_KEY_1 não é uma chave pública`, instead of becoming a fleet that refuses every update.
With no key at all, the build passes and `devui_ota_begin` returns `ESP_ERR_INVALID_ARG` with a warning in the log (the
example goes on without OTA).

The ring holds up to 4 keys, in the portal's order (`CONFIG_DEVUI_OTA_KEY_1` to `_4`). The board takes a release
signed by any of them, and nothing over the wire changes the ring. To change the key: rotate it in the portal, put the
new one in `CONFIG_DEVUI_OTA_KEY_2` (keeping the old one in `_1`) and publish that release, which is still signed by
the old key. Take the old key out of the ring only when every board in the field runs a build that has the new one.

Whoever keeps the keys elsewhere passes the ring in code, and it is used instead of the `sdkconfig`'s:

```c
static const uint8_t keys[1][32] = {{0xd7, 0x5a, 0x98, 0x01, /* ... the 32 bytes */}};
devui_ota_options_t ota = {.keys = keys, .n_keys = 1};
```

The 32 bytes come from the portal's hex like this:

```
python -c "h='<the 64 characters>'; print(', '.join('0x' + h[i:i + 2] for i in range(0, 64, 2)))"
```

## The app's hooks

All three are optional and run in the SDK's task: they read the app's state and return at once, without blocking and
without calling the SDK's API from inside them.

| Hook | When | What it returns | Without it |
|---|---|---|---|
| `on_offer(ctx, offer, &retry_after_ms)` | an offer came (`offer->version`, `release`, `size`), before downloading | `DEVUI_OTA_ACCEPT`; `DEVUI_OTA_DEFER` (deferred; `*retry_after_ms` says when to offer it again); `DEVUI_OTA_REFUSE` | accepts |
| `on_ready(ctx, release)` | the image was downloaded, checked and promoted | `DEVUI_OTA_RESTART_NOW`, or `DEVUI_OTA_RESTART_LATER` and the app calls `devui_ota_restart_now()` when it can | restarts by itself in 2 s (a board with no screen has no one to press) |
| `is_healthy(ctx)` | in the new image, 60 s after the `HELLO_ACK` | `true` to keep it; `false` goes back to the one before | healthy |

The usual use: do not download nor restart in the middle of a sale, a dose or a print (defer in `on_offer`,
`RESTART_LATER` in `on_ready`), and confirm the new image only when what matters in the product works (the sensor
answers, the screen drew, the main task is alive). [`examples/ota`](../examples/ota/README.md) shows all three with a
"busy" switch on the page. `devui_ota_state()` tells the phase (`DEVUI_OTA_IDLE`, `_DOWNLOADING`, `_PROMOTED`,
`_CONFIRMING`).

### The progress on the screen

For a progress bar, `devui_ota_progress(&p)` (since 1.2.0) fills a `devui_ota_progress_t` with the phase, the release,
the artifact's bytes received (`received`), its size (`total`, the 160 B header plus the image) and the percentage
(`percent`, 0 to 100), the same that goes to the cloud in the `FW_STATUS` and that the portal shows. Any task may call
it, at every redraw of the screen:

```c
devui_ota_progress_t p;
devui_ota_progress(&p);
if (p.phase == DEVUI_OTA_DOWNLOADING) {
    draw_bar(p.percent);                 /* 100 %: the bytes came and the board checks the image */
} else if (p.phase == DEVUI_OTA_PROMOTED) {
    draw_text("RESTARTING");
}
```

Before the signed header comes, `total` is the offer's size. In `_PROMOTED` the percentage is 100; in `_CONFIRMING`
(the new image, after the restart) too, with `received` and `total` at 0, since the count does not survive the restart.
With no OTA running, or after a failure, everything is 0 and the phase is `_IDLE`.

## The confirmation and its deadline

After the restart, the new image confirms itself when it reconnected to the cloud, got the `HELLO_ACK`, stayed up 60 s
and `is_healthy` agreed. Only then does the SDK call `esp_ota_mark_app_valid_cancel_rollback`, raise the
`security_version` floor and send `FW_STATUS aplicada`. An image that restarts (or is switched off) before that goes
back to the one before at the next boot: that is what one wants of an image that hangs, and it is also what happens to
a board unplugged too early.

The deadline is to **reconnect**: if the new image gets no `HELLO_ACK` by **10 minutes after the boot** (no
network, the cloud out of reach), the SDK goes back to the image before. Reconnected within the deadline, the 60 s up
and `is_healthy` go on to their end even past the 10 minutes (a board that reconnects at 9 min 30 s confirms itself at
10 min 30 s; an `is_healthy` false goes back at once). For an image that reconnects but never stays up 60 s in a row
(the connection drops before each end, and the count starts again), there is a safety cap: the deadline plus 5 minutes
(or plus the 60 s and 1 minute, when `confirm_ms` is above 4 minutes); there, the SDK goes back to the one before. The
deadline is the app's, in the `sdkconfig`:

```
CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S=600
```

(from 120 s to 24 h). Give more to a product whose network may take long to come back after a restart (a gateway that
boots slowly, a cellular modem); never less than the time to connect. `devui_ota_options_t.confirm_deadline_ms`, when
not 0, is used instead.

If `esp_ota_mark_app_valid_cancel_rollback` fails, the SDK tries once more; failing again, the image stays unconfirmed:
the floor does not rise, no `aplicada` goes, `FW_STATUS falhou` goes with error 13 (`flash`, the `esp_err_t` in
`FW_DETAIL`), and the SDK does not revert by itself. The bootloader decides at the next restart: if it goes back to the
image before, that one tells `revertida` (18); if it keeps the new one, the new one confirms itself again at that boot.

An image the app itself has already confirmed (the `VALID` state, by the app's own
`esp_ota_mark_app_valid_cancel_rollback`, say with its own health check) counts as applied (1.3.0). At the boot, it does
not enter the wait for the confirmation. During the wait, neither the deadline with no connection nor an `is_healthy`
false takes it back, and the SDK's revert never undoes a `VALID` image. Whoever confirms on their own keeps the
decision: the SDK only records it (the floor rises and `FW_STATUS aplicada` goes).

## The security floor

The floor is the highest `security_version` the board has confirmed. A release below it is refused with `rebaixamento`
(8), and the cloud does not even offer it. It rises only at the confirmation, never goes back within the same product,
and the factory reset keeps it: the reset changes the owner, not the firmware.

Since 1.19.0 the floor is tied to the product's keys. At the confirmation the board keeps, beside the floor, the keys
of the firmware that confirmed. Flashed by cable with **another product's** firmware (none of those keys in
`CONFIG_DEVUI_OTA_KEY_*`), it puts the floor back to 0 at the boot, and the new product's release of floor 0 arrives. A
board that raised its floor with an SDK earlier than 1.19.0 has no such record, and nothing on it says which product
the floor belongs to. Since 1.25.0:

- when the new firmware arrives by OTA, the floor stays, and the board gets the record when the update is confirmed;
- when the firmware arrives by cable, the floor goes back to 0 at the boot, whether the firmware is the same product's
  or another's. This is the board reused in another product: flash it by cable with a firmware on SDK 1.25.0 or later,
  and the release of floor 0 arrives. The cloud keeps refusing a release below the product's floor.

With a firmware earlier than 1.25.0 such a board keeps its floor: publish the release with a `--security-version`
equal to or above the floor it announces (the portal shows the floor in the device's health), or update the firmware's
SDK.

## The board that gets no offer

The cloud only offers a release to a board that can take it. When it does not, the board stays pending in the rollout,
and the cloud keeps the reason. It shows in the portal, in the rollout's list of boards, and in
`devui firmware status <rollout>`, a line for each board; in the JSON it is the board's `not_offered` field (`reason`
and, for the floor, `device_floor` and `release_floor`). The reason shows after the board connects with the rollout
open, and goes away when the offer is sent.

| `reason` | What it means | What to do |
|---|---|---|
| `floor` | the board's security floor is above the release's | publish with a `--security-version` equal to or above the board's floor; if the floor came from another product, flash the board by cable with a firmware on SDK 1.25.0 or later ([The security floor](#the-security-floor)) |
| `key` | the key that signed the release is not in the board's firmware | flash by cable a firmware with the product's public key ([The firmware public key](#the-firmware-public-key)) |
| `ota_off` | the board's firmware did not turn the OTA on | flash by cable a firmware with `devui_ota` on ([Turning the OTA on](#turning-the-ota-on)) |
| `no_mode` | the board announces no download mode | the same: a firmware with `devui_ota` on |
| `channel_off` | the board only downloads through the channel, and that mode is off in the cloud | nothing on the board: it gets the offer when the mode is back |
| `space_unknown` | the board did not say how much room it has for the image | update its firmware's SDK by cable |
| `attachments` | the release has attachments, and the board does not write them or only downloads through the channel | publish without attachments for that board, or use a firmware that writes them ([The release's attachments](#the-releases-attachments)) |

A board with no room for the image has a state of its own, `no_space`, and one that is not connected stays pending with
no reason.

## A board's refusals and failures

A board that got the offer may refuse it or fail midway. The portal shows both in the board's row, and
`devui firmware status <rollout>` writes a line for each board.

**The refusal** comes in the board's last status (`last_status`, with `state` 2 and the `reason`). For the reasons 1, 2
and 9 the cloud offers again, and the board shows as `deferred`; for the others the refusal is final (`refused`).

| `reason` | What it means |
|---|---|
| 1 | busy: another update under way on the board |
| 2 | pending: the board is still confirming the previous version |
| 3 | a download mode the board does not use |
| 4 | the release's key is not in the board's firmware |
| 5 | the release is below the board's security floor |
| 6 | no room for the image |
| 7 | the release is suspended on the board, after 3 failures in a row |
| 8 | the board's app refused |
| 9 | the board's app deferred |

**The failure** is kept apart, in the board's `last_failure` field: the `error`, the `progress` the download had
stopped at (when known) and the time. It stays there after the board gets the offer again and goes back to
downloading; the next failure replaces it. `failures` counts how many there were.

| `error` | What it means |
|---|---|
| 1 | network |
| 2 | unexpected HTTP answer (the status goes in `detail`) |
| 3 | deadline: 30 s with no data |
| 4 to 12 | the firmware did not pass one of the board's checks: header, key, signature, chip, floor, offer, size, image or hash |
| 13 | error writing to the flash (the platform's code goes in `detail`) |
| 14 | out of memory |
| 15 | a piece out of the window, in the channel mode |
| 16 | the download was interrupted by a restart |
| 17 | reverted: the new version was not healthy within the deadline |
| 18 | reverted: the board restarted before confirming |

## The chip's revision

Some chips have revisions that do not run each other's binary: the P4 v3.x does not run the image of the v0.x and
v1.x, and the IDF 5.5 itself warns in its `Kconfig.hw_support`. The image keeps in its header the range of revisions it
takes (the build's `CONFIG_ESP_REV_MIN_FULL` and `CONFIG_ESP_REV_MAX_FULL`). Since 1.4.0, the SDK compares that range
with the board's revision before writing the first byte. An image of another range fails at once with `FW_STATUS
falhou`, error 7 (`chip`), and the board's revision goes in the `FW_DETAIL`. It is no longer downloaded whole, as
before, when the `esp_ota_end` only refused it at the end. The cloud already avoids it: in a product with boards of
both families, the release carries one image per range (the variants,
[`firmware publish` with two `.bin`](cli.md#devui-firmware)), and each board gets the one of the revision it sends in
the `HELLO`. The board's check is the second line of defense.

## The brake

The board keeps in the NVS the release it is trying (the mark `ota_em_curso`) and how many times in a row it failed.
Three failures in a row of the same release, **whatever failed** (the network, the HTTP, the deadline with no
new bytes, an expired URL, memory, the image, the signature, a restart in the middle), or a single reversion (the new
image went back to the one before), suspend that release on the board: it refuses it from then on (`FW_STATUS` with the
reason "suspensa"), and the portal shows why. A success zeroes the count. The suspension holds only for that release: a
new release is offered as usual. Refusing or deferring an offer (`on_offer`, the wrong key, the floor) is no failure and
does not count; nor is an offer that comes while the task of the download before still closes its TLS connection: it
gets `recusou` with the reason "ocupado", which the cloud offers again.

Why even the network's failures count: a release that never finishes downloading on a board (a network that always
drops at the same point, an image too big for the URL's lifetime) would hold the board in a loop of downloads; after
three, it stops trying and the fleet shows who was left behind.

## Stalls in the channel mode

In the channel mode (the ESP8266, and the ESP32 with `channel` or `channel_only`), the bytes come over the SDK's own
connection. On a Wi-Fi that loses packets in bursts, the cloud retransmits at longer and longer intervals, and the
download may stop with the connection still up. Since SDK 1.23.0, when no new byte comes in **30 s**, the SDK closes the
connection, and the next one resumes the download from where it stopped. Nothing that already came is lost, and the
stall does not count in the [brake](#the-brake). Before 1.23.0, the first 30 s stall failed the download (`falhou`,
error 3, `prazo`), and it started again from zero.

After **3 closes in a row with no byte between them**, the next stall fails the download with error 3, which counts in
the brake. A new byte zeroes that count: a slow network that still moves never fails by a stall. With the 30 s, the
download gives up after about 2 minutes with nothing received, counting the reconnections.

The deadline is the app's: `CONFIG_DEVUI_OTA_STALL_S` in the `menuconfig` (10 to 300 s), or the options' `stall_ms`,
which wins when not 0 (in Rust, only `CONFIG_DEVUI_OTA_STALL_S`; on the ESP8266, only `stall_ms`). Raise it for a network that stops for long and comes back, as a Wi-Fi at the edge of its range.
Above 60 s, the cloud may give the board's place in the queue of channel downloads to another board while it waits; the
board competes for a place again when it reconnects.

## The bundle of CAs

The download checks the storage's certificate (Cloudflare R2, `<account>.r2.cloudflarestorage.com`) with the ESP-IDF's
bundle of CAs (`esp_crt_bundle`), **complete** by default: the IDF's
`CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL`, ~63 KB more flash. Complete, because Cloudflare changes the CA of its
certificates whenever it wants (today it uses Google Trust Services, Let's Encrypt, SSL.com and Sectigo), and a board
that stops recognising the storage's CA downloads nothing more, not even the update that would fix it.

What was checked on 14/11/2026, with a real TLS connection to the R2 (`openssl s_client`) and the chain received checked
by the mbedTLS of ESP-IDF 5.5.5 built on the PC:

- the R2 has two certificates and picks by what the client offers. With ECDSA suites (the SDK's), it sends the ECDSA
  chain: `r2.cloudflarestorage.com` (P-256) ← `WE1` (P-256) ← `GTS Root R4` (P-384), in TLS 1.2
  `ECDHE-ECDSA-CHACHA20-POLY1305`. With `ECDHE-RSA` only, it sends the RSA chain (`WR1` ← `GTS Root R1`);
- **no `ECDHE_RSA` is needed**: the mbedTLS cut of the examples (`CONFIG_MBEDTLS_KEY_EXCHANGE_ECDHE_RSA=n`) negotiates
  with the R2;
- **P-384 is needed**: `WE1` is signed by `GTS Root R4` with ECDSA P-384/SHA-384. With P-384 off (the cut of the
  examples without OTA), the mbedTLS cannot read the root's key and the chain does not verify (`The certificate is not
  correctly signed by the trusted CA`); with it, it verifies. So `devui_ota` does not build without
  `CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED`, and `examples/ota` keeps P-384 (the rest of the cut is the other
  examples').

The minimal one, as an option: `CONFIG_DEVUI_OTA_CA_MINIMAL=y` (menuconfig > devui_ota) swaps the IDF's bundle for the
ECDSA roots of Cloudflare's CAs (`GTS Root R3` and `R4`, `ISRG Root X2`, `SSL.com Root Certification Authority ECC`,
`SSL.com TLS ECC Root CA 2022`, `USERTrust ECC Certification Authority` and
`Sectigo Public Server Authentication Root E46`, in `ports/esp-idf/devui_ota/ca/minimal.pem`, copied from the IDF's
bundle). It saves ~63 KB of flash (measured below). It is offered only with `ECDHE_RSA` and TLS 1.3 off, so the
storage always sends its ECDSA chain. The risk is the one above: if Cloudflare moves to a CA outside the list, the
boards with the minimal set stop updating for good. Use it only when the flash does not fit.

| `examples/ota` (IDF 5.5.5, the SDK's `-Os`) | ESP32 | ESP32-C3 | ESP32-S3 |
|---|---|---|---|
| Complete bundle (the default) | 1,076,480 B | 1,157,264 B | 1,081,104 B |
| Minimal (`CONFIG_DEVUI_OTA_CA_MINIMAL`) | 1,012,512 B | 1,092,944 B | 1,017,040 B |

## Care in the app: the cache during the writes

Writing the flash turns its cache off while each write and each erase lasts. In that interval only what is in IRAM
runs: an interrupt that is not IRAM-safe waits until the write ends (the screen flickers, the audio stutters, a UART
byte is lost), and one marked IRAM that touches code or data in the flash takes the board down
(`Cache disabled but cached memory region accessed`). During an OTA this repeats for the whole download, several times
a second. In ThingFace this is the maker's app's concern, and each driver has its option:

- **Screen:** a DSI screen was stable only with `CONFIG_LCD_DSI_ISR_CACHE_SAFE`; for the RGB bus,
  `CONFIG_LCD_RGB_ISR_IRAM_SAFE`, and LVGL with its buffers in internal RAM.
- **Audio:** the I2S needs `CONFIG_I2S_ISR_IRAM_SAFE` for the I2S not to stutter.
- **Others:** `CONFIG_GPTIMER_ISR_CACHE_SAFE`, `CONFIG_UART_ISR_IN_IRAM`, `CONFIG_GPIO_CTRL_FUNC_IN_IRAM`, and
  `IRAM_ATTR` (with the data in DRAM) on every ISR of your own that must run during the download.

The SDK already yields the core every 32 KB written, to the watchdog and the other tasks (an erase in one
block holds the core for seconds, and the watchdog takes the board down). Count on the memory
too: during the download two TLS sessions are open (the SDK's and the download's); we measured 113 KB of minimum
heap on the C3 with both.

## Bootloader without rollback

The rollback lives in the bootloader, and **the OTA never updates the bootloader**: what the board got at its first
flashing by cable is what it has for good. A board flashed without `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` does not come
back by itself from an image that hangs at boot; no remote update fixes that, only flashing the bootloader again by
cable. That is why every SDK example with the two-slot table has it on already (it costs only in the bootloader,
nothing in the app), and `tests/test_examples.py` fails the example that turns it off.

The board says in the `HELLO` whether it has rollback (`FW_CAPS`): the portal shows "no rollback" in the fleet and asks
for a second confirmation before starting a rollout on it. A board whose bootloader was built with the option but that
still boots a new image as `NEW` (an old bootloader flashed underneath) becomes "no rollback" too.

## Flashing by cable after an OTA

After an OTA the board runs from `ota_1` (or `ota_0`), and `otadata` keeps that choice. The whole `idf.py flash`
writes a blank `otadata` with the app (the board goes back to `ota_0`), but `idf.py app-flash`, or an
`esptool write_flash` of the app alone, writes the new app to `ota_0` and leaves `otadata` alone: if the board was on
`ota_1`, it keeps booting the OTA's image, and the flashing seems not to have taken. When in doubt, erase
`otadata` too:

```
idf.py -p COMxx erase-otadata flash
```

(or `python -m esptool --chip esp32 -p COMxx erase_region 0xe000 0x2000` with the SDK's table). The board's identity
does not change: the key lives in the `devui` partition. The board says in the `HELLO` which partition runs, and the SDK
tells by the image's identity (its SHA-256) that the board no longer runs the OTA's release and stops announcing it. Do
not flash by cable while a new image waits for its confirmation: the SDK takes the change for a reversion and
suspends that release on the board.

## Writing through the cable

Since 1.9.0 the portal writes a release's firmware through the USB cable, in the browser (Chrome or Edge on a
computer): the customer rewrites their own board when it does not update or hangs, and the factory writes the new
boards. The release needs a **flash pack** for it: the bootloader, the partition table, the initial `otadata` and the
offset of each part, from the same build as the app. None of it goes over the air; the cloud signs it with the
product's firmware key, and the portal checks the signature and each part's SHA-256 before writing.

Send the pack with the publication, with the ESP-IDF build folder (the one with the `flasher_args.json`), one per
`.bin`:

```
devui firmware publish build/led.bin --chip esp32s3 --flash-pack build
```

or later, on a release already published (also one already rolled out):

```
devui firmware flash-pack --release 7 --build build
devui firmware flash-pack --release 7 --variant 1 --build build-p4-v3
```

With the Arduino and PlatformIO, which make no `flasher_args.json`, pass the parts one by one; the app goes with no
file (its bytes are the release's):

```
devui firmware flash-pack --release 7 --part bootloader:0x0:sketch.ino.bootloader.bin \
    --part table:0x8000:sketch.ino.partitions.bin --part otadata:0xe000:boot_app0.bin --part app:0x10000
```

On the ESP8266, only `--part app:0x0`. The portal takes the pack too: in the product's Firmware tab, "Flash pack", with
the build folder.

**What the board needs:**

- **The identity on the serial.** 1.9.0 writes at boot the line `devui: identity <device_id> pk=<public key>`. The
  portal reads it before rewriting, to check that the board plugged in is the customer's, and after the factory wrote
  it, for the pre-registration with the label's QR. Without it (a firmware before 1.9.0), the portal reads the identity
  from the flash's `devui` partition; failing that, it writes with a warning. Since 1.28.0 the line ends in
  ` product=<mark>` (the first 8 bytes of the SHA-256 of the `project_key`, in hex).
  The line is an INFO of the `devui` tag: an app that lowers the log (`CONFIG_LOG_DEFAULT_LEVEL_WARN`, or
  `esp_log_level_set("devui", ESP_LOG_WARN)`) does not show it, and the factory's pre-registration goes without it;
  keep the `devui` tag at INFO. On the Arduino it always shows.
- **The pack's table equal to the board's.** With the same table the recovery writes without erasing the flash: the
  `devui` (identity and owner) and the `nvs` (Wi-Fi) stay. With another table the portal asks, erases the whole flash
  and the board comes back new: another identity, no owner, paired again.
- **No flash encryption nor secure boot.** The portal refuses a board with either; it never burns an eFuse.

Do not rewrite through the cable while a new image waits for the OTA's confirmation (see the section above): the blank
`otadata` makes the board boot from `ota_0`, and the SDK takes the switch for a rollback.

## The poison test

The positive control of the rollback is an image that hangs on purpose: the "poison" that comes with the SDK,
among the OTA's test tools, an app that prints `VENENO|<target>|...` and calls `abort()` right at
boot. Before releasing the OTA of a product, publish it as a release to a test board running the
product's firmware, and check that:

1. the board downloads, checks and restarts into the new image;
2. the poison panics, and the bootloader goes back to the image before at the next boot;
3. the board comes back to the cloud with the version before, sends `FW_STATUS revertida` and suspends that release
   (the portal shows the reversion).

If the board stays in a panic loop, its bootloader has no rollback
([Bootloader without rollback](#bootloader-without-rollback)): flash it by cable with the right bootloader before
releasing the OTA to the fleet.

## The release's attachments

Since 1.7.0, a release may bring up to 4 **attachments**: binaries the board writes into data partitions, outside the
app's slot, before the app's image. The case behind it is a coprocessor's image (the ESP32-C6 beside a P4): it no
longer goes inside the app's image, it takes neither the 6 MB ceiling nor the two slots, and a release that does not
change the coprocessor does not download it again. The SDK does not read the attachment's content: it writes it,
checks it and tells the app which one belongs to the image running. **The app is the one that flashes the
coprocessor.**

The guarantees:

- **Bound to the release.** Each attachment's header is signed by the release's firmware key and carries its number.
  A board never joins the attachment of one release with the app of another.
- **The attachments first, the app last.** The app's image is promoted only after every attachment is written and
  checked (the SHA-256 read back from the flash and the signature once more). A failure in any of them is the release's
  failure, with the attachment's name in the `TEXT` of the `FW_STATUS`; the ones already written stay, and the next
  attempt reuses them.
- **What did not change is not downloaded.** If the board already has the image with the same SHA-256 in a partition,
  it downloads only the signed header (172 B), checks the signature and the release, and moves on.
- **The reversion.** With two partitions per attachment, the SDK never writes over the one holding the attachment of
  the confirmed release: if the new image reverts, the one before finds its own.

### Turning it on

In the `sdkconfig` (ESP-IDF only, and the URL mode only; the ESP8266 gets no attachments):

```
CONFIG_DEVUI_OTA_ATTACHMENTS=y
```

And in the partition table, for each attachment, `<name>_0` and `<name>_1` (or only `<name>`, with no copy for the
reversion), of the type `data` and the subtype `undefined` (0x06) or one of 0x40 to 0x7F (the SDK never writes a
partition of the system, such as `nvs` or `otadata`), with room for the image plus 4 KB (the last sector holds the
header):

```
# Name,   Type, SubType, Offset,  Size
c6_0,     data, 0x40,    ,        0x170000
c6_1,     data, 0x40,    ,        0x170000
```

The option costs 4 KB of RAM (the offer's URLs). With it, the `HELLO` announces the `ATTACH` bit, and the cloud offers
a release with attachments only to a board that announces it. A board without an attachment's partition, or with one
too small, refuses the offer with the reason `espaco`. **To migrate a product**, publish first a release without
attachments built with SDK 1.7.0 (the coprocessor's image still built in); then the ones with attachments.

### Publishing

The attachment joins the release after the app's image, before its first rollout:

```
devui firmware publish build/app.bin --chip esp32p4 --attach c6:1.2.0:c6/build/c6.bin
devui firmware publish --attach-to 7 --attach c6:1.2.1:c6/build/c6.bin
```

The name has 1 to 12 characters of `[a-z0-9_]`, starting with a letter (it is the partitions' name); the version, 1 to
32 B. The portal shows the attachments of each release.

### Using it in the app

After the new image confirmed itself (the 1.7.x said "before confirming": a coprocessor that restarts the P4, as the
ESP-Hosted's `activate`, would cut the confirmation and revert the new image):

```c
devui_ota_attachment_t a;
if (devui_ota_attachment("c6", &a) == ESP_OK && !c6_runs(a.sha256)) {
    c6_flash(a.partition, a.size);   /* the app's: the SDK does not flash the coprocessor */
}
```

`devui_ota_attachment` gives the attachment of the **image running**: the one of the release just promoted while it
waits for its confirmation, and the confirmed one's afterwards. After a reversion, the image before gets its own, and
the app flashes the coprocessor back. `ESP_ERR_NOT_FOUND` means there is no attachment for this image (one flashed by
cable, or a release without it): the app goes on with what it has, such as the built-in image. In Rust,
`devui_ota::attachment("c6")`.

With one partition only per attachment, the next release writes over it: while the app flashes the coprocessor from
the partition, defer the offers in `on_offer` (`DEVUI_OTA_DEFER`).

### The attachment handed to the app (1.8.0)

When the main chip's flash has no room (the P4 with a full table), the attachment can go **straight to the app** as it
comes, with no partition at all: the app hands the bytes to the coprocessor, which writes the free slot of its own
flash. The app sets the `ax_*` hooks in `devui_ota_options_t.hooks` (the option `CONFIG_DEVUI_OTA_ATTACHMENTS` is still
needed, for the URLs):

```c
static uint32_t c6_capacity(void *ctx, const char *name) {
    return strcmp(name, "c6") == 0 ? 0x1C0000 : 0;       /* the C6's slot; 0: not the app's */
}
static bool c6_has(void *ctx, const devui_ota_ax_info_t *a) {
    return c6_slot_has(a->sha256);                       /* the C6 already holds this image (ready or running) */
}
static int32_t c6_begin(void *ctx, const devui_ota_ax_info_t *a) {
    return esp_hosted_cp_ota_begin();                    /* always from the offset 0 */
}
static int32_t c6_write(void *ctx, uint32_t offset, const uint8_t *d, size_t n) {
    for (size_t i = 0; i < n; i += 1400) {               /* one RPC frame per write */
        esp_err_t r = esp_hosted_cp_ota_write(d + i, n - i < 1400 ? n - i : 1400);
        if (r != ESP_OK) return r;
    }
    return 0;
}
static int32_t c6_end(void *ctx, bool ok) {
    return ok ? esp_hosted_cp_ota_end() : 0;              /* do NOT activate here: only after the confirmation */
}

devui_ota_options_t o = {0};
o.hooks.ax_capacity = c6_capacity;
o.hooks.ax_have = c6_has;
o.hooks.ax_begin = c6_begin;
o.hooks.ax_write = c6_write;
o.hooks.ax_end = c6_end;
ESP_ERROR_CHECK(devui_ota_begin(&o));
```

The contract:

- **The SDK checks before and after.** `ax_begin` comes only after the signed header was checked (the key, the release,
  the name, the size and the offer's SHA-256); `ax_end(true)` only after the SHA-256 of the bytes handed matched the
  header and the signature was checked once more. Nothing is read back: what the app kept is the app's to check (the
  ESP-Hosted's `end` validates the C6's image).
- **Always from the start.** The `ax_write` calls come in order, with the `offset` of the bytes handed so far (never a
  gap or a repeat). An attempt cut in the middle (the network, the hash, another failure) has an `ax_end(false)`, and
  the next starts again at `ax_begin`, from the offset 0. Every `ax_begin` that answered 0 has exactly one `ax_end`,
  unless the board restarts in the middle: then no `ax_end` comes, and the next `ax_begin` may find the destination's
  session before still open (drop it and start again).
- **A slow destination.** `ax_write` may block (the write into the C6 by RPC, while the C6 itself brings the download):
  the SDK waits as long as it takes, with no limit of its own, so bound it in the app (the ESP-Hosted's RPC gives up by
  itself). The HTTP's 30 s with no byte count only once the reading goes on. The cloud gives each URL the time of the
  artifacts before it at 8 KiB/s, beyond the base: a rate below that may let the app's URL expire (`http` 403) and fail
  the release. Measured on 22/11 on a P4 v3.2 with the C6 on the ESP-Hosted 3.0.6 (the 1.4 MB image from the LAN,
  pieces of 1,400 B): 42 to 110 KiB/s handing it to the C6, against 89 to 232 KiB/s downloading only; the 3.0.6's
  `begin` takes ~1.8 s (it erases the whole slot).
- **"Already here".** With `ax_have` saying the destination already holds that SHA-256 (the image's as published, the
  whole file), the board downloads only the signed header and goes on.
- **Errors.** An answer other than 0 from `ax_begin`, `ax_write` or `ax_end(true)` fails the release (`flash`, the code
  in the `FW_DETAIL`, the attachment's name in the `TEXT`).
- **Mixed names.** A name to which `ax_capacity` returns 0 goes to its partition, as in the 1.7.0.

**When to activate the coprocessor.** Only after the new image confirmed itself
(`esp_ota_mark_app_valid_cancel_rollback`, in Rust `devui_ota::mark_valid`, or the SDK's confirmation). The ESP-Hosted's
`activate` restarts the P4; before the confirmation, that restart would revert the new image. The record says what to
do:

```c
devui_ota_ax_info_t a;
if (devui_ota_state() != DEVUI_OTA_CONFIRMING &&               /* already confirmed */
    devui_ota_attachment_info("c6", false, &a) == ESP_OK && !c6_runs(a.sha256)) {
    c6_activate(a.sha256);   /* the image the ax_* already wrote into the C6's free slot */
}
```

**The restart after activating** (proved on a board on 22/11): after the `activate`, the C6 restarts, the
transport drops, and the ESP-Hosted brings the P4 down with an `abort()`. The result is an abnormal reset and a
coredump of `sdio_write`. Rather than wait for that, restart the P4 on purpose (`esp_restart`, with the reason kept in
the NVS) as soon as the C6 accepts to activate or to go back to the slot before.

Proved on a board on 22/11: the P4 v3.2 with the C6, in the product's releases 6 and 7.
- The `c6` attachment (1,108,208 B) went straight into the C6's free slot during the download, and the C6 was
  activated only after the confirmation.
- In the next release, `ax_have` answered that the C6 already had the image, and only the header came down.

- `devui_ota_attachment_info(name, false, &a)`: the attachment of the image running (the promoted one's while it waits
  for its confirmation, and the confirmed one's afterwards). A release that did not bring that attachment keeps the one
  before (with the older release): the image still expects that coprocessor. Being in the record means the app's
  `ax_end(true)` answered 0, or its `ax_have` said the destination already held the image.
- `devui_ota_attachment_info(name, true, &a)`: the one of the release confirmed before the image running, the way back
  if the new coprocessor does not work (none when that image was flashed by cable).
- `ESP_ERR_NOT_FOUND`: the image flashed by cable, no release, or no attachment of that name.

In Rust, the destination is a `devui_ota::Destination`, handed by `devui_ota::begin_with`, and the record comes from
`devui_ota::attachment_info("c6", false)`.

**The coprocessor's recovery is the app's and its firmware's.** With the ESP-Hosted as it comes, the `end`'s "ready"
stays in the C6's RAM (a reset erases it, and the P4 resets it at every boot), there is no automatic reversion and no
way back to the slot before from the P4. A product that writes the C6 this way needs, in the C6's firmware: to keep in
its NVS that the free slot holds a ready image (the `activate` then counts after a reset); a reversion in the C6's app
(the new image provisional, going back by itself to the slot before when the P4 does not confirm it within a few boots),
since the bootloader of a C6 in the field does not change by a remote update and the bootloader's reversion would need
it flashed again by cable; and a command to go back to the slot before. **The first change** (from a factory C6, without
these, to the product's firmware) does not go by the attachment: it goes built into the app one last time, written and
activated in one cycle, after the confirmation.

## Rust (`devui-ota`)

Since 1.6.0 the OTA has a Rust crate of its own, `bindings/rust/devui-ota`, beside the `devui` binding, in the same thin
layer: a `Result` instead of the codes and closures instead of the C hooks. It is a crate, and not a feature of `devui`,
because `esp-idf-sys` reads the extra components with no regard to features. As a feature, the `devui_ota` component
would go into every Rust app, and the build of one without P-384 and the bundle of CAs would stop compiling. The app
turns the OTA on by depending on the crate **directly** (`esp-idf-sys` reads only the extra components of the root
crate and of its direct dependencies):

```toml
[dependencies]
devui = { path = "<sdk>/bindings/rust/devui" }
devui-ota = { path = "<sdk>/bindings/rust/devui-ota" }
```

The `sdkconfig.defaults` is the C one's: P-384 on, the bundle of CAs, the bootloader's rollback and the table with two
slots ([Turning the OTA on](#turning-the-ota-on)). After `EspDefaultNvsPartition::take()` and before `devui::start`:

```rust
use devui_ota::{Decision, Hooks, Options, Ready};

static KEYS: [[u8; 32]; 1] = [/* the portal's "Public key (hex)", as bytes */];

devui_ota::begin(
    &Options { keys: Some(&KEYS), ..Default::default() },
    Hooks {
        on_offer: Some(Box::new(|o| if newer(o.version()) { Decision::Accept } else { Decision::Refuse })),
        on_ready: Some(Box::new(|_| if busy() { Ready::RestartLater } else { Ready::RestartNow })),
        is_healthy: None, // None: the SDK's default (accept, restart by itself, healthy)
    },
)?;
```

**The hooks run in the SDK's task**, as `devui`'s callbacks: short and never blocking. Read what the app keeps (an
atomic "the car is moving") rather than ask another task. The `Decision` is `Accept`, `Defer { retry_after_ms }` (the
cloud offers it again later, with no limit on how many times) or `Refuse`; the `Ready` is `RestartNow` or
`RestartLater`, and then the app calls `devui_ota::restart_now()` when it can. The `Offer` has `release`, `version()`,
`security_version`, `size`, `sha256` and `key_id`, and the board takes only an image whose signed header has these same
values, checked before the first byte written: a decision on the offer is a decision on signed data. For "never an
older version", refuse in `on_offer`; the floor of `security_version` the SDK keeps by itself.

`devui_ota::progress()` gives the phase, the bytes and the percentage for a screen, from any task.
`devui_ota::mark_valid()` is the confirmation by the app itself (`esp_ota_mark_app_valid_cancel_rollback`), for a device
that may stay without the cloud after an update and must not go back to the image before at the deadline with no
`HELLO_ACK`: a `VALID` image counts as applied ([The confirmation and its deadline](#the-confirmation-and-its-deadline)).
The fields `confirm_ms` and `confirm_deadline_ms` of the `Options` are the C ones. The example
[`examples/rust`](../examples/rust/README.md) uses all of this with `DEVUI_OTA_KEY`.

## Arduino-ESP32

The Arduino library carries the same `devui_ota`, built inside the core 3.3 (which brings the ESP-IDF 5.5): the HTTPS
download, the writing of the inactive slot, the read back, the confirmation and the rollback are the ones above. The
key comes in hex, as the portal shows it, and the OTA is turned on before `DevUI.begin`:

```cpp
#include <DevUI.h>
#include <DevUIOta.h>

devui_ota_hooks_t hooks = {};          // on_offer, on_ready and is_healthy, all three optional
hooks.is_healthy = healthy;
DevUIOta.begin("<the portal's Public key (hex)>", &hooks);
DevUI.begin(cfg);                      // cfg.fw_version: the version the release carries
```

**With a [schema](esquema.md),** the order is the same: `DevUIOta.begin` comes before `thing.begin`, which takes the version at the end. In C, on ESP-IDF, `devui_ota_begin`
comes before `home_begin`, and the version is the project's `PROJECT_VER`.

```cpp
DevUIOta.begin("<the portal's Public key (hex)>");
thing.begin("pk_...", "1.1.0");        // the version the release carries
```

`DevUIOta.begin` refuses with `ESP_ERR_INVALID_ARG` (and says it on the serial) a text that is not a key: fewer or more
than 64 hex characters, only zeros, a key twice in the ring. The whole ring (up to 4, after a rotation) goes in
`DevUIOta.begin(keys, n, &options)`. `DevUIOta.restartNow()` and `DevUIOta.state()` are `devui_ota_restart_now()` and
`devui_ota_state()`; `DevUIOta.progress()` is `devui_ota_progress()` and `DevUIOta.percent()` the percentage alone
(1.2.0). The example is [`arduino/examples/Ota`](../arduino/examples/Ota/README.md).

What changes from the ESP-IDF:

- **The partition table is the SDK's**, the `partitions.csv` the package puts in each example's folder (on PlatformIO,
  `board_build.partitions` with the package's `extras/partitions.csv`): two app slots. The core's default table has two
  slots as well, but not the key's partition `devui` ([Arduino](arduino.md)).
- **The core 3.3's bootloader already has rollback** (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` in the core's prebuilt
  libraries): every board flashed by the core 3.x goes back by itself from an image that dies before confirming.
- **The core would confirm the new image by itself.** The core's `initArduino` calls
  `esp_ota_mark_app_valid_cancel_rollback()` at the boot, before `setup()`, unless the app overrides the weak function
  `verifyRollbackLater()`. The library overrides it: it returns `true` while an image the SDK's OTA promoted waits for
  the SDK's confirmation (the record `devui.fw_pend` in the SDK's NVS), and `false` in any other case, so an image that
  came another way (the app's own `Update`, ArduinoOTA) is still confirmed by the core as before. Without this override
  the health check would decide nothing: the poison that dies after the boot would never go back. A sketch with its own
  `verifyRollbackLater()` does not link (a repeated definition): take its own out.
- **Every new image keeps `DevUIOta.begin`.** What confirms the new image is the SDK's OTA, and `DevUIOta.begin` is
  what turns it on. A release without it does not confirm itself the right way: built with the Arduino IDE, no one
  confirms it and it goes back to the one before at the next restart; built with PlatformIO, the core confirms it at
  the boot, with no health check, and the board is left without OTA (the next release only by cable).
- **The curve P-384 and the complete bundle of CAs come in the core's libraries**
  (`CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED` and `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL`), and the recipe of
  [ESP32 without PSRAM](esp32-sem-psram.md) does not turn them off. A `custom_sdkconfig` that turns them off leaves the
  build with a warning and `DevUIOta.begin` refusing with `ESP_ERR_NOT_SUPPORTED`: without them the firmware does not
  download. The minimal bundle of CAs (`CONFIG_DEVUI_OTA_CA_MINIMAL`) does not exist on Arduino.
- **The confirmation's deadline** is the same, 10 minutes; another goes by `-DCONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S=900` in
  the build, or in the options' `confirm_deadline_ms`.
- **The channel mode's stall** is the same as well, 30 s ([Stalls in the channel mode](#stalls-in-the-channel-mode));
  another goes by `-DCONFIG_DEVUI_OTA_STALL_S=60` in the build, or in the options' `stall_ms`.
- **The version** the fleet shows is the sketch's, `cfg.fw_version`. An image of the Arduino IDE (and of `arduino-cli`)
  carries in its `esp_app_desc_t` the version of the core's libraries (on 3.3.12, `6671d0b`), the same in every
  sketch: the release asks for `--version`. One of pioarduino with `custom_sdkconfig` (the recipe of the ESP32 without
  PSRAM) carries the project's, `1` by default, and the release takes only that one: `--version 1`, or the project's
  version in the `custom_sdkconfig` (`CONFIG_APP_PROJECT_VER_FROM_CONFIG=y` and `CONFIG_APP_PROJECT_VER`).
- **Two TLS sessions during the download.** On the core 3.3.12 the SDK online costs ~82 KB of heap, ~41 KB of which are
  the fixed buffers of one TLS session (16 KB in and out), and the download's session asks as much again. Measured
  with an image of 1.2 MB, 8-bit heap (the S3 on a local network, the ESP32 in the production):
  - S3 without PSRAM, the core as it comes: ~70 to 75 KB less than online; the lowest 92 to 97 KB;
  - **classic ESP32 without PSRAM, the core as it comes: ~78 KB free online and a lowest of 15.6 to 18.3 KB in the
    download.** It passes, with no margin left for the app;
  - the same ESP32 with the recipe of [ESP32 without PSRAM](esp32-sem-psram.md): ~131 KB free online and a lowest of
    69 KB.

  On a classic ESP32 without PSRAM, use the recipe (dynamic buffers): it serves the download's session too. On the
  ESP-IDF, with dynamic buffers, the lowest was 172 KB on the ESP32 and 87 to 113 KB on the C3.
- **The channel only, for an app that leaves no heap for the second session** (0.5.0). The download by the URL costs
  ~62 KB even with the recipe (131 → 69 KB). An app that already uses much of that heap (a screen, LVGL, another HTTPS
  client) runs out of memory in the middle of the download (`alloc(...) failed` in the mbedTLS, and the update fails
  with `rede`). With `channel_only = true` in the options, the board stops announcing the URL mode in the `HELLO` and
  the cloud offers by the **channel mode**, as on the ESP8266: the bytes come over the SDK's own connection
  (`FW_WANT`/`FW_CHUNK`, the `window`, 4,032 B by default) and no other TLS session opens. The rest is the URL mode's:
  the header checked before the first byte, the inactive slot, the read-back with the SHA-256 and the signature, the
  confirmation and the rollback. The download is slower than by the URL, since each piece waits for the credit.
  Measured on 18/11 through the production, on a classic ESP32 without PSRAM with the recipe and an app with a screen
  (LVGL), an image of 1.65 MB with the default window: ~62 KB free online, a lowest of 14.3 KB during the download and
  237 s from the acceptance to the image ready (~7.1 KB/s, home Wi-Fi); confirmed 60 s after being back online. On the
  same board, by the URL, the lowest reached 7.4 KB and the download failed for memory.

  ```cpp
  devui_ota_options_t opt = {};
  opt.channel_only = true;
  const char *ring[] = {"d75a98...511a"};
  DevUIOta.begin(ring, 1, &opt);
  ```

  On the ESP-IDF it is the same field, in `devui_ota_begin`. The options' new fields are zero by default: whoever does
  not turn `channel_only` on keeps the URL mode.

What the OTA adds to the example, measured on the core 3.3.12's build (the same sketch with and without the calls of
`DevUIOta`): +126 KB of flash on the ESP32 and +130 KB on the C3 (almost all of it the HTTP client and the bundle of
CAs, 69 KB; on the ESP-IDF, from +133 to +141 KB), and 1.6 KB of static RAM.

## ESP8266

The ESP8266 receives the firmware **over the SDK's own connection**: there is no memory for a second TLS
session that checks the server. The cloud sends the artifact in pieces of up to 1,008 B (`FW_CHUNK`), which the board
asks for with `FW_WANT` (the offset and the credit, four pieces at a time by default; the options' `window` changes it),
and the core 3.1.2's `Updater` writes the image in the free space below the file system. At the next restart, the
core's `eboot` copies it to the start of the flash, over the old one. The API is the ESP32's (`DevUIOta.begin` with the
key in hex), and so is the example.

**What stays the same:** the header's Ed25519 signature is checked before the first byte written (the same Monocypher
as the ESP32's, on the port's stack of 7 KB, not on loop()'s 4 KB; 140 ms at 160 MHz, 280 ms at 80 MHz); the image's
SHA-256 is checked as it streams and again **reading back the copy written** (with the byte 2, the flash mode the
`Updater` rewrites, given back to the image's), with the signature once more, **before `Update.end()`**. Without the
`end` the `eboot` copies nothing: a wrong signature, a copy that does not check or a drop before the end leave the
board as it was. The anti-downgrade floor (`security_version`) lives in the SDK's sector of the flash (0x3FA000), the
board key's, out of the reach of the `Updater`, the file system and the app's EEPROM; the factory reset keeps it, and it is tied to the product's keys as on the ESP32 ([The security floor](#the-security-floor)). The
brake is the same (three failures in a row, whatever failed, suspend the release on the board).

**What is lost:**

| | ESP32 | ESP8266 |
|---|---|---|
| A new image that dies | goes back by itself to the one before | **does not go back**: after the copy the one before no longer exists; only the cable fixes it |
| Confirmation | reconnected, 60 s, `is_healthy` | `aplicada` at the new image's first `HELLO_ACK`; `is_healthy` is **never called** |
| Power cut before the `end` | stays on the image it had | the same |
| Power cut after the `end`, before the restart | the new image boots | the `eboot`'s command (in the RTC's memory) is lost: the board stays on the one before, and the cloud gets `falhou` (`interrompido`) |
| Power cut during the `eboot`'s copy | does not apply | **may need the cable**: the copy takes ~6.3 s (470 KB) and the `eboot` does not resume it; what is left at the start of the flash is a mixture of the two images. In 3 of 4 cuts measured the board went into a restart loop and only came back by cable; in the other the mixture ran (the two images differed in 6 bytes), the board reported `falhou` (`interrompido`) and the next offer mended it. The identity (the SDK's sector) survived all four |
| The `HELLO` | `FW_CAPS` with URL and rollback | `FW_CAPS` with the channel and **no rollback**; the portal marks "ESP8266: no automatic way back" |

So, on the ESP8266:

- **the new image has to keep the SDK up and `DevUIOta.begin`**: the SDK is what brings the next OTA. A release that
  does not connect to the cloud, or that does not turn the OTA on, only leaves by cable;
- **the rollout to the fleet needs a pilot board**: the same release applied and confirmed first on a board
  the maker chooses;
- **the flash layout needs free space**: `eagle.flash.4m1m.ld` (the PlatformIO's default for the `nodemcuv2` and the
  `esp12e`) or `4m2m` (the Arduino IDE's default). On `4m3m` (and `2m1m`) the file system starts where the sketch's area
  ends, the board announces `FW_SPACE` 0 and refuses every offer with the reason `espaco`.

Care:

- **After flashing by cable, press reset** (or power it off and on): the board that leaves esptool is still in the
  flashing mode, and the `Updater` refuses (`UPDATE_ERROR_BOOTSTRAP`).
- The core's `Update.begin` turns the Wi-Fi's power saving off (`wifi_set_sleep_type(NONE_SLEEP_T)`), and it stays so.
- Do not use the core's `Update` in the app during an SDK's OTA: one writer of the free space (the SDK refuses the
  offer with another under way, and your `Update.begin` refuses while the SDK writes).
- The board recognizes the image it runs by the SHA-256 of the sketch in the flash: at the boot of a board that already
  did an OTA this takes, for 400 KB, 0.45 s at 160 MHz and 0.84 s at 80 MHz (the read back, measured).
- The OTA's state takes ~190 B of the SDK's sector per OTA; a board with an owner compacts the sector once every twenty
  OTAs or so, and a power cut exactly during that compaction costs the identity (the single sector's risk as ever,
  [ESP8266](esp8266.md)).

What the OTA adds, measured on the core 3.1.2's build (the same sketch with and without the calls of `DevUIOta`, layout
4m1m): +47 KB of flash and 4.7 KB of static RAM. Up to the SDK 1.32.2 it was 1.6 KB more of RAM: the two tables that
check the signature now stay in the flash. During the download, the `Updater` takes 4 KB more of the heap (the buffer of one sector). A
sketch without the OTA carries none of this.

The channel's window (the options' `window`, in bytes) is four pieces (4,032 B) since 0.4.0. Measured on 16/11 through
the production, on an ESP-12F at 160 MHz, an image of 473 KB: with 1 piece, 99 s from the acceptance to the image
ready (~4.7 KB/s) and 12,256 B of heap at the lowest; with 2, 73 s and 11,360 B; with 4, 57 s (~8.3 KB/s) and
11,088 B. A sketch with little heap to spare goes back to one piece with `window = 1008`.

With the SDK 1.13.0, which leaves more heap free while the connection is open ([ESP8266](esp8266.md#memória)),
measured on 27/11 through the production in a real app (a thermostat with a web server, mDNS, WiFiManager and the OTA,
with the send queue and frame at 768 B), at 160 MHz, an image of 611 KB with the window of four pieces: 75 s from the
acceptance to the image checked (~8.1 KB/s). The heap free was 17.2 KB with the connection open and, at the lowest of
the download, 9.7 KB; the longest interval between two turns of `loop()` stayed between 72 and 92 ms.

## The offline keys

Without OTA, the firmware's endpoint and roots of trust change only by an order signed by the platform's offline keys.
With the OTA on, the cloud signs the firmware, and a new firmware may bring another
endpoint and other roots without that order. This was accepted and recorded: the OTA is optional per product,
and whoever does not turn it on keeps the guarantee of the offline keys. The portal warns at the product's first
release, and the product's declaration of conformity says which of the two it is.

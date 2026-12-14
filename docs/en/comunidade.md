# Community projects

A community project is a ThingFace product open to anyone: its firmware shows in the catalog
(`app.thingface.com/comunidade`) and any user flashes it on their own board through the USB cable, in the browser, and
the board joins their account already paired. The installed boards are sponsored by ThingFace while the project is
open: they count in no one's plan.

## What the firmware needs

1. **The flash pack** in at least one release (see "Flashing through the cable" in [ota.md](ota.md)): whoever installs
   gets the whole board erased and flashed from scratch.
2. **The Wi-Fi over the serial (Improv)**, so the portal gives the board its network right after flashing. Without
   it, the portal shows the "How to set up the Wi-Fi" text of the project's card and waits for the pairing code on the
   serial.
3. **No factory identity** (`CONFIG_DEVUI_FACTORY_ID`) and no Wi-Fi hardcoded.
4. **The release profile** (`CONFIG_DEVUI_TRUST_RELEASE=y`, `gw-v1.thingface.com` and the production roots), with no
   endpoint, port or `ca_pem` of its own: the installed board is a production board. The dev profile (the SDK's staging
   roots) does not close the connection on an erased board, and a `ca_pem` in a release build makes `devui_start`
   refuse (`ESP_ERR_NOT_SUPPORTED`); either way the board joins the Wi-Fi, does not reach the cloud and creates no
   pairing code. For the SDK's examples, build from a clean checkout: a local `main/ca.pem` (outside git) goes into the
   build.

### ESP-IDF: the `devui_improv` component

The component is in `ports/esp-idf/devui_improv` (in the Registry, `thingface/devui_improv`, of the same version as
`thingface/devui`). After `esp_wifi_start` (station mode):

```c
#include "devui_improv.h"

static void on_event(const devui_event_t *ev, void *arg)
{
    devui_improv_on_event(ev); /* the pairing code and its link go to Improv */
}

void app_main(void)
{
    /* ... esp_netif_init, esp_event_loop_create_default, esp_wifi_init, esp_wifi_start ... */
    devui_improv_start(NULL); /* or a function for the serial's other lines */
    /* ... devui_start with on_event ... */
}
```

In `main/CMakeLists.txt`, `REQUIRES devui devui_improv`. The name the board gives in "device information" is
`CONFIG_DEVUI_IMPROV_DEVICE_NAME`. The `examples/led` example uses the component.

### Arduino: `DevUIImprov`

```cpp
#include <WiFi.h>
#include <DevUI.h>
#include <DevUIImprov.h>
#include "devui_bundle.h"

void onEvent(const devui_event_t *ev, void *) { DevUIImprov.onEvent(ev); }

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);
  WiFi.begin();                       // the network given before by Improv, kept by the core
  DevUIImprov.begin(Serial, "My relay");
  DevUI.onEvent(onEvent);
  DevUI.begin(DEVUI_BUNDLE, "1.0.0");
}

void loop() { DevUIImprov.loop(); }
```

The whole example is `arduino/examples/Instalavel`. It works on the ESP8266 too (with `ESP8266WiFi.h`).

## Publishing

1. Publish the release with the pack: `devui firmware publish ... --flash-pack <build folder>` (or the pack later, in
   the product's Firmware tab).
2. In the console, open the product, **Community** tab: the visibility (private, by link, public), the install
   release, the card (short description, target board, how to set up the Wi-Fi, external link), the account's public
   name and the community clause of the developer terms.
3. The tab says what is still missing: a paid plan, the e-mail verified, a second factor, the release with a pack,
   "QR only" off, the key's minimum protection at 0, the public name and the clause.

"By link" is for testing: the project does not show in the catalog, and whoever has the link the tab shows installs it.

## What happens to the installed boards

- The board belongs to whoever installed it: they use, invite, transfer and remove it like any other.
- It receives the updates you roll out on the product; the owner can always defer each one.
- You see the fleet (the identifier, online, the version, the health), never who the owner is nor the data.
- Setting the project back to private closes new installs; the installed boards keep working, but start counting in
  each owner's plan, who gets an e-mail.
- Each sponsored board has 300 MB of traffic a month; past that, it slows down (4 KB/s) until the month turns.

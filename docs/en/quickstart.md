<!-- pt-BR: d5e15297965daacc -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# From zero to the LED on your phone

You are going to connect a board to the internet and light its LED from your phone, from anywhere. It takes three short files: one says
what the board has, one is the program and one is the page.

The guide works for the **Arduino IDE**, **PlatformIO** and **ESP-IDF**. The steps are the same; where one differs, there is a part for
each. Choose the one you already use. If this is your first, start with the Arduino IDE.

## What you need

- **A board:** ESP32, ESP32-S3, ESP32-C3, ESP32-C6 or ESP8266, with 4 MB of flash or more. The common development boards have it.
- **A USB data cable.** A charge-only cable will not do: the board turns on, but the computer does not see it.
- **A 2.4 GHz Wi-Fi network** with internet. These boards do not see 5 GHz networks.
- **A free ThingFace account:** create it at <https://app.thingface.com>.
- **The program that flashes the board, already installed:**
  - Arduino IDE 2, with the board package **esp32** 3.3 or, for the ESP8266, **esp8266** 3.1.2;
  - or PlatformIO Core 6.2 or newer;
  - or ESP-IDF 5.5.5.

## 1. The three files

### What the board has: `light.json`

Your board has a light, which is on or off. That is all you write:

```json
{
  "format": 2,
  "name": "light",
  "version": 1,
  "fields": [
    {"name": "lit", "type": "bool", "set": "operator"}
  ]
}
```

This file is called a **schema**. `bool` is a yes-or-no value. `"set": "operator"` lets the page change the value; without that
part, the page only shows it.

### The program

**In the Arduino IDE and on PlatformIO**, in C++:

```cpp
#include <WiFi.h>              // on the ESP8266: ESP8266WiFi.h
#include <ThingFace.h>
#include "devui_bundle.h"      // generated: your page
#include "light.h"             // generated: your schema

const int LED = 2;

void setup() {
  pinMode(LED, OUTPUT);
  WiFi.begin("network-name", "network-password");
  thing.begin(DEVUI_BUNDLE);
}

void loop() {
  digitalWrite(LED, thing.lit);     // the phone may have changed it
  thing.loop();
}
```

**On ESP-IDF**, in C, in `main/main.c`:

```c
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "protocol_examples_common.h"
#include "light.h"             /* generated: your schema */

#define LED GPIO_NUM_2

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(example_connect());    /* the Wi-Fi */

    gpio_reset_pin(LED);
    gpio_set_direction(LED, GPIO_MODE_OUTPUT);
    ESP_ERROR_CHECK(light_begin(&light, NULL));

    for (;;) {
        gpio_set_level(LED, light.lit);    /* the phone may have changed it */
        light_loop(&light, 20);            /* serves the requests and sleeps for up to 20 ms */
    }
}
```

In the Arduino IDE, two lines are different: there is no `devui_bundle.h`, and `begin` takes your product's key. The portal hands you the program like that, in step 3.

Notice what is **not** there: receiving messages, reading JSON, answering, telling the other screens. `thing.lit` is a variable. When
someone touches the phone, it changes; when it changes, every open screen shows it.

**The LED's pin depends on the board:**

| Board | In the program |
|---|---|
| ESP32 DevKit | `LED = 2`, as it is. The original DevKitC has no LED: connect one to pin 2, with a 220 Ω resistor |
| ESP32-S3, C3 and C6, in the Arduino IDE or on PlatformIO | `LED = LED_BUILTIN`. If nothing lights up on an S3, connect a common LED to a free pin: in some versions of the board the LED is on another pin |
| NodeMCU (ESP8266) | `LED = 2`, and `!thing.lit` in place of `thing.lit`: its LED works the other way around |
| ESP32-S3, C3 and C6, on ESP-IDF | the LED of these boards is RGB and needs other code: to start, connect a common LED to a free pin |

### The page: `web/index.html`

```html
<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Light</title>
<link rel="stylesheet" href="/_devui/lib/thingface-ui@1/thingface-tokens.css">
<link rel="stylesheet" href="/_devui/lib/thingface-ui@1/thingface-ui.css">
</head>
<body>
<main class="tf-page">
  <h1 class="tf-title">Light</h1>
  <label class="tf-row">Turn on <input type="checkbox" role="switch" class="tf-switch" tf="lit"></label>
  <p>Now: <strong tf="lit" tf-true="on" tf-false="off">waiting for the board</strong></p>
</main>
<script type="module">
  import { connect } from '/_devui/v1.js';
  import light from './light.js';  // generated: your schema
  await connect(light);
</script>
</body>
</html>
```

`tf="lit"` ties the element to the field `lit`. On the switch, it shows and changes. In the text, it only shows. The two `<link>` lines are
optional: they give the page [ThingFace's colors](aparencia.md), in the light and in the dark theme.

## 2. Set up the project

### Arduino IDE

1. In **Tools > Manage Libraries**, search for **ThingFace** and install the one by ThingFace, version 1.33.0 or newer.
2. Create a folder called `web` on your computer and save the page in it, as `index.html`.

Leave the program and `light.json` for now: the portal hands you both, ready, in step 3.

### PlatformIO

In a new folder, create `platformio.ini`:

```ini
[env:esp32dev]
platform = https://github.com/pioarduino/platform-espressif32/releases/download/55.03.312-1/platform-espressif32.zip
board = esp32dev
framework = arduino
board_build.partitions = .pio/libdeps/esp32dev/ThingFace/extras/partitions.csv
monitor_speed = 115200
lib_deps = thingface-com/ThingFace
```

Put the C++ program in `src/main.cpp`, `light.json` at the root and the page in `web/index.html`. Replace the network's name and password.

For another board of the ESP32 family, change only `board` (for example, `esp32-s3-devkitc-1`); the name in brackets can stay. For the
ESP8266, the platform and the flash are different: copy the `platformio.ini` of
[`Hello8266`](../arduino/examples/Hello8266/README.md#2-criar-o-projeto-do-platformio) (in Portuguese).

### ESP-IDF

In the ESP-IDF terminal:

```sh
idf.py create-project light
cd light
idf.py add-dependency "thingface/devui"
```

Delete the `main/light.c` the command created and put the C program in `main/main.c`, the schema in `main/light.json` and the page in
`main/web/index.html`. Then make these three files look like this:

**`main/CMakeLists.txt`**

```cmake
idf_component_register(SRCS "main.c"
                       PRIV_REQUIRES nvs_flash esp_netif esp_event esp_driver_gpio)
devui_add_schema(light.json)
devui_add_bundle(web)
```

`devui_add_schema` generates the schema's code; `devui_add_bundle` puts the page in the firmware.

**`main/idf_component.yml`**: add the Wi-Fi of ESP-IDF's examples to the dependencies.

```yaml
dependencies:
  thingface/devui: "*"
  protocol_examples_common:
    path: ${IDF_PATH}/examples/common_components/protocol_examples_common
```

**`sdkconfig.defaults`**, at the root, with your network:

```
CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="managed_components/thingface__devui/partitions.csv"
CONFIG_ESP_MAIN_TASK_STACK_SIZE=5120
CONFIG_EXAMPLE_WIFI_SSID="network-name"
CONFIG_EXAMPLE_WIFI_PASSWORD="network-password"
```

The `STACK_SIZE` line gives `app_main` more memory: with the ESP-IDF default, little is left for your code.

## 3. Generate the code

Two files come out of `light.json`: `light.h`, for the board, and `light.js`, for the page. You never edit either of them.

The page lives in different places. On PlatformIO and ESP-IDF, it is flashed to the board, together with the program. In the Arduino IDE, it stays in the cloud: to change it,
you publish it again, without flashing the board.

**PlatformIO and ESP-IDF:** there is nothing to do. The build generates everything, and again when `light.json` or the page change. Go to step 4.

**Arduino IDE:** the portal publishes the page and hands you the rest in a `.zip`. You install nothing else. Do this on the computer:

**Prepare the account and the product,** only once:

1. Sign in at <https://app.thingface.com>. In the upper right corner, open **My account** and choose **Account**. In **Capabilities**, click
   **Request Developer** and accept the terms. It is free and takes effect right away.
2. Open <https://console.thingface.com>. In **Products**, click **Create product** and give it a name, such as "Light". Then open it.

**Build the schema, publish the page and download:**

3. On the product's **Schema** tab, click **Build the schema**, type the name `light` and click **Build**.
4. Under **State**, click **Field**. The name is `lit`; in **What it is**, leave **Yes or no**; in **Who can change it**, choose **Operator**. Click
   **Done**. It is the same `light.json` of step 1, without writing JSON.
5. Click **Download for Arduino**. In **Choose the folder**, point to your `web` folder and click **Publish the page**.
6. Leave **First time** selected and click **Download light.zip**.

**Put it in the Arduino IDE:**

7. Unzip `light.zip` in the folder of your sketches, which is usually `Documents/Arduino`. Check that you did not end up with one `light` folder inside the other.
8. Open `light.ino`. It is almost the program of step 1: replace `"network"` and `"password"` with those of your Wi-Fi and add the three lines of the
   LED: `const int LED = 2;`, before `setup`; the `pinMode`, in `setup`; and the `digitalWrite`, at the start of `loop`. The `thing.begin` line is already
   right, with your product's key (`pk_...`).
9. **Only on the ESP32 family:** choose **Tools > Partition Scheme > "Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)"** and leave in the folder the
   `partitions.csv` that came in the `.zip`. It sets aside the place where the board keeps its identity.

**Changed only the page?** Click **Download for Arduino** again, point to the `web` folder that is inside the sketch and click **Publish the page**. That is it: it applies to
all the boards of the product, with nothing to download or flash.

**Changed the schema?** Do the same and go on: choose **I have the sketch**, download, copy the files over the previous ones and flash the board. Your `light.ino` is not in
the `.zip`, and nothing you wrote in it is lost.

Prefer the terminal? The commands are in [The schema](esquema.md#generating-the-code).

## 4. Flash

Plug the board into USB and replace `PORT` with its own: `COM<n>` on Windows (the number is in Device Manager); `/dev/ttyUSB0`
on Linux; `/dev/cu.usbserial-…` on macOS.

- **Arduino IDE:** in **Tools**, choose the board and the port. Click **Upload** and open the **Serial Monitor** at **115200**.
- **PlatformIO:** `pio run -t upload -t monitor --upload-port PORT --monitor-port PORT`. On Windows, use PowerShell.
- **ESP-IDF:** `idf.py set-target esp32` (or `esp32s3`, `esp32c3`, `esp32c6`) and `idf.py -p PORT flash monitor`.

In a few seconds a line like this shows up:

```
devui: pair code K7Q2-M9XD ttl=598
```

`K7Q2-M9XD` is your board's code; yours will be different. It is valid for 10 minutes, and the board shows a new one before it expires.

## 5. Pair

Pairing is saying that the board is yours. You do it only once.

1. On your phone, open <https://app.thingface.com> and sign in to your account.
2. In **Devices**, tap the **+** button and choose **Ready board**.
3. Type the code and tap **Continue**.
4. Check that the code on the screen is the one the board showed, give the board a name and tap **Pair**. If the portal asks for your password
   again, it is a protection: type it and confirm.

## 6. Light the LED from your phone

In **Devices**, tap the board's name. Your page opens, with the **Turn on** switch. Tap it: the LED lights up, and the text becomes
**Now: on**.

Turn off your phone's Wi-Fi and try over the mobile network: it works the same. Open the same page on the computer: both screens change together.

**In the Arduino IDE,** the portal also shows what the board sends, without your page: at <https://console.thingface.com>, open the product, the **Schema** tab, the schema `light` and,
in it, the **Test** tab. If the value changes there and not on the page, what is left to fix is in the page.

**Done.** The board is on the internet, with your page, behind your login.

## 7. A button on the board lights it too

The way back is the same: the program changes the variable, and the screens show it. Use the board's **BOOT** button (on the NodeMCU, **FLASH**),
which is on pin 0. On the C3 and the C6, it is 9.

In the Arduino IDE and on PlatformIO, `loop` becomes:

```cpp
const int BUTTON = 0;                // in setup(): pinMode(BUTTON, INPUT_PULLUP);

void loop() {
  static int before = HIGH;
  int now = digitalRead(BUTTON);
  if (now != before) {
    before = now;
    if (now == LOW) thing.lit = !thing.lit;
    delay(30);                       // the button's contact bounces for a moment
  }
  digitalWrite(LED, thing.lit);
  thing.loop();
}
```

On ESP-IDF, it is the same idea, with `gpio_get_level`. `light_loop(&light, 20)` already makes the program look at the button 50 times a second.

Flash again and press the button with the page open on your phone. The switch moves by itself.

## 8. Add a field

Now the page will count how many times the light was turned on. One more line in `light.json`:

```json
{
  "format": 2,
  "name": "light",
  "version": 1,
  "fields": [
    {"name": "lit", "type": "bool", "set": "operator"},
    {"name": "times", "type": "uint16"}
  ]
}
```

Two in `loop`, before `thing.loop()` (on ESP-IDF, with `light.` in place of `thing.`):

```cpp
  static bool was = false;
  if (thing.lit != was) { was = thing.lit; if (was) thing.times++; }
```

And one on the page:

```html
  <p>Turned on <span tf="times">0</span> times.</p>
```

**In the Arduino IDE,** the line of `light.json` is made in the portal: on the **Schema** tab, a new **Field**, with the name `times`, **Whole number**, minimum 0 and
maximum 65535. Put the page's line in the sketch's `web/index.html`, publish the page and download again, as at the end of step 3. Until you flash the board, the controls of
the page stay locked: the page is already the new one, and the program is still the old one.

Flash again (step 4). The board stays paired. This field has no `"set"`, so the page only shows it.

## If something did not work

The messages of the build come in Portuguese, and are quoted here as they appear.

| What you see | What to do |
|---|---|
| `light.h: No such file or directory` | in the Arduino IDE, open the `light.ino` inside the folder that came in the `.zip`: step 3. On PlatformIO, `light.json` must be at the root of the project or in `src/`. On ESP-IDF, the line `devui_add_schema(light.json)` is missing |
| `esquema recusado: light.json: ...` ("schema refused") | there is a mistake in `light.json`: the message says the field and the reason. In the portal, what is left to fix shows under **Check** |
| `o SDK do ThingFace instalado não conhece o esquema: atualize o SDK` ("the installed SDK does not know the schema: update it") | update the ThingFace library, or the `thingface/devui` component |
| `light.h foi gerado para outra versão do SDK` ("generated for another version of the SDK") | the library was updated afterwards. In the Arduino IDE, download the files again from the portal: end of step 3 |
| nothing on the serial, or only strange symbols | the monitor must be at 115200; then press the board's reset button. On the S3, the C3 and the C6, use the USB connector marked UART, if there are two, or turn on **Tools > USB CDC On Boot** in the Arduino IDE |
| no pairing code | check the network's name and password, and that it is a 2.4 GHz one |
| the board shows as **Offline** | right after pairing, it is normal for a few seconds. If it goes on, look at the serial |
| the portal says the product **has not published an interface yet** | in the Arduino IDE, the page is still to be published: step 3, in **Download for Arduino**. If the page is flashed to the board, choose **On the device** on the product's **Overview** tab, under **The boards' interface**, and press the board's reset button |
| the switch is locked | the board has no connection, you may only view this device, or the board and the page were generated from different versions of `light.json`: repeat steps 3 and 4 and open the page again |
| the switch moves, but the LED does not | it is another pin: see the table in step 1 |
| the LED is lit when the page says "off" | it works the other way around: use `!thing.lit` |

## Next steps

- [The schema](esquema.md): numbers, texts, lists, buttons that trigger an action, charts and versions.
- [Wi-Fi from the phone](wifi-pelo-celular.md): whoever buys your board chooses the network without touching the program (ESP32 family).
- [Appearance](aparencia.md): the ready-made components for your page.
- [Phone features](recursos-do-celular.md): notices, alarms, location and Bluetooth on the phone of who uses it.
- [Remote update](ota.md): flashing a new version over the internet.
- [The CLI](cli.md): changing the page of all the boards of a product without flashing them again.

<!-- pt-BR: 6009980e84cc52e3 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# What changed

The SDK follows semantic versions below 1.0.0 until the launch: MINOR goes up with what is new to whoever uses the SDK,
PATCH with a fix ([The SDK's versions](compatibilidade.md#the-sdks-versions)). A change of documentation only does not
raise the number: its entry stays under "Not versioned yet", in "Documentation", and goes with the next version. The
board sends the version in the `HELLO`, and the portal shows it in the device's health. Each version says the version of
the `devui.1` protocol it speaks; the v1 API is frozen since 16/10/2026, and from now on it only grows by additions
([Compatibility](compatibilidade.md)).

## 1.35.0 (31/12/2026), protocol 1.2

- **Direct channel: closing a connection with data still to send no longer risks bringing the program down.** If the connection closed while the WebRTC library was still counting what was left
  to go, as on a slow network, in a cancelled transfer or when the page connected again, a piece of memory already freed could be used, and the program could crash. It is rare, and
  nothing changes in your code. This is for programs in C, C++ and Rust that use the direct channel, on Linux and on Windows, since the first version with it. Boards were not affected.
- **SDK for computers, for whoever runs the repository's tests:** the length of the tests with random data no longer changes when the computer's clock is set in the middle.
- **The password in a message that was not served is erased too, on boards and on a computer.** 1.34.0 erased the password an action of the [schema](esquema.md) received and served. But when the SDK
  discarded the message, a copy could stay in the connection's memory. Now it is erased too. Nothing changes in your code. Where it could stay:
  - **On a computer:** the page's session had already closed, the message came as text, which the SDK refuses, or the connection dropped in the middle of it.
  - **On the ESP8266:** the page's session had already closed.
  - **On the ESP32 family, in ESP-IDF, Arduino and Rust:** the message came as text, was over the maximum size, or there was no memory to receive it.
  - **What the SDK erases, and what it does not:** it erases the copies it makes of the password that arrives in an action. It does not erase a copy your program keeps, nor the messages your
    program reads by itself. And the device's key stays in memory while the SDK runs, because it uses it to connect.
- **ESP32-C3: the Wi-Fi password no longer stays on the stack after its use.** [Wi-Fi from a phone](wifi-pelo-celular.md) and Improv over the serial already asked for those copies to be erased, but the compiler
  removed part of the erasing, since nothing would read that memory again. Now the compiler keeps it. The other RISC-V chips, such as the ESP32-C6, use the same code and get the same fix; on the ESP32-S3
  the erasing was already in the program. In Improv over serial, on every chip, the last packet received is now erased too. The chip's Wi-Fi keeps its own password, to connect again.
- **Computer, on Linux: a slow network no longer drops the connection of a program that sends a lot.** The system let up to 4 MB wait in the socket and only took more data after a third
  of it had left. On a slow network that could take more than 10 s, and the SDK ended the connection as a stalled send, with it still moving. Now about 16 KB wait there, and a drop loses
  less of what had been accepted. The ThingFace cloud already limits the messages on their way to 16 KB, and with it the case is rare. Boards do not change. Sending
  files uses the same limit. On a network of a few KB/s, the connection may still end this way.
- **The board uses the phone's features:** it sends notices and alerts, and sets alarms that ring even with the board off. This is for the ESP32, the ESP8266, the
  computer and Rust. The product has to declare the feature, and the person has to allow it in the app. While the cloud does not have these features,
  `devui_notify` answers `ESP_ERR_NOT_SUPPORTED`, and the list of alarms comes back with `DEVUI_DB_INVALID`. The guide is [Phone features](recursos-do-celular.md).
  They are not in the Google Play app yet: they get to the phones in a coming version of it.
  - **`devui_notify(text, kind, level, route)`** sends a notice (`DEVUI_NOTICE`) or an alert (`DEVUI_ALERT`), even with nobody with the UI
    open. It goes at most once, and nothing is kept for later. Above the cloud's limit, it answers `DEVUI_ERR_OVER_QUOTA` until the wait
    ends; an alert does not wait for the notices' limit. In the vault mode, only the kind and the level leave the board.
  - **`devui_alarms_set(n, tag, alarm, cb, ctx)`** replaces the board's list of alarms, of up to 64. The SDK asks your code for one alarm at
    a time, and the list never sits whole in the RAM. With a tag, a board that restarts does not send again the list already in force.
    `devui_alarms_get` says the version, the number of alarms and the tag of the list in force. In the vault mode, it answers
    `ESP_ERR_NOT_SUPPORTED`.
  - **The screen a touch opens** goes with or without the slash in front, `"/remedios"` or `"remedios"`, in the notice, the alert and the alarm. It is the same
    [route](rota.md) of your page.
  - **`DEVUI_EV_PHONE`** tells what happened on the phone: an alarm rang, was stopped or snoozed, an alert was stopped, somebody asked for
    help or that request ended. It only comes to a program that sets `DEVUI_OPT_PHONE` in the `options`.
  - **On Arduino:** `DevUI.notify`, `DevUI.alarmsSet` and `DevUI.alarmsGet`. **In Rust:** `notify`, the module `alarms` and `Event::Phone`.
  - **Whoever uses none of it** changes nothing in the code and spends no more RAM. On the ESP8266, the flash grows by 1.1 KB.
- **CLI:** `devui phone push` and `phone get` write and show the phone features the product declares. For the interface of several
  devices, use `--app-product ID` (Application Product) or `--app ID` (an application without one) in place of `--project-key`; only
  `alarm`, `location` and `ble` ([Phone features](recursos-do-celular.md#the-interface-of-several-devices)).

### Documentation

- **Try an action without writing the page:** the guides for the [LED](quickstart.md#6-light-the-led-from-your-phone) and for the [schema](esquema.md#answering) show the portal's **Test** tab, which shows the state live and
  calls the actions on a board of yours.
- **[After an action](api-de-dispositivos.md#after-an-action), in the API:** if the board drops before sending the state, the cloud asks for it when the board is back. The guide says until when and with which limits.
- **A guide and four examples of the phone features:** [the guide](recursos-do-celular.md) goes from the declaration in the product to the common problems. Three examples are for the board, on Arduino:
  [a notice](../arduino/examples/AvisoNoCelular/AvisoNoCelular.ino), [an alert](../arduino/examples/AlertaNoCelular/AlertaNoCelular.ino) and
  [the alarms](../arduino/examples/AlarmesDaPlaca/AlarmesDaPlaca.ino). The fourth is [an interface](../examples/celular/README.md) with an alarm, the location, the call for help and
  Bluetooth, which runs on the computer, with no board nor phone.

## 1.34.0 (30/12/2026), protocol 1.2

- **Whoever uses Rust on ESP-IDF with 1.33.0 needs to update.** With the default configuration, the board did not connect: the release build, which is the normal one,
  refused `casa::begin(c"pk_...")` and `devui::start` with `NotSupported`. Now `Config::default()` goes to the right address, as in C. The defect
  is in the earlier versions too. Whoever already wrote the `host` in the program was not affected.
  - **Check your `build.rs`:** the line `embuild::espidf::sysenv::output();` was missing from the guide, and without it the build fails at the end. It needs
    `embuild` in `[build-dependencies]` ([the guide, corrected, in Portuguese](../bindings/rust/README.md)).
  - **An example ready to flash:** the [house in Rust](../examples/casa-rust/README.md) (in Portuguese), with its page. It builds for the ESP32, the ESP32-S3, the C3, the C6 and the P4; it was proven
    on a board with an ESP32-S3.
  - **The page comes out of the build too:** `devui_build::page("casa.json", "web")`, in `build.rs`, generates `casa.js` and packs the page for the firmware.
  - **When the C of the SDK is left out of the build,** the build stops and says what to check.
  - **To use `thing` in another thread,** give it a stack of 8 KB: ESP-IDF's default of 3 KB is not enough.
- **A program that sends without a pause no longer delays the requests.** With a `devui_send` at every turn of the loop, the board took long to read what came from
  the page: on an ESP32-S3, a request waited up to 5.6 s. Now, with the same messages, it waits up to 0.1 s. This is for the ESP32 family, on ESP-IDF, on Arduino and
  in Rust, and for the computer. The order of the messages is the same, and nothing changes in your code.
- **Passwords no longer stay in the SDK's memory.** When an action of the [schema](esquema.md) receives a password, the SDK already erased the message after its use, but copies could
  remain in the connection's memory and in discarded messages. Now they are erased too: on the ESP8266, on the ESP32 family and on the computer, with
  OpenSSL 3, the one in the ready packages. A copy your program keeps is still up to it.
- **ESP8266: the RAM account of the [schema](esquema.md) showed 48 B too little,** in `home.h` and in `schema gen`. Now it shows the right number; the real use did not change.
- **Direct channel, on Linux: a large message no longer arrives scrambled.** In rare cases, with the machine behind, the page sent more than about 16 KB right at the opening and the program received the message
  with the right size and its content swapped, with no error. Two small messages in a row could also change places. This is for programs in C, C++ and Rust that use the direct channel, since the first version with it.
  Boards and Windows were not affected.
- **SDK for computers:** building the repository in Release with Ubuntu's gcc no longer stops at a false warning of the compiler.

### Documentation

- **Send when the value changes,** not at every turn of the loop: the advice is in the guides for [Arduino](arduino.md) and for the [computer](sdk-de-computador.md), with the reason.

## 1.33.0 (30/12/2026), protocol 1.2

- **The schema: you describe the board in a file, and the SDK takes care of the messages.** A small file says what your board has (the temperature, the
  light that is on) and what it does (open the gate). The board's code and the page's code come out of it. In the program, `thing.light = true` already
  shows the change on every screen, and a tap on the phone changes the same variable. You build no JSON, read no message and do not choose when to send.
  - **How to start:** the [LED guide](quickstart.md) goes from the board in its box to the LED lit from the phone, on the Arduino IDE, PlatformIO or ESP-IDF.
    Then [the schema](esquema.md) shows the rest: numbers, texts, lists, actions with an answer, history and versions. The example
    [Casa](../examples/casa/README.md) ("House", in Portuguese) is ready to flash, on ESP-IDF and on [Arduino](../arduino/examples/Casa/README.md).
  - **Where it works:** on the ESP32 family and the ESP8266, in C++ and in C; in Rust, on ESP-IDF; and on a [computer](sdk-de-computador.md).
  - **Who generates the code:** on PlatformIO and ESP-IDF, the build itself. For the Arduino IDE, the portal: the product's **Schema** tab builds the schema, publishes
    the page and hands over the files ready. On the terminal, [`devui schema`](cli.md#devui-schema).
  - **From another system:** the [API](api-de-dispositivos.md) changes values and calls the actions by the names of the schema.
  - **What does not change:** the board you already have stays as it is, in JSON or with [`devui_publish`](formato-1.md), and its messages are the same, byte for byte.
    Updating the SDK does not turn the schema on: it only counts when your program uses it. Boards of the three kinds live side by side in one product.
- **What it costs,** measured by compiling the same program, a house with a temperature, a lamp and a gate, for Arduino:

  | More in this version, for who changes nothing | ESP32 | ESP32-S3 | ESP8266 |
  |---|---|---|---|
  | In JSON: flash | 456 B | 412 B | 112 B |
  | With `devui_publish` (`DevUI.publish`): flash | 1,212 B | 1,116 B | 896 B |
  | Fixed RAM, in both | 8 B | 8 B | 0 |

  | The same program with the schema, against the one | ESP32 | ESP32-S3 | ESP8266 |
  |---|---|---|---|
  | in JSON: flash | 29,836 B | 27,492 B | 30,412 B |
  | in JSON: fixed RAM | 1,528 B | 1,528 B | 1,184 B |
  | with `devui_publish`: flash | 10,276 B | 9,704 B | 11,028 B |
  | with `devui_publish`: fixed RAM | 416 B | 424 B | 232 B |

  Of the RAM above the one in JSON, 512 B are the history's memory, which the program in JSON does not have.
- **ESP8266 with the remote update: 1,600 B more of free RAM.** The tables that check the firmware's signature were in the RAM; now they stay in the
  flash. The check takes the same time, the firmware does not grow, and nothing changes in your code. This is for whoever uses
  [`DevUIOta`](ota.md#esp8266) on the ESP8266; on the other boards, and without it, nothing changes.
- **Arduino:** compiling with every warning on no longer shows `"/*" within comment` in `devui_wifi_arduino.c`.
- **ESP8266, with the library packed for another server** (`pack_arduino.py --endpoint`): the board ignored that address and looked for the production cloud. Fixed.

### Documentation

- **New guides:** [From zero to the LED on your phone](quickstart.md) and [The schema](esquema.md). The guide that was in the first one's place became
  [The LED example on ESP-IDF](exemplo-led.md), with nothing lost, and the contract's became the [reference of format 1](formato-1.md).
- **The [device API](api-de-dispositivos.md) answers with names in English.** The errors come with the old names beside them, for now; in the list of actions and in the webhooks' body, the change is
  all at once: [what changes for whoever already uses it](api-de-dispositivos.md#what-changes-for-who-already-uses-it). It belongs to the cloud: the firmware does not change.

## 1.32.3 (30/12/2026), protocol 1.2

- **ESP32: a connection that goes silent no longer costs memory.** When the cloud or the network stopped answering without closing the connection, the
  board reconnected by itself, but the memory of the old connection did not come back: about 6 KB each time, until a restart. A board on for a long
  time on an unstable network could run out of memory. Now it comes back, seconds after the switch. This is for ESP-IDF and Arduino, on the whole
  ESP32 family, and the defect is in every version up to 1.32.2. The ESP8266 and the computer do not have it.
  - A drop with the board almost out of memory could also leave behind a message that was arriving in parts. Fixed too.

### Documentation

- [What an error means](confirmacao.md#what-an-error-means): for how long a board that dropped still shows as "Online", with and without the interface
  open, and what becomes of a command that was on the way.
- **The SDK installs by its name on PlatformIO** (`thingface-com/ThingFace`), in the Arduino IDE (`ThingFace`) and on ESP-IDF, without cloning the repository:
  [The Arduino library](arduino.md#installing) and the step by step of [`Hello8266`](../arduino/examples/Hello8266/README.md), in Portuguese.
  On ESP-IDF, `idf.py add-dependency "thingface/devui"` ([Quickstart](exemplo-led.md#2-get-the-example)).
- [The contract](formato-1.md) says clearly who reads the history: a guest invited as an administrator does too.
- **The history is now turned on in the portal,** by whoever edits the product, on the "Messages and history" tab. Before, it had to be requested.
- **Webhook with the history measurements:** when creating a webhook, check "Send the history measurements too", and the cloud sends each
  measurement as soon as it stores it ([the device API](api-de-dispositivos.md#the-historys-measurements)). It belongs to the cloud: the firmware
  does not change.

## 1.32.2 (28/12/2026), protocol 1.2

- **ESP8266: the board now keeps the account's time zone and language,** as the others do. Before, at every start, the local time was only right
  after connecting; with no internet, it came out in the firmware's zone. Now it starts in the account's zone, from the second start with this
  version on.
  - **What changes in your code:** `DEVUI_EV_PREFS` used to come at every start, and now comes only when something changes. If your firmware waits
    for it to learn the zone or the language, also read `devui_get_prefs()` after `devui_start` ([The account's time zone and
    language](preferencias.md)).
  - **Going back to an earlier firmware** is still possible: it does not see this record, and reads the rest as before.
  - When the board is unlinked, the former owner's zone and language are erased from the flash.

## 1.32.1 (28/12/2026), protocol 1.2

- **ESP8266: the account's time zone no longer overflows the sketch's stack.** The SDK applied the zone and called `DEVUI_EV_PREFS` from inside a
  `yield()` of your code. With a large local buffer at that moment, such as that of a web server sending, the board could restart right after
  connecting (`Stack smashing detected` or `Exception (2)`). Both now happen between two `loop()`. The event still comes with the zone already
  applied. If your `loop()` never returns, it does not come: let `loop()` end each turn.

## 1.32.0 (28/12/2026), protocol 1.2

- **[The contract of the screen and the history](formato-1.md), with `devui_publish`** (`DevUI.publish` on Arduino), on the ESP32, on the ESP8266 and
  on a computer. The firmware fills a struct, and the SDK sends by itself only what changed, in binary, without the names of the fields. The same
  contract may say which values become **history**: the board keeps the samples until the cloud confirms them. The history only works once the cloud turns
  it on in the product; without that, the screen works and the samples wait. A firmware that does not call `devui_publish` stays the same, in JSON.
- **New functions:** `devui_publish`, `devui_time_ms` (the cloud's time), `devui_history_status`, `devui_history_flush` and
  `devui_history_give`; and the events `DEVUI_EV_HISTORY_SAMPLE`, `DEVUI_EV_HISTORY_WANT` and `DEVUI_EV_HISTORY_STORED`, for whoever keeps the
  samples in the program itself.
- **CLI:** `devui contract` checks the contract, generates the firmware's header and the page's module, registers the version in the product and
  adjusts the rates with no new firmware ([the CLI](cli.md#devui-contract)).
- **Local mode:** the board also serves `/_devui/contract.js`, the part of the lib that reads the contract, and its copy of `/_devui/v1.js` is up to
  date with the cloud's.
- **`tools/contract-sim`:** a device with a contract on the command line, to test with no board.
- **SDK for computers on 32-bit ARM (armv7):** the Rust crate builds on a board such as the Orange Pi One, where it used to stop at the
  layout tests. There is no ready package for it: [build from the source](sdk-de-computador.md#systems).
- **ESP8266: reconnecting with little memory no longer restarts the board.** With about 6 to 7 KB of free heap when the connection opens,
  reading the certificates ended the program (`Unhandled C++ exception: OOM`). Now the opening fails, the log says `sem memória para a
  abertura`, and the board tries again. The memory the connection needs has not changed.

### Documentation

- **[Route](rota.md), a new guide:** the interface says which screen is open, and the browser's back, forward and F5 and Android's back now work
  inside it. A copied address opens on the same screen, and the app creates a shortcut to it, with the name and the icon the interface
  suggests. In the code, a route is written with no slash at the start: `schedule/2`. In the app, the back and the shortcut exist from version 0.1.17 on. The feature belongs to the page's lib: the firmware does not change, and an interface that does not use it goes on the same.
- **The device's icon:** the `<link rel="icon">` of `index.html`, with a PNG of your `web/` folder, becomes the icon of the shortcut on the
  phone, from version 0.1.17 of the app on ([the measures](rota.md#the-icons-measures)).
- **A new example**, [`examples/rotas`](../examples/rotas/README.md): three screens, an editor and a confirmation window with routes. It runs on a
  computer, with no board (its texts are in Portuguese).
- **The menu on a phone uses the route:** whoever copies the code now gets the back and a shortcut for each tab. **Already copied it?** The old
  menu still works; to get the feature, change only the `<script>`, which is now `type="module"` ([the code](aparencia.md#the-menus-code)).
- **Menu on a phone:** [Appearance](aparencia.md#the-menu-on-a-phone) brings the app's bottom menu adapted to a device's
  interface, with the code to copy, the measures and the colors.
  **Did you copy the code before this fix?** On a phone, the bar went down and back up on a tap on a tab to the right. Put the
  screens inside `<div class="screens">`, with the menu outside it, and change `html { overflow-x: clip; }` to
  `.screens { overflow-x: clip; }`. The space under the bar now also respects the device's gesture area.
- **`thingface-ui` 1.0.1:** in Safari's engine, the slider, the checkbox, the radio button, the select and the color, and also
  a date, a button and a textarea with no class, did not show the keyboard's focus. Now they do. Nothing changes in the other
  browsers. Whoever uses `@1` gets it without doing
  anything; if you copied the files, copy `thingface-ui.css` again ([Appearance](aparencia.md#the-links-versions)).

## 1.31.0 (24/12/2026), protocol 1.2

- **The answer that only reads: `devui_reply_read_only`** (`DevUI.replyReadOnly` on Arduino, `reply_read_only` in Rust), on
  the ESP32, on the ESP8266 and on a computer. A board that only read, and did nothing, answers with it, and the call of the
  API or of another board leaves no record in the device's events: asking for the state every minute no longer hides the
  commands. **Never use it for a request that did something.** `devui_reply` did not change, and an older firmware goes on
  the same ([The answer that only reads](confirmacao.md#the-answer-that-only-reads)).
- **CLI:** `devui app` publishes, releases in parts and withdraws the versions of an **Application Product**, the single
  UI of several devices of the same client ([the CLI](cli.md#devui-app)).
- **CLI:** `devui publish --min-firmware V` publishes the UI only to boards on firmware V or newer; the others keep the
  earlier one they meet ([the CLI](cli.md#only-for-boards-on-a-new-firmware)).

### Documentation

- **[Appearance](aparencia.md):** an optional guide to ThingFace's colors, in the light and the dark theme, so the device's
  interface matches the portal and the app, with the colors, the typeface and the components served by the cloud, by
  version (`/_devui/lib/thingface-ui@1/`), taking no room in the firmware, and an example page
  ([`visual/web`](../visual/web/index.html)). It also explains how to get the theme before the page is painted, from the
  `#theme=` in the address.
- **Board offline:** the portal, the links and the app show, above the interface, the strip that says the device is
  offline. What stays with your page is in [Appearance](aparencia.md#with-the-board-offline).
- **Examples:** the pages of `led`, `ola`, `formulario`, `painel`, `ota`, `estado-da-placa`, `wifi-celular`,
  `app-duas-placas` and `computador` use those colors and follow the person's theme. What they do has not changed.

## 1.30.0 (23/12/2026), protocol 1.2

- **A direct channel between the page and a computer program**, over WebRTC, without going through the cloud: live video,
  large files, fast signals. Whole messages of up to 4 MB, 16 independent streams, and requests with an answer over a
  separate connection. In the program, `cfg.direct` and the `devui_direct_*` functions, in C and in Rust (the `direct` feature
  of the `devui-pc` crate); in the page, `dev.direct()`. The API is stable since this version ([Direct channel](canal-direto.md)).
- **Who may open it:** the owner, the operators and the readers; a guest by link, only if the owner allows it in that link.
  Access taken away closes the channel. Each side sees the other's IP address.
- **When the network does not let the two connect**, the paid plans use a relay server (TURN), with a monthly allowance. Once
  it is over, only the direct connection goes on, with no extra charge.
- **New example**, [`direto.rs`](../bindings/rust/devui-pc/examples/direto.rs), with
  [its page](../examples/computador/direto.html).
- **Fix, on a computer: the factory reset asked inside a callback** stayed only in memory until the callback returned. A program
  that ended right after asking lost the reset, and the owner stayed, in a `DEVUI_EV_OWNER_CHANGED` too. Now the request is
  written before the call returns, and the next `devui_start` ends it.
- **Packages** for Linux x64, Linux ARM64 and Windows x64 on this version's page, with the direct channel in them.
- The channel starts off, and nothing changes for the boards, which do not have it.

## 1.29.1 (23/12/2026), protocol 1.2

- **Fix: the factory reset asked inside a callback** (ESP32 and ESP8266). `devui_factory_reset` called inside a callback of
  the SDK erased the data with the SDK in the middle of what had called it: in `DEVUI_EV_OWNER_CHANGED`, the board went
  back to the new owner; in the callback of a record of the database's queue in the flash (ESP32), it crashed and restarted; and
  in `DEVUI_EV_UNPAIRED` itself, it looped until it crashed. Now the request is
  stored, and the reset runs as soon as the callback returns. **Inside a callback, `ESP_OK` means "request accepted"**;
  the end is `DEVUI_EV_UNPAIRED`. An app that restarts the board right after asking does not lose the reset: the next
  `devui_start` ends it. Called outside a callback, nothing changes.
- **This version has no packages for Linux and Windows**: the fix is the boards' only. On a computer, use the ones of 1.29.0 or
  of 1.30.0.

## 1.29.0 (23/12/2026), protocol 1.2

- **The SDK on a computer, Linux and Windows.** A program becomes a ThingFace device, with the same functions as a board:
  connection, pairing, roles, messages, events, preferences, database with a queue, calls to another device, requests
  through the cloud, files, the local page with a password and the vault mode. In C (`ports/pc/include/devui.h`) and in Rust
  (the `devui-pc` crate). The API is stable since this version
  ([The SDK on a computer](sdk-de-computador.md)).
- **Ready packages** for Linux x64, Linux ARM64 and Windows x64, with OpenSSL 3.5.10 inside the library, on this version's
  page, with the `SHA256SUMS.txt`.
- **New example**, [`examples/computador`](../examples/computador/README.md): in the terminal, in a container, as a systemd
  service and as a Windows service.
- Nothing changes for the boards.

## 1.28.0 (23/12/2026), protocol 1.2

- **CHANGE OF BEHAVIOR: the factory reset keeps the `device_id`** (ESP-IDF, Arduino-ESP32, ESP8266 and Rust).
  `devui_factory_reset` (`DevUI.factoryReset()`, `devui::factory_reset`) erases the owner and the SDK's data, but no
  longer the key: the board goes back to the limbo with the same identity. Before, each reset made a new `device_id`,
  and a board the maker had pre-registered came back as an unknown one, out of the product and with no interface.
  **Whoever used the reset to change the `device_id` now has to erase the whole flash** (`idf.py erase-flash`,
  `python -m esptool erase-flash`, or the Arduino IDE's "Erase All Flash").
- **A reset with no internet reaches the cloud**: the board keeps the notice and sends it, signed, at the next
  connection. Until the cloud confirms it, nobody opens the board's interface, the previous owner included. A notice
  lost is sent again, and a reset cut by a restart of the chip ends at the next boot. A power failure right in the middle of
  the write (20 to 45 ms) has not been measured yet. An old notice, copied, does not reset the next owner.
- **An ownership ended by a reset never comes back**: the board keeps the highest ownership generation a reset ended,
  after the confirmation too. If the cloud speaks of the old owner again, the board repeats the notice and opens no
  session.
- **The key changes only with another product's firmware** (another `project_key`, as since 1.22.0), now after the
  cloud confirms that the board left the old account: with an owner, the board restarts twice, not once. One case is
  left: an owner the board cannot name to the cloud (kept by an SDK of before the ownership's generation, paired and
  reset before the next connection opened, or announced without a signature to a firmware with an ownership key) still
  changes the key.
- **A reset in the same product does not spend another provisioning token:** the cloud remembers that this board used
  it. A board that was reset goes back to an account by the pairing code, not by itself with the token.
- **`devui units register`**: reads the identity of the board plugged in the cable and pre-registers it in the product,
  with the pre-registration key. Nobody copies the `device_id` by hand ([CLI reference](cli.md#devui-units)). The command
  refuses a board with another product's firmware, and one still about to change its identity because of it.
- **The identity line on the serial says the product**: `devui: identity <device_id> pk=<public key> product=<mark>`, with
  the first 8 bytes of the SHA-256 of the `project_key`, in hex. The start of the line is the same, so whoever read it
  still does.
- **ESP8266: the reset no longer erases the SDK's sector** when the identity stays: the key no longer leaves the flash
  during the reset. The notice of a reset made with no internet now waits for the cloud to have it before
  the socket closes, without holding `loop()`.
- **`devui firmware` knows the product's current version** (22/12): a rollout to the whole product that ends well stays in
  force for the board that arrives later. `firmware status` says which one is current and whether it is suspended, and
  `firmware complete` gets `--no-current`, to complete without making it current. The boards' firmware does not change
  ([The command line](cli.md)).
- **Fix: the Rust binding compiles again.** From 1.22.0 to 1.27.0 the `devui` crate did not compile, because a new field
  of `devui_config_t` (`keep_on_product_change`) was not filled in. It follows the C default: a board flashed with another
  product's firmware is reset. The crates of `examples/rust` with security advisories were updated too.

## 1.27.0 (20/12/2026), protocol 1.2

- **The board's Wi-Fi setup says the version of its API**: `GET /api/estado` of `devui_wifi` now brings `"v": 1` as
  its first field. It is through this API that the ThingFace app for Android sets the board's Wi-Fi without opening
  its page. A state without the field is version 0, with the same fields, and the app speaks both: a board with an
  earlier SDK keeps being set up by it. The board's page does not change
  ([Wi-Fi from the phone](wifi-pelo-celular.md)).

## 1.26.0 (20/12/2026), protocol 1.2

- **`devui firmware status <rollout>` says the refusals and the failures in words**: a line for each board with the
  reason of the refusal ("busy", "pending", "deferred by the app"...) and with its failures (how many, the last one's
  error and how far the download had got). Before, the "busy" refusal showed only as `deferred`, the same as the app's
  deferral, and the error of a failure went away with the next status. The cloud now keeps the last failure apart, in
  each board's `last_failure` field ([A board's refusals and failures](ota.md#a-boards-refusals-and-failures)).

## 1.25.0 (20/12/2026), protocol 1.2

- **A reused board that kept an old security floor gets updates again**: a board that raised its floor with an SDK
  earlier than 1.19.0 does not keep which product the floor belongs to. Flashed by cable with another product's
  firmware, it kept the floor, and the cloud offered it no release of a lower floor, with no notice on the board. Now,
  at the boot of a firmware that came by cable, a floor with no such record goes back to 0. A firmware that arrives by
  OTA changes nothing: the floor stays and gets the record at the confirmation. The cloud keeps refusing a release
  below the product's floor ([The security floor](ota.md#the-security-floor)).
- **`devui firmware status <rollout>` says why a board got no offer**: a line for each pending board with the reason
  the cloud kept (the security floor above the release's, the release's key not in the firmware, the OTA off...) and
  what to do. In the JSON it is each board's `not_offered` field
  ([The board that gets no offer](ota.md#the-board-that-gets-no-offer)).

## 1.24.0 (19/12/2026), protocol 1.2

- **An ESP8266 board flashed with another product's firmware lets go of the old one too**: what 1.22.0 brought to the
  ESP32 now holds on the ESP8266. The SDK keeps the mark of the `project_key` in its sector of the flash and, at a boot
  with another one (another product, or none where there was one), does the factory reset as soon as the connection
  opens: the signed `UNPAIR` takes the board out of the old account and product, and it restarts once with a new
  identity, ready for pairing. The first boot with the new SDK only stores the mark, and
  `devui_config_t.keep_on_product_change` turns this off, as on the ESP32. A board taken back by cable to an earlier
  SDK drops the mark, and the records written after it, at its next write, as already happens with the OTA's records.
- **The ESP8266's factory reset waits for the cloud to acknowledge the `UNPAIR`** (up to 2 s) before closing the
  connection. Before, the `UNPAIR` could stay in TCP's queue and be lost in the close, and the board stayed in the
  account. This showed in the reset right after connecting: it arrived in 1 of 5 tries, and in 6 of 6 with the fix.

## 1.23.0 (19/12/2026), protocol 1.2

- **The OTA by the channel no longer fails on a pause of the network** (ESP-IDF, Arduino-ESP32 and ESP8266): in the
  channel mode, with the connection up and no new byte in 30 s (a Wi-Fi losing in bursts, the cloud retransmitting
  slower and slower), the SDK closes the connection, and the next one resumes the download from where it stopped, with
  nothing that came lost and nothing in the brake. Only after 3 closes in a row with no byte between them does the next
  stall fail the download (error 3, `prazo`), as before. Before, the first 30 s stall failed it, the download started
  again from zero, and three stalls suspended the release on the board. The deadline is the app's:
  `CONFIG_DEVUI_OTA_STALL_S` (10 to 300 s) or the new field `devui_ota_options_t.stall_ms`
  ([Stalls in the channel mode](ota.md#stalls-in-the-channel-mode)).

## 1.22.0 (19/12/2026), protocol 1.2

- **A board flashed with another product's firmware lets go of the old one** (ESP32, ESP-IDF and Arduino-ESP32): the SDK keeps a mark of `project_key` and, on a boot with another (another product, or none where there was
  one), does the factory reset as soon as the connection opens. The signed `UNPAIR` takes the board out of the old
  account and product, and it restarts once with a new identity (the same with the factory identity), ready for a
  pairing. The stored Wi-Fi stays. Before, it stayed in the old account and product, and the cloud served the UI, the
  OTA and the destinations of the requests through the cloud of the previous product. The first boot with the new SDK
  only stores the mark: no board resets by updating. `devui_config_t.keep_on_product_change` turns it off, for a
  product that changes its own key in an update. The ESP8266 does not have it yet.
- **Unlinking and erasing the Wi-Fi** (`devui_wifi`): with the module started before `devui_start`, the board
  announces bit 8 of `OPTIONS` (`FORGET_WIFI`) to the cloud, and on unlinking the portal shows "Also erase the board's
  Wi-Fi". With the request, the `HELLO_ACK` that takes the board to the limbo carries `UNOWN_WIFI` (0x68), signed by
  the cloud as `UNOWN_SIG`; `DEVUI_EV_UNPAIRED` comes with `forget_wifi` true, and the SDK forgets the network and
  opens the board's own (the Wi-Fi QR) right after the callback. It counts once, on the way to the limbo. On a board
  that announces the bit, the 4410 becomes a notice without the owner key too: the limbo comes with the `HELLO_ACK` of
  the reconnection, which carries the request
  ([Wi-Fi from the phone](wifi-pelo-celular.md#unlinking-and-erasing-the-wi-fi)). New field `devui_event_t.forget_wifi`.

### Documentation

- **Requests through the cloud**: the tag of an origin that stamps the time on every answer, with the list entry's
  `tag_ignore` (the Outlook ICS changes its `DTSTAMP` on every request); and the list that counts is the one of the
  product the board is registered in, in the cloud, not the firmware's `project_key` one; a request that dropped
  halfway counts in the minimum interval; and, before the board is online, a request returns `ESP_ERR_INVALID_STATE`
  ([Requests through the cloud](requisicoes-pela-nuvem.md)).

## 1.21.0 (19/12/2026), protocol 1.2

- **Requests through the cloud** (`devui_fetch`, `devui_fetch_get`; `DevUI.fetch` and `DevUI.fetchGet` on Arduino): the
  board asks for an HTTPS request (GET, or POST of up to 4 KB) over the connection it already has with ThingFace, and
  the cloud makes it and returns the answer in pieces of about 1 KB. The board's second TLS goes away, which took 40 to
  66 KB of RAM. Only to the destinations the product declares in the console's "Internet access through the cloud" tab
  (or `devui fetch` in the CLI); with the tag (the SHA-256 of the body the board already has), an equal answer comes
  back with no body. The SDK keeps up to 2 requests in flight and the bucket the cloud announces (burst 5, 10 a minute).
  The bytes count in the month's allowance, both ways. With no such feature in the cloud, `DEVUI_ERR_FETCH_OFF`;
  `DEVUI_FETCH_MAX 0` takes the code out of the firmware ([Requests through the cloud](requisicoes-pela-nuvem.md)). The
  new `BuscarPelaNuvem` example shows it on Arduino.
- **`devui fetch`** in the CLI: writes (`devui fetch push list.json --project-key pk_…`) and shows (`devui fetch get`) the
  product's destination list, with the publishing key.
- **The protocol**: the `FETCH`, `FETCH_REPLY`, `FETCH_CHUNK` and `FETCH_WANT` frames and the `FETCH_QUOTA` in the
  `HELLO_ACK` (the `devui-1` protocol specification), with no new version: an older cloud does not announce it, and an older board
  ignores it.

## 1.20.0 (19/12/2026), protocol 1.2

- **Wi-Fi from a phone on a board with little memory** (`devui_wifi`): on a board with a screen and no PSRAM, the page
  said "no connection to ThingFace" of a network that worked. The board's network (access point, page, DNS) holds some
  30 KB of the 8-bit RAM, and the cloud's TLS, on the Arduino core as it comes, takes 51 to 66 KB in the handshake:
  short of both, mbedTLS failed (`-0x2700`, `-0x7F00`). Now, at the IP of the network chosen, the module measures the
  memory: with room, nothing changes; without it, the page says "The board is on the network, follow the board's
  screen", the board's network closes as soon as the page has read it, and the board connects. If the cloud does not
  answer in 90 s, the board's network opens again. The room is the new `devui_wifi_setup_config_t.cloud_room` (0: the
  measure, 72 KB with the TLS's fixed buffers, 36 KB with dynamic ones)
  ([Wi-Fi from a phone](wifi-pelo-celular.md#little-memory-the-boards-network-closes-before-the-cloud)).
- **The screen follows the join of the network chosen** (`devui_wifi`): the new event `DEVUI_WIFI_SETUP_CONNECTED`
  comes when the network gives an IP. Without it the product's screen stayed on "Testing <network>..." while the page
  already said "Connecting to ThingFace". From the IP on, the network chosen is the stored one (the IP proves the
  password). A `switch` with no `default` over the events no longer builds on ESP-IDF (`-Werror=switch`): add the case,
  or a `default`.
- **"Wrong password" only when the network refuses twice** (`devui_wifi`): a single refusal of the handshake also comes
  from the radio shared between the board's network and the one chosen, on different channels, and the board said
  "wrong password" with the right one. One refusal and the end of the 30 s is also a wrong password (the network
  answered), not "did not answer". The reason of the disconnection goes to the log.
- **`devui_wifi_setup_join` (`DevUIWifi.join`)**: the network chosen by another way than the page (a serial console, an
  app, a test), with the page's own test.
- **The connection's wait does not grow without a network** (ESP32 and ESP8266): the attempts that fail before there
  is a network (minutes, on a board waiting for the phone) made the wait grow, and the first failure on the new network
  waited tens of seconds. Once the network comes, the count goes back to what it was before it.
- **Less memory with the board's network up** (`devui_wifi`): the list of networks leaves the memory once the board
  gets an IP (a page that goes back to the list asks for another scan), and the DNS answers in the query's own buffer.
- **The SDK's log on Arduino at INFO by a flag** (`-DDEVUI_ARDUINO_LOG_LEVEL=3`), and a warning when a TLS runs without
  the SDK's roots (an attempt that is no longer the current one): alone, its `-0x2700` read as a bad certificate.
- **`tools/placa-com-tela`**: the SDK's test on a product with a screen, a CYD with LVGL and a second board as the
  phone, with a script that repeats the setup from first use to pairing and checks the board, the screen and the page.

### Documentation

- **The security floor in the OTA guide** ([Remote firmware update](ota.md#the-security-floor)): what it is, when it
  rises, why the factory reset keeps it and how it is tied to the product's keys since 1.19.0; and what to do with a
  board that raised its floor with an earlier SDK and moves to another product.

## 1.19.0 (18/12/2026), protocol 1.2

- **The security floor is tied to the product's keys** (the OTA, `devui_ota`, on the ESP32 and the ESP8266): the board
  keeps, beside the floor, the keys of the firmware that raised it. Flashed by cable with another product's firmware
  (none of those keys), it puts the floor back to 0 at the boot, and the new product's release of floor 0 arrives.
  Before, a board reused kept the former product's floor, even after a factory reset, and the gateway offered nothing.
  Within the same product nothing changes: the floor never goes back, and the factory reset keeps it. A board that
  raised its floor with an earlier SDK keeps it as it is and gets the keys at its next OTA. Nothing changes in the API.

## 1.18.2 (18/12/2026), protocol 1.2

- **An idle connection survives a router that forgets idle TCP** (ESP32 through ESP-IDF and Arduino, and ESP8266): the
  SDK turns on TCP keep-alive on its connection to ThingFace, with a probe after 120 s without traffic. The router of
  one network measured forgot an idle connection between 240 s and 270 s, and a board nobody was looking at dropped
  silently every ~6 min and reconnected. Nothing changes in the API.

## 1.18.1 (18/12/2026), protocol 1.2

- **The SDK's QR lives beside LVGL's** (`devui_qr`): the copy of the encoder the SDK carries exported the same global
  names as the one in LVGL (`lv_qrcode`), and a firmware with LVGL and `DevUIWifi` did not link ("multiple definition of
  qrcodegen_getSize"). Now the SDK's copy is compiled inside `devui_qr` under its own names (`devui_qrcodegen_*`): both
  live together, and nothing changes in the API.
- **Wi-Fi from the phone, from the test on a board with a screen** (`devui_wifi`): the page waits 90 s (it was 45) for
  the board to connect to ThingFace and, if it shows the no-connection notice, keeps asking and turns to "Done" when the
  connection comes; on a board with little heap the first TLS may fail with the board's network up, and the next one
  connects. The page says "connect to ThingFace" instead of "reach the internet", and the module logs the heap when it
  joins the network chosen ([Wi-Fi from the phone](wifi-pelo-celular.md)).
- **The network set up from the phone survives a reboot** (`devui_wifi`): in 1.18.0 the network that worked never
  reached the flash (the driver skips the write when the config equals the one it runs with), and the board opened its
  own network again at the next boot. Now it is written for real.
- **Improv Serial lives beside Wi-Fi from the phone** (`devui_wifi` with `devui_improv`): the network given over the
  cable, with the board's network up or not, becomes the stored one (it stayed in RAM only and was lost at a reboot),
  and the board's network closes; before, with no network stored, it opened and closed every second. The same holds
  for any network the app gives the station on its own.
- **The board's network name changes at each opening** (`devui_wifi`, with `DEVUI_WIFI_PASS_EACH_OPEN`): the 4
  characters after the prefix are drawn with the password (`Horas-7K3Q`). With a fixed name, an Android that had once
  read the board's QR gave the old password and did not join through the new QR. With `DEVUI_WIFI_PASS_FIXED`, the end
  of the MAC stays.
- **The board's network password in lowercase**, easier to type on a phone. A fixed password kept before, in
  uppercase, stays valid.

## 1.18.0 (17/12/2026), protocol 1.2

- **Wi-Fi from the phone** (`devui_wifi`; on Arduino, `DevUIWifi`): with no network stored, or with the stored one away
  for 2 minutes, the board opens a network of its own with a password, and a phone that joins it opens the board's page
  by itself: the list of networks, the password, the test on the spot and "Done" once the board reaches the cloud. No
  cable, no computer and no app. It is a module apart: who does not use it pays nothing in flash or RAM
  ([Wi-Fi from the phone](wifi-pelo-celular.md)).
- **The QR from the SDK** (`devui_qr`; on Arduino, `DevUIQr.h`): a text's matrix, for the product to draw the Wi-Fi QR
  of the board's network and the pairing one on any screen, with no display library; and the QR in characters on the
  serial, for a product with no screen ([The QR](wifi-pelo-celular.md#the-qr)).
- New examples: `examples/wifi-celular` and `arduino/examples/WifiCelular`, and `arduino/examples/QrNaTela` (TFT_eSPI).

## 1.17.0 (14/12/2026), protocol 1.2

- **The examples are release builds**: with no configuration at all, each ESP-IDF example and the Rust one takes the
  board to the service (`gw-v1.thingface.com:443`) with the production roots that come in the SDK, as a product's
  firmware does. Before, they were the service's development builds (`CONFIG_DEVUI_TRUST_DEV`: `gw.thingface.com` with
  the staging roots). That build is now each example's `sdkconfig.dev`, added after `sdkconfig.defaults`, and it is
  the only one that takes another gateway (`EXAMPLE_GATEWAY_HOST`) and the roots of `main/ca.pem`: in a release
  build, `devui_start` refuses them. The examples' test files (`sdkconfig.test`, `sdkconfig.factory`) bring the
  development profile with them ([From zero to the LED on the page](exemplo-led.md#4-build)).
- **Test and measurement tools under new names**: `tools/medicao/`, `tools/teste_serial.py`,
  `tools/hora_local_teste.py` and the `sdkconfig.teste` of the `hora-local` example, whose test lines on the serial
  start with `TESTE`. A script that calls them changes the path; nothing changes in the API nor on the wire.

### Documentation

- [From zero to the LED on the page](exemplo-led.md): the guide for the open service, with no invite and no address to
  set. The step of pointing the example at an environment left, and the ones after it changed their numbers.
- The SDK's repository is `github.com/thingface-com/thingface-sdk`.

## 1.16.0 (09/12/2026), protocol 1.2

- **Sending files: progress by bytes** (`devui_file`): the new `sending` field of
  `devui_file_send_t` is called at each piece handed to the storage, for a bar that moves inside a 5 MiB part. It
  goes back to the start of the part when the part is sent again; `progress` keeps saying what the cloud has kept, by
  whole parts. On Arduino-ESP32 it is the last parameter of `DevUIFile.send`; in Rust, `Source::sending` of the
  `devui-file` crate. The field is the last of the structure and optional: the code of before builds and runs the
  same ([Files](arquivos.md#esp-idf)).
- **`devui pack` checks `devui.json`**: the file at the root of the `web/` folder that declares the outside addresses
  the interface may call (`{"connect":["https://api.example.com"]}`, up to 4 HTTPS origins). The packer refuses what
  the cloud would refuse, with the same words ([The interface inside the CSP](ui-na-csp.md#outside-addresses)).

### Documentation

- [The interface inside the CSP](ui-na-csp.md): the outside addresses, which the cloud takes since 09/12/2026.

## 1.15.0 (06/12/2026), protocol 1.2

- **Less RAM on the ESP32** (27/11): the SDK's connection takes 9,664 B where it took 12,968 B, and the LED example,
  on an ESP32 without PSRAM with ESP-IDF 5.5.5, has 188.8 KB of heap free with the connection open, where it had
  181.1 KB. Nothing changes on the wire nor in the API. What changed:
  - the frame of a message goes out built in the send queue itself. The buffer where the core builds a frame stays
    for the `HELLO`, the control frames and the bundle's chunks, and shrinks from 4,096 to 1,536 B
    (`DEVUI_CONN_CTLBUF`). On the ESP8266 it keeps the profile's 1,024 B, and the memory there does not change;
  - the core tracks the 4 sessions the ESP-IDF port announces, not 16;
  - the buffer of an order over Improv's serial (4,093 B of static RAM in every firmware with `devui_improv`) only
    exists while an order is coming.

  What changes for whoever uses it: on the ESP32 the bundle of an embedded interface goes up in chunks of up to
  1,528 B (they were up to 4,088 B), and the signed `HELLO` must fit the buffer's 1,536 B (4,096 B in 1.13.0 and
  1.14.0; 1,024 B up to 1.12.0): `devui_start` refuses one that does not fit and says why in the log. The numbers
  and the worst moments are in [Limits](limites.md#the-memory-on-the-esp32).
- **The send queue in the menuconfig** (27/11): `CONFIG_DEVUI_TX_QUEUE` in the ESP-IDF component, 4,096 B by
  default. With 2,048 there are 2 KB more of heap free, and with 1,024, 3 KB; the largest message the board sends is
  the queue less 10 B. In the Arduino package, the same through `-D DEVUI_CONN_TXQ=...`.

## 1.14.0 (06/12/2026), protocol 1.2

- **The board sends a file to the cloud** (06/12): a file of up to 100 MiB, which the cloud keeps
  for 30 days and whoever opens the device downloads in the Files tab of its page or in the board's interface (the
  lib's `s.files`). The file goes up in parts of 5 MiB, by HTTPS straight to the storage, without going through the
  SDK's connection nor spending the month's allowance. **The upload resumes:** after a dropped connection, a restart
  or a power cut, the next upload with the same name and size sends only the missing parts; the board keeps nothing
  of the upload. A new component `devui_file` on ESP-IDF (`devui_file_send`), `DevUIFile` in the Arduino library
  (ESP32) and the crate `devui-file` on Rust; new examples `examples/arquivo` and the sketch `Arquivo`, and
  `examples/rust` sends a file with `DEVUI_FILE_BYTES`. Nothing changes in the core nor on the wire: the requests use
  the `DB` that already exists. The ESP8266 sends no files in this version ([Files](arquivos.md)).

### Documentation

- **The update over Wi-Fi on the ESP8266 with the SDK 1.13.0, measured** (27/11): in a real app, an image of 611 KB
  in 75 s, with 9.7 KB of heap free at the lowest of the download (17.2 KB with the connection open)
  ([ESP8266](ota.md#esp8266)).

## 1.13.0 (27/11/2026), protocol 1.2

- **Less RAM on the ESP8266** (27/11): the SDK online takes 17.6 KB where it took 27.2 KB. In the
  hello world, the heap free online went from 23.3 to 32.9 KB (the largest block, from 18.9 to 32.9 KB) and the lowest
  of an opening from 17.1 to 23.9 KB; in a real thermostat, from 7.9 to 17.3 KB free online. Nothing changes on the
  wire nor in the API. What changed, and what it costs, is in [The SDK on the ESP8266](esp8266.md#memória):
  - BearSSL's stack (7,168 B) exists only from the TLS's first byte to the `HELLO_ACK` and during each P-256 after it;
    the connection that is up holds one of 3,072 B (`DEVUI_8266_BSSL_STACK_ONLINE`), which fits the TLS records and
    the Ed25519 signature of an OTA. A P-256 that finds no block of 7.4 KB in the heap ends the connection, which opens
    again (`DEVUI_EV_OFFLINE` with `DEVUI_OFFLINE_DEVICE` and code 0), and a `factoryReset` in that situation erases the
    board without telling the cloud, as a reset made offline;
  - the TLS's input buffer has the size of the record the port has always asked the gateway for (512 B): 837 B where
    it had 4,421. A gateway that does not negotiate the record's size (`max_fragment_length`) gets the 4 KiB buffer
    from the second opening of each boot on;
  - what only the handshake needs is allocated last, and the way out's staging after it: the memory given back is one
    piece with the free heap;
  - the Arduino library links as an archive (`dot_a_linkage`): `DevUIImprov` no longer costs 448 B in a sketch that
    does not use it.
- **Less RAM on every chip:** the signed `HELLO` is built in the send buffer, and its own buffer left the connection
  (1,024 B less on the ESP32, 512 B on the ESP8266). **`DEVUI_CONN_SCRATCH` no longer exists:** a `-D` option with that
  name is ignored, and the `HELLO` must fit `DEVUI_CONN_TXBUF` (in the ESP8266's profile the limit went from 512 to
  1,024 B: a signed interface and a provisioning token now fit together). Without the trust orders' handler
  (`DEVUI_TRUST_ORDERS=0`, the ESP8266's profile), the endpoint's name is no longer copied (254 B), and with `DEVUI_PGM`
  the TLVs' size rules live in the flash (420 B).

## 1.12.0 (25/11/2026), protocol 1.2

- **`devui pack --devices`** and the **"Two boards"** example (25/11): the packer writes in the
  manifest the aliases of an app of several boards and the `project_key` of each one's product (`"devices"`), from a
  JSON `{"alias": "pk_..."}`, and refuses on the PC what the cloud would refuse: an alias out of the rule (1 to 16
  characters, lowercase letters, digits, `-` and `_`, starting with a letter), more than 6 aliases and a manifest above
  4096 B. Before, `devices` was written by hand in the manifest, which had to stay canonical. The example
  [`examples/app-duas-placas`](../examples/app-duas-placas/README.md) controls the LED of two boards on one page, each
  linked by its owner to an alias, with the boards on the LED example. No change in the firmware or in the protocol.

## 1.11.0 (25/11/2026), protocol 1.2

- **Improv lists the networks the board sees** (25/11): `devui_improv` and `DevUIImprov` answer
  "request scanned Wi-Fi networks" (0x04) with each network (SSID, RSSI and whether it asks a password), the strongest
  of each SSID, up to 20, instead of the empty list; the portal shows the list to pick from. A scan the radio refuses
  returns the empty list, and the portal asks the network's name as before.
- **The `ota` example installable from the community:** it now uses `devui_improv` (the Wi-Fi over the cable, the
  pairing link), as `led` does, and installs from the portal with the update over the cloud.

### Documentation

- **Community projects: the release profile** (25/11, found in the proof in production): the firmware of a community
  project uses `CONFIG_DEVUI_TRUST_RELEASE=y`, with no endpoint or `ca_pem` of its own (`docs/comunidade.md`).

## 1.10.0 (25/11/2026), protocol 1.2

- **Improv Serial in the SDK** (25/11, D-C18 of the hub's proposal 2026-11-25-dispositivos-da-comunidade): the
  optional ESP-IDF component `devui_improv` (`thingface/devui_improv` in the Registry) and the `DevUIImprov` class of
  the Arduino library (ESP32 and ESP8266). The board takes the Wi-Fi over the cable and answers with the link of its
  pairing code: what installing a community project in the portal and "Read over USB" ask for. The `led` example uses
  the component; the Arduino gets the `Instalavel` example. See `docs/en/comunidade.md`.

## 1.9.0 (25/11/2026), protocol 1.2

- **Writing through the cable in the portal** (24/11, the hub's proposal of 2026-11-24): `devui firmware flash-pack`
  and `devui firmware publish --flash-pack` send the release's flash pack (the bootloader, the table and the `otadata`
  of the `flasher_args.json`, or part by part with `--part`), checked before it goes. See `docs/ota.md`, "Writing
  through the cable".
- **The identity's line on the serial**: at boot, `devui: identity <device_id> pk=<public key>`
  (`devui_identity_line`), once, on the ESP-IDF, the Arduino-ESP32 and the ESP8266. The portal reads it through the USB
  to check the board and pre-register it.
- **The Arduino library builds for the ESP8266 again** (broken since 1.7.0): `devui_ota.h` included `esp_partition.h`
  (the attachment in a partition), which the ESP8266 core does not have. The attachment in a partition stays out of
  the ESP8266, which has no attachments.

### Documentation

- **The attachment handed to the app, proved on a board** (22/11): the P4 v3.2 with the product's C6
  3.0.10. The doc also says how to avoid the abnormal reset after activating the C6: restart the P4 on purpose as soon
  as the C6 accepts.

## 1.8.1 (22/11/2026), protocol 1.2

- **An app with `devui` alone, without `devui_ota`, links again** (22/11; broken since the 1.7.0):
  the core's receiver checks the `FW_ATTACH` of every offer and called `devui_fw_attach_read`, which lived in
  `devui_fw.c`, built only by the `devui_ota` component (`undefined reference to devui_fw_attach_read`). The reader
  moved to `devui_rx.c`. The receiver's tests (`rx_oom`, `rx_alloc`) link again without `devui_fw.c`, and
  `examples/led` (`devui` alone) links for the P4.

### Documentation

- **The attachment handed to the app** (22/11): the coprocessor's reversion goes in its app, not its bootloader (a
  C6 in the field keeps its bootloader across remote updates; a finding in the field); and the rate measured on a P4
  v3.2 with the C6 on the ESP-Hosted 3.0.6: 42 to 110 KiB/s handing the image to the C6.

## 1.8.0 (22/11/2026), protocol 1.2

- **The attachment handed to the app** (22/11, for the P4 with no room in its flash): the hooks
  `ax_capacity`, `ax_have`, `ax_begin`, `ax_write` and `ax_end` of `devui_ota_hooks_t` take the attachment as it comes,
  with no partition at all (the C6's firmware goes straight into the C6). The SDK checks the signed header before
  `ax_begin` and the SHA-256 and the signature before `ax_end(true)`; an attempt cut has an `ax_end(false)` and starts
  again from the offset 0. In Rust, `devui_ota::Destination` and `devui_ota::begin_with`. See `docs/en/ota.md`, "The
  attachment handed to the app".
- **The attachments' record** keeps the name, version, size, SHA-256 and release of each, and also the release
  confirmed before's: `devui_ota_attachment_info(name, before, &a)` (Rust: `devui_ota::attachment_info`). A release
  that does not bring an attachment keeps the image before's. The 1.7.x's shorter record is not read (it counts as
  none).
- **The order, fixed in the doc:** the coprocessor is updated **after** the new image confirmed itself, not before (the
  ESP-Hosted's `activate` restarts the P4 and would cut the confirmation).

## 1.7.1 (22/11/2026), protocol 1.2

- **Fixes of the release's attachments** (22/11, from the independent review): the same release offered again during
  its download (the cloud offers again at every reconnection) was refused as busy, but cleared the attachments of the
  download under way; the missing ones were skipped or failed, and the release could end applied without the
  attachment. Now the refusal leaves the download under way alone. The attachment partitions count only with the
  subtype `undefined` (0x06) or 0x40 to 0x7F (never `nvs`, `otadata` or the SDK's NVS), two attachments that find the
  same partition are refused (`espaco`), and the attachments need the port's `url_busy`.

## 1.7.0 (22/11/2026), protocol 1.2

- **The release's attachments** (22/11): a release brings up to 4 binaries the board writes into data partitions before
  the app, such as a coprocessor's image (the ESP32-C6 beside a P4), outside the 6 MB ceiling and the slots. Each
  attachment is signed by the release's key with its number; the board downloads only the header of what it already
  has, never writes over the attachment of the confirmed release, and gives the app the one of the image running
  (`devui_ota_attachment`; in Rust, `devui_ota::attachment`). Turned on by `CONFIG_DEVUI_OTA_ATTACHMENTS` and the
  partitions `<name>_0`/`<name>_1`; the `HELLO` announces the `ATTACH` bit and the offer carries the `FW_ATTACH`
  ([The release's attachments](ota.md#the-releases-attachments)). The CLI publishes with
  `devui firmware publish ... --attach name:version:file` and `--attach-to N`.

## 1.6.0 (21/11/2026), protocol 1.2

- **The OTA in Rust: the crate `devui-ota`** (21/11): beside the `devui` binding, it wraps `devui_ota` with the hooks as
  closures (`on_offer` gives `Accept`, `Defer { retry_after_ms }` or `Refuse`; `on_ready` gives `RestartNow` or
  `RestartLater`; `is_healthy`), `restart_now`, `state`, `progress` for a screen and `mark_valid`, the confirmation by
  the app itself for a device that stays without the cloud. The app turns the OTA on by depending on the crate, which
  brings the C component ([Rust](ota.md#rust-devui-ota)). `devui::check` (a C code as a `Result`) is now public. The
  example `examples/rust` refuses a downgrade, defers while the board is busy and confirms by the app with
  `DEVUI_OTA_KEY`.
- **The lock of the v1 API covers the Rust modules**: `devui::db` and the crate `devui-ota` (photo
  `api/devui-ota-rust-v1.txt`) are in it; `db::Scope` and `db::Queue` became `#[non_exhaustive]` before the freeze.

## 1.5.0 (21/11/2026), protocol 1.2

- **The database in the Rust binding** (21/11): the module `devui::db` wraps `devui_db_request`, the five operations
  (`insert`, `update`, `delete`, `find`, `aggregate`) and the queue (`queue`), with the scope, the operation, the result
  (the 8 values of `DB_RESULT`, plus the unknown one) and the queue as enums, the answer as `&str`/`&[u8]` and the
  `retry_after_ms`. The code `DEVUI_ERR_DB_LIMIT` becomes `Error::DbLimit`. The closure of each request runs in the SDK's
  task, once ([The database](banco-de-dados.md)). The example `examples/rust` writes, reads and changes a record with
  `DEVUI_DB_TABLE`.

## 1.4.0 (20/11/2026), protocol 1.2

- **A release with an image for each revision of the chip** (21/11): `devui.py firmware publish` takes several `.bin`.
  The first makes the release, and the others join it as variants, each with its range of the chip's revisions. With
  `--variant-of N`, the image joins a release already published, before its rollout. In the rollout, each board gets the
  image of the revision it sends in the `HELLO`, and the one of a revision with no image is left out. `firmware status`
  counts those boards as "no image for its revision" ([`devui firmware`](cli.md#devui-firmware)). It serves, for instance, the P4
  v1.x and v3.x in one product.
- **The board refuses the image of another revision before writing** (21/11): on the ESP-IDF, the SDK compares the
  range of revisions in the image's header with the chip's revision before the first byte written. One of another
  range fails with error 7 (`chip`) and the revision in the `FW_DETAIL`, without downloading the whole image
  ([The chip's revision](ota.md#the-chips-revision)). The engine now checks the image's first 24 bytes (the whole
  `esp_image_header_t`), no longer 16.

## 1.3.0 (20/11/2026), protocol 1.2

- **The image the app has already confirmed does not go back** (20/11): on the ESP-IDF, a new image in the `VALID` state
  (confirmed by the app's own `esp_ota_mark_app_valid_cancel_rollback`) counts as applied. At the boot, it does not
  enter the wait for the confirmation; during the wait, neither the deadline with no connection nor an `is_healthy`
  false takes it back; and the port's revert never undoes a `VALID` image. Before, an internet drop past the deadline
  took back by hand an image the app had already confirmed
  ([The confirmation and the deadline](ota.md#the-confirmation-and-its-deadline)).
- **The promotion yields the core** (20/11): after the download, the slot's read back goes in blocks of 4 KB (it was
  256 B) and yields the core every 32 KB, and the SDK also yields between the passes over the image (the IDF's
  validation at the end, the read back, and the validation again at the boot's switch). An image of megabytes, such as
  the P4's 4.3 MB, no longer holds the core up to the task watchdog.
- **The download's stack in the internal RAM** (20/11): the download task of the URL mode is born with
  `xTaskCreateWithCaps`, in the internal RAM the DMA reaches (never the P4's LP-SRAM), only during the download, and
  gives the memory back when it ends. With no RAM for it, the offer gets `memoria`, and nothing stays held. The stack's
  address goes to the log.
- **The image's ceiling in the CLI is 6 MB** (20/11): `devui.py firmware publish` takes images of up to 6 MB, the
  cloud's new ceiling in every product (before, 1.875 MB). Whether the image fits the slot, the board says: the cloud
  only offers the image that fits the space it announces.

## 1.2.0 (19/11/2026), protocol 1.2

- **The OTA's progress for the screen** (19/11): `devui_ota_progress()` (ESP-IDF, ESP32 and ESP8266 on Arduino) tells
  the phase, the release, the artifact's bytes received, its size and the percentage, the same the portal shows; on
  Arduino, `DevUIOta.progress()` and `DevUIOta.percent()`. Before there was only the phase (`devui_ota_state()`), and a
  screen had no way to draw a bar ([The progress on the screen](ota.md#the-progress-on-the-screen)).

## 1.1.0 (19/11/2026), protocol 1.2

- **The firmware version is required in the production** (19/11): the portal shows the `fw_version` on each
  device's card, and a production firmware now always says it.
  - ESP-IDF, release profile: without `fw_version`, the SDK sends the project's version (`PROJECT_VER`,
    `esp_app_get_description()`); nothing changes for whoever already gives it.
  - Arduino with the production package (ESP32 and ESP8266): without `fw_version`, `devui_start` refuses with
    `ESP_ERR_INVALID_ARG` and says on the serial how to give it. `DevUI.begin(DEVUI_BUNDLE, "1.0.0")` is new, and the
    examples use it; with a whole config, `cfg.fw_version`.
  - Rust: `Config.fw_version` (the release profile on the ESP-IDF already falls back to the project's version).
  - `dev` and test profiles: nothing changes.
- **The tests follow the launch**: `test_version` expects MAJOR 1, the `bump_version` one simulates the history
  before the launch, and the Arduino Hello's expects `gw-v1` (since the 0.6.1).

## 1.0.0 (19/11/2026), protocol 1.2

- **1.0.0: the launch** (19/11): the SDK leaves the beta with the start of the production. The 1.0 line is supported
  until the end of 11/2031 (5 years, [SDK support](https://app.thingface.com/sdk-support)). The content is the
  0.6.2's: the release profile with the production root of the TM.8, the endpoint `gw-v1.thingface.com` and the
  production Arduino package. A new product's firmware is built with this version and the release profile (on the
  Arduino, the default package).

## 0.6.2 (19/11/2026), protocol 1.2

- **The Arduino package goes to the production, `gw-v1`** (19/11): without `--endpoint`, `tools/pack_arduino.py`
  writes the library that talks to `gw-v1.thingface.com:443`, with the production roots, the three order keys and the
  ownership key (`trust/release/`, from the ceremony TM.8). Before, it went to `gw.thingface.com` with the staging
  roots. An Arduino firmware rebuilt with this version goes to the production; one of a board already in the field,
  updated by OTA, too (if the new image does not connect, the OTA goes back to the previous one). To stay on
  `gw.thingface.com`: `--endpoint gw.thingface.com:443 --roots ports/esp-idf/devui/trust/staging/roots.pem`.

## 0.6.1 (19/11/2026), protocol 1.2

- **The release connects to `gw-v1.thingface.com`** (19/11): the release profile now points at
  `gw-v1.thingface.com:443` (`DEVUI_RELEASE_HOST`), the name the gateway serves with the production chain of the
  TM.8. `gw.thingface.com` keeps the staging one, the fleet in the field's and the `dev` profile's, and the two live
  side by side: nothing of the fleet changes. This replaces the warning of the 0.6.0: **a release firmware now
  connects**. In the Rust binding, `Config::default()` stays on `gw.thingface.com` (the `dev`); a release build puts
  `sys::DEVUI_RELEASE_HOST` in `host`. The photo of the v1 API changes the macro's value by hand: no release firmware
  existed before (the build failed until the 0.6.0).

## 0.6.0 (19/11/2026), protocol 1.2

- **The release profile compiles** (19/11): the ceremony of the production root and of the order keys (TM.8) was on
  19/11/2026, and the SDK carries its public files in `ports/esp-idf/devui/trust/release/` (the roots ThingFace Root A
  and B, the three order keys and the api's ownership key), pinned in `trust/production.sha256`. **Do not flash a
  release firmware on a product yet:** `gw.thingface.com` still serves the staging chain until the fleet in the field
  trusts both (by a trust order) and the gateway switches; this page says when. Until then, the `dev` profile (and the
  Arduino package, which carries the staging roots and the order handler) is the one that connects.
- **The `dev` profile takes the api's ownership key** (19/11): it is the same since 26/10
  (`trust/staging/owner.pub.pem`) and now also shows as the production one; `dev` refuses only the production roots
  and order keys.

## 0.5.1 (18/11/2026), protocol 1.2

- **The OTA's log on the ESP32 says the right mode** (18/11): with `channel_only`, `devui_ota_begin` wrote "modo URL";
  now it writes "só o modo canal" (what the board announces did not change). The guide has the measure of the download
  by the channel on an ESP32 without PSRAM: a lowest of 14.3 KB of heap, ~7.1 KB/s
  ([Arduino-ESP32](ota.md#arduino-esp32)).

## 0.5.0 (18/11/2026), protocol 1.2

- **ESP32: the firmware by the channel mode only** (18/11): the option `channel_only` of `devui_ota_options_t` (on the
  ESP-IDF and in the Arduino-ESP32's `DevUIOta.begin`) makes the board announce the channel mode only; the cloud offers
  by it, and the bytes come over the SDK's connection, with no second TLS session of the URL mode (~62 KB of heap on an
  ESP32 without PSRAM). For an app that does not leave that heap free. The check, the confirmation and the rollback are
  the same. Without the option, nothing changes ([Arduino-ESP32](ota.md#arduino-esp32)).

### Documentation

- **The OTA's heap on the Arduino-ESP32, measured** (16/11): on a classic ESP32 without PSRAM, with the core as it
  comes, the lowest during the download was 15.6 to 18.3 KB; with the recipe of [ESP32 without PSRAM](esp32-sem-psram.md),
  69 KB. The guide recommends the recipe and says the version the release asks for with a pioarduino image (`1` by
  default) ([Arduino-ESP32](ota.md#arduino-esp32)).

## 0.4.0 (16/11/2026), protocol 1.2

- **ESP8266: the firmware download up to 42 % faster** (16/11): the channel mode's window goes from one piece to four
  (4,032 B). Measured through the production on an ESP-12F, an image of 473 KB: 57 s instead of 99 s, with ~1.2 KB more
  heap at the lowest. Whoever needs that heap goes back to one piece with `window = 1008` in the options of
  `DevUIOta.begin` ([ESP8266](ota.md#esp8266)).

## 0.3.3 (15/11/2026), protocol 1.2

- **The `dependencies.lock` of the ESP-IDF examples** (16/11): the `manifest_hash` of each one is again the one the build writes, in every example (15 were stale from earlier versions, and the build rewrote them). At each version, `tools/bump_version.py` remakes these hashes with the IDF Component Manager's own calculation (`tools/lock_hashes.py`, which needs the IDF's python), and a test checks them. Nothing changes on the board or in the CLI.

## 0.3.2 (15/11/2026), protocol 1.2

- **CLI: the boards without room for the image** (15/11): `devui firmware status` says how many boards of the rollout have no free space for the image (the cloud's `no_space` state: an ESP8266 built with the 4m3m layout, for example) and what to do: flash them by cable with the 4m1m or 4m2m layout. Before, they stayed `pending` with no visible reason ([ESP8266](ota.md#esp8266)).

## 0.3.1 (15/11/2026), protocol 1.2

- **ESP8266: the diagnosis of an interrupted `eboot` copy** (15/11): when the power goes in the middle of the copy of the new image (~6.3 s), the `eboot` does not resume it, and what is left at the start of the flash is a mixture of the two images. When the mixture runs, the board's log said the image had never been copied; now it compares the image running with the last update applied and says "not copied whole". What goes to the cloud does not change (`falhou`, `interrompido`, and the next offer mends the image). The guide now says what a power cut during the copy does, measured in four cuts on an ESP-12F: in three the board only came back by cable ([ESP8266](ota.md#esp8266)).

## 0.3.0 (15/11/2026), protocol 1.2

- **Remote firmware update on Arduino-ESP32** (15/11): the Arduino library carries the same `devui_ota` as ESP-IDF,
  built on the core 3.3: `DevUIOta.begin` with the firmware public key in hex, before `DevUI.begin`, the same optional
  hooks, the same download over HTTPS, the read-back and the confirmation after reconnecting and 60 s. The library
  overrides the core's `verifyRollbackLater()`, which would otherwise confirm the new image right at boot, before the
  health check; an image that came another way (the app's `Update`, ArduinoOTA) is still confirmed by the core as
  before. Every new release must keep `DevUIOta.begin`. Proved on a board, on the S3 (a good image applied, an image
  that dies after boot reverted, a wrong signature refused before the first byte written, the network dropping midway);
  during the download, measured on the S3 without PSRAM, the free heap is ~70 to 75 KB below the online one. The
  example is `arduino/examples/Ota` ([Remote firmware update](ota.md#arduino-esp32)).
- **Remote firmware update on ESP8266, over the connection itself** (15/11): with no memory for a second TLS session,
  the ESP8266 receives the firmware in chunks over the SDK's channel (`FW_CHUNK`, asked for with `FW_WANT`, no new
  version of the protocol), and the core 3.1.2's `Updater` writes them in the free space. The Ed25519 signature is
  checked before the first byte written and again reading back the written copy, before `Update.end()`; the
  anti-rollback floor lives in the SDK's sector of the flash. The ESP8266 does not go back by itself from a new image
  that dies: a rollout to more than one board first takes a pilot board with the same release applied, and the portal
  marks "ESP8266: no automatic way back". Layouts `4m1m` and `4m2m`; on `4m3m` the board refuses the offer for lack of
  space. Proved on an ESP-12F (a good image applied, ~24 KB/s measured on a local network; a power loss before the
  `end` leaves the board on the version it had); a power loss during the `eboot` copy is still being measured
  ([ESP8266](ota.md#esp8266)).
- **`devui firmware`: phases, release notes and advancing the phase** (15/11): a `rollout` to a list or to the product
  goes in phases by default (1 % → 10 % → 100 % of the boards, with an automatic stop when the failure rate goes past
  the limit; `--no-phases`, `--failure-pct`, `--failure-min` and `--phase-minutes`); `status` tells the phase and why
  the rollout is paused; `advance` opens the next phase by hand; `publish` takes the release notes (`--notes` or
  `--notes-file`), which the portal, the owner's app and the emails to the owner show; an ESP8266 release to more than
  one board without the pilot board gets `409 pilot_required`, and the CLI tells the way. On an image of the
  Arduino-ESP32 core `--version` is required, as on ESP8266 ([CLI reference](cli.md#devui-firmware)).

## 0.2.0 (14/11/2026), protocol 1.2

- **Remote firmware update (OTA), on ESP-IDF** (14/11): the optional component `devui_ota`
  (`ports/esp-idf/devui_ota`; in the ESP Component Registry, `thingface/devui_ota`, of the same version as
  `thingface/devui`) updates the board from the cloud. The maker uploads the app's `.bin` in the portal or through the
  CLI, the cloud signs it with the product's firmware key and offers the release over the SDK's own connection
  (`FW_OFFER`, no new version of the protocol). The board downloads it over HTTPS straight from the storage and,
  before the first byte written, checks the Ed25519 signature (Monocypher 4.0.2, in the `NOTICE`), the chip, the size
  and the anti-rollback floor; writes the inactive slot, reads it back and checks the SHA-256 and the signature again
  before promoting it; and, on the new image, confirms only after reconnecting, the `HELLO_ACK`, 60 s and the app's
  `is_healthy`, otherwise it goes back to the previous one. The hooks `on_offer`, `on_ready` and `is_healthy` are
  optional; the progress and the result reach the portal (`FW_STATUS`). Proved on boards, on the ESP32 and the S3;
  the C3, the C6 and the P4 build. The example is `examples/ota` and the guide, [Remote firmware update](ota.md). An app
  without `devui_ota` builds and runs as before; the core announces the OTA capabilities in the `HELLO` only when it is
  on. The Arduino library and the ESP8266 come later.
- **The bootloader's rollback on in the examples** (14/11): every example with the SDK's partition table now has
  `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`. An OTA does not update the bootloader, so a product born from an example
  leaves its first flashing by cable ready to go back by itself from an image that dies before confirming.
- **`devui firmware`: publish and deploy the firmware from the CLI** (14/11): `firmware publish <app.bin> --chip CHIP`
  publishes the release (`--version`, `--security-version`, `--key-id`, `--commit`), and `firmware releases`,
  `rollout`, `status`, `pause`, `resume` and `complete` handle the rollouts, with the publish key (or OIDC) and no
  second factor; publishing and deploying take the key of an administrator of the product. The standard output carries
  only the cloud's JSON ([CLI reference](cli.md#devui-firmware)).
- **ESP8266 on Arduino: each stack thunk in its own section** (14/11): the linker no longer takes into every sketch the
  functions nothing calls (without it, the OTA's Ed25519 would go into every ESP8266 sketch, OTA or not: +19 KB of flash
  and 1.8 KB of RAM). Nothing changes on the wire or in the API.

## 0.1.1 (11/11/2026), protocol 1.2

- **ESP32 without PSRAM on Arduino: dynamic TLS buffers, and `STOPPED` with the memory back** (11/11): on the Arduino
  core 3.3 as it ships, the SDK's idle TLS session holds ~40 KB (the precompiled mbedTLS uses fixed buffers), and on an
  ESP32 without PSRAM a second TLS of the app (an HTTPS API) may not fit. The recommendation for that case is to rebuild
  the core's mbedTLS with dynamic buffers through pioarduino's `custom_sdkconfig`, with the link's `--wrap` that
  pioarduino does not add by itself: the idle session drops to ~4 KB and a second TLS's handshake asks 23 KB instead of
  54 KB ([ESP32 without PSRAM on Arduino](esp32-sem-psram.md)). In the SDK: `devui_stop` now publishes
  `DEVUI_STATUS_STOPPED` only once the TLS session is back in the heap (0.2 to 0.35 s later, instead of at once; with the client stuck
  closing, 20 s later anyway, with a warning in the log), so an app that pauses the SDK can wait for it before opening
  its own TLS; and the Arduino library for the ESP32 family no
  longer carries the vault mode, which it did not offer anyway (+3 KB of heap). Nothing changes on the wire nor in the
  API.

## 0.1.0 (11/11/2026), protocol 1.2

The first numbered version: everything below, from 13/10 up to here. Boards that send 0.0.0 are from before it.

- **The SDK gets a version** (11/11): the SDK's number (`devui_version()`, the `SDK_VERSION` of the `HELLO`) is no
  longer always `0.0.0` and goes up with each change that reaches the board or the CLI: MINOR with what is new to
  whoever uses the SDK, PATCH with a fix, below 1.0.0 until the launch. Two boards with the same number run the same
  SDK; a board built before the first version keeps sending `0.0.0`. The CLI (`devui`, in the `User-Agent`), the
  Arduino library, the ESP-IDF component and the Rust binding carry the same number. This page gets a title per
  version, with the date and the protocol's version, and the history from before stays under "Before 0.1.0". Nothing
  changes on the wire or in the API ([The SDK's versions](compatibilidade.md#the-sdks-versions)).

## Before 0.1.0 (no number, 0.0.0)

The SDK had no number before 0.1.0: every board built from 13/10/2026 up to it sends `0.0.0`. The changes of that
time are grouped by the version of the protocol each one brought.

### Since 26/10/2026, still on protocol 1.2

- **The board's permission on its own records** (11/11): the `device` of each table of the database becomes an object,
  `{"device": [...], "account": [...]}`, after the pattern of `guest`. `device.device`, new and required (it may be
  `[]`), says what the board does on its own records (`DEVUI_DB_DEVICE`), which before it always read and wrote;
  `device.account` is the list of before, on the account's records, with the same default (only `read`). A table where
  the board only inserts takes `"device": {"device": ["insert"]}`, and what it may not do comes back
  `DEVUI_DB_FORBIDDEN`. The old list (`"device": [...]`) is refused: `devui tables push` exits with code 2 showing the
  new form, and the cloud refuses it again. The tables declared before got the four actions on their own records, what
  the board could already do, and `tables get` returns them in the new form. In the portal, the "Declarar tabela"
  ("Declare table") screen becomes a grid of who × scope, and in a new table the row of the board on its own records
  starts empty. Nothing changes on the wire or in the API ([Database](banco-de-dados.md#the-format)).

- **`devui unpublish`: unpublishing from the CLI** (11/11): `devui unpublish --project-key pk_...` takes the product's
  publication in force off the air, on every device of the product, as the **Despublicar** ("Unpublish") button of
  the product's page does, with the same key (or OIDC) as `publish`; the output says the retired hash. With the
  product's interface in the cloud, the tabs have no interface until the next publication; on the device, each board
  serves its own firmware's again. With no publication in force, or with the product locked (its signed publication
  stays), it exits with code 5 and the reason, and nothing changes ([CLI reference](cli.md#devui-unpublish)).

- **The ESP32-C3 takes the SDK's partition table, as the C6** (11/11): the LED example grew by 26,960 to 27,968 B a
  target since 27/10 (18,432 B on the C6), with the local mode, the database, the account's preferences and the refusal
  of the firmware's interface, and no longer fits the 1 MB app of ESP-IDF's default partition table on the C3 (6,672 B
  short, measured on 11/11 in the example's build with ESP-IDF 5.5.5). The example already takes the SDK's table on
  every target; `devui pack --target esp32c3` now warns, as on the C6, that the firmware with the interface does not
  fit the default table, and without `--target` the warning's threshold is the S3's. Nothing changes in the API.

- **`DevUI.getPrefs` in the Arduino shell** (11/11): `devui_get_prefs` gets its method in the shell, as the other
  functions of `devui.h` (the C name without the prefix, in camelCase); an addition to the v1 API.

- **The database's tables belong to the product** (11/11): `devui tables push tabelas.json --project-key pk_...`
  checks the file here, by the cloud's rules (an invalid file exits with code 2, with the table and the field, without
  leaving the machine), and writes the tables in the product, with the same key (or OIDC) as `publish`; the answer
  says the new version. `devui tables get` prints the tables in force, in JSON, ready for a `push`. `devui pack` no
  longer puts `tabelas` in the manifest: a `tabelas.json` beside `web/` is an error, with the reason pointing to the
  product's "Banco de dados" ("Database") tab and to `devui tables`, and `--tabelas` is gone
  ([Database](banco-de-dados.md)).

- **The product decides the interface** (11/11): in a product with its interface in the cloud, the cloud refuses the
  bundle the board announces with `REFUSAL` 4 (`DEVUI_REFUSAL_CLOUD_UI`), and the SDK says on the serial why
  (`bundle REJECT, REFUSAL 4: the product serves its interface from the cloud...`) and stays connected, as at every
  `REJECT`; an earlier SDK logs the 4 as a number. For such a product, the firmware may go without an interface (no
  `web/`): the `HELLO` goes without the bundle's fields, and the tabs get the product's publication
  ([Firmware without an interface](exemplo-led.md#firmware-without-an-interface)).

- **The owner account's time zone and language on the board** (10/11): the `PREFS` frame (0x66) brings the IANA zone,
  its POSIX rule and the owner account's language, and the SDK announces it knows it by bit 7 of `OPTIONS`. Taken, the
  SDK keeps the three in the NVS (with no rewrite when they come the same), tells the app with `DEVUI_EV_PREFS` and, by
  default, applies the rule with `setenv("TZ", …)` and `tzset()`, so `localtime()` comes out in the account's zone,
  also at a boot with no cloud; `devui_config_t.manual_tz` turns that off. A `PREFS` out of the rules (the POSIX
  grammar of `TZ`) is refused with 4400 and nothing changes. The limbo and `devui_factory_reset()` erase the
  preferences and give back the firmware's `TZ`. `devui_get_prefs()` reads the kept ones; in the local mode,
  `/_devui/env` now says the account's `locale` and `time_zone` (or `null`). A rule with a signed transition hour
  (America/Nuuk), which newlib reads wrong, is not applied. New example: `examples/hora-local`
  ([The account's preferences](preferencias.md)).

- **A simple database over the board's connection** (10/11): `devui_db_insert`, `devui_db_update`,
  `devui_db_delete`, `devui_db_find`, `devui_db_aggregate` and the generic `devui_db_request` write, read and sum
  records of the tables the owner declared, in the board's scope (`DEVUI_DB_DEVICE`) or the account's
  (`DEVUI_DB_ACCOUNT`), with the request and the answer in JSON. The SDK builds the request and puts the scope in it;
  the result comes to the callback once (`devui_db_result_t`: the cloud's result, the answer in JSON, the wait asked
  for). At most 4 requests at once (the fifth returns `DEVUI_ERR_DB_LIMIT` with nothing on the wire); with no answer in
  10 s, or with the connection's drop, `DEVUI_DB_UNAVAILABLE`. With no cloud, the call is refused at once, unless the
  app turns on the queue (`devui_db_queue`, in the RAM or in the NVS): the inserts wait and go in order when the
  connection comes back, each with an `op_id` drawn on the board, so the cloud does not write twice. The methods
  `dbInsert`... in the Arduino shell; on the ESP8266, the queue in the RAM only. New example: `examples/banco`
  ([Database](banco-de-dados.md)).

- **Arduino: the library can leave the Serial alone** (09/11): built with `-D DEVUI_ARDUINO_SERIAL=0` (on PlatformIO,
  in `build_flags`, which reach the library too), `DevUI.begin` does not call `Serial.begin` and the SDK writes nothing
  to the Serial, on the ESP32 and on the ESP8266: neither the pairing code's line, nor the warnings of where the key
  is, nor the errors of `begin`. It is for a board whose UART0 TX pin drives something else (the relay on the TX of the
  ESP32-2432S028, the "Cheap Yellow Display"): `Serial.begin` would give the pin back to the UART, and each line would
  toggle it. The pairing goes on the same, and the code reaches the app by the events `DEVUI_EV_PAIR_CODE`
  (`pair_code`, `pair_url`, `pair_ttl_s`) and `DEVUI_EV_PAIR_CODE_ACCEPTED`, to show on the display or on the board's
  page. Out of the option's reach: ESP-IDF's own log (`ESP_LOGx`, the port's warnings), which only reaches the pin
  while it is the UART's (a pin taken by `pinMode` is not), the ROM's boot messages and, on the ESP8266, the fatal
  message of BearSSL's stack overflow, written straight to the UARTs. Without the option, nothing changes (the default
  is 1). No change in the API; on the ESP8266, Hello8266 built with the option is 8.7 KB smaller in the flash.

- **A cloud that could not keep the bundle asks for "try later"** (04/11): when the cloud's storage fails at the end
  of an upload, the `BUNDLE_DONE` comes with `RESULT` 5 and a `RETRY_AFTER_MS`, instead of the 3 ("invalid container")
  of before. The SDK ends the upload, tells the app (`DEVUI_EV_BUNDLE_REJECTED` with `result` 5; in Rust,
  `BundleRejected { result: 5 }`) and logs it on the serial; the connection goes on. Once the wait is over, the cloud
  itself asks for the bundle again on the same connection (`BUNDLE_WANT` from 0), and the board uploads it again,
  with no reconnection and no tab dropped; at most 5 times per upload, with the wait doubling (from 1-2 min to
  16-32 min). The last `RESULT` 5 comes without `RETRY_AFTER_MS`, and the serial says the cloud asks no more on this
  connection. No change in the API; the earlier firmware, which already answers `BUNDLE_WANT` at any moment, uploads
  again the same way.

- **Local mode: the UI over the LAN and the app's AP** (31/10, under review): with `CONFIG_DEVUI_LOCAL`, `devui_local()`
  no longer answers `ESP_ERR_NOT_SUPPORTED` and the board serves its own UI, the lib and `/_devui/env`
  (`mode: "local"`) at `http://<the board's IP>/`, behind its login with the local password (80 bits born on the
  board; `devui_local_secret` gives it to the app to show the owner). Never on an open AP. Each local tab is a session
  from 0x8000 to 0xFFFE, of the kind `DEVUI_SESSION_LOCAL`, with the operator's role; the traffic on the LAN is HTTP
  with no TLS. Additions to the v1 API: `devui_local_secret`, `devui_local_secret_renew`, `DEVUI_SESSION_LOCAL` and
  `DEVUI_LOCAL_SECRET_SIZE` (on Arduino, `DevUI.localSecret` and `DevUI.localSecretRenew`, which answer
  `ESP_ERR_NOT_SUPPORTED`, as `local()`). The ESP8266 stays out. In the LED example, `sdkconfig.localmode` turns the
  mode on ([Local mode](modo-local.md)).

- **The board answers the device API** (26/10): a server, a script or another board
  sends a message to the device with `POST /v1/devices/{id}/messages`, with an access key the owner creates on their
  page, and gets the firmware's answer ([Device API](api-de-dispositivos.md)). On the board, each call is
  a session of the API kind (`SESSION_KIND` 2), which the SDK opens like a tab's; kind 1 (the tunnel) and the unknown
  ones are still refused with 4400. The SDK announces in the `HELLO` that it answers the API (bit 2 of `OPTIONS`),
  always, with no option for the firmware; the earlier SDK refuses the session, and the cloud answers
  `422 firmware_sem_api` to the caller. Additions to the v1 API: `DEVUI_SESSION_BROWSER` and `DEVUI_SESSION_API`, the
  field `session_kind` of `devui_event_t` (in the `SESSION_OPEN`) and the field `kind` of `devui_session_info_t`, the
  same on the Arduino (ESP32 and ESP8266). A firmware that does not want machine calls refuses by the session's kind.
  In the "8266" profile, the `HELLO` of an app with no options grows by 7 bytes (the `OPTIONS`). A new example:
  `examples/api-chamada`, a board that calls another through the API, on ESP-IDF.

- **One board calls another over its own connection** (27/10):
  `devui_call(apelido, dados, tamanho, prazo_ms, callback, ctx)` (C), `call` (Rust),
  `DevUI.call` (Arduino, ESP32 and ESP8266), an addition to the v1 API. The owner links the two boards in the portal
  with a nickname; the firmware calls by the nickname, with no key and no second TLS connection, and the callback comes
  once, on the SDK's task, with the other board's answer or the reason there was none (`DEVUI_CALL_*`, the names of the
  HTTP API, plus `DEVUI_CALL_NOT_SENT` and `DEVUI_CALL_ERROR`, the SDK's own)
  ([Linking one device to another](api-de-dispositivos.md#linking-one-device-to-another)). On the wire,
  the frames `CALL` (0x24) and `CALL_REPLY` (0x25). The called board sees a session of the device kind
  (`DEVUI_SESSION_DEVICE`, 3; `SessionKind::Device` in Rust, a new variant of the `#[non_exhaustive]` enum), which the
  new SDK always opens and announces in the `HELLO` (bit 3 of `OPTIONS`); the earlier SDK refuses it, and the caller
  gets `DEVUI_CALL_UNSUPPORTED`. The `HELLO` does not grow (the `OPTIONS` was already there). New examples:
  `examples/chamar-outro` (ESP-IDF) and `arduino/examples/ChamarOutro` (ESP32 and ESP8266).

- **Named actions in the manifest** (27/10): the `acoes.json` beside `web/` (or
  `--acoes`) goes into the bundle's manifest as `acoes`, and the API caller asks for the action by its name
  (`POST /v1/devices/{id}/actions/{nome}`) ([Named actions](api-de-dispositivos.md#named-actions)).
  `devui pack`, `devui publish` and `devui_add_bundle` check the list before writing or sending (name, description,
  minimum role, the markers `{{nonce}}` and `{{p:<nome>}}` only as a whole value, typed parameters, up to 32 actions, a
  final payload of up to 4 KB in the worst case, the whole manifest up to 8 KB) and refuse it naming the action and the
  field. `devui publish` with actions sends the manifest also when unsigned (`Devui-Manifest`) and checks in the answer
  that the cloud kept the actions; they exist only for the bundle published by the CLI (the board never sends the
  manifest). Without the file, the manifest is the one of before, byte for byte; the firmware does not change.

- **The firmware closes a session** (27/10): `devui_session_close(sessao, motivo)` (C),
  `session_close` (Rust), `DevUI.sessionClose` (Arduino, ESP32 and ESP8266), an addition to the v1 API. It sends the
  `SESSION_CLOSE` with the reason (a code from 1000 to 4999, or 0 for none) and forgets the session at once, with no
  `DEVUI_EV_SESSION_CLOSE`; what was still in the SDK's queue for it is dropped. With 4405, the firmware's refusal: the
  API's event stream ends with the event `closed` (`{"erro":"proibido"}`) and the call gets `403 proibido`
  ([Device API](api-de-dispositivos.md#what-the-firmware-does-for-the-stream)). It also works for a person's
  tab. On the ESP32, it goes into the SDK's queue behind what the app put there before (a `devui_reply` to the session
  goes out before the close); on the ESP8266, it goes out before the function returns.

- **A visible change in the Rust binding: the session's kind in `Event::SessionOpen` and in `SessionInfo`**. Both
  get the field `kind: SessionKind` (the new enum, `Browser`, `Api` or `Other(u8)`, `#[non_exhaustive]`), the same
  `session_kind`/`kind` as in C. Unlike the other changes since 26/10, this one is not only an addition: a new field in
  a variant and in a struct that already existed breaks the code that destructures `Event::SessionOpen { session, role,
  reopened, user }` or `SessionInfo { open, role }` without `..`, or that builds a `SessionInfo` by a literal. Fix: add
  `kind` or `..` to the pattern. A decision of 26/10, preferred to a new function just for the kind; the
  snapshot of the v1 API (`api/devui-rust-v1.txt`) was corrected by hand in those two items, and `SessionKind` went into
  it as an addition. The C and the Arduino do not change.

- **The change of owner comes signed**: the build carries the cloud's ownership key
  beside the roots and the order keys (`owner.pub.pem`, and `owner-next.pub.pem` for the key change, in the order keys'
  folder; the dev profile carries the SDK's staging one). With it, a generation of the new ownership, by the
  `OWNER_CHANGED` or by the `HELLO_ACK`, counts only with the cloud's `OWNER_SIG` that verifies for this `device_id`;
  unsigned, from another key or with a byte changed, the board ignores it (no event, no write) and the serial says
  `owner change ignored (<motivo>): generation <n>`. Without the key in the build, as before. Nothing changes in the
  API. The change of owner through the limbo too (26/10): with the key, the `HELLO_ACK` that takes the board out of the
  limbo gives `PAIRED` only with the signed generation; without it, the board acts as paired on that connection (no
  code, no button), but does not tell the app nor write the owner (`pairing not taken ...` on the serial), and the
  `PAIRED` comes with the first signed `HELLO_ACK` (or `OWNER_CHANGED`). The ownership key is required in the release
  (since 26/10): the ESP-IDF release build without `owner.pub.pem` (pinned as `owner` in the `production.sha256`)
  fails at configure and at `check-bin`, and the production Arduino package (ESP32 and ESP8266) does not come out
  without it; only the dev profile and the test endpoint go without. The ESP-IDF endpoint with the roots pinned as
  production is a release: only with the order keys and the ownership key pinned, like the Arduino package.

- **The factory reset comes signed by the board** (30/10): `devui_factory_reset()` with the connection ready signs the
  `UNPAIR` with the board's identity key (the same as the `HELLO`'s signature; ECDSA P-256 over
  `SHA-256("devui.1/unpair\0" ‖ device_id)`) and sends it with the TLV `SIGNATURE`; then it closes with 1000 and erases
  the key, as before. The `HELLO` now announces it, always, in bit 4 of `OPTIONS` (`UNPAIR_SIGNED`), with no option for
  the firmware; the cloud locks the board when it sees the bit and, from then on, only marks the reset the board
  signed: a compromised gateway no longer resets a board's record on its own. If the signature fails, the `UNPAIR`
  goes without it (the serial says `UNPAIR signature failed`) and the reset happens all the same. Cost: one P-256
  signature per reset (its time on the ESP8266 and on the S3 is still to be measured); the `UNPAIR` grows from 8 to 75
  bytes, and the `HELLO` does not grow (the `OPTIONS` was already there). The earlier cloud ignores the signature.
  Nothing changes in the API. **Since 31/10:** a board that keeps the ownership's generation signs the generation too,
  `SHA-256("devui.1/unpair\0" ‖ device_id ‖ OWNER_GEN)`, with the generation as a little-endian u32. With the factory
  identity the reset keeps the key and the `device_id`, and the deterministic nonce would give the same signature at
  every reset: tied to the generation, which changes at each pairing, the signature of one reset never resets the next
  owner. With no generation kept, the message of before goes. A cloud from before this change refuses the signature
  with the generation (the reset is not marked and the board comes back as a new device or, with a factory identity,
  with the same owner): publish the cloud first. Nothing changes in the API.

- **The `HELLO` says where the key lives** (30/10): every `HELLO` carries the TLV `KEY_STORE` (2 bytes: the scheme and
  the signals), and the cloud works out from it the key's protection level, shows it in the fleet and refuses the
  pairing in a product that demands more (`PAIR_RESULT` 4; the board stays in the limbo renewing the code, and the
  serial says `pairing refused: the key protection is below the product minimum (PAIR_RESULT 4)`). The scheme comes
  from the build: a factory identity by the eFuse's HMAC key (4), by the ECDSA peripheral (5) or under flash encryption
  (3); without `CONFIG_DEVUI_FACTORY_ID`, the NVS (1), and the encrypted NVS (2) only when the key is in the default
  NVS partition of a build with `CONFIG_NVS_ENCRYPTION` (the `devui` partition is never encrypted by the IDF:
  `nvs_flash_init_partition` does not use NVS encryption). The signals are read from the chip at boot: flash
  encryption, secure boot and a virtual eFuse (for tests). ESP8266 and POSIX send NVS, with no signal. The level is
  self-declared: the `HELLO`'s signature proves the key, not where it lives. The `HELLO` grows by 5 bytes: in the
  "8266" profile, the longest host that fits with the other fields at their most drops from 41 to 36 characters (the
  service's has 16). The earlier cloud ignores the TLV. Nothing changes in the API.

- **The unlinking and the change of the ownership key come signed** (27/10). Only on a board with the ownership key
  in the build; without it, nothing changes.
  - **The unlinking:** on a board with a stored generation, the close 4410 becomes only a notice (it reconnects with
    the normal backoff, with the same owner and the same generation). What takes it to the limbo is the `HELLO_ACK`
    with `OWNED` = 0 and the `UNOWN_SIG` (76 bytes: the generation that ends and its signature, with the conventions of
    the `OWNER_SIG`) of a generation equal to or greater than the stored one (since 27/10: the generation only goes
    up); then, as before: `UNPAIRED`, the generation erased. From a lower generation (an old unlinking repeated after a
    new pairing: `stale`, without checking the signature), unsigned, from another key or with a byte changed, the board
    keeps the owner and the generation, with no `ERROR`; the serial says `unown ignored (<motivo>)`, and the connection
    goes on with no cloud session and no pairing code until it drops or until the cloud closes it with 4410 after
    signing. With no stored generation (never paired with a signed generation, or already in the limbo), `OWNED` = 0
    asks for no signature. The local factory reset is still unsigned. **The cloud with the signed unlinking goes before
    the firmware with it**: the earlier cloud sends `OWNED` = 0 without `UNOWN_SIG`, and a board unlinked by it keeps
    the owner until the cloud sends the signature (or until a local factory reset).
  - **The change of the ownership key:** the `HELLO` carries the `OWNER_KEY_SEQ` (the highest change sequence taken;
    0 if none), and the new frame `OWNER_KEY` brings the new key, the sequence and the signature of one of the
    ownership keys the board has. The sequence only goes up (equal or lower: `owner key ignored (stale)`; 0 is 4400),
    and the new key has to be a P-256 point (otherwise, `point`); once taken, the new key becomes the current one and
    the one that signed stays as the second until the next change. Both, with the sequence, stay in the NVS
    (`devui.okeys`) or, on the ESP8266, in the SDK's own sector (a new record, tag 8; the sector already written on the
    boards is read as before), count in place of the build's ones also after a reboot, and survive the factory reset,
    like the trust orders; a change the write refuses does not count (`owner key ignored (not stored)`), and the cloud
    sends it again. Cost: one P-256 check per change; in the "8266" profile, 136 more bytes in the `devui_conn_t` and 7
    in the `HELLO`. A firmware earlier than this one that finds the new record in the ESP8266's sector (going back a
    version) reads it as a cut-off write and drops it, with what came after it, on the next write.

- **The board carries the interface's signature** (26/10): with the maker's key in
  the build (`devui_pack.py --sign-key <file>`, or `idf.py -DDEVUI_SIGN_KEY=<file> build` with `devui_add_bundle`, or
  `devui pack web/ --sign-key <file>` on the Arduino), the packer signs the bundle and writes the 72 bytes of the
  signature next to it (`devui_bundle_sig`, `bundle.sig`); the SDK sends them in the `HELLO` (`BUNDLE_SIG`), and the
  cloud checks them with the product's keys. A signature that does not verify (an unknown or revoked key, or a byte
  changed after signing): the cloud refuses the bundle (`REJECT` with `REFUSAL` 2), the board stays connected, the
  serial says why and the interface of before stays. Verified: the seal "Signed" on the device's page. Additions to the
  v1 API: the field `bundle_sig` of `devui_config_t` is no longer reserved (72 bytes, or `ESP_ERR_INVALID_ARG`),
  `DevUIBundle.bundle_sig` (Arduino) and `Config::bundle_sig` (Rust). Without the key, nothing changes. The private key
  never goes into the firmware.

- **The business event's text refuses the invisible ones too** (26/10): U+2028, U+2029, the
  bidirectional controls (U+061C, U+200E, U+200F, U+202A–U+202E, U+2066–U+2069) and the BOM (U+FEFF); `devui_audit`
  answers `ESP_ERR_INVALID_ARG`. The zero width joiner (U+200D) of composed emoji stays text.

- **Interface signed by the CLI**: `devui keygen` makes the maker's Ed25519
  key, and `devui publish --sign-key` signs the manifest (which names the container's hash); the cloud checks it with
  the product's public keys, registered in the portal, and the interface gets the seal "signed". Only the CLI changes:
  the firmware and the protocol stay the same.

- **Business events in the device's log** (26/10): `devui_audit("abriu o portão")`
  (C), `audit` (Rust), `DevUI.audit` (Arduino, ESP32 and ESP8266), an addition to the v1 API. The board says only what
  happened: the cloud writes the event with its own time (the board's goes apart, when its clock is valid) and with who
  had the interface open; with nobody, the event counts all the same. A text of 1 to 128 B (`DEVUI_AUDIT_MAX`) of
  UTF-8, with no line break nor any other control character. The cloud says in the `HELLO_ACK` (`AUDIT_QUOTA`) that it
  takes the event and how many: 10 at once and 360 an hour by default, counted on the board too
  (`DEVUI_ERR_OVER_QUOTA`). An earlier cloud does not say so, and the function answers `ESP_ERR_NOT_SUPPORTED`; with no
  owner, `ESP_ERR_INVALID_STATE`. The owner sees the events on the device's events page, in the portal.

- **Vault mode: end-to-end encryption per product** (31/10). With
  `CONFIG_DEVUI_VAULT` in the build (off by default) and `devui_config_t.vault = true`, the product's browser sessions
  trade only messages encrypted end to end with the portal's frame (`Noise_XXpsk3_25519_AESGCM_SHA256`; on the ESP32,
  the Everest/HACL\* X25519 that already ships in the IDF's mbedTLS and AES-GCM in hardware): the cloud relays sizes and
  times, never the content. The PSK is born on the board (32 B, under the key's entropy guard) and reaches the user
  outside the cloud: `devui_vault_psk_text(text, size)` gives the 55-character text (11 groups of 5, with a check) for
  the screen, the label or the serial; the short pairing code does not serve as a PSK. The board's X25519 key is
  attested by the identity key. The board keeps the access list (up to 8 users, the first one is the owner, the
  effective role is the less privileged of the list's and the cloud's; `devui_vault_enroll(false)` closes enrolment; a
  change of owner and the return to limbo erase the list; `devui_vault_reset(new_psk)` erases the list and, with
  `true`, draws a new PSK and key). What changes for the app: `DEVUI_EV_SESSION_OPEN` comes only when the tab's
  handshake ends, with the effective role; the largest message is `DEVUI_VAULT_OVERHEAD` (26) bytes shorter; no device
  API sessions nor another board's; the cloud keeps no last state. On the wire: bit 6 of `OPTIONS` (`VAULT`) and the
  `E2E` flag in `DATA`. Additions to the v1 API: the `vault` field, `DEVUI_VAULT_OVERHEAD`, `DEVUI_VAULT_PSK_TEXT_SIZE`,
  `devui_vault_psk_text`, `devui_vault_reset`, `devui_vault_enroll`, and the methods `DevUI.vaultPskText`,
  `vaultReset` and `vaultEnroll` (Arduino; on the ESP8266 they answer `ESP_ERR_NOT_SUPPORTED`). The crypto HAL gains
  two optional primitives, `x25519` and `aead`, after `ctx`; the Rust binding does not turn the vault on yet.

### Protocol 1.2 (from 16/10/2026)

- **Change of owner told to the firmware:** `OWNER_CHANGED` and `OWNER_GEN`, with the generation kept in the NVS; the
  app erases the former owner's data before coming back online.
- **Trust orders** (`TRUST_ORDER`): the handler checks signature, scope, origin and sequence, and applies
  the change of endpoint, roots or keys after the 7 days of operation. An order also comes in by a local path:
  `devui_trust_order_local()` (C), `trust_order_local` (Rust), `DevUI.trustOrderLocal` (Arduino), and the Improv vendor
  command 0xF0 in the LED example (`tools/improv_cli.py order`).
- **The plan's refusals:** `QUOTA_KIND` in the `ERROR` (the month's allowance), and the upload's `REJECT` and a refused
  `BUNDLE_DONE` said on the serial.
- **`DEVUI_EV_CLOCK_SET`**, the ceiling of the cloud's time, and `devui_reply` answering only on the request's
  connection (`DEVUI_ERR_STALE_REQUEST`).
- **Arduino and PlatformIO:** the `ThingFace` library (`DevUI`), the hello world, the package for the
  Library Manager and PlatformIO, and `Serial` on the native USB of the C3 and the S3.
- **Orders in the Arduino package** (25/10): the package carries the three order keys beside the roots
  (`src/devui_trust_gen.h`) and turns the ESP32's `TRUST_ORDER` handler on (`devui: ordens: tratador ligado` on the
  serial); the production's go with its roots (the staging ones until the ceremony), and `--order-keys DIR` gives
  others to an `--endpoint`. The package check refuses one with roots and without the three keys.
- **ESP8266** (18 to 21/10): the same Arduino library on the ESP8266 core 3.1.2, with the "8266" profile (messages of
  up to 1 KB, up to 4 tabs, no signed orders), BearSSL's own stack with a guard zone and the `Hello8266` example
  ([The SDK on the ESP8266](esp8266.md), in Portuguese).
- **Diagnostics of the drop in the `HELLO`** (21/10): `LAST_DROP`, the `OFFLINE`
  reason of the last connection that got online (0 on the first of the boot) with the close code, and `WIFI_RSSI`, the
  Wi-Fi signal in dBm, on the ESP-IDF ports (no RSSI on the P4) and the ESP8266; the cloud shows them in the device's
  health.
- **Examples:** Olá, Formulário and Painel ao vivo, on ESP-IDF and Arduino; the ESPUI adapter (`ThingFaceESPUI`).
- **The code's line on the serial**: the SDK, not the example, writes `devui: pair code XXXX-XXXX ttl=NNN` once
  per code valid in the cloud (a new one, a renewed one or one back from the NVS, after it reaches the cloud); it is the
  line the portal reads from the USB. The examples' Portuguese line is gone
  ([Quickstart](exemplo-led.md#the-codes-line-on-the-serial)).
- **Improv over BLE** (optional: `sdkconfig.ble` in the LED example, the ESP32 family only): the same core as
  Improv Serial (the Wi-Fi and the redirect URL with the base of the `HELLO_ACK`), and a GATT characteristic of its own
  that gives the current pairing code while the board has no owner; the PC client `tools/improv_ble.py`. It costs
  ~99 KB of heap on an ESP32 without PSRAM (the LED example's README). Since 25/10, with an owner the BLE
  is on only for the first 2 minutes after the boot, taking a Wi-Fi in that window, and then off for good, giving back
  ~69 KB of heap on the ESP32 (~56 KB on the S3).
- **`DEVUI_EV_PAIR_CODE_ACCEPTED`** (25/10, added at the end of the enum, on the ESP-IDF and ESP8266 ports;
  `Event::PairCodeAccepted` in Rust): the current code is registered in the cloud, at each send, with the code, the URL
  and the time left. The LED example's code characteristic and Improv URL wait for it. **Since 25/10** it
  comes from the cloud's explicit confirmation, the `PAIR` `CODE_ACK`, checked against the current
  code, no longer from 2 s with no 4429 (which also took for accepted a code the cloud did not keep). With a cloud
  without `CODE_ACK` the event does not come.
- **The `devui: pair code` line waits for the `CODE_ACK`** (25/10): it comes out the moment the cloud
  confirms the current code, instead of 2 s after the send. With a cloud without `CODE_ACK`, it comes out
  5 s after the send, if no 4429 came (the rule before, with 5 s). After the boot's first `CODE_ACK` that wait is off:
  a code the cloud did not confirm (one it did not keep) gets no line. `devui_pair_code_trusted()` and
  `DEVUI_PAIR_NO_ACK_WAIT_MS` (`devui/devui_conn.h`, a core header outside the v1 API, replacing
  `DEVUI_PAIR_LINE_AFTER_MS`) are the rule, which the LED example also uses for the BLE characteristic and the Improv
  URL.
- **The link of a code handed out offline stays valid** (25/10): asked for before the boot's first connection, the
  earlier boot's stored code is the one handed out (with the most time it can have, settled at the connection), instead
  of a new one that gave way to it and killed the link; with 60 s or less left, a new one takes its place.
- **Tools:** the publishing CLI (`devui pack` and `devui publish`), the USB install page (ESP Web Tools and Improv),
  and the documentation built from the repository.
- **`DEVUI_EV_DUPLICATE` emitted** (25/10, an addition): the ESP-IDF and ESP8266 ports now send it when the cloud
  closes the connection with 4409 (another board with the same identity took its place), right after that drop's
  `DEVUI_EV_OFFLINE` (which still goes, with `close_code` 4409), or alone when the 4409 came before
  `DEVUI_EV_ONLINE`. The event was declared since protocol 1.0 and no port emitted it. The docs also no longer say the SDK
  drops a request that waited too long in the app's queue: the app checks that wait
  ([The confirmation levels](confirmacao.md#a-request-that-waited-in-the-apps-queue)), and `DEVUI_ERR_STALE_REQUEST`
  means "the request's connection ended", not "an old request".
- **C3 on PlatformIO** (25/10): the `esp32c3` environment of `arduino/platformio` got `ARDUINO_USB_MODE=1` (without it
  the build stopped on "`USBSerial` was not declared") and the flash in DIO (`board_build.flash_mode = dio`): a QIO app
  on a C3 whose bootloader or flash is DIO reads the NVS wrong, erases the `devui` partition at each boot and changes
  the `device_id` ([the Arduino README](../arduino/README.md)).

### Protocol 1.1 (14 to 16/10/2026)

- **Pairing:** an 8-character code on the serial, by the button, the result and the factory reset; the code survives a
  reboot.
- **Send queue** with `TX_READY`, a local quota, the server's keepalive and messages in pieces.
- **Trust:** build profiles (release with the pinned production roots, development with the staging ones), the clock
  floor that rises with verified leaves, and one partition table for ESP-IDF, Rust and Arduino, with the identity in a
  partition of its own (`devui`).
- **Improv Serial** in the LED example, the ESP Component Registry package and the internal Rust binding, with the
  example on the S3 and the P4.
- **Frozen API** (`devui.h` and the Rust binding), checked at each build.

### Protocol 1.0 (13/10/2026)

- The C99 core of `devui.1`, the POSIX and ESP-IDF ports, the interface's packer and the LED example, on the five
  chips (ESP32, C3, S3, C6 and P4).

# ThingFaceESPUI: the ThingFace adapter for ESPUI

An [ESPUI](https://github.com/s00500/ESPUI) sketch served by the ThingFace cloud: the ESPUI front is the device's UI,
behind the portal's login, and its WebSocket goes through the device's channel (`send`/`on` of the ThingFace lib),
with no web server, no access point and no open port on the device (scope §6.15, F2 T16.2). The API is ESPUI 2.2.4's;
the controls, the callbacks and the updates of a sketch stay as they are.

```cpp
#include <ThingFaceESPUI.h>   // in place of <ESPUI.h>
#include <WiFi.h>

void setup() {
  Serial.begin(115200);
  WiFi.begin("rede", "senha");                       // the station only
  ESPUI.slider("Brilho", [](Control *c, int) { Serial.println(c->value); }, ControlColor::Alizarin, 30);
  ESPUI.begin("Minha placa");                        // starts DevUI; 1st boot: the pairing code on the serial
}
void loop() {}
```

`examples/gui` is ESPUI's own `gui` example with only the changes below. The library needs `ThingFace` (the SDK's
Arduino library, `arduino/` of this repository) and ArduinoJson 7; it is built and tested on the Arduino core 3.3.12 by
PlatformIO (`platformio/`: `pio run -e esp32`), with the SDK's partition table, as the ThingFace examples.

## What changes for a sketch

- **The include:** `ThingFaceESPUI.h` (the library is `ThingFaceESPUI`, so it never mixes with an installed ESPUI).
- **`ESPUI.begin(title)` starts the SDK** (`DevUI.begin`) with the ESPUI front as the device's UI, after `WiFi.begin`.
  The login is the portal's: `begin`'s user and password are not used (a warning goes to the serial), nothing listens
  on the port. `beginLITTLEFS` and `beginSPIFFS` are `begin` (the UI is the bundle). `ESPUI.begin(title, config)`
  takes a whole `devui_config_t` (`project_key`, `fw_version`...).
- **No hotspot nor captive portal**: the example connects as a station only (scope §10.2, item 12).
- **Gone**, with no web server: `prepareFileSystem`, `list`, `writeFile`, `WebServer()`, `WebSocket()`, and the
  `/heap` page. The `fileDisplay` control has no file to show (its file came from the device's LittleFS).
- **Events of DevUI** (`DEVUI_EV_*`): `ESPUI.onEvent(cb)`, not `DevUI.onEvent` (the adapter's handler is there).
- **Callbacks run in the SDK's task** (in ESPUI they ran in AsyncTCP's): short, no blocking, as any DevUI callback.
- **Tabs:** each tab of the portal is an ESPUI client. A reader's tab (role 3) sees the UI and changes nothing: the
  adapter asks the cloud for the readers' messages (`DEVUI_OPT_READER_DATA`) only to send them the UI.
- **Graphs** keep their points while the tab lives (the page runs in an opaque origin, with no localStorage).
- **A new UI is a new upload:** each firmware with another front (another version of this adapter) uploads its bundle
  when it connects, and the cloud takes at most 3 new bundles a day per device (scope §6.10), unless its owner marks it
  as a development device in the portal; above that the page keeps the UI it had until the next day (Brasília).

## How it works

- `web/` is the front of ESPUI 2.2.4 (`data/*.min.*`, unchanged but for a notice line and the files' paths in
  `index.html`, which the cloud wants relative) plus two scripts of the adapter. In the bundle, `tools/pack_espui.py`
  names ESPUI's socket `devui-ws` in place of its path (`controls.js` asks for `"ws://" + host + ":" + port +
  "devui-ws"`): no path, which the cloud refuses quoted (spec §13a), and no URL a browser could open; the pack fails if
  ESPUI's text is not where it expects it. `js/thingface-ws.js` puts, in place of the browser's `WebSocket` for that
  name only, an object with the same face over the device's channel (no socket of the browser is ever made for it); it also takes the inline handlers of the controls ESPUI draws
  (`onchange='numberchange(16)'`, `onmousedown='buttonclick(3, true)'`...), which the CSP refuses: each is a call of
  one of ESPUI's functions with literal arguments, moved to a `data-bw-` attribute as the control is drawn and called
  by a listener of the document (nothing is evaluated; any other `on...` attribute is left to the CSP); and it gives an
  in-memory `localStorage`; `js/espui-start.js` calls ESPUI's `start()`
  on load, which ESPUI did with an inline `onload` the cloud's CSP refuses. On open the object says `bwopen:0`, the
  adapter's one addition to ESPUI's protocol: a new socket of the tab, so the device sends the whole UI again.
- `src/` is ESPUI 2.2.4's C++ (MIT), changed where marked `ThingFace:`: the clients are the tabs (DevUI's sessions),
  each message goes by `DevUI.send` to its tab, and what the SDK's queue has no room for waits in the client and goes
  out at `DEVUI_EV_TX_READY` or on a 100 ms timer (the plan's rate has no event). A chunk of the UI is at most 3000 B
  by ESPUI's estimate (the SDK's largest message is 4 KB).
- `tools/pack_espui.py` (in the SDK) builds the library as its own repository would hold it, with
  `src/espui_devui_bundle.h` packed from `web/` by `devui_pack.py`, and checks it.

## Licence

The adapter is Apache-2.0 (`LICENSE`), START BIT SISTEMAS LTDA. What derives from ESPUI keeps ESPUI's MIT licence and
copyright (Lukas Bachschwell), in `third_party/espui/LICENSE` and at the top of each such file; the front embeds Zepto.js,
tabbedcontent, normalize.css, Skeleton and the Material Design Sliders, all MIT. `NOTICE` lists them, and goes whole
into the UI's bundle as `NOTICE.txt` (+1,474 B of flash), so the front carries its notices wherever it is served.
ESPUI is a project of its authors; this adapter is not endorsed by them.

<!-- pt-BR: 47c5e617982bf580 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# The schema: what your board has and what it does

The schema is a small file that says what your board has and what it can do. The board's code and the page's code come out of it. From then
on you change variables and call functions: you build no message, convert nothing and do not choose when to send.

Never used it? Start with the [LED guide](quickstart.md), with a schema of a single field, and come back here.

## Two ideas

| | What it is | The board | The page |
|---|---|---|---|
| **State** | has a value, and it goes on being true: the temperature, the light that is on | changes the variable | shows it; if you allow it, asks for the change |
| **Action** | happens once: open the gate, ring the bell | runs it, or tells the screens | calls it, or gets the notice |

**How to choose:** if repeating the request changes nothing, it is state. If repeating does it again, it is an action. "Light on" is state; "open the
gate" is an action.

**The board owns the state.** The page asks, the board accepts or refuses, and every screen shows what the board published. The last request
to arrive is the one that counts, whether it comes from the phone, from a button or from the program itself.

## The whole house

A house with a thermometer, a lamp with brightness and a gate. It takes four files.

**`home.json`**, the schema:

```json
{
  "format": 2,
  "name": "home",
  "version": 1,
  "fields": [
    {"name": "temperature", "type": "decimal", "decimals": 1, "unit": "°C", "history": true},
    {"name": "lamp.brightness", "type": "uint8", "set": "operator"},
    {"name": "gate.opened", "type": "bool"}
  ],
  "actions": [
    {"name": "gate.open", "to": ["board", "front"], "role": "operator",
     "params": [{"name": "time", "type": "uint16", "min": 1, "max": 120, "unit": "s"}],
     "refuse": ["no_power"]}
  ]
}
```

**`home.ino`**, the board:

```cpp
#include <WiFi.h>                       // on the ESP8266: ESP8266WiFi.h
#include <ThingFace.h>
#include "home.h"                       // generated

const int LAMP = 4, GATE_BUTTON = 14;

void setup() {
  pinMode(LAMP, OUTPUT);
  pinMode(GATE_BUTTON, INPUT_PULLUP);
  WiFi.begin("network-name", "network-password");

  thing.on.gate.open = [](auto& p) {    // the page called
    if (!hasPower()) return p.no_power;
    openForSeconds(p.time);
    return p.ok;
  };
  thing.begin("pk_...");                // the product's key
}

void loop() {
  analogWrite(LAMP, thing.lamp.brightness);          // the page may have changed it
  thing.temperature = readTemperature();
  thing.gate.opened = gateIsOpen();

  if (buttonPressed(GATE_BUTTON)) {
    openForSeconds(5);
    thing.ui.gate.open({ time: 5 });                 // tells the open screens
  }
  thing.loop();
}
```

`hasPower`, `openForSeconds`, `readTemperature`, `gateIsOpen` and `buttonPressed` are functions of yours: they depend on what is connected
to the board.

**`web/index.html`**, the page:

```html
<!doctype html>
<html lang="en">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Home</title>
<p>Temperature: <span tf="temperature">--</span></p>
<p>Lamp: <input type="range" tf="lamp.brightness"></p>
<p>Gate: <span tf="gate.opened" tf-true="open" tf-false="closed">--</span>
<button tf-action="gate.open" tf-param-time="5">Open for 5 s</button></p>
<p id="notice" role="status"></p>
<script type="module" src="front.js"></script>
```

**`web/front.js`**, only what is not a direct link:

```js
import { connect } from '/_devui/v1.js';
import home from './home.js';           // generated

const thing = await connect(home);
const notice = document.getElementById('notice');

thing.on.gate.open = ({ time }) => {
  notice.textContent = `Gate opened by the button, for ${time} s`;
};
```

### Generating the code

The two generated files are `home.h`, the board's, and `home.js`, the page's. Never edit them: the next generation writes over them.

| Where | What you do |
|---|---|
| **PlatformIO** | nothing: the library generates before the build |
| **ESP-IDF** | one line in `CMakeLists.txt`, only once |
| **Arduino IDE** | download the files from the portal when the schema or the page change, because the IDE runs nothing before the build |

With `home.js` comes also `home.d.ts`, with which the editor completes the names while you write the page. If the schema has a mistake, the build
stops and says the file, the field and the reason. A file that would come out the same is not touched, and nothing is built again for no reason.

**Updated the library?** `home.h` has to be generated again, with the new one. On PlatformIO and ESP-IDF that happens by itself; in the Arduino IDE, download
the files once more. An old `home.h` does not compile, and the message says why.

**PlatformIO.** Leave `home.json` at the root of the project or in `src/`, and the page in `web/`. `home.h` goes to `src/`, or to `include/` if there is
already one there. If the program includes `devui_bundle.h`, the page is also packed again at each build. `platformio.ini` only changes if your project is
different:

| In `platformio.ini` | When |
|---|---|
| `custom_devui_schema = other/home.json` | the schema is in another folder, or the project has more than one |
| `custom_devui_web = ../page` | the page's folder is not `web/` |
| `custom_devui_pack = --product home` | options of [`devui pack`](cli.md#devui-pack), when the page is flashed to the board. With `--sign-key FILE`, it is signed |

**ESP-IDF.** Put `home.json` beside the program, in `main/`, and one line in `main/CMakeLists.txt`, after `idf_component_register`:

```cmake
devui_add_schema(home.json)
```

`home.h` stays in the build folder, and `#include "home.h"` finds it by itself. `home.js` goes to `main/web/`; if the page is in another folder, use
`devui_add_schema(home.json WEB ../page)`. To flash the page to the board, the line `devui_add_bundle(web)` stays as always.

**Arduino IDE.** The portal does the generating, with nothing to install. In the [console](https://console.thingface.com), open your product and its **Schema** tab. Build
the schema there, or click **Bring a file** and choose `home.json`. Then **Download for Arduino**. The screen has three steps:

1. **Page:** choose the `web` folder. With the product's interface **In the cloud**, the button is **Publish the page**, and it becomes the page of all the
   boards of the product. With the interface **On the device**, it is **Continue**, and the page goes in the `.zip`, to be flashed to the board.
2. **Files:** the **First time**, the `.zip` brings the sketch's folder ready, with a `home.ino` for you to complete. Afterwards, use **I have the sketch**: it
   brings only what is generated, and your program is not replaced.
3. **Arduino IDE:** where to put each thing, and the `thing.begin` line with your product's key.

To publish the page from the portal, your account needs its e-mail confirmed, and the portal asks for your password again if you signed in more than 10 minutes
ago. No second factor is needed. The whole walkthrough, from the new product to the board, is in the [LED guide](quickstart.md#3-generate-the-code).

**Prefer the terminal?** With Python 3 installed, inside the sketch's folder. The commands come with the library, which sits beside your sketches:

```sh
python ../libraries/ThingFace/extras/devui/devui.py schema gen home.json --c home.h --js web/home.js --ts web/home.d.ts
python ../libraries/ThingFace/extras/devui/devui.py pack web
```

The second one puts the page in `devui_bundle.h`, and is only needed if the page is flashed to the board.

### The `devui` command

To check the schema without building, publish the page and register versions, use the [CLI](cli.md). It needs Python 3 and a copy of the SDK beside
the project (`git clone https://github.com/thingface-com/thingface-sdk.git`), and the commands of this page are run at the root of the project:

```sh
python ../thingface-sdk/tools/devui.py schema check home.json
```

`check` says the field and what to do when something is wrong, how much each message takes and for how long the board holds without internet.

On ESP-IDF, the schema and the page are in `main/`: replace `home.json` with `main/home.json` and `web` with `main/web` in all of them.

### Publishing the page

The house starts with `thing.begin("pk_...")`: it belongs to a product, and the page comes from it. Create the product and the publish key in the portal, under
**Developer**, and publish the `web` folder:

```sh
python ../thingface-sdk/tools/devui.py publish web --project-key pk_... --key-file ~/.devui-chave
```

In the Arduino IDE, the portal publishes too: it is the **Page** step of **Download for Arduino**.

With no product, flash the page to the board: it is the first form of the table below.

### The forms of `begin`

| You write | When |
|---|---|
| `thing.begin(DEVUI_BUNDLE)` | the page is flashed to the board, with `devui_bundle.h` ([LED guide](quickstart.md)). It needs no product |
| `thing.begin("pk_...")` | the board belongs to a product, and the page was published on it ([`devui publish`](cli.md#devui-publish)) |
| `thing.begin(DEVUI_BUNDLE, "pk_...")` | the board belongs to a product and carries the page. In the portal, the product's **Interface** has to be **on the device**; on a new product it is **in the cloud**, and the page on the board is not used |

The firmware's version is the date of the build. To give another, put it at the end: `thing.begin("pk_...", "1.4.0")`.

## The fields

Each field is a value the board has. A dot in the name puts fields in a group: `lamp.brightness` is
`thing.lamp.brightness`, on the board and on the page. Names use lowercase letters without accents, digits and `_`, and start with a letter.

| `type` | For | On the board (C++) | On the page |
|---|---|---|---|
| `bool` | yes or no | `bool` | `true` or `false` |
| `enum`, with `values` | one option of a list | `thing.mode = thing.mode.cold` | the name: `'cold'` |
| `int8`, `uint8`, `int16`, `uint16`, `int32`, `uint32` | whole number | the integer of the same size | number |
| `decimal`, with `decimals` | number with decimals, up to ±32,767 without counting the point (with 1 decimal, ±3,276.7) | `float` | number |
| `decimal32`, with `decimals` | the same, for larger numbers | `double` | number |
| `float` | number with decimals, with no fixed amount of them | `float` | number |
| `text`, with `max` | text of up to 254 bytes; a letter with an accent takes 2 | takes `String` and `"..."` | text |
| `ipv4` | network address | takes `WiFi.localIP()` | text |
| `countdown` | time left, in seconds | `thing.oven.left = 300` | the seconds left now |
| `countup` | time gone by, in seconds | `thing.oven.running = 0` | the seconds gone by |
| `bytes`, with `max` | data of yours, up to 4,000 bytes | `.set(data, size)` | `Uint8Array` |

**Which integer to use?** `uint8` goes from 0 to 255; `uint16`, from 0 to 65,535; `uint32`, up to 4 billion. The ones that start with `int` take
negative numbers.

What else a field can say:

| Key | What it does | Without it |
|---|---|---|
| `"set": "operator"` | the page and the [API](#calling-from-another-system) may change it, for whoever operates and for the owner. With `"owner"`, only the owner | only the board changes it |
| `"min"`, `"max"` | the range a request may ask for | the type's |
| `"unit"` | the unit, shown beside the value: `"°C"`, `"%"` | none |
| `"label"` | the name for a person to read | none |
| `"history": true` | keeps it in the cloud, for charts ([History](#the-history)) | not kept |
| `"tolerance": 0.2` | does not send a change smaller than this | sends any change |
| `"urgent": true` | sends it right away | `bool` and `enum` already go right away; the others, every 2 s |
| `"null": true` | a request may leave the number with no value | the empty request is refused |
| `"from": ["people"]` | only a person changes it, never a system through the API | both |

**A number with no value.** A `decimal` or a `float` starts with no value until you give it one, and the page shows `null` (or the text that was already in the
element). To go back to "no value", when the sensor fails, use `NAN`: `thing.temperature = NAN`.

**Integers start at zero.** If the field has history, give it the value before `thing.begin()`: that way a zero nobody measured does not become
a point on the chart.

**Counting needs no code.** Assign it once, when it starts. It moves by itself on the board and on the page. Only the board changes it, and it does not go to the
history.

```cpp
thing.network = WiFi.SSID();     // a text longer than max is cut
thing.oven.left = 300;           // starts counting; reading it gives what is left now
if (thing.oven.left == 0) turnOvenOff();
```

## When the page changes a field

The field needs `"set"`. The variable changes by itself inside `thing.loop()`, and never in the middle of a calculation of yours. Two optional functions
help:

```cpp
thing.on.set = [](auto& next) {        // checks before it counts
  return next.heat.off <= next.cool.off ? next.ok : next.overlapping;
};

thing.on.changed = [](auto& s) {       // it already counts: for example, to save it to the flash
  saveToFlash(s.lamp.brightness);
};
```

- **The reason of the refusal** (`overlapping`) comes from a list at the root of the schema: `"refuse": ["overlapping"]`.
- **A request counts whole or not at all.** If the page changes two fields together, both go in or neither does.
- **In `on.set`, `next` is only to look at.** Changing a value there has no effect.

**The most important care:** do not write, at every turn of `loop`, a field that the page also changes. The program writes last and
undoes the request.

```cpp
thing.lamp.brightness = 0;             // in setup: right
// in loop, at every turn: the lamp never turns on from the phone
```

## The actions

| Key | What it says | Without it |
|---|---|---|
| `"to"` | who runs it: `["board"]`, the board; `["front"]`, the open pages; or both | the board |
| `"params"` | the values that go along, with the types of the fields | none |
| `"role"` | who may call it: `reader` (who only views), `operator` or `owner` | `operator` |
| `"refuse"` | the reasons for refusing | none |
| `"returns"` | the values the board gives back | none |
| `"timeout"` | how long to wait for the answer, from `1s` to `10min` | `10s` |
| `"once": true` | repeating the same request does not do it again | it does it again |
| `"reads": true` | it only consults: the call through the API does not go to the activity log. It does not combine with `"once"` | it goes |
| `"from": ["people"]` | only a person calls it, never a system through the API | both |

A parameter or a return may have `"optional": true`, and a text there goes up to 1,000 bytes.

### Answering

```cpp
thing.on.gate.open = [](auto& p) {
  if (!hasPower()) return p.no_power;        // a reason of the schema
  openForSeconds(p.time);
  return p.ok;
};
```

- **With no `return` at all,** the answer is ok. If the function refuses in some case, end it with `return p.ok`, as above.
- **The brackets `[]` stay empty.** To use a variable of yours in there, make it global.
- **Who asked** is in `p.role` (`tf::OWNER`, `tf::OPERATOR` or `tf::READER`), `p.from` (`tf::PEOPLE` or `tf::API`) and `p.who`, a code
  that identifies the person without saying who they are, or an empty text when there is no person.
- **An optional parameter:** `if (p.volume) play(p.volume.value);`, or `p.volume.value_or(50)`.

**To try an action without writing the page,** use the portal: in the [console](https://console.thingface.com), open your product, the **Schema** tab, the schema and, in it,
the **Test** tab. It shows the state live and calls the actions on a board paired to your account. The board really runs them.

### Giving a value back

With `"returns": [{"name": "free", "type": "uint32"}]`:

```cpp
thing.on.card.query = [](auto& p) {
  p.reply.free = freeSpace();
  return p.ok;
};
```

On the page: `const { free } = await thing.card.query();`

### Taking long

The function must not hold the program. If the work takes more than a few seconds, answer later:

```cpp
thing.on.card.format = [](auto& p) {
  startFormatting();
  return p.later;
};

// in loop, when it ends:
if (formattingEnded()) thing.done.card.format.ok({ free: freeSpace() });
```

If it went wrong, call the reason: `thing.done.card.format.no_card()`. Until it ends, a second call gets "busy". That lasts until the
`thing.loop()` that comes after `thing.done`: that is what sends the answer and frees the action. Call `thing.done` only after the function has returned, never inside it.
Raise the action's `"timeout"` to the time it usually takes.

### Not doing it twice

If the internet drops halfway, nobody knows whether the gate opened. With `"once": true`, the page can repeat with no risk, with `error.retry()`: if the
board already did it, it only confirms. Use it for everything that must not happen twice.

### From the board to the page

`thing.ui.gate.open({ time: 5 })` tells every open page of that device. **The notice is lost if there is none
open.** What must not be lost is state: put it in a field.

Always put the notice inside an `if`, so that it goes once, when the thing happens: loose in the `loop`, it goes out at every turn. The SDK lets through up to 5 a second, or 10 in a row after a pause; what goes beyond that is lost, `open` returns `false` and the serial says so.

## On the page

### In the HTML, without JavaScript

| Attribute | What it does |
|---|---|
| `tf="temperature"` | shows the value, with the decimals, the unit and the person's language |
| `tf` on a form control | shows it and, if the person may, changes it. The minimum and the maximum come from the schema |
| `tf-true`, `tf-false` | the texts of a `bool` |
| `tf-action="gate.open"` | calls the action on click |
| `tf-param-time="5"` | a parameter of the action. With `"#field"`, the value comes from the element with `id="field"` |
| `tf-live` | on a slider, sends during the movement too |
| `tf-device="gate"` | of which device, on a [page with several](#a-page-with-several-devices) |

The text you write inside the element shows while there is no value. An empty `<select>` tied to an `enum` gets the options
by itself. While the page loads, with no connection or for who may only view, the controls are locked, and the lib releases them by itself. The button of an action the board does not have disappears.

**For the lock to work from the start,** import `home.js` with `import home from './home.js'`, at the top of a `<script type="module">`, and not with `import()`. In local mode, also write `disabled` in the control's HTML: the lib releases it
once the page is connected. To keep a control off on purpose, put it inside a `<fieldset disabled>`. If the page does not connect within 15 s, the lib shows a notice at the bottom.

**Showing why it did not work.** A refused control goes back to the board's value and tells the page:

```js
const reasons = {
  no_power: 'The gate has no power.',
  offline: 'The board has no connection.',
  timeout: 'The board did not answer.',
};
document.addEventListener('tf-error', (e) => {
  const { code, reason } = e.detail;
  notice.textContent = reasons[reason ?? code] ?? 'It did not work. Try again.';
});
```

### In JavaScript

```js
const thing = await connect(home);

thing.state.temperature;                                  // the value now
thing.on.state = (s) => draw(s);                          // at each change
thing.on.online = (yes) => showConnection(yes);           // the board came in or dropped
thing.on.outdated = () => showNotice();                   // the board uses a schema this page does not know
await thing.set({ lamp: { brightness: 125 } });           // asks for the change
await thing.gate.open({ time: 5 });                       // calls the action
if (thing.can('gate.open')) showButton();                 // the board has it, and this person may
```

Before the first value, `thing.state` already has every field, as `null`. The rest of the library (the person, the files, the database)
is in `thing.tf`: for example, `thing.tf.user` or `thing.tf.files`.

**Every request has an answer.** If it did not work, `set` and the action throw an error:

```js
try {
  await thing.gate.open({ time: 5 });
} catch (error) {
  notice.textContent = reasons[error.reason ?? error.code] ?? error.message;
}
```

| `error.code` | What happened | Did it do anything? |
|---|---|---|
| `refused` | the board refused; the reason is in `error.reason` | no. If it answered later (`p.later`), it depends on your program |
| `invalid` | a value out of the range or of the type; the field is in `error.field` | no |
| `role` | this person may not | no |
| `busy` | the board is busy, or has no memory for the request right now: try again | no |
| `unsupported` | the board does not have the action, or the function is missing in the program | no |
| `outdated` | the page and the board are of versions that do not know each other | no |
| `offline` | the board or the page has no connection | no, if there was already none; if it dropped halfway, nobody knows |
| `timeout` | the board did not answer in time | nobody knows: show the state, not what was asked for |
| `pending`, `restarted` | only with `"once"`: the first attempt is still running, or the board restarted halfway | `error.message` says what to do |

`error.message` brings the explanation, in Portuguese, good for the console. For the person, write your own text.

### A page with several devices

In an application that brings devices together, give the schema of each nickname:

```js
const { gate, tank } = await connect({ gate: gateSchema, tank: tankSchema });
if (tank) tank.on.state = showTank;           // null: nobody linked a device to this nickname
```

In the HTML, put `tf-device="gate"` on the element that surrounds the ones of that device.

## The lists

For many things that are alike. There are two kinds:

| | `size`: fixed quantity | `max`: quantity that varies |
|---|---|---|
| Example | 64 lamps | alarms, shopping list |
| It starts | with all the items | empty |
| Who changes it | the board; with `"set"`, the page too, by the position | only the board; the page asks through actions |

A panel with both:

```json
{
  "format": 2,
  "name": "panel",
  "version": 1,
  "fields": [
    {"name": "lamps", "type": "list", "size": 64, "set": "operator",
     "fields": [{"name": "brightness", "type": "uint8"}]},
    {"name": "alarms", "type": "list", "max": 10, "fields": [
      {"name": "id", "type": "uint16"},
      {"name": "hour", "type": "uint8", "max": 23},
      {"name": "name", "type": "text", "max": 20}]}
  ],
  "actions": [
    {"name": "alarm.add", "refuse": ["full"],
     "params": [{"name": "hour", "type": "uint8", "max": 23}, {"name": "name", "type": "text", "max": 20}]},
    {"name": "alarm.change", "refuse": ["not_found"],
     "params": [{"name": "id", "type": "uint16"}, {"name": "hour", "type": "uint8", "max": 23}]},
    {"name": "alarm.remove", "refuse": ["not_found"],
     "params": [{"name": "id", "type": "uint16"}]}
  ]
}
```

A list has 1 to 255 items, and each item, 1 to 32 fields. It does not go to the history, does not go inside another list, and also serves as a parameter or a
return of an action. In the portal, it is the type **List**. Only the items that changed are sent.

### The fixed list

The count starts at zero: in a list of 64, it goes from 0 to 63.

```cpp
thing.lamps[56].brightness = 125;
for (auto &lamp : thing.lamps) lamp.brightness = 0;   // turns all of them off
```

On the page, in the HTML or in JavaScript:

```html
<input type="range" tf="lamps.56.brightness">
```

```js
await thing.set({ lamps: { 56: { brightness: 125 } } });
```

**The board does not check the position.** If the number comes from outside, compare it with `thing.lamps.size()` first.

### The list that varies

| You write | What it does |
|---|---|
| `thing.alarms.add()` | puts an empty item at the end and gives it to you; `nullptr` if the list is full |
| `thing.alarms.find(7)` | finds the item with `id` 7; `nullptr` if there is none |
| `thing.alarms.remove(7)` | takes out the item with `id` 7; `false` if there was none |
| `thing.alarms.remove_at(0)` | takes one out by the position |
| `size()`, `full()`, `clear()` | how many there are, whether it is full, and emptying it |

**Give each item an `id`.** When an item goes, the ones below it move up, and the position becomes another one's. The `id` does not change: it is how the page says which
one it wants. Your program chooses the number, and the field has to be called `id` for `find` and `remove` to work.

```cpp
uint16_t lastId = 0;

// in setup, before thing.begin:
thing.on.alarm.add = [](auto& p) {
  auto *a = thing.alarms.add();
  if (!a) return p.full;
  a->id = ++lastId;                    // a new number, never repeated
  a->hour = p.hour;
  a->name = p.name;
  return p.ok;
};
thing.on.alarm.change = [](auto& p) {
  auto *a = thing.alarms.find(p.id);
  if (!a) return p.not_found;
  a->hour = p.hour;
  return p.ok;
};
thing.on.alarm.remove = [](auto& p) {
  return thing.alarms.remove(p.id) ? p.ok : p.not_found;
};
```

What `add` and `find` give you is good until the next `remove`: use it at once, do not keep it. After the board restarts, the list comes back empty. If it has to last,
save it to the flash.

On the page, the list is an array, and each button carries the `id` of its item:

```js
const list = document.getElementById('alarms');    // <ul id="alarms"></ul>

thing.on.state = ({ alarms }) => {
  list.replaceChildren(...(alarms ?? []).map((a) => {
    const item = document.createElement('li');
    const remove = document.createElement('button');
    remove.textContent = 'Remove';
    remove.setAttribute('tf-action', 'alarm.remove');
    remove.setAttribute('tf-param-id', a.id);
    item.append(`${a.hour}:00 ${a.name} `, remove);
    return item;
  }));
};

await thing.alarm.add({ hour: 7, name: 'Wake up' });
```

### What does not fit the ESP8266

The ESP8266 sends and receives up to about 1 KB per message, and all the fields go together in one of them. The panel above fits. With 60 alarms in place of 10, the
build stops and says the field that weighs the most (in Portuguese):

```
panel: o estado completo chega a 1520 B, e o ESP8266 envia até 1014 B; o que mais pesa é alarms, com 1441 B
```

What to do:

- make the list's `max` smaller, or that of its texts;
- leave the list out of the state and give it back in parts through an action, with a parameter that says which item to start from;
- keep the items in the [database](banco-de-dados.md);
- or use an ESP32, which goes up to 4 KB.

Look at the memory too: each list of the state takes three times its full size, even empty. The portal's **Check** shows the account and warns about what does not fit
the ESP8266; in the terminal, the account comes out in `schema gen`.

**In Rust** (the whole example is [the house in Rust](../examples/casa-rust/README.md), in Portuguese) it is similar: the fixed list is an array, `thing.lamps[56].brightness = 125`, and the one that varies has `add`, `find`, `find_mut`, `remove` and `remove_at`.

## The versions

**With the board on your desk, change it at will.** Build, flash the board, update the page, and that is it: `version` stays 1. If only one of the
sides changes, the page shows no values and locks the controls until you update the other.

**Once you publish, that version does not change any more,** because there are boards out there using it. Publishing is registering the schema on the product:

```sh
python ../thingface-sdk/tools/devui.py schema push home.json --project-key pk_... --key-file ~/.devui-chave
```

The command leaves a copy in `esquema/home.v1.json` ("esquema" is "schema"). Keep that folder with the project. To go on changing, ask for the next number:

```sh
python ../thingface-sdk/tools/devui.py schema next home.json
```

In the portal, on the **Schema** tab, they are the buttons **Publish** and, afterwards, **Create version 2**.

- **The page speaks with every version.** The generator reads the copies in the `esquema/` folder, beside `home.json`, and puts them all in `home.js`. The old
  boards go on working while you update the others.
- **Publish the page before the firmware.** A page that does not know the board's version looks for it among the ones registered on the product. If it does not find it,
  it locks the controls and calls `thing.on.outdated`: use it to ask the person to open the page again.
- **A new version may:** add, take out and reorder fields and actions; change ranges, roles and reasons.
- **It may not:** change the type or the decimals of a field, parameter or return that already existed, swap `size` for `max` in a list, or take an
  option out of an `enum` or touch their order. A new option goes at the end. Need another type? Create a field with another name.
- **Changing the `unit` or the `label`** of something already published needs a new version too. A published version does not change in anything.

Without registering, the screen and the actions already work between the page and the board. The registration is needed for the history, the API and the webhooks.

## The history

Put `"history": true` on the field. The board takes one measurement a minute, and the cloud keeps it for 30 days. If the internet drops, the board
keeps the measurements in memory and sends them later.

**For the cloud to keep it,** there are three steps on the product, only once:

1. The board belongs to the product: the key `pk_...` is in `thing.begin`.
2. The schema's version is registered: `schema push`.
3. The history is on: in the portal, under **Developer** > the product > **Messages and history**.

**The chart on the page:**

```js
const stop = thing.history('temperature', { last: '8h' }, (points, { gap, error }) => {
  if (error) return showFailure(error);
  draw(points.map((p) => [p.t, p.values.temperature]));
});
```

The function gets all the points at each call and goes on live. `gap` is the last stretch with no measurements. Call `stop()` when leaving the
screen.

**To change the defaults,** put in the schema only what is different:

```json
"history": {"every": "5min", "keep": "365d"},
"screen": {"every": "1s"}
```

| In `history` | What it says | Default |
|---|---|---|
| `every` | how often it measures | `1min` |
| `keep` | for how long the cloud keeps it, up to 3,650 days | `30d` |
| `buffer` | the board's memory for what was not sent yet, such as `"4KB"` | the smallest possible, from 512 bytes |
| `send` | putting several measurements in one sending, such as `{"time": "10min"}`: it saves data | sends each one |
| `guest` | `"read"` lets every guest see the history | only the owner and the administrators |

| In `screen` | What it says | Default |
|---|---|---|
| `every` | how often what changed goes | `2s` |
| `idle` | sends the state even with nobody watching, such as `"5min"` | does not send |

`schema check` says for how long the board holds without internet. The measurements in memory are lost if the power goes; to keep them
on a card, use `"buffer": "app"` and write in the program the part that saves them and hands them over ([the events and the function](formato-1.md#keeping-the-samples-in-your-program)).

## Calling from another system

Whoever calls your board over HTTP uses JSON and the names of the schema. The cloud translates.

```sh
curl -X POST "https://api.thingface.com/v1/devices/<id>/actions/gate.open" \
     -H "Authorization: Bearer $TF_KEY" -H "Content-Type: application/json" \
     -d '{"params": {"time": 5}}'

curl -X PATCH "https://api.thingface.com/v1/devices/<id>/state" \
     -H "Authorization: Bearer $TF_KEY" -H "Content-Type: application/json" \
     -d '{"lamp": {"brightness": 125}}'
```

The board checks everything the same way: the range, the key's role and the `"from"`. The version that is on the board has to be registered on the
product. If the board refuses, the answer is `409` with the reason: `{"error": "refused", "refuse": "no_power", ...}`. An action with a `"timeout"` above
10 s answers `202`, which means delivered, and the result is followed through the state.

The accepted change gives back the new state, if the key may also read the state: `{"ok": true, "state": {...}, "state_at": "..."}`. If it does not arrive in
2 s, only `{"ok": true}` comes, and the change counts all the same. After an action, the cloud also asks the board for the state, for the API and the
webhooks.

**What the program itself changes does not reach the API or the webhooks without an open page:** a sensor or a button, for example. If your system
needs that, put `"screen": {"idle": "5min"}` in the schema. The keys, the webhooks, the codes and the limits are in the
[device API](api-de-dispositivos.md).

## In C, on ESP-IDF

The same `home.h` serves C. In place of `thing` there is a variable with the schema's name, and the functions carry that name in front.

```c
#include "esp_err.h"
#include "home.h"               /* generated */

static uint16_t open_gate(const HomeGateOpenParams *p, const devui_thing_who_t *who)
{
    (void)who;                                  /* who asked: it does not matter here */
    if (!has_power()) {
        return HOME_GATE_OPEN_NO_POWER;
    }
    open_for_seconds(p->time);
    return 0;                                   /* ok */
}

void home_task(void *arg)
{
    (void)arg;
    home.on.gate_open = open_gate;
    ESP_ERROR_CHECK(home_begin(&home, "pk_...")); /* after the Wi-Fi */
    for (;;) {
        set_lamp(home.lamp.brightness);
        home.temperature = read_temperature();
        home.gate.opened = gate_is_open();
        if (button_pressed()) {
            home_ui_gate_open(&home, &(HomeGateOpenParams){.time = 5});
        }
        home_loop(&home, 20);                   /* serves the requests and sleeps for up to 20 ms */
    }
}
```

| In C++ | In C |
|---|---|
| `thing.begin("pk_...")` | `home_begin(&home, "pk_...")`; with no product, `NULL` |
| `thing.loop()` | `home_loop(&home, ms)`: serves the requests and sleeps for up to that time. Use a short time, because the program only sees the new value on the next turn. With 0 it does not sleep: put another wait in the loop, or the board restarts |
| `thing.on.set`, `thing.on.changed` | `home.on.set`, `home.on.changed` |
| `p.later`, and then `thing.done...ok()` | `DEVUI_THING_LATER`, and then `home_done_gate_open(&home, 0)` |
| `thing.network = "..."`, `thing.oven.left = 300` | `home_set_network(&home, "...")`, `home_set_oven_left(&home, 300)` |

**Lists in C:** the fixed one is an array, `home.lamps[56].brightness = 125`. The one that varies has `home.alarms.count` and `home.alarms.items[i]`, with two functions:
`home_add_alarms(&home)`, which gives you the new item or `NULL`, and `home_remove_alarms(&home, i)`, by the position. To find an `id`, go through the items.

Text, address and counting have the function `home_set_...`; the other fields take a direct assignment. Use the schema in a single task, and
include `home.h` in a single file, or only in C files. The same code runs on a [computer](sdk-de-computador.md).

## Common mistakes

The messages of the build come in Portuguese, and are quoted here as they appear.

| What happens | Why | What to do |
|---|---|---|
| the page asks, and the value goes back by itself | the program writes the same field at every turn of `loop` | write it only when the program wants to change it |
| the requests take long or expire | a long `delay` holds `loop` | replace the `delay` with `millis()`, or answer with `p.later` |
| a request gives `unsupported` | the action's function is missing in the program | write its `thing.on...` |
| `a função de thing.on não pode capturar variáveis` ("may not capture variables") | there is something inside the `[]` | leave them empty and use global variables |
| `a função de thing.on devolve p.ok, p.later ou um motivo do esquema, ou nada` ("returns p.ok, p.later, a reason of the schema, or nothing") | the function returns something else, such as `true` | return `p.ok` or a reason |
| `control reaches end of non-void function` | the function of `thing.on` refuses in one case and returns nothing in the other | end it with `return p.ok` |
| the page shows no values and locks the controls, with the board connected | the board and the page came from different schemas | build and flash the board again, and update the page; in the Arduino IDE, download the files first |
| `home.h foi gerado para outra versão do SDK` ("generated for another version of the SDK") | the library was updated afterwards, in the Arduino IDE | download the files again from the portal, or run the installed library's command again |
| `o estado completo chega a ... B, e o ESP8266 envia até 1014 B` ("the whole state reaches ... B, and the ESP8266 sends up to 1014 B") | the fields do not fit one message of the ESP8266 | [make the list or the texts smaller](#what-does-not-fit-the-esp8266) |
| `há mais de um esquema no projeto` ("more than one schema in the project") | two schema files at the root or in `src/`, on PlatformIO | say which one with `custom_devui_schema` |
| `devui_add_schema: apague .../home.h` ("delete") | there is an old copy of `home.h` beside the program, on ESP-IDF | delete it: the build already generates its own |
| `já existe e não foi gerado pelo devui` ("already exists and was not generated by devui") | a file of yours has the name of a generated one, such as `web/home.js` | change the name of your file or of the schema |
| `um programa tem um esquema só` ("a program has a single schema") | two generated files in the same program | join the two schemas in one |
| `mudou, mas a versão 1 já foi publicada` ("changed, but version 1 was already published") | the published schema does not change | `schema next`, as the message says |
| `é um nome reservado do SDK` ("is a name reserved by the SDK") | names such as `on`, `set`, `state` and `history` belong to the library | choose another name |
| the chart starts with a zero | an integer with history and no first value | give it the value before `thing.begin()` |
| the board's notice does not show | no page was open | use a field, not an action |
| the API answers `422` with `unknown_schema` | the board's version is not registered on the product, or the device has no product | `schema push`; the answer's `message` says which case it is |
| the API answers `409` with `schema_mismatch` | the board was flashed with another schema, and the cloud did not know yet | do what the `message` says: call again, or register the board's schema |

## Limits

| What | How much |
|---|---|
| Schemas per firmware | 1 |
| Fields | 128 (a list counts as one) |
| Actions | 64, with up to 32 parameters and 32 returns each |
| The schema's file | 64 KB |
| Text | 254 bytes in a field; 1,000 in a parameter or a return |
| Request and answer | about 1 KB on the ESP8266; 4 KB on the others |
| All the fields together | about 1 KB on the ESP8266; 4 KB on the others |

**Memory.** The generator shows the account of your schema, also during the build, when it changes. On the ESP8266, the LED's schema reserves 864
bytes, and the house's, 1,412 bytes. On the ESP32 the account is similar, and there is much more memory to spare.

In [local mode](modo-local.md), the state and the actions work, with no history; whoever opens the page there is an operator, so what asks for the owner
stays locked. In vault mode they work too, with no history and no API.

<!-- pt-BR: a04c94842c0ee1b2 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# Phone features: notices, alarms, location and Bluetooth

Your device can use the phone of anyone who has the ThingFace app: send a notice, ring an alarm at the right time, read the location, open a call
for help and talk to a Bluetooth device. You make no app at all.

| Feature | Name | What it is for | Who asks | Example |
|---|---|---|---|---|
| Notice | `notice` | to say that something happened: "The gate opened" | the board | [`AvisoNoCelular`](../arduino/examples/AvisoNoCelular/AvisoNoCelular.ino) |
| Alert | `alert` | what cannot wait: it rings, also in silent mode, until somebody stops it | the board | [`AlertaNoCelular`](../arduino/examples/AlertaNoCelular/AlertaNoCelular.ino) |
| Alarm | `alarm` | to ring at a set time, also with no internet | the board or the interface | [`AlarmesDaPlaca`](../arduino/examples/AlarmesDaPlaca/AlarmesDaPlaca.ino) and [`alarme.js`](../examples/celular/web/alarme.js) |
| Location | `location` | to know where the phone is, once, on request | the interface | [`localizacao.js`](../examples/celular/web/localizacao.js) |
| Call for help | `sos` | the person asks for help from who uses the same device | the person, through the interface | [`socorro.js`](../examples/celular/web/socorro.js) |
| Bluetooth | `ble` | to read and command a device near the phone | the interface | [`bluetooth.js`](../examples/celular/web/bluetooth.js) |

**Notice, alert or alarm?** If you already know the time, use the alarm: it is kept on the phone and does not need the internet to ring. If something
has just happened, use the notice. Keep the alert for what gets somebody out of bed, such as a water leak.

**It works in the app for Android.** In the browser, your interface opens just the same, without these features.

> **Not in the Google Play app yet (31 December 2026).** You can already declare the features, write the code and test it in the simulator. On phones, they start to work when the version of the app with these features comes out: until then, the board sends and nothing arrives.

## Three permissions, and all three must be there

1. **The product declares** what it may ask for, and why. It is the next step of this guide.
2. **The person allows it**, for that device and on that phone. Everything starts turned off, and they can change their mind at any time.
3. **Android allows it** to the ThingFace app. The app takes care of that: it explains, and opens the right screen.

Each person decides for themselves. A notice only reaches the phones where somebody allowed it.

## Declare it in the product

The declaration lives in the product, and not in the firmware nor in the interface. The board has to be registered in that product. Write a file
like this one:

```json
{
  "phone": {
    "notice": {
      "pt": "Avisar que o portão abriu ou ficou aberto.",
      "en": "Tell you that the gate opened or was left open."
    },
    "ble": {
      "pt": "Ler o peso da balança.",
      "en": "Read the weight from the scale.",
      "services": ["181d"]
    }
  }
}
```

And write it with the SDK's CLI, with the product's publication key:

```sh
python tools/devui.py phone push celular.json --project-key pk_... --key-file ~/.devui-chave
python tools/devui.py phone get --project-key pk_... --key-file ~/.devui-chave
```

The first command writes it; the second shows what is in force. The example's [`celular.json`](../examples/celular/celular.json) has the six features.

- **Declare only what you use.** The person answers for each feature, and a long list scares people.
- **The sentence is what they read before deciding.** Say what will happen, in Portuguese and in English, in up to 120 characters. "Tell you that the
  gate opened" helps; "Notifications" says nothing.
- **The file counts as a whole.** A feature that left it stops working on every phone.
- **A new feature asks a new question** to each person. Nothing turns itself on.
- **A board already connected only learns about notices and alerts at its next connection.** Turn the board off and on after declaring.
- **In Bluetooth**, `services` says which services the interface may talk to: 1 to 4.
- **Use each feature only for what you wrote.** The person can report abuse, and ThingFace can suspend the feature of your product.

### The interface of several devices

The interface of an [application](cli.md#devui-app) brings several devices together, and has its own declaration. What the person allows counts for the
whole application. The file is the same, with no `kinds`; what changes in the command is who declares, with its own publication key (Keys tab, in the
portal):

```sh
python tools/devui.py phone push celular.json --app-product ID --key-file ~/.devui-chave-da-aplicacao
python tools/devui.py phone push celular.json --app ID --key-file ~/.devui-chave-da-aplicacao
```

- **`--app-product`** declares in the Application Product, for every client's application. **`--app`** declares in an application you publish
  yourself, with no Application Product.
- **Only three features:** `alarm`, `location` and `ble`, the ones the interface asks for. The notice and the alert are the board's: declare them in
  its product, and the person allows them for each device. The call for help also exists only for each device.

## Notice: say that something happened

One line in the firmware, with or without anybody with the interface open:

```cpp
devui_err_t e = DevUI.notify("O portão abriu", 1);
```

In C, it is `devui_notify("O portão abriu", 1, DEVUI_NOTICE, NULL)`. On the phone, the title is the name the person gave to the device, and your text
comes below it.

- **The text** has up to 120 bytes. A letter with an accent takes 2. Do not put the device's name nor a link in it.
- **The kind**, the `1` of the example, is a number of yours, 0 to 255. A new notice takes the place of the last one of the same kind. So "The gate
  opened" and "The gate has been open for 10 minutes" do not pile up.
- **A touch opens your interface.** To open it on a screen, pass the [route](rota.md) at the end, with or without the slash in front:
  `DevUI.notify("O portão abriu", 1, DEVUI_NOTICE, "/portao")`. The route only shows the screen; it must not make anything happen.

The answer says what to do:

| Answer | What happened | What to do |
|---|---|---|
| `ESP_OK` | The notice left the board | Nothing. It does not mean that somebody read it |
| `ESP_ERR_INVALID_STATE` | The board has no connection, or nobody paired it | Try again for some minutes, if it is still true |
| `ESP_ERR_NO_MEM` | There is no room to send now | Try again in some seconds |
| `ESP_ERR_NOT_SUPPORTED` | The product does not declare the feature, or it is suspended | Check the [declaration](#declare-it-in-the-product) |
| `DEVUI_ERR_OVER_QUOTA` | Too many notices | Wait. See the [limits](#limits) |
| `ESP_ERR_INVALID_ARG` | The text or the route is out of the rules | Fix the text |

**Nothing is kept.** The SDK does not repeat the notice, and the first one above the limit is lost even with `ESP_OK`. So the notice is not for what
must arrive for certain. The [example](../arduino/examples/AvisoNoCelular/AvisoNoCelular.ino) tries for 5 minutes and gives up: an "opened" from an
hour ago only confuses.

## Alert: ring until somebody stops it

It is the same function, with another level:

```cpp
DevUI.notify("Vazamento na cozinha", 2, DEVUI_ALERT);
```

The phone rings, also in silent mode, and shows a screen over whatever is open, until the person stops it. The alert has a permission of its own: who
allowed the notices did not allow the alerts.

There are only **3 an hour and 10 a day**. Send one when the problem starts, and not at each reading of the sensor. The
[example](../arduino/examples/AlertaNoCelular/AlertaNoCelular.ino) repeats it after an hour, if the water is still there.

While somebody calls for help, that person's phone stays silent. The alert your board sends in answer shows on it with no sound; on the other
phones, it rings. What is left waiting rings when the call ends.

The alert needs the internet, on the board and on the phone. A siren wired to the board is still the first defense.

## The board's alarms

The board sends a list of alarms, and the phone keeps it. From then on, they ring at the time even with the board off and the phone with no internet.

The list does not sit whole in the memory. The SDK calls your function and asks for one alarm at a time:

```cpp
bool alarme(uint16_t i, devui_alarm_t *a, void *) {
  a->id = i == 0 ? "manha" : "noite";
  a->text = i == 0 ? "Remédio da manhã" : "Remédio da noite";
  a->hour = i == 0 ? 8 : 21;
  a->minute = 0;
  a->days = 0x7F;   // every day; 0x1F is Monday to Friday
  return true;
}

void aoResultado(const devui_alarms_result_t *r, void *) {
  // r->status: DEVUI_DB_OK when the list is in force
}

DevUI.alarmsSet(2, "remedios-1", alarme, aoResultado);
```

- **It is always the whole list**, of up to 64 alarms, and it takes the place of the one before. To clear them all, send it with `0`.
- **The tag**, `"remedios-1"`, is the name of this list. A board that restarts calls the function again, and the SDK does not send again the list that is
  already in force. **Change the tag when you change an alarm**; otherwise the change does not leave the board.
- **The `id`** has up to 16 lower-case letters with no accent, digits and `-`. To change an alarm's time, keep the `id`.
- **The text** has up to 60 characters. There is an optional second line, in `a->note`, and the screen it opens, in `a->route`,
  with or without the slash in front.
- **The time is the phone's.** To ring only once, use `a->at`, in seconds since 1970, and leave `hour`, `minute` and `days` at 0.
- **Always answer the same.** The SDK may ask for the same alarm twice. The texts have to stay alive until the next call.
- **Call it at each connection**, when `DEVUI_EV_ONLINE` comes, and not only as the board starts. A new owner starts with no list. With no connection,
  the answer is `ESP_ERR_INVALID_STATE`.

The alarms start on the owner's phone, and the owner chooses others in the app. The board does not get to know which ones: only how many, in
`r->phones`.

In the result, `DEVUI_DB_INVALID` says that an alarm is out of the rules, and `r->bad` says which. With `DEVUI_DB_LIMIT` or `DEVUI_DB_UNAVAILABLE`, try
later. The [example](../arduino/examples/AlarmesDaPlaca/AlarmesDaPlaca.ino) handles them all.

## The board knows what happened on the phone

Turn the option on at the start and handle the event:

```cpp
void aoEvento(const devui_event_t *ev, void *) {
  if (ev->type != DEVUI_EV_PHONE) return;
  // ev->phone->kind says what it was; ev->phone->alarm, the alarm's id
}

devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
cfg.fw_version = "1.0.0";
cfg.options = DEVUI_OPT_PHONE;   // without this, the event does not come
DevUI.onEvent(aoEvento);
DevUI.begin(cfg);
```

| `kind` | What it was |
|---|---|
| `DEVUI_PHONE_ALARM_RANG` | an alarm of the board rang |
| `DEVUI_PHONE_ALARM_STOPPED` | the person stopped the alarm |
| `DEVUI_PHONE_ALARM_SNOOZED` | they asked for some more minutes; `at_ms` says when it rings again |
| `DEVUI_PHONE_ALERT_STOPPED` | the person stopped an alert |
| `DEVUI_PHONE_HELP_ASKED` | somebody called for help |
| `DEVUI_PHONE_HELP_ENDED` | the call for help ended |

- **Only store it and return.** The function runs inside the SDK. Handle what came in the `loop()`, as in the examples.
- **The event may not come.** A board with no connection does not get it later. Do not leave a siren stuck waiting for it.
- **The call for help comes with no name and no place.** The board may turn on the front light, for example.
- **The alarms made by the interface do not tell the board.**

## In the interface: before the four features

Import the whole library and see what there is:

```js
import * as tf from '/_devui/v1.js'; // never `import { phone }`: where the library is old, it stops the page

const dev = await tf.connect(); // after it, the page already knows what there is
const estado = tf.phone?.status().alarm ?? 'unavailable';
```

| State | What it means | What the page does |
|---|---|---|
| `granted` | the person allowed it | uses it |
| `ask` | it can be asked for | shows the button and asks on the tap |
| `denied` | they refused twice | explains where to change it |
| `suspended` | ThingFace suspended the feature | says that it is not available |
| `unavailable` | there is none: it is the browser, a guest link, an old app, or the product does not declare it | hides the button |

To ask, call `request` **inside the tap on a button**. The app opens its own screen, and the answer is the new state:

```js
botao.addEventListener('click', async () => {
  if (await tf.phone.request('alarm') !== 'granted') return;
  // now you can use it
});
```

- **With no tap in the last 5 seconds**, the request fails with `GESTURE`. Never ask as the page opens.
- **The state may change with the screen open.** `tf.phone.on((estados) => …)` tells you.
- **Only `request` asks.** Using a feature that is still in `ask` fails with `DENIED`.

The example's [`celular.js`](../examples/celular/web/celular.js) puts all this in a few functions, for you to copy.

## Alarm by the interface

```js
await tf.phone.alarms.set([
  { id: 'remedio', text: 'Tomar o remédio', time: '08:00', days: [1, 2, 3, 4, 5] }, // 1 is Monday, 7 is Sunday
  { id: 'consulta', text: 'Consulta', note: 'Leve os exames', at: 1800000000 },      // once, in seconds
]);
```

The rules are those of the [board's alarms](#the-boards-alarms): the list goes whole, with up to 64, and `[]` clears them all. The two lists are apart:
the interface's belongs to the person, and rings also on the phone where they make or change an alarm.

An alarm of every week renews itself while the phone it rings on talks to the cloud. After 30 days without that, it stops on that phone, and the
app says so 3 days before. The page does not need to send the list again. The rule of
[30 days without opening the app](#what-android-does-not-allow) still holds.

A wrong alarm fails with `INVALID`, and the error's message says which and why: `INVALID: alarms[1].time: …`. The `at` is in **seconds**;
`Date.now()` gives milliseconds, so divide it by 1000.

**Which of the two?** If the person chooses the time on the screen, use the interface's: the firmware does not change. If the board is who knows the
times, or they change with nobody opening the screen, use the board's.

## Location

```js
const { lat, lon, accuracy_m, at } = await tf.phone.location.once(); // on the tap
```

It is one reading, with the screen open, at each tap. There is no way to follow the person.

- **Look at `accuracy_m`.** It is the error, in meters. Inside a building, or if the person allowed only the approximate position, it may go above 1,000.
- **The `at`** is the time of the reading, in seconds since 1970.
- **The position only goes to the board if your page sends it.** Send it only if you need it, and say so in the declaration's sentence.

## Call for help

```js
await tf.phone.sos.open(); // on the tap
```

The button of your interface only **opens the app's screen**. Who calls is the person, holding the button of that screen for 1 second. No page calls
for help by itself, and yours does not get to know whether they called.

The call rings on the phones of who has access to the device and turned the feature on. They see the position of who called for up to 60 minutes. The
cloud cannot read that position.

While somebody calls for help, that person's phone stays silent. The alert your board sends in answer shows on it with no sound; on the other
phones, it rings. What is left waiting rings when the call ends.

**Do not promise what it does not do.** The call does not reach the police, the fire department nor an ambulance. It needs the internet, a charged
battery and somebody on the other side. Do not sell it as safety equipment.

## Bluetooth

Your interface talks to a device near the phone, such as a scale or a sensor. It works with Bluetooth Low Energy (BLE).

```js
escolher.addEventListener('click', async () => {
  if (await tf.phone.request('ble') !== 'granted') return;
  const { device, name } = await tf.phone.ble.pick();         // the person chooses from a list of the app
  await tf.phone.ble.connect(device, () => mostrarFim());     // the function runs if the connection drops
  const peso = { device, service: '181d', char: '2a9d' };
  await tf.phone.ble.listen(peso, (dados) => mostrar(dados)); // each value comes in an ArrayBuffer
});
```

There are also `read(target)`, `write(target, bytes)`, with up to 512 bytes, and `close(device)`. The target is the same `{ device, service, char }`.

- **Only the choice needs the tap.** After it, connect, read and write whenever you want.
- **The choice holds until the page reloads.** Do not store the `device`.
- **One device at a time.** Choosing another one ends the connection of the first.
- **Leaving the screen ends the connection.** When the person comes back, connect and listen again: `tf.visible?.on((visivel) => …)` tells you.
- **Declare the service.** A service out of the product's `services` fails with `DENIED`, and a device with none of them does not show in the list.
- **Up to 50 values a second** reach the page. If the device sends more, the oldest ones are lost.

## When the person does not allow it

They have that right, and the rest of the device has to go on just the same.

- **Offer it when it makes sense.** A button "Tell me when it opens" explains better than a question as the page opens.
- **Refused once?** The state is still `ask`. Leave the button in its place and do not insist.
- **Refused twice?** The state becomes `denied`, and the app does not ask any more. Show the way: "In the app, open this device's Settings and tap
  Phone features".
- **Have a plan B.** Without the location, let the person type the address. Without the alert, the board's siren sounds.
- **In the firmware, there is nothing to handle.** The board does not get to know who allowed it. A notice that nobody allowed is lost.

The errors of the interface, besides `DENIED` and `UNAVAILABLE`:

| `e.code` | What happened | What to say |
|---|---|---|
| `GESTURE` | a tap was missing | "Tap again" |
| `HIDDEN` | the person left the screen | nothing; try when they come back |
| `RATE_LIMITED` | too many requests, or an equal one still in course | "Wait a minute" |
| `BUSY` | the phone is busy with another request | "Try again" |
| `TIMEOUT` | there was no answer | "Try again" |
| `SUSPENDED` | the feature is suspended | "It is not available" |
| `INVALID` | the page sent something wrong | it is a bug of your code: read `e.message` |
| `CLOSED` | the Bluetooth connection ended | "Connect again" |
| `FAILED` | the Bluetooth device refused | "Try again" |

## Limits

| What | Limit |
|---|---|
| Notices, per device | 5 in a row, 10 an hour, 50 a day |
| Alerts, per device | 3 an hour, 10 a day |
| Notices, per person | 200 a day, adding all their devices |
| Alerts, per person | 50 a day, adding all their devices |
| Alarms in a list | 64 |
| Changes of the board's list | 60 an hour |
| Requests of the interface | 30 a minute, one of each kind at a time |
| Bluetooth, after the choice | 20 requests a second |

The day of the notices turns at midnight UTC. Turning the board off and on does not reset the count.

## What Android does not allow

Tell this to who uses your product. No app can change it:

- **Total silence.** If the person chooses to silence everything, alarms included, neither the alarm nor the alert rings. In the ordinary silent mode, and
  in a Do Not Disturb that allows alarms, they ring.
- **App force-stopped.** Who opens Android's settings and taps "Force stop" gets no notices, alerts nor alarms until they open the app again. Closing the
  app in the list of recent ones does not do that.
- **Phone without Google's services.** Notices, alerts and calls for help do not arrive; do not count on the board's alarms either. The alarm made by the
  interface and the location work.
- **Phone with no internet.** The alarms it already has ring. A notice may be up to 1 hour late, and an alert up to 10 minutes; after that, they are lost.
- **Battery saving.** Some makers stop apps in the background. The app shows the person what to allow.

And a rule of ThingFace: a person who goes **30 days without opening the app** has to sign in again, and until then the alarms and the notices stop.
So it is after 90 days, even for who opens it. The app says so before. The call for help goes on.

## Where it works

| Where | Notice, alert and the board's alarms | Features in the interface |
|---|---|---|
| App, with the account | yes | yes |
| App, by a guest link | no | no |
| Browser | no | no |
| [Local mode](modo-local.md), straight from the board | no | no |

A guest with an account can use them too, if the owner does not forbid it.

**A product in the vault mode:** the cloud cannot read the text. `notify` sends only the kind and the level, and the phone shows the sentence you wrote
for that kind in the declaration, in `kinds`: `"kinds": {"1": {"pt": "O portão abriu", "en": "The gate opened"}}`. There are up to 32 sentences, of up to 60
characters. The board's list of alarms does not work in that mode; the interface's does.

## Test on the computer

The simulator of the [page's library](https://github.com/thingface-com/thingface-js) (Node.js 24 or newer) has a pretend phone. With this guide's
example:

```sh
git clone https://github.com/thingface-com/thingface-sdk
git clone https://github.com/thingface-com/thingface-js
cd thingface-js
npm ci
npm run sim -- ../thingface-sdk/examples/celular/web --device ../thingface-sdk/examples/celular/device.mjs \
  --phone notice=granted,alert=granted,alarm,location,sos,ble
```

Open `http://127.0.0.1:8787/`. The panel "celular", on the right, shows the notices, the alerts and the alarms, with buttons to ring, stop and snooze
them. There you also allow, refuse and suspend each feature. The panel is in Portuguese. Then check:

1. Refuse a feature twice. Does the rest of the page go on working?
2. Change a feature to "não declarado" (not declared). Does its button go away?
3. Connect the Bluetooth and press "derrubar o Bluetooth" (drop the Bluetooth). Does the page notice?
4. Take `--phone` out of the command. That is the browser: nothing may break.

In the simulator, an alarm rings only by the button. The sound, the screen over the other apps and the silent mode can only be seen on a phone.

## Common problems

| What happens | The likely cause |
|---|---|
| `notify` answers `ESP_ERR_NOT_SUPPORTED` | The product does not declare the feature, or the board is registered in another product. Just declared it? Turn the board off and on |
| `notify` answers `ESP_OK`, and nothing arrives | Nobody allowed this device's notices, or the limit was passed |
| I changed a time in the firmware, and the phone rings at the old one | The list's tag is the same. Change it |
| `DEVUI_EV_PHONE` never comes | `DEVUI_OPT_PHONE` is missing in the options, or the alarm is the interface's |
| Everything is `unavailable` in the app | The product declares nothing, the page read it before `connect()`, or the app is old |
| `GESTURE`, even with a tap | More than 5 seconds went by between the tap and the request. Ask first, load the data later |
| The alarm rings on a strange date, or fails with `INVALID` | The `at` is in milliseconds. Divide it by 1000 |
| The page is blank, and the console says `does not provide an export named 'phone'` | `import { phone }` with an old library. Use `import * as tf` |
| The Bluetooth device does not show | Its service is not in the product's `services`, or it is already connected to another phone |

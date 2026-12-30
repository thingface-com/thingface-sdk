<!-- pt-BR: 65cfb8297a09fc69 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# The contract of the screen and the history

A contract says, in a JSON file, which values the board publishes, the type of each one and how often they go to the
**screen** and to the **history**. With it the board sends only the values, in binary, without the names of the fields,
and the page builds the object again. Whoever uses no contract changes nothing: the messages stay as they are.

The SDK's CLI checks the file and generates, from it, the code of both sides:

```sh
python tools/devui.py contract check thermostat.v1.json thermostat.v2.json
python tools/devui.py contract gen thermostat.v1.json thermostat.v2.json --c main/thermostat_contract.h --js web/thermostat_contract.js
```

Both commands run with no network and no key. This page's example, with what is generated, is in
`tests/contract`, at the root of the SDK.

## The file

```json
{
  "format": 1,
  "name": "thermostat",
  "version": 2,
  "screen": {"every": "2s"},
  "history": {"every": "2min", "keep": "8h", "buffer": "2KB"},
  "fields": [
    {"name": "temperature", "type": "decimal", "scale": 100, "null": true, "tolerance": 0.1, "to": ["screen", "history"]},
    {"name": "heat.relay", "type": "bool", "urgent": true, "to": ["screen", "history"]},
    {"name": "heat.state", "type": "enum", "values": ["off", "waiting", "on"], "urgent": true},
    {"name": "wifi_rssi", "type": "int8", "tolerance": 4},
    {"name": "note", "type": "text", "max": 12}
  ]
}
```

A dot in the name puts fields in a group (`heat.relay` is `state.heat.relay` in the firmware). Without `to`, the field
goes only to the screen.

| Type | Bytes | In the firmware's struct |
|---|---|---|
| `bool` | 1 | `bool` |
| `enum`, with `values` | 1 | `uint8_t`, with the generated constants |
| `int8`, `uint8`, `int16`, `uint16`, `int32`, `uint32` | 1, 2 or 4 | the integer of the same size |
| `float` | 4 | `float`; `NAN` is null |
| `decimal`, with `scale` | 2 | `float`; `NAN` is null, with `"null": true` |
| `decimal32`, with `scale` | 4 | `double`; `NAN` is null, with `"null": true` |
| `ipv4` | 4 | `uint8_t[4]` |
| `text`, with `max` from 1 to 254 bytes | 1 + the text | `char[max + 1]` |
| `bytes`, with `max` from 1 to 4,000 | 2 + the bytes | `struct { uint16_t len; uint8_t data[max]; }` |
| `countdown` | 2 | `uint16_t`: seconds left; screen only |
| `countup` | 4 | `uint32_t`: seconds gone by; screen only |

`tolerance` is the smallest change that goes to the screen, in the value's unit; without it, any change goes. `urgent`
sends the change right away.

| `screen` | What it says | Default |
|---|---|---|
| `every` | how often what changed goes | `2s` |
| `alive` | with no change, how often the sign of life goes | `30s` |
| `whole` | how often the whole state goes | `60s` |
| `idle` | the whole state with nobody watching, or `off` | `off` |

| `history` | What it says | Default |
|---|---|---|
| `every` | how often a sample is made | required |
| `keep` | for how long the cloud keeps it | required |
| `buffer` | the board's memory for the samples not confirmed yet, or `app` | required |
| `send` | `now`, or the packet's limit: `{"time": "5min"}`, `samples`, `bytes` | with `every` under 1 min, packets of 1 min; otherwise, `now` |
| `live` | with somebody watching, send right away even with a packet | `true` |
| `guest` | whether a guest who is not an administrator reads the history: `none` or `read` | `none` |

Durations carry their unit: `ms`, `s`, `min`, `h` or `d`. With screen and history, one of the two `every` is a multiple
of the other.

## When the file is refused

The message, in Portuguese as all of the CLI's, says the file, the field, the reason and the code, and the command exits
with **2**:

```
devui contract: contrato recusado: thermostat.json: fields[0] (temperature).scale: decimal pede a escala: 1, 10, 100, 1000, 10000, 100000 ou 1000000; veio null (bad_scale)
```

`check` also shows the memory account: the size of a sample, how many fit the `buffer`, for how long the board holds
without the cloud and the send queue the contract asks for.

## The firmware's header

`--c` generates a header for C99 and C++11, of the highest version given:

- `ThermostatState`, the state's struct, with a struct inside for each group. A field whose name is reserved in C or C++
  gets a `_` at the end (`default` becomes `default_`);
- the constants of each `enum`: `THERMOSTAT_HEAT_STATE_ON`;
- `thermostat_contract`, with the table of the fields and the static memory.

Include it in as many `.c` and `.cpp` files as you like: the memory exists only once in the program. The build stops with a
message when the installed SDK does not serve the contract, or when the send queue (`DEVUI_CONN_TXQ`) is small for it.

## Publishing in the firmware

Fill the struct and call `devui_publish` as often as you like, for instance at each turn of the loop. The SDK copies the values,
makes a sample when it is the time and sends by itself only what changed. No JSON, no timer and no list of tabs in your code.

```c
#include "devui.h"
#include "thermostat_contract.h"

static void publish(float degrees, bool relay)
{
    ThermostatState s = {0};
    s.temperature = degrees;    /* NAN: no value */
    s.heat.relay = relay;
    s.heat.state = relay ? THERMOSTAT_HEAT_STATE_ON : THERMOSTAT_HEAT_STATE_OFF;
    s.wifi_rssi = -58;
    devui_publish(&thermostat_contract, &s);
}
```

On Arduino, on the ESP32 and on the ESP8266, the contract is found by the struct's type: `DevUI.publish(s);`. In the
[SDK on a computer](sdk-de-computador.md), the call is the ESP-IDF's.

- **Publish before `devui_start`** too: the first connection already announces the contract. When the first `devui_publish` comes after the
  board connected, the SDK connects again, once. **Exception:** with `"buffer": "app"`, publish right after `devui_start`
  ([why](#keeping-the-samples-in-your-program)).
- **From any task**, never from an interrupt. Each call is a whole state: fill every field.
- **Go on calling it with no change too**, at least as fast as the smaller of `history.every` and `screen.alive`. Whoever stops publishing
  stops giving signs of life: a program that hung does not look like a value that did not change.
- **One contract per firmware.** `devui_send`, `devui_reply` and the callbacks go on working beside it.
- **The 1-byte message `0xDF`**, without `DEVUI_TEXT`, is the page asking for the whole state. With a contract in use, the SDK answers it and
  your program does not see it.

The SDK sends the screen only while somebody has the page open: the whole state to whoever opens it, then what changed.

`devui_time_ms()` gives the cloud's time now, in milliseconds since 1970, or 0 before the first connection since the board started. It needs
no contract and does not touch the system's clock.

## The memory account

The contract allocates nothing while the board runs. All of it is fixed and known when it compiles:

| What | How much |
|---|---|
| The contract's engine | 320 B on a 32-bit chip |
| The screen's memory | 2 × the screen's values + one sample + 1 bit per field + 4 B per field + 32 B |
| The history | the contract's `buffer`; nothing with `"app"` |
| Flash, with a contract | 17 to 19 KB, plus 6 KB for the page in the [local mode](modo-local.md) |

The contract `tests/contract/thermostat.v2.json`, with 8 fields, 28 B of screen and a 3 B sample, takes 124 B for the screen, 320 B for the engine and the
2,048 B of `buffer`. **A firmware that uses no contract spends nothing:** neither RAM nor the engine's flash.

`contract check` does the history's account: how many samples fit and for how long the board holds without the cloud. When the memory is
full, the oldest sample is lost, and the chart shows the gap.

## The history on the board

The SDK keeps each sample until the cloud says it stored it, and sends again what had no answer: after a drop, or when the cloud
answers for none of them for 3 minutes. There is no code to write, but
in two cases:

- **Before a restart of your own**, call `devui_history_flush(5000)`: it sends what is left and waits for the confirmation. The restart of the
  SDK's [OTA](ota.md) already does it.
- **For a screen or a log**, `devui_history_status` says whether the history is on, how many samples wait and how many were lost.

This memory does not outlive a power loss. Whoever needs that keeps the samples in the program itself.

## Keeping the samples in your program

With `"buffer": "app"`, the SDK makes and numbers the samples, and your program keeps them wherever it likes: an SD card, the flash, a file. There
are three events and one function:

| Step | Event or function | What to do |
|---|---|---|
| 1 | `DEVUI_EV_HISTORY_SAMPLE` | keep `history->record`, `history->len` bytes, as it came, after the ones before it |
| 2 | `DEVUI_EV_HISTORY_WANT` | the SDK can send: note the request, and read the card in your own task |
| 3 | `devui_history_give` | hand over the records asked for, one after the other, with the event's `id` |
| 4 | `DEVUI_EV_HISTORY_STORED` | the cloud answered up to `history->number`: you may erase them |

- **The request** brings the series and the number of the last record that already went: give the ones after it, in the order they were kept. Series 0
  means from the oldest one with no answer yet.
- **Nothing more?** Call `devui_history_give(id, NULL, 0, NULL)`.
- **No hurry.** While you read the card, the screen goes on. A request with no answer comes again.
- **In a board's `HISTORY_SAMPLE`, do not call the SDK:** the event comes from inside `devui_publish`, in the task that called it. On a computer it
  comes in the SDK's thread, as the others.
- **Here, publish right after `devui_start`**, not before it: the record says whose the sample is, and before it the SDK does not know the owner yet.
  The cloud refuses the samples made earlier (`stored` false), and the board's log warns.
- **`stored` false** means the cloud refused those samples (too old, or of an earlier owner). Erase them all the same.

A record has 28 B of header and the sample's values. Keep it as it came. To find a record in the file, three fields are enough, in little-endian:

| Position | Size | What |
|---|---|---|
| 0 | 1 | the record's format: 1 |
| 1 | 1 | marks of the SDK |
| 2 | 2 | size of the whole record |
| 4 | 4 | series: changes at each start of the board |
| 8 | 4 | number: goes up by 1 at each sample |
| 12 | 16 | owner, contract's version, period and time, the SDK's |
| 28 | | the values |

Records of an earlier start, or of an earlier version of the contract, go up right: each one says which it is of. A sample made before the board
knew the time, and sent only after a restart, stays in the history in the right order, without its exact time.

A complete example, with a file, a slow read and a record cut by a power loss, is in
`tools/contract-sim/records.c`.

## The page

`--js` generates an ES module with data only, with **every** version given. Always give all the ones some board still has:
a page that does not know the board's version cannot read the values.

### Reading it in the page

```js
import { connect } from '/_devui/v1.js';
import contract from './thermostat_contract.js';

const dev = await connect();
const state = dev.contract(contract);
state.on('state', (s) => { degrees.textContent = s.temperature?.toFixed(1) ?? '--'; });
state.on('outdated', () => { notice.textContent = 'Update this page.'; });
```

- **`state` always brings the whole object**, with the groups: `s.heat.relay`. A decimal with no value is `null`, an `enum` comes by its name, and
  `countdown` and `countup` come with the time that passed.
- **The event only comes when a message arrives.** For a clock or a count on the screen, read `state.current` once a second: it is the same
  object, with the counters up to date, or `null` before the first message.
- **A lost message** mends itself: the page notices and asks for the whole state.
- **`outdated`** means the board uses a version the page does not have. Before saying so, the page looks for it in the cloud.
- **`if (dev.contract)`** says whether the lib served already has the feature. `dev.on('message')` stays the same.
- **In the local mode** the page works the same way: the board also serves `/_devui/contract.js`, which the lib loads by itself.

### The history in the page

```js
const stop = dev.history('temperature', { last: '8h' }, (points, { gap, error }) => {
  draw(points.map((p) => [p.t, p.values.temperature]));
});
```

The function gets every point at each call: first what the cloud kept, then each new sample too. The first argument also takes a list of
fields.

| Option or answer | What it is |
|---|---|
| `last` | how far back from now, going on live: `'8h'` or milliseconds |
| `from`, `to` | an interval; with no `to`, it goes on live |
| `points` | from 2 to 2,000: an interval with more than 6,000 samples comes reduced, with `min` and `max` in each point |
| `p.t`, `p.values` | the time, in ms, and the values by name (`'heat.relay'`) |
| `p.approx` | the board did not know the time of that sample: `t` is an estimate |
| `gap` | the last stretch with no samples |
| `error` | why the cloud did not answer; `UNAVAILABLE` on the board's own page |

The history is read by the owner, by the people of the owner's account and by whoever the owner invited as an administrator. The other guests, only with `"guest": "read"`. There is no history on the local network: it
lives in the cloud.

## Versions

When a field, a type or a destination changes, raise `version` and keep the file of the one before. Between versions, a
field of the same name keeps its type and scale, and an `enum` only gains values at the end of the list.

In a CI, `contract gen ... --check` writes nothing and exits with **1** when a generated file is not what the contracts give
now.

The page gets a version it does not have from an address of the cloud that asks for no login. Whoever had access to the device and kept
the address still reads it: it has the **names and types of the fields**, never a value. Put nothing private in the name of a field.

## Registering it in the product

With the product's publication key, as in [`tables`](cli.md):

```sh
python tools/devui.py contract push thermostat.v2.json --project-key pk_... --key-file ~/.devui-chave
python tools/devui.py contract get --project-key pk_... --key-file ~/.devui-chave
python tools/devui.py contract get --name thermostat --version 2 --project-key pk_... --key-file ~/.devui-chave > thermostat.v2.json
```

A registered version never changes: the same number with another content is refused, and the way is to raise `version`.
Sending the same file again does nothing.

The rates change with no new firmware, for the whole product or for one board:

```sh
python tools/devui.py contract set --name thermostat --screen every=5s --history send.time=10min --project-key pk_...
python tools/devui.py contract set --name thermostat --device <id> --screen every=1s --project-key pk_...
python tools/devui.py contract set --name thermostat --defaults --project-key pk_...
```

What goes in the command is the whole adjustment, not an addition to the one before; `--defaults` goes back to what the
contract says. In `--screen`: `every`, `alive`, `whole` and `idle`. In `--history`: `every`, `keep`, `live`, `guest`,
`send=now`, `send.time`, `send.samples` and `send.bytes`. Fields, destinations and `buffer` only change with another
version of the contract. The exit codes are those of the [CLI](cli.md).

## Limits

| Limit | Value |
|---|---|
| The contract's file | 64 KB, 1 to 128 fields |
| The screen at its longest, a sample at its longest | 4,000 B each |
| The send queue (`DEVUI_CONN_TXQ`) | the whole state plus 15 B, and the sample plus 27 B (29 B when it has `text` or `bytes`), plus 10 B for each |
| `screen.every` | 200 ms to 1 h |
| `history.every` | 1 s to 24 h |
| `history.keep` | 1 h to 3,650 days |
| `buffer` | 64 B to 1 MB, with room for two packets and two minutes of samples |
| Whole state | one every 300 ms; asked for by the page, one a second |
| Contracts per firmware | 1 |

In the vault mode the screen works, encrypted, and there is no history. The board encrypts a copy of the message for each open page, and
all of them share the send queue. With the ESP32's default queue (`DEVUI_CONN_TXQ` of 4,096 B), the screen's values, at their longest, have to fit in:

| Pages open at the same time | The screen's values |
|---|---|
| 1 | 1,997 B |
| 2 | 1,521 B |
| 3 | 1,314 B |
| 4 (the board's most) | 973 B |

Above that none of the pages gets the screen until one of them closes, and the board's log warns once. A larger queue raises the limit.

## Compatibility

**In a new project, use the contract.** JSON will be discontinued, and only after every board that uses it is updated: until then, they keep
working. Updating the SDK changes nothing: the contract only starts when the firmware calls `devui_publish`. Boards in JSON and boards with a contract live side by side in one product.

| Board | Cloud | What happens |
|---|---|---|
| no contract | any | everything as before |
| with a contract | the history on in the product, and the version registered | screen and history |
| with a contract | the history off, or a version not registered | the screen works; the samples wait on the board |

**The history starts off, and you turn it on:** in the portal, under **Developer** > the product > the **Messages and history** tab, check "Keep the history of
this product's devices". It reaches the product's boards within a minute, with no new firmware. Turning it off deletes nothing already kept. Vault mode
keeps no history.

Before migrating a product:

1. **Publish the page first**, one that understands JSON and the contract (`dev.on('message')` and `dev.contract`), and only then the firmware. A page
   of JSON alone does not read the contract.
2. **Register the version** with `contract push` before the firmware reaches the boards.
3. **Do you use the [API](api-de-dispositivos.md), webhooks or the stream of events?** The cloud converts to JSON, but with the page closed the board does not send the screen.
   See [From JSON to the contract](migrar-do-json.md), step by step.

## Testing with no board

`tools/contract-sim`, at the root of the SDK, is a device with a contract on the command line, on Linux or on Windows: it simulates a
thermostat, takes the version of the contract, keeps the samples in a file and imitates a slow card or a program that hung.

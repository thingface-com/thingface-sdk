<!-- pt-BR: 144b520db40f1f67 -->
# From JSON to the contract

This guide takes a product that sends JSON with `devui_broadcast` to the [contract](contrato.md), without stopping any board. JSON will be
discontinued after every board that uses it is updated; until then, they keep working.

## When to migrate

| Your board | Advice |
|---|---|
| uses mobile data | now: the board sends only the values that changed |
| writes measurements to the [database](banco-de-dados.md) from time to time, for a chart | now: the history of the contract keeps, gathers and sends again by itself |
| sends few messages, over Wi-Fi | the next time you change the firmware |
| uses the vault mode | the screen works with the contract; the history does not |

On the test ESP8266, with 7 fields, a sample every 5 s and the screen closed, the history in packets of 1 minute used 83% less data than the same
history sent right away.

## The right order

Each step works with the boards as they are. Only step 4 changes a board.

1. **Write the contract** from today's JSON and generate the code of both sides.
2. **Register the version** in the product.
3. **Publish the page** that understands both formats.
4. **Update the firmware**, on one board first, then on the others.

The page goes before the firmware: a page of JSON alone does not read a board with a contract, and the one that understands both serves them all.

### 1. From the JSON to the contract

If the board sends this:

```json
{"temperature": 21.53, "heat": {"relay": true, "state": "on"}, "rssi": -61}
```

the contract is this:

```json
{
  "format": 1,
  "name": "thermostat",
  "version": 1,
  "screen": {"every": "5s"},
  "history": {"every": "1min", "keep": "30d", "buffer": "4KB"},
  "fields": [
    {"name": "temperature", "type": "decimal", "scale": 100, "null": true, "to": ["screen", "history"]},
    {"name": "heat.relay", "type": "bool", "urgent": true, "to": ["screen", "history"]},
    {"name": "heat.state", "type": "enum", "values": ["off", "waiting", "on"], "urgent": true},
    {"name": "rssi", "type": "int8", "tolerance": 4}
  ]
}
```

- **Keep the names.** `heat.relay` comes back to the page as `s.heat.relay`, as in the JSON.
- **`null` in the JSON** asks for `"null": true` in the contract.
- **A text with only some values** becomes an `enum`.
- **A stopwatch that pauses takes two fields:** a `countup` never stops. Use a `uint32` with what it had added before, and a `countup` only of the stretch of now, 0 while it is stopped; an
  `enum` tells the page whether it runs.
- **A list of variable size, or a text over 254 bytes, does not fit the contract.** Send it in JSON with `devui_send`, when it changes and at each `DEVUI_EV_SESSION_OPEN`, without `DEVUI_STATE`:
  there is one last state kept, and it is the contract's. Do not wait for the page to ask: the request of a **reader** does not reach the board, except with `DEVUI_OPT_READER_DATA`.
- **`tolerance`** avoids sending a change nobody notices, such as 1 dBm of signal.

```sh
python tools/devui.py contract gen thermostat.v1.json --c main/thermostat_contract.h --js web/thermostat_contract.js
```

### 2. Register the version

```sh
python tools/devui.py contract push thermostat.v1.json --project-key pk_... --key-file ~/.devui-chave
```

A board with a version that is not registered shows the screen, but its history waits in its memory.

### 3. The page that understands both

```js
const show = (s) => { degrees.textContent = s.temperature?.toFixed(1) ?? '--'; };

dev.contract?.(contract).on('state', show);                    // a board with a contract
dev.on('message', (m) => {                                     // a board in JSON
  if (!(m instanceof ArrayBuffer)) show(m);
});
```

The lib gives the JSON already as an object. The contract's message is binary and comes to `message` too, as an `ArrayBuffer`: the check leaves it out.

### 4. The firmware

Replace the JSON with the generated struct:

```c
ThermostatState s = {0};
s.temperature = temperature;
s.heat.relay = relay;
s.heat.state = relay ? THERMOSTAT_HEAT_STATE_ON : THERMOSTAT_HEAT_STATE_OFF;
s.rssi = rssi;
devui_publish(&thermostat_contract, &s);
```

- **Call it at every turn of the program.** The SDK decides when to send.
- **Remove the `devui_broadcast` of the state.** If it stays, the board sends both and uses more than before.
- **The page's commands do not change:** `devui_send` and the replies go on in JSON.

## Who reads outside the page

| Output | With the contract |
|---|---|
| Device API: `/state` and `/events` | JSON, converted by the cloud, with the whole object. The key may ask for the binary too |
| Webhook `estado` | the same, in the format chosen when the webhook is created |
| History | by the `history` query of the database, with a key that has `db:read` |

**Mind the closed page.** To save data, the board does not send the screen when nobody is watching, and a webhook or a stream of events does not
count as somebody watching:

- When it opens, the stream of events gets one whole state. After that, only what the board sends.
- The webhook `estado` gets nothing with the page closed.
- **Does your system depend on it?** Set `"idle"` in `screen`, for example `"idle": "5min"`: the board sends the whole state at that interval even with nobody watching.

## The measurements already in the database

They stay where they are: the cloud does not copy them to the history. For one continuous chart, read the old ones from the database and the new ones
from the history and join them by the time, until the old ones expire.

## Going back

Flash the previous firmware. The page of step 3 still works, and what the history kept stays until its time.

<!-- pt-BR: 5b547d630d23d597 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# Device API: driving a board over HTTP

A server, a script or another system calls a device through the cloud, over HTTP, with an access key of that device, and gets the
board's answer. You speak JSON.

| You want | Route | Scope of the key |
|---|---|---|
| to tell the board to do something | [`POST /v1/devices/{id}/actions/{name}`](#calling-an-action) | `send` |
| to change a value of the board | [`PATCH /v1/devices/{id}/state`](#changing-the-state) | `send`; with `state` too, the answer brings the new state |
| to know what the board takes | [`GET /v1/devices/{id}/actions`](#finding-out-what-the-board-takes) and [`GET /v1/devices/{id}/schema`](#the-whole-schema) | any |
| to read the last state, also with the board off | [`GET /v1/devices/{id}/state`](#the-last-state) | `state` |
| to hear what happens, live | [`GET /v1/devices/{id}/events`](#the-live-events-sse) | `events` |
| to be called when something happens | [webhook](#webhooks-the-cloud-calls-your-server) | uses no key |
| to know whether the board is online | [`GET /v1/devices/{id}`](#the-presence) | any |
| to send a message to a board with no schema | [`POST /v1/devices/{id}/messages`](#sending-a-message) | `send` |

**Does the board have a [schema](esquema.md)?** Then the cloud knows its names and its types, and the first four lines are your way. **Is it a board
that speaks JSON,** from before the schema? Use `/messages` or the [named actions](#named-actions). Both kinds live together in the same product, and the choice is
made board by board. **Is it a board with the old contract** (`"format": 1`)? Its state is read and heard like that of one with a schema, and it is commanded like one
that speaks JSON.

A board also calls another through its own connection, with no key and no second TLS connection ([Linking one device to another](#linking-one-device-to-another)).

**Do you already use this API?** The names are now in English. See [what changes for you](#what-changes-for-who-already-uses-it).

## The access key

- The device's **owner** creates it, on the device's page in the portal, under "API access", with a name ("garage gate"), a role (owner,
  operator or reader, never above that of who creates it), what it may do (the scopes), IP ranges if you want them and, if you want, an expiry. The text
  `bwd_<id>_<secret>` shows **only once**; the cloud keeps only the secret's SHA-256.
- The key is for **one** device, and only for what its scopes allow. It does not invite, rename or unlink.
- It dies when the owner revokes it, when it expires, when the device is unlinked, transferred or gets a new epoch, and when whoever
  created it loses access to the device. The page shows the last use (date and IP).
- It is a secret: never in the code or in git. On the board, it lives in the flash; revoke it when the board leaves your hands.
- No CORS: the key is not for a web page, where it would leak at the first visit.
- Each key makes up to **60 calls a minute**.

In the examples below, the key is in the environment variable `TF_KEY` (`export TF_KEY=bwd_...` in the terminal, or your
server's vault of secrets), never written in the command.

### What the key may do: the scopes

| Scope | In the portal | Opens |
|---|---|---|
| `send` | Send commands | `POST …/actions/{name}`, `PATCH …/state` and `POST …/messages` |
| `state` | Read the last state | `GET …/state`, and the `state` in the answer of the `PATCH` |
| `events` | Receive live events | `GET …/events` |

- The presence, the list of actions and the schema work with any scope.
- On creation, the default is only `send`; the owner ticks the others. A key has at least one scope.
- The route of a scope the key does not have answers `403` `scope`, without reaching the board.

### IP ranges

- Optional: up to **10** ranges per key, in CIDR, IPv4 or IPv6 (`203.0.113.0/24`, `2001:db8::/32`), or a single address (it counts as `/32` or
  `/128`). With no range at all, the key works from any IP.
- The cloud keeps each range in its canonical form: the host bits go to zero (`203.0.113.7/24` becomes `203.0.113.0/24`), an IPv4 written as IPv6
  (`::ffff:203.0.113.7`) becomes the IPv4, and the repeated ones go away.
- The range is checked right after the key, before everything else: outside it, the answer is `403` `ip`, and the call neither reaches the board nor spends the
  limit of 60 a minute. The IP is the client's as the cloud sees it from outside (behind a NAT, your network's public IP).
- The owner edits a key's scopes and ranges after its creation ("Edit", on the device's page), without changing the secret: whoever uses the key
  goes on with the same text. A change that takes something away (a scope, or an IP the range allowed) closes what the key has open,
  the event stream included, which reopens under the new rules.

## The board with a schema

The examples use the house of the [schema guide](esquema.md#the-whole-house): `temperature`, `lamp.brightness`, which can be changed, and the action
`gate.open`, here with `"label": "Open the gate"` and `"once": true`.

**What it needs:** the version of the schema that is on the board [registered on the product](esquema.md#the-versions). Without the registration, the cloud can neither read nor build the
messages, and answers `422` `unknown_schema`.

The board checks everything again: the range, the key's role and the `"from"`. In vault mode there is no API.

### Calling an action

```bash
curl -sS -X POST "https://api.thingface.com/v1/devices/<id>/actions/gate.open" \
     -H "Authorization: Bearer $TF_KEY" -H "Content-Type: application/json" \
     -d '{"params":{"time":5},"nonce":"9f2c4be07a1d3355"}'
```

```json
{"ok":true,"boot":2874113056,"nonce":"9f2c4be07a1d3355"}
```

The body is optional, and takes only these keys:

| Key | What it is |
|---|---|
| `params` | the action's parameters, with the names of the schema. An `optional` one may be missing or come as `null` |
| `nonce` | 16 hexadecimal digits that identify this order. Only on an action with `once`; without it, the cloud draws one |
| `boot` | the number that came in the previous answer, to [repeat without doing it twice](#repeating-without-doing-it-twice). Only on an action with `once` |

On an action without `once`, sending `nonce` or `boot` is refused with `400` `invalid_param`: the board would not recognize the repetition.

What comes back in the `200`:

| Key | When it comes |
|---|---|
| `ok` | always |
| `returns` | the action gives values back: `{"ok":true,"returns":{"free":1200}}` |
| `repeated` | `true`: this order had already been run, and the board did not repeat it. It comes without the `returns` |
| `nonce`, `boot` | only on an action with `once`. Keep both in case you repeat. `boot` may be missing, if the cloud does not know it |

### Changing the state

```bash
curl -sS -X PATCH "https://api.thingface.com/v1/devices/<id>/state" \
     -H "Authorization: Bearer $TF_KEY" -H "Content-Type: application/json" \
     -d '{"lamp":{"brightness":125}}'
```

```json
{"ok":true,"state":{"temperature":21.5,"lamp":{"brightness":125},"gate":{"opened":false}},
 "state_at":"2026-12-29T14:02:11.512Z"}
```

`state` is the board's whole state **after** the change, as in [`GET /state`](#the-last-state), and `state_at` is when it arrived. It comes even if the
product does not keep the last state.

**Only `{"ok":true}` came?** The change was accepted all the same: do not repeat because of that. `state` is missing when:

- the key does not have the `state` scope;
- the new state did not arrive in 2 s, for example because the board dropped right after accepting.

With `?wait=delivered` or `accepted`, the answer is the usual `202`, without `state`.

- **Send only what changes,** and only fields with `"set"` in the schema.
- **It counts whole or not at all.** One refused field refuses the whole request.
- **A group is an object,** as in the reading: `{"lamp":{"brightness":125}}`, and not `{"lamp.brightness":125}`.
- **A list is changed by the item's position,** starting at 0: `{"lamps":{"56":{"brightness":125}}}`. In the reading, it is an array. This is
  for the list of [fixed quantity](esquema.md#the-lists); the one that varies only changes through actions.
- **You may repeat at will:** the same change gives the same result. That is why there is no `nonce` or `boot` here.

### How each type goes in the JSON

| In the schema | In the JSON |
|---|---|
| the integers | a number with no decimals |
| `decimal`, `decimal32`, `float` | a number. A decimal with extra decimals is rounded |
| `bool` | `true` or `false` |
| `enum` | the option's name, as text |
| `text` | text. One longer than the maximum is refused, not cut |
| `bytes` | text in base64 |
| `ipv4` | `"192.168.0.10"` |
| `list`, in a parameter or a return | an array of objects |

`null` only works on a field with `"null": true` and on an `optional` parameter.

### Finding out what the board takes

```bash
curl -sS "https://api.thingface.com/v1/devices/<id>/actions" -H "Authorization: Bearer $TF_KEY"
```

```json
[{"name":"gate.open","label":"Open the gate","role":"operator","once":true,"reads":false,
  "timeout_ms":10000,"refuse":["no_power"],
  "params":{"time":{"type":"integer","min":1,"max":120,"unit":"s"}}}]
```

| Key | What it is |
|---|---|
| `name` | the name that goes in the route |
| `label` | the name for a person to read, or empty |
| `role` | the lowest key role that calls it: `owner`, `operator` or `reader` |
| `params` | the parameters |
| `once` | `true`: repeating the same order does not do it again |
| `reads` | `true`: it only consults. Calling it does not go to the device's events |
| `timeout_ms` | how long the board has to serve it |
| `returns`, `refuse` | what it gives back, and the reasons for refusing. They only show when there are any |
| `from` | `["people"]`: only a person calls it, and the API cannot. It only shows in that case |

Each parameter and each return brings `type` (`integer`, `decimal`, `float`, `bool`, `text`, `enum`, `bytes`, `ipv4` or `list`) and whatever applies to it:
`min`, `max`, `decimals`, `values`, `max_bytes`, `size`, `fields`, `optional`, `null`, `unit` and `label`. `max_bytes` counts bytes: `é` is worth 2.

The list brings every action the board receives, whatever the key's role. One that only goes from the board to the screens is not in it. A board with no schema
answers with the [actions of `acoes.json`](#named-actions).

#### The whole schema

The list says neither which fields can be changed nor what the board tells the screens. The schema's file says it all:

```bash
curl -sS "https://api.thingface.com/v1/devices/<id>/schema" -H "Authorization: Bearer $TF_KEY"
```

The file comes back as it was registered. The fields with `"set"` are the ones `PATCH` changes. The name, the version and the hash come in the headers `Bw-Contract-Name`,
`Bw-Contract-Version` and `Bw-Contract-Hash` ("contract" is the schema's old name).

### How long the API waits

| Case | What happens |
|---|---|
| action with a `timeout` of up to 10 s (the default is 10 s) | it waits for the board's answer: the `timeout` and 1 s more |
| change of state | it waits for the answer, up to 11 s, and then for the new state, up to 2 s |
| action with a `timeout` above 10 s | it answers `202` `{"delivered":true}` when the board receives it, with the `nonce` and the `boot` if it has `once`. The result is followed through the state, which [may be old](#after-an-action) if there is no open page |

- **`?wait=`** changes what is waited for: `reply`, the answer; `delivered`, the board receiving it; `accepted`, the cloud accepting it (`202` `{"accepted":true}`). With
  `reply` on an action with a `timeout` above 10 s, the answer is `400` `invalid_request`.
- **`?timeout_ms=`**, from 1 to 10000, says how long the **cloud** waits. The board does not know: after a `424` `no_reply`, it may still run it. The one that
  discards an expired request is the board, by the schema's `timeout`. On a change of state, it covers the whole answer, with the wait for `state`.
- If the board's answer arrives before the confirmation of the delivery, it counts in the place of the `202`.

### Repeating without doing it twice

If the network drops halfway, you do not know whether the gate opened. On an action with `once`, repeat with no risk:

1. Draw a `nonce` for each new order and send it in the first call already.
2. If `424` `no_reply` came, repeat with the **same** `nonce` and with the `boot` that came in that answer.

```json
{"error":"no_reply","message":"the reply of the board did not arrive: repeat with the same nonce and the same boot, and it does not run twice",
 "boot":2874113056,"nonce":"9f2c4be07a1d3355","erro":"sem_resposta"}
```

| The repetition gets | What it means |
|---|---|
| `200` with `"repeated":true` | the first one had been run |
| `200` without `repeated` | the first one had not been run, and this one was |
| `409` `pending` | the first one has not ended yet |
| `409` `restarted` | the board restarted after the first one, which may have been run. Nothing was done now. Look at the state before calling again, with the `boot` that came in this answer |
| the same refusal as before | the board's program had already refused |

- **Always send `boot` when repeating.** Without it, the repetition is only protected while the board does not restart.
- **`boot` is only given back, never compared.** The same start of the board may show up with two numbers.
- **Not even the error's answer arrived?** Then you do not have the `boot`: look at the state before repeating.
- The board remembers the last 16 calls with `once`. After that, the repetition runs again.
- **Without `once`,** after a `no_reply` only the state says what happened.
- **When looking at the state,** check `Bw-State-At`: it has to be from after the call. After a `no_reply`, the cloud asks the board for the state
  1 s later, but it [may not come, or may still be the one from before](#after-an-action). When in doubt, open the [event stream](#the-live-events-sse).

## Sending a message

For the board that has no schema. The cloud interprets nothing: it delivers to the board the bytes you sent and gives back the ones it answered.

```
POST https://api.thingface.com/v1/devices/{device_id}/messages?wait=reply&timeout_ms=10000
Authorization: Bearer bwd_...
Content-Type: application/json

{"acao":"pulso","nonce":"9f2c4be07a1d3355"}
```

| Part | Value |
|---|---|
| `Authorization` | `Bearer bwd_<id>_<secret>` |
| `Content-Type` | `application/json` or `text/*`: it reaches the board as text (`DEVUI_TEXT`); any other, as bytes |
| `?wait=` | `reply` (default): waits for the board's answer; `delivered`: the board's callback received it; `accepted`: the cloud's queue accepted it |
| `?timeout_ms=` | how long the cloud waits for the board: default 10000 (10 s), which is also the maximum |
| Body | the payload, up to 4 KB |

With `curl`:

```bash
curl -sS -X POST "https://api.thingface.com/v1/devices/<id>/messages" \
     -H "Authorization: Bearer $TF_KEY" -H "Content-Type: application/json" \
     -d '{"acao":"pulso","nonce":"9f2c4be07a1d3355"}'
```

The `200` brings the body the board answered. The `202`, of `delivered` and `accepted`, comes with no body.

## The presence

`GET /v1/devices/{device_id}` says the name, whether the board is online (and since when) and the firmware's version, without opening a session on the board:

```bash
curl -sS "https://api.thingface.com/v1/devices/<id>" -H "Authorization: Bearer $TF_KEY"
```

```json
{"id":"<id>","name":"Gate","online":true,"since":"2026-10-26T09:12:03Z","fw_version":"1.4.0"}
```

## The last state

`GET /v1/devices/{device_id}/state` gives the last state the cloud kept, without talking to the board: the answer comes even with it off.

```bash
curl -sS -i "https://api.thingface.com/v1/devices/<id>/state" -H "Authorization: Bearer $TF_KEY"
```

```
HTTP/1.1 200 OK
Content-Type: text/plain; charset=utf-8
Last-Modified: Tue, 29 Dec 2026 14:02:11 GMT
Bw-State-At: 2026-12-29T14:02:11.512Z
Bw-Contract-Version: 1
Bw-Contract-Name: home
Bw-Contract-Hash: <64 hexadecimal digits>
Cache-Control: no-store

{"temperature":21.5,"lamp":{"brightness":125},"gate":{"opened":false}}
```

- **With a schema,** the body is JSON with the names of the schema, and the `Bw-Contract-*` headers say which one it is. The `Content-Type` is `text/plain`, as it always
  was on this route: read the body as JSON all the same. With `?format=binary`, the board's bytes come.
- **With no schema,** the body is what the board sent, unread by the cloud: `text/plain; charset=utf-8` if the message came with `DEVUI_TEXT`, otherwise
  `application/octet-stream`. There are no `Bw-Contract-*`.
- `Bw-State-At` is when the state reached the cloud (ISO 8601, UTC, with the fraction of a second when there is one); `Last-Modified`, the same instant as an HTTP
  date.
- **With a page open, the kept state may be up to a minute behind:** the board sends the screens only what changed, and the cloud keeps the whole state, which comes every 60 s
  or in the time of the schema's `screen.whole`. After a `PATCH` or an action, it comes right away. To follow it live, use the stream of events.
- **The product has to keep the state.** It is the option "Keep the last state of the devices", in the developer's portal. Without it, or if the board
  has not sent any state since, the answer is `404` `no_state`. An unlinking or a change of owner erases the kept state.
- Without the schema registered: `422` `unknown_schema`, with the board's schema in the `Bw-Contract-*` headers.
- On a board with no schema, what counts as state is the **broadcast** message with `DEVUI_STATE`, of up to 4 KB: the same one the page gets when it opens (`lastKnown`).

### New state with no open page

With nobody on the page, the board with a schema does not send the state on its own, to save data. `/state`, the event stream and the
webhooks do not count as somebody watching.

| What changed the state, with no open page | Does it reach `/state`, the stream and the webhooks? |
|---|---|
| an accepted `PATCH` | yes: the cloud asks the board for the state |
| an action called through the API, or a request whose answer did not arrive | yes, [with a limit](#after-an-action) |
| **the board's own program:** a sensor, a button, a timer | **no**, until the board sends the state for another reason |

The cloud asks each board for one state a second at most. Several changes in a row may arrive together, in a single state. And a `GET /state` made right after the
`PATCH` may, for an instant, still show the earlier value: use the `state` of the answer.

**For what the board's program changes by itself:**

- **Does your system depend on that state?** Put `"screen": {"idle": "5min"}` in the schema: the board starts sending the whole state every 5 minutes, even with no
  open page. It goes from `10s` to `24h`.
- **Need it now?** Open the [event stream](#the-live-events-sse): on opening, it asks the board for the whole state, once every 30 s at most. If
  another stream asked less than that ago, the last one the board sent comes.
- **Something that cannot wait** is an [action on the screens](esquema.md#from-the-board-to-the-page): the board sends it right away to the stream and to the webhook that
  asked for them, also with no open page.

#### After an action

The action's answer neither brings the state nor waits for it. The cloud asks for it next:

- **The board answered:** the state asked for already brings what the action changed up to the answer.
- **Only the delivery was confirmed** (`202`): the cloud asks for the state 1 s later. What the program changes after that does not arrive by itself. On a long action, use
  `"screen": {"idle": ...}` or open the event stream when it should have ended already.
- **The answer did not arrive** (`424` `no_reply`), on an action or on a `PATCH`: the cloud also asks for the state 1 s later, because the board may have run it.
  If the board drops before sending the state, the cloud asks for it when the board is back, for up to 24 h, with the same owner and allowance left in the month. There
  are two limits: an update of the cloud in between may lose the request; and, if its program is still busy, what comes may be the one from before.
- **The action only consults** (`"reads": true`): the cloud asks for nothing.

## The live events (SSE)

`GET /v1/devices/{device_id}/events` opens a stream of [Server-Sent Events](https://html.spec.whatwg.org/multipage/server-sent-events.html): the HTTP connection
stays open, and the cloud writes each event of the device in it as soon as it happens. With `curl`, use `-N` to see each event right away:

```bash
curl -sS -N "https://api.thingface.com/v1/devices/<id>/events?actions=true" \
     -H "Authorization: Bearer $TF_KEY" -H "Accept: text/event-stream"
```

```
event: presence
data: {"online":true,"since":"2026-12-29T14:00:03Z"}

event: message
data: {"contract":{"hash":"…","name":"home","version":1},"text":"{\"temperature\":21.5,\"lamp\":{\"brightness\":125},\"gate\":{\"opened\":false}}"}

event: action
data: {"action":"gate.open","contract":{"hash":"…","name":"home","version":1},"params":{"time":5}}

: keepalive

event: presence
data: {"online":false,"since":"2026-12-29T14:52:41Z"}
```

| Event | `data` | When |
|---|---|---|
| `presence` | `{"online":bool,"since":"<ISO 8601>"}` | the first one, right on opening (`online: true`); and the last one, when the board drops (`online: false`), and the stream ends |
| `message`, with a schema | `{"text":"<the state, in JSON>","contract":{…}}` | the whole state: one right after opening, and another each time the board sends it ([when it sends with no open page](#new-state-with-no-open-page)). With `?format=binary`, `{"base64":"…","contract":{…}}`, with the bytes |
| `message`, with no schema | `{"text":"..."}` or `{"base64":"..."}` | each message the board sends to whoever is open. `text` when it came with `DEVUI_TEXT` and is valid UTF-8; otherwise, the bytes in `base64` |
| `action` | `{"action":"<name>","params":{…},"contract":{…}}` | the board called an [action on the screens](esquema.md#from-the-board-to-the-page). Only with `?actions=true` |
| `contract` | `{"error":"unknown_schema","message":"…","contract":{…}}` | the product does not have the board's schema: the states and the actions do not arrive until it is registered. Here `contract` brings only the `version`. It does not come with `?format=binary`, which goes on getting the states |
| `reconnect` | `{"retry_after_ms":1000}` | the stream reached its longest time (1 h) or the server is about to restart: it closes right after, and the client opens another after the wait |
| `closed` | `{"error":"forbidden","message":"…"}` | the board refused the stream ([below](#what-the-firmware-does-for-the-stream)): it closes right after, and reopening is of no use while the firmware refuses |
| `: keepalive` | (a comment, with no event) | every 25 s, so that no proxy closes the idle connection; whoever reads with an SSE library does not even see it |

**The board's actions:**

- The default is `?actions=false`: whoever does not ask does not get them.
- They always come in JSON, also with `?format=binary`. An `optional` parameter that did not come shows as `null`.
- **An action is lost if nobody is listening.** What must not be lost should be a field of the state.

The rules of the stream:

- **One per key.** With a stream of the key open, the second one gets `409` `already_open`. Whoever needs two readers creates two keys.
- **Up to 1 h.** Then, the `reconnect` event and the end; the client reconnects (the opening counts 1 in the limit of 60 a minute; the open stream does not). The
  SSE libraries reconnect by themselves when the connection closes; `retry_after_ms` says how long to wait.
- **It takes one session of the board** while it is open, like a tab (4 on the ESP8266 and on the boards without PSRAM). With all of them in use, the answer is `503` `busy` and
  `Retry-After`: the stream **never drops a person's tab**. Board disconnected on opening: `503` `offline`; SDK from before 26/10/2026: `422`
  `no_api`.
- **Whoever reads slowly loses messages.** The cloud does not hold the board because of a slow client: what does not fit the stream's buffer is discarded
  (delivery at most once), and the end (the `reconnect`, the board dropping) arrives all the same. The stream repeats neither what was lost nor what
  happened while it was closed: for the current state, read `/state` on reconnecting.
- **The board dropped:** the `presence` event with `online: false`, and the stream ends. When it is back, the stream does not reopen by itself: the client opens another (until then,
  it gets `503` `offline`; the presence says when the board came back).
- **Closed with no event:** revoking the key, an edit that takes away the `events` scope or the client's IP, the key expiring, the
  unlinking, the change of owner and the block close the stream with no notice (the key is checked again at each keepalive, so within 25 s). The
  reconnection gets the reason: `401` `unauthenticated`, `403` `scope`, `403` `ip` or `403` `forbidden`.
- **The board refused:** the `closed` event, and the stream ends. The reconnection opens again (the cloud does not know whether the firmware changed its mind) and, with the same
  firmware, gets another `closed`: on seeing this event, do not reopen by yourself.
- Nothing the board sends to the stream is stored by it or goes to a log: the device's events record only the opening and the end (the key, how long it lasted and
  the reason of the end).

### What the firmware does for the stream

For the board, the event stream is **a common API session** (`DEVUI_EV_SESSION_OPEN` with `ev->session_kind ==
DEVUI_SESSION_API`, the key's role in `ev->role` and its pseudonym in `ev->user`), only a long one: it opens when
the stream opens and closes (`DEVUI_EV_SESSION_CLOSE`) when it ends, and no message arrives through it. The firmware
needs nothing new: what it already sends to the tabs by broadcast (`devui_send(DEVUI_ALL, ...)`) reaches the stream as
`message`. For the stream and `/state` to show the board's state, send it **by broadcast**, as to the tabs, with
`DEVUI_STATE` when the message is the whole state (only that one the cloud keeps as the last state); what the firmware
sends to a single session (`devui_send(session, ...)` with a tab's session) does not go to the stream.

A board with a [schema](esquema.md) needs none of this: the SDK sends the state and the actions to the stream by itself.

The broadcast goes to every open session, the stream's included, as it goes to a reader's tab. The first to decide whether
a machine listens to the board is the owner, by giving the key the `events` scope or not; the firmware sees who is listening through the
session's events, if it wants to count.

**Refusing the stream.** The stream sends nothing to the board, so there is no request to answer with an error
([below](#the-firmware-that-wants-no-machine-calls)): the firmware that wants no machine listening **closes the
session** with `devui_session_close(session, 4405)` (since 27/10; 4405 is the code of the firmware's refusal). Whoever reads the stream
gets the `closed` event with the code `forbidden`, and the stream ends; a call closed this way gets `403`
`forbidden`. The board forgets the session at once: `devui_session_info` starts answering `ESP_ERR_NOT_FOUND`, what
was still in the SDK's queue for it is discarded, and the `DEVUI_EV_SESSION_CLOSE` does not come for it (the app is the one that
closed it); a message of the cloud's for it that was still on its way is discarded, and a `devui_send` to it after that
is accepted and discarded, as for any closed session. It can be called from inside the event callback, as
below:

```c
static void on_event(const devui_event_t *ev, void *ctx)
{
    (void)ctx;
    if (ev->type == DEVUI_EV_SESSION_OPEN && ev->session_kind == DEVUI_SESSION_API) {
        /* no machine listens to this board: the stream ends with the closed event, and a call gets 403 forbidden */
        (void)devui_session_close(ev->session, 4405);
    }
}

/* in app_main, after devui_start: */
devui_on_event(on_event, NULL);
```

On Arduino (ESP32 and ESP8266), the same with `DevUI.sessionClose`:

```cpp
void onEvent(const devui_event_t *ev, void *ctx)
{
    if (ev->type == DEVUI_EV_SESSION_OPEN && ev->session_kind == DEVUI_SESSION_API) {
        DevUI.sessionClose(ev->session, 4405); // the stream ends with the closed event
    }
}

// in setup(), after DevUI.begin:
DevUI.onEvent(onEvent);
```

In Rust, with `devui::session_close`:

```rust
devui::on_event(Some(Box::new(|ev: &devui::Event<'_>| {
    if let devui::Event::SessionOpen { session, kind: devui::SessionKind::Api, .. } = ev {
        let _ = devui::session_close(*session, 4405); // the stream ends with the closed event
    }
})));
```

Closing on opening refuses **every** API session, the calls included: the board does not tell the stream from the call by the
opening, only by what it receives (the call brings the request right after; the stream, nothing). To accept calls and refuse
only the stream, close the API session that stays open with no message at all. With reason 0, the session closes with no reason (the
cloud reads 1000): the stream ends with no event, as in a closing by the cloud, and the call gets `503` `offline`.

## Named actions

For the board that speaks JSON, with no schema. A new project uses the [actions of the schema](#calling-an-action), and needs nothing of this section.

The firmware's developer declares the **actions** the board understands (name, description, minimum
role and the model payload), and whoever calls through the API asks for the action by its name, without knowing the firmware's JSON:
`POST /v1/devices/{id}/actions/acionar` instead of building `{"acao":"pulso","nonce":"..."}`. The cloud still does not
interpret the answer: it only builds the payload from the model and delivers it as a message.

### Declaring: `acoes.json`

This file keeps its names in Portuguese. Only the API's answer changed to English.

The actions live in the **bundle's manifest**, in the field `acoes`, and the developer writes them in a file `acoes.json`
**beside** the `web/` folder (never inside it: what is in `web/` goes to the browser):

| Project | File |
|---|---|
| ESP-IDF (`devui_add_bundle(web)` in `main/`) | `main/acoes.json` |
| Arduino (`devui pack web/` in the sketch) | `acoes.json` in the sketch's folder |
| Elsewhere | `devui pack web/ --acoes <file>` (and `devui_add_bundle(web --acoes <file>)`) |

The gate, with the action `acionar` ("trigger") and an example one with a parameter:

```json
[
  {
    "nome": "acionar",
    "descricao": "Aciona o portão",
    "papel_minimo": "dono",
    "payload": {"acao": "pulso", "nonce": "{{nonce}}"}
  },
  {
    "nome": "abrir-por",
    "descricao": "Abre e fecha sozinho depois de um tempo",
    "papel_minimo": "dono",
    "payload": {"acao": "abrir", "segundos": "{{p:segundos}}", "nonce": "{{nonce}}"},
    "params": {"segundos": {"tipo": "inteiro", "min": 5, "max": 120}}
  }
]
```

| Field | Rule |
|---|---|
| `nome` | the name: `[a-z0-9-]`, 1 to 32 characters, unique in the file; it goes in the URL |
| `descricao` | the description: 1 to 120 characters, with no control character (nor a line break) |
| `papel_minimo` | the minimum role: `dono` (owner), `operador` (operator) or `leitor` (reader). The key needs an equal or higher role (a reader's only reaches the board if the firmware takes data from readers, `DEVUI_OPT_READER_DATA`; otherwise, `403` `forbidden`) |
| `payload` | the JSON the board receives, with the markers below |
| `params` | optional: `{"<name>": {"tipo": ...}}`, the name in `[a-z0-9_-]` of 1 to 32 characters |

The markers of `payload`, always as the **whole value** of a field (or of an item of a list), never inside a
text nor in the name of a field:

- `"{{nonce}}"` becomes 16 hexadecimal digits drawn by the cloud at each call, or the `nonce` the caller
  sent in the body (below);
- `"{{p:<name>}}"` becomes the parameter `<name>` the caller sent, with its type (`"{{p:segundos}}"` becomes `30`, without
  quotes; never `"abrir {{p:segundos}}"`).

The types of a parameter:

| `tipo` | Options | Becomes |
|---|---|---|
| `texto` | `max_len` from 1 to 64 (default 64) | a JSON text |
| `inteiro` | `min` and `max` (default: the 64-bit integer) | a whole number |
| `booleano` | none | `true` or `false` |

And the limits: at most **32 actions**; the whole manifest, with the actions, fits in **8 KB**; each final payload fits
in **4 KB** in the worst case of the parameters (the longest
text, each character escaped, and the longest integer of the range); every declared parameter shows up in the payload; the
payload has no number with decimals (use an integer or a text) nor a field called `container_sha256` (the firmware
checks the manifest by that name), and nests at most 124 levels of lists and objects (what the cloud reads of the manifest).

### Packing and publishing

`devui pack` and `devui publish` read `acoes.json` by themselves and validate it **before** writing or sending anything:
a mistake stops everything with exit code 2, pointing at the action and the field.

```
devui pack: acoes.json[1] ("abrir-por").params.segundos.min: min acima de max
devui pack: acoes.json[0] ("acionar").payload.acao: {{nonce}} e {{p:<nome>}} valem só como o valor inteiro do campo, nunca dentro de um texto (concatenação): 'pulso {{nonce}}'
devui pack: acoes.json: linha 4, coluna 5: JSON inválido (Expecting ',' delimiter)
```

The actions reach the cloud **only through the publication** (`devui publish`, which sends the manifest in the `Devui-Manifest` header,
signed or not). The board never sends the manifest (the `HELLO` brings only its hash): a firmware that was only flashed, with its
bundle and without `devui publish`, **has no actions**, even with `acoes.json` embedded. The cloud serves each
device the actions of the publication of the bundle it serves it: the publication in force on the product, or the signed
publication of that bundle when it is the one the device announces. Packing the firmware with the same `acoes.json`,
`--product` equal to the product's `project_key` and the same `--version` of the publication leaves the embedded manifest equal,
byte by byte, to the published one. The signature (`--sign-key`) covers the actions, as it covers the rest of the manifest. The cloud checks
the list again on receiving the publication (a mistake is the `422 invalid_manifest`, which `devui publish` shows as
"manifesto recusado", "manifest refused", with the action and the field), and the answer lists the names it kept; `devui publish` checks
that list and exits with an error if the cloud published without keeping the actions (a cloud from before them).

Without `acoes.json`, the manifest stays as before, byte by byte, and the device has no actions.

The actions belong to the device's **product**. A board paired without a `project_key` has no product and, because of that, has no
actions; the owner ties it to a product (theirs, or of an organization in which they publish) on the device's page, under
"This device's product", without pairing again: it reconnects and starts offering the actions of that product's publication,
and the access keys stay valid.

### Listing and calling

`GET /v1/devices/{device_id}/actions`, with any scope, lists the device's actions (all of them, whatever the
key's role), without opening a session on the board; the model payload never shows:

```
curl -sS "https://api.thingface.com/v1/devices/<id>/actions" -H "Authorization: Bearer $TF_KEY"
```

```json
[{"name":"acionar","label":"Aciona o portão","role":"owner","params":{}},
 {"name":"abrir-por","label":"Abre e fecha sozinho depois de um tempo","role":"owner",
  "params":{"segundos":{"type":"integer","min":5,"max":120}}}]
```

| In `acoes.json` | In the answer |
|---|---|
| `nome`, `descricao`, `papel_minimo` | `name`, `label`, `role` |
| `dono`, `operador`, `leitor` | `owner`, `operator`, `reader` |
| `tipo`: `texto`, `inteiro`, `booleano` | `type`: `text`, `integer`, `bool` |

`params` comes as `{}` on an action with no parameters, and `min`, `max` and `max_len` only show when declared. `max_len` counts characters. With no
actions, the list is `[]`.

`POST /v1/devices/{device_id}/actions/{name}`, with the `send` scope, calls one; the body is optional and takes the
parameters and, if you want, the `nonce` (16 hexadecimal digits) that goes in the place of `{{nonce}}`:

```
curl -sS -X POST "https://api.thingface.com/v1/devices/<id>/actions/acionar" \
     -H "Authorization: Bearer $TF_KEY"

curl -sS -X POST "https://api.thingface.com/v1/devices/<id>/actions/abrir-por?timeout_ms=8000" \
     -H "Authorization: Bearer $TF_KEY" -H "Content-Type: application/json" \
     -d '{"params":{"segundos":30},"nonce":"9f2c4be07a1d3355"}'
```

The call has the same `?wait=` and `?timeout_ms=` and the same answers as [Sending a message](#sending-a-message):
the board gets the built payload as a text message with `DEVUI_REQUEST`, in an API session with the key's
role, and its answer is the body of the `200`. Besides the codes of that section:

| Answer | When |
|---|---|
| `404` `unknown_action` | the publication of the bundle the cloud serves the device does not have that action (or has no actions, or the bundle was not published by the CLI) |
| `403` `role` | the key's role is below the action's `papel_minimo` |
| `400` `invalid_param` | a parameter is missing (all of them are required), is one too many, has the wrong type (`"30"` is not an integer) or is out of the range; the body's `field` says which: `"field":"segundos"`, or `"field":"nonce"` for a `nonce` that is not 16 hexadecimal digits |
| `400` `invalid_request` | the body is neither empty nor an object with only `params` (an object) and `nonce` |
| `413` `too_large` | the built payload went over 4 KB |

With no `nonce` in the body, the cloud draws a new one at each call, and a repetition after a `424` (or after a `504` of the
edge) reaches the board as a new order. For the firmware to recognize the repetition, draw the `nonce` yourself (16 hexadecimal
digits) and send it in the body; after a `424`, repeat with **the same** `nonce`, as in
[The `nonce` against repetition](#the-nonce-against-repetition).

## Webhooks: the cloud calls your server

The event stream asks for an open connection. For a server that does not want to stay connected, the owner registers a
**webhook** on the device's page, under "Webhooks": the cloud makes a `POST` to a URL of theirs at each **state** the board
publishes and at each change of **presence**. It needs no access key.

- **Registering:** only the owner, up to **3 per device**. The URL is `https://` on port 443, with no user or password, and the
  host has to resolve only to public addresses (the cloud does not call your internal network, nor `localhost`, nor the
  metadata addresses of the clouds). The **secret** `whsec_...` shows **only once**, on creation; keep it like the
  access key (a vault of secrets, never in git). Adding a webhook asks for the same **second factor** as
  creating the access key (the page asks for the confirmation when it is missing); removing does not, like revoking a key. The owners get an e-mail at each webhook
  created. The webhook dies with the unlinking, the transfer or the device's new epoch.
- **What triggers it:**
  - the state: on a board with a schema, each whole state it sends. With no open page, it comes after a `PATCH` or an action of the API, but
    [not when the program itself changes a value](#new-state-with-no-open-page), unless there is `"screen": {"idle": ...}` in the schema. On one with no schema, each message
    **by broadcast with `DEVUI_STATE`** (`devui_send(DEVUI_ALL,
    DEVUI_TEXT | DEVUI_STATE, ...)`, the same one that becomes the last state). A broadcast without `DEVUI_STATE` does not go to the
    webhook;
  - the presence: the board came in or dropped;
  - the actions the board calls on the screens, only if you tick "Send the actions from the board too" on creating it. The option shows when the
    registered [schema](esquema.md) has some action for the screens;
  - the history, only if you tick "Send the history measurements too" on creating it: the measurements the cloud has just stored, on a
    board whose [schema](esquema.md#the-history) has history.
- **To change what a webhook gets,** delete it and create another: the options are only chosen on creation, and the new secret is another one.
- **The session on the board:** as the board only sends the state to whoever is open, while there is a webhook and the board is
  online the cloud keeps **one API session** open on it (`ev->session_kind == DEVUI_SESSION_API`, reader's role),
  like the event stream's: it takes a place, **never drops a person's tab** (with the places full, the cloud
  tries again a few seconds later) and is reopened when the board comes back. One session per device, whatever
  the number of webhooks. The firmware that refuses it (`devui_session_close`) goes without the state in the webhooks; the
  presence goes on.
- **Test:** the page's "Test" button sends a `test` event right away and shows the result.
- **The last deliveries:** the page shows the last 20 of each webhook: time, type, HTTP code (or what failed: the name was not found, the
  connection, the TLS, the time limit, an address that is not public or an invalid answer) and how long it took. The body is not kept.

### What arrives

```
POST /your/path HTTP/1.1
Content-Type: application/json
User-Agent: ThingFace-Webhook/1
ThingFace-Signature: t=1793440323,v1=5b0c...e1

{"type":"state","device_id":"<id>","at":"2026-12-29T14:02:11.512Z","contract":{"hash":"…","name":"home","version":1},
 "text":"{\"temperature\":21.5,\"lamp\":{\"brightness\":125},\"gate\":{\"opened\":false}}"}
```

| `type` | Fields | When |
|---|---|---|
| `state`, with a schema | `text` (the state, in JSON with the names of the schema) and `contract`. In a binary webhook, `base64` in the place of `text` | each state the board sends |
| `state`, with no schema | `text` (the state with `DEVUI_TEXT`, in valid UTF-8) or `base64` (the bytes) | each broadcast with `DEVUI_STATE` |
| `presence` | `online` (`true`/`false`) | the board came in or dropped; `at` is when |
| `action` | `action` (the name), `params` and `contract` | the board called an action on the screens; only in a webhook that asked for them |
| `history` | `series` and `contract` | the cloud stored new measurements; only in a webhook that asked for them |
| `contract` | `error` (`unknown_schema`) and `contract` | the product does not have the board's schema: the states in JSON and the actions do not arrive until it is registered. Here `contract` brings only the `version` |
| `test` | (none) | the page's "Test" button |

All of them carry `type`, `device_id` and `at` (ISO 8601, UTC). `contract` says which schema it is: the version, the name and the hash. An action arrives like this:

```json
{"type":"action","device_id":"<id>","at":"2026-12-29T14:02:11.512Z","action":"gate.open","params":{"time":5},
 "contract":{"hash":"…","name":"home","version":1}}
```

Answer with any `2xx` soon (in less than 5 s) and process afterwards.

### The history's measurements

```json
{"type":"history","device_id":"<id>","at":"2026-12-28T20:12:24Z",
 "contract":{"version":2,"name":"thermostat","hash":"…"},
 "series":[{"series":1683126819,"first":7,"version":2,
            "t":[1798488623324,1798488683324],"n":[7,8],
            "v":{"temperature":[27.5,27.75],"cool.relay":[false,false]}}]}
```

The list `series` has the same form as the history's query, so that your program uses a single reader: at position `k` of `t`, of `n` and of each field of `v`
is the same measurement. `t` is the time in UTC milliseconds, or `null` if the board did not know the time yet. It always goes in JSON, also in a
binary webhook.

- **They arrive in packets**, when the board sends them: at each `send` of the schema, and all at once after some time with no network.
- **A measurement may come again.** Ignore the one with the same `series` and the same `n`.
- **A jump in `n` is a measurement your server did not get**, or that the board lost. To fetch the missing ones, make the `history` query of the
  database with a key that has `db:read`. `series` changes at each start of the board, and `n` starts again from 1.

### The rules of the delivery

- **At most once, with no repetition.** An error of your server (`500`), a time limit or a network drop do not
  make the cloud try again: the event is lost. For the current state after a failure, read `/state` with
  a key of the `state` scope.
- **5 s** for everything (DNS, connection, TLS, answer).
- **A redirect is not followed:** a `301`/`302` is recorded as the answer, and nothing else is called.
- **60 deliveries a minute per device**, adding up its webhooks: above that, the delivery is discarded (and counted
  by the cloud). A firmware that publishes the state several times a second loses states in the webhook; publish the state
  when it changes. If some webhook asked for the actions, the states leave 10 of those 60 for them.
- **An action that was not delivered is lost.** What must not be lost should be a field of the state.
- **The order is not guaranteed** among webhooks; within one webhook, the deliveries go out one at a time. Use `at`.

### Checking the signature

`ThingFace-Signature` is `t=<seconds since 1970>,v1=<hex>`, with `v1` = HMAC-SHA256 with **the secret's whole text**
(`whsec_...`, in UTF-8) as the key, over `t`, a dot and the **exact body** that arrived (the bytes, before any
parsing of the JSON). Check it before believing the body:

1. take `t` and `v1` from the header;
2. refuse a `t` more than 5 minutes away from your clock (a `POST` captured and sent again later stays out);
3. compute the HMAC and compare it with `v1` in **constant time**.

Python:

```python
import hashlib, hmac, os, time

SECRET = os.environ["TF_WEBHOOK_SECRET"].encode()  # whsec_...

def valid_signature(header: str, body: bytes, tolerance_s: int = 300) -> bool:
    parts = dict(p.split("=", 1) for p in header.split(",") if "=" in p)
    try:
        t = int(parts["t"])
        v1 = parts["v1"]
    except (KeyError, ValueError):
        return False
    if abs(time.time() - t) > tolerance_s:
        return False
    expected = hmac.new(SECRET, f"{t}.".encode() + body, hashlib.sha256).hexdigest()
    return hmac.compare_digest(expected, v1)
```

Node.js (Express, with the raw body):

```js
const crypto = require("node:crypto");
const express = require("express");

const SECRET = process.env.TF_WEBHOOK_SECRET; // whsec_...

function validSignature(header, body, toleranceS = 300) {
  const parts = Object.fromEntries(
    (header || "").split(",").map((p) => p.split("=", 2)).filter((p) => p.length === 2),
  );
  const t = Number.parseInt(parts.t, 10);
  if (!Number.isFinite(t) || !parts.v1) return false;
  if (Math.abs(Date.now() / 1000 - t) > toleranceS) return false;
  const expected = crypto
    .createHmac("sha256", SECRET)
    .update(`${t}.`)
    .update(body)
    .digest("hex");
  const a = Buffer.from(expected);
  const b = Buffer.from(parts.v1);
  return a.length === b.length && crypto.timingSafeEqual(a, b);
}

const app = express();
app.post("/thingface", express.raw({ type: "application/json" }), (req, res) => {
  if (!validSignature(req.get("ThingFace-Signature"), req.body)) return res.sendStatus(401);
  res.sendStatus(204); // answer soon; process afterwards
  const event = JSON.parse(req.body);
  console.log(event.type, event.device_id, event.text ?? event.action ?? event.online);
});
app.listen(8080);
```

`express.raw` is what keeps the body's bytes: an `express.json()` before it has already turned the body into an object, and
the HMAC over the object written again does not match.

## The codes

```json
{"error":"refused","message":"the program of the board refused the request","refuse":"no_power","boot":2874113056,"nonce":"9f2c4be07a1d3355"}
```

Every refusal with a body has `error` and `message`:

| Key | What it is |
|---|---|
| `error` | the code. It is what your program decides by |
| `message` | the explanation, in English, for whoever reads the log. The text may change: do not decide by it |
| `field` | what was refused: the parameter, the field (`lamps[56].brightness` in an item of a list), the `nonce` or the `boot` |
| `reason` | why the **cloud** refused the `field` ([below](#why-a-value-was-refused)) |
| `refuse` | why the **board's program** refused: one of the words of the schema's `"refuse"` |
| `contract` | the board's schema: `{"hash":"…","name":"home","version":1}`, or only the `version` when the cloud does not know the rest |
| `retry_after_ms` | how long to wait before calling again. It also goes in the `Retry-After` header |
| `boot`, `nonce` | only on an action with `once` ([Repeating without doing it twice](#repeating-without-doing-it-twice)) |
| `erro`, `campo` | the old names, which still come in some refusals ([what changes](#what-changes-for-who-already-uses-it)) |

Only two come with no body: the `405`, of a method the route does not have, and the `404` of an address that cannot be read.

**Those of every call:**

| Answer | When |
|---|---|
| `400` `invalid_request` | the body is not the expected one, or `wait` or `timeout_ms` is wrong. On a board with a schema, also `format` and `actions`, which are ignored on the others |
| `401` `unauthenticated` | the key is missing, malformed, expired or revoked |
| `403` `ip` | the client's IP is outside the key's ranges |
| `403` `scope` | the key does not have the route's scope |
| `403` `forbidden` | the device or the account is blocked, the key is a reader's on a firmware that takes no data from readers (`DEVUI_OPT_READER_DATA`), or the firmware closed the call's session with 4405 |
| `404` `not_found` | the device does not exist **or** the key is not its own (the same answer, so as not to reveal ids) |
| `413` `too_large` | the body is too large: 64 KB on a route of the schema, 4 KB on the others. Or the built request goes over what the board takes: 4 KB, or 1 KB on the ESP8266 |
| `422` `no_api` | the product is in vault mode, or the board runs an SDK from before 26/10/2026, which does not serve the API |
| `424` `no_reply` | the board's answer did not arrive in time: the request **may have been run** |
| `429` `limit` | 60 calls a minute per key, or the device's quota; with `Retry-After` |
| `503` `offline` | the board has no connection |
| `503` `busy` | the board has all its sessions in use, is still serving another request or ran out of memory for this one; with `Retry-After`. Nothing was run: you may repeat. The call never drops a person's tab |
| `503` `unavailable` | the cloud could not serve it now |

**Those of the actions and of the change of state.** In these, nothing was run, except where the table says so:

| Answer | When |
|---|---|
| `400` `invalid_param` | a parameter, the `nonce` or the `boot`; `field` says which |
| `400` `invalid_field` | a field of the change; `field` says which |
| `403` `role` | the key's role is lower than the one asked for; on a change, `field` says where |
| `403` `people_only` | the schema only takes people (`"from": ["people"]`); on a change, `field` says where |
| `404` `unknown_action` | there is no such action, or it only goes from the board to the screens |
| `409` `refused` | the board's program refused; `refuse` says the reason, if it gave one. If the action answers later (`p.later`), only the program knows whether it did a part |
| `409` `schema_mismatch` | the board has just been flashed with another schema, and `contract` says which. The `message` says whether calling again is enough |
| `409` `pending`, `restarted` | only with `once`: the first call **may have been run** ([Repeating without doing it twice](#repeating-without-doing-it-twice)) |
| `422` `no_schema` | `PATCH` or `/schema` on a board with no schema |
| `422` `no_handler` | this action's function is missing in the board's program |
| `424` `expired` | the board's program stood still beyond the time limit, and the board discarded the request |

**Those of who reads and listens:**

| Answer | When |
|---|---|
| `404` `no_state` | `/state`: the product does not keep the last state, or there is none kept yet |
| `409` `already_open` | `/events`: the key already has an open stream |

**Those of the schema,** on any route that needs it:

| Answer | When |
|---|---|
| `422` `unknown_schema` | the product does not have the schema that is on the board registered, or the device has no product. `contract` says which schema it is; on `/state`, the `Bw-Contract-*` headers do |
| `503` `schemas_off` | the use of schemas is off in the cloud right now. There is nothing to fix on the board or on the product |

### Why a value was refused

`reason` comes in `invalid_param` and in `invalid_field`, when the cloud is the one refusing, on a board with a schema:

| `reason` | What it means |
|---|---|
| `unknown` | it does not exist in the schema |
| `read_only` | the field has no `"set"` |
| `missing` | the value is missing, or `null` came where it may not |
| `bad_type` | it is not of the type |
| `out_of_range` | out of the range, of the size or of the list of options |
| `empty` | nothing was asked for |
| `repeated` | the same key came twice |

### May I repeat?

| What came | Repeating by itself |
|---|---|
| `503`, `429` | yes, after the `Retry-After`, if it came: nothing was run. **The exception is `/messages` and the actions of `acoes.json`:** an `offline` of theirs may come after the delivery, and the `message` says so |
| `424` `no_reply` | only on an action with `once`, with the same `nonce` and the `boot`; on a change of state, too, because it gives the same result |
| `424` `expired` | yes, but the board's program is hanging: look at its `loop` |
| `409` `pending` | yes, in a while, with the same `nonce` and the `boot` |
| `409` `restarted` | no: look at the state first |
| `409` `schema_mismatch` | only if the `message` says to call again |
| the other `4xx` | no: fix the request first |

The cloud checks in this order and stops at the first refusal: the key (`401`, `404`, and `403` `forbidden` with the device blocked), the IP ranges, the scope,
the limit of 60 a minute and only then the device.

The API never answers `504`. A `504` that still arrives comes from the edge (the proxy between you and the cloud gave up waiting), and its body is not the JSON
above: treat it like the `424` `no_reply`, because the request **may have been run**.

## The `nonce` against repetition

This is for `/messages` and the actions of `acoes.json`. On a board with a schema, the action's `once` does this work for you
([Repeating without doing it twice](#repeating-without-doing-it-twice)).

The cloud **does not deduplicate** (it delivers at most once): repeating is a decision of whoever calls. And a `424` (or
a `504` of the edge) does not say that nothing happened: the board may have run it and the answer not have arrived in time. That is
why the payload carries a random `nonce`, and the called firmware keeps the last ones it ran:

- the caller draws a new `nonce` for each new order;
- after a `424`, a `504` or a network drop with the request already sent, it repeats with **the same** `nonce`;
- the firmware that sees again a `nonce` it already ran does not run it once more and answers that it is a repetition (the gate
  answers `repetido`).

The example [`examples/api-chamada`](../examples/api-chamada/README.md) does exactly that, on ESP-IDF, with
`esp_http_client` and the IDF's certificate bundle, the key coming from `menuconfig`.

## What the called board sees

This section and the two after it are for whoever writes the firmware with `devui_on_message`. With the schema, the SDK takes care of this: who asked is in
`p.role` and `p.from`, the action that only consults carries `"reads": true`, and the one that takes no systems, `"from": ["people"]`.

Each call opens on the board a **session of the API kind**, which lasts one request:

1. `DEVUI_EV_SESSION_OPEN` with `ev->session_kind == DEVUI_SESSION_API` (2), the key's role in `ev->role` and, in
   `ev->user`, a pseudonym **of the key**, which never matches a person's;
2. the message reaches `devui_on_message` with `DEVUI_REQUEST`, like a request of the page;
3. the firmware answers with `devui_reply`, and the answer becomes the body of the `200`; if it only read, with `devui_reply_read_only`
   ([The read-only answer](#the-read-only-answer));
4. the session closes (`DEVUI_EV_SESSION_CLOSE`). What the board sends by broadcast while it is open does not go
   to the caller.

`devui_session_info(session, &info)` says the same at any moment: `info.kind` is `DEVUI_SESSION_BROWSER` (0, a person's
tab) or `DEVUI_SESSION_API` (2). In the Arduino shell, the same fields: `ev->session_kind` in `DevUI.onEvent`
and `info.kind` in `DevUI.sessionInfo` (ESP32 and ESP8266). Both are additions to the v1 API (fields at the end of the structs). In the
Rust binding, the field `kind: SessionKind` (`Browser`, `Api` or `Other(u8)`) of `Event::SessionOpen` and of
`SessionInfo`; that is a new field in types that already existed (a decision of 26/10), and whoever takes one of them apart
without `..` has to add it ([What changed](changelog.md)).

The API's session takes one of the board's sessions while it lasts (4 on the ESP8266 and on the boards without PSRAM). The event
stream opens the same session of kind 2, long and with no messages
([What the firmware does for the stream](#what-the-firmware-does-for-the-stream)).

## The read-only answer

Each message or action through the API, and each call of another board, becomes a record in the device's events, on its
page in the portal: that is where the owner sees who did what, and when. A request that only asks ("is the gate open?"),
repeated every minute, fills that list and hides the commands.

Since SDK 1.31.0, the board that answers can say it only read. Replace `devui_reply` with `devui_reply_read_only`, with the
same arguments and the same errors, and the cloud does not record that call, neither on this board's page nor on that of the one that called:

```c
if (asks_the_state(m)) {
    (void)devui_reply_read_only(m, state, strlen(state)); /* only read: the call does not become a record */
} else {
    trigger(m);
    (void)devui_reply(m, ok, sizeof ok - 1); /* it acted: the owner sees the call in the events */
}
```

On Arduino, `DevUI.replyReadOnly(m, ...)`; in Rust, `m.reply_read_only(...)` or `devui::reply_read_only(&request, ...)`.

- **Never mark the answer of a request that did something**, even if only in part: the command would vanish from the events, and
  the owner would not know who gave it. When in doubt, use `devui_reply`.
- **The one that says it is the board that answers**, never the caller: a request cannot hide itself.
- The caller gets the same answer, without seeing the mark. The call counts in the same limits.
- A call with no answer (`424`, `DEVUI_CALL_NO_REPLY`) is always recorded: the board may have acted. One that does not wait for the
  answer (`wait=delivered` or `wait=accepted`) too, because the mark comes in the answer.
- Equal failures in a row in which the board did not get the request (off the air, busy, at the limit) add up in a single record,
  with how many there were and the time of the last one.
- In the answer to a person's tab, in local mode and in vault mode, the mark changes nothing.
- To know only the presence, the last state or the list of actions, the API has the `GET`s above, which do not become a record.

## The firmware that wants no machine calls

The new SDK **always serves the API** (a decision of 26/10): it announces in the `HELLO` that it does (bit 2 of `OPTIONS`),
with no option of the firmware's. The key only exists if the owner creates it; even so, the firmware that should not obey a
machine refuses by the **kind of the session**, answering an error of its own and running nothing:

```c
static void on_msg(const devui_msg_t *m, void *ctx)
{
    devui_session_info_t info;
    (void)ctx;
    /* only a person's tab goes through: the API, a kind a future SDK brings and a session already closed do not */
    if (devui_session_info(m->session, &info) != ESP_OK || info.kind != DEVUI_SESSION_BROWSER) {
        if ((m->flags & DEVUI_REQUEST) != 0) {
            static const char no[] = "{\"error\":\"no_api\"}";
            (void)devui_reply(m, no, sizeof no - 1); /* the caller gets 200 with this body */
        }
        return; /* a machine's call triggers nothing here */
    }
    /* ... a person's tab: the usual handling ... */
}
```

On Arduino, the same with `DevUI.sessionInfo(m->session, &info)` and `DevUI.reply(m, ...)`.

In Rust, with `devui::session_info` and `SessionKind`:

```rust
devui::on_message(Some(Box::new(|m: &devui::Message<'_>| {
    // only a person's tab goes through: the API, a kind a future SDK brings and a session already closed do not
    let person = matches!(devui::session_info(m.session()), Ok(i) if i.kind == devui::SessionKind::Browser);
    if !person {
        if m.is_request() {
            let _ = m.reply(br#"{"error":"no_api"}"#); // the caller gets 200 with this body
        }
        return; // a machine's call triggers nothing here
    }
    // ... a person's tab: the usual handling ...
})));
```

Check the kind **inside the callback**, while the session is open, and refuse when it cannot be known: the API's
session closes right after the delivery with `wait=delivered` or `accepted`, and at the end of the time limit; a firmware that keeps the
message in a queue and only asks the kind later gets `ESP_ERR_NOT_FOUND`, and may not treat that as a person's
tab. Whoever processes outside the callback keeps `info.kind` together with the message.

Always answer the refused request: with no answer, the caller gets `424` `no_reply`, which means "may have been run".
To take the API only from some keys, check the role too (`info.role`, 1 owner, 2 operator, 3 reader): the gate
takes the call only with an owner's role, as on the page.

## Linking one device to another

Since 27/10, a board calls another **through its own connection to the cloud**, with no second TLS connection and no access key
in the firmware. It is the way of the ESP8266, which cannot hold two TLS connections, and the simplest one for any board
that already talks to the cloud: one board presses another's gate with one line.

### The link

An [action of the schema](#calling-an-action) of the other board cannot be called this way yet: what you send reaches its `devui_on_message`, as before.

The owner links the two boards in the portal, on the page of the board **that calls**, under "Link to another device": they choose the
called device, a **nickname** (`portao`; 1 to 32 characters, only `a`–`z`, `0`–`9` and `-`, unique on that board)
and the **role** the call arrives with (owner, operator or reader; never above the role of whoever links on the called
device). With the same owner, it links directly. Between accounts, the owner of the called device makes a single-use code
(8 characters, valid for 24 h), and the owner of the board that calls redeems it on that board's page, choosing the nickname.

The link dies with the unlinking, the transfer or the new epoch of either board, and when either of the
two owners revokes it in the portal. At most 20 links leave a board and 20 arrive at one.

### Calling

The firmware only knows the nickname:

```c
static void on_result(const devui_call_result_t *r, void *ctx)
{
    (void)ctx;
    /* on the SDK's task: short, no blocking; r and r->data are only good in here */
    if (r->status == DEVUI_CALL_OK) {
        printf("the gate answered: %.*s\n", (int)r->len, (const char *)r->data);
    } else if (r->status == DEVUI_CALL_NO_REPLY) {
        printf("no answer: the gate MAY have opened; repeat with the same nonce\n");
    } else {
        printf("it did not go: %u\n", r->status);
    }
}

static const char open_it[] = "{\"acao\":\"pulso\",\"nonce\":\"9f2c4be07a1d3355\"}";
esp_err_t e = devui_call("portao", open_it, sizeof open_it - 1, 0 /* 10 s */, on_result, NULL);
```

`devui_call` is asynchronous: it returns `ESP_OK` when the call entered the SDK's queue, and the callback comes **once**, on the
SDK's task, with what came back. The payload reaches the called board as a request (`DEVUI_REQUEST`), in bytes (without
`DEVUI_TEXT`); its answer (`devui_reply`) comes back in `r->data`, with `r->text` when it answered as text. The
time limit (`timeout_ms`) goes from 1 to 10,000 ms; 0, or above, is 10 s. Up to 4 calls wait for an answer at the same time, and
the payload goes up to 4 KB (on the ESP8266, up to what fits the SDK's queue).

On Arduino (ESP32 and ESP8266), `DevUI.call("portao", open_it, sizeof open_it - 1, on_result)`, with the context and the time limit
optional; on the ESP8266 the callback comes in `loop()`, like the others. In Rust, `devui::call("portao", open_it, 0,
Box::new(|r| ...))`, with `r.status` a `CallStatus`. The examples [`examples/chamar-outro`](../examples/chamar-outro/README.md)
(ESP-IDF) and `arduino/examples/ChamarOutro` do the whole cycle: they call on the button, repeat the `nonce` when they should and
serve the calls of the other boards.

| `status` | Means | What to do |
|---|---|---|
| `DEVUI_CALL_OK` | the other board answered: `data`, `len`, `text` | — |
| `DEVUI_CALL_NO_REPLY` | the time went by with no answer (or the connection dropped after the call left); the other board **may have done it** | repeat, if it is the case, with **the same** `nonce` |
| `DEVUI_CALL_NOT_SENT` | this board's connection dropped (or the SDK stopped) before the call left: nothing was done | you may repeat |
| `DEVUI_CALL_OFFLINE` | the other board is not connected, or dropped during the call; if it dropped after the call reached it, it **may have done it** | repeat, if it is the case, with **the same** `nonce` |
| `DEVUI_CALL_NOT_LINKED` | there is no link with that nickname on this board (or it is in the limbo) | the owner links it in the portal |
| `DEVUI_CALL_FORBIDDEN` | a block, a reader's role on a device that does not take it, or the firmware over there closed the session with 4405 | — |
| `DEVUI_CALL_LIMIT` | 2 calls a second and 60 a minute per link, 4 at once, or the quota of one of the boards; `retry_after_ms` says the wait | wait |
| `DEVUI_CALL_UNSUPPORTED` | the other board runs an SDK from before 27/10/2026 | flash a new SDK on it |
| `DEVUI_CALL_BUSY` | the other board's sessions are full | — |
| `DEVUI_CALL_TOO_LARGE` | the call went over what the other board takes, or the answer over what this one takes | — |
| `DEVUI_CALL_ERROR` | a result this version does not know (`result`) or the cloud refused the frame (`error_code`) | record it |

The cloud **repeats** no call: the `nonce` in the payload is the defense, as in the API
([The `nonce` against repetition](#the-nonce-against-repetition)).

What `devui_call` refuses right away, without calling the callback: `ESP_ERR_INVALID_ARG` (a nickname out of the rule),
`ESP_ERR_INVALID_SIZE` (above 4 KB or the SDK's queue), `ESP_ERR_INVALID_STATE` (stopped or offline), `ESP_ERR_NO_MEM`
(4 calls waiting, or the SDK's queue full: wait for a callback or `DEVUI_EV_TX_READY`) and `DEVUI_ERR_OVER_QUOTA`.

### What the called board sees in a link

As in the API, each call opens on the called board a session that lasts one request, now of the **device** kind:

1. `DEVUI_EV_SESSION_OPEN` with `ev->session_kind == DEVUI_SESSION_DEVICE` (3), the link's role in `ev->role` and, in
   `ev->user`, a pseudonym **of the link**, which never matches a person's nor a key's;
2. the message reaches `devui_on_message` with `DEVUI_REQUEST`;
3. the firmware answers with `devui_reply`, and the answer goes back to the callback of the board that called; if it only read, with
   `devui_reply_read_only` ([The read-only answer](#the-read-only-answer));
4. the session closes. What the called board sends by broadcast while it is open goes to the tabs, not to the call.

The new SDK **always** serves another device's session (bit 3 of `OPTIONS` in the `HELLO`, like the API). The firmware that
only obeys people refuses by the kind, as in
[The firmware that wants no machine calls](#the-firmware-that-wants-no-machine-calls): the example
there, which only lets `DEVUI_SESSION_BROWSER` through, already refuses kind 3 too. To take the other board and
refuse the API, change the condition to `info.kind != DEVUI_SESSION_BROWSER && info.kind != DEVUI_SESSION_DEVICE`. To
refuse without answering, close the session with 4405 (`devui_session_close`): the caller gets `DEVUI_CALL_FORBIDDEN`.

On Arduino, the same fields; in Rust, `SessionKind::Device`.

## What changes for who already uses it

**The routes, the headers and the access key do not change.** What changes are the names inside the JSON the cloud answers.

### The errors: both names come, for now

The refusals that already existed bring the new name and the old one, side by side, and the old value is the usual one. Nothing stops working on the day of the switch:

```json
{"error":"invalid_param","message":"…","field":"segundos","erro":"parametro","campo":"segundos"}
```

**Start reading `error` and `field`.** The old names will go away in the future. A code that was born with the schema already comes only with the
new name.

| Before | Now |
|---|---|
| the key `erro` | `error` |
| the key `campo` | `field` |
| `invalido` | `invalid_request` |
| `parametro` | `invalid_param` |
| `nao_autenticado` | `unauthenticated` |
| `proibido` | `forbidden` |
| `escopo` | `scope` |
| `ip` | `ip` |
| `papel` | `role` |
| `nao_encontrado` | `not_found` |
| `sem_estado` | `no_state` |
| `acao_inexistente` | `unknown_action` |
| `ja_aberto` | `already_open` |
| `grande_demais` | `too_large` |
| `firmware_sem_api` | `no_api` |
| `contrato_desconhecido` | `unknown_schema` |
| `sem_resposta` | `no_reply` |
| `limite` | `limit` |
| `offline` | `offline` |
| `ocupado` | `busy` |
| `indisponivel` | `unavailable` |

### The list of actions and the webhooks: they switch at once

Here the old name no longer comes. If your program reads one of these, adjust it:

| Where | Before | Now |
|---|---|---|
| `GET …/actions` | `nome`, `descricao`, `papel_minimo` | `name`, `label`, `role` |
| | `dono`, `operador`, `leitor` | `owner`, `operator`, `reader` |
| | `tipo`: `texto`, `inteiro`, `booleano` | `type`: `text`, `integer`, `bool` |
| the webhook's body | `tipo`, `em`, `erro` | `type`, `at`, `error` |
| | `estado`, `presenca`, `historico`, `contrato`, `teste` | `state`, `presence`, `history`, `contract`, `test` |

The `acoes.json` you write beside the page does not change: it stays in Portuguese. The signature of the webhooks does not change either.

### When your board moves to the schema

Updating the cloud changes nothing on the boards in use. The switch is of each board, on the day it gets the firmware with the schema:

| | With JSON | With the schema |
|---|---|---|
| Commanding | `POST …/messages`, or the actions of `acoes.json` | `POST …/actions/gate.open` and `PATCH …/state` |
| The answer of an action | the body the firmware sent | `{"ok":true}`, with the `returns` |
| A refusal of the program | a `200` with the error the firmware wrote | `409` `refused`, with the reason in `refuse` |
| Reading and hearing the state | the JSON the board sends | the JSON with the names of the schema, plus the `contract` in the events and in the webhooks |

## Compatibility

- A board with an SDK from before 26/10/2026: it refuses the session of the API kind (`SESSION_CLOSE` 4400), so the cloud does not even open it;
  the caller gets `422` `no_api`. Flashing the new SDK is enough.
- Session kind 1 (the tunnel, reserved) and any unknown kind are still refused with 4400.
- A called board with an SDK from before 27/10/2026: it does not announce bit 3 of `OPTIONS`, the cloud does not open the session of
  the device kind on it, and the caller gets `DEVUI_CALL_UNSUPPORTED`. A calling board with the new SDK and a cloud from before
  27/10/2026: the cloud ignores the call, and the callback comes with `DEVUI_CALL_NO_REPLY` after the time limit.
- `devui_reply_read_only` on a cloud that does not know it, and a board with an SDK from before 1.31.0: the call is recorded, as
  before.
- On the ESP8266, the `HELLO` grows by 7 bytes (`OPTIONS`, when the app turns no option on): with the "8266" profile, the longest
  host that fits with the other fields at their maximum drops from 48 to 41 characters. Since 30/10/2026 the `HELLO` also carries
  `KEY_STORE` (5 bytes, where the key lives; see the changelog), and that maximum drops to 36. The service's host has
  16.

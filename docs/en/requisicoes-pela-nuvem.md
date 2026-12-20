<!-- pt-BR: ce07995f2ce89f33 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# Requests through the cloud

The board asks the cloud for an HTTPS request to an address on the internet and gets the answer **over the connection
it already has**, without opening a TLS of its own. There is no second TLS context nor certificate bundle in the
firmware: the RAM a second TLS would take stays free, and on the ESP8266, where a second TLS does not even fit, the
feature works the same. The complete example is
[`BuscarPelaNuvem`](../arduino/examples/BuscarPelaNuvem/BuscarPelaNuvem.ino).

## Who decides where the board may ask

The list of destinations belongs to the **product**, never to the firmware: a board, even a tampered one, reaches
nothing off it. Each entry gives the exact host, the start of the path, the methods, the headers the board may send,
the answer's ceiling and the minimum interval between two requests of the same board to the same address. The list
that counts is the one of the product the board is **registered in, in the cloud** (what the device's page in the
console shows), never the one of the firmware's `project_key`: a board that came from another product asks with that
product's list until it is moved on that page. Two ways write the same list, with a version of its own:

- in the console: **Developer** > the product > the tab **Internet access through the cloud**;
- in the SDK's CLI, with the product's publication key:

  ```sh
  python tools/devui.py fetch push destinos.json --project-key pk_... --key-file ~/.devui-chave
  python tools/devui.py fetch get --project-key pk_... --key-file ~/.devui-chave > destinos.json
  ```

The file:

```json
[
  {
    "host": "outlook.office365.com",
    "path_prefix": "/owa/calendar/",
    "methods": ["GET"],
    "headers": ["Accept"],
    "max_bytes": 131072,
    "min_interval_s": 60,
    "tag_ignore": ["DTSTAMP:"]
  },
  {
    "host": "api.exemplo.com.br",
    "path_prefix": "/v1/",
    "methods": ["POST"],
    "headers": ["Authorization"],
    "content_type": "application/json",
    "max_bytes": 4096,
    "min_interval_s": 0
  }
]
```

The rules, the same in the cloud and in the CLI:

- up to **8** destinations per product;
- `host`: the exact name, with a dot, in lower case (an IDN goes in punycode); never an IP, a wildcard, `localhost` nor
  a ThingFace address (`thingface.com` and the ones below);
- `path_prefix` (optional): the path starts with it, like `/owa/calendar/`; no `.` nor `..` folder;
- `methods`: `GET` and/or `POST`; with `POST`, `content_type` is required;
- `headers` (optional): up to 4 names the board may send; never `Cookie`, `Host`, `Content-Type`, the connection
  ones nor the `CF-*` ones;
- `max_bytes`: from 1 to 262,144 (256 KB); 65,536 by default;
- `min_interval_s`: from 0 to 86,400; 60 by default.

The owner of each board sees, on the device's page, which addresses it may ask for.

## The board's API

```c
#include "devui.h"

static void on_fetch(const devui_fetch_event_t *e, void *ctx)
{
    if (e->kind == DEVUI_FETCH_HEAD) {
        /* the answer came: e->result, e->status, e->type, e->size, e->tag */
    } else if (e->kind == DEVUI_FETCH_DATA) {
        /* e->data, e->len, from e->offset, in order */
    } else {
        /* DEVUI_FETCH_END, once: e->result */
    }
}

devui_fetch_get("https://outlook.office365.com/owa/calendar/.../calendar.ics", tag, 131072, on_fetch, NULL);
```

On Arduino, `DevUI.fetchGet(url, cb, ctx, tag, max)` and `DevUI.fetch(&request, cb, ctx)` (the `POST`, with headers
and a body). The callback runs in the SDK's task (on the ESP8266, in `loop()`): keep it short, no slow `Serial`.

- **The events:** `DEVUI_FETCH_HEAD` when the answer comes, `DEVUI_FETCH_DATA` with the body in order, in pieces of up
  to a frame (about 1 KB), and `DEVUI_FETCH_END` **once**. With no answer (the connection dropped, nothing came in
  45 s), only the `END`, with `DEVUI_FETCH_UNAVAILABLE`. The SDK keeps no copy of the body: read it as it comes.
- **"Only if it changed":** pass in `tag` the tag of the last body the board read whole (the `e->tag` of the `HEAD`).
  If nothing changed, the answer is `DEVUI_FETCH_SAME`, with no body, even from a server that sends no `ETag`. The tag
  is the body's SHA-256; with `tag_ignore` in the list's entry, it is the SHA-256 of the body without the lines that
  start with those texts (and without their continuation lines). It is for an origin that stamps the time on every
  answer, like the `DTSTAMP` of an Outlook ICS: without it, "same" would never come. The body the board gets is always
  the whole one.
- **The results:** `DEVUI_FETCH_OK` (the origin answered; the HTTP status in `e->status`, 4xx and 5xx too),
  `DEVUI_FETCH_SAME`, `DEVUI_FETCH_INVALID` (off the list's entry), `DEVUI_FETCH_FORBIDDEN` (off the list, no owner,
  or turned off), `DEVUI_FETCH_QUOTA` (the month's allowance), `DEVUI_FETCH_LIMIT` (a ceiling: wait
  `e->retry_after_ms`), `DEVUI_FETCH_UNAVAILABLE` (the origin out or slow, the cloud's egress out) and
  `DEVUI_FETCH_TOO_LARGE`.
- **The `POST`:** a body of up to 4,096 B (what the SDK's send queue holds: about 4 KB on the ESP32, under 1 KB on the
  ESP8266). The cloud never repeats a `POST` nor follows its redirect: a 3xx comes back to the board, with the
  `Location`.

## The limits

| Ceiling | Value |
|---|---|
| In flight per board | 2 |
| Requests per board | a burst of 5, 10 a minute (announced by the cloud on the connection) |
| Minimum interval per board and address | the entry's `min_interval_s` |
| Per product, the whole fleet | 20 a second |
| Per destination host, all accounts | 50 a second and 5 MB/s |
| Answer | the entry's `max_bytes` (up to 256 KB) |
| URL | up to 1,024 B; 4 headers of up to 512 B |
| The origin's time | 5 s to the headers, 10 s with no data, 20 s in all |

The bytes count in the **month's allowance**, both ways: the request and the answer, the "same" and the refusals too.
A piece of the body the cloud sends again, because the board lost it, does not count twice.

Two consequences that show in the firmware:

- **A request that dropped halfway counts in the minimum interval.** The cloud marks the interval when the request
  goes to the origin; if the connection drops in the middle of the body, the next request to the same address, within
  `min_interval_s`, comes back `DEVUI_FETCH_LIMIT`, with the `retry_after_ms` of what is left. Wait that long before
  asking again.
- **Before the board is online, `devui_fetch` returns `ESP_ERR_INVALID_STATE`** (on Arduino, `fetch` fails the same
  way). At boot, wait for the cloud connection (`DEVUI_EV_ONLINE`) before the first request.

## What the cloud sees

The request leaves ThingFace's cloud through an edge provider (Cloudflare). The URL, the headers and the body pass
through it **in clear**, also in products with the vault mode (which still holds for the tabs). None of it is kept nor
logged: the record has only the host and a digest of the path. Do not put in the firmware a secret you would not put
in a URL: it travels to the cloud.

## How it works underneath

The board sends the `FETCH` frame over the connection; the cloud checks the owner, the product's list, the ceilings
and the allowance, makes the request and returns the `FETCH_REPLY` and the body in `FETCH_CHUNK`, by the credit the
board gives (`FETCH_WANT`). On a Wi-Fi with loss, TCP retransmits what was on its way; the board repeats its credit
request only after 10 s with no new byte and gives up only after 120 s with the connection up. The wire is in the
`devui-1` protocol specification.

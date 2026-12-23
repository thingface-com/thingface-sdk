<!-- pt-BR: 61927a4c2d626430 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# Limits and measured numbers

The limits the protocol and the cloud impose, and what the SDK costs on a board, measured. Each number carries its
base: a limit comes from the `devui.1` specification or from the cloud; a measured number says when and on what.

## Messages

| Limit | Default | Who sets it |
|---|---|---|
| Frame received by the board | 1,024 B, header included | the board (`MAX_RX_FRAME`) |
| Message received by the board | 4,096 B | the board (`MAX_RX_MSG`) |
| Window per session (what the cloud leaves in flight for one tab) | 4,096 B | the board (`SESSION_WINDOW`) |
| Frame sent by the board | 4,096 B, header included | the cloud |
| Message sent by the board | the size of the SDK's queue (up to 64 KB with PSRAM) | the board |
| WebSocket message at the gateway | 16 KiB | the cloud |
| Message reassembled by the lib, from the board | 64 KB | the lib |

A message larger than the frame goes in pieces, reassembled only at the ends. Above the receiver's limit:
refusal 4413. A message that waits more than **10 s** in the relay's queue, or that the board reads more than 10 s old, is
dropped without being carried out (4408; see [The confirmation levels](confirmacao.md)).

The business events (`devui_audit`, since 26/10) have a text of up to **128 B** and the quota the cloud gives in the
`HELLO_ACK`: by default, **10 at once and 360 an hour** per device; above it, `DEVUI_ERR_OVER_QUOTA` on the board (and
4429 from the cloud, which does not write the event).

On the ESP8266, the "8266" profile lowers these limits: messages of up to 1 KB both ways, up to 4 tabs and no signed
trust orders ([The SDK on the ESP8266](esp8266.md), in Portuguese).

On a computer, the largest message received is 64 KB, and the largest sent, 16 KB, which is what the cloud takes at once
([The SDK on a computer](sdk-de-computador.md)).

## The interface and the data

- **Bundle:** the interface comes from the firmware or from the product's publication. The firmware's (the packed
  `web/` folder) goes up from the board to the cloud, up to **512 KB**, and the packer warns when it does not fit the
  target's partition; in a product with its interface in the cloud, the cloud refuses it, and the tabs get the
  publication only. The CLI's publication goes up to **512 KiB** unsigned; signed, up to the ceiling of the account's
  plan ([CLI reference](cli.md#devui-publish)).
- **Uploads per day:** a new bundle counts up to **3 per device** in the UTC day (it turns at 00:00 UTC); a
  resumption, `HAVE` and `WAIT` do not count, and the account's up to 2 development devices have no ceiling. Above it
  the cloud answers `REJECT`, and the board says so on the serial.
- **What the interface keeps in the browser** (`dev.storage`): 64 KiB per user and device in the Free plan, 256 KiB in
  the paid ones; keys of up to 256 characters. It goes at the logout, when someone else signs in on the browser, and
  after 90 days without use.

## The database

The board's requests to the database ([Database](banco-de-dados.md)):

| Limit | Default | Who sets it |
|---|---|---|
| Writes per board | **60 a minute**, with a burst of 10 | the cloud (`DEVUI_DB_LIMIT`, with the wait) |
| Reads per board | 120 a minute, with a burst of 20 | the cloud (`DEVUI_DB_LIMIT`, with the wait) |
| Requests waiting for their answer at once | **4** | the board (the fifth returns `DEVUI_ERR_DB_LIMIT` with nothing on the wire) and the cloud |
| Request, in JSON | **4,083 B** (1,011 B on the ESP8266); an insert of the queue, 4,055 B (983 B), as it gets the `op_id` | the board (the SDK's send queue; `ESP_ERR_INVALID_SIZE`) |
| Record | 2 KB and 32 fields | the cloud (`DEVUI_DB_TOO_LARGE`) |
| Wait for the answer | 10 s | the board (`DEVUI_DB_UNAVAILABLE`) |
| Queue of inserts in the NVS | **2,048 B** (`DEVUI_DB_QUEUE_FLASH_MAX`); on the ESP8266, the queue in the RAM only | the board |
| Tables of a product | 64, of 1 to 32 fields | the cloud and the CLI |

## Opening the connection

On the board, the TLS handshake and the WebSocket upgrade wait for the network up to **15 s** (on ESP-IDF and on
Arduino for ESP32, the WebSocket client's `network_timeout_ms`, for each read or write; the ESP8266 and the POSIX port
have the same deadline). The cloud gives each stage of the opening **20 s** (the gateway's `opening_timeout_ms`). The
board's is shorter on purpose: when the network stalls, it gives up and tries again before the cloud cuts the
connection. On 27/10/2026, on a residential network, the ESP32 took 3 to 16.5 s from the DNS to the `HELLO_ACK` in 49
openings, and the former 10 s cut one (`-0x7280` on the serial). A board gets the new deadline only when it is flashed
with an SDK from after that date.

## What the SDK costs on a board (measured on 13/10/2026)

Measured with the protocol 1.0 SDK and ESP-IDF 5.5.5, on the LED example; the SDK has grown since, and these numbers are the
order of magnitude, not a promise.

| What | ESP32 (no PSRAM) | C3 |
|---|---|---|
| Free heap with only the Wi-Fi | 251,664 B | 206,392 B |
| Free heap at steady state, 0 to 4 tabs | ~228 KB | ~183 KB |
| Free heap at the worst moment, 4 tabs at 10 msg/s | ~203 KB | — |
| SDK flash with the WebSocket client and TLS | 31.8 to 36.4 KB | 37.3 to 44.8 KB |
| P-256 signature of the `HELLO` | 273 ms at 160 MHz; 205 ms at 240 MHz | 141 ms |
| From the IP to the `HELLO_ACK`, p50 / p95 | 2.59 / 3.54 s at 160 MHz; 1.92 / 2.46 s at 240 MHz | 1.45 / 2.44 s |
| Round trip page to board (`ack: 'device'`), p50 | ~100 ms with `WIFI_PS_MIN_MODEM`; 34 ms with no power saving | ~100 ms; 22 ms with no power saving |
| Stack headroom: SDK task / WebSocket task (6 KB each) | 3.8 to 4.2 KB / 2.6 to 3.5 KB (both chips together) | |

The product's target is to leave **at least 100 KB** of free heap on an ESP32 with no PSRAM. The Wi-Fi's default
power saving adds ~70 ms to the median round trip; the p95 of the ESP32's opening at 160 MHz misses the 3 s target, and
at 240 MHz it fits.

On the Arduino core 3.3 as it ships, the SDK costs twice as much: the core's precompiled mbedTLS uses fixed TLS
buffers, and the SDK's idle session takes ~40 KB instead of ~4 KB (measured on 11/11/2026 on the ESP32 without PSRAM:
~82 KB of 8-bit RAM with the SDK online, against ~45 KB with dynamic buffers). The recipe for Arduino on the ESP32
without PSRAM, with the measurements, is in [ESP32 without PSRAM on Arduino](esp32-sem-psram.md).

## The memory on the ESP32

Measured on 27/11/2026 on an ESP32 without PSRAM (ESP32-D0WD-V3 at 160 MHz), with ESP-IDF 5.5.5 and the LED example
(with Improv over the serial and mbedTLS's dynamic buffers), against the production cloud. The heap is the internal
one, and the free values already take out the measuring task of the test firmware (4.4 KB).

| What | SDK 1.13.0 | SDK 1.15.0 |
|---|---|---|
| Free heap with the Wi-Fi and the IP, without the SDK | 214.7 KB | 218.8 KB |
| Free heap with the connection open, no tabs | 181.1 KB | 188.8 KB |
| The lowest during the connection's opening | 171.5 KB | 178.9 KB |
| The core's connection | 12,968 B | 9,664 B |
| The SDK with the connection open: heap | 33.6 KB | 30.0 KB |
| The SDK: static RAM (its task's stack, of 6,144 B, and the port's state) | 8.0 KB | 8.0 KB |
| Improv over the serial (`devui_improv`): static RAM | 4.8 KB | 0.7 KB |

The 4.1 KB more without the SDK are Improv's order buffer, which left the static RAM.

**Where the SDK's heap goes** (1.15.0, from ESP-IDF's heap tracing and the connection's layout): the core's
connection, 9.7 KB (the send queue, 4,096 B; the trust orders, 1.6 KB; the frame buffer, 1,536 B); the WebSocket
client's task, 6.5 KB (the stack of 6,144 B); the port's queues, 5.0 KB; the WebSocket client and the transport,
3.6 KB (three buffers of 1,024 B); the idle TLS, ~2.8 KB.

**The worst moments**, all of them brief:

| Moment | Above the idle use |
|---|---|
| The connection's opening (the TLS handshake and the `HELLO`'s signature) | ~10 KB |
| Traffic of 3 tabs (10 requests a second of 100 B, then 4 a second of 1,000 B) | 3 to 15 KB in the samples; 21.8 KB at the worst instant |
| The reconnection right after the pairing (the previous connection not yet given back) | 27.8 KB |

**The stacks** of 6,144 B (`CONFIG_DEVUI_TASK_STACK` and `CONFIG_DEVUI_WS_TASK_STACK`): the SDK's used up to 3.3 KB,
and the WebSocket's up to 3.4 KB, in the opening, the pairing and under the traffic above. The app's message callback
runs on the SDK's: a heavy callback uses more.

**For an app of small messages:** `CONFIG_DEVUI_TX_QUEUE` (the send queue, 4,096 B by default) at 2,048 gives 2.0 KB
more of heap, and at 1,024, 3.0 KB (measured). The largest message the board sends is the queue less 10 B.

The whole rule is in the protocol's specification, `devui.1`.

# Direct channel: video and files without going through the cloud

With the direct channel, a device's page and the program running on its computer exchange data **straight between them**, by WebRTC.
The cloud checks who may, introduces the two and steps aside. It is for what does not fit in the common messages: live video, large
files, a signal with thousands of samples a second.

- Whole messages of up to 4 MB, both ways, without using the plan's message allowance.
- No port to open on the router, no fixed IP, no address to publish.
- The content is encrypted end to end between the browser and the program.

It is in the [SDK for a computer](sdk-de-computador.md) (Linux and Windows), since version 1.30.0. Boards have no direct channel.

## In the program, in C

```c
static void on_channel(const devui_direct_event_t *e, void *ctx)
{
    switch (e->type) {
    case DEVUI_DIRECT_OPEN:
        /* the page arrived; with e->reopened, the connection was made again: start over (a video, from its next keyframe) */
        devui_direct_send(e->channel, 1, "hello", 5, DEVUI_TEXT);
        break;
    case DEVUI_DIRECT_MESSAGE:
        if (e->flags & DEVUI_REQUEST) {
            devui_direct_reply(e->channel, e->id, e->data, e->len, 0);
        }
        break;
    case DEVUI_DIRECT_ROOM:  /* there is room again in the queue of e->stream */
    case DEVUI_DIRECT_CLOSE: /* the end; e->reason says why */
        break;
    }
}

devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
/* ... */
cfg.direct = true;
devui_on_direct(on_channel, NULL);
devui_start(&cfg);
```

The callback runs in a thread of the channel, apart from the SDK's: it may take its time without holding the connection with the
cloud. Meanwhile, the other channels wait for it.

## In the program, in Rust

With the `direct` feature of the `devui-pc` crate, which builds the WebRTC library along (it needs a C++17 compiler: GCC 10, Clang or
Visual Studio 2019, or newer):

```rust
devui::direct::on_event(Some(Box::new(|e| match e {
    devui::direct::Event::Open { channel, .. } => {
        let _ = devui::direct::send(channel, 1, b"hello", devui::TEXT);
    }
    devui::direct::Event::Message(m) if m.is_request() => {
        let _ = m.reply(m.data(), 0);
    }
    _ => {}
})));
cfg.direct = true;
```

The whole example is [`direto.rs`](../../bindings/rust/devui-pc/examples/direto.rs), with
[its page](../../examples/computador/direto.html): a chart of 1,000 samples a second and the download of the files of a folder.

## In the page

```js
import { connect } from '/_devui/v1.js';

const dev = await connect();
if (dev.canDirect) {
  const channel = await dev.direct();
  channel.on('message', (m) => draw(m.stream, m.data)); // ArrayBuffer, or text
  channel.on('state', (s) => show(s.state));            // 'open', 'reconnecting' or 'closed'
  await channel.send({ camera: 2 });                    // on stream 0
  const file = await channel.request('photo.jpg');      // the program's answer, up to 4 MB
}
```

On an application's page, it is the same on each device: `app.device('server').direct()`.

If the connection falls, the channel makes itself again. The state goes through `reconnecting` and back to `open` with
`reopened: true`: what was on its way is lost.

`channel.info()` tells the path (`direct` or `turn`), the round trip in milliseconds, the bytes a second that come in and
`sameNetwork`.

## Streams, requests and queues

- **16 live streams, 0 to 15.** Each one arrives in order. The streams take turns: a large file on stream 3 does not hold the video on
  stream 1. Stream 0 goes ahead of them all: use it for commands.
- **Requests (`request`) go by a connection of their own**, so a download does not delay what is live. Up to 16 wait for their answer
  at a time; the others wait their turn.
- **Each stream has a queue in the program.** When it is full, `devui_direct_send` answers `DEVUI_E_NO_MEM`, and a
  `DEVUI_DIRECT_ROOM` tells when there is room. `devui_direct_limit` changes its size.
- **The program decides what to drop.** In a video, look at `age_ms` in `devui_direct_info`: if the queue is old, call
  `devui_direct_flush` and start over from the next keyframe. The image jumps, instead of lagging behind.

## Who may open it

The device's owner, operators and readers. The program gets the role in each event (`role`), and **the program is what refuses** what a
role may not do.

- **A reader receives, but does not send**, unless the program turns on `DEVUI_OPT_READER_DATA`.
- **A guest by link** opens the channel only if the owner ticked "Allow a direct connection to the device" when creating the link.
- **A public page** never opens it.
- **Access taken away, channel closed at once**, even with data flowing. If the cloud is down, the channel goes on for up to 2 minutes
  and then closes.
- In **vault mode**, there is no direct channel yet.

**Each side sees the other's IP address.** That is how a direct connection works, and why the guest link's permission starts off.

## When the network does not allow it

Most networks let the two talk. Some do not, such as certain corporate and mobile networks. Then the data goes through a relay server
(TURN), still encrypted, and counts in a monthly allowance:

| Plan | Through the relay server, a month |
|---|---|
| Grátis (free) | none: only the direct connection |
| Maker | 10 GB |
| Profissional | 50 GB |
| Fabricante | 1 GB per active device |

Once the allowance is over, the direct connection keeps working, and there is no extra charge. What goes direct counts for nothing.

The program's computer must be able to reach the internet by **UDP**. If its network blocks UDP, the channel does not open.

`dev.direct()` is refused with a `DevuiError`, and its `code` says why:

| `code` | What happened |
|---|---|
| `DIRECT_UNSUPPORTED` | the program did not turn the channel on, or the browser has no WebRTC |
| `DIRECT_FORBIDDEN` | this access may not (a guest without the permission) |
| `DIRECT_BLOCKED` | the networks did not let the two talk |
| `DIRECT_QUOTA` | only through the server would it go, and the month's allowance is over |
| `OFFLINE`, `TIMEOUT`, `RATE_LIMITED`, `UNAVAILABLE` | not now: try again in a while |

**In the same house as the device**, Chrome may ask whether the site can reach the local network. Whoever refuses ends up going through
the server. When that happens, `channel.info().sameNetwork` is true: use it to explain to the person what to allow.

## Container, virtual machine and WSL

In a container with a network of its own, the program knows only its inner address. Pick a port, publish it and say where the program is
reached:

```c
cfg.direct_port = 40000;               /* a single UDP port, for every channel */
cfg.direct_address = "192.168.0.10";   /* the machine's address, in the house's network */
```

```sh
docker run -p 40000:40000/udp ...
```

Without it the channel usually opens anyway, but who is in the same network may go around by the internet, or by the server.

## What it does not do

- It is not a WebRTC video track: the program sends the bytes it wants, and the page decodes them (with `VideoDecoder`, for instance).
- It keeps nothing: what is sent with the connection down is lost.
- It does not connect two pages, nor two programs, to each other.

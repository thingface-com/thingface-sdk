<!-- pt-BR: c1aa0e932bde02b7 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# The SDK on a computer (Linux and Windows)

A program on Linux or Windows can be a ThingFace device, as a board is: it opens an outbound connection, it is paired to an
account, and its interface opens in the portal, from anywhere, with no open port on the router, no tunnel and no fixed IP. It
fits a small server, a container, an industrial computer or a Raspberry Pi with a 64-bit system.

The computer's SDK has the same functions as the ESP32's, with the same names and the same rules. It comes in C, with a
library ready to use, and in Rust.

## Starting in C

1. Download your system's package from the [releases page](https://github.com/thingface-com/thingface-sdk/releases):
   `linux-x64`, `linux-arm64` or `windows-x64`. The `SHA256SUMS.txt` on the same page checks the file. The package has
   `devui.h`, the library and the licences; there is nothing else to install.
2. Write the program:

```c
#include "devui.h"
#include <stdio.h>
#include <unistd.h>

static void on_event(const devui_event_t *e, void *ctx)
{
    if (e->type == DEVUI_EV_PAIR_CODE) {
        printf("pair with %.4s-%s\n", e->pair_code, e->pair_code + 4);
    }
}

static void on_message(const devui_msg_t *m, void *ctx)
{
    if (m->flags & DEVUI_REQUEST) {
        devui_reply(m, m->data, m->len); /* gives back what the page sent */
    }
}

int main(void)
{
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    cfg.data_dir = "/var/lib/my-program";
    cfg.fw_version = "1.0.0";
    cfg.project_key = "pk_..."; /* your product's key, from its page in the portal */
    devui_on_event(on_event, NULL);
    devui_on_message(on_message, NULL);
    if (devui_start(&cfg) != DEVUI_OK) {
        return 1; /* the reason went to stderr */
    }
    devui_pair_begin(); /* DEVUI_ERR_HAS_OWNER when it is paired already */
    pause();
}
```

3. Compile and run it:

```sh
gcc -Isdk/include program.c -Lsdk/lib -ldevui -Wl,-rpath,'$ORIGIN/sdk/lib' -o program
./program
```

4. Type the code at `app.thingface.com/parear`, signed in to your account. The device shows up in the list, with its system's
   icon.

The whole example, with a clean stop, a container, a systemd service and a Windows service, is
[A program as a device](../examples/computador/README.md).

## Starting in Rust

The crate is in the SDK's repository and compiles the C together with the program:

```toml
[dependencies]
devui-pc = { git = "https://github.com/thingface-com/thingface-sdk", tag = "v1.31.0", features = ["vendored"] }
```

```rust
fn main() -> Result<(), devui::Error> {
    devui::on_event(Some(Box::new(|e| {
        if let devui::Event::PairCode { code, .. } = e {
            println!("pair with {}-{}", &code[..4], &code[4..]);
        }
    })));
    devui::on_message(Some(Box::new(|m| {
        if m.is_request() {
            let _ = m.reply(m.data());
        }
    })));
    let mut cfg = devui::Config::new("/var/lib/my-program", env!("CARGO_PKG_VERSION"));
    cfg.project_key = Some("pk_...".into());
    devui::start(&cfg)?;
    match devui::pair_begin() {
        Ok(()) | Err(devui::Error::HasOwner) => {}
        Err(e) => return Err(e),
    }
    loop {
        std::thread::park();
    }
}
```

In the code the crate is called `devui`, as the ESP32's. With `vendored`, OpenSSL is compiled with the program (it needs a C
compiler, `perl` and `make`). Without `vendored`, the crate uses the system's OpenSSL 3 (`libssl-dev` on Debian and Ubuntu).
On Windows, the simplest is vcpkg's OpenSSL, without `vendored`:

```powershell
vcpkg install openssl:x64-windows-static
$env:OPENSSL_DIR = "C:\vcpkg\installed\x64-windows-static"
$env:OPENSSL_STATIC = "1"
$env:RUSTFLAGS = "-C target-feature=+crt-static"
cargo build --release
```

## The data folder is the device

`data_dir` is required. It holds the key that identifies the device, the owner and what the SDK has to remember.

- **Losing the folder is losing the device.** Without it, the program becomes a new device, to be paired again. In a container,
  it must be a volume.
- **One program per folder.** The second one to open it gets `DEVUI_ERR_DATA_IN_USE`. Two devices on the same machine are two
  programs, each with its own folder.
- **Never copy the folder to another machine.** Two programs with one identity take each other's place in the cloud
  (`DEVUI_EV_DUPLICATE`). That goes for a container image and for a cloned virtual machine: make the image without the folder.
- **The folder belongs to a product.** Opened with another `project_key`, `devui_start` answers `DEVUI_ERR_OTHER_PRODUCT` and
  changes nothing. To keep the device when the product's key changes, turn `keep_on_product_change` on.
- **Who reads the key.** On Linux, only the user who runs the program, by the file's permission. On Windows, the file is
  encrypted for the user (DPAPI): a folder you made does not open for a service's account, nor the other way round.

`devui_factory_reset()` removes the owner and erases the SDK's data, but keeps the identity: the device goes back to be paired
again. Called from inside a callback, it writes the request and returns, and the reset happens after the callback ends;
`DEVUI_EV_UNPAIRED` tells it is done. If the program ends before, the next `devui_start` does the reset.

## Callbacks and threads

The SDK runs in a thread of its own, and the callbacks run in it. Copy what you need and hand it to your program: a callback
that takes long holds the whole connection. The functions may be called from any thread and from inside a callback, but not
from a signal handler nor in the child of a `fork()`. Do not call the SDK holding a mutex your callback also takes: each would
wait for the other for ever.

`devui_send` copies to a queue and returns at once. With the queue full, it answers `DEVUI_E_NO_MEM`: wait for
`DEVUI_EV_TX_READY` and send again. Send when the value changes, not at every turn of the loop: a full queue refuses your
answers too, and the page gets the same values over and over.

`DEVUI_OK` means the message entered the queue, not that it arrived: delivery is at most once. If the connection drops, what was in the
queue or on its way is lost, and the SDK does not send it again. On `DEVUI_EV_ONLINE`, send the current state.

## What differs from a board

| | Board (ESP32) | Computer |
|---|---|---|
| Where the device lives | flash (NVS) | data folder (`data_dir`) |
| Errors | `ESP_ERR_*` and `DEVUI_ERR_*` | `DEVUI_E_*` and `DEVUI_ERR_*`, with the same values |
| `fw_version` | optional | required: it is your program's version |
| Largest message sent | the queue's size | 16 KB (what the cloud takes at once) |
| Largest message received | 4 KB | 64 KB |
| Local page | port 80, up to 4 tabs | port 8080, up to 8 tabs |
| Database queue that survives a restart | up to 2 KB | up to 64 KB |
| Time zone (`DEVUI_EV_PREFS`) | the SDK sets `TZ` | the SDK never touches the process's zone |
| Wi-Fi from the phone, Improv, OTA | yes | no |
| [Direct channel](canal-direto.md) with the page, for video and files | no | yes |

The rest is the same: the [schema](esquema.md), [database](banco-de-dados.md), [account preferences](preferencias.md),
[requests through the cloud](requisicoes-pela-nuvem.md), [files](arquivos.md), business events, calls to another device,
[confirmation levels](confirmacao.md) and the vault mode.

**With the schema, ask for the pairing code in the program,** with `devui_pair_begin()` after `home_begin`, as in the first example of this page. Only on
boards does it come by itself.

**The cloud does not update the program.** Update it the way you already update the rest of the machine: a package, a container
image, an installer.

## The interface

The interface is the same as a board's: the one published for the product, or a `web/` folder embedded in the program. To embed
it, `python tools/devui_pack.py web/ out/` makes the bundle and the manifest. Put both in the program's memory and point
`cfg.bundle` and `cfg.manifest` at them (in Rust, `include_bytes!`).

## The local page

With `devui_local()`, called after `devui_start`, the program also serves the embedded interface on the local network, at
`http://<the machine>:8080/`, with the password from `devui_local_secret()`. `local_port` and `local_address` change the port and
the address; `"127.0.0.1"` keeps the page on the machine itself. It is plain HTTP: never open that port to the internet. The
password's rules are those of the [local mode](modo-local.md#the-local-password).

## Network and certificates

- The program only makes outbound connections, to `gw-v1.thingface.com`, port 443, and comes back by itself when the network
  drops.
- An HTTP proxy the network requires to get out is not supported.
- The cloud's certificate is always checked, against the roots that come inside the library. Sending files uses the system's
  own trust: in a minimal container, install the `ca-certificates` package.
- A machine whose clock is behind (no battery, for example) connects all the same.

## Systems

| System | Ready package | Needs |
|---|---|---|
| Linux x64 | yes | glibc 2.31 or later (Debian 11, Ubuntu 20.04) |
| Linux ARM64 | yes | glibc 2.31 or later (64-bit Raspberry Pi OS) |
| Windows x64 | yes | Windows 10 or later |
| 32-bit Linux ARM (armv7) | no: build from the source, in C or with the Rust crate | OpenSSL 3 and, for the direct channel, a C++17 compiler (Orange Pi One, 32-bit Raspberry Pi OS) |

On another system, such as Alpine (musl), compile from the source: `cmake -B build -DDEVUI_PC_SHARED=ON` at the repository's
root, with OpenSSL 3 installed, and then `cmake --build build --target devui_shared`.

OpenSSL goes inside the library and the program does not see it, so the program may use another one. A security fix of OpenSSL
arrives in a new version of the SDK: follow [What changed](changelog.md).

## Compatibility

The computer's API is stable since its first version. It only grows: a program compiled today runs with a later library.
`devui_version()` tells the version of the library in use.

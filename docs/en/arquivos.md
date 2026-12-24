<!-- pt-BR: 4df120cdac881690 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# Files: the board sends a file to the cloud

Since SDK 1.14.0, the board can send a file of up to **100 MiB** to the cloud. The cloud keeps it for **30 days**, and
whoever opens the device downloads it in the **Files** tab of its page in the portal, or in the board's own interface
(the lib's `s.files`). It is for what fits neither a message nor a database record: a log, a capture, a recording, a
diagnostic dump.

The upload **resumes**: if the connection drops, the board restarts or the power goes out half way, the next upload
continues from where it stopped, without starting over.

It is for the ESP32 family (ESP-IDF, Arduino-ESP32 and Rust). The ESP8266 sends no files in this version: the upload
opens a second TLS session, which it has no memory for.

## How it works

1. The app gives the file's name and size, and a function that hands over the bytes from a position on. The file is
   never whole in the RAM.
2. The SDK asks the cloud for the upload over the connection that already exists. The cloud checks the owner, the size
   and the account's quota.
3. The file goes up in **parts of 5 MiB**, each one by HTTPS straight to the storage, at an address the cloud signs for
   that part. The bytes do not go through the SDK's connection: they neither spend the month's allowance nor wait
   behind the app's messages.
4. With every part there, the cloud closes the file and it shows for download.

## Resuming

The cloud is who knows what has arrived. The board keeps nothing of the upload.

| What happened | What the SDK does |
|---|---|
| The connection to the cloud dropped | waits for it to come back and continues; the parts already going up keep going |
| The connection to the storage dropped in the middle of a part | sends that part again, whole |
| The board restarted or lost power | the app calls the upload again with the **same name, size and type**; only the missing parts go up |

At worst, the part that was half way (5 MiB) goes twice. An upload left alone for more than **24 h** is abandoned by
the cloud, and the next one starts over. Sending another file (another name or size) while one is half way replaces
the earlier one with the new one: it is one upload per board at a time.

To resume, **the file must be readable again from any position**. A file on an SD card or in the flash is; a stream
that exists only once (a live sensor reading) must be written down first.

A hardware reset in the middle of a read can leave an SD card stuck until the power is cut: that comes from the card
and the board, not from the SDK. If your product restarts the board through the reset pin, prove that case on your
hardware.

## ESP-IDF

The component is `devui_file`, beside `devui`. In the app's `CMakeLists.txt`:

```cmake
idf_component_register(SRCS "main.c" PRIV_REQUIRES devui devui_file)
```

```c
#include "devui_file.h"

static int ler(void *ctx, uint32_t offset, uint8_t *buf, size_t len)
{
    FILE *f = ctx;
    return fseek(f, (long)offset, SEEK_SET) == 0 && fread(buf, 1, len, f) == len ? 0 : 1;
}

static void enviar(FILE *f, uint32_t tamanho)
{
    const devui_file_send_t pedido = {.name = "log.bin", .size = tamanho, .read = ler, .ctx = f};
    devui_file_result_t r;
    devui_file_err_t e = devui_file_send(&pedido, &r);
    if (e == DEVUI_FILE_OK) {
        ESP_LOGI("app", "in the cloud: %s, kept until %s", r.id, r.expires);
    } else {
        ESP_LOGW("app", "not sent: %s", devui_file_err_name(e));
    }
}
```

`devui_file_send` **blocks** until the file is in the cloud or until it says why it is not. Call it from a task of the
app's with at least 8 KB of stack, never from inside one of the SDK's callbacks.

| Field of `devui_file_send_t` | What it is |
|---|---|
| `name` | the name the person sees and downloads the file by: 1 to 128 characters, no slash and no control character |
| `type` | the media type (`"text/csv"`); `NULL` is `application/octet-stream`. The download is always an attachment |
| `size` | the size in bytes, known before it starts: 1 to 104,857,600 |
| `read` | fills `buf` with `len` bytes from `offset` on; returns 0, or another value if it failed |
| `cancel` | optional: `true` stops the upload where it is (it resumes later) |
| `progress` | optional: the bytes the cloud already has, counted by whole parts (it moves 5 MiB at a time) |
| `patience_s` | how long a step may fail in a row before giving up; 0 is 120 s, `UINT32_MAX` is never |
| `no_hash` | neither computes nor declares the file's SHA-256 |
| `sending` | optional (since 1.16.0): the bytes already handed to the storage, piece by piece, for the progress bar |

The project needs the **P-384** curve and the **ESP-IDF's bundle of CAs** (`CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED`
and `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE`): they are the storage's roots, the same as the download of the
[remote update](ota.md#the-bundle-of-cas). Without them the project does not configure, and the message says what to
turn on. `CONFIG_DEVUI_FILE_BUF` (4,096 B) is how much of the file is read and sent at a time; an SD card does better
with 16 KB.

**A progress bar:** `progress` only changes when a whole part arrives, and a part can take a minute on a slow Wi-Fi.
For a bar that always moves, use `sending` (since 1.16.0): it is called at each piece (`CONFIG_DEVUI_FILE_BUF`)
handed to the storage, with the bytes of the parts the cloud already has plus those of the part on its way. The part
on its way is not kept yet: if it fails and is sent again, `sending` goes back to its start. What the cloud has kept
is what `progress` says. On Arduino it is the last parameter of `DevUIFile.send`; in Rust, `Source::sending`. Before
1.16.0, use the `offset` your `read` receives.

**What to expect:** on an ESP32-P4 with Wi-Fi through a C6 (ESP-Hosted), the upload measured about 90 KB/s (12.5 MB in
138 s); over Ethernet, about 270 KB/s. During the parts, the free internal heap dropped by 72 to 76 KB (the second
TLS session).

The whole example is in [`examples/arquivo`](../examples/arquivo/README.md).

## Arduino (ESP32)

```cpp
#include <DevUI.h>
#include <DevUIFile.h>
#include <SD.h>

File f = SD.open("/log.bin");
devui_file_result_t r;
devui_file_err_t e = DevUIFile.send(f, "log.bin", &r);   // blocks until the file is in the cloud
if (e == DEVUI_FILE_OK) Serial.printf("kept until %s\n", r.expires);
else Serial.printf("not sent: %s\n", DevUIFile.errName(e));
```

`DevUIFile.send` takes an open `File` of any file system (SD, LittleFS) or a `devui_file_send_t` with the sketch's own
`read`. Call it from `loop()`, never from one of the SDK's callbacks. The whole sketch is `Arquivo`, among the
library's examples.

## Rust

The crate is `devui-file`, beside `devui`. It brings the C component with it; depending on it directly is enough.

```rust
struct Log(std::fs::File);
impl devui_file::Source for Log {
    fn read(&mut self, offset: u32, buf: &mut [u8]) -> Result<(), ()> {
        use std::io::{Read, Seek, SeekFrom};
        self.0.seek(SeekFrom::Start(offset.into())).map_err(|_| ())?;
        self.0.read_exact(buf).map_err(|_| ())
    }
}

match devui_file::send(&devui_file::Options::new("log.bin", tamanho), &mut Log(arquivo)) {
    Ok(s) => log::info!("in the cloud: {} until {}", s.id, s.expires),
    Err(e) if e.resumable() => { /* call again later: it continues from where it stopped */ }
    Err(e) => log::warn!("not sent: {e:?}"),
}
```

`send` blocks: call it from a thread of the app's with 8 KB of stack. `examples/rust` sends a file when
`DEVUI_FILE_BYTES` is in `local.env`.

## What can come back

| Result | What it means | Does it continue later? |
|---|---|---|
| `DEVUI_FILE_OK` | the cloud has the whole file | — |
| `DEVUI_FILE_ERR_OFFLINE` | no cloud through the whole of the patience | yes |
| `DEVUI_FILE_ERR_NETWORK` | the storage took no part through the whole of the patience | yes |
| `DEVUI_FILE_ERR_CANCELLED`, `_READ` | the app's `cancel` stopped it, or its `read` failed | yes |
| `DEVUI_FILE_ERR_LIMIT` | this board's uploads of the day are used up; `retry_after_ms` says when | yes, after the wait |
| `DEVUI_FILE_ERR_BUSY`, `_NO_MEM` | another upload is running, or no memory for the buffers | yes |
| `DEVUI_FILE_ERR_QUOTA` | the plan's quota of files is full | after the owner deletes files or changes the plan |
| `DEVUI_FILE_ERR_FORBIDDEN` | the board has no owner | after it is paired |
| `DEVUI_FILE_ERR_TOO_LARGE`, `_ARG` | above 100 MiB, or the request out of shape | no |
| `DEVUI_FILE_ERR_REFUSED`, `_PROTOCOL` | the cloud refused it another way, or answered something this version cannot read | no |

## Limits

| What | How much |
|---|---|
| Size of one file | up to 100 MiB |
| Time kept | 30 days after it arrives whole |
| The account's quota of files | 200 MiB on the Free plan, 5 GiB on the paid ones (what is kept plus what is arriving) |
| Uploads finished per board | 24 a day (UTC) |
| An upload left alone | abandoned after 24 h |
| Uploads at the same time | one per board |
| Requests of the interface (`list`, `url`, `download`) | 120 a minute per person on each device, up to 60 at once; through a guest link, 60 a minute, shared with the database |
| Files deleted by the interface | 60 a minute per person on each device, up to 30 at once |

Past that, the lib rejects the request with `limite` and how long to wait. A screen that shows the list does not need to
ask for it nonstop: ask again when the board says it sent a file.

## Who downloads

Everyone who opens the device lists and downloads the files: the owner, the administrator, the operator, the reader
and whoever comes in through a guest link to the device (with no account). Deleting before the 30 days is the
owner's and the administrator's. When the board changes owner or is
unlinked, its files in the account of before are deleted: the new owner does not see what the earlier one received.

In the board's own interface, the lib gives the list and the download:

```js
const { files } = await dev.files.list();
botao.onclick = () => dev.files.download(files[0].id);
```

`download` asks the portal to start the download: the board's interface runs in a frame that neither navigates to
the storage nor fetches it. `dev.files.url(id)` gives the address (good for 5 minutes) to show, to copy or to open in
another tab with `window.open`, which goes through the portal's confirmation.

## What the cloud does not do

- **No end-to-end encryption.** The file is kept as the board sent it, even for a product in
  [vault mode](quickstart.md). Whoever needs secrecy encrypts the file in the app before sending it.
- **No check of the content.** The cloud does not read the bytes. The SHA-256 the SDK computes and declares at the end
  is kept with the file, for whoever downloads it to check; if the file changed on the board between two halves of a
  resumed upload, that hash is what shows it.

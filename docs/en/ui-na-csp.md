<!-- pt-BR: 57dc396880e635af -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# The interface inside the CSP

A device's interface comes from the firmware (the `web/` folder, packed by `devui pack`) or from the product's
publication (the same folder, published by `devui publish`). Either way, it is served by the cloud at an address of
its own, `https://<label>.thingface.com`, and runs inside the portal's frame. The cloud does not trust it: the bundle
is hostile input, and the page runs held by a content security policy (CSP) and a `sandbox`. This page says what
fits inside them, so the interface works on the first try. The colors and the light or dark theme are in
[Appearance](aparencia.md); the back, F5 and the shortcut on the phone, in [Route](rota.md).

## What the page can do

- **Load its own files** by **relative** path: scripts (`<script src=js/app.js>`), modules, stylesheets, images, fonts,
  audio and video of the bundle.
- **Use ThingFace's colors, typeface and components**, which the cloud serves at `/_devui/lib/thingface-ui@1/`
  ([Appearance](aparencia.md)), taking no room in the firmware.
- **Inline style** (`style="..."` and `<style>`): allowed.
- **Images and media** from `data:` and `blob:` (a chart drawn on the spot, a file the page made).
- **Talk to the board** through the lib, `/_devui/v1.js` (only the absolute paths of `/_devui/` are accepted): `send`, `request`, `on`,
  the state. The lib opens the channel at the page's own origin.
- **Call over HTTPS the outside addresses the bundle declares** (up to 4), and only them: see
  [Outside addresses](#outside-addresses).
- **Say which screen is open**, through the lib, so the back, the forward and F5 respect your screens ([Route](rota.md)).
- **Workers** of its own bundle or from `blob:`, and WebAssembly.
- **Open windows** (`window.open`, a link with `target=_blank`), download files and show `alert`/`confirm`.
- **Keep data in this browser** through the lib (`dev.storage`): the portal keeps it per user and per device, up to
  64 KiB in the Free plan and 256 KiB in the paid ones. It goes at the logout, when someone else signs in on the
  browser, and after 90 days without use.

## What the page cannot do

- **An event attribute** (`onclick=`, `onload=`, `href="javascript:..."`): the CSP refuses it. Bind the events with
  `addEventListener`. A `<script>` inline in the bundle's HTML may stay: the cloud computes the hash of each one when
  it gets the bundle and puts it in the CSP, so it has to be in the HTML that was uploaded, not built later by the page.
- **An absolute path** (`/js/app.js`, `url(/font.woff2)`, `href="/"`): the cloud refuses the upload of a bundle that
  has one outside `/_devui/`. Use relative paths. In the JS, any text in quotes or backticks that starts with `/` and a letter or a number
  counts: that is why a [route](rota.md) is written with no slash at the start.
- **Network outside its own origin and the declared addresses**: `fetch` to another site, a CDN, an external font,
  analytics. Scripts, styles, images and fonts go inside the bundle or come from `/_devui/` (the lib and `thingface-ui`),
  even with an address declared.
- **Cookies, `localStorage`, `sessionStorage`, IndexedDB and the Cache Storage**: the page runs in an opaque origin
  (the `sandbox` without `allow-same-origin`), and each of them throws `SecurityError`. Use `dev.storage`.
- **A form that submits** (`form-action 'none'`): handle the submission in JavaScript and send it through the lib.
- **A frame inside the page** (`frame-src 'none'`), `<object>` and `<embed>`, and `<base>`.
- **Camera, microphone, location, USB, serial, Bluetooth, full screen and the clipboard**: the `Permissions-Policy`
  blocks them all.
- **Changing ThingFace's address**: the page runs inside a frame and sees only its own. The browser's history is within its reach, so do not
  use `location.hash = ...`, `pushState` or `history.back()`: people would have to go back twice, or would leave the device. To change
  screens, use the [route](rota.md).
- **Being framed by another site**: only the market's portal may show the page.

## Outside addresses

The page may call with `fetch` (or `XMLHttpRequest`, `EventSource`) a server of yours, as long as the bundle declares
it. Put a `devui.json` file at the root of the `web/` folder:

```json
{"connect":["https://api.example.com"]}
```

The cloud adds each origin to the `connect-src` of the page's CSP. The rules:

- **Only `https://`, the exact host name and, if any, the port** (`https://api.example.com:8443`): lowercase, no path,
  no trailing slash, no wildcard and no IP address.
- **Up to 4 origins**, none repeated.
- **No address of ThingFace itself** (one that is gets ignored).
- **A file out of shape: `devui pack` refuses the folder** (since 1.16.0), saying why, and the cloud refuses the
  bundle on upload.

What changes and what does not:

- **Data calls only.** The declaration opens `connect-src`; outside scripts, styles, images, fonts and frames stay
  blocked. An outside image is fetched and shown as a `blob:`.
- **Your server needs CORS for the `null` origin.** The page runs in an opaque origin, and the browser sends
  `Origin: null`: answer `Access-Control-Allow-Origin: *` and serve the `OPTIONS` if you use headers such as
  `Authorization`. Cookies do not go.
- **Whoever opens the interface sees everything the page sends**, a token written in it included. Do not put in the
  page a secret worth more than the access the page gives.
- **The outside server gets to see the IP address and the browser of whoever opens the interface.** If other people
  use the product, tell them.
- **In the [local mode](modo-local.md)** the page comes from the board, with the firmware's CSP, and the declaration
  does not apply.

## Check before flashing or publishing

`devui pack` (and `devui publish`, which packs the same way) packs the folder and refuses what the cloud would refuse (an absolute path, an extension outside the list,
the size). To see the page as the cloud serves it, open it through the portal: the browser's console shows each
refusal of the CSP with its directive, and the LED example is a starting point that already fits all of this.

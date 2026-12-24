<!-- pt-BR: 5cdc7265df9166c1 -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# Appearance: ThingFace's colors in your interface

Your device's interface opens inside ThingFace, in the browser and in the app, and fills the screen right below the top
bar. With the same colors, it looks like part of the same place. **Following this guide is optional**: the cloud does not
check colors, and a product with its own brand can use its own. Even so, read [The light and the dark theme](#the-light-and-the-dark-theme),
which holds for any palette.

## In two steps

1. Put this in the `<head>` of `index.html`, in this order. The style files come from the cloud and take no room in your
   firmware:

   ```html
   <meta name="viewport" content="width=device-width, initial-scale=1">
   <script>
   (function () {
     var m = /(?:^#|&)theme=(dark|light)(?:&|$)/.exec(location.hash);
     if (m) document.documentElement.dataset.theme = m[1];
   })();
   </script>
   <link rel="stylesheet" href="/_devui/lib/thingface-ui@1/thingface-fonts.css">
   <link rel="stylesheet" href="/_devui/lib/thingface-ui@1/thingface-tokens.css">
   <link rel="stylesheet" href="/_devui/lib/thingface-ui@1/thingface-ui.css">
   ```

   `thingface-tokens.css` is the colors, in both themes. The other two are optional: `thingface-fonts.css` is the typeface, and
   `thingface-ui.css`, the [ready-made components](#the-ready-made-components).

2. At the end of the `<body>`, after `connect()`, follow a change of theme while the page is open. The `import` requires
   `type="module"`:

   ```html
   <script type="module">
     import { connect } from '/_devui/v1.js';
     const dev = await connect();
     const applyTheme = (u) => { if (u.theme) document.documentElement.dataset.theme = u.theme; };
     applyTheme(dev.user);
     dev.on('user', applyTheme);
   </script>
   ```

From then on, use the variables in place of colors written by hand: `color: var(--tf-text)`, never `color: #0b1220`. That
is what makes the page change theme by itself.

There is a complete page in [`visual/web`](../visual/web/index.html) (its texts are in Portuguese). To see it on your
computer, with no board, use the simulator of the [page library](https://github.com/thingface-com/thingface-js) (Node.js 24
or newer):

```sh
git clone https://github.com/thingface-com/thingface-sdk
git clone https://github.com/thingface-com/thingface-js
cd thingface-js
npm ci
npm run sim -- ../thingface-sdk/visual/web --device ../thingface-sdk/visual/device.mjs
```

Open `http://127.0.0.1:8787/`: the simulated board is in the panel on the right, where you also change the theme (choose
it and click "trocar"). The simulator does not
put `#theme=` in the address: there, the theme comes only after `connect()`. To test the `<script>` in the `<head>`,
open the interface in the portal.

## The link's versions

| In the link | What you get | When to use it |
|---|---|---|
| `thingface-ui@1` | The newest version 1 we have published | The default. If we adjust a color, your interface follows, and you publish nothing |
| `thingface-ui@1.0.0` | Always the same bytes | When nothing may change without you seeing it first |

- **Inside version 1, no variable or class goes away.** A value may change, and a new name may come in. Whatever would break
  your page becomes `thingface-ui@2`, and `@1` stays up.
- **These are the only two forms.** `thingface-ui@1.0`, or a link with no version, answers 404.
- **In [local mode](modo-local.md) the link does not work:** the page comes from the board, which does not have these files. If
  your interface opens that way too, [copy the files](#copying-the-files).

The versions there are, in [`visual/versions.json`](../visual/versions.json).

### Copying the files

Copy from the [`visual/thingface-ui`](../visual/thingface-ui) folder into your `web/` folder the files you use, and change the
links to relative paths:

```html
<link rel="stylesheet" href="thingface-tokens.css">
<link rel="stylesheet" href="thingface-ui.css">
```

The two take about 4 KB in the package, already compressed. The typeface weighs more: each weight of the Sans costs 22 to 25 KB,
and the one of the Mono, 15 KB. If you take it, copy `thingface-fonts.css`, only the `.woff2` files of the weights you use and
`LICENSE`, which has the font's license, under the name `LICENSE.txt` (`devui pack` refuses a file with no extension). Delete
from the CSS the `@font-face` of the ones left out.

## The light and the dark theme

People choose the theme in ThingFace: light, dark or automatic. In the portal, the choice belongs to the account; in the
app, to the phone, and the two may differ. Your page learns it in two ways, and needs both:

| When | Where it comes from | What to do |
|---|---|---|
| On opening | The page's address ends in `#theme=dark` or `#theme=light` | Read it in a `<script>` in the `<head>`, before the CSS. That way the page starts in the right color |
| With the page open | `dev.user.theme` and the event `dev.on('user', …)` | Change the `data-theme` of `<html>` |

- **Do not rely only on `prefers-color-scheme`.** It reports the system's theme, and the person may have chosen another one in
  ThingFace. `thingface-tokens.css` falls back to it only when no theme was given.
- **In [local mode](modo-local.md)** there is no `#theme=`, and `dev.user.theme` is `null`: the system's theme applies. That
  is why the code above ignores `null`.
- **Always paint the background.** A page with no `background` shows over white, in the dark theme too. `thingface-ui.css`
  paints `<html>` and `<body>`; without it, write `html { background: var(--tf-bg); color: var(--tf-text); }`.
- **If the page uses the `#` of the address** for its own screens, read the theme first and expect a `#theme=dark` on the
  first load.
- **If the interface has more than one HTML file**, only the first one gets `#theme=`. Put the theme in use in the link to
  the others: `config.html#theme=dark`.

## The colors

The variables start with `--tf-`. The value changes with the theme; the name does not.

### Backgrounds and outlines

<!-- cores:fundos -->

| Variable | Light | Dark | What for |
|---|---|---|---|
| `--tf-bg` | `#f5f6f8` | `#0a101a` | The whole page's background |
| `--tf-surface` | `#ffffff` | `#131c2b` | Card, panel, table |
| `--tf-surface-2` | `#eef1f4` | `#1a2537` | An area inside a card: track, table header |
| `--tf-field` | `#ffffff` | `#0d1522` | Text field background |
| `--tf-hover` | `#f0f2f5` | `#1b273a` | Button or row under the pointer |
| `--tf-border` | `#e4e7ec` | `#263247` | Card outline, divider |
| `--tf-border-strong` | `#d5dae1` | `#34435c` | Secondary button outline |
| `--tf-border-control` | `#808a99` | `#6a7a93` | Outline of a field and of a control that is off |

<!-- /cores -->

The page's background is the same as the portal's and the app's, so the seam between the two disappears. Put the content in
cards (`--tf-surface` with a `--tf-border` outline), not loose on the background.

### Text

<!-- cores:texto -->

| Variable | Light | Dark | What for |
|---|---|---|---|
| `--tf-text` | `#0b1220` | `#e8ecf3` | Main text, headings and values |
| `--tf-text-muted` | `#4d5766` | `#a3aec0` | Labels, units, descriptions |
| `--tf-text-subtle` | `#5f6b7e` | `#8593a8` | Field placeholder, details |
| `--tf-text-disabled` | `#9aa3af` | `#5c6a80` | Only on a disabled control |
| `--tf-link` | `#1d4fd0` | `#93c5fd` | Link and information icon |

<!-- /cores -->

### Action and choice

<!-- cores:acao -->

| Variable | Light | Dark | What for |
|---|---|---|---|
| `--tf-accent` | `#f2a93b` | `#f2a93b` | Main button background |
| `--tf-accent-hover` | `#e69a26` | `#f7c46f` | The same, under the pointer |
| `--tf-on-accent` | `#0e1a2b` | `#0e1a2b` | Text and icon over `accent` |
| `--tf-accent-border` | `#c27a0e` | `#f2a93b` | Main button outline |
| `--tf-accent-text` | `#8f5400` | `#f2a93b` | Amber as text, icon or line |
| `--tf-accent-soft` | `#fdf0d5` | `rgba(242, 169, 59, 0.14)` | Tinted background under `accent-text` |
| `--tf-control` | `#0e1a2b` | `#d9dee5` | Switch that is on, chosen option, bar |
| `--tf-on-control` | `#ffffff` | `#0e1a2b` | Mark and text over `control` |
| `--tf-focus` | `#2563eb` | `#93c5fd` | Keyboard focus ring |

<!-- /cores -->

- **Amber is the main action**, one per screen: Save, Apply, Turn on. The other buttons stay neutral.
- **Over amber, the text is always `--tf-on-accent`**, the navy, in both themes. White over amber cannot be read.
- **Amber as text is `--tf-accent-text`**, not `--tf-accent`: in the light theme, bright amber over white cannot be read.
- **A switch that is on and a chosen option use `--tf-control`**, navy in the light theme and silver in the dark one. Amber
  stays free for the button, and teal for the status.

### Status

<!-- cores:estado -->

| Variable | Light | Dark | What for |
|---|---|---|---|
| `--tf-ok` | `#0f766e` | `#1fb6a6` | Online and success text |
| `--tf-ok-solid` | `#0e9384` | `#1fb6a6` | Online and success dot or bar |
| `--tf-ok-bg` | `#e3f5f1` | `rgba(31, 182, 166, 0.12)` | Success notice background |
| `--tf-ok-border` | `#a5dcd3` | `#1c5a55` | Success notice outline |
| `--tf-warn` | `#8a4b08` | `#fbbf24` | Warning text |
| `--tf-warn-solid` | `#c27a0e` | `#f2a93b` | Warning dot or bar |
| `--tf-warn-bg` | `#fef3e2` | `rgba(245, 158, 11, 0.14)` | Warning notice background |
| `--tf-warn-border` | `#f2d09a` | `#6a4d14` | Warning notice outline |
| `--tf-danger` | `#b42318` | `#f87171` | Text of an error and of a destructive action |
| `--tf-danger-solid` | `#c8291d` | `#cf3a3a` | Background of the button that confirms the danger |
| `--tf-on-danger` | `#ffffff` | `#ffffff` | Text over `danger-solid` |
| `--tf-danger-bg` | `#fdecea` | `#3a1714` | Error notice background |
| `--tf-danger-border` | `#f2b8b2` | `#7c2b26` | Error notice outline |
| `--tf-info-bg` | `#e8f1fb` | `#132538` | Information notice background |
| `--tf-info-border` | `#b9d2f3` | `#24446e` | Information notice outline |

<!-- /cores -->

- **Teal means online or "it worked".** Outside charts, do not use it for anything else.
- **Never rely on color alone.** Write the word too ("Offline", "Low water"): people who cannot tell the colors apart need it.
- **The `-solid` variables are for shapes** (dot, bar, button background). For text, use the one with no suffix.

### Charts

<!-- cores:dados -->

| Variable | Light | Dark | What for |
|---|---|---|---|
| `--tf-data-1` | `#c27a0e` | `#f2a93b` | First series |
| `--tf-data-2` | `#0e9384` | `#1fb6a6` | Second series |
| `--tf-data-3` | `#2563eb` | `#93c5fd` | Third series |
| `--tf-data-4` | `#808a99` | `#6a7a93` | Comparison, previous period |

<!-- /cores -->

Tell the series apart by the stroke too (solid and dashed) or by a label. Keep red for errors: in a chart, a red
line looks like a fault.

## Type, spacing and corners

| What | Value | Variable |
|---|---|---|
| Typeface | IBM Plex Sans, falling back to the system's | `--tf-font-sans` |
| Code, key and MAC typeface | IBM Plex Mono, falling back to the system's | `--tf-font-mono` |
| Body text | 15 px, 22 px line | |
| Supporting text | 13 px, 20 px line; nothing smaller | |
| Text field | 16 px; below that, the iPhone zooms the page on a tap | |
| Button and field height | 44 px, for the finger | |
| Spacing | 4, 8, 12, 16, 20, 24 and 32 px | `--tf-space-1` to `--tf-space-6`, and `--tf-space-8` |
| Corners | 4 px on a bar, 8 px on a button and a field, 12 px on a card | `--tf-radius-s`, `--tf-radius`, `--tf-radius-l` |
| Badge, switch | fully round | `--tf-radius-full` |
| Shadow | card; what floats over the page | `--tf-shadow-1`, `--tf-shadow-2` |
| Keyboard focus | a ring of two colors, as a `box-shadow` | `--tf-focus-ring` |

**The typeface comes from `thingface-fonts.css`:** IBM Plex Sans in the weights 400, 500 and 600 and IBM Plex Mono in 400, with
the Latin characters. The browser downloads only the weights the page uses, 15 to 25 KB each, and may download them again
every time the page opens, because the interface runs isolated. If yours is often opened over mobile data, leave the typeface
out: without that file, the page
uses the system's typeface, and that is fine: the colors do most of the work. A font from another address, such as Google
Fonts, does not load ([The interface inside the CSP](ui-na-csp.md)).

## The ready-made components

`thingface-ui.css` brings only classes, no JavaScript. If you would rather copy, take the whole file, or the first
block (the page) and the ones you use.

| Class | What it is |
|---|---|
| `tf-page` | The page's column, with margins and the space between cards |
| `tf-card`, `tf-grid`, `tf-row` | Card; grid that becomes one column on a phone; row with something at each end |
| `tf-title`, `tf-heading`, `tf-muted`, `tf-value`, `tf-mono` | Title, card title, supporting text, large number, code |
| `tf-button`, with `tf-button-primary`, `tf-button-danger` or `tf-button-danger-solid` | Neutral, main and danger button, and the one that confirms the danger |
| `tf-field`, `tf-label`, `tf-input`, `tf-range`, `tf-error` | Labelled field, input, slider, the field's error |
| `tf-switch` | On/off switch: `<input type="checkbox" role="switch" class="tf-switch">` |
| `tf-segmented` | One choice among a few: buttons with `aria-pressed`, which your page changes on a click |
| `tf-badge`, with `tf-badge-ok`, `tf-badge-warn` or `tf-badge-danger` | Status badge, with the dot |
| `tf-note`, with `tf-note-ok`, `tf-note-warn` or `tf-note-danger` | Boxed notice; with no suffix, information |
| `tf-meter`, with `tf-meter-ok`, `tf-meter-warn` or `tf-meter-danger` | Level bar: `<div class="tf-meter"><i style="width: 40%"></i></div>` |

A card with a switch:

```html
<section class="tf-card">
  <div class="tf-row">
    <div>
      <h2 class="tf-heading" id="t-pump">Irrigation pump</h2>
      <p class="tf-muted">Off</p>
    </div>
    <input class="tf-switch" type="checkbox" role="switch" aria-labelledby="t-pump">
  </div>
</section>
```

One choice among a few, with the click:

```html
<div class="tf-segmented" id="mode" role="group" aria-label="Mode">
  <button type="button" aria-pressed="true">Automatic</button>
  <button type="button" aria-pressed="false">Manual</button>
</div>
```

```js
const mode = document.getElementById('mode');
mode.addEventListener('click', (e) => {
  const chosen = e.target.closest('button');
  if (chosen) for (const b of mode.children) b.setAttribute('aria-pressed', String(b === chosen));
});
```

## With your brand's color

You can keep the whole set and change only the action color. Redefine the variables in a CSS of your own, loaded after.
**Repeat all of them in the three blocks**, even the ones that are the same in both themes: one missing from a dark block
goes back to amber in the dark theme.

```css
:root {
  --tf-accent: #6d28d9; --tf-accent-hover: #5b21b6; --tf-on-accent: #ffffff;
  --tf-accent-border: #6d28d9; --tf-accent-text: #6d28d9; --tf-accent-soft: #ede9fe;
}
@media (prefers-color-scheme: dark) {
  :root:not([data-theme="light"]) {
    --tf-accent: #6d28d9; --tf-accent-hover: #5b21b6; --tf-on-accent: #ffffff;
    --tf-accent-border: #a78bfa; --tf-accent-text: #c4b5fd; --tf-accent-soft: #2e1f52;
  }
}
:root[data-theme="dark"] {
  --tf-accent: #6d28d9; --tf-accent-hover: #5b21b6; --tf-on-accent: #ffffff;
  --tf-accent-border: #a78bfa; --tf-accent-text: #c4b5fd; --tf-accent-soft: #2e1f52;
}
```

Check the contrast of what you change: at least 4.5 to 1 for text and 3 to 1 for the outline of a field, a switch and the
main button. This guide's colors already pass in those cases. The outline of the other buttons is lighter on purpose:
their text is what identifies them.

**Use the colors, not ThingFace's identity.** The ThingFace name and logo do not go in your interface, and it must not
imitate the service's screens, such as the sign-in one. People need to know that the screen belongs to your product.

## With the board offline

The interface opens from the cloud's copy even with the board turned off, so it may look alive. ThingFace tells the person
for you: the portal, the app, the guest link and the public page show, **above the interface**, a strip that says the device
is offline and, except on the public page, since when. You do not need to write that notice, nor put it on your page: the
person would see two.

What only your interface can do stays with it:

- **disable the controls**, because no command reaches the board;
- **mark the values that are now old**, for example with `tf-muted` or with the time of the last reading.

```js
const update = () => {
  const can = dev.state === 'online' && dev.user.canSend; // a reader only watches
  for (const c of document.querySelectorAll('button, input')) c.disabled = !can;
};
dev.on('state', update);
dev.on('user', update);
update(); // the state right now
```

The strip does not show in two cases. There, the notice is your page's:

- **in the [local mode](modo-local.md)**, where the board itself serves the page and nothing of ThingFace is around it;
- **in an application with several devices**, where only your page can show which one is offline.

With `dev.transport === 'local'`, the page knows it is in the local mode.

## Before publishing

- Open the interface in the portal and in the app, in the light and in the dark theme.
- Change the theme with the page open: everything changes, with no reload.
- Look for colors written by hand (`#fff`, `black`) in your CSS and SVGs. They are the ones that vanish in one of the themes.
- Turn the board off: the controls are disabled, and ThingFace's strip shows above the interface.
- Look at it on a screen 360 px wide: nothing scrolls sideways.

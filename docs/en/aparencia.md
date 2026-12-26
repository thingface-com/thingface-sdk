<!-- pt-BR: 80bdded940cc2c4e -->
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
| `thingface-ui@1.0.1` | Always the same bytes | When nothing may change without you seeing it first |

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
- **Do not use the `#` of the address for your own screens.** It brings the theme and may bring more, as in `#theme=dark&route=…`: that is
  why the code above looks only for `theme=`. For the back and F5 to respect your screens, use the [route](rota.md).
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

## The menu on a phone

If your interface has more than one screen, this is the ThingFace app's menu, adapted to it: a floating bar at the bottom, shaped
like a pill, with the content passing behind it. The tab in use is an amber pill with an icon and a name; the others show only
the icon. On a tap, the pill slides to the new tab.

It does not compete with the app's own menu, which goes away when a device's interface opens.

- **Two to four tabs.** With a single screen, there is no menu. With more, join screens.
- **Short names**, of one word: "Panel", "History", "Settings".
- **The bar takes the width of the screen**, with a 16 px margin on each side, up to 480 px. In the app, it shares the row with a
  "+" button, for pairing. Your interface does not need it, unless people register items in it
  ([the measures of the "+"](#the-plus-button-if-there-is-something-to-add)).
- **Avoid** a bar stuck to the bottom, from edge to edge.

### The menu's code

It needs `thingface-tokens.css`. The style, in the `<head>`, after ThingFace's files:

```html
<style>
  .menu {
    --tabs: 3; --bar: min(100vw - 32px, 480px); --room: calc(var(--bar) - 12px - 2px * var(--tabs));
    /* the tab in use: 162 px, or less if the others would get under 48 */
    --pill: max(var(--room) / var(--tabs), min(162px, var(--room) - 48px * (var(--tabs) - 1)));
    --other: calc((var(--room) - var(--pill)) / (var(--tabs) - 1));
    --slide: .4s cubic-bezier(.34, 1.2, .64, 1);
    position: fixed; inset: auto 0 0; z-index: 10; display: flex; justify-content: center;
    padding: 36px 0 max(20px, env(safe-area-inset-bottom)); pointer-events: none; /* the device's gesture area */
    background: linear-gradient(to top, var(--tf-bg) 38%, transparent);
  }
  .menu-bar {
    position: relative; display: flex; gap: 2px; width: var(--bar); height: 64px; padding: 5px;
    border: 1px solid var(--tf-border); border-radius: 32px; background: var(--tf-surface);
    box-shadow: var(--tf-shadow-2); box-sizing: border-box; pointer-events: auto;
  }
  @supports (color: light-dark(#000, #fff)) {
    .menu-bar {
      border-color: light-dark(var(--tf-border), var(--tf-border-strong)); background: light-dark(#ffffff, #1c283b);
      box-shadow: 0 12px 32px light-dark(rgba(16, 26, 44, .14), rgba(2, 6, 14, .34)),
        0 2px 6px light-dark(rgba(16, 26, 44, .08), rgba(2, 6, 14, .18));
    }
  }
  .menu-pill {
    position: absolute; top: 5px; left: 5px; width: var(--pill); height: 52px; border-radius: 26px;
    background: var(--tf-accent); transition: transform var(--slide);
    transform: translateX(calc(var(--at, 0) * (var(--other) + 2px)));
  }
  .menu-bar button {
    position: relative; flex: none; display: flex; align-items: center; justify-content: center;
    width: var(--other); height: 52px; padding: 0; border: 0; border-radius: 26px; background: none;
    color: var(--tf-text-muted); font: 600 14px/20px var(--tf-font-sans); cursor: pointer;
    -webkit-tap-highlight-color: transparent; transition: width var(--slide), color .2s;
  }
  .menu-bar button[aria-selected="true"] { width: var(--pill); color: var(--tf-on-accent); }
  .menu-bar button:focus-visible { outline: 2px solid transparent; box-shadow: var(--tf-focus-ring); }
  .menu-bar svg {
    flex: none; width: 24px; height: 24px; fill: none; stroke: currentColor; stroke-width: 2;
    stroke-linecap: round; stroke-linejoin: round; transition: transform .15s;
  }
  .menu-bar button:active svg { transform: scale(.86); }
  .menu-bar [aria-selected="true"] svg { fill: currentColor; fill-opacity: .24; }
  /* only the tab in use shows its name, at the end of the way; a screen reader says them all */
  .menu-bar span {
    max-width: 0; overflow: hidden; white-space: nowrap; text-overflow: ellipsis; opacity: 0;
    transition: max-width var(--slide), margin var(--slide), opacity .1s;
  }
  .menu-bar [aria-selected="true"] span {
    max-width: calc(var(--pill) - 52px); margin-left: 8px; opacity: 1;
    transition: max-width var(--slide), margin var(--slide), opacity .15s .25s;
  }
  /* the end of the page stops above the menu */
  body { padding-bottom: calc(100px + max(20px, env(safe-area-inset-bottom))); }
  /* the incoming screen starts outside: without this cut, a phone widens the page and the bar jumps */
  .screens { overflow-x: clip; }
  .menu-enter { animation: menu-enter .3s ease-out; }
  @keyframes menu-enter { from { opacity: 0; transform: translateX(var(--from)); } }
  @media (prefers-reduced-motion: reduce) {
    .menu *, .menu-enter { animation: none !important; transition: none !important; }
  }
</style>
```

The screens and the menu, in the `<body>`. `.screens` wraps all the screens, goes from one edge of the window to the other and
leaves the menu out. If you change the number of tabs, change the style's `--tabs` too:

```html
<div class="screens">
  <div class="tf-page" id="p-home" role="tabpanel" aria-labelledby="t-home">…</div>
  <div class="tf-page" id="p-history" role="tabpanel" aria-labelledby="t-history" hidden>…</div>
  <div class="tf-page" id="p-settings" role="tabpanel" aria-labelledby="t-settings" hidden>…</div>
</div>

<div class="menu">
  <div class="menu-bar" role="tablist" aria-label="Menu">
    <div class="menu-pill" role="presentation"></div>
    <button type="button" role="tab" id="t-home" aria-controls="p-home" aria-selected="true">
      <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 11l8-7 8 7v9h-5v-6H9v6H4z"/></svg>
      <span>Panel</span>
    </button>
    <button type="button" role="tab" id="t-history" aria-controls="p-history" aria-selected="false" tabindex="-1">
      <svg viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 2"/></svg>
      <span>History</span>
    </button>
    <button type="button" role="tab" id="t-settings" aria-controls="p-settings" aria-selected="false" tabindex="-1">
      <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 8h8m4 0h4M4 16h4m4 0h8"/><circle cx="14" cy="8" r="2"/><circle cx="10" cy="16" r="2"/></svg>
      <span>Settings</span>
    </button>
  </div>
</div>
```

And the change of screen, in the `<script type="module">` at the end of the `<body>`, **before** `connect()`. If you change the tabs, change
`routes` too. If your script already imports the lib as `tf`, do not repeat the first line:

```js
import * as tf from '/_devui/v1.js';
const routes = ['', 'history', 'settings']; // each tab's route, in the tabs' order; '' is the first
const bar = document.querySelector('.menu-bar');
const tabs = [...bar.querySelectorAll('[role="tab"]')];
const scrolls = tabs.map(() => 0); // each screen goes back to where it was
let at = 0;
function open(i) {
  if (i === at) return;
  scrolls[at] = window.scrollY;
  tabs.forEach((tab, n) => {
    tab.setAttribute('aria-selected', String(n === i));
    tab.tabIndex = n === i ? 0 : -1;
    document.getElementById(tab.getAttribute('aria-controls')).hidden = n !== i;
  });
  const panel = document.getElementById(tabs[i].getAttribute('aria-controls'));
  panel.style.setProperty('--from', i > at ? '36px' : '-36px'); // comes in from the side the pill went to
  panel.classList.add('menu-enter');
  bar.style.setProperty('--at', i);
  at = i;
  window.scrollTo(0, scrolls[i]);
}
const go = (i) => tf.route ? tf.route.go(routes[i], { title: tabs[i].textContent.trim() }) : open(i);
const show = (route) => {
  const i = routes.indexOf(route);
  if (i < 0) return tf.route.go('', { mode: 'replace' }); // unknown route: the first tab
  open(i);
};
tf.route?.on(show);
show(tf.route?.current ?? '');
tabs.forEach((tab, i) => tab.addEventListener('click', () => go(i)));
bar.addEventListener('keydown', (e) => { // the arrow keys change tab
  const step = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
  if (!step) return;
  go((at + step + tabs.length) % tabs.length);
  tabs[at].focus();
});
```

If a screen has to refresh when it opens, do it at the end of the `open` function.

**`routes` gives each tab an address.** With it, the browser's back and F5 and Android's back respect the open tab, and people can create a
shortcut to it on the phone's home screen. Where the lib does not have this feature, the menu changes tabs just the same. The shortcut's icon and
the screens inside a tab are in [Route](rota.md).

### The menu's measures

| What | Value |
|---|---|
| Bar | 64 px high, 32 px corners, 1 px outline |
| Position | 16 px on each side and 20 px to the end of the screen, or the device's gesture area, if it is larger |
| Tab in use | 162 × 52 px, 26 px corners |
| Other tabs | share what is left, with 2 px between them; never under 48 px |
| Icon and name | 24 px icon, 8 px between the two, name in 14 px at weight 600 |
| Fade behind the bar | from the page's background to transparent, going 36 px above it |
| The pill's movement | 0.4 s, with a slight bounce; the name shows in the last third |
| The screen's entrance | 0.3 s, coming 36 px from the side the pill went to |
| Icon under the finger | shrinks to 0.86 |

| Color of | Light | Dark |
|---|---|---|
| Bar's background | `#ffffff` | `#1c283b` |
| Bar's outline | `--tf-border` | `--tf-border-strong` |
| Tab in use | `--tf-accent` | `--tf-accent` |
| Icon and name over it | `--tf-on-accent` | `--tf-on-accent` |
| Icon of the others | `--tf-text-muted` | `--tf-text-muted` |

The bar's background in the dark theme is a shade of its own, with no variable: that is why the code spells it out. The icon of
the tab in use is filled with 24% of its own color.

- **The menu's amber says where the person is.** The screen's main button stays amber, and there is still only one.
- **A notice on a tab** is a 12 px dot at the icon's corner, counting a 2 px outline: `--tf-accent` with an outline in the bar's
  color or, with the tab in use, `--tf-on-accent` with a `--tf-accent` outline. Say the reason in the button's `aria-label`
  too, after the name.
- **People who asked their phone for less motion** get a direct change; the code already does it.
- **Dragging a finger to change screens** exists in the app and is not in this code. If you build it, leave the 32 px at each
  edge free, since they belong to the system's back gesture, and keep it off sliders.

### The plus button, if there is something to add

Only for an interface where people register items, such as schedules or sensors. It is a 64 px circle, 10 px from the bar, with
the bar's background, outline and shadow, and a 26 px "+" in `--tf-accent-text`. The bar loses 74 px of width:
`--bar: min(100vw - 106px, 480px)`. It needs `pointer-events: auto`, because `.menu` lets touches through.

## Screen patterns on a phone

Most people open the interface on a phone. These are the ThingFace app's patterns that suit any device interface. The pieces are
the [ready-made ones](#the-ready-made-components), except the filter chips, whose code is below.

### The order of the screen

1. **Notices**, if there are any.
2. **The state right now**: what the device is doing and the main reading.
3. **The controls** used the most.
4. **The rest**: schedule, history, settings.

- **A notice is never hidden behind a tap.** With more than one, all of them show, the most serious first. Each says what happened,
  what the person can do and, if there is one, brings the button that solves it.
- **What almost nobody uses stays folded**, in an "Advanced" at the end. If something in there is on, show it outside: people need
  to know.
- **Many settings become an index**: one row per subject, with an icon, a name and a summary of what is inside. Each row opens its
  own screen.

### Screen, window or sheet

| Use | When | Example |
|---|---|---|
| Screen | there is a field to fill in, or something to read before deciding | editing a schedule |
| Window, in the center | a yes or no question | deleting the history |
| Sheet, which comes up from the bottom | choosing among a few options | what to do with an item of the list |

Open one at a time, and leave a visible button to close each one.

### Choosing and filtering

- **A switch** for what turns on and off right away, with no "Save". If the command fails, the switch goes back and the screen says
  why.
- **`tf-segmented`** for two or three options with short names.
- **A list of options**, one per row and with a sentence of explanation, when the person needs to understand how they differ.
- **Chips in a row that scrolls sideways** to filter a list by more than three subjects. Let the last one show cut off: that is what
  says there is more.

```html
<div class="chips" role="group" aria-label="Filter the history">
  <button type="button" aria-pressed="true">All</button>
  <button type="button" aria-pressed="false">Temperature</button>
  <button type="button" aria-pressed="false">Humidity</button>
  <button type="button" aria-pressed="false">Alarms</button>
  <button type="button" aria-pressed="false">Power</button>
</div>
```

```css
.chips { display: flex; gap: 8px; overflow-x: auto; padding: 4px; scrollbar-width: none; }
.chips button {
  flex: none; min-height: 44px; padding: 0 16px; border: 1px solid var(--tf-border-control);
  border-radius: 22px; background: transparent; color: var(--tf-text-muted); font: 600 14px/20px var(--tf-font-sans);
}
.chips button[aria-pressed="true"] { border-color: var(--tf-control); background: var(--tf-control); color: var(--tf-on-control); }
.chips button:focus-visible { outline: none; box-shadow: var(--tf-focus-ring); }
```

The click is the same as `tf-segmented`'s.

### Actions that delete or stop something

- The button says the action: "Delete the history", never "Yes" or "OK". The question says what is lost and whether it can be undone.
- The dangerous button is red (`tf-button-danger-solid`), never the amber of the main action.
- **What is locked stays in sight**, disabled, with the reason written and where to unlock it.

### Loading, empty and failed

- **A failure is not empty.** "No records" only when the board answered that there are none. If the reading failed, say so, offer "Try
  again" and keep what was already on the screen, with its time.
- **Empty explains** what will show there, and when.
- **One part that fails does not take down the rest** of the screen.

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

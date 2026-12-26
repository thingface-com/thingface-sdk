<!-- pt-BR: 8a240ad49b4901aa -->
<!-- The links follow the site's convention: they are written from docs/ (the pt-BR page's folder), not from docs/en/, as the site and tools/devui_docs.py resolve them; on GitHub some of them do not open. -->
# Route: the back, the address and the shortcut inside your interface

If your interface has more than one screen, it can tell ThingFace which one is open. That information is the **route**, a short path such as
`schedule/2`. You change a small part of the page's code; the firmware does not change.

What people get:

- **In the browser**, back and forward go through your interface's screens, and F5 returns to the same screen.
- **A copied address** opens straight on that screen, for whoever has access to the device.
- **In the app**, Android's back goes back one screen at a time, instead of leaving the device.
- **On the phone's home screen**, people can create a shortcut to a screen, with the name and the icon you suggest.

**It already works in the browser. In the app, it arrives in the next Google Play version.** You can publish your interface with a route now: when that
version is out, it gets the back and the shortcuts with nothing to change.

It is optional. An interface with no route goes on working as before, and the app offers only the device's shortcut.

## In two steps

1. In the page's `<script type="module">`, import the whole lib and take its route:

   ```js
   import * as tf from '/_devui/v1.js';

   // where the lib has no route, the same thing in the page's memory only
   const route = tf.route ?? { current: '', go(r) { this.current = r; show(r); }, on() {} };
   ```

   Write `import * as tf`, never `import { route }`: where the lib is old, the second one stops the whole page.

2. Let a single function, `show(screen)`, draw the screens, and connect it **before** `connect()`. From then on, each tap that changes screens
   calls `route.go`:

   ```js
   route.on(show); // a tap, the back and the forward all come through here
   show(route.current); // the screen the address or the shortcut asked for
   ```

The whole page, with three screens, to copy. The times are written in it; yours come from the board:

```html
<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Watering</title>
</head>
<body>
<section id="home">
  <h1>Watering</h1>
  <button type="button" data-to="schedule">See the schedule</button>
</section>
<section id="schedule" hidden>
  <h1>Schedule</h1>
  <button type="button" data-to="schedule/1">06:00</button>
  <button type="button" data-to="schedule/2">18:30</button>
</section>
<section id="editor" hidden>
  <h1>Time <span id="which"></span></h1>
  <button type="button" id="close">Close</button>
</section>

<script type="module">
import * as tf from '/_devui/v1.js';

// where the lib has no route, the same thing in the page's memory only
const route = tf.route ?? { current: '', go(r) { this.current = r; show(r); }, on() {} };

// each screen's name, for the shortcut
const name = (screen) => screen === '' ? null : screen === 'schedule' ? 'Schedule' : 'Time ' + screen.split('/')[1];
const goTo = (screen, mode) => route.go(screen, { mode, title: name(screen) });

function show(screen) { // the route, such as 'schedule/2'; '' is the first screen
  const item = /^schedule\/(\d+)$/.exec(screen);
  const section = screen === '' ? 'home' : screen === 'schedule' ? 'schedule' : item ? 'editor' : null;
  if (!section) return goTo('', 'replace'); // a route this page does not know
  for (const s of document.querySelectorAll('section')) s.hidden = s.id !== section;
  if (item) document.getElementById('which').textContent = item[1];
}

route.on(show); // a tap, the back and the forward all come through here
show(route.current); // the screen the address or the shortcut asked for

document.addEventListener('click', (e) => {
  const button = e.target.closest('[data-to]');
  if (button) goTo(button.dataset.to);
});
document.getElementById('close').addEventListener('click', () => goTo('schedule', 'back'));

const dev = await tf.connect(); // only after the first screen is ready
</script>
</body>
</html>
```

**A route has no slash at the start:** `'schedule'`, `'schedule/2'`, and `''` for the first screen. Only in the address does it show one, as in
`#r=/schedule/2`; ThingFace is the one that adds it and takes it off.

A larger example, with the data coming from the board, an editor that saves, icons and the theme, is in
[`examples/rotas`](../examples/rotas/README.md) (its texts are in Portuguese).

## Opening, changing and closing a screen

`route.go(path, { mode, title, icon })` changes the screen at once: when it returns, `route.current` already is the new route and the functions
given to `route.on` have already run. `mode` says what happens to the back:

| `mode` | What it does | When to use it |
|---|---|---|
| `'push'` (the default) | Opens a new step. The back brings the previous screen | The person tapped to go to another screen |
| `'replace'` | Changes the screen in the current step. The back does not go through the one that left | The change was not the person's request, as with an unknown route |
| `'back'` | Returns to the nearest step that has that route. If there is none, it acts as `'replace'` | Closing something that was opened: an editor, a window, an item that was deleted |

**Why close with `'back'`.** The person opened the schedule, tapped a time and closed the editor:

| How the editor closes | The steps that stay | The back, from the schedule |
|---|---|---|
| `goTo('schedule', 'back')` | home, **schedule** | goes home, as expected |
| `goTo('schedule')` | home, schedule, time 2, **schedule** | reopens the editor they have just closed |

`'back'` also serves whoever came straight into the editor, by an address or a shortcut. There is no schedule behind it then, and a
`history.back()` would leave the device.

Count on this:

- **In the browser, the forward may reopen a closed editor.** On entering, load the data of now, not the earlier one.
- **The back closes the editor without asking**, and the page cannot stop it. If losing what was typed is serious, keep a draft.
- **Saved? Check the screen before closing.** While the board answers, the person may have gone elsewhere:

  ```js
  const path = route.current;
  const answer = await dev.request({ save: time });
  if (answer?.ok && route.current === path) goTo('schedule', 'back');
  ```

- **The same route again opens no step.** It only changes the name and the icon, and the functions of `route.on` do not run.

### When a push opens no step

So that an interface never traps a person on a screen, ThingFace turns `push` into `replace` in three cases. The screen changes just the same;
only the back does not go through it:

- **with no recent tap of the person**: a `route.go` fired by a timer, by a message of the board or some seconds after the tap;
- **up to 1 second after** the person goes back or forward;
- **after 10 steps in 10 seconds.**

## The name and the icon

In the app, the device's menu has **Create shortcut**. With a screen of your interface open, other than the first one, it also has **Create
shortcut to this screen**. The person sees a preview, may change the name and confirms. Your page does not open that menu nor learns of the
shortcut.

### The device's icon

One line in the `<head>` of `index.html`, and a file in the `web/` folder:

```html
<link rel="icon" href="icons/app.png">
```

It works even in an interface that uses no route. Without it, the shortcut gets ThingFace's icon. Write the line in `index.html` itself: the
app reads the published file, and does not see what a script adds later.

### A screen's name and icon

They go in `route.go`. In the page above, the function `goTo` sets them; with the icons, it becomes:

```js
const icons = { schedule: 'icons/schedule.png' };
const goTo = (screen, mode) => route.go(screen, { mode, title: name(screen), icon: icons[screen] });
```

- **Every `route.go` carries the name, `'replace'` and `'back'` included.** A `route.go` with no `title` leaves the screen with no name, and its
  shortcut gets the device's name. With a function like `goTo`, it is set in a single place.
- **On opening, the page does not need to name the screen.** Opened by a shortcut, it already starts with the name and the icon you gave when the
  shortcut was created. Opened by an address, in the browser, it has no name until the next `route.go`, and none is missed: there is no shortcut there.
- **If the name changed with the screen open**, as that of a time the board has just changed, call `goTo(route.current)`: the route is the same, and only the
  name and the icon change. Do it only when the name changes, not at each message, and never inside `show()`: where the lib has no route, the
  two functions would call each other without end.
- **With no `icon`**, the device's icon is used.
- **Start the name with what tells the screen apart.** About 10 characters fit under an icon. `title` takes up to 60; above that, the
  whole name is ignored, with no error. If it comes from data, cut it first.
- **Do not put in the name what cannot be in plain sight** on the phone's home screen.

### The icon's measures

| What | Rule |
|---|---|
| Format | A square PNG. SVG, ICO, `data:` and outside addresses are ignored |
| Side | from 96 to 512 px; 192 px is a good measure |
| Size | up to 64 KB. A simple drawing of 192 px takes 2 or 3 KB |
| Path | relative to `index.html`, inside the `web/` folder, with no `/` at the start: `icons/schedule.png` |
| File name | unaccented letters, numbers, `.`, `_` and `-`; up to 100 characters with the folders |

The app puts the whole drawing in the middle of a white background and adds a ThingFace mark at the bottom right corner. Fill the drawing's
background with a color and leave nothing important in that corner. A file outside the rules is ignored, with no error.

## The rules

### A route only shows a screen, it never acts

**This is the most important point.** An address with a route may come in a message, from someone else. Opening it must not turn on, open, delete
or save anything: the action always waits for a tap on the screen.

- Right: `gate` shows the gate's screen, with the "Open" button.
- Wrong: `gate/open` opens the gate.
- Right: `schedule/2/delete` shows the question "Delete this time?". Only the button deletes.

ThingFace has no way to check this. The guarantee is your code: inside `show(screen)`, no `dev.send` and no `dev.request` that changes anything.
The same goes for the whole page: loading it acts on nothing, not when it opens, not after the data arrives, not at a route.

The app may load your page before the tap and keep it ready, out of sight. While `tf.visible?.current` is `false`, pause video, animation and
repeated reading; `tf.visible?.on((visible) => …)` tells you when to stop and when to take them up again.

### No secret in the route

It stays in the address, in the browser's history and in the shortcut. A password, a token and personal data do not go in it, nor in `title`. The
route gives no access to anything either: whoever opens the address needs access to the device, as always.

### The form of a route

- It does not start with `/` and has up to 255 characters. The empty route, `''`, is the first screen.
- In a route put together at run time, one slash in front is accepted and means the same, but `current` and `on` give it without the slash. Two
  (`//x`) throw `INVALID`. Always prefer it without the slash: the in-memory stand-in, the one after `??`, does not remove it.
- Unaccented letters, numbers, `-`, `_`, `.` and `/` are fine. A space, an accent, quotes and the signs `# & ? < > \` do not go in as they are. Pass
  each part that comes from data through `encodeURIComponent`, and read it back with `decodeURIComponent`:

  ```js
  goTo('sensor/' + encodeURIComponent('Café’s tank'));
  ```

- **`decodeURIComponent` throws an error** on a code that forms no character, as in `sensor/%FF`, which is a valid route. Put it in a
  `try`/`catch` and treat the failure as an [unknown route](#the-unknown-route). Without it, such an address stops the page before `connect()`.
- **Prefer a number to a name:** `sensor/3` still holds if the person renames the sensor.
- A route or a `mode` out of form makes `route.go` throw an error with the code `INVALID`, and the screen does not change.

### The unknown route

A route may come from an old address, from a shortcut created before you changed the interface, or typed by hand. When `show` does not recognize
it, go to the first screen with `'replace'`, as in the code above. A screen that left the interface may lead to the one that took its place.

### The route that arrives before the data

With F5, an address or a shortcut, the page opens straight on `schedule/2` before the board sends the schedule. Do not conclude that the item
does not exist: wait. This goes before `route.on`:

```js
let schedule = null; // null: the board has sent nothing yet

function showItem(id) {
  const title = document.getElementById('which');
  if (!schedule) { title.textContent = '(waiting for the board…)'; return; }
  const time = schedule.find((x) => String(x.id) === id);
  if (!time) return goTo('schedule', 'back'); // now we know: it was deleted
  title.textContent = time.at;
}
```

In `show()`, change the line that wrote the number to this one. It has to be **the last one of the function**, because it may change screens:

```js
if (item) showItem(item[1]);
```

And this, after `connect()`:

```js
const receive = (m) => {
  if (!Array.isArray(m?.schedule)) return;
  schedule = m.schedule;
  show(route.current); // the screen that was waiting
};
if (dev.lastKnown) receive(dev.lastKnown.data);
dev.on('message', receive);
```

If the screen has fields, fill them only on entering it. Otherwise, each message of the board undoes what the person is typing. The
[example](../examples/rotas/README.md) shows how.

### The window the back should close

With a window open, people expect the back to close only the window. Give it a route of its own. In the HTML, a button inside the editor, and the
window outside it:

```html
<button type="button" id="ask">Delete</button>
```

```html
<dialog id="delete">
  <p>Delete this time?</p>
  <button type="button" id="cancel">Cancel</button>
  <button type="button" id="confirm">Delete the time</button>
</dialog>
```

In `show()`, change the line of `item` to this one, which takes the new route:

```js
const item = /^schedule\/(\d+)(\/delete)?$/.exec(screen);
```

Still in `show()`, open or close the window by the route. This piece comes **before** the line of `showItem`: after it, the window of a time already
deleted would stay open over the schedule.

```js
const box = document.getElementById('delete');
if (item?.[2] && !box.open) box.showModal();
if (!item?.[2] && box.open) box.close();
```

And, outside it, the taps:

```js
document.getElementById('ask').addEventListener('click', () => goTo(`${route.current}/delete`)); // schedule/2/delete
document.getElementById('cancel').addEventListener('click', () => document.getElementById('delete').close());
document.getElementById('delete').addEventListener('close', () => { // by the button, by Esc or by the back
  const [list, id, asking] = route.current.split('/');
  if (asking) goTo(`${list}/${id}`, 'back');
});
document.getElementById('confirm').addEventListener('click', () => {
  // the request to the board goes here; once it confirms:
  goTo('schedule', 'back');
});
```

**To add a piece to the route, write `` `${path}/delete` ``, not `path + '/delete'`.** `devui pack` and the cloud refuse a text in quotes or backticks
that starts with `/` and a letter or a number: to them, it is an [absolute path](ui-na-csp.md#what-the-page-cannot-do). The simulator does not warn you.

### Leave the `#` and the history alone

ThingFace takes care of the history. In an interface with routes, do not use `location.hash = …`, `history.pushState`, `history.back()` or links to
`#something`: each one creates one step more, and the person has to go back twice. Do not read the route from the page's `#` either: it brings the
[theme](aparencia.md#the-light-and-the-dark-theme) and the route of when the page opened, and does not change later.

## If your interface already navigates by the `#`

| Before | After |
|---|---|
| `location.hash = '#/schedule'` | `goTo('schedule')` |
| `addEventListener('hashchange', …)` | `route.on(show)` |
| reading `location.hash` on opening | `show(route.current)` |
| `history.back()` to close | `goTo('schedule', 'back')` |
| `location.replace('#/')` | `goTo('', 'replace')` |

If there are many links `<a href="#/schedule">`, you do not need to change them one by one. This piece turns them into routes:

```js
document.addEventListener('click', (e) => {
  const link = e.target.closest('a[href^="#/"]');
  if (!link) return;
  e.preventDefault(); // without this, the link creates a step of its own
  goTo(link.getAttribute('href').slice(2)); // without the "#/"
});
```

The routes may be the ones you already used, without the `#/` at the start. Take all the old code of the `#` out at once: the two
together give double steps.

## Where it works

| Where the interface opens | Back | Reload on the same screen | Copied address | Shortcut on the phone |
|---|---|---|---|---|
| Browser, with the account | yes | yes | opens on the screen | no |
| Browser, public page | yes | yes | opens on the screen | no |
| Browser, guest link | yes | yes | opens on the first screen | no |
| Browser, product in vault mode | yes | yes | opens on the first screen | no |
| App, with the account | yes | yes | there is none | yes |
| App, guest link | yes | yes | there is none | no |
| [Local mode](modo-local.md), straight from the board | no | no | no | no |

- **An application with several devices** follows the same rows as opening with the account.
- **In the app**, going back by screens and the shortcuts arrive in the next Google Play version. In today's, the interface opens at its first
  screen and the back leaves the device. The arrow in the top bar always leaves the device in one tap.
- **In vault mode**, the address does not carry the route because a screen's name may reveal something. The shortcut exists, and the app warns that
  its name and icon are in plain sight.
- **Where it says "no"**, your interface works just the same: the screens change, and only the history does not exist. The same goes for an old version
  of the lib or of the app. So always leave a button to close or go back inside the page.

## Testing on a computer

The simulator of the [page library](https://github.com/thingface-com/thingface-js) (Node.js 24 or newer) keeps the route in the address, as
ThingFace does. With this guide's example:

```sh
git clone https://github.com/thingface-com/thingface-sdk
git clone https://github.com/thingface-com/thingface-js
cd thingface-js
npm ci
npm run sim -- ../thingface-sdk/examples/rotas/web --device ../thingface-sdk/examples/rotas/device.mjs
```

Open `http://127.0.0.1:8787/`. If the port is taken, put `--port 8791` at the end of the command and open 8791.

**For your own interface**, change the first path to your `web/` folder. `--device` is the simulated board: without it, the board only sends back
what it receives, and a screen that waits for data goes on waiting. Copy the example's [`device.mjs`](../examples/rotas/device.mjs), change the
messages to your board's and pass your file. For a quick try, drop `--device` and write the message in "o dispositivo manda à página" (the device
sends to the page), in the simulator's panel.

Then check:

1. Go through every screen. The end of the address follows, with a slash in front of the route: `#r=/agenda/2`.
2. Go back and forward: the same screen, with no reload of the page.
3. Press F5 on an inner screen and go back: the previous screen is still there.
4. Open an editor, close it by its button and go back: it must not reopen.
5. Copy an editor's address and open it in another tab. Close the editor: the list has to show.
6. Change the end of the address to `#r=/does-not-exist` and press F5: the first screen.
7. Open by its address a screen with a button that acts on something: nothing may happen by itself.
8. Change `tf.route` to `undefined` in the line of `const route` and navigate: the screens have to change just the same. Then undo it.

The log, on the right, shows each change of route and says when a `push` became a `replace` (its texts are in Portuguese). The shortcut and Android's
back do not exist in the simulator: see them in the app.

## Common problems

| What happens | The likely cause |
|---|---|
| The page stays blank, and the console says `does not provide an export named 'route'` | `import { route }` with an old lib. Use `import * as tf` |
| The first screen flashes before the right one | The first `show` only runs after `await connect()`. Put it before |
| F5 always returns to the first screen | The page calls `route.go('')` on opening. On opening, only show `route.current` |
| People have to go back twice | A `location.hash`, a `pushState` or a link to `#…` was left |
| The back reopens the closed editor | It closes with `'push'`. Use `'back'` |
| The back skips a screen | The `push` became a `replace`: see [when that happens](#when-a-push-opens-no-step) |
| `route.go` throws `INVALID` | There is a space, an accent or a `?` in the route. Use `encodeURIComponent` on each part |
| `devui pack` says `caminho absoluto fora de /_devui/` (an absolute path) | A text in quotes or backticks with the slash in front. In a route, write `'schedule'`, not `'/schedule'`; in a piece of one, `` `${path}/delete` ``, not `path + '/delete'` |
| A field is wiped while the person types | The screen is redrawn at each message of the board. Fill the fields only on entering |
| "Create shortcut to this screen" does not show | The open screen is the first one (the route is `''`), or the app is old |
| The shortcut gets the device's name | The last `route.go` had no `title`, or one of more than 60 characters |
| The window stays open over the list | In `show()`, the window's piece is after `showItem`. Put it [before](#the-window-the-back-should-close) |
| The screen stays on "waiting for the board" in the simulator | `--device` with your board's messages is missing |
| The shortcut gets ThingFace's icon | The PNG is outside [the measures](#the-icons-measures), or the path is wrong |
| The wrong theme shows on opening at a screen | The code compares the whole `#` with `#theme=dark`. Use the reading of the [appearance guide](aparencia.md#in-two-steps) |

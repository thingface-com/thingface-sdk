// Tests of the ESPUI adapter's front bridge (F2 T16.2, adapters/espui/web/js/thingface-ws.js), in node with no
// dependency. The scripts are the ones of the bundle the device uploads: tools/pack_espui.py packs the adapter into a
// temporary folder, and the files are read back from the generated header (DVU1, gzip), so ESPUI's controls.js is the
// rewritten one, with its socket named devui-ws. Cases 1 to 6: the bridge alone, in a context of its own with a fake
// window, document and lib (the dynamic import of /_devui/v1.js is the one thing replaced, checked to occur once).
// Case 7: ESPUI's own controls.js of the bundle over the bridge, with a stand-in for Zepto: it connects, draws the
// controls, and the button, the pad, the switch, the number, the text, the select and the slider reach the device;
// the socket closes with the device and ESPUI's timer reconnects it; and no WebSocket of the browser is ever made.
// Case 8: the control: ESPUI's controls.js as web/ keeps it ("/ws") would make one.
//
//     node tests/test_espui_bridge.mjs [PYTHON]       (PYTHON: the interpreter for tools/pack_espui.py)
import { spawnSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import vm from "node:vm";
import { gunzipSync } from "node:zlib";

const ROOT = join(dirname(fileURLToPath(import.meta.url)), "..");
const IMPORT = 'import(new URL("/_devui/v1.js", window.location.href).href)';
const NAME = "devui-ws";
let failures = 0;

function check(cond, what) {
  console.log((cond ? "ok      " : "FALHOU  ") + what);
  if (!cond) failures++;
}

// the bundle: {path: Buffer}, from the header tools/pack_espui.py generates
function bundle() {
  const out = mkdtempSync(join(tmpdir(), "espui-bridge-"));
  try {
    const pythons = [process.argv[2], process.env.PYTHON, "python3", "python"].filter(Boolean);
    let ran = null;
    for (const py of pythons) {
      ran = spawnSync(py, [join(ROOT, "tools", "pack_espui.py"), out], { encoding: "utf8" });
      if (ran.status === 0) break;
    }
    if (!ran || ran.status !== 0) {
      throw new Error(`tools/pack_espui.py não rodou (${pythons.join(", ")}): ${ran && (ran.stdout + ran.stderr)}`);
    }
    const header = readFileSync(join(out, "ThingFaceESPUI", "src", "espui_devui_bundle.h"), "ascii");
    const m = /\bespui_devui_bundle_data\[\](?: DEVUI_IN_FLASH)? = \{([^}]*)\};/.exec(header);
    const c = Buffer.from(m[1].replace(/,/g, " ").trim().split(/\s+/).map((x) => parseInt(x, 16)));
    if (c.toString("latin1", 0, 4) !== "DVU1") throw new Error("o cabeçalho não traz um DVU1");
    const files = {};
    let at = 8;
    const entries = [];
    for (let i = 0; i < c.readUInt16LE(4); i++) {
      const n = c[at];
      const path = c.toString("utf8", at + 1, at + 1 + n);
      at += 1 + n;
      entries.push([path, c.readUInt32LE(at), c.readUInt32LE(at + 4)]);
      at += 12;
    }
    for (const [path, off, len] of entries) files[path] = gunzipSync(c.subarray(at + off, at + off + len));
    return files;
  } finally {
    rmSync(out, { recursive: true, force: true });
  }
}

const FILES = bundle();
const SOURCE = FILES["js/thingface-ws.js"].toString("utf8");
const CONTROLS = FILES["js/controls.js"].toString("utf8");
const ESPUI_URL = "ws://abc.thingface.com:" + NAME; // what controls.js asks for on a page with no port

const tick = () => new Promise((r) => setTimeout(r, 0));
const ticks = async (n = 4) => {
  for (let i = 0; i < n; i++) await tick();
};

function fakeDevice({ failSend } = {}) {
  const handlers = { message: [], state: [] };
  return {
    state: "connecting",
    sent: [],
    on(ev, fn) {
      handlers[ev].push(fn);
      return () => {
        handlers[ev] = handlers[ev].filter((f) => f !== fn);
      };
    },
    send(t) {
      const code = failSend && failSend(t);
      if (code) return Promise.reject(Object.assign(new Error(code), { code }));
      this.sent.push(t);
      return Promise.resolve();
    },
    emit(ev, v) {
      if (ev === "state") this.state = v;
      for (const fn of [...handlers[ev]]) fn(v);
    },
    count: (ev) => handlers[ev].length,
  };
}

// A minimal DOM: elements with attributes and children, a document that dispatches events up the parents, and a
// MutationObserver that reports appended nodes.
function fakeDom() {
  const observers = [];
  class El {
    constructor(tag) {
      this.tagName = tag;
      this.nodeType = 1;
      this.attrs = new Map();
      this.children = [];
      this.parentElement = null;
    }
    hasAttribute(n) {
      return this.attrs.has(n.toLowerCase());
    }
    getAttribute(n) {
      return this.attrs.has(n.toLowerCase()) ? this.attrs.get(n.toLowerCase()) : null;
    }
    setAttribute(n, v) {
      this.attrs.set(n.toLowerCase(), String(v));
    }
    removeAttribute(n) {
      this.attrs.delete(n.toLowerCase());
    }
    querySelectorAll() {
      const out = [];
      const walk = (e) => e.children.forEach((c) => (out.push(c), walk(c)));
      walk(this);
      return out;
    }
    appendChild(c) {
      c.parentElement = this;
      this.children.push(c);
      for (const o of observers) o.cb([{ addedNodes: [c] }]);
      return c;
    }
  }
  const listeners = {};
  const document = {
    documentElement: new El("html"),
    body: new El("body"),
    hidden: false,
    addEventListener(t, fn) {
      (listeners[t] ||= []).push(fn);
    },
    dispatch(t, target) {
      for (const fn of listeners[t] || []) fn({ type: t, target });
    },
  };
  class MutationObserver {
    constructor(cb) {
      this.cb = cb;
    }
    observe() {
      observers.push(this);
    }
  }
  return { El, document, MutationObserver };
}

function load({ connect, storageThrows = true, source = SOURCE } = {}) {
  if (source.split(IMPORT).length !== 2) throw new Error("o import da lib não aparece uma vez em thingface-ws.js");
  const code = source.replace(IMPORT, "__devuiImport()");
  const natives = [];
  class NativeWS {
    constructor(url) {
      this.url = url;
      natives.push(url);
    }
  }
  const dom = fakeDom();
  let imports = 0;
  const sandbox = {
    console: { warn() {}, error() {}, log() {} },
    URL,
    Map,
    DOMException: class extends Error {},
    setTimeout,
    document: dom.document,
    MutationObserver: dom.MutationObserver,
    __devuiImport: () => (imports++, Promise.resolve({ connect })),
  };
  sandbox.window = sandbox;
  sandbox.location = { href: "https://abc.thingface.com/_t/x/", hostname: "abc.thingface.com", port: "" };
  sandbox.WebSocket = NativeWS;
  Object.defineProperty(sandbox, "localStorage", {
    configurable: true,
    get() {
      if (storageThrows) throw new Error("SecurityError");
      return { real: true };
    },
  });
  const ctx = vm.createContext(sandbox);
  vm.runInContext(code, ctx);
  return { win: sandbox, ctx, natives, dom, imports: () => imports };
}

// 1. only ESPUI's socket, by its name, is taken; the lib's own channel and anything else get the browser's WebSocket
{
  const dev = fakeDevice();
  const { win, natives } = load({ connect: async () => dev });
  const espui = new win.WebSocket(ESPUI_URL);
  const first = espui.readyState;
  const withPort = new win.WebSocket("ws://abc.thingface.com:8080" + NAME); // detaches the first, as case 3 says
  new win.WebSocket("wss://abc.thingface.com/_devui/ws");
  new win.WebSocket("ws://abc.thingface.com:/ws");
  check(first === 0 && withPort.readyState === 0 && !natives.some((u) => u.endsWith(NAME)),
    `o socket do ESPUI (${ESPUI_URL}, com porta ou sem) vira o objeto da ponte, em CONNECTING, sem WebSocket do navegador`);
  check(natives.length === 2, "o canal da lib (/_devui/ws) e qualquer outra URL (o /ws antigo) vão para o do navegador");
}

// 2. it opens with the device online, says bwopen:0, and delivers the device's messages as text
{
  const dev = fakeDevice();
  const { win } = load({ connect: async () => dev });
  const ws = new win.WebSocket(ESPUI_URL);
  const got = [];
  let opened = 0;
  ws.onopen = () => opened++;
  ws.onmessage = (e) => got.push(e.data);
  await ticks(2);
  check(opened === 0 && dev.sent.length === 0, "com a placa ainda não online, não abre nem manda nada");
  dev.emit("state", "online");
  check(opened === 1 && ws.readyState === 1 && dev.sent[0] === "bwopen:0", "online: onopen e bwopen:0 à placa");
  dev.emit("message", { type: 210, controls: [] });
  dev.emit("message", "texto");
  check(got[0] === '{"type":210,"controls":[]}' && got[1] === "texto",
    "a mensagem JSON da placa chega como texto (o ESPUI faz o JSON.parse), e o texto como veio");
  ws.send("slvalue:5:3");
  check(dev.sent[1] === "slvalue:5:3", "send da página vai à placa como veio");
  let closed = 0;
  ws.onclose = () => closed++;
  dev.emit("state", "offline");
  dev.emit("state", "reconnecting");
  check(closed === 1 && ws.readyState === 3, "a placa fora: onclose uma vez, CLOSED");
  dev.emit("state", "online");
  check(opened === 1 && dev.count("state") === 0 && dev.count("message") === 0,
    "o objeto fechado não reabre e solta os ouvintes da lib");
}

// 3. a new socket detaches the one before, silently (ESPUI's restart makes one every 5 s while closed)
{
  const dev = fakeDevice();
  const { win } = load({ connect: async () => dev });
  const a = new win.WebSocket(ESPUI_URL);
  let aEvents = 0;
  a.onopen = a.onclose = () => aEvents++;
  await tick();
  const b = new win.WebSocket(ESPUI_URL);
  let bOpen = 0;
  b.onopen = () => bOpen++;
  await ticks(2);
  dev.emit("state", "online");
  check(aEvents === 0 && a.readyState === 3 && bOpen === 1 && dev.sent.filter((s) => s === "bwopen:0").length === 1,
    "o objeto novo tira o anterior sem evento: um bwopen só");
}

// 4. the lib that fails to load closes the object with 1006, and the next socket asks for it again
{
  let calls = 0;
  const dev = fakeDevice();
  const { win, imports } = load({
    connect: async () => {
      if (++calls === 1) throw new Error("x");
      return dev;
    },
  });
  const ws = new win.WebSocket(ESPUI_URL);
  let code = null;
  ws.onclose = (e) => (code = e.code);
  await ticks(3);
  check(code === 1006 && ws.readyState === 3, "a lib que não carrega: onclose 1006");
  const again = new win.WebSocket(ESPUI_URL);
  let opened = 0;
  again.onopen = () => opened++;
  await ticks(3);
  dev.emit("state", "online");
  check(imports() === 2 && opened === 1 && again.readyState === 1,
    "o socket seguinte pede a lib de novo e abre (a falha não fica guardada)");
}

// 5. the order both ways, and a bwopen the lib refuses: the socket closes (ESPUI makes a new one), unless FORBIDDEN
{
  const dev = fakeDevice();
  const { win } = load({ connect: async () => dev });
  const ws = new win.WebSocket(ESPUI_URL);
  const got = [];
  ws.onmessage = (e) => got.push(e.data);
  await ticks(2);
  dev.emit("state", "online");
  for (let i = 0; i < 200; i++) dev.emit("message", i % 2 ? { n: i } : `t${i}`);
  for (let i = 0; i < 200; i++) ws.send(`nvalue:${i}:16`);
  const want = Array.from({ length: 200 }, (_, i) => (i % 2 ? `{"n":${i}}` : `t${i}`));
  check(JSON.stringify(got) === JSON.stringify(want), "200 mensagens da placa chegam todas, na ordem");
  check(JSON.stringify(dev.sent.slice(1)) === JSON.stringify(Array.from({ length: 200 }, (_, i) => `nvalue:${i}:16`)),
    "200 envios da página saem todos, na ordem, depois do bwopen");

  let refuse = "RATE_LIMITED";
  const busy = fakeDevice({ failSend: (t) => (t === "bwopen:0" ? refuse : null) });
  const l2 = load({ connect: async () => busy });
  const s1 = new l2.win.WebSocket(ESPUI_URL);
  let code = null;
  s1.onclose = (e) => (code = e.code);
  await ticks(2);
  busy.emit("state", "online");
  await ticks(2);
  check(code === 1006 && s1.readyState === 3, "o bwopen recusado (RATE_LIMITED) fecha o socket com 1006");
  refuse = "FORBIDDEN";
  const s2 = new l2.win.WebSocket(ESPUI_URL);
  let closed2 = 0;
  s2.onclose = () => closed2++;
  await ticks(4);
  check(s2.readyState === 1 && closed2 === 0, "FORBIDDEN (leitor sem READER_DATA) não fecha: outro socket daria o mesmo");
}

// 6. the inline handlers of ESPUI's controls: moved to data- and called on the event; anything else left alone
{
  const dev = fakeDevice();
  const { win, dom } = load({ connect: async () => dev });
  const calls = [];
  win.buttonclick = (...a) => calls.push(["buttonclick", ...a]);
  win.padclick = (...a) => calls.push(["padclick", ...a]);
  win.switcher = (...a) => calls.push(["switcher", ...a]);
  const card = new dom.El("div");
  const btn = new dom.El("button");
  btn.setAttribute("onmousedown", "buttonclick(3, true)");
  const pad = new dom.El("a");
  pad.setAttribute("onmouseup", "padclick(CENTER, 5, false)");
  const sw = new dom.El("input");
  sw.setAttribute("onClick", "switcher(7,null)");
  const evil = new dom.El("a");
  evil.setAttribute("onclick", "fetch('x')");
  const other = new dom.El("a");
  other.setAttribute("onclick", "alert(1)");
  [btn, pad, sw, evil, other].forEach((e) => card.appendChild(e));
  dom.document.documentElement.appendChild(card);
  check(!btn.hasAttribute("onmousedown") && btn.getAttribute("data-bw-onmousedown") === "buttonclick(3, true)",
    "o handler do ESPUI sai do atributo on... (a CSP não o vê) e vai para data-bw-");
  check(evil.getAttribute("onclick") === "fetch('x')" && other.getAttribute("onclick") === "alert(1)",
    "o que não é uma chamada do ESPUI com argumentos literais fica como estava");
  dom.document.dispatch("mousedown", btn);
  dom.document.dispatch("mouseup", pad);
  dom.document.dispatch("click", sw);
  dom.document.dispatch("click", evil);
  check(JSON.stringify(calls) === JSON.stringify([["buttonclick", 3, true], ["padclick", 4, 5, false],
    ["switcher", 7, null]]), "o evento chama a função do ESPUI com os argumentos (CENTER é 4), e só ela");
}

// 6b. localStorage: in memory when the origin is opaque, the browser's when it works
{
  const { win } = load({ connect: async () => fakeDevice() });
  win.localStorage.setItem("espuigraphs", "[1]");
  check(win.localStorage.getItem("espuigraphs") === "[1]" && win.localStorage.getItem("x") === null,
    "localStorage em memória na origem opaca");
  const { win: w2 } = load({ connect: async () => fakeDevice(), storageThrows: false });
  check(w2.localStorage.real === true, "com o localStorage do navegador, a ponte não o troca");
}

// A stand-in for Zepto, enough for controls.js: every call chains; val, hasClass and the classes keep a state per
// selector; append keeps the HTML ESPUI draws, so the test can make those elements.
function fakeZepto() {
  const vals = {};
  const classes = {};
  const drawn = [];
  function $(sel) {
    const key = typeof sel === "string" ? sel : "(objeto)";
    const chain = new Proxy(function () {}, {
      get(_, prop) {
        if (prop === "length") return 1;
        if (typeof prop === "symbol") return undefined;
        if (prop === "val") return (v) => (v === undefined ? vals[key] : ((vals[key] = v), chain));
        if (prop === "hasClass") return (c) => (classes[key] || new Set()).has(c);
        if (prop === "addClass") return (c) => ((classes[key] ||= new Set()).add(c), chain);
        if (prop === "removeClass") return (c) => ((classes[key] ||= new Set()).delete(c), chain);
        if (prop === "append") return (h) => (typeof h === "string" && h && drawn.push(h), chain);
        if (prop === "attr") return (n, v) => (v === undefined ? undefined : chain);
        return () => chain;
      },
      apply() {
        return chain;
      },
    });
    return chain;
  }
  return { $, vals, classes, drawn };
}

// The elements of ESPUI's HTML, flat, each with its attributes (the bridge reads only those)
function elementsOf(dom, html) {
  const out = [];
  for (const m of html.matchAll(/<([a-zA-Z]+)((?:\s+[\w-]+(?:='[^']*'|="[^"]*")?)*)\s*\/?>/g)) {
    const el = new dom.El(m[1]);
    for (const a of m[2].matchAll(/([\w-]+)(?:='([^']*)'|="([^"]*)")?/g)) el.setAttribute(a[1], a[2] ?? a[3] ?? "");
    out.push(el);
  }
  return out;
}

async function espuiPage(controlsSource) {
  const dev = fakeDevice();
  const page = load({ connect: async () => dev });
  const z = fakeZepto();
  const timers = [];
  Object.assign(page.win, {
    $: z.$,
    setInterval: (fn) => (timers.push(fn), timers.length),
    clearInterval() {},
    JSON,
    Array,
    Date,
    Math,
    parseInt,
  });
  vm.runInContext(controlsSource, page.ctx);
  return { ...page, dev, z, timers };
}

// 7. ESPUI's controls.js of the bundle over the bridge
{
  const { win, ctx, natives, dom, dev, z, timers } = await espuiPage(CONTROLS);
  vm.runInContext("start()", ctx);
  await ticks();
  check(natives.length === 0 && vm.runInContext("websock.readyState", ctx) === 0,
    "start() do ESPUI: o socket é o da ponte (nenhum WebSocket do navegador)");
  dev.emit("state", "online");
  check(vm.runInContext("websockConnected", ctx) === true && dev.sent[0] === "bwopen:0",
    "a placa online: o ESPUI fica conectado e a placa recebe bwopen:0");
  const controls = [
    { type: 0, id: 0, label: "ESPUI Control", value: "", color: 0, visible: true, enabled: true },
    { type: 3, id: 3, label: "Push Button", value: "Press", color: 1, visible: true, enabled: true },
    { type: 2, id: 5, label: "Pad with center", value: "", color: 2, visible: true, enabled: true },
    { type: 5, id: 7, label: "Switch one", value: "0", color: 3, visible: true, enabled: true },
    { type: 6, id: 9, label: "Slider one", value: "30", color: 3, visible: true, enabled: true },
    { type: 7, id: 16, label: "Numbertest", value: "5", color: 3, visible: true, enabled: true },
    { type: 8, id: 17, label: "Text Test:", value: "a Text Field", color: 3, visible: true, enabled: true },
    { type: 12, id: 18, label: "Select", value: "a", color: 3, visible: true, enabled: true },
  ];
  dev.emit("message", { type: 200, sliderContinuous: false, totalcontrols: controls.length - 1, controls });
  check(z.drawn.length === controls.length - 1, `o ESPUI desenha os ${controls.length - 1} controles da UI da placa`);
  const els = [];
  for (const html of z.drawn) {
    const card = new dom.El("div");
    for (const el of elementsOf(dom, html)) {
      card.appendChild(el);
      els.push(el);
    }
    dom.document.documentElement.appendChild(card);
  }
  const byId = (id) => els.find((e) => e.getAttribute("id") === id);
  check(els.every((e) => [...e.attrs.keys()].every((k) => !k.startsWith("on"))),
    "nenhum atributo on... sobra nos controles desenhados (a CSP recusaria todos)");
  check(byId("sl9") && [...byId("sl9").attrs.keys()].every((k) => !k.startsWith("data-bw-")),
    "o slider não tem handler embutido (o ESPUI o liga pelo Zepto)");
  const before = dev.sent.length;
  z.vals["#num16"] = "42";
  z.vals["#text17"] = "olá, placa";
  z.vals["#select18"] = "b";
  z.vals["#sl9"] = "73";
  dom.document.dispatch("mousedown", byId("btn3"));
  dom.document.dispatch("mouseup", byId("btn3"));
  dom.document.dispatch("mousedown", byId("pc5"));
  dom.document.dispatch("mouseup", byId("pf5"));
  dom.document.dispatch("click", byId("s7"));
  dom.document.dispatch("click", byId("s7"));
  dom.document.dispatch("change", byId("num16"));
  dom.document.dispatch("change", byId("text17"));
  dom.document.dispatch("change", byId("select18"));
  vm.runInContext("sliderchange(9)", ctx); // what the slider's Zepto callback calls (rangeSlider)
  const want = ["bdown:3", "bup:3", "pcdown:5", "pfup:5", "sactive:7", "sinactive:7", "nvalue:42:16",
    "tvalue:olá, placa:17", "svalue:b:18", "slvalue:73:9"];
  check(JSON.stringify(dev.sent.slice(before)) === JSON.stringify(want),
    "botão, pad, chave (liga e desliga), número, texto, seleção e slider chegam à placa, na ordem: " +
      JSON.stringify(dev.sent.slice(before)));
  check(JSON.stringify(vm.runInContext("[UP,DOWN,LEFT,RIGHT,CENTER]", ctx)) === "[0,1,2,3,4]",
    "as constantes do pad na ponte são as do controls.js do ESPUI");

  dev.emit("message", { type: 104, id: 9999, value: "1234" }); // UPDATE_LABEL: the millis label
  dev.emit("state", "offline");
  check(vm.runInContext("websockConnected", ctx) === false && vm.runInContext("websock.readyState", ctx) === 3,
    "a placa fora: o socket do ESPUI fecha (desconectado)");
  timers[0](); // ESPUI's 5 s timer: a closed socket restarts
  await ticks();
  dev.emit("state", "online");
  check(vm.runInContext("websockConnected", ctx) === true &&
    dev.sent.filter((s) => s === "bwopen:0").length === 2,
  "o timer do ESPUI reconecta: um socket novo, a placa online de novo, outro bwopen:0");
  vm.runInContext("buttonclick(3, true)", ctx);
  check(dev.sent[dev.sent.length - 1] === "bdown:3", "depois da reconexão, o botão chega à placa");
  check(natives.length === 0 && win.WebSocket !== undefined, "em toda a sessão, nenhum WebSocket do navegador");
}

// 8. the control: ESPUI's controls.js as web/ keeps it (its "/ws") goes to the browser's WebSocket
{
  const raw = readFileSync(join(ROOT, "adapters", "espui", "web", "js", "controls.js"), "utf8");
  const { ctx, natives } = await espuiPage(raw);
  vm.runInContext("start()", ctx);
  check(natives.length === 1 && natives[0].endsWith("/ws"),
    `controle: sem a troca do bundle, o controls.js do ESPUI abriria um WebSocket do navegador (${natives[0]})`);
}

if (failures) {
  console.log(`${failures} falha(s)`);
  process.exit(1);
}
console.log("ponte do ESPUI: tudo ok");

// Test proof of the onboarding page (F2 T12.3), in a real Chromium with the real ESP Web Tools 10.4.0 and the real
// board. Only two things are not the user's: the port chooser (Web Serial asks for a click in a native dialog, which
// no automation reaches) and Chrome's serial driver. `navigator.serial` is replaced by a port whose bytes and signals
// (DTR/RTS) go through Playwright to this process, which holds the COM port with `serialport`. Everything above it,
// the flashing by esptool-js, the Improv of ESP Web Tools and the page's own check, runs as in the browser.
//
//   cd tools/web-install/prova && npm ci
//   WIFI_SSID=... WIFI_PASS=... node prova.mjs --site <pasta montada> --porta PORT [--controle] [--sem-instalar]
//   node prova.mjs --site <pasta> --porta PORT --usb 303a:1001 --sem-erase --so-improv
//   node prova.mjs --site <pasta> --porta PORT --sem-erase --com-dono   # a board with an owner: the page must say so
//
// --so-improv (F2 T12.8) stops right after the flashing: it waits for the installer's own Improv check (the
// "Wrapping up" of ESP Web Tools, new_install_improv_wait_time) and prints whether it found Improv, how long it took
// and what the board answered; exit 0 when found. --usb is the VID:PID the fake port reports (the C6's CH343 by
// default; 303a:1001 for the USB-Serial/JTAG of the S3, which makes ESP Web Tools treat the board as native USB).
//
// Prints each step with the time since the start, the redirect URL ESP Web Tools got ("Visit Device") and what the
// page showed at the end; exit 0 when the expected end was reached (the link, or with --controle the stop with the
// reason), 1 otherwise. Screenshots go to --capturas (default: none).

import http from "node:http";
import fs from "node:fs";
import path from "node:path";
import { parseArgs } from "node:util";
import { chromium } from "playwright-core";
import { SerialPort } from "serialport";

const { values: opt } = parseArgs({
  options: {
    site: { type: "string" },
    porta: { type: "string", default: "PORT" },
    controle: { type: "boolean", default: false },
    "sem-instalar": { type: "boolean", default: false },
    capturas: { type: "string" },
    "sem-erase": { type: "boolean", default: false },
    "so-improv": { type: "boolean", default: false },
    "com-dono": { type: "boolean", default: false },
    usb: { type: "string", default: "1a86:55d3" },
  },
});
if (!opt.site) {
  console.error("uso: node prova.mjs --site <pasta> [--porta PORT] [--controle] [--sem-instalar] [--capturas <pasta>]");
  process.exit(2);
}
const ssid = process.env.WIFI_SSID || "";
const pass = process.env.WIFI_PASS || "";
const t0 = Date.now();
const log = (...a) => console.log(`[${((Date.now() - t0) / 1000).toFixed(1).padStart(6)} s]`, ...a);
let shot = 0;
async function capture(page, name) {
  if (!opt.capturas) return;
  fs.mkdirSync(opt.capturas, { recursive: true });
  const f = path.join(opt.capturas, `${String(++shot).padStart(2, "0")}-${name}.png`);
  await page.screenshot({ path: f });
}

// --- the page, served from 127.0.0.1 (a secure context for Web Serial, like localhost) -----------------------------
const types = { ".html": "text/html; charset=utf-8", ".js": "text/javascript", ".json": "application/json", ".bin": "application/octet-stream" };
const root = path.resolve(opt.site);
const server = http.createServer((req, res) => {
  const u = new URL(req.url, "http://x");
  const f = path.resolve(root, "." + decodeURIComponent(u.pathname === "/" ? "/index.html" : u.pathname));
  if (!f.startsWith(root) || !fs.existsSync(f) || !fs.statSync(f).isFile()) {
    res.writeHead(404).end();
    return;
  }
  res.writeHead(200, { "content-type": types[path.extname(f)] || "application/octet-stream", "cache-control": "no-store" });
  fs.createReadStream(f).pipe(res);
});
await new Promise((r) => server.listen(0, "127.0.0.1", r));
const base = `http://localhost:${server.address().port}/`;

// --- the COM port, behind the page's fake Web Serial ---------------------------------------------------------------
let port; // SerialPort while the page holds it open
let signals = { dtr: true, rts: true, brk: false }; // Web Serial changes only what it names; serialport sets all
let page;
let push = Promise.resolve();
const stats = { opens: 0, bytesIn: 0, bytesOut: 0, signals: 0 };

async function serial(op, arg) {
  if (op === "open") {
    stats.opens++;
    port = new SerialPort({ path: opt.porta, baudRate: arg.baudRate, autoOpen: false });
    await new Promise((res, rej) => port.open((e) => (e ? rej(e) : res())));
    signals = { dtr: true, rts: true, brk: false }; // assumed: Chrome on Windows opens with DTR and RTS on (not measured)
    await new Promise((res, rej) => port.set(signals, (e) => (e ? rej(e) : res())));
    const p = port;
    p.on("data", (d) => {
      stats.bytesIn += d.length;
      if (process.env.PROVA_RAW) fs.appendFileSync(process.env.PROVA_RAW, `
@${Date.now() - t0} ${d.toString("hex")}`);
      const b64 = d.toString("base64");
      push = push.then(() => page.evaluate((x) => window.__serialPush(x), b64)).catch(() => {});
    });
    return true;
  }
  if (op === "write") {
    const d = Buffer.from(arg, "base64");
    stats.bytesOut += d.length;
    await new Promise((res, rej) => port.write(d, (e) => (e ? rej(e) : port.drain(res))));
    return true;
  }
  if (op === "signals") {
    stats.signals++;
    if ("dataTerminalReady" in arg) signals.dtr = arg.dataTerminalReady;
    if ("requestToSend" in arg) signals.rts = arg.requestToSend;
    if ("break" in arg) signals.brk = arg.break;
    await new Promise((res, rej) => port.set(signals, (e) => (e ? rej(e) : res())));
    return true;
  }
  if (op === "close") {
    const p = port;
    port = undefined;
    await push;
    if (p && p.isOpen) await new Promise((res) => p.close(() => res()));
    return true;
  }
  throw new Error("op " + op);
}

const [usbVid, usbPid] = opt.usb.split(":").map((x) => parseInt(x, 16));
if (!(usbVid >= 0 && usbPid >= 0)) {
  console.error("--usb: VID:PID em hexadecimal (ex.: 303a:1001)");
  process.exit(2);
}
const fakeSerial = (usb) => {
  const b64 = (u8) => {
    let s = "";
    for (const x of u8) s += String.fromCharCode(x);
    return btoa(s);
  };
  const unb64 = (s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
  class FakePort extends EventTarget {
    constructor() {
      super();
      this._open = false;
      this._rs = null;
      this._ctrl = null;
      this._ws = null;
    }
    getInfo() {
      return { usbVendorId: usb.vid, usbProductId: usb.pid }; // as Chrome reports the board's USB (--usb)
    }
    get readable() {
      if (!this._open) return null;
      if (!this._rs) {
        this._rs = new ReadableStream({
          start: (c) => {
            this._ctrl = c;
          },
          cancel: () => {
            this._ctrl = null;
            this._rs = null; // as in Chrome: the next access gives a new stream
          },
        });
      }
      return this._rs;
    }
    get writable() {
      if (!this._open) return null;
      if (!this._ws) {
        this._ws = new WritableStream({
          write: (chunk) => window.__serial("write", b64(chunk)),
          close: () => {
            this._ws = null;
          },
          abort: () => {
            this._ws = null;
          },
        });
      }
      return this._ws;
    }
    async open(o) {
      if (this._open) throw new DOMException("The port is already open.", "InvalidStateError");
      await window.__serial("open", { baudRate: o.baudRate });
      this._open = true;
    }
    async setSignals(s) {
      if (!this._open) throw new DOMException("The port is closed.", "InvalidStateError");
      await window.__serial("signals", s);
    }
    async getSignals() {
      return { dataCarrierDetect: false, clearToSend: false, ringIndicator: false, dataSetReady: false };
    }
    async close() {
      // as in Chrome: a locked stream makes close() fail
      if ((this._rs && this._rs.locked) || (this._ws && this._ws.locked)) {
        throw new TypeError("Failed to execute 'close' on 'SerialPort': Cannot cancel a locked stream");
      }
      if (this._ctrl) {
        try {
          this._ctrl.close();
        } catch (_) {}
      }
      this._rs = this._ws = this._ctrl = null;
      this._open = false;
      await window.__serial("close");
    }
    async forget() {}
  }
  const port = new FakePort();
  let granted = false;
  window.__serialPush = (s) => {
    if (port._ctrl) port._ctrl.enqueue(unb64(s));
  };
  const serial = new EventTarget();
  serial.requestPort = async () => {
    granted = true;
    window.__portChosen && window.__portChosen();
    return port;
  };
  serial.getPorts = async () => (granted ? [port] : []);
  Object.defineProperty(Navigator.prototype, "serial", { get: () => serial, configurable: true });
};

const browser = await chromium.launch({ headless: true });
const ctx = await browser.newContext({ viewport: { width: 1000, height: 900 } });
await ctx.exposeFunction("__serial", (op, arg) => serial(op, arg));
await ctx.exposeFunction("__portChosen", () => log("navegador: porta escolhida (o diálogo nativo, simulado)"));
await ctx.addInitScript(fakeSerial, { vid: usbVid, pid: usbPid });
page = await ctx.newPage();
const problems = [];
page.on("console", (m) => {
  if (process.env.PROVA_CONSOLE) log(`console.${m.type()}: ${m.text().slice(0, 200)}`);
  if (m.type() === "error" || m.type() === "warning") problems.push(`${m.type()}: ${m.text()}`);
});
page.on("pageerror", (e) => problems.push("pageerror: " + e.message));
page.on("requestfailed", (r) => problems.push(`requestfailed: ${r.url()} ${r.failure()?.errorText}`));
const foreign = new Set(); // requests off the page's origin: none expected (ESP Web Tools is served from ewt/)
const ewtFiles = new Set();
page.on("request", (r) => {
  const u = r.url();
  if (!u.startsWith(base) && !u.startsWith("data:") && !u.startsWith("blob:")) foreign.add(u);
  if (u.startsWith(base + "ewt/")) ewtFiles.add(u.slice(base.length));
});

const url = base + (opt.controle ? "?controle" : "");
log("página:", url);
await page.goto(url);
await page.waitForFunction(() => customElements.get("esp-web-install-button") !== undefined, null, { timeout: 30000 });
log("ESP Web Tools carregado:", await page.evaluate(() => document.querySelector("esp-web-install-button").getAttribute("manifest")));
await capture(page, "pagina");

// Clicks the dialog's list item or button whose text matches (the dialog is Material web components in shadow roots).
async function clickIn(dlg, pattern) {
  const ok = await dlg.evaluate((el, src) => {
    const re = new RegExp(src);
    const items = [...el.shadowRoot.querySelectorAll("ew-list-item, ew-text-button, ew-button, ew-filled-button")];
    const hit = items.find((n) => re.test(n.textContent.replace(/\s+/g, " ").trim()));
    if (!hit) return false;
    hit.click();
    return true;
  }, pattern.source);
  if (!ok) throw new Error("no diálogo, nada com " + pattern);
}

const dialogState = () => page.evaluate(() => document.querySelector("ewt-install-dialog")?.getAttribute("state") ?? null);
let visitUrl;
// the "Visit Device" of the installer's dashboard, when it shows one
const dashboardVisit = (dlg) =>
  dlg.evaluate((el) => el.shadowRoot.querySelector('ew-list-item[type=link][href*="/parear"]')?.getAttribute("href") ?? null);

if (!opt["sem-instalar"]) {
  await page.getByRole("button", { name: "Conectar e gravar" }).click();
  await page.waitForSelector("ewt-install-dialog", { state: "attached", timeout: 15000 });
  const deadline = Date.now() + 8 * 60 * 1000;
  let last = "";
  let provisioned = false;
  let installed = false;
  let wifiAsked = false;
  let done = false;
  let wrapping = 0; // when the flashing finished and the installer began looking for Improv (--so-improv)
  let improv; // what the installer's Improv check gave (--so-improv)
  while (Date.now() < deadline && !done) {
    const st = await dialogState();
    const dlg = page.locator("ewt-install-dialog");
    // the text of the dialog, down every shadow root; the messages are the `label` of ewt-page-message
    const text = (
      await dlg
        .evaluate((el) => {
          const out = [];
          const walk = (n) => {
            if (n.nodeType === 3) out.push(n.textContent);
            if (n.nodeType !== 1 && n.nodeType !== 11) return;
            if (n.nodeType === 1 && typeof n.label === "string" && n.label) out.push(" " + n.label + " ");
            if (n.shadowRoot) walk(n.shadowRoot);
            for (const c of n.childNodes) walk(c);
          };
          walk(el.shadowRoot);
          return out.join(" ");
        })
        .catch(() => "")
    ).replace(/\s+/g, " ").trim();
    const key = `${st}|${text.slice(0, 80)}`;
    if (key !== last) {
      log(`diálogo [${st}]: ${text.slice(0, 160)}`);
      last = key;
    }
    if (opt["so-improv"] && st === "INSTALL" && !wrapping && /Wrapping up|Installation complete!/.test(text)) {
      wrapping = Date.now();
      log("instalador: gravado; procura o Improv (Wrapping up)");
    }
    if (opt["so-improv"] && wrapping) {
      // the dialog's _client: undefined while it looks, null when it gave up, the Improv client when it found one
      const c = await dlg.evaluate((el) =>
        el._client === undefined
          ? null
          : { found: el._client !== null, state: el._client?.state ?? null, url: el._client?.nextUrl ?? null, info: el._info ?? null },
      );
      if (c) {
        improv = { ...c, s: (Date.now() - wrapping) / 1000 };
        log(`instalador: Improv ${c.found ? "ACHADO" : "NÃO achado"} em ${improv.s.toFixed(1)} s` +
          (c.found ? ` (estado ${c.state}, URL ${c.url ?? "(nenhuma)"}, firmware ${c.info?.firmware} ${c.info?.version})` : ""));
        await capture(page, c.found ? "improv-achado" : "improv-nao-achado");
        break;
      }
      await page.waitForTimeout(200);
      continue;
    }
    if (st === "DASHBOARD" && provisioned) {
      // without erase: the Wi-Fi was given again over "Change Wi-Fi"; the dashboard shows the board's link
      visitUrl = await dashboardVisit(dlg);
      log("ESP Web Tools (painel, depois do Wi-Fi): Visit Device =", visitUrl ?? "(nenhum)");
      await capture(page, "painel-depois");
      done = true;
    } else if (st === "DASHBOARD" && installed && !wifiAsked) {
      // without erase the installer comes back here: the board kept its Wi-Fi and identity
      log("ESP Web Tools (painel, logo depois de gravar): Visit Device =", (await dashboardVisit(dlg)) ?? "(nenhum)");
      await capture(page, "painel-gravado");
      await clickIn(dlg, /^(Change Wi-Fi|Connect to Wi-Fi)$/);
      wifiAsked = true;
    } else if (st === "DASHBOARD" && !installed && /Install /.test(text) && !/Device connected/.test(text)) {
      await capture(page, "dashboard");
      await clickIn(dlg, /^Install /);
    } else if (st === "ASK_ERASE") {
      if (!opt["sem-erase"]) await dlg.locator("ew-checkbox").click();
      await capture(page, "apagar");
      await clickIn(dlg, /^Next$/);
    } else if (st === "INSTALL" && /^Erase User Data/.test(text)) {
      // the same version is on the board already: the installer asks to erase the user data instead
      await clickIn(dlg, /^Erase User Data$/);
    } else if (st === "INSTALL" && /Confirm Installation/.test(text)) {
      await clickIn(dlg, /^Install$/);
    } else if (st === "INSTALL" && /Installation complete!/.test(text)) {
      installed = true;
      await capture(page, "gravado");
      await clickIn(dlg, /^Next$/);
    } else if (st === "INSTALL" && /Installation failed/.test(text)) {
      await capture(page, "falhou");
      throw new Error("a gravação falhou: " + text);
    } else if (st === "PROVISION" && /Device connected to the network!/.test(text)) {
      const link = dlg.locator("ew-list-item[type=link]").filter({ hasText: "Visit Device" });
      visitUrl = (await link.count()) ? await link.getAttribute("href") : null;
      log("ESP Web Tools: Visit Device =", visitUrl ?? "(nenhum: o instalador não mostra o link)");
      await capture(page, "wifi-ok");
      provisioned = true;
      if (wifiAsked && !visitUrl) {
        // "Change Wi-Fi" on a board that had one: no setup links here; Continue goes back to the dashboard
        await clickIn(dlg, /^Continue$/);
      } else {
        done = true;
      }
    } else if (st === "PROVISION" && (await dlg.locator("ew-filled-text-field[name=ssid]").count()) > 0) {
      if (!ssid) throw new Error("WIFI_SSID vazio");
      await dlg.locator("ew-filled-text-field[name=ssid] input").fill(ssid);
      await dlg.locator("ew-filled-text-field[name=password] input").fill(pass);
      await capture(page, "wifi-form");
      log("diálogo: Wi-Fi preenchido; Connect");
      await clickIn(dlg, /^Connect$/);
      await page.waitForTimeout(1000);
    } else if (st === "PROVISION" && (await dlg.locator("ew-filled-select").count()) > 0) {
      // a list of networks: "Join other…" is the last item
      await dlg.locator("ew-filled-select").click();
      await dlg.getByText("Join other…").click();
    } else if (st === "ERROR") {
      await capture(page, "erro");
      throw new Error("diálogo em erro: " + text);
    }
    await page.waitForTimeout(500);
  }
  if (opt["so-improv"]) {
    log(`serial: ${stats.opens} aberturas, ${stats.bytesOut} B para a placa, ${stats.bytesIn} B da placa`);
    if (problems.length) log("console/rede:\n  " + problems.slice(0, 20).join("\n  "));
    log(improv?.found ? "RESULTADO: Improv achado depois de gravar" : "RESULTADO: Improv NÃO achado depois de gravar");
    await browser.close();
    server.close();
    process.exit(improv?.found ? 0 : 1);
  }
  if (!done) throw new Error("o diálogo não chegou ao fim no prazo");
  // close the installer: Continue/Skip, then the close button; the page then checks the board by itself
  const dlg = page.locator("ewt-install-dialog");
  for (const name of ["Skip", "Continue"]) {
    const b = dlg.getByText(name, { exact: true });
    if (await b.count()) {
      await b.first().click();
      break;
    }
  }
  await page.waitForTimeout(500);
  await dlg.evaluate((el) => el.shadowRoot.querySelector("ew-dialog").close());
  await page.waitForSelector("ewt-install-dialog", { state: "detached", timeout: 10000 });
  log("diálogo fechado; a página confere a placa sozinha");
} else {
  await page.getByRole("button", { name: "Conferir a placa" }).click();
}

// --- the page's own check -------------------------------------------------------------------------------------------
const end = await page.waitForFunction(
  () => {
    const v = (id) => !document.getElementById(id).hidden;
    if (v("r-link")) return "link";
    if (v("r-parou")) return "parou";
    if (v("r-wifi")) return "wifi";
    return null;
  },
  null,
  { timeout: 90000, polling: 250 },
).then((h) => h.jsonValue());
let result = end;
if (end === "wifi") {
  log("página: pede o Wi-Fi (a placa não estava no Wi-Fi)");
  await page.fill("#ssid", ssid);
  await page.fill("#senha", pass);
  await page.click("#conectar");
  result = await page
    .waitForFunction(() => (!document.getElementById("r-link").hidden ? "link" : !document.getElementById("r-parou").hidden ? "parou" : null), null, {
      timeout: 60000,
      polling: 250,
    })
    .then((h) => h.jsonValue());
}
await capture(page, "fim-" + result);
const shown = await page.evaluate(() => ({
  code: document.getElementById("codigo").textContent,
  href: document.getElementById("abrir").getAttribute("href"),
  title: document.getElementById("parou-titulo").textContent,
  text: document.getElementById("parou-texto").textContent,
  kind: document.body.dataset.resultado,
  log: document.getElementById("log").textContent.split("\n").slice(-12).join("\n"),
}));
if (result === "link") {
  log(`página: PRONTA PARA PAREAR, código ${shown.code}, link ${shown.href}`);
} else {
  log(`página: PAROU (${shown.kind}): ${shown.title}: ${shown.text}`);
}
log("últimas linhas do log da placa na página:\n" + shown.log);
log(`serial: ${stats.opens} aberturas, ${stats.bytesOut} B para a placa, ${stats.bytesIn} B da placa, ${stats.signals} mudanças de sinal`);
if (problems.length) log("console/rede:\n  " + problems.join("\n  "));
log(`ESP Web Tools servido da página: ${ewtFiles.size} arquivos de ewt/ (${[...ewtFiles].filter((f) => /stub_flasher|esp32c6/.test(f)).join(", ")})`);
log(foreign.size ? "requisições FORA da origem:\n  " + [...foreign].join("\n  ") : "nenhuma requisição fora da origem da página");

let ok;
if (opt["com-dono"]) {
  ok = result === "parou" && shown.kind === "com-dono" && !visitUrl;
} else if (opt.controle) {
  ok = result === "parou" && shown.kind === "sem-base" && !visitUrl;
} else {
  ok = result === "link" && /^https:\/\/app\.thingface\.com\/parear\?c=[0-9A-Z]{8}$/.test(shown.href) &&
    (opt["sem-instalar"] || visitUrl === shown.href);
}
ok = ok && foreign.size === 0;
log(ok ? "RESULTADO: como esperado" : "RESULTADO: NÃO como esperado");
await browser.close();
server.close();
process.exit(ok ? 0 : 1);

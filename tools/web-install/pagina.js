// The onboarding page (F2 T12.3): ESP Web Tools flashes the example and gives the Wi-Fi by Improv; then this script
// asks the board itself for the pairing link (improv.js) and either opens /parear?c=<code> on the portal or stops and
// says why. It runs on its own as well, for a board that is already flashed.

import { ImprovClient, ImprovError, STATE, checkPairUrl, explainNoUrl } from "./improv.js";

const $ = (id) => document.getElementById(id);
const params = new URLSearchParams(location.search);
const control = params.has("controle");

// --- step 1: ESP Web Tools ------------------------------------------------------------------------------------------

const button = $("instalar");
button.setAttribute("manifest", control ? "manifest-controle.json" : "manifest.json");
if (control) {
  $("aviso-controle").hidden = false;
}
if (!("serial" in navigator)) {
  $("sem-serial").hidden = false;
}

// When the installer's dialog closes (it closes the port on the way), the page asks the board for its link.
new MutationObserver((records) => {
  for (const r of records) {
    for (const n of r.removedNodes) {
      if (n.nodeName === "EWT-INSTALL-DIALOG") {
        setTimeout(() => check({ auto: true }), 400);
      }
    }
  }
}).observe(document.body, { childList: true });

// --- step 2: ask the board ------------------------------------------------------------------------------------------

let busy = false;
let current; // { port, client } while the page holds the port

function show(id) {
  for (const s of ["r-conferindo", "r-wifi", "r-link", "r-parou"]) {
    $(s).hidden = s !== id;
  }
  const box = $("resultado");
  box.classList.toggle("result-ok", id === "r-link");
  box.classList.toggle("result-stop", id === "r-parou");
  box.hidden = false;
}

function status(text) {
  $("conferindo-texto").textContent = text;
}

function renderLog(logs) {
  const pre = $("log");
  pre.textContent = logs.slice(-40).join("\n");
  $("log-box").hidden = logs.length === 0;
}

async function openPort({ auto }) {
  const ports = await navigator.serial.getPorts();
  if (ports.length === 1) {
    return ports[0];
  }
  if (auto) {
    return undefined; // a new choice needs a click
  }
  return navigator.serial.requestPort();
}

async function release() {
  if (!current) return;
  const { port, client } = current;
  current = undefined;
  await client.close();
  try {
    await port.close();
  } catch (_) {
    /* already closed */
  }
}

async function check({ auto = false } = {}) {
  if (busy) return;
  busy = true;
  $("conferir").disabled = true;
  try {
    await release();
    let port;
    try {
      port = await openPort({ auto });
    } catch (e) {
      if (!auto) stop("Nenhuma porta escolhida", "Clique em \"Conferir a placa\" e escolha a porta da placa.", []);
      return;
    }
    if (!port) {
      $("resultado").hidden = true;
      return;
    }
    show("r-conferindo");
    status("Abrindo a porta…");
    // the installer may still be closing it
    let opened = false;
    for (let i = 0; i < 10 && !opened; i++) {
      try {
        await port.open({ baudRate: 115200, bufferSize: 8192 });
        opened = true;
      } catch (e) {
        await new Promise((r) => setTimeout(r, 300));
      }
    }
    if (!opened) {
      stop("A porta está ocupada", "Feche a janela do instalador (ou outro programa com a porta aberta) e clique em \"Conferir a placa\".", []);
      return;
    }
    const client = new ImprovClient(port, { onLog: () => renderLog(client.logs) });
    current = { port, client };
    client.start();
    status("Perguntando à placa…");
    let st = await client.detect(15000);
    // just after a boot the board is READY until its stored Wi-Fi gives an IP: wait for it a little
    for (let i = 0; i < 12 && st !== STATE.PROVISIONED; i++) {
      status("A placa está entrando no Wi-Fi…");
      await new Promise((r) => setTimeout(r, 1500));
      st = (await client.currentState(3000).catch(() => ({ state: st }))).state;
    }
    if (st !== STATE.PROVISIONED) {
      show("r-wifi");
      $("ssid").focus();
      return;
    }
    status("A placa está no Wi-Fi; pedindo o link de pareamento…");
    const { urls } = await client.currentState(20000);
    finish(urls, client.logs);
  } catch (e) {
    stop("Não deu para falar com a placa", e instanceof ImprovError ? e.message : String(e.message || e), current ? current.client.logs : []);
  } finally {
    busy = false;
    $("conferir").disabled = false;
  }
}

async function provision(ev) {
  ev.preventDefault();
  if (!current || busy) return;
  busy = true;
  $("conectar").disabled = true;
  const { client } = current;
  try {
    show("r-conferindo");
    status("Mandando o Wi-Fi; a placa tem até 20 s para conectar e mais 10 s para o código…");
    const urls = await client.provision($("ssid").value, $("senha").value, 45000);
    $("senha").value = "";
    finish(urls, client.logs);
  } catch (e) {
    if (e instanceof ImprovError && e.code === 0x03) {
      show("r-wifi");
      $("wifi-erro").textContent = "A placa não entrou na rede: " + e.message + ".";
      $("wifi-erro").hidden = false;
    } else {
      stop("O Wi-Fi não foi configurado", e.message || String(e), client.logs);
    }
  } finally {
    busy = false;
    $("conectar").disabled = false;
  }
}

function finish(urls, logs) {
  renderLog(logs);
  if (urls.length === 0) {
    const why = explainNoUrl(logs);
    stop(why.title, why.detail, logs, why.kind);
    return;
  }
  const c = checkPairUrl(urls[0]);
  if (!c.ok) {
    stop("O link devolvido pela placa foi recusado", c.reason + ".", logs, "link-recusado");
    return;
  }
  $("codigo").textContent = c.code.slice(0, 4) + "-" + c.code.slice(4);
  $("abrir").href = c.url;
  $("abrir-url").textContent = c.url;
  document.body.dataset.resultado = "link";
  show("r-link");
  release();
}

function stop(title, detail, logs, kind = "erro") {
  $("parou-titulo").textContent = title;
  $("parou-texto").textContent = detail;
  document.body.dataset.resultado = kind;
  renderLog(logs);
  show("r-parou");
  release();
}

// the installer opens the port itself: the page lets go of it first (capture: before ESP Web Tools' own handler)
button.addEventListener("click", () => release(), { capture: true });
$("conferir").addEventListener("click", () => check());
$("form-wifi").addEventListener("submit", provision);

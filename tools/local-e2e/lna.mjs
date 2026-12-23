// T9.3 (F3; R8 of the scope §16.2; spec §13g, P77): what each browser does when a page reaches the board on the LAN.
// Measured with Playwright (the versions printed), the board of the PC (tools/local_device.c) on a private address of
// the PC (not the loopback: http://127.0.0.1 counts as a secure origin and hides the mixed content), and two "public"
// pages of this script on the loopback, which Chromium takes as public by --ip-address-space-overrides (its own flag
// for this test): one https (self-signed, accepted by the context) and one http.
//
//   node lna.mjs "<command that starts local_device --bind 127.0.0.1 --port <p>>" <cert.pem> <key.pem> <private ip>
//
// The board runs in the WSL; Windows does not let a page reach the WSL's own listener by the PC's private address, so a
// TCP relay of this script listens there (<private ip>, the port + 3) and passes the bytes as they are: the browser
// sees the board at a private, non-loopback address, with that Host and that Origin.
//
// For each case: the outcome in the page and whether the request reached the board (its log). Chromium and WebKit; no
// Firefox (decision of 22/10). Prints a table; exits 0 (it measures, it does not judge), 1 if the board never started.

import { spawn } from 'node:child_process';
import { readFileSync } from 'node:fs';
import http from 'node:http';
import https from 'node:https';
import net from 'node:net';
import { chromium, webkit } from 'playwright-core';

const [cmd, certFile, keyFile, privateIp] = process.argv.slice(2);
const HTTPS_PORT = 8791;
const HTTP_PORT = 8792;

function stopBoard(p) {
  if (process.platform === 'win32') {
    p.kill();
    return;
  }
  try {
    process.kill(-p.pid);
  } catch (e) {
    if (e.code !== 'ESRCH') throw e; // already gone
  }
}

function startBoard() {
  return new Promise((resolve, reject) => {
    // a process group of its own on Unix: the shell does not pass the signal on, and the board would stay alive
    const p = spawn(cmd, { shell: true, detached: process.platform !== 'win32', stdio: ['ignore', 'pipe', 'inherit'] });
    let out = '';
    const log = [];
    p.stdout.on('data', (b) => {
      out += b.toString();
      for (;;) {
        const i = out.indexOf('\n');
        if (i < 0) break;
        const line = out.slice(0, i).trim();
        out = out.slice(i + 1);
        log.push(line);
        const r = /^pronto: (\S+)/.exec(line);
        if (r) resolve({ p, url: r[1].replace(/\/$/, ''), log });
      }
    });
    p.on('exit', (c) => reject(new Error(`local_device saiu com ${c}`)));
  });
}

const page = '<!doctype html><meta charset="utf-8"><title>publica</title><p>uma página pública</p>';
const hs = https.createServer({ cert: readFileSync(certFile), key: readFileSync(keyFile) }, (q, r) => r.end(page)).listen(HTTPS_PORT, '127.0.0.1');
const hp = http.createServer((q, r) => r.end(page)).listen(HTTP_PORT, '127.0.0.1');

const board = await startBoard();
{
  const u = new URL(board.url);
  const relay = net.createServer((c) => {
    const t = net.connect(Number(u.port), u.hostname);
    c.pipe(t).pipe(c);
    c.on('error', () => t.destroy());
    t.on('error', () => c.destroy());
  });
  const RELAY_PORT = Number(u.port) + 3; // in the WSL mirrored network, the board's own port is taken on every address
  await new Promise((res) => relay.listen(RELAY_PORT, privateIp, res));
  board.url = `http://${privateIp}:${RELAY_PORT}`;
}
const target = `${board.url}/_devui/nonce`;
const wsTarget = `${board.url.replace('http:', 'ws:')}/_devui/ws`;
console.log(`placa: ${board.url}`);

/* a request from the page: no-cors (an opaque answer is a success; the board sends no CORS headers, on purpose) */
async function page_eval_fetch(p, url, extra) {
  return p.evaluate(async ([u, x]) => {
    const t0 = performance.now();
    try {
      const init = { mode: 'no-cors', cache: 'no-store' };
      if (x) init.targetAddressSpace = x;
      const r = await fetch(u, init);
      return `resposta (${r.type}) em ${Math.round(performance.now() - t0)} ms`;
    } catch (e) {
      return `${e.name}: ${e.message} em ${Math.round(performance.now() - t0)} ms`;
    }
  }, [url, extra ?? null]);
}

async function tryWs(p, url) {
  return p.evaluate((u) => new Promise((res) => {
    try {
      const ws = new WebSocket(u, 'devui-web.1');
      ws.onopen = () => res('aberto');
      ws.onclose = (e) => res(`fechado ${e.code}`);
      setTimeout(() => res('sem resposta em 5 s'), 5000);
    } catch (e) {
      res(`${e.name}: ${e.message}`);
    }
  }), url);
}

async function permState(p) {
  return p.evaluate(async () => {
    const out = {};
    for (const name of ['local-network-access', 'local-network', 'loopback-network']) {
      try {
        out[name] = (await navigator.permissions.query({ name })).state;
      } catch (e) {
        out[name] = `(${e.name})`;
      }
    }
    return JSON.stringify(out);
  });
}

/* whether the board saw a request for the nonce since mark */
const reached = (mark) => board.log.slice(mark).some((l) => l.startsWith('GET /_devui/nonce'));
const reachedWs = (mark) => board.log.slice(mark).some((l) => l.startsWith('GET /_devui/ws'));

const rows = [];
async function measure(name, type, args) {
  const browser = await type.launch({ args });
  const v = `${name} ${browser.version()}`;
  console.log(`\n== ${v}`);
  const ctx = await browser.newContext({ ignoreHTTPSErrors: true });
  const p = await ctx.newPage();
  const console_ = [];
  p.on('console', (m) => console_.push(m.text()));
  const row = (caso, res, mark, ws = false) => {
    const r = { navegador: v, caso, resultado: res, chegou_na_placa: ws ? reachedWs(mark) : reached(mark) };
    rows.push(r);
    console.log(`  ${caso}: ${res} | chegou na placa: ${r.chegou_na_placa ? 'sim' : 'não'}`);
  };
  let m;

  // A. the board's own page (private -> the same private address): the local mode's case
  await p.goto(`${board.url}/_devui/login`);
  m = board.log.length;
  row('A página da placa -> a placa (mesmo endereço privado)', await page_eval_fetch(p, '/_devui/nonce'), m);
  console.log(`  permissões na página da placa: ${await permState(p)}`);

  // B. a public https page -> the board (the hybrid case of the proposal's option (b))
  await p.goto(`https://127.0.0.1:${HTTPS_PORT}/`);
  console.log(`  permissões na página pública https: ${await permState(p)}`);
  m = board.log.length;
  row('B pública https -> placa (fetch)', await page_eval_fetch(p, target), m);
  m = board.log.length;
  row('C pública https -> placa (fetch com targetAddressSpace: "local")', await page_eval_fetch(p, target, 'local'), m);
  m = board.log.length;
  row('D pública https -> placa (WebSocket ws://)', await tryWs(p, wsTarget), m, true);

  // E. the same, with the permission granted to the public page
  let granted = 'não concedida';
  for (const perm of ['local-network-access', 'local-network']) {
    try {
      await ctx.grantPermissions([perm], { origin: `https://127.0.0.1:${HTTPS_PORT}` });
      granted = perm;
      break;
    } catch (e) {
      granted = `não concedida (${perm}: ${String(e.message).split('\n')[0]})`;
    }
  }
  await p.goto(`https://127.0.0.1:${HTTPS_PORT}/`);
  console.log(`  permissão concedida: ${granted}; permissões: ${await permState(p)}`);
  m = board.log.length;
  row(`E pública https com a permissão (${granted.split(' ')[0]}) -> placa (fetch, targetAddressSpace "local")`, await page_eval_fetch(p, target, 'local'), m);
  m = board.log.length;
  row('E2 idem, fetch sem targetAddressSpace', await page_eval_fetch(p, target), m);

  // F. a public http page -> the board
  const ctx2 = await browser.newContext();
  const p2 = await ctx2.newPage();
  await p2.goto(`http://127.0.0.1:${HTTP_PORT}/`);
  console.log(`  permissões na página pública http: ${await permState(p2)}`);
  m = board.log.length;
  row('F pública http -> placa (fetch)', await page_eval_fetch(p2, target), m);
  m = board.log.length;
  row('G pública http -> placa (WebSocket ws://)', await tryWs(p2, wsTarget), m, true);

  const notes = [...new Set(console_.filter((t) => /local network|private network|mixed content|address space|insecure/i.test(t)))];
  if (notes.length) console.log('  console:\n    ' + notes.map((t) => t.slice(0, 300)).join('\n    '));
  await browser.close();
}

let code = 0;
try {
  await measure('chromium', chromium, [`--ip-address-space-overrides=127.0.0.1:${HTTPS_PORT}=public,127.0.0.1:${HTTP_PORT}=public`]);
  await measure('webkit', webkit, []);
  console.log('\n' + JSON.stringify(rows, null, 1));
} catch (e) {
  console.error(String(e));
  code = 1;
} finally {
  stopBoard(board.p);
  hs.close();
  hp.close();
}
process.exit(code);

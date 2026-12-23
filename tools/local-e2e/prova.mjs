// End-to-end proof of the local mode (F3 T9.1, T9.2; spec §13g, P77): a real Chromium and a real WebKit (Playwright)
// against the board of the PC (tools/local_device.c, the core's devui_local.c behind an HTTP and WebSocket server, with
// the LED example's bundle, the same the cloud serves, and the copy of the lib the SDK carries). No Firefox (decision of
// 22/10).
//
//   node prova.mjs <command that starts local_device, its stdout piped> [screenshots folder]
//
// It checks, per browser: without the login the board refuses (the page gets the login, 401; env 401; the WebSocket
// refused) [the control of T9.1]; a wrong password is refused; the right one opens the bundle, the lib in mode local
// (transport "local", role operator), the state the board sends, a request and its echo, a send with ack 'device', two
// tabs at once with the state going to both (two local sessions). Exit 1 at the first failure.

import { spawn } from 'node:child_process';
import { mkdirSync } from 'node:fs';
import { chromium, webkit } from 'playwright-core';

const [cmd, shots] = [process.argv[2], process.argv[3]];
if (!cmd) {
  console.error('uso: node prova.mjs "<comando do local_device>" [pasta das capturas]');
  process.exit(2);
}
if (shots) mkdirSync(shots, { recursive: true });

const ok = (cond, what) => {
  if (!cond) throw new Error(`FALHOU: ${what}`);
  console.log(`  ok: ${what}`);
};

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
    let password = null;
    const log = [];
    p.stdout.on('data', (b) => {
      out += b.toString();
      for (;;) {
        const i = out.indexOf('\n');
        if (i < 0) break;
        const line = out.slice(0, i).trim();
        out = out.slice(i + 1);
        log.push(line);
        const m = /^senha local: (\S+)/.exec(line);
        if (m) password = m[1];
        const r = /^pronto: (\S+)/.exec(line);
        if (r) resolve({ p, url: r[1], password, log });
      }
    });
    p.on('exit', (c) => reject(new Error(`local_device saiu com ${c}`)));
  });
}

async function run(name, type, board) {
  const browser = await type.launch();
  const version = browser.version();
  console.log(`\n${name} ${version}`);
  const context = await browser.newContext({ colorScheme: 'dark' });
  const page = await context.newPage();
  const fails = [];
  page.on('pageerror', (e) => fails.push(String(e)));

  // the control of T9.1: without the credential, the board refuses
  const r0 = await page.goto(board.url);
  ok(r0.status() === 401, `sem login, a página recebe 401 (veio ${r0.status()})`);
  ok((await page.locator('#t').textContent()).length > 0 && (await page.locator('#s').count()) === 1, 'e o formulário de login da placa');
  const env0 = await page.evaluate(async () => (await fetch('/_devui/env')).status);
  ok(env0 === 401, `sem login, /_devui/env recebe 401 (veio ${env0})`);
  const lib0 = await page.evaluate(async () => (await fetch('/_devui/v1.js')).status);
  ok(lib0 === 401, `sem login, /_devui/v1.js recebe 401 (veio ${lib0})`);
  const ws0 = await page.evaluate(() => new Promise((res) => {
    const ws = new WebSocket(`ws://${location.host}/_devui/ws`, 'devui-web.1');
    ws.onopen = () => res('aberto');
    ws.onclose = (e) => res(`fechado ${e.code}`);
  }));
  ok(ws0.startsWith('fechado'), `sem login, o WebSocket é recusado (${ws0})`);
  if (shots) await page.screenshot({ path: `${shots}/t9-${name}-1-login.png` });

  // a wrong password
  await page.fill('#s', 'AAAA-BBBB-CCCC-DDDD');
  await page.click('#b');
  await page.waitForFunction(() => document.getElementById('m').textContent !== '');
  const msg = await page.locator('#m').textContent();
  ok(/errada|Wrong/.test(msg), `senha errada recusada ("${msg}")`);

  // the right one: the page reloads into the bundle
  await page.fill('#s', board.password.toLowerCase().replace(/-/g, ' ')); // typed loosely: the page normalizes it
  await Promise.all([page.waitForNavigation(), page.click('#b')]);
  await page.waitForFunction(() => document.title === 'Olá, LED');
  ok(true, 'senha certa: o bundle do exemplo LED abre (o mesmo da nuvem)');
  await page.waitForFunction(() => document.getElementById('estado').textContent === 'online', null, { timeout: 5000 });
  ok(true, 'a lib fica online pela placa (WELCOME local)');
  await page.waitForFunction(() => document.getElementById('led').textContent !== '?');
  const before = await page.locator('#led').textContent(); // the board's LED as the previous browser left it
  const after = before === 'aceso' ? 'apagado' : 'aceso';
  ok((await page.locator('#marca').textContent()) === 'sim', 'o estado que a placa manda ao abrir chega, marcado como estado');
  await page.waitForFunction(() => document.getElementById('resp').textContent !== '-');
  const resp = await page.locator('#resp').textContent();
  ok(resp === '{"eco":"oi"}', `o pedido volta com a resposta da placa (${resp})`);
  const env1 = await page.evaluate(async () => (await fetch('/_devui/env')).json());
  ok(env1.mode === 'local', `/_devui/env com login: ${JSON.stringify(env1)}`);
  const csp = await page.evaluate(async () => (await fetch('/')).headers.get('content-security-policy'));
  ok(/frame-ancestors 'none'/.test(csp ?? ''), 'a CSP local nos arquivos do bundle');
  const lib = await page.evaluate(async () => {
    const m = await import('/_devui/v1.js');
    const d = await m.connect();
    const o = { transport: d.transport, role: d.user.role, canSend: d.user.canSend, state: d.state };
    d.close();
    return o;
  });
  ok(lib.transport === 'local' && lib.role === 'operator' && lib.canSend && lib.state === 'online', `a lib no modo local: ${JSON.stringify(lib)}`);

  // a send with ack 'device', and the state back to two tabs
  const page2 = await context.newPage();
  await page2.goto(board.url);
  await page2.waitForFunction(() => document.getElementById('estado')?.textContent === 'online', null, { timeout: 5000 });
  ok(true, 'segunda aba, mesmo login: online (outra sessão local)');
  await page.click('#botao');
  await page.waitForFunction(() => document.getElementById('envio').textContent === 'feito');
  ok(true, "envio com ack 'device' confirmado pela placa (ACK nível 2)");
  await page.waitForFunction((a) => document.getElementById('led').textContent === a, after);
  await page2.waitForFunction((a) => document.getElementById('led').textContent === a, after);
  ok(true, 'o estado novo chega às duas abas (DEVUI_ALL local)');
  if (shots) await page.screenshot({ path: `${shots}/t9-${name}-2-bundle.png` });
  ok(fails.length === 0, `sem erro de página (${fails.join('; ') || 'nenhum'})`);
  await browser.close();
  return version;
}

const board = await startBoard();
console.log(`placa local: ${board.url} (senha nascida na placa, ${board.password.length} caracteres)`);
let code = 0;
try {
  const v = {};
  v.chromium = await run('chromium', chromium, board);
  v.webkit = await run('webkit', webkit, board);
  const sessions = board.log.filter((l) => /^sessão local 0x[89A-F]/.test(l) && /aberta/.test(l));
  ok(sessions.length >= 6, `a placa abriu ${sessions.length} sessões locais, todas na faixa 0x8000–0xFFFE`);
  console.log('\nlog da placa (sessões):\n  ' + sessions.join('\n  '));
  console.log(`\nPASSOU: chromium ${v.chromium}, webkit ${v.webkit}`);
} catch (e) {
  console.error(String(e));
  console.error('log da placa:\n  ' + board.log.slice(-30).join('\n  '));
  code = 1;
} finally {
  stopBoard(board.p);
}
process.exit(code);

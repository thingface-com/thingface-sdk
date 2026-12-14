// The other half of T9.2's "the same bundle opens in the cloud and on the LAN": the LED example's bundle (the one
// prova.mjs opens from the board) in the cloud's contract, through the lib's simulator (thingface-js, sim/: the portal's
// frame, the token, the ticket, the relay's WebSocket, the opaque origin), in Chromium and WebKit.
//
//   node nuvem.mjs <thingface-js folder> <bundle folder> [port]

import { spawn } from 'node:child_process';
import { chromium, webkit } from 'playwright-core';

const [js, web, port = '8787'] = process.argv.slice(2);
const sim = spawn(process.execPath, ['sim/cli.ts', web, '--port', port], { cwd: js, stdio: ['ignore', 'pipe', 'inherit'] });
await new Promise((res) => sim.stdout.on('data', (b) => /127\.0\.0\.1/.test(b.toString()) && res()));
let code = 0;
try {
  for (const [name, type] of [['chromium', chromium], ['webkit', webkit]].filter(([n]) => !process.env.SO || n === process.env.SO)) {
    const b = await type.launch();
    const p = await b.newPage();
    await p.goto(`http://127.0.0.1:${port}/`);
    const frame = await (await p.waitForSelector('iframe')).contentFrame();
    await frame.waitForFunction(() => document.getElementById('estado')?.textContent === 'online', null, { timeout: 15000 });
    const resp = await frame.waitForFunction(() => document.getElementById('resp').textContent !== '-' && document.getElementById('resp').textContent);
    const transport = await frame.evaluate(async () => {
      const m = await import('/_devui/v1.js');
      const d = await m.connect();
      const t = d.transport;
      d.close();
      return t;
    });
    console.log(`${name} ${b.version()}: o bundle do LED na nuvem (simulador): online, pedido ${await resp.jsonValue()}, transport ${transport}`);
    if (transport !== 'cloud') code = 1;
    await b.close();
  }
} catch (e) {
  console.error(String(e));
  code = 1;
} finally {
  sim.kill();
}
process.exit(code);

// Tests of the page's Improv client and link check, with no board: `node --test` in this folder.
import test from "node:test";
import assert from "node:assert/strict";
import { ImprovClient, ImprovError, STATE, checkPairUrl, explainNoUrl, packet } from "../improv.js";

const enc = (s) => [...new TextEncoder().encode(s)];
const result = (cmd, list) => {
  const body = list.flatMap((s) => [enc(s).length, ...enc(s)]);
  return packet(0x04, [cmd, body.length, ...body]);
};

// A port whose board is a script: each write gets the answers `reply(bytes)` returns, cut in pieces of 7 bytes.
function fakePort(reply) {
  let ctrl;
  const readable = new ReadableStream({ start: (c) => (ctrl = c) });
  const writable = new WritableStream({
    write: (chunk) => {
      const out = reply(chunk);
      for (let i = 0; i < out.length; i += 7) ctrl.enqueue(out.slice(i, i + 7));
    },
  });
  return { readable, writable };
}
const cat = (...parts) => Uint8Array.from(parts.flatMap((p) => [...p]));
const text = (s) => new TextEncoder().encode(s);

test("the link comes after the Wi-Fi, between log lines with colors", async () => {
  const url = "https://app.thingface.com/parear?c=K7Q2M9XD";
  const port = fakePort((w) =>
    w[9] === 0x01
      ? cat(packet(0x02, [0]), text("\x1b[0;32mI (100) improv: Wi-Fi pelo Improv: casa\x1b[0m\r\n"), packet(0x01, [3]),
        packet(0x01, [4]), text("I (5000) improv: URL de redirecionamento: " + url + "\n"), result(0x01, [url]))
      : new Uint8Array(),
  );
  const c = new ImprovClient(port);
  c.start();
  const urls = await c.provision("casa", "senha");
  assert.deepEqual(urls, [url]);
  assert.ok(c.logs.includes("I (100) improv: Wi-Fi pelo Improv: casa"), c.logs.join("|"));
  assert.equal(c.state, STATE.PROVISIONED);
});

test("a board error rejects with its code", async () => {
  const port = fakePort(() => cat(packet(0x02, [0]), packet(0x01, [3]), packet(0x02, [3]), packet(0x01, [2])));
  const c = new ImprovClient(port);
  c.start();
  await assert.rejects(c.provision("casa", "errada"), (e) => e instanceof ImprovError && e.code === 3);
});

test("a packet with a bad checksum is dropped", async () => {
  const bad = packet(0x01, [4]);
  bad[bad.length - 2] ^= 1;
  const port = fakePort(() => cat(bad, packet(0x01, [2])));
  const c = new ImprovClient(port);
  c.start();
  assert.equal(await c.detect(3000), STATE.READY);
});

test("no link: the reason is the board's own log line", async () => {
  const port = fakePort(() =>
    cat(packet(0x01, [4]), text("I (9) improv: URL de redirecionamento: nenhuma (sem a base de pareamento da nuvem)\n"), result(0x02, [])),
  );
  const c = new ImprovClient(port);
  c.start();
  const r = await c.currentState(3000);
  assert.deepEqual(r, { state: STATE.PROVISIONED, urls: [] });
  assert.equal(explainNoUrl(c.logs).kind, "sem-base");
});

test("the link check takes only the portals' /parear with a code", () => {
  assert.equal(checkPairUrl("https://app.thingface.com/parear?c=K7Q2M9XD").code, "K7Q2M9XD");
  assert.equal(checkPairUrl("https://app.fiosebytes.com.br/parear?c=0123ABCD").ok, false); // the old portal, out since R8.3
  for (const bad of [
    "http://app.thingface.com/parear?c=K7Q2M9XD", // not https
    "https://app.thingface.com.evil.example/parear?c=K7Q2M9XD", // a look-alike host
    "https://evil.example/parear?c=K7Q2M9XD",
    "https://app.thingface.com:8443/parear?c=K7Q2M9XD",
    "https://x@app.thingface.com/parear?c=K7Q2M9XD",
    "https://app.thingface.com/login?c=K7Q2M9XD",
    "https://app.thingface.com/parear?c=K7Q2M9X", // 7 characters
    "https://app.thingface.com/parear?c=K7Q2M9XU", // U is not Crockford
    "javascript:alert(1)",
    "nada",
  ]) {
    assert.equal(checkPairUrl(bad).ok, false, bad);
  }
});

test("explainNoUrl tells an owned board from one with no base", () => {
  assert.equal(explainNoUrl(["I (1) improv: sem código de pareamento (ESP_ERR_INVALID_STATE): nenhuma URL"]).kind, "sem-codigo");
  assert.equal(explainNoUrl(["nada a ver"]).kind, "desconhecido");
  // the firmware's lines since 30/10 (improv_no_url_text): one reason each
  const linha = (r) => `I (9) improv: URL de redirecionamento: nenhuma ${r}`;
  assert.equal(explainNoUrl([linha("(a placa já tem dono)")]).kind, "com-dono");
  assert.equal(explainNoUrl(["I (5) led: pareamento: a placa já tem dono", linha("(a placa já tem dono)")]).kind, "com-dono");
  assert.equal(explainNoUrl([linha("(sem a base de pareamento da nuvem)")]).kind, "sem-base");
  assert.equal(explainNoUrl([linha("(sem código de pareamento)")]).kind, "sem-codigo");
  // the line of before 30/10 named the three reasons: no longer taken for "no base"
  assert.equal(explainNoUrl([linha("(com dono, sem código ou sem a base de pareamento da nuvem)")]).kind, "desconhecido");
});

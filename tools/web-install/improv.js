// Improv Serial (improv-wifi.com/serial, version 1) for the onboarding page (F2 T12.3; scope §6.11, §12.4): a client
// of the example's improv.c over a Web Serial port, with no dependency, so the same module runs in the browser and in
// Node (tools/web-install/prova). ESP Web Tools has its own Improv client, but it drops every byte that is not a
// packet; this one keeps the board's log lines, so the page can say WHY no pairing link came (the board says it).
//
// The port is anything shaped like a Web Serial SerialPort that is already open: `readable` and `writable` streams of
// Uint8Array.

export const STATE = { READY: 0x02, PROVISIONING: 0x03, PROVISIONED: 0x04 };
const T_STATE = 0x01;
const T_ERROR = 0x02;
const T_RPC = 0x03;
const T_RESULT = 0x04;
const CMD_WIFI = 0x01;
const CMD_STATE = 0x02;
const CMD_INFO = 0x03;
const HEADER = [0x49, 0x4d, 0x50, 0x52, 0x4f, 0x56]; // "IMPROV"

export const ERRORS = {
  0x01: "pacote inválido",
  0x02: "comando desconhecido",
  0x03: "a placa não conseguiu entrar na rede (senha errada, rede de 5 GHz ou fora de alcance)",
  0x05: "nome de host inválido",
  0xfe: "a placa não respondeu no prazo",
  0xff: "erro desconhecido",
};

export class ImprovError extends Error {
  constructor(code, message) {
    super(message || ERRORS[code] || `erro ${code}`);
    this.code = code;
  }
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
// ESP-IDF log colors and other control bytes, so the lines read as text
const stripAnsi = (s) => s.replace(/\x1b\[[0-9;]*m/g, "").replace(/[\x00-\x08\x0b-\x1f\x7f]/g, "");

export function packet(type, data) {
  const p = [...HEADER, 1, type, data.length, ...data];
  let sum = 0;
  for (const b of p) sum = (sum + b) & 0xff;
  return new Uint8Array([...p, sum, 0x0a]);
}

export function rpc(cmd, data = []) {
  return packet(T_RPC, [cmd, data.length, ...data]);
}

function strings(data) {
  const out = [];
  const dec = new TextDecoder();
  let i = 0;
  while (i < data.length) {
    const n = data[i];
    out.push(dec.decode(new Uint8Array(data.slice(i + 1, i + 1 + n))));
    i += 1 + n;
  }
  return out;
}

export class ImprovClient {
  /** @param port an open Web Serial port; @param onLog(line) each line of the board's log, as it comes */
  constructor(port, { onLog } = {}) {
    this.port = port;
    this.onLog = onLog || (() => {});
    this.logs = []; // the last lines of the board's log
    this.state = undefined;
    this._buf = [];
    this._waiters = new Set();
    this._reader = undefined;
    this._loop = undefined;
  }

  start() {
    this._reader = this.port.readable.getReader();
    this._loop = this._read();
  }

  async close() {
    if (this._reader) {
      try {
        await this._reader.cancel();
      } catch (_) {
        /* already closed */
      }
      await this._loop;
      try {
        this._reader.releaseLock();
      } catch (_) {
        /* already released */
      }
      this._reader = undefined;
    }
  }

  async _read() {
    try {
      for (;;) {
        const { value, done } = await this._reader.read();
        if (done) break;
        if (value) this._feed(value);
      }
    } catch (_) {
      /* the port went away: the waiters time out */
    }
  }

  _feed(bytes) {
    const b = this._buf;
    for (const x of bytes) b.push(x);
    for (;;) {
      let at = -1;
      for (let i = 0; i + 6 <= b.length; i++) {
        if (HEADER.every((h, k) => b[i + k] === h)) {
          at = i;
          break;
        }
      }
      const textEnd = at < 0 ? b.length : at;
      const nl = b.indexOf(0x0a);
      if (nl >= 0 && nl < textEnd) {
        this._line(b.splice(0, nl + 1));
        continue;
      }
      if (at < 0) {
        // keep a possible start of a header; a line with no end is cut at 1 KB
        if (b.length > 1024) this._line(b.splice(0, b.length - 6));
        return;
      }
      if (at > 0) {
        // text before a packet, with no newline: it is a piece of a log line
        this._line(b.splice(0, at));
      }
      if (b.length < 9) return;
      const n = b[8];
      if (b.length < 10 + n) return;
      const p = b.splice(0, 10 + n);
      let sum = 0;
      for (let i = 0; i < p.length - 1; i++) sum = (sum + p[i]) & 0xff;
      if (sum !== p[p.length - 1] || p[6] !== 1) continue;
      this._packet(p[7], p.slice(9, 9 + n));
    }
  }

  _line(bytes) {
    const s = stripAnsi(new TextDecoder().decode(new Uint8Array(bytes))).trim();
    if (!s) return;
    this.logs.push(s);
    if (this.logs.length > 200) this.logs.shift();
    this.onLog(s);
  }

  _packet(type, data) {
    let ev;
    if (type === T_STATE) {
      this.state = data[0];
      ev = { type: "state", state: data[0] };
    } else if (type === T_ERROR) {
      ev = { type: "error", code: data[0] };
    } else if (type === T_RESULT) {
      ev = { type: "result", cmd: data[0], strings: strings(data.slice(2, 2 + data[1])) };
    } else {
      return;
    }
    for (const w of [...this._waiters]) w(ev);
  }

  /** Waits for the first event that `match` turns into a value (anything but undefined), or rejects on the timeout. */
  _wait(match, timeoutMs) {
    return new Promise((resolve, reject) => {
      const w = (ev) => {
        let v;
        try {
          v = match(ev);
        } catch (e) {
          done();
          reject(e);
          return;
        }
        if (v !== undefined) {
          done();
          resolve(v);
        }
      };
      const t = setTimeout(() => {
        done();
        reject(new ImprovError(0xfe));
      }, timeoutMs);
      const done = () => {
        clearTimeout(t);
        this._waiters.delete(w);
      };
      this._waiters.add(w);
    });
  }

  async _send(bytes) {
    const w = this.port.writable.getWriter();
    try {
      await w.write(bytes);
    } finally {
      w.releaseLock();
    }
  }

  /** Asks the state until the board answers (it may be booting: a reset on open, or just flashed). */
  async detect(timeoutMs = 15000) {
    const until = Date.now() + timeoutMs;
    for (;;) {
      const got = this._wait((ev) => (ev.type === "state" ? ev.state : undefined), 1000);
      await this._send(rpc(CMD_STATE));
      try {
        return await got;
      } catch (e) {
        if (Date.now() >= until) throw new ImprovError(0xfe, "a placa não respondeu ao Improv (firmware sem Improv, ou a porta errada)");
      }
    }
  }

  /** The state and, when provisioned, the redirect URLs (the board may wait ~11 s for its pairing code). */
  async currentState(timeoutMs = 20000) {
    const result = this._wait((ev) => {
      if (ev.type === "result" && ev.cmd === CMD_STATE) return ev.strings;
      if (ev.type === "error" && ev.code !== 0) throw new ImprovError(ev.code);
      return undefined;
    }, timeoutMs);
    const state = this._wait((ev) => (ev.type === "state" ? ev.state : undefined), 3000);
    result.catch(() => {}); // settled below or dropped
    await this._send(rpc(CMD_STATE));
    const st = await state;
    if (st !== STATE.PROVISIONED) return { state: st, urls: [] };
    return { state: st, urls: await result };
  }

  async info(timeoutMs = 3000) {
    const r = this._wait((ev) => (ev.type === "result" && ev.cmd === CMD_INFO ? ev.strings : undefined), timeoutMs);
    await this._send(rpc(CMD_INFO));
    const s = await r;
    return { firmware: s[0], version: s[1], chip: s[2], name: s[3] };
  }

  /** Sends the Wi-Fi; resolves with the redirect URLs, or rejects with the board's error. */
  async provision(ssid, password, timeoutMs = 45000) {
    const enc = new TextEncoder();
    const s = [...enc.encode(ssid)];
    const p = [...enc.encode(password)];
    if (s.length === 0 || s.length > 32) throw new ImprovError(0x01, "o nome da rede tem de ter de 1 a 32 bytes");
    if (p.length > 63) throw new ImprovError(0x01, "a senha tem no máximo 63 bytes");
    const r = this._wait((ev) => {
      if (ev.type === "result" && ev.cmd === CMD_WIFI) return ev.strings;
      if (ev.type === "error" && ev.code !== 0) throw new ImprovError(ev.code);
      return undefined;
    }, timeoutMs);
    await this._send(rpc(CMD_WIFI, [s.length, ...s, p.length, ...p]));
    return await r;
  }
}

// --- What the page makes of the answer ------------------------------------------------------------------------------

/** The portals whose /parear the page opens. Anything else is refused: the link comes from the board's firmware. */
export const PORTALS = ["app.thingface.com"];
const CODE = /^[0-9A-HJKMNP-TV-Z]{8}$/; // 8 characters of Crockford's base32 (scope §6.11)

/** Checks a redirect URL: https, one of the portals, path /parear, with the code in c. */
export function checkPairUrl(url, portals = PORTALS) {
  let u;
  try {
    u = new URL(url);
  } catch (_) {
    return { ok: false, reason: "a placa devolveu um link que não é uma URL" };
  }
  if (u.protocol !== "https:" || !portals.includes(u.hostname) || u.port !== "" || u.username || u.password) {
    return { ok: false, reason: `o link não é do portal (${u.origin}): a página não abre links de outro endereço` };
  }
  if (u.pathname !== "/parear") {
    return { ok: false, reason: `o link não é a página de pareamento (${u.pathname})` };
  }
  const code = u.searchParams.get("c") || "";
  if (!CODE.test(code)) {
    return { ok: false, reason: "o link não traz um código de pareamento válido" };
  }
  return { ok: true, url: u.href, code };
}

/** Why no link came, from the board's own log lines (improv.c and main.c of the example). */
export function explainNoUrl(logs) {
  const text = logs.join("\n");
  // The firmware's line says why (examples/led/main/improv_proto.c, improv_no_url_text). Until 30/10 one line named
  // the three reasons, "nenhuma (com dono, sem código ou sem a base de pareamento da nuvem)", and a board with an
  // owner was taken for one with no base; that old line now falls to the end, which names both.
  if (/nenhuma \(a placa já tem dono\)|pareamento: a placa já tem dono|DEVUI_ERR_HAS_OWNER/.test(text)) {
    return {
      kind: "com-dono",
      title: "A placa já tem dono",
      detail:
        "A placa foi gravada e entrou no Wi-Fi, mas já está pareada com uma conta: ela aparece no portal dessa conta e " +
        "não há pareamento novo a abrir. Para passá-la a outra conta, desvincule-a no portal, ou grave de novo " +
        "aceitando \"Erase device\", que dá a ela uma identidade nova.",
    };
  }
  if (/nenhuma \(sem a base de pareamento da nuvem\)/.test(text)) {
    return {
      kind: "sem-base",
      title: "A placa ainda não tem a base de pareamento",
      detail:
        "A placa entrou no Wi-Fi, mas nunca recebeu da nuvem o endereço da página de pareamento (a base de " +
        "pareamento, que vem na primeira conexão ao gateway). Sem ela, o firmware não monta link nenhum: por " +
        "segurança, o endereço do portal não vem gravado nele. Confira se essa rede tem internet e deixa sair para " +
        "a porta 443, espere a placa conectar e clique em \"Conferir a placa\" de novo.",
    };
  }
  if (/nenhuma \(sem código de pareamento\)|sem código de pareamento \(|devui_pair_begin/.test(text)) {
    return {
      kind: "sem-codigo",
      title: "A placa não gerou um código de pareamento",
      detail:
        "A placa recusou criar um código (veja o log abaixo). O caso comum é ela já ter dono: aí ela aparece na " +
        "conta do dono, e para mudar de conta é preciso desvinculá-la no portal ou apagá-la e gravar de novo.",
    };
  }
  return {
    kind: "desconhecido",
    title: "A placa não devolveu o link de pareamento",
    detail:
      "Ou ela ainda não recebeu a base de pareamento da nuvem, ou ela já tem dono. O log da placa, abaixo, diz qual.",
  };
}

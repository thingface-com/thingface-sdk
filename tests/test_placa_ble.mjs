// The steps of tools/placa-ble (web/prova.js) against a pretend board and app, in node with no dependency: all pass with
// both right, and each defect put on purpose makes the step that looks for it fail. The time is a pretend one too.
//
//     node tests/test_placa_ble.mjs
import { readFileSync } from "node:fs";
import { conferir, CONTADOR, CONTROLE, OUTRO, VALOR } from "../tools/placa-ble/web/prova.js";

const raiz = new URL("../tools/placa-ble/", import.meta.url);
let falhas = 0;
const conferido = (ok, o) => {
  console.log((ok ? "ok      " : "FALHOU  ") + o);
  if (!ok) falhas++;
};
const erro = (code) => Object.assign(new Error(code), { code });

/** The board and the app as the contract says (recursos-1 §5.5), or with one defect. */
function mundo(defeito) {
  let [ligado, avisar, ouvinte, ritmo, conta, valor, sobra, ligacoes] = [false, null, null, 0, 0, new Uint8Array(), 0, 0];
  const igual = (a, b) => a.service === b.service && a.char === b.char;
  const cair = () => {
    const f = avisar;
    ligado = false;
    avisar = ouvinte = null;
    ritmo = 0;
    if (defeito !== "fim-calado") f?.();
    if (defeito === "fim-dobrado") f?.();
  };
  const alvo = (a) => {
    if (a.device !== "placa") throw erro("INVALID");
    if (!ligado) throw erro(defeito === "fim-outro-codigo" ? "FAILED" : "CLOSED");
    if (igual(a, OUTRO) && defeito !== "servico-aberto") throw erro("DENIED");
  };
  const ble = {
    async connect(_, fim) {
      if (defeito === "nao-liga" || (defeito === "nao-volta" && ligacoes)) throw erro("FAILED");
      ligacoes++;
      [ligado, avisar] = [true, fim];
    },
    async close() {
      if (defeito === "fechar-avisa") return cair();
      [ligado, avisar, ouvinte, ritmo] = [false, null, null, 0];
    },
    async read(a) {
      alvo(a);
      return defeito === "leitura-curta" ? valor.slice(0, 20).buffer : valor.slice().buffer;
    },
    async write(a, dados) {
      alvo(a);
      if (igual(a, CONTADOR) && defeito !== "escreve-em-tudo") throw erro("INVALID");
      if (igual(a, VALOR)) valor = Uint8Array.from(dados);
      if (!igual(a, CONTROLE)) return;
      if (dados[0] === 1) [ritmo, conta, sobra] = [dados[1], 0, 0];
      if (dados[0] === 2) cair();
    },
    async listen(a, fn) {
      alvo(a);
      ouvinte = fn;
      return () => { if (defeito !== "nao-cala") ouvinte = null; };
    },
  };
  /** The time passes: the board notifies, and the app lets 50 a second through, the oldest lost. */
  const espera = async (ms) => {
    const n = ritmo * ms / 1000 + sobra;
    sobra = n % 1;
    const novos = Array.from({ length: Math.floor(n) }, () => ++conta);
    const cabem = defeito === "sem-teto" ? novos.length : Math.ceil(50 * ms / 1000);
    let vao = novos.slice(-cabem);
    if (defeito === "perde-um") vao = vao.filter((x) => x !== 5);
    if (defeito === "fora-de-ordem") vao.reverse();
    for (const x of vao) ouvinte?.(Uint8Array.of(x & 255, x >> 8, 0, 0).buffer);
  };
  return { ble, espera };
}

async function rodar(defeito) {
  const { ble, espera } = mundo(defeito);
  const falhou = [];
  let passos = 0;
  const erros = await conferir(ble, "placa", (ok, nome) => {
    passos++;
    if (!ok) falhou.push(nome);
  }, espera);
  return { erros, passos, falhou };
}

const certo = await rodar();
conferido(certo.erros === 0 && certo.passos === 13, `sem defeito: ${certo.passos} passos, ${certo.erros} falhas ${certo.falhou}`);

const DEFEITOS = {
  "nao-liga": "conectar",
  "leitura-curta": "escrever e ler 512 bytes",
  "perde-um": "10 por segundo chegam todos, em ordem",
  "fora-de-ordem": "200 por segundo: chegam em ordem, e no máximo 50 por segundo",
  "sem-teto": "200 por segundo: chegam em ordem, e no máximo 50 por segundo",
  "nao-cala": "calar",
  "servico-aberto": "o serviço que o produto não declara é recusado",
  "escreve-em-tudo": "escrever no que só se lê é recusado",
  "fim-calado": "a placa encerra, e a página fica sabendo uma vez",
  "fim-dobrado": "a placa encerra, e a página fica sabendo uma vez",
  "fim-outro-codigo": "depois do fim, ler é recusado",
  "nao-volta": "conectar de novo, sem escolher outra vez",
  "fechar-avisa": "fechar pela página não avisa do fim",
};
for (const [defeito, passo] of Object.entries(DEFEITOS)) {
  const { falhou } = await rodar(defeito);
  conferido(falhou.includes(passo), `${defeito}: reprova em "${passo}"${falhou.includes(passo) ? "" : `, e não só em [${falhou}]`}`);
}

// the firmware, the page and the declaration speak of the same service
const ino = readFileSync(new URL("equipamento/equipamento.ino", raiz), "utf8");
const uuid = (nome) => ino.match(new RegExp(`\\*${nome} = "([0-9a-f-]{36})"`))?.[1];
conferido(uuid("SERVICE") === VALOR.service && uuid("VALUE") === VALOR.char && uuid("COUNT") === CONTADOR.char &&
  uuid("CONTROL") === CONTROLE.char && uuid("OTHER") === OUTRO.service && uuid("OTHER_VALUE") === OUTRO.char, "os UUIDs do firmware são os da página");
const { services } = JSON.parse(readFileSync(new URL("celular.json", raiz), "utf8")).phone.ble;
conferido(services.length === 1 && services[0] === VALOR.service, "o celular.json declara o serviço, e só ele");

process.exit(falhas ? 1 : 0);

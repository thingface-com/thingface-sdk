// What tf.phone.ble has to do with the board of equipamento/, step by step. No DOM here: tests/test_placa_ble.mjs runs the
// same steps against a pretend board.
const SERVICO = '7f0a0001-5b1d-4c0e-9a53-2f6d1c7e8b10';
export const VALOR = { service: SERVICO, char: '7f0a0002-5b1d-4c0e-9a53-2f6d1c7e8b10' };
export const CONTADOR = { service: SERVICO, char: '7f0a0003-5b1d-4c0e-9a53-2f6d1c7e8b10' };
export const CONTROLE = { service: SERVICO, char: '7f0a0004-5b1d-4c0e-9a53-2f6d1c7e8b10' };
/** Of a service the board has and the product does not declare. */
export const OUTRO = { service: '7f0a0101-5b1d-4c0e-9a53-2f6d1c7e8b10', char: '7f0a0102-5b1d-4c0e-9a53-2f6d1c7e8b10' };

export const numero = (dados) => new DataView(dados).getUint32(0, true);
const iguais = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
const dormir = (ms) => new Promise((r) => setTimeout(r, ms));

/** Runs every step; `dizer(ok, step, detail)` for each. Returns how many failed. `espera` is only for the tests. */
export async function conferir(ble, device, dizer, espera = dormir) {
  let erros = 0;
  let fins = 0;
  const em = (alvo) => ({ device, ...alvo });
  const passo = async (nome, fazer) => {
    let ok = false;
    let detalhe;
    try {
      [ok, detalhe] = await fazer();
    } catch (e) {
      detalhe = e?.message ?? String(e);
    }
    if (!ok) erros++;
    dizer(ok, nome, detalhe);
    return ok;
  };
  const recusa = (codigo, fazer) => async () => {
    try {
      await fazer();
    } catch (e) {
      return [e?.code === codigo, e?.code ?? String(e)];
    }
    return [false, 'foi aceito'];
  };
  const ida = (n) => async () => {
    const dados = Uint8Array.from({ length: n }, (_, i) => (i * 7 + n) & 255);
    await ble.write(em(VALOR), dados);
    const volta = new Uint8Array(await ble.read(em(VALOR)));
    return [iguais(volta, dados), `${volta.length} de ${n} bytes`];
  };
  const ritmo = (n) => ble.write(em(CONTROLE), new Uint8Array([1, n]));

  if (!await passo('conectar', async () => { await ble.connect(device, () => { fins++; }); return [true]; })) return erros;
  await passo('escrever e ler 1 byte', ida(1));
  await passo('escrever e ler 512 bytes', ida(512));

  let ouvidos = [];
  let calar;
  const ouvir = (n, ms) => async () => {
    ouvidos = [];
    await ritmo(n);
    await espera(ms);
    await ritmo(0);
    await espera(300); // what was already on the way
    return [...ouvidos];
  };
  if (await passo('ouvir', async () => { calar = await ble.listen(em(CONTADOR), (d) => ouvidos.push(numero(d))); return [true]; })) {
    await passo('10 por segundo chegam todos, em ordem', async () => {
      const v = await ouvir(10, 3000)();
      return [v.length >= 20 && v.every((x, i) => x === i + 1), `${v.length} em 3 s`];
    });
    await passo('200 por segundo: chegam em ordem, e no máximo 50 por segundo', async () => {
      const v = await ouvir(200, 3000)();
      // 3 s and what was on the way: 4 windows of a second at the most
      return [v.length >= 60 && v.length <= 200 && v.every((x, i) => !i || x > v[i - 1]), `${v.length} em 3 s, até o ${v.at(-1)}`];
    });
    await passo('calar', async () => {
      calar();
      const v = await ouvir(10, 1000)();
      return [v.length === 0, `${v.length} depois de calar`];
    });
  }
  await passo('o serviço que o produto não declara é recusado', recusa('DENIED', () => ble.read(em(OUTRO))));
  await passo('escrever no que só se lê é recusado', recusa('INVALID', () => ble.write(em(CONTADOR), new Uint8Array([1]))));

  await passo('a placa encerra, e a página fica sabendo uma vez', async () => {
    await ble.write(em(CONTROLE), new Uint8Array([2]));
    for (let i = 0; i < 50 && !fins; i++) await espera(100);
    await espera(500);
    return [fins === 1, `avisada ${fins} vez(es)`];
  });
  await passo('depois do fim, ler é recusado', recusa('CLOSED', () => ble.read(em(VALOR))));
  await passo('conectar de novo, sem escolher outra vez', async () => {
    await espera(1000); // the board announces itself again
    await ble.connect(device, () => { fins++; });
    return [new Uint8Array(await ble.read(em(VALOR))).length === 512];
  });
  await passo('fechar pela página não avisa do fim', async () => {
    await ble.close(device);
    await espera(1000);
    return [fins === 1, `avisada ${fins} vez(es)`];
  });
  return erros;
}

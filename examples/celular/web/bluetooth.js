// Uma balança Bluetooth: a pessoa escolhe o aparelho uma vez, e o peso aparece a cada leitura que ele manda.
// 181d é o serviço "Weight Scale", o mesmo do celular.json, e 2a9d é a característica da medida.
import { dizer, explicar, mostrarSeHouver, permitido, phone } from './celular.js';

mostrarSeHouver('bluetooth', 'ble');
const conectar = document.getElementById('bluetooth-conectar');
let device = null; // vale até a página recarregar ou a pessoa escolher outro

/** O peso em kg, ou null: o primeiro byte diz a unidade, e os dois seguintes, o valor. */
function peso(dados) {
  if (dados.byteLength < 3) return null;
  const v = new DataView(dados);
  const valor = v.getUint16(1, true);
  return v.getUint8(0) & 1 ? valor * 0.01 * 0.45359237 : valor * 0.005;
}

conectar.addEventListener('click', async () => {
  conectar.disabled = true;
  try {
    if (!await permitido('bluetooth', 'ble')) return;
    if (!device) ({ device } = await phone.ble.pick()); // só a escolha precisa do toque
    dizer('bluetooth', 'Conectando…');
    await phone.ble.connect(device, () => {
      dizer('bluetooth', 'A conexão com a balança acabou. Conecte de novo.');
    });
    await phone.ble.listen({ device, service: '181d', char: '2a9d' }, (dados) => {
      const kg = peso(dados);
      if (kg !== null) dizer('bluetooth', `${kg.toFixed(1)} kg`);
    });
    dizer('bluetooth', 'Suba na balança.');
  } catch (e) {
    if (e?.code === 'INVALID') device = null; // a escolha não vale mais: o próximo toque escolhe de novo
    dizer('bluetooth', explicar(e));
  } finally {
    conectar.disabled = false;
  }
});

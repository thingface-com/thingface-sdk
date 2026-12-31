// The page of tools/placa-ble: the person chooses the board, and prova.js talks to it by tf.phone.
import * as tf from '/_devui/v1.js'; // never `import { phone }`: it stops the whole page where the lib is older
import { conferir, CONTADOR, CONTROLE, numero } from './prova.js';

const $ = (id) => document.getElementById(id);
const dizer = (texto) => { $('estado').textContent = texto; };
let device = null; // good until the page loads again

await tf.connect(); // after it, the app has already said what there is
const ble = tf.phone?.ble;

function ver(estados) {
  const estado = estados?.ble ?? 'unavailable';
  $('escolher').disabled = estado === 'unavailable';
  dizer(estado === 'unavailable' ? 'Sem Bluetooth aqui: abra no aplicativo, com o recurso "ble" declarado no produto.' : `Bluetooth: ${estado}`);
}
ver(tf.phone?.status());
tf.phone?.on(ver);

$('escolher').addEventListener('click', async () => {
  try {
    if (await tf.phone.request('ble') !== 'granted') return;
    const escolhido = await ble.pick();
    device = escolhido.device;
    dizer(`Placa: ${escolhido.name || 'sem nome'}`);
    $('conferir').disabled = $('ouvir').disabled = false;
  } catch (e) {
    dizer(`A escolha falhou: ${e?.code ?? e}`);
  }
});

$('conferir').addEventListener('click', async () => {
  $('conferir').disabled = $('ouvir').disabled = true;
  $('linhas').replaceChildren();
  const erros = await conferir(ble, device, (ok, o, detalhe) => {
    const li = document.createElement('li');
    li.textContent = `${ok ? 'passou' : 'FALHOU'}: ${o}${detalhe ? ` (${detalhe})` : ''}`;
    $('linhas').append(li);
  });
  dizer(erros ? `${erros} FALHARAM` : 'Tudo passou');
  $('conferir').disabled = $('ouvir').disabled = false;
});

// By hand: leave the screen, switch the Bluetooth off, take the board away, and see what the page hears.
$('ouvir').addEventListener('click', async () => {
  try {
    await ble.connect(device, () => dizer('A conexão acabou'));
    await ble.listen({ device, ...CONTADOR }, (d) => { $('contador').textContent = `Contador: ${numero(d)}`; });
    await ble.write({ device, ...CONTROLE }, new Uint8Array([1, 5]));
    dizer('Ouvindo');
  } catch (e) {
    dizer(`Falhou: ${e?.code ?? e}`);
  }
});

// O alarme que a interface cria: toca na hora, com o aplicativo fechado e sem internet.
import { dizer, explicar, mostrarSeHouver, permitido, phone } from './celular.js';

mostrarSeHouver('alarme', 'alarm');
const hora = document.getElementById('alarme-hora');

document.getElementById('alarme-ligar').addEventListener('click', async () => {
  try {
    if (!await permitido('alarme', 'alarm')) return;
    // a lista inteira, sempre: ela toma o lugar da anterior
    await phone.alarms.set([
      { id: 'remedio', text: 'Tomar o remédio', note: 'Com água', time: hora.value, days: [1, 2, 3, 4, 5, 6, 7] },
    ]);
    dizer('alarme', `Vai tocar todo dia às ${hora.value}.`);
  } catch (e) {
    dizer('alarme', explicar(e));
  }
});

document.getElementById('alarme-desligar').addEventListener('click', async () => {
  try {
    await phone.alarms.set([]); // lista vazia: nenhum alarme
    dizer('alarme', 'Desligado.');
  } catch (e) {
    dizer('alarme', explicar(e));
  }
});

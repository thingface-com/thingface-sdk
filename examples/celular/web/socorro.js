// O pedido de socorro: o botão só abre a tela do aplicativo. Quem pede é a pessoa, segurando o botão daquela tela.
import { dizer, explicar, mostrarSeHouver, permitido, phone } from './celular.js';

mostrarSeHouver('socorro', 'sos');

document.getElementById('socorro-abrir').addEventListener('click', async () => {
  try {
    if (!await permitido('socorro', 'sos')) return;
    await phone.sos.open();
    dizer('socorro', ''); // a página não sabe se o pedido foi feito: não escreva "socorro pedido"
  } catch (e) {
    dizer('socorro', explicar(e));
  }
});

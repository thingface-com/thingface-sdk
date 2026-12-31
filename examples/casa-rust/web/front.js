// Só o que não é ligação direta: o HTML já mostra os valores e manda os pedidos, pelos atributos tf.
import { connect } from '/_devui/v1.js';
import casa from './casa.js'; // gerado do casa.json

const aviso = document.getElementById('aviso');
const motivos = {
  sem_energia: 'O portão está sem energia.',
  offline: 'A placa está sem conexão.',
  timeout: 'A placa não respondeu. Veja se o portão abriu antes de tentar de novo.',
};

// um pedido que a página fez e não deu certo
document.addEventListener('tf-error', (e) => {
  const { code, reason } = e.detail;
  aviso.textContent = motivos[reason ?? code] ?? 'Não deu certo. Tente de novo.';
});

const thing = await connect(casa);

// a placa avisou: alguém apertou o botão dela
thing.on.portao.abrir = ({ tempo }) => {
  aviso.textContent = `Portão aberto pelo botão, por ${tempo} s.`;
};

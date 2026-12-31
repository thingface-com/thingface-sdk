// O que os outros arquivos têm em comum: a conexão, mostrar cada parte só quando dá, e o que dizer quando não dá.
import * as tf from '/_devui/v1.js'; // nunca `import { phone }`: onde a lib é antiga, derruba a página

export const dev = await tf.connect(); // depois dele, o aplicativo já disse o que existe
export const phone = tf.phone;

const AJUSTES = 'No aplicativo, abra os Ajustes deste dispositivo e toque em Recursos do celular.';
const MOTIVOS = {
  ask: '',
  granted: '',
  denied: `Você não permitiu. ${AJUSTES}`,
  suspended: 'Este recurso está suspenso pelo ThingFace.',
};
const ERROS = {
  DENIED: MOTIVOS.denied,
  SUSPENDED: MOTIVOS.suspended,
  UNAVAILABLE: 'Isto só funciona no aplicativo do ThingFace, no celular.',
  GESTURE: 'Toque no botão de novo.',
  HIDDEN: 'Volte à tela e toque no botão de novo.',
  RATE_LIMITED: 'Muitos pedidos seguidos. Espere um minuto.',
  BUSY: 'O celular está ocupado. Tente de novo.',
  TIMEOUT: 'O celular não respondeu. Tente de novo.',
  CLOSED: 'A conexão com o aparelho acabou. Conecte de novo.',
  FAILED: 'O aparelho recusou. Tente de novo.',
};

/** A frase para a pessoa, de um erro da lib. */
export const explicar = (e) => ERROS[e?.code] ?? 'Não deu certo. Tente de novo.';

/** Escreve na linha de recado da parte. */
export const dizer = (parte, texto) => {
  document.querySelector(`#${parte} output`).textContent = texto;
};

/** Mostra a parte só onde o recurso existe, e diz o motivo quando ele não está liberado. */
export function mostrarSeHouver(parte, recurso) {
  let antes;
  const ver = (estados) => {
    const estado = estados?.[recurso] ?? 'unavailable';
    if (estado === antes) return; // mudou outro recurso: o recado desta parte fica
    antes = estado;
    document.getElementById(parte).hidden = estado === 'unavailable';
    dizer(parte, MOTIVOS[estado] ?? '');
  };
  ver(phone?.status());
  phone?.on(ver); // a pessoa pode mudar nos Ajustes com a tela aberta
}

/** Pede a permissão, se ainda não há. Chame dentro do toque num botão. */
export async function permitido(parte, recurso) {
  if (await phone.request(recurso) === 'granted') return true;
  dizer(parte, phone.status()[recurso] === 'ask' ? 'Sem a permissão, esta parte não funciona. O resto continua igual.' : MOTIVOS[phone.status()[recurso]] ?? '');
  return false;
}

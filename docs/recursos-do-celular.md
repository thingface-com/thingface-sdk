# Recursos do celular: avisos, alarmes, localização e Bluetooth

O seu dispositivo pode usar o celular de quem tem o aplicativo do ThingFace: mandar um aviso, tocar um alarme na hora certa, ler a localização,
abrir um pedido de socorro e falar com um aparelho Bluetooth. Você não faz aplicativo nenhum.

| Recurso | Nome | Serve para | Quem pede | Exemplo |
|---|---|---|---|---|
| Aviso | `notice` | contar que algo aconteceu: "O portão abriu" | a placa | [`AvisoNoCelular`](../arduino/examples/AvisoNoCelular/AvisoNoCelular.ino) |
| Alerta | `alert` | o que não pode esperar: toca, também no silencioso, até alguém parar | a placa | [`AlertaNoCelular`](../arduino/examples/AlertaNoCelular/AlertaNoCelular.ino) |
| Alarme | `alarm` | tocar numa hora marcada, também sem internet | a placa ou a interface | [`AlarmesDaPlaca`](../arduino/examples/AlarmesDaPlaca/AlarmesDaPlaca.ino) e [`alarme.js`](../examples/celular/web/alarme.js) |
| Localização | `location` | saber onde o celular está, uma vez, a pedido | a interface | [`localizacao.js`](../examples/celular/web/localizacao.js) |
| Socorro | `sos` | a pessoa pedir ajuda a quem usa o mesmo dispositivo | a pessoa, pela interface | [`socorro.js`](../examples/celular/web/socorro.js) |
| Bluetooth | `ble` | ler e comandar um aparelho perto do celular | a interface | [`bluetooth.js`](../examples/celular/web/bluetooth.js) |

**Aviso, alerta ou alarme?** Se você já sabe a hora, use o alarme: ele fica guardado no celular e não depende da internet para tocar. Se algo
acabou de acontecer, use o aviso. Deixe o alerta para o que faz alguém levantar da cama, como um vazamento.

**Funciona no aplicativo para Android.** No navegador, a sua interface abre do mesmo jeito, sem esses recursos.

> **Ainda não está no aplicativo da Google Play (31/12/2026).** Você já pode declarar os recursos, escrever o código e testar no simulador. Nos celulares, eles passam a funcionar quando sair a versão do aplicativo com os recursos: até lá, a placa manda e nada chega.

## Três permissões, e as três precisam existir

1. **O produto declara** o que pode pedir e para quê. É o próximo passo deste guia.
2. **A pessoa permite**, para aquele dispositivo e naquele celular. Tudo começa desligado, e ela pode mudar de ideia quando quiser.
3. **O Android permite** ao aplicativo do ThingFace. O aplicativo cuida disso: explica à pessoa e abre a tela certa.

Cada pessoa decide por si. Um aviso só chega aos celulares em que alguém o permitiu.

## Declare no produto

A declaração fica no produto, e não no firmware nem na interface. A placa precisa estar registrada nesse produto. Escreva um arquivo como este:

```json
{
  "phone": {
    "notice": {
      "pt": "Avisar que o portão abriu ou ficou aberto.",
      "en": "Tell you that the gate opened or was left open."
    },
    "ble": {
      "pt": "Ler o peso da balança.",
      "en": "Read the weight from the scale.",
      "services": ["181d"]
    }
  }
}
```

E grave com a CLI do SDK, com a chave de publicação do produto:

```sh
python tools/devui.py phone push celular.json --project-key pk_... --key-file ~/.devui-chave
python tools/devui.py phone get --project-key pk_... --key-file ~/.devui-chave
```

O primeiro comando grava; o segundo mostra o que está valendo. O [`celular.json`](../examples/celular/celular.json) do exemplo tem os seis recursos.

- **Declare só o que usa.** A pessoa responde a cada recurso, e uma lista grande assusta.
- **A frase é o que ela lê antes de decidir.** Diga o que vai acontecer, em português e em inglês, com até 120 caracteres. "Avisar que o portão
  abriu" ajuda; "Notificações" não diz nada.
- **O arquivo vale inteiro.** Um recurso que saiu dele para de funcionar em todos os celulares.
- **Um recurso novo faz uma pergunta nova** a cada pessoa. Nada liga sozinho.
- **A placa que já está conectada só fica sabendo do aviso e do alerta na conexão seguinte.** Desligue e ligue a placa depois de declarar.
- **No Bluetooth**, `services` diz com quais serviços a interface pode falar: de 1 a 4.
- **Use cada recurso só para o que você escreveu.** A pessoa pode denunciar o abuso, e o ThingFace pode suspender o recurso do seu produto.

### A interface de vários dispositivos

A interface de uma [aplicação](cli.md#devui-app) junta vários dispositivos, e tem a própria declaração. O que a pessoa permite vale para a
aplicação inteira. O arquivo é o mesmo, sem `kinds`; o que muda no comando é quem declara, com a chave de publicação dele (aba Chaves, no portal):

```sh
python tools/devui.py phone push celular.json --app-product ID --key-file ~/.devui-chave-da-aplicacao
python tools/devui.py phone push celular.json --app ID --key-file ~/.devui-chave-da-aplicacao
```

- **`--app-product`** declara no Produto de Aplicação, para as aplicações de todos os clientes. **`--app`** declara numa aplicação que você mesmo
  publica, sem Produto de Aplicação.
- **Só três recursos:** `alarm`, `location` e `ble`, os que a interface pede. O aviso e o alerta são da placa: declare-os no produto dela, e a pessoa
  os permite por dispositivo. O pedido de socorro também só existe por dispositivo.

## Aviso: contar que algo aconteceu

Uma linha no firmware, com ou sem alguém com a interface aberta:

```cpp
devui_err_t e = DevUI.notify("O portão abriu", 1);
```

Em C, é `devui_notify("O portão abriu", 1, DEVUI_NOTICE, NULL)`. No celular, o título é o nome que a pessoa deu ao dispositivo, e o seu texto vem
embaixo.

- **O texto** tem até 120 bytes. Uma letra com acento ocupa 2. Não ponha o nome do dispositivo nem um link.
- **O tipo**, o `1` do exemplo, é um número seu, de 0 a 255. O aviso novo toma o lugar do último do mesmo tipo. Assim, "O portão abriu" e
  "O portão está aberto há 10 minutos" não se acumulam.
- **O toque abre a sua interface.** Para abrir numa tela, passe a [rota](rota.md) no fim, com ou sem a barra na frente:
  `DevUI.notify("O portão abriu", 1, DEVUI_NOTICE, "/portao")`. A rota só mostra a tela; ela não pode acionar nada.

A resposta diz o que fazer:

| Resposta | O que houve | O que fazer |
|---|---|---|
| `ESP_OK` | O aviso saiu da placa | Nada. Isso não quer dizer que alguém o leu |
| `ESP_ERR_INVALID_STATE` | A placa está sem conexão, ou ninguém a pareou | Tente de novo por alguns minutos, se ainda for verdade |
| `ESP_ERR_NO_MEM` | Não há espaço para enviar agora | Tente de novo em alguns segundos |
| `ESP_ERR_NOT_SUPPORTED` | O produto não declara o recurso, ou ele está suspenso | Confira a [declaração](#declare-no-produto) |
| `DEVUI_ERR_OVER_QUOTA` | Avisos demais | Espere. Veja os [limites](#limites) |
| `ESP_ERR_INVALID_ARG` | O texto ou a rota está fora das regras | Corrija o texto |

**Nada fica guardado.** O SDK não repete o aviso, e o primeiro acima do limite se perde mesmo com `ESP_OK`. Por isso o aviso não serve para o que
precisa chegar com certeza. O [exemplo](../arduino/examples/AvisoNoCelular/AvisoNoCelular.ino) tenta por 5 minutos e desiste: um "abriu" de uma hora
atrás só confunde.

## Alerta: tocar até alguém parar

É a mesma função, com outro nível:

```cpp
DevUI.notify("Vazamento na cozinha", 2, DEVUI_ALERT);
```

O celular toca, também no silencioso, e mostra uma tela por cima do que estiver aberto, até a pessoa parar. O alerta tem uma permissão só dele:
quem permitiu os avisos não permitiu os alertas.

São só **3 por hora e 10 por dia**. Mande um quando o problema começa, e não a cada leitura do sensor. O
[exemplo](../arduino/examples/AlertaNoCelular/AlertaNoCelular.ino) repete depois de uma hora, se a água continua lá.

Enquanto alguém pede socorro, o celular dessa pessoa fica mudo. O alerta que a sua placa mandar em resposta aparece nele sem som; nos outros
celulares, toca. O que ficar pendente toca quando o pedido acabar.

O alerta depende da internet, na placa e no celular. Uma sirene ligada na placa continua sendo a primeira defesa.

## Alarmes da placa

A placa manda uma lista de alarmes, e o celular guarda. Daí em diante, eles tocam na hora mesmo com a placa desligada e o celular sem internet.

A lista não fica inteira na memória. O SDK chama a sua função e pede um alarme de cada vez:

```cpp
bool alarme(uint16_t i, devui_alarm_t *a, void *) {
  a->id = i == 0 ? "manha" : "noite";
  a->text = i == 0 ? "Remédio da manhã" : "Remédio da noite";
  a->hour = i == 0 ? 8 : 21;
  a->minute = 0;
  a->days = 0x7F;   // todo dia; 0x1F é de segunda a sexta
  return true;
}

void aoResultado(const devui_alarms_result_t *r, void *) {
  // r->status: DEVUI_DB_OK quando a lista está em vigor
}

DevUI.alarmsSet(2, "remedios-1", alarme, aoResultado);
```

- **Vai sempre a lista inteira**, de até 64 alarmes, e ela toma o lugar da anterior. Para apagar todos, mande com `0`.
- **A etiqueta**, `"remedios-1"`, é o nome desta lista. A placa que reinicia chama a função de novo, e o SDK não reenvia a lista que já está em
  vigor. **Troque a etiqueta quando mudar um alarme**; senão, a mudança não sai da placa.
- **O `id`** tem até 16 letras minúsculas sem acento, números e `-`. Para mudar a hora de um alarme, mantenha o `id`.
- **O texto** tem até 60 caracteres. Há uma segunda linha opcional, em `a->note`, e a tela que abre, em `a->route`,
  com ou sem a barra na frente.
- **A hora é a do celular.** Para tocar uma vez só, use `a->at`, em segundos desde 1970, e deixe `hour`, `minute` e `days` em 0.
- **Responda sempre igual.** O SDK pode pedir o mesmo alarme duas vezes. Os textos precisam continuar existindo até a próxima chamada.
- **Chame a cada conexão**, quando vier o `DEVUI_EV_ONLINE`, e não só ao ligar. Um dono novo começa sem lista nenhuma. Sem conexão, a resposta é
  `ESP_ERR_INVALID_STATE`.

Os alarmes começam no celular do dono, que escolhe outros no aplicativo. A placa não fica sabendo quais são: só quantos, em `r->phones`.

No resultado, `DEVUI_DB_INVALID` diz que um alarme está fora das regras, e `r->bad` diz qual. Com `DEVUI_DB_LIMIT` ou `DEVUI_DB_UNAVAILABLE`, tente mais
tarde. O [exemplo](../arduino/examples/AlarmesDaPlaca/AlarmesDaPlaca.ino) trata todos.

## A placa sabe o que aconteceu no celular

Ligue a opção ao começar e trate o evento:

```cpp
void aoEvento(const devui_event_t *ev, void *) {
  if (ev->type != DEVUI_EV_PHONE) return;
  // ev->phone->kind diz o que foi; ev->phone->alarm, o id do alarme
}

devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
cfg.fw_version = "1.0.0";
cfg.options = DEVUI_OPT_PHONE;   // sem isto, o evento não vem
DevUI.onEvent(aoEvento);
DevUI.begin(cfg);
```

| `kind` | O que foi |
|---|---|
| `DEVUI_PHONE_ALARM_RANG` | um alarme da placa tocou |
| `DEVUI_PHONE_ALARM_STOPPED` | a pessoa parou o alarme |
| `DEVUI_PHONE_ALARM_SNOOZED` | ela pediu mais uns minutos; `at_ms` diz quando toca de novo |
| `DEVUI_PHONE_ALERT_STOPPED` | a pessoa parou um alerta |
| `DEVUI_PHONE_HELP_ASKED` | alguém pediu socorro |
| `DEVUI_PHONE_HELP_ENDED` | o pedido de socorro acabou |

- **Só guarde e devolva.** A função roda dentro do SDK. Trate o que chegou no `loop()`, como nos exemplos.
- **O evento pode não vir.** A placa sem conexão não o recebe depois. Não deixe uma sirene presa esperando por ele.
- **O socorro vem sem nome e sem lugar.** A placa pode acender a luz da frente, por exemplo.
- **Os alarmes criados pela interface não avisam a placa.**

## Na interface: antes dos quatro recursos

Importe a lib inteira e veja o que existe:

```js
import * as tf from '/_devui/v1.js'; // nunca `import { phone }`: onde a lib é antiga, derruba a página

const dev = await tf.connect(); // depois dele, a página já sabe o que existe
const estado = tf.phone?.status().alarm ?? 'unavailable';
```

| Estado | O que quer dizer | O que a página faz |
|---|---|---|
| `granted` | a pessoa permitiu | usa |
| `ask` | dá para pedir | mostra o botão e pede no toque |
| `denied` | ela recusou duas vezes | explica onde mudar |
| `suspended` | o ThingFace suspendeu o recurso | diz que não está disponível |
| `unavailable` | não há: é o navegador, um link de convidado, um aplicativo antigo, ou o produto não declara | esconde o botão |

Para pedir, chame `request` **dentro do toque num botão**. O aplicativo abre a tela dele, e a resposta é o estado novo:

```js
botao.addEventListener('click', async () => {
  if (await tf.phone.request('alarm') !== 'granted') return;
  // agora pode usar
});
```

- **Sem um toque nos últimos 5 segundos**, o pedido falha com `GESTURE`. Nunca peça ao abrir a página.
- **O estado pode mudar com a tela aberta.** `tf.phone.on((estados) => …)` avisa.
- **Só o `request` pergunta.** Usar um recurso ainda em `ask` falha com `DENIED`.

O [`celular.js`](../examples/celular/web/celular.js) do exemplo junta tudo isso em poucas funções, para copiar.

## Alarme pela interface

```js
await tf.phone.alarms.set([
  { id: 'remedio', text: 'Tomar o remédio', time: '08:00', days: [1, 2, 3, 4, 5] }, // 1 é segunda, 7 é domingo
  { id: 'consulta', text: 'Consulta', note: 'Leve os exames', at: 1800000000 },      // uma vez, em segundos
]);
```

As regras são as dos [alarmes da placa](#alarmes-da-placa): a lista vai inteira, com até 64, e `[]` apaga todos. As duas listas são separadas: a
da interface é da pessoa, e toca também no celular em que ela criar ou mudar um alarme.

O alarme de toda semana se renova sozinho enquanto o celular em que ele toca falar com a nuvem. Com 30 dias sem isso, ele para naquele celular, e o
aplicativo avisa 3 dias antes. A página não precisa mandar a lista de novo. Continua valendo a regra dos
[30 dias sem abrir o aplicativo](#o-que-o-android-não-deixa).

Um alarme errado falha com `INVALID`, e a mensagem do erro diz qual e por quê: `INVALID: alarms[1].time: …`. O `at` é em **segundos**; o
`Date.now()` dá milissegundos, então divida por 1000.

**Qual das duas usar?** Se a pessoa escolhe a hora na tela, use a da interface: não precisa mexer no firmware. Se a placa é quem sabe os horários, ou
eles mudam sem ninguém abrir a tela, use a da placa.

## Localização

```js
const { lat, lon, accuracy_m, at } = await tf.phone.location.once(); // no toque
```

É uma leitura, com a tela aberta, a cada toque. Não há como acompanhar a pessoa.

- **Olhe o `accuracy_m`.** É o erro, em metros. Dentro de um prédio, ou se a pessoa só permitiu a posição aproximada, ele pode passar de 1.000.
- **O `at`** é a hora da leitura, em segundos desde 1970.
- **A posição só vai à placa se a sua página mandar.** Mande só se precisar, e diga isso na frase da declaração.

## Pedido de socorro

```js
await tf.phone.sos.open(); // no toque
```

O botão da sua interface só **abre a tela** do aplicativo. Quem pede é a pessoa, segurando o botão daquela tela por 1 segundo. Nenhuma página pede
socorro sozinha, e a sua não fica sabendo se ela pediu.

O pedido toca nos celulares de quem tem acesso ao dispositivo e ligou o socorro. Eles veem a posição de quem pediu por até 60 minutos. A nuvem não
consegue ler essa posição.

Enquanto alguém pede socorro, o celular dessa pessoa fica mudo. O alerta que a sua placa mandar em resposta aparece nele sem som; nos outros
celulares, toca. O que ficar pendente toca quando o pedido acabar.

**Não prometa o que ele não faz.** O pedido não chama polícia, bombeiros nem ambulância. Ele depende de internet, de bateria e de alguém do outro
lado. Não o venda como equipamento de segurança.

## Bluetooth

A sua interface fala com um aparelho perto do celular, como uma balança ou um sensor. Funciona com Bluetooth de baixa energia (BLE).

```js
escolher.addEventListener('click', async () => {
  if (await tf.phone.request('ble') !== 'granted') return;
  const { device, name } = await tf.phone.ble.pick();         // a pessoa escolhe numa lista do aplicativo
  await tf.phone.ble.connect(device, () => mostrarFim());     // a função roda se a conexão cair
  const peso = { device, service: '181d', char: '2a9d' };
  await tf.phone.ble.listen(peso, (dados) => mostrar(dados)); // cada valor chega num ArrayBuffer
});
```

Também há `read(alvo)`, `write(alvo, bytes)`, com até 512 bytes, e `close(device)`. O alvo é o mesmo `{ device, service, char }`.

- **Só a escolha precisa do toque.** Depois dela, conecte, leia e escreva quando quiser.
- **A escolha vale até a página recarregar.** Não guarde o `device`.
- **Um aparelho por vez.** Escolher outro encerra a conexão do primeiro.
- **Sair da tela encerra a conexão.** Quando a pessoa volta, conecte e ouça de novo: `tf.visible?.on((visivel) => …)` avisa.
- **Declare o serviço.** Um serviço fora do `services` do produto falha com `DENIED`, e o aparelho sem nenhum deles não aparece na lista.
- **Até 50 valores por segundo** chegam à página. Se o aparelho manda mais, os mais velhos se perdem.

## Quando a pessoa não permite

Ela tem esse direito, e o resto do dispositivo precisa continuar igual.

- **Ofereça na hora em que faz sentido.** Um botão "Me avise quando abrir" explica melhor que uma pergunta ao abrir a página.
- **Recusou uma vez?** O estado continua `ask`. Deixe o botão no lugar e não insista.
- **Recusou duas vezes?** O estado vira `denied`, e o aplicativo não pergunta mais. Mostre o caminho: "No aplicativo, abra os Ajustes deste
  dispositivo e toque em Recursos do celular".
- **Tenha um plano B.** Sem a localização, deixe a pessoa digitar o endereço. Sem o alerta, a sirene da placa toca.
- **No firmware, não há o que tratar.** A placa não fica sabendo quem permitiu. O aviso que ninguém permitiu se perde.

Os erros da interface, além de `DENIED` e `UNAVAILABLE`:

| `e.code` | O que houve | O que dizer |
|---|---|---|
| `GESTURE` | faltou um toque | "Toque de novo" |
| `HIDDEN` | a pessoa saiu da tela | nada; tente quando ela voltar |
| `RATE_LIMITED` | pedidos demais, ou um igual ainda em curso | "Espere um minuto" |
| `BUSY` | o celular está ocupado com outro pedido | "Tente de novo" |
| `TIMEOUT` | não houve resposta | "Tente de novo" |
| `SUSPENDED` | o recurso está suspenso | "Não está disponível" |
| `INVALID` | a página mandou algo errado | é um erro do seu código: leia `e.message` |
| `CLOSED` | a conexão Bluetooth acabou | "Conecte de novo" |
| `FAILED` | o aparelho Bluetooth recusou | "Tente de novo" |

## Limites

| O quê | Limite |
|---|---|
| Avisos, por dispositivo | 5 seguidos, 10 por hora, 50 por dia |
| Alertas, por dispositivo | 3 por hora, 10 por dia |
| Avisos, por pessoa | 200 por dia, somando todos os dispositivos dela |
| Alertas, por pessoa | 50 por dia, somando todos os dispositivos dela |
| Alarmes numa lista | 64 |
| Trocas da lista da placa | 60 por hora |
| Pedidos da interface | 30 por minuto, um de cada tipo por vez |
| Bluetooth, depois da escolha | 20 pedidos por segundo |

O dia dos avisos vira à meia-noite UTC. Desligar e ligar a placa não zera a conta.

## O que o Android não deixa

Diga isto a quem usa o seu produto. Nenhum aplicativo consegue mudar:

- **Silêncio total.** Se a pessoa escolhe silenciar tudo, inclusive os alarmes, nem o alarme nem o alerta tocam. No silencioso comum e no Não perturbe que
  permite alarmes, eles tocam.
- **Aplicativo forçado a parar.** Quem abre os ajustes do Android e toca em "Forçar parada" fica sem avisos, alertas e alarmes até abrir o aplicativo
  de novo. Fechar o aplicativo na lista dos recentes não tem esse efeito.
- **Celular sem os serviços do Google.** Avisos, alertas e socorro não chegam; não conte também com os alarmes da placa. O alarme
  criado pela interface e a localização funcionam.
- **Celular sem internet.** Os alarmes que ele já tem tocam. Aviso atrasa até 1 hora e alerta, até 10 minutos; depois disso, eles se perdem.
- **Economia de bateria.** Alguns fabricantes param aplicativos em segundo plano. O aplicativo mostra à pessoa o que liberar.

E uma regra do ThingFace: a pessoa que passa **30 dias sem abrir o aplicativo** precisa entrar de novo, e até lá os alarmes e os avisos param. O mesmo
vale a cada 90 dias, também para quem o abre. O aplicativo avisa antes. O socorro continua.

## Onde funciona

| Onde | Aviso, alerta e alarmes da placa | Recursos na interface |
|---|---|---|
| Aplicativo, com a conta | sim | sim |
| Aplicativo, por link de convidado | não | não |
| Navegador | não | não |
| [Modo local](modo-local.md), direto na placa | não | não |

O convidado com conta também pode usar, se o dono não proibir.

**Produto no modo cofre:** a nuvem não pode ler o texto. O `notify` manda só o tipo e o nível, e o celular mostra a frase que você escreveu para aquele
tipo na declaração, em `kinds`: `"kinds": {"1": {"pt": "O portão abriu", "en": "The gate opened"}}`. São até 32 frases, de até 60 caracteres. A lista de
alarmes da placa não funciona nesse modo; a da interface, sim.

## Testar no computador

O simulador da [biblioteca da página](https://github.com/thingface-com/thingface-js) (Node.js 24 ou mais novo) tem um celular de mentira. Com o exemplo
deste guia:

```sh
git clone https://github.com/thingface-com/thingface-sdk
git clone https://github.com/thingface-com/thingface-js
cd thingface-js
npm ci
npm run sim -- ../thingface-sdk/examples/celular/web --device ../thingface-sdk/examples/celular/device.mjs \
  --phone notice=granted,alert=granted,alarm,location,sos,ble
```

Abra `http://127.0.0.1:8787/`. O painel "celular", à direita, mostra os avisos, os alertas e os alarmes, com botões para tocar, parar e adiar. Nele também
se permite, se nega e se suspende cada recurso. Então confira:

1. Negue um recurso duas vezes. O resto da página continua funcionando?
2. Troque um recurso para "não declarado". O botão dele some?
3. Conecte o Bluetooth e toque em "derrubar o Bluetooth". A página percebe?
4. Tire o `--phone` do comando. É o navegador: nada pode quebrar.

O alarme, no simulador, só toca pelo botão. O som, a tela por cima dos outros aplicativos e o silencioso só se veem num celular.

## Problemas comuns

| O que acontece | A causa provável |
|---|---|
| `notify` responde `ESP_ERR_NOT_SUPPORTED` | O produto não declara o recurso, ou a placa está registrada em outro produto. Acabou de declarar? Desligue e ligue a placa |
| `notify` responde `ESP_OK`, e nada chega | Ninguém permitiu os avisos deste dispositivo, ou o limite foi passado |
| Mudei um horário no firmware, e o celular toca no antigo | A etiqueta da lista é a mesma. Troque-a |
| O `DEVUI_EV_PHONE` nunca vem | Falta `DEVUI_OPT_PHONE` nas opções, ou o alarme é o da interface |
| Tudo é `unavailable` no aplicativo | O produto não declara nada, a página leu antes do `connect()`, ou o aplicativo é antigo |
| `GESTURE`, mesmo com um toque | Entre o toque e o pedido passaram mais de 5 segundos. Peça primeiro, carregue os dados depois |
| O alarme toca numa data estranha, ou falha com `INVALID` | O `at` está em milissegundos. Divida por 1000 |
| A página fica em branco, e o console fala em `does not provide an export named 'phone'` | `import { phone }` com uma lib antiga. Use `import * as tf` |
| O aparelho Bluetooth não aparece | O serviço dele não está no `services` do produto, ou ele já está conectado a outro celular |

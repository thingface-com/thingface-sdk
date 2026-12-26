# Rota: o voltar, o endereço e o atalho dentro da sua interface

Se a sua interface tem mais de uma tela, ela pode dizer ao ThingFace qual está aberta. Essa informação é a **rota**, um
caminho curto como `agenda/2`. Você muda uma parte pequena do código da página; o firmware não muda.

O que a pessoa ganha:

- **No navegador**, o voltar e o avançar percorrem as telas da sua interface, e o F5 volta à mesma tela.
- **O endereço copiado** abre direto naquela tela, para quem tem acesso ao dispositivo.
- **No aplicativo**, o voltar do Android volta uma tela por vez, em vez de sair do dispositivo.
- **Na tela inicial do celular**, a pessoa pode criar um atalho para uma tela, com o nome e o ícone que você sugerir.

**No navegador já funciona. No aplicativo, chega na próxima versão da Google Play.** Você já pode publicar a sua interface com rota: quando essa
versão sair, ela ganha o voltar e os atalhos sem mudar nada.

É opcional. Uma interface sem rota continua funcionando como antes, e o aplicativo oferece só o atalho do dispositivo.

## Em dois passos

1. No `<script type="module">` da página, importe a lib inteira e pegue a rota dela:

   ```js
   import * as tf from '/_devui/v1.js';

   // onde a lib não tem a rota, a mesma coisa só na memória da página
   const route = tf.route ?? { current: '', go(r) { this.current = r; mostrar(r); }, on() {} };
   ```

   Escreva `import * as tf`, nunca `import { route }`: onde a lib for antiga, o segundo derruba a página inteira.

2. Deixe uma função só, `mostrar(tela)`, desenhar as telas, e ligue-a **antes** do `connect()`. Daí em diante, cada toque que muda de
   tela chama `route.go`:

   ```js
   route.on(mostrar); // o toque, o voltar e o avançar passam todos por aqui
   mostrar(route.current); // a tela que o endereço ou o atalho pediu
   ```

A página inteira, com três telas, para copiar. Os horários estão escritos nela; os seus vêm da placa:

```html
<!doctype html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Irrigação</title>
</head>
<body>
<section id="inicio">
  <h1>Irrigação</h1>
  <button type="button" data-ir="agenda">Ver a agenda</button>
</section>
<section id="agenda" hidden>
  <h1>Agenda</h1>
  <button type="button" data-ir="agenda/1">06:00</button>
  <button type="button" data-ir="agenda/2">18:30</button>
</section>
<section id="editor" hidden>
  <h1>Horário <span id="qual"></span></h1>
  <button type="button" id="fechar">Fechar</button>
</section>

<script type="module">
import * as tf from '/_devui/v1.js';

// onde a lib não tem a rota, a mesma coisa só na memória da página
const route = tf.route ?? { current: '', go(r) { this.current = r; mostrar(r); }, on() {} };

// o nome de cada tela, para o atalho
const nome = (tela) => tela === '' ? null : tela === 'agenda' ? 'Agenda' : 'Horário ' + tela.split('/')[1];
const ir = (tela, mode) => route.go(tela, { mode, title: nome(tela) });

function mostrar(tela) { // a rota, como 'agenda/2'; '' é a tela inicial
  const item = /^agenda\/(\d+)$/.exec(tela);
  const secao = tela === '' ? 'inicio' : tela === 'agenda' ? 'agenda' : item ? 'editor' : null;
  if (!secao) return ir('', 'replace'); // uma rota que esta página não conhece
  for (const s of document.querySelectorAll('section')) s.hidden = s.id !== secao;
  if (item) document.getElementById('qual').textContent = item[1];
}

route.on(mostrar); // o toque, o voltar e o avançar passam todos por aqui
mostrar(route.current); // a tela que o endereço ou o atalho pediu

document.addEventListener('click', (e) => {
  const botao = e.target.closest('[data-ir]');
  if (botao) ir(botao.dataset.ir);
});
document.getElementById('fechar').addEventListener('click', () => ir('agenda', 'back'));

const dev = await tf.connect(); // só depois de a primeira tela estar pronta
</script>
</body>
</html>
```

**A rota não tem barra no começo:** `'agenda'`, `'agenda/2'`, e `''` para a tela inicial. Só no endereço ela aparece com uma, como em
`#r=/agenda/2`; quem a põe e a tira é o ThingFace.

Um exemplo maior, com os dados vindo da placa, um editor que salva, ícones e tema, está em
[`examples/rotas`](../examples/rotas/README.md).

## Abrir, trocar e fechar uma tela

`route.go(rota, { mode, title, icon })` muda a tela na hora: quando ele retorna, `route.current` já é a rota nova e as funções
de `route.on` já rodaram. O `mode` diz o que acontece com o voltar:

| `mode` | O que faz | Quando usar |
|---|---|---|
| `'push'` (o padrão) | Abre um passo novo. O voltar traz a tela de antes | A pessoa tocou para ir a outra tela |
| `'replace'` | Troca a tela no passo atual. O voltar não passa pela que saiu | A troca não foi um pedido da pessoa, como numa rota desconhecida |
| `'back'` | Volta ao passo mais próximo que tenha aquela rota. Se não há nenhum, age como `'replace'` | Fechar algo que foi aberto: um editor, uma janela, um item que foi apagado |

**Por que fechar com `'back'`.** A pessoa abriu a agenda, tocou num horário e fechou o editor:

| Como o editor fecha | Os passos que ficam | O voltar, a partir da agenda |
|---|---|---|
| `ir('agenda', 'back')` | início, **agenda** | vai ao início, como esperado |
| `ir('agenda')` | início, agenda, horário 2, **agenda** | reabre o editor que ela acabou de fechar |

O `'back'` também serve a quem entrou direto no editor, por um endereço ou por um atalho. Ali não há agenda atrás, e um
`history.back()` sairia do dispositivo.

Conte com isto:

- **No navegador, o avançar pode reabrir um editor fechado.** Ao entrar, carregue os dados de agora, não os de antes.
- **O voltar fecha o editor sem perguntar**, e a página não consegue impedi-lo. Se perder o que foi digitado for grave, guarde um
  rascunho.
- **Salvou? Confira a tela antes de fechar.** Enquanto a placa responde, a pessoa pode ter ido a outro lugar:

  ```js
  const rota = route.current;
  const resposta = await dev.request({ salvar: horario });
  if (resposta?.ok && route.current === rota) ir('agenda', 'back');
  ```

- **A mesma rota de novo não abre passo.** Só troca o nome e o ícone, e as funções de `route.on` não rodam.

### Quando o push não abre um passo

Para uma interface nunca prender a pessoa numa tela, o ThingFace transforma o `push` em `replace` em três casos. A tela muda do mesmo
jeito; só o voltar não passa por ela:

- **sem um toque recente da pessoa**: um `go` disparado por um temporizador, por uma mensagem da placa ou alguns segundos depois do toque;
- **até 1 segundo depois** de a pessoa voltar ou avançar;
- **depois de 10 passos em 10 segundos.**

## O nome e o ícone

No aplicativo, o menu do dispositivo tem **Criar atalho**. Com uma tela da sua interface aberta, fora da inicial, tem também **Criar atalho
desta tela**. A pessoa vê uma prévia, pode mudar o nome e confirma. A sua página não abre esse menu nem fica sabendo do atalho.

### O ícone do dispositivo

Uma linha no `<head>` do `index.html`, e um arquivo na pasta `web/`:

```html
<link rel="icon" href="icones/app.png">
```

Funciona mesmo numa interface que não usa rota. Sem ela, o atalho sai com o ícone do ThingFace. Escreva a linha no próprio `index.html`: o
aplicativo lê o arquivo publicado, e não vê o que um script acrescenta depois.

### O nome e o ícone de uma tela

Vão no `go`. Na página acima, é a função `ir` que os põe; com os ícones, ela fica assim:

```js
const icones = { agenda: 'icones/agenda.png' };
const ir = (tela, mode) => route.go(tela, { mode, title: nome(tela), icon: icones[tela] });
```

- **Todo `go` leva o nome, também o `'replace'` e o `'back'`.** Um `go` sem `title` deixa a tela sem nome, e o atalho dela sai com o nome do
  dispositivo. Com uma função como a `ir`, ele é posto num lugar só.
- **Ao abrir, a página não precisa dar nome à tela.** Aberta por um atalho, ela já começa com o nome e o ícone que você deu quando ele foi
  criado. Aberta por um endereço, no navegador, fica sem nome até o próximo `go`, e não faz falta: ali não há atalho.
- **Se o nome mudou com a tela aberta**, como o de um horário que a placa acabou de alterar, chame `ir(route.current)`: a rota é a mesma, e só o nome e o ícone
  são trocados. Faça isso só quando o nome mudar, não a cada mensagem, e nunca dentro de `mostrar()`: onde a lib não tem a rota, as
  duas funções se chamariam sem parar.
- **Sem `icon`**, vale o ícone do dispositivo.
- **Comece o nome pelo que distingue a tela.** Debaixo de um ícone cabem cerca de 10 caracteres. O `title` aceita até 60; acima
  disso, o nome inteiro é ignorado, sem erro. Se ele vem de um dado, corte-o antes.
- **Não ponha no nome o que não pode ficar à vista** na tela inicial do celular.

### As medidas do ícone

| O quê | Regra |
|---|---|
| Formato | PNG quadrado. SVG, ICO, `data:` e endereço de fora são ignorados |
| Lado | de 96 a 512 px; 192 px é uma boa medida |
| Tamanho | até 64 KB. Um desenho simples de 192 px fica em 2 ou 3 KB |
| Caminho | relativo ao `index.html`, dentro da pasta `web/`, sem `/` no começo: `icones/agenda.png` |
| Nome do arquivo | letras sem acento, números, `.`, `_` e `-`; até 100 caracteres com as pastas |

O aplicativo põe o desenho inteiro no meio de um fundo branco e coloca um selo do ThingFace no canto de baixo, à direita. Preencha o fundo do
desenho com uma cor e não deixe nada importante nesse canto. Arquivo fora das regras é ignorado, sem erro.

## As regras

### A rota só mostra uma tela, nunca aciona nada

**Este é o ponto mais importante.** O endereço com a rota pode chegar por mensagem, de outra pessoa. Abri-lo não pode ligar, abrir, apagar nem
gravar coisa alguma: a ação sempre espera um toque na tela.

- Certo: `portao` mostra a tela do portão, com o botão "Abrir".
- Errado: `portao/abrir` abre o portão.
- Certo: `agenda/2/apagar` mostra a pergunta "Apagar este horário?". Só o botão apaga.

O ThingFace não tem como conferir isso. A garantia é o seu código: dentro de `mostrar(tela)`, nenhum `dev.send` nem `dev.request` que mude algo.
O mesmo vale para a página inteira: carregar não aciona nada, nem ao abrir, nem depois de ler os dados, nem numa rota.

O aplicativo pode carregar a sua página antes do toque e deixá-la pronta, fora da vista. Enquanto `tf.visible?.current` for `false`, pause vídeo,
animação e leitura repetida; `tf.visible?.on((visivel) => …)` avisa quando parar e quando retomar.

### Nenhum segredo na rota

Ela fica no endereço, no histórico do navegador e no atalho. Senha, token e dado pessoal não entram, nem no `title`. A rota também
não dá acesso a nada: quem abre o endereço precisa ter acesso ao dispositivo, como sempre.

### A forma da rota

- Não começa com `/` e tem até 255 caracteres. A rota vazia, `''`, é a tela inicial.
- Numa rota montada em tempo de execução, uma barra na frente é aceita e vale o mesmo, mas `current` e `on` a entregam sem ela. Duas (`//x`)
  lançam `INVALID`. Prefira sempre sem a barra: o substituto em memória, o do `??`, não a tira.
- Letras sem acento, números, `-`, `_`, `.` e `/` servem. Espaço, acento, aspas e os sinais `# & ? < > \` não entram direto. Passe cada parte que
  vem de um dado pelo `encodeURIComponent`, e leia de volta com o `decodeURIComponent`:

  ```js
  ir('sensor/' + encodeURIComponent('Caixa d’água'));
  ```

- **O `decodeURIComponent` lança um erro** com um código que não forma um caractere, como em `sensor/%FF`, que é uma rota válida. Ponha-o num
  `try`/`catch` e trate a falha como [rota desconhecida](#a-rota-desconhecida). Sem isso, um endereço assim para a página antes do `connect()`.
- **Prefira um número a um nome:** `sensor/3` continua valendo se a pessoa mudar o nome do sensor.
- Uma rota ou um `mode` fora da forma faz o `go` lançar um erro com o código `INVALID`, e a tela não muda.

### A rota desconhecida

A rota pode vir de um endereço antigo, de um atalho criado antes de você mudar a interface ou digitada à mão. Quando `mostrar` não a reconhece,
vá para a tela inicial com `'replace'`, como no código acima. Uma tela que saiu da interface pode levar à que ficou no lugar dela.

### A rota que chega antes dos dados

Com o F5, um endereço ou um atalho, a página abre direto em `agenda/2` antes de a placa mandar a agenda. Não conclua que o item não existe:
espere. Isto vai antes do `route.on`:

```js
let agenda = null; // null: a placa ainda não mandou nada

function mostrarItem(id) {
  const titulo = document.getElementById('qual');
  if (!agenda) { titulo.textContent = '(esperando a placa…)'; return; }
  const horario = agenda.find((x) => String(x.id) === id);
  if (!horario) return ir('agenda', 'back'); // agora sim: ele foi apagado
  titulo.textContent = horario.hora;
}
```

Em `mostrar()`, troque a linha que escrevia o número por esta. Ela tem de ser **a última da função**, porque pode mudar de tela:

```js
if (item) mostrarItem(item[1]);
```

E isto, depois do `connect()`:

```js
const receber = (m) => {
  if (!Array.isArray(m?.agenda)) return;
  agenda = m.agenda;
  mostrar(route.current); // a tela que estava esperando
};
if (dev.lastKnown) receber(dev.lastKnown.data);
dev.on('message', receber);
```

Se a tela tem campos, preencha-os só ao entrar nela. Senão, cada mensagem da placa desfaz o que a pessoa está digitando. O
[exemplo](../examples/rotas/README.md) mostra como.

### A janela que o voltar deve fechar

Com uma janela aberta, a pessoa espera que o voltar feche só a janela. Dê a ela uma rota própria. No HTML, um botão dentro do editor e a janela
fora dele:

```html
<button type="button" id="pedir">Apagar</button>
```

```html
<dialog id="apagar">
  <p>Apagar este horário?</p>
  <button type="button" id="cancelar">Cancelar</button>
  <button type="button" id="confirmar">Apagar o horário</button>
</dialog>
```

Em `mostrar()`, troque a linha do `item` por esta, que aceita a rota nova:

```js
const item = /^agenda\/(\d+)(\/apagar)?$/.exec(tela);
```

Ainda em `mostrar()`, abra ou feche a janela conforme a rota. Este trecho vem **antes** da linha do `mostrarItem`: depois dela, a janela de um
horário já apagado ficaria aberta sobre a agenda.

```js
const janela = document.getElementById('apagar');
if (item?.[2] && !janela.open) janela.showModal();
if (!item?.[2] && janela.open) janela.close();
```

E, fora dela, os toques:

```js
document.getElementById('pedir').addEventListener('click', () => ir(`${route.current}/apagar`)); // agenda/2/apagar
document.getElementById('cancelar').addEventListener('click', () => document.getElementById('apagar').close());
document.getElementById('apagar').addEventListener('close', () => { // pelo botão, pelo Esc ou pelo voltar
  const [lista, id, apagar] = route.current.split('/');
  if (apagar) ir(`${lista}/${id}`, 'back');
});
document.getElementById('confirmar').addEventListener('click', () => {
  // aqui vai o pedido à placa; quando ela confirmar:
  ir('agenda', 'back');
});
```

**Para somar um pedaço à rota, escreva `` `${rota}/apagar` ``, e não `rota + '/apagar'`.** O `devui pack` e a nuvem recusam um texto entre aspas ou
crases que comece com `/` e uma letra ou um número: para eles, é um [caminho absoluto](ui-na-csp.md#o-que-a-página-não-pode). O simulador não avisa.

### Não mexa no `#` nem no histórico

Quem cuida do histórico é o ThingFace. Numa interface com rota, não use `location.hash = …`, `history.pushState`, `history.back()` nem links para
`#alguma-coisa`: cada um cria um passo a mais, e a pessoa precisa voltar duas vezes. Também não leia a rota do `#` da página: ele traz o
[tema](aparencia.md#o-tema-claro-e-o-escuro) e a rota de quando a página abriu, e não muda depois.

## Se a sua interface já navega pelo `#`

| Antes | Depois |
|---|---|
| `location.hash = '#/agenda'` | `ir('agenda')` |
| `addEventListener('hashchange', …)` | `route.on(mostrar)` |
| ler `location.hash` ao abrir | `mostrar(route.current)` |
| `history.back()` para fechar | `ir('agenda', 'back')` |
| `location.replace('#/')` | `ir('', 'replace')` |

Se há muitos links `<a href="#/agenda">`, não precisa trocá-los um a um. Este trecho os transforma em rota:

```js
document.addEventListener('click', (e) => {
  const link = e.target.closest('a[href^="#/"]');
  if (!link) return;
  e.preventDefault(); // sem isto, o link cria um passo próprio
  ir(link.getAttribute('href').slice(2)); // sem o "#/"
});
```

As rotas podem ser as mesmas que você já usava, sem o `#/` do começo. Tire todo o código antigo do `#` de uma vez: os
dois juntos dão passos em dobro.

## Onde funciona

| Onde a interface abre | Voltar | Recarregar na mesma tela | Endereço copiado | Atalho no celular |
|---|---|---|---|---|
| Navegador, com a conta | sim | sim | abre na tela | não |
| Navegador, página pública | sim | sim | abre na tela | não |
| Navegador, link de convidado | sim | sim | abre na tela inicial | não |
| Navegador, produto no modo cofre | sim | sim | abre na tela inicial | não |
| Aplicativo, com a conta | sim | sim | não há | sim |
| Aplicativo, link de convidado | sim | sim | não há | não |
| [Modo local](modo-local.md), direto na placa | não | não | não | não |

- **Uma aplicação com vários dispositivos** segue as mesmas linhas de quem abre com a conta.
- **No aplicativo**, o voltar por telas e os atalhos chegam na próxima versão da Google Play. Na de hoje, a interface abre na tela inicial dela e o
  voltar sai do dispositivo. A seta da barra de cima sempre sai do dispositivo em um toque.
- **No modo cofre**, o endereço não leva a rota porque o nome de uma tela pode revelar algo. O atalho existe, e o aplicativo avisa que o nome e o
  ícone dele ficam à vista.
- **Onde diz "não"**, a sua interface funciona do mesmo jeito: as telas trocam, e só o histórico não existe. O mesmo vale para uma versão antiga da lib
  ou do aplicativo. Por isso, deixe sempre um botão para fechar ou voltar dentro da página.

## Testar no computador

O simulador da [biblioteca da página](https://github.com/thingface-com/thingface-js) (Node.js 24 ou mais novo) guarda a rota no endereço, como o
ThingFace. Com o exemplo deste guia:

```sh
git clone https://github.com/thingface-com/thingface-sdk
git clone https://github.com/thingface-com/thingface-js
cd thingface-js
npm ci
npm run sim -- ../thingface-sdk/examples/rotas/web --device ../thingface-sdk/examples/rotas/device.mjs
```

Abra `http://127.0.0.1:8787/`. Se a porta estiver ocupada, ponha `--port 8791` no fim do comando e abra a 8791.

**Para a sua interface**, troque o primeiro caminho pela sua pasta `web/`. O `--device` é a placa simulada: sem ele, ela só devolve o que recebe,
e uma tela que espera dados fica esperando. Copie o [`device.mjs`](../examples/rotas/device.mjs) do exemplo, troque as mensagens pelas da sua
placa e passe o seu arquivo. Para uma prova rápida, tire o `--device` e escreva a mensagem em "o dispositivo manda à página", no painel do
simulador.

Então confira:

1. Navegue por todas as telas. O fim do endereço acompanha, com uma barra na frente da rota: `#r=/agenda/2`.
2. Volte e avance: a mesma tela, sem recarregar a página.
3. Aperte F5 numa tela de dentro e volte: a tela de antes ainda está lá.
4. Abra um editor, feche pelo botão e volte: ele não pode reabrir.
5. Copie o endereço de um editor e abra em outra aba. Feche o editor: a lista tem de aparecer.
6. Troque o fim do endereço por `#r=/nao-existe` e aperte F5: a tela inicial.
7. Abra pelo endereço uma tela com um botão que aciona algo: nada pode acontecer sozinho.
8. Troque `tf.route` por `undefined` na linha do `const route` e navegue: as telas têm de trocar igual. Depois desfaça.

O registro, à direita, mostra cada troca de rota e diz quando um `push` virou `replace`. O atalho e o voltar do Android não existem no
simulador: veja-os no aplicativo.

## Problemas comuns

| O que acontece | A causa provável |
|---|---|
| A página fica em branco, e o console fala em `does not provide an export named 'route'` | `import { route }` com uma lib antiga. Use `import * as tf` |
| A tela inicial pisca antes da certa | O primeiro `mostrar` só roda depois do `await connect()`. Ponha antes |
| O F5 sempre volta à tela inicial | A página chama `route.go('')` ao abrir. Ao abrir, só mostre `route.current` |
| É preciso voltar duas vezes | Sobrou um `location.hash`, um `pushState` ou um link para `#…` |
| O voltar reabre o editor fechado | Ele fecha com `'push'`. Use `'back'` |
| O voltar pula uma tela | O `push` virou `replace`: veja [quando isso acontece](#quando-o-push-não-abre-um-passo) |
| `route.go` lança `INVALID` | Há espaço, acento ou `?` na rota. Use `encodeURIComponent` em cada parte |
| O `devui pack` diz `caminho absoluto fora de /_devui/` | Um texto entre aspas ou crases com a barra na frente. Numa rota, escreva `'agenda'`, e não `'/agenda'`; num pedaço dela, `` `${rota}/apagar` ``, e não `rota + '/apagar'` |
| O campo se apaga enquanto a pessoa digita | A tela é redesenhada a cada mensagem da placa. Preencha os campos só ao entrar |
| "Criar atalho desta tela" não aparece | A tela aberta é a inicial (a rota é `''`), ou o aplicativo é antigo |
| O atalho sai com o nome do dispositivo | O último `go` foi sem `title`, ou com um de mais de 60 caracteres |
| A janela fica aberta sobre a lista | Em `mostrar()`, o trecho da janela está depois do `mostrarItem`. Ponha [antes](#a-janela-que-o-voltar-deve-fechar) |
| A tela fica em "esperando a placa" no simulador | Falta o `--device` com as mensagens da sua placa |
| O atalho sai com o ícone do ThingFace | O PNG está fora das [medidas](#as-medidas-do-ícone), ou o caminho está errado |
| O tema errado aparece ao abrir numa tela | O código compara o `#` inteiro com `#theme=dark`. Use a leitura do [guia de aparência](aparencia.md#em-dois-passos) |

# Aparência: as cores do ThingFace na sua interface

A interface do seu dispositivo abre dentro do ThingFace, no navegador e no aplicativo, e ocupa a tela logo abaixo da
barra do topo. Com as mesmas cores, ela parece parte do mesmo lugar. **Seguir este guia é opcional**: a nuvem não confere
cor nenhuma, e um produto com marca própria pode usar as próprias cores. Mesmo assim, vale ler
[O tema claro e o escuro](#o-tema-claro-e-o-escuro), que serve para qualquer paleta.

## Em dois passos

1. Ponha isto no `<head>` do `index.html`, nesta ordem. Os arquivos de estilo vêm da nuvem e não ocupam nada no seu firmware:

   ```html
   <meta name="viewport" content="width=device-width, initial-scale=1">
   <script>
   (function () {
     var m = /(?:^#|&)theme=(dark|light)(?:&|$)/.exec(location.hash);
     if (m) document.documentElement.dataset.theme = m[1];
   })();
   </script>
   <link rel="stylesheet" href="/_devui/lib/thingface-ui@1/thingface-fonts.css">
   <link rel="stylesheet" href="/_devui/lib/thingface-ui@1/thingface-tokens.css">
   <link rel="stylesheet" href="/_devui/lib/thingface-ui@1/thingface-ui.css">
   ```

   O `thingface-tokens.css` são as cores, nos dois temas. Os outros dois são opcionais: o `thingface-fonts.css` é a letra, e o
   `thingface-ui.css`, os [componentes prontos](#os-componentes-prontos).

2. No fim do `<body>`, depois do `connect()`, acompanhe a troca de tema com a página aberta. O `type="module"` é
   obrigatório por causa do `import`:

   ```html
   <script type="module">
     import { connect } from '/_devui/v1.js';
     const dev = await connect();
     const tema = (u) => { if (u.theme) document.documentElement.dataset.theme = u.theme; };
     tema(dev.user);
     dev.on('user', tema);
   </script>
   ```

Daí em diante, use as variáveis no lugar de cores escritas à mão: `color: var(--tf-text)`, nunca `color: #0b1220`. É
isso que faz a página trocar de tema sozinha.

Há uma página completa em [`visual/web`](../visual/web/index.html). Para vê-la no computador, sem placa, use o
simulador da [biblioteca da página](https://github.com/thingface-com/thingface-js) (Node.js 24 ou mais novo):

```sh
git clone https://github.com/thingface-com/thingface-sdk
git clone https://github.com/thingface-com/thingface-js
cd thingface-js
npm ci
npm run sim -- ../thingface-sdk/visual/web --device ../thingface-sdk/visual/device.mjs
```

Abra `http://127.0.0.1:8787/`: a placa simulada fica no painel da direita, onde também se troca o tema (escolha
e clique em "trocar"). O simulador não põe o `#theme=` no
endereço: nele, o tema chega só depois do `connect()`. Para testar o `<script>` do `<head>`,
abra a interface pelo portal.

## As versões do link

| No link | O que chega | Quando usar |
|---|---|---|
| `thingface-ui@1` | A versão 1 mais nova que publicamos | O padrão. Se ajustarmos uma cor, a sua interface acompanha, sem você publicar nada |
| `thingface-ui@1.0.1` | Sempre os mesmos bytes | Quando nada pode mudar sem você ver antes |

- **Dentro da versão 1, nenhuma variável nem classe some.** Um valor pode mudar, e um nome novo pode entrar. O que quebraria a
  sua página vira `thingface-ui@2`, e o `@1` continua no ar.
- **Só existem esses dois formatos.** `thingface-ui@1.0` ou um link sem versão respondem 404.
- **No [modo local](modo-local.md) o link não funciona:** a página vem da placa, que não tem esses arquivos. Se a sua
  interface também abre assim, [copie os arquivos](#copiar-os-arquivos).

As versões que existem estão em [`visual/versions.json`](../visual/versions.json).

### Copiar os arquivos

Copie da pasta [`visual/thingface-ui`](../visual/thingface-ui) para a sua pasta `web/` os arquivos que usar e troque os links
por caminhos relativos:

```html
<link rel="stylesheet" href="thingface-tokens.css">
<link rel="stylesheet" href="thingface-ui.css">
```

Os dois ocupam cerca de 4 KB no pacote, já comprimidos. A letra pesa mais: cada peso da Sans custa de 22 a 25 KB, e o da Mono,
15 KB. Se a levar, copie o `thingface-fonts.css`, só os `.woff2` dos pesos que usar e o `LICENSE`, que traz a licença da fonte, com o
nome `LICENSE.txt` (o `devui pack` recusa arquivo sem extensão). Apague do CSS os `@font-face` dos que ficaram de fora.

## O tema claro e o escuro

A pessoa escolhe o tema no ThingFace: claro, escuro ou automático. No portal, a escolha é da conta; no aplicativo, é do
celular, e as duas podem ser diferentes. A sua página fica sabendo de dois jeitos, e precisa dos
dois:

| Quando | De onde vem | O que fazer |
|---|---|---|
| Ao abrir | O endereço da página termina em `#theme=dark` ou `#theme=light` | Ler num `<script>` do `<head>`, antes do CSS. Assim a página já nasce na cor certa |
| Com a página aberta | `dev.user.theme` e o evento `dev.on('user', …)` | Trocar o `data-theme` do `<html>` |

- **Não use só o `prefers-color-scheme`.** Ele diz o tema do sistema, e a pessoa pode ter escolhido outro no ThingFace. O
  `thingface-tokens.css` só recorre a ele quando ninguém disse o tema.
- **No [modo local](modo-local.md)** não há `#theme=`, e `dev.user.theme` é `null`: vale o tema do sistema. Por isso o
  código acima ignora o `null`.
- **Pinte sempre o fundo.** Uma página sem `background` aparece sobre branco, também no tema escuro. O
  `thingface-ui.css` pinta o `<html>` e o `<body>`; sem ele, escreva
  `html { background: var(--tf-bg); color: var(--tf-text); }`.
- **Não use o `#` do endereço para as próprias telas.** Ele traz o tema e pode trazer mais, como em `#theme=dark&route=…`: por isso o
  código acima procura só o `theme=`. Para o voltar e o F5 respeitarem as suas telas, use a [rota](rota.md).
- **Se a interface tem mais de um arquivo HTML**, o `#theme=` só vem no primeiro. Ponha o tema em uso no link para os
  outros: `config.html#theme=dark`.

## As cores

As variáveis levam nomes em inglês e o prefixo `--tf-`. O valor muda com o tema; o nome, não.

### Fundos e contornos

<!-- cores:fundos -->

| Variável | Claro | Escuro | Para quê |
|---|---|---|---|
| `--tf-bg` | `#f5f6f8` | `#0a101a` | Fundo da página inteira |
| `--tf-surface` | `#ffffff` | `#131c2b` | Cartão, painel, tabela |
| `--tf-surface-2` | `#eef1f4` | `#1a2537` | Área dentro de um cartão: trilho, cabeçalho de tabela |
| `--tf-field` | `#ffffff` | `#0d1522` | Fundo de campo de texto |
| `--tf-hover` | `#f0f2f5` | `#1b273a` | Botão ou linha sob o ponteiro |
| `--tf-border` | `#e4e7ec` | `#263247` | Contorno de cartão, divisor |
| `--tf-border-strong` | `#d5dae1` | `#34435c` | Contorno de botão secundário |
| `--tf-border-control` | `#808a99` | `#6a7a93` | Contorno de campo e de controle desligado |

<!-- /cores -->

O fundo da página é o mesmo do portal e do aplicativo, então a emenda entre os dois some. Ponha o conteúdo em cartões
(`--tf-surface` com contorno `--tf-border`), e não solto sobre o fundo.

### Texto

<!-- cores:texto -->

| Variável | Claro | Escuro | Para quê |
|---|---|---|---|
| `--tf-text` | `#0b1220` | `#e8ecf3` | Texto principal, títulos e valores |
| `--tf-text-muted` | `#4d5766` | `#a3aec0` | Rótulos, unidades, descrições |
| `--tf-text-subtle` | `#5f6b7e` | `#8593a8` | Texto de exemplo do campo, detalhes |
| `--tf-text-disabled` | `#9aa3af` | `#5c6a80` | Só em controle desabilitado |
| `--tf-link` | `#1d4fd0` | `#93c5fd` | Link e ícone de informação |

<!-- /cores -->

### Ação e escolha

<!-- cores:acao -->

| Variável | Claro | Escuro | Para quê |
|---|---|---|---|
| `--tf-accent` | `#f2a93b` | `#f2a93b` | Fundo do botão principal |
| `--tf-accent-hover` | `#e69a26` | `#f7c46f` | O mesmo, sob o ponteiro |
| `--tf-on-accent` | `#0e1a2b` | `#0e1a2b` | Texto e ícone sobre `accent` |
| `--tf-accent-border` | `#c27a0e` | `#f2a93b` | Contorno do botão principal |
| `--tf-accent-text` | `#8f5400` | `#f2a93b` | Âmbar como texto, ícone ou traço |
| `--tf-accent-soft` | `#fdf0d5` | `rgba(242, 169, 59, 0.14)` | Fundo tingido sob `accent-text` |
| `--tf-control` | `#0e1a2b` | `#d9dee5` | Chave ligada, opção escolhida, barra |
| `--tf-on-control` | `#ffffff` | `#0e1a2b` | Marca e texto sobre `control` |
| `--tf-focus` | `#2563eb` | `#93c5fd` | Anel de foco do teclado |

<!-- /cores -->

- **Âmbar é a ação principal**, uma por tela: Salvar, Aplicar, Ligar. Os outros botões ficam neutros.
- **Sobre âmbar, o texto é sempre `--tf-on-accent`**, o azul-marinho, nos dois temas. Branco sobre âmbar não se lê.
- **Âmbar como texto é `--tf-accent-text`**, não `--tf-accent`: no tema claro, o âmbar vivo sobre branco não se lê.
- **Chave ligada e opção escolhida usam `--tf-control`**, marinho no claro e prata no escuro. O âmbar fica livre para o
  botão, e o verde, para o estado.

### Estado

<!-- cores:estado -->

| Variável | Claro | Escuro | Para quê |
|---|---|---|---|
| `--tf-ok` | `#0f766e` | `#1fb6a6` | Texto de online e de sucesso |
| `--tf-ok-solid` | `#0e9384` | `#1fb6a6` | Ponto ou barra de online e sucesso |
| `--tf-ok-bg` | `#e3f5f1` | `rgba(31, 182, 166, 0.12)` | Fundo do aviso de sucesso |
| `--tf-ok-border` | `#a5dcd3` | `#1c5a55` | Contorno do aviso de sucesso |
| `--tf-warn` | `#8a4b08` | `#fbbf24` | Texto de atenção |
| `--tf-warn-solid` | `#c27a0e` | `#f2a93b` | Ponto ou barra de atenção |
| `--tf-warn-bg` | `#fef3e2` | `rgba(245, 158, 11, 0.14)` | Fundo do aviso de atenção |
| `--tf-warn-border` | `#f2d09a` | `#6a4d14` | Contorno do aviso de atenção |
| `--tf-danger` | `#b42318` | `#f87171` | Texto de erro e de ação destrutiva |
| `--tf-danger-solid` | `#c8291d` | `#cf3a3a` | Fundo do botão que confirma o perigo |
| `--tf-on-danger` | `#ffffff` | `#ffffff` | Texto sobre `danger-solid` |
| `--tf-danger-bg` | `#fdecea` | `#3a1714` | Fundo do aviso de erro |
| `--tf-danger-border` | `#f2b8b2` | `#7c2b26` | Contorno do aviso de erro |
| `--tf-info-bg` | `#e8f1fb` | `#132538` | Fundo do aviso de informação |
| `--tf-info-border` | `#b9d2f3` | `#24446e` | Contorno do aviso de informação |

<!-- /cores -->

- **O verde-água quer dizer online ou "deu certo".** Fora dos gráficos, não o use para outra coisa.
- **A cor nunca vai sozinha.** Escreva também a palavra ("Offline", "Pouca água"): quem não distingue as cores precisa
  dela.
- **As variáveis `-solid` são para formas** (ponto, barra, fundo de botão). Para texto, use a sem sufixo.

### Gráficos

<!-- cores:dados -->

| Variável | Claro | Escuro | Para quê |
|---|---|---|---|
| `--tf-data-1` | `#c27a0e` | `#f2a93b` | Primeira série |
| `--tf-data-2` | `#0e9384` | `#1fb6a6` | Segunda série |
| `--tf-data-3` | `#2563eb` | `#93c5fd` | Terceira série |
| `--tf-data-4` | `#808a99` | `#6a7a93` | Comparação, período anterior |

<!-- /cores -->

Diferencie as séries também pelo traço (contínuo e tracejado) ou por um rótulo. O vermelho fica para o
erro: num gráfico, uma linha vermelha parece defeito.

## Letra, espaço e cantos

| O quê | Valor | Variável |
|---|---|---|
| Letra | IBM Plex Sans, com a do sistema de reserva | `--tf-font-sans` |
| Letra de código, chave, MAC | IBM Plex Mono, com a do sistema de reserva | `--tf-font-mono` |
| Texto comum | 15 px, linha de 22 px | |
| Texto de apoio | 13 px, linha de 20 px; nada menor | |
| Campo de texto | 16 px; com menos, o iPhone amplia a página ao tocar | |
| Altura de botão e campo | 44 px, para o dedo | |
| Espaços | 4, 8, 12, 16, 20, 24 e 32 px | `--tf-space-1` a `--tf-space-6`, e `--tf-space-8` |
| Cantos | 4 px em barra, 8 px em botão e campo, 12 px em cartão | `--tf-radius-s`, `--tf-radius`, `--tf-radius-l` |
| Selo, chave | totalmente redondo | `--tf-radius-full` |
| Sombra | cartão; o que flutua sobre a página | `--tf-shadow-1`, `--tf-shadow-2` |
| Foco do teclado | anel de duas cores, em `box-shadow` | `--tf-focus-ring` |

**A letra vem do `thingface-fonts.css`:** IBM Plex Sans nos pesos 400, 500 e 600 e IBM Plex Mono no 400, com os caracteres
latinos. O navegador baixa só os pesos que a página usa, de 15 a 25 KB cada um, e pode baixá-los de novo a cada abertura,
porque a interface roda isolada. Se ela é muito aberta pela rede do celular, dispense a letra: sem esse arquivo, a página usa a letra do
sistema, e tudo bem: são as cores que fazem a maior parte do trabalho. Uma fonte de outro endereço, como o Google Fonts, não
carrega ([A interface dentro da CSP](ui-na-csp.md)).

## Os componentes prontos

O `thingface-ui.css` traz só classes, sem JavaScript. Se preferir copiar, leve o arquivo inteiro, ou o primeiro bloco (o da
página) e os que usar.

| Classe | O que é |
|---|---|
| `tf-page` | A coluna da página, com margens e o espaço entre os cartões |
| `tf-card`, `tf-grid`, `tf-row` | Cartão; grade que vira uma coluna no celular; linha com algo em cada ponta |
| `tf-title`, `tf-heading`, `tf-muted`, `tf-value`, `tf-mono` | Título, título de cartão, texto de apoio, número grande, código |
| `tf-button`, com `tf-button-primary`, `tf-button-danger` ou `tf-button-danger-solid` | Botão neutro, principal, de perigo, e o que confirma o perigo |
| `tf-field`, `tf-label`, `tf-input`, `tf-range`, `tf-error` | Campo com rótulo, entrada, controle deslizante, erro do campo |
| `tf-switch` | Chave liga e desliga: `<input type="checkbox" role="switch" class="tf-switch">` |
| `tf-segmented` | Uma escolha entre poucas: botões com `aria-pressed`, que a sua página troca no clique |
| `tf-badge`, com `tf-badge-ok`, `tf-badge-warn` ou `tf-badge-danger` | Selo de estado, com o ponto |
| `tf-note`, com `tf-note-ok`, `tf-note-warn` ou `tf-note-danger` | Aviso em caixa; sem sufixo, informação |
| `tf-meter`, com `tf-meter-ok`, `tf-meter-warn` ou `tf-meter-danger` | Barra de nível: `<div class="tf-meter"><i style="width: 40%"></i></div>` |

Um cartão com chave:

```html
<section class="tf-card">
  <div class="tf-row">
    <div>
      <h2 class="tf-heading" id="t-bomba">Bomba de irrigação</h2>
      <p class="tf-muted">Desligada</p>
    </div>
    <input class="tf-switch" type="checkbox" role="switch" aria-labelledby="t-bomba">
  </div>
</section>
```

Uma escolha entre poucas, com o clique:

```html
<div class="tf-segmented" id="modo" role="group" aria-label="Modo">
  <button type="button" aria-pressed="true">Automático</button>
  <button type="button" aria-pressed="false">Manual</button>
</div>
```

```js
const modo = document.getElementById('modo');
modo.addEventListener('click', (e) => {
  const escolhido = e.target.closest('button');
  if (escolhido) for (const b of modo.children) b.setAttribute('aria-pressed', String(b === escolhido));
});
```

## O menu no celular

Se a sua interface tem mais de uma tela, este é o menu do aplicativo do ThingFace, adaptado para ela: uma barra solta embaixo,
em forma de pílula, com o conteúdo passando por trás. A aba em uso é uma pílula âmbar com ícone e nome; as outras
mostram só o ícone. Ao tocar, a pílula desliza até a aba nova.

Ele não disputa lugar com o do aplicativo, que some quando a interface de um dispositivo abre.

- **De duas a quatro abas.** Com uma tela só, não há menu. Com mais, junte telas.
- **Nomes curtos**, de uma palavra: "Painel", "Histórico", "Ajustes".
- **A barra ocupa a largura da tela**, com 16 px de margem de cada lado, até 480 px. No aplicativo, ela divide a linha com um
  botão "+", de parear. A sua interface não precisa dele, a não ser que a pessoa cadastre itens nela
  ([as medidas do "+"](#o-botão-mais-se-houver-o-que-adicionar)).
- **Evite** a barra colada embaixo, de ponta a ponta.

### O código do menu

Precisa do `thingface-tokens.css`. O estilo, no `<head>`, depois dos arquivos do ThingFace:

```html
<style>
  .menu {
    --tabs: 3; --bar: min(100vw - 32px, 480px); --room: calc(var(--bar) - 12px - 2px * var(--tabs));
    /* a aba em uso: 162 px, ou menos se as outras ficarem com menos de 48 */
    --pill: max(var(--room) / var(--tabs), min(162px, var(--room) - 48px * (var(--tabs) - 1)));
    --other: calc((var(--room) - var(--pill)) / (var(--tabs) - 1));
    --slide: .4s cubic-bezier(.34, 1.2, .64, 1);
    position: fixed; inset: auto 0 0; z-index: 10; display: flex; justify-content: center;
    padding: 36px 0 max(20px, env(safe-area-inset-bottom)); pointer-events: none; /* a faixa de gestos do aparelho */
    background: linear-gradient(to top, var(--tf-bg) 38%, transparent);
  }
  .menu-bar {
    position: relative; display: flex; gap: 2px; width: var(--bar); height: 64px; padding: 5px;
    border: 1px solid var(--tf-border); border-radius: 32px; background: var(--tf-surface);
    box-shadow: var(--tf-shadow-2); box-sizing: border-box; pointer-events: auto;
  }
  @supports (color: light-dark(#000, #fff)) {
    .menu-bar {
      border-color: light-dark(var(--tf-border), var(--tf-border-strong)); background: light-dark(#ffffff, #1c283b);
      box-shadow: 0 12px 32px light-dark(rgba(16, 26, 44, .14), rgba(2, 6, 14, .34)),
        0 2px 6px light-dark(rgba(16, 26, 44, .08), rgba(2, 6, 14, .18));
    }
  }
  .menu-pill {
    position: absolute; top: 5px; left: 5px; width: var(--pill); height: 52px; border-radius: 26px;
    background: var(--tf-accent); transition: transform var(--slide);
    transform: translateX(calc(var(--at, 0) * (var(--other) + 2px)));
  }
  .menu-bar button {
    position: relative; flex: none; display: flex; align-items: center; justify-content: center;
    width: var(--other); height: 52px; padding: 0; border: 0; border-radius: 26px; background: none;
    color: var(--tf-text-muted); font: 600 14px/20px var(--tf-font-sans); cursor: pointer;
    -webkit-tap-highlight-color: transparent; transition: width var(--slide), color .2s;
  }
  .menu-bar button[aria-selected="true"] { width: var(--pill); color: var(--tf-on-accent); }
  .menu-bar button:focus-visible { outline: 2px solid transparent; box-shadow: var(--tf-focus-ring); }
  .menu-bar svg {
    flex: none; width: 24px; height: 24px; fill: none; stroke: currentColor; stroke-width: 2;
    stroke-linecap: round; stroke-linejoin: round; transition: transform .15s;
  }
  .menu-bar button:active svg { transform: scale(.86); }
  .menu-bar [aria-selected="true"] svg { fill: currentColor; fill-opacity: .24; }
  /* o nome só aparece na aba em uso, no fim do caminho; o leitor de tela lê todos */
  .menu-bar span {
    max-width: 0; overflow: hidden; white-space: nowrap; text-overflow: ellipsis; opacity: 0;
    transition: max-width var(--slide), margin var(--slide), opacity .1s;
  }
  .menu-bar [aria-selected="true"] span {
    max-width: calc(var(--pill) - 52px); margin-left: 8px; opacity: 1;
    transition: max-width var(--slide), margin var(--slide), opacity .15s .25s;
  }
  /* o fim da página para acima do menu */
  body { padding-bottom: calc(100px + max(20px, env(safe-area-inset-bottom))); }
  /* a tela que entra vem de fora: sem este corte, o celular alarga a página e a barra pula */
  .screens { overflow-x: clip; }
  .menu-enter { animation: menu-enter .3s ease-out; }
  @keyframes menu-enter { from { opacity: 0; transform: translateX(var(--from)); } }
  @media (prefers-reduced-motion: reduce) {
    .menu *, .menu-enter { animation: none !important; transition: none !important; }
  }
</style>
```

As telas e o menu, no `<body>`. O `.screens` envolve todas as telas, vai de uma borda à outra da janela e deixa o menu de
fora. Mudou o número de abas? Troque também o `--tabs` do estilo:

```html
<div class="screens">
  <div class="tf-page" id="p-home" role="tabpanel" aria-labelledby="t-home">…</div>
  <div class="tf-page" id="p-history" role="tabpanel" aria-labelledby="t-history" hidden>…</div>
  <div class="tf-page" id="p-settings" role="tabpanel" aria-labelledby="t-settings" hidden>…</div>
</div>

<div class="menu">
  <div class="menu-bar" role="tablist" aria-label="Menu">
    <div class="menu-pill" role="presentation"></div>
    <button type="button" role="tab" id="t-home" aria-controls="p-home" aria-selected="true">
      <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 11l8-7 8 7v9h-5v-6H9v6H4z"/></svg>
      <span>Painel</span>
    </button>
    <button type="button" role="tab" id="t-history" aria-controls="p-history" aria-selected="false" tabindex="-1">
      <svg viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 2"/></svg>
      <span>Histórico</span>
    </button>
    <button type="button" role="tab" id="t-settings" aria-controls="p-settings" aria-selected="false" tabindex="-1">
      <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 8h8m4 0h4M4 16h4m4 0h8"/><circle cx="14" cy="8" r="2"/><circle cx="10" cy="16" r="2"/></svg>
      <span>Ajustes</span>
    </button>
  </div>
</div>
```

E a troca de tela, no `<script type="module">` do fim do `<body>`, **antes** do `connect()`. Mudou as abas? Troque também o `routes`. Se o seu
script já importa a lib como `tf`, não repita a primeira linha:

```js
import * as tf from '/_devui/v1.js';
const routes = ['', 'historico', 'ajustes']; // a rota de cada aba, na ordem delas; '' é a primeira
const bar = document.querySelector('.menu-bar');
const tabs = [...bar.querySelectorAll('[role="tab"]')];
const scrolls = tabs.map(() => 0); // cada tela volta para onde estava
let at = 0;
function open(i) {
  if (i === at) return;
  scrolls[at] = window.scrollY;
  tabs.forEach((tab, n) => {
    tab.setAttribute('aria-selected', String(n === i));
    tab.tabIndex = n === i ? 0 : -1;
    document.getElementById(tab.getAttribute('aria-controls')).hidden = n !== i;
  });
  const panel = document.getElementById(tabs[i].getAttribute('aria-controls'));
  panel.style.setProperty('--from', i > at ? '36px' : '-36px'); // entra pelo lado para onde a pílula andou
  panel.classList.add('menu-enter');
  bar.style.setProperty('--at', i);
  at = i;
  window.scrollTo(0, scrolls[i]);
}
const go = (i) => tf.route ? tf.route.go(routes[i], { title: tabs[i].textContent.trim() }) : open(i);
const show = (route) => {
  const i = routes.indexOf(route);
  if (i < 0) return tf.route.go('', { mode: 'replace' }); // rota desconhecida: a primeira aba
  open(i);
};
tf.route?.on(show);
show(tf.route?.current ?? '');
tabs.forEach((tab, i) => tab.addEventListener('click', () => go(i)));
bar.addEventListener('keydown', (e) => { // as setas do teclado trocam de aba
  const step = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
  if (!step) return;
  go((at + step + tabs.length) % tabs.length);
  tabs[at].focus();
});
```

Se a tela precisa se atualizar ao abrir, faça isso no fim da função `open`.

**O `routes` dá a cada aba um endereço.** Com ele, o voltar e o F5 do navegador e o voltar do Android respeitam a aba aberta, e a pessoa pode
criar um atalho para ela na tela inicial do celular. Onde a lib não tem esse recurso, o menu troca de aba do mesmo jeito. O ícone do atalho e as
telas dentro de uma aba estão em [Rota](rota.md).

### As medidas do menu

| O quê | Valor |
|---|---|
| Barra | 64 px de altura, cantos de 32 px, contorno de 1 px |
| Posição | 16 px de cada lado e 20 px até o fim da tela, ou a faixa de gestos do aparelho, se for maior |
| Aba em uso | 162 × 52 px, cantos de 26 px |
| Outras abas | dividem o que sobra, com 2 px entre elas; nunca menos de 48 px |
| Ícone e nome | ícone de 24 px, 8 px entre os dois, nome em 14 px com peso 600 |
| Degradê atrás da barra | do fundo da página até transparente, passando 36 px acima dela |
| Movimento da pílula | 0,4 s, com um leve repique; o nome aparece no último terço |
| Entrada da tela | 0,3 s, vindo 36 px do lado para onde a pílula andou |
| Ícone sob o dedo | encolhe para 0,86 |

| Cor de quê | Claro | Escuro |
|---|---|---|
| Fundo da barra | `#ffffff` | `#1c283b` |
| Contorno da barra | `--tf-border` | `--tf-border-strong` |
| Aba em uso | `--tf-accent` | `--tf-accent` |
| Ícone e nome sobre ela | `--tf-on-accent` | `--tf-on-accent` |
| Ícone das outras | `--tf-text-muted` | `--tf-text-muted` |

O fundo da barra no tema escuro é um tom só dela, sem variável: por isso está escrito no código. O ícone da aba em uso é
preenchido com 24% da própria cor.

- **O âmbar do menu diz onde a pessoa está.** O botão principal da tela continua âmbar, e continua sendo um só.
- **Um aviso numa aba** é um ponto de 12 px no canto do ícone, contando 2 px de contorno: `--tf-accent` com contorno da cor da
  barra ou, com a aba em uso, `--tf-on-accent` com contorno `--tf-accent`. Diga o motivo também no `aria-label` do botão,
  depois do nome.
- **Quem pediu menos animação no aparelho** recebe a troca direta; o código já faz isso.
- **Arrastar o dedo para trocar de tela** existe no aplicativo e não está neste código. Se o fizer, deixe livres os 32 px de cada
  borda, que são do gesto de voltar do sistema, e não o ligue sobre um controle deslizante.

### O botão mais, se houver o que adicionar

Só para interface em que a pessoa cadastra itens, como agendas ou sensores. É um círculo de 64 px, a 10 px da barra, com o
mesmo fundo, contorno e sombra dela, e o "+" de 26 px em `--tf-accent-text`. A barra perde 74 px de largura:
`--bar: min(100vw - 106px, 480px)`. Ele precisa de `pointer-events: auto`, porque o `.menu` deixa o toque passar.

## Padrões de tela no celular

A maioria das pessoas abre a interface pelo celular. Estes são os padrões do aplicativo do ThingFace que servem a qualquer
interface de dispositivo. As peças são as [prontas](#os-componentes-prontos), menos as fichas de filtro, que têm o código abaixo.

### A ordem da tela

1. **Avisos**, se houver.
2. **O estado de agora**: o que o dispositivo está fazendo e a medida principal.
3. **Os controles** mais usados.
4. **O resto**: programação, histórico, ajustes.

- **Aviso não se esconde atrás de um toque.** Com mais de um, todos aparecem, do mais grave para o menos grave. Cada um diz o que
  aconteceu, o que a pessoa pode fazer e, se houver, traz o botão que resolve.
- **O que quase ninguém usa fica recolhido**, num "Avançado" no fim. Se algo de lá estiver ligado, mostre fora dele: quem usa
  precisa saber.
- **Muitos ajustes viram um índice**: uma linha por assunto, com ícone, nome e um resumo do que há dentro. Cada linha abre a sua tela.

### Tela, janela ou folha

| Use | Quando | Exemplo |
|---|---|---|
| Tela | há campo a preencher ou algo para ler antes de decidir | editar um horário |
| Janela, no centro | uma pergunta de sim ou não | apagar o histórico |
| Folha, que sobe de baixo | escolher entre poucas opções | o que fazer com um item da lista |

Abra uma por vez, e deixe um botão visível para fechar cada uma.

### Escolher e filtrar

- **Chave** para o que liga e desliga na hora, sem "Salvar". Se o comando falhar, a chave volta ao que era e a tela diz por quê.
- **`tf-segmented`** para duas ou três opções de nome curto.
- **Lista de opções**, uma por linha e com uma frase de explicação, quando a pessoa precisa entender a diferença entre elas.
- **Fichas numa linha que rola de lado** para filtrar uma lista por mais de três assuntos. Deixe a última aparecer cortada: é o que
  diz que há mais.

```html
<div class="chips" role="group" aria-label="Filtrar o histórico">
  <button type="button" aria-pressed="true">Tudo</button>
  <button type="button" aria-pressed="false">Temperatura</button>
  <button type="button" aria-pressed="false">Umidade</button>
  <button type="button" aria-pressed="false">Alarmes</button>
  <button type="button" aria-pressed="false">Energia</button>
</div>
```

```css
.chips { display: flex; gap: 8px; overflow-x: auto; padding: 4px; scrollbar-width: none; }
.chips button {
  flex: none; min-height: 44px; padding: 0 16px; border: 1px solid var(--tf-border-control);
  border-radius: 22px; background: transparent; color: var(--tf-text-muted); font: 600 14px/20px var(--tf-font-sans);
}
.chips button[aria-pressed="true"] { border-color: var(--tf-control); background: var(--tf-control); color: var(--tf-on-control); }
.chips button:focus-visible { outline: none; box-shadow: var(--tf-focus-ring); }
```

O clique é o mesmo do `tf-segmented`.

### Ações que apagam ou param algo

- O botão diz a ação: "Apagar o histórico", nunca "Sim" ou "OK". A pergunta diz o que se perde e se dá para voltar atrás.
- O botão de perigo é vermelho (`tf-button-danger-solid`), nunca o âmbar da ação principal.
- **O que está travado continua à vista**, desabilitado, com o motivo escrito e onde se destrava.

### Carregando, vazio e falha

- **Falha não é vazio.** "Nenhum registro" só quando a placa respondeu que não há. Se a leitura falhou, diga, ofereça "Tentar de novo" e
  mantenha o que já estava na tela, com a hora.
- **Vazio explica** o que vai aparecer ali e quando.
- **Uma parte que falha não derruba o resto** da tela.

## Com a cor da sua marca

Dá para manter o conjunto e trocar só a cor de ação. Redefina as variáveis num CSS seu, carregado depois. **Repita todas
nos três blocos**, mesmo as que não mudam de um tema para o outro: a que faltar num bloco escuro volta ao âmbar no tema
escuro.

```css
:root {
  --tf-accent: #6d28d9; --tf-accent-hover: #5b21b6; --tf-on-accent: #ffffff;
  --tf-accent-border: #6d28d9; --tf-accent-text: #6d28d9; --tf-accent-soft: #ede9fe;
}
@media (prefers-color-scheme: dark) {
  :root:not([data-theme="light"]) {
    --tf-accent: #6d28d9; --tf-accent-hover: #5b21b6; --tf-on-accent: #ffffff;
    --tf-accent-border: #a78bfa; --tf-accent-text: #c4b5fd; --tf-accent-soft: #2e1f52;
  }
}
:root[data-theme="dark"] {
  --tf-accent: #6d28d9; --tf-accent-hover: #5b21b6; --tf-on-accent: #ffffff;
  --tf-accent-border: #a78bfa; --tf-accent-text: #c4b5fd; --tf-accent-soft: #2e1f52;
}
```

Confira o contraste do que trocar: pelo menos 4,5 para 1 no texto e 3 para 1 no contorno de campo, de chave e do botão
principal. As cores deste guia já passam nesses casos. O contorno dos outros botões é mais leve de propósito: quem os
identifica é o texto.

**Use as cores, não a identidade do ThingFace.** O nome e o logotipo do ThingFace não vão na sua interface, e ela não deve
imitar as telas do serviço, como a de entrar na conta. Quem usa precisa saber que aquela tela é do seu produto.

## Com a placa offline

A interface abre da cópia da nuvem mesmo com a placa desligada, e por isso pode parecer viva. O ThingFace avisa por você:
o portal, o aplicativo, o link de convidado e a página pública mostram, **acima da interface**, uma tarja que diz que o
dispositivo está offline e, fora da página pública, desde quando. Você não precisa escrever esse aviso, nem colocá-lo na
sua página: a pessoa veria dois.

O que só a sua interface sabe fazer continua com ela:

- **desabilitar os controles**, porque nenhum comando chega à placa;
- **marcar os valores que ficaram antigos**, por exemplo com `tf-muted` ou com a hora da última leitura.

```js
const liberar = () => {
  const pode = dev.state === 'online' && dev.user.canSend; // um leitor só olha
  for (const c of document.querySelectorAll('button, input')) c.disabled = !pode;
};
dev.on('state', liberar);
dev.on('user', liberar);
liberar(); // o estado de agora
```

A tarja não aparece em dois casos. Neles, o aviso é da sua página:

- **no [modo local](modo-local.md)**, em que a própria placa serve a página e não há nada do ThingFace em volta;
- **numa aplicação com vários dispositivos**, em que só a sua página sabe mostrar qual deles está offline.

Com `dev.transport === 'local'`, a página sabe que está no modo local.

## Antes de publicar

- Abra a interface pelo portal e pelo aplicativo, no tema claro e no escuro.
- Troque o tema com a página aberta: tudo muda, sem recarregar.
- Procure cores escritas à mão (`#fff`, `black`) no seu CSS e nos SVG. São elas que somem num dos temas.
- Desligue a placa: os controles ficam desabilitados, e a tarja do ThingFace aparece acima da interface.
- Veja numa tela de 360 px de largura: nada rola de lado.

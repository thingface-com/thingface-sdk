# A interface dentro da CSP

A interface de um dispositivo vem do firmware (a pasta `web/`, empacotada pelo `devui pack`) ou da publicação do
produto (a mesma pasta, publicada pelo `devui publish`). Nos dois casos, ela é servida pela nuvem num endereço só
dela, `https://<rótulo>.thingface.com`, e roda dentro da moldura do portal. A nuvem não confia nela: o bundle é
entrada hostil, e a página roda presa por uma política de segurança de conteúdo (CSP) e por um
`sandbox`. Esta página diz o que cabe dentro disso, para a interface funcionar na primeira tentativa.
As cores e o tema claro ou escuro estão em [Aparência](aparencia.md); o voltar, o F5 e o atalho no celular, em [Rota](rota.md).

## O que a página pode

- **Carregar os próprios arquivos** por caminho **relativo**: scripts (`<script src=js/app.js>`), módulos, folhas de
  estilo, imagens, fontes, áudio e vídeo do bundle.
- **Usar as cores, a letra e os componentes do ThingFace** que a nuvem serve em `/_devui/lib/thingface-ui@1/`
  ([Aparência](aparencia.md)), sem ocupar o firmware.
- **Estilo embutido** (`style="..."` e `<style>`): permitido.
- **Imagens e mídia** de `data:` e `blob:` (um gráfico desenhado na hora, um arquivo que a página gerou).
- **Falar com a placa** pela lib, `/_devui/v1.js` (só os caminhos absolutos de `/_devui/` são aceitos): `send`, `request`, `on`, o
  estado. A lib abre o canal na própria origem da página.
- **Chamar por HTTPS os endereços de fora que o bundle declara** (até 4), e só eles: veja
  [Endereços de fora](#endereços-de-fora).
- **Dizer qual tela está aberta**, pela lib, para o voltar, o avançar e o F5 respeitarem as suas telas ([Rota](rota.md)).
- **Workers** do próprio bundle ou de `blob:`, e WebAssembly.
- **Abrir janelas** (`window.open`, um link com `target=_blank`), baixar arquivos e mostrar `alert`/`confirm`.
- **Guardar dados neste navegador** pela lib (`dev.storage`): o portal guarda por usuário e por dispositivo, até 64 KiB
  no plano Grátis e 256 KiB nos pagos. Sai no logout, quando outra pessoa entra no navegador e depois de 90 dias sem uso.

## O que a página não pode

- **Atributo de evento** (`onclick=`, `onload=`, `href="javascript:..."`): a CSP recusa. Ligue os eventos com
  `addEventListener`. Um `<script>` embutido no HTML do bundle pode: a nuvem calcula o hash de cada um ao receber o
  bundle e o põe na CSP, então ele tem de estar no HTML que subiu, não ser montado depois pela página.
- **Caminho absoluto** (`/js/app.js`, `url(/fonte.woff2)`, `href="/"`): a nuvem recusa o upload do bundle que tem um
  fora de `/_devui/`. Use caminhos relativos. No JS, conta todo texto entre aspas ou crases que comece com `/` e uma letra ou um
  número: por isso a [rota](rota.md) se escreve sem barra no começo.
- **Rede fora da própria origem e dos endereços declarados**: `fetch` a outro site, CDN, fonte externa, analytics.
  Scripts, estilos, imagens e fontes vão dentro do bundle ou vêm de `/_devui/` (a lib e o `thingface-ui`), mesmo com um
  endereço declarado.
- **Cookies, `localStorage`, `sessionStorage`, IndexedDB e Cache Storage**: a página roda numa origem opaca (o
  `sandbox` sem `allow-same-origin`), e cada um desses lança `SecurityError`. Use `dev.storage`.
- **Formulário que envia** (`form-action 'none'`): trate o envio em JavaScript e mande pela lib.
- **Moldura dentro da página** (`frame-src 'none'`), `<object>` e `<embed>`, e `<base>`.
- **Câmera, microfone, localização, USB, serial, Bluetooth, tela cheia e área de transferência**: a
  `Permissions-Policy` bloqueia todos.
- **Mudar o endereço do ThingFace**: a página roda dentro de uma moldura e só enxerga o próprio. O histórico do navegador, ela alcança, e
  por isso não use `location.hash = …`, `pushState` nem `history.back()`: a pessoa teria de voltar duas vezes, ou sairia do dispositivo. Para
  mudar de tela, use a [rota](rota.md).
- **Ser emoldurada por outro site**: só o portal do mercado pode mostrar a página.

## Endereços de fora

A página pode chamar por `fetch` (ou `XMLHttpRequest`, `EventSource`) um servidor seu, desde que o bundle o declare.
Ponha na raiz da pasta `web/` um arquivo `devui.json`:

```json
{"connect":["https://api.exemplo.com.br"]}
```

A nuvem acrescenta cada origem ao `connect-src` da CSP da página. As regras:

- **Só `https://`, o nome exato do host e, se houver, a porta** (`https://api.exemplo.com.br:8443`): minúsculas, sem
  caminho, sem barra no fim, sem curinga e sem endereço IP.
- **Até 4 origens**, sem repetir.
- **Nenhum endereço do próprio ThingFace** (um que seja é ignorado).
- **Arquivo fora da forma: o `devui pack` recusa a pasta** (desde a 1.16.0), dizendo o motivo, e a nuvem recusa o
  bundle na subida.

O que muda e o que não muda:

- **Só chamadas de dados.** A declaração abre o `connect-src`; script, estilo, imagem, fonte e moldura de fora
  continuam bloqueados. Uma imagem de fora se baixa por `fetch` e se mostra como `blob:`.
- **O seu servidor precisa de CORS para a origem `null`.** A página roda numa origem opaca, e o navegador manda
  `Origin: null`: responda `Access-Control-Allow-Origin: *` e atenda o `OPTIONS` se usar cabeçalhos como
  `Authorization`. Cookies não vão.
- **Quem abre a interface vê tudo o que a página manda**, inclusive um token escrito nela. Não ponha na página um
  segredo que valha mais que o acesso que ela dá.
- **O servidor de fora passa a ver o endereço IP e o navegador de quem abre a interface.** Se o produto é usado por
  outras pessoas, diga isso a elas.
- **No [modo local](modo-local.md)** a página vem da placa, com a CSP do firmware, e a declaração não vale.

## Conferir antes de gravar ou publicar

O `devui pack` (e o `devui publish`, que empacota do mesmo jeito) empacota a pasta e recusa o que a nuvem recusaria (caminho absoluto, extensão fora da lista, tamanho).
Para ver a página como a nuvem a serve, abra-a pelo portal: o console do navegador mostra cada recusa da CSP com a
diretiva, e o exemplo do LED é um ponto de partida que já cabe em tudo isso.

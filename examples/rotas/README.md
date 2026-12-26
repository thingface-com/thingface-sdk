# Exemplo "Rotas"

Uma interface de três telas (painel, agenda e histórico) que diz ao ThingFace qual delas está aberta: o voltar, o avançar e o F5 do
navegador funcionam dentro dela, o endereço copiado abre na mesma tela, e o aplicativo cria um atalho para uma tela, com o nome e o ícone dela.
Não precisa de placa: roda no computador, com uma placa simulada. O guia é a [Rota](../../docs/rota.md).

## O que olhar no código

Tudo está em `web/index.html`, sem ferramenta de build:

| Onde | O que mostra |
|---|---|
| `const route = tf.route ?? …` | a página continua funcionando onde a lib não tem a rota |
| `ir(tela, mode)` | todo `go` passa por aqui e leva o nome e o ícone da tela |
| `mostrar(tela)` | a única função que desenha telas; nunca manda nada à placa |
| `route.on(…)`, antes do `connect()` | a tela pedida pelo endereço aparece primeiro, sem piscar a inicial |
| `agenda/<id>` | o item aberto num editor, que fecha com `'back'` e espera os dados da placa |
| `agenda/<id>/apagar` | a janela de confirmação, que o voltar fecha sozinha; só o botão apaga |
| `<link rel="icon">` | o ícone do dispositivo, no atalho do celular |

Os ícones de `web/icones` são PNG de 192 × 192 px, com 1 a 3 KB cada um.

## Rodar

Com o simulador da [biblioteca da página](https://github.com/thingface-com/thingface-js) (Node.js 24 ou mais novo):

```sh
git clone https://github.com/thingface-com/thingface-sdk
git clone https://github.com/thingface-com/thingface-js
cd thingface-js
npm ci
npm run sim -- ../thingface-sdk/examples/rotas/web --device ../thingface-sdk/examples/rotas/device.mjs
```

Abra `http://127.0.0.1:8787/`, abra um horário da agenda e use o voltar, o avançar e o F5. O fim do endereço acompanha a tela
(`#r=/agenda/2`, com uma barra na frente da rota), e o registro, à direita, mostra cada troca.

## As mensagens

- Da página, sempre um pedido (`dev.request`): `{"regar":true}`, `{"salvar":{"id":2,"hora":"18:30","minutos":15}}` ou `{"apagar":2}`.
- A resposta: `{"ok":true}`, ou `{"ok":false}` se a placa recusou.
- Da placa, marcado como estado, a uma aba quando ela abre e a todas depois de cada mudança:
  `{"umidade":41,"agenda":[{"id":1,"hora":"06:00","minutos":10}],"regas":[{"quando":"Ontem, 18:30","minutos":15}]}`.

O `device.mjs` é a placa do simulador. Num produto, quem responde a essas mensagens é o firmware; a rota não chega a ele.

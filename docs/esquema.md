# O esquema: o que a sua placa tem e o que ela faz

O esquema é um arquivo pequeno que diz o que a sua placa tem e o que ela sabe fazer. Dele sai o código da placa e o da página. Daí em
diante você mexe em variáveis e chama funções: não monta mensagem, não converte nada e não escolhe a hora de enviar.

Nunca usou? Comece pelo [guia do LED](quickstart.md), com um esquema de um campo só, e volte aqui.

## Duas ideias

| | O que é | A placa | A página |
|---|---|---|---|
| **Estado** | tem um valor, e ele continua valendo: a temperatura, a luz acesa | muda a variável | mostra; se você deixar, pede a mudança |
| **Action** | acontece uma vez: abrir o portão, tocar a campainha | executa, ou avisa as telas | chama, ou recebe o aviso |

**Como escolher:** se repetir o pedido não muda nada, é estado. Se repetir faz de novo, é action. "Luz acesa" é estado; "abrir o
portão" é action.

**A placa é a dona do estado.** A página pede, a placa aceita ou recusa, e todas as telas mostram o que a placa publicou. Vale o último
pedido que chegar, venha do celular, de um botão ou do próprio programa.

## A casa inteira

Uma casa com um termômetro, uma lâmpada com intensidade e um portão. São quatro arquivos.

**`casa.json`**, o esquema:

```json
{
  "format": 2,
  "name": "casa",
  "version": 1,
  "fields": [
    {"name": "temperatura", "type": "decimal", "decimals": 1, "unit": "°C", "history": true},
    {"name": "lampada.intensidade", "type": "uint8", "set": "operator"},
    {"name": "portao.aberto", "type": "bool"}
  ],
  "actions": [
    {"name": "portao.abrir", "to": ["board", "front"], "role": "operator",
     "params": [{"name": "tempo", "type": "uint16", "min": 1, "max": 120, "unit": "s"}],
     "refuse": ["sem_energia"]}
  ]
}
```

**`casa.ino`**, a placa:

```cpp
#include <WiFi.h>                       // no ESP8266: ESP8266WiFi.h
#include <ThingFace.h>
#include "casa.h"                       // gerado

const int LAMPADA = 4, BOTAO_PORTAO = 14;

void setup() {
  pinMode(LAMPADA, OUTPUT);
  pinMode(BOTAO_PORTAO, INPUT_PULLUP);
  WiFi.begin("nome-da-rede", "senha-da-rede");

  thing.on.portao.abrir = [](auto& p) { // a página chamou
    if (!temEnergia()) return p.sem_energia;
    abrirPorSegundos(p.tempo);
    return p.ok;
  };
  thing.begin("pk_...");                // a chave do produto
}

void loop() {
  analogWrite(LAMPADA, thing.lampada.intensidade);   // a página pode ter mudado
  thing.temperatura = lerTemperatura();
  thing.portao.aberto = portaoEstaAberto();

  if (botaoApertado(BOTAO_PORTAO)) {
    abrirPorSegundos(5);
    thing.ui.portao.abrir({ tempo: 5 });             // avisa as telas abertas
  }
  thing.loop();
}
```

`temEnergia`, `abrirPorSegundos`, `lerTemperatura`, `portaoEstaAberto` e `botaoApertado` são funções suas: dependem do que está ligado
na placa.

**`web/index.html`**, a página:

```html
<!doctype html>
<html lang="pt-BR">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Casa</title>
<p>Temperatura: <span tf="temperatura">--</span></p>
<p>Lâmpada: <input type="range" tf="lampada.intensidade"></p>
<p>Portão: <span tf="portao.aberto" tf-true="aberto" tf-false="fechado">--</span>
<button tf-action="portao.abrir" tf-param-tempo="5">Abrir por 5 s</button></p>
<p id="aviso" role="status"></p>
<script type="module" src="front.js"></script>
```

**`web/front.js`**, só o que não é ligação direta:

```js
import { connect } from '/_devui/v1.js';
import casa from './casa.js';           // gerado

const thing = await connect(casa);
const aviso = document.getElementById('aviso');

thing.on.portao.abrir = ({ tempo }) => {
  aviso.textContent = `Portão aberto pelo botão, por ${tempo} s`;
};
```

### Gerar o código

Os dois arquivos gerados são o `casa.h`, da placa, e o `casa.js`, da página. Nunca edite os gerados: a próxima geração escreve por cima.

| Onde | O que você faz |
|---|---|
| **PlatformIO** | nada: a biblioteca gera antes de compilar |
| **ESP-IDF** | uma linha no `CMakeLists.txt`, uma vez só |
| **Arduino IDE** | baixa os arquivos no portal quando o esquema ou a página mudam, porque o IDE não roda nada antes de compilar |

Com o `casa.js` sai também o `casa.d.ts`, com que o editor completa os nomes enquanto você escreve a página. Se o esquema tem um erro, a compilação
para e diz o arquivo, o campo e o motivo. Um arquivo que sairia igual não é tocado, e nada compila de novo à toa.

**Atualizou a biblioteca?** O `casa.h` precisa ser gerado de novo, com ela. No PlatformIO e no ESP-IDF isso acontece sozinho; no Arduino IDE, baixe os
arquivos outra vez. Um `casa.h` antigo não compila, e a mensagem diz por quê.

**PlatformIO.** Deixe o `casa.json` na raiz do projeto ou em `src/`, e a página em `web/`. O `casa.h` vai para `src/`, ou para `include/` se já houver um
lá. Se o programa inclui o `devui_bundle.h`, a página também é empacotada de novo a cada compilação. O `platformio.ini` só muda se o seu projeto é
diferente:

| No `platformio.ini` | Quando |
|---|---|
| `custom_devui_schema = outra/casa.json` | o esquema está em outra pasta, ou há mais de um no projeto |
| `custom_devui_web = ../pagina` | a pasta da página não é `web/` |
| `custom_devui_pack = --product casa` | opções do [`devui pack`](cli.md#devui-pack), quando a página vai gravada na placa. Com `--sign-key ARQUIVO`, ela é assinada |

**ESP-IDF.** Ponha o `casa.json` ao lado do programa, em `main/`, e uma linha no `main/CMakeLists.txt`, depois do `idf_component_register`:

```cmake
devui_add_schema(casa.json)
```

O `casa.h` fica na pasta da compilação, e o `#include "casa.h"` o acha sozinho. O `casa.js` vai para `main/web/`; se a página está em outra pasta, use
`devui_add_schema(casa.json WEB ../pagina)`. Para gravar a página na placa, a linha `devui_add_bundle(web)` continua como sempre.

**Arduino IDE.** Quem gera é o portal, sem instalar nada. No [console](https://console.thingface.com), abra o seu produto e a aba **Esquema**. Monte o esquema
ali, ou clique em **Trazer um arquivo** e escolha o `casa.json`. Depois, **Baixar para o Arduino**. São três passos na tela:

1. **Página:** escolha a pasta `web`. Com a interface do produto **Na nuvem**, o botão é **Publicar a página**, e ela passa a valer para todas as placas do
   produto. Com a interface **No dispositivo**, é **Continuar**, e a página vai no `.zip`, para ser gravada na placa.
2. **Arquivos:** na **Primeira vez**, o `.zip` traz a pasta do sketch pronta, com um `casa.ino` para você completar. Depois, use **Já tenho o sketch**: vem só o
   que é gerado, e o seu programa não é trocado.
3. **Arduino IDE:** onde pôr cada coisa, e a linha do `thing.begin` com a chave do seu produto.

Para publicar a página pelo portal, a sua conta precisa do e-mail confirmado, e o portal pede a senha de novo se você entrou há mais de 10 minutos. Não é preciso
segundo fator. O passo a passo inteiro, do produto novo à placa, está no [guia do LED](quickstart.md#3-gerar-o-código).

**Prefere o terminal?** Com o Python 3 instalado, dentro da pasta do sketch. Os comandos vêm com a biblioteca, que fica ao lado dos seus sketches:

```sh
python ../libraries/ThingFace/extras/devui/devui.py schema gen casa.json --c casa.h --js web/casa.js --ts web/casa.d.ts
python ../libraries/ThingFace/extras/devui/devui.py pack web
```

O segundo põe a página no `devui_bundle.h`, e só é preciso se ela vai gravada na placa.

### O comando `devui`

Para conferir o esquema sem compilar, publicar a página e registrar versões, use a [CLI](cli.md). Ela pede o Python 3 e uma cópia do SDK ao
lado do projeto (`git clone https://github.com/thingface-com/thingface-sdk.git`), e os comandos desta página são rodados na raiz do projeto:

```sh
python ../thingface-sdk/tools/devui.py schema check casa.json
```

O `check` diz o campo e o que fazer quando algo está errado, quanto cada mensagem ocupa e por quanto tempo a placa aguenta sem internet.

No ESP-IDF, o esquema e a página estão em `main/`: troque `casa.json` por `main/casa.json` e `web` por `main/web` em todos eles.

### Publicar a página

A casa começa com `thing.begin("pk_...")`: ela é de um produto, e a página vem dele. Crie o produto e a chave de publicação no portal, em
**Desenvolvedor**, e publique a pasta `web`:

```sh
python ../thingface-sdk/tools/devui.py publish web --project-key pk_... --key-file ~/.devui-chave
```

No Arduino IDE, o portal também publica: é o passo **Página** de **Baixar para o Arduino**.

Sem produto, grave a página na placa: é a primeira forma da tabela abaixo.

### As formas do `begin`

| Você escreve | Quando |
|---|---|
| `thing.begin(DEVUI_BUNDLE)` | a página vai gravada na placa, com o `devui_bundle.h` ([guia do LED](quickstart.md)). Não precisa de produto |
| `thing.begin("pk_...")` | a placa é de um produto, e a página foi publicada nele ([`devui publish`](cli.md#devui-publish)) |
| `thing.begin(DEVUI_BUNDLE, "pk_...")` | a placa é de um produto e leva a página gravada. No portal, a **Interface** do produto precisa estar em **no dispositivo**; num produto novo, ela está **na nuvem**, e a página gravada não é usada |

A versão do firmware é a data da compilação. Para dar outra, ponha-a no fim: `thing.begin("pk_...", "1.4.0")`.

## Os campos

Cada campo é um valor que a placa tem. Um ponto no nome junta campos num grupo: `lampada.intensidade` é
`thing.lampada.intensidade`, na placa e na página. Os nomes usam letras minúsculas sem acento, números e `_`, e começam por letra.

| `type` | Para | Na placa (C++) | Na página |
|---|---|---|---|
| `bool` | sim ou não | `bool` | `true` ou `false` |
| `enum`, com `values` | uma opção de uma lista | `thing.modo = thing.modo.frio` | o nome: `'frio'` |
| `int8`, `uint8`, `int16`, `uint16`, `int32`, `uint32` | número inteiro | o inteiro do mesmo tamanho | número |
| `decimal`, com `decimals` | número com casas, até ±32.767 sem contar a vírgula (com 1 casa, ±3.276,7) | `float` | número |
| `decimal32`, com `decimals` | o mesmo, para números maiores | `double` | número |
| `float` | número com casas, sem quantidade fixa delas | `float` | número |
| `text`, com `max` | texto de até 254 bytes; letra com acento ocupa 2 | aceita `String` e `"..."` | texto |
| `ipv4` | endereço de rede | aceita `WiFi.localIP()` | texto |
| `countdown` | contagem regressiva, em segundos | `thing.forno.falta = 300` | os segundos que faltam agora |
| `countup` | tempo que passou, em segundos | `thing.forno.ligado = 0` | os segundos que passaram |
| `bytes`, com `max` | dados seus, até 4.000 bytes | `.set(dados, tamanho)` | `Uint8Array` |

**Qual inteiro usar?** `uint8` vai de 0 a 255; `uint16`, de 0 a 65.535; `uint32`, até 4 bilhões. Os que começam com `int` aceitam
negativos.

O que mais um campo pode dizer:

| Chave | O que faz | Sem ela |
|---|---|---|
| `"set": "operator"` | a página e a [API](#chamar-de-outro-sistema) podem mudar, para quem opera e para o dono. Com `"owner"`, só o dono | só a placa muda |
| `"min"`, `"max"` | a faixa que um pedido aceita | a do tipo |
| `"unit"` | a unidade, que aparece ao lado do valor: `"°C"`, `"%"` | nenhuma |
| `"label"` | o nome para uma pessoa ler | nenhum |
| `"history": true` | guarda na nuvem, para gráfico ([Histórico](#o-histórico)) | não guarda |
| `"tolerance": 0.2` | não manda uma mudança menor que esta | manda qualquer uma |
| `"urgent": true` | manda na hora | `bool` e `enum` já vão na hora; os outros, a cada 2 s |
| `"null": true` | um pedido pode deixar o número sem valor | o pedido vazio é recusado |
| `"from": ["people"]` | só uma pessoa muda, nunca um sistema pela API | os dois |

**Número sem valor.** Um `decimal` ou `float` começa sem valor até você dar um, e a página mostra `null` (ou o texto que já estava no
elemento). Para voltar a "sem valor", quando o sensor falha, use `NAN`: `thing.temperatura = NAN`.

**Os inteiros começam em zero.** Se o campo tem histórico, dê o valor antes do `thing.begin()`: assim um zero que ninguém mediu não vira
ponto no gráfico.

**Contagem não precisa de código.** Atribua uma vez, quando começar. Ela anda sozinha na placa e na página. Só a placa a muda, e ela não vai ao
histórico.

```cpp
thing.rede = WiFi.SSID();        // um texto maior que o max é cortado
thing.forno.falta = 300;         // começa a contar; ler devolve o que falta agora
if (thing.forno.falta == 0) desligarForno();
```

## Quando a página muda um campo

O campo precisa de `"set"`. A variável muda sozinha dentro do `thing.loop()`, e nunca no meio de uma conta sua. Duas funções opcionais
ajudam:

```cpp
thing.on.set = [](auto& novo) {        // confere antes de valer
  return novo.aquecer.desliga <= novo.esfriar.desliga ? novo.ok : novo.sobrepostos;
};

thing.on.changed = [](auto& s) {       // já vale: por exemplo, guardar na flash
  gravarNaFlash(s.lampada.intensidade);
};
```

- **O motivo da recusa** (`sobrepostos`) vem de uma lista na raiz do esquema: `"refuse": ["sobrepostos"]`.
- **Um pedido vale inteiro ou não vale.** Se a página muda dois campos juntos, os dois entram ou nenhum entra.
- **No `on.set`, `novo` é só para olhar.** Mudar um valor ali não tem efeito.

**O cuidado mais importante:** não escreva em toda volta do `loop` um campo que a página também muda. O programa escreve por último e
desfaz o pedido.

```cpp
thing.lampada.intensidade = 0;         // no setup: certo
// no loop, a cada volta: a lâmpada nunca acende pelo celular
```

## As actions

| Chave | O que diz | Sem ela |
|---|---|---|
| `"to"` | quem executa: `["board"]`, a placa; `["front"]`, as páginas abertas; ou as duas | a placa |
| `"params"` | os valores que vão junto, com os tipos dos campos | nenhum |
| `"role"` | quem pode chamar: `reader` (quem só vê), `operator` ou `owner` | `operator` |
| `"refuse"` | os motivos de recusa | nenhum |
| `"returns"` | os valores que a placa devolve | nenhum |
| `"timeout"` | quanto esperar a resposta, de `1s` a `10min` | `10s` |
| `"once": true` | repetir o mesmo pedido não faz de novo | faz de novo |
| `"reads": true` | só consulta: a chamada pela API não entra no registro de atividade. Não combina com `"once"` | entra |
| `"from": ["people"]` | só uma pessoa chama, nunca um sistema pela API | os dois |

Um parâmetro ou um retorno pode ter `"optional": true`, e um texto ali vai até 1.000 bytes.

### Responder

```cpp
thing.on.portao.abrir = [](auto& p) {
  if (!temEnergia()) return p.sem_energia;   // um motivo do esquema
  abrirPorSegundos(p.tempo);
  return p.ok;
};
```

- **Sem nenhum `return`,** a resposta é ok. Se a função recusa em algum caso, termine com `return p.ok`, como acima.
- **Os colchetes `[]` ficam vazios.** Para usar uma variável sua ali dentro, deixe-a global.
- **Quem pediu** está em `p.role` (`tf::OWNER`, `tf::OPERATOR` ou `tf::READER`), `p.from` (`tf::PEOPLE` ou `tf::API`) e `p.who`, um código
  que identifica a pessoa sem dizer quem ela é, ou um texto vazio quando não há pessoa.
- **Parâmetro opcional:** `if (p.volume) tocar(p.volume.value);`, ou `p.volume.value_or(50)`.

**Para provar uma action sem escrever a página,** use o portal: no [console](https://console.thingface.com), abra o seu produto, a aba **Esquema**, o esquema e, nele,
a aba **Testar**. Ela mostra o estado ao vivo e chama as actions numa placa pareada na sua conta. A placa executa de verdade.

### Devolver um valor

Com `"returns": [{"name": "livre", "type": "uint32"}]`:

```cpp
thing.on.cartao.consultar = [](auto& p) {
  p.reply.livre = espacoLivre();
  return p.ok;
};
```

Na página: `const { livre } = await thing.cartao.consultar();`

### Demorar

A função não deve travar o programa. Se o trabalho leva mais que uns segundos, responda depois:

```cpp
thing.on.cartao.formatar = [](auto& p) {
  comecarAFormatar();
  return p.later;
};

// no loop, quando terminar:
if (terminouDeFormatar()) thing.done.cartao.formatar.ok({ livre: espacoLivre() });
```

Se deu errado, chame o motivo: `thing.done.cartao.formatar.sem_cartao()`. Enquanto não terminar, uma segunda chamada recebe "ocupado". Isso vale até o
`thing.loop()` seguinte ao `thing.done`: é ele que manda a resposta e libera a action. Chame o `thing.done` só depois que a função voltou, nunca dentro dela.
Aumente o `"timeout"` da action para o tempo que ela costuma levar.

### Não fazer duas vezes

Se a internet cai no meio, ninguém sabe se o portão abriu. Com `"once": true`, a página pode repetir sem risco, com `erro.retry()`: se a
placa já fez, ela só confirma. Use em tudo o que não pode acontecer duas vezes.

### Da placa para a página

`thing.ui.portao.abrir({ tempo: 5 })` avisa todas as páginas abertas daquele dispositivo. **O aviso se perde se não houver nenhuma
aberta.** O que não pode se perder é estado: ponha num campo.

Ponha o aviso sempre dentro de um `if`, para sair uma vez, quando a coisa acontece: solto no `loop`, ele sai a cada volta. O SDK deixa passar até 5 por segundo, ou 10 seguidos depois de uma pausa; o que passa disso se perde, `abrir` devolve `false` e a serial avisa.

## Na página

### No HTML, sem JavaScript

| Atributo | O que faz |
|---|---|
| `tf="temperatura"` | mostra o valor, com as casas, a unidade e o idioma da pessoa |
| `tf` num campo de formulário | mostra e, se a pessoa pode, muda. O mínimo e o máximo vêm do esquema |
| `tf-true`, `tf-false` | os textos de um `bool` |
| `tf-action="portao.abrir"` | chama a action ao clicar |
| `tf-param-tempo="5"` | um parâmetro da action. Com `"#campo"`, o valor vem do elemento de `id="campo"` |
| `tf-live` | num controle deslizante, manda também durante o movimento |
| `tf-device="portao"` | de qual dispositivo, numa [página com vários](#uma-página-com-vários-dispositivos) |

O texto que você escreve dentro do elemento aparece enquanto não há valor. Um `<select>` vazio ligado a um `enum` ganha as opções
sozinho. Enquanto a página carrega, sem conexão ou para quem só pode ver, os controles ficam travados, e a lib os solta sozinha. O botão de uma action que a placa não tem some.

**Para a trava funcionar desde o começo,** importe o `casa.js` com `import casa from './casa.js'`, no topo de um `<script type="module">`, e não com `import()`. No modo local, escreva também `disabled` no HTML do controle: a lib o solta
quando a página liga. Para manter um controle desligado de propósito, ponha-o dentro de um `<fieldset disabled>`. Se a página não ligar em 15 s, a lib mostra um aviso no rodapé.

**Mostrar por que não deu certo.** Um controle recusado volta ao valor da placa e avisa a página:

```js
const motivos = {
  sem_energia: 'O portão está sem energia.',
  offline: 'A placa está sem conexão.',
  timeout: 'A placa não respondeu.',
};
document.addEventListener('tf-error', (e) => {
  const { code, reason } = e.detail;
  aviso.textContent = motivos[reason ?? code] ?? 'Não deu certo. Tente de novo.';
});
```

### Em JavaScript

```js
const thing = await connect(casa);

thing.state.temperatura;                                  // o valor de agora
thing.on.state = (s) => desenhar(s);                      // a cada mudança
thing.on.online = (sim) => mostrarConexao(sim);           // a placa entrou ou caiu
thing.on.outdated = () => mostrarAviso();                 // a placa usa um esquema que esta página não conhece
await thing.set({ lampada: { intensidade: 125 } });       // pede a mudança
await thing.portao.abrir({ tempo: 5 });                   // chama a action
if (thing.can('portao.abrir')) mostrarBotao();            // a placa tem, e esta pessoa pode
```

Antes do primeiro valor, `thing.state` já tem todos os campos, em `null`. O resto da biblioteca (a pessoa, os arquivos, o banco de dados)
está em `thing.tf`: por exemplo, `thing.tf.user` ou `thing.tf.files`.

**Todo pedido tem resposta.** Se não deu certo, `set` e a action lançam um erro:

```js
try {
  await thing.portao.abrir({ tempo: 5 });
} catch (erro) {
  aviso.textContent = motivos[erro.reason ?? erro.code] ?? erro.message;
}
```

| `erro.code` | O que houve | Fez alguma coisa? |
|---|---|---|
| `refused` | a placa recusou; o motivo está em `erro.reason` | não. Se ela respondeu depois (`p.later`), depende do seu programa |
| `invalid` | valor fora da faixa ou do tipo; o campo está em `erro.field` | não |
| `role` | esta pessoa não pode | não |
| `busy` | a placa está ocupada, ou sem memória para o pedido agora: tente de novo | não |
| `unsupported` | a placa não tem a action, ou falta a função no programa | não |
| `outdated` | a página e a placa são de versões que não se conhecem | não |
| `offline` | a placa ou a página está sem conexão | não, se já estava sem conexão; se caiu no meio, não se sabe |
| `timeout` | a placa não respondeu a tempo | não se sabe: mostre o estado, não o que foi pedido |
| `pending`, `restarted` | só com `"once"`: a primeira tentativa ainda está em curso, ou a placa reiniciou no meio | `erro.message` diz o que fazer |

`erro.message` traz a explicação em português, boa para o console. Para a pessoa, escreva o seu texto.

### Uma página com vários dispositivos

Numa aplicação que junta dispositivos, dê o esquema de cada apelido:

```js
const { portao, caixa } = await connect({ portao: esquemaPortao, caixa: esquemaCaixa });
if (caixa) caixa.on.state = mostrarCaixa;     // null: ninguém ligou um dispositivo a este apelido
```

No HTML, ponha `tf-device="portao"` no elemento que envolve os daquele dispositivo.

## As listas

Para muitas coisas iguais. Há dois tipos:

| | `size`: quantidade fixa | `max`: quantidade que varia |
|---|---|---|
| Exemplo | 64 lâmpadas | alarmes, lista de compras |
| Começa | com todos os itens | vazia |
| Quem muda | a placa; com `"set"`, a página também, pela posição | só a placa; a página pede por actions |

Um painel com os dois:

```json
{
  "format": 2,
  "name": "painel",
  "version": 1,
  "fields": [
    {"name": "lampadas", "type": "list", "size": 64, "set": "operator",
     "fields": [{"name": "intensidade", "type": "uint8"}]},
    {"name": "alarmes", "type": "list", "max": 10, "fields": [
      {"name": "id", "type": "uint16"},
      {"name": "hora", "type": "uint8", "max": 23},
      {"name": "nome", "type": "text", "max": 20}]}
  ],
  "actions": [
    {"name": "alarme.incluir", "refuse": ["cheio"],
     "params": [{"name": "hora", "type": "uint8", "max": 23}, {"name": "nome", "type": "text", "max": 20}]},
    {"name": "alarme.mudar", "refuse": ["nao_existe"],
     "params": [{"name": "id", "type": "uint16"}, {"name": "hora", "type": "uint8", "max": 23}]},
    {"name": "alarme.remover", "refuse": ["nao_existe"],
     "params": [{"name": "id", "type": "uint16"}]}
  ]
}
```

Uma lista tem de 1 a 255 itens, e cada item, de 1 a 32 campos. Ela não entra no histórico, não vai dentro de outra lista e também serve de parâmetro ou de
retorno de uma action. No portal, é o tipo **Lista**. Só os itens que mudaram são enviados.

### A lista fixa

A contagem começa em zero: numa lista de 64, vai de 0 a 63.

```cpp
thing.lampadas[56].intensidade = 125;
for (auto &lampada : thing.lampadas) lampada.intensidade = 0;   // apaga todas
```

Na página, no HTML ou em JavaScript:

```html
<input type="range" tf="lampadas.56.intensidade">
```

```js
await thing.set({ lampadas: { 56: { intensidade: 125 } } });
```

**A placa não confere a posição.** Se o número vem de fora, compare antes com `thing.lampadas.size()`.

### A lista que varia

| Você escreve | O que faz |
|---|---|
| `thing.alarmes.add()` | põe um item vazio no fim e o devolve; `nullptr` se a lista está cheia |
| `thing.alarmes.find(7)` | acha o item de `id` 7; `nullptr` se não há |
| `thing.alarmes.remove(7)` | tira o item de `id` 7; `false` se não havia |
| `thing.alarmes.remove_at(0)` | tira pela posição |
| `size()`, `full()`, `clear()` | quantos há, se está cheia, e esvaziar |

**Dê um `id` a cada item.** Quando um item sai, os de baixo sobem, e a posição passa a ser de outro. O `id` não muda: é por ele que a página diz qual quer. Quem
escolhe o número é o seu programa, e o campo precisa se chamar `id` para o `find` e o `remove` funcionarem.

```cpp
uint16_t ultimoId = 0;

// no setup, antes do thing.begin:
thing.on.alarme.incluir = [](auto& p) {
  auto *a = thing.alarmes.add();
  if (!a) return p.cheio;
  a->id = ++ultimoId;                  // um número novo, nunca repetido
  a->hora = p.hora;
  a->nome = p.nome;
  return p.ok;
};
thing.on.alarme.mudar = [](auto& p) {
  auto *a = thing.alarmes.find(p.id);
  if (!a) return p.nao_existe;
  a->hora = p.hora;
  return p.ok;
};
thing.on.alarme.remover = [](auto& p) {
  return thing.alarmes.remove(p.id) ? p.ok : p.nao_existe;
};
```

O que `add` e `find` devolvem vale até o próximo `remove`: use na hora, não guarde. Depois de reiniciar a placa, a lista volta vazia. Se ela precisa durar, grave-a
na flash.

Na página, a lista é um array, e cada botão leva o `id` do item dele:

```js
const lista = document.getElementById('alarmes');   // <ul id="alarmes"></ul>

thing.on.state = ({ alarmes }) => {
  lista.replaceChildren(...(alarmes ?? []).map((a) => {
    const item = document.createElement('li');
    const tirar = document.createElement('button');
    tirar.textContent = 'Tirar';
    tirar.setAttribute('tf-action', 'alarme.remover');
    tirar.setAttribute('tf-param-id', a.id);
    item.append(`${a.hora}h ${a.nome} `, tirar);
    return item;
  }));
};

await thing.alarme.incluir({ hora: 7, nome: 'Acordar' });
```

### O que não cabe no ESP8266

O ESP8266 envia e recebe até cerca de 1 KB por mensagem, e todos os campos vão juntos numa delas. O painel acima cabe. Com 60 alarmes no lugar de 10, a
compilação para e diz o campo que mais pesa:

```
painel: o estado completo chega a 1520 B, e o ESP8266 envia até 1014 B; o que mais pesa é alarmes, com 1441 B
```

O que fazer:

- diminua o `max` da lista ou o dos textos dela;
- deixe a lista fora do estado e devolva-a em partes por uma action, com um parâmetro que diz de qual item começar;
- guarde os itens no [banco de dados](banco-de-dados.md);
- ou use um ESP32, que vai até 4 KB.

Olhe também a memória: cada lista do estado ocupa três vezes o tamanho dela cheia, mesmo vazia. A **Conferência** do portal mostra a conta e avisa do que não cabe
no ESP8266; no terminal, a conta sai no `schema gen`.

**Em Rust** (o exemplo inteiro é o [Casa em Rust](../examples/casa-rust/README.md)) é parecido: a lista fixa é um array, `thing.lampadas[56].intensidade = 125`, e a que varia tem `add`, `find`, `find_mut`, `remove` e `remove_at`.

## As versões

**Com a placa na sua mesa, mude à vontade.** Compile, grave a placa, atualize a página, e pronto: a `version` continua 1. Se só um dos
lados mudar, a página não mostra valores e trava os controles até você atualizar o outro.

**Quando publicar, aquela versão não muda mais,** porque há placas em uso com ela. Publicar é registrar o esquema no produto:

```sh
python ../thingface-sdk/tools/devui.py schema push casa.json --project-key pk_... --key-file ~/.devui-chave
```

O comando deixa uma cópia em `esquema/casa.v1.json`. Guarde essa pasta com o projeto. Para continuar mudando, peça o número seguinte:

```sh
python ../thingface-sdk/tools/devui.py schema next casa.json
```

No portal, na aba **Esquema**, são os botões **Publicar** e, depois, **Criar a versão 2**.

- **A página fala com todas as versões.** O gerador lê as cópias da pasta `esquema/`, ao lado do `casa.json`, e põe todas no `casa.js`. As placas antigas
  continuam funcionando enquanto você atualiza as outras.
- **Publique a página antes do firmware.** Uma página que não conhece a versão da placa a procura entre as registradas no produto. Se não achar,
  trava os controles e chama `thing.on.outdated`: use-o para pedir que a pessoa abra a página de novo.
- **Pode mudar numa versão nova:** acrescentar, tirar e trocar de ordem campos e actions; mudar faixas, papéis e motivos.
- **Não pode:** mudar o tipo ou as casas de um campo, parâmetro ou retorno que já existia, trocar `size` por `max` numa lista, nem tirar uma
  opção de um `enum` ou mexer na ordem delas. Opção nova entra no fim. Precisa de outro tipo? Crie um campo com outro nome.
- **Trocar a `unit` ou o `label`** de algo já publicado também pede versão nova. Uma versão publicada não muda em nada.

Sem registrar, a tela e as actions já funcionam entre a página e a placa. O registro é preciso para o histórico, a API e os webhooks.

## O histórico

Ponha `"history": true` no campo. A placa faz uma medição por minuto, e a nuvem a guarda por 30 dias. Se a internet cai, a placa
guarda as medições na memória e as manda depois.

**Para a nuvem guardar,** são três passos no produto, uma vez só:

1. A placa é do produto: a chave `pk_...` está no `thing.begin`.
2. A versão do esquema está registrada: `schema push`.
3. O histórico está ligado: no portal, em **Desenvolvedor** > o produto > **Mensagens e histórico**.

**O gráfico na página:**

```js
const parar = thing.history('temperatura', { last: '8h' }, (pontos, { gap, error }) => {
  if (error) return mostrarFalha(error);
  desenhar(pontos.map((p) => [p.t, p.values.temperatura]));
});
```

A função recebe todos os pontos a cada chamada e continua ao vivo. `gap` é o último trecho sem medições. Chame `parar()` quando sair da
tela.

**Para mudar os padrões,** ponha no esquema só o que for diferente:

```json
"history": {"every": "5min", "keep": "365d"},
"screen": {"every": "1s"}
```

| Em `history` | O que diz | Padrão |
|---|---|---|
| `every` | de quanto em quanto tempo se mede | `1min` |
| `keep` | por quanto tempo a nuvem guarda, até 3.650 dias | `30d` |
| `buffer` | a memória da placa para o que ainda não foi enviado, como `"4KB"` | a menor possível, a partir de 512 bytes |
| `send` | juntar várias medições num envio, como `{"time": "10min"}`: economiza dados | envia cada uma |
| `guest` | `"read"` deixa todo convidado ver o histórico | só o dono e os administradores |

| Em `screen` | O que diz | Padrão |
|---|---|---|
| `every` | de quanto em quanto tempo vai o que mudou | `2s` |
| `idle` | manda o estado mesmo sem ninguém olhando, como `"5min"` | não manda |

O `schema check` diz por quanto tempo a placa aguenta sem internet. As medições na memória se perdem se faltar energia; para guardá-las
num cartão, use `"buffer": "app"` e escreva no programa a parte que as grava e as entrega ([os eventos e a função](formato-1.md#guardar-as-amostras-no-seu-programa)).

## Chamar de outro sistema

Quem chama a sua placa por HTTP usa JSON e os nomes do esquema. A nuvem traduz.

```sh
curl -X POST "https://api.thingface.com/v1/devices/<id>/actions/portao.abrir" \
     -H "Authorization: Bearer $TF_CHAVE" -H "Content-Type: application/json" \
     -d '{"params": {"tempo": 5}}'

curl -X PATCH "https://api.thingface.com/v1/devices/<id>/state" \
     -H "Authorization: Bearer $TF_CHAVE" -H "Content-Type: application/json" \
     -d '{"lampada": {"intensidade": 125}}'
```

A placa confere tudo do mesmo jeito: a faixa, o papel da chave e o `"from"`. A versão que está na placa precisa estar registrada no
produto. Se a placa recusa, a resposta é `409` com o motivo: `{"error": "refused", "refuse": "sem_energia", ...}`. Uma action com `"timeout"` maior que
10 s responde `202`, que foi entregue, e o resultado se acompanha pelo estado.

A mudança aceita devolve o estado novo, se a chave também puder ler o estado: `{"ok": true, "state": {...}, "state_at": "..."}`. Se ele não chega em
2 s, vem só `{"ok": true}`, e a mudança vale do mesmo jeito. Depois de uma action, a nuvem também pede o estado à placa, para a API e os
webhooks.

**O que o próprio programa muda não chega à API nem aos webhooks sem uma página aberta:** um sensor ou um botão, por exemplo. Se o seu sistema
precisa disso, ponha `"screen": {"idle": "5min"}` no esquema. As chaves, os webhooks, os códigos e os limites estão na
[API de dispositivos](api-de-dispositivos.md).

## Em C, no ESP-IDF

O mesmo `casa.h` serve ao C. No lugar de `thing` há uma variável com o nome do esquema, e as funções levam esse nome na frente.

```c
#include "esp_err.h"
#include "casa.h"               /* gerado */

static uint16_t abrir(const CasaPortaoAbrirParams *p, const devui_thing_who_t *quem)
{
    (void)quem;                                 /* quem pediu: aqui não importa */
    if (!tem_energia()) {
        return CASA_PORTAO_ABRIR_SEM_ENERGIA;
    }
    abrir_por_segundos(p->tempo);
    return 0;                                   /* ok */
}

void casa_task(void *arg)
{
    (void)arg;
    casa.on.portao_abrir = abrir;
    ESP_ERROR_CHECK(casa_begin(&casa, "pk_...")); /* depois do Wi-Fi */
    for (;;) {
        ajustar_lampada(casa.lampada.intensidade);
        casa.temperatura = ler_temperatura();
        casa.portao.aberto = portao_esta_aberto();
        if (botao_apertado()) {
            casa_ui_portao_abrir(&casa, &(CasaPortaoAbrirParams){.tempo = 5});
        }
        casa_loop(&casa, 20);                   /* atende os pedidos e dorme até 20 ms */
    }
}
```

| Em C++ | Em C |
|---|---|
| `thing.begin("pk_...")` | `casa_begin(&casa, "pk_...")`; sem produto, `NULL` |
| `thing.loop()` | `casa_loop(&casa, ms)`: atende os pedidos e dorme até esse tempo. Use um tempo curto, porque o programa só vê o valor novo na volta seguinte. Com 0, ela não dorme: ponha outra espera no laço, ou a placa reinicia |
| `thing.on.set`, `thing.on.changed` | `casa.on.set`, `casa.on.changed` |
| `p.later`, e depois `thing.done...ok()` | `DEVUI_THING_LATER`, e depois `casa_done_portao_abrir(&casa, 0)` |
| `thing.rede = "..."`, `thing.forno.falta = 300` | `casa_set_rede(&casa, "...")`, `casa_set_forno_falta(&casa, 300)` |

**As listas em C:** a fixa é um vetor, `casa.lampadas[56].intensidade = 125`. A que varia tem `casa.alarmes.count` e `casa.alarmes.items[i]`, com duas funções:
`casa_add_alarmes(&casa)`, que devolve o item novo ou `NULL`, e `casa_remove_alarmes(&casa, i)`, pela posição. Para achar um `id`, percorra os itens.

Texto, endereço e contagem têm a função `casa_set_...`; os outros campos aceitam a atribuição direta. Use o esquema numa tarefa só, e
inclua o `casa.h` num arquivo só, ou só em arquivos C. O mesmo código roda no [computador](sdk-de-computador.md).

## Erros comuns

| O que acontece | Por quê | O que fazer |
|---|---|---|
| a página pede, e o valor volta sozinho | o programa escreve o mesmo campo a cada volta do `loop` | escreva só quando o programa quiser mudar |
| os pedidos demoram ou vencem | um `delay` longo trava o `loop` | troque o `delay` por `millis()`, ou responda com `p.later` |
| um pedido dá `unsupported` | falta a função da action no programa | escreva a `thing.on...` dela |
| `a função de thing.on não pode capturar variáveis` | há algo dentro dos `[]` | deixe-os vazios e use variáveis globais |
| `a função de thing.on devolve p.ok, p.later ou um motivo do esquema, ou nada` | a função devolve outra coisa, como `true` | devolva `p.ok` ou um motivo |
| `control reaches end of non-void function` | a função de `thing.on` recusa num caso e não devolve nada no outro | termine-a com `return p.ok` |
| a página não mostra valores e trava os controles, com a placa conectada | a placa e a página vieram de esquemas diferentes | compile e grave a placa de novo, e atualize a página; no Arduino IDE, baixe os arquivos antes |
| `casa.h foi gerado para outra versão do SDK` | a biblioteca foi atualizada depois, no Arduino IDE | baixe os arquivos de novo no portal, ou rode de novo o comando da biblioteca instalada |
| `o estado completo chega a ... B, e o ESP8266 envia até 1014 B` | os campos não cabem numa mensagem do ESP8266 | [diminua a lista ou os textos](#o-que-não-cabe-no-esp8266) |
| `há mais de um esquema no projeto` | dois arquivos de esquema na raiz ou em `src/`, no PlatformIO | diga qual com `custom_devui_schema` |
| `devui_add_schema: apague .../casa.h` | há uma cópia antiga do `casa.h` ao lado do programa, no ESP-IDF | apague-a: a compilação já gera o dela |
| `já existe e não foi gerado pelo devui` | um arquivo seu tem o nome de um gerado, como `web/casa.js` | mude o nome do seu arquivo ou o do esquema |
| `um programa tem um esquema só` | dois arquivos gerados no mesmo programa | junte os dois esquemas num só |
| `mudou, mas a versão 1 já foi publicada` | o esquema publicado não muda | `schema next`, como a mensagem diz |
| `é um nome reservado do SDK` | nomes como `on`, `set`, `state` e `history` são da biblioteca | escolha outro nome |
| o gráfico começa com um zero | um inteiro com histórico sem valor inicial | dê o valor antes do `thing.begin()` |
| o aviso da placa não aparece | nenhuma página estava aberta | use um campo, não uma action |
| a API responde `422` com `unknown_schema` | a versão da placa não está registrada no produto, ou o dispositivo está sem produto | `schema push`; a `message` da resposta diz qual é o caso |
| a API responde `409` com `schema_mismatch` | a placa foi gravada com outro esquema, e a nuvem ainda não sabia | faça o que a `message` diz: chamar de novo, ou registrar o esquema da placa |

## Limites

| O quê | Quanto |
|---|---|
| Esquemas por firmware | 1 |
| Campos | 128 (uma lista conta como um) |
| Actions | 64, com até 32 parâmetros e 32 retornos cada |
| Arquivo do esquema | 64 KB |
| Texto | 254 bytes num campo; 1.000 num parâmetro ou retorno |
| Pedido e resposta | cerca de 1 KB no ESP8266; 4 KB nos outros |
| Todos os campos juntos | cerca de 1 KB no ESP8266; 4 KB nos outros |

**Memória.** O gerador mostra a conta do seu esquema, também ao compilar, quando ele muda. No ESP8266, o esquema do LED reserva 864
bytes, e o da casa, 1.412 bytes. No ESP32 a conta é parecida, e sobra muito mais memória.

No [modo local](modo-local.md), o estado e as actions funcionam, sem histórico; quem abre a página ali é operador, então o que pede o dono
fica travado. No modo cofre também funcionam, sem histórico nem API.


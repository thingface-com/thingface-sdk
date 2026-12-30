# O contrato da tela e do histórico

Um contrato diz, num arquivo JSON, quais valores a placa publica, de que tipo cada um é e com que frequência vão à
**tela** e ao **histórico**. Com ele a placa manda só os valores, em binário, sem os nomes dos campos, e a página volta
a montar o objeto. Quem não usa contrato não muda nada: as mensagens seguem como são.

A CLI do SDK confere o arquivo e gera, dele, o código dos dois lados:

```sh
python tools/devui.py contract check thermostat.v1.json thermostat.v2.json
python tools/devui.py contract gen thermostat.v1.json thermostat.v2.json --c main/thermostat_contract.h --js web/thermostat_contract.js
```

Os dois comandos rodam sem rede e sem chave. O exemplo desta página, com o que é gerado, está em
`tests/contract`, na raiz do SDK.

## O arquivo

```json
{
  "format": 1,
  "name": "thermostat",
  "version": 2,
  "screen": {"every": "2s"},
  "history": {"every": "2min", "keep": "8h", "buffer": "2KB"},
  "fields": [
    {"name": "temperature", "type": "decimal", "scale": 100, "null": true, "tolerance": 0.1, "to": ["screen", "history"]},
    {"name": "heat.relay", "type": "bool", "urgent": true, "to": ["screen", "history"]},
    {"name": "heat.state", "type": "enum", "values": ["off", "waiting", "on"], "urgent": true},
    {"name": "wifi_rssi", "type": "int8", "tolerance": 4},
    {"name": "note", "type": "text", "max": 12}
  ]
}
```

Um ponto no nome junta campos num grupo (`heat.relay` é `state.heat.relay` no firmware). Sem `to`, o campo vai só à tela.

| Tipo | Bytes | No struct do firmware |
|---|---|---|
| `bool` | 1 | `bool` |
| `enum`, com `values` | 1 | `uint8_t`, com as constantes geradas |
| `int8`, `uint8`, `int16`, `uint16`, `int32`, `uint32` | 1, 2 ou 4 | o inteiro de mesmo tamanho |
| `float` | 4 | `float`; `NAN` é o nulo |
| `decimal`, com `scale` | 2 | `float`; `NAN` é o nulo, com `"null": true` |
| `decimal32`, com `scale` | 4 | `double`; `NAN` é o nulo, com `"null": true` |
| `ipv4` | 4 | `uint8_t[4]` |
| `text`, com `max` de 1 a 254 bytes | 1 + o texto | `char[max + 1]` |
| `bytes`, com `max` de 1 a 4.000 | 2 + os bytes | `struct { uint16_t len; uint8_t data[max]; }` |
| `countdown` | 2 | `uint16_t`: segundos que faltam; só na tela |
| `countup` | 4 | `uint32_t`: segundos passados; só na tela |

`tolerance` é a menor mudança que vai à tela, na unidade do valor; sem ela, qualquer uma vai. `urgent` manda a mudança na hora.

| `screen` | O que diz | Padrão |
|---|---|---|
| `every` | de quanto em quanto tempo vai o que mudou | `2s` |
| `alive` | sem mudança, de quanto em quanto tempo vai o sinal de vida | `30s` |
| `whole` | de quanto em quanto tempo vai o estado completo | `60s` |
| `idle` | o estado completo sem ninguém vendo, ou `off` | `off` |

| `history` | O que diz | Padrão |
|---|---|---|
| `every` | de quanto em quanto tempo se faz uma amostra | obrigatória |
| `keep` | por quanto tempo a nuvem guarda | obrigatória |
| `buffer` | a memória da placa para as amostras não confirmadas, ou `app` | obrigatória |
| `send` | `now`, ou o limite do pacote: `{"time": "5min"}`, `samples`, `bytes` | com `every` menor que 1 min, pacotes de 1 min; senão, `now` |
| `live` | com alguém vendo, manda na hora mesmo com pacote | `true` |
| `guest` | se o convidado que não é administrador lê o histórico: `none` ou `read` | `none` |

As durações levam a unidade: `ms`, `s`, `min`, `h` ou `d`. Com tela e histórico, uma das duas `every` é múltipla da outra.

## Quando o arquivo é recusado

A mensagem diz o arquivo, o campo, o motivo e o código, e o comando sai com **2**:

```
devui contract: contrato recusado: thermostat.json: fields[0] (temperature).scale: decimal pede a escala: 1, 10, 100, 1000, 10000, 100000 ou 1000000; veio null (bad_scale)
```

O `check` também mostra a conta da memória: o tamanho da amostra, quantas cabem no `buffer`, por quanto tempo a placa
aguenta sem a nuvem e a fila de envio que o contrato pede.

## O cabeçalho do firmware

`--c` gera um cabeçalho que vale em C99 e em C++11, da versão mais alta que veio:

- `ThermostatState`, o struct do estado, com um struct dentro para cada grupo. Um campo com nome reservado em C ou C++
  ganha um `_` no fim (`default` vira `default_`);
- as constantes de cada `enum`: `THERMOSTAT_HEAT_STATE_ON`;
- `thermostat_contract`, com a tabela dos campos e a memória estática.

Pode ser incluído em quantos arquivos `.c` e `.cpp` quiser: a memória existe uma vez só no programa. A compilação para
com uma mensagem se o SDK instalado não serve ao contrato ou se a fila de envio (`DEVUI_CONN_TXQ`) é pequena para ele.

## Publicar no firmware

Preencha o struct e chame `devui_publish` quantas vezes quiser, por exemplo a cada volta do laço. O SDK copia os valores, faz
a amostra se for a hora e manda sozinho só o que mudou. Não há JSON, cronômetro nem lista de abas no seu código.

```c
#include "devui.h"
#include "thermostat_contract.h"

static void publicar(float graus, bool rele)
{
    ThermostatState s = {0};
    s.temperature = graus;      /* NAN: sem valor */
    s.heat.relay = rele;
    s.heat.state = rele ? THERMOSTAT_HEAT_STATE_ON : THERMOSTAT_HEAT_STATE_OFF;
    s.wifi_rssi = -58;
    devui_publish(&thermostat_contract, &s);
}
```

No Arduino, no ESP32 e no ESP8266, o contrato é achado pelo tipo do struct: `DevUI.publish(s);`. No
[SDK do computador](sdk-de-computador.md), a chamada é a mesma do ESP-IDF.

- **Publique antes do `devui_start`** também: a primeira conexão já anuncia o contrato. Se o primeiro `devui_publish` vier depois
  de a placa conectar, o SDK reconecta uma vez. **Exceção:** com `"buffer": "app"`, publique logo depois do `devui_start`
  ([por quê](#guardar-as-amostras-no-seu-programa)).
- **De qualquer tarefa**, nunca de uma interrupção. Cada chamada é um estado inteiro: preencha todos os campos.
- **Continue chamando mesmo sem mudança**, pelo menos tão rápido quanto o menor entre `history.every` e `screen.alive`. Quem para de
  publicar para de dar sinal de vida: um programa travado não parece um valor que não mudou.
- **Um contrato por firmware.** O `devui_send`, o `devui_reply` e os callbacks continuam funcionando ao lado dele.
- **A mensagem de 1 byte `0xDF`**, sem `DEVUI_TEXT`, é da página pedindo o estado completo. Com um contrato em uso, o SDK a responde e o
  seu programa não a vê.

O SDK manda a tela só enquanto há alguém com a página aberta: o estado completo a quem abre, e depois o que mudou.

`devui_time_ms()` dá a hora da nuvem agora, em milissegundos desde 1970, ou 0 antes da primeira conexão desde que a placa ligou. Não
precisa de contrato e não mexe no relógio do sistema.

## A conta da memória

O contrato não aloca nada enquanto a placa roda. Tudo é fixo e conhecido na compilação:

| O quê | Quanto |
|---|---|
| Motor do contrato | 320 B num chip de 32 bits |
| Memória da tela | 2 × os valores da tela + uma amostra + 1 bit por campo + 4 B por campo + 32 B |
| Histórico | o `buffer` do contrato; nada com `"app"` |
| Flash, com um contrato | de 17 a 19 KB, mais 6 KB da página no [modo local](modo-local.md) |

O contrato `tests/contract/thermostat.v2.json`, de 8 campos, com 28 B de tela e 3 B de amostra, gasta 124 B de tela, 320 B de motor e os 2.048 B do
`buffer`. **Um firmware que não usa contrato não gasta nada:** nem RAM, nem a flash do motor.

O `contract check` faz a conta do histórico: quantas amostras cabem e por quanto tempo a placa aguenta sem a nuvem. Cheia a memória, a
amostra mais antiga se perde, e o gráfico mostra a falha.

## O histórico na placa

O SDK guarda cada amostra até a nuvem dizer que a gravou, e manda de novo o que ficou sem resposta: depois de uma queda, ou
quando a nuvem passa 3 minutos sem responder a nenhuma. Não há código a
escrever, menos em dois casos:

- **Antes de reiniciar por conta própria**, chame `devui_history_flush(5000)`: ele manda o que falta e espera a confirmação. O
  reinício do [OTA](ota.md) do SDK já faz isso sozinho.
- **Para uma tela ou um log**, `devui_history_status` diz se o histórico está ligado, quantas amostras esperam e quantas se perderam.

A memória não sobrevive a uma queda de energia. Quem precisa disso guarda as amostras no próprio programa.

## Guardar as amostras no seu programa

Com `"buffer": "app"`, o SDK faz e numera as amostras, e o seu programa as guarda onde quiser: cartão SD, flash, arquivo. São três
eventos e uma função:

| Passo | Evento ou função | O que fazer |
|---|---|---|
| 1 | `DEVUI_EV_HISTORY_SAMPLE` | guardar `history->record`, `history->len` bytes, como veio, depois dos anteriores |
| 2 | `DEVUI_EV_HISTORY_WANT` | o SDK pode mandar: anote o pedido e leia o cartão na sua tarefa |
| 3 | `devui_history_give` | entregar os registros pedidos, um depois do outro, com o `id` do evento |
| 4 | `DEVUI_EV_HISTORY_STORED` | a nuvem respondeu até `history->number`: já pode apagar |

- **O pedido** traz a série e o número do último registro que já foi: entregue os que vêm depois dele, na ordem em que foram guardados. Série 0
  quer dizer a partir do mais antigo ainda sem resposta.
- **Não há mais nada?** Chame `devui_history_give(id, NULL, 0, NULL)`.
- **Sem pressa.** Enquanto você lê o cartão, a tela continua. Pedido sem resposta vem de novo.
- **No `HISTORY_SAMPLE` da placa, não chame o SDK:** o evento vem de dentro do `devui_publish`, na tarefa que o chamou. No computador ele vem
  na thread do SDK, como os outros.
- **Aqui, publique logo depois do `devui_start`**, e não antes: o registro diz de quem é a amostra, e antes dele o SDK ainda não sabe quem é o dono.
  A nuvem recusa as amostras feitas antes (`stored` falso), e o log da placa avisa.
- **`stored` falso** quer dizer que a nuvem recusou aquelas amostras (velhas demais, ou de um dono anterior). Apague do mesmo jeito.

O registro tem 28 B de cabeçalho e os valores da amostra. Guarde-o como veio. Para achar um registro no arquivo, bastam três campos, em
little-endian:

| Posição | Tamanho | O quê |
|---|---|---|
| 0 | 1 | formato do registro: 1 |
| 1 | 1 | marcas do SDK |
| 2 | 2 | tamanho do registro inteiro |
| 4 | 4 | série: muda a cada partida da placa |
| 8 | 4 | número: sobe 1 a cada amostra |
| 12 | 16 | dono, versão do contrato, período e hora, do SDK |
| 28 | | os valores |

Registros de uma partida anterior, ou de uma versão anterior do contrato, sobem certos: cada um diz de qual é. A amostra feita antes de a placa
saber a hora, e enviada só depois de um reinício, fica no histórico na ordem certa, sem a hora exata.

Um exemplo completo, com arquivo, leitura lenta e registro cortado por uma queda de energia, está em
`tools/contract-sim/records.c`.

## A página

`--js` gera um módulo ES só com dados, com **todas** as versões que vieram. Dê sempre todas as que ainda estão em alguma
placa: uma página que não conhece a versão da placa não tem como ler os valores.

### Ler na página

```js
import { connect } from '/_devui/v1.js';
import contract from './thermostat_contract.js';

const dev = await connect();
const state = dev.contract(contract);
state.on('state', (s) => { graus.textContent = s.temperature?.toFixed(1) ?? '--'; });
state.on('outdated', () => { aviso.textContent = 'Atualize esta página.'; });
```

- **`state` traz sempre o objeto inteiro**, com os grupos: `s.heat.relay`. Decimal sem valor é `null`, `enum` vem pelo nome, e `countdown` e `countup`
  vêm já com o tempo que passou.
- **O evento só vem quando chega uma mensagem.** Para um relógio ou uma contagem na tela, leia `state.current` uma vez por segundo: é o mesmo
  objeto, com os contadores em dia, ou `null` antes da primeira mensagem.
- **Mensagem perdida** se conserta sozinha: a página percebe e pede o estado completo.
- **`outdated`** quer dizer que a placa usa uma versão que a página não tem. Antes de avisar, a página a procura na nuvem.
- **`if (dev.contract)`** diz se a lib servida já tem o recurso. `dev.on('message')` continua igual.
- **No modo local** a página funciona do mesmo jeito: a placa serve também o `/_devui/contract.js`, que a lib carrega sozinha.

### O histórico na página

```js
const parar = dev.history('temperature', { last: '8h' }, (pontos, { gap, error }) => {
  desenhar(pontos.map((p) => [p.t, p.values.temperature]));
});
```

A função recebe todos os pontos a cada chamada: primeiro o que a nuvem guardou, depois também cada amostra nova. O primeiro argumento aceita uma
lista de campos.

| Opção ou resposta | O que é |
|---|---|
| `last` | de quanto tempo para trás até agora, e segue ao vivo: `'8h'` ou milissegundos |
| `from`, `to` | um intervalo; sem `to`, segue ao vivo |
| `points` | de 2 a 2.000: um intervalo com mais de 6.000 amostras volta resumido, com `min` e `max` em cada ponto |
| `p.t`, `p.values` | a hora, em ms, e os valores por nome (`'heat.relay'`) |
| `p.approx` | a placa não sabia a hora daquela amostra: `t` é uma estimativa |
| `gap` | o último trecho sem amostras |
| `error` | por que a nuvem não respondeu; `UNAVAILABLE` na página da própria placa |

Leem o histórico o dono, quem é da conta dele e quem ele convidou como administrador. Os outros convidados, só com `"guest": "read"`. Na rede local não há histórico: ele mora na
nuvem.

## Versões

Mudou um campo, um tipo ou um destino, suba `version` e guarde o arquivo da anterior. Entre versões, um campo de mesmo
nome mantém o tipo e a escala, e um `enum` só ganha valores no fim da lista.

Num CI, `contract gen ... --check` não grava nada e sai com **1** se um arquivo gerado não é o que os contratos dão agora.

A página busca a versão que não tem num endereço da nuvem que não pede login. Quem já teve acesso ao dispositivo e guardou o endereço ainda
o lê: ele traz os **nomes e os tipos dos campos**, nunca um valor. Não ponha nada reservado no nome de um campo.

## Registrar no produto

Com a chave de publicação do produto, como no [`tables`](cli.md):

```sh
python tools/devui.py contract push thermostat.v2.json --project-key pk_... --key-file ~/.devui-chave
python tools/devui.py contract get --project-key pk_... --key-file ~/.devui-chave
python tools/devui.py contract get --name thermostat --version 2 --project-key pk_... --key-file ~/.devui-chave > thermostat.v2.json
```

Uma versão registrada não muda mais: o mesmo número com outro conteúdo é recusado, e o caminho é subir `version`.
Mandar de novo o mesmo arquivo não faz nada.

As frequências mudam sem firmware novo, para o produto inteiro ou para uma placa:

```sh
python tools/devui.py contract set --name thermostat --screen every=5s --history send.time=10min --project-key pk_...
python tools/devui.py contract set --name thermostat --device <id> --screen every=1s --project-key pk_...
python tools/devui.py contract set --name thermostat --defaults --project-key pk_...
```

O que vai no comando é o ajuste inteiro, não um acréscimo ao anterior; `--defaults` volta ao que o contrato diz. Em `--screen`:
`every`, `alive`, `whole` e `idle`. Em `--history`: `every`, `keep`, `live`, `guest`, `send=now`, `send.time`,
`send.samples` e `send.bytes`. Campos, destinos e `buffer` só mudam com outra versão do contrato. Os códigos de saída são
os da [CLI](cli.md).

## Limites

| Limite | Valor |
|---|---|
| Arquivo do contrato | 64 KB, de 1 a 128 campos |
| Tela no pior caso, amostra no pior caso | 4.000 B cada |
| Fila de envio (`DEVUI_CONN_TXQ`) | o estado completo mais 15 B, e a amostra mais 27 B (29 B se ela tem `text` ou `bytes`), mais 10 B de cada |
| `screen.every` | de 200 ms a 1 h |
| `history.every` | de 1 s a 24 h |
| `history.keep` | de 1 h a 3.650 dias |
| `buffer` | de 64 B a 1 MB, com lugar para dois pacotes e dois minutos de amostras |
| Estado completo | um a cada 300 ms; a pedido da página, um por segundo |
| Contratos por firmware | 1 |

No modo cofre a tela funciona, cifrada, e não há histórico. A placa cifra uma cópia da mensagem para cada página aberta, e todas
dividem a fila de envio. Com a fila padrão do ESP32 (`DEVUI_CONN_TXQ` de 4.096 B), os valores da tela, no pior caso, têm de caber em:

| Páginas abertas ao mesmo tempo | Valores da tela |
|---|---|
| 1 | 1.997 B |
| 2 | 1.521 B |
| 3 | 1.314 B |
| 4 (o máximo da placa) | 973 B |

Acima disso nenhuma das páginas recebe a tela até uma delas fechar, e o log da placa avisa uma vez. Uma fila maior aumenta o limite.

## Compatibilidade

**Em projeto novo, use o contrato.** O JSON será descontinuado, e só depois que todas as placas que o usam forem atualizadas: até lá, elas continuam
funcionando. Atualizar o SDK não muda nada: o contrato só começa a valer quando o firmware chama `devui_publish`. Placas em JSON e placas com contrato convivem no mesmo produto.

| Placa | Nuvem | O que acontece |
|---|---|---|
| sem contrato | qualquer uma | tudo como antes |
| com contrato | com o histórico ligado no produto e a versão registrada | tela e histórico |
| com contrato | com o histórico desligado, ou versão não registrada | a tela funciona; as amostras esperam na placa |

**O histórico nasce desligado, e é você que o liga:** no portal, em **Desenvolvedor** > o produto > a aba **Mensagens e histórico**, marque "Guardar o
histórico dos dispositivos deste produto". Vale para as placas do produto em até um minuto, sem firmware novo. Desligar não apaga o que já está guardado.
O modo cofre não guarda histórico.

Antes de migrar um produto:

1. **Publique primeiro a página**, que entenda o JSON e o contrato (`dev.on('message')` e `dev.contract`), e só depois o firmware. Uma página
   só de JSON não lê o contrato.
2. **Registre a versão** com `contract push` antes de o firmware chegar às placas.
3. **Usa a [API](api-de-dispositivos.md), webhooks ou o fluxo de eventos?** A nuvem converte para JSON, mas com a página fechada a placa não manda a tela.
   Veja [Passar do JSON para o contrato](migrar-do-json.md), com o passo a passo.

## Testar sem placa

`tools/contract-sim`, na raiz do SDK, é um dispositivo com contrato na linha de comando, no Linux ou no Windows: simula um
termostato, escolhe a versão do contrato, guarda as amostras num arquivo e imita um cartão lento ou um programa travado.

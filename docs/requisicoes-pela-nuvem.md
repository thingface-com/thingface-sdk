# Requisições pela nuvem

A placa pede à nuvem uma requisição HTTPS a um endereço da internet e recebe a resposta **pela conexão que já tem**,
sem abrir um TLS próprio. Não há segundo contexto TLS nem pacote de certificados no firmware: a RAM que um segundo TLS
pediria fica livre, e no ESP8266, onde um segundo TLS nem cabe, o recurso funciona igual. O exemplo completo é o
[`BuscarPelaNuvem`](../arduino/examples/BuscarPelaNuvem/BuscarPelaNuvem.ino).

## Quem decide para onde a placa pode pedir

A lista de destinos é do **produto**, nunca do firmware: uma placa, mesmo adulterada, não alcança nada fora dela. Cada
entrada diz o host exato, o começo do caminho, os métodos, os cabeçalhos que a placa pode mandar, o teto da resposta e
o intervalo mínimo entre dois pedidos da mesma placa ao mesmo endereço. Vale a lista do produto em que a placa está
**registrada na nuvem** (o que a página do dispositivo no console mostra), nunca o do `project_key` do firmware: uma
placa que veio de outro produto pede com a lista dele até ser trocada de produto nessa página. Há dois caminhos, que
gravam a mesma lista, com uma versão própria:

- no console: **Desenvolvedor** > o produto > a aba **Acesso à internet pela nuvem**;
- na CLI do SDK, com a chave de publicação do produto:

  ```sh
  python tools/devui.py fetch push destinos.json --project-key pk_... --key-file ~/.devui-chave
  python tools/devui.py fetch get --project-key pk_... --key-file ~/.devui-chave > destinos.json
  ```

O arquivo:

```json
[
  {
    "host": "outlook.office365.com",
    "path_prefix": "/owa/calendar/",
    "methods": ["GET"],
    "headers": ["Accept"],
    "max_bytes": 131072,
    "min_interval_s": 60,
    "tag_ignore": ["DTSTAMP:"]
  },
  {
    "host": "api.exemplo.com.br",
    "path_prefix": "/v1/",
    "methods": ["POST"],
    "headers": ["Authorization"],
    "content_type": "application/json",
    "max_bytes": 4096,
    "min_interval_s": 0
  }
]
```

As regras, as mesmas na nuvem e na CLI:

- até **8** destinos por produto;
- `host`: o nome exato, com ponto, em minúsculas (o IDN vai em punycode); nunca um IP, um curinga, `localhost` nem um
  endereço do ThingFace (`thingface.com` e os de baixo);
- `path_prefix` (opcional): o caminho começa com ele, como `/owa/calendar/`; sem pasta `.` nem `..`;
- `methods`: `GET` e/ou `POST`; com `POST`, o `content_type` é obrigatório;
- `headers` (opcional): até 4 nomes que a placa pode mandar; `Cookie`, `Host`, `Content-Type`, os de conexão e os
  `CF-*` nunca;
- `max_bytes`: de 1 a 262.144 (256 KB); padrão 65.536;
- `min_interval_s`: de 0 a 86.400; padrão 60.

O dono de cada placa vê, na página do dispositivo, para quais endereços ela pode pedir.

## A API da placa

```c
#include "devui.h"

static void ao_buscar(const devui_fetch_event_t *e, void *ctx)
{
    if (e->kind == DEVUI_FETCH_HEAD) {
        /* a resposta chegou: e->result, e->status, e->type, e->size, e->tag */
    } else if (e->kind == DEVUI_FETCH_DATA) {
        /* e->data, e->len, a partir de e->offset, em ordem */
    } else {
        /* DEVUI_FETCH_END, uma vez: e->result */
    }
}

devui_fetch_get("https://outlook.office365.com/owa/calendar/.../calendar.ics", marca, 131072, ao_buscar, NULL);
```

No Arduino, `DevUI.fetchGet(url, cb, ctx, marca, max)` e `DevUI.fetch(&pedido, cb, ctx)` (o `POST`, com cabeçalhos e
corpo). O callback roda na task do SDK (no ESP8266, no `loop()`): curto, sem `Serial` demorado.

- **Os eventos:** `DEVUI_FETCH_HEAD` quando a resposta chega, `DEVUI_FETCH_DATA` com o corpo em ordem, em pedaços de
  até um quadro (cerca de 1 KB), e `DEVUI_FETCH_END` **uma vez**. Sem resposta (a conexão caiu, nada veio em 45 s),
  só o `END`, com `DEVUI_FETCH_UNAVAILABLE`. O SDK não guarda o corpo: leia-o enquanto chega.
- **"Só se mudou":** passe em `tag` a marca do último corpo que a placa leu inteiro (o `e->tag` do `HEAD`). Se nada
  mudou, a resposta é `DEVUI_FETCH_SAME`, sem corpo, mesmo de um servidor que não manda `ETag`. A marca é o SHA-256 do
  corpo; com `tag_ignore` na entrada da lista, é o SHA-256 do corpo sem as linhas que começam com aqueles textos (e sem
  as de continuação delas). É para a origem que carimba a hora em cada resposta, como o `DTSTAMP` de um ICS do Outlook:
  sem isso, o "igual" nunca viria. O corpo que chega à placa é sempre o inteiro.
- **Os resultados:** `DEVUI_FETCH_OK` (a origem respondeu; o status HTTP em `e->status`, inclusive 4xx e 5xx),
  `DEVUI_FETCH_SAME`, `DEVUI_FETCH_INVALID` (fora da entrada da lista), `DEVUI_FETCH_FORBIDDEN` (fora da lista, sem
  dono ou desligado), `DEVUI_FETCH_QUOTA` (a franquia do mês), `DEVUI_FETCH_LIMIT` (um teto: espere
  `e->retry_after_ms`), `DEVUI_FETCH_UNAVAILABLE` (a origem fora ou lenta, a saída da nuvem fora) e
  `DEVUI_FETCH_TOO_LARGE`.
- **O `POST`:** corpo de até 4.096 B (o que a fila de envio do SDK comporta: cerca de 4 KB no ESP32, menos de 1 KB no
  ESP8266). A nuvem nunca repete um `POST` nem segue o redirecionamento dele: um 3xx volta à placa, com o `Location`.

## Os limites

| Teto | Valor |
|---|---|
| Em curso por placa | 2 |
| Pedidos por placa | 5 de rajada, 10 por minuto (anunciados pela nuvem na conexão) |
| Intervalo mínimo por placa e endereço | o `min_interval_s` da entrada |
| Por produto, somando a frota | 20 por segundo |
| Por host de destino, somando todas as contas | 50 por segundo e 5 MB/s |
| Resposta | o `max_bytes` da entrada (até 256 KB) |
| URL | até 1.024 B; 4 cabeçalhos de até 512 B |
| Prazo da origem | 5 s até os cabeçalhos, 10 s sem dados, 20 s no total |

Os bytes contam na **franquia do mês**, ida e volta: o pedido e a resposta, inclusive o "igual" e as recusas. O pedaço
do corpo que a nuvem manda de novo, porque a placa o perdeu, não conta outra vez.

Duas consequências que aparecem no firmware:

- **O pedido que caiu no meio conta no intervalo mínimo.** A nuvem marca o intervalo quando o pedido vai à origem; se
  a conexão cai no meio do corpo, o próximo pedido ao mesmo endereço, dentro do `min_interval_s`, volta
  `DEVUI_FETCH_LIMIT`, com o `retry_after_ms` do que falta. Espere esse tempo antes de pedir de novo.
- **Antes de a placa estar online, o `devui_fetch` volta `ESP_ERR_INVALID_STATE`** (no Arduino, o `fetch` falha do
  mesmo jeito). No boot, espere a conexão com a nuvem (`DEVUI_EV_ONLINE`) antes do primeiro pedido.

## O que a nuvem vê

A requisição sai da nuvem do ThingFace, por um provedor de borda (Cloudflare). A URL, os cabeçalhos e o corpo passam
por ela **em claro**, também nos produtos com o modo cofre (que continua valendo para as abas). Nada disso é guardado
nem vai ao log: no registro, só o host e um resumo do caminho. Não ponha no firmware uma senha que você não poria numa
URL: ela viaja até a nuvem.

## Como funciona por baixo

A placa manda o quadro `FETCH` pela conexão; a nuvem confere o dono, a lista do produto, os tetos e a franquia, faz a
requisição e devolve o `FETCH_REPLY` e o corpo em `FETCH_CHUNK`, pelo crédito que a placa dá (`FETCH_WANT`). Num Wi-Fi
com perda, o TCP retransmite o que estava a caminho; a placa só repete o pedido de crédito depois de 10 s sem byte novo
e só desiste depois de 120 s com a conexão de pé. O fio está na especificação do protocolo `devui-1`.

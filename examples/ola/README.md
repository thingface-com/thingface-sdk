# Exemplo "Olá" (F2 T12.1)

A página manda um nome, e a placa responde com a saudação ("Olá, Ana!") a todas as abas abertas. É o menor exemplo que mostra as
três formas de a página saber que uma mensagem chegou, e o estado absoluto que deixa todas as abas certas depois de
uma queda.

O mesmo exemplo existe no Arduino, em `arduino/examples/Ola`, com a mesma página e as mesmas mensagens.

## Os três níveis de confirmação

A página tem três botões, um por nível da lib (`/_devui/v1.js`, D8):

| Botão | Chamada | O que a página sabe quando ela resolve |
|---|---|---|
| Enviar | `dev.send(m)` | o relay da nuvem recebeu; a placa pode nem estar online |
| Enviar e confirmar na placa | `dev.send(m, {ack: 'device'})` | o SDK da placa recebeu, e o `on_msg` retornou; o app ainda não aplicou |
| Pedir à placa | `dev.request(m)` | o app aplicou e respondeu (`devui_reply`): só este é "feito" |

Só o terceiro diz que a placa fez o que se pediu. Um `TIMEOUT` não prova que nada foi feito: a saudação no alto da
página, que vem do estado da placa, diz o que vale.

## As mensagens

- Da página: `{"nome":"Ana"}`, de 1 a 32 caracteres, sem caractere de controle.
- Da placa, marcada como estado (`DEVUI_STATE`, D20): `{"nome":"Ana","saudacao":"Olá, Ana!","vezes":3}`, a uma aba
  quando ela abre e a todas depois de cada mudança.
- A resposta de um pedido: o mesmo estado com `"ok":true`, ou `{"ok":false,"erro":"..."}` quando o nome não serve.

O estado vive na RAM: depois de um reinício, a saudação volta a "Olá, mundo!".

## Estado, fila e reconexão

- **Os callbacks só copiam e enfileiram** (`on_msg`, `on_event` em `main/main.c`): rodam na task do SDK e não podem
  bloquear (`devui.h`). A task do app (`app_task`) aplica, responde, manda o estado e pede o código de pareamento.
- **Reconexão:** o SDK reconecta sozinho; cada aba que continua aberta volta como `SESSION_OPEN` e recebe o estado
  inteiro na hora. Com a placa offline, `devui_send` devolve `ESP_ERR_INVALID_STATE`, e o app não trata isso como
  erro.
- **Fila do SDK cheia ou cota:** o estado que não saiu (`ESP_ERR_NO_MEM`, `DEVUI_ERR_OVER_QUOTA`) vai de novo a todas
  as abas depois do `DEVUI_EV_TX_READY`, ou um segundo depois. Só o último estado importa.
- **Pedido velho:** um pedido de uma conexão que caiu, ou que esperou mais de 10 s na fila, é descartado sem ser
  aplicado: a página já recebeu `OFFLINE` ou `TIMEOUT` por ele, e aplicá-lo agora seria um comando executado atrasado.
  Quem confere a espera na fila é o app (a hora da chegada, `at_ms`, guardada no callback): o SDK descarta o que chega
  velho só antes do callback, e não confere a idade depois. Já o pedido de uma conexão que caiu o SDK também recusa no
  `devui_reply` (`DEVUI_ERR_STALE_REQUEST`, que quer dizer "a conexão do pedido acabou", não "pedido velho").

## Compilar

Como o exemplo do LED, é um build de release, o perfil de confiança padrão do SDK: sem nada, ele vai ao serviço
(`gw-v1.thingface.com:443`) com as raízes de produção do SDK. O Wi-Fi fica em `sdkconfig.local` (fora do git; os nomes
são os do menu "devui examples: network and gateway", de `examples/comum/Kconfig`, os mesmos do LED):

```
CONFIG_EXAMPLE_WIFI_SSID="rede"
CONFIG_EXAMPLE_WIFI_PASSWORD="senha"
```

Um gateway de teste (`CONFIG_EXAMPLE_GATEWAY_HOST` e `_PORT` no mesmo arquivo, com as raízes dele em `main/ca.pem`,
também fora do git) só entra no build de desenvolvimento do serviço: o `sdkconfig.dev` na lista, depois do
`sdkconfig.defaults` (`sdkconfig.defaults;sdkconfig.dev;sdkconfig.local`). O build de release o recusa.

Sem SSID, vale a rede que o driver do Wi-Fi guardou na NVS (a do Improv do exemplo do LED). Dentro de `examples/ola`:

```
idf.py -B build/esp32s3 -D IDF_TARGET=esp32s3 -D SDKCONFIG=build/esp32s3/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local" build
```

A tabela de partições é a do SDK, a mesma do LED e dos outros exemplos: a placa passa de um exemplo a outro e mantém a
chave e o `device_id`. O código de pareamento sai na serial pelo SDK (`devui: pair code XXXX-XXXX ttl=NNN`, quando a
nuvem já tem o código), como no LED.

`tools/ci_idf_examples.sh <alvo> ola` compila como o CI, com um Wi-Fi fictício, e confere que o firmware não tem os
ganchos de teste e que o lock que o git guarda não mudou.

## Sem porta aberta

O exemplo só usa o Wi-Fi em modo estação e só abre a conexão de saída do SDK: nenhum ponto de acesso, nenhum servidor
local (§10.2, item 12, do escopo). `tests/test_examples.py` procura nas fontes de todos os exemplos o que abriria um.

## Testes

`tests/test_json_campos.c` confere no PC a leitura do nome (`examples/comum/json_campos.c`): escapes, UTF-8 inválido,
caracteres de controle, objeto malformado e nada lido além do tamanho da mensagem. `tests/test_examples.py` confere
que a cópia do Arduino tem a mesma página e o mesmo `json_campos.c`.

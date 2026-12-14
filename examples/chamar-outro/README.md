# Exemplo "Chamar outro dispositivo" (F3 B18, etapa 4)

Uma placa aperta o botão de outro dispositivo **pela própria conexão com a nuvem**, sem uma segunda conexão TLS e sem
chave de acesso no firmware: chama `devui_call("portao", ...)`, e a nuvem entrega a mensagem ao dispositivo ligado com
esse apelido e devolve a resposta dele. É o caminho do ESP8266, que não aguenta duas conexões TLS, e de qualquer placa
que já fala com a nuvem.

O dono liga as duas placas no portal, na página da placa que chama, em "Ligar a outro dispositivo": escolhe o
dispositivo chamado, o apelido (`portao`) e o papel. O firmware só conhece o apelido. Como funciona, os resultados e o
lado da placa chamada: [Ligar um dispositivo a outro](../../docs/api-de-dispositivos.md#ligar-um-dispositivo-a-outro).

O mesmo exemplo no Arduino (ESP32 e ESP8266): `arduino/examples/ChamarOutro`.

## O que ele faz

1. Entra no Wi-Fi (o de `examples/comum`) e na nuvem; no limbo, pede o código de pareamento, como os outros exemplos.
2. Online pela primeira vez, faz **uma** chamada com o payload `{"acao":"<acao>","nonce":"<16 hex>"}` e imprime o
   que veio, por exemplo:

   ```
   I (5120) chamar: chamando portao: {"acao":"pulso","nonce":"9f2c4be07a1d3355"}
   I (5480) chamar: portao respondeu (2 B, texto): ok
   ```

3. A cada aperto do botão (o BOOT, GPIO 0, por padrão) faz mais uma. Nunca chama sozinho de novo.
4. Atende as chamadas das outras placas: uma sessão de outro dispositivo (`DEVUI_SESSION_DEVICE`) recebe
   `{"ok":true,"de":"outro dispositivo"}`; o resto, `{"erro":"so_dispositivos"}`.

## O que cada resultado quer dizer

| Resultado | O que o exemplo imprime e faz |
|---|---|
| `DEVUI_CALL_OK` | a outra placa respondeu; imprime a resposta dela (no portão: `ok`, `nao_dono`, `repetido`...) |
| `DEVUI_CALL_NO_REPLY` | `sem_resposta`: o prazo passou sem resposta, e a outra placa **pode ter feito**; o próximo aperto repete o mesmo `nonce` |
| `DEVUI_CALL_NOT_SENT` | a conexão desta placa caiu antes de a chamada sair: nada foi feito; o próximo aperto repete o mesmo `nonce` |
| `DEVUI_CALL_OFFLINE` | a outra placa não está conectada, ou caiu durante a chamada (se depois de recebê-la, pode ter feito); o próximo aperto repete o mesmo `nonce` |
| `DEVUI_CALL_NOT_LINKED` | não há ligação com esse apelido nesta placa (ou ela está no limbo, sem dono) |
| `DEVUI_CALL_FORBIDDEN` | bloqueio, o papel da ligação, ou o firmware de lá recusou |
| `DEVUI_CALL_LIMIT` | 2 chamadas por segundo e 60 por minuto por ligação, 4 de uma vez, ou uma cota; imprime a espera e **não repete** |
| `DEVUI_CALL_UNSUPPORTED` | a outra placa roda um SDK anterior à ligação entre dispositivos; grave nela um SDK novo |
| `DEVUI_CALL_BUSY` | as sessões da outra placa estão cheias |
| `DEVUI_CALL_TOO_LARGE` | a chamada ou a resposta passou do que o outro lado recebe |

A nuvem não repete nada (D8): a defesa contra a repetição é o `nonce`, que o firmware chamado confere.

## Configuração

No menu "devui example: call another device" (`main/Kconfig.projbuild`) e no da rede (`examples/comum/Kconfig`), em
`sdkconfig.local`, que o git ignora:

```
CONFIG_EXAMPLE_WIFI_SSID="rede"
CONFIG_EXAMPLE_WIFI_PASSWORD="senha"
CONFIG_CHAMAR_ALIAS="portao"
CONFIG_CHAMAR_ACAO="pulso"
```

O apelido não é segredo: a ligação mora na nuvem, e só o dono a cria ou desfaz.

## Compilar

ESP-IDF 5.5, na pasta do exemplo:

```
idf.py set-target esp32s3
idf.py build
```

Como os outros exemplos, é um build de release (o perfil padrão do SDK: `gw-v1.thingface.com:443` e as raízes de
produção; o de desenvolvimento do serviço é o `sdkconfig.dev`) com a tabela de partições do SDK, para a placa passar
de um exemplo a outro sem perder a chave.

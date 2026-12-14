# Exemplo "Chamada pela API" (F3 B18)

Uma placa aperta o botão de outro dispositivo pela nuvem: chama `POST https://api.thingface.com/v1/devices/{id}/messages`
com a chave de acesso do dispositivo, por `esp_http_client` e o bundle de certificados do ESP-IDF, e imprime na serial
o código HTTP e o corpo, que é a resposta da placa chamada. O payload leva um `nonce` aleatório, como o do portão.

Este exemplo **não roda o SDK**: quem chama só precisa de HTTPS. A placa chamada, sim, precisa do SDK com a API de
dispositivos (B18); a rota, os códigos e o lado do firmware chamado estão em
[API de dispositivos](../../docs/api-de-dispositivos.md).

## O que ele faz

1. Entra no Wi-Fi (o mesmo de `examples/comum`, só estação).
2. Com IP, faz **uma** chamada com o payload `{"acao":"<acao>","nonce":"<16 hex>"}` e imprime, por exemplo:

   ```
   POST /v1/devices/<id>/messages?wait=reply: {"acao":"pulso","nonce":"9f2c4be07a1d3355"}
   HTTP 200
   corpo (2 B, text/plain): ok
   200: a placa respondeu (o corpo acima é a resposta dela)
   ```

3. A cada aperto do botão (o BOOT, GPIO 0, por padrão) faz mais uma chamada. Nunca chama sozinho de novo.

## O que cada resposta quer dizer

| Código | O que o exemplo imprime e faz |
|---|---|
| `200` | a placa respondeu; o corpo é o que o firmware dela mandou com `devui_reply` (no portão: `ok`, `nao_dono`, `repetido`...) |
| `202` | com `wait=delivered` ou `accepted`: entregue no nível pedido, sem a resposta da placa |
| `401` | chave ausente, malformada, vencida ou revogada |
| `403` | a chave tem papel de leitor, que não manda mensagem |
| `404` | o dispositivo não existe, ou a chave não é dele (a mesma resposta, de propósito) |
| `413` | payload acima de 4 KB |
| `422` | `firmware_sem_api`: a placa roda um SDK anterior ao B18; grave nela um SDK novo |
| `429` | limite da chave (60 por minuto) ou cota do dispositivo; imprime o `Retry-After` e **não repete** |
| `503` | `offline` ou `ocupado` (o corpo diz qual); imprime o `Retry-After` e **não repete** |
| `424` | `sem_resposta`: o prazo passou sem resposta da placa, e o pedido **pode ter sido executado** |
| `504` | não vem da api, e sim da borda (um proxy no caminho desistiu de esperar); tratado igual ao `424`: o pedido **pode ter sido executado** |

Depois de um `424` ou de um `504`, ou da rede cair com o pedido já enviado, o próximo aperto manda **o mesmo `nonce`**: a placa
reconhece a repetição e não executa duas vezes (o portão responde `repetido`). Depois de qualquer outra resposta, o
próximo aperto sorteia um `nonce` novo. A nuvem não deduplica nada (D8): a defesa contra repetição é o `nonce` que o
firmware chamado confere.

## A chave fica fora do código

O dono do dispositivo chamado cria a chave na página dele no portal, em "Acesso por API", com nome e papel (para o
portão, papel de dono, porque ele só aciona para o dono). O texto `bwd_...` aparece uma vez só.

A chave e o resto vão em `sdkconfig.local`, que o git ignora (os nomes são os do menu "devui example: call through
the API", de `main/Kconfig.projbuild`, e os do Wi-Fi de `examples/comum/Kconfig`):

```
CONFIG_EXAMPLE_WIFI_SSID="rede"
CONFIG_EXAMPLE_WIFI_PASSWORD="senha"
CONFIG_API_CHAMADA_DEVICE_ID="<id do dispositivo>"
CONFIG_API_CHAMADA_KEY="bwd_..."
CONFIG_API_CHAMADA_ACAO="pulso"
```

Opcionais: `CONFIG_API_CHAMADA_HOST` (padrão `api.thingface.com`), `CONFIG_API_CHAMADA_WAIT_DELIVERED` ou
`CONFIG_API_CHAMADA_WAIT_ACCEPTED` (padrão: esperar a resposta), `CONFIG_API_CHAMADA_TIMEOUT_MS` (1000 a 10000,
padrão 10000, o máximo) e `CONFIG_API_CHAMADA_BUTTON_GPIO` (-1 desliga o botão).

O exemplo nunca imprime a chave. Ela fica na flash da placa: quem tiver a placa (ou um dump da flash) tem a chave.
Revogue-a na página do dispositivo quando a placa sair das suas mãos; a chave vale só para aquele dispositivo e só
para mandar mensagem e ler a presença.

## Compilar

Dentro de `examples/api-chamada`:

```
idf.py -B build/esp32s3 -D IDF_TARGET=esp32s3 -D SDKCONFIG=build/esp32s3/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local" build
```

A tabela de partições é a do SDK, a mesma dos outros exemplos: uma placa de teste que roda o SDK pode receber este
exemplo e voltar depois com a mesma chave e o mesmo `device_id` (este exemplo não toca na partição `devui`).

O mbedTLS fica como o ESP-IDF o traz, e não com o corte dos exemplos do SDK (só P-256 e X25519): a borda da API manda
uma cadeia cujo intermediário é assinado por uma chave P-384 (GTS Root R4), e quem chama precisa da curva P-384 para
conferi-la.

## Sem porta aberta

Como os outros exemplos, só o Wi-Fi em modo estação e conexões de saída: nenhum ponto de acesso, nenhum servidor
local. `tests/test_examples.py` procura nas fontes de todos os exemplos o que abriria um.

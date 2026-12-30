# Atualização remota de firmware (OTA)

O `devui_ota` é o componente opcional do SDK que atualiza o firmware da placa pela nuvem. O fabricante sobe o
`.bin` no portal (ou pela CLI); a nuvem o assina com a chave de firmware do produto e oferece a release às placas pela
própria conexão do SDK (`FW_OFFER`). A placa baixa o artefato por HTTPS direto do armazenamento (Cloudflare R2, URL
assinada de poucos minutos) e:

1. antes do primeiro byte gravado, confere o cabeçalho: a assinatura Ed25519 de uma das chaves do anel, o chip, o
   tamanho e o piso contra rebaixamento (`security_version`, guardado na NVS da placa);
2. grava o slot inativo (`esp_ota_begin` com `OTA_WITH_SEQUENTIAL_WRITES`, cedendo o núcleo a cada 32 KB);
3. relê o slot da flash, confere o SHA-256 e a assinatura de novo, e só então o promove;
4. reinicia (ou deixa o app decidir quando) e, na imagem nova, se confirma ou volta à anterior.

Um app sem o `devui_ota` compila e roda como antes. O OTA é do ESP-IDF (provado em placa no ESP32 e no S3; o C3
compila) e da biblioteca Arduino: no ESP32 com o core 3.3 ([Arduino-ESP32](#arduino-esp32)) e no ESP8266, pela própria
conexão do SDK e com garantias menores ([ESP8266](#esp8266)). Os exemplos são o
[`examples/ota`](../examples/ota/README.md) e o [`arduino/examples/Ota`](../arduino/examples/Ota/README.md).

## Ligar o OTA

O que o firmware precisa ter:

| | Por quê | Onde |
|---|---|---|
| A tabela de partições do SDK, com `ota_0` e `ota_1` | o OTA grava o slot que não está rodando | `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME` apontando para `partitions.csv` do componente `devui` |
| `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` | uma imagem nova que morre antes de se confirmar volta sozinha à anterior | `sdkconfig.defaults`, **antes da primeira gravação por cabo** (veja [Bootloader sem rollback](#bootloader-sem-rollback)) |
| A curva P-384 no mbedTLS | as raízes do armazenamento são chaves P-384 ([O pacote de CAs](#o-pacote-de-cas)) | não desligue `CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED`; sem ela o build para |
| O pacote de CAs do ESP-IDF | a cadeia do armazenamento é conferida por ele | `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y` (o padrão do IDF) |
| A chave pública de firmware do produto | a placa só aceita o que essa chave assinou | `CONFIG_DEVUI_OTA_KEY_1` ([A chave](#a-chave-pública-de-firmware)) |

O componente: no repositório, `ports/esp-idf/devui_ota`, ao lado do `devui` (o `EXTRA_COMPONENT_DIRS` de
`ports/esp-idf` traz os dois); no ESP Component Registry, o pacote `thingface/devui_ota`, que depende do
`thingface/devui` da mesma versão. O `main` pede `devui_ota` no `PRIV_REQUIRES`, e o app chama `devui_ota_begin`
uma vez, depois do `nvs_flash_init` e antes do `devui_start`:

```c
#include "devui_ota.h"

devui_ota_options_t ota = {
    .hooks = {.on_offer = on_offer, .on_ready = on_ready, .is_healthy = is_healthy}, /* os três são opcionais */
};
ESP_ERROR_CHECK(devui_ota_begin(&ota)); /* keys NULL: o anel de CONFIG_DEVUI_OTA_KEY_1..4 */
ESP_ERROR_CHECK(devui_start(&cfg));
```

O `PROJECT_VER` do `CMakeLists.txt` do projeto é a versão que o portal mostra e a que a release leva: suba-o a cada
release. O OTA é dos planos pagos: a aba Firmware do produto só aparece neles.

## A chave pública de firmware

O portal mostra a chave pública de firmware do produto em hex, 64 caracteres (Produto > Firmware > Chave de firmware,
"Chave pública (hex)", com o botão Copiar). Cole-a no `sdkconfig` (no `sdkconfig.defaults` do produto: a chave é
pública e pode ir para o git):

```
CONFIG_DEVUI_OTA_KEY_1="d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"
```

(esse valor é um vetor de teste da RFC 8032, não a chave de um produto). O build confere o texto: 64 caracteres hex,
maiúsculas ou minúsculas, nada só de zeros, nenhuma chave repetida e nenhum buraco no anel. Um erro de digitação para
o `idf.py build` com a mensagem `devui_ota: CONFIG_DEVUI_OTA_KEY_1 não é uma chave pública`, em vez de virar uma frota
que recusa toda atualização. Sem nenhuma chave, o build passa e `devui_ota_begin` devolve `ESP_ERR_INVALID_ARG` com o
aviso no log (o exemplo segue sem OTA).

O anel tem até 4 chaves, na ordem do portal (`CONFIG_DEVUI_OTA_KEY_1` a `_4`). A placa aceita uma release assinada por
qualquer uma delas, e nada pelo fio muda o anel. Para trocar a chave: gire-a no portal, ponha a nova em
`CONFIG_DEVUI_OTA_KEY_2` (mantendo a antiga em `_1`) e publique essa release, que ainda sai assinada pela antiga. Só
tire a antiga do anel quando todas as placas em campo rodarem um build que já tem a nova.

Quem guarda as chaves em outro lugar passa o anel em código, e ele vale no lugar do `sdkconfig`:

```c
static const uint8_t chaves[1][32] = {{0xd7, 0x5a, 0x98, 0x01, /* ... os 32 bytes */}};
devui_ota_options_t ota = {.keys = chaves, .n_keys = 1};
```

Os 32 bytes saem do hex do portal assim:

```
python -c "h='<os 64 caracteres>'; print(', '.join('0x' + h[i:i + 2] for i in range(0, 64, 2)))"
```

## Os ganchos do app

Os três são opcionais e rodam na task do SDK: leem o estado do app e devolvem na hora, sem bloquear e sem chamar a API
do SDK de dentro deles.

| Gancho | Quando | O que devolve | Sem ele |
|---|---|---|---|
| `on_offer(ctx, offer, &retry_after_ms)` | chegou uma oferta (`offer->version`, `release`, `size`), antes de baixar | `DEVUI_OTA_ACCEPT`; `DEVUI_OTA_DEFER` (adiada; `*retry_after_ms` diz quando oferecer de novo); `DEVUI_OTA_REFUSE` | aceita |
| `on_ready(ctx, release)` | a imagem foi baixada, conferida e promovida | `DEVUI_OTA_RESTART_NOW`, ou `DEVUI_OTA_RESTART_LATER` e o app chama `devui_ota_restart_now()` quando puder | reinicia sozinho em 2 s (uma placa sem tela não tem quem aperte) |
| `is_healthy(ctx)` | na imagem nova, 60 s depois do `HELLO_ACK` | `true` para ficar com ela; `false` volta à anterior | saudável |

O uso típico: não baixar nem reiniciar no meio de uma venda, de uma dose ou de uma impressão (adiar no `on_offer`,
`RESTART_LATER` no `on_ready`), e só confirmar a imagem nova quando o que importa no produto funciona (o sensor
responde, a tela desenhou, a task principal está viva). O [`examples/ota`](../examples/ota/README.md) mostra os
três com um interruptor "ocupado" na página. `devui_ota_state()` diz a fase (`DEVUI_OTA_IDLE`, `_DOWNLOADING`, `_PROMOTED`,
`_CONFIRMING`).

### O progresso na tela

Para uma barra de progresso, `devui_ota_progress(&p)` (desde a 1.2.0) preenche um `devui_ota_progress_t` com a fase,
a release, os bytes do artefato recebidos (`received`), o tamanho dele (`total`, o cabeçalho de 160 B mais a imagem) e
a porcentagem (`percent`, de 0 a 100), a mesma que vai à nuvem no `FW_STATUS` e que o portal mostra. Pode ser chamada
de qualquer task, a cada redesenho da tela:

```c
devui_ota_progress_t p;
devui_ota_progress(&p);
if (p.phase == DEVUI_OTA_DOWNLOADING) {
    desenhar_barra(p.percent);           /* 100 %: os bytes chegaram e a placa confere a imagem */
} else if (p.phase == DEVUI_OTA_PROMOTED) {
    desenhar_texto("REINICIANDO");
}
```

Antes de o cabeçalho assinado chegar, `total` é o tamanho da oferta. Em `_PROMOTED` a porcentagem é 100; em
`_CONFIRMING` (a imagem nova, depois do reinício) também, com `received` e `total` em 0, porque a contagem não
sobrevive ao reinício. Sem OTA em andamento, ou depois de uma falha, tudo vem 0 e a fase é `_IDLE`.

## A confirmação e o prazo

Depois do reinício, a imagem nova se confirma quando reconectou à nuvem, recebeu o `HELLO_ACK`, ficou 60 s de pé e o
`is_healthy` concordou. Só então o SDK chama `esp_ota_mark_app_valid_cancel_rollback`, sobe o piso de
`security_version` e manda `FW_STATUS aplicada`. Uma imagem que reinicia (ou é desligada) antes disso volta à anterior
no boot seguinte: é o que se quer de uma imagem que trava, e é também o que acontece com uma placa desligada da
tomada antes da hora.

O prazo é para **reconectar**: se a imagem nova não receber o `HELLO_ACK` até **10 minutos depois do boot**
(sem rede, com a nuvem fora de alcance), o SDK volta à imagem anterior. Reconectada dentro do prazo, os 60 s de pé e o
`is_healthy` seguem até o fim mesmo que passem dos 10 minutos (uma placa que reconecta aos 9 min 30 s se confirma aos
10 min 30 s; um `is_healthy` falso volta à anterior na hora). Para uma imagem que reconecta mas nunca fica 60 s seguidos
de pé (a conexão cai antes de cada fim, e a contagem recomeça), há um teto de segurança: o prazo mais 5 minutos (ou mais
os 60 s e 1 minuto, quando o `confirm_ms` passa de 4 minutos); nele, o SDK volta à anterior. O prazo é do app, no
`sdkconfig`:

```
CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S=600
```

(de 120 s a 24 h). Dê mais a um produto cuja rede pode demorar a voltar depois de um reinício (um gateway que sobe
devagar, um modem celular); nunca menos que o tempo de conectar. O `devui_ota_options_t.confirm_deadline_ms`, quando não
é 0, vale no lugar dele.

Se o `esp_ota_mark_app_valid_cancel_rollback` falhar, o SDK tenta de novo uma vez; falhando outra vez, a imagem fica
sem confirmar: o piso não sobe, não sai `aplicada`, sai `FW_STATUS falhou` com o erro 13 (`flash`, o `esp_err_t` no
`FW_DETAIL`), e o SDK não reverte por conta própria. Quem decide é o bootloader no próximo reinício: se voltar à imagem
anterior, ela conta `revertida` (18); se ficar na nova, ela se confirma de novo naquele boot.

Uma imagem que o próprio app já confirmou (o estado `VALID`, pelo `esp_ota_mark_app_valid_cancel_rollback` do app, por
exemplo com a sua própria checagem de saúde) conta como aplicada (1.3.0). No boot, ela não entra na espera da
confirmação. Durante a espera, nem o prazo sem conexão nem um `is_healthy` falso a voltam, e a volta do SDK nunca
desfaz uma imagem `VALID`. Quem confirma por conta própria fica com a decisão: o SDK só a registra (o piso sobe e sai
`FW_STATUS aplicada`).

## O piso de segurança

O piso é a maior `security_version` que a placa já confirmou. Uma release abaixo dele é recusada com `rebaixamento`
(8), e a nuvem nem a oferece. Ele sobe só na confirmação, nunca volta dentro do mesmo produto, e o reset de fábrica o
mantém: o reset troca o dono, não o firmware.

Desde o 1.19.0, o piso fica ligado às chaves do produto. Na confirmação, a placa grava, junto do piso, as chaves do
firmware que confirmou. Se ela for gravada por cabo com o firmware de **outro produto** (nenhuma daquelas chaves no
`CONFIG_DEVUI_OTA_KEY_*`), o piso volta a 0 no boot, e a release de piso 0 do produto novo chega. Uma placa que subiu o
piso com um SDK anterior ao 1.19.0 não tem esse registro, e nada nela diz de qual produto é o piso. Desde o 1.25.0:

- se o firmware novo chega por OTA, o piso fica, e a placa ganha o registro quando a atualização se confirma;
- se o firmware chega por cabo, o piso volta a 0 no boot, seja o firmware do mesmo produto ou de outro. É o caso da
  placa reaproveitada noutro produto: grave nela, por cabo, um firmware com o SDK 1.25.0 ou mais novo, e a release de
  piso 0 chega. A nuvem continua recusando release abaixo do piso do produto.

Com um firmware anterior ao 1.25.0, essa placa mantém o piso: publique a release com `--security-version` igual ou
acima do piso que ela anuncia (o portal mostra o piso na saúde do dispositivo), ou atualize o SDK do firmware.

## A placa que não recebe a oferta

A nuvem só oferece uma release à placa que pode recebê-la. Quando não oferece, a placa fica como pendente na
implantação, e a nuvem guarda o motivo. Ele aparece no portal, na lista de placas da implantação, e no
`devui firmware status <implantação>`, uma linha por placa; no JSON, é o campo `not_offered` da placa (`reason` e, no
piso, `device_floor` e `release_floor`). O motivo aparece depois que a placa conecta com a implantação aberta, e some
quando a oferta sai.

| `reason` | O que quer dizer | O que fazer |
|---|---|---|
| `floor` | o piso de segurança da placa está acima do da release | publique com `--security-version` igual ou acima do piso da placa; se o piso veio de outro produto, regrave a placa por cabo com um firmware de SDK 1.25.0 ou mais novo ([O piso de segurança](#o-piso-de-segurança)) |
| `key` | a chave que assinou a release não está no firmware da placa | grave por cabo um firmware com a chave pública do produto ([A chave pública de firmware](#a-chave-pública-de-firmware)) |
| `ota_off` | o firmware da placa não ligou o OTA | grave por cabo um firmware com o `devui_ota` ligado ([Ligar o OTA](#ligar-o-ota)) |
| `no_mode` | a placa não anuncia nenhum modo de download | o mesmo: um firmware com o `devui_ota` ligado |
| `channel_off` | a placa só baixa pelo canal, e esse modo está desligado na nuvem | nada na placa: ela recebe quando o modo voltar |
| `space_unknown` | a placa não informou o espaço livre para a imagem | atualize o SDK do firmware dela por cabo |
| `attachments` | a release tem anexos, e a placa não os grava ou só baixa pelo canal | publique sem anexos para essa placa, ou use um firmware que os grave ([Anexos da release](#anexos-da-release)) |

A placa sem espaço para a imagem tem um estado próprio, `no_space`, e a que não está conectada segue pendente sem
motivo.

## Recusas e falhas de uma placa

Uma placa que recebeu a oferta pode recusá-la ou falhar no meio. O portal mostra as duas coisas na linha da placa, e o
`devui firmware status <implantação>` escreve uma linha por placa.

**A recusa** vem no último status da placa (`last_status`, com `state` 2 e o `reason`). Nos motivos 1, 2 e 9 a nuvem
oferece de novo, e a placa aparece como `deferred`; nos outros a recusa é final (`refused`).

| `reason` | O que quer dizer |
|---|---|
| 1 | ocupado: outra atualização em andamento na placa |
| 2 | pendente: a placa ainda confirma a versão anterior |
| 3 | um modo de download que a placa não usa |
| 4 | a chave da release não está no firmware da placa |
| 5 | a release está abaixo do piso de segurança da placa |
| 6 | sem espaço para a imagem |
| 7 | a release está suspensa na placa, depois de 3 falhas seguidas |
| 8 | o app da placa recusou |
| 9 | o app da placa adiou |

**A falha** fica guardada à parte, no campo `last_failure` da placa: o `error`, o `progress` em que o download parou
(quando se sabe) e a hora. Ela continua lá depois que a placa recebe a oferta de novo e volta a baixar; a falha
seguinte a substitui. O `failures` conta quantas foram.

| `error` | O que quer dizer |
|---|---|
| 1 | rede |
| 2 | resposta HTTP inesperada (o status vai no `detail`) |
| 3 | prazo: 30 s sem receber dados |
| 4 a 12 | o firmware não passou numa conferência da placa: cabeçalho, chave, assinatura, chip, piso, oferta, tamanho, imagem ou hash |
| 13 | erro ao gravar na flash (o código da plataforma vai no `detail`) |
| 14 | falta de memória |
| 15 | um pedaço fora da janela, no modo canal |
| 16 | o download foi interrompido por um reinício |
| 17 | revertida: a versão nova não ficou saudável dentro do prazo |
| 18 | revertida: a placa reiniciou antes de confirmar |

## A revisão do chip

Há chips cujas revisões não rodam o binário uma da outra: a P4 v3.x não roda a imagem da v0.x e da v1.x, e o próprio
IDF 5.5 avisa no `Kconfig.hw_support`. A imagem guarda no cabeçalho a faixa de revisões que aceita (o
`CONFIG_ESP_REV_MIN_FULL` e o `CONFIG_ESP_REV_MAX_FULL` do build). Desde a 1.4.0, o SDK compara essa faixa com a
revisão da placa antes de gravar o primeiro byte. Uma imagem de outra faixa falha na hora com `FW_STATUS falhou`, erro
7 (`chip`), e a revisão da placa vai no `FW_DETAIL`. Ela não chega a ser baixada inteira, como acontecia antes, quando
o `esp_ota_end` só a recusava no fim. A nuvem já evita isso: num produto com placas das duas famílias, a release leva
uma imagem por faixa (as variantes, [`firmware publish` com dois `.bin`](cli.md#devui-firmware)), e cada placa recebe
a da revisão que manda no `HELLO`. A conferência da placa é a segunda linha de defesa.

## O freio

A placa guarda na NVS a release que está tentando (a marca `ota_em_curso`) e quantas vezes seguidas ela falhou. Três
falhas seguidas da mesma release, **seja qual for a falha** (rede, HTTP, prazo sem bytes novos, URL vencida,
memória, a imagem, a assinatura, um reinício no meio), ou uma única reversão (a imagem nova voltou à anterior),
suspendem aquela release na placa: ela passa a recusá-la (`FW_STATUS` com o motivo "suspensa"), e o portal mostra por
quê. Um sucesso zera a contagem. A suspensão vale só para aquela release: uma release nova é oferecida normalmente.
Recusar ou adiar uma oferta (o `on_offer`, a chave errada, o piso) não é falha e não conta; nem uma oferta que chega
enquanto a task do download anterior ainda fecha a conexão TLS: ela recebe `recusou` com o motivo "ocupado", que a nuvem
oferece de novo.

Por que contar até as falhas de rede: uma release que nunca termina de baixar numa placa (uma rede que cai sempre no
mesmo ponto, uma imagem grande demais para o tempo da URL) prenderia a placa num laço de downloads; depois de três, ela
para de tentar e a frota mostra quem ficou para trás.

## Pausas no modo canal

No modo canal (o ESP8266, e o ESP32 com `channel` ou `channel_only`), os bytes chegam pela própria conexão do SDK. Num
Wi-Fi que perde pacotes em rajada, a nuvem retransmite com intervalos cada vez maiores, e o download pode ficar parado
com a conexão de pé. Desde o SDK 1.23.0, se nenhum byte novo chega em **30 s**, o SDK fecha a conexão, e a seguinte
retoma o download de onde parou. Nada do que já chegou se perde, e a pausa não conta no [freio](#o-freio). Antes da
1.23.0, a primeira pausa de 30 s já fazia o download falhar (`falhou`, erro 3, `prazo`), e ele recomeçava do zero.

Se vierem **3 fechamentos seguidos sem nenhum byte entre eles**, a pausa seguinte faz o download falhar com o erro 3,
que conta no freio. Um byte novo zera essa contagem: uma rede lenta que ainda anda nunca falha por pausa. Com os 30 s,
o download desiste depois de uns 2 minutos sem receber nada, somando as reconexões.

O prazo é do app: `CONFIG_DEVUI_OTA_STALL_S` no `menuconfig` (de 10 a 300 s), ou o `stall_ms` das opções, que vence
quando não é 0 (no Rust, só o `CONFIG_DEVUI_OTA_STALL_S`; no ESP8266, só o `stall_ms`). Aumente-o para uma rede que para por muito tempo e volta, como um Wi-Fi no limite do alcance. Acima de
60 s, a nuvem pode passar a vaga da placa na fila de downloads pelo canal a outra placa enquanto ela espera; a placa
volta a disputar uma vaga quando reconecta.

## O pacote de CAs

O download confere o certificado do armazenamento (Cloudflare R2, `<conta>.r2.cloudflarestorage.com`) com o pacote de
CAs do ESP-IDF (`esp_crt_bundle`), **completo** por padrão: o `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL`
do IDF, ~63 KB de flash a mais. Completo, porque a Cloudflare troca a CA dos certificados dela quando quer (hoje usa
Google Trust Services, Let's Encrypt, SSL.com e Sectigo), e uma placa que deixa de reconhecer a CA do armazenamento não
baixa mais nada, nem a atualização que consertaria isso.

O que foi conferido em 14/11/2026, com uma conexão TLS de verdade ao R2 (`openssl s_client`) e a verificação da cadeia
recebida pelo mbedTLS do ESP-IDF 5.5.5 compilado no PC:

- o R2 tem dois certificados e escolhe pelo que o cliente oferece. Com suítes ECDSA (as do SDK), manda a cadeia ECDSA:
  `r2.cloudflarestorage.com` (P-256) ← `WE1` (P-256) ← `GTS Root R4` (P-384), em TLS 1.2
  `ECDHE-ECDSA-CHACHA20-POLY1305`. Só com `ECDHE-RSA`, manda a cadeia RSA (`WR1` ← `GTS Root R1`);
- **não precisa de `ECDHE_RSA`**: o corte do mbedTLS dos exemplos (`CONFIG_MBEDTLS_KEY_EXCHANGE_ECDHE_RSA=n`) negocia
  com o R2;
- **precisa da P-384**: o `WE1` é assinado pela `GTS Root R4` com ECDSA P-384/SHA-384. Com a P-384 desligada (o corte
  dos exemplos sem OTA), o mbedTLS não lê a chave da raiz e a cadeia não confere (`The certificate is not correctly
  signed by the trusted CA`); com ela, confere. Por isso o `devui_ota` não compila sem
  `CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED`, e o `examples/ota` mantém a P-384 (o resto do corte é o dos outros
  exemplos).

O mínimo, como opção: `CONFIG_DEVUI_OTA_CA_MINIMAL=y` (menuconfig > devui_ota) troca o pacote do IDF pelas raízes ECDSA
das CAs da Cloudflare (`GTS Root R3` e `R4`, `ISRG Root X2`, `SSL.com Root Certification Authority ECC`,
`SSL.com TLS ECC Root CA 2022`, `USERTrust ECC Certification Authority` e
`Sectigo Public Server Authentication Root E46`, em `ports/esp-idf/devui_ota/ca/minimal.pem`, copiadas do pacote do
IDF). Economiza ~63 KB de flash (medido abaixo). Só aparece com `ECDHE_RSA` e TLS 1.3 desligados, para que o
armazenamento sempre mande a cadeia ECDSA. O risco é o de cima: se a Cloudflare passar a usar uma CA fora da lista, as
placas com o mínimo param de atualizar para sempre. Use só quando a flash não couber.

| `examples/ota` (IDF 5.5.5, `-Os` do SDK) | ESP32 | ESP32-C3 | ESP32-S3 |
|---|---|---|---|
| Pacote completo (o padrão) | 1.076.480 B | 1.157.264 B | 1.081.104 B |
| Mínimo (`CONFIG_DEVUI_OTA_CA_MINIMAL`) | 1.012.512 B | 1.092.944 B | 1.017.040 B |

## Cuidados no app: o cache durante a escrita

Gravar a flash desliga o cache da flash enquanto dura cada escrita e cada apagamento. Nesse intervalo, só roda o que
está na IRAM: uma interrupção que não é IRAM-safe fica parada até a escrita terminar (a tela pisca, o áudio engasga, um
byte da UART se perde), e uma marcada como IRAM que toca código ou dados da flash derruba a placa
(`Cache disabled but cached memory region accessed`). Durante um OTA isso se repete o download inteiro, várias vezes
por segundo. No ThingFace isso é do app do fabricante, e cada driver tem a sua opção:

- **Tela:** uma tela DSI só ficou estável com `CONFIG_LCD_DSI_ISR_CACHE_SAFE`; para o barramento RGB,
  `CONFIG_LCD_RGB_ISR_IRAM_SAFE`, e o LVGL com os buffers em RAM interna.
- **Áudio:** o I2S pede o `CONFIG_I2S_ISR_IRAM_SAFE` para o I2S não engasgar.
- **Outros:** `CONFIG_GPTIMER_ISR_CACHE_SAFE`, `CONFIG_UART_ISR_IN_IRAM`, `CONFIG_GPIO_CTRL_FUNC_IN_IRAM`, e
  `IRAM_ATTR` (com os dados em DRAM) em toda ISR própria que precisa rodar durante o download.

O SDK já cede o núcleo a cada 32 KB gravados, para o watchdog e as outras tasks (o apagamento em bloco segura o
núcleo por segundos, e o watchdog derruba a placa). Também conte com a
memória: durante o download há duas sessões TLS abertas (a do SDK e a do download); medimos 113 KB de heap mínimo no
C3 com as duas.

## Bootloader sem rollback

O rollback mora no bootloader, e **o OTA nunca atualiza o bootloader**: o que a placa recebeu na primeira gravação por
cabo é o que ela tem para sempre. Uma placa gravada sem `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` não volta sozinha de uma
imagem que trava no boot; nenhuma atualização remota resolve isso, só regravar o bootloader por cabo. Por isso todos os
exemplos do SDK com a tabela de dois slots já vêm com ele ligado (o custo é só no bootloader, nada no app), e
`tests/test_examples.py` reprova o exemplo que o desligar.

A placa diz no `HELLO` se tem rollback (`FW_CAPS`): o portal mostra "sem rollback" na frota e pede uma segunda
confirmação antes de disparar uma implantação nela. Uma placa cujo bootloader foi compilado com a opção mas que mesmo
assim sobe uma imagem nova como `NEW` (um bootloader antigo gravado por baixo) também passa a ser "sem rollback".

## Gravar por cabo depois de um OTA

Depois de um OTA, a placa roda do `ota_1` (ou do `ota_0`), e o `otadata` guarda essa escolha. O `idf.py flash`
completo grava o `otadata` em branco junto com o app (a placa volta ao `ota_0`), mas o `idf.py app-flash`, ou um
`esptool write_flash` só do app, grava o app novo no `ota_0` e não mexe no `otadata`: se a placa estava no `ota_1`, ela
continua subindo a imagem do OTA, e parece que a gravação não pegou. Na dúvida, apague o `otadata` junto:

```
idf.py -p COMxx erase-otadata flash
```

(ou `python -m esptool --chip esp32 -p COMxx erase_region 0xe000 0x2000` na tabela do SDK). A identidade da placa não
muda: a chave fica na partição `devui`. A placa diz no `HELLO` a partição que está rodando, e o SDK reconhece pela
identidade da imagem (o SHA-256 dela) que a placa não roda mais a release do OTA e deixa de anunciá-la. Não grave por
cabo enquanto uma imagem nova espera a confirmação: o SDK toma a troca por uma reversão e suspende aquela release na
placa.

## Gravação pelo cabo

Desde a 1.9.0, o portal grava o firmware de uma release pelo cabo USB, no navegador (Chrome ou Edge num computador):
o cliente regrava a própria placa quando ela não atualiza ou travou, e a fábrica grava as placas novas. Para isso a
release precisa do **pacote de gravação**: o bootloader, a tabela de partições, o `otadata` inicial e os offsets de
cada parte, tirados do mesmo build do app. Nada dele vai pelo OTA; a nuvem o assina com a chave de firmware do produto
e o portal confere a assinatura e o SHA-256 de cada parte antes de gravar.

Mande o pacote junto da publicação, com a pasta do build do ESP-IDF (a que tem o `flasher_args.json`), uma por `.bin`:

```
devui firmware publish build/led.bin --chip esp32s3 --flash-pack build
```

ou depois, numa release já publicada (também numa já implantada):

```
devui firmware flash-pack --release 7 --build build
devui firmware flash-pack --release 7 --variant 1 --build build-p4-v3
```

No Arduino e no PlatformIO, que não geram o `flasher_args.json`, passe as partes uma a uma; o app vai sem arquivo
(os bytes são os da release):

```
devui firmware flash-pack --release 7 --part bootloader:0x0:sketch.ino.bootloader.bin \
    --part table:0x8000:sketch.ino.partitions.bin --part otadata:0xe000:boot_app0.bin --part app:0x10000
```

No ESP8266, só `--part app:0x0`. O portal também aceita o pacote: na aba Firmware do produto, "Pacote de gravação",
com a pasta do build.

**O que a placa precisa:**

- **A identidade na serial.** A 1.9.0 escreve no boot a linha `devui: identity <device_id> pk=<pública>`. O portal a
  lê antes de regravar, para conferir que a placa ligada é a do cliente, e depois de a fábrica gravar, para o
  pré-registro com o QR da etiqueta. Sem ela (um firmware de antes da 1.9.0), o portal lê a identidade da partição
  `devui` da flash; e, se não der, grava com um aviso. Desde a 1.28.0 a linha termina em ` product=<marca>` (os 8
  primeiros bytes do SHA-256 do `project_key`, em hexa).
  A linha é um INFO da tag `devui`: um app que abaixa o log (`CONFIG_LOG_DEFAULT_LEVEL_WARN`, ou
  `esp_log_level_set("devui", ESP_LOG_WARN)`) não a mostra, e o pré-registro da fábrica fica sem ela; deixe a tag
  `devui` em INFO. No Arduino ela sai sempre.
- **A tabela do pacote igual à da placa.** Com a mesma tabela, a recuperação grava sem apagar a flash: a `devui`
  (identidade e dono) e a `nvs` (Wi-Fi) ficam. Com outra tabela, o portal pergunta, apaga a flash inteira e a placa
  volta nova: outra identidade, sem dono, pareamento de novo.
- **Sem criptografia da flash nem secure boot.** O portal recusa a placa que tem um dos dois; ele nunca queima eFuse.

Não regrave pelo cabo enquanto uma imagem nova espera a confirmação do OTA (veja a seção anterior): o `otadata` em
branco faz a placa subir do `ota_0`, e o SDK toma a troca por uma reversão.

## A prova do veneno

O controle positivo do rollback é uma imagem que trava de propósito: o "veneno" que acompanha o SDK, nas
ferramentas de teste do OTA, um app que imprime `VENENO|<alvo>|...` e chama `abort()` logo no boot. Antes de liberar o OTA de um produto, publique-o como release numa placa de teste com o firmware do
produto, e confira que:

1. a placa baixa, confere e reinicia na imagem nova;
2. o veneno cai em panic, o bootloader volta à imagem anterior no boot seguinte;
3. a placa volta à nuvem com a versão de antes, manda `FW_STATUS revertida` e suspende aquela release (o portal mostra
   a reversão).

Se a placa ficar em laço de panic, o bootloader dela não tem rollback
([Bootloader sem rollback](#bootloader-sem-rollback)): regrave por cabo com o bootloader certo antes de liberar o OTA
para a frota.

## Anexos da release

Desde a 1.7.0, uma release pode levar até 4 **anexos**: binários que a placa grava em partições de dados, fora do slot
do app, antes da imagem dele. O caso que motivou é a imagem de um coprocessador (o ESP32-C6 ao lado de uma P4): ela
deixa de ir dentro da imagem do app, não ocupa o teto de 6 MB nem os dois slots, e uma release que não muda o
coprocessador não o baixa de novo. O SDK não interpreta o conteúdo do anexo: grava, confere e diz ao app qual é o da
imagem que roda. **Quem grava o coprocessador é o app.**

As garantias:

- **Preso à release.** O cabeçalho de cada anexo é assinado pela mesma chave de firmware da release e leva o número
  dela. A placa nunca junta o anexo de uma release com o app de outra.
- **Os anexos primeiro, o app por último.** A imagem do app só é promovida depois que todos os anexos estão gravados e
  conferidos (o SHA-256 relido da flash e a assinatura de novo). Uma falha em qualquer um é a falha da release, com o
  nome do anexo no `TEXT` do `FW_STATUS`; os já gravados ficam, e a próxima tentativa os aproveita.
- **O que não mudou não se baixa.** Se a placa já tem numa partição a imagem com o mesmo SHA-256, ela baixa só o
  cabeçalho assinado (172 B), confere a assinatura e a release e segue.
- **A reversão.** Com duas partições por anexo, o SDK nunca grava por cima da que guarda o anexo da release confirmada:
  se a imagem nova reverter, a anterior encontra o anexo dela.

### Ligar

No `sdkconfig` (só o ESP-IDF, e só o modo URL; o ESP8266 não recebe anexos):

```
CONFIG_DEVUI_OTA_ATTACHMENTS=y
```

E na tabela de partições, para cada anexo, `<nome>_0` e `<nome>_1` (ou só `<nome>`, sem a cópia da reversão), do tipo
`data` e do subtipo `undefined` (0x06) ou de um de 0x40 a 0x7F (o SDK nunca grava numa partição do sistema, como a
`nvs` ou a `otadata`), com espaço para a imagem mais 4 KB (o último setor guarda o cabeçalho):

```
# Name,   Type, SubType, Offset,  Size
c6_0,     data, 0x40,    ,        0x170000
c6_1,     data, 0x40,    ,        0x170000
```

A opção custa 4 KB de RAM (as URLs da oferta). Com ela, o `HELLO` anuncia o bit `ATTACH`, e a nuvem só oferece uma
release com anexos a quem o anuncia. A placa sem a partição de um anexo, ou com uma pequena demais, recusa a oferta
com o motivo `espaco`. **Para migrar um produto**, publique primeiro uma release sem anexos com o SDK 1.7.0 (e a
imagem do coprocessador ainda embutida); depois, as com anexos.

### Publicar

O anexo entra na release depois da imagem do app, antes da primeira implantação dela:

```
devui firmware publish build/app.bin --chip esp32p4 --attach c6:1.2.0:c6/build/c6.bin
devui firmware publish --attach-to 7 --attach c6:1.2.1:c6/build/c6.bin
```

O nome tem de 1 a 12 caracteres de `[a-z0-9_]`, começando por letra (é o nome das partições); a versão, de 1 a 32 B.
O portal mostra os anexos de cada release.

### Usar no app

Depois de a imagem nova se confirmar (a 1.7.x dizia "antes de confirmar": um coprocessador que reinicia a P4, como o
`activate` do ESP-Hosted, cortaria a confirmação e reverteria a imagem nova):

```c
devui_ota_attachment_t a;
if (devui_ota_attachment("c6", &a) == ESP_OK && !c6_roda(a.sha256)) {
    c6_gravar(a.partition, a.size);   /* do app: o SDK não grava o coprocessador */
}
```

O `devui_ota_attachment` dá o anexo da **imagem que roda**: o da release recém-promovida enquanto ela espera a
confirmação, e o da confirmada depois. Depois de uma reversão, a imagem anterior recebe o dela, e o app grava o
coprocessador de volta. `ESP_ERR_NOT_FOUND` quer dizer que não há anexo para esta imagem (a gravada por cabo, ou uma
release sem ele): o app segue com o que tem, como a imagem embutida. No Rust, `devui_ota::attachment("c6")`.

Com uma partição só por anexo, a release seguinte grava por cima dela: enquanto o app grava o coprocessador a partir da
partição, adie as ofertas no `on_offer` (`DEVUI_OTA_DEFER`).

### O anexo entregue ao app (1.8.0)

Quando não há espaço na flash do chip principal (a P4 com a tabela cheia), o anexo pode ir **direto ao app**, à
medida que chega, sem partição nenhuma: o app passa os bytes ao coprocessador, que grava no slot livre da flash dele.
O app registra os ganchos `ax_*` no `devui_ota_options_t.hooks` (a opção `CONFIG_DEVUI_OTA_ATTACHMENTS` continua
necessária, pelas URLs):

```c
static uint32_t c6_capacidade(void *ctx, const char *nome) {
    return strcmp(nome, "c6") == 0 ? 0x1C0000 : 0;      /* o slot do C6; 0: não é do app */
}
static bool c6_tem(void *ctx, const devui_ota_ax_info_t *a) {
    return c6_slot_tem(a->sha256);                       /* o C6 já guarda essa imagem (pronta ou rodando) */
}
static int32_t c6_comeca(void *ctx, const devui_ota_ax_info_t *a) {
    return esp_hosted_cp_ota_begin();                    /* sempre do offset 0 */
}
static int32_t c6_escreve(void *ctx, uint32_t offset, const uint8_t *d, size_t n) {
    for (size_t i = 0; i < n; i += 1400) {               /* um quadro do RPC por write */
        esp_err_t r = esp_hosted_cp_ota_write(d + i, n - i < 1400 ? n - i : 1400);
        if (r != ESP_OK) return r;
    }
    return 0;
}
static int32_t c6_fecha(void *ctx, bool ok) {
    return ok ? esp_hosted_cp_ota_end() : 0;              /* NÃO ative aqui: só depois da confirmação */
}

devui_ota_options_t o = {0};
o.hooks.ax_capacity = c6_capacidade;
o.hooks.ax_have = c6_tem;
o.hooks.ax_begin = c6_comeca;
o.hooks.ax_write = c6_escreve;
o.hooks.ax_end = c6_fecha;
ESP_ERROR_CHECK(devui_ota_begin(&o));
```

O contrato:

- **O SDK confere antes e depois.** O `ax_begin` só vem depois de o cabeçalho assinado ser conferido (a chave, a
  release, o nome, o tamanho e o SHA-256 da oferta); o `ax_end(true)`, só depois de o SHA-256 dos bytes entregues bater
  com o cabeçalho e de a assinatura ser conferida de novo. Nada é relido: o que o app guardou é dele conferir (o `end`
  do ESP-Hosted valida a imagem do C6).
- **Sempre do começo.** Os `ax_write` vêm em ordem, com o `offset` dos bytes já entregues (nunca um buraco nem uma
  repetição). Uma tentativa cortada no meio (a rede, o hash, outra falha) tem um `ax_end(false)`, e a próxima começa
  de novo no `ax_begin`, do offset 0. Todo `ax_begin` que respondeu 0 tem exatamente um `ax_end`, menos quando a
  placa reinicia no meio: aí nenhum `ax_end` vem, e o `ax_begin` seguinte pode achar a sessão anterior do destino ainda
  aberta (descarte-a e comece de novo).
- **Destino lento.** O `ax_write` pode bloquear (a gravação no C6 por RPC, enquanto o próprio C6 traz o download): o
  SDK espera o quanto ele levar, sem prazo próprio, então limite-o no app (o RPC do ESP-Hosted desiste sozinho). Os 30 s
  sem nenhum byte do HTTP só contam quando a leitura recomeça. A nuvem dá a cada URL o tempo dos artefatos anteriores a
  8 KiB/s, além da base: uma vazão abaixo disso pode vencer a URL do app (`http` 403) e falhar a release. Medido em 22/11 numa P4 v3.2 com o
  C6 no ESP-Hosted 3.0.6 (a imagem de 1,4 MB da LAN, pedaços de 1.400 B): 42 a 110 KiB/s passando ao C6, contra 89 a
  232 KiB/s só baixando; o `begin` do 3.0.6 leva ~1,8 s (apaga o slot inteiro).
- **O "já tenho".** Com o `ax_have` dizendo que o destino já guarda aquele SHA-256 (o da imagem como foi publicada, o
  arquivo inteiro), a placa baixa só o cabeçalho assinado e segue.
- **Erros.** Uma resposta diferente de 0 de `ax_begin`, `ax_write` ou `ax_end(true)` falha a release (`flash`, o código
  no `FW_DETAIL`, o nome do anexo no `TEXT`).
- **Nomes misturados.** Um nome a que o `ax_capacity` responde 0 vai para a partição dele, como na 1.7.0.

**Quando ativar o coprocessador.** Só depois de a imagem nova se confirmar (`esp_ota_mark_app_valid_cancel_rollback`, no
Rust `devui_ota::mark_valid`, ou a confirmação do SDK). O `activate` do ESP-Hosted reinicia a P4; antes da confirmação,
esse reinício reverteria a imagem nova. O registro diz o que fazer:

```c
devui_ota_ax_info_t a;
if (devui_ota_state() != DEVUI_OTA_CONFIRMING &&               /* já confirmada */
    devui_ota_attachment_info("c6", false, &a) == ESP_OK && !c6_roda(a.sha256)) {
    c6_ativa(a.sha256);   /* a imagem que os ax_* já gravaram no slot livre do C6 */
}
```

**O reinício depois de ativar** (provado em placa em 22/11): depois do `activate`, o C6 reinicia, o transporte
cai, e o ESP-Hosted derruba a P4 com um `abort()`. O resultado é um reset anômalo e um coredump da `sdio_write`. Em
vez de esperar por isso, reinicie a P4 de propósito (`esp_restart`, com o motivo guardado na NVS) assim que o C6 aceitar
ativar ou voltar ao slot anterior.

Provado em placa em 22/11: a P4 v3.2 com o C6, nas releases 6 e 7 do produto.
- O anexo `c6` (1.108.208 B) foi direto ao slot livre do C6 durante o download, e o C6 só foi ativado depois da
  confirmação.
- Na release seguinte, o `ax_have` respondeu que o C6 já tinha a imagem, e só o cabeçalho desceu.

- `devui_ota_attachment_info(nome, false, &a)`: o anexo da imagem que roda (o da promovida enquanto ela espera a
  confirmação, e o da confirmada depois). Uma release que não trouxe esse anexo mantém o anterior (com a release mais
  antiga): a imagem continua esperando aquele coprocessador. Estar no registro quer dizer que o `ax_end(true)` do app
  respondeu 0, ou que o `ax_have` disse que o destino já tinha a imagem.
- `devui_ota_attachment_info(nome, true, &a)`: o da release confirmada antes da imagem que roda, o caminho de volta se
  o coprocessador novo não servir (nenhum, quando aquela imagem foi gravada por cabo).
- `ESP_ERR_NOT_FOUND`: a imagem gravada por cabo, sem release, ou nenhum anexo com esse nome.

No Rust, o destino é um `devui_ota::Destination`, entregue por `devui_ota::begin_with`, e o registro vem de
`devui_ota::attachment_info("c6", false)`.

**A recuperação do coprocessador é do app e do firmware dele.** Com o ESP-Hosted como vem, o "pronto" do `end` fica na
RAM do C6 (um reset o apaga, e a P4 o reinicia a cada boot), não há reversão automática nem como voltar ao slot anterior
pela P4. Um produto que grava o C6 assim precisa, no firmware do C6: guardar na NVS dele que o slot livre tem uma imagem
pronta (o `activate` passa a valer depois de um reset); uma reversão no app do C6 (a imagem nova provisória, que volta
sozinha ao slot anterior se a P4 não a confirmar em alguns boots), porque o bootloader do C6 de campo não muda por
atualização remota e a reversão do bootloader só valeria regravando-o por cabo; e um comando para voltar ao slot
anterior. **A primeira troca** (de um C6 de fábrica, sem isso, para o firmware do produto) não passa pelo anexo: vai
embutida no app uma última vez, gravada e ativada num ciclo só, depois da confirmação.

## Rust (`devui-ota`)

Desde a 1.6.0, o OTA tem um crate Rust próprio, `bindings/rust/devui-ota`, ao lado do binding `devui`, na mesma camada
fina: `Result` no lugar dos códigos e closures no lugar dos ganchos C. Ele é um crate, e não uma feature do `devui`,
porque o `esp-idf-sys` lê os componentes extras sem olhar features. Numa feature, o componente `devui_ota` entraria em
todo app Rust, e o build de quem não tem a P-384 e o pacote de CAs deixaria de compilar. O app liga o OTA dependendo do
crate **diretamente** (o `esp-idf-sys` só lê os componentes extras do crate raiz e das dependências diretas dele):

```toml
[dependencies]
devui = { path = "<sdk>/bindings/rust/devui" }
devui-ota = { path = "<sdk>/bindings/rust/devui-ota" }
```

O `sdkconfig.defaults` é o do C: a P-384 ligada, o pacote de CAs, o rollback do bootloader e a tabela com dois slots
([Ligar o OTA](#ligar-o-ota)). Depois do `EspDefaultNvsPartition::take()` e antes do `devui::start`:

```rust
use devui_ota::{Decision, Hooks, Options, Ready};

static KEYS: [[u8; 32]; 1] = [/* a "Chave pública (hex)" do portal, em bytes */];

devui_ota::begin(
    &Options { keys: Some(&KEYS), ..Default::default() },
    Hooks {
        on_offer: Some(Box::new(|o| if mais_nova(o.version()) { Decision::Accept } else { Decision::Refuse })),
        on_ready: Some(Box::new(|_| if ocupada() { Ready::RestartLater } else { Ready::RestartNow })),
        is_healthy: None, // None: o padrão do SDK (aceita, reinicia sozinho, saudável)
    },
)?;
```

**Os ganchos rodam na task do SDK**, como os callbacks do `devui`: curtos e sem bloquear. Leia o que o app guarda (um
atômico "o carro está andando") em vez de perguntar a outra task. A `Decision` é `Accept`, `Defer { retry_after_ms }`
(a nuvem oferece de novo depois, sem limite de vezes) ou `Refuse`; o `Ready` é `RestartNow` ou `RestartLater`, e aí o
app chama `devui_ota::restart_now()` quando puder. A `Offer` traz `release`, `version()`, `security_version`, `size`,
`sha256` e `key_id`, e a placa só aceita a imagem cujo cabeçalho assinado tem esses mesmos valores, conferidos antes do
primeiro byte gravado: decidir pela oferta é decidir por dado assinado. Para "nunca uma versão anterior", recuse no
`on_offer`; o piso de `security_version` o SDK já guarda sozinho.

O `devui_ota::progress()` dá a fase, os bytes e a porcentagem para a tela, de qualquer task. O `devui_ota::mark_valid()`
é a confirmação pelo próprio app (`esp_ota_mark_app_valid_cancel_rollback`), para o aparelho que pode ficar sem nuvem
depois de uma atualização e não deve voltar à imagem anterior no prazo sem `HELLO_ACK`: a imagem `VALID` conta como
aplicada ([A confirmação e o prazo](#a-confirmação-e-o-prazo)). Os campos `confirm_ms` e `confirm_deadline_ms` das
`Options` são os do C. O exemplo [`examples/rust`](../examples/rust/README.md) usa tudo isso com o `DEVUI_OTA_KEY`.

## Arduino-ESP32

A biblioteca Arduino leva o mesmo `devui_ota`, compilado dentro do core 3.3 (que traz o ESP-IDF 5.5): o download por
HTTPS, a gravação do slot inativo, a releitura, a confirmação e o rollback são os de cima. A chave vem em hex, como o
portal a mostra, e o OTA liga antes do `DevUI.begin`:

```cpp
#include <DevUI.h>
#include <DevUIOta.h>

devui_ota_hooks_t ganchos = {};        // on_offer, on_ready e is_healthy, os três opcionais
ganchos.is_healthy = saudavel;
DevUIOta.begin("<a Chave pública (hex) do portal>", &ganchos);
DevUI.begin(cfg);                      // cfg.fw_version: a versão que a release leva
```

**Com um [esquema](esquema.md),** a ordem é a mesma: o `DevUIOta.begin` vem antes do `thing.begin`, que leva a versão no fim. Em C, no ESP-IDF, o `devui_ota_begin`
vem antes do `casa_begin`, e a versão é o `PROJECT_VER` do projeto.

```cpp
DevUIOta.begin("<a Chave pública (hex) do portal>");
thing.begin("pk_...", "1.1.0");        // a versão que a release leva
```

`DevUIOta.begin` recusa com `ESP_ERR_INVALID_ARG` (e diz na serial) o texto que não é uma chave: menos ou mais de 64
caracteres hex, só zeros, uma chave repetida no anel. O anel inteiro (até 4, depois de uma rotação) vai em
`DevUIOta.begin(chaves, n, &opcoes)`. `DevUIOta.restartNow()` e `DevUIOta.state()` são o `devui_ota_restart_now()` e o
`devui_ota_state()`; `DevUIOta.progress()` é o `devui_ota_progress()` e `DevUIOta.percent()`, só a porcentagem
(1.2.0). O exemplo é o [`arduino/examples/Ota`](../arduino/examples/Ota/README.md).

O que muda em relação ao ESP-IDF:

- **A tabela de partições é a do SDK**, o `partitions.csv` que o pacote põe na pasta de cada exemplo (no PlatformIO,
  `board_build.partitions` com o `extras/partitions.csv` do pacote): dois slots de app. Com a tabela padrão do core
  também há dois slots, mas sem a partição `devui` da chave ([Arduino](arduino.md)).
- **O bootloader do core 3.3 já tem rollback** (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` nas bibliotecas pré-compiladas
  do core): toda placa gravada pelo core 3.x volta sozinha de uma imagem que morre antes de se confirmar.
- **O core confirmaria a imagem nova sozinho.** O `initArduino` do core chama `esp_ota_mark_app_valid_cancel_rollback()`
  no boot, antes do `setup()`, a menos que o app sobrescreva a função fraca `verifyRollbackLater()`. A biblioteca a
  sobrescreve: devolve `true` enquanto uma imagem que o OTA do SDK promoveu espera a confirmação do SDK (o registro
  `devui.fw_pend` na NVS do SDK), e `false` em qualquer outro caso, para que uma imagem que chegou por outro caminho
  (o `Update` do próprio app, o ArduinoOTA) continue confirmada pelo core como antes. Sem essa sobrescrita a checagem
  de saúde não decidiria nada: o veneno que cai depois do boot nunca voltaria. Um sketch que tenha o seu próprio
  `verifyRollbackLater()` não liga (definição repetida): tire o dele.
- **Toda imagem nova mantém o `DevUIOta.begin`.** Quem confirma a imagem nova é o OTA do SDK, e é o `DevUIOta.begin`
  que o liga. Uma release sem ele não se confirma do jeito certo: compilada pela Arduino IDE, ninguém a confirma e ela
  volta à anterior no reinício seguinte; compilada pelo PlatformIO, o core a confirma no boot, sem a checagem de saúde,
  e a placa fica sem OTA (a próxima release só por cabo).
- **A curva P-384 e o pacote de CAs completo vêm nas bibliotecas do core** (`CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED` e
  `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL`), e a receita do [ESP32 sem PSRAM](esp32-sem-psram.md) não os
  desliga. Um `custom_sdkconfig` que os desligue deixa o build com um aviso e o `DevUIOta.begin` recusando com
  `ESP_ERR_NOT_SUPPORTED`: sem eles o firmware não baixa. O pacote mínimo de CAs (`CONFIG_DEVUI_OTA_CA_MINIMAL`) não
  existe no Arduino.
- **O prazo da confirmação** é o mesmo, 10 minutos; outro vai por `-DCONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S=900` no build,
  ou no `confirm_deadline_ms` das opções.
- **A pausa do modo canal** também é a mesma, 30 s ([Pausas no modo canal](#pausas-no-modo-canal)); outra vai por
  `-DCONFIG_DEVUI_OTA_STALL_S=60` no build, ou no `stall_ms` das opções.
- **A versão** que a frota mostra é a do sketch, o `cfg.fw_version`. A imagem do Arduino IDE (e do `arduino-cli`) traz
  no `esp_app_desc_t` a versão das bibliotecas do core (no 3.3.12, `6671d0b`), a mesma em todo sketch: a release pede o
  `--version`. A do pioarduino com `custom_sdkconfig` (a receita do ESP32 sem PSRAM) traz a do projeto, `1` por padrão,
  e a release só aceita essa: `--version 1`, ou a versão do projeto no `custom_sdkconfig`
  (`CONFIG_APP_PROJECT_VER_FROM_CONFIG=y` e `CONFIG_APP_PROJECT_VER`).
- **Duas sessões TLS durante o download.** No core 3.3.12 o SDK online custa ~82 KB de heap, dos quais ~41 KB são os
  buffers fixos de uma sessão TLS (entrada e saída de 16 KB), e a sessão do download pede outros tantos. Medido numa
  imagem de 1,2 MB, heap de 8 bits (o S3 em rede local, o ESP32 na produção):
  - S3 sem PSRAM, core como vem: ~70 a 75 KB a menos que online; o mínimo de 92 a 97 KB;
  - **ESP32 clássico sem PSRAM, core como vem: ~78 KB livres online e o mínimo de 15,6 a 18,3 KB no download.** Passa,
    mas sem margem para o app;
  - o mesmo ESP32 com a receita do [ESP32 sem PSRAM](esp32-sem-psram.md): ~131 KB livres online e o mínimo de 69 KB.

  No ESP32 clássico sem PSRAM, use a receita (buffers dinâmicos): ela vale também para a sessão do download. No
  ESP-IDF, com buffers dinâmicos, o mínimo foi de 172 KB no ESP32 e de 87 a 113 KB no C3.
- **Só o canal, para um app que não deixa heap para a segunda sessão** (0.5.0). O download pelo URL custa ~62 KB
  mesmo com a receita (131 → 69 KB). Um app que já usa boa parte desse heap (tela, LVGL, outro cliente HTTPS) fica
  sem memória no meio do download (`alloc(...) failed` no mbedTLS, e a atualização falha com `rede`). Com
  `channel_only = true` nas opções, a placa deixa de anunciar o modo URL no `HELLO` e a nuvem oferece pelo **modo
  canal**, como no ESP8266: os bytes chegam pela própria conexão do SDK (`FW_WANT`/`FW_CHUNK`, a janela do `window`,
  4.032 B por padrão) e nenhuma sessão TLS a mais se abre. O resto é o mesmo do modo URL: o cabeçalho conferido antes
  do primeiro byte, o slot inativo, a releitura com o SHA-256 e a assinatura, a confirmação e o rollback. O download
  fica mais lento que pelo URL, porque cada pedaço espera o crédito. Medido em 18/11 pela produção, num ESP32 clássico
  sem PSRAM com a receita e um app com tela (LVGL), uma imagem de 1,65 MB pela janela padrão: ~62 KB livres online, o
  mínimo de 14,3 KB durante o download e 237 s do aceite à imagem pronta (~7,1 KB/s, Wi-Fi doméstico); confirmada 60 s
  depois de voltar online. Na mesma placa, pelo URL, o mínimo chegou a 7,4 KB e o download falhou por memória.

  ```cpp
  devui_ota_options_t opt = {};
  opt.channel_only = true;
  const char *anel[] = {"d75a98...511a"};
  DevUIOta.begin(anel, 1, &opt);
  ```

  No ESP-IDF é o mesmo campo, em `devui_ota_begin`. Os campos novos das opções valem zero por padrão: quem não liga
  o `channel_only` continua com o modo URL.

O que o OTA acrescenta ao exemplo, medido no build do core 3.3.12 (o mesmo sketch com e sem as chamadas do
`DevUIOta`): +126 KB de flash no ESP32 e +130 KB no C3 (quase tudo o cliente HTTP e o pacote de CAs, 69 KB; no
ESP-IDF, de +133 a +141 KB), e 1,6 KB de RAM estática.

## ESP8266

O ESP8266 recebe o firmware **pela própria conexão do SDK**: não há memória para uma segunda sessão TLS que
confira o servidor. A nuvem manda o artefato em pedaços de até 1.008 B (`FW_CHUNK`), que a placa pede com `FW_WANT`
(o offset e o crédito, quatro pedaços por vez por padrão; o `window` das opções muda), e o `Updater` do core 3.1.2 grava a
imagem no espaço livre abaixo do sistema de arquivos. No reinício seguinte, o `eboot` do core a copia para o começo da
flash, por cima da antiga. A API é a mesma do ESP32 (`DevUIOta.begin` com a chave em hex), e o exemplo também.

**O que fica igual:** a assinatura Ed25519 do cabeçalho é conferida antes do primeiro byte gravado (o mesmo Monocypher
do ESP32, na pilha de 7 KB do porte, não nos 4 KB do `loop()`; 140 ms a 160 MHz, 280 ms a 80 MHz); o SHA-256 da imagem
é conferido em fluxo e de novo **relendo a cópia gravada** (com o byte 2, o modo da flash que o `Updater` reescreve,
devolvido ao da imagem), junto com a assinatura outra vez, **antes do `Update.end()`**. Sem o `end` o `eboot` não copia
nada: uma assinatura errada, uma cópia que não confere ou uma queda antes do fim deixam a placa como estava. O piso
contra rebaixamento (`security_version`) mora no setor do SDK na flash (0x3FA000), o da chave da placa, fora do alcance
do `Updater`, do sistema de arquivos e da EEPROM do app; o reset de fábrica o mantém, e ele fica ligado às chaves
do produto como no ESP32 ([O piso de segurança](#o-piso-de-segurança)). O freio é o mesmo (três falhas
seguidas, qualquer falha, suspendem a release na placa).

**O que se perde:**

| | ESP32 | ESP8266 |
|---|---|---|
| Imagem nova que cai | volta sozinha à anterior | **não volta**: depois da cópia a anterior não existe mais; só o cabo conserta |
| Confirmação | reconectou, 60 s, `is_healthy` | `aplicada` no primeiro `HELLO_ACK` da imagem nova; o `is_healthy` **nunca é chamado** |
| Queda de energia antes do `end` | segue na imagem que tinha | igual |
| Queda de energia depois do `end`, antes do reinício | a imagem nova sobe | o comando do `eboot` (na memória do RTC) se perde: a placa segue na anterior, e a nuvem recebe `falhou` (`interrompido`) |
| Queda de energia durante a cópia do `eboot` | não se aplica | **pode exigir o cabo**: a cópia leva ~6,3 s (470 KB) e o `eboot` não a retoma; o que fica no começo da flash é uma mistura das duas imagens. Em 3 de 4 cortes medidos a placa entrou em laço de reinícios e só voltou por cabo; no outro a mistura rodou (as duas imagens diferiam em 6 bytes), a placa avisou `falhou` (`interrompido`) e a próxima oferta a consertou. A identidade (o setor do SDK) sobreviveu aos quatro |
| O `HELLO` | `FW_CAPS` com URL e rollback | `FW_CAPS` com o canal e **sem rollback**; o portal marca "ESP8266: sem volta automática" |

Por isso, no ESP8266:

- **a imagem nova tem de manter o SDK de pé e o `DevUIOta.begin`**: é o SDK que traz o próximo OTA. Uma release que
  não conecta à nuvem, ou que não liga o OTA, só sai por cabo;
- **a implantação para a frota exige uma placa-piloto**: a mesma release aplicada e confirmada antes numa
  placa escolhida pelo fabricante;
- **o layout de flash precisa de espaço livre**: o `eagle.flash.4m1m.ld` (o padrão do PlatformIO para o `nodemcuv2` e o
  `esp12e`) ou o `4m2m` (o padrão da Arduino IDE). No `4m3m` (e no `2m1m`) o sistema de arquivos começa onde a área do
  sketch termina, a placa anuncia `FW_SPACE` 0 e recusa toda oferta com o motivo `espaco`.

Cuidados:

- **Depois de gravar por cabo, aperte o reset** (ou desligue e ligue): a placa que sai do esptool ainda está no modo de
  gravação, e o `Updater` recusa (`UPDATE_ERROR_BOOTSTRAP`).
- O `Update.begin` do core desliga o modo de economia do Wi-Fi (`wifi_set_sleep_type(NONE_SLEEP_T)`), e ele fica assim.
- Não use o `Update` do core no app durante um OTA do SDK: um só escreve no espaço livre (o SDK recusa a oferta com
  outro em andamento, e o seu `Update.begin` recusa se o SDK estiver gravando).
- A placa reconhece a imagem que roda pelo SHA-256 do sketch na flash: no boot de uma placa que já fez um OTA isso
  leva, para 400 KB, 0,45 s a 160 MHz e 0,84 s a 80 MHz (a releitura, medida).
- O estado do OTA ocupa ~190 B do setor do SDK por OTA; uma placa com dono compacta o setor uma vez a cada vinte OTAs,
  mais ou menos, e um corte de energia exatamente nessa compactação custa a identidade (o risco de sempre do setor
  único, [ESP8266](esp8266.md)).

O que o OTA acrescenta, medido no build do core 3.1.2 (o mesmo sketch com e sem as chamadas do `DevUIOta`, layout
4m1m): +47 KB de flash e 4,7 KB de RAM estática. Até o SDK 1.32.2 eram 1,6 KB de RAM a mais: as duas tabelas que
conferem a assinatura agora ficam na flash. Durante o download, o `Updater` toma mais 4 KB do heap (o buffer de um setor). Um sketch sem o OTA
não leva nada disso.

A janela do canal (o `window` das opções, em bytes) é de quatro pedaços (4.032 B) desde a 0.4.0. Medido em 16/11 pela
produção, num ESP-12F a 160 MHz, uma imagem de 473 KB: com 1 pedaço, 99 s do aceite à imagem pronta (~4,7 KB/s) e
12.256 B de heap no ponto mais baixo; com 2, 73 s e 11.360 B; com 4, 57 s (~8,3 KB/s) e 11.088 B. Um sketch com
pouco heap de sobra volta a um pedaço com `window = 1008`.

Com o SDK 1.13.0, que deixa mais heap livre com a conexão aberta ([ESP8266](esp8266.md#memória)), medido em 27/11 pela
produção num app de verdade (um termostato com servidor web, mDNS, WiFiManager e o OTA, com a fila e o quadro de envio
em 768 B), a 160 MHz, uma imagem de 611 KB com a janela de quatro pedaços: 75 s do aceite à imagem conferida
(~8,1 KB/s). O heap livre era de 17,2 KB com a conexão aberta e, no ponto mais baixo do download, de 9,7 KB; o maior
intervalo entre duas voltas do `loop()` ficou entre 72 e 92 ms.

## As chaves offline

Sem OTA, o endpoint e as raízes de confiança do firmware só mudam por uma ordem assinada pelas chaves offline da
plataforma. Com o OTA ligado, a nuvem assina o firmware, e um firmware novo pode trazer
outro endpoint e outras raízes sem essa ordem. Isso foi aceito e registrado: o OTA é opcional por produto, e
quem não o liga mantém a garantia das chaves offline. O portal avisa na primeira release do produto, e a declaração de
conformidade do produto diz qual dos dois ele é.

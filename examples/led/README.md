# Exemplo do LED (F0)

A página de `web/` vai embutida no firmware; o botão acende o LED pelo estado absoluto (`{"led":true}`), e cada aba
recebe o estado de volta. É o exemplo dos aceites da F0 (T4.4, T4.7).

## O LED da placa

O LED muda por chip (menuconfig, "devui LED example"; `main/led.c`):

| Chip | Placa | LED | Padrão |
|---|---|---|---|
| ESP32 | ESP32-DevKitC e clones | simples, nível alto acende | GPIO 2 (a DevKitC original não tem LED de usuário) |
| ESP32-S3 | ESP32-S3-DevKitC-1 | RGB endereçável (WS2812) | GPIO 48 (placa v1.0); a v1.1 usa o GPIO 38: `sdkconfig.led38` |
| ESP32-C3 | ESP32-C3-DevKitM-1 | RGB endereçável (WS2812) | GPIO 8 |
| ESP32-C6 | ESP32-C6-DevKitC-1 | RGB endereçável (WS2812) | GPIO 8 |
| ESP32-P4 | Guition JC-ESP32P4-M3 (a de teste) | nenhum | sem LED: o estado só no log e na página |

O RGB vai pelo componente `espressif/led_strip` (versão fixada em `main/idf_component.yml`) sobre o RMT, aceso em
branco com o brilho `EXAMPLE_LED_RGB_LEVEL` (40 de 255). O tipo (`EXAMPLE_LED_PLAIN`, `EXAMPLE_LED_RGB` ou
`EXAMPLE_LED_NONE`) e o pino (`EXAMPLE_LED_GPIO`) ficam no menuconfig. No boot, a placa loga o tipo e o pino
(`led: LED: ...`) e pisca o LED 3 vezes, para conferir com os olhos.

A P4 sai sem LED (`EXAMPLE_LED_NONE`) porque nenhum LED de usuário da placa da Guition foi conferido (o
o catálogo interno das placas não registra um), e acender um GPIO qualquer da P4 pode mexer no que estiver ligado a ele (o
SDIO do C6 usa os GPIOs 14 a 19, e o reset do C6, o 54). O firmware loga `led: LED: nenhum (o estado só no log)`, e cada clique aparece na linha
`led: LED aceso pela página` e na página. Se a placa tiver um LED, escolha o tipo e o pino no menuconfig.

## Compilar

O exemplo é um build de release, o perfil de confiança padrão do SDK (`CONFIG_DEVUI_TRUST_RELEASE`): sem nada, ele
vai ao serviço (`gw-v1.thingface.com:443`) com as raízes e as chaves de ordens de produção que vêm no SDK, e o
`devui_start` recusa outro gateway ou outras raízes. O Wi-Fi vem pelo Improv (abaixo) ou, para teste, de
`EXAMPLE_WIFI_SSID` e `EXAMPLE_WIFI_PASSWORD` no `sdkconfig.local` (fora do git):

- **Qual rede** (`main/wifi.c`, decisão em `main/wifi_policy.c`): com SSID no menuconfig, a dele, regravada na NVS a
  cada boot (o menuconfig ganha do Improv); sem SSID, a que o driver do Wi-Fi guardou na NVS, que é a do Improv, e o
  boot loga `wifi: rede gravada (Improv): <rede>`; sem nenhuma, o rádio liga (a chave precisa dele) e loga
  `wifi: sem rede: nem no menuconfig, nem gravada; mande uma pelo Improv`. Até 15/10, o menuconfig vazio apagava no
  boot a rede do Improv.
- **Queda:** a cada desconexão, ou tentativa que falha, o exemplo loga `wifi: sem rede (motivo N): nova tentativa em
  T ms` e tenta de novo depois de uma espera sorteada na metade de cima de um teto que dobra de 1 s a 30 s; o IP zera a
  conta. Medido no S3 em 15/10: `drop_wifi=1` derrubou o Wi-Fi, e a placa voltou à nuvem em 4,4 s; numa rede que não
  existe, as esperas foram 0,9, 1,4, 3,2, 4,2, 10,2, 27,5, 21,1 e 22,9 s. `tests/test_wifi_policy.c` confere a
  escolha e as esperas no PC.

```
idf.py -B build/esp32 -D IDF_TARGET=esp32 -D SDKCONFIG=build/esp32/sdkconfig build
```

Uma pasta de build por alvo e por variante. Para uma variante, passe a lista em `SDKCONFIG_DEFAULTS`, com o arquivo
dela no fim (por exemplo `-D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local;sdkconfig.test"`), numa pasta de
build nova; o ESP-IDF para quando um arquivo da lista não existe.

**O build de desenvolvimento do serviço** (`sdkconfig.dev`, `CONFIG_DEVUI_TRUST_DEV`) é para quem trabalha no SDK ou no
serviço, nunca para um produto. Com ele a placa vai ao `gw.thingface.com:443` (`CONFIG_DEVUI_DEV_HOST`, `_PORT`) com as
raízes e as chaves de ordens de staging do SDK, ou ao gateway do `sdkconfig.local` (`EXAMPLE_GATEWAY_HOST`,
`EXAMPLE_GATEWAY_PORT`; vazio, o do build) com as raízes do `main/ca.pem` (também fora do git; vazio, as do build):

```
idf.py -B build/esp32-dev -D IDF_TARGET=esp32 -D SDKCONFIG=build/esp32-dev/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.dev;sdkconfig.local" build
```

O que não existe num build de release traz o perfil de desenvolvimento junto: os ganchos de teste (`sdkconfig.test`) e
o eFuse virtual (`sdkconfig.factory`). Num build de release, um `sdkconfig.local` com gateway ou um `main/ca.pem` com
conteúdo faz o `devui_start` recusar (`build de release: só gw-v1.thingface.com:443 e as raízes de produção`).

**Lock dos componentes, um por alvo:** o component manager grava o alvo dentro do lock, então um `dependencies.lock`
único mudava a cada build de outro chip. O `CMakeLists.txt` usa `dependencies.lock.<alvo>`; o git guarda os cinco
(ESP32, C3, S3 e C6 diferem só na linha `target`; o da P4 tem também o ESP-Hosted, abaixo), para nenhum alvo pegar
um componente novo sem aviso: o porte pede o `esp_websocket_client` numa faixa (`~1.8.0`).

**CI:** a verificação (com o IDF v5.5.5) compila os cinco alvos (`esp32`, `esp32c3`, `esp32s3`, `esp32c6` e
`esp32p4`) com `tools/ci_idf_led.sh <alvo> [test]`, o mesmo comando que roda num `docker run` local na imagem
`espressif/idf:v5.5.5`. Sem o
`sdkconfig.local` e o `main/ca.pem`, o script escreve um Wi-Fi fictício e uma CA descartável; confere a versão do IDF,
os ganchos de teste (ausentes no firmware normal, presentes nos dois arquivos da variante `test`, que o S3 compila) e
que o build não mude um lock que o git guarda.

## Tabela de partições e bundle de 512 KB (F2 T3.2)

O exemplo usa a tabela de partições do SDK, `ports/esp-idf/devui/partitions.csv` (no `sdkconfig.defaults`, pelo
caminho relativo a esta pasta): dois slots OTA de 1,875 MB num flash de 4 MB e a NVS `devui` da chave. O bundle vai
no `.rodata` do app, então o slot tem de caber o app e a UI. Com `-D DEVUI_LED_WEB=<pasta>`, o exemplo embute outra
UI. Medido em 15/10 (IDF 5.5.5, `-Og`, firmware normal, Docker `espressif/idf:v5.5.5`), com a UI do exemplo e com uma
de 524.224 B no contêiner (a página mais 523.250 B que não comprimem, 64 B abaixo do teto de 512 KiB da nuvem):

| Alvo | app com a UI do exemplo | app com a UI de 512 KB | sobra no slot (1.966.080 B) |
|---|---|---|---|
| ESP32 | 930.544 B | 1.454.016 B | 512.064 B |
| C3 | 1.022.816 B | 1.546.288 B | 419.792 B |
| S3 | 954.128 B | 1.477.600 B | 488.480 B |
| C6 | 1.084.208 B | 1.607.664 B | 358.416 B |
| P4 | 944.496 B | 1.467.968 B | 498.112 B |

A tabela pede flash de 4 MB ou mais (`CONFIG_ESPTOOLPY_FLASHSIZE_4MB`). Num módulo de 2 MB o IDF para no boot (a
partida confere o flash detectado contra o do cabeçalho: `Detected size(2048k) smaller than the size in the binary
image header(4096k). Probe failed.`, `components/spi_flash/esp_flash_spi_init.c` do IDF 5.5.5); aí, ou um módulo de
4 MB, ou a tabela padrão com uma UI pequena.

O empacotador avisa quando o contêiner passa da sobra que este exemplo deixa no app de 1 MB da tabela padrão do IDF no
alvo do build (o `devui_add_bundle` passa o `IDF_TARGET`; sem alvo, ou com um chip não medido, vale a menor sobra
entre os alvos em que o exemplo cabe, a do S3 desde 11/11; um nome que não é `IDF_TARGET`, como `ESP32-S3`, é recusado) e cita
esta tabela (decisão de 15/10, DP29 da F2). Medida em 16/10 depois da DP45 (c) (abaixo, "Tamanho": o tratador das
ordens da F2 T10.3, o `-Os` no componente `devui` e o mbedTLS só com o que o SDK usa; IDF 5.5.5, o projeto em `-Og`,
`tools/ci_idf_led.sh`, com o Wi-Fi fictício e a CA descartável de 619 B que ele escreve; as raízes do build somam
~2 KB), o 1.048.576 B menos o `devui_led.bin`, medido de novo em 18/10 pelo trem de junção do `f2/esp8266` (o "tente de novo" do
núcleo, decisão 6, cresceu o exemplo de ~0,3 a 1 KB por alvo) e de novo em 26/10 pela rodada do `f3/api-disp-sdk`
sobre o `main` de `604f96d` (a auditoria, o BUNDLE_SIG, o token de provisionamento, a identidade de fábrica e a sessão
de API da F3 o cresceram de 5,6 a 6,3 KB por alvo desde 18/10) e de novo em 27/10 pela rodada do `f3/b18-e4-sdk`
sobre o `main` de `085925a` (o fechamento de sessão, a ligação entre dispositivos e a troca para ThingFace, mais 4,4 a
4,8 KB por alvo) e de novo em 11/11 pela rodada do `c3/tabela` sobre o `main` de `05460ad` (o modo local da P77, o
banco simples da P82, as preferências da conta da P83 e o REFUSAL 4 da P84, mais 26.960 a 27.968 B por alvo desde 27/10
e 18.432 B no C6) e de novo em 14/12 no SDK 1.17.0, o primeiro com o exemplo em build de release (as raízes e as
chaves de produção no lugar das de staging; mais 4.416 a 7.840 B por alvo desde 11/11): ESP32 79.136 B, S3 54.512 B,
P4 66.176 B; no C3 e no C6 o exemplo não cabe (faltam 14.464 B no C3 e 66.384 B no C6), e o aviso sai com qualquer UI nesses dois alvos: neles, a tabela de 2 MB do SDK
(`ports/esp-idf/devui/partitions/single-app-2mb.csv`, um slot de 1.949.696 B, sem OTA) ou a de 4 MB, que o exemplo já
usa em todos os alvos (o C3 passou a esse caminho por decisão de 11/11, como o C6). O `tools/ci_idf_led.sh` confere a cada build com essas entradas (com um
`sdkconfig.local` ou um `main/ca.pem` locais, o tamanho é outro e ele não confere), pelo `tools/check_app_room.py`,
que a sobra não ficou menor que a do empacotador (`DEFAULT_TABLE_ROOM` em `tools/devui_pack.py`, a medida menos
uma folga de 4.096 B: o aviso sai um pouco antes, e o exemplo pode crescer até a folga); se crescer mais, o build
reprova até alguém medir de novo e baixar o número.
O exemplo do Rust usa uma cópia dela (`examples/rust/partitions.csv`); `tests/test_partitions.py` confere que as duas
são iguais e que este exemplo aponta para a do SDK.

## Tamanho (F2 DP45)

Medido em 16/10 numa VM Linux (IDF 5.5.5, `tools/ci_idf_led.sh` com as entradas fictícias, o firmware normal; o
`devui_led.bin` e, por parte, o `flash_total` do `esp_idf_size --files`, o que vai para a imagem: `.text`, `.rodata`,
`.data` e IRAM). Antes: o `main` de `78e0b54` com o tratador das ordens (`f2/ordens-sdk`, T10.3); depois: o mesmo com
o `-Os` no componente `devui` (`ports/esp-idf/devui/CMakeLists.txt`, qualquer que seja o nível do projeto, que segue em
`-Og`) e o mbedTLS só com o que o SDK usa (o bloco `CONFIG_MBEDTLS_*` do `sdkconfig.defaults`, o mesmo em todos os
exemplos, conferido pelo `tests/test_examples.py`: cliente TLS 1.2, ECDHE-ECDSA, as curvas P-256 e X25519, sem RSA,
servidor, renegociação, CCM, CRL, CSR nem escritor de PEM). O gateway (rustls, TLS 1.3 e 1.2) e a cadeia dele (folha,
intermediária e as raízes de staging A e B, todas ECDSA P-256 com SHA-256) negociam com ele ECDHE-ECDSA-AES256-GCM-SHA384
em TLS 1.2: provado no S3 contra `gw.thingface.com:443` em 16/10, com o controle sem ECDHE-ECDSA recusado
(`NoCipherSuitesInCommon`). O gancho de teste `ota=URL` (T7.10) passa pelo mesmo mbedTLS: o servidor do OTA precisa de
uma cadeia ECDSA P-256 sob o `main/ca.pem` (a CA de teste do `thingface-server-cs/tools/test-ca.sh` é); um servidor RSA
não fecha o TLS.

| Alvo | `devui_led.bin` antes | depois | sobra no app de 1 MB antes | depois |
|---|---|---|---|---|
| ESP32 | 949.088 B | 920.432 B | 99.488 B | 128.144 B |
| C3 | 1.043.360 B | 1.011.104 B | 5.216 B | 37.472 B |
| S3 | 972.832 B | 945.184 B | 75.744 B | 103.392 B |
| P4 | 966.208 B | 933.904 B | 82.368 B | 114.672 B |
| C6 | 1.104.752 B | 1.072.496 B | −56.176 B | −23.920 B |

Por parte, no C6 (as outras seguem o mesmo desenho): o tratador das ordens (`devui_order.c`, `devui_trust.c`) 6.754 →
5.876 B; o resto do SDK 37.281 → 30.949 B; o mbedTLS 149.013 → 126.336 B; o resto (Wi-Fi 419.984 B, lwIP 121.611 B,
`esp_websocket_client` e `esp-tls` 31.309 B, o resto do IDF) não mudou. Um passo de cada vez no C6: o `-Os` no
componente tira 7.200 B, o mbedTLS 25.056 B.

Medidos e não aplicados, porque mudam o diagnóstico ou o código do firmware inteiro e pedem prova na placa (no C6,
somados sobre o "depois"): o Log V2 do IDF (`CONFIG_LOG_VERSION_2`) −15.424 B; as asserções sem texto
(`CONFIG_COMPILER_OPTIMIZATION_ASSERTIONS_SILENT`, o pânico sem arquivo, linha e expressão) −63.248 B; o projeto
inteiro em `-Os` (`CONFIG_COMPILER_OPTIMIZATION_SIZE`, o `sdkconfig.os`) −94.016 B. Com os três o C6 cabe no app de
1 MB (899.808 B). Os textos de erro do mbedTLS (`CONFIG_MBEDTLS_ERROR_STRINGS=n`) não mudam nada: o exemplo não os
liga.

## ESP32-P4

A P4 não tem rádio: o Wi-Fi vem do ESP32-C6 da placa pelo ESP-Hosted (SDIO, slot 1), e o `esp_wifi_remote` faz das
chamadas `esp_wifi_*` de sempre (`main/wifi.c`) chamadas ao C6. Os dois componentes entram só nesse alvo, com as
versões fixadas em `main/idf_component.yml` (`esp_hosted` 3.0.7, `esp_wifi_remote` 1.6.2); o C6 precisa rodar o
ESP-Hosted da mesma versão (T0.12).

```
idf.py -B build/esp32p4 -D IDF_TARGET=esp32p4 -D SDKCONFIG=build/esp32p4/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local" build
```

O IDF lê `sdkconfig.defaults.esp32p4` sozinho, logo depois do `sdkconfig.defaults`, quando o alvo é a P4: a revisão
(< 3), a PSRAM hex, o C6 pelo SDIO no slot 1, os buffers de DMA do SDIO na PSRAM (sem isso o boot morre em
`sdio_mempool_create`), o reset do C6 a cada boot com 800 ms para assentar e uma nova tentativa se ele não subir, o
caminho do Wi-Fi e do lwIP e as tasks do ESP-Hosted na DRAM (na PSRAM corromperam o heap) e a janela TCP de 11.520 B,
que cabe na fila de recepção do SDIO.

- **Chave:** sem rádio próprio, a chave nasce do ADC (`bootloader_random_enable()`), e o app pausa as leituras dele
  pelo `adc_hold`. O exemplo não lê o ADC e passa um `adc_hold` que só loga; a chave `no_adc_hold=1` o tira (abaixo).
  A guarda de entropia vale só para a chave e o código de pareamento: o jitter das reconexões usa o RNG comum e varia
  mesmo sem `adc_hold` (decisão de 14/10).
- **Heap:** com `heap=1`, a P4 loga uma segunda linha, `medida: dma_livre=... dma_min=... dma_maior_bloco=...
  psram_livre=... pilha_sdk=... pilha_ws=...`. O `MALLOC_CAP_INTERNAL` da P4 soma a TCM e a LP-SRAM, mas só a DRAM
  faz DMA (o SDIO do C6, o lwIP); e uma pilha criada tarde pode cair na LP-SRAM (`0x501...`), por isso os endereços. Os
  16 KB do controle da T7.1 saem da DRAM com DMA.
- **Componentes de outro alvo:** o build de outro chip apaga o ESP-Hosted e os seus de `managed_components/`, e o
  próximo build da P4 os baixa de novo, pelo lock. Ao passar da P4 para outro chip, ou de volta, rode um build só
  até o fim da configuração: dois ao mesmo tempo apagam os mesmos componentes e falham (`PermissionError` no
  `rmtree`). Entre o ESP32 e o S3, que usam os mesmos componentes, os builds podem ir juntos.

## Pareamento (F1 T2.6)

No limbo (sem dono), o exemplo pede um código ao ficar online (`devui_pair_begin`). O SDK põe o código na serial logo
que a nuvem confirma que o tem (o `CODE_ACK`), na linha de contrato `devui: pair code` ([Quickstart, a linha do
código](../../docs/quickstart.md#a-linha-do-código-na-serial)), e o exemplo põe a URL quando a nuvem já mandou a base de
pareamento (`PAIR_BASE_URL`, guardada na NVS do SDK):

```
I (5321) led: ou abra https://app.thingface.com/parear?c=K7Q2M9XD
I (7330) devui: pair code K7Q2-M9XD ttl=598
```

O SDK renova o código 10 s antes dos 10 min e o reenvia nas reconexões; com dono, o `devui_pair_begin` recusa
(`DEVUI_ERR_HAS_OWNER`) e nada sai. Pareada, a placa loga `pareada: a placa tem dono` depois da reconexão que a nuvem
pede. O pedido de botão do portal sai como `pareamento pelo botão`; o exemplo não lê botão nenhum da placa (no firmware de
teste, `devui-test-press N` aperta).

O botão só alcança dispositivos no limbo com o mesmo IPv4 público do navegador e o mesmo `project_key` (§8.2 do
escopo): dê ao exemplo a chave pública do produto em `EXAMPLE_PROJECT_KEY` (menuconfig, "devui LED example"; vazio, o
padrão, deixa a placa sem chave, e ela pareia só pelo código). Desvinculada pela nuvem, a placa fecha com 4410 e
reconecta com o backoff normal (2 a 4 s depois de uma conexão saudável, §10 e §11 da spec, decisão de 15/10): volta ao
limbo com a mesma chave, loga `sem dono` e mostra um código novo, pronta para parear de novo.

## Improv Serial (F1 T2.17)

A serial do console fala Improv Serial (improv-wifi.com/serial; `main/improv.c`, ligado por padrão em
`EXAMPLE_IMPROV`): o ESP Web Tools ou a CLI `tools/improv_cli.py` mandam o Wi-Fi, e a placa devolve como URL de
redirecionamento a base de pareamento que a nuvem mandou no `HELLO_ACK` (`PAIR_BASE_URL`, guardada pelo SDK na NVS)
mais o código, a mesma URL do evento `PAIR_CODE`. Nenhum host vem do firmware: sem a base guardada, a lista de URLs
vai vazia. Com dono, também (não há código).

```
python tools/improv_cli.py PORT info                  # nome, versão e chip
python tools/improv_cli.py PORT wifi <SSID> <senha>   # conecta e devolve a URL
python tools/improv_cli.py PORT state                 # já conectada: a URL
```

Logo depois do Wi-Fi, a placa ainda não tem código: o Improv espera até 10 s pelo que o app pede ao ficar online
(`DEVUI_EV_ONLINE`, com a base que a nuvem manda) e só então responde; ainda offline, pede um código na hora, e o app
fica com ele. Até 15/10, o Improv pedia um código offline e o app outro ao ficar online, e o link devolvido morria
segundos depois (ou saía vazio numa placa recém-apagada). Medido no S3 em 15/10, depois de um `erase-flash`: a URL
veio 5 s depois do comando, com o mesmo código da linha do código no log (hoje `devui: pair code`), único.

O portal lê o código pela USB pelas duas fontes, em paralelo: a URL do Improv e a linha `devui: pair code XXXX-XXXX
ttl=NNN` do log, que o SDK põe na serial com ou sem Improv no firmware.

A CLI abre a porta sem reiniciar a placa e mostra o log que passa entre os pacotes. A mesma task lê as linhas dos
controles de teste (abaixo), por isso o firmware de teste exige `EXAMPLE_IMPROV`.

Antes de instalar o driver da USB-Serial/JTAG, o `improv.c` desliga as interrupções que o boot deixa ligadas (o SOF
entre elas) e que o ISR do driver não atende: sem isso, o SOF de 1 ms segurava a interrupção e o ISR levava de 90 a
95% do único núcleo do C3, e o handshake TLS passava dos 10 s do gateway (medido em 15/10). O S3, o C6 e a P4 passam
pelo mesmo caminho do código; neles a carga não foi medida.

## Improv pelo BLE e o código de pareamento (F2 T12.2)

Opcional, só na família ESP32 (o ESP8266 não tem BLE): com `sdkconfig.ble` no fim de `SDKCONFIG_DEFAULTS`, o
exemplo liga o NimBLE e o `main/improv_ble.c` anuncia o Improv pelo BLE (improv-wifi.com/ble, versão 2.1) e uma
característica própria com o código de pareamento. Sem o arquivo, o build não tem NimBLE e nada do BLE entra no
firmware (`EXAMPLE_IMPROV_BLE` depende de `BT_NIMBLE_ENABLED`): medido no ESP32 em 24/10, o firmware com a opção
desligada não tem nenhum símbolo do BLE no ELF (o mesmo `nm` acha 731 no build com BLE) e fica com 120 B a menos de heap
livre que o `b974bb3` (194.228 contra 194.348 B; é o mutex do Wi-Fi e os campos do código, do núcleo comum abaixo).
No ESP32, o IDF lê também o `sdkconfig.ble.esp32`: Wi-Fi, BT e SDK estouram a IRAM em 5.212 B, e as funções do
FreeRTOS vão para o flash, como no exemplo `bleprph_wifi_coex` do próprio IDF.

O Improv Serial e o BLE dividem o mesmo núcleo (o `improv_core.c` do componente `devui_improv` do SDK, desde 25/11/2026; o Improv Serial também é do componente, e o exemplo só lhe passa as linhas dos controles de teste): o Wi-Fi recebido e a URL de redirecionamento,
que é a base de pareamento do `HELLO_ACK` mais o código, a mesma do Improv Serial; sem a base guardada, a lista vai
vazia. A placa anuncia como `BW-LED-XXXX` (os dois últimos bytes do MAC do BT), com o serviço do Improv e os dados de
serviço (`0x4677`: estado, capacidades) no mesmo anúncio. Comandos: `0x01` (Wi-Fi) e `0x03` (informações); as
capacidades dizem só "informações" (`0x02`).

**Quando o BLE fica ligado (decisão 28 de 25/10):** sem dono, sempre; com dono, só na janela depois do boot
(`EXAMPLE_IMPROV_BLE_OWNER_WINDOW_S`, 120 s: ligar a placa é a prova física), e depois desligado de vez até o próximo
boot: o host do NimBLE e o controlador são desligados (`nimble_port_stop`, `nimble_port_deinit`) e a memória do BT volta
ao heap (`esp_bt_mem_release`; depois dele o BT não liga de novo neste boot). O boot loga `improv-ble: BLE desligado até
o próximo boot (...); heap livre A -> B (deinit) -> C B`. Uma placa pareada com o BLE ligado desliga ao ganhar dono, ou
no fim da janela se o pareamento veio dentro dela. Com o dono ainda desconhecido no fim da janela (offline desde o
boot), o exemplo pergunta ao SDK (`devui_pair_begin`, que sabe pela NVS) a cada 5 s. Uma placa desvinculada depois disso
volta a ter o BLE só no boot seguinte (a memória do BT já é heap, veja abaixo); até lá ela pareia pelo código que o SDK
põe no log ou pelo botão do portal, e o `sem dono` vem seguido de `o BLE já desligou neste boot: ...`. Um Wi-Fi dado no
fim da janela ainda recebe a resposta antes de o BLE desligar (o comando que já está na fila também). As decisões ficam
em `ports/esp-idf/devui_improv/improv_proto.c` (`improv_ble_fate`), testadas no PC (`tests/test_improv.c`).

**Autorização (decisão 28 de 25/10):** sem botão. Na janela depois do boot, a placa aceita o Wi-Fi com ou sem dono,
conectada ou não; depois dela, só sem dono (a placa com dono já desligou o BLE), e com o dono desconhecido pergunta ao
SDK como acima (com o SDK parado, recusa: "não autorizado", `0x04`). Até 25/10, uma placa com dono aceitava um Wi-Fi
sempre que estava sem rede, então uma desautenticação do Wi-Fi a abria para qualquer um ao alcance, e logo depois do
boot havia uns segundos antes do IP com o dono desconhecido; a janela fecha os dois. A conferência e a troca de rede
ficam sob a mesma trava do Improv Serial.

**O código de pareamento (decisão de 24/10):** o serviço `a0fe33b6-ef9b-4a9f-87a0-c1fac386fb00`, com a característica
`a0fe33b6-ef9b-4a9f-87a0-c1fac386fb01` (leitura e notificação; UUIDs propostos na T12.2). O valor é o código atual em
ASCII, 8 caracteres sem hífen (`6ZQWZ5J3`), enquanto a placa não tem dono, está online e o código tem tempo; e vazio (0
bytes) com dono, offline, antes de a nuvem ter o código ou depois de ele vencer. O código só sai depois do evento
`DEVUI_EV_PAIR_CODE_ACCEPTED` do SDK (F2, decisão 28 de 25/10), que vem quando a nuvem confirma o código com o
`CODE_ACK` do protocolo (resposta 41 de 25/10; antes, o SDK deduzia o aceite de 2 s sem um 4429, e o exemplo, antes
dele, esperava os mesmos 2 s por conta própria). Com uma nuvem sem o `CODE_ACK` (anterior à P63), que nunca o manda, o
exemplo cai na regra antiga: enquanto nenhum `CODE_ACK` veio neste boot, o código sai 5 s depois de a placa estar
online com ele (a mesma regra da linha `devui: pair code` do SDK, `devui_pair_code_trusted`), na característica e na
URL; depois do primeiro `CODE_ACK`, a nuvem os manda, e um código que ela não confirmou (um que ela não guardou)
não sai. A URL do Improv (pela serial e pelo BLE) também espera o evento quando a placa está online, para o link
valer assim que é aberto; offline, depois de 10 s, sai a URL do código que houver, mesmo sem a confirmação (rede sem
internet, aceito em 25/10), e esse código continua valendo quando a placa conecta (o SDK entrega offline o código
guardado do boot anterior em vez de um novo, que antes cedia o lugar a ele e matava o link). A notificação sai a cada
mudança do valor. O portal a lê por Web Bluetooth (UUIDs e formato aprovados em 25/10).

Sem celular, pelo PC com Bluetooth (`tools/improv_ble.py`, com o `bleak`):

```
python tools/improv_ble.py scan                                   # as placas anunciando Improv
python tools/improv_ble.py wifi <SSID> --senha-de sdkconfig.local --alvo BW-LED-1E46   # conecta e devolve a URL
python tools/improv_ble.py code --alvo BW-LED-1E46                # o código, ou "(nenhum)"
python tools/improv_ble.py info --alvo BW-LED-1E46
```

Provado no S3 em 24/10 (`sdkconfig.test` + `sdkconfig.ble` ainda sem os buffers enxutos do host, contra a produção): depois de apagar a NVS e a `devui`, o
Wi-Fi pelo BLE conectou e a URL veio com a base da nuvem e o mesmo código da linha `devui: pair code`; a característica
devolveu esse código, e vazio antes de a placa ficar online. Controles: com a base apagada da NVS
(`clear_base=1`) e a nuvem fora (`loss=999`), a URL veio vazia, e sem o `clear_base` a mesma conta trouxe a URL com a
base guardada; com dono, a característica veio vazia e o Wi-Fi pelo BLE foi recusado (`não autorizado`). No ESP32,
o mesmo fluxo (Wi-Fi, URL, código) com o `sdkconfig.ble` final, o enxugado abaixo.

**Heap no ESP32 sem PSRAM** (24/10; `sdkconfig.test` com `heap=1`, no limbo e online, sem cliente BLE; a
linha `medida:` aos 57 s, antes dos 16 KB que o controle aloca aos 60 s):

| Firmware | heap livre | mínimo | maior bloco |
|---|---|---|---|
| sem BLE (a base) | 194.228 B | 184.248 B | 110.592 B |
| sem BLE, FreeRTOS no flash (o que o `sdkconfig.ble.esp32` muda além do BLE) | 204.724 B | 194.760 B | 110.592 B |
| com BLE, NimBLE padrão do IDF | 79.892 B | 69.804 B | 69.632 B |
| com BLE, `sdkconfig.ble` (o do exemplo) | 95.112 B | 84.984 B | 81.920 B |

**Depois do desligamento** (decisão 28 de 25/10; 25/10, `sdkconfig.test` + `sdkconfig.ble` com `heap=1
ble_window=30`, com dono, online, a mesma linha `medida:` aos 57 s): o heap livre foi de 94.924 B com o BLE ligado para
163.980 B depois de desligar (+69.056 B; o log do desligamento diz 94.924 -> 160.204 B, antes de a task do Improv pelo
BLE sair). No S3, 112.892 -> 168.764 B no desligamento (+55.872 B), e a placa seguiu reconectando por 150 s sem
erro.

**O que a liberação devolve e o que não volta no ESP32** (decisão 42 de 25/10; 25/10, mesmo firmware e mesma
linha `medida:` aos 57 s; o log do desligamento agora diz as três etapas, `heap livre A -> B (deinit) -> C B`):

| Momento | heap livre (`MALLOC_CAP_INTERNAL`) |
|---|---|
| base: o mesmo firmware sem BLE (`sdkconfig.test` + FreeRTOS no flash, como o `sdkconfig.ble.esp32`) | 204.304 B |
| com o BLE ligado (aos 27 s) | 94.832 B |
| depois do `nimble_port_deinit` (host e controlador) | 131.464 B |
| depois do `esp_bt_mem_release(ESP_BT_MODE_BTDM)` | 160.084 B (163.900 B aos 57 s, com a task do Improv pelo BLE já fora) |
| controle `ble_keep_mem=1`: desligado sem a liberação | 135.180 B aos 57 s |

A liberação devolve ~28,7 KB (o `.bss` e o `.data` do BT, do host e do controlador, e a DRAM que o controlador reserva
para a ROM). Contra a base com o FreeRTOS no flash ficam faltando ~40 KB (contra a base de 194.228 B acima, que tem o
FreeRTOS na IRAM, ~30 KB): é quase tudo código na IRAM, que no ESP32 conta no heap interno (a IRAM livre vira heap de 32
bits) e que o `esp_bt_mem_release` não devolve. Pelo `esp_idf_size` dos dois builds, a IRAM estática sobe 33.548 B com
o BLE: `libbtdm_app.a` (o controlador) 22.709 B, `libbt.a` (o porte do host e o VHCI) 5.063 B, `libcoexist.a` (a
coexistência Wi-Fi/BT, que só entra com o BT) 3.510 B, e o resto em pedaços. No ESP-IDF 5.5.5 o ESP32 não tem como
devolver essa IRAM (a `BT_LE_RELEASE_IRAM_SUPPORTED`, que põe o código do BT numa seção que volta ao heap, existe só no
C2); ela só volta num firmware sem `sdkconfig.ble`.

Depois da liberação, a memória que era do BT é heap: qualquer chamada ao BT leria ou escreveria nela (a tabela de
regiões do controlador está ali). Por isso o `improv_ble_start` recusa um segundo início no mesmo boot (`BLE pedido de
novo neste boot: recusado, ele só volta no próximo boot`), provado com o controle `ble_again=1`: a placa seguiu online,
sem reinício. Sem a recusa (controle de 25/10, só local), o `nimble_port_init` releu a tabela já liberada
(`esp_bt_controller_rom_mem_release already released`), falhou com `ESP_ERR_INVALID_STATE` e deixou a fila do Improv
vazada (~460 B); não quebrou desta vez, mas só porque a região ainda não tinha sido reescrita.

**Abertura do TLS com e sem BLE** (S3, 25/10, produção, `measure=1 loop=1 loop_online_s=15`: o SDK parado e
religado a cada 15 s online, `medida: abertura` de cada conexão; duas sessões de ~4 min, a segunda com um cliente BLE
lendo a cada 10 s na janela): com o BLE ligado (os 120 s da janela), 15 aberturas, mediana 2.937 ms, de 2.697 a
8.982 ms (uma acima de 4,3 s: 8.982 ms, 7.234 ms dela no `tls+upgrade`); depois de desligado, 15 aberturas, mediana
2.850 ms, de 2.662 a 3.257 ms. Os 7 a 28 s da prova de 24/10 não se repetiram nestas condições.

O BLE ligado custa ~99 KB de heap livre contra a base (~110 KB contra o mesmo firmware com o FreeRTOS no flash) e tira
28.672 B do maior bloco. Um cliente conectado não mudou o livre (a leitura com a conexão aberta deu os 16 KB do controle
a menos, e nada mais). O `sdkconfig.ble` poupa 15 KB sobre o padrão: o controlador para uma conexão de periférico que
não varre (`BTDM_CTRL_BLE_MAX_CONN=1`, sem a varredura completa e o filtro de duplicados) e menos buffers no host
(`MSYS_2` 8, ACL 8, eventos 10).

## Firmware de teste: um por chip, controles pela serial

Com `sdkconfig.test` (`CONFIG_DEVUI_TEST_HOOKS=y`), o mesmo firmware serve a todas as provas: o porte lê os ganchos
dele e o exemplo lê os controles da NVS no boot (namespace `devui_test` da partição `nvs`, nunca a partição `devui` da
chave). Para trocar um controle, sem compilar:

```
python tools/teste_serial.py PORT burst=300 no_quota=1      # grava, reinicia e confere a linha do boot
python tools/teste_serial.py PORT no_quota=                 # valor vazio apaga a chave
python tools/teste_serial.py PORT --clear                   # apaga todas
python tools/teste_serial.py PORT fixed_ping=1 --listen 200 --log s3.log   # e segue lendo o log
```

O script manda `devui-test chave=valor ...` pela serial (USB-Serial/JTAG ou UART do console), a placa grava, reinicia
e loga `teste: controles: ...` no boot; o script falha se a linha não vier ou não bater com o que mandou. Cada gancho
do porte em uso sai no log (`devui: gancho de teste: ...`), e o firmware avisa no boot que é só de teste.

| Chave | Efeito | Tarefa |
|---|---|---|
| `no_quota=1` | o porte não aplica a cota do plano: só o 4429 do gateway segura a placa (porte) | F1 T2.2 (controle) |
| `fixed_ping=1` | ping fixo de 30 s, ignorando o `PING_INTERVAL_S` do servidor (porte) | F1 T2.4 (controle) |
| `ignore_net=1` | depois da primeira conexão, ignora os eventos de rede: só o keepalive acha a queda (porte) | T7.9 (controle) |
| `sign_delay=N` | N ms a mais em cada assinatura; a T7.4 usou 100 (porte) | T7.4 (controle) |
| `measure=1` | loga a assinatura, a abertura por etapa e o upload do bundle, como `DEVUI_MEASURE_LOG` (porte) | T7.4, T7.15 |
| `proto10=1` | anuncia o protocolo 1.0 e ignora o `PAIR` como tipo desconhecido, com o registro `unknown frame type 0x40 ignored (P7)` (porte); o pareamento fica recusado | F1 T1.4 (controle) |
| `burst=N`, `burst_size=B` | rajada de N mensagens de B bytes (200) 1 s depois de uma aba abrir, com cada resultado contado | F1 T2.1, T2.2 |
| `drop_wifi=1` | derruba o Wi-Fi 20 s depois de ficar online | T6.2 |
| `switch_ap=1` | passa para outro AP do mesmo SSID 20 s depois de ficar online | T7.9 |
| `change_ip=IP` | troca o IP do DHCP por esse estático (mesma máscara e gateway; confira que está livre) | T7.9 |
| `dns_outage=1` | DNS sem resposta nos primeiros 60 s; o gateway precisa ser um nome | T7.9 |
| `heap=1` | heap e pilha a cada 5 s, e 16 KB alocados de propósito aos 60 s | T7.1, T7.8 |
| `ble_window=N` | com `sdkconfig.ble`: a janela do BLE com dono depois do boot dura N s (até 3.600) em vez dos 120 s do `EXAMPLE_IMPROV_BLE_OWNER_WINDOW_S`; para medir o heap depois do desligamento antes dos 16 KB do `heap=1` | F2 decisão 28 de 25/10 |
| `ble_keep_mem=1` | com `sdkconfig.ble`: o BLE desliga sem o `esp_bt_mem_release` (o controle do que a liberação devolve) | F2 decisão 42 de 25/10 |
| `ble_again=1` | com `sdkconfig.ble`: depois de o BLE desligar, chama `improv_ble_start` de novo, que recusa (o BLE só volta no próximo boot) | F2 decisão 42 de 25/10 |
| `fragment=1` | com `heap=1`: fragmenta o heap de propósito aos 90 s (o maior bloco tem de cair) | T7.2 (controle) |
| `loop=1`, `loop_cycles=N`, `loop_online_s=S` | para e religa o SDK S s (2) depois de cada vez online, N ciclos (100; 0 = sem fim) | T7.4, T7.2 |
| `ota=URL`, `ota_starve=1` | atualiza o app por HTTPS 30 s depois de ficar online; `ota_starve` prende o heap antes (tem de falhar sem derrubar) | T7.10 |
| `keygen_loop=1` | chave nova e os primeiros bytes do RNG a cada boot, 1.000 boots. **Troca o `device_id`** | T7.5 |
| `clear_floor=1` | apaga o piso de relógio ao ligar (a chave fica): ele volta à data do build | T4.2 |
| `clock=1` | põe a hora do sistema em 1970 (abaixo do piso) antes do `devui_start`: o SDK a acerta pela hora do `CHALLENGE` e emite `DEVUI_EV_CLOCK_SET` (`devui: relógio acertado pela hora do servidor` e `led: relógio acertado pela nuvem`); com `clock=4070908800` (válida, acima do piso), nenhum dos dois | decisão de 16/10 (`CLOCK_SET`) |
| `cb_swap=1` | uma task troca o callback de mensagens sem parar (dois callbacks, contexto novo a cada troca, envenenado assim que o `devui_on_message` volta) enquanto a task do SDK o chama; a cada 5 s, `teste: troca concorrente: N trocas, M chamadas, 0 com o par errado, 0 com o contexto morto`. Com o `cb_pump`, sem página | item 13 (c) das decisões de 15/10 |
| `cb_nolock=1` | o grupo dos callbacks sem trava (`devui_sync_t` NULL, item 12a; porte): com `cb_swap=1`, o par errado e o contexto morto têm de aparecer | item 13 (c) (controle) |
| `cb_pump=N` | a task do SDK chama o callback de mensagens N vezes (1 a 100) a cada volta do laço (~50 por segundo), com uma mensagem da sessão 0, pelo caminho da mensagem de uma página; o exemplo a ignora (porte) | item 13 (c, d) |
| `cb_cost=1` | mede as duas seções críticas de cada mensagem (`devui_cb_begin` e `devui_cb_end`, sem a chamada): no `devui_start`, 1.000 seguidas com a trava do porte e sem trava (`medida: as duas seções críticas de uma mensagem, sem chamada: ...`); depois, a média das mensagens a cada 5 s (`medida: seções críticas do callback (com trava): ...`), em ciclos e ns, com o MHz da CPU (porte) | item 13 (d) |
| `clock=S` | põe a hora do sistema em S s desde 1970 antes do `devui_start`, como um SNTP adiantado (`clock=4070908800`, 2099): a folha válida tem de passar, porque a recusa olha só o piso | F1 T2.12 (revisão) |
| `floor_any=1` | o piso de relógio sobe com qualquer folha verificada, como na F0, sem o limite de 397 dias (porte) | F1 T2.12 (controle) |
| `clear_base=1` | apaga da NVS do SDK a base de pareamento (`PAIR_BASE_URL`) ao ligar: até a nuvem mandá-la de novo, nenhuma URL sai (código sem URL, Improv sem URL) | F1 T2.17 (controle) |
| `no_state=1` | o estado do LED vai sem `DEVUI_STATE`: a página mostra `meta.state` falso | F1 T2.7 (controle) |
| `stall_ws=1` | trava o cliente WebSocket a cada vez que fica online | T4.5 |
| `tamper=1` | muda um byte do bundle depois do hash | T5.4 (controle) |
| `no_radio=1` | chama o `devui_start` sem ligar o rádio: a chave não pode nascer | T4.3 (controle) |
| `no_adc_hold=1` | chip sem rádio (P4): `cfg.adc_hold` fica `NULL`; sem chave gravada, o SDK recusa criá-la (`sem fonte de entropia`) | T4.3, T7.5 na P4 (controle) |
| `ps_none=1` | desliga a economia de energia do Wi-Fi | T7.11 |
| `no_11ax=1` | chip com 802.11ax (C6): conecta só em b/g/n, para separar o enlace HE do resto. O driver guarda o protocolo na NVS do Wi-Fi, e o firmware de teste o regrava a cada boot: sem a chave, volta o 11ax | F1 T2.13 |
| `send_wait=N` | o envio espera até N ms (100 a 60.000) pela rede (espaço no socket fora do lock do cliente; o resto, para o envio, dentro dele), em vez de 10 s (porte) | diagnóstico das quedas do C6 |
| `order_wait=N` | uma ordem de confiança que espera (`MOVE`, `ROOTS` que acrescenta, `KEYS` de uma chave) espera N s de funcionamento, não 7 dias (porte) | F2 T10.3 |
| `order_cont=N` | a chave de continuidade vale depois de N s de funcionamento sem `LIFE`, não 90 dias (porte) | F2 T10.3 |
| `send_in_lock=1` | o envio espera dentro do lock do cliente, como antes de 14/10: 2,5 s, ou o `send_wait` (porte) | quedas do C6 (controle) |
| `task_wdt=1` | põe a task do SDK no Task WDT (`devui_config_t.task_wdt`): uma espera longa da rede não pode dispará-lo | quedas do C6 |
| `slow_cb=N` | o callback de cada mensagem demora N ms (até 60.000) e não envia nada (nem o eco do pedido, nem o estado): com `task_wdt=1`, uma rajada de callbacks lentos, cada um abaixo do Task WDT, não pode dispará-lo. Sem envio porque o envio tira a task do vigia e a põe de volta, o que já o alimenta | item 27 das decisões de 15/10 (controle) |
| `tx_diag=1` | cronometra cada envio e amostra o estado TCP do socket (fila do lwIP, RTO, retransmissões, janelas) e o RSSI a cada 50 ms; um resumo a cada 5 s, e as amostras dos 4 s anteriores a um envio que falhou ou passou de 2 s (porte) | diagnóstico das quedas do C6 |
| `loss=N` | descarta cada segmento TCP de e para a porta do gateway com probabilidade N/1000, nos dois sentidos, na netif do Wi-Fi (porte). Com 60, o C6 cai como no fenômeno sob carga | diagnóstico das quedas do C6 (controle) |

Dois comandos da serial agem na hora, sem gravar nem reiniciar antes (F1 T2.6): `devui-test-press N` aperta o botão
do pareamento N vezes (`devui_pair_confirm`, 300 ms entre os apertos), depois do `pareamento pelo botão` no log; e
`devui-test-reset` faz o reset de fábrica (`UNPAIR` se online, fecha com 1000, apaga o dono e os outros dados do SDK,
menos a chave e o piso de relógio), loga o resultado e quanto ele levou, e reinicia: a placa volta com o mesmo
`device_id` e o mesmo piso, e sem internet no reset avisa a nuvem na conexão seguinte.

As variantes antigas viram chaves: `heap` = `heap=1`; `fragctl` = `heap=1 fragment=1`; `loop` = `loop=1 heap=1
measure=1`; `frag24h` = `loop=1 loop_cycles=0 loop_online_s=300 heap=1`; `signdelay` = `measure=1 sign_delay=100`;
`otastarve` = `ota=URL ota_starve=1`; e assim por diante.

**Sem a opção, nada disso entra no binário.** `tools/check_test_hooks.py` procura no ELF (símbolos incluídos) e na
imagem gravada o namespace, o prefixo `devui_test`, as linhas de log e o comando da serial; o build com
`CONFIG_DEVUI_TEST_HOOKS=y` tem de reprovar nela:

```
python ../../tools/check_test_hooks.py build/esp32s3/devui_led.elf build/esp32s3/devui_led.bin
```

## Variantes que ficam no Kconfig

Só o que não muda em tempo de execução: tamanhos, otimização e o que exige outra configuração do IDF.

| Arquivo | Tarefa | O que faz |
|---|---|---|
| `sdkconfig.test` | todas | liga os ganchos e os controles de teste pela NVS (acima) |
| `sdkconfig.led38` | — | LED do S3 no GPIO 38 (ESP32-S3-DevKitC-1 v1.1) |
| `sdkconfig.os` | T4.1 | otimização `-Os` (tamanho) |
| `sdkconfig.stack` | T7.8 | pilha da task do SDK em 2 KB (o FreeRTOS acusa o estouro); com `sdkconfig.test` e `heap=1`. No C6 (RISC-V) a task usa ~1.990 B e 2 KB não estouram (folga de 60 B); o mínimo do Kconfig é 2048, e o controle do C6 usou 1.536 B numa cópia com o `range` rebaixado |
| `sdkconfig.measure` | T7.4 | loga a assinatura e a abertura por etapa, sem os ganchos de teste |
| `sdkconfig.cpu240` | T7.4 | CPU a 240 MHz (o padrão do IDF é 160) |
| `sdkconfig.ble` | T12.2 | Improv pelo BLE e a característica do código, com o NimBLE (acima); no ESP32 vem junto o `sdkconfig.ble.esp32` |
| `sdkconfig.tlsrec` | T7.6 | conta o tamanho dos registros TLS recebidos (exige o debug do mbedTLS e buffers de 8 KiB) |

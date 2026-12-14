# Exemplo "Estado da placa" (F1 T3.5)

A UI do dogfood da F1 (§17.2 do escopo): mostra de fora da rede o estado da placa e ajusta o brilho do LED. A página
de `web/` é a mesma no exemplo Rust da P4 (`examples/rust`, que a embute por caminho); o contrato das mensagens é um só.

- **O retrato** (a cada `EXAMPLE_ESTADO_PERIOD_S`, 5 s, para as abas abertas, marcado como estado, D20): versão do
  app, do SDK, do ESP-IDF e do chip; uptime; motivo do último reinício; rede (SSID, RSSI, canal, IP); heap livre,
  mínimo e maior bloco; `dma_livre` e `dma_minimo`; partição OTA em uso e o estado da imagem; o último erro do app; o
  retrato `devui` da T3.4 (estado, há quanto tempo online, reconexões, último OFFLINE com motivo e código, folga de
  pilha da task do SDK e da dona, itens descartados com a fila cheia); o brilho pedido e o do hardware.
- **A hora de cada retrato:** `hora` (ms desde 1970, relógio da placa) e `uptime_ms`. O SDK acerta o relógio pela
  hora do servidor na primeira conexão (`DEVUI_EV_CLOCK_SET`, decisão de 16/10), sem SNTP. O SNTP ficou opcional
  (`EXAMPLE_SNTP_SERVER`, vazio por padrão): dá hora antes da primeira conexão e corrige a deriva num uptime longo (o
  SDK só acerta um relógio abaixo do piso). Até o relógio valer, o retrato vai com `hora` nula e a página mostra a
  hora de chegada, pelo relógio do navegador.
- **Atual ou velho:** a página mede a idade pela chegada do retrato, com o relógio dela, nunca comparando o relógio da
  placa com o seu. Sem retrato novo por 3 períodos (15 s), ou sem canal, ela diz **VELHO**, com o número e a hora do
  último retrato, e risca a tabela; nunca o mostra como atual.
- **O brilho** (0 a 100, valor absoluto, D8): a página pede com `request({brilho: N})`, e diz "feito" só com a resposta
  da task dona, depois de aplicar, com o valor que o hardware tem (no LED simples, o duty do LEDC lido de volta). O
  ACK de um `send` com `ack: 'device'` não serve aqui: ele sai quando o callback retorna, e o callback só enfileira.
  O leitor (D19) vê a página com o botão desligado; um envio forçado volta com 4405 do relay.

## A task dona

Os callbacks do SDK (`main.c`) e o evento de queda do Wi-Fi (`wifi.c`) só copiam o que precisam e enfileiram para a
task `dona` (`owner.c`), sem bloquear: com a fila cheia, o item é descartado e contado. A exceção são os contadores do
retrato `devui` (online desde, reconexões, último OFFLINE): são do SDK, não do app, e o callback de eventos os guarda
com operações atômicas (`sdk_online`, `sdk_offline`), para que um evento descartado com a dona travada não suma da
conta. A dona guarda todo o estado,
aplica o brilho (`brightness.c`), responde à página (`devui_reply` com a sessão, o id, as flags e o `conn` copiados) e monta o
retrato (`portrait.c`). Uma mensagem que esperou mais de 10 s na fila é descartada sem ser aplicada: a página já
desistiu dela (o `TIMEOUT` da lib), e um brilho aplicado depois do "falhou" seria um comando executado atrasado. Pelo
mesmo motivo cai a mensagem de uma conexão que já caiu (o callback conta as conexões a cada OFFLINE): o `id` do
pedido era daquela conexão, e a página já recebeu OFFLINE. O SDK confere o mesmo pelo `conn` da mensagem: se a
conexão cai entre a conferência da dona e o `devui_reply`, ele devolve `DEVUI_ERR_STALE_REQUEST` sem enviar nada, e
a dona só loga o descarte (não é erro do app). Itens descartados com a fila cheia podem ter levado um
evento (a abertura de uma aba, o ONLINE que pede o pareamento): depois deles, a dona supõe alguma aba aberta até o
próximo OFFLINE e pede o pareamento se ainda falta.

## O LED

Como no exemplo do LED (menuconfig, "devui Estado da placa example"): LED simples no GPIO 2 do ESP32, com PWM do LEDC
a 5 kHz; RGB endereçável no S3 (GPIO 48), C3 e C6 (GPIO 8), em branco com o nível do brilho; nenhum na P4. O último
brilho fica na NVS (namespace `estado`) e volta no boot.

## Compilar

Como o exemplo do LED, um build de release, o perfil de confiança padrão do SDK: sem nada, ele vai ao serviço
(`gw-v1.thingface.com:443`) com as raízes de produção do SDK. O Wi-Fi fica em `sdkconfig.local` (`EXAMPLE_WIFI_SSID`,
`EXAMPLE_WIFI_PASSWORD`), fora do git. Sem SSID, vale a rede que o driver do Wi-Fi guardou na NVS (a do Improv do
exemplo do LED, ou de outro firmware). Um gateway de teste (`EXAMPLE_GATEWAY_HOST`, `EXAMPLE_GATEWAY_PORT` no mesmo
arquivo, com as raízes dele em `main/ca.pem`) só entra no build de desenvolvimento do serviço, com o `sdkconfig.dev`
na lista depois do `sdkconfig.defaults`; o build de release o recusa.

```
idf.py -B build/esp32 -D IDF_TARGET=esp32 -D SDKCONFIG=build/esp32/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local" build
```

A tabela de partições é a do SDK, a mesma do exemplo do LED (`tests/test_partitions.py` confere): a placa passa de
um exemplo ao outro gravando só o app (`app-flash_args`, 0x10000, o `ota_0` da tabela da F2 DP39) e mantém a chave e o `device_id`.

## Controle de teste: a task dona travada

Com `sdkconfig.test` (`CONFIG_EXAMPLE_ESTADO_TEST_CMDS`), a linha `estado-travar N` na UART do console para a task
dona por N s (1 a 3600), na próxima volta dela, sem reiniciar. É o controle da T3.5: a página tem de passar a VELHO
com a hora velha e nunca mostrar o retrato como atual; um brilho pedido nesse tempo não ganha "feito". Sem a opção,
nada disso entra no binário. Num console pela USB-Serial/JTAG o comando não é lido (veja o `improv.c` do exemplo do
LED sobre o que esse driver pede no C3).

Medido no ESP32 nº 1 de teste, em 15/10, pelo portal de staging: "feito" de 236 a 1.214 ms depois do
clique; com `estado-travar 60`, VELHO 18 a 19 s depois do comando, sempre VELHO até o fim da trava, o brilho pedido
no meio em `TIMEOUT` (10,5 s) e descartado pela dona 42 s depois, sem ser aplicado; de volta a atual 61 a 62 s depois.

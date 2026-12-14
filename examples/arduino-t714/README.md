# T7.14: o SDK no core Arduino 3.3.x (só medição)

O exemplo do LED como sketch Arduino, com o relatório de heap da T7.1 (`sdkconfig.heap`): heap interno, mínimo desde
o boot e maior bloco a cada 5 s, a primeira linha só com o Wi-Fi, e 16 KB alocados de propósito aos 60 s (controle).
Não é a casca Arduino do SDK, que entra na F2 (D2), e nada daqui é publicado.

## Como compila

O core 3.3.12 (ESP-IDF v5.5.5 por dentro) traz pré-compilados o `esp-tls`, o `tcp_transport` (com o `transport_ws`)
e o mbedTLS, mas **não** o `esp_websocket_client`. O `build.py` monta uma biblioteca local em `build/lib/` com:

- o núcleo C99 (`core/`) e o porte ESP-IDF sem mudança, por um invólucro que só define os dois valores de Kconfig que
  ele lê (`CONFIG_DEVUI_TASK_STACK`, `CONFIG_DEVUI_WS_TASK_STACK`) e o log do SDK em INFO (o core vem com
  `LOG_MAXIMUM_LEVEL` em ERROR);
- o `esp_websocket_client` 1.8.0 (dois arquivos, do `managed_components` do exemplo do LED: compile o exemplo no IDF
  uma vez antes, ou passe `--ws-client`);
- a UI empacotada pelo `devui_pack.py` e um `t714_local.h` com o Wi-Fi e o gateway do `sdkconfig.local` e as raízes
  de `main/ca.pem` (tudo dentro de `build/`, fora do git).

```
python build.py --port 25443 [--upload PORT] [--wait-ip --out build/waitip]
```

Padrões: `arduino-cli` 1.5.1 com a configuração isolada em `D:/arduino-3312/arduino-cli.yaml`, placa
`esp32:esp32:esp32c6` com as opções padrão (console na UART0) e a tabela de partições do SDK
(`ports/esp-idf/devui/partitions.csv`, app de até 1.966.080 B no `ota_0`; a medição de 14/10 foi com a tabela padrão
do core, "Default 4MB with spiffs"). O `--upload` é o do `tools/arduino_build.py`: o upload do próprio core, que grava
o `boot_app0.bin` em 0xe000 e o app em 0x10000, a `otadata` e o `ota_0` da tabela do SDK (F2 DP39), conferido antes de
gravar e depois (`README.md` do SDK, seção Arduino).
`--wait-ip` só tira a primeira linha depois do IP e de 5 s, e então liga o SDK.

## Medido em 14/10/2026 (C6 rev 0.2 de teste)

Ver a T7.14 na lista da F0 (`thingface-hub`). Em resumo, com o mesmo método e a mesma placa, lado a lado com o exemplo
do LED no IDF 5.5.5 (`sdkconfig.heap`):

| | IDF 5.5.5 (`-Og`) | core Arduino 3.3.12 (`-Os`) |
|---|---|---|
| só com o Wi-Fi | 310.224 B | 311.496 a 311.720 B (com IP: 309.840 B) |
| SDK conectado, em regime | 278.376 a 278.464 B (custo ~31,8 KB) | 237.972 a 238.252 B (custo ~73,5 KB) |
| mínimo desde o boot (pico do handshake) | 267.616 a 268.836 B (~42 KB) | 220.964 a 227.732 B (~84 a 91 KB) |
| controle de 16 KB | −16.388 / −16.392 B | −16.400 / −16.404 B |
| firmware | 1.035.104 B | 1.128.930 B (sobram 181.790 B na tabela padrão) |

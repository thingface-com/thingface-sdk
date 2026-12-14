# Exemplo "Atualização remota" no Arduino (OTA)

O mesmo exemplo do [`examples/ota`](../../../examples/ota/README.md) do ESP-IDF, no Arduino, no ESP32 (core 3.3) e no
ESP8266 (core 3.1.2): a mesma página, as mesmas mensagens e os mesmos três ganchos. A página tem um interruptor
"ocupado"; enquanto ele está ligado, a placa adia a oferta e, se a imagem nova já estiver pronta, só reinicia quando
ficar livre. O guia é o [Atualização remota de firmware](../../../docs/ota.md), seções Arduino-ESP32 e ESP8266.

| Gancho | ESP32 | ESP8266 |
|---|---|---|
| `on_offer` | ocupado: adia (a nuvem oferece de novo em um minuto); livre: aceita | igual |
| `on_ready` | ocupado: reinicia depois, quando a página liberar (`DevUIOta.restartNow()`); livre: agora | igual |
| `is_healthy` | só fica com a imagem nova se o `loop()` rodou nos últimos 5 s; senão volta à anterior | **nunca é chamado**: no ESP8266 não há imagem anterior para onde voltar |

## O que mudar no sketch

- `WiFi.begin("rede", "senha")`: a sua rede.
- `CHAVE_FIRMWARE`: a "Chave pública (hex)" do portal (Produto > Firmware > Chave de firmware), 64 caracteres. Sem ela
  o exemplo roda sem OTA.
- `VERSAO`: a versão que a placa mostra e que a release leva. Suba-a a cada release (`-DVERSAO=\"0.1.1\"` no
  PlatformIO, ou edite a linha).

## ESP32

A tabela de partições é a do SDK, o `partitions.csv` que o pacote põe na pasta do exemplo (dois slots de app, `ota_0` e
`ota_1`): o core a lê dali. O bootloader do core 3.3 já vem com rollback (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`), e a
biblioteca sobrescreve o `verifyRollbackLater()` do core para que a imagem nova só se confirme pela checagem de saúde
do SDK. Durante o download há duas sessões TLS abertas; numa placa sem PSRAM, veja o guia [ESP32 sem
PSRAM](../../../docs/esp32-sem-psram.md).

## ESP8266

O firmware vem pela própria conexão do SDK, em pedaços de 1 KB, e é gravado pelo `Updater` do core no espaço livre
abaixo do sistema de arquivos. Use um layout com espaço livre: o `eagle.flash.4m1m.ld` (o padrão do PlatformIO para o
`nodemcuv2` e o `esp12e`) ou o `4m2m` (o padrão da Arduino IDE). No `4m3m` a placa recusa toda oferta (`espaco`).
Depois de gravar por cabo, aperte o reset (ou desligue e ligue): a placa que sai do esptool ainda está no modo de
gravação, e o `Updater` recusa (`UPDATE_ERROR_BOOTSTRAP`).

**Sem volta automática:** depois do reinício, o `eboot` copia a imagem nova por cima da antiga. Uma imagem que não
conecta à nuvem só sai por cabo. Por isso o portal exige uma placa-piloto antes da frota.

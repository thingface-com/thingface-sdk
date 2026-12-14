# T11.3 (F2): o heap no core Arduino, por A/B de uma variável do sdkconfig por vez

Só medição; nada daqui é publicado. Na F0 T7.14 (C6), o SDK custou ~73,5 KB de heap em regime no core Arduino 3.3.12
contra ~31,8 KB no ESP-IDF (2,3 vezes), e o pico ~84 a 91 KB contra ~42 KB. A hipótese da T7.14 e do §6.4 do escopo:
o core vem com buffers TLS fixos de 16 + 16 KB (DTLS ligado, o que impede o buffer dinâmico, e o buffer assimétrico
desligado). Esta pasta gera os binários que provam ou derrubam isso no ESP32 sem PSRAM e no C3.

## O que é cada coisa

- `HeapAB/HeapAB.ino`: o olá do §6.3 (as linhas de `arduino/examples/Hello/Hello.ino`) com o relatório de heap da
  T7.1/T7.14 em volta: a primeira linha `medida:` logo depois do `WiFi.begin` (só o Wi-Fi), uma a cada 5 s, 16 KB
  presos logo depois da 12ª linha, 55 s depois da primeira (a conta do `heap=1` do exemplo do IDF, cujo comentário
  diz "depois de 60 s"), e o heap de 8 bits ao lado do interno (no ESP32, o interno
  conta a IRAM livre, que não serve aos buffers do TLS). A linha `heapab:` do boot diz a variante e as opções do TLS e
  do heap lidas do `sdkconfig.h` com que o binário foi feito.
- `idf/`: o projeto ESP-IDF com o core como componente, do jeito que o `esp32-arduino-lib-builder` compila as libs do
  core. `dependencies.lock.<chip>` fixa os componentes gerenciados nas versões do `versions.txt` do core.
- `variants/`: as linhas que cada variante põe sobre o `sdkconfig` do core (`tools/<chip>-libs/3.3.12/sdkconfig`).
- `build_ab.py`: gera tudo e confere que cada variante mudou só a família de chaves que diz mudar (contra a base) e
  só a sua opção (contra a variante com que se compara), que cada linha dela pegou (o Kconfig esconde uma opção cuja dependência falta) e que o `flash_args` de cada pasta só cita imagens
  que estão nela.
- `heap_report.py`: lê os logs da serial e dá, por execução, o heap só com o Wi-Fi, o custo do SDK em regime e no
  pico e o controle; por variante, a diferença para a variante com que se compara; e a razão sobre o exemplo do IDF.

## As variantes

Cada uma difere daquela com que é comparada por uma opção (as dependentes que o Kconfig arrasta junto vão na mesma
linha). O efeito esperado é conta minha, a confirmar na placa.

| Nome | Comparada com | Muda | Esperado em regime |
|---|---|---|---|
| `B0-arduino-cli` | `A0-base` | nada: o mesmo sketch pelo `arduino-cli` com as libs pré-compiladas | 0 (a ponte: o A0 reproduz o core) |
| `A0-base` | — | o `sdkconfig` do core como vem | — |
| `ctl16k` | `A0-base` | 16 KB presos antes do `DevUI.begin` | −16 KB (controle entre execuções) |
| `A1-asym` | `A0-base` | `MBEDTLS_ASYMMETRIC_CONTENT_LEN` (entrada 16 KB, saída 4 KB) | +12 KB (Kconfig: "saves 12KB") |
| `A2-nodtls` | `A1-asym` | `MBEDTLS_SSL_PROTO_DTLS` desligado | ~0 (só destrava o dinâmico) |
| `A3-dyn` | `A2-nodtls` | `MBEDTLS_DYNAMIC_BUFFER` | +~20 KB em regime ocioso |
| `A4-freecfg` | `A3-dyn` | `MBEDTLS_DYNAMIC_FREE_CONFIG_DATA` (com o `FREE_CA_CERT` desligado à mão: o Kconfig o liga junto) | ~0 (sem certificado de cliente) |
| `A5-freeca` | `A4-freecfg` | `MBEDTLS_DYNAMIC_FREE_CA_CERT` | + as duas raízes analisadas |
| `A6-nopoison` | `A5-freeca` | `HEAP_POISONING_DISABLED` (o core usa o "light") | + alguns KB (12 B por bloco vivo) |
| `P1-nopoison` | `A0-base` | só o envenenamento desligado | o mesmo do A6 − A5, se somar |
| `R1-in4k` | `A1-asym` | entrada de 4 KB, ainda fixa (DP14 (b)) | +12 KB |
| `IDF-led` | `A6-nopoison` | o exemplo do LED do IDF (`sdkconfig.test`, `heap=1`) | o resíduo fora do TLS e do heap |

O `A6` tem o TLS e o heap do exemplo do IDF; o que sobrar entre ele e o `IDF-led` vem de outra parte (pilhas, lwIP,
Wi-Fi, o próprio app), e a lista das diferenças de `sdkconfig` está no `ROTEIRO_PLACA.md`.

## Como gera

Pede o Docker com a imagem `espressif/idf:v5.5.5` (o script confere o digest e o commit `b774170ff46` do IDF, o mesmo
do `versions.txt` do core), o `arduino-cli` 1.5.1 com o core 3.3.12 (para o `B0`) e o CMake (para o `pack_arduino.py`).

```
python examples/arduino-heap/build_ab.py --wifi-from <sdkconfig.local> --endpoint gw.thingface.com:443 \
    --roots ports/esp-idf/devui/trust/staging/roots.pem --cli <arduino-cli> --config <arduino-cli.yaml> \
    [--out DIR] [--chips esp32,esp32c3]
```

Tudo vai para `--out` (padrão `build/heap-ab`, fora do git): `bin/<chip>/<variante>/` com o bootloader, a tabela,
o app, o `flash_args` (grave com `python -m esptool --chip <chip> -p COMx write-flash @flash_args` dentro da pasta),
o `sdkconfig` e o `size.txt`; `bin/deltas.json` com as chaves que cada variante mudou; `bin/manifest.json` com o
SHA-256 de cada imagem. O Wi-Fi vai só na cópia do sketch dentro de `--out`, como no `tools/arduino_build.py`.

No C3 de teste, que só tem o USB-Serial/JTAG nativo, a `Serial` vai para ele (`CDCOnBoot=cdc` no `arduino-cli`, as
mesmas definições no projeto do IDF), nos dois lados do A/B.

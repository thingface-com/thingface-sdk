# Exemplo "Casa" em Rust: o esquema no ESP-IDF

A mesma casa do [exemplo em C](../casa/README.md) e do guia [O esquema](../../docs/esquema.md), em Rust: um termômetro, uma lâmpada com
intensidade e um portão, com uma página para ver e mandar de qualquer lugar. Um arquivo, o `casa.json`, diz o que a placa tem e o que ela faz, e
dele sai o código da placa e o da página. O programa só muda variáveis e escreve a função do portão.

## As peças

| Arquivo | O que é |
|---|---|
| `casa.json` | o esquema: três valores (a temperatura, a lâmpada, o portão aberto ou fechado) e uma action (abrir o portão) |
| `src/main.rs` | o programa |
| `build.rs` | gera o código a cada compilação: `devui_build::schema`, o da placa; `devui_build::page`, o da página, que ele também põe no firmware |
| `web/index.html`, `web/front.js` | a página, a mesma do exemplo em C |
| `Cargo.toml`, `.cargo/config.toml`, `sdkconfig.defaults`, `partitions.csv` | o que todo programa em Rust com o SDK precisa no ESP-IDF |

A compilação gera o módulo `casa`, na pasta `target/`, e o `casa.js` e o `casa.d.ts`, em `web/`. Nunca edite os três: mude o `casa.json` e compile
de novo.

## O que ligar

Nada é obrigatório: sem nada ligado, a página já mostra a temperatura (simulada) e abre o portão (de mentira).

| Pino | O que é |
|---|---|
| 4 | um LED com um resistor de 220 Ω: a lâmpada |
| 2 | fica ligado enquanto o portão está aberto. Em muitas placas ESP32 é o LED azul |
| 5 | ligado ao GND, faz de conta que faltou energia: a placa recusa abrir o portão, e a página diz por quê |
| BOOT | abre o portão por 5 s e avisa as telas abertas |

## Compilar

Uma vez, as ferramentas: o Python 3.8 ou mais novo, o toolchain da Espressif e o `ldproxy`.

```sh
cargo install espup --version 0.18.0 --locked
espup install --toolchain-version 1.97.0.0 --targets esp32s3 --std
cargo install ldproxy --version 0.3.5 --locked
```

No Linux, carregue o ambiente em cada terminal, com `. ~/export-esp.sh`. A primeira compilação baixa o ESP-IDF 5.5.5.

A rede Wi-Fi vai no arquivo `local.env`, nesta pasta, que o git ignora:

```
DEVUI_WIFI_SSID=minha rede
DEVUI_WIFI_PASS=minha senha
```

```sh
cd examples/casa-rust
cargo build --release
```

O projeto vem pronto para o ESP32-S3. **Outro chip** pede o `target` e o `MCU` dele, na linha de comando ou no `.cargo/config.toml`, e o chip no
`--targets` do `espup`:

| Chip | Comando |
|---|---|
| ESP32 | `MCU=esp32 cargo build --release --target xtensa-esp32-espidf` |
| ESP32-C3 | `MCU=esp32c3 cargo build --release --target riscv32imc-esp-espidf` |
| ESP32-C6 | `MCU=esp32c6 cargo build --release --target riscv32imac-esp-espidf` |
| ESP32-P4, com um C6 para o Wi-Fi | `MCU=esp32p4 cargo build --release --target riscv32imafc-esp-espidf` |

Os cinco compilam. Só o ESP32-S3 rodou numa placa. O `sdkconfig.defaults.esp32p4` é da Guition JC-ESP32P4-M3: noutra placa com P4, confira os
pinos do C6.

**A pasta `target` fica dentro do projeto.** Com ela fora (`CARGO_TARGET_DIR`), o ESP-IDF não acha o C do SDK, e a compilação para e diz isso.

## Gravar

Com o `esptool` (`pip install esptool`), a partir desta pasta:

```sh
python ../../tools/check_rust_image.py target/xtensa-esp32s3-espidf/release/casa-rust --out app.bin
python -m esptool --chip esp32s3 --port PORTA write-flash 0x0 bootloader.bin 0x8000 partition-table.bin 0x10000 app.bin
```

O `bootloader.bin` e o `partition-table.bin` estão em `target/xtensa-esp32s3-espidf/release/build/esp-idf-sys-*/out/build/`, nas pastas `bootloader/`
e `partition_table/`. No ESP32, o `bootloader.bin` vai em `0x1000`, e na P4, em `0x2000`. Não use o `espflash` sem `--partition-table`: ele grava uma tabela
dele por cima.

Em alguns segundos a serial, a 115200, mostra o código da placa:

```
devui: pair code K7Q2-M9XD ttl=598
```

Em <https://app.thingface.com>, toque em **+**, escolha **Placa pronta** e digite o código. Depois, abra a placa e mexa na lâmpada.

## Experimente

- **Abra a página em duas telas.** O que muda numa aparece na outra.
- **Aperte o botão BOOT.** O portão abre por 5 s, e as telas abertas avisam que foi pelo botão.
- **Ligue o pino 5 ao GND** e toque em **Abrir por 5 s**: a placa recusa, e a página mostra o motivo.
- **Acrescente um campo** ao `casa.json`, por exemplo `{"name": "umidade", "type": "uint8", "unit": "%"}`, dê um valor a `thing.umidade`
  no programa e ponha `<p tf="umidade"></p>` na página. Compile e grave.

## Com um produto

Sem produto, a placa funciona com a página gravada nela. Com um, ela ganha o histórico da temperatura, a [API](../../docs/api-de-dispositivos.md)
e a troca da página sem gravar a placa. Ponha a chave do produto no `local.env`, em `DEVUI_PROJECT_KEY=pk_...`, e siga
[os mesmos passos do exemplo em C](../casa/README.md#com-um-produto), com o `casa.json` desta pasta.

## Num projeto seu

Copie esta pasta, ou acrescente ao seu projeto os dois crates, `devui` e `devui-build`, e as linhas do `build.rs`. O que o módulo gerado tem está
no [README dos crates](../../bindings/rust/README.md), na seção "O esquema". Fora do repositório do SDK, corrija os caminhos dos dois crates e o
`ESP_IDF_GLOB_DEVUI_BASE` do `.cargo/config.toml`, que faz o C do SDK recompilar quando muda.

## Para quem trabalha no SDK

Com uma nuvem de teste, o `local.env` leva também `DEVUI_HOST`, `DEVUI_PORT` e `DEVUI_CA` (um PEM), e o build é o de desenvolvimento:
`ESP_IDF_SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.dev"`. Os componentes ficam presos pelos `components_*.lock`, conferidos com
`python ../../tools/check_lock.py components_esp32s3.lock components.pinned`.

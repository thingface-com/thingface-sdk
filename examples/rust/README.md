# Exemplo Rust (F1 T3.1)

O SDK chamado do Rust pelo binding interno [`bindings/rust/devui`](../../bindings/rust/README.md), com a UI "Estado
da placa" (F1 T3.5): a página é a do exemplo C [`examples/estado-da-placa`](../estado-da-placa/README.md), embutida
pelo caminho (`build.rs`), com o mesmo contrato de mensagens. O Wi-Fi é do app (`esp-idf-svc`), e o SDK reage ao IP.

No boot, a placa loga a marca do binding ao lado da versão da biblioteca C:

```
devui: binding sdk=<versão do SDK> headers=96f352a5b31f5b7a; C sdk=<versão do SDK>; fw=rust 0.1.0+96f352a5
```

Quando as versões diferem, o `devui::start` recusa subir (`Error::VersionMismatch`, o C velho do §17). O servidor
loga, na linha `saúde do HELLO`, o `sdk=` (a versão do C) e o `fw=` (a do app, com os 8 primeiros hex da marca).

## Ferramentas

A cadeia é a do Rust da Espressif, em Linux ou no Windows:

- **Toolchain:** `espup` 0.18.0, com o toolchain `esp` fixado em 1.97.0.0. Instale com
  `espup install --toolchain-version 1.97.0.0 --targets esp32s3 --std`; ele também instala a libclang do
  Xtensa, que o `esp-idf-sys` usa.
- **Linker:** `ldproxy` 0.3.5, instalado com `cargo install ldproxy --version 0.3.5 --locked`.
- **ESP-IDF:** o `esp-idf-sys` baixa o IDF v5.5.5 em `~/.espressif` na primeira compilação (`Cargo.toml`, seção
  `package.metadata.esp-idf-sys`).

## Configuração local (fora do git)

O Wi-Fi e o gateway de teste ficam em `local.env`, ao lado do `Cargo.toml`, ou em variáveis de ambiente com os mesmos
nomes:

```
DEVUI_WIFI_SSID=rede
DEVUI_WIFI_PASS=senha
DEVUI_HOST=192.168.1.50
DEVUI_PORT=24443
DEVUI_CA=ca.pem
DEVUI_SNTP=1
```

Sem `DEVUI_HOST`, o exemplo vai ao serviço (`gw-v1.thingface.com:443`: é um build de release, o perfil padrão do SDK).
`DEVUI_HOST` e `DEVUI_CA` só valem no build de desenvolvimento do serviço, com o `sdkconfig.dev` depois do
`sdkconfig.defaults` (`ESP_IDF_SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.dev"`); o build de teste
(`sdkconfig.test`) já o traz. `DEVUI_CA` é o PEM com as raízes do gateway de
teste, com caminho absoluto ou relativo a esta pasta. `DEVUI_SNTP=1` liga o SNTP do app (desligado por padrão: o SDK
acerta o relógio pela hora do servidor na primeira conexão, `Event::ClockSet`; o SNTP dá hora antes dela e corrige a
deriva num uptime longo).

## Compilar e gravar

```
cargo build --release
python ../../tools/check_rust_image.py target/xtensa-esp32s3-espidf/release/devui-rust-example --out app.bin
```

O `tools/check_rust_image.py` grava a imagem (`app.bin`) a partir do ELF que o cargo ligou, pelo `esptool elf2image`
com os argumentos que o build do ESP-IDF usa, e roda nela o `check-bin` do `tools/devui_trust.py`, a mesma conferência
que o `cmake/DevuiTrust.cmake` faz depois do link nos exemplos em C: as raízes e as chaves de ordens que estão na
imagem, por hash, contra o que o configure do perfil de confiança escreveu (no release, contra os pins do SDK). O
cargo liga o ELF sozinho, e o passo do CMake nunca o vê. Rode-o com o Python do ESP-IDF (o do `export.sh`/`export.ps1`,
que tem o `esptool`). Com `--controle`, ele também troca um byte das chaves de ordens numa cópia da imagem e exige
que o `check-bin` a recuse.

Grave com o `esptool`, que confere o hash de cada região:

```
python -m esptool --chip esp32s3 --port COMx -b 921600 write-flash 0x0 bootloader.bin 0x8000 partition-table.bin 0x10000 app.bin
```

O `bootloader.bin` e o `partition-table.bin` saem do build do ESP-IDF do `esp-idf-sys`, em
`target/xtensa-esp32s3-espidf/release/build/esp-idf-sys-*/out/build/`. Não grave com `espflash flash` sem
`--partition-table`, porque ele grava uma tabela improvisada por cima da do exemplo.

A tabela de partições é a do SDK (`ports/esp-idf/devui/partitions.csv`, a mesma do exemplo do LED), copiada aqui em
`partitions.csv` porque o `esp-idf-sys` copia a tabela para um projeto dele; o `tests/test_partitions.py` confere que
as duas são iguais. A chave do SDK fica na partição própria `devui`, e por isso a placa mantém o `device_id` quando
se troca entre o firmware C e o Rust. Uma placa gravada com a tabela de antes de 15/10/2026 (`ota_0` em 0x20000, F2
DP39) precisa de um `python -m esptool --chip <chip> --port COMx erase-flash` antes da primeira gravação com esta, e
ganha identidade nova (`README.md` do SDK, "Migrating from the partition table before F2 DP39").

Outro chip pede o alvo e o `MCU` do `.cargo/config.toml` (a lista está lá).

## Na P4 de teste (F1 T3.2 a T3.4)

A P4 + C6 de teste (placa 6) tem o Wi-Fi do C6 pelo ESP-Hosted 3.0.7 sobre SDIO. O componente vazio
`components/p4_hosted` traz o `esp_hosted` e o `esp_wifi_remote` só nesse alvo, nas versões do exemplo do LED, e o
`sdkconfig.defaults.esp32p4` (que o ESP-IDF lê ao lado do `sdkconfig.defaults`) liga a PSRAM, os pinos do C6 e o
pânico do Task WDT. Sem rádio próprio, o `Config::adc_hold` pausa o ADC do app nos sorteios do SDK (o exemplo não lê
ADC). A P4 é RISC-V e não pede o canal `esp`: qualquer nightly com `rust-src` de antes de 01/08/2026 serve (por exemplo o
`nightly-2026-07-15`). No Windows, com o IDF do PC e o `ldproxy-rsp` (o `ldproxy` estoura a linha de
comando do Windows), numa pasta de caminho curto:

```
set IDF_PATH=D:/esp-idf-v55
set ESP_IDF_VERSION=5.5
set MCU=esp32p4
set ESP_IDF_PATH_ISSUES=warn
set CARGO_TARGET_RISCV32IMAFC_ESP_ESPIDF_LINKER=ldproxy-rsp
set ESP_IDF_SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.test
cargo +nightly-2026-07-15 build --release --target riscv32imafc-esp-espidf
python ../../tools/check_rust_image.py target/riscv32imafc-esp-espidf/release/devui-rust-example --out app.bin
python -m esptool --chip esp32p4 --port PORT erase-region 0xe000 0x2000
python -m esptool --chip esp32p4 --port PORT -b 921600 write-flash 0x2000 bootloader.bin 0x8000 partition-table.bin 0x10000 app.bin
```

O `ESP_IDF_VERSION=5.5` é lido pelo kconfiglib: o `esp_wifi_remote` inclui `Kconfig.idf_v$ESP_IDF_VERSION.in`, e sem
ele o coprocessador cai no ESP32-H2 por SPI e o Wi-Fi não sobe (lição de um produto anterior). Ele fica fora do
`.cargo/config.toml` porque o `esp-idf-sys` também o lê como a versão do IDF a baixar quando não há `IDF_PATH`. O
bootloader da P4 vai em 0x2000. O `erase-region` apaga o `otadata`, para a placa subir do `ota_0` mesmo depois de um
firmware que fez OTA.

O lock da P4 é o `components_esp32p4.lock`, conferido contra a `components_esp32p4.pinned`.

### A task do SDK no Task WDT

O exemplo liga `Config::task_wdt`, como um produto: a task do SDK entra no Task WDT ao subir, sai dele em cada espera
limitada pela rede ou pelo cliente WebSocket, e sai ao parar (`devui::stop`). Na P4 o Task WDT reinicia a placa
(`CONFIG_ESP_TASK_WDT_PANIC`), e o boot loga o motivo do reinício (`boot: motivo do reinício N`, o
`esp_reset_reason`).

### O retrato no log

A cada 10 s, numa task própria (na P4 uma chamada ao Wi-Fi é uma chamada ao C6, que um C6 mudo segura), duas linhas:

```
retrato: devui estado=online há=41s reconexões=1 último_offline=rede/0 há 54s folga_pilha=3896B pilha_sdk=0x4ff19ad8(DRAM)
retrato: memória dma_livre=409131 dma_min=362252 dma_maior=311296 interna_livre=448723 interna_min=401844 psram_livre=33530648 uptime=81s
```

O motivo do último OFFLINE vem do evento (`Event::Offline { reason, close_code }`): `rede`, `nuvem`,
`dispositivo`, `silêncio`, `envio_parado` ou `parada`, com o código de fechamento do WebSocket. Na P4, o `dma_*` é o
heap que faz DMA (a DRAM), o que importa ali (§17 do escopo).

### Desligar o SDK sem regravar

`devui-pref sdk=0` na serial grava a preferência na NVS (`devui_pref/sdk`) e reinicia: o SDK não sobe, e o retrato
diz `estado=desligado`. `devui-pref sdk=1` liga de novo. Vale em qualquer build com o console na UART (a P4); no S3,
com o console no USB-Serial/JTAG, o exemplo não lê comandos.

### Controles de teste

Com o `sdkconfig.test` (`CONFIG_DEVUI_TEST_HOOKS`), `devui-test chave=valor ...` na serial grava os controles e
reinicia (`tools/teste_serial.py PORT chave=valor`; o CH340 da P4 perde o que chega logo depois de abrir a porta,
então espere 1 s antes de escrever). As chaves do exemplo estão no começo de `src/serial.rs` (`stall_ws`, `c6_reset`,
`c6_hold_s`, `carga`, `drop_wifi`, `psram_first`, `stop_s`); as do SDK, no `Kconfig` do componente (`wdt_no_pause`,
`stall_task`, `stack_late` e as da F0). O `sdkconfig.c6mudo` desliga o reinício que o próprio esp_hosted faz quando o
C6 cala, para o controle do C6 em reset chegar ao SDK.

## Estado da placa (F1 T3.5)

`src/dona.rs` é a task dona, como o `owner.c` do exemplo C: os callbacks do SDK só copiam e enfileiram (`try_send`
num canal de 16, sem bloquear; com a fila cheia, o item é descartado e contado); a dona guarda o estado, responde ao
pedido de brilho (`devui::reply` com o `Request` copiado) e manda o retrato a cada 5 s às abas abertas, com a hora
(acertada pelo SDK na primeira conexão, `Event::ClockSet`; SNTP só com `DEVUI_SNTP=1`). Na P4 o retrato traz o `dma_livre`, o `dma_minimo` e o `psram_livre`, e o brilho é
só o valor guardado (a placa não tem LED). A parte `devui` do retrato vem dos mesmos contadores da linha do log
(`retrato.rs`), que o callback de eventos guarda (atômicos). Uma mensagem de uma conexão que já caiu é descartada,
como a que esperou mais de 10 s: o `id` do pedido era daquela conexão, e a página já recebeu OFFLINE. Num build de
teste, `estado-travar N` na serial trava a dona por N s (o controle da T3.5; `serial.rs`).

Medido na P4 + C6 de teste (`eyvvjvbx…`), em 16/10, pelo portal de staging, com o IDF v5.5.5 (compilado numa
VM Linux; sem `IDF_PATH`, o `esp-idf-sys` lê o `ESP_IDF_VERSION=5.5` como a versão a baixar e compila com o 5.5.0):
"feito" de 425 a 1.510 ms depois do clique; com `estado-travar 60`, VELHO 18 a 20 s depois, sempre VELHO até o fim
da trava com a hora do último retrato, o brilho pedido no meio em `TIMEOUT` e descartado pela dona ~43 s depois sem
ser aplicado, de volta a atual em 61 a 65 s; o leitor recebe 4405 do relay. Pelo `esp_wifi_remote` o RSSI volta 0,
e o retrato manda `null` ("RSSI não informado" na página).

## O banco de dados (`devui::db`, 1.5.0)

Com `DEVUI_DB_TABLE=<tabela>` no `local.env`, o `src/banco.rs` usa o banco simples da conta dona na primeira conexão
de cada boot: grava um registro (`insert`, `{"valor":550,"maquina":"exemplo-rust"}`), lê os registros do exemplo
(`find`) e muda o valor do gravado para 600 (`update`). A tabela é declarada na conta ou no produto, nunca no
firmware ([`examples/banco`](../banco/README.md)), com o número `valor`, o texto `maquina` e
`"device": {"device": ["read", "insert", "update"], "account": []}`. Sem a variável, o exemplo não usa o banco.

O padrão é o que um produto segue: a closure de cada pedido roda na task do SDK e só copia o status e a resposta
para a task `banco` (`try_send`, sem bloquear); a task espera cada resposta e decide o passo seguinte. Cada resposta
vai ao log numa linha `banco: <operação>: <status> <resposta> (retry_after_ms N)`.

## O envio de arquivo (`devui-file`, 1.14.0)

O exemplo depende do crate `devui-file`, então o componente do envio entra no build sempre (a P-384 e o pacote de CAs
já estão ligados por causa do OTA). Com `DEVUI_FILE_BYTES=<tamanho em bytes, de 1 a 104857600>` no `local.env`, o
`src/arquivo.rs` envia à nuvem, na primeira conexão de cada boot, um arquivo `exemplo-rust.bin` desse tamanho,
inventado pela placa com os mesmos bytes em todo boot. Sem a variável, nada é enviado.

O envio roda numa task própria (`devui_file::send` bloqueia até o arquivo estar na nuvem) e **retoma**: desligue a
placa no meio e ligue de novo, e o log mostra `(retomado)`. Um erro que uma nova chamada resolve (`resumable()`: sem
nuvem, o armazenamento fora de alcance) espera a próxima conexão e continua de onde a nuvem diz. O arquivo aparece na
aba **Arquivos** da página do dispositivo. Veja [`examples/arquivo`](../arquivo/README.md).

## A atualização remota (`devui-ota`, 1.6.0)

O exemplo depende do crate `devui-ota`, então o componente do OTA entra no build sempre, e o `sdkconfig.defaults` tem a
P-384 ligada, como o `examples/ota`. Com `DEVUI_OTA_KEY=<a chave pública de firmware do produto, 64 hex>` no
`local.env`, o `src/atualizacao.rs` liga o OTA antes do `devui::start`. Sem a chave, o OTA fica desligado. As regras são
as de um produto que não pode atualizar na hora errada:

- **sem downgrade:** uma oferta com versão que não é mais nova que a do firmware (`CARGO_PKG_VERSION`) é recusada;
- **ocupada:** com `devui-ota ocupado=1` na serial (o carro andando), a oferta é adiada por 60 s, e uma imagem já
  conferida espera para reiniciar até `devui-ota ocupado=0`;
- **a confirmação pelo app:** com `DEVUI_OTA_CONFIRMA=app`, a imagem nova se confirma 60 s depois do boot pelo
  `devui_ota::mark_valid`, sem depender da nuvem; sem ela (`sdk`), confirma-se como o SDK faz, depois da primeira
  conexão.

Cada oferta vai ao log com a decisão (`ota: oferta da release N (versão X, segurança S): Accept`), e o download com a
porcentagem a cada 10%.

## O C novo entra no build

O `esp-idf-sys` só refaz o build do ESP-IDF quando muda um arquivo que ele rastreia. As variáveis `ESP_IDF_GLOB_DEVUI_*`
do `.cargo/config.toml` põem nessa lista todas as fontes do componente do SDK. Sem elas, uma fonte do SDK editada não
recompila, e o binário sai com o C velho. Isso foi visto na S3 em 15/10: sem os globs, o `devui_version.h` passou de
0.0.0 para 0.0.1 e o `sys.rs` foi regenerado, mas a placa subiu com `C sdk=0.0.0` e o `devui::start` recusou. Com os
globs, a mesma troca recompilou o C, e o `HELLO` chegou ao servidor com `sdk="0.0.1"`.

A lista que o cargo confere é a da última execução do build do `esp-idf-sys`. Por isso, ligar os globs num `target/`
que já existe só vale depois de uma nova execução: toque o `sdkconfig.defaults` uma vez. Os globs casam só arquivos,
porque um glob que casa uma pasta para o build. O da tabela de partições é ancorado (`/partitions.csv`): sem a barra,
ele casava também as cópias dentro de `target/`, e o ESP-IDF inteiro era refeito a cada build.

## O lock dos componentes

O `esp-idf-sys` guarda o lock do component manager em `components_esp32s3.lock`, ao lado do `Cargo.toml`, e compila
por ele. O git guarda esse arquivo. A lista fixada é a `components.pinned`, conferida com
`python ../../tools/check_lock.py components_esp32s3.lock components.pinned`, como a do olá mundo (T2.14). Se o
`esp_websocket_client` mudar de versão sem pedido, a conferência reprova.

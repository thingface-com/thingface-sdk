# Testes do OTA (T37.4 e T37.5)

Firmwares e roteiros de teste da atualização remota de firmware (proposta
`thingface-hub/docs/propostas/2026-11-14-atualizacao-remota-de-firmware.md`). Não fazem parte do SDK publicado: o
`CMakeLists.txt` da raiz, o componente do ESP-IDF e o pacote Arduino não levam esta pasta. Os números medidos estão
na proposta, §5, "ESP8266", "Medições da T37.4 (14/11)".

| Pasta ou arquivo | O que é |
|---|---|
| `fontes.py` | baixa os três verificadores Ed25519 comparados (Monocypher 4.0.2, orlp/ed25519 `b1f19fa`, TweetNaCl 20140427), conferidos por sha256, em `third_party/` (fora do git) |
| `vetores.py` → `comum/vetores.h` | os vetores: RFC 8032 §7.1 (1 a 3), um cabeçalho de envelope de 100 B assinado por uma chave de teste, os controles negativos (bit trocado na mensagem, no R, no S, outra chave) e a assinatura maleável (S + L) |
| `comum/candidatos.c` | os três verificadores atrás de uma assinatura só, e a "base" (função vazia) |
| `medicao/` | ESP-IDF 5.5.5 (esp32, esp32c3, esp32s3): correção, tempo de uma verificação, pilha, sha256 de 1 MB em RAM e da flash, em 80/160/240 MHz |
| `medicao8266/` | PlatformIO, core 3.1.2 (ESP8266): o mesmo a 80 e 160 MHz, e a vazão do modo canal |
| `canal_servidor.py` | o servidor WSS de teste do modo canal (TLS 1.2 ECDHE-ECDSA-CHACHA20-POLY1305, pedaços de 1016 B com crédito) |
| `tamanho.py` | o que cada verificador ocupa, pelo mapa do ligador |
| `veneno/`, `veneno8266/` | o app "veneno" (panic no boot) do ESP-IDF e do ESP8266 |
| `veneno_arduino/` | o veneno do Arduino-ESP32 (T42.2): sobe, conecta e cai 20 s depois do boot; com `-DVENENO_SEM_DEVUI`, o controle sem a biblioteca |

## Preparar

```
python -I tools/medicao/ota/fontes.py
python -I tools/medicao/ota/vetores.py          # só se mudar os vetores; o .h está no git
python tools/medicao/ota/canal_servidor.py gerar  # certificado de teste (gerado/, fora do git) e o .h do sketch
```

O `gerar` precisa do pacote `cryptography` (sem `-I`, que esconde o site-packages do usuário). Uma imagem de
teste cujo byte 2 (o modo da flash) difere do chip é reescrita pelo `Updater` nesse byte: a releitura confere o
sha256 com o byte devolvido (`sha_flash`) e também crua (`cru`, que dá 0 nesse caso).

## ESP-IDF (medição e veneno)

No PowerShell, com o `export.ps1` do ESP-IDF carregado. Uma pasta de build por alvo; o caminho curto evita o limite de
caminho do `cc1plus` no Windows:

```
idf.py -C tools/medicao/ota/medicao -B C:\bwf\ota\m-esp32 -D IDF_TARGET=esp32 -D SDKCONFIG=C:\bwf\ota\m-esp32\sdkconfig build
idf.py -C tools/medicao/ota/medicao -B C:\bwf\ota\t-esp32-mono -D IDF_TARGET=esp32 -D MED_CANDS=mono ... build
idf.py -C tools/medicao/ota/veneno -B tools/medicao/ota/veneno/build/esp32 -D IDF_TARGET=esp32 -D SDKCONFIG=tools/medicao/ota/veneno/build/esp32/sdkconfig build
```

`MED_CANDS` escolhe os verificadores (`mono;orlp;tweet` por padrão; `nenhum` é a base da medição de tamanho). A base
do `sdkconfig.defaults`: `-Os` (o nível do componente `devui` e o do Arduino), sem Wi-Fi, sem o watchdog de tarefa; o
`CONFIG_PM_ENABLE` só serve para trocar o relógio em tempo de execução (mínimo = máximo). Gravar **só o app**, no
`ota_0` da tabela da placa (0x10000 na tabela do SDK), sem apagar nada:

```
python -m esptool --chip esp32 -p COMxx -b 921600 write_flash 0x10000 C:\bwf\ota\m-esp32\medicao_ota.bin
```

As linhas da medição começam por `T374|`: `V` (correção), `P` (pilha, menos a da base), `C` (relógio pedido e medido
pelo contador de ciclos), `T` (tempo de uma verificação do cabeçalho: mediana, mínimo e máximo de 15, e o mínimo em
ciclos), `S` (sha256 de 1 MB: em RAM, com o digest conferível no PC; e lendo o `ota_1` da flash, com a leitura sozinha)
e `FIM|falhas=N`. O resumo se repete a cada 10 s.

O veneno imprime `VENENO|<alvo>|particao=...|estado=...` e chama `abort()`; gravado por serial no slot de boot, cai em
laço. A volta automática do bootloader (o veneno numa release de OTA, em `PENDING_VERIFY`) é a prova da E1: o veneno
liga o `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`, mas gravar só o app mantém o bootloader que a placa já tem.

## ESP8266 (medição, canal e veneno)

PlatformIO só pelo PowerShell ou cmd, com o `PLATFORMIO_CORE_DIR` numa pasta de caminho curto (espressif8266 4.2.1, core 3.1.2):

```
cd tools/medicao/ota/medicao8266
pio run -e med -e cmp -e tam_base -e tam_mono
python -m esptool --chip esp8266 -p COMxx -b 460800 write_flash 0x0 .pio/build/med/firmware.bin
```

- `med`: o Monocypher e o canal, com a pilha da `cont` de 4 KB do core (o heap fica como o de um app).
- `cmp`: os três verificadores, sem o canal, com a `cont` em 8 KB: o orlp e o TweetNaCl estouram a de 4 KB.
- `tam_base`/`tam_mono`: a diferença de tamanho entre os dois é o que o Monocypher acrescenta.

A pilha no ESP8266 é medida pintando a `cont` abaixo do `sp` com o `CONT_STACKGUARD` do core e contando o que sobrou.
Durante uma verificação o watchdog de software e o de hardware ficam desligados (o TweetNaCl leva segundos).

O canal: suba o servidor (`python tools/medicao/ota/canal_servidor.py servir 18443`; o PID fica em
`gerado/servidor.pid`, e é por ele que se encerra) e grave o `med`. O endereço do PC e a porta são `CANAL_HOST` e
`CANAL_PORTA` no `main.cpp`. A placa usa a configuração de Wi-Fi que já tem gravada (`WiFi.persistent(false)`: não
grava nada). Para cada relógio, uma conexão; para cada tamanho (100 KB e 400 KB) e janela (1 e 4 pedaços), um
`Update.begin(tamanho + 4 KB)`, os pedaços gravados pelo `Updater` no espaço livre abaixo de `FS_start`, um byte a mais
para esvaziar o buffer de 4 KB do `Updater`, a releitura da região com o sha256 conferido contra o do servidor, e o
`Update.end(false)` antes do fim, que tem de devolver `false` (nenhum comando ao `eboot`: o firmware não troca). Linhas
`W` (tempo, KB/s, tempo na flash, os `FW_WANT`, as conferências) e `H` (heap antes, com o buffer do `Updater`, o mínimo
e o menor maior bloco).

O veneno do ESP8266 (`veneno8266/`) escreve no endereço 0 no `setup()` (Exception 29) e cai em laço.

## Provas em placa da E2 (T42.2 e T43.4)

Roteiro das provas da biblioteca Arduino, escrito na T42.2/T43.2 sem gravar placa (as placas estavam com a T41.1). O
código está no ramo `ota/e2` do SDK; o que se prova em cada passo já tem o teste no PC que o cobre (citado), e aqui
fica o que só a placa mostra. Antes de começar:

- **As fichas.** Troque o "Em uso por" de cada placa no registro interno das placas antes e
  depois (ESP32 nº 2 e C3 no Arduino-ESP32; o ESP-12F no ESP8266). Nenhum eFuse.
- **A nuvem.** O Arduino-ESP32 usa o modo URL, o mesmo ambiente das provas da E1 (T41.1). O ESP8266 precisa do modo
  canal na Borda (T43.1) e da placa-piloto (T43.3): sem a T43.1 a nuvem não oferece pelo canal. Um produto num plano
  pago, a chave de firmware dele (a "Chave pública (hex)") e a chave de publicação de administrador para a CLI.
- **O pacote** apontado para o ambiente: `python tools/pack_arduino.py <dir> --endpoint HOST:PORT --roots RAIZES.pem`.
- **Guardar** a serial de cada prova e o log da Borda do mesmo intervalo, com a hora UTC de cada passo.
- **No fim**, cada placa volta ao que tinha: o app antigo gravado de novo, `verify_flash`, e online como antes.

### Arduino-ESP32 (T42.2)

Compilar e gravar a primeira versão por cabo, o exemplo `Ota` com a chave e a versão (`arduino_build.py` grava só o
bootloader, a tabela, o `otadata` e o app nos lugares da tabela do SDK, nunca a partição `devui`):

```
python tools/arduino_build.py --example Ota --fqbn esp32:esp32:esp32 --endpoint HOST:PORT --roots RAIZES.pem \
    --wifi-from <sdkconfig.local> --out C:\bwf\e2-ard --upload COMxx
```

com `CHAVE_FIRMWARE` e `VERSAO "0.1.0"` editados no sketch da cópia (`<out>/sketch/Ota/Ota.ino`) antes do
`--upload`; a versão seguinte (`VERSAO "0.1.1"`) sai do mesmo comando sem `--upload`, e o arquivo a publicar é o
`<out>/out/Ota/esp32_esp32_esp32/Ota.ino.bin` (o app, não o `merged`). O C3: `--fqbn esp32:esp32:esp32c3`.

| # | Prova | Como | O que tem de aparecer | Controle |
|---|---|---|---|---|
| A1 | OTA bom | `devui firmware publish Ota.ino.bin --chip esp32`, `rollout --release N --device ID` | serial: `oferta ... aceita`, as fases `baixando` e `pronta` com o heap, o reinício; no boot da nova, `estado da imagem: pendente (espera a confirmação)`; 60 s depois do `HELLO_ACK`, `a imagem nova está saudável`, `aplicada` no portal e `FW_RELEASE` no `HELLO` | a versão do `HELLO` passa a 0.1.1 e o uptime cai (lição 7) |
| A2 | Veneno que cai depois do boot, com a sobrescrita | publicar o `veneno_arduino` (abaixo) e implantar na placa da A1 | `VENENO\|arduino\|...\|estado=pendente\|biblioteca=sim`, o `abort()` 20 s depois, e no boot seguinte a imagem anterior: `FW_STATUS revertida` (18) e a release suspensa (`recusou` 7 se for oferecida de novo) | A3 |
| A3 | O mesmo veneno sem a sobrescrita (o controle da T42.2) | publicar o `veneno_arduino` compilado com `-DVENENO_SEM_DEVUI` | `estado=valida` já na primeira linha (o core confirmou no boot) e o laço de `abort()` para sempre: **não reverte** | é o que a A2 evita; recuperar por cabo (`--upload` da 0.1.0 e `esptool erase_region 0xe000 0x2000`, o `otadata`) |
| A4 | Assinatura errada | o mesmo método da T41.1 (um byte da assinatura do artefato trocado, offsets 96 a 159 do cabeçalho) | `falhou` 6 antes de qualquer `esp_ota_begin`; o slot inativo com o mesmo SHA-256 antes e depois (`esptool read_flash` do `ota_1`); a placa segue na 0.1.0 | o artefato sem a troca aplica |
| A5 | Queda de rede no meio | desligar o AP com ~40 % baixados | `falhou` 1 (rede) ou 3 (prazo), e a placa segue online na 0.1.0 depois de reconectar; o freio conta 1 | uma terceira queda seguida suspende a release (D-OTA23) |
| A6 | Heap com as duas sessões TLS | as linhas `ota: fase ..., heap livre ..., mínimo ..., maior bloco ...` de cada fase, na A1, no ESP32 nº 2 (sem PSRAM) e no C3 | o mínimo durante `baixando` e o maior bloco; a estimativa do guia é ~50 KB a menos que online | o mesmo com a receita do [ESP32 sem PSRAM](../../../docs/esp32-sem-psram.md): o mínimo sobe |

O veneno: copie `veneno_arduino/veneno_arduino.ino` e o `partitions.csv` do SDK (`ports/esp-idf/devui/partitions.csv`)
para uma pasta `veneno_arduino`, troque `WiFi.begin("rede", "senha")` e `CHAVE_FIRMWARE`, e compile com o pacote da
teste:

```
arduino-cli compile -b esp32:esp32:esp32 --library <dir>/ThingFace --build-path C:\bwf\e2-ven veneno_arduino
arduino-cli compile -b esp32:esp32:esp32 --build-property "compiler.cpp.extra_flags=-DVENENO_SEM_DEVUI" \
    --build-path C:\bwf\e2-ven-sem veneno_arduino
```

Antes de publicar, confira no ELF qual `verifyRollbackLater` entrou (`xtensa-esp32-elf-nm -l`): o da biblioteca
(`T`, `devui_ota_arduino.c`) no veneno da A2, o fraco do core (`W`, `esp32-hal-misc.c`) no da A3. Visto no build de
14/11.

### ESP8266 (T43.4)

O ESP-12F no layout 4m1m a 160 MHz, com a biblioteca de teste, o exemplo `Ota` e as opções de medição. O
`platformio.ini` do projeto:

```ini
[env:e2]
platform = espressif8266@4.2.1
board = esp12e
framework = arduino
board_build.ldscript = eagle.flash.4m1m.ld
board_build.f_cpu = 160000000L
monitor_speed = 115200
lib_deps = symlink://../lib/ThingFace
build_flags = -DUMM_INFO -DUMM_STATS_FULL -DDEVUI_8266_LOG_LEVEL=2 -DDEVUI_MEASURE_LOG
    -DCHAVE_FIRMWARE=\"<hex>\" -DVERSAO=\"0.1.0\"
```

Gravar **só o app** em 0x0, nunca a flash inteira (o setor 0x3FA000 é a identidade):
`python -m esptool --chip esp8266 -p COMxx -b 460800 write_flash 0x0 .pio/build/e2/firmware.bin`, e **apertar o reset
depois** (a placa que sai do esptool fica no modo de gravação, e o `Updater` recusa com `UPDATE_ERROR_BOOTSTRAP`).
Antes da primeira prova, guarde a imagem que a placa tinha (`read_flash 0x0 0x100000`) para a volta. A release:
`devui firmware publish firmware.bin --chip esp8266 --version 0.1.1`.

| # | Prova | Como | O que tem de aparecer | Controle |
|---|---|---|---|---|
| B1 | OTA bom (a placa-piloto) | `rollout --release N --device ID` | serial: `oferta ... aceita`, `fase baixando` com o heap, a medida do Ed25519 duas vezes (`medida: Ed25519 do firmware ... us`, ~140 ms), `fase pronta`, o reinício; a imagem nova com a 0.1.1 no `HELLO` e `aplicada` no portal no primeiro `HELLO_ACK`, sem os 60 s | o `HELLO` com a versão nova e o uptime zerado; a Borda mostra os `FW_WANT` de 1.008 B |
| B2 | Assinatura errada | o artefato com um byte da assinatura trocado (como na A4) | `falhou` 6 com o primeiro pedaço; nenhum `Update.begin` (o espaço livre com o mesmo SHA-256 antes e depois: `read_flash` de `[FS_start - tamanho, FS_start)`, 0x29b000 a 0x300000 para 400 KB); depois de um reinício a placa segue na 0.1.0 | o mesmo artefato sem a troca aplica (B1); no PC, `test_8266_bad_signature` |
| B3 | Rebaixamento | depois da B1 (o piso da placa é a `security_version` da 0.1.1), implantar uma release mais velha, de `security_version` menor | a nuvem não oferece (o `FW_SECURITY_VERSION` do `HELLO` está acima); se oferecer, `recusou` 5 | no PC, `test_refusals` e `test_confirm` (`2:5`) e os vetores do envelope (`rebaixamento`) |
| B4 | Layout 4m3m | gravar o mesmo sketch com `eagle.flash.4m3m.ld` (o setor do SDK continua em 0x3FA000) | `FW_SPACE` 0 no `HELLO`; a nuvem não oferece, ou a placa recusa com `recusou` 6 (`espaco`) | no PC, `test_ota8266` (`ota_space` do 4m3m); voltar ao 4m1m no fim |
| B5 | Queda de rede no meio, retomando pelo offset | desligar o AP com ~40 % baixados, por menos de 30 s, e religar | sem `falhou`: depois do `HELLO_ACK` da conexão nova, um `FW_WANT` com o `OFFSET` onde parou (log da Borda), e o download segue até `pronta` e `aplicada` | 30 s com o enlace de pé e sem bytes novos dão `falhou` 3 (`prazo`); no PC, `test_channel` |
| B6 | Queda de energia antes do `end` | cortar a alimentação com ~50 % baixados | no boot seguinte, `FW_LAST` e `FW_STATUS` `falhou` 16 (`interrompido`), a placa na 0.1.0, o freio em 1; a release é aceita de novo | no PC, `test_interrupted_and_brake` |
| B7 | Queda de energia depois do `end`, antes do reinício | o interruptor "ocupado" ligado (o `on_ready` adia), cortar a alimentação com a fase `pronta` | o comando do `eboot` (na memória do RTC) se perde: a placa sobe na 0.1.0 e manda `falhou` 16, não `revertida` | no PC, `test_8266_not_copied` |
| B8 | Queda de energia **durante a cópia do `eboot`** (medir e registrar) | primeiro, medir a cópia: o tempo do `reiniciando` até a primeira linha da imagem nova, menos um boot comum; depois, cortar a alimentação em 0,5 s, 1 s, 2 s e na metade do tempo medido, uma tentativa de cada | registrar, por tentativa: a placa volta na velha, na nova, em laço ou muda (sem serial); e se a identidade sobreviveu (o `device_id` depois da recuperação) | a recuperação por cabo (`write_flash 0x0` da imagem guardada) devolve a placa com a mesma identidade; o resultado entra no guia (`docs/ota.md`, a tabela do ESP8266) |
| B9 | Medidas | nas provas acima | a vazão contra a Borda real com a janela de 1, 2 e 4 pedaços (`window` nas opções: 1008, 2016, 4032); o heap mínimo e o maior bloco durante o download, com o SDK; a folga da pilha da `cont` (o `stack_slack` do `HELLO`) depois das duas verificações; o maior intervalo do `loop()` durante a releitura (~0,45 s para 400 KB a 160 MHz) | a de 400 KB leva perto de 4 vezes a de 100 KB |

**Cuidados:** o heap do ESP8266 online com o SDK fica perto de 19 KB livres no portão; o OTA tira 4,4 KB estáticos e o
`Updater` mais 4 KB durante o download. Se o maior bloco cair abaixo do que um registro TLS de 4 KB pede, o TLS do SDK
cai no meio: é o que a B9 mede antes de levar o OTA ao portão. As duas tabelas que o core põe na DRAM (as constantes do
Monocypher, 1.828 B, e a lista de pontos de ordem pequena do `devui_fw.c`, 224 B) podem ir para a flash (`PROGMEM`) se
a medida pedir. Desde 30/12/2026, 1.600 B das primeiras estão na flash (`tools/pack_arduino.py`, `MONOCYPHER_FLASH`); a
lista continua na RAM, porque é lida byte a byte.

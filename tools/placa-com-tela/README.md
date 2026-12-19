# Placa com tela: o teste do SDK num produto com tela

Um produto de verdade, numa placa de verdade, para testar o SDK onde a memória é curta: uma CYD (ESP32-2432S028, sem
PSRAM) com LVGL 9.5 e uma tela de configuração como a de um produto (o QR de Wi-Fi da rede da placa, o QR do cadastro, a
faixa dos passos e o aviso do alto). O firmware compila o SDK **desta árvore**, e a serial faz o papel da câmera e do
dedo. Uma segunda placa ESP32, se houver, faz o papel do celular: entra na rede da placa e usa a página dela como o
celular usa. Use sempre que mudar o SDK num ponto que um produto com tela sente: o Wi-Fi pelo celular, o pareamento, a
conexão com pouca memória.

| Pasta | O que é |
|---|---|
| `firmware/` | a placa com tela (PlatformIO, core Arduino 3.3.12 do pioarduino, LVGL, TFT_eSPI): `sdk_pio.py` empacota o SDK deste checkout a cada compilação |
| `celular/` | o "celular falso" (PlatformIO, ESP32-S3, C6 ou ESP32): Wi-Fi e HTTP, sem o SDK |
| `roteiro.py` | os cenários, repetidos quantas vezes se quiser, com as conferências e um resumo |
| `seriais.py` | as portas seriais lidas em threads, com o tempo de cada linha |

## Montar

Compile e grave pelo PowerShell (a plataforma pioarduino recusa o Git Bash; chamado pelo `powershell.exe` de dentro do
Git Bash, o `esptool` fica preso na porta):

```
cd tools\placa-com-tela\firmware
& "$env:USERPROFILE\.platformio\penv\Scripts\python.exe" -m platformio run -t upload --upload-port <porta da placa>
cd ..\celular
& "$env:USERPROFILE\.platformio\penv\Scripts\python.exe" -m platformio run -e s3 -t upload --upload-port <porta do celular>
```

A tabela de partições é a do SDK: gravar por cima de outro firmware com ela não apaga a identidade da placa (a partição
`devui`). A primeira compilação baixa o LVGL e o TFT_eSPI; uma flag nova no `platformio.ini` recompila tudo.

### O ambiente `cyd-tls`: o TLS com buffers dinâmicos

O `cyd-tls` é a mesma placa com a [receita do ESP32 sem PSRAM](../../docs/esp32-sem-psram.md): o mbedTLS do core
recompilado com buffers dinâmicos (o SDK online custa ~45 KB de RAM de 8 bits em vez de ~82 KB). O `custom_sdkconfig`
troca as bibliotecas do core **dentro do diretório do PlatformIO**: compile o `cyd-tls` só num diretório dele, com o
pioarduino 6.2.0 exato, e nunca o `cyd` nesse diretório:

```
python -m venv $HOME\pio-placa-tela\penv
$HOME\pio-placa-tela\penv\Scripts\pip download pioarduino==6.2.0 --no-deps -d dl     # SHA-256 12e251cd...804f
$HOME\pio-placa-tela\penv\Scripts\pip install --no-deps -r ..\..\arduino\platformio\penv.txt dl\pioarduino-6.2.0-py3-none-any.whl
$env:PLATFORMIO_CORE_DIR = "$HOME\pio-placa-tela"
$HOME\pio-placa-tela\penv\Scripts\python -m platformio run -e cyd-tls -t upload --upload-port <porta da placa>
```

A primeira compilação recompila o core (9 min num PC de 16 núcleos). Mudar o `platformio.ini` faz o PlatformIO limpar
a pasta de build dos **outros** ambientes também: guarde o `firmware.elf` de uma prova que travou antes de compilar
outro ambiente (sem ele, a pilha do travamento não se decodifica).

O firmware sobe com o log do SDK em INFO (`-DDEVUI_ARDUINO_LOG_LEVEL=3`) e com a medida de cada abertura da conexão
(`-DCONFIG_DEVUI_MEASURE_LOG=1`: dns+tcp, cadeia, tls+upgrade, hello). Com `PLACA_TELA_PROJECT_KEY=pk_...` no ambiente,
a placa vira a de um produto (sem página embutida).

## Rodar

```
python roteiro.py --placa <porta> --celular <porta> --wifi C:\caminho\rede.txt --rodadas 5
python roteiro.py --placa <porta> --wifi C:\caminho\rede.txt --cenario serial --rodadas 3
python roteiro.py --placa <porta> --celular <porta> --wifi C:\caminho\rede.txt --cenario senha-errada
python roteiro.py --placa <porta> --celular <porta> --wifi C:\caminho\rede.txt --parear --telas
```

O `--wifi` é um arquivo com as linhas `ssid=` e `senha=` de uma rede de 2,4 GHz com internet; a senha nunca vai para o
log (ela sai como `<senha>`). Os cenários: `celular` (a segunda placa entra na rede da placa, passa pelo teste de
conectividade, lista as redes e manda a rede escolhida pela página), `serial` (a rede pela serial da placa, pelo
`DevUIWifi.join`, o mesmo teste da página, sem celular), `senha-errada` (primeiro a errada, depois a certa) e
`rede-inexistente` (uma rede que não existe: "não respondeu" em ~30 s). Cada rodada começa do zero (`ZERAR`: sem Wi-Fi
e com identidade nova, sem dono) e confere:

- a placa: a rede dela abre sozinha; TRYING, CONNECTED (o IP), JOINED (a nuvem) e CLOSED, nessa ordem; sem
  `NO_INTERNET`;
- a tela, linha a linha (`@tela`): "Testando <rede>..." no TRYING, "Wi-Fi ok: conectando ao ThingFace..." no IP, o
  cartão do cadastro (QR do link, passo 2) já no JOINED, e não 10 s depois;
- a página do celular (`@estado`): o passo 3 ("Conectando ao ThingFace") e "pronto", nunca "sem internet";
- e anota o que falhou no TLS (`mbedtls_ssl_handshake returned ...`), a RAM de 8 bits no IP e o mínimo dela.

`--parear` espera alguém abrir o link de pareamento que o roteiro mostra (até 5 min, numa conta de teste) e confere a
tela final; `--telas` grava a tela da placa em PNG nos passos principais (uns 30 s cada, pela serial).

O log de cada execução, com as duas seriais e o tempo de cada linha, fica em `--saida` (padrão `saida/`, fora do git).

## A placa pela serial (115200)

Comandos: `STATUS`, `TELA` (a tela em RGB565 hexadecimal; o `roteiro.py` monta o PNG), `WIFI ABRIR|FECHAR|ESQUECER`,
`SSID=<rede>` e depois `SENHA=<senha>` (a rede escolhida, pelo `DevUIWifi.join`), `RESET` (reset de fábrica da nuvem),
`ZERAR` (reset de fábrica com a placa ainda online, para a nuvem saber e a placa não ficar órfã na conta que a
pareou; depois esquece o Wi-Fi e reinicia), `REINICIAR` e `LASTRO <KB>`.

O **lastro** prende memória no boot, em blocos de 2 KB, para a placa ficar com o heap de um produto mais pesado (um
produto com OTA, banco e fila gasta dezenas de KB a mais que este firmware). Ele fica na NVS e vale do próximo boot
em diante; `LASTRO 0` tira.

Cada evento sai numa linha que começa com `@` (`@ap`, `@wifi`, `@sta`, `@nuvem`, `@par`, `@dono`, `@tela`, `@heap`,
`@status`, `@cmd`), inteira: o log do ESP-IDF e o do firmware passam pela mesma trava.

**Texto nulo derruba a placa.** Sem memória, a concatenação de `String` do Arduino falha e o `c_str()` devolve
`nullptr`; passado ao `printf("%s")` ou ao `lv_label_set_text`, é um `LoadProhibited` no `strlen` (visto aqui, com a
RAM de 8 bits no fim durante o TLS da nuvem). Todo texto da tela e da serial passa pelo `texto()` do `config.h`.

**Meça a RAM de 8 bits**, que é a que o TLS usa (`heap_caps_get_free_size(MALLOC_CAP_8BIT)`, o `livre8` das linhas
`@heap` e `@status`): o `ESP.getFreeHeap()` soma uns 40 KB de IRAM que só aceitam acessos de 32 bits e que nenhum
buffer do TLS usa.

## O celular falso pela serial (115200)

`ENTRAR <rede> <senha>`, `SAIR`, `PORTAL` (o teste de conectividade de um Android, que deve cair na página da placa),
`PAGINA`, `REDES`, `ATUALIZAR`, `SSID=` e `SENHA=` (o formulário da página, com o cabeçalho `X-Devui-Wifi`) e
`ACOMPANHAR 0|1` (o `/api/estado` nos intervalos da página: 1 s tentando, 3 s sem internet). Ele imprime `@cel ...` e
`@estado <JSON>` a cada mudança. O PC não faz esse papel: com o Wi-Fi do PC na rede da placa, o PC perde a internet.

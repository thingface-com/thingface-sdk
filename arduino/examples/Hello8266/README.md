# Olá mundo no ESP8266 (F2)

O "olá mundo" do §6.3 do escopo no ESP8266, igual ao `Hello` do ESP32 a não ser pelo cabeçalho do Wi-Fi
(`ESP8266WiFi.h`): o dispositivo devolve à página o que ela manda. A página é a do `Hello`, que o empacotador copia
para a pasta do exemplo (`tools/pack_arduino.py`, `SIBLINGS`) junto com o `devui_bundle.h`; no ESP8266 o bundle vai
para a flash (`PROGMEM`). O `loop()` fica vazio: o SDK roda numa função recorrente do core, depois de cada volta do
`loop()` e dentro de cada `delay()` e `yield()` do sketch.

Este é o caminho inteiro, da placa na caixa ao eco na página, pelo PlatformIO (passos 1 a 7) ou pelo Arduino IDE (no
fim). O que o ESP8266 tem de diferente do ESP32 (os limites do perfil "8266", onde fica a chave, o relógio da CPU) está
em [O SDK no ESP8266](../../../docs/esp8266.md) e no `README.md` da biblioteca, seção ESP8266.

## 1. O que você precisa

- Uma placa ESP8266 com 4 MB de flash: NodeMCU ou outra com ESP-12E/ESP-12F, ligada pela USB (um conversor CH340 ou
  CP2102 na placa). No Windows, a porta aparece no Gerenciador de Dispositivos como `USB-SERIAL CH340 (COMn)` ou
  `Silicon Labs CP210x (COMn)`; no Linux, `/dev/ttyUSB0`; no macOS, `/dev/cu.usbserial-*`. É a `PORTA` dos comandos.
- O PlatformIO Core (o comando `pio`; instalação em <https://docs.platformio.org/en/latest/core/installation/>) ou o
  Arduino IDE 2 (no fim desta página). Não é preciso git, Python à parte nem CMake: a biblioteca vem do registro.
- Uma rede Wi-Fi de 2,4 GHz (o ESP8266 não fala 5 GHz) e uma conta no portal da nuvem.

## 2. Criar o projeto do PlatformIO

Crie a pasta `hello8266` e, nela, o arquivo `platformio.ini` com este conteúdo:

```ini
[env:hello8266]
platform = espressif8266@4.2.1          ; o core Arduino do ESP8266 3.1.2
board = nodemcuv2                       ; NodeMCU, ESP-12E: 4 MB de flash
framework = arduino
board_build.ldscript = eagle.flash.4m1m.ld   ; 4 MB com sistema de arquivos: a chave fica no setor 0x3FA000
board_build.f_cpu = 160000000L          ; 160 MHz: recomendado (a abertura do TLS leva metade do tempo)
monitor_speed = 115200                  ; a velocidade em que o SDK escreve na serial
lib_deps = thingface-com/ThingFace@^1.32.2   ; a biblioteca, do registro do PlatformIO
```

O dono da biblioteca é `thingface-com`, com o hífen. Existe outra, `ThingfaceClient`, que não é do ThingFace.

## 3. Baixar a biblioteca e pegar o exemplo

Dentro da pasta `hello8266`:

```
pio pkg install
```

A saída diz `ThingFace@<versão> has been installed!`. A biblioteca já vem apontada para a nuvem de produção,
`gw-v1.thingface.com:443`, com as raízes de confiança dela; não é preciso configurar nada. No ESP8266 as raízes ficam no
firmware, e trocar de nuvem ou de raízes pede gravar a placa de novo.

Copie o sketch do exemplo para o projeto. No Linux, no macOS ou no Git Bash:

```
mkdir -p src
cp .pio/libdeps/hello8266/ThingFace/examples/Hello8266/Hello8266.ino src/
cp .pio/libdeps/hello8266/ThingFace/examples/Hello8266/devui_bundle.h src/
```

No PowerShell:

```
$exemplo = ".pio/libdeps/hello8266/ThingFace/examples/Hello8266"
New-Item -ItemType Directory -Force src
Copy-Item $exemplo/Hello8266.ino, $exemplo/devui_bundle.h src/
```

Abra `src/Hello8266.ino` e troque `WiFi.begin("rede", "senha")` pelo nome e pela senha da sua rede.

## 4. Compilar

```
pio run
```

Na primeira vez, o PlatformIO baixa a plataforma `espressif8266` 4.2.1 e o toolchain (alguns minutos); depois, a
compilação leva menos de um minuto e termina com `[SUCCESS]`, com uns 30 KB de RAM e 400 KB de flash.

## 5. Gravar e abrir a serial

Com a placa na USB:

```
pio run -t upload -t monitor --upload-port PORTA --monitor-port PORTA
```

Ele grava (`Hash of data verified.`), reinicia a placa e abre o monitor serial a 115200 (para sair, `Ctrl+C`). Com uma
placa só na USB, as duas opções de porta podem ficar de fora.

## 6. Pegar o código de pareamento

Em alguns segundos, com a placa na rede e a nuvem tendo o código, o monitor mostra:

```
W devui: DNS: gw-v1.thingface.com recusado pelo lwIP (-6)
...
devui: pair code K7Q2-M9XD ttl=597
```

- A linha `DNS: ... recusado pelo lwIP` (uma ou algumas) vem antes de o Wi-Fi subir: é a placa tentando a nuvem antes
  de ter rede. É normal; ela tenta de novo sozinha quando o IP chega.
- `pair code K7Q2-M9XD` é o código (o seu é outro), e `ttl` diz quantos segundos ele ainda vale. A placa troca por um
  novo sozinha antes de vencer, e cada código sai uma vez na serial (o formato está no
  [exemplo do LED](../../../docs/exemplo-led.md), seção "A linha do código na serial").
- Abrir o monitor depois não reinicia a placa (no CH340 e no CP2102 das NodeMCU, a porta aberta não mexe no reset):
  se o código já passou, aperte o botão **RST** da placa com o monitor aberto. A placa já tem a rede gravada no sketch e
  volta com o código em alguns segundos.
- Nada aparece, ou só caracteres estranhos? O monitor precisa estar a 115200 (`monitor_speed`); os caracteres
  estranhos logo no boot são da ROM do ESP8266, a 74880, e podem ser ignorados.

## 7. Parear e ver o eco

1. Abra `https://app.thingface.com/parear?c=K7Q2M9XD`, com o seu código sem o hífen, e entre na sua conta. O portal
   mostra o código do link e pede que você marque **O meu dispositivo mostra este mesmo código**: confira com a linha
   do passo 6 e clique em **Continuar**. Também dá para ir em **Dispositivos**, clicar no **+** (**Parear um
   dispositivo**) e digitar o código.
2. Dê um nome à placa e clique em **Parear**. Se o portal abrir **Confirme que é você**, digite a senha da conta (e, se
   ela tiver o app autenticador ligado, o código dele) e clique em **Confirmar**: parear é uma ação de segurança, e o
   portal pede a senha de novo quando a entrada não é recente.
3. Em **Dispositivos**, clique no nome da placa (se o cartão ainda disser **Offline**, a placa está reconectando:
   recarregue em alguns segundos). A página dela mostra, numa moldura, a interface do exemplo, com
   `Estado: online`. Troque o texto da caixa e clique em **Enviar**: a linha `Eco:` mostra o que a placa devolveu.

Para tirar a placa da conta: na página do dispositivo, **Ajustes do dispositivo**, **Remover da minha conta**,
**Desvincular**, e confirme no diálogo. Apagar a flash inteira apaga também a
identidade da placa, e ela volta com um `device_id` novo, para parear de novo.

## Pelo Arduino IDE

1. Em **Arquivo > Preferências**, em **URLs adicionais para o Gerenciador de Placas**, acrescente
   `https://arduino.esp8266.com/stable/package_esp8266com_index.json`. Em **Ferramentas > Placa > Gerenciador de
   Placas**, instale **esp8266** na versão **3.1.2**.
2. Instale a biblioteca: em **Ferramentas > Gerenciar Bibliotecas**, procure por **ThingFace** e instale a de autor
   ThingFace (a `ThingfaceClient` é outra). Ela entrou no catálogo em 28/12/2026; se a busca ainda não a mostrar, baixe o `.zip`
   no [repositório da biblioteca](https://github.com/thingface-com/thingface-arduino) (**Code > Download ZIP**) e use **Sketch > Incluir Biblioteca >
   Adicionar biblioteca .ZIP**.
3. Abra **Arquivo > Exemplos > ThingFace > Hello8266** e troque a rede no `WiFi.begin`.
4. Em **Ferramentas**: **Placa** "NodeMCU 1.0 (ESP-12E Module)", **Flash Size** "4MB (FS:2MB OTA:~1019KB)" (o padrão;
   um layout sem sistema de arquivos é recusado), **CPU Frequency** "160 MHz" e a **Porta** da placa.
5. Clique em **Carregar**, abra o **Monitor Serial** a **115200** e siga dos passos 6 e 7.

## Mudar a página, ou apontar para outra nuvem

Os dois pedem o repositório do SDK (`git clone https://github.com/thingface-com/thingface-sdk.git`) e Python 3:

- **A sua página:** `python tools/devui.py pack <a sua pasta web> <projeto>/src/devui_bundle.h` escreve o `devui_bundle.h` do
  projeto ([Referência da CLI](../../../docs/cli.md#devui-pack)). A biblioteca continua sendo a do registro.
- **Outra nuvem** (um ambiente de teste ou um self-host): `python tools/pack_arduino.py ../lib --endpoint HOST:PORT --roots
  ARQUIVO.pem` monta uma biblioteca apontada para ela, em `lib/ThingFace`; no `platformio.ini`, troque o `lib_deps` por
  `symlink://../lib/ThingFace`. Sem as raízes certas, a placa não conecta nunca.

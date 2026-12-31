# Do zero ao LED no celular

Você vai ligar uma placa à internet e acender o LED dela pelo celular, de qualquer lugar. São três arquivos curtos: um diz o que
a placa tem, um é o programa e um é a página.

O guia serve para o **Arduino IDE**, o **PlatformIO** e o **ESP-IDF**. Os passos são os mesmos; onde um muda, há uma parte para
cada um. Escolha o que você já usa. Se for o primeiro, comece pelo Arduino IDE.

## O que você precisa

- **Uma placa** ESP32, ESP32-S3, ESP32-C3, ESP32-C6 ou ESP8266, com 4 MB de flash ou mais. As placas de desenvolvimento comuns têm.
- **Um cabo USB de dados.** Cabo só de carga não serve: a placa liga, mas o computador não a vê.
- **Uma rede Wi-Fi de 2,4 GHz** com internet. Essas placas não enxergam redes de 5 GHz.
- **Uma conta grátis** no ThingFace: crie em <https://app.thingface.com>.
- **O programa de gravação já instalado:**
  - Arduino IDE 2, com o pacote de placas **esp32** 3.3 ou, para o ESP8266, **esp8266** 3.1.2;
  - ou PlatformIO Core 6.2 ou mais novo;
  - ou ESP-IDF 5.5.5.

## 1. Os três arquivos

### O que a placa tem: `luz.json`

A sua placa tem uma luz, que está acesa ou apagada. É só isso que você escreve:

```json
{
  "format": 2,
  "name": "luz",
  "version": 1,
  "fields": [
    {"name": "acesa", "type": "bool", "set": "operator"}
  ]
}
```

Este arquivo se chama **esquema**. `bool` é um valor de sim ou não. `"set": "operator"` deixa a página mudar o valor; sem essa
parte, ela só o mostra.

### O programa

**No Arduino IDE e no PlatformIO**, em C++:

```cpp
#include <WiFi.h>              // no ESP8266: ESP8266WiFi.h
#include <ThingFace.h>
#include "devui_bundle.h"      // gerado: a sua página
#include "luz.h"               // gerado: o seu esquema

const int LED = 2;

void setup() {
  pinMode(LED, OUTPUT);
  WiFi.begin("nome-da-rede", "senha-da-rede");
  thing.begin(DEVUI_BUNDLE);
}

void loop() {
  digitalWrite(LED, thing.acesa);   // o celular pode ter mudado
  thing.loop();
}
```

**No ESP-IDF**, em C, no `main/main.c`:

```c
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "protocol_examples_common.h"
#include "luz.h"               /* gerado: o seu esquema */

#define LED GPIO_NUM_2

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(example_connect());    /* o Wi-Fi */

    gpio_reset_pin(LED);
    gpio_set_direction(LED, GPIO_MODE_OUTPUT);
    ESP_ERROR_CHECK(luz_begin(&luz, NULL));

    for (;;) {
        gpio_set_level(LED, luz.acesa);    /* o celular pode ter mudado */
        luz_loop(&luz, 20);                /* atende os pedidos e dorme até 20 ms */
    }
}
```

No Arduino IDE são duas linhas de diferença: não há `devui_bundle.h`, e o `begin` leva a chave do seu produto. O portal entrega o programa assim, no passo 3.

Repare no que **não** está aí: receber mensagem, ler JSON, responder, avisar as outras telas. `thing.acesa` é uma variável. Quando
alguém toca no celular, ela muda; quando ela muda, todas as telas abertas mostram.

**O pino do LED muda com a placa:**

| Placa | No programa |
|---|---|
| ESP32 DevKit | `LED = 2`, como está. A DevKitC original não tem LED: ligue um no pino 2, com um resistor de 220 Ω |
| ESP32-S3, C3 e C6, no Arduino IDE ou no PlatformIO | `LED = LED_BUILTIN`. Se nada acender numa S3, ligue um LED comum num pino livre: em algumas versões da placa o LED fica em outro pino |
| NodeMCU (ESP8266) | `LED = 2`, e `!thing.acesa` no lugar de `thing.acesa`: o LED dela acende ao contrário |
| ESP32-S3, C3 e C6, no ESP-IDF | o LED dessas placas é RGB e pede outro código: para começar, ligue um LED comum num pino livre |

### A página: `web/index.html`

```html
<!doctype html>
<html lang="pt-BR">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Luz</title>
<link rel="stylesheet" href="/_devui/lib/thingface-ui@1/thingface-tokens.css">
<link rel="stylesheet" href="/_devui/lib/thingface-ui@1/thingface-ui.css">
</head>
<body>
<main class="tf-page">
  <h1 class="tf-title">Luz</h1>
  <label class="tf-row">Acender <input type="checkbox" role="switch" class="tf-switch" tf="acesa"></label>
  <p>Agora: <strong tf="acesa" tf-true="acesa" tf-false="apagada">esperando a placa</strong></p>
</main>
<script type="module">
  import { connect } from '/_devui/v1.js';
  import luz from './luz.js';      // gerado: o seu esquema
  await connect(luz);
</script>
</body>
</html>
```

`tf="acesa"` liga o elemento ao campo `acesa`. Na chave, mostra e muda. No texto, só mostra. Os dois `<link>` são opcionais: dão à
página [as cores do ThingFace](aparencia.md), no tema claro e no escuro.

## 2. Montar o projeto

### Arduino IDE

1. Em **Ferramentas > Gerenciar Bibliotecas**, procure por **ThingFace** e instale a de autor ThingFace, versão 1.33.0 ou mais nova.
2. Crie no computador uma pasta chamada `web` e salve nela a página, com o nome `index.html`.

O programa e o `luz.json` ainda não: o portal entrega os dois prontos no passo 3.

### PlatformIO

Numa pasta nova, crie o `platformio.ini`:

```ini
[env:esp32dev]
platform = https://github.com/pioarduino/platform-espressif32/releases/download/55.03.312-1/platform-espressif32.zip
board = esp32dev
framework = arduino
board_build.partitions = .pio/libdeps/esp32dev/ThingFace/extras/partitions.csv
monitor_speed = 115200
lib_deps = thingface-com/ThingFace
```

Ponha o programa em C++ em `src/main.cpp`, o `luz.json` na raiz e a página em `web/index.html`. Troque o nome e a senha da rede.

Para outra placa da família ESP32, troque só o `board` (por exemplo, `esp32-s3-devkitc-1`); o nome entre colchetes pode ficar. Para o
ESP8266, a plataforma e a flash são outras: copie o `platformio.ini` do
[`Hello8266`](../arduino/examples/Hello8266/README.md#2-criar-o-projeto-do-platformio).

### ESP-IDF

No terminal do ESP-IDF:

```sh
idf.py create-project luz
cd luz
idf.py add-dependency "thingface/devui"
```

Apague o `main/luz.c` que o comando criou e ponha o programa em C em `main/main.c`, o esquema em `main/luz.json` e a página em
`main/web/index.html`. Depois, deixe assim estes três arquivos:

**`main/CMakeLists.txt`**

```cmake
idf_component_register(SRCS "main.c"
                       PRIV_REQUIRES nvs_flash esp_netif esp_event esp_driver_gpio)
devui_add_schema(luz.json)
devui_add_bundle(web)
```

O `devui_add_schema` gera o código do esquema; o `devui_add_bundle` põe a página no firmware.

**`main/idf_component.yml`**: acrescente às dependências o Wi-Fi dos exemplos do ESP-IDF.

```yaml
dependencies:
  thingface/devui: "*"
  protocol_examples_common:
    path: ${IDF_PATH}/examples/common_components/protocol_examples_common
```

**`sdkconfig.defaults`**, na raiz, com a sua rede:

```
CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="managed_components/thingface__devui/partitions.csv"
CONFIG_ESP_MAIN_TASK_STACK_SIZE=5120
CONFIG_EXAMPLE_WIFI_SSID="nome-da-rede"
CONFIG_EXAMPLE_WIFI_PASSWORD="senha-da-rede"
```

A linha `STACK_SIZE` dá mais memória ao `app_main`: com o padrão do ESP-IDF, sobra pouco para o seu código.

## 3. Gerar o código

Do `luz.json` saem dois arquivos: `luz.h`, para a placa, e `luz.js`, para a página. Você nunca edita nenhum deles.

A página fica em lugares diferentes. No PlatformIO e no ESP-IDF, vai gravada na placa, junto com o programa. No Arduino IDE, fica na nuvem: para trocá-la, você
publica de novo, sem gravar a placa.

**PlatformIO e ESP-IDF:** não há nada a fazer. A compilação gera tudo, e de novo quando o `luz.json` ou a página mudam. Vá para o passo 4.

**Arduino IDE:** o portal publica a página e entrega o resto num `.zip`. Você não instala mais nada. Faça no computador:

**Preparar a conta e o produto,** uma vez só:

1. Entre em <https://app.thingface.com>. No canto superior direito, abra **Minha conta** e escolha **Conta**. Em **Habilitações**, clique em
   **Pedir Desenvolvedor** e aceite os termos. É grátis e vale na hora.
2. Abra <https://console.thingface.com>. Em **Produtos**, clique em **Criar produto** e dê um nome a ele, como "Luz". Depois, abra-o.

**Montar o esquema, publicar a página e baixar:**

3. Na aba **Esquema** do produto, clique em **Montar o esquema**, escreva o nome `luz` e clique em **Montar**.
4. Em **Estado**, clique em **Campo**. O nome é `acesa`; em **O que é**, deixe **Sim ou não**; em **Quem pode mudar**, escolha **Operador**. Clique
   em **Concluir**. É o mesmo `luz.json` do passo 1, sem escrever JSON.
5. Clique em **Baixar para o Arduino**. Em **Escolher a pasta**, aponte a sua pasta `web` e clique em **Publicar a página**.
6. Deixe marcado **Primeira vez** e clique em **Baixar luz.zip**.

**Pôr no Arduino IDE:**

7. Descompacte o `luz.zip` na pasta dos seus sketches, que costuma ser `Documentos/Arduino`. Confira se não ficou uma pasta `luz` dentro da outra.
8. Abra o `luz.ino`. Ele é quase o programa do passo 1: troque `"rede"` e `"senha"` pelos do seu Wi-Fi e acrescente as três linhas do LED: a
   `const int LED = 2;`, antes do `setup`; o `pinMode`, no `setup`; e o `digitalWrite`, no começo do `loop`. A linha do `thing.begin` já vem certa,
   com a chave do seu produto (`pk_...`).
9. **Só na família ESP32:** escolha **Ferramentas > Partition Scheme > "Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)"** e deixe na pasta o
   `partitions.csv` que veio no `.zip`. É ele que separa o lugar onde a placa guarda a identidade dela.

**Mudou só a página?** Clique de novo em **Baixar para o Arduino**, aponte a pasta `web` que está dentro do sketch e clique em **Publicar a página**. Pronto: vale para
todas as placas do produto, sem baixar nem gravar nada.

**Mudou o esquema?** Faça o mesmo e siga adiante: escolha **Já tenho o sketch**, baixe, copie os arquivos por cima dos anteriores e grave a placa. O seu `luz.ino` não
vem no `.zip`, e nada do que você escreveu nele se perde.

Prefere o terminal? Os comandos estão em [O esquema](esquema.md#gerar-o-código).

## 4. Gravar

Ligue a placa no USB e troque `PORTA` pela dela: `COM<n>` no Windows (o número está no Gerenciador de Dispositivos); `/dev/ttyUSB0`
no Linux; `/dev/cu.usbserial-…` no macOS.

- **Arduino IDE:** em **Ferramentas**, escolha a placa e a porta. Clique em **Carregar** e abra o **Monitor Serial** a **115200**.
- **PlatformIO:** `pio run -t upload -t monitor --upload-port PORTA --monitor-port PORTA`. No Windows, use o PowerShell.
- **ESP-IDF:** `idf.py set-target esp32` (ou `esp32s3`, `esp32c3`, `esp32c6`) e `idf.py -p PORTA flash monitor`.

Em alguns segundos aparece uma linha como esta:

```
devui: pair code K7Q2-M9XD ttl=598
```

`K7Q2-M9XD` é o código da sua placa; o seu será outro. Ele vale 10 minutos, e a placa mostra um novo antes de ele vencer.

## 5. Parear

Parear é dizer que a placa é sua. Faz-se uma vez só.

1. No celular, abra <https://app.thingface.com> e entre na sua conta.
2. Em **Dispositivos**, toque no botão **+** e escolha **Placa pronta**.
3. Digite o código e toque em **Continuar**.
4. Confira se o código da tela é o mesmo que a placa mostrou, dê um nome a ela e toque em **Parear**. Se o portal pedir a sua senha de
   novo, é uma proteção: digite e confirme.

## 6. Acender o LED pelo celular

Em **Dispositivos**, toque no nome da placa. A sua página abre, com a chave **Acender**. Toque nela: o LED acende, e o texto passa a
**Agora: acesa**.

Desligue o Wi-Fi do celular e tente pela rede móvel: funciona igual. Abra a mesma página no computador: as duas telas mudam juntas.

**No Arduino IDE,** o portal também mostra o que a placa manda, sem a sua página: em <https://console.thingface.com>, abra o produto, a aba **Esquema**, o esquema `luz` e,
nele, a aba **Testar**. Se o valor muda ali e não na página, o que falta acertar está na página.

**Pronto.** A placa está na internet, com a sua página, atrás do seu login.

## 7. Um botão na placa também acende

O caminho de volta é o mesmo: o programa muda a variável, e as telas mostram. Use o botão **BOOT** da placa (na NodeMCU, **FLASH**),
que fica no pino 0. No C3 e no C6, é o 9.

No Arduino IDE e no PlatformIO, o `loop` fica assim:

```cpp
const int BOTAO = 0;                 // no setup(): pinMode(BOTAO, INPUT_PULLUP);

void loop() {
  static int antes = HIGH;
  int agora = digitalRead(BOTAO);
  if (agora != antes) {
    antes = agora;
    if (agora == LOW) thing.acesa = !thing.acesa;
    delay(30);                       // o contato do botão treme por uns instantes
  }
  digitalWrite(LED, thing.acesa);
  thing.loop();
}
```

No ESP-IDF, é a mesma ideia, com `gpio_get_level`. O `luz_loop(&luz, 20)` já faz o programa olhar o botão 50 vezes por segundo.

Grave de novo e aperte o botão com a página aberta no celular. A chave muda sozinha.

## 8. Acrescentar um campo

Agora a página vai contar quantas vezes a luz acendeu. Uma linha a mais no `luz.json`:

```json
{
  "format": 2,
  "name": "luz",
  "version": 1,
  "fields": [
    {"name": "acesa", "type": "bool", "set": "operator"},
    {"name": "vezes", "type": "uint16"}
  ]
}
```

Duas no `loop`, antes do `thing.loop()` (no ESP-IDF, com `luz.` no lugar de `thing.`):

```cpp
  static bool estava = false;
  if (thing.acesa != estava) { estava = thing.acesa; if (estava) thing.vezes++; }
```

E uma na página:

```html
  <p>Acendeu <span tf="vezes">0</span> vezes.</p>
```

**No Arduino IDE,** a linha do `luz.json` se faz no portal: na aba **Esquema**, um **Campo** novo, com o nome `vezes`, **Número inteiro**, mínimo 0 e
máximo 65535. Ponha a linha da página no `web/index.html` do sketch, publique a página e baixe de novo, como no fim do passo 3. Até gravar a placa, os controles da
página ficam travados: a página já é a nova, e o programa ainda é o antigo.

Grave de novo (passo 4). A placa continua pareada. Este campo não tem `"set"`,
então a página só o mostra.

## Se algo não funcionou

| O que você vê | O que fazer |
|---|---|
| `luz.h: No such file or directory` | no Arduino IDE, abra o `luz.ino` de dentro da pasta que veio no `.zip`: passo 3. No PlatformIO, o `luz.json` tem de estar na raiz do projeto ou em `src/`. No ESP-IDF, falta a linha `devui_add_schema(luz.json)` |
| `esquema recusado: luz.json: ...` | há um erro no `luz.json`: a mensagem diz o campo e o motivo. No portal, o que falta arrumar aparece em **Conferência** |
| `o SDK do ThingFace instalado não conhece o esquema: atualize o SDK` | atualize a biblioteca ThingFace, ou o componente `thingface/devui` |
| `luz.h foi gerado para outra versão do SDK` | a biblioteca foi atualizada depois. No Arduino IDE, baixe os arquivos de novo no portal: fim do passo 3 |
| nada na serial, ou só símbolos estranhos | o monitor tem de estar a 115200; depois, aperte o botão de reset da placa. Na S3, no C3 e no C6, use o conector USB marcado UART, se houver dois, ou ligue **Ferramentas > USB CDC On Boot** no Arduino IDE |
| nenhum código de pareamento | confira o nome e a senha da rede, e se ela é de 2,4 GHz |
| a placa aparece como **Offline** | logo depois de parear, é normal por alguns segundos. Se continuar, olhe a serial |
| o portal diz que o produto **ainda não publicou uma interface** | no Arduino IDE, falta publicar a página: passo 3, em **Baixar para o Arduino**. Se a página vai gravada na placa, marque **No dispositivo** na aba **Visão** do produto, em **Interface das placas**, e aperte o botão de reset da placa |
| a chave aparece travada | a placa está sem conexão, você só pode ver este dispositivo, ou a placa e a página foram geradas de um `luz.json` diferente: refaça os passos 3 e 4 e abra a página de novo |
| a chave muda, mas o LED não | o pino é outro: veja a tabela do passo 1 |
| o LED acende quando a página diz "apagada" | ele acende ao contrário: use `!thing.acesa` |

## Próximos passos

- [O esquema](esquema.md): números, textos, listas, botões que disparam uma ação, gráficos e versões.
- [Wi-Fi pelo celular](wifi-pelo-celular.md): quem compra a sua placa escolhe a rede sem mexer no programa (família ESP32).
- [Aparência](aparencia.md): os componentes prontos para a sua página.
- [Recursos do celular](recursos-do-celular.md): avisos, alarmes, localização e Bluetooth no celular de quem usa.
- [Atualização remota](ota.md): gravar uma versão nova pela internet.
- [A CLI](cli.md): trocar a página de todas as placas de um produto sem gravá-las de novo.
</content>
</invoke>

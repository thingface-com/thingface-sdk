# Casa: o esquema completo

Um termômetro, uma lâmpada com intensidade e um portão, com uma página para ver e mandar de qualquer lugar, no ESP32 e no ESP8266. Um arquivo,
o `casa.json`, diz o que a placa tem e o que ela faz, e dele sai o código da placa e o da página. O programa só muda variáveis e
escreve a função do portão.

| Arquivo | O que é |
|---|---|
| `Casa.ino` | o programa |
| `casa.json` | o esquema: três valores (a temperatura, a lâmpada, o portão aberto ou fechado) e uma action (abrir o portão) |
| `web/index.html`, `web/front.js` | a página |
| `casa.h`, `web/casa.js`, `web/casa.d.ts` | gerados do `casa.json`: não edite |
| `devui_bundle.h` | gerado da pasta `web/`: a página que vai gravada na placa |
| `partitions.csv` | a tabela de partições do ESP32, que separa o lugar da identidade da placa |

## O que ligar

Nada é obrigatório: sem nada ligado, a página já mostra a temperatura (simulada) e abre o portão (de mentira).

| Pino | Na NodeMCU | O que é |
|---|---|---|
| 4 | D2 | um LED com um resistor de 220 Ω: a lâmpada |
| 2 | D4 | fica ligado enquanto o portão está aberto. Em muitas placas é o LED azul; na NodeMCU ele acende ao contrário |
| 5 | D1 | ligado ao GND, faz de conta que faltou energia: a placa recusa abrir o portão, e a página diz por quê |
| BOOT | FLASH | abre o portão por 5 s e avisa as telas abertas |

## Gravar

1. Em **Arquivo > Exemplos > ThingFace**, abra **Casa** e salve uma cópia na sua pasta de sketches.
2. Troque `WiFi.begin("rede", "senha")` pela sua rede, que precisa ser de 2,4 GHz.
3. **No ESP32,** escolha **Ferramentas > Partition Scheme > "Minimal SPIFFS (1.9MB APP with OTA/128KB SPIFFS)"**. **No ESP8266,** escolha uma placa com
   4 MB de flash.
4. Clique em **Carregar** e abra o **Monitor Serial** a 115200. Em alguns segundos aparece o código da placa:
   `devui: pair code K7Q2-M9XD ttl=598`.
5. Em <https://app.thingface.com>, toque em **+**, escolha **Placa pronta** e digite o código. Depois, abra a placa e mexa na lâmpada.

**No PlatformIO,** ponha o `Casa.ino` em `src/`, o `casa.json` na raiz do projeto e a pasta `web/` ao lado dele. Não copie os arquivos gerados: a
biblioteca os faz antes de compilar.

## Mudar o esquema ou a página

No PlatformIO, só compile de novo. No Arduino IDE, que não roda nada antes de compilar, gere os arquivos com o Python 3, dentro da pasta do
sketch. Os comandos vêm com a biblioteca:

```sh
python ../libraries/ThingFace/extras/devui/devui.py schema gen casa.json --c casa.h --js web/casa.js --ts web/casa.d.ts
python ../libraries/ThingFace/extras/devui/devui.py pack web
```

Sem Python, o portal faz o mesmo: crie um produto em <https://console.thingface.com>, abra a aba **Esquema**, clique em **Trazer um arquivo** e depois
em **Baixar para o Arduino**.

O guia completo está em [thingface.com/docs/esquema](https://thingface.com/docs/esquema/).

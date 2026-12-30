# Exemplo "Casa": o esquema completo

Um termômetro, uma lâmpada com intensidade e um portão, com uma página para ver e mandar de qualquer lugar. É a casa do guia
[O esquema](../../docs/esquema.md), inteira e pronta para gravar: um arquivo, o `casa.json`, diz o que a placa tem e o que ela
faz, e dele sai o código da placa e o da página. O programa só muda variáveis e escreve a função do portão.

O mesmo exemplo no Arduino, para o ESP32 e o ESP8266: [`arduino/examples/Casa`](../../arduino/examples/Casa/README.md). Se for o seu
primeiro projeto, comece pelo [guia do LED](../../docs/quickstart.md).

## As peças

| Arquivo | O que é |
|---|---|
| `main/casa.json` | o esquema: três valores (a temperatura, a lâmpada, o portão aberto ou fechado) e uma action (abrir o portão) |
| `main/main.c` | o programa |
| `main/web/index.html` | a página: os atributos `tf` ligam cada elemento a um valor ou à action |
| `main/web/front.js` | só o que não é ligação direta: os avisos na tela |
| `main/CMakeLists.txt` | `devui_add_schema(casa.json)` gera o código; `devui_add_bundle(web)` põe a página no firmware |

A compilação gera o `casa.h`, na pasta do build, e o `casa.js` e o `casa.d.ts`, em `main/web/`. Nunca edite os três: mude o `casa.json` e
compile de novo.

## O que ligar

Nada é obrigatório: sem nada ligado, a página já mostra a temperatura (simulada) e abre o portão (de mentira).

| Pino | O que é |
|---|---|
| 4 | um LED com um resistor de 220 Ω: a lâmpada |
| 2 | fica ligado enquanto o portão está aberto. Em muitas placas ESP32 é o LED azul |
| 5 | ligado ao GND, faz de conta que faltou energia: a placa recusa abrir o portão, e a página diz por quê |
| BOOT | abre o portão por 5 s e avisa as telas abertas |

## Gravar

Com o ESP-IDF 5.5.5:

```sh
cd examples/casa
idf.py set-target esp32          # ou esp32s3, esp32c3, esp32c6
idf.py menuconfig                # "devui examples: network and gateway": o nome e a senha da rede Wi-Fi
idf.py -p PORTA flash monitor
```

Em alguns segundos a serial mostra o código da placa:

```
devui: pair code K7Q2-M9XD ttl=598
```

Em <https://app.thingface.com>, toque em **+**, escolha **Placa pronta** e digite o código. Depois, abra a placa e mexa na lâmpada.

## Experimente

- **Abra a página em duas telas.** O que muda numa aparece na outra.
- **Aperte o botão BOOT.** O portão abre por 5 s, e as telas abertas avisam que foi pelo botão.
- **Ligue o pino 5 ao GND** e toque em **Abrir por 5 s**: a placa recusa, e a página mostra o motivo.
- **Acrescente um campo** ao `casa.json`, por exemplo `{"name": "umidade", "type": "uint8", "unit": "%"}`, dê um valor a `casa.umidade`
  no programa e ponha `<p tf="umidade"></p>` na página. Compile e grave.

## Com um produto

Sem produto, a placa funciona com a página gravada nela. Com um, ela ganha o histórico da temperatura, a [API](../../docs/api-de-dispositivos.md)
e a troca da página sem gravar a placa:

1. Ponha a chave do produto (`pk_...`) no menuconfig, no mesmo menu da rede. No portal, na aba **Visão** do produto, marque a **Interface das
   placas** como **No dispositivo**, para valer a página gravada na placa.
2. Registre o esquema, com a chave de publicação do produto num arquivo:

   ```sh
   python ../../tools/devui.py schema push main/casa.json --project-key pk_... --key-file ~/.devui-chave
   ```

3. Ligue o histórico, na aba **Mensagens e histórico** do produto.

O passo a passo está em [O histórico](../../docs/esquema.md#o-histórico).

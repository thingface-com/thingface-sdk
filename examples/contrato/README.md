# Exemplo "Contrato": o formato anterior do esquema

**Em projeto novo, use o [esquema](../../docs/esquema.md)**, com o exemplo [Casa](../casa/README.md). Este mostra o formato anterior (`"format": 1`), que continua
funcionando, para quem já tem um produto com ele.

Um termostato com a sala simulada, dois relés (aquecer e resfriar) e dois alvos. O estado vai para as páginas abertas e para o
histórico da nuvem **por um contrato**: o firmware preenche um `struct` e chama `devui_publish()`; o SDK decide o que mandar e
quando, em binário, e guarda as amostras até a nuvem confirmar, também sem internet. Não há JSON, código de histórico nem
temporizador no exemplo.

O contrato, o que cada chave diz e o que a página recebe estão na [referência do formato 1](../../docs/formato-1.md). O mesmo
assunto em Arduino, para o ESP32 e o ESP8266: [`arduino/examples/Contrato`](../../arduino/examples/Contrato).

## As peças

| Arquivo | O que é |
|---|---|
| `contract/climate.v1.json` | o contrato: os campos, o que vai à tela (a cada 2 s) e ao histórico (a cada 1 min, por 30 dias) |
| `main/climate_contract.h` | gerado: o `struct` `ClimateState` e as memórias do contrato |
| `web/climate_contract.js` | gerado: o que a página usa para ler as mensagens |
| `main/main.c` | publica 5 vezes por segundo, responde aos alvos da página e lê a serial |
| `main/thermostat.c` | a simulação |

Mudou o contrato? Gere os dois arquivos de novo, dentro de `main/`. O build para e avisa quando eles ficam velhos:

```sh
python ../../../tools/devui.py contract gen ../contract/climate.v1.json --c climate_contract.h --js ../web/climate_contract.js
```

Depois de publicado num produto, um contrato não muda mais: a mudança é uma versão nova (`"version": 2`, em outro arquivo).

## Rodar

```sh
cd examples/contrato
idf.py set-target esp32s3        # ou esp32
idf.py menuconfig                # a rede Wi-Fi e a chave do projeto (project key) do produto
idf.py build flash monitor
```

O histórico só é guardado num produto que tenha o contrato registrado. Até lá a tela funciona, e as amostras esperam na placa:

```sh
python ../../tools/devui.py contract push contract/climate.v1.json --project-key pk_... --key-file ~/.devui-key
```

## Comandos na serial

| Comando | O que faz |
|---|---|
| `temp 26.4` · `temp auto` · `temp falha` | fixa a temperatura; volta à simulação; tira o sensor (nulo na página e no histórico) |
| `fora 30` | a temperatura de fora, para onde a sala vai com os relés desligados |
| `alvo 20 25` | aquecer abaixo de 20 °C, resfriar acima de 25 °C |
| `rapido 20` | a simulação 20 vezes mais rápida (1 a 60) |
| `parar` · `seguir` | para de publicar, como um firmware travado: a página deixa de receber até o sinal de vida |
| `estado` | a simulação, a hora da nuvem (`devui_time_ms`), as amostras sem resposta e a memória livre |
| `reiniciar` | manda as amostras (`devui_history_flush`) e reinicia; a atualização pela nuvem faz isso sozinha |

Um relé descansa 60 s antes de ligar de novo (`CONTRATO_DESCANSO_S`, no menuconfig): a página mostra a contagem, que anda
sozinha entre uma mensagem e outra.

## Sem a nuvem

Com `CONFIG_DEVUI_LOCAL=y` a placa serve a mesma página na rede local, com a tela ao vivo mesmo sem internet
([`docs/modo-local.md`](../../docs/modo-local.md)); a senha sai na serial. O gráfico precisa da nuvem, que é quem guarda o histórico.

## Quanto custa

O mesmo firmware com e sem o contrato (`-D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.measure"`), ESP-IDF 5.5.5, medido no
build em 27/12/2026:

| | Flash (o `.bin`) | RAM estática |
|---|---|---|
| ESP32 | 17.968 B | 4.704 B |
| ESP32-S3 | 17.872 B | 4.696 B |

Dos números da RAM, 4.096 B são a memória do histórico (`"buffer": "4KB"`: 1.008 amostras, 16 h 48 min sem nuvem). Nada sai do heap
a cada publicação. Um firmware que não chama `devui_publish` não leva o motor do contrato.

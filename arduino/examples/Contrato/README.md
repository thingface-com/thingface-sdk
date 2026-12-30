# Contrato: o formato anterior do esquema

**Em projeto novo, use o esquema**, com o exemplo Casa: <https://thingface.com/docs/esquema/>. Este mostra o formato anterior (`"format": 1`), que
continua funcionando, para quem já tem um produto com ele.

Um termostato com a temperatura simulada, no ESP32 e no ESP8266. O arquivo `contract/thermostat.v1.json` diz os campos,
de quanto em quanto tempo a página recebe o que mudou (2 s) e de quanto em quanto tempo uma amostra vai para o histórico
(2 min). O sketch preenche a struct gerada e chama `DevUI.publish(estado)` a cada volta do `loop()`; o SDK decide o que
sai e quando, e guarda as amostras até a nuvem confirmar, também com a rede fora.

| Arquivo | O que é |
|---|---|
| `contract/thermostat.v1.json` | o contrato, que você edita |
| `thermostat_contract.h` | a struct e a tabela do firmware, gerado |
| `web/thermostat_contract.js` | o que a página usa para ler, gerado |

## Usar

1. No sketch, troque `WiFi.begin("rede", "senha")` pela sua rede e `PROJECT_KEY` pela chave do seu produto (`"pk_..."`; sem
   produto não há histórico). Compile e grave como o `Hello8266` (ESP8266) ou o `Hello` (ESP32).
2. Registre o contrato no produto. Sem isso a tela funciona e o histórico espera na placa:

   ```
   devui contract push contract/thermostat.v1.json --project-key pk_... --key-file CHAVE
   ```

3. Pareie a placa e abra a página dela.

Mudou o contrato? Suba `version` num arquivo novo (`thermostat.v2.json`) e gere os dois de novo, com todas as versões:

```
devui contract gen contract/thermostat.v1.json contract/thermostat.v2.json --c thermostat_contract.h --js web/thermostat_contract.js
```

## Comandos na serial (115200)

| Comando | O que faz |
|---|---|
| `sim hold`, `sim drift`, `sim swing` | temperatura parada, ±1,5 °C em 30 min, ou ±6 °C em 4 min |
| `status` | memória livre, amostras sem resposta da nuvem, ainda não enviadas, perdidas e recusadas |
| `reset`, `meter` | só no ESP8266: zera e mostra os pacotes e bytes IP trocados com a nuvem |
| `lose` | só no ESP8266: perde de propósito a próxima mensagem com novidade; a página percebe e pede o estado completo |

No ESP8266, este contrato ocupa cerca de 2,6 KB de RAM (2 KB são a memória do histórico, `buffer`) e 20 KB de flash.

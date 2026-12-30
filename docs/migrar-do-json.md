# Passar do JSON para o contrato

Este guia leva um produto que manda JSON por `devui_broadcast` para o [contrato](contrato.md), sem parar nenhuma placa. O JSON será
descontinuado depois que todas as placas que o usam forem atualizadas; até lá, elas continuam funcionando.

## Quando migrar

| Sua placa | Recomendação |
|---|---|
| usa dados móveis | já: a placa manda só os valores que mudaram |
| grava medições de tempos em tempos no [banco de dados](banco-de-dados.md) para fazer gráfico | já: o histórico do contrato guarda, junta e reenvia sozinho |
| manda poucas mensagens, por Wi-Fi | na próxima vez que mexer no firmware |
| usa o modo cofre | a tela funciona no contrato; o histórico, não |

No ESP8266 de teste, com 7 campos, leitura a cada 5 s e a tela fechada, o histórico em pacotes de 1 minuto gastou 83% menos dados do que o mesmo
histórico enviado na hora.

## A ordem certa

Cada passo funciona com as placas como estão. Só o passo 4 muda alguma placa.

1. **Escreva o contrato** a partir do JSON de hoje e gere o código dos dois lados.
2. **Registre a versão** no produto.
3. **Publique a página** que entende os dois formatos.
4. **Atualize o firmware**, primeiro numa placa, depois no resto.

A página antes do firmware: uma página só de JSON não lê uma placa com contrato, e a que entende os dois atende todas.

### 1. Do JSON ao contrato

Se a placa manda isto:

```json
{"temperature": 21.53, "heat": {"relay": true, "state": "on"}, "rssi": -61}
```

o contrato é este:

```json
{
  "format": 1,
  "name": "thermostat",
  "version": 1,
  "screen": {"every": "5s"},
  "history": {"every": "1min", "keep": "30d", "buffer": "4KB"},
  "fields": [
    {"name": "temperature", "type": "decimal", "scale": 100, "null": true, "to": ["screen", "history"]},
    {"name": "heat.relay", "type": "bool", "urgent": true, "to": ["screen", "history"]},
    {"name": "heat.state", "type": "enum", "values": ["off", "waiting", "on"], "urgent": true},
    {"name": "rssi", "type": "int8", "tolerance": 4}
  ]
}
```

- **Mantenha os nomes.** `heat.relay` volta à página como `s.heat.relay`, igual ao JSON.
- **`null` no JSON** pede `"null": true` no contrato.
- **Texto que só tem alguns valores** vira `enum`.
- **Um cronômetro que pausa pede dois campos:** o `countup` nunca para. Use um `uint32` com o que já somou antes, e um `countup` só do trecho de agora, 0 com ele parado; um `enum` diz à
  página se ele anda.
- **Lista de tamanho variável, ou texto de mais de 254 bytes, não cabe no contrato.** Mande-a em JSON por `devui_send`, quando ela mudar e a cada `DEVUI_EV_SESSION_OPEN`, sem `DEVUI_STATE`:
  o último estado guardado é um só, e fica para o contrato. Não espere a página pedir: o pedido de um **leitor** não chega à placa, salvo com `DEVUI_OPT_READER_DATA`.
- **`tolerance`** evita mandar uma mudança que ninguém percebe, como 1 dBm no sinal.

```sh
python tools/devui.py contract gen thermostat.v1.json --c main/thermostat_contract.h --js web/thermostat_contract.js
```

### 2. Registre a versão

```sh
python tools/devui.py contract push thermostat.v1.json --project-key pk_... --key-file ~/.devui-chave
```

Placa com uma versão não registrada mostra a tela, mas o histórico espera na memória dela.

### 3. A página que entende os dois

```js
const mostrar = (s) => { graus.textContent = s.temperature?.toFixed(1) ?? '--'; };

dev.contract?.(contract).on('state', mostrar);                 // placa com contrato
dev.on('message', (m) => {                                     // placa em JSON
  if (!(m instanceof ArrayBuffer)) mostrar(m);
});
```

A lib já entrega o JSON convertido em objeto. A mensagem do contrato é binária e também chega ao `message`, como `ArrayBuffer`: a conferência a deixa de fora.

### 4. O firmware

Troque a montagem do JSON pelo struct gerado:

```c
ThermostatState s = {0};
s.temperature = temperatura;
s.heat.relay = rele;
s.heat.state = rele ? THERMOSTAT_HEAT_STATE_ON : THERMOSTAT_HEAT_STATE_OFF;
s.rssi = rssi;
devui_publish(&thermostat_contract, &s);
```

- **Chame a cada volta do programa.** Quem decide a hora de mandar é o SDK.
- **Tire o `devui_broadcast` do estado.** Se ficar, a placa manda os dois e gasta mais do que antes.
- **Os comandos da página não mudam:** `devui_send` e as respostas seguem em JSON.

## Quem lê por fora da página

| Saída | Com o contrato |
|---|---|
| [API](api-de-dispositivos.md): `/state` e `/events` | JSON, convertido pela nuvem, com o objeto inteiro. A chave também pode pedir o binário |
| Webhook `estado` | o mesmo, com o formato escolhido ao criar o webhook |
| Histórico | pela consulta `history` do banco de dados, com uma chave que tenha `db:read` |

**Cuidado com a página fechada.** Para economizar, a placa não manda a tela quando ninguém está vendo, e um webhook ou um fluxo de eventos não conta
como alguém vendo:

- Ao abrir, o fluxo de eventos recebe um estado completo. Depois, só o que a placa mandar.
- O webhook `estado` não recebe nada com a página fechada.
- **Seu sistema depende disso?** Ligue `"idle"` em `screen`, por exemplo `"idle": "5min"`: a placa manda o estado completo nesse intervalo mesmo sem ninguém vendo.

## As medições que já estão no banco

Ficam onde estão: a nuvem não as copia para o histórico. Para um gráfico contínuo, leia as antigas do banco e as novas do histórico e junte pela hora, até
as antigas vencerem.

## Voltar atrás

Regrave o firmware anterior. A página do passo 3 continua servindo, e o que o histórico já guardou fica até o prazo.

# Um dispositivo com contrato, na linha de comando

`contract_sim` é um programa do [SDK do computador](../../docs/sdk-de-computador.md) que se comporta como uma placa com um
[contrato](../../docs/formato-1.md), o formato anterior do [esquema](../../docs/esquema.md): simula um termostato e publica o estado dele por `devui_publish`. Serve para
testar a página e a nuvem sem placa, como segundo dispositivo e para carga.

```sh
cmake -S . -B build && cmake --build build --target contract_sim
build/contract_sim --data dados/um --product pk_... --pair
```

O código de pareamento sai na tela (`ev pair code=...`). Cada processo é um dispositivo, com a sua pasta em `--data`. Ctrl+C manda o que
falta do histórico e termina.

## O contrato

`demo`, em três versões. Registre no produto as que for usar:

```sh
python tools/devui.py contract push tools/contract-sim/demo.v1.json --project-key pk_... --key-file ~/.devui-chave
```

| `--contract` | O que tem |
|---|---|
| 1 | tela a cada 1 s, histórico a cada 5 s, na hora, 64 KB de memória |
| 2 | mais `energy_wh` e `adc_raw`, este só de histórico; histórico em pacotes de 1 min |
| 3 | os campos da 2, com `"buffer": "app"`: as amostras ficam no arquivo de `--store` |

`demo_contract.js` é o módulo da página, com as três. `run_s` são os segundos desde o início do programa: no histórico, ele mostra se falta
uma amostra. Mudou um JSON? Gere de novo os cabeçalhos e o módulo com `contract gen` (`tests/test_contract_sim.py` confere).

## Opções

| Opção | O que faz | Padrão |
|---|---|---|
| `--host`, `--port`, `--ca ARQ` | outro servidor, com as raízes dele | a nuvem |
| `--product pk_...`, `--token ARQ`, `--pair` | o produto; o token de provisionamento, num arquivo; pedir um código | |
| `--publish MS` | o intervalo entre dois `devui_publish` | 200 |
| `--sim` | `thermostat`; `steady`: só o tempo passa; `noise`: tudo muda sempre, o pior caso do tráfego | `thermostat` |
| `--cycle S` | quanto dura um ciclo de aquecer, esfriar e esperar | 600 |
| `--slow-store MS`, `--slow-callback MS`, `--slow-loop MS` | cartão lento, callback lento, uma publicação em dez que demora | 0 |
| `--freeze-at S` | para de publicar, como um programa travado, com o SDK rodando | |
| `--late MS` | o primeiro `devui_publish` só depois da conexão | 0 |
| `--seconds S`, `--flush MS` | termina sozinho; no fim, quanto espera pela confirmação | até Ctrl+C; 5000 |
| `--stats S` | uma linha com os números do histórico | 10 |
| `--local PORTA`, `--ui PASTA` | a página local, com a saída do `devui_pack.py` | |
| `--vault`, `--note TEXTO`, `--log 0..3` | modo cofre; o texto do campo `note`; o log do SDK | |

## Vários de uma vez

```sh
for i in $(seq 1 100); do
  build/contract_sim --data dados/$i --token token.txt --product pk_... --stats 60 > dados/$i.log &
done
```

Com o token de provisionamento, cada um entra na conta sem código.

# Exemplo "Formulário" (F2 T12.1)

A configuração da placa num formulário (um nome, um intervalo de leitura, o limite de um alarme e o alarme ligado ou
desligado), guardada na NVS. A página manda o formulário inteiro num pedido e diz "salvo" só com a resposta da placa,
depois de ela gravar a flash; um campo recusado aparece marcado, e um formulário preenchido antes de outra aba salvar
é recusado como conflito.

O mesmo exemplo existe no Arduino, em `arduino/examples/Formulario`, com a mesma página, as mesmas mensagens e o mesmo
`main/form.c` (a NVS ali é a da `Preferences`).

## As mensagens

- Da página, sempre um pedido (`dev.request`), com o formulário inteiro e a revisão de que ele partiu (estado
  absoluto, D8: nunca um campo sozinho):
  `{"rev":3,"nome":"Estufa","intervalo_s":60,"limite_c":30,"alarme":true}`.
- A resposta: `{"ok":true,"rev":4}`; `{"ok":false,"erros":{"intervalo_s":"um inteiro de 1 a 3600"}}`, com cada campo
  recusado; ou `{"ok":false,"conflito":true,"rev":5}`, quando outra aba salvou depois que este formulário foi
  preenchido (nada muda, e a aba recebe os valores atuais).
- Da placa, marcado como estado (`DEVUI_STATE`, D20): `{"config":{...},"rev":4}`, a uma aba quando ela abre e a todas
  depois de cada gravação. Enquanto o usuário não mexe no formulário, ele mostra o que a placa tem; mexendo, a página
  avisa quando outra aba salvou.

| Campo | Regra |
|---|---|
| `nome` | de 1 a 32 caracteres, sem caractere de controle |
| `intervalo_s` | inteiro de 1 a 3600 |
| `limite_c` | inteiro de -40 a 125 |
| `alarme` | `true` ou `false` |

Os campos são ilustrativos: o exemplo grava e mostra, e um app de verdade os usaria (o intervalo do sensor, o alarme).

## Gravar tudo ou nada

A configuração vai para a NVS como um blob só (namespace `formulario`, chave `config`, com uma versão): uma gravação
leva todos os campos ou nenhum. Só depois de `nvs_commit` dar certo o app troca o estado na RAM e responde `ok`; com a
flash recusando, a resposta diz `flash:` e o erro do ESP-IDF, e nada muda. No boot, um blob de outra versão ou com um campo fora da
regra é ignorado, e a configuração padrão volta. A NVS é a partição `nvs` do app, nunca a `devui` da chave: o reset de
fábrica do SDK (`devui_factory_reset`) não apaga a configuração, que é do app.

## Estado, fila e reconexão

Como no exemplo "Olá" (`examples/ola/README.md`): os callbacks só copiam e enfileiram, a task do app grava e responde;
cada aba que volta depois de uma queda recebe o estado inteiro; um pedido de uma conexão que caiu, ou que esperou mais
de 10 s, é descartado sem ser gravado (a página já ouviu `OFFLINE` ou `TIMEOUT`). Uma mensagem que não é pedido é
ignorada: sem a resposta, a página não teria como dizer "salvo".

## Compilar

Como o exemplo "Olá": um build de release, com o Wi-Fi em `sdkconfig.local` (os nomes de `examples/comum/Kconfig`),
fora do git; um gateway de teste e o `main/ca.pem` dele só no build de desenvolvimento (`sdkconfig.dev`). Dentro de
`examples/formulario`:

```
idf.py -B build/esp32s3 -D IDF_TARGET=esp32s3 -D SDKCONFIG=build/esp32s3/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local" build
```

O CI compila com `tools/ci_idf_examples.sh <alvo> formulario`.

## Sem porta aberta

Wi-Fi só em modo estação e só a conexão de saída do SDK: nenhum ponto de acesso, nenhum servidor local (§10.2, item 12,
do escopo; `tests/test_examples.py`).

## Testes

`tests/test_form.c` confere no PC o formulário (`main/form.c`): cada campo fora da regra nomeado, um campo que falta,
nada aplicado quando um campo falha, o objeto dos erros sempre JSON (inteiro, mesmo sem espaço), o estado que a placa
manda e a cópia lida da flash. `tests/test_json_campos.c` confere a leitura dos campos.

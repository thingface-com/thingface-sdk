# Exemplo "Banco de dados" (P82, T17.3)

A placa grava um crédito numa tabela da conta dona e soma os créditos do mês **pela própria conexão com a nuvem**, sem
HTTP e sem chave no firmware: chama `devui_db_insert(DEVUI_DB_DEVICE, "creditos", "{\"valor\":550}", ...)` e depois
`devui_db_aggregate(...)` com a soma do mês, e imprime as respostas. Com a fila ligada, o crédito feito sem nuvem espera
e vai quando a conexão volta, sem nunca ser gravado duas vezes.

## Antes

A tabela `creditos`, com o campo `valor` (número), tem de existir na conta dona. Ela vem de um de dois lugares:

- **da conta:** o dono a declara no portal, na tela do banco da conta; vale só para aquela conta;
- **do produto** (o caminho de quem fabrica, desde a P84): o fabricante a declara uma vez no produto, e ela chega a
  todas as contas donas de placas do produto no primeiro uso. Veja [As tabelas do produto](#as-tabelas-do-produto).

Sem ela, a resposta é `nao_existe`. A placa precisa ter dono (no limbo, `proibido`). Os registros ficam na nuvem em
texto claro, fora da cifragem de ponta a ponta do modo cofre (decisão 6 da P82).

O exemplo não tem pasta `web/` nem `devui_add_bundle(web)`: é o firmware sem interface, o recomendado para um produto
com a **Interface** "na nuvem", em que a interface das abas é a publicação do produto e a da placa seria recusada
(veja [Firmware sem interface](../../docs/exemplo-led.md#firmware-sem-interface)).

## As tabelas do produto

As tabelas que valem para todas as placas de um produto são declaradas **no produto**, nunca no firmware: uma placa
não muda o que vale para a frota inteira. Há dois caminhos, que gravam a mesma declaração, com uma versão própria,
independente das publicações da interface:

- no portal: Desenvolvedor > o produto > a aba **Banco de dados**, onde se criam, mudam e removem tabelas;
- na CLI do SDK, para quem versiona a declaração junto do código, com a mesma chave de publicação do
  `devui publish` (passo 9 do [exemplo do LED](../../docs/exemplo-led.md)):

  ```sh
  python tools/devui.py tables push tabelas.json --project-key pk_... --key-file ~/.devui-chave
  python tools/devui.py tables get --project-key pk_... --key-file ~/.devui-chave > tabelas.json
  ```

  O `push` confere o arquivo na sua máquina, pelas regras da nuvem, antes de mandar qualquer coisa (um arquivo
  inválido sai com o código 2, apontando a tabela e o campo) e termina em `versão N das tabelas do produto`. O `get`
  imprime as tabelas em vigor, prontas para o próximo `push` (o JSON vai na saída padrão, e a contagem, na de erro).
  Guarde o arquivo longe da pasta `web/` do firmware: um `tabelas.json` ao lado dela faz o `devui pack` sair com erro.

O arquivo é uma lista de até 64 tabelas. Para este exemplo, com uma tabela de preços que as placas só leem (o
firmware deste exemplo não a usa; ela mostra o escopo da conta):

```json
[
  {
    "table": "creditos",
    "fields": {"valor": "number", "maquina": "text", "pago_em": "date", "estornado": "boolean"},
    "device": {"device": ["read", "insert"], "account": []}
  },
  {
    "table": "precos",
    "fields": {"produto": "text", "valor": "number"},
    "device": {"device": [], "account": ["read"]},
    "guest": {"device": ["read"], "account": ["read"]}
  }
]
```

- `table`: o nome, de `[a-z][a-z0-9_]{0,31}`, sem repetir.
- `fields`: de 1 a 32 campos, cada um com o tipo `text`, `number`, `boolean` ou `date`. Os nomes seguem a regra do
  nome da tabela, e `id`, `ts`, `device` e `account` são reservados (a nuvem os põe em cada registro).
- `device` (obrigatório): o que as placas podem fazer, nos dois escopos, cada um com uma lista de `read`, `insert`,
  `update` e `delete`:
  - `device.device` (obrigatório): nos **próprios registros** (o escopo `DEVUI_DB_DEVICE`). A lista pode ser vazia,
    `[]`: a placa não mexe nos próprios registros. Uma placa nunca vê os registros de outra.
  - `device.account` (opcional): nos registros **da conta** (o escopo `DEVUI_DB_ACCOUNT`); sem ela, só `read`.
- `guest` (opcional): o que o convidado pode fazer, em `device` (nos registros do dispositivo para o qual foi
  convidado) e em `account` (nos registros da conta), com as mesmas quatro palavras; sem ela, nada.

Cada tabela dá à placa só o que o firmware usa. Na `creditos`, ele grava (`devui_db_insert`) e soma
(`devui_db_aggregate`, uma leitura) sempre com `DEVUI_DB_DEVICE`: `insert` e `read` nos próprios registros, e nada nos
da conta. A `precos` a placa só lê, na conta.

Uma tabela em que a placa **só insere** leva `"device": {"device": ["insert"], "account": []}`: ela grava, mas não
relê, não muda nem remove o que gravou, e quem lê é a conta dona, no portal. Declarada assim, a `creditos` deste
exemplo continua aceitando os créditos, e a soma do mês volta `proibido`.

A lista sozinha de antes (`"device": ["read", "insert"]`) é recusada pelo `tables push` (código 2, com a forma nova) e
pela nuvem. As tabelas declaradas antes dela ficaram com as quatro ações nos próprios registros, o que a placa já
podia; o `tables get` as devolve na forma nova. No portal, a tela **Declarar tabela** mostra as permissões numa grade
de quem × escopo, e numa tabela nova a linha da placa nos próprios registros começa vazia
([Banco de dados](../../docs/banco-de-dados.md#o-formato)).

A conta dona não pode mudar uma tabela que veio do produto, e o fabricante nunca vê os registros das contas.

### Mudar a declaração com placas em campo

- **Adicionar** uma tabela ou um campo: sempre.
- **Remover um campo:** a placa antiga que ainda o manda continua gravando: o campo removido é descartado da inserção
  e do `set`, e o resto grava. Num filtro, ele casa como ausente. Um campo que **nunca existiu** na tabela continua
  `invalido`.
- **Trocar o tipo** de um campo, existente ou removido antes: nunca (a nuvem recusa a declaração; o `tables push` sai
  com o código 5 e o motivo). Para isso, crie outra tabela.
- **Remover uma tabela:** ela sai de todas as contas donas **com os registros**, sem volta; depois disso, o pedido da
  placa a ela é `nao_existe`. A aba do produto avisa antes; o `tables push` não pergunta, então confira a lista antes
  de mandar.

### O `tabelas.json` do firmware não vale mais

Antes da P84, as tabelas iam num `tabelas.json` ao lado de `web/`, que o `devui_pack.py` gravava no manifesto. Isso
acabou: o `devui pack` (e o `devui_add_bundle`) sai com erro quando acha um `tabelas.json` ao lado de `web/`, com o
motivo apontando para a aba do produto e para o `devui tables push`, o `--tabelas` saiu, e a nuvem recusa na
publicação um manifesto com `tabelas`. Quem tinha o arquivo manda o mesmo conteúdo com `devui tables push` e o tira de
perto da pasta `web/`.

## O que ele faz

1. Entra no Wi-Fi (o de `examples/comum`) e na nuvem; no limbo, pede o código de pareamento, como os outros exemplos.
2. Liga a fila de inserções (`devui_db_queue`, decisão 5 da P82): até 50 créditos em 2 KB (o teto com a NVS, `DEVUI_DB_QUEUE_FLASH_MAX`), guardados na NVS por padrão
   (`BANCO_FILA_FLASH` no menuconfig), para que um reinício não os perca.
3. Online pela primeira vez, grava **um** crédito; a cada aperto do botão (o BOOT, GPIO 0, por padrão), mais um,
   online ou não.
4. Quando a nuvem aceita um crédito, pede a soma do mês no fuso do menuconfig e imprime, por exemplo:

   ```
   I (5120) banco: crédito de 550 na fila (online: vai já)
   I (5480) banco: crédito: {"id":"6730a1f2c4be07a1d3355e01","ts":"2026-11-10T13:05:12.481Z"} (pela fila)
   I (5790) banco: soma do mês: {"groups":[{"key":null,"total":1650,"quantidade":3}]}
   ```

## Sem nuvem

Com a fila ligada, `devui_db_insert` sem conexão devolve `ESP_OK` e o crédito espera; cada crédito leva um `op_id`
sorteado na placa (16 dígitos hex), e a nuvem não grava de novo um `op_id` que já gravou nas últimas 24 h. Assim, o
crédito que a nuvem gravou antes de a conexão cair, sem que a resposta chegasse, é reenviado e aparece **uma** vez. A
fila manda um de cada vez, na ordem; depois de `limite` ou `indisponivel`, espera o tempo que a nuvem pediu e reenvia.

Sem a fila (`devui_db_queue` não chamado, ou com `DEVUI_DB_QUEUE_OFF`), a inserção sem nuvem é recusada na hora
(`ESP_ERR_INVALID_STATE`). A soma nunca entra na fila: sem nuvem, é recusada, e o próximo crédito pede de novo. O modo
local (`devui_local`) não é nuvem: vale o mesmo.

## O que cada resultado quer dizer

| Resultado | O que o exemplo imprime |
|---|---|
| `DEVUI_DB_OK` | a resposta da nuvem: o `id` e o `ts` do crédito, ou os grupos da soma |
| `DEVUI_DB_INVALID` | o pedido ou o registro fora do esquema da tabela; a resposta diz o campo |
| `DEVUI_DB_FORBIDDEN` | a placa está no limbo, ou a tabela não deixa a placa fazer aquilo nos próprios registros (a soma, numa tabela só de inserir; o crédito, numa sem `insert`) |
| `DEVUI_DB_NOT_FOUND` | a tabela não foi declarada (nem na conta nem no produto), ou o produto a removeu |
| `DEVUI_DB_QUOTA` | a cota do plano (registros guardados ou escritas do mês) |
| `DEVUI_DB_LIMIT` | 60 escritas por minuto por placa, ou 4 pedidos de uma vez; a fila espera e reenvia sozinha |
| `DEVUI_DB_UNAVAILABLE` | o banco fora do ar, sem resposta em 10 s, ou a conexão caiu: **pode ter sido feito**; a fila reenvia com o mesmo `op_id` |

## Compilar

```
cd examples/banco
idf.py set-target esp32s3
idf.py build flash monitor
```

O Wi-Fi vem do menuconfig (`devui examples: network and gateway`), ou de um `sdkconfig.local` que o git ignora (um
gateway de teste, só no build de desenvolvimento do serviço, com o `sdkconfig.dev`); a tabela, o valor, o fuso e o botão, de `devui example: the simple database`.

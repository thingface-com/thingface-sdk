# Referência da CLI

A CLI do SDK, `tools/devui.py`, empacota a interface (a pasta `web/`), publica e despublica a interface do produto,
grava as tabelas do banco do produto, confere, gera e registra o esquema, publica e implanta o firmware do produto (OTA), pré-registra a placa ligada no
cabo e cria a chave de assinatura. É só Python 3, com a biblioteca padrão: nada a instalar (menos o `units`, que usa o
`pyserial`). Cada comando sai com um código, para um CI decidir sem ler a mensagem.

```
python tools/devui.py pack <pasta web> [<saída>] [opções]
python tools/devui.py publish <pasta web | bundle.dvu> --project-key pk_... [opções]
python tools/devui.py unpublish --project-key pk_... [opções]
python tools/devui.py tables push <tabelas.json> --project-key pk_... [opções]
python tools/devui.py tables get --project-key pk_... [opções]
python tools/devui.py phone push <celular.json> --project-key pk_... [opções]
python tools/devui.py phone get --project-key pk_... [opções]
python tools/devui.py phone push|get ... --app-product ID | --app ID [opções]
python tools/devui.py schema check|gen|next <esquema.json> [opções]
python tools/devui.py schema push <esquema.json> --project-key pk_... [opções]
python tools/devui.py schema get|set ... --project-key pk_... [opções]
python tools/devui.py firmware publish <app.bin> --chip CHIP --project-key pk_... [opções]
python tools/devui.py firmware releases|rollout|status|pause|resume|complete|advance ... --project-key pk_... [opções]
python tools/devui.py units register --port PORTA --project-key pk_... [opções]
python tools/devui.py app publish <pasta web | bundle.dvu> --app-product ID [opções]
python tools/devui.py app versions|release|withdraw ... --app-product ID [opções]
python tools/devui.py keygen <arquivo da chave privada>
python tools/devui.py pubkey <arquivo da chave privada>
```

`python tools/devui.py --help`, e `--help` depois de cada comando, mostram as opções.

No Arduino e no PlatformIO, a CLI vem dentro da biblioteca, em `extras/devui/devui.py`, com os mesmos comandos.

## A chave e o endereço

Os comandos que falam com a nuvem (`publish`, `unpublish`, `tables`, `phone`, `schema push`, `get` e `set`, e `firmware`) levam as mesmas opções:

| Opção | O que é |
|---|---|
| `--project-key pk_...` | o `project_key` do produto (obrigatório) |
| `--key-file ARQ` | um arquivo só com a chave de publicação; `--key-file -` a lê da entrada padrão. Sem ele, a variável `DEVUI_PUBLISH_KEY` |
| `--api URL` | a API da nuvem; padrão: `https://api.thingface.com`. HTTP sem TLS só para um endereço de loopback |
| `--oidc-token-file ARQ` | sem chave: um arquivo só com o token OIDC do CI (`-` lê a entrada padrão); sem ele, a variável `DEVUI_OIDC_TOKEN` ou o próprio GitHub Actions |
| `--oidc-audience AUD` | o público (`aud`) do token OIDC pedido ao GitHub Actions; padrão: a variável `DEVUI_OIDC_AUDIENCE` ou `https://api.thingface.com` |
| `--timeout S` | segundos de espera pela nuvem; padrão: 60 |

A chave nunca vai na linha de comando, porque ali qualquer usuário da máquina a vê na lista de processos: um argumento
que parece uma chave (ou um token OIDC) é recusado antes de tudo, com o código 2, sem ser repetido na saída. A chave se
cria no portal: **Desenvolvedor** > o produto > **Chaves de publicação**. Com chave e token ao mesmo tempo, vale a
chave; sem nenhum dos dois, o comando pede o token ao GitHub Actions (o job precisa de `permissions: id-token: write`)
e o troca na nuvem por uma credencial de 15 minutos daquele produto ([Publicar pelo CI sem chave
guardada](exemplo-led.md#publicar-pelo-ci-sem-chave-guardada-oidc)). A CLI nunca segue um redirecionamento, para a chave
não ir junto.

## `devui pack`

Empacota a pasta `web/` num contêiner `DVU1` e no manifesto dele, sempre do mesmo jeito (a mesma pasta dá os mesmos
bytes), sem mandar nada.

```
python tools/devui.py pack examples/led/web saida/
```

| Opção | O que faz |
|---|---|
| `<saída>` | a pasta onde ficam o `bundle.dvu` e o `bundle.manifest.json` (e o `bundle.sig`, com `--sign-key`) |
| `--product NOME` | o produto no manifesto (padrão: `devui-app`); para o manifesto do firmware sair igual ao da publicação, o `project_key` |
| `--version V` | a versão da interface no manifesto (padrão: `0.0.0`) |
| `--c-source ARQ` | também um arquivo C com o contêiner e o manifesto em vetores de bytes, para o firmware embutir |
| `--arduino ARQ` | o `devui_bundle.h` de um sketch Arduino. Sem `<saída>`, sem `--c-source` e sem `--arduino`, o `devui_bundle.h` vai ao lado da pasta `web/`, na pasta do sketch |
| `--target CHIP` | o `IDF_TARGET` (`esp32`, `esp32s3`, `esp32c3`...), em minúsculas e sem hífen, para o aviso de tamanho; sem ele, ou com um chip nunca medido, vale o menor limiar entre os chips medidos. `ESP32-S3` ou `s3` são recusados |
| `--sign-key ARQ` | a chave privada de assinatura (de `devui keygen`): assina o bundle, e os 72 bytes da assinatura vão no firmware |
| `--security-version N` | a versão de segurança no manifesto, um inteiro de 0 a 4294967295: a nuvem recusa a publicação assinada abaixo da maior que o produto já aceitou |
| `--acoes ARQ` | as ações com nome, um JSON; sem ele, o `acoes.json` ao lado da pasta `web/`, se houver ([Ações com nome](api-de-dispositivos.md#ações-com-nome)) |
| `--devices ARQ` | uma aplicação de várias placas: o JSON `{"apelido": "pk_..."}` com o `project_key` do produto de cada apelido, que vai no manifesto em `devices` (de 1 a 6 apelidos; manifesto até 4096 B). Veja o exemplo [Duas placas](../examples/app-duas-placas/README.md) |

O empacotador recusa o que a nuvem recusaria: um caminho absoluto fora de `/_devui/` no HTML, no CSS ou no JS, uma
extensão fora da lista, um contêiner acima de 512 KiB ou arquivos que somam mais de 4 MiB descomprimidos. Ele avisa
(sem falhar) quando o firmware com a interface pode não caber no app da tabela de partições padrão do ESP-IDF; no
ESP32-C3 e no ESP32-C6, o exemplo do LED já não cabe nela, e esses chips usam a tabela do SDK. Um `tabelas.json` ao
lado da pasta `web/` é erro: as tabelas do banco são do produto ([Banco de dados](banco-de-dados.md)).

| Código | O que houve |
|---|---|
| 0 | empacotado |
| 2 | uso errado, ou a pasta quebra uma regra (caminho, extensão, tamanho, contagem, caminho absoluto, ações, `tabelas.json`), ou a chave de assinatura não se lê; nada foi escrito |

## `devui publish`

Publica a interface para o **produto**: ela passa a ser a de todos os dispositivos do produto, e nenhuma placa a tira
do ar ([Trocar a interface sem regravar a placa](exemplo-led.md#9-trocar-a-interface-sem-regravar-a-placa-opcional)).
Aceita a pasta `web/` (empacotada na hora, como o `pack`) ou um `bundle.dvu` já empacotado.

```
python tools/devui.py publish examples/led/web --project-key pk_... --key-file ~/.devui-chave
```

Além das opções da chave e do endereço:

| Opção | O que faz |
|---|---|
| `--sign-key ARQ` | a chave privada que assina o manifesto (de `devui keygen`); sem ela, a variável `DEVUI_SIGN_KEY_FILE`; sem nenhuma, a publicação vai sem assinatura |
| `--version V` | a versão da interface no manifesto assinado (padrão: `0.0.0`; até 64 caracteres entre letras, dígitos e `. + _ -`) |
| `--security-version N` | a versão de segurança no manifesto assinado; só com `--sign-key` |
| `--acoes ARQ` | as ações com nome, que vão no manifesto, assinado ou não; sem ele, o `acoes.json` ao lado da pasta `web/` |

A saída termina em `publicado: hash ...` (e, assinada, `assinada pela chave <impressão>`). Sem assinatura, o contêiner
vai até 512 KiB; assinado, o teto é o do plano da conta (de 512 KiB no Grátis a 4 MiB no Fabricante). A conta recebe um
e-mail a cada publicação, e cada conta tem 20 publicações por dia.

| Código | O que houve |
|---|---|
| 0 | publicado |
| 1 | resposta fora do esperado (403 da borda, 404 de um `--api` errado, outro hash) |
| 2 | uso errado, ou a pasta quebra uma regra do empacotador; nada foi enviado |
| 3 | sem a chave (nem token OIDC), ou o texto não é uma chave, ou a chave de assinatura não se lê; nada foi enviado |
| 4 | chave recusada: errada, de outro produto, vencida, revogada ou conta suspensa; ou o token OIDC recusado; nada mudou |
| 5 | bundle recusado pela nuvem: grande demais, inválido, assinatura que não confere, produto travado sem assinatura, ou versão de segurança abaixo da do produto (com o motivo); nada mudou |
| 6 | bundle bloqueado pela administração |
| 7 | acabaram as publicações do dia da conta (20 por dia), ou trocas de token OIDC demais; a mensagem diz quando tentar de novo |
| 8 | rede: sem conexão, erro de TLS ou tempo esgotado |
| 9 | nuvem indisponível agora; a mensagem diz quando tentar de novo, se a nuvem disser |
| 10 | a nuvem não aceita token OIDC (o OIDC está desligado nesse servidor); nada foi publicado |

### Só para as placas de um firmware novo

`--min-firmware 1.4.0` publica uma interface que só as placas com o firmware 1.4.0 ou mais novo recebem (o `FW_VERSION`
que a placa manda no `HELLO`). As outras seguem com a publicação mais nova, entre as de antes, que elas atendem, e
passam à nova quando se atualizam, sem outra publicação. A placa que não diz a versão, ou diz um texto que não se
compara (um hash do git), só recebe uma publicação sem exigência.

Uma publicação sem `--min-firmware` vale para todas as placas, como sempre, e encerra as anteriores. Enquanto duas
convivem, a nova só acrescenta: tirar ou mudar uma [ação com nome](api-de-dispositivos.md) da anterior é recusado.
O `devui unpublish` devolve a de antes.

## `devui unpublish`

Tira do ar a publicação do produto em vigor, em todos os dispositivos dele, como o botão **Despublicar** da página do
produto, com a mesma chave (ou o OIDC) do `publish`. Leva só as opções da chave e do endereço.

```
python tools/devui.py unpublish --project-key pk_... --key-file ~/.devui-chave
```

A saída termina em `a publicação <hash> saiu de todos os dispositivos do produto`. Com a **Interface** do produto na
nuvem, as abas ficam sem interface até a próxima publicação; no dispositivo, cada placa volta a servir a do próprio
firmware.

| Código | O que houve |
|---|---|
| 0 | despublicado |
| 1 | resposta fora do esperado (403 da borda, 404 de um `--api` errado, 200 sem o hash retirado) |
| 2 | uso errado; nada foi enviado |
| 3 | sem a chave (nem token OIDC), ou o texto não é uma chave; nada foi enviado |
| 4 | chave ou token OIDC recusado; nada mudou |
| 5 | **sem publicação em vigor, ou o produto está travado** (a publicação assinada fica), com o motivo; nada mudou |
| 7 | pedidos demais agora (429), ou trocas de token OIDC demais; a mensagem diz quando tentar de novo |
| 8 | rede: sem conexão, erro de TLS ou tempo esgotado |
| 9 | nuvem indisponível agora |
| 10 | a nuvem não aceita token OIDC |

## `devui tables`

Grava (`push`) ou mostra (`get`) as tabelas do banco de dados do produto, com a mesma chave (ou o OIDC) do `publish`.
O formato e o que acontece ao mudar a declaração com placas em campo estão em [Banco de dados](banco-de-dados.md).
Os dois levam só as opções da chave e do endereço; o `push`, também o arquivo.

```
python tools/devui.py tables push tabelas.json --project-key pk_... --key-file ~/.devui-chave
python tools/devui.py tables get --project-key pk_... --key-file ~/.devui-chave > tabelas.json
```

O `push` confere o arquivo na sua máquina, pelas regras da nuvem, antes de mandar qualquer coisa, e termina em
`versão N das tabelas do produto`. O `get` imprime as tabelas em vigor em JSON na saída padrão, prontas para um
`push`, e a contagem na saída de erro. O `push` não pergunta antes de remover uma tabela (e os registros dela, em todas
as contas): confira a lista antes de mandar.

| Código | O que houve |
|---|---|
| 0 | gravadas (`push`) ou mostradas (`get`) |
| 1 | resposta fora do esperado (403 da borda, 404 de um `--api` errado, resposta sem a versão ou sem a lista) |
| 2 | uso errado, ou o arquivo quebra uma regra (com a tabela e o campo; a lista antiga do `device`, `"device": [...]`, sai mostrando a forma nova, `{"device": [...], "account": [...]}`); nada foi enviado |
| 3 | sem a chave (nem token OIDC), ou o texto não é uma chave; nada foi enviado |
| 4 | chave ou token OIDC recusado; nada mudou |
| 5 | tabelas recusadas pela nuvem (por exemplo, o tipo de um campo trocado), com o motivo; nada mudou |
| 7 | **pedidos demais agora (429)**, ou trocas de token OIDC demais; a mensagem diz quando tentar de novo |
| 8 | rede: sem conexão, erro de TLS ou tempo esgotado |
| 9 | nuvem indisponível agora |
| 10 | a nuvem não aceita token OIDC |

## `devui phone`

Grava (`push`) ou mostra (`get`) os recursos do celular que o produto declara, com a mesma chave (ou o OIDC) do `publish`. O formato do
arquivo está em [Recursos do celular](recursos-do-celular.md#declare-no-produto).

```
python tools/devui.py phone push celular.json --project-key pk_... --key-file ~/.devui-chave
python tools/devui.py phone get --project-key pk_... --key-file ~/.devui-chave > celular.json
```

O arquivo vale inteiro: um recurso que ficou fora dele para em todos os celulares, e o `push` não pergunta antes. Quem confere as regras é a nuvem,
que diz o campo errado (código 5) e não muda nada. O primeiro recurso de um produto pode pedir o aceite dos termos de desenvolvedor: a nuvem recusa
com `developer_terms_required`, e quem criou a chave os aceita no console, na aba Recursos do celular do produto. Com `"version": N` no arquivo, o
`push` só grava se a declaração em vigor ainda for a N. Os códigos de saída são os do `tables`.

A interface de uma aplicação com vários dispositivos tem a própria declaração. Troque o `--project-key` por um destes:

```
python tools/devui.py phone push celular.json --app-product ID --key-file ~/.devui-chave-da-aplicacao
python tools/devui.py phone push celular.json --app ID --key-file ~/.devui-chave-da-aplicacao
```

- **`--app-product`** é o Produto de Aplicação: vale para as aplicações de todos os clientes. **`--app`** é a aplicação que você mesmo publica, sem
  Produto de Aplicação. O código e a chave (aba Chaves) são os dele ou os dela, no portal. O token OIDC não vale aqui.
- **Só `alarm`, `location` e `ble`**, sem `kinds` ([por quê](recursos-do-celular.md#a-interface-de-vários-dispositivos)).
- **A aplicação que vem de um Produto de Aplicação não declara:** quem declara é ele (`app_from_product`).

## `devui schema`

O [esquema](esquema.md): confere o arquivo, gera o código da placa e o da página, e registra as versões no produto. No PlatformIO e no ESP-IDF
a compilação já gera o código, e no Arduino IDE quem gera é o portal: use estes comandos para conferir sem compilar, para o CI e para
registrar. `check`, `gen` e `next` rodam sem rede e sem chave; `push`, `get` e `set` levam as opções da chave e do endereço.

```
python tools/devui.py schema check casa.json
python tools/devui.py schema gen casa.json --c casa.h --js web/casa.js --ts web/casa.d.ts
python tools/devui.py schema push casa.json --project-key pk_... --key-file ~/.devui-chave
python tools/devui.py schema next casa.json
python tools/devui.py schema get --project-key pk_... --key-file ~/.devui-chave
python tools/devui.py schema get --name casa --version 1 --out esquema/casa.v1.json --project-key pk_... --key-file ~/.devui-chave
```

| Comando | O que faz |
|---|---|
| `check` | diz se o esquema vale e, se não, o campo e o motivo. Mostra quanto cada mensagem ocupa e por quanto tempo a placa guarda o histórico sem internet |
| `gen` | gera os arquivos pedidos (abaixo), com pelo menos uma das opções, e mostra a conta da memória |
| `push` | confere aqui, registra a versão no produto e deixa uma cópia em `esquema/<nome>.v<N>.json`, ao lado do arquivo. Registrada, ela não muda mais. Repetir o mesmo `push` não faz nada |
| `next` | troca o número da versão no arquivo pelo seguinte, sem mudar mais nada: é o primeiro passo para mudar o que já foi registrado |
| `get` | mostra os esquemas do produto, em JSON; com `--name` e `--version`, o arquivo daquela versão |
| `set` | muda as frequências de um esquema registrado, sem firmware novo (abaixo) |

**A pasta `esquema/`** guarda as cópias do que já foi registrado: ponha-a no git. Você passa só o arquivo que edita, e o `check`, o `gen` e o `push` leem as cópias
sozinhos. É por elas que a página continua falando com as placas antigas, e que a CLI recusa mudar uma versão já registrada. Perdeu uma?
Traga-a de volta com o `get --out`.

| Opção do `gen` | O que gera |
|---|---|
| `--c ARQ.h` | o código da placa, em C e C++, da versão mais alta |
| `--rust ARQ.rs` | o mesmo, em Rust |
| `--js ARQ.js` | o módulo da página, com todas as versões |
| `--ts ARQ.d.ts` | os tipos do módulo, para o editor completar os nomes; ao lado do `--js` e com o mesmo nome |
| `--check` | não grava nada: sai com 1 se um dos arquivos não é o que o esquema dá agora. É para o CI |

| Opção do `get` | O que faz |
|---|---|
| `--name NOME`, `--version N` | uma versão só; os dois vão juntos |
| `--out ARQ` | grava a versão neste arquivo, em vez de mostrá-la |

| Opção do `set` | O que faz |
|---|---|
| `--name NOME` | o esquema a ajustar; obrigatória |
| `--screen CHAVE=VALOR` | `every`, `alive`, `whole` ou `idle`; repita para cada um |
| `--history CHAVE=VALOR` | `every`, `keep`, `live`, `guest`, `send=now`, `send.time`, `send.samples` ou `send.bytes`; repita para cada um |
| `--device ID` | só para esta placa; sem ela, para o produto inteiro |
| `--defaults` | tira o ajuste: volta ao que o esquema diz |

O que vai no `set` é o ajuste inteiro, e não um acréscimo ao anterior.

| Código | O que houve |
|---|---|
| 0 | feito |
| 1 | resposta fora do esperado, ou o produto não tem aquela versão; no `gen --check`, um arquivo gerado está desatualizado; no `push`, a versão foi registrada, mas a cópia não pôde ser gravada (rode de novo) |
| 2 | uso errado, o esquema quebra uma regra, ou o arquivo mudou uma versão já registrada (rode o `next`); nada foi enviado nem gravado |
| 3 | sem a chave (nem token OIDC), ou o texto não é uma chave; nada foi enviado |
| 4 | chave ou token OIDC recusado; nada mudou |
| 5 | recusado pela nuvem, com o motivo: a versão já existe com outro conteúdo, ou o ajuste não cabe; nada mudou |
| 7 | pedidos demais agora (429); a mensagem diz quando tentar de novo |
| 8 | rede: sem conexão, erro de TLS ou tempo esgotado |
| 9 | nuvem indisponível agora |
| 10 | a nuvem não aceita token OIDC |

## `devui contract`

O nome anterior do `devui schema`. Os dois aceitam os mesmos comandos, e um roteiro que usa `contract` não precisa mudar. Continua servindo ao
formato anterior do esquema (`"format": 1`), para os produtos que já o usam: ali não há `next`, `--ts` nem `--rust`, e cada versão tem o seu
arquivo, dado inteiro no comando ([a referência do formato 1](formato-1.md)).

```
python tools/devui.py contract check thermostat.v1.json thermostat.v2.json
python tools/devui.py contract gen thermostat.v1.json thermostat.v2.json --c main/thermostat_contract.h --js web/thermostat_contract.js
python tools/devui.py contract push thermostat.v2.json --project-key pk_... --key-file ~/.devui-chave
```

## `devui firmware`

Publica o firmware do produto na nuvem e o implanta nas placas pelo OTA, com a mesma chave (ou o OIDC) do `publish` e
sem segundo fator: o CI do fabricante publica e dispara só com a chave. Todos levam as opções da chave e do endereço.

```
python tools/devui.py firmware publish build/termostato.bin --chip esp32s3 --security-version 1 --commit "$GIT_SHA" --notes-file NOTAS.txt --project-key pk_...
python tools/devui.py firmware publish build-v1/painel.bin build-v3/painel.bin --chip esp32p4 --project-key pk_...
python tools/devui.py firmware releases --project-key pk_...
python tools/devui.py firmware rollout --release 3 --product --project-key pk_...
python tools/devui.py firmware rollout --release 3 --product --failure-pct 2 --phase-minutes 120 --project-key pk_...
python tools/devui.py firmware rollout --release 3 --devices placas.txt --no-phases --project-key pk_...
python tools/devui.py firmware status --project-key pk_...
python tools/devui.py firmware status <implantação> --project-key pk_...
python tools/devui.py firmware pause|resume|complete|advance <implantação> --project-key pk_...
```

O `publish` manda o `.bin` cru do app (o `build/<projeto>.bin` do ESP-IDF ou o `.bin` do Arduino, nunca o `merged`;
no máximo 6 MB, o teto da nuvem; se cabe no slot de OTA, quem diz é a placa: a nuvem só oferece a imagem que cabe no
espaço que ela anuncia). A nuvem confere o cabeçalho da imagem e o chip, exige a versão de segurança
no piso do produto ou acima, assina o envelope com a chave de firmware do produto e guarda a release seguinte (ficam as 50
mais novas do produto, dentro de 3 GB de firmware por conta; passando de um dos dois, saem as mais antigas do mesmo
produto, e o que ainda não couber é recusado; a que está numa implantação e a versão vigente nunca saem).

| Opção do `publish` | O que faz |
|---|---|
| `--chip CHIP` | o chip-alvo, o nome do `HELLO` (`esp32`, `esp32s3`, `esp32c3`, `esp32c6`, `esp8266`...); obrigatório |
| `--version V` | a versão da release, de 1 a 32 bytes; **obrigatória no ESP8266** (a imagem dele não traz versão); no ESP-IDF, se vier, tem de ser a da imagem |
| `--security-version N` | a versão de segurança da release, de 0 a 4294967295; sem ela, o piso do produto (a maior já publicada). Abaixo do piso, a nuvem recusa |
| `--key-id HEX` | assina com esta chave de firmware do produto (16 hex): a release de transição, depois de girar a chave, assinada pela anterior, que leva a pública nova às placas |
| `--commit C` | o commit do código, guardado com a release (até 64 de `[0-9A-Za-z._/-]`) |
| `--notes TEXTO` | as notas da release: texto simples, sem HTML, até 2.000 caracteres e 4.000 bytes de UTF-8, sem caractere de controle além da quebra de linha e da tabulação. A nuvem as guarda com a release (fora do envelope assinado: a placa não as vê) e as mostra no portal, no app do dono (quando ele pode adiar) e nos e-mails ao dono da atualização aplicada e da adiada, sempre como texto. Um texto que começa com `-` vai como `--notes="- ..."` |
| `--notes-file ARQ` | as notas lidas de um arquivo de texto em UTF-8, no lugar de `--notes` (não os dois) |
| `--variant-of N` | põe as imagens na release `N` já publicada, como variantes, antes de qualquer implantação dela (veja abaixo) |

**Uma release com uma imagem para cada revisão do chip.** Há chips cujas revisões não rodam o binário uma da outra: a
P4 v3.x não roda a imagem da v0.x e da v1.x, e vice-versa. Para um produto com placas das duas, publique as duas imagens
numa release só, passando os dois `.bin` ao `publish`. O primeiro cria a release, com as notas e o commit, e os outros
entram nela como **variantes**, com a mesma versão, a mesma versão de segurança e a mesma chave. A nuvem lê a faixa de
revisões de cada imagem no cabeçalho dela, a mesma que o `esptool image_info` mostra ("Minimal chip revision" e
"Maximal chip revision", que vêm do `CONFIG_ESP_REV_MIN_FULL` e do `CONFIG_ESP_REV_MAX_FULL` do build). Na
implantação, cada placa recebe a imagem da revisão dela, que vem no `HELLO`. A placa de uma revisão que nenhuma imagem
cobre fica de fora como "sem imagem para a revisão": não recebe a oferta, não conta como falha e não segura a
conclusão. Uma imagem que falte entra depois com `--variant-of N`, enquanto a release não foi implantada. A nuvem
recusa, sem mudar nada:
- uma faixa que encosta na de outra imagem do mesmo chip (409 `overlapping_revisions`);
- outra versão, versão de segurança ou chave (409 `variant_mismatch`);
- uma release que já foi implantada (409 `release_in_rollout`).

Se a segunda imagem for recusada, a release fica com a primeira, e a mensagem dá o comando para mandar as que faltam.

O `rollout --release N` abre a implantação de uma release, uma aberta por produto: o produto inteiro (`--product`,
inclusive as placas que chegarem depois), uma placa (`--device ID`) ou uma lista (`--devices ARQ`: um id por linha,
com comentários `#`, até 1.000; `-` lê a entrada padrão, mas não junto com `--key-file -` ou
`--oidc-token-file -`).

A lista e o produto vão **em fases por padrão**, sem precisar pedir: 1 % → 10 % → 100 % das placas, cada fase com pelo
menos o mínimo de placas novas. A fase seguinte só abre depois do tempo mínimo e das confirmações, e a **parada
automática** pausa a implantação quando, nas fases abertas, mais que o limite das placas falhou ou reverteu (as falhas
de rede também contam); os administradores do produto recebem um e-mail com o motivo e a taxa. Uma placa sozinha
(`--device`) nunca vai em fases.

| Opção do `rollout` | O que faz |
|---|---|
| `--no-phases` | a lista ou o produto de uma vez, sem fases (o corpo leva `phased: false`) |
| `--failure-pct P` | o limite da parada automática: mais que P % das placas das fases abertas (de 0 a 100; padrão 5) |
| `--failure-min N` | as placas que a taxa pede antes de valer e as que cada fase acrescenta no mínimo (de 1 a 1.000; padrão 3) |
| `--phase-minutes M` | o tempo mínimo de cada fase, em minutos (de 0 a 10.080, uma semana; padrão 60) |

Os limites não combinam com `--no-phases` nem com `--device` (código 2, nada é enviado). Uma release de **ESP8266**,
que não volta sozinha se a imagem nova falhar, só vai a mais de uma placa depois de aplicada numa placa-piloto: antes,
a nuvem responde `409 pilot_required`, e a CLI diz o caminho (`rollout --release N --device <placa>`, esperar o
`applied` no `status`, concluir essa implantação e então disparar para a lista ou o produto).

O `status` sem id lista as implantações do produto; com o id, mostra a implantação e o estado de cada placa (todas as
páginas). O resumo diz a fase (`fase 2 de 3, até 6 placas`) e por que ela está pausada: à mão, ou pela parada automática,
com quantas placas falharam ou reverteram e o limite. `pause` só impede ofertas novas (o download já aceito termina),
`resume` retoma (depois da parada automática também: retomar aceita as falhas que já houve, e a parada volta a valer
para as novas), `complete` conclui, liberando o produto para a próxima (veja a versão vigente, abaixo), e `advance` abre a fase seguinte à mão, sem
esperar o tempo mínimo nem as confirmações, para quando as placas da fase aberta ficam desligadas (fica no registro do
produto; na última fase, ou sem fases, a nuvem responde `409 no_next_phase`).

**A versão vigente do produto.** A implantação do produto inteiro que se conclui bem segue valendo: a placa que chega
depois, ou que estava desligada, recebe a versão ao conectar, sem implantação nova. O `status` sem id diz qual é e se
está suspensa. O `complete` também torna a release vigente, quando pelo menos uma placa a confirmou e a implantação não
parou por falhas: as placas conectadas que as fases ainda não tinham alcançado a recebem na hora. Com `--no-current`,
não torna. Suspender, retomar e escolher outra release são do portal (Firmware, "Versão vigente"). Uma placa sem conectar
há 7 dias não segura a conclusão nem a fase.

Cada comando imprime o JSON da nuvem na saída padrão, para o CI ler (o número da release, o id da implantação), e um
resumo na saída de erro. Publicar e mexer numa implantação pedem uma chave criada por um **administrador** do produto
(a de um desenvolvedor da organização só lê) e um plano pago. Girar e revogar a chave de firmware continuam só no
portal, com o segundo fator.

| Código | O que houve |
|---|---|
| 0 | feito |
| 1 | resposta fora do esperado (403 da borda, 404 de um `--api` errado, resposta sem a release ou a implantação) |
| 2 | uso errado, ou um arquivo que não é imagem de app (o primeiro byte não é `0xE9`), acima do teto, o ESP8266 sem `--version`, um id ruim na lista; nada foi enviado |
| 3 | sem a chave (nem token OIDC), ou o texto não é uma chave; nada foi enviado |
| 4 | chave ou token OIDC recusado: errada, de outro produto, vencida, revogada ou conta suspensa; nada mudou |
| 5 | recusado pela nuvem, com o motivo: a imagem de outro chip, a versão que falta ou diverge, abaixo do piso, a chave de firmware revogada ou desconhecida, outra implantação aberta, a release que já saiu da guarda, placas de outro produto, a release ou a implantação que não existe, a release de ESP8266 sem a placa-piloto, os limites das fases fora da faixa, nenhuma fase a avançar; nada mudou |
| 7 | pedidos demais agora (429), ou trocas de token OIDC demais |
| 8 | rede: sem conexão, erro de TLS ou tempo esgotado |
| 9 | nuvem indisponível agora |
| 10 | a nuvem não aceita token OIDC |
| 11 | **sem permissão no produto**: a chave é de um desenvolvedor (só o administrador publica e dispara), ou a conta está no Grátis; nada mudou |

## `devui app`

As versões de um **Produto de Aplicação**: uma interface só para vários dispositivos do mesmo cliente. Você cria o
Produto de Aplicação no portal (Produtos > Produtos de Aplicação), diz quais produtos participam, e cada cliente que tem
um deles cria a própria aplicação. A chave é a dele (aba Chaves), por `--key-file` ou `DEVUI_PUBLISH_KEY`.

```
python tools/devui.py app publish web/ --app-product ID --requires placa=1.2.0
python tools/devui.py app release 7 --app-product ID --percent 10
python tools/devui.py app release 7 --app-product ID
python tools/devui.py app withdraw 7 --app-product ID
python tools/devui.py app versions --app-product ID
```

- **`publish`** guarda uma versão numerada, que não chega a ninguém até você liberar. `--requires APELIDO=VERSÃO` diz o
  firmware mínimo de um dispositivo (repita para cada um); `--use APELIDO` faz uma versão que usa só alguns deles;
  `--release` libera em seguida para todos.
- **`release`** entrega a versão a uma parte das aplicações (`--percent`, 100 sem ele). A parte só aumenta.
- **`withdraw`** retira a versão, de vez: quem a usava volta à mais nova das outras que atende.
- **`versions`** mostra as versões e os dispositivos.

Cada aplicação serve a versão mais nova liberada que todos os dispositivos ligados a ela atendem. A saída padrão é o
JSON da nuvem, e o resumo vai na saída de erro. Os códigos de saída são os do `publish`.

## `devui units`

Pré-registra no produto a placa ligada no cabo, sem ninguém copiar o `device_id` à mão. A unidade pré-registrada entra
no produto seja qual for a conta que a parear, também depois de um reset de fábrica.

```
python tools/devui.py units register --port COMx --project-key pk_... --key-file ~/.devui-chave-pre --label "SN 0042"
```

O comando reinicia a placa, lê a linha `identity ...` que o SDK escreve na serial em todo boot, confere o `device_id`
com a chave pública que veio junto e manda os dois à nuvem. A placa precisa estar com o firmware do produto rodando, com
o log em nível INFO. Se ela já rodou o firmware de **outro produto**, apague a flash antes de gravar: a identidade antiga
ainda seria trocada. O comando percebe os dois casos e sai com 12, sem registrar: a placa que avisa na serial que vai
trocar de identidade, e a que está com o firmware de um produto que não é o do `--project-key`. Este último exige o SDK
1.28.0 ou mais novo na placa: antes dele, a linha não diz o produto.

| Opção | O que faz |
|---|---|
| `--port PORTA` | a porta serial da placa (`COMx`, `/dev/ttyUSB0`); obrigatória |
| `--project-key pk_...` | o `project_key` do produto; obrigatório |
| `--key-file ARQ` | um arquivo só com a **chave de pré-registro** (`tfu_...`); `-` a lê da entrada padrão. Sem ele, a variável `DEVUI_PREREG_KEY`. Ela se cria no portal: **Desenvolvedor** > o produto > **Chaves de pré-registro**, e a chave de publicação não serve no lugar dela |
| `--label TEXTO` | a etiqueta da unidade no portal, até 64 caracteres (o número de série, por exemplo) |
| `--no-reset` | não reinicia a placa: espera você apertar o botão de reset dela |
| `--wait S` | segundos de espera pela placa; padrão: 30 |
| `--baud N` | a velocidade da serial; padrão: 115200 |
| `--api URL`, `--timeout S` | como nos outros comandos |

É o único comando que precisa de algo além da biblioteca padrão: o `pyserial`, que já vem no ambiente do ESP-IDF e do
esptool (`python -m pip install pyserial` nos outros). O `device_id` sai na saída padrão, e o resumo, na saída de erro.
O segredo do QR da etiqueta não é mostrado: gere o QR no portal, no Pré-registro do produto. Rodar de novo na mesma placa
não muda nada e sai com 0.

| Código | O que houve |
|---|---|
| 0 | pré-registrada agora, ou já estava |
| 1 | resposta fora do esperado (403 da borda, 404 de um `--api` errado) |
| 2 | uso errado; nada foi enviado |
| 3 | sem a chave de pré-registro, ou o texto não é uma; nada foi enviado |
| 4 | chave recusada: errada, de outro produto, vencida, revogada ou conta suspensa |
| 5 | recusada pela nuvem, com o motivo: a placa já tem dono (aceite-a no portal, em **Placas para reconhecer**), ou o teto de unidades aguardando da conta; nada mudou |
| 7 | pedidos demais agora (429) |
| 8 | rede: sem conexão, erro de TLS ou tempo esgotado |
| 9 | nuvem indisponível agora |
| 12 | a placa: a porta não abre, falta o `pyserial`, nenhuma linha de identidade válida chegou no prazo, o firmware é de outro produto, ou a placa ainda vai trocar de identidade; nada foi enviado |

## `devui keygen` e `devui pubkey`

```
python tools/devui.py keygen ~/.devui-assinatura.pem
python tools/devui.py pubkey ~/.devui-assinatura.pem
```

`keygen` cria uma chave de assinatura Ed25519 nova no arquivo (PKCS#8 PEM, o mesmo do
`openssl genpkey -algorithm ed25519`), nunca por cima de um arquivo que já existe, e o deixa legível só pelo seu
usuário (no Windows também: o comando troca as permissões herdadas da pasta por uma só, a sua). Depois mostra a
impressão e a chave pública, para registrar no portal (**Desenvolvedor** > o produto > **Chaves de assinatura**).
`pubkey` mostra de novo a impressão e a chave pública de uma chave que já existe. A chave privada nunca vai à nuvem
([Interface assinada](exemplo-led.md#interface-assinada)).

| Código | O que houve |
|---|---|
| 0 | feito |
| 2 | uso errado, o arquivo já existe, ou não deu para criá-lo legível só por você (nada foi escrito) |
| 3 | `pubkey`: o arquivo não é uma chave de assinatura que se lê |

## As variáveis de ambiente

| Variável | No lugar de |
|---|---|
| `DEVUI_PUBLISH_KEY` | `--key-file` |
| `DEVUI_PREREG_KEY` | `--key-file` do `units register` |
| `DEVUI_SIGN_KEY_FILE` | `--sign-key` do `publish` |
| `DEVUI_OIDC_TOKEN` | `--oidc-token-file` |
| `DEVUI_OIDC_AUDIENCE` | `--oidc-audience` |

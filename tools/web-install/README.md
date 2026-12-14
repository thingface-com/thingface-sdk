# Onboarding pelo navegador (F2 T12.3)

Uma página com o [ESP Web Tools](https://esphome.github.io/esp-web-tools/) **10.4.0**, servido da própria origem
(`ewt/`), grava o exemplo do LED numa placa e lhe dá o Wi-Fi pelo Improv Serial; no fim, o "Visit Device" do instalador abre
`https://app.thingface.com/parear?c=<código>`. Escopo: §6.11, §12.4 e §13.3. Esta é a página de **desenvolvimento**,
com o build de desenvolvimento (raízes de staging, gateway `gw.thingface.com:443`); a pública, com o firmware de release,
é a TF.7.

O link não vem do firmware: a nuvem manda a base de pareamento (`PAIR_BASE_URL`) no `HELLO_ACK`, o SDK a guarda na NVS e
o `improv.c` do exemplo junta o código (Q16). Por isso a página, depois do instalador, pergunta à própria placa
(`improv.js`, um cliente Improv sem dependências que guarda também as linhas do log da placa) e:

- com o link: mostra o código e o botão **Abrir o pareamento**, só se o link for `https://` de um dos portais
  (`app.thingface.com`), caminho `/parear` e um código de 8 caracteres base32 Crockford;
- sem o link: **para** e diz por quê, pelo que a placa escreveu na serial ("sem a base de pareamento da nuvem", ou
  "sem código de pareamento", o caso da placa que já tem dono), com o log à vista;
- sem Wi-Fi: pede a rede e manda pelo Improv.

| Arquivo | O que é |
|---|---|
| `index.html` | a página (CSP `script-src 'self'`: nada de CDN) |
| `pagina.js` | o passo 2: abre a porta quando o instalador fecha, pergunta à placa e decide |
| `improv.js` | cliente Improv Serial e a conferência do link (`checkPairUrl`, `explainNoUrl`) |
| `montar.py` | monta a pasta servida: a página, o ESP Web Tools em `ewt/` (o tarball do npm, recusado se o sha512 não for o do registry, fixado no script), os binários e o `manifest.json` (partes e offsets do `flasher_args.json`) |
| `prova/` | a prova em placa (Chromium + ESP Web Tools de verdade, placa de verdade) e os testes do `improv.js` |

## Montar e servir

O firmware compila na VM (`thingface-hub/tools/vm/na-vm.sh`), com `sdkconfig.local` **sem Wi-Fi** (o Improv dá a
rede) e o gateway da VPS:

```
CONFIG_EXAMPLE_WIFI_SSID=""
CONFIG_EXAMPLE_WIFI_PASSWORD=""
CONFIG_EXAMPLE_GATEWAY_HOST="gw.thingface.com"
CONFIG_EXAMPLE_GATEWAY_PORT=443
```

e `main/ca.pem` = as raízes de staging. O firmware de controle é o mesmo com
`CONFIG_EXAMPLE_GATEWAY_HOST="gw-sem-base.invalid"`: a placa nunca chega à nuvem, logo nunca recebe a base.

```
python tools/web-install/montar.py --saida <pasta> examples/led/build/esp32c6 --controle examples/led/build/esp32c6-controle
python -m http.server 8765 --bind 127.0.0.1 -d <pasta>
```

Abra `http://localhost:8765/` (o Web Serial exige https ou localhost). `http://localhost:8765/?controle` usa o
`manifest-controle.json`.

## Prova em placa (`prova/`)

O Web Serial pede um clique num diálogo nativo do Chrome para escolher a porta, que nenhuma automação alcança. A prova
roda a página num Chromium (Playwright) com o ESP Web Tools 10.4.0 de verdade e troca só o `navigator.serial`: os bytes
e os sinais (DTR/RTS) passam pelo Playwright para o Node, que abre a COM com o `serialport`. A gravação (esptool-js), o
Improv do instalador e o passo 2 da página rodam como no navegador.

```
cd tools/web-install/prova && npm ci && node --test
WIFI_SSID=... WIFI_PASS=... node prova.mjs --site <pasta> --porta PORT [--controle] [--sem-instalar] [--capturas <pasta>]
node prova.mjs --site <pasta> --porta PORT --usb 303a:1001 --sem-erase --so-improv   # só: achou o Improv depois de gravar?
```

Medido em 16/10/2026 na C6 de teste (CH343), SDK `ec13552`, firmware compilado na VM, gateway da VPS:

- **Placa apagada até o link** (`erase-flash` antes, e o "Erase device" do instalador): o ESP Web Tools reconheceu o
  C6, apagou e gravou em 63 s (115200 baud), achou o Improv logo depois do boot, pediu o Wi-Fi depois dos ~9 s da
  varredura vazia e, 5,8 s depois do "Connect", mostrou **Visit Device** =
  `https://app.thingface.com/parear?c=44YVG2AD`; fechado o instalador, a página abriu a porta e mostrou o mesmo
  código em 0,8 s. Na VPS: `novo no limbo device="qfd75wqk"` e `código de pareamento guardado … ttl=600`. Repetido:
  `KFYC07AP` (dispositivo `if4tw57e`).
- **Controle** (`?controle`, gateway `gw-sem-base.invalid`, placa apagada pelo instalador): "Device connected to the
  network!" sem **Visit Device**; a página parou em "A placa ainda não tem a base de pareamento", com a linha da placa
  `improv: URL de redirecionamento: nenhuma (sem a base de pareamento da nuvem)`.
- **Só o passo 2**, numa placa já gravada: o link em 0,6 s; logo depois de reiniciar a placa pelo EN, a página esperou o
  Wi-Fi gravado e a conexão (14 s) e mostrou o código novo.
- **ESP Web Tools da própria origem** (depois da revisão: a SRI só cobria o `install-button.js`, e os pedaços que ele
  importa, inclusive os stubs que rodam na RAM da placa, vinham do jsDelivr sem conferência): reinstalado sem
  "Erase device" (identidade `if4tw57e` mantida, nenhum "novo no limbo" na VPS), em 2 rodadas seguidas a gravação levou
  ~58 s, o instalador achou o Improv logo depois, e o Wi-Fi dado de novo trouxe Visit Device = `…/parear?c=X62JKVPQ`
  e `…YC1SEBA8`, o mesmo código da página; 7 arquivos de `ewt/` carregados (entre eles `stub_flasher_32c6-*.js` e
  `esp32c6-*.js`), nenhuma requisição fora da origem. Controle: um byte trocado no tarball e o `montar.py` recusa, sem
  criar a pasta.
- `node --test`: 6 testes do `improv.js`; quatro mutações (aceitar outro host, aceitar checksum errado, não reconhecer
  a linha "sem a base", ignorar o erro da placa) reprovam um teste cada.

Achado da T12.3, corrigido na F2 T12.8: em 2 de 4 reinstalações sem erase, o instalador não achou o Improv depois
de gravar (33 s em "Wrapping up", depois o painel sem Improv). A causa estava nos bytes da serial (`PROVA_RAW`): uma
linha de log entrava no meio de um pacote Improv, ou um pacote no meio de uma linha (`device_IMid`,
`\x03#\tdevui_led\x01I (2733) devui: pilha da…`). O VFS do console do IDF escreve direto na FIFO, ao lado do driver
que manda os pacotes, e o ESP Web Tools só aceita um pacote no começo de uma linha. Quando a vítima é a resposta ao
"device info", ele espera os 30 s do `new_install_improv_wait_time` e desiste. O `improv.c` agora põe o console no
driver, manda cada pacote numa linha própria e segurando o lock do `stdout`, e não segura mais a resposta na task que
lê a serial. Medido em 16/10 com `--so-improv`: C6 sem erase com o firmware de produção (gateway da VPS, placa com
dono), 8 de 10, com pacote partido em 3 das 10 rodadas; corrigido (gateway local, placa no limbo), C6 10 de 10 e S3
(`--usb 303a:1001`) 10 de 10, sem nenhum pacote partido. Na S3 a base também deu 10 de 10, porque as respostas dela saem em
1,7 s, antes do Wi-Fi e da rajada de log.

Não medido: se o Chrome real reinicia a placa ao abrir a porta (a prova abre com DTR e RTS ligados, sem reiniciar); a
página trata os dois casos (espera o boot e o Wi-Fi gravado).

## Teste final no Chrome

1. Monte a pasta e sirva em `http://localhost:8765/` (acima). Ligue a placa no USB e feche qualquer monitor serial
   nela.
2. No Chrome, abra `http://localhost:8765/`, clique em **Conectar e gravar** e escolha a porta da C6.
3. No instalador: **Install** → marque **Erase device** → **Next** → **Install**. A gravação leva ~1–2 min.
4. **Next** → o instalador procura redes por ~9 s e mostra o formulário: rede de 2,4 GHz e senha → **Connect**.
5. **Feche o instalador** (não use o **Visit Device**): a página pergunta à placa e mostra o código atual (passo 2);
   **Abrir o pareamento** abre `https://app.thingface.com/parear?c=<código>`. Entre, confira o código e pareie.

Por que não o Visit Device (16/10, no Chrome): o link dele leva o código do boot em que o Improv deu o
Wi-Fi; a C6 reiniciou de novo quando o instalador soltou a porta (12:13:18Z, `reset_reason=1`), e cada boot gera um
código novo, então o portal disse "Esse código não vale". O passo 2 abre a porta depois disso e lê o código em vigor.

Controle: com `http://localhost:8765/?controle`, o mesmo roteiro termina sem **Visit Device**, e a página, ao fechar o
instalador, para em "A placa ainda não tem a base de pareamento" com o log da placa.

## Publicar (install.thingface.com)

Provisório (16/10): a página fica atrás do Access (app de host exato, só ele) até a abertura, e
o lugar definitivo é o portal (`app.thingface.com/instalar`). O Worker `thingface-install` (`bytewires-install` até a R6.4 da troca, renomeado em 27/10/2026) não tem código, só os
arquivos da pasta do `montar.py`:

```
python tools/web-install/publicar.py --site <pasta> --segredos <json com conta e token>   # --mostrar só lista
```

O token é de conta, só com "Workers Scripts: Edit". O domínio (Workers custom domain) e o app do Access do host são
feitos à parte, **o Access antes do domínio**: o curinga `*.thingface.com` está em Bypass, e um host novo sem app
exato nasce público. O script confere cada arquivo publicado contra o local pelo workers.dev do Worker e o desliga no
fim. O HTML e o manifesto vão com `no-store, no-transform`: a zona `thingface.com` tem o Web Analytics injetado em
todos os hosts, e o `no-transform` é o que impede a injeção do beacon (a CSP o bloquearia, com erro no console).

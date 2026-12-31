# O que mudou

O SDK segue versões semânticas abaixo de 1.0.0 até o lançamento: o MINOR sobe com o que é novo para quem usa o SDK, o
PATCH com uma correção ([As versões do SDK](compatibilidade.md#as-versões-do-sdk)). Uma mudança só de documentação não
sobe o número: a entrada dela fica em "Ainda sem versão", sob "Documentação", e vai junto na próxima versão. A placa
manda a versão no `HELLO`, e o portal a mostra na saúde do dispositivo. Cada versão diz a versão do protocolo `devui.1`
que fala; a API v1 está congelada desde 16/10/2026, e daqui em diante ela só cresce por adições
([Compatibilidade](compatibilidade.md)).

## 1.35.0 (31/12/2026), protocolo 1.2

- **Canal direto: fechar uma conexão com dados por mandar não arrisca mais derrubar o programa.** Se a conexão fechava enquanto a biblioteca do WebRTC ainda contava o que faltava
  sair, como numa rede lenta, numa transferência cancelada ou quando a página se conectava de novo, um pedaço de memória já liberado podia ser usado, e o programa podia cair. É raro, e
  nada muda no seu código. Vale para programas em C, C++ e Rust que usam o canal direto, no Linux e no Windows, desde a primeira versão com ele. As placas não eram afetadas.
- **SDK de computador, para quem roda os testes do repositório:** a duração dos testes com dados aleatórios não muda mais quando o relógio do computador é acertado no meio.
- **A senha de uma mensagem não atendida também é apagada, nas placas e no computador.** A 1.34.0 apagava a senha que uma action do [esquema](esquema.md) recebia e atendia. Mas, se o SDK
  descartava a mensagem, uma cópia podia ficar na memória da conexão. Agora ela também é apagada. Nada muda no seu código. Onde ela podia ficar:
  - **No computador:** a sessão da página já tinha fechado, a mensagem veio como texto, que o SDK recusa, ou a conexão caiu no meio dela.
  - **No ESP8266:** a sessão da página já tinha fechado.
  - **Na família ESP32, no ESP-IDF, no Arduino e em Rust:** a mensagem veio como texto, passou do tamanho máximo, ou faltou memória para recebê-la.
  - **O que o SDK apaga, e o que não:** ele apaga as cópias que ele mesmo faz da senha que chega numa action. Não apaga a cópia que o seu programa guardar, nem as mensagens que o
    seu programa lê por conta própria. E a chave do dispositivo continua na memória enquanto o SDK roda, porque ele a usa para se conectar.
- **ESP32-C3: a senha do Wi-Fi não fica mais na pilha depois do uso.** O [Wi-Fi pelo celular](wifi-pelo-celular.md) e o Improv pela serial já mandavam apagar essas cópias, mas o compilador tirava parte
  das limpezas, por achar que ninguém leria mais aquela memória. Agora o compilador as mantém. Os outros chips RISC-V, como o ESP32-C6, usam o mesmo código e recebem o mesmo conserto; no ESP32-S3
  as limpezas já estavam no programa. No Improv pela serial, em todos os chips, o último pacote recebido também passa a ser apagado. O Wi-Fi do chip guarda a senha dele, para se reconectar.
- **Computador, no Linux: uma rede lenta não derruba mais a conexão de quem manda muito.** O sistema deixava até 4 MB esperando no socket e só voltava a aceitar dados depois de escoar um
  terço disso. Numa rede lenta isso podia passar de 10 s, e o SDK encerrava com "envio parado", com a conexão andando. Agora esperam ali cerca de 16 KB, e numa queda se perde
  menos do que já tinha sido aceito. A nuvem do ThingFace já limita a 16 KB as mensagens a caminho, e com ela o caso é raro. As placas não mudam. O envio de
  arquivos usa o mesmo limite. Numa rede de poucos KB/s, a conexão ainda pode ser encerrada assim.
- **A placa usa os recursos do celular:** manda avisos e alertas, e programa alarmes que tocam mesmo com ela desligada. Vale para o ESP32, o ESP8266, o computador e
  Rust. O produto precisa declarar o recurso, e a pessoa precisa permitir no aplicativo. Enquanto a nuvem não tiver os recursos, `devui_notify`
  responde `ESP_ERR_NOT_SUPPORTED`, e a lista de alarmes volta com `DEVUI_DB_INVALID`. O guia é [Recursos do celular](recursos-do-celular.md).
  Eles ainda não estão no aplicativo da Google Play: chegam aos celulares numa próxima versão dele.
  - **`devui_notify(texto, tipo, nível, rota)`** manda um aviso (`DEVUI_NOTICE`) ou um alerta (`DEVUI_ALERT`), mesmo sem ninguém com a
    interface aberta. Vai no máximo uma vez, e nada fica guardado para depois. Acima do limite da nuvem, responde `DEVUI_ERR_OVER_QUOTA`
    até a espera acabar; o alerta não espera pelo limite dos avisos. No modo cofre, só o tipo e o nível saem da placa.
  - **`devui_alarms_set(n, etiqueta, alarme, cb, ctx)`** troca a lista de alarmes da placa, de até 64. O SDK pede um alarme de cada vez ao
    seu código, e a lista nunca fica inteira na RAM. Com uma etiqueta, a placa que reinicia não manda de novo a lista que já está em vigor.
    `devui_alarms_get` diz a versão, o número de alarmes e a etiqueta da lista em vigor. No modo cofre, responde `ESP_ERR_NOT_SUPPORTED`.
  - **A tela que o toque abre** vai com ou sem a barra na frente, `"/remedios"` ou `"remedios"`, no aviso, no alerta e no alarme. É a mesma
    [rota](rota.md) da sua página.
  - **`DEVUI_EV_PHONE`** conta o que aconteceu no celular: o alarme tocou, parou ou foi adiado, o alerta parou, alguém pediu socorro ou o
    socorro terminou. Só chega ao programa que liga `DEVUI_OPT_PHONE` nas `options`.
  - **No Arduino:** `DevUI.notify`, `DevUI.alarmsSet` e `DevUI.alarmsGet`. **Em Rust:** `notify`, o módulo `alarms` e `Event::Phone`.
  - **Quem não usa** não muda nada no código e não gasta RAM a mais. No ESP8266, a flash cresce 1,1 KB.
- **CLI:** `devui phone push` e `phone get` gravam e mostram os recursos do celular que o produto declara. Para a interface de vários
  dispositivos, use `--app-product ID` (Produto de Aplicação) ou `--app ID` (aplicação sem ele) no lugar de `--project-key`; só `alarm`,
  `location` e `ble` ([Recursos do celular](recursos-do-celular.md#a-interface-de-vários-dispositivos)).

### Documentação

- **Prove uma action sem escrever a página:** os guias do [LED](quickstart.md#6-acender-o-led-pelo-celular) e do [esquema](esquema.md#responder) mostram a aba **Testar** do portal, que mostra o estado ao vivo e
  chama as actions numa placa sua.
- **[Depois de uma action](api-de-dispositivos.md#depois-de-uma-action), na API:** se a placa cair antes de mandar o estado, a nuvem o pede quando ela volta. O guia diz até quando e com quais limites.
- **Um guia e quatro exemplos dos recursos do celular:** [o guia](recursos-do-celular.md) vai da declaração no produto aos problemas comuns. Três exemplos são de placa, no Arduino:
  [um aviso](../arduino/examples/AvisoNoCelular/AvisoNoCelular.ino), [um alerta](../arduino/examples/AlertaNoCelular/AlertaNoCelular.ino) e
  [os alarmes](../arduino/examples/AlarmesDaPlaca/AlarmesDaPlaca.ino). O quarto é [uma interface](../examples/celular/README.md) com alarme, localização, socorro e
  Bluetooth, que roda no computador, sem placa nem celular.

## 1.34.0 (30/12/2026), protocolo 1.2

- **Quem usa Rust no ESP-IDF com a 1.33.0 precisa atualizar.** Com a configuração padrão, a placa não conectava: o build de release, que é o normal,
  recusava o `casa::begin(c"pk_...")` e o `devui::start` com `NotSupported`. Agora o `Config::default()` leva ao endereço certo, como em C. O defeito
  também está nas versões anteriores. Quem já escrevia o `host` no programa não era afetado.
  - **Confira o seu `build.rs`:** a linha `embuild::espidf::sysenv::output();` faltava no guia, e sem ela a compilação falha no fim. Ela pede o
    `embuild` em `[build-dependencies]` ([o guia corrigido](../bindings/rust/README.md)).
  - **Um exemplo pronto para gravar:** a [Casa em Rust](../examples/casa-rust/README.md), com a página. Compila para o ESP32, o ESP32-S3, o C3, o C6 e o P4; foi provado
    numa placa com ESP32-S3.
  - **A página também sai da compilação:** `devui_build::page("casa.json", "web")`, no `build.rs`, gera o `casa.js` e empacota a página para o firmware.
  - **Quando o C do SDK fica fora do build,** a compilação para e diz o que conferir.
  - **Para usar o `thing` em outra thread,** dê a ela 8 KB de pilha: os 3 KB de fábrica do ESP-IDF não bastam.
- **Um programa que manda sem parar não atrasa mais os pedidos.** Com um `devui_send` a cada volta do laço, a placa demorava a ler o que vinha da
  página: num ESP32-S3, um pedido chegou a esperar 5,6 s. Agora, com as mesmas mensagens, espera até 0,1 s. Vale para a família ESP32, no ESP-IDF, no Arduino e
  em Rust, e para o computador. A ordem das mensagens é a mesma, e nada muda no seu código.
- **As senhas não ficam mais na memória do SDK.** Quando uma action do [esquema](esquema.md) recebe uma senha, o SDK já apagava a mensagem depois do uso, mas podiam
  sobrar cópias na memória da conexão e em mensagens descartadas. Agora elas também são apagadas: no ESP8266, na família ESP32 e no computador, com
  o OpenSSL 3, que é o dos pacotes prontos. A cópia que o seu programa guardar continua por conta dele.
- **ESP8266: a conta de RAM do [esquema](esquema.md) mostrava 48 B a menos,** no `casa.h` e no `schema gen`. Agora mostra o valor certo; o uso real não mudou.
- **Canal direto, no Linux: uma mensagem grande não chega mais embaralhada.** Em casos raros, com a máquina atrasada, a página mandava mais de cerca de 16 KB logo na abertura e o programa recebia a mensagem
  com o tamanho certo e o conteúdo trocado, sem erro. Duas mensagens pequenas seguidas também podiam trocar de ordem. Vale para programas em C, C++ e Rust que usam o canal direto, desde a primeira versão com ele. As
  placas e o Windows não eram afetados.
- **SDK de computador:** compilar o repositório em Release com o gcc do Ubuntu não para mais num aviso falso do compilador.

### Documentação

- **Mande quando o valor mudar,** e não a cada volta do laço: o conselho está nos guias do [Arduino](arduino.md) e do [computador](sdk-de-computador.md), com o motivo.

## 1.33.0 (30/12/2026), protocolo 1.2

- **O esquema: você descreve a placa num arquivo, e o SDK cuida das mensagens.** Um arquivo pequeno diz o que a sua placa tem (a temperatura, a luz
  acesa) e o que ela faz (abrir o portão). Dele sai o código da placa e o da página. No programa, `thing.luz = true` já mostra a mudança em todas as telas,
  e um toque no celular muda a mesma variável. Você não monta JSON, não lê mensagem e não escolhe a hora de enviar.
  - **Como começar:** o [guia do LED](quickstart.md) leva da placa na caixa ao LED aceso pelo celular, no Arduino IDE, no PlatformIO ou no ESP-IDF.
    Depois, [o esquema](esquema.md) mostra o resto: números, textos, listas, ações com resposta, histórico e versões. O exemplo
    [Casa](../examples/casa/README.md) está pronto para gravar, no ESP-IDF e no [Arduino](../arduino/examples/Casa/README.md).
  - **Onde funciona:** na família ESP32 e no ESP8266, em C++ e em C; em Rust, no ESP-IDF; e no [computador](sdk-de-computador.md).
  - **Quem gera o código:** no PlatformIO e no ESP-IDF, a própria compilação. No Arduino IDE, o portal: a aba **Esquema** do produto monta o esquema, publica a
    página e entrega os arquivos prontos. No terminal, o [`devui schema`](cli.md#devui-schema).
  - **De outro sistema:** a [API](api-de-dispositivos.md) muda valores e chama as ações pelos nomes do esquema.
  - **O que não muda:** a placa que você já tem continua como está, em JSON ou com o [`devui_publish`](formato-1.md), e as mensagens dela são as mesmas, byte a byte.
    Atualizar o SDK não liga o esquema: ele só vale quando o seu programa o usa. Placas dos três jeitos convivem no mesmo produto.
- **Quanto custa,** medido compilando o mesmo programa, uma casa com temperatura, lâmpada e portão, para Arduino:

  | A mais nesta versão, para quem não muda nada | ESP32 | ESP32-S3 | ESP8266 |
  |---|---|---|---|
  | Em JSON: flash | 456 B | 412 B | 112 B |
  | Com `devui_publish` (`DevUI.publish`): flash | 1.212 B | 1.116 B | 896 B |
  | RAM fixa, nos dois | 8 B | 8 B | 0 |

  | O mesmo programa com o esquema, comparado ao | ESP32 | ESP32-S3 | ESP8266 |
  |---|---|---|---|
  | feito em JSON: flash | 29.836 B | 27.492 B | 30.412 B |
  | feito em JSON: RAM fixa | 1.528 B | 1.528 B | 1.184 B |
  | feito com `devui_publish`: flash | 10.276 B | 9.704 B | 11.028 B |
  | feito com `devui_publish`: RAM fixa | 416 B | 424 B | 232 B |

  Da RAM a mais sobre o JSON, 512 B são a memória do histórico, que o programa em JSON não tem.
- **ESP8266 com atualização remota: 1.600 B de RAM livres a mais.** As tabelas que conferem a assinatura do firmware ficavam na RAM; agora ficam na
  flash. O tempo da conferência é o mesmo, o firmware não cresce, e nada muda no seu código. Vale para quem usa o
  [`DevUIOta`](ota.md#esp8266) no ESP8266; nas outras placas, e sem ele, nada muda.
- **Arduino:** compilar com todos os avisos ligados não mostra mais `"/*" within comment` em `devui_wifi_arduino.c`.
- **ESP8266, com a biblioteca montada para outro servidor** (`pack_arduino.py --endpoint`): a placa ignorava esse endereço e procurava a nuvem de produção. Corrigido.

### Documentação

- **Guias novos:** [Do zero ao LED no celular](quickstart.md) e [O esquema](esquema.md). O guia que estava no lugar do primeiro virou
  [O exemplo do LED no ESP-IDF](exemplo-led.md), sem perder nada, e o do contrato virou a [referência do formato 1](formato-1.md).
- **A [API de dispositivos](api-de-dispositivos.md) responde com nomes em inglês.** Os erros vêm com os nomes antigos ao lado, por enquanto; na lista de ações e no corpo dos webhooks, a troca é de uma
  vez: [o que muda para quem já a usa](api-de-dispositivos.md#o-que-muda-para-quem-já-usa). É da nuvem: o firmware não muda.

## 1.32.3 (30/12/2026), protocolo 1.2

- **ESP32: uma conexão que fica muda não gasta mais memória.** Quando a nuvem ou a rede paravam de responder sem fechar a conexão, a placa
  reconectava sozinha, mas a memória da conexão antiga não voltava: cerca de 6 KB por vez, até reiniciar. Uma placa ligada há muito tempo numa rede
  instável podia ficar sem memória. Agora ela volta, segundos depois da troca. Vale para o ESP-IDF e para o Arduino, em toda a família
  ESP32, e o defeito está em todas as versões até a 1.32.2. O ESP8266 e o computador não o têm.
  - Uma queda com a placa quase sem memória também podia deixar para trás uma mensagem que chegava em partes. Também corrigido.

### Documentação

- [O que um erro quer dizer](confirmacao.md#o-que-um-erro-quer-dizer): por quanto tempo uma placa que caiu ainda aparece "Online", com e sem a
  interface aberta, e o que acontece com o comando que ficou no caminho.
- **O SDK se instala pelo nome no PlatformIO** (`thingface-com/ThingFace`), no Arduino IDE (`ThingFace`) e no ESP-IDF, sem clonar o repositório:
  [A biblioteca Arduino](arduino.md#instalar) e o passo a passo do [`Hello8266`](../arduino/examples/Hello8266/README.md). No
  ESP-IDF, `idf.py add-dependency "thingface/devui"` ([Quickstart](exemplo-led.md#2-pegar-o-exemplo)).
- [O contrato](formato-1.md) diz com clareza quem lê o histórico: o convidado como administrador também lê.
- **O histórico agora se liga no portal,** por quem edita o produto, na aba "Mensagens e histórico". Antes, era preciso pedir.
- **Webhook com as medições do histórico:** ao criar um webhook, marque "Mandar também as medições do histórico", e a nuvem manda cada medição
  assim que a guarda ([a API de dispositivos](api-de-dispositivos.md#as-medições-do-histórico)). É da nuvem: o firmware não muda.

## 1.32.2 (28/12/2026), protocolo 1.2

- **ESP8266: o fuso e o idioma da conta ficam guardados na placa,** como nas outras. Antes, a cada partida, a hora local só ficava certa depois de
  conectar; sem internet, saía no fuso do firmware. Agora ela já parte no fuso da conta, desde a segunda partida com esta versão.
  - **O que muda no seu código:** o `DEVUI_EV_PREFS` vinha a cada partida, e agora só vem quando algo muda. Se o seu firmware espera por ele para
    saber o fuso ou o idioma, leia também `devui_get_prefs()` depois do `devui_start` ([Fuso e idioma da conta](preferencias.md)).
  - **Voltar a um firmware anterior** continua possível: ele não vê esse registro e lê o resto como antes.
  - Ao desvincular a placa, o fuso e o idioma do dono anterior são apagados da flash.

## 1.32.1 (28/12/2026), protocolo 1.2

- **ESP8266: o fuso da conta não estoura mais a pilha do sketch.** O SDK aplicava o fuso e chamava o `DEVUI_EV_PREFS` de dentro de um `yield()` do
  seu código. Com um buffer local grande nesse momento, como o de um servidor web enviando, a placa podia reiniciar logo depois de conectar
  (`Stack smashing detected` ou `Exception (2)`). Agora os dois acontecem entre uma volta e outra do `loop()`. O evento continua vindo com o fuso já
  aplicado. Se o seu `loop()` nunca retorna, ele não chega: deixe o `loop()` terminar cada volta.

## 1.32.0 (28/12/2026), protocolo 1.2

- **[O contrato da tela e do histórico](formato-1.md), com `devui_publish`** (`DevUI.publish` no Arduino), no ESP32, no ESP8266 e no
  computador. O firmware preenche um struct, e o SDK manda sozinho só o que mudou, em binário, sem os nomes dos campos. O mesmo contrato
  pode dizer quais valores viram **histórico**: a placa guarda as amostras até a nuvem confirmar. O histórico só funciona quando a nuvem o liga no
  produto; sem isso, a tela funciona e as amostras esperam. Um firmware que não chama `devui_publish` segue igual, em JSON.
- **Funções novas:** `devui_publish`, `devui_time_ms` (a hora da nuvem), `devui_history_status`, `devui_history_flush` e
  `devui_history_give`; e os eventos `DEVUI_EV_HISTORY_SAMPLE`, `DEVUI_EV_HISTORY_WANT` e `DEVUI_EV_HISTORY_STORED`, para quem guarda as
  amostras no próprio programa.
- **CLI:** `devui contract` confere o contrato, gera o cabeçalho do firmware e o módulo da página, registra a versão no produto e ajusta as
  frequências sem firmware novo ([a CLI](cli.md#devui-contract)).
- **Modo local:** a placa serve também o `/_devui/contract.js`, a parte da lib que lê o contrato, e a cópia do `/_devui/v1.js` está em dia
  com a da nuvem.
- **`tools/contract-sim`:** um dispositivo com contrato na linha de comando, para testar sem placa.
- **SDK de computador em ARM de 32 bits (armv7):** a crate de Rust compila numa placa como a Orange Pi One, em que antes parava nos testes de
  medida. Não há pacote pronto para ela: [compile do código](sdk-de-computador.md#sistemas).
- **ESP8266: reconectar com pouca memória não reinicia mais a placa.** Com cerca de 6 a 7 KB de heap livre na hora de abrir a conexão, a
  leitura dos certificados derrubava o programa (`Unhandled C++ exception: OOM`). Agora a abertura falha, o log diz `sem memória para a
  abertura`, e a placa tenta de novo. A memória que a conexão pede não mudou.

### Documentação

- **[Rota](rota.md), guia novo:** a interface diz qual tela está aberta, e o voltar, o avançar e o F5 do navegador e o voltar do Android passam a
  funcionar dentro dela. O endereço copiado abre na mesma tela, e o aplicativo cria um atalho para ela, com o nome e o ícone que a interface
  sugerir. No código, a rota se escreve sem barra no começo: `agenda/2`. No aplicativo, o voltar e o atalho existem a partir da versão 0.1.17. O recurso é da lib da página: o firmware não muda, e uma interface que não o usa segue igual.
- **Ícone do dispositivo:** o `<link rel="icon">` do `index.html`, com um PNG da sua pasta `web/`, vira o ícone do atalho no celular, a partir da
  versão 0.1.17 do aplicativo ([as medidas](rota.md#as-medidas-do-ícone)).
- **Exemplo novo**, [`examples/rotas`](../examples/rotas/README.md): três telas, um editor e uma janela de confirmação com rota. Roda no computador,
  sem placa.
- **O menu no celular usa a rota:** quem copia o código agora ganha o voltar e o atalho de cada aba. **Já copiou?** O menu antigo continua
  funcionando; para ganhar o recurso, troque só o `<script>`, que agora é `type="module"` ([o código](aparencia.md#o-código-do-menu)).
- **Menu no celular:** [Aparência](aparencia.md#o-menu-no-celular) traz o menu inferior do aplicativo adaptado para a interface
  do dispositivo, com o código para copiar, as medidas e as cores.
  **Copiou o código antes desta correção?** No celular, a barra descia e voltava ao tocar numa aba à direita. Ponha as telas
  dentro de `<div class="screens">`, com o menu fora dela, e troque `html { overflow-x: clip; }` por
  `.screens { overflow-x: clip; }`. O espaço embaixo da barra agora respeita também a faixa de gestos do aparelho.
- **`thingface-ui` 1.0.1:** no motor do Safari, o controle deslizante, a caixa de marcar, o botão de opção, a lista e a cor, e
  também a data, o botão e a caixa de texto longo sem classe, não mostravam o foco do teclado. Agora mostram. Nos outros
  navegadores nada muda. Quem usa o `@1` recebe sem fazer
  nada; quem copiou os arquivos, copie de novo o `thingface-ui.css` ([Aparência](aparencia.md#as-versões-do-link)).

## 1.31.0 (24/12/2026), protocolo 1.2

- **A resposta que é só leitura: `devui_reply_read_only`** (`DevUI.replyReadOnly` no Arduino, `reply_read_only` em Rust),
  no ESP32, no ESP8266 e no computador. A placa que só leu, sem fazer nada, responde com ela, e a chamada da API ou de outra
  placa não vira registro nos eventos do dispositivo: perguntar o estado a cada minuto não esconde mais os comandos.
  **Nunca a use para um pedido que fez alguma coisa.** O `devui_reply` não mudou, e um firmware antigo segue igual
  ([A resposta que é só leitura](api-de-dispositivos.md#a-resposta-que-é-só-leitura)).
- **CLI:** `devui app` publica, libera em partes e retira as versões de um **Produto de Aplicação**, a interface única
  de vários dispositivos do mesmo cliente ([a CLI](cli.md#devui-app)).
- **CLI:** `devui publish --min-firmware V` publica a interface só para as placas no firmware V ou mais novo; as outras
  seguem com a de antes que atendem ([a CLI](cli.md#só-para-as-placas-de-um-firmware-novo)).

### Documentação

- **[Aparência](aparencia.md):** guia opcional das cores do ThingFace, nos temas claro e escuro, para a interface do
  dispositivo combinar com o portal e o aplicativo, com as cores, a letra e os
  componentes servidos pela nuvem, por versão (`/_devui/lib/thingface-ui@1/`), sem ocupar o firmware, e uma página de exemplo
  ([`visual/web`](../visual/web/index.html)). Conta também como saber o tema antes de a página aparecer, pelo `#theme=` do
  endereço.
- **Placa offline:** o portal, os links e o aplicativo mostram, acima da interface, a tarja que diz que o dispositivo está
  offline. O que continua com a sua página está em [Aparência](aparencia.md#com-a-placa-offline).
- **Exemplos:** as páginas de `led`, `ola`, `formulario`, `painel`, `ota`, `estado-da-placa`, `wifi-celular`,
  `app-duas-placas` e `computador` usam essas cores e seguem o tema da pessoa. O que elas fazem não mudou.

## 1.30.0 (23/12/2026), protocolo 1.2

- **Canal direto entre a página e um programa de computador**, por WebRTC, sem passar pela nuvem: vídeo ao vivo, arquivos
  grandes, sinais rápidos. Mensagens inteiras de até 4 MB, 16 fluxos independentes e pedidos com resposta por uma conexão à
  parte. No programa, `cfg.direct` e as funções `devui_direct_*`, em C e em Rust (a feature `direct` da crate `devui-pc`); na
  página, `dev.direct()`. A API é estável desde esta versão ([Canal direto](canal-direto.md)).
- **Quem pode abrir:** o dono, os operadores e os leitores; um convidado por link, só se o dono permitir naquele link. O
  acesso retirado fecha o canal. Cada lado vê o endereço IP do outro.
- **Quando a rede não deixa os dois se conectarem**, os planos pagos usam um servidor de passagem (TURN), com uma cota por
  mês. Acabada a cota, só a conexão direta continua, sem cobrança a mais.
- **Exemplo novo**, [`direto.rs`](../bindings/rust/devui-pc/examples/direto.rs), com a
  [página dele](../examples/computador/direto.html).
- **Conserto, no computador: o reset de fábrica pedido dentro de um callback** ficava só na memória até o callback voltar. Um
  programa que terminava logo depois de pedir perdia o reset, e o dono continuava, mesmo num `DEVUI_EV_OWNER_CHANGED`. Agora
  o pedido é gravado antes de a chamada voltar, e o `devui_start` seguinte o termina.
- **Pacotes** para Linux x64, Linux ARM64 e Windows x64 na página desta versão, já com o canal direto.
- O canal nasce desligado, e nada muda para as placas, que não o têm.

## 1.29.1 (23/12/2026), protocolo 1.2

- **Conserto: o reset de fábrica pedido dentro de um callback** (ESP32 e ESP8266). O `devui_factory_reset` chamado dentro
  de um callback do SDK apagava os dados com o SDK no meio do que o chamou: no `DEVUI_EV_OWNER_CHANGED`, a placa voltava
  para o dono novo; no callback de um registro da fila do banco em flash (ESP32), reiniciava por falha; e no próprio
  `DEVUI_EV_UNPAIRED`, entrava em laço até cair. Agora o pedido é gravado, e o reset
  roda assim que o callback volta. **Dentro de um callback, `ESP_OK` quer dizer "pedido aceito"**; o fim é o
  `DEVUI_EV_UNPAIRED`. Quem reinicia a placa logo depois de pedir não perde o reset: ele termina no `devui_start`
  seguinte. Chamado fora de um callback, nada muda.
- **Esta versão não tem pacotes para Linux e Windows**: o conserto é só das placas. No computador, use os da 1.29.0 ou os da
  1.30.0.

## 1.29.0 (23/12/2026), protocolo 1.2

- **O SDK no computador, Linux e Windows.** Um programa vira um dispositivo do ThingFace, com as mesmas funções de uma
  placa: conexão, pareamento, papéis, mensagens, eventos, preferências, banco de dados com fila, chamada a outro
  dispositivo, requisições pela nuvem, arquivos, página local com senha e modo cofre. Em C (`ports/pc/include/devui.h`) e em
  Rust (a crate `devui-pc`). A API é estável desde esta versão
  ([O SDK no computador](sdk-de-computador.md)).
- **Pacotes prontos** para Linux x64, Linux ARM64 e Windows x64, com o OpenSSL 3.5.10 dentro da biblioteca, na página
  desta versão, com o `SHA256SUMS.txt`.
- **Exemplo novo**, [`examples/computador`](../examples/computador/README.md): no terminal, num contêiner, como serviço do
  systemd e como serviço do Windows.
- Nada muda para as placas.

## 1.28.0 (23/12/2026), protocolo 1.2

- **MUDANÇA DE COMPORTAMENTO: o reset de fábrica mantém o `device_id`** (ESP-IDF, Arduino-ESP32, ESP8266 e Rust). O
  `devui_factory_reset` (`DevUI.factoryReset()`, `devui::factory_reset`) apaga o dono e os dados do SDK, mas não apaga
  mais a chave: a placa volta ao limbo com a mesma identidade. Antes, cada reset criava um `device_id` novo, e a placa
  que o fabricante tinha pré-registrado voltava como desconhecida, fora do produto e sem interface.
  **Quem usava o reset para trocar de `device_id` precisa agora apagar a flash inteira** (`idf.py erase-flash`,
  `python -m esptool erase-flash`, ou "Erase All Flash" no Arduino IDE).
- **O reset sem internet chega à nuvem**: a placa guarda o aviso e o manda, assinado, na conexão seguinte. Até a nuvem
  confirmar, ninguém abre a interface dela, nem o dono anterior. Um aviso perdido é repetido, e um reset
  interrompido por um reinício do chip termina no boot seguinte. A falta de energia bem no meio da gravação (de 20 a
  45 ms) ainda não foi medida. Um aviso antigo, copiado, não reseta o dono seguinte.
- **Uma posse encerrada por reset nunca volta**: a placa guarda a maior geração de posse que um reset encerrou, também
  depois da confirmação. Se a nuvem voltar a falar no dono antigo, a placa repete o aviso e não abre sessão.
- **A chave só muda com o firmware de outro produto** (outra `project_key`, como desde a 1.22.0), agora depois que a
  nuvem confirma que a placa saiu da conta antiga: com dono, a placa reinicia duas vezes, e não uma. Resta um caso: um
  dono que a placa não consegue nomear à nuvem (guardado por um SDK de antes da geração da posse, pareado e resetado
  antes de a conexão seguinte abrir, ou anunciado sem assinatura a um firmware com chave de posse) ainda troca a chave.
- **O reset do mesmo produto não gasta outro token de provisionamento:** a nuvem lembra que aquela placa já o usou. Uma
  placa resetada volta a uma conta pelo código de pareamento, e não sozinha pelo token.
- **`devui units register`**: lê a identidade da placa ligada no cabo e a pré-registra no produto, com a chave de
  pré-registro. Ninguém copia o `device_id` à mão ([Referência da CLI](cli.md#devui-units)). O comando recusa a placa com
  o firmware de outro produto e a que ainda vai trocar de identidade por causa dele.
- **A linha de identidade na serial diz o produto**: `devui: identity <device_id> pk=<pública> product=<marca>`, com os 8
  primeiros bytes do SHA-256 do `project_key`, em hexa. O começo da linha é o mesmo, e quem já a lia continua lendo.
- **ESP8266: o reset não apaga mais o setor do SDK** quando a identidade fica: a chave não sai mais da flash
  durante o reset. O aviso do reset feito sem internet agora espera a nuvem recebê-lo antes de o socket fechar,
  sem segurar o `loop()`.
- **O `devui firmware` conhece a versão vigente do produto** (22/12): a implantação do produto inteiro que se conclui bem
  segue valendo para a placa que chega depois. O `firmware status` diz qual é a vigente e se está suspensa, e o
  `firmware complete` ganha o `--no-current`, para concluir sem torná-la vigente. O firmware das placas não muda
  ([A linha de comando](cli.md)).
- **Conserto: o binding Rust volta a compilar.** Da 1.22.0 à 1.27.0 o crate `devui` não compilava, porque um campo novo
  do `devui_config_t` (`keep_on_product_change`) não era preenchido. Fica no padrão do C: a placa gravada com o firmware
  de outro produto é resetada. Os crates do `examples/rust` com alerta de segurança também subiram.

## 1.27.0 (20/12/2026), protocolo 1.2

- **A configuração de Wi-Fi da placa diz a versão da API dela**: o `GET /api/estado` do `devui_wifi` traz agora
  `"v": 1` como primeiro campo. É por essa API que o aplicativo ThingFace para Android configura o Wi-Fi da placa sem
  abrir a página dela. Um estado sem o campo é a versão 0, com os mesmos campos, e o aplicativo fala com as duas: uma
  placa com um SDK anterior continua sendo configurada por ele. A página da placa não muda
  ([Wi-Fi pelo celular](wifi-pelo-celular.md)).

## 1.26.0 (20/12/2026), protocolo 1.2

- **O `devui firmware status <implantação>` diz as recusas e as falhas em palavras**: uma linha por placa com o motivo
  da recusa ("ocupado", "pendente", "adiada pelo app"...) e com as falhas (quantas, o erro da última e a que altura do
  download ela parou). Antes, a recusa "ocupado" aparecia só como `deferred`, igual ao adiamento do app, e o erro de
  uma falha sumia com o status seguinte. A nuvem passou a guardar a última falha à parte, no campo `last_failure` de
  cada placa ([Recusas e falhas de uma placa](ota.md#recusas-e-falhas-de-uma-placa)).

## 1.25.0 (20/12/2026), protocolo 1.2

- **A placa reaproveitada que guardava um piso de segurança antigo volta a receber atualizações**: uma placa que subiu
  o piso com um SDK anterior ao 1.19.0 não guarda de qual produto ele é. Gravada por cabo com o firmware de outro
  produto, ela mantinha o piso, e a nuvem não oferecia a ela nenhuma release de piso menor, sem aviso na placa. Agora,
  no boot de um firmware que chegou por cabo, o piso sem esse registro volta a 0. O firmware que chega por OTA não muda
  nada: o piso fica e ganha o registro na confirmação. A nuvem continua recusando release abaixo do piso do produto
  ([O piso de segurança](ota.md#o-piso-de-segurança)).
- **O `devui firmware status <implantação>` diz por que uma placa não recebeu a oferta**: uma linha por placa pendente
  com o motivo que a nuvem guardou (o piso de segurança acima do da release, a chave da release fora do firmware, o
  OTA desligado...) e o que fazer. No JSON, é o campo `not_offered` de cada placa
  ([A placa que não recebe a oferta](ota.md#a-placa-que-não-recebe-a-oferta)).

## 1.24.0 (19/12/2026), protocolo 1.2

- **A placa ESP8266 gravada com o firmware de outro produto também se solta do antigo**: o que a 1.22.0 trouxe para o
  ESP32 vale agora no ESP8266. O SDK guarda a marca da `project_key` no setor dele na flash e, num boot com outra (outro
  produto, ou nenhuma onde havia uma), faz o reset de fábrica assim que a conexão abre: o `UNPAIR` assinado tira a
  placa da conta e do produto antigos, e ela reinicia uma vez com identidade nova, pronta para o pareamento. O primeiro
  boot com o SDK novo só grava a marca, e `devui_config_t.keep_on_product_change` desliga isso, como no ESP32. Uma
  placa voltada por cabo a um SDK anterior descarta a marca e os registros gravados depois dela na próxima gravação,
  como já acontece com os registros do OTA.
- **O reset de fábrica do ESP8266 espera a nuvem confirmar o `UNPAIR`** (até 2 s) antes de fechar a conexão. Antes, o
  `UNPAIR` podia ficar na fila do TCP e se perder no fechamento, e a placa seguia na conta. Isso se viu no reset logo
  depois de conectar: ele chegou em 1 de 5 tentativas, e em 6 de 6 com a correção.

## 1.23.0 (19/12/2026), protocolo 1.2

- **O OTA pelo canal não falha mais numa pausa da rede** (ESP-IDF, Arduino-ESP32 e ESP8266): no modo canal, com a
  conexão de pé e nenhum byte novo em 30 s (um Wi-Fi que perde em rajada, a nuvem retransmitindo cada vez mais devagar),
  o SDK fecha a conexão, e a seguinte retoma o download de onde parou, sem perder o que chegou e sem contar no freio.
  Só depois de 3 fechamentos seguidos sem nenhum byte entre eles a pausa seguinte faz o download falhar (erro 3,
  `prazo`), como antes. Antes, a primeira pausa de 30 s já fazia falhar, o download recomeçava do zero, e três pausas
  suspendiam a release na placa. O prazo é do app: `CONFIG_DEVUI_OTA_STALL_S` (de 10 a 300 s) ou o campo novo
  `devui_ota_options_t.stall_ms` ([Pausas no modo canal](ota.md#pausas-no-modo-canal)).

## 1.22.0 (19/12/2026), protocolo 1.2

- **A placa gravada com o firmware de outro produto se solta do antigo** (ESP32, ESP-IDF e Arduino-ESP32):
  o SDK guarda uma marca da `project_key` e, num boot com outra (outro produto, ou nenhuma onde havia uma), faz o
  reset de fábrica assim que a conexão abre. O `UNPAIR` assinado tira a placa da conta e do produto antigos, e ela
  reinicia uma vez com identidade nova (a mesma com a identidade de fábrica), pronta para o pareamento. O Wi-Fi
  guardado fica. Antes, ela seguia na conta e no produto antigos, e a nuvem servia a interface, o OTA e os destinos
  das requisições pela nuvem do produto anterior. O primeiro boot com o SDK novo só grava a marca: nenhuma placa se
  reseta ao atualizar. `devui_config_t.keep_on_product_change` desliga isso, para o produto que troca a própria chave
  numa atualização. O ESP8266 ainda não tem.
- **Desvincular e apagar o Wi-Fi** (`devui_wifi`): com o módulo ligado antes do `devui_start`, a placa anuncia
  à nuvem o bit 8 do `OPTIONS` (`FORGET_WIFI`), e o portal mostra, ao desvincular, "Apagar também o Wi-Fi da placa".
  Com o pedido, o `HELLO_ACK` que leva a placa ao limbo traz o `UNOWN_WIFI` (0x68), assinado pela nuvem como o
  `UNOWN_SIG`; o `DEVUI_EV_UNPAIRED` vem com `forget_wifi` verdadeiro, e o SDK esquece a rede e abre a da placa (o QR do
  Wi-Fi) logo depois do callback. Vale uma vez só, na passagem para o limbo. Na placa que anuncia o bit, o 4410 passa
  a ser aviso também sem a chave de posse: o limbo vem com o `HELLO_ACK` da reconexão, que traz o pedido
  ([Wi-Fi pelo celular](wifi-pelo-celular.md#desvincular-e-apagar-o-wi-fi)). Campo novo `devui_event_t.forget_wifi`.

### Documentação

- **Requisições pela nuvem**: a marca de uma origem que carimba a hora em cada resposta, com o `tag_ignore` da entrada
  da lista (o ICS do Outlook muda o `DTSTAMP` a cada pedido); e a lista que vale é a do produto em que a placa está
  registrada na nuvem, não a do `project_key` do firmware; o pedido que caiu no meio conta no intervalo mínimo; e,
  antes de a placa estar online, o pedido volta `ESP_ERR_INVALID_STATE` ([Requisições pela nuvem](requisicoes-pela-nuvem.md)).

## 1.21.0 (19/12/2026), protocolo 1.2

- **Requisições pela nuvem** (`devui_fetch`, `devui_fetch_get`; `DevUI.fetch` e `DevUI.fetchGet` no Arduino): a placa
  pede um HTTPS (GET, ou POST de até 4 KB) pela conexão que já tem com o ThingFace, e a nuvem faz o pedido e devolve a
  resposta em pedaços de cerca de 1 KB. Some o segundo TLS da placa, que ocupava de 40 a 66 KB de RAM. Só aos destinos
  que o produto declara na aba "Acesso à internet pela nuvem" do console (ou `devui fetch` na CLI); com a marca
  (`tag`, o SHA-256 do corpo que a placa já tem), uma resposta igual volta sem corpo. O SDK mantém até 2 pedidos em
  curso e o balde que a nuvem anuncia (rajada 5, 10 por minuto). Os bytes contam na franquia do mês, ida e volta. Sem o
  recurso na nuvem, `DEVUI_ERR_FETCH_OFF`; `DEVUI_FETCH_MAX 0` tira o código do firmware
  ([Requisições pela nuvem](requisicoes-pela-nuvem.md)). O exemplo novo `BuscarPelaNuvem` mostra o uso no Arduino.
- **`devui fetch`** na CLI: grava (`devui fetch push lista.json --project-key pk_…`) e mostra (`devui fetch get`) a lista
  de destinos do produto, pela chave de publicação.
- **O protocolo**: os quadros `FETCH`, `FETCH_REPLY`, `FETCH_CHUNK` e `FETCH_WANT` e o `FETCH_QUOTA` no `HELLO_ACK`
  (especificação do protocolo `devui-1`), sem versão nova: uma nuvem anterior não anuncia o recurso, e a placa anterior o ignora.

## 1.20.0 (19/12/2026), protocolo 1.2

- **Wi-Fi pelo celular numa placa com pouca memória** (`devui_wifi`): numa placa sem PSRAM com tela, a página dizia
  "sem conexão com o ThingFace" de uma rede que funcionava. A rede da placa (ponto de acesso, página, DNS) ocupa uns 30
  KB da RAM de 8 bits, e o TLS da nuvem, no core Arduino como vem, gasta de 51 a 66 KB no handshake: sem os dois, o
  mbedTLS falhava (`-0x2700`, `-0x7F00`). Agora, no IP da rede escolhida, o módulo mede a memória: com folga, nada muda;
  sem ela, a página diz "A placa está na rede, siga a tela da placa", a rede da placa fecha assim que a página lê isso,
  e a placa conecta. Se a nuvem não responder em 90 s, a rede da placa abre de novo. A folga é o novo
  `devui_wifi_setup_config_t.cloud_room` (0: a medida, 72 KB com os buffers fixos do TLS, 36 KB com os dinâmicos)
  ([Wi-Fi pelo celular](wifi-pelo-celular.md#pouca-memória-a-rede-da-placa-fecha-antes-da-nuvem)).
- **A tela acompanha a entrada na rede escolhida** (`devui_wifi`): o evento novo `DEVUI_WIFI_SETUP_CONNECTED` vem quando
  a rede dá IP. Sem ele a tela do produto ficava em "Testando <rede>..." enquanto a página já dizia "Conectando ao
  ThingFace". Desde o IP, a rede escolhida é a guardada (o IP prova a senha). Um `switch` sem `default` sobre os eventos
  deixa de compilar no ESP-IDF (`-Werror=switch`): acrescente o caso, ou um `default`.
- **"Senha errada" só quando a rede recusa duas vezes** (`devui_wifi`): uma recusa só do handshake também vem do rádio
  dividido entre a rede da placa e a escolhida, em canais diferentes, e a placa dizia "senha errada" com a senha certa.
  Uma recusa e o fim do prazo de 30 s também é senha errada (a rede respondeu), e não "não respondeu". O motivo da
  desconexão vai para o log.
- **`devui_wifi_setup_join` (`DevUIWifi.join`)**: a rede escolhida por outro caminho que não a página (um console
  serial, um app, um teste), com o mesmo teste da página.
- **A espera da conexão não cresce sem rede** (ESP32 e ESP8266): as tentativas que falham antes de haver rede (minutos,
  numa placa que espera o celular) aumentavam a espera, e a primeira falha na rede nova esperava dezenas de segundos.
  Quando a rede chega, a contagem volta à de antes dela.
- **Menos memória com a rede da placa no ar** (`devui_wifi`): a lista de redes sai da memória quando a placa ganha IP
  (a página que volta à lista pede outra busca), e o DNS responde no mesmo buffer da pergunta.
- **O log do SDK no Arduino em INFO por uma flag** (`-DDEVUI_ARDUINO_LOG_LEVEL=3`), e um aviso quando um TLS roda sem
  as raízes do SDK (uma tentativa que já não é a atual): sozinho, o `-0x2700` dele parecia um certificado ruim.
- **`tools/placa-com-tela`**: o teste do SDK num produto com tela, uma CYD com LVGL e uma segunda placa no papel do
  celular, com um roteiro que repete a configuração do primeiro uso ao pareamento e confere a placa, a tela e a página.

### Documentação

- **O piso de segurança no guia do OTA** ([Atualização remota de firmware](ota.md#o-piso-de-segurança)): o que é, quando
  sobe, por que o reset de fábrica o mantém e como ele fica ligado às chaves do produto desde o 1.19.0; e o que fazer
  com uma placa que subiu o piso com um SDK anterior e vai para outro produto.

## 1.19.0 (18/12/2026), protocolo 1.2

- **O piso de segurança fica ligado às chaves do produto** (o OTA, `devui_ota`, no ESP32 e no ESP8266): a placa grava,
  junto do piso, as chaves do firmware que o subiu. Gravada por cabo com o firmware de outro produto (nenhuma daquelas
  chaves), ela volta o piso a 0 no boot, e a release de piso 0 do produto novo chega. Antes, a placa reaproveitada
  guardava o piso do produto anterior, mesmo depois do reset de fábrica, e a Borda não oferecia nada. Dentro do mesmo
  produto nada muda: o piso nunca volta, e o reset de fábrica o mantém. A placa que subiu o piso com um SDK anterior o
  mantém como está e ganha as chaves na próxima OTA. Nada muda na API.

## 1.18.2 (18/12/2026), protocolo 1.2

- **A conexão parada sobrevive a um roteador que esquece o TCP ocioso** (ESP32 pelo ESP-IDF e pelo Arduino, e
  ESP8266): o SDK liga o keepalive do TCP na conexão com o ThingFace, com uma sonda depois de 120 s sem tráfego. O
  roteador de uma rede medida esquecia a conexão parada entre 240 s e 270 s, e a placa sem ninguém olhando a interface
  caía em silêncio a cada ~6 min e reconectava. Nada muda na API.

## 1.18.1 (18/12/2026), protocolo 1.2

- **O QR do SDK convive com o do LVGL** (`devui_qr`): a cópia do codificador que o SDK traz exportava os mesmos nomes
  globais da que vem no LVGL (`lv_qrcode`), e um firmware com o LVGL e o `DevUIWifi` não linkava ("multiple definition
  of qrcodegen_getSize"). Agora a cópia do SDK é compilada dentro do `devui_qr` com nomes próprios
  (`devui_qrcodegen_*`): os dois convivem, e nada muda na API.
- **Wi-Fi pelo celular, da prova numa placa com tela** (`devui_wifi`): a página espera a placa se conectar ao ThingFace
  por 90 s (eram 45) e, se mostrar o aviso de sem conexão, continua consultando e passa a "Pronto" quando a conexão
  vier; numa placa com pouco heap o primeiro TLS pode falhar com a rede da placa no ar, e o seguinte conecta. Os textos
  da página dizem "conectar ao ThingFace" em vez de "chegar à internet", e o módulo registra o heap ao entrar na rede
  escolhida ([Wi-Fi pelo celular](wifi-pelo-celular.md)).
- **A rede configurada pelo celular sobrevive ao reinício** (`devui_wifi`): na 1.18.0 a rede que funcionou não chegava
  à flash (o driver pula a escrita quando a configuração é igual à que ele já usa), e a placa voltava a abrir a rede
  dela no boot seguinte. Agora ela é gravada de fato.
- **O Improv Serial convive com o Wi-Fi pelo celular** (`devui_wifi` com `devui_improv`): a rede passada pelo cabo, com
  a rede da placa aberta ou não, vira a rede guardada (antes ficava só na RAM e se perdia no reinício), e a rede da placa
  fecha; sem isso, sem rede guardada ela abria e fechava a cada segundo. Vale para qualquer rede que o app passe à
  estação por conta própria.
- **O nome da rede da placa muda a cada abertura** (`devui_wifi`, com `DEVUI_WIFI_PASS_EACH_OPEN`): os 4 caracteres
  depois do prefixo são sorteados junto com a senha (`Horas-7K3Q`). Com o nome fixo, um Android que já tinha lido o QR
  da placa reaproveitava a senha velha e não entrava pelo QR novo. Com `DEVUI_WIFI_PASS_FIXED`, o fim do MAC continua.
- **A senha da rede da placa em minúsculas**, mais fácil de digitar no celular. Uma senha fixa guardada antes, em
  maiúsculas, continua valendo.

## 1.18.0 (17/12/2026), protocolo 1.2

- **Wi-Fi pelo celular** (`devui_wifi`; no Arduino, `DevUIWifi`): sem rede guardada, ou com a guardada fora por 2
  minutos, a placa abre uma rede própria com senha, e o celular que entra nela abre sozinho a página da placa: a lista
  de redes, a senha, o teste na hora e o "Pronto" quando a placa chega à nuvem. Sem cabo, sem computador e sem app. É
  um módulo à parte: quem não o usa não paga nada em flash nem em RAM ([Wi-Fi pelo celular](wifi-pelo-celular.md)).
- **O QR pelo SDK** (`devui_qr`; no Arduino, `DevUIQr.h`): a matriz de um texto, para o produto desenhar o QR de Wi-Fi
  da rede da placa e o do pareamento em qualquer tela, sem depender de biblioteca de tela; e o QR em caracteres na
  serial, para um produto sem tela ([O QR](wifi-pelo-celular.md#o-qr)).
- Exemplos novos: `examples/wifi-celular` e `arduino/examples/WifiCelular`, e `arduino/examples/QrNaTela` (TFT_eSPI).

## 1.17.0 (14/12/2026), protocolo 1.2

- **Os exemplos são builds de release**: sem configuração nenhuma, cada exemplo do ESP-IDF e o do Rust leva a placa ao
  serviço (`gw-v1.thingface.com:443`) com as raízes de produção que vêm no SDK, como o firmware de um produto. Antes
  eles eram builds de desenvolvimento do serviço (`CONFIG_DEVUI_TRUST_DEV`: o `gw.thingface.com` com as raízes de
  staging). Esse build passa a ser o `sdkconfig.dev` de cada exemplo, acrescentado depois do `sdkconfig.defaults`, e é
  o único que aceita outro gateway (`EXAMPLE_GATEWAY_HOST`) e as raízes do `main/ca.pem`: no build de release, o
  `devui_start` os recusa. Os arquivos de teste dos exemplos (`sdkconfig.test`, `sdkconfig.factory`) já trazem o perfil
  de desenvolvimento ([Do zero ao LED na página](exemplo-led.md#4-compilar)).
- **Ferramentas de teste e de medição com nome novo**: `tools/medicao/`, `tools/teste_serial.py`,
  `tools/hora_local_teste.py` e o `sdkconfig.teste` do exemplo `hora-local`, cujas linhas de teste na serial começam
  por `TESTE`. Quem as chama por roteiro troca o caminho; nada muda na API nem no fio.

### Documentação

- [Do zero ao LED na página](exemplo-led.md): o guia para o serviço aberto, sem convite e sem endereço a configurar. O
  passo de apontar o exemplo para um ambiente saiu, e os seguintes mudaram de número.
- O repositório do SDK é o `github.com/thingface-com/thingface-sdk`.

## 1.16.0 (09/12/2026), protocolo 1.2

- **Envio de arquivos: o progresso por bytes** (`devui_file`): o campo novo `sending` do
  `devui_file_send_t` é chamado a cada pedaço entregue ao armazenamento, para uma barra que anda dentro de uma parte
  de 5 MiB. Ele volta ao começo da parte quando ela é reenviada; o `progress` segue dizendo o que a nuvem já guardou,
  por partes inteiras. No Arduino-ESP32 é o último parâmetro do `DevUIFile.send`; no Rust, o `Source::sending` do
  crate `devui-file`. O campo é o último da estrutura e é opcional: o código de antes compila e roda igual
  ([Arquivos](arquivos.md#esp-idf)).
- **`devui pack` confere o `devui.json`**: o arquivo da raiz da pasta `web/` que declara os endereços de fora que a
  interface pode chamar (`{"connect":["https://api.exemplo.com.br"]}`, até 4 origens HTTPS). O empacotador recusa o
  que a nuvem recusaria, com as mesmas palavras ([A interface dentro da CSP](ui-na-csp.md#endereços-de-fora)).

### Documentação

- [A interface dentro da CSP](ui-na-csp.md): os endereços de fora, que a nuvem aceita desde 09/12/2026.

## 1.15.0 (06/12/2026), protocolo 1.2

- **Menos RAM no ESP32** (27/11): a conexão do SDK ocupa 9.664 B no lugar de 12.968 B, e o exemplo do LED, num ESP32
  sem PSRAM com o ESP-IDF 5.5.5, ficou com 188,8 KB de heap livre com a conexão aberta, no lugar de 181,1 KB. Nada
  muda no fio nem na API. O que mudou:
  - o quadro de uma mensagem sai montado na própria fila de envio. O buffer onde o núcleo monta um quadro fica para o
    `HELLO`, os quadros de controle e os pedaços do bundle, e encolhe de 4.096 para 1.536 B (`DEVUI_CONN_CTLBUF`). No
    ESP8266 ele segue com os 1.024 B do perfil, e a memória de lá não muda;
  - o núcleo acompanha as 4 sessões que o porte ESP-IDF anuncia, e não 16;
  - o buffer de uma ordem pela serial do Improv (4.093 B de RAM estática em todo firmware com o `devui_improv`) só
    existe enquanto uma ordem chega.

  O que muda para quem usa: no ESP32 o bundle de uma interface embutida sobe em pedaços de até 1.528 B (eram de até
  4.088 B), e o `HELLO` assinado precisa caber nos 1.536 B do buffer (4.096 B na 1.13.0 e na 1.14.0; 1.024 B até a
  1.12.0): o `devui_start` recusa um que não caiba e diz o motivo no log. Os números e os piores momentos estão em
  [Limites](limites.md#a-memória-no-esp32).
- **A fila de envio no menuconfig** (27/11): `CONFIG_DEVUI_TX_QUEUE` no componente ESP-IDF, 4.096 B por padrão. Com
  2.048 sobram 2 KB a mais de heap, e com 1.024, 3 KB; a maior mensagem que a placa envia é a fila menos 10 B. No
  pacote Arduino, o mesmo por `-D DEVUI_CONN_TXQ=...`.

## 1.14.0 (06/12/2026), protocolo 1.2

- **A placa envia um arquivo para a nuvem** (06/12): um arquivo de até 100 MiB, que a nuvem guarda
  por 30 dias e que quem abre o dispositivo baixa na aba Arquivos da página dele ou na interface da placa (a `s.files`
  da lib). O arquivo sobe em partes de 5 MiB, por HTTPS direto ao armazenamento, sem passar pela conexão do SDK nem
  gastar a franquia do mês. **O envio retoma:** depois de uma queda de conexão, de um reinício ou de uma falta de
  energia, o envio seguinte com o mesmo nome e tamanho manda só as partes que faltam; a placa não guarda nada do
  envio. Componente novo `devui_file` no ESP-IDF (`devui_file_send`), `DevUIFile` na biblioteca Arduino (ESP32) e o
  crate `devui-file` no Rust; exemplos novos `examples/arquivo` e o sketch `Arquivo`, e o `examples/rust` envia um
  arquivo com `DEVUI_FILE_BYTES`. Nada muda no núcleo nem no fio: os pedidos usam o `DB` que já existe. O ESP8266 não
  envia arquivos nesta versão ([Arquivos](arquivos.md)).

### Documentação

- **A atualização pelo Wi-Fi no ESP8266 com o SDK 1.13.0, medida** (27/11): num app de verdade, uma imagem de 611 KB
  em 75 s, com 9,7 KB de heap livre no ponto mais baixo do download (17,2 KB com a conexão aberta)
  ([ESP8266](ota.md#esp8266)).

## 1.13.0 (27/11/2026), protocolo 1.2

- **Menos RAM no ESP8266** (27/11): o SDK online ocupa 17,6 KB no lugar de 27,2 KB. No exemplo
  mínimo, o heap livre online foi de 23,3 para 32,9 KB (o maior bloco, de 18,9 para 32,9 KB) e o mínimo na abertura de
  17,1 para 23,9 KB; num termostato de verdade, de 7,9 para 17,3 KB livres online. Nada muda no fio nem na API. O que
  mudou, e o que isso custa, está em [O SDK no ESP8266](esp8266.md#memória):
  - a pilha do BearSSL (7.168 B) só existe do começo do TLS até o `HELLO_ACK` e durante cada curva P-256 depois dele;
    a conexão aberta fica com uma de 3.072 B (`DEVUI_8266_BSSL_STACK_ONLINE`), onde cabem os registros TLS e a
    assinatura Ed25519 de uma OTA. Uma curva P-256 que não acha um bloco de 7,4 KB no heap fecha a conexão, que abre
    de novo (`DEVUI_EV_OFFLINE` com `DEVUI_OFFLINE_DEVICE` e código 0), e um `factoryReset` nessa situação apaga a
    placa sem avisar a nuvem, como um reset offline;
  - o buffer de entrada do TLS tem o tamanho do registro que o porte sempre pediu ao gateway (512 B): 837 B no lugar
    de 4.421 B. Um gateway que não negocia o tamanho do registro (`max_fragment_length`) recebe o buffer de 4 KiB a
    partir da segunda abertura de cada boot;
  - o que só serve ao handshake é alocado por último, e a área de saída depois dele: a memória devolvida fica num
    bloco só com o heap livre;
  - a biblioteca Arduino é ligada como arquivo (`dot_a_linkage`): a `DevUIImprov` deixou de custar 448 B em sketch que
    não a usa.
- **Menos RAM em todos os chips:** o `HELLO` assinado é montado no buffer de envio, e o buffer próprio dele saiu da
  conexão (1.024 B a menos no ESP32, 512 B no ESP8266). **`DEVUI_CONN_SCRATCH` deixou de existir:** uma opção `-D` com
  esse nome é ignorada, e o `HELLO` precisa caber no `DEVUI_CONN_TXBUF` (no perfil do ESP8266 o limite subiu de 512 para
  1.024 B: uma interface assinada e um token de provisionamento agora cabem juntos). Sem o tratador das ordens de
  confiança (`DEVUI_TRUST_ORDERS=0`, o perfil do ESP8266), o nome do endpoint deixou de ser copiado (254 B), e com
  `DEVUI_PGM` as regras de tamanho dos TLVs ficam na flash (420 B).

## 1.12.0 (25/11/2026), protocolo 1.2

- **`devui pack --devices`** e o exemplo **"Duas placas"** (25/11): o empacotador escreve no
  manifesto os apelidos de uma aplicação de várias placas e o `project_key` do produto de cada um (`"devices"`), a
  partir de um JSON `{"apelido": "pk_..."}`, e recusa no PC o que a nuvem recusaria: um apelido fora da regra (de 1 a
  16 caracteres, minúsculas, dígitos, `-` e `_`, começando por letra), mais de 6 apelidos e um manifesto acima de
  4096 B. Antes, o `devices` se escrevia à mão no manifesto, que tinha de continuar canônico. O exemplo
  [`examples/app-duas-placas`](../examples/app-duas-placas/README.md) controla o LED de duas placas numa página só, cada
  uma ligada pelo dono a um apelido, com as placas no exemplo do LED. Sem mudança no firmware nem no protocolo.

## 1.11.0 (25/11/2026), protocolo 1.2

- **O Improv lista as redes que a placa vê** (25/11): o `devui_improv` e a `DevUIImprov` respondem
  ao "request scanned Wi-Fi networks" (0x04) com cada rede (SSID, RSSI e se pede senha), a mais forte de cada SSID, até
  20, em vez da lista vazia; o portal mostra a lista para escolher. Uma varredura que o rádio recusa devolve a lista
  vazia, e o portal pede o nome da rede como antes.
- **O exemplo `ota` instalável pela comunidade:** ele passa a usar o `devui_improv` (o Wi-Fi pelo cabo, o link do
  pareamento), como o `led`, e se instala pelo portal com a atualização pela nuvem.

### Documentação

- **Projetos da comunidade: o perfil release** (25/11, achado da prova na produção): o firmware de um projeto da
  comunidade usa o `CONFIG_DEVUI_TRUST_RELEASE=y`, sem endpoint nem `ca_pem` próprios (`docs/comunidade.md`).

## 1.10.0 (25/11/2026), protocolo 1.2

- **O Improv Serial no SDK** (25/11, D-C18 da proposta 2026-11-25-dispositivos-da-comunidade do hub): o componente
  opcional `devui_improv` do ESP-IDF (`thingface/devui_improv` no Registry) e a classe `DevUIImprov` da biblioteca
  Arduino (ESP32 e ESP8266). A placa recebe o Wi-Fi pelo cabo e responde com o link do código de pareamento: o que a
  instalação de um projeto da comunidade no portal e o "Ler pela USB" pedem. O exemplo `led` passa a usar o
  componente; o Arduino ganha o exemplo `Instalavel`. Ver `docs/comunidade.md`.

## 1.9.0 (25/11/2026), protocolo 1.2

- **A gravação pelo cabo no portal** (24/11, proposta 2026-11-24 do hub): `devui firmware flash-pack` e
  `devui firmware publish --flash-pack` mandam o pacote de gravação da release (o bootloader, a tabela e o `otadata`
  do `flasher_args.json`, ou parte por parte com `--part`), conferido antes de enviar. Ver `docs/ota.md`, "Gravação
  pelo cabo".
- **A linha da identidade na serial**: no boot, `devui: identity <device_id> pk=<pública>` (`devui_identity_line`),
  uma vez, no ESP-IDF, no Arduino-ESP32 e no ESP8266. O portal a lê pela USB para conferir a placa e pré-registrá-la.
- **A biblioteca Arduino volta a compilar para o ESP8266** (quebrada desde a 1.7.0): o `devui_ota.h` incluía o
  `esp_partition.h` (o anexo em partição), que o core do ESP8266 não tem. O anexo em partição fica fora do ESP8266,
  que não tem anexos.

### Documentação

- **O anexo entregue ao app, provado em placa** (22/11): a P4 v3.2 com o C6 3.0.10 do produto. A doc
  diz também como evitar o reset anômalo depois de ativar o C6: reiniciar a P4 de propósito assim que o C6 aceitar.

## 1.8.1 (22/11/2026), protocolo 1.2

- **Um app só com o `devui`, sem o `devui_ota`, voltou a ligar** (22/11; quebrado desde a 1.7.0): o
  receptor do núcleo confere o `FW_ATTACH` de toda oferta e chamava o `devui_fw_attach_read`, que morava no
  `devui_fw.c`, compilado só pelo componente `devui_ota` (`undefined reference to devui_fw_attach_read`). O leitor
  foi para o `devui_rx.c`. Os testes do receptor (`rx_oom`, `rx_alloc`) ligam de novo sem o `devui_fw.c`, e o
  `examples/led` (só o `devui`) liga para a P4.

### Documentação

- **O anexo entregue ao app** (22/11): a reversão do coprocessador vai no app dele, não no bootloader (o C6 de campo
  mantém o bootloader nas atualizações remotas; achado em campo); e a vazão medida numa P4 v3.2 com o C6 no
  ESP-Hosted 3.0.6: 42 a 110 KiB/s passando a imagem ao C6.

## 1.8.0 (22/11/2026), protocolo 1.2

- **O anexo entregue ao app** (22/11, para a P4 sem espaço na flash): os ganchos `ax_capacity`,
  `ax_have`, `ax_begin`, `ax_write` e `ax_end` do `devui_ota_hooks_t` recebem o anexo à medida que ele chega, sem
  partição nenhuma (o firmware do C6 vai direto para o C6). O SDK confere o cabeçalho assinado antes do `ax_begin` e o
  SHA-256 e a assinatura antes do `ax_end(true)`; uma tentativa cortada tem um `ax_end(false)` e recomeça do offset 0.
  No Rust, `devui_ota::Destination` e `devui_ota::begin_with`. Ver `docs/ota.md`, "O anexo entregue ao app".
- **O registro dos anexos** guarda o nome, a versão, o tamanho, o SHA-256 e a release de cada um, e também o da release
  confirmada antes: `devui_ota_attachment_info(nome, antes, &a)` (Rust: `devui_ota::attachment_info`). Uma release que
  não traz um anexo mantém o da imagem anterior. O registro da 1.7.x, mais curto, não é lido (vale como nenhum).
- **A ordem, corrigida na doc:** o coprocessador se atualiza **depois** de a imagem nova se confirmar, não antes (o
  `activate` do ESP-Hosted reinicia a P4 e cortaria a confirmação).

## 1.7.1 (22/11/2026), protocolo 1.2

- **Correções dos anexos da release** (22/11, da revisão independente): a mesma release oferecida de novo durante o
  download (a nuvem reoferece a cada reconexão) era recusada como ocupada, mas zerava os anexos do download em curso;
  os que faltavam eram pulados ou falhavam, e a release podia chegar a aplicada sem o anexo. Agora a recusa não toca no
  download em curso. As partições de anexo só valem com o subtipo `undefined` (0x06) ou de 0x40 a 0x7F (nunca a `nvs`,
  a `otadata` ou a NVS do SDK), dois anexos que achem a mesma partição são recusados (`espaco`), e os anexos pedem o
  `url_busy` do porte.

## 1.7.0 (22/11/2026), protocolo 1.2

- **Os anexos da release** (22/11): uma release leva até 4 binários que a placa grava em partições de dados antes do
  app, como a imagem de um coprocessador (o ESP32-C6 ao lado de uma P4), fora do teto de 6 MB e dos slots. Cada anexo é
  assinado pela chave da release com o número dela; a placa baixa só o cabeçalho do que já tem, nunca grava por cima do
  anexo da release confirmada e dá ao app o da imagem que roda (`devui_ota_attachment`; no Rust,
  `devui_ota::attachment`). Liga com `CONFIG_DEVUI_OTA_ATTACHMENTS` e as partições `<nome>_0`/`<nome>_1`; o `HELLO`
  anuncia o bit `ATTACH` e a oferta leva o `FW_ATTACH` ([Anexos da release](ota.md#anexos-da-release)). A CLI publica
  com `devui firmware publish ... --attach nome:versão:arquivo` e `--attach-to N`.

## 1.6.0 (21/11/2026), protocolo 1.2

- **O OTA no Rust: o crate `devui-ota`** (21/11): ao lado do binding `devui`, embrulha o `devui_ota` com os ganchos como
  closures (`on_offer` dá `Accept`, `Defer { retry_after_ms }` ou `Refuse`; `on_ready` dá `RestartNow` ou
  `RestartLater`; `is_healthy`), o `restart_now`, o `state`, o `progress` para a tela e o `mark_valid`, a confirmação
  pelo próprio app para o aparelho que fica sem nuvem. O app liga o OTA dependendo do crate, que traz o componente C
  ([Rust](ota.md#rust-devui-ota)). O `devui::check` (código C para `Result`) ficou público. O exemplo `examples/rust`
  recusa downgrade, adia com a placa ocupada e confirma pelo app com o `DEVUI_OTA_KEY`.
- **A trava da API v1 cobre os módulos do Rust**: o `devui::db` e o crate `devui-ota` (foto `api/devui-ota-rust-v1.txt`)
  entram nela; `db::Scope` e `db::Queue` ficaram `#[non_exhaustive]` antes de congelar.

## 1.5.0 (21/11/2026), protocolo 1.2

- **O banco de dados no binding Rust** (21/11): o módulo `devui::db` embrulha o `devui_db_request`, as cinco operações
  (`insert`, `update`, `delete`, `find`, `aggregate`) e a fila (`queue`), com o escopo, a operação, o resultado (os 8
  valores do `DB_RESULT`, mais o desconhecido) e a fila como enums, a resposta como `&str`/`&[u8]` e o
  `retry_after_ms`. O código `DEVUI_ERR_DB_LIMIT` vira `Error::DbLimit`. A closure de cada pedido roda na task do SDK,
  uma vez ([O banco de dados](banco-de-dados.md)). O exemplo `examples/rust` grava, lê e muda um registro com
  `DEVUI_DB_TABLE`.

## 1.4.0 (20/11/2026), protocolo 1.2

- **Uma release com uma imagem para cada revisão do chip** (21/11): `devui.py firmware publish` aceita vários `.bin`.
  O primeiro cria a release, e os outros entram nela como variantes, cada uma com a sua faixa de revisões do chip. Com
  `--variant-of N`, a imagem entra numa release já publicada, antes da implantação. Na implantação, cada placa recebe a
  imagem da revisão que manda no `HELLO`, e a de uma revisão sem imagem fica de fora. O `firmware status` conta essas
  placas como "sem imagem para a revisão" ([`devui firmware`](cli.md#devui-firmware)). Serve, por exemplo, à P4 v1.x
  e v3.x num produto só.
- **A placa recusa a imagem de outra revisão antes de gravar** (21/11): no ESP-IDF, o SDK compara a faixa de revisões
  do cabeçalho da imagem com a revisão do chip antes do primeiro byte gravado. A de outra faixa falha com o erro 7
  (`chip`) e a revisão no `FW_DETAIL`, sem baixar a imagem inteira ([A revisão do chip](ota.md#a-revisão-do-chip)). O
  motor confere agora os 24 primeiros bytes da imagem (o `esp_image_header_t` inteiro), não mais 16.

## 1.3.0 (20/11/2026), protocolo 1.2

- **A imagem que o app já confirmou não volta** (20/11): no ESP-IDF, uma imagem nova em estado `VALID` (confirmada pelo
  `esp_ota_mark_app_valid_cancel_rollback` do próprio app) conta como aplicada. No boot, ela não entra na espera da
  confirmação; durante a espera, nem o prazo sem conexão nem um `is_healthy` falso a voltam; e a volta do porte nunca
  desfaz uma imagem `VALID`. Antes, uma queda de internet depois do prazo voltava à mão uma imagem que o app já tinha
  confirmado ([A confirmação e o prazo](ota.md#a-confirmação-e-o-prazo)).
- **A promoção cede o núcleo** (20/11): depois do download, a releitura do slot vai em blocos de 4 KB (eram 256 B) e
  cede o núcleo a cada 32 KB, e o SDK cede também entre as passadas sobre a imagem (a validação do IDF no fim, a
  releitura e a validação de novo na troca do boot). Uma imagem de megabytes, como os 4,3 MB da P4, não segura mais o
  núcleo até o watchdog das tarefas.
- **A pilha do download na RAM interna** (20/11): a tarefa do download do modo URL nasce com `xTaskCreateWithCaps`, na
  RAM interna que o DMA alcança (nunca a LP-SRAM da P4), só durante o download, e devolve a memória ao terminar. Sem
  RAM para ela, a oferta dá `memoria`, e nada fica preso. O endereço da pilha vai para o log.
- **O teto da imagem na CLI é 6 MB** (20/11): `devui.py firmware publish` aceita imagens de até 6 MB, o teto novo da
  nuvem em todo produto (antes, 1,875 MB). Se a imagem cabe no slot, quem diz é a placa: a nuvem só oferece a imagem
  que cabe no espaço que ela anuncia.

## 1.2.0 (19/11/2026), protocolo 1.2

- **O progresso do OTA para a tela** (19/11): `devui_ota_progress()` (ESP-IDF, ESP32 e ESP8266 no Arduino) diz a fase,
  a release, os bytes do artefato recebidos, o tamanho dele e a porcentagem, a mesma que o portal mostra; no Arduino,
  `DevUIOta.progress()` e `DevUIOta.percent()`. Antes só havia a fase (`devui_ota_state()`), e uma tela não tinha como
  desenhar uma barra ([O progresso na tela](ota.md#o-progresso-na-tela)).

## 1.1.0 (19/11/2026), protocolo 1.2

- **A versão do firmware é obrigatória na produção** (19/11): o portal mostra o `fw_version` no card de cada
  dispositivo, e um firmware de produção passa a dizê-la sempre.
  - ESP-IDF, perfil de release: sem `fw_version`, o SDK manda a versão do projeto (`PROJECT_VER`,
    `esp_app_get_description()`); nada muda para quem já a informa.
  - Arduino com o pacote de produção (ESP32 e ESP8266): sem `fw_version`, o `devui_start` recusa com
    `ESP_ERR_INVALID_ARG` e diz na serial como informar. O `DevUI.begin(DEVUI_BUNDLE, "1.0.0")` é novo, e os
    exemplos o usam; com uma configuração inteira, `cfg.fw_version`.
  - Rust: `Config.fw_version` (o perfil de release no ESP-IDF já cai na versão do projeto).
  - Perfis `dev` e de teste: nada muda.
- **Os testes acompanham o lançamento**: o `test_version` espera o MAJOR 1, o do `bump_version` simula a história
  antes do lançamento, e o do Hello do Arduino espera o `gw-v1` (desde a 0.6.1).

## 1.0.0 (19/11/2026), protocolo 1.2

- **1.0.0: o lançamento** (19/11): o SDK sai da beta com o início da produção. A linha 1.0 tem suporte até o fim de
  11/2031 (5 anos, [suporte do SDK](https://app.thingface.com/suporte-do-sdk)). O conteúdo é o da 0.6.2: o perfil de
  release com a raiz de produção da TM.8, o endpoint `gw-v1.thingface.com` e o pacote Arduino de produção. Um firmware
  de produto novo se compila com esta versão e o perfil de release (no Arduino, o pacote padrão).

## 0.6.2 (19/11/2026), protocolo 1.2

- **O pacote Arduino sai para a produção, `gw-v1`** (19/11): sem `--endpoint`, o `tools/pack_arduino.py` escreve a
  biblioteca que fala com `gw-v1.thingface.com:443`, com as raízes, as três chaves de ordens e a chave de posse de
  produção (`trust/release/`, da cerimônia TM.8). Antes ele saía para o `gw.thingface.com` com as raízes de staging.
  Um firmware Arduino recompilado com esta versão vai para a produção; o de uma placa já em campo, atualizado pela
  OTA, também (se a imagem nova não conectar, a OTA volta à anterior). Para seguir no `gw.thingface.com`:
  `--endpoint gw.thingface.com:443 --roots ports/esp-idf/devui/trust/staging/roots.pem`.

## 0.6.1 (19/11/2026), protocolo 1.2

- **O release conecta em `gw-v1.thingface.com`** (19/11): o perfil de release passa a apontar para
  `gw-v1.thingface.com:443` (`DEVUI_RELEASE_HOST`), o nome que a Borda serve com a cadeia de produção da TM.8. O
  `gw.thingface.com` segue com a de staging, a da frota em campo e do perfil `dev`, e os dois convivem: nada da frota
  muda. Isto substitui o aviso da 0.6.0: **um firmware de release já conecta**. No binding Rust, o
  `Config::default()` segue no `gw.thingface.com` (o `dev`); um build de release põe `sys::DEVUI_RELEASE_HOST` no
  `host`. A foto da API v1 muda o valor da macro à mão: nenhum firmware de release existia antes (o build falhava
  até a 0.6.0).

## 0.6.0 (19/11/2026), protocolo 1.2

- **O perfil de release compila** (19/11): a cerimônia da raiz de produção e das chaves de ordens (TM.8) foi feita em
  19/11/2026, e o SDK leva os arquivos públicos dela em `ports/esp-idf/devui/trust/release/` (as raízes ThingFace Root
  A e B, as três chaves de ordens e a chave de posse da api), fixados em `trust/production.sha256`. **Ainda não grave
  um firmware de release num produto:** o `gw.thingface.com` segue servindo a cadeia de staging até a frota em campo
  confiar nas duas (por uma ordem de confiança) e a Borda trocar; esta página diz quando. Até lá, o perfil `dev` (e o
  pacote Arduino, que leva as raízes de staging e o tratador de ordens) é o que conecta.
- **O perfil `dev` aceita a chave de posse da api** (19/11): ela é a mesma desde 26/10 (`trust/staging/owner.pub.pem`)
  e agora aparece também como a de produção; o `dev` só recusa as raízes e as chaves de ordens de produção.

## 0.5.1 (18/11/2026), protocolo 1.2

- **O log do OTA no ESP32 diz o modo certo** (18/11): com `channel_only`, o `devui_ota_begin` escrevia "modo URL";
  agora escreve "só o modo canal" (o que a placa anuncia não mudou). O guia traz a medida do download pelo canal num
  ESP32 sem PSRAM: mínimo de 14,3 KB de heap, ~7,1 KB/s ([Arduino-ESP32](ota.md#arduino-esp32)).

## 0.5.0 (18/11/2026), protocolo 1.2

- **ESP32: o firmware só pelo modo canal** (18/11): a opção `channel_only` de `devui_ota_options_t` (no ESP-IDF e no
  `DevUIOta.begin` do Arduino-ESP32) faz a placa anunciar só o modo canal; a nuvem oferece por ele, e os bytes chegam
  pela conexão do SDK, sem a segunda sessão TLS do modo URL (~62 KB de heap num ESP32 sem PSRAM). Para um app que não
  deixa esse heap livre. A verificação, a confirmação e o rollback são os mesmos. Sem a opção, nada muda
  ([Arduino-ESP32](ota.md#arduino-esp32)).

### Documentação

- **O heap do OTA no Arduino-ESP32, medido** (16/11): no ESP32 clássico sem PSRAM, com o core como vem, o mínimo
  durante o download foi de 15,6 a 18,3 KB; com a receita do [ESP32 sem PSRAM](esp32-sem-psram.md), 69 KB. O guia
  recomenda a receita e diz a versão que a release pede numa imagem do pioarduino (`1` por padrão)
  ([Arduino-ESP32](ota.md#arduino-esp32)).

## 0.4.0 (16/11/2026), protocolo 1.2

- **ESP8266: o download do firmware até 42 % mais rápido** (16/11): a janela do modo canal passa de um pedaço para quatro
  (4.032 B). Medido pela produção num ESP-12F, uma imagem de 473 KB: 57 s em vez de 99 s, com ~1,2 KB de heap a mais no
  ponto mais baixo. Quem precisa desse heap volta a um pedaço com `window = 1008` nas opções do `DevUIOta.begin`
  ([ESP8266](ota.md#esp8266)).

## 0.3.3 (15/11/2026), protocolo 1.2

- **Os `dependencies.lock` dos exemplos do ESP-IDF** (16/11): o `manifest_hash` de cada um é o que o build escreve, de novo em todos os exemplos (15 estavam velhos desde versões anteriores, e o build os reescrevia). A cada versão, o `tools/bump_version.py` refaz esses hashes com o cálculo do próprio IDF Component Manager (`tools/lock_hashes.py`, que precisa do python do IDF), e um teste confere. Nada muda na placa nem na CLI.

## 0.3.2 (15/11/2026), protocolo 1.2

- **CLI: as placas sem espaço para a imagem** (15/11): o `devui firmware status` diz quantas placas da implantação estão sem espaço livre para a imagem (o estado `no_space` da nuvem: um ESP8266 gravado com o layout 4m3m, por exemplo) e o que fazer: gravá-las por cabo com o layout 4m1m ou 4m2m. Antes elas ficavam `pending` sem motivo visível ([ESP8266](ota.md#esp8266)).

## 0.3.1 (15/11/2026), protocolo 1.2

- **ESP8266: o diagnóstico de uma cópia do `eboot` interrompida** (15/11): quando a energia cai no meio da cópia da imagem nova (~6,3 s), o `eboot` não a retoma e o que fica no começo da flash é uma mistura das duas imagens. Se a mistura roda, a placa dizia no log que a imagem nunca tinha sido copiada; agora ela compara a imagem que roda com a da última atualização aplicada e diz "não foi copiada inteira". O que vai para a nuvem não muda (`falhou`, `interrompido`, e a próxima oferta conserta a imagem). O guia passa a dizer o que acontece com uma queda de energia durante a cópia, medido em quatro cortes num ESP-12F: em três a placa só voltou por cabo ([ESP8266](ota.md#esp8266)).

## 0.3.0 (15/11/2026), protocolo 1.2

- **Atualização remota de firmware no Arduino-ESP32** (15/11): a biblioteca Arduino leva o mesmo `devui_ota` do
  ESP-IDF, compilado no core 3.3: `DevUIOta.begin` com a chave pública de firmware em hex, antes do `DevUI.begin`, os
  mesmos ganchos opcionais, o mesmo download por HTTPS, a releitura e a confirmação depois de reconectar e de 60 s.
  A biblioteca sobrescreve o `verifyRollbackLater()` do core, que senão confirmaria a imagem nova já no boot, antes da
  checagem de saúde; uma imagem que chegou por outro caminho (o `Update` do app, o ArduinoOTA) segue confirmada pelo
  core como antes. Toda release nova tem de manter o `DevUIOta.begin`. Provado em placa no S3 (imagem boa aplicada,
  imagem que cai depois do boot revertida, assinatura errada recusada antes do primeiro byte gravado, queda de rede no
  meio); durante o download, medido no S3 sem PSRAM, o heap livre fica ~70 a 75 KB abaixo do de online. O exemplo é o
  `arduino/examples/Ota` ([Atualização remota de firmware](ota.md#arduino-esp32)).
- **Atualização remota de firmware no ESP8266, pela própria conexão** (15/11): sem memória para uma segunda sessão
  TLS, o ESP8266 recebe o firmware em pedaços pelo canal do SDK (`FW_CHUNK`, pedidos com `FW_WANT`, sem versão nova do
  protocolo), e o `Updater` do core 3.1.2 os grava no espaço livre. A assinatura Ed25519 é conferida antes do primeiro
  byte gravado e de novo relendo a cópia gravada, antes do `Update.end()`; o piso contra rebaixamento fica no setor do
  SDK na flash. O ESP8266 não volta sozinho de uma imagem nova que cai: a implantação para mais de uma placa exige
  antes uma placa-piloto com a mesma release aplicada, e o portal marca "ESP8266: sem volta automática". Layouts
  `4m1m` e `4m2m`; no `4m3m` a placa recusa a oferta por falta de espaço. Provado em placa num ESP-12F (imagem boa
  aplicada, ~24 KB/s medidos em rede local; a queda de energia antes do `end` deixa a placa na versão de antes); a
  queda de energia durante a cópia do `eboot` ainda está em medição ([ESP8266](ota.md#esp8266)).
- **`devui firmware`: fases, notas da release e avançar a fase** (15/11): o `rollout` para uma lista ou para o produto
  vai em fases por padrão (1 % → 10 % → 100 % das placas, com parada automática quando a taxa de falha passa do
  limite; `--no-phases`, `--failure-pct`, `--failure-min` e `--phase-minutes`); o `status` diz a fase e por que a
  implantação está pausada; o `advance` abre a fase seguinte à mão; o `publish` leva as notas da release (`--notes` ou
  `--notes-file`), que o portal, o app do dono e os e-mails ao dono mostram; uma release de ESP8266 para mais de uma
  placa sem a placa-piloto recebe `409 pilot_required`, e a CLI diz o caminho. Na imagem do core Arduino-ESP32 o
  `--version` é obrigatório, como no ESP8266 ([Referência da CLI](cli.md#devui-firmware)).

## 0.2.0 (14/11/2026), protocolo 1.2

- **Atualização remota de firmware (OTA), no ESP-IDF** (14/11): o componente opcional `devui_ota`
  (`ports/esp-idf/devui_ota`; no ESP Component Registry, `thingface/devui_ota`, da mesma versão do `thingface/devui`)
  atualiza a placa pela nuvem. O fabricante sobe o `.bin` do app no portal ou pela CLI, a nuvem o assina com a chave de
  firmware do produto e oferece a release pela própria conexão do SDK (`FW_OFFER`, sem versão nova do protocolo).
  A placa baixa por HTTPS direto do armazenamento e, antes do primeiro byte gravado, confere a assinatura Ed25519
  (Monocypher 4.0.2, no `NOTICE`), o chip, o tamanho e o piso contra rebaixamento; grava o slot inativo, relê e confere
  o SHA-256 e a assinatura de novo antes de promover; e, na imagem nova, só se confirma depois de reconectar, do
  `HELLO_ACK`, de 60 s e do `is_healthy` do app, senão volta à anterior. Os ganchos `on_offer`, `on_ready` e
  `is_healthy` são opcionais; o progresso e o resultado chegam ao portal (`FW_STATUS`). Provado em placa no ESP32 e
  no S3; o C3, o C6 e o P4 compilam. O exemplo é o `examples/ota` e o guia, [Atualização remota de firmware](ota.md).
  Um app sem o `devui_ota` compila e roda como antes; o núcleo só anuncia as capacidades de OTA no `HELLO` quando ele
  está ligado. A biblioteca Arduino e o ESP8266 vêm depois.
- **O rollback do bootloader ligado nos exemplos** (14/11): todo exemplo com a tabela de partições do SDK passa a ter
  `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`. O OTA não atualiza o bootloader, então um produto nascido de um exemplo já
  sai da primeira gravação por cabo pronto para voltar sozinho de uma imagem que morre antes de se confirmar.
- **`devui firmware`: publicar e implantar o firmware pela CLI** (14/11): `firmware publish <app.bin> --chip CHIP`
  publica a release (`--version`, `--security-version`, `--key-id`, `--commit`), e `firmware releases`, `rollout`,
  `status`, `pause`, `resume` e `complete` cuidam das implantações, com a chave de publicação (ou o OIDC) e sem segundo
  fator; publicar e implantar pedem a chave de um administrador do produto. A saída padrão leva só o JSON da nuvem
  ([Referência da CLI](cli.md#devui-firmware)).
- **ESP8266 no Arduino: cada ponte de pilha na sua seção** (14/11): o linker deixa de levar para todo sketch as funções
  que nada chama (sem isso, o Ed25519 do OTA iria para todo sketch do ESP8266, com ou sem OTA: +19 KB de flash e
  1,8 KB de RAM). Nada muda no fio nem na API.

## 0.1.1 (11/11/2026), protocolo 1.2

- **ESP32 sem PSRAM no Arduino: buffers TLS dinâmicos, e o `STOPPED` com a memória de volta** (11/11): no core Arduino
  3.3 como ele vem, a sessão TLS do SDK parada prende ~40 KB (o mbedTLS pré-compilado usa buffers fixos), e num ESP32
  sem PSRAM um segundo TLS do app (uma API HTTPS) pode não caber. A recomendação para esse caso é recompilar o mbedTLS
  do core com buffers dinâmicos pelo `custom_sdkconfig` do pioarduino, com os `--wrap` do link que o pioarduino não põe
  sozinho: a sessão parada cai para ~4 KB e o handshake de um segundo TLS pede 23 KB em vez de 54 KB
  ([ESP32 sem PSRAM no Arduino](esp32-sem-psram.md)). No SDK: o `devui_stop` passa a publicar `DEVUI_STATUS_STOPPED`
  só quando a sessão TLS já voltou ao heap (de 0,2 a 0,35 s depois, em vez de logo; com o cliente travado ao fechar,
  20 s depois assim mesmo, com um aviso no log), para um app que pausa o SDK poder esperar por ele antes de abrir o
  próprio TLS; e a biblioteca Arduino para a família ESP32 deixa de levar o modo cofre, que ela já não oferecia
  (+3 KB de heap). Nada muda no fio nem na API.

## 0.1.0 (11/11/2026), protocolo 1.2

A primeira versão numerada: tudo o que está abaixo, de 13/10 até aqui. Placas que mandam 0.0.0 são de antes dela.

- **O SDK passa a ter versão** (11/11): o número do SDK (`devui_version()`, o `SDK_VERSION` do `HELLO`) deixa de ser
  sempre `0.0.0` e sobe a cada mudança que chega à placa ou à CLI: o MINOR com o que é novo para quem usa o SDK, o
  PATCH com uma correção, abaixo de 1.0.0 até o lançamento. Duas placas com o mesmo número rodam o mesmo SDK; uma placa
  compilada antes da primeira versão segue mandando `0.0.0`. A CLI (`devui`, no `User-Agent`), a biblioteca Arduino, o
  componente do ESP-IDF e o binding Rust levam o mesmo número. Esta página passa a ter um título por versão, com a data
  e a versão do protocolo, e o histórico de antes fica em "Antes do 0.1.0". Nada muda no fio nem na API
  ([As versões do SDK](compatibilidade.md#as-versões-do-sdk)).

## Antes do 0.1.0 (sem número, 0.0.0)

O SDK não tinha número antes do 0.1.0: toda placa compilada de 13/10/2026 até ele manda `0.0.0`. As mudanças desse
tempo estão agrupadas pela versão do protocolo que cada uma trouxe.

### Desde 26/10/2026, ainda no protocolo 1.2

- **A permissão da placa nos próprios registros** (11/11): o `device` de cada tabela do banco passa a ser um objeto,
  `{"device": [...], "account": [...]}`, no molde do `guest`. O `device.device`, novo e obrigatório (pode ser `[]`), diz
  o que a placa faz nos próprios registros (`DEVUI_DB_DEVICE`), que antes ela sempre lia e escrevia; o
  `device.account` é a lista de antes, nos registros da conta, com o mesmo padrão (só `read`). Uma tabela em que a
  placa só insere leva `"device": {"device": ["insert"]}`, e o que ela não pode volta `DEVUI_DB_FORBIDDEN`. A lista
  antiga (`"device": [...]`) é recusada: o `devui tables push` sai com o código 2 mostrando a forma nova, e a nuvem
  recusa de novo. As tabelas declaradas antes ficaram com as quatro ações nos próprios registros, o que a placa já
  podia, e o `tables get` as devolve na forma nova. No portal, a tela "Declarar tabela" vira uma grade de quem × escopo,
  e numa tabela nova a linha da placa nos próprios registros começa vazia. Nada muda no fio nem na API
  ([Banco de dados](banco-de-dados.md#o-formato)).

- **`devui unpublish`: despublicar pela CLI** (11/11): `devui unpublish --project-key pk_...` tira do ar a publicação
  do produto em vigor, em todos os dispositivos dele, como o botão **Despublicar** da página do produto, com a mesma
  chave (ou o OIDC) do `publish`; a saída diz o hash retirado. Com a interface do produto na nuvem, as abas ficam sem
  interface até a próxima publicação; no dispositivo, cada placa volta a servir a do próprio firmware. Sem publicação
  em vigor, ou com o produto travado (a publicação assinada fica), sai com o código 5 e o motivo, e nada muda
  ([Referência da CLI](cli.md#devui-unpublish)).

- **O ESP32-C3 usa a tabela de partições do SDK, como o C6** (11/11): o exemplo do LED cresceu de 26.960 a 27.968 B
  por alvo desde 27/10 (18.432 B no C6), com o modo local, o banco, as preferências da conta e a recusa da interface do
  firmware, e não cabe mais no app de 1 MB da tabela de partições padrão do ESP-IDF no C3 (faltam 6.672 B, medido em
  11/11 no build do exemplo com o ESP-IDF 5.5.5). O exemplo já usa a tabela do SDK em todos os alvos; o
  `devui pack --target esp32c3` passa a avisar, como no C6, que o firmware com a interface não cabe na tabela padrão, e
  sem `--target` o limiar do aviso é o do S3. Nada muda na API.

- **`DevUI.getPrefs` na casca Arduino** (11/11): o `devui_get_prefs` ganha o
  método da casca, como as outras funções de `devui.h` (o nome C sem o prefixo, em camelCase); uma adição à API v1.

- **As tabelas do banco são do produto** (11/11):
  `devui tables push tabelas.json --project-key pk_...` confere o arquivo aqui, pelas
  regras da nuvem (o arquivo inválido sai com o código 2, com a tabela e o campo, sem sair da máquina), e grava as
  tabelas no produto, com a mesma chave (ou o OIDC) do `publish`; a resposta diz a versão nova. `devui tables get`
  mostra as tabelas em vigor, em JSON, prontas para um `push`. O `devui pack` não põe mais `tabelas` no manifesto:
  um `tabelas.json` ao lado de `web/` é erro, com o motivo apontando para a aba "Banco de dados" do produto e para o
  `devui tables`, e o `--tabelas` saiu ([Banco de dados](banco-de-dados.md)).

- **O produto manda na interface** (11/11):
  num produto com a interface na nuvem, a nuvem recusa o bundle que a placa anuncia com o `REFUSAL` 4
  (`DEVUI_REFUSAL_CLOUD_UI`), e o SDK diz na serial por quê (`bundle REJECT, REFUSAL 4: the product serves its
  interface from the cloud...`) e segue conectado, como em todo `REJECT`; um SDK anterior registra o 4 como número.
  Para esse produto, o firmware pode sair sem interface (sem `web/`): o `HELLO` vai sem os campos do bundle, e as abas
  recebem a publicação do produto ([Firmware sem interface](exemplo-led.md#firmware-sem-interface)).

- **O fuso e o idioma da conta dona na placa** (10/11):
  o quadro `PREFS` (0x66) traz o fuso IANA, a regra POSIX dele e o idioma da conta
  dona, e o SDK anuncia que o conhece pelo bit 7 do `OPTIONS`. Aceito, o SDK guarda os três na NVS (sem regravar
  quando vêm iguais), avisa o app com `DEVUI_EV_PREFS` e, por padrão, aplica a regra com `setenv("TZ", …)` e
  `tzset()`, de modo que `localtime()` sai no fuso da conta, também num boot sem nuvem; `devui_config_t.manual_tz`
  desliga isso. Um `PREFS` fora das regras (a gramática POSIX do `TZ`) é recusado com 4400 e nada muda. O
  limbo e o `devui_factory_reset()` apagam as preferências e devolvem o `TZ` do firmware. `devui_get_prefs()` lê as
  guardadas; no modo local, o `/_devui/env` passa a dizer o `locale` e o `time_zone` da conta (ou `null`). Uma regra
  com hora de transição com sinal (America/Nuuk), que a newlib lê errado, não é aplicada. Exemplo novo:
  `examples/hora-local` ([Preferências da conta](preferencias.md)).

- **Banco de dados simples pela conexão da placa** (10/11): `devui_db_insert`, `devui_db_update`, `devui_db_delete`, `devui_db_find`,
  `devui_db_aggregate` e o genérico `devui_db_request` gravam, leem e somam registros das tabelas que o dono declarou,
  no escopo da placa (`DEVUI_DB_DEVICE`) ou da conta (`DEVUI_DB_ACCOUNT`), com o pedido e a resposta em JSON. O SDK
  monta o pedido e põe nele o escopo; o resultado chega ao callback uma vez (`devui_db_result_t`: o resultado da
  nuvem, a resposta em JSON, a espera pedida). No máximo 4 pedidos de uma vez (o quinto volta `DEVUI_ERR_DB_LIMIT`
  sem ir ao fio); sem resposta em 10 s, ou com a queda da conexão, `DEVUI_DB_UNAVAILABLE`. Sem nuvem, a chamada é
  recusada na hora, a não ser que o app ligue a fila (`devui_db_queue`, na RAM ou na NVS): as inserções esperam e vão
  na ordem quando a conexão volta, cada uma com um `op_id` sorteado na placa, para a nuvem não gravar duas vezes. Os
  métodos `dbInsert`... na casca Arduino; no ESP8266, a fila só na RAM. Exemplo novo: `examples/banco` ([Banco de dados](banco-de-dados.md)).

- **Arduino: a biblioteca pode deixar a Serial em paz** (09/11): compilado com `-D DEVUI_ARDUINO_SERIAL=0` (no
  PlatformIO, em `build_flags`, que chegam também à biblioteca), o `DevUI.begin` não chama `Serial.begin` e o SDK não
  escreve nada na Serial, no ESP32 e no ESP8266: nem a linha do código de pareamento, nem os avisos de onde está a
  chave, nem os erros do `begin`. É para a placa cujo pino de TX da UART0 aciona outra coisa (o relé no TX da
  ESP32-2432S028, a "Cheap Yellow Display"): o `Serial.begin` devolveria o pino à UART, e cada linha o faria comutar.
  O pareamento segue igual, e o código chega ao app pelos eventos `DEVUI_EV_PAIR_CODE` (`pair_code`, `pair_url`,
  `pair_ttl_s`) e `DEVUI_EV_PAIR_CODE_ACCEPTED`, para mostrar na tela ou na página da placa. Ficam fora do alcance da
  opção o log do próprio ESP-IDF (`ESP_LOGx`, os avisos do porte), que só chega ao pino enquanto ele é da UART (um pino
  tomado por `pinMode` não é), as mensagens de boot da ROM e, no ESP8266, a mensagem fatal de estouro da pilha do
  BearSSL, escrita direto nas UARTs. Sem a opção, nada muda (o padrão é 1). Sem mudança na API; no ESP8266, o
  Hello8266 compilado com a opção fica 8,7 KB menor na flash.

- **A nuvem que não conseguiu guardar o bundle pede "tente depois"** (04/11): quando o armazenamento da nuvem falha no fim de uma subida, o `BUNDLE_DONE` vem com `RESULT` 5
  e um `RETRY_AFTER_MS`, no lugar do 3 ("contêiner inválido") de antes. O SDK encerra a subida, avisa o app
  (`DEVUI_EV_BUNDLE_REJECTED` com `result` 5; no Rust, `BundleRejected { result: 5 }`) e registra na serial; a conexão
  segue. Passado o prazo, a própria nuvem pede o bundle de novo na mesma conexão (`BUNDLE_WANT` do 0), e a placa o sobe
  de novo, sem reconectar e sem derrubar abas; no máximo 5 vezes por subida, com a espera dobrando (de 1-2 min a
  16-32 min). O último `RESULT` 5 vem sem `RETRY_AFTER_MS`, e a serial diz que a nuvem não pede mais nesta conexão. Sem mudança na API; o firmware anterior, que já atende o `BUNDLE_WANT` a
  qualquer momento, sobe de novo do mesmo jeito.

- **Modo local: a UI pela LAN e pelo AP do app** (31/10, em revisão): com `CONFIG_DEVUI_LOCAL`, o
  `devui_local()` deixa de responder `ESP_ERR_NOT_SUPPORTED` e a placa serve a própria UI, a lib e o `/_devui/env`
  (`mode: "local"`) em `http://<IP da placa>/`, atrás do login dela com a senha local (80 bits nascidos na placa;
  `devui_local_secret` a dá ao app para mostrar ao dono). Nunca em AP aberto. Cada aba local é uma sessão de
  0x8000 a 0xFFFE, de tipo `DEVUI_SESSION_LOCAL`, papel operador; o tráfego na LAN é HTTP sem TLS. Adições à API v1:
  `devui_local_secret`, `devui_local_secret_renew`, `DEVUI_SESSION_LOCAL` e `DEVUI_LOCAL_SECRET_SIZE` (no Arduino,
  `DevUI.localSecret` e `DevUI.localSecretRenew`, que respondem `ESP_ERR_NOT_SUPPORTED`, como o `local()`). O ESP8266
  fica fora. No exemplo LED, `sdkconfig.localmode` liga o modo ([Modo local](modo-local.md)).

- **A placa atende a API de dispositivos** (26/10): um servidor, um script ou outra placa
  manda uma mensagem ao dispositivo por `POST /v1/devices/{id}/messages`, com uma chave de acesso que o dono cria na
  página dele, e recebe a resposta do firmware ([API de dispositivos](api-de-dispositivos.md)). Na placa, cada chamada
  é uma sessão de tipo API (`SESSION_KIND` 2), que o SDK abre como a de uma aba; o tipo 1 (o túnel) e os desconhecidos
  continuam recusados com 4400. O SDK anuncia no `HELLO` que atende a API (bit 2 de `OPTIONS`), sempre, sem opção do
  firmware; o SDK anterior recusa a sessão, e a nuvem responde `422 firmware_sem_api` a quem chama. Adições à API v1:
  `DEVUI_SESSION_BROWSER` e `DEVUI_SESSION_API`, o campo `session_kind` de `devui_event_t` (no `SESSION_OPEN`) e o
  campo `kind` de `devui_session_info_t`, os mesmos no Arduino (ESP32 e ESP8266). O firmware que não quer chamadas de
  máquina recusa pelo tipo da sessão. No perfil "8266", o `HELLO` de um app sem opções cresce 7 bytes (o `OPTIONS`).
  Exemplo novo: `examples/api-chamada`, uma placa que chama outra pela API, em ESP-IDF.

- **Uma placa chama outra pela própria conexão** (27/10):
  `devui_call(apelido, dados, tamanho, prazo_ms, callback, ctx)` (C), `call` (Rust),
  `DevUI.call` (Arduino, ESP32 e ESP8266), uma adição à API v1. O dono liga as duas placas no portal com um apelido; o
  firmware chama pelo apelido, sem chave e sem segunda conexão TLS, e o callback vem uma vez, na task do SDK, com a
  resposta da outra placa ou o motivo de não ter havido (`DEVUI_CALL_*`, os nomes da API por HTTP, mais
  `DEVUI_CALL_NOT_SENT` e `DEVUI_CALL_ERROR`, do SDK) ([Ligar um dispositivo a outro](api-de-dispositivos.md#ligar-um-dispositivo-a-outro)).
  No fio, os quadros `CALL` (0x24) e `CALL_REPLY` (0x25). A placa chamada vê uma sessão de tipo dispositivo
  (`DEVUI_SESSION_DEVICE`, 3; `SessionKind::Device` no Rust, uma variante nova do enum `#[non_exhaustive]`), que o SDK
  novo abre sempre e anuncia no `HELLO` (bit 3 de `OPTIONS`); o SDK anterior a recusa, e quem chama recebe
  `DEVUI_CALL_UNSUPPORTED`. O `HELLO` não cresce (o `OPTIONS` já ia). Exemplos novos: `examples/chamar-outro` (ESP-IDF)
  e `arduino/examples/ChamarOutro` (ESP32 e ESP8266).

- **Ações com nome no manifesto** (27/10): o `acoes.json` ao lado de `web/` (ou
  `--acoes`) entra no manifesto do bundle como `acoes`, e quem chama pela API pede a ação pelo nome
  (`POST /v1/devices/{id}/actions/{nome}`) ([Ações com nome](api-de-dispositivos.md#ações-com-nome)). `devui pack`,
  `devui publish` e `devui_add_bundle` validam a lista antes de gravar ou enviar (nome, descrição, papel mínimo,
  marcadores `{{nonce}}` e `{{p:<nome>}}` só como valor inteiro, parâmetros tipados, até 32 ações, payload final até
  4 KB no pior caso, manifesto inteiro até 8 KB) e recusam apontando a ação e o campo. `devui publish` com ações manda o manifesto também sem
  assinatura (`Devui-Manifest`) e confere na resposta que a nuvem guardou as ações; elas só existem para o bundle
  publicado pela CLI (a placa nunca manda o manifesto). Sem o arquivo, o manifesto é o de antes, byte a byte; o firmware não muda.

- **O firmware fecha uma sessão** (27/10): `devui_session_close(sessao, motivo)` (C),
  `session_close` (Rust), `DevUI.sessionClose` (Arduino, ESP32 e ESP8266), uma adição à API v1. Manda o
  `SESSION_CLOSE` com o motivo (um código de 1000 a 4999, ou 0 para nenhum) e esquece a sessão na hora, sem
  `DEVUI_EV_SESSION_CLOSE`; o que ainda estava na fila do SDK para ela é descartado. Com 4405, a recusa do firmware: o
  fluxo de eventos da API termina com o evento `closed` (`{"erro":"proibido"}`) e a chamada recebe `403 proibido`
  ([API de dispositivos](api-de-dispositivos.md#o-que-o-firmware-faz-pelo-fluxo)). Serve também para a aba de uma
  pessoa. No ESP32, entra na fila do SDK atrás do que o app pôs antes (uma `devui_reply` à sessão sai antes do
  fechamento); no ESP8266, sai antes de a função voltar.

- **Mudança visível no binding Rust: o tipo da sessão em `Event::SessionOpen` e em `SessionInfo`**. As duas
  ganham o campo `kind: SessionKind` (o enum novo, `Browser`, `Api` ou `Other(u8)`, `#[non_exhaustive]`), o mesmo
  `session_kind`/`kind` do C. Diferente das outras mudanças desde 26/10, esta não é só uma adição: um campo novo numa
  variante e numa struct que já existiam quebra o código que desmonta `Event::SessionOpen { session, role, reopened,
  user }` ou `SessionInfo { open, role }` sem `..`, ou que monta um `SessionInfo` por literal. Conserto: acrescente
  `kind` ou `..` ao padrão. Decisão de 26/10, preferida a uma função nova só para o tipo; a foto da API v1
  (`api/devui-rust-v1.txt`) foi corrigida à mão nesses dois itens, e o `SessionKind` entrou nela como adição. O C e o
  Arduino não mudam.

- **A troca de dono vem assinada**: o build leva a chave de
  posse da nuvem ao lado das raízes e das chaves de ordens (`owner.pub.pem`, e `owner-next.pub.pem` para a troca de
  chave, na pasta das chaves de ordens; o perfil dev leva a de staging do SDK). Com ela, uma geração da posse nova, pelo
  `OWNER_CHANGED` ou pelo `HELLO_ACK`, só vale com o `OWNER_SIG` da nuvem que confere para este `device_id`; sem
  assinatura, de outra chave ou com um byte trocado, a placa a ignora (nem evento, nem gravação) e a serial diz
  `owner change ignored (<motivo>): generation <n>`. Sem a chave no build, como antes. Nada muda na API.
  A troca de dono pelo limbo também (26/10): com a chave, o `HELLO_ACK` que tira a placa do limbo só dá
  `PAIRED` com a geração assinada; sem ela, a placa age como pareada naquela conexão (sem código nem botão), mas não
  avisa o app nem grava o dono (`pairing not taken ...` na serial), e o `PAIRED` vem no primeiro `HELLO_ACK` (ou
  `OWNER_CHANGED`) assinado. A chave de posse é obrigatória no release (desde 26/10): o build ESP-IDF de
  release sem `owner.pub.pem` (fixada como `owner` no `production.sha256`) falha no configure e no `check-bin`, e o
  pacote Arduino da produção (ESP32 e ESP8266) não sai sem ela; só o perfil dev e o endpoint de teste ficam sem. O
  endpoint ESP-IDF com as raízes fixadas como produção é release: só com as chaves de ordens e de posse fixadas,
  como o pacote Arduino.

- **O reset de fábrica vem assinado pela placa** (30/10): o `devui_factory_reset()` com a conexão pronta assina o
  `UNPAIR` com a chave de identidade da placa (a mesma da assinatura do `HELLO`; ECDSA P-256 sobre
  `SHA-256("devui.1/unpair\0" ‖ device_id)`) e o manda com o TLV `SIGNATURE`; depois fecha com 1000 e apaga a
  chave, como antes. O `HELLO` passa a anunciar isso, sempre, no bit 4 de `OPTIONS` (`UNPAIR_SIGNED`), sem opção do firmware; a nuvem trava a placa ao ver o bit e, daí em diante, só marca o
  reset que a placa assinou: um gateway comprometido não reseta mais o registro de uma placa por conta própria. Se a
  assinatura falhar, o `UNPAIR` vai sem ela (a serial diz `UNPAIR signature failed`) e o reset acontece do mesmo
  jeito. Custo: uma assinatura P-256 por reset (o tempo na ESP8266 e no S3 ainda vai ser medido); o `UNPAIR` cresce de 8 para
  75 bytes, e o `HELLO` não cresce (o `OPTIONS` já ia). A nuvem anterior ignora a assinatura. Nada muda na API.
  **Desde 31/10:** a placa que guarda a geração da posse assina também a geração,
  `SHA-256("devui.1/unpair\0" ‖ device_id ‖ OWNER_GEN)`, com a geração em u32 little-endian. Com a identidade de
  fábrica o reset mantém a chave e o `device_id`, e o nonce determinístico daria a mesma assinatura em todo reset: presa
  à geração, que muda a cada pareamento, a assinatura de um reset nunca reseta o dono seguinte. Sem geração guardada,
  vai a mensagem de antes. A nuvem anterior a esta mudança recusa a assinatura com a geração (o reset não é marcado e a placa
  volta como dispositivo novo, ou, com identidade de fábrica, com o mesmo dono): publique a nuvem antes. Nada muda na API.

- **O `HELLO` diz onde a chave mora** (30/10): todo `HELLO` leva o TLV `KEY_STORE` (2 bytes: o esquema e os sinais),
  e a nuvem calcula dele o nível de proteção da chave, mostra na frota e recusa o pareamento num produto que exige
  mais (`PAIR_RESULT` 4; a placa segue no limbo renovando o código, e a serial diz `pairing refused: the key
  protection is below the product minimum (PAIR_RESULT 4)`). O esquema sai do build: identidade de fábrica pela chave
  HMAC do eFuse (4), pelo periférico ECDSA (5) ou sob a flash encryption (3); sem `CONFIG_DEVUI_FACTORY_ID`, a NVS
  (1), e a NVS cifrada (2) só quando a chave está na partição NVS padrão de um build com `CONFIG_NVS_ENCRYPTION` (a
  partição `devui` nunca é cifrada pelo IDF: `nvs_flash_init_partition` não usa a NVS encryption). Os sinais são
  lidos do chip no boot: flash encryption, secure boot e eFuse virtual (para testes). ESP8266 e POSIX mandam NVS, sem
  sinal. O nível é autodeclarado: a assinatura do `HELLO` prova a chave, não onde ela mora. O `HELLO` cresce 5 bytes:
  no perfil "8266", o host mais longo que cabe com os demais campos no máximo cai de 41 para 36 caracteres (o do
  serviço tem 16). A nuvem anterior ignora o TLV. Nada muda na API.

- **O desvínculo e a troca da chave de posse vêm assinados** (27/10). Só na placa com a chave de posse no build; sem ela, nada muda.
  - **O desvínculo:** na placa com uma geração guardada, o fechamento 4410 vira só um aviso (ela reconecta com o
    backoff normal, com o mesmo dono e a mesma geração). Quem leva ao limbo é o `HELLO_ACK` com `OWNED` = 0 e o
    `UNOWN_SIG` (76 bytes: a geração que termina e a assinatura dela, com as convenções do `OWNER_SIG`) de uma geração
    igual ou maior que a guardada (desde 27/10: a geração só sobe); aí, como antes: `UNPAIRED`, a geração
    apagada. De uma geração menor (um desvínculo antigo repetido depois de um pareamento novo: `stale`, sem conferir a
    assinatura), sem assinatura, de outra chave ou com um byte trocado, a placa fica com o dono e a geração, sem
    `ERROR`; a serial diz `unown ignored (<motivo>)`, e a
    conexão segue sem sessão da nuvem e sem código de pareamento até cair ou até a nuvem fechá-la com 4410 depois de
    assinar. Sem geração guardada (nunca pareada com geração assinada, ou já no limbo), `OWNED` = 0 não pede assinatura.
    O reset de fábrica local continua sem assinatura. **A nuvem com o desvínculo assinado vai antes do firmware com ele**: a nuvem anterior manda
    o `OWNED` = 0 sem `UNOWN_SIG`, e a placa desvinculada por ela fica com o dono até a nuvem mandar a assinatura (ou
    até um reset de fábrica local).
  - **A troca da chave de posse:** o `HELLO` leva o `OWNER_KEY_SEQ` (a maior sequência de troca aceita; 0 se nenhuma),
    e o quadro novo `OWNER_KEY` traz a chave nova, a sequência e a assinatura de uma das chaves de posse que a placa
    tem. A sequência só sobe (igual ou menor: `owner key ignored (stale)`; 0 é 4400), e a chave nova tem de ser um
    ponto de P-256 (senão, `point`); aceita, a chave nova vira a atual e a que
    assinou fica como a segunda até a próxima troca. As duas, com a sequência, ficam na NVS (`devui.okeys`) ou, no
    ESP8266, no setor próprio do SDK (um registro novo, a etiqueta 8; o setor já gravado nas placas é lido como antes),
    valem no lugar das do build também depois de reiniciar, e sobrevivem ao reset de fábrica, como as ordens de
    confiança; a troca que a gravação recusa não vale (`owner key ignored (not stored)`), e a nuvem a manda de
    novo. Custo: uma conferência P-256 por troca; no perfil "8266", 136 bytes a mais no `devui_conn_t` e 7 no `HELLO`. Um firmware anterior a este que encontre o registro novo no setor do ESP8266 (voltar de versão) o lê como
    gravação cortada e o descarta, com o que veio depois dele, na gravação seguinte.

- **A placa leva a assinatura da interface** (26/10): com a chave do fabricante no
  build (`devui_pack.py --sign-key <arquivo>`, ou `idf.py -DDEVUI_SIGN_KEY=<arquivo> build` com `devui_add_bundle`, ou
  `devui pack web/ --sign-key <arquivo>` no Arduino), o empacotador assina o bundle e grava os 72 bytes da assinatura
  junto dele (`devui_bundle_sig`, `bundle.sig`); o SDK os manda no `HELLO` (`BUNDLE_SIG`), e a nuvem confere com as
  chaves do produto. Assinatura que não confere (chave desconhecida ou revogada, ou um byte mudado depois de assinar):
  a nuvem recusa o bundle (`REJECT` com `REFUSAL` 2), a placa segue conectada, a serial diz o motivo e a interface de
  antes continua. Conferida: o selo "Assinada" na página do dispositivo. Adições à API v1: o campo `bundle_sig` de
  `devui_config_t` deixa de ser reservado (72 bytes, ou `ESP_ERR_INVALID_ARG`), `DevUIBundle.bundle_sig` (Arduino) e
  `Config::bundle_sig` (Rust). Sem a chave, nada muda. A chave privada nunca entra no firmware.

- **O texto do evento de negócio recusa também os invisíveis** (26/10): U+2028, U+2029, os controles
  bidirecionais (U+061C, U+200E, U+200F, U+202A–U+202E, U+2066–U+2069) e o BOM (U+FEFF); `devui_audit` responde
  `ESP_ERR_INVALID_ARG`. O ZWJ (U+200D) dos emoji compostos segue texto.

- **Interface assinada pela CLI**: `devui keygen` cria a chave Ed25519 do
  fabricante, e `devui publish --sign-key` assina o manifesto (que cita o hash do contêiner); a nuvem confere com as
  chaves públicas do produto, registradas no portal, e a interface ganha o selo "assinada". Só a CLI muda: o firmware e
  o protocolo seguem os mesmos.

- **Eventos de negócio no log do dispositivo** (26/10): `devui_audit("abriu o portão")`
  (C), `audit` (Rust), `DevUI.audit` (Arduino, ESP32 e ESP8266), uma adição à API v1. A placa diz só o que aconteceu:
  a nuvem grava o evento com a hora dela (a da placa vai à parte, quando o relógio dela vale) e com quem estava com a
  interface aberta; sem ninguém, o evento vale do mesmo jeito. Texto de 1 a 128 B (`DEVUI_AUDIT_MAX`) de UTF-8, sem
  quebra de linha nem outro caractere de controle. A nuvem diz no `HELLO_ACK` (`AUDIT_QUOTA`) que aceita o evento e
  quantos: 10 de uma vez e 360 por hora, por padrão, contados também na placa (`DEVUI_ERR_OVER_QUOTA`). Uma nuvem
  anterior não diz, e a função responde `ESP_ERR_NOT_SUPPORTED`; sem dono, `ESP_ERR_INVALID_STATE`. O dono vê os
  eventos na página de eventos do dispositivo, no portal.

- **Modo cofre: a cifragem de ponta a ponta por produto** (31/10). Com
  `CONFIG_DEVUI_VAULT` no build (desligado por padrão) e `devui_config_t.vault = true`, as sessões de navegador do
  produto só trocam mensagens cifradas de ponta a ponta com a moldura do portal
  (`Noise_XXpsk3_25519_AESGCM_SHA256`; no ESP32, o X25519 Everest/HACL\* que já vem no mbedTLS do IDF e o AES-GCM por
  hardware): a nuvem repassa tamanhos e horários, nunca o conteúdo. O PSK nasce na placa (32 B, com a guarda de
  entropia da chave) e sai para o usuário fora da nuvem: `devui_vault_psk_text(texto, tamanho)` dá o texto de 55
  caracteres (11 grupos de 5, com conferência) para a tela, a etiqueta ou a serial; o código curto de pareamento não
  serve de PSK. A chave X25519 da placa vai atestada pela chave de identidade. A placa guarda a lista de acesso (até 8
  usuários, o primeiro é o dono, o papel efetivo é o menos privilegiado entre o da lista e o da nuvem;
  `devui_vault_enroll(false)` fecha a inscrição; a troca de dono e a volta ao limbo apagam a lista;
  `devui_vault_reset(novo_psk)` apaga a lista e, com `true`, sorteia PSK e chave novos). O que muda para o app: o
  `DEVUI_EV_SESSION_OPEN` só vem quando o handshake da aba fecha, com o papel efetivo; a mensagem máxima fica
  `DEVUI_VAULT_OVERHEAD` (26) bytes menor; sem sessões da API de dispositivos nem de outra placa; a nuvem não guarda o
  último estado. No fio: o bit 6 de `OPTIONS` (`VAULT`) e a flag `E2E` em `DATA`. Adições à API v1: o campo `vault`,
  `DEVUI_VAULT_OVERHEAD`, `DEVUI_VAULT_PSK_TEXT_SIZE`, `devui_vault_psk_text`, `devui_vault_reset`,
  `devui_vault_enroll`, e os métodos `DevUI.vaultPskText`, `vaultReset` e `vaultEnroll` (Arduino; no ESP8266 respondem
  `ESP_ERR_NOT_SUPPORTED`). A HAL de cripto ganha duas primitivas opcionais, `x25519` e `aead`, depois de `ctx`; o
  binding Rust ainda não liga o cofre.

### Protocolo 1.2 (a partir de 16/10/2026)

- **Troca de dono avisada ao firmware:** `OWNER_CHANGED` e `OWNER_GEN`, com a geração guardada na NVS; o app apaga os
  dados do dono anterior antes de voltar online.
- **Ordens de confiança** (`TRUST_ORDER`): o tratador confere assinatura, escopo, origem e sequência, e
  aplica a troca de endpoint, de raízes ou de chaves depois dos 7 dias de funcionamento. Uma ordem também entra por um
  caminho local: `devui_trust_order_local()` (C), `trust_order_local` (Rust), `DevUI.trustOrderLocal` (Arduino), e o
  comando de fabricante 0xF0 do Improv no exemplo do LED (`tools/improv_cli.py order`).
- **Recusas do plano:** `QUOTA_KIND` no `ERROR` (a franquia do mês), e o `REJECT` do upload e um `BUNDLE_DONE`
  recusado ditos na serial.
- **`DEVUI_EV_CLOCK_SET`**, o teto da hora da nuvem, e `devui_reply` que só responde na conexão do pedido
  (`DEVUI_ERR_STALE_REQUEST`).
- **Arduino e PlatformIO:** a biblioteca `ThingFace` (`DevUI`), o hello world, o pacote para o Library
  Manager e o PlatformIO, e o `Serial` no USB nativo do C3 e do S3.
- **Ordens no pacote Arduino** (25/10): o pacote leva as três chaves de ordens junto das raízes
  (`src/devui_trust_gen.h`) e liga o tratador do `TRUST_ORDER` no ESP32 (`devui: ordens: tratador ligado` na serial);
  as da produção andam com as raízes dela (as de staging até a cerimônia), e `--order-keys DIR` dá outras a um
  `--endpoint`. A conferência do pacote reprova um com raízes e sem as três chaves.
- **ESP8266** (18 a 21/10): a mesma biblioteca Arduino no core ESP8266 3.1.2, com o perfil "8266" (mensagens de até
  1 KB, até 4 abas, sem ordens assinadas), a pilha própria do BearSSL com zona de guarda e o exemplo `Hello8266`
  ([O SDK no ESP8266](esp8266.md)).
- **Diagnóstico da queda no `HELLO`** (21/10): `LAST_DROP`, o motivo do `OFFLINE` da
  última conexão que ficou online (0 na primeira do boot) com o código de fechamento, e `WIFI_RSSI`, o sinal do Wi-Fi
  em dBm, nos portes ESP-IDF (sem RSSI na P4) e ESP8266; a nuvem os mostra na saúde do dispositivo.
- **Exemplos:** Olá, Formulário e Painel ao vivo, no ESP-IDF e no Arduino; o adaptador do ESPUI (`ThingFaceESPUI`).
- **Linha do código na serial**: o SDK, e não o exemplo, escreve `devui: pair code XXXX-XXXX ttl=NNN` uma vez
  por código que vale na nuvem (o novo, o renovado ou o que volta da NVS, depois de chegar à nuvem); é a linha que o
  portal lê pela USB. A linha em português dos exemplos saiu ([Quickstart](exemplo-led.md#a-linha-do-código-na-serial)).
- **Improv pelo BLE** (opcional: `sdkconfig.ble` no exemplo do LED, só na família ESP32): o mesmo núcleo do
  Improv Serial (Wi-Fi e URL de redirecionamento com a base do `HELLO_ACK`), e uma característica GATT própria que dá o
  código de pareamento atual enquanto a placa não tem dono; o cliente de PC `tools/improv_ble.py`. Custa ~99 KB de heap
  no ESP32 sem PSRAM (o README do exemplo do LED).
  Desde 25/10, com dono o BLE só fica ligado nos 2 primeiros minutos depois do boot, aceitando Wi-Fi
  nessa janela, e depois desliga de vez, devolvendo ~69 KB de heap no ESP32 (~56 KB no S3).
- **`DEVUI_EV_PAIR_CODE_ACCEPTED`** (25/10, adição no fim do enum, nos portes ESP-IDF e ESP8266; `Event::PairCodeAccepted`
  no Rust): o código atual está registrado na nuvem, a cada envio, com o código, a URL e o tempo que resta. A
  característica do código e a URL do Improv do exemplo do LED esperam por ele. **Desde 25/10** ele
  vem da confirmação explícita da nuvem, o `PAIR` `CODE_ACK`, conferida contra o código atual, e
  não mais de 2 s sem um 4429 (que davam por aceito também o código que a nuvem não guardou). Com uma nuvem sem o
  `CODE_ACK`, o evento não vem.
- **A linha `devui: pair code` espera o `CODE_ACK`** (25/10): sai na hora em que a nuvem confirma
  o código atual, em vez de 2 s depois do envio. Com uma nuvem sem o `CODE_ACK`, sai 5 s depois do
  envio, se não veio um 4429 (a regra de antes, com 5 s). Depois do primeiro `CODE_ACK` do boot, essa espera desliga:
  um código que a nuvem não confirmou (um que ela não guardou) não ganha a linha. `devui_pair_code_trusted()` e
  `DEVUI_PAIR_NO_ACK_WAIT_MS` (`devui/devui_conn.h`, cabeçalho do núcleo fora da API v1, que trocou o
  `DEVUI_PAIR_LINE_AFTER_MS`) são a regra, que o exemplo do LED também usa para a característica do BLE e a URL do
  Improv.
- **O link de um código entregue offline continua valendo** (25/10): pedido antes da primeira conexão do boot, o
  código guardado do boot anterior é o que sai (com o tempo máximo, acertado na conexão), em vez de um novo que cedia o
  lugar a ele e matava o link entregue; com 60 s ou menos restando, um novo toma o lugar.
- **Ferramentas:** a CLI de publicação (`devui pack` e `devui publish`), a página de instalação pela USB (ESP Web Tools
  e Improv), e a documentação gerada do repositório.
- **`DEVUI_EV_DUPLICATE` emitido** (25/10, adição): os portes ESP-IDF e ESP8266 passam a mandá-lo quando a nuvem fecha
  a conexão com 4409 (outra placa com a mesma identidade tomou o lugar), logo depois do `DEVUI_EV_OFFLINE` dessa queda
  (que continua saindo, com `close_code` 4409), ou sozinho se o 4409 veio antes do `DEVUI_EV_ONLINE`. O evento estava
  declarado desde o protocolo 1.0 e nenhum porte o emitia. A doc também deixou de dizer que o SDK descarta o pedido que esperou
  demais na fila do app: quem confere essa espera é o app ([Os níveis de confirmação](confirmacao.md#pedido-que-esperou-na-fila-do-app)),
  e `DEVUI_ERR_STALE_REQUEST` quer dizer "a conexão do pedido acabou", não "pedido velho".
- **C3 no PlatformIO** (25/10): o ambiente `esp32c3` de `arduino/platformio` ganhou `ARDUINO_USB_MODE=1` (sem ele o
  build parava em "`USBSerial` was not declared") e a flash em DIO (`board_build.flash_mode = dio`): um app em QIO numa
  C3 de bootloader ou flash DIO lê a NVS errado, apaga a partição `devui` a cada boot e troca o `device_id`
  ([README do Arduino](../arduino/README.md)).

### Protocolo 1.1 (14 a 16/10/2026)

- **Pareamento:** código de 8 caracteres na serial, pelo botão, o resultado e o reset de fábrica; o código sobrevive a
  um reinício.
- **Fila de envio** com `TX_READY`, cota local, keepalive do servidor e mensagens em pedaços.
- **Confiança:** perfis de build (release com as raízes de produção fixadas, desenvolvimento com as de staging), o piso
  de relógio que sobe pelas folhas verificadas, e uma tabela de partições só para ESP-IDF, Rust e Arduino, com a
  identidade numa partição própria (`devui`).
- **Improv Serial** no exemplo do LED, o pacote do ESP Component Registry e o binding Rust interno, com o exemplo no S3
  e na P4.
- **API congelada** (`devui.h` e o binding Rust), conferida a cada build.

### Protocolo 1.0 (13/10/2026)

- O núcleo C99 do `devui.1`, os portes POSIX e ESP-IDF, o empacotador da interface e o exemplo do LED, nos cinco chips
  (ESP32, C3, S3, C6 e P4).

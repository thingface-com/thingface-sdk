# Limites e números medidos

Os limites que o protocolo e a nuvem impõem, e o que o SDK custa numa placa, medido. Cada número traz a base: um limite
vem da especificação `devui.1` ou da nuvem; um número medido diz quando e em quê.

## Mensagens

| Limite | Padrão | Quem fixa |
|---|---|---|
| Quadro recebido pela placa | 1.024 B, com o cabeçalho | a placa (`MAX_RX_FRAME`) |
| Mensagem recebida pela placa | 4.096 B | a placa (`MAX_RX_MSG`) |
| Janela por sessão (o que a nuvem deixa em trânsito para uma aba) | 4.096 B | a placa (`SESSION_WINDOW`) |
| Quadro enviado pela placa | 4.096 B, com o cabeçalho | a nuvem |
| Mensagem enviada pela placa | o tamanho da fila do SDK (até 64 KB com PSRAM) | a placa |
| Mensagem WebSocket no gateway | 16 KiB | a nuvem |
| Mensagem remontada pela lib, vinda da placa | 64 KB | a lib |

Uma mensagem maior que o quadro vai em pedaços, remontados só nas pontas. Acima do limite de quem recebe:
recusa 4413. Uma mensagem que espera mais de **10 s** na fila do relay, ou que a placa lê com mais de 10 s, é descartada sem
ser executada (4408; veja [Os níveis de confirmação](confirmacao.md)).

Os eventos de negócio (`devui_audit`, desde 26/10) têm texto de até **128 B** e a cota que a nuvem diz no `HELLO_ACK`: por
padrão, **10 de uma vez e 360 por hora** por dispositivo; acima dela, `DEVUI_ERR_OVER_QUOTA` na placa (e 4429 da
nuvem, que não grava o evento).

No ESP8266, o perfil "8266" baixa esses limites: mensagens de até 1 KB nos dois sentidos, até 4 abas e sem ordens
de confiança assinadas ([O SDK no ESP8266](esp8266.md)).

Num computador, a maior mensagem recebida é de 64 KB, e a maior enviada, de 16 KB, que é o que a nuvem recebe de uma vez
([O SDK no computador](sdk-de-computador.md)).

## A interface e os dados

- **Bundle:** a interface vem do firmware ou da publicação do produto. A do firmware (a pasta `web/` empacotada) sobe
  da placa para a nuvem, até **512 KB**, e o empacotador avisa quando ela não cabe na partição do alvo; num produto
  com a interface na nuvem, a nuvem a recusa, e as abas recebem só a publicação. A publicação pela CLI vai até
  **512 KiB** sem assinatura; assinada, até o teto do plano da conta ([Referência da CLI](cli.md#devui-publish)).
- **Subidas por dia:** um bundle novo conta até **3 por dispositivo** no dia UTC (vira à 00:00 UTC); a retomada, o
  `HAVE` e o `WAIT` não contam, e os até 2 dispositivos de desenvolvimento da conta não têm teto. Acima disso a nuvem
  responde `REJECT`, e a placa diz na serial.
- **O que a interface guarda no navegador** (`dev.storage`): 64 KiB por usuário e dispositivo no plano Grátis, 256 KiB
  nos pagos; chaves de até 256 caracteres. Sai no logout, quando outra pessoa entra no navegador e depois de 90 dias
  sem uso.

## O banco de dados

Os pedidos da placa ao banco ([Banco de dados](banco-de-dados.md)):

| Limite | Padrão | Quem fixa |
|---|---|---|
| Escritas por placa | **60 por minuto**, com rajada de 10 | a nuvem (`DEVUI_DB_LIMIT`, com a espera) |
| Leituras por placa | 120 por minuto, com rajada de 20 | a nuvem (`DEVUI_DB_LIMIT`, com a espera) |
| Pedidos esperando resposta ao mesmo tempo | **4** | a placa (o quinto volta `DEVUI_ERR_DB_LIMIT` sem ir ao fio) e a nuvem |
| Pedido, em JSON | **4.083 B** (1.011 B no ESP8266); a inserção da fila, 4.055 B (983 B), que ganha o `op_id` | a placa (a fila de envio do SDK; `ESP_ERR_INVALID_SIZE`) |
| Registro | 2 KB e 32 campos | a nuvem (`DEVUI_DB_TOO_LARGE`) |
| Espera pela resposta | 10 s | a placa (`DEVUI_DB_UNAVAILABLE`) |
| Fila de inserções na NVS | **2.048 B** (`DEVUI_DB_QUEUE_FLASH_MAX`); no ESP8266, a fila só na RAM | a placa |
| Tabelas de um produto | 64, de 1 a 32 campos | a nuvem e a CLI |

## A abertura da conexão

Na placa, o TLS e o upgrade do WebSocket esperam a rede até **15 s** (no ESP-IDF e no Arduino para ESP32, o
`network_timeout_ms` do cliente WebSocket, a cada leitura ou escrita; no ESP8266 e no porte POSIX, o mesmo prazo). A
nuvem dá **20 s** a cada etapa da abertura (o `opening_timeout_ms` do gateway). O da placa é menor de propósito: numa
parada da rede, ela desiste e tenta de novo antes de a nuvem cortar a conexão. Em 27/10/2026, numa rede doméstica, o
ESP32 levou de 3 a 16,5 s do DNS ao `HELLO_ACK` em 49 aberturas, e os 10 s de antes cortaram uma (`-0x7280` na
serial). Uma placa só ganha o prazo novo quando é gravada com o SDK de depois dessa data.

## O que o SDK custa numa placa (medido em 13/10/2026)

Medido com o SDK do protocolo 1.0 e o ESP-IDF 5.5.5, no exemplo do LED; o SDK cresceu desde então, e estes números são a ordem
de grandeza, não a promessa.

| O quê | ESP32 (sem PSRAM) | C3 |
|---|---|---|
| Heap livre só com o Wi-Fi | 251.664 B | 206.392 B |
| Heap livre em regime, com 0 a 4 abas | ~228 KB | ~183 KB |
| Heap livre no pior momento, 4 abas a 10 msg/s | ~203 KB | — |
| Flash do SDK com o cliente WebSocket e o TLS | 31,8 a 36,4 KB | 37,3 a 44,8 KB |
| Assinatura P-256 do `HELLO` | 273 ms a 160 MHz; 205 ms a 240 MHz | 141 ms |
| Do IP ao `HELLO_ACK`, p50 / p95 | 2,59 / 3,54 s a 160 MHz; 1,92 / 2,46 s a 240 MHz | 1,45 / 2,44 s |
| Ida e volta da página à placa (`ack: 'device'`), p50 | ~100 ms com `WIFI_PS_MIN_MODEM`; 34 ms sem economia | ~100 ms; 22 ms sem economia |
| Folga de pilha: task do SDK / task do WebSocket (6 KB cada) | 3,8 a 4,2 KB / 2,6 a 3,5 KB (os dois chips juntos) | |

O alvo do produto é deixar **pelo menos 100 KB** de heap livre num ESP32 sem PSRAM. A economia de energia padrão
do Wi-Fi põe ~70 ms na mediana da ida e volta; o p95 da abertura do ESP32 a 160 MHz passa da meta de 3 s, e a 240 MHz
cabe.

No core Arduino 3.3 como ele vem, o SDK custa o dobro: o mbedTLS pré-compilado do core usa buffers TLS fixos, e a
sessão do SDK parada ocupa ~40 KB em vez de ~4 KB (medido em 11/11/2026 no ESP32 sem PSRAM: ~82 KB de RAM de 8 bits
com o SDK online, contra ~45 KB com os buffers dinâmicos). A receita para o Arduino no ESP32 sem PSRAM, com as
medidas, está em [ESP32 sem PSRAM no Arduino](esp32-sem-psram.md).

## A memória no ESP32

Medido em 27/11/2026 num ESP32 sem PSRAM (ESP32-D0WD-V3 a 160 MHz), com o ESP-IDF 5.5.5 e o exemplo do LED (com o
Improv pela serial e os buffers dinâmicos do mbedTLS), contra a nuvem de produção. O heap é o interno, e os valores
livres já descontam a task de medição do firmware de teste (4,4 KB).

| O quê | SDK 1.13.0 | SDK 1.15.0 |
|---|---|---|
| Heap livre com o Wi-Fi e o IP, sem o SDK | 214,7 KB | 218,8 KB |
| Heap livre com a conexão aberta, sem abas | 181,1 KB | 188,8 KB |
| O menor na abertura da conexão | 171,5 KB | 178,9 KB |
| A conexão do núcleo | 12.968 B | 9.664 B |
| O SDK com a conexão aberta: heap | 33,6 KB | 30,0 KB |
| O SDK: RAM estática (a pilha da task dele, de 6.144 B, e o estado do porte) | 8,0 KB | 8,0 KB |
| O Improv pela serial (`devui_improv`): RAM estática | 4,8 KB | 0,7 KB |

Os 4,1 KB a mais sem o SDK são o buffer de ordem do Improv, que saiu da RAM estática.

**Para onde vai o heap do SDK** (1.15.0, pelo rastreio do heap do ESP-IDF e pelo layout da conexão): a conexão do
núcleo, 9,7 KB (a fila de envio, 4.096 B; as ordens de confiança, 1,6 KB; o buffer de montagem, 1.536 B); a task do
cliente WebSocket, 6,5 KB (a pilha de 6.144 B); as filas do porte, 5,0 KB; o cliente WebSocket e o transporte, 3,6 KB
(três buffers de 1.024 B); o TLS parado, ~2,8 KB.

**Os piores momentos**, todos passageiros:

| Momento | A mais que parado |
|---|---|
| A abertura da conexão (o handshake do TLS e a assinatura do `HELLO`) | ~10 KB |
| Tráfego de 3 abas (10 pedidos por segundo de 100 B, depois 4 por segundo de 1.000 B) | de 3 a 15 KB nas amostras; 21,8 KB no pior instante |
| A reconexão logo depois do pareamento (a conexão anterior ainda não foi devolvida) | 27,8 KB |

**As pilhas** de 6.144 B (`CONFIG_DEVUI_TASK_STACK` e `CONFIG_DEVUI_WS_TASK_STACK`): a do SDK usou até 3,3 KB, e a do
WebSocket, até 3,4 KB, na abertura, no pareamento e sob o tráfego acima. O callback de mensagens do app roda na do
SDK: um callback pesado usa mais.

**Para um app de mensagens pequenas:** `CONFIG_DEVUI_TX_QUEUE` (a fila de envio, 4.096 B por padrão) em 2.048 dá
2,0 KB a mais de heap, e em 1.024, 3,0 KB (medido). A maior mensagem que a placa envia é a fila menos 10 B.

A regra inteira está na especificação do protocolo, `devui.1`.

# Exemplo "Painel ao vivo" (F2 T12.1)

As leituras da placa numa página, ao vivo: o heap livre e o mínimo desde o boot, o RSSI do Wi-Fi, a temperatura do chip
(onde há sensor: S3, C3 e C6; o ESP32 não tem) e o tempo ligado, uma amostra a cada período (1 s por padrão), com um
gráfico de cada uma. A página nunca mostra uma leitura velha como atual: sem amostra nova por três períodos, ou sem
canal, ela diz VELHO e risca os valores.

O mesmo exemplo existe no Arduino, em `arduino/examples/Painel`, com a mesma página e as mesmas mensagens.

## As mensagens

- Da placa, marcada como estado (`DEVUI_STATE`, D20), a cada período e só com alguma aba aberta:
  `{"periodo_ms":1000,"ao_vivo":true,"perdidas":0,"amostra":{"seq":42,"uptime_s":41,"heap":182340,"heap_min":171204,"rssi":-58,"temp_dc":412}}`
  (`temp_dc` em décimos de °C; `rssi` e `temp_dc` são `null` sem leitura).
- A uma aba que abre, ou que volta depois de uma queda: o mesmo, com `"historico":[...]` (as últimas 30 amostras) no
  lugar de `"amostra"`. O gráfico já começa cheio.
- Da página: `{"ao_vivo":false}` pausa e `{"ao_vivo":true}` retoma (o valor absoluto, por `send` com
  `ack: 'device'`: o próximo estado diz se a placa aplicou); `{"periodo_ms":2000}` muda o período, de 500 a 10.000 ms,
  por `request`, respondido depois de aplicado (`{"ok":true,"periodo_ms":2000,"ao_vivo":true}`).

## A última amostra vence

Uma amostra que o SDK recusa (a fila dele cheia, `ESP_ERR_NO_MEM`; a cota do plano, `DEVUI_ERR_OVER_QUOTA`) não volta
para a fila: ela é contada em `perdidas`, e a próxima leva a notícia. Num painel ao vivo, reenviar uma leitura velha
só atrasaria a nova. Pausado, não há próxima: o estado mais recente vai de novo depois do `DEVUI_EV_TX_READY` (ou um
segundo depois, no caso da cota). A página conta também as lacunas que ela mesma viu (um `seq` que pulou).

O histórico de uma aba que abre é outra coisa: ele vai uma vez só, para aquela aba. Recusado, ele vai de novo para ela
depois do `TX_READY` (ou um segundo depois), até ir ou a aba fechar. Com todos os números no maior tamanho, o histórico
tem cerca de 3,4 KB: cabe no buffer do exemplo (`AM_STATE_CAP`) e na maior mensagem do SDK (4 KB), o que o
`tests/test_amostras.c` confere.

A idade da última amostra é medida pelo relógio da aba, a partir da chegada, nunca comparando o relógio da placa com o
do navegador (como no exemplo "Estado da placa"). Pausado, o painel diz "Pausado" com a idade da última amostra.

## Estado, fila e reconexão

Os callbacks só copiam e enfileiram (as abas abertas são contadas ali, com operações atômicas, sem bloquear: +1 no
`SESSION_OPEN`, -1 no `SESSION_CLOSE`, zero no `OFFLINE`); a task do app amostra, manda e aplica. As amostras, o estado
em JSON e a lista das abas à espera do histórico ficam em `main/amostras.c`, sem cabeçalho do ESP-IDF, testado no PC e
copiado para o exemplo do Arduino pelo empacotador. A amostra é tirada
sempre, com ou sem aba, para o histórico estar pronto; só é mandada com alguma aba aberta, ao vivo e online. Um pedido
de uma conexão que caiu, ou que esperou mais de 10 s, é descartado, como nos outros exemplos.

## Compilar

Como o exemplo "Olá": um build de release, com o Wi-Fi em `sdkconfig.local`, fora do git. Dentro de `examples/painel`:

```
idf.py -B build/esp32s3 -D IDF_TARGET=esp32s3 -D SDKCONFIG=build/esp32s3/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.local" build
```

O sensor de temperatura entra só nos chips que o têm (`SOC_TEMP_SENSOR_SUPPORTED`, driver `esp_driver_tsens`); sem
ele, a página mostra "-". O CI compila com `tools/ci_idf_examples.sh <alvo> painel`.

## Sem porta aberta

Wi-Fi só em modo estação e só a conexão de saída do SDK: nenhum ponto de acesso, nenhum servidor local (§10.2, item 12,
do escopo; `tests/test_examples.py`).

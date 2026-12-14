# Medição do modo cofre (F3 T8.1)

Firmware de teste que mediu, para o §10.3 do escopo (modo cofre), o custo no dispositivo da cifra ponta a ponta com
o mbedTLS do ESP-IDF. Não faz parte do SDK publicado: o `CMakeLists.txt` da raiz, o componente do ESP-IDF e o pacote
Arduino não levam esta pasta. Fica no repositório para repetir a medição depois (outro IDF, outra placa, outra
configuração do mbedTLS).

## O que mede

- **Acordo de chaves**, gerar e DH: o X25519 do ECP do mbedTLS (o caminho padrão do `mbedtls_ecdh`), o X25519
  Everest/HACL* que vem dentro do mbedTLS (`3rdparty/everest`; o IDF compila a biblioteca sem a variante ligada, e
  `main/everest_x25519.c` compila o mesmo arquivo com ela) e o ECDH P-256 do mbedTLS.
- **ECDSA P-256**, assinar e verificar (a chave de identidade que atesta a X25519).
- **Handshake `Noise_XXpsk3_25519_AESGCM_SHA256` do lado do dispositivo (respondedor)**, montado com as primitivas do
  mbedTLS: não é uma biblioteca Noise, é o custo das operações dela. Por handshake: 1 geração de chave, 3 DH (ee, es,
  se), 7 HKDF-SHA-256 (6 MixKey/MixKeyAndHash e o Split), 5 AES-256-GCM curtos (as 2 cargas e a chave estática de
  cada lado, mais a carga vazia da primeira mensagem) e os SHA-256 do MixHash. As chaves do iniciador são geradas
  antes e ficam fora do tempo. Com P-256 no lugar do X25519, o mesmo padrão sai do Noise padrão (que não define P-256);
  está aqui só para comparar.
- **Cifra por mensagem**: AES-256-GCM e ChaCha20-Poly1305, cifrar e decifrar, com 64, 256, 1024 e 4096 B.
- **RAM por sessão**: o heap antes e depois do estado de transporte (dois contextos AES-256-GCM, contadores, hash e a
  chave do par), de uma sessão e a média de 8; e o pico de heap e de pilha de um handshake. O pico de heap é um teto:
  o IDF guarda o mínimo por região de heap, e a soma dos mínimos pode ficar abaixo do menor total.

Cada operação roda 1 vez de aquecimento e 30 medidas, pelo contador de ciclos da CPU (32 bits: volta a cada 2^32 / f s,
11,9 s a 360 MHz; a operação mais longa leva menos de 1 s), com um `vTaskDelay(1)` entre as medidas, fora do tempo.
Sai a mediana, o p95 (posto mais próximo), o mínimo e o máximo, em µs.

Controles, todos na própria execução: o vetor da RFC 7748 §6.1 nos dois X25519, os dois X25519 dão o mesmo segredo
com as mesmas chaves, os dois lados de cada curva concordam, o ECDSA recusa o hash trocado, o GCM e o ChaCha20-Poly1305
recusam o tag trocado, e nenhuma chamada medida devolve erro do mbedTLS (uma chamada que desiste cedo passaria por
rápida). Qualquer falha sai como `T81|FAIL|...` e entra na conta de `T81|FIM|falhas=N`.

## Como compilar

ESP-IDF **v5.5.5** (Mbed TLS 3.6.7), o da medição de 26/10; com outro IDF o `CMakeLists.txt` compila, mas avisa,
porque o mbedTLS muda e os números também. Sem componente gerenciado: o lock do component manager vai para a pasta
de build. Uma pasta de build por alvo e por modo, dentro desta pasta (o `.gitignore` da raiz ignora `build/`):

```
idf.py -B build/esp32-hw -D IDF_TARGET=esp32 -D SDKCONFIG=build/esp32-hw/sdkconfig build
idf.py -B build/esp32-sw -D IDF_TARGET=esp32 -D SDKCONFIG=build/esp32-sw/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.sw" build
```

`IDF_TARGET` é `esp32`, `esp32c3` ou `esp32p4`. Os modos:

- **hw**: o padrão do IDF para o alvo (AES, SHA e MPI por hardware nas três placas; GCM e ECC por hardware só na P4).
- **sw** (`sdkconfig.sw`): todos os aceleradores do mbedTLS desligados.

A base vem de `sdkconfig.defaults` (`-O2`, sem Wi-Fi, sem o watchdog de tarefa) e de `sdkconfig.defaults.<alvo>` (o
relógio mais alto de cada chip: 240, 160 e 360 MHz; na P4, as opções de revisão da Guition rev 1.3, as mesmas do
`examples/led`). O firmware imprime no começo o chip, a revisão, o relógio, o IDF, o mbedTLS, a otimização e os
aceleradores ligados, então a linha `T81|H|` diz com que base cada execução foi feita.

## Como rodar e ler

```
idf.py -B build/esp32-hw -p COMxx flash monitor
```

O firmware espera 6 s depois do reset (tempo de abrir a porta) e roda tudo uma vez (a linha final traz a duração em
`s=`); termina em `T81|FIM|falhas=0|heap_livre=...|s=...`. Só interessam as linhas que começam com `T81|`:

| Linha | Conteúdo |
|---|---|
| `T81\|H\|...` | a base: chip, revisão, `cpu_mhz`, IDF, mbedTLS, otimização, aceleradores |
| `T81\|OK\|...`, `T81\|FAIL\|...` | um controle |
| `T81\|R\|<operação>\|<variante>\|n=30\|med_us=\|p95_us=\|min_us=\|max_us=` | uma operação medida |
| `T81\|M\|<medida>\|...\|bytes=` | memória: `handshake_heap_pico`, `handshake_pilha_pico`, `sizeof`, `sessao_ram` |
| `T81\|FIM\|falhas=N\|...` | fim; `falhas` diferente de 0 invalida a execução |

Nas placas com USB-JTAG (C3, P4), o reset pela porta precisa reescrever o DTR.
Os números de 26/10, com a base e o controle contra a fonte (Oryx), estão no §10.3 do escopo.

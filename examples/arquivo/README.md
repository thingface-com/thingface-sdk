# Exemplo "Arquivo"

A placa envia um arquivo para a nuvem com `devui_file_send`, e quem abre o dispositivo o baixa na aba **Arquivos** da
página dele no portal (ou na interface da própria placa, pela `s.files` da lib). O arquivo tem até 100 MiB, fica
guardado por 30 dias e sobe **em partes de 5 MiB**, por HTTPS direto ao armazenamento: os bytes não passam pela conexão
do SDK, não gastam a franquia do mês e não ficam atrás das mensagens do app.

## A retomada

Quem sabe o que já chegou é a nuvem; a placa não guarda nada do envio. Depois de uma queda de conexão, de um reinício
ou de uma falta de energia, o app chama `devui_file_send` de novo **com o mesmo nome, tamanho e tipo**, e só as partes
que faltam sobem. No pior caso, a parte que estava no meio (5 MiB) vai de novo. Um envio parado por mais de 24 h
recomeça do zero.

Para retomar, o arquivo precisa poder ser relido a partir de qualquer posição: o `read` recebe o `offset`. Neste
exemplo o arquivo é inventado pela placa, sempre com os mesmos bytes; num produto, o `read` faz `fseek` e `fread` num
cartão SD ou na flash.

Experimente: comece o envio, desligue a placa no meio e ligue de novo. O log mostra `(retomado)` e o envio continua.

## Antes

- A placa precisa ter dono: no limbo, a nuvem recusa (`forbidden`). O exemplo pede o código de pareamento sozinho.
- A conta precisa ter espaço na cota de arquivos do plano (`quota`): 200 MiB no Grátis, 5 GiB nos pagos.
- Cada placa conclui até 24 envios por dia (`limit`).

## O que o firmware precisa

- `devui_file` nos `PRIV_REQUIRES` do componente do app.
- A curva **P-384** e o **pacote de CAs do ESP-IDF** ligados (`CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED`,
  `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE`): são as raízes do armazenamento, as mesmas do download da atualização de
  firmware. Sem eles o projeto não configura, com a mensagem que diz o que ligar.
- Uma task do app com 8 KB de pilha para chamar `devui_file_send`, que bloqueia até o arquivo estar na nuvem. Nunca de
  dentro de um callback do SDK.
- Memória para uma segunda sessão TLS enquanto uma parte sobe.

## Rodar

```sh
idf.py set-target esp32s3      # ou esp32, esp32c3, esp32c6, esp32p4
idf.py menuconfig              # "devui example: sending a file": o tamanho e o nome; o Wi-Fi em "devui examples"
idf.py flash monitor
```

O envio começa quando a placa fica online pela primeira vez; o botão BOOT (GPIO 0) envia de novo.

## O modo cofre

O arquivo fica guardado na nuvem como a placa o enviou, **sem a cifragem de ponta a ponta** do modo cofre. Quem precisa
de sigilo cifra o arquivo no próprio app antes de enviar.

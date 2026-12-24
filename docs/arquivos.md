# Arquivos: a placa envia um arquivo para a nuvem

Desde o SDK 1.14.0, a placa pode mandar um arquivo de até **100 MiB** para a nuvem. A nuvem o guarda por **30 dias**,
e quem abre o dispositivo o baixa na aba **Arquivos** da página dele no portal, ou na interface da própria placa (a
`s.files` da lib). Serve para o que não cabe numa mensagem nem num registro do banco: um log, uma captura, uma
gravação, um dump de diagnóstico.

O envio **retoma**: se a conexão cair, a placa reiniciar ou faltar energia no meio, o envio seguinte continua de onde
parou, sem recomeçar do zero.

Vale para a família ESP32 (ESP-IDF, Arduino-ESP32 e Rust). O ESP8266 não envia arquivos nesta versão: o envio abre uma
segunda sessão TLS, para a qual ele não tem memória.

## Como funciona

1. O app diz o nome e o tamanho do arquivo e dá uma função que entrega os bytes a partir de uma posição. O arquivo
   nunca fica inteiro na RAM.
2. O SDK pede o envio à nuvem pela conexão que já existe. A nuvem confere o dono, o tamanho e a cota da conta.
3. O arquivo sobe em **partes de 5 MiB**, cada uma por HTTPS direto ao armazenamento, num endereço que a nuvem assina
   para aquela parte. Os bytes não passam pela conexão do SDK: não gastam a franquia do mês nem ficam atrás das
   mensagens do app.
4. Com todas as partes lá, a nuvem fecha o arquivo e ele aparece para baixar.

## A retomada

Quem sabe o que já chegou é a nuvem. A placa não guarda nada do envio.

| O que aconteceu | O que o SDK faz |
|---|---|
| A conexão com a nuvem caiu | espera ela voltar e continua; as partes que já subiam seguem subindo |
| A conexão com o armazenamento caiu no meio de uma parte | manda aquela parte de novo, inteira |
| A placa reiniciou ou ficou sem energia | o app chama o envio de novo com o **mesmo nome, tamanho e tipo**; só as partes que faltam sobem |

No pior caso, a parte que estava no meio (5 MiB) vai duas vezes. Um envio parado por mais de **24 h** é abandonado
pela nuvem, e o seguinte recomeça do zero. Mandar outro arquivo (outro nome ou tamanho) enquanto um está pela metade
troca o de antes pelo novo: é um envio por placa de cada vez.

Para retomar, **o arquivo precisa poder ser relido a partir de qualquer posição**. Um arquivo num cartão SD ou na
flash pode; um fluxo que só existe uma vez (a leitura ao vivo de um sensor) precisa ser gravado antes.

Um reset por hardware no meio de uma leitura pode deixar um cartão SD travado até a energia ser desligada: isso é do
cartão e da placa, não do SDK. Se o seu produto reinicia a placa pelo pino de reset, prove esse caso no seu hardware.

## ESP-IDF

O componente é o `devui_file`, ao lado do `devui`. No `CMakeLists.txt` do app:

```cmake
idf_component_register(SRCS "main.c" PRIV_REQUIRES devui devui_file)
```

```c
#include "devui_file.h"

static int ler(void *ctx, uint32_t offset, uint8_t *buf, size_t len)
{
    FILE *f = ctx;
    return fseek(f, (long)offset, SEEK_SET) == 0 && fread(buf, 1, len, f) == len ? 0 : 1;
}

static void enviar(FILE *f, uint32_t tamanho)
{
    const devui_file_send_t pedido = {.name = "log.bin", .size = tamanho, .read = ler, .ctx = f};
    devui_file_result_t r;
    devui_file_err_t e = devui_file_send(&pedido, &r);
    if (e == DEVUI_FILE_OK) {
        ESP_LOGI("app", "na nuvem: %s, guardado até %s", r.id, r.expires);
    } else {
        ESP_LOGW("app", "não foi: %s", devui_file_err_name(e));
    }
}
```

O `devui_file_send` **bloqueia** até o arquivo estar na nuvem ou até dizer por que não está. Chame-o de uma task do
app com pelo menos 8 KB de pilha, nunca de dentro de um callback do SDK.

| Campo de `devui_file_send_t` | O que é |
|---|---|
| `name` | o nome com que a pessoa vê e baixa o arquivo: de 1 a 128 caracteres, sem barra nem caractere de controle |
| `type` | o tipo de mídia (`"text/csv"`); `NULL` é `application/octet-stream`. O download sai sempre como anexo |
| `size` | o tamanho em bytes, conhecido antes de começar: de 1 a 104.857.600 |
| `read` | preenche `buf` com `len` bytes a partir de `offset`; devolve 0, ou outro valor se falhou |
| `cancel` | opcional: `true` para o envio onde está (ele retoma depois) |
| `progress` | opcional: os bytes que a nuvem já tem, contados por partes inteiras (anda de 5 MiB em 5 MiB) |
| `patience_s` | por quanto tempo um passo pode falhar em seguida antes de desistir; 0 são 120 s, `UINT32_MAX` é nunca |
| `no_hash` | não calcula nem declara o SHA-256 do arquivo |
| `sending` | opcional (desde a 1.16.0): os bytes já entregues ao armazenamento, pedaço a pedaço, para a barra de progresso |

O projeto precisa da curva **P-384** e do **pacote de CAs do ESP-IDF** (`CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED` e
`CONFIG_MBEDTLS_CERTIFICATE_BUNDLE`): são as raízes do armazenamento, as mesmas do download da
[atualização remota](ota.md#o-pacote-de-cas). Sem eles o projeto não configura, e a mensagem diz o que ligar.
`CONFIG_DEVUI_FILE_BUF` (4.096 B) é quanto do arquivo é lido e enviado de cada vez; um cartão SD rende mais com 16 KB.

**Uma barra de progresso:** o `progress` só muda quando uma parte inteira chega, e uma parte pode levar um minuto
num Wi-Fi lento. Para uma barra que anda sempre, use o `sending` (desde a 1.16.0): ele é chamado a cada pedaço
(`CONFIG_DEVUI_FILE_BUF`) entregue ao armazenamento, com os bytes das partes que a nuvem já tem mais os da parte a
caminho. A parte a caminho ainda não está guardada: se ela falha e é reenviada, o `sending` volta ao começo dela. O
que a nuvem guardou é o que o `progress` diz. No Arduino é o último parâmetro do `DevUIFile.send`; no Rust, o
`Source::sending`. Antes da 1.16.0, use o `offset` que o seu `read` recebe.

**O que esperar:** num ESP32-P4 com o Wi-Fi por um C6 (ESP-Hosted), o envio mediu cerca de 90 KB/s (12,5 MB em 138 s);
pelo cabo de rede, cerca de 270 KB/s. Durante as partes, o heap interno livre caiu de 72 a 76 KB (a segunda sessão
TLS).

O exemplo completo está em [`examples/arquivo`](../examples/arquivo/README.md).

## Arduino (ESP32)

```cpp
#include <DevUI.h>
#include <DevUIFile.h>
#include <SD.h>

File f = SD.open("/log.bin");
devui_file_result_t r;
devui_file_err_t e = DevUIFile.send(f, "log.bin", &r);   // bloqueia até o arquivo estar na nuvem
if (e == DEVUI_FILE_OK) Serial.printf("guardado até %s\n", r.expires);
else Serial.printf("não foi: %s\n", DevUIFile.errName(e));
```

O `DevUIFile.send` aceita um `File` aberto de qualquer sistema de arquivos (SD, LittleFS) ou um `devui_file_send_t`
com o `read` do próprio sketch. Chame-o do `loop()`, nunca de um callback do SDK. O sketch completo é o
`Arquivo` dos exemplos da biblioteca.

## Rust

O crate é o `devui-file`, ao lado do `devui`. Ele traz o componente C junto; basta depender dele diretamente.

```rust
struct Log(std::fs::File);
impl devui_file::Source for Log {
    fn read(&mut self, offset: u32, buf: &mut [u8]) -> Result<(), ()> {
        use std::io::{Read, Seek, SeekFrom};
        self.0.seek(SeekFrom::Start(offset.into())).map_err(|_| ())?;
        self.0.read_exact(buf).map_err(|_| ())
    }
}

match devui_file::send(&devui_file::Options::new("log.bin", tamanho), &mut Log(arquivo)) {
    Ok(s) => log::info!("na nuvem: {} até {}", s.id, s.expires),
    Err(e) if e.resumable() => { /* chame de novo depois: continua de onde parou */ }
    Err(e) => log::warn!("não foi: {e:?}"),
}
```

O `send` bloqueia: chame-o de uma thread do app com 8 KB de pilha. O `examples/rust` envia um arquivo quando o
`DEVUI_FILE_BYTES` está no `local.env`.

## O que pode voltar

| Resultado | O que quer dizer | Continua depois? |
|---|---|---|
| `DEVUI_FILE_OK` | a nuvem tem o arquivo inteiro | — |
| `DEVUI_FILE_ERR_OFFLINE` | sem nuvem durante toda a paciência | sim |
| `DEVUI_FILE_ERR_NETWORK` | o armazenamento não aceitou uma parte durante toda a paciência | sim |
| `DEVUI_FILE_ERR_CANCELLED`, `_READ` | o `cancel` do app parou, ou o `read` falhou | sim |
| `DEVUI_FILE_ERR_LIMIT` | o teto de envios do dia desta placa acabou; `retry_after_ms` diz quando | sim, depois da espera |
| `DEVUI_FILE_ERR_BUSY`, `_NO_MEM` | outro envio em curso, ou sem memória para os buffers | sim |
| `DEVUI_FILE_ERR_QUOTA` | a cota de arquivos do plano está cheia | depois que o dono apagar arquivos ou mudar de plano |
| `DEVUI_FILE_ERR_FORBIDDEN` | a placa não tem dono | depois de pareada |
| `DEVUI_FILE_ERR_TOO_LARGE`, `_ARG` | acima de 100 MiB, ou o pedido fora da forma | não |
| `DEVUI_FILE_ERR_REFUSED`, `_PROTOCOL` | a nuvem recusou de outro jeito, ou respondeu algo que esta versão não lê | não |

## Limites

| O quê | Quanto |
|---|---|
| Tamanho de um arquivo | até 100 MiB |
| Tempo guardado | 30 dias depois de chegar inteiro |
| Cota de arquivos da conta | 200 MiB no plano Grátis, 5 GiB nos pagos (o que está guardado mais o que está chegando) |
| Envios concluídos por placa | 24 por dia (UTC) |
| Envio parado | abandonado depois de 24 h |
| Envios ao mesmo tempo | um por placa |
| Pedidos da interface (`list`, `url`, `download`) | 120 por minuto por pessoa em cada dispositivo, até 60 de uma vez; por um link de convidado, 60 por minuto, junto com o banco |
| Arquivos apagados pela interface | 60 por minuto por pessoa em cada dispositivo, até 30 de uma vez |

Acima disso, a lib rejeita o pedido com `limite` e o tempo de espera. Uma tela que mostra a lista não precisa pedi-la sem
parar: peça de novo quando a placa avisar que mandou um arquivo.

## Quem baixa

Todo mundo que abre o dispositivo lista e baixa os arquivos: o dono, o administrador, o operador, o leitor e quem
entra por um link de convidado do dispositivo (sem conta). Apagar antes dos 30 dias é do dono e do administrador. Quando a placa troca de dono ou é desvinculada, os arquivos dela na
conta de antes são apagados: o dono novo não vê o que o anterior recebeu.

Na interface da própria placa, a lib dá a lista e o download:

```js
const { files } = await dev.files.list();
botao.onclick = () => dev.files.download(files[0].id);
```

O `download` pede ao portal que inicie o download: a interface da placa roda numa moldura que não navega até o
armazenamento nem o busca por `fetch`. O `dev.files.url(id)` dá o endereço (vale 5 minutos) para mostrar, copiar ou
abrir em outra aba com `window.open`, que passa pela confirmação do portal.

## O que a nuvem não faz

- **Não cifra de ponta a ponta.** O arquivo fica guardado como a placa o enviou, mesmo em produto no
  [modo cofre](quickstart.md). Quem precisa de sigilo cifra o arquivo no próprio app antes de enviar.
- **Não confere o conteúdo.** A nuvem não lê os bytes. O SHA-256 que o SDK calcula e declara no fim fica guardado com
  o arquivo, para quem baixa conferir; se o arquivo mudou na placa entre duas metades de um envio retomado, é esse
  hash que mostra.

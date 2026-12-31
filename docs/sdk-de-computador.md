# O SDK no computador (Linux e Windows)

Um programa no Linux ou no Windows pode ser um dispositivo do ThingFace, como uma placa: ele abre uma conexão de saída, é
pareado a uma conta, e a interface dele abre no portal, de qualquer lugar, sem porta aberta no roteador, sem túnel e sem IP
fixo. Serve para um servidor pequeno, um contêiner, um computador industrial ou um Raspberry Pi com sistema de 64 bits.

O SDK do computador tem as mesmas funções do SDK do ESP32, com os mesmos nomes e as mesmas regras. Está em C, com
biblioteca pronta, e em Rust.

## Começar em C

1. Baixe o pacote do seu sistema na [página das versões](https://github.com/thingface-com/thingface-sdk/releases):
   `linux-x64`, `linux-arm64` ou `windows-x64`. O `SHA256SUMS.txt` da mesma página confere o arquivo. O pacote traz o
   `devui.h`, a biblioteca e as licenças; não há mais nada a instalar.
2. Escreva o programa:

```c
#include "devui.h"
#include <stdio.h>
#include <unistd.h>

static void no_evento(const devui_event_t *e, void *ctx)
{
    if (e->type == DEVUI_EV_PAIR_CODE) {
        printf("pareie com %.4s-%s\n", e->pair_code, e->pair_code + 4);
    }
}

static void na_mensagem(const devui_msg_t *m, void *ctx)
{
    if (m->flags & DEVUI_REQUEST) {
        devui_reply(m, m->data, m->len); /* devolve o que a página mandou */
    }
}

int main(void)
{
    devui_config_t cfg = DEVUI_CONFIG_DEFAULT();
    cfg.data_dir = "/var/lib/meu-programa";
    cfg.fw_version = "1.0.0";
    cfg.project_key = "pk_..."; /* a chave do seu produto, da página dele no portal */
    devui_on_event(no_evento, NULL);
    devui_on_message(na_mensagem, NULL);
    if (devui_start(&cfg) != DEVUI_OK) {
        return 1; /* o motivo saiu no stderr */
    }
    devui_pair_begin(); /* DEVUI_ERR_HAS_OWNER quando já está pareado */
    pause();
}
```

3. Compile e rode:

```sh
gcc -Isdk/include programa.c -Lsdk/lib -ldevui -Wl,-rpath,'$ORIGIN/sdk/lib' -o programa
./programa
```

4. Digite o código em `app.thingface.com/parear`, com a sua conta aberta. O dispositivo aparece na lista, com o ícone do
   sistema dele.

O exemplo completo, com encerramento limpo, contêiner, serviço do systemd e serviço do Windows, está em
[Um programa como dispositivo](../examples/computador/README.md).

## Começar em Rust

A crate fica no repositório do SDK e compila o C junto com o programa:

```toml
[dependencies]
devui-pc = { git = "https://github.com/thingface-com/thingface-sdk", tag = "v1.31.0", features = ["vendored"] }
```

```rust
fn main() -> Result<(), devui::Error> {
    devui::on_event(Some(Box::new(|e| {
        if let devui::Event::PairCode { code, .. } = e {
            println!("pareie com {}-{}", &code[..4], &code[4..]);
        }
    })));
    devui::on_message(Some(Box::new(|m| {
        if m.is_request() {
            let _ = m.reply(m.data());
        }
    })));
    let mut cfg = devui::Config::new("/var/lib/meu-programa", env!("CARGO_PKG_VERSION"));
    cfg.project_key = Some("pk_...".into());
    devui::start(&cfg)?;
    match devui::pair_begin() {
        Ok(()) | Err(devui::Error::HasOwner) => {}
        Err(e) => return Err(e),
    }
    loop {
        std::thread::park();
    }
}
```

No código, a crate se chama `devui`, como a do ESP32. Com `vendored`, o OpenSSL é compilado com o programa (precisa de um
compilador C, `perl` e `make`). Sem `vendored`, a crate usa o OpenSSL 3 do sistema (`libssl-dev` no Debian e no Ubuntu). No
Windows, o mais simples é o OpenSSL do vcpkg, sem `vendored`:

```powershell
vcpkg install openssl:x64-windows-static
$env:OPENSSL_DIR = "C:\vcpkg\installed\x64-windows-static"
$env:OPENSSL_STATIC = "1"
$env:RUSTFLAGS = "-C target-feature=+crt-static"
cargo build --release
```

## A pasta de dados é o dispositivo

`data_dir` é obrigatória. Nela ficam a chave que identifica o dispositivo, o dono e o que o SDK precisa lembrar.

- **Perder a pasta é perder o dispositivo.** Sem ela, o programa vira um dispositivo novo, a ser pareado de novo. Num
  contêiner, ela precisa ser um volume.
- **Um programa por pasta.** O segundo a abri-la recebe `DEVUI_ERR_DATA_IN_USE`. Dois dispositivos na mesma máquina são dois
  programas, cada um com a sua pasta.
- **Nunca copie a pasta para outra máquina.** Dois programas com a mesma identidade tomam o lugar um do outro na nuvem
  (`DEVUI_EV_DUPLICATE`). Isso vale para imagem de contêiner e para clone de máquina virtual: gere a imagem sem a pasta.
- **A pasta é de um produto.** Aberta com outra `project_key`, o `devui_start` responde `DEVUI_ERR_OTHER_PRODUCT` e não muda
  nada. Para manter o dispositivo ao trocar a chave do produto, ligue `keep_on_product_change`.
- **Quem lê a chave.** No Linux, só o usuário que roda o programa, pela permissão do arquivo. No Windows, o arquivo é cifrado
  para o usuário (DPAPI): uma pasta criada por você não abre para a conta de um serviço, nem o contrário.

O `devui_factory_reset()` tira o dono e apaga os dados do SDK, mas mantém a identidade: o dispositivo volta para ser pareado
de novo. Chamado de dentro de um callback, ele grava o pedido, volta logo, e o reset acontece depois que o callback
termina; o `DEVUI_EV_UNPAIRED` avisa que acabou. Se o programa terminar antes, o `devui_start` seguinte faz o reset.

## Callbacks e threads

O SDK roda numa thread própria, e os callbacks rodam nela. Copie o que precisa e entregue ao seu programa: um callback que
demora segura a conexão inteira. As funções podem ser chamadas de qualquer thread e de dentro de um callback, mas não de um
tratador de sinal nem do filho de um `fork()`. Não chame o SDK com um mutex que o seu callback também pega: um esperaria pelo
outro para sempre.

O `devui_send` copia para uma fila e volta na hora. Com a fila cheia, responde `DEVUI_E_NO_MEM`: espere o
`DEVUI_EV_TX_READY` e mande de novo. Mande quando o valor mudar, e não a cada volta do laço: a fila cheia recusa também as
suas respostas, e a página recebe valores repetidos.

`DEVUI_OK` quer dizer que a mensagem entrou na fila, e não que chegou: a entrega é no máximo uma vez. Se a conexão cair, o que estava na
fila ou a caminho se perde, e o SDK não manda de novo. No `DEVUI_EV_ONLINE`, mande o estado atual.

## O que muda em relação a uma placa

| | Placa (ESP32) | Computador |
|---|---|---|
| Onde mora o dispositivo | flash (NVS) | pasta de dados (`data_dir`) |
| Erros | `ESP_ERR_*` e `DEVUI_ERR_*` | `DEVUI_E_*` e `DEVUI_ERR_*`, com os mesmos valores |
| `fw_version` | opcional | obrigatória: é a versão do seu programa |
| Maior mensagem enviada | o tamanho da fila | 16 KB (o que a nuvem recebe de uma vez) |
| Maior mensagem recebida | 4 KB | 64 KB |
| Página local | porta 80, até 4 abas | porta 8080, até 8 abas |
| Fila do banco que sobrevive a um reinício | até 2 KB | até 64 KB |
| Fuso (`DEVUI_EV_PREFS`) | o SDK ajusta o `TZ` | o SDK não toca no fuso do processo |
| Wi-Fi pelo celular, Improv, OTA | sim | não |
| [Canal direto](canal-direto.md) com a página, para vídeo e arquivos | não | sim |

O resto é igual: o [esquema](esquema.md), [banco de dados](banco-de-dados.md), [preferências da conta](preferencias.md),
[requisições pela nuvem](requisicoes-pela-nuvem.md), [arquivos](arquivos.md), eventos de negócio, chamada a outro
dispositivo, [níveis de confirmação](confirmacao.md) e o modo cofre.

**Com o esquema, peça o código de pareamento no programa,** com `devui_pair_begin()` depois do `casa_begin`, como no primeiro exemplo desta página. Só nas
placas ele sai sozinho.

**O programa não é atualizado pela nuvem.** Atualize-o como você já atualiza o resto da máquina: pacote, imagem de contêiner,
instalador.

## A interface

A interface é a mesma de uma placa: a publicada no produto, ou uma pasta `web/` embutida no programa. Para embutir,
`python tools/devui_pack.py web/ out/` gera o bundle e o manifesto. Ponha os dois na memória do programa e aponte
`cfg.bundle` e `cfg.manifest` para eles (em Rust, `include_bytes!`).

## A página local

Com `devui_local()`, chamada depois do `devui_start`, o programa também serve a interface embutida na rede local, em
`http://<a máquina>:8080/`, com a senha de `devui_local_secret()`. `local_port` e `local_address` mudam a porta e o endereço;
`"127.0.0.1"` deixa a página só na própria máquina. É HTTP sem cifra: nunca abra essa porta para a internet. As regras da
senha são as do [modo local](modo-local.md#a-senha-local).

## Rede e certificados

- O programa só faz conexões de saída, para `gw-v1.thingface.com`, porta 443, e reconecta sem intervenção quando a rede cai.
- Um proxy HTTP que a rede exija para sair não é atendido.
- O certificado da nuvem é sempre conferido, pelas raízes que vêm dentro da biblioteca. O envio de arquivos usa a confiança do
  sistema: num contêiner mínimo, instale o pacote `ca-certificates`.
- Uma máquina com o relógio atrasado (sem bateria, por exemplo) conecta mesmo assim.

## Sistemas

| Sistema | Pacote pronto | Precisa de |
|---|---|---|
| Linux x64 | sim | glibc 2.31 ou mais nova (Debian 11, Ubuntu 20.04) |
| Linux ARM64 | sim | glibc 2.31 ou mais nova (Raspberry Pi OS de 64 bits) |
| Windows x64 | sim | Windows 10 ou mais novo |
| Linux ARM de 32 bits (armv7) | não: compile do código, em C ou pela crate de Rust | OpenSSL 3 e, para o canal direto, um compilador de C++17 (Orange Pi One, Raspberry Pi OS de 32 bits) |

Em outro sistema, como o Alpine (musl), compile do código: `cmake -B build -DDEVUI_PC_SHARED=ON` na raiz do repositório, com o
OpenSSL 3 instalado, e depois `cmake --build build --target devui_shared`.

O OpenSSL vai dentro da biblioteca e não aparece para o programa, que pode usar outro. Uma correção de segurança dele chega
numa versão nova do SDK: acompanhe [O que mudou](changelog.md).

## Compatibilidade

A API do computador é estável desde a primeira versão. Ela só cresce: um programa compilado hoje roda com uma biblioteca mais
nova. `devui_version()` diz a versão da biblioteca em uso.

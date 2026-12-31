# Binding Rust (F1 T3.1)

O binding Rust interno do SDK (§6.2 do escopo, D2): o SDK continua sendo o C. O crate `devui` compila o componente
C (`ports/esp-idf/devui`) como componente extra do build do ESP-IDF do `esp-idf-sys` e embrulha as doze funções do
§6.3 numa camada segura fina (`src/lib.rs`): `Result` no lugar dos códigos, fatias e `&'static CStr` no lugar dos
ponteiros, closures no lugar dos callbacks C. O protocolo fica todo no C. O crate não é publicado; o crate público
vem depois da F2.

| Pasta | O que é |
|---|---|
| `devui/` | o crate: `src/sys.rs` (gerado), `src/lib.rs` (a camada segura), `build.rs` (a conferência da marca) |
| `gen/` | o gerador do `sys.rs`, que roda no PC (bindgen 0.71.1, o mesmo do `esp-idf-sys`) |
| `mark.rs` | a marca de versão, comum ao gerador e ao `build.rs` |
| `devui-build/` | gera o código do esquema e a página na compilação do programa (o `build.rs` dele) |
| `casa/` | o exemplo do esquema, inteiro, num computador; numa placa, é o `examples/casa-rust` |
| `thing-tests/` | os testes do módulo `thing` e do código gerado, no PC e sem OpenSSL |

Os exemplos no ESP-IDF: a casa do esquema, [`examples/casa-rust`](../../examples/casa-rust/README.md), por onde começar; e o
[`examples/rust`](../../examples/rust/README.md), que manda as próprias mensagens e tem o banco, os arquivos e a atualização remota.

## A marca de versão (a lição do "C velho", §17)

O `sys.rs` é gerado do `devui.h` e do `devui_version.h` e leva na primeira linha de código uma marca:

```
// devui-binding-mark: sdk=<a versão do devui_version.h> headers=<SHA-256 dos dois cabeçalhos>
```

Três conferências usam essa marca:

1. **No build, contra os cabeçalhos.** O `build.rs` do `devui` recalcula o SHA-256 dos dois cabeçalhos a cada build
   e para quando ele não bate com a marca. Mudar um byte do `devui.h` sem regenerar o `sys.rs` reprova o build, com o
   comando que conserta na mensagem. Sem a conferência, o Rust compilaria contra um layout que o C já não tem.
2. **No boot, contra a biblioteca C.** `devui::start` compara o `devui_version()` da biblioteca C ligada com a
   versão da marca e recusa subir quando elas diferem (`Error::VersionMismatch`). Isso pega o C velho: o `sys.rs` e
   o Rust novos ligados a um objeto C de antes.
3. **No servidor, contra o build.** O `HELLO` leva o `devui_version()` do C (o servidor loga `sdk=`) e, no exemplo,
   o `fw_version` com os 8 primeiros hex da marca (`fw=rust 0.1.0+xxxxxxxx`).

O C velho tem também uma causa que a conferência 2 não vê quando a versão não muda: o `esp-idf-sys` só refaz o build
do ESP-IDF quando muda um arquivo que ele rastreia (o `sdkconfig` e os cabeçalhos de bindings dele), nunca as fontes
de um componente extra. Um `devui_esp.c` editado ligaria o objeto antigo, como num produto anterior, que precisava da
`regen-tag` à mão. O exemplo resolve isso no `.cargo/config.toml`: as variáveis `ESP_IDF_GLOB_DEVUI_*` fazem o
`esp-idf-sys` rastrear todas as fontes do componente.

## Regenerar o `sys.rs`

Depois de qualquer mudança no `devui.h`, no PC ou na VM, com a libclang:

```
cargo run --manifest-path bindings/rust/gen/Cargo.toml            # escreve devui/src/sys.rs
cargo run --manifest-path bindings/rust/gen/Cargo.toml -- --check # sai com 1 se o sys.rs não for o que sairia agora
cargo test --manifest-path bindings/rust/gen/Cargo.toml           # SHA-256 (vetores FIPS) e a conferência da marca
```

Um aumento de versão não precisa da libclang: o `tools/bump_version.py` muda só o `devui_version.h` e reescreve as seis
linhas do `sys.rs` que dependem dele (a marca, as duas constantes dela e as três `DEVUI_VERSION_*`), as mesmas que o
gerador escreveria (conferido em 11/11 com o `--check` acima, na esp-clang 16.0.1, depois de um `minor`). Ele recusa
subir quando a marca já não batia com os cabeçalhos: aí o `sys.rs` está atrás por outra mudança, e só o gerador o
refaz.

Se a libclang não for achada sozinha, use `LIBCLANG_PATH` (no Ubuntu 24.04, `/usr/lib/llvm-18/lib`). No Windows, a
`libclang.dll` da esp-clang (`~/.espressif/tools/esp-clang/<versão>/esp-clang/bin`) vai no `LIBCLANG_PATH` e a mesma
pasta no `PATH`, porque ela carrega as DLLs vizinhas; a saída é a mesma da VM, byte a byte (conferido em 15/10 com a
esp-clang 16.0.1 contra o `sys.rs` gerado na VM). O gerador lê os
cabeçalhos como um alvo RISC-V ILP32 (`riscv32-unknown-none-elf`), o modelo de dados dos ESP32 Xtensa e RISC-V. O
`esp_err.h` e o `sdkconfig.h` vêm dos stubs de `tests/api`, com as opções desligadas, como num produto. Os testes de
layout que o bindgen escreve no `sys.rs` compilam no alvo de verdade: um layout diferente reprova o build do
firmware.

Os enums do C saem como constantes (`devui_event_type_t_DEVUI_EV_*`), nunca como enums do Rust. Assim, um valor
que um SDK mais novo acrescente nunca vira um enum inválido. A camada segura entrega esses valores como `Event::Other`
e `Status::Other`.

## Callbacks

Os callbacks rodam na task do SDK, como em C: curtos e sem bloquear. `on_message` e `on_event` recebem um
`Box<dyn Fn + Send + Sync>` e podem ser trocados a qualquer momento, de qualquer task. Desde 16/10 (item 12b) o
binding libera o callback trocado, com o que ele capturou (`src/retire.rs`): uma troca feita fora de um callback
libera, quando o `devui_on_*` do C volta, todo callback cuja troca já tinha voltado antes dela começar, porque o C
esperou que ele parasse de rodar (o contrato do `devui.h`); o que ela própria instala, ou o de uma troca ao mesmo
tempo, fica. Uma troca feita de dentro de um callback (de qualquer um dos dois) não libera nada, porque o C não espera
ali e o anterior pode estar rodando, nesta task ou em outra: ele espera a próxima troca de fora. O binding sabe que
task está dentro de um callback dele pelo `xTaskGetCurrentTaskHandle`. Os testes rodam no PC, com
`cargo test --manifest-path bindings/rust/gen/Cargo.toml`, contra um modelo do slot do C com threads de verdade
(`gen/src/retire_tests.rs`): troca de fora libera na hora; de dentro, nunca enquanto roda; a troca de fora espera a
chamada em curso; e um estresse de duas tasks chamando contra trocas de fora e de dentro, sem chamada de callback
liberado e sem sobra no fim. `Message` e `Event` valem só durante a chamada. Para responder depois,
`Message::request()` guarda sessão, id, flags e a conexão em que o pedido chegou, e `devui::reply` responde. O id do
pedido só vale naquela conexão: depois de uma queda (offline, ou já numa conexão nova) o `reply` devolve
`Error::StaleRequest` e não envia nada; descarte a resposta, porque a página já deu o pedido por perdido (OFFLINE).

## O OTA (`devui-ota`, 1.6.0)

A atualização remota de firmware (`devui_ota`, P87) é o crate `devui-ota`, ao lado deste, com o próprio `src/sys.rs`,
gerado pelo mesmo `gen` a partir do `devui_ota.h` e dos dois cabeçalhos do núcleo de onde ele tira os tipos, com a
marca sobre eles (`OTA_MARK_HEADERS` do `mark.rs`, conferida pelo `build.rs` do crate e pelo `check_version.py`). Ele
traz o componente `ports/esp-idf/devui_ota` como componente extra pelo próprio metadata. É um crate, e não uma feature
do `devui`, porque o `esp-idf-sys` lê os componentes extras sem olhar features: numa feature, o OTA entraria em todo app
Rust e quebraria o build de quem não tem a P-384 e o pacote de CAs (o S5 da OTA da P4, que ficou fora da 1.3.0 por
isso). O app depende do crate diretamente.

Os ganchos (`on_offer`, `on_ready`, `is_healthy`) são closures num `Hooks`, guardado para sempre quando o `begin` diz
`Ok` e descartado com `Err`. Eles rodam na task do SDK. O guia está em [`docs/ota.md`](../../docs/ota.md#rust-devui-ota).
A parte pura (`devui-ota/src/model.rs`) é testada no PC no mesmo `cargo test` (`gen/src/ota_tests.rs`): os valores
contra o texto dos cabeçalhos, a oferta lida dos campos do C (a versão pelo comprimento, nunca além de 32 bytes) e os
ganchos com os padrões do SDK quando o app não dá nenhum.

## O esquema (`devui::thing`)

Quem usa um esquema (`format` 2, estado e action nos dois sentidos) escreve o [`casa.json`](casa/casa.json) e mexe em
variáveis. Vale igual para o crate do ESP-IDF (`devui`) e para o de computador (`devui-pc`, que no programa também se chama
`devui`). Com o `casa.json` ao lado do `Cargo.toml` e um dos dois crates já nas dependências, são três passos:

```toml
# Cargo.toml
[build-dependencies]
devui-build = { path = "<sdk>/bindings/rust/devui-build" }
embuild = "0.33" # só no ESP-IDF
```

```rust
// build.rs, inteiro
fn main() {
    embuild::espidf::sysenv::output(); // só no ESP-IDF: a linha de todo programa dele, sem a qual ele não liga
    devui_build::schema("casa.json");
}
```

```rust
// src/main.rs, no ESP-IDF
use std::time::Duration;

devui::schema!(casa); // gerado de casa.json

struct Placa { /* a lâmpada, o relé do portão, o sensor... */ }

impl casa::Actions for Placa {
    // o front chamou
    fn portao_abrir(&mut self, _thing: &mut casa::Thing, p: casa::PortaoAbrir) -> casa::Answer {
        if !self.tem_energia() {
            return p.sem_energia(); // o motivo declarado no esquema
        }
        self.abrir_por_segundos(p.tempo);
        p.ok()
    }
}

fn main() -> devui::Result<()> {
    // antes: nvs_flash_init e o Wi-Fi, como em todo exemplo
    let mut placa = Placa::nova();
    let mut thing = casa::begin(c"pk_...")?; // a chave do produto; toma o lugar do devui::start
    loop {
        placa.lampada(thing.lampada.intensidade); // o front pode ter mudado
        thing.temperatura = placa.temperatura();
        thing.portao.aberto = placa.portao_esta_aberto();

        if placa.botao_apertado() {
            placa.abrir_por_segundos(5);
            thing.ui.portao.abrir(casa::PortaoAbrirParams { tempo: 5 }); // avisa as telas abertas
        }
        thing.loop_for(&mut placa, Duration::from_millis(50));
    }
}
```

`Placa` e as funções dela são da pessoa: dependem do que está ligado na placa. O programa inteiro, com o Wi-Fi, os pinos e a página,
é o [`examples/casa-rust`](../../examples/casa-rust/src/main.rs). No computador, o `begin` recebe a configuração, por causa da pasta de dados:
`casa::begin(devui::Config::new(pasta, versao))`, como em [`casa/`](casa/src/main.rs). Nos trechos abaixo, o que não está no
`casa.json` (`cartao.formatar`, `modo`, `rede`, `forno.falta`, `tempo`) é de outros esquemas.

- **As funções** são as do trait `casa::Actions`, uma para cada action. Falta uma, o compilador diz qual. Elas rodam dentro
  do `loop_for`, na thread do programa, e recebem o `self` do programa e o `thing`: não há trava, nem variável global.
  `set` (confere uma mudança antes de valer) e `changed` (o front mudou, e já vale) são opcionais. A action que a placa não
  atende devolve `casa::Answer::UNSUPPORTED`.
- **A resposta** sai do pedido: `p.ok()`, com os valores se a action devolve algum
  (`p.ok(casa::CartaoFormatarReturns { livre: 1200 })`), um motivo do esquema (`p.sem_energia()`) ou `p.later()`. Quem
  respondeu `later` termina depois, com `thing.done.portao.abrir.ok()` ou `.sem_energia()`. Quem pediu está em `p.from`,
  `p.role` e `p.who`.
- **Números, `bool` e `enum`** aceitam atribuição (`thing.modo = casa::Modo::Frio`). Texto, bytes, endereço e contagem têm
  `set`: `thing.rede.set(&ssid)`, que corta no máximo do esquema, e `thing.forno.falta.set(300)`, que começa a contar. Decimal
  sem valor é `f32::NAN` no estado (`f64::NAN` no `decimal32`), e `None` num parâmetro que o aceita.
- **Uma variável dentro do `set` de outra** precisa de uma cópia antes, senão o compilador recusa:
  `let s = thing.tempo; thing.forno.falta.set(s.into());`.
- **Um parâmetro ou retorno `optional`** é um `Option`. Texto é `&str`: vale durante a função; para guardar, copie.
- **A versão do firmware** de quem não dá outra é a do `Cargo.toml` do programa. Em C e C++, é a data da compilação.
- **Só há um `thing`:** o segundo `begin` devolve `Error::InvalidState`. Ele pode ir para outra thread, inteiro, e não pode ser
  usado por duas. Dê a ela uma pilha de 8 KB (`std::thread::Builder::new().stack_size(8192)`): num programa de prova com 18 actions, o laço
  usou até 3,1 KB e o `begin`, até 4,4 KB, e a pilha de fábrica de uma thread no ESP-IDF é de 3 KB.
- **Um `panic` dentro de uma função** encerra o programa: ele não atravessa o C.
- **Não há `unsafe` no código da pessoa.** O gerado tem: um programa com `#![forbid(unsafe_code)]` usa `deny` no lugar.
- **Precisa do Python 3.8 ou mais novo** na máquina que compila, sem nenhum pacote. A variável `PYTHON` diz qual, se não for o do
  `PATH`.
- **O `name` do esquema** é o nome do módulo no programa, e por isso não pode ser palavra reservada do Rust.
- **Sem o cargo no meio,** `devui schema gen casa.json --rust casa.rs` grava o mesmo arquivo, e com `--check` diz se ele está em dia.

### A página e o `casa.js`

A página importa o `casa.js`, gerado do mesmo `casa.json`. Com a página numa pasta `web/`, uma linha a mais no `build.rs` o gera, com os tipos dele
(`casa.d.ts`), e empacota a pasta para ir no firmware:

```rust
devui_build::page("casa.json", "web"); // grava web/casa.js e web/casa.d.ts: ponha os dois no .gitignore
```

```rust
static PAGINA: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/bundle/bundle.dvu"));
static MANIFESTO: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/bundle/bundle.manifest.json"));

let mut thing = casa::begin(devui::Config {
    bundle: Some((PAGINA, MANIFESTO)),
    project_key: Some(c"pk_..."), // sem produto, tire esta linha
    ..Default::default()
})?;
```

Um arquivo da pasta que tenha o nome de um gerado e não seja do SDK para a compilação, em vez de ser apagado. Quem publica a página só pelo portal não
precisa desta linha: gera o `casa.js` com `devui schema gen casa.json --js web/casa.js --ts web/casa.d.ts`.

### As listas

A lista com `size` é um array do Rust, e a com `max` é uma `devui::thing::List`, que cresce até ele. O tipo do item leva o nome da
lista: `casa::LampadasItem`, `casa::AlarmesItem`, e numa action, `casa::AlarmeOrdenarIdsItem`.

```rust
thing.lampadas[56].intensidade = 125;                       // size: 64
for l in &mut thing.lampadas {
    l.intensidade = 0;
}

if let Some(a) = thing.alarmes.add() {                      // max: 8; um novo no fim, ou None com a lista cheia
    a.id = 7;
    a.nome.set("Acordar");
    a.volume.set(30);                                       // um campo `optional`: set(None) o deixa sem valor
}
thing.alarmes.push(casa::AlarmesItem { id: 8, nome: "Almoço".into(), ..Default::default() });
if let Some(a) = thing.alarmes.find_mut(7) {                // pelo campo `id` do item; `find`, só para ler
    a.volume.set(50);
}
thing.alarmes.remove(7);                                    // false se não havia
thing.alarmes.remove_at(0);                                 // pela posição
```

- **As duas são fatias:** `len()`, `iter()`, `iter_mut()`, `[i]`, `first()`. A `List` tem ainda `is_full()` e `clear()`. Uma posição que não
  existe é um `panic`, como em todo o Rust: a que vem de fora se lê com `get(i)`.
- **`find` e `remove` pedem um campo `id`** no item, do tipo dele: `find(7)`, `find("sala")`. Sem ele, o compilador diz o que usar.
- **Num parâmetro, a lista é uma fatia dos itens** (`p.ids`, `&[casa::AlarmeOrdenarIdsItem]`), que vale durante a função; a `optional` é um `Option` dela.
- **Num retorno ou num aviso às telas,** é uma fatia também, de onde ela estiver:
  `p.ok(casa::AlarmeListarReturns { itens: &itens })`. O que passa do `max` ou do `size` é cortado; o que falta para o `size` vai sem valor.
  Para montar uma sem alocar: `let mut itens = devui::thing::List::<casa::AlarmeListarItensItem, 12>::EMPTY;`.
- **Um pedido ou uma resposta com mais de 512 B** ocupa a memória livre só enquanto a função roda, e não a pilha. Sem memória, quem pediu
  recebe "ocupado", e a função não roda.

O `casa.rs` sai do `tools/devui_contract_rust.py`, com as mesmas conferências da CLI, também a de versão já publicada. O
módulo é um só para os dois crates (`devui/src/thing/`), e o `sys.rs` dele tem marca própria, só dos cabeçalhos do núcleo
(`devui_thing.h`, `devui_schema.h` e `devui_contract.h`): um aumento de versão não o toca, e uma mudança neles pede o gerador.

```
cargo test --manifest-path bindings/rust/thing-tests/Cargo.toml   # sobre o motor de verdade: tipos, listas, pedidos, respostas e as tabelas contra as do casa.h
python bindings/rust/thing-tests/test_generator.py                # o gerador
cargo build --manifest-path bindings/rust/casa/Cargo.toml --features vendored
python bindings/rust/casa/test_casa.py bindings/rust/casa/target/debug/casa   # a casa contra a nuvem dos testes
```

O `ctest` do SDK roda os três e os testes de `gen/` (`rust_schema`, `rust_thing`, `rust_gen` e `rust_casa`, por
`tests/test_rust.py`). Sem o cargo, ou sem as dependências e sem rede, os três do cargo são pulados, e o teste diz por quê.

No Windows, em vez de `--features vendored`, que pede perl e make, aponte `OPENSSL_DIR` para um OpenSSL já compilado, como o do vcpkg.

## O banco de dados (`devui::db`, 1.5.0)

O banco simples da conta dona (P82, `devui_db_*`) é o módulo `db`: `insert`, `update`, `delete`, `find`, `aggregate`,
`request` (o genérico, caminho do `update_where` e do `delete_where`) e `queue`. O escopo (`Scope`), a operação (`Op`),
o resultado (`Status`, os 8 valores do `DB_RESULT` e o `Error` do desconhecido, mais `Other` para um valor futuro) e a
fila (`Queue`) são enums; a resposta vem em `DbResult::text()`/`answer()`, com o `retry_after_ms`, e o
`DEVUI_ERR_DB_LIMIT` vira `Error::DbLimit`.

Cada pedido leva uma closure `FnOnce` (ou `None`), entregue ao C como o contexto do pedido. Ela roda **na task do SDK**,
uma vez: seja curta, copie o status e a resposta e passe a uma task do app, como faz o `examples/rust/src/banco.rs`.
Com `Err`, a closure é descartada na hora e nunca chamada. A única que nunca vem é a de uma inserção que ainda estava na
fila quando o `devui::stop` ou o `factory_reset` rodou, como em C; essa closure fica sem liberar.

Desde a 1.6.0, a trava da API v1 (`tools/api_snapshot.py`) fotografa também o `db.rs` e o `db/model.rs`, com os nomes
sob `db::`, e o crate `devui-ota` numa foto própria (`api/devui-ota-rust-v1.txt`).

A parte pura do módulo (`devui/src/db/model.rs`) não tem C nem sistema, e os testes dela rodam no PC, no mesmo
`cargo test --manifest-path bindings/rust/gen/Cargo.toml` (`gen/src/db_tests.rs`): os valores contra o texto do
`devui.h`, a resposta pelo comprimento (o C não termina com NUL) e a ida e volta da closure contra um modelo do C que
guarda o contexto e chama de outra thread (uma vez, liberada depois; recusada, liberada sem chamar). No alvo, o
`db.rs` confere os mesmos valores contra o `sys.rs` gerado, em tempo de compilação.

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

O exemplo que usa o binding é o [`examples/rust`](../../examples/rust/README.md).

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

//! The simple database from Rust (P82; `devui::db`, SDK 1.5.0): at the first connection of a boot, an insert, a find
//! and an update of one record, in the table of the local setting `DEVUI_DB_TABLE` (off without it). The table is
//! declared in the account or in the product, never in the firmware (`examples/banco`): here, a number `valor` and a
//! text `maquina`, with `"device": {"device": ["read", "insert", "update"], "account": []}`.
//!
//! The pattern a product follows: the request's closure runs in the SDK's task, so it only copies the status and the
//! answer and hands them to this thread (`try_send`, never blocking); this thread waits for each answer and decides
//! the next step. Nothing here blocks the SDK.

use std::sync::mpsc::{sync_channel, Receiver, SyncSender, TrySendError};
use std::sync::OnceLock;
use std::time::Duration;

use devui::db::{self, DbResult, Scope, Status};
use log::{info, warn};

/// What the SDK's task hands to this thread.
enum Item {
    Online,
    Answer { status: Status, text: String, retry_after_ms: u32 },
}

static TX: OnceLock<SyncSender<Item>> = OnceLock::new();

/// The answer of a request takes up to 10 s (then the SDK says `indisponivel` itself): a little more here.
const ANSWER_WAIT: Duration = Duration::from_secs(12);
/// What the example writes in `maquina`: its own records, apart from others in the same table.
const MACHINE: &str = "exemplo-rust";

/// The thread, before the SDK starts; nothing when the table is not set.
pub fn start(table: Option<&'static str>) {
    let Some(table) = table else { return };
    let (tx, rx) = sync_channel(4);
    TX.set(tx).ok();
    std::thread::Builder::new()
        .name("banco".into())
        .stack_size(8192)
        .spawn(move || run(table, rx))
        .expect("the database's task");
}

/// From the event callback (the SDK's task): never blocks.
pub fn online() {
    post(Item::Online);
}

fn post(it: Item) {
    if let Some(tx) = TX.get() {
        if let Err(TrySendError::Full(_)) = tx.try_send(it) {
            warn!("banco: fila cheia, item descartado");
        }
    }
}

/// The closure of a request: in the SDK's task, short. It copies and hands over; the thread decides.
fn to_thread() -> Option<Box<db::DbFn>> {
    Some(Box::new(|r: &DbResult<'_>| {
        post(Item::Answer {
            status: r.status,
            text: r.text().unwrap_or("").to_string(),
            retry_after_ms: r.retry_after_ms,
        })
    }))
}

/// Waits for the answer of the request just taken; the Online of a reconnection in between is dropped (the first one
/// of the boot already ran).
fn answer(rx: &Receiver<Item>, what: &str) -> Option<(Status, String)> {
    loop {
        match rx.recv_timeout(ANSWER_WAIT) {
            Ok(Item::Answer { status, text, retry_after_ms }) => {
                info!("banco: {what}: {status:?} {text} (retry_after_ms {retry_after_ms})");
                return Some((status, text));
            }
            Ok(Item::Online) => continue,
            Err(e) => {
                warn!("banco: {what}: sem resposta ({e:?})");
                return None;
            }
        }
    }
}

/// The value of `"id":"..."` in an insert's answer (`{"id":"<24 hex>","ts":"<ISO>"}`), with no JSON parser.
fn id_of(answer: &str) -> Option<&str> {
    let rest = &answer[answer.find("\"id\":\"")? + 6..];
    Some(&rest[..rest.find('"')?])
}

fn run(table: &'static str, rx: Receiver<Item>) {
    // the first connection of the boot; the next ones are dropped in `answer`
    while !matches!(rx.recv(), Ok(Item::Online)) {}
    info!("banco: tabela {table}: insert, find e update de um registro");

    let record = format!("{{\"valor\":550,\"maquina\":\"{MACHINE}\"}}");
    if let Err(e) = db::insert(Scope::Device, table, &record, to_thread()) {
        return warn!("banco: insert recusado na hora: {e:?}");
    }
    let Some((Status::Ok, text)) = answer(&rx, "insert") else { return };
    let Some(id) = id_of(&text).map(str::to_string) else { return warn!("banco: insert sem id: {text}") };

    let query = format!("{{\"filter\":{{\"maquina\":\"{MACHINE}\"}},\"limit\":5}}");
    if let Err(e) = db::find(Scope::Device, table, Some(&query), to_thread()) {
        return warn!("banco: find recusado na hora: {e:?}");
    }
    answer(&rx, "find");

    if let Err(e) = db::update(Scope::Device, table, &id, "{\"valor\":600}", to_thread()) {
        return warn!("banco: update recusado na hora: {e:?}");
    }
    if let Some((Status::Ok, _)) = answer(&rx, "update") {
        info!("banco: registro {id} gravado, lido e mudado para valor 600");
    }
}

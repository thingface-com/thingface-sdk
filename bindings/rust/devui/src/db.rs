//! The simple database of the owner account (P82, spec §13k; `devui_db_*` of `devui.h`, whose comments are the
//! contract): the device reads, writes and sums records of the tables its owner, or its product, declared, through its
//! own connection, with no HTTP and no key in the firmware. The records stay in the cloud in plain text, out of the
//! vault's end-to-end encryption (decision 6 of P82), and the device keeps no copy.
//!
//! As the rest of the binding: [`Result`] instead of the codes, `&str` instead of the C strings, and a closure instead
//! of the C callback. Each request takes a `FnOnce` ([`DbFn`]) or `None`:
//!
//! - **It runs in the SDK's task**, once, with what came ([`DbResult`], valid during the call only). Keep it short and
//!   never block there: copy the status and the answer and hand them to a task of the app (a channel's `try_send`), as
//!   `examples/rust/src/banco.rs` does. The SDK's other callbacks and its connection wait while it runs.
//! - With `Err`, the closure is dropped at once and never called. With `Ok`, it is called once, later: with the answer,
//!   or with [`Status::Unavailable`] when the connection drops or no answer comes in 10 s (the request MAY have been
//!   done), or with [`Status::Forbidden`] for a queued insert of an owner that left.
//! - The one exception: a queued insert ([`queue`]) still waiting when [`crate::stop`] or [`crate::factory_reset`]
//!   runs gets no call (as in C), and its closure is never freed: small, and once per stop, but capture little there.
//!
//! The tables are declared in the portal or with `devui tables push`, never in the firmware (`examples/banco`). A
//! request with no cloud (offline, connecting) is [`Error::InvalidState`] at once, unless it is an insert with the
//! [`queue`] on. At most 4 requests wait for their answer: the fifth is [`Error::DbLimit`], with nothing sent.

use alloc::boxed::Box;
use alloc::ffi::CString;
use core::ffi::{c_char, c_void};

use crate::{check, sys, Error, Result};

mod model;

pub use model::{DbFn, DbResult, Op, Queue, Scope, Status, QUEUE_FLASH_MAX};

// The values of the model are devui.h's, fixed: checked here against the generated sys, where the binding compiles
// (the target); the host tests check them against devui.h's text.
const _: () = {
    assert!(Scope::Device.raw() as u32 == sys::DEVUI_DB_DEVICE);
    assert!(Scope::Account.raw() as u32 == sys::DEVUI_DB_ACCOUNT);
    assert!(matches!(Status::from_raw(sys::DEVUI_DB_OK as u8), Status::Ok));
    assert!(matches!(Status::from_raw(sys::DEVUI_DB_INVALID as u8), Status::Invalid));
    assert!(matches!(Status::from_raw(sys::DEVUI_DB_FORBIDDEN as u8), Status::Forbidden));
    assert!(matches!(Status::from_raw(sys::DEVUI_DB_NOT_FOUND as u8), Status::NotFound));
    assert!(matches!(Status::from_raw(sys::DEVUI_DB_QUOTA as u8), Status::Quota));
    assert!(matches!(Status::from_raw(sys::DEVUI_DB_LIMIT as u8), Status::Limit));
    assert!(matches!(Status::from_raw(sys::DEVUI_DB_UNAVAILABLE as u8), Status::Unavailable));
    assert!(matches!(Status::from_raw(sys::DEVUI_DB_TOO_LARGE as u8), Status::TooLarge));
    assert!(matches!(Status::from_raw(sys::DEVUI_DB_ERROR as u8), Status::Error));
    assert!(Queue::Off.raw().0 as u32 == sys::DEVUI_DB_QUEUE_OFF);
    assert!(Queue::Ram { max_records: 1, max_bytes: 64 }.raw().0 as u32 == sys::DEVUI_DB_QUEUE_RAM);
    assert!(Queue::Flash { max_records: 1, max_bytes: 64 }.raw().0 as u32 == sys::DEVUI_DB_QUEUE_FLASH);
    assert!(QUEUE_FLASH_MAX as u32 == sys::DEVUI_DB_QUEUE_FLASH_MAX);
};

type CCb = unsafe extern "C" fn(r: *const sys::devui_db_result_t, ctx: *mut c_void);

unsafe extern "C" fn db_trampoline(r: *const sys::devui_db_result_t, ctx: *mut c_void) {
    let raw = if r.is_null() {
        None
    } else {
        // SAFETY: r and its answer are valid during the call (devui.h)
        let r = unsafe { &*r };
        Some(model::Raw {
            status: r.status,
            result: r.result,
            // SAFETY: answer is NULL or len bytes, valid during the call
            answer: unsafe { model::answer_slice(r.answer.cast::<u8>(), r.len) },
            retry_after_ms: r.retry_after_ms,
            error_code: r.error_code,
            queued: r.queued,
        })
    };
    // SAFETY: ctx is NULL or a context of model::submit the C took, which it hands back once, here
    unsafe { model::fire(ctx, raw) };
}

fn cstr(s: &str) -> Result<CString> {
    CString::new(s).map_err(|_| Error::InvalidArg)
}

fn opt_cstr(s: Option<&str>) -> Result<Option<CString>> {
    s.map(cstr).transpose()
}

fn ptr(s: &Option<CString>) -> *const c_char {
    s.as_ref().map_or(core::ptr::null(), |c| c.as_ptr())
}

/// The C's call with the closure as its context; the C copies the strings before it returns.
fn run(cb: Option<Box<DbFn>>, c: impl FnOnce(Option<CCb>, *mut c_void) -> sys::devui_err_t) -> Result<()> {
    const OK: i32 = esp_idf_sys::ESP_OK as i32;
    check(model::submit(cb, OK, |has, ctx| c(if has { Some(db_trampoline as CCb) } else { None }, ctx)))
}

/// Any request (`devui_db_request`): `op` on `table` (`[a-z][a-z0-9_]{0,31}`), with the members of `query`, one JSON
/// object (`{"filter":{"maquina":"m3"},"set":{"pago":true}}` for [`Op::UpdateWhere`]) or `None`. The SDK writes `op`,
/// `table` and `scope`, and refuses a query that names, at its first level, op, table, scope, id, record, set (for the
/// thin ones) or op_id. The way to [`Op::UpdateWhere`] and [`Op::DeleteWhere`].
///
/// [`Error::InvalidArg`] a name, or a JSON object, the SDK refuses (a NUL in a string too); [`Error::InvalidSize`] the
/// request above 4,083 B of JSON (4,055 B for a queued insert); [`Error::InvalidState`] stopped or offline (with the
/// queue off, or for anything but an insert); [`Error::DbLimit`] 4 requests wait for their answer;
/// [`Error::NoMem`] the SDK's send queue is full (wait for [`crate::Event::TxReady`]), or the insert queue is;
/// [`Error::Fail`] [`Queue::Flash`]: the NVS did not keep a queued insert; [`Error::Timeout`].
pub fn request(scope: Scope, op: Op, table: &str, query: Option<&str>, cb: Option<Box<DbFn>>) -> Result<()> {
    let t = cstr(table)?;
    let q = opt_cstr(query)?;
    // SAFETY: the C copies the strings before it returns; the context comes back once, to db_trampoline, when it says OK
    run(cb, |f, ctx| unsafe { sys::devui_db_request(scope.raw(), op.name().as_ptr(), t.as_ptr(), ptr(&q), f, ctx) })
}

/// An insert of `record`, a flat JSON object (`{"valor":550,"maquina":"m3"}`); the answer `{"id":"<24 hex>","ts":"<ISO>"}`.
/// With the [`queue`] on, it always goes through it (with no cloud too), in order. The errors of [`request`].
pub fn insert(scope: Scope, table: &str, record: &str, cb: Option<Box<DbFn>>) -> Result<()> {
    let (t, r) = (cstr(table)?, cstr(record)?);
    // SAFETY: as request
    run(cb, |f, ctx| unsafe { sys::devui_db_insert(scope.raw(), t.as_ptr(), r.as_ptr(), f, ctx) })
}

/// The fields of `set` (a JSON object; `null` removes a field) in the record `id` (24 hex digits); the answer
/// `{"ok":true}`. The errors of [`request`].
pub fn update(scope: Scope, table: &str, id: &str, set: &str, cb: Option<Box<DbFn>>) -> Result<()> {
    let (t, i, s) = (cstr(table)?, cstr(id)?, cstr(set)?);
    // SAFETY: as request
    run(cb, |f, ctx| unsafe { sys::devui_db_update(scope.raw(), t.as_ptr(), i.as_ptr(), s.as_ptr(), f, ctx) })
}

/// Removes the record `id`; the answer `{"ok":true}`. The errors of [`request`].
pub fn delete(scope: Scope, table: &str, id: &str, cb: Option<Box<DbFn>>) -> Result<()> {
    let (t, i) = (cstr(table)?, cstr(id)?);
    // SAFETY: as request
    run(cb, |f, ctx| unsafe { sys::devui_db_delete(scope.raw(), t.as_ptr(), i.as_ptr(), f, ctx) })
}

/// Records by the members of `query` (filter, sort, limit 1 to 100, cursor; `None`: the first 50 by ts); the answer
/// `{"records":[{"id","ts",...}],"cursor":"<the next page's>"|null}`. The errors of [`request`].
pub fn find(scope: Scope, table: &str, query: Option<&str>, cb: Option<Box<DbFn>>) -> Result<()> {
    let (t, q) = (cstr(table)?, opt_cstr(query)?);
    // SAFETY: as request
    run(cb, |f, ctx| unsafe { sys::devui_db_find(scope.raw(), t.as_ptr(), ptr(&q), f, ctx) })
}

/// Sums, averages, minimums, maximums and counts by the members of `query` (filter, group_by: a field, day, week or
/// month; tz, the IANA zone of the days, UTC by default; calc, up to 8); the answer
/// `{"groups":[{"key":...,"<name>":<number>}]}`. The errors of [`request`].
pub fn aggregate(scope: Scope, table: &str, query: Option<&str>, cb: Option<Box<DbFn>>) -> Result<()> {
    let (t, q) = (cstr(table)?, opt_cstr(query)?);
    // SAFETY: as request
    run(cb, |f, ctx| unsafe { sys::devui_db_aggregate(scope.raw(), t.as_ptr(), ptr(&q), f, ctx) })
}

/// The queue of inserts with no cloud (`devui_db_queue`; decision 5 of P82; off by default). With it on, every
/// [`insert`] goes through it, cloud or not: it waits with an op_id drawn on the board and goes in order, one at a
/// time, when the connection is up; after `limite` or `indisponivel` it goes again with the same op_id, which the cloud
/// takes once in 24 h: a resend never writes the record twice. Its closure comes once, with the answer that ended it.
/// With [`Queue::Flash`], the records a restart left in the NVS come back (with no closure: theirs was of the last
/// boot). A new owner, or the limbo, empties it ([`Status::Forbidden`] to each closure). Called again, the queue goes off
/// first. Call it after [`crate::start`].
///
/// [`Error::InvalidArg`] `max_records` 0, `max_bytes` below 64, or above [`QUEUE_FLASH_MAX`] with [`Queue::Flash`];
/// [`Error::InvalidSize`] the NVS's copy does not fit `max_bytes`; [`Error::NoMem`] no heap for it;
/// [`Error::InvalidState`] stopped, or from a closure of the queue going off; [`Error::NotSupported`] [`Queue::Flash`]
/// on a chip with no NVS for it; [`Error::Timeout`].
pub fn queue(q: Queue) -> Result<()> {
    let (w, n, b) = q.raw();
    check(unsafe { sys::devui_db_queue(w, n, b) })
}

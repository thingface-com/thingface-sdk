//! The part of [`crate::db`] with no C and no OS in it (P82 in the binding): the values of `devui.h`, the result as
//! the closure sees it, and the closure's trip through the C's context. The host tests of `bindings/rust/gen`
//! (`db_tests.rs`) run this file against the header's text and against a model of the C that keeps a context and
//! calls it back later, from another thread.
//!
//! The values below are the header's (`DEVUI_DB_*`), fixed: a later SDK only adds. `db.rs` checks them against the
//! generated `sys` where the binding compiles (the target), and the host tests against `devui.h` itself.

use alloc::boxed::Box;
use core::ffi::{c_void, CStr};

/// Whose records a request reads or writes (`DEVUI_DB_DEVICE`, `DEVUI_DB_ACCOUNT`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Scope {
    /// This device's own records (`DEVUI_DB_DEVICE`, 0): a device never sees another's.
    Device,
    /// The owner account's, with no device (`DEVUI_DB_ACCOUNT`, 1): only what the table lets devices do (read, by
    /// default).
    Account,
}

impl Scope {
    /// The value of `devui.h`.
    pub const fn raw(self) -> u8 {
        match self {
            Scope::Device => 0,
            Scope::Account => 1,
        }
    }
}

/// The operation of a [`crate::db::request`] (spec §13k.4): the names the cloud knows. The thin functions
/// ([`crate::db::insert`], [`crate::db::update`], [`crate::db::delete`], [`crate::db::find`],
/// [`crate::db::aggregate`]) are these five with their members written by the SDK; `request` is the way to
/// [`Op::UpdateWhere`] and [`Op::DeleteWhere`], whose filter goes in the query.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Op {
    Insert,
    Update,
    /// The fields of `set` in every record the `filter` takes.
    UpdateWhere,
    Delete,
    /// Every record the `filter` takes.
    DeleteWhere,
    Find,
    Aggregate,
}

impl Op {
    /// The name the request carries (`"op"`).
    pub const fn name(self) -> &'static CStr {
        match self {
            Op::Insert => c"insert",
            Op::Update => c"update",
            Op::UpdateWhere => c"update_where",
            Op::Delete => c"delete",
            Op::DeleteWhere => c"delete_where",
            Op::Find => c"find",
            Op::Aggregate => c"aggregate",
        }
    }
}

/// What a request gave (`devui_db_result_t.status`): the cloud's answer, with the names of the API's errors (§13k.2),
/// or the SDK's own.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Status {
    /// Done: [`DbResult::answer`] has the JSON (`{"id","ts"}` of an insert, `{"records","cursor"}` of a find...).
    Ok,
    /// `invalido`: not the language of §13k.4, or a field off the table's schema; the answer says which.
    Invalid,
    /// `proibido`: no owner, or the table does not let devices do it.
    Forbidden,
    /// `nao_existe`: no such table, or no such record.
    NotFound,
    /// `cota`: the plan's records, or its writes of the month.
    Quota,
    /// `limite`: 60 writes a minute per device, or 4 requests at once ([`DbResult::retry_after_ms`]).
    Limit,
    /// `indisponivel`: the service is out ([`DbResult::retry_after_ms`] when known), no answer came in 10 s, or the
    /// connection dropped first: it MAY have been done (an insert of the queue goes again by itself and never lands
    /// twice).
    Unavailable,
    /// `grande_demais`: a record above 2 KB or 32 fields, or an answer above what the device takes (ask fewer records
    /// per page).
    TooLarge,
    /// An answer this version does not know ([`DbResult::result`] has it), or the cloud refused the frame
    /// ([`DbResult::error_code`]); `DEVUI_DB_ERROR`.
    Error,
    /// A value a later SDK may add.
    Other(u8),
}

impl Status {
    /// From the value of `devui.h`.
    pub const fn from_raw(s: u8) -> Status {
        match s {
            0 => Status::Ok,
            1 => Status::Invalid,
            2 => Status::Forbidden,
            3 => Status::NotFound,
            4 => Status::Quota,
            5 => Status::Limit,
            6 => Status::Unavailable,
            7 => Status::TooLarge,
            0xFF => Status::Error,
            o => Status::Other(o),
        }
    }
}

/// Where the inserts with no cloud wait ([`crate::db::queue`]; decision 5 of P82).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Queue {
    /// No queue (the default): with no cloud, every request is an error at once. Turning it off ends the records
    /// waiting with [`Status::Unavailable`] (their callbacks, in order) and empties the NVS's copy.
    Off,
    /// In the RAM, lost on a restart: up to `max_records` records in `max_bytes` of the heap (each takes its JSON and
    /// under 40 B).
    Ram { max_records: u16, max_bytes: usize },
    /// In the RAM and in the NVS, rewritten at each change: they survive a restart. `max_bytes` up to
    /// [`QUEUE_FLASH_MAX`].
    Flash { max_records: u16, max_bytes: usize },
}

impl Queue {
    /// The arguments of `devui_db_queue`: where (`DEVUI_DB_QUEUE_*`), max_records, max_bytes.
    pub const fn raw(self) -> (u8, u16, usize) {
        match self {
            Queue::Off => (0, 0, 0),
            Queue::Ram { max_records, max_bytes } => (1, max_records, max_bytes),
            Queue::Flash { max_records, max_bytes } => (2, max_records, max_bytes),
        }
    }
}

/// The largest `max_bytes` of [`Queue::Flash`] (`DEVUI_DB_QUEUE_FLASH_MAX`): the queue shares the SDK's NVS.
pub const QUEUE_FLASH_MAX: usize = 2048;

/// What a request gave, during its callback only (as in C): copy what is needed.
#[derive(Debug, Clone, Copy)]
pub struct DbResult<'a> {
    pub status: Status,
    /// The cloud's answer as it came; 0 when the SDK says [`Status::Unavailable`] itself.
    pub result: u8,
    answer: Option<&'a [u8]>,
    /// [`Status::Limit`], [`Status::Unavailable`]: the wait the cloud asks for (0: none said).
    pub retry_after_ms: u32,
    /// [`Status::Error`]: the code of the cloud's ERROR (0 when it was an unknown answer).
    pub error_code: u16,
    /// An insert that went through the queue.
    pub queued: bool,
}

impl<'a> DbResult<'a> {
    /// The answer's JSON as bytes (the C's are not NUL-terminated: exactly its `len`); `None` when none came.
    pub fn answer(&self) -> Option<&'a [u8]> {
        self.answer
    }
    /// The answer as text, when one came and it is valid UTF-8 (the cloud sends JSON).
    pub fn text(&self) -> Option<&'a str> {
        self.answer.and_then(|a| core::str::from_utf8(a).ok())
    }
    /// [`Status::Ok`].
    pub fn is_ok(&self) -> bool {
        self.status == Status::Ok
    }
}

/// The fields of a `devui_db_result_t`, the answer already a slice ([`answer_slice`]): what `db.rs` reads from the
/// C's struct.
#[derive(Debug, Clone, Copy)]
pub(crate) struct Raw<'a> {
    pub status: u8,
    pub result: u8,
    pub answer: Option<&'a [u8]>,
    pub retry_after_ms: u32,
    pub error_code: u16,
    pub queued: bool,
}

impl<'a> Raw<'a> {
    pub(crate) fn result(self) -> DbResult<'a> {
        DbResult {
            status: Status::from_raw(self.status),
            result: self.result,
            answer: self.answer,
            retry_after_ms: self.retry_after_ms,
            error_code: self.error_code,
            queued: self.queued,
        }
    }
}

/// The answer of the C (`answer`, `len`): `None` for NULL, else exactly `len` bytes (it has no NUL at the end).
///
/// # Safety
/// `p`, when not NULL, points to `len` bytes valid for `'a`.
pub(crate) unsafe fn answer_slice<'a>(p: *const u8, len: usize) -> Option<&'a [u8]> {
    if p.is_null() {
        return None;
    }
    if len == 0 {
        return Some(&[]);
    }
    // SAFETY: the caller's
    Some(unsafe { core::slice::from_raw_parts(p, len) })
}

/// The callback of a request: once, in the SDK's task. Keep it short and never block there (the SDK's other
/// callbacks wait for it): copy what is needed and hand it to a task of the app.
pub type DbFn = dyn FnOnce(&DbResult<'_>) + Send + 'static;

/// Hands `cb` to the C's call `c` as its context (NULL for no callback), and takes it back when the C refused it
/// (`c` gave other than `ok`): then the C never calls with it, and it is dropped here, never called. `c` gets whether
/// there is a callback and the context, and gives the C's code, returned as it is.
pub(crate) fn submit(cb: Option<Box<DbFn>>, ok: i32, c: impl FnOnce(bool, *mut c_void) -> i32) -> i32 {
    let has = cb.is_some();
    let ctx = match cb {
        Some(f) => Box::into_raw(Box::new(f)).cast::<c_void>(),
        None => core::ptr::null_mut(),
    };
    let rc = c(has, ctx);
    if rc != ok && !ctx.is_null() {
        // SAFETY: a context of this function, which the C refused and so never hands back
        drop(unsafe { Box::from_raw(ctx.cast::<Box<DbFn>>()) });
    }
    rc
}

/// The C's call back with a context of [`submit`]: the closure, once, with what came; with no result (a NULL `r` in
/// C), it is dropped without a call. A NULL context (no callback, or a record of the queue kept by an earlier boot)
/// does nothing.
///
/// # Safety
/// `ctx` is NULL or a context of [`submit`] that the C took, handed back here once.
pub(crate) unsafe fn fire(ctx: *mut c_void, r: Option<Raw<'_>>) {
    if ctx.is_null() {
        return;
    }
    // SAFETY: the caller's: a Box of submit, here once
    let f = unsafe { Box::from_raw(ctx.cast::<Box<DbFn>>()) };
    if let Some(r) = r {
        f(&r.result());
    }
}

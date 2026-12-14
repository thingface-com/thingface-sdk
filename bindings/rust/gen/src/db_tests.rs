//! Host tests of `devui/src/db/model.rs` (the database in the binding, 1.5.0): the values against the text of
//! `devui.h`, the answer taken by its length, and the closure's trip through the C's context, against a model of the C
//! that keeps the contexts it took and calls them back later, from another thread, as the SDK's task does.

use std::ffi::c_void;
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};

use crate::db_model::{self as m, DbResult, Op, Queue, Scope, Status};

const OK: i32 = 0; // ESP_OK
const INVALID_ARG: i32 = 0x102; // ESP_ERR_INVALID_ARG

/// The value of `#define <name> <n>u` in devui.h.
fn header_value(name: &str) -> u32 {
    let h = std::fs::read_to_string(crate::sdk_root().join("ports/esp-idf/devui/include/devui.h")).unwrap();
    let line = h
        .lines()
        .find(|l| l.split_whitespace().take(2).eq(["#define", name]))
        .unwrap_or_else(|| panic!("{name} is not in devui.h"));
    let v = line.split_whitespace().nth(2).unwrap().trim_end_matches('u');
    match v.strip_prefix("0x").or_else(|| v.strip_prefix("0X")) {
        Some(hex) => u32::from_str_radix(hex.trim_end_matches(['u', 'U']), 16).unwrap(),
        None => v.parse().unwrap_or_else(|_| panic!("{name}: {v:?}")),
    }
}

#[test]
fn the_statuses_are_the_headers() {
    let all = [
        ("DEVUI_DB_OK", Status::Ok),
        ("DEVUI_DB_INVALID", Status::Invalid),
        ("DEVUI_DB_FORBIDDEN", Status::Forbidden),
        ("DEVUI_DB_NOT_FOUND", Status::NotFound),
        ("DEVUI_DB_QUOTA", Status::Quota),
        ("DEVUI_DB_LIMIT", Status::Limit),
        ("DEVUI_DB_UNAVAILABLE", Status::Unavailable),
        ("DEVUI_DB_TOO_LARGE", Status::TooLarge),
        ("DEVUI_DB_ERROR", Status::Error),
    ];
    for (name, want) in all {
        assert_eq!(Status::from_raw(header_value(name) as u8), want, "{name}");
    }
    // every other value is a later SDK's, kept as it came
    for v in 8u8..0xFF {
        assert_eq!(Status::from_raw(v), Status::Other(v));
    }
}

#[test]
fn the_scopes_and_the_queue_are_the_headers() {
    assert_eq!(u32::from(Scope::Device.raw()), header_value("DEVUI_DB_DEVICE"));
    assert_eq!(u32::from(Scope::Account.raw()), header_value("DEVUI_DB_ACCOUNT"));
    assert_eq!(u32::from(Queue::Off.raw().0), header_value("DEVUI_DB_QUEUE_OFF"));
    let ram = Queue::Ram { max_records: 7, max_bytes: 900 };
    assert_eq!(ram.raw(), (header_value("DEVUI_DB_QUEUE_RAM") as u8, 7, 900));
    let flash = Queue::Flash { max_records: 3, max_bytes: 2048 };
    assert_eq!(flash.raw(), (header_value("DEVUI_DB_QUEUE_FLASH") as u8, 3, 2048));
    assert_eq!(m::QUEUE_FLASH_MAX as u32, header_value("DEVUI_DB_QUEUE_FLASH_MAX"));
}

#[test]
fn the_ops_are_the_names_of_the_header() {
    let names: Vec<&str> =
        [Op::Insert, Op::Update, Op::UpdateWhere, Op::Delete, Op::DeleteWhere, Op::Find, Op::Aggregate]
            .iter()
            .map(|o| o.name().to_str().unwrap())
            .collect();
    assert_eq!(names, ["insert", "update", "update_where", "delete", "delete_where", "find", "aggregate"]);
    // the list of devui_db_request's comment, as the header writes it
    let h = std::fs::read_to_string(crate::sdk_root().join("ports/esp-idf/devui/include/devui.h")).unwrap();
    let h = h.split_whitespace().filter(|w| *w != "*").collect::<Vec<_>>().join(" "); // the comment's continuations
    assert!(h.contains("op: insert, update, update_where, delete, delete_where, find or aggregate"));
}

#[test]
fn the_answer_is_its_length_with_no_nul() {
    // the C's answer has no NUL at the end: the bytes after len are not the answer's
    let buf = *b"{\"ok\":true}GARBAGE";
    let a = unsafe { m::answer_slice(buf.as_ptr(), 11) };
    assert_eq!(a, Some(&b"{\"ok\":true}"[..]));
    assert_eq!(unsafe { m::answer_slice(std::ptr::null(), 5) }, None);
    assert_eq!(unsafe { m::answer_slice(buf.as_ptr(), 0) }, Some(&b""[..]));
}

fn raw(status: u8, answer: Option<&[u8]>) -> m::Raw<'_> {
    m::Raw { status, result: 9, answer, retry_after_ms: 1500, error_code: 77, queued: true }
}

#[test]
fn the_result_carries_every_field() {
    let r = raw(5, Some(b"{\"x\":1}")).result();
    assert_eq!(r.status, Status::Limit);
    assert!(!r.is_ok());
    assert_eq!((r.result, r.retry_after_ms, r.error_code, r.queued), (9, 1500, 77, true));
    assert_eq!(r.answer(), Some(&b"{\"x\":1}"[..]));
    assert_eq!(r.text(), Some("{\"x\":1}"));
    assert!(raw(0, None).result().is_ok());
}

#[test]
fn text_only_of_utf8() {
    assert_eq!(raw(0, Some(&[0x7B, 0xFF, 0x7D])).result().text(), None);
    assert_eq!(raw(0, Some(&[0x7B, 0xFF, 0x7D])).result().answer(), Some(&[0x7B, 0xFF, 0x7D][..]));
    assert_eq!(raw(0, None).result().text(), None);
    assert_eq!(raw(0, Some("{\"nome\":\"ação\"}".as_bytes())).result().text(), Some("{\"nome\":\"ação\"}"));
}

/// The C as the binding sees it: it takes a context (or refuses it) and calls it back later, from another thread.
#[derive(Default)]
struct FakeC {
    taken: Mutex<Vec<usize>>,
}

impl FakeC {
    fn call(&self, refuse: bool) -> impl FnOnce(bool, *mut c_void) -> i32 + '_ {
        move |has, ctx| {
            assert_eq!(has, !ctx.is_null(), "a callback and its context go together");
            if refuse {
                return INVALID_ARG;
            }
            self.taken.lock().unwrap().push(ctx as usize);
            OK
        }
    }
    /// The SDK's task: each context taken, back once, with a result (or none: a NULL r).
    fn answer_all(self: &Arc<Self>, with: Option<(u8, &'static [u8])>) {
        let me = Arc::clone(self);
        std::thread::spawn(move || {
            for ctx in me.taken.lock().unwrap().drain(..) {
                let r = with.map(|(s, a)| raw(s, Some(a)));
                unsafe { m::fire(ctx as *mut c_void, r) };
            }
        })
        .join()
        .unwrap();
    }
}

/// A closure that counts its calls and, by the Arc it captured, whether it was freed.
fn counted(calls: &Arc<AtomicUsize>, seen: &Arc<Mutex<Vec<(Status, String)>>>) -> Box<m::DbFn> {
    let (calls, seen) = (Arc::clone(calls), Arc::clone(seen));
    Box::new(move |r: &DbResult<'_>| {
        calls.fetch_add(1, Ordering::SeqCst);
        seen.lock().unwrap().push((r.status, r.text().unwrap_or("").to_string()));
    })
}

#[test]
fn a_taken_callback_comes_once_from_another_thread_and_is_freed() {
    let c = Arc::new(FakeC::default());
    let calls = Arc::new(AtomicUsize::new(0));
    let seen = Arc::new(Mutex::new(Vec::new()));
    for _ in 0..3 {
        assert_eq!(m::submit(Some(counted(&calls, &seen)), OK, c.call(false)), OK);
    }
    assert_eq!(calls.load(Ordering::SeqCst), 0, "nothing before the answer");
    assert_eq!(Arc::strong_count(&calls), 4, "the three closures are alive while the C holds them");
    c.answer_all(Some((0, b"{\"id\":\"a\"}")));
    assert_eq!(calls.load(Ordering::SeqCst), 3);
    assert_eq!(seen.lock().unwrap()[0], (Status::Ok, "{\"id\":\"a\"}".to_string()));
    assert_eq!(Arc::strong_count(&calls), 1, "each closure freed after its call");
}

#[test]
fn a_refused_request_drops_the_callback_without_calling_it() {
    let c = Arc::new(FakeC::default());
    let calls = Arc::new(AtomicUsize::new(0));
    let seen = Arc::new(Mutex::new(Vec::new()));
    assert_eq!(m::submit(Some(counted(&calls, &seen)), OK, c.call(true)), INVALID_ARG, "the C's code, as it is");
    assert_eq!(Arc::strong_count(&calls), 1, "freed at once");
    assert_eq!(calls.load(Ordering::SeqCst), 0, "never called");
    assert!(c.taken.lock().unwrap().is_empty());
}

#[test]
fn no_callback_goes_as_null_and_a_null_context_does_nothing() {
    let c = Arc::new(FakeC::default());
    assert_eq!(m::submit(None, OK, c.call(false)), OK);
    assert_eq!(*c.taken.lock().unwrap(), [0usize]);
    c.answer_all(Some((0, b"{}"))); // a NULL context back: nothing to call, nothing to free
    unsafe { m::fire(std::ptr::null_mut(), None) };
}

#[test]
fn a_null_result_frees_the_callback_without_calling_it() {
    let c = Arc::new(FakeC::default());
    let calls = Arc::new(AtomicUsize::new(0));
    let seen = Arc::new(Mutex::new(Vec::new()));
    assert_eq!(m::submit(Some(counted(&calls, &seen)), OK, c.call(false)), OK);
    c.answer_all(None);
    assert_eq!(calls.load(Ordering::SeqCst), 0);
    assert_eq!(Arc::strong_count(&calls), 1);
}

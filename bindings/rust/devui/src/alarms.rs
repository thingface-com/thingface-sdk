//! The board's alarms on the phones (`devui_alarms_set`, `devui_alarms_get`; P96, recursos-1.md §3): they ring at the time
//! even with the board off and the phone with no internet, on the phones where the person turned them on.
//!
//! A list goes whole or not at all, and never sits whole in the RAM: the SDK asks for one [`Alarm`] at a time. With a tag, a
//! list that is in force already is not sent again, so a firmware may call [`set`] at every start.
//!
//! The closures run in the SDK's task: keep them short, never block there, and call nothing of the SDK in the one that gives
//! the alarms.

// one file for the two crates: devui (no_std) and devui-pc
extern crate alloc;

use alloc::boxed::Box;
use alloc::ffi::CString;
use alloc::string::String;
use core::ffi::{c_char, c_void, CStr};

use crate::db::Status;
use crate::{check, sys, Error, Result};

/// The most alarms of a list.
pub const MAX: u16 = sys::DEVUI_ALARMS_MAX as u16;

/// When an [`Alarm`] rings.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum When {
    /// Once, at this instant: seconds since 1970, above 0.
    At(i64),
    /// Every week, in the phone's zone: `hour` 0 to 23, `minute` 0 to 59, and `days` with bit 0 Monday to bit 6 Sunday
    /// (`0x7F` every day).
    Weekly { hour: u8, minute: u8, days: u8 },
}

/// An alarm for the phones.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Alarm {
    /// 1 to 16 of a-z, 0-9 and '-', its own in the list; the same id with another time is the same alarm, moved.
    pub id: String,
    /// What the phone shows: 1 to 60 characters, by the rule of [`crate::audit`]'s text.
    pub text: String,
    /// The second line, the same.
    pub note: Option<String>,
    /// The screen it opens, `"/remedios"` or `"remedios"`.
    pub route: Option<String>,
    /// When it rings.
    pub when: When,
}

/// What came of [`set`] or [`get`]; valid during the call only.
#[derive(Debug, Clone, Copy)]
#[non_exhaustive]
pub struct AlarmsResult<'a> {
    /// [`Status::Ok`] done; [`Status::Invalid`] an alarm out of the rules ([`AlarmsResult::bad`]), or a cloud that does not
    /// have the resource yet; [`Status::NotFound`] another list took the place of this one on the way; [`Status::Limit`]
    /// too many lists; [`Status::Unavailable`] no answer, or the connection ended: the list in force may be either one.
    pub status: Status,
    /// The cloud's answer as it came; 0 when the SDK says it itself.
    pub result: u8,
    /// [`set`]: the list went now; `false`: the one in force had this tag already.
    pub sent: bool,
    /// The number of the alarm the SDK refused, 0 the first.
    pub bad: Option<u16>,
    /// How many alarms are in force.
    pub n: u16,
    /// The version in force; it grows at each new list, not one by one, and starts from the time in seconds: only compare it;
    /// 0: none.
    pub version: u32,
    /// [`set`], sent: how many phones get it.
    pub phones: u32,
    /// The tag of the list in force, `""` when it has none.
    pub tag: &'a str,
    /// When not done: the cloud's answer in JSON, when one came.
    pub answer: Option<&'a [u8]>,
    /// The wait the cloud asks for (0: none said).
    pub retry_after_ms: u32,
    /// [`Status::Error`]: the code of the cloud's ERROR.
    pub error_code: u16,
}

/// Gives the alarm of a number, from 0 on; `None` gives the list up. Maybe twice for the same number: the same answer.
pub type AlarmFn = dyn FnMut(u16) -> Option<Alarm> + Send;
/// Hears what came, once.
pub type DoneFn = dyn FnOnce(&AlarmsResult<'_>) + Send;

struct Way {
    alarm: Option<Box<AlarmFn>>,
    done: Option<Box<DoneFn>>,
    /// The texts of the last alarm given, alive until the next one (devui.h).
    keep: [Option<CString>; 4],
}

fn fill(way: &mut Way, i: u16, out: &mut sys::devui_alarm_t) -> Option<()> {
    let a = (way.alarm.as_mut()?)(i)?;
    let text = |s: Option<String>| s.map(CString::new).transpose().ok(); // a NUL inside: no alarm
    way.keep = [text(Some(a.id))?, text(Some(a.text))?, text(a.note)?, text(a.route)?];
    let ptr = |k: &Option<CString>| k.as_ref().map_or(core::ptr::null::<c_char>(), |s| s.as_ptr());
    out.id = ptr(&way.keep[0]);
    out.text = ptr(&way.keep[1]);
    out.note = ptr(&way.keep[2]);
    out.route = ptr(&way.keep[3]);
    match a.when {
        // 0 is the C's "no instant": with no days either, the SDK refuses it
        When::At(at) => out.at = at,
        When::Weekly { hour, minute, days } => {
            out.hour = hour;
            out.minute = minute;
            out.days = days;
        }
    }
    Some(())
}

unsafe extern "C" fn alarm_trampoline(i: u16, out: *mut sys::devui_alarm_t, ctx: *mut c_void) -> bool {
    // SAFETY: ctx is the Way of run, the C's until done_trampoline, and out is the C's during the call (devui.h); the C asks
    // for one alarm at a time, in its task
    let (way, out) = unsafe { (&mut *ctx.cast::<Way>(), &mut *out) };
    fill(way, i, out).is_some()
}

unsafe extern "C" fn done_trampoline(r: *const sys::devui_alarms_result_t, ctx: *mut c_void) {
    // SAFETY: the Way of run, which the C hands back once, here
    let way = unsafe { Box::from_raw(ctx.cast::<Way>()) };
    let Some(done) = way.done else { return };
    // SAFETY: r, its tag and its answer are valid during the call (devui.h)
    let r = unsafe { &*r };
    let tag = if r.tag.is_null() { "" } else { unsafe { CStr::from_ptr(r.tag) }.to_str().unwrap_or("") };
    let answer = if r.answer.is_null() {
        None
    } else {
        Some(unsafe { core::slice::from_raw_parts(r.answer.cast::<u8>(), r.len) })
    };
    done(&AlarmsResult {
        status: Status::from_raw(r.status),
        result: r.result,
        sent: r.sent,
        bad: (u32::from(r.bad) != sys::DEVUI_ALARMS_NONE).then_some(r.bad),
        n: r.n,
        version: r.version,
        phones: r.phones,
        tag,
        answer,
        retry_after_ms: r.retry_after_ms,
        error_code: r.error_code,
    });
}

fn run(way: Way, c: impl FnOnce(*mut c_void) -> sys::devui_err_t) -> Result<()> {
    let ctx = Box::into_raw(Box::new(way));
    let rc = check(c(ctx.cast()));
    if rc.is_err() {
        // SAFETY: the C refused the call: it never hands the context back
        drop(unsafe { Box::from_raw(ctx) });
    }
    rc
}

/// Puts a list of `n` alarms (0 to [`MAX`]; 0 leaves none) in place of the one in force (`devui_alarms_set`): `alarm` gives
/// each one, and `done` hears what came. `tag`: up to 32 of A-Z, a-z, 0-9, '-' and '_', the app's name for this list; with it,
/// a list in force with the same tag and the same `n` is not sent again ([`AlarmsResult::sent`] false).
///
/// `Ok` taken: `done` comes, once. [`Error::InvalidArg`] `n` or the tag out of the rules; [`Error::InvalidState`] stopped or
/// offline; [`Error::NotSupported`] the vault mode; [`Error::DbLimit`] 4 requests to the database wait for their answer;
/// [`Error::NoMem`] no memory, or the SDK's send queue is full now.
pub fn set(n: u16, tag: Option<&str>, alarm: Box<AlarmFn>, done: Option<Box<DoneFn>>) -> Result<()> {
    let tag = tag.map(CString::new).transpose().map_err(|_| Error::InvalidArg)?;
    let tag = tag.as_ref().map_or(core::ptr::null(), |t| t.as_ptr());
    // SAFETY: the C copies the tag before it returns; the context comes back once, to done_trampoline, when it says OK
    run(Way { alarm: Some(alarm), done, keep: [None, None, None, None] }, |ctx| unsafe {
        sys::devui_alarms_set(n, tag, Some(alarm_trampoline), Some(done_trampoline), ctx)
    })
}

/// The list in force, by its version, `n` and tag, never its alarms (`devui_alarms_get`); the errors of [`set`].
pub fn get(done: Box<DoneFn>) -> Result<()> {
    // SAFETY: as in set
    run(Way { alarm: None, done: Some(done), keep: [None, None, None, None] }, |ctx| unsafe {
        sys::devui_alarms_get(Some(done_trampoline), ctx)
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use alloc::string::ToString;
    use core::sync::atomic::{AtomicU32, Ordering};

    fn zeroed() -> sys::devui_alarm_t {
        // SAFETY: a plain C struct: numbers and pointers
        unsafe { core::mem::zeroed() }
    }

    fn one(i: u16) -> Option<Alarm> {
        (i < 2).then(|| Alarm {
            id: alloc::format!("a-{i}"),
            text: if i == 0 { "remédio".to_string() } else { "a\0b".to_string() },
            note: None,
            route: Some("/r".to_string()),
            when: When::Weekly { hour: 7, minute: 30, days: 0x7F },
        })
    }

    #[test]
    fn an_alarm_crosses_to_the_c() {
        let mut way = Way { alarm: Some(Box::new(one)), done: None, keep: [None, None, None, None] };
        let mut out = zeroed();
        let ctx = core::ptr::addr_of_mut!(way).cast::<c_void>();
        assert!(unsafe { alarm_trampoline(0, &mut out, ctx) });
        assert_eq!(unsafe { CStr::from_ptr(out.text) }.to_str(), Ok("remédio"));
        assert_eq!(unsafe { CStr::from_ptr(out.id) }.to_str(), Ok("a-0"));
        assert_eq!(unsafe { CStr::from_ptr(out.route) }.to_str(), Ok("/r"));
        assert!(out.note.is_null() && out.at == 0 && (out.hour, out.minute, out.days) == (7, 30, 0x7F));
        assert!(!unsafe { alarm_trampoline(1, &mut zeroed(), ctx) }, "a NUL inside a text");
        assert!(!unsafe { alarm_trampoline(2, &mut zeroed(), ctx) }, "None gives the list up");
    }

    #[test]
    fn a_refused_call_frees_the_closures_and_an_accepted_one_is_told_once() {
        static TOLD: AtomicU32 = AtomicU32::new(0);
        let kept = alloc::sync::Arc::new(());
        let (a, b) = (kept.clone(), kept.clone());
        let way = Way { alarm: Some(Box::new(move |_| { let _ = &a; None })), done: Some(Box::new(move |_| { let _ = &b; })), keep: [None, None, None, None] };
        assert!(run(way, |_| -1).is_err());
        assert_eq!(alloc::sync::Arc::strong_count(&kept), 1);
        let c = kept.clone();
        let done = move |r: &AlarmsResult<'_>| {
            let _ = &c;
            assert_eq!((r.status, r.sent, r.bad, r.n, r.version, r.phones, r.tag), (Status::Ok, true, None, 3, 9, 2, "v-1"));
            assert_eq!(r.answer, None);
            TOLD.fetch_add(1, Ordering::Relaxed);
        };
        let way = Way { alarm: None, done: Some(Box::new(done)), keep: [None, None, None, None] };
        let ok = run(way, |ctx| {
            // SAFETY: a plain C struct, filled below
            let mut r: sys::devui_alarms_result_t = unsafe { core::mem::zeroed() };
            r.sent = true;
            r.bad = sys::DEVUI_ALARMS_NONE as u16;
            (r.n, r.version, r.phones) = (3, 9, 2);
            r.tag = c"v-1".as_ptr();
            unsafe { done_trampoline(&r, ctx) };
            0
        });
        assert!(ok.is_ok() && TOLD.load(Ordering::Relaxed) == 1 && alloc::sync::Arc::strong_count(&kept) == 1);
    }
}

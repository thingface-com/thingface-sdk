//! Requests through the cloud (`devui_fetch`, spec §13o): the cloud makes an HTTPS request to a destination the product
//! declared, and the answer comes over the connection the device already has. A program on a computer reaches the internet by
//! itself; this is for the one behind a network that lets out nothing but ThingFace, or that shares its code with a board.

use std::ffi::{c_char, c_void};

use crate::{check, cstr, sys, Result};

/// A request.
#[derive(Debug, Clone, Copy, Default)]
pub struct Request<'a> {
    /// `https://`, a destination of the product's list.
    pub url: &'a str,
    /// Up to 4, each a name the product's entry declares.
    pub headers: &'a [(&'a str, &'a str)],
    /// `Some`: a POST of 1 to 4,096 bytes; `None`: a GET.
    pub body: Option<&'a [u8]>,
    /// The SHA-256 of the body the program has: the same one comes back with no bytes ([`Outcome::Same`]).
    pub tag: Option<&'a [u8; 32]>,
    /// The largest body taken; 0: 65,536.
    pub max: u32,
}

/// What the cloud, or the SDK, says of a request.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Outcome {
    /// The origin answered (4xx and 5xx too).
    Ok,
    /// The body is the one of the tag.
    Same,
    Invalid,
    /// Off the product's list, or no owner.
    Forbidden,
    Quota,
    Limit,
    Unavailable,
    TooLarge,
    Other(u8),
}

impl Outcome {
    fn from_raw(r: u8) -> Outcome {
        match u32::from(r) {
            sys::DEVUI_FETCH_OK => Outcome::Ok,
            sys::DEVUI_FETCH_SAME => Outcome::Same,
            sys::DEVUI_FETCH_INVALID => Outcome::Invalid,
            sys::DEVUI_FETCH_FORBIDDEN => Outcome::Forbidden,
            sys::DEVUI_FETCH_QUOTA => Outcome::Quota,
            sys::DEVUI_FETCH_LIMIT => Outcome::Limit,
            sys::DEVUI_FETCH_UNAVAILABLE => Outcome::Unavailable,
            sys::DEVUI_FETCH_TOO_LARGE => Outcome::TooLarge,
            _ => Outcome::Other(r),
        }
    }
}

/// What a request gives, in this order, valid during the callback only.
#[derive(Debug)]
#[non_exhaustive]
pub enum Event<'a> {
    /// The answer came: the origin's HTTP status, the Content-Type, the body's size and its SHA-256 (keep it for the next
    /// request's tag); `location`: where a POST's 3xx points; `retry_after_ms`: the wait of a [`Outcome::Limit`] or a
    /// [`Outcome::Unavailable`], 0 when none was said.
    #[non_exhaustive]
    Head {
        outcome: Outcome,
        status: u16,
        content_type: Option<&'a str>,
        location: Option<&'a str>,
        size: u32,
        tag: Option<&'a [u8; 32]>,
        retry_after_ms: u32,
    },
    /// Bytes of the body, in order.
    #[non_exhaustive]
    Data { data: &'a [u8], offset: u32 },
    /// The end, once. `error_code`: the cloud refused the request's frame (0 else).
    #[non_exhaustive]
    End { outcome: Outcome, retry_after_ms: u32, error_code: u16 },
}

/// The callback of a request, in the SDK's thread.
pub type FetchFn = dyn FnMut(&Event<'_>) + Send + 'static;

unsafe extern "C" fn trampoline(e: *const sys::devui_fetch_event_t, ctx: *mut c_void) {
    if e.is_null() || ctx.is_null() {
        return;
    }
    // SAFETY: e is valid during the call; ctx is the Box of `request`, alive until the END, which comes once, last, and never
    // inside another event of the same request (a stop or a reset asked in the closure waits for it to return)
    let (e, f) = unsafe { (&*e, &mut *ctx.cast::<Box<FetchFn>>()) };
    // SAFETY: NULL, or bytes valid during the call
    let bytes = |p: *const u8, n: usize| if p.is_null() || n == 0 { &[][..] } else { unsafe { std::slice::from_raw_parts(p, n) } };
    let text = |p: *const c_char, n: usize| (!p.is_null()).then(|| std::str::from_utf8(bytes(p.cast(), n)).ok()).flatten();
    let outcome = Outcome::from_raw(e.result);
    match u32::from(e.kind) {
        sys::DEVUI_FETCH_HEAD => f(&Event::Head {
            outcome,
            status: e.status,
            content_type: text(e.type_, e.type_len),
            location: text(e.location, e.location_len),
            size: e.size,
            // SAFETY: 32 bytes when not NULL
            tag: unsafe { e.tag.cast::<[u8; 32]>().as_ref() },
            retry_after_ms: e.retry_after_ms,
        }),
        sys::DEVUI_FETCH_DATA => f(&Event::Data { data: bytes(e.data, e.len), offset: e.offset }),
        sys::DEVUI_FETCH_END => {
            f(&Event::End { outcome, retry_after_ms: e.retry_after_ms, error_code: e.error_code });
            // SAFETY: the C never gives ctx again after the END
            drop(unsafe { Box::from_raw(ctx.cast::<Box<FetchFn>>()) });
        }
        _ => {}
    }
}

/// Makes the request; `cb` gets the head, the body and the end. With an error, `cb` is dropped and never called.
/// [`crate::Error::FetchOff`] a cloud that takes none; [`crate::Error::FetchLimit`] 2 in flight, or the bucket empty;
/// [`crate::Error::InvalidState`] offline or with no owner.
pub fn request(r: &Request<'_>, cb: Box<FetchFn>) -> Result<()> {
    let url = cstr(r.url)?;
    let mut texts = Vec::with_capacity(r.headers.len());
    for (n, v) in r.headers {
        texts.push((cstr(n)?, cstr(v)?));
    }
    let headers: Vec<_> =
        texts.iter().map(|(n, v)| sys::devui_fetch_header_t { name: n.as_ptr(), value: v.as_ptr() }).collect();
    let q = sys::devui_fetch_request_t {
        url: url.as_ptr(),
        method: if r.body.is_some() { sys::DEVUI_FETCH_POST } else { sys::DEVUI_FETCH_GET } as u8,
        headers: if headers.is_empty() { std::ptr::null() } else { headers.as_ptr() },
        n_headers: u8::try_from(headers.len()).unwrap_or(u8::MAX),
        body: r.body.map_or(std::ptr::null(), <[u8]>::as_ptr),
        body_len: r.body.map_or(0, <[u8]>::len),
        tag: r.tag.map_or(std::ptr::null(), |t| t.as_ptr()),
        max: r.max,
    };
    let ctx = Box::into_raw(Box::new(cb)).cast::<c_void>();
    // SAFETY: the C copies the request before it returns; ctx comes back in the trampoline until the END
    let rc = check(unsafe { sys::devui_fetch(&q, Some(trampoline), ctx) });
    if rc.is_err() {
        // SAFETY: the C did not take it
        drop(unsafe { Box::from_raw(ctx.cast::<Box<FetchFn>>()) });
    }
    rc
}

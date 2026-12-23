//! Files to the cloud (`devui_file.h`, spec §13n): up to 100 MiB, in parts, straight to the storage and never through the
//! SDK's connection; the cloud keeps them 30 days, and whoever opens the device downloads them there. It resumes: after a
//! drop or a restart, call [`send`] again with the same name, size and type, and only what is missing goes.
//!
//! **[`send`] blocks** until the cloud has the file or says why not: call it from a thread of its own, never from a callback.
//! The storage's certificate is checked by the system's roots (on Debian, the package `ca-certificates`).

use std::ffi::{c_void, CString};

use crate::sys;

#[path = "../../devui-file/src/model.rs"]
mod model;

pub use model::{Error, MAX_SIZE, NAME_MAX};

/// Where the file's bytes come from. The methods run in the thread that called [`send`].
pub trait Source {
    /// Fills `buf` with the bytes of the file from `offset` on (`offset + buf.len()` never passes the size). To
    /// resume, the file must be readable again from any offset.
    fn read(&mut self, offset: u32, buf: &mut [u8]) -> std::io::Result<()>;
    /// Asked between pieces: true stops the upload where it is ([`Error::Cancelled`]); it resumes at the next call.
    fn cancelled(&mut self) -> bool {
        false
    }
    /// `sent`: the bytes the cloud already has, counted by whole parts.
    fn progress(&mut self, _sent: u32, _total: u32) {}
    /// For a bar that moves inside a part (since 1.16.0): called after each piece handed to the storage, with
    /// `sent` = the bytes of the whole parts the cloud has plus those of the part on its way. It goes back to the
    /// part's start when a part goes again; what the cloud keeps is what [`Source::progress`] says.
    fn sending(&mut self, _sent: u32, _total: u32) {}
}

impl Source for std::fs::File {
    fn read(&mut self, offset: u32, buf: &mut [u8]) -> std::io::Result<()> {
        use std::io::{Read, Seek, SeekFrom};
        self.seek(SeekFrom::Start(offset.into()))?;
        self.read_exact(buf)
    }
}

/// What to send (`devui_file_send_t`).
#[derive(Debug, Clone, Copy)]
#[non_exhaustive]
pub struct Options<'a> {
    /// The name the person sees and downloads it by: 1 to 128 characters, no slash, no control character.
    pub name: &'a str,
    /// The media type (`"text/csv"`); `None`: `application/octet-stream`. The download is always an attachment.
    pub media_type: Option<&'a str>,
    /// The file's bytes, known before it starts: 1 to [`MAX_SIZE`].
    pub size: u32,
    /// How long a step may fail in a row before [`send`] gives up, in seconds; 0: 120 s; `u32::MAX`: never.
    pub patience_s: u32,
    /// The file's SHA-256 is not computed nor declared; a resumed upload then reads only the parts it sends.
    pub no_hash: bool,
}

impl<'a> Options<'a> {
    pub fn new(name: &'a str, size: u32) -> Self {
        Options { name, media_type: None, size, patience_s: 0, no_hash: false }
    }
}

/// A file the cloud has whole.
#[derive(Debug, Clone, PartialEq, Eq)]
#[non_exhaustive]
pub struct Stored {
    /// The cloud's id of the file (24 hex digits).
    pub id: String,
    /// Until when it is kept: ISO 8601 in UTC (`"2027-01-05T10:00:05Z"`).
    pub expires: String,
    /// The cloud already had part of this file from an earlier call.
    pub resumed: bool,
}

unsafe extern "C" fn read_cb<S: Source>(ctx: *mut c_void, offset: u32, buf: *mut u8, len: usize) -> i32 {
    // SAFETY: ctx is the &mut S of the send that is running in this very thread; buf has len bytes during the call
    let (s, b) = unsafe { (&mut *ctx.cast::<S>(), std::slice::from_raw_parts_mut(buf, len)) };
    match s.read(offset, b) {
        Ok(()) => 0,
        Err(_) => 1,
    }
}

unsafe extern "C" fn cancel_cb<S: Source>(ctx: *mut c_void) -> bool {
    // SAFETY: as read_cb
    unsafe { (*ctx.cast::<S>()).cancelled() }
}

unsafe extern "C" fn progress_cb<S: Source>(ctx: *mut c_void, sent: u32, total: u32) {
    // SAFETY: as read_cb
    unsafe { (*ctx.cast::<S>()).progress(sent, total) }
}

unsafe extern "C" fn sending_cb<S: Source>(ctx: *mut c_void, sent: u32, total: u32) {
    // SAFETY: as read_cb
    unsafe { (*ctx.cast::<S>()).sending(sent, total) }
}

/// Sends the file and returns when the cloud has it whole, or with the reason it does not (`devui_file_send`). One at
/// a time: a second call while one runs is [`Error::Busy`].
pub fn send<S: Source>(o: &Options, source: &mut S) -> std::result::Result<Stored, Error> {
    // a NUL inside a name or a type is the C's end of it: refused here, never cut
    let name = CString::new(o.name).map_err(|_| Error::Arg)?;
    let media_type = match o.media_type {
        Some(t) => Some(CString::new(t).map_err(|_| Error::Arg)?),
        None => None,
    };
    let f = sys::devui_file_send_t {
        name: name.as_ptr(),
        type_: media_type.as_ref().map_or(std::ptr::null(), |t| t.as_ptr()),
        size: o.size,
        read: Some(read_cb::<S>),
        cancel: Some(cancel_cb::<S>),
        progress: Some(progress_cb::<S>),
        ctx: (source as *mut S).cast(),
        patience_s: o.patience_s,
        no_hash: o.no_hash,
        sending: Some(sending_cb::<S>),
    };
    // SAFETY: the C's own zeroed result; devui_file_send fills it
    let mut r: sys::devui_file_result_t = unsafe { std::mem::zeroed() };
    // SAFETY: f, its strings and the source live through the call, which returns only when the upload ended; the
    // callbacks run in this thread, inside the call
    let code = unsafe { sys::devui_file_send(&f, &mut r) } as i32;
    if code != model::OK {
        return Err(Error::from_raw(code, r.cloud, r.retry_after_ms, r.http_status));
    }
    let bytes = |b: &[std::ffi::c_char]| -> String {
        // SAFETY: a C char is a byte
        let u = unsafe { std::slice::from_raw_parts(b.as_ptr().cast::<u8>(), b.len()) };
        String::from(model::text_of(u))
    };
    Ok(Stored { id: bytes(&r.id), expires: bytes(&r.expires), resumed: r.resumed })
}

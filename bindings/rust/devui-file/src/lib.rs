//! The board sends a file to the cloud (`devui_file`, spec §13n) from Rust on ESP-IDF: a crate beside `devui` (1.14.0),
//! in the same thin safe layer. The C component `ports/esp-idf/devui_file` comes with it, as an extra component of the
//! ESP-IDF build of `esp-idf-sys`: an app sends files by depending on this crate, directly (esp-idf-sys reads the extra
//! components of the root crate and of its direct dependencies).
//!
//! The file (up to 100 MiB) goes in parts of 5 MiB, by HTTPS, straight to the storage; the cloud keeps it 30 days, and
//! whoever opens the device downloads it from the device's page ("Arquivos") or from the device's own UI (the lib's
//! `s.files`). The bytes never go through the SDK's connection.
//!
//! **It resumes.** The cloud is who knows what has arrived: after a connection that dropped, a restart or a power cut,
//! call [`send`] again with the same name, size and type, and only the parts that are missing go (at worst one part
//! goes twice). The board keeps nothing of the upload; the [`Source`] must be readable again from any offset. An
//! upload left alone for 24 h starts over.
//!
//! What the build needs (the C's CMake checks them): `CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED=y` and
//! `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y` (the storage's roots, the same as the OTA's download).
//!
//! ```ignore
//! struct Log(std::fs::File);
//! impl devui_file::Source for Log {
//!     fn read(&mut self, offset: u32, buf: &mut [u8]) -> Result<(), ()> {
//!         use std::io::{Read, Seek, SeekFrom};
//!         self.0.seek(SeekFrom::Start(offset.into())).map_err(|_| ())?;
//!         self.0.read_exact(buf).map_err(|_| ())
//!     }
//! }
//! let f = std::fs::File::open("/sdcard/log.bin")?;
//! let size = f.metadata()?.len() as u32;
//! match devui_file::send(&devui_file::Options::new("log.bin", size), &mut Log(f)) {
//!     Ok(stored) => log::info!("in the cloud: {} until {}", stored.id, stored.expires),
//!     Err(e) if e.resumable() => { /* call again later: it resumes */ }
//!     Err(e) => log::warn!("not sent: {e:?}"),
//! }
//! ```
//!
//! **[`send`] blocks** until the cloud has the file or says why not: call it from a thread of the app's with at least
//! 8 KB of stack, never from one of the SDK's callbacks (they run in the SDK's task).

#![no_std]

extern crate alloc;

use alloc::ffi::CString;
use alloc::string::String;
use core::ffi::c_void;

mod model;
pub mod sys;

pub use model::{Error, MAX_SIZE, NAME_MAX};
pub use sys::{DEVUI_BINDING_HEADERS_SHA256, DEVUI_BINDING_SDK_VERSION};

// The values of the model are the header's, fixed: checked here against the generated sys, where the crate compiles
// (the target); the host tests check them against the header's text.
const _: () = {
    assert!(model::OK == sys::devui_file_err_t_DEVUI_FILE_OK as i32);
    assert!(MAX_SIZE == sys::DEVUI_FILE_MAX_SIZE);
    assert!(NAME_MAX as u32 == sys::DEVUI_FILE_NAME_MAX);
};

/// Where the file's bytes come from. The methods run in the thread that called [`send`].
pub trait Source {
    /// Fills `buf` with the bytes of the file from `offset` on (`offset + buf.len()` never passes the size). To
    /// resume, the file must be readable again from any offset.
    fn read(&mut self, offset: u32, buf: &mut [u8]) -> core::result::Result<(), ()>;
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

/// What to send (`devui_file_send_t`).
#[derive(Debug, Clone, Copy)]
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
    let (s, b) = unsafe { (&mut *ctx.cast::<S>(), core::slice::from_raw_parts_mut(buf, len)) };
    match s.read(offset, b) {
        Ok(()) => 0,
        Err(()) => 1,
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
pub fn send<S: Source>(o: &Options, source: &mut S) -> core::result::Result<Stored, Error> {
    if devui::c_version() != DEVUI_BINDING_SDK_VERSION {
        return Err(Error::VersionMismatch);
    }
    // a NUL inside a name or a type is the C's end of it: refused here, never cut
    let name = CString::new(o.name).map_err(|_| Error::Arg)?;
    let media_type = match o.media_type {
        Some(t) => Some(CString::new(t).map_err(|_| Error::Arg)?),
        None => None,
    };
    let f = sys::devui_file_send_t {
        name: name.as_ptr(),
        type_: media_type.as_ref().map_or(core::ptr::null(), |t| t.as_ptr()),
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
    let mut r: sys::devui_file_result_t = unsafe { core::mem::zeroed() };
    // SAFETY: f, its strings and the source live through the call, which returns only when the upload ended; the
    // callbacks run in this thread, inside the call
    let code = unsafe { sys::devui_file_send(&f, &mut r) } as i32;
    if code != model::OK {
        return Err(Error::from_raw(code, r.cloud, r.retry_after_ms, r.http_status));
    }
    let bytes = |b: &[core::ffi::c_char]| -> String {
        // SAFETY: a C char is a byte
        let u = unsafe { core::slice::from_raw_parts(b.as_ptr().cast::<u8>(), b.len()) };
        String::from(model::text_of(u))
    };
    Ok(Stored { id: bytes(&r.id), expires: bytes(&r.expires), resumed: r.resumed })
}

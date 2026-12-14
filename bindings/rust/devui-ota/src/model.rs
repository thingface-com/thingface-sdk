//! The part of `devui-ota` with no C and no OS in it: the values of `devui_ota.h` and of the core's engine, the offer
//! and the progress as the app sees them, and the hooks the C calls. The host tests of `bindings/rust/gen`
//! (`ota_tests.rs`) run this file against the headers' text and against the calls the C makes.
//!
//! The values are the headers' (`DEVUI_OTA_*`, `DEVUI_FW_MODE_*`, `devui_ota_phase_t`), fixed: a later SDK only adds.
//! `lib.rs` checks them against the generated `sys` where the crate compiles (the target), and the host tests against
//! the headers themselves.

use alloc::boxed::Box;

/// What [`Hooks::on_offer`] answers to an offer (`DEVUI_OTA_ACCEPT`, `DEVUI_OTA_DEFER`, `DEVUI_OTA_REFUSE`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Decision {
    /// Download it now.
    Accept,
    /// Not now (`adiada`, the reason 9): the cloud offers it again after `retry_after_ms` (0: when it decides). With no
    /// limit on how many times (D-OTA27).
    Defer { retry_after_ms: u32 },
    /// Never this release (`app`, the reason 8): a firmware rule, as no downgrade.
    Refuse,
}

impl Decision {
    /// The C's answer and the `*retry_after_ms` it writes (0 when it writes none).
    pub const fn raw(self) -> (i32, u32) {
        match self {
            Decision::Accept => (0, 0),
            Decision::Defer { retry_after_ms } => (1, retry_after_ms),
            Decision::Refuse => (2, 0),
        }
    }
}

/// What [`Hooks::on_ready`] answers once the image is verified and promoted (`DEVUI_OTA_RESTART_*`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Ready {
    /// The SDK restarts into it now (after its short delay).
    RestartNow,
    /// The app restarts later, with [`crate::restart_now`] (a car that is moving, a screen that asks).
    RestartLater,
}

impl Ready {
    /// The C's answer.
    pub const fn raw(self) -> i32 {
        match self {
            Ready::RestartNow => 0,
            Ready::RestartLater => 1,
        }
    }
}

/// Where the update is (`devui_ota_phase_t`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Phase {
    Idle,
    /// The bytes come; the slot is the OTA's.
    Downloading,
    /// Verified and promoted: the restart is missing.
    Promoted,
    /// The new image runs and waits for its confirmation.
    Confirming,
    /// A value a later SDK may add.
    Other(u32),
}

impl Phase {
    /// From the value of the header.
    pub const fn from_raw(p: u32) -> Phase {
        match p {
            0 => Phase::Idle,
            1 => Phase::Downloading,
            2 => Phase::Promoted,
            3 => Phase::Confirming,
            o => Phase::Other(o),
        }
    }
}

/// How the offer comes (`DEVUI_FW_MODE_*`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Mode {
    /// By HTTPS, straight from the storage.
    Url,
    /// Over the SDK's own connection.
    Channel,
    /// A value a later SDK may add.
    Other(u8),
}

impl Mode {
    /// From the value of the header.
    pub const fn from_raw(m: u8) -> Mode {
        match m {
            1 => Mode::Url,
            2 => Mode::Channel,
            o => Mode::Other(o),
        }
    }
}

/// The longest `version` of a release, in bytes (`DEVUI_FW_VERSION_MAX`).
pub const VERSION_MAX: usize = 32;

/// The attachments of a release, at most (`DEVUI_FW_ATTACH_MAX`; 1.7.0).
pub const ATTACHMENTS_MAX: usize = 4;
/// The longest name of an attachment (`DEVUI_FW_ATTACH_NAME_MAX`).
pub const ATTACHMENT_NAME_MAX: usize = 12;

/// An attachment's name (`firmware-1.md` §10.2): 1 to 12 of `[a-z0-9_]`, the first a letter, as the C checks it.
pub fn attachment_name_ok(name: &str) -> bool {
    let b = name.as_bytes();
    !b.is_empty()
        && b.len() <= ATTACHMENT_NAME_MAX
        && b[0].is_ascii_lowercase()
        && b.iter().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || *c == b'_')
}

/// The text of a C `char[]` up to its first 0 (all of it with none); one that is not UTF-8 comes as "".
pub(crate) fn nul_text(raw: &[u8]) -> &str {
    let n = raw.iter().position(|c| *c == 0).unwrap_or(raw.len());
    core::str::from_utf8(&raw[..n]).unwrap_or("")
}

/// An offer of the cloud, during [`Hooks::on_offer`] only. Its fields are the wire's, but the board accepts only an
/// image whose signed header has these same `release`, `version`, `security_version`, `size`, `sha256` and `key_id`
/// (step 6 of the check, before the first byte written): a decision on them is a decision on signed data.
#[derive(Debug, Clone, Copy)]
pub struct Offer<'a> {
    /// The release's number in the product (grows with each publication).
    pub release: u32,
    pub mode: Mode,
    /// The image's bytes.
    pub size: u32,
    pub sha256: &'a [u8; 32],
    /// The release's security version: the SDK itself refuses one below the floor it keeps (the highest applied).
    pub security_version: u32,
    /// The first 8 bytes of the SHA-256 of the firmware key that signed it.
    pub key_id: &'a [u8; 8],
    /// How many attachments the release brings (1.7.0, `docs/ota.md` "Anexos da release"): binaries the SDK writes into
    /// data partitions before the app; 0 with none.
    pub attachments: u8,
    version: &'a str,
}

impl<'a> Offer<'a> {
    /// From the C's fields: `version` is the C's array, of which the first `version_len` bytes (at most
    /// [`VERSION_MAX`]) are the text; a text that is not UTF-8 comes as "" (the format allows ASCII only).
    pub(crate) fn from_parts(
        release: u32,
        mode: u8,
        size: u32,
        sha256: &'a [u8; 32],
        security_version: u32,
        key_id: &'a [u8; 8],
        version: &'a [u8],
        version_len: u8,
    ) -> Offer<'a> {
        let n = (version_len as usize).min(VERSION_MAX).min(version.len());
        Offer {
            release,
            mode: Mode::from_raw(mode),
            size,
            sha256,
            security_version,
            key_id,
            attachments: 0,
            version: core::str::from_utf8(&version[..n]).unwrap_or(""),
        }
    }

    /// With the count of the release's attachments (the C's `n_attach`, at most [`ATTACHMENTS_MAX`]).
    pub(crate) fn with_attachments(mut self, n: u8) -> Offer<'a> {
        self.attachments = n.min(ATTACHMENTS_MAX as u8);
        self
    }

    /// The release's version text, as published (`--version`, 1 to 32 bytes; "1.4.2", "2026.11.21").
    pub fn version(&self) -> &'a str {
        self.version
    }
}

/// Where the update is, for a screen (`devui_ota_progress()`): the phase and, while [`Phase::Downloading`], the
/// artifact's bytes taken out of its size. [`Phase::Promoted`]: percent 100. [`Phase::Confirming`]: percent 100, and
/// `received` and `total` 0. [`Phase::Idle`]: all 0, also after a failure.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub struct Progress {
    pub phase: Phase,
    /// The release taken, or waiting for its confirmation; 0: none.
    pub release: u32,
    pub received: u32,
    /// The artifact's size; 0: not known.
    pub total: u32,
    /// 0 to 100.
    pub percent: u8,
}

/// The hook of an offer: in the SDK's task, short and never blocking.
pub type OfferFn = dyn Fn(&Offer<'_>) -> Decision + Send + Sync;
/// The hook of an image ready, with its release: in the SDK's task, short and never blocking.
pub type ReadyFn = dyn Fn(u32) -> Ready + Send + Sync;
/// The hook of the confirmation, 60 s (or `confirm_ms`) after the new image's first connection: in the SDK's task.
pub type HealthyFn = dyn Fn() -> bool + Send + Sync;

/// The app's hooks (D-OTA4, D-OTA5), each optional: `None` is the SDK's default (accept, restart by itself, healthy).
/// They run **in the SDK's task**, as the other callbacks: short, never blocking, reading what the app keeps (an
/// atomic "the car is moving") rather than asking for it.
#[derive(Default)]
pub struct Hooks {
    /// Accept, defer or refuse an offer, before a byte is downloaded.
    pub on_offer: Option<Box<OfferFn>>,
    /// The image is verified and promoted: restart now, or later with [`crate::restart_now`].
    pub on_ready: Option<Box<ReadyFn>>,
    /// The app's conditions to keep the new image; false goes back to the image before.
    pub is_healthy: Option<Box<HealthyFn>>,
}

impl Hooks {
    /// The C's `on_offer`: the answer and the `*retry_after_ms` to write (0: none).
    pub(crate) fn offer(&self, o: &Offer<'_>) -> (i32, u32) {
        self.on_offer.as_ref().map_or(Decision::Accept, |f| f(o)).raw()
    }
    /// The C's `on_ready`.
    pub(crate) fn ready(&self, release: u32) -> i32 {
        self.on_ready.as_ref().map_or(Ready::RestartNow, |f| f(release)).raw()
    }
    /// The C's `is_healthy`.
    pub(crate) fn healthy(&self) -> bool {
        self.is_healthy.as_ref().is_none_or(|f| f())
    }
}

/// An attachment as the app sees it (`devui_ota_ax_info_t`, 1.8.0): of an offer ([`Destination::have`]), of the
/// download ([`Destination::begin`], from its signed header) or of a release's record ([`crate::attachment_info`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct AttachmentInfo {
    name: [u8; ATTACHMENT_NAME_MAX + 1],
    version: [u8; VERSION_MAX + 1],
    /// The image's bytes.
    pub size: u32,
    /// The SHA-256 of the image as published (the whole file).
    pub sha256: [u8; 32],
    /// The release whose signed header brought it.
    pub release: u32,
}

impl AttachmentInfo {
    /// From the C's fields (`char` arrays read as bytes; each text up to its first 0).
    pub(crate) fn from_parts(name: &[u8], version: &[u8], size: u32, sha256: &[u8; 32], release: u32) -> Self {
        let mut a = AttachmentInfo {
            name: [0; ATTACHMENT_NAME_MAX + 1],
            version: [0; VERSION_MAX + 1],
            size,
            sha256: *sha256,
            release,
        };
        // the last byte stays 0: a text without its 0 is cut, never read past
        for (d, s) in a.name[..ATTACHMENT_NAME_MAX].iter_mut().zip(name) {
            *d = *s;
        }
        for (d, s) in a.version[..VERSION_MAX].iter_mut().zip(version) {
            *d = *s;
        }
        a
    }
    /// The attachment's name (`c6`).
    pub fn name(&self) -> &str {
        nul_text(&self.name)
    }
    /// Its version, as published (`--attach c6:3.0.10:...`).
    pub fn version(&self) -> &str {
        nul_text(&self.version)
    }
}

/// Where the attachments go when not to a partition (1.8.0; `docs/ota.md`, "O anexo entregue ao app"): the app takes
/// each one as it comes, for instance straight into a coprocessor, with nothing kept in this chip's flash. Given to
/// [`crate::begin_with`]. The SDK calls one method at a time (never two at once), from its task (`capacity`, `have`,
/// and `end(false)` after some failures) or the download's (`begin`, `write`, `end`); an `Err` (an `esp_err_t`, not 0)
/// fails the release (`flash`, the code in the FW_DETAIL, the TEXT naming the attachment).
pub trait Destination: Send {
    /// The most bytes the app takes for `name`; 0: not the app's (a partition's, or `espaco` with none). An image
    /// larger than it: `espaco`.
    fn capacity(&mut self, name: &str) -> u32;
    /// The destination already holds this image (name, size and SHA-256 as the offer says): nothing is downloaded but
    /// its signed header. By default, never.
    fn have(&mut self, _a: &AttachmentInfo) -> bool {
        false
    }
    /// An image of `a.size` bytes comes, its signed header already checked. Always from the offset 0: an attempt cut
    /// in the middle starts again here.
    fn begin(&mut self, a: &AttachmentInfo) -> Result<(), i32>;
    /// The next bytes, at `offset` (the bytes taken so far: never a gap or a repeat). It may block (a slow
    /// destination): the SDK waits as long as it takes, with no limit of its own, so bound it here.
    fn write(&mut self, offset: u32, data: &[u8]) -> Result<(), i32>;
    /// `ok`: the image ended whole and its SHA-256 and signature were checked, keep it; `!ok`: the attempt was given
    /// up, drop it. Exactly one `end` for each `begin` that answered `Ok`, unless the board restarts first (then the
    /// next `begin` may find the session before still open: drop it).
    fn end(&mut self, ok: bool) -> Result<(), i32>;
}

/// The C's answer of a [`Destination`] method: 0, or the app's code (an `Err(0)` is no answer: `ESP_FAIL`, -1).
pub(crate) fn dest_code(r: Result<(), i32>) -> i32 {
    match r {
        Ok(()) => 0,
        Err(0) => -1,
        Err(c) => c,
    }
}

/// The [`Destination`] the C reaches by its pointer, one method at a time: the SDK never calls two at once, and this
/// makes sure (a second caller waits) rather than trust it.
pub(crate) struct DestCell {
    busy: core::sync::atomic::AtomicBool,
    d: core::cell::UnsafeCell<Box<dyn Destination>>,
}

// SAFETY: the Destination is Send, and `with` hands it to one caller at a time
unsafe impl Sync for DestCell {}

impl DestCell {
    pub(crate) fn new(d: Box<dyn Destination>) -> Self {
        DestCell { busy: core::sync::atomic::AtomicBool::new(false), d: core::cell::UnsafeCell::new(d) }
    }
    pub(crate) fn with<R>(&self, f: impl FnOnce(&mut dyn Destination) -> R) -> R {
        use core::sync::atomic::Ordering;
        while self.busy.compare_exchange_weak(false, true, Ordering::Acquire, Ordering::Relaxed).is_err() {
            core::hint::spin_loop();
        }
        // SAFETY: busy taken: no other reference to it lives
        let r = f(unsafe { &mut **self.d.get() });
        self.busy.store(false, Ordering::Release);
        r
    }
}

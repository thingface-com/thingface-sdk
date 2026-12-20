//! The remote firmware update of the ThingFace SDK (`devui_ota`, P87) for Rust on ESP-IDF: a crate beside `devui`
//! (1.6.0), in the same thin safe layer. The C component `ports/esp-idf/devui_ota` comes with it, as an extra component
//! of the ESP-IDF build of `esp-idf-sys`: an app turns the OTA on by depending on this crate, directly (esp-idf-sys
//! reads the extra components of the root crate and of its direct dependencies). It is a crate and not a feature of
//! `devui` because esp-idf-sys reads those components with no regard to features: in `devui` it would go into every
//! Rust app, and fail the build of one without the curve P-384 and the CA bundle.
//!
//! The contract is `devui_ota.h` and `docs/ota.md`. What the build needs (the C's CMake checks the first two):
//!
//! - `CONFIG_MBEDTLS_ECP_DP_SECP384R1_ENABLED=y` and `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y` (the storage's roots);
//! - `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`, from the first flashing by cable (an OTA never updates the bootloader);
//! - a partition table with two OTA slots (the SDK's `partitions.csv`);
//! - the product's firmware key: `CONFIG_DEVUI_OTA_KEY_1` in the sdkconfig, or [`Options::keys`].
//!
//! ```ignore
//! static KEYS: [[u8; 32]; 1] = [/* the portal's "Public key (hex)", as bytes */];
//! devui_ota::begin(
//!     &devui_ota::Options { keys: Some(&KEYS), ..Default::default() },
//!     devui_ota::Hooks {
//!         on_offer: Some(Box::new(|o| if newer(o.version()) { Decision::Accept } else { Decision::Refuse })),
//!         on_ready: Some(Box::new(|_| if moving() { Ready::RestartLater } else { Ready::RestartNow })),
//!         is_healthy: None,
//!     },
//! )?; // after nvs_flash_init (EspDefaultNvsPartition::take), before devui::start
//! ```
//!
//! **The hooks run in the SDK's task**, as `devui`'s callbacks: short, never blocking. Read what the app keeps (an
//! atomic "the car is moving", the version running) rather than ask a task for it.
//!
//! **The confirmation.** After the restart, the new image confirms itself when it reconnected (HELLO_ACK), stayed up
//! [`Options::confirm_ms`] (60 s) and [`Hooks::is_healthy`] agreed; with no HELLO_ACK [`Options::confirm_deadline_ms`]
//! after the boot (10 min by default) the SDK goes back to the image before. A device that may stay offline after an
//! update can confirm the image itself, by its own rules, with [`mark_valid`]: an image the app marked valid counts as
//! applied (1.3.0), and the SDK never reverts it, not past the deadline nor with `is_healthy` false; it tells the cloud
//! `aplicada` at the next connection.
//!
//! **No downgrade.** The SDK refuses by itself an image whose `security_version` is below the floor it keeps (the
//! highest applied, kept across a factory reset). For "never an older version", refuse in [`Hooks::on_offer`]: the
//! offer's `release`, `version` and `security_version` must match the signed header, checked before the first byte.

#![no_std]

extern crate alloc;

use alloc::boxed::Box;
use core::ffi::c_void;

pub use devui::{Error, Result};

mod model;
pub mod sys;

pub use model::{
    attachment_name_ok, AttachmentInfo, Decision, Destination, HealthyFn, Hooks, Mode, Offer, OfferFn, Phase, Progress,
    Ready, ReadyFn, ATTACHMENTS_MAX, ATTACHMENT_NAME_MAX, VERSION_MAX,
};
use model::{dest_code, DestCell};
pub use sys::{DEVUI_BINDING_HEADERS_SHA256, DEVUI_BINDING_SDK_VERSION};

// The values of the model are the headers', fixed: checked here against the generated sys, where the crate compiles
// (the target); the host tests check them against the headers' text.
const _: () = {
    assert!(Decision::Accept.raw().0 as u32 == sys::DEVUI_OTA_ACCEPT);
    assert!(Decision::Defer { retry_after_ms: 0 }.raw().0 as u32 == sys::DEVUI_OTA_DEFER);
    assert!(Decision::Refuse.raw().0 as u32 == sys::DEVUI_OTA_REFUSE);
    assert!(Ready::RestartNow.raw() as u32 == sys::DEVUI_OTA_RESTART_NOW);
    assert!(Ready::RestartLater.raw() as u32 == sys::DEVUI_OTA_RESTART_LATER);
    assert!(matches!(Phase::from_raw(sys::devui_ota_phase_t_DEVUI_OTA_IDLE), Phase::Idle));
    assert!(matches!(Phase::from_raw(sys::devui_ota_phase_t_DEVUI_OTA_DOWNLOADING), Phase::Downloading));
    assert!(matches!(Phase::from_raw(sys::devui_ota_phase_t_DEVUI_OTA_PROMOTED), Phase::Promoted));
    assert!(matches!(Phase::from_raw(sys::devui_ota_phase_t_DEVUI_OTA_CONFIRMING), Phase::Confirming));
    assert!(matches!(Mode::from_raw(sys::DEVUI_FW_MODE_URL as u8), Mode::Url));
    assert!(matches!(Mode::from_raw(sys::DEVUI_FW_MODE_CHANNEL as u8), Mode::Channel));
    assert!(VERSION_MAX as u32 == sys::DEVUI_FW_VERSION_MAX);
    assert!(ATTACHMENTS_MAX as u32 == sys::DEVUI_FW_ATTACH_MAX);
    assert!(ATTACHMENT_NAME_MAX as u32 == sys::DEVUI_FW_ATTACH_NAME_MAX);
};

/// The options of [`begin`] (`devui_ota_options_t`); `Default` is the C's `{0}`.
#[derive(Debug, Clone, Copy, Default)]
pub struct Options {
    /// The product's Ed25519 firmware keys (the portal's "Public key (hex)", as bytes), in the ring's order, 1 to 4.
    /// The board takes only releases signed by one of them. `None`: the ring of the sdkconfig,
    /// `CONFIG_DEVUI_OTA_KEY_1..4`.
    pub keys: Option<&'static [[u8; 32]]>,
    /// How long the new image stays up after its first HELLO_ACK before it confirms itself; 0: 60 s.
    pub confirm_ms: u32,
    /// How long after the boot the new image waits for a HELLO_ACK before the SDK goes back to the image before; 0:
    /// `CONFIG_DEVUI_OTA_CONFIRM_DEADLINE_S` (10 min).
    pub confirm_deadline_ms: u32,
    /// Also the channel mode (the bytes over the SDK's connection); false: the URL mode only.
    pub channel: bool,
    /// The channel mode's credit, in bytes, of each request; 0: the SDK's.
    pub window: u32,
    /// The channel mode only: no second TLS session is ever opened (for a board without the heap for it); implies
    /// `channel`.
    pub channel_only: bool,
}

/// `devui_ota_begin`'s result (`esp_err_t`) as the binding's [`Error`].
fn check(code: i32) -> Result<()> {
    devui::check(code)
}

/// What the C's ctx points to: the hooks and, with [`begin_with`], the destination of the attachments.
struct Ctx {
    hooks: Hooks,
    dest: Option<DestCell>,
}

/// ctx as the Ctx begin leaked for the C, alive for good
unsafe fn ctx_of<'a>(ctx: *mut c_void) -> &'a Ctx {
    // SAFETY: the caller's: ctx came from begin's Box::into_raw, never freed once the C took it
    unsafe { &*ctx.cast::<Ctx>() }
}

unsafe extern "C" fn on_offer(ctx: *mut c_void, offer: *const sys::devui_fw_offer_t, retry: *mut u32) -> i32 {
    // SAFETY: ctx is the Ctx begin leaked for the C, alive for good; offer is valid during the call
    let (h, o) = unsafe { (&ctx_of(ctx).hooks, &*offer) };
    let version = o.version.map(|c| c as u8);
    let offer = Offer::from_parts(o.release, o.mode, o.size, &o.sha256, o.security_version, &o.key_id, &version, o.version_len)
        .with_attachments(o.n_attach);
    let (answer, after) = h.offer(&offer);
    if after != 0 && !retry.is_null() {
        // SAFETY: the C's out parameter, valid during the call
        unsafe { *retry = after };
    }
    answer
}

unsafe extern "C" fn on_ready(ctx: *mut c_void, release: u32) -> i32 {
    // SAFETY: as on_offer
    unsafe { &ctx_of(ctx).hooks }.ready(release)
}

unsafe extern "C" fn is_healthy(ctx: *mut c_void) -> bool {
    // SAFETY: as on_offer
    unsafe { &ctx_of(ctx).hooks }.healthy()
}

/// The C's devui_ota_ax_info_t as the app's AttachmentInfo
fn info_of(a: &sys::devui_ota_ax_info_t) -> AttachmentInfo {
    let name = a.name.map(|c| c as u8);
    let version = a.version.map(|c| c as u8);
    AttachmentInfo::from_parts(&name, &version, a.size, &a.sha256, a.release)
}

/// the destination of ctx (only set when the C has these hooks)
unsafe fn dest_of<'a>(ctx: *mut c_void) -> &'a DestCell {
    // SAFETY: the caller's; the C calls the ax_* hooks only when begin_with set them, with a destination
    unsafe { ctx_of(ctx).dest.as_ref().unwrap_unchecked() }
}

unsafe extern "C" fn ax_capacity(ctx: *mut c_void, name: *const core::ffi::c_char) -> u32 {
    // SAFETY: as on_offer; name is the C's NUL-terminated attachment name, valid during the call
    let (d, name) = unsafe { (dest_of(ctx), core::ffi::CStr::from_ptr(name)) };
    match name.to_str() {
        Ok(n) => d.with(|d| d.capacity(n)),
        Err(_) => 0,
    }
}

unsafe extern "C" fn ax_have(ctx: *mut c_void, a: *const sys::devui_ota_ax_info_t) -> bool {
    // SAFETY: as on_offer; a is valid during the call
    let (d, a) = unsafe { (dest_of(ctx), info_of(&*a)) };
    d.with(|d| d.have(&a))
}

unsafe extern "C" fn ax_begin(ctx: *mut c_void, a: *const sys::devui_ota_ax_info_t) -> i32 {
    // SAFETY: as ax_have
    let (d, a) = unsafe { (dest_of(ctx), info_of(&*a)) };
    dest_code(d.with(|d| d.begin(&a)))
}

unsafe extern "C" fn ax_write(ctx: *mut c_void, offset: u32, data: *const u8, n: usize) -> i32 {
    // SAFETY: as on_offer; data holds n bytes during the call
    let (d, data) = unsafe { (dest_of(ctx), core::slice::from_raw_parts(data, n)) };
    dest_code(d.with(|d| d.write(offset, data)))
}

unsafe extern "C" fn ax_end(ctx: *mut c_void, ok: bool) -> i32 {
    // SAFETY: as on_offer
    let d = unsafe { dest_of(ctx) };
    dest_code(d.with(|d| d.end(ok)))
}

/// Reads the OTA's state from the NVS, looks at the boot (an OTA interrupted, the new image waiting for its
/// confirmation, the image before running again after a reversion) and hands the SDK's connection the hooks
/// (`devui_ota_begin`). Once, after `nvs_flash_init` (esp-idf-svc's `EspDefaultNvsPartition::take`) and before
/// [`devui::start`]. The hooks live for good once it says `Ok`; with `Err` they are dropped and never called.
///
/// [`Error::VersionMismatch`] the C library is not the version this crate was generated from (the C is not called);
/// [`Error::InvalidArg`] no keys (none passed and none in the sdkconfig) or more than 4; [`Error::InvalidState`]
/// called twice; [`Error::NotFound`] no OTA slot in the partition table; [`Error::Fail`] the NVS does not open.
pub fn begin(opt: &Options, hooks: Hooks) -> Result<()> {
    start(opt, hooks, None)
}

/// [`begin`], and the attachments of a release go to `dest` as they come instead of a partition (1.8.0;
/// `CONFIG_DEVUI_OTA_ATTACHMENTS=y`; `docs/ota.md`, "O anexo entregue ao app"): the coprocessor's firmware written
/// straight into the coprocessor, with nothing kept in this chip's flash. The names `dest` answers with
/// [`Destination::capacity`] 0 still go to their partitions. [`Error::NotSupported`] with the option off or the
/// channel mode only.
pub fn begin_with(opt: &Options, hooks: Hooks, dest: Box<dyn Destination>) -> Result<()> {
    start(opt, hooks, Some(DestCell::new(dest)))
}

fn start(opt: &Options, hooks: Hooks, dest: Option<DestCell>) -> Result<()> {
    if devui::c_version() != DEVUI_BINDING_SDK_VERSION {
        return Err(Error::VersionMismatch);
    }
    let (keys, n_keys) = match opt.keys {
        Some(k) if k.len() > usize::from(u8::MAX) => return Err(Error::InvalidArg),
        Some(k) => (k.as_ptr(), k.len() as u8),
        None => (core::ptr::null(), 0),
    };
    let has = (hooks.on_offer.is_some(), hooks.on_ready.is_some(), hooks.is_healthy.is_some());
    // the C keeps the context for good once it says OK; a NULL hook is the C's default
    let has_dest = dest.is_some();
    let ctx = Box::into_raw(Box::new(Ctx { hooks, dest }));
    let o = sys::devui_ota_options_t {
        keys,
        n_keys,
        hooks: sys::devui_ota_hooks_t {
            on_offer: if has.0 { Some(on_offer) } else { None },
            on_ready: if has.1 { Some(on_ready) } else { None },
            is_healthy: if has.2 { Some(is_healthy) } else { None },
            ctx: ctx.cast(),
            ax_capacity: if has_dest { Some(ax_capacity) } else { None },
            ax_have: if has_dest { Some(ax_have) } else { None },
            ax_begin: if has_dest { Some(ax_begin) } else { None },
            ax_write: if has_dest { Some(ax_write) } else { None },
            ax_end: if has_dest { Some(ax_end) } else { None },
        },
        confirm_ms: opt.confirm_ms,
        confirm_deadline_ms: opt.confirm_deadline_ms,
        channel: opt.channel,
        window: opt.window,
        channel_only: opt.channel_only,
        // the channel mode's stall (SDK 1.23.0) comes from the sdkconfig, CONFIG_DEVUI_OTA_STALL_S: a field more in
        // Options would break the frozen v1 API (a struct built by a literal)
        stall_ms: 0,
    };
    // SAFETY: the C copies the options; keys is 'static and ctx outlives it once taken
    let r = check(unsafe { sys::devui_ota_begin(&o) });
    if r.is_err() {
        // SAFETY: the C refused it, so it never calls a hook with it
        drop(unsafe { Box::from_raw(ctx) });
    }
    r
}

/// Restarts into the image verified and promoted (`devui_ota_restart_now`), after [`Hooks::on_ready`] answered
/// [`Ready::RestartLater`]. [`Error::InvalidState`] when none waits.
pub fn restart_now() -> Result<()> {
    check(unsafe { sys::devui_ota_restart_now() })
}

/// Where the update is (`devui_ota_state`).
pub fn state() -> Phase {
    Phase::from_raw(unsafe { sys::devui_ota_state() })
}

/// The progress for a screen (`devui_ota_progress`): any task, as often as the screen redraws; before [`begin`], all 0.
pub fn progress() -> Progress {
    let mut p = sys::devui_ota_progress_t { phase: 0, release: 0, received: 0, total: 0, percent: 0 };
    // SAFETY: the C fills the struct
    unsafe { sys::devui_ota_progress(&mut p) };
    Progress {
        phase: Phase::from_raw(p.phase),
        release: p.release,
        received: p.received,
        total: p.total,
        percent: p.percent,
    }
}

/// The app confirms the image running itself (`esp_ota_mark_app_valid_cancel_rollback`), by its own rules (up 60 s,
/// healthy), with no need of the cloud: for a device that may stay offline past [`Options::confirm_deadline_ms`]. A
/// valid image counts as applied (the SDK raises the floor and tells the cloud `aplicada` at the next connection) and
/// is never reverted by the SDK. Harmless on an image already valid. [`Error::Esp`] the IDF's error.
pub fn mark_valid() -> Result<()> {
    check(unsafe { esp_idf_sys::esp_ota_mark_app_valid_cancel_rollback() })
}

/// An attachment of the release (1.7.0; `docs/ota.md`, "Anexos da release"): the image the SDK wrote and checked in a
/// data partition before the app's (the coprocessor's firmware), from the offset 0 of [`Attachment::partition`],
/// [`Attachment::size`] bytes. What to do with it (flash the coprocessor) is the app's.
#[derive(Debug, Clone, Copy)]
#[non_exhaustive]
pub struct Attachment {
    /// The data partition that holds it (`<name>_0`, `<name>_1` or `<name>`), for `esp_partition_read` or
    /// `esp_partition_mmap`.
    pub partition: &'static esp_idf_sys::esp_partition_t,
    pub size: u32,
    pub sha256: [u8; 32],
    /// The release whose signed header brought it (an earlier one when the image did not change since).
    pub release: u32,
    version: [u8; VERSION_MAX + 1],
}

impl Attachment {
    /// The attachment's version, as published (`--attach c6:1.2.0:...`).
    pub fn version(&self) -> &str {
        model::nul_text(&self.version)
    }
}

/// The attachment `name` of the image running kept in a partition (`devui_ota_attachment`;
/// `CONFIG_DEVUI_OTA_ATTACHMENTS=y`), by the record of its release: the one just promoted while it waits for its
/// confirmation, else the one confirmed; after a reversion, the image before finds its own. Update the coprocessor only
/// after the new image confirmed itself (1.8.0: a coprocessor that restarts the host, as the ESP-Hosted after its
/// activate, would otherwise cut the confirmation and revert it).
///
/// `Ok(None)`: an image flashed by cable (no release), a release without it, or no partition holding it any more (the
/// app uses what it has: the image built in, say). [`Error::InvalidArg`] a name out of the rule
/// ([`attachment_name_ok`]); [`Error::InvalidState`] before [`begin`]; [`Error::NotSupported`] with the option off.
pub fn attachment(name: &str) -> Result<Option<Attachment>> {
    if !attachment_name_ok(name) {
        return Err(Error::InvalidArg);
    }
    let mut c = [0u8; ATTACHMENT_NAME_MAX + 1];
    c[..name.len()].copy_from_slice(name.as_bytes());
    let mut a = core::mem::MaybeUninit::<sys::devui_ota_attachment_t>::zeroed();
    // SAFETY: c is NUL-terminated (the name has no 0, checked); the C fills a
    let r = unsafe { sys::devui_ota_attachment(c.as_ptr().cast(), a.as_mut_ptr()) };
    if r == esp_idf_sys::ESP_ERR_NOT_FOUND as i32 {
        return Ok(None);
    }
    check(r)?;
    // SAFETY: the C filled it with ESP_OK
    let a = unsafe { a.assume_init() };
    // SAFETY: with ESP_OK the partition is one of the table's, alive for good
    let Some(partition) = (unsafe { a.partition.as_ref() }) else {
        return Ok(None);
    };
    let mut version = [0u8; VERSION_MAX + 1];
    for (d, s) in version.iter_mut().zip(a.version.iter()) {
        *d = *s as u8;
    }
    Ok(Some(Attachment { partition, size: a.size, sha256: a.sha256, release: a.release, version }))
}

/// The record of the attachment `name` (`devui_ota_attachment_info`, 1.8.0), whether a partition or the
/// [`Destination`] took it. `before` false: the image running (a release that did not bring it keeps the one before,
/// with its older release); `before` true: the release confirmed before the image running (while the new image waits
/// for its confirmation, the confirmed one), the one to go back to (none when that image was flashed by cable). In
/// the record means the destination's `end(true)` answered `Ok`, or its `have` said it already held the image.
///
/// `Ok(None)`: an image flashed by cable, no such release, or none of that name. [`Error::InvalidArg`] a name out of
/// the rule; [`Error::InvalidState`] before [`begin`]; [`Error::NotSupported`] with the option off.
pub fn attachment_info(name: &str, before: bool) -> Result<Option<AttachmentInfo>> {
    if !attachment_name_ok(name) {
        return Err(Error::InvalidArg);
    }
    let mut c = [0u8; ATTACHMENT_NAME_MAX + 1];
    c[..name.len()].copy_from_slice(name.as_bytes());
    let mut a = core::mem::MaybeUninit::<sys::devui_ota_ax_info_t>::zeroed();
    // SAFETY: c is NUL-terminated (the name has no 0, checked); the C fills a
    let r = unsafe { sys::devui_ota_attachment_info(c.as_ptr().cast(), before, a.as_mut_ptr()) };
    if r == esp_idf_sys::ESP_ERR_NOT_FOUND as i32 {
        return Ok(None);
    }
    check(r)?;
    // SAFETY: zeroed, then filled by the C with ESP_OK
    Ok(Some(info_of(unsafe { &a.assume_init() })))
}

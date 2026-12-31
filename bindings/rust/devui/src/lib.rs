//! ThingFace SDK (devui.1) for Rust on ESP-IDF: the internal binding of the F1 (F1 T3.1, scope §6.2, D2).
//!
//! The C SDK is the SDK: this crate builds it as an extra component of the ESP-IDF build of `esp-idf-sys` and wraps
//! its functions (the twelve of the frozen v1 and most of those added since; the contract is the comment of each one in
//! `devui.h`) in a thin safe layer:
//! results instead of codes, slices and `&'static CStr` instead of pointers, closures instead of C callbacks. Nothing
//! of the protocol lives here.
//!
//! [`sys`] is generated from `devui.h` by `bindings/rust/gen` and carries a version mark. The build script fails when
//! the headers changed after the generation, and [`start`] refuses to run a C library of another version than the one
//! the binding was generated from ([`Error::VersionMismatch`]): the lesson of the "old C" (scope §17).
//!
//! The simple database (`devui_db_*`, P82) is the module [`db`], since 1.5.0, and the alarms on the phones
//! (`devui_alarms_*`, P96) the module [`alarms`]. A board by its schema (`devui schema`), with its
//! state and its actions both ways, is the module [`thing`].
//!
//! What it does not wrap yet, of the C functions added after the first twelve: the local password
//! (`devui_local_secret`, `devui_local_secret_renew`), the owner account's
//! preferences (`devui_get_prefs`; the `DEVUI_EV_PREFS` event comes as [`Event::Other`]) and the vault mode
//! (`devui_vault_psk_text`, `devui_vault_reset`, `devui_vault_enroll`). [`start`] passes `vault: false` (the vault off,
//! as an app of before it), `manual_tz: false` (the SDK applies the account's time zone to `TZ`, as the C does by
//! default) and no `provision_token` (the device pairs by its code). A firmware that needs them calls the C through
//! [`sys`].

#![no_std]

extern crate alloc;

use alloc::boxed::Box;
use alloc::string::String;
use core::ffi::{c_void, CStr};
use core::sync::atomic::{AtomicUsize, Ordering};

pub mod alarms;
pub mod db;
mod retire;
#[allow(unknown_lints, unnecessary_transmutes)] // bindgen's, of its bit fields
pub mod sys;
pub mod thing;

pub use sys::{DEVUI_BINDING_HEADERS_SHA256, DEVUI_BINDING_SDK_VERSION};

/// `send` to every open session (broadcast).
pub const ALL: u16 = sys::DEVUI_ALL as u16;
/// Flags of [`send`] and of [`Message::flags`]: the data is UTF-8 text (JSON, for the lib); without it, bytes.
pub const TEXT: u32 = sys::DEVUI_TEXT;
/// Flag of [`send`]: the data is the device's whole state (D20); the page sees `meta.state`.
pub const STATE: u32 = sys::DEVUI_STATE;
/// [`Config::options`]: the cloud delivers the DATA of reader sessions too (D19).
pub const OPT_READER_DATA: u32 = sys::DEVUI_OPT_READER_DATA;
/// [`Config::options`]: the app handles [`Event::OwnerChanged`] (it erases there what it keeps of the old owner), so
/// the portal no longer recommends a factory reset before a transfer (F2, spec §13b.1, DP22).
pub const OPT_OWNER_EVENT: u32 = sys::DEVUI_OPT_OWNER_EVENT;
/// [`Config::options`]: the app hears [`Event::Phone`], what happened on the phones (P96).
pub const OPT_PHONE: u32 = sys::DEVUI_OPT_PHONE;

/// The errors of `devui.h` (its table), one per code. [`Error::VersionMismatch`] is the binding's own.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Error {
    /// ESP_ERR_INVALID_ARG: a session out of 1..0x7FFF, an unknown option bit, reply to what is not a request.
    InvalidArg,
    /// ESP_ERR_INVALID_STATE: not now (stopped, already running, `send` offline, no button window, no entropy source).
    InvalidState,
    /// ESP_ERR_NO_MEM: the send queue is full (wait for [`Event::TxReady`]), or no memory at start.
    NoMem,
    /// ESP_ERR_INVALID_SIZE: above the largest message.
    InvalidSize,
    /// ESP_ERR_NOT_FOUND: no such session open.
    NotFound,
    /// ESP_ERR_NOT_SUPPORTED: a feature of a later phase (`local`, a reserved field).
    NotSupported,
    /// ESP_ERR_TIMEOUT: the SDK's task did not take the call in time (a bug).
    Timeout,
    /// ESP_FAIL: `start` could not set up its key, its storage or its task (its stack out of the DRAM included).
    Fail,
    /// DEVUI_ERR_OVER_QUOTA: above the plan's quota; the next send in a moment goes through.
    OverQuota,
    /// DEVUI_ERR_HAS_OWNER: `pair_begin` on a device that has an owner.
    HasOwner,
    /// DEVUI_ERR_STALE_REQUEST: `reply` to a request of a connection that ended (offline, or reconnected since).
    /// Nothing was sent, and never will be: drop the answer (the page already failed the request with OFFLINE).
    StaleRequest,
    /// DEVUI_ERR_DB_LIMIT: 4 requests of [`db`] wait for their answer (the cloud's `limite`, said at once, with nothing
    /// sent); one's callback frees one. Added in 1.5.0.
    DbLimit,
    /// The C library linked is not the version the binding was generated from ([`c_version`] against
    /// [`DEVUI_BINDING_SDK_VERSION`]): an old C, or an old binding. `start` refuses to run it.
    VersionMismatch,
    /// Another code of the ESP-IDF, passed on (an NVS error from `start`, for one).
    Esp(i32),
}

/// The result of the binding's functions: one [`Error`] per code of `devui.h`.
pub type Result<T> = core::result::Result<T, Error>;

/// A code of the C (`devui_err_t`, an `esp_err_t`) as the binding's [`Result`]: one [`Error`] per code of `devui.h`.
/// Public since 1.6.0, for the crates beside this one (`devui-ota`).
pub fn check(code: sys::devui_err_t) -> Result<()> {
    const OK: i32 = esp_idf_sys::ESP_OK as i32;
    const FAIL: i32 = esp_idf_sys::ESP_FAIL as i32;
    const NO_MEM: i32 = esp_idf_sys::ESP_ERR_NO_MEM as i32;
    const INVALID_ARG: i32 = esp_idf_sys::ESP_ERR_INVALID_ARG as i32;
    const INVALID_STATE: i32 = esp_idf_sys::ESP_ERR_INVALID_STATE as i32;
    const INVALID_SIZE: i32 = esp_idf_sys::ESP_ERR_INVALID_SIZE as i32;
    const NOT_FOUND: i32 = esp_idf_sys::ESP_ERR_NOT_FOUND as i32;
    const NOT_SUPPORTED: i32 = esp_idf_sys::ESP_ERR_NOT_SUPPORTED as i32;
    const TIMEOUT: i32 = esp_idf_sys::ESP_ERR_TIMEOUT as i32;
    const OVER_QUOTA: i32 = sys::DEVUI_ERR_OVER_QUOTA as i32;
    const HAS_OWNER: i32 = sys::DEVUI_ERR_HAS_OWNER as i32;
    const STALE_REQUEST: i32 = sys::DEVUI_ERR_STALE_REQUEST as i32;
    const DB_LIMIT: i32 = sys::DEVUI_ERR_DB_LIMIT as i32;
    Err(match code {
        OK => return Ok(()),
        FAIL => Error::Fail,
        NO_MEM => Error::NoMem,
        INVALID_ARG => Error::InvalidArg,
        INVALID_STATE => Error::InvalidState,
        INVALID_SIZE => Error::InvalidSize,
        NOT_FOUND => Error::NotFound,
        NOT_SUPPORTED => Error::NotSupported,
        TIMEOUT => Error::Timeout,
        OVER_QUOTA => Error::OverQuota,
        HAS_OWNER => Error::HasOwner,
        STALE_REQUEST => Error::StaleRequest,
        DB_LIMIT => Error::DbLimit,
        other => Error::Esp(other),
    })
}

/// The role of a session (D19).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Role {
    Owner,
    Operator,
    Reader,
    /// A value a later SDK may add.
    Other(u8),
}

impl Role {
    fn from_raw(r: u8) -> Role {
        match r {
            1 => Role::Owner,
            2 => Role::Operator,
            3 => Role::Reader,
            o => Role::Other(o),
        }
    }
}

/// Who opened a session (`DEVUI_SESSION_*` of `devui.h`, the SESSION_KIND of the spec; F3 B18): a person's tab, or a
/// call of the cloud's HTTP API with a device key the owner made. The SDK serves the API always (decision A12): a
/// firmware that serves only people refuses every kind but [`SessionKind::Browser`] (docs/api-de-dispositivos.md).
/// Added in the F3, in [`Event::SessionOpen`] and [`SessionInfo`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum SessionKind {
    /// A person's tab, in the portal or the product's page (`DEVUI_SESSION_BROWSER`, 0).
    Browser,
    /// A call of `POST /v1/devices/{id}/messages` (`DEVUI_SESSION_API`, 2): a session that lives for one request,
    /// with the key's role and a pseudonym of the key, never a person's.
    Api,
    /// Another device, by a link its owner made ([`call`] on that device; `DEVUI_SESSION_DEVICE`, 3; F3 B18 stage 4):
    /// a session that lives for one request, with the link's role and a pseudonym of the link's own.
    Device,
    /// A value a later SDK may add: not a person's tab either.
    Other(u8),
}

impl SessionKind {
    const fn from_raw(k: u8) -> SessionKind {
        match k as u32 {
            sys::DEVUI_SESSION_BROWSER => SessionKind::Browser,
            sys::DEVUI_SESSION_API => SessionKind::Api,
            sys::DEVUI_SESSION_DEVICE => SessionKind::Device,
            _ => SessionKind::Other(k),
        }
    }
}

// The values are the spec's, fixed (devui.h): checked where the binding compiles, the target (the crate needs the
// ESP-IDF, so it has no host test).
const _: () = {
    assert!(matches!(SessionKind::from_raw(0), SessionKind::Browser));
    assert!(matches!(SessionKind::from_raw(2), SessionKind::Api));
    assert!(matches!(SessionKind::from_raw(3), SessionKind::Device));
    assert!(matches!(SessionKind::from_raw(1), SessionKind::Other(1)));
};

/// The configuration of [`start`]. The C keeps the pointers, so everything it points to is `'static`.
#[derive(Clone, Copy)]
pub struct Config {
    /// The UI: the DVU1 container and its manifest (tools/devui_pack.py). `None`: the one of `devui_add_bundle` in a
    /// C component, when there is one, or no UI.
    pub bundle: Option<(&'static [u8], &'static [u8])>,
    /// The bundle's signature, the 72 bytes `devui_pack.py --sign-key` writes next to it (`bundle.sig`; F3 T4.2, spec
    /// §13c.4), sent in the HELLO for the cloud to check with the product's keys. `None`: no signature (or, with
    /// `bundle` None, the one of `devui_add_bundle` when the build signed it).
    pub bundle_sig: Option<&'static [u8; 72]>,
    /// Optional: the product's public key (scope §8.2).
    pub project_key: Option<&'static CStr>,
    /// Optional: the app's version, sent in the HELLO (shown at pairing).
    pub fw_version: Option<&'static CStr>,
    /// `OPT_*` (D19).
    pub options: u32,
    /// Without a radio on, the ADC must be paused around the SDK's random draws (scope §6.12): called with `true`,
    /// then `false`, from the SDK's task. `None`: no such source.
    pub adc_hold: Option<fn(bool)>,
    /// The SDK's task in the Task WDT (off by default).
    pub task_wdt: bool,
    /// Tests and self-host only: the gateway (as in its certificate), its port and its roots (PEM).
    pub host: &'static CStr,
    pub port: u16,
    pub ca_pem: Option<&'static CStr>,
}

impl Default for Config {
    /// The endpoint of the build's trust profile, as `DEVUI_CONFIG_DEFAULT()` in C: `gw-v1.thingface.com:443` in a
    /// release build, the default of the menuconfig and the only one the C takes there; the host and the port of the
    /// menuconfig in a development build (CONFIG_DEVUI_TRUST_DEV) and in a test or self-host one
    /// (CONFIG_DEVUI_ENDPOINT_TEST).
    fn default() -> Self {
        Config {
            bundle: None,
            bundle_sig: None,
            project_key: None,
            fw_version: None,
            options: 0,
            adc_hold: None,
            task_wdt: false,
            host: HOST,
            port: PORT as u16,
            ca_pem: None,
        }
    }
}

#[cfg(devui_trust = "release")]
use sys::{DEVUI_RELEASE_HOST as HOST_Z, DEVUI_RELEASE_PORT as PORT};
#[cfg(devui_trust = "dev")]
use esp_idf_sys::{CONFIG_DEVUI_DEV_HOST as HOST_Z, CONFIG_DEVUI_DEV_PORT as PORT};
#[cfg(devui_trust = "test")]
use esp_idf_sys::{CONFIG_DEVUI_ENDPOINT_HOST as HOST_Z, CONFIG_DEVUI_ENDPOINT_PORT as PORT};

const HOST: &CStr = match CStr::from_bytes_with_nul(HOST_Z) {
    Ok(host) => host,
    Err(_) => panic!("the endpoint's host has a NUL inside"),
};

/// Only the product's key, and the rest as it is by default: `casa::begin(c"pk_...")` ([`thing`]).
impl From<&'static CStr> for Config {
    fn from(project_key: &'static CStr) -> Self {
        Config { project_key: Some(project_key), ..Config::default() }
    }
}

static ADC_HOLD: AtomicUsize = AtomicUsize::new(0);

unsafe extern "C" fn adc_hold_trampoline(hold: bool, _ctx: *mut c_void) {
    let f = ADC_HOLD.load(Ordering::Acquire);
    if f != 0 {
        // SAFETY: only `start` stores here, and only a `fn(bool)`
        let f: fn(bool) = unsafe { core::mem::transmute::<usize, fn(bool)>(f) };
        f(hold);
    }
}

fn opt_ptr(s: Option<&'static CStr>) -> *const core::ffi::c_char {
    s.map_or(core::ptr::null(), CStr::as_ptr)
}

/// The version the C library was built as (`devui_version()`), the one its HELLO announces.
pub fn c_version() -> &'static str {
    // SAFETY: devui_version returns a static NUL-terminated ASCII string
    unsafe { CStr::from_ptr(sys::devui_version()) }.to_str().unwrap_or("?")
}

/// 1. Creates or loads the key and starts connecting (`devui_start`). First, the C library must be the version the
/// binding was generated from: [`Error::VersionMismatch`] otherwise, and the C is never called.
pub fn start(cfg: &Config) -> Result<()> {
    // SAFETY: the C copies the config; what it points to is 'static
    with_config(cfg, |c| unsafe { sys::devui_start(c) })
}

/// The configuration as the C has it, during `start`: [`start`]'s, or the `begin` of a schema ([`thing`]).
pub(crate) fn with_config(cfg: &Config, start: impl FnOnce(&sys::devui_config_t) -> sys::devui_err_t) -> Result<()> {
    if c_version() != DEVUI_BINDING_SDK_VERSION {
        return Err(Error::VersionMismatch);
    }
    let (bundle, bundle_size, manifest, manifest_size) = match cfg.bundle {
        Some((b, m)) => (b.as_ptr(), b.len(), m.as_ptr(), m.len()),
        None => (core::ptr::null(), 0, core::ptr::null(), 0),
    };
    // the SDK's task calls the hook through ADC_HOLD: on a refused start (already running, a bad config) the one of
    // the SDK that runs is put back
    let before = cfg.adc_hold.map(|f| ADC_HOLD.swap(f as usize, Ordering::AcqRel));
    let c = sys::devui_config_t {
        bundle,
        bundle_size,
        manifest,
        manifest_size,
        project_key: opt_ptr(cfg.project_key),
        fw_version: opt_ptr(cfg.fw_version),
        options: cfg.options,
        adc_hold: cfg.adc_hold.map(|_| adc_hold_trampoline as unsafe extern "C" fn(bool, *mut c_void)),
        adc_ctx: core::ptr::null_mut(),
        task_wdt: cfg.task_wdt,
        provision_token: core::ptr::null(),
        bundle_sig: cfg.bundle_sig.map_or(core::ptr::null(), |s| s.as_ptr()),
        bundle_sig_size: cfg.bundle_sig.map_or(0, |s| s.len()),
        host: cfg.host.as_ptr(),
        port: cfg.port,
        ca_pem: opt_ptr(cfg.ca_pem),
        // the vault mode (F3 T8.2) is not in the binding yet (P79 §12): off, as an app of before it
        vault: false,
        // the owner account's time zone (P83): the SDK applies it to TZ, as in C by default; the preferences are not in
        // the binding yet
        manual_tz: false,
        // the board flashed with another product's firmware (P89): reset by the SDK, as in C by default; keeping it is not
        // in the binding yet
        keep_on_product_change: false,
    };
    let r = check(start(&c));
    if let (Err(_), Some(b)) = (r, before) {
        ADC_HOLD.store(b, Ordering::Release);
    }
    r
}

/// 2. Closes the connection and stops the SDK (the key stays).
pub fn stop() -> Result<()> {
    check(unsafe { sys::devui_stop() })
}

/// A message from a page, valid during the callback only (as in C): copy what is needed.
pub struct Message<'a> {
    raw: &'a sys::devui_msg_t,
}

impl Message<'_> {
    /// The tab's session (1..0x7FFF): [`send`] to it answers that tab only.
    pub fn session(&self) -> u16 {
        self.raw.session
    }
    /// Per connection: valid on the connection [`Message::conn`] only; [`Message::reply`] uses it.
    pub fn id(&self) -> u32 {
        self.raw.id
    }
    /// The connection the message came on: a number the SDK counts at each connection, never 0. `reply` refuses a
    /// request of another one ([`Error::StaleRequest`]).
    pub fn conn(&self) -> u32 {
        self.raw.conn
    }
    /// `TEXT`, and the bits [`Message::is_request`] and [`Message::wants_ack`] read.
    pub fn flags(&self) -> u8 {
        self.raw.flags
    }
    /// The message's bytes, valid during the callback only (as in C): copy what is needed.
    pub fn data(&self) -> &[u8] {
        if self.raw.data.is_null() || self.raw.len == 0 {
            return &[];
        }
        // SAFETY: the C hands data and len valid during the callback, which outlives &self
        unsafe { core::slice::from_raw_parts(self.raw.data, self.raw.len) }
    }
    /// The data as text, when the page sent text that is valid UTF-8.
    pub fn text(&self) -> Option<&str> {
        if u32::from(self.raw.flags) & TEXT == 0 {
            return None;
        }
        core::str::from_utf8(self.data()).ok()
    }
    /// The page asked: answer with [`Message::reply`] (or later, with [`Message::request`]).
    pub fn is_request(&self) -> bool {
        u32::from(self.raw.flags) & sys::DEVUI_REQUEST != 0
    }
    /// The cloud wants an ACK, which the SDK sends when the callback returns.
    pub fn wants_ack(&self) -> bool {
        u32::from(self.raw.flags) & sys::DEVUI_ACK_REQ != 0
    }
    /// 6. The answer to this request, to the tab that asked only (`devui_reply`); [`Error::StaleRequest`] when its
    /// connection ended.
    pub fn reply(&self, data: &[u8]) -> Result<()> {
        check(unsafe { sys::devui_reply(self.raw, data.as_ptr().cast(), data.len()) })
    }
    /// [`Message::reply`], to a request the device did nothing for, only read (`devui_reply_read_only`): the cloud keeps
    /// no record of that call. Never for a request that did something.
    pub fn reply_read_only(&self, data: &[u8]) -> Result<()> {
        check(unsafe { sys::devui_reply_read_only(self.raw, data.as_ptr().cast(), data.len()) })
    }
    /// What `reply` needs, to answer after the callback.
    pub fn request(&self) -> Request {
        Request { session: self.raw.session, id: self.raw.id, flags: self.raw.flags, conn: self.raw.conn }
    }
}

/// A request kept after its callback (session, id, flags and the connection it came on; `devui.h` §6). Take it from
/// [`Message::request`]: the request is answered only on its own connection.
#[derive(Debug, Clone, Copy)]
pub struct Request {
    pub session: u16,
    pub id: u32,
    pub flags: u8,
    pub conn: u32,
}

impl Request {
    fn raw(&self) -> sys::devui_msg_t {
        sys::devui_msg_t {
            session: self.session,
            id: self.id,
            flags: self.flags,
            conn: self.conn,
            data: core::ptr::null(),
            len: 0,
        }
    }
}

/// 6. The answer to a request kept with [`Message::request`]; [`Error::StaleRequest`], with nothing sent, when the
/// connection it came on ended (offline, or online again on a new one): its id would name another request.
pub fn reply(req: &Request, data: &[u8]) -> Result<()> {
    check(unsafe { sys::devui_reply(&req.raw(), data.as_ptr().cast(), data.len()) })
}

/// [`reply`], to a request the device did nothing for, only read ([`Message::reply_read_only`]).
pub fn reply_read_only(req: &Request, data: &[u8]) -> Result<()> {
    check(unsafe { sys::devui_reply_read_only(&req.raw(), data.as_ptr().cast(), data.len()) })
}

/// Why the connection ended ([`Event::Offline`]; `devui_offline_reason_t`, F1 T3.4): the first cause the SDK saw.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum OfflineReason {
    /// A cause this SDK did not see.
    Unknown,
    /// The Wi-Fi fell, or the connection dropped with no close frame (TCP, TLS).
    Network,
    /// The cloud closed it (the close code says why).
    Cloud,
    /// The SDK closed it (the close code says why).
    Device,
    /// No sign of the connection past the ping interval plus the pong timeout.
    Silent,
    /// A send found no room in the socket for 10 s.
    SendStalled,
    /// [`stop`] or [`factory_reset`].
    Stopped,
    /// A value a later SDK adds.
    Other(u8),
}

impl OfflineReason {
    fn from_raw(r: u8) -> OfflineReason {
        match u32::from(r) {
            sys::devui_offline_reason_t_DEVUI_OFFLINE_UNKNOWN => OfflineReason::Unknown,
            sys::devui_offline_reason_t_DEVUI_OFFLINE_NETWORK => OfflineReason::Network,
            sys::devui_offline_reason_t_DEVUI_OFFLINE_CLOUD => OfflineReason::Cloud,
            sys::devui_offline_reason_t_DEVUI_OFFLINE_DEVICE => OfflineReason::Device,
            sys::devui_offline_reason_t_DEVUI_OFFLINE_SILENT => OfflineReason::Silent,
            sys::devui_offline_reason_t_DEVUI_OFFLINE_SEND_STALLED => OfflineReason::SendStalled,
            sys::devui_offline_reason_t_DEVUI_OFFLINE_STOPPED => OfflineReason::Stopped,
            _ => OfflineReason::Other(r),
        }
    }
}

/// An event (scope §6.3), valid during the callback only, its strings included.
#[derive(Debug)]
#[non_exhaustive]
pub enum Event<'a> {
    Online,
    /// Why, and the WebSocket close code received or sent (0 when none).
    Offline { reason: OfflineReason, close_code: u16 },
    /// A tab opened, or a call of the API (`kind`; F3 B18): its session, role and pseudonym (`user`, 8 bytes),
    /// and whether it is a session kept across a reconnection (`reopened`).
    SessionOpen { session: u16, role: Role, reopened: bool, user: Option<&'a [u8; 8]>, kind: SessionKind },
    SessionClose { session: u16 },
    /// The 8 characters (show them as XXXX-XXXX), the pairing page's URL (once the cloud sent its base) and the
    /// seconds left.
    PairCode { code: &'a str, url: Option<&'a str>, ttl_s: u16 },
    PairButton { window_s: u16 },
    Paired,
    Unpaired,
    BundleSynced,
    /// 1 other hash, 2 too large, 3 invalid container, 4 blocked by the cloud, 5 the cloud could not store it now (it
    /// asks for it again, spec §13j).
    BundleRejected { result: u8 },
    TxReady,
    Duplicate,
    ClockSet,
    UpdateAdvised,
    /// The device went to another owner (F2, 1.2): erase what the app keeps of the old owner before the callback
    /// returns, and say so with [`OPT_OWNER_EVENT`]. It may come again for the same change after a fall inside the
    /// callback (`devui.h`). `gen` is the generation of the new ownership, never 0: a number only, compared by
    /// equality.
    OwnerChanged { gen: u32 },
    /// A trust order (F2, 1.2, `devui.h`, spec §13b.6): `event` is what happened (1 applied, 2 pending: the 7 days
    /// start, 3 refused, 4 due, 5 confirmed by the destination, 6 returned: back to the endpoint before, or an
    /// accepted order the NVS could not keep, spent), `kind` the order's (1 MOVE, 2 ROOTS,
    /// 3 KEYS, 4 CANCEL, 5 LIFE; 0 when a refused one did not get through its form), `reason` a refusal's (1 format to
    /// 10 last-root, in the order the SDK checks them; else 0) and `seq` its SEQ. The SDK applies it by itself.
    TrustOrder { event: u8, kind: u8, reason: u8, seq: u32 },
    /// The current pairing code is registered in the cloud (F2, `devui.h`): the cloud's PAIR CODE_ACK of this code came
    /// on this connection (spec devui.1 §6.4, P63). The same fields as [`Event::PairCode`], `ttl_s` being what it has
    /// left. Hand out the code or its URL from here when it must already pair; it comes again at a reconnection's
    /// resend, so forget it at [`Event::Offline`] and at a new [`Event::PairCode`]. Never from a cloud without
    /// CODE_ACK.
    PairCodeAccepted { code: &'a str, url: Option<&'a str>, ttl_s: u16 },
    /// Something happened on a phone (P96), only with [`OPT_PHONE`]: `kind` (1 an alarm rang, 2 it was stopped, 3 snoozed, 4 an
    /// alert was stopped, 5 help was asked for, 6 it ended; ignore the ones you do not know), `alarm` the alarm's id, `at_ms`
    /// when, in ms since 1970 (snoozed: when it rings again; 0: not said), and `user` who, as in [`Event::SessionOpen`]. At
    /// most once.
    #[non_exhaustive]
    Phone { kind: u8, alarm: Option<&'a str>, at_ms: u64, user: Option<&'a [u8; 8]> },
    /// A type a later SDK adds.
    Other(u32),
}

fn cstr_opt<'a>(p: *const core::ffi::c_char) -> Option<&'a str> {
    if p.is_null() {
        return None;
    }
    // SAFETY: a NUL-terminated string of the C, valid during the callback
    unsafe { CStr::from_ptr(p) }.to_str().ok()
}

impl<'a> Event<'a> {
    fn from_raw(e: &'a sys::devui_event_t) -> Event<'a> {
        match e.type_ {
            sys::devui_event_type_t_DEVUI_EV_ONLINE => Event::Online,
            sys::devui_event_type_t_DEVUI_EV_OFFLINE => {
                Event::Offline { reason: OfflineReason::from_raw(e.result), close_code: e.close_code }
            }
            sys::devui_event_type_t_DEVUI_EV_SESSION_OPEN => Event::SessionOpen {
                session: e.session,
                role: Role::from_raw(e.role),
                reopened: e.reopened,
                // SAFETY: 8 bytes of the C when not NULL (devui.h)
                user: if e.user.is_null() { None } else { Some(unsafe { &*(e.user as *const [u8; 8]) }) },
                kind: SessionKind::from_raw(e.session_kind),
            },
            sys::devui_event_type_t_DEVUI_EV_SESSION_CLOSE => Event::SessionClose { session: e.session },
            sys::devui_event_type_t_DEVUI_EV_PAIR_CODE => Event::PairCode {
                code: cstr_opt(e.pair_code).unwrap_or(""),
                url: cstr_opt(e.pair_url),
                ttl_s: e.pair_ttl_s,
            },
            sys::devui_event_type_t_DEVUI_EV_PAIR_BUTTON => Event::PairButton { window_s: e.pair_ttl_s },
            sys::devui_event_type_t_DEVUI_EV_PAIRED => Event::Paired,
            sys::devui_event_type_t_DEVUI_EV_UNPAIRED => Event::Unpaired,
            sys::devui_event_type_t_DEVUI_EV_BUNDLE_SYNCED => Event::BundleSynced,
            sys::devui_event_type_t_DEVUI_EV_BUNDLE_REJECTED => Event::BundleRejected { result: e.result },
            sys::devui_event_type_t_DEVUI_EV_TX_READY => Event::TxReady,
            sys::devui_event_type_t_DEVUI_EV_DUPLICATE => Event::Duplicate,
            sys::devui_event_type_t_DEVUI_EV_CLOCK_SET => Event::ClockSet,
            sys::devui_event_type_t_DEVUI_EV_UPDATE_ADVISED => Event::UpdateAdvised,
            sys::devui_event_type_t_DEVUI_EV_OWNER_CHANGED => Event::OwnerChanged { gen: e.owner_gen },
            // SAFETY: the C gives phone, its id and its 8 bytes valid during the callback (devui.h)
            sys::devui_event_type_t_DEVUI_EV_PHONE if !e.phone.is_null() => {
                let p = unsafe { &*e.phone };
                Event::Phone {
                    kind: p.kind,
                    alarm: cstr_opt(p.alarm),
                    at_ms: p.at_ms,
                    user: if p.user.is_null() { None } else { Some(unsafe { &*(p.user as *const [u8; 8]) }) },
                }
            }
            sys::devui_event_type_t_DEVUI_EV_TRUST_ORDER => Event::TrustOrder {
                event: e.order_event,
                kind: e.order_kind,
                reason: e.order_reason,
                seq: e.order_seq,
            },
            sys::devui_event_type_t_DEVUI_EV_PAIR_CODE_ACCEPTED => Event::PairCodeAccepted {
                code: cstr_opt(e.pair_code).unwrap_or(""),
                url: cstr_opt(e.pair_url),
                ttl_s: e.pair_ttl_s,
            },
            other => Event::Other(other),
        }
    }
}

type MsgFn = dyn Fn(&Message<'_>) + Send + Sync;
type EvFn = dyn Fn(&Event<'_>) + Send + Sync;

/// The closures given to the C, freed once swapped out and no longer running (retire.rs; decision of 16/10).
static MSG: retire::Slot<MsgFn> = retire::Slot::new();
static EV: retire::Slot<EvFn> = retire::Slot::new();
static RETIRE: retire::Retire = retire::Retire::new();
/// The tasks inside a trampoline: a put from one of them frees nothing (the C does not wait there).
static INSIDE: retire::Inside = retire::Inside::new();

/// The calling task, as a number (never 0).
fn task() -> usize {
    // SAFETY: no argument; the handle of the task that calls, which outlives the call
    unsafe { esp_idf_sys::xTaskGetCurrentTaskHandle() as usize }
}

unsafe extern "C" fn msg_trampoline(m: *const sys::devui_msg_t, ctx: *mut c_void) {
    // The C swaps the callback and its context as one pair (devui_cb.c), so a NULL context no longer arrives here
    // from a removal while the SDK runs (the race of F1 T3.1); the check stays as a guard.
    if ctx.is_null() || m.is_null() {
        return;
    }
    let _inside = INSIDE.enter(task());
    // SAFETY: ctx is a node of MSG, alive until a put ordered after this call returns (retire.rs); m is valid during
    // the call
    let (f, m) = unsafe { (retire::Slot::<MsgFn>::callee(ctx), &*m) };
    f(&Message { raw: m });
}

unsafe extern "C" fn ev_trampoline(ev: *const sys::devui_event_t, ctx: *mut c_void) {
    if ctx.is_null() || ev.is_null() {
        return; // as msg_trampoline
    }
    let _inside = INSIDE.enter(task());
    // SAFETY: as msg_trampoline, of EV
    let (f, ev) = unsafe { (retire::Slot::<EvFn>::callee(ctx), &*ev) };
    f(&Event::from_raw(ev));
}

/// 3. The callback of the pages' messages (`devui_on_message`); `None` removes it. It runs in the SDK's task: short,
/// never blocking. Set it before [`start`], or swap it at any time, from any task: as in C, once this returns the
/// callback replaced is neither running nor called again, and the binding frees it then (with what it captured).
/// From inside a callback (of either kind) the C does not wait, so the one replaced is freed later, by the next
/// `on_message` made outside a callback. Since it waits, never call it holding what the callback may wait for. The
/// binding knows a callback of its own only: one set in C with `devui_on_*` that calls this is not supported.
pub fn on_message(cb: Option<Box<MsgFn>>) {
    let inside = INSIDE.holds(task());
    // SAFETY: the context goes to devui_on_message, the C slot of MSG, whose contract retire.rs relies on
    unsafe {
        MSG.put(&RETIRE, inside, cb, |ctx| {
            sys::devui_on_message(if ctx.is_null() { None } else { Some(msg_trampoline) }, ctx)
        })
    };
}

/// 4. The callback of the events (`devui_on_event`); `None` removes it. As [`on_message`].
pub fn on_event(cb: Option<Box<EvFn>>) {
    let inside = INSIDE.holds(task());
    // SAFETY: as on_message, with devui_on_event and EV
    unsafe {
        EV.put(&RETIRE, inside, cb, |ctx| {
            sys::devui_on_event(if ctx.is_null() { None } else { Some(ev_trampoline) }, ctx)
        })
    };
}

/// 5. Copies to the SDK's bounded queue and returns at once (`devui_send`). `session`: a tab's, or [`ALL`]; `flags`:
/// [`TEXT`], [`STATE`].
pub fn send(session: u16, data: &[u8], flags: u32) -> Result<()> {
    check(unsafe { sys::devui_send(session, data.as_ptr().cast(), data.len(), flags) })
}

/// Whether a session is open, its role, and who opened it (`kind`, added in the F3).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SessionInfo {
    pub open: bool,
    pub role: Role,
    pub kind: SessionKind,
}

/// 7. `devui_session_info`: [`Error::NotFound`] when no such session is open.
pub fn session_info(session: u16) -> Result<SessionInfo> {
    let mut out = sys::devui_session_info_t { open: false, role: 0, kind: 0 };
    check(unsafe { sys::devui_session_info(session, &mut out) })?;
    Ok(SessionInfo { open: out.open, role: Role::from_raw(out.role), kind: SessionKind::from_raw(out.kind) })
}

/// The firmware closes a session (`devui_session_close`; F3 B18, decision B9 of 27/10): a person's tab, an API call or
/// a stream of events. `reason` is a code of the single registry (1000 to 4999), 0 for none; 4405 refuses a machine
/// (the call gets `403 forbidden`, the stream ends with the event `closed`). The session is forgotten at once:
/// [`session_info`] answers [`Error::NotFound`], its messages still queued are dropped, and no [`Event::SessionClose`]
/// comes for it; a message of the cloud to it still in flight is dropped, and a [`send`] to it afterwards is taken and
/// dropped, as to any session closed. [`Error::InvalidArg`] session 0 or a reason outside the registry; [`Error::InvalidState`] stopped or
/// offline; [`Error::NotFound`] no such session open; [`Error::NoMem`] the queue is full, try again. Added in the F3.
pub fn session_close(session: u16, reason: u16) -> Result<()> {
    check(unsafe { sys::devui_session_close(session, reason) })
}

/// Stopped, connecting or online.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Status {
    Stopped,
    Connecting,
    Online,
    Other(u32),
}

/// 8. `devui_status`.
pub fn status() -> Status {
    match unsafe { sys::devui_status() } {
        sys::devui_status_t_DEVUI_STATUS_STOPPED => Status::Stopped,
        sys::devui_status_t_DEVUI_STATUS_CONNECTING => Status::Connecting,
        sys::devui_status_t_DEVUI_STATUS_ONLINE => Status::Online,
        o => Status::Other(o),
    }
}

/// 9. A new pairing code, told in [`Event::PairCode`] (`devui_pair_begin`).
pub fn pair_begin() -> Result<()> {
    check(unsafe { sys::devui_pair_begin() })
}

/// 10. One press of the button, after [`Event::PairButton`] (`devui_pair_confirm`).
pub fn pair_confirm() -> Result<()> {
    check(unsafe { sys::devui_pair_confirm() })
}

/// 11. Factory reset: UNPAIR (signed with the device's key), then the SDK's data are erased; the key, and with it the
/// device_id, stays (`devui_factory_reset`).
pub fn factory_reset() -> Result<()> {
    check(unsafe { sys::devui_factory_reset() })
}

/// 12. The local mode (F3 T9.1, spec §13g): the board serves its UI on the LAN behind its login (`devui_local`);
/// [`Error::NotSupported`] in a build without `CONFIG_DEVUI_LOCAL`. The local password (`devui_local_secret`,
/// `devui_local_secret_renew`) has no wrapper yet, as the preferences and the vault (the crate's opening).
pub fn local() -> Result<()> {
    check(unsafe { sys::devui_local() })
}

/// A trust order brought by a local path (the serial, Improv, the maker's OTA; scope §10.5, F2 T10.4), checked and kept
/// as one from the cloud (`devui_trust_order_local`): `Ok` accepted; [`Error::InvalidArg`] refused or empty;
/// [`Error::InvalidState`] with the SDK stopped or a build with no order keys. Added in 1.2.
pub fn trust_order_local(order: &[u8]) -> Result<()> {
    check(unsafe { sys::devui_trust_order_local(order.as_ptr(), order.len()) })
}

/// A business event for the device's log in the portal, "abriu o portão" (`devui_audit`; F3 T2.1, spec §13c): 1 to
/// [`AUDIT_MAX`] bytes of UTF-8 with no control character. The cloud writes it with its own time and who had the UI
/// open. `Ok` sent; [`Error::InvalidArg`] empty, too long, with a control character, a NUL, U+2028, U+2029, a
/// bidirectional control or the BOM; [`Error::InvalidState`] stopped, offline or with no owner;
/// [`Error::NotSupported`] a cloud that takes no business event; [`Error::OverQuota`] above the cloud's bucket of
/// events; [`Error::NoMem`] the way out is full, try again. Added in the F3.
pub fn audit(text: &str) -> Result<()> {
    let c = alloc::ffi::CString::new(text).map_err(|_| Error::InvalidArg)?;
    check(unsafe { sys::devui_audit(c.as_ptr()) })
}

/// The longest text of [`audit`], in bytes.
pub const AUDIT_MAX: usize = sys::DEVUI_AUDIT_MAX as usize;

/// The level of a [`notify`] (P96).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum NotifyLevel {
    /// It arrives on the phone as any app's notice.
    Notice,
    /// It rings until somebody stops it.
    Alert,
}

/// A notice or an alert on the phones of the people who allowed it, with or without the UI open (`devui_notify`; P96,
/// recursos-1.md §2): `text` of 1 to [`NOTIFY_MAX`] bytes by the rule of [`audit`]'s, `kind` which notice it is, as the
/// product names them (a new one takes the place of the last of its kind), and `route` the screen the touch opens
/// (`"/cameras/3"` or `"cameras/3"`; `None`: the first one). In the vault mode only the kind and the level leave the board. At most once.
/// `Ok` sent; [`Error::InvalidArg`] a text or a route out of the rules; [`Error::InvalidState`] stopped, offline or with
/// no owner; [`Error::NotSupported`] the cloud does not take it from this device, or its product does not declare it;
/// [`Error::OverQuota`] above the cloud's limit of this level; [`Error::NoMem`] no room now, try again.
pub fn notify(text: &str, kind: u8, level: NotifyLevel, route: Option<&str>) -> Result<()> {
    let text = alloc::ffi::CString::new(text).map_err(|_| Error::InvalidArg)?;
    let route = route.map(|r| alloc::ffi::CString::new(r).map_err(|_| Error::InvalidArg)).transpose()?;
    let level = match level {
        NotifyLevel::Notice => sys::DEVUI_NOTICE,
        NotifyLevel::Alert => sys::DEVUI_ALERT,
    };
    let route = route.as_ref().map_or(core::ptr::null(), |r| r.as_ptr());
    check(unsafe { sys::devui_notify(text.as_ptr(), kind, level as u8, route) })
}

/// The longest text of [`notify`], in bytes.
pub const NOTIFY_MAX: usize = sys::DEVUI_NOTIFY_MAX as usize;

/// What a [`call`] gave (`devui_call_result_t.status`; F3 B18 stage 4). The cloud's answers have the names of the
/// device API's errors (docs/api-de-dispositivos.md); [`CallStatus::NotSent`] and [`CallStatus::Error`] are the SDK's.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum CallStatus {
    /// The callee answered: [`CallResult::data`].
    Ok,
    /// `offline`: the callee is not connected, or dropped during the call; if it dropped after the call reached it,
    /// it MAY have acted (as the device API's 503).
    Offline,
    /// `no_reply`: no answer in time; the callee MAY have acted.
    NoReply,
    /// `not_linked`: no link with this alias on this device.
    NotLinked,
    /// `forbidden`: blocked, the link's role refused, or the callee's firmware refused it.
    Forbidden,
    /// `limit`: 60 calls a minute per link, 4 at once, or a quota ([`CallResult::retry_after_ms`]).
    Limit,
    /// `unsupported`: the callee's SDK takes no call of a device.
    Unsupported,
    /// `busy`: the callee's sessions are full.
    Busy,
    /// `too_large`: the call or the answer above what the other side takes.
    TooLarge,
    /// The connection ended before the call left: nothing was done.
    NotSent,
    /// An answer this version does not know ([`CallResult::result`]), or the cloud refused the call's frame
    /// ([`CallResult::error_code`]).
    Error,
    /// A value a later SDK may add.
    Other(u8),
}

impl CallStatus {
    const fn from_raw(s: u8) -> CallStatus {
        match s as u32 {
            sys::DEVUI_CALL_OK => CallStatus::Ok,
            sys::DEVUI_CALL_OFFLINE => CallStatus::Offline,
            sys::DEVUI_CALL_NO_REPLY => CallStatus::NoReply,
            sys::DEVUI_CALL_NOT_LINKED => CallStatus::NotLinked,
            sys::DEVUI_CALL_FORBIDDEN => CallStatus::Forbidden,
            sys::DEVUI_CALL_LIMIT => CallStatus::Limit,
            sys::DEVUI_CALL_UNSUPPORTED => CallStatus::Unsupported,
            sys::DEVUI_CALL_BUSY => CallStatus::Busy,
            sys::DEVUI_CALL_TOO_LARGE => CallStatus::TooLarge,
            sys::DEVUI_CALL_NOT_SENT => CallStatus::NotSent,
            sys::DEVUI_CALL_ERROR => CallStatus::Error,
            _ => CallStatus::Other(s),
        }
    }
}

// The values are devui.h's, fixed: checked where the binding compiles.
const _: () = {
    assert!(matches!(CallStatus::from_raw(0), CallStatus::Ok));
    assert!(matches!(CallStatus::from_raw(2), CallStatus::NoReply));
    assert!(matches!(CallStatus::from_raw(8), CallStatus::TooLarge));
    assert!(matches!(CallStatus::from_raw(0xFE), CallStatus::NotSent));
    assert!(matches!(CallStatus::from_raw(0xFF), CallStatus::Error));
};

/// What a [`call`] gave, during its callback only.
#[derive(Debug, Clone, Copy)]
pub struct CallResult<'a> {
    pub status: CallStatus,
    /// The cloud's answer as it came (0 for the SDK's own statuses).
    pub result: u8,
    /// [`CallStatus::Ok`]: the callee's answer (empty when it answered nothing).
    pub data: &'a [u8],
    /// The answer came as text.
    pub text: bool,
    /// [`CallStatus::Limit`]: the wait the cloud asks for (0: none said).
    pub retry_after_ms: u32,
    /// [`CallStatus::Error`]: the code of the cloud's ERROR (0 for an unknown answer).
    pub error_code: u16,
}

/// The callback of a [`call`]: once, in the SDK's task (short, never blocking).
pub type CallFn = dyn FnOnce(&CallResult<'_>) + Send + 'static;

unsafe extern "C" fn call_trampoline(r: *const sys::devui_call_result_t, ctx: *mut c_void) {
    if ctx.is_null() {
        return;
    }
    // SAFETY: ctx is the Box given to devui_call, which the C hands back once, here
    let f = unsafe { Box::from_raw(ctx.cast::<Box<CallFn>>()) };
    if r.is_null() {
        return;
    }
    // SAFETY: r and its data are valid during the call
    let r = unsafe { &*r };
    let data: &[u8] = if r.data.is_null() || r.len == 0 {
        &[]
    } else {
        // SAFETY: r.len bytes at r.data, valid during the call
        unsafe { core::slice::from_raw_parts(r.data, r.len) }
    };
    f(&CallResult {
        status: CallStatus::from_raw(r.status),
        result: r.result,
        data,
        text: r.text,
        retry_after_ms: r.retry_after_ms,
        error_code: r.error_code,
    });
}

/// Calls another device by the alias of a link its owner made in the portal (`devui_call`; F3 B18 stage 4, decision
/// D6 of 27/10): `data` goes through this device's own connection, and `cb` gets what came, once, in the SDK's task
/// ([`CallStatus`]). `timeout_ms` 0 or above 10,000: 10,000. At most once: put a nonce in `data`. [`Error::InvalidArg`]
/// an alias that is not 1 to 32 of a-z, 0-9 and '-'; [`Error::InvalidSize`] above 4,096 bytes; [`Error::InvalidState`]
/// stopped or offline; [`Error::NoMem`] 4 calls wait, or the queue is full; [`Error::OverQuota`] above the plan's
/// quota. With an error, `cb` is dropped and never called. Added in the F3.
pub fn call(alias: &str, data: &[u8], timeout_ms: u32, cb: Box<CallFn>) -> Result<()> {
    let a = alloc::ffi::CString::new(alias).map_err(|_| Error::InvalidArg)?;
    let ctx = Box::into_raw(Box::new(cb)).cast::<c_void>();
    // SAFETY: the C copies alias and data before it returns; ctx comes back once, to call_trampoline, when it says OK
    let rc = unsafe {
        sys::devui_call(a.as_ptr(), data.as_ptr().cast(), data.len(), timeout_ms, Some(call_trampoline), ctx)
    };
    let r = check(rc);
    if r.is_err() {
        // SAFETY: the C did not take it, so it never calls back with it
        drop(unsafe { Box::from_raw(ctx.cast::<Box<CallFn>>()) });
    }
    r
}

/// The longest alias of a link, in bytes.
pub const CALL_ALIAS_MAX: usize = sys::DEVUI_CALL_ALIAS_MAX as usize;
/// The largest [`call`], in bytes.
pub const CALL_MAX_LEN: usize = sys::DEVUI_CALL_MAX_LEN as usize;

/// The device_id in base32 (26 characters), after [`start`]; outside the twelve, as in C. A copy: the C's buffer is
/// rewritten by the next `start`, from the SDK's task. `None` before the first `start`.
pub fn device_id() -> Option<String> {
    cstr_opt(unsafe { sys::devui_device_id() }).filter(|s| !s.is_empty()).map(String::from)
}

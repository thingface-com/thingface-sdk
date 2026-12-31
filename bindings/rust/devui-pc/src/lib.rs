//! ThingFace SDK (devui.1) for programs on Linux and Windows: a program that is a device of ThingFace, as a board is.
//!
//! The C SDK is the SDK: this crate builds it (the core and `ports/pc`, from the same repository) and wraps `devui.h` in a
//! safe layer: results instead of codes, slices and `&str` instead of pointers, closures instead of C callbacks. The
//! functions and the events have the names of the ESP32's crate, so the code around them moves between a firmware and a
//! program; what differs is [`Config`] (a data folder in place of the flash). The contract of each function is its comment
//! in `ports/pc/include/devui.h`.
//!
//! ```no_run
//! devui::on_event(Some(Box::new(|e| match e {
//!     devui::Event::PairCode { code, url, .. } => println!("pareie com {}-{} {}", &code[..4], &code[4..], url.unwrap_or("")),
//!     e => println!("{e:?}"),
//! })));
//! devui::on_message(Some(Box::new(|m| {
//!     if m.is_request() {
//!         let _ = m.reply(m.data());
//!     }
//! })));
//! let mut cfg = devui::Config::new("/var/lib/meu-programa", env!("CARGO_PKG_VERSION"));
//! cfg.project_key = Some("pk_...".into());
//! devui::start(&cfg)?;
//! devui::pair_begin().or_else(|e| if e == devui::Error::HasOwner { Ok(()) } else { Err(e) })?;
//! # Ok::<(), devui::Error>(())
//! ```
//!
//! **The callbacks run in the SDK's own thread**: short, never blocking (hand the work to a channel or to your runtime). A
//! panic inside one ends the program, since it cannot cross the C. One device per process.
//!
//! **64 bits.** The C goes further; the layout this crate checks is the one of the 64-bit systems.
//!
//! OpenSSL 3 comes from `openssl-sys`: the system's by default (`libssl-dev`), or built with the program by the feature
//! `vendored`, which also makes the cross compilation need nothing but the C compiler.

extern crate alloc;
// only the C uses it: named here so its libraries are linked
use openssl_sys as _;

use std::ffi::{c_char, c_void, CStr, CString};
use std::path::PathBuf;

#[path = "../../devui/src/alarms.rs"]
pub mod alarms;
pub mod db;
#[cfg(feature = "direct")]
pub mod direct;
pub mod fetch;
pub mod file;
#[path = "../../devui/src/retire.rs"]
mod retire;
pub mod sys;
#[path = "../../devui/src/thing/mod.rs"]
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

/// The errors of `devui.h` (its table), one per code. [`Error::VersionMismatch`] and [`Error::Nul`] are the binding's own.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Error {
    /// A session out of its range, an unknown option bit, a reply to what is not a request, a field of [`Config`].
    InvalidArg,
    /// Not now: stopped, already running, `send` offline, no button window.
    InvalidState,
    /// The send queue is full (wait for [`Event::TxReady`]), or no memory.
    NoMem,
    /// Above the largest message.
    InvalidSize,
    /// No such session open; no preferences kept.
    NotFound,
    /// The cloud of this connection does not take it.
    NotSupported,
    /// The SDK's thread did not take the call in time.
    Timeout,
    /// The key, the data folder or the thread could not be set up; the port of the local page is taken (the log says which).
    Fail,
    /// The manifest is not of this bundle.
    InvalidCrc,
    /// Above the plan's quota; the next send in a moment goes through.
    OverQuota,
    /// `pair_begin` on a device that has an owner.
    HasOwner,
    /// `reply` to a request of a connection that ended: nothing was sent, and never will be.
    StaleRequest,
    /// 4 requests of [`db`] wait for their answer.
    DbLimit,
    /// 2 requests of [`fetch`] are in flight, or its bucket is empty.
    FetchLimit,
    /// The cloud of this connection takes no [`fetch`].
    FetchOff,
    /// `start`: another running program has this data folder.
    DataInUse,
    /// `start`: this data folder is of a device of another product.
    OtherProduct,
    /// The C library linked is not the version the binding was generated from.
    VersionMismatch,
    /// A text with a NUL inside.
    Nul,
    /// A code a later SDK adds.
    Other(i32),
}

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Error::InvalidArg => "invalid argument",
            Error::InvalidState => "not in this state (stopped, offline, or already running)",
            Error::NoMem => "the queue is full, or no memory",
            Error::InvalidSize => "above the largest size",
            Error::NotFound => "not found",
            Error::NotSupported => "not supported by this cloud",
            Error::Timeout => "the SDK did not answer in time",
            Error::Fail => "failed (the log says why)",
            Error::InvalidCrc => "the manifest is not of this bundle",
            Error::OverQuota => "above the plan's quota",
            Error::HasOwner => "the device has an owner",
            Error::StaleRequest => "the request's connection ended",
            Error::DbLimit => "4 database requests wait for their answer",
            Error::FetchLimit => "too many requests through the cloud at once",
            Error::FetchOff => "this cloud takes no request through it",
            Error::DataInUse => "another program is using this data folder",
            Error::OtherProduct => "this data folder is of a device of another product",
            Error::VersionMismatch => "the C library is of another version",
            Error::Nul => "a text with a NUL inside",
            Error::Other(c) => return write!(f, "error {c} of the SDK"),
        })
    }
}

impl std::error::Error for Error {}

/// The result of the binding's functions.
pub type Result<T> = std::result::Result<T, Error>;

pub(crate) fn check(code: sys::devui_err_t) -> Result<()> {
    Err(match code as i64 {
        0 => return Ok(()),
        -1 => Error::Fail,
        c if c == sys::DEVUI_E_NO_MEM as i64 => Error::NoMem,
        c if c == sys::DEVUI_E_INVALID_ARG as i64 => Error::InvalidArg,
        c if c == sys::DEVUI_E_INVALID_STATE as i64 => Error::InvalidState,
        c if c == sys::DEVUI_E_INVALID_SIZE as i64 => Error::InvalidSize,
        c if c == sys::DEVUI_E_NOT_FOUND as i64 => Error::NotFound,
        c if c == sys::DEVUI_E_NOT_SUPPORTED as i64 => Error::NotSupported,
        c if c == sys::DEVUI_E_TIMEOUT as i64 => Error::Timeout,
        c if c == sys::DEVUI_E_INVALID_CRC as i64 => Error::InvalidCrc,
        c if c == sys::DEVUI_ERR_OVER_QUOTA as i64 => Error::OverQuota,
        c if c == sys::DEVUI_ERR_HAS_OWNER as i64 => Error::HasOwner,
        c if c == sys::DEVUI_ERR_STALE_REQUEST as i64 => Error::StaleRequest,
        c if c == sys::DEVUI_ERR_DB_LIMIT as i64 => Error::DbLimit,
        c if c == sys::DEVUI_ERR_FETCH_LIMIT as i64 => Error::FetchLimit,
        c if c == sys::DEVUI_ERR_FETCH_OFF as i64 => Error::FetchOff,
        c if c == sys::DEVUI_ERR_DATA_IN_USE as i64 => Error::DataInUse,
        c if c == sys::DEVUI_ERR_OTHER_PRODUCT as i64 => Error::OtherProduct,
        _ => Error::Other(code),
    })
}

pub(crate) fn cstr(s: &str) -> Result<CString> {
    CString::new(s).map_err(|_| Error::Nul)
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
    /// A tab of the local page ([`local`]; `DEVUI_SESSION_LOCAL`, 4): a browser that knows the local password, operator.
    Local,
    /// A value a later SDK may add: not a person's tab either.
    Other(u8),
}

impl SessionKind {
    const fn from_raw(k: u8) -> SessionKind {
        match k as u32 {
            sys::DEVUI_SESSION_BROWSER => SessionKind::Browser,
            sys::DEVUI_SESSION_API => SessionKind::Api,
            sys::DEVUI_SESSION_DEVICE => SessionKind::Device,
            sys::DEVUI_SESSION_LOCAL => SessionKind::Local,
            _ => SessionKind::Other(k),
        }
    }
}

/// The configuration of [`start`]: [`Config::new`], and then the fields that matter. The C copies it, but for the UI.
#[derive(Clone)]
#[non_exhaustive]
pub struct Config {
    /// Where the device lives: its key, its owner. Whoever loses this folder loses the device; in a container it must be a
    /// volume. One program at a time ([`Error::DataInUse`]), and never copied to another machine.
    pub data_dir: PathBuf,
    /// The program's version, up to 32 bytes: the portal shows it, and a version of the UI may ask for a minimum of it.
    pub fw_version: String,
    /// The product's public key (`pk_...`).
    pub project_key: Option<String>,
    /// The UI: the container and its manifest, the two files `tools/devui_pack.py web out/` writes (`include_bytes!`).
    /// `None`: no UI in the program; the product's, published in the portal, is served as always.
    pub bundle: Option<(&'static [u8], &'static [u8])>,
    /// The bundle's signature, `bundle.sig` of the packer with a key.
    pub bundle_sig: Option<&'static [u8; 72]>,
    /// `OPT_*` (D19).
    pub options: u32,
    /// The account's provisioning token, for fleets: a secret, never logged.
    pub provision_token: Option<String>,
    /// Another gateway, only for tests or a self-hosted one: its host, port and roots (PEM).
    pub endpoint: Option<Endpoint>,
    /// The port of the local page ([`local`]); 0: 8080.
    pub local_port: u16,
    /// The address of the local page; `None`: every interface.
    pub local_address: Option<String>,
    /// The vault mode: the pages' messages sealed end to end ([`vault_psk_text`]).
    pub vault: bool,
    /// A folder of another product keeps its identity and owner under the new key, in place of [`Error::OtherProduct`].
    pub keep_on_product_change: bool,
    /// The pages may open a direct channel (the module `direct`, with the feature of the same name; without it,
    /// [`Error::NotSupported`]). Not with [`Config::vault`], for now.
    pub direct: bool,
    /// The UDP port of every direct channel, one for all of them, for a container or a router that forwards it; 0: any one.
    pub direct_port: u16,
    /// More addresses the program is reached by, besides the machine's own: IPs with commas between them, each with a port or
    /// else [`Config::direct_port`].
    pub direct_address: Option<String>,
    /// The most the queues of every channel hold, added up, in bytes; 0: 64 MB.
    pub direct_memory: usize,
}

/// Another gateway ([`Config::endpoint`]).
#[derive(Debug, Clone)]
#[non_exhaustive]
pub struct Endpoint {
    pub host: String,
    pub port: u16,
    pub ca_pem: String,
}

impl Endpoint {
    pub fn new(host: impl Into<String>, port: u16, ca_pem: impl Into<String>) -> Endpoint {
        Endpoint { host: host.into(), port, ca_pem: ca_pem.into() }
    }
}

impl Config {
    pub fn new(data_dir: impl Into<PathBuf>, fw_version: impl Into<String>) -> Config {
        Config {
            data_dir: data_dir.into(),
            fw_version: fw_version.into(),
            project_key: None,
            bundle: None,
            bundle_sig: None,
            options: 0,
            provision_token: None,
            endpoint: None,
            local_port: 0,
            local_address: None,
            vault: false,
            keep_on_product_change: false,
            direct: false,
            direct_port: 0,
            direct_address: None,
            direct_memory: 0,
        }
    }
}

impl std::fmt::Debug for Config {
    /// With no secret in it.
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Config")
            .field("data_dir", &self.data_dir)
            .field("fw_version", &self.fw_version)
            .field("project_key", &self.project_key)
            .field("provision_token", &self.provision_token.as_ref().map(|_| "..."))
            .field("vault", &self.vault)
            .finish_non_exhaustive()
    }
}

/// The version the C library was built as, the one its HELLO announces.
pub fn c_version() -> &'static str {
    // SAFETY: devui_version returns a static NUL-terminated ASCII string
    unsafe { CStr::from_ptr(sys::devui_version()) }.to_str().unwrap_or("?")
}

/// The levels of [`on_log`].
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
#[non_exhaustive]
pub enum Level {
    Error,
    Warn,
    Info,
    Debug,
}

type LogFn = dyn Fn(Level, &str) + Send + Sync;
static LOG: std::sync::RwLock<Option<Box<LogFn>>> = std::sync::RwLock::new(None);

/// The SDK's log, a line at a time and never a secret nor a message's content; `None`, the default: errors and warnings go to
/// stderr. Set it before [`start`] (what the C reads there is only whether there is one). It may run in any thread that
/// calls the SDK; call nothing of this crate inside it.
pub fn on_log(cb: Option<Box<LogFn>>) {
    *LOG.write().unwrap_or_else(|e| e.into_inner()) = cb;
}

unsafe extern "C" fn log_trampoline(level: i32, msg: *const c_char, _ctx: *mut c_void) {
    let l = match level {
        0 => Level::Error,
        1 => Level::Warn,
        2 => Level::Info,
        _ => Level::Debug,
    };
    if let (Some(f), false) = (LOG.read().unwrap_or_else(|e| e.into_inner()).as_ref(), msg.is_null()) {
        // SAFETY: a NUL-terminated string of the C, valid during the call
        f(l, &unsafe { CStr::from_ptr(msg) }.to_string_lossy());
    }
}

/// Opens the data folder, creates or loads the key and starts connecting; returns once the SDK's thread runs
/// (`devui_start`). No network is needed: the SDK keeps trying.
pub fn start(cfg: &Config) -> Result<()> {
    // SAFETY: the C copies the config and its strings; the bundle, its manifest and its signature are 'static
    with_config(cfg, |c| unsafe { sys::devui_start(c) })
}

/// The configuration as the C has it, during `start`: [`start`]'s, or the `begin` of a schema ([`thing`]).
pub(crate) fn with_config(cfg: &Config, start: impl FnOnce(&sys::devui_config_t) -> sys::devui_err_t) -> Result<()> {
    if c_version() != DEVUI_BINDING_SDK_VERSION {
        return Err(Error::VersionMismatch);
    }
    let opt = |s: Option<&str>| s.map(cstr).transpose();
    let ptr = |s: &Option<CString>| s.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
    let data_dir = cstr(cfg.data_dir.to_str().ok_or(Error::InvalidArg)?)?;
    let fw_version = cstr(&cfg.fw_version)?;
    let project_key = opt(cfg.project_key.as_deref())?;
    let token = opt(cfg.provision_token.as_deref())?;
    let host = opt(cfg.endpoint.as_ref().map(|e| e.host.as_str()))?;
    let ca_pem = opt(cfg.endpoint.as_ref().map(|e| e.ca_pem.as_str()))?;
    let local_address = opt(cfg.local_address.as_deref())?;
    let direct_address = opt(cfg.direct_address.as_deref())?;
    let (bundle, manifest): (&[u8], &[u8]) = cfg.bundle.unwrap_or((&[], &[]));
    let at = |b: &[u8]| if b.is_empty() { std::ptr::null() } else { b.as_ptr() };
    let c = sys::devui_config_t {
        struct_size: std::mem::size_of::<sys::devui_config_t>(),
        data_dir: data_dir.as_ptr(),
        bundle: at(bundle),
        bundle_size: bundle.len(),
        manifest: at(manifest),
        manifest_size: manifest.len(),
        bundle_sig: cfg.bundle_sig.map_or(std::ptr::null(), |s| s.as_ptr()),
        bundle_sig_size: cfg.bundle_sig.map_or(0, |s| s.len()),
        project_key: ptr(&project_key),
        fw_version: fw_version.as_ptr(),
        options: cfg.options,
        provision_token: ptr(&token),
        host: ptr(&host),
        ca_pem: ptr(&ca_pem),
        port: cfg.endpoint.as_ref().map_or(0, |e| e.port),
        local_port: cfg.local_port,
        local_address: ptr(&local_address),
        vault: cfg.vault,
        keep_on_product_change: cfg.keep_on_product_change,
        log: if LOG.read().unwrap_or_else(|e| e.into_inner()).is_some() { Some(log_trampoline) } else { None },
        log_ctx: std::ptr::null_mut(),
        direct: cfg.direct,
        direct_port: cfg.direct_port,
        direct_address: ptr(&direct_address),
        direct_memory: cfg.direct_memory,
    };
    check(start(&c))
}

/// Closes the connection and stops the SDK (`devui_stop`; the key stays). Outside a callback it returns with the SDK's
/// thread ended and the data folder free. Call it before the program ends.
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
        unsafe { std::slice::from_raw_parts(self.raw.data, self.raw.len) }
    }
    /// The data as text, when the page sent text that is valid UTF-8.
    pub fn text(&self) -> Option<&str> {
        if u32::from(self.raw.flags) & TEXT == 0 {
            return None;
        }
        std::str::from_utf8(self.data()).ok()
    }
    /// The page asked: answer with [`Message::reply`] (or later, with [`Message::request`]).
    pub fn is_request(&self) -> bool {
        u32::from(self.raw.flags) & sys::DEVUI_REQUEST != 0
    }
    /// The cloud wants an ACK, which the SDK sends when the callback returns.
    pub fn wants_ack(&self) -> bool {
        u32::from(self.raw.flags) & sys::DEVUI_ACK_REQ != 0
    }
    /// The answer to this request, to the tab that asked only (`devui_reply`); [`Error::StaleRequest`] when its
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
            data: std::ptr::null(),
            len: 0,
        }
    }
}

/// The answer to a request kept with [`Message::request`]; [`Error::StaleRequest`], with nothing sent, when the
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
    /// The network fell, or the connection dropped with no close frame (TCP, TLS).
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
    #[non_exhaustive]
    Offline { reason: OfflineReason, close_code: u16 },
    /// A tab opened, or a call of the API (`kind`; F3 B18): its session, role and pseudonym (`user`, 8 bytes),
    /// and whether it is a session kept across a reconnection (`reopened`).
    #[non_exhaustive]
    SessionOpen { session: u16, role: Role, reopened: bool, user: Option<&'a [u8; 8]>, kind: SessionKind },
    #[non_exhaustive]
    SessionClose { session: u16 },
    /// The 8 characters (show them as XXXX-XXXX), the pairing page's URL (once the cloud sent its base) and the
    /// seconds left.
    #[non_exhaustive]
    PairCode { code: &'a str, url: Option<&'a str>, ttl_s: u16 },
    #[non_exhaustive]
    PairButton { window_s: u16 },
    Paired,
    Unpaired,
    BundleSynced,
    /// 1 other hash, 2 too large, 3 invalid container, 4 blocked by the cloud, 5 the cloud could not store it now (it
    /// asks for it again, spec §13j).
    #[non_exhaustive]
    BundleRejected { result: u8 },
    TxReady,
    Duplicate,
    ClockSet,
    UpdateAdvised,
    /// The device went to another owner (F2, 1.2): erase what the app keeps of the old owner before the callback
    /// returns, and say so with [`OPT_OWNER_EVENT`]. It may come again for the same change after a fall inside the
    /// callback (`devui.h`). `gen` is the generation of the new ownership, never 0: a number only, compared by
    /// equality.
    #[non_exhaustive]
    OwnerChanged { gen: u32 },
    /// A trust order (F2, 1.2, `devui.h`, spec §13b.6): `event` is what happened (1 applied, 2 pending: the 7 days
    /// start, 3 refused, 4 due, 5 confirmed by the destination, 6 returned: back to the endpoint before, or an
    /// accepted order the NVS could not keep, spent), `kind` the order's (1 MOVE, 2 ROOTS,
    /// 3 KEYS, 4 CANCEL, 5 LIFE; 0 when a refused one did not get through its form), `reason` a refusal's (1 format to
    /// 10 last-root, in the order the SDK checks them; else 0) and `seq` its SEQ. The SDK applies it by itself.
    #[non_exhaustive]
    TrustOrder { event: u8, kind: u8, reason: u8, seq: u32 },
    /// The current pairing code is registered in the cloud (F2, `devui.h`): the cloud's PAIR CODE_ACK of this code came
    /// on this connection (spec devui.1 §6.4, P63). The same fields as [`Event::PairCode`], `ttl_s` being what it has
    /// left. Hand out the code or its URL from here when it must already pair; it comes again at a reconnection's
    /// resend, so forget it at [`Event::Offline`] and at a new [`Event::PairCode`]. Never from a cloud without
    /// CODE_ACK.
    #[non_exhaustive]
    PairCodeAccepted { code: &'a str, url: Option<&'a str>, ttl_s: u16 },
    /// The owner account's preferences came or changed ([`prefs`]); `None`: the device went to the limbo and they were
    /// erased. The process's own time zone is never touched.
    Prefs(Option<Prefs>),
    /// Something happened on a phone (P96), only with [`OPT_PHONE`]: `kind` (1 an alarm rang, 2 it was stopped, 3 snoozed, 4 an
    /// alert was stopped, 5 help was asked for, 6 it ended; ignore the ones you do not know), `alarm` the alarm's id, `at_ms`
    /// when, in ms since 1970 (snoozed: when it rings again; 0: not said), and `user` who, as in [`Event::SessionOpen`]. At
    /// most once.
    #[non_exhaustive]
    Phone { kind: u8, alarm: Option<&'a str>, at_ms: u64, user: Option<&'a [u8; 8]> },
    /// A type a later SDK adds.
    Other(u32),
}

fn cstr_opt<'a>(p: *const c_char) -> Option<&'a str> {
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
            // SAFETY: NULL, or a struct valid during the callback
            sys::devui_event_type_t_DEVUI_EV_PREFS => Event::Prefs(unsafe { e.prefs.as_ref() }.map(Prefs::from_raw)),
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

/// The calling thread, as a number (never 0).
fn task() -> usize {
    thread_local!(static HERE: u8 = const { 0 });
    HERE.with(|h| h as *const u8 as usize)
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

/// The callback of the pages' messages (`devui_on_message`); `None` removes it. It runs in the SDK's thread: short,
/// never blocking. Set it before [`start`], or swap it at any time, from any thread: as in C, once this returns the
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

/// The callback of the events (`devui_on_event`); `None` removes it. As [`on_message`].
pub fn on_event(cb: Option<Box<EvFn>>) {
    let inside = INSIDE.holds(task());
    // SAFETY: as on_message, with devui_on_event and EV
    unsafe {
        EV.put(&RETIRE, inside, cb, |ctx| {
            sys::devui_on_event(if ctx.is_null() { None } else { Some(ev_trampoline) }, ctx)
        })
    };
}

/// Copies to the SDK's bounded queue and returns at once (`devui_send`). `session`: a tab's, or [`ALL`]; `flags`:
/// [`TEXT`], [`STATE`].
pub fn send(session: u16, data: &[u8], flags: u32) -> Result<()> {
    check(unsafe { sys::devui_send(session, data.as_ptr().cast(), data.len(), flags) })
}

/// Whether a session is open, its role, and who opened it (`kind`, added in the F3).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub struct SessionInfo {
    pub open: bool,
    pub role: Role,
    pub kind: SessionKind,
}

/// `devui_session_info`: [`Error::NotFound`] when no such session is open.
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

/// `devui_status`.
pub fn status() -> Status {
    match unsafe { sys::devui_status() } {
        sys::devui_status_t_DEVUI_STATUS_STOPPED => Status::Stopped,
        sys::devui_status_t_DEVUI_STATUS_CONNECTING => Status::Connecting,
        sys::devui_status_t_DEVUI_STATUS_ONLINE => Status::Online,
        o => Status::Other(o),
    }
}

/// A new pairing code, told in [`Event::PairCode`] (`devui_pair_begin`).
pub fn pair_begin() -> Result<()> {
    check(unsafe { sys::devui_pair_begin() })
}

/// One press of the button, after [`Event::PairButton`] (`devui_pair_confirm`).
pub fn pair_confirm() -> Result<()> {
    check(unsafe { sys::devui_pair_confirm() })
}

/// Factory reset: UNPAIR (signed with the device's key), then the SDK's data are erased; the key, and with it the
/// device_id, stays (`devui_factory_reset`).
pub fn factory_reset() -> Result<()> {
    check(unsafe { sys::devui_factory_reset() })
}

/// The local page (`devui_local`; spec §13g): the program serves its own UI at `http://<this machine>:<local_port>/`,
/// behind the local password ([`local_secret`]), for when the cloud is out or far. Never open that port to the internet.
pub fn local() -> Result<()> {
    check(unsafe { sys::devui_local() })
}

/// The local password, to show to the owner (`XXXX-XXXX-XXXX-XXXX`), after [`local`].
pub fn local_secret() -> Result<String> {
    text::<{ sys::DEVUI_LOCAL_SECRET_SIZE as usize }>(|p, n| unsafe { sys::devui_local_secret(p, n) })
}

/// A new local password: every browser logged in leaves.
pub fn local_secret_renew() -> Result<()> {
    check(unsafe { sys::devui_local_secret_renew() })
}

fn text<const N: usize>(f: impl FnOnce(*mut c_char, usize) -> sys::devui_err_t) -> Result<String> {
    let mut b = [0 as c_char; N];
    check(f(b.as_mut_ptr(), N))?;
    // SAFETY: the C wrote a NUL-terminated ASCII text in it
    Ok(unsafe { CStr::from_ptr(b.as_ptr()) }.to_string_lossy().into_owned())
}

/// The vault's key as the person types it in the portal, once per browser ([`Config::vault`]). Never send it through the
/// cloud.
pub fn vault_psk_text() -> Result<String> {
    text::<{ sys::DEVUI_VAULT_PSK_TEXT_SIZE as usize }>(|p, n| unsafe { sys::devui_vault_psk_text(p, n) })
}

/// Erases the vault's access list and, with `new_psk`, draws a new key: the old one no longer opens the device.
pub fn vault_reset(new_psk: bool) -> Result<()> {
    check(unsafe { sys::devui_vault_reset(new_psk) })
}

/// Whether the vault's access list takes new browsers.
pub fn vault_enroll(open: bool) -> Result<()> {
    check(unsafe { sys::devui_vault_enroll(open) })
}

/// The owner account's preferences.
#[derive(Debug, Clone, PartialEq, Eq)]
#[non_exhaustive]
pub struct Prefs {
    /// The IANA zone (`America/Sao_Paulo`).
    pub time_zone: String,
    /// The same zone as a POSIX rule (`<-03>3`).
    pub posix_tz: String,
    /// The language tag (`pt-BR`).
    pub locale: String,
}

impl Prefs {
    fn from_raw(p: &sys::devui_prefs_t) -> Prefs {
        // SAFETY: NUL-terminated ASCII texts inside the struct
        let s = |b: &[c_char]| unsafe { CStr::from_ptr(b.as_ptr()) }.to_string_lossy().into_owned();
        Prefs { time_zone: s(&p.time_zone), posix_tz: s(&p.posix_tz), locale: s(&p.locale) }
    }
}

/// The last preferences the cloud sent, kept across restarts; [`Error::NotFound`] when there are none.
pub fn prefs() -> Result<Prefs> {
    let mut p = std::mem::MaybeUninit::<sys::devui_prefs_t>::zeroed();
    check(unsafe { sys::devui_get_prefs(p.as_mut_ptr()) })?;
    // SAFETY: zeroed is a valid value of it, and the C filled it
    Ok(Prefs::from_raw(unsafe { p.assume_init_ref() }))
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
    let c = cstr(text)?;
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
    let text = cstr(text)?;
    let route = route.map(cstr).transpose()?;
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
#[non_exhaustive]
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

/// The callback of a [`call`]: once, in the SDK's thread (short, never blocking).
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
        unsafe { std::slice::from_raw_parts(r.data, r.len) }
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
/// D6 of 27/10): `data` goes through this device's own connection, and `cb` gets what came, once, in the SDK's thread
/// ([`CallStatus`]). `timeout_ms` 0 or above 10,000: 10,000. At most once: put a nonce in `data`. [`Error::InvalidArg`]
/// an alias that is not 1 to 32 of a-z, 0-9 and '-'; [`Error::InvalidSize`] above 4,096 bytes; [`Error::InvalidState`]
/// stopped or offline; [`Error::NoMem`] 4 calls wait, or the queue is full; [`Error::OverQuota`] above the plan's
/// quota. With an error, `cb` is dropped and never called. Added in the F3.
pub fn call(alias: &str, data: &[u8], timeout_ms: u32, cb: Box<CallFn>) -> Result<()> {
    let a = cstr(alias)?;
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

/// The device_id (26 characters), after [`start`]; `None` before the first.
pub fn device_id() -> Option<String> {
    cstr_opt(unsafe { sys::devui_device_id() }).filter(|s| !s.is_empty()).map(String::from)
}

//! The pure part of the `devui-file` crate: what `devui_file_send` gives back, as Rust values. No C and no OS in it,
//! so the host tests of `bindings/rust/gen` (file_tests.rs) run it against the text of `devui_file.h`.

/// Why a file is not in the cloud (`devui_file_err_t`, without its OK). Unless said otherwise, the upload stays in the
/// cloud for 24 h and a new call with the same name, size and type resumes it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    /// The request is out of shape (no name, a slash or a control character in it, no size): nothing was sent.
    Arg,
    /// Above the 100 MiB the cloud takes.
    TooLarge,
    /// Another upload is running: one at a time.
    Busy,
    /// No memory for the upload's buffers.
    NoMem,
    /// The source's `read` failed.
    Read,
    /// The source's `cancelled` said stop.
    Cancelled,
    /// No cloud through the whole of the patience.
    Offline,
    /// The storage took no part through the whole of the patience; its last HTTP status (0: no answer).
    Network { http_status: i32 },
    /// The board has no owner.
    Forbidden,
    /// The plan's storage of files is full.
    Quota,
    /// The day's uploads of this board are used up; the wait the cloud asks for.
    Limit { retry_after_ms: u32 },
    /// The cloud refused the request another way (its `DEVUI_DB_*` status): a cloud older than this feature does.
    Refused { cloud: u8 },
    /// An answer of the cloud this version cannot read.
    Protocol,
    /// The C linked is not the version this binding was generated from.
    VersionMismatch,
    /// A value a later SDK adds, as it came.
    Other(i32),
}

/// The values of `devui_file_err_t`, fixed (a later version only adds).
pub const OK: i32 = 0;
const ARG: i32 = 1;
const TOO_LARGE: i32 = 2;
const BUSY: i32 = 3;
const NO_MEM: i32 = 4;
const READ: i32 = 5;
const CANCELLED: i32 = 6;
const OFFLINE: i32 = 7;
const NETWORK: i32 = 8;
const FORBIDDEN: i32 = 9;
const QUOTA: i32 = 10;
const LIMIT: i32 = 11;
const REFUSED: i32 = 12;
const PROTOCOL: i32 = 13;

/// The largest file (`DEVUI_FILE_MAX_SIZE`): 100 MiB.
pub const MAX_SIZE: u32 = 100 * 1024 * 1024;
/// The longest name, in bytes of UTF-8 (`DEVUI_FILE_NAME_MAX`).
pub const NAME_MAX: usize = 255;

impl Error {
    /// A code of the C that is not OK, with what the result carried for it.
    pub fn from_raw(code: i32, cloud: u8, retry_after_ms: u32, http_status: i32) -> Error {
        match code {
            ARG => Error::Arg,
            TOO_LARGE => Error::TooLarge,
            BUSY => Error::Busy,
            NO_MEM => Error::NoMem,
            READ => Error::Read,
            CANCELLED => Error::Cancelled,
            OFFLINE => Error::Offline,
            NETWORK => Error::Network { http_status },
            FORBIDDEN => Error::Forbidden,
            QUOTA => Error::Quota,
            LIMIT => Error::Limit { retry_after_ms },
            REFUSED => Error::Refused { cloud },
            PROTOCOL => Error::Protocol,
            other => Error::Other(other),
        }
    }

    /// Whether calling again later, with the same file, may finish it (it resumes from what the cloud has).
    pub fn resumable(&self) -> bool {
        matches!(self, Error::Busy | Error::NoMem | Error::Read | Error::Cancelled | Error::Offline | Error::Network { .. } | Error::Limit { .. })
    }
}

/// The text of a C buffer up to its first NUL (the id, the date): what the C wrote is ASCII; anything else is dropped.
pub fn text_of(buf: &[u8]) -> &str {
    let n = buf.iter().position(|&b| b == 0).unwrap_or(buf.len());
    core::str::from_utf8(&buf[..n]).unwrap_or("")
}

//! The direct channel (feature `direct`, spec devui.1 §13p): a page and this program exchange heavy data (video, files) straight
//! between them, by WebRTC, up to [`MAX`] bytes a message. The cloud authorizes and carries the negotiation only; the page opens the
//! channel (`dev.direct()` of the lib) and the program answers. Turn it on with [`Config::direct`](crate::Config::direct).
//!
//! ```no_run
//! devui::direct::on_event(Some(Box::new(|e| match e {
//!     devui::direct::Event::Open { channel, .. } => {
//!         let _ = devui::direct::send(channel, 1, b"the first frame", 0);
//!     }
//!     devui::direct::Event::Message(m) if m.is_request() => {
//!         let _ = m.reply(&std::fs::read("ficheiro.bin").unwrap_or_default(), 0);
//!     }
//!     _ => {}
//! })));
//! ```
//!
//! **The callback runs in the channel's own thread**, never the SDK's: it may take its time (the other channels wait for it, the cloud's
//! connection does not) and call any function of the crate. A channel's number is never given again in this process and stays
//! through the reconnections; nothing of it comes before its [`Event::Open`] nor after its [`Event::Close`].

use std::ffi::c_void;

use crate::{check, retire, sys, task, Result, Role, SessionKind, INSIDE, RETIRE};

/// The largest message, each way: 4 MB and 64 KB.
pub const MAX: usize = sys::DEVUI_DIRECT_MAX as usize;
/// The live streams of a channel, 0 to 15; the 0 goes ahead of the others.
pub const STREAMS: u16 = sys::DEVUI_DIRECT_STREAMS as u16;
/// In place of a stream: the requests and their answers ([`reply`]), on a connection apart.
pub const BULK: u16 = sys::DEVUI_DIRECT_BULK as u16;
/// The requests of the page waiting for their answer, a channel.
pub const REQUESTS: usize = sys::DEVUI_DIRECT_REQUESTS as usize;
/// [`close`]'s reasons, the program's own: they reach the page.
pub const REASONS: std::ops::RangeInclusive<u16> = sys::DEVUI_DIRECT_REASON_MIN as u16..=sys::DEVUI_DIRECT_REASON_MAX as u16;

/// What comes of the channels, valid during the callback only.
#[derive(Debug)]
#[non_exhaustive]
pub enum Event<'a> {
    /// The page and the program talk from here. `reopened`: the connection of the live streams was made again and what was on
    /// its way is lost: start over (a video, from its next keyframe).
    #[non_exhaustive]
    Open { channel: u32, session: u16, role: Role, kind: SessionKind, reopened: bool },
    /// A message, or a request, of the page.
    Message(Message<'a>),
    /// There is room again in `stream`, after an [`Error::NoMem`](crate::Error::NoMem): what was refused fits now.
    #[non_exhaustive]
    Room { channel: u32, stream: u16 },
    /// The end, once. The reasons are in `devui.h` (`DEVUI_DIRECT_CLOSE`); a later one may come.
    #[non_exhaustive]
    Close { channel: u32, reason: u16 },
}

/// A message of the page.
pub struct Message<'a> {
    raw: &'a sys::devui_direct_event_t,
}

impl Message<'_> {
    pub fn channel(&self) -> u32 {
        self.raw.channel
    }
    /// The page's session now: it changes when the page or the program reconnects.
    pub fn session(&self) -> u16 {
        self.raw.session
    }
    pub fn role(&self) -> Role {
        Role::from_raw(self.raw.role)
    }
    pub fn kind(&self) -> SessionKind {
        SessionKind::from_raw(self.raw.session_kind)
    }
    /// 0 to 15, or [`BULK`].
    pub fn stream(&self) -> u16 {
        self.raw.stream
    }
    /// [`TEXT`](crate::TEXT) and the request's flag.
    pub fn flags(&self) -> u32 {
        self.raw.flags.into()
    }
    pub fn is_text(&self) -> bool {
        self.flags() & sys::DEVUI_TEXT != 0
    }
    /// The page waits for a [`reply`] with this [`Message::id`].
    pub fn is_request(&self) -> bool {
        self.flags() & sys::DEVUI_REQUEST != 0
    }
    /// The request's, never the same again in this channel; 0 when it is not one.
    pub fn id(&self) -> u32 {
        self.raw.id
    }
    pub fn data(&self) -> &[u8] {
        if self.raw.data.is_null() || self.raw.len == 0 {
            return &[];
        }
        // SAFETY: the C keeps the bytes for the callback, and self does not outlive it
        unsafe { std::slice::from_raw_parts(self.raw.data, self.raw.len) }
    }
    /// The data as text, when it is UTF-8.
    pub fn text(&self) -> Option<&str> {
        std::str::from_utf8(self.data()).ok()
    }
    /// [`reply`] to this request.
    pub fn reply(&self, data: &[u8], flags: u32) -> Result<()> {
        reply(self.channel(), self.id(), data, flags)
    }
}

impl std::fmt::Debug for Message<'_> {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Message")
            .field("channel", &self.channel())
            .field("stream", &self.stream())
            .field("id", &self.id())
            .field("len", &self.raw.len)
            .finish_non_exhaustive()
    }
}

/// The type of [`on_event`]'s closure.
pub type EventFn = dyn Fn(Event<'_>) + Send + Sync;

static SLOT: retire::Slot<EventFn> = retire::Slot::new();

unsafe extern "C" fn trampoline(e: *const sys::devui_direct_event_t, ctx: *mut c_void) {
    if ctx.is_null() || e.is_null() {
        return;
    }
    let _inside = INSIDE.enter(task());
    // SAFETY: ctx is a node of SLOT, alive until a put ordered after this call returns (retire.rs); e is valid during the call
    let (f, e) = unsafe { (retire::Slot::<EventFn>::callee(ctx), &*e) };
    f(match e.type_ {
        sys::devui_direct_type_t_DEVUI_DIRECT_OPEN => Event::Open {
            channel: e.channel,
            session: e.session,
            role: Role::from_raw(e.role),
            kind: SessionKind::from_raw(e.session_kind),
            reopened: e.reopened,
        },
        sys::devui_direct_type_t_DEVUI_DIRECT_MESSAGE => Event::Message(Message { raw: e }),
        sys::devui_direct_type_t_DEVUI_DIRECT_ROOM => Event::Room { channel: e.channel, stream: e.stream },
        sys::devui_direct_type_t_DEVUI_DIRECT_CLOSE => Event::Close { channel: e.channel, reason: e.reason },
        _ => return,
    });
}

/// The callback of the direct channels (`devui_on_direct`); `None` removes it. Set it before [`start`](crate::start); as
/// [`on_message`](crate::on_message).
pub fn on_event(cb: Option<Box<EventFn>>) {
    let inside = INSIDE.holds(task());
    // SAFETY: the context goes to devui_on_direct, the C slot of SLOT, whose contract retire.rs relies on
    unsafe {
        SLOT.put(&RETIRE, inside, cb, |ctx| sys::devui_on_direct(if ctx.is_null() { None } else { Some(trampoline) }, ctx))
    };
}

/// Copies to the stream's queue and returns at once (`devui_direct_send`). `stream`: 0 to 15; `flags`:
/// [`TEXT`](crate::TEXT). [`Error::NoMem`](crate::Error::NoMem): no room now, and an [`Event::Room`] comes.
pub fn send(channel: u32, stream: u16, data: &[u8], flags: u32) -> Result<()> {
    // SAFETY: the C copies the bytes before it returns
    check(unsafe { sys::devui_direct_send(channel, stream, data.as_ptr().cast(), data.len(), flags) })
}

/// The answer to a request of the page, in the callback or later, from any thread (`devui_direct_reply`). `Ok` too, and nothing
/// sent, when the page gave up or the connection the request came by went.
pub fn reply(channel: u32, id: u32, data: &[u8], flags: u32) -> Result<()> {
    // SAFETY: as in send
    check(unsafe { sys::devui_direct_reply(channel, id, data.as_ptr().cast(), data.len(), flags) })
}

/// The most a stream's queue holds ([`MAX`] at first) and the mark an [`Event::Room`] waits for (half of it).
pub fn limit(channel: u32, stream: u16, max: usize, low: usize) -> Result<()> {
    check(unsafe { sys::devui_direct_limit(channel, stream, max, low) })
}

/// Throws away what is queued and did not start to go: how many messages.
pub fn flush(channel: u32, stream: u16) -> Result<u32> {
    let mut n = 0;
    check(unsafe { sys::devui_direct_flush(channel, stream, &mut n) })?;
    Ok(n)
}

/// How the live connection goes.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum Path {
    Unknown,
    Direct,
    /// By a TURN server: the page tells, the program cannot see it.
    Relay,
}

/// The state of a stream and of its connection.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub struct Info {
    /// The bytes the page did not confirm yet: the queue's and the ones on their way.
    pub queued: u32,
    /// How long the oldest of them waits.
    pub age: std::time::Duration,
    /// Bytes a second the connection of this stream has carried lately.
    pub rate: u32,
    /// The round trip; `None`: not measured yet.
    pub rtt: Option<std::time::Duration>,
    pub path: Path,
    /// The live streams' connection is up.
    pub open: bool,
}

pub fn info(channel: u32, stream: u16) -> Result<Info> {
    let mut o = std::mem::MaybeUninit::<sys::devui_direct_info_t>::zeroed();
    let size = std::mem::size_of::<sys::devui_direct_info_t>();
    // SAFETY: the C writes at most size bytes; zeros are a valid value of the struct
    let o = unsafe {
        check(sys::devui_direct_info(channel, stream, o.as_mut_ptr(), size))?;
        o.assume_init()
    };
    let ms = |v: u32| std::time::Duration::from_millis(v.into());
    Ok(Info {
        queued: o.queued,
        age: ms(o.age_ms),
        rate: o.rate,
        rtt: u32::try_from(o.rtt_ms).ok().map(ms),
        path: match u32::from(o.path) {
            sys::DEVUI_DIRECT_PATH_DIRECT => Path::Direct,
            sys::DEVUI_DIRECT_PATH_RELAY => Path::Relay,
            _ => Path::Unknown,
        },
        open: o.open,
    })
}

/// Closes a channel: `reason`, one of [`REASONS`] (0: 1000), reaches the page. [`Event::Close`] comes.
pub fn close(channel: u32, reason: u16) -> Result<()> {
    check(unsafe { sys::devui_direct_close(channel, reason) })
}

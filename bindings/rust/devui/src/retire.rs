//! The freeing of a callback swapped out (decision of 16/10, item 12b of the decisions of 15/10).
//!
//! The binding gives the C each closure as the context of its trampoline: a [`Node`] on the heap. Until 16/10 a node
//! replaced was never freed, since the SDK's task might be running it. Now it is freed by the binding's next put of the
//! same slot made outside any callback, which the C's contract makes safe (`devui.h`, `devui_on_message`): once
//! `devui_on_*` returns, called outside a callback, the earlier pair is neither running nor called again in any task.
//!
//! The binding never knows which pair the C holds (two tasks may put at once, and the C's lock orders them), so it does
//! not free "the one before" a put. A put P frees every node whose own put had returned before P started, which the C
//! ordered before P's pair, and so waited for: a counter shared by the puts ([`Retire::seq`]) is taken before P calls
//! the C and after each node's put returns. The node P installs, and any of a put running beside P, stay.
//!
//! A put from inside a callback (in the same task, of either slot) frees nothing: the C does not wait there (it would
//! wait for itself), so an earlier pair may still run, here or in another task. Its node waits for the next put made
//! outside a callback. [`Inside`] tells the binding which tasks are inside one of its trampolines.
//!
//! Nothing here calls the C or the OS: the C's put comes as a closure and the task as a number, so the host tests of
//! `bindings/rust/gen` run this file against a model of the C's contract, with real threads.

use alloc::boxed::Box;
use core::ffi::c_void;
use core::ptr;
use core::sync::atomic::{AtomicPtr, AtomicUsize, Ordering};

/// A closure given to the C: its context points here.
pub struct Node<T: ?Sized> {
    next: *mut Node<T>,
    /// [`Retire::seq`] right after the C's put of this node returned.
    done: usize,
    f: Box<T>,
}

/// One callback slot of the C (devui_on_message's, or devui_on_event's): every node the C was given and the binding
/// has not freed yet, the newest first.
pub struct Slot<T: ?Sized> {
    list: AtomicPtr<Node<T>>,
}

// SAFETY: the nodes are reached only through the atomic head, and each one is taken by one thread at a time (a put
// takes the whole list before it looks at a node); a closure is Send + Sync where the binding uses it (MsgFn, EvFn)
unsafe impl<T: ?Sized + Send + Sync> Sync for Slot<T> {}

/// `a` was taken before `b` (serial arithmetic: a wrap of the counter changes nothing while fewer than half of its
/// values lie between two puts still listed).
fn before(a: usize, b: usize) -> bool {
    (b.wrapping_sub(a) as isize) > 0
}

impl<T: ?Sized> Slot<T> {
    pub const fn new() -> Self {
        Slot { list: AtomicPtr::new(ptr::null_mut()) }
    }

    /// The closure of a context the C gave a trampoline.
    ///
    /// # Safety
    /// `ctx` is a context of this slot that the C passed to the trampoline, during that call.
    pub unsafe fn callee<'a>(ctx: *mut c_void) -> &'a T {
        // SAFETY: the node lives until a put that the C ordered after it returns, which is after this call ends
        unsafe { &*(*(ctx as *const Node<T>)).f }
    }

    fn push(&self, n: *mut Node<T>) {
        let mut head = self.list.load(Ordering::Relaxed);
        loop {
            // SAFETY: n is ours alone until the exchange publishes it
            unsafe { (*n).next = head };
            match self.list.compare_exchange_weak(head, n, Ordering::Release, Ordering::Relaxed) {
                Ok(_) => return,
                Err(now) => head = now,
            }
        }
    }

    /// Puts `f` (None removes the callback) through `c_put`, the C's `devui_on_*` with the trampoline, called with the
    /// new context (null for None). `inside`: the calling task is inside a callback of the binding (then nothing is
    /// freed). Returns how many nodes were freed.
    ///
    /// # Safety
    /// `c_put` hands the context to the C's slot of this [`Slot`], and the C keeps the contract of `devui_cb_put`:
    /// called outside a callback, it returns only once no call of an earlier pair of that slot runs, and none starts.
    pub unsafe fn put(&self, r: &Retire, inside: bool, f: Option<Box<T>>, c_put: impl FnOnce(*mut c_void)) -> usize {
        let start = r.seq.fetch_add(1, Ordering::SeqCst);
        let node = f.map(|f| Box::into_raw(Box::new(Node { next: ptr::null_mut(), done: 0, f })));
        c_put(node.map_or(ptr::null_mut(), |n| n.cast()));
        if let Some(n) = node {
            // SAFETY: not yet listed, so no other put sees it
            unsafe { (*n).done = r.seq.fetch_add(1, Ordering::SeqCst) };
            self.push(n);
        }
        if inside {
            return 0;
        }
        let mut freed = 0;
        let mut taken = self.list.swap(ptr::null_mut(), Ordering::Acquire);
        while !taken.is_null() {
            let n = taken;
            // SAFETY: the list taken is this put's alone
            taken = unsafe { (*n).next };
            if before(unsafe { (*n).done }, start) {
                // SAFETY: its put returned before this one started: the C ordered its pair before ours and, this put
                // being outside any callback, returned only once no call of it ran or could start
                drop(unsafe { Box::from_raw(n) });
                freed += 1;
            } else {
                self.push(n);
            }
        }
        freed
    }
}

/// The counter shared by the puts of every slot.
pub struct Retire {
    seq: AtomicUsize,
}

impl Retire {
    pub const fn new() -> Self {
        Retire { seq: AtomicUsize::new(0) }
    }
}

/// Up to this many tasks inside the binding's callbacks at once are told apart; beyond, every put frees nothing until
/// they leave (the SDK's task calls them, and an app's task only for a factory reset while stopped).
const TASKS: usize = 4;

/// The tasks inside a trampoline of the binding, each with how deep (a callback may make the SDK call another).
pub struct Inside {
    who: [AtomicUsize; TASKS],
    depth: [AtomicUsize; TASKS],
    lost: AtomicUsize,
}

/// A task inside a trampoline, until dropped.
pub struct Entered<'a> {
    inside: &'a Inside,
    slot: Option<usize>,
}

impl Inside {
    #[allow(clippy::declare_interior_mutable_const)]
    const ZERO: AtomicUsize = AtomicUsize::new(0);

    pub const fn new() -> Self {
        Inside { who: [Self::ZERO; TASKS], depth: [Self::ZERO; TASKS], lost: AtomicUsize::new(0) }
    }

    /// The task `me` (never 0) enters a trampoline.
    pub fn enter(&self, me: usize) -> Entered<'_> {
        // only `me` writes `me` into a place, and only `me` clears it: a place that reads `me` is its own
        for i in 0..TASKS {
            if self.who[i].load(Ordering::Relaxed) == me {
                self.depth[i].fetch_add(1, Ordering::Relaxed);
                return Entered { inside: self, slot: Some(i) };
            }
        }
        for i in 0..TASKS {
            if self.who[i].compare_exchange(0, me, Ordering::Acquire, Ordering::Relaxed).is_ok() {
                self.depth[i].store(1, Ordering::Relaxed);
                return Entered { inside: self, slot: Some(i) };
            }
        }
        self.lost.fetch_add(1, Ordering::SeqCst);
        Entered { inside: self, slot: None }
    }

    /// Whether the task `me` is inside a trampoline now (or may be: a task with no place counts every task in).
    pub fn holds(&self, me: usize) -> bool {
        self.lost.load(Ordering::SeqCst) != 0 || self.who.iter().any(|w| w.load(Ordering::Relaxed) == me)
    }
}

impl Drop for Entered<'_> {
    fn drop(&mut self) {
        match self.slot {
            Some(i) => {
                if self.inside.depth[i].fetch_sub(1, Ordering::Relaxed) == 1 {
                    self.inside.who[i].store(0, Ordering::Release);
                }
            }
            None => {
                self.inside.lost.fetch_sub(1, Ordering::SeqCst);
            }
        }
    }
}

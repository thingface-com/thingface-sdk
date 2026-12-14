//! Host tests of `devui/src/retire.rs` (decision of 16/10, item 12b): the binding frees a callback swapped out, never
//! one that may still run. They run the file against a model of the C's slot (`core/src/devui_cb.c`, `devui_cb_put`,
//! `devui_cb_begin`, `devui_cb_end`) with real threads: the pair under a lock, a put outside a callback waiting for
//! every call of an earlier pair in another thread, and a put inside one never waiting.

use std::cell::Cell;
use std::ffi::c_void;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use crate::retire::{Inside, Retire, Slot};

/// What the binding gives the C: one closure per callback, called with nothing (the message does not matter here).
type F = dyn Fn() + Send + Sync;

static NEXT_TASK: AtomicUsize = AtomicUsize::new(1);
thread_local! {
    static TASK: Cell<usize> = const { Cell::new(0) };
}

/// The calling thread as a number, never 0 (xTaskGetCurrentTaskHandle on the board).
fn task() -> usize {
    TASK.with(|t| {
        if t.get() == 0 {
            t.set(NEXT_TASK.fetch_add(1, Ordering::Relaxed));
        }
        t.get()
    })
}

/// The C's slot of one group, as devui_cb.c keeps it.
#[derive(Default)]
struct CState {
    ctx: usize, // 0: no callback
    gen: u32,
    calls: Vec<(u32, usize)>, // the calls in progress: (the gen they started with, the thread)
}

struct Model {
    c: Mutex<CState>,
    slot: Slot<F>,
    retire: Retire,
    inside: Inside,
    put_waits: AtomicUsize, // the C's puts that waited for a call (the stress must have some)
}

impl Model {
    fn new() -> Self {
        Model {
            c: Mutex::new(CState::default()),
            slot: Slot::new(),
            retire: Retire::new(),
            inside: Inside::new(),
            put_waits: AtomicUsize::new(0),
        }
    }

    /// devui_cb_put: the pair under the lock; outside a call of the group, wait until no call of an earlier pair runs
    /// in another thread.
    fn c_put(&self, ctx: *mut c_void) {
        let me = task();
        let gen;
        let inside;
        {
            let mut c = self.c.lock().unwrap();
            c.ctx = ctx as usize;
            c.gen = c.gen.wrapping_add(1);
            gen = c.gen;
            inside = c.calls.iter().any(|&(_, who)| who == me);
        }
        if inside {
            return;
        }
        let mut waited = false;
        loop {
            let busy = self.c.lock().unwrap().calls.iter().any(|&(g, who)| who != me && g.wrapping_sub(gen) > 0x7FFF_FFFF);
            if !busy {
                break;
            }
            waited = true;
            std::thread::yield_now();
        }
        if waited {
            self.put_waits.fetch_add(1, Ordering::Relaxed);
        }
    }

    /// The binding's on_message: retire.rs over the model's put.
    fn put(&self, f: Option<Box<F>>) -> usize {
        let inside = self.inside.holds(task());
        unsafe { self.slot.put(&self.retire, inside, f, |ctx| self.c_put(ctx)) }
    }

    /// The SDK's task delivering one message: devui_cb_begin, the trampoline, devui_cb_end.
    fn call(&self) -> bool {
        let me = task();
        let (ctx, gen) = {
            let mut c = self.c.lock().unwrap();
            if c.ctx == 0 {
                return false;
            }
            let gen = c.gen;
            c.calls.push((gen, me));
            (c.ctx, gen)
        };
        {
            // the trampoline
            let _in = self.inside.enter(me);
            let f = unsafe { Slot::<F>::callee(ctx as *mut c_void) };
            f();
        }
        let mut c = self.c.lock().unwrap();
        let i = c.calls.iter().position(|&x| x == (gen, me)).unwrap();
        c.calls.remove(i);
        true
    }
}

/// A closure that knows whether it was dropped: its `alive` turns false when the binding frees it.
struct Canary {
    alive: Arc<AtomicBool>,
    drops: Arc<AtomicUsize>,
}

impl Drop for Canary {
    fn drop(&mut self) {
        self.alive.store(false, Ordering::SeqCst);
        self.drops.fetch_add(1, Ordering::SeqCst);
    }
}

fn canary(drops: &Arc<AtomicUsize>) -> (Arc<AtomicBool>, Canary) {
    let alive = Arc::new(AtomicBool::new(true));
    (alive.clone(), Canary { alive, drops: drops.clone() })
}

#[test]
fn a_callback_swapped_outside_is_freed_at_once() {
    let m = Model::new();
    let drops = Arc::new(AtomicUsize::new(0));
    let (a_alive, a) = canary(&drops);
    let (b_alive, b) = canary(&drops);
    assert_eq!(m.put(Some(Box::new(move || { let _ = &a; }))), 0);
    assert!(m.call());
    assert_eq!(m.put(Some(Box::new(move || { let _ = &b; }))), 1);
    assert!(!a_alive.load(Ordering::SeqCst) && b_alive.load(Ordering::SeqCst));
    assert!(m.call());
    assert_eq!(m.put(None), 1); // the removal frees the last one
    assert!(!b_alive.load(Ordering::SeqCst));
    assert_eq!(drops.load(Ordering::SeqCst), 2);
    assert!(!m.call());
    assert_eq!(m.put(None), 0);
}

#[test]
fn a_callback_that_swaps_itself_is_not_freed_while_it_runs() {
    let m = Arc::new(Model::new());
    let drops = Arc::new(AtomicUsize::new(0));
    let (a_alive, a) = canary(&drops);
    let (b_alive, b) = canary(&drops);
    let b = Mutex::new(Some(b));
    let seen = Arc::new(AtomicBool::new(false));
    let (m2, seen2) = (m.clone(), seen.clone());
    // A puts B from inside its own call (the C does not wait there), then still uses what it captured
    m.put(Some(Box::new(move || {
        let b = b.lock().unwrap().take();
        if let Some(b) = b {
            assert_eq!(m2.put(Some(Box::new(move || { let _ = &b; }))), 0); // nothing freed from inside
            assert!(a.alive.load(Ordering::SeqCst), "A was freed while its call ran");
            seen2.store(true, Ordering::SeqCst);
        }
    })));
    assert!(m.call());
    assert!(seen.load(Ordering::SeqCst));
    assert!(a_alive.load(Ordering::SeqCst)); // left for the next put from outside
    assert!(m.call()); // B's
    assert_eq!(m.put(None), 2); // A and B, both before this put started
    assert!(!a_alive.load(Ordering::SeqCst) && !b_alive.load(Ordering::SeqCst));
    assert_eq!(drops.load(Ordering::SeqCst), 2);
    // a removal from inside its own call: freed by the next put from outside
    let m3 = m.clone();
    let (c_alive, c) = canary(&drops);
    m.put(Some(Box::new(move || {
        let _ = &c;
        m3.put(None);
    })));
    assert!(m.call());
    assert!(c_alive.load(Ordering::SeqCst));
    assert_eq!(m.put(None), 1);
    assert!(!c_alive.load(Ordering::SeqCst));
}

#[test]
fn a_put_from_outside_waits_and_then_frees_the_running_one() {
    let m = Arc::new(Model::new());
    let drops = Arc::new(AtomicUsize::new(0));
    let (a_alive, a) = canary(&drops);
    let running = Arc::new(AtomicBool::new(false));
    let release = Arc::new(AtomicBool::new(false));
    let (r2, rel2) = (running.clone(), release.clone());
    m.put(Some(Box::new(move || {
        r2.store(true, Ordering::SeqCst);
        while !rel2.load(Ordering::SeqCst) {
            std::thread::sleep(Duration::from_millis(1));
        }
        assert!(a.alive.load(Ordering::SeqCst), "A was freed while its call ran");
    })));
    let m2 = m.clone();
    let caller = std::thread::spawn(move || assert!(m2.call()));
    while !running.load(Ordering::SeqCst) {
        std::thread::sleep(Duration::from_millis(1));
    }
    let m3 = m.clone();
    let swapper = std::thread::spawn(move || m3.put(None));
    std::thread::sleep(Duration::from_millis(100));
    assert!(a_alive.load(Ordering::SeqCst) && !swapper.is_finished()); // the C's put waits for the call
    release.store(true, Ordering::SeqCst);
    caller.join().unwrap();
    assert_eq!(swapper.join().unwrap(), 1);
    assert!(!a_alive.load(Ordering::SeqCst));
}

/// Two "SDK tasks" call the slot without pause while one task swaps fresh closures from outside and the callbacks
/// themselves swap from inside now and then: no call ever runs a closure already freed, and at the end, after a put
/// from outside, every closure but none is freed (no leak).
#[test]
fn stress_no_call_of_a_freed_closure_and_no_leak() {
    let ms = std::env::var("DEVUI_RETIRE_STRESS_MS").ok().and_then(|v| v.parse().ok()).unwrap_or(1000u64);
    let m = Arc::new(Model::new());
    let drops = Arc::new(AtomicUsize::new(0));
    let made = Arc::new(AtomicUsize::new(0));
    let dead_calls = Arc::new(AtomicUsize::new(0));
    let calls = Arc::new(AtomicUsize::new(0));
    let stop = Arc::new(AtomicBool::new(false));

    fn make(
        m: &Arc<Model>,
        drops: &Arc<AtomicUsize>,
        made: &Arc<AtomicUsize>,
        dead: &Arc<AtomicUsize>,
        calls: &Arc<AtomicUsize>,
        depth: u32,
    ) -> Box<F> {
        let (_, c) = canary(drops);
        let n = made.fetch_add(1, Ordering::SeqCst);
        let (m, drops, made, dead, calls) = (m.clone(), drops.clone(), made.clone(), dead.clone(), calls.clone());
        Box::new(move || {
            if !c.alive.load(Ordering::SeqCst) {
                dead.fetch_add(1, Ordering::SeqCst);
            }
            for _ in 0..50 {
                std::hint::spin_loop();
            }
            if n % 64 == 0 && depth == 0 {
                // a swap from inside, now and then
                m.put(Some(make(&m, &drops, &made, &dead, &calls, 1)));
            }
            if !c.alive.load(Ordering::SeqCst) {
                dead.fetch_add(1, Ordering::SeqCst);
            }
            calls.fetch_add(1, Ordering::Relaxed);
        })
    }

    let callers: Vec<_> = (0..2)
        .map(|_| {
            let (m, stop) = (m.clone(), stop.clone());
            std::thread::spawn(move || {
                while !stop.load(Ordering::SeqCst) {
                    m.call();
                }
            })
        })
        .collect();
    let swapper = {
        let (m, drops, made, dead, calls, stop) =
            (m.clone(), drops.clone(), made.clone(), dead_calls.clone(), calls.clone(), stop.clone());
        std::thread::spawn(move || {
            let mut freed = 0;
            while !stop.load(Ordering::SeqCst) {
                freed += m.put(Some(make(&m, &drops, &made, &dead, &calls, 0)));
            }
            freed
        })
    };
    let end = Instant::now() + Duration::from_millis(ms);
    while Instant::now() < end {
        std::thread::sleep(Duration::from_millis(10));
    }
    stop.store(true, Ordering::SeqCst);
    for c in callers {
        c.join().unwrap();
    }
    let freed_by_swapper = swapper.join().unwrap();
    let last = m.put(None);
    let (made, drops) = (made.load(Ordering::SeqCst), drops.load(Ordering::SeqCst));
    println!(
        "stress {ms} ms: {made} closures, {} calls, {} puts that waited, {freed_by_swapper} + {last} freed, {} calls of \
         a freed one",
        calls.load(Ordering::SeqCst),
        m.put_waits.load(Ordering::SeqCst),
        dead_calls.load(Ordering::SeqCst)
    );
    assert_eq!(dead_calls.load(Ordering::SeqCst), 0, "a call ran a closure already freed");
    assert_eq!(drops, made, "closures left behind after a put from outside");
    // control: the race was there to be lost (calls, swaps from both sides, puts that had to wait)
    assert!(calls.load(Ordering::SeqCst) > 1000 && made > 100 && m.put_waits.load(Ordering::SeqCst) > 0);
}

#[test]
fn inside_tells_tasks_apart_and_counts_depth() {
    let i = Inside::new();
    assert!(!i.holds(7));
    {
        let _a = i.enter(7);
        assert!(i.holds(7) && !i.holds(8));
        {
            let _b = i.enter(7); // a callback that makes the SDK call another, in the same task
            assert!(i.holds(7));
        }
        assert!(i.holds(7)); // still in the outer one
    }
    assert!(!i.holds(7));
    // more tasks than places: every put counts as inside until the extra one leaves
    let held: Vec<_> = (1..=4).map(|t| i.enter(t)).collect();
    assert!(!i.holds(9));
    let extra = i.enter(5);
    assert!(i.holds(9) && i.holds(5));
    drop(extra);
    assert!(!i.holds(9) && !i.holds(5));
    drop(held);
    assert!(!i.holds(1));
}

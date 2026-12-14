//! The portrait of the SDK in the log (F1 T3.4, scope §17.2), every 10 s, from a task of its own: connected and for
//! how long, the reconnections, the last reason of OFFLINE with its close code and age, the stack the SDK's task left
//! unused and where that stack is, and the memory (on the P4, the DMA-capable DRAM: scope §17). Two lines:
//!
//! ```text
//! retrato: devui estado=online há=123s reconexões=1 último_offline=rede/0 há 140s folga_pilha=3972B pilha_sdk=0x4ff1...(DRAM)
//! retrato: memória dma_livre=417759 dma_min=343444 dma_maior=303104 interna_livre=... psram_livre=... uptime=263s
//! ```

use std::sync::atomic::{AtomicBool, AtomicU16, AtomicU32, AtomicU8, Ordering};
use std::time::Duration;

use esp_idf_svc::sys;
use log::info;

/// ms since boot when the current connection went online (0: offline); the first time online (0: never).
static ONLINE_AT: AtomicU32 = AtomicU32::new(0);
static FIRST_ONLINE: AtomicU32 = AtomicU32::new(0);
static RECONNECTS: AtomicU32 = AtomicU32::new(0);
/// The last OFFLINE: its reason (NONE: none yet), its close code and when (ms since boot).
const NONE: u8 = 0xFF;
static OFF_REASON: AtomicU8 = AtomicU8::new(NONE);
static OFF_CODE: AtomicU16 = AtomicU16::new(0);
static OFF_AT: AtomicU32 = AtomicU32::new(0);
static SDK_ON: AtomicBool = AtomicBool::new(false);

/// The SDK went online at `t` ms; true the first time.
pub fn online(t: u32) -> bool {
    let t = t.max(1);
    ONLINE_AT.store(t, Ordering::Relaxed);
    if FIRST_ONLINE.compare_exchange(0, t, Ordering::Relaxed, Ordering::Relaxed).is_ok() {
        return true;
    }
    RECONNECTS.fetch_add(1, Ordering::Relaxed);
    false
}

pub fn offline(reason: devui::OfflineReason, close_code: u16, t: u32) {
    ONLINE_AT.store(0, Ordering::Relaxed);
    OFF_REASON.store(reason_code(reason), Ordering::Relaxed);
    OFF_CODE.store(close_code, Ordering::Relaxed);
    OFF_AT.store(t.max(1), Ordering::Relaxed);
}

fn reason_code(r: devui::OfflineReason) -> u8 {
    use devui::OfflineReason::*;
    match r {
        Unknown => 0,
        Network => 1,
        Cloud => 2,
        Device => 3,
        Silent => 4,
        SendStalled => 5,
        Stopped => 6,
        Other(n) => n,
        _ => 0, // a reason of a later SDK (the enum is #[non_exhaustive]): unknown here
    }
}

const NAMES: [&str; 7] = ["?", "rede", "nuvem", "dispositivo", "silêncio", "envio_parado", "parada"];

pub fn reason_name(r: devui::OfflineReason) -> &'static str {
    NAMES.get(reason_code(r) as usize).copied().unwrap_or("?")
}

/// The SDK's portrait for the page ("Estado da placa", T3.5): the same counters as the log line, as a JSON object.
pub fn devui_json(now: u32, slack_devui: u32, slack_owner: u32, dropped: u32) -> String {
    let secs = |t: u32| now.saturating_sub(t) / 1000;
    let estado = match devui::status() {
        devui::Status::Online => "online",
        devui::Status::Connecting => "conectando",
        devui::Status::Stopped => "parado",
        devui::Status::Other(_) => "?",
        _ => "?", // a state of a later SDK (the enum is #[non_exhaustive])
    };
    let online_at = ONLINE_AT.load(Ordering::Relaxed);
    let online = if online_at != 0 { format!("\"online_s\":{},", secs(online_at)) } else { String::new() };
    let off = match OFF_REASON.load(Ordering::Relaxed) {
        NONE => "null".to_string(),
        r => format!(
            "{{\"motivo\":\"{}\",\"codigo\":{},\"ha_s\":{}}}",
            NAMES.get(r as usize).copied().unwrap_or("?"),
            OFF_CODE.load(Ordering::Relaxed),
            secs(OFF_AT.load(Ordering::Relaxed))
        ),
    };
    format!(
        "{{\"estado\":\"{estado}\",{online}\"reconexoes\":{},\"ultimo_offline\":{off},\"folga_pilha\":{slack_devui},\"folga_pilha_dona\":{slack_owner},\"descartados\":{dropped}}}",
        RECONNECTS.load(Ordering::Relaxed)
    )
}

/// The region of an address of the P4 (soc.h of the ESP-IDF 5.5: L2MEM, LP-SRAM, TCM, PSRAM); elsewhere unnamed.
fn region(p: usize) -> &'static str {
    if cfg!(esp32p4) {
        match p {
            0x4ff0_0000..=0x4ffb_ffff => "DRAM",
            0x5010_8000..=0x5010_ffff => "LP-SRAM",
            0x3010_0000..=0x3010_1fff => "TCM",
            0x4800_0000..=0x4bff_ffff => "PSRAM",
            _ => "?",
        }
    } else {
        "-"
    }
}

fn line() {
    let now = (unsafe { sys::esp_timer_get_time() } / 1000) as u32;
    let secs = |t: u32| now.saturating_sub(t) / 1000;
    let estado = if !SDK_ON.load(Ordering::Relaxed) {
        "desligado".to_string()
    } else {
        match devui::status() {
            devui::Status::Online => format!("online há={}s", secs(ONLINE_AT.load(Ordering::Relaxed))),
            devui::Status::Connecting => "conectando".to_string(),
            devui::Status::Stopped => "parado".to_string(),
            devui::Status::Other(n) => format!("?{n}"),
            _ => "?".to_string(), // a state of a later SDK (the enum is #[non_exhaustive])
        }
    };
    let off = match OFF_REASON.load(Ordering::Relaxed) {
        NONE => "nenhum".to_string(),
        r => format!(
            "{}/{} há {}s",
            NAMES.get(r as usize).copied().unwrap_or("?"),
            OFF_CODE.load(Ordering::Relaxed),
            secs(OFF_AT.load(Ordering::Relaxed))
        ),
    };
    // the SDK's task, by name: its unused stack (bytes on the ESP-IDF) and where its stack starts
    let task = unsafe { sys::xTaskGetHandle(c"devui".as_ptr()) };
    let (slack, stack) = if task.is_null() {
        ("-".to_string(), "-".to_string())
    } else {
        let p = unsafe { sys::pxTaskGetStackStart(task) } as usize;
        (format!("{}B", unsafe { sys::uxTaskGetStackHighWaterMark(task) }), format!("{p:#x}({})", region(p)))
    };
    info!(
        target: "retrato",
        "devui estado={estado} reconexões={} último_offline={off} folga_pilha={slack} pilha_sdk={stack}{}",
        RECONNECTS.load(Ordering::Relaxed),
        crate::serial::portrait_extra()
    );
    let dma = sys::MALLOC_CAP_DMA | sys::MALLOC_CAP_INTERNAL;
    unsafe {
        info!(
            target: "retrato",
            "memória dma_livre={} dma_min={} dma_maior={} interna_livre={} interna_min={} psram_livre={} uptime={}s",
            sys::heap_caps_get_free_size(dma),
            sys::heap_caps_get_minimum_free_size(dma),
            sys::heap_caps_get_largest_free_block(dma),
            sys::heap_caps_get_free_size(sys::MALLOC_CAP_INTERNAL),
            sys::heap_caps_get_minimum_free_size(sys::MALLOC_CAP_INTERNAL),
            sys::heap_caps_get_free_size(sys::MALLOC_CAP_SPIRAM),
            now / 1000
        );
    }
}

/// The portrait every 10 s, the first one now (before the SDK starts: the memory without it).
pub fn start(sdk_on: bool) {
    SDK_ON.store(sdk_on, Ordering::Relaxed);
    line();
    std::thread::Builder::new()
        .name("retrato".into())
        .stack_size(6144)
        .spawn(|| loop {
            std::thread::sleep(Duration::from_secs(10));
            line();
        })
        .expect("the portrait's task");
}

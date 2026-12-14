//! The remote firmware update from Rust (`devui-ota`, SDK 1.6.0), with the local setting `DEVUI_OTA_KEY` (the
//! product's firmware key, the portal's "Public key (hex)"); off without it. The rules of a product that must not be
//! updated at the wrong time:
//!
//! - **no downgrade**: an offer whose version is not newer than this firmware's (`CARGO_PKG_VERSION`) is refused;
//! - **busy**: while the board is busy (`devui-ota ocupado=1` on the serial, as a car that moves), an offer is deferred
//!   for 60 s, and an image already verified waits for the restart until it is free again (`ocupado=0`);
//! - **the confirmation by the app** (`DEVUI_OTA_CONFIRMA=app`): the new image confirms itself 60 s after the boot,
//!   with no need of the cloud (`devui_ota::mark_valid`), for a device that may stay offline after an update; by
//!   default (`sdk`) the SDK confirms it after its first connection.
//!
//! The hooks run in the SDK's task: they read atomics and answer, never wait. The restart later and the confirmation
//! by the app run in this module's thread.

use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::time::Duration;

use devui_ota::{Decision, Hooks, Offer, Phase, Ready};
use log::{info, warn};

/// The board is busy: defer the offers and the restart (the serial's `devui-ota ocupado=1`).
pub static BUSY: AtomicBool = AtomicBool::new(false);
/// The release verified and promoted whose restart waits (0: none).
static WAITING: AtomicU32 = AtomicU32::new(0);

/// A version "X.Y.Z" as numbers (missing parts are 0); `None` when it is not one.
fn parse(v: &str) -> Option<(u32, u32, u32)> {
    let mut it = v.trim().split('.').map(|p| p.parse::<u32>());
    let a = it.next()?.ok()?;
    let b = it.next().transpose().ok()?.unwrap_or(0);
    let c = it.next().transpose().ok()?.unwrap_or(0);
    it.next().is_none().then_some((a, b, c))
}

/// The answer to an offer, in the SDK's task.
fn on_offer(o: &Offer<'_>) -> Decision {
    let mine = parse(env!("CARGO_PKG_VERSION"));
    let d = match (parse(o.version()), mine) {
        (Some(new), Some(cur)) if new > cur => {
            if BUSY.load(Ordering::Relaxed) {
                Decision::Defer { retry_after_ms: 60_000 }
            } else {
                Decision::Accept
            }
        }
        _ => Decision::Refuse, // older, the same, or a version this firmware cannot compare: never a downgrade
    };
    info!("ota: oferta da release {} (versão {}, segurança {}): {d:?}", o.release, o.version(), o.security_version);
    d
}

/// The image is verified and promoted, in the SDK's task: restart now, or when the board is free.
fn on_ready(release: u32) -> Ready {
    if BUSY.load(Ordering::Relaxed) {
        WAITING.store(release, Ordering::Relaxed);
        Ready::RestartLater
    } else {
        Ready::RestartNow
    }
}

/// Starts the OTA (before devui::start), and the thread of the restart later and of the confirmation by the app.
pub fn start(key: Option<&'static [[u8; 32]]>, app_confirms: bool) {
    let Some(keys) = key else {
        info!("ota: sem DEVUI_OTA_KEY, a atualização remota fica desligada");
        return;
    };
    let hooks = Hooks { on_offer: Some(Box::new(on_offer)), on_ready: Some(Box::new(on_ready)), is_healthy: None };
    match devui_ota::begin(&devui_ota::Options { keys: Some(keys), ..Default::default() }, hooks) {
        Ok(()) => info!("ota: ligada, fase {:?}", devui_ota::state()),
        Err(e) => return warn!("ota: devui_ota::begin: {e:?}"),
    }
    std::thread::Builder::new()
        .name("atualizacao".into())
        .stack_size(4096)
        .spawn(move || run(app_confirms))
        .expect("the update's task");
}

fn run(app_confirms: bool) {
    // the release's attachment of the image running (1.7.0, CONFIG_DEVUI_OTA_ATTACHMENTS): a product with a coprocessor
    // updates it from here, only after the new image confirmed itself (1.8.0); this example only says what it found
    match devui_ota::attachment("c6") {
        Ok(Some(a)) => info!(
            "ota: anexo c6 {} da release {}: {} bytes na partição {:?}",
            a.version(),
            a.release,
            a.size,
            a.partition.address
        ),
        Ok(None) => info!("ota: a imagem que roda não tem anexo c6"),
        Err(e) => info!("ota: anexos: {e:?}"),
    }
    // the confirmation by the app: up 60 s after the boot of a new image, whatever the cloud
    if app_confirms && devui_ota::state() == Phase::Confirming {
        std::thread::sleep(Duration::from_secs(60));
        match devui_ota::mark_valid() {
            Ok(()) => info!("ota: imagem nova confirmada pelo app, 60 s de pé"),
            Err(e) => warn!("ota: mark_valid: {e:?}"),
        }
    }
    // the record (1.8.0), whether a partition or a devui_ota::Destination (begin_with) took it: what the image running
    // expects, and the release confirmed before it (the one to go back to)
    for before in [false, true] {
        let which = if before { "anterior" } else { "da imagem" };
        match devui_ota::attachment_info("c6", before) {
            Ok(Some(a)) => info!("ota: c6 {which} {} da release {} ({} bytes)", a.version(), a.release, a.size),
            Ok(None) => info!("ota: sem registro do c6 {which}"),
            Err(e) => info!("ota: registro do c6: {e:?}"),
        }
    }
    let mut last = None;
    loop {
        std::thread::sleep(Duration::from_secs(1));
        let p = devui_ota::progress();
        if p.phase == Phase::Downloading && last != Some(p.percent / 10) {
            last = Some(p.percent / 10);
            info!("ota: baixando a release {}: {}% ({} de {} bytes)", p.release, p.percent, p.received, p.total);
        }
        let release = WAITING.load(Ordering::Relaxed);
        if release != 0 && !BUSY.load(Ordering::Relaxed) {
            info!("ota: placa livre, reiniciando para a release {release}");
            if let Err(e) = devui_ota::restart_now() {
                warn!("ota: restart_now: {e:?}");
                WAITING.store(0, Ordering::Relaxed);
            }
        }
    }
}

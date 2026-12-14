//! A file sent to the cloud from Rust (`devui-file`, SDK 1.14.0; spec §13n): at the first connection of a boot, a file
//! of `DEVUI_FILE_BYTES` bytes (off without it), made up here, the same bytes at every boot. An upload a restart or a
//! power cut left half way resumes: the cloud says which parts it has, and only the others go (`examples/arquivo`).
//!
//! `devui_file::send` blocks until the cloud has the file, so it runs in a thread of its own; the event callback (the
//! SDK's task) only wakes it.

use std::sync::mpsc::{sync_channel, Receiver, SyncSender};
use std::sync::OnceLock;

use log::{info, warn};

static TX: OnceLock<SyncSender<()>> = OnceLock::new();

/// The file: byte `i` is a mix of `i`. A product reads its own from an SD card or the flash, by the offset.
struct MadeUp;

impl devui_file::Source for MadeUp {
    fn read(&mut self, offset: u32, buf: &mut [u8]) -> Result<(), ()> {
        for (k, b) in buf.iter_mut().enumerate() {
            *b = ((offset.wrapping_add(k as u32)).wrapping_mul(2_654_435_761) >> 24) as u8;
        }
        Ok(())
    }

    fn progress(&mut self, sent: u32, total: u32) {
        info!("arquivo: {sent} de {total} bytes na nuvem ({}%)", u64::from(sent) * 100 / u64::from(total));
    }
}

/// The thread, before the SDK starts; nothing when the size is not set.
pub fn start(bytes: Option<u32>) {
    let Some(bytes) = bytes else { return };
    let (tx, rx) = sync_channel(1);
    TX.set(tx).ok();
    std::thread::Builder::new()
        .name("arquivo".into())
        .stack_size(8192) // the request's JSON and the TLS of each part run here
        .spawn(move || run(bytes, rx))
        .expect("the file's task");
}

/// From the event callback (the SDK's task): never blocks.
pub fn online() {
    if let Some(tx) = TX.get() {
        let _ = tx.try_send(());
    }
}

fn run(bytes: u32, rx: Receiver<()>) {
    // the first connection of the boot
    if rx.recv().is_err() {
        return;
    }
    let mut o = devui_file::Options::new("exemplo-rust.bin", bytes);
    o.patience_s = 600; // 10 min with nothing going before giving up
    loop {
        info!("arquivo: enviando exemplo-rust.bin, {bytes} bytes");
        match devui_file::send(&o, &mut MadeUp) {
            Ok(s) => {
                let how = if s.resumed { " (retomado)" } else { "" };
                return info!("arquivo: na nuvem{how}: {} guardado até {}", s.id, s.expires);
            }
            // what a later call may finish: at the next connection, from what the cloud already has
            Err(e) if e.resumable() => {
                warn!("arquivo: parou ({e:?}): continua na próxima conexão");
                if rx.recv().is_err() {
                    return;
                }
            }
            Err(e) => return warn!("arquivo: não foi: {e:?}"),
        }
    }
}

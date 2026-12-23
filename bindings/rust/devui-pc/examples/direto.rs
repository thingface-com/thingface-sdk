//! The direct channel: the page downloads the files of a folder and draws a signal of 1,000 samples a second, straight from
//! this program and not through the cloud. Its page is examples/computador/direto.html.
//!
//!     cargo run --example direto --features vendored,direct -- <data folder> <folder to share> [pk_...]
//!
//! What the page asks for, as text requests: `lista` (a line for each file: size, tab, name) and `ler <from> <name>` (up to
//! 1 MB from there; nothing at the end). The signal goes in the stream 1: f32, little-endian, 20 at a time.

use std::collections::HashSet;
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::sync::{mpsc, Arc, Mutex};
use std::time::{Duration, Instant};

const PIECE: u64 = 1 << 20;
const SIGNAL: u16 = 1;

/// The files the page may see: the ones right in the folder. A name it asks for is one of these, never a path.
fn files(dir: &Path) -> Vec<(String, u64)> {
    let mut v: Vec<_> = std::fs::read_dir(dir)
        .into_iter()
        .flatten()
        .flatten()
        .filter_map(|e| {
            let m = e.metadata().ok()?; // of the link itself: one that points out of the folder is not shared
            m.is_file().then_some((e.file_name().into_string().ok()?, m.len()))
        })
        .collect();
    v.sort();
    v
}

fn answer(dir: &Path, ask: &str) -> std::io::Result<Vec<u8>> {
    if ask == "lista" {
        return Ok(files(dir).iter().map(|(n, len)| format!("{len}\t{n}\n")).collect::<String>().into_bytes());
    }
    let (from, name) = ask.strip_prefix("ler ").and_then(|r| r.split_once(' ')).unwrap_or(("", ""));
    let mut out = Vec::new();
    if let (Ok(from), true) = (from.parse(), files(dir).iter().any(|(n, _)| n == name)) {
        let mut f = std::fs::File::open(dir.join(name))?;
        f.seek(SeekFrom::Start(from))?;
        f.take(PIECE).read_to_end(&mut out)?;
    }
    Ok(out)
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut args = std::env::args().skip(1);
    let usage = "usage: direto <data folder> <folder to share> [project key]";
    let (data, share) = (args.next().ok_or(usage)?, PathBuf::from(args.next().ok_or(usage)?));
    let open = Arc::new(Mutex::new(HashSet::new()));
    let (tx, rx) = mpsc::channel::<(u32, u32, String)>();

    let channels = open.clone();
    devui::direct::on_event(Some(Box::new(move |e| match e {
        devui::direct::Event::Open { channel, .. } => {
            println!("canal {channel} abriu");
            channels.lock().unwrap().insert(channel);
        }
        devui::direct::Event::Close { channel, reason, .. } => {
            println!("canal {channel} fechou ({reason})");
            channels.lock().unwrap().remove(&channel);
        }
        devui::direct::Event::Message(m) if m.is_request() => {
            let _ = tx.send((m.channel(), m.id(), m.text().unwrap_or("").to_owned()));
        }
        _ => {}
    })));
    // the disk in a thread of its own; at most 16 requests a channel wait here, and their answers fit in the queue one at a time
    std::thread::spawn(move || {
        for (channel, id, ask) in rx {
            let bytes = answer(&share, &ask).unwrap_or_else(|e| {
                println!("{ask}: {e}");
                Vec::new()
            });
            while devui::direct::reply(channel, id, &bytes, 0) == Err(devui::Error::NoMem) {
                std::thread::sleep(Duration::from_millis(5));
            }
        }
    });
    devui::on_event(Some(Box::new(|e| match e {
        devui::Event::PairCode { code, url, ttl_s, .. } => {
            println!("codigo {}-{} ({} min) {}", &code[..4], &code[4..], ttl_s / 60, url.unwrap_or(""));
        }
        devui::Event::Unpaired => {
            let _ = devui::pair_begin();
        }
        e => println!("{e:?}"),
    })));

    let mut cfg = devui::Config::new(data, env!("CARGO_PKG_VERSION"));
    cfg.project_key = args.next();
    cfg.direct = true;
    if let Ok(host) = std::env::var("ENDPOINT_HOST") {
        let port = std::env::var("ENDPOINT_PORT")?.parse()?;
        cfg.endpoint = Some(devui::Endpoint::new(host, port, std::fs::read_to_string(std::env::var("ENDPOINT_CA")?)?));
    }
    devui::start(&cfg)?;
    println!("dispositivo {}", devui::device_id().unwrap_or_default());
    match devui::pair_begin() {
        Ok(()) | Err(devui::Error::HasOwner) => {}
        Err(e) => return Err(e.into()),
    }

    let begin = Instant::now();
    let mut tick = 0u64;
    loop {
        let batch: Vec<u8> = (0..20)
            .flat_map(|i| {
                let t = (tick * 20 + i) as f32 / 1000.0;
                (f32::sin(t * 9.0) + 0.3 * f32::sin(t * 170.0)).to_le_bytes()
            })
            .collect();
        for &c in open.lock().unwrap().iter() {
            // live: on a slow network what is old is thrown away, instead of the page seeing it late
            if devui::direct::info(c, SIGNAL).is_ok_and(|i| i.age > Duration::from_secs(1)) {
                let _ = devui::direct::flush(c, SIGNAL);
            }
            let _ = devui::direct::send(c, SIGNAL, &batch, 0);
        }
        std::thread::sleep((begin + Duration::from_millis(20 * (tick + 1))).saturating_duration_since(Instant::now()));
        tick += 1;
    }
}

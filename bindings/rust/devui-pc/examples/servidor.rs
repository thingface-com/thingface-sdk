//! A program that is a device: it pairs by a code in the terminal, answers the page and tells the state of the machine every
//! 5 seconds. The shape of a real one: the callbacks only hand things over, and the work is in a thread of its own.
//!
//!     cargo run --example servidor --features vendored -- <data folder> [pk_...]
//!
//! ENDPOINT_HOST, ENDPOINT_PORT and ENDPOINT_CA (a PEM file) point it at a test gateway.

use std::sync::mpsc;
use std::time::Duration;

enum Work {
    Ask(devui::Request, String),
    Tell,
}

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut args = std::env::args().skip(1);
    let dir = args.next().ok_or("usage: servidor <data folder> [project key]")?;
    let (tx, rx) = mpsc::channel::<Work>();

    let events = tx.clone();
    devui::on_event(Some(Box::new(move |e| match e {
        devui::Event::PairCode { code, url, ttl_s, .. } => {
            println!("codigo {}-{} ({} min) {}", &code[..4], &code[4..], ttl_s / 60, url.unwrap_or(""));
        }
        devui::Event::SessionOpen { session, role, .. } => {
            println!("aba {session} abriu ({role:?})");
            let _ = events.send(Work::Tell);
        }
        // unlinked in the portal: it can be paired again
        devui::Event::Unpaired => {
            let _ = devui::pair_begin();
        }
        e => println!("{e:?}"),
    })));
    devui::on_message(Some(Box::new(move |m| {
        if let (true, Some(t)) = (m.is_request(), m.text()) {
            // a question that only reads, answered as such: asked by a server or by another device again and again, it
            // does not fill the device's events
            if t == "versao" {
                let _ = m.reply_read_only(devui::c_version().as_bytes());
                return;
            }
            let _ = tx.send(Work::Ask(m.request(), t.to_owned()));
        }
    })));

    let mut cfg = devui::Config::new(dir, env!("CARGO_PKG_VERSION"));
    cfg.project_key = args.next();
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

    let begin = std::time::Instant::now();
    loop {
        match rx.recv_timeout(Duration::from_secs(5)) {
            Ok(Work::Ask(r, text)) if text == "tempo" => {
                // the same, from the program's own thread
                let _ = devui::reply_read_only(&r, begin.elapsed().as_secs().to_string().as_bytes());
            }
            Ok(Work::Ask(r, text)) => {
                let answer = format!("{{\"voce_disse\":{:?},\"versao\":\"{}\"}}", text, devui::c_version());
                if let Err(e) = devui::reply(&r, answer.as_bytes()) {
                    println!("resposta nao foi: {e}"); // the tab left meanwhile
                }
                if text == "sair" {
                    break;
                }
            }
            Ok(Work::Tell) | Err(mpsc::RecvTimeoutError::Timeout) => {
                if devui::status() == devui::Status::Online {
                    let state = format!("{{\"no_ar_s\":{}}}", begin.elapsed().as_secs());
                    let _ = devui::send(devui::ALL, state.as_bytes(), devui::TEXT | devui::STATE);
                }
            }
            Err(mpsc::RecvTimeoutError::Disconnected) => break,
        }
    }
    devui::stop()?;
    println!("parado");
    Ok(())
}

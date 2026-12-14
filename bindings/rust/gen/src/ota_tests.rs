//! Host tests of `devui-ota/src/model.rs` (1.6.0): the values against the text of the headers, the offer read from
//! the C's fields, and the hooks as the C calls them (the SDK's defaults when the app gives none).

use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::Arc;

use crate::ota_model::{self as m, Decision, Hooks, Mode, Offer, Phase, Ready};

/// The value of `#define <name> <n>` in a header of the SDK.
fn define(header: &str, name: &str) -> i64 {
    let h = std::fs::read_to_string(crate::sdk_root().join(header)).unwrap();
    let line = h
        .lines()
        .find(|l| l.split_whitespace().take(2).eq(["#define", name]))
        .unwrap_or_else(|| panic!("{name} is not in {header}"));
    let v = line.split_whitespace().nth(2).unwrap().trim_end_matches(['u', 'U']);
    v.parse().unwrap_or_else(|_| panic!("{name}: {v:?}"))
}

const ENGINE_H: &str = "core/include/devui/devui_ota_engine.h";
const FW_H: &str = "core/include/devui/devui_fw.h";

#[test]
fn the_answers_are_the_headers() {
    assert_eq!(i64::from(Decision::Accept.raw().0), define(ENGINE_H, "DEVUI_OTA_ACCEPT"));
    assert_eq!(i64::from(Decision::Defer { retry_after_ms: 9 }.raw().0), define(ENGINE_H, "DEVUI_OTA_DEFER"));
    assert_eq!(i64::from(Decision::Refuse.raw().0), define(ENGINE_H, "DEVUI_OTA_REFUSE"));
    assert_eq!(i64::from(Ready::RestartNow.raw()), define(ENGINE_H, "DEVUI_OTA_RESTART_NOW"));
    assert_eq!(i64::from(Ready::RestartLater.raw()), define(ENGINE_H, "DEVUI_OTA_RESTART_LATER"));
    // only a deferral carries a wait
    assert_eq!(Decision::Defer { retry_after_ms: 9 }.raw().1, 9);
    assert_eq!(Decision::Accept.raw().1, 0);
    assert_eq!(Decision::Refuse.raw().1, 0);
}

#[test]
fn the_phases_are_the_enum_of_the_header() {
    // typedef enum { DEVUI_OTA_IDLE = 0, DEVUI_OTA_DOWNLOADING, ... } devui_ota_phase_t: each one after the one before
    let h = std::fs::read_to_string(crate::sdk_root().join(ENGINE_H)).unwrap();
    let body = &h[..h.find("} devui_ota_phase_t;").unwrap()];
    let body = &body[body.rfind("typedef enum {").unwrap()..];
    let names: Vec<&str> = body
        .lines()
        .filter_map(|l| l.trim().strip_prefix("DEVUI_OTA_"))
        .map(|l| l.split([' ', ',']).next().unwrap())
        .collect();
    assert_eq!(names, ["IDLE", "DOWNLOADING", "PROMOTED", "CONFIRMING"]);
    assert!(body.contains("DEVUI_OTA_IDLE = 0,"));
    let want = [Phase::Idle, Phase::Downloading, Phase::Promoted, Phase::Confirming];
    for (i, p) in want.iter().enumerate() {
        assert_eq!(Phase::from_raw(i as u32), *p, "{}", names[i]);
    }
    assert_eq!(Phase::from_raw(4), Phase::Other(4));
}

#[test]
fn the_modes_and_the_version_are_the_headers() {
    assert_eq!(Mode::from_raw(define(FW_H, "DEVUI_FW_MODE_URL") as u8), Mode::Url);
    assert_eq!(Mode::from_raw(define(FW_H, "DEVUI_FW_MODE_CHANNEL") as u8), Mode::Channel);
    assert_eq!(Mode::from_raw(0), Mode::Other(0));
    assert_eq!(m::VERSION_MAX as i64, define(FW_H, "DEVUI_FW_VERSION_MAX"));
}

fn c_version(text: &str) -> [u8; 33] {
    let mut v = [0u8; 33];
    v[..text.len()].copy_from_slice(text.as_bytes());
    v
}

#[test]
fn the_offer_takes_its_fields_and_the_version_by_its_length() {
    let (sha, key) = ([7u8; 32], [9u8; 8]);
    let mut v = c_version("1.4.2");
    v[5..8].copy_from_slice(b"XYZ"); // past version_len: not the version's
    let o = Offer::from_parts(196, 1, 4_330_000, &sha, 3, &key, &v, 5);
    assert_eq!(o.version(), "1.4.2");
    assert_eq!((o.release, o.mode, o.size, o.security_version), (196, Mode::Url, 4_330_000, 3));
    assert_eq!((o.sha256, o.key_id), (&sha, &key));
}

#[test]
fn a_version_too_long_or_not_utf8_is_safe() {
    let (sha, key) = ([0u8; 32], [0u8; 8]);
    let full = [b'a'; 33];
    // a length past the C's 32: never past VERSION_MAX
    assert_eq!(Offer::from_parts(1, 2, 0, &sha, 0, &key, &full, 200).version().len(), m::VERSION_MAX);
    let mut bad = c_version("ab");
    bad[1] = 0xFF;
    assert_eq!(Offer::from_parts(1, 2, 0, &sha, 0, &key, &bad, 2).version(), "");
}

#[test]
fn no_hooks_are_the_sdks_defaults() {
    let h = Hooks::default();
    let (sha, key, v) = ([0u8; 32], [0u8; 8], c_version("1"));
    let o = Offer::from_parts(1, 1, 0, &sha, 0, &key, &v, 1);
    assert_eq!(h.offer(&o), (0, 0), "accept");
    assert_eq!(h.ready(1), 0, "restart now");
    assert!(h.healthy());
}

#[test]
fn the_hooks_get_what_the_c_gives_and_answer_it() {
    let seen_release = Arc::new(AtomicU32::new(0));
    let s = Arc::clone(&seen_release);
    let h = Hooks {
        // a product's rule: refuse a version that is not newer than 2.0.0; defer while "moving"
        on_offer: Some(Box::new(|o: &Offer<'_>| match o.version() {
            "1.9.0" | "2.0.0" => Decision::Refuse,
            _ if o.release == 7 => Decision::Defer { retry_after_ms: 60_000 },
            _ => Decision::Accept,
        })),
        on_ready: Some(Box::new(move |release| {
            s.store(release, Ordering::SeqCst);
            Ready::RestartLater
        })),
        is_healthy: Some(Box::new(|| false)),
    };
    let (sha, key) = ([0u8; 32], [0u8; 8]);
    let old = c_version("1.9.0");
    let new = c_version("2.1.0");
    assert_eq!(h.offer(&Offer::from_parts(5, 1, 0, &sha, 0, &key, &old, 5)), (2, 0), "refused");
    assert_eq!(h.offer(&Offer::from_parts(7, 1, 0, &sha, 0, &key, &new, 5)), (1, 60_000), "deferred, with its wait");
    assert_eq!(h.offer(&Offer::from_parts(8, 1, 0, &sha, 0, &key, &new, 5)), (0, 0), "accepted");
    assert_eq!(h.ready(8), 1);
    assert_eq!(seen_release.load(Ordering::SeqCst), 8);
    assert!(!h.healthy());
}

#[test]
fn the_hooks_can_go_to_the_sdks_task() {
    // the C calls them from its own task: Hooks must be Send and Sync
    fn send_sync<T: Send + Sync>() {}
    send_sync::<Hooks>();
}

const PROTO_H: &str = "core/include/devui/devui_proto.h";

/// The attachments (1.7.0): the limits are the headers', and the name's rule is the C's (`devui_fw_attach_name_ok`)
/// and the vectors' (`attachment-1.vec`, `axoffer/name-*`).
#[test]
fn the_attachments_limits_and_name_are_the_headers() {
    assert_eq!(m::ATTACHMENTS_MAX as i64, define(PROTO_H, "DEVUI_FW_ATTACH_MAX"));
    assert_eq!(m::ATTACHMENT_NAME_MAX as i64, define(PROTO_H, "DEVUI_FW_ATTACH_NAME_MAX"));
    for ok in ["c6", "a", "coproc_fw_01", "gps2"] {
        assert!(m::attachment_name_ok(ok), "{ok}");
    }
    for bad in ["", "C6", "6c", "_c6", "c-6", "c6.bin", "abcdefghijklm", "c\u{0}6", "ç6"] {
        assert!(!m::attachment_name_ok(bad), "{bad:?}");
    }
}

#[test]
fn the_offer_counts_its_attachments_and_the_c_text_ends_at_its_zero() {
    let (sha, key, v) = ([1u8; 32], [2u8; 8], c_version("1.4.0"));
    let o = Offer::from_parts(7, 1, 10, &sha, 0, &key, &v, 5);
    assert_eq!(o.attachments, 0);
    assert_eq!(o.with_attachments(2).attachments, 2);
    assert_eq!(o.with_attachments(9).attachments, m::ATTACHMENTS_MAX as u8, "never above the C's limit");
    assert_eq!(m::nul_text(b"1.2.0\0\0\0"), "1.2.0");
    assert_eq!(m::nul_text(b"12345678901234567890123456789012"), "12345678901234567890123456789012");
    assert_eq!(m::nul_text(&[0xFF, 0]), "");
}

/// The attachments handed to the app (1.8.0): the record's texts end at their zero and never past the C's arrays.
#[test]
fn the_attachment_info_takes_the_c_fields() {
    let mut name = [0u8; 13];
    name[..2].copy_from_slice(b"c6");
    let mut version = [0u8; 33];
    version[..6].copy_from_slice(b"3.0.10");
    let a = m::AttachmentInfo::from_parts(&name, &version, 1_130_720, &[7u8; 32], 9);
    assert_eq!((a.name(), a.version(), a.size, a.sha256, a.release), ("c6", "3.0.10", 1_130_720, [7u8; 32], 9));
    // a text that fills its array with no zero is cut at the array, never read past
    let a = m::AttachmentInfo::from_parts(&[b'a'; 13], &[b'1'; 33], 0, &[0u8; 32], 0);
    assert_eq!(a.name().len(), m::ATTACHMENT_NAME_MAX);
    assert_eq!(a.version().len(), m::VERSION_MAX);
}

/// The destination's answers to the C: 0, or the app's code; an Err(0) is no answer (ESP_FAIL).
#[test]
fn the_destination_answers_the_c() {
    assert_eq!(m::dest_code(Ok(())), 0);
    assert_eq!(m::dest_code(Err(0x1504)), 0x1504);
    assert_eq!(m::dest_code(Err(0)), -1);
}

struct Recorder {
    log: Arc<std::sync::Mutex<Vec<String>>>,
}

impl m::Destination for Recorder {
    fn capacity(&mut self, name: &str) -> u32 {
        if name == "c6" { 1_835_008 } else { 0 }
    }
    fn begin(&mut self, a: &m::AttachmentInfo) -> Result<(), i32> {
        self.log.lock().unwrap().push(format!("begin {} {}", a.name(), a.size));
        Ok(())
    }
    fn write(&mut self, offset: u32, data: &[u8]) -> Result<(), i32> {
        self.log.lock().unwrap().push(format!("write {offset} {}", data.len()));
        Ok(())
    }
    fn end(&mut self, ok: bool) -> Result<(), i32> {
        self.log.lock().unwrap().push(format!("end {ok}"));
        Err(0x10b)
    }
}

/// The cell the C reaches the destination by: each call to it, one at a time, also from two threads; the default have
/// says never.
#[test]
fn the_destination_cell_calls_it_one_at_a_time() {
    let log = Arc::new(std::sync::Mutex::new(Vec::new()));
    let cell = Arc::new(m::DestCell::new(Box::new(Recorder { log: log.clone() })));
    let a = m::AttachmentInfo::from_parts(b"c6", b"1", 1400, &[0u8; 32], 7);
    assert_eq!(cell.with(|d| d.capacity("c6")), 1_835_008);
    assert_eq!(cell.with(|d| d.capacity("gps")), 0);
    assert!(!cell.with(|d| d.have(&a)));
    assert_eq!(m::dest_code(cell.with(|d| d.begin(&a))), 0);
    let inside = Arc::new(AtomicU32::new(0));
    let threads: Vec<_> = (0..4)
        .map(|i| {
            let (cell, inside) = (cell.clone(), inside.clone());
            std::thread::spawn(move || {
                for _ in 0..50 {
                    cell.with(|d| {
                        assert_eq!(inside.fetch_add(1, Ordering::SeqCst), 0, "two callers at once");
                        let r = d.write(i, &[0u8; 3]);
                        std::thread::sleep(std::time::Duration::from_micros(200)); /* a slow destination */
                        inside.fetch_sub(1, Ordering::SeqCst);
                        r
                    })
                    .unwrap();
                }
            })
        })
        .collect();
    for t in threads {
        t.join().unwrap();
    }
    assert_eq!(m::dest_code(cell.with(|d| d.end(true))), 0x10b);
    let log = log.lock().unwrap();
    assert_eq!(log.len(), 1 + 200 + 1);
    assert_eq!(log[0], "begin c6 1400");
    assert_eq!(log[201], "end true");
}

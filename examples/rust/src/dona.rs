//! The owner task of the "Estado da placa" UI (F1 T3.5, scope §17.2), the same contract as `examples/estado-da-placa`
//! (C), whose page (`web/`) this example embeds: the SDK's callbacks only copy what they need and queue it here
//! ([`post`], never blocking), besides the SDK's own counters, kept with atomic stores ([`on_event`]); this thread
//! alone keeps the app's state, applies the brightness and answers the page, keeps
//! the SDK's portrait of T3.4 (`retrato.rs`) and sends the whole state, with its time, to the open tabs every
//! [`PERIOD`], marked as state (D20). A stalled owner sends nothing new, and the page shows the last portrait as old.
//!
//! The P4 of the test setup has no LED: the brightness is the value the owner keeps, shown on the page and in the log.

use std::collections::BTreeSet;
use std::fmt::Write as _;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::mpsc::{sync_channel, Receiver, RecvTimeoutError, SyncSender, TrySendError};
use std::sync::OnceLock;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use esp_idf_svc::sys;
use log::{info, warn};

use crate::retrato;

/// Seconds between two portraits; the page calls a portrait old when none came for three periods.
pub const PERIOD: Duration = Duration::from_secs(5);
const QUEUE_LEN: usize = 16;
/// A message older than this in the queue is dropped, never applied: the page gave up on it (the lib's TIMEOUT, 10
/// s), and a brightness applied after the page said "failed" would be a command run late (D8, as the 4408 of P30).
const MSG_MAX_AGE: Duration = Duration::from_secs(10);
/// The clock is valid past 2023-11 (the SDK set it from the server's time at the first connection, Event::ClockSet,
/// or the app's SNTP); before, the portrait goes with "hora": null.
const CLOCK_VALID_S: u64 = 1_700_000_000;

/// What a callback hands to the owner.
pub enum Item {
    /// A message of a page: the brightness asked (None: something else), the request to answer, if it asked, and the
    /// connection it came on ([`CONN`]).
    Msg { session: u16, brightness: Option<u8>, req: Option<devui::Request>, at: Instant, conn: u32 },
    /// `first`: the first time online since boot (the counters were kept by the callback, `retrato::online`).
    Online { at_ms: u32, first: bool },
    Offline { reason: devui::OfflineReason, close_code: u16 },
    SessionOpen { session: u16, role: String, reopened: bool },
    SessionClose { session: u16 },
    PairCode { url: Option<String> }, // the code itself the SDK logs (F2 T12.9e)
    Paired,
    Unpaired,
    BundleSynced,
    BundleRejected { result: u8 },
    /// Another identity took the connection (4409), or the cloud advises an update: kept as the last error.
    Warning(&'static str),
}

static TX: OnceLock<SyncSender<Item>> = OnceLock::new();
static DROPPED: AtomicU32 = AtomicU32::new(0);
static STALL_S: AtomicU32 = AtomicU32::new(0);
/// The SDK's connection, counted by the event callback at each OFFLINE: a message of an earlier connection is dropped,
/// never applied nor answered. Its request id was of that connection (`devui.h`), and the page that sent it already
/// got OFFLINE: a brightness applied after that would be a command run late.
static CONN: AtomicU32 = AtomicU32::new(0);

/// From any task, never blocks: false (and counted) when the queue is full, as when the owner is stalled.
pub fn post(it: Item) -> bool {
    match TX.get().map(|tx| tx.try_send(it)) {
        Some(Ok(())) => true,
        Some(Err(TrySendError::Full(_) | TrySendError::Disconnected(_))) | None => {
            DROPPED.fetch_add(1, Ordering::Relaxed);
            false
        }
    }
}

/// The test control (`estado-travar N` on the serial, test builds): the owner stops for that long at its next turn.
pub fn stall(seconds: u32) {
    STALL_S.store(seconds, Ordering::Relaxed);
}

/// The brightness of `{"brilho":N}`, N an integer of 0..=100 in plain digits (what JSON.stringify writes); None for
/// anything else. The same rule as `examples/estado-da-placa/main/parse.c`: the first `"brilho":` decides, and it must
/// open a member (after `{`, `,` or a space), never follow the backslash of an escaped quote.
pub fn parse_brightness(text: &str) -> Option<u8> {
    const KEY: &str = "\"brilho\":";
    let at = text.find(KEY)?;
    if !matches!(at.checked_sub(1).and_then(|p| text.as_bytes().get(p)), Some(b'{' | b',' | b' ')) {
        return None;
    }
    let rest = &text[at + KEY.len()..];
    let digits = rest.bytes().take_while(u8::is_ascii_digit).count();
    if digits == 0 || digits > 3 || !matches!(rest.as_bytes().get(digits), Some(b'}' | b',' | b' ')) {
        return None;
    }
    rest[..digits].parse::<u8>().ok().filter(|v| *v <= 100)
}

fn since_boot_ms() -> u32 {
    (unsafe { sys::esp_timer_get_time() } / 1000) as u32
}

/// A JSON string, with the quotes, the backslash and the control characters escaped.
fn esc(s: &str) -> String {
    let mut o = String::with_capacity(s.len() + 2);
    o.push('"');
    for c in s.chars() {
        match c {
            '"' => o.push_str("\\\""),
            '\\' => o.push_str("\\\\"),
            c if (c as u32) < 0x20 => {
                let _ = write!(o, "\\u{:04x}", c as u32);
            }
            c => o.push(c),
        }
    }
    o.push('"');
    o
}

fn reset_name(r: sys::esp_reset_reason_t) -> &'static str {
    match r {
        sys::esp_reset_reason_t_ESP_RST_POWERON => "ligada",
        sys::esp_reset_reason_t_ESP_RST_EXT => "pino externo",
        sys::esp_reset_reason_t_ESP_RST_SW => "esp_restart",
        sys::esp_reset_reason_t_ESP_RST_PANIC => "pânico",
        sys::esp_reset_reason_t_ESP_RST_INT_WDT => "watchdog de interrupção",
        sys::esp_reset_reason_t_ESP_RST_TASK_WDT => "watchdog de task",
        sys::esp_reset_reason_t_ESP_RST_WDT => "outro watchdog",
        sys::esp_reset_reason_t_ESP_RST_DEEPSLEEP => "volta do deep sleep",
        sys::esp_reset_reason_t_ESP_RST_BROWNOUT => "brownout",
        sys::esp_reset_reason_t_ESP_RST_SDIO => "SDIO",
        sys::esp_reset_reason_t_ESP_RST_USB => "USB",
        sys::esp_reset_reason_t_ESP_RST_JTAG => "JTAG",
        sys::esp_reset_reason_t_ESP_RST_EFUSE => "erro de eFuse",
        sys::esp_reset_reason_t_ESP_RST_PWR_GLITCH => "glitch de alimentação",
        sys::esp_reset_reason_t_ESP_RST_CPU_LOCKUP => "CPU travada",
        _ => "desconhecido",
    }
}

fn ota_state_name(s: sys::esp_ota_img_states_t) -> &'static str {
    match s {
        sys::esp_ota_img_states_t_ESP_OTA_IMG_NEW => "nova",
        sys::esp_ota_img_states_t_ESP_OTA_IMG_PENDING_VERIFY => "a confirmar",
        sys::esp_ota_img_states_t_ESP_OTA_IMG_VALID => "válida",
        sys::esp_ota_img_states_t_ESP_OTA_IMG_INVALID => "inválida",
        sys::esp_ota_img_states_t_ESP_OTA_IMG_ABORTED => "abortada",
        _ => "sem estado",
    }
}

fn stack_slack(name: &core::ffi::CStr) -> u32 {
    let t = unsafe { sys::xTaskGetHandle(name.as_ptr()) };
    if t.is_null() {
        0
    } else {
        unsafe { sys::uxTaskGetStackHighWaterMark(t) }
    }
}

struct Owner {
    seq: u32,
    brightness: u8,
    error: Option<(String, Instant)>,
    sessions: BTreeSet<u16>,
    /// An event may have been lost with the queue full: maybe some tab, until the next OFFLINE.
    maybe_tabs: bool,
    pairing_asked: bool,
    dropped_seen: u32,
}

impl Owner {
    /// Online, the owner is known: with one, the SDK refuses the pairing.
    fn ask_pairing(&mut self) {
        match devui::pair_begin() {
            Ok(()) => self.pairing_asked = true,
            Err(devui::Error::HasOwner) => {
                self.pairing_asked = true;
                info!("pareamento: a placa já tem dono");
            }
            Err(e) => self.error(format!("pareamento: pair_begin {e:?}")),
        }
    }

    /// Items dropped with the queue full (a stalled owner) may have held events: a tab that opened, whose
    /// SessionOpen never came, would get no portrait at all, and a lost Online would leave the pairing unasked. So the
    /// owner assumes some tab until the next OFFLINE, and asks for the pairing if it still has to.
    fn after_drops(&mut self) {
        let d = DROPPED.load(Ordering::Relaxed);
        if d == self.dropped_seen {
            return;
        }
        self.dropped_seen = d;
        self.maybe_tabs = true;
        if !self.pairing_asked && devui::status() == devui::Status::Online {
            self.ask_pairing();
        }
    }

    fn error(&mut self, text: String) {
        warn!("erro: {text}");
        self.error = Some((text, Instant::now()));
    }

    fn portrait(&mut self) -> String {
        self.seq += 1;
        let now_ms = since_boot_ms();
        let mut o = String::with_capacity(1024);
        let _ = write!(o, "{{\"retrato\":{{\"seq\":{},\"periodo_s\":{},\"uptime_ms\":{now_ms},", self.seq, PERIOD.as_secs());
        match SystemTime::now().duration_since(UNIX_EPOCH) {
            Ok(d) if d.as_secs() >= CLOCK_VALID_S => {
                let _ = write!(o, "\"hora\":{},", d.as_millis());
            }
            _ => o.push_str("\"hora\":null,"),
        }
        let idf = unsafe { core::ffi::CStr::from_ptr(sys::esp_get_idf_version()) }.to_str().unwrap_or("?");
        let _ = write!(
            o,
            "\"versao\":{{\"app\":{},\"sdk\":{},\"idf\":{},\"chip\":\"{}\"}},",
            esc(crate::FW_VERSION.to_str().unwrap_or("?")),
            esc(devui::c_version()),
            esc(idf),
            option_env!("MCU").unwrap_or("?") // the chip of the build (.cargo/config.toml, or MCU of the shell)
        );
        let _ = write!(o, "\"reinicio\":{},", esc(reset_name(unsafe { sys::esp_reset_reason() })));

        // on the P4 a call to the Wi-Fi is a call to the C6 (esp_wifi_remote): a mute C6 holds this thread, and the
        // page then shows the portrait as old, which it is
        let mut ap = sys::wifi_ap_record_t::default();
        if unsafe { sys::esp_wifi_sta_get_ap_info(&mut ap) } == sys::ESP_OK {
            let ssid_len = ap.ssid.iter().position(|b| *b == 0).unwrap_or(ap.ssid.len());
            let ssid = String::from_utf8_lossy(&ap.ssid[..ssid_len]);
            let mut ip = sys::esp_netif_ip_info_t::default();
            let netif = unsafe { sys::esp_netif_get_handle_from_ifkey(c"WIFI_STA_DEF".as_ptr()) };
            if !netif.is_null() {
                unsafe { sys::esp_netif_get_ip_info(netif, &mut ip) };
            }
            let a = ip.ip.addr.to_le_bytes();
            // through esp_wifi_remote (the P4) the C6 sends no RSSI back: 0 dBm is no reading, so null
            let rssi = if ap.rssi == 0 { "null".to_string() } else { ap.rssi.to_string() };
            let _ = write!(
                o,
                "\"rede\":{{\"ssid\":{},\"rssi\":{},\"canal\":{},\"ip\":\"{}.{}.{}.{}\"}},",
                esc(&ssid),
                rssi,
                ap.primary,
                a[0],
                a[1],
                a[2],
                a[3]
            );
        } else {
            o.push_str("\"rede\":null,");
        }

        let dma = sys::MALLOC_CAP_DMA | sys::MALLOC_CAP_INTERNAL;
        unsafe {
            let _ = write!(
                o,
                "\"heap\":{{\"livre\":{},\"minimo\":{},\"maior_bloco\":{},\"dma_livre\":{},\"dma_minimo\":{},\"psram_livre\":{}}},",
                sys::esp_get_free_heap_size(),
                sys::esp_get_minimum_free_heap_size(),
                sys::heap_caps_get_largest_free_block(sys::MALLOC_CAP_8BIT),
                sys::heap_caps_get_free_size(dma),
                sys::heap_caps_get_minimum_free_size(dma),
                sys::heap_caps_get_free_size(sys::MALLOC_CAP_SPIRAM)
            );
        }

        let run = unsafe { sys::esp_ota_get_running_partition() };
        let (label, state) = if run.is_null() {
            ("?".to_string(), "sem estado")
        } else {
            let mut st: sys::esp_ota_img_states_t = sys::esp_ota_img_states_t_ESP_OTA_IMG_UNDEFINED;
            unsafe { sys::esp_ota_get_state_partition(run, &mut st) };
            let l = unsafe { core::ffi::CStr::from_ptr((*run).label.as_ptr()) }.to_string_lossy().into_owned();
            (l, ota_state_name(st))
        };
        let _ = write!(o, "\"ota\":{{\"particao\":{},\"estado\":{}}},", esc(&label), esc(state));

        match &self.error {
            Some((t, at)) => {
                let _ = write!(o, "\"erro\":{{\"texto\":{},\"ha_s\":{}}},", esc(t), at.elapsed().as_secs());
            }
            None => o.push_str("\"erro\":null,"),
        }

        let _ = write!(
            o,
            "\"devui\":{},",
            // the owner's own slack: this runs in its thread (a std thread's FreeRTOS name is not "dona")
            retrato::devui_json(
                now_ms,
                stack_slack(c"devui"),
                unsafe { sys::uxTaskGetStackHighWaterMark(core::ptr::null_mut()) },
                DROPPED.load(Ordering::Relaxed)
            )
        );
        let _ = write!(o, "\"brilho\":{},\"brilho_hw\":{}}}}}", self.brightness, self.brightness);
        o
    }

    fn send_portrait(&mut self, session: u16) {
        let text = self.portrait();
        match devui::send(session, text.as_bytes(), devui::TEXT | devui::STATE) {
            Ok(()) | Err(devui::Error::InvalidState) => {} // offline is not an error of the app: the SDK reconnects
            Err(e) => self.error(format!("devui::send do retrato: {e:?}")),
        }
    }

    fn reply(&mut self, req: &devui::Request, text: &str) {
        // the request carries its connection (Message::request): the SDK refuses it when that connection ended after
        // the check in handle; the page already got OFFLINE for it, so the answer is dropped, not an error of the app
        match devui::reply(req, text.as_bytes()) {
            Ok(()) => {}
            Err(devui::Error::StaleRequest) => {
                warn!("resposta à sessão {} descartada: a conexão do pedido já caiu", req.session)
            }
            Err(e) => self.error(format!("devui::reply: {e:?}")),
        }
    }

    fn handle(&mut self, it: Item) {
        match it {
            Item::Msg { session, brightness, req, at, conn } => {
                let age = at.elapsed();
                if conn != CONN.load(Ordering::Relaxed) {
                    warn!("mensagem da sessão {session} descartada: chegou numa conexão que já caiu");
                    return;
                }
                if age > MSG_MAX_AGE {
                    warn!("mensagem da sessão {session} descartada: {} ms na fila (a página já desistiu)", age.as_millis());
                    return;
                }
                match brightness {
                    None => {
                        if let Some(r) = req {
                            self.reply(&r, "{\"erro\":\"pedido desconhecido\"}");
                        }
                    }
                    Some(v) => {
                        self.brightness = v; // no LED on the P4 of the test setup: the value is the state
                        info!("brilho {v}% pela página (sessão {session}), {} ms depois do callback", age.as_millis());
                        if let Some(r) = req {
                            self.reply(&r, &format!("{{\"brilho\":{v}}}"));
                        }
                        self.send_portrait(devui::ALL);
                    }
                }
            }
            Item::Online { at_ms, first } => {
                if first {
                    info!("devui: online {at_ms} ms depois do boot");
                    crate::serial::first_online();
                } else {
                    info!("devui: online de novo");
                }
                if !self.pairing_asked {
                    self.ask_pairing();
                }
            }
            Item::Offline { reason, close_code } => {
                self.sessions.clear(); // the tabs that stay come back as SessionOpen, reopened
                self.maybe_tabs = false;
                info!("devui: offline ({}, código {close_code})", retrato::reason_name(reason));
            }
            Item::SessionOpen { session, role, reopened } => {
                info!("aba aberta: sessão {session}, papel {role}{}", if reopened { ", reaberta" } else { "" });
                self.sessions.insert(session);
                self.send_portrait(session); // a tab that opens late is right at once (D20)
            }
            Item::SessionClose { session } => {
                self.sessions.remove(&session);
                info!("aba fechada: sessão {session}");
            }
            Item::PairCode { url, .. } => {
                // the code itself the SDK logs: "devui: pair code XXXX-XXXX ttl=NNN" (F2 T12.9e)
                self.pairing_asked = true;
                if let Some(url) = url {
                    info!("ou abra {url}");
                }
            }
            Item::Paired => info!("pareada: a placa tem dono"),
            Item::Unpaired => {
                self.pairing_asked = false;
                info!("sem dono");
            }
            Item::BundleSynced => info!("devui: a nuvem tem a UI"),
            Item::BundleRejected { result } => self.error(format!("UI recusada pela nuvem (motivo {result})")),
            Item::Warning(text) => self.error(text.to_string()),
        }
    }
}

fn run(rx: Receiver<Item>) {
    let mut owner = Owner {
        seq: 0,
        brightness: 0,
        error: None,
        sessions: BTreeSet::new(),
        maybe_tabs: false,
        pairing_asked: false,
        dropped_seen: 0,
    };
    let mut next = Instant::now() + PERIOD;
    loop {
        let s = STALL_S.swap(0, Ordering::Relaxed);
        if s != 0 {
            // the test control: nothing is taken, nothing is sent while it lasts
            warn!("dona: travada de propósito por {s} s (controle da T3.5)");
            std::thread::sleep(Duration::from_secs(u64::from(s)));
            warn!("dona: destravada; {} itens descartados com a fila cheia até agora", DROPPED.load(Ordering::Relaxed));
            next = Instant::now();
        }
        match rx.recv_timeout(next.saturating_duration_since(Instant::now())) {
            Ok(it) => owner.handle(it),
            Err(RecvTimeoutError::Timeout) => {}
            Err(RecvTimeoutError::Disconnected) => return,
        }
        if Instant::now() < next {
            continue; // items keep coming: the period still runs on time
        }
        next = Instant::now() + PERIOD;
        owner.after_drops();
        if devui::status() == devui::Status::Online && (owner.maybe_tabs || !owner.sessions.is_empty()) {
            owner.send_portrait(devui::ALL);
        }
    }
}

/// The owner's thread, before the SDK starts (it takes the SDK's events).
pub fn start() {
    let (tx, rx) = sync_channel(QUEUE_LEN);
    TX.set(tx).ok();
    std::thread::Builder::new().name("dona".into()).stack_size(8192).spawn(move || run(rx)).expect("the owner's task");
}

// --- the SDK's callbacks: copy, queue, return ----------------------------------------------------------------------

/// The ACK of a send with ack: 'device' goes when this returns, so the page's "done" waits for the owner's answer
/// instead (a request), never for this ACK.
pub fn on_message(m: &devui::Message<'_>) {
    post(Item::Msg {
        session: m.session(),
        brightness: m.text().and_then(parse_brightness),
        req: m.is_request().then(|| m.request()),
        at: Instant::now(),
        conn: CONN.load(Ordering::Relaxed),
    });
}

/// The SDK's counters of the T3.4 portrait (online since, reconnections, the last OFFLINE) are kept here, with atomic
/// stores that never block: they are the SDK's, not the app's, and an event the owner's full queue drops must not be
/// missing from them (nor from the log's portrait) for good.
pub fn on_event(ev: &devui::Event<'_>) {
    let at_ms = since_boot_ms();
    let it = match ev {
        devui::Event::Online => {
            crate::banco::online();
            crate::arquivo::online();
            Item::Online { at_ms, first: retrato::online(at_ms) }
        }
        devui::Event::Offline { reason, close_code } => {
            retrato::offline(*reason, *close_code, at_ms);
            CONN.fetch_add(1, Ordering::Relaxed); // the messages still queued were of the connection that ended
            Item::Offline { reason: *reason, close_code: *close_code }
        }
        devui::Event::SessionOpen { session, role, reopened, .. } => {
            Item::SessionOpen { session: *session, role: format!("{role:?}"), reopened: *reopened }
        }
        devui::Event::SessionClose { session } => Item::SessionClose { session: *session },
        devui::Event::PairCode { url, .. } => Item::PairCode { url: url.map(str::to_string) },
        devui::Event::Paired => Item::Paired,
        devui::Event::Unpaired => Item::Unpaired,
        devui::Event::BundleSynced => Item::BundleSynced,
        devui::Event::BundleRejected { result } => Item::BundleRejected { result: *result },
        devui::Event::Duplicate => Item::Warning("outra placa com esta identidade tomou a conexão (4409)"),
        devui::Event::UpdateAdvised => Item::Warning("a nuvem pede atualizar: firmware abaixo da versão segura"),
        _ => return,
    };
    post(it);
}

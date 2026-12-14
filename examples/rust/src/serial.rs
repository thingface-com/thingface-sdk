//! The example's commands on the serial (a line ended by a newline), read from the console's UART by a task of its
//! own, and the test controls of a build with CONFIG_DEVUI_TEST_HOOKS.
//!
//! - `devui-ota ocupado=1` (or `=0`): the board busy, for the update's example (`atualizacao.rs`): the offers are deferred
//!   and an image ready waits for the restart. Any build.
//! - `devui-pref sdk=0` (or `=1`): the preference, kept in the NVS (namespace `devui_pref`), that turns the SDK off
//!   with no new firmware (F1 T3.4); the board restarts, and with it off `devui::start` is never called. Any build.
//! - `devui-test key=value ...` or `devui-test clear` (test builds only, `tools/teste_serial.py`): the controls, as
//!   strings in the namespace `devui_test`, which the port's hooks share (the keys of the Kconfig of the SDK); the board
//!   restarts and logs `controles: ...` at boot. The example's own keys:
//!     stall_ws=1      once online, the WebSocket client stops for good (the T4.5 control; with the SDK's task in the
//!                     Task WDT it must reconnect with no restart, F1 T3.2)
//!     c6_reset=S      S s after the first time online, the C6 is held in reset by its GPIO 54 (P4, F1 T3.2)
//!     c6_hold_s=H     ... for H s, then let go (0 or none: for good)
//!     carga=N         from the first time online, N bytes/s to every session, in 4 sends a second
//!     drop_wifi=1     20 s after the first time online, the Wi-Fi is dropped (F1 T3.4: the reason changes and one
//!                     reconnection adds up)
//!     psram_first=1   before devui::start, malloc gives the PSRAM first from 16 B on, as an app that sends its heap
//!                     there (F1 T3.3: the SDK's buffers must stay in the DRAM all the same)
//!     stop_s=S        S s after the first time online, devui::stop, and 15 s later devui::start again (F1 T3.2:
//!                     the SDK's task leaves the Task WDT when stopped and comes back with the start)
//!
//! - `estado-travar N` (test builds only): the owner task of the "Estado da placa" UI stops for N s (1..3600) at its
//!   next turn, at once, with no restart: the control of F1 T3.5 (`dona.rs`).
//!
//!   A product build (without CONFIG_DEVUI_TEST_HOOKS) has none of the controls' code: the reading, the GPIO 54 of the
//!   C6, the dropped Wi-Fi, the load and the stop are all compiled out, as the SDK's hooks are.

#[cfg(esp_idf_devui_test_hooks)]
use std::sync::atomic::{AtomicU32, Ordering};
#[cfg(esp_idf_devui_test_hooks)]
use std::sync::OnceLock;
use std::time::Duration;

use esp_idf_svc::nvs::{EspDefaultNvsPartition, EspNvs};
use esp_idf_svc::sys;
use log::{info, warn};

#[cfg(esp_idf_devui_test_hooks)]
#[derive(Default, Debug)]
struct Controls {
    stall_ws: bool,
    c6_reset_s: u32,
    c6_hold_s: u32,
    carga: u32,
    drop_wifi: bool,
    psram_first: bool,
    stop_s: u32,
}

#[cfg(esp_idf_devui_test_hooks)]
static CONTROLS: OnceLock<Controls> = OnceLock::new();
/// The configuration of devui::start, for a start again (stop_s).
#[cfg(esp_idf_devui_test_hooks)]
static CONFIG: OnceLock<devui::Config> = OnceLock::new();
#[cfg(esp_idf_devui_test_hooks)]
static SENT_OK: AtomicU32 = AtomicU32::new(0);
#[cfg(esp_idf_devui_test_hooks)]
static SENT_ERR: AtomicU32 = AtomicU32::new(0);

#[cfg(esp_idf_devui_test_hooks)]
fn controls() -> &'static Controls {
    CONTROLS.get_or_init(Controls::default)
}

/// The preference of the SDK (`devui_pref/sdk`): on unless it is 0.
pub fn sdk_preference(nvs: &EspDefaultNvsPartition) -> bool {
    let v = EspNvs::new(nvs.clone(), "devui_pref", true).map_err(|e| e.to_string()).and_then(|n| {
        n.get_u8("sdk").map_err(|e| e.to_string())
    });
    match v {
        Ok(Some(0)) => {
            info!(target: "pref", "sdk=0");
            false
        }
        Ok(Some(n)) => {
            info!(target: "pref", "sdk={n}");
            true
        }
        Ok(None) => true,
        Err(e) => {
            warn!(target: "pref", "a preferência não foi lida ({e}): o SDK sobe");
            true
        }
    }
}

/// The controls of the NVS (test builds), and the task that reads the serial.
pub fn start(nvs: EspDefaultNvsPartition) {
    #[cfg(esp_idf_devui_test_hooks)]
    {
        let all = test_nvs::load();
        let mut c = Controls::default();
        let mut line = String::new();
        for (k, v) in &all {
            let n: u32 = v.parse().unwrap_or(0);
            match k.as_str() {
                "stall_ws" => c.stall_ws = n != 0,
                "c6_reset" => c.c6_reset_s = n,
                "c6_hold_s" => c.c6_hold_s = n,
                "carga" => c.carga = n,
                "drop_wifi" => c.drop_wifi = n != 0,
                "psram_first" => c.psram_first = n != 0,
                "stop_s" => c.stop_s = n,
                _ => {} // the port's hooks, read by devui_start
            }
            line.push_str(&format!(" {k}={v}"));
        }
        // the line tools/teste_serial.py waits for
        warn!(target: "teste", "controles:{}", if line.is_empty() { " nenhum" } else { &line });
        let _ = CONTROLS.set(c);
    }
    #[cfg(esp_idf_esp_console_uart)]
    {
        std::thread::Builder::new()
            .name("serial".into())
            .stack_size(6144)
            .spawn(move || reader(nvs))
            .expect("the serial's task");
    }
    #[cfg(not(esp_idf_esp_console_uart))]
    {
        drop(nvs);
        info!("comandos pela serial: só com o console na UART");
    }
}

#[cfg(esp_idf_esp_console_uart)]
fn reader(nvs: EspDefaultNvsPartition) {
    let uart = sys::CONFIG_ESP_CONSOLE_UART_NUM as sys::uart_port_t;
    // the log keeps writing to the UART's FIFO by itself; the driver is only for reading
    let r = unsafe { sys::uart_driver_install(uart, 512, 0, 0, core::ptr::null_mut(), 0) };
    if r != sys::ESP_OK {
        warn!("comandos pela serial: o driver da UART não instalou ({r})");
        return;
    }
    let mut line: Vec<u8> = Vec::new();
    let mut buf = [0u8; 64];
    loop {
        let n = unsafe { sys::uart_read_bytes(uart, buf.as_mut_ptr().cast(), buf.len() as u32, 100) };
        for &b in &buf[..n.max(0) as usize] {
            if b == b'\n' || b == b'\r' {
                if !line.is_empty() {
                    command(&String::from_utf8_lossy(&line), &nvs);
                    line.clear();
                }
            } else if line.len() < 200 {
                line.push(b);
            }
        }
    }
}

#[allow(dead_code)] // without a console on the UART, nothing reads a command
fn command(line: &str, nvs: &EspDefaultNvsPartition) {
    let line = line.trim();
    if let Some(rest) = line.strip_prefix("devui-pref ") {
        match rest.trim() {
            "sdk=0" | "sdk=1" => {
                let v = u8::from(rest.trim() == "sdk=1");
                match EspNvs::new(nvs.clone(), "devui_pref", true).and_then(|n| n.set_u8("sdk", v)) {
                    Ok(()) => warn!(target: "pref", "sdk={v} gravada, reiniciando"),
                    Err(e) => {
                        warn!(target: "pref", "sdk={v} não gravada: {e}");
                        return;
                    }
                }
                std::thread::sleep(Duration::from_millis(200));
                unsafe { sys::esp_restart() };
            }
            other => warn!(target: "pref", "\"{other}\": só sdk=0 ou sdk=1"),
        }
        return;
    }
    // the update's example (atualizacao.rs): the board busy defers the offers and the restart
    if let Some(rest) = line.strip_prefix("devui-ota ") {
        match rest.trim() {
            "ocupado=1" | "ocupado=0" => {
                let busy = rest.trim() == "ocupado=1";
                crate::atualizacao::BUSY.store(busy, std::sync::atomic::Ordering::Relaxed);
                warn!(target: "ota", "ocupado={}", u8::from(busy));
            }
            other => warn!(target: "ota", "\"{other}\": só ocupado=1 ou ocupado=0"),
        }
        return;
    }
    #[cfg(esp_idf_devui_test_hooks)]
    if line == "devui-test" || line.starts_with("devui-test ") {
        test_nvs::write(&line["devui-test".len()..]);
    }
    // the control of F1 T3.5: the owner task stalls for N s, at once, with no restart (the page must show the last
    // portrait as old, with its old time)
    #[cfg(esp_idf_devui_test_hooks)]
    if let Some(n) = line.strip_prefix("estado-travar ") {
        match n.trim().parse::<u32>() {
            Ok(s @ 1..=3600) => {
                warn!(target: "teste", "estado-travar {s}: a task dona para na próxima volta");
                crate::dona::stall(s);
            }
            _ => warn!(target: "teste", "estado-travar: de 1 a 3600 s"),
        }
    }
}

/// Before devui::start (test builds): psram_first.
#[cfg(not(esp_idf_devui_test_hooks))]
pub fn before_start(_cfg: &devui::Config) {}

/// Before devui::start (test builds): psram_first.
#[cfg(esp_idf_devui_test_hooks)]
pub fn before_start(cfg: &devui::Config) {
    let _ = CONFIG.set(*cfg);
    if controls().psram_first {
        // above this size malloc tries the PSRAM first (CONFIG_SPIRAM_USE_MALLOC)
        unsafe { sys::heap_caps_malloc_extmem_enable(16) };
        warn!(target: "teste", "controle: malloc dá a PSRAM primeiro a partir de 16 B (psram_first)");
    }
}

#[cfg(esp_idf_devui_test_hooks)]
extern "C" {
    /// devui.h, test builds only (CONFIG_DEVUI_TEST_HOOKS): the control of T4.5 (sdk_travar).
    fn devui_test_stall_ws();
}

#[cfg(esp_idf_devui_test_hooks)]
fn later(name: &str, after: Duration, f: impl FnOnce() + Send + 'static) {
    std::thread::Builder::new()
        .name(name.into())
        .stack_size(4096)
        .spawn(move || {
            std::thread::sleep(after);
            f();
        })
        .expect("a control's task");
}

/// At the first time online (test builds): the controls that start then.
#[cfg(not(esp_idf_devui_test_hooks))]
pub fn first_online() {}

/// At the first time online (test builds): the controls that start then.
#[cfg(esp_idf_devui_test_hooks)]
pub fn first_online() {
    let c = controls();
    if c.stall_ws {
        warn!(target: "teste", "controle: o cliente WebSocket para de vez (stall_ws)");
        unsafe { devui_test_stall_ws() };
    }
    if c.c6_reset_s > 0 {
        let hold = c.c6_hold_s;
        later("c6", Duration::from_secs(c.c6_reset_s.into()), move || c6_reset(hold));
    }
    if c.drop_wifi {
        later("drop_wifi", Duration::from_secs(20), || {
            let r = unsafe { sys::esp_wifi_disconnect() };
            warn!(target: "teste", "controle: Wi-Fi derrubado ({r})");
        });
    }
    if c.stop_s > 0 {
        later("stop", Duration::from_secs(c.stop_s.into()), || {
            warn!(target: "teste", "controle: devui::stop {:?}", devui::stop());
            std::thread::sleep(Duration::from_secs(15));
            if let Some(cfg) = CONFIG.get() {
                warn!(target: "teste", "controle: devui::start de novo {:?}", devui::start(cfg));
            }
        });
    }
    if c.carga > 0 {
        let per_send = (c.carga / 4).max(1) as usize;
        std::thread::Builder::new()
            .name("carga".into())
            .stack_size(4096)
            .spawn(move || {
                let data = vec![b'x'; per_send];
                loop {
                    std::thread::sleep(Duration::from_millis(250));
                    if devui::status() != devui::Status::Online {
                        continue;
                    }
                    match devui::send(devui::ALL, &data, 0) {
                        Ok(()) => SENT_OK.fetch_add(1, Ordering::Relaxed),
                        Err(_) => SENT_ERR.fetch_add(1, Ordering::Relaxed),
                    };
                }
            })
            .expect("the load's task");
        warn!(target: "teste", "controle: carga de {} B/s para todas as sessões", c.carga);
    }
}

/// The C6 held in reset by the GPIO 54 of the P4 (esp_hosted resets it active low), for `hold` s or for
/// good. On another chip there is no C6.
#[cfg(esp_idf_devui_test_hooks)]
fn c6_reset(hold: u32) {
    #[cfg(esp32p4)]
    {
        let pin = sys::gpio_num_t_GPIO_NUM_54;
        let level = u32::from(cfg!(esp_idf_esp_hosted_sdio_reset_active_high));
        unsafe {
            sys::gpio_reset_pin(pin);
            sys::gpio_set_direction(pin, sys::gpio_mode_t_GPIO_MODE_OUTPUT);
            sys::gpio_set_level(pin, level);
        }
        warn!(target: "teste", "controle: C6 segurado em reset pelo GPIO 54 (nível {level}) por {hold} s (0: de vez)");
        if hold > 0 {
            std::thread::sleep(Duration::from_secs(hold.into()));
            unsafe { sys::gpio_set_level(pin, 1 - level) };
            warn!(target: "teste", "controle: C6 solto");
        }
    }
    #[cfg(not(esp32p4))]
    warn!(target: "teste", "controle: c6_reset={hold}: este chip não tem o C6");
}

/// What the portrait adds for the controls (the load's sends); nothing in a product build.
#[cfg(not(esp_idf_devui_test_hooks))]
pub fn portrait_extra() -> String {
    String::new()
}

/// What the portrait adds for the controls (the load's sends).
#[cfg(esp_idf_devui_test_hooks)]
pub fn portrait_extra() -> String {
    if controls().carga == 0 {
        return String::new();
    }
    format!(" carga_ok={} carga_erro={}", SENT_OK.load(Ordering::Relaxed), SENT_ERR.load(Ordering::Relaxed))
}

#[cfg(esp_idf_devui_test_hooks)]
mod test_nvs {
    //! The namespace `devui_test` of the default NVS partition, as strings: the keys of the port's hooks and the
    //! example's.

    use std::ffi::{CStr, CString};
    use std::time::Duration;

    use esp_idf_svc::sys;
    use log::warn;

    fn err_name(r: sys::esp_err_t) -> String {
        unsafe { CStr::from_ptr(sys::esp_err_to_name(r)) }.to_string_lossy().into_owned()
    }

    pub fn load() -> Vec<(String, String)> {
        let mut out = Vec::new();
        let mut h: sys::nvs_handle_t = 0;
        if unsafe { sys::nvs_open(c"devui_test".as_ptr(), sys::nvs_open_mode_t_NVS_READONLY, &mut h) } != sys::ESP_OK {
            return out; // nothing written yet
        }
        let mut it: sys::nvs_iterator_t = core::ptr::null_mut();
        let mut r = unsafe {
            sys::nvs_entry_find(c"nvs".as_ptr(), c"devui_test".as_ptr(), sys::nvs_type_t_NVS_TYPE_STR, &mut it)
        };
        while r == sys::ESP_OK {
            let mut info: sys::nvs_entry_info_t = unsafe { core::mem::zeroed() };
            let mut buf = [0u8; 112];
            let mut len = buf.len();
            unsafe {
                sys::nvs_entry_info(it, &mut info);
                if sys::nvs_get_str(h, info.key.as_ptr(), buf.as_mut_ptr().cast(), &mut len) == sys::ESP_OK {
                    let k = CStr::from_ptr(info.key.as_ptr()).to_string_lossy().into_owned();
                    let v = CStr::from_bytes_until_nul(&buf).map(|c| c.to_string_lossy().into_owned());
                    out.push((k, v.unwrap_or_default()));
                }
                r = sys::nvs_entry_next(&mut it);
            }
        }
        unsafe {
            sys::nvs_release_iterator(it);
            sys::nvs_close(h);
        }
        out
    }

    /// "key=value ..." or "clear": written, and the board restarts, so each control starts from the boot.
    pub fn write(args: &str) {
        let mut h: sys::nvs_handle_t = 0;
        let r = unsafe { sys::nvs_open(c"devui_test".as_ptr(), sys::nvs_open_mode_t_NVS_READWRITE, &mut h) };
        if r != sys::ESP_OK {
            warn!(target: "teste", "comando: NVS indisponível ({})", err_name(r));
            return;
        }
        let mut n = 0;
        for tok in args.split_whitespace() {
            if tok == "clear" {
                let r = unsafe { sys::nvs_erase_all(h) };
                warn!(target: "teste", "comando: controles apagados ({})", err_name(r));
                n += 1;
                continue;
            }
            let Some((k, v)) = tok.split_once('=').filter(|(k, _)| !k.is_empty() && k.len() <= 15) else {
                warn!(target: "teste", "comando: \"{tok}\" não é chave=valor (chave de até 15 caracteres)");
                continue;
            };
            let (Ok(ck), Ok(cv)) = (CString::new(k), CString::new(v)) else { continue };
            let r = unsafe {
                if v.is_empty() {
                    sys::nvs_erase_key(h, ck.as_ptr())
                } else {
                    sys::nvs_set_str(h, ck.as_ptr(), cv.as_ptr())
                }
            };
            warn!(target: "teste", "comando: {k}={v} ({})", err_name(r));
            if r == sys::ESP_OK || r == sys::ESP_ERR_NVS_NOT_FOUND as sys::esp_err_t {
                n += 1;
            }
        }
        unsafe {
            sys::nvs_commit(h);
            sys::nvs_close(h);
        }
        warn!(target: "teste", "comando: {n} gravadas, reiniciando");
        std::thread::sleep(Duration::from_millis(200));
        unsafe { sys::esp_restart() };
    }
}

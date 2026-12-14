//! The ThingFace SDK from Rust (F1 T3.1), through the thin safe layer of `devui` over the C SDK, with the UI "Estado
//! da placa" (F1 T3.5, scope §17.2; the page of `examples/estado-da-placa/web`, shared with the C example): the
//! board's state with the time of each portrait, and the brightness by absolute value, "done" only after the owner
//! task applied it (`dona.rs`). The Wi-Fi is the app's (esp-idf-svc); the SDK reacts to the IP.
//!
//! At boot it logs the binding's mark against the C library (`devui: binding sdk=... headers=...; C sdk=...`), and
//! `devui::start` refuses a C of another version. The HELLO carries the C's version (the server logs it as `sdk=`) and
//! the app's version with the first 8 hex of the mark (`fw=rust 0.1.0+xxxxxxxx`).
//!
//! On the P4 of the test setup (F1 T3.2 to T3.4): the SDK's task in the Task WDT, a portrait of the SDK in the log every
//! 10 s (`retrato.rs`), a preference in the NVS that turns the SDK off with no new firmware, and the test controls of
//! a build with CONFIG_DEVUI_TEST_HOOKS (`serial.rs`).
//!
//! With the local setting DEVUI_DB_TABLE, the simple database through `devui::db` (`banco.rs`): an insert, a find and
//! an update of one record at the first connection of the boot. With DEVUI_OTA_KEY, the remote firmware update through
//! `devui-ota` (`atualizacao.rs`): no downgrade, deferred while busy, and the confirmation by the app if asked.

use core::ffi::CStr;
use std::time::Duration;

use esp_idf_svc::eventloop::EspSystemEventLoop;
use esp_idf_svc::hal::peripherals::Peripherals;
use esp_idf_svc::nvs::EspDefaultNvsPartition;
use esp_idf_svc::sntp::EspSntp;
use esp_idf_svc::sys;
use esp_idf_svc::wifi::{BlockingWifi, ClientConfiguration, Configuration, EspWifi};
use log::{error, info, warn};

mod arquivo;
mod atualizacao;
mod banco;
mod dona;
mod retrato;
mod serial;

mod local {
    include!(concat!(env!("OUT_DIR"), "/local.rs"));
}

static BUNDLE: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/bundle/bundle.dvu"));
static MANIFEST: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/bundle/bundle.manifest.json"));
pub(crate) const FW_VERSION: &CStr = match CStr::from_bytes_with_nul(concat!(env!("DEVUI_EXAMPLE_FW"), "\0").as_bytes()) {
    Ok(c) => c,
    Err(_) => panic!("DEVUI_EXAMPLE_FW has a NUL"),
};

/// The ADC pause around the SDK's random draws on a chip with no radio (scope §6.12): the example reads no ADC.
#[cfg(esp32p4)]
fn adc_hold(hold: bool) {
    info!("adc_hold({hold}): o exemplo não lê o ADC");
}

fn main() {
    sys::link_patches();
    esp_idf_svc::log::EspLogger::initialize_default();

    // the check of the binding against the C library, in the log of every boot (F1 T3.1)
    info!(
        "devui: binding sdk={} headers={}; C sdk={}; fw={}",
        devui::DEVUI_BINDING_SDK_VERSION,
        &devui::DEVUI_BINDING_HEADERS_SHA256[..16],
        devui::c_version(),
        FW_VERSION.to_str().unwrap_or("?")
    );

    // why the board started (esp_reset_reason: 1 power on, 3 software, 4 panic, 6 the Task WDT...): a task_wdt of
    // the SDK's task ends in a panic (4), so the portrait's reconnections and this line tell a hang from a drop
    info!("boot: motivo do reinício {}", unsafe { sys::esp_reset_reason() });

    // the Wi-Fi is the app's, started before devui::start: the key is born with the radio on (scope §6.12)
    let peripherals = Peripherals::take().unwrap();
    let sysloop = EspSystemEventLoop::take().unwrap();
    let nvs = EspDefaultNvsPartition::take().unwrap(); // nvs_flash_init of the default partition
    serial::start(nvs.clone());
    let sdk_on = serial::sdk_preference(&nvs);
    let mut wifi =
        BlockingWifi::wrap(EspWifi::new(peripherals.modem, sysloop.clone(), Some(nvs)).unwrap(), sysloop).unwrap();
    wifi.set_configuration(&Configuration::Client(ClientConfiguration {
        ssid: local::WIFI_SSID.try_into().expect("DEVUI_WIFI_SSID: up to 32 bytes"),
        password: local::WIFI_PASS.try_into().expect("DEVUI_WIFI_PASS: up to 64 bytes"),
        ..Default::default()
    }))
    .unwrap();
    wifi.start().unwrap();
    // the portrait's time (dona.rs): the SDK sets the clock from the server's time at the first connection
    // (Event::ClockSet; decision of 16/10); the app's SNTP is optional (DEVUI_SNTP=1), for a clock right before the
    // first connection and over a long uptime (the SDK sets it only while it is below the floor)
    let _sntp = if local::SNTP { EspSntp::new_default().map_err(|e| warn!("sntp: {e}")).ok() } else { None };

    // the portrait runs in a task of its own: on the P4 a call to the Wi-Fi is a call to the C6, which a mute C6 holds
    retrato::start(sdk_on);
    if sdk_on {
        dona::start(); // the callbacks only queue for it
        banco::start(local::DB_TABLE); // the database's example (1.5.0): off without DEVUI_DB_TABLE
        arquivo::start(local::FILE_BYTES); // a file sent to the cloud (1.14.0): off without DEVUI_FILE_BYTES
        // the remote update (1.6.0), before devui::start: off without DEVUI_OTA_KEY
        atualizacao::start(local::OTA_KEY, local::OTA_APP_CONFIRMS);
        devui::on_message(Some(Box::new(dona::on_message)));
        devui::on_event(Some(Box::new(dona::on_event)));
        let mut cfg = devui::Config {
            bundle: Some((BUNDLE, MANIFEST)),
            fw_version: Some(FW_VERSION),
            // the SDK's task in the Task WDT, as in a product (scope §6.3, F1 T3.2): it leaves the watchdog for each
            // wait for the network and when stopped
            task_wdt: true,
            ..Default::default()
        };
        // the P4 has no radio of its own: a key born there draws from the SAR ADC, which the example does not use
        #[cfg(esp32p4)]
        {
            cfg.adc_hold = Some(adc_hold);
        }
        if let Some(host) = local::HOST {
            cfg.host = host;
            cfg.port = local::PORT;
            cfg.ca_pem = local::CA_PEM;
        }
        serial::before_start(&cfg);
        match devui::start(&cfg) {
            Ok(()) => info!("devui::start: ok, device_id {}", devui::device_id().as_deref().unwrap_or("?")),
            Err(devui::Error::VersionMismatch) => error!(
                "devui::start: recusado: a biblioteca C é a {} e o binding foi gerado para a {} (o C velho, §17): \
                 o SDK não sobe",
                devui::c_version(),
                devui::DEVUI_BINDING_SDK_VERSION
            ),
            Err(e) => error!("devui::start: {e:?}"),
        }
    } else {
        warn!("devui: desligado pela preferência da NVS (devui_pref/sdk=0): o SDK não sobe; `devui-pref sdk=1` liga");
    }

    // connect, and again whenever the link drops; the SDK follows the IP by itself
    loop {
        if !wifi.is_connected().unwrap_or(false) {
            match wifi.connect().and_then(|_| wifi.wait_netif_up()) {
                Ok(()) => info!("wifi: conectado"),
                Err(e) => warn!("wifi: {e}"),
            }
        }
        std::thread::sleep(Duration::from_secs(5));
    }
}

// O que a compilação gera: o código da placa e o da página, do casa.json; e as configurações do local.env.

use std::collections::HashMap;
use std::path::Path;

fn main() {
    embuild::espidf::sysenv::output(); // de todo programa em Rust no ESP-IDF
    devui_build::schema("casa.json"); // o código da placa: devui::schema!(casa), no src/main.rs
    devui_build::page("casa.json", "web"); // o casa.js, que a página importa, e a página dentro do firmware
    local();
}

/// O `local.env`, ao lado deste arquivo e fora do git: linhas CHAVE=valor. Uma variável de ambiente de mesmo nome vale mais.
fn local() {
    const FILE: &str = "local.env";
    const KEYS: [&str; 6] = ["DEVUI_WIFI_SSID", "DEVUI_WIFI_PASS", "DEVUI_PROJECT_KEY", "DEVUI_HOST", "DEVUI_PORT", "DEVUI_CA"];
    println!("cargo:rerun-if-changed={FILE}");
    let text = std::fs::read_to_string(FILE).unwrap_or_default();
    let mut given = HashMap::new();
    for line in text.lines().map(str::trim).filter(|l| !l.is_empty() && !l.starts_with('#')) {
        // the line is not shown: it may have the password
        let (key, value) = line.split_once('=').unwrap_or_else(|| panic!("{FILE}: há uma linha que não é CHAVE=valor"));
        let key = KEYS.into_iter().find(|k| *k == key.trim());
        given.insert(key.unwrap_or_else(|| panic!("{FILE}: só valem {KEYS:?}")), value.trim().to_string());
    }
    for key in KEYS {
        println!("cargo:rerun-if-env-changed={key}");
        if let Ok(value) = std::env::var(key) {
            given.insert(key, value);
        }
    }
    let get = |key: &str| given.get(key).cloned().unwrap_or_default();
    if get("DEVUI_WIFI_SSID").is_empty() {
        println!("cargo:warning=sem rede Wi-Fi: escreva DEVUI_WIFI_SSID e DEVUI_WIFI_PASS no {FILE} (README.md)");
    }
    let ca = get("DEVUI_CA");
    let ca = if ca.is_empty() {
        ca
    } else {
        println!("cargo:rerun-if-changed={ca}");
        std::fs::read_to_string(&ca).unwrap_or_else(|e| panic!("DEVUI_CA {ca}: {e}"))
    };
    let port = get("DEVUI_PORT");
    let port: u16 = if port.is_empty() { 443 } else { port.parse().expect("DEVUI_PORT: o número da porta") };
    let option = |s: &str| if s.is_empty() { "None".to_string() } else { format!("Some(c{s:?})") };
    let code = format!(
        "pub const WIFI_SSID: &str = {:?};\npub const WIFI_PASS: &str = {:?};\n\
         pub const PROJECT_KEY: Option<&core::ffi::CStr> = {};\n\
         pub const HOST: Option<&core::ffi::CStr> = {};\npub const PORT: u16 = {port};\n\
         pub const CA: Option<&core::ffi::CStr> = {};\n",
        get("DEVUI_WIFI_SSID"),
        get("DEVUI_WIFI_PASS"),
        option(&get("DEVUI_PROJECT_KEY")),
        option(&get("DEVUI_HOST")),
        option(&ca),
    );
    std::fs::write(Path::new(&std::env::var_os("OUT_DIR").unwrap()).join("local.rs"), code).unwrap();
}

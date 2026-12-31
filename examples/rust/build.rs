// The example's build script: the link arguments of esp-idf-sys, the page of web/ packed by the SDK's packer, and the
// local settings (Wi-Fi and the test gateway), which stay out of git.
//
// Local settings, read from the environment at build time (or from `local.env` beside this file, KEY=value lines, out
// of git): DEVUI_WIFI_SSID, DEVUI_WIFI_PASS, DEVUI_HOST (the gateway, as in its certificate), DEVUI_PORT and DEVUI_CA
// (a PEM file with its roots), and DEVUI_SNTP (1: the app's SNTP on; off by default, since the SDK sets the clock from
// the server's time, DEVUI_EV_CLOCK_SET), and DEVUI_DB_TABLE (a table of the owner account for src/banco.rs; none: the
// database's example off), DEVUI_OTA_KEY (the product's firmware key, 64 hex characters, for src/atualizacao.rs; none:
// the OTA off), DEVUI_OTA_CONFIRMA (sdk, the default, or app: the new image confirmed by the app 60 s after its
// boot) and DEVUI_FILE_BYTES (the size of the file src/arquivo.rs sends to the cloud, 1 to 104857600; none: no file).
// Without DEVUI_HOST, the example goes to the service: gw-v1.thingface.com:443, the endpoint of a release build.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::process::Command;

fn main() {
    embuild::espidf::sysenv::output();

    let manifest = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let out = PathBuf::from(std::env::var("OUT_DIR").unwrap());

    // the page: tools/devui_pack.py of the SDK (the root comes from the devui crate, links = "devui")
    let sdk = PathBuf::from(std::env::var("DEP_DEVUI_SDK_ROOT").expect("DEP_DEVUI_SDK_ROOT (the devui crate)"));
    // the page of the "Estado da placa" UI, the same as the C example's (F1 T3.5): one page, one message contract
    let web = manifest.join("../estado-da-placa/web");
    println!("cargo:rerun-if-changed={}", web.display());
    let bundle = out.join("bundle");
    let version = std::env::var("CARGO_PKG_VERSION").unwrap();
    pack(&sdk.join("tools/devui_pack.py"), &web, &bundle, &version);

    // the app's version in the HELLO: the crate's, plus the first 8 hex of the binding's mark, so the server's log
    // ("saúde do HELLO", fw=) says which binding the firmware was built against (F1 T3.1)
    let mark = std::env::var("DEP_DEVUI_HEADERS_SHA256").expect("DEP_DEVUI_HEADERS_SHA256 (the devui crate)");
    println!("cargo:rustc-env=DEVUI_EXAMPLE_FW=rust {version}+{}", &mark[..8]);

    let local = local_settings(&manifest);
    let get = |k: &str| local.get(k).cloned().unwrap_or_default();
    let host = get("DEVUI_HOST");
    let ca = match get("DEVUI_CA") {
        p if p.is_empty() => String::new(),
        p => {
            let p = Path::new(&p);
            let p = if p.is_absolute() { p.to_path_buf() } else { manifest.join(p) };
            println!("cargo:rerun-if-changed={}", p.display());
            std::fs::read_to_string(&p).unwrap_or_else(|e| panic!("DEVUI_CA {}: {e}", p.display()))
        }
    };
    let port: u16 = match get("DEVUI_PORT") {
        p if p.is_empty() => 443,
        p => p.parse().expect("DEVUI_PORT: a port number"),
    };
    let cstr = |s: &str| {
        assert!(!s.contains('\0'), "a NUL in a local setting");
        format!("c{s:?}")
    };
    let text = format!(
        "pub const WIFI_SSID: &str = {:?};\n\
         pub const WIFI_PASS: &str = {:?};\n\
         pub const HOST: Option<&core::ffi::CStr> = {};\n\
         pub const PORT: u16 = {port};\n\
         pub const CA_PEM: Option<&core::ffi::CStr> = {};\n\
         pub const SNTP: bool = {};\n\
         pub const DB_TABLE: Option<&str> = {};\n\
         pub const OTA_KEY: Option<&[[u8; 32]]> = {};\n\
         pub const OTA_APP_CONFIRMS: bool = {};\n\
         pub const FILE_BYTES: Option<u32> = {};\n",
        get("DEVUI_WIFI_SSID"),
        get("DEVUI_WIFI_PASS"),
        if host.is_empty() { "None".into() } else { format!("Some({})", cstr(&host)) },
        if ca.is_empty() { "None".into() } else { format!("Some({})", cstr(&ca)) },
        match get("DEVUI_SNTP").as_str() {
            "" | "0" => false,
            "1" => true,
            v => panic!("DEVUI_SNTP: 1 or 0, not {v:?}"),
        },
        match get("DEVUI_DB_TABLE") {
            t if t.is_empty() => "None".to_string(),
            t => format!("Some({t:?})"),
        },
        match get("DEVUI_OTA_KEY") {
            k if k.is_empty() => "None".to_string(),
            k => format!("Some(&[{:?}])", ota_key(&k)),
        },
        match get("DEVUI_OTA_CONFIRMA").as_str() {
            "" | "sdk" => false,
            "app" => true,
            v => panic!("DEVUI_OTA_CONFIRMA: sdk or app, not {v:?}"),
        },
        match get("DEVUI_FILE_BYTES") {
            n if n.is_empty() => "None".to_string(),
            n => match n.parse::<u32>() {
                Ok(v) if (1..=100 * 1024 * 1024).contains(&v) => format!("Some({v})"),
                _ => panic!("DEVUI_FILE_BYTES: 1 to 104857600, not {n:?}"),
            },
        },
    );
    std::fs::write(out.join("local.rs"), text).unwrap();
}

/// DEVUI_OTA_KEY: the portal's "Public key (hex)", 64 hex characters, as the 32 bytes of the key; a typo fails the
/// build, never a board.
fn ota_key(hex: &str) -> [u8; 32] {
    let hex = hex.trim();
    assert!(hex.len() == 64 && hex.bytes().all(|b| b.is_ascii_hexdigit()), "DEVUI_OTA_KEY: 64 hex characters");
    let mut k = [0u8; 32];
    for (i, b) in k.iter_mut().enumerate() {
        *b = u8::from_str_radix(&hex[2 * i..2 * i + 2], 16).unwrap();
    }
    k
}

fn pack(packer: &Path, web: &Path, out: &Path, version: &str) {
    println!("cargo:rerun-if-changed={}", packer.display());
    let mut last = None;
    for py in ["python3", "python"] {
        match Command::new(py)
            .arg(packer)
            .arg(web)
            .arg(out)
            .args(["--product", "devui-rust-example", "--version", version])
            .status()
        {
            Ok(s) if s.success() => return,
            // a failure of the packer itself (exit 2: a rule of the folder) is final; another code may be a stub
            // `python3` (the Store's alias on Windows): try the next name
            Ok(s) if s.code() == Some(2) => panic!("devui_pack.py refused {}: {s}", web.display()),
            Ok(s) => last = Some(format!("{py}: {s}")),
            Err(e) => last = Some(format!("{py}: {e}")),
        }
    }
    panic!("no python3 or python ran devui_pack.py: {last:?}");
}

fn local_settings(manifest: &Path) -> HashMap<String, String> {
    const KEYS: [&str; 10] = [
        "DEVUI_WIFI_SSID",
        "DEVUI_WIFI_PASS",
        "DEVUI_HOST",
        "DEVUI_PORT",
        "DEVUI_CA",
        "DEVUI_SNTP",
        "DEVUI_DB_TABLE",
        "DEVUI_OTA_KEY",
        "DEVUI_OTA_CONFIRMA",
        "DEVUI_FILE_BYTES",
    ];
    let mut m = HashMap::new();
    let file = manifest.join("local.env");
    println!("cargo:rerun-if-changed={}", file.display());
    if let Ok(text) = std::fs::read_to_string(&file) {
        for line in text.lines().map(str::trim).filter(|l| !l.is_empty() && !l.starts_with('#')) {
            let (k, v) = line.split_once('=').unwrap_or_else(|| panic!("local.env: {line:?} is not KEY=value"));
            assert!(KEYS.contains(&k.trim()), "local.env: unknown key {k:?}");
            m.insert(k.trim().to_string(), v.trim().to_string());
        }
    }
    for k in KEYS {
        println!("cargo:rerun-if-env-changed={k}");
        if let Ok(v) = std::env::var(k) {
            m.insert(k.to_string(), v);
        }
    }
    m
}

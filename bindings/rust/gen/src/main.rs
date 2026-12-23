//! Generates `bindings/rust/devui/src/sys.rs` from the public headers of the SDK, with the version mark (F1 T3.1).
//!
//!     cargo run --manifest-path bindings/rust/gen/Cargo.toml            write sys.rs
//!     cargo run --manifest-path bindings/rust/gen/Cargo.toml -- --check exit 1 when sys.rs is not what it would write
//!
//! Needs libclang (LIBCLANG_PATH when it is not found by itself). The headers are read as an ILP32 RISC-V target sees
//! them (`riscv32-unknown-none-elf`): the ESP32 chips, Xtensa and RISC-V, share that data model, and the layout tests
//! bindgen writes into sys.rs run on the real target when the firmware compiles, so a layout that differs fails there.
//! `esp_err.h` and `sdkconfig.h` come from the stubs of tests/api (the values of the ESP-IDF; no option on, as a product).

use std::path::{Path, PathBuf};
use std::process::ExitCode;

include!("../../mark.rs");

// The binding's freeing of a callback swapped out (devui/src/retire.rs, decision of 16/10) has no OS or C in it: its
// tests run here, on the host, against a model of the C's slot (retire_tests.rs).
#[cfg(test)]
extern crate alloc;
#[cfg(test)]
#[path = "../../devui/src/retire.rs"]
mod retire;
#[cfg(test)]
mod retire_tests;
// The pure part of the database module (devui/src/db/model.rs, 1.5.0): its values against devui.h, and the closure's
// trip through the C's context against a model of the C (db_tests.rs).
#[cfg(test)]
#[path = "../../devui/src/db/model.rs"]
mod db_model;
#[cfg(test)]
mod db_tests;
// The pure part of the devui-ota crate (devui-ota/src/model.rs, 1.6.0): its values against the headers, the offer and
// the hooks as the C calls them (ota_tests.rs).
#[cfg(test)]
#[path = "../../devui-ota/src/model.rs"]
mod ota_model;
#[cfg(test)]
mod ota_tests;
// The pure part of the devui-file crate (devui-file/src/model.rs, 1.14.0): its values against devui_file.h.
#[cfg(test)]
#[path = "../../devui-file/src/model.rs"]
mod file_model;
#[cfg(test)]
mod file_tests;

fn sdk_root() -> PathBuf {
    plain(Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..").canonicalize().expect("the root of the SDK"))
}

/// On Windows, `canonicalize` gives a verbatim path (`\\?\D:\...`), and clang finds no header under an include path
/// of that form (seen on 15/10: "'devui.h' file not found"): the plain form, when there is one.
fn plain(p: PathBuf) -> PathBuf {
    match p.to_str().and_then(|s| s.strip_prefix(r"\\?\")) {
        Some(rest) if !rest.starts_with(r"UNC\") => PathBuf::from(rest),
        _ => p,
    }
}

/// One generated file: the crate's folder (under bindings/rust), the headers of its mark, its wrapper's names and what
/// bindgen keeps.
struct Target {
    /// the crate's folder, under bindings/rust: its wrapper.h is read and its src/sys.rs written
    crate_dir: &'static str,
    /// the headers of its mark, in the order they are hashed (mark.rs)
    headers: &'static [&'static str],
    /// the wrapper's headers, said in the first line of the file
    from: &'static str,
    /// where the crate checks the C's version against the mark
    checked_at: &'static str,
    /// the machine the headers are read as
    clang_target: &'static str,
    include: &'static [&'static str],
    functions: &'static str,
    types: &'static str,
    vars: &'static str,
    /// the C types that come from esp-idf-sys, not from bindgen
    from_esp_idf_sys: &'static [&'static str],
}

const DEVUI: Target = Target {
    crate_dir: "devui",
    headers: &MARK_HEADERS,
    from: "devui.h and devui_version.h",
    checked_at: "devui::start",
    clang_target: "riscv32-unknown-none-elf",
    include: &["ports/esp-idf/devui/include", "core/include", "tests/api/stub"],
    // only the SDK's names: esp_err_t and the ESP_ERR_* come from esp-idf-sys
    functions: "devui_.*",
    types: "devui_.*",
    vars: "DEVUI_.*",
    from_esp_idf_sys: &[],
};

/// The `devui-ota` crate (1.6.0): devui_ota.h and the types of the core it takes (the offer, the hooks, the progress).
const DEVUI_OTA: Target = Target {
    crate_dir: "devui-ota",
    headers: &OTA_MARK_HEADERS,
    from: "devui_ota.h, devui_ota_engine.h, devui_fw.h and devui_version.h",
    checked_at: "devui_ota::begin",
    clang_target: "riscv32-unknown-none-elf",
    include: &["ports/esp-idf/devui_ota/include", "ports/esp-idf/devui/include", "core/include", "tests/api/stub"],
    functions: "devui_ota_(begin|restart_now|state|progress|attachment|attachment_info)",
    types: "devui_ota_(options|hooks|progress|attachment|ax_info)_t|devui_ota_phase_t|devui_fw_offer_t",
    vars: "DEVUI_OTA_(ACCEPT|DEFER|REFUSE|RESTART_NOW|RESTART_LATER)|DEVUI_FW_(MODE_URL|MODE_CHANNEL|VERSION_MAX|KEYS_MAX|ATTACH_MAX|ATTACH_NAME_MAX)",
    from_esp_idf_sys: &["esp_err_t", "esp_partition_t"],
};

/// The `devui-file` crate (1.14.0): devui_file.h, which takes nothing of the ESP-IDF nor of the core.
const DEVUI_FILE: Target = Target {
    crate_dir: "devui-file",
    headers: &FILE_MARK_HEADERS,
    from: "devui_file.h and devui_version.h",
    checked_at: "devui_file::send",
    clang_target: "riscv32-unknown-none-elf",
    include: &["ports/esp-idf/devui_file/include", "core/include"],
    functions: "devui_file_(send|err_name)",
    types: "devui_file_(send|result|err)_t",
    vars: "DEVUI_FILE_.*",
    from_esp_idf_sys: &[],
};

/// The `devui-pc` crate (the SDK on Linux and Windows): its own devui.h, on a 64-bit machine. The layout tests bindgen
/// writes run where it compiles, so Windows checks what was read here as Linux.
const DEVUI_PC: Target = Target {
    crate_dir: "devui-pc",
    headers: &PC_MARK_HEADERS,
    from: "ports/pc/include/devui.h, devui_file.h and devui_version.h",
    checked_at: "devui::start",
    clang_target: "x86_64-unknown-linux-gnu",
    include: &["ports/pc/include", "ports/esp-idf/devui_file/include", "core/include"],
    functions: "devui_.*",
    types: "devui_.*",
    vars: "DEVUI_.*",
    from_esp_idf_sys: &[],
};

const TARGETS: [&Target; 4] = [&DEVUI, &DEVUI_OTA, &DEVUI_FILE, &DEVUI_PC];

fn generate(root: &Path, t: &Target) -> Result<String, String> {
    let read = |name: &str| std::fs::read(root.join(name)).map_err(|e| format!("{name}: {e}"));
    let fingerprint = headers_fingerprint_of(t.headers, &read)?;
    let version = sdk_version(&String::from_utf8(read(VERSION_HEADER)?).map_err(|e| e.to_string())?)?;
    let mut b = bindgen::Builder::default()
        .header(root.join("bindings/rust").join(t.crate_dir).join("wrapper.h").display().to_string())
        .clang_args([format!("--target={}", t.clang_target), "-ffreestanding".to_string()])
        .clang_args(t.include.iter().map(|p| format!("-I{}", root.join(p).display())))
        .use_core()
        .ctypes_prefix("core::ffi")
        .allowlist_function(t.functions)
        .allowlist_type(t.types)
        .allowlist_var(t.vars)
        // C enums as plain constants: a value a later SDK adds can never be an invalid Rust enum
        .default_enum_style(bindgen::EnumVariation::Consts)
        .layout_tests(true)
        .generate_comments(true);
    for ty in t.from_esp_idf_sys {
        b = b.blocklist_type(*ty).raw_line(format!("use esp_idf_sys::{ty};"));
    }
    let bindings = b.generate().map_err(|e| format!("bindgen: {e}"))?;
    Ok(format!(
        "// @generated by bindings/rust/gen from wrapper.h ({from}) of this SDK; do not edit.\n\
         // Regenerate with `cargo run --manifest-path bindings/rust/gen/Cargo.toml` after any change of those headers:\n\
         // the build script of the {name} crate compares the mark below with the headers and fails while they differ.\n\
         {}\n\
         #![allow(non_camel_case_types, non_upper_case_globals, non_snake_case, dead_code, clippy::all)]\n\n\
         /// The SDK version the binding was generated from (devui_version.h), compared at {at} with the C.\n\
         pub const DEVUI_BINDING_SDK_VERSION: &str = \"{version}\";\n\
         /// The fingerprint of the headers the binding was generated from (bindings/rust/mark.rs).\n\
         pub const DEVUI_BINDING_HEADERS_SHA256: &str = \"{fingerprint}\";\n\n\
         {}",
        mark_line(&version, &fingerprint),
        // LF on every host: on Windows the rustfmt that bindgen runs writes CRLF (seen on 15/10), and the file would
        // differ from the one the VM writes
        bindings.to_string().replace('\r', ""),
        from = t.from,
        name = t.crate_dir,
        at = t.checked_at,
    ))
}

fn main() -> ExitCode {
    let check = std::env::args().nth(1).as_deref() == Some("--check");
    let root = sdk_root();
    let mut stale = false;
    for t in TARGETS {
        let out = root.join("bindings/rust").join(t.crate_dir).join("src/sys.rs");
        let text = match generate(&root, t) {
            Ok(t) => t,
            Err(e) => {
                eprintln!("devui-bindgen: {}: {e}", t.crate_dir);
                return ExitCode::from(2);
            }
        };
        if check {
            let now = std::fs::read_to_string(&out).unwrap_or_default().replace('\r', "");
            if now != text {
                eprintln!("devui-bindgen: {} is not what the headers give now: regenerate it", out.display());
                stale = true;
            } else {
                println!("ok: {} is up to date", out.display());
            }
            continue;
        }
        if let Err(e) = std::fs::write(&out, &text) {
            eprintln!("devui-bindgen: {}: {e}", out.display());
            return ExitCode::from(2);
        }
        println!("wrote {}", out.display());
    }
    if stale {
        ExitCode::from(1)
    } else {
        ExitCode::SUCCESS
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_verbatim_path_loses_its_prefix() {
        assert_eq!(plain(PathBuf::from(r"\\?\D:\sdk")), PathBuf::from(r"D:\sdk"));
        assert_eq!(plain(PathBuf::from(r"\\?\UNC\host\share")), PathBuf::from(r"\\?\UNC\host\share"));
        assert_eq!(plain(PathBuf::from("/home/user/sdk")), PathBuf::from("/home/user/sdk"));
    }

    #[test]
    fn sha256_fips_vectors() {
        assert_eq!(sha256_hex(b""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        assert_eq!(sha256_hex(b"abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        assert_eq!(
            sha256_hex(b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"
        );
        // a million 'a': many blocks, and a length that crosses the padding of a block
        assert_eq!(
            sha256_hex(&vec![b'a'; 1_000_000]),
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"
        );
    }

    fn headers(devui_h: &'static str, version_h: &'static str) -> impl Fn(&str) -> Result<Vec<u8>, String> {
        move |name: &str| match name {
            n if n == MARK_HEADERS[0] => Ok(devui_h.as_bytes().to_vec()),
            n if n == MARK_HEADERS[1] => Ok(version_h.as_bytes().to_vec()),
            n => Err(format!("{n}: not a header of the mark")),
        }
    }

    const V000: &str = "#define DEVUI_VERSION_MAJOR 0\n#define DEVUI_VERSION_MINOR 0\n#define DEVUI_VERSION_PATCH 0\n";
    const V001: &str = "#define DEVUI_VERSION_MAJOR 0\n#define DEVUI_VERSION_MINOR 0\n#define DEVUI_VERSION_PATCH 1\n";

    fn generated_from(read: &dyn Fn(&str) -> Result<Vec<u8>, String>, version: &str) -> String {
        format!("// header\n{}\npub const X: u32 = 1;\n", mark_line(version, &headers_fingerprint(read).unwrap()))
    }

    #[test]
    fn the_same_headers_pass() {
        let read = headers("int devui_start(void);\n", V000);
        let gen = generated_from(&read, "0.0.0");
        assert_eq!(check_mark(&gen, &read).unwrap().0, "0.0.0");
    }

    #[test]
    fn a_changed_devui_h_fails() {
        // the control of T3.1: the binding generated before a change of devui.h
        let before = headers("typedef struct { int a; } devui_config_t;\n", V000);
        let gen = generated_from(&before, "0.0.0");
        let after = headers("typedef struct { int a; int b; } devui_config_t;\n", V000);
        let err = check_mark(&gen, &after).unwrap_err();
        assert!(err.contains("generated from other headers"), "{err}");
    }

    #[test]
    fn a_change_of_one_byte_fails() {
        let before = headers("int devui_start(void);\n", V000);
        let gen = generated_from(&before, "0.0.0");
        assert!(check_mark(&gen, &headers("int devui_start(void);\n\n", V000)).is_err());
    }

    #[test]
    fn a_new_version_fails() {
        let before = headers("int devui_start(void);\n", V000);
        let gen = generated_from(&before, "0.0.0");
        let err = check_mark(&gen, &headers("int devui_start(void);\n", V001)).unwrap_err();
        assert!(err.contains("sdk=0.0.1"), "{err}");
    }

    #[test]
    fn a_mark_that_lies_about_the_version_fails() {
        let read = headers("int devui_start(void);\n", V000);
        let gen = generated_from(&read, "0.0.1");
        assert!(check_mark(&gen, &read).is_err());
    }

    #[test]
    fn crlf_hashes_as_lf() {
        let lf = headers("a\nb\n", V000);
        let crlf = headers("a\r\nb\r\n", V000);
        assert_eq!(headers_fingerprint(&lf).unwrap(), headers_fingerprint(&crlf).unwrap());
    }

    #[test]
    fn no_mark_or_a_broken_one_fails() {
        let read = headers("x\n", V000);
        assert!(check_mark("pub const X: u32 = 1;\n", &read).is_err());
        assert!(check_mark(&format!("{MARK_PREFIX}sdk=0.0.0 headers=abc\n"), &read).is_err());
        assert!(parse_mark(&format!("{MARK_PREFIX}sdk=0.0.0 headers=abc\n")).is_err(), "a short fingerprint");
        assert!(parse_mark(&format!("{MARK_PREFIX}sdk=0.0.0 headers={}\n", "0".repeat(64))).is_ok());
        assert!(check_mark(&format!("{MARK_PREFIX}headers={}\n", "0".repeat(64)), &read).is_err());
    }

    #[test]
    fn the_version_is_read_from_the_defines() {
        assert_eq!(sdk_version(V001).unwrap(), "0.0.1");
        assert!(sdk_version("#define DEVUI_VERSION_MAJOR 0\n").is_err());
        assert!(sdk_version("#define DEVUI_VERSION_MAJOR x\n#define DEVUI_VERSION_MINOR 0\n#define DEVUI_VERSION_PATCH 0\n").is_err());
    }

    #[test]
    fn the_sys_rs_of_the_repository_matches_its_headers() {
        // the same check the devui crate's build script makes, here on the host
        let root = sdk_root();
        let gen = std::fs::read_to_string(root.join("bindings/rust/devui/src/sys.rs")).unwrap();
        let read = |name: &str| std::fs::read(root.join(name)).map_err(|e| format!("{name}: {e}"));
        check_mark(&gen, &read).unwrap();
    }

    #[test]
    fn the_ota_sys_rs_of_the_repository_matches_its_headers() {
        // the check of the devui-ota crate's build script (1.6.0), over its own headers
        let root = sdk_root();
        let gen = std::fs::read_to_string(root.join("bindings/rust/devui-ota/src/sys.rs")).unwrap();
        let read = |name: &str| std::fs::read(root.join(name)).map_err(|e| format!("{name}: {e}"));
        check_mark_of(&OTA_MARK_HEADERS, &gen, &read).unwrap();
        // and a change of one of them only (devui_fw.h) fails it
        let changed = |name: &str| {
            let mut b = read(name)?;
            if name == OTA_MARK_HEADERS[2] {
                b.push(b' ');
            }
            Ok(b)
        };
        assert!(check_mark_of(&OTA_MARK_HEADERS, &gen, &changed).is_err());
    }
}

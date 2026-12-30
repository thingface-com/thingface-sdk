// Builds the C of the SDK (the core and ports/pc, from this same repository) against the OpenSSL 3 that openssl-sys found,
// after the check of the binding's mark, as the ESP32's crate does (F1 T3.1): src/sys.rs says which headers it was
// generated from, and the build stops when they changed since.

use std::path::{Path, PathBuf};

include!("../mark.rs");

fn main() {
    let manifest = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let root = manifest.join("../../..");
    let sys = manifest.join("src/sys.rs");
    println!("cargo:rerun-if-changed={}", sys.display());
    for h in PC_MARK_HEADERS {
        println!("cargo:rerun-if-changed={}", root.join(h).display());
    }
    let generated = std::fs::read_to_string(&sys).unwrap_or_else(|e| panic!("{}: {e}", sys.display()));
    let read = |name: &str| std::fs::read(root.join(name)).map_err(|e| format!("{name}: {e}"));
    // the module `thing`, with headers and a mark of its own
    let thing = root.join("bindings/rust/devui/src/thing/sys.rs");
    for p in THING_MARK_HEADERS.map(|h| root.join(h)).iter().chain([&thing]) {
        println!("cargo:rerun-if-changed={}", p.display());
    }
    let text = std::fs::read_to_string(&thing).unwrap_or_else(|e| panic!("{}: {e}", thing.display()));
    if let Err(e) = check_thing_mark(&text, &read) {
        eprintln!(
            "devui-pc: {} is stale: {e}.\nRegenerate it: cargo run --manifest-path bindings/rust/gen/Cargo.toml",
            thing.display()
        );
        std::process::exit(1);
    }
    match check_mark_of(&PC_MARK_HEADERS, &generated, &read) {
        Ok((version, _)) => {
            println!("cargo:sdk_root={}", root.canonicalize().unwrap_or_else(|_| root.clone()).display());
            println!("cargo:sdk_version={version}");
        }
        Err(e) => {
            eprintln!(
                "devui-pc: {} is stale: {e}.\nRegenerate it: cargo run --manifest-path bindings/rust/gen/Cargo.toml",
                sys.display()
            );
            std::process::exit(1);
        }
    }
    compile(&root);
}

fn compile(root: &Path) {
    let windows = std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows");
    let mut b = cc::Build::new();
    let pc = root.join("ports/pc/src");
    let mut files: Vec<PathBuf> = [root.join("core/src"), pc.clone()]
        .iter()
        .flat_map(|d| std::fs::read_dir(d).unwrap_or_else(|e| panic!("{}: {e}", d.display())))
        .filter_map(|e| Some(e.ok()?.path()))
        .filter(|p| p.extension().is_some_and(|x| x == "c"))
        // the firmware update is the board's (devui_ota)
        .filter(|p| !p.ends_with("devui_fw.c") && !p.ends_with("devui_ota_engine.c"))
        .filter(|p| !p.ends_with(if windows { "os_posix.c" } else { "os_win.c" }))
        .collect();
    files.sort();
    b.include(root.join("ports/pc/include")).include(&pc).include(root.join("core/include"));
    b.include(root.join("ports/esp-idf/devui")).include(root.join("ports/esp-idf/devui_file/include"));
    if let Some(inc) = std::env::var_os("DEP_OPENSSL_INCLUDE") {
        for p in std::env::split_paths(&inc) {
            b.include(p);
        }
    }
    // the same room as CMakeLists.txt gives the library
    b.define("DEVUI_CONN_TXQ", "272000u").define("DEVUI_CONN_TXBUF", "8192u");
    b.define("DEVUI_LOCAL_TABS_MAX", "8u").define("DEVUI_DB_PERSIST_MAX", "65536u");
    if std::env::var_os("CARGO_FEATURE_VENDORED").is_some() {
        b.define("DEVUI_PC_OWN_OPENSSL", None); // the program's alone: the system's openssl.cnf is for the system's
    }
    let direct = std::env::var_os("CARGO_FEATURE_DIRECT").is_some();
    if direct {
        b.define("DEVUI_DIRECT", None);
    }
    b.flag_if_supported("-std=c99").warnings(false);
    // devui_file: the board's own code, over the names of ports/pc/src/file; apart, so only it sees them
    let mut f = b.clone();
    f.include(pc.join("file"));
    let filed = root.join("ports/esp-idf/devui_file");
    f.file(pc.join("file/file_shim.c")).file(filed.join("devui_file.c")).file(filed.join("devui_file_parse.c"));
    for p in &files {
        println!("cargo:rerun-if-changed={}", p.display());
        b.file(p);
    }
    for d in ["ports/pc", "core", "ports/esp-idf/devui_file"] {
        println!("cargo:rerun-if-changed={}", root.join(d).display());
    }
    // one archive: the two halves call each other
    for o in f.compile_intermediates() {
        b.object(o);
    }
    b.compile("devui_pc");
    if direct {
        compile_direct(root, windows); // after devui_pc, which calls it: the order the linker needs
    }
    if windows {
        for l in ["ws2_32", "crypt32", "advapi32", "user32", "iphlpapi", "bcrypt"] {
            println!("cargo:rustc-link-lib={l}");
        }
    }
}

/// ports/pc/src/direct.cpp and what it stands on, with the same definitions as third_party/rtc.cmake.
fn compile_direct(root: &Path, windows: bool) {
    let rtc = root.join("third_party/rtc");
    let mut c = cc::Build::new();
    c.warnings(false).define("RTC_STATIC", None).define("RTC_ENABLE_MEDIA", "0");
    c.define("RTC_ENABLE_WEBSOCKET", "0");
    if let Some(inc) = std::env::var_os("DEP_OPENSSL_INCLUDE") {
        for p in std::env::split_paths(&inc) {
            c.include(p);
        }
    }
    c.include(rtc.join("libdatachannel/include"));
    let mut cpp = c.clone();
    cpp.cpp(true).std("c++17");
    if std::env::var("CARGO_CFG_TARGET_ENV").as_deref() == Ok("msvc") {
        cpp.flag("/EHsc"); // without it an exception leaves the locks on its way taken
    }
    let mut own = cpp.clone();
    own.file(root.join("ports/pc/src/direct.cpp")).define("DEVUI_DIRECT", None);
    own.include(root.join("ports/pc/include")).include(root.join("ports/pc/src")).include(root.join("core/include"));
    println!("cargo:rerun-if-changed={}", rtc.display());

    for b in [&mut c, &mut cpp] {
        for (k, v) in [("USE_GNUTLS", "0"), ("USE_MBEDTLS", "0"), ("USE_NICE", "0"), ("RTC_SYSTEM_JUICE", "0"), ("USE_NETTLE", "0")] {
            b.define(k, v);
        }
        for k in ["RTC_EXPORTS", "JUICE_STATIC", "NO_SERVER", "__Userspace__", "SCTP_SIMPLE_ALLOCATOR", "SCTP_PROCESS_LEVEL_LOCKS"] {
            b.define(k, None);
        }
        if windows {
            for k in ["WIN32_LEAN_AND_MEAN", "NOMINMAX", "_CRT_SECURE_NO_WARNINGS"] {
                b.define(k, None);
            }
        } else {
            b.define("_GNU_SOURCE", None).define("SCTP_STDINT_INCLUDE", "<stdint.h>");
        }
        b.flag_if_supported("-w").flag_if_supported("-fvisibility=hidden");
        for d in ["libdatachannel/include/rtc", "libdatachannel/src", "libjuice/include", "libjuice/include/juice", "libjuice/src",
                  "usrsctp/usrsctplib", "plog/include"] {
            b.include(rtc.join(d));
        }
    }
    sources(&rtc.join("libdatachannel"), "cpp", &mut cpp);
    sources(&rtc.join("libjuice/src"), "c", &mut c);
    sources(&rtc.join("usrsctp/usrsctplib"), "c", &mut c);
    own.compile("devui_direct");
    for o in c.compile_intermediates() {
        cpp.object(o);
    }
    cpp.compile("devui_rtc");
}

/// Every file with that extension under a folder, in a fixed order.
fn sources(dir: &Path, ext: &str, b: &mut cc::Build) {
    let mut all: Vec<PathBuf> = std::fs::read_dir(dir).unwrap_or_else(|e| panic!("{}: {e}", dir.display())).map(|e| e.unwrap().path()).collect();
    all.sort();
    for p in all {
        if p.is_dir() {
            sources(&p, ext, b);
        } else if p.extension().is_some_and(|x| x == ext) {
            b.file(p);
        }
    }
}

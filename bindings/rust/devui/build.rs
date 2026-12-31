// The check of the binding's mark (F1 T3.1; the lesson of the "old C", scope §17): src/sys.rs says which headers it
// was generated from, and the build stops here when devui.h or devui_version.h changed since, instead of compiling
// Rust against a layout the C no longer has. It reruns whenever one of them, or sys.rs, changes.
//
// It also hands the app's build script, through `links = "devui"`, the root of the SDK (DEP_DEVUI_SDK_ROOT: for
// tools/devui_pack.py) and the mark (DEP_DEVUI_SDK_VERSION, DEP_DEVUI_HEADERS_SHA256); and it says the trust profile of
// the C beside it, for `Config::default()` to have the endpoint of that profile.

use std::path::{Path, PathBuf};

include!("../mark.rs");

fn main() {
    println!("cargo:rustc-check-cfg=cfg(devui_trust, values(\"release\", \"dev\", \"test\"))");
    let cfgs = std::env::var("DEP_ESP_IDF_EMBUILD_CFG_ARGS").unwrap_or_default();
    let Some(profile) = trust_profile(&cfgs) else {
        eprintln!(
            "devui: the C of the SDK is not in this ESP-IDF build. What leaves it out:\n\
             - an ESP-IDF build from before this crate was in the Cargo.toml: cargo clean -p esp-idf-sys, and build again;\n\
             - the target folder outside the program's (CARGO_TARGET_DIR, or target-dir in .cargo/config.toml);\n\
             - this crate taken through another one: it has to be in the [dependencies] of the program itself"
        );
        std::process::exit(1);
    };
    println!("cargo:rustc-cfg=devui_trust=\"{profile}\"");
    let manifest = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let root = manifest.join("../../..");
    let sys = manifest.join("src/sys.rs");
    println!("cargo:rerun-if-changed={}", sys.display());
    for h in MARK_HEADERS {
        println!("cargo:rerun-if-changed={}", root.join(h).display());
    }
    let generated = std::fs::read_to_string(&sys).unwrap_or_else(|e| panic!("{}: {e}", sys.display()));
    let read = |name: &str| std::fs::read(root.join(name)).map_err(|e| format!("{name}: {e}"));
    // the module `thing`, with headers and a mark of its own
    let thing = manifest.join("src/thing/sys.rs");
    for p in THING_MARK_HEADERS.map(|h| root.join(h)).iter().chain([&thing]) {
        println!("cargo:rerun-if-changed={}", p.display());
    }
    let text = std::fs::read_to_string(&thing).unwrap_or_else(|e| panic!("{}: {e}", thing.display()));
    if let Err(e) = check_thing_mark(&text, &read) {
        eprintln!(
            "devui: {} is stale: {e}.\nRegenerate it: cargo run --manifest-path bindings/rust/gen/Cargo.toml",
            thing.display()
        );
        std::process::exit(1);
    }
    match check_mark(&generated, &read) {
        Ok((version, fingerprint)) => {
            println!("cargo:sdk_root={}", canonical(&root).display());
            println!("cargo:sdk_version={version}");
            println!("cargo:headers_sha256={fingerprint}");
        }
        Err(e) => {
            // the message of the build error: what differs and the command that fixes it
            eprintln!(
                "devui: {} is stale: {e}.\nRegenerate it on the PC: cargo run --manifest-path bindings/rust/gen/Cargo.toml",
                sys.display()
            );
            std::process::exit(1);
        }
    }
}

fn canonical(p: &Path) -> PathBuf {
    p.canonicalize().unwrap_or_else(|_| p.to_path_buf())
}

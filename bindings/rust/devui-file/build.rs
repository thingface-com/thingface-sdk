// The check of the crate's mark (1.14.0; the lesson of the "old C", scope §17), as the devui crate's: src/sys.rs says
// which headers it was generated from (FILE_MARK_HEADERS of bindings/rust/mark.rs), and the build stops here when one of
// them changed since, instead of compiling Rust against a layout the C no longer has.

use std::path::PathBuf;

include!("../mark.rs");

fn main() {
    let manifest = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let root = manifest.join("../../..");
    let sys = manifest.join("src/sys.rs");
    println!("cargo:rerun-if-changed={}", sys.display());
    for h in FILE_MARK_HEADERS {
        println!("cargo:rerun-if-changed={}", root.join(h).display());
    }
    let generated = std::fs::read_to_string(&sys).unwrap_or_else(|e| panic!("{}: {e}", sys.display()));
    let read = |name: &str| std::fs::read(root.join(name)).map_err(|e| format!("{name}: {e}"));
    if let Err(e) = check_mark_of(&FILE_MARK_HEADERS, &generated, &read) {
        eprintln!(
            "devui-file: {} is stale: {e}.\nRegenerate it on the PC: cargo run --manifest-path bindings/rust/gen/Cargo.toml",
            sys.display()
        );
        std::process::exit(1);
    }
}

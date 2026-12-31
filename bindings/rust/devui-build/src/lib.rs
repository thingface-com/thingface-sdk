//! The code of a schema, made when the program is compiled. The whole `build.rs`:
//!
//! ```ignore
//! fn main() {
//!     devui_build::schema("casa.json");
//! }
//! ```
//!
//! and in the program, `devui::schema!(casa);`, with the schema's `name`. On ESP-IDF there is one more line, the one every program
//! has: `embuild::espidf::sysenv::output();`. A page inside the firmware takes [`page`]. The code is what `devui schema gen --rust` writes, with the
//! same checks, and it needs what every tool of the SDK does: Python 3, with nothing installed in it.

use std::ffi::OsStr;
use std::path::{Path, PathBuf};
use std::process::{exit, Command};

/// Makes the code of the schema in `path`, relative to the package's folder, and again when it changes. What is wrong with
/// the schema stops the compilation, with the field and what to do.
pub fn schema(path: impl AsRef<Path>) {
    let path = path.as_ref();
    let copies = path.with_file_name("esquema"); // the published versions, which no longer change
    changes(&["devui_contract_rust.py", "devui_contract.py", "devui.py"]);
    println!("cargo:rerun-if-changed={}", path.display());
    if copies.is_dir() {
        println!("cargo:rerun-if-changed={}", copies.display());
    }
    run("devui_contract_rust.py", &[path.as_os_str(), out_dir().as_os_str()]);
}

/// The page that goes inside the firmware, from the folder `web`: writes there what the page imports, `casa.js` and its types
/// `casa.d.ts`, made of the schema in `path`, and packs the folder. Both are generated: keep them out of git. In the program:
///
/// ```ignore
/// static PAGE: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/bundle/bundle.dvu"));
/// static MANIFEST: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/bundle/bundle.manifest.json"));
/// // devui::Config { bundle: Some((PAGE, MANIFEST)), .. }
/// ```
pub fn page(path: impl AsRef<Path>, web: impl AsRef<Path>) {
    let (path, web) = (path.as_ref(), web.as_ref());
    changes(&["devui_build.py", "devui_pack.py"]);
    println!("cargo:rerun-if-changed={}", web.display());
    run("devui_build.py", &[path.as_os_str(), "--web".as_ref(), web.as_os_str()]);
    let of = |name| std::env::var_os(name).unwrap_or_default();
    let (name, version) = (of("CARGO_PKG_NAME"), of("CARGO_PKG_VERSION"));
    let bundle = out_dir().join("bundle");
    run("devui_pack.py", &[web.as_os_str(), bundle.as_os_str(), "--product".as_ref(), &name, "--version".as_ref(), &version]);
}

fn out_dir() -> PathBuf {
    PathBuf::from(std::env::var_os("OUT_DIR").expect("OUT_DIR: o devui_build é para o build.rs"))
}

fn tools() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tools")
}

/// Runs again when one of these tools changes.
fn changes(files: &[&str]) {
    println!("cargo:rerun-if-env-changed=PYTHON");
    for f in files {
        println!("cargo:rerun-if-changed={}", tools().join(f).display());
    }
}

/// Runs a tool of the SDK, and stops the compilation if it refuses.
fn run(tool: &str, args: &[&OsStr]) {
    let Some(python) = python() else {
        eprintln!("devui-build: não achei o Python 3, que o SDK usa ao compilar: instale-o, ou diga onde está na variável PYTHON");
        exit(1);
    };
    // -B: the SDK's folder may be read only
    match Command::new(&python).arg("-B").arg(tools().join(tool)).args(args).status() {
        Ok(s) if s.success() => (),
        Ok(_) => exit(1), // it said why
        Err(e) => {
            eprintln!("devui-build: {python}: {e}");
            exit(1);
        }
    }
}

/// The first one that runs: on Windows, `python3` may be only the Store's invitation to install it.
#[doc(hidden)]
pub fn python() -> Option<String> {
    let given = std::env::var("PYTHON").ok().filter(|p| !p.is_empty());
    given.into_iter().chain(["python3", "python"].map(String::from)).find(|p| {
        let v = Command::new(p).args(["-c", "import sys; sys.exit(sys.version_info < (3, 8))"]).output();
        v.is_ok_and(|v| v.status.success())
    })
}

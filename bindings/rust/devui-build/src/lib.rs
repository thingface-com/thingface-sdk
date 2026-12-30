//! The code of a schema, made when the program is compiled. The whole `build.rs`:
//!
//! ```ignore
//! fn main() {
//!     devui_build::schema("casa.json");
//! }
//! ```
//!
//! and in the program, `devui::schema!(casa);`, with the schema's `name`. It is what `devui schema gen --rust` writes, with the
//! same checks, and it needs what every tool of the SDK does: Python 3, with nothing installed in it.

use std::path::{Path, PathBuf};
use std::process::{exit, Command};

/// Makes the code of the schema in `path`, relative to the package's folder, and again when it changes. What is wrong with
/// the schema stops the compilation, with the field and what to do.
pub fn schema(path: impl AsRef<Path>) {
    let path = path.as_ref();
    let tools = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tools");
    let out = PathBuf::from(std::env::var_os("OUT_DIR").expect("OUT_DIR: devui_build::schema é para o build.rs"));
    let copies = path.with_file_name("esquema"); // the published versions, which no longer change
    println!("cargo:rerun-if-env-changed=PYTHON");
    for p in ["devui_contract_rust.py", "devui_contract.py", "devui.py"].map(|f| tools.join(f)).iter().chain([&path.to_path_buf()]) {
        println!("cargo:rerun-if-changed={}", p.display());
    }
    if copies.is_dir() {
        println!("cargo:rerun-if-changed={}", copies.display());
    }
    let Some(python) = python() else {
        eprintln!("devui-build: não achei o Python 3, que gera o código de {}: instale-o, ou diga onde está na variável PYTHON", path.display());
        exit(1);
    };
    // -B: the SDK's folder may be read only
    match Command::new(&python).arg("-B").arg(tools.join("devui_contract_rust.py")).arg(path).arg(&out).status() {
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

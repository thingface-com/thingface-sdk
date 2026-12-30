use std::path::{Path, PathBuf};
use std::process::Command;

fn main() {
    let schemas = [
        ("casa", "../casa/casa.json"),
        ("tipos", "tipos.json"),
        ("listas", "../../../tests/thing/listas.json"),
        ("so_estado", "so_estado.json"),
        ("so_set", "so_set.json"),
        ("so_actions", "so_actions.json"),
    ];
    for (_, path) in schemas {
        devui_build::schema(path);
    }
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("none") {
        return; // a chip, only to check: the layouts are of its 32 bits
    }
    let root = Path::new("../../..");
    let (core, tests) = (root.join("core"), root.join("tests"));
    let mut b = cc::Build::new();
    b.include(core.join("include")).include(&tests).define("_CRT_SECURE_NO_WARNINGS", None).warnings(false);
    b.flag_if_supported("-std=gnu11").flag_if_supported("/std:c11").flag_if_supported("/utf-8");

    // the same tables, of the C's generator
    let out = PathBuf::from(std::env::var_os("OUT_DIR").unwrap());
    let python = devui_build::python().expect("Python 3");
    for (name, path) in schemas {
        let header = out.join(format!("{name}.h"));
        let made = Command::new(&python).arg("-B").arg(root.join("tools/devui.py")).args(["schema", "gen", path, "--c"]).arg(&header).output();
        let made = made.unwrap();
        assert!(made.status.success(), "{}", String::from_utf8_lossy(&made.stderr));
        let mut t = b.clone();
        t.include(&out).define("SCHEMA", name).define("HEADER", &*format!("\"{name}.h\"")).file("c/tables.c");
        t.compile(&format!("tables_{name}"));
    }

    // the engine; what is of the heap goes by the tests' own
    let mut thing = b.clone();
    thing.define("devui_thing_borrow", "core_borrow").file(core.join("src/devui_conn_thing.c"));
    let mut sources: Vec<PathBuf> = std::fs::read_dir(core.join("src")).unwrap().map(|e| e.unwrap().path()).collect();
    sources.retain(|p| p.extension().is_some_and(|x| x == "c") && !p.ends_with("devui_conn_thing.c"));
    sources.sort();
    b.files(sources).files(["c/cloud.c", "c/layout.c"]).file(tests.join("sha256.c"));
    for o in thing.compile_intermediates() {
        b.object(o);
    }
    b.compile("cloud");
    for p in [core, tests.join("thing_cloud.h"), tests.join("devui_test.h"), PathBuf::from("c"), PathBuf::from("build.rs")] {
        println!("cargo:rerun-if-changed={}", p.display());
    }
}

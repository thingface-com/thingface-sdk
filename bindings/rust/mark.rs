// The version mark of the generated binding (F1 T3.1; the lesson of the "old C", scope §17): which SDK version and which
// exact bytes of the public headers `devui/src/sys.rs` was generated from. Shared, by `include!`, by the generator
// (`gen/`, which writes the mark) and by the build script of the `devui` crate (which checks it on every build): a
// header changed after the generation fails the build, naming the regeneration command, instead of compiling Rust
// against a struct layout the C no longer has.
//
// No dependencies (the build script of every app runs this): a SHA-256 of its own, checked against the FIPS 180-2
// vectors in `gen`'s tests.

/// The public headers the binding is generated from, relative to the root of the SDK, in the order they are hashed.
pub const MARK_HEADERS: [&str; 2] = ["ports/esp-idf/devui/include/devui.h", "core/include/devui/devui_version.h"];
/// The headers of the `devui-ota` crate's `src/sys.rs` (1.6.0): `devui_ota.h` and the two of the core it takes its
/// types from, and the version, in the order they are hashed.
#[allow(dead_code)] // each includer uses a part
pub const OTA_MARK_HEADERS: [&str; 4] = [
    "ports/esp-idf/devui_ota/include/devui_ota.h",
    "core/include/devui/devui_ota_engine.h",
    "core/include/devui/devui_fw.h",
    "core/include/devui/devui_version.h",
];
/// The headers of the `devui-file` crate's `src/sys.rs` (1.14.0): `devui_file.h` and the version.
#[allow(dead_code)] // each includer uses a part
pub const FILE_MARK_HEADERS: [&str; 2] =
    ["ports/esp-idf/devui_file/include/devui_file.h", "core/include/devui/devui_version.h"];
/// The headers of the `devui-pc` crate's `src/sys.rs` (the SDK on Linux and Windows): its own `devui.h`, `devui_file.h`
/// and the version.
#[allow(dead_code)] // each includer uses a part
pub const PC_MARK_HEADERS: [&str; 3] = [
    "ports/pc/include/devui.h",
    "ports/esp-idf/devui_file/include/devui_file.h",
    "core/include/devui/devui_version.h",
];
/// The headers of the module `thing` of both crates (`devui/src/thing/sys.rs`, contrato-2.md). They are of the core, and
/// their mark has no version: DEVUI_THING_ABI is theirs.
#[allow(dead_code)] // each includer uses a part
pub const THING_MARK_HEADERS: [&str; 3] = [
    "core/include/devui/devui_thing.h",
    "core/include/devui/devui_schema.h",
    "core/include/devui/devui_contract.h",
];
/// The line of that file that carries the mark: this, and the fingerprint.
#[allow(dead_code)] // each includer uses a part
pub const THING_MARK_PREFIX: &str = "// devui-thing-mark: ";
/// The header of the SDK's version, in every other list of headers.
pub const VERSION_HEADER: &str = "core/include/devui/devui_version.h";

/// The line of the generated file that carries the mark.
pub const MARK_PREFIX: &str = "// devui-binding-mark: ";

/// SHA-256 (FIPS 180-4) of `data`, as lowercase hex.
#[allow(dead_code)] // each includer uses a part
pub fn sha256_hex(data: &[u8]) -> String {
    const K: [u32; 64] = [
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
        0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
        0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8,
        0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
        0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
        0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2,
    ];
    let mut h: [u32; 8] =
        [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19];
    let mut msg = data.to_vec();
    let bits = (data.len() as u64).wrapping_mul(8);
    msg.push(0x80);
    while msg.len() % 64 != 56 {
        msg.push(0);
    }
    msg.extend_from_slice(&bits.to_be_bytes());
    for block in msg.chunks(64) {
        let mut w = [0u32; 64];
        for i in 0..16 {
            w[i] = u32::from_be_bytes([block[4 * i], block[4 * i + 1], block[4 * i + 2], block[4 * i + 3]]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16].wrapping_add(s0).wrapping_add(w[i - 7]).wrapping_add(s1);
        }
        let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut hh] = h;
        for i in 0..64 {
            let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
            let ch = (e & f) ^ (!e & g);
            let t1 = hh.wrapping_add(s1).wrapping_add(ch).wrapping_add(K[i]).wrapping_add(w[i]);
            let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let t2 = s0.wrapping_add(maj);
            hh = g;
            g = f;
            f = e;
            e = d.wrapping_add(t1);
            d = c;
            c = b;
            b = a;
            a = t1.wrapping_add(t2);
        }
        for (x, y) in h.iter_mut().zip([a, b, c, d, e, f, g, hh]) {
            *x = x.wrapping_add(y);
        }
    }
    h.iter().map(|x| format!("{x:08x}")).collect()
}

/// The fingerprint of the headers: the SHA-256 of each one's name, a NUL, its bytes without CR (a checkout with CRLF
/// hashes as the repository's LF) and a NUL, in the order of `MARK_HEADERS`. `read` gives a header's bytes by its path.
#[allow(dead_code)] // each includer uses a part
pub fn headers_fingerprint(read: &dyn Fn(&str) -> Result<Vec<u8>, String>) -> Result<String, String> {
    headers_fingerprint_of(&MARK_HEADERS, read)
}

/// [`headers_fingerprint`] of another list of headers (the `devui-ota` crate's, [`OTA_MARK_HEADERS`]).
#[allow(dead_code)] // each includer uses a part
pub fn headers_fingerprint_of(
    headers: &[&str],
    read: &dyn Fn(&str) -> Result<Vec<u8>, String>,
) -> Result<String, String> {
    let mut all = Vec::new();
    for &name in headers {
        all.extend_from_slice(name.as_bytes());
        all.push(0);
        all.extend(read(name)?.into_iter().filter(|&b| b != b'\r'));
        all.push(0);
    }
    Ok(sha256_hex(&all))
}

/// The SDK version of `devui_version.h` ("MAJOR.MINOR.PATCH"), read from its three defines.
#[allow(dead_code)] // each includer uses a part
pub fn sdk_version(devui_version_h: &str) -> Result<String, String> {
    let mut parts = Vec::new();
    for p in ["MAJOR", "MINOR", "PATCH"] {
        let key = format!("#define DEVUI_VERSION_{p} ");
        let line = devui_version_h
            .lines()
            .find(|l| l.starts_with(&key))
            .ok_or_else(|| format!("devui_version.h: no {}", key.trim()))?;
        let n: u32 = line[key.len()..].trim().parse().map_err(|_| format!("devui_version.h: {line:?}"))?;
        parts.push(n.to_string());
    }
    Ok(parts.join("."))
}

/// The mark line: `// devui-binding-mark: sdk=<version> headers=<fingerprint>`.
#[allow(dead_code)] // each includer uses a part
pub fn mark_line(version: &str, fingerprint: &str) -> String {
    format!("{MARK_PREFIX}sdk={version} headers={fingerprint}")
}

/// The (version, fingerprint) of the mark line of a generated file; an error when it has none or a broken one.
#[allow(dead_code)] // each includer uses a part
pub fn parse_mark(generated: &str) -> Result<(String, String), String> {
    let line = generated
        .lines()
        .find_map(|l| l.strip_prefix(MARK_PREFIX))
        .ok_or_else(|| format!("no line starting with {MARK_PREFIX:?}"))?;
    let mut version = None;
    let mut fingerprint = None;
    for field in line.split_whitespace() {
        if let Some(v) = field.strip_prefix("sdk=") {
            version = Some(v.to_string());
        } else if let Some(v) = field.strip_prefix("headers=") {
            fingerprint = Some(v.to_string());
        }
    }
    match (version, fingerprint) {
        (Some(v), Some(f)) if !v.is_empty() && f.len() == 64 => Ok((v, f)),
        _ => Err(format!("a broken mark: {line:?}")),
    }
}

/// The check of the build: the mark of `generated` against the headers as they are now. `Err` says what differs.
#[allow(dead_code)] // each includer uses a part
pub fn check_mark(generated: &str, read: &dyn Fn(&str) -> Result<Vec<u8>, String>) -> Result<(String, String), String> {
    check_mark_of(&MARK_HEADERS, generated, read)
}

/// [`check_mark`] against another list of headers (the `devui-ota` crate's, [`OTA_MARK_HEADERS`]).
#[allow(dead_code)] // each includer uses a part
pub fn check_mark_of(
    headers: &[&str],
    generated: &str,
    read: &dyn Fn(&str) -> Result<Vec<u8>, String>,
) -> Result<(String, String), String> {
    let (version, fingerprint) = parse_mark(generated)?;
    let now = headers_fingerprint_of(headers, read)?;
    let version_h = String::from_utf8(read(VERSION_HEADER)?).map_err(|e| e.to_string())?;
    let now_version = sdk_version(&version_h)?;
    if fingerprint != now || version != now_version {
        return Err(format!(
            "the binding was generated from other headers: its mark says sdk={version} headers={fingerprint}, the \
             headers now are sdk={now_version} headers={now}"
        ));
    }
    Ok((version, fingerprint))
}

/// [`check_mark`] of the module `thing`, whose mark is of the headers only.
#[allow(dead_code)] // each includer uses a part
pub fn check_thing_mark(generated: &str, read: &dyn Fn(&str) -> Result<Vec<u8>, String>) -> Result<(), String> {
    let mark = generated.lines().find_map(|l| l.strip_prefix(THING_MARK_PREFIX));
    let now = headers_fingerprint_of(&THING_MARK_HEADERS, read)?;
    if mark == Some(now.as_str()) {
        return Ok(());
    }
    Err(format!("it was generated from other headers: its mark says {mark:?}, and the headers now are {now}"))
}

/// The trust profile of the C in the firmware (the Kconfig's DEVUI_TRUST), from the cfgs that `esp-idf-sys` hands the
/// build scripts, separated by `:`. It is what `DEVUI_CONFIG_DEFAULT()` of `devui.h` chooses its endpoint by.
#[allow(dead_code)] // each includer uses a part
pub fn trust_profile(cfgs: &str) -> Option<&'static str> {
    [("esp_idf_devui_trust_release", "release"), ("esp_idf_devui_trust_dev", "dev"), ("esp_idf_devui_endpoint_test", "test")]
        .into_iter()
        .find(|(cfg, _)| cfgs.split(':').any(|c| c == *cfg))
        .map(|(_, profile)| profile)
}

//! Host tests of `devui-file/src/model.rs` (1.14.0): the values against the text of `devui_file.h`, and what a result
//! of the C becomes.

use crate::file_model::{self as m, Error};

fn header() -> String {
    std::fs::read_to_string(crate::sdk_root().join("ports/esp-idf/devui_file/include/devui_file.h")).unwrap()
}

/// The value of `<name> = <n>` in the enum of devui_file.h.
fn enum_value(name: &str) -> i32 {
    let h = header();
    let line = h
        .lines()
        .find(|l| l.trim_start().starts_with(&format!("{name} =")))
        .unwrap_or_else(|| panic!("{name} is not in devui_file.h"));
    let v = line.split('=').nth(1).unwrap().trim();
    v.split(|c: char| !c.is_ascii_digit()).next().unwrap().parse().unwrap_or_else(|_| panic!("{name}: {v:?}"))
}

#[test]
fn the_errors_are_the_headers() {
    assert_eq!(m::OK, enum_value("DEVUI_FILE_OK"));
    let all = [
        ("DEVUI_FILE_ERR_ARG", Error::Arg),
        ("DEVUI_FILE_ERR_TOO_LARGE", Error::TooLarge),
        ("DEVUI_FILE_ERR_BUSY", Error::Busy),
        ("DEVUI_FILE_ERR_NO_MEM", Error::NoMem),
        ("DEVUI_FILE_ERR_READ", Error::Read),
        ("DEVUI_FILE_ERR_CANCELLED", Error::Cancelled),
        ("DEVUI_FILE_ERR_OFFLINE", Error::Offline),
        ("DEVUI_FILE_ERR_NETWORK", Error::Network { http_status: 403 }),
        ("DEVUI_FILE_ERR_FORBIDDEN", Error::Forbidden),
        ("DEVUI_FILE_ERR_QUOTA", Error::Quota),
        ("DEVUI_FILE_ERR_LIMIT", Error::Limit { retry_after_ms: 9000 }),
        ("DEVUI_FILE_ERR_REFUSED", Error::Refused { cloud: 1 }),
        ("DEVUI_FILE_ERR_PROTOCOL", Error::Protocol),
    ];
    for (name, want) in all {
        assert_eq!(Error::from_raw(enum_value(name), 1, 9000, 403), want, "{name}");
    }
    // the header has no value the model does not name, and a later SDK's is kept as it came
    let named = header().lines().filter(|l| l.trim_start().starts_with("DEVUI_FILE_ERR_") && l.contains('=')).count();
    assert_eq!(named, all.len());
    assert_eq!(Error::from_raw(14, 0, 0, 0), Error::Other(14));
    assert_eq!(Error::from_raw(-1, 0, 0, 0), Error::Other(-1));
}

#[test]
fn the_limits_are_the_headers() {
    let h = header();
    assert!(h.contains("#define DEVUI_FILE_MAX_SIZE (100u * 1024u * 1024u)"));
    assert_eq!(m::MAX_SIZE, 100 * 1024 * 1024);
    assert!(h.contains("#define DEVUI_FILE_NAME_MAX 255u"));
    assert_eq!(m::NAME_MAX, 255);
}

#[test]
fn what_resumes_and_what_does_not() {
    for e in [Error::Offline, Error::Network { http_status: 0 }, Error::Cancelled, Error::Read, Error::Busy, Error::Limit { retry_after_ms: 1 }] {
        assert!(e.resumable(), "{e:?}");
    }
    for e in [Error::Arg, Error::TooLarge, Error::Forbidden, Error::Quota, Error::Refused { cloud: 1 }, Error::Protocol, Error::VersionMismatch] {
        assert!(!e.resumable(), "{e:?}");
    }
}

#[test]
fn the_text_of_a_c_buffer_ends_at_its_nul() {
    assert_eq!(m::text_of(b"0123456789abcdef01234567\0"), "0123456789abcdef01234567");
    assert_eq!(m::text_of(b"2027-01-05T10:00:05Z\0lixo"), "2027-01-05T10:00:05Z");
    assert_eq!(m::text_of(b"sem nul"), "sem nul");
    assert_eq!(m::text_of(b"\0"), "");
    assert_eq!(m::text_of(&[0xFF, 0xFE, 0]), "");
}

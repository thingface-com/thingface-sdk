//! What the generated code takes from the crate `devui`, with the real module `thing` and nothing of the SDK behind it.
#![cfg_attr(not(test), no_std)]
extern crate self as devui;

#[path = "../../devui/src/thing/mod.rs"]
pub mod thing;

pub mod sys {
    #[repr(C)]
    pub struct devui_config_t {
        pub key: u32,
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    InvalidState,
    Code(i32),
}
pub type Result<T> = core::result::Result<T, Error>;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Role {
    Owner,
    Operator,
    Reader,
    Other(u8),
}

impl Role {
    fn from_raw(r: u8) -> Role {
        match r {
            1 => Role::Owner,
            2 => Role::Operator,
            3 => Role::Reader,
            o => Role::Other(o),
        }
    }
}

pub struct Config {
    pub key: u32,
}

impl From<u32> for Config {
    fn from(key: u32) -> Config {
        Config { key }
    }
}

pub(crate) fn with_config(cfg: &Config, start: impl FnOnce(&sys::devui_config_t) -> i32) -> Result<()> {
    match start(&sys::devui_config_t { key: cfg.key }) {
        0 => Ok(()),
        e => Err(Error::Code(e)),
    }
}

schema!(pub casa);
schema!(pub tipos);
schema!(pub listas);
schema!(pub so_estado);
schema!(pub so_set);
schema!(pub so_actions);

#[cfg(test)]
mod tests;

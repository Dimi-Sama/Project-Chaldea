//! The unit tests of what is said of the chapters, without the rest of the runtime:
//! `rustc --edition 2024 --test tests/local_chapter.rs -o <somewhere>/local_chapter && <somewhere>/local_chapter`
#![allow(dead_code)]
/// As in the runtime's lib.rs.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Status {
    Ok,
    Invalid,
    Unavailable,
    DriverError,
    IoError,
}
impl Status {
    pub fn check(raw: u32) -> Result<(), Self> {
        if raw == 0 { Ok(()) } else { Err(Self::IoError) }
    }
}
impl From<Result<(), Status>> for Status {
    fn from(r: Result<(), Status>) -> Self {
        r.err().unwrap_or(Self::Ok)
    }
}
#[path = "../src/runtime-rs/src/blob.rs"]
pub mod blob;
#[path = "../src/runtime-rs/src/local_chapter.rs"]
mod local_chapter;
#[path = "../src/runtime-rs/src/local_quest.rs"]
mod local_quest;

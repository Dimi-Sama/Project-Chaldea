//! The Master EXP the original client earned (contract: `src/runtime/local_play.h`).
use crate::{
    Status,
    blob::{Blobs, Result, get32, seal, unseal},
};
use std::ffi::CStr;

pub const KEY: &CStr = c"play.local";
const BLOB_BYTES: usize = 16;
const MAGIC: &[u8; 4] = b"FPLY";

/// `fgo_play_outcome`.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Outcome {
    Stored = 0,
    Unchanged = 1,
    /// Lower than the stored value, which stays.
    Kept = 2,
}

pub fn encode(master_exp: u32) -> Vec<u8> {
    seal(MAGIC, &master_exp.to_le_bytes())
}
pub fn decode(blob: &[u8]) -> Result<u32> {
    unseal(blob, MAGIC).filter(|b| b.len() == 4).map(|b| get32(b, 0)).ok_or(Status::Invalid)
}
/// Never written = nothing earned yet.
pub fn load(store: &dyn Blobs) -> Result<u32> {
    match store.read(KEY, BLOB_BYTES + 1) {
        Ok(blob) => decode(&blob),
        Err(Status::Unavailable) => Ok(0),
        Err(e) => Err(e),
    }
}
pub fn put_master_exp(store: &dyn Blobs, master_exp: u32) -> Result<Outcome> {
    match master_exp.cmp(&load(store)?) {
        std::cmp::Ordering::Equal => Ok(Outcome::Unchanged),
        std::cmp::Ordering::Less => Ok(Outcome::Kept),
        std::cmp::Ordering::Greater => store.write(KEY, &encode(master_exp)).map(|()| Outcome::Stored),
    }
}

/// `fgo_local_play` is one u32, so the functions take that.
mod ffi {
    use super::*;
    use crate::blob::{ArcadeStorage, give};
    use std::slice;

    /// # Safety
    /// `p` is null or readable, `out` null or writable for `capacity` bytes, `bytes` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_play_encode(p: *const u32, out: *mut u8, capacity: u64, bytes: *mut u64) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match p.as_ref() {
                Some(&exp) if !out.is_null() && !bytes.is_null() => give(&encode(exp), out, capacity, bytes).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `blob` is null or readable for `bytes`, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_play_decode(blob: *const u8, bytes: u64, out: *mut u32) -> Status {
        if blob.is_null() || out.is_null() || bytes != BLOB_BYTES as u64 {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        unsafe { decode(slice::from_raw_parts(blob, BLOB_BYTES)).map(|exp| out.write(exp)).into() }
    }
    /// # Safety
    /// `s` is null or a valid storage, `out` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_play_load(s: *const ArcadeStorage, out: *mut u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match s.as_ref() {
                Some(s) if !out.is_null() => load(s).map(|exp| out.write(exp)).into(),
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// `s` is null or a valid storage, `outcome` is null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_local_play_put_master_exp(s: *const ArcadeStorage, master_exp: u32, outcome: *mut Outcome) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match s.as_ref() {
                Some(s) if s.read.is_some() && s.write.is_some() && !outcome.is_null() => put_master_exp(s, master_exp).map(|o| outcome.write(o)).into(),
                _ => Status::Invalid,
            }
        }
    }
}

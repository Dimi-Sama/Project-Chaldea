//! Structures shared with C name their padding (`zero...`): it stays zero as in the C versions, so callers may compare whole structures.
//!
//! Named blobs (`fgo_arcade_storage`, `src/runtime/arcade_service.h`) and what every record format here shares.
use crate::Status;
use std::ffi::{CStr, c_char, c_void};

pub type Result<T> = std::result::Result<T, Status>;

/// `FGO_ARCADE_KEY_BYTES`, with the NUL.
pub const KEY_BYTES: usize = 64;

/// A store of named records. A missing record is `Status::Unavailable`, one larger than `capacity` is `Status::Invalid`.
pub trait Blobs {
    fn read(&self, key: &CStr, capacity: usize) -> Result<Vec<u8>>;
    fn write(&self, key: &CStr, data: &[u8]) -> Result<()>;
}

/// `fgo_arcade_storage`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct ArcadeStorage {
    pub user: *mut c_void,
    pub read: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *mut c_void, u64, *mut u64) -> u32>,
    pub write: Option<unsafe extern "C" fn(*mut c_void, *const c_char, *const c_void, u64) -> u32>,
}
impl Blobs for ArcadeStorage {
    fn read(&self, key: &CStr, capacity: usize) -> Result<Vec<u8>> {
        let read = self.read.ok_or(Status::Invalid)?;
        let (mut data, mut bytes) = (vec![0; capacity], 0);
        // SAFETY: a storage given to this library has working callbacks (arcade_service.h); the buffer holds `capacity`.
        Status::check(unsafe { read(self.user, key.as_ptr(), data.as_mut_ptr().cast(), capacity as u64, &mut bytes) })?;
        if bytes > capacity as u64 {
            return Err(Status::Invalid);
        }
        data.truncate(bytes as usize);
        Ok(data)
    }
    fn write(&self, key: &CStr, data: &[u8]) -> Result<()> {
        let write = self.write.ok_or(Status::Invalid)?;
        // SAFETY: as above.
        Status::check(unsafe { write(self.user, key.as_ptr(), data.as_ptr().cast(), data.len() as u64) })
    }
}

pub fn get16(b: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([b[at], b[at + 1]])
}
pub fn get32(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}
pub fn get64(b: &[u8], at: usize) -> u64 {
    u64::from_le_bytes(b[at..at + 8].try_into().unwrap())
}

/// The checksum that ends every small record.
pub fn fnv1a(b: &[u8]) -> u32 {
    b.iter().fold(2166136261, |h, &c| (h ^ u32::from(c)).wrapping_mul(16777619))
}
/// The body of a record "<magic> <version 1> body <fnv1a>", if all of that is right.
pub fn unseal<'a>(b: &'a [u8], magic: &[u8; 4]) -> Option<&'a [u8]> {
    let end = b.len().checked_sub(4).filter(|&n| n >= 8)?;
    (b[..4] == *magic && get32(b, 4) == 1 && get32(b, end) == fnv1a(&b[..end])).then(|| &b[8..end])
}
pub fn seal(magic: &[u8; 4], body: &[u8]) -> Vec<u8> {
    let mut b = [magic, &1u32.to_le_bytes()[..], body].concat();
    b.extend(fnv1a(&b).to_le_bytes());
    b
}

/// The text before the NUL in the first `capacity` bytes at `text`; None when null or not ended there.
///
/// # Safety
/// `text` is null or readable up to its NUL or `capacity` bytes, for `'a`.
pub unsafe fn bounded<'a>(text: *const c_char, capacity: usize) -> Option<&'a CStr> {
    if text.is_null() {
        return None;
    }
    // SAFETY: bytes are read one by one, never past the NUL or the capacity.
    unsafe {
        let n = (0..capacity).find(|&i| *text.add(i) == 0)?;
        CStr::from_bytes_with_nul(std::slice::from_raw_parts(text.cast(), n + 1)).ok()
    }
}
/// Writes `text` and a NUL at `out`; its length, or 0 when it does not fit.
///
/// # Safety
/// `out` is writable for `capacity` bytes.
pub unsafe fn give_text(text: &str, out: *mut c_char, capacity: u32) -> u32 {
    if text.len() >= capacity as usize {
        return 0;
    }
    // SAFETY: the caller's promise and the check above.
    unsafe {
        std::ptr::copy_nonoverlapping(text.as_ptr(), out.cast(), text.len());
        out.add(text.len()).write(0);
    }
    text.len() as u32
}
/// Puts `text` and a NUL into `out`, as much of it as fits (snprintf).
pub fn put_text(out: &mut [u8], text: &[u8]) {
    if let Some(room) = out.len().checked_sub(1) {
        let n = text.len().min(room);
        out[..n].copy_from_slice(&text[..n]);
        out[n] = 0;
    }
}
/// Writes `data` at `out` when it fits, and its size.
///
/// # Safety
/// `out` is writable for `capacity` bytes, `bytes` for one number.
pub unsafe fn give(data: &[u8], out: *mut u8, capacity: u64, bytes: *mut u64) -> Result<()> {
    if capacity < data.len() as u64 {
        return Err(Status::Invalid);
    }
    // SAFETY: the caller's promise and the check above.
    unsafe {
        std::ptr::copy_nonoverlapping(data.as_ptr(), out, data.len());
        bytes.write(data.len() as u64);
    }
    Ok(())
}

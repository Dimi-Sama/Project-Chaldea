//! FSR 4 for Linux: its shaders and networks, taken out of AMD's own Windows DLL on the player's computer.
//!
//! AMD has no Linux version. The package has a module that runs the same shaders (`modules/fsr4`) but not the shaders
//! themselves; this makes the one data file it reads. The DLL is only read, never run. `fsr4.parts` says where each piece is
//! in the one known DLL (`scripts/make_fsr4_parts.py`), and the finished file has one known SHA-256.
use super::net::{bad, hash};
use flate2::read::ZlibDecoder;
use std::{
    fs,
    io::{self, Read, Write},
    path::Path,
};

/// `z` a zlib stream or `r` as it is, its offset and its size in the DLL. In the data file each starts at a multiple of 16.
pub const PARTS: &str = include_str!("fsr4.parts");
pub const NAME: &str = "fsr-4.1.2.bin";
pub const SIZE: u64 = 68_950_288;
pub const SHA256: &str = "8745f64694f71595ec061c9d08c4ad541b899e7fe9bf6690573e30f1fd0af536";

pub fn unpack(dll: &[u8], parts: &str, limit: u64) -> io::Result<Vec<u8>> {
    let mut out = Vec::with_capacity(limit as usize);
    for line in parts.lines() {
        let mut words = line.split(' ');
        let (kind, mut number) = (words.next(), || words.next().and_then(|w| w.parse::<usize>().ok()));
        let piece = number().zip(number()).and_then(|(at, size)| dll.get(at..at.checked_add(size)?)).ok_or_else(|| bad("AMD's file is shorter than it should be"))?;
        out.resize(out.len().next_multiple_of(16), 0);
        match kind {
            Some("z") => _ = ZlibDecoder::new(piece).take((limit + 1).saturating_sub(out.len() as u64)).read_to_end(&mut out)?,
            _ => out.extend_from_slice(piece),
        }
        if out.len() as u64 > limit {
            return Err(bad("AMD's file does not hold what it should"));
        }
    }
    Ok(out)
}
/// `file` from the DLL, whole and right or not at all.
pub fn make(dll: &Path, file: &Path) -> io::Result<()> {
    let data = unpack(&fs::read(dll)?, PARTS, SIZE)?;
    if data.len() as u64 != SIZE || hash(&data[..])? != SHA256 {
        return Err(bad("the FSR 4 data made from AMD's file is not what it should be; it was not kept"));
    }
    let part = file.with_extension("part");
    let mut new = fs::File::create(&part)?;
    new.write_all(&data)?;
    new.sync_all()?;
    drop(new);
    fs::rename(&part, file)
}

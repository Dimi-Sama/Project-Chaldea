//! `src/core/portable.h`: the log and plain pictures.
use super::Answer;
use crate::host;
use std::{
    fs::File,
    io::{self, BufWriter, Write},
};
const IO_ERROR: u32 = 4;

/// The colours only, without the alpha.
pub fn write_ppm(path: &[u8], width: u32, height: u32, rgba: &[u8]) -> Answer {
    let write = || -> io::Result<()> {
        let path = host::os(path).map_err(|_| io::ErrorKind::InvalidInput)?;
        let mut file = BufWriter::new(File::create(path)?);
        write!(file, "P6\n{width} {height}\n255\n")?;
        for pixel in rgba.as_chunks::<4>().0 {
            file.write_all(&pixel[..3])?;
        }
        file.flush()
    };
    write().map_err(|_| IO_ERROR)
}

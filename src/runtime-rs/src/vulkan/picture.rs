//! Pictures of a presented frame, for the tests: which presents, and the file.
use std::{fs, io, path::Path};

/// `12,340,…`: the presents to write, up to the first thing that is no number.
pub fn presents(list: &str) -> Vec<u64> {
    let mut found = Vec::new();
    for part in list.split(',') {
        let part = part.trim_start();
        let digits = part.len() - part.trim_start_matches(|c: char| c.is_ascii_digit()).len();
        let Ok(n) = part[..digits].parse() else { break };
        found.push(n);
        if digits < part.len() {
            break;
        }
    }
    found
}
/// A 24-bit BMP of RGBA pixels (BGRA with `bgr`). `bottom_up`: the first row is the lowest one.
pub fn write(path: &Path, [w, h]: [u32; 2], pixels: &[u8], bgr: bool, bottom_up: bool) -> io::Result<()> {
    let row = (w as usize * 3 + 3) & !3;
    let size = 54 + row * h as usize;
    let mut out = Vec::with_capacity(size);
    let height = if bottom_up { h as i32 } else { -(h as i32) };
    out.extend(b"BM");
    for n in [size as u32, 0, 54, 40, w, height as u32, 1 | 24 << 16, 0, 0, 0, 0, 0, 0] {
        out.extend(n.to_le_bytes());
    }
    for line in pixels.chunks_exact(w as usize * 4).take(h as usize) {
        for &[a, b, c, _] in line.as_chunks::<4>().0 {
            out.extend(if bgr { [a, b, c] } else { [c, b, a] });
        }
        out.resize(out.len() + row - w as usize * 3, 0);
    }
    fs::write(path, out)
}

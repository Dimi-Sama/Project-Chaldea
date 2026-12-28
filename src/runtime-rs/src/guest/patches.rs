//! What is changed in this process's mapped copy of the game's image, once, before any of the game's code runs (contract:
//! `src/guest/boot/executor/guest_patches.h`). Each change is made only where the image holds exactly the bytes that are
//! expected; the game's file is never written.
use crate::language_pack::{self, ApplyStats, Text};
use std::{
    ffi::{CStr, CString, c_char},
    fmt::Arguments,
};

/// Arcade labels, and what a PC game shows instead: never longer, the rest is spaces, so that a length that the code took from
/// the label still finds characters. "FREE PLAY" is the credit line of the session's GP display (0x7cff30) and of the attract
/// (0xa64460), its only users.
const LABELS: [(usize, &[u8], &[u8]); 1] = [(0x139_8090, b"FREE PLAY\0", b"")];
/// The game knows its display size only through its table of display modes: 18 entries {display w, h, aspect class, x and y
/// offset, content w, h}, the largest 2560x1440. The 2D layout reads that table by index, so a larger picture keeps the index
/// of a real 16:9 mode: the last entry is given the new size, and the game then derives every other size from it.
const LAST_MODE: usize = 0x131_5ee0 + 17 * 0x1c;
const MODE_1440: [u32; 7] = [2560, 1440, 3, 0, 0, 2560, 1440];
const MODE_2160: [u32; 7] = [3840, 2160, 3, 0, 0, 3840, 2160];

/// `fgo_patches_host`
#[repr(C)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    open: unsafe extern "C" fn(u64, u64, *mut u32) -> u32,
    close: unsafe extern "C" fn(u64, u64, u32),
    image: *mut u8,
    image_bytes: u64,
}
macro_rules! say { ($host:expr, $($text:tt)*) => { $host.log(format_args!($($text)*)) } }
// SAFETY (all of them): the caller of the exported functions promises that the host's functions can be called and that the image
// is this many readable bytes, which nobody else uses meanwhile; a piece is written only while it is open.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn image(&self) -> &[u8] {
        unsafe { std::slice::from_raw_parts(self.image, self.image_bytes as usize) }
    }
    /// Does it with the image while these bytes of it can be written. None: they cannot.
    fn change<T>(&self, at: usize, bytes: usize, act: impl FnOnce(&mut [u8]) -> T) -> Option<T> {
        let (place, bytes, mut before) = (self.image as u64 + at as u64, bytes as u64, 0);
        if unsafe { (self.open)(place, bytes, &mut before) } == 0 {
            return None;
        }
        let result = act(unsafe { std::slice::from_raw_parts_mut(self.image, self.image_bytes as usize) });
        unsafe { (self.close)(place, bytes, before) };
        Some(result)
    }
    fn holds(&self, at: usize, expected: &[u8]) -> bool {
        self.image().get(at..).is_some_and(|there| there.starts_with(expected))
    }

    fn language(&self, pack: &str, range: Option<&str>) {
        let path = format!("{pack}/executable-text.json");
        let Ok(json) = std::fs::read(&path) else {
            say!(self, "portable.language executable text: \"{path}\" not found: the image keeps its own text (rom/ files of the pack are still served)");
            return;
        };
        let Some(mut entries) = language_pack::parse(&json) else {
            say!(self, "portable.language executable text: \"{path}\" is not a valid string list: the image keeps its own text");
            return;
        };
        if let Some((lo, hi)) = range.and_then(bounds) {
            entries = entries.into_iter().take(hi as usize).skip(lo as usize).collect();
            say!(self, "portable.language DIAGNOSTIC executable text limited to entries {lo}..{hi} ({} entries)", entries.len());
        }
        let texts = || entries.iter().map(Text::from);
        let span = language_pack::span(texts(), self.image());
        let done = span.and_then(|(from, to)| self.change(from, to - from, |image| language_pack::apply(texts(), image)));
        let ApplyStats { applied, unchanged, mismatched, too_long, outside, other_file } = done.unwrap_or_default();
        say!(
            self,
            "portable.language executable text: {} entries: {applied} applied, {unchanged} unchanged, {mismatched} not matching this build, {too_long} longer than the original, {outside} outside the image, {other_file} for other files",
            entries.len()
        );
    }
    fn wording(&self) {
        let applied = LABELS.iter().filter(|(at, label, instead)| {
            let write = |image: &mut [u8]| {
                let there = &mut image[*at..*at + label.len() - 1];
                there.fill(b' ');
                there[..instead.len()].copy_from_slice(instead);
            };
            self.holds(*at, label) && self.change(*at, label.len(), write).is_some()
        });
        let applied = applied.count();
        say!(self, "portable.pc_wording: {applied} arcade label(s) replaced, {} left as they are (not this build's text)", LABELS.len() - applied);
    }
    fn display(&self) {
        let bytes = |mode: [u32; 7]| mode.map(u32::to_le_bytes).concat();
        let (old, new) = (bytes(MODE_1440), bytes(MODE_2160));
        if !self.holds(LAST_MODE, &old) {
            say!(self, "portable.display_mode: table entry 17 is not this build's 2560x1440 entry: 3840x2160 not applied");
        } else if self.change(LAST_MODE, new.len(), |image| image[LAST_MODE..][..new.len()].copy_from_slice(&new)).is_none() {
            say!(self, "portable.display_mode: table entry 17 not writable: 3840x2160 not applied");
        } else {
            say!(self, "portable.display_mode: mode 17 (-wqhd) sized 3840x2160 (display and content, 16:9 class 3) in the mapped image");
        }
    }
}
/// "lo-hi", whatever follows; None if there is nothing between them.
fn bounds(range: &str) -> Option<(u32, u32)> {
    let number = |text: &str| text[..text.find(|c: char| !c.is_ascii_digit()).unwrap_or(text.len())].parse::<u32>().ok();
    let (lo, hi) = range.split_once('-')?;
    let bounds = (lo.parse().ok()?, number(hi)?);
    (bounds.0 < bounds.1).then_some(bounds)
}

mod ffi {
    use super::*;

    /// # Safety
    /// Every function here: the host is null or keeps the header's promises; the texts are null or end with a NUL.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_patches_language(host: *const Host, pack: *const c_char, range: *const c_char) {
        // SAFETY: the caller's promise.
        let text = |p: *const c_char| (!p.is_null()).then(|| unsafe { CStr::from_ptr(p) }.to_string_lossy());
        if let (Some(host), Some(pack)) = (unsafe { host.as_ref() }, text(pack).filter(|pack| !pack.is_empty())) {
            host.language(&pack, text(range).as_deref());
        }
    }
    /// # Safety
    /// See `fgo_patches_language`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_patches_wording(host: *const Host) {
        // SAFETY: the caller's promise.
        if let Some(host) = unsafe { host.as_ref() } {
            host.wording();
        }
    }
    /// # Safety
    /// See `fgo_patches_language`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_patches_display(host: *const Host, width: u32, height: u32) {
        // SAFETY: the caller's promise.
        if let Some(host) = unsafe { host.as_ref() }.filter(|_| (width, height) == (3840, 2160)) {
            host.display();
        }
    }
}

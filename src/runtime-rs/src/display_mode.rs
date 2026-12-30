//! The game's render modes by name, and the desktop's size (contract: `src/runtime/display_mode.h`).
use crate::Status;
use std::ffi::{CStr, c_char};

/// `fgo_render_mode`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct RenderMode {
    pub(crate) name: *const c_char,
    pub(crate) width: u32,
    pub(crate) height: u32,
}
/// The original's 16:9 modes and its two 16:10-class ones; `uhd` is its wqhd entry with other sizes, which the runner
/// replaces in the mapped copy of the image. There is no 1280x800.
const MODES: [(&CStr, u32, u32); 7] = [
    (c"hdtv720", 1280, 720),
    (c"hdtv1080", 1920, 1080),
    (c"wqhd", 2560, 1440),
    (c"wxga3", 1600, 900),
    (c"uhd", 3840, 2160),
    (c"wxga", 1280, 768),
    (c"wuxga", 1920, 1200),
];

/// "auto": 1080p, or 720p on a display that is smaller in either direction (0 = not known).
fn select(request: &CStr, width: u32, height: u32) -> Option<RenderMode> {
    let request = match request.to_bytes() {
        b"" | b"auto" if width != 0 && height != 0 && (width < 1920 || height < 1080) => c"hdtv720",
        b"" | b"auto" => c"hdtv1080",
        _ => request,
    };
    MODES.iter().find(|m| m.0 == request).map(|&(name, width, height)| RenderMode { name: name.as_ptr(), width, height })
}
/// A size in mode coordinates and its density to pixels; None for sizes no display has.
#[cfg_attr(not(feature = "sdl3"), allow(dead_code))]
pub(crate) fn pixels(width: i32, height: i32, density: f64) -> Option<(u32, u32)> {
    let side = |n: i32| {
        let size = f64::from(n) * density;
        (n > 0 && density > 0.0 && (0.5..=f64::from(u32::MAX) - 0.5).contains(&size)).then_some((size + 0.5) as u32)
    };
    Some((side(width)?, side(height)?))
}
/// The primary display in physical pixels, on the main thread; changes no display mode.
fn desktop() -> Option<(u32, u32)> {
    #[cfg(feature = "sdl3")]
    // SAFETY: plain calls; the mode is SDL's until the subsystem ends.
    unsafe {
        use crate::sdl3::*;
        SDL_SetHint(NO_SIGNAL_HANDLERS.as_ptr(), c"1".as_ptr());
        if !SDL_InitSubSystem(INIT_VIDEO) {
            return None;
        }
        let found = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay()).as_ref().and_then(|m| pixels(m.w, m.h, m.pixel_density.into()));
        SDL_QuitSubSystem(INIT_VIDEO);
        found
    }
    #[cfg(fgo_ps5)]
    return Some((3840, 2160));
    #[cfg(not(any(feature = "sdl3", fgo_ps5)))]
    None
}

pub(crate) mod ffi {
    use super::*;

    /// # Safety
    /// `request` is null or a C string, `out` null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_render_mode_select(request: *const c_char, width: u32, height: u32, out: *mut RenderMode) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            match select(if request.is_null() { c"" } else { CStr::from_ptr(request) }, width, height) {
                Some(mode) if !out.is_null() => {
                    out.write(mode);
                    Status::Ok
                }
                _ => Status::Invalid,
            }
        }
    }
    /// # Safety
    /// Both are null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_display_pixels(width: *mut u32, height: *mut u32) -> Status {
        if width.is_null() || height.is_null() {
            return Status::Invalid;
        }
        let found = desktop();
        // SAFETY: the caller's promise.
        unsafe { (*width, *height) = found.unwrap_or_default() };
        if found.is_some() { Status::Ok } else { Status::Unavailable }
    }
}

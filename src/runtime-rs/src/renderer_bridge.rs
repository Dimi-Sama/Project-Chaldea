//! What the game's renderer is told about its surface, and its state after a reset (contract:
//! `src/guest/boot/renderer_bridge.h`). The game's own OpenGL calls are not imitated here.
use crate::{Status, blob::Result};

pub const STATE_BYTES: usize = 0x7ac;

/// `fgo_boot_renderer_surface`
#[repr(C)]
pub struct Surface {
    version: u32,
    width: u32,
    height: u32,
    filter_minmax_supported: u32,
    measured_surface: u32,
    owned_device: u32,
    guest_window_callbacks: u32,
}
/// `fgo_boot_renderer_reset_result`
#[repr(C)]
pub struct Reset {
    version: u32,
    guest_state_bytes_reset: u32,
    owned_frame_begun: u32,
    legacy_gl_calls_emulated: u32,
    guest_draws_executed: u32,
}

/// What the game's function 0xc16b40 leaves in memory. The bytes it does not touch, between its records, are not touched
/// here either.
fn reset(state: &mut [u8; STATE_BYTES]) {
    let mut put = |at: usize, values: &[u32]| {
        for (word, v) in state[at..at + 4 * values.len()].as_chunks_mut().0.iter_mut().zip(values) {
            *word = v.to_le_bytes();
        }
    };
    const ONE: u32 = 0x3f80_0000;
    const ALL: u32 = u32::MAX;
    /* 0xc16b57.. */
    put(0, &[0x2b, 0, 0, ONE, 1, 0, 1, 0, 0x203, 0x405, 0x901]);
    /* 0xc16c28..: four tables of 48 */
    put(0x2c, &[0; 4 * 48]);
    /* 0xc16cbc..: the viewport and the scissor are 1280x720, whatever the surface is */
    put(0x32c, &[0, 0, 1280, 720, 0, 0, 1280, 720, 0, 0, ONE, 0, 0, 0, 0, 0, 15]);
    /* 0xc16de3..: after the first number of a record, four bytes are left alone */
    for record in (0x370..0x5b0).step_by(24) {
        put(record, &[0]);
        put(record + 8, &[0; 4]);
    }
    put(0x5b0, &[0x1b02, 0x8006, 0x8006, 0x207, 0, ALL, 0x1e00, 0x1e00, 0x1e00, 0, 3, 0]);
    /* 0xc16f52..: nine attributes; the third value is one byte, and the three after it are left alone */
    for attribute in (0x5e0..0x670).step_by(16) {
        put(attribute, &[0, 0x1406]);
        put(attribute + 12, &[0]);
    }
    put(0x670, &[0; 9]);
    /* 0xc16f82..: here two holes in each */
    for record in (0x698..0x6e0).step_by(24) {
        put(record, &[0]);
        put(record + 8, &[0, 0, ALL]);
    }
    put(0x6e0, &[0; 12 * 4]);
    put(0x7a0, &[1; 3]);
    for attribute in (0x5e0..0x670).step_by(16) {
        state[attribute + 8] = 0;
    }
}

mod ffi {
    use super::*;
    use crate::boot_display::{
        Display,
        ffi::{fgo_boot_display_begin, fgo_boot_display_cancel, fgo_boot_display_capabilities, fgo_boot_display_info},
    };
    use std::mem::MaybeUninit;

    /// # Safety
    /// Every function here: pointers are null or valid for what they are, a display is null or from `fgo_boot_display_create`,
    /// and a state has the bytes beside it.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_renderer_prepare(display: *mut Display, width: u32, height: u32, out: *mut Surface) -> Status {
        let prepared = || -> Result<Surface> {
            if display.is_null() || out.is_null() || width == 0 || height == 0 {
                return Err(Status::Invalid);
            }
            let (mut info, mut can) = (MaybeUninit::uninit(), MaybeUninit::uninit());
            // SAFETY: the caller's promise; both are written when the answer is OK.
            let can = unsafe {
                Status::check(fgo_boot_display_info(display, info.as_mut_ptr()))?;
                let info = info.assume_init();
                let (client, render) = ((info.client_width, info.client_height), (info.render_width, info.render_height));
                let shown = info.presentable != 0 && info.close_requested == 0 && info.windowed != 0;
                if !shown || render != (width, height) || (info.scaled_presentation == 0 && client != render) {
                    return Err(Status::Unavailable);
                }
                Status::check(fgo_boot_display_capabilities(display, can.as_mut_ptr()) as u32)?;
                can.assume_init()
            };
            if !can.draws_our_frames() {
                return Err(Status::Unavailable);
            }
            Ok(Surface {
                version: 1,
                width,
                height,
                filter_minmax_supported: 0,
                measured_surface: 1,
                owned_device: 1,
                guest_window_callbacks: can.window_callbacks(),
            })
        };
        // SAFETY: not null, as was looked at.
        prepared().map(|s| unsafe { out.write(s) }).into()
    }
    /// # Safety
    /// See `fgo_boot_renderer_prepare`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_renderer_reset_bytes(state: *mut [u8; STATE_BYTES], bytes: u64) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { state.as_mut() } {
            Some(state) if bytes >= STATE_BYTES as u64 => {
                reset(state);
                Status::Ok
            }
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// See `fgo_boot_renderer_prepare`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_boot_renderer_reset(display: *mut Display, state: *mut [u8; STATE_BYTES], bytes: u64, out: *mut Reset) -> Status {
        if display.is_null() || state.is_null() || bytes < STATE_BYTES as u64 || out.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise. A pass begins and stays open; nothing is drawn here.
        unsafe {
            let begun = fgo_boot_display_begin(display, &[0.0; 4], 1.0);
            if begun != Status::Ok {
                return begun;
            }
            let done = fgo_boot_renderer_reset_bytes(state, bytes);
            if done != Status::Ok {
                fgo_boot_display_cancel(display);
                return done;
            }
            out.write(Reset { version: 1, guest_state_bytes_reset: 1, owned_frame_begun: 1, legacy_gl_calls_emulated: 0, guest_draws_executed: 0 });
        }
        Status::Ok
    }
}

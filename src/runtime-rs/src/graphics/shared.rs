//! What the renderer's thread and the game's tell each other without waiting: the last frame's GPU time, the temporal
//! upscaler in use and the one asked for.
use crate::engine::Temporal;
use std::sync::{
    Mutex, PoisonError,
    atomic::{AtomicU64, Ordering::*},
};

/* One word holds both times, in microseconds: a reader never sees the busy time of one frame with the span of another. The
number only tells that a new frame arrived. */
static GPU_FRAMES: AtomicU64 = AtomicU64::new(0);
static GPU_FRAME: AtomicU64 = AtomicU64::new(0);
pub fn publish_gpu_frame(busy_ms: f32, span_ms: f32) {
    let us = |ms: f32| {
        if ms > 0.0 { (ms * 1000.0 + 0.5) as u64 & 0xffff_ffff } else { 0 }
    };
    GPU_FRAME.store(us(busy_ms) << 32 | us(span_ms), Relaxed);
    GPU_FRAMES.fetch_add(1, Release);
}
/// Its number (0: none yet), its busy time and its span.
pub fn latest_gpu_frame() -> (u64, f32, f32) {
    let number = GPU_FRAMES.load(Acquire);
    let both = GPU_FRAME.load(Relaxed);
    let ms = |us: u64| us as f32 / 1000.0;
    (number, ms(both >> 32), ms(both & 0xffff_ffff))
}

static TEMPORAL: Mutex<Temporal> = Mutex::new(Temporal::NONE);
pub fn publish_temporal(status: &Temporal) {
    *TEMPORAL.lock().unwrap_or_else(PoisonError::into_inner) = *status;
}
pub fn latest_temporal() -> Temporal {
    *TEMPORAL.lock().unwrap_or_else(PoisonError::into_inner)
}

/// `fgo_temporal_request`.
#[repr(C)]
pub struct Request {
    pub generation: u32,
    pub upscaler: u32,
    pub quality: u32,
    pub sharpness: u32,
}
/* The choice and its number in one word: a reader never sees half of a request. Only the game's thread writes. */
static REQUEST: AtomicU64 = AtomicU64::new(0);
pub fn request_temporal(upscaler: u32, quality: u32, sharpness: u32) {
    let old = REQUEST.load(Acquire);
    let choice = (upscaler & 0xff) | (quality & 0xff) << 8 | (sharpness & 0xff) << 16;
    if old >> 32 == 0 || old as u32 != choice {
        REQUEST.store((old >> 32).wrapping_add(1) << 32 | u64::from(choice), Release);
    }
}
pub fn latest_request() -> Request {
    let word = REQUEST.load(Acquire);
    let byte = |at: u32| (word >> at) as u32 & 0xff;
    Request { generation: (word >> 32) as u32, upscaler: byte(0), quality: byte(8), sharpness: byte(16) }
}

//! The game's own renderer commands, handed unchanged to an executor that knows them.
use super::{Answer, DRIVER_ERROR, Device, INVALID, UNAVAILABLE, answer};
use std::{
    ffi::{c_char, c_int, c_void},
    time::Instant,
};

/// `fgo_stream_args`.
#[repr(C)]
pub struct Args {
    pub i: [u64; 16],
    pub x: [u64; 4],
}
/// `fgo_stream_stats`.
#[repr(C)]
pub struct Stats {
    pub counts: [u64; 26],
}
type Me = *mut c_void;
/// `fgo_stream_ops`. `completed` and `defer` are optional.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Ops {
    pub call: Option<unsafe extern "C" fn(Me, *const c_char, *const Args, *mut u64) -> u32>,
    pub present: Option<unsafe extern "C" fn(Me) -> u32>,
    pub stats: Option<unsafe extern "C" fn(Me, *mut Stats) -> u32>,
    pub close: Option<unsafe extern "C" fn(Me) -> u32>,
    pub completed: Option<unsafe extern "C" fn(Me, *mut u64) -> u32>,
    pub defer: Option<unsafe extern "C" fn(Me, *const c_char, *const Args) -> c_int>,
}
impl Ops {
    pub const NONE: Self = Self { call: None, present: None, stats: None, close: None, completed: None, defer: None };
}

/// `fgo_stream`.
pub struct Stream {
    pub device: *const Device,
    ops: Ops,
    me: *mut c_void,
    /// Made in part only: it can be closed, nothing else.
    failed: bool,
}
/* SAFETY of every call below: `Stream::open` requires functions that accept this `me` until `close` succeeded. */
macro_rules! ask {
    ($s:ident.$f:ident($($a:expr),*)) => {
        // SAFETY: as said above the macro.
        $s.ops.$f.map_or(Err(UNAVAILABLE), |f| answer(unsafe { f($s.me, $($a),*) }))
    };
}
impl Stream {
    /// The stream and whether it is only there to be closed.
    ///
    /// # Safety
    /// `device` lives until the stream is closed; the texts end with a NUL (the second may be null).
    pub unsafe fn open(device: &Device, vocabulary: *const c_char, captures: *const c_char) -> Answer<(Box<Self>, Answer)> {
        if device.stream_open.get() {
            return Err(INVALID);
        }
        if !device.backend.streams() {
            return Err(UNAVAILABLE);
        }
        // SAFETY: the renderer's own device; the caller's texts.
        let (made, ops, me) = unsafe { device.backend.stream(std::ptr::from_ref(device).cast_mut(), vocabulary, captures) };
        if me.is_null() || ops.call.is_none() || ops.present.is_none() || ops.stats.is_none() || ops.close.is_none() {
            return Err(made.err().unwrap_or(DRIVER_ERROR));
        }
        device.stream_open.set(true);
        device.stream_reclaims.set(ops.completed.is_some());
        Ok((Box::new(Self { device, ops, me, failed: made.is_err() }), made))
    }
    /// Takes the command for later, on the executor's own thread. Asked before the ownership check, which would first wait
    /// for the commands it holds.
    ///
    /// # Safety
    /// A command of the vocabulary with its arguments.
    pub unsafe fn defer(&self, name: *const c_char, args: &Args) -> bool {
        // SAFETY: as said above `ask`.
        !self.failed && self.ops.defer.is_some_and(|f| unsafe { f(self.me, name, args) } != 0)
    }
    fn usable(&self) -> Answer {
        if self.failed { Err(UNAVAILABLE) } else { Ok(()) }
    }
    /// # Safety
    /// As for `defer`.
    pub unsafe fn call(&self, name: *const c_char, args: &Args, result: &mut u64) -> Answer {
        self.usable()?;
        ask!(self.call(name, args, result))
    }
    /// A present is the stream's frame boundary: what the game deleted becomes a native deletion once the executor says
    /// the device is finished with the presents that could still use it.
    pub fn present(&self, d: &Device) -> Answer {
        self.usable()?;
        let start = Instant::now();
        let presented = ask!(self.present());
        d.tally(|t| t.present_seconds += start.elapsed().as_secs_f64());
        presented?;
        let reclaim = d.anything_retiring() && d.stream_reclaims.get();
        if reclaim {
            /* released before this present was issued: its last possible use is in this present */
            d.stamp_retiring();
        }
        d.tally(|t| t.presents += 1);
        let mut done = 0;
        if self.ops.completed.is_some() && ask!(self.completed(&mut done)).is_ok() {
            d.tally(|t| {
                if done <= t.presents && done > t.completed {
                    t.completed = done;
                }
            });
        }
        if reclaim {
            let start = Instant::now();
            let deleted = d.collect();
            d.tally(|t| {
                t.reclaim_seconds += start.elapsed().as_secs_f64();
                t.reclaim_passes += 1;
                t.reclaim_deleted += deleted;
            });
        }
        Ok(())
    }
    pub fn stats(&self, out: &mut Stats) -> Answer {
        self.usable()?;
        ask!(self.stats(out))
    }
    /// After a refusal the stream is still there, to be closed again.
    pub fn close(&self, d: &Device) -> Answer {
        ask!(self.close())?;
        d.stream_open.set(false);
        d.stream_reclaims.set(false);
        Ok(())
    }
}

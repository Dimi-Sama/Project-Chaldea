//! The pace of the images and the log of their times (contract: `src/guest/boot/executor/guest_frames.h`).
use crate::drs_controller::reason_name;
use std::ffi::{CStr, c_char};
use std::fs::File;
use std::io::{self, Write};
use std::path::PathBuf;

/// `fgo_pace`
#[repr(C)]
pub struct Pace {
    hz: f64,
    frequency: i64,
    due: i64,
    presents: u64,
    waited: u64,
    late: u64,
    resync: u64,
    wait_ticks: u64,
}

impl Pace {
    fn period(&self) -> i64 {
        (self.frequency as f64 / self.hz + 0.5) as i64
    }
    fn ask(&mut self, now: i64) -> Option<i64> {
        if self.hz <= 0.0 {
            return None;
        }
        self.presents += 1;
        let period = self.period();
        if self.due == 0 || now - self.due > period {
            /* the first one, or more than an image late: the row begins again here */
            self.due = now + period;
            self.resync += u64::from(self.presents > 1);
            return None;
        }
        if now >= self.due {
            self.due += period;
            self.late += 1;
            return None;
        }
        Some(self.due)
    }
    fn waited(&mut self, before: i64, after: i64) {
        self.wait_ticks += (after - before) as u64;
        self.waited += 1;
        self.due += self.period();
    }
}

/// `fgo_frame`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Frame {
    begin: u64,
    presented: u64,
    end: u64,
    pass: u32,
    scale: f32,
    gpu_busy: f32,
    gpu_span: f32,
    drs_reason: u32,
    drs_branch: u32,
}

pub struct Frames {
    path: PathBuf,
    frequency: u64,
    /// The first image's begin.
    origin: u64,
    /// How many images there were before `kept`.
    written: u64,
    /// The last written image, which the next one's times count from, and those after it.
    kept: Vec<Frame>,
    file: Option<File>,
    /// Written to its end, or not writable.
    over: bool,
}

const TITLES: &str = "present\tpass\tt_ms\twork_ms\tpresent_ms\tinterval_ms\tpasses\tscale_3d\tgpu_busy_ms\tgpu_span_ms\tdrs_reason\tgame_branch";
const END: &str = if cfg!(windows) { "\r\n" } else { "\n" };

impl Frames {
    fn new(directory: &str, frequency: u64) -> Self {
        let path = PathBuf::from(format!("{directory}/frame-times.tsv"));
        Self { path, frequency, origin: 0, written: 0, kept: Vec::with_capacity(601), file: None, over: false }
    }
    fn add(&mut self, frame: Frame) {
        if self.over {
            return;
        }
        if self.kept.is_empty() {
            self.origin = frame.begin;
        }
        self.kept.push(frame);
    }
    fn text(&self) -> String {
        let ms = |from: u64, to: u64| to.wrapping_sub(from) as f64 * (1000.0 / self.frequency as f64);
        /* as many digits as are shown, rounded before */
        let hundredths = |ms: f32| f64::from(if ms >= 655.0 { u16::MAX } else { (ms.max(0.0) * 100.0 + 0.5) as u16 }) / 100.0;
        let mut text = String::new();
        for (n, two) in self.kept.windows(2).enumerate() {
            let (last, f) = (&two[0], &two[1]);
            let present_us = (f.presented.wrapping_sub(f.begin).wrapping_mul(1_000_000) / self.frequency) as u32;
            text += &format!(
                "{}\t{}\t{:.3}\t{:.3}\t{:.3}\t{:.3}\t{}\t{:.4}\t{:.2}\t{:.2}\t{}\t{}{END}",
                self.written + n as u64 + 2,
                f.pass,
                ms(self.origin, f.begin),
                ms(last.end, f.begin),
                f64::from(present_us) / 1000.0,
                ms(last.end, f.end),
                f.pass.wrapping_sub(last.pass),
                f64::from((f.scale * 10000.0 + 0.5) as u16) / 10000.0,
                hundredths(f.gpu_busy),
                hundredths(f.gpu_span),
                reason_name(f.drs_reason),
                f.drs_branch as u8,
            );
        }
        text
    }
    fn write(&mut self) -> io::Result<()> {
        let mut text = self.text();
        let file = match &mut self.file {
            Some(file) => file,
            none => {
                text = format!("{TITLES}{END}{text}");
                none.insert(File::create(&self.path)?)
            }
        };
        file.write_all(text.as_bytes())
    }
    fn flush(&mut self, last: bool) -> io::Result<()> {
        if self.over || self.kept.is_empty() {
            return Ok(());
        }
        let done = self.write();
        self.written += self.kept.len() as u64 - 1;
        self.kept.drain(..self.kept.len() - 1);
        if last || done.is_err() {
            self.over = true;
            self.file = None;
        }
        done
    }
}

/// # Safety
/// The game's one pace, on the thread that presents.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_pace_ask(pace: *mut Pace, now: i64) -> i64 {
    // SAFETY: the caller's.
    unsafe { (*pace).ask(now) }.unwrap_or(0)
}
/// # Safety
/// As `fgo_pace_ask`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_pace_waited(pace: *mut Pace, before: i64, after: i64) {
    // SAFETY: the caller's.
    unsafe { (*pace).waited(before, after) }
}
/// # Safety
/// `directory` is a text.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frames_create(directory: *const c_char, frequency: u64) -> *mut Frames {
    // SAFETY: the caller's.
    let directory = unsafe { CStr::from_ptr(directory) }.to_string_lossy();
    Box::into_raw(Box::new(Frames::new(&directory, frequency)))
}
/// # Safety
/// `frames` is from `fgo_frames_create`, used by one thread at a time; a frame to read.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frames_add(frames: *mut Frames, frame: *const Frame) {
    // SAFETY: the caller's.
    unsafe { (*frames).add(*frame) }
}
/// # Safety
/// As `fgo_frames_add`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frames_flush(frames: *mut Frames, last: u32) -> u32 {
    // SAFETY: the caller's.
    unsafe { (*frames).flush(last != 0) }.is_err().into()
}
/// # Safety
/// `frames` is null or from `fgo_frames_create`, and not used again.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_frames_destroy(frames: *mut Frames) {
    if !frames.is_null() {
        // SAFETY: the caller's.
        drop(unsafe { Box::from_raw(frames) });
    }
}

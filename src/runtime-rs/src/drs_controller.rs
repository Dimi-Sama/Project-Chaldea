//! The portable dynamic 3D resolution (contract and reasons: `src/runtime/drs/drs_controller.h`): it lowers the 3D scale only
//! while the GPU itself exceeds its share of the frame, checks what each reduction gained, and restores the image slowly.

const MODES: [&std::ffi::CStr; 6] = [c"dynamic", c"native", c"quality", c"balanced", c"performance", c"custom"];
pub const ORIGINAL: u32 = 0;
pub const NATIVE: u32 = 1;
pub const QUALITY: u32 = 2;
const PERFORMANCE: u32 = 4;
pub const CUSTOM: u32 = 5;
#[rustfmt::skip]
const REASONS: [&std::ffi::CStr; 14] = [c"none", c"warmup", c"no-gpu-data", c"spike-ignored", c"gpu-over", c"gpu-over-hold", c"headroom",
    c"headroom-hold", c"steady", c"cpu-bound", c"at-limit", c"reset", c"probe", c"no-gain"];
#[derive(Clone, Copy)]
#[repr(u32)]
enum Reason {
    Warmup = 1,
    NoGpuData,
    SpikeIgnored,
    GpuOver,
    GpuOverHold,
    Headroom,
    HeadroomHold,
    Steady,
    CpuBound,
    AtLimit,
    Reset,
    Probe,
    NoGain,
}
fn c_name(names: &'static [&std::ffi::CStr], n: u32) -> &'static std::ffi::CStr {
    names.get(n as usize).copied().unwrap_or(c"?")
}
#[cfg_attr(not(feature = "engine"), allow(dead_code))]
pub fn mode_name(mode: u32) -> &'static str {
    c_name(&MODES, mode).to_str().unwrap_or("?")
}
#[cfg_attr(not(feature = "engine"), allow(dead_code))]
pub fn reason_name(reason: u32) -> &'static str {
    c_name(&REASONS, reason).to_str().unwrap_or("?")
}
pub fn parse(text: &[u8]) -> Option<u32> {
    match text {
        b"original" => Some(ORIGINAL),
        b"locked" => Some(NATIVE),
        _ => MODES.iter().position(|m| m.to_bytes() == text).map(|m| m as u32),
    }
}

/* After a change the next samples were rendered at the old scale (two to three frames in flight): they are not judged. */
const SETTLE_SAMPLES: u32 = 4;
const WARMUP_SAMPLES: u32 = 30;
const NO_DATA_FRAMES: u32 = 120;
const PROBE_SAMPLES: u32 = 12;
const FLOOR_HOLD_SAMPLES: u32 = 1800;

/// `fgo_drs_config`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Config {
    pub target_fps: f32,
    pub min_scale: f32,
    pub max_scale: f32,
    pub gpu_share: f32,
    restore_below: f32,
    down_samples: u32,
    up_samples: u32,
    max_down_step: f32,
    max_up_step: f32,
    quantum: f32,
    min_gpu_gain: f32,
    min_frame_gain: f32,
}
impl Config {
    pub fn of(mode: u32, target_fps: f32, custom_min: f32, custom_max: f32) -> Self {
        let mut c = Self {
            target_fps: if target_fps > 0.0 { target_fps } else { 60.0 },
            min_scale: 0.6,
            max_scale: 1.0,
            gpu_share: 0.85,
            restore_below: 0.75,
            down_samples: 4,
            up_samples: 30,
            max_down_step: 0.10,
            max_up_step: 0.025,
            quantum: 1.0 / 40.0, /* 32 pixels of a 1280-wide target */
            min_gpu_gain: 0.40,
            min_frame_gain: 1.0, /* GPU time only: the interval follows scene changes (battle intro) */
        };
        match mode {
            QUALITY => c = Self { min_scale: 0.75, gpu_share: 0.90, restore_below: 0.80, down_samples: 8, up_samples: 45, max_down_step: 0.05, min_gpu_gain: 0.50, ..c },
            /* FPS first: a reduction is undone only when it made things worse */
            PERFORMANCE => {
                c = Self { min_scale: 0.5, gpu_share: 0.80, restore_below: 0.70, down_samples: 2, up_samples: 60, max_down_step: 0.15, min_gpu_gain: 0.0, min_frame_gain: 0.0, ..c }
            }
            CUSTOM => {
                if custom_min > 0.0 {
                    c.min_scale = custom_min;
                }
                if custom_max > 0.0 {
                    c.max_scale = custom_max;
                }
            }
            _ => {}
        }
        /* the original's own smallest path (-lq_rendering) is 0.5; the 3D targets are allocated at the output size */
        c.max_scale = c.max_scale.min(1.0);
        c.min_scale = c.min_scale.max(0.5).min(c.max_scale);
        c
    }
    fn quantize(&self, scale: f32, up: bool) -> f32 {
        let steps = scale / self.quantum;
        let whole = if up { (steps - 1e-4).ceil() } else { (steps + 1e-4).floor() };
        let q = if self.quantum > 0.0 { whole * self.quantum } else { scale };
        let q = if q < self.min_scale { self.min_scale } else { q };
        if q > self.max_scale { self.max_scale } else { q }
    }
}
/// `fgo_drs_state`: owned by the caller, who reads it.
#[repr(C)]
pub struct State {
    pub cfg: Config,
    pub scale: f32,
    pub gpu_ms_avg: f32,
    gpu_ms_last: f32,
    interval_ms_last: f32,
    over: u32,
    under: u32,
    samples: u32,
    spikes: u32,
    changes: u32,
    pub reason: u32,
    warmup: u32,
    zero: u32,
    last_seq: u64,
    frames_without_data: u32,
    spike_run: u32,
    probe_from_scale: f32,
    probe_from_gpu: f32,
    probe_from_interval: f32,
    floor_scale: f32,
    interval_avg: f32,
    probe_wait: u32,
    floor_hold: u32,
    no_gain: u32,
    probe_interval_sum: f32,
    probe_interval_n: u32,
    recent_interval: [f32; 8],
    recent_pos: u32,
    recent_n: u32,
}
impl State {
    pub fn new(cfg: Config) -> Self {
        Self {
            cfg,
            scale: cfg.max_scale,
            gpu_ms_avg: 0.0,
            gpu_ms_last: 0.0,
            interval_ms_last: 0.0,
            over: 0,
            under: 0,
            samples: 0,
            spikes: 0,
            changes: 0,
            reason: Reason::Warmup as u32,
            warmup: WARMUP_SAMPLES,
            zero: 0,
            last_seq: 0,
            frames_without_data: 0,
            spike_run: 0,
            probe_from_scale: 0.0,
            probe_from_gpu: 0.0,
            probe_from_interval: 0.0,
            floor_scale: 0.0,
            interval_avg: 0.0,
            probe_wait: 0,
            floor_hold: 0,
            no_gain: 0,
            probe_interval_sum: 0.0,
            probe_interval_n: 0,
            recent_interval: [0.0; 8],
            recent_pos: 0,
            recent_n: 0,
        }
    }
    /// A new scene is measured from scratch, from the current scale.
    pub fn reset(&mut self) {
        (self.over, self.under, self.probe_wait, self.floor_hold) = (0, 0, 0, 0);
        (self.gpu_ms_avg, self.floor_scale) = (0.0, 0.0);
        self.warmup = WARMUP_SAMPLES;
        self.reason = Reason::Reset as u32;
    }
    fn change(&mut self, scale: f32) {
        self.scale = scale;
        self.changes += 1;
        self.warmup = SETTLE_SAMPLES;
    }
    /// The next frame's scale, from the newest completed frame's GPU time and the last present interval.
    pub fn step(&mut self, seq: u64, gpu_ms: f32, interval_ms: f32) -> f32 {
        if seq == self.last_seq || gpu_ms.is_nan() || gpu_ms <= 0.0 {
            self.frames_without_data += 1;
            if self.frames_without_data > NO_DATA_FRAMES {
                self.reason = Reason::NoGpuData as u32;
            }
            return self.scale;
        }
        self.last_seq = seq;
        self.frames_without_data = 0;
        self.samples += 1;
        self.reason = self.judge(gpu_ms, interval_ms) as u32;
        self.scale
    }
    fn judge(&mut self, mut gpu_ms: f32, interval_ms: f32) -> Reason {
        let c = self.cfg;
        let budget = 1000.0 / c.target_fps;
        let target = budget * c.gpu_share;
        let interval_known = interval_ms > 0.0 && interval_ms < 250.0;
        if interval_known {
            self.interval_avg = if self.interval_avg > 0.0 { self.interval_avg + 0.1 * (interval_ms - self.interval_avg) } else { interval_ms };
            self.recent_interval[self.recent_pos as usize & 7] = interval_ms;
            self.recent_pos = self.recent_pos.wrapping_add(1);
            self.recent_n = (self.recent_n + 1).min(8);
        }
        (self.gpu_ms_last, self.interval_ms_last) = (gpu_ms, interval_ms);
        /* loading, shader compilation, a scene change: one long frame says nothing about the next ones; a run of them is a
           real load, bounded so that one huge frame does not dominate the average */
        if gpu_ms > 3.0 * budget {
            self.spike_run += 1;
            if self.spike_run < 3 {
                self.spikes += 1;
                (self.over, self.under) = (0, 0);
                return Reason::SpikeIgnored;
            }
            gpu_ms = 3.0 * budget;
        } else {
            self.spike_run = 0;
        }
        let weight = if self.warmup != 0 { 0.5 } else { 0.25 };
        self.gpu_ms_avg = if self.gpu_ms_avg <= 0.0 { gpu_ms } else { self.gpu_ms_avg + weight * (gpu_ms - self.gpu_ms_avg) };
        if self.warmup != 0 {
            self.warmup -= 1;
            return Reason::Warmup;
        }
        let g = self.gpu_ms_avg;
        if self.floor_hold != 0 {
            self.floor_hold -= 1;
            if self.floor_hold == 0 {
                self.floor_scale = 0.0;
            }
        }
        if self.probe_wait != 0 {
            if self.probe_wait <= 8 && interval_known {
                self.probe_interval_sum += interval_ms;
                self.probe_interval_n += 1;
            }
            self.probe_wait -= 1;
            if self.probe_wait != 0 {
                return Reason::Probe;
            }
            if self.probe_failed(g, budget) {
                self.change(self.probe_from_scale);
                self.floor_scale = self.scale;
                self.floor_hold = FLOOR_HOLD_SAMPLES;
                self.no_gain += 1;
                (self.over, self.under) = (0, 0);
                return Reason::NoGain;
            }
        }
        if g > target {
            return self.reduce(g, target);
        }
        self.over = 0;
        /* a late frame with the GPU within its share: the CPU (or the cap) sets the pace, the scale is not the cause */
        let cpu_bound = interval_ms > budget * 1.05;
        if g < c.restore_below * target && self.scale < c.max_scale {
            self.under += 1;
            if self.under < c.up_samples {
                return if cpu_bound { Reason::CpuBound } else { Reason::HeadroomHold };
            }
            /* one step up, only if the estimate at the new scale still fits the target */
            let next = c.quantize(self.scale + c.max_up_step, true);
            let predicted = g * (next * next) / (self.scale * self.scale);
            self.under = 0;
            if next > self.scale && predicted < target {
                self.change(next);
                return Reason::Headroom;
            }
            return Reason::Steady;
        }
        self.under = 0;
        match () {
            () if cpu_bound => Reason::CpuBound,
            () if self.scale >= c.max_scale => Reason::AtLimit,
            () => Reason::Steady,
        }
    }
    /// The last reduction did not pay. GPU time is about fixed + pixels, so going from s0 to s1 should save up to
    /// g0 * (1 - s1^2 / s0^2); far less than that, and no shorter frame: the scale is not what limits the GPU.
    fn probe_failed(&self, g: f32, budget: f32) -> bool {
        let (s0, g0) = (self.probe_from_scale, self.probe_from_gpu);
        let (predicted_saving, saving) = (g0 * (1.0 - (self.scale * self.scale) / (s0 * s0)), g0 - g);
        /* samples are capped at three budgets: a capped measurement cannot show a saving */
        let saturated = g0 >= 2.9 * budget || g >= 2.9 * budget;
        let i1 = if self.probe_interval_n != 0 { self.probe_interval_sum / self.probe_interval_n as f32 } else { 0.0 };
        let i0 = self.probe_from_interval;
        let faster = if i0 > 0.0 && i1 > 0.0 { (i0 - i1) / i0 } else { 0.0 };
        !saturated && predicted_saving > 0.5 && saving < self.cfg.min_gpu_gain * predicted_saving && faster < self.cfg.min_frame_gain
    }
    fn reduce(&mut self, g: f32, target: f32) -> Reason {
        let c = self.cfg;
        self.under = 0;
        let lowest = self.floor_scale.max(c.min_scale);
        if self.scale <= lowest {
            self.over = 0;
            return if self.floor_scale > 0.0 && self.scale <= self.floor_scale { Reason::NoGain } else { Reason::AtLimit };
        }
        self.over += 1;
        if self.over < c.down_samples {
            return Reason::GpuOverHold;
        }
        self.over = 0;
        /* GPU time follows the pixels: the scale that would meet the target, at most one bounded step (larger when far over) */
        let step = if g > 1.3 * target { 1.5 * c.max_down_step } else { c.max_down_step };
        let wanted = (self.scale * (target / g).sqrt()).max(self.scale - step);
        let next = c.quantize(wanted, false).max(lowest);
        if next >= self.scale {
            return Reason::AtLimit;
        }
        (self.probe_from_scale, self.probe_from_gpu, self.probe_wait) = (self.scale, g, PROBE_SAMPLES);
        let n = self.recent_n as usize;
        self.probe_from_interval = self.recent_interval[..n].iter().fold(0.0, |sum, v| sum + v / n as f32);
        (self.probe_interval_sum, self.probe_interval_n) = (0.0, 0);
        self.change(next);
        Reason::GpuOver
    }
}

mod ffi {
    use super::*;
    use std::ffi::{CStr, c_char, c_int};

    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_drs_mode_name(mode: u32) -> *const c_char {
        c_name(&MODES, mode).as_ptr()
    }
    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_drs_reason_name(reason: u32) -> *const c_char {
        c_name(&REASONS, reason).as_ptr()
    }
    /// # Safety
    /// `text` is null or a C string, `mode` writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_drs_mode_parse(text: *const c_char, mode: *mut u32) -> c_int {
        if text.is_null() {
            return 0;
        }
        // SAFETY: the caller's promise.
        unsafe { parse(CStr::from_ptr(text).to_bytes()).map(|m| mode.write(m)).is_some().into() }
    }
    /// # Safety
    /// `out` is writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_drs_config_for(mode: u32, target_fps: f32, custom_min: f32, custom_max: f32, out: *mut Config) {
        // SAFETY: the caller's promise.
        unsafe { out.write(Config::of(mode, target_fps, custom_min, custom_max)) };
    }
    /// # Safety
    /// `state` is writable, `config` valid.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_drs_init(state: *mut State, config: *const Config) {
        // SAFETY: the caller's promise.
        unsafe { state.write(State::new(*config)) };
    }
    /// # Safety
    /// `state` was given to `fgo_drs_init`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_drs_step(state: *mut State, gpu_seq: u64, gpu_busy_ms: f32, interval_ms: f32) -> f32 {
        // SAFETY: the caller's promise.
        unsafe { (*state).step(gpu_seq, gpu_busy_ms, interval_ms) }
    }
    /// # Safety
    /// See `fgo_drs_step`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_drs_reset_history(state: *mut State) {
        // SAFETY: the caller's promise.
        unsafe { (*state).reset() };
    }
}

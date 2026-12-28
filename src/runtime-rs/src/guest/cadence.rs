//! More images than the game's 60 steps a second (contract: `src/guest/boot/executor/guest_cadence.h`): when the next pass of
//! its main loop is due, whether it steps, draws or both, and the camera of an image between two steps.
use std::ptr;

/// The game's own steps.
const STEPS: u32 = 60;

/// `fgo_cadence_due`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Due {
    control_slot: u64,
    render_slot: u64,
    control_late_slots: u64,
    render_late_slots: u64,
    next_deadline: u64,
    control: bool,
    render: bool,
    valid: bool,
    unused: [u8; 5],
}
/// `fgo_cadence_pass`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Pass {
    control: bool,
    render: bool,
    forced_first_control: bool,
    degraded: bool,
}
/// `fgo_cadence`
#[repr(C)]
pub struct Cadence {
    frequency: u64,
    origin: u64,
    control_next: u64,
    render_next: u64,
    last: u64,
    rate: u32,
    clock_valid: bool,
    enabled: bool,
    is_extra_render: bool,
    has_prev_camera: bool,
    current_due: Due,
    current_pass: Pass,
    target_hz: u32,
    pub(super) controls_run: u64,
    passes_planned: u64,
    forced_first_controls: u64,
    extra_renders_executed: u64,
    control_only_passes: u64,
    /// Counted by `camera`, when the game could make its matrices of the camera.
    pub(super) camera_interpolations: u64,
    pub(super) current_alpha: f64,
    last_camera_control: u64,
    prev_camera_control: u64,
    curr_camera: [f32; 9],
    prev_camera: [f32; 9],
}
#[repr(u32)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Next {
    Planned = 0,
    Wait = 1,
    First = 2,
    Stopped = 3,
}

const _: () = assert!(size_of::<Cadence>() == 248);

/// The slot that `elapsed` is in, if none of this row was given since: it, how many were passed over, and the next to give.
/// None: too far for the numbers.
fn advance(elapsed: u64, frequency: u64, rate: u32, next: u64) -> Option<(Option<(u64, u64)>, u64)> {
    let rate = u64::from(rate);
    let whole = (elapsed / frequency).checked_mul(rate)?;
    let slot = whole.checked_add(elapsed % frequency * rate / frequency)?;
    let after = slot.checked_add(1)?;
    Some(if slot >= next { (Some((slot, slot - next)), after) } else { (None, next) })
}
/// The first moment of a slot. `frequency` is bounded at the start, so the part of a second does not overflow.
fn deadline(origin: u64, frequency: u64, slot: u64, rate: u32) -> Option<u64> {
    let rate = u64::from(rate);
    let whole = origin.checked_add((slot / rate).checked_mul(frequency)?)?;
    whole.checked_add((slot % rate * frequency).div_ceil(rate))
}

impl Cadence {
    fn start(&mut self, hz: u32, frequency: u64, now: u64) -> bool {
        if !matches!(hz, 60 | 90 | 120 | 144 | 180) {
            return false;
        }
        self.target_hz = hz;
        self.enabled = hz > STEPS;
        if self.enabled {
            self.clock_valid = frequency >= u64::from(hz) && frequency <= u64::MAX / 1001;
            if self.clock_valid {
                (self.frequency, self.origin, self.last, self.rate) = (frequency, now, now, hz);
                (self.control_next, self.render_next) = (0, 0);
            }
        }
        self.enabled
    }
    /// What is due; none: time went backwards or too far, and the clock stays stopped.
    fn due(&mut self, now: u64) -> Option<Due> {
        if !self.clock_valid || now < self.last || now < self.origin {
            return None;
        }
        self.last = now;
        let elapsed = now - self.origin;
        let (control, control_next) = advance(elapsed, self.frequency, STEPS, self.control_next)?;
        let (render, render_next) = advance(elapsed, self.frequency, self.rate, self.render_next)?;
        (self.control_next, self.render_next) = (control_next, render_next);
        let at = |slot, rate| deadline(self.origin, self.frequency, slot, rate);
        let next_deadline = at(control_next, STEPS)?.min(at(render_next, self.rate)?);
        let ((control_slot, control_late_slots), (render_slot, render_late_slots)) = (control.unwrap_or_default(), render.unwrap_or_default());
        Some(Due { control_slot, render_slot, control_late_slots, render_late_slots, next_deadline, control: control.is_some(), render: render.is_some(), valid: true, unused: [0; 5] })
    }
    fn poll(&mut self, now: u64) -> Next {
        let due = self.due(now);
        self.clock_valid = due.is_some();
        self.current_due = due.unwrap_or_default();
        if let Some(due) = due
            && !due.control
            && !due.render
            && due.next_deadline > now
        {
            return Next::Wait;
        }
        self.passes_planned += 1;
        let Some(due) = due else {
            (self.enabled, self.is_extra_render) = (false, false);
            self.current_pass = Pass { control: true, render: true, forced_first_control: false, degraded: false };
            return Next::Stopped;
        };
        /* what the game draws is made by its step: an image before the first one faults */
        let first = self.controls_run == 0 && !due.control;
        let control = due.control || first;
        self.current_pass = Pass { control, render: due.render, forced_first_control: first, degraded: false };
        self.forced_first_controls += u64::from(first);
        self.controls_run += u64::from(control);
        self.is_extra_render = due.render && !control;
        self.current_alpha = 0.0;
        if self.is_extra_render {
            self.extra_renders_executed += 1;
            /* image S at R a second is at S/R; the last step before it is floor(60*S/R): the rest is the part of a step */
            let rate = u64::from(self.target_hz);
            self.current_alpha = (u64::from(STEPS).wrapping_mul(due.render_slot) % rate) as f64 / rate as f64;
        } else if control && !due.render {
            self.control_only_passes += 1;
        }
        if first { Next::First } else { Next::Planned }
    }
    /// For the session's report.
    pub(super) fn text(&self) -> String {
        let Self { enabled, target_hz, passes_planned, controls_run, extra_renders_executed: extra, .. } = self;
        let (only, forced, cameras) = (self.control_only_passes, self.forced_first_controls, self.camera_interpolations);
        format!(
            r#"{{"enabled":{enabled},"targetHz":{target_hz},"passes":{passes_planned},"controls":{controls_run},"extraRenders":{extra},"controlOnlyPasses":{only},"forcedFirstControls":{forced},"cameraInterpolations":{cameras}}}"#
        )
    }
    pub(super) fn between_steps(&self) -> bool {
        self.enabled && self.is_extra_render
    }
    fn skips(&self, rva: u64) -> bool {
        /* TaskInformation counts images, wait_screen::ImplTask fades by them, aet::ManagerTask cleans its nodes */
        self.between_steps() && matches!(rva, 0xa6_4fe0 | 0xe0_1b70 | 0x18_3150)
    }
    pub(super) fn camera(&mut self, camera: [f32; 9]) -> Option<[f32; 9]> {
        if !self.enabled {
            return None;
        }
        /* The first image that sees a new step has that step's camera: also one between steps, since at 90 a second every other
           step has no image of its own. */
        if self.controls_run != self.last_camera_control {
            self.prev_camera = std::mem::replace(&mut self.curr_camera, camera);
            self.has_prev_camera = self.last_camera_control != 0;
            self.prev_camera_control = std::mem::replace(&mut self.last_camera_control, self.controls_run);
        }
        if !self.is_extra_render || !self.has_prev_camera || self.current_alpha <= 0.001 {
            return None;
        }
        /* the two cameras can be more than one step apart: the way of one step is that part of their difference */
        let steps = self.last_camera_control.wrapping_sub(self.prev_camera_control);
        if !(1..=4).contains(&steps) {
            return None;
        }
        let part = self.current_alpha as f32 / steps as f32;
        let (now, before) = (&self.curr_camera, &self.prev_camera);
        let [x, y, z] = [0, 1, 2].map(|n| now[n] - before[n]);
        /* so far in one step is a cut to another place */
        const CUT: f32 = 100.0;
        if x * x + y * y + z * z > CUT * CUT {
            return None;
        }
        Some(std::array::from_fn(|n| now[n] + part * (now[n] - before[n])))
    }
}

/// # Safety
/// The game's one cadence (zeros before the first start), on its main thread.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_cadence_start(c: *mut Cadence, hz: u32, frequency: u64, now: u64) -> u32 {
    // SAFETY: the caller's.
    unsafe { (*c).start(hz, frequency, now) }.into()
}
/// # Safety
/// As `fgo_cadence_start`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_cadence_poll(c: *mut Cadence, now: u64) -> u32 {
    // SAFETY: the caller's.
    unsafe { (*c).poll(now) as u32 }
}
/// # Safety
/// As `fgo_cadence_start`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_cadence_skips(c: *const Cadence, rva: u64) -> u32 {
    // SAFETY: the caller's.
    unsafe { (*c).skips(rva) }.into()
}
/// # Safety
/// As `fgo_cadence_start`; nine numbers to read, and nine to write.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_cadence_camera(c: *mut Cadence, camera: *const [f32; 9], out: *mut [f32; 9]) -> u32 {
    // SAFETY: the caller's; the numbers may stand anywhere in the game's memory.
    unsafe {
        let made = (*c).camera(ptr::read_unaligned(camera));
        if let Some(made) = made {
            ptr::write_unaligned(out, made);
        }
        made.is_some().into()
    }
}

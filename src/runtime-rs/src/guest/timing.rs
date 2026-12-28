//! `FGO_TIMING=1`: when the parts of the game's frame loop run, which task callbacks and which skeleton uploads (contract:
//! `src/guest/boot/executor/guest_timing.h`). It only watches.
//! The numbers sit behind a lock: a session that ends on another thread than its own is reported from there.
use crate::vulkan::descriptors::Digits;
use std::{
    ffi::{CStr, CString, c_char, c_void},
    fmt::Write as _,
    fs::{self, File},
    io::Write as _,
    path::PathBuf,
    sync::{
        Mutex,
        atomic::{AtomicBool, AtomicU64, Ordering::Relaxed},
    },
    thread,
    time::Duration,
};

const BUFFERED: usize = 2048;
const MOST_ROWS: u64 = 131_072;
const TUPLES: usize = 128;
const POSES: usize = 4096;
const PALETTES: u64 = 64;
const BONES: usize = 192;
/// Three rows of four numbers.
const BONE: usize = 0x30;
/// `FGO_TIMING_ON` and the others.
const ON: u32 = 1;
const FROM_TUTORIAL: u32 = 2;
const WITH_TASKS: u32 = 4;
const WITH_POSES: u32 = 8;
/// The game's jump to a task's display callback, and what its two callers return to; the return of the skeleton upload.
const DISPLAY_JUMP: u32 = 0x28_46e9;
const DISPLAY_RETURN: u64 = 0x28_455c;
const POST_DISPLAY_RETURN: u64 = 0x28_49e8;
const UPLOAD_RETURN: u64 = 0xbf_9fab;

/// `fgo_timing_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    directory: *const c_char,
    image: u64,
    image_bytes: u64,
    stack_bytes: u64,
    origin: u64,
    hz: u64,
    now: unsafe extern "C" fn() -> u64,
    read: unsafe extern "C" fn(u64, *mut c_void, u32) -> u32,
    read_only: unsafe extern "C" fn(u64, u64) -> u32,
    flags: u32,
}
impl Host {
    fn now(&self) -> u64 {
        // SAFETY: the host's function, which only reads the clock.
        unsafe { (self.now)() }
    }
    /// At most 16 bytes of the game's memory.
    fn read<const N: usize>(&self, at: u64) -> Option<[u8; N]> {
        let mut bytes = [0; N];
        // SAFETY: the host's function; it writes that many bytes, or none.
        (unsafe { (self.read)(at, bytes.as_mut_ptr().cast(), N as u32) } != 0).then_some(bytes)
    }
    fn long(&self, at: u64) -> Option<u64> {
        self.read(at).map(u64::from_le_bytes)
    }
    fn read_only(&self, at: u64, bytes: u64) -> bool {
        // SAFETY: the host's function, which only asks the system.
        unsafe { (self.read_only)(at, bytes) != 0 }
    }
    fn milliseconds(&self, at: u64) -> f64 {
        at.wrapping_sub(self.origin) as i64 as f64 * 1000.0 / self.hz as f64
    }
    /// How far an address is into the image, if it is in it.
    fn rva(&self, at: u64) -> Option<u32> {
        at.checked_sub(self.image).filter(|rva| *rva < self.image_bytes).map(|rva| rva as u32)
    }
    /// How much of the stack is above `sp`, if `sp` is in it.
    fn above(&self, sp: u64, stack: u64) -> Option<u64> {
        let end = stack.checked_add(self.stack_bytes)?;
        if sp < stack { None } else { end.checked_sub(sp) }
    }
}
/// `fgo_timing_moment`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Moment {
    owner: u32,
    mode_observed: u32,
    mode: u32,
    sub_mode: u32,
}
/// `fgo_timing_call`
#[repr(C)]
pub struct Call {
    sp: u64,
    stack: u64,
    table: u64,
    target: u64,
    site: u32,
}

#[derive(Clone, Copy)]
enum Event {
    Control,
    Ticks,
    Render,
    Display,
    PostDisplay,
    Presented,
    PresentFailed,
}
impl Event {
    const fn name(self) -> &'static str {
        match self {
            Self::Control => "control",
            Self::Ticks => "engine-ticks",
            Self::Render => "render",
            Self::Display => "task-display",
            Self::PostDisplay => "task-post-display",
            Self::Presented => "present-ok",
            Self::PresentFailed => "present-failed",
        }
    }
}
/// What the lesson was when it was last seen.
#[derive(Clone, Copy)]
struct Tutorial {
    control: u64,
    phase: u32,
    step: u32,
    dt: f32,
    left: f32,
}
#[derive(Clone, Copy, Default)]
struct Counts {
    controls: u64,
    renders: u64,
    displays: u64,
    post_displays: u64,
    tick_samples: u64,
    ticks: u64,
    last_ticks: i32,
    ticks_refreshed: bool,
    presents: u64,
    presented: u64,
    failed: u64,
    present_status: u32,
    tutorial: Option<Tutorial>,
}
struct Row {
    number: u64,
    at: u64,
    event: Event,
    counts: Counts,
    moment: Moment,
}

/// The parts of the loop.
#[derive(Default)]
struct Phases {
    on: bool,
    from_tutorial: bool,
    finished: bool,
    failed: bool,
    control_pending: bool,
    accumulated: bool,
    counts: Counts,
    negative: u64,
    accumulators: u64,
    fresh: u64,
    stale: u64,
    events: u64,
    written: u64,
    dropped: u64,
    filtered: u64,
    rows: Vec<Row>,
    file: Option<File>,
}
/// A callback that was seen: where it is called from, its table and itself.
struct Tuple {
    site: u32,
    table: u32,
    target: u32,
    calls: u64,
    first: Seen,
    last: Seen,
}
#[derive(Clone, Copy)]
struct Seen {
    control: u64,
    render: u64,
    present: u64,
    mode: u32,
    sub_mode: u32,
}
#[derive(Default)]
struct Tasks {
    on: bool,
    /// Of the display dispatcher, and of the one after it.
    visits: [u64; 2],
    considered: u64,
    rejected: u64,
    overflow: u64,
    tuples: Vec<Tuple>,
}
/// The skeletons of one rendered image.
struct Pose {
    at: u64,
    seen: Seen,
    palettes: u64,
    bones: u64,
    /// Of all the numbers, and of those that are not a place.
    hashes: [u64; 2],
    rejected: u64,
    capped: u64,
}
#[derive(Default)]
struct Poses {
    on: bool,
    finished: bool,
    failed: bool,
    considered: u64,
    rejected: u64,
    capped: u64,
    sampled: u64,
    stored: u64,
    current: Option<Pose>,
    /// The last ones; the oldest is overwritten.
    ring: Vec<Pose>,
}
struct Watch {
    host: Host,
    directory: PathBuf,
    phases: Phases,
    tasks: Tasks,
    poses: Poses,
    text: CString,
}
/// `fgo_timing`
pub struct Timing {
    watch: Mutex<Watch>,
    /// What threads other than the session's did: parts of the loop, and uploads.
    foreign: [AtomicU64; 2],
    /// Whether those two parts still count.
    counting: [AtomicBool; 2],
}
// SAFETY: the host's functions may be called from any thread, and its text is not kept.
unsafe impl Send for Watch {}

const PHASES_HEAD: &str = "event\tphase\tt_ms\tcontrols\trenders\ttask_displays\ttask_post_displays\ttick_samples\tengine_ticks_sum\tlast_engine_ticks\tticks_refreshed\tpresent_attempts\tpresent_api_successes\tpresent_failures\tpresent_status\tmode_observed\tmode_main\tmode_sub\ttutorial_observed\ttutorial_control\ttutorial_phase\ttutorial_step\ttutorial_dt_s\ttutorial_seconds_left\n";
const POSES_HEAD: &str = "sample\tt_ms\tcontrols\trenders\tpresent_before\tpalettes\tbones\tpalette_hash\tlinear_hash\trejected\tcapped\tmode_main\tmode_sub\n";

impl Phases {
    fn flush(&mut self, host: &Host, directory: &std::path::Path) {
        let count = self.rows.len() as u64;
        if count != 0 && !self.failed {
            let mut text = String::new();
            if self.file.is_none() {
                self.file = File::create(directory.join("timing-phases.tsv")).ok();
                text.push_str(PHASES_HEAD);
            }
            self.rows.iter().for_each(|row| row.write(&mut text, host));
            self.failed = !self.file.as_mut().is_some_and(|f| f.write_all(text.as_bytes()).is_ok());
        }
        *(if self.failed { &mut self.dropped } else { &mut self.written }) += count;
        self.rows.clear();
    }
    fn record(&mut self, event: Event, moment: &Moment, host: &Host, directory: &std::path::Path) {
        self.events += 1;
        if self.from_tutorial && self.counts.tutorial.is_none() {
            self.filtered += 1;
            return;
        }
        if !self.failed && self.written + (self.rows.len() as u64) < MOST_ROWS {
            if self.rows.len() == BUFFERED {
                self.flush(host, directory);
            }
            if !self.failed {
                self.rows.push(Row { number: self.events, at: host.now(), event, counts: self.counts, moment: *moment });
                return;
            }
        }
        self.dropped += 1;
    }
    /// The event to write down, if it is one.
    fn part(&mut self, part: u32, value: i32) -> Option<Event> {
        let c = &mut self.counts;
        let (count, event) = match part {
            1 => {
                (self.control_pending, self.accumulated, c.ticks_refreshed) = (true, false, false);
                (&mut c.controls, Event::Control)
            }
            2 => {
                /* once per control pass, not again at the render */
                if !std::mem::take(&mut self.control_pending) {
                    return None;
                }
                (c.last_ticks, c.ticks_refreshed) = (value, self.accumulated);
                /* a paused pass leaves the number of the one before */
                if !self.accumulated {
                    self.stale += 1;
                } else {
                    self.fresh += 1;
                    match u64::try_from(value) {
                        Ok(ticks) => c.ticks += ticks,
                        Err(_) => self.negative += 1,
                    }
                }
                (&mut c.tick_samples, Event::Ticks)
            }
            3 => (&mut c.renders, Event::Render),
            4 => (&mut c.displays, Event::Display),
            5 => (&mut c.post_displays, Event::PostDisplay),
            16 => {
                if self.control_pending && value != 0 {
                    self.accumulated = true;
                    self.accumulators += 1;
                }
                return None;
            }
            _ => return None,
        };
        *count += 1;
        Some(event)
    }
    fn seen(&self, moment: &Moment) -> Seen {
        let Counts { controls, renders, presents, .. } = self.counts;
        Seen { control: controls, render: renders, present: presents, mode: moment.mode, sub_mode: moment.sub_mode }
    }
}
impl Row {
    fn write(&self, text: &mut String, host: &Host) {
        let (c, m) = (&self.counts, &self.moment);
        let t = c.tutorial.unwrap_or(Tutorial { control: 0, phase: 0, step: 0, dt: 0.0, left: 0.0 });
        _ = write!(text, "{}\t{}\t{:.6}\t{}\t{}\t", self.number, self.event.name(), host.milliseconds(self.at), c.controls, c.renders);
        _ = write!(text, "{}\t{}\t{}\t{}\t{}\t", c.displays, c.post_displays, c.tick_samples, c.ticks, c.last_ticks);
        _ = write!(text, "{}\t{}\t{}\t{}\t{}\t", u32::from(c.ticks_refreshed), c.presents, c.presented, c.failed, c.present_status);
        _ = write!(text, "{}\t{}\t{}\t{}\t", m.mode_observed, m.mode, m.sub_mode, u32::from(c.tutorial.is_some()));
        _ = writeln!(text, "{}\t{}\t{}\t{}\t{}", t.control, t.phase, t.step, Digits(t.dt.into(), 9), Digits(t.left.into(), 9));
    }
}

impl Tasks {
    fn call(&mut self, call: &Call, seen: Seen, host: &Host) {
        self.considered += 1;
        let display = call.site == DISPLAY_JUMP;
        let from = if display { DISPLAY_RETURN } else { POST_DISPLAY_RETURN };
        let slot = slot(call.site);
        let place = host.rva(call.table).zip(host.rva(call.target)).filter(|(table, _)| host.image_bytes - u64::from(*table) >= slot + 8);
        let caller = host.above(call.sp, call.stack).filter(|above| *above >= 8 && place.is_some()).and_then(|_| host.long(call.sp));
        let Some((table, target)) = place.filter(|_| caller == Some(host.image + from)) else {
            self.rejected += 1;
            return;
        };
        let known = self.tuples.iter().position(|t| (t.site, t.table, t.target) == (call.site, table, target));
        let index = known.unwrap_or(self.tuples.len());
        if known.is_none() {
            if index == TUPLES {
                self.overflow += 1;
                return;
            }
            /* the image does not change: its table is looked at once, and the object behind it never */
            if !host.read_only(call.table + slot, 8) || host.long(call.table + slot) != Some(call.target) {
                self.rejected += 1;
                return;
            }
            self.tuples.push(Tuple { site: call.site, table, target, calls: 0, first: seen, last: seen });
        }
        self.tuples[index].calls += 1;
        self.tuples[index].last = seen;
    }
}
/// Where the callback is in its object's table.
const fn slot(site: u32) -> u64 {
    if site == DISPLAY_JUMP { 0x20 } else { 0x28 }
}

const HASH: u64 = 0xcbf2_9ce4_8422_2325;
fn hash(from: u64, bytes: &[u8]) -> u64 {
    bytes.iter().fold(from, |h, &b| (h ^ u64::from(b)).wrapping_mul(0x100_0000_01b3))
}
impl Poses {
    fn store(&mut self) {
        let Some(pose) = self.current.take() else { return };
        if self.ring.len() < POSES {
            self.ring.push(pose);
        } else {
            self.ring[(self.stored % POSES as u64) as usize] = pose;
        }
        self.stored += 1;
    }
    /// The bones that the game is about to upload: how many, and the two hashes of their numbers.
    fn palette(sp: u64, stack: u64, host: &Host) -> Option<(usize, u64)> {
        let above = host.above(sp, stack).filter(|above| *above >= 0xc8)?;
        if host.long(sp)? != host.image + UPLOAD_RETURN || host.long(sp + 0x38)? != sp + 0xc8 {
            return None;
        }
        let bones = u32::from_le_bytes(host.read(sp + 0x40)?) as usize;
        ((1..=BONES).contains(&bones) && (bones * BONE) as u64 <= above - 0xc8).then_some((bones, sp + 0xc8))
    }
    fn hashes(bones: usize, palette: u64, host: &Host) -> Option<[u64; 2]> {
        let mut rows = [[0; 16]; BONES * 3];
        let rows = &mut rows[..bones * 3];
        for (k, row) in rows.iter_mut().enumerate() {
            *row = host.read(palette + 16 * k as u64)?;
        }
        let (mut full, mut turn) = (HASH, HASH);
        for (k, number) in rows.as_flattened().as_chunks::<4>().0.iter().enumerate() {
            let mut bits = u32::from_le_bytes(*number);
            if !f32::from_bits(bits).is_finite() {
                return None;
            }
            /* both zeros count as one */
            if bits << 1 == 0 {
                bits = 0;
            }
            full = hash(full, &bits.to_le_bytes());
            if k % 4 != 3 {
                turn = hash(turn, &bits.to_le_bytes());
            }
        }
        Some([full, turn])
    }
    fn upload(&mut self, sp: u64, stack: u64, host: &Host) {
        self.considered += 1;
        let Some(pose) = &mut self.current else {
            self.rejected += 1;
            return;
        };
        let found = Self::palette(sp, stack, host);
        if found.is_some() && pose.palettes == PALETTES {
            self.capped += 1;
            pose.capped += 1;
            return;
        }
        let Some((bones, hashes)) = found.and_then(|(bones, at)| Some((bones as u64, Self::hashes(bones, at, host)?))) else {
            self.rejected += 1;
            pose.rejected += 1;
            return;
        };
        self.sampled += 1;
        pose.palettes += 1;
        pose.bones += bones;
        for (all, one) in pose.hashes.iter_mut().zip(hashes) {
            *all = hash(hash(*all, &bones.to_le_bytes()), &one.to_le_bytes());
        }
    }
    fn finish(&mut self, host: &Host, directory: &std::path::Path) {
        self.store();
        self.finished = true;
        if self.stored != 0 {
            let first = self.stored.saturating_sub(POSES as u64);
            let mut text = POSES_HEAD.to_owned();
            for k in first..self.stored {
                let Pose { at, seen, palettes, bones, hashes: [full, turn], rejected, capped } = &self.ring[(k % POSES as u64) as usize];
                let Seen { control, render, present, mode, sub_mode } = seen;
                _ = write!(text, "{}\t{:.6}\t{control}\t{render}\t{present}\t{palettes}\t{bones}\t", k + 1, host.milliseconds(*at));
                _ = writeln!(text, "{full:016x}\t{turn:016x}\t{rejected}\t{capped}\t{mode}\t{sub_mode}");
            }
            self.failed = fs::write(directory.join("timing-pose.tsv"), text).is_err();
        }
        self.ring = Vec::new();
    }
}

impl Timing {
    /// # Safety
    /// The host is as the header says.
    unsafe fn new(host: &Host) -> Self {
        // SAFETY: the caller's.
        let directory = PathBuf::from(unsafe { CStr::from_ptr(host.directory) }.to_string_lossy().into_owned());
        let has = |flag| host.flags & ON != 0 && host.flags & flag != 0;
        let watch = Watch {
            host: *host,
            directory,
            phases: Phases { on: has(ON), from_tutorial: has(FROM_TUTORIAL), ..Phases::default() },
            tasks: Tasks { on: has(WITH_TASKS), ..Tasks::default() },
            poses: Poses { on: has(WITH_POSES), ..Poses::default() },
            text: CString::default(),
        };
        Self { watch: Mutex::new(watch), foreign: Default::default(), counting: [has(ON), has(WITH_POSES)].map(AtomicBool::new) }
    }
    /// The numbers. None if they are not free soon: this very thread stopped inside one of these functions.
    fn watch<T>(&self, then: impl FnOnce(&mut Watch) -> T) -> Option<T> {
        for _ in 0..200 {
            if let Ok(mut watch) = self.watch.try_lock() {
                return Some(then(&mut watch));
            }
            thread::sleep(Duration::from_millis(1));
        }
        None
    }
    /// For what belongs to the session's thread; what others do with this part is counted, no more.
    fn owned(&self, moment: &Moment, part: usize, then: impl FnOnce(&mut Watch)) {
        if moment.owner != 0 {
            self.watch(then);
        } else if self.counting[part].load(Relaxed) {
            self.foreign[part].fetch_add(1, Relaxed);
        }
    }
    /// An event of the loop, if it is one.
    fn event(&self, moment: &Moment, what: impl FnOnce(&mut Phases) -> Option<Event>) {
        self.owned(moment, 0, |w| {
            if w.phases.on
                && !w.phases.finished
                && let Some(event) = what(&mut w.phases)
            {
                w.phases.record(event, moment, &w.host, &w.directory);
            }
        });
    }
    fn finish(&self, owner: bool) {
        self.watch(|w| {
            if w.phases.on && !w.phases.finished {
                w.phases.flush(&w.host, &w.directory);
                w.phases.finished = true;
                w.phases.file = None;
                self.counting[0].store(false, Relaxed);
            }
            if owner && w.poses.on && !w.poses.finished {
                w.poses.finish(&w.host, &w.directory);
                self.counting[1].store(false, Relaxed);
            }
        });
    }
    fn report(&self, part: u32, owner: bool) -> *const c_char {
        let foreign = |k: usize| self.foreign[k].load(Relaxed);
        let text = self.watch(|w| {
            let text = match part {
                0 => w.phases.text(foreign(0)),
                1 if owner => w.tasks.text(),
                1 => r#"{"schema":"fgoac.task-timing/1","enabled":false,"unavailableReason":"non-owner report"}"#.to_owned(),
                _ if owner => w.poses.text(foreign(1)),
                _ => r#"{"enabled":false,"unavailableReason":"non-owner report"}"#.to_owned(),
            };
            w.text = CString::new(text).unwrap_or_default();
            w.text.as_ptr()
        });
        text.unwrap_or(c"null".as_ptr())
    }
}

impl Phases {
    fn text(&self, foreign: u64) -> String {
        let Self { on, from_tutorial, failed, negative, accumulators, fresh, stale, events, written, dropped, filtered, .. } = self;
        let Counts { controls, renders, displays, post_displays, tick_samples, ticks, presents, presented, failed: refused, .. } = &self.counts;
        let mut f = String::new();
        _ = write!(
            f,
            r#"{{"schema":"fgoac.timing/1","enabled":{on},"ownerThreadOnly":true,"guestStateWrites":false,"cadenceChanged":false,"phaseCountsAreEntries":true,"controlEntries":{controls},"renderEntries":{renders},"taskDisplayEntries":{displays},"taskPostDisplayEntries":{post_displays},"#
        );
        _ = write!(
            f,
            r#""engineTickSamples":{tick_samples},"engineTickSum":{ticks},"negativeEngineTickSamples":{negative},"controlsWithoutTickSample":{},"accumulatorEntries":{accumulators},"freshEngineTickSamples":{fresh},"staleEngineTickSamplesExcluded":{stale},"#,
            controls - tick_samples
        );
        f.push_str(r#""engineTickSource":"global 0x1c15420 at first 0x27a140 after each control; sum only when original 0x27dcb0(0x1c1541c) ran this control; requested ticks, not completed simulation/world time","#);
        _ = write!(
            f,
            r#""presentAttempts":{presents},"presentApiSuccesses":{presented},"presentFailures":{refused},"presentCompletionMeaning":"fgo_stream_present returned FGO_OK; GPU completion and display scanout unmeasured","#
        );
        f.push_str(r#""worldTimeSeconds":null,"worldTimeKnown":false,"frameContentUniquenessKnown":false,"gpuCompletionKnown":false,"modeSource":"cached existing 0x27e3b0 observer","tutorialSource":"cached existing 0xde7380 callback dt and seconds-left; not a world-time clock","#);
        _ = write!(
            f,
            r#""nonOwnerEventsIgnored":{foreign},"phaseLog":"timing-phases.tsv","bufferRows":{BUFFERED},"maxRows":{MOST_ROWS},"events":{events},"rowsWritten":{written},"rowsDropped":{dropped},"ioFailed":{failed},"#
        );
        f.push_str(
            r#""flushPolicy":"2048 buffered rows or final report; counters continue after 131072-row cap; optional log errors do not change guest result","#,
        );
        _ = write!(f, r#""startLogAtFirstTutorialCallback":{from_tutorial},"eventsFilteredBeforeTutorial":{filtered}}}"#);
        f
    }
}
impl Tasks {
    fn text(&self) -> String {
        let Self { on, visits: [display, post], considered, rejected, overflow, tuples } = self;
        let mut f = format!(
            r#"{{"schema":"fgoac.task-timing/1","enabled":{on},"guestStateWrites":false,"cadenceChanged":false,"receiverDereferences":false,"countsArePreDispatchAttempts":true,"displayDispatcherVisits":{display},"postDisplayDispatcherVisits":{post},"callsConsidered":{considered},"rejected":{rejected},"overflow":{overflow},"tupleBound":{TUPLES},"tuples":["#
        );
        for (k, Tuple { site, table, target, calls, first, last }) in tuples.iter().enumerate() {
            let comma = if k == 0 { "" } else { "," };
            _ = write!(
                f,
                r#"{comma}{{"siteRva":"{site:x}","slot":{},"vtableRva":"{table:x}","targetRva":"{target:x}","calls":{calls},"firstControl":{},"lastControl":{},"firstRender":{},"lastRender":{},"#,
                slot(*site),
                first.control,
                last.control,
                first.render,
                last.render
            );
            _ = write!(
                f,
                r#""firstPresent":{},"lastPresent":{},"firstMode":{},"lastMode":{},"firstSubMode":{},"lastSubMode":{}}}"#,
                first.present, last.present, first.mode, last.mode, first.sub_mode, last.sub_mode
            );
        }
        f + "]}"
    }
}
impl Poses {
    fn text(&self, foreign: u64) -> String {
        let Self { on, failed, considered, rejected, capped, sampled, stored, .. } = self;
        let mut f = format!(r#"{{"schema":"fgoac.pose-timing/1","enabled":{on},"#);
        f.push_str(r#""guestStateWrites":false,"cadenceChanged":false,"sampleRva":"bfa0a0","callerRva":"bf9fab","source":"validated owner stack palette at RSP+c8, pointer arg RSP+38, count arg RSP+40; 12 finite floats per bone; linear hash omits translation words3/7/11","modelIdentityKnown":false,"traversalOrderStableKnown":false,"uniqueAnimationFramesPerSecond":null,"countsAreUploadAttempts":true,"#);
        let overwritten = stored.saturating_sub(POSES as u64);
        _ = write!(
            f,
            r#""boneBound":{BONES},"palettesPerRenderBound":{PALETTES},"ringRows":{POSES},"callsConsidered":{considered},"sampled":{sampled},"rejected":{rejected},"capped":{capped},"nonOwnerIgnored":{foreign},"rows":{stored},"overwrittenRows":{overwritten},"ioFailed":{failed},"log":"timing-pose.tsv"}}"#
        );
        f
    }
}

/// The C functions of the header.
///
/// # Safety
/// As it says: what `fgo_timing_create` gave.
mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_create(host: &Host) -> *mut Timing {
        // SAFETY: see the module.
        Box::into_raw(Box::new(unsafe { Timing::new(host) }))
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_destroy(it: *mut Timing) {
        if !it.is_null() {
            // SAFETY: see the module.
            drop(unsafe { Box::from_raw(it) });
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_phase(it: &Timing, part: u32, value: i32, moment: &Moment) {
        it.event(moment, |p| p.part(part, value));
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_present(it: &Timing, status: u32, moment: &Moment) {
        it.event(moment, |p| {
            let c = &mut p.counts;
            c.presents += 1;
            c.present_status = status;
            let (count, event) = if status == 0 { (&mut c.presented, Event::Presented) } else { (&mut c.failed, Event::PresentFailed) };
            *count += 1;
            Some(event)
        });
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_tutorial(it: &Timing, phase: u32, step: u32, dt: f32, left: f32, moment: &Moment) {
        if moment.owner != 0 {
            it.watch(|Watch { phases: p, .. }| {
                if p.on && !p.finished {
                    p.counts.tutorial = Some(Tutorial { control: p.counts.controls, phase, step, dt, left });
                }
            });
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_task_visit(it: &Timing, post: u32, moment: &Moment) {
        if moment.owner != 0 {
            it.watch(|w| {
                if w.tasks.on && !w.phases.finished {
                    w.tasks.visits[usize::from(post != 0)] += 1;
                }
            });
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_task_call(it: &Timing, call: &Call, moment: &Moment) {
        if moment.owner != 0 {
            it.watch(|w| {
                if w.tasks.on && !w.phases.finished {
                    w.tasks.call(call, w.phases.seen(moment), &w.host);
                }
            });
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_pose_frame(it: &Timing, moment: &Moment) {
        if moment.owner != 0 {
            it.watch(|w| {
                if w.poses.on && !w.poses.finished {
                    w.poses.store();
                    let (at, seen) = (w.host.now(), w.phases.seen(moment));
                    w.poses.current = Some(Pose { at, seen, palettes: 0, bones: 0, hashes: [HASH; 2], rejected: 0, capped: 0 });
                }
            });
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_pose_upload(it: &Timing, sp: u64, stack: u64, moment: &Moment) {
        it.owned(moment, 1, |w| {
            if w.poses.on && !w.poses.finished {
                w.poses.upload(sp, stack, &w.host);
            }
        });
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_counts(it: &Timing, out: &mut [u64; 3]) {
        *out = it.watch(|w| [w.phases.counts.controls, w.phases.counts.renders, w.phases.counts.presents]).unwrap_or_default();
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_finish(it: &Timing, owner: u32) {
        it.finish(owner != 0);
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_timing_report(it: &Timing, part: u32, owner: u32) -> *const c_char {
        it.report(part, owner != 0)
    }
}

//! What is told about a run without a change to it (contract: `src/guest/boot/executor/guest_witness.h`): the battle tutorial
//! as the game itself judges it, the memory and the device's resources, how the game names its uniform ranges, and the small
//! receipts at the end.
use super::eh::machine::Memory;
use crate::graphics::ResourceStats;
use std::{
    ffi::{CStr, CString, c_char},
    fmt::{Arguments, Write},
    mem::MaybeUninit,
};

const MIB: f64 = 1_048_576.0;
/* the game's own data, in its image */
const PLAYERS: u64 = 0x1f0_a998;
const INPUT_SLOT: u64 = 0x1c1_1b30;
/// What a lesson is about: 24 bytes for each step.
const LESSONS: u64 = 0x14e_f7a0;
const STEPS: u32 = 14;
/// Master experience, the value of the login, QP, friend points, mana prisms, the title that is worn.
const RECORD: u64 = 0x1c9_2b10;
const RECORD_FIELDS: [u64; 6] = [0x80, 0x84, 0x3cc, 0x3bc, 0x3ac, 0x1_b5f8];
/// Where the table of 0xc06510 leads to.
const JUMPS: [u32; 9] = [0xc0_663c, 0xc0_6688, 0xc0_6720, 0xc0_66c6, 0xc0_66da, 0xc0_66ec, 0xc0_66d2, 0xc0_6706, 0xc0_66e6];
/* `glBufferAddressRangeNV`: of vertices, of indices, of uniforms */
const KINDS: [u32; 3] = [0x8f20, 0x8f29, 0x936f];
const UNIFORMS: usize = 2;
const POINTS: usize = 16;

#[repr(C)]
#[derive(Default)]
struct InUse {
    private: f64,
    peak_commit: f64,
    working_set: f64,
    peak_working_set: f64,
}
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Gpu {
    frames: u64,
    skipped: u64,
    over: u64,
    latency: f64,
    latency_max: f64,
    interval: f64,
}
/// `fgo_buffer_view`
#[repr(C)]
#[derive(Default)]
struct Piece {
    resource: u32,
    stride: u32,
    offset: u64,
    length: u64,
    generation: u64,
}
/// `fgo_witness_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    log: unsafe extern "C" fn(*const c_char),
    memory: unsafe extern "C" fn(*mut InUse) -> u32,
    resources: unsafe extern "C" fn(*mut ResourceStats) -> u32,
    buffers: unsafe extern "C" fn(*mut u32, *mut c_char, u32) -> u32,
    probes: unsafe extern "C" fn(*mut u64),
    gpu: unsafe extern "C" fn(*mut Gpu),
    sleep_ms: unsafe extern "C" fn() -> f64,
    resolve: unsafe extern "C" fn(u64, u64, *mut Piece) -> u32,
    image: u64,
    image_bytes: u64,
}
// SAFETY (all of them): `fgo_witness_create`'s caller promises that the host's functions can be called; they write what they are
// given room for, which is numbers.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn memory(&self) -> Option<InUse> {
        let mut out = InUse::default();
        (unsafe { (self.memory)(&mut out) } != 0).then_some(out)
    }
    fn resources(&self) -> Option<ResourceStats> {
        let mut out = MaybeUninit::zeroed();
        unsafe { ((self.resources)(out.as_mut_ptr()) != 0).then(|| out.assume_init()) }
    }
    /// An address of the log: in the image, from its begin.
    fn place(&self, at: u64) -> u64 {
        at.checked_sub(self.image).filter(|rva| *rva < self.image_bytes).unwrap_or(at)
    }
}
macro_rules! say { ($host:expr, $($text:tt)*) => { $host.log(format_args!($($text)*)) } }

/// `fgo_witness_tutorial`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Tutorial {
    control: u64,
    player: u64,
    seen_pass: u32,
    phase: u32,
    step: u32,
    observed: u32,
    distance: f32,
    frame_time: f32,
    seconds_left: f32,
    lever: [i32; 2],
    highest_step: u32,
    cleared: u32,
    timed_out: u32,
}
/// `fgo_witness_ranges`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Ranges {
    bound: u64,
    cleared: u64,
    resolved: [u64; 3],
    unresolved: [u64; 3],
    most_bytes: [u64; 3],
    equal: u64,
    different: u64,
    unpaired: u64,
}
#[derive(Clone, Copy, PartialEq)]
struct Uniform {
    buffer: u32,
    offset: u64,
    bytes: u64,
}
/// `fgo_witness`
pub struct Witness {
    host: Host,
    tutorial: Tutorial,
    held: u32,
    slot_lines: u32,
    tutorial_lines: u32,
    record: Option<[u32; 6]>,
    gpu: Gpu,
    ranges: Ranges,
    /// The two ways in which the game names the buffer of a uniform point.
    by_name: [Option<Uniform>; POINTS],
    by_address: [Option<Uniform>; POINTS],
    jumps: [u64; JUMPS.len()],
}
fn memory() -> Memory {
    // SAFETY: the main thread reads the game's own objects, at addresses that the game keeps there.
    unsafe { Memory::open() }
}
impl Witness {
    fn new(host: Host) -> Self {
        Self {
            host,
            tutorial: Tutorial {
                control: 0,
                player: 0,
                seen_pass: 0,
                phase: u32::MAX,
                step: u32::MAX,
                observed: 0,
                distance: -1.0,
                frame_time: 0.0,
                seconds_left: 0.0,
                lever: [0; 2],
                highest_step: 0,
                cleared: 0,
                timed_out: 0,
            },
            held: 0,
            slot_lines: 400,
            tutorial_lines: 200,
            record: None,
            gpu: Gpu::default(),
            ranges: Ranges::default(),
            by_name: [None; POINTS],
            by_address: [None; POINTS],
            jumps: [0; JUMPS.len()],
        }
    }
    /// In the game's tree of the players, by uid: the first that is not smaller.
    fn object(&self, uid: u64) -> u64 {
        let m = memory();
        let word = |at: u64| m.get::<u64>(at);
        let manager = word(self.host.image + PLAYERS);
        if manager == 0 || uid.cast_signed() < 0 {
            return 0;
        }
        let head = word(manager + 0x90);
        if head == 0 {
            return 0;
        }
        let key = |node: u64| word(node + 0x20).cast_signed();
        let (mut node, mut found) = (word(head + 8), head);
        for _ in 0..64 {
            if node == 0 || m.get::<u8>(node + 0x19) != 0 {
                break;
            }
            if key(node) < uid.cast_signed() {
                node = word(node + 0x10);
            } else {
                found = node;
                node = word(node);
            }
        }
        if found != head && uid.cast_signed() >= key(found) { word(found + 0x28) } else { 0 }
    }
    /// The control block: +0 phase (0 enter, 1 wait for the message, 2 start banner, 3 lesson running, 4 result), +1 step, +5
    /// "cleared" as the game decided, +8 seconds left, +0x18 lessons finished.
    fn lesson(&mut self, control: u64, uid: u64, frame_time: f32, pass: u32) {
        let (m, image) = (memory(), self.host.image);
        let byte = |at: u64| u32::from(m.get::<u8>(control + at));
        let (phase, step) = (byte(0), byte(1));
        let left = f32::from_bits(m.get(control + 8));
        let object = self.object(uid);
        let distance = if object != 0 { f32::from_bits(m.get(object + 0x2cf8)) } else { -1.0 };
        let old = self.tutorial;
        let t = &mut self.tutorial;
        (t.control, t.player, t.seen_pass) = (control, uid, pass);
        (t.frame_time, t.seconds_left, t.distance) = (frame_time, left, distance);

        let slot: u64 = m.get(image + INPUT_SLOT);
        if slot != 0 {
            let lever: [i32; 2] = [0xf8, 0xfc].map(|at| m.get::<u32>(slot + at).cast_signed());
            let held = m.get::<u32>(slot + 0x30) & 0x7ff;
            if (lever != t.lever || held != self.held) && self.slot_lines > 0 {
                self.slot_lines -= 1;
                let [x, y] = lever;
                say!(self.host, "portable.game_input.slot original input slot 0 now holds lever=({x},{y}) held=0x{held:x} distance={distance:.3} pass={pass}");
            }
            (t.lever, self.held) = (lever, held);
        }
        if t.observed == 0 {
            // Once, in the battle: how long a sleep of 1 ms really lasts for this process; the game asked for that precision.
            let slept = unsafe { (self.host.sleep_ms)() };
            say!(self.host, "portable.timer Sleep(1) lasts {slept:.2} ms on average in the battle (16 sleeps)");
            t.observed = 1;
            say!(self.host, "portable.tutorial observed: control={control:x} player uid={uid:x} object={object:x} frame time={frame_time:.5} s");
        }
        if (phase, step) != (old.phase, old.step) {
            // The game's own verdict on the lesson that just ended.
            if old.phase == 3 && phase == 4 {
                *(if byte(5) != 0 { &mut t.cleared } else { &mut t.timed_out }) += 1;
            }
            if self.tutorial_lines > 0 {
                self.tutorial_lines -= 1;
                let kind = if step < STEPS { m.get(image + LESSONS + u64::from(step) * 0x18) } else { u32::MAX };
                say!(
                    self.host,
                    "portable.tutorial phase {}->{phase} step {}->{step} type={kind} seconds_left={left:.2} cleared_flag={} lessons_finished={} distance={distance:.3} frame_time={frame_time:.5} pass={pass}",
                    old.phase,
                    old.step,
                    byte(5),
                    byte(0x18)
                );
            }
            (t.phase, t.step) = (phase, step);
        }
        crate::control_hints::lesson(phase, step, left);
        if step < STEPS {
            t.highest_step = t.highest_step.max(step);
        }
    }

    /// At the borders of scenes.
    fn resources(&self, why: &str, pass: u32) {
        let host = &self.host;
        let Some(r) = host.resources().filter(|r| r.capacity != 0) else { return };
        if let Some(m) = host.memory() {
            say!(
                host,
                "portable.process.memory {why} pass={pass}: private {:.0} MiB (peak commit {:.0} MiB), working set {:.0} MiB (peak {:.0} MiB)",
                m.private,
                m.peak_commit,
                m.working_set,
                m.peak_working_set
            );
        }
        let (mut entries, mut text) = (0, [0u8; 1024]);
        let asked = unsafe { (host.buffers)(&mut entries, text.as_mut_ptr().cast(), text.len() as u32) };
        if asked == 0 {
            return;
        }
        say!(
            host,
            "portable.gfx.resources {why} pass={pass}: live {} (buffers {}, textures {}, samplers {}, bindings {}), retiring {}, slots {}/{} (free {}, \
             high water {}), buffer storage {:.1} MiB (high water {:.1} MiB), created {}, reclaimed {}, table-full refusals {}, bridge entries {entries}, \
             stream presents {} (device finished with {}), in present {:.3} s, reclaim {:.3} s over {} passes deleting {}",
            r.live,
            r.live_buffers,
            r.live_textures,
            r.live_samplers,
            r.live_bindings,
            r.retiring,
            r.slots,
            r.capacity,
            r.free_slots,
            r.live_high_water,
            r.live_buffer_bytes as f64 / MIB,
            r.live_buffer_bytes_high_water as f64 / MIB,
            r.created,
            r.reclaimed,
            r.table_full_refusals,
            r.stream_presents,
            r.stream_completed,
            r.stream_present_seconds,
            r.reclaim_seconds,
            r.reclaim_passes,
            r.reclaim_deleted
        );
        if asked > 1 {
            let text = CStr::from_bytes_until_nul(&text).unwrap_or_default().to_string_lossy();
            say!(host, "portable.gfx.buffer_flags {why} pass={pass}:{text}");
        }
    }
    /// About every 10 seconds; `scripts/recomp/portable_watchdog.ps1` reads the newest line.
    fn heartbeat(&mut self, presents: u64, pass: u32) {
        let host = self.host;
        let Some(r) = host.resources() else { return };
        let Some(m) = host.memory() else { return };
        say!(
            host,
            "portable.heartbeat present={presents} pass={pass} private={:.0} ws={:.0} live={} retiring={} slots={} storage={:.1} created={} reclaimed={} in_present={:.3} reclaim={:.3}",
            m.private,
            m.working_set,
            r.live,
            r.retiring,
            r.slots,
            r.live_buffer_bytes as f64 / MIB,
            r.created,
            r.reclaimed,
            r.stream_present_seconds,
            r.reclaim_seconds
        );
        let mut probes = [0u64; 2];
        unsafe { (host.probes)(probes.as_mut_ptr()) };
        let [near, other] = probes;
        say!(host, "portable.snapshot_probe system probes: stack/image {near}, other memory {other} (main thread, cumulative)");
        let record = RECORD_FIELDS.map(|at| memory().get::<u32>(host.image + RECORD + at));
        // All ones is what "never told" was once written as; the game has no such record.
        if self.record.unwrap_or([u32::MAX; 6]) != record {
            self.record = Some(record);
            let [exp, login, qp, fp, prisms, title] = record;
            say!(
                host,
                "portable.player_record present={presents} pass={pass}: master exp {exp} (login value {login}), qp {qp}, fp {fp}, mana prism {prisms}, title word {title}"
            );
        }
        let (old, mut new) = (self.gpu, Gpu::default());
        unsafe { (host.gpu)(&mut new) };
        if new.frames > old.frames {
            let frames = new.frames - old.frames;
            let mean = |new: f64, old: f64| (new - old) / frames as f64;
            say!(
                host,
                "portable.gpu_timing present={presents}: {frames} frame(s) timed, submit-to-GPU latency mean {:.2} ms (over 16.7 ms: {}, max so far {:.2}), GPU frame-end interval mean {:.2} ms, skipped {}",
                mean(new.latency, old.latency),
                new.over.wrapping_sub(old.over),
                new.latency_max,
                mean(new.interval, old.interval),
                new.skipped
            );
        }
        self.gpu = new;
    }

    /// False: a kind that is not known.
    fn address(&mut self, [kind, index, address, bytes]: [u64; 4], ret: u64) -> bool {
        let (kind, index) = (kind as u32, index as u32);
        let Some(k) = KINDS.iter().position(|known| *known == kind) else { return false };
        let r = &mut self.ranges;
        let point = (k == UNIFORMS).then(|| self.by_address.get_mut(index as usize)).flatten();
        if address == 0 {
            r.cleared += 1;
            if let Some(point) = point {
                *point = None;
            }
            return true;
        }
        r.bound += 1;
        let mut piece = Piece::default();
        let status = unsafe { (self.host.resolve)(address, bytes, &mut piece) };
        if status != 0 {
            if r.unresolved[k] == 0 {
                say!(
                    self.host,
                    "RESOURCE ADDRESS RANGE not resolvable: ret={:x} kind={kind:x} index={index} bytes={bytes} status={status}",
                    self.host.place(ret)
                );
            }
            r.unresolved[k] += 1;
            return true;
        }
        r.resolved[k] += 1;
        r.most_bytes[k] = r.most_bytes[k].max(bytes);
        if let Some(point) = point {
            *point = Some(Uniform { buffer: piece.resource, offset: piece.offset, bytes: piece.length });
        }
        true
    }
    /// At a draw both names of every point are what the game left there; the order in which it gave them does not matter.
    fn draw(&mut self, ret: u64) {
        let r = &mut self.ranges;
        for (index, pair) in self.by_name.iter().zip(&self.by_address).enumerate() {
            match pair {
                (None, None) => {}
                (Some(o), Some(a)) if o == a => r.equal += 1,
                (Some(o), Some(a)) => {
                    if r.different == 0 {
                        say!(
                            self.host,
                            "UNIFORM RANGE forms differ at a draw: index={index} object form buffer={} offset={} bytes={}, address form buffer={} offset={} bytes={} (draw ret={:x})",
                            o.buffer,
                            o.offset,
                            o.bytes,
                            a.buffer,
                            a.offset,
                            a.bytes,
                            self.host.place(ret)
                        );
                    }
                    r.different += 1;
                }
                _ => r.unpaired += 1,
            }
        }
    }
    fn uniforms(&self) -> String {
        let form = |u: &Option<Uniform>| {
            let Uniform { buffer, offset, bytes } = u.unwrap_or(Uniform { buffer: 0, offset: 0, bytes: 0 });
            format!("{{\"observed\":{},\"buffer\":{buffer},\"offset\":{offset},\"bytes\":{bytes}}}", u.is_some())
        };
        let points = self.by_name.iter().zip(&self.by_address).enumerate().filter(|(_, (o, a))| o.is_some() || a.is_some());
        let points: Vec<_> = points.map(|(i, (o, a))| format!("{{\"index\":{i},\"objectForm\":{},\"addressForm\":{}}}", form(o), form(a))).collect();
        format!("[{}]", points.join(","))
    }
    fn jump(&mut self, target: u64, pass: u32) {
        let known = JUMPS.iter().position(|to| self.host.image + u64::from(*to) == target);
        if let Some(i) = known {
            if self.jumps[i] == 0 {
                say!(self.host, "portable.relift.c06510 original table target={:x} pass={pass}", JUMPS[i]);
            }
            self.jumps[i] += 1;
        }
    }
    fn jumps_receipt(&self) -> String {
        let targets: Vec<_> = JUMPS.iter().zip(self.jumps).map(|(to, n)| format!("{{\"rva\":\"{to:x}\",\"executions\":{n}}}")).collect();
        format!(
            "{{\"functionRva\":\"c06510\",\"tableSiteRva\":\"c0663a\",\"targets\":[{}],\"metadataOnly\":true,\"guestStateModifiedByObserver\":false}}\n",
            targets.join(",")
        )
    }
    fn input_receipt(&self, i: &Input) -> String {
        let (t, p) = (&self.tutorial, &i.pad);
        let text = |bytes: &[u8]| CStr::from_bytes_until_nul(bytes).unwrap_or_default().to_string_lossy().into_owned();
        // The device's own name: whatever it is, the receipt stays JSON.
        let device: Vec<u8> = text(&p.device).bytes().map(|b| if matches!(b, b'"' | b'\\' | 0..32) { b'?' } else { b }).collect();
        let mut out = String::from("{\"seam\":\"original input record of player slot 0 (three button sets, lever words 14/15)\",\"guestStateWrites\":false,");
        let [fixture, play, custom, connected, observed] = [i.battle_fixture, i.play, i.custom_bindings, p.connected, t.observed].map(|v| v != 0);
        // Writing to a text does not fail.
        let _ = write!(
            out,
            "\"battleFixture\":{fixture},\"playSession\":{play},\"customBindings\":{custom},\"frames\":{},\"keyEvents\":{},\"focusLosses\":{},\
             \"leverFrames\":{},\"buttonFrames\":{},\"keyboardFrames\":{},\"gamepadFrames\":{},\
             \"pressEdges\":{{\"attack\":{},\"dash\":{},\"target\":{},\"noblePhantasm\":{},\"camera\":{}}},",
            i.frames,
            i.key_events,
            i.focus_losses,
            i.lever_frames,
            i.button_frames,
            i.keyboard_frames,
            i.pad_frames,
            i.attack,
            i.dash,
            i.target,
            i.noble_phantasm,
            i.camera
        );
        let _ = write!(
            out,
            "\"gamepad\":{{\"backend\":\"{}\",\"device\":\"{}\",\"type\":\"{}\",\"vendor\":{},\"product\":{},\"devicesPresent\":{},\"deviceSwitches\":{},\"polls\":{},\"connects\":{},\"disconnects\":{},\"connectedAtEnd\":{connected}}},",
            if i.gamepad != 0 { text(&p.backend) } else { "none".into() },
            String::from_utf8_lossy(&device),
            text(&p.kind),
            p.vendor,
            p.product,
            p.devices,
            p.switches,
            p.polls,
            p.connects,
            p.disconnects
        );
        let _ = writeln!(
            out,
            "\"tutorial\":{{\"observed\":{observed},\"highestStep\":{},\"lessonsClearedByGame\":{},\"lessonsTimedOut\":{}}}}}",
            t.highest_step, t.cleared, t.timed_out
        );
        out
    }
}
/// `fgo_gamepad_info`
#[repr(C)]
struct Pad {
    polls: u64,
    connects: u64,
    disconnects: u64,
    connected: u32,
    slot: u32,
    backend: [u8; 16],
    device: [u8; 64],
    kind: [u8; 24],
    vendor: u32,
    product: u32,
    devices: u32,
    switches: u64,
}
/// `fgo_witness_input`
#[repr(C)]
pub struct Input {
    battle_fixture: u32,
    play: u32,
    custom_bindings: u32,
    gamepad: u32,
    frames: u64,
    key_events: u64,
    focus_losses: u64,
    lever_frames: u64,
    button_frames: u64,
    keyboard_frames: u64,
    pad_frames: u64,
    attack: u64,
    dash: u64,
    target: u64,
    noble_phantasm: u64,
    camera: u64,
    pad: Pad,
}
/// `fgo_witness_nonlocal`: the jumps out of nested calls, of all threads together.
#[repr(C)]
pub struct Nonlocal {
    threads: u32,
    max_live: u32,
    max_frames: u32,
    statuses: u32,
    captures: u64,
    recaptures: u64,
    jumps: u64,
    jumps_unwinding: u64,
    frames_abandoned: u64,
    cleanups: u64,
    states_unwound: u64,
    cookie_checks: u64,
    pruned: u64,
    rejected: *const u64,
}
impl Nonlocal {
    fn receipt(&self, rejected: &[u64]) -> String {
        let rejected: Vec<_> = rejected.iter().enumerate().skip(1).map(|(i, n)| format!("\"{i}\":{n}")).collect();
        format!(
            "{{\"threadsWithContexts\":{},\"captures\":{},\"recaptures\":{},\"jumps\":{},\"jumpsUnwinding\":{},\"framesAbandoned\":{},\"cleanups\":{},\"statesUnwound\":{},\"cookieChecks\":{},\"contextsPruned\":{},\"maxLiveContexts\":{},\"maxFramesWalked\":{},\"rejected\":{{{}}},\"hostJumpIntoGuestFrames\":false,\"metadataOnly\":true}}\n",
            self.threads,
            self.captures,
            self.recaptures,
            self.jumps,
            self.jumps_unwinding,
            self.frames_abandoned,
            self.cleanups,
            self.states_unwound,
            self.cookie_checks,
            self.pruned,
            self.max_live,
            self.max_frames,
            rejected.join(",")
        )
    }
}

mod ffi {
    use super::*;
    use crate::graphics::stream::Args;

    /// # Safety
    /// Every function here: the witness is null or from `fgo_witness_create` and used by the game's main thread alone; the other
    /// pointers are null or lead to what the header says. The host is null or keeps the header's promises as long as the witness.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_create(host: *const Host) -> *mut Witness {
        // SAFETY: the caller's promise.
        unsafe { host.as_ref() }.map_or(std::ptr::null_mut(), |host| Box::into_raw(Box::new(Witness::new(*host))))
    }
    /// # Safety
    /// See `fgo_witness_create`; not used afterwards.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_destroy(w: *mut Witness) {
        if !w.is_null() {
            // SAFETY: the caller's promise.
            drop(unsafe { Box::from_raw(w) });
        }
    }
    /// One function each, for a witness that is there.
    macro_rules! told {
        ($($name:ident($($arg:ident: $kind:ty),*) => |$w:ident| $do:expr;)*) => {$(
            /// # Safety
            /// See `fgo_witness_create`.
            #[unsafe(no_mangle)]
            unsafe extern "C" fn $name(w: *mut Witness, $($arg: $kind),*) {
                // SAFETY: the caller's promise.
                if let Some($w) = unsafe { w.as_mut() } {
                    $do
                }
            }
        )*};
    }
    told! {
        fgo_witness_lesson(control: u64, uid: u64, frame_time: f32, pass: u32) => |w| w.lesson(control, uid, frame_time, pass);
        fgo_witness_heartbeat(presents: u64, pass: u32) => |w| w.heartbeat(presents, pass);
        fgo_witness_draw(ret: u64) => |w| w.draw(ret);
        fgo_witness_jump(target: u64, pass: u32) => |w| w.jump(target, pass);
        fgo_witness_uniform(index: u32, set: u32, buffer: u32, offset: u64, bytes: u64) => |w| {
            if let Some(point) = w.by_name.get_mut(index as usize) {
                *point = (set != 0).then_some(Uniform { buffer, offset, bytes });
            }
        };
    }
    /// # Safety
    /// See `fgo_witness_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_object(w: *const Witness, uid: u64) -> u64 {
        // SAFETY: the caller's promise.
        unsafe { w.as_ref() }.map_or(0, |w| w.object(uid))
    }
    /// # Safety
    /// See `fgo_witness_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_resources(w: *const Witness, why: *const c_char, pass: u32) {
        // SAFETY: the caller's promise.
        if let Some(w) = unsafe { w.as_ref() } {
            w.resources(&unsafe { CStr::from_ptr(why) }.to_string_lossy(), pass);
        }
    }
    /// # Safety
    /// See `fgo_witness_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_address(w: *mut Witness, a: *const Args, ret: u64) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { w.as_mut() }.is_none_or(|w| w.address(std::array::from_fn(|i| unsafe { (*a).i[i] }), ret)).into()
    }
    /// # Safety
    /// See `fgo_witness_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_tutorial_get(w: *const Witness, out: *mut Tutorial) {
        // SAFETY: the caller's promise.
        if let Some(w) = unsafe { w.as_ref() } {
            unsafe { out.write(w.tutorial) }
        }
    }
    /// # Safety
    /// See `fgo_witness_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_ranges_get(w: *const Witness, out: *mut Ranges) {
        // SAFETY: the caller's promise.
        if let Some(w) = unsafe { w.as_ref() } {
            unsafe { out.write(w.ranges) }
        }
    }
    /// # Safety
    /// See `fgo_witness_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_uniforms(w: *const Witness, out: *mut u8, room: u32) -> u32 {
        // SAFETY: the caller's promise.
        let (text, out) = unsafe { (w.as_ref().map(Witness::uniforms).unwrap_or_default(), std::slice::from_raw_parts_mut(out, room as usize)) };
        crate::blob::put_text(out, text.as_bytes());
        text.len() as u32
    }
    /// # Safety
    /// A text, or null.
    unsafe fn save(path: *const c_char, text: &str) -> u32 {
        // SAFETY: the caller's promise.
        let path = if path.is_null() { return 0 } else { unsafe { CStr::from_ptr(path) } };
        std::fs::write(&*path.to_string_lossy(), text).is_ok().into()
    }
    /// # Safety
    /// See `fgo_witness_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_jumps_write(w: *const Witness, path: *const c_char) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { w.as_ref().map_or(0, |w| save(path, &w.jumps_receipt())) }
    }
    /// # Safety
    /// See `fgo_witness_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_input_write(w: *const Witness, path: *const c_char, i: *const Input) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { w.as_ref().map_or(0, |w| save(path, &w.input_receipt(&*i))) }
    }
    /// # Safety
    /// See `fgo_witness_create`; as many rejections as statuses.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_witness_nonlocal_write(path: *const c_char, n: *const Nonlocal) -> u32 {
        // SAFETY: the caller's promise.
        unsafe { save(path, &(*n).receipt(std::slice::from_raw_parts((*n).rejected, (*n).statuses as usize))) }
    }
}

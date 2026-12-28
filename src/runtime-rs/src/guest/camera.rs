//! The camera of each image (contract: `src/guest/boot/executor/guest_camera.h`): its log, and the camera between two steps of
//! the game, for which the game's own functions make the matrices.
//! Those functions may come back here, or leave by a `longjmp`: nothing is borrowed, and nothing waits to be cleaned up, while
//! they run.
use super::cadence::Cadence;
use crate::vulkan::descriptors::Digits;
use std::{
    cell::{Cell, RefCell},
    ffi::{CStr, CString, c_char, c_void},
    fmt::Write as _,
    fs,
    path::PathBuf,
};

const ROWS: u64 = 8192;
const TUPLES: usize = 64;
/// A camera's record: a word, the camera, its planes, and more. The render takes at most four.
const RECORD: usize = 0x1f8;
const CAMERA: usize = 0xf4;
const PLANES: usize = 0xc0;
const MOST: usize = 4;
/// In a camera: its look-at matrix, that one composed with the lens, and its jitter; in a record: the camera, the planes, the jitter.
const VIEW: usize = 0x34;
const VIEW_BYTES: usize = 0x30;
const COMPOSED: usize = 0xa4;
const COMPOSED_BYTES: usize = 0x40;
const JITTER: usize = 0xec;
const AT_CAMERA: usize = 4;
const AT_PLANES: usize = 0xf8;
const AT_JITTER: usize = 0x1d0;
/// Eye, target and up.
const POSE: usize = 36;

/// In the image: the camera without jitter, and a byte about its cache.
const WORKING: u64 = 0x198_d6f0;
const CACHE: u64 = 0x1cb_27f4;
/// The game's look-at, its composition, and its six planes.
const LOOK_AT: u64 = 0x27_9af0;
const COMPOSE: u64 = 0x27_d820;
const MAKE_PLANES: u64 = 0x68_f0e0;
/// What those that call return to.
const RENDER_RETURN: u64 = 0x27_a674;
const PLANES_RETURN: u64 = 0x68_f85d;
const MADE_NORMAL: u64 = 0x69_1a76;
const MADE_CONFIGURED: u64 = 0x68_f5b4;
const CONFIGURED_RETURN: u64 = 0x69_1afc;
const WORKING_RETURN: u64 = 0x69_1ac0;
const WORKING_CONFIGURED_RETURN: u64 = 0x69_1b61;
/// The jump to a display callback, and what its two callers return to.
const DISPLAY_JUMP: u32 = 0x3c_635d;
const DISPLAY_RETURN: u64 = 0x3c_6360;
const POST_DISPLAY_RETURN: u64 = 0x3c_6550;

/// On the unused stack: the camera, its planes and the camera without jitter, in so many bytes.
const SCRATCH: usize = 0x400;
const S_CAMERA: usize = 0x40;
const S_PLANES: usize = 0x180;
const S_WORKING: usize = 0x280;

/// `fgo_camera_host`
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
    call: unsafe extern "C" fn(*mut c_void, u64, u64, *const [u64; 4], u32, *const u32) -> u64,
    cadence: *mut Cadence,
    flags: u32,
}
impl Host {
    /// Pieces of at most 16 bytes, as the host reads them.
    fn read(&self, at: u64, to: &mut [u8]) -> bool {
        (at..).step_by(16).zip(to.chunks_mut(16)).all(|(at, piece)| {
            // SAFETY: the host's function; it writes that many bytes, or none.
            unsafe { (self.read)(at, piece.as_mut_ptr().cast(), piece.len() as u32) != 0 }
        })
    }
    fn long(&self, at: u64) -> Option<u64> {
        let mut bytes = [0; 8];
        self.read(at, &mut bytes).then(|| u64::from_le_bytes(bytes))
    }
    /// How far an address of the game's code or data is into the image, if it is in it.
    fn rva(&self, at: u64) -> Option<u32> {
        at.checked_sub(self.image).filter(|rva| *rva < self.image_bytes).map(|rva| rva as u32)
    }
    /// How much of the stack is above an address, if it is in it.
    fn above(&self, at: u64, stack: u64) -> Option<u64> {
        let end = stack.checked_add(self.stack_bytes)?;
        if at < stack { None } else { end.checked_sub(at) }
    }
    /// Where a function that is about to run returns to.
    fn caller(&self, sp: u64, stack: u64, room: u64) -> Option<u64> {
        self.above(sp, stack).filter(|above| *above >= room)?;
        self.long(sp)?.checked_sub(self.image)
    }
}
/// `fgo_camera_moment`
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Moment {
    controls: u64,
    renders: u64,
    presents: u64,
    counted: u32,
    mode_observed: u32,
    mode: u32,
    sub_mode: u32,
}
/// `fgo_camera_place`
#[repr(C)]
pub struct Place {
    sp: u64,
    stack: u64,
    in_render: u32,
    unused: u32,
    make: u64,
    configure: u64,
}

fn number(bytes: &[u8], at: usize) -> f32 {
    f32::from_le_bytes(std::array::from_fn(|k| bytes[at + k]))
}
fn numbers<const N: usize>(bytes: &[u8], at: usize) -> [f32; N] {
    std::array::from_fn(|k| number(bytes, at + 4 * k))
}
fn finite(bytes: &[u8]) -> bool {
    bytes.as_chunks::<4>().0.iter().all(|n| f32::from_le_bytes(*n).is_finite())
}
/// None if one of the numbers is not finite. Both zeros count as one.
fn hash(bytes: &[u8]) -> Option<u64> {
    bytes.as_chunks::<4>().0.iter().try_fold(0xcbf2_9ce4_8422_2325, |h: u64, n| {
        let value = f32::from_le_bytes(*n);
        let bits = if u32::from_le_bytes(*n) << 1 == 0 { 0 } else { value.to_bits() };
        value.is_finite().then(|| bits.to_le_bytes().iter().fold(h, |h, b| (h ^ u64::from(*b)).wrapping_mul(0x100_0000_01b3)))
    })
}

/// How a camera's record was made; the numbers are the log's.
#[derive(Clone, Copy)]
enum Making {
    Normal = 1,
    Configured = 2,
}
/// The planes of a camera, as they were asked for in a render.
#[derive(Clone, Copy)]
struct Asked {
    camera: u64,
    scalar: u32,
    making: Making,
}
#[derive(Default)]
struct Planes {
    pending: Vec<Asked>,
    considered: u64,
    rejected: u64,
    normal: u64,
    configured: u64,
    working: u64,
    working_configured: u64,
    overflow: u64,
    matched: u64,
    unmatched: u64,
    working_invalid: u64,
}
struct Tuple {
    site: u32,
    table: u32,
    target: u32,
    calls: u64,
    /// The control passes and renders at the first call and the last.
    first: [u64; 2],
    last: [u64; 2],
}
#[derive(Default)]
struct Callbacks {
    displays: u64,
    post_displays: u64,
    considered: u64,
    rejected: u64,
    overflow: u64,
    tuples: Vec<Tuple>,
}
#[derive(Default)]
struct Test {
    /// By how the record was made.
    tested: [u64; 2],
    last_control: [u64; 2],
    no_room: u64,
    not_finite: u64,
    /// The same as the game had: view, composed, planes; view and composed without jitter; the bytes around; all of it.
    same: [u64; 7],
}
struct Row {
    number: u64,
    at: u64,
    controls: u64,
    renders: u64,
    moment: Moment,
    view: u32,
    views: u32,
    /// Of the camera's 13 numbers of place and lens, and of its look-at matrix; of that one as the image then has it.
    hashes: [u64; 2],
    shown: u64,
    camera_jitter: [f32; 2],
    record_jitter: [f32; 2],
    working_jitter: [f32; 2],
    asked: Option<Asked>,
    /// Whether the camera without jitter has the same numbers, and the same matrix.
    same: [bool; 2],
    cached: bool,
    extra: bool,
    between: bool,
    alpha: f32,
    eye: [f32; 3],
    first_eye: [f32; 3],
}
#[derive(Default)]
struct Log {
    considered: u64,
    rejected: u64,
    invalid: u64,
    rows: u64,
    renders: u64,
    failed: bool,
    /// The last ones; the oldest is overwritten.
    ring: Vec<Row>,
    planes: Planes,
    callbacks: Callbacks,
    test: Test,
    text: CString,
}
/// `fgo_camera`
pub struct Cameras {
    host: Host,
    file: PathBuf,
    on: bool,
    tests: bool,
    finished: Cell<bool>,
    /// The game's functions run for the test: they are not counted.
    testing: Cell<bool>,
    log: RefCell<Log>,
}

const HEAD: &str = "sample\tt_ms\tcontrols\trenders\tpresent_before\tview\tviews\tcamera_input_hash\tview_hash\tcamera_jitter_x\tcamera_jitter_y\trecord_jitter_x\trecord_jitter_y\tmode_observed\tmode_main\tmode_sub\tfrustum_observed\tfrustum_scalar_bits\tfrustum_r9b\tworking_inputs_match\tworking_view_match\tworking_jitter_x\tworking_jitter_y\tcache_bit\tconstruction\textra_render\tinterpolated\tpresented_view_hash\teye_x\teye_y\teye_z\talpha\torig_eye_x\torig_eye_y\torig_eye_z\n";

impl Planes {
    fn ask(&mut self, host: &Host, place: &Place, camera: u64, planes: u64, scalar: u32, flag: u32) {
        self.considered += 1;
        let right = place.in_render != 0 && f32::from_bits(scalar).is_finite() && flag == 0;
        let room = host.above(planes, place.stack).is_some_and(|above| above >= PLANES as u64);
        let maker = (right && room && host.above(place.make, place.stack).is_some_and(|above| above >= 8))
            .then(|| host.caller(place.sp, place.stack, 8))
            .flatten()
            .filter(|from| *from == PLANES_RETURN)
            .and_then(|_| host.caller(place.make, place.stack, 8));
        let making = match maker {
            Some(from @ (WORKING_RETURN | WORKING_CONFIGURED_RETURN)) if camera == host.image + WORKING => {
                *(if from == WORKING_RETURN { &mut self.working } else { &mut self.working_configured }) += 1;
                return;
            }
            Some(MADE_NORMAL) => {
                self.normal += 1;
                Some(Making::Normal)
            }
            Some(MADE_CONFIGURED) if host.caller(place.configure, place.stack, 8) == Some(CONFIGURED_RETURN) => {
                self.configured += 1;
                Some(Making::Configured)
            }
            _ => None,
        };
        let in_place = host.above(camera, place.stack).is_some_and(|above| above >= (CAMERA + PLANES) as u64) && planes == camera + CAMERA as u64;
        let Some(making) = making.filter(|_| in_place) else {
            self.rejected += 1;
            return;
        };
        if self.pending.len() == MOST {
            self.overflow += 1;
        } else {
            self.pending.push(Asked { camera, scalar, making });
        }
    }
}
/// Where the callback is in its object's table.
const fn slot(site: u32) -> u64 {
    if site == DISPLAY_JUMP { 0x40 } else { 0x38 }
}
impl Callbacks {
    fn call(&mut self, host: &Host, caller: Option<u64>, table: u64, target: u64, site: u32, moment: &Moment) {
        self.considered += 1;
        let from = if site == DISPLAY_JUMP { DISPLAY_RETURN } else { POST_DISPLAY_RETURN };
        let slot = slot(site);
        let place = host.rva(table).zip(host.rva(target)).filter(|(rva, _)| host.image_bytes - u64::from(*rva) >= slot + 8);
        let Some((rva, to)) = place.filter(|_| caller == Some(from)) else {
            self.rejected += 1;
            return;
        };
        let now = [moment.controls, moment.renders];
        let known = self.tuples.iter().position(|t| (t.site, t.table, t.target) == (site, rva, to));
        let index = known.unwrap_or(self.tuples.len());
        if known.is_none() {
            if index == TUPLES {
                self.overflow += 1;
                return;
            }
            /* the image does not change: its table is looked at once, and the object behind it never */
            // SAFETY: the host's function, which only asks the system.
            if unsafe { (host.read_only)(table + slot, 8) } == 0 || host.long(table + slot) != Some(target) {
                self.rejected += 1;
                return;
            }
            self.tuples.push(Tuple { site, table: rva, target: to, calls: 0, first: now, last: now });
        }
        self.tuples[index].calls += 1;
        self.tuples[index].last = now;
    }
}
impl Test {
    /// Up to 32 for each way of making a record, 30 steps apart.
    fn due(&self, making: Making, control: u64) -> bool {
        let k = making as usize - 1;
        self.tested[k] == 0 || self.tested[k] < 32 && control.wrapping_sub(self.last_control[k]) >= 30
    }
}

impl Cameras {
    /// # Safety
    /// The host is as the header says, and its cadence stays.
    unsafe fn new(host: &Host) -> Self {
        // SAFETY: the caller's.
        let directory = unsafe { CStr::from_ptr(host.directory) }.to_string_lossy().into_owned();
        let on = host.flags & 1 != 0;
        Self {
            host: *host,
            file: PathBuf::from(directory).join("timing-cameras.tsv"),
            on,
            tests: on && host.flags & 2 != 0,
            finished: Cell::new(false),
            testing: Cell::new(false),
            log: RefCell::default(),
        }
    }
    /// The log, while it is written.
    fn counting(&self) -> Option<std::cell::RefMut<'_, Log>> {
        (self.on && !self.finished.get() && !self.testing.get()).then(|| self.log.borrow_mut())
    }
    /// What the cadence is at.
    fn pace(&self) -> &Cadence {
        // SAFETY: the host's, which this thread alone uses; the reference is not kept over a call.
        unsafe { &*self.host.cadence }
    }
    /// The unused stack that the matrices are made on, if there is enough of it.
    fn scratch(&self, place: &Place) -> Option<u64> {
        self.host.above(place.sp, place.stack)?;
        (place.sp - place.stack >= 0x10000).then(|| (place.sp - 0x2000) & !15)
    }
    /// The game's own functions make the matrices of the two cameras at `scratch`. Whether both are good.
    ///
    /// # Safety
    /// `scratch` is unused stack with two cameras on it, `user` is for the host. Nothing is borrowed here.
    unsafe fn make(&self, user: *mut c_void, scratch: u64, scalar: u32) -> bool {
        let [camera, planes, working] = [S_CAMERA, S_PLANES, S_WORKING].map(|at| scratch + at as u64);
        let call = |rva, arguments: [u64; 4], count, scalar: Option<&u32>| {
            let scalar = scalar.map_or(std::ptr::null(), std::ptr::from_ref);
            // SAFETY: the caller's; the game's functions as the game calls them.
            unsafe { (self.host.call)(user, rva, scratch - 0x100, &arguments, count, scalar) }
        };
        let look_at = |c: u64, scalar| call(LOOK_AT, [c + VIEW as u64, c, c + 0xc, c + 0x18], 4, scalar) & 0xff != 0;
        let compose = |c: u64, scalar| call(COMPOSE, [c + COMPOSED as u64, c + 0x64, c + VIEW as u64, 0], 3, scalar);
        let good = look_at(camera, None);
        compose(camera, None);
        call(MAKE_PLANES, [camera, planes, 0, 0], 4, Some(&scalar));
        let working_good = look_at(working, Some(&scalar));
        compose(working, Some(&scalar));
        good && working_good
    }
    /// An experiment: the same matrices from the same camera. Nothing is put anywhere.
    ///
    /// # Safety
    /// As `install`.
    unsafe fn test(&self, user: *mut c_void, place: &Place, record: &[u8; RECORD], working: &[u8; CAMERA], asked: Asked, control: u64) {
        let scratch = self.scratch(place);
        {
            let test = &mut self.log.borrow_mut().test;
            if !test.due(asked.making, control) {
                return;
            }
            if scratch.is_none() {
                test.no_room += 1;
                return;
            }
            test.tested[asked.making as usize - 1] += 1;
            test.last_control[asked.making as usize - 1] = control;
        }
        let at = scratch.unwrap_or_default();
        const FILL: u8 = 0xa5;
        let mut made = [FILL; SCRATCH];
        made[S_CAMERA..][..CAMERA].copy_from_slice(&record[AT_CAMERA..][..CAMERA]);
        made[S_WORKING..][..CAMERA].copy_from_slice(working);
        // SAFETY: unused stack of this thread, as `scratch` found; the game's functions write there too.
        let good = unsafe {
            (at as *mut [u8; SCRATCH]).write_unaligned(made);
            self.testing.set(true);
            let good = self.make(user, at, asked.scalar);
            self.testing.set(false);
            made = (at as *const [u8; SCRATCH]).read_unaligned();
            good
        };
        let (camera, planes, plain) = (&made[S_CAMERA..][..CAMERA], &made[S_PLANES..][..PLANES], &made[S_WORKING..][..CAMERA]);
        let good = good && [camera, planes, plain].iter().all(|bytes| finite(bytes));
        let around = [0..S_CAMERA, S_CAMERA + CAMERA..S_PLANES, S_PLANES + PLANES..S_WORKING, S_WORKING + CAMERA..SCRATCH];
        let untouched = around.into_iter().all(|part| made[part].iter().all(|b| *b == FILL));
        let had = &record[AT_CAMERA..][..CAMERA];
        let (view, composed) = (VIEW..VIEW + VIEW_BYTES, COMPOSED..COMPOSED + COMPOSED_BYTES);
        let same_planes = planes == &record[AT_PLANES..][..PLANES];
        let same = [
            camera[view.clone()] == had[view.clone()],
            camera[composed.clone()] == had[composed.clone()],
            same_planes,
            plain[view.clone()] == working[view],
            plain[composed.clone()] == working[composed],
            untouched,
            good && untouched && camera == had && plain == working && same_planes,
        ];
        let test = &mut self.log.borrow_mut().test;
        test.not_finite += u64::from(!good);
        test.same.iter_mut().zip(same).for_each(|(count, same)| *count += u64::from(same));
    }
    /// In an image between two steps, puts the camera between them where the render takes it from. Whether it did.
    ///
    /// # Safety
    /// As `install`; the record is at `to`.
    unsafe fn between(&self, user: *mut c_void, place: &Place, record: &[u8; RECORD], working: &[u8; CAMERA], scalar: u32, to: u64) -> bool {
        // SAFETY: the cadence is the host's, which this thread alone uses.
        let Some(pose) = (unsafe { (*self.host.cadence).camera(numbers(record, AT_CAMERA)) }) else { return false };
        let Some(at) = self.scratch(place) else { return false };
        let mut cameras: [[u8; CAMERA]; 2] = [std::array::from_fn(|k| record[AT_CAMERA + k]), *working];
        for camera in &mut cameras {
            camera[..POSE].as_chunks_mut::<4>().0.iter_mut().zip(pose).for_each(|(to, n)| *to = n.to_le_bytes());
        }
        // SAFETY: unused stack of this thread, as `scratch` found; then the record and the camera without jitter, which the
        // render that this call belongs to takes next.
        unsafe {
            ((at as usize + S_CAMERA) as *mut [u8; CAMERA]).write_unaligned(cameras[0]);
            ((at as usize + S_WORKING) as *mut [u8; CAMERA]).write_unaligned(cameras[1]);
            if !self.make(user, at, scalar) {
                return false;
            }
            let copy = |from: usize, to: u64, bytes| std::ptr::copy_nonoverlapping((at as usize + from) as *const u8, to as *mut u8, bytes);
            copy(S_CAMERA, to + AT_CAMERA as u64, CAMERA);
            copy(S_PLANES, to + AT_PLANES as u64, PLANES);
            copy(S_WORKING, self.host.image + WORKING, CAMERA);
            (*self.host.cadence).camera_interpolations += 1;
        }
        true
    }
    /// The records that the render is about to take, if this is that call.
    fn records(&self, place: &Place, at: u64, count: u32) -> bool {
        let host = &self.host;
        let room = host.above(at, place.stack).is_some_and(|above| u64::from(count) * RECORD as u64 <= above);
        place.in_render != 0
            && host.caller(place.sp, place.stack, 0x68) == Some(RENDER_RETURN)
            && at == place.sp + 0x68
            && (1..=MOST as u32).contains(&count)
            && room
    }
    /// # Safety
    /// The game's thread, about to take the records: its stack below `place.sp` is unused. `user` is for the host.
    unsafe fn install(&self, user: *mut c_void, place: &Place, at: u64, count: u32, moment: &Moment) {
        let Some(mut log) = self.counting() else { return };
        log.considered += 1;
        if !self.records(place, at, count) {
            log.rejected += 1;
            return;
        }
        let host = &self.host;
        let mut records = [[0; RECORD]; MOST];
        let records = &mut records[..count as usize];
        if !host.read(at, records.as_flattened_mut()) {
            log.invalid += 1;
            return;
        }
        // SAFETY: the host's function, which only reads the clock.
        let now = unsafe { (host.now)() };
        let mut working = [0; CAMERA];
        let plain = host
            .read(host.image + WORKING, &mut working)
            .then(|| finite(&working[JITTER..]).then_some([hash(&working[..VIEW])?, hash(&working[VIEW..][..VIEW_BYTES])?]))
            .flatten();
        log.planes.working_invalid += u64::from(plain.is_none());
        drop(log);
        for (index, record) in records.iter().enumerate() {
            let camera = &record[AT_CAMERA..][..CAMERA];
            let place_of = at + (index * RECORD) as u64;
            let hashes = hash(&camera[..VIEW]).zip(hash(&camera[VIEW..][..VIEW_BYTES]));
            let right = hashes.filter(|_| finite(&camera[JITTER..]) && finite(&record[AT_JITTER..][..8]));
            let mut log = self.log.borrow_mut();
            let Some((pose, view)) = right else {
                log.invalid += 1;
                continue;
            };
            let asked = log.planes.pending.iter().find(|asked| asked.camera == place_of + AT_CAMERA as u64).copied();
            *(if asked.is_some() { &mut log.planes.matched } else { &mut log.planes.unmatched }) += 1;
            drop(log);
            let same = plain.map_or([false; 2], |[p, v]| [p == pose, v == view]);
            let mut bit = [0];
            host.read(host.image + CACHE, &mut bit);
            let mut between = false;
            if let Some(asked) = asked
                && plain.is_some()
                && count == 1
            {
                // SAFETY: the caller's; nothing is borrowed.
                unsafe {
                    if self.tests && same == [true; 2] {
                        self.test(user, place, record, &working, asked, moment.controls);
                    }
                    between = self.between(user, place, record, &working, asked.scalar, place_of);
                }
            }
            let mut used = [0; VIEW + VIEW_BYTES];
            let shown = host.read(place_of + AT_CAMERA as u64, &mut used);
            let pace = self.pace();
            let extra = pace.between_steps();
            let mut log = self.log.borrow_mut();
            log.rows += 1;
            let row = Row {
                number: log.rows,
                at: now,
                controls: if moment.counted != 0 { moment.controls } else { pace.controls_run },
                renders: if moment.counted != 0 { moment.renders } else { log.renders },
                moment: *moment,
                view: index as u32,
                views: count,
                hashes: [pose, view],
                shown: if shown { hash(&used[VIEW..]).unwrap_or(0) } else { 0 },
                camera_jitter: numbers(camera, JITTER),
                record_jitter: numbers(record, AT_JITTER),
                working_jitter: if plain.is_some() { numbers(&working, JITTER) } else { [0.0; 2] },
                asked,
                same,
                cached: bit[0] & 1 != 0,
                extra,
                between,
                alpha: if extra { pace.current_alpha as f32 } else { 0.0 },
                eye: if shown { numbers(&used, 0) } else { [0.0; 3] },
                first_eye: numbers(camera, 0),
            };
            if log.ring.len() < ROWS as usize {
                log.ring.push(row);
            } else {
                let oldest = ((row.number - 1) % ROWS) as usize;
                log.ring[oldest] = row;
            }
        }
    }
    fn finish(&self) {
        if !self.on || self.finished.replace(true) {
            return;
        }
        let log = &mut *self.log.borrow_mut();
        if log.rows != 0 {
            let mut text = HEAD.to_owned();
            let first = log.rows.saturating_sub(ROWS);
            (first..log.rows).for_each(|k| log.ring[(k % ROWS) as usize].write(&mut text, &self.host));
            log.failed = fs::write(&self.file, text).is_err();
        }
        log.ring = Vec::new();
    }
}
impl Row {
    fn write(&self, f: &mut String, host: &Host) {
        let m = &self.moment;
        let floats = |f: &mut String, numbers: &[f32]| numbers.iter().for_each(|n| _ = write!(f, "\t{}", Digits((*n).into(), 9)));
        let ms = self.at.wrapping_sub(host.origin) as i64 as f64 * 1000.0 / host.hz as f64;
        let [pose, view] = self.hashes;
        _ = write!(f, "{}\t{ms:.6}\t{}\t{}\t{}\t{}\t{}\t", self.number, self.controls, self.renders, m.presents, self.view, self.views);
        _ = write!(f, "{pose:016x}\t{view:016x}");
        floats(f, &self.camera_jitter);
        floats(f, &self.record_jitter);
        let (scalar, making) = self.asked.map_or((0, 0), |a| (a.scalar, a.making as u32));
        /* the call's flag is 0 in all that are kept */
        _ = write!(f, "\t{}\t{}\t{}\t{}\t{scalar:08x}\t0", m.mode_observed, m.mode, m.sub_mode, u32::from(self.asked.is_some()));
        _ = write!(f, "\t{}\t{}", u32::from(self.same[0]), u32::from(self.same[1]));
        floats(f, &self.working_jitter);
        _ = write!(f, "\t{}\t{making}\t{}\t{}\t{:016x}", u32::from(self.cached), u32::from(self.extra), u32::from(self.between), self.shown);
        floats(f, &self.eye);
        _ = write!(f, "\t{:.6}", self.alpha);
        floats(f, &self.first_eye);
        f.push('\n');
    }
}

impl Cameras {
    fn report(&self, part: u32) -> *const c_char {
        let log = &mut *self.log.borrow_mut();
        let text = if part == 0 { log.text(self.on) } else { log.test.text(self.tests) };
        log.text = CString::new(text).unwrap_or_default();
        log.text.as_ptr()
    }
}
impl Test {
    fn text(&self, on: bool) -> String {
        let Self { tested: [normal, configured], no_room, not_finite, same: [view, composed, planes, plain_view, plain_composed, untouched, all], .. } = self;
        let wrote = normal + configured != 0;
        let mut f = format!(
            r#"{{"enabled":{on},"experiment":"alpha1 original look-at/composition/frustum calls in owned unused stack scratch; no installation","guestScratchWrites":{wrote},"guestCameraWrites":false,"cadenceChanged":false,"boundPerConstruction":32,"#
        );
        _ = write!(
            f,
            r#""normalTests":{normal},"configuredTests":{configured},"stackRejected":{no_room},"invalidMath":{not_finite},"viewEqual":{view},"composedEqual":{composed},"derivedEqual":{planes},"workingViewEqual":{plain_view},"workingComposedEqual":{plain_composed},"canariesEqual":{untouched},"allBytesEqual":{all}}}"#
        );
        f
    }
}
impl Log {
    fn text(&self, on: bool) -> String {
        let Self { considered, rejected, invalid, rows, failed, planes: p, callbacks: c, test, .. } = self;
        let (wrote, overwritten) = (test.tested != [0; 2], rows.saturating_sub(ROWS));
        let mut f =
            format!(r#"{{"schema":"fgoac.camera-timing/1","enabled":{on},"guestStateWrites":{wrote},"guestCameraWrites":false,"cadenceChanged":false,"#);
        f.push_str(r#""callerRva":"27a394","sampleRva":"c04010","source":"validated owner guest stack; 13 finite pose/lens inputs and 12 affine-view floats; signed zero canonicalized; jitter excluded from hashes","#);
        _ = write!(
            f,
            r#""log":"timing-cameras.tsv","ringRows":{ROWS},"callsConsidered":{considered},"callsRejected":{rejected},"invalidSamples":{invalid},"samples":{rows},"overwrittenRows":{overwritten},"jitterIndexKnown":false,"modelPoseKnown":false,"uniqueAnimationFramesPerSecond":null,"allocationFailed":false,"ioFailed":{failed}"#
        );
        _ = write!(
            f,
            r#","callbacks":{{"managerDisplayEntries":{},"managerPostDisplayEntries":{},"callsConsidered":{},"rejected":{},"overflow":{},"tupleBound":{TUPLES},"tuples":["#,
            c.displays, c.post_displays, c.considered, c.rejected, c.overflow
        );
        for (k, Tuple { site, table, target, calls, first, last }) in c.tuples.iter().enumerate() {
            let comma = if k == 0 { "" } else { "," };
            _ = write!(
                f,
                r#"{comma}{{"siteRva":"{site:x}","slot":{},"vtableRva":"{table:x}","targetRva":"{target:x}","calls":{calls},"firstControl":{},"lastControl":{},"firstRender":{},"lastRender":{}}}"#,
                slot(*site),
                first[0],
                last[0],
                first[1],
                last[1]
            );
        }
        f.push_str(r#"]},"frustumArguments":{"helperRva":"68f0e0","returnRva":"68f85d","scalarRegister":"XMM2.low32","constructionLegend":"1=normal691a76;2=configured68f5b4 within691afc","#);
        _ = write!(
            f,
            r#""callsConsidered":{},"rejected":{},"normalMainRecords":{},"configuredMainRecords":{},"zeroJitterWorkingRecords":{},"configuredZeroJitterWorkingRecords":{},"#,
            p.considered, p.rejected, p.normal, p.configured, p.working, p.working_configured
        );
        _ = write!(
            f,
            r#""overflow":{},"matchedAtInstall":{},"unmatchedAtInstall":{},"invalidWorkingCameras":{}}}}}"#,
            p.overflow, p.matched, p.unmatched, p.working_invalid
        );
        f
    }
}

/// The C functions of the header.
///
/// # Safety
/// As it says: what `fgo_camera_create` gave, on the session's thread.
mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_camera_create(host: &Host) -> *mut Cameras {
        // SAFETY: see the module.
        Box::into_raw(Box::new(unsafe { Cameras::new(host) }))
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_camera_destroy(it: *mut Cameras) {
        if !it.is_null() {
            // SAFETY: see the module.
            drop(unsafe { Box::from_raw(it) });
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_camera_render(it: &Cameras) {
        if let Some(mut log) = it.counting() {
            log.renders += 1;
            log.planes.pending.clear();
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_camera_display(it: &Cameras, post: u32) {
        if let Some(mut log) = it.counting() {
            let c = &mut log.callbacks;
            *(if post == 0 { &mut c.displays } else { &mut c.post_displays }) += 1;
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_camera_frustum(it: &Cameras, place: &Place, camera: u64, planes: u64, scalar: u32, flag: u32) {
        if let Some(mut log) = it.counting() {
            log.planes.ask(&it.host, place, camera, planes, scalar, flag);
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_camera_install(it: &Cameras, user: *mut c_void, place: &Place, records: u64, count: u32, moment: &Moment) {
        // SAFETY: see the module.
        unsafe { it.install(user, place, records, count, moment) }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_camera_callback(it: &Cameras, sp: u64, stack: u64, table: u64, target: u64, site: u32, moment: &Moment) {
        if it.on && !it.finished.get() {
            let caller = it.host.caller(sp, stack, 8);
            it.log.borrow_mut().callbacks.call(&it.host, caller, table, target, site, moment);
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_camera_finish(it: &Cameras) {
        it.finish();
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_camera_report(it: &Cameras, part: u32) -> *const c_char {
        it.report(part)
    }
}

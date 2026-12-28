//! The output device of the game's sound engine (contract: `src/guest/boot/executor/guest_sound.h`).
//!
//! The engine decodes and mixes by itself, and hands the finished sound to the four interfaces of Windows' audio system that
//! are here, over `audio_output`: each time its event is signalled it takes the whole buffer, fills it and gives it back.
//! There is one format, one length of a period, and every call that the engine does not make answers "not implemented".
use super::eh::machine::{Cpu, Machine, R8, R9, RAX, RCX, RDX};
use crate::{
    Status,
    audio_output::{Desc, Format, Output, Stats, ffi::*},
};
use std::{
    ffi::{CStr, CString, c_char, c_void},
    fmt::Arguments,
    ptr::{null, null_mut},
    sync::{
        Mutex, MutexGuard, PoisonError,
        atomic::{AtomicU64, Ordering::Relaxed},
    },
};

const NONE: u32 = 0;
const DEVICE: u32 = 1;
const REAR: u32 = 0;
const FRONT: u32 = 1;
const CALLS: usize = 18;

/* the answers of Windows */
const OK: u32 = 0;
const NOT_IMPLEMENTED: u32 = 0x8000_4001;
const NO_INTERFACE: u32 = 0x8000_4002;
const NULL_POINTER: u32 = 0x8000_4003;
const FAILED: u32 = 0x8000_4005;
const INVALID_ARGUMENT: u32 = 0x8007_0057;
const NOT_INITIALIZED: u32 = 0x8889_0001;
const ALREADY_INITIALIZED: u32 = 0x8889_0002;
const BUFFER_TOO_LARGE: u32 = 0x8889_0006;
const UNSUPPORTED_FORMAT: u32 = 0x8889_0008;
/// `IAudioClient` and `IAudioRenderClient`
const CLIENT: [u8; 16] = [0x4c, 0xad, 0xb9, 0x1c, 0xfa, 0xdb, 0x32, 0x4c, 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2];
const RENDER: [u8; 16] = [0xfc, 0xac, 0x94, 0xf2, 0x46, 0x31, 0x83, 0x44, 0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2];

/* what the engine mixes */
const CHANNELS: u16 = 4;
const RATE: u32 = 44100;
const BITS: u16 = 16;
const FRAME_BYTES: u16 = 8;
/// `WAVE_FORMAT_EXTENSIBLE`, and how many bytes follow the first part of one.
const EXTENSIBLE: u16 = 0xfffe;
const EXTENSION: u16 = 0x16;
/// The first half of the kind of the samples, `KSDATAFORMAT_SUBTYPE_PCM`.
const PCM: [u32; 2] = [1, 0x0010_0000];
/// 10 ms, in units of 100 ns.
const PERIOD: u64 = 100_000;
/// The engine waits for an event: `AUDCLNT_STREAMFLAGS_EVENTCALLBACK`.
const BY_EVENT: u32 = 0x40000;
/// `AUDCLNT_BUFFERFLAGS_SILENT`
const SILENT: u32 = 2;

/// `WAVEFORMATEXTENSIBLE`
#[repr(C)]
struct Wave {
    tag: u16,
    channels: u16,
    rate: u32,
    bytes_per_second: u32,
    frame_bytes: u16,
    bits: u16,
    extension: u16,
    valid_bits: u16,
    speakers: u32,
    kind: [u32; 4],
}
static WAVE: Wave = Wave {
    tag: EXTENSIBLE,
    channels: CHANNELS,
    rate: RATE,
    bytes_per_second: RATE * FRAME_BYTES as u32,
    frame_bytes: FRAME_BYTES,
    bits: BITS,
    extension: EXTENSION,
    valid_bits: BITS,
    speakers: 0x33, /* front and back, left and right */
    kind: [PCM[0], PCM[1], 0xaa00_0080, 0x719b_3800],
};

/// `fgo_guest_sound_setup`
#[repr(C)]
pub struct Setup {
    mode: *const c_char,
    pair: *const c_char,
    volume: *const c_char,
    capture: *const c_char,
    capture_path: *const c_char,
    play: u32,
    zero: u32,
    log: unsafe extern "C" fn(*const c_char, u32),
    signal: unsafe extern "C" fn(u64),
    address: [u64; CALLS],
}
/// `fgo_guest_sound_summary`
#[repr(C)]
pub struct Summary {
    initialized: u32,
    backend: u32,
    period_frames: u32,
    unsupported: u32,
    refused: u64,
    output: Stats,
}

struct State {
    backend: u32,
    volume: u32,
    fell_back: bool,
    initialized: bool,
    /// Null: not opened yet, or closed.
    output: *mut Output,
    frames: u32,
    /// What the engine fills, a period long.
    period: Vec<[u128; 1]>,
    taken: u64,
    released: u64,
    refused: u64,
}
/// An interface as the game sees it: the address of its functions.
#[repr(C)]
struct Interface(*const u64);
/// `fgo_guest_sound`
pub struct Sound {
    enumerator: Interface,
    device: Interface,
    client: Interface,
    render: Interface,
    log: unsafe extern "C" fn(*const c_char, u32),
    signal: unsafe extern "C" fn(u64),
    capture_path: CString,
    capture_seconds: u32,
    pair: u32,
    unsupported: AtomicU64,
    /// The engine's event for "a period is wanted"; asked by the output's own thread.
    event: AtomicU64,
    state: Mutex<State>,
}
// SAFETY: the tables behind the interfaces never change, the output is for any thread, and so are the two functions.
unsafe impl Sync for Sound {}

/// # Safety
/// Null, or a text that stays for as long as the result is used.
unsafe fn text<'a>(at: *const c_char) -> Option<&'a str> {
    // SAFETY: the caller's.
    if at.is_null() { None } else { unsafe { CStr::from_ptr(at) }.to_str().ok() }
}
/// As `strtol` reads it, up to `most`.
fn number(text: Option<&str>, otherwise: u32, most: u32) -> u32 {
    let Some(text) = text else { return otherwise };
    let text = text.trim_start();
    let digits = text.strip_prefix('+').unwrap_or(text);
    digits.bytes().take_while(u8::is_ascii_digit).fold(0u32, |n, d| n.saturating_mul(10).saturating_add(u32::from(d - b'0'))).min(most)
}
impl Sound {
    fn new(s: &Setup) -> Self {
        // SAFETY: the promise of `fgo_guest_sound_create`: null or texts.
        let [mode, pair, volume, capture] = [s.mode, s.pair, s.volume, s.capture].map(|p| unsafe { text(p) });
        let device = mode.map_or(s.play != 0, |mode| mode == "device");
        /* the first three of each table are IUnknown's, and what nobody calls answers so */
        let table = |methods: &[(usize, usize)]| {
            let mut table = [s.address[0]; 16];
            table[..3].copy_from_slice(&s.address[1..4]);
            methods.iter().for_each(|&(at, call)| table[at] = s.address[call]);
            Interface(Box::leak(Box::new(table)).as_ptr()) /* stays, as the game's interfaces do */
        };
        Self {
            enumerator: table(&[(4, 4)]),
            device: table(&[(3, 5)]),
            client: table(&[(3, 6), (4, 7), (6, 8), (7, 9), (8, 10), (9, 11), (10, 12), (11, 13), (13, 14), (14, 15)]),
            render: table(&[(3, 16), (4, 17)]),
            log: s.log,
            signal: s.signal,
            // SAFETY: the same: a text.
            capture_path: unsafe { CStr::from_ptr(s.capture_path) }.to_owned(),
            capture_seconds: number(capture, 0, 3600),
            pair: if pair == Some("rear") { REAR } else { FRONT },
            unsupported: AtomicU64::new(0),
            event: AtomicU64::new(0),
            state: Mutex::new(State {
                backend: if device { DEVICE } else { NONE },
                volume: number(volume, 100, 100),
                fell_back: false,
                initialized: false,
                output: null_mut(),
                frames: 0,
                period: Vec::new(),
                taken: 0,
                released: 0,
                refused: 0,
            }),
        }
    }
    fn state(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(PoisonError::into_inner)
    }
    fn opened(&self) -> Result<MutexGuard<'_, State>, u32> {
        Some(self.state()).filter(|s| s.initialized).ok_or(NOT_INITIALIZED)
    }
    fn log(&self, text: Arguments, pass: bool) {
        let text = CString::new(text.to_string()).unwrap_or_default();
        // SAFETY: the promise of `fgo_guest_sound_create`.
        unsafe { (self.log)(text.as_ptr(), pass.into()) }
    }
    fn open(&self, state: &State, frames: u32) -> Result<*mut Output, Status> {
        let d = Desc {
            version: 1,
            backend: state.backend,
            source: Format { channels: CHANNELS.into(), sample_rate: RATE, bits: BITS.into() },
            period_frames: frames,
            stereo_pair: self.pair,
            volume_percent: state.volume,
            period_ready: Some(wanted),
            user: (&raw const *self).cast_mut().cast(),
            capture_path: if self.capture_seconds != 0 { self.capture_path.as_ptr() } else { null() },
            capture_seconds: self.capture_seconds,
        };
        let mut output = null_mut();
        // SAFETY: a description, and room for the result; `self` stays.
        match unsafe { fgo_audio_output_open(&d, &mut output) } {
            Status::Ok => Ok(output),
            status => Err(status),
        }
    }
}
/// # Safety
/// `user` is a `Sound`.
unsafe extern "C" fn wanted(user: *mut c_void) {
    // SAFETY: the caller's.
    let sound = unsafe { &*user.cast::<Sound>() };
    let event = sound.event.load(Relaxed);
    if event != 0 {
        // SAFETY: the promise of `fgo_guest_sound_create`.
        unsafe { (sound.signal)(event) }
    }
}
fn output_stats(output: *mut Output) -> Stats {
    let mut stats = Stats::default();
    // SAFETY: null, which is refused, or open.
    unsafe { fgo_audio_output_stats_get(output, &mut stats) };
    stats
}

struct Call<'a> {
    m: Machine,
    sound: &'a Sound,
    from: u64,
}
/// The error for the engine.
type Answer = Result<(), u32>;
impl Call<'_> {
    fn argument(&self, register: usize) -> u64 {
        self.m.general(register)
    }
    /// Where a result goes.
    fn place(&self, at: u64) -> Result<u64, u32> {
        if at == 0 { Err(NULL_POINTER) } else { Ok(at) }
    }
    /// The fifth argument and the ones after it.
    fn stacked(&self, i: u64) -> u64 {
        self.m.memory.get(self.m.stack() + 0x20 + 8 * i)
    }
    /// The interface with that name, or nothing.
    fn interface(&self, name: u64, to: u64, expected: &[u8; 16], interface: &Interface) -> Answer {
        let (name, to) = (self.place(name)?, self.place(to)?);
        let known = self.m.memory.get::<u128>(name) == u128::from_le_bytes(*expected);
        self.m.memory.set(to, if known { &raw const *interface as u64 } else { 0 });
        if known { Ok(()) } else { Err(NO_INTERFACE) }
    }
    fn unsupported(&self) -> Answer {
        if self.sound.unsupported.fetch_add(1, Relaxed) < 16 {
            let object = self.argument(RCX);
            self.sound.log(format_args!("unsupported interface call (object {object:x}, from {:x}): answered E_NOTIMPL", self.from), false);
        }
        Err(NOT_IMPLEMENTED)
    }
    fn query_interface(&self) -> Answer {
        let to = self.argument(R8);
        if to != 0 {
            self.m.memory.set(to, 0u64);
        }
        Err(NO_INTERFACE)
    }
    /// The engine releases each interface once, when it ends; without the client the stream ends too.
    fn release(&self) {
        let state = self.sound.state();
        if self.argument(RCX) == &raw const self.sound.client as u64 && !state.output.is_null() {
            // SAFETY: open.
            unsafe { fgo_audio_output_stop(state.output) };
            self.sound.log(format_args!("client released by the engine: stream stopped"), true);
        }
    }
    /// The one device there is plays.
    fn default_endpoint(&self) -> Answer {
        let to = self.place(self.argument(R9))?;
        let plays = self.argument(RDX) as u32 == 0;
        self.m.memory.set(to, if plays { &raw const self.sound.device as u64 } else { 0 });
        if plays { Ok(()) } else { Err(INVALID_ARGUMENT) }
    }
    /// Whether it is the format of the engine's mix.
    fn right_format(&self, at: u64) -> Answer {
        let half = |i: u64| self.m.memory.get::<u8>(at + i) as u16 | (self.m.memory.get::<u8>(at + i + 1) as u16) << 8;
        let word = |i: u64| self.m.memory.get::<u32>(at + i);
        let right = at != 0
            && [half(0), half(2), half(0xe), half(0xc)] == [EXTENSIBLE, CHANNELS, BITS, FRAME_BYTES]
            && word(4) == RATE
            && half(0x10) >= EXTENSION
            && [word(0x18), word(0x1c)] == PCM;
        if right { Ok(()) } else { Err(UNSUPPORTED_FORMAT) }
    }
    fn initialize(&self) -> Answer {
        let (share, flags, duration) = (self.argument(RDX) as u32, self.argument(R8) as u32, self.argument(R9) as i64);
        let mut state = self.sound.state();
        if state.initialized {
            return Err(ALREADY_INITIALIZED);
        }
        self.right_format(self.stacked(1))?;
        /* 1 to 200 ms */
        if flags & BY_EVENT == 0 || !(10_000..=2_000_000).contains(&duration) {
            return Err(INVALID_ARGUMENT);
        }
        let frames = (duration as f64 * f64::from(RATE) / 10_000_000.0 + 0.5) as u32;
        let mut opened = self.sound.open(&state, frames);
        if matches!(opened, Err(Status::Unavailable)) && state.backend == DEVICE {
            self.sound.log(format_args!("no output device could be opened: continuing without one (the engine runs, nothing is heard)"), false);
            (state.backend, state.fell_back) = (NONE, true);
            opened = self.sound.open(&state, frames);
        }
        state.output = opened.map_err(|status| {
            self.sound.log(format_args!("output unavailable (status {}): Initialize fails", status as u32), false);
            FAILED
        })?;
        state.frames = frames;
        state.period = vec![[0]; (frames as usize * usize::from(FRAME_BYTES)).div_ceil(16)];
        state.initialized = true;
        let device = output_stats(state.output);
        self.sound.log(
            format_args!(
                "device initialised by the engine: 4 ch 44100 Hz 16 bit, period {frames} frames ({:.1} ms), share mode {share}, backend {}{}, device mix {} ch {} Hz, pair {}, volume {}%",
                f64::from(frames) * 1000.0 / f64::from(RATE),
                if state.backend == DEVICE { "system default output" } else { "none" },
                if state.fell_back { " (fallback)" } else { "" },
                device.device_channels,
                device.device_sample_rate,
                if self.sound.pair == REAR { "rear (channels 2,3)" } else { "front (channels 0,1)" },
                state.volume
            ),
            true,
        );
        Ok(())
    }
    fn buffer_size(&self) -> Answer {
        let frames = self.sound.opened()?.frames;
        self.m.memory.set(self.place(self.argument(RDX))?, frames);
        Ok(())
    }
    /// What waits in the buffer: nothing, when a period is asked for.
    fn padding(&self) -> Answer {
        drop(self.sound.opened()?);
        let to = self.argument(RDX);
        if to != 0 {
            self.m.memory.set(to, 0u32);
        }
        Ok(())
    }
    fn mix_format(&self) -> Answer {
        self.m.memory.set(self.place(self.argument(RDX))?, &raw const WAVE as u64);
        Ok(())
    }
    /// The usual one and the shortest.
    fn device_period(&self) {
        [RDX, R8].map(|r| self.argument(r)).into_iter().filter(|to| *to != 0).for_each(|to| self.m.memory.set(to, PERIOD));
    }
    fn start(&self) -> Answer {
        let state = self.sound.opened()?;
        if self.sound.event.load(Relaxed) == 0 {
            return Err(NOT_INITIALIZED);
        }
        // SAFETY: null, which is refused, or open.
        unsafe { fgo_audio_output_start(state.output) };
        self.sound.log(format_args!("stream started by the engine"), true);
        Ok(())
    }
    fn stop(&self) -> Answer {
        // SAFETY: the same.
        unsafe { fgo_audio_output_stop(self.sound.opened()?.output) };
        self.sound.log(format_args!("stream stopped by the engine"), true);
        Ok(())
    }
    fn set_event(&self) -> Answer {
        let _state = self.sound.opened()?;
        let event = self.argument(RDX);
        if event == 0 {
            return Err(INVALID_ARGUMENT);
        }
        self.sound.event.store(event, Relaxed);
        Ok(())
    }
    fn service(&self) -> Answer {
        drop(self.sound.opened()?);
        self.interface(self.argument(RDX), self.argument(R8), &RENDER, &self.sound.render)
    }
    /// The engine always asks for the whole buffer.
    fn get_buffer(&self) -> Answer {
        let mut state = self.sound.opened()?;
        let to = self.place(self.argument(R8))?;
        if self.argument(RDX) as u32 != state.frames {
            self.m.memory.set(to, 0u64);
            return Err(BUFFER_TOO_LARGE);
        }
        state.taken += 1;
        self.m.memory.set(to, state.period.as_mut_ptr() as u64);
        Ok(())
    }
    /// A period that nobody asked for is dropped and counted; the engine goes on.
    fn release_buffer(&self) -> Answer {
        let mut state = self.sound.opened()?;
        let (frames, silent) = (self.argument(RDX) as u32, self.argument(R8) as u32 & SILENT);
        if frames == 0 {
            return Ok(());
        }
        if frames != state.frames {
            return Err(INVALID_ARGUMENT);
        }
        state.released += 1;
        // SAFETY: open, or null, which is refused; a period long.
        if unsafe { fgo_audio_output_submit(state.output, state.period.as_ptr().cast(), frames, silent) } != Status::Ok {
            state.refused += 1;
        }
        Ok(())
    }
    /// By the number of the header.
    fn serve(&self, call: u32) {
        let answer = match call {
            1 => self.query_interface(),
            2 => return self.m.set_general(RAX, 2),
            3 => return (self.release(), self.m.set_general(RAX, 0)).1,
            4 => self.default_endpoint(),
            5 => self.interface(self.argument(RDX), self.stacked(0), &CLIENT, &self.sound.client),
            6 => self.initialize(),
            7 => self.buffer_size(),
            8 => self.padding(),
            9 => self.right_format(self.argument(R8)),
            10 => self.mix_format(),
            11 => {
                self.device_period();
                Ok(())
            }
            12 => self.start(),
            13 => self.stop(),
            14 => self.set_event(),
            15 => self.service(),
            16 => self.get_buffer(),
            17 => self.release_buffer(),
            _ => self.unsupported(),
        };
        self.m.set_general(RAX, answer.err().unwrap_or(OK).into())
    }
}

mod ffi {
    use super::*;

    /// # Safety
    /// Texts, or null except for the path; functions that any thread can call, until `fgo_guest_sound_end` has returned.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_sound_create(setup: *const Setup) -> *const Sound {
        // SAFETY: the caller's.
        Box::into_raw(Box::new(Sound::new(unsafe { &*setup })))
    }
    /// # Safety
    /// Every function here: `sound` is from `fgo_guest_sound_create`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_sound_enumerator(sound: *const Sound) -> u64 {
        // SAFETY: the caller's.
        unsafe { &raw const (*sound).enumerator as u64 }
    }
    /// # Safety
    /// See `fgo_guest_sound_enumerator`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_sound_backend(sound: *const Sound) -> u32 {
        // SAFETY: the caller's.
        unsafe { &*sound }.state().backend
    }
    /// # Safety
    /// See `fgo_guest_sound_enumerator`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_sound_set_volume(sound: *const Sound, percent: u32) -> Status {
        // SAFETY: the caller's.
        let mut state = unsafe { &*sound }.state();
        state.volume = percent;
        if state.output.is_null() {
            return Status::Unavailable;
        }
        // SAFETY: open.
        unsafe { fgo_audio_output_set_volume(state.output, percent) }
    }
    /// # Safety
    /// See `fgo_guest_sound_enumerator`; the calling thread's state, with addresses of the game.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_sound_call(call: u32, cpu: *mut Cpu, sound: *const Sound, from: u64) {
        // SAFETY: the caller's.
        unsafe { Call { m: Machine::new(cpu), sound: &*sound, from } }.serve(call)
    }
    /// # Safety
    /// See `fgo_guest_sound_enumerator`; a path, and room for the summary.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_guest_sound_end(sound: *const Sound, report: *const c_char, out: *mut Summary) -> u32 {
        // SAFETY: the caller's.
        let (sound, report) = unsafe { (&*sound, text(report).unwrap_or_default()) };
        let mut state = sound.state();
        let (o, unsupported) = (output_stats(state.output), sound.unsupported.load(Relaxed));
        let summary = Summary {
            initialized: state.initialized.into(),
            backend: state.backend,
            period_frames: state.frames,
            unsupported: unsupported as u32,
            refused: state.refused,
            output: o,
        };
        // SAFETY: the caller's.
        unsafe { out.write(summary) };
        let json = format!(
            concat!(
                r#"{{"device":"OWNED_PERIOD_DEVICE","engineSetupRva":"d399e0","renderThreadRva":"d3ad90","initialized":{},"started":{},"backend":"{}","#,
                r#""fellBackToNone":{},"sourceChannels":4,"sourceRate":44100,"sourceBits":16,"periodFrames":{},"pair":"{}","volumePercent":{},"#,
                r#""deviceMixChannels":{},"deviceMixRate":{},"deviceBufferFrames":{},"buffersTaken":{},"buffersReleased":{},"periodsSubmitted":{},"#,
                r#""periodsRefused":{},"silentPeriods":{},"audiblePeriods":{},"framesSubmitted":{},"framesPlayed":{},"underrunFrames":{},"#,
                r#""periodRequests":{},"deviceErrors":{},"peak":{},"captureFrames":{},"unsupportedCalls":{},"samplesGeneratedByHost":0}}"#,
                "\n"
            ),
            state.initialized,
            o.started != 0,
            if state.backend == DEVICE { "system-default-output" } else { "none" },
            state.fell_back,
            state.frames,
            if sound.pair == REAR { "rear" } else { "front" },
            state.volume,
            o.device_channels,
            o.device_sample_rate,
            o.device_buffer_frames,
            state.taken,
            state.released,
            o.periods_submitted,
            state.refused,
            o.silent_periods,
            o.audible_periods,
            o.frames_submitted,
            o.frames_played,
            o.underrun_frames,
            o.requests,
            o.device_errors,
            o.peak,
            o.capture_frames,
            unsupported,
        );
        let written = std::fs::write(report, json).is_ok();
        sound.log(
            format_args!(
                "summary: {} periods ({} audible, {} silent), {} frames played, {} underrun frames, peak {}, {} device errors",
                o.periods_submitted, o.audible_periods, o.silent_periods, o.frames_played, o.underrun_frames, o.peak, o.device_errors
            ),
            false,
        );
        let output = std::mem::replace(&mut state.output, null_mut());
        drop(state);
        // SAFETY: null, which is refused, or open and no longer in the state.
        unsafe { fgo_audio_output_close(output) };
        written.into()
    }
}

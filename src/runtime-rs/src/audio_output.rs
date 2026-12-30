//! The owned output device of the game's finished mix (contract: `src/runtime/audio_output.h`): one period asked for at a
//! time, one stereo pair of it queued and played by WASAPI, SDL3 or nothing. Every sample is the game's; a period that
//! comes too late is silence and is counted.
use crate::Status;
use std::{
    ffi::{CStr, c_char, c_void},
    fs::File,
    io::{Seek, SeekFrom, Write},
    path::PathBuf,
    sync::{
        Arc, Mutex, MutexGuard, PoisonError,
        atomic::{AtomicBool, Ordering::SeqCst},
    },
    thread::{self, JoinHandle},
    time::{Duration, Instant},
};

const DEVICE: u32 = 1;
const PAIR_REAR: u32 = 0;

/// `fgo_audio_format`.
#[repr(C)]
#[derive(Clone, Copy)]
pub(crate) struct Format {
    pub(crate) channels: u32,
    pub(crate) sample_rate: u32,
    pub(crate) bits: u32,
}
/// `fgo_audio_output_desc`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Desc {
    pub(crate) version: u32,
    pub(crate) backend: u32,
    pub(crate) source: Format,
    pub(crate) period_frames: u32,
    pub(crate) stereo_pair: u32,
    pub(crate) volume_percent: u32,
    pub(crate) period_ready: Option<unsafe extern "C" fn(*mut c_void)>,
    pub(crate) user: *mut c_void,
    pub(crate) capture_path: *const c_char,
    pub(crate) capture_seconds: u32,
}
impl Desc {
    fn valid(&self) -> bool {
        self.version == 1
            && self.backend <= DEVICE
            && matches!(self.source.channels, 2 | 4)
            && self.source.bits == 16
            && (8000..=192_000).contains(&self.source.sample_rate)
            && (64..=8192).contains(&self.period_frames)
            && self.stereo_pair <= 1
            && self.volume_percent <= 100
            && self.capture_seconds <= 3600
            && (self.capture_seconds == 0 || !self.capture_path.is_null())
    }
}
/// `fgo_audio_output_stats`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Stats {
    pub(crate) backend: u32,
    pub(crate) started: u32,
    pub(crate) device_open: u32,
    pub(crate) device_channels: u32,
    pub(crate) device_sample_rate: u32,
    pub(crate) device_buffer_frames: u32,
    pub(crate) periods_submitted: u64,
    pub(crate) frames_submitted: u64,
    pub(crate) silent_periods: u64,
    pub(crate) audible_periods: u64,
    pub(crate) frames_played: u64,
    pub(crate) underrun_frames: u64,
    pub(crate) requests: u64,
    pub(crate) device_errors: u64,
    pub(crate) capture_frames: u64,
    pub(crate) peak: u32,
    pub(crate) queued_frames: u32,
}

type Stereo = [i16; 2];
/// One stereo pair of interleaved PCM with a volume, and the largest absolute sample of it.
fn take_pair(source: &[i16], channels: usize, pair: u32, volume: u32, out: &mut [Stereo]) -> u32 {
    let first = if channels == 4 && pair == PAIR_REAR { 2 } else { 0 };
    let mut peak = 0;
    for (to, frame) in out.iter_mut().zip(source.chunks_exact(channels)) {
        *to = [frame[first], frame[first + 1]].map(|v| (i32::from(v) * volume as i32 / 100) as i16);
        peak = to.iter().fold(peak, |p, v| p.max(v.unsigned_abs().into()));
    }
    peak
}

struct Capture {
    file: File,
    limit: u64,
}
fn wav_header(file: &mut File, rate: u32, frames: u32) -> std::io::Result<()> {
    let data = frames.wrapping_mul(4);
    let mut h = Vec::with_capacity(44);
    h.extend(b"RIFF");
    h.extend(data.wrapping_add(36).to_le_bytes());
    h.extend(b"WAVEfmt ");
    h.extend(16u32.to_le_bytes());
    h.extend([1u16, 2].map(u16::to_le_bytes).as_flattened()); /* PCM, two channels */
    h.extend([rate, rate * 4].map(u32::to_le_bytes).as_flattened());
    h.extend([4u16, 16].map(u16::to_le_bytes).as_flattened()); /* bytes per frame, bits per sample */
    h.extend(b"data");
    h.extend(data.to_le_bytes());
    file.seek(SeekFrom::Start(0))?;
    file.write_all(&h)?;
    file.seek(SeekFrom::End(0)).map(|_| ())
}

/// The frames that wait for the device.
struct Queue {
    ring: Vec<Stereo>,
    read: usize,
    fill: usize,
    /// Below this a period is asked for.
    target: usize,
    requested: bool,
    volume: u32,
    scratch: Vec<Stereo>,
    capture: Option<Capture>,
    /// The start of the pace without a device, and the frames it used since.
    pace: Option<(Instant, u64)>,
    stats: Stats,
}
impl Queue {
    fn set_target(&mut self, target: usize) {
        self.target = target;
        self.ring = vec![[0; 2]; target + 2 * self.scratch.len()];
    }
    /// Up to `frames` frames, in one or two parts.
    fn take(&mut self, frames: usize, mut each: impl FnMut(&[Stereo])) -> usize {
        let n = frames.min(self.fill);
        let first = n.min(self.ring.len() - self.read);
        each(&self.ring[self.read..self.read + first]);
        each(&self.ring[..n - first]);
        self.read = (self.read + n) % self.ring.len().max(1);
        self.fill -= n;
        self.stats.frames_played += n as u64;
        n
    }
    fn missing(&mut self, frames: u64) {
        if self.stats.frames_played != 0 {
            self.stats.underrun_frames += frames;
        }
    }
    fn submit(&mut self, desc: &Desc, pcm: Option<&[i16]>) -> Status {
        let frames = self.scratch.len();
        if self.fill + frames > self.ring.len() {
            return Status::Unavailable;
        }
        let peak = match pcm {
            Some(pcm) => take_pair(pcm, desc.source.channels as usize, desc.stereo_pair, self.volume, &mut self.scratch),
            None => {
                self.scratch.fill([0; 2]);
                0
            }
        };
        let write = (self.read + self.fill) % self.ring.len();
        let first = frames.min(self.ring.len() - write);
        self.ring[write..write + first].copy_from_slice(&self.scratch[..first]);
        self.ring[..frames - first].copy_from_slice(&self.scratch[first..]);
        self.fill += frames;
        self.requested = false;
        let s = &mut self.stats;
        s.periods_submitted += 1;
        s.frames_submitted += frames as u64;
        s.silent_periods += u64::from(pcm.is_none());
        s.audible_periods += u64::from(peak != 0);
        s.peak = s.peak.max(peak);
        if let Some(c) = &mut self.capture {
            let n = c.limit.saturating_sub(s.capture_frames).min(frames as u64);
            let bytes: Vec<u8> = self.scratch[..n as usize].as_flattened().iter().flat_map(|v| v.to_le_bytes()).collect();
            if c.file.write_all(&bytes).is_ok() {
                s.capture_frames += n;
            }
        }
        Status::Ok
    }
    /// No device: the queue empties at the pace of the source rate.
    fn drain(&mut self, rate: u32) {
        let now = Instant::now();
        let Some((origin, used)) = self.pace else {
            self.pace = Some((now, 0));
            return;
        };
        let due = (now.duration_since(origin).as_secs_f64() * f64::from(rate)) as u64;
        if due > used {
            let n = self.take((due - used) as usize, |_| {}) as u64;
            self.missing(due - used - n);
            self.pace = Some((origin, due));
        }
    }
}

struct Shared {
    desc: Desc,
    started: AtomicBool,
    stop: AtomicBool,
    queue: Mutex<Queue>,
}
// SAFETY: the raw pointers of `desc` are the owner's callback and its data, which the contract allows on any thread; the
// capture path is not read after `open`.
unsafe impl Send for Shared {}
// SAFETY: as above; everything that changes is atomic or behind the mutex.
unsafe impl Sync for Shared {}
impl Shared {
    fn queue(&self) -> MutexGuard<'_, Queue> {
        self.queue.lock().unwrap_or_else(PoisonError::into_inner)
    }
    /// Asks for a period while the queue is below its target. The callback runs without the lock.
    fn request_if_room(&self) {
        {
            let mut q = self.queue();
            if !self.started.load(SeqCst) || q.requested || q.fill + q.scratch.len() > q.target {
                return;
            }
            q.requested = true;
            q.stats.requests += 1;
        }
        if let Some(ready) = self.desc.period_ready {
            // SAFETY: the owner's callback with its data, valid until the output is closed.
            unsafe { ready(self.desc.user) };
        }
    }
    fn error(&self) {
        self.queue().stats.device_errors += 1;
    }
    fn run_without_device(&self) {
        while !self.stop.load(SeqCst) {
            thread::sleep(Duration::from_millis(4));
            {
                let mut q = self.queue();
                if self.started.load(SeqCst) {
                    q.drain(self.desc.source.sample_rate);
                }
            }
            self.request_if_room();
        }
    }
}

enum Player {
    /// Ends when `stop` is set.
    Without(Option<JoinHandle<()>>),
    /// Held for its thread, which ends with it.
    #[cfg(windows)]
    Wasapi(#[allow(dead_code)] wasapi::Player),
    #[cfg(feature = "sdl3")]
    Sdl(sdl::Player),
    #[cfg(fgo_ps5)]
    Console(Option<JoinHandle<()>>),
}
impl Player {
    fn open(shared: &Arc<Shared>, sdl: bool) -> Result<Self, Status> {
        if shared.desc.backend != DEVICE {
            let own = Arc::clone(shared);
            let thread = thread::Builder::new().name("fgo-audio-null".into()).spawn(move || own.run_without_device());
            return thread.map(|t| Self::Without(Some(t))).map_err(|_| Status::Unavailable);
        }
        #[cfg(feature = "sdl3")]
        if sdl {
            return sdl::Player::open(shared).map(Self::Sdl).ok_or(Status::Unavailable);
        }
        #[cfg(windows)]
        if !sdl {
            return wasapi::Player::open(shared).map(Self::Wasapi).ok_or(Status::Unavailable);
        }
        let _ = sdl;
        #[cfg(fgo_ps5)]
        return console::open(shared).map(|t| Self::Console(Some(t))).ok_or(Status::Unavailable);
        #[cfg(not(fgo_ps5))]
        Err(Status::Unavailable)
    }
}

/// The first field of an output: which implementation it is (`src/runtime/audio_output_sdl3.h`).
const HOST_NATIVE: u32 = 0x4e415449;
const HOST_SDL3: u32 = 0x53444c33;
/// `fgo_audio_output`.
#[repr(C)]
pub struct Output {
    host: u32,
    shared: Arc<Shared>,
    player: Option<Player>,
}
impl Output {
    fn open(desc: &Desc, capture_path: Option<PathBuf>) -> Result<Self, Status> {
        /* the queue's target: two periods before a device that wakes every 10 ms; four without one, at the timer's pace */
        let periods = if desc.backend == DEVICE { 2 } else { 4 };
        let mut queue = Queue {
            ring: Vec::new(),
            read: 0,
            fill: 0,
            target: 0,
            requested: false,
            volume: desc.volume_percent,
            scratch: vec![[0; 2]; desc.period_frames as usize],
            capture: None,
            pace: None,
            stats: Stats { backend: desc.backend, ..Stats::default() },
        };
        queue.set_target(periods * desc.period_frames as usize);
        let shared = Arc::new(Shared {
            desc: Desc { capture_path: std::ptr::null(), ..*desc },
            started: AtomicBool::new(false),
            stop: AtomicBool::new(false),
            queue: Mutex::new(queue),
        });
        /* SDL3 is the device everywhere but on Windows, where it is chosen by name */
        let sdl = !cfg!(windows) || (cfg!(feature = "sdl3") && std::env::var_os("FGO_AUDIO_HOST").is_some_and(|h| h == "sdl3"));
        let mut output = Self { host: if sdl { HOST_SDL3 } else { HOST_NATIVE }, shared, player: None };
        output.player = Some(Player::open(&output.shared, sdl)?);
        if let Some(path) = capture_path {
            let rate = desc.source.sample_rate;
            let mut file = File::create(path).map_err(|_| Status::IoError)?;
            let _ = wav_header(&mut file, rate, 0);
            output.shared.queue().capture = Some(Capture { file, limit: u64::from(desc.capture_seconds) * u64::from(rate) });
        }
        Ok(output)
    }
    fn set_started(&self, started: bool) {
        let mut q = self.shared.queue();
        self.shared.started.store(started, SeqCst);
        q.stats.started = started.into();
    }
    fn start(&self) -> Status {
        self.set_started(true);
        #[cfg(feature = "sdl3")]
        if let Some(Player::Sdl(p)) = &self.player
            && !p.resume()
        {
            self.set_started(false);
            self.shared.error();
            return Status::DriverError;
        }
        self.shared.request_if_room();
        Status::Ok
    }
    fn stop(&self) -> Status {
        self.set_started(false);
        #[allow(unused_mut)]
        let mut status = Status::Ok;
        #[cfg(feature = "sdl3")]
        if let Some(Player::Sdl(p)) = &self.player
            && !p.pause()
        {
            self.shared.error();
            status = Status::DriverError;
        }
        let mut q = self.shared.queue();
        (q.fill, q.read, q.requested, q.pace) = (0, 0, false, None);
        status
    }
    /// One period in the source format, None = silence.
    fn submit(&self, pcm: Option<&[i16]>) -> Status {
        let status = self.shared.queue().submit(&self.shared.desc, pcm);
        if status == Status::Ok {
            self.shared.request_if_room();
        }
        status
    }
    fn stats(&self) -> Stats {
        let q = self.shared.queue();
        Stats { queued_frames: q.fill as u32, ..q.stats }
    }
}
impl Drop for Output {
    fn drop(&mut self) {
        self.shared.started.store(false, SeqCst);
        self.shared.stop.store(true, SeqCst);
        if let Some(Player::Without(thread)) = &mut self.player
            && let Some(thread) = thread.take()
        {
            let _ = thread.join();
        }
        #[cfg(fgo_ps5)]
        if let Some(Player::Console(thread)) = &mut self.player
            && let Some(thread) = thread.take()
        {
            let _ = thread.join();
        }
        self.player = None; /* no callback runs after this */
        let mut q = self.shared.queue();
        let frames = q.stats.capture_frames as u32;
        if let Some(mut c) = q.capture.take() {
            let _ = wav_header(&mut c.file, self.shared.desc.source.sample_rate, frames);
        }
    }
}

/// The console's main output: 48 kHz, 256 frames at a time, and the call waits while the ones before play.
#[cfg(fgo_ps5)]
mod console {
    use super::*;
    use std::ffi::c_int;

    const RATE: u32 = 48000;
    const FRAMES: usize = 256;
    unsafe extern "C" {
        fn sceAudioOutInit() -> c_int;
        fn sceAudioOutOpen(user: c_int, kind: c_int, index: c_int, frames: u32, rate: u32, format: u32) -> c_int;
        fn sceAudioOutOutput(port: c_int, samples: *const Stereo) -> c_int;
        fn sceAudioOutClose(port: c_int) -> c_int;
    }
    pub fn open(shared: &Arc<Shared>) -> Option<JoinHandle<()>> {
        // SAFETY: plain calls: the system's user, the main output, signed 16-bit stereo. An answer that it was begun before is good.
        let port = unsafe {
            sceAudioOutInit();
            sceAudioOutOpen(0xff, 0, 0, FRAMES as u32, RATE, 1)
        };
        if port <= 0 {
            eprintln!("portable.audio console output refused: {port:#x}");
            return None;
        }
        let period = shared.desc.period_frames as usize;
        {
            let mut q = shared.queue();
            (q.stats.device_open, q.stats.device_channels, q.stats.device_sample_rate, q.stats.device_buffer_frames) = (1, 2, RATE, FRAMES as u32);
            q.set_target((4 * period).max(1536usize.next_multiple_of(period.max(1))));
        }
        let own = Arc::clone(shared);
        thread::Builder::new().name("fgo-audio".into()).spawn(move || play(&own, port)).ok()
    }
    /// The game's rate becomes the console's by a straight line between two samples.
    fn play(shared: &Shared, port: c_int) {
        let step = f64::from(shared.desc.source.sample_rate) / f64::from(RATE);
        let (mut at, mut last, mut next) = (1.0, [0i16; 2], [0i16; 2]);
        let mut source: Vec<Stereo> = Vec::with_capacity(2 * FRAMES);
        while !shared.stop.load(SeqCst) {
            let mut out = [[0i16; 2]; FRAMES];
            if shared.started.load(SeqCst) {
                let need = (at + step * (FRAMES - 1) as f64) as usize;
                source.clear();
                {
                    let mut q = shared.queue();
                    let n = q.take(need, |part| source.extend_from_slice(part));
                    q.missing((need - n) as u64);
                }
                source.resize(need, [0; 2]);
                let mut from = source.iter();
                for to in &mut out {
                    while at >= 1.0 {
                        (last, next) = (next, from.next().copied().unwrap_or_default());
                        at -= 1.0;
                    }
                    *to = [0, 1].map(|c| (f64::from(last[c]) + (f64::from(next[c]) - f64::from(last[c])) * at) as i16);
                    at += step;
                }
            } else {
                (at, last, next) = (1.0, [0; 2], [0; 2]);
            }
            // SAFETY: our port and as many frames as it was opened with.
            if unsafe { sceAudioOutOutput(port, out.as_ptr()) } < 0 {
                shared.error();
                thread::sleep(Duration::from_millis(5));
            }
            shared.request_if_room();
        }
        // SAFETY: the end of the last sound, then of the port, which only this thread uses.
        unsafe {
            sceAudioOutOutput(port, std::ptr::null());
            sceAudioOutClose(port);
        }
    }
}

#[cfg(feature = "sdl3")]
mod sdl {
    use super::*;
    use crate::sdl3::*;
    use std::ffi::c_int;

    /// SDL's default playback device; SDL converts rate and sample type.
    pub struct Player {
        stream: *mut AudioStream,
        /// What the callback works on, alive as long as the stream.
        _shared: Arc<Shared>,
    }
    impl Player {
        pub fn open(shared: &Arc<Shared>) -> Option<Self> {
            // SAFETY: plain calls; the callback's data is kept by the returned value, whose drop ends the stream first.
            unsafe {
                if !SDL_InitSubSystem(INIT_AUDIO) {
                    return None;
                }
                let spec = AudioSpec { format: AUDIO_S16LE, channels: 2, freq: shared.desc.source.sample_rate as c_int };
                let stream = SDL_OpenAudioDeviceStream(DEFAULT_PLAYBACK, &spec, Some(callback), Arc::as_ptr(shared).cast_mut().cast());
                if stream.is_null() {
                    SDL_QuitSubSystem(INIT_AUDIO);
                    return None;
                }
                let player = Self { stream, _shared: Arc::clone(shared) };
                let (mut device, mut frames) = (AudioSpec::default(), 0);
                let known = SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &mut device, &mut frames);
                /* the device is still paused: the queue gets the size it needs */
                let mut q = shared.queue();
                q.stats.device_open = 1;
                if known {
                    let positive = |n: c_int| u32::try_from(n).unwrap_or(0);
                    q.stats.device_channels = positive(device.channels);
                    q.stats.device_sample_rate = positive(device.freq);
                    q.stats.device_buffer_frames = positive(frames);
                }
                let target = target(&shared.desc, &q.stats)?;
                q.set_target(target);
                drop(q);
                Some(player)
            }
        }
        pub fn resume(&self) -> bool {
            // SAFETY: an open stream.
            unsafe { SDL_ResumeAudioStreamDevice(self.stream) }
        }
        pub fn pause(&self) -> bool {
            // SAFETY: an open stream.
            unsafe { SDL_PauseAudioStreamDevice(self.stream) & SDL_ClearAudioStream(self.stream) }
        }
    }
    impl Drop for Player {
        fn drop(&mut self) {
            // SAFETY: opened by `open`; destroying the stream waits for its callback.
            unsafe {
                SDL_DestroyAudioStream(self.stream);
                SDL_QuitSubSystem(INIT_AUDIO);
            }
        }
    }
    /// Two of the device's own quanta, in source frames and whole periods: one pull of it then still leaves time for the
    /// game to deliver the next period. None for a quantum no device has (4 MiB of queue).
    fn target(desc: &Desc, device: &Stats) -> Option<usize> {
        let (period, rate) = (u64::from(desc.period_frames), u64::from(desc.source.sample_rate));
        let quantum = match (u64::from(device.device_buffer_frames), u64::from(device.device_sample_rate)) {
            (0, _) | (_, 0) => rate.div_ceil(10).max(4096),
            (frames, device_rate) => (frames * rate).div_ceil(device_rate),
        };
        let target = (2 * quantum).max(2 * period).next_multiple_of(period);
        (target + 2 * period <= 1 << 20).then_some(target as usize)
    }
    /// SDL's audio thread wants `additional` bytes: what the queue has, then silence.
    unsafe extern "C" fn callback(user: *mut c_void, stream: *mut AudioStream, additional: c_int, _total: c_int) {
        const CHUNK: usize = 1024;
        // SAFETY: the shared state given to `SDL_OpenAudioDeviceStream`, alive until the stream is destroyed.
        let shared = unsafe { &*user.cast::<Shared>() };
        let mut want = additional.max(0) as usize / 4;
        if want == 0 {
            return;
        }
        while want != 0 {
            let chunk = want.min(CHUNK);
            let mut buffer = [[0i16; 2]; CHUNK];
            {
                let mut q = shared.queue();
                if shared.started.load(SeqCst) {
                    let mut at = 0;
                    let n = q.take(chunk, |part| {
                        buffer[at..at + part.len()].copy_from_slice(part);
                        at += part.len();
                    });
                    q.missing((chunk - n) as u64);
                }
            }
            // SAFETY: the stream of this callback; the buffer holds `chunk` frames of four bytes.
            if !unsafe { SDL_PutAudioStreamData(stream, buffer.as_ptr().cast(), chunk as c_int * 4) } {
                shared.error();
            }
            want -= chunk;
        }
        shared.request_if_room();
    }
}

#[cfg(windows)]
mod wasapi {
    //! The default output as a shared-mode stream of stereo 16-bit PCM at the source rate; the system converts.
    use super::*;
    use std::{ptr::null_mut, sync::mpsc};

    type Handle = *mut c_void;
    type Hresult = i32;
    #[repr(C)]
    struct Guid(u32, u16, u16, [u8; 8]);
    const ENUMERATOR: Guid = Guid(0xbcde0395, 0xe52f, 0x467c, [0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e]);
    const I_ENUMERATOR: Guid = Guid(0xa95664d2, 0x9614, 0x4f35, [0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6]);
    const I_CLIENT: Guid = Guid(0x1cb9ad4c, 0xdbfa, 0x4c32, [0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2]);
    const I_RENDER: Guid = Guid(0xf294acfc, 0x3146, 0x4483, [0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2]);
    const CLSCTX_ALL: u32 = 0x17;

    #[link(name = "ole32")]
    unsafe extern "system" {
        fn CoInitializeEx(reserved: *mut c_void, model: u32) -> Hresult;
        fn CoUninitialize();
        fn CoCreateInstance(class: *const Guid, outer: *mut c_void, context: u32, interface: *const Guid, out: *mut *mut c_void) -> Hresult;
        fn CoTaskMemFree(memory: *mut c_void);
    }
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn CreateEventW(security: *mut c_void, manual: i32, set: i32, name: *const u16) -> Handle;
        fn CloseHandle(handle: Handle) -> i32;
        fn WaitForSingleObject(handle: Handle, milliseconds: u32) -> u32;
    }
    /// `WAVEFORMATEX`.
    #[repr(C, packed(2))]
    #[derive(Clone, Copy)]
    struct WaveFormat {
        tag: u16,
        channels: u16,
        rate: u32,
        bytes_per_second: u32,
        block: u16,
        bits: u16,
        extra: u16,
    }

    /// A COM object, released when dropped.
    struct Com(*mut c_void);
    impl Com {
        fn new(made: impl FnOnce(*mut *mut c_void) -> Hresult) -> Option<Self> {
            let mut p = null_mut();
            (made(&mut p) >= 0 && !p.is_null()).then_some(Self(p))
        }
        /// Method `n` of the object's table.
        ///
        /// # Safety
        /// `F` is the type of that method.
        unsafe fn method<F: Copy>(&self, n: usize) -> F {
            const { assert!(size_of::<F>() == size_of::<usize>()) };
            // SAFETY: a live COM object begins with a pointer to its table of functions.
            unsafe { (*self.0.cast::<*const *const c_void>()).add(n).cast::<F>().read() }
        }
    }
    impl Drop for Com {
        fn drop(&mut self) {
            // SAFETY: IUnknown::Release, for the reference this value owns.
            unsafe { self.method::<unsafe extern "system" fn(*mut c_void) -> u32>(2)(self.0) };
        }
    }
    struct Event(Handle);
    impl Drop for Event {
        fn drop(&mut self) {
            // SAFETY: created in `Stream::open`, closed once.
            unsafe { CloseHandle(self.0) };
        }
    }
    struct Apartment;
    impl Drop for Apartment {
        fn drop(&mut self) {
            // SAFETY: made on this thread by a CoInitializeEx that worked.
            unsafe { CoUninitialize() };
        }
    }

    /// Lives on its thread. The fields are dropped in this order.
    struct Stream {
        started: bool,
        render: Com,
        client: Com,
        event: Event,
        frames: u32,
        _apartment: Apartment,
    }
    type Simple = unsafe extern "system" fn(*mut c_void) -> Hresult;
    type GetU32 = unsafe extern "system" fn(*mut c_void, *mut u32) -> Hresult;
    impl Stream {
        fn open(shared: &Shared) -> Option<Self> {
            const MULTITHREADED: u32 = 0;
            /* the event paces the stream; the system converts the rate and the sample type, at its default quality */
            const FLAGS: u32 = 0x0004_0000 | 0x8000_0000 | 0x0800_0000;
            let rate = shared.desc.source.sample_rate;
            // SAFETY: COM calls with the signatures of mmdeviceapi.h and audioclient.h at their places in the tables.
            unsafe {
                if CoInitializeEx(null_mut(), MULTITHREADED) < 0 {
                    return None;
                }
                let apartment = Apartment;
                type GetEndpoint = unsafe extern "system" fn(*mut c_void, u32, u32, *mut *mut c_void) -> Hresult;
                type Activate = unsafe extern "system" fn(*mut c_void, *const Guid, u32, *mut c_void, *mut *mut c_void) -> Hresult;
                type GetPeriod = unsafe extern "system" fn(*mut c_void, *mut i64, *mut i64) -> Hresult;
                type Initialize = unsafe extern "system" fn(*mut c_void, u32, u32, i64, i64, *const WaveFormat, *const Guid) -> Hresult;
                type SetEvent = unsafe extern "system" fn(*mut c_void, Handle) -> Hresult;
                type GetService = unsafe extern "system" fn(*mut c_void, *const Guid, *mut *mut c_void) -> Hresult;
                type GetMix = unsafe extern "system" fn(*mut c_void, *mut *mut WaveFormat) -> Hresult;
                let enumerator = Com::new(|out| CoCreateInstance(&ENUMERATOR, null_mut(), CLSCTX_ALL, &I_ENUMERATOR, out))?;
                let device = Com::new(|out| enumerator.method::<GetEndpoint>(4)(enumerator.0, 0, 0, out))?; /* rendering, console */
                let client = Com::new(|out| device.method::<Activate>(3)(device.0, &I_CLIENT, CLSCTX_ALL, null_mut(), out))?;
                let (mut period, mut minimum) = (0, 0);
                if client.method::<GetPeriod>(9)(client.0, &mut period, &mut minimum) < 0 || period <= 0 {
                    period = 100_000;
                }
                let format = WaveFormat { tag: 1, channels: 2, rate, bytes_per_second: rate * 4, block: 4, bits: 16, extra: 0 };
                if client.method::<Initialize>(3)(client.0, 0, FLAGS, 2 * period, 0, &format, null_mut()) < 0 {
                    return None;
                }
                let mut frames = 0;
                if client.method::<GetU32>(4)(client.0, &mut frames) < 0 || frames == 0 {
                    return None;
                }
                let event = Some(CreateEventW(null_mut(), 0, 0, null_mut())).filter(|h| !h.is_null()).map(Event)?;
                if client.method::<SetEvent>(13)(client.0, event.0) < 0 {
                    return None;
                }
                let render = Com::new(|out| client.method::<GetService>(14)(client.0, &I_RENDER, out))?;
                let mut q = shared.queue();
                let mut mix: *mut WaveFormat = null_mut();
                if client.method::<GetMix>(8)(client.0, &mut mix) >= 0 && !mix.is_null() {
                    let found = mix.read();
                    q.stats.device_channels = found.channels.into();
                    q.stats.device_sample_rate = found.rate;
                    CoTaskMemFree(mix.cast());
                }
                q.stats.device_buffer_frames = frames;
                q.stats.device_open = 1;
                drop(q);
                Some(Self { started: false, render, client, event, frames, _apartment: apartment })
            }
        }
        /// One wake: the device gets what it can take and the queue has.
        fn pump(&mut self, shared: &Shared) {
            type GetBuffer = unsafe extern "system" fn(*mut c_void, u32, *mut *mut u8) -> Hresult;
            type ReleaseBuffer = unsafe extern "system" fn(*mut c_void, u32, u32) -> Hresult;
            // SAFETY: as in `open`; the buffer the device gives holds the frames asked for.
            unsafe {
                if !self.started {
                    if !shared.started.load(SeqCst) {
                        return;
                    }
                    if self.client.method::<Simple>(10)(self.client.0) < 0 {
                        return shared.error();
                    }
                    self.started = true;
                }
                let mut padding = 0;
                if self.client.method::<GetU32>(6)(self.client.0, &mut padding) < 0 {
                    return shared.error();
                }
                let room = self.frames.saturating_sub(padding);
                let mut q = shared.queue();
                let mut n = room.min(q.fill as u32);
                let mut data = null_mut();
                if n != 0 && self.render.method::<GetBuffer>(3)(self.render.0, n, &mut data) >= 0 && !data.is_null() {
                    q.take(n as usize, |part| {
                        std::ptr::copy_nonoverlapping(part.as_ptr().cast(), data, size_of_val(part));
                        data = data.add(size_of_val(part));
                    });
                    if self.render.method::<ReleaseBuffer>(4)(self.render.0, n, 0) < 0 {
                        q.stats.device_errors += 1;
                    }
                } else {
                    q.stats.device_errors += u64::from(n != 0);
                    n = 0;
                }
                /* the stream is short of data once less than 10 ms of it could be given */
                q.missing(room.min(shared.desc.source.sample_rate / 100).saturating_sub(n).into());
            }
        }
    }
    impl Drop for Stream {
        fn drop(&mut self) {
            if self.started {
                // SAFETY: IAudioClient::Stop of the live client.
                unsafe { self.client.method::<Simple>(11)(self.client.0) };
            }
        }
    }

    pub struct Player {
        shared: Arc<Shared>,
        thread: Option<JoinHandle<()>>,
    }
    impl Player {
        pub fn open(shared: &Arc<Shared>) -> Option<Self> {
            let (tell, told) = mpsc::channel();
            let own = Arc::clone(shared);
            let thread = thread::Builder::new().name("fgo-audio".into()).spawn(move || {
                let stream = Stream::open(&own);
                let _ = tell.send(stream.is_some());
                let Some(mut stream) = stream else { return };
                while !own.stop.load(SeqCst) {
                    // SAFETY: the stream's own event. The time limit also bounds how long closing takes.
                    if unsafe { WaitForSingleObject(stream.event.0, 50) } == u32::MAX {
                        break;
                    }
                    if own.stop.load(SeqCst) {
                        break;
                    }
                    stream.pump(&own);
                    own.request_if_room();
                }
            });
            let player = Self { shared: Arc::clone(shared), thread: Some(thread.ok()?) };
            told.recv().unwrap_or(false).then_some(player)
        }
    }
    impl Drop for Player {
        fn drop(&mut self) {
            self.shared.stop.store(true, SeqCst);
            if let Some(thread) = self.thread.take() {
                let _ = thread.join();
            }
        }
    }
}

pub(crate) mod ffi {
    use super::*;
    use std::slice;

    /// # Safety
    /// `desc` is null or valid with its texts, `out` null or writable; the callback works on any thread until the close.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_audio_output_open(desc: *const Desc, out: *mut *mut Output) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(desc) = desc.as_ref().filter(|d| d.valid() && !out.is_null()) else { return Status::Invalid };
            let path = (desc.capture_seconds != 0).then(|| CStr::from_ptr(desc.capture_path).to_bytes());
            if path.is_some_and(|p| p.len() >= 1024) {
                return Status::Invalid;
            }
            let path = match path.map(crate::host::os).transpose() {
                Ok(path) => path,
                Err(_) => return Status::IoError,
            };
            Output::open(desc, path).map(|o| out.write(Box::into_raw(Box::new(o)))).into()
        }
    }
    /// # Safety
    /// Every function below: `o` is null or an open output, results are null or writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_audio_output_start(o: *const Output) -> Status {
        // SAFETY: the caller's promise.
        unsafe { o.as_ref() }.map_or(Status::Invalid, Output::start)
    }
    /// # Safety
    /// See `fgo_audio_output_start`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_audio_output_stop(o: *const Output) -> Status {
        // SAFETY: the caller's promise.
        unsafe { o.as_ref() }.map_or(Status::Invalid, Output::stop)
    }
    /// # Safety
    /// See `fgo_audio_output_start`; `pcm` holds `frames` frames of the source format unless `silent`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_audio_output_submit(o: *const Output, pcm: *const i16, frames: u32, silent: u32) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(o) = o.as_ref().filter(|o| frames == o.shared.desc.period_frames && (silent != 0 || !pcm.is_null())) else { return Status::Invalid };
            let samples = frames as usize * o.shared.desc.source.channels as usize;
            o.submit((silent == 0).then(|| slice::from_raw_parts(pcm, samples)))
        }
    }
    /// # Safety
    /// See `fgo_audio_output_start`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_audio_output_set_volume(o: *const Output, percent: u32) -> Status {
        // SAFETY: the caller's promise.
        match unsafe { o.as_ref() } {
            Some(o) if percent <= 100 => {
                o.shared.queue().volume = percent;
                Status::Ok
            }
            _ => Status::Invalid,
        }
    }
    /// # Safety
    /// See `fgo_audio_output_start`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_audio_output_stats_get(o: *const Output, out: *mut Stats) -> Status {
        // SAFETY: the caller's promise.
        unsafe {
            let (Some(o), false) = (o.as_ref(), out.is_null()) else { return Status::Invalid };
            out.write(o.stats());
        }
        Status::Ok
    }
    /// # Safety
    /// See `fgo_audio_output_start`; not used afterwards.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_audio_output_close(o: *mut Output) -> Status {
        if o.is_null() {
            return Status::Invalid;
        }
        // SAFETY: the caller's promise.
        drop(unsafe { Box::from_raw(o) });
        Status::Ok
    }
    /// # Safety
    /// `source` holds `frames` frames of `channels` samples, `out` twice `frames` samples; or null.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_audio_take_pair(source: *const i16, channels: u32, frames: u32, pair: u32, volume: u32, out: *mut Stereo) -> u32 {
        if source.is_null() || out.is_null() || !matches!(channels, 2 | 4) || volume > 100 {
            return 0;
        }
        // SAFETY: the caller's promise.
        let (source, out) = unsafe { (slice::from_raw_parts(source, frames as usize * channels as usize), slice::from_raw_parts_mut(out, frames as usize)) };
        take_pair(source, channels as usize, pair, volume, out)
    }
}

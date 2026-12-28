//! The functions of the game that are served here instead of by its translated code (contract: the C interface at the end of
//! `src/native/core/native_registry.h`). How each was understood is in the C++ files of `src/native`.
//!
//! `FGO_NATIVE=<name>:<mode>[,...]`, or `all:<mode>`; the last one counts:
//!   - `session` (`session.rs`): `native`, or `translated`, which is the game's own arcade economy, as is `FGO_SESSION=arcade`;
//!   - `particles` (`particles.rs`): `native`, `translated`, or `compare`: ours, then the game's own, and what differs is logged;
//!   - `loadwatch`: the game's own functions, whose calls and last answers are kept for `load_watch.inc`; or `translated`.
//!
//! `FGO_NATIVE_PROBE=<address>[,...]`: the game's own functions, counted and timed.
mod particles;
mod session;

use crate::guest::eh::machine::{Cpu, KEPT, KEPT_VECTORS, Machine, RAX};
use std::{
    arch::x86_64::_rdtsc,
    cell::Cell,
    ffi::{CStr, CString, c_char, c_int},
    fmt::Arguments,
    io::Write,
    sync::{
        OnceLock,
        atomic::{AtomicU64, Ordering::Relaxed},
    },
    time::Instant,
};

const IMAGE: u64 = 0x1_4000_0000;

/// `fgo_native_runner_services`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    call: unsafe extern "C" fn(*mut Cpu, u64, *const u64, u32) -> u64,
    run_translated: unsafe extern "C" fn(*mut Cpu, u32),
    log: unsafe extern "C" fn(*const c_char),
    on_main_thread: unsafe extern "C" fn(*mut Cpu) -> c_int,
}
// SAFETY (all of them): `fgo_native_configure`'s caller promises that the host's functions can be called at any time, with the
// state of the calling thread.
impl Host {
    fn log(&self, line: Arguments) {
        let line = CString::new(line.to_string()).unwrap_or_default();
        unsafe { (self.log)(line.as_ptr()) }
    }
    fn is_main(&self, m: Machine) -> bool {
        unsafe { (self.on_main_thread)(m.cpu()) != 0 }
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Mode {
    Translated,
    Native,
    Compare,
    Probe,
}
impl Mode {
    fn name(self) -> &'static str {
        match self {
            Self::Translated => "translated",
            Self::Native => "native",
            Self::Compare => "compare",
            Self::Probe => "probe",
        }
    }
    /// What `FGO_NATIVE` says of these functions.
    fn chosen(choices: &str, group: &str, otherwise: Self) -> Self {
        let named = choices.split(',').filter_map(|choice| choice.split_once(':')).filter(|(name, _)| *name == "all" || *name == group);
        let mut modes = named.filter_map(|(_, mode)| match mode {
            "native" | "on" => Some(Self::Native),
            "compare" => Some(Self::Compare),
            "translated" | "off" => Some(Self::Translated),
            _ => None,
        });
        modes.next_back().unwrap_or(otherwise)
    }
}

enum Serve {
    Session(session::Answer),
    Particles,
    /// The game's own function.
    Own,
}
/// The counts are close enough when several threads are in one function at once: an exact count would cost each of them more.
#[derive(Default)]
struct Count(AtomicU64);
impl Count {
    fn add(&self, more: u64) {
        self.0.store(self.get() + more, Relaxed);
    }
    fn get(&self) -> u64 {
        self.0.load(Relaxed)
    }
}
#[derive(Default)]
struct Counts {
    calls: Count,
    compared: Count,
    differences: Count,
    /// On another thread than the game's main one: its own function ran.
    foreign: Count,
    outer: Count,
    ticks: Count,
    compared_ticks: Count,
    translated_ticks: Count,
    /// RAX after the last call.
    last: AtomicU64,
}
struct Function {
    rva: u32,
    name: String,
    group: &'static str,
    mode: Mode,
    serve: Serve,
    counts: Counts,
}

/// The game's functions that `load_watch.inc` asks about: what its start-up waits for, in the order that it polls them; then
/// the 32 tables that it reads.
macro_rules! watched {
    ($($rva:literal $name:literal)*) => {
        static WATCHED: &[u32] = &[$($rva),*];
        static WATCHED_NAMES: Names = Names(&[$($name.as_ptr()),*]);
    };
}
struct Names(&'static [*const c_char]);
// SAFETY: they lead to texts of this program, which nothing changes.
unsafe impl Sync for Names {}
watched! {
    0xd3_e850 c"font_set_loaded" 0x26_99f0 c"state1_busy" 0x27_c130 c"state3_done" 0x17_b620 c"sprite_set_loaded"
    0x9d_05e0 c"master_data_done" 0xb1_d950 c"dbg_set_loaded" 0xd3_4130 c"sound_archive_loading" 0xc0_f800 c"renderer_ready"
    0xa0_d8b0 c"ready_a0d8b0" 0xb5_9ef0 c"eff_common_loaded" 0xb5_a040 c"effect_manager_ready" 0x6d_a130 c"final_ready_6da130"
    0xfa_6030 c"mst_busy_00" 0x9b_f670 c"mst_busy_01" 0xd6_a970 c"mst_busy_02" 0xfa_4670 c"mst_busy_03"
    0x102_0440 c"mst_busy_04" 0x100_c0b0 c"mst_busy_05" 0x9b_f530 c"mst_busy_06" 0xfe_f880 c"mst_busy_07"
    0x9b_f690 c"mst_busy_08" 0x9b_f610 c"mst_busy_09" 0xfe_2ab0 c"mst_busy_10" 0xfe_0d20 c"mst_busy_11"
    0xfe_8060 c"mst_busy_12" 0xff_2130 c"mst_busy_13" 0xfe_acf0 c"mst_busy_14" 0xfa_d780 c"mst_busy_15"
    0xfd_7530 c"mst_busy_16" 0xfa_f1f0 c"mst_busy_17" 0x9b_f590 c"mst_busy_18" 0x9b_f510 c"mst_busy_19"
    0x9b_f550 c"mst_busy_20" 0x9b_f6d0 c"mst_busy_21" 0x9b_f650 c"mst_busy_22" 0x9b_f5f0 c"mst_busy_23"
    0x9b_f4b0 c"mst_busy_24" 0x9b_f5b0 c"mst_busy_25" 0x9b_f6b0 c"mst_busy_26" 0x9b_f630 c"mst_busy_27"
    0x9b_f4f0 c"mst_busy_28" 0x9b_f5d0 c"mst_busy_29" 0x9b_f570 c"mst_busy_30" 0x9b_f4d0 c"mst_busy_31"
}

thread_local! {
    /// The function that is to run as the game has it, the next time it is entered.
    static OWN_NEXT: Cell<u32> = const { Cell::new(0) };
    static DEPTH: Cell<u32> = const { Cell::new(0) };
    static LAST: Cell<usize> = const { Cell::new(0) };
}
fn ticks() -> u64 {
    // SAFETY: every x86-64 processor has it.
    unsafe { _rdtsc() }
}

struct Registry {
    host: Host,
    /// In the order of their addresses, each once.
    functions: Vec<Function>,
    groups: Vec<(&'static str, Mode)>,
    session: session::Session,
    began: (u64, Instant),
}
static REGISTRY: OnceLock<Registry> = OnceLock::new();

impl Registry {
    fn new(host: Host) -> Self {
        let setting = |name| std::env::var(name).unwrap_or_default();
        let choices = setting("FGO_NATIVE");
        let mut functions: Vec<Function> = Vec::new();
        let mut groups = Vec::new();
        let mut add = |group, mode: Mode, bound: Vec<(u32, String, Serve)>| {
            groups.push((group, mode));
            host.log(format_args!("native.subsystem {group} mode={} functions={}", mode.name(), bound.len()));
            if mode != Mode::Translated {
                functions.extend(bound.into_iter().map(|(rva, name, serve)| Function { rva, name, group, mode, serve, counts: Counts::default() }));
            }
        };
        let own = Mode::chosen(&choices, "gp", Mode::Native) != Mode::Native || Mode::chosen(&choices, "session", Mode::Native) != Mode::Native;
        let standalone = !own && setting("FGO_SESSION") != "arcade";
        let bound = session::FUNCTIONS.iter().map(|(rva, name, answer)| (*rva, format!("session: {name}"), Serve::Session(*answer)));
        add("session", if standalone { Mode::Native } else { Mode::Translated }, bound.collect());
        host.log(format_args!("native.session model={} (FGO_SESSION=standalone|arcade)", if standalone { "standalone" } else { "arcade" }));
        let builder = (particles::BUILDER, "particle group instance builder".into(), Serve::Particles);
        add("particles", Mode::chosen(&choices, "particles", Mode::Native), vec![builder]);
        let probes = setting("FGO_NATIVE_PROBE");
        let probes = probes.split(',').map_while(|rva| u32::from_str_radix(rva.trim_start_matches("0x"), 16).ok()).filter(|rva| *rva != 0);
        let probes: Vec<_> = probes.take(64).map(|rva| (rva, format!("probe_{rva:x}"), Serve::Own)).collect();
        if !probes.is_empty() {
            add("probe", Mode::Probe, probes);
        }
        let mode = if Mode::chosen(&choices, "loadwatch", Mode::Probe) == Mode::Translated { Mode::Translated } else { Mode::Probe };
        // SAFETY: a text of this program.
        let names = WATCHED_NAMES.0.iter().map(|name| unsafe { CStr::from_ptr(*name) }.to_string_lossy().into_owned());
        add("loadwatch", mode, WATCHED.iter().zip(names).map(|(rva, name)| (*rva, name, Serve::Own)).collect());
        /* the first that asked for a function has it */
        functions.sort_by_key(|function| function.rva);
        functions.dedup_by_key(|function| function.rva);
        Self { host, functions, groups, session: Default::default(), began: (ticks(), Instant::now()) }
    }
    fn find(&self, rva: u32) -> Option<&Function> {
        /* the same one is often entered many times in a row */
        if let Some(function) = self.functions.get(LAST.get()).filter(|function| function.rva == rva) {
            return Some(function);
        }
        let at = self.functions.binary_search_by_key(&rva, |function| function.rva).ok()?;
        LAST.set(at);
        self.functions.get(at)
    }
    /// The game's own function, which also returns to its caller.
    fn run_own(&self, m: Machine, rva: u32) {
        let before = OWN_NEXT.replace(rva);
        // SAFETY: see `Host`.
        unsafe { (self.host.run_translated)(m.cpu(), rva) };
        OWN_NEXT.set(before);
    }
    /// Whether the function was served; otherwise its translated code is to run.
    fn enter(&self, m: Machine, rva: u32) -> bool {
        if OWN_NEXT.get() == rva {
            OWN_NEXT.set(0);
            return false;
        }
        let Some(function) = self.find(rva) else { return false };
        let counts = &function.counts;
        /* the particles are also made by the game's workers, each its own */
        if !matches!(function.serve, Serve::Particles) && !self.host.is_main(m) {
            if counts.foreign.get() < 4 {
                self.host.log(format_args!("native.thread {} (rva {rva:x}) entered off the main thread: translated body runs", function.name));
            }
            counts.foreign.add(1);
            return false;
        }
        match function.mode {
            Mode::Translated => return false,
            Mode::Compare => {
                self.compare(m, function);
                return true;
            }
            Mode::Probe => {
                let before = ticks();
                self.run_own(m, rva);
                counts.ticks.add(ticks().wrapping_sub(before));
                counts.last.store(m.general(RAX), Relaxed);
                counts.outer.add(1);
            }
            Mode::Native => {
                /* reading the time costs as much as a small function: one outermost call in 16 is timed, for all of them */
                let depth = DEPTH.replace(DEPTH.get() + 1);
                let timed = depth == 0 && counts.outer.get().is_multiple_of(16);
                let before = if timed { ticks() } else { 0 };
                self.serve(m, function);
                if timed {
                    counts.ticks.add(ticks().wrapping_sub(before) * 16);
                }
                if depth == 0 {
                    counts.outer.add(1);
                }
                DEPTH.set(depth);
            }
        }
        counts.calls.add(1);
        true
    }
    fn serve(&self, m: Machine, function: &Function) {
        match &function.serve {
            Serve::Session(answer) => self.session.answer(*answer, m, &self.host),
            Serve::Particles if particles::build(m) => {}
            Serve::Particles | Serve::Own => return self.run_own(m, function.rva),
        }
        leave(m);
    }
    /// Ours, then back to how it was, and the game's own; what the game goes on with is its own.
    fn compare(&self, m: Machine, function: &Function) {
        let counts = &function.counts;
        let records = particles::records(m);
        let look = || {
            // SAFETY: the records are the function's own to write.
            let bytes = records.map_or(&[][..], |(at, bytes)| unsafe { std::slice::from_raw_parts(at as *const u8, bytes) });
            bytes.to_vec()
        };
        let kept = || (KEPT.map(|i| m.general(i)), KEPT_VECTORS.map(|i| m.vector(i)).collect::<Vec<_>>(), m.stack(), m.program_counter());
        let (registers, before) = (m.registers(), look());
        let start = ticks();
        self.serve(m, function);
        counts.compared_ticks.add(ticks().wrapping_sub(start));
        let ours = (look(), kept());
        if let Some((at, bytes)) = records {
            // SAFETY: the same place, of which `before` is a copy.
            unsafe { std::ptr::copy_nonoverlapping(before.as_ptr(), at as *mut u8, bytes) };
        }
        m.set_registers(&registers);
        let start = ticks();
        self.run_own(m, function.rva);
        counts.translated_ticks.add(ticks().wrapping_sub(start));
        counts.compared.add(1);
        let theirs = (look(), kept());
        if ours != theirs {
            if counts.differences.get() < 12 {
                let first = ours.0.iter().zip(&theirs.0).position(|(a, b)| a != b);
                let first = first.map_or("only registers".into(), |at| format!("record {} +{:#x}: {:02x}, not {:02x}", at / particles::RECORD, at % particles::RECORD, ours.0[at], theirs.0[at]));
                self.host.log(format_args!("native.compare MISMATCH {} (rva {:x}): {first}", function.name, function.rva));
            }
            counts.differences.add(1);
        }
    }
    /// `out`: `native-report.tsv`.
    fn report(&self, mut out: impl Write) -> std::io::Result<()> {
        let (ticks_before, before) = self.began;
        let apart = ticks().wrapping_sub(ticks_before);
        let each = if apart == 0 { 0.0 } else { before.elapsed().as_nanos() as f64 / apart as f64 };
        let ns = |count: &Count| count.get() as f64 * each;
        for (group, mode) in &self.groups {
            let functions = || self.functions.iter().filter(|function| function.group == *group);
            let sum = |which: fn(&Counts) -> &Count| functions().map(|function| which(&function.counts).get()).sum::<u64>();
            let ms = |which: fn(&Counts) -> &Count| functions().map(|function| ns(which(&function.counts))).sum::<f64>() / 1e6;
            self.host.log(format_args!(
                "native.summary {group} mode={} functions_used={} native_calls={} compared_calls={} mismatches={} foreign_thread_calls={} native_ms={:.3} compare_native_ms={:.3} compare_translated_ms={:.3}",
                mode.name(),
                functions().filter(|function| function.counts.calls.get() + function.counts.compared.get() != 0).count(),
                sum(|c| &c.calls),
                sum(|c| &c.compared),
                sum(|c| &c.differences),
                sum(|c| &c.foreign),
                ms(|c| &c.ticks),
                ms(|c| &c.compared_ticks),
                ms(|c| &c.translated_ticks)
            ));
        }
        writeln!(out, "subsystem\trva\tname\tmode\tnative_calls\tcompared_calls\tmismatches\tforeign_thread_calls\touter_native_calls\tnative_ns\tcompare_native_ns\tcompare_translated_ns")?;
        for Function { rva, name, group, mode, counts: c, .. } in &self.functions {
            let counts = [&c.calls, &c.compared, &c.differences, &c.foreign, &c.outer].map(|count| count.get().to_string()).join("\t");
            let times = [&c.ticks, &c.compared_ticks, &c.translated_ticks].map(|count| format!("{:.0}", ns(count))).join("\t");
            writeln!(out, "{group}\t{rva:x}\t{name}\t{}\t{counts}\t{times}", mode.name())?;
        }
        out.flush()
    }
}
/// As a function of the game returns to its caller.
fn leave(m: Machine) {
    let stack = m.stack();
    m.set_program_counter(m.memory.get(stack));
    m.set_stack(stack + 8);
}

mod ffi {
    use super::*;

    /// How many functions are ours; the first call decides.
    ///
    /// # Safety
    /// `host` is null or a table whose functions can be called for as long as the program runs.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_native_configure(host: *const Host) -> usize {
        // SAFETY: the caller's promise.
        if let Some(host) = unsafe { host.as_ref() } {
            REGISTRY.get_or_init(|| Registry::new(*host));
        }
        REGISTRY.get().map_or(0, |registry| registry.functions.len())
    }
    /// # Safety
    /// Room for `capacity` numbers.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_native_bound_rvas(out: *mut u32, capacity: usize) -> usize {
        let Some(registry) = REGISTRY.get() else { return 0 };
        for (i, function) in registry.functions.iter().enumerate().take(if out.is_null() { 0 } else { capacity }) {
            // SAFETY: the caller's promise.
            unsafe { out.add(i).write(function.rva) }
        }
        registry.functions.len()
    }
    /// The host may leave the game's code by a `longjmp` through this one.
    ///
    /// # Safety
    /// The state of the calling thread, at the entry of the game's function `rva`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_native_enter(cpu: *mut Cpu, rva: u32) -> c_int {
        // SAFETY: the caller's promise.
        REGISTRY.get().is_some_and(|registry| registry.enter(unsafe { Machine::new(cpu) }, rva)).into()
    }
    /// # Safety
    /// A path, or null.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_native_report(path: *const c_char) {
        let Some(registry) = REGISTRY.get() else { return };
        // SAFETY: the caller's promise.
        let path = if path.is_null() { None } else { unsafe { CStr::from_ptr(path) }.to_str().ok() };
        let written = match path.map(std::fs::File::create) {
            Some(Ok(file)) => registry.report(std::io::BufWriter::new(file)),
            Some(Err(error)) => registry.report(std::io::sink()).and(Err(error)),
            None => registry.report(std::io::sink()),
        };
        if let Err(error) = written {
            registry.host.log(format_args!("native.report could not be written: {error}"));
        }
    }
    /// Whether the function is only watched; then how often it was called, and RAX after the last time.
    ///
    /// # Safety
    /// Each is null or has room for a number.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_native_probe_state(rva: u32, calls: *mut u64, last: *mut u64) -> c_int {
        let functions = REGISTRY.get().map_or(&[][..], |registry| &registry.functions);
        let found = functions.binary_search_by_key(&rva, |function| function.rva).ok().map(|at| &functions[at]);
        let Some(Function { counts, .. }) = found.filter(|function| function.mode == Mode::Probe) else { return 0 };
        // SAFETY: the caller's promise.
        unsafe {
            if let Some(out) = calls.as_mut() {
                *out = counts.calls.get();
            }
            if let Some(out) = last.as_mut() {
                *out = counts.last.load(Relaxed);
            }
        }
        1
    }
    /// # Safety
    /// Each is null or has room for a pointer.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_load_watch_bindings(rvas: *mut *const u32, names: *mut *const *const c_char) -> usize {
        // SAFETY: the caller's promise.
        unsafe {
            if let Some(out) = rvas.as_mut() {
                *out = WATCHED.as_ptr();
            }
            if let Some(out) = names.as_mut() {
                *out = WATCHED_NAMES.0.as_ptr();
            }
        }
        WATCHED.len()
    }
}

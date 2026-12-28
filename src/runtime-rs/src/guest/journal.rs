//! What a session did (contract: `src/guest/boot/executor/guest_journal.h`): the functions of the image as they were first
//! entered, the files the game asked for, and the two files about it all at the end.
use super::cadence::Cadence;
use std::{
    ffi::{CStr, CString, c_char},
    fmt::{self, Write as _},
    fs,
    path::PathBuf,
    sync::{
        Mutex, PoisonError, TryLockError,
        atomic::{AtomicU32, Ordering::Relaxed},
    },
    thread,
    time::Duration,
};

const FRAMES: usize = 48;
const PARTS: usize = 5;
/// The longest line of milestones.txt.
const LINE: usize = 511;

/// `fgo_journal_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    directory: *const c_char,
    image: u64,
    image_bytes: u64,
    now: unsafe extern "C" fn() -> f64,
    log: unsafe extern "C" fn(*const c_char),
    function_of: unsafe extern "C" fn(u64) -> u32,
    entries: *const AtomicU32,
}
/// `fgo_journal_stack`
#[repr(C)]
pub struct Stack {
    count: u32,
    frames: [u32; FRAMES],
}
/// `fgo_journal_thread`
#[repr(C)]
pub struct Thread {
    id: i32,
    unused: u32,
    entries: u64,
    guest_calls: u64,
    stack_used: u64,
    throws: u64,
    catches: u64,
    cleanups: u64,
    escaped: u64,
    violations: u64,
    walks: u64,
    frames: u64,
    chained: u64,
    leaf: u64,
    mismatches: u64,
    stack: Stack,
}
/// `fgo_journal_import`
#[repr(C)]
pub struct Import {
    module: *const c_char,
    name: *const c_char,
    policy: *const c_char,
    calls: u64,
    order: u64,
    first_return: u64,
    arguments: [u64; 4],
    slot: u32,
    thread: i32,
}
/// `fgo_journal_initializers`
#[repr(C)]
pub struct Initializers {
    slots: i32,
    done: i32,
    index: i32,
    finished: u32,
    current: u64,
}
/// `fgo_journal_exception`
#[repr(C)]
pub struct Exception {
    index: u32,
    native_thread: u32,
    thread: i32,
    in_guest: u32,
    parameters: u32,
    captured: u32,
    address: u64,
    information: [u64; 4],
}
/// `fgo_journal_end`
#[repr(C)]
pub struct End {
    profile: *const c_char,
    arguments: *const *const c_char,
    argument_count: u32,
    skipped: u32,
    skipped_calls: u64,
    parts: [*const c_char; PARTS],
    cadence: *const Cadence,
    kind: *const c_char,
    detail: *const c_char,
    symbol: *const c_char,
    thread: i32,
    innermost: u32,
    site: u32,
    self_test: u32,
    returns_to: u64,
    target: u64,
    sp: u64,
    stop_arguments: [u64; 6],
    registers: [u64; 5],
    stack: Stack,
    c: Initializers,
    cpp: Initializers,
    functions_in_table: u32,
    sync_objects: i32,
    entries: u64,
    direct: u64,
    indirect: u64,
    virtual_calls: u64,
    host_functions: u64,
    landings: u64,
    allocations: u64,
    frees: u64,
    locks: u64,
    exits: u64,
    sections: u64,
    cpuid: u64,
    import_table: u64,
    to_native: u64,
    from_native: u64,
    uncaught: u64,
    exceptions: i64,
    exceptions_in_guest: i64,
    trace_available: u32,
    trace_enabled: u32,
    trace_capacity: u32,
    trace_observed: u32,
    trace: *const Exception,
    trace_count: u32,
    module: unsafe extern "C" fn(u64, *mut c_char, u32, *mut u64) -> u32,
    thread_count: u32,
    import_count: u32,
    binding_count: u32,
    threads: *const Thread,
    imports: *const Import,
    bindings: *const Import,
}

struct Milestone {
    rva: u32,
    label: Vec<u8>,
    /// When, after how many other functions, and on which thread it was first entered.
    reached: Option<(f64, u64, i32)>,
}
struct Asked {
    op: Vec<u8>,
    path: Vec<u8>,
    result: Vec<u8>,
    root: &'static str,
    from: u64,
}
#[derive(Default)]
struct Session {
    milestones: Vec<Milestone>,
    first: Vec<u32>,
    /// How often each of the first ones was entered when main began.
    at_main: Option<Vec<u32>>,
    files: Vec<Asked>,
    processes: Vec<Vec<u8>>,
}
/// `fgo_journal`
pub struct Journal {
    host: Host,
    directory: PathBuf,
    session: Mutex<Session>,
}
// SAFETY: the host's functions and its counts may be used from any thread, as the header says; its text is not kept.
unsafe impl Send for Journal {}
// SAFETY: likewise.
unsafe impl Sync for Journal {}

/// A line of milestones.txt: `<hex rva> <label>`.
fn milestone(line: &[u8]) -> Option<Milestone> {
    if line.first() == Some(&b'#') {
        return None;
    }
    let line = line.trim_ascii_start();
    let line = line.strip_prefix(b"0x").or(line.strip_prefix(b"0X")).unwrap_or(line);
    let digits = line.iter().take_while(|c| c.is_ascii_hexdigit()).count();
    let rva = u32::from_str_radix(std::str::from_utf8(&line[..digits]).ok()?, 16).ok()?;
    let label = line[digits..].trim_ascii_start();
    let end = label.iter().rposition(|c| !matches!(c, b'\r' | b'\n')).map_or(0, |k| k + 1);
    Some(Milestone { rva, label: label[..end].to_vec(), reached: None })
}

/// Text of the game's: every byte that is not plain ASCII is written as a number.
struct Quoted<'a>(&'a [u8]);
impl fmt::Display for Quoted<'_> {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_char('"')?;
        for &c in self.0 {
            match c {
                b'"' | b'\\' => write!(f, "\\{}", c as char)?,
                0x20..0x7f => f.write_char(c as char)?,
                _ => write!(f, "\\u{c:04x}")?,
            }
        }
        f.write_char('"')
    }
}
/// A list of numbers as JSON has them here.
struct Hex<'a, T>(&'a [T]);
impl<T: fmt::LowerHex> fmt::Display for Hex<'_, T> {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_char('[')?;
        for (k, n) in self.0.iter().enumerate() {
            write!(f, "{}\"{n:#x}\"", if k == 0 { "" } else { ", " })?;
        }
        f.write_char(']')
    }
}
impl fmt::Display for Stack {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        Hex(&self.frames[..(self.count as usize).min(FRAMES)]).fmt(f)
    }
}
/// Before each entry of a list on lines of its own.
const fn line(k: usize) -> &'static str {
    if k == 0 { "\n  " } else { ",\n  " }
}

/// # Safety
/// Text that ends with a zero and stays while it is used.
unsafe fn bytes<'a>(text: *const c_char) -> &'a [u8] {
    // SAFETY: the caller's.
    unsafe { CStr::from_ptr(text) }.to_bytes()
}
/// The same, of this program's own names, which are plain ASCII.
///
/// # Safety
/// As `bytes`.
unsafe fn plain<'a>(text: *const c_char) -> std::borrow::Cow<'a, str> {
    // SAFETY: the caller's.
    String::from_utf8_lossy(unsafe { bytes(text) })
}
/// # Safety
/// `count` entries there, or none.
unsafe fn list<'a, T>(at: *const T, count: u32) -> &'a [T] {
    // SAFETY: the caller's.
    if count == 0 { &[] } else { unsafe { std::slice::from_raw_parts(at, count as usize) } }
}

impl Journal {
    /// # Safety
    /// The host is as the header says, and its counts stay.
    unsafe fn new(host: &Host) -> Self {
        // SAFETY: the caller's.
        let directory = PathBuf::from(unsafe { plain(host.directory) }.into_owned());
        let text = fs::read(directory.join("milestones.txt")).unwrap_or_default();
        let lines = text.split_inclusive(|c| *c == b'\n').flat_map(|line| line.chunks(LINE));
        let session = Session { milestones: lines.filter_map(milestone).collect(), ..Session::default() };
        Self { host: *host, directory, session: Mutex::new(session) }
    }
    fn session<T>(&self, then: impl FnOnce(&mut Session) -> T) -> T {
        then(&mut self.session.lock().unwrap_or_else(PoisonError::into_inner))
    }
    /// None if it is not free soon: a fault on this very thread ended the session in the middle of a note.
    fn at_end<T>(&self, then: impl FnOnce(&mut Session) -> T) -> Option<T> {
        for _ in 0..2000 {
            match self.session.try_lock() {
                Ok(mut session) => return Some(then(&mut session)),
                Err(TryLockError::Poisoned(session)) => return Some(then(&mut session.into_inner())),
                Err(TryLockError::WouldBlock) => thread::sleep(Duration::from_millis(1)),
            }
        }
        None
    }
    fn log(&self, text: &[&[u8]]) {
        if let Ok(text) = CString::new(text.concat()) {
            // SAFETY: the host's function.
            unsafe { (self.host.log)(text.as_ptr()) }
        }
    }
    fn now(&self) -> f64 {
        // SAFETY: the host's function, which only reads the clock.
        unsafe { (self.host.now)() }
    }
    /// How far into the image, or the address as it is.
    fn rva(&self, at: u64) -> u64 {
        at.checked_sub(self.host.image).filter(|rva| *rva < self.host.image_bytes).unwrap_or(at)
    }
    fn function_of(&self, at: u64) -> u32 {
        // SAFETY: the host's function, which only looks into a table.
        unsafe { (self.host.function_of)(at) }
    }
    fn entries(&self, rva: u32) -> u32 {
        // SAFETY: the host has a count for each place in the image that is entered.
        unsafe { (*self.host.entries.add(rva as usize)).load(Relaxed) }
    }
    fn first(&self, rva: u32, thread: i32) {
        let (labels, count) = self.session(|s| {
            s.first.push(rva);
            let count = s.first.len() as u64;
            let reached = s.milestones.iter_mut().filter(|m| m.rva == rva && m.reached.is_none());
            let labels: Vec<_> = reached
                .map(|m| {
                    m.reached = Some((self.now(), count, thread));
                    m.label.clone()
                })
                .collect();
            (labels, count)
        });
        for label in labels {
            let rest = format!(" (rva {rva:x}, thread {thread}, {count} functions entered so far)");
            self.log(&[b"MILESTONE ", &label, rest.as_bytes()]);
        }
    }
    /// # Safety
    /// As the header says: its lists and texts are whole.
    unsafe fn finish(&self, end: &End) -> bool {
        let written = self.at_end(|s| {
            // SAFETY: the caller's.
            let run = fs::write(self.directory.join("boot_run.json"), unsafe { self.run(s, end) });
            let mut rows = "order\trva\tentries\tentries_before_main\n".to_owned();
            for (k, rva) in s.first.iter().enumerate() {
                /* -1: main was never entered */
                let before = s.at_main.as_ref().map_or(-1, |counts| counts.get(k).map_or(0, |n| i64::from(*n)));
                _ = writeln!(rows, "{}\t{rva:x}\t{}\t{before}", k + 1, self.entries(*rva));
            }
            fs::write(self.directory.join("boot_executed.tsv"), rows).is_ok() && run.is_ok()
        });
        written.unwrap_or(false)
    }
    /// # Safety
    /// As `finish`.
    unsafe fn run(&self, s: &Session, e: &End) -> String {
        // SAFETY: the caller's, in all of this function: whole lists, texts that end with a zero, and the game's one cadence.
        let (quoted, plain, cadence) = unsafe { (|text| Quoted(bytes(text)), |text| plain(text), &*e.cadence) };
        // SAFETY: likewise.
        let (arguments, trace, threads) = unsafe { (list(e.arguments, e.argument_count), list(e.trace, e.trace_count), list(e.threads, e.thread_count)) };
        // SAFETY: likewise.
        let (imports, bindings) = unsafe { (list(e.imports, e.import_count), list(e.bindings, e.binding_count)) };
        let mut f = String::new();
        let commas = |f: &mut String, k: usize| f.push_str(if k == 0 { "" } else { ", " });
        _ = write!(f, "{{\n \"profile\": \"{}\",\n \"guest_command_line\": [", plain(e.profile));
        for (k, argument) in arguments.iter().enumerate() {
            commas(&mut f, k);
            _ = write!(f, "{}", quoted(*argument));
        }
        f.push(']');
        for (name, part) in ["timing", "camera_timing", "task_timing", "camera_rebuild_probe"].iter().zip(e.parts) {
            _ = write!(f, ",\n \"{name}\": {}", plain(part));
        }
        _ = write!(f, ",\n \"high_fps_cadence\": {},\n \"pose_timing\": {}", cadence.text(), plain(e.parts[4]));
        _ = write!(f, ",\n \"skipped_function\": \"{:#x}\",\n \"skipped_function_calls\": {}", e.skipped, e.skipped_calls);
        _ = write!(f, ",\n \"elapsed_ms\": {:.1},\n \"stop\": {{\"kind\": {}", self.now(), quoted(e.kind));
        _ = write!(f, ", \"detail\": {}, \"symbol\": {}", quoted(e.detail), quoted(e.symbol));
        _ = write!(f, ", \"thread\": {}, \"innermost_function\": \"{:#x}\"", e.thread, e.innermost);
        let (from, function) = (self.rva(e.returns_to), self.function_of(e.returns_to));
        _ = write!(f, ", \"return_address_rva\": \"{from:#x}\", \"function_of_return_address\": \"{function:#x}\"");
        _ = write!(f, ", \"site_rva\": \"{:#x}\", \"target\": \"{:#x}\", \"rsp\": \"{:#x}\"", e.site, self.rva(e.target), e.sp);
        let [rax, rcx, rdx, r8, r9] = e.registers;
        _ = write!(f, ", \"args\": {}, \"registers\": {{\"rax\": \"{rax:#x}\", \"rcx\": \"{rcx:#x}\"", Hex(&e.stop_arguments));
        _ = write!(f, ", \"rdx\": \"{rdx:#x}\", \"r8\": \"{r8:#x}\", \"r9\": \"{r9:#x}\"}}, \"stack\": {}}},\n \"milestones\": [", e.stack);
        let reached = s.milestones.iter().filter_map(|m| m.reached.map(|reached| (m, reached)));
        for (k, (m, (ms, order, thread))) in reached.enumerate() {
            _ = write!(f, "{}{{\"label\": {}, \"rva\": \"{:#x}\"", line(k), Quoted(&m.label), m.rva);
            _ = write!(f, ", \"ms\": {ms:.3}, \"functions_entered_before\": {}, \"thread\": {thread}}}", order - 1);
        }
        f.push_str("\n ],\n \"static_initializers\": {");
        for (k, (name, i)) in [("c", &e.c), ("cpp", &e.cpp)].into_iter().enumerate() {
            commas(&mut f, k);
            _ = write!(f, "\"{name}\": {{\"slots\": {}, \"returned\": {}, \"finished\": {}", i.slots, i.done, i.finished != 0);
            _ = write!(f, ", \"running_index\": {}, \"running_rva\": \"{:#x}\"}}", i.index, self.rva(i.current));
        }
        f.push_str("},\n");
        let counts: [(&str, i128); 21] = [
            ("functions_in_table", e.functions_in_table.into()),
            ("functions_executed", s.first.len() as i128),
            ("function_entries", e.entries.into()),
            ("direct_calls", e.direct.into()),
            ("indirect_calls", e.indirect.into()),
            ("virtual_calls", e.virtual_calls.into()),
            ("host_functions_through_guest_pointers", e.host_functions.into()),
            ("landing_pads_entered", e.landings.into()),
            ("malloc", e.allocations.into()),
            ("free", e.frees.into()),
            ("lock_prefixed_instructions", e.locks.into()),
            ("exit_functions_registered", e.exits.into()),
            ("critical_section_enters", e.sections.into()),
            ("host_sync_objects", e.sync_objects.into()),
            ("cpuid_uses", e.cpuid.into()),
            ("host_cxx_exceptions_observed", e.exceptions.into()),
            ("host_cxx_exceptions_in_guest", e.exceptions_in_guest.into()),
            ("guest_threads", e.thread_count.into()),
            ("calls_through_import_address_table", e.import_table.into()),
            ("guest_to_native_virtual_calls", e.to_native.into()),
            ("native_to_guest_calls", e.from_native.into()),
        ];
        counts.iter().for_each(|(name, n)| _ = writeln!(f, " \"{name}\": {n},"));
        _ = writeln!(f, " \"uncaught_exception_calls\": {},", e.uncaught);
        self.trace(&mut f, e, trace);
        f.push_str(" \"threads\": [");
        for (k, t) in threads.iter().enumerate() {
            _ = write!(f, "{}{{\"id\": {}, \"function_entries\": {}, \"guest_calls_from_host\": {}", line(k), t.id, t.entries, t.guest_calls);
            _ = write!(f, ", \"max_guest_stack_bytes\": {}, \"throws\": {}, \"catches\": {}", t.stack_used, t.throws, t.catches);
            _ = write!(f, ", \"cleanup_funclets\": {}, \"exceptions_to_host\": {}, \"violations\": {}", t.cleanups, t.escaped, t.violations);
            _ = write!(f, ", \"unwinder_self_test\": {{\"enabled\": {}, \"walks\": {}, \"frames_checked\": {}", e.self_test != 0, t.walks, t.frames);
            _ = write!(f, ", \"frames_in_chained_records\": {}, \"leaf_frames\": {}, \"mismatches\": {}}}", t.chained, t.leaf, t.mismatches);
            _ = write!(f, ", \"stack\": {}}}", t.stack);
        }
        f.push_str("\n ],\n \"imports\": [");
        for (k, i) in imports.iter().enumerate() {
            let (from, function) = (self.rva(i.first_return), self.function_of(i.first_return));
            _ = write!(f, "{}{{\"module\": \"{}\", \"name\": {}, \"iat_rva\": \"{:#x}\"", line(k), plain(i.module), quoted(i.name), i.slot);
            _ = write!(f, ", \"policy\": \"{}\", \"calls\": {}, \"order\": {}", plain(i.policy), i.calls, i.order);
            _ = write!(f, ", \"first_return_rva\": \"{from:#x}\", \"first_function\": \"{function:#x}\", \"first_thread\": {}", i.thread);
            _ = write!(f, ", \"first_args\": {}}}", Hex(&i.arguments));
        }
        f.push_str("\n ],\n \"dynamic_bindings\": [");
        for (k, i) in bindings.iter().enumerate() {
            _ = write!(f, "{}{{\"module\": \"{}\", \"name\": {}, \"policy\": \"{}\"", line(k), plain(i.module), quoted(i.name), plain(i.policy));
            _ = write!(f, ", \"calls\": {}, \"first_return_rva\": \"{:#x}\"}}", i.calls, self.rva(i.first_return));
        }
        /* some parts are only kept for those that read this file: nothing of the kind happens any more */
        f.push_str("\n ],\n \"headless_renderer_answers\": false,\n \"window_procedure_rva\": \"0x0\",\n \"gl_names_requested\": [],\n");
        f.push_str(" \"named_objects\": [\n ],\n \"refused_process_starts\": [");
        for (k, command) in s.processes.iter().enumerate() {
            commas(&mut f, k);
            _ = write!(f, "{}", Quoted(command));
        }
        f.push_str("],\n \"filesystem\": {\"read_only_root\": \"\", \"writable_root\": \"\", \"operations\": [");
        for (k, asked) in s.files.iter().enumerate() {
            let Asked { op, path, result, root, from } = asked;
            _ = write!(f, "{}{{\"op\": \"{}\", \"path\": {}", line(k), String::from_utf8_lossy(op), Quoted(path));
            _ = write!(f, ", \"root\": \"{root}\", \"result\": {}", Quoted(result));
            _ = write!(f, ", \"return_rva\": \"{:#x}\", \"function\": \"{:#x}\"}}", self.rva(*from), self.function_of(*from));
        }
        f + "\n ], \"files\": [\n ]}\n}\n"
    }
    /// The C++ exceptions of the host's own libraries.
    fn trace(&self, f: &mut String, e: &End, trace: &[Exception]) {
        if e.trace_available == 0 {
            f.push_str(
                " \"host_cpp_trace\": {\"enabled\": false, \"available\": false, \"capacity\": 0, \"observed\": 0, \"captured\": 0, \"samples\": []},\n",
            );
            return;
        }
        let module = |at: u64| {
            let (mut name, mut rva) = ([0u8; 260], 0);
            // SAFETY: the host's function; it writes at most that many bytes, and the number.
            let length = if at == 0 { 0 } else { unsafe { (e.module)(at, name.as_mut_ptr().cast(), 260, &mut rva) } };
            let rva = if length == 0 { "null".to_owned() } else { format!("\"{rva:#x}\"") };
            format!("\"module\": {}, \"module_rva\": {rva}", Quoted(&name[..(length as usize).min(260)]))
        };
        let (enabled, capacity, observed) = (e.trace_enabled != 0, e.trace_capacity, e.trace_observed);
        _ = write!(f, " \"host_cpp_trace\": {{\"enabled\": {enabled}, \"available\": true, \"capacity\": {capacity}, \"observed\": {observed}");
        _ = write!(f, ", \"captured\": {}, \"module_lookup\": \"at-report\", \"samples\": [", trace.len());
        for (k, x) in trace.iter().enumerate() {
            let kept = &x.information[..(x.captured as usize).min(4)];
            _ = write!(f, "{}{{\"index\": {}, \"native_thread_id\": {}, \"guest_thread_id\": {}", line(k), x.index, x.native_thread, x.thread);
            _ = write!(f, ", \"in_guest\": {}, \"exception_address\": \"{:#x}\", {}", x.in_guest != 0, x.address, module(x.address));
            _ = write!(f, ", \"number_parameters\": {}, \"exception_information\": {}", x.parameters, Hex(kept));
            /* the third is what was thrown, the fourth the image that did */
            for (name, at) in [("throw_info", kept.get(2)), ("throw_image", kept.get(3))] {
                _ = write!(f, ", \"{name}\": {}", at.map_or("null".to_owned(), |at| format!("{{{}}}", module(*at))));
            }
            f.push('}');
        }
        f.push_str("\n ]},\n");
    }
}

/// The C functions of the header.
///
/// # Safety
/// As it says: what `fgo_journal_create` gave, and text that ends with a zero.
mod ffi {
    use super::*;

    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_journal_create(host: &Host) -> *mut Journal {
        // SAFETY: see the module.
        Box::into_raw(Box::new(unsafe { Journal::new(host) }))
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_journal_destroy(it: *mut Journal) {
        if !it.is_null() {
            // SAFETY: see the module.
            drop(unsafe { Box::from_raw(it) });
        }
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_journal_milestone(it: &Journal, index: u32, rva: &mut u32) -> u32 {
        let found = it.session(|s| s.milestones.get(index as usize).map(|m| m.rva));
        *rva = found.unwrap_or(*rva);
        found.is_some().into()
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_journal_first(it: &Journal, rva: u32, thread: i32) {
        it.first(rva, thread);
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_journal_functions(it: &Journal) -> u64 {
        it.session(|s| s.first.len() as u64)
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_journal_at_main(it: &Journal) {
        it.session(|s| {
            if s.at_main.is_none() && !s.first.is_empty() {
                s.at_main = Some(s.first.iter().map(|rva| it.entries(*rva)).collect());
            }
        });
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_journal_file(it: &Journal, op: *const c_char, path: *const c_char, root: u32, result: *const c_char, from: u64) {
        // SAFETY: see the module.
        let (op, path, result) = unsafe { (bytes(op), if path.is_null() { b"(null)" } else { bytes(path) }, bytes(result)) };
        let root = ["refused", "read-only root", "writable root"][root as usize];
        it.session(|s| s.files.push(Asked { op: op.into(), path: path.into(), result: result.into(), root, from }));
        let rest = format!(" (from {:x})", it.rva(from));
        it.log(&[b"FS ", op, b" \"", path, b"\" -> ", root.as_bytes(), b", ", result, rest.as_bytes()]);
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_journal_process(it: &Journal, command: *const c_char) {
        // SAFETY: see the module.
        let command = unsafe { bytes(command) };
        it.session(|s| s.processes.push(command.into()));
    }
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_journal_finish(it: &Journal, end: &End) -> u32 {
        // SAFETY: see the module.
        unsafe { it.finish(end) }.into()
    }
}

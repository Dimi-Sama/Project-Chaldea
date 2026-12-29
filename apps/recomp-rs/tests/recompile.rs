//! A small program of our own goes the whole way: compiled, translated to C, compiled again, and run next to the original.
#![cfg(all(windows, target_arch = "x86_64"))]
use std::{
    ffi::{CString, c_char, c_void},
    fs,
    path::{Path, PathBuf},
    process::Command,

    sync::{Mutex, OnceLock, atomic::AtomicBool},
};

use fgo_recomp::{
    compile::{self, Step},
    image::Image,
    lift::Decoder,
    map::{Func, Map, Set},
};

const BASE: u64 = 0x3_4000_0000;
const NAMES: &[&str] = &[
    "arithmetic", "shifts", "narrow", "divide", "wide", "compare", "bits", "table", "fibonacci", "store", "copy", "locked", "reals", "roots", "pointer", "jumps",
];
/// Compiled a second time with registers in local variables (promote.rs).
const PROMOTED: &[&str] = &["arithmetic", "divide", "table", "fibonacci", "reals"];

unsafe extern "system" {
    fn LoadLibraryW(name: *const u16) -> *mut c_void;
    fn GetProcAddress(library: *mut c_void, name: *const c_char) -> *mut c_void;
}

struct Library(*mut c_void);
// SAFETY: a library stays loaded; its handle and symbols are the same for every thread
unsafe impl Send for Library {}
// SAFETY: as above
unsafe impl Sync for Library {}
impl Library {
    fn open(path: &Path) -> Self {
        let wide: Vec<u16> = path.to_str().unwrap().replace('/', "\\").encode_utf16().chain([0]).collect();
        // SAFETY: a library this test has just made; it has no start code
        let library = unsafe { LoadLibraryW(wide.as_ptr()) };
        assert!(!library.is_null(), "{}: {}", path.display(), std::io::Error::last_os_error());
        Self(library)
    }
    fn symbol(&self, name: &str) -> *mut c_void {
        let name = CString::new(name).unwrap();
        // SAFETY: an open library and a C string
        let at = unsafe { GetProcAddress(self.0, name.as_ptr()) };
        assert!(!at.is_null(), "{name:?}");
        at
    }
}

/// A directory of its own under the build directory, empty at the start.
fn directory(name: &str) -> PathBuf {
    let dir = Path::new(env!("CARGO_TARGET_TMPDIR")).join(name);
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).unwrap();
    dir
}

/// The compiler as the package of the launcher holds it.
fn tools() -> &'static Path {
    static DIR: OnceLock<PathBuf> = OnceLock::new();
    DIR.get_or_init(|| {
        let llvm = PathBuf::from(std::env::var_os("FGO_LLVM").unwrap_or("C:/Program Files/LLVM".into()));
        let version = fs::read_dir(llvm.join("lib/clang")).expect("LLVM, or FGO_LLVM, is needed").next().unwrap().unwrap().path();
        let dir = directory("tools");
        for file in [llvm.join("bin/clang.exe"), llvm.join("bin/lld-link.exe"), version.join("lib/windows/clang_rt.builtins-x86_64.lib")] {
            fs::copy(&file, dir.join(file.file_name().unwrap())).unwrap_or_else(|e| panic!("{}: {e}", file.display()));
        }
        dir
    })
}

fn run(program: &str, args: &[&str]) {
    let out = Command::new(tools().join(program)).args(args).output().unwrap();
    assert!(out.status.success(), "{program}: {}{}", String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
}

/// The small program, made once: only one copy can be at its address.
fn program() -> &'static Path {
    static PATH: OnceLock<PathBuf> = OnceLock::new();
    PATH.get_or_init(|| make_program(&directory("program")))
}
fn loaded() -> &'static Library {
    static LIBRARY: OnceLock<Library> = OnceLock::new();
    LIBRARY.get_or_init(|| Library::open(program()))
}

/// The small program as a library that is always at BASE, where the translated code looks for its data.
fn make_program(dir: &Path) -> PathBuf {
    let (object, library) = (dir.join("program.obj"), dir.join("program.dll"));
    let source = Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/small/program.c");
    run("clang.exe", &["--target=x86_64-pc-windows-msvc", "-O2", "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-fno-jump-tables", "-ffunction-sections", "-c", source.to_str().unwrap(), "-o", object.to_str().unwrap()]);
    let (out, base) = (format!("/out:{}", library.display()), format!("/base:0x{BASE:x}"));
    run("lld-link.exe", &["/nologo", "/dll", "/noentry", "/nodefaultlib", "/machine:x64", "/fixed", "/noimplib", "/export:cases,DATA", &base, &out, object.to_str().unwrap()]);
    library
}

fn map(image: &Image, original: &Library) -> Map {
    let rva = |name: &str| (original.symbol(name) as u64 - BASE) as u32;
    let mut starts: Vec<(u32, &str)> = NAMES.iter().map(|n| (rva(n), *n)).collect();
    starts.sort_unstable();
    let decoder = Decoder::new(image).unwrap();
    let functions = starts.iter().enumerate().map(|(i, &(start, name))| {
        let end = starts.get(i + 1).map_or(u32::MAX, |n| n.0);
        let (mut at, mut count, mut switches) = (start, 0, Vec::new());
        // int3 fills the space between functions
        while at < end && image.bytes(at, 1).first().is_some_and(|b| *b != 0xcc) {
            if name == "jumps" && image.bytes(at, 2) == [0xff, 0xe0] {
                let table = rva("cases");
                let target = |k: u32| table.wrapping_add_signed(i32::from_le_bytes(image.bytes(table + 4 * k, 4).try_into().unwrap()));
                switches.push((at, (0..4).map(target).collect()));
            }
            at += decoder.decode(at).unwrap().len;
            count += 1;
        }
        Func { rva: start, runs: vec![(start, count)], switches, resume: vec![] }
    });
    let userops = compile::game_map().unwrap().userops;
    let sets = vec![Set { name: "pool".into(), chunks: functions.collect::<Vec<_>>().chunks(5).map(<[Func]>::to_vec).collect() }];
    let mut promoted: Vec<u32> = PROMOTED.iter().map(|n| rva(n)).collect();
    promoted.sort_unstable();
    Map { image_sha256: image.sha256(), userops, promoted, sets, ..Map::default() }
}

// ---- the runtime's side of the library (src/guest/boot/game_module.h)
#[repr(C)]
#[derive(Clone, Copy)]
struct Entry {
    rva: u32,
    f: unsafe extern "C" fn(*mut u8),
}
#[repr(C)]
struct Module {
    abi: u32,
    bytes: u32,
    cpu_bytes: u32,
    function_count: u32,
    functions: *const Entry,
    promoted_count: u32,
    promoted: *const Entry,
    entry_lean: *mut *const u8,
    calls_noted: *mut i32,
    image_sha256: *const c_char,
}
#[repr(C)]
struct Host {
    abi: u32,
    bytes: u32,
    calls: [*const c_void; 18],
}

static FUNCTIONS: Mutex<Vec<Entry>> = Mutex::new(Vec::new());

extern "C" fn enter(_: *mut u8, _: u32, _: u64) -> i32 {
    0
}
extern "C" fn nothing() {}
extern "C" fn unexpected() {
    eprintln!("the translated program called the runtime for something this program does not do");
    std::process::abort();
}
unsafe extern "C" fn call_indirect(s: *mut u8, target: u64, _: u32) {
    let f = FUNCTIONS.lock().unwrap().iter().find(|e| BASE + e.rva as u64 == target).expect("a function of the program").f;
    // SAFETY: a translated function and the processor state it was called with
    unsafe { f(s) }
}
unsafe extern "C" {
    fn memcpy(to: *mut c_void, from: *const c_void, n: usize) -> *mut c_void;
    fn memset(to: *mut c_void, value: i32, n: usize) -> *mut c_void;
}
extern "C" fn sqrtf(x: f32) -> f32 {
    x.sqrt()
}
extern "C" fn rint(x: f64) -> f64 {
    x.round_ties_even()
}

/// The translated function, called as the Windows convention says; checks what a function must leave as it was.
fn translated(name: &str, f: unsafe extern "C" fn(*mut u8), cpu_bytes: usize, a: u64, b: u64) -> u64 {
    const KEPT: [usize; 7] = [0x18, 0x28, 0x30, 0x38, 0xa0, 0xa8, 0xb0]; // rbx rbp rsi rdi r12 r13 r14
    let mut cpu = vec![0u128; cpu_bytes / 16 + 1];
    let mut stack = vec![0u128; 4096];
    let state = cpu.as_mut_ptr().cast::<u8>();
    // rsp is 8 past a multiple of 16 at the first instruction; the caller leaves 32 bytes above the return address
    let sp = stack.as_mut_ptr() as u64 + 4000 * 16 + 8;
    // SAFETY: every offset is inside the state (lift_rt.h), and the functions stay inside the stack
    unsafe {
        let register = |at: usize| state.add(at).cast::<u64>();
        for (i, at) in KEPT.into_iter().enumerate() {
            register(at).write(0x1111 * (i as u64 + 1));
        }
        register(0x20).write(sp);
        register(0x8).write(a);
        register(0x10).write(b);
        f(state);
        assert_eq!(register(0x20).read(), sp + 8, "{name}: the stack pointer");
        for (i, at) in KEPT.into_iter().enumerate() {
            assert_eq!(register(at).read(), 0x1111 * (i as u64 + 1), "{name}: register at 0x{at:x}");
        }
        register(0).read()
    }
}

#[test]
fn a_recompiled_program_gives_the_same_results() {
    let dir = directory("same results");
    let path = program();
    let original = loaded();
    assert_eq!(original.0 as u64, BASE, "the program is not where its data is expected");
    let image = Image::parse(fs::read(path).unwrap()).unwrap();
    assert_eq!(image.base, BASE);
    let map = map(&image, original);
    let out = dir.join("made/fgo-game.dll");
    let steps = Mutex::new(Vec::new());
    compile::make(&image, &map, tools(), &dir.join("work"), &out, &|s| steps.lock().unwrap().push(s), &AtomicBool::new(false)).unwrap();
    let steps = steps.into_inner().unwrap();
    let total = map.sets[0].chunks.len() + 2;
    assert_eq!((steps.first(), steps.last()), (Some(&Step::Compiling { done: 0, total }), Some(&Step::Linking)));
    assert!(steps.contains(&Step::Compiling { done: total, total }));
    assert!(!dir.join("work").exists(), "the work directory stays behind");

    let made = Library::open(&out);
    let (stop, skip) = (unexpected as *const c_void, nothing as *const c_void);
    let host = Box::leak(Box::new(Host {
        abi: 1,
        bytes: size_of::<Host>() as u32,
        calls: [
            stop, enter as _, skip, call_indirect as _, stop, stop, stop, stop, stop, stop, skip, skip, stop, stop, memcpy as _, memset as _, sqrtf as _, rint as _,
        ],
    }));
    // SAFETY: the one export of the library, and its documented type
    let module = unsafe {
        let open: unsafe extern "C" fn(*const Host) -> *const Module = std::mem::transmute(made.symbol("fgo_game_module_open"));
        host.abi = 2;
        assert!(open(host).is_null(), "a runtime of another version is refused");
        host.abi = 1;
        &*open(host)
    };
    assert_eq!((module.abi, module.bytes as usize, module.function_count as usize), (1, size_of::<Module>(), NAMES.len()));
    // SAFETY: the tables of the library, with their lengths
    let (functions, promoted) = unsafe { (std::slice::from_raw_parts(module.functions, NAMES.len()).to_vec(), std::slice::from_raw_parts(module.promoted, module.promoted_count as usize)) };
    assert_eq!(promoted.iter().map(|e| e.rva).collect::<Vec<_>>(), map.promoted);
    FUNCTIONS.lock().unwrap().clone_from(&functions);

    let edges = [0, 1, 2, 7, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0x7fff_ffff, 0x8000_0000, 0xffff_ffff, 0x7fff_ffff_ffff_ffff, 0x8000_0000_0000_0000, u64::MAX];
    let mut inputs: Vec<(u64, u64)> = edges.iter().flat_map(|a| edges.iter().map(|b| (*a, *b))).collect();
    let mut seed = 0x1234_5678_9abc_def1u64;
    let mut next = || {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        seed >> (seed & 31)
    };
    inputs.extend((0..3000).map(|_| (next(), next())));
    for name in NAMES {
        let at = original.symbol(name);
        // SAFETY: every function of the program takes two numbers and gives one back
        let native: unsafe extern "C" fn(u64, u64) -> u64 = unsafe { std::mem::transmute(at) };
        let rva = (at as u64 - BASE) as u32;
        let versions: Vec<_> = functions.iter().chain(promoted).filter(|e| e.rva == rva).collect();
        assert_eq!(versions.len(), 1 + PROMOTED.contains(name) as usize, "{name}");
        for &(a, b) in &inputs {
            // SAFETY: as above
            let expected = unsafe { native(a, b) };
            for (i, e) in versions.iter().enumerate() {
                assert_eq!(translated(name, e.f, module.cpu_bytes as usize, a, b), expected, "{name}({a:#x}, {b:#x}), version {i}");
            }
        }
    }
}

#[test]
fn another_program_is_refused_and_nothing_is_left() {
    let dir = directory("refused");
    let path = program();
    let before = fs::read(path).unwrap();
    let (work, out) = (dir.join("work"), dir.join("made/fgo-game.dll"));
    let prepare = |game: &Path| compile::prepare(game, tools(), &work, &out, &|_| (), &AtomicBool::new(false)).unwrap_err();
    assert!(prepare(path).contains("not the program of version 11.51"));
    fs::write(dir.join("text.exe"), "not a program").unwrap();
    assert!(prepare(&dir.join("text.exe")).contains("not a 64-bit Windows program"));
    assert!(prepare(&dir.join("absent.exe")).contains("absent.exe"));
    assert!(!work.exists() && !out.exists());
    assert_eq!(fs::read(path).unwrap(), before);
}

#[test]
fn it_can_be_stopped_and_taken_up_again() {
    let dir = directory("stopped");
    let path = program();
    let original = loaded();
    let image = Image::parse(fs::read(path).unwrap()).unwrap();
    let map = map(&image, original);
    let (work, out, cancel) = (dir.join("work"), dir.join("fgo-game.dll"), AtomicBool::new(false));
    let stop_after_one = |s| if matches!(s, Step::Compiling { done: 1, .. }) { cancel.store(true, std::sync::atomic::Ordering::Relaxed) };
    let made = || fs::read_dir(&work).unwrap().flatten().filter(|e| e.file_name().to_str().unwrap().ends_with(".o") && !e.file_name().to_str().unwrap().contains(".part")).count();
    let end = compile::make(&image, &map, tools(), &work, &out, &stop_after_one, &cancel);
    assert_eq!(end.unwrap_err(), compile::CANCELLED);
    assert!(!out.exists() && made() >= 1);
    compile::make(&image, &map, tools(), &work, &out, &|_| (), &AtomicBool::new(false)).unwrap();
    assert!(out.is_file() && !work.exists());
    // without the compiler: said by name
    let error = compile::make(&image, &map, &dir, &work, &out, &|_| (), &AtomicBool::new(false)).unwrap_err();
    assert!(error.starts_with("missing: ") && error.contains("clang"), "{error}");
}

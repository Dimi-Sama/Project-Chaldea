//! The player's side: their `ago.exe` -> the game library the runtime loads. Needs only the compiler and the linker that come
//! with the program; no development kit. What was compiled before an interruption is kept and used again.
use std::ffi::OsString;
use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::{LazyLock, Mutex};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::time::Duration;

use regex::Regex;
use ring::digest::{Context, SHA256};

use crate::Result;
use crate::image::{Image, hex};
use crate::map::Map;
use crate::translate;

/// The one build of the game the runtime knows (11.51).
pub const GAME_MAP: &[u8] = include_bytes!("../maps/game-1151.map");

/// What a battle runs most: which branches and which functions (scripts/recomp/profile.sh). Numbers only, nothing of the game's
/// code. The compiler lays the code out for it; a function it does not fit any more is compiled as if there was none.
const BATTLE: &[u8] = include_bytes!("../maps/battle-1151.profdata.gz");

macro_rules! runtime_files {
    ($($name:literal),* $(,)?) => { &[$(($name, include_str!(concat!("../../../src/guest/boot/", $name)))),*] };
}
/// What the translated code is compiled against: the files of the runtime this program was built with.
const HEADERS: &[(&str, &str)] = runtime_files![
    "portable_instr.h",
    "memory_instr.h",
    "guest_memory_order.h",
    "game_module.h",
    "executor/lift_rt.h",
    "executor/lift_userops.h",
    "executor/boot_instr.h",
    "executor/eh_instr.h",
    "module/include/stdint.h",
    "module/include/string.h",
    "module/game_module_glue.c",
];

const FLAGS: &[&str] = &["-std=c11", "-O2", "-w", "-DNDEBUG", "-DFGO_LIFT_LOCAL_FLAGS=1", "-fwrapv", "-ffp-contract=off", "-fno-strict-aliasing", "-ffunction-sections", "-nostdinc"];
/// The library is made for the computer it is made on; FGO_RECOMP_LINUX checks the Linux one from Windows.
fn for_windows() -> bool {
    cfg!(windows) && std::env::var_os("FGO_RECOMP_LINUX").is_none()
}
/// The compiled parts of the Linux library also fit a PlayStation 5 (console.rs): the same calls, and nothing of the system in them.
fn host_flags(windows: bool) -> &'static [&'static str] {
    if windows { &["--target=x86_64-pc-windows-msvc"] } else { &["--target=x86_64-linux-gnu", "-fPIC", "-fvisibility=hidden"] }
}

const V3: &[&str] = &["-march=x86-64-v3"];
/// The library is only for this computer, so it may use what its processor has. Fused operations stay off (FLAGS): they would
/// change the game's results.
fn processor() -> &'static [&'static str] {
    #[cfg(target_arch = "x86_64")]
    if is_x86_feature_detected!("avx2")
        && is_x86_feature_detected!("bmi1")
        && is_x86_feature_detected!("bmi2")
        && is_x86_feature_detected!("fma")
        && is_x86_feature_detected!("f16c")
        && is_x86_feature_detected!("lzcnt")
        && is_x86_feature_detected!("movbe")
    {
        return V3;
    }
    &[]
}

/// No address of the game is ever inside the structure that holds its registers. Told so, the compiler keeps registers in the
/// processor's own across the game's stores instead of reading them back each time. It takes two promises: the pointer to the
/// structure is the only way to it (`restrict`), and no function that receives the pointer keeps it (`noescape`).
fn registers_apart(text: String) -> String {
    static DECLARED: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"(?m)^(\w[\w ]*\()((?:struct cpu|cpu_t) \*)([^{\n]*\)\s*;)").unwrap());
    DECLARED.replace_all(&text.replace("(cpu_t *s) {", "(cpu_t *restrict s) {"), "${1}__attribute__((noescape)) $2$3").into_owned()
}
/// With it, the compiler looks at every use of that pointer before it believes the second promise; it stops at 100 by default,
/// and a function of the game has thousands.
const ALL_USES: &[&str] = &["-mllvm", "-capture-tracking-max-uses-to-explore=100000"];

/// FGO_RECOMP_PROFILE is for who makes this program: `count` (the library counts what it runs), `none`, or a file.
#[derive(Clone, Debug, PartialEq)]
enum Profile {
    Battle,
    None,
    Count,
    File(PathBuf),
}
fn profile() -> Profile {
    match std::env::var_os("FGO_RECOMP_PROFILE") {
        None => Profile::Battle,
        Some(v) if v == "none" => Profile::None,
        Some(v) if v == "count" => Profile::Count,
        Some(v) => Profile::File(v.into()),
    }
}
/// The compiler's options for it; `work` keeps the file they name.
fn profile_flags(work: &Path) -> Result<Vec<OsString>> {
    Ok(match profile() {
        Profile::Battle => {
            let file = work.join("battle.profdata");
            let mut text = Vec::new();
            flate2::read::GzDecoder::new(BATTLE).read_to_end(&mut text).map_err(io(&file))?;
            write(&file, &text)?;
            vec![joined("-fprofile-use=", &file)]
        }
        Profile::None => Vec::new(),
        Profile::Count => vec!["-fprofile-generate".into()],
        Profile::File(file) => vec![joined("-fprofile-use=", &file)],
    })
}
fn joined(option: &str, path: &Path) -> OsString {
    let mut s = OsString::from(option);
    s.push(path);
    s
}

pub const LIBRARY: &str = if cfg!(windows) { "fgo-game.dll" } else { "libfgo-game.so" };
const COMPILER: &str = if cfg!(windows) { "clang.exe" } else { "clang" };
/// mold on Linux: one file that runs on any distribution, unlike the official build of lld.
fn linker() -> &'static str {
    if for_windows() { "lld-link.exe" } else if cfg!(windows) { "ld.lld.exe" } else { "mold" }
}
fn support() -> &'static str {
    if for_windows() { "clang_rt.builtins-x86_64.lib" } else { "libclang_rt.builtins.a" }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Step {
    Checking,
    /// Translated and compiled parts, of how many.
    Compiling { done: usize, total: usize },
    Linking,
}

pub const CANCELLED: &str = "cancelled";

/// Changes whenever a prepared library no longer fits this program.
pub fn build_id() -> String {
    build_id_for(for_windows(), processor())
}
fn build_id_for(windows: bool, processor: &[&str]) -> String {
    let mut c = Context::new(&SHA256);
    c.update(env!("CARGO_PKG_VERSION").as_bytes());
    c.update(GAME_MAP);
    for (name, text) in HEADERS {
        c.update(name.as_bytes());
        c.update(text.replace('\r', "").as_bytes());
    }
    c.update(registers_apart("void f(cpu_t *s);\nvoid f(cpu_t *s) {".into()).as_bytes());
    FLAGS.iter().chain(ALL_USES).chain(host_flags(windows)).chain(processor).for_each(|f| c.update(f.as_bytes()));
    match profile() {
        Profile::Battle => c.update(BATTLE),
        Profile::None => {}
        Profile::Count => c.update(b"count"),
        Profile::File(file) => c.update(&fs::read(file).unwrap_or_default()),
    }
    hex(&c.finish().as_ref()[..8])
}

pub fn game_map() -> Result<Map> {
    Map::load(GAME_MAP)
}

pub(crate) fn io(path: &Path) -> impl Fn(std::io::Error) -> String + '_ {
    move |e| format!("{}: {e}", path.display())
}

pub(crate) fn command(program: &Path) -> Command {
    let mut c = Command::new(program);
    c.stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::piped());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        const BELOW_NORMAL_NO_WINDOW: u32 = 0x4000 | 0x0800_0000;
        c.creation_flags(BELOW_NORMAL_NO_WINDOW);
    }
    c
}

/// Runs a tool to its end, or stops it when the player cancels.
pub(crate) fn run(mut c: Command, cancel: &AtomicBool) -> Result<()> {
    let name = c.get_program().to_string_lossy().into_owned();
    let mut child: Child = c.spawn().map_err(|e| format!("{name}: {e}"))?;
    let mut pipe = child.stderr.take().expect("stderr is piped");
    let reader = std::thread::spawn(move || {
        let mut text = Vec::new();
        let _ = std::io::Read::read_to_end(&mut pipe, &mut text);
        String::from_utf8_lossy(&text).into_owned()
    });
    let status = loop {
        if let Some(s) = child.try_wait().map_err(|e| e.to_string())? {
            break s;
        }
        if cancel.load(Ordering::Relaxed) {
            let _ = child.kill();
            let _ = child.wait();
            return Err(CANCELLED.into());
        }
        std::thread::sleep(Duration::from_millis(20));
    };
    let text = reader.join().unwrap_or_default();
    if status.success() { Ok(()) } else { Err(format!("{name} failed ({status}): {}", text.lines().take(12).collect::<Vec<_>>().join("\n"))) }
}

/// Free memory in bytes, if the system says.
fn free_memory() -> Option<u64> {
    #[cfg(windows)]
    {
        #[repr(C)]
        struct Status {
            length: u32,
            load: u32,
            values: [u64; 7],
        }
        unsafe extern "system" {
            fn GlobalMemoryStatusEx(status: *mut Status) -> i32;
        }
        let mut s = Status { length: size_of::<Status>() as u32, load: 0, values: [0; 7] };
        // SAFETY: the structure has the documented layout and its length is set
        (unsafe { GlobalMemoryStatusEx(&mut s) } != 0).then_some(s.values[1])
    }
    #[cfg(not(windows))]
    {
        let text = fs::read_to_string("/proc/meminfo").ok()?;
        let line = text.lines().find_map(|l| l.strip_prefix("MemAvailable:"))?;
        Some(line.trim().trim_end_matches("kB").trim().parse::<u64>().ok()? * 1024)
    }
}

/// One compiler per processor thread, fewer when memory is short.
fn workers() -> usize {
    const EACH: u64 = 900 << 20; /* the largest parts take 0.6 to 1.2 GB */
    let cpus = std::thread::available_parallelism().map_or(4, |n| n.get());
    let by_memory = free_memory().map_or(4, |m| (m.saturating_sub(1 << 30) / EACH) as usize);
    cpus.min(by_memory).max(1)
}

/// Writes a file whole or not at all.
fn write(path: &Path, bytes: &[u8]) -> Result<()> {
    let part = path.with_extension("part");
    fs::write(&part, bytes).map_err(io(&part))?;
    fs::rename(&part, path).map_err(io(path))
}

enum Part<'a> {
    Chunk(&'a str, usize, &'a [crate::map::Func]),
    Promoted,
    Glue,
}

/// Makes `out` (the library) from the game program. `tools` holds the compiler, `work` the parts already made; both are only
/// used here, and `work` is removed after success. The game program is only read.
pub fn prepare(game: &Path, tools: &Path, work: &Path, out: &Path, progress: &(dyn Fn(Step) + Sync), cancel: &AtomicBool) -> Result<()> {
    progress(Step::Checking);
    let map = game_map()?;
    let image = Image::parse(fs::read(game).map_err(io(game))?)?;
    if image.sha256() != map.image_sha256 {
        return Err("this ago.exe is not the program of version 11.51".into());
    }
    make(&image, &map, tools, work, out, progress, cancel)
}

/// `prepare` for any program and its map.
pub fn make(image: &Image, map: &Map, tools: &Path, work: &Path, out: &Path, progress: &(dyn Fn(Step) + Sync), cancel: &AtomicBool) -> Result<()> {
    let (linker, support) = (tools.join(linker()), tools.join(support()));
    for tool in [&tools.join(COMPILER), &linker, &support] {
        if !tool.is_file() {
            return Err(format!("missing: {}", tool.display()));
        }
    }
    let objects = objects(image, map, tools, work, for_windows(), processor(), progress, cancel)?;

    progress(Step::Linking);
    if profile() == Profile::Count {
        return Err("the parts that count are made: link them with the compiler's counting library (scripts/recomp/profile.sh)".into());
    }
    let list = listed(&objects, work)?;
    let parent = out.parent().ok_or("no output directory")?;
    fs::create_dir_all(parent).map_err(io(parent))?;
    let made = work.join(LIBRARY);
    let mut c = command(&linker);
    if for_windows() {
        c.args(["/nologo", "/dll", "/noentry", "/nodefaultlib", "/machine:x64", "/Brepro", "/noimplib"]).arg(joined("/out:", &made)).arg(joined("@", &list)).arg(&support);
    } else {
        c.args(["-shared", "--no-undefined", "-z", "noexecstack", "--gc-sections", "--eh-frame-hdr"]).arg("-o").arg(&made).arg(joined("@", &list)).arg(&support);
    }
    run(c, cancel)?;
    // beside the final name first: the work directory may be on another disk
    let part = out.with_extension("part");
    fs::copy(&made, &part).map_err(io(&part))?;
    fs::rename(&part, out).map_err(io(out))?;
    /* FGO_RECOMP_KEEP: for those who measure or link again */
    if std::env::var_os("FGO_RECOMP_KEEP").is_none() {
        let _ = fs::remove_dir_all(work);
    }
    Ok(())
}

/// The parts for a PlayStation 5, whose processor is known.
pub(crate) fn console_objects(image: &Image, map: &Map, tools: &Path, work: &Path, progress: &(dyn Fn(Step) + Sync), cancel: &AtomicBool) -> Result<Vec<PathBuf>> {
    objects(image, map, tools, work, false, V3, progress, cancel)
}
/// The names of `objects` in a file, for a linker.
pub(crate) fn listed(objects: &[PathBuf], work: &Path) -> Result<PathBuf> {
    let list = work.join("objects.txt");
    let quoted: String = objects.iter().map(|o| format!("\"{}\"\n", o.display().to_string().replace('\\', "/"))).collect();
    fs::write(&list, quoted).map_err(io(&list))?;
    Ok(list)
}

#[allow(clippy::too_many_arguments)]
fn objects(image: &Image, map: &Map, tools: &Path, work: &Path, windows: bool, processor: &'static [&'static str], progress: &(dyn Fn(Step) + Sync), cancel: &AtomicBool) -> Result<Vec<PathBuf>> {
    let clang = tools.join(COMPILER);
    if !clang.is_file() {
        return Err(format!("missing: {}", clang.display()));
    }
    let include = work.join("include");
    for (name, text) in HEADERS {
        let to = include.join(name);
        fs::create_dir_all(to.parent().unwrap()).map_err(io(&to))?;
        write(&to, registers_apart(text.replace('\r', "")).as_bytes())?;
    }
    // the tables of the whole program, needed by every part, come from a first quick pass
    let threads = std::thread::available_parallelism().map_or(4, |n| n.get());
    let (functions, table) = translate::tables(map, &translate::chunks(image, map, threads, |_, _, _| {
        if cancel.load(Ordering::Relaxed) { Err(CANCELLED.into()) } else { Ok(()) }
    })?);
    write(&include.join("lift_funcs.h"), registers_apart(functions).as_bytes())?;
    write(&include.join("lift_table.h"), table.as_bytes())?;

    let laid_out = profile_flags(work)?;

    let mut parts: Vec<Part> = map.sets.iter().flat_map(|s| s.chunks.iter().enumerate().map(|(i, c)| Part::Chunk(&s.name, i, c))).collect();
    parts.push(Part::Promoted);
    parts.push(Part::Glue);
    let (total, done, id) = (parts.len(), AtomicUsize::new(0), build_id_for(windows, processor));
    progress(Step::Compiling { done: 0, total });
    let objects = Mutex::new(Vec::new());
    let start = || crate::lift::Lifter::new(image, map);
    translate::parallel(&parts, workers(), start, |lifter, part| {
        if cancel.load(Ordering::Relaxed) {
            return Err(CANCELLED.into());
        }
        let name = match part {
            Part::Chunk(set, n, _) => format!("{set}-{n:04}"),
            Part::Promoted => "promoted".into(),
            Part::Glue => "glue".into(),
        };
        let object = work.join(format!("{name}-{id}.o"));
        if !object.is_file() {
            let source = work.join(format!("{name}.c"));
            let text = match part {
                Part::Chunk(_, _, functions) => translate::chunk(lifter, functions, &mut Default::default())?,
                Part::Promoted => crate::promote::file(image, map)?,
                Part::Glue => format!("#define FGO_GAME_IMAGE_SHA256 \"{}\"\n#include \"module/game_module_glue.c\"\n", map.image_sha256),
            };
            fs::write(&source, registers_apart(text)).map_err(io(&source))?;
            let part = work.join(format!("{name}.part.o"));
            let mut c = command(&clang);
            c.args(host_flags(windows)).args(FLAGS).args(ALL_USES).args(processor).args(&laid_out);
            for dir in ["module/include", "executor", ""] {
                c.arg("-I").arg(include.join(dir));
            }
            c.arg("-include").arg(include.join("portable_instr.h")).arg("-c").arg(&source).arg("-o").arg(&part);
            run(c, cancel)?;
            fs::rename(&part, &object).map_err(io(&object))?;
            let _ = fs::remove_file(&source);
        }
        objects.lock().unwrap().push(object);
        progress(Step::Compiling { done: done.fetch_add(1, Ordering::Relaxed) + 1, total });
        Ok(())
    })?;

    let mut objects = objects.into_inner().unwrap();
    objects.sort();
    Ok(objects)
}

//! The game's graphics commands on their way to the renderer (contract: `src/guest/boot/executor/guest_commands.h`).
use super::{
    drawing::Snapshot,
    eh::machine::{Cpu, Machine, R8, R9, RAX, RCX, RDX},
};
use crate::graphics::stream::Args;
use std::{
    collections::HashMap,
    ffi::{CStr, CString, c_char, c_int, c_void},
    fmt::{Arguments, Write as _},
    fs::{self, File},
    io::{BufWriter, Write},
    path::PathBuf,
};

/// `fgo_command_slot`
#[repr(C)]
pub struct Slot {
    slot: u32,
    name: *const c_char,
}
/// `fgo_command_info`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Info {
    name: *const c_char,
    buffers: u32,
    key: u32,
    flags: u32,
    arguments: u32,
}
/// `fgo_commands_host`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Host {
    directory: *const c_char,
    image: u64,
    image_bytes: u64,
    slots: *const Slot,
    slot_count: u32,
    trace: u32,
    trace_from: u32,
    arguments: unsafe extern "C" fn(*const c_char) -> u32,
    direct: unsafe extern "C" fn(*mut c_void, *const c_char, u32, u64, u64, u64, u64, *const u64) -> c_int,
    call: unsafe extern "C" fn(*const c_char, *const Args, *mut u64) -> u32,
    lists: unsafe extern "C" fn(*mut Cpu, *const Args, u64, u64, u32, u64) -> *const Snapshot,
    observe: unsafe extern "C" fn(*mut Cpu, *const Info, *const Args, u64, u32),
    function: unsafe extern "C" fn(u64) -> u32,
    pass: unsafe extern "C" fn() -> u32,
    sources: unsafe extern "C" fn() -> u32,
    log: unsafe extern "C" fn(*const c_char),
}
/// `fgo_commands_firsts`
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Firsts {
    direct: u32,
    address_consumer: u32,
    shader: u32,
    shader_stage: u32,
    shader_bytes: u32,
    shader_in_image: u32,
    draw: u32,
    draw_function: u32,
    draw_mode: u32,
    draw_count: u32,
    draw_instances: u32,
    draw_pass: u32,
    draw_indexed: u32,
    draw_index_type: u32,
    draw_batches: u32,
    draw_name: [u8; 48],
}

/* FGO_COMMAND_* */
const LISTS: u32 = 1;
const SOURCE: u32 = 2;
const DRAW: u32 = 4;
const ADDRESS_RANGE: u32 = 8;
const BUFFER_RANGE: u32 = 16;
const BUFFER_BASE: u32 = 32;
const SHADER: u32 = 64;
/// FGO_BINDS_*
#[derive(Clone, Copy)]
enum Key {
    None = 0,
    ActiveTexture,
    Nothing,
    First,
    Both,
    Texture,
}
/// FGO_COMMANDS_* other than DONE, with the renderer's status.
enum Stop {
    Unknown = 1,
    Lists = 2,
    Refused = 3,
}

/// The cells of the table that are looked at, one after the other in the image, of 8 bytes each.
const CELLS: usize = 512;
const NONE: Info = Info { name: std::ptr::null(), buffers: 0, key: 0, flags: 0, arguments: 0 };
static UNKNOWN: Shared = Shared(Info { name: c"unknown-slot".as_ptr(), ..NONE });
struct Shared(Info);
// SAFETY: a constant text and numbers.
unsafe impl Sync for Shared {}

const ELEMENT_RANGE: u32 = 0x8f29;
const TRACE_ROWS: u64 = 400_000;
const SOURCES: u32 = 4096;
const UNAVAILABLE: u32 = crate::Status::Unavailable as u32;

/// What a command is, by its name: which of `FGO_BUFFERS_*`, what tells its binding, and its flags.
fn kind(name: &str) -> (u32, Key, u32) {
    match name {
        "glBindBuffer" => (1, Key::First, 0),
        "glDeleteBuffers" => (2, Key::None, 0),
        "glUnmapNamedBuffer" => (3, Key::None, 0),
        "glMapNamedBufferRange" => (4, Key::None, 0),
        "glMapBufferRange" => (5, Key::None, 0),
        "glNamedBufferSubData" => (6, Key::None, 0),
        "glFlushMappedNamedBufferRange" => (7, Key::None, 0),
        "glCopyNamedBufferSubData" => (8, Key::None, 0),
        "glGetNamedBufferParameterui64vNV" => (9, Key::None, 0),
        "glMakeNamedBufferResidentNV" => (10, Key::None, 0),
        "glActiveTexture" => (0, Key::ActiveTexture, 0),
        "glUseProgram" | "glBindVertexArray" => (0, Key::Nothing, 0),
        "glBindFramebuffer" | "glBindTextureUnit" | "glBindSampler" => (0, Key::First, 0),
        "glBindTexture" => (0, Key::Texture, 0),
        "glBufferAddressRangeNV" => (0, Key::Both, ADDRESS_RANGE),
        "glBindBufferRange" => (0, Key::Both, BUFFER_RANGE),
        "glBindBufferBase" => (0, Key::Both, BUFFER_BASE),
        "glShaderSource" => (0, Key::None, SOURCE),
        "glCreateShader" => (0, Key::None, SHADER),
        "glDispatchCompute" => (0, Key::None, DRAW),
        "glMultiDrawElementsBaseVertex" => (0, Key::None, LISTS | DRAW),
        _ if name.starts_with("glDraw") || name.starts_with("glMultiDraw") => (0, Key::None, DRAW),
        _ => (0, Key::None, 0),
    }
}

/// `fgo_commands`
pub struct Commands {
    host: Host,
    directory: PathBuf,
    first: u32,
    table: Box<[Info; CELLS]>,
    trace: Option<BufWriter<File>>,
    trace_rows: u64,
    boundary_noted: bool,
    /// The bytes of the element range that the renderer last took: the index source of the sprites' multi-draw.
    range: Option<u64>,
    /// Of the shaders, by their number.
    stages: HashMap<u32, u32>,
    sources: u32,
    firsts: Firsts,
}
impl Commands {
    /// # Safety
    /// The host is as the header says; its functions and the names stay.
    unsafe fn new(host: &Host) -> Self {
        // SAFETY: the caller's.
        let (directory, slots) = unsafe {
            let slots = if host.slot_count == 0 { &[] } else { std::slice::from_raw_parts(host.slots, host.slot_count as usize) };
            (PathBuf::from(CStr::from_ptr(host.directory).to_string_lossy().into_owned()), slots)
        };
        let first = slots.iter().map(|s| s.slot).min().unwrap_or(u32::MAX);
        let mut table = Box::new([NONE; CELLS]);
        for s in slots {
            let at = s.slot - first;
            let Some(cell) = table.get_mut(at as usize / 8).filter(|cell| at.is_multiple_of(8) && cell.name.is_null()) else { continue };
            // SAFETY: the caller's.
            let (buffers, key, flags) = kind(&unsafe { CStr::from_ptr(s.name) }.to_string_lossy());
            let short = buffers == 0 && flags & (LISTS | SOURCE | SHADER) == 0;
            // SAFETY: the host's function, with a name.
            let arguments = if short { unsafe { (host.arguments)(s.name) } } else { 0 };
            *cell = Info { name: s.name, buffers, key: key as u32, flags, arguments };
        }
        let mut trace = (host.trace != 0).then(|| File::create(directory.join("gfx_trace.tsv")).ok().map(BufWriter::new)).flatten();
        if let Some(f) = &mut trace {
            _ = f.write_all(b"seq\tpass\tname\tret\tfn\ta0\ta1\ta2\ta3\ta4\ta5\ta6\ta7\tx0\tx1\tx2\tx3\tresult\tnote\n");
        }
        // SAFETY: numbers only.
        let firsts = unsafe { std::mem::zeroed() };
        let (stages, range) = (HashMap::new(), None);
        Self { host: *host, directory, first, table, trace, trace_rows: 0, boundary_noted: false, range, stages, sources: 0, firsts }
    }
    fn info(&self, slot: u32) -> &Info {
        let at = slot.wrapping_sub(self.first);
        match self.table.get(at as usize / 8) {
            Some(info) if at.is_multiple_of(8) && !info.name.is_null() => info,
            _ => &UNKNOWN.0,
        }
    }
    fn log(&self, text: Arguments) {
        if let Ok(text) = CString::new(text.to_string()) {
            // SAFETY: the host's function.
            unsafe { (self.host.log)(text.as_ptr()) }
        }
    }
    fn in_image(&self, at: u64) -> bool {
        at.checked_sub(self.host.image).is_some_and(|rva| rva < self.host.image_bytes)
    }
    fn rva(&self, at: u64) -> u64 {
        if self.in_image(at) { at - self.host.image } else { at }
    }
    fn function(&self, at: u64) -> u32 {
        // SAFETY: the host's function; any number will do.
        unsafe { (self.host.function)(at) }
    }
    fn ranged(&mut self, [kind, index, address, bytes]: [u64; 4]) {
        if (kind as u32, index as u32) == (ELEMENT_RANGE, 0) {
            self.range = (address != 0).then_some(bytes);
        }
    }
    /// # Safety
    /// The renderer's queue, on the game's thread.
    unsafe fn direct(&mut self, queue: *mut c_void, m: Machine, slot: u32) -> bool {
        let Info { name, arguments, flags, .. } = *self.info(slot);
        if arguments == 0 {
            return false;
        }
        let given = [RCX, RDX, R8, R9].map(|r| m.general(r));
        let ([a, b, c, d], sp) = (given, m.stack());
        // SAFETY: the caller's; the other arguments are on the game's stack.
        if unsafe { (self.host.direct)(queue, name, arguments, a, b, c, d, (sp + 0x28) as *const u64) } == 0 {
            return false;
        }
        if flags & ADDRESS_RANGE != 0 {
            self.ranged(given);
        }
        self.firsts.direct = self.firsts.direct.wrapping_add(1);
        m.set_general(RAX, 0);
        m.set_stack(sp + 8);
        true
    }
    fn call(&mut self, m: Machine, slot: u32) -> Result<(), (Stop, u32)> {
        let info = *self.info(slot);
        let flags = info.flags;
        let sp = m.stack();
        let ret = m.memory.get::<u64>(sp);
        let i = std::array::from_fn(|k| match k {
            0..4 => m.general([RCX, RDX, R8, R9][k]),
            _ => m.memory.get(sp + 8 + 8 * k as u64),
        });
        let given = Args { i, x: std::array::from_fn(|k| m.vector(k) as u64) };
        let mut args = Args { ..given };
        let lists = if flags & LISTS == 0 { None } else { Some(self.lists(m, &given, sp, ret).ok_or((Stop::Lists, 0))?) };
        let mut note = String::new();
        if let Some(l) = lists {
            args.i[1] = l.counts.as_ptr() as u64;
            args.i[3] = l.places.as_ptr() as u64;
            args.i[4] = u64::from(l.draws as u32);
            args.i[5] = l.added.as_ptr() as u64;
            if l.indices != 0 && !self.boundary_noted {
                self.boundary_noted = true;
                /* a diagnostic: the run goes on without it */
                _ = fs::write(self.directory.join("indexed-draw-boundary.json"), self.boundary(l, ret));
            }
            if self.trace.is_some() {
                note = format!("host snapshot: {} batches, {} indices", l.draws, l.indices);
            }
        }
        // SAFETY: the host's function.
        if flags & SOURCE != 0 && unsafe { (self.host.sources)() } != 0 {
            note = self.source(m, &given, ret);
        }
        // SAFETY: the host's functions, with what they are to have; `args` leads to lists that stay until the next call.
        let (status, result) = unsafe {
            (self.host.observe)(m.cpu(), &info, &given, ret, 0);
            let mut result = 0;
            ((self.host.call)(info.name, &args, &mut result), result)
        };
        match status {
            0 => {}
            UNAVAILABLE => return Err((Stop::Unknown, status)),
            _ => return Err((Stop::Refused, status)),
        }
        // SAFETY: the same.
        let pass = unsafe {
            (self.host.observe)(m.cpu(), &info, &given, ret, 1);
            (self.host.pass)()
        };
        if flags & SHADER != 0 {
            self.stages.insert(result as u32, given.i[0] as u32);
        }
        // SAFETY: a name of the table, which stays.
        let name = unsafe { CStr::from_ptr(info.name) };
        self.note_firsts(flags, name, &given, lists, ret, pass);
        self.write_trace(name, &given, result, &note, ret, pass);
        m.set_general(RAX, result);
        m.set_stack(sp + 8);
        Ok(())
    }
    /// The lists of a multi-draw, copied; they stay until the next call.
    fn lists<'a>(&self, m: Machine, given: &Args, sp: u64, ret: u64) -> Option<&'a Snapshot> {
        let (known, bytes) = (self.range.is_some().into(), self.range.unwrap_or(0));
        // SAFETY: the host's function; what it gives is null or stays until the next call.
        unsafe { (self.host.lists)(m.cpu(), given, sp, ret, known, bytes).as_ref() }.filter(|l| l.status == 0)
    }
    fn boundary(&self, l: &Snapshot, ret: u64) -> String {
        let (caller, function, draws, total) = (self.rva(ret), self.function(ret), l.draws, l.indices);
        let mut f = format!(
            r#"{{"scope":"DIAGNOSTIC_REACHED_CONTROL_ARRAYS_NOT_DRAW_PROOF","callerRva":{caller},"functionRva":{function},"operation":"glMultiDrawElementsBaseVertex","mode":4,"indexType":5123,"batchCount":{draws},"totalIndices":{total},"batches":["#
        );
        for (k, ((count, added), place)) in l.counts.iter().zip(&l.added).zip(&l.places).take(draws as usize).enumerate() {
            let comma = if k == 0 { "" } else { "," };
            _ = write!(f, r#"{comma}{{"count":{count},"baseVertex":{added},"indexByteOffset":{place}}}"#);
        }
        f + "]}\n"
    }
    /// Writes the source of a shader down once, and what is to be said of it.
    fn source(&mut self, m: Machine, given: &Args, ret: u64) -> String {
        let [shader, count, texts, lengths, ..] = given.i;
        if count as u32 != 1 || texts == 0 {
            return format!("{} strings", count as u32);
        }
        let at = m.memory.get::<u64>(texts);
        if at == 0 {
            return "null string".into();
        }
        let length = if lengths == 0 { -1 } else { m.memory.get::<i32>(lengths) };
        let text: Vec<u8> = match usize::try_from(length) {
            Ok(length) => (at..).take(length).map(|a| m.memory.get(a)).collect(),
            Err(_) => m.memory.text(at).collect(),
        };
        let hash = text.iter().fold(0xcbf2_9ce4_8422_2325u64, |h, c| (h ^ u64::from(*c)).wrapping_mul(0x100_0000_01b3));
        let (stage, bytes, in_image) = (self.stages.get(&(shader as u32)).copied().unwrap_or(0), text.len(), self.in_image(at));
        if self.firsts.shader == 0 {
            let rva = self.rva(ret);
            self.firsts.shader = rva as u32;
            self.firsts.shader_stage = stage;
            self.firsts.shader_bytes = bytes as u32;
            self.firsts.shader_in_image = in_image.into();
            let place = if in_image { "inside the image (read-only data)" } else { "in guest heap memory" };
            let function = self.function(ret);
            self.log(format_args!("FIRST GUEST SHADER SOURCE: ret={rva:x} fn={function:x} stage={stage:x} bytes={bytes} source {place}, fnv1a={hash:016x}"));
        }
        if self.sources < SOURCES {
            let folder = self.directory.join("shaders");
            _ = fs::create_dir(&folder);
            let path = folder.join(format!("{stage:04x}_{hash:016x}.glsl"));
            if !path.exists() && fs::write(path, &text).is_ok() {
                self.sources += 1;
            }
        }
        format!("stage {stage:x} bytes {bytes} fnv1a {hash:016x} {}", if in_image { "image" } else { "heap" })
    }
    fn note_firsts(&mut self, flags: u32, name: &CStr, given: &Args, lists: Option<&Snapshot>, ret: u64, pass: u32) {
        let [a, b, c, d, ..] = given.i;
        let rva = self.rva(ret);
        if flags & ADDRESS_RANGE != 0 {
            self.ranged([a, b, c, d]);
            if c != 0 && self.firsts.address_consumer == 0 {
                self.firsts.address_consumer = rva as u32;
                let (function, kind, index) = (self.function(ret), a as u32, b as u32);
                self.log(format_args!(
                    "FIRST RESOURCE ADDRESS CONSUMER: ret={rva:x} fn={function:x} kind={kind:x} index={index} length={d} pass={pass} (address value private)"
                ));
            }
        }
        if flags & DRAW != 0 && self.firsts.draw == 0 && lists.is_none_or(|l| l.indices != 0) {
            let (function, mode) = (self.function(ret), a as u32);
            let f = &mut self.firsts;
            (f.draw, f.draw_function, f.draw_mode, f.draw_pass) = (rva as u32, function, mode, pass);
            (f.draw_count, f.draw_instances, f.draw_indexed, f.draw_index_type, f.draw_batches) = match lists {
                Some(l) => (l.indices as u32, 1, 1, c as u32, l.draws as u32),
                None => (c as u32, d as u32, 0, 0, 1),
            };
            let length = name.count_bytes().min(f.draw_name.len() - 1);
            f.draw_name[..length].copy_from_slice(&name.to_bytes()[..length]);
            let name = name.to_string_lossy();
            self.log(format_args!("FIRST GUEST DRAW: {name} ret={rva:x} fn={function:x} mode={mode:x} a1={b:x} a2={c:x} a3={d:x} loop pass={pass}"));
        }
    }
    fn write_trace(&mut self, name: &CStr, given: &Args, result: u64, note: &str, ret: u64, pass: u32) {
        if self.trace.is_none() || self.trace_rows >= TRACE_ROWS || pass < self.host.trace_from {
            return;
        }
        self.trace_rows += 1;
        let mut row = format!("{}\t{pass}\t{}\t{:x}\t{:x}", self.trace_rows, name.to_string_lossy(), self.rva(ret), self.function(ret));
        for a in &given.i[..8] {
            _ = write!(row, "\t{a:x}");
        }
        for x in given.x {
            _ = write!(row, "\t{:08x}", x as u32);
        }
        _ = writeln!(row, "\t{result:x}\t{note}");
        if let Some(f) = &mut self.trace {
            _ = f.write_all(row.as_bytes());
        }
    }
}

mod ffi {
    use super::*;

    /// # Safety
    /// The host is what `guest_commands.h` says; its functions and names stay until `fgo_commands_destroy`.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_commands_create(host: &Host) -> *mut Commands {
        // SAFETY: the caller's.
        Box::into_raw(Box::new(unsafe { Commands::new(host) }))
    }
    /// # Safety
    /// Null or from `fgo_commands_create`, and not used afterwards.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_commands_destroy(it: *mut Commands) {
        if !it.is_null() {
            // SAFETY: the caller's.
            drop(unsafe { Box::from_raw(it) });
        }
    }
    #[unsafe(no_mangle)]
    extern "C" fn fgo_commands_info(it: &Commands, slot: u32) -> &Info {
        it.info(slot)
    }
    /// # Safety
    /// The renderer's queue; the calling thread's state, at a call of the game.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_commands_direct(it: &mut Commands, queue: *mut c_void, cpu: *mut Cpu, slot: u32) -> c_int {
        // SAFETY: the caller's.
        unsafe { it.direct(queue, Machine::new(cpu), slot) }.into()
    }
    /// # Safety
    /// The calling thread's state, at a call of the game.
    #[unsafe(no_mangle)]
    unsafe extern "C" fn fgo_commands_call(it: &mut Commands, cpu: *mut Cpu, slot: u32, status: &mut u32) -> u32 {
        // SAFETY: the caller's.
        let (outcome, said) = match it.call(unsafe { Machine::new(cpu) }, slot) {
            Ok(()) => (0, 0),
            Err((stop, said)) => (stop as u32, said),
        };
        *status = said;
        outcome
    }
    #[unsafe(no_mangle)]
    extern "C" fn fgo_commands_watching(it: &Commands) -> c_int {
        (it.trace.is_some() || it.firsts.draw == 0 || it.firsts.address_consumer == 0).into()
    }
    #[unsafe(no_mangle)]
    extern "C" fn fgo_commands_firsts_get(it: &Commands, out: &mut Firsts) {
        *out = it.firsts;
    }
    #[unsafe(no_mangle)]
    extern "C" fn fgo_commands_end(it: &mut Commands) {
        it.trace = None;
    }
}

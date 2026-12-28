//! Measurements and diagnostics of the driver (`vk_diagnostics.cpp` is the C++ version): the time of its calls
//! (`FGO_VK_CALL_TIMING`), the objects still there at the end (`FGO_VK_TRACK_OBJECTS`), and where a fault inside
//! `vkDestroyDevice` happened. The functions of the table are replaced by ones that call them; the callers do not change.
use super::{device::log, draws::ticks, funcs::Funcs};
use crate::engine::Diagnostics;
use ash::vk::{self, Handle};
use std::{
    collections::BTreeMap,
    ffi::{CStr, c_void},
    mem::offset_of,
    ptr,
    sync::{
        Mutex, MutexGuard, PoisonError,
        atomic::{AtomicBool, AtomicPtr, AtomicU64, Ordering::Relaxed},
    },
};

const COUNT: usize = size_of::<Funcs>() / size_of::<usize>();
/// The driver's functions that were replaced, at their place in the table. No function is replaced twice.
static REAL: [AtomicPtr<c_void>; COUNT] = [const { AtomicPtr::new(ptr::null_mut()) }; COUNT];

/// # Safety
/// `F` is the type of the function at this address.
unsafe fn function<F: Copy>(address: *mut c_void) -> F {
    const { assert!(size_of::<F>() == size_of::<*mut c_void>()) }
    // SAFETY: the caller's; the sizes are the same.
    unsafe { std::mem::transmute_copy(&address) }
}
fn real<F: Copy, const AT: usize>() -> F {
    // SAFETY: only a function of this type is stored here, before anyone can call its stand-in.
    unsafe { function(REAL[AT].load(Relaxed)) }
}

/* the time of the calls */
/// Which numbers of `Times` a call belongs to.
const RECORDING: usize = 0;
const DESCRIPTORS: usize = 1;
const SUBMISSION: usize = 2;
const PRESENTATION: usize = 3;
/// The renderer's numbers, by group: `[u64; 5]` each.
static TICKS: AtomicPtr<AtomicU64> = AtomicPtr::new(ptr::null_mut());
static CALLS: AtomicPtr<AtomicU64> = AtomicPtr::new(ptr::null_mut());

fn count(group: usize, since: u64) {
    let time = ticks().wrapping_sub(since);
    // SAFETY: `time_calls` had them for good; every group is below 5.
    unsafe {
        (*TICKS.load(Relaxed).add(group)).fetch_add(time, Relaxed);
        (*CALLS.load(Relaxed).add(group)).fetch_add(1, Relaxed);
    }
}
/// `timed::<n>`: what stands in for a function of n arguments; `wrap::<n>` keeps the real one and gives the stand-in.
macro_rules! timed {
    ($($timed:ident $wrap:ident($($a:ident: $A:ident),*);)*) => {$(
        #[allow(clippy::too_many_arguments)]
        unsafe extern "system" fn $timed<R, $($A,)* const AT: usize, const GROUP: usize>($($a: $A),*) -> R {
            let f = real::<unsafe extern "system" fn($($A),*) -> R, AT>();
            let since = ticks();
            // SAFETY: the caller's call.
            let answer = unsafe { f($($a),*) };
            count(GROUP, since);
            answer
        }
        fn $wrap<R, $($A,)* const AT: usize, const GROUP: usize>(f: unsafe extern "system" fn($($A),*) -> R) -> *mut c_void {
            REAL[AT].store(f as *mut c_void, Relaxed);
            $timed::<R, $($A,)* AT, GROUP> as *mut c_void
        }
    )*};
}
timed! {
    timed1 wrap1(a: A);
    timed2 wrap2(a: A, b: B);
    timed3 wrap3(a: A, b: B, c: C);
    timed4 wrap4(a: A, b: B, c: C, d: D);
    timed5 wrap5(a: A, b: B, c: C, d: D, e: E);
    timed6 wrap6(a: A, b: B, c: C, d: D, e: E, f1: F);
    timed7 wrap7(a: A, b: B, c: C, d: D, e: E, f1: F, g: G);
    timed8 wrap8(a: A, b: B, c: C, d: D, e: E, f1: F, g: G, h: H);
}
macro_rules! time {
    ($table:ident; $($group:ident: $($wrap:ident $(<$hole:tt>)* [$($name:ident)*])*;)*) => {$($($(
        if let Some(f) = $table.$name {
            let timed = time!(@ $wrap f $name $group);
            // SAFETY: the same arguments and answer as `f`.
            $table.$name = Some(unsafe { function(timed) });
        }
    )*)*)*};
    (@ wrap1 $f:ident $n:ident $g:ident) => { wrap1::<_, _, { at!($n) }, $g>($f) };
    (@ wrap2 $f:ident $n:ident $g:ident) => { wrap2::<_, _, _, { at!($n) }, $g>($f) };
    (@ wrap3 $f:ident $n:ident $g:ident) => { wrap3::<_, _, _, _, { at!($n) }, $g>($f) };
    (@ wrap4 $f:ident $n:ident $g:ident) => { wrap4::<_, _, _, _, _, { at!($n) }, $g>($f) };
    (@ wrap5 $f:ident $n:ident $g:ident) => { wrap5::<_, _, _, _, _, _, { at!($n) }, $g>($f) };
    (@ wrap6 $f:ident $n:ident $g:ident) => { wrap6::<_, _, _, _, _, _, _, { at!($n) }, $g>($f) };
    (@ wrap7 $f:ident $n:ident $g:ident) => { wrap7::<_, _, _, _, _, _, _, _, { at!($n) }, $g>($f) };
    (@ wrap8 $f:ident $n:ident $g:ident) => { wrap8::<_, _, _, _, _, _, _, _, _, { at!($n) }, $g>($f) };
}
macro_rules! at {
    ($name:ident) => {
        offset_of!(Funcs, $name) / size_of::<usize>()
    };
}

/// Every call of these functions adds its time to its group.
///
/// # Safety
/// Two times five numbers that stay for good.
pub unsafe fn time_calls(table: &mut Funcs, times: *mut u64, calls: *mut u64) {
    TICKS.store(times.cast(), Relaxed);
    CALLS.store(calls.cast(), Relaxed);
    time! { table;
        RECORDING:
            wrap1 [CmdEndRendering]
            wrap2 [CmdPipelineBarrier2 CmdBeginRendering CmdSetCullMode CmdSetFrontFace CmdSetPrimitiveTopology CmdSetDepthTestEnable
                CmdSetDepthWriteEnable CmdSetDepthCompareOp CmdSetStencilTestEnable CmdSetPrimitiveRestartEnable CmdSetRasterizerDiscardEnable
                CmdSetDepthBiasEnable CmdSetLineWidth CmdSetBlendConstants CmdSetDepthBoundsTestEnable]
            wrap3 [CmdBindPipeline CmdSetStencilCompareMask CmdSetStencilWriteMask CmdSetStencilReference CmdSetDepthBounds CmdEndQuery]
            wrap4 [CmdBindIndexBuffer CmdSetViewport CmdSetScissor CmdDispatch CmdWriteTimestamp2 CmdBeginQuery CmdResetQueryPool
                CmdSetColorBlendEnableEXT CmdSetColorBlendEquationEXT CmdSetColorWriteMaskEXT]
            wrap5 [CmdCopyBuffer CmdClearAttachments CmdFillBuffer CmdUpdateBuffer CmdDraw]
            wrap6 [CmdCopyBufferToImage CmdCopyImageToBuffer CmdClearColorImage CmdClearDepthStencilImage CmdPushConstants CmdSetStencilOp CmdDrawIndexed]
            wrap7 [CmdCopyImage CmdBindVertexBuffers2]
            wrap8 [CmdBlitImage CmdBindDescriptorSets];
        DESCRIPTORS: wrap3 [AllocateDescriptorSets] wrap5 [UpdateDescriptorSets];
        SUBMISSION: wrap4 [QueueSubmit2];
        PRESENTATION: wrap2 [QueuePresentKHR] wrap6 [AcquireNextImageKHR];
    }
}

/* the objects */
const KINDS: [&str; 17] = [
    "buffer",
    "image",
    "image view",
    "buffer view",
    "sampler",
    "shader module",
    "pipeline layout",
    "pipeline",
    "pipeline cache",
    "descriptor set layout",
    "descriptor pool",
    "query pool",
    "semaphore",
    "fence",
    "command pool",
    "device memory",
    "swapchain",
];
const PIPELINE: usize = 7;
static TRACKING: AtomicBool = AtomicBool::new(false);
/// What is there, with the number of its kind.
static LIVE: Mutex<BTreeMap<u64, usize>> = Mutex::new(BTreeMap::new());

fn live() -> MutexGuard<'static, BTreeMap<u64, usize>> {
    LIVE.lock().unwrap_or_else(PoisonError::into_inner)
}
unsafe extern "system" fn created<Info, Memory, H: Handle + Copy, const AT: usize, const KIND: usize>(
    device: vk::Device,
    info: *const Info,
    memory: *const Memory,
    out: *mut H,
) -> vk::Result {
    let f = real::<unsafe extern "system" fn(vk::Device, *const Info, *const Memory, *mut H) -> vk::Result, AT>();
    // SAFETY: the caller's call; the driver has written the handle.
    let (answer, made) = unsafe { (f(device, info, memory, out), if out.is_null() { 0 } else { (*out).as_raw() }) };
    if answer == vk::Result::SUCCESS && made != 0 {
        live().insert(made, KIND);
    }
    answer
}
unsafe extern "system" fn destroyed<Memory, H: Handle + Copy, const AT: usize>(device: vk::Device, object: H, memory: *const Memory) {
    /* before the driver can give the same handle again */
    live().remove(&object.as_raw());
    // SAFETY: the caller's call.
    unsafe { real::<unsafe extern "system" fn(vk::Device, H, *const Memory), AT>()(device, object, memory) }
}
unsafe extern "system" fn pipelines<Info, Memory, const AT: usize>(
    device: vk::Device,
    cache: vk::PipelineCache,
    count: u32,
    infos: *const Info,
    memory: *const Memory,
    out: *mut vk::Pipeline,
) -> vk::Result {
    type F<Info, Memory> = unsafe extern "system" fn(vk::Device, vk::PipelineCache, u32, *const Info, *const Memory, *mut vk::Pipeline) -> vk::Result;
    // SAFETY: the caller's call.
    let answer = unsafe { real::<F<Info, Memory>, AT>()(device, cache, count, infos, memory, out) };
    if answer == vk::Result::SUCCESS && !out.is_null() {
        for i in 0..count as usize {
            // SAFETY: the driver has written as many.
            let made = unsafe { *out.add(i) }.as_raw();
            if made != 0 {
                live().insert(made, PIPELINE);
            }
        }
    }
    answer
}
type Create<Info, Memory, H> = unsafe extern "system" fn(vk::Device, *const Info, *const Memory, *mut H) -> vk::Result;
type Destroy<Memory, H> = unsafe extern "system" fn(vk::Device, H, *const Memory);
type CreatePipelines<Info, Memory> = unsafe extern "system" fn(vk::Device, vk::PipelineCache, u32, *const Info, *const Memory, *mut vk::Pipeline) -> vk::Result;
fn track_create<Info, Memory, H: Handle + Copy, const AT: usize, const KIND: usize>(f: Create<Info, Memory, H>) -> *mut c_void {
    REAL[AT].store(f as *mut c_void, Relaxed);
    created::<Info, Memory, H, AT, KIND> as *mut c_void
}
fn track_destroy<Memory, H: Handle + Copy, const AT: usize>(f: Destroy<Memory, H>) -> *mut c_void {
    REAL[AT].store(f as *mut c_void, Relaxed);
    destroyed::<Memory, H, AT> as *mut c_void
}
fn track_pipelines<Info, Memory, const AT: usize>(f: CreatePipelines<Info, Memory>) -> *mut c_void {
    REAL[AT].store(f as *mut c_void, Relaxed);
    pipelines::<Info, Memory, AT> as *mut c_void
}

/// Every object made or destroyed through the table is written down.
pub fn track_objects(table: &mut Funcs) {
    macro_rules! replace {
        ($name:ident, |$f:ident| $by:expr) => {
            if let Some($f) = table.$name {
                // SAFETY: the same arguments and answer.
                table.$name = Some(unsafe { function($by) });
            }
        };
    }
    macro_rules! pairs {
        ($($kind:literal $create:ident $destroy:ident;)*) => {$(
            replace!($create, |f| track_create::<_, _, _, { at!($create) }, $kind>(f));
            replace!($destroy, |f| track_destroy::<_, _, { at!($destroy) }>(f));
        )*};
    }
    pairs! {
        0 CreateBuffer DestroyBuffer;
        1 CreateImage DestroyImage;
        2 CreateImageView DestroyImageView;
        3 CreateBufferView DestroyBufferView;
        4 CreateSampler DestroySampler;
        5 CreateShaderModule DestroyShaderModule;
        6 CreatePipelineLayout DestroyPipelineLayout;
        8 CreatePipelineCache DestroyPipelineCache;
        9 CreateDescriptorSetLayout DestroyDescriptorSetLayout;
        10 CreateDescriptorPool DestroyDescriptorPool;
        11 CreateQueryPool DestroyQueryPool;
        12 CreateSemaphore DestroySemaphore;
        13 CreateFence DestroyFence;
        14 CreateCommandPool DestroyCommandPool;
        15 AllocateMemory FreeMemory;
        16 CreateSwapchainKHR DestroySwapchainKHR;
    }
    replace!(CreateGraphicsPipelines, |f| track_pipelines::<_, _, { at!(CreateGraphicsPipelines) }>(f));
    replace!(CreateComputePipelines, |f| track_pipelines::<_, _, { at!(CreateComputePipelines) }>(f));
    replace!(DestroyPipeline, |f| track_destroy::<_, _, { at!(DestroyPipeline) }>(f));
    TRACKING.store(true, Relaxed);
}
/// Logs what is still there, when objects are tracked.
pub fn report_objects(to: &Diagnostics) {
    if !TRACKING.load(Relaxed) {
        return;
    }
    let live = live();
    log(to, if live.is_empty() { 0 } else { 2 }, &format!("Vulkan objects alive before vkDestroyDevice: {}", live.len()));
    for (kind, name) in KINDS.iter().enumerate() {
        let of_kind: Vec<u64> = live.iter().filter(|&(_, &k)| k == kind).map(|(&h, _)| h).collect();
        if !of_kind.is_empty() {
            let some: String = of_kind.iter().take(8).map(|h| format!(" {h:x}")).collect();
            log(to, 2, &format!("  {} {name}(s):{some}", of_kind.len()));
        }
    }
}

/// `vkDestroyDevice`. An intermittent access violation inside it at the end of some sessions
/// is reported with the module it happened in (the driver, a layer, or this program) and then handled as before: this never
/// resumes or hides it. `dump`: where its private minidump goes, if anywhere. Windows only.
///
/// # Safety
/// The device of this table, for the last time.
pub unsafe fn destroy_device(table: &Funcs, device: vk::Device, dump: Option<&CStr>) {
    #[cfg(windows)]
    let _watch = fault::Watch::new(dump);
    #[cfg(not(windows))]
    let _ = dump;
    if let Some(destroy) = table.DestroyDevice {
        // SAFETY: the caller's.
        unsafe { destroy(device, ptr::null()) }
    }
}
#[cfg(windows)]
mod fault {
    use super::*;
    use std::{
        fs::File,
        os::windows::{ffi::OsStringExt, io::AsRawHandle},
        path::Path,
    };

    #[repr(C)]
    struct Record {
        code: u32,
        flags: u32,
        next: *const Record,
        address: *mut c_void,
        count: u32,
        information: [usize; 15],
    }
    #[repr(C)]
    struct Pointers {
        record: *const Record,
        context: *const c_void,
    }
    /// `MINIDUMP_EXCEPTION_INFORMATION`.
    #[repr(C, packed(4))]
    struct Subject {
        thread: u32,
        pointers: *const Pointers,
        client: i32,
    }
    type WriteDump =
        unsafe extern "system" fn(process: *mut c_void, id: u32, file: *mut c_void, kind: u32, *const Subject, *const c_void, *const c_void) -> i32;
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn AddVectoredExceptionHandler(first: u32, handler: unsafe extern "system" fn(*const Pointers) -> i32) -> *mut c_void;
        fn RemoveVectoredExceptionHandler(handle: *mut c_void) -> u32;
        fn GetModuleHandleExW(flags: u32, address: *const c_void, module: *mut *mut c_void) -> i32;
        fn GetModuleFileNameW(module: *mut c_void, name: *mut u16, room: u32) -> u32;
        fn RtlCaptureStackBackTrace(skip: u32, count: u32, frames: *mut *mut c_void, hash: *mut u32) -> u16;
        safe fn GetCurrentThreadId() -> u32;
        fn GetCurrentProcess() -> *mut c_void;
        fn GetCurrentProcessId() -> u32;
        fn LoadLibraryExW(name: *const u16, file: *mut c_void, flags: u32) -> *mut c_void;
        fn GetProcAddress(module: *mut c_void, name: *const std::ffi::c_char) -> *mut c_void;
    }
    const ACCESS_VIOLATION: u32 = 0xC000_0005;
    const CONTINUE_SEARCH: i32 = 0;
    /// The module of the address, whose count of users does not change.
    const FROM_ADDRESS: u32 = 4 | 2;
    const SYSTEM32: u32 = 0x800;
    /// `MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules`.
    const DUMP: u32 = 0x1000 | 0x20;

    struct Destroying {
        thread: u32,
        dump: Option<String>,
    }
    static NOW: Mutex<Option<Destroying>> = Mutex::new(None);

    pub struct Watch(*mut c_void);
    impl Watch {
        pub fn new(dump: Option<&CStr>) -> Self {
            let dump = dump.and_then(|d| d.to_str().ok()).filter(|d| !d.is_empty()).map(str::to_owned);
            // SAFETY: plain calls; `note` is a handler, taken away before this goes.
            unsafe {
                *NOW.lock().unwrap_or_else(PoisonError::into_inner) = Some(Destroying { thread: GetCurrentThreadId(), dump });
                Self(AddVectoredExceptionHandler(1, note))
            }
        }
    }
    impl Drop for Watch {
        fn drop(&mut self) {
            if !self.0.is_null() {
                // SAFETY: the one added above.
                unsafe { RemoveVectoredExceptionHandler(self.0) };
            }
        }
    }
    /// The file of the module this address is in, and the place in it.
    fn place(address: *mut c_void) -> (Option<String>, usize) {
        let mut module = ptr::null_mut();
        let mut name = [0u16; 1024];
        // SAFETY: an address is only looked up; the name has the room said.
        let length = unsafe {
            if GetModuleHandleExW(FROM_ADDRESS, address, &mut module) == 0 || module.is_null() {
                return (None, address.addr());
            }
            GetModuleFileNameW(module, name.as_mut_ptr(), name.len() as u32)
        };
        let name = std::ffi::OsString::from_wide(&name[..length as usize]).to_string_lossy().into_owned();
        (Some(name), address.addr().wrapping_sub(module.addr()))
    }
    unsafe extern "system" fn note(x: *const Pointers) -> i32 {
        // SAFETY: what Windows gives a handler.
        let r = unsafe { &*(*x).record };
        if r.code != ACCESS_VIOLATION {
            return CONTINUE_SEARCH;
        }
        let (module, at) = place(r.address);
        let module = module.as_deref().unwrap_or("(no module)");
        let [kind, address] = if r.count > 1 { [r.information[0], r.information[1]] } else { [0, 0] };
        let kind = if kind != 0 { "writing" } else { "reading" };
        eprintln!("[2] Vulkan release: access violation in vkDestroyDevice at {module}+0x{at:x} ({kind} address 0x{address:x})");
        /* no waiting: the other fault may be on this very thread; the dump is written once */
        let now = NOW.try_lock().ok().and_then(|mut n| n.as_mut().map(|n| (n.thread, n.dump.take())));
        let thread = GetCurrentThreadId();
        if let Some((caller, _)) = &now {
            eprintln!("[2] Vulkan release: fault on thread {thread} (vkDestroyDevice called on {caller})");
        }
        let mut frames = [ptr::null_mut(); 24];
        // SAFETY: room for 24.
        let count = unsafe { RtlCaptureStackBackTrace(0, 24, frames.as_mut_ptr(), ptr::null_mut()) };
        for (i, &frame) in frames[..count as usize].iter().enumerate() {
            let (module, at) = place(frame);
            let module = module.unwrap_or_else(|| "?".into());
            eprintln!("[2]   #{i} {}+0x{at:x}", module.rsplit('\\').next().unwrap_or_default());
        }
        if let Some(path) = now.and_then(|(_, dump)| dump) {
            let answer = write_dump(Path::new(&path), &Subject { thread, pointers: x, client: 0 });
            let (written, error) = (answer.is_ok(), answer.err().and_then(|e| e.raw_os_error()).unwrap_or(0));
            eprintln!("[2] Vulkan release: private minidump written={} error={error} path=\"{path}\"", u32::from(written));
        }
        CONTINUE_SEARCH
    }
    fn write_dump(path: &Path, subject: &Subject) -> std::io::Result<()> {
        let library: Vec<u16> = "dbghelp.dll\0".encode_utf16().collect();
        // SAFETY: a library of the system, which stays loaded.
        let write = unsafe {
            let library = LoadLibraryExW(library.as_ptr(), ptr::null_mut(), SYSTEM32);
            if library.is_null() { ptr::null_mut() } else { GetProcAddress(library, c"MiniDumpWriteDump".as_ptr()) }
        };
        if write.is_null() {
            return Err(std::io::Error::last_os_error());
        }
        let file = File::create_new(path)?;
        // SAFETY: that function; a file open for writing; the exception being handled.
        unsafe {
            let write = function::<WriteDump>(write);
            if write(GetCurrentProcess(), GetCurrentProcessId(), file.as_raw_handle(), DUMP, subject, ptr::null(), ptr::null()) == 0 {
                return Err(std::io::Error::last_os_error());
            }
        }
        Ok(())
    }
}

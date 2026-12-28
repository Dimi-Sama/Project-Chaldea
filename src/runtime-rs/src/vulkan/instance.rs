//! The Vulkan instance (`vk_instance.cpp` is the C++ version): the loader, the instance with its functions, the Khronos
//! validation layer for development runs (`FGO_VK_VALIDATION`), and what other programs put in this process: the layers and
//! the overlays that hook it, as evidence rather than inferred from the environment.
use super::{
    device::{log, setting, text, version},
    funcs::{Funcs, NAMES},
    submit::refused,
};
use crate::{Status, engine::Diagnostics};
use ash::{ext, khr, vk};
use std::{
    collections::BTreeMap,
    ffi::{CStr, CString, c_char, c_void},
    mem::offset_of,
    ptr, slice,
    sync::{
        Mutex, PoisonError,
        atomic::{AtomicU64, Ordering::Relaxed},
    },
};

/// `fgo_vk_asked` of `vk_backend_rust.cpp`.
#[repr(C)]
pub struct Asked {
    funcs: *mut Funcs,
    log: Diagnostics,
    /// The window system's, when it loads the loader itself.
    loader: Option<vk::PFN_vkGetInstanceProcAddr>,
    /// What the window's surface needs.
    extensions: *const *const c_char,
    extension_count: u32,
    zero: u32,
    /// Adds the temporal upscalers' extensions to a list of `count` names with room for `most`; the new count.
    upscalers: unsafe extern "C" fn(have: *const vk::ExtensionProperties, have_count: u32, names: *mut *const c_char, count: u32, most: u32) -> u32,
    /// The device's numbers of validation errors and warnings.
    counts: [*mut u64; 2],
}
/// `fgo_vk_instanced`.
#[repr(C)]
pub struct Made {
    handle: vk::Instance,
    state: *mut Instance,
    /// The loader's module, when it was loaded here.
    library: *mut c_void,
    surface_maintenance: bool,
    validation: bool,
}
/// What is kept beside the handle.
pub struct Instance {
    /// The layer may speak until the instance is gone, with or without the messenger.
    messages: Option<Box<Messages>>,
    messenger: vk::DebugUtilsMessengerEXT,
    pub layers: CString,
    pub hooks: CString,
}
/// What the validation layer says: every message is counted by its name, the first ones are logged in full.
struct Messages {
    log: Diagnostics,
    counts: [*mut u64; 2],
    seen: Mutex<BTreeMap<String, u64>>,
    logged: AtomicU64,
}
const LOGGED: u64 = 200;
const LAYER: &CStr = c"VK_LAYER_KHRONOS_validation";

fn list(names: &[String]) -> CString {
    CString::new(names.join(",")).unwrap_or_default()
}
fn or_none(list: &CStr) -> std::borrow::Cow<'_, str> {
    if list.is_empty() { "none".into() } else { list.to_string_lossy() }
}
fn has(have: &[vk::ExtensionProperties], name: &CStr) -> bool {
    have.iter().any(|e| e.extension_name_as_c_str() == Ok(name))
}

impl Messages {
    fn count(&self, error: bool) -> &AtomicU64 {
        // SAFETY: the device's numbers, which outlive the instance.
        unsafe { AtomicU64::from_ptr(self.counts[usize::from(!error)]) }
    }
    fn heard(&self, error: bool, name: &str, message: &str) {
        self.count(error).fetch_add(1, Relaxed);
        *self.seen.lock().unwrap_or_else(PoisonError::into_inner).entry(format!("{} {name}", if error { "E" } else { "W" })).or_default() += 1;
        if self.logged.fetch_add(1, Relaxed) < LOGGED {
            let mut m = format!("Vulkan validation {}: {message}", if error { "error" } else { "warning" });
            m.truncate(m.floor_char_boundary(1500));
            log(&self.log, if error { 2 } else { 1 }, &m);
        }
    }
    unsafe extern "system" fn callback(
        severity: vk::DebugUtilsMessageSeverityFlagsEXT,
        _: vk::DebugUtilsMessageTypeFlagsEXT,
        data: *const vk::DebugUtilsMessengerCallbackDataEXT<'_>,
        user: *mut c_void,
    ) -> vk::Bool32 {
        // SAFETY: the layer's message, and the `Messages` it was given.
        if let (Some(data), Some(messages)) = unsafe { (data.as_ref(), user.cast::<Self>().as_ref()) } {
            let words = |s: *const c_char, none: &str| {
                // SAFETY: null or the layer's text.
                if s.is_null() { none.to_owned() } else { unsafe { CStr::from_ptr(s) }.to_string_lossy().into_owned() }
            };
            let error = severity.contains(vk::DebugUtilsMessageSeverityFlagsEXT::ERROR);
            messages.heard(error, &words(data.p_message_id_name, "?"), &words(data.p_message, ""));
        }
        vk::FALSE
    }
}

struct Opening<'a> {
    a: &'a Asked,
    funcs: &'a mut Funcs,
}
impl Opening<'_> {
    fn log(&self, severity: u32, message: &str) {
        log(&self.a.log, severity, message);
    }
    fn unavailable<T>(&self, why: &str) -> Result<T, Status> {
        self.log(3, &format!("Vulkan device unavailable: {why}"));
        Err(Status::Unavailable)
    }
    /// A function of the loader or of the instance, as the type it has.
    fn find<F: Copy>(&self, instance: vk::Instance, name: &CStr) -> Option<F> {
        const { assert!(size_of::<F>() == size_of::<usize>()) }
        // SAFETY: the loader's function; the name says which type it is, as the callers do.
        unsafe { self.funcs.GetInstanceProcAddr?(instance, name.as_ptr()).map(|f| std::mem::transmute_copy(&f)) }
    }
    /// The loader: the window system's, or the system's own. It stays loaded until the process ends: unloading it also
    /// unloads the driver, whose own threads may still be finishing after `vkDestroyInstance`.
    fn loader(&mut self) -> Result<*mut c_void, Status> {
        let mut library = ptr::null_mut();
        self.funcs.GetInstanceProcAddr = self.a.loader;
        if self.a.loader.is_none() {
            let (file, found) = system::loader();
            let Some((module, function)) = found else {
                return self.unavailable(&format!("the Vulkan loader ({file}) is not installed"));
            };
            library = module;
            self.funcs.GetInstanceProcAddr = function;
        }
        if self.funcs.GetInstanceProcAddr.is_none() {
            return self.unavailable("the Vulkan loader has no vkGetInstanceProcAddr");
        }
        Ok(library)
    }
    fn have(&self) -> Option<Vec<vk::ExtensionProperties>> {
        let ask = self.funcs.EnumerateInstanceExtensionProperties?;
        let mut count = 0;
        // SAFETY: the loader's function, with room for as many as it said.
        unsafe {
            if ask(ptr::null(), &mut count, ptr::null_mut()) != vk::Result::SUCCESS {
                return None;
            }
            let mut have = vec![vk::ExtensionProperties::default(); count as usize];
            if ask(ptr::null(), &mut count, have.as_mut_ptr()) != vk::Result::SUCCESS {
                return None;
            }
            have.truncate(count as usize);
            Some(have)
        }
    }
    fn open(mut self) -> Result<Made, Status> {
        let wanted = setting("FGO_VK_VALIDATION").filter(|v| v == "1" || v == "sync");
        let place = setting("FGO_VK_LAYER_PATH");
        if let (Some(_), Some(place)) = (&wanted, place.as_deref().filter(|p| !p.is_empty())) {
            system::put_environment("VK_ADD_LAYER_PATH", place);
        }
        let library = self.loader()?;
        self.funcs.CreateInstance = self.find(vk::Instance::null(), c"vkCreateInstance");
        self.funcs.EnumerateInstanceExtensionProperties = self.find(vk::Instance::null(), c"vkEnumerateInstanceExtensionProperties");
        let mut newest = vk::API_VERSION_1_0;
        if let Some(ask) = self.find::<vk::PFN_vkEnumerateInstanceVersion>(vk::Instance::null(), c"vkEnumerateInstanceVersion") {
            // SAFETY: room for the number.
            _ = unsafe { ask(&mut newest) };
        }
        let Some(create) = self.funcs.CreateInstance.filter(|_| newest >= vk::API_VERSION_1_3) else {
            return self.unavailable("the Vulkan loader is older than 1.3");
        };

        // SAFETY: the window's names, which stay for as long as it does.
        let mut names = if self.a.extension_count == 0 {
            Vec::new()
        } else {
            unsafe { slice::from_raw_parts(self.a.extensions, self.a.extension_count as usize) }.to_vec()
        };
        let have = self.have().unwrap_or_default();
        let maintenance = [ext::surface_maintenance1::NAME, khr::get_surface_capabilities2::NAME];
        let surface_maintenance = maintenance.iter().all(|m| has(&have, m));
        if surface_maintenance {
            for m in maintenance {
                // SAFETY: names, all of them.
                if !names.iter().any(|&n| unsafe { CStr::from_ptr(n) } == m) {
                    names.push(m.as_ptr());
                }
            }
        }
        let count = names.len();
        names.resize(count + 16, ptr::null());
        // SAFETY: as many names, and the room said.
        let count = unsafe { (self.a.upscalers)(have.as_ptr(), have.len() as u32, names.as_mut_ptr(), count as u32, names.len() as u32) };
        names.truncate(count as usize);

        let app = vk::ApplicationInfo::default().application_name(c"FGO Arcade Portable").engine_name(c"fgoac-portable").api_version(vk::API_VERSION_1_3);
        let plain = vk::InstanceCreateInfo::default().application_info(&app).enabled_extension_names(&names);
        let make = |info: &vk::InstanceCreateInfo| {
            let mut handle = vk::Instance::null();
            // SAFETY: the loader's function, with a structure that says what it means.
            (unsafe { create(info, ptr::null(), &mut handle) }, handle)
        };
        let mut state =
            Box::new(Instance { messages: None, messenger: vk::DebugUtilsMessengerEXT::null(), layers: CString::default(), hooks: CString::default() });
        let (mut result, mut handle);
        if let Some(wanted) = &wanted {
            let messages = Box::new(Messages { log: self.a.log, counts: self.a.counts, seen: Mutex::default(), logged: AtomicU64::new(0) });
            type Severity = vk::DebugUtilsMessageSeverityFlagsEXT;
            type Kind = vk::DebugUtilsMessageTypeFlagsEXT;
            let messenger = vk::DebugUtilsMessengerCreateInfoEXT::default()
                .message_severity(Severity::WARNING | Severity::ERROR)
                .message_type(Kind::GENERAL | Kind::VALIDATION | Kind::PERFORMANCE)
                .pfn_user_callback(Some(Messages::callback))
                .user_data(ptr::from_ref(&*messages).cast_mut().cast());
            let mut with_debug = names.clone();
            with_debug.push(ext::debug_utils::NAME.as_ptr());
            let layers = [LAYER.as_ptr()];
            let features = [vk::ValidationFeatureEnableEXT::SYNCHRONIZATION_VALIDATION];
            let mut synchronization = vk::ValidationFeaturesEXT::default().enabled_validation_features(&features);
            let mut first = messenger;
            let mut info = vk::InstanceCreateInfo::default().application_info(&app).enabled_extension_names(&with_debug).enabled_layer_names(&layers);
            if wanted == "sync" {
                info = info.push_next(&mut synchronization);
            }
            info = info.push_next(&mut first);
            (result, handle) = make(&info);
            if [vk::Result::ERROR_LAYER_NOT_PRESENT, vk::Result::ERROR_EXTENSION_NOT_PRESENT].contains(&result) {
                let place = place.unwrap_or_default();
                self.log(
                    2,
                    &format!("FGO_VK_VALIDATION={wanted} but the Khronos validation layer was not found (FGO_VK_LAYER_PATH={place}): running without it"),
                );
                (result, handle) = make(&plain);
            } else if result == vk::Result::SUCCESS {
                if let Some(create) = self.find::<vk::PFN_vkCreateDebugUtilsMessengerEXT>(handle, c"vkCreateDebugUtilsMessengerEXT") {
                    // SAFETY: the instance's function; `messages` outlives the messenger.
                    if unsafe { create(handle, &messenger, ptr::null(), &mut state.messenger) } != vk::Result::SUCCESS {
                        state.messenger = vk::DebugUtilsMessengerEXT::null();
                    }
                }
                state.messages = Some(messages);
                self.log_layer(wanted == "sync");
            }
            let loaded = if state.validates() { "loaded" } else { "NOT loaded" };
            self.log(1, &format!("Vulkan validation request: {}; layer {loaded}", system::process()));
        } else {
            (result, handle) = make(&plain);
        }
        if result != vk::Result::SUCCESS {
            return Err(refused(&|severity, m| self.log(severity, m), result, "vkCreateInstance"));
        }
        state.layers = list(&system::layers());
        self.log(0, &format!("Vulkan layers loaded in this process: {}", or_none(&state.layers)));
        state.hooks = list(&system::hooks());
        self.log(0, &format!("overlay/capture hook libraries in this process: {}", or_none(&state.hooks)));
        let get = self.funcs.GetInstanceProcAddr;
        fill(self.funcs, offset_of!(Funcs, DestroyInstance), offset_of!(Funcs, DestroyDevice), |name| {
            // SAFETY: the loader's function.
            get.and_then(|get| unsafe { get(handle, name.as_ptr()) })
        });
        Ok(Made { handle, validation: state.validates(), state: Box::into_raw(state), library, surface_maintenance })
    }
    /// Evidence that the layer really runs in this process: its library, as loaded, and its reported versions.
    fn log_layer(&self, synchronization: bool) {
        let with = if synchronization { " with synchronization validation" } else { "" };
        self.log(1, &format!("Vulkan validation layer enabled{with} (development run: not for benchmarks)"));
        let library = system::validation_library().unwrap_or_else(|| "(not loaded)".into());
        let Some(ask) = self.find::<vk::PFN_vkEnumerateInstanceLayerProperties>(vk::Instance::null(), c"vkEnumerateInstanceLayerProperties") else { return };
        let mut count = 0;
        // SAFETY: the loader's function, with room for as many as it said.
        let layers = unsafe {
            if ask(&mut count, ptr::null_mut()) != vk::Result::SUCCESS {
                return;
            }
            let mut layers = vec![vk::LayerProperties::default(); count as usize];
            _ = ask(&mut count, layers.as_mut_ptr());
            layers
        };
        for l in layers.iter().filter(|l| l.layer_name_as_c_str() == Ok(LAYER)) {
            let (name, spec, implementation) = (text(&l.layer_name), version(l.spec_version), l.implementation_version);
            self.log(1, &format!("Vulkan validation layer: {name} spec {spec}, implementation {implementation}, library {library}"));
        }
    }
}
/// Fills the functions of the table from one place to another, in bytes; the first that is not there.
fn fill(table: &mut Funcs, from: usize, to: usize, find: impl Fn(&CStr) -> vk::PFN_vkVoidFunction) -> Option<&'static CStr> {
    let first = from / size_of::<usize>();
    // SAFETY: the table is made of functions that may be missing, each of which is one address or null.
    let places = unsafe { slice::from_raw_parts_mut(ptr::from_mut(table).cast::<vk::PFN_vkVoidFunction>(), NAMES.len()) };
    let mut missing = None;
    for (place, name) in places.iter_mut().zip(NAMES).skip(first).take(to / size_of::<usize>() - first) {
        let full = CString::new([b"vk", name.to_bytes()].concat()).unwrap_or_default();
        *place = find(&full);
        if place.is_none() {
            missing = missing.or(Some(*name));
        }
    }
    missing
}
/// The functions of the device; the name, without `vk`, of the first it lacks.
pub fn device_functions(table: &mut Funcs, device: vk::Device) -> Option<&'static CStr> {
    let get = table.GetDeviceProcAddr;
    fill(table, offset_of!(Funcs, DestroyDevice), offset_of!(Funcs, CmdSetColorBlendEnableEXT), |name| {
        // SAFETY: the instance's function, for a device of it.
        get.and_then(|get| unsafe { get(device, name.as_ptr()) })
    })
}
/// # Safety
/// What `Asked` says.
pub unsafe fn open(a: &Asked) -> Result<Made, Status> {
    // SAFETY: the caller's table, which nothing else uses yet.
    Opening { a, funcs: unsafe { &mut *a.funcs } }.open()
}
impl Instance {
    fn validates(&self) -> bool {
        self.messenger != vk::DebugUtilsMessengerEXT::null()
    }
    /// Injected libraries can arrive after the device was created. Whether they changed.
    pub fn note_hooks(&mut self, to: &Diagnostics) -> bool {
        let now = list(&system::hooks());
        if now == self.hooks {
            return false;
        }
        log(to, 0, &format!("overlay/capture hook libraries at release: {} (at creation: {})", or_none(&now), or_none(&self.hooks)));
        self.hooks = now;
        true
    }
    /// Destroys the instance with the surface.
    ///
    /// # Safety
    /// The instance this belongs to, its functions and a surface of it or none, for the last time.
    pub unsafe fn close(self, funcs: &Funcs, to: &Diagnostics, handle: vk::Instance, surface: vk::SurfaceKHR) {
        if let Some(m) = self.messages.as_ref().filter(|_| self.validates()) {
            let (errors, warnings) = (m.count(true).load(Relaxed), m.count(false).load(Relaxed));
            let seen = m.seen.lock().unwrap_or_else(PoisonError::into_inner);
            let severity = if errors != 0 { 2 } else { 0 };
            log(to, severity, &format!("Vulkan validation summary: {errors} error(s), {warnings} warning(s), {} distinct message id(s)", seen.len()));
            for (name, count) in &*seen {
                log(to, 0, &format!("Vulkan validation  {count:8}  {name}"));
            }
        }
        // SAFETY: the caller's; the messages are still there for what the layer says meanwhile.
        unsafe {
            if self.validates()
                && let Some(destroy) = funcs.GetInstanceProcAddr.and_then(|get| get(handle, c"vkDestroyDebugUtilsMessengerEXT".as_ptr()))
            {
                let destroy = std::mem::transmute::<unsafe extern "system" fn(), vk::PFN_vkDestroyDebugUtilsMessengerEXT>(destroy);
                destroy(handle, self.messenger, ptr::null());
            }
            if surface != vk::SurfaceKHR::null()
                && let Some(destroy) = funcs.DestroySurfaceKHR
            {
                destroy(handle, surface, ptr::null());
            }
            if let Some(destroy) = funcs.DestroyInstance {
                destroy(handle, ptr::null());
            }
        }
    }
}
/// A name for the validation layer's messages.
///
/// # Safety
/// An object of the device, and its functions.
pub unsafe fn name_object(funcs: &Funcs, instance: vk::Instance, device: vk::Device, kind: vk::ObjectType, object: u64, name: &CStr) {
    // SAFETY: the caller's.
    unsafe {
        if let Some(set) = funcs.GetInstanceProcAddr.and_then(|get| get(instance, c"vkSetDebugUtilsObjectNameEXT".as_ptr())) {
            let set = std::mem::transmute::<unsafe extern "system" fn(), vk::PFN_vkSetDebugUtilsObjectNameEXT>(set);
            let mut info = vk::DebugUtilsObjectNameInfoEXT::default().object_name(name);
            info.object_type = kind;
            info.object_handle = object;
            _ = set(device, &info);
        }
    }
}

/// A library that exports a layer's entry point (`vkNegotiateLoaderLayerInterfaceVersion`, or the older
/// `vkEnumerateInstanceLayerProperties`) and is neither the loader nor a driver is a layer the loader has loaded.
fn is_layer(exports: impl Fn(&CStr) -> bool) -> bool {
    !exports(c"vk_icdGetInstanceProcAddr") && (exports(c"vkNegotiateLoaderLayerInterfaceVersion") || exports(c"vkEnumerateInstanceLayerProperties"))
}
fn file_name(path: &str) -> String {
    path.rsplit(['/', '\\']).next().unwrap_or_default().to_owned()
}

#[cfg(windows)]
mod system {
    use super::*;
    use std::ffi::OsString;
    use std::os::windows::ffi::OsStringExt;

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn LoadLibraryExW(name: *const u16, file: *mut c_void, flags: u32) -> *mut c_void;
        fn GetProcAddress(module: *mut c_void, name: *const c_char) -> *mut c_void;
        fn GetModuleHandleW(name: *const u16) -> *mut c_void;
        fn GetModuleFileNameW(module: *mut c_void, name: *mut u16, room: u32) -> u32;
        fn K32EnumProcessModules(process: *mut c_void, modules: *mut *mut c_void, bytes: u32, needed: *mut u32) -> i32;
        fn GetCurrentProcess() -> *mut c_void;
        fn CloseHandle(handle: *mut c_void) -> i32;
    }
    #[link(name = "advapi32")]
    unsafe extern "system" {
        fn OpenProcessToken(process: *mut c_void, access: u32, token: *mut *mut c_void) -> i32;
        fn GetTokenInformation(token: *mut c_void, class: u32, to: *mut c_void, room: u32, length: *mut u32) -> i32;
        fn GetSidSubAuthority(sid: *mut c_void, at: u32) -> *mut u32;
        fn GetSidSubAuthorityCount(sid: *mut c_void) -> *mut u8;
        fn CreateWellKnownSid(kind: i32, domain: *mut c_void, sid: *mut c_void, bytes: *mut u32) -> i32;
        fn CheckTokenMembership(token: *mut c_void, sid: *mut c_void, member: *mut i32) -> i32;
    }
    const SYSTEM32: u32 = 0x800;
    const TOKEN_QUERY: u32 = 8;
    const ELEVATION: u32 = 20;
    const INTEGRITY: u32 = 25;
    const ADMINISTRATORS: i32 = 26;
    const LOADER: &str = "vulkan-1.dll";

    fn wide(s: &str) -> Vec<u16> {
        s.encode_utf16().chain([0]).collect()
    }
    fn module(name: &str) -> Option<*mut c_void> {
        // SAFETY: a name with its end.
        Some(unsafe { GetModuleHandleW(wide(name).as_ptr()) }).filter(|m| !m.is_null())
    }
    fn path(module: *mut c_void) -> Option<String> {
        let mut name = [0u16; 1024];
        // SAFETY: the room said.
        let length = unsafe { GetModuleFileNameW(module, name.as_mut_ptr(), name.len() as u32) };
        (length != 0).then(|| OsString::from_wide(&name[..length as usize]).to_string_lossy().into_owned())
    }
    type Loader = Option<(*mut c_void, Option<vk::PFN_vkGetInstanceProcAddr>)>;
    pub fn loader() -> (&'static str, Loader) {
        // SAFETY: a library of the system, and the function that has this name in it.
        let found = unsafe {
            let module = LoadLibraryExW(wide(LOADER).as_ptr(), ptr::null_mut(), SYSTEM32);
            (!module.is_null()).then(|| {
                let f = GetProcAddress(module, c"vkGetInstanceProcAddr".as_ptr());
                (module, (!f.is_null()).then(|| std::mem::transmute::<*mut c_void, vk::PFN_vkGetInstanceProcAddr>(f)))
            })
        };
        (LOADER, found)
    }
    /// For this process, the loader's own library included.
    pub fn put_environment(name: &str, value: &str) {
        // SAFETY: Windows guards the environment itself.
        unsafe { std::env::set_var(name, value) }
    }
    pub fn layers() -> Vec<String> {
        let mut modules = [ptr::null_mut(); 1024];
        let mut bytes = 0;
        // SAFETY: the room said.
        if unsafe { K32EnumProcessModules(GetCurrentProcess(), modules.as_mut_ptr(), size_of_val(&modules) as u32, &mut bytes) } == 0 {
            return Vec::new();
        }
        let loader = module(LOADER);
        let count = modules.len().min(bytes as usize / size_of::<usize>());
        modules[..count]
            .iter()
            .filter(|&&m| Some(m) != loader)
            // SAFETY: a module of this process, and a name.
            .filter(|&&m| is_layer(|name| !unsafe { GetProcAddress(m, name.as_ptr()) }.is_null()))
            .filter_map(|&m| path(m))
            .map(|p| file_name(&p))
            .collect()
    }
    /// The known overlay and capture tools that hook the process by injecting a library rather than through a layer (their
    /// environment switches such as `DISABLE_RTSS_LAYER` only turn off the layer).
    pub fn hooks() -> Vec<String> {
        const KNOWN: [&str; 7] = [
            "RTSSHooks64.dll",
            "RTSSVkLayer64.dll",
            "GameOverlayRenderer64.dll",
            "DiscordHook64.dll",
            "graphics-hook64.dll",
            "NvCamera64.dll",
            "obs-vulkan64.dll",
        ];
        KNOWN.iter().filter(|k| module(k).is_some()).map(|k| (*k).to_owned()).collect()
    }
    pub fn validation_library() -> Option<String> {
        module("VkLayer_khronos_validation.dll").and_then(path)
    }
    /// The loader ignores `VK_ADD_LAYER_PATH` in an elevated process: the token is logged with the result.
    pub fn process() -> String {
        let (mut elevated, mut integrity, mut admin) = (0u32, "?", 0);
        let mut token = ptr::null_mut();
        let mut length = 0;
        // SAFETY: plain calls with the room said; the label begins with the address of a SID in the same buffer.
        unsafe {
            if OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) != 0 {
                GetTokenInformation(token, ELEVATION, (&raw mut elevated).cast(), 4, &mut length);
                let mut label = [ptr::null_mut::<c_void>(); 16];
                if GetTokenInformation(token, INTEGRITY, label.as_mut_ptr().cast(), size_of_val(&label) as u32, &mut length) != 0 {
                    let last = u32::from(*GetSidSubAuthorityCount(label[0])).saturating_sub(1);
                    integrity = match *GetSidSubAuthority(label[0], last) {
                        0x4000.. => "system",
                        0x3000.. => "high",
                        0x2000.. => "medium",
                        _ => "low",
                    };
                }
                CloseHandle(token);
            }
            let mut sid = [0u32; 17];
            let mut bytes = size_of_val(&sid) as u32;
            if CreateWellKnownSid(ADMINISTRATORS, ptr::null_mut(), sid.as_mut_ptr().cast(), &mut bytes) != 0 {
                CheckTokenMembership(ptr::null_mut(), sid.as_mut_ptr().cast(), &mut admin);
            }
        }
        let elevated = if elevated != 0 { "elevated" } else { "not elevated" };
        let admin = if admin != 0 { "active" } else { "not active" };
        format!("process token {elevated}, integrity {integrity}, Administrators group {admin}")
    }
}
#[cfg(not(windows))]
mod system {
    use super::*;
    use std::ffi::c_int;

    /// The beginning of `struct dl_phdr_info`.
    #[repr(C)]
    struct Library {
        address: usize,
        name: *const c_char,
    }
    /// The beginning of `struct link_map`.
    #[repr(C)]
    struct Link {
        address: usize,
        name: *const c_char,
    }
    unsafe extern "C" {
        fn dlopen(name: *const c_char, flags: c_int) -> *mut c_void;
        fn dlclose(library: *mut c_void) -> c_int;
        fn dlsym(library: *mut c_void, name: *const c_char) -> *mut c_void;
        fn dlinfo(library: *mut c_void, request: c_int, to: *mut c_void) -> c_int;
        fn dl_iterate_phdr(each: unsafe extern "C" fn(*const Library, usize, *mut c_void) -> c_int, user: *mut c_void) -> c_int;
        fn setenv(name: *const c_char, value: *const c_char, replace: c_int) -> c_int;
        fn getuid() -> u32;
        fn geteuid() -> u32;
    }
    const NOW: c_int = 2;
    const NOLOAD: c_int = 4;
    const LINK_MAP: c_int = 2;

    type Loader = Option<(*mut c_void, Option<vk::PFN_vkGetInstanceProcAddr>)>;
    pub fn loader() -> (&'static str, Loader) {
        // SAFETY: a library of the system, and the function that has this name in it.
        let found = unsafe {
            let library = dlopen(c"libvulkan.so.1".as_ptr(), NOW);
            (!library.is_null()).then(|| {
                let f = dlsym(library, c"vkGetInstanceProcAddr".as_ptr());
                (library, (!f.is_null()).then(|| std::mem::transmute::<*mut c_void, vk::PFN_vkGetInstanceProcAddr>(f)))
            })
        };
        ("libvulkan.so.1", found)
    }
    pub fn put_environment(name: &str, value: &str) {
        if let (Ok(name), Ok(value)) = (CString::new(name), CString::new(value)) {
            // SAFETY: at start, as the C++ version: the renderer's threads are not there yet.
            unsafe { setenv(name.as_ptr(), value.as_ptr(), 1) };
        }
    }
    fn libraries() -> Vec<CString> {
        unsafe extern "C" fn each(library: *const Library, _: usize, user: *mut c_void) -> c_int {
            // SAFETY: the system's structure, and the list below.
            unsafe {
                let name = (*library).name;
                if !name.is_null() && *name != 0 {
                    (*user.cast::<Vec<CString>>()).push(CStr::from_ptr(name).to_owned());
                }
            }
            0
        }
        let mut found = Vec::new();
        // SAFETY: `each` gets the list.
        unsafe { dl_iterate_phdr(each, (&raw mut found).cast()) };
        found
    }
    pub fn layers() -> Vec<String> {
        let mut found = Vec::new();
        for path in libraries() {
            let name = path.to_string_lossy();
            if name.contains("libvulkan.so") {
                continue; /* the loader itself */
            }
            // SAFETY: a library that is there already; closing gives back only this use of it.
            unsafe {
                let library = dlopen(path.as_ptr(), NOW | NOLOAD);
                if !library.is_null() {
                    if is_layer(|export| !dlsym(library, export.as_ptr()).is_null()) {
                        found.push(file_name(&name));
                    }
                    dlclose(library);
                }
            }
        }
        found
    }
    /// The known overlay and capture tools that hook the process by injecting a library rather than through a layer.
    pub fn hooks() -> Vec<String> {
        const KNOWN: [&str; 5] = ["libMangoHud.so", "libMangoHud_shim.so", "libvkbasalt.so", "libobs_vkcapture.so", "gameoverlayrenderer.so"];
        let there = libraries();
        KNOWN.iter().filter(|k| there.iter().any(|l| l.to_string_lossy().contains(**k))).map(|k| (*k).to_owned()).collect()
    }
    pub fn validation_library() -> Option<String> {
        // SAFETY: a library that is there already; the system writes the address of its `link_map`.
        unsafe {
            let library = dlopen(c"libVkLayer_khronos_validation.so".as_ptr(), NOW | NOLOAD);
            if library.is_null() {
                return None;
            }
            let mut link: *const Link = ptr::null();
            let known = dlinfo(library, LINK_MAP, (&raw mut link).cast()) == 0 && !link.is_null() && !(*link).name.is_null();
            let name = known.then(|| CStr::from_ptr((*link).name).to_string_lossy().into_owned());
            dlclose(library);
            name
        }
    }
    /// The loader ignores `VK_ADD_LAYER_PATH` in a set-user-id process.
    pub fn process() -> String {
        // SAFETY: plain calls.
        let (user, effective) = unsafe { (getuid(), geteuid()) };
        format!("process uid {user}, effective uid {effective}")
    }
}

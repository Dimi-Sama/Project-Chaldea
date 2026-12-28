//! The translator for the renderer's C++ (`src/render/vulkan/vk_glsl_rust.cpp`, which declares the same structs): what a
//! call gives is shown to a function of the caller, which copies what it wants before returning.
use super::{Module, Rules, Stage, cache, int64, interface, reflect, source};
use std::{
    ffi::{c_int, c_void},
    ptr, slice,
};

#[repr(C)]
#[derive(Clone, Copy)]
pub struct List<T> {
    data: *const T,
    count: usize,
}
impl<T> List<T> {
    fn of(items: &[T]) -> Self {
        Self { data: items.as_ptr(), count: items.len() }
    }
    /// # Safety
    /// The caller's `count` values, or none.
    unsafe fn get<'a>(self) -> &'a [T] {
        // SAFETY: the caller's values.
        if self.count == 0 { &[] } else { unsafe { slice::from_raw_parts(self.data, self.count) } }
    }
}
type Text = List<u8>;
fn text(s: &str) -> Text {
    List::of(s.as_bytes())
}
/// # Safety
/// The caller's text. Bytes that are no UTF-8 (a comment in another encoding) become U+FFFD; the ASCII ones stay.
unsafe fn read<'a>(t: Text) -> std::borrow::Cow<'a, str> {
    // SAFETY: the caller's text.
    String::from_utf8_lossy(unsafe { t.get() })
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct CRules {
    emulate_float_atomics: u8,
    lower_int64: u8,
    uniform_handles: u8,
    validate: u8,
    interface: u32,
}
impl CRules {
    pub fn lowers_int64(&self) -> bool {
        self.lower_int64 != 0
    }
}
impl From<CRules> for Rules {
    fn from(r: CRules) -> Self {
        Self {
            emulate_float_atomics: r.emulate_float_atomics != 0,
            lower_int64: r.lower_int64 != 0,
            uniform_handles: r.uniform_handles != 0,
            validate: r.validate != 0,
            interface: r.interface,
        }
    }
}
fn stage(number: u32) -> Stage {
    match number {
        0 => Stage::Vertex,
        1 => Stage::TessellationControl,
        2 => Stage::TessellationEvaluation,
        3 => Stage::Geometry,
        4 => Stage::Fragment,
        _ => Stage::Compute,
    }
}

#[repr(C)]
pub struct CUniform {
    name: Text,
    numbers: [u32; 7],
    explicit_location: i32,
}
#[repr(C)]
pub struct CInterface {
    name: Text,
    location_word: usize,
    location: u32,
    has_location: u32,
    shape: [u32; 3],
}
#[repr(C)]
pub struct CDescriptor {
    name: Text,
    place: [u32; 4],
    size: u32,
    dim: u32,
    base: u32,
    arrayed: u8,
    shadow: u8,
    multisampled: u8,
}
#[repr(C)]
pub struct CLocation {
    name: Text,
    location: i32,
}
#[repr(C)]
pub struct CMember {
    of: u32,
    member: u32,
    signed: u32,
}
#[repr(C)]
pub struct CModule {
    log: Text,
    source: Text,
    words: List<u32>,
    uniforms: List<CUniform>,
    inputs: List<CInterface>,
    outputs: List<CInterface>,
    descriptors: List<CDescriptor>,
    bindless: List<Text>,
    locations: List<CLocation>,
    int64_members: List<CMember>,
    loose_size: u32,
    fragment_outputs: u32,
    interface: u32,
    local_size: [u32; 3],
    ok: u8,
    uses_draw_id: u8,
    writes_clip_distance: u8,
    uses_pointers: u8,
    int64_lowered: u8,
}
type Show<T> = unsafe extern "C" fn(to: *mut c_void, what: *const T);

fn members<'a>(list: impl IntoIterator<Item = (&'a (u32, u32), &'a bool)>) -> Vec<CMember> {
    list.into_iter().map(|((of, member), signed)| CMember { of: *of, member: *member, signed: (*signed).into() }).collect()
}
fn show(m: &Module, f: impl FnOnce(&CModule)) {
    let (t, r) = (&m.translation, &m.reflection);
    let uniforms: Vec<_> = r
        .uniforms
        .iter()
        .map(|u| CUniform {
            name: text(&u.name),
            numbers: [u.offset, u.base, u.components, u.columns, u.array, u.array_stride, u.matrix_stride],
            explicit_location: u.explicit_location.unwrap_or(-1),
        })
        .collect();
    let interface = |list: &[reflect::Interface]| -> Vec<CInterface> {
        let one = |v: &reflect::Interface| CInterface {
            name: text(&v.name),
            location_word: v.location_word,
            location: v.location.unwrap_or(0),
            has_location: v.location.is_some().into(),
            shape: [v.base, v.components, v.locations],
        };
        list.iter().map(one).collect()
    };
    let (inputs, outputs) = (interface(&r.inputs), interface(&r.outputs));
    let descriptors: Vec<_> = r
        .descriptors
        .iter()
        .map(|d| CDescriptor {
            name: text(&d.name),
            place: [d.set, d.binding, d.kind, d.count],
            size: d.size,
            dim: d.dim,
            base: d.base,
            arrayed: d.arrayed.into(),
            shadow: d.shadow.into(),
            multisampled: d.multisampled.into(),
        })
        .collect();
    let bindless: Vec<_> = t.bindless.iter().map(|b| text(b)).collect();
    let locations: Vec<_> = t.locations.iter().map(|(name, location)| CLocation { name: text(name), location: *location }).collect();
    let int64_members = members(&m.int64_members);
    f(&CModule {
        log: text(&m.log),
        source: text(&t.text),
        words: List::of(&m.words),
        uniforms: List::of(&uniforms),
        inputs: List::of(&inputs),
        outputs: List::of(&outputs),
        descriptors: List::of(&descriptors),
        bindless: List::of(&bindless),
        locations: List::of(&locations),
        int64_members: List::of(&int64_members),
        loose_size: r.loose_size,
        fragment_outputs: r.fragment_outputs,
        interface: t.interface,
        local_size: r.local_size,
        ok: m.ok.into(),
        uses_draw_id: t.uses_draw_id.into(),
        writes_clip_distance: t.writes_clip_distance.into(),
        uses_pointers: t.uses_pointers.into(),
        int64_lowered: m.int64_lowered.into(),
    });
}

/// # Safety
/// A text; `f` takes `to` and a module it reads during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_glsl_compile(stage_number: u32, source: Text, rules: CRules, to: *mut c_void, f: Show<CModule>) {
    // SAFETY: the caller's text.
    let m = super::compile(stage(stage_number), &unsafe { read(source) }, &rules.into());
    // SAFETY: the caller's function.
    show(&m, |m| unsafe { f(to, m) });
}
/// The text only.
/// # Safety
/// As `fgo_glsl_compile`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_glsl_translate(stage_number: u32, source: Text, rules: CRules, to: *mut c_void, f: Show<CModule>) {
    let mut m = Module::default();
    // SAFETY: the caller's text.
    let translation = source::translate(stage(stage_number), &unsafe { read(source) }, &rules.into(), &mut m.log);
    m.ok = translation.is_some();
    m.translation = translation.unwrap_or_default();
    // SAFETY: the caller's function.
    show(&m, |m| unsafe { f(to, m) });
}
/// Gives each input with a location the one of the output with its name.
/// # Safety
/// Two lists; the second is the caller's to change.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_glsl_join(outputs: List<CInterface>, inputs: *mut CInterface, count: usize) {
    if count == 0 {
        return;
    }
    // SAFETY: the caller's lists, which are not the same.
    let (outputs, inputs) = unsafe { (outputs.get(), slice::from_raw_parts_mut(inputs, count)) };
    // SAFETY: the texts live as long as the lists.
    let name = |v: &CInterface| unsafe { read(v.name) };
    let names: Vec<_> = outputs.iter().map(|o| (name(o), (o.has_location != 0).then_some(o.location))).collect();
    let outputs: Vec<_> = names.iter().map(|(name, location)| (&**name, *location)).collect();
    let mut placed: Vec<_> = inputs.iter_mut().filter(|i| i.has_location != 0 && i.location_word != 0).collect();
    let names: Vec<_> = placed.iter().map(|i| name(i)).collect();
    let locations = super::joined(&outputs, names.iter().map(|n| &**n));
    placed.iter_mut().zip(locations).for_each(|(input, location)| input.location = location);
}
/// # Safety
/// A text.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_glsl_cache_directory(directory: Text) {
    // SAFETY: the caller's text.
    cache::set_directory(&unsafe { read(directory) });
}
/// # Safety
/// Two places for a number.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_glsl_cache_counts(hits: *mut u64, misses: *mut u64) {
    // SAFETY: the caller's places.
    unsafe { (*hits, *misses) = cache::stats() }
}
/// FGO_SHADER_OPT: the interface rewrites it names.
#[unsafe(no_mangle)]
pub extern "C" fn fgo_glsl_interface_setting() -> u32 {
    super::option("FGO_SHADER_OPT").map_or(0, |list| interface::parse(&list))
}
/// FGO_GLSL_UNIFORM_HANDLES.
#[unsafe(no_mangle)]
pub extern "C" fn fgo_glsl_uniform_handles_setting() -> c_int {
    (super::on("FGO_GLSL_UNIFORM_HANDLES") == Some(true)).into()
}

/* the passes on a module, on their own */
#[repr(C)]
pub struct CPass {
    /// Empty when the pass failed.
    words: List<u32>,
    log: Text,
    int64_members: List<CMember>,
    /// Opcode and how many were rewritten.
    opcodes: List<[u32; 2]>,
    count: u32,
    ok: u8,
    changed: u8,
}
/// `pass`: 0 lowers 64-bit integers, 1 splits stores through GPU addresses, 2 expands logical copies, 3 makes the vertex
/// inputs at the locations of the two masks integers.
/// # Safety
/// A module's words; `f` takes `to` and a result it reads during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_spirv_pass(pass: u32, words: List<u32>, unsigned: u32, signed: u32, to: *mut c_void, f: Show<CPass>) {
    // SAFETY: the caller's words.
    let mut words = unsafe { words.get() }.to_vec();
    let counted = |count| int64::Lowered { count, ..Default::default() };
    let result = match pass {
        0 => super::lower_int64(&mut words),
        1 => super::split_buffer_stores(&mut words).map(counted),
        2 => super::expand_logical(&mut words).map(counted),
        _ => match (Module { words: std::mem::take(&mut words), ..Default::default() }).with_whole_inputs(unsigned, signed) {
            Ok(converted) => {
                words = converted;
                Ok(counted(0))
            }
            Err(e) => Err(e),
        },
    };
    let ok = result.is_ok();
    let (done, log) = result.map_or_else(|e| (counted(0), e), |done| (done, String::new()));
    let int64_members = members(&done.members);
    let opcodes: Vec<_> = done.opcodes.iter().map(|(op, count)| [*op, *count]).collect();
    let result = CPass {
        words: List::of(if ok { &words } else { &[] }),
        log: text(&log),
        int64_members: List::of(&int64_members),
        opcodes: List::of(&opcodes),
        count: done.count,
        ok: ok.into(),
        changed: done.changed.into(),
    };
    // SAFETY: the caller's function.
    unsafe { f(to, ptr::from_ref(&result)) }
}
/// # Safety
/// A module's words.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn fgo_spirv_free_of_int64(words: List<u32>) -> c_int {
    // SAFETY: the caller's words.
    int64::free_of_int64(unsafe { words.get() }).into()
}

//! What a module declares: its uniforms, resources and interface; and the descriptor set and binding of each resource
//! (`src/render/vulkan/vk_glsl.h`).
use super::{
    Stage,
    spirv::{op::*, *},
};
use std::collections::{BTreeMap, HashMap, HashSet};

pub const SET_UNIFORMS: u32 = 0;
const SET_BINDLESS: u32 = 1;
const SET_UNITS: u32 = 2;
const SET_STORAGE: u32 = 3;
/// The loose uniforms of a stage: this binding + the stage.
pub const LOOSE_BINDING: u32 = 16;
const IMAGE_UNITS: u32 = 64;
const MAX_UNIFORM_BLOCKS: u32 = 16;
pub const LOOSE_BLOCK: &str = "fgo_DefaultUniforms";

/// `BaseType` (vk_glsl.h).
pub mod base {
    pub const FLOAT: u32 = 0;
    pub const INT: u32 = 1;
    pub const UINT: u32 = 2;
    pub const BOOL: u32 = 3;
    pub const DOUBLE: u32 = 4;
    pub const INT64: u32 = 5;
    pub const UINT64: u32 = 6;
    pub const OTHER: u32 = 7;
}
/// `DescKind` (vk_glsl.h).
pub mod kind {
    pub const UNIFORMS: u32 = 0;
    pub const STORAGE: u32 = 1;
    pub const SAMPLED: u32 = 2;
    pub const TEXEL_BUFFER: u32 = 3;
    pub const STORAGE_IMAGE: u32 = 4;
    pub const STORAGE_TEXEL_BUFFER: u32 = 5;
    pub const BINDLESS: u32 = 6;
}

#[derive(Clone, Debug, Default)]
pub struct Uniform {
    pub name: String,
    pub offset: u32,
    pub base: u32,
    pub components: u32,
    pub columns: u32,
    /// 0: not an array.
    pub array: u32,
    pub array_stride: u32,
    pub matrix_stride: u32,
    pub explicit_location: Option<i32>,
}
#[derive(Clone, Debug, Default)]
pub struct Interface {
    pub name: String,
    pub location: Option<u32>,
    /// Where in the module the location is, to change it.
    pub location_word: usize,
    pub base: u32,
    pub components: u32,
    pub locations: u32,
}
#[derive(Clone, Debug, Default)]
pub struct Descriptor {
    pub name: String,
    pub set: u32,
    pub binding: u32,
    pub kind: u32,
    pub count: u32,
    /// Of a block, in bytes; 0 when only the running program knows it.
    pub size: u32,
    /* of an image */
    pub dim: u32,
    pub arrayed: bool,
    pub shadow: bool,
    pub multisampled: bool,
    pub base: u32,
}
#[derive(Clone, Debug, Default)]
pub struct Reflection {
    pub local_size: [u32; 3],
    pub loose_size: u32,
    pub uniforms: Vec<Uniform>,
    pub inputs: Vec<Interface>,
    pub outputs: Vec<Interface>,
    pub descriptors: Vec<Descriptor>,
    /// The colour outputs written, a bit each.
    pub fragment_outputs: u32,
}

#[derive(Clone, Default)]
struct Decorations {
    /* the value and the word it is in */
    set: Option<(u32, usize)>,
    binding: Option<(u32, usize)>,
    location: Option<(u32, usize)>,
    built_in: bool,
    buffer_block: bool,
    array_stride: u32,
}
#[derive(Default)]
struct Declared<'a> {
    types: HashMap<u32, (u32, &'a [u32])>,
    constants: HashMap<u32, u32>,
    names: HashMap<u32, String>,
    member_names: HashMap<(u32, u32), String>,
    decorations: HashMap<u32, Decorations>,
    member_offset: HashMap<(u32, u32), u32>,
    member_matrix_stride: HashMap<(u32, u32), u32>,
    /// Structs with a built-in member.
    built_in: HashSet<u32>,
    /// Type, id and storage class, in the module's order.
    variables: Vec<[u32; 3]>,
    local_size: [u32; 3],
}
fn text(a: &[u32]) -> String {
    Ins::new(0, a).text(0)
}
impl<'a> Declared<'a> {
    fn read(words: &'a [u32]) -> Result<Self, String> {
        let mut d = Self { local_size: [1; 3], ..Default::default() };
        for i in instructions(words)? {
            let (at, op, a) = i?;
            match op {
                NAME => _ = d.names.insert(a[0], text(&a[1..])),
                MEMBER_NAME => _ = d.member_names.insert((a[0], a[1]), text(&a[2..])),
                EXECUTION_MODE if a.len() >= 5 && a[1] == 17 => d.local_size = [a[2], a[3], a[4]],
                DECORATE => {
                    let of = d.decorations.entry(a[0]).or_default();
                    let value = a.get(2).map(|v| (*v, at + 3));
                    match a[1] {
                        34 => of.set = value,
                        33 => of.binding = value,
                        30 => of.location = value,
                        11 => of.built_in = true,
                        3 => of.buffer_block = true,
                        6 => of.array_stride = value.map_or(0, |v| v.0),
                        _ => {}
                    }
                }
                MEMBER_DECORATE => {
                    let value = a.get(3).copied().unwrap_or(0);
                    match a[2] {
                        35 => _ = d.member_offset.insert((a[0], a[1]), value),
                        7 => _ = d.member_matrix_stride.insert((a[0], a[1]), value),
                        11 => _ = d.built_in.insert(a[0]),
                        _ => {}
                    }
                }
                TYPE_VOID..=TYPE_STRUCT | TYPE_POINTER => _ = d.types.insert(a[0], (op, &a[1..])),
                CONSTANT => _ = d.constants.insert(a[1], a[2]),
                VARIABLE => d.variables.push([a[0], a[1], a[2]]),
                _ => {}
            }
        }
        Ok(d)
    }
    fn kind(&self, id: u32) -> (u32, &'a [u32]) {
        self.types.get(&id).copied().unwrap_or((0, &[]))
    }
    fn name(&self, id: u32) -> &str {
        self.names.get(&id).map_or("", |n| n)
    }
    fn stride(&self, array: u32) -> u32 {
        self.decorations.get(&array).map_or(0, |d| d.array_stride)
    }
    /// In bytes, of a type with explicit offsets and strides.
    fn size(&self, id: u32, matrix_stride: u32) -> u32 {
        match self.kind(id) {
            (TYPE_BOOL, _) => 4,
            (TYPE_INT | TYPE_FLOAT, a) => a[0] / 8,
            (TYPE_VECTOR, a) => self.size(a[0], 16) * a[1],
            (TYPE_MATRIX, a) => matrix_stride * a[1],
            (TYPE_ARRAY, a) => {
                let stride = Some(self.stride(id)).filter(|s| *s != 0).unwrap_or_else(|| self.size(a[0], 16));
                self.constants.get(&a[1]).map_or(0, |n| n.wrapping_mul(stride))
            }
            (TYPE_STRUCT, a) => (0..).zip(a).map(|(k, member)| self.offset(id, k) + self.size(*member, self.matrix_stride(id, k))).max().unwrap_or(0),
            (TYPE_POINTER, _) => 8,
            _ => 0,
        }
    }
    fn offset(&self, id: u32, member: u32) -> u32 {
        self.member_offset.get(&(id, member)).copied().unwrap_or(0)
    }
    fn matrix_stride(&self, id: u32, member: u32) -> u32 {
        self.member_matrix_stride.get(&(id, member)).copied().unwrap_or(16)
    }
    fn scalar(&self, id: u32) -> u32 {
        match self.kind(id) {
            (TYPE_FLOAT, [64, ..]) => base::DOUBLE,
            (TYPE_FLOAT, _) => base::FLOAT,
            (TYPE_INT, [64, 0]) => base::UINT64,
            (TYPE_INT, [64, _]) => base::INT64,
            (TYPE_INT, [_, 0]) => base::UINT,
            (TYPE_INT, _) => base::INT,
            (TYPE_BOOL, _) => base::BOOL,
            _ => base::OTHER,
        }
    }
    /// The scalar type, the size of the vector and the columns of a matrix (0 when it is none).
    fn shape(&self, mut id: u32) -> (u32, u32, u32) {
        let (mut components, mut columns) = (1, 0);
        if let (TYPE_MATRIX, a) = self.kind(id) {
            (id, columns) = (a[0], a[1]);
        }
        if let (TYPE_VECTOR, a) = self.kind(id) {
            (id, components) = (a[0], a[1]);
        }
        (self.scalar(id), components, columns)
    }
    /// The type inside arrays and how many there are; 0: no limit.
    fn element(&self, mut id: u32) -> (u32, u32) {
        let mut count = 1u32;
        loop {
            (id, count) = match self.kind(id) {
                (TYPE_ARRAY, a) => (a[0], count.wrapping_mul(self.constants.get(&a[1]).copied().unwrap_or(1))),
                (TYPE_RUNTIME_ARRAY, a) => (a[0], 0),
                _ => return (id, count),
            }
        }
    }
}

/// Reads the module and gives each resource its set and binding. `int64`: struct members that were 64-bit integers before
/// the module was rewritten, and still are for whoever writes them.
pub fn reflect(stage: Stage, words: &mut [u32], int64: &BTreeMap<(u32, u32), bool>) -> Result<Reflection, String> {
    let mut patches = Vec::new();
    let found = declared(stage, &Declared::read(words)?, int64, &mut patches)?;
    patches.iter().for_each(|(at, value)| words[*at] = *value);
    Ok(found)
}
fn declared(stage: Stage, d: &Declared, int64: &BTreeMap<(u32, u32), bool>, patches: &mut Vec<(usize, u32)>) -> Result<Reflection, String> {
    let mut out = Reflection { local_size: d.local_size, ..Default::default() };
    for [pointer, id, storage] in &d.variables {
        let pointee = if let (TYPE_POINTER, a) = d.kind(*pointer) { a[1] } else { 0 };
        let (inner, count) = d.element(pointee);
        let (op, a) = d.kind(inner);
        let decorations = d.decorations.get(id).cloned().unwrap_or_default();
        let mut name = d.name(*id);
        match storage {
            1 | 3 => {
                if decorations.built_in || (op == TYPE_STRUCT && d.built_in.contains(&inner)) {
                    continue;
                }
                if op == TYPE_STRUCT && d.names.contains_key(&inner) {
                    name = d.name(inner);
                }
                let (location, location_word) = decorations.location.map_or((None, 0), |(l, word)| (Some(l), word));
                let mut v = Interface { name: name.into(), location, location_word, base: base::FLOAT, components: 4, locations: 1 };
                if op != 0 && op != TYPE_STRUCT {
                    let (base, components, columns) = d.shape(inner);
                    (v.base, v.components, v.locations) = (base, components, columns.max(1).wrapping_mul(count.max(1)));
                }
                if *storage == 1 {
                    out.inputs.push(v);
                    continue;
                }
                out.outputs.push(v);
                if let Some(first) = location.filter(|_| stage == Stage::Fragment) {
                    (first..first.saturating_add(count.max(1))).take_while(|l| *l < 32).for_each(|l| out.fragment_outputs |= 1 << l);
                }
                continue;
            }
            0 | 2 | 12 if op != 0 => {}
            _ => continue,
        }

        let mut r = Descriptor { name: name.into(), count, dim: 1, ..Default::default() };
        let buffer_block = d.decorations.get(&inner).is_some_and(|d| d.buffer_block);
        let image = match (storage, op) {
            (12, _) => {
                r.kind = kind::STORAGE;
                None
            }
            (2, TYPE_STRUCT) => {
                r.kind = if buffer_block { kind::STORAGE } else { kind::UNIFORMS };
                None
            }
            (0, TYPE_SAMPLED_IMAGE) => {
                let image = Some(d.kind(a[0])).filter(|i| i.0 == TYPE_IMAGE).map(|i| i.1);
                r.kind = if image.is_some_and(|i| i[1] == 5) { kind::TEXEL_BUFFER } else { kind::SAMPLED };
                image
            }
            (0, TYPE_IMAGE) => {
                r.kind = match (a[1] == 5, a[5] == 2) {
                    (true, true) => kind::STORAGE_TEXEL_BUFFER,
                    (true, false) => kind::TEXEL_BUFFER,
                    (false, true) => kind::STORAGE_IMAGE,
                    (false, false) => kind::SAMPLED,
                };
                Some(a)
            }
            (0, TYPE_SAMPLER) => return Err("separate sampler objects are not GL GLSL".into()),
            _ => continue,
        };
        if r.kind == kind::UNIFORMS && (name == LOOSE_BLOCK || d.name(inner) == LOOSE_BLOCK) {
            loose_uniforms(d, inner, int64, &mut out);
            (r.set, r.binding) = (SET_UNIFORMS, LOOSE_BINDING + stage as u32);
            patches.extend(decorations.set.map(|(_, word)| (word, r.set)));
            patches.extend(decorations.binding.map(|(_, word)| (word, r.binding)));
            out.descriptors.push(r);
            continue;
        }
        if let Some(i) = image {
            (r.dim, r.shadow, r.arrayed, r.multisampled) = (i[1], i[2] == 1, i[3] != 0, i[4] != 0);
            r.base = d.shape(i[0]).0;
        } else {
            r.size = d.size(inner, 16);
        }
        let (Some((_, set_word)), Some((binding, binding_word))) = (decorations.set, decorations.binding) else {
            return Err(format!("resource '{name}' without set/binding decorations"));
        };
        r.binding = binding;
        r.set = match r.kind {
            _ if name.starts_with("fgo_tex_") => {
                r.kind = kind::BINDLESS;
                SET_BINDLESS
            }
            kind::UNIFORMS if binding >= MAX_UNIFORM_BLOCKS => return Err("uniform block binding out of range".into()),
            kind::UNIFORMS => SET_UNIFORMS,
            kind::STORAGE => SET_STORAGE,
            kind::SAMPLED | kind::TEXEL_BUFFER if binding >= IMAGE_UNITS => return Err("texture unit out of range".into()),
            kind::SAMPLED | kind::TEXEL_BUFFER => SET_UNITS,
            _ if binding >= IMAGE_UNITS => return Err("image unit out of range".into()),
            _ => {
                r.binding += IMAGE_UNITS;
                SET_UNITS
            }
        };
        patches.extend([(set_word, r.set), (binding_word, r.binding)]);
        out.descriptors.push(r);
    }
    Ok(out)
}
fn loose_uniforms(d: &Declared, block: u32, int64: &BTreeMap<(u32, u32), bool>, out: &mut Reflection) {
    let mut end = 0;
    for (k, member) in (0..).zip(d.kind(block).1) {
        let mut u = Uniform { offset: d.offset(block, k), columns: 1, ..Default::default() };
        u.name = d.member_names.get(&(block, k)).cloned().unwrap_or_default();
        let mut member = *member;
        if let (TYPE_ARRAY, a) = d.kind(member) {
            (u.array, u.array_stride) = (d.constants.get(&a[1]).copied().unwrap_or(0), d.stride(member));
            member = a[0];
        }
        let columns;
        (u.base, u.components, columns) = d.shape(member);
        if columns != 0 {
            (u.columns, u.matrix_stride) = (columns, d.matrix_stride(block, k));
        }
        if let Some(signed) = int64.get(&(block, k)) {
            (u.base, u.components) = (if *signed { base::INT64 } else { base::UINT64 }, 1);
        }
        let scalar = if matches!(u.base, base::DOUBLE | base::INT64 | base::UINT64) { 8 } else { 4 };
        let element = if u.columns > 1 { u.columns * u.matrix_stride } else { u.components * scalar };
        end = end.max(u.offset + if u.array != 0 { u.array * u.array_stride } else { element });
        out.uniforms.push(u);
    }
    out.loose_size = end.next_multiple_of(16);
}

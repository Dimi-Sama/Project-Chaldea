//! Copies of whole structs and arrays, member by member, for drivers that refuse the short form
//! (`src/render/vulkan/vk_spirv_int64.h`).
use super::spirv::{op::*, *};
use std::collections::{BTreeMap, HashMap, HashSet};

/* ---- stores through GPU addresses */

struct Splitter {
    module: Module,
    types: HashMap<u32, Ins>,
    constants: HashMap<u32, u32>,
    /// `ArrayStride` by array type, `Offset` by struct type and member.
    stride: HashMap<u32, u32>,
    offset: HashMap<(u32, u32), u32>,
    /// Pointers to GPU memory, by what they point to.
    pointers: HashMap<u32, u32>,
    index_type: u32,
    indices: BTreeMap<u32, u32>,
    /// Types and constants the new stores need.
    declared: Vec<Ins>,
    out: Vec<Ins>,
}
impl Splitter {
    fn composite(&self, id: u32) -> Option<&Ins> {
        self.types.get(&id).filter(|t| matches!(t.op, TYPE_STRUCT | TYPE_ARRAY))
    }
    fn index(&mut self, value: u32) -> u32 {
        if let Some(id) = self.indices.get(&value) {
            return *id;
        }
        let id = self.module.fresh();
        self.declared.push(Ins::new(CONSTANT, &[self.index_type, id, value]));
        self.indices.insert(value, id);
        id
    }
    /// Stores `value` of type `kind` at `root` followed by the indices of `path`.
    fn store(&mut self, root: u32, path: &mut Vec<u32>, kind: u32, value: u32, alignment: u32) -> Result<(), String> {
        let Some(t) = self.composite(kind).cloned() else {
            let mut pointer = root;
            if !path.is_empty() {
                pointer = self.module.fresh();
                let to = match self.pointers.get(&kind) {
                    Some(to) => *to,
                    None => {
                        let to = self.module.fresh();
                        self.declared.push(Ins::new(TYPE_POINTER, &[to, PHYSICAL_STORAGE, kind]));
                        self.pointers.insert(kind, to);
                        to
                    }
                };
                let mut chain = Ins::new(ACCESS_CHAIN, &[to, pointer, root]);
                chain.a.extend_from_slice(path);
                self.out.push(chain);
            }
            self.out.push(Ins::new(STORE, &[pointer, value, ALIGNED, if alignment == 0 { 4 } else { alignment }]));
            return Ok(());
        };
        let is_struct = t.op == TYPE_STRUCT;
        let count = if is_struct { t.a.len() as u32 - 1 } else { self.constants.get(&t.a[2]).copied().unwrap_or(0) };
        if count == 0 || count > 256 {
            return Err("composite store with an unknown or very large array length".into());
        }
        for k in 0..count {
            let member = if is_struct { t.a[1 + k as usize] } else { t.a[1] };
            let offset = if is_struct {
                *self.offset.get(&(kind, k)).ok_or("struct member without an Offset in a buffer store")?
            } else {
                self.stride.get(&kind).ok_or("array without an ArrayStride in a buffer store")?.wrapping_mul(k)
            };
            /* the largest power of two that divides both the alignment and the offset */
            let mut part = if alignment == 0 { 16 } else { alignment };
            while part > 1 && !offset.is_multiple_of(part) {
                part >>= 1;
            }
            let extracted = self.module.fresh();
            self.out.push(Ins::new(COMPOSITE_EXTRACT, &[member, extracted, value, k]));
            let index = self.index(k);
            path.push(index);
            self.store(root, path, member, extracted, part.max(4))?;
            path.pop();
        }
        Ok(())
    }
}

/// Every plain store of a struct or array through a GPU address as one store per member; how many there were.
pub fn split_buffer_stores(words: &mut Vec<u32>) -> Result<u32, String> {
    let (module, list) = Module::read(words)?;
    let mut s = Splitter {
        module,
        types: types(&list),
        constants: constants(&list),
        stride: HashMap::new(),
        offset: HashMap::new(),
        pointers: HashMap::new(),
        index_type: 0,
        indices: BTreeMap::new(),
        declared: Vec::new(),
        out: Vec::with_capacity(list.len()),
    };
    let (mut unsigned, mut signed) = (0, 0);
    let mut value_type = HashMap::new();
    let mut chains: HashMap<u32, &[u32]> = HashMap::new(); /* an access chain's base and indices */
    let mut uses: HashMap<u32, u32> = HashMap::new();
    for x in &list {
        match x.op {
            TYPE_INT if x.a[1] == 32 && x.a[2] == 0 => unsigned = x.a[0],
            TYPE_INT if x.a[1] == 32 && x.a[2] == 1 => signed = x.a[0],
            ACCESS_CHAIN | IN_BOUNDS_ACCESS_CHAIN => _ = chains.insert(x.a[1], &x.a[2..]),
            DECORATE if x.a.len() >= 3 && x.a[1] == 6 => _ = s.stride.insert(x.a[0], x.a[2]),
            MEMBER_DECORATE if x.a.len() >= 4 && x.a[2] == 35 => _ = s.offset.insert((x.a[0], x.a[1]), x.a[3]),
            TYPE_POINTER if x.a[1] == PHYSICAL_STORAGE => _ = s.pointers.insert(x.a[2], x.a[0]),
            _ => {}
        }
        if !matches!(x.op, TYPE_VOID..=TYPE_FORWARD_POINTER | NAME | DECORATE | MEMBER_DECORATE) {
            for id in x.a.iter().skip(if no_result_type(x.op) { 0 } else { 2 }) {
                *uses.entry(*id).or_default() += 1;
            }
        }
        if let Some((of, id)) = x.result() {
            value_type.insert(id, of);
        }
    }
    s.index_type = if signed != 0 { signed } else { unsigned };
    if s.index_type == 0 {
        s.index_type = s.module.fresh();
        s.declared.push(Ins::new(TYPE_INT, &[s.index_type, 32, 0]));
    }

    let mut first_function = None;
    let mut folded = HashSet::new(); /* access chains that only led to a store split here */
    let mut split = 0;
    for x in &list {
        if x.op == FUNCTION {
            first_function.get_or_insert(s.out.len());
        }
        if first_function.is_some() && x.op == STORE && x.plain_store() {
            let to = value_type.get(&x.a[0]).and_then(|t| s.types.get(t));
            let to = to.filter(|t| t.op == TYPE_POINTER && t.a[1] == PHYSICAL_STORAGE).map(|t| t.a[2]);
            if let Some(kind) = to.filter(|t| s.composite(*t).is_some()) {
                let (root, mut path) = match chains.get(&x.a[0]) {
                    Some(chain) if uses.get(&x.a[0]) == Some(&1) => {
                        folded.insert(x.a[0]);
                        (chain[0], chain[1..].to_vec())
                    }
                    _ => (x.a[0], Vec::new()),
                };
                s.store(root, &mut path, kind, x.a[1], x.a.get(3).copied().unwrap_or(0))?;
                split += 1;
                continue;
            }
        }
        s.out.push(x.clone());
    }
    if split != 0 {
        let (before, after) = s.out.split_at(first_function.unwrap_or(0));
        let kept = |x: &&Ins| !(matches!(x.op, ACCESS_CHAIN | IN_BOUNDS_ACCESS_CHAIN) && folded.contains(&x.a[1]));
        *words = s.module.write(before.iter().chain(&s.declared).chain(after).filter(kept));
    }
    Ok(split)
}

/* ---- OpCopyLogical */

struct Copier {
    module: Module,
    types: HashMap<u32, Ins>,
    constants: HashMap<u32, u32>,
    out: Vec<Ins>,
}
impl Copier {
    /// `value` of type `from` built again as type `to`: the same shape with other decorations.
    fn rebuild(&mut self, to: u32, from: u32, value: u32, result: Option<u32>) -> Result<u32, String> {
        if to == from {
            if let Some(result) = result {
                self.out.push(Ins::new(COPY_OBJECT, &[to, result, value]));
            }
            return Ok(result.unwrap_or(value));
        }
        let members = match (self.types.get(&to), self.types.get(&from)) {
            (Some(t), Some(f)) if t.op == TYPE_STRUCT && f.op == TYPE_STRUCT => {
                if t.a.len() != f.a.len() {
                    return Err("logical copy between structs of different member counts".into());
                }
                t.a[1..].iter().copied().zip(f.a[1..].iter().copied()).collect()
            }
            (Some(t), Some(f)) if t.op == TYPE_ARRAY && f.op == TYPE_ARRAY => {
                let length = |t: &Ins| self.constants.get(&t.a[2]).copied();
                match length(t).filter(|n| (1..=4096).contains(n) && length(f) == Some(*n)) {
                    Some(n) => vec![(t.a[1], f.a[1]); n as usize],
                    None => return Err("logical copy of an array of unknown or different length".into()),
                }
            }
            _ => return Err("logical copy between types of different shapes".into()),
        };
        let mut parts = Vec::with_capacity(members.len());
        for (k, (to, from)) in (0..).zip(members) {
            let part = self.module.fresh();
            self.out.push(Ins::new(COMPOSITE_EXTRACT, &[from, part, value, k]));
            parts.push(self.rebuild(to, from, part, None)?);
        }
        let id = result.unwrap_or_else(|| self.module.fresh());
        let mut whole = Ins::new(COMPOSITE_CONSTRUCT, &[to, id]);
        whole.a.append(&mut parts);
        self.out.push(whole);
        Ok(id)
    }
}

/// Every `OpCopyLogical` as member extracts and a construct, which is how SPIR-V before 1.4 writes it; how many there were.
pub fn expand_logical(words: &mut Vec<u32>) -> Result<u32, String> {
    let (module, list) = Module::read(words)?;
    let value_type: HashMap<u32, u32> = list.iter().filter_map(Ins::result).map(|(of, id)| (id, of)).collect();
    let mut c = Copier { module, types: types(&list), constants: constants(&list), out: Vec::with_capacity(list.len()) };
    let mut expanded = 0;
    for x in list {
        match value_type.get(x.a.get(2).unwrap_or(&0)) {
            Some(from) if x.op == COPY_LOGICAL && x.a.len() == 3 => {
                c.rebuild(x.a[0], *from, x.a[2], Some(x.a[1]))?;
                expanded += 1;
            }
            _ => c.out.push(x),
        }
    }
    if expanded != 0 {
        *words = c.module.write(&c.out);
    }
    Ok(expanded)
}

//! Vertex inputs fetched as integers and converted in the shader, for a device without the SCALED vertex formats
//! (`src/render/vulkan/vk_spirv_inputs.h`).
use super::spirv::{op::*, *};
use std::collections::{BTreeMap, HashMap, HashSet};

const LOCATION: u32 = 30;
const INPUT: u32 = 1;
/* what an input pointer points to; an index into the pointer goes one down */
const WHOLE_ARRAY: usize = 0;
const ELEMENT: usize = 1;
const COMPONENT: usize = 2;

struct Target {
    signed: bool,
    components: u32,
    /// The id of the array's length, when it is one.
    array_length: Option<u32>,
}
/// Of a converted variable, by level: its pointer types and the integer type a load gives. 0 where there is none.
#[derive(Clone, Default)]
struct Pointers {
    pointer: [u32; 3],
    value: [u32; 3],
    signed: bool,
}

/// The 32-bit integer types of the module being written.
struct Integers {
    /// (signed, components) to the id and where the module declares it (`None`: added here).
    known: BTreeMap<(bool, u32), (u32, Option<usize>)>,
    declared: HashSet<u32>,
    /// Declarations written earlier than where they were.
    moved: HashSet<usize>,
}
impl Integers {
    /// The type, declared before instruction `before`: an existing one is moved up if needed.
    fn get(&mut self, signed: bool, components: u32, before: usize, module: &mut Module, list: &[Ins], out: &mut Vec<Ins>) -> u32 {
        if let Some(&(id, at)) = self.known.get(&(signed, components)) {
            if let Some(at) = at
                && at >= before
                && self.declared.insert(id)
            {
                out.push(list[at].clone());
                self.moved.insert(at);
            }
            return id;
        }
        let id = module.fresh();
        out.push(match components {
            1 => Ins::new(TYPE_INT, &[id, 32, signed.into()]),
            n => Ins::new(TYPE_VECTOR, &[id, self.known[&(signed, 1)].0, n]),
        });
        self.known.insert((signed, components), (id, None));
        self.declared.insert(id);
        id
    }
}

/// The module with each float input at a location of the masks declared as an integer and converted after every load.
pub fn to_integers(words: &[u32], unsigned_mask: u32, signed_mask: u32) -> Result<Vec<u32>, String> {
    let (mut module, list) = Module::read(words)?;
    let (types, constants) = (types(&list), constants(&list));
    let location: HashMap<u32, u32> = list.iter().filter(|x| x.op == DECORATE && x.a.len() >= 3 && x.a[1] == LOCATION).map(|x| (x.a[0], x.a[2])).collect();
    let is_float = |id: u32| types.get(&id).is_some_and(|t| t.op == TYPE_FLOAT && t.a[1] == 32);
    /* a 32-bit float scalar: 1, a vector of n: n, anything else: nothing */
    let float_components = |id: u32| match types.get(&id) {
        Some(t) if t.op == TYPE_VECTOR && is_float(t.a[1]) => Some(t.a[2]),
        _ => is_float(id).then_some(1),
    };

    let mask = unsigned_mask | signed_mask;
    let (mut targets, mut found) = (HashMap::new(), 0);
    for x in list.iter().filter(|x| x.op == VARIABLE && x.a[2] == INPUT) {
        let Some(&at) = location.get(&x.a[1]).filter(|l| **l < 32 && mask >> **l & 1 != 0) else { continue };
        let signed = signed_mask >> at & 1 != 0;
        let pointee = types.get(&x.a[0]).filter(|t| t.op == TYPE_POINTER).map_or(0, |t| t.a[2]);
        let array = types.get(&pointee).filter(|t| t.op == TYPE_ARRAY);
        let (components, array_length, span) = match (float_components(pointee), array.and_then(|t| Some((t, *constants.get(&t.a[2])?)))) {
            (Some(n), _) => (n, None, 1),
            (None, Some((t, span))) => (float_components(t.a[1]).unwrap_or(0), Some(t.a[2]), span),
            _ => (0, None, 0),
        };
        if components == 0 {
            return Err(format!("input at location {at} is not a 32-bit float scalar, vector or array of them"));
        }
        let fetched = if signed { signed_mask } else { unsigned_mask };
        for k in at..at.saturating_add(span) {
            if k >= 32 || fetched >> k & 1 == 0 {
                return Err(format!("input array at location {at} is not fetched as integers of one signedness in every element"));
            }
            found |= 1 << k;
        }
        targets.insert(x.a[1], Target { signed, components, array_length });
    }
    if found != mask {
        return Err("not every requested location is a vertex input of this module".into());
    }

    let mut integers = Integers { known: BTreeMap::new(), declared: HashSet::new(), moved: HashSet::new() };
    for (k, x) in list.iter().enumerate().filter(|(_, x)| x.op == TYPE_INT && x.a[1] == 32) {
        integers.known.insert((x.a[2] != 0, 1), (x.a[0], Some(k)));
    }
    for (k, x) in list.iter().enumerate().filter(|(_, x)| x.op == TYPE_VECTOR) {
        for signed in [false, true] {
            if integers.known.get(&(signed, 1)).is_some_and(|i| i.0 == x.a[1]) {
                integers.known.insert((signed, x.a[2]), (x.a[0], Some(k)));
            }
        }
    }

    let mut out = Vec::with_capacity(list.len() + 16);
    /* a variable, or an access chain from one: whose types it has and the level it points to */
    let mut pointers: HashMap<u32, (Pointers, usize)> = HashMap::new();
    let mut in_functions = false;
    for (k, x) in list.iter().enumerate() {
        if integers.moved.contains(&k) {
            continue;
        }
        let mut x = x.clone();
        if matches!(x.op, TYPE_INT | TYPE_VECTOR) {
            integers.declared.insert(x.a[0]);
        }
        in_functions |= x.op == FUNCTION;
        if x.op == VARIABLE {
            if let Some(t) = targets.get(&x.a[1]) {
                let mut p = Pointers { signed: t.signed, ..Default::default() };
                p.value[COMPONENT] = integers.get(t.signed, 1, k, &mut module, &list, &mut out);
                p.value[ELEMENT] = integers.get(t.signed, t.components, k, &mut module, &list, &mut out);
                if let Some(length) = t.array_length {
                    p.value[WHOLE_ARRAY] = module.fresh();
                    out.push(Ins::new(TYPE_ARRAY, &[p.value[WHOLE_ARRAY], p.value[ELEMENT], length]));
                }
                for level in 0..3 {
                    if p.value[level] != 0 {
                        p.pointer[level] = module.fresh();
                        out.push(Ins::new(TYPE_POINTER, &[p.pointer[level], INPUT, p.value[level]]));
                    }
                }
                let level = if t.array_length.is_some() { WHOLE_ARRAY } else { ELEMENT };
                x.a[0] = p.pointer[level];
                pointers.insert(x.a[1], (p, level));
            }
        } else if in_functions {
            match x.op {
                ACCESS_CHAIN | IN_BOUNDS_ACCESS_CHAIN => {
                    if let Some((p, level)) = pointers.get(&x.a[2]).cloned() {
                        let level = level + x.a.len() - 3;
                        if level > COMPONENT {
                            return Err("access chain deeper than a component of a converted input".into());
                        }
                        if level == COMPONENT && p.value[ELEMENT] == p.value[COMPONENT] {
                            return Err("component access into a scalar converted input".into());
                        }
                        x.a[0] = p.pointer[level];
                        pointers.insert(x.a[1], (p, level));
                    }
                }
                LOAD => {
                    if let Some((p, level)) = pointers.get(&x.a[2]) {
                        if *level == WHOLE_ARRAY {
                            return Err("load of a whole converted input array".into());
                        }
                        let (float, result, loaded) = (x.a[0], x.a[1], module.fresh());
                        x.a[0] = p.value[*level];
                        x.a[1] = loaded;
                        out.push(x);
                        x = Ins::new(if p.signed { CONVERT_S_TO_F } else { CONVERT_U_TO_F }, &[float, result, loaded]);
                    }
                }
                STORE | COPY_MEMORY | FUNCTION_CALL | COPY_OBJECT if x.a.iter().any(|id| pointers.contains_key(id)) => {
                    return Err("a converted vertex input is used other than by loads".into());
                }
                _ => {}
            }
        }
        out.push(x);
    }
    Ok(module.write(&out))
}

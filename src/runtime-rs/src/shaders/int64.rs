//! 64-bit integers as pairs of 32-bit words, for a device without `shaderInt64`. What is rewritten, into what and what is
//! refused: `src/render/vulkan/vk_spirv_int64.h`.
use super::spirv::{op::*, *};
use std::collections::{BTreeMap, HashMap};

const FIND_U_MSB: u32 = 75;
const LDEXP: u32 = 53;
const GLSL: &str = "GLSL.std.450";

#[derive(Debug, Default)]
pub struct Lowered {
    /// (struct id, member) that were 64-bit integers or arrays of them, to whether they were signed.
    pub members: BTreeMap<(u32, u32), bool>,
    /// Rewritten instructions, constants included.
    pub count: u32,
    /// Rewritten instructions by opcode.
    pub opcodes: BTreeMap<u32, u32>,
    /// The module had 64-bit integers.
    pub changed: bool,
}

/// Rewrites the module. `split_stores`: a pair stored through a GPU address is two stores of a word.
pub fn lower(words: &mut Vec<u32>, split_stores: bool) -> Result<Lowered, String> {
    let (module, list) = Module::read(words)?;
    let mut l = Lowering { module, split_stores, ..Default::default() };
    let int64 = |x: &Ins| x.op == CAPABILITY && x.a[0] == CAP_INT64;
    l.learn(&list)?;
    if l.wide.is_empty() {
        /* the capability without a type is dropped */
        let changed = list.iter().any(int64);
        if changed {
            *words = l.module.write(list.iter().filter(|x| !int64(x)));
        }
        return Ok(Lowered { changed, ..Default::default() });
    }
    let members = l.check_uses(&list)?;
    let start = list.iter().position(|x| matches!(x.op, TYPE_VOID..=TYPE_FORWARD_POINTER | 41..=52 | VARIABLE | UNDEF)).unwrap_or(list.len());
    l.preamble(&list[..start]);
    let first_function = l.declarations_and_bodies(&list[start..])?;
    /* what the bodies turned out to need goes in front of the first function */
    let u32_type = l.u32;
    let mut needed: Vec<Ins> = l.constants.iter().map(|(value, id)| Ins::new(CONSTANT, &[u32_type, *id, *value])).collect();
    if let Some(pointer) = l.word_pointer {
        needed.push(Ins::new(TYPE_POINTER, &[pointer, PHYSICAL_STORAGE, u32_type]));
    }
    let (before, after) = l.out.split_at(first_function);
    *words = l.module.write(before.iter().chain(&needed).chain(after));
    Ok(Lowered { members, count: l.count, opcodes: l.opcodes, changed: true })
}

/// Whether the module declares neither a 64-bit integer type nor a capability for one.
pub fn free_of_int64(words: &[u32]) -> bool {
    instructions(words).is_ok_and(|mut list| {
        list.all(|i| {
            i.is_ok_and(|(_, op, a)| match op {
                CAPABILITY => a[0] != CAP_INT64 && a[0] != CAP_INT64_ATOMICS,
                TYPE_INT => a[1] != 64,
                _ => true,
            })
        })
    })
}

#[derive(Default)]
struct Lowering {
    module: Module,
    split_stores: bool,
    out: Vec<Ins>,
    /// The 64-bit integer types, to whether they are signed.
    wide: HashMap<u32, bool>,
    /// Of every value of the original module, its type there.
    value_type: HashMap<u32, u32>,
    types: HashMap<u32, Ins>,
    /* the types the rewritten instructions use: the module's own where it has them */
    u32: u32,
    pair: u32,
    boolean: u32,
    product: u32,
    glsl: u32,
    has_glsl: bool,
    /// The 32-bit constants asked for, by value.
    constants: BTreeMap<u32, u32>,
    /// Function types that became the same as an earlier one.
    same_function: HashMap<u32, u32>,
    /// A pointer to a word at a GPU address (`split_stores`).
    word_pointer: Option<u32>,
    count: u32,
    opcodes: BTreeMap<u32, u32>,
}
impl Lowering {
    /* ---- what the module has */

    fn is_wide(&self, value: u32) -> bool {
        self.value_type.get(&value).is_some_and(|t| self.wide.contains_key(t))
    }
    /// The type a type has after the rewrite.
    fn narrowed(&self, id: u32) -> u32 {
        if self.wide.contains_key(&id) { self.pair } else { id }
    }
    fn type_of(&self, value: u32) -> u32 {
        self.value_type.get(&value).copied().unwrap_or(0)
    }
    /// A 32-bit integer type: whether it is signed.
    fn int32(&self, id: u32) -> Option<bool> {
        self.types.get(&id).filter(|t| t.op == TYPE_INT && t.a[1] == 32).map(|t| t.a[2] != 0)
    }

    fn learn(&mut self, list: &[Ins]) -> Result<(), String> {
        self.types = types(list);
        for x in list {
            match x.op {
                CAPABILITY if matches!(x.a[0], CAP_INT64_ATOMICS | CAP_INT64_IMAGE) => {
                    return Err("64-bit integer atomics / images cannot be lowered".into());
                }
                TYPE_INT if x.a[1] == 64 => _ = self.wide.insert(x.a[0], x.a[2] != 0),
                TYPE_INT if x.a[1] == 32 && x.a[2] == 0 => self.u32 = x.a[0],
                TYPE_BOOL => self.boolean = x.a[0],
                EXT_INST_IMPORT if x.text(1) == GLSL => (self.glsl, self.has_glsl) = (x.a[0], true),
                _ => {}
            }
            if let Some((of, id)) = x.result() {
                self.value_type.insert(id, of);
            }
        }
        Ok(())
    }

    /// Refuses a 64-bit integer where a pair cannot stand; the struct members that were one.
    fn check_uses(&mut self, list: &[Ins]) -> Result<BTreeMap<(u32, u32), bool>, String> {
        let mut members = BTreeMap::new();
        /* 64-bit integers and arrays of them */
        let mut wide = self.wide.clone();
        for x in list {
            let element = |what: &str| if self.wide.contains_key(&x.a[1]) { Err(format!("{what} of 64-bit integers")) } else { Ok(()) };
            match x.op {
                TYPE_VECTOR => {
                    element("vector")?;
                    if x.a[2] == 2 && self.u32 != 0 && x.a[1] == self.u32 {
                        self.pair = x.a[0];
                    }
                }
                TYPE_MATRIX => element("matrix")?,
                TYPE_IMAGE => element("image")?,
                TYPE_ARRAY | TYPE_RUNTIME_ARRAY => {
                    if let Some(signed) = wide.get(&x.a[1]).copied() {
                        wide.insert(x.a[0], signed);
                    }
                    if x.op == TYPE_ARRAY && self.is_wide(x.a[2]) {
                        return Err("array length given by a 64-bit integer constant".into());
                    }
                }
                TYPE_STRUCT => {
                    for (k, member) in (0..).zip(&x.a[1..]) {
                        if let Some(signed) = wide.get(member) {
                            members.insert((x.a[0], k), *signed);
                        }
                    }
                }
                SPEC_CONSTANT | SPEC_CONSTANT_COMPOSITE | SPEC_CONSTANT_OP if self.wide.contains_key(&x.a[0]) => {
                    return Err("64-bit integer specialisation constant".into());
                }
                SPEC_CONSTANT_OP if x.a[3..].iter().any(|v| self.is_wide(*v)) => {
                    return Err("specialisation constant operation on a 64-bit integer".into());
                }
                _ => {}
            }
        }
        for id in [&mut self.u32, &mut self.pair, &mut self.boolean] {
            if *id == 0 {
                *id = self.module.fresh();
            }
        }
        self.product = self.module.fresh();
        if !self.has_glsl {
            self.glsl = self.module.fresh();
        }
        Ok(members)
    }

    /* ---- the module again */

    /// Everything before the types, then the types the rewritten instructions use.
    fn preamble(&mut self, list: &[Ins]) {
        for x in list {
            let gone = match x.op {
                CAPABILITY => x.a[0] == CAP_INT64,
                NAME | DECORATE => self.wide.contains_key(&x.a[0]),
                _ => false,
            };
            if x.op == MEMORY_MODEL && !self.has_glsl {
                let mut import = Ins::new(EXT_INST_IMPORT, &[self.glsl]);
                let mut text = GLSL.as_bytes().to_vec();
                text.resize((text.len() / 4 + 1) * 4, 0);
                import.a.extend(text.as_chunks().0.iter().map(|c| u32::from_le_bytes(*c)));
                self.out.push(import);
            }
            if !gone {
                self.out.push(x.clone());
            }
        }
        self.out.push(Ins::new(TYPE_INT, &[self.u32, 32, 0]));
        self.out.push(Ins::new(TYPE_VECTOR, &[self.pair, self.u32, 2]));
        self.out.push(Ins::new(TYPE_BOOL, &[self.boolean]));
        self.out.push(Ins::new(TYPE_STRUCT, &[self.product, self.u32, self.u32]));
    }

    /// Returns where in `out` the first function starts.
    fn declarations_and_bodies(&mut self, list: &[Ins]) -> Result<usize, String> {
        let mut function_types: HashMap<Vec<u32>, u32> = HashMap::new();
        let mut first_function = None;
        for x in list {
            let mut x = x.clone();
            let own = match x.op {
                TYPE_INT => x.a[0] == self.u32 || self.wide.contains_key(&x.a[0]),
                TYPE_VECTOR => x.a[0] == self.pair,
                TYPE_BOOL => true,
                _ => false,
            };
            if own {
                continue;
            }
            match x.op {
                TYPE_VECTOR | TYPE_MATRIX | TYPE_ARRAY | TYPE_RUNTIME_ARRAY => x.a[1] = self.narrowed(x.a[1]),
                TYPE_POINTER => x.a[2] = self.narrowed(x.a[2]),
                TYPE_STRUCT | TYPE_FUNCTION => x.a[1..].iter_mut().for_each(|t| *t = self.narrowed(*t)),
                _ => {}
            }
            match x.op {
                TYPE_FUNCTION => {
                    /* two function types may have become one, which a module may declare once only */
                    if let Some(first) = function_types.get(&x.a[1..]) {
                        self.same_function.insert(x.a[0], *first);
                        continue;
                    }
                    function_types.insert(x.a[1..].to_vec(), x.a[0]);
                    self.out.push(x);
                }
                CONSTANT if self.wide.contains_key(&x.a[0]) => {
                    let (low, high) = (self.module.fresh(), self.module.fresh());
                    self.out.push(Ins::new(CONSTANT, &[self.u32, low, x.a[2]]));
                    self.out.push(Ins::new(CONSTANT, &[self.u32, high, x.a.get(3).copied().unwrap_or(0)]));
                    self.out.push(Ins::new(CONSTANT_COMPOSITE, &[self.pair, x.a[1], low, high]));
                    self.count += 1;
                }
                FUNCTION => {
                    first_function.get_or_insert(self.out.len());
                    x.a[0] = self.narrowed(x.a[0]);
                    if let Some(first) = self.same_function.get(&x.a[3]) {
                        x.a[3] = *first;
                    }
                    self.out.push(x);
                }
                _ if no_result_type(x.op) => self.without_result(x)?,
                _ if x.a.len() < 2 => self.out.push(x),
                _ => self.value(x)?,
            }
        }
        Ok(first_function.unwrap_or(self.out.len()))
    }

    /// Only data movement may touch a 64-bit value among these.
    fn without_result(&mut self, x: Ins) -> Result<(), String> {
        match x.op {
            STORE if self.split_stores && self.is_wide(x.a[1]) && x.plain_store() => {
                let to = self.types.get(&self.type_of(x.a[0]));
                if to.is_some_and(|t| t.op == TYPE_POINTER && t.a[1] == PHYSICAL_STORAGE) {
                    let module = &mut self.module;
                    let pointer = *self.word_pointer.get_or_insert_with(|| module.fresh());
                    let (c0, c1) = (self.constant(0), self.constant(1));
                    let at_low = self.emit(ACCESS_CHAIN, pointer, &[x.a[0], c0]);
                    let at_high = self.emit(ACCESS_CHAIN, pointer, &[x.a[0], c1]);
                    let (low, high) = self.halves(x.a[1]);
                    self.out.push(Ins::new(STORE, &[at_low, low, ALIGNED, 4]));
                    self.out.push(Ins::new(STORE, &[at_high, high, ALIGNED, 4]));
                    self.rewritten(STORE);
                    return Ok(());
                }
            }
            NAME | DECORATE if self.wide.contains_key(&x.a[0]) => return Ok(()),
            SWITCH if self.is_wide(x.a[0]) => return Err("switch on a 64-bit integer".into()),
            ATOMIC_STORE if self.is_wide(x.a[3]) => return Err("64-bit integer atomic store".into()),
            _ => {}
        }
        self.out.push(x);
        Ok(())
    }

    /// Whether an instruction whose result is no 64-bit integer reads one. Only operands that are values are looked at: a
    /// literal may be the same number as an id.
    fn reads_wide(&self, x: &Ins) -> bool {
        let values = match x.op {
            I_EQUAL..=S_LESS_THAN_EQUAL => 2..4,
            U_CONVERT | S_CONVERT | CONVERT_U_TO_F | CONVERT_S_TO_F | BITCAST | CONVERT_U_TO_PTR => 2..3,
            ACCESS_CHAIN | IN_BOUNDS_ACCESS_CHAIN | PTR_ACCESS_CHAIN | IN_BOUNDS_PTR_ACCESS_CHAIN => 3..x.a.len(),
            EXT_INST => 4..x.a.len(),
            /* atomics and subgroup operations */
            227..=242 | 333..=366 => 2..x.a.len(),
            _ => return false,
        };
        x.a.get(values).is_some_and(|v| v.iter().any(|id| self.is_wide(*id)))
    }

    fn value(&mut self, mut x: Ins) -> Result<(), String> {
        let (kind, result) = (x.a[0], x.a[1]);
        let wide = self.wide.contains_key(&kind);
        let same = !wide && !self.reads_wide(&x);
        x.a[0] = self.narrowed(kind);
        match x.op {
            _ if same => {}
            /* data movement and bit by bit operations are the same on a pair */
            UNDEF | LOAD | COPY_OBJECT | COMPOSITE_CONSTRUCT..=COMPOSITE_INSERT | SELECT | PHI | FUNCTION_CALL | FUNCTION_PARAMETER => {}
            VARIABLE | CONSTANT_NULL | CONSTANT_COMPOSITE | BITWISE_AND | BITWISE_OR | BITWISE_XOR | NOT | COPY_LOGICAL => {}
            ACCESS_CHAIN | IN_BOUNDS_ACCESS_CHAIN | PTR_ACCESS_CHAIN | IN_BOUNDS_PTR_ACCESS_CHAIN => {
                if x.a[3..].iter().any(|v| self.is_wide(*v)) {
                    return Err("64-bit integer used as an access chain index".into());
                }
            }
            _ => {
                self.rewritten(x.op);
                return self.operation(x, kind, result, wide);
            }
        }
        self.out.push(x);
        Ok(())
    }

    /* ---- instructions of a function body. Ids are given out in the order of the calls. */

    fn rewritten(&mut self, op: u32) {
        self.count += 1;
        *self.opcodes.entry(op).or_default() += 1;
    }
    fn emit_as(&mut self, op: u32, kind: u32, result: u32, operands: &[u32]) {
        let mut a = Vec::with_capacity(operands.len() + 2);
        a.extend_from_slice(&[kind, result]);
        a.extend_from_slice(operands);
        self.out.push(Ins { op, a });
    }
    fn emit(&mut self, op: u32, kind: u32, operands: &[u32]) -> u32 {
        let result = self.module.fresh();
        self.emit_as(op, kind, result, operands);
        result
    }
    fn word(&mut self, op: u32, operands: &[u32]) -> u32 {
        self.emit(op, self.u32, operands)
    }
    fn test(&mut self, op: u32, operands: &[u32]) -> u32 {
        self.emit(op, self.boolean, operands)
    }
    fn select(&mut self, condition: u32, yes: u32, no: u32) -> u32 {
        self.word(SELECT, &[condition, yes, no])
    }
    fn constant(&mut self, value: u32) -> u32 {
        let module = &mut self.module;
        *self.constants.entry(value).or_insert_with(|| module.fresh())
    }
    fn halves(&mut self, value: u32) -> (u32, u32) {
        (self.word(COMPOSITE_EXTRACT, &[value, 0]), self.word(COMPOSITE_EXTRACT, &[value, 1]))
    }
    fn join(&mut self, result: u32, low: u32, high: u32) {
        self.emit_as(COMPOSITE_CONSTRUCT, self.pair, result, &[low, high]);
    }
    fn unsigned(&mut self, value: u32) -> u32 {
        let known = self.value_type.get(&value).copied().unwrap_or(self.u32);
        if self.int32(known) == Some(false) { value } else { self.word(BITCAST, &[value]) }
    }

    fn add(&mut self, a: (u32, u32), b: (u32, u32)) -> (u32, u32) {
        let low = self.word(I_ADD, &[a.0, b.0]);
        let over = self.test(U_LESS_THAN, &[low, a.0]);
        let (one, zero) = (self.constant(1), self.constant(0));
        let carry = self.select(over, one, zero);
        let high = self.word(I_ADD, &[a.1, b.1]);
        (low, self.word(I_ADD, &[high, carry]))
    }
    fn subtract(&mut self, a: (u32, u32), b: (u32, u32)) -> (u32, u32) {
        let low = self.word(I_SUB, &[a.0, b.0]);
        let under = self.test(U_LESS_THAN, &[a.0, b.0]);
        let (one, zero) = (self.constant(1), self.constant(0));
        let borrow = self.select(under, one, zero);
        let high = self.word(I_SUB, &[a.1, b.1]);
        (low, self.word(I_SUB, &[high, borrow]))
    }

    /// An unsigned value as a 32-bit float, rounded to nearest even as the conversion of a 64-bit integer is: above 2^32 the
    /// value is shifted right until it fits a word, with a sticky bit for every 1 shifted out (so that the rounding of the
    /// conversion sees them), then scaled back exactly.
    fn float_of(&mut self, (low, high): (u32, u32), float: u32, result: Option<u32>) -> u32 {
        let small = self.emit(CONVERT_U_TO_F, float, &[low]);
        let msb = self.word(EXT_INST, &[self.glsl, FIND_U_MSB, high]);
        let one = self.constant(1);
        let n = self.word(I_ADD, &[msb, one]); /* 1..32 when high != 0 */
        let c32 = self.constant(32);
        let all_out = self.test(I_EQUAL, &[n, c32]);
        let up = self.word(I_SUB, &[c32, n]);
        let from_high = self.word(SHIFT_LEFT_LOGICAL, &[high, up]);
        let zero = self.constant(0);
        let down = self.word(SHIFT_RIGHT_LOGICAL, &[low, n]);
        let from_low = self.select(all_out, zero, down);
        let ones = self.constant(!0);
        let power = self.word(SHIFT_LEFT_LOGICAL, &[one, n]);
        let below = self.word(I_SUB, &[power, one]);
        let mask = self.select(all_out, ones, below);
        let out = self.word(BITWISE_AND, &[low, mask]);
        let lost = self.test(I_NOT_EQUAL, &[out, zero]);
        let sticky = self.select(lost, one, zero);
        let kept = self.word(BITWISE_OR, &[from_high, from_low]);
        let kept = self.word(BITWISE_OR, &[kept, sticky]);
        let kept = self.emit(CONVERT_U_TO_F, float, &[kept]);
        let big = self.emit(EXT_INST, float, &[self.glsl, LDEXP, kept, n]);
        let fits = self.test(I_EQUAL, &[high, zero]);
        let id = self.module.fresh();
        let result = result.unwrap_or(id);
        self.emit_as(SELECT, float, result, &[fits, small, big]);
        result
    }

    fn shift(&mut self, op: u32, result: u32, value: u32, count: u32) -> Result<(), String> {
        if !self.is_wide(value) {
            return Err("shift of a 32-bit value by a 64-bit count".into());
        }
        let count = if self.is_wide(count) {
            self.word(COMPOSITE_EXTRACT, &[count, 0])
        } else if self.int32(self.type_of(count)).is_none() {
            return Err("shift count of a width other than 32 or 64 bits".into());
        } else {
            self.unsigned(count)
        };
        let (low, high) = self.halves(value);
        let c63 = self.constant(63);
        let n = self.word(BITWISE_AND, &[count, c63]);
        let c32 = self.constant(32);
        let big = self.test(U_GREATER_THAN_EQUAL, &[n, c32]);
        let c31 = self.constant(31);
        let m = self.word(BITWISE_AND, &[n, c31]);
        let zero = self.constant(0);
        let still = self.test(I_EQUAL, &[m, zero]);
        let rest = self.word(I_SUB, &[c32, m]);
        let (low, high) = if op == SHIFT_LEFT_LOGICAL {
            let shifted_low = self.word(SHIFT_LEFT_LOGICAL, &[low, m]);
            let over = self.word(SHIFT_RIGHT_LOGICAL, &[low, rest]);
            let carry = self.select(still, zero, over);
            let shifted_high = self.word(SHIFT_LEFT_LOGICAL, &[high, m]);
            let shifted_high = self.word(BITWISE_OR, &[shifted_high, carry]);
            (self.select(big, zero, shifted_low), self.select(big, shifted_low, shifted_high))
        } else {
            let shifted_high = self.word(op, &[high, m]);
            let over = self.word(SHIFT_LEFT_LOGICAL, &[high, rest]);
            let carry = self.select(still, zero, over);
            let shifted_low = self.word(SHIFT_RIGHT_LOGICAL, &[low, m]);
            let shifted_low = self.word(BITWISE_OR, &[shifted_low, carry]);
            let fill = if op == SHIFT_RIGHT_ARITHMETIC { self.word(op, &[high, c31]) } else { zero };
            (self.select(big, shifted_high, shifted_low), self.select(big, fill, shifted_high))
        };
        self.join(result, low, high);
        Ok(())
    }

    /// An instruction with no equal form on a pair. `kind`: its type in the original module.
    fn operation(&mut self, x: Ins, kind: u32, result: u32, wide: bool) -> Result<(), String> {
        let first = x.a.get(2).copied().unwrap_or(0);
        match x.op {
            I_ADD | I_SUB => {
                let (a, b) = (self.halves(first), self.halves(x.a[3]));
                let (low, high) = if x.op == I_ADD { self.add(a, b) } else { self.subtract(a, b) };
                self.join(result, low, high);
            }
            S_NEGATE => {
                let zero = self.constant(0);
                let value = self.halves(first);
                let (low, high) = self.subtract((zero, zero), value);
                self.join(result, low, high);
            }
            I_MUL => {
                let (a, b) = (self.halves(first), self.halves(x.a[3]));
                let product = self.emit(U_MUL_EXTENDED, self.product, &[a.0, b.0]);
                let (low, high) = self.halves(product);
                let (left, right) = (self.word(I_MUL, &[a.0, b.1]), self.word(I_MUL, &[a.1, b.0]));
                let cross = self.word(I_ADD, &[left, right]);
                let high = self.word(I_ADD, &[high, cross]);
                self.join(result, low, high);
            }
            SHIFT_LEFT_LOGICAL | SHIFT_RIGHT_LOGICAL | SHIFT_RIGHT_ARITHMETIC => self.shift(x.op, result, first, x.a[3])?,
            I_EQUAL | I_NOT_EQUAL => {
                let (a, b) = (self.halves(first), self.halves(x.a[3]));
                let (low, high) = (self.test(x.op, &[a.0, b.0]), self.test(x.op, &[a.1, b.1]));
                self.emit_as(if x.op == I_EQUAL { LOGICAL_AND } else { LOGICAL_OR }, kind, result, &[low, high]);
            }
            U_GREATER_THAN..=S_LESS_THAN_EQUAL => {
                /* the high words in strict order, or equal and the low words in the operation's own order, unsigned */
                let (high_op, low_op) = match x.op {
                    U_LESS_THAN | U_LESS_THAN_EQUAL => (U_LESS_THAN, x.op),
                    U_GREATER_THAN | U_GREATER_THAN_EQUAL => (U_GREATER_THAN, x.op),
                    S_LESS_THAN => (S_LESS_THAN, U_LESS_THAN),
                    S_LESS_THAN_EQUAL => (S_LESS_THAN, U_LESS_THAN_EQUAL),
                    S_GREATER_THAN => (S_GREATER_THAN, U_GREATER_THAN),
                    _ => (S_GREATER_THAN, U_GREATER_THAN_EQUAL),
                };
                let (a, b) = (self.halves(first), self.halves(x.a[3]));
                let strict = self.test(high_op, &[a.1, b.1]);
                let (equal, low) = (self.test(I_EQUAL, &[a.1, b.1]), self.test(low_op, &[a.0, b.0]));
                let tie = self.test(LOGICAL_AND, &[equal, low]);
                self.emit_as(LOGICAL_OR, kind, result, &[strict, tie]);
            }
            U_CONVERT | S_CONVERT if wide && self.is_wide(first) => self.emit_as(COPY_OBJECT, self.pair, result, &[first]),
            U_CONVERT | S_CONVERT if wide => {
                if self.int32(self.type_of(first)).is_none() {
                    return Err("conversion to a 64-bit integer from a width other than 32 bits".into());
                }
                let low = self.unsigned(first);
                let high = if x.op == S_CONVERT {
                    let c31 = self.constant(31);
                    self.word(SHIFT_RIGHT_ARITHMETIC, &[low, c31])
                } else {
                    self.constant(0)
                };
                self.join(result, low, high);
            }
            U_CONVERT | S_CONVERT => match self.int32(kind) {
                None => return Err("conversion from a 64-bit integer to a width other than 32 bits".into()),
                Some(false) => self.emit_as(COMPOSITE_EXTRACT, kind, result, &[first, 0]),
                Some(true) => {
                    let low = self.word(COMPOSITE_EXTRACT, &[first, 0]);
                    self.emit_as(BITCAST, kind, result, &[low]);
                }
            },
            /* the same 64 bits, now a pair on the integer side: a copy when both sides are, a valid cast otherwise */
            BITCAST if self.narrowed(self.type_of(first)) == x.a[0] => self.emit_as(COPY_OBJECT, x.a[0], result, &[first]),
            BITCAST => self.out.push(x),
            CONVERT_U_TO_PTR => self.emit_as(BITCAST, x.a[0], result, &[first]),
            CONVERT_PTR_TO_U => self.emit_as(BITCAST, self.pair, result, &[first]),
            CONVERT_U_TO_F | CONVERT_S_TO_F => {
                if !self.types.get(&kind).is_some_and(|t| matches!(t.op, TYPE_INT | TYPE_FLOAT) && t.a[1] == 32) {
                    return Err("conversion of a 64-bit integer to a float other than 32 bits".into());
                }
                let value = self.halves(first);
                if x.op == CONVERT_U_TO_F {
                    self.float_of(value, kind, Some(result));
                    return Ok(());
                }
                let zero = self.constant(0);
                let negative = self.test(S_LESS_THAN, &[value.1, zero]);
                let opposite = self.subtract((zero, zero), value);
                let size = (self.select(negative, opposite.0, value.0), self.select(negative, opposite.1, value.1));
                let float = self.float_of(size, kind, None);
                let minus = self.emit(F_NEGATE, kind, &[float]);
                self.module.fresh();
                self.emit_as(SELECT, kind, result, &[negative, minus, float]);
            }
            op => {
                let extended = x.a.get(3).filter(|_| op == EXT_INST).map(|n| format!(" (extended instruction {n})")).unwrap_or_default();
                return Err(format!("instruction {op}{extended} on a 64-bit integer has no exact 32-bit form here"));
            }
        }
        Ok(())
    }
}

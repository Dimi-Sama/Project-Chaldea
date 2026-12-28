//! A SPIR-V module as a list of instructions, for the passes that rewrite one.
use std::collections::HashMap;

pub const MAGIC: u32 = 0x0723_0203;
/// `PhysicalStorageBuffer`: a pointer made from a GPU address.
pub const PHYSICAL_STORAGE: u32 = 5349;
/// The memory operand `Aligned`.
pub const ALIGNED: u32 = 2;
pub const CAP_INT64: u32 = 11;
pub const CAP_INT64_ATOMICS: u32 = 12;
pub const CAP_INT64_IMAGE: u32 = 5016;
pub const CAP_FLOAT32_ATOMIC_ADD: u32 = 6033;

pub mod op {
    pub const UNDEF: u32 = 1;
    pub const NAME: u32 = 5;
    pub const MEMBER_NAME: u32 = 6;
    pub const EXT_INST_IMPORT: u32 = 11;
    pub const EXT_INST: u32 = 12;
    pub const MEMORY_MODEL: u32 = 14;
    pub const EXECUTION_MODE: u32 = 16;
    pub const CAPABILITY: u32 = 17;
    pub const TYPE_VOID: u32 = 19;
    pub const TYPE_BOOL: u32 = 20;
    pub const TYPE_INT: u32 = 21;
    pub const TYPE_FLOAT: u32 = 22;
    pub const TYPE_VECTOR: u32 = 23;
    pub const TYPE_MATRIX: u32 = 24;
    pub const TYPE_IMAGE: u32 = 25;
    pub const TYPE_SAMPLER: u32 = 26;
    pub const TYPE_SAMPLED_IMAGE: u32 = 27;
    pub const TYPE_ARRAY: u32 = 28;
    pub const TYPE_RUNTIME_ARRAY: u32 = 29;
    pub const TYPE_STRUCT: u32 = 30;
    pub const TYPE_POINTER: u32 = 32;
    pub const TYPE_FUNCTION: u32 = 33;
    pub const TYPE_FORWARD_POINTER: u32 = 39;
    pub const CONSTANT: u32 = 43;
    pub const CONSTANT_COMPOSITE: u32 = 44;
    pub const CONSTANT_NULL: u32 = 46;
    pub const SPEC_CONSTANT: u32 = 50;
    pub const SPEC_CONSTANT_COMPOSITE: u32 = 51;
    pub const SPEC_CONSTANT_OP: u32 = 52;
    pub const FUNCTION: u32 = 54;
    pub const FUNCTION_PARAMETER: u32 = 55;
    pub const FUNCTION_CALL: u32 = 57;
    pub const VARIABLE: u32 = 59;
    pub const LOAD: u32 = 61;
    pub const STORE: u32 = 62;
    pub const COPY_MEMORY: u32 = 63;
    pub const ACCESS_CHAIN: u32 = 65;
    pub const IN_BOUNDS_ACCESS_CHAIN: u32 = 66;
    pub const PTR_ACCESS_CHAIN: u32 = 67;
    pub const IN_BOUNDS_PTR_ACCESS_CHAIN: u32 = 70;
    pub const DECORATE: u32 = 71;
    pub const MEMBER_DECORATE: u32 = 72;
    pub const COMPOSITE_CONSTRUCT: u32 = 80;
    pub const COMPOSITE_EXTRACT: u32 = 81;
    pub const COMPOSITE_INSERT: u32 = 82;
    pub const COPY_OBJECT: u32 = 83;
    pub const CONVERT_S_TO_F: u32 = 111;
    pub const CONVERT_U_TO_F: u32 = 112;
    pub const U_CONVERT: u32 = 113;
    pub const S_CONVERT: u32 = 114;
    pub const CONVERT_PTR_TO_U: u32 = 117;
    pub const CONVERT_U_TO_PTR: u32 = 120;
    pub const BITCAST: u32 = 124;
    pub const S_NEGATE: u32 = 126;
    pub const F_NEGATE: u32 = 127;
    pub const I_ADD: u32 = 128;
    pub const I_SUB: u32 = 130;
    pub const I_MUL: u32 = 132;
    pub const U_MUL_EXTENDED: u32 = 151;
    pub const LOGICAL_OR: u32 = 166;
    pub const LOGICAL_AND: u32 = 167;
    pub const SELECT: u32 = 169;
    pub const I_EQUAL: u32 = 170;
    pub const I_NOT_EQUAL: u32 = 171;
    pub const U_GREATER_THAN: u32 = 172;
    pub const S_GREATER_THAN: u32 = 173;
    pub const U_GREATER_THAN_EQUAL: u32 = 174;
    pub const U_LESS_THAN: u32 = 176;
    pub const S_LESS_THAN: u32 = 177;
    pub const U_LESS_THAN_EQUAL: u32 = 178;
    pub const S_LESS_THAN_EQUAL: u32 = 179;
    pub const SHIFT_RIGHT_LOGICAL: u32 = 194;
    pub const SHIFT_RIGHT_ARITHMETIC: u32 = 195;
    pub const SHIFT_LEFT_LOGICAL: u32 = 196;
    pub const BITWISE_OR: u32 = 197;
    pub const BITWISE_XOR: u32 = 198;
    pub const BITWISE_AND: u32 = 199;
    pub const NOT: u32 = 200;
    pub const ATOMIC_STORE: u32 = 228;
    pub const PHI: u32 = 245;
    pub const SWITCH: u32 = 251;
    pub const COPY_LOGICAL: u32 = 400;
}
use op::*;

/// One instruction: `a` is everything after the opcode word.
#[derive(Clone, Debug)]
pub struct Ins {
    pub op: u32,
    pub a: Vec<u32>,
}
impl Ins {
    pub fn new(op: u32, a: &[u32]) -> Self {
        Self { op, a: a.to_vec() }
    }
    /// A struct, array, vector or scalar declaration (not a forward pointer, which declares nothing new).
    pub fn declares_type(&self) -> bool {
        (TYPE_VOID..TYPE_FORWARD_POINTER).contains(&self.op)
    }
    /// `(type, result)` of an instruction that gives a value.
    pub fn result(&self) -> Option<(u32, u32)> {
        (!no_result_type(self.op) && self.a.len() >= 2).then(|| (self.a[0], self.a[1]))
    }
    /// A store without memory operands other than an alignment.
    pub fn plain_store(&self) -> bool {
        self.a.len() == 2 || (self.a.len() == 4 && self.a[2] == ALIGNED)
    }
    /// The literal string from operand `from` on.
    pub fn text(&self, from: usize) -> String {
        let bytes: Vec<u8> = self.a[from..].iter().flat_map(|w| w.to_le_bytes()).take_while(|b| *b != 0).collect();
        String::from_utf8_lossy(&bytes).into_owned()
    }
}

/// Instructions whose first operand is not a type id.
pub fn no_result_type(op: u32) -> bool {
    (TYPE_VOID..=TYPE_FORWARD_POINTER).contains(&op)
        || matches!(op, 0 | 2..=8 | 10 | 11 | 14..=17 | 56 | 62..=64 | 71..=75 | 99 | 218..=221 | 224 | 225 | 228 | 246..=257 | 317 | 330..=332)
        || matches!(op, 4416 | 5364 | 5365 | 5380 | 5632 | 5633)
}

/// The operands an instruction has at least. The passes read them without asking again, so a shorter one is refused here.
fn least_operands(op: u32) -> usize {
    match op {
        NAME | EXT_INST_IMPORT | DECORATE | EXECUTION_MODE | STORE | SWITCH | PHI | UNDEF | CONSTANT_NULL | CONSTANT_COMPOSITE => 2,
        TYPE_FLOAT | TYPE_SAMPLED_IMAGE | TYPE_RUNTIME_ARRAY | TYPE_FUNCTION | FUNCTION_PARAMETER | COMPOSITE_CONSTRUCT => 2,
        MEMBER_NAME | MEMBER_DECORATE | TYPE_INT | TYPE_VECTOR | TYPE_MATRIX | TYPE_ARRAY | TYPE_POINTER | CONSTANT | VARIABLE | LOAD => 3,
        SPEC_CONSTANT | SPEC_CONSTANT_COMPOSITE | SPEC_CONSTANT_OP | FUNCTION_CALL | COMPOSITE_EXTRACT | COPY_OBJECT | COPY_LOGICAL => 3,
        ACCESS_CHAIN | IN_BOUNDS_ACCESS_CHAIN | PTR_ACCESS_CHAIN | IN_BOUNDS_PTR_ACCESS_CHAIN | NOT => 3,
        CONVERT_S_TO_F..=S_CONVERT | CONVERT_PTR_TO_U | CONVERT_U_TO_PTR | BITCAST | S_NEGATE => 3,
        FUNCTION | EXT_INST | COMPOSITE_INSERT | ATOMIC_STORE | I_ADD | I_SUB | I_MUL => 4,
        I_EQUAL..=S_LESS_THAN_EQUAL | SHIFT_RIGHT_LOGICAL..=BITWISE_AND => 4,
        SELECT => 5,
        TYPE_IMAGE => 8,
        CAPABILITY | TYPE_VOID..=TYPE_FORWARD_POINTER => 1,
        _ => 0,
    }
}

/// The index of the first word, the opcode and the operands; or why the module cannot be read any further.
type Read<'a> = Result<(usize, u32, &'a [u32]), String>;
pub fn instructions(words: &[u32]) -> Result<impl Iterator<Item = Read<'_>>, String> {
    if words.len() < 5 || words[0] != MAGIC {
        return Err("not a SPIR-V module".into());
    }
    let mut at = 5;
    Ok(std::iter::from_fn(move || {
        let first = *words.get(at)?;
        let (count, op, here) = ((first >> 16) as usize, first & 0xffff, at);
        if count == 0 || count > words.len() - at || count - 1 < least_operands(op) {
            at = words.len();
            return Some(Err("malformed SPIR-V instruction".into()));
        }
        at += count;
        Some(Ok((here, op, &words[here + 1..here + count])))
    }))
}

/// A module taken apart: its header (word 3 is the first free id) and its instructions.
#[derive(Default)]
pub struct Module {
    header: [u32; 5],
    pub bound: u32,
}
impl Module {
    pub fn read(words: &[u32]) -> Result<(Self, Vec<Ins>), String> {
        let list = instructions(words)?.map(|i| i.map(|(_, op, a)| Ins::new(op, a))).collect::<Result<_, _>>()?;
        let header = [words[0], words[1], words[2], words[3], words[4]];
        Ok((Self { header, bound: header[3] }, list))
    }
    /// An id nothing uses yet.
    pub fn fresh(&mut self) -> u32 {
        self.bound += 1;
        self.bound - 1
    }
    pub fn write<'a>(&self, list: impl IntoIterator<Item = &'a Ins>) -> Vec<u32> {
        let mut words = self.header.to_vec();
        words[3] = self.bound;
        for i in list {
            words.push(((i.a.len() as u32 + 1) << 16) | i.op);
            words.extend_from_slice(&i.a);
        }
        words
    }
}

/// The type declarations of a module, by id.
pub fn types(list: &[Ins]) -> HashMap<u32, Ins> {
    list.iter().filter(|x| x.declares_type()).map(|x| (x.a[0], x.clone())).collect()
}
/// The low words of a module's integer constants, by id.
pub fn constants(list: &[Ins]) -> HashMap<u32, u32> {
    list.iter().filter(|x| x.op == CONSTANT).map(|x| (x.a[1], x.a[2])).collect()
}

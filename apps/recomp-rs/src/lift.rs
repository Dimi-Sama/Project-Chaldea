//! Machine code -> C over an explicit processor state (`src/guest/boot/executor/lift_rt.h`). The Rust version of
//! `scripts/ghidra/LiftPcode.java`: the same decoder (SLEIGH, as the libsla library), the same text. Nothing is guessed: what
//! has no exact form is an error.
use std::collections::{BTreeMap, HashMap, HashSet};
use std::fmt::Write;

use libsla::{Address, AddressSpace, AddressSpaceType, BoolOp, FloatOp, GhidraSleigh, InstructionLoader, IntOp, IntSign, OpCode, PseudoOp, Sleigh, VarnodeData};

use crate::Result;
use crate::image::Image;
use crate::map::{Func, Map};

const SLA: &[u8] = include_bytes!("../sleigh/x86-64.sla");
const PSPEC: &str = include_str!("../sleigh/x86-64.pspec");

#[derive(Clone, Copy, PartialEq)]
enum Space {
    Const,
    Reg,
    Uniq,
    Ram,
}

#[derive(Clone, Copy)]
pub struct Var {
    space: Space,
    pub off: u64,
    size: usize,
}

pub struct Op {
    pub code: OpCode,
    out: Option<Var>,
    pub inputs: Vec<Var>,
}

/// One decoded instruction.
pub struct Insn {
    pub rva: u32,
    pub len: u32,
    pub ops: Vec<Op>,
}

struct Loader<'a>(&'a Image);

impl InstructionLoader for Loader<'_> {
    fn load_instruction_bytes(&self, source: &VarnodeData) -> std::result::Result<Vec<u8>, String> {
        let rva = source.address.offset.checked_sub(self.0.base).and_then(|v| u32::try_from(v).ok());
        Ok(rva.map(|r| self.0.bytes(r, source.size).to_vec()).unwrap_or_default())
    }
}

/// A decoder; one per thread.
pub struct Decoder<'a> {
    sleigh: GhidraSleigh,
    code: AddressSpace,
    image: &'a Image,
}

fn var(v: &VarnodeData) -> Result<Var> {
    let space = match v.address.address_space.space_type {
        AddressSpaceType::Constant => Space::Const,
        AddressSpaceType::Internal => Space::Uniq,
        AddressSpaceType::Processor if v.address.address_space.name == "register" => Space::Reg,
        AddressSpaceType::Processor if v.address.address_space.name == "ram" => Space::Ram,
        _ => return Err(format!("unknown space {}", v.address.address_space.name)),
    };
    Ok(Var { space, off: v.address.offset, size: v.size })
}

impl<'a> Decoder<'a> {
    pub fn new(image: &'a Image) -> Result<Decoder<'a>> {
        let sleigh = GhidraSleigh::builder().processor_spec(PSPEC).and_then(|b| b.build(SLA)).map_err(|e| format!("instruction decoder: {e:?}"))?;
        let code = sleigh.default_code_space();
        Ok(Decoder { sleigh, code, image })
    }

    pub fn decode(&self, rva: u32) -> Result<Insn> {
        let at = Address::new(self.code.clone(), self.image.base + rva as u64);
        let d = self.sleigh.disassemble_pcode(&Loader(self.image), at).map_err(|e| format!("instruction at 0x{rva:x}: {e:?}"))?;
        let ops = d
            .instructions
            .iter()
            .map(|i| Ok(Op { code: i.op_code, out: i.output.as_ref().map(var).transpose()?, inputs: i.inputs.iter().map(var).collect::<Result<_>>()? }))
            .collect::<Result<_>>()?;
        Ok(Insn { rva, len: d.origin.size as u32, ops })
    }
}

fn bits(size: usize) -> Result<usize> {
    match size {
        1 | 2 | 4 | 8 | 16 => Ok(size * 8),
        _ => Err(format!("operand of {size} bytes")),
    }
}

/// Temporaries of the function, packed, keeping the overlaps between accesses of different sizes.
fn layout(insns: &[Insn]) -> (HashMap<u64, u64>, u64) {
    let mut sizes: BTreeMap<u64, usize> = BTreeMap::new();
    for v in insns.iter().flat_map(|i| &i.ops).flat_map(|o| o.out.iter().chain(&o.inputs)) {
        if v.space == Space::Uniq {
            let s = sizes.entry(v.off).or_default();
            *s = v.size.max(*s);
        }
    }
    let mut slots = HashMap::with_capacity(sizes.len());
    let (mut prev, mut pos) = (None::<(u64, u64, u64)>, 0u64);
    for (&off, &size) in &sizes {
        let end = off + size as u64;
        let slot = match prev {
            Some((start, slot, prev_end)) if off < prev_end => {
                prev = Some((start, slot, prev_end.max(end)));
                slot + (off - start)
            }
            _ => {
                let slot = (pos + 15) & !15;
                prev = Some((off, slot, end));
                slot
            }
        };
        slots.insert(off, slot);
        pos = pos.max(slot + size as u64);
    }
    (slots, (pos + 15) & !15)
}

pub struct Lifter<'a> {
    pub decoder: Decoder<'a>,
    map: &'a Map,
    userops: HashMap<u32, &'a str>,
}

struct Body<'a> {
    /// Addresses of the function's instructions.
    here: HashSet<u32>,
    slots: HashMap<u64, u64>,
    func: &'a Func,
}

fn flag(v: &Var) -> bool {
    v.space == Space::Reg && v.size == 1 && (0x200..0x210).contains(&v.off)
}

fn lv(b: &Body, v: &Var) -> Result<String> {
    let n = bits(v.size)?;
    Ok(match v.space {
        _ if flag(v) => format!("FW(0x{:x})", v.off),
        Space::Reg => format!("R{n}(0x{:x})", v.off),
        Space::Uniq => format!("U{n}({})", b.slots[&v.off]),
        Space::Ram => format!("GW{n}(0x{:x}ULL)", v.off),
        Space::Const => return Err("write to a constant".into()),
    })
}

fn rd(b: &Body, v: &Var) -> Result<String> {
    let n = bits(v.size)?;
    Ok(match v.space {
        Space::Const => format!("((u{n})0x{:x}ULL)", v.off),
        _ if flag(v) => format!("FR(0x{:x})", v.off),
        Space::Ram => format!("GR{n}(0x{:x}ULL)", v.off),
        _ => lv(b, v)?,
    })
}

fn float(size: usize) -> Result<usize> {
    if size == 4 || size == 8 { Ok(size * 8) } else { Err(format!("floating-point value of {size} bytes")) }
}

/// RIP-relative operand of FF /2 (call) and FF /4 (jmp), as an RVA.
fn rip_slot(code: &[u8], rva: u32) -> Option<u32> {
    let mut i = 0;
    while matches!(code.get(i)?, 0x66 | 0x67 | 0xf2 | 0xf3 | 0x2e | 0x36 | 0x3e | 0x26 | 0xf0 | 0x64 | 0x65) {
        i += 1;
    }
    if code.get(i)? & 0xf0 == 0x40 {
        i += 1;
    }
    let (&op, &modrm) = (code.get(i)?, code.get(i + 1)?);
    let reg = modrm >> 3 & 7;
    if op != 0xff || !(reg == 2 || reg == 4) || modrm & 0xc7 != 5 {
        return None;
    }
    let disp = i32::from_le_bytes(code.get(i + 2..i + 6)?.try_into().ok()?);
    Some(rva.wrapping_add(code.len() as u32).wrapping_add(disp as u32))
}

/// `jmp [memory]`. The compiler's jump tables always end in a jump through a register.
fn through_memory(code: &[u8]) -> bool {
    let op = &code[usize::from(code.first().is_some_and(|b| b & 0xf0 == 0x40))..];
    matches!(op, [0xff, modrm, ..] if modrm >> 3 & 7 == 4 && modrm >> 6 != 3)
}

impl<'a> Lifter<'a> {
    pub fn new(image: &'a Image, map: &'a Map) -> Result<Lifter<'a>> {
        Ok(Lifter { decoder: Decoder::new(image)?, map, userops: map.userops.iter().map(|(i, n)| (*i, n.as_str())).collect() })
    }

    pub fn instructions(&self, f: &Func) -> Result<Vec<Insn>> {
        let mut insns = Vec::new();
        for &(start, count) in &f.runs {
            let mut at = start;
            for _ in 0..count {
                let i = self.decoder.decode(at)?;
                at += i.len;
                insns.push(i);
            }
        }
        Ok(insns)
    }

    /// The function as C. `called` receives every function it names.
    pub fn function(&self, f: &Func, called: &mut HashSet<u32>) -> Result<String> {
        self.text(f, called).map_err(|e| format!("function 0x{:x}: {e}", f.rva))
    }

    fn text(&self, f: &Func, called: &mut HashSet<u32>) -> Result<String> {
        let insns = self.instructions(f)?;
        let image = self.decoder.image;
        let base = image.base;
        let (slots, total) = layout(&insns);
        let b = Body { here: insns.iter().map(|i| i.rva).collect(), slots, func: f };
        if !b.here.contains(&f.rva) {
            return Err("its entry is not one of its instructions".into());
        }
        let mut c = String::with_capacity(insns.len() * 200);
        let w = &mut c;
        let _ = writeln!(w, "void f_{:x}(cpu_t *s) {{", f.rva);
        if f.switches.iter().any(|(site, _)| self.map.repaired.contains(site)) {
            w.push_str("  extern void fgo_boot_repaired_switch(cpu_t *, u64);\n");
        }
        if total > 0 {
            let _ = writeln!(w, "  uint8_t u[{total}];");
        }
        let _ = writeln!(w, "  LIFT_ENTER(0x{:x});", f.rva);
        if insns[0].rva != f.rva {
            let _ = writeln!(w, "  goto L_{:x};", base + f.rva as u64);
        }
        let mut epilogue = String::new();
        let _ = writeln!(epilogue, "  return;\n lift_eh: LIFT_EH_BEGIN(0x{:x})", f.rva);
        for &t in &f.resume {
            let t = base + t as u64;
            let _ = writeln!(epilogue, "  LIFT_EH_RESUME(0x{t:x}ULL, L_{t:x})");
        }
        let _ = writeln!(epilogue, "  LIFT_EH_END(0x{:x})", f.rva);
        for (k, i) in insns.iter().enumerate() {
            let code = image.bytes(i.rva, i.len as usize);
            let va = base + i.rva as u64;
            let relative = i.ops.iter().any(|o| matches!(o.code, OpCode::Branch | OpCode::BranchConditional) && o.inputs[0].space == Space::Const);
            let mut block = String::new();
            let t = &mut block;
            let _ = writeln!(t, " L_{va:x}: ;");
            let mut terminated = false;
            for (j, op) in i.ops.iter().enumerate() {
                if relative {
                    let _ = writeln!(t, " L_{va:x}_{j}: ;");
                }
                let line = self.op(&b, i, code, op, j, called).map_err(|e| format!("instruction 0x{:x}: {e}", i.rva))?;
                let _ = writeln!(t, "  {line}");
                terminated = matches!(op.code, OpCode::Branch | OpCode::Return | OpCode::BranchIndirect);
            }
            if relative {
                let _ = writeln!(t, " L_{va:x}_{}: ;", i.ops.len());
            }
            let next = i.rva + i.len;
            if !terminated && insns.get(k + 1).is_none_or(|n| n.rva != next) {
                if b.here.contains(&next) {
                    let _ = writeln!(t, "  goto L_{:x};", base + next as u64);
                } else if self.map.falls.contains(&i.rva) {
                    called.insert(next);
                    let _ = writeln!(t, "  DCALL(f_{next:x}, 0x{:x}); return;", i.rva);
                }
            }
            if k + 1 == insns.len() {
                t.push_str(&epilogue);
            }
            w.push_str(&crate::atomic::lower(block, i.rva, base, code)?);
        }
        w.push_str("}\n\n");
        Ok(c)
    }

    fn flow(&self, b: &Body, target: u64, called: &mut HashSet<u32>, call: bool, site: u32) -> Result<String> {
        let rva = target.checked_sub(self.decoder.image.base).and_then(|v| u32::try_from(v).ok()).ok_or("jump out of the program")?;
        if !call && b.here.contains(&rva) {
            return Ok(format!("goto L_{target:x};"));
        }
        called.insert(rva);
        Ok(if call { format!("DCALL(f_{rva:x}, 0x{site:x});") } else { format!("{{ DCALL(f_{rva:x}, 0x{site:x}); return; }}") })
    }

    fn op(&self, b: &Body, i: &Insn, code: &[u8], op: &Op, j: usize, called: &mut HashSet<u32>) -> Result<String> {
        let site = i.rva;
        let a = op.inputs.first();
        let input = |n: usize| op.inputs.get(n).ok_or_else(|| "missing operand".to_string());
        let within = |s: Option<u32>, r: (u32, u32)| s.filter(|s| (r.0..r.1).contains(s));
        match op.code {
            OpCode::Copy => return Ok(format!("{} = {};", lv(b, op.out.as_ref().ok_or("no result")?)?, rd(b, input(0)?)?)),
            OpCode::Load => {
                let o = op.out.as_ref().ok_or("no result")?;
                return Ok(format!("{} = LD{}({});", lv(b, o)?, bits(o.size)?, rd(b, input(1)?)?));
            }
            OpCode::Store => {
                let v = input(2)?;
                return Ok(format!("ST{}({}, {});", bits(v.size)?, rd(b, input(1)?)?, rd(b, v)?));
            }
            OpCode::Branch | OpCode::BranchConditional => {
                let a = input(0)?;
                let target = if a.space == Space::Const {
                    let shift = 64 - 8 * a.size.min(8) as u32;
                    let to = j as i64 + ((a.off << shift) as i64 >> shift);
                    if to < 0 || to > i.ops.len() as i64 {
                        return Err("relative jump out of the instruction".into());
                    }
                    format!("goto L_{:x}_{to};", self.decoder.image.base + site as u64)
                } else {
                    self.flow(b, a.off, called, false, site)?
                };
                return Ok(if op.code == OpCode::Branch { target } else { format!("if (LIFT_COND({})) {target}", rd(b, input(1)?)?) });
            }
            OpCode::BranchIndirect => {
                let slot = rip_slot(code, site);
                if let Some(s) = within(slot, self.map.imports) {
                    return Ok(format!("{{ IMPORT_CALL(s, 0x{s:x}); return; }}"));
                }
                if let Some(s) = within(slot, self.map.gl) {
                    return Ok(format!("{{ GL_CALL(s, 0x{s:x}); return; }}"));
                }
                let value = rd(b, input(0)?)?;
                if let Some((_, targets)) = b.func.switches.iter().find(|(at, _)| *at == site) {
                    if through_memory(code) {
                        return Err("a jump table for a jump through memory, which is a virtual call".into());
                    }
                    let mut t = if self.map.repaired.contains(&site) { format!("fgo_boot_repaired_switch(s, {value});") } else { format!("LIFT_SWITCH(0x{site:x});") };
                    let _ = write!(t, " switch ({value}) {{");
                    for r in targets {
                        let va = self.decoder.image.base + *r as u64;
                        let _ = write!(t, " case 0x{va:x}ULL: goto L_{va:x};");
                    }
                    let _ = write!(t, " default: UNRESOLVED_JUMP(s, {value}); return; }}");
                    return Ok(t);
                }
                return Ok(format!("{{ TAILCALL_IND(s, {value}, 0x{site:x}); return; }}"));
            }
            OpCode::Call => return self.flow(b, input(0)?.off, called, true, site),
            OpCode::CallIndirect => {
                let slot = rip_slot(code, site);
                if let Some(s) = within(slot, self.map.imports) {
                    return Ok(format!("IMPORT_CALL(s, 0x{s:x});"));
                }
                if let Some(s) = within(slot, self.map.gl) {
                    return Ok(format!("GL_CALL(s, 0x{s:x});"));
                }
                return Ok(format!("CALL_IND(s, {}, 0x{site:x});", rd(b, input(0)?)?));
            }
            OpCode::Return => return Ok("return;".into()),
            OpCode::Pseudo(PseudoOp::CallOther) => {
                let number = input(0)?.off as u32;
                let name = self.userops.get(&number).ok_or_else(|| format!("unknown processor operation {number}"))?;
                let (mut t, mut args, mut sizes) = ("{ ".to_string(), String::new(), String::new());
                for (k, v) in op.inputs.iter().enumerate().skip(1) {
                    let _ = write!(t, "u{} a{k} = {}; ", bits(v.size)?, rd(b, v)?);
                    let comma = if k > 1 { ", " } else { "" };
                    let _ = write!(args, "{comma}&a{k}");
                    let _ = write!(sizes, "{comma}{}", v.size);
                }
                if let Some(o) = &op.out {
                    let _ = write!(t, "u{} o = 0; ", bits(o.size)?);
                }
                let list = if args.is_empty() { "0".into() } else { format!("{args}, (const unsigned char[]){{{sizes}}}") };
                let result = op.out.as_ref().map_or("0, 0".into(), |o| format!("&o, {}", o.size));
                let _ = write!(t, "const void *av[] = {{{list}}}; callother(s, \"{name}\", {result}, {}, av); ", op.inputs.len() - 1);
                if let Some(o) = &op.out {
                    let _ = write!(t, "{} = o; ", lv(b, o)?);
                }
                t.push('}');
                return Ok(t);
            }
            _ => {}
        }
        let (o, a) = (op.out.as_ref().ok_or("operation without a result")?, a.ok_or("missing operand")?);
        let (n, an) = (bits(o.size)?, bits(a.size)?);
        let l = lv(b, o)?;
        let x = rd(b, a)?;
        let y = || rd(b, input(1)?);
        let yn = || bits(input(1)?.size);
        let plain = |sign: &str| -> Result<String> { Ok(format!("(u{n})({x} {sign} {})", y()?)) };
        let compare = |sign: &str| -> Result<String> { Ok(format!("(u8)({x} {sign} {})", y()?)) };
        let signed = |sign: &str| -> Result<String> { Ok(format!("(u8)((i{an}){x} {sign} (i{}){})", yn()?, y()?)) };
        let logic = |sign: &str| -> Result<String> { Ok(format!("(u8)(({x} != 0) {sign} ({} != 0))", y()?)) };
        let divide = |name: &str, s: bool| -> Result<String> {
            Ok(if s { format!("(u{n}){name}((i{an}){x}, (i{}){})", yn()?, y()?) } else { format!("(u{n}){name}({x}, {})", y()?) })
        };
        let overflow = |name: &str| -> Result<String> {
            Ok(format!("(u8)__builtin_{name}_overflow((i{an}){x}, (i{}){}, &(i{an}){{0}})", yn()?, y()?))
        };
        let fx = || -> Result<String> { Ok(format!("f{}({x})", float(a.size)?)) };
        let fy = || -> Result<String> { Ok(format!("f{}({})", float(a.size)?, y()?)) };
        let of = |e: String| -> Result<String> { Ok(format!("b{}({e})", float(o.size)?)) };
        let real = if o.size == 4 { "float" } else { "double" };
        use IntSign::{Signed, Unsigned};
        let value = match op.code {
            OpCode::Int(k) => match k {
                IntOp::Add => plain("+")?,
                IntOp::Subtract => plain("-")?,
                IntOp::Multiply => plain("*")?,
                IntOp::Divide(Unsigned) => divide("UDIV", false)?,
                IntOp::Remainder(Unsigned) => divide("UREM", false)?,
                IntOp::Divide(Signed) => divide("SDIV", true)?,
                IntOp::Remainder(Signed) => divide("SREM", true)?,
                IntOp::Bitwise(BoolOp::And) => plain("&")?,
                IntOp::Bitwise(BoolOp::Or) => plain("|")?,
                IntOp::Bitwise(BoolOp::Xor) => plain("^")?,
                IntOp::Bitwise(BoolOp::Negate) => format!("(u{n})(~{x})"),
                IntOp::Negate => format!("(u{n})(0 - {x})"),
                IntOp::ShiftLeft => format!("SHL(u{n}, {x}, {})", y()?),
                IntOp::ShiftRight(Unsigned) => format!("SHR(u{n}, {x}, {})", y()?),
                IntOp::ShiftRight(Signed) => format!("(u{n})SAR(i{an}, {x}, {})", y()?),
                IntOp::Equal => compare("==")?,
                IntOp::NotEqual => compare("!=")?,
                IntOp::LessThan(Unsigned) => compare("<")?,
                IntOp::LessThanOrEqual(Unsigned) => compare("<=")?,
                IntOp::LessThan(Signed) => signed("<")?,
                IntOp::LessThanOrEqual(Signed) => signed("<=")?,
                IntOp::Extension(Unsigned) => format!("(u{n}){x}"),
                IntOp::Extension(Signed) => format!("(u{n})(i{n})(i{an}){x}"),
                IntOp::Carry(Unsigned) => format!("(u8)((u{an})({x} + {}) < {x})", y()?),
                IntOp::Carry(Signed) => overflow("add")?,
                IntOp::Borrow => overflow("sub")?,
            },
            OpCode::Bool(BoolOp::And) => logic("&")?,
            OpCode::Bool(BoolOp::Or) => logic("|")?,
            OpCode::Bool(BoolOp::Xor) => logic("^")?,
            OpCode::Bool(BoolOp::Negate) => format!("(u8)({x} == 0)"),
            OpCode::Piece => format!("(u{n})(((u{n}){x} << {}) | (u{n}){})", 8 * input(1)?.size, y()?),
            OpCode::Subpiece => format!("(u{n})SHR(u{an}, {x}, {})", 8 * input(1)?.off),
            OpCode::Popcount => format!("(u{n})POPCNT({x}, {})", a.size),
            OpCode::LzCount => format!("(u{n})LZCNT({x}, {})", a.size),
            OpCode::Float(k) => match k {
                FloatOp::Add => of(format!("{} + {}", fx()?, fy()?))?,
                FloatOp::Subtract => of(format!("{} - {}", fx()?, fy()?))?,
                FloatOp::Multiply => of(format!("{} * {}", fx()?, fy()?))?,
                FloatOp::Divide => of(format!("{} / {}", fx()?, fy()?))?,
                FloatOp::Negate => of(format!("-{}", fx()?))?,
                FloatOp::AbsoluteValue => of(format!("FABS{an}({})", fx()?))?,
                FloatOp::SquareRoot => of(format!("FSQRT{an}({})", fx()?))?,
                FloatOp::Ceiling => of(format!("FCEIL{an}({})", fx()?))?,
                FloatOp::Floor => of(format!("FFLOOR{an}({})", fx()?))?,
                FloatOp::Round => of(format!("FROUND{an}({})", fx()?))?,
                FloatOp::IsNaN => format!("(u8)({0} != {0})", fx()?),
                FloatOp::Equal => format!("(u8)({} == {})", fx()?, fy()?),
                FloatOp::NotEqual => format!("(u8)({} != {})", fx()?, fy()?),
                FloatOp::LessThan => format!("(u8)({} < {})", fx()?, fy()?),
                FloatOp::LessThanOrEqual => format!("(u8)({} <= {})", fx()?, fy()?),
                FloatOp::IntToFloat => of(format!("({real})(i{an}){x}"))?,
                FloatOp::FloatToFloat => of(format!("({real}){}", fx()?))?,
                FloatOp::Truncate => format!("(u{n})FTRUNC{n}({})", fx()?),
            },
            other => return Err(format!("operation {other:?}")),
        };
        Ok(format!("{l} = {value};"))
    }
}

#[cfg(test)]
mod tests {
    use super::through_memory;
    #[test]
    fn a_virtual_call_at_the_end_is_not_a_jump_table() {
        for call in [&[0xff, 0x60, 0x20][..], &[0x48, 0xff, 0x60, 0x50], &[0xff, 0x20], &[0x41, 0xff, 0xa0, 0, 1, 0, 0]] {
            assert!(through_memory(call));
        }
        for table in [&[0xff, 0xe0][..], &[0x41, 0xff, 0xe2], &[0x48, 0xff, 0xe1]] {
            assert!(!through_memory(table));
        }
    }
}

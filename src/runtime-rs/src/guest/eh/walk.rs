//! From a frame of the game to the one that called it, with the image's own tables: `RtlVirtualUnwind`.
use super::image::{CHAINED, HAS_HANDLER, HAS_UNWINDER, Image, NONE, Unwind};
use super::machine::{Machine, Memory};
use std::cell::Cell;

/// Why a frame cannot be undone: what `geh_host::fatal` is told.
pub type Broken = (&'static std::ffi::CStr, u64);

/// The registers at some place of the game's code.
#[derive(Clone, Copy)]
pub struct Context {
    pub pc: u64,
    pub stack: u64,
    pub general: [u64; 16],
    pub vector: [u128; 16],
}
impl Context {
    pub fn now(m: Machine, pc: u64) -> Self {
        Self { pc, stack: m.stack(), general: std::array::from_fn(|i| m.general(i)), vector: std::array::from_fn(|i| m.vector(i)) }
    }
}
#[derive(Clone, Copy)]
pub struct Frame {
    /// In this frame, and in its caller once it has returned.
    pub here: Context,
    pub caller: Context,
    /// Where the function begins, and the record that holds the code (0: it has none, and no frame).
    pub function: u32,
    pub record: u32,
    /// Whether that record is a later part of the function.
    pub chained: bool,
    /// The frame's address, as its handlers get it.
    pub base: u64,
    pub flags: u8,
    pub handler: i32,
    pub data: u64,
}

/// Undoes the prolog. `ran` = how far the prolog had come; `None` = to its end. `count` = the codes undone.
fn undo(memory: Memory, unwind: &Unwind, ran: Option<u32>, c: &mut Context, base: u64, count: &Cell<u64>) -> Result<(), Broken> {
    let mut i = 0;
    while i < unwind.codes {
        let (offset, operation, info) = unwind.code(i);
        let (size, value) = match (operation, info) {
            (0 | 3, _) => (1, 0),
            (1, 0) | (4, _) => (2, unwind.short(i) * 8),
            (1 | 5 | 9, _) => (3, unwind.long(i)),
            (2, _) => (1, u64::from(info) * 8 + 8),
            (8, _) => (2, unwind.short(i) * 16),
            _ => return Err((c"unsupported unwind operation (epilog codes or machine frame)", operation.into())),
        };
        i += size;
        if ran.is_some_and(|ran| ran < offset) {
            continue;
        }
        count.update(|n| n + 1);
        let register = usize::from(info);
        match operation {
            0 => {
                c.general[register] = memory.get(c.stack);
                c.stack += 8;
            }
            1 | 2 => c.stack += value,
            3 => c.stack = c.general[unwind.register] - unwind.offset,
            4 | 5 => c.general[register] = memory.get(base + value),
            _ => c.vector[register] = memory.get(base + value),
        }
    }
    Ok(())
}
impl Frame {
    /// The frame of the code that `c` is in.
    pub fn at(image: &Image, c: &Context, count: &Cell<u64>) -> Result<Self, Broken> {
        let mut f = Self { here: *c, caller: *c, function: 0, record: 0, chained: false, base: c.stack, flags: 0, handler: NONE, data: 0 };
        if let Some(record) = image.record_of(c.pc) {
            let mut unwind = image.unwind(record);
            let offset = image.rva(c.pc) as u32 - record.begin;
            (f.function, f.record) = (record.begin, record.begin);
            if unwind.version != 1 {
                return Err((c"unsupported UNWIND_INFO version", unwind.version.into()));
            }
            let prolog_done = offset >= unwind.prolog;
            if unwind.register != 0 {
                let set = |i| matches!(unwind.code(i), (at, 3, _) if offset >= at);
                if prolog_done || (0..unwind.codes).any(set) {
                    f.base = c.general[unwind.register] - unwind.offset;
                }
            }
            undo(image.memory, &unwind, (!prolog_done).then_some(offset), &mut f.caller, f.base, count)?;
            while unwind.flags & CHAINED != 0 {
                let parent = image.parent(&unwind);
                (f.function, f.chained) = (parent.begin, true);
                unwind = image.unwind(parent);
                undo(image.memory, &unwind, None, &mut f.caller, f.base, count)?;
            }
            f.flags = unwind.flags & (HAS_HANDLER | HAS_UNWINDER);
            if f.flags != 0 {
                (f.handler, f.data) = image.handler(&unwind);
            }
        } else if image.rva(c.pc) >= 0x8000_0000 {
            return Err((c"frame walk reached an address outside the guest image", c.pc));
        }
        f.caller.pc = image.memory.get(f.caller.stack);
        f.caller.stack += 8;
        Ok(f)
    }
}

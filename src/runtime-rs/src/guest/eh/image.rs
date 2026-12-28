//! What the game's program file says about its functions: how to undo their frames, and their C++ `try` blocks and cleanups
//! (`.pdata`, `UNWIND_INFO`, the `FuncInfo` of `__CxxFrameHandler3`).
use super::machine::Memory;

/* enum geh_handler_kind */
pub const NONE: i32 = 0;
pub const CXX: i32 = 1;
pub const COOKIE: i32 = 2;
pub const COOKIE_CXX: i32 = 3;
pub const SYSTEM: i32 = 4;
/// `geh_host::handler_kind`: what a language handler of the image is.
pub type Classify = unsafe extern "C" fn(u32) -> i32;

pub const HAS_HANDLER: u8 = 1;
pub const HAS_UNWINDER: u8 = 2;
pub const CHAINED: u8 = 4;

pub struct Image {
    pub base: u64,
    pub memory: Memory,
    pub size: u64,
    classify: Classify,
    functions: u64,
    count: u32,
    /// Where the program keeps its stack cookie; 0 = it has none.
    cookie: u64,
}
/// One `UNWIND_INFO`.
#[derive(Clone, Copy)]
pub struct Unwind {
    at: u64,
    memory: Memory,
    pub version: u8,
    pub flags: u8,
    pub prolog: u32,
    pub codes: u32,
    /// The register that the frame is found with (0 = the stack pointer), and how far above the frame it points.
    pub register: usize,
    pub offset: u64,
}
impl Unwind {
    /// The offset in the prolog, the operation and its argument, of the code at `i`.
    pub fn code(&self, i: u32) -> (u32, u8, u8) {
        let [offset, code] = self.memory.get::<u16>(self.at + 4 + 2 * u64::from(i)).to_le_bytes();
        (offset.into(), code & 15, code >> 4)
    }
    /// The 16 or 32 bits that follow the code at `i`.
    pub fn short(&self, i: u32) -> u64 {
        self.memory.get::<u16>(self.at + 6 + 2 * u64::from(i)).into()
    }
    pub fn long(&self, i: u32) -> u64 {
        self.memory.get::<u32>(self.at + 6 + 2 * u64::from(i)).into()
    }
    /// What comes after the codes: the handler, or the record that this one continues.
    fn rest(&self) -> u64 {
        self.at + 4 + 2 * u64::from((self.codes + 1) & !1)
    }
}
/// `RUNTIME_FUNCTION`
#[derive(Clone, Copy)]
pub struct Record {
    pub begin: u32,
    pub unwind: u32,
}

/// `FuncInfo`
#[derive(Clone, Copy)]
pub struct Function {
    pub at: u64,
    pub states: i32,
    unwind_map: u64,
    pub tries: u32,
    try_map: u64,
    points: u32,
    point_map: u64,
    /// Where the frame keeps its state.
    pub slot: i32,
    pub allowed_types: u32,
    pub flags: i32,
}
/// `TryBlockMapEntry`: its states, those of its handlers, and the handlers.
#[derive(Clone, Copy)]
pub struct Try {
    pub low: i32,
    pub high: i32,
    pub catch_high: i32,
    pub handlers: u32,
    map: u64,
}
impl Try {
    /// Whether the state is one of the `catch` blocks'.
    pub fn catches_in(&self, state: i32) -> bool {
        state > self.high && state <= self.catch_high
    }
}
/// `HandlerType`
#[derive(Clone, Copy)]
pub struct Handler {
    pub adjectives: u32,
    pub kind: u32,
    /// Where the frame has the caught object; 0 = the handler does not want it.
    pub object: i32,
    pub code: u32,
    /// Where the handler's own frame has the address of its function's.
    pub frame: u32,
}

impl Image {
    /// # Safety
    /// The image's headers and its tables are in memory at `base`, and stay as they are; `classify` takes any handler of them.
    pub unsafe fn at(base: u64, classify: Classify) -> Self {
        // SAFETY: the caller's.
        let memory = unsafe { Memory::open() };
        let optional = base + u64::from(memory.get::<u32>(base + 0x3c)) + 24;
        let directory = |i: u64| -> (u32, u32) { (memory.get(optional + 112 + 8 * i), memory.get(optional + 116 + 8 * i)) };
        let (functions, bytes) = directory(3);
        let cookie = match directory(10).0 {
            0 => 0,
            configuration => memory.get(base + u64::from(configuration) + 0x58),
        };
        let size = memory.get::<u32>(optional + 56).into();
        Self { base, memory, size, classify, functions: base + u64::from(functions), count: bytes / 12, cookie }
    }
    pub fn rva(&self, at: u64) -> u64 {
        at.wrapping_sub(self.base)
    }
    pub fn word(&self, rva: u32) -> u32 {
        self.memory.get(self.base + u64::from(rva))
    }
    /// The first record of the image, in their order, that `after` does not refuse.
    fn record(&self, before: impl Fn(u64) -> bool) -> Option<u64> {
        let (mut low, mut high) = (0, self.count);
        while low < high {
            let middle = (low + high) / 2;
            if before(self.functions + 12 * u64::from(middle)) { low = middle + 1 } else { high = middle }
        }
        (low < self.count).then_some(self.functions + 12 * u64::from(low))
    }
    fn read_record(&self, at: u64) -> Record {
        Record { begin: self.memory.get(at), unwind: self.memory.get(at + 8) }
    }
    /// The record of the code at `pc`: `RtlLookupFunctionEntry`.
    pub fn record_of(&self, pc: u64) -> Option<Record> {
        let rva = self.rva(pc);
        let at = self.record(|r| u64::from(self.memory.get::<u32>(r + 4)) <= rva)?;
        Some(self.read_record(at)).filter(|r| u64::from(r.begin) <= rva)
    }
    /// The record that begins there.
    pub fn record_at(&self, begin: u32) -> Option<Record> {
        let at = self.record(|r| self.memory.get::<u32>(r) < begin)?;
        Some(self.read_record(at)).filter(|r| r.begin == begin)
    }
    pub fn unwind(&self, record: Record) -> Unwind {
        let at = self.base + u64::from(record.unwind);
        let [first, prolog, codes, frame] = self.memory.get::<u32>(at).to_le_bytes();
        let (register, offset) = (usize::from(frame & 15), u64::from(frame >> 4) * 16);
        Unwind { at, memory: self.memory, version: first & 7, flags: first >> 3, prolog: prolog.into(), codes: codes.into(), register, offset }
    }
    /// The record that this one continues, when it is `CHAINED`.
    pub fn parent(&self, unwind: &Unwind) -> Record {
        self.read_record(unwind.rest())
    }
    /// The kind of its handler, and where the handler's own data is.
    pub fn handler(&self, unwind: &Unwind) -> (i32, u64) {
        let at = unwind.rest();
        // SAFETY: the promise of `at`: a handler of the image.
        (unsafe { (self.classify)(self.memory.get(at)) }, at + 4)
    }
    /// Whether the cookie that a frame put on the stack is still the program's.
    pub fn cookie_intact(&self, frame: u64, data: u64) -> bool {
        let get = |i: u64| self.memory.get::<i32>(data + i);
        let place = get(0);
        let mut base = frame;
        if place & 4 != 0 {
            base = frame.wrapping_add_signed(get(4).into()) & i64::from(get(8)).wrapping_neg() as u64;
        }
        let place = base.wrapping_add_signed((place & !7).into());
        self.cookie != 0 && self.memory.get::<u64>(place) ^ base == self.memory.get::<u64>(self.cookie)
    }

    /// `None`: it is not one that we know.
    pub fn function(&self, at: u64) -> Option<Function> {
        let word = |i: u64| self.memory.get::<u32>(at + 4 * i);
        let map = |i: u64| self.base + u64::from(word(i));
        let magic = word(0);
        let known = (0x1993_0520..=0x1993_0522).contains(&magic);
        known.then(|| Function {
            at,
            states: word(1) as i32,
            unwind_map: map(2),
            tries: word(3),
            try_map: map(4),
            points: word(5),
            point_map: map(6),
            slot: word(7) as i32,
            allowed_types: if magic >= 0x1993_0521 { word(8) } else { 0 },
            flags: if magic >= 0x1993_0522 { word(9) as i32 } else { 0 },
        })
    }
    /// The state after `state`, and the cleanup between the two (0 = none).
    pub fn step(&self, f: &Function, state: i32) -> (i32, u32) {
        let at = f.unwind_map + 8 * state as u64;
        (self.memory.get(at), self.memory.get(at + 4))
    }
    /// The state that the code at `pc` runs in. A call's return address is always in the state of the call: the compiler puts a
    /// `nop` where it would not be.
    pub fn state_at(&self, f: &Function, pc: u64) -> i32 {
        let rva = self.rva(pc) as u32;
        let point = |i: u32| f.point_map + 8 * u64::from(i);
        match (0..f.points).find(|i| rva < self.memory.get(point(*i))).unwrap_or(f.points) {
            0 => -1,
            i => self.memory.get(point(i - 1) + 4),
        }
    }
    /// The state of a frame: the one that it wrote down, or that of the code.
    pub fn state_in(&self, f: &Function, slot: u64, pc: u64) -> i32 {
        match self.memory.get(slot) {
            -2 => self.state_at(f, pc),
            state => state,
        }
    }
    /// Where the function begins.
    pub fn beginning(&self, f: &Function) -> u32 {
        if f.points != 0 { self.memory.get(f.point_map) } else { 0 }
    }
    pub fn try_block(&self, f: &Function, i: u32) -> Try {
        let word = |n: u64| self.memory.get::<u32>(f.try_map + 20 * u64::from(i) + 4 * n);
        Try { low: word(0) as i32, high: word(1) as i32, catch_high: word(2) as i32, handlers: word(3), map: self.base + u64::from(word(4)) }
    }
    pub fn try_blocks(&self, f: &Function) -> impl DoubleEndedIterator<Item = Try> {
        (0..f.tries).map(|i| self.try_block(f, i))
    }
    pub fn catch_block(&self, t: &Try, i: u32) -> Handler {
        let word = |n: u64| self.memory.get::<u32>(t.map + 20 * u64::from(i) + 4 * n);
        Handler { adjectives: word(0), kind: word(1), object: word(2) as i32, code: word(3), frame: word(4) }
    }
}

//! The state of one of the game's threads as its translated code keeps it (`cpu_t`: `lift_rt.h`, `eh_instr.h`), and the
//! memory that its addresses lead to.
use std::{ffi::c_void, mem::offset_of, ptr::NonNull};

/* the general registers by their number in the processor's own coding */
pub const RAX: usize = 0;
pub const RCX: usize = 1;
pub const RDX: usize = 2;
pub const RBX: usize = 3;
pub const RSP: usize = 4;
pub const RBP: usize = 5;
pub const RSI: usize = 6;
pub const RDI: usize = 7;
pub const R8: usize = 8;
pub const R9: usize = 9;
/// Those that a function gives back as it found them.
pub const KEPT: [usize; 8] = [RBX, RBP, RSI, RDI, 12, 13, 14, 15];
/// The same among the vector registers.
pub const KEPT_VECTORS: std::ops::Range<usize> = 6..16;

/* where they are in the register file */
const fn general(i: usize) -> usize {
    if i < 8 { 8 * i } else { 0x40 + 8 * i }
}
const fn vector(i: usize) -> usize {
    0x1200 + 0x40 * i
}
const RIP: usize = 0x288;
const MXCSR: usize = 0x1094;

/// `struct lift_eh_cpu`
#[repr(C)]
struct Exception {
    pending: i32,
    target_function: u32,
    target_stack: u64,
    resume: u64,
    thread: *mut c_void,
    user: *mut c_void,
    lean_enters: u64,
}
/// `cpu_t`
#[repr(C)]
pub struct Cpu {
    registers: [u8; 0x2000],
    exception: Exception,
}

mod sealed {
    pub trait Number: Copy {}
    impl Number for u8 {}
    impl Number for u16 {}
    impl Number for u32 {}
    impl Number for i32 {}
    impl Number for u64 {}
    impl Number for u128 {}
}
use sealed::Number;

/// The game's memory: its addresses are the program's own.
#[derive(Clone, Copy)]
pub struct Memory(());
impl Memory {
    /// # Safety
    /// The addresses given to the result come from the game's image, its registers or its stack, and lead to memory that the
    /// game itself uses there: nothing of ours, and nothing that another thread changes meanwhile.
    pub const unsafe fn open() -> Self {
        Self(())
    }
    pub fn get<T: Number>(self, at: u64) -> T {
        // SAFETY: the promise of `open`; any bytes are a number.
        unsafe { (at as *const T).read_unaligned() }
    }
    pub fn set<T: Number>(self, at: u64, value: T) {
        // SAFETY: the promise of `open`.
        unsafe { (at as *mut T).write_unaligned(value) }
    }
    pub fn copy(self, to: u64, from: u64, bytes: usize) {
        // SAFETY: the promise of `open`; the two may overlap.
        unsafe { std::ptr::copy(from as *const u8, to as *mut u8, bytes) }
    }
    /// The bytes of a text, without the 0 at its end.
    pub fn text(self, at: u64) -> impl Iterator<Item = u8> {
        (at..).map(move |a| self.get::<u8>(a)).take_while(|c| *c != 0)
    }
}

/// A copy of the registers.
pub struct Registers([u8; 0x2000]);

/// The registers of a thread, and its memory. Never a reference to them: the game's code, called from here, changes both.
#[derive(Clone, Copy)]
pub struct Machine {
    cpu: NonNull<Cpu>,
    pub memory: Memory,
}
impl Machine {
    /// # Safety
    /// `cpu` is the state of the calling thread for as long as the result is used; see also `Memory::open`.
    pub unsafe fn new(cpu: *mut Cpu) -> Self {
        // SAFETY: the caller's.
        unsafe { Self { cpu: NonNull::new_unchecked(cpu), memory: Memory::open() } }
    }
    pub fn cpu(self) -> *mut Cpu {
        self.cpu.as_ptr()
    }
    fn get<T: Number>(self, offset: usize) -> T {
        // SAFETY: a register's place (the constants above) in the state that `new` was promised.
        unsafe { self.cpu.byte_add(offset).cast::<T>().read_unaligned() }
    }
    fn set<T: Number>(self, offset: usize, value: T) {
        // SAFETY: the same.
        unsafe { self.cpu.byte_add(offset).cast::<T>().write_unaligned(value) }
    }
    pub fn general(self, i: usize) -> u64 {
        self.get(general(i & 15))
    }
    pub fn set_general(self, i: usize, value: u64) {
        self.set(general(i & 15), value)
    }
    pub fn vector(self, i: usize) -> u128 {
        self.get(vector(i & 15))
    }
    pub fn set_vector(self, i: usize, value: u128) {
        self.set(vector(i & 15), value)
    }
    pub fn stack(self) -> u64 {
        self.general(RSP)
    }
    pub fn set_stack(self, at: u64) {
        self.set_general(RSP, at)
    }
    pub fn set_program_counter(self, at: u64) {
        self.set(RIP, at)
    }
    pub fn program_counter(self) -> u64 {
        self.get(RIP)
    }
    /// All of them, as they are now.
    pub fn registers(self) -> Box<Registers> {
        // SAFETY: see `get`; any bytes are registers.
        Box::new(Registers(unsafe { self.cpu.cast().read() }))
    }
    pub fn set_registers(self, registers: &Registers) {
        // SAFETY: the same.
        unsafe { self.cpu.cast().write(registers.0) }
    }
    pub fn float_control(self) -> u32 {
        self.get(MXCSR)
    }
    pub fn set_float_control(self, value: u32) {
        self.set(MXCSR, value)
    }
    /// Whether the translated functions are returning one after the other, to the one that goes on.
    pub fn leaving(self) -> bool {
        self.get::<i32>(offset_of!(Cpu, exception.pending)) != 0
    }
    pub fn set_leaving(self, leaving: bool) {
        self.set(offset_of!(Cpu, exception.pending), i32::from(leaving))
    }
    /// From here every translated function returns, down to the call of `function` that was entered with `stack`: it goes on
    /// at `resume`. All 0: none of them does.
    pub fn leave_to(self, function: u32, stack: u64, resume: u64) {
        self.set(offset_of!(Cpu, exception.target_stack), stack);
        self.set(offset_of!(Cpu, exception.target_function), function);
        self.set(offset_of!(Cpu, exception.resume), resume);
        self.set_leaving(true);
    }
    pub fn thread(self) -> *mut c_void {
        // SAFETY: see `get`.
        unsafe { (*self.cpu.as_ptr()).exception.thread }
    }
    pub fn set_thread(self, thread: *mut c_void) {
        // SAFETY: see `get`.
        unsafe { (*self.cpu.as_ptr()).exception.thread = thread }
    }
}

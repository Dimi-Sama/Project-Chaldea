//! The device's memory (`vk_memory.cpp` is the C++ version): blocks of the driver, given out in parts. A driver allows few
//! allocations, so what is small shares a block of its pool and memory type; what is large has one of its own.
use super::funcs::Funcs;
use ash::vk;
use std::{collections::BTreeMap, ffi::c_void, ptr};

/// Of a shared block.
const BLOCK: u64 = 128 << 20;
/// What is larger has its own block.
const LARGE: u64 = 32 << 20;

/// What the driver is asked with.
#[derive(Clone, Copy)]
pub struct Driver<'a> {
    pub funcs: &'a Funcs,
    pub device: vk::Device,
}
/// Buffers and images do not share blocks (`MemPool`).
#[derive(Clone, Copy, PartialEq)]
pub enum Pool {
    Buffers,
    Images,
}
struct Block {
    memory: vk::DeviceMemory,
    bytes: u64,
    kind: u32,
    pool: Pool,
    mapped: *mut c_void,
    /// For one allocation, given back to the driver with it.
    own: bool,
    /// Its buffers can have an address in shaders: only memory allocated for that may be bound to them.
    address: bool,
    /// The free parts: where each begins, and its bytes. Two never touch.
    free: BTreeMap<u64, u64>,
    used: u64,
}
impl Block {
    /// The first free part where this fits.
    fn take(&mut self, bytes: u64, align: u64) -> Option<u64> {
        let (start, at, end) = self.free.iter().find_map(|(&start, &free)| {
            let (at, end) = (start.next_multiple_of(align), start + free);
            (at + bytes <= end).then_some((start, at, end))
        })?;
        self.free.remove(&start);
        if at > start {
            self.free.insert(start, at - start);
        }
        if at + bytes < end {
            self.free.insert(at + bytes, end - (at + bytes));
        }
        self.used += bytes;
        Some(at)
    }
    fn give_back(&mut self, mut at: u64, mut bytes: u64) {
        self.used -= bytes;
        if let Some(after) = self.free.remove(&(at + bytes)) {
            bytes += after;
        }
        if let Some((&before, &free)) = self.free.range(..at).next_back()
            && before + free == at
        {
            at = before;
            bytes += free;
        }
        self.free.insert(at, bytes);
    }
}

/// A part of a block. The numbers say which.
pub struct Part {
    /// Never 0.
    pub block: u64,
    pub memory: vk::DeviceMemory,
    pub offset: u64,
    pub bytes: u64,
    /// Null when the CPU does not see it.
    pub mapped: *mut c_void,
}
/// What is asked for.
#[derive(Clone, Copy)]
pub struct Need {
    pub pool: Pool,
    pub bytes: u64,
    /// At least 1.
    pub align: u64,
    pub kind: u32,
    /// The CPU sees memory of this type.
    pub host: bool,
    pub address: bool,
}
/// Bytes of the driver's memory now, allocations so far, and the most bytes at once.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Totals {
    bytes: u64,
    allocations: u64,
    most: u64,
}
#[derive(Default)]
pub struct Memory {
    /// By number: the oldest first.
    blocks: BTreeMap<u64, Block>,
    last: u64,
    pub totals: Totals,
}
impl Memory {
    pub fn allocate(&mut self, driver: Driver, need: Need) -> Option<Part> {
        if need.bytes > LARGE {
            let number = self.block(driver, need, need.bytes, true)?;
            let block = self.blocks.get_mut(&number)?;
            block.used = need.bytes;
            return Some(part(number, block, 0, need.bytes));
        }
        let fits = |b: &Block| !b.own && b.pool == need.pool && b.kind == need.kind && (b.address || !need.address);
        for (&number, block) in self.blocks.iter_mut().filter(|(_, b)| fits(b)) {
            if let Some(at) = block.take(need.bytes, need.align) {
                return Some(part(number, block, at, need.bytes));
            }
        }
        let number = self.block(driver, need, BLOCK, false)?;
        let block = self.blocks.get_mut(&number)?;
        let at = block.take(need.bytes, need.align)?;
        Some(part(number, block, at, need.bytes))
    }
    /// A new block of the driver; its number.
    fn block(&mut self, driver: Driver, need: Need, bytes: u64, own: bool) -> Option<u64> {
        let mut flags = vk::MemoryAllocateFlagsInfo::default().flags(vk::MemoryAllocateFlags::DEVICE_ADDRESS);
        let mut info = vk::MemoryAllocateInfo::default().allocation_size(bytes).memory_type_index(need.kind);
        if need.address {
            info = info.push_next(&mut flags);
        }
        let (mut memory, mut mapped) = (vk::DeviceMemory::null(), ptr::null_mut());
        // SAFETY: a live device and a memory type of it; the structures are here.
        if unsafe { driver.funcs.AllocateMemory?(driver.device, &info, ptr::null(), &mut memory) } != vk::Result::SUCCESS {
            return None;
        }
        if need.host {
            let map = driver.funcs.MapMemory?;
            // SAFETY: the memory just made, of a type the CPU sees, mapped once.
            let result = unsafe { map(driver.device, memory, 0, vk::WHOLE_SIZE, vk::MemoryMapFlags::empty(), &mut mapped) };
            if result != vk::Result::SUCCESS {
                // SAFETY: nothing uses it.
                unsafe { driver.funcs.FreeMemory?(driver.device, memory, ptr::null()) }
                return None;
            }
        }
        self.totals.bytes += bytes;
        self.totals.allocations += 1;
        self.totals.most = self.totals.most.max(self.totals.bytes);
        self.last += 1;
        let free = if own { BTreeMap::new() } else { BTreeMap::from([(0, bytes)]) };
        self.blocks.insert(self.last, Block { memory, bytes, kind: need.kind, pool: need.pool, mapped, own, address: need.address, free, used: 0 });
        Some(self.last)
    }
    /// The GPU is done with it. A part is given back once.
    pub fn free(&mut self, driver: Driver, block: u64, offset: u64, bytes: u64) {
        let Some(b) = self.blocks.get_mut(&block) else { return };
        if !b.own {
            return b.give_back(offset, bytes);
        }
        self.totals.bytes -= b.bytes;
        if let Some(b) = self.blocks.remove(&block) {
            release(driver, &b);
        }
    }
    pub fn has_address(&self, block: u64) -> bool {
        self.blocks.get(&block).is_some_and(|b| b.address)
    }
    /// Gives every block back to the driver; the bytes that were still in use.
    pub fn release(&mut self, driver: Driver) -> u64 {
        for pool in [Pool::Buffers, Pool::Images] {
            self.blocks.values().filter(|b| b.pool == pool).for_each(|b| release(driver, b));
        }
        std::mem::take(&mut self.blocks).values().map(|b| b.used).sum()
    }
}
fn part(number: u64, block: &Block, offset: u64, bytes: u64) -> Part {
    let mapped = if block.mapped.is_null() { block.mapped } else { block.mapped.wrapping_byte_add(offset as usize) };
    Part { block: number, memory: block.memory, offset, bytes, mapped }
}
fn release(driver: Driver, block: &Block) {
    // SAFETY: a block of this device, which nothing uses any more, for the last time.
    unsafe {
        if let Some(unmap) = driver.funcs.UnmapMemory.filter(|_| !block.mapped.is_null()) {
            unmap(driver.device, block.memory);
        }
        if let Some(free) = driver.funcs.FreeMemory {
            free(driver.device, block.memory, ptr::null());
        }
    }
}

/// The first of these types (`bits`) with all of `preferred`, else the first with all of `required`.
pub fn kind(memory: &vk::PhysicalDeviceMemoryProperties, bits: u32, required: vk::MemoryPropertyFlags, preferred: vk::MemoryPropertyFlags) -> Option<u32> {
    let with = |wanted: vk::MemoryPropertyFlags| {
        (0..memory.memory_type_count.min(32)).find(|&i| bits & 1 << i != 0 && memory.memory_types[i as usize].property_flags.contains(wanted))
    };
    with(required | preferred).or_else(|| with(required))
}

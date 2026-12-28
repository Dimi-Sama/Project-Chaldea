//! The game's buffers (`vk_buffers.cpp` is the C++ version).
//!
//! Its writes happen in the order of its commands. A buffer nothing can reach yet is written in place when the CPU sees it;
//! otherwise the bytes wait in the upload ring and a command copies them.
use super::gpu::{Allocation, Failed, Gpu};
use crate::Status;
use ash::vk::{self, AccessFlags2 as Access, PipelineStageFlags2 as Stage};
use std::ptr;
use std::sync::atomic::{AtomicU64, Ordering};

/// `Buffer` of `vk_internal.h`.
#[repr(C)]
pub struct GuestBuffer {
    pub handle: vk::Buffer,
    memory: Allocation,
    pub bytes: u64,
    /// The shaders' address; 0 until it is asked for.
    address: u64,
    host_visible: bool,
    /// No command and no shader can refer to it yet: that takes its address or a binding, which end this.
    fresh: bool,
    /// Which buffer it is: never given twice, unlike its place, its name or its handle.
    pub serial: u64,
}
const _: () = assert!(size_of::<GuestBuffer>() == 80);
static MADE: AtomicU64 = AtomicU64::new(0);
type Done<T = ()> = Result<T, Status>;
impl From<Failed> for Status {
    fn from(_: Failed) -> Self {
        Self::DriverError
    }
}

/// Where the game's commands use a buffer, and how they read it.
const USED: Stage = Stage::from_raw(Stage::ALL_GRAPHICS.as_raw() | Stage::COMPUTE_SHADER.as_raw() | Stage::ALL_TRANSFER.as_raw());
const READ: Access = Access::from_raw(
    Access::SHADER_READ.as_raw()
        | Access::UNIFORM_READ.as_raw()
        | Access::VERTEX_ATTRIBUTE_READ.as_raw()
        | Access::INDEX_READ.as_raw()
        | Access::TRANSFER_READ.as_raw(),
);

impl GuestBuffer {
    /// `preferred` is the best memory of those the CPU sees; none when only the GPU uses the buffer.
    pub fn new(gpu: &Gpu, bytes: u64, preferred: Option<vk::MemoryPropertyFlags>) -> Done<Self> {
        use vk::{BufferUsageFlags as Usage, MemoryPropertyFlags as Memory};
        let usage = Usage::TRANSFER_SRC
            | Usage::TRANSFER_DST
            | Usage::VERTEX_BUFFER
            | Usage::INDEX_BUFFER
            | Usage::UNIFORM_BUFFER
            | Usage::STORAGE_BUFFER
            | Usage::INDIRECT_BUFFER
            | Usage::UNIFORM_TEXEL_BUFFER
            | Usage::STORAGE_TEXEL_BUFFER
            | Usage::SHADER_DEVICE_ADDRESS;
        let handle = gpu.bare_buffer(bytes, usage)?;
        let (required, preferred) = match preferred {
            Some(preferred) => (Memory::HOST_VISIBLE | Memory::HOST_COHERENT, preferred),
            None => (Memory::DEVICE_LOCAL, Memory::DEVICE_LOCAL),
        };
        let memory = gpu.back_buffer(handle, required, preferred, true).map_err(|Failed| {
            let kind = if required.contains(Memory::HOST_VISIBLE) { "host visible" } else { "device local" };
            gpu.log(2, &format!("Vulkan: no memory for a {bytes}-byte guest buffer ({kind})"));
            Status::Unavailable
        })?;
        let serial = MADE.fetch_add(1, Ordering::Relaxed) + 1;
        Ok(Self { handle, memory, bytes, address: 0, host_visible: !memory.at(0).is_null(), fresh: true, serial })
    }
    /// Where the CPU sees it, if it does.
    pub fn seen_by_cpu(&self, offset: u64) -> Option<*const u8> {
        self.host_visible.then(|| self.memory.at(offset).cast_const().cast())
    }
    pub fn holds(&self, offset: u64, bytes: u64) -> bool {
        offset <= self.bytes && bytes <= self.bytes - offset
    }
    /// # Safety
    /// `from` has these bytes, which the buffer holds.
    pub unsafe fn write(&mut self, gpu: &Gpu, offset: u64, from: *const u8, bytes: u64) -> Done {
        if bytes == 0 {
            return Ok(());
        }
        if self.fresh && self.host_visible {
            // SAFETY: the caller's; the GPU does not know the buffer yet.
            unsafe { ptr::copy_nonoverlapping(from, self.memory.at(offset).cast(), bytes as usize) }
            return Ok(());
        }
        let staged = gpu.staging(bytes, 16).map_err(|Failed| Status::Unavailable)?;
        // SAFETY: the caller's; the ring's place is this call's.
        unsafe { ptr::copy_nonoverlapping(from, staged.mapped.cast(), bytes as usize) }
        let cmd = gpu.cmd()?;
        gpu.end_rendering();
        if !self.fresh {
            gpu.barrier((USED, READ), (Stage::COPY, Access::TRANSFER_WRITE));
        }
        self.fresh = false;
        gpu.copy_buffer(cmd, (staged.buffer, staged.offset), (self.handle, offset), bytes);
        gpu.barrier((Stage::COPY, Access::TRANSFER_WRITE), (USED, READ));
        Ok(())
    }
    /// The bytes as they are after every command so far; waits for the GPU.
    ///
    /// # Safety
    /// `to` has room for these bytes, which the buffer holds.
    pub unsafe fn read(&self, gpu: &Gpu, offset: u64, to: *mut u8, bytes: u64) -> Done {
        let from = if self.host_visible {
            self.memory.at(offset)
        } else {
            let staged = gpu.staging(bytes, 16).map_err(|Failed| Status::Unavailable)?;
            let cmd = gpu.cmd()?;
            gpu.barrier((Stage::ALL_COMMANDS, Access::MEMORY_WRITE), (Stage::COPY, Access::TRANSFER_READ));
            gpu.copy_buffer(cmd, (self.handle, offset), (staged.buffer, staged.offset), bytes);
            staged.mapped
        };
        gpu.finish()?;
        // SAFETY: the caller's; the GPU is done.
        unsafe { ptr::copy_nonoverlapping(from.cast(), to, bytes as usize) }
        Ok(())
    }
    /// For the shaders, which can reach the buffer from here on.
    pub fn address(&mut self, gpu: &Gpu) -> Done<u64> {
        if self.address == 0 {
            self.address = gpu.address(self.handle);
        }
        self.fresh = false;
        if self.address == 0 { Err(Status::DriverError) } else { Ok(self.address) }
    }
    /// The CPU's address of this byte, for a dump. None: it sees nothing of it.
    pub fn seen(&self, offset: u64) -> Option<*const u8> {
        self.host_visible.then(|| self.memory.at(offset).cast_const().cast())
    }
    /// For a command of the GPU's: from here on it may read it at any time.
    pub fn reached(&mut self) -> vk::Buffer {
        self.fresh = false;
        self.handle
    }
}
/// From one buffer to another, or to elsewhere in the same one.
///
/// # Safety
/// Two live buffers, which hold these bytes.
pub unsafe fn copy(gpu: &Gpu, from: (*mut GuestBuffer, u64), to: (*mut GuestBuffer, u64), bytes: u64) -> Done {
    if bytes == 0 {
        return Ok(());
    }
    // SAFETY: the caller's; one after the other, since they may be the same.
    let (source, target) = unsafe { ((*from.0).reached(), (*to.0).reached()) };
    let cmd = gpu.cmd()?;
    gpu.barrier((USED, READ | Access::TRANSFER_WRITE), (Stage::COPY, Access::TRANSFER_READ | Access::TRANSFER_WRITE));
    gpu.copy_buffer(cmd, (source, from.1), (target, to.1), bytes);
    gpu.barrier((Stage::COPY, Access::TRANSFER_WRITE), (USED, READ));
    Ok(())
}

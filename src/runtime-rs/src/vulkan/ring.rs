//! Room for what the CPU sends to the GPU: staging copies and the uniforms of each draw (`vk_ring.cpp` is the C++ version).
//!
//! A ring of large mapped buffers, filled one after the other. A chunk is used again once the GPU has completed the last
//! work that reads it (`serial`), never before; the ring grows up to `MOST` chunks before it waits for the GPU.
//!
//! The C++ renderer reads the chunks too: a uniform block that did not change stays where it is, and extends the life of
//! its chunk (`upload_default_blocks`). `cycle` tells it that a chunk was used again, `retiring` that it should move.
use super::gpu::{Allocation, Buffer, Gpu, Made};
use ash::vk;
use std::ffi::c_void;

pub const MOST: usize = 64;
const CHUNK: u64 = 32 << 20;
/// Chunks at the start.
const FIRST: usize = 4;

/// `RingChunk` of `vk_internal.h`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Chunk {
    handle: vk::Buffer,
    memory: Allocation,
    bytes: u64,
    used: u64,
    /// The last work that reads it.
    serial: u64,
    cycle: u64,
    /// Full: what is kept in it goes elsewhere at its next use.
    retiring: u32,
    zero: u32,
}
impl Chunk {
    fn new(b: Buffer) -> Self {
        Self { handle: b.handle, memory: b.memory, bytes: b.bytes, used: 0, serial: 0, cycle: 1, retiring: 0, zero: 0 }
    }
    fn again(&mut self) {
        self.used = 0;
        self.cycle += 1;
        self.retiring = 0;
    }
}
/// `Ring` of `vk_internal.h`.
#[repr(C)]
pub struct Ring {
    chunks: [Chunk; MOST],
    count: u32,
    current: u32,
    /// Changes when the current chunk does.
    epoch: u64,
}
const _: () = assert!(size_of::<Chunk>() == 88 && size_of::<Ring>() == MOST * 88 + 16);
/// Where to write, and where the GPU reads it.
#[repr(C)]
pub struct Place {
    pub buffer: vk::Buffer,
    pub offset: u64,
    pub mapped: *mut c_void,
}
/// What the ring asks of the device.
pub struct Host<'a> {
    pub gpu: Gpu<'a>,
    /// The last serial submitted.
    pub submitted: u64,
    /// The memory it would like best.
    pub preferred: vk::MemoryPropertyFlags,
}
impl Host<'_> {
    fn chunk(&self, bytes: u64) -> Made<Buffer> {
        use vk::BufferUsageFlags as Usage;
        let usage = Usage::TRANSFER_SRC
            | Usage::TRANSFER_DST
            | Usage::UNIFORM_BUFFER
            | Usage::STORAGE_BUFFER
            | Usage::INDEX_BUFFER
            | Usage::VERTEX_BUFFER
            | Usage::INDIRECT_BUFFER;
        self.gpu.buffer(bytes, usage, vk::MemoryPropertyFlags::HOST_VISIBLE | vk::MemoryPropertyFlags::HOST_COHERENT, self.preferred, false)
    }
}
impl Ring {
    fn all(&mut self) -> &mut [Chunk] {
        let count = (self.count as usize).min(MOST);
        &mut self.chunks[..count]
    }
    pub fn start(&mut self, host: &Host) -> Made<()> {
        while (self.count as usize) < FIRST {
            self.chunks[self.count as usize] = Chunk::new(host.chunk(CHUNK)?);
            self.count += 1;
        }
        Ok(())
    }
    /// The GPU is done with all of it.
    pub fn release(&mut self, gpu: &Gpu) {
        for c in self.all() {
            gpu.free_buffer(&mut Buffer { handle: c.handle, memory: c.memory, bytes: c.bytes });
        }
        self.count = 0;
    }
    /// The current chunk is read by this work.
    /// The chunk that `take` last gave room in, and how often it was used again.
    pub fn current(&self) -> (u32, u64) {
        (self.current, self.chunks[self.current as usize].cycle)
    }
    /// What was put in this chunk (`current`) is still there, and stays until this serial completes.
    pub fn keep(&mut self, (chunk, handle, cycle): (u32, vk::Buffer, u64), serial: u64) -> bool {
        let Some(c) = self.all().get_mut(chunk as usize) else { return false };
        let there = handle != vk::Buffer::null() && c.handle == handle && c.cycle == cycle && c.retiring == 0;
        if there {
            c.serial = c.serial.max(serial);
        }
        there
    }
    pub fn read_by(&mut self, serial: u64) {
        let current = self.current as usize;
        if let Some(c) = self.all().get_mut(current) {
            c.serial = serial;
        }
    }
    /// Room in the current chunk, for work that `serial` completes. `align` is at least 1.
    pub fn take(&mut self, bytes: u64, align: u64, serial: u64) -> Option<Place> {
        let current = self.current as usize;
        let c = self.all().get_mut(current)?;
        let at = c.used.next_multiple_of(align);
        if at + bytes > c.bytes {
            return None;
        }
        c.used = at + bytes;
        c.serial = serial;
        Some(Place { buffer: c.handle, offset: at, mapped: c.memory.at(at) })
    }
    /// Room anywhere, when `take` found none.
    pub fn allocate(&mut self, host: &Host, bytes: u64, align: u64) -> Option<Place> {
        if bytes > CHUNK {
            let mut own = host.chunk(bytes).ok()?;
            let place = Place { buffer: own.handle, offset: 0, mapped: own.memory.at(0) };
            host.gpu.retire_buffer(&mut own);
            return Some(place);
        }
        for tries in 0.. {
            if let Some(place) = self.take(bytes, align, host.gpu.recording_serial()) {
                return Some(place);
            }
            let current = self.current as usize;
            self.all().get_mut(current)?.retiring = 1;
            host.gpu.poll();
            self.epoch += 1;
            if let Some(next) = self.reusable(host.gpu.completed()) {
                self.turn_to(next);
            } else if self.count as usize >= MOST {
                /* What this thread is still recording is never waited for: no GPU can complete it, and submitting it here
                would take the command buffer from under the caller. One recording larger than the ring fails. */
                let Some(oldest) = self.oldest(host.submitted) else {
                    host.gpu.log(2, "Vulkan upload ring exhausted by unsubmitted work (64 chunks)");
                    return None;
                };
                let serial = self.chunks[oldest].serial;
                if host.gpu.wait(serial).is_err() || serial > host.gpu.completed() {
                    return None;
                }
                self.turn_to(oldest);
            } else {
                let made = Chunk::new(host.chunk(CHUNK).ok()?);
                let (next, count) = (self.next(), self.count as usize);
                self.chunks.copy_within(next..count, next + 1);
                self.chunks[next] = made;
                self.count += 1;
                self.current = next as u32;
                if tries > 4 {
                    return None;
                }
            }
        }
        None
    }
    fn next(&self) -> usize {
        (self.current as usize + 1) % (self.count as usize).max(1)
    }
    fn turn_to(&mut self, chunk: usize) {
        self.current = chunk as u32;
        self.chunks[chunk].again();
    }
    /// The others, from the next one on.
    fn others(&self) -> impl Iterator<Item = (usize, &Chunk)> {
        let (count, next) = ((self.count as usize).min(MOST), self.next());
        (0..count).map(move |n| (next + n) % count).filter(|&i| i != self.current as usize).map(|i| (i, &self.chunks[i]))
    }
    /// One the GPU is done with: one that still waits does not make the others busy.
    fn reusable(&self, completed: u64) -> Option<usize> {
        self.others().find(|(_, c)| c.serial <= completed).map(|(i, _)| i)
    }
    /// The one that was submitted first; None if none was.
    fn oldest(&self, submitted: u64) -> Option<usize> {
        self.others().filter(|(_, c)| c.serial <= submitted).min_by_key(|(_, c)| c.serial).map(|(i, _)| i)
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    use ash::vk::Handle;
    #[test]
    fn what_is_kept_extends_the_life_of_its_chunk() {
        let chunk = |n: u64| Chunk { serial: 5, cycle: 3, ..Chunk::new(Buffer { handle: vk::Buffer::from_raw(n), ..Buffer::default() }) };
        let mut ring = Ring { chunks: [chunk(0); MOST], count: 2, current: 1, epoch: 0 };
        (ring.chunks[0], ring.chunks[1]) = (chunk(7), chunk(8));
        assert_eq!(ring.current(), (1, 3));
        let seven = (0, vk::Buffer::from_raw(7), 3);
        assert!(ring.keep(seven, 9) && ring.chunks[0].serial == 9);
        assert!(ring.keep(seven, 6) && ring.chunks[0].serial == 9, "never shorter");
        assert!(!ring.keep((1, vk::Buffer::from_raw(7), 3), 20) && ring.chunks[1].serial == 5, "another chunk is there now");
        assert!(!ring.keep((2, vk::Buffer::null(), 3), 20), "nothing was put there yet");
        ring.chunks[0].retiring = 1;
        assert!(!ring.keep(seven, 20), "a full chunk is left");
        ring.chunks[0].again();
        assert!(!ring.keep(seven, 20), "its bytes are others now");
    }
}

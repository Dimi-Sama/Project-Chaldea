//! The renderer's core (`src/core`): what exists on the device and until when, the owned frames (menus, clears) and the way
//! to the game's own command stream. The renderers themselves are behind `backend::Backend`.
//!
//! One thread at a time uses a device: its owner's, or the renderer's stream thread while the owner waits for it (the
//! ownership check of `Backend::owned` does the waiting). Only two things come from any thread: keeping and releasing a
//! resource, which is why `refs`, `state` and `retiring` are atomic, and a deferred stream command, which touches nothing
//! here. The renderer calls back into the device from inside its own functions, so everything the owner changes is in cells
//! and no borrow of the resource table lasts over a call.
mod backend;
pub mod ffi;
mod formats;
mod image;
mod shared;
pub use shared::{latest_gpu_frame, latest_request, latest_temporal, publish_gpu_frame, publish_temporal};
pub(crate) mod stream;

use crate::{
    devices::Image,
    engine::{DeviceDesc, Draw, Pass, Surface, TextureDesc},
};
pub(crate) use backend::BUFFER;
use backend::{BINDING, Backend, BackendDraw, BackendPass, BufferDesc, MAX_DRAWS, MAX_PASSES, Packet, SAMPLER, SamplerDesc, TEXTURE};
use std::{
    array,
    cell::{Cell, RefCell},
    ffi::c_void,
    ptr,
    sync::atomic::{AtomicPtr, AtomicU32, Ordering::*},
    time::{Duration, Instant},
};

/// A value or the `fgo_status` that says why not, which may come from the renderer.
pub type Answer<T = ()> = Result<T, u32>;
pub const INVALID: u32 = 1;
pub const UNAVAILABLE: u32 = 2;
pub const DRIVER_ERROR: u32 = 3;
fn answer(status: u32) -> Answer {
    if status == 0 { Ok(()) } else { Err(status) }
}
fn valid(yes: bool) -> Answer {
    if yes { Ok(()) } else { Err(INVALID) }
}
fn available(yes: bool) -> Answer {
    if yes { Ok(()) } else { Err(UNAVAILABLE) }
}

const MAX_RESOURCES: usize = 8192;
const MAX_FRAME_REFS: usize = MAX_PASSES + MAX_DRAWS;
const FRAME_SLOTS: usize = 3;
const MAX_SIDE: u32 = 4096;
const RGBA8: u32 = 1;
const INDEX_U16: u32 = 24;
/// `fgo_buffer_view::resource` of a frame's vertex arena; the uniform one is the next.
const ARENA: u32 = 0xf000_0000;
const VERTEX: usize = 0;
const UNIFORM: usize = 1;
const VERTEX_BYTES: u32 = 24;
const UNIFORM_ALIGNMENT: u64 = 256;
const USAGES: u32 = 63;
const ADDRESSABLE: u32 = 32;

/// `fgo_buffer_view`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct View {
    pub resource: u32,
    pub stride: u32,
    pub offset: u64,
    pub length: u64,
    pub generation: u64,
}
/// `fgo_buffer_info`.
#[repr(C)]
pub struct BufferInfo {
    pub bytes: u64,
    pub usage: u32,
    pub cpu_visible: u32,
    pub mapped: u32,
    pub gpu_busy: u32,
}
/// `fgo_buffer_address_info`.
#[repr(C)]
pub struct AddressInfo {
    pub address: u64,
    pub bytes: u64,
    pub generation: u64,
    pub resident: u32,
    pub zero: u32,
}
/// `fgo_frame_stats`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct FrameStats {
    pub submitted: u64,
    pub completed: u64,
    pub slot_reuses: u64,
    pub polls: u64,
    pub pending_polls: u64,
    pub vertex_peak: u64,
    pub uniform_peak: u64,
    pub deferred_deletions: u64,
}
/// `fgo_resource_stats`.
#[repr(C)]
#[derive(Default)]
pub struct ResourceStats {
    pub capacity: u32,
    pub slots: u32,
    pub free_slots: u32,
    pub live: u32,
    pub retiring: u32,
    pub live_high_water: u32,
    pub live_buffers: u32,
    pub live_textures: u32,
    pub live_samplers: u32,
    pub live_bindings: u32,
    pub live_buffer_bytes: u64,
    pub live_buffer_bytes_high_water: u64,
    pub created: u64,
    pub reclaimed: u64,
    pub table_full_refusals: u64,
    pub stream_presents: u64,
    pub stream_completed: u64,
    pub stream_present_seconds: f64,
    pub reclaim_seconds: f64,
    pub reclaim_passes: u64,
    pub reclaim_deleted: u64,
}
/// The device's own counts.
#[derive(Clone, Copy, Default)]
pub struct Tally {
    created: u64,
    reclaimed: u64,
    table_full: u64,
    buffer_bytes: u64,
    most_buffer_bytes: u64,
    most_live: u32,
    pub present_seconds: f64,
    pub reclaim_seconds: f64,
    pub reclaim_passes: u64,
    pub reclaim_deleted: u64,
    /// Presents of the stream, and how many of them the device is finished with.
    pub presents: u64,
    pub completed: u64,
}

const DEAD: u32 = 0;
const LIVE: u32 = 1;
/// Released by everyone; deleted by the owner once the GPU cannot use it any more.
const RETIRING: u32 = 2;
/// A place of the resource table: something that exists, or room for the next one.
#[derive(Default)]
struct Resource {
    refs: AtomicU32,
    state: AtomicU32,
    kind: Cell<u32>,
    payload: AtomicPtr<c_void>,
    /// Of a texture: it can be drawn to.
    target: Cell<bool>,
    sampling: Cell<SamplerDesc>,
    /// The texture and sampler of a binding.
    pair: Cell<[u32; 2]>,
    /// The owned frame that used it last.
    last_use: Cell<u64>,
    /// The stream's present after which nothing can use it any more (0: not known yet).
    stream_retired: Cell<u64>,
    buffer: Cell<BufferDesc>,
    generation: Cell<u64>,
    mapping: Cell<Option<Mapping>>,
    /// 0: not asked for yet.
    address: Cell<u64>,
    resident: Cell<u32>,
    /// The game's own commands read it.
    gpu_reads: Cell<bool>,
}
#[derive(Clone, Copy)]
struct Mapping {
    offset: u64,
    bytes: u64,
    /// The game keeps it while the GPU reads.
    persistent: bool,
}
impl Resource {
    fn payload(&self) -> *mut c_void {
        self.payload.load(Relaxed)
    }
    fn is(&self, state: u32) -> bool {
        self.state.load(Acquire) == state
    }
    fn holds(&self, offset: u64, bytes: u64) -> bool {
        let size = self.buffer.get().bytes;
        bytes != 0 && offset <= size && bytes <= size - offset
    }
    /// A new one in this place: nothing of the previous one stays.
    fn start(&self, kind: u32, payload: *mut c_void) {
        self.kind.set(kind);
        self.payload.store(payload, Relaxed);
        self.target.set(false);
        self.sampling.take();
        self.pair.take();
        self.last_use.take();
        self.stream_retired.take();
        self.buffer.take();
        self.generation.take();
        self.mapping.take();
        self.address.take();
        self.resident.take();
        self.gpu_reads.take();
        self.refs.store(1, Relaxed);
        self.state.store(LIVE, Release);
    }
}
/// One of the frames the GPU may be working on.
#[derive(Default)]
struct Slot {
    frame: Cell<u64>,
    submitted: Cell<bool>,
    refs: RefCell<Vec<u32>>,
}

/// `fgo_device`.
pub struct Device {
    desc: DeviceDesc,
    pub backend: Backend,
    table: Box<[Resource]>,
    /// How many places of the table were ever used.
    used: AtomicU32,
    free: RefCell<Vec<u32>>,
    retiring: AtomicU32,
    /// Resident buffers by address, made again when one changed. Every answer is checked against the table.
    by_address: RefCell<Vec<(u64, u32)>>,
    addresses_changed: Cell<bool>,
    last_resolved: Cell<u32>,
    buffer_generation: Cell<u64>,
    tally: Cell<Tally>,
    pub stream_open: Cell<bool>,
    /// The stream says which presents are complete.
    pub stream_reclaims: Cell<bool>,
    /* the owned frames */
    slots: [Slot; FRAME_SLOTS],
    slot: Cell<usize>,
    active: Cell<bool>,
    flushed: Cell<bool>,
    faulted: Cell<bool>,
    completed: Cell<u64>,
    stats: Cell<FrameStats>,
    packet: RefCell<Packet>,
    capacity: [u64; 2],
    filled: [Cell<u64>; 2],
    arena_generation: Cell<u64>,
    shadow: RefCell<[Vec<u8>; 2]>,
    capture: RefCell<Vec<u8>>,
}

/// Zeroes, or nothing when the memory is not there.
fn zeroes(bytes: u64) -> Answer<Vec<u8>> {
    let mut v = Vec::new();
    v.try_reserve_exact(bytes as usize).map_err(|_| UNAVAILABLE)?;
    v.resize(bytes as usize, 0);
    Ok(v)
}
fn describes_a_device(d: &DeviceDesc) -> bool {
    let sides = d.width != 0 && d.height != 0 && d.width <= MAX_SIDE && d.height <= MAX_SIDE;
    let room = |bytes: u64| bytes != 0 && bytes <= usize::MAX as u64 / FRAME_SLOTS as u64;
    sides && room(d.vertex_segment_bytes) && room(d.uniform_segment_bytes) && d.uniform_segment_bytes.is_multiple_of(UNIFORM_ALIGNMENT)
}

/// What exists on the device.
impl Device {
    fn new(desc: DeviceDesc, backend: Backend) -> Answer<Self> {
        valid(describes_a_device(&desc))?;
        let capacity = [desc.vertex_segment_bytes, desc.uniform_segment_bytes];
        Ok(Self {
            backend,
            table: (0..MAX_RESOURCES).map(|_| Resource::default()).collect(),
            used: AtomicU32::new(0),
            free: RefCell::default(),
            retiring: AtomicU32::new(0),
            by_address: RefCell::default(),
            addresses_changed: Cell::new(true),
            last_resolved: Cell::new(0),
            buffer_generation: Cell::new(0),
            tally: Cell::default(),
            stream_open: Cell::new(false),
            stream_reclaims: Cell::new(false),
            slots: array::from_fn(|_| Slot::default()),
            slot: Cell::new(0),
            active: Cell::new(false),
            flushed: Cell::new(false),
            faulted: Cell::new(false),
            completed: Cell::new(0),
            stats: Cell::default(),
            packet: RefCell::new(Packet::new(0, 0)),
            capacity,
            filled: Default::default(),
            arena_generation: Cell::new(0),
            shadow: RefCell::new([zeroes(capacity[VERTEX])?, zeroes(capacity[UNIFORM])?]),
            capture: RefCell::new(zeroes(u64::from(desc.width) * u64::from(desc.height) * 4)?),
            desc,
        })
    }
    pub fn tally(&self, change: impl FnOnce(&mut Tally)) {
        let mut t = self.tally.get();
        change(&mut t);
        self.tally.set(t);
    }
    fn count(&self, change: impl FnOnce(&mut FrameStats)) {
        let mut s = self.stats.get();
        change(&mut s);
        self.stats.set(s);
    }
    /// The places used so far; a resource's number is its place plus one.
    fn places(&self) -> &[Resource] {
        &self.table[..self.used.load(Acquire) as usize]
    }
    fn place(&self, id: u32) -> Option<&Resource> {
        self.places().get((id as usize).checked_sub(1)?)
    }
    /// A live one, of this kind.
    fn get(&self, id: u32, kind: u32) -> Answer<&Resource> {
        self.place(id).filter(|r| r.is(LIVE) && r.refs.load(SeqCst) != 0 && r.kind.get() == kind).ok_or(INVALID)
    }
    /// What the renderer made for it, also while it retires. Kind 0: any.
    fn payload(&self, id: u32, kind: u32) -> Option<*mut c_void> {
        let r = self.place(id).filter(|r| !r.is(DEAD) && (kind == 0 || r.kind.get() == kind))?;
        Some(r.payload())
    }
    /// From any thread that has a reference.
    fn retain(&self, id: u32) -> Answer {
        let r = self.place(id).filter(|r| r.is(LIVE)).ok_or(INVALID)?;
        let more = |refs: u32| if refs == 0 { None } else { refs.checked_add(1) };
        r.refs.try_update(SeqCst, SeqCst, more).map(|_| ()).map_err(|_| INVALID)
    }
    /// From any thread that has a reference. The last one leaves the deletion to the owner.
    fn release(&self, id: u32) -> Answer {
        let r = self.place(id).ok_or(INVALID)?;
        let before = r.refs.try_update(SeqCst, SeqCst, |refs| refs.checked_sub(1)).map_err(|_| INVALID)?;
        if before == 1 {
            r.state.store(RETIRING, Release);
            self.retiring.fetch_add(1, Release);
        }
        Ok(())
    }
    pub fn anything_retiring(&self) -> bool {
        self.retiring.load(Acquire) != 0
    }
    pub fn stamp_retiring(&self) {
        let present = self.tally.get().presents + 1;
        for r in self.places().iter().filter(|r| r.stream_retired.get() == 0 && r.is(RETIRING)) {
            r.stream_retired.set(present);
        }
    }
    /// Deletes what nothing can use any more, and says how many. A binding's end can be that of its texture or sampler too.
    pub fn collect(&self) -> u64 {
        let mut deleted = 0;
        loop {
            let before = deleted;
            for (i, r) in self.places().iter().enumerate() {
                if !r.is(RETIRING) || r.last_use.get() > self.completed.get() {
                    continue;
                }
                if self.stream_open.get() && self.stream_reclaims.get() {
                    /* no earlier than the real end, so never too soon */
                    let t = self.tally.get();
                    if r.stream_retired.get() == 0 {
                        r.stream_retired.set(t.presents + 1);
                    }
                    if r.stream_retired.get() > t.completed {
                        continue;
                    }
                }
                if r.kind.get() == BINDING {
                    for id in r.pair.get() {
                        let _ = self.release(id);
                    }
                } else {
                    self.backend.delete(r.kind.get(), r.payload());
                }
                r.payload.store(ptr::null_mut(), Relaxed);
                r.state.store(DEAD, SeqCst);
                self.retiring.fetch_sub(1, AcqRel);
                self.free.borrow_mut().push(i as u32);
                self.count(|s| s.deferred_deletions += 1);
                self.tally(|t| {
                    t.reclaimed += 1;
                    t.buffer_bytes -= r.buffer.get().bytes;
                });
                deleted += 1;
            }
            if deleted == before {
                return deleted;
            }
        }
    }
    fn room(&self) -> Answer {
        if self.places().len() < MAX_RESOURCES || !self.free.borrow().is_empty() {
            return Ok(());
        }
        self.tally(|t| t.table_full += 1);
        Err(UNAVAILABLE)
    }
    /// After `room`.
    fn add(&self, kind: u32, payload: *mut c_void) -> (u32, &Resource) {
        let reused = self.free.borrow_mut().pop();
        let place = reused.unwrap_or_else(|| self.used.load(Relaxed));
        let r = &self.table[place as usize];
        r.start(kind, payload);
        if reused.is_none() {
            self.used.store(place + 1, Release);
        }
        let live = self.places().len() - self.free.borrow().len();
        self.tally(|t| {
            t.created += 1;
            t.most_live = t.most_live.max(live as u32);
        });
        (place + 1, r)
    }
    /// One more reference to the live one that is the same already.
    fn same(&self, kind: u32, alike: impl Fn(&Resource) -> bool) -> Option<Answer<u32>> {
        let id = (1..=self.places().len() as u32).find(|&id| self.get(id, kind).is_ok_and(&alike))?;
        Some(self.retain(id).map(|()| id))
    }
    fn texture(&self, desc: &TextureDesc) -> Answer<u32> {
        available(desc.format == RGBA8)?;
        valid(if desc.render_target != 0 {
            desc.rgba.is_null() && desc.byte_count == 0 && (desc.width, desc.height) == (self.desc.width, self.desc.height)
        } else {
            Image { width: desc.width, height: desc.height, rgba: desc.rgba, byte_count: desc.byte_count }.valid()
        })?;
        self.room()?;
        let (id, r) = self.add(TEXTURE, self.backend.texture(desc)?);
        r.target.set(desc.render_target != 0);
        Ok(id)
    }
    fn sampler(&self, desc: &SamplerDesc) -> Answer<u32> {
        if let Some(found) = self.same(SAMPLER, |r| r.sampling.get() == *desc) {
            return found;
        }
        self.room()?;
        let (id, r) = self.add(SAMPLER, self.backend.sampler(desc)?);
        r.sampling.set(*desc);
        Ok(id)
    }
    fn binding(&self, texture: u32, sampler: u32) -> Answer<u32> {
        if let Some(found) = self.same(BINDING, |r| r.pair.get() == [texture, sampler]) {
            return found;
        }
        self.room()?;
        self.retain(texture)?;
        self.retain(sampler).inspect_err(|_| {
            let _ = self.release(texture);
        })?;
        let (id, r) = self.add(BINDING, ptr::null_mut());
        r.pair.set([texture, sampler]);
        Ok(id)
    }
    fn stats(&self) -> ResourceStats {
        let t = self.tally.get();
        let places = self.places();
        let live = |kind| places.iter().filter(|r| r.is(LIVE) && r.kind.get() == kind).count() as u32;
        let [live_buffers, live_textures, live_samplers, live_bindings] = [BUFFER, TEXTURE, SAMPLER, BINDING].map(live);
        ResourceStats {
            capacity: MAX_RESOURCES as u32,
            slots: places.len() as u32,
            free_slots: self.free.borrow().len() as u32,
            live: live_buffers + live_textures + live_samplers + live_bindings,
            retiring: places.iter().filter(|r| r.is(RETIRING)).count() as u32,
            live_high_water: t.most_live,
            live_buffers,
            live_textures,
            live_samplers,
            live_bindings,
            live_buffer_bytes: t.buffer_bytes, /* what the device holds: the retiring ones too */
            live_buffer_bytes_high_water: t.most_buffer_bytes,
            created: t.created,
            reclaimed: t.reclaimed,
            table_full_refusals: t.table_full,
            stream_presents: t.presents,
            stream_completed: t.completed,
            stream_present_seconds: t.present_seconds,
            reclaim_seconds: t.reclaim_seconds,
            reclaim_passes: t.reclaim_passes,
            reclaim_deleted: t.reclaim_deleted,
        }
    }
    fn surface(&self, pump: bool) -> Answer<Surface> {
        let mut s = self.backend.surface(pump)?;
        let flags = [s.windowed, s.presentable, s.close_requested, s.scaled_presentation];
        let side = |n: u32| n != 0 && n <= MAX_SIDE;
        let shown = s.presentable == 0 || (side(s.client_width) && side(s.client_height));
        if s.version != 1 || flags.iter().any(|&f| f > 1) || s.messages_pumped > 128 || !shown {
            return Err(DRIVER_ERROR);
        }
        (s.render_width, s.render_height) = (self.desc.width, self.desc.height);
        Ok(s)
    }
    fn read_by_the_game(&self) -> bool {
        self.places().iter().any(|r| r.gpu_reads.get())
    }
    /// The last thing: the GPU finishes, then everything goes, released or not.
    fn close(&self) {
        let _ = self.drain();
        self.backend.wait_idle();
        for r in self.places().iter().filter(|r| !r.is(DEAD) && r.kind.get() != BINDING && !r.payload().is_null()) {
            self.backend.delete(r.kind.get(), r.payload());
        }
        self.backend.destroy();
    }
}

/// Buffers that stay, and their addresses.
impl Device {
    fn buffer(&self, desc: &BufferDesc) -> Answer<u32> {
        available(self.backend.has_buffers())?;
        self.room()?;
        let (id, r) = self.add(BUFFER, self.backend.buffer(desc)?);
        r.buffer.set(*desc);
        self.tally(|t| {
            t.buffer_bytes += desc.bytes;
            t.most_buffer_bytes = t.most_buffer_bytes.max(t.buffer_bytes);
        });
        self.buffer_generation.set(self.buffer_generation.get() + 1);
        r.generation.set(self.buffer_generation.get());
        Ok(id)
    }
    /// The GPU does not use it.
    fn idle(&self, r: &Resource) -> bool {
        !r.gpu_reads.get() && r.last_use.get() <= self.completed.get()
    }
    /// The buffer, when it holds this range.
    fn range(&self, id: u32, offset: u64, bytes: u64) -> Answer<&Resource> {
        self.get(id, BUFFER).ok().filter(|r| r.holds(offset, bytes)).ok_or(INVALID)
    }
    fn buffer_info(&self, id: u32) -> Answer<BufferInfo> {
        let r = self.get(id, BUFFER)?;
        let BufferDesc { bytes, usage, cpu_visible } = r.buffer.get();
        Ok(BufferInfo { bytes, usage, cpu_visible, mapped: r.mapping.get().is_some().into(), gpu_busy: (!self.idle(r)).into() })
    }
    fn addressable(&self, id: u32) -> Answer<&Resource> {
        self.get(id, BUFFER).ok().filter(|r| r.buffer.get().usage & ADDRESSABLE != 0).ok_or(INVALID)
    }
    fn address(&self, id: u32) -> Answer<AddressInfo> {
        let r = self.addressable(id)?;
        let bytes = r.buffer.get().bytes;
        if r.address.get() == 0 {
            let address = self.backend.address(r.payload())?;
            /* the device must give a range that is usable and nobody else's */
            let end = address.checked_add(bytes).filter(|_| address != 0).ok_or(DRIVER_ERROR)?;
            let taken = |o: &Resource| {
                let at = o.address.get();
                !ptr::eq(o, r) && o.kind.get() == BUFFER && at != 0 && !o.is(DEAD) && address < at + o.buffer.get().bytes && at < end
            };
            if self.places().iter().any(taken) {
                return Err(DRIVER_ERROR);
            }
            r.address.set(address);
            self.addresses_changed.set(true);
        }
        Ok(AddressInfo { address: r.address.get(), bytes, generation: r.generation.get(), resident: r.resident.get(), zero: 0 })
    }
    fn set_resident(&self, id: u32, access: u32) -> Answer {
        let r = self.addressable(id)?;
        available(!r.gpu_reads.get())?;
        self.backend.resident(r.payload(), access)?;
        if r.resident.replace(access) != access {
            self.addresses_changed.set(true);
        }
        Ok(())
    }
    /// The buffer, when it is resident and has this address.
    fn containing(&self, id: u32, address: u64) -> Option<&Resource> {
        let has = |r: &&Resource| {
            let at = r.address.get();
            at != 0 && r.resident.get() != 0 && address >= at && address - at < r.buffer.get().bytes
        };
        self.get(id, BUFFER).ok().filter(has)
    }
    /// Live resident ranges never meet, so at most one buffer has the address: first the last answer (ranges asked one after
    /// the other are mostly in one buffer), then the sorted list, then every buffer.
    fn resolve(&self, address: u64, bytes: u64) -> Answer<View> {
        let last = self.last_resolved.get();
        let (id, r) = (self.containing(last, address).map(|r| (last, r)))
            .or_else(|| {
                if self.addresses_changed.get() {
                    self.sort_addresses();
                }
                let sorted = self.by_address.borrow();
                let id = sorted.get(sorted.partition_point(|b| b.0 <= address).checked_sub(1)?)?.1;
                Some((id, self.containing(id, address)?))
            })
            .or_else(|| {
                let found = (1..=self.places().len() as u32).find_map(|id| Some((id, self.containing(id, address)?)))?;
                self.addresses_changed.set(true);
                Some(found)
            })
            .ok_or(INVALID)?;
        let offset = address - r.address.get();
        valid(bytes <= r.buffer.get().bytes - offset)?;
        self.last_resolved.set(id);
        Ok(View { resource: id, stride: 0, offset, length: bytes, generation: r.generation.get() })
    }
    fn sort_addresses(&self) {
        self.addresses_changed.set(false);
        let mut sorted = self.by_address.borrow_mut();
        sorted.clear();
        let buffers = self.places().iter().zip(1..).filter(|(r, _)| r.kind.get() == BUFFER && r.address.get() != 0 && r.resident.get() != 0 && !r.is(DEAD));
        sorted.extend(buffers.map(|(r, id)| (r.address.get(), id)));
        sorted.sort_unstable();
    }
    /// The game's commands read the buffer until `end_gpu_read`: ordinary changes wait.
    fn begin_gpu_read(&self, id: u32) -> Answer {
        let r = self.get(id, BUFFER)?;
        available(self.idle(r) && r.mapping.get().is_none_or(|m| m.persistent))?;
        self.retain(id)?;
        r.gpu_reads.set(true);
        Ok(())
    }
    fn end_gpu_read(&self, id: u32) -> Answer {
        let r = self.get(id, BUFFER)?;
        valid(r.gpu_reads.replace(false))?;
        self.release(id)
    }
    /// A reference stays until `unmap`.
    fn map(&self, id: u32, offset: u64, bytes: u64, persistent: bool) -> Answer<*mut c_void> {
        let r = self.range(id, offset, bytes)?;
        valid(r.mapping.get().is_none())?;
        available(r.buffer.get().cpu_visible != 0 && self.idle(r))?;
        self.retain(id)?;
        let mapping = self.backend.map(r.payload(), offset, bytes).inspect_err(|_| {
            let _ = self.release(id);
        })?;
        r.mapping.set(Some(Mapping { offset, bytes, persistent }));
        Ok(mapping)
    }
    fn unmap(&self, id: u32) -> Answer {
        let r = self.get(id, BUFFER)?;
        let m = r.mapping.get().ok_or(INVALID)?;
        available(!r.gpu_reads.get())?;
        self.backend.flush(r.payload(), m.offset, m.bytes)?;
        r.mapping.set(None);
        self.release(id)
    }
    fn flush_buffer(&self, id: u32, offset: u64, bytes: u64) -> Answer {
        let r = self.range(id, offset, bytes)?;
        available(self.idle(r))?;
        let mapped = |m: Mapping| offset >= m.offset && offset - m.offset <= m.bytes && bytes <= m.bytes - (offset - m.offset);
        valid(r.mapping.get().is_none_or(mapped))?;
        self.backend.flush(r.payload(), offset, bytes)
    }
    /// What to read from.
    fn readable(&self, id: u32, offset: u64, bytes: u64) -> Answer<*mut c_void> {
        let r = self.range(id, offset, bytes)?;
        available(self.idle(r))?;
        Ok(r.payload())
    }
    /// What to write to.
    fn writable(&self, id: u32, offset: u64, bytes: u64) -> Answer<*mut c_void> {
        let r = self.range(id, offset, bytes)?;
        valid(r.mapping.get().is_none())?;
        available(self.idle(r))?;
        Ok(r.payload())
    }
    fn copy(&self, (from, from_offset): (u32, u64), (to, to_offset): (u32, u64), bytes: u64) -> Answer {
        let (a, b) = (self.range(from, from_offset, bytes)?, self.range(to, to_offset, bytes)?);
        valid(!ptr::eq(a, b) || from_offset >= to_offset + bytes || to_offset >= from_offset + bytes)?;
        available(self.idle(a) && self.idle(b))?;
        match self.backend.copy((a.payload(), from_offset), (b.payload(), to_offset), bytes) {
            Err(UNAVAILABLE) => {}
            done => return done,
        }
        /* not on the GPU: through the processor */
        let mut staging = zeroes(bytes)?;
        // SAFETY: the vector has `bytes` bytes.
        unsafe {
            self.backend.read(a.payload(), from_offset, staging.as_mut_ptr().cast(), bytes)?;
            self.backend.write(b.payload(), to_offset, staging.as_ptr().cast(), bytes)
        }
    }
}

/// The owned frames.
impl Device {
    fn current(&self) -> &Slot {
        &self.slots[self.slot.get()]
    }
    fn begin(&self) -> Answer {
        valid(!self.active.get() && !self.faulted.get() && !self.current().submitted.get() && self.arena_generation.get() != u64::MAX)?;
        self.collect();
        self.active.set(true);
        self.flushed.set(false);
        self.filled.iter().for_each(|f| f.set(0));
        /* also after a cancelled frame, whose views must not come back */
        self.arena_generation.set(self.arena_generation.get() + 1);
        *self.packet.borrow_mut() = Packet::new(self.slot.get() as u32, self.stats.get().submitted + 1);
        Ok(())
    }
    /// Where this frame's part of an arena starts.
    fn segment(&self, arena: usize) -> u64 {
        self.slot.get() as u64 * self.capacity[arena]
    }
    fn allocate(&self, arena: u32, bytes: u64, alignment: u64) -> Answer<View> {
        valid(self.active.get() && !self.flushed.get() && arena <= 1 && bytes != 0 && alignment.is_power_of_two())?;
        let a = arena as usize;
        let start = self.filled[a].get().checked_next_multiple_of(alignment).ok_or(INVALID)?;
        available(start <= self.capacity[a] && bytes <= self.capacity[a] - start)?;
        self.filled[a].set(start + bytes);
        Ok(View { resource: ARENA + arena, stride: 0, offset: self.segment(a) + start, length: bytes, generation: self.arena_generation.get() })
    }
    /// The view's place in this frame's part of the arena.
    fn inside(&self, v: &View, arena: usize) -> Answer<usize> {
        let at = v.offset.checked_sub(self.segment(arena)).ok_or(INVALID)?;
        let filled = self.filled[arena].get();
        let own = v.resource == ARENA + arena as u32 && v.generation == self.arena_generation.get();
        valid(own && at <= filled && v.length <= filled - at)?;
        Ok(at as usize)
    }
    /// The arena and place of a view that can be written now.
    fn write_place(&self, v: &View, bytes: u64) -> Answer<(usize, usize)> {
        valid(self.active.get() && !self.flushed.get() && bytes == v.length)?;
        let arena = if v.resource == ARENA { VERTEX } else { UNIFORM };
        Ok((arena, self.inside(v, arena)?))
    }
    fn write(&self, (arena, at): (usize, usize), data: &[u8]) {
        self.shadow.borrow_mut()[arena][at..at + data.len()].copy_from_slice(data);
    }
    fn flush(&self) -> Answer {
        valid(self.active.get() && !self.flushed.get())?;
        let [vertex, uniform] = &*self.shadow.borrow();
        let filled = |arena: usize| self.filled[arena].get() as usize;
        self.backend.upload(self.slot.get() as u32, &vertex[..filled(VERTEX)], &uniform[..filled(UNIFORM)])?;
        self.flushed.set(true);
        Ok(())
    }
    fn frame(&self) -> u64 {
        self.packet.borrow().frame
    }
    /// The frame keeps it until it is complete.
    fn reference(&self, id: u32) -> Answer {
        available(self.current().refs.borrow().len() < MAX_FRAME_REFS)?;
        self.retain(id)?;
        self.current().refs.borrow_mut().push(id);
        if let Some(r) = self.place(id) {
            r.last_use.set(self.frame());
        }
        Ok(())
    }
    fn reference_buffer(&self, id: u32) -> Answer {
        valid(self.active.get() && self.get(id, BUFFER)?.mapping.get().is_none())?;
        self.reference(id)
    }
    fn pass(&self, pass: &Pass) -> Answer {
        valid(self.active.get() && (self.packet.borrow().pass_count as usize) < MAX_PASSES)?;
        let r = self.get(pass.target, TEXTURE)?;
        valid(r.target.get())?;
        self.reference(pass.target)?;
        let p = &mut *self.packet.borrow_mut();
        p.passes[p.pass_count as usize] = BackendPass { pass: *pass, target: r.payload(), first_draw: p.draw_count, draw_count: 0 };
        p.pass_count += 1;
        Ok(())
    }
    /// Triangles of 16-bit indices, one instance, position, texture place and colour in one 24-byte vertex, all of it inside
    /// this frame's arenas.
    fn drawable(&self, d: &Draw) -> Answer {
        const TRIANGLES: u32 = 1;
        const STREAM_BYTES: [u64; 3] = [12, 8, 4];
        const UNIFORM_BYTES: u64 = 16;
        valid(d.primitive == TRIANGLES && d.instance_count == 1 && d.index_format == INDEX_U16 && d.stream_count == 3)?;
        valid(d.index_count != 0 && d.index_count <= i32::MAX as u32)?;
        let at = self.inside(&d.indices, VERTEX)?;
        self.inside(&d.uniform, UNIFORM)?;
        valid(d.uniform.length >= UNIFORM_BYTES && d.uniform.offset.is_multiple_of(UNIFORM_ALIGNMENT) && d.indices.offset.is_multiple_of(2))?;
        let first = u64::from(d.first_index) * 2;
        let bytes = u64::from(d.index_count) * 2;
        valid(first <= d.indices.length && bytes <= d.indices.length - first)?;
        let from = at + first as usize;
        let indices = &self.shadow.borrow()[VERTEX][from..from + bytes as usize];
        let highest = indices.as_chunks::<2>().0.iter().map(|i| u16::from_ne_bytes([i[0], i[1]])).max().unwrap_or(0);
        for (v, width) in d.vertices.iter().zip(STREAM_BYTES) {
            self.inside(v, VERTEX)?;
            valid(v.stride == VERTEX_BYTES && u64::from(highest) * u64::from(VERTEX_BYTES) + width <= v.length)?;
        }
        valid(d.vertices[0].offset.is_multiple_of(4) && d.vertices[1].offset.is_multiple_of(4))?;
        valid([d.blend, d.depth_test, d.depth_write, d.cull_back].iter().all(|&f| f <= 1))
    }
    fn draw(&self, d: &Draw) -> Answer {
        let (passes, draws) = (self.packet.borrow().pass_count as usize, self.packet.borrow().draw_count as usize);
        valid(self.active.get() && passes != 0 && draws < MAX_DRAWS)?;
        self.drawable(d)?;
        let [texture, sampler] = self.get(d.texture_sampler, BINDING)?.pair.get();
        let (t, s) = (self.get(texture, TEXTURE)?, self.get(sampler, SAMPLER)?);
        /* a pass cannot read the picture it draws */
        valid(texture != self.packet.borrow().passes[passes - 1].pass.target)?;
        self.reference(d.texture_sampler)?;
        let p = &mut *self.packet.borrow_mut();
        p.draws[draws] = BackendDraw { draw: *d, texture: t.payload(), sampler: s.payload() };
        p.draw_count += 1;
        p.passes[passes - 1].draw_count += 1;
        t.last_use.set(p.frame);
        s.last_use.set(p.frame);
        Ok(())
    }
    /// Gives the frame to the GPU, and waits for the one that has the next slot.
    fn end(&self) -> Answer {
        valid(self.active.get() && self.flushed.get() && self.packet.borrow().pass_count != 0)?;
        self.backend.submit(&self.packet.borrow()).inspect_err(|_| self.faulted.set(true))?;
        self.current().submitted.set(true);
        self.current().frame.set(self.frame());
        self.count(|s| {
            s.submitted += 1;
            s.vertex_peak = s.vertex_peak.max(self.filled[VERTEX].get());
            s.uniform_peak = s.uniform_peak.max(self.filled[UNIFORM].get());
        });
        self.active.set(false);
        self.slot.set((self.slot.get() + 1) % FRAME_SLOTS);
        if self.current().submitted.get() {
            self.count(|s| s.slot_reuses += 1);
            self.retire(self.current())?;
        }
        Ok(())
    }
    fn number(&self, slot: &Slot) -> u32 {
        self.slots.iter().position(|s| ptr::eq(s, slot)).unwrap_or(0) as u32
    }
    /// Waits for a submitted frame, gives its picture out and lets go of what it used.
    fn retire(&self, slot: &Slot) -> Answer {
        const PATIENCE: Duration = Duration::from_secs(10);
        let number = self.number(slot);
        let start = Instant::now();
        let waited = loop {
            self.count(|s| s.polls += 1);
            match self.backend.poll(number) {
                Err(e) => break Err(e),
                Ok(true) => break Ok(()),
                Ok(false) => {}
            }
            self.count(|s| s.pending_polls += 1);
            if start.elapsed() > PATIENCE {
                break Err(DRIVER_ERROR);
            }
            self.backend.give_way();
        };
        {
            let rgba = &mut *self.capture.borrow_mut();
            waited.and_then(|()| self.backend.capture(number, rgba)).inspect_err(|_| self.faulted.set(true))?;
            ffi::captured(&self.desc, slot.frame.get(), rgba);
        }
        self.completed.set(slot.frame.get());
        self.count(|s| s.completed += 1);
        slot.submitted.set(false);
        self.let_go(slot);
        self.collect();
        Ok(())
    }
    fn let_go(&self, slot: &Slot) {
        for id in slot.refs.take() {
            let _ = self.release(id);
        }
    }
    /// Forgets a frame that was not submitted. Not after a fault: part of it may have been.
    fn cancel(&self) -> Answer {
        valid(self.active.get() && !self.faulted.get() && !self.current().submitted.get())?;
        /* what it referred to was last used, at the latest, by the frame before */
        let frame = self.frame();
        for r in self.places().iter().filter(|r| r.last_use.get() == frame) {
            r.last_use.set(self.stats.get().submitted);
        }
        self.let_go(self.current());
        self.filled.iter().for_each(|f| f.set(0));
        self.flushed.set(false);
        self.active.set(false);
        *self.packet.borrow_mut() = Packet::new(0, 0);
        self.collect();
        Ok(())
    }
    /// Waits for every submitted frame, the oldest first.
    fn drain(&self) -> Answer {
        available(!self.read_by_the_game())?;
        valid(!self.active.get())?;
        while let Some(oldest) = self.slots.iter().filter(|s| s.submitted.get()).min_by_key(|s| s.frame.get()) {
            self.retire(oldest)?;
        }
        self.collect();
        Ok(())
    }
}

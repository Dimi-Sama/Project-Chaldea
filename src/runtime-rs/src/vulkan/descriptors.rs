//! What a program reads, as Vulkan's descriptor sets: the uniform and storage blocks, the texture and image units
//! (`vk_gl_draw.cpp` is the C++ version).
//!
//! A set is written once and found again by what it holds: first the program's last one, then those of the frame. The sets
//! of a frame go all at once, when the GPU is done with it.
use super::{
    draws::{Bytes, Calls, SETS},
    gpu::{Gpu, call},
    images::{self, Done, Part, gl},
    objects::Map,
    programs::{ProgramState, STAGES, Unit, base},
    state::TEXTURE_UNITS,
    watch::TEXT,
};
use crate::{Status, shaders::reflect::kind};
use ash::vk::{self, AccessFlags2 as Access, DescriptorType as Type, Handle, PipelineStageFlags2 as Stage};
use std::{
    cell::{Cell, RefCell},
    fmt::Write,
    ptr, slice,
};

const UNIFORMS: usize = 0;
const BINDLESS: usize = 1;
const UNITS: usize = 2;
const STORAGE: usize = 3;
/// The binding of the first stage's loose uniforms, after those of the game's blocks.
const LOOSE: u32 = 16;
/// The binding of the first image unit, after those of the textures.
const IMAGES: u32 = 64;
/// Bytes of the buffer that is read where there is none.
const ZEROS: u64 = 65536;
/// Sets of a pool.
const POOL: u32 = 4096 * 3;

/// The sets of a frame.
#[derive(Default)]
struct Frame {
    pools: Vec<vk::DescriptorPool>,
    /// The first pool with room.
    used: usize,
    /// What completes the work that reads them.
    serial: u64,
    /// By their layout and what they hold.
    sets: Map<Box<[u64]>, vk::DescriptorSet>,
}
/// Those of the frames the GPU may still work on.
pub struct Frames {
    frames: RefCell<[Frame; 4]>,
    current: Cell<usize>,
    /// Goes up when sets are gone.
    generation: Cell<u64>,
}
impl Default for Frames {
    fn default() -> Self {
        Self { frames: RefCell::default(), current: Cell::new(0), generation: Cell::new(1) }
    }
}
impl Frames {
    fn find(&self, what: &[u64]) -> Option<vk::DescriptorSet> {
        self.frames.borrow()[self.current.get()].sets.get(what).copied()
    }
    fn keep(&self, what: &[u64], set: vk::DescriptorSet) {
        self.frames.borrow_mut()[self.current.get()].sets.insert(what.into(), set);
    }
    fn allocate(&self, gpu: &Gpu, layout: vk::DescriptorSetLayout) -> Option<vk::DescriptorSet> {
        let frame = &mut self.frames.borrow_mut()[self.current.get()];
        loop {
            if frame.used >= frame.pools.len() {
                frame.pools.push(new_pool(gpu)?);
            }
            let info = vk::DescriptorSetAllocateInfo::default().descriptor_pool(frame.pools[frame.used]).set_layouts(slice::from_ref(&layout));
            let mut set = vk::DescriptorSet::null();
            match call!(gpu.AllocateDescriptorSets(gpu.device, &info, &mut set)) {
                vk::Result::SUCCESS => return Some(set),
                vk::Result::ERROR_OUT_OF_POOL_MEMORY | vk::Result::ERROR_FRAGMENTED_POOL => frame.used += 1,
                _ => return None,
            }
        }
    }
    /// A frame is submitted: the next one takes the sets of the oldest.
    pub fn turn(&self, gpu: &Gpu, submitted: u64) -> Done {
        let mut frames = self.frames.borrow_mut();
        frames[self.current.get()].serial = submitted;
        self.current.set((self.current.get() + 1) % frames.len());
        let frame = &mut frames[self.current.get()];
        if frame.serial > gpu.completed() {
            gpu.wait(frame.serial)?;
        }
        for pool in &frame.pools {
            _ = call!(gpu.ResetDescriptorPool(gpu.device, *pool, vk::DescriptorPoolResetFlags::empty()));
        }
        frame.used = 0;
        frame.sets.clear();
        self.generation.set(self.generation.get() + 1);
        Ok(())
    }
    /// The GPU is done with all of them.
    pub fn close(&self, gpu: &Gpu) {
        for frame in self.frames.take() {
            frame.pools.into_iter().for_each(|pool| gpu.destroy_descriptor_pool(pool));
        }
    }
}
fn new_pool(gpu: &Gpu) -> Option<vk::DescriptorPool> {
    let sizes = [
        (Type::UNIFORM_BUFFER_DYNAMIC, 4096 * 8),
        (Type::STORAGE_BUFFER_DYNAMIC, 4096),
        (Type::COMBINED_IMAGE_SAMPLER, 4096 * 12),
        (Type::UNIFORM_TEXEL_BUFFER, 4096 * 2),
        (Type::STORAGE_IMAGE, 4096),
        (Type::STORAGE_TEXEL_BUFFER, 1024),
    ]
    .map(|(ty, descriptor_count)| vk::DescriptorPoolSize { ty, descriptor_count });
    gpu.descriptor_pool(&vk::DescriptorPoolCreateInfo::default().max_sets(POOL).pool_sizes(&sizes)).ok()
}

/// A program's last set of one kind.
#[derive(Default)]
struct Last {
    /// Its layout and what it holds.
    holds: Vec<u64>,
    set: vk::DescriptorSet,
    generation: u64,
}
/// The same for the units, by what is bound to them.
#[derive(Default)]
struct LastUnits {
    bound: Vec<u32>,
    set: vk::DescriptorSet,
    generation: u64,
    /// Of the textures and samplers.
    epoch: u64,
}
/// What is kept of a program's sets.
#[derive(Default)]
pub struct Sets {
    uniforms: RefCell<Last>,
    storage: RefCell<Last>,
    units: RefCell<LastUnits>,
}
/// Where the loose uniforms of each stage are: `ProgramBlocks` of `vk_gl.h`, which C++ reads.
#[repr(C)]
#[derive(Default)]
pub struct Blocks {
    offset: [Cell<u64>; STAGES],
    buffer: [Cell<vk::Buffer>; STAGES],
    cycle: [Cell<u64>; STAGES],
    chunk: [Cell<u32>; STAGES],
}
const _: () = assert!(size_of::<Blocks>() == 168);

/// Room for one call, kept for the next.
#[derive(Default)]
pub struct Room {
    offsets: [Vec<u32>; SETS],
    /// A set's layout and what it holds, two numbers for each.
    holds: Vec<u64>,
    bound: Vec<u32>,
}

/// The place among the textures of a unit (`State::textures`) of those a shader reads as this.
fn slot(dim: u32, arrayed: bool) -> usize {
    match (dim, arrayed) {
        (0, false) => 0,
        (2, _) => 2,
        (3, false) => 3,
        (1, true) => 4,
        (3, true) => 5,
        (5, _) => TEXELS,
        (0, true) | (4, _) => 7,
        _ => 1,
    }
}
const TEXELS: usize = 6;

/// C's `%g`.
pub struct G(pub f64);
impl std::fmt::Display for G {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        std::fmt::Display::fmt(&Digits(self.0, 6), f)
    }
}
/// C's `%.<n>g`.
pub struct Digits(pub f64, pub usize);
impl std::fmt::Display for Digits {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        let (v, most) = (self.0, self.1 as i32);
        if !v.is_finite() {
            let sign = if v.is_sign_negative() { "-" } else { "" };
            /* Microsoft's C has a name for the one that computing gives */
            let name = match v.to_bits() {
                _ if v.is_infinite() => "inf",
                0xFFF8_0000_0000_0000 if cfg!(windows) => "nan(ind)",
                _ => "nan",
            };
            return write!(f, "{sign}{name}");
        }
        let text = format!("{v:.*e}", self.1 - 1);
        let (digits, exponent) = text.split_once('e').unwrap_or((&text, "0"));
        let exponent: i32 = exponent.parse().unwrap_or(0);
        let short = |s: &str| if s.contains('.') { s.trim_end_matches('0').trim_end_matches('.').to_owned() } else { s.to_owned() };
        if v != 0.0 && !(-4..most).contains(&exponent) {
            let sign = if exponent < 0 { '-' } else { '+' };
            return write!(f, "{}e{sign}{:02}", short(digits), exponent.abs());
        }
        f.write_str(&short(&format!("{v:.*}", (most - 1 - exponent).max(0) as usize)))
    }
}
/// The values of a block the CPU sees, for a dump.
///
/// # Safety
/// `bytes` can be read there.
unsafe fn values(text: &mut String, at: *const u8, bytes: u64) {
    // SAFETY: the caller's; likewise below.
    let number = |n: u64| unsafe { at.add(n as usize * 4).cast::<f32>().read_unaligned() };
    let long = |from: u64, n: u64| unsafe { at.add((from + n * 8) as usize).cast::<u64>().read_unaligned() };
    text.push('[');
    for n in 0..(bytes / 4).min(64) {
        _ = write!(text, "{}{}", if n != 0 { " " } else { "" }, G(number(n).into()));
    }
    text.push(']');
    let mut longs = |name: &str, from: u64, count: u64| {
        text.push_str(name);
        (0..count).for_each(|n| _ = write!(text, " {:x}", long(from, n)));
        text.push('}');
    };
    if bytes == 848 {
        longs("{shadow handles@224:", 224, 6);
    }
    if bytes >= 560 {
        longs("{u64@560:", 560, ((bytes - 560) / 8).min(20));
    }
}

impl Calls<'_> {
    /// The loose uniforms that changed, or whose place is given up.
    fn upload_blocks(&self, p: &ProgramState, kept: &Blocks) -> Done {
        for &stage in p.loose_stages.list() {
            let at = stage as usize;
            let place = (kept.chunk[at].get(), kept.buffer[at].get(), kept.cycle[at].get());
            if !p.loose_dirty[at].get() && self.ring(|r| r.keep(place, self.x.gpu.recording_serial())) {
                continue;
            }
            let bytes = p.loose_bytes[at];
            let room = self.x.gpu.staging(bytes.into(), self.x.v.uniform_align.max(256)).map_err(|_| Status::Unavailable)?;
            // SAFETY: the stage's block, and room for it.
            unsafe { ptr::copy_nonoverlapping(p.loose[at], room.mapped.cast(), bytes as usize) }
            let (chunk, cycle) = self.ring(|r| r.current());
            kept.buffer[at].set(room.buffer);
            kept.offset[at].set(room.offset);
            kept.chunk[at].set(chunk);
            kept.cycle[at].set(cycle);
            p.loose_dirty[at].set(false);
            self.drawing(|d| {
                d.uniform_uploads += 1;
                d.uniform_bytes += u64::from(bytes);
            });
        }
        Ok(())
    }
    /// The set that holds this, written by `write` if there is none.
    fn set(&self, layout: vk::DescriptorSetLayout, holds: &[u64], write: impl FnOnce(vk::DescriptorSet)) -> Done<vk::DescriptorSet> {
        if let Some(set) = self.d.frames.find(holds) {
            return Ok(set);
        }
        let set = self.d.frames.allocate(&self.x.gpu, layout).ok_or(Status::Unavailable)?;
        self.drawing(|d| d.descriptor_sets += 1);
        write(set);
        self.d.frames.keep(holds, set);
        Ok(set)
    }
    /// A set of buffers, `holds[1..]`, at the bindings `at` gives.
    fn blocks(
        &self,
        last: &RefCell<Last>,
        layout: vk::DescriptorSetLayout,
        holds: &[u64],
        look: bool,
        kind: Type,
        at: impl Fn(usize) -> u32,
    ) -> Done<vk::DescriptorSet> {
        let generation = self.d.frames.generation.get();
        {
            let last = last.borrow();
            if look && last.set != vk::DescriptorSet::null() && last.generation == generation && last.holds == holds {
                return Ok(last.set);
            }
        }
        let set = self.set(layout, holds, |set| {
            let buffers: Vec<_> =
                holds[1..].as_chunks::<2>().0.iter().map(|b| vk::DescriptorBufferInfo { buffer: vk::Buffer::from_raw(b[0]), offset: 0, range: b[1] }).collect();
            let write = |(n, b)| vk::WriteDescriptorSet::default().dst_set(set).dst_binding(at(n)).descriptor_type(kind).buffer_info(slice::from_ref(b));
            self.x.gpu.update_sets(&buffers.iter().enumerate().map(write).collect::<Vec<_>>());
        })?;
        let mut last = last.borrow_mut();
        (last.set, last.generation) = (set, generation);
        last.holds.clear();
        last.holds.extend_from_slice(holds);
        Ok(set)
    }
    /// The range of a uniform block, where a descriptor can have it: the GPU copies one that is not, in the order of the commands.
    fn aligned(&self, from: Bytes, size: u64) -> Done<Bytes> {
        if from.offset.is_multiple_of(self.x.v.uniform_align) {
            return Ok(from);
        }
        let gpu = &self.x.gpu;
        let cmd = self.drawing(|d| d.cmd);
        let room = gpu.staging(size, 256).map_err(|_| Status::Unavailable)?;
        let was = self.drawing(|d| d.rendering);
        if was {
            self.end_pass(Some(c"ubo-realign-copy"));
        }
        gpu.barrier((Stage::ALL_COMMANDS, Access::MEMORY_WRITE), (Stage::COPY, Access::TRANSFER_READ | Access::TRANSFER_WRITE));
        gpu.copy_buffer(cmd, (from.buffer, from.offset), (room.buffer, room.offset), size);
        gpu.barrier((Stage::COPY, Access::TRANSFER_WRITE), (Stage::ALL_COMMANDS, Access::UNIFORM_READ));
        if was {
            self.begin();
        }
        self.drawing(|d| d.misaligned += 1);
        Ok(Bytes { buffer: room.buffer, offset: room.offset, size, of: from.of })
    }
    /// The uniform blocks and the loose uniforms.
    fn uniforms(&self, p: &ProgramState, (kept, sets): (&Blocks, &Sets), room: &mut Room, mut text: Option<&mut String>) -> Done<vk::DescriptorSet> {
        let (offsets, holds) = (&mut room.offsets[UNIFORMS], &mut room.holds);
        let layout = p.set_layouts[UNIFORMS];
        holds.clear();
        holds.push(layout.as_raw());
        for &n in p.uniform_blocks.list() {
            let at = n as usize;
            let (block, address, by_address) = self.state(|s| (s.uniform_blocks[at], s.uniform_addresses[at], s.uniforms_by_address));
            let by_address = by_address && address.address != 0;
            let found = if by_address {
                self.by_address(address.address, address.length)
            } else {
                self.by_name(block.buffer, block.offset).map(|b| if block.size != 0 { Bytes { size: b.size.min(block.size), ..b } } else { b })
            };
            let declared = u64::from(p.block_bytes[at]);
            /* nothing left of it: as if there were none */
            let Some(found) = found.filter(|b| b.size != 0) else {
                holds.extend([self.objects(|o| o.zeros).as_raw(), declared.clamp(16, ZEROS)]);
                offsets.push(0);
                continue;
            };
            let wanted = if declared != 0 { declared } else { found.size };
            /* a copy is of what the block has, not only of what is bound */
            // SAFETY: a buffer of the game's, which lives.
            let whole = unsafe { (*found.of).bytes } - found.offset;
            let b = self.aligned(found, wanted.min(whole))?;
            let mut range = wanted.min(b.size).min(self.x.v.most_uniform_range.into());
            if range == 0 {
                range = b.size.min(16);
            }
            if let Some(text) = &mut text {
                _ = write!(text, " ubo{n}:{}+{}/{range}(want {wanted})", if by_address { "addr" } else { "name" }, b.offset);
                // SAFETY: as above.
                let of = unsafe { &*b.of };
                if let Some(at) = of.seen(b.offset).filter(|_| b.buffer == of.handle) {
                    // SAFETY: the range is inside the buffer.
                    unsafe { values(text, at, range) }
                }
            }
            holds.extend([b.buffer.as_raw(), range]);
            offsets.push(b.offset as u32);
        }
        for &stage in p.loose_stages.list() {
            let at = stage as usize;
            holds.extend([kept.buffer[at].get().as_raw(), p.loose_bytes[at].into()]);
            offsets.push(kept.offset[at].get() as u32);
        }
        let (named, loose) = (p.uniform_blocks.list(), p.loose_stages.list());
        self.blocks(&sets.uniforms, layout, holds, text.is_none(), Type::UNIFORM_BUFFER_DYNAMIC, |n| {
            named.get(n).copied().unwrap_or_else(|| LOOSE + loose[n - named.len()])
        })
    }
    fn storage(&self, p: &ProgramState, sets: &Sets, room: &mut Room, look: bool) -> Done<vk::DescriptorSet> {
        let (offsets, holds) = (&mut room.offsets[STORAGE], &mut room.holds);
        let layout = p.set_layouts[STORAGE];
        holds.clear();
        holds.push(layout.as_raw());
        for &n in p.storage_blocks.list() {
            let block = self.state(|s| s.storage_blocks[n as usize]);
            let Some(b) = self.by_name(block.buffer, block.offset).filter(|b| b.size != 0) else {
                holds.extend([self.objects(|o| o.zeros).as_raw(), ZEROS]);
                offsets.push(0);
                continue;
            };
            let align = self.x.v.storage_align;
            if !b.offset.is_multiple_of(align) {
                self.x.note(c"ssbo-align", &format!("storage block offset {} not aligned to {align}", b.offset));
                return Err(Status::Unavailable);
            }
            holds.extend([b.buffer.as_raw(), if block.size != 0 { block.size.min(b.size) } else { b.size }]);
            offsets.push(b.offset as u32);
        }
        let at = p.storage_blocks.list();
        self.blocks(&sets.storage, layout, holds, look, Type::STORAGE_BUFFER_DYNAMIC, |n| at[n])
    }

    /// What the program's units are bound to, in numbers; false when one is out of range.
    fn bound_units(&self, units: &[Unit], bound: &mut Vec<u32>) -> bool {
        // SAFETY: the device's, on its thread.
        let buffers = unsafe { *self.x.v.buffer_epoch } as u32;
        self.state(|s| {
            for (u, unit) in units.iter().flat_map(|u| (0..u.count).map(move |k| (u, (u.binding + k) as usize))) {
                match u.kind {
                    kind::SAMPLED if unit < TEXTURE_UNITS => bound.extend([s.textures[unit][slot(u.dim, u.arrayed)], s.samplers[unit]]),
                    /* its buffer may be another one of the same name */
                    kind::TEXEL_BUFFER if unit < TEXTURE_UNITS => bound.extend([s.textures[unit][TEXELS], buffers]),
                    kind::SAMPLED | kind::TEXEL_BUFFER => return false,
                    _ => {
                        let Some(i) = unit.checked_sub(IMAGES as usize).and_then(|n| s.images.get(n)) else { return false };
                        bound.extend([i.texture, i.level, i.layer as u32, i.layered.into(), i.format]);
                    }
                }
            }
            true
        })
    }
    /// The two numbers of a unit in its set.
    fn unit(&self, u: &Unit, unit: u32, text: &mut Option<&mut String>) -> Done<[u64; 2]> {
        let (guest, objects) = (self.c.guest(), self.c.objects());
        let refuse = |reason, text: String| {
            self.x.note(reason, &text);
            Err(Status::Unavailable)
        };
        /* the texture's own place; nothing here deletes one */
        let named = |name: u32| if name == 0 { ptr::null_mut() } else { objects.address(name) };
        if u.kind != kind::SAMPLED && u.kind != kind::TEXEL_BUFFER {
            let n = unit.wrapping_sub(IMAGES);
            let Some(i) = self.state(|s| s.images.get(n as usize).copied()) else { return refuse(c"image-unit", format!("image unit {n} out of range")) };
            let address = named(i.texture);
            // SAFETY: a texture that lives; a copy.
            let Some(t) = unsafe { address.as_ref() }.copied().filter(|t| t.allocated) else {
                return refuse(c"image-unbound", format!("a shader writes an image unit with no image bound (unit {n})"));
            };
            let format = images::kind(i.format).filter(|_| i.format != 0).map_or(t.format, |k| k.format);
            let volume = t.target == gl::TEXTURE_3D;
            let (layer, layers, kind) = match (i.layered, volume) {
                (true, _) => (0, t.layers, t.view_type),
                (false, true) => (0, 1, vk::ImageViewType::TYPE_3D),
                (false, false) => (i.layer.max(0) as u32, 1, vk::ImageViewType::TYPE_2D),
            };
            // SAFETY: as above.
            let view = unsafe { guest.view(address, Part { level: i.level, levels: 1, layer, layers, kind, aspect: vk::ImageAspectFlags::COLOR, format }) };
            return if view == vk::ImageView::null() { Err(Status::Unavailable) } else { Ok([view.as_raw(), 1]) };
        }
        if unit as usize >= TEXTURE_UNITS {
            return refuse(c"unit-range", format!("texture unit {unit} out of range"));
        }
        let place = if u.kind == kind::SAMPLED { slot(u.dim, u.arrayed) } else { TEXELS };
        let (name, sampler) = self.state(|s| (s.textures[unit as usize][place], s.samplers[unit as usize]));
        let mut t = named(name);
        if u.kind == kind::TEXEL_BUFFER {
            let mut view = self.texels(t);
            if view == vk::BufferView::null() {
                let which = match u.base {
                    base::INT => 1,
                    base::UINT => 2,
                    _ => 0,
                };
                view = self.objects(|o| o.default_texels[which]);
            }
            return Ok([view.as_raw(), 0]);
        }
        // SAFETY: a texture that lives.
        let there = unsafe { t.as_ref() }.is_some_and(|t| t.allocated);
        if !there {
            t = guest.stand_in(u.dim, u.arrayed, u.shadow, u.base);
            if t.is_null() {
                return refuse(c"dummy", "no placeholder texture".into());
            }
        }
        let own = if sampler != 0 { objects.sampler(sampler) } else { ptr::null_mut() };
        // SAFETY: a sampler and a texture that live; copies.
        let (sampling, seen) = unsafe { (own.as_ref().copied().unwrap_or((*t).sampler), *t) };
        if let Some(text) = text {
            let (what, name) = if there { ("t", seen.name) } else { ("PLACEHOLDER", name) };
            let compares = u32::from(sampling.compare_mode == gl::COMPARE_REF_TO_TEXTURE);
            _ = write!(
                text,
                " u{unit}:{what}{name}(dim{}{} fmt{} {}x{} cmp{compares} min{:x} s{sampler})",
                u.dim,
                if u.arrayed { "a" } else { "" },
                seen.format.as_raw(),
                seen.width,
                seen.height,
                sampling.min_filter
            );
        }
        // SAFETY: as above.
        let view = unsafe { guest.sampled_view(t) };
        let sampler = guest.sampler_for(&sampling, u.base == base::INT || u.base == base::UINT);
        if view == vk::ImageView::null() || sampler == vk::Sampler::null() {
            return Err(Status::Unavailable);
        }
        Ok([view.as_raw(), sampler.as_raw()])
    }
    /// The texels of a texture buffer: of the buffer that has the name now.
    fn texels(&self, t: *mut images::Texture) -> vk::BufferView {
        // SAFETY: a texture that lives, or none; a copy.
        let Some(seen) = unsafe { t.as_ref() }.copied().filter(|t| t.buffer != 0) else { return vk::BufferView::null() };
        let Some(b) = self.buffer(seen.buffer) else { return vk::BufferView::null() };
        if seen.buffer_view != vk::BufferView::null() && seen.buffer_generation == b.serial {
            return seen.buffer_view;
        }
        b.reached();
        // SAFETY: as above.
        unsafe { self.c.guest().texels(t, b.handle, b.bytes, b.serial) }
    }
    /// The texture and image units: an array at a binding is over as many units from there on.
    fn units(&self, p: &ProgramState, sets: &Sets, room: &mut Room, mut text: Option<&mut String>) -> Done<vk::DescriptorSet> {
        let (units, layout) = (p.units.list(), p.set_layouts[UNITS]);
        let Room { holds, bound, .. } = room;
        bound.clear();
        let known = text.is_none() && self.bound_units(units, bound) && !bound.is_empty();
        let generation = self.d.frames.generation.get();
        if known {
            let mut last = sets.units.borrow_mut();
            let current = last.generation == generation && last.epoch == self.objects(|o| o.epoch);
            if current && last.set != vk::DescriptorSet::null() && last.bound == *bound {
                return Ok(last.set);
            }
            last.set = vk::DescriptorSet::null();
        }
        holds.clear();
        holds.push(layout.as_raw());
        for u in units {
            for k in 0..u.count {
                holds.extend(self.unit(u, u.binding + k, &mut text)?);
            }
        }
        let set = self.set(layout, holds, |set| {
            let each = || units.iter().flat_map(|u| (0..u.count).map(move |k| (u, k))).zip(holds[1..].as_chunks::<2>().0);
            let image = |v: &[u64; 2]| vk::DescriptorImageInfo {
                sampler: vk::Sampler::null(),
                image_view: vk::ImageView::from_raw(v[0]),
                image_layout: vk::ImageLayout::GENERAL,
            };
            let images: Vec<_> = each()
                .map(
                    |((u, _), v)| if u.kind == kind::SAMPLED { vk::DescriptorImageInfo { sampler: vk::Sampler::from_raw(v[1]), ..image(v) } } else { image(v) },
                )
                .collect();
            let texels: Vec<_> = each().map(|(_, v)| vk::BufferView::from_raw(v[0])).collect();
            let write = |(n, ((u, element), _)): (usize, ((&Unit, u32), _))| {
                let to = vk::WriteDescriptorSet::default().dst_set(set).dst_binding(u.binding).dst_array_element(element);
                let image = slice::from_ref(&images[n]);
                match u.kind {
                    kind::SAMPLED => to.descriptor_type(Type::COMBINED_IMAGE_SAMPLER).image_info(image),
                    kind::TEXEL_BUFFER => to.descriptor_type(Type::UNIFORM_TEXEL_BUFFER).texel_buffer_view(slice::from_ref(&texels[n])),
                    kind::STORAGE_TEXEL_BUFFER => to.descriptor_type(Type::STORAGE_TEXEL_BUFFER).image_info(image),
                    _ => to.descriptor_type(Type::STORAGE_IMAGE).image_info(image),
                }
            };
            self.x.gpu.update_sets(&each().enumerate().map(write).collect::<Vec<_>>());
        })?;
        if known {
            let mut last = sets.units.borrow_mut();
            (last.set, last.generation, last.epoch) = (set, generation, self.objects(|o| o.epoch));
            last.bound.clone_from(bound);
        }
        Ok(set)
    }

    /// What a draw reads, in words: the program and its vertex attributes.
    fn told(&self, p: &ProgramState) -> String {
        let mut text = format!("draw program {}:", p.name);
        self.state(|s| {
            for (n, a) in s.attributes.iter().enumerate().filter(|a| a.1.enabled) {
                let b = &s.bindings[a.binding as usize];
                let said = |on: bool, what: &'static str| if on { what } else { "" };
                _ = write!(
                    text,
                    " a{n}:{{type {:x} size {}{}{} rel {} bind {} stride {} div {}{}}}",
                    a.kind,
                    a.size,
                    said(a.normalized, " norm"),
                    said(a.integer, " int"),
                    a.relative,
                    a.binding,
                    b.stride,
                    b.divisor,
                    said(b.address != 0, " addr")
                );
            }
        });
        text
    }
    /// Binds the program's four sets, as OpenGL's bindings are now.
    pub(super) fn bind_descriptors(&self, program: *mut ProgramState, point: vk::PipelineBindPoint) -> Done {
        // SAFETY: a linked program, which lives; nothing below changes one but through its cells.
        let p = unsafe { &*program };
        // SAFETY: as above: it has what the draws keep.
        let kept = unsafe { self.kept(program) };
        let mut text = (self.watch() & TEXT != 0).then(|| self.told(p));
        self.upload_blocks(p, &kept.blocks)?;
        let empty = self.x.fixed_layouts().1;
        let mut room = self.d.room.take();
        room.offsets.iter_mut().for_each(Vec::clear);
        let mut sets = [vk::DescriptorSet::null(); SETS];
        if p.set_layouts[UNIFORMS] != empty {
            sets[UNIFORMS] = self.uniforms(p, (&kept.blocks, &kept.sets), &mut room, text.as_mut())?;
        }
        if p.uses_bindless {
            sets[BINDLESS] = self.objects(|o| o.bindless_set);
        }
        if p.set_layouts[UNITS] != empty {
            sets[UNITS] = self.units(p, &kept.sets, &mut room, text.as_mut())?;
        }
        if p.set_layouts[STORAGE] != empty {
            sets[STORAGE] = self.storage(p, &kept.sets, &mut room, text.is_none())?;
        }
        if let Some(text) = text {
            self.text(&text.replace('\0', " "));
        }
        self.bind_sets(p.layout, point, &sets, &mut room.offsets);
        self.d.room.set(room);
        Ok(())
    }
    /// Binds those that are not bound yet.
    fn bind_sets(&self, layout: vk::PipelineLayout, point: vk::PipelineBindPoint, sets: &[vk::DescriptorSet; SETS], offsets: &mut [Vec<u32>; SETS]) {
        let gpu = &self.x.gpu;
        let (cmd, bound, mut now) = self.drawing(|d| (d.cmd, d.layout, d.sets));
        let mut last = self.d.offsets.borrow_mut();
        for (n, &set) in sets.iter().enumerate() {
            if set == vk::DescriptorSet::null() {
                if bound != layout {
                    now[n] = set;
                }
                continue;
            }
            if bound == layout && now[n] == set && last[n] == offsets[n] {
                continue;
            }
            call!(gpu.CmdBindDescriptorSets(cmd, point, layout, n as u32, 1, &set, offsets[n].len() as u32, offsets[n].as_ptr()));
            now[n] = set;
            std::mem::swap(&mut last[n], &mut offsets[n]);
        }
        self.drawing(|d| (d.layout, d.sets) = (layout, now));
    }
}
#[cfg(test)]
mod tests {
    use super::G;
    #[test]
    fn numbers_are_written_as_c_does() {
        let cases = [
            (0.0, "0"),
            (1.0, "1"),
            (-0.5, "-0.5"),
            (100_000.0, "100000"),
            (999_999.5, "1e+06"),
            (1_234_567.0, "1.23457e+06"),
            (0.0001, "0.0001"),
            (0.000_012_345, "1.2345e-05"),
            (1e-30, "1e-30"),
            (3.141_592_65, "3.14159"),
            (120.0, "120"),
            (-0.0, "-0"),
        ];
        for (v, text) in cases {
            assert_eq!(G(v).to_string(), text);
        }
        assert_eq!(G(f64::INFINITY).to_string(), "inf");
    }
}

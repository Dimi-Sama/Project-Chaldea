//! The guest's textures, samplers and texture handles, and what the executor always has of them: the default framebuffer,
//! the bindless table, stand-ins for empty units (`vk_gl_objects.cpp` is the C++ version).
//!
//! A texture and its views belong to one [`Owned`], which C++ knows by a pointer to its first part. A texture view keeps
//! the texture whose image it shows; what the GPU may still use is let go once everything recorded so far has completed.
//! Nothing here stays borrowed across a call of the backend, which may come back.
use super::{
    gpu::{Buffer, Failed, Gpu, HOST_VISIBLE, Made, call},
    images::{self, AFTER, BEFORE, Executor, Part, SamplerState, Texture, gl},
};
use crate::Status;
use ash::vk::{self, ImageAspectFlags as Aspect};
use std::{
    cell::{Cell, OnceCell, RefCell, UnsafeCell},
    collections::{BTreeMap, HashMap},
    hash::{BuildHasherDefault, Hasher},
    ptr,
    rc::Rc,
};

type Done = Result<(), Status>;

/// Small numbers the executor gave out itself.
#[derive(Default)]
pub struct Numbers(u64);
impl Hasher for Numbers {
    fn finish(&self) -> u64 {
        self.0
    }
    fn write(&mut self, bytes: &[u8]) {
        let (words, rest) = bytes.as_chunks();
        words.iter().for_each(|w| self.write_u64(u64::from_le_bytes(*w)));
        rest.iter().for_each(|b| self.write_u32((*b).into()));
    }
    fn write_u64(&mut self, v: u64) {
        self.0 = (self.0.rotate_left(26) ^ v).wrapping_mul(0x9e37_79b9_7f4a_7c15);
    }
    fn write_u32(&mut self, v: u32) {
        self.0 = (self.0.rotate_left(26) ^ u64::from(v)).wrapping_mul(0x9e37_79b9_7f4a_7c15);
    }
    fn write_i32(&mut self, v: i32) {
        self.write_u32(v as u32);
    }
}
pub type Map<K, V> = HashMap<K, V, BuildHasherDefault<Numbers>>;

/// `ObjectState` of `vk_gl.h`: what the C++ executor reads.
#[repr(C)]
pub struct Shared {
    pub objects: Option<Box<Objects>>,
    /// Goes up with every change that a set of texture descriptors depends on.
    pub epoch: u64,
    pub bindless_layout: vk::DescriptorSetLayout,
    pub empty_layout: vk::DescriptorSetLayout,
    pub bindless_set: vk::DescriptorSet,
    pub defaults: vk::Buffer,
    pub zeros: vk::Buffer,
    pub default_texels: [vk::BufferView; 3],
    pub color: *mut Texture,
    pub depth: *mut Texture,
    pub width: u32,
    pub height: u32,
}
const _: () = assert!(size_of::<Shared>() == 104);
impl Shared {
    pub fn layouts(&self) -> (vk::DescriptorSetLayout, vk::DescriptorSetLayout) {
        (self.bindless_layout, self.empty_layout)
    }
}

/// `TextureHandle`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Handle {
    pub texture: u32,
    pub sampler: u32,
    pub resident: bool,
    pub live: bool,
}

/// A texture with what belongs to it. C++ has the address of `state`, the first field.
#[repr(C)]
struct Owned {
    state: UnsafeCell<Texture>,
    /// Of a texture view: the texture that has the image.
    root: OnceCell<Rc<Owned>>,
    views: RefCell<Map<Part, vk::ImageView>>,
}
impl Owned {
    fn new(name: u32, target: u32) -> Rc<Self> {
        Rc::new(Self { state: UnsafeCell::new(Texture::new(name, target)), root: OnceCell::new(), views: RefCell::default() })
    }
    /// For C++: good for the whole of it, for as long as it lives.
    fn address(self: &Rc<Self>) -> *mut Texture {
        Rc::as_ptr(self).cast_mut().cast()
    }
    /// # Safety
    /// An `address` whose texture lives.
    unsafe fn of<'a>(t: *mut Texture) -> &'a Self {
        // SAFETY: `address` is the whole texture's.
        unsafe { &*t.cast::<Self>() }
    }
    /// Its state: a copy of what is wanted, or one change.
    fn with<T>(&self, f: impl FnOnce(&mut Texture) -> T) -> T {
        // SAFETY: one thread, and `f` calls nothing that comes back here.
        f(unsafe { &mut *self.state.get() })
    }
    /// The GPU is done with it: an image goes with the last texture that shows it.
    fn let_go(self: Rc<Self>, gpu: &Gpu) {
        let Some(last) = Rc::into_inner(self) else { return };
        match last.root.into_inner() {
            Some(root) => root.let_go(gpu),
            None => last.state.into_inner().free_image(gpu),
        }
    }
}

/// Everything there is of them.
#[derive(Default)]
pub struct Objects {
    textures: RefCell<Map<u32, Rc<Owned>>>,
    /// In boxes: C++ changes them in place.
    samplers: RefCell<Map<u32, Box<UnsafeCell<SamplerState>>>>,
    made: RefCell<Vec<(SamplerState, vk::Sampler)>>,
    /// The first is not used: 0 is no handle.
    handles: RefCell<Vec<Handle>>,
    /// By texture and sampler.
    named: RefCell<BTreeMap<(u32, u32), u32>>,
    /// Handles the GPU no longer reads.
    free: Rc<RefCell<Vec<u32>>>,
    capacity: Cell<u32>,
    empty: [OnceCell<Rc<Owned>>; EMPTY.len()],
    frame: OnceCell<[Rc<Owned>; 2]>,
    pool: Cell<vk::DescriptorPool>,
    buffers: RefCell<[Buffer; 2]>,
}
/// What an empty unit reads, by the kind its shader wants: target and internal format.
const EMPTY: [(u32, u32); 9] = [
    (gl::TEXTURE_2D, RGBA8),
    (gl::TEXTURE_2D_ARRAY, RGBA8),
    (gl::TEXTURE_3D, RGBA8),
    (gl::TEXTURE_CUBE_MAP, RGBA8),
    (gl::TEXTURE_CUBE_MAP_ARRAY, RGBA8),
    (gl::TEXTURE_2D, DEPTH32),
    (gl::TEXTURE_2D_ARRAY, DEPTH32),
    (gl::TEXTURE_2D, INT32),
    (gl::TEXTURE_2D, UINT32),
];
const RGBA8: u32 = 0x8058;
const DEPTH32: u32 = 0x8CAC;
const DEPTH32_STENCIL8: u32 = 0x8CAD;
const INT32: u32 = 0x8235;
const UINT32: u32 = 0x8236;
/// Handles at most, and descriptors kept for the texture units, which count against the same limits.
const HANDLES: u32 = 16384;
const FOR_UNITS: u32 = 256;
const ZEROS: u64 = 65536;

impl Objects {
    fn texture(&self, name: u32) -> Option<Rc<Owned>> {
        self.textures.borrow().get(&name).cloned()
    }
    /// # Safety
    /// The view of a live executor, on its thread, between `init` and `shutdown`.
    pub unsafe fn of(v: &images::View) -> &Self {
        // SAFETY: the caller's; the box is in place, and only `shutdown` takes it out.
        unsafe { (*v.shared).objects.as_deref().expect("no objects") }
    }
    pub fn address(&self, name: u32) -> *mut Texture {
        self.textures.borrow().get(&name).map_or(ptr::null_mut(), Owned::address)
    }
    pub fn create(&self, name: u32, target: u32) {
        self.textures.borrow_mut().insert(name, Owned::new(name, target));
    }
    pub fn create_sampler(&self, name: u32) {
        self.samplers.borrow_mut().insert(name, Box::new(UnsafeCell::new(SamplerState::default())));
    }
    pub fn sampler(&self, name: u32) -> *mut SamplerState {
        self.samplers.borrow().get(&name).map_or(ptr::null_mut(), |s| s.get())
    }
    pub fn handle(&self, handle: u64) -> Option<Handle> {
        self.handles.borrow().get(usize::try_from(handle).ok()?).copied()
    }
    pub fn handles(&self) -> usize {
        self.handles.borrow().len()
    }
}

/// The objects of an executor, for one call.
pub struct Guest<'a> {
    images: Executor<'a>,
    shared: *mut Shared,
    o: &'a Objects,
}
impl<'a> Guest<'a> {
    /// # Safety
    /// The view of a live executor, on its thread, between `init` and `shutdown`.
    pub unsafe fn new(v: &'a images::View) -> Self {
        // SAFETY: the caller's; the box is in place, and only `shutdown` takes it out.
        unsafe { Self { images: Executor::new(v), shared: v.shared, o: (*v.shared).objects.as_deref().expect("no objects") } }
    }
    /// What C++ reads: one change.
    fn share(&self, change: impl FnOnce(&mut Shared)) {
        // SAFETY: the executor's, on its thread; the objects are in a box of their own.
        change(unsafe { &mut *self.shared });
    }
    /// Something that a set of texture descriptors depends on.
    pub fn changed(&self) {
        // SAFETY: as above.
        unsafe { (*self.shared).epoch += 1 }
    }
    fn gpu(&self) -> &Gpu<'a> {
        &self.images.gpu
    }

    /* ---- textures */
    fn store(&self, t: &Owned, levels: u32, internal: u32, size: [u32; 3]) -> Done {
        self.changed();
        if t.with(|t| t.allocated) {
            return self.images.mistake(c"texture storage is immutable and already allocated");
        }
        let target = t.with(|t| t.target);
        if let Some(made) = self.images.create(target, levels, internal, size)? {
            t.with(|t| t.has(made));
        }
        Ok(())
    }
    /// # Safety
    /// Here and below, `t` is one of `Objects::address`, and its texture is not deleted.
    pub unsafe fn storage(&self, t: *mut Texture, levels: u32, internal: u32, size: [u32; 3]) -> Done {
        // SAFETY: the caller's.
        self.store(unsafe { Owned::of(t) }, levels, internal, size)
    }
    /// `glTextureView`: a texture without an image of its own.
    pub fn show(&self, name: u32, target: u32, of: u32, internal: u32, levels: [u32; 2], layers: [u32; 2]) -> Done {
        let (Some(t), Some(of)) = (self.o.texture(name), self.o.texture(of).filter(|of| of.with(|of| of.allocated))) else {
            return self.images.mistake(c"glTextureView objects");
        };
        if t.with(|t| t.allocated) {
            return self.images.mistake(c"glTextureView on an initialised texture");
        }
        let Some(kind) = images::kind(internal) else {
            self.images.note(c"view-format", &format!("texture view format 0x{internal:x}"));
            return Err(Status::Unavailable);
        };
        let root = of.root.get().unwrap_or(&of).clone();
        let (first_level, first_layer) = of.with(|of| (of.first_level + levels[0], of.first_layer + layers[0]));
        let address = root.address();
        root.with(|root| t.with(|t| t.shows((address, root), target, internal, kind, [first_level, levels[1]], [first_layer, layers[1]])));
        assert!(t.root.set(root).is_ok(), "a texture view without storage");
        self.changed();
        Ok(())
    }
    pub fn delete(&self, name: u32) -> bool {
        let Some(t) = self.o.textures.borrow_mut().remove(&name) else { return false };
        self.let_go(t);
        true
    }
    fn let_go(&self, t: Rc<Owned>) {
        self.changed();
        let (name, view, texels) = t.with(|t| (t.name, std::mem::take(&mut t.view), std::mem::take(&mut t.buffer_view)));
        self.release_handles(|named| name != 0 && named.0 == name);
        let views: Vec<_> = t.views.take().into_values().collect();
        self.gpu().defer(move |gpu| {
            for view in views.into_iter().chain([view]) {
                gpu.destroy_view(view);
            }
            gpu.destroy_buffer_view(texels);
            t.let_go(gpu);
        });
    }
    /// A view of some levels and layers, counted from the texture's own first ones.
    ///
    /// # Safety
    /// As `storage`.
    pub unsafe fn view(&self, t: *mut Texture, mut part: Part) -> vk::ImageView {
        if t.is_null() {
            return vk::ImageView::null();
        }
        // SAFETY: the caller's.
        let t = unsafe { Owned::of(t) };
        if !t.with(|t| t.allocated) {
            return vk::ImageView::null();
        }
        t.with(|t| part.within(t));
        if let Some(view) = t.views.borrow().get(&part) {
            return *view;
        }
        let of = t.root.get().map_or(t, |root| root).with(|t| t.shown());
        let view = self.images.view(of, &part);
        if view != vk::ImageView::null() {
            t.views.borrow_mut().insert(part, view);
        }
        view
    }
    fn sampled(&self, t: &Owned) -> vk::ImageView {
        let (allocated, view) = t.with(|t| (t.allocated, t.view));
        if !allocated || view != vk::ImageView::null() {
            return if allocated { view } else { vk::ImageView::null() };
        }
        let of = t.root.get().map_or(t, |root| root).with(|t| t.shown());
        let view = self.images.sampled_view(&t.with(|t| *t), of);
        t.with(|t| t.view = view);
        view
    }
    /// The view the shaders read it through.
    ///
    /// # Safety
    /// As `storage`.
    pub unsafe fn sampled_view(&self, t: *mut Texture) -> vk::ImageView {
        // SAFETY: the caller's.
        if t.is_null() { vk::ImageView::null() } else { self.sampled(unsafe { Owned::of(t) }) }
    }
    /// A parameter that shapes this view changed: there will be another, and this one goes when nothing uses it.
    ///
    /// # Safety
    /// As `storage`.
    pub unsafe fn forget_view(&self, t: *mut Texture) {
        self.changed();
        // SAFETY: the caller's.
        let view = unsafe { Owned::of(t) }.with(|t| std::mem::take(&mut t.view));
        if view != vk::ImageView::null() {
            self.gpu().defer(move |gpu| gpu.destroy_view(view));
        }
    }
    /// # Safety
    /// As `storage`.
    pub unsafe fn drop_texels(&self, t: *mut Texture) {
        // SAFETY: the caller's.
        let texels = unsafe { Owned::of(t) }.with(|t| std::mem::take(&mut t.buffer_view));
        if texels != vk::BufferView::null() {
            self.gpu().defer(move |gpu| gpu.destroy_buffer_view(texels));
        }
    }
    /// The texels of a texture buffer.
    ///
    /// # Safety
    /// As `storage`.
    pub unsafe fn texels(&self, t: *mut Texture, buffer: vk::Buffer, bytes: u64, generation: u64) -> vk::BufferView {
        // SAFETY: the caller's.
        let t = unsafe {
            self.drop_texels(t);
            Owned::of(t)
        };
        let (internal, at, size) = t.with(|t| (t.internal, t.buffer_offset, t.buffer_size));
        let view = self.images.texels(internal, buffer, at, if size != 0 { size } else { bytes.wrapping_sub(at) });
        t.with(|t| (t.buffer_view, t.buffer_generation) = (view, generation));
        view
    }
    /// What a unit without a texture reads: (0, 0, 0, 1), or the farthest depth. `dim` is the shader's: 2 volumes, 3 cubes.
    pub fn stand_in(&self, dim: u32, array: bool, shadow: bool, base: u32) -> *mut Texture {
        const INT: u32 = 1;
        const UINT: u32 = 2;
        let at = match (dim, array, shadow) {
            _ if base == INT => 7,
            _ if base == UINT => 8,
            (2, ..) => 2,
            (3, array, _) => 3 + usize::from(array),
            (_, array, shadow) => 5 * usize::from(shadow) + usize::from(array),
        };
        if let Some(t) = self.o.empty[at].get() {
            return t.address();
        }
        let (target, format) = EMPTY[at];
        let t = Owned::new(0, target);
        if self.store(&t, 1, format, [1, 1, if at == 4 { 6 } else { 1 }]).is_err() || !t.with(|t| t.allocated) {
            return ptr::null_mut();
        }
        let gpu = self.gpu();
        let Ok(cmd) = gpu.cmd() else {
            self.let_go(t);
            return ptr::null_mut();
        };
        gpu.barrier(BEFORE[0], BEFORE[1]);
        let (image, aspect) = t.with(|t| (t.shown().image, t.aspect()));
        let all =
            vk::ImageSubresourceRange { aspect_mask: aspect, base_mip_level: 0, level_count: 1, base_array_layer: 0, layer_count: vk::REMAINING_ARRAY_LAYERS };
        let general = vk::ImageLayout::GENERAL;
        if aspect == Aspect::COLOR {
            let color = if at >= 7 { vk::ClearColorValue { int32: [0, 0, 0, 1] } } else { vk::ClearColorValue { float32: [0.0, 0.0, 0.0, 1.0] } };
            call!(gpu.CmdClearColorImage(cmd, image, general, &color, 1, &all));
        } else {
            let far = vk::ClearDepthStencilValue { depth: 1.0, stencil: 0 };
            call!(gpu.CmdClearDepthStencilImage(cmd, image, general, &far, 1, &all));
        }
        gpu.barrier(AFTER[0], AFTER[1]);
        self.o.empty[at].get_or_init(|| t).address()
    }

    /* ---- samplers */
    /// `whole`: for a texture of whole numbers, which has no filter.
    pub fn sampler_for(&self, state: &SamplerState, whole: bool) -> vk::Sampler {
        let state = if whole { state.unfiltered() } else { *state };
        if let Some(made) = self.o.made.borrow().iter().find(|made| made.0.same(&state)) {
            return made.1;
        }
        let sampler = self.images.sampler(&state, whole);
        if sampler != vk::Sampler::null() {
            self.o.made.borrow_mut().push((state, sampler));
        }
        sampler
    }
    pub fn delete_sampler(&self, name: u32) -> bool {
        let gone = self.o.samplers.borrow_mut().remove(&name).is_some();
        if gone {
            self.changed();
            self.release_handles(|named| name != 0 && named.1 == name);
        }
        gone
    }

    /* ---- texture handles (NV_bindless_texture) */
    /// The handle is the place in the table; 0 when there is none.
    pub fn handle(&self, texture: u32, sampler: u32) -> u64 {
        if !self.o.texture(texture).is_some_and(|t| t.with(|t| t.allocated)) {
            return 0;
        }
        if let Some(at) = self.o.named.borrow().get(&(texture, sampler)) {
            return u64::from(*at);
        }
        let mut handles = self.o.handles.borrow_mut();
        let at = self.o.free.borrow_mut().pop().unwrap_or(handles.len() as u32);
        if at as usize == handles.len() {
            let capacity = self.o.capacity.get();
            if at >= capacity {
                self.images.note(c"handles", &format!("texture handle table full ({capacity})"));
                return 0;
            }
            handles.push(Handle::default());
        }
        handles[at as usize] = Handle { texture, sampler, resident: false, live: true };
        self.o.named.borrow_mut().insert((texture, sampler), at);
        u64::from(at)
    }
    pub fn set_resident(&self, handle: u64, resident: bool) -> Done {
        let Some(h) = self.o.handle(handle).filter(|h| handle != 0 && h.live) else { return self.images.mistake(c"residency of an unknown texture handle") };
        if resident && !h.resident {
            self.describe(handle as u32, h);
        }
        self.o.handles.borrow_mut()[handle as usize].resident = resident;
        Ok(())
    }
    /// Writes a handle's descriptor.
    fn describe(&self, at: u32, h: Handle) {
        let Some(t) = self.o.texture(h.texture) else { return };
        let view = self.sampled(&t);
        if view == vk::ImageView::null() {
            return;
        }
        let own = self.o.sampler(h.sampler);
        let (state, whole) = t.with(|t| (t.sampler, t.reads_whole()));
        // SAFETY: a sampler of these, copied.
        let state = if own.is_null() { state } else { unsafe { *own } };
        let image = [vk::DescriptorImageInfo { sampler: self.sampler_for(&state, whole), image_view: view, image_layout: vk::ImageLayout::GENERAL }];
        // SAFETY: C++ reads and never writes it.
        let set = unsafe { (*self.shared).bindless_set };
        let write = vk::WriteDescriptorSet::default().dst_set(set).dst_array_element(at).descriptor_type(vk::DescriptorType::COMBINED_IMAGE_SAMPLER);
        self.gpu().update_sets(&[write.image_info(&image)]);
    }
    /// The handles of a texture or a sampler that goes: free once the GPU no longer reads them.
    fn release_handles(&self, whose: impl Fn((u32, u32)) -> bool) {
        let mut gone = Vec::new();
        self.o.named.borrow_mut().retain(|named, at| {
            let keep = !whose(*named);
            if !keep {
                gone.push(*at);
            }
            keep
        });
        if gone.is_empty() {
            return;
        }
        for at in &gone {
            let mut handles = self.o.handles.borrow_mut();
            (handles[*at as usize].live, handles[*at as usize].resident) = (false, false);
        }
        let free = self.o.free.clone();
        self.gpu().defer(move |_| free.borrow_mut().extend(gone));
    }

    /* ---- beginning and end */
    /// # Safety
    /// As `new`, for an executor without objects; `size` is the default framebuffer's.
    pub unsafe fn init(v: &'a images::View, size: [u32; 2]) -> bool {
        // SAFETY: the caller's.
        let me = unsafe {
            (*v.shared).objects = Some(Box::default());
            Self::new(v)
        };
        me.share(|s| [s.width, s.height] = size);
        me.table().and_then(|()| me.buffers()).and_then(|()| me.framebuffer(size)).is_ok()
    }
    /// The bindless table: one array of textures with their samplers, that changes while it is in use. The limits of such
    /// arrays count, not those of other sets.
    fn table(&self) -> Made<()> {
        let gpu = self.gpu();
        let mut limits = vk::PhysicalDeviceDescriptorIndexingProperties::default();
        let mut properties = vk::PhysicalDeviceProperties2::default().push_next(&mut limits);
        call!(gpu.GetPhysicalDeviceProperties2(self.images.v.physical, &mut properties));
        let limits = [
            limits.max_per_stage_descriptor_update_after_bind_samplers,
            limits.max_per_stage_descriptor_update_after_bind_sampled_images,
            limits.max_descriptor_set_update_after_bind_samplers,
            limits.max_descriptor_set_update_after_bind_sampled_images,
        ];
        let left = |limit: u32| if limit > 2 * FOR_UNITS { limit - FOR_UNITS } else { limit / 2 };
        let count = limits.into_iter().map(left).fold(HANDLES, u32::min);
        gpu.log(0, &format!("vulkan executor: bindless texture table of {count} handles"));
        self.o.capacity.set(count);
        self.o.handles.borrow_mut().push(Handle::default());

        let kind = vk::DescriptorType::COMBINED_IMAGE_SAMPLER;
        let binding = [vk::DescriptorSetLayoutBinding::default().descriptor_type(kind).descriptor_count(count).stage_flags(vk::ShaderStageFlags::ALL)];
        let mut flags = vk::DescriptorBindingFlags::PARTIALLY_BOUND | vk::DescriptorBindingFlags::UPDATE_AFTER_BIND;
        if self.images.v.update_unused != 0 {
            flags |= vk::DescriptorBindingFlags::UPDATE_UNUSED_WHILE_PENDING;
        }
        let flags = [flags];
        let mut flags = vk::DescriptorSetLayoutBindingFlagsCreateInfo::default().binding_flags(&flags);
        let info = vk::DescriptorSetLayoutCreateInfo::default().flags(vk::DescriptorSetLayoutCreateFlags::UPDATE_AFTER_BIND_POOL).bindings(&binding);
        let layout = gpu.descriptor_set_layout(&info.push_next(&mut flags))?;
        self.share(|s| s.bindless_layout = layout);
        let empty = gpu.descriptor_set_layout(&vk::DescriptorSetLayoutCreateInfo::default())?;
        self.share(|s| s.empty_layout = empty);
        let sizes = [vk::DescriptorPoolSize { ty: kind, descriptor_count: count }];
        let info = vk::DescriptorPoolCreateInfo::default().flags(vk::DescriptorPoolCreateFlags::UPDATE_AFTER_BIND).max_sets(1).pool_sizes(&sizes);
        self.o.pool.set(gpu.descriptor_pool(&info)?);
        let [set] = gpu.descriptor_sets(self.o.pool.get(), layout)?;
        self.share(|s| s.bindless_set = set);
        Ok(())
    }
    /// What an attribute without an array is, (0, 0, 0, 1) as float, int and unsigned, and the zeros that a block without a
    /// buffer reads: OpenGL leaves those undefined, and zeros are one of the outcomes.
    fn buffers(&self) -> Made<()> {
        use vk::{BufferUsageFlags as Use, Format};
        let gpu = self.gpu();
        let (cpu, any) = (HOST_VISIBLE | vk::MemoryPropertyFlags::HOST_COHERENT, vk::MemoryPropertyFlags::empty());
        let blocks = Use::VERTEX_BUFFER | Use::STORAGE_BUFFER | Use::UNIFORM_BUFFER;
        let mut defaults = gpu.buffer(64, blocks | Use::TRANSFER_DST | Use::UNIFORM_TEXEL_BUFFER, cpu, any, false)?;
        let one = 1f32.to_bits();
        defaults.write(0, &[0, 0, 0, one, 0, 0, 0, 1, 0, 0, 0, 1]);
        let buffer = defaults.handle;
        self.o.buffers.borrow_mut()[0] = defaults;
        self.share(|s| s.defaults = buffer);
        for (n, format) in [Format::R32G32B32A32_SFLOAT, Format::R32G32B32A32_SINT, Format::R32G32B32A32_UINT].into_iter().enumerate() {
            let view = gpu.buffer_view(&vk::BufferViewCreateInfo::default().buffer(buffer).format(format).range(16))?;
            self.share(|s| s.default_texels[n] = view);
        }
        let mut zeros = gpu.buffer(ZEROS, blocks | Use::INDEX_BUFFER, cpu, any, false)?;
        zeros.write(0, &[0; ZEROS as usize / 4]);
        self.share(|s| s.zeros = zeros.handle);
        self.o.buffers.borrow_mut()[1] = zeros;
        Ok(())
    }
    fn framebuffer(&self, [width, height]: [u32; 2]) -> Made<()> {
        let frame = self.o.frame.get_or_init(|| [Owned::new(0, gl::TEXTURE_2D), Owned::new(0, gl::TEXTURE_2D)]);
        self.share(|s| (s.color, s.depth) = (frame[0].address(), frame[1].address()));
        for (t, format) in frame.iter().zip([RGBA8, DEPTH32_STENCIL8]) {
            self.store(t, 1, format, [width, height, 1]).map_err(|_| Failed)?;
        }
        Ok(())
    }
    /// # Safety
    /// As `new`; also after an `init` that failed, and for an executor without objects. Waits for the GPU.
    pub unsafe fn shutdown(v: &'a images::View) {
        // SAFETY: the caller's.
        let Some(o) = unsafe { (*v.shared).objects.take() }.map(|o| *o) else { return };
        // SAFETY: the caller's.
        let gpu = unsafe { Executor::new(v) }.gpu;
        /* sets go before what they name */
        gpu.destroy_descriptor_pool(o.pool.get());
        let frame = o.frame.into_inner().into_iter().flatten();
        let all: Vec<_> = o.textures.into_inner().into_values().chain(o.empty.into_iter().filter_map(OnceCell::into_inner)).chain(frame).collect();
        gpu.drain();
        for t in all {
            for view in t.views.take().into_values().chain([t.with(|t| std::mem::take(&mut t.view))]) {
                gpu.destroy_view(view);
            }
            gpu.destroy_buffer_view(t.with(|t| std::mem::take(&mut t.buffer_view)));
            t.let_go(&gpu);
        }
        for (_, sampler) in o.made.into_inner() {
            gpu.destroy_sampler(sampler);
        }
        // SAFETY: the executor's; plain numbers and null handles, and 0 is no box.
        let shared = unsafe { ptr::replace(v.shared, Shared { epoch: 1, ..std::mem::zeroed() }) };
        gpu.destroy_descriptor_set_layout(shared.bindless_layout);
        gpu.destroy_descriptor_set_layout(shared.empty_layout);
        for texels in shared.default_texels {
            gpu.destroy_buffer_view(texels);
        }
        for mut buffer in o.buffers.into_inner() {
            gpu.free_buffer(&mut buffer);
        }
    }
}

//! The pictures of the window, and showing a frame in it (`vk_swapchain.cpp` is the C++ version).
//!
//! The window's system lends a few pictures; each frame is copied into the next free one, with the overlay over it. They are
//! made again when the window's size or its surface changes. When the driver says when a presentation is over (a fence per
//! picture), nothing it uses is destroyed or used again before.
use super::{
    gpu::{self, COLOR, COLOR_LAYER, Gpu, call},
    submit::refused,
};
use crate::{Status, presentation};
use ash::vk::{self, AccessFlags2 as Access, ImageLayout as Layout, PipelineStageFlags2 as Stage};
use std::{ffi::c_void, mem, ptr, slice};

/// More pictures than any window system gives.
const MOST: usize = 16;

/// `Swapchain::Picture` of `vk_internal.h`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Picture {
    image: vk::Image,
    /// Signalled when the frame is in it; its presentation waits for that.
    ready: vk::Semaphore,
    /// Signalled when its presentation is over; null without the extension.
    shown: vk::Fence,
    /// A presentation will signal `shown`.
    pending: u32,
    zero: u32,
}
/// `Swapchain::Acquisition`: a semaphore for the next picture, one more than there are pictures.
#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Acquisition {
    semaphore: vk::Semaphore,
    /// The submission that waited for it.
    serial: u64,
}
/// `Swapchain` of `vk_internal.h`: C++ reads it.
#[repr(C)]
pub struct Swapchain {
    surface: vk::SurfaceKHR,
    handle: vk::SwapchainKHR,
    format: vk::Format,
    extent: vk::Extent2D,
    usage: vk::ImageUsageFlags,
    mode: vk::PresentModeKHR,
    /// Of pictures; there is one more acquisition when there are some.
    count: u32,
    next: u32,
    /// The window's surface this one was made for.
    generation: u32,
    /// To be made again before the next frame.
    dirty: bool,
    /// The surface is lost.
    lost: bool,
    /// The window system turns the picture itself: `SUBOPTIMAL` then says nothing else.
    rotated: bool,
    /// The driver says when a presentation is over.
    fences: bool,
    zero: u32,
    pictures: [Picture; MOST],
    acquisitions: [Acquisition; MOST + 1],
    presented: u64,
    made: u64,
    renewals: u64,
    fences_submitted: u64,
    fences_done: u64,
    fence_errors: u64,
}
const _: () = assert!(size_of::<Swapchain>() == 56 + 32 * MOST + 16 * (MOST + 1) + 48);
impl Swapchain {
    fn pictures(&mut self) -> &mut [Picture] {
        &mut self.pictures[..self.count as usize]
    }
}

/// `fgo_vk_window` of `vk_rust.h`.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Window {
    width: u32,
    height: u32,
    minimized: u32,
    /// Changes when the system replaced the window's surface.
    generation: u32,
}
/// `fgo_vk_display_services`: the window, the submissions, and the other pieces of the presentation; `d` is the device.
#[repr(C)]
pub struct Services {
    window: unsafe extern "C" fn(d: *mut c_void, *mut Window),
    new_surface: unsafe extern "C" fn(d: *mut c_void, *mut vk::SurfaceKHR) -> vk::Result,
    /// The recording thread is done, and then the device.
    idle: unsafe extern "C" fn(d: *mut c_void) -> vk::Result,
    submit: unsafe extern "C" fn(d: *mut c_void, wait: vk::Semaphore, signal: vk::Semaphore) -> u32,
    /// Waits until the recording thread submitted this; its failure.
    submitted: unsafe extern "C" fn(d: *mut c_void, serial: u64) -> vk::Result,
    /// The scaler's picture and its size, or null.
    scale: unsafe extern "C" fn(d: *mut c_void, vk::Image, vk::Format, size: *mut [u32; 2], to: *const [u32; 2]) -> vk::Image,
    /// The overlay over the picture, and its capture; the layout they leave.
    overlay: unsafe extern "C" fn(d: *mut c_void, vk::CommandBuffer, vk::Image, *const vk::Rect2D) -> vk::ImageLayout,
    /// The pictures go: nothing keeps a view of one.
    released: unsafe extern "C" fn(d: *mut c_void),
    /// A frame was presented; it is counted there.
    shown: unsafe extern "C" fn(d: *mut c_void),
    /// The pictures were made, for a window of this size.
    made: unsafe extern "C" fn(d: *mut c_void, width: u32, height: u32),
}
/// `fgo_vk_display`: the parts of the device used here.
#[repr(C)]
pub struct View {
    owner: *mut c_void,
    gpu: *const gpu::View,
    state: *mut Swapchain,
    services: *const Services,
    instance: vk::Instance,
    physical: vk::PhysicalDevice,
    queue: vk::Queue,
    family: u32,
    keep_aspect: u32,
}
/// A frame to show; its first row is the bottom one.
#[repr(C)]
pub struct Frame {
    image: vk::Image,
    format: vk::Format,
    size: [u32; 2],
}
type Done<T = ()> = Result<T, Status>;

/// The services come back to the device, so nothing of the state is borrowed during one.
pub struct Display<'a> {
    v: &'a View,
    gpu: Gpu<'a>,
}
impl<'a> Display<'a> {
    /// # Safety
    /// The parts of a live device, on its thread.
    pub unsafe fn new(v: &'a View) -> Self {
        // SAFETY: the caller's.
        Self { v, gpu: unsafe { Gpu::new(&*v.gpu) } }
    }
    /// `f` calls none of the services.
    fn with<T>(&self, f: impl FnOnce(&mut Swapchain) -> T) -> T {
        // SAFETY: the device's state, used by one thread at a time; no borrow is alive, as said at `Display`.
        f(unsafe { &mut *self.v.state })
    }
    fn services(&self) -> &Services {
        // SAFETY: the backend's, for good.
        unsafe { &*self.v.services }
    }
    fn check(&self, result: vk::Result, what: &str) -> Done {
        if result == vk::Result::SUCCESS { Ok(()) } else { Err(refused(&|severity, text| self.gpu.log(severity, text), result, what)) }
    }
    fn window(&self) -> Window {
        let mut w = Window::default();
        // SAFETY: `new`; likewise for the other services.
        unsafe { (self.services().window)(self.v.owner, &mut w) }
        w
    }
    fn submit(&self, wait: vk::Semaphore, signal: vk::Semaphore) -> Done {
        // SAFETY: as above.
        Status::check(unsafe { (self.services().submit)(self.v.owner, wait, signal) })
    }

    /// Until the last presentation of this picture is over.
    fn wait_shown(&self, at: usize) -> Done {
        let gpu = &self.gpu;
        let Some(fence) = self.with(|s| Some(s.pictures[at]).filter(|p| s.fences && p.pending != 0).map(|p| p.shown)) else { return Ok(()) };
        let result = call!(gpu.WaitForFences(gpu.device, 1, &fence, vk::TRUE, u64::MAX));
        if result != vk::Result::SUCCESS {
            self.with(|s| s.fence_errors += 1);
            return self.check(result, "present completion vkWaitForFences");
        }
        self.with(|s| {
            s.pictures[at].pending = 0;
            s.fences_done += 1;
        });
        Ok(())
    }
    fn wait_all_shown(&self) -> Done {
        for at in 0..self.with(|s| s.count as usize) {
            self.wait_shown(at)?;
        }
        if self.with(|s| s.fence_errors) == 0 { Ok(()) } else { Err(Status::DriverError) }
    }
    /// Destroys the pictures once nothing uses them. At the end (`shutdown`) they go whatever the driver says.
    pub fn destroy(&self, shutdown: bool) -> Done {
        let gpu = &self.gpu;
        // SAFETY: as at `window`.
        let idle = unsafe { (self.services().idle)(self.v.owner) };
        let over = self.check(idle, "swapchain retirement vkDeviceWaitIdle").and_then(|()| self.wait_all_shown());
        if !shutdown {
            over?;
        }
        if self.with(|s| s.fences) {
            let text = self.with(|s| {
                let pending = s.pictures().iter().filter(|p| p.pending != 0).count();
                let (submitted, done, errors) = (s.fences_submitted, s.fences_done, s.fence_errors);
                let status = over.err().unwrap_or(Status::Ok) as u32;
                format!("Vulkan present completion: submitted={submitted} completed={done} pending={pending} waitErrors={errors} status={status}")
            });
            gpu.log(if over.is_err() { 2 } else { 0 }, &text);
        }
        if over.is_err() {
            gpu.log(3, "Vulkan presentation completion failed; existing device-error cleanup continues without a successful synchronization claim");
        }
        /* The fences prove that presentation is done with what it uses. Without them Vulkan cannot say so at the end: the
        swapchain goes before the semaphores its presentations wait for. */
        // SAFETY: as at `window`.
        unsafe { (self.services().released)(self.v.owner) }
        let (handle, pictures, acquisitions) = self.with(|s| {
            let zeros = [Acquisition::default(); MOST + 1];
            (mem::take(&mut s.handle), mem::take(&mut s.pictures), mem::replace(&mut s.acquisitions, zeros))
        });
        self.with(|s| (s.count, s.next) = (0, 0));
        if handle != vk::SwapchainKHR::null() {
            call!(gpu.DestroySwapchainKHR(gpu.device, handle, ptr::null()));
        }
        for p in pictures.iter().filter(|p| p.shown != vk::Fence::null()) {
            call!(gpu.DestroyFence(gpu.device, p.shown, ptr::null()));
        }
        for semaphore in pictures.iter().map(|p| p.ready).chain(acquisitions.iter().map(|a| a.semaphore)) {
            if semaphore != vk::Semaphore::null() {
                call!(gpu.DestroySemaphore(gpu.device, semaphore, ptr::null()));
            }
        }
        over
    }

    /// The runtime paces the frames itself (60 a second, the game's own time): a mode that does not wait is better, without
    /// tearing if there is one. `FGO_VK_PRESENT` asks for another.
    fn mode(&self) -> vk::PresentModeKHR {
        use vk::PresentModeKHR as Mode;
        let gpu = &self.gpu;
        let (physical, surface) = (self.v.physical, self.with(|s| s.surface));
        let mut count = 0;
        _ = call!(gpu.GetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &mut count, ptr::null_mut()));
        let mut modes = vec![Mode::default(); count as usize];
        _ = call!(gpu.GetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &mut count, modes.as_mut_ptr()));
        let has = |mode| modes.contains(&mode);
        match std::env::var("FGO_VK_PRESENT").as_deref() {
            Ok("fifo") => Mode::FIFO,
            Ok("immediate") if has(Mode::IMMEDIATE) => Mode::IMMEDIATE,
            _ => [Mode::MAILBOX, Mode::IMMEDIATE].into_iter().find(|&m| has(m)).unwrap_or(Mode::FIFO),
        }
    }
    fn format(&self) -> vk::SurfaceFormatKHR {
        let gpu = &self.gpu;
        let (physical, surface) = (self.v.physical, self.with(|s| s.surface));
        let mut count = 0;
        _ = call!(gpu.GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &mut count, ptr::null_mut()));
        let mut formats = vec![vk::SurfaceFormatKHR::default(); count as usize];
        _ = call!(gpu.GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &mut count, formats.as_mut_ptr()));
        let srgb = vk::ColorSpaceKHR::SRGB_NONLINEAR;
        let good = |f: &&vk::SurfaceFormatKHR| [vk::Format::B8G8R8A8_UNORM, vk::Format::R8G8B8A8_UNORM].contains(&f.format) && f.color_space == srgb;
        let any = vk::SurfaceFormatKHR { format: vk::Format::B8G8R8A8_UNORM, color_space: srgb };
        formats.iter().find(good).or(formats.first()).copied().unwrap_or(any)
    }
    /// Makes the pictures for the window as it is, instead of the ones there are. A window without a size has none.
    pub fn create(&self) -> Done {
        let gpu = &self.gpu;
        let surface = self.with(|s| s.surface);
        let mut caps = vk::SurfaceCapabilitiesKHR::default();
        self.check(call!(gpu.GetPhysicalDeviceSurfaceCapabilitiesKHR(self.v.physical, surface, &mut caps)), "surface capabilities")?;
        let (window, mut extent) = (self.window(), caps.current_extent);
        if extent.width == u32::MAX {
            /* ours to choose (Wayland), within what the surface can do */
            extent = if window.width == 0 || window.height == 0 {
                vk::Extent2D::default()
            } else {
                let (least, most) = (caps.min_image_extent, caps.max_image_extent);
                vk::Extent2D { width: window.width.min(most.width).max(least.width), height: window.height.min(most.height).max(least.height) }
            };
        }
        if extent.width == 0 || extent.height == 0 {
            self.with(|s| s.extent = vk::Extent2D::default());
            return Ok(());
        }
        let (format, mode) = (self.format(), self.mode());
        let mut count = caps.min_image_count.max(3);
        if caps.max_image_count != 0 {
            count = count.min(caps.max_image_count);
        }
        let mut usage = vk::ImageUsageFlags::TRANSFER_DST | vk::ImageUsageFlags::COLOR_ATTACHMENT;
        if std::env::var_os("FGO_VK_PRESENT_CAPTURE").is_some_and(|v| !v.is_empty()) {
            usage |= caps.supported_usage_flags & vk::ImageUsageFlags::TRANSFER_SRC;
        }
        /* The renderer draws upright. Handhelds with a portrait panel report a turned surface in landscape: the window system
        rotates the picture then, wherever it can. */
        let upright = vk::SurfaceTransformFlagsKHR::IDENTITY;
        let transform = if caps.supported_transforms.contains(upright) { upright } else { caps.current_transform };
        let rotated = transform != caps.current_transform;
        self.with(|s| s.rotated = rotated);
        if rotated {
            let turn = caps.current_transform.as_raw();
            gpu.log(0, &format!("Vulkan swapchain: identity pre-transform, current surface transform 0x{turn:x} (the compositor rotates)"));
        }
        let old = self.with(|s| s.handle);
        let info = vk::SwapchainCreateInfoKHR::default()
            .surface(surface)
            .min_image_count(count)
            .image_format(format.format)
            .image_color_space(format.color_space)
            .image_extent(extent)
            .image_array_layers(1)
            .image_usage(usage)
            .pre_transform(transform)
            .composite_alpha(vk::CompositeAlphaFlagsKHR::OPAQUE)
            .present_mode(mode)
            .clipped(true)
            .old_swapchain(old);
        /* the old one's presentations are over before it is given up, not only the device's work */
        if old != vk::SwapchainKHR::null() {
            self.wait_all_shown()?;
        }
        let mut handle = vk::SwapchainKHR::null();
        self.check(call!(gpu.CreateSwapchainKHR(gpu.device, &info, ptr::null(), &mut handle)), "vkCreateSwapchainKHR")?;
        self.destroy(false).inspect_err(|_| call!(gpu.DestroySwapchainKHR(gpu.device, handle, ptr::null())))?;
        self.with(|s| {
            (s.handle, s.format, s.extent, s.mode, s.usage) = (handle, format.format, extent, mode, usage);
            s.dirty = true; /* until all of it is there */
        });
        self.fill(handle)?;
        self.with(|s| {
            s.dirty = false;
            s.made += 1;
        });
        let name = match mode {
            vk::PresentModeKHR::MAILBOX => "mailbox",
            vk::PresentModeKHR::IMMEDIATE => "immediate",
            _ => "fifo",
        };
        let (vk::Extent2D { width, height }, format, images) = (extent, format.format.as_raw(), self.with(|s| s.count));
        gpu.log(0, &format!("Vulkan swapchain {width}x{height}, {images} images, format {format}, present mode {name}"));
        // SAFETY: as at `window`.
        unsafe { (self.services().made)(self.v.owner, window.width, window.height) }
        Ok(())
    }
    /// The new pictures and what goes with each.
    fn fill(&self, handle: vk::SwapchainKHR) -> Done {
        let gpu = &self.gpu;
        let mut count = 0;
        self.check(call!(gpu.GetSwapchainImagesKHR(gpu.device, handle, &mut count, ptr::null_mut())), "swapchain image count")?;
        if count == 0 || count as usize > MOST {
            let what = if count == 0 { "swapchain has no images" } else { "swapchain has too many images" };
            return self.check(vk::Result::ERROR_INITIALIZATION_FAILED, what);
        }
        let mut images = [vk::Image::null(); MOST];
        self.check(call!(gpu.GetSwapchainImagesKHR(gpu.device, handle, &mut count, images.as_mut_ptr())), "swapchain images")?;
        let count = (count as usize).min(MOST);
        self.with(|s| {
            s.count = count as u32;
            s.pictures().iter_mut().zip(images).for_each(|(p, image)| p.image = image);
        });
        let info = vk::SemaphoreCreateInfo::default();
        for at in 0..count {
            let made = self.with(|s| call!(gpu.CreateSemaphore(gpu.device, &info, ptr::null(), &mut s.pictures[at].ready)));
            self.check(made, "present wait semaphore")?;
        }
        for at in 0..=count {
            let made = self.with(|s| call!(gpu.CreateSemaphore(gpu.device, &info, ptr::null(), &mut s.acquisitions[at].semaphore)));
            self.check(made, "acquisition semaphore")?;
        }
        for at in 0..if self.with(|s| s.fences) { count } else { 0 } {
            let info = vk::FenceCreateInfo::default();
            let made = self.with(|s| call!(gpu.CreateFence(gpu.device, &info, ptr::null(), &mut s.pictures[at].shown)));
            self.check(made, "present completion fence")?;
        }
        Ok(())
    }
    /// A surface for the window's current one (Android gives another after the background; any system can lose one).
    fn renew(&self) -> Done {
        let gpu = &self.gpu;
        if self.with(|s| s.handle) != vk::SwapchainKHR::null() {
            self.wait_all_shown()?;
        }
        self.destroy(false)?;
        let old = self.with(|s| mem::take(&mut s.surface));
        if old != vk::SurfaceKHR::null() {
            call!(gpu.DestroySurfaceKHR(self.v.instance, old, ptr::null()));
        }
        let mut surface = vk::SurfaceKHR::null();
        // SAFETY: as at `window`.
        let made = unsafe { (self.services().new_surface)(self.v.owner, &mut surface) };
        self.with(|s| s.surface = surface);
        self.check(made, "renewed surface of the presentation window")?;
        let mut supported = vk::FALSE;
        let asked = call!(gpu.GetPhysicalDeviceSurfaceSupportKHR(self.v.physical, self.v.family, surface, &mut supported));
        self.check(asked, "renewed surface support")?;
        if supported == vk::FALSE {
            return self.check(vk::Result::ERROR_SURFACE_LOST_KHR, "the renewed surface cannot be presented by the device's queue");
        }
        let generation = self.window().generation;
        let renewals = self.with(|s| {
            (s.generation, s.lost, s.dirty) = (generation, false, true);
            s.renewals += 1;
            s.renewals
        });
        gpu.log(0, &format!("Vulkan surface renewed (window generation {generation}, renewal {renewals})"));
        Ok(())
    }

    /// Submits the frame's work and shows it; false when it could only be rendered (no window to see, a surface that is
    /// changing). The next frame tries again.
    pub fn present(&self, frame: &Frame) -> Done<bool> {
        let gpu = &self.gpu;
        let null = vk::Semaphore::null();
        let hidden = || self.submit(null, null).map(|()| false);
        let window = self.window();
        if window.width == 0 || window.height == 0 || window.minimized != 0 {
            return hidden();
        }
        if self.with(|s| s.lost || s.generation != window.generation) {
            self.renew()?;
        }
        let seen = vk::Extent2D { width: window.width, height: window.height };
        if self.with(|s| s.dirty || s.handle == vk::SwapchainKHR::null() || s.extent != seen) {
            self.create()?;
            if self.with(|s| s.handle) == vk::SwapchainKHR::null() {
                return hidden();
            }
        }

        /* the next picture */
        let (slot, Acquisition { semaphore: acquired, serial }) = self.with(|s| (s.next as usize, s.acquisitions[s.next as usize]));
        if serial > gpu.completed() {
            gpu.wait_for(serial)?;
        }
        let handle = self.with(|s| {
            s.next = (s.next + 1) % (s.count + 1);
            s.handle
        });
        let mut index = 0;
        let result = call!(gpu.AcquireNextImageKHR(gpu.device, handle, u64::MAX, acquired, vk::Fence::null(), &mut index));
        match result {
            vk::Result::SUCCESS => {}
            vk::Result::SUBOPTIMAL_KHR => self.with(|s| s.dirty |= !s.rotated),
            vk::Result::ERROR_OUT_OF_DATE_KHR => {
                self.with(|s| s.dirty = true);
                return hidden();
            }
            vk::Result::ERROR_SURFACE_LOST_KHR => {
                self.with(|s| s.lost = true);
                return hidden();
            }
            _ => return self.check(result, "vkAcquireNextImageKHR").map(|()| false),
        }
        let at = index as usize;
        let (fences, Some(picture)) = self.with(|s| (s.fences, s.pictures().get(at).copied())) else { return Err(Status::DriverError) };
        if fences {
            self.wait_shown(at)?;
            self.check(call!(gpu.ResetFences(gpu.device, 1, &picture.shown)), "reset completed present fence")?;
        }

        let cmd = gpu.cmd()?;
        gpu.end_rendering();
        self.draw(cmd, picture.image, frame);
        let serial = gpu.recording_serial();
        self.submit(acquired, picture.ready)?;
        self.with(|s| s.acquisitions[slot].serial = serial);

        let mut fence = vk::SwapchainPresentFenceInfoEXT::default().fences(slice::from_ref(&picture.shown));
        let mut info = vk::PresentInfoKHR::default()
            .wait_semaphores(slice::from_ref(&picture.ready))
            .swapchains(slice::from_ref(&handle))
            .image_indices(slice::from_ref(&index));
        if fences {
            info = info.push_next(&mut fence);
        }
        // SAFETY: as at `window`.
        self.check(unsafe { (self.services().submitted)(self.v.owner, serial) }, "presentation submission on recording thread")?;
        let result = call!(gpu.QueuePresentKHR(self.v.queue, &info));
        if fences {
            self.follow(at, result);
        }
        match result {
            vk::Result::SUCCESS => {}
            /* the upright picture over a turned surface, not one that changed */
            vk::Result::SUBOPTIMAL_KHR => self.with(|s| s.dirty |= !s.rotated),
            vk::Result::ERROR_OUT_OF_DATE_KHR => self.with(|s| s.dirty = true),
            vk::Result::ERROR_SURFACE_LOST_KHR => {
                self.with(|s| s.lost = true);
                return Ok(false);
            }
            _ => return self.check(result, "vkQueuePresentKHR").map(|()| false),
        }
        // SAFETY: as at `window`.
        unsafe { (self.services().shown)(self.v.owner) }
        Ok(true)
    }
    /// Whether this presentation will signal its fence. It does even when the surface is out of date or lost, not when memory
    /// ran out; a lost device is reported on its own.
    fn follow(&self, at: usize, result: vk::Result) {
        use vk::Result as R;
        let queued = [R::SUCCESS, R::SUBOPTIMAL_KHR, R::ERROR_OUT_OF_DATE_KHR, R::ERROR_SURFACE_LOST_KHR, R::ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT];
        if queued.contains(&result) {
            self.with(|s| {
                s.pictures[at].pending = 1;
                s.fences_submitted += 1;
            });
        } else if ![R::ERROR_OUT_OF_HOST_MEMORY, R::ERROR_OUT_OF_DEVICE_MEMORY, R::ERROR_DEVICE_LOST].contains(&result) {
            self.with(|s| s.fence_errors += 1);
            let result = result.as_raw();
            self.gpu.log(2, &format!("Vulkan present result {result} has no proven enqueued completion fence; no wait on an unsubmitted fence"));
        }
    }
    /// The frame into the window's picture, bars around it if its shape is another, the overlay over it.
    fn draw(&self, cmd: vk::CommandBuffer, target: vk::Image, frame: &Frame) {
        let (gpu, extent) = (&self.gpu, self.with(|s| s.extent));
        let change = |image, from, to| vk::ImageMemoryBarrier2::default().image(image).subresource_range(COLOR).old_layout(from).new_layout(to);
        let start = change(target, Layout::UNDEFINED, Layout::TRANSFER_DST_OPTIMAL)
            .src_stage_mask(Stage::COLOR_ATTACHMENT_OUTPUT | Stage::BOTTOM_OF_PIPE)
            .dst_stage_mask(Stage::ALL_TRANSFER)
            .dst_access_mask(Access::TRANSFER_WRITE);
        let drawn = change(frame.image, Layout::GENERAL, Layout::GENERAL)
            .src_stage_mask(Stage::COLOR_ATTACHMENT_OUTPUT)
            .src_access_mask(Access::COLOR_ATTACHMENT_WRITE)
            .dst_stage_mask(Stage::BLIT)
            .dst_access_mask(Access::TRANSFER_READ);
        gpu.counted_barrier(cmd, &[], &[start, drawn]);

        let all = vk::Rect2D { offset: vk::Offset2D::default(), extent };
        let view = if self.v.keep_aspect != 0 { fit(frame.size, extent) } else { all };
        if view != all {
            let black = vk::ClearColorValue { float32: [0.0, 0.0, 0.0, 1.0] };
            call!(gpu.CmdClearColorImage(cmd, target, Layout::TRANSFER_DST_OPTIMAL, &black, 1, &COLOR));
            let cleared = vk::MemoryBarrier2::default()
                .src_stage_mask(Stage::CLEAR)
                .src_access_mask(Access::TRANSFER_WRITE)
                .dst_stage_mask(Stage::BLIT)
                .dst_access_mask(Access::TRANSFER_WRITE);
            gpu.counted_barrier(cmd, &[cleared], &[]);
        }
        /* the scaler makes only what is seen of the frame, without the bars */
        let (to, mut size) = ([view.extent.width, view.extent.height], frame.size);
        // SAFETY: as at `window`.
        let scaled = unsafe { (self.services().scale)(self.v.owner, frame.image, frame.format, &mut size, &to) };
        let source = if scaled == vk::Image::null() { frame.image } else { scaled };
        if scaled == vk::Image::null() {
            size = frame.size;
        }
        let corner = |x: u32, y: u32, z| vk::Offset3D { x: x as i32, y: y as i32, z };
        let (left, top) = (view.offset.x as u32, view.offset.y as u32);
        let region = vk::ImageBlit {
            src_subresource: COLOR_LAYER,
            src_offsets: [corner(0, 0, 0), corner(size[0], size[1], 1)],
            dst_subresource: COLOR_LAYER,
            dst_offsets: [corner(left, top + to[1], 0), corner(left + to[0], top, 1)],
        };
        let filter = if size == to { vk::Filter::NEAREST } else { vk::Filter::LINEAR };
        call!(gpu.CmdBlitImage(cmd, source, Layout::GENERAL, target, Layout::TRANSFER_DST_OPTIMAL, 1, &region, filter));

        // SAFETY: as at `window`.
        let left = unsafe { (self.services().overlay)(self.v.owner, cmd, target, &view) };
        let (stage, access) = if left == Layout::TRANSFER_DST_OPTIMAL {
            (Stage::ALL_TRANSFER, Access::TRANSFER_WRITE)
        } else {
            (Stage::ALL_COMMANDS, Access::MEMORY_WRITE | Access::MEMORY_READ)
        };
        /* This must be over before the semaphore the presentation waits for is signalled, which every command is: without a
        destination, nothing orders it with the presentation (PRESENT_AFTER_WRITE of the synchronization validation). */
        let end = change(target, left, Layout::PRESENT_SRC_KHR).src_stage_mask(stage).src_access_mask(access).dst_stage_mask(Stage::ALL_COMMANDS);
        gpu.counted_barrier(cmd, &[], &[end]);
    }
}
/// The picture's place in the window.
fn fit(size: [u32; 2], window: vk::Extent2D) -> vk::Rect2D {
    let p = presentation::fit(size, [window.width, window.height]);
    vk::Rect2D { offset: vk::Offset2D { x: p.x as i32, y: p.y as i32 }, extent: vk::Extent2D { width: p.width, height: p.height } }
}

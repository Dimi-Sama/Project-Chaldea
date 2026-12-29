//! Which GPU, and what is asked of it (`vk_device.cpp` is the C++ version).
//!
//! The first dedicated GPU, or the one `FGO_VK_DEVICE` names. What the game's renderer cannot do without is required; the
//! rest is used where it exists, and each part has another way where it does not.
use super::{funcs::Funcs, gpu::call, memory, submit::refused};
use crate::{Status, engine::Diagnostics};
use ash::{ext, khr, nv, qcom, vk};
use std::{
    ffi::{CStr, CString, c_char},
    ptr,
};

/// `fgo_vk_opening` of `vk_backend_rust.cpp`.
#[repr(C)]
pub struct Opening {
    funcs: *const Funcs,
    surface: vk::SurfaceKHR,
    log: Diagnostics,
    /// Adds the temporal upscalers' extensions to a list of `count` names with room for `most`; the new count.
    upscalers: unsafe extern "C" fn(have: *const vk::ExtensionProperties, have_count: u32, names: *mut *const c_char, count: u32, most: u32) -> u32,
    /// The instance has what `VK_EXT_swapchain_maintenance1` needs.
    surface_maintenance: u32,
    zero: u32,
}
/// `fgo_vk_opened`; the structures' `p_next` are null.
#[repr(C)]
#[derive(Default)]
pub struct Opened {
    physical: vk::PhysicalDevice,
    device: vk::Device,
    properties: vk::PhysicalDeviceProperties,
    memory: vk::PhysicalDeviceMemoryProperties,
    core: vk::PhysicalDeviceFeatures,
    core11: vk::PhysicalDeviceVulkan11Features<'static>,
    core12: vk::PhysicalDeviceVulkan12Features<'static>,
    core13: vk::PhysicalDeviceVulkan13Features<'static>,
    family: u32,
    dynamic_blend: bool,
    border_colors: bool,
    float_atomics: bool,
    float_atomic_add: bool,
    byte_indices: bool,
    maintenance5: bool,
    present_fences: bool,
    memory_budget: bool,
    tiles: bool,
}
type Done<T = ()> = Result<T, Status>;

/// Asks how many, then for them.
fn all<T: Default + Clone>(mut ask: impl FnMut(&mut u32, *mut T)) -> Vec<T> {
    let mut count = 0;
    ask(&mut count, ptr::null_mut());
    let mut list = vec![T::default(); count as usize];
    ask(&mut count, list.as_mut_ptr());
    list.truncate(count as usize);
    list
}
pub fn text(chars: &[c_char]) -> String {
    let bytes: Vec<u8> = chars.iter().map(|&c| c as u8).take_while(|&c| c != 0).collect();
    String::from_utf8_lossy(&bytes).into_owned()
}
pub fn setting(name: &str) -> Option<String> {
    std::env::var_os(name).map(|v| v.to_string_lossy().into_owned())
}
/// Major, minor, patch.
pub fn version(v: u32) -> String {
    format!("{}.{}.{}", vk::api_version_major(v), vk::api_version_minor(v), vk::api_version_patch(v))
}
const fn flag(on: bool) -> vk::Bool32 {
    if on { vk::TRUE } else { vk::FALSE }
}

impl Opening {
    fn funcs(&self) -> &Funcs {
        // SAFETY: the device's table, with the instance's functions.
        unsafe { &*self.funcs }
    }
    fn log(&self, severity: u32, message: &str) {
        log(&self.log, severity, message);
    }
    fn unavailable<T>(&self, why: &str) -> Done<T> {
        self.log(3, &format!("Vulkan device unavailable: {why}"));
        Err(Status::Unavailable)
    }
    fn pick(&self, instance: vk::Instance) -> Done<(vk::PhysicalDevice, vk::PhysicalDeviceProperties)> {
        let devices = all(|count, list| _ = call!(self.EnumeratePhysicalDevices(instance, count, list)));
        if devices.is_empty() {
            return self.unavailable("no Vulkan physical device");
        }
        let wanted = setting("FGO_VK_DEVICE").filter(|w| !w.is_empty());
        let number = wanted.as_deref().and_then(|w| w[..w.find(|c: char| !c.is_ascii_digit()).unwrap_or(w.len())].parse().ok());
        let mut picked = None;
        let mut found = Vec::new();
        for (i, &device) in devices.iter().enumerate() {
            let mut p = vk::PhysicalDeviceProperties::default();
            call!(self.GetPhysicalDeviceProperties(device, &mut p));
            let (name, api) = (text(&p.device_name), version(p.api_version));
            let (vendor, model, kind) = (p.vendor_id, p.device_id, p.device_type.as_raw());
            self.log(0, &format!("Vulkan device {i}: {name} (vendor 0x{vendor:04x}, device 0x{model:04x}, API {api}, type {kind})"));
            match &wanted {
                Some(w) if number == Some(i) || name.contains(w.as_str()) => picked = Some(i),
                None if picked.is_none() && p.device_type == vk::PhysicalDeviceType::DISCRETE_GPU => picked = Some(i),
                _ => {}
            }
            found.push((device, p));
        }
        if wanted.is_some() && picked.is_none() {
            return self.unavailable("FGO_VK_DEVICE names no device of this system");
        }
        Ok(found[picked.unwrap_or(0)])
    }
    /// One that draws, computes, times and presents.
    fn family(&self, physical: vk::PhysicalDevice) -> Done<u32> {
        let families = all(|count, list| call!(self.GetPhysicalDeviceQueueFamilyProperties(physical, count, list)));
        let work = vk::QueueFlags::GRAPHICS | vk::QueueFlags::COMPUTE;
        for (i, family) in families.iter().enumerate() {
            let mut presents = vk::FALSE;
            _ = call!(self.GetPhysicalDeviceSurfaceSupportKHR(physical, i as u32, self.surface, &mut presents));
            if family.queue_flags.contains(work) && presents != vk::FALSE && family.timestamp_valid_bits != 0 {
                return Ok(i as u32);
            }
        }
        self.unavailable("no queue family with graphics, compute, timestamps and presentation to the window")
    }

    /// The device, of the instance whose functions are in the table.
    pub fn open(&self, instance: vk::Instance) -> Done<Opened> {
        let (physical, properties) = self.pick(instance)?;
        let mut o = Opened { physical, properties, ..Default::default() };
        call!(self.GetPhysicalDeviceMemoryProperties(physical, &mut o.memory));
        if properties.api_version < vk::API_VERSION_1_3 {
            return self.unavailable("the selected device does not support Vulkan 1.3");
        }
        o.family = self.family(physical)?;
        let extensions = all(|count, list| _ = call!(self.EnumerateDeviceExtensionProperties(physical, ptr::null(), count, list)));
        let has = |name: &CStr| extensions.iter().any(|e| e.extension_name_as_c_str() == Ok(name));
        if !has(khr::swapchain::NAME) {
            return self.unavailable("VK_KHR_swapchain missing");
        }

        /* what it can do */
        let mut can11 = vk::PhysicalDeviceVulkan11Features::default();
        let mut can12 = vk::PhysicalDeviceVulkan12Features::default();
        let mut can13 = vk::PhysicalDeviceVulkan13Features::default();
        let mut can_blend = vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT::default();
        let mut can_border = vk::PhysicalDeviceCustomBorderColorFeaturesEXT::default();
        let mut can_atomics = vk::PhysicalDeviceShaderAtomicFloatFeaturesEXT::default();
        let mut can_bytes = vk::PhysicalDeviceIndexTypeUint8FeaturesEXT::default();
        let mut can_m5 = vk::PhysicalDeviceMaintenance5FeaturesKHR::default();
        let mut can_fences = vk::PhysicalDeviceSwapchainMaintenance1FeaturesEXT::default();
        let mut ask = vk::PhysicalDeviceFeatures2::default().push_next(&mut can11).push_next(&mut can12).push_next(&mut can13);
        if has(ext::extended_dynamic_state3::NAME) {
            ask = ask.push_next(&mut can_blend);
        }
        if has(ext::custom_border_color::NAME) {
            ask = ask.push_next(&mut can_border);
        }
        if has(ext::shader_atomic_float::NAME) {
            ask = ask.push_next(&mut can_atomics);
        }
        if has(ext::index_type_uint8::NAME) {
            ask = ask.push_next(&mut can_bytes);
        }
        if has(khr::maintenance5::NAME) {
            ask = ask.push_next(&mut can_m5);
        }
        if self.surface_maintenance != 0 && has(ext::swapchain_maintenance1::NAME) {
            ask = ask.push_next(&mut can_fences);
        }
        call!(self.GetPhysicalDeviceFeatures2(physical, &mut ask));
        let can = ask.features;
        if let Some((_, name)) = required(&can, &can11, &can12, &can13).iter().find(|(there, _)| *there == vk::FALSE) {
            return self.unavailable(&format!("the device lacks the required feature {name}"));
        }
        /* 16-bit values between the stages are optional even in 1.3; only noted */
        let stages = if can11.storage_input_output16 != 0 { "possible" } else { "not available" };
        let (io, float, int, storage) = (can11.storage_input_output16, can12.shader_float16, can.shader_int16, can11.storage_buffer16_bit_access);
        self.log(1, &format!("Vulkan 16-bit features: storageInputOutput16 {io}, shaderFloat16 {float}, shaderInt16 {int}, storageBuffer16BitAccess {storage} (16-bit stage interfaces {stages})"));

        /* what is asked */
        let pairs = setting("FGO_GLSL_NO_INT64").is_some_and(|v| v.starts_with('1'));
        o.core = core(&can, !pairs, setting("FGO_VK_PASS_STATS").is_some_and(|v| v.starts_with('1')));
        let how = match (o.core.shader_int64, pairs) {
            (vk::TRUE, _) => "native (shaderInt64)",
            (_, true) => "lowered to 32-bit pairs (FGO_GLSL_NO_INT64=1)",
            _ => "lowered to 32-bit pairs (the device has no shaderInt64)",
        };
        self.log(0, &format!("Vulkan shader 64-bit integers: {how}"));
        o.core11 = vk::PhysicalDeviceVulkan11Features::default().shader_draw_parameters(true);
        o.core12 = core12(&can12);
        o.core13 = vk::PhysicalDeviceVulkan13Features {
            dynamic_rendering: vk::TRUE,
            synchronization2: vk::TRUE,
            maintenance4: can13.maintenance4,
            /* the FSR 4 networks for GPUs without 8-bit floats */
            shader_integer_dot_product: can13.shader_integer_dot_product,
            shader_demote_to_helper_invocation: can13.shader_demote_to_helper_invocation,
            /* FSR 2's pipelines of 64 lanes */
            subgroup_size_control: can13.subgroup_size_control,
            compute_full_subgroups: can13.compute_full_subgroups,
            ..Default::default()
        };
        /* `FGO_VK_DISABLE=eds3,border,atomics,uint8` leaves these out, to try the other ways */
        let disabled = setting("FGO_VK_DISABLE").unwrap_or_default();
        if !disabled.is_empty() {
            self.log(1, &format!("FGO_VK_DISABLE={disabled}: optional device features left off for diagnostics"));
        }
        let on = |name: &str| !disabled.contains(name);
        let blend = [
            can_blend.extended_dynamic_state3_color_blend_enable,
            can_blend.extended_dynamic_state3_color_blend_equation,
            can_blend.extended_dynamic_state3_color_write_mask,
        ];
        let (buffer_add, shared_add) = (can_atomics.shader_buffer_float32_atomic_add != 0, can_atomics.shader_shared_float32_atomic_add != 0);
        o.dynamic_blend = on("eds3") && blend.iter().all(|&b| b != 0);
        o.border_colors = on("border") && can_border.custom_border_colors != 0;
        o.float_atomics = on("atomics") && (buffer_add || shared_add);
        o.float_atomic_add = o.float_atomics && buffer_add;
        o.byte_indices = on("uint8") && can_bytes.index_type_uint8 != 0;
        /* A point whose shader gives no size has size 1, as in OpenGL (the game never changes it); undefined without this. */
        o.maintenance5 = can_m5.maintenance5 != 0;
        if !o.maintenance5 {
            self.log(1, "Vulkan: no maintenance5; point draws without a PointSize write keep their undefined size");
        }
        let fences_allowed = setting("FGO_VK_PRESENT_FENCES").as_deref() != Some("0");
        o.present_fences = can_fences.swapchain_maintenance1 != 0 && fences_allowed;
        let fences = match (o.present_fences, fences_allowed) {
            (true, _) => "VK_EXT_swapchain_maintenance1 per-image fences enabled",
            (_, false) => "FGO_VK_PRESENT_FENCES=0 diagnostic control; legacy idle + swapchain-first fallback (presentation completion unproven)",
            _ => "no swapchain maintenance1 feature/dependencies; legacy idle + swapchain-first fallback (presentation completion unproven)",
        };
        self.log((!o.present_fences).into(), &format!("Vulkan present completion: {fences}"));
        o.memory_budget = has(ext::memory_budget::NAME);
        /* the tiles a Qualcomm driver picks, for the pass census */
        o.tiles = setting("FGO_VK_TILE_PROPERTIES").is_some_and(|v| v.starts_with('1')) && has(qcom::tile_properties::NAME);

        o.device = self.create(&o, &can_border, &can_atomics, &extensions)?;
        let yes = |b: bool| if b { "yes" } else { "no" };
        let (buffer, shared, add) = (yes(o.float_atomic_add), yes(o.float_atomics && shared_add), yes(!o.float_atomic_add));
        self.log(
            0,
            &format!(
                "Vulkan float32 atomic add: queried buffer={} shared={}; enabled buffer={buffer} shared={shared}; buffer CAS emulation={add}",
                yes(buffer_add),
                yes(shared_add)
            ),
        );
        Ok(o)
    }
    fn create(
        &self,
        o: &Opened,
        can_border: &vk::PhysicalDeviceCustomBorderColorFeaturesEXT,
        can_atomics: &vk::PhysicalDeviceShaderAtomicFloatFeaturesEXT,
        extensions: &[vk::ExtensionProperties],
    ) -> Done<vk::Device> {
        let mut names = vec![khr::swapchain::NAME.as_ptr()];
        let (mut core11, mut core12, mut core13) = (o.core11, o.core12, o.core13);
        let mut blend = vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT::default()
            .extended_dynamic_state3_color_blend_enable(true)
            .extended_dynamic_state3_color_blend_equation(true)
            .extended_dynamic_state3_color_write_mask(true);
        let mut border = vk::PhysicalDeviceCustomBorderColorFeaturesEXT {
            custom_border_colors: vk::TRUE,
            custom_border_color_without_format: can_border.custom_border_color_without_format,
            ..Default::default()
        };
        let mut atomics = vk::PhysicalDeviceShaderAtomicFloatFeaturesEXT { p_next: ptr::null_mut(), ..*can_atomics };
        let mut bytes = vk::PhysicalDeviceIndexTypeUint8FeaturesEXT::default().index_type_uint8(true);
        let mut m5 = vk::PhysicalDeviceMaintenance5FeaturesKHR::default().maintenance5(true);
        let mut fences = vk::PhysicalDeviceSwapchainMaintenance1FeaturesEXT::default().swapchain_maintenance1(true);
        let mut tiles = vk::PhysicalDeviceTilePropertiesFeaturesQCOM::default().tile_properties(true);
        let mut features = vk::PhysicalDeviceFeatures2::default().features(o.core).push_next(&mut core11).push_next(&mut core12).push_next(&mut core13);
        if o.dynamic_blend {
            names.push(ext::extended_dynamic_state3::NAME.as_ptr());
            features = features.push_next(&mut blend);
        }
        if o.border_colors {
            names.push(ext::custom_border_color::NAME.as_ptr());
            features = features.push_next(&mut border);
        }
        if o.float_atomics {
            names.push(ext::shader_atomic_float::NAME.as_ptr());
            features = features.push_next(&mut atomics);
        }
        if o.byte_indices {
            names.push(ext::index_type_uint8::NAME.as_ptr());
            features = features.push_next(&mut bytes);
        }
        if o.maintenance5 {
            names.push(khr::maintenance5::NAME.as_ptr());
            features = features.push_next(&mut m5);
        }
        if o.present_fences {
            names.push(ext::swapchain_maintenance1::NAME.as_ptr());
            features = features.push_next(&mut fences);
        }
        if o.memory_budget {
            names.push(ext::memory_budget::NAME.as_ptr());
        }
        /* FSR 4's own shaders (vk_upscale_ffx.cpp); the structure of the NVIDIA extension is the same one */
        let derivatives = [c"VK_KHR_compute_shader_derivatives", nv::compute_shader_derivatives::NAME]
            .into_iter()
            .find(|name| extensions.iter().any(|e| e.extension_name_as_c_str() == Ok(*name)));
        let mut linear = vk::PhysicalDeviceComputeShaderDerivativesFeaturesNV::default();
        if let Some(name) = derivatives {
            call!(self.GetPhysicalDeviceFeatures2(o.physical, &mut vk::PhysicalDeviceFeatures2::default().push_next(&mut linear)));
            if linear.compute_derivative_group_linear != 0 {
                names.push(name.as_ptr());
                linear.p_next = ptr::null_mut();
                features = features.push_next(&mut linear);
            }
        }
        if o.tiles {
            names.push(qcom::tile_properties::NAME.as_ptr());
            features = features.push_next(&mut tiles);
        }
        let count = names.len() as u32;
        names.resize(names.len() + 32, ptr::null());
        // SAFETY: C++ writes names that live as long as the program in the room there is.
        let count = unsafe { (self.upscalers)(extensions.as_ptr(), extensions.len() as u32, names.as_mut_ptr(), count, names.len() as u32) };
        names.truncate(count as usize);

        let queues = [vk::DeviceQueueCreateInfo::default().queue_family_index(o.family).queue_priorities(&[1.0])];
        let info = vk::DeviceCreateInfo::default().queue_create_infos(&queues).enabled_extension_names(&names).push_next(&mut features);
        let mut device = vk::Device::null();
        let made = call!(self.CreateDevice(o.physical, &info, ptr::null(), &mut device));
        if made != vk::Result::SUCCESS {
            return Err(refused(&|severity, text| self.log(severity, text), made, "vkCreateDevice"));
        }
        Ok(device)
    }
}
pub fn log(to: &Diagnostics, severity: u32, message: &str) {
    let text = CString::new(message.replace('\0', " ")).unwrap_or_default();
    if let Some(write) = to.write {
        // SAFETY: the callback that came with `user`.
        unsafe { write(to.user, severity, text.as_ptr()) }
    }
}

/// `FGO_VK_REQUIRED_FEATURES` of `vk_required_features.h`, with the names for the player.
fn required(
    can: &vk::PhysicalDeviceFeatures,
    can11: &vk::PhysicalDeviceVulkan11Features,
    can12: &vk::PhysicalDeviceVulkan12Features,
    can13: &vk::PhysicalDeviceVulkan13Features,
) -> [(vk::Bool32, &'static str); 22] {
    [
        (can.texture_compression_bc, "textureCompressionBC"),
        (can.geometry_shader, "geometryShader"),
        (can.tessellation_shader, "tessellationShader"),
        (can.sampler_anisotropy, "samplerAnisotropy"),
        (can.independent_blend, "independentBlend"),
        (can.fragment_stores_and_atomics, "fragmentStoresAndAtomics"),
        (can.vertex_pipeline_stores_and_atomics, "vertexPipelineStoresAndAtomics"),
        (can.shader_storage_image_write_without_format, "shaderStorageImageWriteWithoutFormat"),
        (can.shader_clip_distance, "shaderClipDistance"),
        (can.image_cube_array, "imageCubeArray"),
        (can.shader_image_gather_extended, "shaderImageGatherExtended"),
        (can11.shader_draw_parameters, "shaderDrawParameters"),
        (can12.buffer_device_address, "bufferDeviceAddress"),
        (can12.timeline_semaphore, "timelineSemaphore"),
        (can12.runtime_descriptor_array, "runtimeDescriptorArray"),
        (can12.descriptor_binding_partially_bound, "descriptorBindingPartiallyBound"),
        (can12.descriptor_binding_sampled_image_update_after_bind, "descriptorBindingSampledImageUpdateAfterBind"),
        (can12.shader_sampled_image_array_non_uniform_indexing, "shaderSampledImageArrayNonUniformIndexing"),
        (can12.host_query_reset, "hostQueryReset"),
        (can12.uniform_buffer_standard_layout, "uniformBufferStandardLayout"),
        (can13.dynamic_rendering, "dynamicRendering"),
        (can13.synchronization2, "synchronization2"),
    ]
}
/// The required ones and those there are. Without 64-bit integers the shaders' become pairs (`vk_spirv_int64.h`).
fn core(can: &vk::PhysicalDeviceFeatures, int64: bool, pass_statistics: bool) -> vk::PhysicalDeviceFeatures {
    vk::PhysicalDeviceFeatures {
        texture_compression_bc: vk::TRUE,
        geometry_shader: vk::TRUE,
        tessellation_shader: vk::TRUE,
        sampler_anisotropy: vk::TRUE,
        independent_blend: vk::TRUE,
        fragment_stores_and_atomics: vk::TRUE,
        vertex_pipeline_stores_and_atomics: vk::TRUE,
        shader_storage_image_write_without_format: vk::TRUE,
        shader_clip_distance: vk::TRUE,
        image_cube_array: vk::TRUE,
        shader_image_gather_extended: vk::TRUE,
        shader_int64: flag(int64 && can.shader_int64 != 0),
        shader_int16: can.shader_int16,
        shader_storage_image_read_without_format: can.shader_storage_image_read_without_format,
        shader_storage_image_extended_formats: can.shader_storage_image_extended_formats,
        depth_clamp: can.depth_clamp,
        multi_draw_indirect: can.multi_draw_indirect,
        draw_indirect_first_instance: can.draw_indirect_first_instance,
        dual_src_blend: can.dual_src_blend,
        fill_mode_non_solid: can.fill_mode_non_solid,
        wide_lines: can.wide_lines,
        large_points: can.large_points,
        depth_bounds: can.depth_bounds,
        sample_rate_shading: can.sample_rate_shading,
        occlusion_query_precise: can.occlusion_query_precise,
        pipeline_statistics_query: if pass_statistics { can.pipeline_statistics_query } else { vk::FALSE },
        ..Default::default()
    }
}
fn core12(can: &vk::PhysicalDeviceVulkan12Features) -> vk::PhysicalDeviceVulkan12Features<'static> {
    vk::PhysicalDeviceVulkan12Features {
        buffer_device_address: vk::TRUE,
        timeline_semaphore: vk::TRUE,
        runtime_descriptor_array: vk::TRUE,
        descriptor_binding_partially_bound: vk::TRUE,
        descriptor_binding_sampled_image_update_after_bind: vk::TRUE,
        shader_sampled_image_array_non_uniform_indexing: vk::TRUE,
        host_query_reset: vk::TRUE,
        descriptor_indexing: can.descriptor_indexing,
        shader_float16: can.shader_float16,
        shader_int8: can.shader_int8,
        descriptor_binding_update_unused_while_pending: can.descriptor_binding_update_unused_while_pending,
        storage_buffer8_bit_access: can.storage_buffer8_bit_access,
        scalar_block_layout: can.scalar_block_layout,
        vulkan_memory_model: can.vulkan_memory_model,
        vulkan_memory_model_device_scope: can.vulkan_memory_model_device_scope,
        shader_subgroup_extended_types: can.shader_subgroup_extended_types,
        sampler_mirror_clamp_to_edge: can.sampler_mirror_clamp_to_edge,
        uniform_buffer_standard_layout: can.uniform_buffer_standard_layout,
        shader_output_layer: can.shader_output_layer,
        shader_output_viewport_index: can.shader_output_viewport_index,
        ..Default::default()
    }
}
/// The type of memory for the buffers the game writes: the GPU's own when the CPU sees all of it (resizable BAR, or one
/// memory for both), else the CPU's. `FGO_VK_HOST_BUFFERS=vram|sysmem` decides otherwise.
pub fn host_memory(memory: &vk::PhysicalDeviceMemoryProperties, to: &Diagnostics) -> Option<u32> {
    use vk::MemoryPropertyFlags as Memory;
    let seen = Memory::HOST_VISIBLE | Memory::HOST_COHERENT;
    let both = seen | Memory::DEVICE_LOCAL;
    let direct = memory::kind(memory, u32::MAX, both, both);
    let heaps = &memory.memory_heaps[..memory.memory_heap_count as usize];
    let largest = heaps.iter().filter(|h| h.flags.contains(vk::MemoryHeapFlags::DEVICE_LOCAL)).map(|h| h.size).max().unwrap_or(0);
    let whole = direct.is_some_and(|t| memory.memory_heaps[memory.memory_types[t as usize].heap_index as usize].size >= largest);
    let ours = setting("FGO_VK_HOST_BUFFERS").map_or(whole, |v| v == "vram");
    let direct = direct.filter(|_| ours);
    let place = if direct.is_some() { "device-local mapped" } else { "system" };
    let all = if whole { "yes" } else { "no" };
    log(to, 0, &format!("Vulkan memory: host-visible guest buffers in {place} memory (resizable BAR / unified: {all})"));
    direct.or_else(|| memory::kind(memory, u32::MAX, seen, seen))
}

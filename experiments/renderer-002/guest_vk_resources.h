#ifndef FGO_GUEST_VK_RESOURCES_H
#define FGO_GUEST_VK_RESOURCES_H
#include "graphics.h"
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#include "guest_vk_present.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Private actual-device environment. Enabled features are what VkCreateDevice
   enabled, not merely advertised physical capability. No native handle or
   descriptor identity is returned to the translated guest. Main-owner only. */
typedef struct {
    uint32_t version,api_version,queue_family,timestamp_valid_bits;
    uint32_t surface_width,surface_height;VkFormat surface_color_format;
    VkPresentModeKHR selected_present_mode;uint32_t live_swapchain;
    uint32_t swapchain_width,swapchain_height;VkSurfaceTransformFlagBitsKHR swapchain_transform;
    VkPhysicalDevice physical;VkDevice device;VkQueue queue;
    VkPhysicalDeviceMemoryProperties memory;
    VkPhysicalDeviceProperties properties;
    VkRenderPass default_render_pass;
    VkPhysicalDeviceFeatures enabled_features;
    VkPhysicalDeviceVulkan11Features enabled_features11;
    VkPhysicalDeviceVulkan12Features enabled_features12;
    PFN_vkGetDeviceProcAddr get_device_proc;
    PFN_vkGetPhysicalDeviceFormatProperties get_format_properties;
    void *user;int (*owner_thread)(void *);
    fgo_diagnostics diagnostics;
    fgo_status (*buffer_native)(void *,fgo_device *,fgo_id,VkBuffer *,uint64_t *,VkBufferUsageFlags *);
    /* Before resource mutations/deletion, caller must submit every recording
       command that refers to these resources. Optional callback does that;
       module then waits actual queue completion. No pending work is fabricated. */
    fgo_status (*flush_recording)(void *);
    /* Optional owned lifetime provider; NULL delegates to fgo_resource_release.
       Owner-only, no reentry: only decrement the core reference. It must not
       collect/drain/destroy native payloads, because the native VkBufferView is
       destroyed immediately after this returns. Failure consumes nothing.
       No native/guest injection. */
    fgo_status (*release_buffer)(void *,fgo_device *,fgo_id);
    /* Private real default-color presentation. Dedicated native slot, separate
       from owned packets/frame serials; borrowed source owner lives until a
       successful present_close. Capture returns GPU-source RGBA top-left,
       not swapchain/frontbuffer readback. No native handles reach the guest. */
    fgo_status (*present_open)(void *,PFN_vkGetDeviceProcAddr,void **);
    fgo_status (*present_source)(void *,const struct fgo_vk_guest_texture *);
    fgo_status (*present_capture)(void *,uint8_t *,uint64_t);
    fgo_status (*present_stats)(void *,fgo_vk_guest_present_stats *);
    fgo_status (*present_close)(void *,fgo_vk_guest_present_stats *);
} fgo_vk_guest_environment;
typedef struct fgo_vk_guest_resources fgo_vk_guest_resources;
typedef struct {
    uint64_t calls,unavailable,errors;
    uint64_t textures_created,images_allocated,views_created,buffer_views_created;
    uint64_t samplers_created,targets_created,framebuffers_created;
    uint64_t uploads,uploaded_bytes,copies,clears,barriers,submissions;
    uint64_t textures_live,samplers_live,targets_live,images_released,views_released;
    uint64_t native_samplers_created,native_samplers_released,framebuffers_released;
    uint64_t device_memories_allocated,device_memories_released,depth_targets;
    uint64_t pairs_created,pairs_resident,buffer_views_released;
    uint64_t default_color_created,default_color_released,default_color_clears;
} fgo_vk_guest_resource_stats;
typedef struct fgo_vk_guest_texture {
    VkImage image;VkImageView view;VkBufferView buffer_view;VkFormat format;
    VkImageLayout layout;VkImageAspectFlags aspect;
    uint32_t width,height,depth,levels,layers,target;
    VkSampler default_sampler;
    VkImageUsageFlags usage;
} fgo_vk_guest_texture;
typedef struct {
    VkRenderPass render_pass;VkFramebuffer framebuffer;
    uint32_t width,height,layers,color_count,has_depth;
    VkFormat color_formats[3],depth_format;
    VkImageAspectFlags depth_aspect; VkImage depth_image;
    VkImage color_images[3];
} fgo_vk_guest_target;
typedef struct {
    VkImage image;VkImageView view;VkFormat format;VkImageLayout layout;
    uint32_t access,level,layer,layered;
} fgo_vk_guest_image_binding;
fgo_status fgo_vk2_guest_environment(void *backend,fgo_vk_guest_environment *);
fgo_status fgo_vk_guest_resources_open(const fgo_vk_guest_environment *,fgo_device *,fgo_vk_guest_resources **);
/* GL-vocabulary slots are the actual fgo_stream_args guest calling order.
   Handled=0 means another stream subsystem owns the command; no success result
   is supplied. Handled=1 with UNAVAILABLE means an explicit unsupported case. */
fgo_status fgo_vk_guest_resources_call(fgo_vk_guest_resources *,const char *,const fgo_stream_args *,uint64_t *,uint32_t *handled);
fgo_status fgo_vk_guest_resources_stats(fgo_vk_guest_resources *,fgo_vk_guest_resource_stats *);
fgo_status fgo_vk_guest_resources_texture(fgo_vk_guest_resources *,uint32_t,fgo_vk_guest_texture *);
fgo_status fgo_vk_guest_resources_sampler(fgo_vk_guest_resources *,uint32_t,VkSampler *);
/* Private native sampler proof for actual descriptor execution. The handle
   must still belong to this owner; no guest-facing native handle conversion. */
fgo_status fgo_vk_guest_resources_sampler_state(fgo_vk_guest_resources *,VkSampler,uint32_t *compare_enabled,uint32_t *linear_filter);
fgo_status fgo_vk_guest_resources_target(fgo_vk_guest_resources *,uint32_t,fgo_vk_guest_target *);
/* Actual full-target clear after caller proves masks/scissor. buffer is the
   reached GL COLOR/DEPTH/DEPTH_STENCIL selector; values are owned snapshots. */
fgo_status fgo_vk_guest_resources_clear_target(fgo_vk_guest_resources *,uint32_t target,uint32_t buffer,uint32_t drawbuffer,const float values[4],uint32_t stencil);
/* Number of draw buffers the named target currently selects (0..3). */
fgo_status fgo_vk_guest_resources_target_draw_count(fgo_vk_guest_resources *,uint32_t target,uint32_t *count);
/* Reached default COLOR-only clear. Private RGBA8 backing at the configured
   surface dimensions; no guest texture name, depth buffer, draw or presentation.
   Caller excludes other conversion/discard state; partial masks/scissor reject. */
fgo_status fgo_vk_guest_resources_clear_default(fgo_vk_guest_resources *,uint32_t mask,uint32_t color_mask,uint32_t scissor_enabled,const float color[4]);
/* Private owned-fixture native snapshot; unavailable before completed clear.
   Its handles never cross the guest stream or create a logical texture name. */
fgo_status fgo_vk_guest_resources_default_color(fgo_vk_guest_resources *,fgo_vk_guest_texture *);
/* Already initialized real default RGBA8 color-only target; creates no image,
   texture/FBO name or default depth/stencil when unavailable. */
fgo_status fgo_vk_guest_resources_default_target(fgo_vk_guest_resources *,fgo_vk_guest_target *);
fgo_status fgo_vk_guest_resources_binding(fgo_vk_guest_resources *,uint32_t unit,uint32_t texture_target,uint32_t *texture,uint32_t *sampler);
fgo_status fgo_vk_guest_resources_image_binding(fgo_vk_guest_resources *,uint32_t unit,fgo_vk_guest_image_binding *);
/* Device/queue failure retains ownership. Successful close consumes the service. */
fgo_status fgo_vk_guest_resources_close(fgo_vk_guest_resources *);
fgo_status fgo_vk_guest_resources_close_report(fgo_vk_guest_resources *,fgo_vk_guest_resource_stats *);
/* Proven BOOT-R3 producer/consumer: stable opaque combined tuple identity,
   full64 preservation; never a Vk handle/address. Lookup requires residency. */
fgo_status fgo_vk_guest_resources_handle(fgo_vk_guest_resources *,uint64_t token,fgo_vk_guest_texture *,VkSampler *,uint32_t *descriptor_slot);
/* Read-only logical pair identity for private descriptor evidence. Requires
   the same live resident tuple; returns no Vk handle or GPU address. */
fgo_status fgo_vk_guest_resources_handle_identity(fgo_vk_guest_resources *,uint64_t token,uint32_t *texture_name,uint32_t *sampler_name);
#ifdef __cplusplus
}
#endif
#endif

/* Vulkan renderer of the original game: private interface between the device backend (vk_backend.cpp)
 * and the guest command executor (vk_gl.cpp). Never included by portable public headers.
 *
 * Ownership: one device per process; every object here belongs to the device owner thread (the guest's main thread,
 * which issues the image's GL commands). Recording is in command order: guest buffer updates, copies, clears and draws are
 * recorded into one open command buffer and submitted at the frame boundary (or earlier at a fence, a finish or when a
 * transient resource runs out). Completion is tracked with one timeline semaphore (serials); resources referenced by
 * submitted work are destroyed only after their serial completed. */
#ifndef FGO_VK_INTERNAL_H
#define FGO_VK_INTERNAL_H
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <stdarg.h>
#define VK_NO_PROTOTYPES
#ifdef _WIN32
#define VK_USE_PLATFORM_WIN32_KHR 1
#endif
#include <vulkan/vulkan.h>
#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <functional>
#include <mutex>
#include <map>
#include <string>
#include <vector>
extern "C" {
#include "backend.h"
}
#include "vk_window.h"
#include "fgo_host.h"
#include "host_cpu.h"
#if !FGO_HOST_X86
#define __rdtsc() fgo_cycle_counter() /* measurement-only timings (FGO_VK_CALL_TIMING) */
#elif !defined(_WIN32)
#include <x86intrin.h>
#endif

#define FGO_VK_INSTANCE_FUNCTIONS(X) \
 X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceQueueFamilyProperties) X(GetPhysicalDeviceMemoryProperties) \
 X(GetPhysicalDeviceFormatProperties) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceProperties2) X(GetPhysicalDeviceFeatures2) \
 X(GetPhysicalDeviceMemoryProperties2) X(EnumerateDeviceExtensionProperties) X(GetPhysicalDeviceImageFormatProperties) \
 X(GetPhysicalDeviceSurfaceSupportKHR) X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(GetPhysicalDeviceSurfaceFormatsKHR) \
 X(GetPhysicalDeviceSurfacePresentModesKHR) X(DestroySurfaceKHR) X(CreateDevice) X(GetDeviceProcAddr)
#define FGO_VK_DEVICE_FUNCTIONS(X) \
 X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle) X(QueueSubmit2) X(QueueWaitIdle) \
 X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR) \
 X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) \
 X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(GetFenceStatus) \
 X(CreateSemaphore) X(DestroySemaphore) X(WaitSemaphores) X(GetSemaphoreCounterValue) \
 X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(GetBufferDeviceAddress) \
 X(AllocateMemory) X(FreeMemory) X(MapMemory) X(UnmapMemory) X(FlushMappedMemoryRanges) X(InvalidateMappedMemoryRanges) \
 X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) \
 X(CreateBufferView) X(DestroyBufferView) X(CreateSampler) X(DestroySampler) \
 X(CreateShaderModule) X(DestroyShaderModule) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
 X(CreateGraphicsPipelines) X(CreateComputePipelines) X(DestroyPipeline) X(CreatePipelineCache) X(DestroyPipelineCache) X(GetPipelineCacheData) \
 X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(ResetDescriptorPool) \
 X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CreateQueryPool) X(DestroyQueryPool) X(ResetQueryPool) X(GetQueryPoolResults) \
 X(CmdPipelineBarrier2) X(CmdCopyBuffer) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdCopyImage) X(CmdBlitImage) \
 X(CmdClearColorImage) X(CmdClearDepthStencilImage) X(CmdClearAttachments) X(CmdFillBuffer) X(CmdUpdateBuffer) \
 X(CmdBeginRendering) X(CmdEndRendering) X(CmdBindPipeline) X(CmdBindVertexBuffers2) X(CmdBindIndexBuffer) X(CmdBindDescriptorSets) \
 X(CmdPushConstants) X(CmdSetViewport) X(CmdSetScissor) X(CmdSetCullMode) X(CmdSetFrontFace) X(CmdSetPrimitiveTopology) \
 X(CmdSetDepthTestEnable) X(CmdSetDepthWriteEnable) X(CmdSetDepthCompareOp) X(CmdSetStencilTestEnable) X(CmdSetStencilOp) \
 X(CmdSetStencilCompareMask) X(CmdSetStencilWriteMask) X(CmdSetStencilReference) X(CmdSetPrimitiveRestartEnable) \
 X(CmdSetRasterizerDiscardEnable) X(CmdSetDepthBiasEnable) X(CmdSetLineWidth) X(CmdSetBlendConstants) X(CmdSetDepthBounds) \
 X(CmdSetDepthBoundsTestEnable) \
 X(CmdDraw) X(CmdDrawIndexed) X(CmdDispatch) X(CmdWriteTimestamp2) X(CmdBeginQuery) X(CmdEndQuery) X(CmdResetQueryPool)

namespace fgovk {
struct Funcs {
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr=nullptr; PFN_vkCreateInstance CreateInstance=nullptr;
    PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties=nullptr;
#define FGO_VK_DECLARE(name) PFN_vk##name name=nullptr;
    FGO_VK_INSTANCE_FUNCTIONS(FGO_VK_DECLARE) FGO_VK_DEVICE_FUNCTIONS(FGO_VK_DECLARE)
#undef FGO_VK_DECLARE
    /* optional (VK_EXT_extended_dynamic_state3) */
    PFN_vkCmdSetColorBlendEnableEXT CmdSetColorBlendEnableEXT=nullptr;
    PFN_vkCmdSetColorBlendEquationEXT CmdSetColorBlendEquationEXT=nullptr;
    PFN_vkCmdSetColorWriteMaskEXT CmdSetColorWriteMaskEXT=nullptr;
};

/* ---- memory */
struct MemBlock;struct Memory;struct Instance;
struct Allocation { MemBlock *block=nullptr; VkDeviceMemory memory=VK_NULL_HANDLE; uint64_t offset=0,size=0; void *mapped=nullptr; };
struct MemBlock { VkDeviceMemory memory=VK_NULL_HANDLE; uint64_t size=0; uint32_t type=0,pool=0; void *mapped=nullptr; bool dedicated=false,device_address=false;
                  std::map<uint64_t,uint64_t> free_ranges; uint64_t used=0; };
enum MemPool { POOL_BUFFER=0, POOL_IMAGE=1, POOL_COUNT=2 };

/* ---- guest buffers (portable resources of graphics.h, created by the image's buffer creator) */
struct Buffer {
    VkBuffer handle=VK_NULL_HANDLE; Allocation mem; uint64_t size=0; uint64_t address=0;
    bool host_visible=false;
    /* No command and no shader address can refer to it yet: written directly. Cleared by the first address query or
       binding (the GPU can only reach a buffer through one of those). */
    bool fresh=true;
    uint64_t serial=0; /* which buffer it is: never given twice, unlike its address, its name or its handle */
};

/* ---- one host-visible ring for staging uploads and per-draw uniform data */
struct RingChunk { VkBuffer handle=VK_NULL_HANDLE; Allocation mem; uint64_t size=0,used=0,serial=0; uint64_t cycle=1;
                   uint32_t retiring=0; /* full: migrate later cached uploads instead of extending this chunk forever */ uint32_t zero=0; };
/* The chunks in use order (vk_ring.cpp, or Rust: src/runtime-rs/src/vulkan/ring.rs has this layout). */
struct Ring {
    static const uint32_t MOST=64;
    RingChunk chunks[MOST]; uint32_t count=0,current=0; uint64_t epoch=1; /* changes whenever allocation moves to another chunk */
    size_t size()const{return count;} bool empty()const{return !count;}
    RingChunk &operator[](size_t i){return chunks[i];} RingChunk *begin(){return chunks;} RingChunk *end(){return chunks+count;}
    void resize(size_t n){count=(uint32_t)n;}
    void insert(uint32_t at,const RingChunk &c){for(uint32_t i=count++;i>at;--i)chunks[i]=chunks[i-1];chunks[at]=c;} /* fewer than MOST */
};

/* ---- command buffers taking turns, and what the GPU has completed (vk_submit.cpp, or Rust: submit.rs has this layout) */
struct Submissions {
    struct Context { VkCommandPool pool=VK_NULL_HANDLE; VkCommandBuffer cmd=VK_NULL_HANDLE; uint64_t serial=0,timed=0; /* serial of its unread timestamps, 0 = none */ };
    struct Span { uint64_t serial=0,ns=0; };
    VkSemaphore timeline=VK_NULL_HANDLE; uint64_t serial=0 /* last submitted */, completed=0;
    Context contexts[8]; uint32_t count=0,next=0;
    VkCommandBuffer open_cmd=VK_NULL_HANDLE; /* being recorded; null when none */ uint64_t open_serial=0; uint32_t open=0,timing=0;
    /* GPU busy time (the portable dynamic resolution's input): a timestamp pair per context, written when its command buffer
       opens and just before it is submitted. The completed spans, summed per frame by the stream (vk_gl.cpp), leave out the
       GPU's idle time between submissions, which a first-to-last timestamp span of a CPU-bound frame contains. */
    VkQueryPool timestamps=VK_NULL_HANDLE; Span spans[264]; uint32_t span_count=0,zero=0; /* completed submissions, in serial order */
    uint64_t submitted=0,waits=0,wait_ns=0; void *deferred=nullptr; /* Rust's */
};

/* ---- the window's pictures (vk_swapchain.cpp, or Rust: swapchain.rs has this layout) */
struct Swapchain {
    static constexpr uint32_t MOST=16;
    /* EXT_swapchain_maintenance1 fences (`shown`, null without) cover presentation's semaphore/payload references, which a
       device/queue idle wait does not cover; never reset/reused until the previous present's one completed. */
    struct Picture { VkImage image=VK_NULL_HANDLE; VkSemaphore ready=VK_NULL_HANDLE; VkFence shown=VK_NULL_HANDLE; uint32_t pending=0,zero=0; };
    struct Acquisition { VkSemaphore semaphore=VK_NULL_HANDLE; uint64_t serial=0; /* queue submission that consumed it */ };
    VkSurfaceKHR surface=VK_NULL_HANDLE; VkSwapchainKHR handle=VK_NULL_HANDLE; VkFormat format=VK_FORMAT_UNDEFINED; VkExtent2D extent{};
    VkImageUsageFlags usage=0; VkPresentModeKHR mode=VK_PRESENT_MODE_FIFO_KHR; uint32_t count=0 /* pictures; acquisitions: one more */,next=0;
    uint32_t generation=0; /* the window's surface generation this surface belongs to (VkWindow::surface_generation) */
    bool dirty=false,lost=false /* the surface */,rotated=false /* identity pre-transform over a rotated surface: Android reports every present as SUBOPTIMAL for that alone */,fences=false;
    uint32_t zero=0; Picture pictures[MOST]; Acquisition acquisitions[MOST+1];
    uint64_t presented=0,made=0,renewals=0,fences_submitted=0,fences_done=0,fence_errors=0;
};

struct Device;
/* The guest stream executor (vk_gl.cpp). */
struct GLExec;
GLExec *gl_open(Device *,fgo_device *,const char *capture_dir);
void gl_close(GLExec *);
fgo_status gl_call(GLExec *,const char *name,const fgo_stream_args *,uint64_t *result);
fgo_status gl_present(GLExec *);
void gl_stats(GLExec *,fgo_stream_stats *);
uint64_t gl_completed_presents(GLExec *);

struct Recorder;struct Scaler;struct AsyncStream;struct Overlay;
/* the guest stream's thread (vk_async.cpp): `call` is gl_call. A failed command's name is given once. */
typedef fgo_status (*StreamCall)(GLExec *,const char *name,const fgo_stream_args *,uint64_t *result);
struct StreamCounts { uint64_t deferred,payload_bytes,drains,drain_waits,drain_ns,full_waits; };
void vk_stream_start(Device *,GLExec *,StreamCall call,size_t ring_bytes);
int vk_stream_defer(Device *,const char *name,const fgo_stream_args *); /* the guest thread; 0: call it now */
void vk_stream_drain(Device *);                                         /* the guest thread */
bool vk_stream_on_thread(Device *);
void vk_stream_presented(Device *,GLExec *); /* an image was presented, the queue is empty */
fgo_status vk_stream_failure(Device *,const char **name);               /* after a drain */
void vk_stream_stop(Device *,StreamCounts *);
struct Device {
    Swapchain swap; uint64_t &present_count=swap.presented;
    Scaler *scaler=nullptr; /* presentation scaler (vk_scale.cpp) */
    Overlay *overlay=nullptr; VkExtent2D overlay_view{}; /* in-game overlay compositor (vk_overlay.cpp); content rectangle of the last present */
    VkImageUsageFlags &swap_usage=swap.usage; std::string capture_dir; /* swapchain image usage; the stream's capture directory */
    bool has_maintenance5=false,has_tiles=false;
    void *tile_properties=nullptr; /* FGO_VK_TILE_PROPERTIES=1 (diagnostic): vkGetDynamicRenderingTilePropertiesQCOM */
    bool scaled_presentation=false; /* the backend scales its fixed render target into measured window pixels */
    bool preserve_aspect=false; /* SDL: same letterbox rectangle for presentation and pointer coordinates */
    Recorder *rec=nullptr; /* FGO_VK_THREADED_RECORD=1: the command recording thread (vk_recorder.cpp) */
    AsyncStream *async=nullptr; /* FGO_VK_ASYNC_STREAM=1: the guest stream executed on its own thread (vk_async.h) */
    fgo_device_desc desc; fgo_diagnostics log; VkWindow *win=nullptr; /* vk_window.h */ uint32_t owner=0; uint32_t surface_close_requested=0;
    void *library=nullptr; /* the Vulkan loader when this module loaded it (Win32 window) */ Funcs fn;
    VkInstance instance=VK_NULL_HANDLE; VkPhysicalDevice physical=VK_NULL_HANDLE; VkDevice device=VK_NULL_HANDLE;
    VkQueue queue=VK_NULL_HANDLE; uint32_t queue_family=0;
    VkPhysicalDeviceProperties props{}; VkPhysicalDeviceMemoryProperties memory{};
    VkPhysicalDeviceVulkan12Features f12{}; VkPhysicalDeviceVulkan11Features f11{}; VkPhysicalDeviceVulkan13Features f13{}; VkPhysicalDeviceFeatures f10{};
    /* optional capabilities actually enabled */
    bool has_eds3=false, has_vertex_input_dynamic=false, has_depth_clip_control=false, has_custom_border=false, has_atomic_float=false,
         has_memory_budget=false, has_index_uint8=false, float_atomic_add=false;
    bool has_surface_maintenance1=false,&has_present_fences=swap.fences;
    uint32_t subgroup_size=32;
    std::string device_name, driver_info;
    /* memory */
    std::vector<MemBlock*> blocks[POOL_COUNT]; /* vk_memory.cpp */ struct Memory *heap=nullptr; /* the Rust one instead */
    int host_buffer_type=-1, device_buffer_type=-1, staging_type=-1;
    uint64_t allocated_bytes=0, allocation_count=0, allocated_high_water=0;
    /* submission */
    Submissions sub; VkSemaphore &timeline=sub.timeline; uint64_t &serial=sub.serial /* last submitted */, &completed=sub.completed;
    std::vector<std::pair<uint64_t,std::function<void()>>> deferred; /* destroyed once serial completed (vk_submit.cpp; Rust has its own list) */
    Ring ring; uint32_t &ring_current=ring.current; uint64_t &ring_epoch=ring.epoch;
    uint64_t &submissions=sub.submitted, &waits=sub.waits, &wait_ns=sub.wait_ns, barriers=0;
    /* FGO_VK_CALL_TIMING=1: CPU time of the calling thread inside the driver, by group (vk_backend.cpp) */
    bool call_timing=false;
    uint64_t buffer_epoch=1; /* incremented whenever a guest buffer is released (address range caches) */
    /* validation (FGO_VK_VALIDATION=1 | sync): messages of the Khronos layer, counted by message id */
    bool validation=false; VkDebugUtilsMessengerEXT messenger=VK_NULL_HANDLE; std::mutex validation_mutex;
    struct Instance *kept=nullptr; /* the Rust instance's messages and names */
    std::string active_layers; /* the layer libraries loaded in this process after vkCreateInstance (evidence, see vk_backend.cpp) */
    std::string overlay_hooks; /* known overlay/capture hook libraries injected into the process (vk_backend.cpp) */
    std::string shutdown_dump_path; /* optional private self-process minidump, never uploaded */
    uint64_t validation_errors=0, validation_warnings=0, validation_logged=0; std::map<std::string,uint64_t> validation_ids;
    /* swapchain */
    VkSurfaceKHR &surface=swap.surface; VkSwapchainKHR &swapchain=swap.handle; VkFormat &swap_format=swap.format; VkExtent2D &swap_extent=swap.extent;
    uint64_t &present_fence_submissions=swap.fences_submitted,&present_fence_completions=swap.fences_done,&present_fence_errors=swap.fence_errors;
    uint32_t &acquire_next=swap.next; VkPresentModeKHR &present_mode=swap.mode; bool &swap_dirty=swap.dirty; uint64_t &swap_recreations=swap.made;
    uint32_t &surface_generation=swap.generation; bool &surface_lost=swap.lost; uint64_t &surface_renewals=swap.renewals; bool &transform_mismatch=swap.rotated;
    /* owned semantic display (boot_display): render targets of fgo_texture_create; frames are cancelled or clear-only */
    GLExec *stream=nullptr;
};

/* backend services used by the executor */
fgo_status vk_result(Device *,VkResult,const char *operation);
bool vk_allocate(Device *,uint32_t pool,VkMemoryRequirements req,int type,Allocation *out,bool device_address);
void vk_free(Device *,Allocation &);
bool vk_memory_has_address(Device *,const Allocation &); /* allocated for buffers with a device address */
uint64_t vk_memory_release(Device *); /* every block, at the end; the bytes that were still in use */
int vk_memory_type(Device *,uint32_t bits,VkMemoryPropertyFlags required,VkMemoryPropertyFlags preferred);
VkCommandBuffer vk_cmd(Device *);                 /* the open command buffer (opened on demand) */
uint64_t vk_recording_serial(Device *);           /* serial the open command buffer will signal */
fgo_status vk_submit(Device *,VkSemaphore wait_binary,VkSemaphore signal_binary); /* closes and submits the open buffer (if any) */
void vk_busy_collect(Device *);                   /* reads the completed contexts' GPU busy spans */
uint32_t vk_busy_take(Device *,uint64_t serial,uint64_t *ns); /* how many spans up to this serial, and their sum; they are gone */
fgo_status vk_submissions_start(Device *);void vk_submissions_release(Device *);
fgo_status vk_device_open(Device *);int vk_device_host_memory(Device *); /* vk_device.cpp or Rust */
/* the instance (vk_instance.cpp or Rust): the loader, the instance with its functions, the validation layer */
fgo_status vk_instance_open(Device *);void vk_instance_close(Device *); /* with the surface */
const char *vk_device_functions(Device *); /* fills Device::fn from the device; the name, without vk, of the first it lacks */
void vk_note_hooks(Device *);              /* logs the overlay and capture libraries when they changed */
/* diagnostics (vk_diagnostics.cpp or Rust) */
void vk_time_calls(Device *);void vk_track_objects(Device *);void vk_report_objects(Device *);void vk_device_destroy(Device *);
/* the guest's buffers (vk_buffers.cpp or Rust); FGO_INVALID outside their bytes */
fgo_status vk_buffer_create(Device *,uint64_t bytes,bool cpu_visible,Buffer *out);
fgo_status vk_buffer_write(Device *,Buffer *,uint64_t offset,const void *in,uint64_t bytes);
fgo_status vk_buffer_copy(Device *,Buffer *from,uint64_t from_offset,Buffer *to,uint64_t to_offset,uint64_t bytes);
fgo_status vk_buffer_read(Device *,Buffer *,uint64_t offset,void *out,uint64_t bytes);
uint64_t vk_buffer_address(Device *,Buffer *); /* 0: the driver has none */
size_t vk_deferred_count(Device *);void vk_run_deferred(Device *); /* device idle: all of it */
void vk_poll(Device *);                           /* refresh `completed`, run deferred destructions */
fgo_status vk_wait(Device *,uint64_t serial,uint64_t timeout_ns,bool *timed_out);
bool vk_scaler_init(Device *,const char *capture_dir);void vk_scaler_after_submit(Device *);void vk_scaler_destroy(Device *);
VkImage vk_scaler_scale(Device *,VkImage src,VkFormat fmt,uint32_t w,uint32_t h,uint32_t target_w,uint32_t target_h,uint32_t *out_w,uint32_t *out_h);
bool vk_recorder_start(Device *,bool inline_mode);void vk_recorder_stop(Device *);void vk_recorder_flush(Device *);void vk_recorder_wait_submitted(Device *,uint64_t serial);
VkResult vk_recorder_failure(Device *);void vk_recorder_begin(Device *,VkCommandPool,VkCommandBuffer);
void vk_recorder_submit(Device *,VkCommandBuffer,uint64_t serial,VkSemaphore wait_binary,VkSemaphore signal_binary);
void vk_defer(Device *,std::function<void()> destroy); /* after everything recorded so far has completed */
/* a debug name for validation messages (only with FGO_VK_VALIDATION; otherwise nothing) */
void vk_name(Device *,VkObjectType,uint64_t handle,const char *name);
void vk_drain_deferred(Device *); /* device idle: every deferred destruction runs now (stream close, shutdown) */
/* ring space (host visible, persistently mapped, usable as transfer source, uniform and storage buffer) */
bool vk_ring_alloc(Device *,uint64_t bytes,uint64_t alignment,VkBuffer *buffer,uint64_t *offset,void **mapped);
bool vk_ring_start(Device *);void vk_ring_release(Device *);
Buffer *vk_buffer_of(Device *,fgo_device *,fgo_id);
/* the executor brackets recording outside a render pass (copies, clears, barriers) */
using EndRenderingFn=void(*)(GLExec *);
void vk_set_end_rendering(Device *,EndRenderingFn);
void vk_end_rendering(Device *);
void vk_barrier(Device *,VkPipelineStageFlags2 src,VkAccessFlags2 src_access,VkPipelineStageFlags2 dst,VkAccessFlags2 dst_access);
fgo_status vk_swapchain_create(Device *);fgo_status vk_swapchain_destroy(Device *,bool shutdown); /* shutdown: whatever the driver says */
fgo_status vk_swapchain_present(Device *,VkImage,VkFormat,uint32_t w,uint32_t h,bool *presented);
void vk_swapchain_made(Device *,uint32_t window_w,uint32_t window_h); /* reported by both, once it is made */
/* swapchain presentation of a finished frame image (rows flipped from the guest's bottom-left origin) */
fgo_status vk_present_image(Device *,VkImage image,VkFormat format,uint32_t width,uint32_t height,bool *presented);
/* in-game overlay (vk_overlay.cpp) */
fgo_status vk_overlay_set(Device *,const fgo_overlay_frame *,fgo_overlay_target *);
VkImageLayout vk_overlay_draw(Device *,VkCommandBuffer,VkImage dst,int32_t x,int32_t y,uint32_t w,uint32_t h);
bool vk_overlay_wants_capture(Device *,uint64_t present);
VkImageLayout vk_overlay_capture(Device *,VkCommandBuffer,VkImage dst,VkImageLayout layout,uint64_t present);
void vk_overlay_after_present(Device *,const char *dir);void vk_overlay_swapchain_released(Device *);void vk_overlay_destroy(Device *);
}
#endif

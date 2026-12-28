#ifndef FGO_GRAPHICS_H
#define FGO_GRAPHICS_H
#include "portable.h"
#include "host_input.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct fgo_device fgo_device;
typedef uint32_t fgo_id;
enum { FGO_ARENA_VERTEX=0, FGO_ARENA_UNIFORM=1, FGO_FRAME_SLOTS=3 };
enum { FGO_FORMAT_RGBA8_UNORM=1, FGO_FORMAT_RGBA8_SRGB, FGO_FORMAT_R8_UNORM,
       FGO_FORMAT_RG8_UNORM, FGO_FORMAT_R16_FLOAT, FGO_FORMAT_RG16_FLOAT,
       FGO_FORMAT_RGBA16_FLOAT, FGO_FORMAT_R32_FLOAT, FGO_FORMAT_RGBA32_FLOAT,
       FGO_FORMAT_D24_UNORM, FGO_FORMAT_D24S8, FGO_FORMAT_D32_FLOAT, FGO_FORMAT_D32S8,
       FGO_FORMAT_BC1_RGB, FGO_FORMAT_BC3_RGBA, FGO_FORMAT_BC4_UNORM, FGO_FORMAT_BC5_UNORM,
       FGO_FORMAT_BC7_RGBA, FGO_FORMAT_F32_1, FGO_FORMAT_F32_2, FGO_FORMAT_F32_3,
       FGO_FORMAT_F32_4, FGO_FORMAT_U8_4_NORM, FGO_FORMAT_INDEX_U16, FGO_FORMAT_INDEX_U32 };
enum { FGO_FILTER_NEAREST=1, FGO_FILTER_LINEAR=2, FGO_WRAP_CLAMP=1 };
enum { FGO_PRIMITIVE_TRIANGLES=1 };
typedef struct { fgo_id resource; uint32_t stride; uint64_t offset, length, generation; } fgo_buffer_view;
enum { FGO_BUFFER_USAGE_VERTEX=1,FGO_BUFFER_USAGE_INDEX=2,FGO_BUFFER_USAGE_UNIFORM=4,FGO_BUFFER_USAGE_STORAGE=8,FGO_BUFFER_USAGE_TRANSFER=16,
       /* Buffer takes part in the device's resource address space (see fgo_buffer_address). */
       FGO_BUFFER_USAGE_ADDRESSABLE=32 };
enum { FGO_RESIDENT_NONE=0,FGO_RESIDENT_READ=1,FGO_RESIDENT_WRITE=2,FGO_RESIDENT_READ_WRITE=3 };
typedef struct { uint64_t address,bytes,generation; uint32_t resident; } fgo_buffer_address_info;
typedef struct { uint64_t bytes; uint32_t usage,cpu_visible; } fgo_buffer_desc;
typedef struct { uint64_t bytes; uint32_t usage,cpu_visible,mapped,gpu_busy; } fgo_buffer_info;
/* Row zero is sampled at v=0. For targets this means the captured top row.
   Geometry decides how those UVs are placed on screen; native orientation is private. */
typedef struct { uint32_t width,height,format,render_target; const uint8_t *rgba; uint64_t byte_count; } fgo_texture_desc;
typedef struct { uint32_t filter,wrap; } fgo_sampler_desc;
/* An owned logical draw, not the original 0x78-byte command layout.
   002 supports three views of one interleaved 24-byte vertex: xyz, uv, RGBA8.
   GPU addresses, GL names, bindless handles and original pass IDs are absent. */
typedef struct {
    uint32_t index_count,instance_count,index_format,first_index,primitive;
    fgo_buffer_view indices,vertices[3],uniform;
    uint32_t stream_count;
    fgo_id texture_sampler;
    uint32_t blend,depth_test,depth_write,cull_back;
} fgo_draw;
typedef struct { fgo_id target; float clear_rgba[4], clear_depth; } fgo_pass;
typedef struct { float x,y,z,u,v; uint8_t rgba[4]; } fgo_semantic_vertex;
typedef struct { float rgba[4]; } fgo_draw_uniform;
typedef void (*fgo_capture_fn)(void *,uint64_t frame,const uint8_t *rgba,uint64_t bytes);
typedef struct {
    uint32_t width,height;
    uint64_t vertex_segment_bytes,uniform_segment_bytes;
    fgo_capture_fn capture; void *capture_user; fgo_diagnostics diagnostics;
} fgo_device_desc;
typedef struct {
    uint64_t submitted,completed,slot_reuses,polls,pending_polls;
    uint64_t vertex_peak,uniform_peak,deferred_deletions;
} fgo_frame_stats;
/* Measured owned presentation surface. No native window, DC, GL/WGL or Vulkan
   handle escapes this interface. It is not a recovered guest message ABI. */
typedef struct {
    uint32_t version,backend,client_width,client_height,render_width,render_height;
    uint32_t windowed,presentable,close_requested,messages_pumped;
    /* The backend presents a fixed render target into the measured client pixels.
       client_width/height always remain the actual window pixels. */
    uint32_t scaled_presentation;
} fgo_surface_info;
fgo_status fgo_device_surface_info(fgo_device *,fgo_surface_info *);
/* Pumps at most 128 native messages for this owned surface on its owner.
   Current backends dispatch their OWNED host procedure only. Guest callbacks
   require an additional evidenced bridge; success claims no such delivery. */
fgo_status fgo_device_surface_pump(fgo_device *,fgo_surface_info *);
/* Optional owned-surface pointer feed. Coordinates span 0..65535 from the
   client top-left to bottom-right; there is no Y inversion. DOWN starts one
   pointer, MOVE requires it held, UP ends it, RESET cancels capture/focus loss.
   Delivery and registration occur on the surface owner thread. The sink must
   return promptly; NULL detaches before its user storage is released. This is
   host input metadata, not a recovered guest ABI or game button assignment. */
enum { FGO_POINTER_DOWN=1, FGO_POINTER_MOVE=2, FGO_POINTER_UP=3, FGO_POINTER_RESET=4 };
typedef struct { uint32_t kind; uint16_t x,y; } fgo_pointer_event;
typedef void (*fgo_pointer_sink)(void *,const fgo_pointer_event *);
fgo_status fgo_surface_set_pointer_sink(fgo_device *,fgo_pointer_sink,void *);
/* Optional owned-surface key and focus feed (host_input.h), with the pointer sink's ownership
   rules. Physical keys and the non-primary mouse buttons, one DOWN per press. Installing a sink
   reports the surface's current focus once. Independent of the graphics backend: both the GL
   and the Vulkan surface deliver the same events. */
fgo_status fgo_surface_set_input_sink(fgo_device *,fgo_host_input_sink,void *);
/* Asks the host to bring the owned surface to the foreground with keyboard focus. UNAVAILABLE
   when the host declines (the surface stays usable; focus then arrives with the first click). */
fgo_status fgo_surface_activate(fgo_device *);
/* Validation only: queues the host's own key message for a physical key (FGO_KEY_*) on the owned surface.
   The event is then delivered by the surface pump through the same path as a real key press; nothing is
   handed to the input sink directly. UNAVAILABLE on a surface without a host message queue. */
fgo_status fgo_surface_post_key(fgo_device *,uint32_t code,uint32_t down);
/* In-game overlay (src/runtime/overlay): up to FGO_OVERLAY_LAYERS premultiplied RGBA8 images (R in the lowest byte)
   drawn over the presented frame, inside its content rectangle (the game's picture without bars), at the next present.
   x/y are pixels of that rectangle; layers may be clipped by it. The pixels stay owned by the caller and must stay
   valid and unchanged until the next call; a layer whose version did not change is not copied again. A NULL frame or
   count 0 draws nothing. The target receives what the backend knows about the presentation (sizes of the last present,
   presents shown so far, device and API names, the latest completed GPU frame time). Owner thread; it never waits for
   queued stream work. UNAVAILABLE: the backend has no overlay (the game runs unchanged). */
enum { FGO_OVERLAY_LAYERS=4 };
typedef struct { int32_t x,y; uint32_t w,h; const uint32_t *pixels; uint64_t version; } fgo_overlay_layer;
typedef struct { uint32_t count; fgo_overlay_layer layer[FGO_OVERLAY_LAYERS]; } fgo_overlay_frame;
/* Semantic UI events of the PC menus (the front end and the settings menu report them; the host plays the original game's
   UI cues for them). One event per real change: a held direction that does not move
   the focus reports nothing. */
typedef enum { FGO_UI_EVENT_MOVE = 1, FGO_UI_EVENT_CONFIRM, FGO_UI_EVENT_CANCEL, FGO_UI_EVENT_OPEN, FGO_UI_EVENT_CLOSE,
               FGO_UI_EVENT_ERROR, FGO_UI_EVENT_CHANGE } fgo_ui_event;
typedef struct {
    uint32_t view_width,view_height,swap_width,swap_height,frame_width,frame_height; /* content rect, swapchain, game frame */
    uint64_t presents;           /* frames actually handed to the display (minimised windows render without presenting) */
    float gpu_frame_ms;          /* latest completed frame, first to last GPU timestamp (includes GPU idle gaps); <0 unknown */
    char device[128],api[48],present_mode[16];
    uint32_t display_width,display_height,display_hz; /* the window's monitor in pixels and its refresh rate (0: unknown) */
} fgo_overlay_target;
fgo_status fgo_surface_overlay(fgo_device *,const fgo_overlay_frame *,fgo_overlay_target *);
/* The renderer's newest completed frame, published by the thread that reads its GPU timestamps (the Vulkan stream thread)
   and read by any thread (the portable dynamic resolution on the guest thread): GPU busy (sum of the frame's command-buffer
   spans) and span (first to last timestamp, including idle gaps), in milliseconds. Returns its sequence number, 0 = none. */
void fgo_gpu_frame_publish(float busy_ms,float span_ms);
uint64_t fgo_gpu_frame_latest(float *busy_ms,float *span_ms);
/* Temporal upscalers (src/render/vulkan/vk_upscale.h): what the renderer offers and what the last frame used, for the
   in-game menu and the 3D scale seam. available: bit 1 FSR 2, bit 2 DLSS (an NVIDIA device with the SDK built in); state:
   0 none selected, 1 the selected backend is ready, 2 it is unavailable or stopped (the game's TAA is used). */
/* kind: the active choice (0 the game's TAA / none, 2 FSR 2, 3 DLSS, 4 FSR SDK: the settings' FGO_UPSCALER_* numbers);
   quality: its preset (FGO_UPSCALE_*: 0 follow, 1 native, 2 quality, 3 balanced, 4 performance, 5 ultra); optimal_scale: the
   backend's own recommended per-axis render scale for this output and preset (DLSS: its optimal-settings query; 0 = use the
   published ratios); generation: the live request (fgo_temporal_request) the renderer has applied. */
typedef struct { uint32_t available, state, render_w, render_h, output_w, output_h; float gpu_ms; char label[96], reason[160];
                 uint32_t kind, quality, generation; float optimal_scale;
                 /* why NVIDIA DLSS is not offered although the build has it and the GPU is NVIDIA (empty: it initialised, or no NVIDIA GPU) */
                 char dlss_reason[160]; } fgo_temporal_status;
void fgo_temporal_publish(const fgo_temporal_status *s);
void fgo_temporal_latest(fgo_temporal_status *out);
/* A live upscaler choice (V0.3.2, the in-game menu): the renderer applies it at its next 3D frame (a backend is created or
   retired, the history reset) and publishes the result; the 3D scale seam and the TAA switch follow the applied status.
   upscaler / quality / sharpness use the settings' numbers (FGO_UPSCALER_*: 0 off, 2 FSR 2, 3 DLSS, 4 FSR SDK; quality as
   above; sharpness 0..10 tenths). generation 0 = no request (the start-up environment applies). */
typedef struct { uint32_t generation, upscaler, quality, sharpness; } fgo_temporal_request;
void fgo_temporal_request_set(uint32_t upscaler, uint32_t quality, uint32_t sharpness);
void fgo_temporal_request_latest(fgo_temporal_request *out);
/* Window mode of the owned surface: 0 = the original placement (framed when the render size fits the desktop,
   borderless full screen otherwise), 1 = framed window, 2 = full screen. UNAVAILABLE when the window system has none. */
fgo_status fgo_surface_window_mode(fgo_device *,uint32_t mode);
fgo_status fgo_device_create(uint32_t backend,const fgo_device_desc *,fgo_device **);
fgo_status fgo_texture_create(fgo_device *,const fgo_texture_desc *,fgo_id *);
fgo_status fgo_sampler_create(fgo_device *,const fgo_sampler_desc *,fgo_id *);
fgo_status fgo_texture_sampler_create(fgo_device *,fgo_id texture,fgo_id sampler,fgo_id *);
/* Persistent resource, separate from frame arenas. cpu_visible=1: actual
   persistent driver mapping. cpu_visible=0: GPU-local storage that is never
   mapped (written with fgo_buffer_write / copies only), for a backend that has
   it; a backend without it returns UNAVAILABLE. IDs are logical resources, never GPU addresses.
   Controls are owner-only. Map adds a reference until unmap; workers touching
   the borrowed pointer must synchronize and finish before owner read/flush/
   unmap or device destruction. No ordinary CPU lease may coexist with submitted
   GPU use; the explicit persistent-write guest protocol is separate below. */
fgo_status fgo_buffer_create(fgo_device *,const fgo_buffer_desc *,fgo_id *);
fgo_status fgo_buffer_get_info(fgo_device *,fgo_id,fgo_buffer_info *);
fgo_status fgo_buffer_map(fgo_device *,fgo_id,uint64_t offset,uint64_t bytes,void **);
/* Explicit guest persistent-write protocol. The returned raw mapping requires
   caller synchronization with actual GPU completion; ordinary CPU map leases
   and owned packet rules remain unchanged. */
fgo_status fgo_buffer_map_persistent_write(fgo_device *,fgo_id,uint64_t offset,uint64_t bytes,void **);
/* Private native guest reads retain a core reference and bar ordinary buffer
   API mutations. Begin is exclusive; caller deduplicates IDs. End is allowed
   only after actual native completion or proof that no submission occurred.
   A persistent raw pointer still requires its original caller synchronization. */
fgo_status fgo_buffer_gpu_read_begin(fgo_device *,fgo_id);
fgo_status fgo_buffer_gpu_read_end(fgo_device *,fgo_id);
fgo_status fgo_buffer_unmap(fgo_device *,fgo_id);
fgo_status fgo_buffer_read(fgo_device *,fgo_id,uint64_t offset,void *,uint64_t bytes);
fgo_status fgo_buffer_write(fgo_device *,fgo_id,uint64_t offset,const void *,uint64_t bytes);
fgo_status fgo_buffer_flush(fgo_device *,fgo_id,uint64_t offset,uint64_t bytes);
/* Resource address / range / binding.
   An ADDRESSABLE buffer owns one contiguous range [address,address+bytes) of a
   device-wide 64-bit address space. The address is issued by the native device
   (never a CPU pointer or a logical ID), is non-zero, constant for the life of
   the buffer and disjoint from every other live addressable buffer. Callers may
   add byte offsets to it and hand (address,length) back for binding; nothing
   else about the value is defined and it is never dereferenced by the caller.
   A range is usable only while its buffer is resident; residency is ended
   explicitly before the owner's final release, which invalidates the range at
   once even though the native object is retired later, after GPU completion.
   UNAVAILABLE: the backend has no native address mechanism for this buffer. */
fgo_status fgo_buffer_address(fgo_device *,fgo_id,fgo_buffer_address_info *);
fgo_status fgo_buffer_set_resident(fgo_device *,fgo_id,uint32_t access);
/* Maps a whole range onto exactly one resident buffer: view.resource/offset/
   length/generation. INVALID when no live resident buffer contains all of it. */
fgo_status fgo_address_resolve(fgo_device *,uint64_t address,uint64_t bytes,fgo_buffer_view *);
/* Byte copy between two idle CPU-visible buffers (either may be the same object
   only for disjoint ranges). */
fgo_status fgo_buffer_copy(fgo_device *,fgo_id source,uint64_t source_offset,fgo_id target,uint64_t target_offset,uint64_t bytes);
/* Conservative frame lifetime pin, no draw or shader binding synthesized. */
fgo_status fgo_buffer_frame_reference(fgo_device *,fgo_id);
fgo_status fgo_resource_retain(fgo_device *,fgo_id);
/* Safe from a worker owning a reference. Final release queues retirement;
   actual backend deletion only occurs on the device owner after completion. */
fgo_status fgo_resource_release(fgo_device *,fgo_id);
/* Guest command stream.
   A translated guest issues its renderer commands in its own vocabulary. A device
   may attach an executor for a named vocabulary; the core passes commands through
   unchanged: a command name, sixteen integer-class and four vector-class argument
   slots in the guest's calling order, and one integer result. What the commands
   mean is the executor's business, not this interface's: buffers stay portable
   device resources and are named in commands by their fgo_id. An executor never
   invents an answer; a command it cannot perform is UNAVAILABLE.
   Owner thread only. Close before device destruction. */
typedef struct fgo_stream fgo_stream;
typedef struct { uint64_t i[16],x[4]; } fgo_stream_args;
typedef struct {
    uint64_t calls,unavailable,errors,draws,presents;
    uint64_t stages_submitted,stages_compiled,stages_failed,programs_submitted,programs_linked,programs_failed;
    uint64_t textures,samplers,targets,ranges_bound,ranges_cleared;
    uint64_t images,image_views,texture_uploads,texture_upload_bytes,image_copies,image_barriers,depth_targets;
    uint64_t shader_translations,pipelines,descriptor_pairs;
} fgo_stream_stats;
/* An error may return a non-NULL cleanup owner when native rollback could not
   finish. Only close is then permitted; the caller must retain it for retry. */
fgo_status fgo_device_stream_open(fgo_device *,const char *vocabulary,const char *capture_dir_utf8,fgo_stream **);
fgo_status fgo_stream_call(fgo_stream *,const char *name,const fgo_stream_args *,uint64_t *result);
fgo_status fgo_stream_present(fgo_stream *);
fgo_status fgo_stream_snapshot(fgo_stream *,fgo_stream_stats *);
fgo_status fgo_stream_close(fgo_stream *);
fgo_status fgo_frame_begin(fgo_device *);
fgo_status fgo_frame_allocate(fgo_device *,uint32_t arena,uint64_t bytes,uint64_t alignment,fgo_buffer_view *);
fgo_status fgo_frame_write(fgo_device *,const fgo_buffer_view *,const void *,uint64_t bytes);
fgo_status fgo_frame_flush(fgo_device *);
fgo_status fgo_pass_begin(fgo_device *,const fgo_pass *);
fgo_status fgo_draw_record(fgo_device *,const fgo_draw *);
/* Submit passes (including a real clear-only pass), present, advance modulo3, poll/yield until next
   generation is complete before capturing/resetting its two arenas. */
fgo_status fgo_frame_end(fgo_device *);
/* Owner-only discard of an unsubmitted frame, including uploaded arena data.
   No submit, presentation, slot advance or completion is fabricated. A device
   fault (including a possibly partial submit) cannot be cancelled. */
fgo_status fgo_frame_cancel(fgo_device *);
fgo_status fgo_device_drain(fgo_device *);
void fgo_device_stats(fgo_device *,fgo_frame_stats *);
/* Resource table accounting (owner thread). Slots of retired resources are reused, so `slots` is the high-water mark of
   simultaneously existing records, not the number ever created. */
typedef struct {
    uint32_t capacity,slots,free_slots,live,retiring,live_high_water;
    uint32_t live_buffers,live_textures,live_samplers,live_bindings;
    uint64_t live_buffer_bytes,live_buffer_bytes_high_water;
    uint64_t created,reclaimed,table_full_refusals,stream_presents,stream_completed;
    /* Owner-thread wall time: inside the executor's present, and in present-time reclaim (passes that ran, objects deleted). */
    double stream_present_seconds,reclaim_seconds;uint64_t reclaim_passes,reclaim_deleted;
} fgo_resource_stats;
void fgo_device_resource_stats(fgo_device *,fgo_resource_stats *);
void fgo_device_destroy(fgo_device *);
#ifdef __cplusplus
}
#endif
#endif

#ifndef FGO_SEMANTIC_BACKEND_H
#define FGO_SEMANTIC_BACKEND_H
#include "graphics.h"
#define FGO_MAX_PASSES 8
#define FGO_MAX_DRAWS 32
enum { FGO_KIND_TEXTURE=1,FGO_KIND_SAMPLER=2,FGO_KIND_BINDING=3,FGO_KIND_BUFFER=4 };
enum { FGO_POLL_READY=0,FGO_POLL_PENDING=1 };
/* Private packet contains backend payloads; never exported in the public API. */
typedef struct { fgo_draw draw; void *texture,*sampler; } fgo_backend_draw;
typedef struct { fgo_pass pass; void *target; uint32_t first_draw,draw_count; } fgo_backend_pass;
typedef struct {
    uint32_t slot,pass_count,draw_count; uint64_t frame;
    fgo_backend_pass passes[FGO_MAX_PASSES]; fgo_backend_draw draws[FGO_MAX_DRAWS];
} fgo_frame_packet;
typedef struct {
    fgo_status (*call)(void *self,const char *name,const fgo_stream_args *,uint64_t *result);
    fgo_status (*present)(void *self);
    fgo_status (*stats)(void *self,fgo_stream_stats *);
    fgo_status (*close)(void *self);
    /* Optional: how many presents of the command stream the native device is finished with, for resource retirement.
       A resource the guest deleted after present P is deleted natively once this reaches P+1. Omitted: resources are
       retired only by the device's own frame fences (stream executors that cannot tell keep their objects). */
    fgo_status (*completed)(void *self,uint64_t *presents);
    /* Optional: takes a command whose result the caller does not use and executes it later, in order, on the stream's
       own thread (1), or declines it (0: the caller makes the ordinary synchronous call). Called before any ownership
       check: a backend that defers keeps every other device entry ordered after the commands it holds. */
    int (*defer)(void *self,const char *name,const fgo_stream_args *);
} fgo_stream_ops;
typedef struct {
    int (*owner_thread)(void *);
    void (*yield_thread)(void *);
    fgo_status (*texture)(void *,const fgo_texture_desc *,void **);
    fgo_status (*sampler)(void *,const fgo_sampler_desc *,void **);
    void (*delete_resource)(void *,uint32_t kind,void *);
    fgo_status (*upload)(void *,uint32_t slot,const uint8_t *vertex,uint64_t vertex_bytes,const uint8_t *uniform,uint64_t uniform_bytes);
    fgo_status (*submit)(void *,const fgo_frame_packet *);
    fgo_status (*poll)(void *,uint32_t slot,uint32_t *result);
    fgo_status (*capture)(void *,uint32_t slot,uint8_t *rgba,uint64_t bytes);
    fgo_status (*wait_idle)(void *); /* Shutdown only; never normal frame submission. */
    void (*destroy)(void *);
    fgo_status (*surface_info)(void *,fgo_surface_info *);
    fgo_status (*surface_pump)(void *,fgo_surface_info *);
    /* Optional persistent-buffer capability; legacy/fixture backends may omit. */
    fgo_status (*buffer)(void *,const fgo_buffer_desc *,void **);
    fgo_status (*buffer_map)(void *,void *payload,uint64_t offset,uint64_t bytes,void **);
    fgo_status (*buffer_read)(void *,void *payload,uint64_t offset,void *,uint64_t bytes);
    fgo_status (*buffer_write)(void *,void *payload,uint64_t offset,const void *,uint64_t bytes);
    fgo_status (*buffer_flush)(void *,void *payload,uint64_t offset,uint64_t bytes);
    /* Optional native resource address capability (FGO_BUFFER_USAGE_ADDRESSABLE). */
    fgo_status (*buffer_address)(void *,void *payload,uint64_t *address);
    fgo_status (*buffer_resident)(void *,void *payload,uint32_t access);
    /* Optional guest command-stream executor for one named vocabulary. */
    fgo_status (*stream_open)(void *,fgo_device *,const char *vocabulary,const char *capture_dir,fgo_stream_ops *,void **self);
    /* Optional owned-surface feed. Omission preserves legacy backend behavior. */
    fgo_status (*pointer_sink)(void *,fgo_pointer_sink,void *user);
    /* Optional device-side copy between two buffers of this backend (the copy executes in command order on the GPU).
       Omission, or FGO_UNAVAILABLE, makes the device copy through a CPU staging block (a synchronous read-back). */
    fgo_status (*buffer_copy)(void *,void *source,uint64_t source_offset,void *target,uint64_t target_offset,uint64_t bytes);
    /* Optional owned-surface key / focus feed and foreground request. */
    fgo_status (*input_sink)(void *,fgo_host_input_sink,void *user);
    fgo_status (*surface_activate)(void *);
    fgo_status (*post_key)(void *,uint32_t code,uint32_t down); /* validation only */
    /* Optional in-game overlay and window mode (graphics.h). overlay checks the owner thread itself and never waits
       for queued stream work (the core does not call owner_thread for it). */
    fgo_status (*overlay)(void *,const fgo_overlay_frame *,fgo_overlay_target *);
    fgo_status (*window_mode)(void *,uint32_t mode);
} fgo_semantic_ops;
/* Backend payload of a live resource, for executors living beside the backend. */
void *fgo_device_payload(fgo_device *,fgo_id,uint32_t kind);
void *fgo_device_backend(fgo_device *);
fgo_status fgo_gl2_create(const fgo_device_desc *,void **,fgo_semantic_ops *);
fgo_status fgo_gl2_stream_open(void *,fgo_device *,const char *vocabulary,const char *capture_dir,fgo_stream_ops *,void **self);
uint32_t fgo_gl2_buffer_name(void *payload);
#ifdef _WIN32
struct HDC__;struct HGLRC__;struct HINSTANCE__;
void fgo_gl2_native(void *backend,struct HDC__ **dc,struct HGLRC__ **context,struct HINSTANCE__ **module,fgo_diagnostics *log,uint32_t *width,uint32_t *height);
#endif
fgo_status fgo_vk2_create(const fgo_device_desc *,void **,fgo_semantic_ops *);
fgo_status fgo_vk2_stream_open(void *,fgo_device *,const char *vocabulary,const char *capture_dir,fgo_stream_ops *,void **self);
fgo_diagnostics fgo_vk2_diagnostics(void *backend);
/* The Vulkan renderer of the original game (src/render/vulkan), backend kind 3. */
fgo_status fgo_vk3_create(const fgo_device_desc *,void **,fgo_semantic_ops *);
/* The renderer of this kind, or UNAVAILABLE (src/core/backends.c). */
fgo_status fgo_backend_create(uint32_t kind,const fgo_device_desc *,void **,fgo_semantic_ops *);
/* Test seam uses the same core state machine, without a driver. */
fgo_status fgo_device_from_backend(const fgo_device_desc *,void *,fgo_semantic_ops,fgo_device **);
#endif

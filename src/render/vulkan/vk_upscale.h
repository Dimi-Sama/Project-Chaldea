/* Vulkan renderer: temporal reconstruction backends.
 *
 * The game's TAA draw (temporal_aa_f, vk_temporal.inc) is the one place a backend runs: it receives the game's own
 * render-resolution inputs and writes the display-resolution target the game's TAA would have written, so post-processing
 * and the am2d UI that follow are unchanged and stay at output resolution. Exactly one reconstruction runs per frame: the
 * game's TAA draw, or one backend in its place.
 *
 * This header is vendor neutral: no SDK type leaves the backend's own source file. A backend is optional at build time
 * (FGO_HAS_FSR2; DLSS is a module of its own, modules/dlss) and at run time (its create function returns nullptr with the reason); the game always
 * keeps its own TAA as the fallback. */
#ifndef FGO_VK_UPSCALE_H
#define FGO_VK_UPSCALE_H
#include "vk_internal.h"
#include <string>

namespace fgovk {
enum UpscalerKind : int { UPSCALER_GAME_TAA=0, UPSCALER_FSR2=1, UPSCALER_DLSS=2, UPSCALER_FFX=3 /* AMD FSR SDK 2.4 (FSR 4.1.2 / 3.1.6, Windows) */ };
const char *upscaler_name(int kind);

/* A game image as a backend sees it. Every image arrives in VK_IMAGE_LAYOUT_GENERAL (the executor's single layout) and must
   be back in GENERAL, with its writes made available, when record() returns. */
struct UpscaleImage { VkImage image=VK_NULL_HANDLE; VkImageView view=VK_NULL_HANDLE; VkFormat format=VK_FORMAT_UNDEFINED; uint32_t width=0,height=0; };

/* One frame's inputs. Conventions are the images' own: rows in the guest's order (row 0 = the bottom of the picture), the
   3D region at the origin of the full-size render targets (render_w x render_h of width x height). */
struct UpscaleFrame {
    UpscaleImage color;   /* render-resolution colour (jittered): HDR before tone mapping, or the game's final LDR picture */
    UpscaleImage depth;   /* device depth (D32 or an R32F copy of it), reversed when depth_inverted */
    UpscaleImage motion;  /* RG16F: previous minus current position, in UV units of the render region, jitter excluded */
    UpscaleImage output;  /* display-resolution target (storage capable) */
    uint32_t render_w=0,render_h=0,display_w=0,display_h=0;
    float jitter_x=0,jitter_y=0;           /* sub-pixel offset of the projection, render pixels, in the images' row space */
    float near_plane=0,far_plane=0,fov_y=0; bool depth_inverted=false;
    float frame_ms=16.67f; bool reset=false;
    float sharpness=0;                     /* 0 = the backend's sharpening off */
};

struct UpscaleBackend {
    virtual ~UpscaleBackend(){}
    virtual int kind() const=0;
    virtual const char *label() const=0;   /* the implementation, as shown in the menu (e.g. "AMD FSR 2.2.1") */
    virtual float gpu_ms() const{return -1;} /* its last measured GPU time, when the backend measures it */
    /* the SDK's own recommended per-axis render scale for the output size and the preset it was created with (DLSS: the
       optimal-settings query), 0 when the backend has none (the published ratios then apply) */
    virtual float optimal_scale() const{return 0;}
    /* (re)creates the backend's context for these sizes; executor thread, outside any recording of its own */
    virtual bool ensure(uint32_t max_render_w,uint32_t max_render_h,uint32_t display_w,uint32_t display_h,bool depth_inverted,bool hdr,std::string *why)=0;
    /* records the reconstruction into `cmd` with the driver's own entry points `fn` (the recording thread when
       FGO_VK_THREADED_RECORD is on); returns false when nothing was recorded */
    virtual bool record(VkCommandBuffer cmd,const Funcs &fn,const UpscaleFrame &f,std::string *why)=0;
    /* the GPU is idle when this is called */
    virtual void destroy()=0;
};
/* nullptr and the reason when the backend is not built in or not usable on this device */
UpscaleBackend *upscale_create_fsr2(Device *d,std::string *why);
/* quality: the settings' preset (0 follow, 1 native = DLAA, 2 quality, 3 balanced, 4 performance, 5 ultra performance) */
UpscaleBackend *upscale_create_dlss(Device *d,uint32_t quality,std::string *why);
UpscaleBackend *upscale_create_ffx(Device *d,std::string *why);
bool upscale_dlss_module_present(); /* modules/dlss is beside the program (vk_upscale_dlss.cpp) */
bool upscale_ffx_runtime_present(); /* the SDK's signed loader DLL is where it is loaded from (Windows) */
bool upscale_built(int kind);
/* extensions a backend needs at instance / device creation (DLSS: NGX's own), added when available; no-ops otherwise */
void vk_upscale_instance_extensions(const std::vector<VkExtensionProperties> &have,std::vector<const char*> &enable);
void vk_upscale_device_extensions(const std::vector<VkExtensionProperties> &have,std::vector<const char*> &enable);

/* runs `f` with the command buffer being recorded and the driver's entry points: on the recording thread, in stream order,
   when commands are recorded there (vk_recorder.cpp); otherwise at once. */
void vk_record_external(Device *d,std::function<void(VkCommandBuffer,const Funcs &)> f);
}
#endif

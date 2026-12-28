#include "boot_display.h"
#include "fgo_host.h"
#include <math.h>
#include <stdlib.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
struct fgo_boot_display {
    fgo_runtime *runtime; fgo_device *device;
    uint32_t owner,backend,width,height,active,closing;
    fgo_id target;
    fgo_boot_display_stats stats;
};
static uint32_t native_owner(void) { return fgo_host_thread_id(); }
static uint32_t owner(const fgo_boot_display *d) { return d && d->owner && d->owner==native_owner(); }
static uint32_t available(const fgo_boot_display *d) {
    return owner(d) && !d->closing && fgo_runtime_state(d->runtime)==FGO_RUNTIME_RUNNING;
}
fgo_status fgo_boot_display_create(const fgo_boot_display_desc *desc,fgo_boot_display **out) {
    if(out)*out=NULL;
    if(!desc || !out || desc->version!=1 || !desc->runtime || !desc->client_width || !desc->client_height ||
       desc->client_width>4096 || desc->client_height>4096 || fgo_runtime_state(desc->runtime)!=FGO_RUNTIME_RUNNING ||
       (desc->mode!=FGO_BOOT_DISPLAY_WINDOWED && desc->mode!=FGO_BOOT_DISPLAY_EXCLUSIVE))return FGO_INVALID;
    if(desc->mode!=FGO_BOOT_DISPLAY_WINDOWED)return FGO_UNAVAILABLE;
    fgo_device *device=fgo_runtime_graphics(desc->runtime);if(!device || !native_owner())return FGO_UNAVAILABLE;
    fgo_surface_info measured;fgo_status status=fgo_device_surface_info(device,&measured);if(status)return status;
    if(!measured.presentable || !measured.windowed || (measured.backend!=1 && measured.backend!=2 && measured.backend!=3))return FGO_UNAVAILABLE;
    if((!measured.scaled_presentation && (measured.client_width!=desc->client_width || measured.client_height!=desc->client_height)) ||
       measured.render_width!=desc->client_width || measured.render_height!=desc->client_height)return FGO_UNAVAILABLE;
    fgo_boot_display *d=calloc(1,sizeof *d);if(!d)return FGO_IO_ERROR;
    d->runtime=desc->runtime;d->device=device;d->owner=native_owner();d->backend=measured.backend;
    d->width=measured.render_width;d->height=measured.render_height;
    d->stats.measured_client_width=measured.client_width;d->stats.measured_client_height=measured.client_height;
    fgo_texture_desc target={d->width,d->height,FGO_FORMAT_RGBA8_UNORM,1,NULL,0};
    status=fgo_texture_create(d->device,&target,&d->target);if(status){free(d);return status;}
    *out=d;return FGO_OK;
}
fgo_status fgo_boot_display_info(fgo_boot_display *d,fgo_surface_info *out) {
    if(!available(d) || !out)return FGO_INVALID;
    return fgo_device_surface_info(d->device,out);
}
fgo_status fgo_boot_display_pump(fgo_boot_display *d,fgo_surface_info *out) {
    if(!available(d) || !out)return FGO_INVALID;
    fgo_status status=fgo_device_surface_pump(d->device,out);if(!status)d->stats.pumps++;return status;
}
fgo_status fgo_boot_display_capabilities(fgo_boot_display *d,fgo_boot_render_capabilities *out) {
    if(!available(d) || !out)return FGO_INVALID;
    *out=(fgo_boot_render_capabilities){1,d->backend,1,1,1,1,1,1,0,0,0,0};return FGO_OK;
}
fgo_status fgo_boot_display_begin(fgo_boot_display *d,const float rgba[4],float depth) {
    if(!available(d) || d->active || !rgba || !isfinite(depth) || depth<0 || depth>1)return FGO_INVALID;
    for(unsigned i=0;i<4;++i)if(!isfinite(rgba[i]) || rgba[i]<0 || rgba[i]>1)return FGO_INVALID;
    fgo_surface_info measured;fgo_status status=fgo_device_surface_info(d->device,&measured);if(status)return status;
    if(!measured.presentable || measured.close_requested || measured.render_width!=d->width || measured.render_height!=d->height ||
       (!measured.scaled_presentation && (measured.client_width!=d->width || measured.client_height!=d->height)))
        return FGO_UNAVAILABLE; /* Only a backend with real scaled presentation may resize its window. */
    status=fgo_frame_begin(d->device);if(status)return status;
    d->active=1;
    fgo_pass pass={d->target,{rgba[0],rgba[1],rgba[2],rgba[3]},depth};
    return fgo_pass_begin(d->device,&pass);
}
fgo_status fgo_boot_display_draw(fgo_boot_display *d,const fgo_draw *draw) {
    if(!available(d) || !d->active || !draw)return FGO_INVALID;
    fgo_status status=fgo_draw_record(d->device,draw);if(!status)d->stats.semantic_draws++;return status;
}
fgo_status fgo_boot_display_end(fgo_boot_display *d) {
    if(!available(d) || !d->active)return FGO_INVALID;
    fgo_status status=fgo_frame_flush(d->device);if(status)return status;
    status=fgo_frame_end(d->device);if(!status){d->active=0;d->stats.semantic_frames++;}return status;
}
fgo_status fgo_boot_display_cancel(fgo_boot_display *d) {
    if(!owner(d) || !d->active)return FGO_INVALID;
    fgo_status status=fgo_frame_cancel(d->device);
    if(!status){d->active=0;d->stats.cancelled_frames++;}return status;
}
fgo_status fgo_boot_display_drain(fgo_boot_display *d) {
    if(!owner(d) || d->active)return FGO_INVALID;
    return fgo_device_drain(d->device);
}
fgo_status fgo_boot_display_device(fgo_boot_display *d,fgo_device **out) {
    if(!available(d) || !out)return FGO_INVALID;
    *out=d->device;return FGO_OK;
}
fgo_status fgo_boot_display_gl_integer(fgo_boot_display *d,uint32_t pname,int32_t *out) {
    (void)pname;
    if(!available(d) || !out)return FGO_INVALID;
    d->stats.unsupported_legacy_queries++;return FGO_UNAVAILABLE;
}
fgo_status fgo_boot_display_gl_extension(fgo_boot_display *d,uint32_t index,const char **out) {
    (void)index;
    if(!available(d) || !out)return FGO_INVALID;
    d->stats.unsupported_legacy_queries++;return FGO_UNAVAILABLE;
}
fgo_status fgo_boot_display_snapshot(fgo_boot_display *d,fgo_boot_display_stats *out) {
    if(!owner(d) || !out)return FGO_INVALID;
    *out=d->stats;return FGO_OK;
}
fgo_status fgo_boot_display_destroy(fgo_boot_display *d) {
    if(!owner(d) || d->active)return FGO_INVALID;
    d->closing=1;
    fgo_status status=fgo_device_drain(d->device);if(status)return status;
    status=fgo_resource_release(d->device,d->target);if(status)return status;
    free(d);return FGO_OK;
}

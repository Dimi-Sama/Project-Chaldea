#include "renderer_bridge.h"
#include <string.h>
/* Explicit little endian stores preserve the evidenced field widths without
   aligning or casting an opaque guest span to an invented host structure. */
static void put32(unsigned char *p,uint32_t offset,uint32_t v){
    for(unsigned i=0;i<4;i++)p[offset+i]=(unsigned char)(v>>(i*8));
}
static void put64(unsigned char *p,uint32_t offset,uint64_t v){
    for(unsigned i=0;i<8;i++)p[offset+i]=(unsigned char)(v>>(i*8));
}
fgo_status fgo_boot_renderer_prepare(fgo_boot_display *display,uint32_t width,uint32_t height,fgo_boot_renderer_surface *out){
    if(!display || !out || !width || !height)return FGO_INVALID;
    fgo_surface_info info;fgo_status s=fgo_boot_display_info(display,&info);if(s)return s;
    if(!info.presentable || info.close_requested || !info.windowed ||
       (!info.scaled_presentation && (info.client_width!=width || info.client_height!=height)) ||
       info.render_width!=width || info.render_height!=height)return FGO_UNAVAILABLE;
    fgo_boot_render_capabilities caps;s=fgo_boot_display_capabilities(display,&caps);if(s)return s;
    if(!caps.rgba8_unorm || !caps.frame_fences || !caps.owned_shader_pipeline)return FGO_UNAVAILABLE;
    *out=(fgo_boot_renderer_surface){1,width,height,0,1,1,caps.guest_window_callbacks};return FGO_OK;
}
fgo_status fgo_boot_renderer_reset_bytes(void *state,uint64_t bytes){
    if(!state || bytes<FGO_BOOT_RENDERER_STATE_BYTES)return FGO_INVALID;
    unsigned char *p=state;
    /* c12c37/c45/c5e/c82: 1 | 2 | 8 | 0x20. */
    put32(p,0,0x2b);put32(p,4,0);put32(p,8,0);put32(p,12,0x3f800000);
    put64(p,0x10,1);put64(p,0x18,1);put32(p,0x20,0x203);
    put32(p,0x24,0x405);put32(p,0x28,0x901);
    /* c12d08..d8b: four independent 48-DWORD arrays, contiguous. */
    memset(p+0x2c,0,4*48*4);
    /* c12d9c..de6: viewport and scissor retain EXACT 1280x720 defaults;
       surface size does not replace these evidenced constants. */
    put64(p,0x32c,0);put32(p,0x334,1280);put32(p,0x338,720);
    put64(p,0x33c,0);put32(p,0x344,1280);put32(p,0x348,720);
    put64(p,0x34c,0);put32(p,0x354,0x3f800000);
    memset(p+0x358,0,16);put32(p,0x368,0);put32(p,0x36c,15);
    /* c12ec3/8/ed1 and c12ef3/8/f01: explicit 24-byte records with
       untouched four-byte padding at record+4. */
    for(unsigned i=0;i<24;i++){
        uint32_t a=0x370+i*24;put32(p,a,0);put64(p,a+8,0);put64(p,a+16,0);
    }
    put32(p,0x5b0,0x1b02);put32(p,0x5b4,0x8006);put32(p,0x5b8,0x8006);
    put64(p,0x5bc,0x207);put32(p,0x5c4,UINT32_MAX);
    put32(p,0x5c8,0x1e00);put32(p,0x5cc,0x1e00);put32(p,0x5d0,0x1e00);
    put32(p,0x5d4,0);put32(p,0x5d8,3);put32(p,0x5dc,0);
    /* c13032/35/3c/3f: nine 16-byte attributes. The boolean is ONE byte;
       three padding bytes at +9..11 must survive reset. */
    for(unsigned i=0;i<9;i++){
        uint32_t a=0x5e0+i*16;put32(p,a,0);put32(p,a+4,0x1406);p[a+8]=0;put32(p,a+12,0);
    }
    /* c13003: nine divisor/cache DWORDs. */
    memset(p+0x670,0,9*4);
    /* c13062/65/69: three 24-byte records, TWO untouched padding spans. */
    for(unsigned i=0;i<3;i++){
        uint32_t a=0x698+i*24;put32(p,a,0);put64(p,a+8,0);put32(p,a+16,UINT32_MAX);
    }
    /* c13093/99, c130b8/c2, c130e3/e9: 3 + 1 + 8 empty 16-byte slots. */
    memset(p+0x6e0,0,12*16);
    put32(p,0x7a0,1);put32(p,0x7a4,1);put32(p,0x7a8,1);return FGO_OK;
}
fgo_status fgo_boot_renderer_reset(fgo_boot_display *display,void *state,uint64_t bytes,fgo_boot_renderer_reset_result *out){
    if(!display || !state || bytes<FGO_BOOT_RENDERER_STATE_BYTES || !out)return FGO_INVALID;
    /* c16b40 resets state and does not clear pixels. This pass is pending only;
       the bridge never submits it or claims a rendered guest frame. */
    const float rgba[4]={0,0,0,0};fgo_status s=fgo_boot_display_begin(display,rgba,1);if(s)return s;
    s=fgo_boot_renderer_reset_bytes(state,bytes);if(s){fgo_boot_display_cancel(display);return s;}
    *out=(fgo_boot_renderer_reset_result){1,1,1,0,0};return FGO_OK;
}

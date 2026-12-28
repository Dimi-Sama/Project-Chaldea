#include "renderer_bridge.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"renderer bridge line %d: %s\n",__LINE__,#x);return 1;}}while(0)
/* Independent final-span oracle: zero the written extent, restore every
   evidenced untouched range, then overlay only nonzero final DWORDs. */
static void expected(unsigned char *out,const unsigned char *before){
    static const uint32_t words[][2]={
        {0,0x2b},{0xc,0x3f800000},{0x10,1},{0x18,1},{0x20,0x203},{0x24,0x405},{0x28,0x901},
        {0x334,1280},{0x338,720},{0x344,1280},{0x348,720},{0x354,0x3f800000},{0x36c,15},
        {0x5b0,0x1b02},{0x5b4,0x8006},{0x5b8,0x8006},{0x5bc,0x207},{0x5c4,UINT32_MAX},
        {0x5c8,0x1e00},{0x5cc,0x1e00},{0x5d0,0x1e00},{0x5d8,3},
        {0x5e4,0x1406},{0x5f4,0x1406},{0x604,0x1406},{0x614,0x1406},{0x624,0x1406},
        {0x634,0x1406},{0x644,0x1406},{0x654,0x1406},{0x664,0x1406},
        {0x6a8,UINT32_MAX},{0x6c0,UINT32_MAX},{0x6d8,UINT32_MAX},{0x7a0,1},{0x7a4,1},{0x7a8,1}
    };
    static const uint16_t padding4[]={
        0x374,0x38c,0x3a4,0x3bc,0x3d4,0x3ec,0x404,0x41c,
        0x434,0x44c,0x464,0x47c,0x494,0x4ac,0x4c4,0x4dc,
        0x4f4,0x50c,0x524,0x53c,0x554,0x56c,0x584,0x59c,
        0x694,0x69c,0x6ac,0x6b4,0x6c4,0x6cc,0x6dc
    };
    static const uint16_t padding3[]={0x5e9,0x5f9,0x609,0x619,0x629,0x639,0x649,0x659,0x669};
    memcpy(out,before,0x800);memset(out,0,0x7ac);
    for(unsigned i=0;i<sizeof padding4/sizeof *padding4;i++)memcpy(out+padding4[i],before+padding4[i],4);
    for(unsigned i=0;i<sizeof padding3/sizeof *padding3;i++)memcpy(out+padding3[i],before+padding3[i],3);
    for(unsigned i=0;i<sizeof words/sizeof *words;i++)for(unsigned b=0;b<4;b++)out[words[i][0]+b]=(unsigned char)(words[i][1]>>(b*8));
}
int main(int argc,char **argv){
    unsigned char storage[0x820],before[0x800],oracle[0x800];
    for(unsigned run=0;run<4;run++){
        for(unsigned i=0;i<sizeof storage;i++)storage[i]=(unsigned char)(i*37+run*71+5);
        memcpy(before,storage+16,sizeof before);expected(oracle,before);
        CHECK(fgo_boot_renderer_reset_bytes(storage+16,0x7ab)==FGO_INVALID && !memcmp(storage+16,before,sizeof before));
        CHECK(fgo_boot_renderer_reset_bytes(storage+16,0x800)==FGO_OK && !memcmp(storage+16,oracle,sizeof oracle));
        for(unsigned i=0;i<16;i++)CHECK(storage[i]==(unsigned char)(i*37+run*71+5));
        for(unsigned i=0x810;i<sizeof storage;i++)CHECK(storage[i]==(unsigned char)(i*37+run*71+5));
    }
    CHECK(fgo_boot_renderer_reset_bytes(NULL,0x800)==FGO_INVALID);
    CHECK(argc==4 && (!strcmp(argv[1],"gl") || !strcmp(argv[1],"vk")));
    fgo_runtime_desc desc={0};desc.data_root_utf8=argv[2];desc.writable_root_utf8=argv[3];desc.startup_timeout_ns=UINT64_C(10000000000);
    fgo_runtime_config_default(&desc.config);desc.config.width=1920;desc.config.height=1080;desc.config.backend=!strcmp(argv[1],"gl")?1:2;
    fgo_runtime *runtime=NULL;CHECK(fgo_runtime_create(&desc,&runtime)==FGO_OK && fgo_runtime_start(runtime)==FGO_OK);
    fgo_boot_display *display=NULL;fgo_boot_display_desc dd={1,runtime,1920,1080,FGO_BOOT_DISPLAY_WINDOWED};
    CHECK(fgo_boot_display_create(&dd,&display)==FGO_OK);
    fgo_boot_renderer_surface prepared={0};CHECK(fgo_boot_renderer_prepare(display,1919,1080,&prepared)==FGO_UNAVAILABLE && !prepared.measured_surface);
    CHECK(fgo_boot_renderer_prepare(display,1920,1080,&prepared)==FGO_OK && prepared.measured_surface && prepared.owned_device &&
        !prepared.filter_minmax_supported && !prepared.guest_window_callbacks);
    for(unsigned i=0;i<sizeof before;i++)before[i]=(unsigned char)(i*43+7);
    memcpy(storage+16,before,sizeof before);expected(oracle,before);
    fgo_boot_renderer_reset_result result={0};
    CHECK(fgo_boot_renderer_reset(display,storage+16,0x7ab,&result)==FGO_INVALID && !result.owned_frame_begun && !memcmp(storage+16,before,sizeof before));
    CHECK(fgo_boot_renderer_reset(display,storage+16,0x800,&result)==FGO_OK && result.guest_state_bytes_reset && result.owned_frame_begun &&
        !result.legacy_gl_calls_emulated && !result.guest_draws_executed && !memcmp(storage+16,oracle,sizeof oracle));
    memcpy(storage+16,before,sizeof before);CHECK(fgo_boot_renderer_reset(display,storage+16,0x800,&result)==FGO_INVALID && !memcmp(storage+16,before,sizeof before));
    CHECK(fgo_boot_display_cancel(display)==FGO_OK && fgo_boot_display_drain(display)==FGO_OK);
    fgo_device *device=NULL;CHECK(fgo_boot_display_device(display,&device)==FGO_OK);
    fgo_frame_stats stats;fgo_device_stats(device,&stats);CHECK(!stats.submitted && !stats.completed);
    CHECK(fgo_boot_display_destroy(display)==FGO_OK && fgo_runtime_stop(runtime)==FGO_OK && fgo_runtime_destroy(runtime)==FGO_OK);
    puts("PASS: four complete opaque-span projections, unchanged padding/canaries, measured1920x1080, owned frame begin/cancel; no guest draw or GL compatibility claim");return 0;
}

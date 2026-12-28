#include "display_mode.h"
#include "presentation.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"display mode line %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(int argc,char **argv) {
    if(argc==2&&!strcmp(argv[1],"--probe")){
        uint32_t w=0,h=0;fgo_status status=fgo_display_pixels(&w,&h);fgo_render_mode m;
        CHECK(fgo_render_mode_select("auto",w,h,&m)==FGO_OK);
        printf("[fgo.display] stage=mode requested=auto selected=%s source=%s display_pixels=%ux%u probe_status=%u\n",m.name,status?"fallback":"auto",w,h,status);
        return status?3:0;
    }
    CHECK(argc==1);
    const struct { uint32_t w,h;const char *mode; } cases[]={
        {1280,800,"hdtv720"},{1280,720,"hdtv720"},{1366,768,"hdtv720"},{1920,800,"hdtv720"},
        {1600,1200,"hdtv720"},{800,1280,"hdtv720"},{1920,1080,"hdtv1080"},{2560,1440,"hdtv1080"},
        {3840,2160,"hdtv1080"},{0,0,"hdtv1080"},{1920,0,"hdtv1080"},{0,800,"hdtv1080"}};
    fgo_render_mode m;
    for(unsigned i=0;i<sizeof cases/sizeof cases[0];i++){
        CHECK(fgo_render_mode_select("auto",cases[i].w,cases[i].h,&m)==FGO_OK&&!strcmp(m.name,cases[i].mode));
    }
    CHECK(fgo_render_mode_select(NULL,1280,800,&m)==FGO_OK&&m.width==1280&&m.height==720);
    CHECK(fgo_render_mode_select("hdtv1080",1280,800,&m)==FGO_OK&&m.width==1920&&m.height==1080);
    CHECK(fgo_render_mode_select("wqhd",1280,800,&m)==FGO_OK&&m.width==2560&&m.height==1440);
    CHECK(fgo_render_mode_select("hdtv720",3840,2160,&m)==FGO_OK&&m.width==1280&&m.height==720);
    /* V0.3.2: the original 1600x900 mode and the 3840x2160 output (explicit choices only; auto keeps its rule) */
    CHECK(fgo_render_mode_select("wxga3",1920,1080,&m)==FGO_OK&&m.width==1600&&m.height==900&&!strcmp(m.name,"wxga3"));
    CHECK(fgo_render_mode_select("uhd",1920,1080,&m)==FGO_OK&&m.width==3840&&m.height==2160&&!strcmp(m.name,"uhd"));
    CHECK(fgo_render_mode_select("4k",1920,1080,&m)==FGO_INVALID);
    CHECK(fgo_render_mode_select("invalid",1280,800,&m)==FGO_INVALID);
    CHECK(fgo_render_mode_select("auto",1280,800,NULL)==FGO_INVALID);
    uint32_t pw=0,ph=0;
    CHECK(fgo_presentation_pixels(1280,800,2.0,&pw,&ph)&&pw==2560&&ph==1600);
    CHECK(fgo_render_mode_select("auto",pw,ph,&m)==FGO_OK&&m.width==1920&&m.height==1080);
    CHECK(fgo_presentation_pixels(1536,864,1.25,&pw,&ph)&&pw==1920&&ph==1080);
    CHECK(fgo_render_mode_select("auto",pw,ph,&m)==FGO_OK&&m.width==1920&&m.height==1080);
    CHECK(fgo_presentation_pixels(1280,800,1.0,&pw,&ph)&&pw==1280&&ph==800);
    CHECK(!fgo_presentation_pixels(1280,800,NAN,&pw,&ph)&&!pw&&!ph);
    CHECK(!fgo_presentation_pixels(1280,800,INFINITY,&pw,&ph));
    CHECK(!fgo_presentation_pixels(1280,800,0,&pw,&ph));
    CHECK(!fgo_presentation_pixels(1280,800,-1,&pw,&ph));
    CHECK(!fgo_presentation_pixels(1280,800,1e20,&pw,&ph));
    /* Independent expected rectangles: 16:9 on 16:10, 16:9 at 150% desktop
       density (physical pixels), pillarboxing, and exact-size desktop. */
    fgo_presentation_rect r=fgo_presentation_fit(1280,720,1280,800);
    CHECK(r.x==0&&r.y==40&&r.width==1280&&r.height==720);
    uint16_t x=123,y=456;
    CHECK(!fgo_presentation_pointer(r,0,39,0,&x,&y)&&x==123&&y==456);
    CHECK(!fgo_presentation_pointer(r,0,760,0,&x,&y));
    CHECK(fgo_presentation_pointer(r,0,40,0,&x,&y)&&x==0&&y==0);
    CHECK(fgo_presentation_pointer(r,1279,759,0,&x,&y)&&x==65535&&y==65535);
    CHECK(fgo_presentation_pointer(r,639.5,399.5,0,&x,&y)&&x==32767&&y==32767);
    CHECK(fgo_presentation_pointer(r,-20,900,1,&x,&y)&&x==0&&y==65535);
    r=fgo_presentation_fit(1920,1080,2560,1600);CHECK(r.x==0&&r.y==80&&r.width==2560&&r.height==1440);
    r=fgo_presentation_fit(1280,720,2560,1080);CHECK(r.x==320&&r.y==0&&r.width==1920&&r.height==1080);
    CHECK(!fgo_presentation_pointer(r,319,0,0,&x,&y));
    CHECK(fgo_presentation_pointer(r,320,0,0,&x,&y)&&x==0&&y==0);
    /* 3:2 tablet (Xiaomi Pad 6S Pro, 3048x2032): letterboxed, the bands above and below take no touch */
    r=fgo_presentation_fit(1280,720,3048,2032);CHECK(r.x==0&&r.y==159&&r.width==3048&&r.height==1714);
    CHECK(!fgo_presentation_pointer(r,1524,158,0,&x,&y));
    CHECK(!fgo_presentation_pointer(r,1524,1873,0,&x,&y));
    CHECK(fgo_presentation_pointer(r,0,159,0,&x,&y)&&x==0&&y==0);
    CHECK(fgo_presentation_pointer(r,3047,1872,0,&x,&y)&&x==65535&&y==65535);
    CHECK(fgo_presentation_pointer(r,1523.5,1015.5,0,&x,&y)&&x==32767&&y==32767);
    r=fgo_presentation_fit(2560,1440,2560,1440);CHECK(!r.x&&!r.y&&r.width==2560&&r.height==1440);
    r=fgo_presentation_fit(0,720,1280,800);CHECK(!r.width&&!r.height&&!fgo_presentation_pointer(r,0,0,0,&x,&y));
    puts("display mode PASS: original modes, physical display density, aspect fit and inverse pointer coordinates");return 0;
}

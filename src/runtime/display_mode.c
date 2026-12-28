#include "display_mode.h"
#include "presentation.h"
#include <string.h>
#ifdef FGO_HAVE_SDL3_VIDEO
#include <SDL3/SDL.h>
#endif
fgo_status fgo_render_mode_select(const char *request,uint32_t width,uint32_t height,fgo_render_mode *out) {
    if(!out)return FGO_INVALID;
    if(!request||!*request||!strcmp(request,"auto")) {
        *out=width&&height&&(width<1920||height<1080)?(fgo_render_mode){"hdtv720",1280,720}:(fgo_render_mode){"hdtv1080",1920,1080};
    } else if(!strcmp(request,"hdtv720"))*out=(fgo_render_mode){"hdtv720",1280,720};
    else if(!strcmp(request,"hdtv1080"))*out=(fgo_render_mode){"hdtv1080",1920,1080};
    else if(!strcmp(request,"wqhd"))*out=(fgo_render_mode){"wqhd",2560,1440};
    /* the original's 1600x900 mode (display-mode table entry 12, option -wxga3) */
    else if(!strcmp(request,"wxga3"))*out=(fgo_render_mode){"wxga3",1600,900};
    /* 3840x2160: not in the original's table; the runner gives the game its wqhd mode with that entry's sizes
       (table 0x1315ee0 entry 17) replaced in its mapped copy of the image, so every consumer of the mode (renderer
       targets, the 2D layout's scale from its 1920x1080 reference, the touch panel) sees one consistent 16:9 mode */
    else if(!strcmp(request,"uhd"))*out=(fgo_render_mode){"uhd",3840,2160};
    /* the original's 16:10-class modes; it draws a 16:9 picture inside them with bars (no 1280x800 mode exists) */
    else if(!strcmp(request,"wxga"))*out=(fgo_render_mode){"wxga",1280,768};
    else if(!strcmp(request,"wuxga"))*out=(fgo_render_mode){"wuxga",1920,1200};
    else return FGO_INVALID;
    return FGO_OK;
}
fgo_status fgo_display_pixels(uint32_t *width,uint32_t *height) {
    if(!width||!height)return FGO_INVALID;
    *width=*height=0;
#ifdef FGO_HAVE_SDL3_VIDEO
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS,"1");
    if(!SDL_InitSubSystem(SDL_INIT_VIDEO))return FGO_UNAVAILABLE;
    const SDL_DisplayMode *mode=SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
    if(mode)fgo_presentation_pixels(mode->w,mode->h,mode->pixel_density,width,height);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return *width&&*height?FGO_OK:FGO_UNAVAILABLE;
#else
    return FGO_UNAVAILABLE;
#endif
}

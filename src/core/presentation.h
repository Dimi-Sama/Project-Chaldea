/* Pixel geometry shared by presentation and its inverse pointer transform. */
#ifndef FGO_PRESENTATION_H
#define FGO_PRESENTATION_H
#include <stdint.h>
#include <math.h>
/* SDL_DisplayMode.w/h are mode coordinates; pixel_density converts them to
   physical pixels (SDL_video.h). Reject unknown/invalid scales instead of
   silently treating logical display coordinates as pixels. */
static inline int fgo_presentation_pixels(int width,int height,double density,uint32_t *pw,uint32_t *ph) {
    if(!pw||!ph)return 0;
    *pw=*ph=0;
    if(width<=0||height<=0||!isfinite(density)||density<=0)return 0;
    double w=width*density,h=height*density;
    if(!isfinite(w)||!isfinite(h)||w<0.5||h<0.5||w>UINT32_MAX-0.5||h>UINT32_MAX-0.5)return 0;
    *pw=(uint32_t)(w+0.5);*ph=(uint32_t)(h+0.5);return 1;
}
typedef struct { uint32_t x,y,width,height; } fgo_presentation_rect;
static inline fgo_presentation_rect fgo_presentation_fit(uint32_t rw,uint32_t rh,uint32_t pw,uint32_t ph) {
    fgo_presentation_rect r={0,0,0,0};if(!rw||!rh||!pw||!ph)return r;
    if((uint64_t)pw*rh<=(uint64_t)ph*rw){r.width=pw;r.height=(uint32_t)((uint64_t)pw*rh/rw);}
    else{r.height=ph;r.width=(uint32_t)((uint64_t)ph*rw/rh);}
    if(!r.width)r.width=1;if(!r.height)r.height=1;
    r.x=(pw-r.width)/2;r.y=(ph-r.height)/2;return r;
}
/* Input is in physical top-left window coordinates. A press outside the content
   is ignored; an already held pointer can be clamped while crossing a bar. */
static inline int fgo_presentation_pointer(fgo_presentation_rect r,double x,double y,int clamp,uint16_t *px,uint16_t *py) {
    if(!r.width||!r.height||!px||!py)return 0;
    x-=r.x;y-=r.y;
    if(!clamp&&(x<0||y<0||x>=r.width||y>=r.height))return 0;
    *px=x<=0||r.width<=1?0:x>=r.width-1?UINT16_MAX:(uint16_t)(x*UINT16_MAX/(r.width-1));
    *py=y<=0||r.height<=1?0:y>=r.height-1?UINT16_MAX:(uint16_t)(y*UINT16_MAX/(r.height-1));return 1;
}
#endif

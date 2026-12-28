#include "ui_canvas.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui_font.inc"

uint32_t fgo_ui_rgba(uint32_t r,uint32_t g,uint32_t b,uint32_t a) {
    if(a>255)a=255;
    r=(r>255?255:r)*a/255;g=(g>255?255:g)*a/255;b=(b>255?255:b)*a/255;
    return r|(g<<8)|(b<<16)|(a<<24);
}
/* src-over of a premultiplied colour scaled by a coverage 0..255 */
static inline void blend(uint32_t *d,uint32_t c,uint32_t cov) {
    if(!cov)return;
    uint32_t sr=c&255,sg=(c>>8)&255,sb=(c>>16)&255,sa=c>>24;
    if(cov<255){sr=sr*cov/255;sg=sg*cov/255;sb=sb*cov/255;sa=sa*cov/255;}
    if(sa==255){*d=sr|(sg<<8)|(sb<<16)|(255u<<24);return;}
    const uint32_t v=*d,k=255-sa;
    const uint32_t r=sr+((v&255)*k+127)/255,g=sg+(((v>>8)&255)*k+127)/255,b=sb+(((v>>16)&255)*k+127)/255,a=sa+((v>>24)*k+127)/255;
    *d=(r>255?255:r)|((g>255?255:g)<<8)|((b>255?255:b)<<16)|((a>255?255:a)<<24);
}
void fgo_ui_clear(fgo_ui_canvas *c,uint32_t color) {
    if(!c||!c->px)return;
    for(int32_t y=0;y<c->h;++y){uint32_t *row=c->px+(size_t)y*c->stride;for(int32_t x=0;x<c->w;++x)row[x]=color;}
}
static int clip(const fgo_ui_canvas *c,int32_t *x,int32_t *y,int32_t *w,int32_t *h) {
    if(!c||!c->px||*w<=0||*h<=0)return 0;
    int32_t x0=*x<0?0:*x,y0=*y<0?0:*y,x1=*x+*w>c->w?c->w:*x+*w,y1=*y+*h>c->h?c->h:*y+*h;
    if(x1<=x0||y1<=y0)return 0;
    *x=x0;*y=y0;*w=x1-x0;*h=y1-y0;return 1;
}
void fgo_ui_fill_rect(fgo_ui_canvas *c,int32_t x,int32_t y,int32_t w,int32_t h,uint32_t color) {
    if(!clip(c,&x,&y,&w,&h))return;
    for(int32_t j=0;j<h;++j){uint32_t *row=c->px+(size_t)(y+j)*c->stride+x;for(int32_t i=0;i<w;++i)blend(row+i,color,255);}
}
static float clamp01(float v) { return v<0.0f?0.0f:v>1.0f?1.0f:v; }
/* coverage of pixel (px,py) by a rounded rectangle: 1 inside, falling to 0 over one pixel at the border */
static float round_cover(float px,float py,float x0,float y0,float x1,float y1,float r) {
    const float cx=px<x0+r?x0+r:px>x1-r?x1-r:px,cy=py<y0+r?y0+r:py>y1-r?y1-r:py;
    const float dx=px-cx,dy=py-cy;
    if(dx==0.0f&&dy==0.0f){ /* straight edges */
        const float e=fminf(fminf(px-x0,x1-px),fminf(py-y0,y1-py));return clamp01(e+0.5f);}
    return clamp01(r-sqrtf(dx*dx+dy*dy)+0.5f);
}
void fgo_ui_fill_round(fgo_ui_canvas *c,int32_t x,int32_t y,int32_t w,int32_t h,float radius,uint32_t color) {
    if(radius<0.5f){fgo_ui_fill_rect(c,x,y,w,h,color);return;}
    const float x0=(float)x,y0=(float)y,x1=(float)(x+w),y1=(float)(y+h);
    if(radius>w*0.5f)radius=w*0.5f;if(radius>h*0.5f)radius=h*0.5f;
    int32_t cx=x,cy=y,cw=w,ch=h;if(!clip(c,&cx,&cy,&cw,&ch))return;
    for(int32_t j=0;j<ch;++j){const float py=(float)(cy+j)+0.5f;uint32_t *row=c->px+(size_t)(cy+j)*c->stride;
        const int corner_row=py<y0+radius||py>y1-radius;
        for(int32_t i=0;i<cw;++i){const float px=(float)(cx+i)+0.5f;
            if(!corner_row&&px>x0+1.0f&&px<x1-1.0f){blend(row+cx+i,color,255);continue;}
            blend(row+cx+i,color,(uint32_t)(round_cover(px,py,x0,y0,x1,y1,radius)*255.0f+0.5f));}}
}
void fgo_ui_frame_round(fgo_ui_canvas *c,int32_t x,int32_t y,int32_t w,int32_t h,float radius,float t,uint32_t color) {
    if(!c||!c->px||w<=0||h<=0)return;
    const float x0=(float)x,y0=(float)y,x1=(float)(x+w),y1=(float)(y+h);
    if(radius>w*0.5f)radius=w*0.5f;if(radius>h*0.5f)radius=h*0.5f;
    const float ri=radius-t>0.0f?radius-t:0.0f;
    int32_t cx=x,cy=y,cw=w,ch=h;if(!clip(c,&cx,&cy,&cw,&ch))return;
    for(int32_t j=0;j<ch;++j){const float py=(float)(cy+j)+0.5f;uint32_t *row=c->px+(size_t)(cy+j)*c->stride;
        for(int32_t i=0;i<cw;++i){const float px=(float)(cx+i)+0.5f;
            const float outer=round_cover(px,py,x0,y0,x1,y1,radius),inner=round_cover(px,py,x0+t,y0+t,x1-t,y1-t,ri);
            const float cov=clamp01(outer-inner);if(cov>0.0f)blend(row+cx+i,color,(uint32_t)(cov*255.0f+0.5f));}}
}
void fgo_ui_ring(fgo_ui_canvas *c,float cx,float cy,float r,float t,uint32_t color) {
    if(!c||!c->px||r<=0.0f)return;
    int32_t x=(int32_t)floorf(cx-r-1),y=(int32_t)floorf(cy-r-1),w=(int32_t)ceilf(2*r+3),h=w;
    if(!clip(c,&x,&y,&w,&h))return;
    for(int32_t j=0;j<h;++j){const float py=(float)(y+j)+0.5f-cy;uint32_t *row=c->px+(size_t)(y+j)*c->stride;
        for(int32_t i=0;i<w;++i){const float px=(float)(x+i)+0.5f-cx,d=sqrtf(px*px+py*py);
            const float cov=clamp01(fminf(r-d,d-(r-t))+0.5f);if(cov>0.0f)blend(row+x+i,color,(uint32_t)(cov*255.0f+0.5f));}}
}
void fgo_ui_disc(fgo_ui_canvas *c,float cx,float cy,float r,uint32_t color) {
    if(!c||!c->px||r<=0.0f)return;
    int32_t x=(int32_t)floorf(cx-r-1),y=(int32_t)floorf(cy-r-1),w=(int32_t)ceilf(2*r+3),h=w;
    if(!clip(c,&x,&y,&w,&h))return;
    for(int32_t j=0;j<h;++j){const float py=(float)(y+j)+0.5f-cy;uint32_t *row=c->px+(size_t)(y+j)*c->stride;
        for(int32_t i=0;i<w;++i){const float px=(float)(x+i)+0.5f-cx;
            const float cov=clamp01(r-sqrtf(px*px+py*py)+0.5f);if(cov>0.0f)blend(row+x+i,color,(uint32_t)(cov*255.0f+0.5f));}}
}

/* A straight segment of thickness t: coverage from the pixel's distance to the segment. */
void fgo_ui_line(fgo_ui_canvas *c,float x0,float y0,float x1,float y1,float t,uint32_t color) {
    if(!c||!c->px||t<=0.0f)return;
    const float half=t*0.5f,pad=half+1.0f;
    int32_t x=(int32_t)floorf(fminf(x0,x1)-pad),y=(int32_t)floorf(fminf(y0,y1)-pad);
    int32_t w=(int32_t)ceilf(fabsf(x1-x0)+2*pad)+1,h=(int32_t)ceilf(fabsf(y1-y0)+2*pad)+1;
    if(!clip(c,&x,&y,&w,&h))return;
    const float dx=x1-x0,dy=y1-y0,len2=dx*dx+dy*dy;
    for(int32_t j=0;j<h;++j){const float py=(float)(y+j)+0.5f;uint32_t *row=c->px+(size_t)(y+j)*c->stride;
        for(int32_t i=0;i<w;++i){const float px=(float)(x+i)+0.5f;
            float u=len2>0.0f?((px-x0)*dx+(py-y0)*dy)/len2:0.0f;u=clamp01(u);
            const float qx=x0+dx*u-px,qy=y0+dy*u-py,cov=clamp01(half-sqrtf(qx*qx+qy*qy)+0.5f);
            if(cov>0.0f)blend(row+x+i,color,(uint32_t)(cov*255.0f+0.5f));}}
}
/* A soft round light: `color` (its alpha is the peak) fading smoothly to nothing at `radius`, in one pass. */
void fgo_ui_glow(fgo_ui_canvas *c,float cx,float cy,float radius,uint32_t color) {
    if(!c||!c->px||radius<=0.0f)return;
    int32_t x=(int32_t)floorf(cx-radius-1),y=(int32_t)floorf(cy-radius-1),w=(int32_t)ceilf(2*radius+3),h=w;
    if(!clip(c,&x,&y,&w,&h))return;
    const float inv=1.0f/radius;
    for(int32_t j=0;j<h;++j){const float py=(float)(y+j)+0.5f-cy;uint32_t *row=c->px+(size_t)(y+j)*c->stride;
        for(int32_t i=0;i<w;++i){const float px=(float)(x+i)+0.5f-cx,d=sqrtf(px*px+py*py)*inv;
            if(d>=1.0f)continue;const float f=1.0f-d;blend(row+x+i,color,(uint32_t)(f*f*255.0f+0.5f));}}
}

/* ---- text */
/* Masks: one fixed-size slot per glyph (the wide cell), so a glyph's mask is found by its table index. */
int fgo_ui_font_scale(fgo_ui_font *f,float scale) {
    if(!f)return 0;
    if(f->masks&&f->scale==scale)return 1;
    fgo_ui_font_free(f);
    if(!(scale>=0.75f&&scale<=6.0f))scale=scale<0.75f?0.75f:6.0f;
    const int32_t cw=(int32_t)ceilf(8.0f*scale),ww=(int32_t)ceilf(16.0f*scale),ch=(int32_t)ceilf(16.0f*scale);
    uint8_t *m=(uint8_t*)calloc((size_t)UI_FONT_COUNT*ww*ch,1);if(!m)return 0;
    /* exact box filter: each destination pixel covers [d/s,(d+1)/s) of the source cell */
    const float inv=1.0f/scale;
    for(int g=0;g<UI_FONT_COUNT;++g){uint8_t *out=m+(size_t)g*ww*ch;const int sw=ui_font_glyphs[g].wide?16:8;const int32_t w=ui_font_glyphs[g].wide?ww:cw;
        for(int32_t dy=0;dy<ch;++dy){const float sy0=dy*inv,sy1=(dy+1)*inv;
            for(int32_t dx=0;dx<w;++dx){const float sx0=dx*inv,sx1=(dx+1)*inv;float a=0.0f;
                for(int sy=(int)sy0;sy<16&&sy<sy1;++sy){const float oy=fminf(sy1,(float)(sy+1))-fmaxf(sy0,(float)sy);if(oy<=0.0f)continue;
                    const uint32_t bits=ui_font_glyphs[g].rows[sy];
                    for(int sx=(int)sx0;sx<sw&&sx<sx1;++sx){if(!((bits>>(15-sx))&1))continue;
                        const float ox=fminf(sx1,(float)(sx+1))-fmaxf(sx0,(float)sx);if(ox>0.0f)a+=ox*oy;}}
                a*=scale*scale;out[dy*ww+dx]=(uint8_t)(clamp01(a)*255.0f+0.5f);}}}
    f->scale=scale;f->cell_w=cw;f->wide_w=ww;f->cell_h=ch;f->masks=m;return 1;
}
void fgo_ui_font_free(fgo_ui_font *f) { if(f){free(f->masks);f->masks=NULL;f->cell_w=f->wide_w=f->cell_h=0;f->scale=0.0f;} }
static int glyph_index(uint32_t cp) {
    int lo=0,hi=UI_FONT_COUNT-1;
    while(lo<=hi){const int mid=(lo+hi)/2;const uint32_t c=ui_font_glyphs[mid].cp;if(c==cp)return mid;if(c<cp)lo=mid+1;else hi=mid-1;}
    return -1;
}
/* The next code point of UTF-8 text (malformed bytes are one U+FFFD each); the overlay's symbol codes 1..7 map to theirs. */
static uint32_t next_cp(const char **t) {
    const unsigned char *p=(const unsigned char *)*t;uint32_t cp;unsigned n;
    if(p[0]<0x80){*t+=1;cp=p[0];
        switch(cp){case FGO_UI_SYM_LEFT:return 0x25C0;case FGO_UI_SYM_RIGHT:return 0x25B6;case FGO_UI_SYM_UP:return 0x25B2;
            case FGO_UI_SYM_DOWN:return 0x25BC;case FGO_UI_SYM_TIMES:return 0xD7;case FGO_UI_SYM_MICRO:return 0xB5;case FGO_UI_SYM_DOT:return 0xB7;default:return cp;}}
    if((p[0]&0xe0)==0xc0){cp=p[0]&0x1f;n=1;}else if((p[0]&0xf0)==0xe0){cp=p[0]&0x0f;n=2;}else if((p[0]&0xf8)==0xf0){cp=p[0]&0x07;n=3;}else{*t+=1;return 0xFFFD;}
    for(unsigned i=1;i<=n;++i){if((p[i]&0xc0)!=0x80){*t+=i;return 0xFFFD;}cp=(cp<<6)|(p[i]&0x3f);}
    *t+=n+1;return cp;
}
/* a glyph's index, or -1 for a space; anything the subset lacks is a middle dot (wide text: a full-width one) */
static int glyph_of(uint32_t cp) {
    if(cp==' '||cp==0xA0)return -1;
    const int g=glyph_index(cp);if(g>=0)return g;
    return glyph_index(cp>=0x1100&&cp!=0xFFFD?0x30FB:0xB7);
}
static int32_t advance(const fgo_ui_font *f,uint32_t cp,int g) {
    const int wide=g>=0?ui_font_glyphs[g].wide:cp==0x3000;
    return (int32_t)lroundf((wide?16.0f:8.0f)*f->scale);
}
/* Unifont's cells are 8 (or 16) wide; the advance is the cell width, so ASCII layouts line up. */
int32_t fgo_ui_text_width(const fgo_ui_font *f,const char *t) {
    if(!f||!t)return 0;
    int32_t w=0;while(*t){const uint32_t cp=next_cp(&t);w+=advance(f,cp,glyph_of(cp));}return w;
}
int32_t fgo_ui_text(fgo_ui_canvas *c,const fgo_ui_font *f,int32_t x,int32_t y,const char *t,uint32_t color) {
    if(!f||!f->masks||!t)return 0;
    const int32_t x0=x;
    while(*t){
        const uint32_t cp=next_cp(&t);const int g=glyph_of(cp);const int32_t adv=advance(f,cp,g);
        if(g<0||!c||!c->px){x+=adv;continue;}
        const int32_t w=ui_font_glyphs[g].wide?f->wide_w:f->cell_w;
        const uint8_t *m=f->masks+(size_t)g*f->wide_w*f->cell_h;
        int32_t gx=x,gy=y,gw=w,gh=f->cell_h;
        if(clip(c,&gx,&gy,&gw,&gh))
            for(int32_t j=0;j<gh;++j){const uint8_t *mr=m+(size_t)(gy-y+j)*f->wide_w+(gx-x);uint32_t *row=c->px+(size_t)(gy+j)*c->stride+gx;
                for(int32_t i=0;i<gw;++i)if(mr[i])blend(row+i,color,mr[i]);}
        x+=adv;
    }
    return x-x0;
}
int32_t fgo_ui_text_shadow(fgo_ui_canvas *c,const fgo_ui_font *f,int32_t x,int32_t y,const char *t,uint32_t color) {
    const int32_t o=f&&f->scale>=1.5f?2:1;
    fgo_ui_text(c,f,x+o,y+o,t,fgo_ui_rgba(0,0,0,(color>>24)*3/4));
    return fgo_ui_text(c,f,x,y,t,color);
}
int32_t fgo_ui_text_fit(const fgo_ui_font *f,const char *t,int32_t max_w,char *out,size_t n) {
    if(!out||!n)return 0;
    out[0]=0;if(!f||!t)return 0;
    const int32_t full=fgo_ui_text_width(f,t);
    if(full<=max_w){snprintf(out,n,"%s",t);return full;}
    const int32_t dots=fgo_ui_text_width(f,"\xe2\x80\xa6");int32_t w=0;const char *p=t;size_t used=0;
    while(*p){const char *q=p;const uint32_t cp=next_cp(&q);const int32_t a=advance(f,cp,glyph_of(cp));
        if(w+a+dots>max_w||used+(size_t)(q-p)+4>n)break;memcpy(out+used,p,(size_t)(q-p));used+=(size_t)(q-p);w+=a;p=q;}
    memcpy(out+used,"\xe2\x80\xa6",4);return w+dots;
}

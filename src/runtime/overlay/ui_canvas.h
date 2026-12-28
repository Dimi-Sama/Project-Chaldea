#ifndef FGO_UI_CANVAS_H
#define FGO_UI_CANVAS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* In-game overlay: a small software canvas. Pixels are premultiplied RGBA8, one uint32_t each with R in the lowest
   byte (the byte order R,G,B,A in memory on a little-endian machine), so a backend uploads them as an RGBA8 image or
   reads them from a buffer and blends with (ONE, ONE_MINUS_SRC_ALPHA). Everything here is plain C on caller memory:
   no allocation except the glyph cache (fgo_ui_font_scale), no platform calls, no threads. */
typedef struct { uint32_t *px; int32_t w,h,stride; } fgo_ui_canvas; /* stride in pixels */

/* A premultiplied colour from straight r,g,b and alpha (0..255). */
uint32_t fgo_ui_rgba(uint32_t r,uint32_t g,uint32_t b,uint32_t a);
void fgo_ui_clear(fgo_ui_canvas *,uint32_t color);
/* Source-over blends, clipped to the canvas. Rectangles are x,y,w,h in pixels. */
void fgo_ui_fill_rect(fgo_ui_canvas *,int32_t x,int32_t y,int32_t w,int32_t h,uint32_t color);
void fgo_ui_fill_round(fgo_ui_canvas *,int32_t x,int32_t y,int32_t w,int32_t h,float radius,uint32_t color);
void fgo_ui_frame_round(fgo_ui_canvas *,int32_t x,int32_t y,int32_t w,int32_t h,float radius,float thickness,uint32_t color);
/* A ring (the virtual touch cursor): centre, outer radius, thickness. */
void fgo_ui_ring(fgo_ui_canvas *,float cx,float cy,float radius,float thickness,uint32_t color);
void fgo_ui_disc(fgo_ui_canvas *,float cx,float cy,float radius,uint32_t color);
/* A straight segment of thickness t, and a soft round light fading out at `radius` (the loading screen's artwork). */
void fgo_ui_line(fgo_ui_canvas *,float x0,float y0,float x1,float y1,float thickness,uint32_t color);
void fgo_ui_glow(fgo_ui_canvas *,float cx,float cy,float radius,uint32_t color);

/* Text: 8x16 Unifont cells drawn at a fractional scale with area coverage (anti-aliased, any scale 0.75..6).
   A font scale holds the glyph masks for one size; build one per size in use and keep it while the size is used. */
typedef struct { float scale; int32_t cell_w,wide_w,cell_h; uint8_t *masks; } fgo_ui_font;
int fgo_ui_font_scale(fgo_ui_font *,float scale); /* 0 on allocation failure (the font then draws nothing) */
void fgo_ui_font_free(fgo_ui_font *);
/* Text is UTF-8. The font is a subset of Unifont (ui_font.inc: ASCII, Latin-1, punctuation, arrows, geometric shapes,
   kana and full-width forms); a character outside it is a middle dot (a full-width one for East Asian text), malformed
   UTF-8 one per byte. Wide characters advance two cells. The symbol codes below draw the overlay's arrows and signs.
   Returns the advance in pixels. */
enum { FGO_UI_SYM_LEFT=0x01,FGO_UI_SYM_RIGHT=0x02,FGO_UI_SYM_UP=0x03,FGO_UI_SYM_DOWN=0x04,FGO_UI_SYM_TIMES=0x05,
       FGO_UI_SYM_MICRO=0x06,FGO_UI_SYM_DOT=0x07 };
int32_t fgo_ui_text(fgo_ui_canvas *,const fgo_ui_font *,int32_t x,int32_t y,const char *text,uint32_t color);
int32_t fgo_ui_text_width(const fgo_ui_font *,const char *text);
/* Text with a one-pixel dark outline below/right (readable on any game frame). */
int32_t fgo_ui_text_shadow(fgo_ui_canvas *,const fgo_ui_font *,int32_t x,int32_t y,const char *text,uint32_t color);
/* `text` shortened at a character boundary with a trailing ellipsis so that it is at most max_w pixels wide (unchanged
   when it fits), into out (n bytes). Returns its width. */
int32_t fgo_ui_text_fit(const fgo_ui_font *,const char *text,int32_t max_w,char *out,size_t n);
#ifdef __cplusplus
}
#endif
#endif

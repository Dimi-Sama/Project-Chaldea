#ifndef FGO_WINDOW_WIN32_H
#define FGO_WINDOW_WIN32_H
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "graphics.h"
/* Private host adapter; never included by portable public headers. */
typedef struct {
    HWND window; HDC dc;
    fgo_pointer_sink pointer_sink; void *pointer_user;
    uint32_t pointer_down; uint16_t pointer_x,pointer_y;
    /* Key / focus feed (host_input.h). aux_buttons: mouse buttons other than the pointer's that are down. */
    fgo_host_input_sink input_sink; void *input_user;
    uint32_t aux_buttons,aux_capture;
    /* WM_CHAR of this ANSI window: a double-byte character's lead byte waits for its trail byte */
    uint32_t text_lead;
    /* The player closed the window (Alt+F4, the close box): WM_CLOSE is recorded and the window hidden, not destroyed, so its
       device context lives until the owner's teardown (fgo_window_destroy). Backends report it as close_requested. */
    uint32_t close_requested;
    /* Scaled presentation with the aspect kept (fgo_window_set_content): the frame's size, drawn centred in the client
       with bars; pointer positions are then normalised to that content rectangle. 0 x 0: the whole client. */
    uint32_t content_w,content_h;
} fgo_window;
int fgo_window_create(fgo_window *, unsigned width, unsigned height, const char *title);
fgo_status fgo_window_set_pointer_sink(fgo_window *,fgo_pointer_sink,void *user);
/* Same ownership rules as the pointer sink. Installing a sink reports the current focus once
   (FOCUS_GAINED or FOCUS_LOST) so the consumer never has to guess its initial state. */
fgo_status fgo_window_set_input_sink(fgo_window *,fgo_host_input_sink,void *user);
/* Places the owned window for an interactive session (see fgo_window_place_interactive), brings it to the
   foreground and gives it keyboard focus, when the system allows it. */
fgo_status fgo_window_activate(fgo_window *);
/* 0 = not placed, 1 = framed and centred in the work area, 2 = borderless, centred on the monitor. The client
   size is unchanged in every case. */
int fgo_window_place_interactive(fgo_window *);
/* Borderless window covering its whole monitor. */
int fgo_window_fill_monitor(fgo_window *);
/* Placement under scaled presentation (Vulkan FGO_VK_SCALER): `fill`, or a render size whose framed window does not fit
   the work area, gives a borderless window covering the monitor; otherwise as fgo_window_place_interactive. */
int fgo_window_place_scaled(fgo_window *, uint32_t render_width, uint32_t render_height, int fill);
/* A framed window whose client is the frame's size when it fits the work area, otherwise the largest one of the frame's
   aspect that does, centred (scaled presentation draws the frame into it). */
int fgo_window_place_framed(fgo_window *, uint32_t frame_width, uint32_t frame_height);
/* The presented frame's size under aspect-kept scaled presentation (0 x 0: stretched over the client). */
void fgo_window_set_content(fgo_window *, uint32_t frame_width, uint32_t frame_height);
/* The window's monitor: whole size and work area in physical pixels, refresh rate in Hz (0 when unknown). 0 on failure. */
int fgo_window_monitor(fgo_window *, uint32_t *width, uint32_t *height, uint32_t *work_width, uint32_t *work_height, uint32_t *hz);
/* Validation only: queues the Windows message a press or release of this physical key (or non-primary mouse
   button) produces, on the owned window's own message queue. It is delivered by the next pump through the
   ordinary window procedure, exactly as a message from the keyboard driver is. */
fgo_status fgo_window_post_key(fgo_window *,uint32_t code,int down);
/* Physical key of a Windows key message (scan code set 1, bit 24 = extended): FGO_KEY_* or 0. */
uint32_t fgo_window_key_code(LPARAM key_message_lparam);
void fgo_window_destroy(fgo_window *);
void fgo_window_pump(void);
#endif

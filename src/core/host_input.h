#ifndef FGO_HOST_INPUT_H
#define FGO_HOST_INPUT_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Host key and focus events of an owned presentation surface. Platform neutral: a key is
   identified by its physical position (USB HID keyboard usage, page 7), never by a Windows
   virtual key or by the character the active layout prints, so a binding written as "w" is the
   same physical key on every layout and platform. Mouse buttons other than the primary one
   (which is the pointer of graphics.h) are reported as keys above the keyboard range.
   This is host input metadata: no game button, cabinet switch or guest layout is named here. */
enum {
    FGO_KEY_NONE=0,
    FGO_KEY_A=0x04,FGO_KEY_B,FGO_KEY_C,FGO_KEY_D,FGO_KEY_E,FGO_KEY_F,FGO_KEY_G,FGO_KEY_H,FGO_KEY_I,FGO_KEY_J,
    FGO_KEY_K,FGO_KEY_L,FGO_KEY_M,FGO_KEY_N,FGO_KEY_O,FGO_KEY_P,FGO_KEY_Q,FGO_KEY_R,FGO_KEY_S,FGO_KEY_T,
    FGO_KEY_U,FGO_KEY_V,FGO_KEY_W,FGO_KEY_X,FGO_KEY_Y,FGO_KEY_Z,
    FGO_KEY_1=0x1e,FGO_KEY_2,FGO_KEY_3,FGO_KEY_4,FGO_KEY_5,FGO_KEY_6,FGO_KEY_7,FGO_KEY_8,FGO_KEY_9,FGO_KEY_0,
    FGO_KEY_ENTER=0x28,FGO_KEY_ESCAPE,FGO_KEY_BACKSPACE,FGO_KEY_TAB,FGO_KEY_SPACE,FGO_KEY_MINUS,FGO_KEY_EQUALS,
    FGO_KEY_LEFT_BRACKET,FGO_KEY_RIGHT_BRACKET,FGO_KEY_BACKSLASH,FGO_KEY_SEMICOLON=0x33,FGO_KEY_APOSTROPHE,
    FGO_KEY_GRAVE,FGO_KEY_COMMA,FGO_KEY_PERIOD,FGO_KEY_SLASH,FGO_KEY_CAPS_LOCK,
    FGO_KEY_F1=0x3a,FGO_KEY_F2,FGO_KEY_F3,FGO_KEY_F4,FGO_KEY_F5,FGO_KEY_F6,FGO_KEY_F7,FGO_KEY_F8,FGO_KEY_F9,
    FGO_KEY_F10,FGO_KEY_F11,FGO_KEY_F12,
    FGO_KEY_SCROLL_LOCK=0x47,FGO_KEY_INSERT=0x49,FGO_KEY_HOME,FGO_KEY_PAGE_UP,FGO_KEY_DELETE,FGO_KEY_END,
    FGO_KEY_PAGE_DOWN,FGO_KEY_RIGHT,FGO_KEY_LEFT,FGO_KEY_DOWN,FGO_KEY_UP,
    FGO_KEY_KP_DIVIDE=0x54,FGO_KEY_KP_MULTIPLY,FGO_KEY_KP_MINUS,FGO_KEY_KP_PLUS,FGO_KEY_KP_ENTER,
    FGO_KEY_KP_1,FGO_KEY_KP_2,FGO_KEY_KP_3,FGO_KEY_KP_4,FGO_KEY_KP_5,FGO_KEY_KP_6,FGO_KEY_KP_7,FGO_KEY_KP_8,
    FGO_KEY_KP_9,FGO_KEY_KP_0,FGO_KEY_KP_PERIOD,FGO_KEY_NON_US_BACKSLASH,
    FGO_KEY_LEFT_CTRL=0xe0,FGO_KEY_LEFT_SHIFT,FGO_KEY_LEFT_ALT,FGO_KEY_LEFT_GUI,
    FGO_KEY_RIGHT_CTRL,FGO_KEY_RIGHT_SHIFT,FGO_KEY_RIGHT_ALT,FGO_KEY_RIGHT_GUI,
    FGO_KEY_MOUSE_RIGHT=0x101,FGO_KEY_MOUSE_MIDDLE,FGO_KEY_MOUSE_X1,FGO_KEY_MOUSE_X2,
    FGO_KEY_LIMIT=0x110
};
/* KEY_DOWN is delivered once per physical press (auto-repeat is filtered by the surface);
   FOCUS_LOST means every key is to be considered released, without a KEY_UP for each. */
/* TEXT: one typed character (code = its Unicode scalar value), after the KEY_DOWN that produced it, including characters an
   input method composed; delivered only where the surface supports text input. */
enum { FGO_HOST_KEY_DOWN=1,FGO_HOST_KEY_UP=2,FGO_HOST_FOCUS_LOST=3,FGO_HOST_FOCUS_GAINED=4,FGO_HOST_TEXT=5 };
typedef struct { uint32_t kind,code; } fgo_host_input_event;
typedef void (*fgo_host_input_sink)(void *,const fgo_host_input_event *);
#ifdef __cplusplus
}
#endif
#endif

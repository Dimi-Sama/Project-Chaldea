#include "window_win32.h"
#include "presentation.h"
#include <string.h>
#include <stdlib.h>
#ifndef FGO_WINDOW_CLASS
#define FGO_WINDOW_CLASS "FGOOwnedRenderer001"
#endif
static uint16_t normalized(LONG point,LONG first,LONG end) {
    LONG span=end-first;
    if(span<=1 || point<=first)return 0;
    if(point>=end-1)return UINT16_MAX;
    return (uint16_t)(((uint64_t)(point-first)*UINT16_MAX)/(uint64_t)(span-1));
}
static int pointer_position(fgo_window *window,LPARAM position) {
    RECT rect;
    if(!GetClientRect(window->window,&rect) || rect.right<=rect.left || rect.bottom<=rect.top)return 0;
    /* LPARAM client coordinates are signed 16-bit values, including positions
       beyond the client while the owned pointer holds mouse capture. */
    if(window->content_w && window->content_h){
        /* aspect-kept presentation: the content rectangle the backend draws into (presentation.h); a press on a bar is
           not a press, a held pointer is clamped to the picture */
        const fgo_presentation_rect r=fgo_presentation_fit(window->content_w,window->content_h,(uint32_t)(rect.right-rect.left),(uint32_t)(rect.bottom-rect.top));
        uint16_t px=0,py=0;
        if(!fgo_presentation_pointer(r,(double)(int16_t)(uint16_t)LOWORD(position),(double)(int16_t)(uint16_t)HIWORD(position),window->pointer_down!=0,&px,&py))return 0;
        window->pointer_x=px;window->pointer_y=py;return 1;
    }
    window->pointer_x=normalized((int16_t)(uint16_t)LOWORD(position),rect.left,rect.right);
    window->pointer_y=normalized((int16_t)(uint16_t)HIWORD(position),rect.top,rect.bottom);
    return 1;
}
static void pointer_emit(fgo_window *window,uint32_t kind) {
    fgo_pointer_event event={kind,window->pointer_x,window->pointer_y};
    fgo_pointer_sink sink=window->pointer_sink;void *user=window->pointer_user;
    if(sink)sink(user,&event);
}
static void pointer_reset(fgo_window *window) {
    if(!window->pointer_down)return;
    window->pointer_down=0;
    if(GetCapture()==window->window && !window->aux_buttons)ReleaseCapture();
    pointer_emit(window,FGO_POINTER_RESET);
}
/* Scan code set 1 to physical key. Index = scan code; the second table is the E0-prefixed set. */
static const uint8_t scan_plain[0x59]={
    0,FGO_KEY_ESCAPE,FGO_KEY_1,FGO_KEY_2,FGO_KEY_3,FGO_KEY_4,FGO_KEY_5,FGO_KEY_6,FGO_KEY_7,FGO_KEY_8,FGO_KEY_9,FGO_KEY_0,
    FGO_KEY_MINUS,FGO_KEY_EQUALS,FGO_KEY_BACKSPACE,FGO_KEY_TAB,
    FGO_KEY_Q,FGO_KEY_W,FGO_KEY_E,FGO_KEY_R,FGO_KEY_T,FGO_KEY_Y,FGO_KEY_U,FGO_KEY_I,FGO_KEY_O,FGO_KEY_P,
    FGO_KEY_LEFT_BRACKET,FGO_KEY_RIGHT_BRACKET,FGO_KEY_ENTER,FGO_KEY_LEFT_CTRL,
    FGO_KEY_A,FGO_KEY_S,FGO_KEY_D,FGO_KEY_F,FGO_KEY_G,FGO_KEY_H,FGO_KEY_J,FGO_KEY_K,FGO_KEY_L,
    FGO_KEY_SEMICOLON,FGO_KEY_APOSTROPHE,FGO_KEY_GRAVE,FGO_KEY_LEFT_SHIFT,FGO_KEY_BACKSLASH,
    FGO_KEY_Z,FGO_KEY_X,FGO_KEY_C,FGO_KEY_V,FGO_KEY_B,FGO_KEY_N,FGO_KEY_M,FGO_KEY_COMMA,FGO_KEY_PERIOD,FGO_KEY_SLASH,
    FGO_KEY_RIGHT_SHIFT,FGO_KEY_KP_MULTIPLY,FGO_KEY_LEFT_ALT,FGO_KEY_SPACE,FGO_KEY_CAPS_LOCK,
    FGO_KEY_F1,FGO_KEY_F2,FGO_KEY_F3,FGO_KEY_F4,FGO_KEY_F5,FGO_KEY_F6,FGO_KEY_F7,FGO_KEY_F8,FGO_KEY_F9,FGO_KEY_F10,
    0,FGO_KEY_SCROLL_LOCK,FGO_KEY_KP_7,FGO_KEY_KP_8,FGO_KEY_KP_9,FGO_KEY_KP_MINUS,FGO_KEY_KP_4,FGO_KEY_KP_5,FGO_KEY_KP_6,
    FGO_KEY_KP_PLUS,FGO_KEY_KP_1,FGO_KEY_KP_2,FGO_KEY_KP_3,FGO_KEY_KP_0,FGO_KEY_KP_PERIOD,
    0,0,FGO_KEY_NON_US_BACKSLASH,FGO_KEY_F11,FGO_KEY_F12};
uint32_t fgo_window_key_code(LPARAM b) {
    const uint32_t scan=(uint32_t)((b>>16)&0xff),extended=(uint32_t)((b>>24)&1);
    if(!extended)return scan<sizeof scan_plain?scan_plain[scan]:0;
    switch(scan){
    case 0x1c:return FGO_KEY_KP_ENTER; case 0x1d:return FGO_KEY_RIGHT_CTRL; case 0x35:return FGO_KEY_KP_DIVIDE;
    case 0x38:return FGO_KEY_RIGHT_ALT; case 0x47:return FGO_KEY_HOME; case 0x48:return FGO_KEY_UP;
    case 0x49:return FGO_KEY_PAGE_UP; case 0x4b:return FGO_KEY_LEFT; case 0x4d:return FGO_KEY_RIGHT;
    case 0x4f:return FGO_KEY_END; case 0x50:return FGO_KEY_DOWN; case 0x51:return FGO_KEY_PAGE_DOWN;
    case 0x52:return FGO_KEY_INSERT; case 0x53:return FGO_KEY_DELETE; case 0x5b:return FGO_KEY_LEFT_GUI;
    case 0x5c:return FGO_KEY_RIGHT_GUI; default:return 0;
    }
}
static void input_emit(fgo_window *window,uint32_t kind,uint32_t code) {
    fgo_host_input_event event={kind,code};
    fgo_host_input_sink sink=window->input_sink;void *user=window->input_user;
    if(sink)sink(user,&event);
}
static void aux_button(fgo_window *window,uint32_t code,int down) {
    const uint32_t bit=1u<<(code-FGO_KEY_MOUSE_RIGHT);
    if(down){
        if(window->aux_buttons&bit)return;
        /* Capture so that the release is seen even when it happens outside the client area. */
        if(!window->aux_buttons && GetCapture()!=window->window){SetCapture(window->window);window->aux_capture=1;}
        window->aux_buttons|=bit;input_emit(window,FGO_HOST_KEY_DOWN,code);
    } else {
        if(!(window->aux_buttons&bit))return;
        window->aux_buttons&=~bit;input_emit(window,FGO_HOST_KEY_UP,code);
        if(!window->aux_buttons && window->aux_capture){
            window->aux_capture=0;
            if(!window->pointer_down && GetCapture()==window->window)ReleaseCapture();
        }
    }
}
/* Capture went to another window: the releases will not arrive here. */
static void aux_reset(fgo_window *window) {
    for(uint32_t code=FGO_KEY_MOUSE_RIGHT;code<=FGO_KEY_MOUSE_X2;++code)
        if(window->aux_buttons&(1u<<(code-FGO_KEY_MOUSE_RIGHT))){
            window->aux_buttons&=~(1u<<(code-FGO_KEY_MOUSE_RIGHT));input_emit(window,FGO_HOST_KEY_UP,code);
        }
    window->aux_capture=0;
}
static LRESULT CALLBACK window_proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if(m==WM_NCCREATE){
        fgo_window *window=(fgo_window *)((CREATESTRUCTA *)b)->lpCreateParams;
        if(window){window->window=w;SetWindowLongPtrA(w,GWLP_USERDATA,(LONG_PTR)window);}
    }
    fgo_window *window=(fgo_window *)GetWindowLongPtrA(w,GWLP_USERDATA);
    if(window && m==WM_NCDESTROY){
        window->pointer_sink=NULL;window->pointer_user=NULL;window->pointer_down=0;
        window->input_sink=NULL;window->input_user=NULL;window->aux_buttons=0;window->aux_capture=0;
        SetWindowLongPtrA(w,GWLP_USERDATA,0);
    }
    if(window && m==WM_CLOSE){
        window->close_requested=1;
        /* Process-local shutdown diagnostic: close still reaches the ordinary
           teardown; only hiding before native destruction can be disabled. */
        const char *hide=getenv("FGO_WINDOW_CLOSE_HIDE");
        if(!hide||strcmp(hide,"0"))ShowWindow(w,SW_HIDE);
        return 0;
    }
    if(window && window->input_sink){
        switch(m){
        case WM_KEYDOWN: case WM_SYSKEYDOWN: {
            /* Bit 30: the key was already down, i.e. this is keyboard auto-repeat. */
            const uint32_t code=fgo_window_key_code(b);
            if(code && !(b&((LPARAM)1<<30)))input_emit(window,FGO_HOST_KEY_DOWN,code);
            if(m==WM_KEYDOWN)return 0;
            break; /* system keys keep their default handling (Alt+F4, the window menu) */
        }
        case WM_KEYUP: case WM_SYSKEYUP: {
            const uint32_t code=fgo_window_key_code(b);
            if(code)input_emit(window,FGO_HOST_KEY_UP,code);
            if(m==WM_KEYUP)return 0;
            break;
        }
        case WM_CHAR: {
            /* Typed text (host_input.h FGO_HOST_TEXT): the window is ANSI, so a character arrives in the active code page,
               a double-byte one as two messages (lead byte, then trail byte); it is converted to its Unicode value here. */
            const unsigned char byte=(unsigned char)a;char mb[2];int n=0;WCHAR wide[2];
            if(window->text_lead){mb[0]=(char)window->text_lead;mb[1]=(char)byte;n=2;window->text_lead=0;}
            else if(IsDBCSLeadByte(byte)){window->text_lead=byte;return 0;}
            else{mb[0]=(char)byte;n=1;}
            const int w=MultiByteToWideChar(CP_ACP,0,mb,n,wide,2);
            if(w>=1){uint32_t cp=wide[0];if(w==2&&wide[0]>=0xd800&&wide[0]<0xdc00&&wide[1]>=0xdc00&&wide[1]<0xe000)cp=0x10000+((cp-0xd800)<<10)+(wide[1]-0xdc00);
                if(cp>=0x20&&cp!=0x7f)input_emit(window,FGO_HOST_TEXT,cp);}
            return 0;
        }
        case WM_RBUTTONDOWN: aux_button(window,FGO_KEY_MOUSE_RIGHT,1);return 0;
        case WM_RBUTTONUP: aux_button(window,FGO_KEY_MOUSE_RIGHT,0);return 0;
        case WM_MBUTTONDOWN: aux_button(window,FGO_KEY_MOUSE_MIDDLE,1);return 0;
        case WM_MBUTTONUP: aux_button(window,FGO_KEY_MOUSE_MIDDLE,0);return 0;
        case WM_XBUTTONDOWN: aux_button(window,HIWORD(a)==XBUTTON1?FGO_KEY_MOUSE_X1:FGO_KEY_MOUSE_X2,1);return TRUE;
        case WM_XBUTTONUP: aux_button(window,HIWORD(a)==XBUTTON1?FGO_KEY_MOUSE_X1:FGO_KEY_MOUSE_X2,0);return TRUE;
        case WM_CAPTURECHANGED:
            if((HWND)b!=w)aux_reset(window);
            break;
        case WM_SETFOCUS:
            input_emit(window,FGO_HOST_FOCUS_GAINED,0);
            break;
        case WM_KILLFOCUS:
            window->aux_buttons=0;
            if(window->aux_capture){window->aux_capture=0;if(!window->pointer_down && GetCapture()==w)ReleaseCapture();}
            input_emit(window,FGO_HOST_FOCUS_LOST,0);
            break;
        }
    }
    if(window && window->pointer_sink){
        switch(m){
        case WM_LBUTTONDOWN:
            if(!window->pointer_down && pointer_position(window,b)){
                window->pointer_down=1;SetCapture(w);
                if(GetCapture()!=w){window->pointer_down=0;return 0;}
                pointer_emit(window,FGO_POINTER_DOWN);
            }
            return 0;
        case WM_MOUSEMOVE:
            if(window->pointer_down && pointer_position(window,b))pointer_emit(window,FGO_POINTER_MOVE);
            return 0;
        case WM_LBUTTONUP:
            if(window->pointer_down){
                if(!pointer_position(window,b)){pointer_reset(window);return 0;}
                window->pointer_down=0;
                if(GetCapture()==w && !window->aux_buttons)ReleaseCapture();
                pointer_emit(window,FGO_POINTER_UP);
            }
            return 0;
        case WM_KILLFOCUS:
        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
            pointer_reset(window);
            break;
        }
    }
    if (m == WM_GETMINMAXINFO) {
        /* Default maximum tracking size clips a 1080 client on a 1080 desktop
           during CreateWindow. Owned runtime surfaces may extend beyond the
           work area; preserve their requested client size, up to 4096 pixels. */
        LRESULT result=DefWindowProcA(w,m,a,b);
        MINMAXINFO *limits=(MINMAXINFO *)b;
        if(limits->ptMaxTrackSize.x<4224)limits->ptMaxTrackSize.x=4224;
        if(limits->ptMaxTrackSize.y<4224)limits->ptMaxTrackSize.y=4224;
        return result;
    }
    return DefWindowProcA(w, m, a, b);
}
int fgo_window_create(fgo_window *out, unsigned width, unsigned height, const char *title) {
    if(!out)return 0;
    memset(out,0,sizeof *out);
    WNDCLASSA cls = {0};
    cls.style = CS_OWNDC; cls.lpfnWndProc = window_proc;
    cls.hInstance = GetModuleHandleA(NULL); cls.lpszClassName = FGO_WINDOW_CLASS;
    /* The window is on screen from the start but has nothing to show until the renderer presents its first frame (seconds on a
       cold start): a dark background, the colour of the launcher's loading window, instead of the white of a window that was
       never painted. The first presented frame covers it. */
    cls.hbrBackground = CreateSolidBrush(RGB(6, 10, 20));
    if (!RegisterClassA(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 0;
    RECT rect = {0, 0, (LONG)width, (LONG)height};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    out->window = CreateWindowA(cls.lpszClassName, title, WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
        NULL, NULL, cls.hInstance, out);
    if (!out->window) return 0;
    out->dc = GetDC(out->window);
    if (!out->dc) { DestroyWindow(out->window); out->window = NULL; return 0; }
    ShowWindow(out->window, SW_SHOWNOACTIVATE); fgo_window_pump(); return 1;
}
/* A window the user closed (Alt+F4, the close box: DefWindowProc destroys it) already detached both sinks in
   WM_NCDESTROY. Detaching again is then a completed no-op, so the runtime's teardown, which detaches its sinks before the
   game's exit functions run, is not refused by a window that no longer exists. Attaching to it stays invalid. */
static int detach_from_destroyed(fgo_window *window,const void *sink) {
    if(sink || !window || (window->window && IsWindow(window->window)))return 0;
    window->pointer_sink=NULL;window->pointer_user=NULL;window->pointer_down=0;
    window->input_sink=NULL;window->input_user=NULL;window->aux_buttons=0;window->aux_capture=0;
    return 1;
}
fgo_status fgo_window_set_pointer_sink(fgo_window *window,fgo_pointer_sink sink,void *user) {
    if(detach_from_destroyed(window,(const void *)sink))return FGO_OK;
    if(!window || !IsWindow(window->window) ||
       GetWindowThreadProcessId(window->window,NULL)!=GetCurrentThreadId())return FGO_INVALID;
    /* Detach first: the synchronous WM_CAPTURECHANGED caused by ReleaseCapture
       cannot call either an old user or a newly attached sink. */
    window->pointer_sink=NULL;window->pointer_user=NULL;window->pointer_down=0;
    window->pointer_x=0;window->pointer_y=0;
    if(GetCapture()==window->window)ReleaseCapture();
    window->pointer_user=sink?user:NULL;window->pointer_sink=sink;
    return FGO_OK;
}
fgo_status fgo_window_set_input_sink(fgo_window *window,fgo_host_input_sink sink,void *user) {
    if(detach_from_destroyed(window,(const void *)sink))return FGO_OK;
    if(!window || !IsWindow(window->window) ||
       GetWindowThreadProcessId(window->window,NULL)!=GetCurrentThreadId())return FGO_INVALID;
    window->input_sink=NULL;window->input_user=NULL;window->aux_buttons=0;
    if(window->aux_capture){window->aux_capture=0;if(!window->pointer_down && GetCapture()==window->window)ReleaseCapture();}
    window->input_user=sink?user:NULL;window->input_sink=sink;
    if(sink)input_emit(window,GetFocus()==window->window?FGO_HOST_FOCUS_GAINED:FGO_HOST_FOCUS_LOST,0);
    return FGO_OK;
}
fgo_status fgo_window_post_key(fgo_window *window,uint32_t code,int down) {
    if(!window || !IsWindow(window->window) || !code || code>=FGO_KEY_LIMIT)return FGO_INVALID;
    if(code>=FGO_KEY_MOUSE_RIGHT){
        static const UINT message[4][2]={{WM_RBUTTONUP,WM_RBUTTONDOWN},{WM_MBUTTONUP,WM_MBUTTONDOWN},{WM_XBUTTONUP,WM_XBUTTONDOWN},{WM_XBUTTONUP,WM_XBUTTONDOWN}};
        if(code>FGO_KEY_MOUSE_X2)return FGO_INVALID;
        const unsigned index=code-FGO_KEY_MOUSE_RIGHT;
        const WPARAM extra=index==2?MAKEWPARAM(0,XBUTTON1):index==3?MAKEWPARAM(0,XBUTTON2):0;
        return PostMessageA(window->window,message[index][down!=0],extra,MAKELPARAM(window->pointer_x,window->pointer_y))?FGO_OK:FGO_UNAVAILABLE;
    }
    /* The scan code of the physical key: the inverse of fgo_window_key_code. */
    LPARAM position=0;
    for(unsigned extended=0;extended<2 && !position;++extended)
        for(unsigned scan=1;scan<0x80;++scan){
            const LPARAM candidate=(LPARAM)(1u|(scan<<16)|(extended<<24));
            if(fgo_window_key_code(candidate)==code){position=candidate;break;}
        }
    if(!position)return FGO_INVALID;
    const UINT scan=(UINT)((position>>16)&0xff)|(((position>>24)&1)?0xe000u:0u);
    const WPARAM virtual_key=MapVirtualKeyA(scan,3 /* MAPVK_VSC_TO_VK_EX */);
    if(!down)position|=(LPARAM)0xc0000000u; /* previous state down, transition up */
    return PostMessageA(window->window,down?WM_KEYDOWN:WM_KEYUP,virtual_key,position)?FGO_OK:FGO_UNAVAILABLE;
}
/* Where an interactive window goes. The client size is the render size and is never changed here (the surface
   contract checks it). A framed window that fits the monitor's work area is centred in it. One that does not fit
   (a 1920x1080 client on a 1920x1080 desktop: the frame pushes the bottom of the picture off the screen) loses
   its frame and is centred on the monitor, which is borderless full screen when the two sizes are equal. On a
   monitor smaller than the client the picture is cut at the edges: scaled presentation does not exist yet. */
int fgo_window_place_interactive(fgo_window *window) {
    RECT client;MONITORINFO monitor;memset(&monitor,0,sizeof monitor);monitor.cbSize=sizeof monitor;
    if(!window || !IsWindow(window->window) || !GetClientRect(window->window,&client) ||
       !GetMonitorInfoA(MonitorFromWindow(window->window,MONITOR_DEFAULTTOPRIMARY),&monitor))return 0;
    const LONG width=client.right-client.left,height=client.bottom-client.top;
    RECT framed={0,0,width,height};AdjustWindowRect(&framed,WS_OVERLAPPEDWINDOW,FALSE);
    const LONG framed_width=framed.right-framed.left,framed_height=framed.bottom-framed.top;
    const RECT *work=&monitor.rcWork,*whole=&monitor.rcMonitor;
    if(framed_width<=work->right-work->left && framed_height<=work->bottom-work->top){
        SetWindowLongPtrA(window->window,GWL_STYLE,WS_OVERLAPPEDWINDOW|WS_VISIBLE);
        SetWindowPos(window->window,NULL,work->left+(work->right-work->left-framed_width)/2,
                     work->top+(work->bottom-work->top-framed_height)/2,framed_width,framed_height,SWP_FRAMECHANGED|SWP_NOZORDER);
        return 1;
    }
    SetWindowLongPtrA(window->window,GWL_STYLE,WS_POPUP|WS_VISIBLE);
    SetWindowPos(window->window,NULL,whole->left+(whole->right-whole->left-width)/2,
                 whole->top+(whole->bottom-whole->top-height)/2,width,height,SWP_FRAMECHANGED|SWP_NOZORDER);
    return 2;
}
int fgo_window_place_framed(fgo_window *window,uint32_t frame_width,uint32_t frame_height) {
    MONITORINFO monitor;memset(&monitor,0,sizeof monitor);monitor.cbSize=sizeof monitor;
    if(!window || !IsWindow(window->window) || !frame_width || !frame_height ||
       !GetMonitorInfoA(MonitorFromWindow(window->window,MONITOR_DEFAULTTOPRIMARY),&monitor))return 0;
    RECT border={0,0,0,0};AdjustWindowRect(&border,WS_OVERLAPPEDWINDOW,FALSE);
    const LONG bw=border.right-border.left,bh=border.bottom-border.top;
    const RECT *work=&monitor.rcWork;const LONG aw=work->right-work->left-bw,ah=work->bottom-work->top-bh;
    if(aw<=0||ah<=0)return 0;
    LONG w=(LONG)frame_width,h=(LONG)frame_height;
    if(w>aw||h>ah){const double kw=(double)aw/w,kh=(double)ah/h,k=kw<kh?kw:kh;w=(LONG)(w*k);h=(LONG)(h*k);}
    SetWindowLongPtrA(window->window,GWL_STYLE,WS_OVERLAPPEDWINDOW|WS_VISIBLE);
    SetWindowPos(window->window,NULL,work->left+(work->right-work->left-(w+bw))/2,work->top+(work->bottom-work->top-(h+bh))/2,w+bw,h+bh,SWP_FRAMECHANGED|SWP_NOZORDER);
    return 1;
}
void fgo_window_set_content(fgo_window *window,uint32_t frame_width,uint32_t frame_height) {
    if(!window)return;
    window->content_w=frame_width&&frame_height?frame_width:0;window->content_h=frame_width&&frame_height?frame_height:0;
}
int fgo_window_monitor(fgo_window *window,uint32_t *width,uint32_t *height,uint32_t *work_width,uint32_t *work_height,uint32_t *hz) {
    MONITORINFOEXA monitor;memset(&monitor,0,sizeof monitor);monitor.cbSize=sizeof monitor;
    if(!window || !IsWindow(window->window) || !GetMonitorInfoA(MonitorFromWindow(window->window,MONITOR_DEFAULTTOPRIMARY),(MONITORINFO *)&monitor))return 0;
    if(width)*width=(uint32_t)(monitor.rcMonitor.right-monitor.rcMonitor.left);
    if(height)*height=(uint32_t)(monitor.rcMonitor.bottom-monitor.rcMonitor.top);
    if(work_width)*work_width=(uint32_t)(monitor.rcWork.right-monitor.rcWork.left);
    if(work_height)*work_height=(uint32_t)(monitor.rcWork.bottom-monitor.rcWork.top);
    if(hz){DEVMODEA mode;memset(&mode,0,sizeof mode);mode.dmSize=sizeof mode;
        *hz=EnumDisplaySettingsA(monitor.szDevice,ENUM_CURRENT_SETTINGS,&mode)&&mode.dmDisplayFrequency>1?(uint32_t)mode.dmDisplayFrequency:0;}
    return 1;
}
int fgo_window_fill_monitor(fgo_window *window) {
    MONITORINFO monitor;memset(&monitor,0,sizeof monitor);monitor.cbSize=sizeof monitor;
    if(!window || !IsWindow(window->window) || !GetMonitorInfoA(MonitorFromWindow(window->window,MONITOR_DEFAULTTOPRIMARY),&monitor))return 0;
    const RECT *whole=&monitor.rcMonitor;
    SetWindowLongPtrA(window->window,GWL_STYLE,WS_POPUP|WS_VISIBLE);
    SetWindowPos(window->window,NULL,whole->left,whole->top,whole->right-whole->left,whole->bottom-whole->top,SWP_FRAMECHANGED|SWP_NOZORDER);
    return 1;
}
int fgo_window_place_scaled(fgo_window *window,uint32_t render_width,uint32_t render_height,int fill) {
    MONITORINFO monitor;memset(&monitor,0,sizeof monitor);monitor.cbSize=sizeof monitor;
    if(!window || !IsWindow(window->window) || !GetMonitorInfoA(MonitorFromWindow(window->window,MONITOR_DEFAULTTOPRIMARY),&monitor))return 0;
    RECT framed={0,0,(LONG)render_width,(LONG)render_height};AdjustWindowRect(&framed,WS_OVERLAPPEDWINDOW,FALSE);
    const RECT *work=&monitor.rcWork;
    if(fill || framed.right-framed.left>work->right-work->left || framed.bottom-framed.top>work->bottom-work->top)return fgo_window_fill_monitor(window);
    SetWindowLongPtrA(window->window,GWL_STYLE,WS_OVERLAPPEDWINDOW|WS_VISIBLE);
    SetWindowPos(window->window,NULL,work->left+(work->right-work->left-(framed.right-framed.left))/2,work->top+(work->bottom-work->top-(framed.bottom-framed.top))/2,
                 framed.right-framed.left,framed.bottom-framed.top,SWP_FRAMECHANGED|SWP_NOZORDER);
    return 1;
}
fgo_status fgo_window_activate(fgo_window *window) {
    if(!window || !IsWindow(window->window) ||
       GetWindowThreadProcessId(window->window,NULL)!=GetCurrentThreadId())return FGO_INVALID;
    fgo_window_place_interactive(window);
    ShowWindow(window->window,SW_SHOW);
    SetForegroundWindow(window->window);SetFocus(window->window);
    return GetFocus()==window->window?FGO_OK:FGO_UNAVAILABLE;
}
void fgo_window_destroy(fgo_window *w) {
    if(!w)return;
    if(IsWindow(w->window)){fgo_window_set_pointer_sink(w,NULL,NULL);fgo_window_set_input_sink(w,NULL,NULL);}
    if (w->dc) ReleaseDC(w->window, w->dc);
    if (w->window) DestroyWindow(w->window);
    w->window = NULL; w->dc = NULL;
    w->pointer_sink=NULL;w->pointer_user=NULL;w->pointer_down=0;w->pointer_x=0;w->pointer_y=0;
    w->input_sink=NULL;w->input_user=NULL;w->aux_buttons=0;w->aux_capture=0;
}
void fgo_window_pump(void) { MSG msg; while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); } }

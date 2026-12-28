/* Owned Win32 fixture only: key, mouse-button and focus messages sent to the HWND created below reach the host input
   sink as physical keys, and from there the logical gameplay layer. No game, unrelated window or device is used. */
#include "window_win32.h"
#include "game_input.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(test) do { checks++;if(!(test)){fprintf(stderr,"window input contract line %d: %s\n",__LINE__,#test);return 1;} } while(0)
static unsigned checks;
typedef struct { fgo_host_input_event events[64]; unsigned count; } recorder;
static void record(void *user,const fgo_host_input_event *event) {
    recorder *out=user;
    if(out->count<64)out->events[out->count++]=*event;
}
static void ignore_pointer(void *user,const fgo_pointer_event *event) { (void)user;(void)event; }
/* lParam of a key message: repeat count 1, scan code, extended flag, previous state (bit 30), transition (bit 31). */
static LPARAM key_lparam(unsigned scan,int extended,int was_down,int up) {
    return (LPARAM)(1u|(scan<<16)|((unsigned)extended<<24)|((unsigned)was_down<<30)|((unsigned)up<<31));
}
static void key_down(fgo_window *w,unsigned scan,int extended,int repeat) { SendMessageA(w->window,WM_KEYDOWN,0,key_lparam(scan,extended,repeat,0)); }
static void key_up(fgo_window *w,unsigned scan,int extended) { SendMessageA(w->window,WM_KEYUP,0,key_lparam(scan,extended,1,1)); }

int main(void) {
    /* Physical positions, independent of the layout: these scan codes are W A S D on a US board and Z Q S D on AZERTY. */
    CHECK(fgo_window_key_code(key_lparam(0x11,0,0,0))==FGO_KEY_W && fgo_window_key_code(key_lparam(0x1e,0,0,0))==FGO_KEY_A);
    CHECK(fgo_window_key_code(key_lparam(0x1f,0,0,0))==FGO_KEY_S && fgo_window_key_code(key_lparam(0x20,0,0,0))==FGO_KEY_D);
    CHECK(fgo_window_key_code(key_lparam(0x39,0,0,0))==FGO_KEY_SPACE && fgo_window_key_code(key_lparam(0x2a,0,0,0))==FGO_KEY_LEFT_SHIFT);
    CHECK(fgo_window_key_code(key_lparam(0x36,0,0,0))==FGO_KEY_RIGHT_SHIFT && fgo_window_key_code(key_lparam(0x12,0,0,0))==FGO_KEY_E);
    CHECK(fgo_window_key_code(key_lparam(0x10,0,0,0))==FGO_KEY_Q && fgo_window_key_code(key_lparam(0x2e,0,0,0))==FGO_KEY_C);
    CHECK(fgo_window_key_code(key_lparam(0x21,0,0,0))==FGO_KEY_F && fgo_window_key_code(key_lparam(0x01,0,0,0))==FGO_KEY_ESCAPE);
    CHECK(fgo_window_key_code(key_lparam(0x3b,0,0,0))==FGO_KEY_F1 && fgo_window_key_code(key_lparam(0x58,0,0,0))==FGO_KEY_F12);
    /* The arrow keys are the extended forms of the keypad's scan codes. */
    CHECK(fgo_window_key_code(key_lparam(0x48,1,0,0))==FGO_KEY_UP && fgo_window_key_code(key_lparam(0x48,0,0,0))==FGO_KEY_KP_8);
    CHECK(fgo_window_key_code(key_lparam(0x50,1,0,0))==FGO_KEY_DOWN && fgo_window_key_code(key_lparam(0x4b,1,0,0))==FGO_KEY_LEFT);
    CHECK(fgo_window_key_code(key_lparam(0x4d,1,0,0))==FGO_KEY_RIGHT && fgo_window_key_code(key_lparam(0x1d,1,0,0))==FGO_KEY_RIGHT_CTRL);
    CHECK(fgo_window_key_code(key_lparam(0x1c,1,0,0))==FGO_KEY_KP_ENTER && fgo_window_key_code(key_lparam(0x1c,0,0,0))==FGO_KEY_ENTER);
    CHECK(fgo_window_key_code(key_lparam(0xff,0,0,0))==0 && fgo_window_key_code(key_lparam(0,0,0,0))==0 && fgo_window_key_code(key_lparam(0x45,0,0,0))==0);
    CHECK(fgo_window_key_code(key_lparam(0x7e,1,0,0))==0);

    fgo_window window;memset(&window,0xa5,sizeof window);
    CHECK(fgo_window_create(&window,320,200,"Owned input contract"));
    CHECK(window.input_sink==NULL && window.input_user==NULL && !window.aux_buttons && !window.aux_capture);
    CHECK(fgo_window_set_input_sink(NULL,record,NULL)==FGO_INVALID);
    recorder events={0};
    key_down(&window,0x11,0,0);key_up(&window,0x11,0);
    CHECK(events.count==0); /* no sink: default dispatch only */

    /* Installing the sink reports the current focus once. */
    CHECK(fgo_window_set_input_sink(&window,record,&events)==FGO_OK);
    CHECK(events.count==1 && (events.events[0].kind==FGO_HOST_FOCUS_GAINED || events.events[0].kind==FGO_HOST_FOCUS_LOST));
    CHECK((events.events[0].kind==FGO_HOST_FOCUS_GAINED)==(GetFocus()==window.window));
    events.count=0;

    /* One DOWN per physical press: Windows auto-repeat (previous-state bit set) is not a new press. */
    key_down(&window,0x11,0,0);
    for(int i=0;i<5;++i)key_down(&window,0x11,0,1);
    key_up(&window,0x11,0);
    CHECK(events.count==2);
    CHECK(events.events[0].kind==FGO_HOST_KEY_DOWN && events.events[0].code==FGO_KEY_W);
    CHECK(events.events[1].kind==FGO_HOST_KEY_UP && events.events[1].code==FGO_KEY_W);
    events.count=0;
    /* Simultaneous keys are independent; an unknown scan code produces nothing. */
    key_down(&window,0x11,0,0);key_down(&window,0x20,0,0);key_down(&window,0x2a,0,0);key_down(&window,0x7f,0,0);
    key_up(&window,0x20,0);key_up(&window,0x11,0);key_up(&window,0x2a,0);
    CHECK(events.count==6);
    CHECK(events.events[0].code==FGO_KEY_W && events.events[1].code==FGO_KEY_D && events.events[2].code==FGO_KEY_LEFT_SHIFT);
    CHECK(events.events[3].kind==FGO_HOST_KEY_UP && events.events[3].code==FGO_KEY_D && events.events[5].code==FGO_KEY_LEFT_SHIFT);
    events.count=0;
    /* System keys (Alt held) are reported as well and keep their default handling. */
    SendMessageA(window.window,WM_SYSKEYDOWN,0,key_lparam(0x38,0,0,0)|((LPARAM)1<<29));
    SendMessageA(window.window,WM_SYSKEYUP,0,key_lparam(0x38,0,1,1));
    CHECK(events.count==2 && events.events[0].code==FGO_KEY_LEFT_ALT && events.events[1].kind==FGO_HOST_KEY_UP);
    events.count=0;

    /* Non-primary mouse buttons are keys; the primary button stays the pointer and is not reported here. */
    SendMessageA(window.window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(10,10));
    SendMessageA(window.window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(11,11)); /* duplicate down: ignored */
    CHECK(events.count==1 && events.events[0].kind==FGO_HOST_KEY_DOWN && events.events[0].code==FGO_KEY_MOUSE_RIGHT);
    CHECK(window.aux_buttons==1 && GetCapture()==window.window); /* captured: the release is seen outside the client too */
    SendMessageA(window.window,WM_MBUTTONDOWN,MK_MBUTTON,MAKELPARAM(10,10));
    SendMessageA(window.window,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(10,10));
    SendMessageA(window.window,WM_LBUTTONUP,0,MAKELPARAM(10,10));
    CHECK(events.count==2 && events.events[1].code==FGO_KEY_MOUSE_MIDDLE);
    SendMessageA(window.window,WM_RBUTTONUP,0,MAKELPARAM(500,500));
    CHECK(events.count==3 && events.events[2].kind==FGO_HOST_KEY_UP && events.events[2].code==FGO_KEY_MOUSE_RIGHT);
    CHECK(GetCapture()==window.window); /* the middle button is still down */
    SendMessageA(window.window,WM_MBUTTONUP,0,MAKELPARAM(10,10));
    CHECK(events.count==4 && events.events[3].code==FGO_KEY_MOUSE_MIDDLE && !window.aux_buttons && GetCapture()!=window.window);
    SendMessageA(window.window,WM_RBUTTONUP,0,MAKELPARAM(10,10)); /* release without press: nothing */
    SendMessageA(window.window,WM_XBUTTONDOWN,MAKEWPARAM(0,XBUTTON2),MAKELPARAM(10,10));
    SendMessageA(window.window,WM_XBUTTONUP,MAKEWPARAM(0,XBUTTON2),MAKELPARAM(10,10));
    CHECK(events.count==6 && events.events[4].code==FGO_KEY_MOUSE_X2 && events.events[5].kind==FGO_HOST_KEY_UP);
    events.count=0;
    /* Capture taken away while a button is down: the button is reported released. */
    SendMessageA(window.window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(10,10));
    ReleaseCapture();
    CHECK(events.count==2 && events.events[1].kind==FGO_HOST_KEY_UP && events.events[1].code==FGO_KEY_MOUSE_RIGHT && !window.aux_buttons);
    events.count=0;

    /* Focus loss is one event, not a release per key: the consumer drops everything. */
    key_down(&window,0x11,0,0);
    SendMessageA(window.window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(10,10));
    SendMessageA(window.window,WM_KILLFOCUS,0,0);
    CHECK(events.count==3 && events.events[2].kind==FGO_HOST_FOCUS_LOST && !window.aux_buttons && !window.aux_capture);
    SendMessageA(window.window,WM_SETFOCUS,0,0);
    CHECK(events.count==4 && events.events[3].kind==FGO_HOST_FOCUS_GAINED);
    events.count=0;

    /* End to end: real key messages -> surface sink -> logical layer. */
    fgo_game_input input;fgo_game_input_frame frame;
    CHECK(fgo_game_input_init(&input,NULL)==FGO_OK);
    CHECK(fgo_window_set_input_sink(&window,fgo_game_input_host_sink,&input)==FGO_OK);
    CHECK(input.focused==(uint32_t)(GetFocus()==window.window));
    key_down(&window,0x11,0,0);key_down(&window,0x20,0,0);key_down(&window,0x2a,0,0);
    for(int i=0;i<8;++i)key_down(&window,0x11,0,1);
    CHECK(fgo_game_input_step(&input,1,&frame)==FGO_OK);
    CHECK(frame.move_x>0.70f && frame.move_x<0.71f && frame.move_y>0.70f && frame.move_y<0.71f);
    CHECK(frame.held==(1u<<FGO_ACTION_DASH) && frame.pressed==(1u<<FGO_ACTION_DASH) && input.ignored_repeats==0);
    SendMessageA(window.window,WM_RBUTTONDOWN,MK_RBUTTON,MAKELPARAM(10,10));
    CHECK(fgo_game_input_step(&input,2,&frame)==FGO_OK);
    CHECK(frame.held==((1u<<FGO_ACTION_DASH)|(1u<<FGO_ACTION_ATTACK)) && frame.pressed==(1u<<FGO_ACTION_ATTACK));
    /* Alt-tab away while W, D, Shift and the right button are down: nothing may stay held. */
    SendMessageA(window.window,WM_KILLFOCUS,0,0);
    CHECK(fgo_game_input_step(&input,3,&frame)==FGO_OK);
    CHECK(frame.move_x==0 && frame.move_y==0 && !frame.held && frame.released==((1u<<FGO_ACTION_DASH)|(1u<<FGO_ACTION_ATTACK)));
    SendMessageA(window.window,WM_SETFOCUS,0,0);
    for(int i=0;i<3;++i)key_down(&window,0x11,0,1); /* the key is still physically down: only auto-repeat arrives */
    CHECK(fgo_game_input_step(&input,4,&frame)==FGO_OK && frame.move_y==0 && !frame.held);
    key_up(&window,0x11,0);key_down(&window,0x11,0,0);
    CHECK(fgo_game_input_step(&input,5,&frame)==FGO_OK && frame.move_y==1.0f);

    /* Detach: later messages reach no one; destroying the window clears everything. */
    CHECK(fgo_window_set_input_sink(&window,NULL,&input)==FGO_OK && window.input_sink==NULL && window.input_user==NULL);
    key_up(&window,0x11,0);
    CHECK(fgo_game_input_step(&input,6,&frame)==FGO_OK && frame.move_y==1.0f);
    CHECK(fgo_window_set_input_sink(&window,record,&events)==FGO_OK);
    /* Validation helper: a posted key is a real message on the window's queue; only the pump delivers it. */
    events.count=0;
    CHECK(fgo_window_post_key(&window,FGO_KEY_W,1)==FGO_OK && events.count==0);
    fgo_window_pump();
    /* a letter key also types its character (FGO_HOST_TEXT, after the key; which letter depends on the keyboard layout) */
    CHECK(events.count==2 && events.events[0].kind==FGO_HOST_KEY_DOWN && events.events[0].code==FGO_KEY_W);
    CHECK(events.events[1].kind==FGO_HOST_TEXT && events.events[1].code>=0x20 && events.events[1].code!=0x7f);
    CHECK(fgo_window_post_key(&window,FGO_KEY_W,0)==FGO_OK && fgo_window_post_key(&window,FGO_KEY_UP,1)==FGO_OK);
    CHECK(fgo_window_post_key(&window,FGO_KEY_UP,0)==FGO_OK && events.count==2);
    fgo_window_pump();
    CHECK(events.count==5 && events.events[2].kind==FGO_HOST_KEY_UP && events.events[2].code==FGO_KEY_W);   /* an arrow types nothing */
    CHECK(events.events[3].kind==FGO_HOST_KEY_DOWN && events.events[3].code==FGO_KEY_UP && events.events[4].kind==FGO_HOST_KEY_UP);
    CHECK(fgo_window_post_key(&window,FGO_KEY_MOUSE_RIGHT,1)==FGO_OK && fgo_window_post_key(&window,FGO_KEY_MOUSE_RIGHT,0)==FGO_OK);
    fgo_window_pump();
    CHECK(events.count==7 && events.events[5].code==FGO_KEY_MOUSE_RIGHT && events.events[6].kind==FGO_HOST_KEY_UP && !window.aux_buttons);
    CHECK(fgo_window_post_key(&window,0,1)==FGO_INVALID && fgo_window_post_key(&window,FGO_KEY_LIMIT,1)==FGO_INVALID);
    CHECK(fgo_window_post_key(NULL,FGO_KEY_W,1)==FGO_INVALID && fgo_window_post_key(&window,0x7b,1)==FGO_INVALID);
    /* Every key the configuration can name has a physical position this window reports back unchanged. */
    unsigned round_trips=0;
    for(uint32_t code=1;code<FGO_KEY_MOUSE_RIGHT;++code){
        if(!fgo_game_key_name(code))continue;
        events.count=0;
        CHECK(fgo_window_post_key(&window,code,1)==FGO_OK && fgo_window_post_key(&window,code,0)==FGO_OK);
        fgo_window_pump();
        /* the characters a key types (FGO_HOST_TEXT) are not key events: only the key's own down / up are compared */
        unsigned keys=0;uint32_t seen[2]={0,0};
        for(unsigned e=0;e<events.count;++e)if(events.events[e].kind!=FGO_HOST_TEXT){if(keys<2)seen[keys]=events.events[e].code;++keys;}
        if(keys!=2 || seen[0]!=code || seen[1]!=code){fprintf(stderr,"key 0x%x (%s)\n",code,fgo_game_key_name(code));CHECK(0);}
        ++round_trips;
    }
    CHECK(round_trips>=90);

    /* Placement for an interactive session: the client size never changes; a framed window that fits the work
       area is centred in it; one whose client is as large as the monitor loses its frame and covers the monitor. */
    {
        RECT client,outer;MONITORINFO monitor;memset(&monitor,0,sizeof monitor);monitor.cbSize=sizeof monitor;
        CHECK(fgo_window_place_interactive(NULL)==0);
        CHECK(GetMonitorInfoA(MonitorFromWindow(window.window,MONITOR_DEFAULTTOPRIMARY),&monitor));
        CHECK(fgo_window_place_interactive(&window)==1);
        CHECK(GetClientRect(window.window,&client) && client.right-client.left==320 && client.bottom-client.top==200);
        CHECK(GetWindowRect(window.window,&outer) && outer.left>=monitor.rcWork.left && outer.top>=monitor.rcWork.top);
        CHECK(outer.right<=monitor.rcWork.right && outer.bottom<=monitor.rcWork.bottom);
        CHECK(labs((outer.left-monitor.rcWork.left)-(monitor.rcWork.right-outer.right))<=1);
        const LONG full_width=monitor.rcMonitor.right-monitor.rcMonitor.left,full_height=monitor.rcMonitor.bottom-monitor.rcMonitor.top;
        fgo_window full;
        CHECK(full_width<=4096 && full_height<=4096 && fgo_window_create(&full,(unsigned)full_width,(unsigned)full_height,"Owned placement contract"));
        CHECK(GetClientRect(full.window,&client) && client.right-client.left==full_width && client.bottom-client.top==full_height);
        CHECK(fgo_window_place_interactive(&full)==2);
        CHECK(GetClientRect(full.window,&client) && client.right-client.left==full_width && client.bottom-client.top==full_height);
        CHECK(GetWindowRect(full.window,&outer) && EqualRect(&outer,&monitor.rcMonitor));
        CHECK(!(GetWindowLongPtrA(full.window,GWL_STYLE)&WS_CAPTION));
        fgo_window_destroy(&full);
    }
    fgo_window_destroy(&window);
    CHECK(window.input_sink==NULL && window.input_user==NULL && window.window==NULL);

    /* The player closes the window (Alt+F4 / the close box: WM_CLOSE) while both sinks are attached: the request is recorded and
       the window hidden, not destroyed, so the runtime's teardown still has its device context; the backends report
       close_requested and the game ends through its own exit. A window destroyed by other means (DestroyWindow) has already
       lost its sinks in WM_NCDESTROY: detaching from it is a completed no-op, attaching to it stays invalid. */
    {
        fgo_window closed;
        CHECK(fgo_window_create(&closed,320,200,"Owned close contract"));
        CHECK(fgo_window_set_input_sink(&closed,record,&events)==FGO_OK);
        CHECK(fgo_window_set_pointer_sink(&closed,ignore_pointer,&events)==FGO_OK);
        CHECK(!closed.close_requested);
        SendMessageA(closed.window,WM_CLOSE,0,0);
        CHECK(IsWindow(closed.window) && !IsWindowVisible(closed.window) && closed.close_requested==1);
        CHECK(closed.input_sink==record && closed.pointer_sink==ignore_pointer);
        CHECK(fgo_window_set_pointer_sink(&closed,NULL,NULL)==FGO_OK && fgo_window_set_input_sink(&closed,NULL,NULL)==FGO_OK);
        CHECK(closed.input_sink==NULL && closed.pointer_sink==NULL);
        CHECK(fgo_window_set_input_sink(&closed,record,&events)==FGO_OK && fgo_window_set_pointer_sink(&closed,ignore_pointer,&events)==FGO_OK);
        DestroyWindow(closed.window);
        CHECK(!IsWindow(closed.window));
        CHECK(closed.input_sink==NULL && closed.pointer_sink==NULL);
        CHECK(fgo_window_set_pointer_sink(&closed,NULL,NULL)==FGO_OK && fgo_window_set_input_sink(&closed,NULL,NULL)==FGO_OK);
        CHECK(fgo_window_set_input_sink(&closed,record,&events)==FGO_INVALID);
        CHECK(fgo_window_set_pointer_sink(&closed,ignore_pointer,&events)==FGO_INVALID);
        fgo_window_destroy(&closed);
        CHECK(closed.window==NULL);
    }
    printf("PASS window input: %u checks; physical keys, repeat filter, mouse buttons, capture, focus, logical layer\n",checks);
    return 0;
}

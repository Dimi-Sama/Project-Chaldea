/* Owned Win32 fixture only. Messages target the HWND created below; no game,
   unrelated window, renderer context, device driver or native guest is used. */
#include "window_win32.h"
#include "backend.h"
#include <stdio.h>
#include <string.h>

#define CHECK(test) do { checks++;if(!(test)){fprintf(stderr,"pointer contract line %d: %s\n",__LINE__,#test);return 1;} } while(0)
static unsigned checks;
typedef struct { fgo_pointer_event events[32]; unsigned count; } recorder;
static void record(void *user,const fgo_pointer_event *event) {
    recorder *out=user;
    if(out->count<32)out->events[out->count++]=*event;
}
static LPARAM position(int x,int y) { return MAKELPARAM((uint16_t)x,(uint16_t)y); }
static void mouse(fgo_window *window,UINT message,int x,int y) {
    SendMessageA(window->window,message,message==WM_LBUTTONUP?0:MK_LBUTTON,position(x,y));
}

/* Exercise core ownership/optional-backend rules without creating a GPU. */
typedef struct { DWORD owner; fgo_window *window; unsigned registrations; } mock;
static int mock_owner(void *value) { return ((mock *)value)->owner==GetCurrentThreadId(); }
static void mock_yield(void *value) { (void)value; }
static fgo_status mock_texture(void *value,const fgo_texture_desc *desc,void **out) { (void)value;(void)desc;(void)out;return FGO_UNAVAILABLE; }
static fgo_status mock_sampler(void *value,const fgo_sampler_desc *desc,void **out) { (void)value;(void)desc;(void)out;return FGO_UNAVAILABLE; }
static void mock_delete(void *value,uint32_t kind,void *payload) { (void)value;(void)kind;(void)payload; }
static fgo_status mock_upload(void *value,uint32_t slot,const uint8_t *v,uint64_t vb,const uint8_t *u,uint64_t ub) { (void)value;(void)slot;(void)v;(void)vb;(void)u;(void)ub;return FGO_OK; }
static fgo_status mock_submit(void *value,const fgo_frame_packet *packet) { (void)value;(void)packet;return FGO_OK; }
static fgo_status mock_poll(void *value,uint32_t slot,uint32_t *result) { (void)value;(void)slot;*result=FGO_POLL_READY;return FGO_OK; }
static fgo_status mock_capture(void *value,uint32_t slot,uint8_t *rgba,uint64_t bytes) { (void)value;(void)slot;memset(rgba,0,(size_t)bytes);return FGO_OK; }
static fgo_status mock_idle(void *value) { (void)value;return FGO_OK; }
static void mock_destroy(void *value) { (void)value; }
static fgo_status mock_pointer(void *value,fgo_pointer_sink sink,void *user) {
    mock *backend=value;backend->registrations++;
    return fgo_window_set_pointer_sink(backend->window,sink,user);
}
static fgo_semantic_ops mock_ops(void) {
    return (fgo_semantic_ops){mock_owner,mock_yield,mock_texture,mock_sampler,
        mock_delete,mock_upload,mock_submit,mock_poll,mock_capture,mock_idle,mock_destroy};
}

int main(void) {
    fgo_window window;memset(&window,0xa5,sizeof window);
    CHECK(fgo_window_create(&window,257,129,"Owned pointer contract"));
    CHECK(window.pointer_sink==NULL && window.pointer_user==NULL && !window.pointer_down);
    CHECK(window.pointer_x==0 && window.pointer_y==0);
    CHECK((fgo_window *)GetWindowLongPtrA(window.window,GWLP_USERDATA)==&window);
    CHECK(fgo_window_set_pointer_sink(NULL,record,NULL)==FGO_INVALID);
    RECT client;CHECK(GetClientRect(window.window,&client));
    CHECK(client.right==257 && client.bottom==129);
    recorder events={0};
    mouse(&window,WM_LBUTTONDOWN,1,1);mouse(&window,WM_MOUSEMOVE,2,2);mouse(&window,WM_LBUTTONUP,3,3);
    CHECK(events.count==0 && !window.pointer_down); /* No sink, original dispatch. */

    mock backend={GetCurrentThreadId(),&window,0};fgo_semantic_ops ops=mock_ops();
    fgo_device_desc desc={0};desc.width=1;desc.height=1;desc.vertex_segment_bytes=16;desc.uniform_segment_bytes=256;
    fgo_device *device=NULL;
    CHECK(fgo_surface_set_pointer_sink(NULL,record,&events)==FGO_INVALID);
    CHECK(fgo_device_from_backend(&desc,&backend,ops,&device)==FGO_OK);
    CHECK(fgo_surface_set_pointer_sink(device,record,&events)==FGO_UNAVAILABLE);
    CHECK(window.pointer_sink==NULL && backend.registrations==0);
    fgo_device_destroy(device);device=NULL;
    ops.pointer_sink=mock_pointer;
    CHECK(fgo_device_from_backend(&desc,&backend,ops,&device)==FGO_OK);
    backend.owner++;
    CHECK(fgo_surface_set_pointer_sink(device,record,&events)==FGO_INVALID);
    CHECK(backend.registrations==0 && window.pointer_sink==NULL);
    backend.owner=GetCurrentThreadId();
    CHECK(fgo_surface_set_pointer_sink(device,record,&events)==FGO_OK);
    CHECK(window.pointer_user==&events && window.pointer_sink==record);

    mouse(&window,WM_MOUSEMOVE,1,1);mouse(&window,WM_LBUTTONUP,1,1);
    CHECK(events.count==0); /* No phantom movement or release before DOWN. */
    mouse(&window,WM_LBUTTONDOWN,0,0);
    CHECK(events.count==1 && events.events[0].kind==FGO_POINTER_DOWN);
    CHECK(events.events[0].x==0 && events.events[0].y==0);
    CHECK(window.pointer_down && GetCapture()==window.window);
    mouse(&window,WM_LBUTTONDOWN,12,12);CHECK(events.count==1);
    mouse(&window,WM_MOUSEMOVE,128,64);
    CHECK(events.count==2 && events.events[1].kind==FGO_POINTER_MOVE);
    CHECK(events.events[1].x==32767 && events.events[1].y==32767);
    mouse(&window,WM_MOUSEMOVE,-7,30000);
    CHECK(events.count==3 && events.events[2].x==0 && events.events[2].y==65535);
    mouse(&window,WM_MOUSEMOVE,30000,-7);
    CHECK(events.count==4 && events.events[3].x==65535 && events.events[3].y==0);
    mouse(&window,WM_LBUTTONUP,256,128);
    CHECK(events.count==5 && events.events[4].kind==FGO_POINTER_UP);
    CHECK(events.events[4].x==65535 && events.events[4].y==65535);
    CHECK(!window.pointer_down && GetCapture()!=window.window);
    mouse(&window,WM_MOUSEMOVE,0,0);mouse(&window,WM_LBUTTONUP,0,0);CHECK(events.count==5);

    mouse(&window,WM_LBUTTONDOWN,0,128);
    CHECK(events.count==6 && events.events[5].x==0 && events.events[5].y==65535);
    SendMessageA(window.window,WM_KILLFOCUS,0,0);
    CHECK(events.count==7 && events.events[6].kind==FGO_POINTER_RESET);
    CHECK(!window.pointer_down && GetCapture()!=window.window);
    mouse(&window,WM_LBUTTONUP,0,0);CHECK(events.count==7);
    mouse(&window,WM_LBUTTONDOWN,256,0);
    CHECK(events.count==8 && events.events[7].x==65535 && events.events[7].y==0);
    CHECK(ReleaseCapture());
    CHECK(events.count==9 && events.events[8].kind==FGO_POINTER_RESET);
    CHECK(!window.pointer_down);
    SendMessageA(window.window,WM_CAPTURECHANGED,0,0);CHECK(events.count==9);

    mouse(&window,WM_LBUTTONDOWN,0,0);CHECK(events.count==10);
    CHECK(fgo_surface_set_pointer_sink(device,NULL,&events)==FGO_OK);
    CHECK(window.pointer_sink==NULL && window.pointer_user==NULL && !window.pointer_down);
    CHECK(GetCapture()!=window.window && events.count==10);
    mouse(&window,WM_MOUSEMOVE,10,10);mouse(&window,WM_LBUTTONUP,10,10);CHECK(events.count==10);
    CHECK(fgo_surface_set_pointer_sink(device,record,&events)==FGO_OK);
    mouse(&window,WM_LBUTTONDOWN,0,0);CHECK(events.count==11);
    SendMessageA(window.window,WM_CANCELMODE,0,0);
    CHECK(events.count==12 && events.events[11].kind==FGO_POINTER_RESET);
    CHECK(fgo_surface_set_pointer_sink(device,NULL,NULL)==FGO_OK);
    fgo_device_destroy(device);
    fgo_window_destroy(&window);
    CHECK(window.window==NULL && window.dc==NULL && window.pointer_sink==NULL && window.pointer_user==NULL);
    CHECK(!window.pointer_down && window.pointer_x==0 && window.pointer_y==0);
    CHECK(fgo_window_set_pointer_sink(&window,record,&events)==FGO_INVALID);
    printf("PASS owned window pointer: %u checks; no GPU context or guest execution\n",checks);
    return 0;
}

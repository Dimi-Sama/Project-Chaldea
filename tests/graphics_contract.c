#include "graphics.h"
#include "backend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#define CHECK(x) do{if(!(x)){fprintf(stderr,"semantic contract failure line %d: %s\n",__LINE__,#x);return 1;}}while(0)
typedef struct { uint32_t textures,samplers,deletions,wrong_thread,submitted,yields,captured,failed_poll,pending[3]; uintptr_t owner; } mock;
static uintptr_t thread_id(void){
#ifdef _WIN32
    return GetCurrentThreadId();
#else
    return 1;
#endif
}
static int owner(void *p){return ((mock *)p)->owner==thread_id();}
static void yield(void *p){((mock *)p)->yields++;}
static fgo_status texture(void *p,const fgo_texture_desc *desc,void **out){(void)desc;((mock *)p)->textures++;*out=malloc(1);return *out?FGO_OK:FGO_UNAVAILABLE;}
static fgo_status sampler(void *p,const fgo_sampler_desc *desc,void **out){(void)desc;((mock *)p)->samplers++;*out=malloc(1);return *out?FGO_OK:FGO_UNAVAILABLE;}
static void delete_resource(void *p,uint32_t kind,void *payload){(void)kind;mock *m=p;if(!owner(p))m->wrong_thread++;m->deletions++;free(payload);}
static fgo_status upload(void *p,uint32_t slot,const uint8_t *v,uint64_t vb,const uint8_t *u,uint64_t ub){(void)p;(void)slot;(void)v;(void)vb;(void)u;(void)ub;return FGO_OK;}
static fgo_status submit(void *p,const fgo_frame_packet *packet){mock *m=p;m->submitted++;m->pending[packet->slot]=2;return FGO_OK;}
static fgo_status poll(void *p,uint32_t slot,uint32_t *result){mock *m=p;if(m->failed_poll)return FGO_DRIVER_ERROR;*result=m->pending[slot]--?FGO_POLL_PENDING:FGO_POLL_READY;return FGO_OK;}
static fgo_status capture(void *p,uint32_t slot,uint8_t *rgba,uint64_t bytes){(void)slot;((mock *)p)->captured++;memset(rgba,0,(size_t)bytes);return FGO_OK;}
static fgo_status idle(void *p){(void)p;return FGO_OK;}
static void destroy(void *p){(void)p;}
static fgo_semantic_ops operations(void){return (fgo_semantic_ops){owner,yield,texture,sampler,delete_resource,upload,submit,poll,capture,idle,destroy};}
typedef struct { fgo_device *device;fgo_id id;fgo_status result; } worker_task;
#ifdef _WIN32
static DWORD WINAPI worker(void *p){worker_task *w=p;w->result=fgo_resource_release(w->device,w->id);return 0;}
#endif
static int release_worker(worker_task *task){
#ifdef _WIN32
    HANDLE thread=CreateThread(NULL,0,worker,task,0,NULL);if(!thread)return 0;
    DWORD result=WaitForSingleObject(thread,5000);CloseHandle(thread);return result==WAIT_OBJECT_0;
#else
    task->result=fgo_resource_release(task->device,task->id);return 1;
#endif
}
static fgo_status draw_fixture(fgo_device *device,fgo_id target,fgo_id binding) {
    fgo_status s=fgo_frame_begin(device);if(s)return s;
    fgo_semantic_vertex vertices[3]={{0}};uint16_t indices[]={0,1,2};fgo_draw_uniform uniform={{1,1,1,1}};fgo_draw draw={0};fgo_buffer_view vertex;
    if((s=fgo_frame_allocate(device,0,sizeof(vertices),16,&vertex)))return s;
    if((s=fgo_frame_write(device,&vertex,vertices,sizeof(vertices))))return s;
    for(uint32_t i=0;i<3;i++){uint32_t offset=i?i==1?12:20:0;draw.vertices[i]=vertex;draw.vertices[i].offset+=offset;draw.vertices[i].length-=offset;draw.vertices[i].stride=24;}
    if((s=fgo_frame_allocate(device,0,sizeof(indices),2,&draw.indices)))return s;
    if((s=fgo_frame_write(device,&draw.indices,indices,sizeof(indices))))return s;
    if((s=fgo_frame_allocate(device,1,sizeof(uniform),256,&draw.uniform)))return s;
    if((s=fgo_frame_write(device,&draw.uniform,&uniform,sizeof(uniform))))return s;
    draw.index_count=3;draw.instance_count=1;draw.index_format=FGO_FORMAT_INDEX_U16;draw.primitive=FGO_PRIMITIVE_TRIANGLES;draw.stream_count=3;draw.texture_sampler=binding;
    fgo_pass pass={target,{0,0,0,0},1};if((s=fgo_pass_begin(device,&pass)))return s;
    /* Invalid view generation, count, stride and same-image feedback fail before backend submission. */
    fgo_draw bad=draw;bad.vertices[0].generation=0;if(fgo_draw_record(device,&bad)!=FGO_INVALID)return FGO_DRIVER_ERROR;
    bad=draw;bad.index_count=4;if(fgo_draw_record(device,&bad)!=FGO_INVALID)return FGO_DRIVER_ERROR;
    bad=draw;bad.first_index=UINT32_MAX;if(fgo_draw_record(device,&bad)!=FGO_INVALID)return FGO_DRIVER_ERROR;
    bad=draw;bad.vertices[1].stride=8;if(fgo_draw_record(device,&bad)!=FGO_INVALID)return FGO_DRIVER_ERROR;
    bad=draw;bad.vertices[1].offset++;bad.vertices[1].length--;if(fgo_draw_record(device,&bad)!=FGO_INVALID)return FGO_DRIVER_ERROR;
    if((s=fgo_draw_record(device,&draw)))return s;
    if((s=fgo_frame_flush(device)))return s;
    if(fgo_frame_write(device,&vertex,vertices,sizeof(vertices))!=FGO_INVALID)return FGO_DRIVER_ERROR;
    return fgo_frame_end(device);
}
int main(void){
    mock m={0};m.owner=thread_id();fgo_device_desc desc={4,4,1024,1024,NULL,NULL,{0}};fgo_device *d=NULL;
    CHECK(fgo_device_from_backend(&desc,&m,operations(),&d)==FGO_OK);
    const uint8_t pixel[]={255,255,255,255};fgo_texture_desc image={1,1,FGO_FORMAT_RGBA8_UNORM,0,pixel,4};
    fgo_id scratch=0;CHECK(fgo_texture_create(d,&image,&scratch)==FGO_OK);
    worker_task w={d,scratch,FGO_INVALID};CHECK(release_worker(&w));CHECK(w.result==FGO_OK && m.deletions==0);
    CHECK(fgo_resource_retain(d,scratch)==FGO_INVALID);CHECK(fgo_frame_begin(d)==FGO_OK);CHECK(m.deletions==1 && m.wrong_thread==0);
    fgo_buffer_view view;CHECK(fgo_frame_allocate(d,0,1025,16,&view)==FGO_UNAVAILABLE);
    CHECK(fgo_frame_allocate(d,1,1025,256,&view)==FGO_UNAVAILABLE);
    CHECK(fgo_frame_allocate(d,0,16,3,&view)==FGO_INVALID);
    CHECK(fgo_frame_allocate(d,0,1,16,&view)==FGO_OK && view.offset==0);
    uint8_t byte=1;CHECK(fgo_frame_write(d,&view,&byte,1)==FGO_OK);
    CHECK(fgo_frame_allocate(d,0,16,16,&view)==FGO_OK && view.offset==16);
    CHECK(fgo_frame_allocate(d,0,992,1,&view)==FGO_OK && view.offset==32);
    CHECK(fgo_frame_allocate(d,0,1,1,&view)==FGO_UNAVAILABLE);
    CHECK(fgo_frame_allocate(d,1,16,256,&view)==FGO_OK && view.offset==0);
    CHECK(fgo_frame_allocate(d,1,768,256,&view)==FGO_OK && view.offset==256);
    CHECK(fgo_frame_allocate(d,1,1,1,&view)==FGO_UNAVAILABLE);
    CHECK(fgo_frame_cancel(d)==FGO_OK && fgo_device_drain(d)==FGO_OK);
    CHECK(!m.submitted && !m.captured && fgo_frame_cancel(d)==FGO_INVALID);
    fgo_buffer_view stale=view,retry;
    CHECK(fgo_frame_begin(d)==FGO_OK && fgo_frame_allocate(d,1,1024,256,&retry)==FGO_OK);
    CHECK(stale.generation!=retry.generation && fgo_frame_write(d,&stale,&byte,stale.length)==FGO_INVALID);
    CHECK(fgo_frame_cancel(d)==FGO_OK);
    fgo_device_destroy(d);d=NULL;
    /* Cancellation drops a pass's frame reference, retires its released target,
       and leaves the slot reusable without a presentation/completion. */
    m=(mock){0};m.owner=thread_id();CHECK(fgo_device_from_backend(&desc,&m,operations(),&d)==FGO_OK);
    fgo_texture_desc cancel_target={4,4,FGO_FORMAT_RGBA8_UNORM,1,NULL,0};fgo_id cancelled=0;
    CHECK(fgo_texture_create(d,&cancel_target,&cancelled)==FGO_OK);
    CHECK(fgo_frame_begin(d)==FGO_OK);fgo_pass cancelled_pass={cancelled,{0,0,0,0},1};
    CHECK(fgo_pass_begin(d,&cancelled_pass)==FGO_OK && fgo_resource_release(d,cancelled)==FGO_OK);
    CHECK(fgo_frame_flush(d)==FGO_OK && fgo_frame_cancel(d)==FGO_OK);
    CHECK(m.deletions==1 && !m.submitted && !m.captured && fgo_resource_retain(d,cancelled)==FGO_INVALID);
    CHECK(fgo_frame_begin(d)==FGO_OK && fgo_frame_cancel(d)==FGO_OK && fgo_device_drain(d)==FGO_OK);
    fgo_device_destroy(d);d=NULL;
    m=(mock){0};m.owner=thread_id();CHECK(fgo_device_from_backend(&desc,&m,operations(),&d)==FGO_OK);
    fgo_id tex=0,target=0,s=0,duplicate=0,binding=0,target_binding=0;
    CHECK(fgo_texture_create(d,&image,&tex)==FGO_OK);
    image=(fgo_texture_desc){4,4,FGO_FORMAT_RGBA8_UNORM,1,NULL,0};CHECK(fgo_texture_create(d,&image,&target)==FGO_OK);
    fgo_sampler_desc sampling={FGO_FILTER_NEAREST,FGO_WRAP_CLAMP};CHECK(fgo_sampler_create(d,&sampling,&s)==FGO_OK);
    CHECK(fgo_sampler_create(d,&sampling,&duplicate)==FGO_OK && duplicate==s && m.samplers==1);CHECK(fgo_resource_release(d,duplicate)==FGO_OK);
    CHECK(fgo_texture_sampler_create(d,tex,s,&binding)==FGO_OK);
    CHECK(fgo_texture_sampler_create(d,tex,s,&duplicate)==FGO_OK && duplicate==binding);CHECK(fgo_resource_release(d,duplicate)==FGO_OK);
    CHECK(fgo_texture_sampler_create(d,target,s,&target_binding)==FGO_OK);
    for(uint32_t frame=0;frame<6;frame++)CHECK(draw_fixture(d,target,binding)==FGO_OK);
    CHECK(fgo_device_drain(d)==FGO_OK);fgo_frame_stats stats={0};fgo_device_stats(d,&stats);
    CHECK(stats.submitted==6 && stats.completed==6 && stats.slot_reuses==4 && stats.pending_polls==12 && m.yields==12 && m.captured==6);
    /* Same-subresource attachment sampling is forbidden by the portable design. */
    CHECK(draw_fixture(d,target,target_binding)==FGO_INVALID);
    fgo_device_destroy(d);CHECK(m.wrong_thread==0);
    m=(mock){0};m.owner=thread_id();CHECK(fgo_device_from_backend(&desc,&m,operations(),&d)==FGO_OK);
    image=(fgo_texture_desc){1,1,FGO_FORMAT_RGBA8_UNORM,0,pixel,4};CHECK(fgo_texture_create(d,&image,&tex)==FGO_OK);
    image=(fgo_texture_desc){4,4,FGO_FORMAT_RGBA8_UNORM,1,NULL,0};CHECK(fgo_texture_create(d,&image,&target)==FGO_OK);
    CHECK(fgo_sampler_create(d,&sampling,&s)==FGO_OK);CHECK(fgo_texture_sampler_create(d,tex,s,&binding)==FGO_OK);
    CHECK(draw_fixture(d,target,binding)==FGO_OK);CHECK(draw_fixture(d,target,binding)==FGO_OK);m.failed_poll=1;
    CHECK(draw_fixture(d,target,binding)==FGO_DRIVER_ERROR);CHECK(fgo_frame_begin(d)==FGO_INVALID);
    CHECK(fgo_frame_cancel(d)==FGO_INVALID); /* No cancellation after backend fault. */
    fgo_device_stats(d,&stats);CHECK(stats.submitted==3 && stats.completed==0 && m.captured==0);
    fgo_device_destroy(d);
    puts("PASS: worker retirement, cache dependencies, arena bounds, views, triple-slot polling, failure quarantine");return 0;
}

/* Owned generic buffer test. No guest data, shaders, GPU addresses or draws. */
#include "graphics.h"
#include "backend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"owned buffer check line %d failed: %s\n",__LINE__,#x);goto failed;}++checks;}while(0)
typedef struct { int owner;uint32_t deleted,pending; } mock;
typedef struct { uint64_t size;uint8_t *bytes; } mock_buffer;
static int owner(void *p){return ((mock*)p)->owner;}
static void yield(void *p){(void)p;}
static fgo_status simple(void *p,const fgo_texture_desc *d,void **out){(void)p;(void)d;*out=malloc(1);return *out?FGO_OK:FGO_UNAVAILABLE;}
static fgo_status sampling(void *p,const fgo_sampler_desc *d,void **out){(void)p;(void)d;*out=malloc(1);return *out?FGO_OK:FGO_UNAVAILABLE;}
static void deletion(void *p,uint32_t kind,void *object){if(kind==FGO_KIND_BUFFER){mock_buffer *b=object;free(b->bytes);}free(object);((mock*)p)->deleted++;}
static fgo_status upload(void *p,uint32_t slot,const uint8_t *v,uint64_t vb,const uint8_t *u,uint64_t ub){(void)p;(void)slot;(void)v;(void)vb;(void)u;(void)ub;return FGO_OK;}
static fgo_status submit(void *p,const fgo_frame_packet *packet){(void)packet;((mock*)p)->pending=2;return FGO_OK;}
static fgo_status poll(void *p,uint32_t slot,uint32_t *result){(void)slot;mock *m=p;*result=m->pending?FGO_POLL_PENDING:FGO_POLL_READY;if(m->pending)--m->pending;return FGO_OK;}
static fgo_status capture(void *p,uint32_t slot,uint8_t *out,uint64_t bytes){(void)p;(void)slot;memset(out,0,(size_t)bytes);return FGO_OK;}
static fgo_status idle(void *p){(void)p;return FGO_OK;}
static void destroy(void *p){(void)p;}
/* A backend without GPU-local storage (cpu_visible 0): it refuses, as the Vulkan executor does (tests/gpu_local_buffer.c covers one that has it). */
static fgo_status buffer(void *p,const fgo_buffer_desc *desc,void **out){(void)p;if(!desc->cpu_visible)return FGO_UNAVAILABLE;mock_buffer *b=calloc(1,sizeof *b);if(!b)return FGO_UNAVAILABLE;b->bytes=malloc((size_t)desc->bytes);if(!b->bytes){free(b);return FGO_UNAVAILABLE;}b->size=desc->bytes;*out=b;return FGO_OK;}
static fgo_status mapping(void *p,void *payload,uint64_t offset,uint64_t bytes,void **out){(void)p;(void)bytes;*out=((mock_buffer*)payload)->bytes+offset;return FGO_OK;}
static fgo_status reading(void *p,void *payload,uint64_t offset,void *out,uint64_t bytes){(void)p;memcpy(out,((mock_buffer*)payload)->bytes+offset,(size_t)bytes);return FGO_OK;}
static fgo_status writing(void *p,void *payload,uint64_t offset,const void *in,uint64_t bytes){(void)p;memcpy(((mock_buffer*)payload)->bytes+offset,in,(size_t)bytes);return FGO_OK;}
static fgo_status flushing(void *p,void *payload,uint64_t offset,uint64_t bytes){(void)p;(void)payload;(void)offset;(void)bytes;return FGO_OK;}
static fgo_semantic_ops operations(void){fgo_semantic_ops o={0};o.owner_thread=owner;o.yield_thread=yield;o.texture=simple;o.sampler=sampling;o.delete_resource=deletion;o.upload=upload;o.submit=submit;o.poll=poll;o.capture=capture;o.wait_idle=idle;o.destroy=destroy;o.buffer=buffer;o.buffer_map=mapping;o.buffer_read=reading;o.buffer_write=writing;o.buffer_flush=flushing;return o;}
static int copy_calls,copy_mode; /* mode 0: serve like a device-side copy; 1: decline, so the device stages the copy through the CPU */
static fgo_status native_copy(void *p,void *source,uint64_t source_offset,void *target,uint64_t target_offset,uint64_t bytes){
    (void)p;++copy_calls;if(copy_mode)return FGO_UNAVAILABLE;
    memmove(((mock_buffer*)target)->bytes+target_offset,((mock_buffer*)source)->bytes+source_offset,(size_t)bytes);return FGO_OK;
}
static void diagnostic(void *user,uint32_t severity,const char *text){(void)user;if(severity)fprintf(stderr,"buffer backend[%u]: %s\n",severity,text);}
int main(int argc,char **argv){
    if(argc!=2 || (strcmp(argv[1],"contract") && strcmp(argv[1],"gl") && strcmp(argv[1],"vk"))){fprintf(stderr,"usage: boot_buffer_tests contract|gl|vk\n");return 2;}
    unsigned checks=0;int contract=!strcmp(argv[1],"contract"),result=1;
    mock m={1,0,0};fgo_device *device=NULL;fgo_id ids[2]={0},target=0;void *mapped=NULL;uint8_t *readback=NULL;
    fgo_device_desc desc={64,64,4096,4096,NULL,NULL,{diagnostic,NULL}};
    if(contract){fgo_semantic_ops ops=operations();ops.buffer_copy=native_copy;CHECK(fgo_device_from_backend(&desc,&m,ops,&device)==FGO_OK);}
    else {CHECK(fgo_device_create(!strcmp(argv[1],"gl")?1:2,&desc,&device)==FGO_OK);}
    fgo_buffer_desc bd={64,FGO_BUFFER_USAGE_STORAGE,0};fgo_id rejected=99;
    if(!strcmp(argv[1],"gl")){CHECK(fgo_buffer_create(device,&bd,&rejected)==FGO_OK && rejected && fgo_resource_release(device,rejected)==FGO_OK);rejected=0;}  /* GL: GPU-local storage */
    else CHECK(fgo_buffer_create(device,&bd,&rejected)==FGO_UNAVAILABLE && rejected==0);
    bd.cpu_visible=1;bd.usage=UINT32_MAX;CHECK(fgo_buffer_create(device,&bd,&rejected)==FGO_INVALID);
    for(unsigned index=0;index<2;++index){
        bd=(fgo_buffer_desc){contract?256:UINT64_C(12582912)*(index+1),FGO_BUFFER_USAGE_STORAGE|FGO_BUFFER_USAGE_TRANSFER,1};
        CHECK(fgo_buffer_create(device,&bd,&ids[index])==FGO_OK && ids[index]);
        fgo_buffer_info info={0};CHECK(fgo_buffer_get_info(device,ids[index],&info)==FGO_OK && info.bytes==bd.bytes && info.cpu_visible && !info.mapped && !info.gpu_busy);
        CHECK(fgo_buffer_map(device,ids[index],bd.bytes,1,&mapped)==FGO_INVALID && mapped==NULL);
        CHECK(fgo_buffer_map(device,ids[index],UINT64_MAX,2,&mapped)==FGO_INVALID);
        CHECK(fgo_buffer_map(device,ids[index],0,bd.bytes,&mapped)==FGO_OK && mapped);
        void *second=NULL;CHECK(fgo_buffer_map(device,ids[index],0,1,&second)==FGO_INVALID);
        for(uint64_t i=0;i<bd.bytes;++i)((uint8_t*)mapped)[i]=(uint8_t)(i*37+index*17);
        CHECK(fgo_buffer_flush(device,ids[index],0,bd.bytes)==FGO_OK);
        CHECK(fgo_buffer_write(device,ids[index],0,"x",1)==FGO_INVALID);
        CHECK(fgo_buffer_unmap(device,ids[index])==FGO_OK);mapped=NULL;
        readback=malloc((size_t)bd.bytes);CHECK(readback!=NULL);
        CHECK(fgo_buffer_read(device,ids[index],0,readback,bd.bytes)==FGO_OK);
        for(uint64_t i=0;i<bd.bytes;++i)if(readback[i]!=(uint8_t)(i*37+index*17)){fprintf(stderr,"owned buffer data mismatch\n");goto failed;}
        ++checks;free(readback);readback=NULL;
        uint8_t update[]={7,11,13,17},observed[4]={0};
        CHECK(fgo_buffer_write(device,ids[index],bd.bytes-4,update,4)==FGO_OK);
        CHECK(fgo_buffer_read(device,ids[index],bd.bytes-4,observed,4)==FGO_OK && !memcmp(update,observed,4));
        CHECK(fgo_buffer_read(device,ids[index],bd.bytes-3,observed,4)==FGO_INVALID);
        if(contract){m.owner=0;fgo_status wrong=fgo_buffer_map(device,ids[index],0,1,&mapped);m.owner=1;CHECK(wrong==FGO_INVALID);}
    }
    /* Device-side copy: used when the backend has one, staged through the CPU when it declines or has none. The real GL
       backend executes the copy on the GPU (glCopyNamedBufferSubData); the read-back below is the synchronisation. */
    {   uint8_t expect[64],got[64];
        CHECK(fgo_buffer_read(device,ids[0],8,expect,64)==FGO_OK);
        CHECK(fgo_buffer_copy(device,ids[0],8,ids[1],100,64)==FGO_OK);
        CHECK(fgo_buffer_read(device,ids[1],100,got,64)==FGO_OK && !memcmp(expect,got,64));
        if(contract){
            CHECK(copy_calls==1);copy_mode=1;
            CHECK(fgo_buffer_read(device,ids[0],16,expect,32)==FGO_OK);
            CHECK(fgo_buffer_copy(device,ids[0],16,ids[1],20,32)==FGO_OK && copy_calls==2);
            CHECK(fgo_buffer_read(device,ids[1],20,got,32)==FGO_OK && !memcmp(expect,got,32));
        }
        CHECK(fgo_buffer_copy(device,ids[0],0,ids[0],8,32)==FGO_INVALID);
        CHECK(fgo_buffer_copy(device,ids[0],0,ids[1],UINT64_C(1)<<40,8)==FGO_INVALID);
    }
    /* Mapping's own reference retains bytes after the caller's final release. */
    CHECK(fgo_buffer_map(device,ids[1],0,16,&mapped)==FGO_OK);
    CHECK(fgo_resource_release(device,ids[1])==FGO_OK);
    CHECK(fgo_buffer_unmap(device,ids[1])==FGO_OK);mapped=NULL;
    CHECK(fgo_device_drain(device)==FGO_OK);
    fgo_buffer_info info={0};CHECK(fgo_buffer_get_info(device,ids[1],&info)==FGO_INVALID);ids[1]=0;
    /* Real owned clear/frame fence conservatively pins the unused buffer; this
       checks retirement, not a shader/draw or GPU consumption of its contents. */
    fgo_texture_desc texture={64,64,FGO_FORMAT_RGBA8_UNORM,1,NULL,0};
    CHECK(fgo_texture_create(device,&texture,&target)==FGO_OK);
    CHECK(fgo_frame_begin(device)==FGO_OK && fgo_buffer_frame_reference(device,ids[0])==FGO_OK);
    CHECK(fgo_buffer_map(device,ids[0],0,16,&mapped)==FGO_UNAVAILABLE);
    fgo_pass pass={target,{0,0,0,1},1};CHECK(fgo_pass_begin(device,&pass)==FGO_OK);
    CHECK(fgo_resource_release(device,ids[0])==FGO_OK);
    CHECK(fgo_frame_flush(device)==FGO_OK && fgo_frame_end(device)==FGO_OK);
    CHECK(fgo_buffer_get_info(device,ids[0],&info)==FGO_OK && info.gpu_busy);
    CHECK(fgo_device_drain(device)==FGO_OK);
    CHECK(fgo_buffer_get_info(device,ids[0],&info)==FGO_INVALID);ids[0]=0;
    CHECK(fgo_resource_release(device,target)==FGO_OK);target=0;
    CHECK(fgo_device_drain(device)==FGO_OK);fgo_device_destroy(device);device=NULL;
    result=0;printf("PASS: owned %s buffers (%u checks), %s, coherent mapping/read/write/flush, map lease and frame-fence retirement; no GPU address or draw\n",argv[1],checks,contract?"contract fixture":"actual12MiB+24MiB native allocations");
failed:
    free(readback);if(device)fgo_device_destroy(device);return result;
}

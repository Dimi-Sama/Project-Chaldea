/* GPU-local guest buffers (owned contract fixture; no driver, no guest data).
 *
 * The image's buffer creator 0xc09df0 asks for storage flags: an object created without any map bit is never mapped by
 * the image, only updated with sub-data or copies and addressed by the GPU. The device then offers GPU-local storage
 * (cpu_visible = 0): it can be written, copied, addressed and made resident, but never mapped. A backend without such
 * storage refuses it cleanly (FGO_UNAVAILABLE, no table slot used), and the CPU-visible request still works afterwards.
 */
#include "graphics.h"
#include "backend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"gpu-local buffer check line %d failed: %s\n",__LINE__,#x);goto failed;}++checks;}while(0)
typedef struct { int local_supported; unsigned created_local,created_visible,writes_local,maps; } mock;
typedef struct { uint64_t size; int local; uint8_t bytes[64]; } mock_buffer;
static mock backend;
static int owner(void *p){(void)p;return 1;}
static void yield(void *p){(void)p;}
static fgo_status texture(void *p,const fgo_texture_desc *d,void **out){(void)p;(void)d;*out=malloc(1);return *out?FGO_OK:FGO_UNAVAILABLE;}
static fgo_status sampler(void *p,const fgo_sampler_desc *d,void **out){(void)p;(void)d;*out=malloc(1);return *out?FGO_OK:FGO_UNAVAILABLE;}
static void deletion(void *p,uint32_t kind,void *object){(void)p;(void)kind;free(object);}
static fgo_status upload(void *p,uint32_t slot,const uint8_t *v,uint64_t vb,const uint8_t *u,uint64_t ub){(void)p;(void)slot;(void)v;(void)vb;(void)u;(void)ub;return FGO_OK;}
static fgo_status submit(void *p,const fgo_frame_packet *packet){(void)p;(void)packet;return FGO_OK;}
static fgo_status poll(void *p,uint32_t slot,uint32_t *result){(void)p;(void)slot;*result=FGO_POLL_READY;return FGO_OK;}
static fgo_status capture(void *p,uint32_t slot,uint8_t *out,uint64_t bytes){(void)p;(void)slot;memset(out,0,(size_t)bytes);return FGO_OK;}
static fgo_status idle(void *p){(void)p;return FGO_OK;}
static void destroy(void *p){(void)p;}
static fgo_status buffer(void *p,const fgo_buffer_desc *desc,void **out){
    mock *m=p;if(!desc->cpu_visible && !m->local_supported)return FGO_UNAVAILABLE;
    mock_buffer *b=calloc(1,sizeof *b);if(!b)return FGO_UNAVAILABLE;b->size=desc->bytes;b->local=!desc->cpu_visible;
    if(b->local)m->created_local++;else m->created_visible++;*out=b;return FGO_OK;
}
static fgo_status mapping(void *p,void *payload,uint64_t offset,uint64_t bytes,void **out){
    mock *m=p;mock_buffer *b=payload;(void)bytes;if(b->local)return FGO_DRIVER_ERROR;   /* the device must never ask */
    m->maps++;*out=b->bytes+offset;return FGO_OK;
}
static fgo_status reading(void *p,void *payload,uint64_t offset,void *out,uint64_t bytes){(void)p;memcpy(out,((mock_buffer*)payload)->bytes+offset,(size_t)bytes);return FGO_OK;}
static fgo_status writing(void *p,void *payload,uint64_t offset,const void *in,uint64_t bytes){
    mock *m=p;mock_buffer *b=payload;if(b->local)m->writes_local++;memcpy(b->bytes+offset,in,(size_t)bytes);return FGO_OK;
}
static fgo_status flushing(void *p,void *payload,uint64_t offset,uint64_t bytes){(void)p;(void)payload;(void)offset;(void)bytes;return FGO_OK;}
static uint64_t next_address=0x100000;
static fgo_status address(void *p,void *payload,uint64_t *out){(void)p;*out=next_address;next_address+=((mock_buffer*)payload)->size+0x1000;return FGO_OK;}
static fgo_status resident(void *p,void *payload,uint32_t access){(void)p;(void)payload;(void)access;return FGO_OK;}
static fgo_device *make_device(void){
    fgo_semantic_ops o={0};o.owner_thread=owner;o.yield_thread=yield;o.texture=texture;o.sampler=sampler;o.delete_resource=deletion;
    o.upload=upload;o.submit=submit;o.poll=poll;o.capture=capture;o.wait_idle=idle;o.destroy=destroy;o.buffer=buffer;o.buffer_map=mapping;
    o.buffer_read=reading;o.buffer_write=writing;o.buffer_flush=flushing;o.buffer_address=address;o.buffer_resident=resident;
    fgo_device_desc desc={64,64,4096,4096,NULL,NULL,{NULL,NULL}};fgo_device *d=NULL;
    return fgo_device_from_backend(&desc,&backend,o,&d)==FGO_OK?d:NULL;
}
int main(void){
    unsigned checks=0;int result=1;fgo_device *d=NULL;fgo_resource_stats r;
    const uint32_t usage=FGO_BUFFER_USAGE_VERTEX|FGO_BUFFER_USAGE_UNIFORM|FGO_BUFFER_USAGE_TRANSFER|FGO_BUFFER_USAGE_ADDRESSABLE;
    const fgo_buffer_desc local={64,usage,0},visible={64,usage,1};
    /* 1. A backend with GPU-local storage. */
    memset(&backend,0,sizeof backend);backend.local_supported=1;
    CHECK((d=make_device())!=NULL);
    {   fgo_id a=0,b=0;fgo_buffer_info info;void *map=NULL;fgo_buffer_address_info ai;fgo_buffer_view view;
        const uint8_t pattern[16]={1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};uint8_t back[16]={0};
        CHECK(fgo_buffer_create(d,&local,&a)==FGO_OK && backend.created_local==1);
        CHECK(fgo_buffer_get_info(d,a,&info)==FGO_OK && !info.cpu_visible && !info.mapped);
        CHECK(fgo_buffer_map(d,a,0,16,&map)==FGO_UNAVAILABLE && !map);                     /* never mapped */
        CHECK(fgo_buffer_map_persistent_write(d,a,0,16,&map)==FGO_UNAVAILABLE && !map);
        CHECK(backend.maps==0);
        CHECK(fgo_buffer_write(d,a,8,pattern,16)==FGO_OK && backend.writes_local==1);       /* sub-data path */
        CHECK(fgo_buffer_read(d,a,8,back,16)==FGO_OK && !memcmp(back,pattern,16));
        CHECK(fgo_buffer_address(d,a,&ai)==FGO_OK && ai.address && fgo_buffer_set_resident(d,a,FGO_RESIDENT_READ)==FGO_OK);
        CHECK(fgo_address_resolve(d,ai.address+8,16,&view)==FGO_OK && view.resource==a && view.offset==8);
        CHECK(fgo_buffer_create(d,&visible,&b)==FGO_OK && backend.created_visible==1);
        CHECK(fgo_buffer_copy(d,a,8,b,0,16)==FGO_OK);                                       /* local -> visible */
        CHECK(fgo_buffer_map(d,b,0,16,&map)==FGO_OK && map && !memcmp(map,pattern,16) && fgo_buffer_unmap(d,b)==FGO_OK);
        CHECK(fgo_buffer_set_resident(d,a,FGO_RESIDENT_NONE)==FGO_OK);
        CHECK(fgo_resource_release(d,a)==FGO_OK && fgo_resource_release(d,b)==FGO_OK);
    }
    fgo_device_destroy(d);d=NULL;
    /* 2. A backend without it (the Vulkan executor today): a clean refusal, no slot used, the visible request works. */
    memset(&backend,0,sizeof backend);backend.local_supported=0;
    CHECK((d=make_device())!=NULL);
    {   fgo_id a=0,b=0;void *map=NULL;
        CHECK(fgo_buffer_create(d,&local,&a)==FGO_UNAVAILABLE && a==0);
        fgo_device_resource_stats(d,&r);CHECK(r.slots==0 && r.created==0);
        CHECK(fgo_buffer_create(d,&visible,&b)==FGO_OK && b!=0 && backend.created_visible==1 && backend.created_local==0);
        CHECK(fgo_buffer_map(d,b,0,16,&map)==FGO_OK && map && fgo_buffer_unmap(d,b)==FGO_OK && fgo_resource_release(d,b)==FGO_OK);
    }
    result=0;
failed:
    if(d)fgo_device_destroy(d);
    printf("gpu-local buffer contract: %u checks, %s\n",checks,result?"FAILED":"passed");
    return result;
}

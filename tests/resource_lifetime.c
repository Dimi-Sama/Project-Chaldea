/* Device resource lifetime under a guest command stream (owned contract fixture; no driver, no guest data).
 *
 * The guest creates and deletes buffer objects all the time (a battle replaces its sprite and effect buffers). A
 * deleted object must become a native deletion once the stream executor says the device is finished with the presents
 * that could still use it, and its table slot must be reused: a session is not limited by how many objects it ever
 * created. Regression of the owner's second-mission stop RR04.buffer-create-backend (table of 8192 records exhausted).
 */
#include "graphics.h"
#include "backend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"resource lifetime check line %d failed: %s\n",__LINE__,#x);goto failed;}++checks;}while(0)
typedef struct { uint64_t deleted,deleted_bytes; } mock;
typedef struct { uint64_t size; } mock_buffer;
typedef struct { uint64_t presents,lag; int report; } mock_stream;
static mock backend;static mock_stream stream_state;
static int owner(void *p){(void)p;return 1;}
static void yield(void *p){(void)p;}
static fgo_status texture(void *p,const fgo_texture_desc *d,void **out){(void)p;(void)d;*out=malloc(1);return *out?FGO_OK:FGO_UNAVAILABLE;}
static fgo_status sampler(void *p,const fgo_sampler_desc *d,void **out){(void)p;(void)d;*out=malloc(1);return *out?FGO_OK:FGO_UNAVAILABLE;}
static void deletion(void *p,uint32_t kind,void *object){mock *m=p;if(kind==FGO_KIND_BUFFER)m->deleted_bytes+=((mock_buffer*)object)->size;free(object);m->deleted++;}
static fgo_status upload(void *p,uint32_t slot,const uint8_t *v,uint64_t vb,const uint8_t *u,uint64_t ub){(void)p;(void)slot;(void)v;(void)vb;(void)u;(void)ub;return FGO_OK;}
static fgo_status submit(void *p,const fgo_frame_packet *packet){(void)p;(void)packet;return FGO_OK;}
static fgo_status poll(void *p,uint32_t slot,uint32_t *result){(void)p;(void)slot;*result=FGO_POLL_READY;return FGO_OK;}
static fgo_status capture(void *p,uint32_t slot,uint8_t *out,uint64_t bytes){(void)p;(void)slot;memset(out,0,(size_t)bytes);return FGO_OK;}
static fgo_status idle(void *p){(void)p;return FGO_OK;}
static void destroy(void *p){(void)p;}
static fgo_status buffer(void *p,const fgo_buffer_desc *desc,void **out){(void)p;mock_buffer *b=calloc(1,sizeof *b);if(!b)return FGO_UNAVAILABLE;b->size=desc->bytes;*out=b;return FGO_OK;}
static fgo_status mapping(void *p,void *payload,uint64_t offset,uint64_t bytes,void **out){(void)p;(void)payload;(void)offset;(void)bytes;*out=NULL;return FGO_UNAVAILABLE;}
static fgo_status reading(void *p,void *payload,uint64_t offset,void *out,uint64_t bytes){(void)p;(void)payload;(void)offset;memset(out,0,(size_t)bytes);return FGO_OK;}
static fgo_status writing(void *p,void *payload,uint64_t offset,const void *in,uint64_t bytes){(void)p;(void)payload;(void)offset;(void)in;(void)bytes;return FGO_OK;}
static fgo_status flushing(void *p,void *payload,uint64_t offset,uint64_t bytes){(void)p;(void)payload;(void)offset;(void)bytes;return FGO_OK;}
static uint64_t next_address=0x100000;
static fgo_status address(void *p,void *payload,uint64_t *out){(void)p;*out=next_address;next_address+=((mock_buffer*)payload)->size+0x1000;return FGO_OK;}
static fgo_status resident(void *p,void *payload,uint32_t access){(void)p;(void)payload;(void)access;return FGO_OK;}
/* Stream executor: presents counted; completion reported with a configurable lag, or not at all. */
static fgo_status s_call(void *self,const char *name,const fgo_stream_args *a,uint64_t *r){(void)self;(void)name;(void)a;*r=0;return FGO_OK;}
static fgo_status s_present(void *self){((mock_stream*)self)->presents++;return FGO_OK;}
static fgo_status s_stats(void *self,fgo_stream_stats *out){memset(out,0,sizeof *out);out->presents=((mock_stream*)self)->presents;return FGO_OK;}
static fgo_status s_close(void *self){(void)self;return FGO_OK;}
static fgo_status s_completed(void *self,uint64_t *presents){mock_stream *s=self;*presents=s->presents>s->lag?s->presents-s->lag:0;return FGO_OK;}
static fgo_status s_open(void *p,fgo_device *d,const char *vocabulary,const char *capture,fgo_stream_ops *ops,void **self){
    (void)p;(void)d;(void)vocabulary;(void)capture;
    *ops=(fgo_stream_ops){s_call,s_present,s_stats,s_close,stream_state.report?s_completed:NULL};*self=&stream_state;return FGO_OK;
}
static fgo_device *make_device(void){
    fgo_semantic_ops o={0};o.owner_thread=owner;o.yield_thread=yield;o.texture=texture;o.sampler=sampler;o.delete_resource=deletion;
    o.upload=upload;o.submit=submit;o.poll=poll;o.capture=capture;o.wait_idle=idle;o.destroy=destroy;o.buffer=buffer;o.buffer_map=mapping;
    o.buffer_read=reading;o.buffer_write=writing;o.buffer_flush=flushing;o.buffer_address=address;o.buffer_resident=resident;o.stream_open=s_open;
    fgo_device_desc desc={64,64,4096,4096,NULL,NULL,{NULL,NULL}};fgo_device *d=NULL;
    return fgo_device_from_backend(&desc,&backend,o,&d)==FGO_OK?d:NULL;
}
int main(void){
    unsigned checks=0;int result=1;fgo_device *d=NULL;fgo_stream *s=NULL;fgo_resource_stats r;
    const fgo_buffer_desc bd={12480,FGO_BUFFER_USAGE_VERTEX|FGO_BUFFER_USAGE_ADDRESSABLE,1};
    /* 1. Sustained create/delete across presents, far beyond the table size (the owner's session created about that
          many in one battle and a half). The table must stay at the number of objects that exist at once. */
    memset(&backend,0,sizeof backend);stream_state=(mock_stream){0,0,1};
    CHECK((d=make_device())!=NULL);CHECK(fgo_device_stream_open(d,"guest-gl45",NULL,&s)==FGO_OK);
    fgo_id kept[16]={0};
    for(unsigned i=0;i<16;++i)CHECK(fgo_buffer_create(d,&bd,&kept[i])==FGO_OK);
    for(unsigned frame=0;frame<6000;++frame){
        fgo_id made[4];
        for(unsigned k=0;k<4;++k){fgo_status st=fgo_buffer_create(d,&bd,&made[k]);if(st){fprintf(stderr,"creation %u of frame %u refused: %u\n",k,frame,st);goto failed;}}
        for(unsigned k=0;k<4;++k)if(fgo_resource_release(d,made[k])){fprintf(stderr,"release refused\n");goto failed;}
        if(fgo_stream_present(s)){fprintf(stderr,"present refused\n");goto failed;}
    }
    checks+=6000;
    fgo_device_resource_stats(d,&r);
    CHECK(r.created==16+24000 && r.table_full_refusals==0);
    CHECK(r.reclaimed==24000-4 || r.reclaimed==24000); /* the last frame's releases wait for the next completion */
    CHECK(r.slots<=16+8 && r.live==16 && r.live_buffers==16);
    CHECK(backend.deleted==r.reclaimed && backend.deleted_bytes==r.reclaimed*bd.bytes);
    CHECK(r.live_buffer_bytes==(16+r.retiring)*bd.bytes);
    /* Kept buffers are untouched by the churn. */
    for(unsigned i=0;i<16;++i){fgo_buffer_info info;CHECK(fgo_buffer_get_info(d,kept[i],&info)==FGO_OK && info.bytes==bd.bytes);}
    /* 2. A reused name is a new object: the old one's address range is gone, the new one gets its own. */
    {   fgo_id a=0,b=0;fgo_buffer_address_info ai,bi;fgo_buffer_view v;
        CHECK(fgo_buffer_create(d,&bd,&a)==FGO_OK && fgo_buffer_address(d,a,&ai)==FGO_OK && fgo_buffer_set_resident(d,a,FGO_RESIDENT_READ)==FGO_OK);
        CHECK(fgo_address_resolve(d,ai.address+16,64,&v)==FGO_OK && v.resource==a && v.offset==16 && v.generation==ai.generation);
        CHECK(fgo_buffer_set_resident(d,a,FGO_RESIDENT_NONE)==FGO_OK && fgo_resource_release(d,a)==FGO_OK);
        CHECK(fgo_address_resolve(d,ai.address+16,64,&v)==FGO_INVALID);
        CHECK(fgo_stream_present(s)==FGO_OK && fgo_stream_present(s)==FGO_OK);
        CHECK(fgo_buffer_create(d,&bd,&b)==FGO_OK && b==a); /* the slot came back */
        CHECK(fgo_buffer_address(d,b,&bi)==FGO_OK && bi.generation!=ai.generation && fgo_buffer_set_resident(d,b,FGO_RESIDENT_READ)==FGO_OK);
        CHECK(fgo_address_resolve(d,ai.address+16,64,&v)==FGO_INVALID);
        CHECK(fgo_address_resolve(d,bi.address,bd.bytes,&v)==FGO_OK && v.resource==b && v.generation==bi.generation);
        CHECK(fgo_address_resolve(d,bi.address+bd.bytes-8,16,&v)==FGO_INVALID); /* range must lie inside one buffer */
        CHECK(fgo_buffer_set_resident(d,b,FGO_RESIDENT_NONE)==FGO_OK && fgo_resource_release(d,b)==FGO_OK);
    }
    CHECK(fgo_stream_close(s)==FGO_OK);s=NULL;
    for(unsigned i=0;i<16;++i)CHECK(fgo_resource_release(d,kept[i])==FGO_OK);
    CHECK(fgo_device_drain(d)==FGO_OK);fgo_device_destroy(d);d=NULL;
    /* 3. Completion lagging two presents (a fenced backend): nothing is deleted before its presents are finished. */
    memset(&backend,0,sizeof backend);stream_state=(mock_stream){0,2,1};
    CHECK((d=make_device())!=NULL);CHECK(fgo_device_stream_open(d,"guest-gl45",NULL,&s)==FGO_OK);
    {   fgo_id a=0;CHECK(fgo_stream_present(s)==FGO_OK);            /* present 1 */
        CHECK(fgo_buffer_create(d,&bd,&a)==FGO_OK && fgo_resource_release(d,a)==FGO_OK);  /* last use within present 2 */
        CHECK(fgo_stream_present(s)==FGO_OK && backend.deleted==0); /* present 2, finished with 0 */
        CHECK(fgo_stream_present(s)==FGO_OK && backend.deleted==0); /* present 3, finished with 1 */
        CHECK(fgo_stream_present(s)==FGO_OK && backend.deleted==1); /* present 4, finished with 2 */
    }
    CHECK(fgo_stream_close(s)==FGO_OK);s=NULL;CHECK(fgo_device_drain(d)==FGO_OK);fgo_device_destroy(d);d=NULL;
    /* 4. A stream executor that cannot tell completion keeps the old rule: its objects wait for the device's own frame
          fences (here: drain), never for a guess. */
    memset(&backend,0,sizeof backend);stream_state=(mock_stream){0,0,0};
    CHECK((d=make_device())!=NULL);CHECK(fgo_device_stream_open(d,"guest-gl45",NULL,&s)==FGO_OK);
    {   fgo_id a=0;CHECK(fgo_buffer_create(d,&bd,&a)==FGO_OK && fgo_resource_release(d,a)==FGO_OK);
        for(unsigned i=0;i<4;++i)CHECK(fgo_stream_present(s)==FGO_OK);
        CHECK(backend.deleted==0);CHECK(fgo_device_drain(d)==FGO_OK && backend.deleted==1);}
    CHECK(fgo_stream_close(s)==FGO_OK);s=NULL;fgo_device_destroy(d);d=NULL;
    /* 5. A table that is really full (8192 objects existing at once) refuses, and says so in the accounting. */
    memset(&backend,0,sizeof backend);
    CHECK((d=make_device())!=NULL);
    {   static fgo_id ids[8192];unsigned made=0;fgo_id extra=0;
        for(;made<8192;++made)if(fgo_buffer_create(d,&bd,&ids[made]))break;
        CHECK(made==8192);CHECK(fgo_buffer_create(d,&bd,&extra)==FGO_UNAVAILABLE && extra==0);
        fgo_device_resource_stats(d,&r);CHECK(r.table_full_refusals==1 && r.live==8192 && r.slots==8192);
        CHECK(fgo_resource_release(d,ids[100])==FGO_OK && fgo_device_drain(d)==FGO_OK);
        CHECK(fgo_buffer_create(d,&bd,&extra)==FGO_OK && extra==ids[100]);
        ids[100]=extra;for(unsigned i=0;i<8192;++i)if(fgo_resource_release(d,ids[i])){fprintf(stderr,"release %u\n",i);goto failed;}
        CHECK(fgo_device_drain(d)==FGO_OK && backend.deleted==8193);}
    fgo_device_destroy(d);d=NULL;
    result=0;printf("PASS: resource lifetime under a guest stream (%u checks): 24000 objects created/deleted over 6000 presents in a %u-slot table, slot reuse, address ranges of reused names, fence lag, no-completion executors keep frame fences, full table refusal\n",checks,8192u);
failed:
    if(s)fgo_stream_close(s);if(d)fgo_device_destroy(d);return result;
}

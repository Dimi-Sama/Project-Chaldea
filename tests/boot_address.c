/* Owned resource address / range contract test. FIXTURE: no guest data, shader or draw.
   "contract" runs the core state machine over a mock device whose addresses are
   test values; "gl" and "vk" use the native device's own address mechanism. */
#include "graphics.h"
#include "backend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"owned address check line %d failed: %s\n",__LINE__,#x);goto failed;}++checks;}while(0)
typedef struct { int owner;uint64_t next;uint32_t overlap,zero; } mock;
typedef struct { uint64_t size,address;uint8_t *bytes; } mock_buffer;
static int owner(void *p){return ((mock*)p)->owner;}
static void yield(void *p){(void)p;}
static fgo_status simple(void *p,const fgo_texture_desc *d,void **out){(void)p;(void)d;*out=malloc(1);return *out?FGO_OK:FGO_UNAVAILABLE;}
static fgo_status sampling(void *p,const fgo_sampler_desc *d,void **out){(void)p;(void)d;*out=malloc(1);return *out?FGO_OK:FGO_UNAVAILABLE;}
static void deletion(void *p,uint32_t kind,void *object){(void)p;if(kind==FGO_KIND_BUFFER){mock_buffer *b=object;free(b->bytes);}free(object);}
static fgo_status upload(void *p,uint32_t slot,const uint8_t *v,uint64_t vb,const uint8_t *u,uint64_t ub){(void)p;(void)slot;(void)v;(void)vb;(void)u;(void)ub;return FGO_OK;}
static fgo_status submit(void *p,const fgo_frame_packet *packet){(void)p;(void)packet;return FGO_OK;}
static fgo_status poll(void *p,uint32_t slot,uint32_t *result){(void)p;(void)slot;*result=FGO_POLL_READY;return FGO_OK;}
static fgo_status capture(void *p,uint32_t slot,uint8_t *out,uint64_t bytes){(void)p;(void)slot;memset(out,0,(size_t)bytes);return FGO_OK;}
static fgo_status idle(void *p){(void)p;return FGO_OK;}
static void destroy(void *p){(void)p;}
static fgo_status buffer(void *p,const fgo_buffer_desc *desc,void **out){
    mock *m=p;mock_buffer *b=calloc(1,sizeof *b);if(!b)return FGO_UNAVAILABLE;b->bytes=calloc(1,(size_t)desc->bytes);if(!b->bytes){free(b);return FGO_UNAVAILABLE;}
    b->size=desc->bytes;
    if(desc->usage&FGO_BUFFER_USAGE_ADDRESSABLE){b->address=m->zero?0:m->overlap?m->next-1:m->next;m->next+=desc->bytes+4096;}
    *out=b;return FGO_OK;}
static fgo_status mapping(void *p,void *payload,uint64_t offset,uint64_t bytes,void **out){(void)p;(void)bytes;*out=((mock_buffer*)payload)->bytes+offset;return FGO_OK;}
static fgo_status reading(void *p,void *payload,uint64_t offset,void *out,uint64_t bytes){(void)p;memcpy(out,((mock_buffer*)payload)->bytes+offset,(size_t)bytes);return FGO_OK;}
static fgo_status writing(void *p,void *payload,uint64_t offset,const void *in,uint64_t bytes){(void)p;memcpy(((mock_buffer*)payload)->bytes+offset,in,(size_t)bytes);return FGO_OK;}
static fgo_status flushing(void *p,void *payload,uint64_t offset,uint64_t bytes){(void)p;(void)payload;(void)offset;(void)bytes;return FGO_OK;}
static fgo_status addressing(void *p,void *payload,uint64_t *out){(void)p;*out=((mock_buffer*)payload)->address;return FGO_OK;}
static fgo_status residency(void *p,void *payload,uint32_t access){(void)p;(void)payload;(void)access;return FGO_OK;}
static fgo_semantic_ops operations(int addresses){fgo_semantic_ops o={0};o.owner_thread=owner;o.yield_thread=yield;o.texture=simple;o.sampler=sampling;o.delete_resource=deletion;o.upload=upload;o.submit=submit;o.poll=poll;o.capture=capture;o.wait_idle=idle;o.destroy=destroy;o.buffer=buffer;o.buffer_map=mapping;o.buffer_read=reading;o.buffer_write=writing;o.buffer_flush=flushing;
    if(addresses){o.buffer_address=addressing;o.buffer_resident=residency;}return o;}
static void diagnostic(void *user,uint32_t severity,const char *text){(void)user;if(severity)fprintf(stderr,"address backend[%u]: %s\n",severity,text);}
int main(int argc,char **argv){
    if(argc!=2 || (strcmp(argv[1],"contract") && strcmp(argv[1],"gl") && strcmp(argv[1],"vk"))){fprintf(stderr,"usage: boot_address_tests contract|gl|vk\n");return 2;}
    unsigned checks=0;int contract=!strcmp(argv[1],"contract"),result=1;
    mock m={1,UINT64_C(0x100000000000),0,0};fgo_device *device=NULL,*other=NULL;fgo_id ids[3]={0},plain=0;void *mapped=NULL;
    fgo_device_desc desc={64,64,4096,4096,NULL,NULL,{diagnostic,NULL}};
    if(contract){
        /* A device without the capability answers UNAVAILABLE, never a made-up value. */
        mock none={1,0,0,0};CHECK(fgo_device_from_backend(&desc,&none,operations(0),&other)==FGO_OK);
        fgo_buffer_desc nd={256,FGO_BUFFER_USAGE_UNIFORM|FGO_BUFFER_USAGE_ADDRESSABLE,1};fgo_id nid=0;fgo_buffer_address_info ni={0};
        CHECK(fgo_buffer_create(other,&nd,&nid)==FGO_OK);
        CHECK(fgo_buffer_address(other,nid,&ni)==FGO_UNAVAILABLE && fgo_buffer_set_resident(other,nid,FGO_RESIDENT_READ)==FGO_UNAVAILABLE);
        fgo_buffer_view nv={0};CHECK(fgo_address_resolve(other,UINT64_C(0x100000000000),1,&nv)==FGO_INVALID);
        fgo_device_destroy(other);other=NULL;
        /* A zero or overlapping native range is a device fault, not an address. */
        mock bad={1,UINT64_C(0x100000000000),0,1};CHECK(fgo_device_from_backend(&desc,&bad,operations(1),&other)==FGO_OK);
        CHECK(fgo_buffer_create(other,&nd,&nid)==FGO_OK && fgo_buffer_address(other,nid,&ni)==FGO_DRIVER_ERROR);
        bad.zero=0;fgo_id first=0;CHECK(fgo_buffer_create(other,&nd,&first)==FGO_OK && fgo_buffer_address(other,first,&ni)==FGO_OK);
        bad.overlap=1;bad.next=ni.address+nd.bytes;fgo_id second=0;CHECK(fgo_buffer_create(other,&nd,&second)==FGO_OK && fgo_buffer_address(other,second,&ni)==FGO_DRIVER_ERROR);
        fgo_device_destroy(other);other=NULL;
        CHECK(fgo_device_from_backend(&desc,&m,operations(1),&device)==FGO_OK);
    } else {CHECK(fgo_device_create(!strcmp(argv[1],"gl")?1:2,&desc,&device)==FGO_OK);}
    const uint64_t sizes[3]={contract?4096:UINT64_C(12582912),contract?8192:UINT64_C(25165824),contract?4096:UINT64_C(1048576)};
    fgo_buffer_address_info info[3];memset(info,0,sizeof info);fgo_buffer_view view={0};
    /* A buffer outside the address space has no address. */
    fgo_buffer_desc pd={256,FGO_BUFFER_USAGE_UNIFORM,1};CHECK(fgo_buffer_create(device,&pd,&plain)==FGO_OK);
    CHECK(fgo_buffer_address(device,plain,&info[0])==FGO_INVALID && fgo_buffer_set_resident(device,plain,FGO_RESIDENT_READ)==FGO_INVALID);
    for(unsigned i=0;i<2;++i){
        fgo_buffer_desc bd={sizes[i],FGO_BUFFER_USAGE_VERTEX|FGO_BUFFER_USAGE_INDEX|FGO_BUFFER_USAGE_UNIFORM|FGO_BUFFER_USAGE_ADDRESSABLE,1};
        CHECK(fgo_buffer_create(device,&bd,&ids[i])==FGO_OK && ids[i]);
        CHECK(fgo_buffer_address(device,ids[i],&info[i])==FGO_OK && info[i].address && info[i].bytes==sizes[i] && info[i].generation && !info[i].resident);
        fgo_buffer_address_info again={0};CHECK(fgo_buffer_address(device,ids[i],&again)==FGO_OK && again.address==info[i].address && again.generation==info[i].generation);
        /* Not resident: the range exists but cannot be bound. */
        CHECK(fgo_address_resolve(device,info[i].address,1,&view)==FGO_INVALID);
    }
    CHECK(info[0].generation!=info[1].generation);
    CHECK(info[0].address+sizes[0]<=info[1].address || info[1].address+sizes[1]<=info[0].address);
    CHECK(fgo_buffer_set_resident(device,ids[0],4)==FGO_INVALID);
    CHECK(fgo_buffer_set_resident(device,ids[0],FGO_RESIDENT_READ)==FGO_OK && fgo_buffer_set_resident(device,ids[1],FGO_RESIDENT_READ_WRITE)==FGO_OK);
    CHECK(fgo_buffer_address(device,ids[1],&info[1])==FGO_OK && info[1].resident==FGO_RESIDENT_READ_WRITE);
    for(unsigned i=0;i<2;++i){
        CHECK(fgo_address_resolve(device,info[i].address,1,&view)==FGO_OK && view.resource==ids[i] && view.offset==0 && view.length==1 && view.generation==info[i].generation);
        CHECK(fgo_address_resolve(device,info[i].address+256,1024,&view)==FGO_OK && view.resource==ids[i] && view.offset==256 && view.length==1024);
        CHECK(fgo_address_resolve(device,info[i].address,sizes[i],&view)==FGO_OK && view.length==sizes[i]);
        CHECK(fgo_address_resolve(device,info[i].address+sizes[i]-1,1,&view)==FGO_OK && view.offset==sizes[i]-1);
        /* A range never spans two buffers and never runs past its own. */
        CHECK(fgo_address_resolve(device,info[i].address+sizes[i]-1,2,&view)==FGO_INVALID);
        CHECK(fgo_address_resolve(device,info[i].address,sizes[i]+1,&view)==FGO_INVALID);
        fgo_status past=fgo_address_resolve(device,info[i].address+sizes[i],1,&view);CHECK(past==FGO_INVALID || view.resource!=ids[i]);
    }
    CHECK(fgo_address_resolve(device,0,1,&view)==FGO_INVALID && fgo_address_resolve(device,info[0].address,0,&view)==FGO_INVALID);
    CHECK(fgo_address_resolve(device,info[0].address,1,NULL)==FGO_INVALID);
    /* The resolved range names the same storage as the buffer's own mapping. */
    CHECK(fgo_buffer_map(device,ids[0],0,sizes[0],&mapped)==FGO_OK && mapped);
    for(unsigned i=0;i<64;++i)((uint8_t*)mapped)[1024+i]=(uint8_t)(i*29+5);
    CHECK(fgo_buffer_flush(device,ids[0],1024,64)==FGO_OK && fgo_buffer_unmap(device,ids[0])==FGO_OK);mapped=NULL;
    CHECK(fgo_address_resolve(device,info[0].address+1024,64,&view)==FGO_OK);
    uint8_t seen[64]={0};CHECK(fgo_buffer_read(device,view.resource,view.offset,seen,view.length)==FGO_OK);
    for(unsigned i=0;i<64;++i)if(seen[i]!=(uint8_t)(i*29+5)){fprintf(stderr,"resolved range data mismatch\n");goto failed;}
    ++checks;
    if(contract){m.owner=0;fgo_status wrong=fgo_address_resolve(device,info[0].address,1,&view);fgo_status wrong2=fgo_buffer_address(device,ids[0],&info[2]);m.owner=1;CHECK(wrong==FGO_INVALID && wrong2==FGO_INVALID);}
    /* Ending residency invalidates the range before the final release does. */
    CHECK(fgo_buffer_set_resident(device,ids[1],FGO_RESIDENT_NONE)==FGO_OK);
    CHECK(fgo_address_resolve(device,info[1].address,1,&view)==FGO_INVALID);
    CHECK(fgo_address_resolve(device,info[0].address,1,&view)==FGO_OK && view.resource==ids[0]);
    CHECK(fgo_resource_release(device,ids[1])==FGO_OK);
    CHECK(fgo_buffer_address(device,ids[1],&info[1])==FGO_INVALID && fgo_buffer_set_resident(device,ids[1],FGO_RESIDENT_READ)==FGO_INVALID);ids[1]=0;
    CHECK(fgo_device_drain(device)==FGO_OK);
    /* A later buffer is a new generation with its own exclusive range. */
    fgo_buffer_desc bd={sizes[2],FGO_BUFFER_USAGE_VERTEX|FGO_BUFFER_USAGE_ADDRESSABLE,1};
    CHECK(fgo_buffer_create(device,&bd,&ids[2])==FGO_OK && fgo_buffer_address(device,ids[2],&info[2])==FGO_OK && info[2].address);
    CHECK(info[2].generation>info[0].generation && (info[2].address+sizes[2]<=info[0].address || info[0].address+sizes[0]<=info[2].address));
    CHECK(fgo_buffer_set_resident(device,ids[2],FGO_RESIDENT_WRITE)==FGO_OK && fgo_address_resolve(device,info[2].address+16,16,&view)==FGO_OK && view.resource==ids[2] && view.generation==info[2].generation);
    for(unsigned i=0;i<3;++i)if(ids[i]){CHECK(fgo_buffer_set_resident(device,ids[i],FGO_RESIDENT_NONE)==FGO_OK && fgo_resource_release(device,ids[i])==FGO_OK);ids[i]=0;}
    CHECK(fgo_resource_release(device,plain)==FGO_OK);
    CHECK(fgo_device_drain(device)==FGO_OK);fgo_device_destroy(device);device=NULL;
    result=0;printf("PASS: owned %s resource addresses (%u checks), %s; ranges exclusive, offset arithmetic, residency and release invalidation; no shader or draw\n",argv[1],checks,contract?"contract fixture with test addresses":"native device addresses for 12MiB+24MiB+1MiB buffers");
failed:
    if(other)fgo_device_destroy(other);if(device)fgo_device_destroy(device);return result;
}

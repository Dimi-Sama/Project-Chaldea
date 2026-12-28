/* Owned core rollback fixture. No driver, GPU, guest image or native process.
   The mock represents a partial backend allocation whose failed close must
   remain reachable through the core's single cleanup owner. */
#include "graphics.h"
#include "backend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if(!(x)) { fprintf(stderr,"stream lifetime line %d: %s\n",__LINE__,#x);goto failed; } ++checks; } while(0)
enum { FAIL_WITH_OWNER=1,FAIL_WITHOUT_OWNER=2,OPEN_SUCCESS=3 };
typedef struct mock mock;
typedef struct { mock *backend;uint32_t close_attempts,fail_first_close; } owned_stream;
struct mock {
    uint32_t owner,mode,open_calls,allocations,releases,live,close_calls;
    uint32_t commands,presents,snapshots,destroyed;
};
static int owner(void *p){return ((mock*)p)->owner!=0;}
static void yield(void *p){(void)p;}
static fgo_status texture(void *p,const fgo_texture_desc *d,void **out){(void)p;(void)d;*out=NULL;return FGO_UNAVAILABLE;}
static fgo_status sampler(void *p,const fgo_sampler_desc *d,void **out){(void)p;(void)d;*out=NULL;return FGO_UNAVAILABLE;}
static void deletion(void *p,uint32_t kind,void *payload){(void)p;(void)kind;(void)payload;}
static fgo_status upload(void *p,uint32_t slot,const uint8_t *v,uint64_t vb,const uint8_t *u,uint64_t ub){(void)p;(void)slot;(void)v;(void)vb;(void)u;(void)ub;return FGO_UNAVAILABLE;}
static fgo_status submit(void *p,const fgo_frame_packet *packet){(void)p;(void)packet;return FGO_UNAVAILABLE;}
static fgo_status poll(void *p,uint32_t slot,uint32_t *result){(void)p;(void)slot;(void)result;return FGO_UNAVAILABLE;}
static fgo_status capture(void *p,uint32_t slot,uint8_t *bytes,uint64_t count){(void)p;(void)slot;(void)bytes;(void)count;return FGO_UNAVAILABLE;}
static fgo_status idle(void *p){(void)p;return FGO_OK;}
static void destroy(void *p){++((mock*)p)->destroyed;}
static fgo_status stream_call(void *p,const char *name,const fgo_stream_args *a,uint64_t *result){
    owned_stream *s=p;if(strcmp(name,"owned-probe"))return FGO_UNAVAILABLE;
    ++s->backend->commands;*result=a->i[0]^UINT64_C(0x52455441494e4544);return FGO_OK;
}
static fgo_status stream_present(void *p){++((owned_stream*)p)->backend->presents;return FGO_OK;}
static fgo_status stream_stats(void *p,fgo_stream_stats *out){
    mock *m=((owned_stream*)p)->backend;++m->snapshots;memset(out,0,sizeof *out);out->calls=m->commands;out->presents=m->presents;return FGO_OK;
}
static fgo_status stream_close(void *p){
    owned_stream *s=p;mock *m=s->backend;++m->close_calls;
    if(++s->close_attempts==1 && s->fail_first_close)return FGO_IO_ERROR;
    --m->live;++m->releases;free(s);return FGO_OK;
}
static fgo_status stream_open(void *p,fgo_device *device,const char *vocabulary,const char *directory,fgo_stream_ops *ops,void **self){
    (void)device;(void)directory;mock *m=p;++m->open_calls;*self=NULL;memset(ops,0,sizeof *ops);
    if(strcmp(vocabulary,"owned-lifetime"))return FGO_UNAVAILABLE;
    if(m->mode==FAIL_WITHOUT_OWNER)return FGO_DRIVER_ERROR;
    owned_stream *s=calloc(1,sizeof *s);if(!s)return FGO_UNAVAILABLE;
    s->backend=m;s->fail_first_close=m->mode==FAIL_WITH_OWNER;++m->allocations;++m->live;
    *ops=(fgo_stream_ops){stream_call,stream_present,stream_stats,stream_close};*self=s;
    return m->mode==FAIL_WITH_OWNER?FGO_DRIVER_ERROR:FGO_OK;
}
static fgo_semantic_ops operations(void){
    fgo_semantic_ops ops={0};ops.owner_thread=owner;ops.yield_thread=yield;ops.texture=texture;ops.sampler=sampler;
    ops.delete_resource=deletion;ops.upload=upload;ops.submit=submit;ops.poll=poll;ops.capture=capture;
    ops.wait_idle=idle;ops.destroy=destroy;ops.stream_open=stream_open;return ops;
}
int main(void){
    unsigned checks=0;int result=1;mock m={0};m.owner=1;m.mode=FAIL_WITH_OWNER;
    fgo_device *device=NULL;fgo_stream *stream=NULL,*duplicate=NULL;
    fgo_device_desc desc={4,4,256,256,NULL,NULL,{0}};
    fgo_stream_args args={{17},{0}};uint64_t answer=UINT64_C(0xa55aa55af00df00d);
    fgo_stream_stats before,stats;memset(&before,0xa5,sizeof before);stats=before;
    CHECK(fgo_device_from_backend(&desc,&m,operations(),&device)==FGO_OK);
    CHECK(fgo_device_stream_open(device,"owned-lifetime",NULL,&stream)==FGO_DRIVER_ERROR && stream && m.live==1 && m.allocations==1);
    fgo_device_destroy(device);CHECK(!m.destroyed && m.live==1);
    CHECK(fgo_stream_call(stream,"owned-probe",&args,&answer)==FGO_UNAVAILABLE && answer==UINT64_C(0xa55aa55af00df00d));
    CHECK(fgo_stream_present(stream)==FGO_UNAVAILABLE);
    CHECK(fgo_stream_snapshot(stream,&stats)==FGO_UNAVAILABLE && !memcmp(&stats,&before,sizeof stats));
    CHECK(!m.commands && !m.presents && !m.snapshots);
    CHECK(fgo_device_stream_open(device,"owned-lifetime",NULL,&duplicate)==FGO_INVALID && !duplicate && m.open_calls==1);
    CHECK(fgo_stream_close(stream)==FGO_IO_ERROR && m.close_calls==1 && m.live==1 && !m.releases);
    fgo_device_destroy(device);CHECK(!m.destroyed && m.live==1);
    CHECK(fgo_device_stream_open(device,"owned-lifetime",NULL,&duplicate)==FGO_INVALID && !duplicate && m.open_calls==1);
    CHECK(fgo_stream_call(stream,"owned-probe",&args,&answer)==FGO_UNAVAILABLE);
    CHECK(fgo_stream_present(stream)==FGO_UNAVAILABLE && fgo_stream_snapshot(stream,&stats)==FGO_UNAVAILABLE);
    CHECK(!m.commands && !m.presents && !m.snapshots && m.live==1);
    m.owner=0;
    fgo_status wrong=fgo_stream_close(stream);m.owner=1;
    CHECK(wrong==FGO_INVALID && m.close_calls==1 && m.live==1);
    CHECK(fgo_stream_close(stream)==FGO_OK);stream=NULL;
    CHECK(m.close_calls==2 && m.releases==1 && !m.live);

    /* A creation error without backend ownership returns no cleanup wrapper,
       leaves the device slot free, and never invokes a phantom close. */
    m.mode=FAIL_WITHOUT_OWNER;
    CHECK(fgo_device_stream_open(device,"owned-lifetime",NULL,&stream)==FGO_DRIVER_ERROR && !stream && m.open_calls==2);
    CHECK(m.allocations==1 && m.releases==1 && m.close_calls==2);
    m.mode=OPEN_SUCCESS;
    CHECK(fgo_device_stream_open(device,"owned-lifetime",NULL,&stream)==FGO_OK && stream && m.open_calls==3 && m.live==1);
    CHECK(fgo_stream_call(stream,"owned-probe",&args,&answer)==FGO_OK && answer==(args.i[0]^UINT64_C(0x52455441494e4544)));
    CHECK(fgo_stream_present(stream)==FGO_OK);
    CHECK(fgo_stream_snapshot(stream,&stats)==FGO_OK && stats.calls==1 && stats.presents==1 && m.snapshots==1);
    CHECK(fgo_device_stream_open(device,"owned-lifetime",NULL,&duplicate)==FGO_INVALID && !duplicate && m.open_calls==3);
    CHECK(fgo_stream_close(stream)==FGO_OK);stream=NULL;
    CHECK(m.allocations==2 && m.releases==2 && m.close_calls==3 && !m.live);
    fgo_device_destroy(device);device=NULL;CHECK(m.destroyed==1);
    result=0;printf("PASS: %u owned stream creation/close rollback checks; retained owner, blocked commands, retry, NULL-self failure and normal reopen; no GPU\n",checks);
failed:
    /* Test failure cleanup still honors the backend's one retryable owner. */
    m.owner=1;
    if(stream){fgo_status s=fgo_stream_close(stream);if(s)s=fgo_stream_close(stream);if(s)return 1;}
    if(device)fgo_device_destroy(device);
    return result;
}

#include "runtime.h"
#include "guest.h"
#include "adapters.h"
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"runtime check line %d: %s\n",__LINE__,#x); return 1; } } while (0)
typedef struct { uint32_t events[32],count; } timeline;
typedef struct { timeline *time; uint32_t id,polls,fail_start,fail_ready; fgo_runtime *runtime; uint32_t reentry_ok; } service_state;
static uint32_t check_reentry(service_state *s) {
    if (!s->runtime) return 1;
    uint32_t ok=fgo_runtime_destroy(s->runtime)==FGO_INVALID && fgo_runtime_stop(s->runtime)==FGO_INVALID &&
        fgo_runtime_start(s->runtime)==FGO_INVALID && fgo_runtime_poll(s->runtime)==FGO_INVALID;
    if (ok) s->reentry_ok++; return ok;
}
static fgo_status start(void *p) { service_state *s=p; if (!check_reentry(s)) return FGO_INVALID; s->time->events[s->time->count++]=s->id; return s->fail_start ? FGO_IO_ERROR : FGO_OK; }
static fgo_status ready(void *p) { service_state *s=p; if (!check_reentry(s)) return FGO_INVALID; s->time->events[s->time->count++]=s->id+10; if (s->fail_ready) return FGO_IO_ERROR; return ++s->polls==1 ? FGO_UNAVAILABLE : FGO_OK; }
static void stop(void *p) { service_state *s=p; (void)check_reentry(s); s->time->events[s->time->count++]=s->id+20; }
static fgo_status failed_boot(void *p,fgo_runtime *r) { uint32_t *count=p; count[0]++; if (fgo_runtime_stop(r)!=FGO_INVALID || fgo_runtime_destroy(r)!=FGO_INVALID) return FGO_INVALID; return FGO_IO_ERROR; }
static fgo_status valid_boot(void *p,fgo_runtime *r) { (void)r; ((uint32_t *)p)[0]++; return FGO_OK; }
static fgo_status step(void *p,fgo_runtime *r,uint32_t *next) { (void)r; ((uint32_t *)p)[1]++; *next=0; return FGO_OK; }
static fgo_status invalid_step(void *p,fgo_runtime *r,uint32_t *next) { (void)r; ((uint32_t *)p)[1]++; *next=2; return FGO_OK; }
static void shutdown(void *p,fgo_runtime *r) { (void)r; ((uint32_t *)p)[2]++; }
static fgo_runtime_desc desc(const char *data,const char *writable) {
    fgo_runtime_desc d={0}; d.data_root_utf8=data; d.writable_root_utf8=writable;
    fgo_runtime_config_default(&d.config); d.config.backend=0; d.startup_timeout_ns=UINT64_C(1000000000); return d;
}
int main(int argc,char **argv) {
    CHECK(argc==3); fgo_runtime_config config={0};
    CHECK(fgo_runtime_config_load(argv[1],"runtime.cfg",&config)==FGO_OK && config.width==64 && config.backend==1);
    fgo_runtime_config saved=config;
    const char *invalid[]={"renderer.width=0\n","renderer.width=64\nrenderer.width=32\n","unknown=1\n","renderer.backend=4\n","timing.target_fps=9999999999999999999999\n","runtime.version=2\n"};
    for (uint32_t i=0;i<sizeof(invalid)/sizeof(invalid[0]);i++) { CHECK(fgo_runtime_config_parse(invalid[i],(uint32_t)strlen(invalid[i]),&config)==FGO_INVALID); CHECK(!memcmp(&config,&saved,sizeof(config))); }
    { fgo_runtime_config v=saved; const char *vk="renderer.backend=3\n"; CHECK(fgo_runtime_config_parse(vk,(uint32_t)strlen(vk),&v)==FGO_OK && v.backend==3); } /* 3: the Vulkan renderer */
    const char with_nul[]="renderer.width=64\0timing.target_fps=60";
    CHECK(fgo_runtime_config_parse(with_nul,sizeof(with_nul)-1,&config)==FGO_INVALID);
    fgo_runtime *r=NULL; fgo_runtime_desc d=desc(argv[1],argv[2]); CHECK(fgo_runtime_create(&d,&r)==FGO_OK);
    char bytes[128]; uint64_t count=99; memset(bytes,0x55,sizeof(bytes));
    CHECK(fgo_runtime_read(r,FGO_ROOT_DATA,"manifest.txt",bytes,3,&count)==FGO_UNAVAILABLE && count==99 && (uint8_t)bytes[0]==0x55);
    CHECK(fgo_runtime_read(r,FGO_ROOT_DATA,"manifest.txt",bytes,sizeof(bytes),&count)==FGO_OK && count>0);
    CHECK(fgo_runtime_write(r,FGO_ROOT_DATA,"must-not-write.txt","x",1)==FGO_INVALID);
    const char *bad[]={"../outside","/absolute","a/../b","a//b","NUL","CON.txt","a:stream","a\\b","trailing/"};
    for (uint32_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++) CHECK(fgo_runtime_write(r,FGO_ROOT_STATE,bad[i],"x",1)==FGO_INVALID);
    const char content[]="owned-state";
    CHECK(fgo_runtime_write(r,FGO_ROOT_STATE,"nested/check.txt",content,sizeof(content)-1)==FGO_OK);
    CHECK(fgo_runtime_read(r,FGO_ROOT_STATE,"nested/check.txt",bytes,sizeof(bytes),&count)==FGO_OK && count==sizeof(content)-1 && !memcmp(bytes,content,(size_t)count));
    CHECK(fgo_runtime_write(r,FGO_ROOT_CACHE,"cache.txt","cache",5)==FGO_OK);
    CHECK(fgo_runtime_log(r,1,"fixture","line one\nline two")==FGO_OK);
    CHECK(fgo_runtime_log(r,1,"bad\nsubsystem","x")==FGO_INVALID);
    uint64_t before=fgo_runtime_monotonic_ns(),after=fgo_runtime_monotonic_ns(); CHECK(before && after>=before);
    timeline time={0}; service_state a={&time,1,0,0,0,r,0},b={&time,2,0,0,0,r,0};
    fgo_service sa={"a",&a,start,ready,stop},sb={"b",&b,start,ready,stop};
    CHECK(fgo_runtime_add_service(r,&sa)==FGO_OK && fgo_runtime_add_service(r,&sa)==FGO_INVALID && fgo_runtime_add_service(r,&sb)==FGO_OK);
    CHECK(fgo_runtime_start(r)==FGO_UNAVAILABLE && time.count==1 && time.events[0]==1);
    CHECK(fgo_runtime_add_service(r,&sa)==FGO_INVALID);
    CHECK(fgo_runtime_poll(r)==FGO_UNAVAILABLE && time.count==2 && time.events[1]==11);
    CHECK(fgo_runtime_poll(r)==FGO_UNAVAILABLE && time.count==4 && time.events[2]==11 && time.events[3]==2);
    CHECK(fgo_runtime_poll(r)==FGO_UNAVAILABLE);
    CHECK(fgo_runtime_poll(r)==FGO_OK && fgo_runtime_state(r)==FGO_RUNTIME_RUNNING && !fgo_runtime_graphics(r));
    uint32_t calls[3]={0},steps=777; fgo_core_api core={1,calls,failed_boot,step,shutdown};
    CHECK(fgo_runtime_execute(r,&core,3,&steps)==FGO_IO_ERROR && calls[0]==1 && !calls[1] && calls[2]==1 && steps==0);
    memset(calls,0,sizeof(calls)); core.boot=valid_boot; core.step=invalid_step;
    CHECK(fgo_runtime_execute(r,&core,3,&steps)==FGO_INVALID && calls[0]==1 && calls[1]==1 && calls[2]==1);
    CHECK(fgo_runtime_stop(r)==FGO_OK && time.events[time.count-2]==22 && time.events[time.count-1]==21);
    CHECK(a.reentry_ok==4 && b.reentry_ok==4);
    count=time.count; CHECK(fgo_runtime_stop(r)==FGO_OK && time.count==count && fgo_runtime_start(r)==FGO_INVALID);
    CHECK(fgo_runtime_destroy(r)==FGO_OK);
    time=(timeline){0}; a=(service_state){&time,1,0,0,0,NULL,0}; b=(service_state){&time,2,0,1,0,NULL,0};
    CHECK(fgo_runtime_create(&d,&r)==FGO_OK && fgo_runtime_add_service(r,&sa)==FGO_OK && fgo_runtime_add_service(r,&sb)==FGO_OK);
    CHECK(fgo_runtime_start(r)==FGO_UNAVAILABLE && fgo_runtime_poll(r)==FGO_UNAVAILABLE && fgo_runtime_poll(r)==FGO_IO_ERROR);
    CHECK(fgo_runtime_state(r)==FGO_RUNTIME_FAILED && time.events[time.count-1]==21 && time.events[time.count-2]==2);
    CHECK(fgo_runtime_destroy(r)==FGO_OK);
    time=(timeline){0}; a=(service_state){&time,1,0,0,1,NULL,0};
    CHECK(fgo_runtime_create(&d,&r)==FGO_OK && fgo_runtime_add_service(r,&sa)==FGO_OK && fgo_runtime_start(r)==FGO_UNAVAILABLE);
    CHECK(fgo_runtime_poll(r)==FGO_IO_ERROR && time.events[time.count-1]==21); CHECK(fgo_runtime_destroy(r)==FGO_OK);
    time=(timeline){0}; a=(service_state){&time,1,0,0,0,NULL,0}; d.startup_timeout_ns=1;
    CHECK(fgo_runtime_create(&d,&r)==FGO_OK && fgo_runtime_add_service(r,&sa)==FGO_OK && fgo_runtime_start(r)==FGO_UNAVAILABLE);
    CHECK(fgo_runtime_poll(r)==FGO_UNAVAILABLE && fgo_runtime_state(r)==FGO_RUNTIME_FAILED && time.events[time.count-1]==21);
    CHECK(fgo_runtime_destroy(r)==FGO_OK);
    d=desc(argv[1],argv[1]); r=(fgo_runtime *)(uintptr_t)1;
    CHECK(fgo_runtime_create(&d,&r)==FGO_INVALID && r==(fgo_runtime *)(uintptr_t)1);
    uint8_t image[16]={0},*span=(uint8_t *)(uintptr_t)1; fgo_guest_memory memory={image,sizeof(image),1};
    CHECK(fgo_guest_span(&memory,4,8,1,&span)==FGO_OK && span==image+4); span[0]=7; CHECK(image[4]==7);
    span=(uint8_t *)(uintptr_t)1; CHECK(fgo_guest_span(&memory,UINT64_MAX,1,0,&span)==FGO_INVALID && span==(uint8_t *)(uintptr_t)1);
    memory.writable=0; CHECK(fgo_guest_span(&memory,0,1,1,&span)==FGO_INVALID);
    puts("owned runtime filesystem/configuration/lifecycle/guest-boundary checks passed"); return 0;
}

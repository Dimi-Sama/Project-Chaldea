#include "runtime.h"
#include "guest.h"
#include "guest_extensions.h"
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#ifdef FGO_WITH_R2
#include "r2_client.h"
#endif
#ifdef FGO_WITH_R3
#include "r3.h"
#endif
#ifdef FGO_WITH_R4
#include "r4.h"
#endif
#if (defined(FGO_WITH_R2) + defined(FGO_WITH_R3) + defined(FGO_WITH_R4)) > 1
#error "Select one distinct guest CPU profile per owned executable"
#endif
/* Owned surrounding core/data/geometry. Optional clients call the pinned
   generated subsystems; they never execute original instructions or invoke
   a launcher, shell, database or external service. */
typedef struct {
    fgo_guest_context guest;
    uint8_t memory[16];
    fgo_id texture,sampler,binding,target;
    uint32_t frames,captures,capture_failed,booted,shutdowns,events[16],event_count;
#ifdef FGO_WITH_R2
    const char *image_path,*fixtures_path,*r2_output;
    fgo_translated *translated;
#endif
#ifdef FGO_WITH_R3
    const char *image_path,*r3_output;
    fgo_r3 *r3;
#endif
#ifdef FGO_WITH_R4
    const char *image_path,*r4_output;
    fgo_r4 *r4;
#endif
#if defined(FGO_WITH_R2) || defined(FGO_WITH_R3) || defined(FGO_WITH_R4)
    uint32_t translated_executed,translated_shutdown;
    fgo_status translated_teardown_status;
#endif
} synthetic_core;
typedef struct { synthetic_core *core; uint32_t id,ready_polls; } synthetic_service;
static void event(synthetic_core *c,uint32_t value) { if (c->event_count<16) c->events[c->event_count++]=value; }
static fgo_status service_start(void *p) { synthetic_service *s=p; event(s->core,s->id); return FGO_OK; }
static fgo_status service_ready(void *p) {
    synthetic_service *s=p; if (++s->ready_polls==1) return FGO_UNAVAILABLE;
    event(s->core,s->id+10);
    if (s->id==2) {
        fgo_message message={0}; message.version=1; message.type=FGO_MESSAGE_PING; message.sequence=1;
        message.payload_size=2; message.payload[0]='P'; message.payload[1]='1';
        return fgo_channel_send(fgo_runtime_messages(s->core->guest.runtime),&message);
    }
    return FGO_OK;
}
static void service_stop(void *p) { synthetic_service *s=p; event(s->core,s->id+20); }
static void diagnostic(void *p,uint32_t severity,const char *message) { (void)p; fprintf(stderr,"[%u] %s\n",severity,message); }
static void capture(void *p,uint64_t frame,const uint8_t *rgba,uint64_t bytes) {
    synthetic_core *c=p; char name[64]; snprintf(name,sizeof(name),"frames/frame-%02" PRIu64 ".rgba",frame);
    if (frame<1 || frame>3 || fgo_runtime_write(c->guest.runtime,FGO_ROOT_CACHE,name,rgba,bytes)) c->capture_failed=1;
    c->captures++;
}
static fgo_status core_boot(void *p,fgo_runtime *r) {
    synthetic_core *c=p; c->booted=1; event(c,100);
    char manifest[64]={0}; uint64_t bytes=0; fgo_status s=fgo_runtime_read(r,FGO_ROOT_DATA,"manifest.txt",manifest,sizeof(manifest)-1,&bytes);
    /* Exact owned version marker, allowing LF/CRLF; not a game identity hash. */
    if (s || !((bytes==24 && !memcmp(manifest,"owned-synthetic-data-v1\n",24)) ||
               (bytes==25 && !memcmp(manifest,"owned-synthetic-data-v1\r\n",25)))) return FGO_INVALID;
    fgo_message message={0}; s=fgo_channel_receive(fgo_runtime_messages(r),&message);
    if (s || message.payload_size!=2 || memcmp(message.payload,"P1",2)) return FGO_INVALID;
    fgo_input_snapshot input={0}; input.sequence=1; input.buttons=FGO_BUTTON_START; input.touch_count=1; input.touches[0]=(fgo_touch){1,1,32768,32768};
    if ((s=fgo_input_feed(fgo_runtime_input(r),&input))) return s;
    fgo_deck_snapshot deck={0}; deck.sequence=1; deck.card_count=2; deck.logical_ids[0]=42; deck.logical_ids[1]=73;
    if ((s=fgo_deck_publish(fgo_runtime_deck(r),&deck))) return s;
    if ((s=fgo_runtime_write(r,FGO_ROOT_STATE,"core/boot.marker","owned core booted\n",18))) return s;
    if ((s=fgo_runtime_log(r,0,"core","synthetic translated-core boundary booted"))) return s;
#ifdef FGO_WITH_R2
    fgo_translated_desc guest_desc={r,c->image_path};
    if ((s=fgo_translated_create(&guest_desc,&c->translated))) return s;
    if ((s=fgo_r2_client_run(c->translated,c->fixtures_path,c->r2_output))) return s;
    c->translated_executed=1;
    if ((s=fgo_runtime_log(r,0,"translated","R2 fixture results returned; independent oracle validation follows process exit"))) return s;
#endif
#ifdef FGO_WITH_R3
    fgo_r3_desc r3_desc={r,c->image_path};
    if ((s=fgo_r3_create(&r3_desc,&c->r3))) return s;
    if ((s=fgo_r3_run_fixture(c->r3,c->r3_output))) return s;
    c->translated_executed=1;
    if ((s=fgo_runtime_log(r,0,"translated","R3 EH scenarios returned; unchanged independent trace oracle follows process exit"))) return s;
#endif
#ifdef FGO_WITH_R4
    fgo_r4_desc r4_desc={r,c->image_path};
    if ((s=fgo_r4_create(&r4_desc,&c->r4))) return s;
    const fgo_guest_r4_extensions *extensions=fgo_runtime_guest_r4_extensions(r);
    if (!extensions || extensions->interface_version!=FGO_GUEST_R4_EXTENSION_VERSION) return FGO_UNAVAILABLE;
    if ((s=fgo_r4_run_complete(c->r4,c->r4_output))) return s;
    c->translated_executed=1;
    if ((s=fgo_runtime_log(r,0,"translated","R4 full MessagePack/STL and owned thread fixtures returned and joined; device work continues"))) return s;
#endif
    fgo_device *d=fgo_runtime_graphics(r); if (!d) return fgo_runtime_configuration(r)->backend ? FGO_UNAVAILABLE : FGO_OK;
    const uint8_t pixel[]={255,255,255,255}; fgo_texture_desc texture={1,1,FGO_FORMAT_RGBA8_UNORM,0,pixel,4};
    if ((s=fgo_texture_create(d,&texture,&c->texture))) return s;
    fgo_sampler_desc sampler={FGO_FILTER_NEAREST,FGO_WRAP_CLAMP}; if ((s=fgo_sampler_create(d,&sampler,&c->sampler))) return s;
    if ((s=fgo_texture_sampler_create(d,c->texture,c->sampler,&c->binding))) return s;
    const fgo_runtime_config *config=fgo_runtime_configuration(r);
    texture=(fgo_texture_desc){config->width,config->height,FGO_FORMAT_RGBA8_UNORM,1,NULL,0};
    return fgo_texture_create(d,&texture,&c->target);
}
static fgo_status render(synthetic_core *c,fgo_device *d) {
    fgo_status s=fgo_frame_begin(d); if (s) return s;
    fgo_pass pass={c->target,{0,0,0,1},1}; if ((s=fgo_pass_begin(d,&pass))) return s;
    const fgo_semantic_vertex vertices[]={
        {-.5f,-.5f,.5f,0,0,{255,255,255,255}},{.5f,-.5f,.5f,1,0,{255,255,255,255}},
        {.5f,.5f,.5f,1,1,{255,255,255,255}},{-.5f,.5f,.5f,0,1,{255,255,255,255}}};
    const uint16_t indices[]={0,1,2,2,3,0}; fgo_draw_uniform uniform={{0,0,0,1}}; uniform.rgba[c->frames%3]=1;
    fgo_draw draw={0}; fgo_buffer_view vertex;
    if ((s=fgo_frame_allocate(d,FGO_ARENA_VERTEX,sizeof(vertices),16,&vertex)) || (s=fgo_frame_write(d,&vertex,vertices,sizeof(vertices)))) return s;
    for (uint32_t i=0;i<3;i++) { uint32_t offset=i==0 ? 0 : i==1 ? 12 : 20; draw.vertices[i]=vertex; draw.vertices[i].offset+=offset; draw.vertices[i].length-=offset; draw.vertices[i].stride=24; }
    if ((s=fgo_frame_allocate(d,FGO_ARENA_VERTEX,sizeof(indices),2,&draw.indices)) || (s=fgo_frame_write(d,&draw.indices,indices,sizeof(indices)))) return s;
    if ((s=fgo_frame_allocate(d,FGO_ARENA_UNIFORM,sizeof(uniform),256,&draw.uniform)) || (s=fgo_frame_write(d,&draw.uniform,&uniform,sizeof(uniform)))) return s;
    draw.index_count=6; draw.instance_count=1; draw.index_format=FGO_FORMAT_INDEX_U16; draw.primitive=FGO_PRIMITIVE_TRIANGLES;
    draw.stream_count=3; draw.texture_sampler=c->binding; draw.depth_test=1; draw.depth_write=1; draw.cull_back=1;
    if ((s=fgo_draw_record(d,&draw)) || (s=fgo_frame_flush(d))) return s; return fgo_frame_end(d);
}
static fgo_status core_step(void *p,fgo_runtime *r,uint32_t *next) {
    synthetic_core *c=p; fgo_input_snapshot input; fgo_deck_snapshot deck; fgo_status s=fgo_input_poll(fgo_runtime_input(r),&input);
    if (s || input.buttons!=FGO_BUTTON_START || input.touch_count!=1) return FGO_INVALID;
    if (fgo_deck_read(fgo_runtime_deck(r),&deck) || deck.card_count!=2 || deck.logical_ids[1]!=73) return FGO_INVALID;
    uint8_t *counter=NULL; if ((s=fgo_guest_span(&c->guest.data,0,1,1,&counter))) return s;
    fgo_device *d=fgo_runtime_graphics(r); if (d && (s=render(c,d))) return s;
    (*counter)++; c->frames++; *next=c->frames<3; return FGO_OK;
}
static void core_shutdown(void *p,fgo_runtime *r) {
    synthetic_core *c=p; c->shutdowns++; event(c,101); fgo_device *d=fgo_runtime_graphics(r);
#ifdef FGO_WITH_R2
    if (c->translated) {
        c->translated_teardown_status=fgo_translated_destroy(c->translated);
        if (c->translated_teardown_status) {
            char message[96]; snprintf(message,sizeof(message),"guest teardown failed with status %u; terminal boot failure",c->translated_teardown_status);
            (void)fgo_runtime_log(r,2,"translated",message);
        } else { c->translated_shutdown=1; c->translated=NULL; }
    }
#endif
#ifdef FGO_WITH_R3
    if (c->r3) {
        fgo_r3_teardown teardown={0};
        c->translated_teardown_status=fgo_r3_destroy_report(c->r3,&teardown);
        if (c->translated_teardown_status) {
            char message[96]; snprintf(message,sizeof(message),"R3 guest teardown failed with status %u; terminal boot failure",c->translated_teardown_status);
            (void)fgo_runtime_log(r,2,"translated",message);
        } else { c->translated_shutdown=1; c->r3=NULL; }
        char report[768];
        int length=snprintf(report,sizeof(report),"{\"profileVersion\":3,\"status\":%u,\"stackReleased\":%s,\"imageReleased\":%s,\"reclaimedOwnedAllocations\":%" PRIu64 ",\"remainingOwnedAllocations\":%" PRIu64 ",\"exceptionObjectsAbandoned\":%" PRIu64 ",\"exceptionObjectsActive\":%" PRIu64 ",\"r4ExtensionInstalled\":%s}\n",c->translated_teardown_status,teardown.stack_released ? "true":"false",teardown.image_released ? "true":"false",teardown.reclaimed_owned_allocations,teardown.remaining_owned_allocations,teardown.exception_objects_abandoned,teardown.exception_objects_active,fgo_runtime_guest_r4_extensions(r) ? "true":"false");
        if (length<0 || length>=(int)sizeof(report) || fgo_runtime_write(r,FGO_ROOT_STATE,"guest-teardown.json",report,(uint64_t)length)) c->capture_failed=1;
    }
#endif
#ifdef FGO_WITH_R4
    if (c->r4) {
        fgo_status finish=fgo_r4_finish(c->r4);
        fgo_r4_stats stats={0}; fgo_status snapshot=fgo_r4_snapshot(c->r4,&stats);
        fgo_r4_teardown teardown={0}; fgo_status destroy=fgo_r4_destroy_report(c->r4,&teardown);
        c->translated_teardown_status=finish ? finish : snapshot ? snapshot : destroy;
        if (!destroy) c->r4=NULL;
        if (!c->translated_teardown_status) c->translated_shutdown=1;
        char report[2048];
        int length=snprintf(report,sizeof(report),"{\"profileVersion\":4,\"status\":%u,\"workersJoined\":%u,\"guestThreadsReleased\":%u,\"stacksReleased\":%u,\"ehStatesReleased\":%u,\"tlsBlocksReleased\":%u,\"importArraysReleased\":%u,\"traceFilesClosed\":%u,\"eventsClosed\":%u,\"syncObjectsReleased\":%u,\"expectedSyncObjects\":%u,\"observerRemoved\":%s,\"imageReleased\":%s,\"exitCallbacksCalled\":%u,\"remainingOwnedAllocations\":%" PRIu64 ",\"remainingExceptionMessages\":%" PRIu64 ",\"nativeCxxExceptions\":%" PRIu64 ",\"mainCompleted\":%u,\"concurrentCompleted\":%u,\"interleavedACompleted\":%u,\"interleavedBCompleted\":%u,\"headersMapped\":%s,\"imageNonExecutable\":%s,\"crtInitialized\":%s,\"registryCleared\":%s,\"r5ExtensionInstalled\":%s}\n",c->translated_teardown_status,teardown.workers_joined,teardown.guest_threads_released,teardown.stacks_released,teardown.eh_states_released,teardown.tls_blocks_released,teardown.import_arrays_released,teardown.trace_files_closed,teardown.events_closed,teardown.sync_objects_released,stats.sync_objects,teardown.observer_removed ? "true":"false",teardown.image_released ? "true":"false",teardown.exit_callbacks_called,teardown.remaining_traced_allocations,teardown.remaining_exception_messages,stats.native_cxx_exceptions,stats.main_completed,stats.concurrent_completed,stats.interleaved_a_completed,stats.interleaved_b_completed,stats.image_headers_mapped ? "true":"false",stats.image_non_executable ? "true":"false",stats.crt_initialized ? "true":"false",fgo_runtime_guest_r4_extensions(r) ? "false":"true",fgo_runtime_guest_r5_sax_extensions(r) ? "true":"false");
        if (length<0 || length>=(int)sizeof(report) || fgo_runtime_write(r,FGO_ROOT_STATE,"guest-teardown.json",report,(uint64_t)length)) c->capture_failed=1;
    }
#endif
    if (d) {
        const fgo_id ids[]={c->binding,c->texture,c->sampler,c->target};
        for (uint32_t i=0;i<4;i++) if (ids[i] && fgo_resource_release(d,ids[i])) c->capture_failed=1;
        if (fgo_device_drain(d)) c->capture_failed=1;
    }
    if (fgo_runtime_log(r,0,"core","synthetic core shutdown")) c->capture_failed=1;
}
int main(int argc,char **argv) {
    uint32_t expected_argc=4;
    const char *guest_arguments="";
#ifdef FGO_WITH_R2
    expected_argc=7;
    guest_arguments=" work-image owned-fixtures owned-r2-output";
#endif
#ifdef FGO_WITH_R3
    expected_argc=6;
    guest_arguments=" work-image owned-r3-output";
#endif
#ifdef FGO_WITH_R4
    expected_argc=6;
    guest_arguments=" work-image owned-r4-output";
#endif
    if ((uint32_t)argc!=expected_argc || (strcmp(argv[1],"gl") && strcmp(argv[1],"vk") && strcmp(argv[1],"headless"))) { fprintf(stderr,"usage: runtime-boot gl|vk|headless owned-data-root owned-writable-root%s\n",guest_arguments); return 2; }
    fgo_runtime_config config; fgo_status s=fgo_runtime_config_load(argv[2],"runtime.cfg",&config);
    if (s) { fprintf(stderr,"owned configuration load failed: %u; path: %s/runtime.cfg\n",s,argv[2]); return 1; }
    config.backend=!strcmp(argv[1],"gl") ? 1 : !strcmp(argv[1],"vk") ? 2 : 0;
    if (config.width!=64 || config.height!=64) { fprintf(stderr,"Owned boot oracle requires 64x64 configuration.\n"); return 1; }
    synthetic_core c={0}; c.guest.data=(fgo_guest_memory){c.memory,sizeof(c.memory),1};
#ifdef FGO_WITH_R2
    c.image_path=argv[4]; c.fixtures_path=argv[5]; c.r2_output=argv[6];
#endif
#ifdef FGO_WITH_R3
    c.image_path=argv[4]; c.r3_output=argv[5];
#endif
#ifdef FGO_WITH_R4
    c.image_path=argv[4]; c.r4_output=argv[5];
#endif
    fgo_runtime_desc desc={argv[2],argv[3],config,{diagnostic,NULL},capture,&c,UINT64_C(10000000000)};
    fgo_runtime *runtime=NULL; s=fgo_runtime_create(&desc,&runtime); if (s) { fprintf(stderr,"owned runtime create failed: %u\n",s); return 1; }
    c.guest.runtime=runtime; synthetic_service a={&c,1,0},b={&c,2,0};
    fgo_service services[]={{"fixture-data",&a,service_start,service_ready,service_stop},{"fixture-input",&b,service_start,service_ready,service_stop}};
    for (uint32_t i=0;i<2 && !s;i++) s=fgo_runtime_add_service(runtime,&services[i]);
    if (!s) { s=fgo_runtime_start(runtime); for (uint32_t i=0;i<16 && s==FGO_UNAVAILABLE && fgo_runtime_state(runtime)==FGO_RUNTIME_STARTING;i++) s=fgo_runtime_poll(runtime); }
    uint32_t steps=0; fgo_core_api api={1,&c,core_boot,core_step,core_shutdown};
    if (!s) s=fgo_runtime_execute(runtime,&api,3,&steps);
    fgo_frame_stats stats={0}; if (fgo_runtime_graphics(runtime)) fgo_device_stats(fgo_runtime_graphics(runtime),&stats);
    fgo_status stop_status=fgo_runtime_stop(runtime); if (!s) s=stop_status;
#if defined(FGO_WITH_R2) || defined(FGO_WITH_R3) || defined(FGO_WITH_R4)
    if (!s && c.translated_teardown_status) s=c.translated_teardown_status;
#endif
    const uint32_t expected[]={1,11,2,12,100,101,22,21};
    if (!s && (steps!=3 || c.frames!=3 || c.memory[0]!=3 || c.shutdowns!=1 || c.capture_failed || c.event_count!=8 || memcmp(c.events,expected,sizeof(expected)) ||
        (config.backend && (c.captures!=3 || stats.submitted!=3 || stats.completed!=3)))) s=FGO_INVALID;
#if defined(FGO_WITH_R2) || defined(FGO_WITH_R3) || defined(FGO_WITH_R4)
    if (!s && (!c.translated_executed || !c.translated_shutdown)) s=FGO_INVALID;
#endif
    char events[192]={0}; uint32_t used=0;
    for (uint32_t i=0;i<c.event_count;i++) { int added=snprintf(events+used,sizeof(events)-used,"%s%u",i ? "," : "",c.events[i]); if (added<0 || (uint32_t)added>=sizeof(events)-used) { s=FGO_INVALID; break; } used+=(uint32_t)added; }
    uint32_t translated_executed=0,translated_shutdown=0; fgo_status translated_teardown=FGO_OK;
#if defined(FGO_WITH_R2) || defined(FGO_WITH_R3) || defined(FGO_WITH_R4)
    translated_executed=c.translated_executed; translated_shutdown=c.translated_shutdown; translated_teardown=c.translated_teardown_status;
#endif
    char report[1024]; int n=snprintf(report,sizeof(report),"{\"schemaVersion\":1,\"reportStage\":\"after-stop-before-report-write-and-destroy\",\"scope\":\"owned synthetic boot\",\"backend\":\"%s\",\"status\":%u,\"steps\":%u,\"frames\":%u,\"captures\":%u,\"gpuExecuted\":%s,\"submitted\":%" PRIu64 ",\"completed\":%" PRIu64 ",\"coreShutdowns\":%u,\"serviceEvents\":[%s],\"serviceOrderVerified\":%s,\"externalLauncherUsed\":false,\"originalGameExecuted\":false,\"originalInstructionsExecuted\":false,\"translatedSubsystemExecuted\":%s,\"translatedGuestShutdown\":%s,\"translatedTeardownStatus\":%u}\n",argv[1],s,steps,c.frames,c.captures,stats.submitted ? "true" : "false",stats.submitted,stats.completed,c.shutdowns,events,c.event_count==8 && !memcmp(c.events,expected,sizeof(expected)) ? "true" : "false",translated_executed ? "true" : "false",translated_shutdown ? "true" : "false",translated_teardown);
    if (n<0 || n>=(int)sizeof(report) || fgo_runtime_write(runtime,FGO_ROOT_STATE,"boot.json",report,(uint64_t)n)) s=FGO_IO_ERROR;
    /* If guest teardown failed, retain its borrowed runtime until terminal process
       exit. Never resume that guest or report a clean shutdown. */
    uint32_t may_destroy_runtime=1;
#ifdef FGO_WITH_R2
    may_destroy_runtime=c.translated==NULL;
#endif
#ifdef FGO_WITH_R3
    may_destroy_runtime=c.r3==NULL;
#endif
#ifdef FGO_WITH_R4
    may_destroy_runtime=c.r4==NULL;
#endif
    if (may_destroy_runtime) { fgo_status destroy_status=fgo_runtime_destroy(runtime); if (!s) s=destroy_status; }
#if defined(FGO_WITH_R2) || defined(FGO_WITH_R3) || defined(FGO_WITH_R4)
    printf("translated-subsystem executed=%u shutdown=%u; original instructions never executed\n",c.translated_executed,c.translated_shutdown);
#endif
    printf("owned synthetic boot backend=%s status=%u steps=%u captures=%u\n",argv[1],s,steps,c.captures); return s ? 1 : 0;
}

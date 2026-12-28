/* The C++ version of guest_witness.h; without the Rust library (src/runtime-rs/src/guest/witness.rs), and in
   tests/witness_compare. Included in whole_boot.cpp. */
#include "guest_witness.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>
#ifndef M32
#define M8(a) (*(uint8_t *)(uintptr_t)(a))
#define M32(a) (*(uint32_t *)(uintptr_t)(a))
#define M64(a) (*(u64 *)(uintptr_t)(a))
#endif
struct fgo_witness {
fgo_witness_host host;
fgo_witness_tutorial t={0,0,0,~0u,~0u,0,-1.0f,0,0,0,0,0,0,0};
u32 slot_held=0,slot_log_lines=0,tutorial_log_lines=0,last[6]={~0u,~0u,~0u,~0u,~0u,~0u};
uint64_t gf0=0,go0=0;double gl0=0,gi0=0;
fgo_witness_ranges n={};
unsigned long long repaired[9]={};
explicit fgo_witness(const fgo_witness_host &h):host(h){}
void log(const char *format,...){char text[4096];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.log(text);}
unsigned long long rva(u64 a)const{return a>=host.image&&a-host.image<host.image_bytes?a-host.image:a;}
/* Device resource accounting at scene boundaries (read only; owner thread, otherwise nothing is printed). */
void portable_gfx_resources_log(const char *why,u32 pass){
    fgo_resource_stats r={};if(!host.resources(&r))return;if(!r.capacity)return;
    fgo_witness_memory memory={};
    if(host.memory(&memory))
        log("portable.process.memory %s pass=%u: private %.0f MiB (peak commit %.0f MiB), working set %.0f MiB (peak %.0f MiB)",why,pass,
              memory.private_bytes,memory.peak_commit,memory.working_set,memory.peak_working_set);
    uint32_t entries=0;char line[1024]={};const uint32_t asked=host.buffers(&entries,line,sizeof line);if(!asked)return;
    log("portable.gfx.resources %s pass=%u: live %u (buffers %u, textures %u, samplers %u, bindings %u), retiring %u, slots %u/%u (free %u, "
          "high water %u), buffer storage %.1f MiB (high water %.1f MiB), created %llu, reclaimed %llu, table-full refusals %llu, bridge entries %u, "
          "stream presents %llu (device finished with %llu), in present %.3f s, reclaim %.3f s over %llu passes deleting %llu",why,pass,r.live,r.live_buffers,r.live_textures,r.live_samplers,r.live_bindings,r.retiring,
          r.slots,r.capacity,r.free_slots,r.live_high_water,r.live_buffer_bytes/1048576.0,r.live_buffer_bytes_high_water/1048576.0,
          (unsigned long long)r.created,(unsigned long long)r.reclaimed,(unsigned long long)r.table_full_refusals,entries,
          (unsigned long long)r.stream_presents,(unsigned long long)r.stream_completed,r.stream_present_seconds,r.reclaim_seconds,
          (unsigned long long)r.reclaim_passes,(unsigned long long)r.reclaim_deleted);
    if(asked>1)log("portable.gfx.buffer_flags %s pass=%u:%s",why,pass,line);
}
/* Heartbeat every 600 presents (about 10 s): process memory and the resource figures an external watchdog compares over
   time (scripts/recomp/portable_watchdog.ps1 reads the newest line). Read only. */
void portable_heartbeat_log(u64 presents,u32 pass){
    fgo_resource_stats r={};if(!host.resources(&r))return;
    fgo_witness_memory memory={};
    if(!host.memory(&memory))return;
    log("portable.heartbeat present=%llu pass=%u private=%.0f ws=%.0f live=%u retiring=%u slots=%u storage=%.1f created=%llu reclaimed=%llu "
          "in_present=%.3f reclaim=%.3f",(unsigned long long)presents,pass,memory.private_bytes,memory.working_set,
          r.live,r.retiring,r.slots,r.live_buffer_bytes/1048576.0,(unsigned long long)r.created,(unsigned long long)r.reclaimed,
          r.stream_present_seconds,r.reclaim_seconds);
    uint64_t probes[2];host.probes(probes);
    log("portable.snapshot_probe system probes: stack/image %llu, other memory %llu (main thread, cumulative)",
          (unsigned long long)probes[0],(unsigned long long)probes[1]);
    /* Player record 0x1c92b10 (read only): Master EXP +0x80 (as 0xb80cf0 stores the login answer's mstr_exp), QP +0x3cc,
       FP +0x3bc, mana prism +0x3ac (as 0xb7ee10 stores a sync response), the equipped title +0x1b5f8. Logged when changed. */
    {const u64 pr=host.image+0x1c92b10;
     const u32 v[6]={M32(pr+0x80),M32(pr+0x84),M32(pr+0x3cc),M32(pr+0x3bc),M32(pr+0x3ac),M32(pr+0x1b5f8)};
     if(memcmp(v,last,sizeof v)){memcpy(last,v,sizeof v);
        log("portable.player_record present=%llu pass=%u: master exp %u (login value %u), qp %u, fp %u, mana prism %u, title word %u",
              (unsigned long long)presents,pass,v[0],v[1],v[2],v[3],v[4],v[5]);}}
    /* FGO_GPU_TIMING=1 (GL executor): averages over the presents GPU-timed since the previous heartbeat. */
    fgo_witness_gpu g={};host.gpu(&g);const uint64_t gf=g.frames,gs=g.skipped,go=g.over;const double gl=g.latency,gm=g.latency_max,gi=g.interval;
    if(gf>gf0){const double n=(double)(gf-gf0);
        log("portable.gpu_timing present=%llu: %llu frame(s) timed, submit-to-GPU latency mean %.2f ms (over 16.7 ms: %llu, max so far %.2f), GPU frame-end interval mean %.2f ms, skipped %llu",
              (unsigned long long)presents,(unsigned long long)(gf-gf0),(gl-gl0)/n,(unsigned long long)(go-go0),gm,(gi-gi0)/n,(unsigned long long)gs);}
    gf0=gf;go0=go;gl0=gl;gi0=gi;
}
/* Battle tutorial progress function (control block RCX, player uid RDX, frame time XMM2), read only.
   Control block: +0 phase (0 enter, 1 wait for the message, 2 start banner, 3 lesson running, 4 result), +1 lesson step,
   +5 "cleared" as decided by the game's own completion test, +8 seconds left, +0x18 lessons finished.
   The player object is found as the game finds it (the uid map of the Rob manager); its +0x2cf8 is the distance to the current
   target, the value the movement lesson tests. Input slot 0 is read here, after the game has merged this pass's input. */
u64 portable_rob_lookup(u64 uid){
    const u64 manager=M64(host.image+0x1f0a998);
    if(!manager||(i64)uid<0)return 0;
    const u64 head=M64(manager+0x90);if(!head)return 0;
    u64 node=M64(head+8),found=head;
    for(unsigned depth=0;depth<64&&node&&!M8(node+0x19);++depth){
        if((i64)(u64)M64(node+0x20)<(i64)uid)node=M64(node+0x10);else{found=node;node=M64(node);}
    }
    return found!=head&&(i64)uid>=(i64)(u64)M64(found+0x20)?(u64)M64(found+0x28):0;
}
void portable_tutorial_observe(u64 ctrl,u64 uid,float dt,u32 pass){
    const u32 phase=M8(ctrl),step=M8(ctrl+1);const u32 raw_left=M32(ctrl+8);float left;memcpy(&left,&raw_left,4);
    t.control=ctrl;t.player=uid;t.seen_pass=pass;t.frame_time=dt;t.seconds_left=left;
    const u64 rob=portable_rob_lookup(t.player);
    if(rob){const u32 raw=M32(rob+0x2cf8);memcpy(&t.distance,&raw,4);}else t.distance=-1.0f;
    const u64 slot=M64(host.image+0x1c11b30);
    if(slot){
        const int32_t x=(int32_t)M32(slot+0xf8),y=(int32_t)M32(slot+0xfc);const u32 held=(u32)M64(slot+0x30)&0x7ff;
        if((x!=t.lever_x||y!=t.lever_y||held!=slot_held)&&slot_log_lines<400){++slot_log_lines;
            log("portable.game_input.slot original input slot 0 now holds lever=(%d,%d) held=0x%x distance=%.3f pass=%u",x,y,held,(double)t.distance,pass);}
        t.lever_x=x;t.lever_y=y;slot_held=held;
    }
    if(!t.observed){
        /* Once, in the battle: how long a 1 ms sleep really lasts for this process (the image asked for 1 ms resolution). */
        log("portable.timer Sleep(1) lasts %.2f ms on average in the battle (16 sleeps)",host.sleep_ms());
        t.observed=1;
        log("portable.tutorial observed: control=%llx player uid=%llx object=%llx frame time=%.5f s",(unsigned long long)ctrl,(unsigned long long)t.player,(unsigned long long)rob,(double)dt);}
    if(phase!=t.phase||step!=t.step){
        /* The game's own verdict for the lesson that just ended: phase 3 -> 4 with its cleared flag. */
        if(t.phase==3&&phase==4){if(M8(ctrl+5))++t.cleared;else ++t.timed_out;}
        if(tutorial_log_lines<200){++tutorial_log_lines;
            log("portable.tutorial phase %u->%u step %u->%u type=%u seconds_left=%.2f cleared_flag=%u lessons_finished=%u distance=%.3f frame_time=%.5f pass=%u",
                  t.phase,phase,t.step,step,step<14?(u32)M32(host.image+0x14ef7a0+(u64)step*0x18):~0u,(double)left,(u32)M8(ctrl+5),(u32)M8(ctrl+0x18),
                  (double)t.distance,(double)dt,pass);}
        t.phase=phase;t.step=step;
    }
    if(step>t.highest_step&&step<14)t.highest_step=step;
}
/* Evidence for the resource address contract, taken at the image's own consumers. */
struct StreamUniformBinding {u32 buffer=0;u64 offset=0,bytes=0;bool set=false;};
StreamUniformBinding stream_uniform_object[16],stream_uniform_address[16];
bool stream_note_address_range(const fgo_stream_args &a,u64 ret){
    u32 kind=(u32)a.i[0],index=(u32)a.i[1];u64 address=a.i[2],bytes=a.i[3];
    int k=kind==0x8f20?0:kind==0x8f29?1:kind==0x936f?2:-1;
    if(k<0)return false;
    if(!address){++n.ranges_cleared;if(k==2&&index<16)stream_uniform_address[index]={};return true;}
    ++n.ranges_bound;
    fgo_buffer_view view={};fgo_status status=host.resolve(address,bytes,&view);
    if(status){if(!n.unresolved[k]++)log("RESOURCE ADDRESS RANGE not resolvable: ret=%llx kind=%x index=%u bytes=%llu status=%u",rva(ret),kind,index,(unsigned long long)bytes,status);return true;}
    ++n.resolved[k];if(bytes>n.most_bytes[k])n.most_bytes[k]=bytes;
    if(k==2&&index<16)stream_uniform_address[index]={view.resource,view.offset,view.length,true};
    return true;
}
/* At a draw both forms of every uniform point are what the image left current; the
   order in which it issued them does not matter. */
void stream_compare_uniform_forms(u64 ret){
    
    for(unsigned index=0;index<16;++index){auto &o=stream_uniform_object[index],&a=stream_uniform_address[index];
        if(!o.set&&!a.set)continue;
        if(o.set!=a.set){++n.pairs_unpaired;continue;}
        if(o.buffer==a.buffer&&o.offset==a.offset&&o.bytes==a.bytes)++n.pairs_equal;
        else if(!n.pairs_different++)log("UNIFORM RANGE forms differ at a draw: index=%u object form buffer=%u offset=%llu bytes=%llu, address form buffer=%u offset=%llu bytes=%llu (draw ret=%llx)",index,o.buffer,(unsigned long long)o.offset,(unsigned long long)o.bytes,a.buffer,(unsigned long long)a.offset,(unsigned long long)a.bytes,rva(ret));}
}
};
static const u32 witness_jumps[]={0xc0663c,0xc06688,0xc06720,0xc066c6,0xc066da,0xc066ec,0xc066d2,0xc06706,0xc066e6};
extern "C" {
fgo_witness *fgo_witness_create(const fgo_witness_host *h){return h?new fgo_witness(*h):nullptr;}
void fgo_witness_destroy(fgo_witness *w){delete w;}
uint64_t fgo_witness_object(fgo_witness *w,uint64_t uid){return w?w->portable_rob_lookup(uid):0;}
void fgo_witness_lesson(fgo_witness *w,uint64_t control,uint64_t uid,float dt,uint32_t pass){if(w)w->portable_tutorial_observe(control,uid,dt,pass);}
void fgo_witness_tutorial_get(const fgo_witness *w,fgo_witness_tutorial *out){if(w)*out=w->t;}
void fgo_witness_resources(fgo_witness *w,const char *why,uint32_t pass){if(w)w->portable_gfx_resources_log(why,pass);}
void fgo_witness_heartbeat(fgo_witness *w,uint64_t presents,uint32_t pass){if(w)w->portable_heartbeat_log(presents,pass);}
uint32_t fgo_witness_address(fgo_witness *w,const fgo_stream_args *a,uint64_t ret){return !w||w->stream_note_address_range(*a,ret);}
void fgo_witness_uniform(fgo_witness *w,uint32_t index,uint32_t set,uint32_t buffer,uint64_t offset,uint64_t bytes){
    if(!w||index>=16)return;
    if(set)w->stream_uniform_object[index]={buffer,offset,bytes,true};else w->stream_uniform_object[index]={};
}
void fgo_witness_draw(fgo_witness *w,uint64_t ret){if(w)w->stream_compare_uniform_forms(ret);}
uint32_t fgo_witness_uniforms(const fgo_witness *w,char *out,uint32_t room){
    std::string s="[";if(w)for(unsigned i=0;i<16;++i){const auto &o=w->stream_uniform_object[i],&a=w->stream_uniform_address[i];if(!o.set&&!a.set)continue;char one[400];
        snprintf(one,sizeof one,"%s{\"index\":%u,\"objectForm\":{\"observed\":%s,\"buffer\":%u,\"offset\":%llu,\"bytes\":%llu},\"addressForm\":{\"observed\":%s,\"buffer\":%u,\"offset\":%llu,\"bytes\":%llu}}",
            s.size()>1?",":"",i,o.set?"true":"false",o.buffer,(unsigned long long)o.offset,(unsigned long long)o.bytes,a.set?"true":"false",a.buffer,(unsigned long long)a.offset,(unsigned long long)a.bytes);s+=one;}
    s+="]";snprintf(out,room,"%s",s.c_str());return (uint32_t)s.size();
}
void fgo_witness_ranges_get(const fgo_witness *w,fgo_witness_ranges *out){if(w)*out=w->n;}
void fgo_witness_jump(fgo_witness *w,uint64_t target,uint32_t pass){
    if(w)for(unsigned i=0;i<9;++i)if(target==w->host.image+witness_jumps[i]){
        if(!w->repaired[i]++)w->log("portable.relift.c06510 original table target=%x pass=%u",witness_jumps[i],pass);
        return;
    }
}
uint32_t fgo_witness_jumps_write(const fgo_witness *w,const char *path){
    FILE *f=w?fopen(path,"wb"):nullptr;if(!f)return 0;const auto &repaired=w->repaired;const u32 *targets=witness_jumps;
    fprintf(f,"{\"functionRva\":\"c06510\",\"tableSiteRva\":\"c0663a\",\"targets\":[");
    for(unsigned i=0;i<9;++i)fprintf(f,"%s{\"rva\":\"%x\",\"executions\":%llu}",i?",":"",targets[i],repaired[i]);
    fprintf(f,"],\"metadataOnly\":true,\"guestStateModifiedByObserver\":false}\n");
    return !fclose(f);
}
uint32_t fgo_witness_nonlocal_write(const char *path,const fgo_witness_nonlocal *n){
    FILE *f=fopen(path,"wb");if(!f)return 0;
    fprintf(f,"{\"threadsWithContexts\":%u,\"captures\":%llu,\"recaptures\":%llu,\"jumps\":%llu,\"jumpsUnwinding\":%llu,\"framesAbandoned\":%llu,\"cleanups\":%llu,\"statesUnwound\":%llu,\"cookieChecks\":%llu,\"contextsPruned\":%llu,\"maxLiveContexts\":%u,\"maxFramesWalked\":%u,\"rejected\":{",
        n->threads,(unsigned long long)n->captures,(unsigned long long)n->recaptures,(unsigned long long)n->jumps,(unsigned long long)n->jumps_unwinding,(unsigned long long)n->frames_abandoned,
        (unsigned long long)n->cleanups,(unsigned long long)n->states_unwound,(unsigned long long)n->cookie_checks,(unsigned long long)n->pruned,n->max_live,n->max_frames);
    for(int i=1;i<(int)n->statuses;++i)fprintf(f,"%s\"%d\":%llu",i>1?",":"",i,(unsigned long long)n->rejected[i]);
    fprintf(f,"},\"hostJumpIntoGuestFrames\":false,\"metadataOnly\":true}\n");
    return !fclose(f);
}
uint32_t fgo_witness_input_write(const fgo_witness *w,const char *path,const fgo_witness_input *i){
    FILE *f=w?fopen(path,"wb"):nullptr;if(!f)return 0;const auto &t=w->t;const fgo_gamepad_info &pad=i->pad;
    /* The device name comes from the device: keep the receipt valid JSON whatever it contains. */
    char receipt_device[sizeof pad.device];size_t device_length=0;
    for(const char *c=pad.device;*c&&device_length+1<sizeof receipt_device;++c)receipt_device[device_length++]=(*c=='"'||*c=='\\'||(unsigned char)*c<32)?'?':*c;
    receipt_device[device_length]=0;
    fprintf(f,"{\"seam\":\"original input record of player slot 0 (three button sets, lever words 14/15)\",\"guestStateWrites\":false,"
              "\"battleFixture\":%s,\"playSession\":%s,\"customBindings\":%s,\"frames\":%llu,\"keyEvents\":%llu,\"focusLosses\":%llu,"
              "\"leverFrames\":%llu,\"buttonFrames\":%llu,\"keyboardFrames\":%llu,\"gamepadFrames\":%llu,"
              "\"pressEdges\":{\"attack\":%llu,\"dash\":%llu,\"target\":%llu,\"noblePhantasm\":%llu,\"camera\":%llu},"
              "\"gamepad\":{\"backend\":\"%s\",\"device\":\"%s\",\"type\":\"%s\",\"vendor\":%u,\"product\":%u,\"devicesPresent\":%u,\"deviceSwitches\":%llu,\"polls\":%llu,\"connects\":%llu,\"disconnects\":%llu,\"connectedAtEnd\":%s},"
              "\"tutorial\":{\"observed\":%s,\"highestStep\":%u,\"lessonsClearedByGame\":%u,\"lessonsTimedOut\":%u}}\n",
            i->battle_fixture?"true":"false",i->play?"true":"false",i->custom_bindings?"true":"false",
            (unsigned long long)i->frames,(unsigned long long)i->key_events,(unsigned long long)i->focus_losses,
            (unsigned long long)i->lever_frames,(unsigned long long)i->button_frames,(unsigned long long)i->keyboard_frames,(unsigned long long)i->pad_frames,
            (unsigned long long)i->attack,(unsigned long long)i->dash,(unsigned long long)i->target,
            (unsigned long long)i->noble_phantasm,(unsigned long long)i->camera,
            i->gamepad?pad.backend:"none",receipt_device,pad.type,pad.vendor,pad.product,pad.devices,(unsigned long long)pad.switches,(unsigned long long)pad.polls,(unsigned long long)pad.connects,(unsigned long long)pad.disconnects,pad.connected?"true":"false",
            t.observed?"true":"false",t.highest_step,t.cleared,t.timed_out);
    return !fclose(f);
}
}

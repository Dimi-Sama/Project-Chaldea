/* guest_timing.h in C++: the reference of tests/timing_compare.cpp, and the program's own without cargo. */
#include "guest_timing.h"
#include "../camera_sample.h"
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
enum { TIMING_BUFFER_ROWS=2048,TIMING_MAX_ROWS=131072,TIMING_TUPLES=128,TIMING_POSES=4096,TIMING_PALETTES=64,TIMING_BONES=192,TIMING_PRESENT_OK=6,TIMING_PRESENT_FAILED };
struct TimingRecord {
    uint64_t sequence=0,qpc=0,controls=0,renders=0,displays=0,post_displays=0,tick_samples=0,engine_ticks=0;
    uint64_t present_attempts=0,present_successes=0,present_failures=0,tutorial_control=0;
    uint32_t event=0,present_status=0,ticks_refreshed=0,mode_observed=0,mode_main=0,mode_sub=0,tutorial_observed=0,tutorial_phase=0,tutorial_step=0;
    int32_t last_engine_ticks=0;float tutorial_dt=0,tutorial_seconds_left=0;
};
struct TimingTuple {
    uint32_t site=0,vtable=0,target=0;
    uint64_t calls=0,first_control=0,last_control=0,first_render=0,last_render=0,first_present=0,last_present=0;
    uint32_t first_mode=0,last_mode=0,first_sub_mode=0,last_sub_mode=0;
};
struct TimingPose {
    uint64_t sequence=0,qpc=0,controls=0,renders=0,present_before=0,calls=0,bones=0,full_hash=0,linear_hash=0,rejected=0,capped=0;
    uint32_t mode_main=0,mode_sub=0;
};
struct fgo_timing {
    fgo_timing_host host;std::string directory,text;
    bool enabled=false,start_at_tutorial=false,finished=false,io_failed=false,control_pending=false,accumulator_entered=false;
    TimingRecord v;                           /* the counts so far, as the next row has them */
    uint64_t negative=0,accumulator_entries=0,fresh=0,stale=0,events=0,rows_written=0,rows_dropped=0,rows_filtered=0;
    std::atomic<uint64_t> foreign{0},pose_foreign{0};
    std::vector<TimingRecord> buffer;FILE *file=nullptr;
    struct{bool enabled=false;uint64_t display_visits=0,post_visits=0,considered=0,rejected=0,overflow=0;std::vector<TimingTuple> tuples;} tasks;
    struct{bool enabled=false,finished=false,io_failed=false,active=false;uint64_t considered=0,rejected=0,capped=0,sampled=0,rows=0;TimingPose current;std::vector<TimingPose> ring;} poses;
};
typedef unsigned long long TimingU;
static double timing_ms(const fgo_timing &p,uint64_t at){return (double)(int64_t)(at-p.host.origin)*1000.0/(double)p.host.hz;}
static const char *timing_name(uint32_t event){
    static const char *const names[]={"control","engine-ticks","render","task-display","task-post-display","present-ok","present-failed"};return names[event-1];
}
static void timing_flush(fgo_timing &p,bool final){
    if(!p.enabled||p.finished)return;
    if(!p.buffer.empty()&&!p.io_failed){
        if(!p.file){p.file=fopen((p.directory+"/timing-phases.tsv").c_str(),"wb");
            if(!p.file)p.io_failed=true;
            else if(fprintf(p.file,"event\tphase\tt_ms\tcontrols\trenders\ttask_displays\ttask_post_displays\ttick_samples\tengine_ticks_sum\tlast_engine_ticks\tticks_refreshed\tpresent_attempts\tpresent_api_successes\tpresent_failures\tpresent_status\tmode_observed\tmode_main\tmode_sub\ttutorial_observed\ttutorial_control\ttutorial_phase\ttutorial_step\ttutorial_dt_s\ttutorial_seconds_left\n")<0)p.io_failed=true;}
        size_t written=0;
        for(;written<p.buffer.size()&&!p.io_failed;++written){const auto &r=p.buffer[written];
            if(fprintf(p.file,"%llu\t%s\t%.6f\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%d\t%u\t%llu\t%llu\t%llu\t%u\t%u\t%u\t%u\t%u\t%llu\t%u\t%u\t%.9g\t%.9g\n",
                (TimingU)r.sequence,timing_name(r.event),timing_ms(p,r.qpc),(TimingU)r.controls,(TimingU)r.renders,(TimingU)r.displays,(TimingU)r.post_displays,
                (TimingU)r.tick_samples,(TimingU)r.engine_ticks,r.last_engine_ticks,r.ticks_refreshed,(TimingU)r.present_attempts,(TimingU)r.present_successes,
                (TimingU)r.present_failures,r.present_status,r.mode_observed,r.mode_main,r.mode_sub,r.tutorial_observed,(TimingU)r.tutorial_control,r.tutorial_phase,
                r.tutorial_step,(double)r.tutorial_dt,(double)r.tutorial_seconds_left)<0){p.io_failed=true;break;}
            ++p.rows_written;}
        p.rows_dropped+=p.buffer.size()-written;
        if(p.file&&fflush(p.file))p.io_failed=true;
    }else p.rows_dropped+=p.buffer.size();
    p.buffer.clear();
    if(final){if(p.file&&fclose(p.file))p.io_failed=true;p.file=nullptr;p.finished=true;}
}
static bool timing_owner(fgo_timing &p,const fgo_timing_moment *m){if(m->owner)return true;p.foreign.fetch_add(1,std::memory_order_relaxed);return false;}
static void timing_record(fgo_timing &p,uint32_t event,const fgo_timing_moment *m){
    ++p.events;
    if(p.start_at_tutorial&&!p.v.tutorial_observed){++p.rows_filtered;return;}
    if(p.io_failed||p.rows_written+p.buffer.size()>=TIMING_MAX_ROWS){++p.rows_dropped;return;}
    if(p.buffer.size()==TIMING_BUFFER_ROWS)timing_flush(p,false);
    if(p.io_failed){++p.rows_dropped;return;}
    TimingRecord r=p.v;r.sequence=p.events;r.event=event;r.qpc=p.host.now();r.mode_observed=m->mode_observed;r.mode_main=m->mode_main;r.mode_sub=m->mode_sub;
    p.buffer.push_back(r);
}
fgo_timing *fgo_timing_create(const fgo_timing_host *host){
    auto p=new fgo_timing;p->host=*host;p->directory=host->directory;const uint32_t f=host->flags;
    p->enabled=f&FGO_TIMING_ON;p->start_at_tutorial=p->enabled&&f&FGO_TIMING_FROM_TUTORIAL;p->tasks.enabled=p->enabled&&f&FGO_TIMING_WITH_TASKS;p->poses.enabled=p->enabled&&f&FGO_TIMING_WITH_POSES;
    return p;
}
void fgo_timing_destroy(fgo_timing *p){if(p&&p->file)fclose(p->file);delete p;}
void fgo_timing_phase(fgo_timing *it,uint32_t part,int32_t value,const fgo_timing_moment *m){
    auto &p=*it;auto &v=p.v;if(!p.enabled||p.finished||!timing_owner(p,m))return;
    switch(part){
        case FGO_TIMING_ACCUMULATOR:if(p.control_pending&&value){p.accumulator_entered=true;++p.accumulator_entries;}return;
        case FGO_TIMING_CONTROL:++v.controls;p.control_pending=true;p.accumulator_entered=false;v.ticks_refreshed=0;break;
        case FGO_TIMING_TICKS:if(!p.control_pending)return;p.control_pending=false;++v.tick_samples;v.last_engine_ticks=value;v.ticks_refreshed=p.accumulator_entered;
            /* The paused path omits the accumulator and leaves the number of the pass before. */
            if(v.ticks_refreshed){++p.fresh;if(value>=0)v.engine_ticks+=(uint32_t)value;else ++p.negative;}else ++p.stale;break;
        case FGO_TIMING_RENDER:++v.renders;break;case FGO_TIMING_DISPLAY:++v.displays;break;case FGO_TIMING_POST_DISPLAY:++v.post_displays;break;default:return;}
    timing_record(p,part,m);
}
void fgo_timing_present(fgo_timing *it,uint32_t status,const fgo_timing_moment *m){
    auto &p=*it;auto &v=p.v;if(!p.enabled||p.finished||!timing_owner(p,m))return;
    ++v.present_attempts;v.present_status=status;if(status)++v.present_failures;else ++v.present_successes;
    timing_record(p,status?TIMING_PRESENT_FAILED:TIMING_PRESENT_OK,m);
}
void fgo_timing_tutorial(fgo_timing *it,uint32_t phase,uint32_t step,float dt,float left,const fgo_timing_moment *m){
    auto &p=*it;auto &v=p.v;if(!p.enabled||p.finished||!m->owner)return;
    v.tutorial_observed=1;v.tutorial_control=v.controls;v.tutorial_phase=phase;v.tutorial_step=step;v.tutorial_dt=dt;v.tutorial_seconds_left=left;
}
void fgo_timing_task_visit(fgo_timing *p,uint32_t post,const fgo_timing_moment *m){if(p->tasks.enabled&&!p->finished&&m->owner)++(post?p->tasks.post_visits:p->tasks.display_visits);}
void fgo_timing_task_call(fgo_timing *it,const fgo_timing_call *c,const fgo_timing_moment *m){
    auto &p=*it;auto &v=p.tasks;if(!v.enabled||p.finished||!m->owner)return;
    ++v.considered;
    const uint32_t slot=c->site==0x2846e9?0x20:0x28,ret=c->site==0x2846e9?0x28455c:0x2849e8;const auto &h=p.host;
    const uint64_t end=c->stack+h.stack_bytes,table=c->table-h.image,target=c->target-h.image;uint64_t caller=0;
    if(end<c->stack||c->sp<c->stack||c->sp>end||end-c->sp<8||table>=h.image_bytes||target>=h.image_bytes||h.image_bytes-table<slot+8||
       !h.read(c->sp,&caller,8)||caller!=h.image+ret){++v.rejected;return;}
    TimingTuple *tuple=nullptr;
    for(auto &t:v.tuples)if(t.site==c->site&&t.vtable==table&&t.target==target){tuple=&t;break;}
    if(!tuple){
        if(v.tuples.size()==TIMING_TUPLES){++v.overflow;return;}
        /* The image does not change: its table is looked at once, and the object behind it never. */
        uint64_t actual=0;if(!h.read_only(c->table+slot,8)||!h.read(c->table+slot,&actual,8)||actual!=c->target){++v.rejected;return;}
        v.tuples.push_back({});tuple=&v.tuples.back();tuple->site=c->site;tuple->vtable=(uint32_t)table;tuple->target=(uint32_t)target;
        tuple->first_control=p.v.controls;tuple->first_render=p.v.renders;tuple->first_present=p.v.present_attempts;tuple->first_mode=m->mode_main;tuple->first_sub_mode=m->mode_sub;
    }
    ++tuple->calls;tuple->last_control=p.v.controls;tuple->last_render=p.v.renders;tuple->last_present=p.v.present_attempts;tuple->last_mode=m->mode_main;tuple->last_sub_mode=m->mode_sub;
}
static uint64_t timing_hash(uint64_t hash,uint64_t value){for(unsigned i=0;i<8;++i){hash^=(uint8_t)(value>>(8*i));hash*=UINT64_C(1099511628211);}return hash;}
static void timing_pose_store(fgo_timing &p){
    auto &v=p.poses;if(!v.active)return;
    v.current.sequence=++v.rows;if(v.ring.size()<TIMING_POSES)v.ring.push_back(v.current);else v.ring[(v.rows-1)%TIMING_POSES]=v.current;v.active=false;
}
void fgo_timing_pose_frame(fgo_timing *it,const fgo_timing_moment *m){
    auto &p=*it;auto &v=p.poses;if(!v.enabled||v.finished||!m->owner)return;
    timing_pose_store(p);v.current={};v.active=true;v.current.qpc=p.host.now();
    v.current.controls=p.v.controls;v.current.renders=p.v.renders;v.current.present_before=p.v.present_attempts;v.current.mode_main=m->mode_main;v.current.mode_sub=m->mode_sub;
    v.current.full_hash=v.current.linear_hash=UINT64_C(14695981039346656037);
}
void fgo_timing_pose_upload(fgo_timing *it,uint64_t sp,uint64_t base,const fgo_timing_moment *m){
    auto &p=*it;auto &v=p.poses;const auto &h=p.host;if(!v.enabled||v.finished)return;
    if(!m->owner){p.pose_foreign.fetch_add(1,std::memory_order_relaxed);return;}
    ++v.considered;
    const uint64_t end=base+h.stack_bytes;uint64_t caller=0,palette=0;uint32_t bones=0;
    if(!v.active||end<base||sp<base||sp>end||end-sp<0xc8||!h.read(sp,&caller,8)||caller!=h.image+0xbf9fab||!h.read(sp+0x38,&palette,8)||palette!=sp+0xc8||
       !h.read(sp+0x40,&bones,4)||!bones||bones>TIMING_BONES||bones*0x30>end-palette){++v.rejected;if(v.active)++v.current.rejected;return;}
    if(v.current.calls==TIMING_PALETTES){++v.capped;++v.current.capped;return;}
    uint8_t bytes[TIMING_BONES*0x30],linear[TIMING_BONES*9*4];
    for(unsigned at=0;at<bones*0x30;at+=16)if(!h.read(palette+at,bytes+at,16)){++v.rejected;++v.current.rejected;return;}
    for(unsigned bone=0;bone<bones;++bone)for(unsigned row=0;row<3;++row)memcpy(linear+bone*36+row*12,bytes+bone*48+row*16,12);
    uint64_t full=0,turn=0;
    if(!fgo_camera_metadata::floats_hash(bytes,bones*12,&full)||!fgo_camera_metadata::floats_hash(linear,bones*9,&turn)){++v.rejected;++v.current.rejected;return;}
    ++v.sampled;++v.current.calls;v.current.bones+=bones;
    v.current.full_hash=timing_hash(timing_hash(v.current.full_hash,bones),full);v.current.linear_hash=timing_hash(timing_hash(v.current.linear_hash,bones),turn);
}
void fgo_timing_counts(fgo_timing *p,uint64_t out[3]){out[0]=p->v.controls;out[1]=p->v.renders;out[2]=p->v.present_attempts;}
void fgo_timing_finish(fgo_timing *it,uint32_t owner){
    auto &p=*it;timing_flush(p,true);auto &v=p.poses;if(!owner||!v.enabled||v.finished)return;
    timing_pose_store(p);v.finished=true;
    if(v.rows){FILE *f=fopen((p.directory+"/timing-pose.tsv").c_str(),"wb");
        if(!f)v.io_failed=true;
        else{
            fprintf(f,"sample\tt_ms\tcontrols\trenders\tpresent_before\tpalettes\tbones\tpalette_hash\tlinear_hash\trejected\tcapped\tmode_main\tmode_sub\n");
            for(uint64_t i=v.rows>TIMING_POSES?v.rows-TIMING_POSES:0;i<v.rows;++i){const auto &r=v.ring[i%TIMING_POSES];
                fprintf(f,"%llu\t%.6f\t%llu\t%llu\t%llu\t%llu\t%llu\t%016llx\t%016llx\t%llu\t%llu\t%u\t%u\n",(TimingU)r.sequence,timing_ms(p,r.qpc),(TimingU)r.controls,(TimingU)r.renders,
                    (TimingU)r.present_before,(TimingU)r.calls,(TimingU)r.bones,(TimingU)r.full_hash,(TimingU)r.linear_hash,(TimingU)r.rejected,(TimingU)r.capped,r.mode_main,r.mode_sub);}
            if(ferror(f))v.io_failed=true;if(fclose(f))v.io_failed=true;
        }}
    v.ring.clear();
}
static void timing_add(std::string &to,const char *format,...){char t[4096];va_list l;va_start(l,format);vsnprintf(t,sizeof t,format,l);va_end(l);to+=t;}
const char *fgo_timing_report(fgo_timing *it,uint32_t part,uint32_t owner){
    auto &p=*it;auto &out=p.text;out.clear();const auto yes=[](bool b){return b?"true":"false";};
    if(!part){
        timing_add(out,"{\"schema\":\"fgoac.timing/1\",\"enabled\":%s,\"ownerThreadOnly\":true,\"guestStateWrites\":false,\"cadenceChanged\":false,"
            "\"phaseCountsAreEntries\":true,\"controlEntries\":%llu,\"renderEntries\":%llu,\"taskDisplayEntries\":%llu,\"taskPostDisplayEntries\":%llu,"
            "\"engineTickSamples\":%llu,\"engineTickSum\":%llu,\"negativeEngineTickSamples\":%llu,\"controlsWithoutTickSample\":%llu,"
            "\"accumulatorEntries\":%llu,\"freshEngineTickSamples\":%llu,\"staleEngineTickSamplesExcluded\":%llu,",
            yes(p.enabled),(TimingU)p.v.controls,(TimingU)p.v.renders,(TimingU)p.v.displays,(TimingU)p.v.post_displays,(TimingU)p.v.tick_samples,(TimingU)p.v.engine_ticks,
            (TimingU)p.negative,(TimingU)(p.v.controls-p.v.tick_samples),(TimingU)p.accumulator_entries,(TimingU)p.fresh,(TimingU)p.stale);
        timing_add(out,"\"engineTickSource\":\"global 0x1c15420 at first 0x27a140 after each control; sum only when original 0x27dcb0(0x1c1541c) ran this control; requested ticks, not completed simulation/world time\","
            "\"presentAttempts\":%llu,\"presentApiSuccesses\":%llu,\"presentFailures\":%llu,\"presentCompletionMeaning\":\"fgo_stream_present returned FGO_OK; GPU completion and display scanout unmeasured\","
            "\"worldTimeSeconds\":null,\"worldTimeKnown\":false,\"frameContentUniquenessKnown\":false,\"gpuCompletionKnown\":false,"
            "\"modeSource\":\"cached existing 0x27e3b0 observer\",\"tutorialSource\":\"cached existing 0xde7380 callback dt and seconds-left; not a world-time clock\",",
            (TimingU)p.v.present_attempts,(TimingU)p.v.present_successes,(TimingU)p.v.present_failures);
        timing_add(out,"\"nonOwnerEventsIgnored\":%llu,\"phaseLog\":\"timing-phases.tsv\",\"bufferRows\":%u,\"maxRows\":%u,\"events\":%llu,\"rowsWritten\":%llu,\"rowsDropped\":%llu,"
            "\"ioFailed\":%s,\"flushPolicy\":\"2048 buffered rows or final report; counters continue after 131072-row cap; optional log errors do not change guest result\","
            "\"startLogAtFirstTutorialCallback\":%s,\"eventsFilteredBeforeTutorial\":%llu}",
            (TimingU)p.foreign.load(),TIMING_BUFFER_ROWS,TIMING_MAX_ROWS,(TimingU)p.events,(TimingU)p.rows_written,(TimingU)p.rows_dropped,
            yes(p.io_failed),yes(p.start_at_tutorial),(TimingU)p.rows_filtered);
    }else if(part==1){
        const auto &v=p.tasks;if(!owner)return "{\"schema\":\"fgoac.task-timing/1\",\"enabled\":false,\"unavailableReason\":\"non-owner report\"}";
        timing_add(out,"{\"schema\":\"fgoac.task-timing/1\",\"enabled\":%s,\"guestStateWrites\":false,\"cadenceChanged\":false,\"receiverDereferences\":false,"
            "\"countsArePreDispatchAttempts\":true,\"displayDispatcherVisits\":%llu,\"postDisplayDispatcherVisits\":%llu,\"callsConsidered\":%llu,\"rejected\":%llu,\"overflow\":%llu,\"tupleBound\":%u,\"tuples\":[",
            yes(v.enabled),(TimingU)v.display_visits,(TimingU)v.post_visits,(TimingU)v.considered,(TimingU)v.rejected,(TimingU)v.overflow,TIMING_TUPLES);
        for(size_t i=0;i<v.tuples.size();++i){const auto &t=v.tuples[i];
            timing_add(out,"%s{\"siteRva\":\"%x\",\"slot\":%u,\"vtableRva\":\"%x\",\"targetRva\":\"%x\",\"calls\":%llu,\"firstControl\":%llu,\"lastControl\":%llu,\"firstRender\":%llu,\"lastRender\":%llu,\"firstPresent\":%llu,\"lastPresent\":%llu,\"firstMode\":%u,\"lastMode\":%u,\"firstSubMode\":%u,\"lastSubMode\":%u}",
                i?",":"",t.site,t.site==0x2846e9?0x20:0x28,t.vtable,t.target,(TimingU)t.calls,(TimingU)t.first_control,(TimingU)t.last_control,(TimingU)t.first_render,(TimingU)t.last_render,
                (TimingU)t.first_present,(TimingU)t.last_present,t.first_mode,t.last_mode,t.first_sub_mode,t.last_sub_mode);}
        out+="]}";
    }else{
        const auto &v=p.poses;if(!owner)return "{\"enabled\":false,\"unavailableReason\":\"non-owner report\"}";
        timing_add(out,"{\"schema\":\"fgoac.pose-timing/1\",\"enabled\":%s,\"guestStateWrites\":false,\"cadenceChanged\":false,\"sampleRva\":\"bfa0a0\",\"callerRva\":\"bf9fab\","
            "\"source\":\"validated owner stack palette at RSP+c8, pointer arg RSP+38, count arg RSP+40; 12 finite floats per bone; linear hash omits translation words3/7/11\","
            "\"modelIdentityKnown\":false,\"traversalOrderStableKnown\":false,\"uniqueAnimationFramesPerSecond\":null,\"countsAreUploadAttempts\":true,",yes(v.enabled));
        timing_add(out,"\"boneBound\":%u,\"palettesPerRenderBound\":%u,\"ringRows\":%u,\"callsConsidered\":%llu,\"sampled\":%llu,\"rejected\":%llu,\"capped\":%llu,\"nonOwnerIgnored\":%llu,\"rows\":%llu,\"overwrittenRows\":%llu,\"ioFailed\":%s,\"log\":\"timing-pose.tsv\"}",
            TIMING_BONES,TIMING_PALETTES,TIMING_POSES,(TimingU)v.considered,(TimingU)v.sampled,(TimingU)v.rejected,(TimingU)v.capped,(TimingU)p.pose_foreign.load(),
            (TimingU)v.rows,(TimingU)(v.rows>TIMING_POSES?v.rows-TIMING_POSES:0),yes(v.io_failed));
    }
    return out.c_str();
}

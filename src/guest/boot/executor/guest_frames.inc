/* guest_frames.h in C++: without the Rust library, and what the Rust one is compared with (tests/frames_compare.cpp). */
#include <cstdio>
#include <string>
#include <vector>
#include "guest_frames.h"
#include "../../../runtime/drs/drs_controller.h"
extern "C" int64_t fgo_pace_ask(fgo_pace *p,int64_t now){
    if(p->hz<=0)return 0;
    ++p->presents;
    const int64_t period=(int64_t)((double)p->frequency/p->hz+0.5);
    if(!p->due||now-p->due>period){p->due=now+period;if(p->presents>1)++p->resync;return 0;}
    if(now>=p->due){p->due+=period;++p->late;return 0;}
    return p->due;
}
extern "C" void fgo_pace_waited(fgo_pace *p,int64_t before,int64_t after){
    p->wait_ticks+=(uint64_t)(after-before);++p->waited;p->due+=(int64_t)((double)p->frequency/p->hz+0.5);
}
struct FrameRecord{uint32_t pass,present_us;uint64_t begin,end;uint16_t scale_e4,gpu_busy_e2,gpu_span_e2;uint8_t drs_branch;uint32_t drs_reason;};
struct fgo_frames{std::string path;uint64_t frequency,origin,written;std::vector<FrameRecord> kept;FILE *file;bool failed;}; /* kept: the last written one and those after it */
extern "C" fgo_frames *fgo_frames_create(const char *directory,uint64_t frequency){return new fgo_frames{std::string(directory)+"/frame-times.tsv",frequency,0,0,{},nullptr,false};}
extern "C" void fgo_frames_add(fgo_frames *l,const fgo_frame *f){
    if(l->failed)return;
    if(l->kept.empty())l->origin=f->begin;
    auto e2=[](float ms){return (uint16_t)(ms<=0?0:ms>=655.0f?65535:ms*100.0f+0.5f);};
    l->kept.push_back({f->pass,(uint32_t)((f->presented-f->begin)*1000000/l->frequency),f->begin,f->end,(uint16_t)(f->scale*10000.0f+0.5f),e2(f->gpu_busy),e2(f->gpu_span),(uint8_t)f->drs_branch,f->drs_reason});
}
extern "C" uint32_t fgo_frames_flush(fgo_frames *l,uint32_t last){
    if(l->failed||l->kept.empty())return 0;
    if(!l->file){
        l->file=fopen(l->path.c_str(),"w");if(!l->file){l->failed=true;return 1;}
        fprintf(l->file,"present\tpass\tt_ms\twork_ms\tpresent_ms\tinterval_ms\tpasses\tscale_3d\tgpu_busy_ms\tgpu_span_ms\tdrs_reason\tgame_branch\n");
    }
    const double ms=1000.0/(double)l->frequency;
    for(size_t i=1;i<l->kept.size();++i){const FrameRecord &r=l->kept[i],&previous=l->kept[i-1];
        fprintf(l->file,"%llu\t%u\t%.3f\t%.3f\t%.3f\t%.3f\t%u\t%.4f\t%.2f\t%.2f\t%s\t%u\n",(unsigned long long)(l->written+i+1),r.pass,(double)(r.begin-l->origin)*ms,(double)(r.begin-previous.end)*ms,
                (double)r.present_us/1000.0,(double)(r.end-previous.end)*ms,r.pass-previous.pass,r.scale_e4/10000.0,r.gpu_busy_e2/100.0,r.gpu_span_e2/100.0,fgo_drs_reason_name(r.drs_reason),r.drs_branch);}
    l->written+=l->kept.size()-1;l->kept.erase(l->kept.begin(),l->kept.end()-1);
    uint32_t error=fflush(l->file)!=0;
    if(last){error|=fclose(l->file)!=0;l->file=nullptr;}
    if(error||last)l->failed=true;
    return error;
}
extern "C" void fgo_frames_destroy(fgo_frames *l){if(l&&l->file)fclose(l->file);delete l;}

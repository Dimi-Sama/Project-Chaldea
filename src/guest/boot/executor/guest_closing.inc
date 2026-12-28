/* The C++ version of guest_closing.h; without the Rust library (src/runtime-rs/src/guest/closing.rs), and in
   tests/closing_compare. Included in whole_boot.cpp. */
#include "guest_closing.h"
#include <stdio.h>
/* the 32 SoundCue slots (d2f0f0/d2f080) */
struct ClosingSlot {uint32_t stop,command,flag_f8;uint64_t thread[2];bool thread_readable;};
struct fgo_closing {
    fgo_closing_host host;uint32_t seen[32]={};
    bool root(uint64_t &at)const{return host.read(host.image+0x1f0ae70,&at,sizeof at)&&at&&at<=UINT64_MAX-0x3410;}
    bool read(uint64_t address,ClosingSlot &slot)const{
        uint64_t thread=0;slot={};
        if(!host.read(address,&slot.stop,4)||!host.read(address+4,&slot.command,4)||!host.read(address+8,&thread,8)||!host.read(address+0xf8,&slot.flag_f8,4))return false;
        slot.thread_readable=thread&&host.read(thread,slot.thread,sizeof slot.thread);return true;
    }
};
extern "C" {
fgo_closing *fgo_closing_create(const fgo_closing_host *host){return host?new fgo_closing{*host}:nullptr;}
void fgo_closing_destroy(fgo_closing *c){delete c;}
uint32_t fgo_closing_of_lock(const fgo_closing *c,uint64_t object,fgo_closing_cue *out){
    uint64_t root=0;ClosingSlot slot;if(!c||!c->root(root)||object<root+0x1320)return 0;
    const uint64_t offset=object-(root+0x1320);if(offset%0x108||offset/0x108>=32||!c->read(root+0x1310+offset,slot))return 0;
    *out={root+0x1310+offset,(uint32_t)(offset/0x108)};return 1;
}
uint32_t fgo_closing_of_thread(const fgo_closing *c,uint64_t handle,fgo_closing_cue *out){
    uint64_t root=0;ClosingSlot slot;if(!c||!c->root(root))return 0;
    for(uint32_t i=0;i<32;++i)if(c->read(root+0x1310+(uint64_t)i*0x108,slot)&&slot.thread_readable&&slot.thread[0]==handle){*out={root+0x1310+(uint64_t)i*0x108,i};return 1;}
    return 0;
}
void fgo_closing_tell(fgo_closing *c,const fgo_closing_cue *cue,uint32_t phase,int32_t result,uint64_t handle){
    if(!c||!cue||cue->index>=32||phase>FGO_CLOSING_JOINED||(c->seen[cue->index]&(1u<<phase)))return;
    c->seen[cue->index]|=1u<<phase;
    static const char *const phases[]={"mutex-before","mutex-after","join-before","join-wait-1000ms","joined"};
    char line[512];ClosingSlot slot;
    if(!c->read(cue->address,slot)){snprintf(line,sizeof line,"portable.shutdown.audio_slot slot=%u phase=%s readable=0 result=%d",cue->index,phases[phase],result);c->host.log(line);return;}
    if(!handle&&slot.thread_readable)handle=slot.thread[0];
    fgo_closing_thread t={-1,-1,0,0,0,0};const bool known=handle&&c->host.thread(handle,&t);if(!known)t={-1,-1,0,0,0,0};
    snprintf(line,sizeof line,"portable.shutdown.audio_slot slot=%u phase=%s readable=%u stop=%u command=%u flag_f8=%u thread_readable=%u target_known=%u target_cpu=%d creator_rva=%x finished=%u joined=%u join_pending=%u closed=%d result=%d",
        cue->index,phases[phase],1u,slot.stop,slot.command,slot.flag_f8,slot.thread_readable?1u:0u,known?1u:0u,t.cpu,t.creator,t.finished,t.joined,t.join_pending,t.closed,result);
    c->host.log(line);
}
}

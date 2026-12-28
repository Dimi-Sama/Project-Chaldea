#include "portable_bootstrap.h"
static fgo_status read64(const fgo_portable_guest *g,uint64_t a,uint64_t *out){
    uint8_t b[8];fgo_status s=g->memory.read(g->memory.executor,a,b,8);if(s)return s;
    *out=0;for(uint32_t i=0;i<8;++i)*out|=(uint64_t)b[i]<<(8*i);return FGO_OK;
}
fgo_status fgo_portable_options_validate(const fgo_portable_options *o){
    /* No title enable-byte policy is established by this milestone. */
    return o&&o->start_closing_task<=1&&o->title_service_enabled==0?FGO_OK:FGO_INVALID;
}
fgo_status fgo_portable_tail_due(const fgo_portable_guest *g,const fgo_portable_tail *t,uint32_t *due){
    if(!g||!t||!due)return FGO_INVALID;*due=0;if(t->started)return FGO_OK;
    fgo_portable_mode_view v;fgo_status s=fgo_portable_mode_read(&g->memory,&v);
    if(!s)*due=fgo_portable_mode_tail_due(&v);return s;
}
static fgo_status call(const fgo_portable_guest *g,uint32_t rva,const uint64_t *a,uint32_t n,uint64_t *out){
    if(g->memory.image_base>UINT64_MAX-rva)return FGO_INVALID;
    return g->call(g->memory.executor,g->memory.image_base+rva,a,n,out);
}
fgo_status fgo_portable_run_tail(const fgo_portable_guest *g,const fgo_portable_options *o,fgo_portable_tail *t){
    if(!g||!t||!g->call||!g->memory.read||g->memory.image_base>UINT64_MAX-0x1f1c612||fgo_portable_options_validate(o))return FGO_INVALID;
    if(t->started)return FGO_INVALID;uint32_t due=0;
    fgo_status s=fgo_portable_tail_due(g,t,&due);if(s)return s;if(!due)return FGO_UNAVAILABLE;
    t->started=1;++t->executions; /* A failed/recursive tail cannot acquire owners twice. */
    static const uint32_t targets[10]={0xdd57f0,0xdc4590,0x271e00,0x3cd5a0,0xdd12f0,0xdd5f10,0xa9fe50,0xb05330,0xde1080,0x27ecd0};
    for(uint32_t i=0;i<10;++i){
        t->step=i+1;if(i==3&&!o->start_closing_task){if(g->note)g->note(g->memory.executor,i+1,0);continue;}
        ++t->calls[i];t->order[t->order_count++]=i+1;
        if(g->note)g->note(g->memory.executor,i+1,1);
        uint64_t a[2]={0,1},result=0;uint32_t n=0;
        if(i==0)n=2;
        if(i==2){s=call(g,0x271d50,0,0,&result);if(s)goto failed;a[0]=result;n=1;}
        if(i==7){uint8_t enabled=0;s=g->memory.read(g->memory.executor,g->memory.image_base+0x1f1c611,&enabled,1);
            if(s)goto failed;if(enabled!=o->title_service_enabled){s=FGO_UNAVAILABLE;goto failed;}}
        if(i==9){a[0]=1;n=1;}
        s=call(g,targets[i],a,n,&result);if(s)goto failed;
        if(i==8){uint64_t vt=0,target=0;if(!result){s=FGO_UNAVAILABLE;goto failed;}
            s=read64(g,result,&vt);if(s)goto failed;if(!vt||vt>UINT64_MAX-8){s=FGO_INVALID;goto failed;}
            s=read64(g,vt+8,&target);if(s)goto failed;if(!target){s=FGO_UNAVAILABLE;goto failed;}
            a[0]=result;s=g->call(g->memory.executor,target,a,1,&result);if(s)goto failed;}
        ++t->steps_done;if(g->note)g->note(g->memory.executor,i+1,2);
    }
    t->completed=1;return FGO_OK;
failed:
    t->failed=1;if(g->note)g->note(g->memory.executor,t->step,3);return s;
}

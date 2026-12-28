#include "portable_mode.h"
#include <string.h>
static fgo_status read_u32(const fgo_portable_memory *m,uint64_t a,uint32_t *out){
    uint8_t b[4];fgo_status s=m->read(m->executor,a,b,4);if(s)return s;
    *out=(uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;return FGO_OK;
}
static fgo_status read_u8(const fgo_portable_memory *m,uint64_t a,uint32_t *out){
    uint8_t b;fgo_status s=m->read(m->executor,a,&b,1);if(!s)*out=b;return s;
}
fgo_status fgo_portable_mode_read(const fgo_portable_memory *m,fgo_portable_mode_view *v){
    if(!m||!v||!m->read||m->image_base>UINT64_MAX-0x1c7bd10)return FGO_INVALID;
    memset(v,0,sizeof *v);uint64_t c=m->image_base+0x1c159f0;
#define READ32(off,field) do{fgo_status s=read_u32(m,c+off,&v->field);if(s)return s;}while(0)
#define READ8(off,field) do{fgo_status s=read_u8(m,c+off,&v->field);if(s)return s;}while(0)
    READ32(0,main);READ32(0x38,sub);READ32(0x54,sub_phase);
    READ8(0x58,sub_exit_done);READ8(0x20,main_exit_done);
    READ8(0x18,main_request_pending);READ8(0x48,sub_request_pending);
#undef READ32
#undef READ8
    uint8_t b[8];fgo_status s=m->read(m->executor,m->image_base+0x1c7bd08,b,8);if(s)return s;
    uint64_t task=0;for(uint32_t i=0;i<8;++i)task|=(uint64_t)b[i]<<(8*i);
    if(task){if(task>UINT64_MAX-0x114)return FGO_INVALID;v->data_task_present=1;
        return read_u32(m,task+0x110,&v->data_task_state);}
    return FGO_OK;
}
int fgo_portable_mode_tail_due(const fgo_portable_mode_view *v){
    /* Phase2 is reached only after the ORIGINAL update predicate returned true.
       State12 is a cross-check, not a replacement completion predicate. */
    return v&&v->main==0&&v->sub==0&&v->sub_phase==2&&!v->sub_exit_done&&
        !v->main_exit_done&&!v->main_request_pending&&!v->sub_request_pending&&
        v->data_task_present&&v->data_task_state==12;
}

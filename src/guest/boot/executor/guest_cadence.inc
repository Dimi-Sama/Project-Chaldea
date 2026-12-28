/* The cadence in C++ (guest_cadence.h), over presentation_clock.h: without the Rust library, and what the Rust one is compared
   with (tests/cadence_compare.cpp). */
#include <cstring>
#include "guest_cadence.h"
#include "../presentation_clock.h"
static fgo_presentation::Clock cadence_clock;
extern "C" uint32_t fgo_cadence_start(fgo_cadence *c,uint32_t hz,uint64_t frequency,uint64_t now){
    if(hz!=60&&hz!=90&&hz!=120&&hz!=144&&hz!=180)return 0;
    c->target_hz=hz;c->enabled=hz>60;
    if(c->enabled)c->clock_valid=cadence_clock.reset(frequency,now,hz);
    return c->enabled;
}
extern "C" uint32_t fgo_cadence_poll(fgo_cadence *c,uint64_t now){
    const fgo_presentation::Due due=cadence_clock.poll(now);
    c->current_due={due.control_slot,due.render_slot,due.control_late_slots,due.render_late_slots,due.next_deadline,due.control,due.render,due.valid,{}};
    if(due.valid&&!due.control&&!due.render&&due.next_deadline>now)return FGO_CADENCE_WAIT;
    const fgo_presentation::Pass pass=fgo_presentation::plan(due,c->controls_run);
    ++c->passes_planned;
    if(pass.degraded){c->enabled=0;c->is_extra_render=0;c->current_pass={1,1,0,0};return FGO_CADENCE_STOPPED;}
    if(pass.forced_first_control)++c->forced_first_controls;
    c->current_pass={pass.control,pass.render,pass.forced_first_control,pass.degraded};
    if(pass.control)++c->controls_run;
    c->is_extra_render=pass.render&&!pass.control;
    if(c->is_extra_render){
        ++c->extra_renders_executed;
        /* image S at R a second is at S/R; the last step before it is floor(60*S/R): the rest is the part of a step */
        c->current_alpha=(double)((60ULL*due.render_slot)%c->target_hz)/(double)c->target_hz;
    }else{
        c->current_alpha=0.0;
        if(pass.control&&!pass.render)++c->control_only_passes;
    }
    return pass.forced_first_control?FGO_CADENCE_FIRST:FGO_CADENCE_PLANNED;
}
extern "C" uint32_t fgo_cadence_skips(const fgo_cadence *c,uint64_t rva){
    if(!c->enabled||!c->is_extra_render)return 0;
    return rva==0xa64fe0u|| /* TaskInformation: unconditionally increments +0x88 counter */
           rva==0xe01b70u|| /* wait_screen::ImplTask: advances fade timer */
           rva==0x183150u;  /* aet::ManagerTask: unlinks/cleans nodes */
}
extern "C" uint32_t fgo_cadence_camera(fgo_cadence *c,const float camera[9],float out[9]){
    if(!c->enabled)return 0;
    /* History: the first render after each new control (the camera the original computed for that control's state).
       At 90 Hz every other control has no render of its own, so the first render after it is an added-frame pass:
       the history is therefore taken on any render that sees a new control, not only on control+render passes
       (r3 kept the older camera there and drew those frames one control late). */
    if(c->controls_run!=c->last_camera_control){
        memcpy(c->prev_camera,c->curr_camera,sizeof c->prev_camera);
        memcpy(c->curr_camera,camera,sizeof c->curr_camera);
        c->has_prev_camera=c->last_camera_control!=0;
        c->prev_camera_control=c->last_camera_control;
        c->last_camera_control=c->controls_run;
    }
    if(!c->is_extra_render||!c->has_prev_camera||c->current_alpha<=0.001)return 0;
    /* prev can be more than one control before curr (a control without any render, a late pass): the step per
       control is the difference divided by the controls between the two samples (r3 used the whole difference as one
       step). alpha is the fraction of one control interval since the latest control. */
    const uint64_t between=c->last_camera_control-c->prev_camera_control;
    if(!between||between>4)return 0;
    const float alpha=(float)c->current_alpha/(float)between;
    /* a cut: more than 100 units away */
    const float x=c->curr_camera[0]-c->prev_camera[0],y=c->curr_camera[1]-c->prev_camera[1],z=c->curr_camera[2]-c->prev_camera[2];
    if(x*x+y*y+z*z>10000.0f)return 0;
    for(int i=0;i<9;++i)out[i]=c->curr_camera[i]+alpha*(c->curr_camera[i]-c->prev_camera[i]);
    return 1;
}

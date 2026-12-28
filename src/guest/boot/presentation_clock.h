#ifndef FGO_BOOT_PRESENTATION_CLOCK_H
#define FGO_BOOT_PRESENTATION_CLOCK_H
#include <cstdint>
#include <limits>

namespace fgo_presentation {
// Independent integer deadlines for original control60 and presentationR. This
// planner has no guest, input, sleep or renderer side effects. A late poll emits
// one event per due axis and reports elapsed slots; the native accumulator must
// remain responsible for simulation catch-up. Do not replay old draw commands.
struct Due {
    bool control=false,render=false,valid=false;
    std::uint64_t control_slot=0,render_slot=0,control_late_slots=0,render_late_slots=0,next_deadline=0;
};
class Clock {
    static constexpr std::uint64_t maximum=(std::numeric_limits<std::uint64_t>::max)();
    std::uint64_t frequency_=0,origin_=0,control_next_=0,render_next_=0,last_=0;
    unsigned render_rate_=0;
    bool valid_=false;
    bool deadline(std::uint64_t slot,unsigned rate,std::uint64_t &out) const {
        const auto seconds=slot/rate,remainder=slot%rate;
        if(seconds>(maximum-origin_)/frequency_)return false;
        const auto whole=origin_+seconds*frequency_;
        // frequency is bounded at construction; no floating drift or product overflow.
        const auto fraction=(remainder*frequency_+rate-1)/rate;
        if(fraction>maximum-whole)return false;
        out=whole+fraction;return true;
    }
    bool advance(std::uint64_t elapsed,unsigned rate,std::uint64_t &next,bool &due,
                 std::uint64_t &slot,std::uint64_t &late) {
        const auto seconds=elapsed/frequency_,remainder=elapsed%frequency_;
        if(seconds>(maximum-1)/rate)return false;
        const auto whole=seconds*rate,part=remainder*rate/frequency_;
        if(part>maximum-1-whole)return false;
        const auto latest=whole+part;
        if(latest>=next){due=true;slot=latest;late=latest-next;next=latest+1;}
        return true;
    }
public:
    bool reset(std::uint64_t frequency,std::uint64_t origin,unsigned render_rate) {
        valid_=false;
        if(render_rate<60||render_rate>1000||frequency<render_rate||frequency>maximum/1001)return false;
        frequency_=frequency;origin_=last_=origin;render_rate_=render_rate;control_next_=render_next_=0;
        valid_=true;return true;
    }
    Due poll(std::uint64_t now) {
        Due value;
        if(!valid_||now<last_||now<origin_){valid_=false;return value;}
        last_=now;
        if(!advance(now-origin_,60,control_next_,value.control,value.control_slot,value.control_late_slots)||
           !advance(now-origin_,render_rate_,render_next_,value.render,value.render_slot,value.render_late_slots)){
            valid_=false;return Due{};}
        std::uint64_t control_due=0,render_due=0;
        if(!deadline(control_next_,60,control_due)||!deadline(render_next_,render_rate_,render_due)){
            valid_=false;return Due{};}
        value.next_deadline=control_due<render_due?control_due:render_due;value.valid=true;return value;
    }
};
// What one original main-loop pass (0x2799e0: control 0x279f50, then render 0x27a570) executes, decided from the ONE poll
// taken for that pass; a second poll in the same pass consumes the control events of the first and starves the 60 Hz
// simulation. The original render consumes state its control pass produces (image+1c103b0, read by RVA 693a40): a render
// before the first control faults inside RVA 693a40, so the first pass always runs
// control. An invalid poll (clock failure) is reported as degraded: the caller returns to the original 60 Hz pacing.
struct Pass { bool control=true,render=true,forced_first_control=false,degraded=false; };
inline Pass plan(const Due &due,std::uint64_t controls_run){
    Pass p;
    if(!due.valid){p.degraded=true;return p;}
    p.control=due.control;p.render=due.render;
    if(!controls_run&&!p.control){p.control=true;p.forced_first_control=true;}
    return p;
}
}
#endif

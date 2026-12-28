#include "../src/guest/boot/presentation_clock.h"
#include <cstdio>
#include <cstdint>
#include <limits>
#include <initializer_list>
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(){
    using fgo_presentation::Clock;
    // Model a wake at each earliest deadline. Over one exact minute both axes
    // have their exact counts at an awkward QPC frequency, without float drift.
    for(unsigned hz:{60u,90u,120u,144u,180u}){
        Clock clock;constexpr std::uint64_t frequency=10000019,origin=987654321;
        CHECK(clock.reset(frequency,origin,hz));
        std::uint64_t now=origin,controls=0,renders=0,control_only=0,render_only=0;
        while(now<origin+frequency*60){const auto v=clock.poll(now);
            CHECK(v.valid&&v.next_deadline>now);
            CHECK(v.control||v.render);CHECK(!v.control_late_slots&&!v.render_late_slots);
            controls+=v.control;renders+=v.render;control_only+=v.control&&!v.render;render_only+=v.render&&!v.control;
            // No axis fires early. Slot0 is the initial boundary.
            if(v.control)CHECK((now-origin)*60>=v.control_slot*frequency);
            if(v.render)CHECK((now-origin)*hz>=v.render_slot*frequency);
            const auto duplicate=clock.poll(now);CHECK(duplicate.valid&&!duplicate.control&&!duplicate.render&&duplicate.next_deadline==v.next_deadline);
            now=v.next_deadline;
        }
        CHECK(controls==3600&&renders==60*hz);
        if(hz==90)CHECK(control_only==1800&&render_only==3600);
        if(hz==60)CHECK(!control_only&&!render_only);
        const auto boundary=clock.poll(origin+frequency*60);CHECK(boundary.valid&&boundary.control&&boundary.render);
    }
    Clock late;CHECK(late.reset(1000000,100,90));
    auto v=late.poll(100);CHECK(v.valid&&v.control&&v.render);
    v=late.poll(100+1000000);CHECK(v.valid&&v.control&&v.render&&v.control_late_slots==59&&v.render_late_slots==89);
    CHECK(v.control_slot==60&&v.render_slot==90); // Bounded catch-up plan, no burst loop.
    // Long suspension and near-u64 clock horizons are explicit, not wrapping.
    v=late.poll(100+UINT64_C(86400)*1000000);CHECK(v.valid&&v.control&&v.render);
    CHECK(!late.poll(99).valid);CHECK(!late.poll(100).valid);
    Clock edge;const auto maximum=std::numeric_limits<std::uint64_t>::max();
    CHECK(edge.reset(1000000,maximum-1000,120));CHECK(!edge.poll(maximum-1000).valid);
    CHECK(!edge.reset(0,0,90));CHECK(!edge.reset(60,0,90));CHECK(!edge.reset(maximum,0,90));
    CHECK(!edge.reset(1000000,0,59));CHECK(!edge.reset(1000000,0,1001));
    // The per-pass plan. A render never precedes the first control: the original
    // render reads what its control produced and faulted in 0x693a40 when it ran first.
    using fgo_presentation::Due;using fgo_presentation::plan;
    {Due render_only;render_only.valid=true;render_only.render=true;
     auto p=plan(render_only,0);CHECK(p.control&&p.render&&p.forced_first_control&&!p.degraded);
     p=plan(render_only,1);CHECK(!p.control&&p.render&&!p.forced_first_control);
     Due control_only;control_only.valid=true;control_only.control=true;
     p=plan(control_only,0);CHECK(p.control&&!p.render&&!p.forced_first_control);
     p=plan(Due{},5);CHECK(p.degraded&&p.control&&p.render);}
    // The original main loop at R Hz after a long boot (the clock starts 17 s before the first pass, as in the game), one
    // poll per pass: exactly 60 controls per second, the first pass runs control, no pass runs neither axis. Light work
    // (1.5 ms per axis) and the measured combat cost (control 2.5 ms, render 8 ms: longer than one 144/180 Hz period).
    // polls_per_pass=2 models r3: a second poll in the same pass and the raw due flags without plan().
    auto loop=[](unsigned hz,unsigned polls_per_pass,std::uint64_t control_ticks,std::uint64_t render_ticks,
                 std::uint64_t &controls,std::uint64_t &renders,bool &render_first){
        Clock clock;constexpr std::uint64_t frequency=10000000,origin=5000000;
        if(!clock.reset(frequency,origin,hz))return false;
        std::uint64_t now=origin+17*frequency;controls=renders=0;render_first=false;
        const std::uint64_t end=now+60*frequency;
        while(now<end){
            Due due=clock.poll(now);
            for(unsigned extra=1;extra<polls_per_pass;++extra){  // the r3 defect: a second poll in the same pass
                due=clock.poll(now);
                while(due.valid&&!due.control&&!due.render){now=due.next_deadline;due=clock.poll(now);}}
            while(due.valid&&!due.control&&!due.render){now=due.next_deadline;due=clock.poll(now);}
            if(!due.valid)return false;
            fgo_presentation::Pass p=plan(due,controls);
            if(polls_per_pass>1){p.control=due.control;p.render=due.render;}
            if(!p.control&&!p.render)return false;
            if(p.render&&!controls&&!p.control)render_first=true;
            controls+=p.control;renders+=p.render;
            now+=(p.control?control_ticks:0)+(p.render?render_ticks:0);
        }
        return true;};
    for(unsigned hz:{90u,120u,144u,180u}){std::uint64_t controls,renders;bool render_first;
        CHECK(loop(hz,1,15000,15000,controls,renders,render_first));
        CHECK(!render_first);CHECK(controls>=3599&&controls<=3601);CHECK(renders>=60ull*hz-1&&renders<=60ull*hz+1);
        CHECK(loop(hz,1,25000,80000,controls,renders,render_first));
        CHECK(!render_first);CHECK(controls>=3599&&controls<=3601);CHECK(renders<=60ull*hz+1);
        // r3: the second poll waits for the next deadline after the first one consumed the due events.
        CHECK(loop(hz,2,25000,80000,controls,renders,render_first));
        std::printf("r3 model at %u Hz, combat-cost work: %llu controls in 60 s, first pass render-only %d\n",hz,(unsigned long long)controls,render_first?1:0);
        if(hz==180)CHECK(render_first);}
    std::puts("independent60/60,90,120,180 rational deadlines, control-only90 wakes, late-slot accounting, suspension and overflow passed");
    std::puts("pass plan: first pass runs control, one poll per pass keeps 60 controls/s at 90/120/144/180 Hz, a second poll starves control");return 0;
}

/* guest_creation.h in C++: without the Rust library, and what the Rust one is compared with (tests/creation_compare.cpp).
   Needs lift_rt.h, GUEST_IMAGE_BASE/SIZE and the names of the registers. */
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include "guest_creation.h"
#include "../../../core/graphics.h"
#include "../../../runtime/frontend/master_create.h"
#include "../../../runtime/frontend/pc_frontend.h"
/* PC Master creation (PC Rebirth V0.2).
   The player chose a name and an appearance in the front end's creation screen. The original registration still runs and
   still initialises the Master (CardEntryMain 0x88b8b0: the player record, the first summon, the tutorial that follows); what
   it would have asked the player is answered with those choices, at the points where the original reads its own screens:
   - the card read's terms window (SelCardRead 0x887880 state 0x1f opens INFO window type 0x1a; state 0x20 reads its answer
     through 0x4e2280): the window is not opened (0x4e2b10 returns as it does when no window can be opened) and the answer
     read in state 0x20 is "agreed" (0); the original then records the acceptance itself (0xb7d220: record + 0x1c830 = 1).
     The PC confirmation step states that the arcade's card-service terms are not shown and why.
   - the card read's "save this game data" question (CardInfoWindow 0x1c57ab0, kind 6, opened in state 0xb, answered in
     state 0xc): the window runs; its Yes button (entry 1 of its button group at +0xb0, the rectangle the window registered
     itself) is pressed through InputService as a mouse click would, once the window waits for input (state 0x14).
   - the gender screen (SelGender, started by 0x88c270 in CardEntryMain state 5, its choice read by 0x88d350 in state 9) and
     the name screen (CARD_NAME_ENTRY, started by 0x884880 in state 7, its text read by 0x88beb0 in state 9): neither is
     started (the caller's argument string is destroyed as 0x884880 itself does); CardEntryMain finds them finished and reads
     the player's gender word and name. The name passed the image's own checks (0xa6f460 NG words, 0xa71c80 characters,
     0xa6ff70 blank) when the player confirmed it (fgo_creation_check).
   Only while armed by the creation screen for the bound session, only on the main guest thread, only from those callers. */
struct PcRegistration{bool armed=false;char name[FGO_MASTER_NAME_UTF8_BYTES]={};u32 look=0;
    u32 terms_skipped=0,terms_answered=0,gender_skipped=0,gender_answered=0,name_skipped=0,name_answered=0,yes_taps=0;
    u32 tap=0;u64 tap_frame=0;uint16_t tx=0,ty=0;bool ready=false;};
struct fgo_creation{fgo_creation_host host;PcRegistration pcreg;char name_check[FGO_MASTER_NAME_UTF8_BYTES];bool name_check_pending;
    u32 end_tap;uint16_t end_x,end_y;unsigned noted;};
static fgo_creation *C; /* the one whose function runs */
static void creation_log(const char *format,...){char text[1024];va_list l;va_start(l,format);vsnprintf(text,sizeof text,format,l);va_end(l);C->host.log(text);}
static u32 creation_rva(u64 a){return (u32)(a>=GUEST_IMAGE_BASE&&a<GUEST_IMAGE_BASE+GUEST_IMAGE_SIZE?a-GUEST_IMAGE_BASE:a);}
static u64 creation_call(cpu_t *s,u64 rva,std::initializer_list<u64> list){return C->host.call(s,rva,(const uint64_t*)list.begin(),(uint32_t)list.size());}
static int creation_answers(cpu_t *s,unsigned rva){
    auto &r=C->pcreg;if(!r.armed)return 0;const u64 entry=*C->host.entry;
    const u64 B=GUEST_IMAGE_BASE;const u32 ret=(u32)creation_rva(M64(R64(RSP))),pass=C->host.pass();
    const bool from_card_read=ret-0x887880u<0x1990u,from_card_entry=ret-0x88b8b0u<0x4c8u;
    const u32 read_state=M32(B+0x1c585e0+0x80);
    switch(rva){
    case 0x4e2b10:
        if(!from_card_read||M32(R64(RCX))!=0x1au||read_state!=0x1f)return 0;
        ++r.terms_skipped;creation_log("portable.pc_registration: the card read's terms window (type 0x1a) is not opened: the PC creation screen replaces it; pass=%u",pass);
        R64(RSP)+=8;return 1;
    case 0x4e2280:
        if(!from_card_read||!r.terms_skipped||read_state!=0x20)return 0;
        if(!r.terms_answered++)creation_log("portable.pc_registration: the terms answer read in card-read state 0x20 is \"agreed\" (0); pass=%u",pass);
        R64(RAX)=0;R64(RSP)+=8;return 1;
    case 0x88c270:
        if(!from_card_entry)return 0;
        ++r.gender_skipped;creation_log("portable.pc_registration: the gender screen is not started (CardEntryMain state %u); the creation screen chose %s; pass=%u",
                                 entry?(u32)M32(entry+0x80):99u,r.look?"female":"male",pass);
        R64(RSP)+=8;return 1;
    case 0x88d350:
        if(!from_card_entry)return 0;
        ++r.gender_answered;R64(RAX)=r.look;R64(RSP)+=8;return 1;
    case 0x884880:
        if(!from_card_entry)return 0;
        creation_call(s,0x70920,{R64(RDX)});   /* the argument string is destroyed, as the original's own tail does */
        ++r.name_skipped;creation_log("portable.pc_registration: the name screen is not started; pass=%u",pass);
        R64(RAX)=1;R64(RSP)+=8;return 1;
    case 0x88beb0:{
        if(!from_card_entry)return 0;
        const u64 out=R64(RDX);
        M64(out+0x18)=0xfULL;M64(out+0x10)=0ULL;M8(out)=0;   /* an empty string, as the original's first three stores */
        creation_call(s,0x70fe0,{out,(u64)(uintptr_t)r.name,(u64)strlen(r.name)});
        ++r.name_answered;
        const u64 size=M64(out+0x10);
        creation_log("portable.pc_registration: CardEntryMain reads the name \"%s\" (%llu bytes) and gender word %u from the creation screen; pass=%u",
              r.name,(unsigned long long)size,r.look,pass);
        R64(RAX)=out;R64(RSP)+=8;return 1;}
    }
    return 0;
}
/* Return to main menu (PC Rebirth): the original's session end is its End Game button, a GAME_GIVEUP task (0x1c541c0, started
   with the session by the game sub mode's own callback 0xaabe30 -> 0x7ceef0; update 0x7cdfa0). The button is live when that
   task waits in its state 2 with the button shown (+0xf0 = 0, mode +0x88 not 3 = hidden, +0x84 = +0x88) and no info window
   is open (0x7ced50 = 0x4e23d0: none queued at INFO_WINDOW_MANAGER 0x1c3cd60 +0xe0..+0xe8). Its rectangle is entry 0 of the
   task's own button group at +0xc0 (0x7ced80 reads that group's press). "Return to main menu" presses it through
   InputService as a mouse click would; the original End Game then runs as it does from its button (its confirmation, the
   session save, NET_MGR_end) and the PC menu returns when the game is back in its attract mode. Read only. */
static bool creation_end_button(uint16_t *x,uint16_t *y){
    if(C->host.phase()!=FGO_FRONTEND_IN_GAME)return false;
    const u64 B=GUEST_IMAGE_BASE,task=B+0x1c541c0,mgr=B+0x1c3cd60;
    u32 mode[2]={};
    auto no=[&](const char *why){if(C->noted++<24)creation_log("portable.frontend.return_to_menu not offered: %s (mode %u/%u, giveup state %u f0=%u mode84=%u mode88=%u window=%llx queued=%llu group=%llx count=%u) pass=%u",why,
        mode[0],mode[1],(u32)M32(task+0x80),(u32)M8(task+0xf0),(u32)M32(task+0x84),(u32)M32(task+0x88),(unsigned long long)M64(mgr+0x90),
        (unsigned long long)((u64)M64(mgr+0xe8)-(u64)M64(mgr+0xe0)),(unsigned long long)M64(task+0xc0),(u32)M32(task+0xc0+0x18),C->host.pass());return false;};
    if(C->host.mode(mode)||mode[0]!=2||mode[1]!=7)return no("not in the selector sub mode");
    if(M32(task+0x80)!=2||M8(task+0xf0)||M32(task+0x88)==3||M32(task+0x84)!=M32(task+0x88))return no("the End Game button is not waiting");
    if(M64(mgr+0x90)||M64(mgr+0xe8)!=M64(mgr+0xe0))return no("an information window is open");
    /* The button's touch area: the group (+0xc0) keeps no rectangle for it (measured: entry 0 all zero; the game hit-tests the
       button against its layout), so its place in the game's fixed 1920x1080 HUD layout is used: the top-left End Game button
       (btn_end_base), centre 48,40, where a player's tap ends the session. It is pressed only while the
       checks above say the button is live. */
    const u64 entries=M64(task+0xc0);float rect[4]={0,0,0,0};
    if(!entries||M32(task+0xc0+0x18)<1)return no("no button group");
    if(C->host.read(entries+0x10,&rect[0],8)||C->host.read(entries+0x1c,&rect[2],8))return no("button group unreadable");
    if(!(rect[0]>=0&&rect[1]>=0&&rect[2]<=1919&&rect[3]<=1079&&rect[0]<rect[2]&&rect[1]<rect[3])){rect[0]=8;rect[1]=8;rect[2]=88;rect[3]=72;}
    if(x)*x=(uint16_t)((rect[0]+rect[2])*0.5f*65535.0f/1919.0f);
    if(y)*y=(uint16_t)((rect[1]+rect[3])*0.5f*65535.0f/1079.0f);
    return true;
}
static void creation_leave_step(){
    const u32 frame=C->host.pass();
    if(C->end_tap==1){
        if(!creation_end_button(&C->end_x,&C->end_y)){C->end_tap=0;creation_log("portable.frontend.return_to_menu: the End Game button is not live any more; nothing pressed pass=%u",frame);return;}
        C->host.pointer(FGO_POINTER_DOWN,C->end_x,C->end_y);
        C->end_tap=2;
        creation_log("portable.frontend.return_to_menu: End Game button pressed at (%u,%u) through InputService pass=%u",C->end_x,C->end_y,frame);return;}
    if(C->end_tap>=2&&C->end_tap<5){
        C->host.pointer(C->end_tap==4?(u32)FGO_POINTER_UP:(u32)FGO_POINTER_MOVE,C->end_x,C->end_y);++C->end_tap;
        if(C->end_tap==5){C->end_tap=0;creation_log("portable.frontend.return_to_menu: released; GAME_GIVEUP state %u pass=%u",(u32)M32(GUEST_IMAGE_BASE+0x1c541c0+0x80),frame);}}
}
/* Per pass: the game's own name checks for the creation screen, and the "save this game data" Yes press. */
static void creation_registration_step(cpu_t *s){
    const u32 frame=C->host.pass();const u64 B=GUEST_IMAGE_BASE,entry=*C->host.entry;
    if(C->name_check_pending){
        C->name_check_pending=false;
        static const struct{u32 rva;fgo_name_problem problem;}checks[]={{0xa6f460,FGO_NAME_GAME_WORD},{0xa71c80,FGO_NAME_GAME_CHARACTER},{0xa6ff70,FGO_NAME_GAME_BLANK}};
        fgo_name_problem result=FGO_NAME_OK;const size_t len=strlen(C->name_check);
        for(auto &c:checks){
            /* a fresh std::string per check, built by the image's own assign (0x70fe0); each check takes its argument and
               releases it (the callers in 0x882550 build a new copy for every check) */
            alignas(16) u8 str[32]={};M64((u64)(uintptr_t)str+0x18)=0xfULL;
            creation_call(s,0x70fe0,{(u64)(uintptr_t)str,(u64)(uintptr_t)C->name_check,(u64)len});
            const bool refused=(creation_call(s,c.rva,{(u64)(uintptr_t)str})&0xff)!=0;
            if(M64((u64)(uintptr_t)str+0x18)>0xfULL)creation_call(s,0x70920,{(u64)(uintptr_t)str});
            if(refused){result=c.problem;break;}
        }
        creation_log("portable.pc_registration name check \"%s\": %s; pass=%u",C->name_check,result==FGO_NAME_OK?"accepted by the game's checks":
              result==FGO_NAME_GAME_WORD?"refused: NG word list (0xa6f460)":result==FGO_NAME_GAME_CHARACTER?"refused: character check (0xa71c80)":"refused: blank (0xa6ff70)",frame);
        C->host.checked(result);
    }
    auto &r=C->pcreg;if(!r.armed)return;
    /* the cover lifts once the original registration reached its first summon (CardEntryMain state 9 and later) */
    if(entry&&M32(entry+0x80)>=9&&r.name_answered&&C->host.phase()==FGO_FRONTEND_STARTING){
        C->host.ready();
        creation_log("portable.pc_registration: the original registration reached state %u (first summon): the game is shown; terms %u/%u, yes taps %u, gender %u/%u, name %u/%u; pass=%u",
              (u32)M32(entry+0x80),r.terms_skipped,r.terms_answered,r.yes_taps,r.gender_skipped,r.gender_answered,r.name_skipped,r.name_answered,frame);
    }
    const u64 win=B+0x1c57ab0;
    if(r.tap){   /* DOWN, three held passes, UP; then the answer is awaited for 60 passes before another press */
        const u32 kind=r.tap==1?FGO_POINTER_DOWN:r.tap==5?FGO_POINTER_UP:FGO_POINTER_MOVE;
        if(r.tap<=5){C->host.pointer(kind,r.tx,r.ty);++r.tap;r.tap_frame=frame;return;}
        if(frame<r.tap_frame+60&&(int)M32(win+0xe4)==-1)return;
        r.tap=0;
    }
    if(M32(B+0x1c585e0+0x80)!=0xc||M32(win+0xe0)!=6||(int)M32(win+0xe4)!=-1||M32(win+0x80)!=0x14||r.yes_taps>=6)return;
    const u64 entries=M64(win+0xb0);const u32 count=M32(win+0xb0+0x18);float rect[4];
    if(!entries||count<2)return;
    if(C->host.read(entries+0x78+0x10,&rect[0],8)||C->host.read(entries+0x78+0x1c,&rect[2],8))return;
    if(!(rect[0]>=0&&rect[1]>=0&&rect[2]<=1919&&rect[3]<=1079&&rect[0]<rect[2]&&rect[1]<rect[3]))return;
    r.tx=(uint16_t)((rect[0]+rect[2])*0.5f*65535.0f/1919.0f);r.ty=(uint16_t)((rect[1]+rect[3])*0.5f*65535.0f/1079.0f);
    r.tap=1;++r.yes_taps;
    creation_log("portable.pc_registration: \"save this game data\" (card info window kind 6) waits for input: its Yes button (entry 1, rectangle %.0f,%.0f..%.0f,%.0f) is pressed through InputService (#%u); pass=%u",
          rect[0],rect[1],rect[2],rect[3],r.yes_taps,frame);
}
extern "C" fgo_creation *fgo_creation_create(const fgo_creation_host *host){auto c=new fgo_creation{};c->host=*host;return c;}
extern "C" void fgo_creation_destroy(fgo_creation *c){delete c;}
extern "C" void fgo_creation_start(fgo_creation *c,const char *name,uint32_t look){c->pcreg=PcRegistration{};c->pcreg.armed=true;c->pcreg.look=look;snprintf(c->pcreg.name,sizeof c->pcreg.name,"%s",name);}
extern "C" void fgo_creation_stop(fgo_creation *c){c->pcreg.armed=false;}
extern "C" void fgo_creation_reset(fgo_creation *c){c->pcreg=PcRegistration{};}
extern "C" void fgo_creation_check(fgo_creation *c,const char *name){snprintf(c->name_check,sizeof c->name_check,"%s",name?name:"");c->name_check_pending=true;}
extern "C" uint32_t fgo_creation_call(fgo_creation *c,void *cpu,uint32_t rva){C=c;return (uint32_t)creation_answers((cpu_t*)cpu,rva);}
extern "C" uint32_t fgo_creation_can_leave(fgo_creation *c){C=c;return creation_end_button(nullptr,nullptr);}
extern "C" void fgo_creation_leave(fgo_creation *c){c->end_tap=1;}
extern "C" void fgo_creation_pass(fgo_creation *c,void *cpu){C=c;creation_registration_step((cpu_t*)cpu);if(c->end_tap)creation_leave_step();}

/* The C++ version of guest_player.h; without the Rust library (src/runtime-rs/src/guest/player.rs), and in tests/player_compare. */
#include "guest_player.h"
#include "../../../core/graphics.h"
#include "../../../core/host_input.h"
#include "../../../runtime/game_input.h"
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
/* Test/validation only (FGO_PORTABLE_OWNED_BATTLE=1): plays the first battle-tutorial lessons through the native input
   layers. Lesson 1 ("move": the game clears it when the Servant is within 4 units of the target while moving) and lesson 3
   ("attack") are played on the KEYBOARD path: key events enter the logical layer exactly as the surface delivers them.
   Lesson 2 ("dash") is played on the GAMEPAD path: left stick and a button of the controlled gamepad backend. The script
   decides only which device controls to operate, from what a player sees (which lesson runs, how far the target is); it
   never writes to the game, and whether a lesson is cleared is the game's own test.
   Movement is relative to the game's camera, so the script steers as a player does: it tries directions and keeps the one
   that brings the Servant closer. */
struct fgo_player {
typedef uint32_t u32;typedef uint64_t u64;
fgo_player_host host;fgo_player *const w=this;
explicit fgo_player(const fgo_player_host &h):host(h){}
void log(const char *format,...){char text[640];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);host.log(text);}
void key(uint32_t code,bool down){host.key(host.user,code,down?1:0);}
enum {KW=1,KD=2,KS=4,KA=8,WINDOW=14,SETTLE=5};
static constexpr uint32_t key_code[4]={FGO_KEY_W,FGO_KEY_D,FGO_KEY_S,FGO_KEY_A};
/* The eight keyboard directions, clockwise from "forward". */
static constexpr u32 dir_keys[8]={KW,KW|KD,KD,KD|KS,KS,KS|KA,KA,KA|KW};
static constexpr const char *dir_name[8]={"W","W+D","D","S+D","S","S+A","A","W+A"};
u32 keys_down=0,lines=0;
void keys(u32 want){
    for(unsigned i=0;i<4;++i)if((want^keys_down)&(1u<<i))key(key_code[i],(want>>i)&1);
    keys_down=want;
}
/* Steering towards the target with eight directions: scan the four cardinal ones, head for the bearing they give, and
   re-check the neighbouring directions whenever progress drops (the camera follows the Servant). */
int mode=0,dir=0,trial=0;u32 since=0;float mark=0,gain[8]={},top=0;bool running=false;
void approach_reset(){mode=0;trial=0;since=0;top=0;running=false;for(float &g:gain)g=0;}
void approach(u32 pass,float distance){
    static const int cardinal[4]={0,2,4,6};
    if(!running){running=true;since=pass;dir=mode==0?cardinal[trial]:dir;keys(dir_keys[dir]);return;}
    if(pass-since==SETTLE)mark=distance; /* the Servant has turned; measure from here */
    if(pass-since<WINDOW)return;
    const float g=mark-distance;gain[dir]=g;since=pass;
    if(lines<160){++lines;w->log("portable.battle_fixture keyboard: %s for %u passes: distance %.3f -> %.3f (%+.3f)",dir_name[dir],(u32)(WINDOW-SETTLE),(double)mark,(double)distance,(double)-g);}
    if(mode==0){
        if(++trial<4){dir=cardinal[trial];keys(dir_keys[dir]);return;}
        const float forward=gain[0]-gain[4],right=gain[2]-gain[6];
        const float bearing=atan2f(right,forward);top=sqrtf(forward*forward+right*right)*0.5f;
        dir=((int)lroundf(bearing/0.78539816f)%8+8)%8;mode=1;
        w->log("portable.battle_fixture keyboard: target bearing %.0f degrees clockwise from forward -> steer %s (pace %.3f per window)",(double)(bearing*57.29578f),dir_name[dir],(double)top);
        keys(dir_keys[dir]);return;
    }
    if(g>top)top=g;
    if(mode==1){
        if(g>=0.6f*top)return;            /* still closing in: keep the keys held */
        mode=2;trial=dir;dir=(trial+1)%8;keys(dir_keys[dir]);return;
    }
    if(mode==2){mode=3;dir=(trial+7)%8;keys(dir_keys[dir]);return;}
    /* mode 3: best of the heading and its two neighbours; none of them useful = look around again */
    int best=trial;if(gain[(trial+1)%8]>gain[best])best=(trial+1)%8;if(gain[(trial+7)%8]>gain[best])best=(trial+7)%8;
    if(gain[best]<0.25f*top){mode=0;trial=0;dir=cardinal[0];keys(dir_keys[dir]);return;}
    mode=1;dir=best;keys(dir_keys[dir]);
}
int stage=0,pad_direction=0;u32 stage_since=0,dash_best=0,dash_since=0,attack_since=0,attacks=0,latency_pass=0;float start=0,latency_distance=0;
bool announced=false,attack_down=false,latency_done=false,target_down=false,dash_down=false,touch_down=false,np_down=false;uint64_t latency_ns=0;
u32 target_presses=0,guard_presses=0,evade_presses=0,skill_taps=0,np_presses=0,left_seen=0;int evade_side=0;
void lessons(const fgo_player_pass &at){
    static const float stick[4][2]={{0,1},{1,0},{0,-1},{-1,0}};
    const u32 pass=at.pass,phase=at.phase,step=at.step;const float distance=at.distance;
    auto pad=[&](float x,float y,uint32_t buttons){host.pad(host.user,x,y,buttons);};
    auto attack=[&](bool down){if(down!=attack_down){attack_down=down;key(FGO_KEY_E,down);}};
    if(!announced){announced=true;w->log("portable.battle_fixture armed (TEST ONLY): lessons 1, 3, 4, 5, 6 and 8 on the keyboard path, lesson 2 on the controlled gamepad backend, lesson 7 on the pointer (touch) path; no guest writes");}
    /* ---- lesson 1 (step 1): move, keyboard ---- */
    if(step==1&&phase==3){
        if(stage==0){stage=1;stage_since=pass;approach_reset();w->log("portable.battle_fixture lesson 1 (move) is running: distance to the target %.3f pass=%u",(double)distance,pass);return;}
        if(pass-stage_since<30)return;
        /* Input latency: from the first key message to the first pass in which the game has moved the Servant. */
        if(!latency_pass){latency_pass=pass;latency_distance=distance;latency_ns=host.now_ns();host.captures(20,161);
            w->log("portable.battle_fixture private captures of lesson 1 start at present %llu",(unsigned long long)at.presents+1);}
        else if(!latency_done&&(distance-latency_distance>0.004f||latency_distance-distance>0.004f)){latency_done=true;
            w->log("portable.battle_fixture keyboard: the Servant started to move %u passes (%.1f ms) after the first key message was posted",pass-latency_pass,(double)(host.now_ns()-latency_ns)/1e6);}
        approach(pass,distance);return;
    }
    if(stage==1){stage=2;stage_since=pass;start=distance;keys(0);
        w->log("portable.battle_fixture lesson 1 ended by the game: cleared=%u timed_out=%u; all keys released at distance %.3f pass=%u",at.cleared,at.timed_out,(double)distance,pass);}
    if(stage==2&&pass-stage_since==25)start=distance; /* the stopping motion has played out */
    if(stage==2&&pass-stage_since==55){stage=3;
        w->log("portable.battle_fixture keyboard: keys released; between 25 and 55 passes later the distance went %.3f -> %.3f: %s",(double)start,(double)distance,start-distance<0.02f&&distance-start<0.02f?"the Servant stands still":"the Servant is still moving");}
    /* ---- lesson 2 (step 3): dash, gamepad ---- */
    if(step==3&&phase==3){
        const u32 counter=at.dash;
        if(stage<6){stage=6;stage_since=pass;pad_direction=0;dash_best=0;dash_since=pass;pad(0,0,0);
            w->log("portable.battle_fixture lesson 2 (dash) is running: controlled gamepad connected, stick centred pass=%u",pass);return;}
        /* Which way is "right": the stick is pushed fully right alone; private captures of these passes show the Servant. */
        if(stage==6&&pass-stage_since==30){pad(1.0f,0.0f,0);host.captures(4,33);w->log("portable.battle_fixture gamepad: left stick fully RIGHT, no button pass=%u present=%llu",pass,(unsigned long long)at.presents);}
        if(stage==6&&pass-stage_since==75){pad(0,0,0);w->log("portable.battle_fixture gamepad: stick centred pass=%u present=%llu",pass,(unsigned long long)at.presents);}
        if(stage==6&&pass-stage_since>=105){stage=7;stage_since=pass;start=distance;pad(0.0f,0.55f,0);
            w->log("portable.battle_fixture gamepad: left stick at 55 %% forward, no button (analog check) pass=%u",pass);return;}
        if(stage==7&&pass-stage_since>=30){
            w->log("portable.battle_fixture gamepad: 55 %% deflection for 30 passes: distance %.3f -> %.3f; the game's slot holds lever=(%d,%d)",(double)start,(double)distance,at.lever_x,at.lever_y);
            stage=8;stage_since=pass;dash_since=pass;pad(stick[pad_direction][0],stick[pad_direction][1],FGO_PAD_A);
            w->log("portable.battle_fixture gamepad: full left stick + A (dash) direction %d pass=%u",pad_direction,pass);return;}
        if(stage==8){
            if(counter>dash_best){dash_best=counter;if(counter%30==0)w->log("portable.battle_fixture gamepad: the game's dash counter is at %u of 180 passes",counter);}
            /* The game counts consecutive passes in its dash state. If this direction cannot keep it (an obstacle), try the next. */
            if(pass-dash_since>=150&&counter==0){pad_direction=(pad_direction+1)%4;dash_since=pass;dash_best=0;pad(stick[pad_direction][0],stick[pad_direction][1],FGO_PAD_A);
                w->log("portable.battle_fixture gamepad: no dash progress, direction %d pass=%u",pad_direction,pass);}
            else if(counter)dash_since=pass;
        }
        return;
    }
    if(stage>=6&&stage<=8){stage=9;pad(0,0,0);
        w->log("portable.battle_fixture lesson 2 ended by the game: cleared=%u timed_out=%u; gamepad released pass=%u",at.cleared,at.timed_out,pass);}
    /* ---- lesson 3 (step 5): attack, keyboard: walk into range, then press the attack key ---- */
    if(step==5&&phase==3){
        if(stage<10){stage=10;stage_since=pass;approach_reset();attack_since=pass;attacks=0;
            w->log("portable.battle_fixture lesson 3 (attack) is running: distance to the target %.3f pass=%u",(double)distance,pass);return;}
        if(pass-stage_since<30)return;
        if(stage==10){
            if(distance>2.6f){approach(pass,distance);return;}
            stage=11;keys(0);attack_since=pass;w->log("portable.battle_fixture keyboard: in range at distance %.3f, movement keys released pass=%u",(double)distance,pass);return;
        }
        /* stage 11: tap E (attack): held 4 passes, released 14 */
        if(distance>3.6f){attack(false);stage=10;approach_reset();return;}
        const u32 beat=(pass-attack_since)%18;
        if(beat==0&&!attack_down){attack(true);if(++attacks<=12)w->log("portable.battle_fixture keyboard: attack key press #%u distance=%.3f pass=%u",attacks,(double)distance,pass);}
        else if(beat==4)attack(false);
        return;
    }
    if(stage==10||stage==11){stage=12;keys(0);attack(false);
        w->log("portable.battle_fixture lesson 3 ended by the game: cleared=%u timed_out=%u; %u attack presses; keys released pass=%u",at.cleared,at.timed_out,attacks,pass);}
    /* ---- lesson 4 (step 7): switch target, keyboard. The game asks for a SHORT press of the target button; its test is that
       the Servant's current target has become the other enemy. One press of the target key, held 4 passes, once a second. ---- */
    if(step==7&&phase==3){
        if(stage<13){stage=13;stage_since=pass;target_presses=0;target_down=false;
            w->log("portable.battle_fixture lesson 4 (switch target) is running pass=%u",pass);return;}
        const u32 beat=(pass-stage_since)%60;
        if(beat==30&&!target_down){target_down=true;key(FGO_KEY_Q,true);
            if(++target_presses<=8)w->log("portable.battle_fixture keyboard: target key press #%u pass=%u",target_presses,pass);}
        else if(beat==34&&target_down){target_down=false;key(FGO_KEY_Q,false);}
        return;
    }
    if(stage==13){stage=14;if(target_down){target_down=false;key(FGO_KEY_Q,false);}
        w->log("portable.battle_fixture lesson 4 ended by the game: cleared=%u timed_out=%u; %u target key presses pass=%u",at.cleared,at.timed_out,target_presses,pass);}
    /* The game's own count of repetitions still asked for (lessons 5 and 6 show it as "three more times"): read, never written. */
    const u32 left=at.left;
    /* ---- lesson 5 (step 8): guard, keyboard. The game asks for the attack button against the enemy's attack, three times:
       the attack key is tapped (3 passes down, 5 up) while the lesson runs, as a player presses it when the attack comes. ---- */
    if(step==8&&phase==3){
        if(stage<15){stage=15;stage_since=pass;guard_presses=0;left_seen=left;attack(false);
            w->log("portable.battle_fixture lesson 5 (guard) is running: the game asks for %u guards pass=%u",left,pass);return;}
        if(left!=left_seen){w->log("portable.battle_fixture keyboard: the game now asks for %u more guard(s) after %u attack key presses pass=%u",left,guard_presses,pass);left_seen=left;}
        const u32 beat=(pass-stage_since)%8;
        if(beat==0&&!attack_down){attack(true);++guard_presses;}
        else if(beat==3)attack(false);
        return;
    }
    if(stage==15){stage=16;attack(false);
        w->log("portable.battle_fixture lesson 5 ended by the game: cleared=%u timed_out=%u; %u attack key presses pass=%u",at.cleared,at.timed_out,guard_presses,pass);}
    /* ---- lesson 6 (step 10): evade, keyboard. The game asks for the lever together with the dash button, three times: a
       movement key is held (left and right in turn) and the dash key is pressed shortly while it is. ---- */
    if(step==10&&phase==3){
        if(stage<17){stage=17;stage_since=pass;evade_presses=0;evade_side=0;left_seen=left;dash_down=false;keys(0);
            w->log("portable.battle_fixture lesson 6 (evade) is running: the game asks for %u evasions pass=%u",left,pass);return;}
        if(left!=left_seen){w->log("portable.battle_fixture keyboard: the game now asks for %u more evasion(s) after %u dash key presses pass=%u",left,evade_presses,pass);left_seen=left;}
        const u32 beat=(pass-stage_since)%75;
        if(beat==20)keys(evade_side?KD:KA);
        else if(beat==26&&!dash_down){dash_down=true;key(FGO_KEY_LEFT_SHIFT,true);
            if(++evade_presses<=12)w->log("portable.battle_fixture keyboard: %s held, dash key press #%u pass=%u",evade_side?"D":"A",evade_presses,pass);}
        else if(beat==30&&dash_down){dash_down=false;key(FGO_KEY_LEFT_SHIFT,false);}
        else if(beat==45){keys(0);evade_side^=1;}
        return;
    }
    if(stage==17){stage=18;keys(0);if(dash_down){dash_down=false;key(FGO_KEY_LEFT_SHIFT,false);}
        w->log("portable.battle_fixture lesson 6 ended by the game: cleared=%u timed_out=%u; %u dash key presses pass=%u",at.cleared,at.timed_out,evade_presses,pass);}
    /* ---- lesson 7 (step 11): use a skill, pointer. The game asks for a touch on the Servant's skill icon; the first icon of
       the battle HUD is tapped (its place on the 1920x1080 screen, read from a captured frame) through the pointer path the
       mouse uses. ---- */
    if(step==11&&phase==3){
        if(stage<19){stage=19;stage_since=pass;skill_taps=0;touch_down=false;
            w->log("portable.battle_fixture lesson 7 (skill) is running pass=%u",pass);return;}
        const u32 beat=(pass-stage_since)%90;
        const uint16_t x=(uint16_t)(803u*65535u/1919u),y=(uint16_t)(995u*65535u/1079u);
        if((beat==30&&!touch_down)||(beat>30&&beat<35&&touch_down)||(beat==35&&touch_down)){
            const u32 kind=beat==30?FGO_POINTER_DOWN:beat==35?FGO_POINTER_UP:FGO_POINTER_MOVE;
            host.touch(host.user,kind,x,y);
            if(kind==FGO_POINTER_DOWN){touch_down=true;if(++skill_taps<=6)w->log("portable.battle_fixture pointer: tap #%u on the first skill icon pass=%u",skill_taps,pass);}
            if(kind==FGO_POINTER_UP)touch_down=false;
        }
        return;
    }
    if(stage==19){stage=20;if(touch_down){touch_down=false;const uint16_t x=(uint16_t)(803u*65535u/1919u),y=(uint16_t)(995u*65535u/1079u);host.touch(host.user,FGO_POINTER_UP,x,y);}
        w->log("portable.battle_fixture lesson 7 ended by the game: cleared=%u timed_out=%u; %u taps pass=%u",at.cleared,at.timed_out,skill_taps,pass);}
    /* ---- lesson 8 (step 12): Noble Phantasm, keyboard. The game releases it on a long press of the Noble Phantasm button
       with a full gauge. In the two controller playtests of 2026-10-13 the game cleared the lesson about 250 passes after
       the button went down, so the key is held for 420 passes (seven seconds), released, and held again while the lesson runs. ---- */
    if(step==12&&phase==3){
        if(stage<21){stage=21;stage_since=pass;np_presses=0;np_down=false;
            w->log("portable.battle_fixture lesson 8 (Noble Phantasm) is running pass=%u",pass);return;}
        const u32 beat=(pass-stage_since)%480;
        if(beat==30&&!np_down){np_down=true;key(FGO_KEY_SPACE,true);
            if(++np_presses<=6)w->log("portable.battle_fixture keyboard: Noble Phantasm key held, press #%u pass=%u",np_presses,pass);}
        else if(beat==450&&np_down){np_down=false;key(FGO_KEY_SPACE,false);}
        return;
    }
    if(stage==21){stage=22;if(np_down){np_down=false;key(FGO_KEY_SPACE,false);}
        w->log("portable.battle_fixture lesson 8 ended by the game: cleared=%u timed_out=%u; %u Noble Phantasm key presses pass=%u",at.cleared,at.timed_out,np_presses,pass);}
}
/* Test only (FGO_PORTABLE_OWNED_BATTLE=1), a real Grand Order battle (mode main 2 sub 8 outside the tutorial): a simple
   unattended player on the keyboard path, so that a replay shows the Master's Servant answering native input. It reads, never
   writes: the player's battle actor as the battle task finds it (uid from 0x3ea0c0, the call 0xa247c0 makes for the tutorial;
   actor from the Rob manager's uid map) and its distance to the current target (+0x2cf8). Out of range it steers with
   W A S D (the tutorial's direction search), in range it releases them and taps the attack key; Q switches target when the
   distance is unusable or no progress was made for a while; every 30 s it holds the Noble Phantasm key for 7 s. Every key
   is a real host key message on the owned surface's queue. The game decides everything else (hits, guard, defeat, victory). */
bool in_battle=false,b_attack_down=false,b_target_down=false,b_np_down=false;u32 b_since=0,attack_beat=0,target_at=0,progress_at=0,b_attacks=0,targets=0,nps=0,logs=0;float best=0;
void battle(void *cpu,const fgo_player_pass &at){
    const u32 pass=at.pass;const bool battle=at.battle!=0;
    auto release=[&](){keys(0);if(b_attack_down){b_attack_down=false;key(FGO_KEY_E,false);}
        if(b_target_down){b_target_down=false;key(FGO_KEY_Q,false);}if(b_np_down){b_np_down=false;key(FGO_KEY_SPACE,false);}};
    if(!battle){if(in_battle){in_battle=false;release();
            w->log("portable.sortie_battle_fixture the battle mode ended: %u attack taps, %u target switches, %u Noble Phantasm holds; all keys released pass=%u",b_attacks,targets,nps,pass);}
        return;}
    if(!in_battle){in_battle=true;b_since=pass;approach_reset();best=1e9f;progress_at=pass;target_at=0;
        w->log("portable.sortie_battle_fixture armed (TEST ONLY): real battle, keyboard path (W A S D, E attack, Q target, Space Noble Phantasm); reads the player's actor, writes nothing pass=%u",pass);}
    if(pass-b_since<300)return;                                               /* the opening banner and voice play first */
    float distance=-1.0f;const u64 rob=host.actor(host.user,cpu,&distance);
    const bool usable=rob&&distance>0.0f&&distance<200.0f;
    if(logs<400&&(pass-b_since)%300==0){++logs;w->log("portable.sortie_battle_fixture pass=%u actor=%llx distance=%.3f attack taps=%u target switches=%u",pass,(unsigned long long)rob,(double)distance,b_attacks,targets);}
    if(b_target_down){if(pass-target_at>=3){b_target_down=false;key(FGO_KEY_Q,false);}return;}
    const bool passive=host.passive!=0;
    const u32 np_beat=(pass-b_since)%1800;
    if(!passive&&np_beat>=1500&&np_beat<1920){                                        /* hold the Noble Phantasm key; nothing else */
        if(!b_np_down){keys(0);if(b_attack_down){b_attack_down=false;key(FGO_KEY_E,false);}b_np_down=true;++nps;key(FGO_KEY_SPACE,true);}
        return;}
    if(b_np_down){b_np_down=false;key(FGO_KEY_SPACE,false);}
    if(usable&&distance<best-0.05f){best=distance;progress_at=pass;}
    if(!usable||pass-progress_at>600){                                     /* switch target: a short press */
        if(pass-target_at>=90){keys(0);b_target_down=true;target_at=pass;++targets;key(FGO_KEY_Q,true);best=1e9f;progress_at=pass;approach_reset();}
        return;}
    if(distance>2.6f){if(b_attack_down){b_attack_down=false;key(FGO_KEY_E,false);}approach(pass,distance);return;}
    if(passive){keys(0);return;}
    keys(0);progress_at=pass;best=distance;                               /* in range: attack */
    const u32 beat=attack_beat++%12;
    if(beat==0&&!b_attack_down){b_attack_down=true;++b_attacks;key(FGO_KEY_E,true);}
    else if(beat==4&&b_attack_down){b_attack_down=false;key(FGO_KEY_E,false);}
}
};
extern "C" fgo_player *fgo_player_create(const fgo_player_host *host){return new fgo_player(*host);}
extern "C" void fgo_player_destroy(fgo_player *w){delete w;}
extern "C" void fgo_player_step(fgo_player *w,void *cpu,const fgo_player_pass *at){w->lessons(*at);w->battle(cpu,*at);}

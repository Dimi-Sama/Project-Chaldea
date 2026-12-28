/* guest_watch.h in C++: the reference of tests/watch_compare.cpp, and the program's own without cargo. The including file has
 * the registers and the memory of the game (R32, R64, M8, M32, M64), GUEST_IMAGE_BASE and GUEST_IMAGE_SIZE. */
#include "guest_watch.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <initializer_list>
struct fgo_watch {
    fgo_watch_host host;u64 control=0;bool in_shutdown=false;
    /* what each of them was last seen with, and how many lines it has had */
    u32 last_state_1=~0u; u32 last_result_2=~0u; unsigned logged_3{}; u32 last_4=~0u; unsigned logged_5{}; u32 last_6=~0u; unsigned logged_7{}; u32 last_state_8=~0u; u32 last_code_9=~0u; unsigned logged_10{}; unsigned streams_11{}; unsigned voices_12{}; unsigned effects_13{}; char seen_14[48][33]{}; unsigned n_15{}; unsigned counts_16[48]{}; unsigned logged_17{}; unsigned logged_18{}; unsigned logged_19{}; u32 last_20=~0u; unsigned logged_21{}; u32 last_22=~0u; unsigned logged_23{}; unsigned logged_24{}; u32 last_25=~0u; unsigned logged_26{}; u32 last_scene_27=~0u; u32 last_next_28=~0u; u32 last_flags_29=~0u; unsigned logged_30{}; u32 seen_31[29]{}; unsigned n_32{};
};
fgo_watch *fgo_watch_create(const fgo_watch_host *host){auto w=new fgo_watch;w->host=*host;return w;}
void fgo_watch_destroy(fgo_watch *w){delete w;}
uint32_t fgo_watch_enter(fgo_watch *w,void *cpu,uint32_t rva,uint32_t main){
    cpu_t *s=(cpu_t*)cpu;auto &st=*w->host.facts;uint32_t begins=0;
    const auto blogf=[w](const char *format,...){char text[2048];va_list list;va_start(list,format);vsnprintf(text,sizeof text,format,list);va_end(list);w->host.log(text);};
    const auto entered=[w](u32 function){return w->host.entered(function);};
    const auto diag_read=[w](u64 at,void *to,u32 bytes){return w->host.read(at,to,bytes)!=0;};
    const auto rva_or=[](u64 at)->unsigned long long{return at-GUEST_IMAGE_BASE<GUEST_IMAGE_SIZE?at-GUEST_IMAGE_BASE:at;};
    const auto portable_gcall=[&](cpu_t *c,u64 function,std::initializer_list<uint64_t> list){return (u64)w->host.call(c,function,list.begin(),(uint32_t)list.size());};
    if(w->host.portable){
        if(rva==0xaac4f0||rva==0xaac2f0)st.portableDataEntered=1;
        if(rva==0xaa4900)st.portableAdvertiseInit=1;
        if(rva==0xaa4900&&st.portableAdvCmnRequested&&M32(GUEST_IMAGE_BASE+0x1c81e58)>=2){
            if(!st.portableAdvCmnReady)blogf("portable.adv_cmn.ready original Advertise initialization passed17b340");
            st.portableAdvCmnReady=1;st.portableMilestones|=32;}
        if(rva==0x17c060){u64 range=R64(RDX);u64 begin=M64(range),end=M64(range+8);
            if(end>=begin&&end-begin==7&&!memcmp((void*)begin,"ADV_CMN",7)){
                st.portableAdvCmnRequested=1;blogf("portable.adv_cmn.requested original descriptor ADV_CMN");}}
        if(rva==0x887880&&main){
            /* Read-only observation of the SelCardRead controller (state +0x80, result +0xb8, mode +0xbc), and of the
               selector (0x88d660, state +0x20) it runs under. Logged on change, bounded. */
            auto &last_state=w->last_state_1;auto &last_result=w->last_result_2;auto &logged=w->logged_3;
            const u64 task=R64(RCX);const u32 state=M32(task+0x80),result=M32(task+0xb8);
            if((state!=last_state||result!=last_result)&&logged<96){++logged;
                blogf("portable.card_read state %u->%u result=%u mode=%u adapter=%u pass=%u",last_state,state,result,(u32)M32(task+0xbc),(u32)M8(task+0xfc),entered(0x279f50));}
            last_state=state;last_result=result;
        }
        if(rva==0x88d660&&main){auto &last=w->last_4;auto &logged=w->logged_5;const u32 v=M32(R64(RCX)+0x20);
            if(v!=last&&logged<64){++logged;blogf("portable.selector state %u->%u pass=%u",last,v,entered(0x279f50));}last=v;}
        if(rva==0x879c10&&main){
            /* Read-only: the GP window (buy_gp_window::BuyGPWin update; state +0x80, its free-play flag +0x98 as its own init
               0x879940 read it from the credit unit, mode +0x90, "bought" +0x84, the three offered GP amounts +0x2e0, the
               touched option +0x300). Logged on change, bounded. */
            auto &last=w->last_6;auto &logged=w->logged_7;const u64 w=R64(RCX);const u32 v=M32(w+0x80);
            if(v!=last&&logged<64){++logged;
                blogf("portable.gp_window state %u->%u free_play=%u mode=%u bought=%u offers=%u/%u/%u option=%d pass=%u",last,v,(u32)M8(w+0x98),(u32)M32(w+0x90),
                      (u32)M8(w+0x84),(u32)M32(w+0x2e0),(u32)M32(w+0x2e4),(u32)M32(w+0x2e8),(int)M32(w+0x300),entered(0x279f50));}
            last=v;}
        if(rva==0xdda690&&main){
            /* Read-only: trc_deck_manager_detail::DeckManager update (state +0x80, "go" +0x8c, result object +0xf0: code +0,
               card list size +0x10). Logged on change, bounded. */
            auto &last_state=w->last_state_8;auto &last_code=w->last_code_9;auto &logged=w->logged_10;const u64 m=R64(RCX),res=M64(m+0xf0);
            const u32 state=M32(m+0x80),code=res?(u32)M32(res):0u;
            if((state!=last_state||code!=last_code)&&logged<96){++logged;
                blogf("portable.deck_manager state %u->%u result=%d go=%u cards=%llu unknown=%llu flags[too many,bad entry,other kind,unknown]=%u,%u,%u,%u pass=%u",last_state,state,(int)code,(u32)M8(m+0x8c),
                      (unsigned long long)(res?(u64)M64(res+0x10):0),(unsigned long long)(res?(u64)M64(res+0x20):0),res?(u32)M8(res+0x28):0u,res?(u32)M8(res+0x29):0u,res?(u32)M8(res+0x2a):0u,res?(u32)M8(res+0x2b):0u,entered(0x279f50));}
            last_state=state;last_code=code;st.portableDeckLastResult=(int32_t)code;}
        if(rva==0xdda3a0&&main){
            /* Read-only: the deck manager's local resolution (0xdd9cc0) has just filled the player's deck: Servants (map at player
               record +0x388, size +0x390, key = Servant id at node +0x20, copies +0x64, stage +0x28) and Craft Essences (+0x398,
               size +0x3a0). The first entries are logged. */
            const u64 pd=portable_gcall(s,0xb878c0,{});const u64 player=pd?portable_gcall(s,0xb87860,{pd}):0;
            if(player){const u64 smap=M64(player+0x388),emap=M64(player+0x398);
                ++st.portableDeckResolutions;st.portableDeckServants=(u32)M64(player+0x390);st.portableDeckEquips=(u32)M64(player+0x3a0);
                blogf("portable.deck.resolved by the original (0xdd9cc0): %u Servant(s), %u Craft Essence(s) in the player's deck; pass=%u",st.portableDeckServants,st.portableDeckEquips,entered(0x279f50));
                if(smap&&st.portableDeckServants){const u64 first=M64(smap);
                    blogf("portable.deck.servant first entry: Servant id %u, stage %d, copies %d, rarity %u",(u32)(M32(first+0x20)&0xffff),(int)M32(first+0x28),(int)M32(first+0x64),(u32)M8(first+0x8c));}
                if(emap&&st.portableDeckEquips){const u64 first=M64(emap);blogf("portable.deck.equip first entry: Craft Essence id %u",(u32)(M32(first+0x1c)&0xffff));}}}
        if(rva==0xd37330||rva==0xd32e40||rva==0xd327e0){
            /* Read-only: what the game asks its sound engine to play. 0xd37330 starts a stream (object = two std::string: the
               file or archive, and the entry inside an archive); 0xd32e40 plays a voice (category, archive, entry); 0xd327e0 a
               sound effect by its cue name. Logged per kind, bounded; the names are the image's own. */
            auto text=[&](u64 at,char *out,unsigned cap){out[0]=0;if(!at)return;
                unsigned done=0;for(;done+16<cap;done+=16){if(!diag_read(at+done,out+done,16)){out[done]=0;return;}
                    for(unsigned i=0;i<16;++i)if(!out[done+i])return;}
                out[done]=0;};
            auto string=[&](u64 object,char *out,unsigned cap){u64 words[4]={};out[0]=0;
                if(!object||!diag_read(object,words,16)||!diag_read(object+16,(words+2),16))return;
                if(words[3]>0xf)text(words[0],out,cap);else{memcpy(out,words,16);out[15]=0;}};
            auto &streams=w->streams_11;auto &voices=w->voices_12;auto &effects=w->effects_13;char a[112],b[112];
            if(rva==0xd37330&&streams<160){++streams;string(R64(RCX),a,sizeof a);string(R64(RCX)+0x20,b,sizeof b);
                blogf("portable.audio.stream start \"%s\" \"%s\" pass=%u",a,b,entered(0x279f50));}
            if(rva==0xd32e40&&voices<160){++voices;text(R64(RDX),a,sizeof a);text(R64(R8_),b,sizeof b);
                blogf("portable.audio.voice play category %u \"%s\" \"%s\" pass=%u",(u32)(R64(RCX)&0xff),a,b,entered(0x279f50));}
            if(rva==0xd327e0&&effects<160){++effects;text(R64(RCX),a,sizeof a);blogf("portable.audio.effect play \"%s\" pass=%u",a,entered(0x279f50));}}
        if(rva==0x284960&&main){
            /* Read-only: which title request the game opens (every net_mgr manager starts its task "NET_MGR_<name>" through the
               generic task open 0x284960; the name is the image's own). Logged per name, bounded. */
            char name[40]={};const u64 text=R64(RDX);
            if(text&&diag_read(text,name,16)&&!memcmp(name,"NET_MGR_",8)){
                diag_read(text+16,name+16,16);name[32]=0;
                auto &seen=w->seen_14;auto &n=w->n_15;auto &counts=w->counts_16;unsigned i=0;
                for(;i<n;++i)if(!strcmp(seen[i],name))break;
                if(i==n&&n<48)strcpy(seen[n++],name);
                if(i<48&&counts[i]++<3){
                    /* the live guest frames above the open (shadow stack, innermost first): which screen asked */
                    u32 fr[6]={};w->host.frames(s,fr,6);
                    blogf("portable.title_request task %s opened by the game (manager %llx, caller %x; frames %x %x %x %x %x %x) pass=%u",name,(unsigned long long)rva_or(R64(RCX)),(u32)rva_or(M64(R64(RSP))),
                          fr[0],fr[1],fr[2],fr[3],fr[4],fr[5],entered(0x279f50));}}}
        if(rva==0xddafc0&&main){auto &logged=w->logged_17;
            if(logged++<16)blogf("portable.deck_manager read requested by the game (caller %x) pass=%u",(u32)rva_or(M64(R64(RSP))),entered(0x279f50));}
        if(rva==0x7d4610&&main){auto &logged=w->logged_18;
            /* Read-only: the game adds bought GP to its own GP record (0x7d4660 -> 0x7d4610; purchase = {GP, bonus GP, credits, stamp},
               src/native/economy/gp_manager.h). */
            if(logged++<16)blogf("portable.gp_grant by the original GP window: GP=%u bonus=%u credits=%u total before=%u pass=%u",(u32)M32(R64(RDX)),(u32)M32(R64(RDX)+4),
                                 (u32)M32(R64(RDX)+8),(u32)M32(R64(RCX)+0x88),entered(0x279f50));}
        if((rva==0xb10d40||rva==0xb065f0||rva==0xb03590)&&main&&R64(RCX)==GUEST_IMAGE_BASE+0x1c90c60){auto &logged=w->logged_19;
            /* Read-only: net_mgr::spend_credit (manager 0x1c90c60: start 0xb03590, result handler 0xb10d40, completion 0xb065f0;
               request sent +0x88, answer code +0xa8: 1 = data, 0 = none). */
            if(logged++<24)blogf("portable.spend_credit %s: sent=%u answer code=%u pass=%u",rva==0xb03590?"start":rva==0xb10d40?"result handler":"completion",(u32)M8(R64(RCX)+0x88),(u32)M32(R64(RCX)+0xa8),entered(0x279f50));}
        if(rva==0x88b8b0&&main){auto &last=w->last_20;auto &logged=w->logged_21;const u32 v=M32(R64(RCX)+0x80);
            if(v!=last&&logged<64){++logged;blogf("portable.card_entry state %u->%u pass=%u",last,v,entered(0x279f50));}last=v;}
        if(rva==0x8a2f50&&main){
            /* Read-only: the sortie screen (0x8a2f50, state +0x4210, failure flag +0xbb4c; get_summon_point, burst matching,
               then the summon adapter's card draw for the sortie in state 5). Logged on change, bounded. */
            auto &last=w->last_22;auto &logged=w->logged_23;const u64 o=R64(RCX);const u32 v=M32(o+0x4210)|(u32)M8(o+0xbb4c)<<16;
            if(v!=last&&logged<64){++logged;blogf("portable.sortie state %u failed=%u pass=%u",v&0xffff,v>>16,entered(0x279f50));}last=v;}
        if(rva==0x9cd320&&main){auto &logged=w->logged_24;
            if(logged++<8)blogf("portable.sortie.card_draw_list requested (0x9cd320, caller %x) pass=%u",(u32)rva_or(M64(R64(RSP))),entered(0x279f50));}
        if(rva==0xaa9a60&&main){
            /* Read-only: the burst-matching manager (object 0x1c2b040, state +0xa0, flag +0xcd; 0x3baf00 / 0x3baf30 / 0x3baf20), which
               the sortie screen consults after get_summon_point. Logged on change, bounded. */
            const u64 B=GUEST_IMAGE_BASE;auto &last=w->last_25;auto &logged=w->logged_26;const u32 v=M32(B+0x1c2b0e0)|(u32)M8(B+0x1c2b10d)<<16;
            if(v!=last&&logged<40){++logged;blogf("portable.burst_matching state %u flag %u pass=%u",v&0xffff,v>>16,entered(0x279f50));}last=v;}
        if(rva==0xaa9a60&&main){
            /* Read-only: the menu selector under MODE_SUB_GAME_SEL. Task SEL_MAIN (global 0x1c81b70: scene +0x84, end flags +0x90 / +0x92)
               and the menu state object 0x1c56be0 (current scene id +0x234, 0xaa2c80). Logged on change, bounded. */
            const u64 B=GUEST_IMAGE_BASE;auto &last_scene=w->last_scene_27;auto &last_next=w->last_next_28;auto &last_flags=w->last_flags_29;auto &logged=w->logged_30;
            const u32 scene=M32(B+0x1c56be0+0x234),next=M32(B+0x1c81b70+0x84),flags=(u32)M8(B+0x1c81b70+0x90)|(u32)M8(B+0x1c81b70+0x91)<<8|(u32)M8(B+0x1c81b70+0x92)<<16;
            if((scene!=last_scene||next!=last_next||flags!=last_flags)&&logged<400){++logged;
                blogf("portable.sel_main scene 0x%x->0x%x task_scene=0x%x end_flags=0x%x pass=%u",last_scene,scene,next,flags,entered(0x279f50));}
            /* A task scene entry is also an anchor of the test tap fixture ("@100.<task scene>+seconds:x:y"). */
            if(next!=last_next&&last_next!=~0u)w->host.scene(100u,next);
            last_scene=scene;last_next=next;last_flags=flags;
        }
        {   /* Read-only: the image's shutdown 0x27a360 calls these functions in this order (boot/decomp/27a360.c). At the entry of
               each one the named resource registry's entry count (object at [0x1c15b80], word 1) and the graphics object global
               0x1cb0220 are logged, which shows which step releases registered textures and which one clears the global. */
            bool &in_shutdown=w->in_shutdown;
            static const u32 steps[]={0x69dbb0,0xb95ec0,0x2fd100,0xafcce0,0x2844d0,0x9cfc50,0xa62420,0x3c3340,0x9e4530,0xd4b010,0xa86c60,0xb4a490,0xa0c320,
                0x68f960,0x9d0890,0xdcc540,0xab5330,0x25d860,0xd2f0f0,0xbf7460,0x259d00,0x9d1ea0,0x283370,0x6a80d0,0x280040,0x2692a0,0xbf81e0,0xbf7eb0,0x2869b0};
            if(rva==0x27a360&&main&&!in_shutdown){in_shutdown=true;blogf("portable.shutdown sequence 0x27a360 entered pass=%u",entered(0x279f50));
                begins=1;}
            if(in_shutdown&&main)for(u32 step:steps)if(rva==step){
                auto &seen=w->seen_31;static_assert(sizeof steps==sizeof w->seen_31,"");auto &n=w->n_32;bool again=false;
                for(unsigned i=0;i<n;++i)again|=seen[i]==step;
                if(!again&&n<sizeof steps/sizeof *steps){seen[n++]=step;
                    const u64 registry=M64(GUEST_IMAGE_BASE+0x1c15b80);
                    blogf("portable.shutdown step %x entered: registry entries %llu, graphics object %llx",step,(unsigned long long)(registry?(u64)M64(registry+8):0),(unsigned long long)M64(GUEST_IMAGE_BASE+0x1cb0220));}
                break;}
        }
        if(rva==0x2869b0){
            /* Read-only observation of the image's own shutdown (0x27a360 -> 0x2869b0 -> 0x286940): the named resource
               registry it is about to empty, and whether the graphics object whose list those resources are unlinked
               from (global 0x1cb0220, cleared by 0x bf7eb0 earlier in the same shutdown) still exists. Every read is a
               checked read: the layout is not assumed, the words are logged as they are. */
            auto rd=[&](u64 at,void *out,u32 bytes){
                if(!at)return false;
                for(u32 done=0;done<bytes;done+=16)if(!diag_read(at+done,(u8*)out+done,bytes-done<16?bytes-done:16))return false;
                return true;};
            u64 registry=0,graphics=0,head[12]={},node[14]={};
            rd(GUEST_IMAGE_BASE+0x1c15b80,&registry,8);rd(GUEST_IMAGE_BASE+0x1cb0220,&graphics,8);
            const bool have_head=rd(registry,head,sizeof head),have_node=have_head&&rd(head[0],node,sizeof node);
            blogf("portable.shutdown registry 1c10ae0=%llx graphics object 1cab090=%llx pass=%u; registry words: %llx %llx %llx %llx %llx %llx %llx %llx %llx %llx %llx %llx",
                  (unsigned long long)registry,(unsigned long long)graphics,entered(0x279f50),(unsigned long long)head[0],(unsigned long long)head[1],(unsigned long long)head[2],(unsigned long long)head[3],
                  (unsigned long long)head[4],(unsigned long long)head[5],(unsigned long long)head[6],(unsigned long long)head[7],(unsigned long long)head[8],(unsigned long long)head[9],(unsigned long long)head[10],(unsigned long long)head[11]);
            if(have_node){
                char text[14*8+1];for(unsigned i=0;i<14*8;++i){const u8 c=((const u8*)node)[i];text[i]=c>=32&&c<127?(char)c:'.';}text[14*8]=0;
                u64 object[14]={};const bool have_object=rd(node[6],object,sizeof object);
                blogf("portable.shutdown first registry node %llx words: %llx %llx %llx %llx %llx %llx %llx %llx %llx %llx %llx %llx %llx %llx text=\"%s\"",(unsigned long long)head[0],
                      (unsigned long long)node[0],(unsigned long long)node[1],(unsigned long long)node[2],(unsigned long long)node[3],(unsigned long long)node[4],(unsigned long long)node[5],(unsigned long long)node[6],
                      (unsigned long long)node[7],(unsigned long long)node[8],(unsigned long long)node[9],(unsigned long long)node[10],(unsigned long long)node[11],(unsigned long long)node[12],(unsigned long long)node[13],text);
                if(have_object)blogf("portable.shutdown object of the first node (node word 6 = %llx): reference count at +60 = %d",(unsigned long long)node[6],(int)(u32)object[12]);
                /* The name is a string range (begin, end) in the node; print what it points at when it is readable. */
                for(unsigned w=1;w+1<14;++w){
                    if(node[w+1]>node[w]&&node[w+1]-node[w]<=64){char name[65]={};
                        if(rd(node[w],name,(u32)(node[w+1]-node[w]))){bool printable=true;for(u64 i=0;i<node[w+1]-node[w];++i)printable&=(u8)name[i]>=32&&(u8)name[i]<127;
                            if(printable)blogf("portable.shutdown first registry node words %u..%u are a text range: \"%s\"",w,w+1,name);}}}
            }
            /* The first entries by name (the node keeps its name inline in words 2..5) with their object's reference count. */
            if(have_head){u64 at=head[0];
                for(unsigned i=0;i<24&&at&&at!=registry;++i){
                    u64 words[14]={},object[14]={};if(!rd(at,words,sizeof words))break;
                    char name[33]={};memcpy(name,&words[2],32);for(char &c:name)if(c&&((u8)c<32||(u8)c>126))c='?';
                    const bool have_object=rd(words[6],object,sizeof object);
                    blogf("portable.shutdown registry entry %u: \"%s\" object %llx reference count %d",i,name,(unsigned long long)words[6],have_object?(int)(u32)object[12]:-1);
                    at=words[0];}
            }
        }
        if(rva==0xaa4650)st.portableAdvLogoInit=1;
        if(rva==0x88d660||rva==0xaabdb0)st.portableSelector=1;
        if(rva==0xaf3790||rva==0xb16990)st.portableTitleRequest=1;
    }
    const u32 pass=entered(0x279f50);
    if(rva==0x27e3b0){
        u64 c=R64(RCX);w->control=c;st.modeObserved=1;st.modeMain=M32(c);st.modeSub=M32(c+0x38);st.modeMainPhase=M32(c+0x14);st.modeSubPhase=M32(c+0x54);
    } else if(rva==0x27ea60){
        u64 c=R64(RCX);u32 from_main=M32(c),from_sub=M32(c+0x38),to_main=R32(RDX)==7?from_main:R32(RDX),to_sub=R32(R8_);
        if(to_sub==0x34&&to_main<7)to_sub=M32(GUEST_IMAGE_BASE+0x13148d0+56ull*to_main+0x28); /* the main record's first sub mode */
        if(st.modeTransitionCount<FGO_WHOLE_BOOT_MODE_TRANSITIONS)st.modeTransitions[st.modeTransitionCount]={from_main,from_sub,to_main,to_sub,pass};
        ++st.modeTransitionCount;
        w->host.scene(to_main,to_sub);
        blogf("MODE transition main %u sub %u -> main %u sub %u at pass %u (request flags: main %u->%u, sub %u->%u)",from_main,from_sub,to_main,to_sub,pass,
              (u32)M8(c+0x18),(u32)M32(c+0x1c),(u32)M8(c+0x48),(u32)M32(c+0x4c));
        w->host.resources();
    } else if(rva==0xaa50a0){
        if(!st.appErrorRequests++){st.appErrorFirstNumber=R32(RCX);st.appErrorFirstPass=pass;
            blogf("MODE app_error_request(%u) first call at pass %u from %llx: the image asks for its error mode",R32(RCX),pass,rva_or(M64(R64(RSP))));}
    } else if(rva==0x2569a0){
        if(R32(RCX)==920)++st.error920Raised;
        if(R32(RCX)==949)++st.error949Raised;
        if(!st.gameErrorsRaised){st.gameErrorFirstNumber=R32(RCX);st.gameErrorFirstSubNumber=R32(RDX);st.gameErrorFirstPass=pass;st.gameErrorFirstSite=(u32)rva_or(M64(R64(RSP)));}
        if(st.gameErrorsRaised++<16)blogf("ERROR raised by the image: number %u sub %u at pass %u from %llx",R32(RCX),R32(RDX),pass,rva_or(M64(R64(RSP))));
    } else if(rva==0xaac3d0&&!st.startupExitObserved){
        st.startupExitObserved=1;st.startupExitPass=pass;st.startupExitCompletionFlag=M32(GUEST_IMAGE_BASE+0x1f0e120);
        if(w->control){st.startupExitMainChangeRequested=M8(w->control+0x18);st.startupExitRequestedMain=M32(w->control+0x1c);}
        blogf("MODE SYSTEM_STARTUP exit callback at pass %u: task completion flag %u, main change requested %u (main %u)",pass,st.startupExitCompletionFlag,
              st.startupExitMainChangeRequested,st.startupExitRequestedMain);
    }
    if(w->host.arcade&&rva==0x1052320&&!st.creditSourceReadObserved){
        u64 cfg=M64(M64(R64(RCX)+0x50))+0x44;
        st.creditSourceReadObserved=1;st.creditSourceFreePlay=M8(cfg+2);st.creditSourceCoinToCredit=M32(cfg+0x10);
        st.creditSourceCaller=(u32)rva_or(M64(R64(RSP)));
        blogf("SETUP credit configuration first original read: coinToCredit=%u freePlay=%u caller=%x",st.creditSourceCoinToCredit,st.creditSourceFreePlay,st.creditSourceCaller);
    }
    if(w->host.arcade&&rva==0x24f9a0&&rva_or(M64(R64(RSP)))==0xaac46d){
        st.creditExitReadObserved=1;
        st.creditExitFreePlay=M8(R64(RCX)+0xa);st.creditExitCoinToCredit=M32(R64(RCX)+0x18);
        blogf("SETUP original exit credit validation: coinToCredit=%u freePlay=%u; no condition overridden",st.creditExitCoinToCredit,st.creditExitFreePlay);
    }
    if(rva==0xaac2f0&&w->host.arcade){
        u64 task=M64(GUEST_IMAGE_BASE+0x1c7bd08);
        if(task){u32 state=M32(task+0x110),f18=M32(task+0x18),f1c=M32(task+0x1c);
            if(!st.dataTaskObserved||st.dataTaskState!=state||st.dataTaskFlags18!=f18||st.dataTaskFlags1c!=f1c)
                blogf("DATA task 9cf9c0 state110=%u flags18=%u flags1c=%u update9cc2e0=%u scheduler284120=%u pass=%u",state,f18,f1c,entered(0x9cffe0),entered(0x284120),entered(0x279f50));
            st.dataTaskObserved=1;st.dataTaskState=state;st.dataTaskFlags18=f18;st.dataTaskFlags1c=f1c;}
        if(task&&st.dataTaskState==5){
            u32 handle=M32(task+0xc4);u64 registry=M64(GUEST_IMAGE_BASE+0x1f0b5f8);
            if(registry&&handle!=UINT32_MAX&&registry<=UINT64_MAX-(u64)handle*40-24){
                const u64 at=registry+(u64)handle*40;u8 entry[16];
                if(diag_read(at,entry,16)&&diag_read(at+16,entry,8)){
                    u32 flags=M32(at+0x14);
                    if(!st.dataPendingObserved||st.dataPendingHandle!=handle||st.dataPendingFlags!=flags)
                        blogf("DATA state5 CMN_ALL first resource handle=%u flags14=%u completeBit=%u",handle,flags,flags&1);
                    st.dataPendingObserved=1;st.dataPendingHandle=handle;st.dataPendingFlags=flags;
                }
            }
        }
    }
    if(rva==0x822220&&w->host.arcade){
        /* lfs::TaskLfs update: read-only view of the task (+0x84 state, +0x80 result, +0x88 server,
           +0xa4 countdown) and of its client object 0x141c55310 (+0x2c connected, state machine at
           +0x50: state, result). Nothing here is written. */
        u64 task=R64(RCX),client=GUEST_IMAGE_BASE+0x1c55310;
        u32 state=M32(task+0x84),result=M32(task+0x80),cs=M32(client+0x50),cr=M32(client+0x54),connected=M32(client+0x2c);
        bool changed=!st.lfsObserved||st.lfsState!=state||st.lfsResult!=result||st.lfsClientState!=cs||st.lfsClientResult!=cr||st.lfsClientConnected!=connected;
        st.lfsObserved=1;st.lfsState=state;st.lfsResult=result;st.lfsServer=(u32)M8(task+0x88);st.lfsClientState=cs;st.lfsClientResult=cr;st.lfsClientConnected=connected;++st.lfsUpdates;
        if((state==6||state==7)&&!st.lfsFinishedPass)st.lfsFinishedPass=entered(0x279f50);
        if(changed)blogf("NETWORK lfs task 822220 state=%u result=%u server=%u countdown=%d; client state=%u result=%u connected=%u; pass=%u",state,result,st.lfsServer,
                         (int32_t)(u32)M32(task+0xa4),cs,cr,connected,entered(0x279f50));
    }
    if(rva==0xd6ec20&&w->host.arcade) {
        /* Fields and ownership come from d6beb0/d6ec20. Inspect live objects
           through the same memory domain as translated loads; do not invoke
           their virtual methods or change their counters. */
        u64 task=R64(RCX);
        u32 state=M32(task+8);bool changed=!st.startupObserved||st.startupTaskState!=state;
        st.startupTaskState=state;
        st.startupCountdown=M32(task+0x10);
        if(state==3&&!st.startupArmedAtPass)st.startupArmedAtPass=entered(0xd6ec20)+1;
        if(state==3&&(entered(0xd6ec20)&127)==0)
            blogf("STARTUP progress taskPasses=%u mainPasses=%u state=%u",entered(0xd6ec20),entered(0x279f50),state);
        for(u32 i=0;i<9;++i) {
            u64 check=M64(task+0x20+0x10*i);
            if(!check)continue;
            u32 armed=M8(check+8),counter=i==6?M32(check+0x18):M32(check+0x10);
            u32 result=i==0?M8(check+0x14):(i==2||i==5||i==8)?M32(check+0x14):0;
            u32 second=i==5||i==6?M32(check+0x1c):0;
            changed=changed||st.startupCheckArmed[i]!=armed||st.startupCheckState[i]!=counter||st.startupCheckResult[i]!=result||st.startupCheckSecondState[i]!=second;
            st.startupCheckArmed[i]=armed;st.startupCheckState[i]=counter;st.startupCheckResult[i]=result;st.startupCheckSecondState[i]=second;
        }
        if(changed){blogf("STARTUP task d6ec20 state=%u pass=%u networkCountdown=%d",state,entered(0x279f50),(int32_t)st.startupCountdown);
            for(u32 i=0;i<9;++i)blogf("STARTUP check %u armed=%u status=%d detail=%u secondStatus=%d",i,st.startupCheckArmed[i],(int32_t)st.startupCheckState[i],st.startupCheckResult[i],(int32_t)st.startupCheckSecondState[i]);}
        st.startupObserved=1;
    }
    return begins;
}

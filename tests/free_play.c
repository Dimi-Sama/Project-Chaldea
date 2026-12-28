#include "arcade_service.h"
#include "arcade_blocks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* The local credit unit in operator free play: what the owned cabinet service publishes and answers, and what it never does. */
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"free_play check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)
enum { REQ=0xc40, CREDIT=0x3120, RSP=CREDIT+4, CONFIG=CREDIT+0x44, COSTS=CREDIT+0x58, PLAYER=CREDIT+0x7c };
static void put16(uint8_t *p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}
static void put32(uint8_t *p,uint32_t v){put16(p,v);put16(p+2,v>>16);}
static uint32_t get32(const uint8_t *p){return p[0]|p[1]<<8|p[2]<<16|(uint32_t)p[3]<<24;}
static void ask(uint8_t *request,uint32_t number,uint32_t task,uint32_t player,uint32_t cost,uint32_t count){
    memset(request+REQ,0,0x44);put32(request+REQ,number);put32(request+REQ+4,task);put32(request+REQ+8,player);
    put16(request+REQ+0xc,cost);put16(request+REQ+0xe,count);
}
static fgo_status make(uint32_t configured,uint32_t free_play,uint32_t unit,uint32_t players,fgo_arcade_service **out){
    fgo_arcade_local_desc d={0};d.interface_version=1;d.boot_clock=1;d.player_count=players;d.language="";d.game_id="SDEJ";
    d.display_width=1920;d.display_height=1080;d.local_free_play=unit;
    if(configured)d.credit_configuration=(fgo_credit_configuration){1,1,free_play,configured>1?1u:0u};
    return fgo_arcade_local_create(&d,out);
}
int main(void){
    unsigned checks=0;
    uint8_t *request=calloc(1,FGO_ARCADE_REQUEST_BLOCK_BYTES),*state=calloc(1,FGO_ARCADE_STATE_BLOCK_BYTES);
    CHECK(request&&state);
    fgo_arcade_service *s=NULL;fgo_arcade_binding *b=NULL;fgo_arcade_service_stats st;fgo_arcade_binding_stats bs;fgo_arcade_machine m;

    /* the unit exists only with a configured free play */
    CHECK(make(0,0,1,1,&s)==FGO_INVALID);                 /* no credit configuration at all */
    CHECK(make(1,0,1,1,&s)==FGO_INVALID);                 /* configured, free play off: there is no coin model to serve */
    CHECK(make(1,1,2,1,&s)==FGO_INVALID);                 /* not a flag */

    /* free play: published settings, availability, and nothing else */
    CHECK(make(1,1,1,1,&s)==FGO_OK&&fgo_arcade_binding_create(s,NULL,NULL,&b)==FGO_OK);
    CHECK(fgo_arcade_service_machine(s,&m)==FGO_OK&&m.credit_unit==1&&m.credit_configuration.free_play==1);
    memset(state,0,FGO_ARCADE_STATE_BLOCK_BYTES);
    CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(state[CREDIT]==1);                                                  /* unit available */
    CHECK(state[CONFIG+2]==1&&get32(state+CONFIG+0x10)==1);                   /* freePlay, coinToCredit */
    for(unsigned i=1;i<0x44;++i)CHECK(state[CREDIT+i]==0);                    /* no answer, no coin event */
    for(unsigned i=0;i<0x20;++i)CHECK(state[COSTS+i]==0);                     /* no unit cost configured: none published */
    for(unsigned i=0;i<0x30;++i)CHECK(state[PLAYER+i]==0);                    /* no credit, no remainder, for any player */

    /* pay game cost: acknowledged, and the player's credit stays what it was */
    ask(request,1,2,0,0,1);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==1&&state[RSP+4]==1);
    for(unsigned i=0;i<0x30;++i)CHECK(state[PLAYER+i]==0);
    ask(request,2,2,0,0,5);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==2&&state[RSP+4]==1);                              /* five units of cost 0: the largest GP option */
    ask(request,3,2,0,7,99);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==3&&state[RSP+4]==1);                              /* the client's own limits */
    /* the same request again is not a new request */
    CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK&&get32(state+RSP)==3);
    CHECK(fgo_arcade_service_stats_get(s,&st)==FGO_OK&&st.free_play_admissions==3&&st.free_play_refused==0);
    /* out of range: answered as failed, as the client library would have refused them itself */
    ask(request,4,2,1,0,1);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK&&get32(state+RSP)==4&&state[RSP+4]==0);   /* player */
    ask(request,5,2,0,8,1);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK&&get32(state+RSP)==5&&state[RSP+4]==0);   /* cost index */
    ask(request,6,2,0,0,0);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK&&get32(state+RSP)==6&&state[RSP+4]==0);   /* count 0 */
    ask(request,7,2,0,0,100);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK&&get32(state+RSP)==7&&state[RSP+4]==0); /* count 100 */
    CHECK(fgo_arcade_service_stats_get(s,&st)==FGO_OK&&st.free_play_admissions==3&&st.free_play_refused==4);
    /* every other credit task stays unanswered: no coin insertion, no service credit, no bookkeeping */
    for(uint32_t task=0;task<8;++task){ if(task==2)continue;
        ask(request,8+task,task,0,0,1);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
        CHECK(get32(state+RSP)==7);
    }
    CHECK(fgo_arcade_service_stats_get(s,&st)==FGO_OK&&st.free_play_admissions==3&&st.requests_unserved==7);
    CHECK(fgo_arcade_binding_stats_get(b,&bs)==FGO_OK&&bs.requests_unserved==7&&bs.requests_protected==0);
    for(unsigned i=0;i<0x30;++i)CHECK(state[PLAYER+i]==0);
    /* the protected neighbours are untouched: accounting, electronic money, Aime payment (request sections 0xd00, 0xc84, 0xcc0) */
    put32(request+0xd00,1);put32(request+0xc84,1);put32(request+0xcc0,1);
    memset(state+0x3200,0x5a,0x40);memset(state+0x4a10,0x5a,0x40);
    CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    for(unsigned i=0;i<0x40;++i)CHECK(state[0x3200+i]==0x5a&&state[0x4a10+i]==0x5a);
    CHECK(fgo_arcade_service_stats_get(s,&st)==FGO_OK&&st.free_play_admissions==3);
    CHECK(fgo_arcade_binding_stats_get(b,&bs)==FGO_OK&&bs.requests_protected==3);
    fgo_arcade_binding_destroy(b);fgo_arcade_service_destroy(s);

    /* a configured unit cost: gameCosts[0] only */
    memset(request,0,FGO_ARCADE_REQUEST_BLOCK_BYTES);memset(state,0,FGO_ARCADE_STATE_BLOCK_BYTES);
    CHECK(make(2,1,1,1,&s)==FGO_OK&&fgo_arcade_binding_create(s,NULL,NULL,&b)==FGO_OK);
    CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK&&state[CREDIT]==1&&get32(state+COSTS)==1);
    for(unsigned i=4;i<0x20;++i)CHECK(state[COSTS+i]==0);
    for(unsigned i=0;i<0x30;++i)CHECK(state[PLAYER+i]==0);
    fgo_arcade_binding_destroy(b);fgo_arcade_service_destroy(s);
    {   fgo_credit_configuration c={1,1,1,10};CHECK(fgo_credit_configuration_validate(&c)==FGO_INVALID);
        c.game_cost=9;CHECK(fgo_credit_configuration_validate(&c)==FGO_OK);
        c=(fgo_credit_configuration){0,0,0,1};CHECK(fgo_credit_configuration_validate(&c)==FGO_INVALID); }
    /* a unit cost without the unit (LEGACY form) is not published */
    memset(request,0,FGO_ARCADE_REQUEST_BLOCK_BYTES);memset(state,0,FGO_ARCADE_STATE_BLOCK_BYTES);
    CHECK(make(2,1,0,1,&s)==FGO_OK&&fgo_arcade_binding_create(s,NULL,NULL,&b)==FGO_OK);
    CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK&&get32(state+COSTS)==0);
    fgo_arcade_binding_destroy(b);fgo_arcade_service_destroy(s);

    /* configured free play without the unit (the LEGACY form): settings only, no availability, the request unanswered */
    memset(request,0,FGO_ARCADE_REQUEST_BLOCK_BYTES);memset(state,0,FGO_ARCADE_STATE_BLOCK_BYTES);
    CHECK(make(1,1,0,1,&s)==FGO_OK&&fgo_arcade_binding_create(s,NULL,NULL,&b)==FGO_OK);
    CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK&&state[CREDIT]==0&&state[CONFIG+2]==1);
    ask(request,1,2,0,0,1);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==0&&state[RSP+4]==0);
    CHECK(fgo_arcade_service_stats_get(s,&st)==FGO_OK&&st.free_play_admissions==0&&st.free_play_refused==0);
    fgo_arcade_binding_destroy(b);fgo_arcade_service_destroy(s);

    /* unconfigured (LEGACY default): nothing of the credit section is written */
    memset(request,0,FGO_ARCADE_REQUEST_BLOCK_BYTES);memset(state,0xa5,FGO_ARCADE_STATE_BLOCK_BYTES);
    CHECK(make(0,0,0,1,&s)==FGO_OK&&fgo_arcade_binding_create(s,NULL,NULL,&b)==FGO_OK);
    ask(request,1,2,0,0,1);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    for(unsigned i=0;i<0xe0;++i)CHECK(state[CREDIT+i]==0xa5);
    fgo_arcade_binding_destroy(b);fgo_arcade_service_destroy(s);

    free(request);free(state);
    printf("free_play: %u checks passed\n",checks);return 0;
}

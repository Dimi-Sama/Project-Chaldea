#include "arcade_service.h"
#include "arcade_blocks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"play_session check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)
enum { REQ=0xbb8, RSP=0x58, PLAYING=0x58+0x1b0 };
static void put32(uint8_t *p,uint32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}
static uint32_t get32(const uint8_t *p){return p[0]|p[1]<<8|p[2]<<16|(uint32_t)p[3]<<24;}
static void ask(uint8_t *request,uint32_t number,uint32_t task,uint32_t player){
    memset(request+REQ,0,0x38);put32(request+REQ,number);put32(request+REQ+4,task);put32(request+REQ+8,player);
}
static fgo_arcade_service *make(uint32_t session,uint32_t players){
    fgo_arcade_local_desc d={0};d.interface_version=1;d.boot_clock=1;d.player_count=players;d.language="";d.game_id="SDEJ";
    d.display_width=1920;d.display_height=1080;d.local_play_session=session;
    fgo_arcade_service *s=NULL;return fgo_arcade_local_create(&d,&s)?NULL:s;
}
int main(void){
    unsigned checks=0;
    uint8_t *request=calloc(1,FGO_ARCADE_REQUEST_BLOCK_BYTES),*state=calloc(1,FGO_ARCADE_STATE_BLOCK_BYTES);
    CHECK(request&&state);
    /* session lifecycle */
    fgo_arcade_service *s=make(1,1);fgo_arcade_binding *b=NULL;CHECK(s&&fgo_arcade_binding_create(s,NULL,NULL,&b)==FGO_OK);
    CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);CHECK(state[PLAYING]==0);
    ask(request,1,1,0);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==1&&state[RSP+4]==1&&state[PLAYING]==1);      /* begin: answered, playing */
    for(int i=1;i<12;i++)CHECK(state[PLAYING+i]==0);                      /* accounting handle / id words stay zero */
    ask(request,2,1,0);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==2&&state[RSP+4]==0&&state[PLAYING]==1);      /* begin while playing fails */
    ask(request,3,3,0);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==3&&state[RSP+4]==1&&state[PLAYING]==0);      /* end */
    ask(request,4,3,0);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==4&&state[RSP+4]==0);                          /* end while idle fails */
    ask(request,5,1,1);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==5&&state[RSP+4]==0&&state[PLAYING+0xc]==0);   /* player index out of range */
    ask(request,6,2,0);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==5);                                           /* continue (task 2) is not served: no answer */
    fgo_arcade_service_stats st;CHECK(fgo_arcade_service_stats_get(s,&st)==FGO_OK&&st.play_begins==1&&st.play_ends==1&&st.play_refused==3);
    fgo_arcade_binding_destroy(b);fgo_arcade_service_destroy(s);
    /* without the opt-in nothing is served and nothing is written */
    memset(request,0,FGO_ARCADE_REQUEST_BLOCK_BYTES);memset(state,0,FGO_ARCADE_STATE_BLOCK_BYTES);
    s=make(0,1);CHECK(s&&fgo_arcade_binding_create(s,NULL,NULL,&b)==FGO_OK);
    CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    ask(request,1,1,0);CHECK(fgo_arcade_binding_exchange(b,request,state)==FGO_OK);
    CHECK(get32(state+RSP)==0&&state[RSP+4]==0&&state[PLAYING]==0);
    fgo_arcade_binding_destroy(b);fgo_arcade_service_destroy(s);
    free(request);free(state);
    printf("play_session: %u checks passed\n",checks);return 0;
}

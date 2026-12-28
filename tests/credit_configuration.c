#include "arcade_service.h"
#include "arcade_blocks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"credit check %u line%d: %s\n",checks,__LINE__,#x);return 1;}}while(0)
static uint32_t read32(const uint8_t *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
int main(void){
    unsigned checks=0;
    fgo_credit_configuration c={0};
    CHECK(fgo_credit_configuration_validate(NULL)==FGO_INVALID);
    CHECK(fgo_credit_configuration_validate(&c)==FGO_OK); /* unconfigured, no fabricated default */
    c.coin_to_credit=1;CHECK(fgo_credit_configuration_validate(&c)==FGO_INVALID);
    c.version=1;c.coin_to_credit=0;CHECK(fgo_credit_configuration_validate(&c)==FGO_INVALID);
    c.coin_to_credit=3;CHECK(fgo_credit_configuration_validate(&c)==FGO_INVALID);
    c.coin_to_credit=UINT32_MAX;CHECK(fgo_credit_configuration_validate(&c)==FGO_INVALID);
    c.coin_to_credit=1;c.free_play=2;CHECK(fgo_credit_configuration_validate(&c)==FGO_INVALID);
    c.free_play=0;c.version=2;CHECK(fgo_credit_configuration_validate(&c)==FGO_INVALID);
    uint8_t *request=calloc(1,FGO_ARCADE_REQUEST_BLOCK_BYTES),*state=malloc(FGO_ARCADE_STATE_BLOCK_BYTES);
    CHECK(request&&state);
    for(uint32_t ratio=1;ratio<=2;++ratio)for(uint32_t free=0;free<=1;++free){
        fgo_arcade_local_desc d={0};d.interface_version=1;d.boot_clock=1;d.player_count=1;
        d.language="";d.game_id="SDEJ";d.display_width=1920;d.display_height=1080;
        d.credit_configuration=(fgo_credit_configuration){1,ratio,free};
        fgo_arcade_service *service=NULL;fgo_arcade_binding *binding=NULL;
        CHECK(fgo_arcade_local_create(&d,&service)==FGO_OK);
        d.credit_configuration.coin_to_credit=99; /* borrowed caller config is not retained */
        fgo_arcade_machine m={0};CHECK(fgo_arcade_service_machine(service,&m)==FGO_OK&&m.credit_configuration.coin_to_credit==ratio&&m.credit_configuration.free_play==free);
        CHECK(fgo_arcade_binding_create(service,NULL,NULL,&binding)==FGO_OK);
        memset(state,0xa5,FGO_ARCADE_STATE_BLOCK_BYTES);
        CHECK(fgo_arcade_binding_exchange(binding,request,state)==FGO_OK);
        uint8_t *config=state+0x3120+0x44;
        CHECK(config[2]==free&&read32(config+0x10)==ratio&&state[0x4e58]==1);
        /* Original constructor copies56 bytes. Only the two proven configured
           fields may change; counters, availability, other settings stay opaque. */
        for(unsigned i=0;i<56;++i)if(i!=2&&(i<0x10||i>=0x14))CHECK(config[i]==0xa5);
        for(unsigned i=0;i<0x44;++i)CHECK(state[0x3120+i]==0xa5);
        for(unsigned i=0;i<0x7c;++i)CHECK(state[0xa470+i]==0xa5); /* no identity */
        for(unsigned i=0x6110;i<0x6ad0;++i)CHECK(state[i]==0xa5); /* no auth */
        /* Model the ORIGINAL constructor's copy and exact exit predicate;
           no override of the check. This establishes the binding byte contract. */
        uint8_t guest_copy[56];memcpy(guest_copy,config,sizeof guest_copy);
        uint32_t price=read32(guest_copy+0x10);
        CHECK(!(guest_copy[2]==0&&(uint32_t)(price-1)>1));
        CHECK(fgo_arcade_binding_exchange(binding,request,state)==FGO_OK&&read32(config+0x10)==ratio);
        CHECK(fgo_arcade_binding_destroy(binding)==FGO_OK&&fgo_arcade_service_destroy(service)==FGO_OK);
        CHECK(fgo_arcade_local_create(&d,&service)==FGO_INVALID); /* invalid explicit config never becomes ready */
    }
    free(request);free(state);printf("PASS: %u owned credit configuration checks; exact startup fields only, no counters/identity/auth mutation\n",checks);return 0;
}

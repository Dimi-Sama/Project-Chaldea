#include "network_state.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"network state line%d\n",__LINE__);return 1;}}while(0)
int main(void){
    fgo_network_state s={0};fgo_network_state_desc d={FGO_NETWORK_STATE_VERSION,FGO_NETWORK_OFFLINE,NULL};const char *route=NULL;
    CHECK(fgo_network_state_configure(&d,&s)==FGO_OK&&s.configuration_ready&&!s.lan_available&&!s.wan_available);
    CHECK(fgo_network_state_route(&s,&route)==FGO_UNAVAILABLE);
    uint64_t socket=3;int32_t error=0;
    CHECK(fgo_network_state_offline_datagram(&s,2,2,0,&socket,&error)==FGO_OK&&socket==UINT64_MAX&&error==10050&&!s.lan_available&&!s.wan_available);
    socket=3;error=7;CHECK(fgo_network_state_offline_datagram(&s,2,1,0,&socket,&error)==FGO_UNAVAILABLE&&socket==3&&error==7);
    CHECK(fgo_network_state_offline_stream(&s,2,2,0,&socket,&error)==FGO_UNAVAILABLE&&fgo_network_state_offline_stream(&s,23,1,0,&socket,&error)==FGO_UNAVAILABLE&&
          fgo_network_state_offline_stream(&s,2,1,17,&socket,&error)==FGO_UNAVAILABLE&&socket==3&&error==7);
    CHECK(fgo_network_state_offline_stream(&s,2,1,0,&socket,&error)==FGO_OK&&socket==UINT64_MAX&&error==10050);
    socket=3;error=7;CHECK(fgo_network_state_offline_stream(&s,2,1,6,&socket,&error)==FGO_OK&&socket==UINT64_MAX&&error==10050&&!s.lan_available&&!s.wan_available);
    socket=3;error=7;
    d.local_title_route="fgo.local.v1";CHECK(fgo_network_state_configure(&d,&s)==FGO_OK&&fgo_network_state_route(&s,&route)==FGO_OK&&!strcmp(route,"fgo.local.v1")&&!s.wan_available);
    d.mode=FGO_NETWORK_VIRTUAL_CONFIGURED;CHECK(fgo_network_state_configure(&d,&s)==FGO_OK&&!s.lan_available&&!s.wan_available);
    CHECK(fgo_network_state_offline_datagram(&s,2,2,0,&socket,&error)==FGO_UNAVAILABLE&&socket==3&&error==7);
    CHECK(fgo_network_state_offline_stream(&s,2,1,0,&socket,&error)==FGO_UNAVAILABLE&&socket==3&&error==7);
    fgo_network_state before=s;d.local_title_route="https://remote";CHECK(fgo_network_state_configure(&d,&s)==FGO_INVALID&&!memcmp(&s,&before,sizeof s));
    d.local_title_route="../escape";CHECK(fgo_network_state_configure(&d,&s)==FGO_INVALID);d.mode=2;CHECK(fgo_network_state_configure(&d,&s)==FGO_INVALID);
    /* The cabinet's LAN interface on the in-process segment: a private host address, never a WAN statement. */
    fgo_network_state_desc v={FGO_NETWORK_STATE_VERSION,FGO_NETWORK_VIRTUAL_CONFIGURED,NULL,{192,168,92,11},24};
    static const uint8_t address[4]={192,168,92,11},mask[4]={255,255,255,0},none[4]={0,0,0,0};
    CHECK(fgo_network_state_configure(&v,&s)==FGO_OK&&s.lan_available&&!s.wan_available&&s.lan_prefix_bits==24&&!s.lan_dhcp&&
          !memcmp(s.lan_address,address,4)&&!memcmp(s.lan_mask,mask,4)&&!memcmp(s.lan_gateway,none,4)&&
          !memcmp(s.lan_primary_dns,none,4)&&!memcmp(s.lan_secondary_dns,none,4));
    /* A segment needs sockets from the virtual LAN, not the offline answers. */
    socket=3;error=7;CHECK(fgo_network_state_offline_datagram(&s,2,2,0,&socket,&error)==FGO_UNAVAILABLE&&
          fgo_network_state_offline_stream(&s,2,1,0,&socket,&error)==FGO_UNAVAILABLE&&socket==3&&error==7);
    before=s;
    v.mode=FGO_NETWORK_OFFLINE;CHECK(fgo_network_state_configure(&v,&s)==FGO_INVALID&&!memcmp(&s,&before,sizeof s)); /* offline has no interface */
    v.mode=FGO_NETWORK_VIRTUAL_CONFIGURED;
    static const struct{uint8_t a[4];uint32_t prefix;}refused[]={
        {{8,8,8,8},24},{{192,169,1,1},24},{{172,32,0,1},16},{{172,15,0,1},16},{{127,0,0,1},8},{{169,254,1,1},16},
        {{192,168,92,0},24},{{192,168,92,255},24},{{192,168,92,11},31},{{192,168,92,11},32},{{10,0,0,1},7},{{192,168,92,11},0},{{0,0,0,0},24}};
    for(unsigned i=0;i<sizeof refused/sizeof refused[0];++i){memcpy(v.lan_address,refused[i].a,4);v.lan_prefix_bits=refused[i].prefix;
        CHECK(fgo_network_state_configure(&v,&s)==FGO_INVALID&&!memcmp(&s,&before,sizeof s));}
    static const struct{uint8_t a[4];uint32_t prefix;uint8_t mask[4];}taken[]={
        {{10,1,2,3},8,{255,0,0,0}},{{172,16,5,9},12,{255,240,0,0}},{{172,31,255,254},16,{255,255,0,0}},{{192,168,0,2},30,{255,255,255,252}}};
    for(unsigned i=0;i<sizeof taken/sizeof taken[0];++i){memcpy(v.lan_address,taken[i].a,4);v.lan_prefix_bits=taken[i].prefix;
        CHECK(fgo_network_state_configure(&v,&s)==FGO_OK&&s.lan_available&&!s.wan_available&&!memcmp(s.lan_mask,taken[i].mask,4));}
    uint8_t parsed[4]={9,9,9,9};uint32_t prefix=99;
    CHECK(fgo_network_state_parse_lan("192.168.92.11/24",parsed,&prefix)==FGO_OK&&!memcmp(parsed,address,4)&&prefix==24);
    CHECK(fgo_network_state_parse_lan("10.0.0.1/8",parsed,&prefix)==FGO_OK&&parsed[0]==10&&parsed[3]==1&&prefix==8);
    static const char *const malformed[]={"","192.168.92.11","192.168.92/24","192.168.92.11/","192.168.92.11/33","192.168.92.256/24",
        "192.168.092.11/24","192.168.92.11/24 "," 192.168.92.11/24","192.168.92.11/24x","1921.168.92.11/24","192.168.92.11/024","a.b.c.d/e","192.168..11/24"};
    parsed[0]=9;prefix=99;
    for(unsigned i=0;i<sizeof malformed/sizeof malformed[0];++i)CHECK(fgo_network_state_parse_lan(malformed[i],parsed,&prefix)==FGO_INVALID&&parsed[0]==9&&prefix==99);
    CHECK(fgo_network_state_parse_lan(NULL,parsed,&prefix)==FGO_INVALID);
    puts("PASS owned offline/virtual network configuration, LAN interface rules and direct local routing; no auth/transport");return 0;
}

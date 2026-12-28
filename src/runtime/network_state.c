#include "network_state.h"
#include <string.h>
/* A LAN interface of the virtual segment: a host address of a private IPv4 range
   (10/8, 172.16/12, 192.168/16) with a prefix that leaves a host part, and that host part
   neither all zeros nor all ones. Nothing else can be configured as "the cabinet's LAN". */
static int lan_valid(const uint8_t a[4],uint32_t prefix){
    if(prefix<8||prefix>30)return 0;
    if(!(a[0]==10||(a[0]==172&&a[1]>=16&&a[1]<=31)||(a[0]==192&&a[1]==168)))return 0;
    uint32_t v=(uint32_t)a[0]<<24|(uint32_t)a[1]<<16|(uint32_t)a[2]<<8|a[3],host=~(prefix==32?0xffffffffu:0xffffffffu<<(32-prefix));
    return (v&host)!=0&&(v&host)!=host;
}
fgo_status fgo_network_state_configure(const fgo_network_state_desc *d,fgo_network_state *out){
    if(!d||!out||d->version!=FGO_NETWORK_STATE_VERSION||d->mode>FGO_NETWORK_VIRTUAL_CONFIGURED)return FGO_INVALID;
    fgo_network_state s={0};s.version=FGO_NETWORK_STATE_VERSION;s.mode=d->mode;
    if(d->local_title_route){size_t i=0;for(;i<FGO_NETWORK_LOCAL_ROUTE_BYTES&&d->local_title_route[i];++i){
        unsigned char c=(unsigned char)d->local_title_route[i];if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-'))return FGO_INVALID;s.local_title_route[i]=(char)c;}
        if(i==FGO_NETWORK_LOCAL_ROUTE_BYTES)return FGO_INVALID;
    }
    static const uint8_t none[4]={0,0,0,0};
    int lan=d->lan_prefix_bits||memcmp(d->lan_address,none,4);
    if(lan){
        if(d->mode!=FGO_NETWORK_VIRTUAL_CONFIGURED||!lan_valid(d->lan_address,d->lan_prefix_bits))return FGO_INVALID;
        uint32_t mask=0xffffffffu<<(32-d->lan_prefix_bits);
        memcpy(s.lan_address,d->lan_address,4);s.lan_prefix_bits=d->lan_prefix_bits;
        s.lan_mask[0]=(uint8_t)(mask>>24);s.lan_mask[1]=(uint8_t)(mask>>16);s.lan_mask[2]=(uint8_t)(mask>>8);s.lan_mask[3]=(uint8_t)mask;
        s.lan_available=1; /* the in-process segment; never an Internet or ALLNet statement */
    }
    s.configuration_ready=1; /* Validated local configuration, not a network test result. */
    *out=s;return FGO_OK;
}
fgo_status fgo_network_state_parse_lan(const char *text,uint8_t address[4],uint32_t *prefix_bits){
    if(!text||!address||!prefix_bits)return FGO_INVALID;
    uint32_t part[5];const char *p=text;
    for(int i=0;i<5;++i){
        if(*p<'0'||*p>'9')return FGO_INVALID;
        uint32_t v=0;int digits=0;
        while(*p>='0'&&*p<='9'){v=v*10+(uint32_t)(*p-'0');if(++digits>3)return FGO_INVALID;++p;}
        if(digits>1&&p[-digits]=='0')return FGO_INVALID; /* no leading zeros: one spelling per value */
        part[i]=v;
        if(i<4&&v>255)return FGO_INVALID;
        if(*p!=(i<3?'.':i==3?'/':'\0'))return FGO_INVALID;
        if(i<4)++p;
    }
    if(part[4]>32)return FGO_INVALID;
    for(int i=0;i<4;++i)address[i]=(uint8_t)part[i];
    *prefix_bits=part[4];return FGO_OK;
}
fgo_status fgo_network_state_route(const fgo_network_state *s,const char **out){
    if(!s||!out||s->version!=FGO_NETWORK_STATE_VERSION||!s->configuration_ready)return FGO_INVALID;
    if(!s->local_title_route[0])return FGO_UNAVAILABLE;
    *out=s->local_title_route;return FGO_OK;
}
fgo_status fgo_network_state_offline_datagram(const fgo_network_state *s,int32_t family,int32_t type,int32_t protocol,uint64_t *value,int32_t *error){
    if(!s||!value||!error||s->version!=FGO_NETWORK_STATE_VERSION||!s->configuration_ready)return FGO_INVALID;
    if(s->mode!=FGO_NETWORK_OFFLINE||family!=2||type!=2||protocol!=0)return FGO_UNAVAILABLE;
    *value=UINT64_MAX;*error=10050;return FGO_OK;
}
fgo_status fgo_network_state_offline_stream(const fgo_network_state *s,int32_t family,int32_t type,int32_t protocol,uint64_t *value,int32_t *error){
    if(!s||!value||!error||s->version!=FGO_NETWORK_STATE_VERSION||!s->configuration_ready)return FGO_INVALID;
    if(s->mode!=FGO_NETWORK_OFFLINE||family!=2||type!=1||(protocol!=0&&protocol!=6))return FGO_UNAVAILABLE;
    *value=UINT64_MAX;*error=10050;return FGO_OK;
}

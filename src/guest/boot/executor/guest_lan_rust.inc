/* The image's socket calls on the virtual LAN in Rust (guest_lan.h). Included by whole_boot.cpp instead of guest_lan.inc. */
#include "guest_lan.h"
template<unsigned Call> static void lan_call(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);const char *refused=nullptr;
    const uint32_t r=fgo_guest_lan_call(Call,s,lan,&portable_offline_wsa_error,&refused);
    if(r==FGO_GUEST_LAN_STOP)portable_unavailable(t,s);
    if(r==FGO_GUEST_LAN_REFUSED)lan_refuse(t,s,refused,portable_offline_wsa_error,Call==FGO_GUEST_LAN_ACCEPT);
}
static constexpr adapter portable_lan_bind=lan_call<FGO_GUEST_LAN_BIND>,portable_lan_listen=lan_call<FGO_GUEST_LAN_LISTEN>,
    portable_lan_accept=lan_call<FGO_GUEST_LAN_ACCEPT>,portable_lan_connect=lan_call<FGO_GUEST_LAN_CONNECT>,
    portable_lan_send=lan_call<FGO_GUEST_LAN_SEND>,portable_lan_receive=lan_call<FGO_GUEST_LAN_RECEIVE>,
    portable_lan_send_to=lan_call<FGO_GUEST_LAN_SEND_TO>,portable_lan_receive_from=lan_call<FGO_GUEST_LAN_RECEIVE_FROM>,
    portable_lan_select=lan_call<FGO_GUEST_LAN_SELECT>,portable_lan_option_set=lan_call<FGO_GUEST_LAN_OPTION_SET>,
    portable_lan_option_get=lan_call<FGO_GUEST_LAN_OPTION_GET>,portable_lan_local_name=lan_call<FGO_GUEST_LAN_LOCAL_NAME>,
    portable_lan_peer_name=lan_call<FGO_GUEST_LAN_PEER_NAME>,portable_lan_shutdown=lan_call<FGO_GUEST_LAN_SHUTDOWN>,
    portable_lan_close=lan_call<FGO_GUEST_LAN_CLOSE>,portable_lan_ioctl=lan_call<FGO_GUEST_LAN_IOCTL>;

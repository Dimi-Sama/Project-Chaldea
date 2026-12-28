#ifndef FGO_NETWORK_STATE_H
#define FGO_NETWORK_STATE_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Ordinary configuration only. No ALLNet result, credentials, provisioning,
   host sockets/DNS/probes or assertion of Internet reachability. Owned local endpoint
   names select direct TitleService dispatch; they are not authenticated URIs.

   VIRTUAL_CONFIGURED may name one LAN interface: the cabinet's address on an in-process
   virtual segment (virtual_lan.h). It is a private address chosen by the set-up, with no
   gateway and no name server: the segment has no route out of the process, so
   wan_available stays 0 in every mode. */
enum { FGO_NETWORK_STATE_VERSION=2,FGO_NETWORK_OFFLINE=0,FGO_NETWORK_VIRTUAL_CONFIGURED=1,
       FGO_NETWORK_LOCAL_ROUTE_BYTES=64 };
typedef struct { uint32_t version,mode; const char *local_title_route;
                 /* Optional, VIRTUAL_CONFIGURED only: address a.b.c.d in that order and its
                    prefix length. prefix 0 with a zero address: no LAN interface. */
                 uint8_t lan_address[4]; uint32_t lan_prefix_bits; } fgo_network_state_desc;
typedef struct { uint32_t version,mode,configuration_ready,lan_available,wan_available;
                char local_title_route[FGO_NETWORK_LOCAL_ROUTE_BYTES];
                /* Set with lan_available: bytes in address order. Gateway and name servers
                   are zero (none), dhcp is 0 (the address is static set-up). */
                uint8_t lan_address[4],lan_mask[4],lan_gateway[4],lan_primary_dns[4],lan_secondary_dns[4];
                uint32_t lan_prefix_bits,lan_dhcp; } fgo_network_state;
fgo_status fgo_network_state_configure(const fgo_network_state_desc *,fgo_network_state *);
/* "a.b.c.d/n" -> address and prefix for a desc. Strict decimal text; FGO_INVALID for
   anything else. The range rules are checked by configure, not here. */
fgo_status fgo_network_state_parse_lan(const char *text,uint8_t address[4],uint32_t *prefix_bits);
/* An explicit configuration route may exist offline. Unknown routes fail at
   the TitleService registry; there is no transport fallback. */
fgo_status fgo_network_state_route(const fgo_network_state *,const char **);
/* Reached IPv4 UDP creation on an explicitly OFFLINE environment. Supplies
   INVALID_SOCKET and WSAENETDOWN without allocating a host/virtual endpoint.
   Other profiles/parameters remain unsupported; no general socket ABI here. */
fgo_status fgo_network_state_offline_datagram(const fgo_network_state *,int32_t family,int32_t type,int32_t protocol,uint64_t *socket_value,int32_t *error);
/* The same answer for IPv4 TCP creation (type 1, protocol 0 or 6) on an OFFLINE environment:
   INVALID_SOCKET and WSAENETDOWN, no endpoint. Reached by the game's LAN file service when
   the cabinet is a main unit (listener) and by its clients. */
fgo_status fgo_network_state_offline_stream(const fgo_network_state *,int32_t family,int32_t type,int32_t protocol,uint64_t *socket_value,int32_t *error);
#ifdef __cplusplus
}
#endif
#endif

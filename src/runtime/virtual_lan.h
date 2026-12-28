#ifndef FGO_VIRTUAL_LAN_H
#define FGO_VIRTUAL_LAN_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif
/* An in-process IPv4 LAN segment for the standalone build.

       guest socket calls -> guest binding -> fgo_virtual_lan -> endpoints of this process

   The segment has nodes (hosts). A node has one address on the segment's subnet and its
   own loopback. Sockets are datagram or stream endpoints created on a node; bytes move
   only between endpoints of the same fgo_virtual_lan object, and only because one of them
   sent them. No host socket, name lookup, process, file or device is used, and nothing
   leaves the process: there is no gateway, so an address outside the subnet is
   unreachable.

   Scope: the socket behaviour the game's LAN file service uses: blocking IPv4 UDP and TCP sockets polled through select with
   a zero timeout, broadcast discovery, bind/listen/accept/connect, send/recv,
   sendto/recvfrom, the four socket options it sets or reads, peer and local names, close
   and shutdown. The blocking and non-blocking paths of every wait are implemented because
   the same calls can wait; nothing else of a general socket layer is.

   Results follow the convention of the calls the guest makes: a count or 0 on success,
   -1 on failure with *error set to the system's error number (the FGO_VLAN_E* values are
   the Winsock numbers). *error is written only on failure. A socket value is never 0 and
   never FGO_VLAN_INVALID_SOCKET; values are not reused during the life of the object.

   Threads: every call may be made from any thread. One lock serialises the object; a
   waiting call releases it. fgo_virtual_lan_interrupt makes every current and later wait
   fail with FGO_VLAN_EINTR (cooperative stop); destroy must not race other calls. */
enum { FGO_VIRTUAL_LAN_VERSION=1,FGO_VLAN_NODES=8,FGO_VLAN_SOCKETS=128,FGO_VLAN_BACKLOG=256,
       FGO_VLAN_DATAGRAM_BYTES=65507,FGO_VLAN_DATAGRAM_QUEUE=64,FGO_VLAN_BUFFER_DEFAULT=65536,
       FGO_VLAN_BUFFER_LIMIT=1<<20,FGO_VLAN_EPHEMERAL_FIRST=49152,FGO_VLAN_TRACE_BYTES=32 };
enum { FGO_VLAN_STREAM=1,FGO_VLAN_DATAGRAM=2 };
enum { FGO_VLAN_SHUT_RECEIVE=0,FGO_VLAN_SHUT_SEND=1,FGO_VLAN_SHUT_BOTH=2 };
/* Socket-level options (level 0xffff) by the system's own numbers. */
enum { FGO_VLAN_LEVEL_SOCKET=0xffff,FGO_VLAN_OPT_KEEPALIVE=0x8,FGO_VLAN_OPT_BROADCAST=0x20,
       FGO_VLAN_OPT_SEND_BUFFER=0x1001,FGO_VLAN_OPT_RECEIVE_BUFFER=0x1002 };
enum { FGO_VLAN_EINTR=10004,FGO_VLAN_EACCES=10013,FGO_VLAN_EINVAL=10022,FGO_VLAN_EMFILE=10024,
       FGO_VLAN_EWOULDBLOCK=10035,FGO_VLAN_ENOTSOCK=10038,FGO_VLAN_EMSGSIZE=10040,
       FGO_VLAN_ENOPROTOOPT=10042,FGO_VLAN_EPROTONOSUPPORT=10043,FGO_VLAN_ESOCKTNOSUPPORT=10044,
       FGO_VLAN_EOPNOTSUPP=10045,FGO_VLAN_EAFNOSUPPORT=10047,FGO_VLAN_EADDRINUSE=10048,
       FGO_VLAN_EADDRNOTAVAIL=10049,FGO_VLAN_ENETUNREACH=10051,FGO_VLAN_ECONNRESET=10054,
       FGO_VLAN_EISCONN=10056,FGO_VLAN_ENOTCONN=10057,FGO_VLAN_ESHUTDOWN=10058,
       FGO_VLAN_ECONNREFUSED=10061,FGO_VLAN_EHOSTUNREACH=10065 };
#define FGO_VLAN_INVALID_SOCKET UINT64_MAX
#define FGO_VLAN_WAIT_FOREVER UINT64_MAX
typedef struct fgo_virtual_lan fgo_virtual_lan;
/* Address bytes in address order (a.b.c.d), port in host order. */
typedef struct { uint8_t address[4]; uint16_t port; } fgo_vlan_endpoint;

/* Evidence of what moved. One event per call that changed something; data holds the first
   bytes of a payload. The callback runs under the object's lock: it must not call back. */
enum { FGO_VLAN_EVENT_SOCKET=1,FGO_VLAN_EVENT_BIND,FGO_VLAN_EVENT_LISTEN,FGO_VLAN_EVENT_CONNECT,
       FGO_VLAN_EVENT_ACCEPT,FGO_VLAN_EVENT_SEND,FGO_VLAN_EVENT_RECEIVE,FGO_VLAN_EVENT_DATAGRAM_SENT,
       FGO_VLAN_EVENT_DATAGRAM_DELIVERED,FGO_VLAN_EVENT_DATAGRAM_DROPPED,FGO_VLAN_EVENT_DATAGRAM_RECEIVED,
       FGO_VLAN_EVENT_SHUTDOWN,FGO_VLAN_EVENT_CLOSE,FGO_VLAN_EVENT_OPTION };
typedef struct {
    uint32_t kind,node,type; uint64_t socket,other_socket; /* other: accepted socket, or receiver of a delivery */
    fgo_vlan_endpoint local,remote; int32_t result,error; uint32_t bytes,data_bytes;
    uint8_t data[FGO_VLAN_TRACE_BYTES];
} fgo_vlan_event;
typedef void (*fgo_vlan_trace_fn)(void *user,const fgo_vlan_event *event);

typedef struct {
    uint32_t version;
    uint8_t network[4]; uint32_t prefix_bits; /* the subnet, e.g. 192.168.92.0 / 24 */
    fgo_vlan_trace_fn trace; void *trace_user;
} fgo_virtual_lan_desc;
typedef struct {
    uint32_t nodes,sockets_live,sockets_peak;
    uint64_t sockets_created,sockets_closed,sockets_failed;
    uint64_t datagrams_sent,datagrams_delivered,datagrams_broadcast,datagrams_unclaimed,datagrams_overflowed,datagrams_received;
    uint64_t datagram_bytes_delivered;
    uint64_t streams_listening,streams_connected,streams_refused,streams_accepted;
    uint64_t stream_bytes_sent,stream_bytes_received;
    uint64_t waits,waits_timed_out,waits_interrupted,polls;
} fgo_virtual_lan_stats;

fgo_status fgo_virtual_lan_create(const fgo_virtual_lan_desc *,fgo_virtual_lan **);
/* Releases every remaining socket and queued byte. leaked: sockets still open (may be NULL). */
fgo_status fgo_virtual_lan_destroy(fgo_virtual_lan *,uint32_t *leaked);
/* A host on the segment. The address must lie in the subnet, be a host address and be free. */
fgo_status fgo_virtual_lan_node_add(fgo_virtual_lan *,const uint8_t address[4],uint32_t *node);
fgo_status fgo_virtual_lan_stats_get(fgo_virtual_lan *,fgo_virtual_lan_stats *);
void fgo_virtual_lan_interrupt(fgo_virtual_lan *);

/* family 2 only; type STREAM (protocol 0 or 6) or DATAGRAM (protocol 0 or 17). */
uint64_t fgo_vlan_socket(fgo_virtual_lan *,uint32_t node,int32_t family,int32_t type,int32_t protocol,int32_t *error);
int32_t fgo_vlan_close(fgo_virtual_lan *,uint64_t socket,int32_t *error);
/* Address 0.0.0.0 (any), 127.x.y.z or the node's own; port 0 takes a free one. */
int32_t fgo_vlan_bind(fgo_virtual_lan *,uint64_t socket,const fgo_vlan_endpoint *local,int32_t *error);
int32_t fgo_vlan_listen(fgo_virtual_lan *,uint64_t socket,int32_t backlog,int32_t *error);
/* The connection is complete on return: a listener's queue holds it until accept. */
int32_t fgo_vlan_connect(fgo_virtual_lan *,uint64_t socket,const fgo_vlan_endpoint *remote,int32_t *error);
/* Waits for a queued connection (a non-blocking socket: FGO_VLAN_EWOULDBLOCK). */
uint64_t fgo_vlan_accept(fgo_virtual_lan *,uint64_t socket,fgo_vlan_endpoint *remote,int32_t *error);
/* Stream. A blocking socket returns when every byte is queued at the peer. */
int32_t fgo_vlan_send(fgo_virtual_lan *,uint64_t socket,const void *data,int32_t bytes,int32_t *error);
/* Stream: up to capacity bytes; 0 once the peer has finished sending. Datagram: one datagram. */
int32_t fgo_vlan_receive(fgo_virtual_lan *,uint64_t socket,void *out,int32_t capacity,int32_t *error);
int32_t fgo_vlan_send_to(fgo_virtual_lan *,uint64_t socket,const void *data,int32_t bytes,const fgo_vlan_endpoint *remote,int32_t *error);
int32_t fgo_vlan_receive_from(fgo_virtual_lan *,uint64_t socket,void *out,int32_t capacity,fgo_vlan_endpoint *remote,int32_t *error);
/* Readiness of the two sets, as the system's select reports it: readable = a receive or
   accept would not wait (data, a datagram, a queued connection, or the end of the stream);
   writable = a send would not wait. Each array is compacted to its ready sockets and its
   count updated; the sum is returned. timeout_ns 0 polls. */
int32_t fgo_vlan_select(fgo_virtual_lan *,uint64_t *readable,uint32_t *readable_count,uint64_t *writable,uint32_t *writable_count,uint64_t timeout_ns,int32_t *error);
int32_t fgo_vlan_option_set(fgo_virtual_lan *,uint64_t socket,int32_t level,int32_t option,uint32_t value,int32_t *error);
int32_t fgo_vlan_option_get(fgo_virtual_lan *,uint64_t socket,int32_t level,int32_t option,uint32_t *value,int32_t *error);
/* Keep-alive probe timing of a stream. Recorded and reported back; a peer of this
   process cannot vanish without closing, so no probe is ever sent. */
int32_t fgo_vlan_keepalive_set(fgo_virtual_lan *,uint64_t socket,uint32_t enabled,uint32_t idle_ms,uint32_t interval_ms,int32_t *error);
int32_t fgo_vlan_nonblocking_set(fgo_virtual_lan *,uint64_t socket,uint32_t enabled,int32_t *error);
int32_t fgo_vlan_local_name(fgo_virtual_lan *,uint64_t socket,fgo_vlan_endpoint *out,int32_t *error);
int32_t fgo_vlan_peer_name(fgo_virtual_lan *,uint64_t socket,fgo_vlan_endpoint *out,int32_t *error);
int32_t fgo_vlan_shutdown(fgo_virtual_lan *,uint64_t socket,int32_t how,int32_t *error);
#ifdef __cplusplus
}
#endif
#endif

#include "virtual_lan.h"
#include <stdlib.h>
#include <string.h>

/* ---- one lock and one "something changed" condition per segment ---- */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef struct { SRWLOCK lock; CONDITION_VARIABLE changed; } vl_sync;
static void sync_init(vl_sync *s) { InitializeSRWLock(&s->lock); InitializeConditionVariable(&s->changed); }
static void sync_free(vl_sync *s) { (void)s; }
static void sync_lock(vl_sync *s) { AcquireSRWLockExclusive(&s->lock); }
static void sync_unlock(vl_sync *s) { ReleaseSRWLockExclusive(&s->lock); }
static void sync_wake(vl_sync *s) { WakeAllConditionVariable(&s->changed); }
static void sync_wait(vl_sync *s,uint64_t ns) {
    uint64_t ms=ns==UINT64_MAX?INFINITE:(ns+999999)/1000000;
    SleepConditionVariableSRW(&s->changed,&s->lock,ns==UINT64_MAX?INFINITE:(DWORD)(ms>0x7fffffff?0x7fffffff:ms),0);
}
static uint64_t now_ns(void) {
    LARGE_INTEGER c,f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f);
    return (uint64_t)(c.QuadPart/f.QuadPart)*1000000000ull+(uint64_t)(c.QuadPart%f.QuadPart)*1000000000ull/(uint64_t)f.QuadPart;
}
#else
#include <pthread.h>
#include <time.h>
typedef struct { pthread_mutex_t lock; pthread_cond_t changed; } vl_sync;
static void sync_init(vl_sync *s) {
    pthread_condattr_t a; pthread_condattr_init(&a); pthread_condattr_setclock(&a,CLOCK_MONOTONIC);
    pthread_mutex_init(&s->lock,NULL); pthread_cond_init(&s->changed,&a); pthread_condattr_destroy(&a);
}
static void sync_free(vl_sync *s) { pthread_cond_destroy(&s->changed); pthread_mutex_destroy(&s->lock); }
static void sync_lock(vl_sync *s) { pthread_mutex_lock(&s->lock); }
static void sync_unlock(vl_sync *s) { pthread_mutex_unlock(&s->lock); }
static void sync_wake(vl_sync *s) { pthread_cond_broadcast(&s->changed); }
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000000000ull+(uint64_t)t.tv_nsec; }
static void sync_wait(vl_sync *s,uint64_t ns) {
    if(ns==UINT64_MAX) { pthread_cond_wait(&s->changed,&s->lock); return; }
    uint64_t at=now_ns()+ns; struct timespec t={(time_t)(at/1000000000ull),(long)(at%1000000000ull)};
    pthread_cond_timedwait(&s->changed,&s->lock,&t);
}
#endif

typedef struct { uint8_t *data; uint32_t bytes; fgo_vlan_endpoint from; } datagram;
typedef struct {
    uint64_t handle;                 /* 0: free slot */
    uint32_t node,type;
    uint32_t bound,any_address,listening,connected,accepted,nonblocking;
    uint32_t broadcast,keepalive,keepalive_idle_ms,keepalive_interval_ms,send_buffer,receive_buffer;
    uint32_t peer_finished,reset,send_shut,receive_shut;
    fgo_vlan_endpoint local,remote;
    int32_t peer;                    /* slot of the connected stream peer; -1 none or gone */
    int32_t listener;                /* slot of the listener whose queue still holds this connection; -1 */
    uint8_t *stream; uint32_t stream_bytes,stream_capacity;
    datagram queue[FGO_VLAN_DATAGRAM_QUEUE]; uint32_t queue_first,queue_count,queue_bytes;
    int32_t *pending; uint32_t pending_count,backlog;
} vsocket;
struct fgo_virtual_lan {
    vl_sync sync; fgo_virtual_lan_desc desc; uint32_t network,mask;
    uint8_t node_address[FGO_VLAN_NODES][4]; uint16_t node_port[FGO_VLAN_NODES]; uint32_t node_count;
    vsocket sockets[FGO_VLAN_SOCKETS]; uint64_t next_handle; uint32_t interrupted;
    fgo_virtual_lan_stats stats;
};
typedef fgo_virtual_lan lan_t;

static uint32_t address32(const uint8_t a[4]) { return (uint32_t)a[0]<<24|(uint32_t)a[1]<<16|(uint32_t)a[2]<<8|a[3]; }
static int is_any(const uint8_t a[4]) { return !(a[0]|a[1]|a[2]|a[3]); }
static int fail(int32_t *error,int32_t code) { if(error) *error=code; return -1; }
static vsocket *find(lan_t *l,uint64_t handle) {
    if(!handle||handle==FGO_VLAN_INVALID_SOCKET) return NULL;
    for(uint32_t i=0;i<FGO_VLAN_SOCKETS;i++) if(l->sockets[i].handle==handle) return &l->sockets[i];
    return NULL;
}
static int32_t slot_of(lan_t *l,const vsocket *s) { return (int32_t)(s-l->sockets); }
static void trace(lan_t *l,uint32_t kind,const vsocket *s,uint64_t other,const fgo_vlan_endpoint *remote,int32_t result,int32_t error,const void *data,uint32_t bytes) {
    if(!l->desc.trace) return;
    fgo_vlan_event e; memset(&e,0,sizeof e);
    e.kind=kind; e.other_socket=other; e.result=result; e.error=error; e.bytes=bytes;
    if(s) { e.node=s->node; e.type=s->type; e.socket=s->handle; e.local=s->local; e.remote=s->remote; }
    if(remote) e.remote=*remote;
    if(data&&bytes) { e.data_bytes=bytes<FGO_VLAN_TRACE_BYTES?bytes:FGO_VLAN_TRACE_BYTES; memcpy(e.data,data,e.data_bytes); }
    l->desc.trace(l->desc.trace_user,&e);
}
/* 1: something changed, look again. 0: the deadline passed. -1: interrupted. */
static int wait_change(lan_t *l,uint64_t deadline,int *counted) {
    if(l->interrupted) { l->stats.waits_interrupted++; return -1; }
    if(!*counted) { *counted=1; l->stats.waits++; }
    if(deadline==FGO_VLAN_WAIT_FOREVER) sync_wait(&l->sync,UINT64_MAX);
    else {
        uint64_t now=now_ns();
        if(now>=deadline) { l->stats.waits_timed_out++; return 0; }
        sync_wait(&l->sync,deadline-now);
    }
    if(l->interrupted) { l->stats.waits_interrupted++; return -1; }
    return 1;
}

/* ---- where an address leads from a node ---- */
enum { ROUTE_UNREACHABLE,ROUTE_NO_ADDRESS,ROUTE_LOOPBACK,ROUTE_NODE,ROUTE_BROADCAST,ROUTE_NO_HOST };
static int route(lan_t *l,uint32_t from,const uint8_t to[4],uint32_t *node,uint8_t source[4]) {
    memcpy(source,l->node_address[from],4); *node=from;
    if(is_any(to)) return ROUTE_NO_ADDRESS;
    if(to[0]==127) { source[0]=127; source[1]=0; source[2]=0; source[3]=1; return ROUTE_LOOPBACK; }
    uint32_t v=address32(to);
    if(v==0xffffffffu||v==(l->network|~l->mask)) return ROUTE_BROADCAST;
    for(uint32_t i=0;i<l->node_count;i++) if(!memcmp(l->node_address[i],to,4)) { *node=i; return ROUTE_NODE; }
    return (v&l->mask)==l->network?ROUTE_NO_HOST:ROUTE_UNREACHABLE;
}
/* A socket bound to one address reaches only what that interface reaches. */
static int source_fits(const vsocket *s,int kind) {
    if(!s->bound||s->any_address) return 1;
    return (s->local.address[0]==127)==(kind==ROUTE_LOOPBACK);
}
static int port_taken(lan_t *l,uint32_t node,uint32_t type,const uint8_t address[4],uint16_t port,const vsocket *self) {
    for(uint32_t i=0;i<FGO_VLAN_SOCKETS;i++) {
        const vsocket *o=&l->sockets[i];
        if(!o->handle||o==self||o->node!=node||o->type!=type||!o->bound||o->accepted||o->local.port!=port) continue;
        if(!address||is_any(address)||o->any_address||!memcmp(o->local.address,address,4)) return 1;
    }
    return 0;
}
static uint16_t free_port(lan_t *l,uint32_t node,uint32_t type) {
    for(uint32_t tries=0;tries<=65535-FGO_VLAN_EPHEMERAL_FIRST;tries++) {
        uint16_t port=l->node_port[node];
        l->node_port[node]=port==65535?(uint16_t)FGO_VLAN_EPHEMERAL_FIRST:(uint16_t)(port+1);
        if(!port_taken(l,node,type,NULL,port,NULL)) return port;
    }
    return 0;
}
static vsocket *take_slot(lan_t *l,uint32_t node,uint32_t type) {
    for(uint32_t i=0;i<FGO_VLAN_SOCKETS;i++) if(!l->sockets[i].handle) {
        vsocket *s=&l->sockets[i]; memset(s,0,sizeof *s);
        s->handle=l->next_handle; l->next_handle+=4; s->node=node; s->type=type; s->peer=-1; s->listener=-1;
        s->send_buffer=FGO_VLAN_BUFFER_DEFAULT; s->receive_buffer=FGO_VLAN_BUFFER_DEFAULT;
        l->stats.sockets_created++; l->stats.sockets_live++;
        if(l->stats.sockets_live>l->stats.sockets_peak) l->stats.sockets_peak=l->stats.sockets_live;
        return s;
    }
    l->stats.sockets_failed++; return NULL;
}
static void free_slot(lan_t *l,vsocket *s) {
    free(s->stream); free(s->pending);
    for(uint32_t i=0;i<s->queue_count;i++) free(s->queue[(s->queue_first+i)%FGO_VLAN_DATAGRAM_QUEUE].data);
    memset(s,0,sizeof *s); l->stats.sockets_closed++; l->stats.sockets_live--;
}
/* The other end learns that this end is gone. unread: bytes it sent were never read. */
static void drop_peer(lan_t *l,vsocket *s,int abort) {
    if(s->peer<0) return;
    vsocket *p=&l->sockets[s->peer];
    p->peer=-1; p->peer_finished=1; if(abort) p->reset=1;
    s->peer=-1;
}
static void release(lan_t *l,vsocket *s) {
    if(s->listening) for(uint32_t i=0;i<s->pending_count;i++) {
        vsocket *a=&l->sockets[s->pending[i]];   /* connections nobody accepted: their clients see a reset */
        drop_peer(l,a,1); free_slot(l,a);
    }
    if(s->listener>=0) {
        vsocket *o=&l->sockets[s->listener]; uint32_t k=0;
        for(uint32_t i=0;i<o->pending_count;i++) if(o->pending[i]!=slot_of(l,s)) o->pending[k++]=o->pending[i];
        o->pending_count=k;
    }
    drop_peer(l,s,s->stream_bytes!=0);
    free_slot(l,s);
}

fgo_status fgo_virtual_lan_create(const fgo_virtual_lan_desc *d,fgo_virtual_lan **out) {
    if(!d||!out||d->version!=FGO_VIRTUAL_LAN_VERSION||d->prefix_bits<8||d->prefix_bits>30) return FGO_INVALID;
    uint32_t mask=0xffffffffu<<(32-d->prefix_bits),network=address32(d->network);
    if(network&~mask||d->network[0]==127||d->network[0]==0||d->network[0]>=224) return FGO_INVALID;
    lan_t *l=calloc(1,sizeof *l);
    if(!l) return FGO_UNAVAILABLE;
    sync_init(&l->sync); l->desc=*d; l->network=network; l->mask=mask; l->next_handle=0x100;
    *out=l; return FGO_OK;
}
fgo_status fgo_virtual_lan_destroy(fgo_virtual_lan *l,uint32_t *leaked) {
    if(!l) return FGO_INVALID;
    uint32_t open=0;
    for(uint32_t i=0;i<FGO_VLAN_SOCKETS;i++) if(l->sockets[i].handle) { open++; free_slot(l,&l->sockets[i]); }
    if(leaked) *leaked=open;
    sync_free(&l->sync); free(l); return FGO_OK;
}
fgo_status fgo_virtual_lan_node_add(fgo_virtual_lan *l,const uint8_t address[4],uint32_t *node) {
    if(!l||!address||!node) return FGO_INVALID;
    uint32_t v=address32(address); fgo_status status=FGO_OK;
    sync_lock(&l->sync);
    if((v&l->mask)!=l->network||!(v&~l->mask)||(v&~l->mask)==~l->mask) status=FGO_INVALID;
    for(uint32_t i=0;!status&&i<l->node_count;i++) if(!memcmp(l->node_address[i],address,4)) status=FGO_INVALID;
    if(!status&&l->node_count==FGO_VLAN_NODES) status=FGO_UNAVAILABLE;
    if(!status) {
        memcpy(l->node_address[l->node_count],address,4); l->node_port[l->node_count]=(uint16_t)FGO_VLAN_EPHEMERAL_FIRST;
        *node=l->node_count++; l->stats.nodes=l->node_count;
    }
    sync_unlock(&l->sync); return status;
}
fgo_status fgo_virtual_lan_stats_get(fgo_virtual_lan *l,fgo_virtual_lan_stats *out) {
    if(!l||!out) return FGO_INVALID;
    sync_lock(&l->sync); *out=l->stats; sync_unlock(&l->sync); return FGO_OK;
}
void fgo_virtual_lan_interrupt(fgo_virtual_lan *l) {
    if(!l) return;
    sync_lock(&l->sync); l->interrupted=1; sync_wake(&l->sync); sync_unlock(&l->sync);
}

uint64_t fgo_vlan_socket(fgo_virtual_lan *l,uint32_t node,int32_t family,int32_t type,int32_t protocol,int32_t *error) {
    if(!l) { fail(error,FGO_VLAN_EINVAL); return FGO_VLAN_INVALID_SOCKET; }
    int32_t code=0; uint64_t handle=FGO_VLAN_INVALID_SOCKET;
    sync_lock(&l->sync);
    if(node>=l->node_count) code=FGO_VLAN_EINVAL;
    else if(family!=2) code=FGO_VLAN_EAFNOSUPPORT;
    else if(type!=FGO_VLAN_STREAM&&type!=FGO_VLAN_DATAGRAM) code=FGO_VLAN_ESOCKTNOSUPPORT;
    else if(protocol&&protocol!=(type==FGO_VLAN_STREAM?6:17)) code=FGO_VLAN_EPROTONOSUPPORT;
    else {
        vsocket *s=take_slot(l,node,(uint32_t)type);
        if(!s) code=FGO_VLAN_EMFILE;
        else { handle=s->handle; trace(l,FGO_VLAN_EVENT_SOCKET,s,0,NULL,0,0,NULL,0); }
    }
    sync_unlock(&l->sync);
    if(code) fail(error,code);
    return handle;
}
int32_t fgo_vlan_close(fgo_virtual_lan *l,uint64_t socket,int32_t *error) {
    if(!l) return fail(error,FGO_VLAN_EINVAL);
    sync_lock(&l->sync);
    vsocket *s=find(l,socket);
    if(!s) { sync_unlock(&l->sync); return fail(error,FGO_VLAN_ENOTSOCK); }
    trace(l,FGO_VLAN_EVENT_CLOSE,s,0,NULL,0,0,NULL,s->stream_bytes);
    release(l,s);
    sync_wake(&l->sync); sync_unlock(&l->sync); return 0;
}
int32_t fgo_vlan_bind(fgo_virtual_lan *l,uint64_t socket,const fgo_vlan_endpoint *local,int32_t *error) {
    if(!l||!local) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0;
    sync_lock(&l->sync);
    vsocket *s=find(l,socket);
    if(!s) code=FGO_VLAN_ENOTSOCK;
    else if(s->bound) code=FGO_VLAN_EINVAL;
    else if(!is_any(local->address)&&local->address[0]!=127&&memcmp(local->address,l->node_address[s->node],4)) code=FGO_VLAN_EADDRNOTAVAIL;
    else {
        uint16_t port=local->port?local->port:free_port(l,s->node,s->type);
        if(!port||(local->port&&port_taken(l,s->node,s->type,local->address,port,s))) code=FGO_VLAN_EADDRINUSE;
        else { s->local=*local; s->local.port=port; s->any_address=is_any(local->address); s->bound=1; }
    }
    if(s) trace(l,FGO_VLAN_EVENT_BIND,s,0,NULL,code?-1:0,code,NULL,0);
    sync_unlock(&l->sync);
    return code?fail(error,code):0;
}
int32_t fgo_vlan_listen(fgo_virtual_lan *l,uint64_t socket,int32_t backlog,int32_t *error) {
    if(!l) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0;
    sync_lock(&l->sync);
    vsocket *s=find(l,socket);
    if(!s) code=FGO_VLAN_ENOTSOCK;
    else if(s->type!=FGO_VLAN_STREAM) code=FGO_VLAN_EOPNOTSUPP;
    else if(!s->bound) code=FGO_VLAN_EINVAL;
    else if(s->connected) code=FGO_VLAN_EISCONN;
    else {
        uint32_t depth=backlog<1?1u:backlog>FGO_VLAN_BACKLOG?(uint32_t)FGO_VLAN_BACKLOG:(uint32_t)backlog;
        if(!s->pending) s->pending=malloc(sizeof(int32_t)*FGO_VLAN_BACKLOG);
        if(!s->pending) code=FGO_VLAN_EMFILE;
        else { if(!s->listening) l->stats.streams_listening++; s->listening=1; s->backlog=depth; }
    }
    if(s) trace(l,FGO_VLAN_EVENT_LISTEN,s,0,NULL,code?-1:0,code,NULL,s->backlog);
    sync_unlock(&l->sync);
    return code?fail(error,code):0;
}
int32_t fgo_vlan_connect(fgo_virtual_lan *l,uint64_t socket,const fgo_vlan_endpoint *remote,int32_t *error) {
    if(!l||!remote) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0;
    sync_lock(&l->sync);
    vsocket *s=find(l,socket),*listener=NULL,*a=NULL; uint32_t to=0; uint8_t source[4]; int kind=ROUTE_UNREACHABLE;
    if(!s) code=FGO_VLAN_ENOTSOCK;
    else if(s->type!=FGO_VLAN_STREAM) code=FGO_VLAN_EOPNOTSUPP;
    else if(s->listening) code=FGO_VLAN_EINVAL;
    else if(s->connected) code=FGO_VLAN_EISCONN;
    else {
        kind=route(l,s->node,remote->address,&to,source);
        if(kind==ROUTE_NO_ADDRESS||kind==ROUTE_BROADCAST||!remote->port) code=FGO_VLAN_EADDRNOTAVAIL;
        else if(kind==ROUTE_UNREACHABLE||!source_fits(s,kind)) code=FGO_VLAN_ENETUNREACH;
        else if(kind==ROUTE_NO_HOST) code=FGO_VLAN_EHOSTUNREACH;
    }
    if(!code) {
        for(uint32_t i=0;i<FGO_VLAN_SOCKETS&&!listener;i++) {
            vsocket *o=&l->sockets[i];
            if(o->handle&&o->node==to&&o->type==FGO_VLAN_STREAM&&o->listening&&o->local.port==remote->port&&
               (o->any_address||!memcmp(o->local.address,remote->address,4))) listener=o;
        }
        if(!listener||listener->pending_count>=listener->backlog) code=FGO_VLAN_ECONNREFUSED;
    }
    if(!code&&!s->bound) {
        uint16_t port=free_port(l,s->node,s->type);
        if(!port) code=FGO_VLAN_EADDRINUSE;
        else { memset(&s->local,0,sizeof s->local); s->local.port=port; s->any_address=1; s->bound=1; }
    }
    if(!code&&!(a=take_slot(l,to,FGO_VLAN_STREAM))) code=FGO_VLAN_ECONNREFUSED;
    if(!code) {
        if(s->any_address) memcpy(s->local.address,source,4);   /* the interface the route uses */
        a->bound=1; a->accepted=1; a->connected=1; a->local=*remote; a->remote=s->local;
        a->send_buffer=listener->send_buffer; a->receive_buffer=listener->receive_buffer; a->keepalive=listener->keepalive;
        a->peer=slot_of(l,s); a->listener=slot_of(l,listener);
        s->connected=1; s->remote=*remote; s->peer=slot_of(l,a);
        listener->pending[listener->pending_count++]=slot_of(l,a);
        l->stats.streams_connected++;
    } else if(code==FGO_VLAN_ECONNREFUSED) l->stats.streams_refused++;
    if(s) trace(l,FGO_VLAN_EVENT_CONNECT,s,a?a->handle:0,remote,code?-1:0,code,NULL,0);
    if(!code) sync_wake(&l->sync);
    sync_unlock(&l->sync);
    return code?fail(error,code):0;
}
uint64_t fgo_vlan_accept(fgo_virtual_lan *l,uint64_t socket,fgo_vlan_endpoint *remote,int32_t *error) {
    if(!l) { fail(error,FGO_VLAN_EINVAL); return FGO_VLAN_INVALID_SOCKET; }
    int32_t code=0; uint64_t handle=FGO_VLAN_INVALID_SOCKET; int waited=0;
    sync_lock(&l->sync);
    for(;;) {
        vsocket *s=find(l,socket);
        if(!s) { code=waited?FGO_VLAN_EINTR:FGO_VLAN_ENOTSOCK; break; }
        if(!s->listening) { code=FGO_VLAN_EINVAL; break; }
        if(s->pending_count) {
            vsocket *a=&l->sockets[s->pending[0]];
            memmove(s->pending,s->pending+1,sizeof(int32_t)*--s->pending_count);
            a->listener=-1; handle=a->handle; if(remote) *remote=a->remote;
            l->stats.streams_accepted++;
            trace(l,FGO_VLAN_EVENT_ACCEPT,s,handle,&a->remote,0,0,NULL,0);
            break;
        }
        if(s->nonblocking) { code=FGO_VLAN_EWOULDBLOCK; break; }
        if(wait_change(l,FGO_VLAN_WAIT_FOREVER,&waited)<0) { code=FGO_VLAN_EINTR; break; }
    }
    sync_unlock(&l->sync);
    if(code) fail(error,code);
    return handle;
}
int32_t fgo_vlan_send(fgo_virtual_lan *l,uint64_t socket,const void *data,int32_t bytes,int32_t *error) {
    if(!l||bytes<0||(bytes&&!data)) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0,sent=0; int waited=0;
    sync_lock(&l->sync);
    for(;;) {
        vsocket *s=find(l,socket);
        if(!s) { code=waited?FGO_VLAN_EINTR:FGO_VLAN_ENOTSOCK; break; }
        if(s->type!=FGO_VLAN_STREAM||!s->connected) { code=FGO_VLAN_ENOTCONN; break; }
        if(s->send_shut) { code=FGO_VLAN_ESHUTDOWN; break; }
        if(s->reset||s->peer<0) { code=FGO_VLAN_ECONNRESET; break; }
        vsocket *p=&l->sockets[s->peer];
        uint32_t want=(uint32_t)(bytes-sent),room=p->receive_shut?want:p->receive_buffer>p->stream_bytes?p->receive_buffer-p->stream_bytes:0;
        uint32_t n=want<room?want:room;
        if(n&&!p->receive_shut) {
            if(p->stream_capacity<p->stream_bytes+n) {
                uint8_t *grown=realloc(p->stream,p->receive_buffer);
                if(!grown) { code=FGO_VLAN_EMFILE; break; }
                p->stream=grown; p->stream_capacity=p->receive_buffer;
            }
            memcpy(p->stream+p->stream_bytes,(const uint8_t*)data+sent,n); p->stream_bytes+=n;
        }
        if(n) {
            trace(l,FGO_VLAN_EVENT_SEND,s,p->handle,NULL,(int32_t)n,0,(const uint8_t*)data+sent,n);
            sent+=(int32_t)n; l->stats.stream_bytes_sent+=n; sync_wake(&l->sync);
        }
        if(sent==bytes) break;
        if(s->nonblocking) { if(!sent) code=FGO_VLAN_EWOULDBLOCK; break; }
        if(wait_change(l,FGO_VLAN_WAIT_FOREVER,&waited)<0) { if(!sent) code=FGO_VLAN_EINTR; break; }
    }
    sync_unlock(&l->sync);
    return code?fail(error,code):sent;
}
/* One datagram of a bound datagram socket, or the wait for one. */
static int32_t receive_datagram(lan_t *l,uint64_t socket,void *out,int32_t capacity,fgo_vlan_endpoint *remote,int32_t *error) {
    int32_t code=0,result=0; int waited=0;
    for(;;) {
        vsocket *s=find(l,socket);
        if(!s) { code=waited?FGO_VLAN_EINTR:FGO_VLAN_ENOTSOCK; break; }
        if(!s->bound) { code=FGO_VLAN_EINVAL; break; }
        if(s->receive_shut) { code=FGO_VLAN_ESHUTDOWN; break; }
        if(s->queue_count) {
            datagram *d=&s->queue[s->queue_first];
            uint32_t n=d->bytes<(uint32_t)capacity?d->bytes:(uint32_t)capacity;
            if(n) memcpy(out,d->data,n);
            if(remote) *remote=d->from;
            if(d->bytes>(uint32_t)capacity) code=FGO_VLAN_EMSGSIZE; else result=(int32_t)n;   /* the rest of a longer datagram is lost */
            trace(l,FGO_VLAN_EVENT_DATAGRAM_RECEIVED,s,0,&d->from,code?-1:result,code,d->data,d->bytes);
            s->queue_bytes-=d->bytes; free(d->data); d->data=NULL;
            s->queue_first=(s->queue_first+1)%FGO_VLAN_DATAGRAM_QUEUE; s->queue_count--;
            l->stats.datagrams_received++;
            break;
        }
        if(s->nonblocking) { code=FGO_VLAN_EWOULDBLOCK; break; }
        if(wait_change(l,FGO_VLAN_WAIT_FOREVER,&waited)<0) { code=FGO_VLAN_EINTR; break; }
    }
    return code?fail(error,code):result;
}
int32_t fgo_vlan_receive(fgo_virtual_lan *l,uint64_t socket,void *out,int32_t capacity,int32_t *error) {
    if(!l||capacity<0||(capacity&&!out)) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0,result=0; int waited=0;
    sync_lock(&l->sync);
    for(;;) {
        vsocket *s=find(l,socket);
        if(!s) { code=waited?FGO_VLAN_EINTR:FGO_VLAN_ENOTSOCK; break; }
        if(s->type==FGO_VLAN_DATAGRAM) { result=receive_datagram(l,socket,out,capacity,NULL,error); sync_unlock(&l->sync); return result; }
        if(!s->connected) { code=FGO_VLAN_ENOTCONN; break; }
        if(s->receive_shut) { code=FGO_VLAN_ESHUTDOWN; break; }
        if(s->stream_bytes) {
            uint32_t n=s->stream_bytes<(uint32_t)capacity?s->stream_bytes:(uint32_t)capacity;
            if(n) {
                memcpy(out,s->stream,n);
                trace(l,FGO_VLAN_EVENT_RECEIVE,s,0,NULL,(int32_t)n,0,s->stream,n);
                memmove(s->stream,s->stream+n,s->stream_bytes-n); s->stream_bytes-=n;
                l->stats.stream_bytes_received+=n; sync_wake(&l->sync);
            }
            result=(int32_t)n; break;
        }
        if(s->reset) { code=FGO_VLAN_ECONNRESET; break; }
        if(s->peer_finished) { trace(l,FGO_VLAN_EVENT_RECEIVE,s,0,NULL,0,0,NULL,0); break; }   /* orderly end: 0 */
        if(s->nonblocking) { code=FGO_VLAN_EWOULDBLOCK; break; }
        if(wait_change(l,FGO_VLAN_WAIT_FOREVER,&waited)<0) { code=FGO_VLAN_EINTR; break; }
    }
    sync_unlock(&l->sync);
    return code?fail(error,code):result;
}
int32_t fgo_vlan_receive_from(fgo_virtual_lan *l,uint64_t socket,void *out,int32_t capacity,fgo_vlan_endpoint *remote,int32_t *error) {
    if(!l||capacity<0||(capacity&&!out)) return fail(error,FGO_VLAN_EINVAL);
    sync_lock(&l->sync);
    vsocket *s=find(l,socket); int32_t result;
    if(!s) result=fail(error,FGO_VLAN_ENOTSOCK);
    else if(s->type!=FGO_VLAN_DATAGRAM) result=fail(error,FGO_VLAN_EOPNOTSUPP);
    else result=receive_datagram(l,socket,out,capacity,remote,error);
    sync_unlock(&l->sync); return result;
}
int32_t fgo_vlan_send_to(fgo_virtual_lan *l,uint64_t socket,const void *data,int32_t bytes,const fgo_vlan_endpoint *remote,int32_t *error) {
    if(!l||bytes<0||(bytes&&!data)||!remote) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0;
    sync_lock(&l->sync);
    vsocket *s=find(l,socket); uint32_t to=0,delivered=0; uint8_t source[4]; int kind=ROUTE_UNREACHABLE;
    if(!s) code=FGO_VLAN_ENOTSOCK;
    else if(s->type!=FGO_VLAN_DATAGRAM) code=FGO_VLAN_EOPNOTSUPP;
    else if(bytes>FGO_VLAN_DATAGRAM_BYTES) code=FGO_VLAN_EMSGSIZE;
    else if(s->send_shut) code=FGO_VLAN_ESHUTDOWN;
    else {
        kind=route(l,s->node,remote->address,&to,source);
        if(kind==ROUTE_NO_ADDRESS||!remote->port) code=FGO_VLAN_EADDRNOTAVAIL;
        else if(kind==ROUTE_UNREACHABLE||!source_fits(s,kind)) code=FGO_VLAN_ENETUNREACH;
        else if(kind==ROUTE_BROADCAST&&!s->broadcast) code=FGO_VLAN_EACCES;
    }
    if(!code&&!s->bound) {
        uint16_t port=free_port(l,s->node,s->type);
        if(!port) code=FGO_VLAN_EADDRINUSE;
        else { memset(&s->local,0,sizeof s->local); s->local.port=port; s->any_address=1; s->bound=1; }
    }
    if(!code) {
        fgo_vlan_endpoint from; memcpy(from.address,s->any_address?source:s->local.address,4); from.port=s->local.port;
        l->stats.datagrams_sent++; if(kind==ROUTE_BROADCAST) l->stats.datagrams_broadcast++;
        trace(l,FGO_VLAN_EVENT_DATAGRAM_SENT,s,0,remote,bytes,0,data,(uint32_t)bytes);
        for(uint32_t i=0;kind!=ROUTE_NO_HOST&&i<FGO_VLAN_SOCKETS;i++) {
            vsocket *r=&l->sockets[i];
            if(!r->handle||r->type!=FGO_VLAN_DATAGRAM||!r->bound||r->receive_shut||r->local.port!=remote->port) continue;
            if(kind!=ROUTE_BROADCAST&&r->node!=to) continue;
            /* A socket bound to one address takes what was sent to that address; on a
               broadcast, the address of its node's interface on the segment. */
            if(!r->any_address&&memcmp(r->local.address,kind==ROUTE_BROADCAST?l->node_address[r->node]:remote->address,4)) continue;
            uint8_t *copy=NULL;
            if(r->queue_count==FGO_VLAN_DATAGRAM_QUEUE||r->queue_bytes+(uint32_t)bytes>r->receive_buffer||(bytes&&!(copy=malloc((size_t)bytes)))) {
                l->stats.datagrams_overflowed++; trace(l,FGO_VLAN_EVENT_DATAGRAM_DROPPED,s,r->handle,remote,bytes,0,NULL,0); continue;
            }
            if(bytes) memcpy(copy,data,(size_t)bytes);
            datagram *d=&r->queue[(r->queue_first+r->queue_count++)%FGO_VLAN_DATAGRAM_QUEUE];
            d->data=copy; d->bytes=(uint32_t)bytes; d->from=from; r->queue_bytes+=(uint32_t)bytes;
            delivered++; l->stats.datagrams_delivered++; l->stats.datagram_bytes_delivered+=(uint32_t)bytes;
            trace(l,FGO_VLAN_EVENT_DATAGRAM_DELIVERED,s,r->handle,remote,bytes,0,NULL,0);
        }
        if(!delivered) { l->stats.datagrams_unclaimed++; trace(l,FGO_VLAN_EVENT_DATAGRAM_DROPPED,s,0,remote,bytes,0,NULL,0); }
        else sync_wake(&l->sync);
    } else if(s) trace(l,FGO_VLAN_EVENT_DATAGRAM_SENT,s,0,remote,-1,code,NULL,0);
    sync_unlock(&l->sync);
    return code?fail(error,code):bytes;
}
static int readable(const vsocket *s) {
    if(s->type==FGO_VLAN_DATAGRAM) return s->queue_count!=0;
    if(s->listening) return s->pending_count!=0;
    return s->connected&&(s->stream_bytes||s->peer_finished||s->reset);
}
static int writable(lan_t *l,const vsocket *s) {
    if(s->type==FGO_VLAN_DATAGRAM) return 1;
    if(!s->connected||s->send_shut) return 0;
    if(s->peer<0) return 1;                      /* a send fails at once: it does not wait */
    const vsocket *p=&l->sockets[s->peer];
    return p->receive_shut||p->receive_buffer>p->stream_bytes;
}
int32_t fgo_vlan_select(fgo_virtual_lan *l,uint64_t *read,uint32_t *read_count,uint64_t *write,uint32_t *write_count,uint64_t timeout_ns,int32_t *error) {
    uint32_t nr=read&&read_count?*read_count:0,nw=write&&write_count?*write_count:0;
    if(!l||(!nr&&!nw)||nr>64||nw>64) return fail(error,FGO_VLAN_EINVAL);
    uint8_t ready_read[64],ready_write[64]; int32_t code=0,ready=0; int waited=0;
    uint64_t deadline=timeout_ns==FGO_VLAN_WAIT_FOREVER?FGO_VLAN_WAIT_FOREVER:timeout_ns?now_ns()+timeout_ns:0;
    sync_lock(&l->sync);
    l->stats.polls++;
    for(;;) {
        ready=0;
        for(uint32_t i=0;i<nr&&!code;i++) { vsocket *s=find(l,read[i]); if(!s) code=FGO_VLAN_ENOTSOCK; else ready+=ready_read[i]=(uint8_t)readable(s); }
        for(uint32_t i=0;i<nw&&!code;i++) { vsocket *s=find(l,write[i]); if(!s) code=FGO_VLAN_ENOTSOCK; else ready+=ready_write[i]=(uint8_t)writable(l,s); }
        if(code||ready||!timeout_ns) break;
        int w=wait_change(l,deadline,&waited);
        if(w<0) code=FGO_VLAN_EINTR;
        if(w<=0) break;
    }
    sync_unlock(&l->sync);
    if(code) return fail(error,code);
    uint32_t k=0;
    for(uint32_t i=0;i<nr;i++) if(ready&&ready_read[i]) read[k++]=read[i];
    if(read_count) *read_count=k;
    k=0;
    for(uint32_t i=0;i<nw;i++) if(ready&&ready_write[i]) write[k++]=write[i];
    if(write_count) *write_count=k;
    return ready;
}
int32_t fgo_vlan_option_set(fgo_virtual_lan *l,uint64_t socket,int32_t level,int32_t option,uint32_t value,int32_t *error) {
    if(!l) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0;
    sync_lock(&l->sync);
    vsocket *s=find(l,socket);
    if(!s) code=FGO_VLAN_ENOTSOCK;
    else if(level!=FGO_VLAN_LEVEL_SOCKET) code=FGO_VLAN_ENOPROTOOPT;
    else if(option==FGO_VLAN_OPT_KEEPALIVE&&s->type==FGO_VLAN_STREAM) s->keepalive=value!=0;
    else if(option==FGO_VLAN_OPT_BROADCAST&&s->type==FGO_VLAN_DATAGRAM) s->broadcast=value!=0;
    else if(option==FGO_VLAN_OPT_SEND_BUFFER) { if(value>FGO_VLAN_BUFFER_LIMIT) code=FGO_VLAN_EINVAL; else s->send_buffer=value; }
    else if(option==FGO_VLAN_OPT_RECEIVE_BUFFER) { if(!value||value>FGO_VLAN_BUFFER_LIMIT) code=FGO_VLAN_EINVAL; else s->receive_buffer=value; }
    else code=FGO_VLAN_ENOPROTOOPT;
    if(s) { trace(l,FGO_VLAN_EVENT_OPTION,s,(uint64_t)(uint32_t)option,NULL,code?-1:0,code,NULL,value); if(!code) sync_wake(&l->sync); }
    sync_unlock(&l->sync);
    return code?fail(error,code):0;
}
int32_t fgo_vlan_option_get(fgo_virtual_lan *l,uint64_t socket,int32_t level,int32_t option,uint32_t *value,int32_t *error) {
    if(!l||!value) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0;
    sync_lock(&l->sync);
    vsocket *s=find(l,socket);
    if(!s) code=FGO_VLAN_ENOTSOCK;
    else if(level!=FGO_VLAN_LEVEL_SOCKET) code=FGO_VLAN_ENOPROTOOPT;
    else if(option==FGO_VLAN_OPT_KEEPALIVE&&s->type==FGO_VLAN_STREAM) *value=s->keepalive;
    else if(option==FGO_VLAN_OPT_BROADCAST&&s->type==FGO_VLAN_DATAGRAM) *value=s->broadcast;
    else if(option==FGO_VLAN_OPT_SEND_BUFFER) *value=s->send_buffer;
    else if(option==FGO_VLAN_OPT_RECEIVE_BUFFER) *value=s->receive_buffer;
    else code=FGO_VLAN_ENOPROTOOPT;
    sync_unlock(&l->sync);
    return code?fail(error,code):0;
}
int32_t fgo_vlan_keepalive_set(fgo_virtual_lan *l,uint64_t socket,uint32_t enabled,uint32_t idle_ms,uint32_t interval_ms,int32_t *error) {
    if(!l) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0;
    sync_lock(&l->sync);
    vsocket *s=find(l,socket);
    if(!s) code=FGO_VLAN_ENOTSOCK;
    else if(s->type!=FGO_VLAN_STREAM) code=FGO_VLAN_ENOPROTOOPT;
    else { s->keepalive=enabled!=0; s->keepalive_idle_ms=idle_ms; s->keepalive_interval_ms=interval_ms; }
    if(s) trace(l,FGO_VLAN_EVENT_OPTION,s,0x98000004u,NULL,code?-1:0,code,NULL,idle_ms);
    sync_unlock(&l->sync);
    return code?fail(error,code):0;
}
int32_t fgo_vlan_nonblocking_set(fgo_virtual_lan *l,uint64_t socket,uint32_t enabled,int32_t *error) {
    if(!l) return fail(error,FGO_VLAN_EINVAL);
    sync_lock(&l->sync);
    vsocket *s=find(l,socket);
    if(s) { s->nonblocking=enabled!=0; sync_wake(&l->sync); }
    sync_unlock(&l->sync);
    return s?0:fail(error,FGO_VLAN_ENOTSOCK);
}
int32_t fgo_vlan_local_name(fgo_virtual_lan *l,uint64_t socket,fgo_vlan_endpoint *out,int32_t *error) {
    if(!l||!out) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0;
    sync_lock(&l->sync);
    vsocket *s=find(l,socket);
    if(!s) code=FGO_VLAN_ENOTSOCK; else if(!s->bound) code=FGO_VLAN_EINVAL; else *out=s->local;
    sync_unlock(&l->sync);
    return code?fail(error,code):0;
}
int32_t fgo_vlan_peer_name(fgo_virtual_lan *l,uint64_t socket,fgo_vlan_endpoint *out,int32_t *error) {
    if(!l||!out) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0;
    sync_lock(&l->sync);
    vsocket *s=find(l,socket);
    if(!s) code=FGO_VLAN_ENOTSOCK; else if(s->type!=FGO_VLAN_STREAM||!s->connected) code=FGO_VLAN_ENOTCONN; else *out=s->remote;
    sync_unlock(&l->sync);
    return code?fail(error,code):0;
}
int32_t fgo_vlan_shutdown(fgo_virtual_lan *l,uint64_t socket,int32_t how,int32_t *error) {
    if(!l) return fail(error,FGO_VLAN_EINVAL);
    int32_t code=0;
    sync_lock(&l->sync);
    vsocket *s=find(l,socket);
    if(!s) code=FGO_VLAN_ENOTSOCK;
    else if(how<FGO_VLAN_SHUT_RECEIVE||how>FGO_VLAN_SHUT_BOTH) code=FGO_VLAN_EINVAL;
    else if(s->type==FGO_VLAN_STREAM&&!s->connected) code=FGO_VLAN_ENOTCONN;
    else {
        if(how!=FGO_VLAN_SHUT_RECEIVE) { s->send_shut=1; if(s->peer>=0) l->sockets[s->peer].peer_finished=1; }
        if(how!=FGO_VLAN_SHUT_SEND) {
            s->receive_shut=1; s->stream_bytes=0;
            for(uint32_t i=0;i<s->queue_count;i++) { datagram *d=&s->queue[(s->queue_first+i)%FGO_VLAN_DATAGRAM_QUEUE]; free(d->data); d->data=NULL; }
            s->queue_count=0; s->queue_bytes=0;
        }
        sync_wake(&l->sync);
    }
    if(s) trace(l,FGO_VLAN_EVENT_SHUTDOWN,s,0,NULL,code?-1:0,code,NULL,(uint32_t)how);
    sync_unlock(&l->sync);
    return code?fail(error,code):0;
}

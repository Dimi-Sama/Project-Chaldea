#include "virtual_lan.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef struct { void (*fn)(void *); void *arg; HANDLE handle; } thread;
static DWORD WINAPI thread_entry(void *p) { thread *t=p; t->fn(t->arg); return 0; }
static void thread_start(thread *t,void (*fn)(void *),void *arg) { t->fn=fn; t->arg=arg; t->handle=CreateThread(NULL,0,thread_entry,t,0,NULL); }
static void thread_join(thread *t) { WaitForSingleObject(t->handle,INFINITE); CloseHandle(t->handle); }
static void pause_ms(unsigned ms) { Sleep(ms); }
static uint64_t clock_ms(void) { return GetTickCount64(); }
#else
#include <pthread.h>
#include <time.h>
typedef struct { void (*fn)(void *); void *arg; pthread_t handle; } thread;
static void *thread_entry(void *p) { thread *t=p; t->fn(t->arg); return NULL; }
static void thread_start(thread *t,void (*fn)(void *),void *arg) { t->fn=fn; t->arg=arg; pthread_create(&t->handle,NULL,thread_entry,t); }
static void thread_join(thread *t) { pthread_join(t->handle,NULL); }
static void pause_ms(unsigned ms) { struct timespec t={ms/1000,(long)(ms%1000)*1000000}; nanosleep(&t,NULL); }
static uint64_t clock_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000; }
#endif

#define CHECK(x) do{if(!(x)){fprintf(stderr,"virtual lan line %d: %s\n",__LINE__,#x);return 1;}}while(0)
#define BAD FGO_VLAN_INVALID_SOCKET
static const uint8_t NET[4]={192,168,92,0},MAIN_UNIT[4]={192,168,92,11},SATELLITE[4]={192,168,92,12};
static const uint8_t BROADCAST[4]={192,168,92,255},LOOPBACK[4]={127,0,0,1},ANY[4]={0,0,0,0};
static fgo_vlan_endpoint ep(const uint8_t a[4],uint16_t port) { fgo_vlan_endpoint e; memcpy(e.address,a,4); e.port=port; return e; }
static int same(const fgo_vlan_endpoint *e,const uint8_t a[4],uint16_t port) { return !memcmp(e->address,a,4)&&e->port==port; }
static int can_read(fgo_virtual_lan *l,uint64_t s) { uint32_t n=1; int32_t e=0; return fgo_vlan_select(l,&s,&n,NULL,NULL,0,&e); }
static int can_write(fgo_virtual_lan *l,uint64_t s) { uint32_t n=1; int32_t e=0; return fgo_vlan_select(l,NULL,NULL,&s,&n,0,&e); }

static unsigned events[16];
static void count_event(void *user,const fgo_vlan_event *e) { (void)user; if(e->kind<16) events[e->kind]++; }
static fgo_virtual_lan *segment(uint32_t nodes,uint32_t node[2]) {
    fgo_virtual_lan_desc d={FGO_VIRTUAL_LAN_VERSION,{192,168,92,0},24,count_event,NULL}; fgo_virtual_lan *l=NULL;
    if(fgo_virtual_lan_create(&d,&l)) return NULL;
    if(fgo_virtual_lan_node_add(l,MAIN_UNIT,&node[0])||(nodes>1&&fgo_virtual_lan_node_add(l,SATELLITE,&node[1]))) return NULL;
    return l;
}
/* The discovery datagram and its answer are opaque here: 16 bytes one way, 16 back. */
static const uint8_t ASK[16]={'a','s','k',0,0,0,6,1,16,0,0,0,0,0,0,0},ANSWER[16]={'a','n','s',0,1,0,6,1,16,0,0,0,0x30,0x75,0,0};

static int contract(void) {
    fgo_virtual_lan *l=NULL; uint32_t node=9,other=9,leaked=9; int32_t e=0; (void)NET;
    fgo_virtual_lan_desc d={FGO_VIRTUAL_LAN_VERSION,{192,168,92,0},24,NULL,NULL},bad=d;
    CHECK(fgo_virtual_lan_create(NULL,&l)==FGO_INVALID&&fgo_virtual_lan_create(&d,NULL)==FGO_INVALID);
    bad.version=9; CHECK(fgo_virtual_lan_create(&bad,&l)==FGO_INVALID);
    bad=d; bad.prefix_bits=31; CHECK(fgo_virtual_lan_create(&bad,&l)==FGO_INVALID);
    bad=d; bad.prefix_bits=7; CHECK(fgo_virtual_lan_create(&bad,&l)==FGO_INVALID);
    bad=d; bad.network[3]=1; CHECK(fgo_virtual_lan_create(&bad,&l)==FGO_INVALID);    /* host bits in the subnet */
    bad=d; bad.network[0]=127; bad.network[1]=0; bad.network[2]=0; CHECK(fgo_virtual_lan_create(&bad,&l)==FGO_INVALID&&!l);
    CHECK(fgo_virtual_lan_create(&d,&l)==FGO_OK&&l);
    /* No node yet: nothing can be created. */
    CHECK(fgo_vlan_socket(l,0,2,FGO_VLAN_DATAGRAM,0,&e)==BAD&&e==FGO_VLAN_EINVAL);
    const uint8_t outside[4]={192,168,93,11},zero_host[4]={192,168,92,0},all_ones[4]={192,168,92,255};
    CHECK(fgo_virtual_lan_node_add(l,outside,&node)==FGO_INVALID&&fgo_virtual_lan_node_add(l,zero_host,&node)==FGO_INVALID&&
          fgo_virtual_lan_node_add(l,all_ones,&node)==FGO_INVALID&&node==9);
    CHECK(fgo_virtual_lan_node_add(l,MAIN_UNIT,&node)==FGO_OK&&node==0&&fgo_virtual_lan_node_add(l,MAIN_UNIT,&other)==FGO_INVALID&&other==9);
    CHECK(fgo_vlan_socket(l,0,23,FGO_VLAN_STREAM,0,&e)==BAD&&e==FGO_VLAN_EAFNOSUPPORT);
    CHECK(fgo_vlan_socket(l,0,2,3,0,&e)==BAD&&e==FGO_VLAN_ESOCKTNOSUPPORT);
    CHECK(fgo_vlan_socket(l,0,2,FGO_VLAN_STREAM,17,&e)==BAD&&e==FGO_VLAN_EPROTONOSUPPORT);
    CHECK(fgo_vlan_socket(l,0,2,FGO_VLAN_DATAGRAM,6,&e)==BAD&&e==FGO_VLAN_EPROTONOSUPPORT);
    CHECK(fgo_vlan_socket(l,1,2,FGO_VLAN_STREAM,0,&e)==BAD&&e==FGO_VLAN_EINVAL);
    e=77;
    uint64_t a=fgo_vlan_socket(l,0,2,FGO_VLAN_STREAM,0,&e),b=fgo_vlan_socket(l,0,2,FGO_VLAN_STREAM,6,&e),c=fgo_vlan_socket(l,0,2,FGO_VLAN_DATAGRAM,17,&e);
    CHECK(a&&a!=BAD&&b!=BAD&&c!=BAD&&a!=b&&b!=c&&a!=c&&e==77);   /* the error cell is written on failure only */
    CHECK(fgo_vlan_close(l,a,&e)==0&&fgo_vlan_close(l,a,&e)==-1&&e==FGO_VLAN_ENOTSOCK);
    uint64_t again=fgo_vlan_socket(l,0,2,FGO_VLAN_STREAM,0,&e);
    CHECK(again!=a&&again!=b&&again!=c);                           /* a closed value never names a new socket */
    CHECK(fgo_vlan_close(l,0,&e)==-1&&e==FGO_VLAN_ENOTSOCK&&fgo_vlan_close(l,BAD,&e)==-1&&e==FGO_VLAN_ENOTSOCK);
    fgo_virtual_lan_stats st; CHECK(fgo_virtual_lan_stats_get(l,&st)==FGO_OK&&st.nodes==1&&st.sockets_created==4&&st.sockets_closed==1&&st.sockets_live==3&&st.sockets_peak==3);
    CHECK(fgo_virtual_lan_destroy(l,&leaked)==FGO_OK&&leaked==3);   /* owner's teardown releases what the guest left open */
    return 0;
}

/* One cabinet, a main unit: its server and its client are endpoints of the same node. */
static int discovery_one_cabinet(void) {
    uint32_t node[2]; fgo_virtual_lan *l=segment(1,node); CHECK(l);
    int32_t e=0; uint8_t buffer[512]; fgo_vlan_endpoint from,local=ep(ANY,30001),to;
    uint64_t server=fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e),client=fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e);
    CHECK(fgo_vlan_option_set(l,server,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_BROADCAST,1,&e)==0&&fgo_vlan_bind(l,server,&local,&e)==0);
    local.port=30002;
    /* Without the broadcast option the system refuses a broadcast destination. */
    CHECK(fgo_vlan_bind(l,client,&local,&e)==0);
    to=ep(BROADCAST,30001); CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==-1&&e==FGO_VLAN_EACCES&&!can_read(l,server));
    CHECK(fgo_vlan_option_set(l,client,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_BROADCAST,1,&e)==0);
    CHECK(can_write(l,client)==1&&!can_read(l,client)&&!can_read(l,server));
    /* Subnet broadcast: the cabinet's own listener hears it, from the cabinet's LAN address. */
    CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==16&&can_read(l,server)==1&&!can_read(l,client));
    CHECK(fgo_vlan_receive_from(l,server,buffer,sizeof buffer,&from,&e)==16&&!memcmp(buffer,ASK,16)&&same(&from,MAIN_UNIT,30002)&&!can_read(l,server));
    /* Nothing answers by itself: the client hears only what the server endpoint sends. */
    CHECK(!can_read(l,client));
    CHECK(fgo_vlan_send_to(l,server,ANSWER,16,&from,&e)==16&&can_read(l,client)==1);
    CHECK(fgo_vlan_receive_from(l,client,buffer,sizeof buffer,&from,&e)==16&&!memcmp(buffer,ANSWER,16)&&same(&from,MAIN_UNIT,30001)&&!can_read(l,client));
    /* Limited broadcast behaves the same. */
    const uint8_t limited[4]={255,255,255,255}; to=ep(limited,30001);
    CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==16&&fgo_vlan_receive_from(l,server,buffer,sizeof buffer,&from,&e)==16&&same(&from,MAIN_UNIT,30002));
    /* Loopback: the source is the loopback address, and the answer returns over it. */
    to=ep(LOOPBACK,30001);
    CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==16&&fgo_vlan_receive_from(l,server,buffer,sizeof buffer,&from,&e)==16&&same(&from,LOOPBACK,30002));
    CHECK(fgo_vlan_send_to(l,server,ANSWER,16,&from,&e)==16&&fgo_vlan_receive_from(l,client,buffer,sizeof buffer,&from,&e)==16&&same(&from,LOOPBACK,30001));
    /* The cabinet's own address is a unicast to itself. */
    to=ep(MAIN_UNIT,30001);
    CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==16&&fgo_vlan_receive_from(l,server,buffer,sizeof buffer,&from,&e)==16&&same(&from,MAIN_UNIT,30002));
    fgo_virtual_lan_stats st; fgo_virtual_lan_stats_get(l,&st);
    CHECK(st.datagrams_sent==6&&st.datagrams_delivered==6&&st.datagrams_broadcast==2&&st.datagrams_unclaimed==0&&st.datagrams_received==6);
    /* Destinations that lead nowhere. A port nobody listens on and an absent host swallow the
       datagram, as on a wire; an address beyond the segment has no route. */
    const uint8_t absent[4]={192,168,92,77},beyond[4]={10,0,0,1};
    to=ep(MAIN_UNIT,30009); CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==16);
    to=ep(absent,30001); CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==16&&!can_read(l,server));
    to=ep(beyond,30001); CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==-1&&e==FGO_VLAN_ENETUNREACH);
    to=ep(ANY,30001); CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==-1&&e==FGO_VLAN_EADDRNOTAVAIL);
    to=ep(MAIN_UNIT,0); CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==-1&&e==FGO_VLAN_EADDRNOTAVAIL);
    fgo_virtual_lan_stats_get(l,&st); CHECK(st.datagrams_unclaimed==2&&st.datagrams_delivered==6);
    /* Datagram boundaries: two datagrams are two receives; a short buffer loses the rest. */
    to=ep(LOOPBACK,30001);
    CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==16&&fgo_vlan_send_to(l,client,ANSWER,7,&to,&e)==7);
    CHECK(fgo_vlan_receive_from(l,server,buffer,8,&from,&e)==-1&&e==FGO_VLAN_EMSGSIZE&&!memcmp(buffer,ASK,8));
    CHECK(fgo_vlan_receive_from(l,server,buffer,sizeof buffer,&from,&e)==7&&!memcmp(buffer,ANSWER,7)&&!can_read(l,server));
    static uint8_t big[FGO_VLAN_DATAGRAM_BYTES+1];
    CHECK(fgo_vlan_send_to(l,client,big,sizeof big,&to,&e)==-1&&e==FGO_VLAN_EMSGSIZE);
    /* An unbound sender gets a port of its own at the first send. */
    uint64_t loose=fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e);
    CHECK(fgo_vlan_local_name(l,loose,&from,&e)==-1&&e==FGO_VLAN_EINVAL&&fgo_vlan_receive_from(l,loose,buffer,8,&from,&e)==-1&&e==FGO_VLAN_EINVAL);
    CHECK(fgo_vlan_send_to(l,loose,ASK,16,&to,&e)==16&&fgo_vlan_local_name(l,loose,&local,&e)==0&&local.port>=FGO_VLAN_EPHEMERAL_FIRST);
    CHECK(fgo_vlan_receive_from(l,server,buffer,sizeof buffer,&from,&e)==16&&same(&from,LOOPBACK,local.port));
    /* A full receive queue drops, and says so in the counters; the sender is not told. */
    for(int i=0;i<FGO_VLAN_DATAGRAM_QUEUE+3;i++) CHECK(fgo_vlan_send_to(l,client,ASK,16,&to,&e)==16);
    fgo_virtual_lan_stats_get(l,&st); CHECK(st.datagrams_overflowed==3);
    uint32_t leaked=9; CHECK(fgo_vlan_close(l,server,&e)==0&&fgo_vlan_close(l,client,&e)==0&&fgo_vlan_close(l,loose,&e)==0);
    CHECK(fgo_virtual_lan_destroy(l,&leaked)==FGO_OK&&leaked==0);
    return 0;
}

/* Two cabinets: the roles are whatever each node's endpoints do. Only the main unit
   listens; the satellite asks the segment, hears the main unit and opens the session. */
static int roles_two_cabinets(void) {
    uint32_t node[2]; fgo_virtual_lan *l=segment(2,node); CHECK(l);
    int32_t e=0; uint8_t buffer[64]; fgo_vlan_endpoint from,local,to,name;
    uint64_t search=fgo_vlan_socket(l,node[1],2,FGO_VLAN_DATAGRAM,0,&e);
    local=ep(ANY,30002); CHECK(fgo_vlan_bind(l,search,&local,&e)==0&&fgo_vlan_option_set(l,search,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_BROADCAST,1,&e)==0);
    /* A segment without a main unit: the question is sent and nobody answers. */
    to=ep(BROADCAST,30001); CHECK(fgo_vlan_send_to(l,search,ASK,16,&to,&e)==16&&!can_read(l,search));
    uint64_t session=fgo_vlan_socket(l,node[1],2,FGO_VLAN_STREAM,0,&e);
    to=ep(MAIN_UNIT,30000); CHECK(fgo_vlan_connect(l,session,&to,&e)==-1&&e==FGO_VLAN_ECONNREFUSED);
    const uint8_t absent[4]={192,168,92,77},beyond[4]={172,16,0,1};
    to=ep(absent,30000); CHECK(fgo_vlan_connect(l,session,&to,&e)==-1&&e==FGO_VLAN_EHOSTUNREACH);
    to=ep(beyond,30000); CHECK(fgo_vlan_connect(l,session,&to,&e)==-1&&e==FGO_VLAN_ENETUNREACH);
    to=ep(BROADCAST,30000); CHECK(fgo_vlan_connect(l,session,&to,&e)==-1&&e==FGO_VLAN_EADDRNOTAVAIL);
    /* The main unit starts its two listeners. */
    uint64_t answer=fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e),listener=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e);
    local=ep(ANY,30001); CHECK(fgo_vlan_bind(l,answer,&local,&e)==0);
    local=ep(ANY,30000); CHECK(fgo_vlan_bind(l,listener,&local,&e)==0&&fgo_vlan_listen(l,listener,0x100,&e)==0);
    /* The satellite's own loopback is the satellite: it does not reach the main unit. */
    to=ep(LOOPBACK,30001); CHECK(fgo_vlan_send_to(l,search,ASK,16,&to,&e)==16&&!can_read(l,answer));
    to=ep(LOOPBACK,30000); CHECK(fgo_vlan_connect(l,session,&to,&e)==-1&&e==FGO_VLAN_ECONNREFUSED);
    /* Broadcast crosses the segment; the answer is a unicast to the asker. */
    to=ep(BROADCAST,30001); CHECK(fgo_vlan_send_to(l,search,ASK,16,&to,&e)==16&&can_read(l,answer)==1);
    CHECK(fgo_vlan_receive_from(l,answer,buffer,sizeof buffer,&from,&e)==16&&same(&from,SATELLITE,30002));
    CHECK(fgo_vlan_send_to(l,answer,ANSWER,16,&from,&e)==16&&fgo_vlan_receive_from(l,search,buffer,sizeof buffer,&from,&e)==16&&same(&from,MAIN_UNIT,30001));
    /* The session goes to the address the answer came from. */
    to=ep(from.address,30000); CHECK(!can_read(l,listener)&&fgo_vlan_connect(l,session,&to,&e)==0&&can_read(l,listener)==1);
    uint64_t served=fgo_vlan_accept(l,listener,&from,&e);
    CHECK(served!=BAD&&fgo_vlan_local_name(l,session,&name,&e)==0&&!memcmp(name.address,SATELLITE,4)&&same(&from,SATELLITE,name.port));
    CHECK(fgo_vlan_peer_name(l,served,&name,&e)==0&&same(&name,SATELLITE,from.port)&&fgo_vlan_local_name(l,served,&name,&e)==0&&same(&name,MAIN_UNIT,30000));
    CHECK(fgo_vlan_peer_name(l,session,&name,&e)==0&&same(&name,MAIN_UNIT,30000));
    CHECK(fgo_vlan_send(l,served,"hello",5,&e)==5&&fgo_vlan_receive(l,session,buffer,sizeof buffer,&e)==5&&!memcmp(buffer,"hello",5));
    fgo_virtual_lan_stats st; fgo_virtual_lan_stats_get(l,&st);
    CHECK(st.nodes==2&&st.streams_refused==2&&st.streams_connected==1&&st.streams_accepted==1&&st.datagrams_unclaimed==2&&st.datagrams_delivered==2);
    uint32_t leaked=0; CHECK(fgo_virtual_lan_destroy(l,&leaked)==FGO_OK&&leaked==5);
    return 0;
}

static int session(void) {
    uint32_t node[2]; fgo_virtual_lan *l=segment(1,node); CHECK(l);
    int32_t e=0; uint8_t buffer[64]; uint32_t value=0; fgo_vlan_endpoint from,name,local=ep(ANY,30000),to=ep(MAIN_UNIT,30000);
    uint64_t listener=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e),client=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e);
    CHECK(fgo_vlan_bind(l,listener,&local,&e)==0&&fgo_vlan_listen(l,listener,0x100,&e)==0&&!can_read(l,listener));
    /* The options the client sets before it connects, and the one it reads before each send. */
    CHECK(fgo_vlan_option_set(l,client,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_SEND_BUFFER,0xcc00,&e)==0&&
          fgo_vlan_option_set(l,client,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_RECEIVE_BUFFER,0xcc00,&e)==0&&
          fgo_vlan_option_set(l,client,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_KEEPALIVE,1,&e)==0&&fgo_vlan_keepalive_set(l,client,1,5000,3000,&e)==0);
    CHECK(fgo_vlan_option_get(l,client,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_SEND_BUFFER,&value,&e)==0&&value==0xcc00);
    CHECK(fgo_vlan_option_get(l,client,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_RECEIVE_BUFFER,&value,&e)==0&&value==0xcc00);
    CHECK(fgo_vlan_option_get(l,client,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_KEEPALIVE,&value,&e)==0&&value==1);
    CHECK(fgo_vlan_option_get(l,listener,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_SEND_BUFFER,&value,&e)==0&&value==FGO_VLAN_BUFFER_DEFAULT);
    CHECK(!can_write(l,client));                         /* not connected: a send could not go anywhere */
    /* connect returns with the connection made; accept only takes it out of the queue. */
    CHECK(fgo_vlan_connect(l,client,&to,&e)==0&&can_write(l,client)==1&&can_read(l,listener)==1);
    CHECK(fgo_vlan_send(l,client,"early",5,&e)==5);       /* bytes sent before accept wait for the acceptor */
    uint64_t served=fgo_vlan_accept(l,listener,&from,&e);
    CHECK(served!=BAD&&served!=client&&served!=listener&&!can_read(l,listener)&&same(&from,MAIN_UNIT,from.port)&&from.port>=FGO_VLAN_EPHEMERAL_FIRST);
    CHECK(fgo_vlan_local_name(l,client,&name,&e)==0&&same(&name,MAIN_UNIT,from.port)&&fgo_vlan_peer_name(l,served,&name,&e)==0&&same(&name,MAIN_UNIT,from.port));
    CHECK(can_read(l,served)==1&&fgo_vlan_receive(l,served,buffer,sizeof buffer,&e)==5&&!memcmp(buffer,"early",5)&&!can_read(l,served));
    /* A stream has no message boundaries: two sends may be one receive, one send several. */
    CHECK(fgo_vlan_send(l,served,"0123456789abcdef",16,&e)==16&&fgo_vlan_send(l,served,"XYZ",3,&e)==3&&can_read(l,client)==1);
    CHECK(fgo_vlan_receive(l,client,buffer,4,&e)==4&&!memcmp(buffer,"0123",4)&&can_read(l,client)==1);
    CHECK(fgo_vlan_receive(l,client,buffer,sizeof buffer,&e)==15&&!memcmp(buffer,"456789abcdefXYZ",15)&&!can_read(l,client));
    CHECK(fgo_vlan_send(l,client,buffer,0,&e)==0&&!can_read(l,served));
    /* Both directions are independent. */
    CHECK(fgo_vlan_send(l,client,"up",2,&e)==2&&fgo_vlan_send(l,served,"down",4,&e)==4);
    CHECK(fgo_vlan_receive(l,served,buffer,sizeof buffer,&e)==2&&!memcmp(buffer,"up",2)&&fgo_vlan_receive(l,client,buffer,sizeof buffer,&e)==4&&!memcmp(buffer,"down",4));
    /* Loopback reaches the same listener; the names then are loopback names. */
    uint64_t second=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e); to=ep(LOOPBACK,30000);
    CHECK(fgo_vlan_connect(l,second,&to,&e)==0);
    uint64_t served2=fgo_vlan_accept(l,listener,&from,&e);
    CHECK(served2!=BAD&&!memcmp(from.address,LOOPBACK,4)&&fgo_vlan_peer_name(l,second,&name,&e)==0&&same(&name,LOOPBACK,30000)&&
          fgo_vlan_local_name(l,second,&name,&e)==0&&same(&name,LOOPBACK,from.port));
    /* An accepted socket starts with its listener's buffer sizes. */
    CHECK(fgo_vlan_option_get(l,served2,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_RECEIVE_BUFFER,&value,&e)==0&&value==FGO_VLAN_BUFFER_DEFAULT);
    fgo_virtual_lan_stats st; fgo_virtual_lan_stats_get(l,&st);
    CHECK(st.streams_listening==1&&st.streams_connected==2&&st.streams_accepted==2&&st.stream_bytes_sent==30&&st.stream_bytes_received==30);
    CHECK(events[FGO_VLAN_EVENT_CONNECT]&&events[FGO_VLAN_EVENT_ACCEPT]&&events[FGO_VLAN_EVENT_SEND]&&events[FGO_VLAN_EVENT_RECEIVE]);
    uint32_t leaked=0; CHECK(fgo_virtual_lan_destroy(l,&leaked)==FGO_OK&&leaked==5);
    return 0;
}

typedef struct { fgo_virtual_lan *lan; uint64_t socket; int32_t result,error; uint8_t data[64]; int32_t bytes; uint64_t accepted; uint32_t done; } job;
static void job_receive(void *p) { job *j=p; j->result=fgo_vlan_receive(j->lan,j->socket,j->data,sizeof j->data,&j->error); j->done=1; }
static void job_send(void *p) { job *j=p; j->result=fgo_vlan_send(j->lan,j->socket,j->data,j->bytes,&j->error); j->done=1; }
static void job_accept(void *p) { job *j=p; j->accepted=fgo_vlan_accept(j->lan,j->socket,NULL,&j->error); j->done=1; }
static void job_receive_from(void *p) { job *j=p; fgo_vlan_endpoint from; j->result=fgo_vlan_receive_from(j->lan,j->socket,j->data,sizeof j->data,&from,&j->error); j->done=1; }
static void job_select(void *p) { job *j=p; uint32_t n=1; uint64_t s=j->socket; j->result=fgo_vlan_select(j->lan,&s,&n,NULL,NULL,5000000000ull,&j->error); j->done=1; }

static int waiting(void) {
    uint32_t node[2]; fgo_virtual_lan *l=segment(1,node); CHECK(l);
    int32_t e=0; uint8_t buffer[64]; fgo_vlan_endpoint local=ep(ANY,30000),to=ep(LOOPBACK,30000); thread t; job j;
    uint64_t listener=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e),client=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e);
    CHECK(fgo_vlan_bind(l,listener,&local,&e)==0&&fgo_vlan_listen(l,listener,4,&e)==0);
    /* Non-blocking: every call that would wait says so instead. */
    CHECK(fgo_vlan_nonblocking_set(l,listener,1,&e)==0&&fgo_vlan_accept(l,listener,NULL,&e)==BAD&&e==FGO_VLAN_EWOULDBLOCK);
    CHECK(fgo_vlan_nonblocking_set(l,listener,0,&e)==0);
    /* Blocking accept: waits for the connection another thread makes. */
    memset(&j,0,sizeof j); j.lan=l; j.socket=listener; thread_start(&t,job_accept,&j);
    pause_ms(60); CHECK(!j.done);
    CHECK(fgo_vlan_connect(l,client,&to,&e)==0); thread_join(&t);
    uint64_t served=j.accepted; CHECK(j.done&&served!=BAD);
    CHECK(fgo_vlan_nonblocking_set(l,client,1,&e)==0&&fgo_vlan_receive(l,client,buffer,sizeof buffer,&e)==-1&&e==FGO_VLAN_EWOULDBLOCK);
    /* A small receive buffer at the peer: a non-blocking send takes what fits. */
    CHECK(fgo_vlan_option_set(l,served,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_RECEIVE_BUFFER,8,&e)==0);
    CHECK(can_write(l,client)==1&&fgo_vlan_send(l,client,"0123456789abcdefghij",20,&e)==8&&!can_write(l,client));
    CHECK(fgo_vlan_send(l,client,"89abcdefghij",12,&e)==-1&&e==FGO_VLAN_EWOULDBLOCK);
    CHECK(fgo_vlan_receive(l,served,buffer,3,&e)==3&&!memcmp(buffer,"012",3)&&can_write(l,client)==1);
    CHECK(fgo_vlan_send(l,client,"89abcdefghij",12,&e)==3&&fgo_vlan_receive(l,served,buffer,sizeof buffer,&e)==8&&!memcmp(buffer,"3456789a",8));
    /* Blocking send: returns only when the peer has taken every byte. */
    CHECK(fgo_vlan_nonblocking_set(l,client,0,&e)==0);
    memset(&j,0,sizeof j); j.lan=l; j.socket=client; memcpy(j.data,"ABCDEFGHIJKLMNOPQRST",20); j.bytes=20; thread_start(&t,job_send,&j);
    pause_ms(60); CHECK(!j.done&&fgo_vlan_receive(l,served,buffer,sizeof buffer,&e)==8&&!memcmp(buffer,"ABCDEFGH",8));
    pause_ms(60); CHECK(!j.done&&fgo_vlan_receive(l,served,buffer,sizeof buffer,&e)==8&&!memcmp(buffer,"IJKLMNOP",8));
    for(int i=0;i<200&&!can_read(l,served);i++) pause_ms(5);
    CHECK(fgo_vlan_receive(l,served,buffer,sizeof buffer,&e)==4&&!memcmp(buffer,"QRST",4)); thread_join(&t);
    CHECK(j.done&&j.result==20);
    /* Blocking receive: waits for the bytes another thread sends. */
    memset(&j,0,sizeof j); j.lan=l; j.socket=served; thread_start(&t,job_receive,&j);
    pause_ms(60); CHECK(!j.done&&fgo_vlan_send(l,client,"late",4,&e)==4); thread_join(&t);
    CHECK(j.done&&j.result==4&&!memcmp(j.data,"late",4));
    /* select: a timeout that passes, and a timeout cut short by an arrival. */
    uint64_t datagram=fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e),sender=fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e);
    local=ep(ANY,30001); CHECK(fgo_vlan_bind(l,datagram,&local,&e)==0);
    uint64_t set=datagram; uint32_t count=1; uint64_t began=clock_ms();
    CHECK(fgo_vlan_select(l,&set,&count,NULL,NULL,80000000ull,&e)==0&&count==0&&clock_ms()-began>=60);
    memset(&j,0,sizeof j); j.lan=l; j.socket=datagram; began=clock_ms(); thread_start(&t,job_select,&j);
    pause_ms(60); CHECK(!j.done); to=ep(LOOPBACK,30001); CHECK(fgo_vlan_send_to(l,sender,ASK,16,&to,&e)==16); thread_join(&t);
    CHECK(j.done&&j.result==1&&clock_ms()-began<4000&&can_read(l,datagram)==1);
    /* Readiness of several sockets at once: only the ready ones stay in each set. */
    uint64_t reads[3]={served,datagram,listener},writes[2]={client,sender}; uint32_t nr=3,nw=2;
    CHECK(fgo_vlan_select(l,reads,&nr,writes,&nw,0,&e)==3&&nr==1&&reads[0]==datagram&&nw==2&&writes[0]==client&&writes[1]==sender);
    nr=0; nw=0; CHECK(fgo_vlan_select(l,reads,&nr,writes,&nw,0,&e)==-1&&e==FGO_VLAN_EINVAL);
    reads[0]=12345; nr=1; CHECK(fgo_vlan_select(l,reads,&nr,NULL,NULL,0,&e)==-1&&e==FGO_VLAN_ENOTSOCK);
    CHECK(fgo_vlan_receive_from(l,datagram,buffer,sizeof buffer,NULL,&e)==16);
    /* Blocking datagram receive, ended by closing the socket from another thread. */
    memset(&j,0,sizeof j); j.lan=l; j.socket=datagram; thread_start(&t,job_receive_from,&j);
    pause_ms(60); CHECK(!j.done&&fgo_vlan_close(l,datagram,&e)==0); thread_join(&t);
    CHECK(j.done&&j.result==-1&&j.error==FGO_VLAN_EINTR);
    /* Cooperative stop: every wait ends, now and later; calls that need no wait still work. */
    memset(&j,0,sizeof j); j.lan=l; j.socket=served; thread_start(&t,job_receive,&j);
    pause_ms(60); CHECK(!j.done); fgo_virtual_lan_interrupt(l); thread_join(&t);
    CHECK(j.done&&j.result==-1&&j.error==FGO_VLAN_EINTR);
    CHECK(fgo_vlan_receive(l,served,buffer,sizeof buffer,&e)==-1&&e==FGO_VLAN_EINTR&&fgo_vlan_accept(l,listener,NULL,&e)==BAD&&e==FGO_VLAN_EINTR);
    set=served; count=1; CHECK(fgo_vlan_select(l,&set,&count,NULL,NULL,FGO_VLAN_WAIT_FOREVER,&e)==-1&&e==FGO_VLAN_EINTR);
    CHECK(fgo_vlan_send(l,client,"x",1,&e)==1&&fgo_vlan_receive(l,served,buffer,sizeof buffer,&e)==1&&can_read(l,served)==0);
    fgo_virtual_lan_stats st; fgo_virtual_lan_stats_get(l,&st);
    CHECK(st.waits>=6&&st.waits_timed_out==1&&st.waits_interrupted>=4);
    uint32_t leaked=0; CHECK(fgo_virtual_lan_destroy(l,&leaked)==FGO_OK&&leaked==4);
    return 0;
}

static int errors(void) {
    uint32_t node[2]; fgo_virtual_lan *l=segment(2,node); CHECK(l);
    int32_t e=0; uint8_t buffer[16]; uint32_t value=0; fgo_vlan_endpoint local=ep(ANY,30000),to=ep(MAIN_UNIT,30000),name;
    uint64_t a=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e),b=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e),u=fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e);
    /* Before anything is bound or connected. */
    CHECK(fgo_vlan_listen(l,a,5,&e)==-1&&e==FGO_VLAN_EINVAL&&fgo_vlan_listen(l,u,5,&e)==-1&&e==FGO_VLAN_EOPNOTSUPP);
    CHECK(fgo_vlan_send(l,a,"x",1,&e)==-1&&e==FGO_VLAN_ENOTCONN&&fgo_vlan_receive(l,a,buffer,1,&e)==-1&&e==FGO_VLAN_ENOTCONN);
    CHECK(fgo_vlan_send(l,u,"x",1,&e)==-1&&e==FGO_VLAN_ENOTCONN);
    CHECK(fgo_vlan_peer_name(l,a,&name,&e)==-1&&e==FGO_VLAN_ENOTCONN&&fgo_vlan_local_name(l,a,&name,&e)==-1&&e==FGO_VLAN_EINVAL);
    CHECK(fgo_vlan_accept(l,a,NULL,&e)==BAD&&e==FGO_VLAN_EINVAL&&fgo_vlan_shutdown(l,a,FGO_VLAN_SHUT_SEND,&e)==-1&&e==FGO_VLAN_ENOTCONN);
    CHECK(fgo_vlan_connect(l,u,&to,&e)==-1&&e==FGO_VLAN_EOPNOTSUPP&&fgo_vlan_send_to(l,a,"x",1,&to,&e)==-1&&e==FGO_VLAN_EOPNOTSUPP);
    CHECK(fgo_vlan_receive_from(l,a,buffer,1,&name,&e)==-1&&e==FGO_VLAN_EOPNOTSUPP);
    /* Addresses a node does not have; ports in use; binding twice. */
    fgo_vlan_endpoint foreign=ep(SATELLITE,30000);
    CHECK(fgo_vlan_bind(l,a,&foreign,&e)==-1&&e==FGO_VLAN_EADDRNOTAVAIL);
    CHECK(fgo_vlan_bind(l,a,&local,&e)==0&&fgo_vlan_bind(l,a,&local,&e)==-1&&e==FGO_VLAN_EINVAL);
    CHECK(fgo_vlan_bind(l,b,&local,&e)==-1&&e==FGO_VLAN_EADDRINUSE);
    fgo_vlan_endpoint specific=ep(MAIN_UNIT,30000); CHECK(fgo_vlan_bind(l,b,&specific,&e)==-1&&e==FGO_VLAN_EADDRINUSE);
    /* The same port number is free for the other kind of socket and on the other node. */
    CHECK(fgo_vlan_bind(l,u,&local,&e)==0);
    uint64_t far_end=fgo_vlan_socket(l,node[1],2,FGO_VLAN_STREAM,0,&e); CHECK(fgo_vlan_bind(l,far_end,&local,&e)==0);
    /* Options this layer does not have are refused, never accepted silently. */
    CHECK(fgo_vlan_option_set(l,a,FGO_VLAN_LEVEL_SOCKET,4,1,&e)==-1&&e==FGO_VLAN_ENOPROTOOPT&&fgo_vlan_option_set(l,a,6,1,1,&e)==-1&&e==FGO_VLAN_ENOPROTOOPT);
    CHECK(fgo_vlan_option_set(l,a,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_BROADCAST,1,&e)==-1&&e==FGO_VLAN_ENOPROTOOPT);
    CHECK(fgo_vlan_option_set(l,u,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_KEEPALIVE,1,&e)==-1&&e==FGO_VLAN_ENOPROTOOPT&&fgo_vlan_keepalive_set(l,u,1,1,1,&e)==-1&&e==FGO_VLAN_ENOPROTOOPT);
    CHECK(fgo_vlan_option_get(l,a,FGO_VLAN_LEVEL_SOCKET,0x1007,&value,&e)==-1&&e==FGO_VLAN_ENOPROTOOPT);
    CHECK(fgo_vlan_option_set(l,a,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_RECEIVE_BUFFER,0,&e)==-1&&e==FGO_VLAN_EINVAL);
    CHECK(fgo_vlan_option_set(l,a,FGO_VLAN_LEVEL_SOCKET,FGO_VLAN_OPT_SEND_BUFFER,FGO_VLAN_BUFFER_LIMIT+1,&e)==-1&&e==FGO_VLAN_EINVAL);
    /* A listener's queue is as deep as it asked for; the next connection is refused. */
    CHECK(fgo_vlan_listen(l,a,2,&e)==0&&fgo_vlan_connect(l,a,&to,&e)==-1&&e==FGO_VLAN_EINVAL);
    uint64_t c[3]; for(int i=0;i<3;i++) c[i]=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e);
    CHECK(fgo_vlan_connect(l,c[0],&to,&e)==0&&fgo_vlan_connect(l,c[1],&to,&e)==0&&fgo_vlan_connect(l,c[2],&to,&e)==-1&&e==FGO_VLAN_ECONNREFUSED);
    CHECK(fgo_vlan_connect(l,c[0],&to,&e)==-1&&e==FGO_VLAN_EISCONN);
    fgo_vlan_endpoint n0,n1; CHECK(fgo_vlan_local_name(l,c[0],&n0,&e)==0&&fgo_vlan_local_name(l,c[1],&n1,&e)==0&&n0.port!=n1.port);
    CHECK(fgo_vlan_local_name(l,c[2],&name,&e)==-1&&e==FGO_VLAN_EINVAL);    /* the refused one took no port */
    /* A socket bound to loopback only reaches loopback. */
    fgo_vlan_endpoint loop=ep(LOOPBACK,0); CHECK(fgo_vlan_bind(l,c[2],&loop,&e)==0&&fgo_vlan_connect(l,c[2],&to,&e)==-1&&e==FGO_VLAN_ENETUNREACH);
    /* Arguments. */
    CHECK(fgo_vlan_send(l,c[0],NULL,4,&e)==-1&&e==FGO_VLAN_EINVAL&&fgo_vlan_send(l,c[0],"x",-1,&e)==-1&&e==FGO_VLAN_EINVAL);
    CHECK(fgo_vlan_shutdown(l,c[0],3,&e)==-1&&e==FGO_VLAN_EINVAL&&fgo_vlan_bind(l,far_end,NULL,&e)==-1&&e==FGO_VLAN_EINVAL);
    CHECK(fgo_vlan_send(NULL,c[0],"x",1,&e)==-1&&fgo_vlan_send(l,c[0],"x",1,NULL)==1);   /* a NULL error cell is allowed */
    fgo_virtual_lan_stats st; fgo_virtual_lan_stats_get(l,&st); CHECK(st.streams_refused==1&&st.streams_connected==2);
    uint32_t leaked=0; CHECK(fgo_virtual_lan_destroy(l,&leaked)==FGO_OK&&leaked==9);
    return 0;
}

static int lifetime(void) {
    uint32_t node[2]; fgo_virtual_lan *l=segment(1,node); CHECK(l);
    int32_t e=0; uint8_t buffer[16]; fgo_vlan_endpoint local=ep(ANY,30000),to=ep(MAIN_UNIT,30000),name;
    uint64_t listener=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e); uint64_t c[4],s[2];
    CHECK(fgo_vlan_bind(l,listener,&local,&e)==0&&fgo_vlan_listen(l,listener,8,&e)==0);
    for(int i=0;i<4;i++) { c[i]=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e); CHECK(fgo_vlan_connect(l,c[i],&to,&e)==0); }
    for(int i=0;i<2;i++) { s[i]=fgo_vlan_accept(l,listener,NULL,&e); CHECK(s[i]!=BAD); }
    /* Orderly close: the other end reads what was sent, then the end of the stream. */
    CHECK(fgo_vlan_send(l,c[0],"bye",3,&e)==3&&fgo_vlan_close(l,c[0],&e)==0&&can_read(l,s[0])==1);
    CHECK(fgo_vlan_peer_name(l,s[0],&name,&e)==0);        /* the name of a closed peer stays known */
    CHECK(fgo_vlan_receive(l,s[0],buffer,sizeof buffer,&e)==3&&can_read(l,s[0])==1&&fgo_vlan_receive(l,s[0],buffer,sizeof buffer,&e)==0);
    CHECK(fgo_vlan_receive(l,s[0],buffer,sizeof buffer,&e)==0&&can_write(l,s[0])==1&&fgo_vlan_send(l,s[0],"x",1,&e)==-1&&e==FGO_VLAN_ECONNRESET);
    CHECK(fgo_vlan_send(l,c[0],"x",1,&e)==-1&&e==FGO_VLAN_ENOTSOCK&&fgo_vlan_close(l,s[0],&e)==0);
    /* Closing with unread bytes is an abort: the sender sees a reset, not an orderly end. */
    CHECK(fgo_vlan_send(l,c[1],"unread",6,&e)==6&&fgo_vlan_close(l,s[1],&e)==0&&can_read(l,c[1])==1);
    CHECK(fgo_vlan_receive(l,c[1],buffer,sizeof buffer,&e)==-1&&e==FGO_VLAN_ECONNRESET&&fgo_vlan_send(l,c[1],"x",1,&e)==-1&&e==FGO_VLAN_ECONNRESET);
    /* Closing the listener resets the connections nobody accepted, and frees the port. */
    CHECK(fgo_vlan_send(l,c[2],"queued",6,&e)==6&&fgo_vlan_close(l,listener,&e)==0);
    CHECK(can_read(l,c[2])==1&&fgo_vlan_receive(l,c[2],buffer,sizeof buffer,&e)==-1&&e==FGO_VLAN_ECONNRESET&&fgo_vlan_send(l,c[3],"x",1,&e)==-1&&e==FGO_VLAN_ECONNRESET);
    uint64_t again=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e);
    CHECK(fgo_vlan_connect(l,again,&to,&e)==-1&&e==FGO_VLAN_ECONNREFUSED&&fgo_vlan_bind(l,again,&local,&e)==0&&fgo_vlan_listen(l,again,1,&e)==0);
    for(int i=1;i<4;i++) CHECK(fgo_vlan_close(l,c[i],&e)==0);
    CHECK(fgo_vlan_close(l,again,&e)==0);
    fgo_virtual_lan_stats st; fgo_virtual_lan_stats_get(l,&st);
    CHECK(st.sockets_live==0&&st.sockets_created==st.sockets_closed&&st.sockets_created==10&&st.sockets_peak==9);
    /* Every slot can be used and reused; the table is the only limit. */
    static uint64_t many[FGO_VLAN_SOCKETS+1];
    for(int round=0;round<3;round++) {
        for(int i=0;i<FGO_VLAN_SOCKETS;i++) { many[i]=fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e); CHECK(many[i]!=BAD); }
        CHECK(fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e)==BAD&&e==FGO_VLAN_EMFILE);
        for(int i=0;i<FGO_VLAN_SOCKETS;i++) CHECK(fgo_vlan_close(l,many[i],&e)==0);
    }
    uint32_t leaked=9; CHECK(fgo_virtual_lan_destroy(l,&leaked)==FGO_OK&&leaked==0);
    return 0;
}

static int shutdowns(void) {
    uint32_t node[2]; fgo_virtual_lan *l=segment(1,node); CHECK(l);
    int32_t e=0; uint8_t buffer[16]; fgo_vlan_endpoint local=ep(ANY,30000),to=ep(LOOPBACK,30000);
    uint64_t listener=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e),client=fgo_vlan_socket(l,node[0],2,FGO_VLAN_STREAM,0,&e);
    CHECK(fgo_vlan_bind(l,listener,&local,&e)==0&&fgo_vlan_listen(l,listener,1,&e)==0&&fgo_vlan_connect(l,client,&to,&e)==0);
    uint64_t served=fgo_vlan_accept(l,listener,NULL,&e); CHECK(served!=BAD);
    /* Half close: the sender is done, the other direction keeps working. */
    CHECK(fgo_vlan_send(l,client,"last",4,&e)==4&&fgo_vlan_shutdown(l,client,FGO_VLAN_SHUT_SEND,&e)==0);
    CHECK(fgo_vlan_send(l,client,"x",1,&e)==-1&&e==FGO_VLAN_ESHUTDOWN&&!can_write(l,client));
    CHECK(fgo_vlan_receive(l,served,buffer,sizeof buffer,&e)==4&&fgo_vlan_receive(l,served,buffer,sizeof buffer,&e)==0);
    CHECK(fgo_vlan_send(l,served,"reply",5,&e)==5&&fgo_vlan_receive(l,client,buffer,sizeof buffer,&e)==5&&!memcmp(buffer,"reply",5));
    /* Receive side shut: queued bytes are discarded, later ones accepted and dropped. */
    CHECK(fgo_vlan_send(l,served,"gone",4,&e)==4&&fgo_vlan_shutdown(l,client,FGO_VLAN_SHUT_RECEIVE,&e)==0);
    CHECK(fgo_vlan_receive(l,client,buffer,sizeof buffer,&e)==-1&&e==FGO_VLAN_ESHUTDOWN&&fgo_vlan_send(l,served,"more",4,&e)==4);
    CHECK(fgo_vlan_shutdown(l,served,FGO_VLAN_SHUT_BOTH,&e)==0&&fgo_vlan_send(l,served,"x",1,&e)==-1&&e==FGO_VLAN_ESHUTDOWN);
    /* The sockets still exist until they are closed. */
    fgo_virtual_lan_stats st; fgo_virtual_lan_stats_get(l,&st); CHECK(st.sockets_live==3);
    CHECK(fgo_vlan_close(l,client,&e)==0&&fgo_vlan_close(l,served,&e)==0&&fgo_vlan_close(l,listener,&e)==0);
    /* Datagram: shutting the receive side stops deliveries to it. */
    uint64_t in=fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e),out=fgo_vlan_socket(l,node[0],2,FGO_VLAN_DATAGRAM,0,&e);
    local=ep(ANY,30001); to=ep(LOOPBACK,30001);
    CHECK(fgo_vlan_bind(l,in,&local,&e)==0&&fgo_vlan_send_to(l,out,ASK,16,&to,&e)==16&&can_read(l,in)==1);
    CHECK(fgo_vlan_shutdown(l,in,FGO_VLAN_SHUT_RECEIVE,&e)==0&&!can_read(l,in)&&fgo_vlan_send_to(l,out,ASK,16,&to,&e)==16&&!can_read(l,in));
    CHECK(fgo_vlan_shutdown(l,out,FGO_VLAN_SHUT_SEND,&e)==0&&fgo_vlan_send_to(l,out,ASK,16,&to,&e)==-1&&e==FGO_VLAN_ESHUTDOWN);
    uint32_t leaked=0; CHECK(fgo_virtual_lan_destroy(l,&leaked)==FGO_OK&&leaked==2);
    return 0;
}

int main(void) {
    if(contract()||discovery_one_cabinet()||roles_two_cabinets()||session()||waiting()||errors()||lifetime()||shutdowns()) return 1;
    puts("PASS in-process virtual LAN: datagram discovery, stream session, two-node roles, waits, errors, lifetime, shutdown; no host socket");
    return 0;
}
